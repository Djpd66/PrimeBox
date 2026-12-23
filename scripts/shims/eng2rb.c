/*
 * eng2rb.c — Gig-safe, zero-write static C library merger & analyzer
 *            for DualBoot Engine Prime4 (Pioneer XDJ-RX3 v1.20 & XDJ-XZ v1.26).
 *
 * ZERO-WRITE DESIGN (modeled on Denon Engine OS / EngineX OS):
 *   With --out-root <shadow_dir>, the physical USB/SD/SATA drive (<usb_root>)
 *   is NEVER modified — not a single byte written, no backup files, no markers,
 *   no renamed export.pdb. Works even on read-only media (SD LOCK switch, NTFS ro).
 *   All generated export.pdb + ANLZ0000.{DAT,EXT,2EX} live strictly in <shadow_dir>
 *   and are exposed to rbp via Linux overlayfs / read-only bind-mount view.
 *
 * AUTOMATIC LIBRARY MERGING (no paradox, no manual toggles):
 *   - Rekordbox only (no m.db, no loose audio) -> exit 2 (zero shadow, direct read)
 *   - Engine DJ only (m.db, read-only)         -> exports playlists, folders, cues,
 *                                                 loops & 150 Hz waveforms to shadow
 *   - BOTH Rekordbox + Engine DJ               -> merges BOTH read-only into shadow:
 *                                                 keeps Rekordbox playlists & ANLZ intact,
 *                                                 adds Engine DJ playlists under "Engine DJ"
 *   - Loose audio (WAV/AIFF/FLAC/MP3/M4A)      -> analyzes into shadow + adds
 *                                                 "DualBootDenonEngine Analyzed" playlist
 *
 * Exit codes:
 *   0 = shadow/output written (caller may mount shadow overlay & refresh rbp)
 *   2 = skipped cleanly (Rekordbox-only direct read, opt-out, ro output, low space, up-to-date)
 *   1 = fatal error
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/statvfs.h>
#include <sys/types.h>

#include "eng2rb_sqlite.h"
#include "eng2rb_audio.h"
#include "eng2rb_rb.h"

#define MAX_TRACKS      8192
#define MAX_NAMED       4096
#define MAX_PLAYLISTS   2048
#define MAX_PL_ENTRIES  65536
#define MAX_CUES        32
#define MAX_SCAN_DEPTH  8
#define MIN_FREE_BYTES  (32ULL * 1024ULL * 1024ULL)
#define LOCK_PATH       "/tmp/eng2rb.lock"
#define MARKER_REL      "PIONEER/rekordbox/.dualbootdenonengine_generated"
#define CACHE_REL       "PIONEER/rekordbox/.dualbootdenonengine_cache"
#define PDB_REL         "PIONEER/rekordbox/export.pdb"
#define WAVE_OFF_MARKER "DUALBOOTDENONENGINE-WAVE-OFF"

/* ---------------- small helpers ---------------- */

static int g_quiet = 0;
static volatile sig_atomic_t g_stop = 0;

static void eng_on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void elog(const char *fmt, ...)
{
    if (g_quiet) return;
    va_list ap;
    fprintf(stderr, "[eng2rb] ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
}

static int file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int dir_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static int mkdir_p(const char *path)
{
    char tmp[1024];
    size_t n = strlen(path);
    if (n == 0 || n >= sizeof(tmp)) return -1;
    memcpy(tmp, path, n + 1);
    while (n > 1 && tmp[n - 1] == '/') tmp[--n] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

static uint32_t fnv1a_32(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (uint8_t)*s;
        h *= 16777619u;
    }
    return h;
}

static int is_audio_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name) return 0;
    char ext[16] = {0};
    for (int i = 0; dot[i] && i < 15; i++) ext[i] = (char)tolower((unsigned char)dot[i]);
    return strcmp(ext, ".mp3") == 0 || strcmp(ext, ".wav") == 0 ||
           strcmp(ext, ".aif") == 0 || strcmp(ext, ".aiff") == 0 ||
           strcmp(ext, ".flac") == 0 || strcmp(ext, ".m4a") == 0;
}

