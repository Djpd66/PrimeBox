/*
 * pp_dsp.c — Real-time 4-deck audio engine, instant 3-band waveform/BPM/phrase
 *            analyzer, EQ/Isolator, 6 Sound Color FX, 12 Beat FX, 4-band Stems,
 *            Master Tempo (Key Lock), Key Sync, CDJ-3000 Touch Preview/Cue, and
 *            dlopen-based ALSA output for Denon Prime 4 Gen 1 (JC11).
 */
#define _GNU_SOURCE
#include "pp_dsp.h"
#include "pp_drives.h"
#include "pp_library.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <dlfcn.h>
#include <math.h>
#include <errno.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/time.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static uint64_t dsp_now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000ULL);
}

static inline float clampf(float x, float lo, float hi) {
    if (!isfinite(x)) return 0.0f;
    return x < lo ? lo : (x > hi ? hi : x);
}

static inline float soft_clip(float x) {
    if (!isfinite(x)) return 0.0f;
    if (x > 1.5f) return 0.99f;
    if (x < -1.5f) return -0.99f;
    return x / (1.0f + fabsf(x) * 0.25f);
}

/* ---- Minimal ALSA PCM API via dlopen (zero build-time libasound2-dev dep) ---- */
typedef void snd_pcm_t;
typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;

struct alsa_api {
    int loaded;
    void *handle;
    int (*open)(snd_pcm_t **pcm, const char *name, int stream, int mode);
    int (*close)(snd_pcm_t *pcm);
    int (*set_params)(snd_pcm_t *pcm, int format, int access, unsigned int channels,
                      unsigned int rate, int soft_resample, unsigned int latency);
    snd_pcm_sframes_t (*writei)(snd_pcm_t *pcm, const void *buffer, snd_pcm_uframes_t size);
    int (*prepare)(snd_pcm_t *pcm);
    int (*recover)(snd_pcm_t *pcm, int err, int silent);
};

static struct alsa_api g_alsa;
static snd_pcm_t *g_pcm = NULL;
static int g_out_ch = 2;
static unsigned int g_out_rate = 44100;
static pthread_t g_audio_thread;
static volatile int g_audio_run = 0;

/* Per-deck DSP filter state (EQ + Color FX + Stems) */
typedef struct {
    float lp_l, lp_r;         /* low band */
    float hp_l, hp_r;         /* high band */
    float svf_lp[2], svf_bp[2]; /* Color FX state-variable filter */
    float echo_buf[22050 * 2];
    int   echo_pos;
    float crush_hold_l, crush_hold_r;
    int   crush_cnt;
    /* Stems crossover filters */
    float st_lo_l, st_lo_r;
    float st_hi_l, st_hi_r;
    /* Master Tempo dual-tap granular buffer */
    float mt_buf[8192 * 2];
    int   mt_wpos;
    float mt_phase;
    int   mt_primed;
    /* Preview/touch-cue state */
} pp_ch_dsp;

static pp_ch_dsp g_ch[PP_MAX_DECKS];

/* Master Beat FX delay/reverb tank + FX Freq Isolator + Bus Compressor state */
#define BFX_BUF_FRAMES 88200 /* 2 sec @ 44.1 kHz */
typedef struct {
    float buf[BFX_BUF_FRAMES * 2];
    int   pos;
    float lfo;
    float lp_l, lp_r;
    float iso_lo[2], iso_hi[2];
    float hp_l, hp_r;
    float pitch_ph;
} pp_bfx_tank;
static pp_bfx_tank g_bfx[2];
static float g_comp_env = 0.0f;
static float g_enh_hp[2], g_enh_lp[2];
static float g_ag_rms = 0.25f;
static float g_noise_seed = 0.1337f;

/* Built-in synth sampler (8 instant punchy percussion/FX hits!) */
static struct {
    int active;
    int slot;
    float phase;
    float env;
} g_sampler[PP_SAMPLER_SLOTS];

static const double k_beat_fracs[9] = {
    0.125, 0.25, 0.5, 0.75, 1.0, 2.0, 4.0, 8.0, 16.0
};

static void set_toast(pp_app *app, const char *msg) {
    snprintf(app->toast, sizeof(app->toast), "%s", msg ? msg : "");
    app->toast_until_ms = dsp_now_ms() + 2400ULL;
}

static inline float fast_noise(void) {
    static uint32_t s = 0x9E3779B9u;
    s = s * 1664525u + 1013904223u;
    (void)g_noise_seed;
    return ((float)(s >> 8) / (float)0x00FFFFFFu) * 2.0f - 1.0f;
}

static int alsa_try_open(void) {
    if (!g_alsa.loaded) {
        g_alsa.loaded = 1;
        static const char *const libs[] = {
            "libasound.so.2", "libasound.so", "/usr/lib/libasound.so.2", NULL
        };
        for (int i = 0; libs[i]; i++) {
            g_alsa.handle = dlopen(libs[i], RTLD_LAZY);
            if (g_alsa.handle) break;
        }
        if (g_alsa.handle) {
            g_alsa.open       = dlsym(g_alsa.handle, "snd_pcm_open");
            g_alsa.close      = dlsym(g_alsa.handle, "snd_pcm_close");
            g_alsa.set_params = dlsym(g_alsa.handle, "snd_pcm_set_params");
            g_alsa.writei     = dlsym(g_alsa.handle, "snd_pcm_writei");
            g_alsa.prepare    = dlsym(g_alsa.handle, "snd_pcm_prepare");
            g_alsa.recover    = dlsym(g_alsa.handle, "snd_pcm_recover");
        }
    }
    if (!g_alsa.open || !g_alsa.set_params || !g_alsa.writei) return 0;

    /* Prefer Denon Prime 4 4-channel device (ch0-1=Master, ch2-3=Headphones) */
    static const char *const devs[] = {
        "hw:1,0", "plughw:1,0", "hw:0,0", "default", NULL
    };
    /* SND_PCM_FORMAT_S16_LE = 2, SND_PCM_ACCESS_RW_INTERLEAVED = 3 */
    const unsigned int ch_tries[2] = { 4, 2 };
    for (int i = 0; devs[i]; i++) {
        for (int c = 0; c < 2; c++) {
            snd_pcm_t *h = NULL;
            if (g_alsa.open(&h, devs[i], 0 /* PLAYBACK */, 0 /* BLOCKING */) == 0 && h) {
                if (g_alsa.set_params(h, 2, 3, ch_tries[c], 44100, 1, 24000) == 0) {
                    g_pcm = h;
                    g_out_ch = (int)ch_tries[c];
                    g_out_rate = 44100;
                    return 1;
                }
                g_alsa.close(h);
            }
        }
    }
    return 0;
}

/* =========================================================================
 * Fast PCM Decoder (Native WAV + ffmpeg/mpg123 pipe for MP3/FLAC/M4A/OGG)
 * ========================================================================= */
static int16_t *decode_wav_native(const char *path, uint32_t *frames_out, uint32_t *rate_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0) {
        fclose(f);
        return NULL;
    }
    uint16_t audio_fmt = 0, channels = 0, bits = 0;
    uint32_t srate = 44100;
    uint32_t data_sz = 0;
    long data_pos = 0;
    while (!feof(f)) {
        uint8_t ch[8];
        if (fread(ch, 1, 8, f) != 8) break;
        uint32_t csz = (uint32_t)ch[4] | ((uint32_t)ch[5] << 8) | ((uint32_t)ch[6] << 16) | ((uint32_t)ch[7] << 24);
        if (memcmp(ch, "fmt ", 4) == 0 && csz >= 16) {
            uint8_t fmt[16];
            if (fread(fmt, 1, 16, f) != 16) break;
            audio_fmt = (uint16_t)fmt[0] | ((uint16_t)fmt[1] << 8);
            channels  = (uint16_t)fmt[2] | ((uint16_t)fmt[3] << 8);
            srate     = (uint32_t)fmt[4] | ((uint32_t)fmt[5] << 8) | ((uint32_t)fmt[6] << 16) | ((uint32_t)fmt[7] << 24);
            bits      = (uint16_t)fmt[14] | ((uint16_t)fmt[15] << 8);
            if (csz > 16) fseek(f, (long)(csz - 16), SEEK_CUR);
        } else if (memcmp(ch, "data", 4) == 0) {
            data_sz = csz;
            data_pos = ftell(f);
            break;
        } else {
            fseek(f, (long)csz + (csz & 1), SEEK_CUR);
        }
    }
    if (audio_fmt != 1 || (bits != 16 && bits != 24) || channels < 1 || channels > 2 || data_pos == 0) {
        fclose(f);
        return NULL;
    }
    uint32_t bpf = (uint32_t)channels * (uint32_t)(bits / 8);
    uint32_t max_frames = 44100U * 60U * 12U; /* cap 12 min in RAM (~120 MB worst case -> cap 10 min) */
    uint32_t frames = data_sz / bpf;
    if (frames > max_frames) frames = max_frames;
    int16_t *pcm = malloc((size_t)frames * 2 * sizeof(int16_t));
    if (!pcm) { fclose(f); return NULL; }
    fseek(f, data_pos, SEEK_SET);
    if (bits == 16 && channels == 2) {
        size_t got = fread(pcm, sizeof(int16_t) * 2, frames, f);
        frames = (uint32_t)got;
    } else {
        uint8_t buf[4096];
        uint32_t done = 0;
        while (done < frames) {
            uint32_t chunk = frames - done;
            if (chunk > 512) chunk = 512;
            size_t got = fread(buf, bpf, chunk, f);
            if (got == 0) break;
            for (size_t i = 0; i < got; i++) {
                const uint8_t *p = buf + i * bpf;
                int16_t l = 0, r = 0;
                if (bits == 16) {
                    l = (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
                    r = (channels == 2) ? (int16_t)((uint16_t)p[2] | ((uint16_t)p[3] << 8)) : l;
                } else {
                    l = (int16_t)((uint16_t)p[1] | ((uint16_t)p[2] << 8));
                    r = (channels == 2) ? (int16_t)((uint16_t)p[4] | ((uint16_t)p[5] << 8)) : l;
                }
                pcm[(done + i) * 2]     = l;
                pcm[(done + i) * 2 + 1] = r;
            }
            done += (uint32_t)got;
        }
        frames = done;
    }
    fclose(f);
    *frames_out = frames;
    *rate_out = srate ? srate : 44100;
    return pcm;
}

static int16_t *decode_via_pipe(const char *path, uint32_t *frames_out, uint32_t *rate_out) {
    /* Try ffmpeg (supports MP3/FLAC/M4A/OGG/AIFF) or mpg123 — safely quote single quotes */
    char safe[PP_PATH_MAX * 2];
    size_t j = 0;
    for (size_t i = 0; path[i] && j + 5 < sizeof(safe); i++) {
        if (path[i] == '\'') {
            safe[j++] = '\''; safe[j++] = '\\'; safe[j++] = '\''; safe[j++] = '\'';
        } else {
            safe[j++] = path[i];
        }
    }
    safe[j] = '\0';

    char cmd[PP_PATH_MAX * 2 + 128];
    const char *dot = strrchr(path, '.');
    int is_mp3 = dot && strcasecmp(dot, ".mp3") == 0;
    if (is_mp3 && system("command -v mpg123 >/dev/null 2>&1") == 0) {
        snprintf(cmd, sizeof(cmd), "mpg123 -q -s -r 44100 --stereo '%s' 2>/dev/null", safe);
    } else if (system("command -v ffmpeg >/dev/null 2>&1") == 0) {
        snprintf(cmd, sizeof(cmd), "ffmpeg -nostdin -v quiet -i '%s' -f s16le -ac 2 -ar 44100 pipe:1", safe);
    } else {
        return NULL;
    }

    FILE *p = popen(cmd, "r");
    if (!p) return NULL;
    uint32_t cap = 44100U * 60U; /* start 1 min */
    uint32_t max_cap = 44100U * 60U * 10U;
    uint32_t len = 0;
    int16_t *pcm = malloc((size_t)cap * 2 * sizeof(int16_t));
    if (!pcm) { pclose(p); return NULL; }
    while (len < max_cap) {
        if (len + 8192 > cap) {
            uint32_t nc = cap * 2;
            if (nc > max_cap) nc = max_cap;
            int16_t *np = realloc(pcm, (size_t)nc * 2 * sizeof(int16_t));
            if (!np) break;
            pcm = np; cap = nc;
        }
        size_t got = fread(pcm + len * 2, sizeof(int16_t) * 2, 8192, p);
        if (got == 0) break;
        len += (uint32_t)got;
    }
    pclose(p);
    if (len == 0) { free(pcm); return NULL; }
    *frames_out = len;
    *rate_out = 44100;
    return pcm;
}

/* =========================================================================
 * Persistent Per-Drive OpenPlatter Storage (.ppan cache + play history)
 *
 * Engine DJ ("Engine Library/") and Rekordbox ("PIONEER/") directories stay
 * 100% READ-ONLY (never modified). OpenPlatter saves its own files strictly in:
 *   <drive>/openplatter/cache/<fnv64>.ppan
 *   <drive>/openplatter/history/history.txt
 *   <drive>/openplatter/history/openplatter_set_YYYYMMDD_HHMM.m3u8
 * If a medium is physically locked/RO or no drive is mounted, it gracefully
 * falls back to internal /data/openplatter/.
 * ========================================================================= */
#define PP_CACHE_MAGIC   "PPAN"
#define PP_CACHE_VERSION 1U

typedef struct {
    char     magic[4];
    uint32_t version;
    uint64_t track_hash;
    double   native_bpm;
    uint32_t first_beat_ms;
    uint32_t duration_ms;
    char     key_str[12];
    int32_t  camelot_num;
    int32_t  camelot_minor;
    uint32_t phrase_count;
    uint32_t wf_len;
    uint32_t mem_cue_count;
    uint32_t reserved;
} pp_cache_hdr;

static void mkdir_p(const char *path) {
    char tmp[PP_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static void get_data_root(const pp_app *app, char *out, size_t cap) {
    snprintf(out, cap, "%s", app->cache_dir[0] ? app->cache_dir : "/data/openplatter/cache");
    size_t l = strlen(out);
    while (l > 1 && out[l - 1] == '/') out[--l] = '\0';
    char *slash = strrchr(out, '/');
    if (slash && slash != out && strcmp(slash + 1, "cache") == 0) *slash = '\0';
}

/* FNV-1a 64-bit fingerprint from basename + file size + first 4096 bytes.
 * Port-independent: moving a USB stick between slots keeps instant cache hits! */
static uint64_t compute_track_hash(const char *path) {
    if (!path || !path[0]) return 0;
    uint64_t h = 14695981039346656037ULL;
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    for (const unsigned char *p = (const unsigned char *)base; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    struct stat st;
    if (stat(path, &st) == 0) {
        uint64_t sz = (uint64_t)st.st_size;
        for (int i = 0; i < 8; i++) {
            h ^= (sz >> (i * 8)) & 0xFFULL;
            h *= 1099511628211ULL;
        }
    }
    FILE *f = fopen(path, "rb");
    if (f) {
        uint8_t buf[4096];
        size_t n = fread(buf, 1, sizeof(buf), f);
        fclose(f);
        for (size_t i = 0; i < n; i++) {
            h ^= (uint64_t)buf[i];
            h *= 1099511628211ULL;
        }
    }
    return h ? h : 1ULL;
}

static void cache_path_in_dir(const char *dir, uint64_t hash, char *out, size_t cap) {
    snprintf(out, cap, "%s/%016llx.ppan", dir, (unsigned long long)hash);
}

static void cache_path_for(const pp_app *app, uint64_t hash, char *out, size_t cap) {
    const char *cdir = app->cache_dir[0] ? app->cache_dir : "/data/openplatter/cache";
    cache_path_in_dir(cdir, hash, out, cap);
}

static int count_ppan_in_dir(const char *cdir, uint64_t *bytes_out) {
    DIR *dir = opendir(cdir);
    if (!dir) return 0;
    int count = 0;
    uint64_t bytes = 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        const char *dot = strrchr(de->d_name, '.');
        if (!dot || strcmp(dot, ".ppan") != 0) continue;
        char full[PP_PATH_MAX + 96];
        snprintf(full, sizeof(full), "%s/%s", cdir, de->d_name);
        struct stat st;
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
            count++;
            bytes += (uint64_t)st.st_size;
        }
    }
    closedir(dir);
    if (bytes_out) *bytes_out += bytes;
    return count;
}

static int clear_ppan_in_dir(const char *cdir) {
    DIR *dir = opendir(cdir);
    if (!dir) return 0;
    int removed = 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        const char *dot = strrchr(de->d_name, '.');
        if (!dot || strcmp(dot, ".ppan") != 0) continue;
        char full[PP_PATH_MAX + 96];
        snprintf(full, sizeof(full), "%s/%s", cdir, de->d_name);
        if (unlink(full) == 0) removed++;
    }
    closedir(dir);
    return removed;
}

void pp_dsp_refresh_cache_stats(pp_app *app) {
    int count = 0;
    uint64_t bytes = 0;
    /* Count per-drive <mount>/openplatter/cache */
    for (int i = 0; i < app->drive_count; i++) {
        pp_drive *d = &app->drives[i];
        if (!d->mounted || !d->mount_path[0]) continue;
        char dc[PP_PATH_MAX + 64];
        snprintf(dc, sizeof(dc), "%s/openplatter/cache", d->mount_path);
        uint64_t db = 0;
        int n = count_ppan_in_dir(dc, &db);
        d->op_cache_files = (uint32_t)n;
        if (n > 0) d->has_op_cache = 1;
        count += n;
        bytes += db;
    }
    /* Plus internal fallback cache */
    const char *cdir = app->cache_dir[0] ? app->cache_dir : "/data/openplatter/cache";
    count += count_ppan_in_dir(cdir, &bytes);
    app->cache_file_count = count;
    app->cache_total_kb = (bytes + 1023ULL) / 1024ULL;
}

int pp_dsp_clear_cache(pp_app *app) {
    int removed = 0;
    for (int i = 0; i < app->drive_count; i++) {
        pp_drive *d = &app->drives[i];
        if (!d->mounted || !d->mount_path[0] || !d->op_writable) continue;
        char dc[PP_PATH_MAX + 64];
        snprintf(dc, sizeof(dc), "%s/openplatter/cache", d->mount_path);
        removed += clear_ppan_in_dir(dc);
        d->op_cache_files = 0;
    }
    const char *cdir = app->cache_dir[0] ? app->cache_dir : "/data/openplatter/cache";
    removed += clear_ppan_in_dir(cdir);
    app->cache_file_count = 0;
    app->cache_total_kb = 0;
    pthread_mutex_lock(&app->lib_lock);
    for (int i = 0; i < app->track_count; i++) app->tracks[i].cached = 0;
    pthread_mutex_unlock(&app->lib_lock);
    char msg[64];
    snprintf(msg, sizeof(msg), app->settings.lang == PP_LANG_PL ? "Usunieto %d plikow cache" : "Cleared %d cached tracks", removed);
    set_toast(app, msg);
    return removed;
}

