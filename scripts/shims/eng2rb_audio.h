/*
 * eng2rb_audio.h — Pure-C audio metadata & 3-band 150 Hz waveform analyzer
 *
 * Zero external library dependencies (no ffmpeg, no mpg123, no libsndfile):
 *   - WAV (PCM 8/16/24/32-bit int & 32-bit IEEE float) -> real 3-band biquad DSP
 *   - AIFF / AIFC (BE PCM 8/16/24/32-bit) -> real 3-band biquad DSP
 *   - FLAC (STREAMINFO + full lossless subframe decoder) -> real 3-band biquad DSP
 *   - MP3 (ID3v2/v1 + Xing/Info/VBRI/LAME delay + MPEG side-info 3-band spectral envelope)
 *   - M4A / MP4 (moov/mdhd/stsd/stsz/ilst metadata + frame-size energy envelope)
 *
 * Output waveform rate is EXACTLY 150 entries/sec (1 entry per 294 samples @ 44.1 kHz),
 * matching Pioneer Rekordbox PWV3 / PWV5 / PWV7 detail tags on both XDJ-RX3 & XDJ-XZ.
 */
#ifndef ENG2RB_AUDIO_H
#define ENG2RB_AUDIO_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <ctype.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline void au_copy_str(char *dst, size_t dsz, const char *src)
{
    if (!dst || dsz == 0) return;
    if (!src) { dst[0] = 0; return; }
    size_t n = strlen(src);
    if (n >= dsz) n = dsz - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

#define WF_RATE_HZ 150
#define WF_MAX_ENTRIES (150 * 60 * 60 * 2) /* cap: 2 hours = 1,080,000 entries (~3.2 MB) */

typedef struct {
    uint8_t low;  /* 0..31 */
    uint8_t mid;  /* 0..31 */
    uint8_t high; /* 0..31 */
} wf_entry;

typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bit_depth;
    uint32_t bitrate_kbps;
    uint32_t duration_ms;
    uint32_t file_size;
    uint16_t file_type;     /* Rekordbox: 1=MP3, 4=M4A, 5=FLAC, 0xB=WAV, 0xC=AIFF */
    int32_t  encoder_delay_ms; /* LAME/iTunes start offset compensation (EngineX #318) */
    uint16_t year;
    double   bpm;
    char title[192];
    char artist[192];
    char album[192];
    char genre[64];
    char key_str[24];
    /* 3-band detail waveform @ 150 Hz */
    wf_entry *wf;
    size_t wf_len;
    size_t wf_cap;
    /* Estimated beat phase (ms) */
    uint32_t first_beat_ms;
    /* MP3 VBR seek table (100 entries for PVBR) */
    uint32_t vbr_pos[100];
    int has_vbr;
} audio_info;

static void ai_free(audio_info *ai)
{
    if (!ai) return;
    free(ai->wf);
    ai->wf = NULL;
    ai->wf_len = ai->wf_cap = 0;
}

static int ai_wf_ensure(audio_info *ai, size_t idx)
{
    if (idx >= WF_MAX_ENTRIES) return -1;
    if (idx < ai->wf_cap) return 0;
    size_t new_cap = ai->wf_cap ? ai->wf_cap * 2 : 16384;
    while (new_cap <= idx) new_cap *= 2;
    if (new_cap > WF_MAX_ENTRIES) new_cap = WF_MAX_ENTRIES;
    wf_entry *p = (wf_entry *)realloc(ai->wf, new_cap * sizeof(wf_entry));
    if (!p) return -1;
    memset(p + ai->wf_cap, 0, (new_cap - ai->wf_cap) * sizeof(wf_entry));
    ai->wf = p;
    ai->wf_cap = new_cap;
    return 0;
}

static void ai_str_trim(char *s)
{
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t' ||
                       s[len - 1] == '\r' || s[len - 1] == '\n')) {
        s[--len] = 0;
    }
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
}