static void sanitize_tsv(char *s)
{
    for (; *s; s++) {
        if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
    }
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode_inplace(char *s)
{
    char *r = s, *w = s;
    while (*r) {
        if (r[0] == '%' && r[1] && r[2]) {
            int hi = hex_val(r[1]), lo = hex_val(r[2]);
            if (hi >= 0 && lo >= 0) {
                char ch = (char)((hi << 4) | lo);
                if (ch != '\0') {
                    *w++ = ch;
                    r += 3;
                    continue;
                }
            }
        }
        *w++ = *r++;
    }
    *w = '\0';
}

static void normalize_slashes_abs(const char *in, char *out, size_t cap)
{
    char tmp[384];
    sq_copy_str(tmp, sizeof(tmp), in);
    for (char *s = tmp; *s; s++) {
        if (*s == '\\') *s = '/';
    }
    const char *p = tmp;
    if (strncasecmp(p, "file://", 7) == 0) p += 7;
    while (strncmp(p, "../", 3) == 0 || strncmp(p, "./", 2) == 0) {
        if (p[1] == '.') p += 3;
        else p += 2;
    }
    while (*p == '/') p++;
    if (cap == 0) return;
    if (cap == 1) { out[0] = 0; return; }
    /* Collapse interior ./ and ../ segments cleanly */
    char clean[384];
    sq_copy_str(clean, sizeof(clean), p);
    char *parts[48];
    int nparts = 0;
    char *tok = clean;
    while (*tok) {
        while (*tok == '/') tok++;
        if (!*tok) break;
        char *end = strchr(tok, '/');
        if (end) *end = '\0';
        if (strcmp(tok, ".") == 0) {
            /* skip */
        } else if (strcmp(tok, "..") == 0) {
            if (nparts > 0) nparts--;
        } else if (nparts < 48) {
            parts[nparts++] = tok;
        }
        if (!end) break;
        tok = end + 1;
    }
    size_t pos = 0;
    out[pos++] = '/';
    for (int i = 0; i < nparts && pos + 1 < cap; i++) {
        if (i > 0 && pos + 1 < cap) out[pos++] = '/';
        size_t len = strlen(parts[i]);
        if (len >= cap - pos) len = cap - pos - 1;
        memcpy(out + pos, parts[i], len);
        pos += len;
    }
    out[pos] = '\0';
}

static uint16_t infer_file_type_from_path(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return 0x0001;
    char ext[16] = {0};
    for (int i = 0; dot[i] && i < 15; i++) ext[i] = (char)tolower((unsigned char)dot[i]);
    if (strcmp(ext, ".wav") == 0) return 0x000B;
    if (strcmp(ext, ".aif") == 0 || strcmp(ext, ".aiff") == 0) return 0x000C;
    if (strcmp(ext, ".flac") == 0) return 0x0005;
    if (strcmp(ext, ".m4a") == 0) return 0x0004;
    return 0x0001; /* MP3 */
}

static void title_from_path(const char *rel_path, char *out, size_t cap)
{
    const char *base = strrchr(rel_path, '/');
    base = base ? base + 1 : rel_path;
    sq_copy_str(out, cap, base);
    char *dot = strrchr(out, '.');
    if (dot && dot != out) *dot = '\0';
}

/* Locate Engine DJ m.db (Database2/m.db, legacy 1.x m.db, or case-insensitive variants). */
static int find_engine_mdb(const char *usb_root, char *out, size_t cap)
{
    if (!usb_root || !out || cap < 16) return 0;
    static const char *const k_cands[] = {
        "Engine Library/Database2/m.db",
        "Engine Library/m.db",
        "engine library/database2/m.db",
        "engine library/m.db",
        NULL
    };
    for (int i = 0; k_cands[i]; i++) {
        int n = snprintf(out, cap, "%s/%s", usb_root, k_cands[i]);
        if (n > 0 && (size_t)n < cap && file_exists(out)) return 1;
    }
    /* Case-insensitive directory walk limited to Engine Library / Database2 */
    DIR *dp = opendir(usb_root);
    if (!dp) return 0;
    struct dirent *de;
    char eng_dir[1024] = {0};
    while ((de = readdir(dp)) != NULL) {
        if (strcasecmp(de->d_name, "Engine Library") == 0) {
            int n = snprintf(eng_dir, sizeof(eng_dir), "%s/%s", usb_root, de->d_name);
            if (n > 0 && (size_t)n < sizeof(eng_dir) && dir_exists(eng_dir)) break;
            eng_dir[0] = '\0';
        }
    }
    closedir(dp);
    if (!eng_dir[0]) return 0;

    dp = opendir(eng_dir);
    if (!dp) return 0;
    char db2_dir[1088] = {0};
    char legacy_mdb[1088] = {0};
    while ((de = readdir(dp)) != NULL) {
        if (strcasecmp(de->d_name, "Database2") == 0) {
            int n = snprintf(db2_dir, sizeof(db2_dir), "%s/%s", eng_dir, de->d_name);
            if (n <= 0 || (size_t)n >= sizeof(db2_dir) || !dir_exists(db2_dir)) db2_dir[0] = '\0';
        } else if (strcasecmp(de->d_name, "m.db") == 0) {
            int n = snprintf(legacy_mdb, sizeof(legacy_mdb), "%s/%s", eng_dir, de->d_name);
            if (n <= 0 || (size_t)n >= sizeof(legacy_mdb) || !file_exists(legacy_mdb)) legacy_mdb[0] = '\0';
        }
    }
    closedir(dp);

    if (db2_dir[0]) {
        dp = opendir(db2_dir);
        if (dp) {
            while ((de = readdir(dp)) != NULL) {
                if (strcasecmp(de->d_name, "m.db") == 0) {
                    int n = snprintf(out, cap, "%s/%s", db2_dir, de->d_name);
                    closedir(dp);
                    if (n > 0 && (size_t)n < cap && file_exists(out)) return 1;
                    return 0;
                }
            }
            closedir(dp);
        }
    }
    if (legacy_mdb[0] && strlen(legacy_mdb) < cap) {
        sq_copy_str(out, cap, legacy_mdb);
        return 1;
    }
    return 0;
}

/* ---------------- in-memory library state ---------------- */

typedef struct {
    int64_t mdb_track_id;
    int64_t mdb_origin_id;
    char mdb_origin_uuid[40];
    uint32_t orig_rb_id;
    char rel_path[384]; /* relative to USB root, starting with '/' */
    char abs_path[1024];
    int64_t file_size;
    int64_t mtime;
    uint32_t anlz_hash;
    char anlz_rel[128]; /* /PIONEER/USBANLZ/Pxxx/xxxxxxxx/ANLZ0000.DAT */
    char anlz_dir[1024];
    /* Metadata */
    char title[192];
    char artist[192];
    char album[192];
    char genre[64];
    char key_name[24];
    uint32_t sample_rate;
    uint32_t bitrate;
    uint32_t duration_s;
    uint32_t tempo_100;
    uint16_t year;
    uint16_t depth;
    uint16_t file_type;
    /* Engine cues */
    eng_cue cues[MAX_CUES];
    int ncues;
    double mdb_bpm;
    uint32_t mdb_first_beat_ms;
    int has_mdb_beat;
    /* Flags */
    int from_rb_pdb;
    int from_mdb;
    int cached_ok;
} lib_track;

typedef struct {
    int64_t mdb_id;
    uint32_t rb_id;
    int64_t parent_mdb_id;
    int64_t next_mdb_id;
    char name[128];
} lib_playlist;

typedef struct {
    int64_t mdb_id;
    int64_t pl_mdb_id;
    int64_t tr_mdb_id;
    int64_t next_mdb_id;
    char db_uuid[40];
} lib_pl_ent;

typedef struct {
    const char *usb_root; /* strictly READ-ONLY when out_mode == 1 */
    const char *out_root; /* shadow dir (tmpfs/cache) OR usb_root in offline mode */
    int out_mode;         /* 1 = --out-root active (ZERO writes on usb_root) */
    lib_track *tracks;
    int ntracks;
    /* Read-only genuine Rekordbox library (for zero-write merge) */
    int has_rb_pdb;
    int64_t rb_size;
    int64_t rb_mtime;
    int64_t cached_rb_size;
    int64_t cached_rb_mtime;
    int has_cached_rb;
    pdb_parsed_db rb_db;
    /* Engine DJ playlists (read-only from m.db) */
    lib_playlist *playlists;
    int nplaylists;
    lib_pl_ent *pl_ents;
    int npl_ents;
    int has_mdb;
    int64_t mdb_size;
    int64_t mdb_mtime;
    int64_t cached_mdb_size;
    int64_t cached_mdb_mtime;
    int has_cached_mdb;
    /* m.db lookup column maps */
    const sq_table_info *t_track;
    const sq_table_info *t_perf;
    const sq_table_info *t_pl;
    const sq_table_info *t_ple;
    /* Cached column indices & diagnostics for fast m.db parsing */
    int tc_id, tc_path, tc_title, tc_artist, tc_album, tc_genre, tc_key;
    int tc_bpm, tc_len, tc_yr, tc_br, tc_sr;
    int tc_ouuid, tc_oid;
    int pc_id, pc_qc, pc_lp, pc_bd;
    int plc_id, plc_title, plc_parent, plc_next, plc_pers;
    int pec_id, pec_lid, pec_tid, pec_next, pec_uuid;
    int mdb_tr_seen, mdb_tr_nonaudio, mdb_tr_missing, mdb_tr_matched;
    int mdb_pl_seen, mdb_pl_unpers, mdb_pl_capped;
    int mdb_pe_seen, mdb_pe_capped;
    char mdb_sample_miss[2][160];
    int mdb_sample_miss_n;
    /* Named deduplicated tables */
    pdb_named_rec *genres;  int ngenres;
    pdb_named_rec *artists; int nartists;
    pdb_named_rec *albums;  int nalbums;
    pdb_named_rec *keys;    int nkeys;
} lib_state;

static uint32_t intern_named(pdb_named_rec *arr, int *count, int max_n, const char *name)
{
    if (!name || !name[0]) return 0;
    for (int i = 0; i < *count; i++) {
        if (strcasecmp(arr[i].name, name) == 0) return arr[i].id;
    }
    if (*count >= max_n) return 0;
    pdb_named_rec *r = &arr[*count];
    r->id = (uint32_t)(*count + 1);
    strncpy(r->name, name, sizeof(r->name) - 1);
    r->name[sizeof(r->name) - 1] = 0;
    (*count)++;
    return r->id;
}

static void make_anlz_paths(lib_state *st, lib_track *t)
{
    t->anlz_hash = fnv1a_32(t->rel_path);
    unsigned bucket = (t->anlz_hash >> 24) & 0x7Fu;
    snprintf(t->anlz_rel, sizeof(t->anlz_rel),
             "/PIONEER/USBANLZ/P%03u/%08X/ANLZ0000.DAT", bucket, t->anlz_hash);
    snprintf(t->anlz_dir, sizeof(t->anlz_dir), "%s/PIONEER/USBANLZ/P%03u/%08X",
             st->out_root, bucket, t->anlz_hash);
}

static int find_track_by_rel(const lib_state *st, const char *rel)
{
    for (int i = 0; i < st->ntracks; i++) {
        if (strcasecmp(st->tracks[i].rel_path, rel) == 0) return i;
    }
    return -1;
}

static int find_track_by_mdb_id(const lib_state *st, int64_t id)
{
    for (int i = 0; i < st->ntracks; i++) {
        if (st->tracks[i].from_mdb && st->tracks[i].mdb_track_id == id) return i;
    }
    return -1;
}

static int find_track_for_ple(const lib_state *st, const lib_pl_ent *pe)
{
    if (!pe) return -1;
    if (pe->db_uuid[0]) {
        for (int i = 0; i < st->ntracks; i++) {
            const lib_track *t = &st->tracks[i];
            if (t->from_mdb && t->mdb_origin_id == pe->tr_mdb_id &&
                t->mdb_origin_uuid[0] &&
                strcasecmp(t->mdb_origin_uuid, pe->db_uuid) == 0) {
                return i;
            }
        }
    }
    return find_track_by_mdb_id(st, pe->tr_mdb_id);
}

static int find_track_by_orig_rb_id(const lib_state *st, uint32_t rid)
{
    for (int i = 0; i < st->ntracks; i++) {
        if (st->tracks[i].from_rb_pdb && st->tracks[i].orig_rb_id == rid) return i;
    }
    return -1;
}

static int add_track_rel(lib_state *st, const char *rel, int allow_missing_stat)
{
    if (!rel || rel[0] != '/' || st->ntracks >= MAX_TRACKS) return -1;
    int ex = find_track_by_rel(st, rel);
    if (ex >= 0) return ex;
    char ap[1024];
    int n = snprintf(ap, sizeof(ap), "%s%s", st->usb_root, rel);
    if (n <= 0 || (size_t)n >= sizeof(ap)) return -1;
    struct stat sb;
    int have_stat = (stat(ap, &sb) == 0 && S_ISREG(sb.st_mode));
    if (!have_stat && !allow_missing_stat) return -1;
    lib_track *t = &st->tracks[st->ntracks];
    memset(t, 0, sizeof(*t));
    sq_copy_str(t->rel_path, sizeof(t->rel_path), rel);
    sq_copy_str(t->abs_path, sizeof(t->abs_path), ap);
    if (have_stat) {
        t->file_size = (int64_t)sb.st_size;
        t->mtime = (int64_t)sb.st_mtime;
    }
    make_anlz_paths(st, t);
    return st->ntracks++;
}

/* ---------------- Genuine Rekordbox export.pdb reader (READ-ONLY) ---------------- */

static void load_rb_pdb(lib_state *st, const char *pdb_path)
{
    struct stat rsb;
    if (stat(pdb_path, &rsb) != 0 || !S_ISREG(rsb.st_mode)) return;
    if (pdb_read_db(pdb_path, &st->rb_db, MAX_TRACKS, MAX_NAMED, MAX_PLAYLISTS, MAX_PL_ENTRIES) != 0) {
        elog("cannot parse Rekordbox export.pdb (%s) — skipping RB merge", pdb_path);
        return;
    }
    if (st->rb_db.ntracks == 0) {
        pdb_parsed_free(&st->rb_db);
        return;
    }
    st->has_rb_pdb = 1;
    st->rb_size = (int64_t)rsb.st_size;
    st->rb_mtime = (int64_t)rsb.st_mtime;

    for (uint32_t i = 0; i < st->rb_db.ntracks; i++) {
        const pdb_track_rec *rt = &st->rb_db.tracks[i];
        char norm[384];
        normalize_slashes_abs(rt->file_path, norm, sizeof(norm));
        if (!norm[1]) continue;
        int idx = add_track_rel(st, norm, 1);
        if (idx < 0) continue;
        lib_track *t = &st->tracks[idx];
        t->from_rb_pdb = 1;
        t->orig_rb_id = rt->id;
        t->cached_ok = 1; /* keep genuine Rekordbox ANLZ untouched on physical drive! */
        if (rt->file_size && !t->file_size) t->file_size = (int64_t)rt->file_size;
        t->sample_rate = rt->sample_rate;
        t->bitrate = rt->bitrate;
        t->tempo_100 = rt->tempo;
        t->year = rt->year;
        t->depth = rt->depth;
        t->duration_s = rt->duration_s;
        t->file_type = rt->file_type;
        if (rt->title[0])    sq_copy_str(t->title, sizeof(t->title), rt->title);
        if (rt->artist[0])   sq_copy_str(t->artist, sizeof(t->artist), rt->artist);
        if (rt->album[0])    sq_copy_str(t->album, sizeof(t->album), rt->album);
        if (rt->genre[0])    sq_copy_str(t->genre, sizeof(t->genre), rt->genre);
        if (rt->key_name[0]) sq_copy_str(t->key_name, sizeof(t->key_name), rt->key_name);
        if (rt->anlz_path[0]) {
            char anorm[128];
            sq_copy_str(anorm, sizeof(anorm), rt->anlz_path);
            for (char *s = anorm; *s; s++) if (*s == '\\') *s = '/';
            sq_copy_str(t->anlz_rel, sizeof(t->anlz_rel), anorm);
        }
    }
    elog("Rekordbox export.pdb loaded (read-only): %u tracks, %u playlists, %u entries",
         st->rb_db.ntracks, st->rb_db.nplaylists, st->rb_db.npl_ents);
}

/* ---------------- Engine Library/Database2/m.db reader (READ-ONLY) ---------------- */

static int mdb_track_cb(int64_t rowid, const sq_val *vals, int ncols, void *ctx)
{
    lib_state *st = (lib_state *)ctx;
    if (!st->t_track || st->ntracks >= MAX_TRACKS) return 0;
    st->mdb_tr_seen++;

    int c_id = st->tc_id, c_path = st->tc_path;
    int c_title = st->tc_title, c_artist = st->tc_artist;
    int c_album = st->tc_album, c_genre = st->tc_genre;
    int c_key = st->tc_key, c_bpm = st->tc_bpm;
    int c_len = st->tc_len, c_yr = st->tc_yr;
    int c_br = st->tc_br, c_sr = st->tc_sr;

    if (c_path < 0 || c_path >= ncols) {
        st->mdb_tr_nonaudio++;
        return 0;
    }
    char raw_path[384], rel[384];
    sq_copy_text(&vals[c_path], raw_path, sizeof(raw_path));
    if (!raw_path[0] || !is_audio_ext(raw_path)) {
        st->mdb_tr_nonaudio++;
        return 0;
    }
    normalize_slashes_abs(raw_path, rel, sizeof(rel));
    int idx = add_track_rel(st, rel, 0);
    if (idx < 0 && strchr(raw_path, '%') != NULL) {
        char dec_path[384];
        sq_copy_str(dec_path, sizeof(dec_path), raw_path);
        url_decode_inplace(dec_path);
        normalize_slashes_abs(dec_path, rel, sizeof(rel));
        idx = add_track_rel(st, rel, 0);
    }
    if (idx < 0) {
        st->mdb_tr_missing++;
        if (st->mdb_sample_miss_n < 2) {
            sq_copy_str(st->mdb_sample_miss[st->mdb_sample_miss_n++], 160, raw_path);
        }
        return 0;
    }
    st->mdb_tr_matched++;
    lib_track *t = &st->tracks[idx];
    t->from_mdb = 1;
    t->mdb_track_id = (c_id >= 0 && c_id < ncols && vals[c_id].type == SQ_INT) ? sq_as_int(&vals[c_id]) : rowid;
    if (st->tc_oid >= 0 && st->tc_oid < ncols && vals[st->tc_oid].type == SQ_INT)
        t->mdb_origin_id = sq_as_int(&vals[st->tc_oid]);
    if (st->tc_ouuid >= 0 && st->tc_ouuid < ncols && vals[st->tc_ouuid].type == SQ_TEXT)
        sq_copy_text(&vals[st->tc_ouuid], t->mdb_origin_uuid, sizeof(t->mdb_origin_uuid));
    /* Preserve genuine Rekordbox metadata when already present; fill gaps from Engine m.db */
    if (!t->title[0] && c_title >= 0 && c_title < ncols)     sq_copy_text(&vals[c_title], t->title, sizeof(t->title));
    if (!t->artist[0] && c_artist >= 0 && c_artist < ncols)  sq_copy_text(&vals[c_artist], t->artist, sizeof(t->artist));
    if (!t->album[0] && c_album >= 0 && c_album < ncols)     sq_copy_text(&vals[c_album], t->album, sizeof(t->album));
    if (!t->genre[0] && c_genre >= 0 && c_genre < ncols)     sq_copy_text(&vals[c_genre], t->genre, sizeof(t->genre));
    if (!t->key_name[0] && c_key >= 0 && c_key < ncols && vals[c_key].type == SQ_TEXT) {
        sq_copy_text(&vals[c_key], t->key_name, sizeof(t->key_name));
    }
    if (c_bpm >= 0 && c_bpm < ncols) {
        double b = sq_as_double(&vals[c_bpm]);
        if (b >= 40.0 && b <= 250.0) {
            t->mdb_bpm = b;
            if (!t->from_rb_pdb || t->tempo_100 == 0) t->tempo_100 = (uint32_t)(b * 100.0 + 0.5);
        }
    }
    if (t->duration_s == 0 && c_len >= 0 && c_len < ncols) {
        int64_t l = sq_as_int(&vals[c_len]);
        if (l > 0 && l < 86400) t->duration_s = (uint32_t)l;
    }
    if (t->year == 0 && c_yr >= 0 && c_yr < ncols) {
        int64_t y = sq_as_int(&vals[c_yr]);
        if (y >= 1900 && y <= 2100) t->year = (uint16_t)y;
    }
    if (t->bitrate == 0 && c_br >= 0 && c_br < ncols) {
        int64_t br = sq_as_int(&vals[c_br]);
        if (br > 0 && br < 10000) t->bitrate = (uint32_t)br;
    }
    if (t->sample_rate == 0 && c_sr >= 0 && c_sr < ncols) {
        int64_t sr = sq_as_int(&vals[c_sr]);
        if (sr >= 8000 && sr <= 384000) t->sample_rate = (uint32_t)sr;
    }
    return 0;
}

static int mdb_perf_cb(int64_t rowid, const sq_val *vals, int ncols, void *ctx)
{
    lib_state *st = (lib_state *)ctx;
    if (!st->t_perf) return 0;
    int c_id = st->pc_id;
    int64_t tid = (c_id >= 0 && c_id < ncols && vals[c_id].type == SQ_INT) ? sq_as_int(&vals[c_id]) : rowid;
    int idx = find_track_by_mdb_id(st, tid);
    if (idx < 0) return 0;
    lib_track *t = &st->tracks[idx];
    uint32_t sr = t->sample_rate ? t->sample_rate : 44100;

    int c_qc = st->pc_qc;
    int c_lp = st->pc_lp;
    int c_bd = st->pc_bd;

    if (c_qc >= 0 && c_qc < ncols && vals[c_qc].type == SQ_BLOB) {
        t->ncues = eng_parse_quick_cues(vals[c_qc].ptr, vals[c_qc].len, sr,
                                        t->cues, MAX_CUES, t->ncues);
    }
    if (c_lp >= 0 && c_lp < ncols && vals[c_lp].type == SQ_BLOB) {
        t->ncues = eng_parse_loops(vals[c_lp].ptr, vals[c_lp].len, sr,
                                   t->cues, MAX_CUES, t->ncues);
    }
    if (c_bd >= 0 && c_bd < ncols && vals[c_bd].type == SQ_BLOB) {
        if (eng_parse_beat_data(vals[c_bd].ptr, vals[c_bd].len, sr,
                                &t->mdb_bpm, &t->mdb_first_beat_ms) == 0) {
            t->has_mdb_beat = 1;
            if (!t->from_rb_pdb && t->mdb_bpm >= 40.0 && t->mdb_bpm <= 250.0) {
                t->tempo_100 = (uint32_t)(t->mdb_bpm * 100.0 + 0.5);
            }
        }
    }
    return 0;
}

static int mdb_pl_cb(int64_t rowid, const sq_val *vals, int ncols, void *ctx)
{
    lib_state *st = (lib_state *)ctx;
    if (!st->t_pl) return 0;
    st->mdb_pl_seen++;
    if (st->nplaylists >= MAX_PLAYLISTS) {
        st->mdb_pl_capped++;
        return 0;
    }
    int c_id = st->plc_id, c_title = st->plc_title;
    int c_parent = st->plc_parent, c_next = st->plc_next, c_pers = st->plc_pers;
    if (c_title < 0 || c_title >= ncols) return 0;
    if (c_pers >= 0 && c_pers < ncols && vals[c_pers].type == SQ_INT && sq_as_int(&vals[c_pers]) == 0) {
        st->mdb_pl_unpers++;
        return 0;
    }
    lib_playlist *pl = &st->playlists[st->nplaylists++];
    memset(pl, 0, sizeof(*pl));
    pl->mdb_id = (c_id >= 0 && c_id < ncols && vals[c_id].type == SQ_INT) ? sq_as_int(&vals[c_id]) : rowid;
    pl->parent_mdb_id = (c_parent >= 0 && c_parent < ncols) ? sq_as_int(&vals[c_parent]) : 0;
    pl->next_mdb_id = (c_next >= 0 && c_next < ncols) ? sq_as_int(&vals[c_next]) : 0;
    if (pl->parent_mdb_id < 0) pl->parent_mdb_id = 0;
    sq_copy_text(&vals[c_title], pl->name, sizeof(pl->name));
    if (!pl->name[0]) snprintf(pl->name, sizeof(pl->name), "Playlist %d", st->nplaylists);
    return 0;
}

static int mdb_ple_cb(int64_t rowid, const sq_val *vals, int ncols, void *ctx)
{
    lib_state *st = (lib_state *)ctx;
    if (!st->t_ple) return 0;
    st->mdb_pe_seen++;
    if (st->npl_ents >= MAX_PL_ENTRIES) {
        st->mdb_pe_capped++;
        return 0;
    }
    int c_id = st->pec_id, c_lid = st->pec_lid, c_tid = st->pec_tid, c_next = st->pec_next;
    if (c_lid < 0 || c_tid < 0 || c_lid >= ncols || c_tid >= ncols) return 0;
    lib_pl_ent *pe = &st->pl_ents[st->npl_ents++];
    memset(pe, 0, sizeof(*pe));
    pe->mdb_id = (c_id >= 0 && c_id < ncols && vals[c_id].type == SQ_INT) ? sq_as_int(&vals[c_id]) : rowid;
    pe->pl_mdb_id = sq_as_int(&vals[c_lid]);
    pe->tr_mdb_id = sq_as_int(&vals[c_tid]);
    pe->next_mdb_id = (c_next >= 0 && c_next < ncols) ? sq_as_int(&vals[c_next]) : 0;
    if (st->pec_uuid >= 0 && st->pec_uuid < ncols && vals[st->pec_uuid].type == SQ_TEXT)
        sq_copy_text(&vals[st->pec_uuid], pe->db_uuid, sizeof(pe->db_uuid));
    return 0;
}

static void load_engine_mdb(lib_state *st, const char *mdb_path)
{
    if (!mdb_path || !mdb_path[0] || !file_exists(mdb_path)) return;
    struct stat msb;
    if (stat(mdb_path, &msb) == 0 && S_ISREG(msb.st_mode)) {
        st->has_mdb = 1;
        st->mdb_size = (int64_t)msb.st_size;
        st->mdb_mtime = (int64_t)msb.st_mtime;
    }

    sq_db db;
    if (sq_open(&db, mdb_path) != 0) {
        elog("cannot read Engine m.db (%s) — continuing with file scan", mdb_path);
        return;
    }
    sq_table_info *tables = (sq_table_info *)calloc(64, sizeof(sq_table_info));
    if (!tables) {
        sq_close(&db);
        return;
    }
    int nt = sq_load_schema(&db, tables, 64);
    if (nt <= 0) {
        elog("Engine m.db has no readable schema (%s)", mdb_path);
        free(tables);
        sq_close(&db);
        return;
    }
    st->t_track = sq_find_table(tables, nt, "Track");
    st->t_perf  = sq_find_table(tables, nt, "PerformanceData");
    st->t_pl    = sq_find_table(tables, nt, "Playlist");
    st->t_ple   = sq_find_table(tables, nt, "PlaylistEntity");

    if (st->t_track) {
        st->tc_id     = sq_find_col(st->t_track, "id");
        st->tc_path   = sq_find_col(st->t_track, "path");
        st->tc_title  = sq_find_col(st->t_track, "title");
        st->tc_artist = sq_find_col(st->t_track, "artist");
        st->tc_album  = sq_find_col(st->t_track, "album");
        st->tc_genre  = sq_find_col(st->t_track, "genre");
        st->tc_key    = sq_find_col(st->t_track, "key");
        st->tc_bpm    = sq_find_col(st->t_track, "bpmAnalyzed");
        if (st->tc_bpm < 0) st->tc_bpm = sq_find_col(st->t_track, "bpm");
        st->tc_len    = sq_find_col(st->t_track, "length");
        st->tc_yr     = sq_find_col(st->t_track, "year");
        st->tc_br     = sq_find_col(st->t_track, "bitrate");
        st->tc_sr     = sq_find_col(st->t_track, "sampleRate");
        st->tc_ouuid  = sq_find_col(st->t_track, "originDatabaseUuid");
        st->tc_oid    = sq_find_col(st->t_track, "originTrackId");
        (void)sq_walk_btree(&db, st->t_track->rootpage, 0, mdb_track_cb, st);
    }
    if (st->t_perf) {
        st->pc_id = sq_find_col(st->t_perf, "trackId");
        if (st->pc_id < 0) st->pc_id = sq_find_col(st->t_perf, "id");
        st->pc_qc = sq_find_col(st->t_perf, "quickCues");
        st->pc_lp = sq_find_col(st->t_perf, "loops");
        st->pc_bd = sq_find_col(st->t_perf, "beatData");
        (void)sq_walk_btree(&db, st->t_perf->rootpage, 0, mdb_perf_cb, st);
    }
    if (st->t_pl) {
        st->plc_id     = sq_find_col(st->t_pl, "id");
        st->plc_title  = sq_find_col(st->t_pl, "title");
        st->plc_parent = sq_find_col(st->t_pl, "parentListId");
        st->plc_next   = sq_find_col(st->t_pl, "nextListId");
        st->plc_pers   = sq_find_col(st->t_pl, "isPersisted");
        (void)sq_walk_btree(&db, st->t_pl->rootpage, 0, mdb_pl_cb, st);
    }
    if (st->t_ple) {
        st->pec_id   = sq_find_col(st->t_ple, "id");
        st->pec_lid  = sq_find_col(st->t_ple, "listId");
        st->pec_tid  = sq_find_col(st->t_ple, "trackId");
        st->pec_next = sq_find_col(st->t_ple, "nextEntityId");
        st->pec_uuid = sq_find_col(st->t_ple, "databaseUuid");
        (void)sq_walk_btree(&db, st->t_ple->rootpage, 0, mdb_ple_cb, st);
    }

    elog("Engine m.db cols: Track(n=%d id=%d path=%d title=%d) Playlist(n=%d id=%d title=%d parent=%d pers=%d) Ent(n=%d lid=%d tid=%d next=%d)",
         st->t_track ? st->t_track->ncols : -1, st->tc_id, st->tc_path, st->tc_title,
         st->t_pl ? st->t_pl->ncols : -1, st->plc_id, st->plc_title, st->plc_parent, st->plc_pers,
         st->t_ple ? st->t_ple->ncols : -1, st->pec_lid, st->pec_tid, st->pec_next);
    elog("Engine m.db loaded (read-only) from %s: tracks=%d/%d (nonaudio=%d missing=%d) playlists=%d/%d (unpers=%d cap=%d) entries=%d/%d (cap=%d)",
         mdb_path, st->mdb_tr_matched, st->mdb_tr_seen, st->mdb_tr_nonaudio, st->mdb_tr_missing,
         st->nplaylists, st->mdb_pl_seen, st->mdb_pl_unpers, st->mdb_pl_capped,
         st->npl_ents, st->mdb_pe_seen, st->mdb_pe_capped);
    for (int s = 0; s < st->mdb_sample_miss_n; s++) {
        elog("Engine m.db sample missing track path[%d]: %s", s, st->mdb_sample_miss[s]);
    }
    st->t_track = NULL; st->t_perf = NULL; st->t_pl = NULL; st->t_ple = NULL;
    free(tables);
    sq_close(&db);
}

/* ---------------- safe recursive audio file scanner ---------------- */

static int is_ignored_dir(const char *name)
{
    if (name[0] == '.') return 1;
    return strcasecmp(name, "PIONEER") == 0 ||
           strcasecmp(name, "Engine Library") == 0 ||
           strcasecmp(name, "System Volume Information") == 0 ||
           strcasecmp(name, "$RECYCLE.BIN") == 0 ||
           strcasecmp(name, "FOUND.000") == 0;
}

static void scan_dir(lib_state *st, const char *rel_dir, int depth)
{
    if (depth > MAX_SCAN_DEPTH || st->ntracks >= MAX_TRACKS) return;
    char path[1024];
    snprintf(path, sizeof(path), "%s%s", st->usb_root, rel_dir);
    DIR *dp = opendir(path);
    if (!dp) return;
    struct dirent *de;
    while ((de = readdir(dp)) != NULL && st->ntracks < MAX_TRACKS) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char child_rel[384], child_abs[1024];
        int nr = strcmp(rel_dir, "/") == 0
            ? snprintf(child_rel, sizeof(child_rel), "/%s", de->d_name)
            : snprintf(child_rel, sizeof(child_rel), "%s/%s", rel_dir, de->d_name);
        if (nr <= 0 || (size_t)nr >= sizeof(child_rel)) continue;
        snprintf(child_abs, sizeof(child_abs), "%s%s", st->usb_root, child_rel);
        struct stat sb;
        if (lstat(child_abs, &sb) != 0) continue;
        if (S_ISDIR(sb.st_mode)) {
            if (!is_ignored_dir(de->d_name)) scan_dir(st, child_rel, depth + 1);
        } else if (S_ISREG(sb.st_mode) && is_audio_ext(de->d_name)) {
            (void)add_track_rel(st, child_rel, 0);
        }
    }
    closedir(dp);
}