int pp_dsp_save_track_cache(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return -1;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded || !dk->path[0] || !dk->wf_detail || dk->wf_len == 0) return -1;

    /* Prefer <owning_drive>/openplatter/cache/ (leaves Engine Library & PIONEER untouched!) */
    char target_dir[PP_PATH_MAX + 64];
    int drv_idx = pp_drives_find_for_path(app, dk->path);
    int used_drive = 0;
    if (drv_idx >= 0 && pp_drives_ensure_openplatter(app, drv_idx, "cache", target_dir, sizeof(target_dir)) == 0) {
        used_drive = 1;
    } else {
        const char *cdir = app->cache_dir[0] ? app->cache_dir : "/data/openplatter/cache";
        snprintf(target_dir, sizeof(target_dir), "%s", cdir);
        mkdir_p(target_dir);
    }

    uint64_t h = compute_track_hash(dk->path);
    if (h == 0) return -1;
    char final_p[PP_PATH_MAX + 96], tmp_p[PP_PATH_MAX + 112];
    cache_path_in_dir(target_dir, h, final_p, sizeof(final_p));
    snprintf(tmp_p, sizeof(tmp_p), "%s.tmp", final_p);

    FILE *f = fopen(tmp_p, "wb");
    if (!f && used_drive) {
        /* Graceful fallback to internal /data/openplatter/cache if media refused write */
        const char *cdir = app->cache_dir[0] ? app->cache_dir : "/data/openplatter/cache";
        snprintf(target_dir, sizeof(target_dir), "%s", cdir);
        mkdir_p(target_dir);
        cache_path_in_dir(target_dir, h, final_p, sizeof(final_p));
        snprintf(tmp_p, sizeof(tmp_p), "%s.tmp", final_p);
        if (drv_idx >= 0) app->drives[drv_idx].op_writable = 0;
        f = fopen(tmp_p, "wb");
    }
    if (!f) return -1;

    pp_cache_hdr hdr;
    memset(&hdr, 0, sizeof(hdr));
    memcpy(hdr.magic, PP_CACHE_MAGIC, 4);
    hdr.version = PP_CACHE_VERSION;
    hdr.track_hash = h;
    hdr.native_bpm = dk->native_bpm;
    hdr.first_beat_ms = dk->first_beat_ms;
    hdr.duration_ms = (dk->total_frames > 0 && dk->sample_rate > 0)
        ? (uint32_t)(((uint64_t)dk->total_frames * 1000ULL) / dk->sample_rate) : 0;
    snprintf(hdr.key_str, sizeof(hdr.key_str), "%s", dk->key_str);
    hdr.camelot_num = dk->camelot_num;
    hdr.camelot_minor = dk->camelot_minor;
    hdr.phrase_count = (uint32_t)(dk->phrase_count > PP_MAX_PHRASES ? PP_MAX_PHRASES : dk->phrase_count);
    hdr.wf_len = (uint32_t)dk->wf_len;
    hdr.mem_cue_count = (uint32_t)(dk->mem_cue_count > PP_MAX_HOTCUES ? PP_MAX_HOTCUES : dk->mem_cue_count);

    int ok = 1;
    ok = ok && (fwrite(&hdr, sizeof(hdr), 1, f) == 1);
    ok = ok && (fwrite(dk->overview, sizeof(dk->overview), 1, f) == 1);
    ok = ok && (fwrite(dk->hotcues, sizeof(dk->hotcues), 1, f) == 1);
    ok = ok && (fwrite(dk->mem_cues, sizeof(dk->mem_cues), 1, f) == 1);
    if (hdr.phrase_count > 0)
        ok = ok && (fwrite(dk->phrases, sizeof(pp_phrase), hdr.phrase_count, f) == hdr.phrase_count);
    ok = ok && (fwrite(dk->wf_detail, sizeof(pp_wf_sample), hdr.wf_len, f) == hdr.wf_len);
    if (ok) { fflush(f); (void)fsync(fileno(f)); }
    fclose(f);

    if (!ok || rename(tmp_p, final_p) != 0) {
        unlink(tmp_p);
        return -1;
    }
    dk->cached = 1;
    pp_dsp_refresh_cache_stats(app);
    return 0;
}

int pp_dsp_load_track_cache(pp_app *app, int d, const char *path) {
    if (d < 0 || d >= PP_MAX_DECKS || !path || !path[0]) return 0;
    uint64_t h = compute_track_hash(path);
    if (h == 0) return 0;

    char cpath[PP_PATH_MAX + 96];
    FILE *f = NULL;

    /* 1. Check <owning_drive>/openplatter/cache/<hash>.ppan FIRST */
    int drv_idx = pp_drives_find_for_path(app, path);
    if (drv_idx >= 0 && app->drives[drv_idx].mounted && app->drives[drv_idx].mount_path[0]) {
        char ddir[PP_PATH_MAX + 64];
        snprintf(ddir, sizeof(ddir), "%s/openplatter/cache", app->drives[drv_idx].mount_path);
        cache_path_in_dir(ddir, h, cpath, sizeof(cpath));
        f = fopen(cpath, "rb");
    }
    /* 2. Fallback to internal cache dir (/data/openplatter/cache/<hash>.ppan) */
    if (!f) {
        cache_path_for(app, h, cpath, sizeof(cpath));
        f = fopen(cpath, "rb");
    }
    if (!f) return 0;

    pp_cache_hdr hdr;
    if (fread(&hdr, sizeof(hdr), 1, f) != 1 ||
        memcmp(hdr.magic, PP_CACHE_MAGIC, 4) != 0 ||
        hdr.version != PP_CACHE_VERSION ||
        hdr.track_hash != h ||
        hdr.wf_len == 0 || hdr.wf_len > PP_WF_MAX_SAMPLES ||
        hdr.phrase_count > PP_MAX_PHRASES ||
        hdr.mem_cue_count > PP_MAX_HOTCUES) {
        fclose(f);
        return 0;
    }

    pp_wf_sample ov[PP_WF_OVERVIEW_PTS];
    pp_cue hc[PP_MAX_HOTCUES];
    pp_cue mc[PP_MAX_HOTCUES];
    pp_phrase ph[PP_MAX_PHRASES];
    memset(ph, 0, sizeof(ph));

    int ok = (fread(ov, sizeof(ov), 1, f) == 1) &&
             (fread(hc, sizeof(hc), 1, f) == 1) &&
             (fread(mc, sizeof(mc), 1, f) == 1);
    if (ok && hdr.phrase_count > 0)
        ok = (fread(ph, sizeof(pp_phrase), hdr.phrase_count, f) == hdr.phrase_count);
    pp_wf_sample *wf = ok ? malloc((size_t)hdr.wf_len * sizeof(pp_wf_sample)) : NULL;
    if (ok && wf)
        ok = (fread(wf, sizeof(pp_wf_sample), hdr.wf_len, f) == hdr.wf_len);
    else
        ok = 0;
    fclose(f);

    if (!ok) { free(wf); return 0; }

    pp_deck *dk = &app->decks[d];
    pthread_mutex_lock(&dk->lock);
    free(dk->wf_detail);
    dk->wf_detail = wf;
    dk->wf_len = hdr.wf_len;
    dk->wf_cap = hdr.wf_len;
    memcpy(dk->overview, ov, sizeof(ov));
    if (dk->native_bpm < 40.0 && hdr.native_bpm >= 40.0) {
        dk->native_bpm = hdr.native_bpm;
        dk->bpm = hdr.native_bpm;
    }
    if (dk->first_beat_ms == 0 && hdr.first_beat_ms > 0) dk->first_beat_ms = hdr.first_beat_ms;
    if (!dk->key_str[0] && hdr.key_str[0]) {
        snprintf(dk->key_str, sizeof(dk->key_str), "%s", hdr.key_str);
        dk->camelot_num = hdr.camelot_num;
        dk->camelot_minor = hdr.camelot_minor;
    }
    /* Restore saved hotcues only if track had none from Rekordbox/Engine DJ */
    int has_hc = 0;
    for (int i = 0; i < PP_MAX_HOTCUES; i++) if (dk->hotcues[i].active) has_hc = 1;
    if (!has_hc && app->settings.hotcue_autoload) memcpy(dk->hotcues, hc, sizeof(hc));
    if (dk->mem_cue_count == 0) {
        memcpy(dk->mem_cues, mc, sizeof(mc));
        dk->mem_cue_count = (int)hdr.mem_cue_count;
    }
    dk->phrase_count = (int)hdr.phrase_count;
    if (hdr.phrase_count > 0) memcpy(dk->phrases, ph, hdr.phrase_count * sizeof(pp_phrase));
    dk->cached = 1;
    dk->analyzing = 0;
    dk->analyze_progress = 1.0f;
    pthread_mutex_unlock(&dk->lock);
    return 1;
}

void pp_dsp_load_settings(pp_app *app) {
    char root[PP_PATH_MAX], path[PP_PATH_MAX + 64];
    get_data_root(app, root, sizeof(root));
    snprintf(path, sizeof(path), "%s/settings.cfg", root);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char k[64];
        float v = 0.0f;
        if (sscanf(line, "%63[^=]=%f", k, &v) != 2) continue;
        if (strcmp(k, "wf_mode") == 0) app->settings.wf_mode = (int)v;
        else if (strcmp(k, "four_deck_view") == 0) app->settings.four_deck_view = (int)v;
        else if (strcmp(k, "phase_mode") == 0) app->settings.phase_mode = (int)v;
        else if (strcmp(k, "time_remain") == 0) app->settings.time_remain = (int)v;
        else if (strcmp(k, "eq_iso_mode") == 0) { app->settings.eq_iso_mode = (int)v; app->mixer.eq_iso_mode = (int)v; }
        else if (strcmp(k, "xfader_curve") == 0) { app->settings.xfader_curve = (int)v; app->mixer.xfader_curve = (int)v; }
        else if (strcmp(k, "ch_fader_curve") == 0) { app->settings.ch_fader_curve = (int)v; app->mixer.ch_fader_curve = (int)v; }
        else if (strcmp(k, "default_range") == 0) app->settings.default_range = (int)v;
        else if (strcmp(k, "quantize_default") == 0) app->settings.quantize_default = (int)v;
        else if (strcmp(k, "quantize_div") == 0) app->settings.quantize_div = (int)v;
        else if (strcmp(k, "auto_cue") == 0) app->settings.auto_cue = (int)v;
        else if (strcmp(k, "auto_cue_db") == 0) app->settings.auto_cue_db = (int)v;
        else if (strcmp(k, "auto_analyze") == 0) app->settings.auto_analyze = (int)v;
        else if (strcmp(k, "limiter_on") == 0) app->settings.limiter_on = (int)v;
        else if (strcmp(k, "play_lock") == 0) app->settings.play_lock = (int)v;
        else if (strcmp(k, "jog_feel") == 0) app->settings.jog_feel = (int)v;
        else if (strcmp(k, "wf_zoom") == 0) app->settings.wf_zoom = (int)v;
        else if (strcmp(k, "wf_speed") == 0) app->settings.wf_speed = (int)v;
        else if (strcmp(k, "bpm_decimal_2") == 0) app->settings.bpm_decimal_2 = (int)v;
        else if (strcmp(k, "sync_mode_beat") == 0) app->settings.sync_mode_beat = (int)v;
        else if (strcmp(k, "slip_flash") == 0) app->settings.slip_flash = (int)v;
        else if (strcmp(k, "auto_standby") == 0) app->settings.auto_standby = (int)v;
        else if (strcmp(k, "sort_mode") == 0) app->settings.sort_mode = (int)v;
        else if (strcmp(k, "match_mode") == 0) app->settings.match_mode = (int)v;
        else if (strcmp(k, "hp_mono") == 0) app->mixer.hp_mono = (int)v;
        else if (strcmp(k, "peak_hold") == 0) app->mixer.peak_hold = (int)v;
        else if (strcmp(k, "master_att_db") == 0) app->mixer.master_att_db = v;
        else if (strcmp(k, "mic_talkover") == 0) app->mixer.mic_talkover = (int)v;
        else if (strcmp(k, "mic_talkover_db") == 0) app->mixer.mic_talkover_db = v;
        else if (strcmp(k, "mic_echo") == 0) app->mixer.mic_echo = clampf(v, 0.0f, 1.0f);
        else if (strcmp(k, "vinyl_start_s") == 0) app->settings.vinyl_start_s = clampf(v, 0.0f, 2.0f);
        else if (strcmp(k, "vinyl_brake_s") == 0) app->settings.vinyl_brake_s = clampf(v, 0.0f, 2.5f);
        else if (strcmp(k, "pl_bank_0") == 0) app->settings.playlist_bank[0] = (int)v;
        else if (strcmp(k, "pl_bank_1") == 0) app->settings.playlist_bank[1] = (int)v;
        else if (strcmp(k, "pl_bank_2") == 0) app->settings.playlist_bank[2] = (int)v;
        else if (strcmp(k, "pl_bank_3") == 0) app->settings.playlist_bank[3] = (int)v;
        else if (strcmp(k, "theme_mode") == 0) app->settings.theme_mode = ((int)v) ? 1 : 0;
        else if (strcmp(k, "key_display_mode") == 0) app->settings.key_display_mode = ((int)v) % 3;
        else if (strcmp(k, "perf_fast_render") == 0) app->settings.perf_fast_render = ((int)v) ? 1 : 0;
        else if (strcmp(k, "master_mono") == 0) app->mixer.master_mono = ((int)v) ? 1 : 0;
        else if (strcmp(k, "link_cue_vol") == 0) app->mixer.link_cue_vol = clampf(v, 0.0f, 1.0f);
        else if (strcmp(k, "limiter_thresh_db") == 0) app->settings.limiter_thresh_db = clampf(v, -12.0f, 0.0f);
        else if (strcmp(k, "comp_on") == 0) app->settings.comp_on = ((int)v) ? 1 : 0;
        else if (strcmp(k, "comp_thresh_db") == 0) app->settings.comp_thresh_db = clampf(v, -24.0f, -1.0f);
        else if (strcmp(k, "comp_ratio") == 0) app->settings.comp_ratio = clampf(v, 1.5f, 8.0f);
        else if (strcmp(k, "comp_makeup_db") == 0) app->settings.comp_makeup_db = clampf(v, 0.0f, 6.0f);
        else if (strcmp(k, "enhancer_on") == 0) app->settings.enhancer_on = ((int)v) ? 1 : 0;
        else if (strcmp(k, "enhancer_amount") == 0) app->settings.enhancer_amount = clampf(v, 0.0f, 1.0f);
        else if (strcmp(k, "auto_gain_on") == 0) app->settings.auto_gain_on = ((int)v) ? 1 : 0;
        else if (strcmp(k, "rb_ctrl_mode") == 0) {
            int rm = (int)v;
            app->settings.rb_ctrl_mode = (rm >= 0 && rm < PP_RB_CTRL_COUNT) ? rm : 0;
        }
        else if (strcmp(k, "sftp_port") == 0) {
            int pt = (int)v;
            app->settings.sftp_port = (pt >= 1 && pt <= 65535) ? pt : 22;
        }
        else if (strcmp(k, "sftp_rw") == 0) app->settings.sftp_rw = ((int)v) ? 1 : 0;
        else if (strcmp(k, "default_beatjump_idx") == 0) {
            int bi = (int)v;
            app->settings.default_beatjump_idx = (bi >= 0 && bi < 8) ? bi : 3;
        }
        else if (strcmp(k, "xf_contour") == 0) app->mixer.xf_contour = (int)clampf(v, 0.0f, 100.0f);
        else if (strcmp(k, "fader_start_l") == 0) app->mixer.fader_start_l = ((int)v) ? 1 : 0;
        else if (strcmp(k, "fader_start_r") == 0) app->mixer.fader_start_r = ((int)v) ? 1 : 0;
        else if (strcmp(k, "zone_mode") == 0) app->mixer.zone_mode = ((int)v) % 3;
        else if (strcmp(k, "zone_vol") == 0) app->mixer.zone_vol = clampf(v, 0.0f, 1.0f);
        else if (strcmp(k, "smart_cue") == 0) app->settings.smart_cue = ((int)v) ? 1 : 0;
        else if (strcmp(k, "play_mode_cont") == 0) app->settings.play_mode_cont = ((int)v) ? 1 : 0;
        else if (strcmp(k, "hotcue_autoload") == 0) app->settings.hotcue_autoload = ((int)v) ? 1 : 0;
        else if (strcmp(k, "emergency_loop") == 0) app->settings.emergency_loop = ((int)v) ? 1 : 0;
        else if (strcmp(k, "lang") == 0) app->settings.lang = ((int)v) ? PP_LANG_PL : PP_LANG_EN;
    }
    for (int d = 0; d < PP_MAX_DECKS; d++)
        app->decks[d].time_remain = app->settings.time_remain;
    fclose(f);
}

void pp_dsp_save_settings(pp_app *app) {
    char root[PP_PATH_MAX], path[PP_PATH_MAX + 64], tmp[PP_PATH_MAX + 80];
    get_data_root(app, root, sizeof(root));
    mkdir_p(root);
    snprintf(path, sizeof(path), "%s/settings.cfg", root);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "wf_mode=%d\nfour_deck_view=%d\nphase_mode=%d\ntime_remain=%d\n"
               "eq_iso_mode=%d\nxfader_curve=%d\nch_fader_curve=%d\ndefault_range=%d\n"
               "quantize_default=%d\nquantize_div=%d\nauto_cue=%d\nauto_cue_db=%d\n"
               "auto_analyze=%d\nlimiter_on=%d\nplay_lock=%d\njog_feel=%d\n"
               "wf_zoom=%d\nwf_speed=%d\nbpm_decimal_2=%d\nsync_mode_beat=%d\n"
               "slip_flash=%d\nauto_standby=%d\nsort_mode=%d\nmatch_mode=%d\n"
               "hp_mono=%d\npeak_hold=%d\nmaster_att_db=%.1f\n"
               "mic_talkover=%d\nmic_talkover_db=%.1f\nmic_echo=%.2f\n"
               "vinyl_start_s=%.2f\nvinyl_brake_s=%.2f\n"
               "pl_bank_0=%d\npl_bank_1=%d\npl_bank_2=%d\npl_bank_3=%d\n"
               "theme_mode=%d\nkey_display_mode=%d\nperf_fast_render=%d\n"
               "master_mono=%d\nlink_cue_vol=%.2f\nlimiter_thresh_db=%.1f\n"
               "comp_on=%d\ncomp_thresh_db=%.1f\ncomp_ratio=%.1f\ncomp_makeup_db=%.1f\n"
               "enhancer_on=%d\nenhancer_amount=%.2f\nauto_gain_on=%d\n"
               "rb_ctrl_mode=%d\nsftp_port=%d\nsftp_rw=%d\n"
               "default_beatjump_idx=%d\nxf_contour=%d\nfader_start_l=%d\nfader_start_r=%d\n"
               "zone_mode=%d\nzone_vol=%.2f\nsmart_cue=%d\n"
               "play_mode_cont=%d\nhotcue_autoload=%d\nemergency_loop=%d\nlang=%d\n",
            app->settings.wf_mode, app->settings.four_deck_view, app->settings.phase_mode,
            app->settings.time_remain, app->mixer.eq_iso_mode, app->mixer.xfader_curve,
            app->mixer.ch_fader_curve, app->settings.default_range,
            app->settings.quantize_default, app->settings.quantize_div,
            app->settings.auto_cue, app->settings.auto_cue_db,
            app->settings.auto_analyze, app->settings.limiter_on, app->settings.play_lock,
            app->settings.jog_feel, app->settings.wf_zoom, app->settings.wf_speed,
            app->settings.bpm_decimal_2, app->settings.sync_mode_beat,
            app->settings.slip_flash, app->settings.auto_standby,
            app->settings.sort_mode, app->settings.match_mode,
            app->mixer.hp_mono, app->mixer.peak_hold, app->mixer.master_att_db,
            app->mixer.mic_talkover, app->mixer.mic_talkover_db, app->mixer.mic_echo,
            app->settings.vinyl_start_s, app->settings.vinyl_brake_s,
            app->settings.playlist_bank[0], app->settings.playlist_bank[1],
            app->settings.playlist_bank[2], app->settings.playlist_bank[3],
            app->settings.theme_mode, app->settings.key_display_mode,
            app->settings.perf_fast_render, app->mixer.master_mono,
            app->mixer.link_cue_vol, app->settings.limiter_thresh_db,
            app->settings.comp_on, app->settings.comp_thresh_db,
            app->settings.comp_ratio, app->settings.comp_makeup_db,
            app->settings.enhancer_on, app->settings.enhancer_amount,
            app->settings.auto_gain_on, app->settings.rb_ctrl_mode,
            app->settings.sftp_port > 0 ? app->settings.sftp_port : 22,
            app->settings.sftp_rw,
            app->settings.default_beatjump_idx, app->mixer.xf_contour,
            app->mixer.fader_start_l, app->mixer.fader_start_r,
            app->mixer.zone_mode, app->mixer.zone_vol,
            app->settings.smart_cue,
            app->settings.play_mode_cont, app->settings.hotcue_autoload,
            app->settings.emergency_loop, app->settings.lang);
    fclose(f);
    rename(tmp, path);
}