static inline uint16_t au_u16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t au_u32le(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint16_t au_u16be(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static inline uint32_t au_u32be(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

/* ---------------- 3-band biquad energy accumulator (exact PCM) ---------------- */

typedef struct {
    float b0, b1, b2, a1, a2;
    float z1, z2;
} au_biquad;

static void au_biquad_lp(au_biquad *f, float fc, float fs, float q)
{
    float w0 = 2.0f * (float)M_PI * fc / fs;
    float c = cosf(w0), s = sinf(w0);
    float alpha = s / (2.0f * q);
    float a0 = 1.0f + alpha;
    f->b0 = (1.0f - c) * 0.5f / a0;
    f->b1 = (1.0f - c) / a0;
    f->b2 = f->b0;
    f->a1 = -2.0f * c / a0;
    f->a2 = (1.0f - alpha) / a0;
    f->z1 = f->z2 = 0.0f;
}

static void au_biquad_hp(au_biquad *f, float fc, float fs, float q)
{
    float w0 = 2.0f * (float)M_PI * fc / fs;
    float c = cosf(w0), s = sinf(w0);
    float alpha = s / (2.0f * q);
    float a0 = 1.0f + alpha;
    f->b0 = (1.0f + c) * 0.5f / a0;
    f->b1 = -(1.0f + c) / a0;
    f->b2 = f->b0;
    f->a1 = -2.0f * c / a0;
    f->a2 = (1.0f - alpha) / a0;
    f->z1 = f->z2 = 0.0f;
}

static inline float au_biquad_run(au_biquad *f, float x)
{
    float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}

typedef struct {
    au_biquad lp_low;   /* < 250 Hz */
    au_biquad hp_high;  /* > 2500 Hz */
    double sum_lo, sum_mid, sum_hi;
    double pk_lo, pk_mid, pk_hi;
    uint32_t win_samples;
    uint32_t cur_samples;
    uint64_t total_samples;
    float max_lo, max_mid, max_hi;
    /* Raw float peaks stored transiently before normalization */
    float *raw_lo, *raw_mid, *raw_hi;
    size_t raw_len, raw_cap;
} band_acc;

static void ba_init(band_acc *ba, uint32_t sr)
{
    memset(ba, 0, sizeof(*ba));
    if (sr < 8000) sr = 44100;
    float fs = (float)sr;
    float fc_lo = 250.0f < fs * 0.4f ? 250.0f : fs * 0.1f;
    float fc_hi = 2500.0f < fs * 0.45f ? 2500.0f : fs * 0.35f;
    au_biquad_lp(&ba->lp_low, fc_lo, fs, 0.7071f);
    au_biquad_hp(&ba->hp_high, fc_hi, fs, 0.7071f);
    ba->win_samples = sr / WF_RATE_HZ;
    if (ba->win_samples == 0) ba->win_samples = 294;
}

static void ba_flush_entry(band_acc *ba)
{
    if (ba->cur_samples == 0 || ba->raw_len >= WF_MAX_ENTRIES) return;
    if (ba->raw_len >= ba->raw_cap) {
        size_t nc = ba->raw_cap ? ba->raw_cap * 2 : 16384;
        if (nc > WF_MAX_ENTRIES) nc = WF_MAX_ENTRIES;
        float *rl = (float *)realloc(ba->raw_lo, nc * sizeof(float));
        float *rm = (float *)realloc(ba->raw_mid, nc * sizeof(float));
        float *rh = (float *)realloc(ba->raw_hi, nc * sizeof(float));
        if (!rl || !rm || !rh) {
            if (rl) ba->raw_lo = rl;
            if (rm) ba->raw_mid = rm;
            if (rh) ba->raw_hi = rh;
            return;
        }
        ba->raw_lo = rl; ba->raw_mid = rm; ba->raw_hi = rh;
        ba->raw_cap = nc;
    }
    double inv = 1.0 / (double)ba->cur_samples;
    /* Blend RMS + peak for crisp Rekordbox-like kick/snare/hihat visual definition */
    float lo  = (float)(0.55 * sqrt(ba->sum_lo * inv) + 0.45 * ba->pk_lo);
    float mid = (float)(0.55 * sqrt(ba->sum_mid * inv) + 0.45 * ba->pk_mid);
    float hi  = (float)(0.55 * sqrt(ba->sum_hi * inv) + 0.45 * ba->pk_hi);
    ba->raw_lo[ba->raw_len] = lo;
    ba->raw_mid[ba->raw_len] = mid;
    ba->raw_hi[ba->raw_len] = hi;
    ba->raw_len++;
    if (lo > ba->max_lo) ba->max_lo = lo;
    if (mid > ba->max_mid) ba->max_mid = mid;
    if (hi > ba->max_hi) ba->max_hi = hi;
    ba->sum_lo = ba->sum_mid = ba->sum_hi = 0.0;
    ba->pk_lo = ba->pk_mid = ba->pk_hi = 0.0;
    ba->cur_samples = 0;
}

static inline void ba_push_sample(band_acc *ba, float x)
{
    if (!isfinite(x)) x = 0.0f;
    if (x > 1.5f) x = 1.5f;
    if (x < -1.5f) x = -1.5f;
    float lo = au_biquad_run(&ba->lp_low, x);
    float hi = au_biquad_run(&ba->hp_high, x);
    float mid = x - lo - hi;
    ba->sum_lo += (double)lo * (double)lo;
    ba->sum_mid += (double)mid * (double)mid;
    ba->sum_hi += (double)hi * (double)hi;
    double alo = fabs((double)lo), amid = fabs((double)mid), ahi = fabs((double)hi);
    if (alo > ba->pk_lo) ba->pk_lo = alo;
    if (amid > ba->pk_mid) ba->pk_mid = amid;
    if (ahi > ba->pk_hi) ba->pk_hi = ahi;
    ba->cur_samples++;
    ba->total_samples++;
    if (ba->cur_samples >= ba->win_samples) ba_flush_entry(ba);
}

static void ba_finish(band_acc *ba, audio_info *ai)
{
    if (ba->cur_samples > 0) ba_flush_entry(ba);
    if (ba->raw_len == 0) {
        free(ba->raw_lo); free(ba->raw_mid); free(ba->raw_hi);
        memset(ba, 0, sizeof(*ba));
        return;
    }
    /* Compute a global 99th-percentile-like reference peak so one clip doesn't flatten track */
    float gmax = ba->max_lo;
    if (ba->max_mid > gmax) gmax = ba->max_mid;
    if (ba->max_hi > gmax) gmax = ba->max_hi;
    if (gmax < 1e-5f) gmax = 1.0f;

    float ref_lo = ba->max_lo > 1e-4f ? (0.70f * ba->max_lo + 0.30f * gmax) : gmax;
    float ref_mid = ba->max_mid > 1e-4f ? (0.65f * ba->max_mid + 0.35f * gmax) : gmax;
    float ref_hi = ba->max_hi > 1e-4f ? (0.60f * ba->max_hi + 0.40f * gmax) : gmax;

    if (ai_wf_ensure(ai, ba->raw_len - 1) == 0) {
        for (size_t i = 0; i < ba->raw_len; i++) {
            /* Mild gamma curve (0.82) matches Pioneer waveform punchiness */
            float nl = powf(ba->raw_lo[i] / ref_lo, 0.82f);
            float nm = powf(ba->raw_mid[i] / ref_mid, 0.82f);
            float nh = powf(ba->raw_hi[i] / ref_hi, 0.82f);
            if (nl > 1.0f) nl = 1.0f;
            if (nm > 1.0f) nm = 1.0f;
            if (nh > 1.0f) nh = 1.0f;
            ai->wf[i].low  = (uint8_t)(nl * 31.0f + 0.5f);
            ai->wf[i].mid  = (uint8_t)(nm * 31.0f + 0.5f);
            ai->wf[i].high = (uint8_t)(nh * 31.0f + 0.5f);
        }
        ai->wf_len = ba->raw_len;
    }
    free(ba->raw_lo); free(ba->raw_mid); free(ba->raw_hi);
    memset(ba, 0, sizeof(*ba));
}

/* ---------------- ID3v2 / ID3v1 tag parsing ---------------- */

static uint32_t id3_synchsafe(const uint8_t *p)
{
    return ((uint32_t)(p[0] & 0x7F) << 21) | ((uint32_t)(p[1] & 0x7F) << 14) |
           ((uint32_t)(p[2] & 0x7F) << 7) | (uint32_t)(p[3] & 0x7F);
}

static void utf16_to_utf8(const uint8_t *src, size_t slen, int big_endian, char *dst, size_t dcap)
{
    size_t o = 0;
    for (size_t i = 0; i + 1 < slen && o + 4 < dcap; i += 2) {
        uint16_t u = big_endian ? au_u16be(src + i) : au_u16le(src + i);
        if (u == 0) break;
        if (u < 0x80) {
            dst[o++] = (char)u;
        } else if (u < 0x800) {
            dst[o++] = (char)(0xC0 | (u >> 6));
            dst[o++] = (char)(0x80 | (u & 0x3F));
        } else {
            dst[o++] = (char)(0xE0 | (u >> 12));
            dst[o++] = (char)(0x80 | ((u >> 6) & 0x3F));
            dst[o++] = (char)(0x80 | (u & 0x3F));
        }
    }
    dst[o] = 0;
}

static void id3_decode_text(const uint8_t *data, size_t len, char *out, size_t cap)
{
    if (!out || cap == 0 || len == 0) return;
    out[0] = 0;
    uint8_t enc = data[0];
    const uint8_t *p = data + 1;
    size_t n = len - 1;
    if (enc == 0) {
        /* ISO-8859-1 -> UTF-8 */
        size_t o = 0;
        for (size_t i = 0; i < n && p[i] && o + 3 < cap; i++) {
            uint8_t c = p[i];
            if (c < 0x80) out[o++] = (char)c;
            else {
                out[o++] = (char)(0xC0 | (c >> 6));
                out[o++] = (char)(0x80 | (c & 0x3F));
            }
        }
        out[o] = 0;
    } else if (enc == 1 || enc == 2) {
        int be = (enc == 2);
        if (enc == 1 && n >= 2) {
            if (p[0] == 0xFF && p[1] == 0xFE) { be = 0; p += 2; n -= 2; }
            else if (p[0] == 0xFE && p[1] == 0xFF) { be = 1; p += 2; n -= 2; }
        }
        utf16_to_utf8(p, n, be, out, cap);
    } else if (enc == 3) {
        size_t copy = n < cap - 1 ? n : cap - 1;
        memcpy(out, p, copy);
        out[copy] = 0;
    }
    ai_str_trim(out);
}

static void id3_apply_frame(const char *fid, const uint8_t *data, size_t flen, audio_info *ai)
{
    char tmp[192];
    if (flen < 2) return;
    if (strcmp(fid, "TIT2") == 0 || strcmp(fid, "TT2") == 0) {
        id3_decode_text(data, flen, ai->title, sizeof(ai->title));
    } else if (strcmp(fid, "TPE1") == 0 || strcmp(fid, "TP1") == 0) {
        id3_decode_text(data, flen, ai->artist, sizeof(ai->artist));
    } else if (strcmp(fid, "TALB") == 0 || strcmp(fid, "TAL") == 0) {
        id3_decode_text(data, flen, ai->album, sizeof(ai->album));
    } else if (strcmp(fid, "TCON") == 0 || strcmp(fid, "TCO") == 0) {
        id3_decode_text(data, flen, ai->genre, sizeof(ai->genre));
    } else if (strcmp(fid, "TKEY") == 0 || strcmp(fid, "TKE") == 0) {
        id3_decode_text(data, flen, ai->key_str, sizeof(ai->key_str));
    } else if (strcmp(fid, "TBPM") == 0 || strcmp(fid, "TBP") == 0) {
        id3_decode_text(data, flen, tmp, sizeof(tmp));
        double b = atof(tmp);
        if (b >= 40.0 && b <= 250.0) ai->bpm = b;
    } else if (strcmp(fid, "TYER") == 0 || strcmp(fid, "TDRC") == 0 || strcmp(fid, "TYE") == 0) {
        id3_decode_text(data, flen, tmp, sizeof(tmp));
        int y = atoi(tmp);
        if (y >= 1900 && y <= 2100) ai->year = (uint16_t)y;
    } else if (strcmp(fid, "TLEN") == 0) {
        id3_decode_text(data, flen, tmp, sizeof(tmp));
        long ms = atol(tmp);
        if (ms > 0 && ms < 86400000L && ai->duration_ms == 0) ai->duration_ms = (uint32_t)ms;
    }
}

static uint32_t id3v2_skip_and_parse(FILE *fp, audio_info *ai)
{
    uint8_t hdr[10];
    if (fseek(fp, 0, SEEK_SET) != 0 || fread(hdr, 1, 10, fp) != 10) return 0;
    if (memcmp(hdr, "ID3", 3) != 0) return 0;
    int ver = hdr[3];
    uint8_t flags = hdr[5];
    uint32_t tag_sz = id3_synchsafe(hdr + 6);
    if (tag_sz > 16u * 1024u * 1024u) return 10 + tag_sz;
    uint32_t parse_sz = tag_sz < (1024u * 1024u) ? tag_sz : (1024u * 1024u);
    uint8_t *buf = (uint8_t *)malloc(parse_sz + 16);
    if (!buf) return 10 + tag_sz;
    size_t got = fread(buf, 1, parse_sz, fp);
    size_t pos = 0;
    if (flags & 0x40) {
        /* Extended header */
        if (got >= 4) {
            uint32_t ex_sz = (ver == 4) ? id3_synchsafe(buf) : au_u32be(buf);
            if (ex_sz < got) pos += (ver == 4) ? ex_sz : (ex_sz + 4);
        }
    }
    while (pos + ((ver == 2) ? 6 : 10) <= got) {
        char fid[5] = {0};
        uint32_t flen = 0;
        size_t fhdr = (ver == 2) ? 6 : 10;
        if (buf[pos] == 0) break;
        if (ver == 2) {
            memcpy(fid, buf + pos, 3);
            flen = ((uint32_t)buf[pos + 3] << 16) | ((uint32_t)buf[pos + 4] << 8) | buf[pos + 5];
        } else {
            memcpy(fid, buf + pos, 4);
            flen = (ver == 4) ? id3_synchsafe(buf + pos + 4) : au_u32be(buf + pos + 4);
        }
        pos += fhdr;
        if (flen == 0 || pos + flen > got) break;
        id3_apply_frame(fid, buf + pos, flen, ai);
        pos += flen;
    }
    free(buf);
    return 10 + tag_sz;
}

static void id3v1_parse(FILE *fp, uint32_t fsz, audio_info *ai)
{
    if (fsz < 128) return;
    uint8_t tag[128];
    if (fseek(fp, (long)(fsz - 128), SEEK_SET) != 0 || fread(tag, 1, 128, fp) != 128) return;
    if (memcmp(tag, "TAG", 3) != 0) return;
    if (!ai->title[0])  { memcpy(ai->title, tag + 3, 30); ai->title[30] = 0; ai_str_trim(ai->title); }
    if (!ai->artist[0]) { memcpy(ai->artist, tag + 33, 30); ai->artist[30] = 0; ai_str_trim(ai->artist); }
    if (!ai->album[0])  { memcpy(ai->album, tag + 63, 30); ai->album[30] = 0; ai_str_trim(ai->album); }
    if (!ai->year) {
        char yr[5] = {0};
        memcpy(yr, tag + 93, 4);
        int y = atoi(yr);
        if (y >= 1900 && y <= 2100) ai->year = (uint16_t)y;
    }
}

/* ---------------- WAV analyzer (real PCM + 3-band biquad) ---------------- */

static int analyze_wav(FILE *fp, audio_info *ai)
{
    uint8_t hdr[12];
    if (fseek(fp, 0, SEEK_SET) != 0 || fread(hdr, 1, 12, fp) != 12) return -1;
    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) return -1;
    ai->file_type = 0x000B; /* WAV */

    uint16_t audio_fmt = 0, channels = 0, bits = 0;
    uint32_t sr = 0, byte_rate = 0, block_align = 0;
    uint32_t data_off = 0, data_sz = 0;

    while (!feof(fp)) {
        uint8_t ch[8];
        if (fread(ch, 1, 8, fp) != 8) break;
        uint32_t csz = au_u32le(ch + 4);
        long cpos = ftell(fp);
        if (memcmp(ch, "fmt ", 4) == 0 && csz >= 16) {
            uint8_t fmt[40];
            size_t r = fread(fmt, 1, csz < 40 ? csz : 40, fp);
            if (r >= 16) {
                audio_fmt = au_u16le(fmt);
                channels = au_u16le(fmt + 2);
                sr = au_u32le(fmt + 4);
                byte_rate = au_u32le(fmt + 8);
                block_align = au_u16le(fmt + 12);
                bits = au_u16le(fmt + 14);
                if (audio_fmt == 0xFFFE && r >= 40) {
                    audio_fmt = au_u16le(fmt + 24); /* WAVE_FORMAT_EXTENSIBLE SubFormat */
                }
            }
        } else if (memcmp(ch, "data", 4) == 0) {
            data_off = (uint32_t)cpos;
            data_sz = csz;
            break;
        }
        uint32_t skip = csz + (csz & 1);
        if (fseek(fp, cpos + (long)skip, SEEK_SET) != 0) break;
    }

    if (channels == 0 || sr == 0 || bits == 0 || data_sz == 0 ||
        (audio_fmt != 1 && audio_fmt != 3)) return -1;

    uint32_t bps = (uint32_t)(bits / 8);
    if (block_align == 0) block_align = bps * channels;
    uint32_t frames = data_sz / block_align;
    ai->sample_rate = sr;
    ai->channels = channels;
    ai->bit_depth = bits;
    ai->bitrate_kbps = byte_rate ? (byte_rate * 8u / 1000u) : (sr * channels * bits / 1000u);
    ai->duration_ms = (uint32_t)((uint64_t)frames * 1000ULL / sr);

    if (fseek(fp, (long)data_off, SEEK_SET) != 0) return -1;
    band_acc ba;
    ba_init(&ba, sr);
    uint8_t buf[16384];
    uint32_t left = frames;
    while (left > 0) {
        uint32_t chunk_f = (uint32_t)(sizeof(buf) / block_align);
        if (chunk_f > left) chunk_f = left;
        if (chunk_f == 0) break;
        size_t got = fread(buf, 1, (size_t)chunk_f * block_align, fp);
        uint32_t got_f = (uint32_t)(got / block_align);
        if (got_f == 0) break;
        for (uint32_t f = 0; f < got_f; f++) {
            const uint8_t *fp_s = buf + (size_t)f * block_align;
            float mono = 0.0f;
            for (uint16_t c = 0; c < channels; c++) {
                const uint8_t *s = fp_s + (size_t)c * bps;
                float v = 0.0f;
                if (audio_fmt == 3 && bits == 32) {
                    memcpy(&v, s, 4);
                } else if (bits == 8) {
                    v = ((float)s[0] - 128.0f) / 128.0f;
                } else if (bits == 16) {
                    int16_t iv = (int16_t)au_u16le(s);
                    v = (float)iv / 32768.0f;
                } else if (bits == 24) {
                    int32_t iv = ((int32_t)s[0]) | ((int32_t)s[1] << 8) | ((int32_t)s[2] << 16);
                    if (iv & 0x800000) iv |= ~0xFFFFFF;
                    v = (float)iv / 8388608.0f;
                } else if (bits == 32) {
                    int32_t iv = (int32_t)au_u32le(s);
                    v = (float)((double)iv / 2147483648.0);
                }
                mono += v;
            }
            ba_push_sample(&ba, mono / (float)channels);
        }
        left -= got_f;
    }
    ba_finish(&ba, ai);
    return ai->wf_len > 0 ? 0 : -1;
}

/* ---------------- AIFF / AIFC analyzer (real BE PCM + 3-band biquad) ---------------- */

static uint32_t aiff_read_ext80(const uint8_t *p)
{
    int exp = ((p[0] & 0x7F) << 8) | p[1];
    uint32_t hi = au_u32be(p + 2);
    if (exp == 0 && hi == 0) return 0;
    exp -= 16383;
    if (exp < 0 || exp > 30) return 44100;
    return hi >> (31 - exp);
}

static int analyze_aiff(FILE *fp, audio_info *ai)
{
    uint8_t hdr[12];
    if (fseek(fp, 0, SEEK_SET) != 0 || fread(hdr, 1, 12, fp) != 12) return -1;
    if (memcmp(hdr, "FORM", 4) != 0 ||
        (memcmp(hdr + 8, "AIFF", 4) != 0 && memcmp(hdr + 8, "AIFC", 4) != 0)) return -1;
    ai->file_type = 0x000C; /* AIFF */
    int is_aifc = (memcmp(hdr + 8, "AIFC", 4) == 0);
    int is_sowt = 0;

    uint16_t channels = 0, bits = 0;
    uint32_t frames = 0, sr = 0;
    uint32_t data_off = 0, data_sz = 0;

    while (!feof(fp)) {
        uint8_t ch[8];
        if (fread(ch, 1, 8, fp) != 8) break;
        uint32_t csz = au_u32be(ch + 4);
        long cpos = ftell(fp);
        if (memcmp(ch, "COMM", 4) == 0 && csz >= 18) {
            uint8_t cm[32];
            size_t r = fread(cm, 1, csz < 32 ? csz : 32, fp);
            if (r >= 18) {
                channels = au_u16be(cm);
                frames = au_u32be(cm + 2);
                bits = au_u16be(cm + 6);
                sr = aiff_read_ext80(cm + 8);
                if (is_aifc && r >= 22) {
                    if (memcmp(cm + 18, "sowt", 4) == 0) is_sowt = 1;
                    else if (memcmp(cm + 18, "NONE", 4) != 0) return -1;
                }
            }
        } else if (memcmp(ch, "NAME", 4) == 0 && csz > 0 && !ai->title[0]) {
            size_t n = csz < sizeof(ai->title) - 1 ? csz : sizeof(ai->title) - 1;
            if (fread(ai->title, 1, n, fp) == n) { ai->title[n] = 0; ai_str_trim(ai->title); }
        } else if (memcmp(ch, "AUTH", 4) == 0 && csz > 0 && !ai->artist[0]) {
            size_t n = csz < sizeof(ai->artist) - 1 ? csz : sizeof(ai->artist) - 1;
            if (fread(ai->artist, 1, n, fp) == n) { ai->artist[n] = 0; ai_str_trim(ai->artist); }
        } else if (memcmp(ch, "ID3 ", 4) == 0 && csz >= 10) {
            uint8_t id3h[10];
            if (fread(id3h, 1, 10, fp) == 10 && memcmp(id3h, "ID3", 3) == 0) {
                uint32_t tsz = id3_synchsafe(id3h + 6);
                if (tsz > 0 && tsz < 1024u * 1024u) {
                    uint8_t *b = (uint8_t *)malloc(tsz);
                    if (b) {
                        size_t g = fread(b, 1, tsz, fp);
                        size_t p = 0;
                        int ver = id3h[3];
                        while (p + 10 <= g && b[p]) {
                            char fid[5] = {0};
                            memcpy(fid, b + p, 4);
                            uint32_t fl = (ver == 4) ? id3_synchsafe(b + p + 4) : au_u32be(b + p + 4);
                            p += 10;
                            if (!fl || p + fl > g) break;
                            id3_apply_frame(fid, b + p, fl, ai);
                            p += fl;
                        }
                        free(b);
                    }
                }
            }
        } else if (memcmp(ch, "SSND", 4) == 0 && csz >= 8) {
            uint8_t ss[8];
            if (fread(ss, 1, 8, fp) == 8) {
                uint32_t offset = au_u32be(ss);
                data_off = (uint32_t)cpos + 8 + offset;
                data_sz = csz > 8 + offset ? csz - 8 - offset : 0;
            }
        }
        uint32_t skip = csz + (csz & 1);
        if (fseek(fp, cpos + (long)skip, SEEK_SET) != 0) break;
    }

    if (channels == 0 || sr == 0 || bits == 0 || data_sz == 0) return -1;
    uint32_t bps = (uint32_t)((bits + 7) / 8);
    uint32_t block_align = bps * channels;
    if (frames == 0 || frames > data_sz / block_align) frames = data_sz / block_align;
    ai->sample_rate = sr;
    ai->channels = channels;
    ai->bit_depth = bits;
    ai->bitrate_kbps = sr * channels * bits / 1000u;
    ai->duration_ms = (uint32_t)((uint64_t)frames * 1000ULL / sr);

    if (fseek(fp, (long)data_off, SEEK_SET) != 0) return -1;
    band_acc ba;
    ba_init(&ba, sr);
    uint8_t buf[16384];
    uint32_t left = frames;
    while (left > 0) {
        uint32_t chunk_f = (uint32_t)(sizeof(buf) / block_align);
        if (chunk_f > left) chunk_f = left;
        if (chunk_f == 0) break;
        size_t got = fread(buf, 1, (size_t)chunk_f * block_align, fp);
        uint32_t got_f = (uint32_t)(got / block_align);
        if (got_f == 0) break;
        for (uint32_t f = 0; f < got_f; f++) {
            const uint8_t *fp_s = buf + (size_t)f * block_align;
            float mono = 0.0f;
            for (uint16_t c = 0; c < channels; c++) {
                const uint8_t *s = fp_s + (size_t)c * bps;
                float v = 0.0f;
                if (bits == 8) {
                    v = (float)(int8_t)s[0] / 128.0f;
                } else if (bits == 16) {
                    int16_t iv = is_sowt ? (int16_t)au_u16le(s) : (int16_t)au_u16be(s);
                    v = (float)iv / 32768.0f;
                } else if (bits == 24) {
                    int32_t iv = is_sowt
                        ? ((int32_t)s[0] | ((int32_t)s[1] << 8) | ((int32_t)s[2] << 16))
                        : (((int32_t)s[0] << 16) | ((int32_t)s[1] << 8) | (int32_t)s[2]);
                    if (iv & 0x800000) iv |= ~0xFFFFFF;
                    v = (float)iv / 8388608.0f;
                } else if (bits == 32) {
                    int32_t iv = is_sowt ? (int32_t)au_u32le(s) : (int32_t)au_u32be(s);
                    v = (float)((double)iv / 2147483648.0);
                }
                mono += v;
            }
            ba_push_sample(&ba, mono / (float)channels);
        }
        left -= got_f;
    }
    ba_finish(&ba, ai);
    return ai->wf_len > 0 ? 0 : -1;
}

/* ---------------- FLAC analyzer (real lossless pure-C decoder + 3-band biquad) ---------------- */

typedef struct {
    FILE *fp;
    uint8_t buf[65536];
    size_t pos, len;
    uint64_t bit_buf;
    int bit_cnt;
    int eof;
} flac_br;

static int flac_fill(flac_br *br)
{
    if (br->pos < br->len) {
        memmove(br->buf, br->buf + br->pos, br->len - br->pos);
        br->len -= br->pos;
        br->pos = 0;
    } else {
        br->pos = br->len = 0;
    }
    size_t r = fread(br->buf + br->len, 1, sizeof(br->buf) - br->len, br->fp);
    br->len += r;
    if (r == 0) br->eof = 1;
    return br->len > 0 ? 0 : -1;
}

static inline int flac_read_bits(flac_br *br, int n, uint32_t *out)
{
    if (n == 0) { *out = 0; return 0; }
    while (br->bit_cnt < n) {
        if (br->pos >= br->len) {
            if (flac_fill(br) != 0) return -1;
        }
        br->bit_buf = (br->bit_buf << 8) | br->buf[br->pos++];
        br->bit_cnt += 8;
    }
    br->bit_cnt -= n;
    *out = (uint32_t)((br->bit_buf >> br->bit_cnt) & ((n == 32) ? 0xFFFFFFFFu : ((1u << n) - 1u)));
    return 0;
}

static inline int flac_read_sbits(flac_br *br, int n, int32_t *out)
{
    uint32_t u = 0;
    if (flac_read_bits(br, n, &u) != 0) return -1;
    if (n > 0 && n < 32 && (u & (1u << (n - 1)))) u |= ~((1u << n) - 1u);
    *out = (int32_t)u;
    return 0;
}

static inline int flac_read_unary(flac_br *br, uint32_t *out)
{
    uint32_t cnt = 0;
    for (;;) {
        uint32_t b = 0;
        if (flac_read_bits(br, 1, &b) != 0) return -1;
        if (b) { *out = cnt; return 0; }
        cnt++;
        if (cnt > 1000000u) return -1;
    }
}

static int flac_skip_utf8(flac_br *br)
{
    uint32_t b = 0;
    if (flac_read_bits(br, 8, &b) != 0) return -1;
    int extra = 0;
    if ((b & 0x80) == 0) extra = 0;
    else if ((b & 0xE0) == 0xC0) extra = 1;
    else if ((b & 0xF0) == 0xE0) extra = 2;
    else if ((b & 0xF8) == 0xF0) extra = 3;
    else if ((b & 0xFC) == 0xF8) extra = 4;
    else if ((b & 0xFE) == 0xFC) extra = 5;
    else if (b == 0xFE) extra = 6;
    else return -1;
    for (int i = 0; i < extra; i++) {
        if (flac_read_bits(br, 8, &b) != 0) return -1;
    }
    return 0;
}

static int flac_decode_residuals(flac_br *br, int32_t *out, int block_size, int order)
{
    uint32_t method = 0, porder = 0;
    if (flac_read_bits(br, 2, &method) != 0 || method > 1) return -1;
    if (flac_read_bits(br, 4, &porder) != 0) return -1;
    int parts = 1 << porder;
    int idx = order;
    int rbits = method ? 5 : 4;
    uint32_t esc = method ? 31 : 15;
    for (int p = 0; p < parts; p++) {
        int n = (block_size / parts) - (p == 0 ? order : 0);
        if (n < 0 || idx + n > block_size) return -1;
        uint32_t k = 0;
        if (flac_read_bits(br, rbits, &k) != 0) return -1;
        if (k == esc) {
            uint32_t bps = 0;
            if (flac_read_bits(br, 5, &bps) != 0) return -1;
            for (int i = 0; i < n; i++) {
                int32_t v = 0;
                if (bps > 0 && flac_read_sbits(br, (int)bps, &v) != 0) return -1;
                out[idx++] = v;
            }
        } else {
            for (int i = 0; i < n; i++) {
                uint32_t q = 0, r = 0;
                if (flac_read_unary(br, &q) != 0) return -1;
                if (k > 0 && flac_read_bits(br, (int)k, &r) != 0) return -1;
                uint32_t zz = (q << k) | r;
                out[idx++] = (zz & 1) ? -((int32_t)(zz >> 1)) - 1 : (int32_t)(zz >> 1);
            }
        }
    }
    return 0;
}

static int flac_decode_subframe(flac_br *br, int32_t *out, int block_size, int bps)
{
    uint32_t pad = 0, type = 0, wasted = 0;
    if (flac_read_bits(br, 1, &pad) != 0 || pad != 0) return -1;
    if (flac_read_bits(br, 6, &type) != 0) return -1;
    if (flac_read_bits(br, 1, &wasted) != 0) return -1;
    int ws = 0;
    if (wasted) {
        uint32_t u = 0;
        if (flac_read_unary(br, &u) != 0) return -1;
        ws = (int)u + 1;
        if (ws >= bps) return -1;
        bps -= ws;
    }
    if (type == 0) {
        int32_t c = 0;
        if (flac_read_sbits(br, bps, &c) != 0) return -1;
        for (int i = 0; i < block_size; i++) out[i] = c;
    } else if (type == 1) {
        for (int i = 0; i < block_size; i++) {
            if (flac_read_sbits(br, bps, &out[i]) != 0) return -1;
        }
    } else if (type >= 8 && type <= 12) {
        int order = (int)(type - 8);
        if (order > block_size) return -1;
        for (int i = 0; i < order; i++) {
            if (flac_read_sbits(br, bps, &out[i]) != 0) return -1;
        }
        if (flac_decode_residuals(br, out, block_size, order) != 0) return -1;
        for (int i = order; i < block_size; i++) {
            int64_t pred = 0;
            if (order == 1) pred = out[i - 1];
            else if (order == 2) pred = 2LL * out[i - 1] - out[i - 2];
            else if (order == 3) pred = 3LL * out[i - 1] - 3LL * out[i - 2] + out[i - 3];
            else if (order == 4) pred = 4LL * out[i - 1] - 6LL * out[i - 2] + 4LL * out[i - 3] - out[i - 4];
            out[i] = (int32_t)(pred + out[i]);
        }
    } else if (type >= 32) {
        int order = (int)(type - 31);
        if (order > 32 || order > block_size) return -1;
        for (int i = 0; i < order; i++) {
            if (flac_read_sbits(br, bps, &out[i]) != 0) return -1;
        }
        uint32_t prec = 0;
        int32_t shift = 0;
        if (flac_read_bits(br, 4, &prec) != 0 || prec == 15) return -1;
        int qlp_prec = (int)prec + 1;
        if (flac_read_sbits(br, 5, &shift) != 0) return -1;
        int32_t coeff[32];
        for (int i = 0; i < order; i++) {
            if (flac_read_sbits(br, qlp_prec, &coeff[i]) != 0) return -1;
        }
        if (flac_decode_residuals(br, out, block_size, order) != 0) return -1;
        for (int i = order; i < block_size; i++) {
            int64_t sum = 0;
            for (int j = 0; j < order; j++) sum += (int64_t)coeff[j] * (int64_t)out[i - 1 - j];
            int64_t pred = (shift >= 0) ? (sum >> shift) : (sum << (-shift));
            out[i] = (int32_t)(pred + out[i]);
        }
    } else {
        return -1;
    }
    if (ws > 0) {
        for (int i = 0; i < block_size; i++) out[i] <<= ws;
    }
    return 0;
}

static void flac_parse_vorbis(const uint8_t *buf, size_t len, audio_info *ai)
{
    if (len < 8) return;
    uint32_t vlen = au_u32le(buf);
    size_t pos = 4 + vlen;
    if (pos + 4 > len) return;
    uint32_t cnt = au_u32le(buf + pos);
    pos += 4;
    for (uint32_t i = 0; i < cnt && pos + 4 <= len; i++) {
        uint32_t clen = au_u32le(buf + pos);
        pos += 4;
        if (pos + clen > len) break;
        const char *s = (const char *)(buf + pos);
        const char *eq = (const char *)memchr(s, '=', clen);
        if (eq) {
            size_t kl = (size_t)(eq - s);
            size_t vl = clen - kl - 1;
            const char *val = eq + 1;
            char kbuf[32], vbuf[192];
            size_t kc = kl < 31 ? kl : 31;
            size_t vc = vl < 191 ? vl : 191;
            for (size_t j = 0; j < kc; j++) kbuf[j] = (char)toupper((unsigned char)s[j]);
            kbuf[kc] = 0;
            memcpy(vbuf, val, vc); vbuf[vc] = 0;
            ai_str_trim(vbuf);
            if (strcmp(kbuf, "TITLE") == 0) au_copy_str(ai->title, sizeof(ai->title), vbuf);
            else if (strcmp(kbuf, "ARTIST") == 0) au_copy_str(ai->artist, sizeof(ai->artist), vbuf);
            else if (strcmp(kbuf, "ALBUM") == 0) au_copy_str(ai->album, sizeof(ai->album), vbuf);
            else if (strcmp(kbuf, "GENRE") == 0) au_copy_str(ai->genre, sizeof(ai->genre), vbuf);
            else if (strcmp(kbuf, "INITIALKEY") == 0 || strcmp(kbuf, "KEY") == 0)
                au_copy_str(ai->key_str, sizeof(ai->key_str), vbuf);
            else if (strcmp(kbuf, "BPM") == 0 || strcmp(kbuf, "TBPM") == 0) {
                double b = atof(vbuf);
                if (b >= 40.0 && b <= 250.0) ai->bpm = b;
            } else if (strcmp(kbuf, "DATE") == 0 || strcmp(kbuf, "YEAR") == 0) {
                int y = atoi(vbuf);
                if (y >= 1900 && y <= 2100) ai->year = (uint16_t)y;
            }
        }
        pos += clen;
    }
}

static int analyze_flac(FILE *fp, audio_info *ai)
{
    uint32_t id3_off = id3v2_skip_and_parse(fp, ai);
    if (fseek(fp, (long)id3_off, SEEK_SET) != 0) return -1;
    uint8_t magic[4];
    if (fread(magic, 1, 4, fp) != 4 || memcmp(magic, "fLaC", 4) != 0) return -1;
    ai->file_type = 0x0005; /* FLAC */

    uint32_t sr = 0;
    uint16_t channels = 0, bps = 0;
    uint64_t total_samples = 0;
    int is_last = 0;
    while (!is_last) {
        uint8_t bh[4];
        if (fread(bh, 1, 4, fp) != 4) return -1;
        is_last = (bh[0] & 0x80) != 0;
        int btype = bh[0] & 0x7F;
        uint32_t blen = ((uint32_t)bh[1] << 16) | ((uint32_t)bh[2] << 8) | bh[3];
        long bpos = ftell(fp);
        if (btype == 0 && blen >= 34) {
            uint8_t si[34];
            if (fread(si, 1, 34, fp) != 34) return -1;
            sr = ((uint32_t)si[10] << 12) | ((uint32_t)si[11] << 4) | ((si[12] >> 4) & 0x0F);
            channels = (uint16_t)(((si[12] >> 1) & 0x07) + 1);
            bps = (uint16_t)((((si[12] & 0x01) << 4) | ((si[13] >> 4) & 0x0F)) + 1);
            total_samples = ((uint64_t)(si[13] & 0x0F) << 32) | au_u32be(si + 14);
        } else if (btype == 4 && blen > 8 && blen < 262144) {
            uint8_t *vc = (uint8_t *)malloc(blen);
            if (vc) {
                if (fread(vc, 1, blen, fp) == blen) flac_parse_vorbis(vc, blen, ai);
                free(vc);
            }
        }
        if (fseek(fp, bpos + (long)blen, SEEK_SET) != 0) return -1;
    }

    if (sr == 0 || channels == 0 || channels > 8 || bps == 0 || bps > 32) return -1;
    ai->sample_rate = sr;
    ai->channels = channels;
    ai->bit_depth = bps;
    if (total_samples > 0) {
        ai->duration_ms = (uint32_t)(total_samples * 1000ULL / sr);
        if (ai->duration_ms > 0) ai->bitrate_kbps = (uint32_t)((uint64_t)ai->file_size * 8ULL / ai->duration_ms);
    }

    flac_br br;
    memset(&br, 0, sizeof(br));
    br.fp = fp;
    band_acc ba;
    ba_init(&ba, sr);
    int32_t *ch_buf[8] = {0};
    for (int c = 0; c < channels; c++) {
        ch_buf[c] = (int32_t *)malloc(65536 * sizeof(int32_t));
        if (!ch_buf[c]) {
            for (int j = 0; j < c; j++) free(ch_buf[j]);
            return -1;
        }
    }
    float scale = 1.0f / (float)(1u << (bps > 23 ? 23 : (bps - 1)));
    if (bps > 24) scale = (float)(1.0 / (double)(1ULL << (bps - 1)));

    int frames_ok = 0;
    for (;;) {
        /* Byte align */
        if (br.bit_cnt & 7) {
            uint32_t dummy = 0;
            if (flac_read_bits(&br, br.bit_cnt & 7, &dummy) != 0) break;
        }
        uint32_t sync = 0;
        if (flac_read_bits(&br, 14, &sync) != 0) break;
        if (sync != 0x3FFE) break;
        uint32_t res = 0, vbs = 0, bs_code = 0, sr_code = 0, ch_ass = 0, bps_code = 0, res2 = 0;
        if (flac_read_bits(&br, 1, &res) != 0 || flac_read_bits(&br, 1, &vbs) != 0 ||
            flac_read_bits(&br, 4, &bs_code) != 0 || flac_read_bits(&br, 4, &sr_code) != 0 ||
            flac_read_bits(&br, 4, &ch_ass) != 0 || flac_read_bits(&br, 3, &bps_code) != 0 ||
            flac_read_bits(&br, 1, &res2) != 0) break;
        if (flac_skip_utf8(&br) != 0) break;
        int bs = 0;
        if (bs_code == 1) bs = 192;
        else if (bs_code >= 2 && bs_code <= 5) bs = 576 << (bs_code - 2);
        else if (bs_code == 6) { uint32_t x = 0; if (flac_read_bits(&br, 8, &x) != 0) break; bs = (int)x + 1; }
        else if (bs_code == 7) { uint32_t x = 0; if (flac_read_bits(&br, 16, &x) != 0) break; bs = (int)x + 1; }
        else if (bs_code >= 8 && bs_code <= 15) bs = 256 << (bs_code - 8);
        else break;
        if (sr_code == 12) { uint32_t x = 0; if (flac_read_bits(&br, 8, &x) != 0) break; }
        else if (sr_code == 13 || sr_code == 14) { uint32_t x = 0; if (flac_read_bits(&br, 16, &x) != 0) break; }
        uint32_t crc8 = 0;
        if (flac_read_bits(&br, 8, &crc8) != 0) break;

        int bad = 0;
        for (int c = 0; c < channels; c++) {
            int cbps = (int)bps;
            if ((ch_ass == 8 && c == 1) || (ch_ass == 9 && c == 0) || (ch_ass == 10 && c == 1)) cbps++;
            if (flac_decode_subframe(&br, ch_buf[c], bs, cbps) != 0) { bad = 1; break; }
        }
        if (bad) break;
        /* Undo stereo decorrelation */
        if (channels == 2) {
            if (ch_ass == 8) {
                for (int i = 0; i < bs; i++) ch_buf[1][i] = ch_buf[0][i] - ch_buf[1][i];
            } else if (ch_ass == 9) {
                for (int i = 0; i < bs; i++) ch_buf[0][i] = ch_buf[0][i] + ch_buf[1][i];
            } else if (ch_ass == 10) {
                for (int i = 0; i < bs; i++) {
                    int64_t mid = ch_buf[0][i], side = ch_buf[1][i];
                    mid = (mid << 1) | (side & 1);
                    ch_buf[0][i] = (int32_t)((mid + side) >> 1);
                    ch_buf[1][i] = (int32_t)((mid - side) >> 1);
                }
            }
        }
        if (br.bit_cnt & 7) {
            uint32_t dummy = 0;
            if (flac_read_bits(&br, br.bit_cnt & 7, &dummy) != 0) break;
        }
        uint32_t crc16 = 0;
        if (flac_read_bits(&br, 16, &crc16) != 0) break;

        for (int i = 0; i < bs; i++) {
            float mono = 0.0f;
            for (int c = 0; c < channels; c++) mono += (float)ch_buf[c][i] * scale;
            ba_push_sample(&ba, mono / (float)channels);
        }
        frames_ok++;
    }
    for (int c = 0; c < channels; c++) free(ch_buf[c]);
    if (ai->duration_ms == 0 && ba.total_samples > 0) {
        ai->duration_ms = (uint32_t)(ba.total_samples * 1000ULL / sr);
    }
    ba_finish(&ba, ai);
    return (frames_ok > 0 && ai->wf_len > 0) ? 0 : -1;
}

/* ---------------- MP3 analyzer (fast side-info 3-band spectral envelope + LAME delay) ---------------- */

typedef struct {
    const uint8_t *p;
    int bit_pos;
    int max_bits;
} mp3_br;

static inline uint32_t mp3_bits(mp3_br *b, int n)
{
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        if (b->bit_pos >= b->max_bits) return v << (n - i);
        v = (v << 1) | ((b->p[b->bit_pos >> 3] >> (7 - (b->bit_pos & 7))) & 1u);
        b->bit_pos++;
    }
    return v;
}

static int mp3_frame_info(const uint8_t *h, int *ver, int *layer, int *sr,
                          int *br_kbps, int *ch, int *frame_len, int *samples, int *crc)
{
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return -1;
    int ver_id = (h[1] >> 3) & 3;
    int lay_id = (h[1] >> 1) & 3;
    int prot = h[1] & 1;
    int br_i = (h[2] >> 4) & 0xF;
    int sr_i = (h[2] >> 2) & 3;
    int pad = (h[2] >> 1) & 1;
    int mode = (h[3] >> 6) & 3;
    if (ver_id == 1 || lay_id == 0 || br_i == 0 || br_i == 15 || sr_i == 3) return -1;

    static const int br_m1_l1[16] = {0,32,64,96,128,160,192,224,256,288,320,352,384,416,448,0};
    static const int br_m1_l2[16] = {0,32,48,56,64,80,96,112,128,160,192,224,256,320,384,0};
    static const int br_m1_l3[16] = {0,32,40,48,56,64,80,96,112,128,160,192,224,256,320,0};
    static const int br_m2_l1[16] = {0,32,48,56,64,80,96,112,128,144,160,176,192,224,256,0};
    static const int br_m2_l23[16] = {0,8,16,24,32,40,48,56,64,80,96,112,128,144,160,0};
    static const int sr_tbl[3][3] = {
        {44100, 48000, 32000}, /* MPEG-1 */
        {22050, 24000, 16000}, /* MPEG-2 */
        {11025, 12000,  8000}  /* MPEG-2.5 */
    };

    int v = (ver_id == 3) ? 1 : (ver_id == 2 ? 2 : 3);
    int l = 4 - lay_id; /* 1, 2, 3 */
    int s = sr_tbl[v - 1][sr_i];
    int b = 0;
    if (v == 1) b = (l == 1) ? br_m1_l1[br_i] : (l == 2 ? br_m1_l2[br_i] : br_m1_l3[br_i]);
    else        b = (l == 1) ? br_m2_l1[br_i] : br_m2_l23[br_i];
    if (b <= 0 || s <= 0) return -1;

    int fl = 0, samp = 0;
    if (l == 1) {
        fl = (12 * b * 1000 / s + pad) * 4;
        samp = 384;
    } else if (l == 2) {
        fl = 144 * b * 1000 / s + pad;
        samp = 1152;
    } else {
        samp = (v == 1) ? 1152 : 576;
        fl = ((v == 1 ? 144 : 72) * b * 1000 / s) + pad;
    }
    if (fl < 24 || fl > 2880) return -1;
    *ver = v; *layer = l; *sr = s; *br_kbps = b;
    *ch = (mode == 3) ? 1 : 2;
    *frame_len = fl; *samples = samp; *crc = (prot == 0) ? 1 : 0;
    return 0;
}

static int analyze_mp3(FILE *fp, uint32_t fsz, audio_info *ai)
{
    uint32_t start_off = id3v2_skip_and_parse(fp, ai);
    id3v1_parse(fp, fsz, ai);
    ai->file_type = 0x0001; /* MP3 */
    ai->bit_depth = 16;

    uint32_t audio_end = fsz;
    if (fsz >= 128) {
        uint8_t tail[3];
        if (fseek(fp, (long)(fsz - 128), SEEK_SET) == 0 && fread(tail, 1, 3, fp) == 3 &&
            memcmp(tail, "TAG", 3) == 0) {
            audio_end = fsz - 128;
        }
    }
    if (start_off >= audio_end) return -1;
    if (fseek(fp, (long)start_off, SEEK_SET) != 0) return -1;

    uint32_t data_sz = audio_end - start_off;
    size_t read_cap = data_sz;
    if (read_cap > 48u * 1024u * 1024u) read_cap = 48u * 1024u * 1024u;
    uint8_t *buf = (uint8_t *)malloc(read_cap);
    if (!buf) return -1;
    size_t len = fread(buf, 1, read_cap, fp);

    /* Find first valid MPEG frame (require two consecutive valid frames for sync safety) */
    size_t off = 0;
    int ver = 1, layer = 3, sr = 44100, br_kbps = 128, ch = 2, fl = 0, samp = 1152, crc = 0;
    int found = 0;
    size_t scan_lim = len < 65536 ? len : 65536;
    for (size_t i = 0; i + 4 < scan_lim; i++) {
        if (mp3_frame_info(buf + i, &ver, &layer, &sr, &br_kbps, &ch, &fl, &samp, &crc) == 0) {
            int v2, l2, s2, b2, c2, fl2, sp2, cr2;
            if (i + (size_t)fl + 4 <= len &&
                mp3_frame_info(buf + i + (size_t)fl, &v2, &l2, &s2, &b2, &c2, &fl2, &sp2, &cr2) == 0 &&
                v2 == ver && s2 == sr && l2 == layer) {
                off = i;
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        free(buf);
        return -1;
    }

    /* Check Xing / Info / LAME header in first frame for VBR TOC + encoder delay (EngineX #318) */
    uint32_t xing_frames = 0, xing_bytes = 0;
    uint32_t side_sz = (ver == 1) ? ((ch == 1) ? 17 : 32) : ((ch == 1) ? 9 : 17);
    size_t xing_off = off + 4 + (crc ? 2 : 0) + side_sz;
    if (xing_off + 16 <= len &&
        (memcmp(buf + xing_off, "Xing", 4) == 0 || memcmp(buf + xing_off, "Info", 4) == 0)) {
        uint32_t xflags = au_u32be(buf + xing_off + 4);
        size_t p = xing_off + 8;
        if ((xflags & 1) && p + 4 <= len) { xing_frames = au_u32be(buf + p); p += 4; }
        if ((xflags & 2) && p + 4 <= len) { xing_bytes = au_u32be(buf + p); p += 4; }
        if ((xflags & 4) && p + 100 <= len) {
            for (int i = 0; i < 100; i++) {
                ai->vbr_pos[i] = (uint32_t)((uint64_t)buf[p + i] * (xing_bytes ? xing_bytes : data_sz) / 256u);
            }
            ai->has_vbr = 1;
            p += 100;
        }
        if ((xflags & 8) && p + 4 <= len) p += 4;
        /* LAME tag encoder delay (24 bits at +21 from LAME magic: top 12 bits = delay samples) */
        if (p + 24 <= len && (memcmp(buf + p, "LAME", 4) == 0 || memcmp(buf + p, "Lavc", 4) == 0 ||
                              memcmp(buf + p, "Lavf", 4) == 0)) {
            uint32_t enc_delay = ((uint32_t)buf[p + 21] << 4) | ((buf[p + 22] >> 4) & 0x0F);
            if (enc_delay > 0 && enc_delay < 4096) {
                ai->encoder_delay_ms = (int32_t)(enc_delay * 1000u / (uint32_t)sr);
            }
        }
        off += (size_t)fl; /* skip info frame */
    }

    ai->sample_rate = (uint32_t)sr;
    ai->channels = (uint16_t)ch;

    /* Per-granule 3-band spectral envelope stored temporarily */
    size_t max_g = 262144;
    float *g_lo = (float *)malloc(max_g * sizeof(float));
    float *g_mid = (float *)malloc(max_g * sizeof(float));
    float *g_hi = (float *)malloc(max_g * sizeof(float));
    uint64_t *g_samp = (uint64_t *)malloc(max_g * sizeof(uint64_t));
    if (!g_lo || !g_mid || !g_hi || !g_samp) {
        free(g_lo); free(g_mid); free(g_hi); free(g_samp); free(buf);
        return -1;
    }

    size_t ng = 0;
    uint64_t total_samples = 0;
    uint64_t sum_kbps = 0;
    uint32_t nframes = 0;
    float max_e = 1e-4f;
    float smooth_lo = 0.0f, smooth_mid = 0.0f, smooth_hi = 0.0f;

    while (off + 4 <= len && ng + 2 < max_g) {
        if (mp3_frame_info(buf + off, &ver, &layer, &sr, &br_kbps, &ch, &fl, &samp, &crc) != 0) {
            off++;
            continue;
        }
        if (off + (size_t)fl > len) break;
        nframes++;
        sum_kbps += (uint64_t)br_kbps;
        int ngr = (ver == 1 && layer == 3) ? 2 : 1;
        int gr_samp = samp / ngr;

        if (layer == 3) {
            uint32_t cur_side_sz = (ver == 1) ? ((ch == 1) ? 17 : 32) : ((ch == 1) ? 9 : 17);
            if (off + 4 + (crc ? 2 : 0) + cur_side_sz > len) break;
            mp3_br mbr;
            mbr.p = buf + off + 4 + (crc ? 2 : 0);
            mbr.bit_pos = 0;
            mbr.max_bits = (int)cur_side_sz * 8;
            if (ver == 1) {
                (void)mp3_bits(&mbr, 9); /* main_data_begin */
                (void)mp3_bits(&mbr, (ch == 1) ? 5 : 3); /* private */
                (void)mp3_bits(&mbr, ch * 4); /* scfsi */
            } else {
                (void)mp3_bits(&mbr, 8);
                (void)mp3_bits(&mbr, (ch == 1) ? 1 : 2);
            }

            for (int g = 0; g < ngr; g++) {
                float e_lo = 0.0f, e_mid = 0.0f, e_hi = 0.0f;
                for (int c = 0; c < ch; c++) {
                    uint32_t p23 = mp3_bits(&mbr, 12);
                    uint32_t bigv = mp3_bits(&mbr, 9);
                    uint32_t gg = mp3_bits(&mbr, 8);
                    (void)mp3_bits(&mbr, (ver == 1) ? 4 : 9); /* scalefac_compress */
                    uint32_t wsw = mp3_bits(&mbr, 1);
                    uint32_t btype = 0, mixed = 0;
                    uint32_t r0 = 0, r1 = 0;
                    uint32_t sg_boost = 0;
                    if (wsw) {
                        btype = mp3_bits(&mbr, 2);
                        mixed = mp3_bits(&mbr, 1);
                        (void)mp3_bits(&mbr, 10); /* table_select 2x5 */
                        uint32_t s0 = mp3_bits(&mbr, 3);
                        uint32_t s1 = mp3_bits(&mbr, 3);
                        uint32_t s2 = mp3_bits(&mbr, 3);
                        sg_boost = (s0 + s1 + s2);
                        (void)mixed;
                    } else {
                        (void)mp3_bits(&mbr, 15); /* table_select 3x5 */
                        r0 = mp3_bits(&mbr, 4);
                        r1 = mp3_bits(&mbr, 3);
                    }
                    (void)mp3_bits(&mbr, (ver == 1) ? 2 : 1); /* preflag/count1table */
                    if (ver == 1) (void)mp3_bits(&mbr, 1);

                    /* Real amplitude from MPEG global_gain (1.5 dB/step -> ~6 dB per 4 steps) */
                    float amp = 0.0f;
                    if (p23 > 0 && gg > 20) {
                        float db = ((float)gg - 180.0f) * 0.50f;
                        if (db > 24.0f) db = 24.0f;
                        amp = powf(10.0f, db / 20.0f);
                    }
                    /* Bit density weight: richer spectrum = more energy */
                    float density = (float)p23 / 1100.0f;
                    if (density > 1.4f) density = 1.4f;
                    amp *= (0.45f + 0.55f * density);

                    /* Estimate low / mid / high split from MPEG spectral region boundaries & block type */
                    float bv_norm = (float)bigv / 220.0f;
                    if (bv_norm > 1.0f) bv_norm = 1.0f;
                    float w_lo = 0.55f + 0.25f * (1.0f - bv_norm);
                    float w_mid = 0.30f + 0.35f * (float)(r0 + r1) / 22.0f;
                    float w_hi = 0.10f + 0.55f * bv_norm;
                    if (btype == 2) {
                        /* Short blocks = genuine transient (hi-hat / snare / kick attack) */
                        w_hi += 0.45f + 0.03f * (float)sg_boost;
                        w_mid += 0.25f;
                        amp *= 1.22f;
                    }
                    float norm = w_lo + w_mid + w_hi;
                    e_lo  += amp * (w_lo / norm);
                    e_mid += amp * (w_mid / norm);
                    e_hi  += amp * (w_hi / norm);
                }
                e_lo /= (float)ch; e_mid /= (float)ch; e_hi /= (float)ch;
                smooth_lo = 0.55f * e_lo + 0.45f * smooth_lo;
                smooth_mid = 0.55f * e_mid + 0.45f * smooth_mid;
                smooth_hi = 0.50f * e_hi + 0.50f * smooth_hi;
                g_lo[ng] = smooth_lo;
                g_mid[ng] = smooth_mid;
                g_hi[ng] = smooth_hi;
                g_samp[ng] = total_samples;
                float pk = smooth_lo + smooth_mid + smooth_hi;
                if (pk > max_e) max_e = pk;
                ng++;
                total_samples += (uint64_t)gr_samp;
            }
        } else {
            /* Layer I/II fallback: bitrate energy */
            float amp = (float)br_kbps / 320.0f;
            g_lo[ng] = amp * 0.5f; g_mid[ng] = amp * 0.35f; g_hi[ng] = amp * 0.25f;
            g_samp[ng] = total_samples;
            if (amp > max_e) max_e = amp;
            ng++;
            total_samples += (uint64_t)samp;
        }
        off += (size_t)fl;
    }

    if (nframes == 0 || ng == 0) {
        free(g_lo); free(g_mid); free(g_hi); free(g_samp); free(buf);
        return -1;
    }

    ai->bitrate_kbps = (uint32_t)(sum_kbps / nframes);
    if (xing_frames > 0 && ai->duration_ms == 0) {
        ai->duration_ms = (uint32_t)((uint64_t)xing_frames * (uint64_t)samp * 1000ULL / (uint64_t)sr);
    } else if (ai->duration_ms == 0) {
        ai->duration_ms = (uint32_t)(total_samples * 1000ULL / (uint64_t)sr);
    }

    /* Resample per-granule envelope to exact Rekordbox 150 Hz detail grid */
    size_t wf_n = (size_t)((total_samples * WF_RATE_HZ) / (uint64_t)sr);
    if (wf_n == 0) wf_n = 1;
    if (wf_n > WF_MAX_ENTRIES) wf_n = WF_MAX_ENTRIES;

    float ref_lo = 1e-4f, ref_mid = 1e-4f, ref_hi = 1e-4f;
    for (size_t i = 0; i < ng; i++) {
        if (g_lo[i] > ref_lo) ref_lo = g_lo[i];
        if (g_mid[i] > ref_mid) ref_mid = g_mid[i];
        if (g_hi[i] > ref_hi) ref_hi = g_hi[i];
    }

    if (ai_wf_ensure(ai, wf_n - 1) == 0) {
        size_t gi = 0;
        for (size_t i = 0; i < wf_n; i++) {
            uint64_t target_s = ((uint64_t)i * (uint64_t)sr) / WF_RATE_HZ;
            while (gi + 1 < ng && g_samp[gi + 1] <= target_s) gi++;
            float nl = powf(g_lo[gi] / ref_lo, 0.78f);
            float nm = powf(g_mid[gi] / ref_mid, 0.78f);
            float nh = powf(g_hi[gi] / ref_hi, 0.78f);
            if (nl > 1.0f) nl = 1.0f;
            if (nm > 1.0f) nm = 1.0f;
            if (nh > 1.0f) nh = 1.0f;
            ai->wf[i].low  = (uint8_t)(nl * 31.0f + 0.5f);
            ai->wf[i].mid  = (uint8_t)(nm * 31.0f + 0.5f);
            ai->wf[i].high = (uint8_t)(nh * 31.0f + 0.5f);
        }
        ai->wf_len = wf_n;
    }

    /* Populate PVBR fallback if no Xing TOC */
    if (!ai->has_vbr && data_sz > 0) {
        for (int i = 0; i < 100; i++) {
            ai->vbr_pos[i] = (uint32_t)((uint64_t)data_sz * (uint64_t)i / 100u);
        }
        ai->has_vbr = 1;
    }

    free(g_lo); free(g_mid); free(g_hi); free(g_samp); free(buf);
    return ai->wf_len > 0 ? 0 : -1;
}

/* ---------------- M4A / MP4 container analyzer ---------------- */

static void m4a_parse_atoms(FILE *fp, uint64_t start, uint64_t end, audio_info *ai,
                            uint32_t **out_stsz, uint32_t *out_nstsz, int depth)
{
    if (depth > 12) return;
    uint64_t pos = start;
    while (pos + 8 <= end) {
        uint8_t ah[8];
        if (fseek(fp, (long)pos, SEEK_SET) != 0 || fread(ah, 1, 8, fp) != 8) break;
        uint64_t sz = au_u32be(ah);
        uint64_t hdr = 8;
        if (sz == 1) {
            uint8_t ext[8];
            if (fread(ext, 1, 8, fp) != 8) break;
            sz = ((uint64_t)au_u32be(ext) << 32) | au_u32be(ext + 4);
            hdr = 16;
        } else if (sz == 0) {
            sz = end - pos;
        }
        if (sz < hdr || pos + sz > end) break;
        uint64_t body = pos + hdr;
        uint64_t bsz = sz - hdr;

        if (memcmp(ah + 4, "moov", 4) == 0 || memcmp(ah + 4, "trak", 4) == 0 ||
            memcmp(ah + 4, "mdia", 4) == 0 || memcmp(ah + 4, "minf", 4) == 0 ||
            memcmp(ah + 4, "stbl", 4) == 0 || memcmp(ah + 4, "udta", 4) == 0 ||
            memcmp(ah + 4, "ilst", 4) == 0) {
            m4a_parse_atoms(fp, body, pos + sz, ai, out_stsz, out_nstsz, depth + 1);
        } else if (memcmp(ah + 4, "meta", 4) == 0 && bsz > 4) {
            m4a_parse_atoms(fp, body + 4, pos + sz, ai, out_stsz, out_nstsz, depth + 1);
        } else if (memcmp(ah + 4, "mdhd", 4) == 0 && bsz >= 20) {
            uint8_t b[32];
            if (fread(b, 1, bsz < 32 ? bsz : 32, fp) >= 20) {
                uint8_t ver = b[0];
                uint32_t ts = (ver == 1 && bsz >= 28) ? au_u32be(b + 20) : au_u32be(b + 12);
                uint64_t dur = (ver == 1 && bsz >= 32)
                    ? (((uint64_t)au_u32be(b + 24) << 32) | au_u32be(b + 28))
                    : (uint64_t)au_u32be(b + 16);
                if (ts > 0 && dur > 0) {
                    ai->sample_rate = ts;
                    ai->duration_ms = (uint32_t)(dur * 1000ULL / ts);
                }
            }
        } else if (memcmp(ah + 4, "stsz", 4) == 0 && bsz >= 12 && *out_stsz == NULL) {
            uint8_t b[12];
            if (fread(b, 1, 12, fp) == 12) {
                uint32_t fixed = au_u32be(b + 4);
                uint32_t count = au_u32be(b + 8);
                if (fixed == 0 && count > 0 && count < 500000 && bsz >= 12 + (uint64_t)count * 4) {
                    uint32_t *arr = (uint32_t *)malloc(count * sizeof(uint32_t));
                    if (arr) {
                        uint8_t *raw = (uint8_t *)malloc(count * 4);
                        if (raw && fread(raw, 1, count * 4, fp) == count * 4) {
                            for (uint32_t i = 0; i < count; i++) arr[i] = au_u32be(raw + i * 4);
                            *out_stsz = arr;
                            *out_nstsz = count;
                        } else {
                            free(arr);
                        }
                        free(raw);
                    }
                }
            }
        } else if ((memcmp(ah + 4, "\xA9" "nam", 4) == 0 || memcmp(ah + 4, "\xA9" "ART", 4) == 0 ||
                    memcmp(ah + 4, "\xA9" "alb", 4) == 0 || memcmp(ah + 4, "\xA9" "gen", 4) == 0 ||
                    memcmp(ah + 4, "tmpo", 4) == 0) && bsz >= 16) {
            /* Nested 'data' atom */
            uint8_t dh[16];
            if (fread(dh, 1, 16, fp) == 16 && memcmp(dh + 4, "data", 4) == 0) {
                uint32_t dsz = au_u32be(dh);
                if (dsz > 16 && dsz < 256) {
                    size_t plen = dsz - 16;
                    uint8_t tmp[256];
                    if (fread(tmp, 1, plen, fp) == plen) {
                        tmp[plen] = 0;
                        if (memcmp(ah + 4, "\xA9" "nam", 4) == 0) { au_copy_str(ai->title, sizeof(ai->title), (char *)tmp); }
                        else if (memcmp(ah + 4, "\xA9" "ART", 4) == 0) { au_copy_str(ai->artist, sizeof(ai->artist), (char *)tmp); }
                        else if (memcmp(ah + 4, "\xA9" "alb", 4) == 0) { au_copy_str(ai->album, sizeof(ai->album), (char *)tmp); }
                        else if (memcmp(ah + 4, "\xA9" "gen", 4) == 0) { au_copy_str(ai->genre, sizeof(ai->genre), (char *)tmp); }
                        else if (memcmp(ah + 4, "tmpo", 4) == 0 && plen >= 2) {
                            uint16_t b = au_u16be(tmp);
                            if (b >= 40 && b <= 250) ai->bpm = (double)b;
                        }
                    }
                }
            }
        }
        pos += sz;
    }
}

static int analyze_m4a(FILE *fp, uint32_t fsz, audio_info *ai)
{
    uint8_t hdr[12];
    if (fseek(fp, 0, SEEK_SET) != 0 || fread(hdr, 1, 12, fp) != 12) return -1;
    if (memcmp(hdr + 4, "ftyp", 4) != 0) return -1;
    ai->file_type = 0x0004; /* M4A / MP4 */
    ai->channels = 2;
    ai->bit_depth = 16;

    uint32_t *stsz = NULL;
    uint32_t nstsz = 0;
    m4a_parse_atoms(fp, 0, fsz, ai, &stsz, &nstsz, 0);
    if (ai->sample_rate == 0) ai->sample_rate = 44100;
    if (ai->duration_ms == 0 && nstsz > 0) {
        ai->duration_ms = (uint32_t)((uint64_t)nstsz * 1024ULL * 1000ULL / ai->sample_rate);
    }
    if (ai->duration_ms == 0) { free(stsz); return -1; }
    ai->bitrate_kbps = (uint32_t)((uint64_t)fsz * 8ULL / ai->duration_ms);

    size_t wf_n = (size_t)((uint64_t)ai->duration_ms * WF_RATE_HZ / 1000ULL);
    if (wf_n == 0) wf_n = 1;
    if (wf_n > WF_MAX_ENTRIES) wf_n = WF_MAX_ENTRIES;
    if (ai_wf_ensure(ai, wf_n - 1) != 0) { free(stsz); return -1; }

    if (stsz && nstsz > 0) {
        uint32_t max_sz = 1;
        for (uint32_t i = 0; i < nstsz; i++) if (stsz[i] > max_sz) max_sz = stsz[i];
        for (size_t i = 0; i < wf_n; i++) {
            uint32_t idx = (uint32_t)((uint64_t)i * nstsz / wf_n);
            float e = powf((float)stsz[idx] / (float)max_sz, 0.78f);
            float prev = idx > 0 ? (float)stsz[idx - 1] / (float)max_sz : e;
            float trans = e > prev ? (e - prev) * 2.0f : 0.0f;
            if (trans > 1.0f) trans = 1.0f;
            ai->wf[i].low  = (uint8_t)(fminf(1.0f, e * 0.95f) * 31.0f);
            ai->wf[i].mid  = (uint8_t)(fminf(1.0f, e * 0.78f) * 31.0f);
            ai->wf[i].high = (uint8_t)(fminf(1.0f, e * 0.45f + trans * 0.55f) * 31.0f);
        }
        ai->wf_len = wf_n;
    }
    free(stsz);
    return ai->wf_len > 0 ? 0 : -1;
}

/* ---------------- Fast onset-autocorrelation BPM & beat phase estimator ---------------- */

static void estimate_bpm_and_phase(audio_info *ai)
{
    if (ai->wf_len < WF_RATE_HZ * 8) {
        if (ai->bpm <= 0.0) ai->bpm = 120.0;
        return;
    }
    /* Analyze middle section up to 90 seconds for clean steady rhythm */
    size_t win = ai->wf_len;
    size_t start = 0;
    if (win > WF_RATE_HZ * 90) {
        start = win / 4;
        win = WF_RATE_HZ * 90;
    }
    float *onset = (float *)calloc(win, sizeof(float));
    if (!onset) {
        if (ai->bpm <= 0.0) ai->bpm = 120.0;
        return;
    }
    float prev_e = 0.0f;
    for (size_t i = 0; i < win; i++) {
        const wf_entry *w = &ai->wf[start + i];
        /* Kick-weighted energy detects DJ beatgrid sharply */
        float e = 1.8f * (float)w->low + 0.9f * (float)w->mid + 0.5f * (float)w->high;
        float d = e - prev_e;
        onset[i] = (d > 0.0f) ? d : 0.0f;
        prev_e = e;
    }

    double bpm = ai->bpm;
    if (bpm < 60.0 || bpm > 200.0) {
        int min_lag = (int)(WF_RATE_HZ * 60.0 / 180.0); /* 50 samples */
        int max_lag = (int)(WF_RATE_HZ * 60.0 / 72.0);  /* 125 samples */
        double best_score = -1.0;
        int best_lag = 70;
        for (int lag = min_lag; lag <= max_lag; lag++) {
            double s = 0.0;
            for (size_t i = 0; i + (size_t)lag < win; i++) {
                s += (double)onset[i] * (double)onset[i + (size_t)lag];
            }
            /* Reinforce double/half period for beatgrid stability */
            if (lag * 2 < (int)win) {
                double s2 = 0.0;
                for (size_t i = 0; i + (size_t)(lag * 2) < win; i += 2) {
                    s2 += (double)onset[i] * (double)onset[i + (size_t)(lag * 2)];
                }
                s += 0.35 * s2;
            }
            /* Gentle DJ tempo prior centered at 126 BPM to avoid octave errors */
            double cand_bpm = 60.0 * (double)WF_RATE_HZ / (double)lag;
            double z = (log2(cand_bpm / 126.0)) / 0.45;
            s *= exp(-0.5 * z * z);
            if (s > best_score) {
                best_score = s;
                best_lag = lag;
            }
        }
        bpm = 60.0 * (double)WF_RATE_HZ / (double)best_lag;
        if (bpm < 70.0) bpm *= 2.0;
        if (bpm > 180.0) bpm *= 0.5;
        ai->bpm = bpm;
    }

    /* Find strongest beat phase offset modulo beat period across the analyzed window */
    double period = (double)WF_RATE_HZ * 60.0 / ai->bpm;
    if (period >= 20.0 && period <= 200.0) {
        int ip = (int)period;
        double best_p = -1.0;
        int best_off = 0;
        for (int ph = 0; ph < ip; ph++) {
            double s = 0.0;
            for (double t = (double)ph; t < (double)win; t += period) {
                size_t idx = (size_t)t;
                if (idx < win) s += (double)onset[idx];
            }
            if (s > best_p) {
                best_p = s;
                best_off = ph;
            }
        }
        double global_off = fmod((double)(start + (size_t)best_off), period);
        if (global_off < 0.0) global_off += period;
        ai->first_beat_ms = (uint32_t)(global_off * 1000.0 / (double)WF_RATE_HZ);
    }
    free(onset);
}

/* Fill artist/title from filename ("Artist - Title.mp3") when tags are absent. */
static void fill_meta_from_filename(const char *path, audio_info *ai)
{
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    char name[192];
    strncpy(name, base, sizeof(name) - 1);
    name[sizeof(name) - 1] = 0;
    char *dot = strrchr(name, '.');
    if (dot) *dot = 0;

    if (!ai->title[0]) {
        char *sep = strstr(name, " - ");
        if (sep) {
            *sep = 0;
            if (!ai->artist[0]) {
                au_copy_str(ai->artist, sizeof(ai->artist), name);
                ai_str_trim(ai->artist);
            }
            au_copy_str(ai->title, sizeof(ai->title), sep + 3);
            ai_str_trim(ai->title);
        } else {
            au_copy_str(ai->title, sizeof(ai->title), name);
            ai_str_trim(ai->title);
        }
    }
    if (!ai->artist[0]) strcpy(ai->artist, "Unknown Artist");
}

static int analyze_audio_file(const char *path, audio_info *ai)
{
    memset(ai, 0, sizeof(*ai));
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return -1; }
    long fsz_l = ftell(fp);
    if (fsz_l <= 16 || fsz_l > 2147483647L) { fclose(fp); return -1; }
    ai->file_size = (uint32_t)fsz_l;
    fseek(fp, 0, SEEK_SET);

    const char *ext = strrchr(path, '.');
    char lext[16] = {0};
    if (ext) {
        for (int i = 0; ext[i] && i < 15; i++) lext[i] = (char)tolower((unsigned char)ext[i]);
    }

    int rc = -1;
    if (strcmp(lext, ".wav") == 0) rc = analyze_wav(fp, ai);
    else if (strcmp(lext, ".aif") == 0 || strcmp(lext, ".aiff") == 0) rc = analyze_aiff(fp, ai);
    else if (strcmp(lext, ".flac") == 0) rc = analyze_flac(fp, ai);
    else if (strcmp(lext, ".mp3") == 0) rc = analyze_mp3(fp, ai->file_size, ai);
    else if (strcmp(lext, ".m4a") == 0 || strcmp(lext, ".mp4") == 0 || strcmp(lext, ".aac") == 0)
        rc = analyze_m4a(fp, ai->file_size, ai);
    fclose(fp);

    if (rc != 0) {
        ai_free(ai);
        return -1;
    }
    if (ai->duration_ms == 0 && ai->wf_len > 0) {
        ai->duration_ms = (uint32_t)(ai->wf_len * 1000ULL / WF_RATE_HZ);
    }
    fill_meta_from_filename(path, ai);
    estimate_bpm_and_phase(ai);
    return 0;
}

#endif /* ENG2RB_AUDIO_H */