/* ---------------- incremental cache (stored in out_root!) ---------------- */

static int anlz_set_exists(const char *anlz_dir)
{
    char p[1048];
    snprintf(p, sizeof(p), "%s/ANLZ0000.DAT", anlz_dir);
    if (!file_exists(p)) return 0;
    snprintf(p, sizeof(p), "%s/ANLZ0000.EXT", anlz_dir);
    if (!file_exists(p)) return 0;
    snprintf(p, sizeof(p), "%s/ANLZ0000.2EX", anlz_dir);
    return file_exists(p);
}

static void load_cache(lib_state *st)
{
    char cpath[1024];
    snprintf(cpath, sizeof(cpath), "%s/%s", st->out_root, CACHE_REL);
    FILE *fp = fopen(cpath, "r");
    if (!fp) return;
    char line[2048];
    while (fgets(line, sizeof(line), fp)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        if (strncmp(line, "#MDB\t", 5) == 0) {
            long long msz = 0, mmt = 0;
            if (sscanf(line + 5, "%lld\t%lld", &msz, &mmt) == 2) {
                st->has_cached_mdb = 1;
                st->cached_mdb_size = (int64_t)msz;
                st->cached_mdb_mtime = (int64_t)mmt;
            }
            continue;
        }
        if (strncmp(line, "#PDB\t", 5) == 0) {
            long long rsz = 0, rmt = 0;
            if (sscanf(line + 5, "%lld\t%lld", &rsz, &rmt) == 2) {
                st->has_cached_rb = 1;
                st->cached_rb_size = (int64_t)rsz;
                st->cached_rb_mtime = (int64_t)rmt;
            }
            continue;
        }
        char *cols[16];
        int nc = 0;
        char *p = line;
        cols[nc++] = p;
        while (*p && nc < 16) {
            if (*p == '\t') { *p = 0; cols[nc++] = p + 1; }
            p++;
        }
        if (nc < 13) continue;
        int idx = find_track_by_rel(st, cols[0]);
        if (idx < 0) continue;
        lib_track *t = &st->tracks[idx];
        if (t->from_rb_pdb) continue;
        int64_t csz = atoll(cols[1]);
        int64_t cmt = atoll(cols[2]);
        if (csz != t->file_size || cmt != t->mtime) continue;
        if (!anlz_set_exists(t->anlz_dir)) continue;

        t->duration_s  = (uint32_t)atoi(cols[3]);
        t->tempo_100   = (uint32_t)atoi(cols[4]);
        t->sample_rate = (uint32_t)atoi(cols[5]);
        t->bitrate     = (uint32_t)atoi(cols[6]);
        t->file_type   = (uint16_t)atoi(cols[7]);
        t->depth       = (uint16_t)atoi(cols[8]);
        t->year        = (uint16_t)atoi(cols[9]);
        if (!t->title[0])    strncpy(t->title, cols[10], sizeof(t->title) - 1);
        if (!t->artist[0])   strncpy(t->artist, cols[11], sizeof(t->artist) - 1);
        if (!t->album[0])    strncpy(t->album, cols[12], sizeof(t->album) - 1);
        if (nc >= 14 && !t->genre[0])    strncpy(t->genre, cols[13], sizeof(t->genre) - 1);
        if (nc >= 15 && !t->key_name[0]) strncpy(t->key_name, cols[14], sizeof(t->key_name) - 1);
        t->cached_ok = 1;
    }
    fclose(fp);
}