static int resolve_history_dir(pp_app *app, int preferred_drv, char *out_dir, size_t cap, int *used_drv_out) {
    if (used_drv_out) *used_drv_out = -1;
    if (preferred_drv >= 0 &&
        pp_drives_ensure_openplatter(app, preferred_drv, "history", out_dir, cap) == 0) {
        if (used_drv_out) *used_drv_out = preferred_drv;
        return 0;
    }
    int wdrv = pp_drives_pick_writable(app);
    if (wdrv >= 0 &&
        pp_drives_ensure_openplatter(app, wdrv, "history", out_dir, cap) == 0) {
        if (used_drv_out) *used_drv_out = wdrv;
        return 0;
    }
    char root[PP_PATH_MAX];
    get_data_root(app, root, sizeof(root));
    snprintf(out_dir, cap, "%s", root);
    mkdir_p(out_dir);
    return 1; /* fallback to internal /data/openplatter */
}

static void write_history_to_path(const pp_app *app, const char *path) {
    char tmp[PP_PATH_MAX + 96];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < app->history_count; i++) {
        const pp_history_entry *e = &app->history[i];
        fprintf(f, "%u\t%s\t%u\t%.2f\t%s\t%u\t%s\t%s\n",
                e->track_id, e->timestamp[0] ? e->timestamp : "--:--",
                (unsigned)e->deck, e->bpm, e->key_str[0] ? e->key_str : "--",
                e->duration_s, e->title, e->artist);
    }
    fflush(f);
    (void)fsync(fileno(f));
    fclose(f);
    rename(tmp, path);
}

static void append_history_entry_file(const char *path, const pp_history_entry *e) {
    FILE *f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "%u\t%s\t%u\t%.2f\t%s\t%u\t%s\t%s\n",
            e->track_id, e->timestamp[0] ? e->timestamp : "--:--",
            (unsigned)e->deck, e->bpm, e->key_str[0] ? e->key_str : "--",
            e->duration_s, e->title, e->artist);
    fflush(f);
    (void)fsync(fileno(f));
    fclose(f);
}

static void save_history_file(pp_app *app) {
    int wrote_any_drive = 0;
    for (int i = 0; i < app->drive_count; i++) {
        if (!app->drives[i].mounted || !app->drives[i].op_writable) continue;
        char hdir[PP_PATH_MAX + 64], path[PP_PATH_MAX + 96];
        if (pp_drives_ensure_openplatter(app, i, "history", hdir, sizeof(hdir)) == 0) {
            snprintf(path, sizeof(path), "%s/history.txt", hdir);
            write_history_to_path(app, path);
            app->drives[i].has_op_history = 1;
            wrote_any_drive = 1;
        }
    }
    if (!wrote_any_drive) {
        char root[PP_PATH_MAX], path[PP_PATH_MAX + 64];
        get_data_root(app, root, sizeof(root));
        mkdir_p(root);
        snprintf(path, sizeof(path), "%s/history.txt", root);
        write_history_to_path(app, path);
    }
}

static int history_load_one_file(pp_app *app, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int added = 0;
    char line[PP_STR_MAX * 2 + 96];
    while (fgets(line, sizeof(line), f) && app->history_count < PP_MAX_HISTORY) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
        if (l == 0) continue;
        char *cols[8] = {0};
        int nc = 0;
        char *p = line;
        cols[nc++] = p;
        while (nc < 8 && (p = strchr(p, '\t')) != NULL) {
            *p++ = '\0';
            cols[nc++] = p;
        }
        pp_history_entry e;
        memset(&e, 0, sizeof(e));
        e.track_id = (uint32_t)strtoul(cols[0], NULL, 10);
        if (nc >= 8) {
            snprintf(e.timestamp, sizeof(e.timestamp), "%s", cols[1]);
            e.deck = (uint8_t)(atoi(cols[2]) & 3);
            e.bpm = atof(cols[3]);
            snprintf(e.key_str, sizeof(e.key_str), "%s", strcmp(cols[4], "--") == 0 ? "" : cols[4]);
            e.duration_s = (uint32_t)strtoul(cols[5], NULL, 10);
            snprintf(e.title, sizeof(e.title), "%s", cols[6]);
            snprintf(e.artist, sizeof(e.artist), "%s", cols[7]);
        } else if (nc >= 2) {
            snprintf(e.timestamp, sizeof(e.timestamp), "--:--");
            snprintf(e.title, sizeof(e.title), "%s", cols[1]);
            snprintf(e.artist, sizeof(e.artist), "%s", nc >= 3 ? cols[2] : "");
        } else {
            continue;
        }
        /* Deduplicate identical entries when merging history from multiple drives */
        int dup = 0;
        for (int k = 0; k < app->history_count; k++) {
            if (strcmp(app->history[k].title, e.title) == 0 &&
                strcmp(app->history[k].artist, e.artist) == 0 &&
                strcmp(app->history[k].timestamp, e.timestamp) == 0 &&
                app->history[k].deck == e.deck) {
                dup = 1;
                break;
            }
        }
        if (!dup) {
            app->history[app->history_count++] = e;
            added++;
        }
    }
    fclose(f);
    return added;
}

void pp_dsp_load_history(pp_app *app) {
    app->history_count = 0;
    int from_drives = 0;
    /* Load play history from every mounted drive's <mount>/openplatter/history/history.txt */
    for (int i = 0; i < app->drive_count; i++) {
        if (!app->drives[i].mounted || !app->drives[i].mount_path[0]) continue;
        char path[PP_PATH_MAX + 96];
        snprintf(path, sizeof(path), "%s/openplatter/history/history.txt", app->drives[i].mount_path);
        int n = history_load_one_file(app, path);
        if (n > 0) {
            app->drives[i].has_op_history = 1;
            from_drives += n;
        }
    }
    /* Fallback to internal /data/openplatter/history.txt ONLY if no drive history exists */
    if (from_drives == 0) {
        char root[PP_PATH_MAX], path[PP_PATH_MAX + 64];
        get_data_root(app, root, sizeof(root));
        snprintf(path, sizeof(path), "%s/history.txt", root);
        (void)history_load_one_file(app, path);
    }
}

void pp_dsp_record_history(pp_app *app, int deck_idx, uint32_t track_id, const char *title, const char *artist) {
    if (!title || !title[0]) return;
    if (app->history_count > 0 &&
        strcmp(app->history[app->history_count - 1].title, title) == 0 &&
        strcmp(app->history[app->history_count - 1].artist, artist ? artist : "") == 0) {
        return;
    }
    if (app->history_count >= PP_MAX_HISTORY) {
        memmove(&app->history[0], &app->history[1], (PP_MAX_HISTORY - 1) * sizeof(pp_history_entry));
        app->history_count = PP_MAX_HISTORY - 1;
    }
    pp_history_entry *e = &app->history[app->history_count++];
    memset(e, 0, sizeof(*e));
    e->track_id = track_id;
    snprintf(e->title, sizeof(e->title), "%s", title);
    snprintf(e->artist, sizeof(e->artist), "%s", artist ? artist : "");
    e->deck = (uint8_t)(deck_idx >= 0 ? (deck_idx & 3) : 0);
    const char *track_path = NULL;
    if (deck_idx >= 0 && deck_idx < PP_MAX_DECKS) {
        const pp_deck *dk = &app->decks[deck_idx];
        e->bpm = dk->bpm > 1.0 ? dk->bpm : dk->native_bpm;
        char ktmp[12];
        memcpy(ktmp, dk->key_str, sizeof(ktmp));
        ktmp[sizeof(ktmp) - 1] = '\0';
        snprintf(e->key_str, sizeof(e->key_str), "%s", ktmp);
        uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
        e->duration_s = dk->total_frames > 0 ? dk->total_frames / sr : 0;
        if (dk->path[0]) track_path = dk->path;
    }
    if (!track_path && track_id < (uint32_t)app->track_count && app->tracks[track_id].path[0])
        track_path = app->tracks[track_id].path;
    time_t now = time(NULL);
    struct tm *tmv = localtime(&now);
    if (tmv) snprintf(e->timestamp, sizeof(e->timestamp), "%02d:%02d", tmv->tm_hour, tmv->tm_min);
    else snprintf(e->timestamp, sizeof(e->timestamp), "--:--");

    pp_library_mark_played(app, track_id);

    /* Save directly into <owning_drive>/openplatter/history/history.txt (or primary writable drive).
     * Appends cleanly so unplugging/moving a drive keeps multi-session history intact! */
    int pref_drv = track_path ? pp_drives_find_for_path(app, track_path) : -1;
    char hdir[PP_PATH_MAX + 64], path[PP_PATH_MAX + 96];
    int used_drv = -1;
    resolve_history_dir(app, pref_drv, hdir, sizeof(hdir), &used_drv);
    snprintf(path, sizeof(path), "%s/history.txt", hdir);
    append_history_entry_file(path, e);
    if (used_drv >= 0) app->drives[used_drv].has_op_history = 1;
}

void pp_dsp_history_delete(pp_app *app, int idx) {
    if (idx < 0 || idx >= app->history_count) return;
    if (idx + 1 < app->history_count) {
        memmove(&app->history[idx], &app->history[idx + 1],
                (size_t)(app->history_count - idx - 1) * sizeof(pp_history_entry));
    }
    app->history_count--;
    save_history_file(app);
    set_toast(app, app->settings.lang == PP_LANG_PL ? "Usunieto wpis historii" : "History entry deleted");
}

void pp_dsp_history_clear(pp_app *app) {
    app->history_count = 0;
    app->history_scroll = 0;
    save_history_file(app);
    set_toast(app, app->settings.lang == PP_LANG_PL ? "Historia wyczyszczona" : "Play History cleared");
}

int pp_dsp_history_export_m3u(pp_app *app, char *out_path, size_t cap) {
    char exp_dir[PP_PATH_MAX + 64], fpath[PP_PATH_MAX + 128];
    int used_drv = -1;
    int is_fb = resolve_history_dir(app, -1, exp_dir, sizeof(exp_dir), &used_drv);
    if (is_fb) {
        char root[PP_PATH_MAX];
        get_data_root(app, root, sizeof(root));
        snprintf(exp_dir, sizeof(exp_dir), "%s/exports", root);
        mkdir_p(exp_dir);
    }
    time_t now = time(NULL);
    struct tm *tmv = localtime(&now);
    if (tmv) {
        snprintf(fpath, sizeof(fpath), "%s/openplatter_set_%04d%02d%02d_%02d%02d.m3u8",
                 exp_dir, tmv->tm_year + 1900, tmv->tm_mon + 1, tmv->tm_mday, tmv->tm_hour, tmv->tm_min);
    } else {
        snprintf(fpath, sizeof(fpath), "%s/openplatter_history.m3u8", exp_dir);
    }
    FILE *f = fopen(fpath, "w");
    if (!f) return -1;
    fprintf(f, "#EXTM3U\n#PLAYLIST:OpenPlatter Set History\n");
    for (int i = 0; i < app->history_count; i++) {
        const pp_history_entry *e = &app->history[i];
        fprintf(f, "#EXTINF:%u,%s - %s [%.2f BPM %s D%d %s]\n",
                e->duration_s, e->artist, e->title, e->bpm,
                e->key_str[0] ? e->key_str : "--", (int)e->deck + 1, e->timestamp);
        if (e->track_id < (uint32_t)app->track_count && app->tracks[e->track_id].path[0])
            fprintf(f, "%s\n", app->tracks[e->track_id].path);
        else
            fprintf(f, "# %s - %s\n", e->artist, e->title);
    }
    fflush(f);
    (void)fsync(fileno(f));
    fclose(f);
    if (out_path && cap > 0) snprintf(out_path, cap, "%s", fpath);
    app->last_export_ok = 1;
    snprintf(app->last_export_path, sizeof(app->last_export_path), "%s", fpath);
    char msg[128];
    if (used_drv >= 0) {
        snprintf(msg, sizeof(msg),
                 app->settings.lang == PP_LANG_PL ? "Zapisano %d utworow w %s/openplatter/history" : "Exported %d tracks to %s/openplatter/history",
                 app->history_count, app->drives[used_drv].label);
    } else {
        snprintf(msg, sizeof(msg),
                 app->settings.lang == PP_LANG_PL ? "Zapisano %d utworow w /data/openplatter/exports" : "Exported %d tracks to /data/openplatter/exports",
                 app->history_count);
    }
    set_toast(app, msg);
    return 0;
}

/* =========================================================================
 * Fast Camelot Key Estimator (12-bin Goertzel chroma + Krumhansl profiles)
 * Runs ONLY when a raw USB/WAV track has no key metadata.
 * ========================================================================= */