static int save_cache(const lib_state *st)
{
    rb_buf out = {0};
    char line[2048];
    if (st->has_mdb) {
        int hn = snprintf(line, sizeof(line), "#MDB\t%lld\t%lld\n",
                          (long long)st->mdb_size, (long long)st->mdb_mtime);
        if (hn > 0 && (size_t)hn < sizeof(line)) rbb_put(&out, line, (size_t)hn);
    }
    if (st->has_rb_pdb) {
        int hn = snprintf(line, sizeof(line), "#PDB\t%lld\t%lld\n",
                          (long long)st->rb_size, (long long)st->rb_mtime);
        if (hn > 0 && (size_t)hn < sizeof(line)) rbb_put(&out, line, (size_t)hn);
    }
    for (int i = 0; i < st->ntracks; i++) {
        const lib_track *t = &st->tracks[i];
        if (!t->cached_ok || t->from_rb_pdb) continue;
        char ti[192], ar[192], al[192], ge[64], ke[24];
        strncpy(ti, t->title, sizeof(ti) - 1); ti[sizeof(ti) - 1] = 0; sanitize_tsv(ti);
        strncpy(ar, t->artist, sizeof(ar) - 1); ar[sizeof(ar) - 1] = 0; sanitize_tsv(ar);
        strncpy(al, t->album, sizeof(al) - 1); al[sizeof(al) - 1] = 0; sanitize_tsv(al);
        strncpy(ge, t->genre, sizeof(ge) - 1); ge[sizeof(ge) - 1] = 0; sanitize_tsv(ge);
        strncpy(ke, t->key_name, sizeof(ke) - 1); ke[sizeof(ke) - 1] = 0; sanitize_tsv(ke);
        int n = snprintf(line, sizeof(line),
                         "%s\t%lld\t%lld\t%u\t%u\t%u\t%u\t%u\t%u\t%u\t%s\t%s\t%s\t%s\t%s\n",
                         t->rel_path, (long long)t->file_size, (long long)t->mtime,
                         t->duration_s, t->tempo_100, t->sample_rate, t->bitrate,
                         (unsigned)t->file_type, (unsigned)t->depth, (unsigned)t->year,
                         ti, ar, al, ge, ke);
        if (n > 0 && (size_t)n < sizeof(line)) rbb_put(&out, line, (size_t)n);
    }
    char cpath[1024];
    snprintf(cpath, sizeof(cpath), "%s/%s", st->out_root, CACHE_REL);
    int rc = rb_atomic_write(cpath, out.d ? out.d : (const uint8_t *)"", out.len);
    rbb_free(&out);
    return rc;
}

/* ---------------- single-track CLI mode (--analyze-file) ---------------- */

static int cmd_analyze_file(int argc, char **argv)
{
    const char *audio = NULL, *out_dir = NULL, *rb_path = NULL;
    double force_bpm = 0.0;
    int as_json = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--analyze-file") == 0 && i + 1 < argc) audio = argv[++i];
        else if (strcmp(argv[i], "--out-dir") == 0 && i + 1 < argc) out_dir = argv[++i];
        else if (strcmp(argv[i], "--rb-path") == 0 && i + 1 < argc) rb_path = argv[++i];
        else if (strcmp(argv[i], "--bpm") == 0 && i + 1 < argc) force_bpm = atof(argv[++i]);
        else if (strcmp(argv[i], "--json") == 0) as_json = 1;
    }
    if (!audio || !out_dir) {
        fprintf(stderr, "usage: eng2rb --analyze-file <audio> --out-dir <dir> [--rb-path </path>] [--bpm N] [--json]\n");
        return 1;
    }
    if (mkdir_p(out_dir) != 0) {
        elog("cannot create output dir %s: %s", out_dir, strerror(errno));
        return 1;
    }
    audio_info ai;
    if (analyze_audio_file(audio, &ai) != 0) {
        elog("failed to analyze %s", audio);
        return 1;
    }
    if (force_bpm >= 40.0 && force_bpm <= 250.0) ai.bpm = force_bpm;
    if (!rb_path) {
        const char *b = strrchr(audio, '/');
        rb_path = b ? b : audio;
    }
    int rc = rb_write_anlz_set(out_dir, rb_path, &ai, NULL, 0);
    if (rc == 0 && as_json) {
        printf("{\"title\":\"%s\",\"artist\":\"%s\",\"bpm\":%.2f,\"duration_ms\":%u,"
               "\"sample_rate\":%u,\"bitrate\":%u,\"wf_entries\":%zu,\"first_beat_ms\":%u,"
               "\"encoder_delay_ms\":%d}\n",
               ai.title, ai.artist, ai.bpm, ai.duration_ms,
               ai.sample_rate, ai.bitrate_kbps, ai.wf_len, ai.first_beat_ms,
               ai.encoder_delay_ms);
    }
    ai_free(&ai);
    return rc == 0 ? 0 : 1;
}

/* ---------------- full USB converter & zero-write merger ---------------- */

static void free_lib_state(lib_state *st)
{
    pdb_parsed_free(&st->rb_db);
    free(st->tracks); free(st->playlists); free(st->pl_ents);
    free(st->genres); free(st->artists); free(st->albums); free(st->keys);
}

static void trim_trailing_slash(const char *in, char *out, size_t cap)
{
    sq_copy_str(out, cap, in);
    size_t rl = strlen(out);
    while (rl > 1 && out[rl - 1] == '/') out[--rl] = 0;
}