static void estimate_camelot_key(pp_deck *dk) {
    if (dk->key_str[0] || !dk->pcm || dk->pcm_frames < 4096) return;
    static const double k_maj[12] = { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 };
    static const double k_min[12] = { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
    static const char *const k_cam_maj[12] = { "8B","3B","10B","5B","12B","7B","2B","9B","4B","11B","6B","1B" };
    static const char *const k_cam_min[12] = { "5A","12A","7A","2A","9A","4A","11A","6A","1A","8A","3A","10A" };
    static const double k_pc_hz[12] = {
        261.63, 277.18, 293.66, 311.13, 329.63, 349.23,
        369.99, 392.00, 415.30, 440.00, 466.16, 493.88
    };
    double sr = dk->pcm_rate ? (double)dk->pcm_rate : 44100.0;
    double chroma[12] = {0};
    /* Analyze up to 16 evenly spaced 4096-sample windows across two octaves (C3..B4)
     * so bass/root fundamentals accurately distinguish minor (e.g. A minor 8A) from relative major. */
    uint32_t win = 4096;
    int hops = 16;
    if (dk->pcm_frames < win) win = 2048;
    if (dk->pcm_frames < win) return;
    double coeff_hi[12], coeff_lo[12];
    for (int p = 0; p < 12; p++) {
        coeff_hi[p] = 2.0 * cos(2.0 * M_PI * k_pc_hz[p] / sr);
        coeff_lo[p] = 2.0 * cos(2.0 * M_PI * (k_pc_hz[p] * 0.5) / sr);
    }

    for (int h = 0; h < hops; h++) {
        uint32_t base = (uint32_t)(((uint64_t)h * (dk->pcm_frames - win)) / (uint64_t)(hops > 1 ? hops - 1 : 1));
        for (int p = 0; p < 12; p++) {
            double s1h = 0.0, s2h = 0.0, ch = coeff_hi[p];
            double s1l = 0.0, s2l = 0.0, cl = coeff_lo[p];
            for (uint32_t i = 0; i < win; i++) {
                double x = ((double)dk->pcm[(base + i) * 2] + (double)dk->pcm[(base + i) * 2 + 1]) / 65536.0;
                double s0h = x + ch * s1h - s2h; s2h = s1h; s1h = s0h;
                double s0l = x + cl * s1l - s2l; s2l = s1l; s1l = s0l;
            }
            double mh = s1h * s1h + s2h * s2h - ch * s1h * s2h;
            double ml = s1l * s1l + s2l * s2l - cl * s1l * s2l;
            if (mh > 0.0) chroma[p] += sqrt(mh);
            if (ml > 0.0) chroma[p] += sqrt(ml) * 1.15; /* emphasize bass root */
        }
    }
    double best = -1e18;
    int best_pc = 0, best_min = 1;
    for (int root = 0; root < 12; root++) {
        double smaj = 0.0, smin = 0.0;
        for (int i = 0; i < 12; i++) {
            double v = chroma[(root + i) % 12];
            smaj += v * k_maj[i];
            smin += v * k_min[i];
        }
        if (smaj > best) { best = smaj; best_pc = root; best_min = 0; }
        if (smin > best) { best = smin; best_pc = root; best_min = 1; }
    }
    const char *lbl = best_min ? k_cam_min[best_pc] : k_cam_maj[best_pc];
    snprintf(dk->key_str, sizeof(dk->key_str), "%s", lbl);
    pp_parse_camelot(dk->key_str, &dk->camelot_num, &dk->camelot_minor);
}

/* =========================================================================
 * Ultra-fast 3-Band Waveform + BPM + First-Beat + Key + Phrase Analyzer
 * ========================================================================= */
static void analyze_pcm_fast(pp_deck *dk) {
    if (!dk->pcm || dk->pcm_frames == 0) return;
    uint32_t sr = dk->pcm_rate ? dk->pcm_rate : 44100;
    uint32_t win = sr / PP_WF_RATE_HZ; /* ~294 samples @ 44.1 kHz */
    if (win < 64) win = 64;
    size_t n_pts = dk->pcm_frames / win;
    if (n_pts > PP_WF_MAX_SAMPLES) n_pts = PP_WF_MAX_SAMPLES;
    if (n_pts == 0) return;

    pp_wf_sample *wf = malloc(n_pts * sizeof(pp_wf_sample));
    if (!wf) return;

    float lp = 0.0f, hp = 0.0f;
    float *flux = calloc(n_pts, sizeof(float));
    float prev_low = 0.0f;
    float peak_low = 0.01f, peak_mid = 0.01f, peak_hi = 0.01f;

    for (size_t i = 0; i < n_pts; i++) {
        uint32_t base = (uint32_t)(i * win);
        float sl = 0.0f, sm = 0.0f, sh = 0.0f;
        for (uint32_t k = 0; k < win && base + k < dk->pcm_frames; k++) {
            float l = (float)dk->pcm[(base + k) * 2] / 32768.0f;
            float r = (float)dk->pcm[(base + k) * 2 + 1] / 32768.0f;
            float m = 0.5f * (l + r);
            lp += 0.032f * (m - lp);       /* ~220 Hz low */
            hp += 0.34f * (m - hp);        /* ~2.8 kHz high split */
            float hi = m - hp;
            float mid = hp - lp;
            sl += lp * lp;
            sm += mid * mid;
            sh += hi * hi;
        }
        float rl = sqrtf(sl / (float)win);
        float rm = sqrtf(sm / (float)win);
        float rh = sqrtf(sh / (float)win);
        if (rl > peak_low) peak_low = rl;
        if (rm > peak_mid) peak_mid = rm;
        if (rh > peak_hi)  peak_hi  = rh;
        wf[i].low  = (uint8_t)clampf(rl * 120.0f, 0.0f, 31.0f);
        wf[i].mid  = (uint8_t)clampf(rm * 150.0f, 0.0f, 31.0f);
        wf[i].high = (uint8_t)clampf(rh * 190.0f, 0.0f, 31.0f);
        if (flux) {
            float d = rl - prev_low;
            flux[i] = d > 0.0f ? d : 0.0f;
            prev_low = rl;
        }
        if ((i & 4095) == 0) dk->analyze_progress = (float)i / (float)n_pts;
    }

    /* Normalize waveform cleanly so quiet USB tracks look sharp like Rekordbox */
    float gl = 30.0f / (peak_low * 120.0f > 1.0f ? peak_low * 120.0f : 1.0f);
    float gm = 29.0f / (peak_mid * 150.0f > 1.0f ? peak_mid * 150.0f : 1.0f);
    float gh = 26.0f / (peak_hi  * 190.0f > 1.0f ? peak_hi  * 190.0f : 1.0f);
    for (size_t i = 0; i < n_pts; i++) {
        wf[i].low  = (uint8_t)clampf((float)wf[i].low  * gl, 0.0f, 31.0f);
        wf[i].mid  = (uint8_t)clampf((float)wf[i].mid  * gm, 0.0f, 31.0f);
        wf[i].high = (uint8_t)clampf((float)wf[i].high * gh, 0.0f, 31.0f);
    }

    /* Build 400-point overview ONLY if not already supplied by Serato Overview / DB */
    int has_ov = 0;
    for (int o = 0; o < PP_WF_OVERVIEW_PTS; o++) {
        if (dk->overview[o].low || dk->overview[o].mid || dk->overview[o].high) { has_ov = 1; break; }
    }
    if (!has_ov) {
        for (int o = 0; o < PP_WF_OVERVIEW_PTS; o++) {
            size_t s0 = ((size_t)o * n_pts) / PP_WF_OVERVIEW_PTS;
            size_t s1 = ((size_t)(o + 1) * n_pts) / PP_WF_OVERVIEW_PTS;
            if (s1 <= s0) s1 = s0 + 1;
            if (s1 > n_pts) s1 = n_pts;
            uint8_t ml = 0, mm = 0, mh = 0;
            for (size_t s = s0; s < s1; s++) {
                if (wf[s].low > ml) ml = wf[s].low;
                if (wf[s].mid > mm) mm = wf[s].mid;
                if (wf[s].high > mh) mh = wf[s].high;
            }
            dk->overview[o].low = ml;
            dk->overview[o].mid = mm;
            dk->overview[o].high = mh;
        }
    }

    /* Fast bass-flux autocorrelation BPM detection (80..175 BPM) when missing */
    if (dk->native_bpm < 40.0 && flux && n_pts > PP_WF_RATE_HZ * 8) {
        size_t start = n_pts / 6;
        size_t span  = n_pts > start + PP_WF_RATE_HZ * 32 ? PP_WF_RATE_HZ * 32 : n_pts - start;
        int lag_min = (int)(PP_WF_RATE_HZ * 60.0 / 175.0);
        int lag_max = (int)(PP_WF_RATE_HZ * 60.0 / 80.0);
        double best_sc = 0.0;
        int best_lag = (int)(PP_WF_RATE_HZ * 60.0 / 128.0);
        for (int lag = lag_min; lag <= lag_max; lag++) {
            double sc = 0.0;
            for (size_t i = start; i + (size_t)lag < start + span; i += 2)
                sc += (double)flux[i] * (double)flux[i + (size_t)lag];
            if (sc > best_sc) { best_sc = sc; best_lag = lag; }
        }
        double est = (PP_WF_RATE_HZ * 60.0) / (double)best_lag;
        while (est < 85.0) est *= 2.0;
        while (est > 170.0) est *= 0.5;
        dk->native_bpm = floor(est * 2.0 + 0.5) / 2.0;
        dk->bpm = dk->native_bpm;
    }
    if (dk->native_bpm < 40.0) { dk->native_bpm = 128.0; dk->bpm = 128.0; }

    /* Detect first strong kick beat ONLY if not already supplied by RB/EDJ/Serato/VDJ grid */
    if (dk->first_beat_ms == 0 && flux && n_pts > PP_WF_RATE_HZ * 2) {
        float thresh = 0.0f;
        for (size_t i = 0; i < n_pts; i++) if (flux[i] > thresh) thresh = flux[i];
        thresh *= 0.35f;
        for (size_t i = 0; i < n_pts && i < PP_WF_RATE_HZ * 30; i++) {
            if (flux[i] >= thresh) {
                dk->first_beat_ms = (uint32_t)((i * 1000ULL) / PP_WF_RATE_HZ);
                break;
            }
        }
    }
    free(flux);

    /* Automatic phrase structure detection (INTRO / VERSE / BUILD / DROP / BREAK / OUTRO) */
    uint32_t dur_ms = (uint32_t)(((uint64_t)dk->pcm_frames * 1000ULL) / sr);
    int n_seg = 12;
    dk->phrase_count = 0;
    float seg_e[12], max_e = 0.01f;
    for (int s = 0; s < n_seg; s++) {
        size_t a = ((size_t)s * n_pts) / (size_t)n_seg;
        size_t b = ((size_t)(s + 1) * n_pts) / (size_t)n_seg;
        float sum = 0.0f;
        for (size_t i = a; i < b; i++) sum += (float)(wf[i].low * 2 + wf[i].mid);
        seg_e[s] = (b > a) ? sum / (float)(b - a) : 0.0f;
        if (seg_e[s] > max_e) max_e = seg_e[s];
    }
    for (int s = 0; s < n_seg && dk->phrase_count < PP_MAX_PHRASES; s++) {
        float rel = seg_e[s] / max_e;
        uint8_t k = PP_PH_VERSE;
        if (s == 0) k = PP_PH_INTRO;
        else if (s == n_seg - 1) k = PP_PH_OUTRO;
        else if (rel > 0.80f) k = PP_PH_DROP;
        else if (rel < 0.48f) k = PP_PH_BREAK;
        else if (s + 1 < n_seg && (seg_e[s + 1] / max_e) > 0.78f) k = PP_PH_BUILD;
        dk->phrases[dk->phrase_count++] = (pp_phrase){
            (uint32_t)(((uint64_t)s * dur_ms) / (uint64_t)n_seg),
            (uint32_t)(((uint64_t)(s + 1) * dur_ms) / (uint64_t)n_seg),
            k, (uint8_t)clampf(rel * 100.0f, 0.0f, 100.0f)
        };
    }

    if (dk->key_str[0] == '\0') estimate_camelot_key(dk);

    pthread_mutex_lock(&dk->lock);
    free(dk->wf_detail);
    dk->wf_detail = wf;
    dk->wf_len = n_pts;
    dk->wf_cap = n_pts;
    dk->analyze_progress = 1.0f;
    dk->analyzing = 0;
    pthread_mutex_unlock(&dk->lock);
}

/* Synthesize crisp visual waveform when a demo track has no file on disk */
static void generate_demo_waveform(pp_deck *dk, int seed) {
    size_t n_pts = PP_WF_RATE_HZ * 320; /* 5:20 */
    pp_wf_sample *wf = malloc(n_pts * sizeof(pp_wf_sample));
    if (!wf) return;
    double b_hz = (dk->native_bpm > 40.0 ? dk->native_bpm : 128.0) / 60.0;
    for (size_t i = 0; i < n_pts; i++) {
        double t = (double)i / (double)PP_WF_RATE_HZ;
        double beat = fmod(t * b_hz, 1.0);
        double kick = exp(-beat * 5.2);
        double hat  = exp(-fmod(t * b_hz + 0.5, 1.0) * 14.0);
        double macro = 0.78 + 0.22 * sin(t * 0.04 + seed);
        if (t < 24.0 || t > 292.0) macro = 0.42;
        else if (t > 128.0 && t < 164.0) { macro = 0.34; kick *= 0.15; }
        double vocal = 0.35 + 0.65 * fabs(sin(t * 1.9 + seed * 1.3));
        wf[i].low  = (uint8_t)clampf((float)(kick * macro * 31.0), 0.0f, 31.0f);
        wf[i].mid  = (uint8_t)clampf((float)(vocal * macro * (0.45 + 0.55 * kick) * 29.0), 0.0f, 31.0f);
        wf[i].high = (uint8_t)clampf((float)((hat * 0.85 + 0.15 * fabs(cos(t * 13.0 + seed))) * macro * 26.0), 0.0f, 31.0f);
    }
    for (int o = 0; o < PP_WF_OVERVIEW_PTS; o++) {
        size_t s = ((size_t)o * n_pts) / PP_WF_OVERVIEW_PTS;
        dk->overview[o] = wf[s];
    }
    pthread_mutex_lock(&dk->lock);
    free(dk->wf_detail);
    dk->wf_detail = wf;
    dk->wf_len = n_pts;
    dk->wf_cap = n_pts;
    dk->total_frames = (uint32_t)(320ULL * 44100ULL);
    dk->sample_rate = 44100;
    pthread_mutex_unlock(&dk->lock);

    /* Demo phrases */
    dk->phrase_count = 7;
    dk->phrases[0] = (pp_phrase){0,      24000,  PP_PH_INTRO, 40};
    dk->phrases[1] = (pp_phrase){24000,  72000,  PP_PH_VERSE, 72};
    dk->phrases[2] = (pp_phrase){72000,  96000,  PP_PH_BUILD, 85};
    dk->phrases[3] = (pp_phrase){96000,  128000, PP_PH_DROP,  98};
    dk->phrases[4] = (pp_phrase){128000, 164000, PP_PH_BREAK, 36};
    dk->phrases[5] = (pp_phrase){164000, 292000, PP_PH_DROP,  96};
    dk->phrases[6] = (pp_phrase){292000, 320000, PP_PH_OUTRO, 38};
}

void pp_dsp_populate_demo_decks(pp_app *app) {
    static const int demo_tids[4] = { 0, 1, 2, 3 };
    for (int d = 0; d < 4; d++) {
        if (demo_tids[d] >= app->track_count) continue;
        pp_track *tr = &app->tracks[demo_tids[d]];
        pp_deck *dk = &app->decks[d];
        dk->deck_idx = d;
        dk->loaded = 1;
        dk->track_id = tr->id;
        snprintf(dk->title, sizeof(dk->title), "%s", tr->title);
        snprintf(dk->artist, sizeof(dk->artist), "%s", tr->artist);
        snprintf(dk->key_str, sizeof(dk->key_str), "%s", tr->key_str);
        pp_parse_camelot(dk->key_str, &dk->camelot_num, &dk->camelot_minor);
        dk->native_bpm = tr->bpm;
        dk->bpm = tr->bpm;
        dk->master_tempo = 1;
        dk->quantize = 1;
        dk->vinyl_mode = 1;
        dk->tempo_range = PP_RANGE_10;
        dk->loop_beats = 4.0;
        dk->beatjump_beats = pp_dsp_default_beatjump(app->settings.default_beatjump_idx);
        dk->time_remain = app->settings.time_remain;
        for (int s = 0; s < 4; s++) { dk->stem_gain[s] = 1.0f; dk->stem_mute[s] = 0; }
        memcpy(dk->hotcues, tr->hotcues, sizeof(dk->hotcues));
        generate_demo_waveform(dk, d * 7 + 3);
        dk->pos_frames = (double)(d == 0 ? 96 * 44100 : (d == 1 ? 62 * 44100 : (d == 2 ? 24 * 44100 : 12 * 44100)));
        dk->slip_frames = dk->pos_frames;
        dk->playing = (d < 2) ? 1 : 0;
        dk->is_master = (d == 0);
        dk->sync_on = (d == 1);
        if (d == 1) { dk->bpm = app->decks[0].bpm; dk->pitch_pct = ((dk->bpm / dk->native_bpm) - 1.0) * 100.0; }
        dk->meter_l = d < 2 ? 0.72f : 0.0f;
        dk->meter_r = d < 2 ? 0.68f : 0.0f;
        app->mixer.fader[d] = d < 2 ? 0.92f : 0.0f;
        app->mixer.ch_meter[d] = d < 2 ? 0.78f : 0.0f;
    }
    app->master_deck = 0;
    app->mixer.pfl[1] = 1;
    app->mixer.master_meter_l = 0.80f;
    app->mixer.master_meter_r = 0.76f;
    app->decks[0].loop_active = 0;
    app->decks[0].mem_cues[0] = (pp_cue){1, 0, 24000, 0, PP_COL_AMBER, "M1"};
    app->decks[0].mem_cues[1] = (pp_cue){1, 0, 128000, 0, PP_COL_RED, "DROP"};
    app->decks[0].mem_cues[2] = (pp_cue){1, 0, 164000, 0, PP_COL_AMBER, "BRK"};
    app->decks[0].mem_cue_count = 3;
    app->decks[1].loop_active = 1;
    app->decks[1].loop_in_frames = 60U * 44100U;
    app->decks[1].loop_out_frames = (uint32_t)(60.0 * 44100.0 + (60.0 / 128.0) * 4.0 * 44100.0);
    app->decks[1].mem_cues[0] = (pp_cue){1, 0, 30000, 0, PP_COL_AMBER, "M1"};
    app->decks[1].mem_cues[1] = (pp_cue){1, 0, 96000, 0, PP_COL_RED, "M2"};
    app->decks[1].mem_cue_count = 2;
    app->decks[0].cached = 1;
    app->decks[1].cached = 1;
    app->decks[0].play_ramp = 1.0f;
    app->decks[1].play_ramp = 1.0f;
    if (app->history_count == 0 && app->track_count >= 5) {
        app->history[0] = (pp_history_entry){ 4, "", "", "8B", 126.0, 1, 356, "22:14" };
        snprintf(app->history[0].title, PP_STR_MAX, "%s", app->tracks[4].title);
        snprintf(app->history[0].artist, PP_STR_MAX, "%s", app->tracks[4].artist);
        app->history[1] = (pp_history_entry){ 2, "", "", "9A", 132.0, 0, 315, "22:20" };
        snprintf(app->history[1].title, PP_STR_MAX, "%s", app->tracks[2].title);
        snprintf(app->history[1].artist, PP_STR_MAX, "%s", app->tracks[2].artist);
        app->history[2] = (pp_history_entry){ 0, "", "", "8A", 128.0, 0, 342, "22:26" };
        snprintf(app->history[2].title, PP_STR_MAX, "%s", app->tracks[0].title);
        snprintf(app->history[2].artist, PP_STR_MAX, "%s", app->tracks[0].artist);
        app->history_count = 3;
        app->tracks[4].played = 1;
        app->tracks[2].played = 1;
        app->tracks[0].played = 1;
    }
}

/* Async loader thread */
struct load_job { pp_app *app; int deck_idx; uint32_t track_id; };

static void execute_load_track(pp_app *app, int d, uint32_t tid) {
    if (d < 0 || d >= PP_MAX_DECKS || tid >= (uint32_t)app->track_count) return;
    pp_track tr;
    pthread_mutex_lock(&app->lib_lock);
    tr = app->tracks[tid];
    pthread_mutex_unlock(&app->lib_lock);

    pp_deck *dk = &app->decks[d];
    pthread_mutex_lock(&dk->lock);
    dk->loading = 1;
    dk->analyzing = 1;
    dk->analyze_progress = 0.0f;
    dk->cached = 0;
    dk->playing = 0;
    dk->play_ramp = 0.0f;
    dk->play_accum_ms = 0;
    dk->history_logged = 0;
    dk->loop_active = 0;
    dk->slip_loop_active = 0;
    dk->slip_paused = 0;
    dk->slip_active = 0;
    dk->track_id = tid;
    snprintf(dk->title, sizeof(dk->title), "%s", tr.title);
    snprintf(dk->artist, sizeof(dk->artist), "%s", tr.artist);
    snprintf(dk->key_str, sizeof(dk->key_str), "%s", tr.key_str);
    snprintf(dk->path, sizeof(dk->path), "%s", tr.path);
    pp_parse_camelot(dk->key_str, &dk->camelot_num, &dk->camelot_minor);
    dk->native_bpm = tr.bpm;
    dk->bpm = tr.bpm;
    dk->pitch_pct = 0.0;
    dk->tempo_slider = 0.0;
    dk->pos_frames = 0.0;
    dk->slip_frames = 0.0;
    dk->first_beat_ms = tr.first_beat_ms;
    dk->main_cue_ms = tr.main_cue_ms;
    if (app->settings.hotcue_autoload)
        memcpy(dk->hotcues, tr.hotcues, sizeof(dk->hotcues));
    else
        memset(dk->hotcues, 0, sizeof(dk->hotcues));
    memcpy(dk->mem_cues, tr.mem_cues, sizeof(dk->mem_cues));
    dk->mem_cue_count = tr.mem_cue_count;
    dk->time_remain = app->settings.time_remain;
    dk->beatjump_beats = pp_dsp_default_beatjump(app->settings.default_beatjump_idx);
    dk->loaded = 1;
    g_ch[d].mt_primed = 0;
    g_ch[d].mt_wpos = 0;
    g_ch[d].mt_phase = 0.0f;
    pthread_mutex_unlock(&dk->lock);

    /* Decode PCM audio read-only from USB/SD/SATA */
    uint32_t frames = 0, rate = 44100;
    int16_t *pcm = NULL;
    const char *dot = strrchr(tr.path, '.');
    if (dot && strcasecmp(dot, ".wav") == 0)
        pcm = decode_wav_native(tr.path, &frames, &rate);
    if (!pcm && tr.path[0])
        pcm = decode_via_pipe(tr.path, &frames, &rate);

    pthread_mutex_lock(&dk->lock);
    free(dk->pcm);
    dk->pcm = pcm;
    dk->pcm_frames = frames;
    dk->pcm_cap = frames;
    dk->total_frames = frames;
    dk->sample_rate = rate;
    dk->pcm_rate = rate;
    dk->loading = 0;
    pthread_mutex_unlock(&dk->lock);

    /* Smart tag check: read ID3v2/GEOB/FLAC tags if file wasn't pre-tagged yet */
    if (tr.path[0] && (tr.bpm < 30.0 || !tr.key_str[0] || tr.first_beat_ms == 0 || !tr.has_overview_tag)) {
        pp_track tag_tr;
        memset(&tag_tr, 0, sizeof(tag_tr));
        if (pp_tags_read_file(tr.path, &tag_tr) > 0) {
            if (tr.bpm < 30.0 && tag_tr.bpm >= 30.0) tr.bpm = tag_tr.bpm;
            if (!tr.key_str[0] && tag_tr.key_str[0]) snprintf(tr.key_str, sizeof(tr.key_str), "%s", tag_tr.key_str);
            if (tr.first_beat_ms == 0 && tag_tr.first_beat_ms > 0) tr.first_beat_ms = tag_tr.first_beat_ms;
            if (!tr.has_overview_tag && tag_tr.has_overview_tag) {
                memcpy(tr.overview, tag_tr.overview, sizeof(tr.overview));
                tr.has_overview_tag = 1;
            }
            for (int c = 0; c < PP_MAX_HOTCUES; c++) {
                if (!tr.hotcues[c].active && tag_tr.hotcues[c].active)
                    tr.hotcues[c] = tag_tr.hotcues[c];
            }
        }
    }

    int reused_bpm  = (tr.bpm >= 30.0);
    int reused_key  = (tr.key_str[0] != '\0');
    int reused_grid = (tr.first_beat_ms > 0);
    int reused_ov   = tr.has_overview_tag;
    if (reused_bpm) { dk->native_bpm = tr.bpm; dk->bpm = tr.bpm; }
    if (reused_key) {
        snprintf(dk->key_str, sizeof(dk->key_str), "%s", tr.key_str);
        pp_parse_camelot(dk->key_str, &dk->camelot_num, &dk->camelot_minor);
    }
    if (reused_grid) dk->first_beat_ms = tr.first_beat_ms;
    if (reused_ov)   memcpy(dk->overview, tr.overview, sizeof(dk->overview));
    if (app->settings.hotcue_autoload) {
        for (int c = 0; c < PP_MAX_HOTCUES; c++)
            if (!dk->hotcues[c].active && tr.hotcues[c].active) dk->hotcues[c] = tr.hotcues[c];
    }

    /* Check <drive>/openplatter/cache FIRST (RO fallback /data/openplatter/cache) */
    int cache_hit = (tr.path[0] && pp_dsp_load_track_cache(app, d, tr.path));

    if (!cache_hit) {
        if (pcm && frames > 0) {
            analyze_pcm_fast(dk);
            if (tr.path[0]) pp_dsp_save_track_cache(app, d);
            if (reused_bpm || reused_key || reused_grid || reused_ov) {
                char msg[96];
                if (app->settings.lang == PP_LANG_PL)
                    snprintf(msg, sizeof(msg), "D%d: uzyto tagow (%s%s%s%s) + reszta",
                             d + 1, reused_bpm ? "BPM " : "", reused_key ? "KEY " : "",
                             reused_grid ? "GRID " : "", reused_ov ? "OV" : "");
                else
                    snprintf(msg, sizeof(msg), "D%d: reused tags (%s%s%s%s) + filled gaps",
                             d + 1, reused_bpm ? "BPM " : "", reused_key ? "KEY " : "",
                             reused_grid ? "GRID " : "", reused_ov ? "OV" : "");
                set_toast(app, msg);
            }
        } else {
            generate_demo_waveform(dk, (int)tid + d);
            dk->analyzing = 0;
        }
    }

    /* Auto-Cue to first strong kick beat (CDJ-3000 / XDJ-AZ behavior) */
    if (app->settings.auto_cue && dk->main_cue_ms == 0 && dk->first_beat_ms > 0) {
        dk->main_cue_ms = dk->first_beat_ms;
        dk->pos_frames = ((double)dk->first_beat_ms * (double)(rate ? rate : 44100)) / 1000.0;
        dk->slip_frames = dk->pos_frames;
    }

    pthread_mutex_lock(&app->lib_lock);
    if (tid < (uint32_t)app->track_count) {
        app->tracks[tid].analyzed = 1;
        app->tracks[tid].cached = (uint8_t)dk->cached;
        app->tracks[tid].bpm = dk->native_bpm;
        if (dk->key_str[0] && !app->tracks[tid].key_str[0])
            snprintf(app->tracks[tid].key_str, sizeof(app->tracks[tid].key_str), "%s", dk->key_str);
        if (frames > 0 && rate > 0)
            app->tracks[tid].duration_ms = (uint32_t)(((uint64_t)frames * 1000ULL) / rate);
        memcpy(app->tracks[tid].overview, dk->overview, sizeof(dk->overview));
        memcpy(app->tracks[tid].mem_cues, dk->mem_cues, sizeof(dk->mem_cues));
        app->tracks[tid].mem_cue_count = dk->mem_cue_count;
    }
    pthread_mutex_unlock(&app->lib_lock);
}

static void *load_thread_fn(void *arg) {
    struct load_job *job = (struct load_job *)arg;
    pp_app *app = job->app;
    int d = job->deck_idx;
    uint32_t tid = job->track_id;
    free(job);
    execute_load_track(app, d, tid);
    return NULL;
}

int pp_dsp_load_track_sync(pp_app *app, int deck_idx, uint32_t track_id) {
    if (deck_idx < 0 || deck_idx >= PP_MAX_DECKS || track_id >= (uint32_t)app->track_count)
        return -1;
    if (app->settings.play_lock && app->decks[deck_idx].loaded && app->decks[deck_idx].playing) {
        set_toast(app, "PLAY LOCK! Stop deck before loading");
        return -2;
    }
    execute_load_track(app, deck_idx, track_id);
    return 0;
}

int pp_dsp_load_track(pp_app *app, int deck_idx, uint32_t track_id) {
    if (deck_idx < 0 || deck_idx >= PP_MAX_DECKS || track_id >= (uint32_t)app->track_count)
        return -1;
    if (app->settings.play_lock && app->decks[deck_idx].loaded && app->decks[deck_idx].playing) {
        set_toast(app, "PLAY LOCK! Stop deck before loading");
        return -2;
    }
    struct load_job *job = malloc(sizeof(*job));
    if (!job) return -1;
    job->app = app;
    job->deck_idx = deck_idx;
    job->track_id = track_id;
    pthread_t th;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&th, &attr, load_thread_fn, job);
    pthread_attr_destroy(&attr);
    if (rc != 0) { free(job); return -1; }
    char msg[96];
    snprintf(msg, sizeof(msg), "Loaded Deck %d", deck_idx + 1);
    set_toast(app, msg);
    return 0;
}

/* ---- Transport & CDJ-3000 / XDJ-AZ Controls ---- */
static void update_deck_bpm(pp_deck *dk) {
    double range = pp_tempo_range_pct(dk->tempo_range);
    dk->pitch_pct = dk->tempo_slider * range;
    if (dk->pitch_pct < -95.0) dk->pitch_pct = -95.0;
    if (dk->native_bpm > 1.0)
        dk->bpm = dk->native_bpm * (1.0 + dk->pitch_pct / 100.0);
}

void pp_dsp_play_toggle(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    if (dk->playing) {
        dk->playing = 0;
        if (dk->slip_mode) {
            dk->slip_paused = 1;
            if (fabs(dk->slip_frames - dk->pos_frames) < 100.0) dk->slip_frames = dk->pos_frames;
        }
    } else {
        dk->playing = 1;
        if (dk->slip_mode && dk->slip_paused) {
            dk->pos_frames = dk->slip_frames;
            dk->slip_paused = 0;
            dk->slip_active = 0;
        } else if (!dk->slip_mode || (!dk->loop_active && !dk->censor_active)) {
            dk->slip_frames = dk->pos_frames;
            dk->slip_paused = 0;
        }
        if (app->master_deck < 0 || !app->decks[app->master_deck].playing)
            pp_dsp_set_master(app, d);
    }
}

void pp_dsp_cue_press(pp_app *app, int d, int down) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    uint32_t cue_fr = (uint32_t)(((uint64_t)dk->main_cue_ms * (dk->sample_rate ? dk->sample_rate : 44100)) / 1000ULL);
    if (down) {
        dk->cue_held = 1;
        if (!dk->playing) {
            dk->main_cue_ms = (uint32_t)((dk->pos_frames * 1000.0) / (dk->sample_rate ? dk->sample_rate : 44100));
            dk->gate_cue = 1;
        } else {
            dk->pos_frames = (double)cue_fr;
            dk->playing = 0;
            dk->slip_paused = 0;
            dk->slip_frames = dk->pos_frames;
            dk->slip_active = 0;
        }
    } else {
        dk->cue_held = 0;
        if (dk->gate_cue) {
            dk->gate_cue = 0;
            dk->pos_frames = (double)cue_fr;
            dk->slip_frames = dk->pos_frames;
        }
    }
}

void pp_dsp_seek_frac(pp_app *app, int d, double frac) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded || dk->total_frames == 0) return;
    if (frac < 0.0) frac = 0.0;
    if (frac > 0.999) frac = 0.999;
    dk->pos_frames = frac * (double)dk->total_frames;
    dk->slip_frames = dk->pos_frames;
    dk->slip_paused = 0;
    dk->slip_active = 0;
}

void pp_dsp_set_master(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    for (int i = 0; i < PP_MAX_DECKS; i++)
        app->decks[i].is_master = (i == d);
    app->master_deck = d;
}

void pp_dsp_sync_toggle(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    dk->sync_on ^= 1;
    if (dk->sync_on && app->master_deck >= 0 && app->master_deck != d) {
        pp_deck *m = &app->decks[app->master_deck];
        if (m->bpm > 30.0 && dk->native_bpm > 30.0) {
            double pct = ((m->bpm / dk->native_bpm) - 1.0) * 100.0;
            double rng = pp_tempo_range_pct(dk->tempo_range);
            if (fabs(pct) > rng) {
                dk->tempo_range = PP_RANGE_WIDE;
                rng = 100.0;
            }
            dk->tempo_slider = clampf((float)(pct / rng), -1.0f, 1.0f);
            dk->pitch_pct = pct;
            dk->bpm = m->bpm;
            /* Snap phase smoothly */
            dk->phase_pos = m->phase_pos;
        }
    }
}

void pp_dsp_key_sync(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS || app->master_deck < 0 || app->master_deck == d) return;
    pp_deck *dk = &app->decks[d];
    const pp_deck *m = &app->decks[app->master_deck];
    if (dk->camelot_num < 1 || m->camelot_num < 1) {
        set_toast(app, "Key Sync needs analyzed keys");
        return;
    }
    int diff = m->camelot_num - dk->camelot_num;
    if (diff > 6) diff -= 12;
    if (diff < -6) diff += 12;
    /* Each Camelot step = 7 semitones (mod 12 -> wrap -6..+6) */
    int semis = (diff * 7) % 12;
    if (semis > 6) semis -= 12;
    if (semis < -6) semis += 12;
    dk->key_shift = semis;
    dk->master_tempo = 1;
    char msg[64];
    snprintf(msg, sizeof(msg), "D%d Key Sync %+dst -> %s", d + 1, semis, m->key_str);
    set_toast(app, msg);
}

void pp_dsp_key_shift(pp_app *app, int d, int delta) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    int ks = dk->key_shift + delta;
    if (ks < -12) ks = -12;
    if (ks > 12) ks = 12;
    dk->key_shift = ks;
    if (ks != 0) dk->master_tempo = 1;
}

void pp_dsp_tempo_slider(pp_app *app, int d, double slider_m1_p1) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    dk->tempo_slider = slider_m1_p1 < -1.0 ? -1.0 : (slider_m1_p1 > 1.0 ? 1.0 : slider_m1_p1);
    dk->sync_on = 0;
    update_deck_bpm(dk);
}

void pp_dsp_tempo_range_cycle(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    dk->tempo_range = (dk->tempo_range + 1) % PP_RANGE_COUNT;
    update_deck_bpm(dk);
}

void pp_dsp_loop_toggle(pp_app *app, int d, double beats, int slip) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    if (dk->loop_active && fabs(dk->loop_beats - beats) < 0.01 && !slip) {
        dk->loop_active = 0;
        if (dk->slip_loop_active || dk->slip_mode) {
            dk->pos_frames = dk->slip_frames;
            if (dk->total_frames > 0 && dk->pos_frames >= (double)dk->total_frames)
                dk->pos_frames = (double)dk->total_frames - 1.0;
        }
        dk->slip_loop_active = 0;
        dk->slip_active = 0;
        return;
    }
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    double bpm = dk->bpm > 30.0 ? dk->bpm : 128.0;
    double beat_fr = (60.0 / bpm) * (double)sr;
    uint32_t in_fr = (uint32_t)dk->pos_frames;
    if (dk->quantize && beat_fr > 1.0)
        in_fr = (uint32_t)(floor(dk->pos_frames / beat_fr + 0.5) * beat_fr);
    if (!dk->slip_loop_active) dk->slip_frames = dk->pos_frames;
    dk->loop_in_frames = in_fr;
    dk->loop_out_frames = in_fr + (uint32_t)(beat_fr * beats);
    if (dk->total_frames > 0 && dk->loop_out_frames > dk->total_frames)
        dk->loop_out_frames = dk->total_frames;
    dk->loop_beats = beats;
    dk->loop_active = 1;
    dk->slip_loop_active = (slip || dk->slip_mode) ? 1 : 0;
    if (dk->slip_loop_active) dk->slip_active = 1;
}

void pp_dsp_loop_in(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    dk->loop_in_frames = (uint32_t)dk->pos_frames;
    dk->loop_in_set = 1;
    set_toast(app, "Loop IN set");
}

void pp_dsp_loop_out(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    uint32_t cur = (uint32_t)dk->pos_frames;
    if (!dk->loop_in_set) {
        pp_dsp_loop_toggle(app, d, dk->loop_beats, 0);
        return;
    }
    if (cur <= dk->loop_in_frames + 256U) return;
    dk->loop_out_frames = cur;
    dk->loop_active = 1;
    dk->loop_in_set = 0;
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    double bpm = dk->bpm > 30.0 ? dk->bpm : 128.0;
    dk->loop_beats = ((double)(dk->loop_out_frames - dk->loop_in_frames) / (double)sr) * (bpm / 60.0);
    set_toast(app, "Manual Loop ACTIVE");
}

void pp_dsp_reloop(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    if (dk->loop_active) {
        dk->loop_active = 0;
        if (dk->slip_loop_active || dk->slip_mode) {
            dk->pos_frames = dk->slip_frames;
            if (dk->total_frames > 0 && dk->pos_frames >= (double)dk->total_frames)
                dk->pos_frames = (double)dk->total_frames - 1.0;
            set_toast(app, app->settings.lang == PP_LANG_PL ? "SLIP: powrot po petli" : "SLIP: Loop EXIT");
        } else {
            set_toast(app, "Loop EXIT");
        }
        dk->slip_loop_active = 0;
        dk->slip_active = 0;
    } else if (dk->loop_out_frames > dk->loop_in_frames) {
        if (dk->slip_mode) {
            dk->slip_frames = dk->pos_frames;
            dk->slip_loop_active = 1;
            dk->slip_active = 1;
        }
        dk->loop_active = 1;
        set_toast(app, dk->slip_mode ? "SLIP RELOOP ACTIVE" : "RELOOP ACTIVE");
    } else {
        pp_dsp_loop_toggle(app, d, dk->loop_beats, dk->slip_mode);
    }
}

void pp_dsp_loop_scale(pp_app *app, int d, double factor) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    double nb = dk->loop_beats * factor;
    if (nb < 0.125) nb = 0.125;
    if (nb > 32.0) nb = 32.0;
    dk->loop_beats = nb;
    if (dk->loop_active) {
        uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
        double bpm = dk->bpm > 30.0 ? dk->bpm : 128.0;
        dk->loop_out_frames = dk->loop_in_frames + (uint32_t)((60.0 / bpm) * nb * (double)sr);
    }
}

void pp_dsp_beatjump(pp_app *app, int d, double beats) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    double bpm = dk->bpm > 30.0 ? dk->bpm : 128.0;
    double delta = (60.0 / bpm) * beats * (double)sr;
    double np = dk->pos_frames + delta;
    if (np < 0.0) np = 0.0;
    if (dk->total_frames > 0 && np >= (double)dk->total_frames) np = (double)dk->total_frames - 1.0;
    dk->pos_frames = np;
    if (!dk->slip_mode) dk->slip_frames = np;
    if (dk->loop_active) {
        int64_t l_len = (int64_t)dk->loop_out_frames - (int64_t)dk->loop_in_frames;
        int64_t ni = (int64_t)dk->loop_in_frames + (int64_t)delta;
        if (ni < 0) ni = 0;
        dk->loop_in_frames = (uint32_t)ni;
        dk->loop_out_frames = (uint32_t)(ni + l_len);
    }
}

void pp_dsp_beatjump_size_cycle(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    static const double sizes[8] = { 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0, 64.0 };
    pp_deck *dk = &app->decks[d];
    int next = 0;
    for (int i = 0; i < 8; i++) {
        if (fabs(dk->beatjump_beats - sizes[i]) < 0.05) { next = (i + 1) % 8; break; }
    }
    dk->beatjump_beats = sizes[next];
}

void pp_dsp_hotcue(pp_app *app, int d, int pad_idx, int clear) {
    if (d < 0 || d >= PP_MAX_DECKS || pad_idx < 0 || pad_idx >= PP_MAX_HOTCUES) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    pp_cue *hc = &dk->hotcues[pad_idx];
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    if (clear) {
        if (hc->active) {
            char msg[48];
            hc->active = 0;
            if (dk->path[0]) pp_dsp_save_track_cache(app, d);
            snprintf(msg, sizeof(msg), "Hot Cue %c cleared", 'A' + pad_idx);
            set_toast(app, msg);
        }
        return;
    }
    if (!hc->active) {
        hc->active = 1;
        hc->pos_ms = (uint32_t)((dk->pos_frames * 1000.0) / (double)sr);
        hc->color = pp_hotcue_color(pad_idx);
        snprintf(hc->label, sizeof(hc->label), "%c", 'A' + pad_idx);
        if (app->settings.smart_cue) dk->main_cue_ms = hc->pos_ms;
        if (dk->path[0]) pp_dsp_save_track_cache(app, d);
    } else {
        if (!dk->slip_mode) {
            dk->pos_frames = ((double)hc->pos_ms * (double)sr) / 1000.0;
            dk->slip_frames = dk->pos_frames;
        } else {
            if (!dk->slip_active) dk->slip_frames = dk->pos_frames;
            dk->pos_frames = ((double)hc->pos_ms * (double)sr) / 1000.0;
            dk->slip_active = 1;
        }
        if (app->settings.smart_cue) dk->main_cue_ms = hc->pos_ms;
        dk->playing = 1;
        dk->slip_paused = 0;
    }
}

void pp_dsp_mem_cue_add(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    uint32_t pos_ms = (uint32_t)((dk->pos_frames * 1000.0) / (double)sr);
    /* Deduplicate within 120ms */
    for (int i = 0; i < dk->mem_cue_count; i++) {
        if (abs((int)dk->mem_cues[i].pos_ms - (int)pos_ms) < 120) {
            set_toast(app, "Memory Cue already set here");
            return;
        }
    }
    if (dk->mem_cue_count >= PP_MAX_HOTCUES) {
        set_toast(app, "Memory Cue bank full (8/8)");
        return;
    }
    int idx = dk->mem_cue_count++;
    dk->mem_cues[idx].active = 1;
    dk->mem_cues[idx].is_loop = (uint8_t)dk->loop_active;
    dk->mem_cues[idx].pos_ms = pos_ms;
    dk->mem_cues[idx].end_ms = dk->loop_active ? (uint32_t)(((double)dk->loop_out_frames * 1000.0) / (double)sr) : 0;
    dk->mem_cues[idx].color = dk->loop_active ? PP_COL_AMBER : PP_COL_RED;
    snprintf(dk->mem_cues[idx].label, sizeof(dk->mem_cues[idx].label), "M%d", idx + 1);
    /* Keep sorted by position */
    for (int i = 0; i < dk->mem_cue_count - 1; i++) {
        for (int j = i + 1; j < dk->mem_cue_count; j++) {
            if (dk->mem_cues[j].pos_ms < dk->mem_cues[i].pos_ms) {
                pp_cue tmp = dk->mem_cues[i];
                dk->mem_cues[i] = dk->mem_cues[j];
                dk->mem_cues[j] = tmp;
            }
        }
    }
    if (dk->path[0]) pp_dsp_save_track_cache(app, d);
    char msg[64];
    snprintf(msg, sizeof(msg), "Memory Cue saved (%d/8)", dk->mem_cue_count);
    set_toast(app, msg);
}

void pp_dsp_mem_cue_call(pp_app *app, int d, int dir) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded || dk->mem_cue_count <= 0) {
        set_toast(app, "No Memory Cues");
        return;
    }
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    uint32_t cur_ms = (uint32_t)((dk->pos_frames * 1000.0) / (double)sr);
    int best = -1;
    if (dir > 0) {
        for (int i = 0; i < dk->mem_cue_count; i++) {
            if (dk->mem_cues[i].active && dk->mem_cues[i].pos_ms > cur_ms + 80) { best = i; break; }
        }
        if (best < 0) best = 0;
    } else {
        for (int i = dk->mem_cue_count - 1; i >= 0; i--) {
            if (dk->mem_cues[i].active && dk->mem_cues[i].pos_ms + 80 < cur_ms) { best = i; break; }
        }
        if (best < 0) best = dk->mem_cue_count - 1;
    }
    dk->pos_frames = ((double)dk->mem_cues[best].pos_ms * (double)sr) / 1000.0;
    dk->slip_frames = dk->pos_frames;
    dk->main_cue_ms = dk->mem_cues[best].pos_ms;
    char msg[64];
    snprintf(msg, sizeof(msg), "Call %s", dk->mem_cues[best].label);
    set_toast(app, msg);
}

void pp_dsp_gate_cue(pp_app *app, int d, int pad_idx, int down) {
    if (d < 0 || d >= PP_MAX_DECKS || pad_idx < 0 || pad_idx >= PP_MAX_HOTCUES) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    pp_cue *hc = &dk->hotcues[pad_idx];
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    if (down) {
        if (!hc->active) {
            pp_dsp_hotcue(app, d, pad_idx, 0);
            return;
        }
        dk->pos_frames = ((double)hc->pos_ms * (double)sr) / 1000.0;
        dk->gate_cue_held = 1;
        dk->gate_cue_pad = pad_idx;
        dk->playing = 1;
    } else if (dk->gate_cue_held && dk->gate_cue_pad == pad_idx) {
        dk->gate_cue_held = 0;
        dk->playing = 0;
        dk->pos_frames = ((double)hc->pos_ms * (double)sr) / 1000.0;
    }
}

void pp_dsp_slicer_pad(pp_app *app, int d, int pad_idx, int loop_mode) {
    if (d < 0 || d >= PP_MAX_DECKS || pad_idx < 0 || pad_idx >= 8) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    double bpm = dk->bpm > 30.0 ? dk->bpm : 128.0;
    double beat_fr = (60.0 / bpm) * (double)sr;
    if (!dk->slicer_active || dk->slicer_loop != loop_mode) {
        dk->slicer_active = 1;
        dk->slicer_loop = loop_mode;
        dk->slicer_start_frames = floor(dk->pos_frames / beat_fr) * beat_fr;
    }
    dk->slicer_slice = pad_idx;
    dk->pos_frames = dk->slicer_start_frames + (double)pad_idx * beat_fr;
    if (dk->total_frames > 0 && dk->pos_frames >= (double)dk->total_frames)
        dk->pos_frames = (double)dk->total_frames - 1.0;
    dk->playing = 1;
    char msg[48];
    snprintf(msg, sizeof(msg), "%s Slice %d/8", loop_mode ? "SLICE LP" : "SLICER", pad_idx + 1);
    set_toast(app, msg);
}

double pp_dsp_default_beatjump(int idx) {
    static const double sizes[8] = { 0.5, 1.0, 2.0, 4.0, 8.0, 16.0, 32.0, 64.0 };
    return (idx >= 0 && idx < 8) ? sizes[idx] : 4.0;
}