static int run_usb_convert(const char *usb_root_in, const char *out_root_in, int fast_playlists)
{
    char usb_root[1024], out_root[1024];
    trim_trailing_slash(usb_root_in, usb_root, sizeof(usb_root));
    int out_mode = (out_root_in && out_root_in[0]) ? 1 : 0;
    if (out_mode) trim_trailing_slash(out_root_in, out_root, sizeof(out_root));
    else sq_copy_str(out_root, sizeof(out_root), usb_root);

    if (!dir_exists(usb_root)) {
        elog("mount root missing: %s", usb_root);
        return 1;
    }

    /* Opt-out markers (modeled on EngineX OS ENGINEX-RB-OFF) */
    char p[1088];
    snprintf(p, sizeof(p), "%s/%s", usb_root, WAVE_OFF_MARKER);
    if (file_exists(p) || dir_exists(p)) {
        elog("opt-out marker %s present — skipping %s", WAVE_OFF_MARKER, usb_root);
        return 2;
    }
    snprintf(p, sizeof(p), "%s/ENGINEX-RB-OFF", usb_root);
    if (file_exists(p) || dir_exists(p)) {
        elog("opt-out marker ENGINEX-RB-OFF present — skipping %s", usb_root);
        return 2;
    }

    char src_pdb_path[1088], src_marker_path[1088], mdb_check_path[1088];
    snprintf(src_pdb_path, sizeof(src_pdb_path), "%s/%s", usb_root, PDB_REL);
    snprintf(src_marker_path, sizeof(src_marker_path), "%s/%s", usb_root, MARKER_REL);
    mdb_check_path[0] = '\0';

    int has_src_pdb = file_exists(src_pdb_path);
    int has_src_marker = file_exists(src_marker_path);
    int has_src_mdb = find_engine_mdb(usb_root, mdb_check_path, sizeof(mdb_check_path));

    /* Never overwrite a genuine Rekordbox export.pdb directly on the physical drive! */
    if (!out_mode && has_src_pdb && !has_src_marker) {
        elog("genuine Rekordbox export.pdb on %s — refusing in-place write (use --out-root for zero-write shadow merge)",
             usb_root);
        return 2;
    }

    /* Ensure out_root exists & is writable with enough free space */
    if (out_mode && mkdir_p(out_root) != 0) {
        elog("cannot create shadow out_root %s: %s", out_root, strerror(errno));
        return 1;
    }
    if (access(out_root, W_OK) != 0) {
        elog("output root %s is read-only — skipping", out_root);
        return 2;
    }
    struct statvfs vfs;
    if (statvfs(out_root, &vfs) == 0) {
        unsigned long long free_b = (unsigned long long)vfs.f_bavail * (unsigned long long)vfs.f_frsize;
        if (free_b < MIN_FREE_BYTES) {
            elog("low free space (%llu MB < 32 MB) on %s — skipping", free_b / (1024ULL * 1024ULL), out_root);
            return 2;
        }
    }

    /* Single-instance lock (non-blocking) */
    int lfd = open(LOCK_PATH, O_CREAT | O_RDWR, 0666);
    if (lfd >= 0 && flock(lfd, LOCK_EX | LOCK_NB) != 0) {
        elog("another eng2rb instance is running — deferring %s", usb_root);
        close(lfd);
        return 3;
    }

    lib_state st;
    memset(&st, 0, sizeof(st));
    st.usb_root  = usb_root;
    st.out_root  = out_root;
    st.out_mode  = out_mode;
    st.tracks    = (lib_track *)calloc(MAX_TRACKS, sizeof(lib_track));
    st.playlists = (lib_playlist *)calloc(MAX_PLAYLISTS, sizeof(lib_playlist));
    st.pl_ents   = (lib_pl_ent *)calloc(MAX_PL_ENTRIES, sizeof(lib_pl_ent));
    st.genres    = (pdb_named_rec *)calloc(MAX_NAMED, sizeof(pdb_named_rec));
    st.artists   = (pdb_named_rec *)calloc(MAX_NAMED, sizeof(pdb_named_rec));
    st.albums    = (pdb_named_rec *)calloc(MAX_NAMED, sizeof(pdb_named_rec));
    st.keys      = (pdb_named_rec *)calloc(MAX_NAMED, sizeof(pdb_named_rec));
    if (!st.tracks || !st.playlists || !st.pl_ents ||
        !st.genres || !st.artists || !st.albums || !st.keys) {
        elog("out of memory");
        if (lfd >= 0) close(lfd);
        free_lib_state(&st);
        return 1;
    }

    /* 1. Read genuine Rekordbox export.pdb strictly READ-ONLY (in shadow mode) */
    if (out_mode && has_src_pdb && !has_src_marker) {
        load_rb_pdb(&st, src_pdb_path);
    }

    /* 2. Read Denon Engine m.db strictly READ-ONLY (if present) */
    if (has_src_mdb) {
        load_engine_mdb(&st, mdb_check_path);
    }

    /* 3. Also scan loose un-analyzed audio files anywhere on the drive */
    scan_dir(&st, "/", 0);

    if (st.ntracks == 0) {
        elog("no supported audio files found on %s", usb_root);
        if (lfd >= 0) close(lfd);
        free_lib_state(&st);
        return 2;
    }

    /* Fast path: Rekordbox-only drive with NO Engine DJ m.db and NO un-analyzed loose files
     * -> exit 2 so usb-watch.sh leaves the direct mount 100% untouched (zero RAM/CPU overhead)! */
    int non_rb_tracks = 0;
    for (int i = 0; i < st.ntracks; i++) {
        if (!st.tracks[i].from_rb_pdb) non_rb_tracks++;
    }
    if (st.has_rb_pdb && !st.has_mdb && non_rb_tracks == 0) {
        elog("genuine Rekordbox-only drive on %s (no m.db, no loose tracks) — direct mount, zero shadow needed", usb_root);
        if (lfd >= 0) close(lfd);
        free_lib_state(&st);
        return 2;
    }

    /* 4. Load incremental cache from out_root so unchanged tracks are NOT re-analyzed */
    load_cache(&st);

    int analyzed = 0, skipped = 0, failed = 0;
    wf_entry stub_wf[1] = {{0, 0, 0}};
    for (int i = 0; i < st.ntracks; i++) {
        if (g_stop) {
            elog("interrupted by signal on %s — aborting cleanly without committing partial DB", usb_root);
            break;
        }
        lib_track *t = &st.tracks[i];
        if (t->from_rb_pdb || t->cached_ok) {
            skipped++;
            continue;
        }
        if (mkdir_p(t->anlz_dir) != 0) {
            failed++;
            continue;
        }
        if (fast_playlists) {
            audio_info ai;
            memset(&ai, 0, sizeof(ai));
            ai.bpm = (t->mdb_bpm >= 40.0 && t->mdb_bpm <= 250.0) ? t->mdb_bpm : 120.0;
            ai.first_beat_ms = t->has_mdb_beat ? t->mdb_first_beat_ms : 0;
            ai.duration_ms = t->duration_s ? (t->duration_s * 1000u) : 180000u;
            ai.sample_rate = t->sample_rate ? t->sample_rate : 44100;
            ai.bitrate_kbps = t->bitrate ? t->bitrate : 320;
            ai.file_type = t->file_type ? t->file_type : infer_file_type_from_path(t->rel_path);
            ai.bit_depth = t->depth ? t->depth : 16;
            ai.wf = stub_wf;
            ai.wf_len = 1;

            if (!t->title[0]) title_from_path(t->rel_path, t->title, sizeof(t->title));
            if (t->duration_s == 0)  t->duration_s = ai.duration_ms / 1000u;
            if (t->tempo_100 == 0)   t->tempo_100 = (uint32_t)(ai.bpm * 100.0 + 0.5);
            if (t->sample_rate == 0) t->sample_rate = ai.sample_rate;
            if (t->bitrate == 0)     t->bitrate = ai.bitrate_kbps;
            if (t->file_type == 0)   t->file_type = ai.file_type;
            if (t->depth == 0)       t->depth = ai.bit_depth;

            if (rb_write_anlz_set(t->anlz_dir, t->rel_path, &ai, t->cues, t->ncues) == 0) {
                t->cached_ok = 1;
                analyzed++;
            } else {
                failed++;
            }
            continue;
        }
        audio_info ai;
        if (analyze_audio_file(t->abs_path, &ai) != 0) {
            elog("skip unreadable: %s", t->rel_path);
            failed++;
            continue;
        }
        if (t->mdb_bpm >= 40.0 && t->mdb_bpm <= 250.0) ai.bpm = t->mdb_bpm;
        if (t->has_mdb_beat) ai.first_beat_ms = t->mdb_first_beat_ms;
        if (!t->title[0])    sq_copy_str(t->title, sizeof(t->title), ai.title);
        if (!t->artist[0])   sq_copy_str(t->artist, sizeof(t->artist), ai.artist);
        if (!t->album[0])    sq_copy_str(t->album, sizeof(t->album), ai.album);
        if (!t->genre[0])    sq_copy_str(t->genre, sizeof(t->genre), ai.genre);
        if (!t->key_name[0]) sq_copy_str(t->key_name, sizeof(t->key_name), ai.key_str);
        if (t->duration_s == 0)  t->duration_s = (ai.duration_ms + 500u) / 1000u;
        if (t->tempo_100 == 0)   t->tempo_100 = (uint32_t)(ai.bpm * 100.0 + 0.5);
        if (t->sample_rate == 0) t->sample_rate = ai.sample_rate;
        if (t->bitrate == 0)     t->bitrate = ai.bitrate_kbps;
        t->file_type = ai.file_type;
        t->depth = ai.bit_depth ? ai.bit_depth : 16;
        if (t->year == 0) t->year = ai.year;

        int wrc = rb_write_anlz_set(t->anlz_dir, t->rel_path, &ai, t->cues, t->ncues);
        ai_free(&ai);
        if (wrc == 0) {
            t->cached_ok = 1;
            analyzed++;
        } else {
            failed++;
        }
    }

    if (g_stop) {
        if (lfd >= 0) close(lfd);
        free_lib_state(&st);
        return 2;
    }

    char out_pdb_path[1088], out_marker_path[1088];
    snprintf(out_pdb_path, sizeof(out_pdb_path), "%s/%s", out_root, PDB_REL);
    snprintf(out_marker_path, sizeof(out_marker_path), "%s/%s", out_root, MARKER_REL);

    int mdb_changed = (st.has_mdb != st.has_cached_mdb) ||
                      (st.has_mdb && (st.mdb_size != st.cached_mdb_size ||
                                      st.mdb_mtime != st.cached_mdb_mtime));
    int rb_changed  = (st.has_rb_pdb != st.has_cached_rb) ||
                      (st.has_rb_pdb && (st.rb_size != st.cached_rb_size ||
                                         st.rb_mtime != st.cached_rb_mtime));
    int out_pdb_exists = file_exists(out_pdb_path);
    if (analyzed == 0 && out_pdb_exists && !mdb_changed && !rb_changed) {
        elog("up-to-date on %s (%d cached/rb, %d failed) — no rewrite needed", usb_root, skipped, failed);
        if (lfd >= 0) close(lfd);
        free_lib_state(&st);
        return 2;
    }

    /* 5. Build merged export.pdb atomically in out_root */
    char rb_dir[1088];
    snprintf(rb_dir, sizeof(rb_dir), "%s/PIONEER/rekordbox", out_root);
    if (mkdir_p(rb_dir) != 0) {
        elog("cannot create %s", rb_dir);
        if (lfd >= 0) close(lfd);
        free_lib_state(&st);
        return 1;
    }

    size_t max_out_pl = (size_t)st.rb_db.nplaylists + (size_t)st.nplaylists * 2 + 4;
    size_t max_out_pe = (size_t)st.rb_db.npl_ents + (size_t)st.npl_ents + (size_t)st.ntracks + 4;
    pdb_track_rec *pt = (pdb_track_rec *)calloc((size_t)st.ntracks, sizeof(pdb_track_rec));
    pdb_playlist_rec *pp = (pdb_playlist_rec *)calloc(max_out_pl, sizeof(pdb_playlist_rec));
    pdb_pl_entry_rec *pe = (pdb_pl_entry_rec *)calloc(max_out_pe, sizeof(pdb_pl_entry_rec));
    uint32_t *track_rb_id = (uint32_t *)calloc((size_t)st.ntracks, sizeof(uint32_t));
    if (!pt || !pp || !pe || !track_rb_id) {
        free(pt); free(pp); free(pe); free(track_rb_id);
        if (lfd >= 0) close(lfd);
        free_lib_state(&st);
        return 1;
    }

    uint32_t out_nt = 0;
    for (int i = 0; i < st.ntracks; i++) {
        lib_track *t = &st.tracks[i];
        if (!t->cached_ok) continue;
        pdb_track_rec *r = &pt[out_nt];
        r->id = out_nt + 1;
        track_rb_id[i] = r->id;
        r->genre_id  = intern_named(st.genres,  &st.ngenres,  MAX_NAMED, t->genre);
        r->artist_id = intern_named(st.artists, &st.nartists, MAX_NAMED, t->artist);
        r->album_id  = intern_named(st.albums,  &st.nalbums,  MAX_NAMED, t->album);
        r->key_id    = intern_named(st.keys,    &st.nkeys,    MAX_NAMED, t->key_name);
        r->sample_rate = t->sample_rate ? t->sample_rate : 44100;
        r->file_size = (uint32_t)(t->file_size > 0xFFFFFFFFLL ? 0xFFFFFFFFu : t->file_size);
        r->bitrate = t->bitrate ? t->bitrate : 320;
        r->tempo = t->tempo_100 ? t->tempo_100 : 12000;
        r->year = t->year;
        r->depth = t->depth ? t->depth : 16;
        r->duration_s = (uint16_t)(t->duration_s > 65535u ? 65535u : t->duration_s);
        r->file_type = t->file_type ? t->file_type : 0x0001;
        sq_copy_str(r->title, sizeof(r->title), t->title);
        sq_copy_str(r->artist, sizeof(r->artist), t->artist);
        sq_copy_str(r->album, sizeof(r->album), t->album);
        sq_copy_str(r->genre, sizeof(r->genre), t->genre);
        sq_copy_str(r->key_name, sizeof(r->key_name), t->key_name);
        const char *slash = strrchr(t->rel_path, '/');
        sq_copy_str(r->filename, sizeof(r->filename), slash ? slash + 1 : t->rel_path);
        sq_copy_str(r->file_path, sizeof(r->file_path), t->rel_path);
        sq_copy_str(r->anlz_path, sizeof(r->anlz_path), t->anlz_rel);
        out_nt++;
    }

    uint32_t out_npl = 0, out_npe = 0;
    uint32_t next_pl_id = 1;

    /* 5a. Emit genuine Rekordbox playlists & folders first (1:1 structure, remapped IDs) */
    if (st.has_rb_pdb && st.rb_db.nplaylists > 0) {
        uint32_t *rb_pl_map = (uint32_t *)calloc(st.rb_db.nplaylists, sizeof(uint32_t));
        if (rb_pl_map) {
            for (uint32_t i = 0; i < st.rb_db.nplaylists; i++) {
                rb_pl_map[i] = next_pl_id++;
            }
            for (uint32_t i = 0; i < st.rb_db.nplaylists; i++) {
                const pdb_playlist_rec *src = &st.rb_db.playlists[i];
                uint32_t new_parent = 0;
                if (src->parent_id != 0) {
                    for (uint32_t j = 0; j < st.rb_db.nplaylists; j++) {
                        if (st.rb_db.playlists[j].id == src->parent_id) {
                            new_parent = rb_pl_map[j];
                            break;
                        }
                    }
                }
                pp[out_npl].id = rb_pl_map[i];
                pp[out_npl].parent_id = new_parent;
                pp[out_npl].sort_order = src->sort_order ? src->sort_order : (i + 1);
                pp[out_npl].is_folder = src->is_folder;
                sq_copy_str(pp[out_npl].name, sizeof(pp[out_npl].name), src->name);
                out_npl++;
            }
            for (uint32_t e = 0; e < st.rb_db.npl_ents; e++) {
                const pdb_pl_entry_rec *se = &st.rb_db.pl_ents[e];
                uint32_t new_pid = 0;
                for (uint32_t i = 0; i < st.rb_db.nplaylists; i++) {
                    if (st.rb_db.playlists[i].id == se->playlist_id) {
                        new_pid = rb_pl_map[i];
                        break;
                    }
                }
                int tidx = find_track_by_orig_rb_id(&st, se->track_id);
                if (new_pid && tidx >= 0 && track_rb_id[tidx]) {
                    pe[out_npe].playlist_id = new_pid;
                    pe[out_npe].track_id = track_rb_id[tidx];
                    pe[out_npe].entry_index = se->entry_index ? se->entry_index : 1;
                    out_npe++;
                }
            }
            free(rb_pl_map);
        }
    }

    /* 5b. Emit Engine DJ playlists & nested folders (under "Engine DJ" root folder when merged with RB) */
    uint32_t eng_root_id = 0;
    if (st.nplaylists > 0 && st.has_rb_pdb) {
        eng_root_id = next_pl_id++;
        pp[out_npl].id = eng_root_id;
        pp[out_npl].parent_id = 0;
        pp[out_npl].sort_order = out_npl + 1;
        pp[out_npl].is_folder = 1;
        strcpy(pp[out_npl].name, "Engine DJ");
        out_npl++;
    }

    if (st.nplaylists > 0) {
        uint8_t *pl_has_child = (uint8_t *)calloc((size_t)(st.nplaylists + 1), 1);
        uint8_t *pl_has_tracks = (uint8_t *)calloc((size_t)(st.nplaylists + 1), 1);
        uint8_t *pl_keep = (uint8_t *)calloc((size_t)(st.nplaylists + 1), 1);
        uint8_t *pl_vis = (uint8_t *)calloc((size_t)(st.nplaylists + 1), 1);
        uint8_t *ent_vis = (uint8_t *)calloc((size_t)(st.npl_ents + 1), 1);
        int *target_idx = (int *)malloc((size_t)(st.nplaylists + 1) * sizeof(int));
        int *sibs = (int *)malloc((size_t)(st.nplaylists + 1) * sizeof(int));
        uint32_t eng_pl_emitted = 0, eng_pe_emitted = 0, eng_pe_matched_raw = 0;

        if (pl_has_child && pl_has_tracks && pl_keep && pl_vis && ent_vis && target_idx && sibs) {
            for (int i = 0; i < st.nplaylists; i++) st.playlists[i].rb_id = next_pl_id++;
            for (int i = 0; i < st.nplaylists; i++) {
                int64_t pm = st.playlists[i].parent_mdb_id;
                if (pm > 0 && pm != st.playlists[i].mdb_id) {
                    for (int j = 0; j < st.nplaylists; j++) {
                        if (st.playlists[j].mdb_id == pm) { pl_has_child[j] = 1; break; }
                    }
                }
            }
            for (int j = 0; j < st.npl_ents; j++) {
                int tidx = find_track_for_ple(&st, &st.pl_ents[j]);
                if (tidx < 0 || !track_rb_id[tidx]) continue;
                eng_pe_matched_raw++;
                for (int i = 0; i < st.nplaylists; i++) {
                    if (st.playlists[i].mdb_id == st.pl_ents[j].pl_mdb_id) {
                        pl_has_tracks[i] = 1;
                        pl_keep[i] = 1;
                        break;
                    }
                }
            }
            /* Propagate keep flag up parent folders so non-empty child playlists remain visible */
            for (int pass = 0; pass < 16; pass++) {
                int changed = 0;
                for (int i = 0; i < st.nplaylists; i++) {
                    if (!pl_keep[i]) continue;
                    int64_t pm = st.playlists[i].parent_mdb_id;
                    if (pm > 0 && pm != st.playlists[i].mdb_id) {
                        for (int j = 0; j < st.nplaylists; j++) {
                            if (st.playlists[j].mdb_id == pm && !pl_keep[j]) {
                                pl_keep[j] = 1;
                                changed = 1;
                                break;
                            }
                        }
                    }
                }
                if (!changed) break;
            }
            /* Recompute has_child strictly among kept playlists */
            memset(pl_has_child, 0, (size_t)(st.nplaylists + 1));
            for (int i = 0; i < st.nplaylists; i++) {
                if (!pl_keep[i]) continue;
                int64_t pm = st.playlists[i].parent_mdb_id;
                if (pm > 0 && pm != st.playlists[i].mdb_id) {
                    for (int j = 0; j < st.nplaylists; j++) {
                        if (st.playlists[j].mdb_id == pm && pl_keep[j]) {
                            pl_has_child[j] = 1;
                            break;
                        }
                    }
                }
            }

            if (eng_pe_matched_raw == 0 && st.npl_ents > 0) {
                elog("Engine m.db WARNING: 0/%d PlaylistEntity rows matched loaded tracks (sample tr_id=%lld pl_id=%lld uuid=%s; first loaded tr_id=%lld oid=%lld ouuid=%s pl_id=%lld)",
                     st.npl_ents,
                     (long long)st.pl_ents[0].tr_mdb_id, (long long)st.pl_ents[0].pl_mdb_id,
                     st.pl_ents[0].db_uuid[0] ? st.pl_ents[0].db_uuid : "-",
                     (st.ntracks > 0 ? (long long)st.tracks[0].mdb_track_id : -1LL),
                     (st.ntracks > 0 ? (long long)st.tracks[0].mdb_origin_id : -1LL),
                     (st.ntracks > 0 && st.tracks[0].mdb_origin_uuid[0] ? st.tracks[0].mdb_origin_uuid : "-"),
                     (st.nplaylists > 0 ? (long long)st.playlists[0].mdb_id : -1LL));
            }

            for (int i = 0; i < st.nplaylists; i++) {
                if (pl_vis[i] || !pl_keep[i]) continue;
                int64_t parent_m = st.playlists[i].parent_mdb_id;
                uint32_t parent_rb = eng_root_id;
                if (parent_m > 0 && parent_m != st.playlists[i].mdb_id) {
                    for (int j = 0; j < st.nplaylists; j++) {
                        if (st.playlists[j].mdb_id == parent_m && pl_keep[j]) {
                            parent_rb = st.playlists[j].rb_id;
                            break;
                        }
                    }
                }
                int ntgt = 0, nsibs = 0;
                for (int j = 0; j < st.nplaylists; j++) {
                    if (pl_vis[j] || !pl_keep[j]) continue;
                    uint32_t pj_rb = eng_root_id;
                    if (st.playlists[j].parent_mdb_id > 0 && st.playlists[j].parent_mdb_id != st.playlists[j].mdb_id) {
                        for (int k = 0; k < st.nplaylists; k++) {
                            if (st.playlists[k].mdb_id == st.playlists[j].parent_mdb_id && pl_keep[k]) {
                                pj_rb = st.playlists[k].rb_id;
                                break;
                            }
                        }
                    }
                    if (pj_rb == parent_rb) sibs[nsibs++] = j;
                }
                if (nsibs == 0) continue;

                for (int s = 0; s < nsibs; s++) {
                    int is_tail = 0;
                    for (int t = 0; t < nsibs; t++) {
                        if (st.playlists[sibs[t]].next_mdb_id == st.playlists[sibs[s]].mdb_id) {
                            is_tail = 1;
                            break;
                        }
                    }
                    if (!is_tail) {
                        int cur = sibs[s];
                        while (cur >= 0 && !pl_vis[cur] && ntgt < st.nplaylists) {
                            pl_vis[cur] = 1;
                            target_idx[ntgt++] = cur;
                            int64_t nxt = st.playlists[cur].next_mdb_id;
                            int next_idx = -1;
                            if (nxt > 0) {
                                for (int t = 0; t < nsibs; t++) {
                                    if (st.playlists[sibs[t]].mdb_id == nxt && !pl_vis[sibs[t]]) {
                                        next_idx = sibs[t];
                                        break;
                                    }
                                }
                            }
                            cur = next_idx;
                        }
                    }
                }
                for (int s = 0; s < nsibs; s++) {
                    if (!pl_vis[sibs[s]] && ntgt < st.nplaylists) {
                        pl_vis[sibs[s]] = 1;
                        target_idx[ntgt++] = sibs[s];
                    }
                }

                uint32_t sort_idx = 1;
                for (int o = 0; o < ntgt; o++) {
                    int idx_p = target_idx[o];
                    lib_playlist *pl = &st.playlists[idx_p];
                    int is_fld = pl_has_child[idx_p] ? 1 : 0;

                    pp[out_npl].id = pl->rb_id;
                    pp[out_npl].parent_id = parent_rb;
                    pp[out_npl].sort_order = sort_idx++;
                    pp[out_npl].is_folder = is_fld;
                    sq_copy_str(pp[out_npl].name, sizeof(pp[out_npl].name), pl->name);
                    out_npl++;
                    eng_pl_emitted++;

                    if (!pl_has_tracks[idx_p]) continue;

                    uint32_t entry_pl_id = pl->rb_id;
                    if (is_fld) {
                        entry_pl_id = next_pl_id++;
                        pp[out_npl].id = entry_pl_id;
                        pp[out_npl].parent_id = pl->rb_id;
                        pp[out_npl].sort_order = 1;
                        pp[out_npl].is_folder = 0;
                        sq_copy_str(pp[out_npl].name, sizeof(pp[out_npl].name), pl->name);
                        out_npl++;
                        eng_pl_emitted++;
                    }

                    int *ents = (int *)malloc((size_t)(st.npl_ents + 1) * sizeof(int));
                    int nents = 0;
                    if (ents) {
                        for (int j = 0; j < st.npl_ents; j++) {
                            if (st.pl_ents[j].pl_mdb_id == pl->mdb_id) ents[nents++] = j;
                        }
                        uint32_t pos = 1;
                        for (int a = 0; a < nents; a++) {
                            int targeted = 0;
                            int64_t mid = st.pl_ents[ents[a]].mdb_id;
                            for (int b = 0; b < nents; b++) {
                                if (st.pl_ents[ents[b]].next_mdb_id == mid) { targeted = 1; break; }
                            }
                            if (!targeted && mid > 0) {
                                int cur = ents[a];
                                while (cur >= 0 && !ent_vis[cur]) {
                                    ent_vis[cur] = 1;
                                    int tidx = find_track_for_ple(&st, &st.pl_ents[cur]);
                                    if (tidx >= 0 && track_rb_id[tidx]) {
                                        pe[out_npe].playlist_id = entry_pl_id;
                                        pe[out_npe].track_id = track_rb_id[tidx];
                                        pe[out_npe].entry_index = pos++;
                                        out_npe++;
                                        eng_pe_emitted++;
                                    }
                                    int64_t nxt = st.pl_ents[cur].next_mdb_id;
                                    int nidx = -1;
                                    if (nxt > 0) {
                                        for (int b = 0; b < nents; b++) {
                                            if (st.pl_ents[ents[b]].mdb_id == nxt && !ent_vis[ents[b]]) {
                                                nidx = ents[b];
                                                break;
                                            }
                                        }
                                    }
                                    cur = nidx;
                                }
                            }
                        }
                        for (int a = 0; a < nents; a++) {
                            int cur = ents[a];
                            if (ent_vis[cur]) continue;
                            ent_vis[cur] = 1;
                            int tidx = find_track_for_ple(&st, &st.pl_ents[cur]);
                            if (tidx >= 0 && track_rb_id[tidx]) {
                                pe[out_npe].playlist_id = entry_pl_id;
                                pe[out_npe].track_id = track_rb_id[tidx];
                                pe[out_npe].entry_index = pos++;
                                out_npe++;
                                eng_pe_emitted++;
                            }
                        }
                        free(ents);
                    }
                }
            }
            elog("Engine m.db exported: %u non-empty playlists/folders, %u playlist entries (matched raw=%u)",
                 eng_pl_emitted, eng_pe_emitted, eng_pe_matched_raw);
        }
        free(pl_has_child);
        free(pl_has_tracks);
        free(pl_keep);
        free(pl_vis);
        free(ent_vis);
        free(target_idx);
        free(sibs);
    }

    /* 5c. Auto playlist for analyzed non-Rekordbox tracks (or all tracks when no RB pdb) */
    uint32_t auto_cnt = 0;
    for (int i = 0; i < st.ntracks; i++) {
        if (st.tracks[i].cached_ok && (!st.has_rb_pdb || !st.tracks[i].from_rb_pdb)) auto_cnt++;
    }
    if (auto_cnt > 0) {
        uint32_t all_pl_id = next_pl_id++;
        pp[out_npl].id = all_pl_id;
        pp[out_npl].parent_id = 0;
        pp[out_npl].sort_order = out_npl + 1;
        pp[out_npl].is_folder = 0;
        strcpy(pp[out_npl].name, "DualBootDenonEngine Analyzed");
        out_npl++;
        uint32_t pos = 1;
        for (int i = 0; i < st.ntracks; i++) {
            if (!st.tracks[i].cached_ok) continue;
            if (st.has_rb_pdb && st.tracks[i].from_rb_pdb) continue;
            pe[out_npe].playlist_id = all_pl_id;
            pe[out_npe].track_id = track_rb_id[i];
            pe[out_npe].entry_index = pos++;
            out_npe++;
        }
    }

    int rc = 0;
    if (out_nt > 0) {
        rc = rb_write_export_pdb(out_pdb_path,
                                 pt, out_nt,
                                 st.genres, (uint32_t)st.ngenres,
                                 st.artists, (uint32_t)st.nartists,
                                 st.albums, (uint32_t)st.nalbums,
                                 st.keys, (uint32_t)st.nkeys,
                                 pp, out_npl,
                                 pe, out_npe);
        if (rc == 0) {
            const char *mtxt = fast_playlists
                ? "dualbootdenonengine-eng2rb v2-shadow-fast\n"
                : "dualbootdenonengine-eng2rb v2-shadow\n";
            (void)rb_atomic_write(out_marker_path, (const uint8_t *)mtxt, strlen(mtxt));
            /* In --fast-playlists mode do NOT persist cache so Phase 2 full waveform
             * analysis still decodes RGB/3-band waveforms and replaces the stub ANLZ files. */
            if (!fast_playlists) {
                (void)save_cache(&st);
            }
            elog("SUCCESS %s -> %s%s: %u tracks (%d new, %d rb/cached, %d failed), %u playlists, %u entries%s",
                 usb_root, out_root, fast_playlists ? " [FAST-PLAYLISTS]" : "",
                 out_nt, analyzed, skipped, failed, out_npl, out_npe,
                 (st.has_rb_pdb && st.has_mdb) ? " [MERGED RB+Engine]" : "");
        }
    } else {
        rc = -1;
    }

    free(track_rb_id);
    free(pt); free(pp); free(pe);
    free_lib_state(&st);
    if (lfd >= 0) close(lfd);
    return rc == 0 ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr,
                "usage:\n"
                "  eng2rb <usb_mount_root> [--out-root <shadow_dir>] [--fast-playlists] [--quiet]\n"
                "  eng2rb --analyze-file <audio> --out-dir <dir> [--rb-path </path>] [--bpm N] [--json]\n"
                "  eng2rb --verify <export.pdb>\n"
                "  eng2rb --dump-anlz <ANLZ0000.DAT|.EXT|.2EX>\n");
        return 1;
    }
    const char *out_root = NULL;
    const char *usb_root = NULL;
    int fast_playlists = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--quiet") == 0) g_quiet = 1;
        else if (strcmp(argv[i], "--fast-playlists") == 0) fast_playlists = 1;
        else if (strcmp(argv[i], "--out-root") == 0 && i + 1 < argc) out_root = argv[++i];
        else if (argv[i][0] != '-' && !usb_root) usb_root = argv[i];
    }
    if (strcmp(argv[1], "--verify") == 0 && argc >= 3) {
        return rb_verify_pdb(argv[2]);
    }
    if (strcmp(argv[1], "--dump-anlz") == 0 && argc >= 3) {
        return rb_dump_anlz(argv[2]);
    }
    if (strcmp(argv[1], "--analyze-file") == 0) {
        return cmd_analyze_file(argc, argv);
    }
    if (!usb_root) {
        fprintf(stderr, "error: missing <usb_mount_root>\n");
        return 1;
    }
    signal(SIGTERM, eng_on_signal);
    signal(SIGINT,  eng_on_signal);
    return run_usb_convert(usb_root, out_root, fast_playlists);
}