void pp_dsp_pad_fx(pp_app *app, int d, int pad_idx, int down) {
    if (!app || d < 0 || d >= PP_MAX_DECKS || pad_idx < 0 || pad_idx >= 8) return;
    pp_mixer *mx = &app->mixer;
    if (!down) {
        if (mx->pad_fx_active == pad_idx) {
            mx->pad_fx_active = -1;
            mx->bfx_on = 0;
            app->decks[d].loop_active = 0;
            if (app->decks[d].slip_loop_active || app->decks[d].slip_mode) {
                app->decks[d].pos_frames = app->decks[d].slip_frames;
                if (app->decks[d].total_frames > 0 && app->decks[d].pos_frames >= (double)app->decks[d].total_frames)
                    app->decks[d].pos_frames = (double)app->decks[d].total_frames - 1.0;
            }
            app->decks[d].slip_loop_active = 0;
            app->decks[d].slip_active = 0;
        }
        return;
    }
    static const char *const names[8] = {
        "ECHO 1/2", "ROLL 1/4", "ROLL 1/8", "TRANS 1/4",
        "FILTER", "FLANGER", "SPIRAL", "VINYL BRK"
    };
    mx->pad_fx_active = pad_idx;
    mx->bfx_route = d;
    if (pad_idx == 1)      pp_dsp_loop_toggle(app, d, 0.25, 1);
    else if (pad_idx == 2) pp_dsp_loop_toggle(app, d, 0.125, 1);
    else if (pad_idx == 7) pp_dsp_release_fx(app, d);
    else {
        static const int modes[8] = {
            PP_BFX_ECHO, PP_BFX_ROLL, PP_BFX_ROLL, PP_BFX_TRANS,
            PP_BFX_FILTER, PP_BFX_FLANGER, PP_BFX_SPIRAL, PP_BFX_VINYL_BRAKE
        };
        mx->bfx_mode = modes[pad_idx];
        mx->bfx_beat_idx = (pad_idx == 0) ? 2 : 1;
        mx->bfx_depth = 0.72f;
        mx->bfx_on = 1;
    }
    char msg[48];
    snprintf(msg, sizeof(msg), "PAD FX: %s", names[pad_idx]);
    set_toast(app, msg);
}

void pp_dsp_mem_cue_pad(pp_app *app, int d, int pad_idx, int clear) {
    if (!app || d < 0 || d >= PP_MAX_DECKS || pad_idx < 0 || pad_idx >= PP_MAX_HOTCUES) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    if (clear) {
        if (pad_idx < dk->mem_cue_count) {
            for (int i = pad_idx; i + 1 < dk->mem_cue_count; i++)
                dk->mem_cues[i] = dk->mem_cues[i + 1];
            dk->mem_cue_count--;
            if (dk->path[0]) pp_dsp_save_track_cache(app, d);
            char msg[48];
            snprintf(msg, sizeof(msg), "Memory Cue %d cleared", pad_idx + 1);
            set_toast(app, msg);
        }
        return;
    }
    if (pad_idx < dk->mem_cue_count) {
        uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
        dk->pos_frames = ((double)dk->mem_cues[pad_idx].pos_ms * (double)sr) / 1000.0;
        dk->main_cue_ms = dk->mem_cues[pad_idx].pos_ms;
        char msg[48];
        snprintf(msg, sizeof(msg), "Memory Cue %d", pad_idx + 1);
        set_toast(app, msg);
    } else {
        pp_dsp_mem_cue_add(app, d);
    }
}

void pp_dsp_backspin(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    dk->backspin_vel = -8.5f;
    dk->playing = 0;
    set_toast(app, "BACKSPIN!");
}

void pp_dsp_censor_toggle(pp_app *app, int d, int down) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    if (down && !dk->censor_active) {
        dk->censor_active = 1;
        if (!dk->slip_active) dk->slip_frames = dk->pos_frames;
        dk->slip_active = 1;
        set_toast(app, app->settings.lang == PP_LANG_PL ? "CENSOR (SLIP WSTECZ)" : "CENSOR (SLIP REVERSE)");
    } else if (!down && dk->censor_active) {
        dk->censor_active = 0;
        dk->pos_frames = dk->slip_frames;
        if (dk->total_frames > 0 && dk->pos_frames >= (double)dk->total_frames)
            dk->pos_frames = (double)dk->total_frames - 1.0;
        dk->slip_active = (dk->slip_loop_active || dk->slip_paused);
    }
}

void pp_dsp_reverse_toggle(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    dk->reverse ^= 1;
    set_toast(app, dk->reverse ? "REVERSE: ON" : "REVERSE: OFF");
}

void pp_dsp_track_skip(pp_app *app, int d, int dir) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (app->settings.play_lock && dk->loaded && dk->playing) {
        set_toast(app, "PLAY LOCK! Stop deck before skip");
        return;
    }
    int next_id = pp_library_find_adjacent(app, dk->track_id, dir);
    if (next_id >= 0) {
        pp_dsp_load_track(app, d, (uint32_t)next_id);
        char msg[64];
        snprintf(msg, sizeof(msg), "D%d %s Track", d + 1, dir >= 0 ? "NEXT" : "PREV");
        set_toast(app, msg);
    }
}

void pp_dsp_pitch_bend_btn(pp_app *app, int d, int dir) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (dir > 0) dk->pitch_bend = clampf(dk->pitch_bend + 0.045f, -0.08f, 0.08f);
    else if (dir < 0) dk->pitch_bend = clampf(dk->pitch_bend - 0.045f, -0.08f, 0.08f);
    else dk->pitch_bend = 0.0f;
    dk->pitch_bend_btn = dir;
}

void pp_dsp_release_fx(pp_app *app, int d) {
    app->mixer.bfx_on = 0;
    app->mixer.rel_fx_active = 1;
    int m = app->mixer.rel_fx_mode;
    if (m == PP_RELFX_VINYL_BRAKE) {
        if (d >= 0 && d < PP_MAX_DECKS) {
            app->decks[d].playing = 0;
            if (app->settings.vinyl_brake_s < 0.4f) app->settings.vinyl_brake_s = 1.0f;
        }
        set_toast(app, "RELEASE FX: VINYL BRAKE");
    } else if (m == PP_RELFX_BACKSPIN) {
        pp_dsp_backspin(app, d);
    } else {
        app->mixer.bfx_mode = PP_BFX_ECHO;
        app->mixer.bfx_on = 1;
        app->mixer.bfx_depth = 0.78f;
        if (d >= 0 && d < PP_MAX_DECKS) app->decks[d].playing = 0;
        set_toast(app, "RELEASE FX: ECHO OUT");
    }
}

void pp_dsp_slip_toggle(pp_app *app, int d) {
    if (!app || d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    dk->slip_mode = !dk->slip_mode;
    char msg[64];
    if (dk->slip_mode) {
        dk->slip_frames = dk->pos_frames;
        dk->slip_paused = 0;
        dk->slip_active = (dk->loop_active || dk->censor_active);
        snprintf(msg, sizeof(msg), app->settings.lang == PP_LANG_PL ? "DECK %d: SLIP WLACZONY" : "DECK %d: SLIP ON", d + 1);
    } else {
        /* Disarming SLIP keeps playback smoothly at live position (no jump!) */
        if (dk->slip_paused && dk->loaded) {
            dk->pos_frames = dk->slip_frames;
            dk->slip_paused = 0;
        }
        dk->slip_frames = dk->pos_frames;
        dk->slip_loop_active = 0;
        dk->slip_active = 0;
        snprintf(msg, sizeof(msg), app->settings.lang == PP_LANG_PL ? "DECK %d: SLIP WYLACZONY" : "DECK %d: SLIP OFF", d + 1);
    }
    set_toast(app, msg);
}

void pp_dsp_jog_touch(pp_app *app, int d, int down) {
    if (!app || d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (down) {
        if (!dk->jog_touched && dk->slip_mode && !dk->slip_active)
            dk->slip_frames = dk->pos_frames;
        dk->jog_touched = 1;
    } else {
        int was_touched = dk->jog_touched;
        dk->jog_touched = 0;
        dk->jog_velocity = 0.0f;
        if (was_touched && dk->slip_mode && dk->playing && !dk->loop_active && !dk->censor_active) {
            if (fabs(dk->slip_frames - dk->pos_frames) > 200.0) {
                dk->pos_frames = dk->slip_frames;
                if (dk->total_frames > 0 && dk->pos_frames >= (double)dk->total_frames)
                    dk->pos_frames = (double)dk->total_frames - 1.0;
            }
            dk->slip_active = 0;
        }
    }
}

void pp_dsp_jog(pp_app *app, int d, float delta_ticks, int touched) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    float feel = (app->settings.jog_feel == 0) ? 1.25f : (app->settings.jog_feel == 2 ? 0.72f : 1.0f);
    if (touched && !dk->jog_touched && dk->slip_mode && !dk->slip_active)
        dk->slip_frames = dk->pos_frames;
    int was_touched = dk->jog_touched;
    dk->jog_touched = touched;
    dk->jog_angle += delta_ticks * 0.012f * feel;
    if (touched && dk->vinyl_mode) {
        dk->jog_velocity = clampf(delta_ticks * 0.14f * feel, -4.0f, 4.0f);
        dk->pos_frames += (double)delta_ticks * 120.0 * (double)feel;
        if (dk->pos_frames < 0.0) dk->pos_frames = 0.0;
        if (dk->slip_mode) dk->slip_active = 1;
    } else {
        dk->pitch_bend = clampf(delta_ticks * 0.008f * feel, -0.08f, 0.08f);
        if (was_touched && !touched && dk->slip_mode && dk->playing && !dk->loop_active && !dk->censor_active) {
            dk->pos_frames = dk->slip_frames;
            dk->slip_active = 0;
        }
    }
}

void pp_dsp_jog_fast_seek(pp_app *app, int d, float delta_ticks) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    /* Fast needle scrub: ~10x faster than normal jog spin */
    double delta_fr = (double)delta_ticks * (double)sr * 0.08;
    dk->pos_frames += delta_fr;
    if (dk->pos_frames < 0.0) dk->pos_frames = 0.0;
    if (dk->total_frames > 0 && dk->pos_frames >= (double)dk->total_frames)
        dk->pos_frames = (double)dk->total_frames - 1.0;
    dk->slip_frames = dk->pos_frames;
    dk->jog_angle += delta_ticks * 0.06f;
}

void pp_dsp_grid_set_downbeat(pp_app *app, int d) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded || dk->grid_locked) {
        set_toast(app, "Beat Grid is LOCKED");
        return;
    }
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    dk->first_beat_ms = (uint32_t)((dk->pos_frames * 1000.0) / (double)sr);
    set_toast(app, "Downbeat 1.1 set to playhead");
}

void pp_dsp_grid_shift_ms(pp_app *app, int d, int delta_ms) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded || dk->grid_locked) {
        set_toast(app, "Beat Grid is LOCKED");
        return;
    }
    int64_t nm = (int64_t)dk->first_beat_ms + (int64_t)delta_ms;
    if (nm < 0) nm = 0;
    dk->first_beat_ms = (uint32_t)nm;
}

void pp_dsp_grid_bpm_adjust(pp_app *app, int d, double factor, double delta) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded || dk->grid_locked) {
        set_toast(app, "Beat Grid is LOCKED");
        return;
    }
    double nb = dk->native_bpm * factor + delta;
    if (nb < 40.0) nb = 40.0;
    if (nb > 260.0) nb = 260.0;
    dk->native_bpm = nb;
    update_deck_bpm(dk);
}

void pp_dsp_trigger_touch_cue(pp_app *app, int d, double frac) {
    if (d < 0 || d >= PP_MAX_DECKS) return;
    pp_deck *dk = &app->decks[d];
    if (!dk->loaded) return;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    uint32_t sr = dk->sample_rate ? dk->sample_rate : 44100;
    double dur_ms = (dk->total_frames > 0) ? ((double)dk->total_frames * 1000.0 / sr) : 320000.0;
    dk->touch_cue_active = 1;
    dk->touch_cue_ms = frac * dur_ms;
    dk->touch_cue_until_ms = dsp_now_ms() + 3000ULL;
    set_toast(app, "CDJ-3000 Touch Cue (Headphones)");
}

void pp_dsp_trigger_touch_preview(pp_app *app, uint32_t track_id, double frac) {
    app->preview_active = 1;
    app->preview_track_id = track_id;
    app->preview_frac = (float)(frac < 0.0 ? 0.0 : (frac > 1.0 ? 1.0 : frac));
    app->preview_until_ms = dsp_now_ms() + 4500ULL;
    set_toast(app, "Touch Preview -> Headphones");
}

void pp_dsp_sampler_trigger(pp_app *app, int slot) {
    (void)app;
    if (slot < 0 || slot >= PP_SAMPLER_SLOTS) return;
    g_sampler[slot].active = 1;
    g_sampler[slot].slot = slot;
    g_sampler[slot].phase = 0.0f;
    g_sampler[slot].env = 1.0f;
}

/* =========================================================================
 * Per-Channel DSP (3-Band EQ/ISO + 4-Band Live Stems + 6 Sound Color FX)
 * ========================================================================= */
static void process_channel(pp_app *app, int d, float *l, float *r) {
    pp_ch_dsp *st = &g_ch[d];
    const pp_mixer *mx = &app->mixer;
    const pp_deck *dk = &app->decks[d];
    float x_l = *l * mx->trim[d];
    float x_r = *r * mx->trim[d];

    /* 3-band EQ / Isolator crossover (~250 Hz / ~3.2 kHz @ 44.1 kHz) */
    st->lp_l += 0.035f * (x_l - st->lp_l);
    st->lp_r += 0.035f * (x_r - st->lp_r);
    st->hp_l += 0.36f  * (x_l - st->hp_l);
    st->hp_r += 0.36f  * (x_r - st->hp_r);
    float lo_l = st->lp_l,          lo_r = st->lp_r;
    float hi_l = x_l - st->hp_l,    hi_r = x_r - st->hp_r;
    float md_l = st->hp_l - st->lp_l, md_r = st->hp_r - st->lp_r;

    /* Live 4-band Stems isolation (Vocal/Drums/Bass/Inst) */
    int any_mute = dk->stem_mute[0] || dk->stem_mute[1] || dk->stem_mute[2] || dk->stem_mute[3];
    if (any_mute) {
        float g_voc  = dk->stem_mute[0] ? 0.0f : dk->stem_gain[0];
        float g_drm  = dk->stem_mute[1] ? 0.0f : dk->stem_gain[1];
        float g_bas  = dk->stem_mute[2] ? 0.0f : dk->stem_gain[2];
        float g_ins  = dk->stem_mute[3] ? 0.0f : dk->stem_gain[3];
        /* Center-panned mids ~= vocal; sides ~= instruments; lows ~= bass; transients/hi ~= drums */
        float mid_c = 0.5f * (md_l + md_r);
        float mid_s = 0.5f * (md_l - md_r);
        lo_l *= g_bas; lo_r *= g_bas;
        hi_l *= g_drm; hi_r *= g_drm;
        md_l = mid_c * g_voc + mid_s * g_ins;
        md_r = mid_c * g_voc - mid_s * g_ins;
    }

    float gl = mx->eq_lo[d], gm = mx->eq_mid[d], gh = mx->eq_hi[d];
    if (mx->eq_iso_mode) {
        if (gl < 0.03f) gl = 0.0f;
        if (gm < 0.03f) gm = 0.0f;
        if (gh < 0.03f) gh = 0.0f;
    }
    x_l = lo_l * gl + md_l * gm + hi_l * gh;
    x_r = lo_r * gl + md_r * gm + hi_r * gh;

    /* Sound Color FX (6 modes: FILTER, SPACE, DUB ECHO, CRUSH, SWEEP, NOISE) + Parameter knob */
    float cv = mx->color[d];
    float cp = clampf(mx->cfx_param, 0.0f, 1.0f);
    if (mx->cfx_on && fabsf(cv) > 0.025f) {
        float amt = fabsf(cv);
        switch (mx->cfx_mode) {
            case PP_CFX_FILTER:
            case PP_CFX_SWEEP: {
                float f = (cv < 0.0f) ? (0.48f * (1.0f - amt) + 0.02f) : (0.04f + 0.44f * amt);
                float q_base = (mx->cfx_mode == PP_CFX_SWEEP) ? 0.35f : 0.85f;
                float q = clampf(q_base - (0.15f + 0.50f * cp) * amt, 0.14f, 0.95f);
                for (int c = 0; c < 2; c++) {
                    float in = (c == 0) ? x_l : x_r;
                    float hp = in - st->svf_lp[c] - q * st->svf_bp[c];
                    st->svf_bp[c] = clampf(st->svf_bp[c] + f * hp, -4.0f, 4.0f);
                    st->svf_lp[c] = clampf(st->svf_lp[c] + f * st->svf_bp[c], -4.0f, 4.0f);
                    float out = (cv < 0.0f) ? st->svf_lp[c] : hp;
                    if (c == 0) x_l = out; else x_r = out;
                }
                break;
            }
            case PP_CFX_CRUSH: {
                int step = 1 + (int)(amt * 14.0f);
                if (st->crush_cnt++ % step == 0) {
                    st->crush_hold_l = floorf(x_l * (24.0f - amt * 18.0f)) / (24.0f - amt * 18.0f);
                    st->crush_hold_r = floorf(x_r * (24.0f - amt * 18.0f)) / (24.0f - amt * 18.0f);
                }
                x_l = x_l * (1.0f - amt) + st->crush_hold_l * amt;
                x_r = x_r * (1.0f - amt) + st->crush_hold_r * amt;
                break;
            }
            case PP_CFX_NOISE: {
                float nz = fast_noise() * amt * 0.28f;
                x_l = x_l * (1.0f - amt * 0.25f) + nz;
                x_r = x_r * (1.0f - amt * 0.25f) + nz;
                break;
            }
            case PP_CFX_DUB_ECHO:
            case PP_CFX_SPACE: {
                int delay = (mx->cfx_mode == PP_CFX_SPACE) ? 8820 : 14700;
                int rp = (st->echo_pos - delay + 22050) % 22050;
                float el = st->echo_buf[rp * 2], er = st->echo_buf[rp * 2 + 1];
                float fb = (mx->cfx_mode == PP_CFX_SPACE) ? 0.62f * amt : 0.48f * amt;
                st->echo_buf[st->echo_pos * 2]     = clampf(x_l + el * fb, -2.0f, 2.0f);
                st->echo_buf[st->echo_pos * 2 + 1] = clampf(x_r + er * fb, -2.0f, 2.0f);
                st->echo_pos = (st->echo_pos + 1) % 22050;
                x_l += el * amt * 0.65f;
                x_r += er * amt * 0.65f;
                break;
            }
        }
    }

    *l = x_l;
    *r = x_r;
}

static void process_beat_fx_unit(pp_app *app, int unit, float *l, float *r) {
    const pp_mixer *mx = &app->mixer;
    pp_bfx_tank *tk = &g_bfx[unit & 1];
    int on      = (unit == 0) ? mx->bfx_on       : mx->bfx2_on;
    float wet   = (unit == 0) ? mx->bfx_depth    : mx->bfx2_depth;
    int mode    = (unit == 0) ? mx->bfx_mode     : mx->bfx2_mode;
    int bi      = (unit == 0) ? mx->bfx_beat_idx : mx->bfx2_beat_idx;
    int fl_on   = (unit == 0) ? mx->bfx_freq_lo  : mx->bfx2_freq_lo;
    int fm_on   = (unit == 0) ? mx->bfx_freq_mid : mx->bfx2_freq_mid;
    int fh_on   = (unit == 0) ? mx->bfx_freq_hi  : mx->bfx2_freq_hi;
    float xpad  = (unit == 0) ? mx->bfx_xpad_x   : mx->bfx2_xpad_x;
    if (!on || wet < 0.01f) return;

    double bpm = 128.0;
    if (app->master_deck >= 0 && app->decks[app->master_deck].bpm > 30.0)
        bpm = app->decks[app->master_deck].bpm;
    if (bi < 0) bi = 0;
    if (bi > 8) bi = 8;
    double beat_mult = k_beat_fracs[bi];
    if (mode == PP_BFX_TRIPLET_FILTER || mode == PP_BFX_TRIPLET_ROLL)
        beat_mult *= (2.0 / 3.0); /* authentic triplet timing */
    int dlen = (int)((60.0 / bpm) * beat_mult * (double)g_out_rate);
    if (dlen < 64) dlen = 64;
    if (dlen >= BFX_BUF_FRAMES) dlen = BFX_BUF_FRAMES - 1;
    int rp = (tk->pos - dlen + BFX_BUF_FRAMES) % BFX_BUF_FRAMES;
    float dl = tk->buf[rp * 2], dr = tk->buf[rp * 2 + 1];
    float dry_l = *l, dry_r = *r;

    /* XDJ-AZ FX Frequency Isolator (LOW / MID / HI targeting) */
    tk->iso_lo[0] += 0.036f * (dry_l - tk->iso_lo[0]);
    tk->iso_lo[1] += 0.036f * (dry_r - tk->iso_lo[1]);
    tk->iso_hi[0] += 0.34f  * (dry_l - tk->iso_hi[0]);
    tk->iso_hi[1] += 0.34f  * (dry_r - tk->iso_hi[1]);
    float f_lo = fl_on ? 1.0f : 0.0f;
    float f_md = fm_on ? 1.0f : 0.0f;
    float f_hi = fh_on ? 1.0f : 0.0f;
    float in_l = tk->iso_lo[0] * f_lo + (tk->iso_hi[0] - tk->iso_lo[0]) * f_md + (dry_l - tk->iso_hi[0]) * f_hi;
    float in_r = tk->iso_lo[1] * f_lo + (tk->iso_hi[1] - tk->iso_lo[1]) * f_md + (dry_r - tk->iso_hi[1]) * f_hi;
    float bypass_l = dry_l - in_l, bypass_r = dry_r - in_r;

    switch (mode) {
        case PP_BFX_LOW_CUT_ECHO: {
            tk->hp_l += 0.09f * (dl - tk->hp_l);
            tk->hp_r += 0.09f * (dr - tk->hp_r);
            float hpl = dl - tk->hp_l, hpr = dr - tk->hp_r;
            tk->buf[tk->pos * 2]     = clampf(in_l + hpl * 0.56f, -2.0f, 2.0f);
            tk->buf[tk->pos * 2 + 1] = clampf(in_r + hpr * 0.56f, -2.0f, 2.0f);
            *l = bypass_l + in_l * (1.0f - wet * 0.25f) + hpl * wet;
            *r = bypass_r + in_r * (1.0f - wet * 0.25f) + hpr * wet;
            break;
        }
        case PP_BFX_PINGPONG:
            tk->buf[tk->pos * 2]     = clampf(in_l + dr * 0.55f, -2.0f, 2.0f);
            tk->buf[tk->pos * 2 + 1] = clampf(in_r + dl * 0.55f, -2.0f, 2.0f);
            *l = bypass_l + in_l * (1.0f - wet * 0.35f) + dl * wet;
            *r = bypass_r + in_r * (1.0f - wet * 0.35f) + dr * wet;
            break;
        case PP_BFX_TRANS: {
            tk->lfo += (float)(beat_mult > 0.0 ? (bpm / 60.0) / ((double)g_out_rate * beat_mult) : 0.0001);
            if (tk->lfo >= 1.0f) tk->lfo -= 1.0f;
            float gate = (tk->lfo < 0.5f) ? 1.0f : (1.0f - wet);
            *l = bypass_l + in_l * gate;
            *r = bypass_r + in_r * gate;
            break;
        }
        case PP_BFX_REVERB:
        case PP_BFX_SPIRAL: {
            tk->lp_l += 0.25f * (dl - tk->lp_l);
            tk->lp_r += 0.25f * (dr - tk->lp_r);
            tk->buf[tk->pos * 2]     = clampf(in_l + tk->lp_r * 0.68f, -2.0f, 2.0f);
            tk->buf[tk->pos * 2 + 1] = clampf(in_r + tk->lp_l * 0.68f, -2.0f, 2.0f);
            *l = bypass_l + in_l * (1.0f - wet * 0.3f) + tk->lp_l * wet;
            *r = bypass_r + in_r * (1.0f - wet * 0.3f) + tk->lp_r * wet;
            break;
        }
        case PP_BFX_FILTER:
        case PP_BFX_TRIPLET_FILTER: {
            tk->lfo += (float)(beat_mult > 0.0 ? (bpm / 60.0) / ((double)g_out_rate * beat_mult * 2.0) : 0.0001);
            if (tk->lfo >= 1.0f) tk->lfo -= 1.0f;
            float sweep = 0.04f + 0.42f * (0.5f + 0.5f * sinf(tk->lfo * (float)(2.0 * M_PI)));
            tk->lp_l += sweep * (in_l - tk->lp_l);
            tk->lp_r += sweep * (in_r - tk->lp_r);
            *l = bypass_l + in_l * (1.0f - wet) + tk->lp_l * wet;
            *r = bypass_r + in_r * (1.0f - wet) + tk->lp_r * wet;
            break;
        }
        case PP_BFX_PITCH: {
            tk->buf[tk->pos * 2]     = in_l;
            tk->buf[tk->pos * 2 + 1] = in_r;
            tk->pitch_ph += 0.00038f * (0.5f + xpad);
            if (tk->pitch_ph >= 1.0f) tk->pitch_ph -= 1.0f;
            int pd = 96 + (int)(tk->pitch_ph * 1800.0f);
            int prp = (tk->pos - pd + BFX_BUF_FRAMES) % BFX_BUF_FRAMES;
            float w = 0.5f * (1.0f - cosf(tk->pitch_ph * (float)(2.0 * M_PI)));
            *l = bypass_l + in_l * (1.0f - wet) + tk->buf[prp * 2] * wet * w;
            *r = bypass_r + in_r * (1.0f - wet) + tk->buf[prp * 2 + 1] * wet * w;
            break;
        }
        case PP_BFX_ROLL:
        case PP_BFX_TRIPLET_ROLL:
            /* Beat-frozen stutter roll */
            tk->buf[tk->pos * 2]     = dl;
            tk->buf[tk->pos * 2 + 1] = dr;
            *l = bypass_l + in_l * (1.0f - wet) + dl * wet;
            *r = bypass_r + in_r * (1.0f - wet) + dr * wet;
            break;
        case PP_BFX_VINYL_BRAKE: {
            tk->buf[tk->pos * 2]     = in_l;
            tk->buf[tk->pos * 2 + 1] = in_r;
            tk->lfo += 0.00018f;
            if (tk->lfo > 1.0f) tk->lfo = 1.0f;
            int bd = (int)(tk->lfo * tk->lfo * 14000.0f);
            int brp = (tk->pos - bd + BFX_BUF_FRAMES) % BFX_BUF_FRAMES;
            *l = bypass_l + in_l * (1.0f - wet) + tk->buf[brp * 2] * wet * (1.0f - tk->lfo * 0.6f);
            *r = bypass_r + in_r * (1.0f - wet) + tk->buf[brp * 2 + 1] * wet * (1.0f - tk->lfo * 0.6f);
            break;
        }
        case PP_BFX_BACKSPIN: {
            tk->buf[tk->pos * 2]     = in_l;
            tk->buf[tk->pos * 2 + 1] = in_r;
            int rev_d = (dlen > 44100 ? 44100 : dlen);
            int rrp = (tk->pos - ((tk->pos * 2) % (rev_d > 1 ? rev_d : 1)) + BFX_BUF_FRAMES) % BFX_BUF_FRAMES;
            *l = bypass_l + in_l * (1.0f - wet) + tk->buf[rrp * 2] * wet;
            *r = bypass_r + in_r * (1.0f - wet) + tk->buf[rrp * 2 + 1] * wet;
            break;
        }
        case PP_BFX_HELIX:
        case PP_BFX_MOBIUS: {
            tk->lfo += 0.00045f * (mode == PP_BFX_MOBIUS ? 1.6f : 1.0f);
            if (tk->lfo >= 1.0f) tk->lfo -= 1.0f;
            float mod = 0.5f + 0.5f * sinf(tk->lfo * (float)(2.0 * M_PI));
            int mrp = (tk->pos - (int)(dlen * (0.4f + 0.6f * mod)) + BFX_BUF_FRAMES) % BFX_BUF_FRAMES;
            float ml = tk->buf[mrp * 2], mr = tk->buf[mrp * 2 + 1];
            tk->buf[tk->pos * 2]     = clampf(in_l + ml * 0.62f, -2.0f, 2.0f);
            tk->buf[tk->pos * 2 + 1] = clampf(in_r + mr * 0.62f, -2.0f, 2.0f);
            *l = bypass_l + in_l * (1.0f - wet * 0.35f) + ml * wet;
            *r = bypass_r + in_r * (1.0f - wet * 0.35f) + mr * wet;
            break;
        }
        case PP_BFX_FLANGER:
        case PP_BFX_PHASER: {
            tk->lfo += (float)(bpm / 60.0) / ((float)g_out_rate * 4.0f);
            if (tk->lfo >= 1.0f) tk->lfo -= 1.0f;
            int fl_d = 48 + (int)((0.5f + 0.5f * sinf(tk->lfo * (float)(2.0 * M_PI))) * (mode == PP_BFX_FLANGER ? 380.0f : 180.0f));
            int frp = (tk->pos - fl_d + BFX_BUF_FRAMES) % BFX_BUF_FRAMES;
            float fl = tk->buf[frp * 2], fr = tk->buf[frp * 2 + 1];
            tk->buf[tk->pos * 2]     = clampf(in_l + fl * 0.45f, -2.0f, 2.0f);
            tk->buf[tk->pos * 2 + 1] = clampf(in_r + fr * 0.45f, -2.0f, 2.0f);
            *l = bypass_l + in_l * (1.0f - wet * 0.3f) + fl * wet * 0.7f;
            *r = bypass_r + in_r * (1.0f - wet * 0.3f) + fr * wet * 0.7f;
            break;
        }
        default: /* DELAY, ECHO */
            tk->buf[tk->pos * 2]     = clampf(in_l + dl * 0.52f, -2.0f, 2.0f);
            tk->buf[tk->pos * 2 + 1] = clampf(in_r + dr * 0.52f, -2.0f, 2.0f);
            *l = bypass_l + in_l * (1.0f - wet * 0.3f) + dl * wet;
            *r = bypass_r + in_r * (1.0f - wet * 0.3f) + dr * wet;
            break;
    }
    tk->pos = (tk->pos + 1) % BFX_BUF_FRAMES;
}

static float g_hann_lut[1024];
static int   g_hann_ready = 0;
static float g_ks_lut[25]; /* -12 .. +12 semitones cached ratio */

static void ensure_dsp_luts(void) {
    if (g_hann_ready) return;
    for (int i = 0; i < 1024; i++)
        g_hann_lut[i] = 0.5f * (1.0f - cosf((float)(2.0 * M_PI) * (float)i / 1024.0f));
    for (int k = -12; k <= 12; k++)
        g_ks_lut[k + 12] = (float)pow(2.0, (double)k / 12.0);
    g_hann_ready = 1;
}

static void process_master_tempo(pp_ch_dsp *st, const pp_deck *dk, float in_l, float in_r,
                                 double play_rate, float *out_l, float *out_r) {
    double arate = fabs(play_rate);
    if (arate < 0.15) arate = 0.15;
    int ks = dk->key_shift;
    if (ks < -12) ks = -12;
    if (ks > 12) ks = 12;
    double target_pitch = (double)g_ks_lut[ks + 12];
    double ratio = dk->master_tempo ? (target_pitch / arate) : target_pitch;
    if (fabs(ratio - 1.0) < 0.008) {
        *out_l = in_l;
        *out_r = in_r;
        return;
    }
    ratio = clampf((float)ratio, 0.5f, 2.0f);

    /* Dual-tap Hann-windowed granular pitch shifter (LUT-accelerated for RK3288) */
    const int BUF_SZ = 8192;
    const float GRAIN = 2048.0f;
    st->mt_buf[st->mt_wpos * 2]     = in_l;
    st->mt_buf[st->mt_wpos * 2 + 1] = in_r;
    if (!st->mt_primed && st->mt_wpos > 2200) st->mt_primed = 1;

    st->mt_phase += (1.0f - (float)ratio) / GRAIN;
    while (st->mt_phase >= 1.0f) st->mt_phase -= 1.0f;
    while (st->mt_phase < 0.0f)  st->mt_phase += 1.0f;

    float p0 = st->mt_phase;
    float p1 = st->mt_phase + 0.5f;
    if (p1 >= 1.0f) p1 -= 1.0f;

    float w0 = g_hann_lut[((int)(p0 * 1024.0f)) & 1023];
    float w1 = g_hann_lut[((int)(p1 * 1024.0f)) & 1023];

    float d0 = 64.0f + p0 * GRAIN;
    float d1 = 64.0f + p1 * GRAIN;
    float rp0 = (float)st->mt_wpos - d0;
    float rp1 = (float)st->mt_wpos - d1;
    while (rp0 < 0.0f) rp0 += (float)BUF_SZ;
    while (rp1 < 0.0f) rp1 += (float)BUF_SZ;

    int i0 = ((int)rp0) & (BUF_SZ - 1);
    int i0n = (i0 + 1) & (BUF_SZ - 1);
    float f0 = rp0 - floorf(rp0);
    int i1 = ((int)rp1) & (BUF_SZ - 1);
    int i1n = (i1 + 1) & (BUF_SZ - 1);
    float f1 = rp1 - floorf(rp1);

    float l0 = st->mt_buf[i0 * 2]     + (st->mt_buf[i0n * 2]     - st->mt_buf[i0 * 2])     * f0;
    float r0 = st->mt_buf[i0 * 2 + 1] + (st->mt_buf[i0n * 2 + 1] - st->mt_buf[i0 * 2 + 1]) * f0;
    float l1 = st->mt_buf[i1 * 2]     + (st->mt_buf[i1n * 2]     - st->mt_buf[i1 * 2])     * f1;
    float r1 = st->mt_buf[i1 * 2 + 1] + (st->mt_buf[i1n * 2 + 1] - st->mt_buf[i1 * 2 + 1]) * f1;

    st->mt_wpos = (st->mt_wpos + 1) & (BUF_SZ - 1);
    if (!st->mt_primed) { *out_l = in_l; *out_r = in_r; return; }
    *out_l = clampf(l0 * w0 + l1 * w1, -2.0f, 2.0f);
    *out_r = clampf(r0 * w0 + r1 * w1, -2.0f, 2.0f);
}

static void render_block(pp_app *app, int16_t *out, int frames, int out_ch) {
    pp_mixer *mx = &app->mixer;
    float pk_ml = 0.0f, pk_mr = 0.0f;
    float pk_ch[PP_MAX_DECKS] = {0};

    for (int f = 0; f < frames; f++) {
        float bus_l = 0.0f, bus_r = 0.0f;
        float hp_l  = 0.0f, hp_r  = 0.0f;

        for (int d = 0; d < PP_MAX_DECKS; d++) {
            pp_deck *dk = &app->decks[d];
            float dl = 0.0f, dr = 0.0f;

            /* Vinyl Start/Brake smooth ramp envelope */
            float target_ramp = (dk->loaded && (dk->playing || dk->gate_cue)) ? 1.0f : 0.0f;
            float ramp_s = target_ramp > dk->play_ramp ? app->settings.vinyl_start_s : app->settings.vinyl_brake_s;
            if (ramp_s < 0.01f) {
                dk->play_ramp = target_ramp;
            } else {
                float step = 1.0f / (ramp_s * (float)g_out_rate);
                if (target_ramp > dk->play_ramp) {
                    dk->play_ramp += step;
                    if (dk->play_ramp > 1.0f) dk->play_ramp = 1.0f;
                } else {
                    dk->play_ramp -= step;
                    if (dk->play_ramp < 0.0f) dk->play_ramp = 0.0f;
                }
            }

            if (dk->loaded && (dk->playing || dk->gate_cue || dk->jog_touched || dk->play_ramp > 0.002f || fabsf(dk->backspin_vel) > 0.05f || dk->censor_active)) {
                double sr = dk->sample_rate ? (double)dk->sample_rate : 44100.0;
                double eff_ramp = (dk->gate_cue || dk->censor_active) ? 1.0 : (double)dk->play_ramp;
                double rate = (1.0 + dk->pitch_pct / 100.0 + (double)dk->pitch_bend) * (sr / (double)g_out_rate) * eff_ramp;
                if (dk->reverse || dk->censor_active) rate = -fabs(rate);
                if (fabsf(dk->backspin_vel) > 0.05f) {
                    rate = (double)dk->backspin_vel * (sr / (double)g_out_rate);
                    dk->backspin_vel *= 0.999935f;
                    if (fabsf(dk->backspin_vel) <= 0.05f) dk->backspin_vel = 0.0f;
                } else if (dk->jog_touched && dk->vinyl_mode) {
                    rate = (double)dk->jog_velocity;
                }

                if (dk->pcm && dk->pcm_frames > 1) {
                    int idx = (int)dk->pos_frames;
                    if (idx >= 0 && idx + 1 < (int)dk->pcm_frames) {
                        float frac = (float)(dk->pos_frames - (double)idx);
                        float l0 = (float)dk->pcm[idx * 2] / 32768.0f;
                        float r0 = (float)dk->pcm[idx * 2 + 1] / 32768.0f;
                        float l1 = (float)dk->pcm[(idx + 1) * 2] / 32768.0f;
                        float r1 = (float)dk->pcm[(idx + 1) * 2 + 1] / 32768.0f;
                        float raw_l = l0 + (l1 - l0) * frac;
                        float raw_r = r0 + (r1 - r0) * frac;
                        if ((dk->master_tempo || dk->key_shift != 0) && !dk->jog_touched && fabsf(dk->backspin_vel) < 0.05f) {
                            process_master_tempo(&g_ch[d], dk, raw_l, raw_r, rate, &dl, &dr);
                        } else {
                            dl = raw_l;
                            dr = raw_r;
                        }
                    }
                }
                dk->pos_frames += rate;
                int is_slipping_op = (dk->loop_active && (dk->slip_mode || dk->slip_loop_active)) ||
                                     dk->slip_loop_active || dk->censor_active || dk->slip_paused ||
                                     (dk->slip_mode && (dk->jog_touched || fabsf(dk->backspin_vel) > 0.05f ||
                                                        fabs(dk->slip_frames - dk->pos_frames) > 2000.0));
                if (is_slipping_op) {
                    dk->slip_frames += (1.0 + dk->pitch_pct / 100.0) * (sr / (double)g_out_rate);
                    if (dk->total_frames > 0 && dk->slip_frames >= (double)dk->total_frames)
                        dk->slip_frames = (double)dk->total_frames - 1.0;
                    dk->slip_active = 1;
                } else {
                    dk->slip_frames = dk->pos_frames;
                    dk->slip_active = 0;
                }
                if (dk->loop_active && dk->loop_out_frames > dk->loop_in_frames &&
                    dk->pos_frames >= (double)dk->loop_out_frames) {
                    dk->pos_frames = (double)dk->loop_in_frames;
                }
                if (dk->total_frames > 0 && dk->pos_frames >= (double)dk->total_frames) {
                    dk->pos_frames = (double)dk->total_frames - 1.0;
                    dk->playing = 0;
                    dk->play_ramp = 0.0f;
                }
                if (dk->pos_frames < 0.0) dk->pos_frames = 0.0;
                dk->jog_angle += (float)(rate * 0.00014);
                if (!dk->pitch_bend_btn) dk->pitch_bend *= 0.996f;
            } else if (dk->loaded && dk->slip_paused) {
                /* XDJ-AZ Slip Pause: audio stopped, background slip head keeps running! */
                double sr = dk->sample_rate ? (double)dk->sample_rate : 44100.0;
                dk->slip_frames += (1.0 + dk->pitch_pct / 100.0) * (sr / (double)g_out_rate);
                if (dk->total_frames > 0 && dk->slip_frames >= (double)dk->total_frames)
                    dk->slip_frames = (double)dk->total_frames - 1.0;
                dk->slip_active = 1;
            }
            if (dk->loaded && (dk->playing || dk->gate_cue || dk->jog_touched || dk->play_ramp > 0.002f || fabsf(dk->backspin_vel) > 0.05f || dk->censor_active)) {
                double sr = dk->sample_rate ? (double)dk->sample_rate : 44100.0;
                if (0) {
                }
                if (dk->bpm > 30.0) {
                    double b_fr = (60.0 / dk->bpm) * sr;
                    double first_fr = ((double)dk->first_beat_ms * sr) / 1000.0;
                    double rel = (dk->pos_frames - first_fr) / b_fr;
                    if (rel < 0.0) rel = 0.0;
                    dk->phase_pos = rel - floor(rel);
                    dk->beat_in_bar = ((int)floor(rel)) & 3;
                    if (dk->slicer_active) {
                        int s_idx = (int)floor((dk->pos_frames - dk->slicer_start_frames) / b_fr);
                        if (s_idx >= 8) {
                            if (dk->slicer_loop) {
                                dk->pos_frames = dk->slicer_start_frames;
                                s_idx = 0;
                            } else {
                                dk->slicer_start_frames += 8.0 * b_fr;
                                s_idx = 0;
                            }
                        }
                        if (s_idx < 0) s_idx = 0;
                        dk->slicer_slice = s_idx & 7;
                    }
                }
            }

            process_channel(app, d, &dl, &dr);
            /* Prime 4 Gen 1 USB / LINE input switch: mute software deck bus when switched to analog LINE */
            if (mx->ch_src[d] == 1) { dl = 0.0f; dr = 0.0f; }
            float p_ch = fmaxf(fabsf(dl), fabsf(dr));
            if (p_ch > pk_ch[d]) pk_ch[d] = p_ch;

            if (mx->pfl[d]) { hp_l += dl; hp_r += dr; }

            /* Channel fader + distinct crossfader curve + continuous Prime 4 X-Fader Contour */
            float xg = 1.0f;
            float xf = clampf(mx->xfader, 0.0f, 1.0f);
            float cut_edge = 0.05f + 0.07f * (1.0f - (float)mx->xf_contour / 100.0f);
            if (mx->xf_assign[d] == 1) {
                if (mx->xfader_curve == 0)      xg = 1.0f - xf; /* SMOOTH linear fade */
                else if (mx->xfader_curve == 1) xg = cosf(xf * (float)(M_PI * 0.5)); /* MIX equal-power */
                else                            xg = (xf < (1.0f - cut_edge)) ? 1.0f : 0.0f; /* CUT razor */
            } else if (mx->xf_assign[d] == 2) {
                if (mx->xfader_curve == 0)      xg = xf;
                else if (mx->xfader_curve == 1) xg = sinf(xf * (float)(M_PI * 0.5));
                else                            xg = (xf > cut_edge) ? 1.0f : 0.0f;
            }
            float cfg = mx->fader[d];
            if (mx->ch_fader_curve == 1)      cfg = cfg * cfg;             /* EXP */
            else if (mx->ch_fader_curve == 2) cfg = sqrtf(fmaxf(cfg, 0.0f)); /* SHARP */
            float fg = cfg * xg;
            bus_l += dl * fg;
            bus_r += dr * fg;
        }

        /* Add built-in 8-slot Sampler hits */
        for (int s = 0; s < PP_SAMPLER_SLOTS; s++) {
            if (!g_sampler[s].active) continue;
            float freq = 55.0f + (float)s * 48.0f;
            float sig = sinf(g_sampler[s].phase) * g_sampler[s].env * 0.35f;
            if (s >= 4) sig = fast_noise() * g_sampler[s].env * 0.25f;
            bus_l += sig; bus_r += sig;
            g_sampler[s].phase += (float)(2.0 * M_PI * freq / g_out_rate);
            g_sampler[s].env *= 0.9992f;
            if (g_sampler[s].env < 0.005f) g_sampler[s].active = 0;
        }

        process_beat_fx_unit(app, 0, &bus_l, &bus_r);
        process_beat_fx_unit(app, 1, &bus_l, &bus_r);

        /* Mixed In Key / Platinum Notes-style Harmonic Enhancer (gentle air & warmth) */
        if (app->settings.enhancer_on && app->settings.enhancer_amount > 0.01f) {
            float amt = clampf(app->settings.enhancer_amount, 0.0f, 1.0f) * 0.28f;
            g_enh_lp[0] += 0.025f * (bus_l - g_enh_lp[0]);
            g_enh_lp[1] += 0.025f * (bus_r - g_enh_lp[1]);
            g_enh_hp[0] += 0.38f  * (bus_l - g_enh_hp[0]);
            g_enh_hp[1] += 0.38f  * (bus_r - g_enh_hp[1]);
            float air_l = bus_l - g_enh_hp[0];
            float air_r = bus_r - g_enh_hp[1];
            /* Subtle even-harmonic excitement on highs + clean sub warmth */
            bus_l += (air_l * 1.1f + tanhf(g_enh_lp[0] * 1.4f) * 0.16f) * amt;
            bus_r += (air_r * 1.1f + tanhf(g_enh_lp[1] * 1.4f) * 0.16f) * amt;
        }

        /* Auto-Gain gentle loudness leveler */
        if (app->settings.auto_gain_on) {
            float p_in = 0.5f * (fabsf(bus_l) + fabsf(bus_r));
            g_ag_rms += 0.0002f * (p_in - g_ag_rms);
            if (g_ag_rms > 0.02f) {
                float ag = clampf(0.28f / g_ag_rms, 0.72f, 1.45f);
                bus_l *= ag; bus_r *= ag;
            }
        }

        /* Global Soft-Knee Stereo Bus Compressor */
        if (app->settings.comp_on) {
            float det = fmaxf(fabsf(bus_l), fabsf(bus_r));
            float coeff = (det > g_comp_env) ? 0.045f : 0.0012f;
            g_comp_env += coeff * (det - g_comp_env);
            float env_db = (g_comp_env > 0.0001f) ? (20.0f * log10f(g_comp_env)) : -80.0f;
            float thr = clampf(app->settings.comp_thresh_db, -24.0f, -1.0f);
            float rat = clampf(app->settings.comp_ratio, 1.5f, 8.0f);
            float gr_db = 0.0f;
            if (env_db > thr) {
                float over = env_db - thr;
                gr_db = over * (1.0f - 1.0f / rat);
            }
            mx->comp_gr_db = mx->comp_gr_db * 0.85f + gr_db * 0.15f;
            float cg = powf(10.0f, (-gr_db + clampf(app->settings.comp_makeup_db, 0.0f, 6.0f)) / 20.0f);
            bus_l *= cg; bus_r *= cg;
        } else {
            mx->comp_gr_db *= 0.85f;
        }

        /* Master attenuator + Mic Talkover ducking */
        float att = powf(10.0f, mx->master_att_db / 20.0f);
        if (mx->mic_talkover > 0 && (mx->mic_on[0] || mx->mic_on[1])) {
            float duck = powf(10.0f, (mx->mic_talkover_db < -1.0f ? mx->mic_talkover_db : -12.0f) / 20.0f);
            att *= duck;
        }
        bus_l *= mx->master_vol * att;
        bus_r *= mx->master_vol * att;

        /* Master Mono / Stereo output utility */
        if (mx->master_mono) {
            float m = 0.5f * (bus_l + bus_r);
            bus_l = m; bus_r = m;
        }

        /* Master Peak Limiter with configurable ceiling */
        if (app->settings.limiter_on) {
            float ceil = powf(10.0f, clampf(app->settings.limiter_thresh_db, -12.0f, 0.0f) / 20.0f);
            bus_l = soft_clip(bus_l / (ceil > 0.1f ? ceil : 1.0f)) * ceil;
            bus_r = soft_clip(bus_r / (ceil > 0.1f ? ceil : 1.0f)) * ceil;
        }

        if (fabsf(bus_l) > pk_ml) pk_ml = fabsf(bus_l);
        if (fabsf(bus_r) > pk_mr) pk_mr = fabsf(bus_r);

        /* Headphone cue / split cue / master mix / mono-stereo */
        float ol_hp, or_hp;
        if (mx->split_cue) {
            ol_hp = (hp_l + hp_r) * 0.5f * mx->cue_gain;
            or_hp = (bus_l + bus_r) * 0.5f * mx->cue_gain;
        } else {
            ol_hp = (hp_l * (1.0f - mx->cue_mix) + bus_l * mx->cue_mix) * mx->cue_gain;
            or_hp = (hp_r * (1.0f - mx->cue_mix) + bus_r * mx->cue_mix) * mx->cue_gain;
            if (mx->hp_mono) {
                float hm = 0.5f * (ol_hp + or_hp);
                ol_hp = hm; or_hp = hm;
            }
        }

        int16_t s_ml = (int16_t)clampf(bus_l * 32767.0f, -32767.0f, 32767.0f);
        int16_t s_mr = (int16_t)clampf(bus_r * 32767.0f, -32767.0f, 32767.0f);
        out[f * out_ch]     = s_ml;
        out[f * out_ch + 1] = s_mr;
        if (out_ch >= 4) {
            out[f * out_ch + 2] = (int16_t)clampf(ol_hp * 32767.0f, -32767.0f, 32767.0f);
            out[f * out_ch + 3] = (int16_t)clampf(or_hp * 32767.0f, -32767.0f, 32767.0f);
        }
    }

    /* Smooth meters + peak hold */
    mx->master_meter_l = mx->master_meter_l * 0.80f + pk_ml * 0.20f;
    mx->master_meter_r = mx->master_meter_r * 0.80f + pk_mr * 0.20f;
    if (pk_ml > mx->master_peak_l) mx->master_peak_l = pk_ml; else mx->master_peak_l *= 0.992f;
    if (pk_mr > mx->master_peak_r) mx->master_peak_r = pk_mr; else mx->master_peak_r *= 0.992f;
    for (int d = 0; d < PP_MAX_DECKS; d++) {
        mx->ch_meter[d] = mx->ch_meter[d] * 0.80f + pk_ch[d] * 0.20f;
        app->decks[d].meter_l = mx->ch_meter[d];
        app->decks[d].meter_r = mx->ch_meter[d] * 0.96f;
    }
}

static void *audio_thread_fn(void *arg) {
    pp_app *app = (pp_app *)arg;
    int16_t buf[512 * 4];
    while (g_audio_run) {
        render_block(app, buf, 512, g_out_ch);
        if (g_pcm) {
            snd_pcm_sframes_t w = g_alsa.writei(g_pcm, buf, 512);
            if (w < 0) {
                if (g_alsa.recover) g_alsa.recover(g_pcm, (int)w, 1);
                else if (g_alsa.prepare) g_alsa.prepare(g_pcm);
            }
        } else {
            usleep(11000);
        }
    }
    return NULL;
}

void pp_dsp_render_test_block(pp_app *app, int16_t *out, int frames, int out_ch) {
    if (!out || frames <= 0 || out_ch < 2) return;
    render_block(app, out, frames, out_ch);
}

void pp_dsp_step_clock(pp_app *app, double dt_sec) {
    uint64_t now = dsp_now_ms();
    if (app->preview_active && now > app->preview_until_ms)
        app->preview_active = 0;
    for (int d = 0; d < PP_MAX_DECKS; d++) {
        pp_deck *dk = &app->decks[d];
        if (dk->touch_cue_active && now > dk->touch_cue_until_ms)
            dk->touch_cue_active = 0;
        if (dk->loaded && dk->playing) {
            dk->play_accum_ms += (uint64_t)(dt_sec * 1000.0);
            if (!dk->history_logged && dk->play_accum_ms >= 15000ULL) {
                dk->history_logged = 1;
                pp_dsp_record_history(app, d, dk->track_id, dk->title, dk->artist);
            }
        }
        if (dk->loaded && (dk->playing || dk->slip_paused || dk->censor_active) && !g_pcm && !g_audio_run) {
            double sr = dk->sample_rate ? (double)dk->sample_rate : 44100.0;
            double adv = dt_sec * sr * (1.0 + dk->pitch_pct / 100.0);
            if (dk->slip_paused && !dk->playing) {
                dk->slip_frames += adv;
                if (dk->total_frames > 0 && dk->slip_frames >= (double)dk->total_frames)
                    dk->slip_frames = (double)dk->total_frames - 1.0;
                dk->slip_active = 1;
                continue;
            }
            if (dk->censor_active) {
                dk->pos_frames -= adv;
                if (dk->pos_frames < 0.0) dk->pos_frames = 0.0;
                dk->slip_frames += adv;
                dk->slip_active = 1;
            } else {
                dk->pos_frames += adv;
                int is_slipping_op = (dk->loop_active && (dk->slip_mode || dk->slip_loop_active)) ||
                                     dk->slip_loop_active ||
                                     (dk->slip_mode && (dk->jog_touched || fabs(dk->slip_frames - dk->pos_frames) > 2000.0));
                if (is_slipping_op) {
                    dk->slip_frames += adv;
                    dk->slip_active = 1;
                } else {
                    dk->slip_frames = dk->pos_frames;
                    dk->slip_active = 0;
                }
            }
            /* CDJ-3000 / XDJ-AZ Emergency Loop: auto 4-beat loop near end of track */
            if (app->settings.emergency_loop && !dk->loop_active && dk->bpm > 30.0 &&
                dk->total_frames > (uint64_t)(sr * 8.0)) {
                double beat_fr = (60.0 / dk->bpm) * sr;
                double tail_start = (double)dk->total_frames - beat_fr * 4.0;
                if (tail_start > 0.0 && dk->pos_frames >= tail_start) {
                    dk->loop_in_frames = (uint64_t)tail_start;
                    dk->loop_out_frames = dk->total_frames;
                    dk->loop_beats = 4.0;
                    dk->loop_active = 1;
                    snprintf(app->toast, sizeof(app->toast), "EMERGENCY LOOP (DECK %d)", d + 1);
                    app->toast_until_ms = now + 2200ULL;
                }
            }
            if (dk->loop_active && dk->loop_out_frames > dk->loop_in_frames &&
                dk->pos_frames >= (double)dk->loop_out_frames)
                dk->pos_frames = (double)dk->loop_in_frames;
            if (dk->total_frames > 0 && dk->pos_frames >= (double)dk->total_frames) {
                if (app->settings.play_mode_cont && app->filtered_count > 1) {
                    int next_tid = (int)dk->track_id;
                    for (int i = 0; i < app->filtered_count; i++) {
                        if ((uint32_t)app->filtered_ids[i] == dk->track_id) {
                            next_tid = app->filtered_ids[(i + 1) % app->filtered_count];
                            break;
                        }
                    }
                    dk->playing = 0;
                    if (pp_dsp_load_track_sync(app, d, (uint32_t)next_tid) == 0) {
                        dk->playing = 1;
                        dk->play_ramp = 1.0f;
                        snprintf(app->toast, sizeof(app->toast), "CONTINUE -> DECK %d", d + 1);
                        app->toast_until_ms = now + 2200ULL;
                    }
                } else {
                    dk->pos_frames = (double)dk->total_frames - 1.0;
                    dk->playing = 0;
                    dk->play_ramp = 0.0f;
                }
            }
            dk->jog_angle += (float)(dt_sec * 3.49); /* 33 1/3 RPM */
            if (dk->bpm > 30.0) {
                double rel = dk->pos_frames / ((60.0 / dk->bpm) * sr);
                dk->phase_pos = rel - floor(rel);
                dk->beat_in_bar = ((int)floor(rel)) & 3;
            }
        }
    }
}

int pp_dsp_init(pp_app *app) {
    pp_dsp_load_settings(app);
    ensure_dsp_luts();
    pp_dsp_load_history(app);
    pp_dsp_refresh_cache_stats(app);
    double def_bj = pp_dsp_default_beatjump(app->settings.default_beatjump_idx);
    for (int d = 0; d < PP_MAX_DECKS; d++) {
        pthread_mutex_init(&app->decks[d].lock, NULL);
        app->decks[d].deck_idx = d;
        app->decks[d].tempo_range = app->settings.default_range;
        app->decks[d].master_tempo = 1;
        app->decks[d].quantize = app->settings.quantize_default;
        app->decks[d].vinyl_mode = app->settings.vinyl_default;
        app->decks[d].loop_beats = 4.0;
        app->decks[d].beatjump_beats = def_bj;
        for (int s = 0; s < 4; s++) app->decks[d].stem_gain[s] = 1.0f;
        app->mixer.trim[d] = 1.0f;
        app->mixer.eq_hi[d] = 1.0f;
        app->mixer.eq_mid[d] = 1.0f;
        app->mixer.eq_lo[d] = 1.0f;
        app->mixer.fader[d] = 1.0f;
        app->mixer.ch_src[d] = 0; /* USB/DECK default */
    }
    app->mixer.xfader = 0.5f;
    app->mixer.xf_contour = 50;
    app->mixer.zone_vol = 0.8f;
    app->mixer.pad_fx_active = -1;
    app->mixer.master_vol = 0.85f;
    app->mixer.cue_mix = 0.5f;
    app->mixer.cue_gain = 0.8f;
    app->mixer.link_cue_vol = 0.8f;
    app->mixer.cfx_on = 1;
    app->mixer.cfx_param = 0.5f;
    app->mixer.bfx_beat_idx = 3; /* 3/4 beat like XDJ-AZ photo */
    app->mixer.bfx_depth = 0.5f;
    app->mixer.bfx_xpad_x = 0.5f;
    app->mixer.bfx_route = 4; /* MST */
    app->mixer.bfx_freq_lo = 1;
    app->mixer.bfx_freq_mid = 1;
    app->mixer.bfx_freq_hi = 1;
    app->mixer.bfx2_mode = PP_BFX_REVERB;
    app->mixer.bfx2_beat_idx = 4; /* 1 beat */
    app->mixer.bfx2_depth = 0.45f;
    app->mixer.bfx2_xpad_x = 0.5f;
    app->mixer.bfx2_route = 4; /* MST */
    app->mixer.bfx2_freq_lo = 1;
    app->mixer.bfx2_freq_mid = 1;
    app->mixer.bfx2_freq_hi = 1;
    app->mixer.bfx_assign[0] = (1 << 0) | (1 << 1);
    app->mixer.bfx_assign[1] = (1 << 4);
    app->mixer.mic_gain[0] = 0.8f;
    app->mixer.mic_gain[1] = 0.8f;
    app->mixer.mic_eq_hi[0] = app->mixer.mic_eq_hi[1] = 1.0f;
    app->mixer.mic_eq_lo[0] = app->mixer.mic_eq_lo[1] = 1.0f;
    app->mixer.mic_talkover_db = -12.0f;
    app->mixer.mic_echo = 0.25f;
    app->mixer.peak_hold = 1;
    for (int i = 0; i < 4; i++) app->settings.playlist_bank[i] = -1;
    if (app->settings.sftp_port <= 0) app->settings.sftp_port = 22;
    if (!app->settings.sftp_path[0]) snprintf(app->settings.sftp_path, sizeof(app->settings.sftp_path), "/");
    if (app->settings.comp_ratio < 1.5f) app->settings.comp_ratio = 3.0f;
    if (app->settings.comp_thresh_db >= 0.0f) app->settings.comp_thresh_db = -10.0f;

    if (!app->headless) {
        app->audio_connected = alsa_try_open();
        g_audio_run = 1;
        pthread_create(&g_audio_thread, NULL, audio_thread_fn, app);
    }
    return 0;
}

void pp_dsp_shutdown(pp_app *app) {
    if (g_audio_run) {
        g_audio_run = 0;
        pthread_join(g_audio_thread, NULL);
    }
    if (g_pcm && g_alsa.close) {
        g_alsa.close(g_pcm);
        g_pcm = NULL;
    }
    for (int d = 0; d < PP_MAX_DECKS; d++) {
        free(app->decks[d].pcm);
        free(app->decks[d].wf_detail);
        app->decks[d].pcm = NULL;
        app->decks[d].wf_detail = NULL;
    }
}
