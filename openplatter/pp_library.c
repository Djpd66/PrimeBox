/*
 * pp_library.c — Unified DJ library loader (Engine DJ + Rekordbox OLD/NEW + Folders).
 *
 * Zero required link-time database deps:
 *   - Engine DJ m.db & Rekordbox exportLibrary.db open via dlopen("libsqlite3.so.0")
 *   - Rekordbox export.pdb (DeviceSQL) uses a built-in pure-C binary page reader
 *   - Folder scanner supports MP3, WAV, FLAC, AIFF, OGG, M4A recursively
 */
#define _GNU_SOURCE
#include "pp_library.h"
#include "pp_font.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <dlfcn.h>
#include <ctype.h>
#include <math.h>
#include <sys/stat.h>

/* ---- Minimal SQLite3 runtime ABI via dlopen ---- */
typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;

struct sq3_api {
    int loaded;
    void *handle;
    int (*open_v2)(const char *filename, sqlite3 **ppDb, int flags, const char *zVfs);
    int (*close)(sqlite3 *db);
    int (*prepare_v2)(sqlite3 *db, const char *zSql, int nByte, sqlite3_stmt **ppStmt, const char **pzTail);
    int (*step)(sqlite3_stmt *stmt);
    int (*finalize)(sqlite3_stmt *stmt);
    const unsigned char *(*column_text)(sqlite3_stmt *stmt, int iCol);
    int (*column_int)(sqlite3_stmt *stmt, int iCol);
    double (*column_double)(sqlite3_stmt *stmt, int iCol);
    int (*bind_int)(sqlite3_stmt *stmt, int idx, int val);
};

static struct sq3_api g_sq;

static int sq_ensure(void) {
    if (g_sq.loaded) return g_sq.handle != NULL;
    g_sq.loaded = 1;
    static const char *const libs[] = {
        "libsqlite3.so.0", "libsqlite3.so", "/usr/lib/libsqlite3.so.0", NULL
    };
    for (int i = 0; libs[i]; i++) {
        g_sq.handle = dlopen(libs[i], RTLD_LAZY);
        if (g_sq.handle) break;
    }
    if (!g_sq.handle) return 0;
    g_sq.open_v2       = dlsym(g_sq.handle, "sqlite3_open_v2");
    g_sq.close         = dlsym(g_sq.handle, "sqlite3_close");
    g_sq.prepare_v2    = dlsym(g_sq.handle, "sqlite3_prepare_v2");
    g_sq.step          = dlsym(g_sq.handle, "sqlite3_step");
    g_sq.finalize      = dlsym(g_sq.handle, "sqlite3_finalize");
    g_sq.column_text   = dlsym(g_sq.handle, "sqlite3_column_text");
    g_sq.column_int    = dlsym(g_sq.handle, "sqlite3_column_int");
    g_sq.column_double = dlsym(g_sq.handle, "sqlite3_column_double");
    g_sq.bind_int      = dlsym(g_sq.handle, "sqlite3_bind_int");
    if (!g_sq.open_v2 || !g_sq.close || !g_sq.prepare_v2 || !g_sq.step || !g_sq.finalize) {
        dlclose(g_sq.handle);
        g_sq.handle = NULL;
        return 0;
    }
    return 1;
}

uint8_t pp_src_bit(uint8_t src) {
    switch (src) {
        case PP_SRC_REKORDBOX_OLD: return PP_SRC_BIT_RB;
        case PP_SRC_REKORDBOX_NEW: return PP_SRC_BIT_RBP;
        case PP_SRC_ENGINE_DJ:     return PP_SRC_BIT_EDJ;
        case PP_SRC_OPENPLATTER:   return PP_SRC_BIT_OP;
        case PP_SRC_SERATO:        return PP_SRC_BIT_SERATO;
        case PP_SRC_VIRTUALDJ:     return PP_SRC_BIT_VDJ;
        case PP_SRC_MERGED:        return PP_SRC_BIT_RB | PP_SRC_BIT_EDJ;
        default:                   return PP_SRC_BIT_DIR;
    }
}

const char *pp_source_badge(uint8_t src) {
    switch (src) {
        case PP_SRC_REKORDBOX_OLD: return "RB";
        case PP_SRC_REKORDBOX_NEW: return "RB+";
        case PP_SRC_ENGINE_DJ:     return "EDJ";
        case PP_SRC_SERATO:        return "SER";
        case PP_SRC_VIRTUALDJ:     return "VDJ";
        case PP_SRC_MERGED:        return "MULTI";
        case PP_SRC_OPENPLATTER:   return "OP";
        default:                   return "DIR";
    }
}

void pp_source_mask_badge(uint8_t mask, uint8_t fallback_src, char *out, size_t cap) {
    if (!out || cap == 0) return;
    if (!mask) mask = pp_src_bit(fallback_src);
    int has_rb  = (mask & (PP_SRC_BIT_RB | PP_SRC_BIT_RBP)) != 0;
    int has_edj = (mask & PP_SRC_BIT_EDJ) != 0;
    int has_ser = (mask & PP_SRC_BIT_SERATO) != 0;
    int has_vdj = (mask & PP_SRC_BIT_VDJ) != 0;
    int has_op  = (mask & PP_SRC_BIT_OP) != 0;
    int n_dj = has_rb + has_edj + has_ser + has_vdj;
    const char *star = has_op ? "*" : "";
    if (n_dj >= 3) {
        snprintf(out, cap, "MULTI%s", star);
    } else if (has_rb && has_edj) {
        snprintf(out, cap, "RB+EDJ%s", star);
    } else if (has_rb && has_ser) {
        snprintf(out, cap, "RB+SER%s", star);
    } else if (has_rb && has_vdj) {
        snprintf(out, cap, "RB+VDJ%s", star);
    } else if (has_edj && has_ser) {
        snprintf(out, cap, "ED+SER%s", star);
    } else if (has_edj && has_vdj) {
        snprintf(out, cap, "ED+VDJ%s", star);
    } else if (has_ser && has_vdj) {
        snprintf(out, cap, "SR+VDJ%s", star);
    } else if (has_rb) {
        snprintf(out, cap, "%s%s", (mask & PP_SRC_BIT_RBP) ? "RB+" : "RB", star);
    } else if (has_edj) {
        snprintf(out, cap, "EDJ%s", star);
    } else if (has_ser) {
        snprintf(out, cap, "SER%s", star);
    } else if (has_vdj) {
        snprintf(out, cap, "VDJ%s", star);
    } else if (has_op) {
        snprintf(out, cap, "OP");
    } else {
        snprintf(out, cap, "DIR");
    }
}

const char *pp_sort_mode_name(int mode) {
    static const char *const n[7] = {
        "DEFAULT", "TITLE", "ARTIST", "BPM", "KEY", "RATING", "LENGTH"
    };
    return (mode >= 0 && mode < 7) ? n[mode] : "DEFAULT";
}

const char *pp_match_mode_name(int mode) {
    static const char *const n[4] = {
        "KEY+BPM", "KEY", "BPM", "GENRE"
    };
    return (mode >= 0 && mode < 4) ? n[mode] : "KEY+BPM";
}

int pp_is_audio_ext(const char *name) {
    if (!name) return 0;
    const char *dot = strrchr(name, '.');
    if (!dot || dot[1] == '\0') return 0;
    return strcasecmp(dot, ".mp3") == 0 ||
           strcasecmp(dot, ".wav") == 0 ||
           strcasecmp(dot, ".flac") == 0 ||
           strcasecmp(dot, ".aiff") == 0 ||
           strcasecmp(dot, ".aif") == 0 ||
           strcasecmp(dot, ".ogg") == 0 ||
           strcasecmp(dot, ".m4a") == 0;
}

void pp_format_key(const char *camelot_key, int mode, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!camelot_key || !camelot_key[0]) {
        snprintf(out, cap, "--");
        return;
    }
    int num = 0, is_min = 1;
    if (!pp_parse_camelot(camelot_key, &num, &is_min) || num < 1 || num > 12) {
        snprintf(out, cap, "%.11s", camelot_key);
        return;
    }
    static const char *const k_min[13] = {
        "--","Abm","Ebm","Bbm","Fm","Cm","Gm","Dm","Am","Em","Bm","F#m","Dbm"
    };
    static const char *const k_maj[13] = {
        "--","B","F#","Db","Ab","Eb","Bb","F","C","G","D","A","E"
    };
    const char *mus = is_min ? k_min[num] : k_maj[num];
    if (mode == PP_KEY_MUSICAL) {
        snprintf(out, cap, "%s", mus);
    } else if (mode == PP_KEY_BOTH) {
        snprintf(out, cap, "%d%c/%s", num, is_min ? 'A' : 'B', mus);
    } else {
        snprintf(out, cap, "%d%c", num, is_min ? 'A' : 'B');
    }
}

void pp_sanitize_text(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        /* Drop ASCII control chars and DEL (allow space and printable UTF-8 bytes) */
        if (c < 0x20 || c == 0x7F) {
            if (c == '\t' || c == '\n' || c == '\r') {
                if (j > 0 && dst[j - 1] != ' ') dst[j++] = ' ';
            }
            continue;
        }
        /* Validate minimal UTF-8 continuation bytes so broken filenames never corrupt UI/logs */
        if (c >= 0x80) {
            if ((c & 0xE0) == 0xC0 && src[i + 1] && ((unsigned char)src[i + 1] & 0xC0) == 0x80) {
                if (j + 2 < cap) { dst[j++] = (char)c; dst[j++] = src[++i]; } else break;
            } else if ((c & 0xF0) == 0xE0 && src[i + 1] && src[i + 2] &&
                       ((unsigned char)src[i + 1] & 0xC0) == 0x80 &&
                       ((unsigned char)src[i + 2] & 0xC0) == 0x80) {
                if (j + 3 < cap) { dst[j++] = (char)c; dst[j++] = src[++i]; dst[j++] = src[++i]; } else break;
            } else if ((c & 0xF8) == 0xF0 && src[i + 1] && src[i + 2] && src[i + 3] &&
                       ((unsigned char)src[i + 1] & 0xC0) == 0x80 &&
                       ((unsigned char)src[i + 2] & 0xC0) == 0x80 &&
                       ((unsigned char)src[i + 3] & 0xC0) == 0x80) {
                /* Skip 4-byte emoji/symbol cleanly for crisp bitmap rendering */
                i += 3;
            } else {
                dst[j++] = '?';
            }
            continue;
        }
        dst[j++] = (char)c;
    }
    while (j > 0 && dst[j - 1] == ' ') j--;
    dst[j] = '\0';
}

void pp_sanitize_filename(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src) return;
    char clean[PP_PATH_MAX];
    pp_sanitize_text(src, clean, sizeof(clean));
    /* Strip path separators and neutralize traversal sequences */
    size_t j = 0;
    for (size_t i = 0; clean[i] != '\0' && j + 1 < cap; i++) {
        char c = clean[i];
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
            c == '"' || c == '<' || c == '>' || c == '|' || c == ';') {
            dst[j++] = '_';
        } else {
            dst[j++] = c;
        }
    }
    dst[j] = '\0';
    /* Replace leading/standalone ".." traversal */
    char *dotdot;
    while ((dotdot = strstr(dst, "..")) != NULL) {
        dotdot[0] = '_';
        dotdot[1] = '_';
    }
}

int pp_parse_camelot(const char *key, int *num, int *minor) {
    if (num) *num = 0;
    if (minor) *minor = 1;
    if (!key || !key[0]) return 0;
    while (*key == ' ') key++;
    if (isdigit((unsigned char)key[0])) {
        int n = atoi(key);
        if (n >= 1 && n <= 12) {
            if (num) *num = n;
            const char *p = key;
            while (isdigit((unsigned char)*p)) p++;
            if (minor) *minor = (*p == 'B' || *p == 'b') ? 0 : 1;
            return 1;
        }
    }
    /* Classic notation -> Camelot */
    static const struct { const char *k; int n; int m; } map[] = {
        {"Abm",1,1},{"G#m",1,1},{"B",1,0},
        {"Ebm",2,1},{"D#m",2,1},{"F#",2,0},{"Gb",2,0},
        {"Bbm",3,1},{"A#m",3,1},{"Db",3,0},{"C#",3,0},
        {"Fm",4,1},{"Ab",4,0},{"G#",4,0},
        {"Cm",5,1},{"Eb",5,0},{"D#",5,0},
        {"Gm",6,1},{"Bb",6,0},{"A#",6,0},
        {"Dm",7,1},{"F",7,0},
        {"Am",8,1},{"C",8,0},
        {"Em",9,1},{"G",9,0},
        {"Bm",10,1},{"D",10,0},
        {"F#m",11,1},{"Gbm",11,1},{"A",11,0},
        {"C#m",12,1},{"Dbm",12,1},{"E",12,0},
        {NULL,0,0}
    };
    for (int i = 0; map[i].k; i++) {
        if (strcasecmp(key, map[i].k) == 0) {
            if (num) *num = map[i].n;
            if (minor) *minor = map[i].m;
            return 1;
        }
    }
    return 0;
}

int pp_camelot_compatible(int n1, int m1, int n2, int m2) {
    if (n1 < 1 || n1 > 12 || n2 < 1 || n2 > 12) return 0;
    if (n1 == n2) return 1; /* same key or relative maj/min */
    if (m1 != m2) return 0;
    int diff = abs(n1 - n2);
    return diff == 1 || diff == 11;
}

static void engine_key_to_camelot(int k, char *out, size_t cap) {
    static const char *const eng_keys[24] = {
        "8B","3B","10B","5B","12B","7B","2B","9B","4B","11B","6B","1B",
        "5A","12A","7A","2A","9A","4A","11A","6A","1A","8A","3A","10A"
    };
    if (k >= 0 && k < 24) snprintf(out, cap, "%s", eng_keys[k]);
    else out[0] = '\0';
}

static void ensure_track_cap(pp_app *app, int need) {
    if (need <= app->track_cap) return;
    int nc = app->track_cap ? app->track_cap * 2 : 512;
    while (nc < need) nc *= 2;
    if (nc > PP_MAX_TRACKS) nc = PP_MAX_TRACKS;
    if (nc <= app->track_cap) return;
    pp_track *nt = realloc(app->tracks, (size_t)nc * sizeof(pp_track));
    if (!nt) return;
    app->tracks = nt;
    app->track_cap = nc;
}

static void ensure_pl_cap(pp_app *app, int need) {
    if (need <= app->playlist_cap) return;
    int nc = app->playlist_cap ? app->playlist_cap * 2 : 64;
    while (nc < need) nc *= 2;
    if (nc > PP_MAX_PLAYLISTS) nc = PP_MAX_PLAYLISTS;
    if (nc <= app->playlist_cap) return;
    pp_playlist *np = realloc(app->playlists, (size_t)nc * sizeof(pp_playlist));
    if (!np) return;
    app->playlists = np;
    app->playlist_cap = nc;
}

static int add_playlist(pp_app *app, const char *name, int parent_idx, int drive_idx,
                        uint8_t is_folder, uint8_t source) {
    if (app->playlist_count >= PP_MAX_PLAYLISTS) return -1;
    ensure_pl_cap(app, app->playlist_count + 1);
    if (app->playlist_count >= app->playlist_cap) return -1;
    int idx = app->playlist_count++;
    pp_playlist *pl = &app->playlists[idx];
    memset(pl, 0, sizeof(*pl));
    snprintf(pl->name, sizeof(pl->name), "%s", name ? name : "Playlist");
    pl->parent_idx = parent_idx;
    pl->drive_idx = drive_idx;
    pl->is_folder = is_folder;
    pl->source = source;
    pl->src_mask = pp_src_bit(source);
    return idx;
}

static void pl_add_track(pp_app *app, int pl_idx, uint32_t tid) {
    if (pl_idx < 0 || pl_idx >= app->playlist_count) return;
    pp_playlist *pl = &app->playlists[pl_idx];
    if (pl->track_count >= PP_MAX_PL_TRACKS) return;
    if ((pl->track_count & 63) == 0) {
        uint32_t *n = realloc(pl->track_ids, (size_t)(pl->track_count + 64) * sizeof(uint32_t));
        if (!n) return;
        pl->track_ids = n;
    }
    pl->track_ids[pl->track_count++] = tid;
}

static uint32_t add_track(pp_app *app, const pp_track *src) {
    if (app->track_count >= PP_MAX_TRACKS) return UINT32_MAX;
    ensure_track_cap(app, app->track_count + 1);
    if (app->track_count >= app->track_cap) return UINT32_MAX;
    uint32_t id = (uint32_t)app->track_count++;
    app->tracks[id] = *src;
    app->tracks[id].id = id;
    return id;
}

static void split_filename_meta(const char *fname, char *artist, size_t acap,
                                char *title, size_t tcap) {
    char base[PP_STR_MAX];
    snprintf(base, sizeof(base), "%s", fname);
    char *dot = strrchr(base, '.');
    if (dot) *dot = '\0';
    char *sep = strstr(base, " - ");
    if (sep) {
        *sep = '\0';
        snprintf(artist, acap, "%s", base);
        snprintf(title, tcap, "%s", sep + 3);
    } else {
        artist[0] = '\0';
        snprintf(title, tcap, "%s", base);
    }
}

/* =========================================================================
 * 1. Engine DJ Library Reader (Engine Library/Database2/m.db)
 * ========================================================================= */
static void load_engine_dj_db(pp_app *app, int drive_idx, const pp_drive *drv) {
    if (!sq_ensure()) return;
    char db_path[PP_PATH_MAX + 64];
    snprintf(db_path, sizeof(db_path), "%s/Engine Library/Database2/m.db", drv->mount_path);
    struct stat st;
    if (stat(db_path, &st) != 0) {
        snprintf(db_path, sizeof(db_path), "%s/Engine Library/m.db", drv->mount_path);
        if (stat(db_path, &st) != 0) return;
    }

    sqlite3 *db = NULL;
    /* SQLITE_OPEN_READONLY = 1 */
    if (g_sq.open_v2(db_path, &db, 1, NULL) != 0 || !db) return;

    int root_pl = add_playlist(app, "Engine DJ", -1, drive_idx, 1, PP_SRC_ENGINE_DJ);

    /* Read Track table */
    const char *sql_tr =
        "SELECT id, title, artist, album, genre, bpm, length, path, key, rating, bitrate "
        "FROM Track WHERE path IS NOT NULL LIMIT 8000;";
    sqlite3_stmt *stmt = NULL;
    /* Simple id -> app track_id map using parallel arrays */
    int map_cap = 0, map_len = 0;
    int *src_ids = NULL;
    uint32_t *app_ids = NULL;

    if (g_sq.prepare_v2(db, sql_tr, -1, &stmt, NULL) == 0 && stmt) {
        while (g_sq.step(stmt) == 100 && app->track_count < PP_MAX_TRACKS) {
            int eng_id = g_sq.column_int(stmt, 0);
            const char *ti = (const char *)g_sq.column_text(stmt, 1);
            const char *ar = (const char *)g_sq.column_text(stmt, 2);
            const char *al = (const char *)g_sq.column_text(stmt, 3);
            const char *gn = (const char *)g_sq.column_text(stmt, 4);
            double bpm = g_sq.column_double(stmt, 5);
            int len_s = g_sq.column_int(stmt, 6);
            const char *rel = (const char *)g_sq.column_text(stmt, 7);
            int key_i = g_sq.column_int(stmt, 8);
            int rating = g_sq.column_int(stmt, 9);
            int br = g_sq.column_int(stmt, 10);
            if (!rel || !rel[0]) continue;

            pp_track tr;
            memset(&tr, 0, sizeof(tr));
            snprintf(tr.title, sizeof(tr.title), "%s", (ti && ti[0]) ? ti : rel);
            snprintf(tr.artist, sizeof(tr.artist), "%s", ar ? ar : "");
            snprintf(tr.album, sizeof(tr.album), "%s", al ? al : "");
            snprintf(tr.genre, sizeof(tr.genre), "%s", gn ? gn : "");
            /* Engine DJ stores path relative to Engine Library parent or with leading ../ */
            if (rel[0] == '/')
                snprintf(tr.path, sizeof(tr.path), "%s", rel);
            else if (strncmp(rel, "../", 3) == 0)
                snprintf(tr.path, sizeof(tr.path), "%s/%s", drv->mount_path, rel + 3);
            else
                snprintf(tr.path, sizeof(tr.path), "%s/%s", drv->mount_path, rel);
            tr.bpm = (bpm > 30.0 && bpm < 300.0) ? bpm : 0.0;
            tr.duration_ms = (len_s > 0) ? (uint32_t)len_s * 1000U : 0;
            tr.bitrate_kbps = (br > 0) ? (uint32_t)br : 0;
            tr.rating = (uint8_t)(rating > 5 ? rating / 20 : (rating < 0 ? 0 : rating));
            tr.drive_idx = (uint8_t)drive_idx;
            tr.source = PP_SRC_ENGINE_DJ;
            tr.src_mask = PP_SRC_BIT_EDJ;
            tr.has_grid = (tr.bpm >= 50.0 && tr.bpm <= 200.0) ? 1 : 0;
            tr.grid_stable = tr.has_grid;
            tr.analyzed = (tr.bpm > 30.0) ? 1 : 0;
            tr.analyzed_ts = (uint32_t)st.st_mtime;
            engine_key_to_camelot(key_i, tr.key_str, sizeof(tr.key_str));

            uint32_t tid = add_track(app, &tr);
            if (tid != UINT32_MAX) {
                pl_add_track(app, root_pl, tid);
                if (map_len >= map_cap) {
                    int nc = map_cap ? map_cap * 2 : 256;
                    int *ns = realloc(src_ids, (size_t)nc * sizeof(int));
                    uint32_t *na = realloc(app_ids, (size_t)nc * sizeof(uint32_t));
                    if (ns && na) { src_ids = ns; app_ids = na; map_cap = nc; }
                }
                if (map_len < map_cap) {
                    src_ids[map_len] = eng_id;
                    app_ids[map_len] = tid;
                    map_len++;
                }
            }
        }
        g_sq.finalize(stmt);
    }

    /* Read Playlists (preserving parentListId hierarchy!) */
    sqlite3_stmt *plst = NULL;
    int pl_map_src[PP_MAX_PLAYLISTS];
    int pl_map_app[PP_MAX_PLAYLISTS];
    int pl_map_parent[PP_MAX_PLAYLISTS];
    int pl_map_n = 0;

    if (g_sq.prepare_v2(db, "SELECT id, title, parentListId FROM Playlist ORDER BY parentListId, title LIMIT 256;", -1, &plst, NULL) != 0) {
        g_sq.prepare_v2(db, "SELECT id, title, 0 FROM Playlist ORDER BY title LIMIT 256;", -1, &plst, NULL);
    }
    if (plst) {
        while (g_sq.step(plst) == 100 && pl_map_n < PP_MAX_PLAYLISTS) {
            int pl_id = g_sq.column_int(plst, 0);
            const char *pname = (const char *)g_sq.column_text(plst, 1);
            int parent_id = g_sq.column_int(plst, 2);
            int p_idx = add_playlist(app, pname ? pname : "Playlist", root_pl, drive_idx, 0, PP_SRC_ENGINE_DJ);
            if (p_idx < 0) break;
            app->playlists[p_idx].rb_pl_id = (uint32_t)pl_id;
            app->playlists[p_idx].rb_parent_id = (uint32_t)parent_id;
            app->playlists[p_idx].db_mtime = (uint32_t)st.st_mtime;
            pl_map_src[pl_map_n] = pl_id;
            pl_map_app[pl_map_n] = p_idx;
            pl_map_parent[pl_map_n] = parent_id;
            pl_map_n++;

            sqlite3_stmt *est = NULL;
            if (g_sq.prepare_v2(db, "SELECT trackId FROM PlaylistEntity WHERE listId = ?1 ORDER BY id;", -1, &est, NULL) == 0 && est) {
                if (g_sq.bind_int) g_sq.bind_int(est, 1, pl_id);
                while (g_sq.step(est) == 100) {
                    int t_eng = g_sq.column_int(est, 0);
                    for (int k = 0; k < map_len; k++) {
                        if (src_ids[k] == t_eng) {
                            pl_add_track(app, p_idx, app_ids[k]);
                            break;
                        }
                    }
                }
                g_sq.finalize(est);
            }
        }
        g_sq.finalize(plst);
    }
    /* Wire parent hierarchy & depth */
    for (int i = 0; i < pl_map_n; i++) {
        if (pl_map_parent[i] > 0) {
            for (int j = 0; j < pl_map_n; j++) {
                if (pl_map_src[j] == pl_map_parent[i]) {
                    app->playlists[pl_map_app[i]].parent_idx = pl_map_app[j];
                    app->playlists[pl_map_app[i]].depth = 1;
                    break;
                }
            }
        }
    }

    free(src_ids);
    free(app_ids);
    g_sq.close(db);
}

/* =========================================================================
 * 2. Rekordbox NEW Reader (PIONEER/rekordbox/exportLibrary.db - Dev Lib Plus)
 * ========================================================================= */
static void load_rekordbox_new_db(pp_app *app, int drive_idx, const pp_drive *drv) {
    if (drv->has_rb_new_enc || !sq_ensure()) return;
    char db_path[PP_PATH_MAX + 64];
    snprintf(db_path, sizeof(db_path), "%s/PIONEER/rekordbox/exportLibrary.db", drv->mount_path);
    struct stat db_st;
    uint32_t db_mtime = (stat(db_path, &db_st) == 0) ? (uint32_t)db_st.st_mtime : 0;
    sqlite3 *db = NULL;
    if (g_sq.open_v2(db_path, &db, 1, NULL) != 0 || !db) return;

    int root_pl = add_playlist(app, "Rekordbox+", -1, drive_idx, 1, PP_SRC_REKORDBOX_NEW);
    if (root_pl >= 0) app->playlists[root_pl].db_mtime = db_mtime;
    int map_cap = 0, map_len = 0;
    int *src_ids = NULL;
    uint32_t *app_ids = NULL;

    const char *sql =
        "SELECT c.content_id, c.title, c.bpmx100, c.length, c.folder_path, c.file_name_l, "
        "c.rating, c.bit_rate, a.name, k.name, g.name "
        "FROM content c "
        "LEFT JOIN artist a ON c.artist_id = a.artist_id "
        "LEFT JOIN key k ON c.key_id = k.key_id "
        "LEFT JOIN genre g ON c.genre_id = g.genre_id "
        "LIMIT 8000;";
    sqlite3_stmt *stmt = NULL;
    if (g_sq.prepare_v2(db, sql, -1, &stmt, NULL) != 0) {
        const char *sql_fb =
            "SELECT c.content_id, c.title, c.bpmx100, c.length, c.folder_path, c.file_name_l, "
            "c.rating, c.bit_rate, a.name, k.name, '' "
            "FROM content c "
            "LEFT JOIN artist a ON c.artist_id = a.artist_id "
            "LEFT JOIN key k ON c.key_id = k.key_id LIMIT 8000;";
        g_sq.prepare_v2(db, sql_fb, -1, &stmt, NULL);
    }
    if (stmt) {
        while (g_sq.step(stmt) == 100 && app->track_count < PP_MAX_TRACKS) {
            int cid = g_sq.column_int(stmt, 0);
            const char *ti = (const char *)g_sq.column_text(stmt, 1);
            int bpmx100 = g_sq.column_int(stmt, 2);
            int len_s = g_sq.column_int(stmt, 3);
            const char *fdir = (const char *)g_sq.column_text(stmt, 4);
            const char *fn = (const char *)g_sq.column_text(stmt, 5);
            int rating = g_sq.column_int(stmt, 6);
            int br = g_sq.column_int(stmt, 7);
            const char *ar = (const char *)g_sq.column_text(stmt, 8);
            const char *kn = (const char *)g_sq.column_text(stmt, 9);
            const char *gn = (const char *)g_sq.column_text(stmt, 10);
            if (!fn || !fn[0]) continue;

            pp_track tr;
            memset(&tr, 0, sizeof(tr));
            snprintf(tr.title, sizeof(tr.title), "%s", (ti && ti[0]) ? ti : fn);
            snprintf(tr.artist, sizeof(tr.artist), "%s", ar ? ar : "");
            snprintf(tr.genre, sizeof(tr.genre), "%s", gn ? gn : "");
            if (fdir && fdir[0])
                snprintf(tr.path, sizeof(tr.path), "%s%s%s", drv->mount_path, fdir, fn);
            else
                snprintf(tr.path, sizeof(tr.path), "%s/%s", drv->mount_path, fn);
            tr.bpm = bpmx100 > 0 ? (double)bpmx100 / 100.0 : 0.0;
            tr.duration_ms = len_s > 0 ? (uint32_t)len_s * 1000U : 0;
            tr.bitrate_kbps = br > 0 ? (uint32_t)br : 0;
            tr.rating = (uint8_t)(rating > 5 ? 5 : (rating < 0 ? 0 : rating));
            tr.drive_idx = (uint8_t)drive_idx;
            tr.source = PP_SRC_REKORDBOX_NEW;
            tr.src_mask = PP_SRC_BIT_RBP;
            tr.has_grid = (tr.bpm >= 50.0 && tr.bpm <= 200.0) ? 1 : 0;
            tr.grid_stable = tr.has_grid;
            tr.analyzed = (tr.bpm > 30.0) ? 1 : 0;
            tr.analyzed_ts = db_mtime;
            tr.rb_track_id = (uint32_t)cid;
            if (kn && kn[0]) snprintf(tr.key_str, sizeof(tr.key_str), "%s", kn);

            uint32_t tid = add_track(app, &tr);
            if (tid != UINT32_MAX) {
                pl_add_track(app, root_pl, tid);
                if (map_len >= map_cap) {
                    int nc = map_cap ? map_cap * 2 : 256;
                    int *ns = realloc(src_ids, (size_t)nc * sizeof(int));
                    uint32_t *na = realloc(app_ids, (size_t)nc * sizeof(uint32_t));
                    if (ns && na) { src_ids = ns; app_ids = na; map_cap = nc; }
                }
                if (map_len < map_cap) {
                    src_ids[map_len] = cid;
                    app_ids[map_len] = tid;
                    map_len++;
                }
            }
        }
        g_sq.finalize(stmt);
    }

    /* Read Rekordbox+ playlists (playlist / playlist_content) */
    sqlite3_stmt *plst = NULL;
    if (g_sq.prepare_v2(db,
        "SELECT playlist_id, name, parent_id, is_folder, seq_no "
        "FROM playlist ORDER BY parent_id, seq_no LIMIT 256;", -1, &plst, NULL) == 0 && plst) {
        while (g_sq.step(plst) == 100) {
            int pl_id = g_sq.column_int(plst, 0);
            const char *pn = (const char *)g_sq.column_text(plst, 1);
            int par_id = g_sq.column_int(plst, 2);
            int is_fld = g_sq.column_int(plst, 3);
            int p_idx = add_playlist(app, (pn && pn[0]) ? pn : "Playlist", root_pl, drive_idx,
                                     (uint8_t)(is_fld ? 1 : 0), PP_SRC_REKORDBOX_NEW);
            if (p_idx < 0) break;
            app->playlists[p_idx].rb_pl_id = (uint32_t)pl_id;
            app->playlists[p_idx].rb_parent_id = (uint32_t)par_id;
            app->playlists[p_idx].db_mtime = db_mtime;
            app->playlists[p_idx].depth = par_id > 0 ? 1 : 0;

            if (!is_fld) {
                sqlite3_stmt *est = NULL;
                if (g_sq.prepare_v2(db,
                    "SELECT content_id FROM playlist_content WHERE playlist_id = ?1 ORDER BY seq_no;",
                    -1, &est, NULL) == 0 && est) {
                    if (g_sq.bind_int) g_sq.bind_int(est, 1, pl_id);
                    while (g_sq.step(est) == 100) {
                        int cid = g_sq.column_int(est, 0);
                        for (int k = 0; k < map_len; k++) {
                            if (src_ids[k] == cid) {
                                pl_add_track(app, p_idx, app_ids[k]);
                                break;
                            }
                        }
                    }
                    g_sq.finalize(est);
                }
            }
        }
        g_sq.finalize(plst);
    }

    free(src_ids);
    free(app_ids);
    g_sq.close(db);
}

/* =========================================================================
 * 3. Rekordbox OLD Reader (PIONEER/rekordbox/export.pdb — EngineX Parity)
 *
 * Mirrors /scripts/shims/eng2rb_rb.h:
 *   - Page size 4096, empty_cand sentinel, seen[] cycle guard
 *   - Full DeviceSQL strings: short ASCII (odd lead), long ASCII (0x40),
 *     UTF-16LE (0x90) and UTF-16BE (0x94) with surrogate pairs & UTF-8 output
 *   - Tables 1 (genres), 2 (artists), 3 (albums), 5 (keys)
 *   - Table 0 (tracks) with metadata lookup & rb_track_id mapping
 *   - Table 7 (PLAYLIST_TREE) with folder hierarchy & sort_order
 *   - Table 8 (PLAYLIST_ENTRIES) sorted by entry_index
 * ========================================================================= */
#define PP_PDB_PAGE_SIZE 4096U

static uint16_t rd_u16(const uint8_t *p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void dsql_push_utf8(char *out, size_t cap, size_t *pos, uint32_t cp) {
    if (cp < 0x80u) {
        if (*pos + 1 < cap) out[(*pos)++] = (char)cp;
    } else if (cp < 0x800u) {
        if (*pos + 2 < cap) {
            out[(*pos)++] = (char)(0xC0u | (cp >> 6));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp < 0x10000u) {
        if (*pos + 3 < cap) {
            out[(*pos)++] = (char)(0xE0u | (cp >> 12));
            out[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    } else if (cp <= 0x10FFFFu) {
        if (*pos + 4 < cap) {
            out[(*pos)++] = (char)(0xF0u | (cp >> 18));
            out[(*pos)++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            out[(*pos)++] = (char)(0x80u | (cp & 0x3Fu));
        }
    }
}

static void pdb_read_dstring(const uint8_t *row, size_t row_len, size_t off, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!row || off >= row_len) return;
    uint8_t lead = row[off];
    if (lead & 1u) {
        /* Short ASCII DeviceSQL string */
        size_t ln = (size_t)(lead >> 1);
        if (ln <= 1) return;
        size_t slen = ln - 1;
        if (off + 1 + slen > row_len) slen = row_len - (off + 1);
        if (slen >= cap) slen = cap - 1;
        memcpy(out, row + off + 1, slen);
        out[slen] = '\0';
        return;
    }
    if (lead == 0x40 || lead == 0x90 || lead == 0x94) {
        if (off + 4 > row_len) return;
        uint16_t tot = rd_u16(row + off + 1);
        if (tot <= 4) return;
        size_t blen = (size_t)(tot - 4);
        if (off + 4 + blen > row_len) blen = row_len - (off + 4);
        const uint8_t *src = row + off + 4;
        if (lead == 0x40) {
            if (blen >= cap) blen = cap - 1;
            memcpy(out, src, blen);
            out[blen] = '\0';
        } else {
            size_t pos = 0;
            int is_be = (lead == 0x94);
            for (size_t i = 0; i + 1 < blen && pos + 4 < cap; i += 2) {
                uint16_t cu = is_be
                    ? (uint16_t)(((uint16_t)src[i] << 8) | src[i + 1])
                    : rd_u16(src + i);
                if (cu == 0) break;
                if (cu >= 0xD800 && cu <= 0xDBFF && i + 3 < blen) {
                    uint16_t lo = is_be
                        ? (uint16_t)(((uint16_t)src[i + 2] << 8) | src[i + 3])
                        : rd_u16(src + i + 2);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        uint32_t cp = 0x10000u + (((uint32_t)(cu - 0xD800u) << 10) | (uint32_t)(lo - 0xDC00u));
                        dsql_push_utf8(out, cap, &pos, cp);
                        i += 2;
                        continue;
                    }
                }
                if (cu >= 0xFFFA && cu <= 0xFFFB) continue;
                dsql_push_utf8(out, cap, &pos, cu);
            }
            out[pos] = '\0';
        }
    }
}

typedef struct { uint32_t id; char name[64]; } pp_pdb_named;
typedef struct { uint32_t parent_id, sort_order, id; uint8_t is_folder; char name[64]; } pp_pdb_pl;
typedef struct { uint32_t entry_index, track_id, playlist_id; } pp_pdb_pe;

typedef struct {
    pp_pdb_named *genres;    uint32_t ngenres, cap_genres;
    pp_pdb_named *artists;   uint32_t nartists, cap_artists;
    pp_pdb_named *albums;    uint32_t nalbums, cap_albums;
    pp_pdb_named *keys;      uint32_t nkeys, cap_keys;
    pp_pdb_pl    *pls;       uint32_t npls, cap_pls;
    pp_pdb_pe    *pes;       uint32_t npes, cap_pes;
    uint32_t     *rb_tids;
    uint32_t     *app_tids;
    uint32_t      ntmap, cap_tmap;
    pp_app       *app;
    const pp_drive *drv;
    int           drive_idx;
    int           root_pl;
    int           cur_table;
    uint32_t      db_mtime;
} pp_pdb_ctx;

static const char *pp_pdb_lookup(const pp_pdb_named *arr, uint32_t n, uint32_t id) {
    if (!id || !arr) return "";
    for (uint32_t i = 0; i < n; i++) if (arr[i].id == id) return arr[i].name;
    return "";
}

static void pp_pdb_push_named(pp_pdb_named **arr, uint32_t *n, uint32_t *cap, uint32_t id, const char *name) {
    if (!id || !name || !name[0] || *n >= 8192u) return;
    if (*n >= *cap) {
        uint32_t nc = *cap ? *cap * 2u : 64u;
        pp_pdb_named *p = realloc(*arr, (size_t)nc * sizeof(pp_pdb_named));
        if (!p) return;
        *arr = p; *cap = nc;
    }
    (*arr)[*n].id = id;
    snprintf((*arr)[*n].name, sizeof((*arr)[*n].name), "%s", name);
    (*n)++;
}

static int pp_pdb_cmp_pe(const void *a, const void *b) {
    const pp_pdb_pe *pa = (const pp_pdb_pe *)a;
    const pp_pdb_pe *pb = (const pp_pdb_pe *)b;
    if (pa->playlist_id != pb->playlist_id) return (pa->playlist_id < pb->playlist_id) ? -1 : 1;
    if (pa->entry_index != pb->entry_index) return (pa->entry_index < pb->entry_index) ? -1 : 1;
    return 0;
}

static int pp_pdb_cmp_pl(const void *a, const void *b) {
    const pp_pdb_pl *pa = (const pp_pdb_pl *)a;
    const pp_pdb_pl *pb = (const pp_pdb_pl *)b;
    if (pa->parent_id != pb->parent_id) return (pa->parent_id < pb->parent_id) ? -1 : 1;
    if (pa->sort_order != pb->sort_order) return (pa->sort_order < pb->sort_order) ? -1 : 1;
    return (pa->id < pb->id) ? -1 : (pa->id > pb->id ? 1 : 0);
}

typedef void (*pp_pdb_row_cb)(const uint8_t *row, size_t rlen, pp_pdb_ctx *c);

static void pp_pdb_walk_table(const uint8_t *buf, size_t fsz, uint32_t npages,
                              uint32_t tidx, uint8_t *seen, pp_pdb_row_cb cb, pp_pdb_ctx *c) {
    uint32_t ntables = rd_u32(buf + 0x08);
    if (tidx >= ntables) return;
    const uint8_t *td = buf + 0x1C + (size_t)tidx * 16u;
    if (0x1C + (size_t)(tidx + 1u) * 16u > fsz) return;
    uint32_t empty_cand = rd_u32(td + 0x04);
    uint32_t cur  = rd_u32(td + 0x08);
    uint32_t last = rd_u32(td + 0x0C);
    memset(seen, 0, npages);
    uint32_t guard = 0;
    while (cur != 0 && cur != empty_cand && cur < npages && guard++ < npages) {
        if (seen[cur]) break;
        seen[cur] = 1;
        size_t p_off = (size_t)cur * PP_PDB_PAGE_SIZE;
        if (p_off + PP_PDB_PAGE_SIZE > fsz) break;
        const uint8_t *pg = buf + p_off;
        uint32_t nxt = rd_u32(pg + 0x0C);
        if ((pg[0x1B] & 0x40u) == 0) {
            uint32_t nr = (uint32_t)pg[0x18] | ((uint32_t)(pg[0x19] & 0x1Fu) << 8);
            for (uint32_t ri = 0; ri < nr; ri++) {
                uint32_t gidx = ri / 16u;
                uint32_t slot = ri % 16u;
                size_t gbase = PP_PDB_PAGE_SIZE - 36u * (size_t)(gidx + 1u);
                if (gbase < 0x28u || gbase + 36u > PP_PDB_PAGE_SIZE) break;
                uint16_t flags = rd_u16(pg + gbase + 2u);
                if (!(flags & (1u << slot))) continue;
                uint16_t roff = rd_u16(pg + gbase + 34u - slot * 2u);
                if (0x28u + roff >= PP_PDB_PAGE_SIZE) continue;
                cb(pg + 0x28u + roff, PP_PDB_PAGE_SIZE - (0x28u + roff), c);
            }
        }
        if (cur == last) break;
        cur = nxt;
    }
}

static void pp_pdb_on_named(const uint8_t *row, size_t rlen, pp_pdb_ctx *c) {
    char nm[64] = {0};
    uint32_t id = 0;
    if (c->cur_table == 1) {
        if (rlen < 5) return;
        id = rd_u32(row);
        pdb_read_dstring(row, rlen, 4, nm, sizeof(nm));
        pp_pdb_push_named(&c->genres, &c->ngenres, &c->cap_genres, id, nm);
    } else if (c->cur_table == 2) {
        if (rlen < 12) return;
        uint16_t st = rd_u16(row);
        id = rd_u32(row + 4);
        size_t ofs = (st == 0x64u) ? (size_t)rd_u16(row + 10) : (size_t)row[9];
        if (ofs < rlen) pdb_read_dstring(row, rlen, ofs, nm, sizeof(nm));
        pp_pdb_push_named(&c->artists, &c->nartists, &c->cap_artists, id, nm);
    } else if (c->cur_table == 3) {
        if (rlen < 24) return;
        uint16_t st = rd_u16(row);
        id = rd_u32(row + 12);
        size_t ofs = (st == 0x84u) ? (size_t)rd_u16(row + 22) : (size_t)row[21];
        if (ofs < rlen) pdb_read_dstring(row, rlen, ofs, nm, sizeof(nm));
        pp_pdb_push_named(&c->albums, &c->nalbums, &c->cap_albums, id, nm);
    } else if (c->cur_table == 5) {
        if (rlen < 5) return;
        id = rd_u32(row);
        pdb_read_dstring(row, rlen, 4, nm, sizeof(nm));
        pp_pdb_push_named(&c->keys, &c->nkeys, &c->cap_keys, id, nm);
    }
}

static void pp_pdb_on_track(const uint8_t *row, size_t rlen, pp_pdb_ctx *c) {
    if (rlen < 0x88u || c->app->track_count >= PP_MAX_TRACKS) return;
    uint32_t sample_rate = rd_u32(row + 0x08);
    uint32_t key_id      = rd_u32(row + 0x20);
    uint32_t bitrate     = rd_u32(row + 0x30);
    uint32_t tempo_x100  = rd_u32(row + 0x38);
    uint32_t genre_id    = rd_u32(row + 0x3C);
    uint32_t album_id    = rd_u32(row + 0x40);
    uint32_t artist_id   = rd_u32(row + 0x44);
    uint32_t rb_id       = rd_u32(row + 0x48);
    uint16_t year        = rd_u16(row + 0x50);
    uint16_t duration_s  = rd_u16(row + 0x54);
    uint8_t  rating      = row[0x58];

    uint16_t o_anlz  = rd_u16(row + 0x5E + 14 * 2);
    uint16_t o_title = rd_u16(row + 0x5E + 17 * 2);
    uint16_t o_fname = rd_u16(row + 0x5E + 19 * 2);
    uint16_t o_fpath = rd_u16(row + 0x5E + 20 * 2);

    char anlz[PP_PATH_MAX] = {0}, title[PP_STR_MAX] = {0}, fname[PP_STR_MAX] = {0}, fpath[PP_PATH_MAX] = {0};
    pdb_read_dstring(row, rlen, o_anlz,  anlz,  sizeof(anlz));
    pdb_read_dstring(row, rlen, o_title, title, sizeof(title));
    pdb_read_dstring(row, rlen, o_fname, fname, sizeof(fname));
    pdb_read_dstring(row, rlen, o_fpath, fpath, sizeof(fpath));
    if (!fpath[0]) return;

    pp_track tr;
    memset(&tr, 0, sizeof(tr));
    snprintf(tr.title, sizeof(tr.title), "%s", title[0] ? title : (fname[0] ? fname : fpath));
    snprintf(tr.artist, sizeof(tr.artist), "%s", pp_pdb_lookup(c->artists, c->nartists, artist_id));
    snprintf(tr.album,  sizeof(tr.album),  "%s", pp_pdb_lookup(c->albums,  c->nalbums,  album_id));
    snprintf(tr.genre,  sizeof(tr.genre),  "%s", pp_pdb_lookup(c->genres,  c->ngenres,  genre_id));
    const char *kname = pp_pdb_lookup(c->keys, c->nkeys, key_id);
    if (kname && kname[0]) {
        int kn = 0, km = 1;
        if (pp_parse_camelot(kname, &kn, &km))
            snprintf(tr.key_str, sizeof(tr.key_str), "%d%c", kn, km ? 'A' : 'B');
        else
            snprintf(tr.key_str, sizeof(tr.key_str), "%s", kname);
    }
    if (fpath[0] == '/')
        snprintf(tr.path, sizeof(tr.path), "%s%s", c->drv->mount_path, fpath);
    else
        snprintf(tr.path, sizeof(tr.path), "%s/%s", c->drv->mount_path, fpath);
    if (anlz[0])
        snprintf(tr.anlz_path, sizeof(tr.anlz_path), "%s%s", c->drv->mount_path, anlz);

    tr.bpm = (tempo_x100 >= 3000u && tempo_x100 <= 30000u) ? (double)tempo_x100 / 100.0 : 0.0;
    tr.duration_ms = (uint32_t)duration_s * 1000u;
    tr.bitrate_kbps = bitrate;
    tr.sample_rate = sample_rate;
    tr.year = year;
    tr.rating = (uint8_t)(rating > 5 ? 5 : rating);
    tr.drive_idx = (uint8_t)c->drive_idx;
    tr.source = PP_SRC_REKORDBOX_OLD;
    tr.src_mask = PP_SRC_BIT_RB;
    tr.analyzed_ts = c->db_mtime;
    if (tr.anlz_path[0]) {
        struct stat ast;
        if (stat(tr.anlz_path, &ast) == 0 && (uint32_t)ast.st_mtime > tr.analyzed_ts)
            tr.analyzed_ts = (uint32_t)ast.st_mtime;
        tr.has_grid = 1;
        tr.analyzed = 1;
    } else if (tr.bpm >= 50.0 && tr.bpm <= 200.0) {
        tr.has_grid = 1;
        tr.analyzed = 1;
    }
    tr.grid_stable = (tr.bpm >= 50.0 && tr.bpm <= 200.0 && tr.has_grid) ? 1 : 0;
    tr.rb_track_id = rb_id;

    uint32_t tid = add_track(c->app, &tr);
    if (tid != UINT32_MAX) {
        pl_add_track(c->app, c->root_pl, tid);
        if (c->ntmap >= c->cap_tmap) {
            uint32_t nc = c->cap_tmap ? c->cap_tmap * 2u : 128u;
            uint32_t *nr = realloc(c->rb_tids, (size_t)nc * sizeof(uint32_t));
            uint32_t *na = realloc(c->app_tids, (size_t)nc * sizeof(uint32_t));
            if (nr && na) { c->rb_tids = nr; c->app_tids = na; c->cap_tmap = nc; }
        }
        if (c->ntmap < c->cap_tmap) {
            c->rb_tids[c->ntmap] = rb_id;
            c->app_tids[c->ntmap] = tid;
            c->ntmap++;
        }
    }
}

static void pp_pdb_on_playlist(const uint8_t *row, size_t rlen, pp_pdb_ctx *c) {
    if (rlen < 21u || c->npls >= 512u) return;
    if (c->npls >= c->cap_pls) {
        uint32_t nc = c->cap_pls ? c->cap_pls * 2u : 64u;
        pp_pdb_pl *p = realloc(c->pls, (size_t)nc * sizeof(pp_pdb_pl));
        if (!p) return;
        c->pls = p; c->cap_pls = nc;
    }
    pp_pdb_pl pl;
    memset(&pl, 0, sizeof(pl));
    pl.parent_id  = rd_u32(row + 0x00);
    pl.sort_order = rd_u32(row + 0x08);
    pl.id         = rd_u32(row + 0x0C);
    pl.is_folder  = (rd_u32(row + 0x10) != 0) ? 1u : 0u;
    pdb_read_dstring(row, rlen, 20, pl.name, sizeof(pl.name));
    if (!pl.id || !pl.name[0]) return;
    c->pls[c->npls++] = pl;
}

static void pp_pdb_on_pl_entry(const uint8_t *row, size_t rlen, pp_pdb_ctx *c) {
    if (rlen < 12u || c->npes >= 32768u) return;
    if (c->npes >= c->cap_pes) {
        uint32_t nc = c->cap_pes ? c->cap_pes * 2u : 256u;
        pp_pdb_pe *p = realloc(c->pes, (size_t)nc * sizeof(pp_pdb_pe));
        if (!p) return;
        c->pes = p; c->cap_pes = nc;
    }
    pp_pdb_pe pe;
    pe.entry_index = rd_u32(row + 0x00);
    pe.track_id    = rd_u32(row + 0x04);
    pe.playlist_id = rd_u32(row + 0x08);
    c->pes[c->npes++] = pe;
}

static uint32_t pp_pdb_find_track(const pp_pdb_ctx *c, uint32_t rb_tid) {
    for (uint32_t i = 0; i < c->ntmap; i++) {
        if (c->rb_tids[i] == rb_tid) return c->app_tids[i];
    }
    return UINT32_MAX;
}

static void pp_pdb_emit_tree(pp_pdb_ctx *c, uint32_t parent_id, int app_parent, uint8_t depth) {
    if (depth > 8) return;
    for (uint32_t i = 0; i < c->npls; i++) {
        if (c->pls[i].parent_id != parent_id) continue;
        const pp_pdb_pl *p = &c->pls[i];
        int p_idx = add_playlist(c->app, p->name, app_parent, c->drive_idx, p->is_folder, PP_SRC_REKORDBOX_OLD);
        if (p_idx < 0) return;
        c->app->playlists[p_idx].depth = depth;
        c->app->playlists[p_idx].rb_pl_id = p->id;
        c->app->playlists[p_idx].rb_parent_id = p->parent_id;
        c->app->playlists[p_idx].sort_order = p->sort_order;
        c->app->playlists[p_idx].db_mtime = c->db_mtime;
        if (p->is_folder) {
            pp_pdb_emit_tree(c, p->id, p_idx, (uint8_t)(depth + 1));
        } else {
            for (uint32_t e = 0; e < c->npes; e++) {
                if (c->pes[e].playlist_id != p->id) continue;
                uint32_t tid = pp_pdb_find_track(c, c->pes[e].track_id);
                if (tid != UINT32_MAX) pl_add_track(c->app, p_idx, tid);
            }
        }
    }
}

static void load_rekordbox_old_pdb(pp_app *app, int drive_idx, const pp_drive *drv) {
    char path[PP_PATH_MAX + 64];
    snprintf(path, sizeof(path), "%s/PIONEER/rekordbox/export.pdb", drv->mount_path);
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(path, sizeof(path), "%s/pioneer/rekordbox/export.pdb", drv->mount_path);
        f = fopen(path, "rb");
        if (!f) return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < (long)PP_PDB_PAGE_SIZE || (sz % (long)PP_PDB_PAGE_SIZE) != 0 || sz > 64L * 1024L * 1024L) {
        fclose(f);
        return;
    }
    size_t fsz = (size_t)sz;
    uint8_t *buf = malloc(fsz);
    if (!buf || fread(buf, 1, fsz, f) != fsz) { free(buf); fclose(f); return; }
    fclose(f);

    uint32_t lpage = rd_u32(buf + 0x04);
    uint32_t ntables = rd_u32(buf + 0x08);
    uint32_t npages = (uint32_t)(fsz / PP_PDB_PAGE_SIZE);
    if (lpage != PP_PDB_PAGE_SIZE || ntables == 0 || ntables > 32) {
        free(buf);
        return;
    }
    uint8_t *seen = calloc(npages, 1);
    if (!seen) { free(buf); return; }

    struct stat pst;
    uint32_t pdb_mtime = (stat(path, &pst) == 0) ? (uint32_t)pst.st_mtime : 0;

    pp_pdb_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.app = app;
    ctx.drv = drv;
    ctx.drive_idx = drive_idx;
    ctx.db_mtime = pdb_mtime;
    ctx.root_pl = add_playlist(app, "Rekordbox", -1, drive_idx, 1, PP_SRC_REKORDBOX_OLD);
    if (ctx.root_pl >= 0) app->playlists[ctx.root_pl].db_mtime = pdb_mtime;

    static const int named_tabs[4] = { 1, 2, 3, 5 };
    for (int i = 0; i < 4; i++) {
        ctx.cur_table = named_tabs[i];
        pp_pdb_walk_table(buf, fsz, npages, (uint32_t)named_tabs[i], seen, pp_pdb_on_named, &ctx);
    }
    pp_pdb_walk_table(buf, fsz, npages, 0, seen, pp_pdb_on_track, &ctx);
    pp_pdb_walk_table(buf, fsz, npages, 7, seen, pp_pdb_on_playlist, &ctx);
    pp_pdb_walk_table(buf, fsz, npages, 8, seen, pp_pdb_on_pl_entry, &ctx);

    if (ctx.npls > 1) qsort(ctx.pls, ctx.npls, sizeof(pp_pdb_pl), pp_pdb_cmp_pl);
    if (ctx.npes > 1) qsort(ctx.pes, ctx.npes, sizeof(pp_pdb_pe), pp_pdb_cmp_pe);

    /* Emit hierarchical folders & ordered playlists identical to EngineX */
    pp_pdb_emit_tree(&ctx, 0, ctx.root_pl, 1);

    free(ctx.genres); free(ctx.artists); free(ctx.albums); free(ctx.keys);
    free(ctx.pls); free(ctx.pes); free(ctx.rb_tids); free(ctx.app_tids);
    free(seen); free(buf);
}

/* =========================================================================
 * 3b. Pure-C ID3v2.3/2.4 + Serato GEOB + FLAC Vorbis Tag Reader (RO)
 *
 * Reads analysis data written directly into audio files by Serato DJ,
 * VirtualDJ, Rekordbox, Mixed In Key, and other DJ tools:
 *   - Standard ID3v2: TIT2, TPE1, TALB, TCON, TBPM, TKEY
 *   - Serato GEOB:    "Serato Autotags", "Serato BeatGrid",
 *                     "Serato Markers2" (Base64 CUE/LOOP/BPMLOCK),
 *                     "Serato Overview" (compressed spectrum overview)
 *   - FLAC Vorbis:    BPM/TBPM, INITIALKEY/KEY, TITLE, ARTIST, ALBUM, GENRE,
 *                     SERATO_AUTOTAGS, SERATO_MARKERS_V2
 * ========================================================================= */
static uint32_t read_u32be_l(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static uint32_t read_u32le_l(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint32_t read_synchsafe(const uint8_t *p) {
    return (((uint32_t)(p[0] & 0x7Fu)) << 21) |
           (((uint32_t)(p[1] & 0x7Fu)) << 14) |
           (((uint32_t)(p[2] & 0x7Fu)) << 7)  |
           ((uint32_t)(p[3] & 0x7Fu));
}
static float read_f32be_l(const uint8_t *p) {
    uint32_t u = read_u32be_l(p);
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static void normalize_key_to_camelot(const char *raw, char *out, size_t cap) {
    if (!raw || !raw[0] || !out || cap == 0) return;
    int num = 0, minor = 0;
    if (pp_parse_camelot(raw, &num, &minor) && num >= 1 && num <= 12) {
        snprintf(out, cap, "%d%c", num, minor ? 'A' : 'B');
    } else {
        /* Fallback: keep clean short text if unrecognized */
        char tmp[16];
        pp_sanitize_text(raw, tmp, sizeof(tmp));
        if (tmp[0]) snprintf(out, cap, "%.11s", tmp);
    }
}

static void utf16be_to_utf8(const uint8_t *src, size_t nbytes, char *dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; i + 1 < nbytes && j + 4 < cap; i += 2) {
        uint16_t cp = (uint16_t)(((uint16_t)src[i] << 8) | src[i + 1]);
        if (cp == 0) break;
        if (cp < 0x80) dst[j++] = (char)cp;
        else if (cp < 0x800) {
            dst[j++] = (char)(0xC0 | (cp >> 6));
            dst[j++] = (char)(0x80 | (cp & 0x3F));
        } else {
            dst[j++] = (char)(0xE0 | (cp >> 12));
            dst[j++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            dst[j++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    dst[j] = '\0';
}

static void decode_id3_text(const uint8_t *data, size_t len, char *out, size_t cap) {
    if (!data || len < 2 || !out || cap == 0) { if (out && cap) out[0] = '\0'; return; }
    uint8_t enc = data[0];
    const uint8_t *s = data + 1;
    size_t slen = len - 1;
    if (enc == 0 || enc == 3) { /* ISO-8859-1 or UTF-8 */
        size_t j = 0;
        for (size_t i = 0; i < slen && j + 1 < cap && s[i] != 0; i++) out[j++] = (char)s[i];
        out[j] = '\0';
    } else if (enc == 1 || enc == 2) { /* UTF-16 w/ BOM or UTF-16BE */
        int le = 0;
        if (slen >= 2 && s[0] == 0xFF && s[1] == 0xFE) { le = 1; s += 2; slen -= 2; }
        else if (slen >= 2 && s[0] == 0xFE && s[1] == 0xFF) { le = 0; s += 2; slen -= 2; }
        size_t j = 0;
        for (size_t i = 0; i + 1 < slen && j + 1 < cap; i += 2) {
            uint16_t cp = le ? (uint16_t)(s[i] | ((uint16_t)s[i + 1] << 8))
                             : (uint16_t)(((uint16_t)s[i] << 8) | s[i + 1]);
            if (cp == 0) break;
            out[j++] = (cp < 0x80) ? (char)cp : ' ';
        }
        out[j] = '\0';
    } else {
        out[0] = '\0';
    }
    /* Trim trailing whitespace */
    size_t n = strlen(out);
    while (n > 0 && (out[n - 1] == ' ' || out[n - 1] == '\t' || out[n - 1] == '\r' || out[n - 1] == '\n'))
        out[--n] = '\0';
}

static int b64_val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static size_t b64_decode(const uint8_t *in, size_t in_len, uint8_t *out, size_t out_cap) {
    size_t o = 0;
    int buf[4], bc = 0;
    for (size_t i = 0; i < in_len; i++) {
        uint8_t c = in[i];
        if (c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
        if (c == '=') break;
        if (c == 0) break;
        int v = b64_val(c);
        if (v < 0) continue;
        buf[bc++] = v;
        if (bc == 4) {
            if (o + 3 > out_cap) break;
            out[o++] = (uint8_t)((buf[0] << 2) | (buf[1] >> 4));
            out[o++] = (uint8_t)(((buf[1] & 0xF) << 4) | (buf[2] >> 2));
            out[o++] = (uint8_t)(((buf[2] & 0x3) << 6) | buf[3]);
            bc = 0;
        }
    }
    if (bc == 2 && o + 1 <= out_cap) {
        out[o++] = (uint8_t)((buf[0] << 2) | (buf[1] >> 4));
    } else if (bc == 3 && o + 2 <= out_cap) {
        out[o++] = (uint8_t)((buf[0] << 2) | (buf[1] >> 4));
        out[o++] = (uint8_t)(((buf[1] & 0xF) << 4) | (buf[2] >> 2));
    }
    return o;
}

static void parse_serato_autotags(const uint8_t *d, size_t n, pp_track *tr, int *hit) {
    /* Layout: 01 01 <bpm>\0 <autogain>\0 <gain_apply>\0 */
    if (!d || n < 5) return;
    size_t pos = (d[0] == 0x01 && d[1] == 0x01) ? 2 : 0;
    char s_bpm[32] = {0}, s_gain[32] = {0};
    size_t i = 0;
    while (pos < n && d[pos] && i + 1 < sizeof(s_bpm)) s_bpm[i++] = (char)d[pos++];
    s_bpm[i] = '\0';
    if (pos < n && d[pos] == 0) pos++;
    i = 0;
    while (pos < n && d[pos] && i + 1 < sizeof(s_gain)) s_gain[i++] = (char)d[pos++];
    s_gain[i] = '\0';

    double bpm = atof(s_bpm);
    if (bpm >= 40.0 && bpm <= 260.0) {
        tr->bpm = bpm;
        tr->analyzed = 1;
        tr->has_id3_tags = 1;
        if (hit) *hit = 1;
    }
    if (s_gain[0]) {
        float g = (float)atof(s_gain);
        if (g >= -24.0f && g <= 24.0f) tr->autogain_db = g;
    }
}

static void parse_serato_beatgrid(const uint8_t *d, size_t n, pp_track *tr, int *hit) {
    /* Layout: 01 00 <count u32be> [<pos_sec f32be> <beats_until_next u32be>]... <last_pos f32be> <last_bpm f32be> */
    if (!d || n < 14) return;
    if (d[0] != 0x01 || d[1] != 0x00) return;
    uint32_t cnt = read_u32be_l(d + 2);
    if (cnt == 0 || cnt > 4096) return;
    float pos_s = read_f32be_l(d + 6);
    if (pos_s >= 0.0f && pos_s < 36000.0f) {
        tr->first_beat_ms = (uint32_t)(pos_s * 1000.0f);
        tr->has_grid = 1;
        tr->has_id3_tags = 1;
        if (hit) *hit = 1;
    }
    /* Last non-terminal marker holds final float32 BPM */
    size_t last_off = 6 + (size_t)(cnt - 1) * 8;
    if (cnt == 1) tr->grid_stable = 1; /* Single constant-tempo anchor! */
    if (last_off + 8 <= n) {
        float bpm = read_f32be_l(d + last_off + 4);
        if (bpm >= 40.0f && bpm <= 260.0f && tr->bpm < 30.0) {
            tr->bpm = (double)bpm;
            tr->analyzed = 1;
        }
    }
}

static void parse_serato_markers2(const uint8_t *d, size_t n, pp_track *tr, int *hit) {
    /* Layout: 01 01 <base64 stream> -> TLV: <type>\0 <len u32be> <payload> */
    if (!d || n < 6) return;
    size_t off = (d[0] == 0x01 && d[1] == 0x01) ? 2 : 0;
    uint8_t dec[16384];
    size_t dn = b64_decode(d + off, n - off, dec, sizeof(dec));
    size_t p = (dn >= 2 && dec[0] == 0x01 && dec[1] == 0x01) ? 2 : 0;
    while (p < dn) {
        if (dec[p] == 0) break;
        const char *tag = (const char *)(dec + p);
        size_t tlen = strnlen(tag, dn - p);
        p += tlen;
        if (p >= dn || dec[p] != 0) break;
        p++;
        if (p + 4 > dn) break;
        uint32_t elen = read_u32be_l(dec + p);
        p += 4;
        if (p + elen > dn) break;
        const uint8_t *ev = dec + p;
        p += elen;

        if (strcmp(tag, "BPMLOCK") == 0 && elen >= 1) {
            if (ev[0]) tr->grid_stable = 1;
        } else if (strcmp(tag, "CUE") == 0 && elen >= 13) {
            /* CUE entry: 00 <idx u8> <pos_ms u32be> 00 <R u8> <G u8> <B u8> 00 00 <name\0> */
            uint8_t idx = ev[1];
            uint32_t pos_ms = read_u32be_l(ev + 2);
            uint32_t col = 0xFF000000u | ((uint32_t)ev[7] << 16) | ((uint32_t)ev[8] << 8) | (uint32_t)ev[9];
            if (idx < PP_MAX_HOTCUES) {
                tr->hotcues[idx].active = 1;
                tr->hotcues[idx].is_loop = 0;
                tr->hotcues[idx].pos_ms = pos_ms;
                tr->hotcues[idx].color = (ev[7] | ev[8] | ev[9]) ? col : pp_hotcue_color(idx);
                if (elen > 12) {
                    char nm[16] = {0};
                    size_t k = 0;
                    for (size_t q = 12; q < elen && ev[q] && k + 1 < sizeof(nm); q++) nm[k++] = (char)ev[q];
                    nm[k] = '\0';
                    snprintf(tr->hotcues[idx].label, sizeof(tr->hotcues[idx].label), "%s", nm[0] ? nm : "");
                }
                if (!tr->hotcues[idx].label[0])
                    snprintf(tr->hotcues[idx].label, sizeof(tr->hotcues[idx].label), "%c", 'A' + idx);
                tr->has_id3_tags = 1;
                if (hit) *hit = 1;
            }
        } else if (strcmp(tag, "LOOP") == 0 && elen >= 15) {
            /* LOOP entry: 00 <idx u8> <start_ms u32be> <end_ms u32be> FF FF FF FF <00> <locked> <name\0> */
            uint32_t start_ms = read_u32be_l(ev + 2);
            uint32_t end_ms   = read_u32be_l(ev + 6);
            if (tr->mem_cue_count < PP_MAX_HOTCUES && end_ms > start_ms) {
                pp_cue *mc = &tr->mem_cues[tr->mem_cue_count++];
                mc->active = 1; mc->is_loop = 1;
                mc->pos_ms = start_ms; mc->end_ms = end_ms;
                mc->color = PP_COL_AMBER;
                snprintf(mc->label, sizeof(mc->label), "SL%d", tr->mem_cue_count);
                tr->has_id3_tags = 1;
                if (hit) *hit = 1;
            }
        }
    }
}

static void parse_serato_overview(const uint8_t *d, size_t n, pp_track *tr, int *hit) {
    /* Header: 01 05 followed by 16-byte columns (240 cols typical = 3842 bytes) */
    if (!d || n < 34) return;
    size_t off = (d[0] == 0x01 && d[1] == 0x05) ? 2 : 0;
    size_t cols = (n - off) / 16;
    if (cols < 8) return;
    for (int i = 0; i < PP_WF_OVERVIEW_PTS; i++) {
        size_t c = ((size_t)i * cols) / (size_t)PP_WF_OVERVIEW_PTS;
        const uint8_t *col = d + off + c * 16;
        uint32_t lo = 0, md = 0, hi = 0;
        for (int b = 0; b < 5; b++) lo += col[b];
        for (int b = 5; b < 11; b++) md += col[b];
        for (int b = 11; b < 16; b++) hi += col[b];
        /* Scale average 0..255 -> 0..31 waveform band height */
        tr->overview[i].low  = (uint8_t)(((lo / 5) * 31) / 255);
        tr->overview[i].mid  = (uint8_t)(((md / 6) * 31) / 255);
        tr->overview[i].high = (uint8_t)(((hi / 5) * 31) / 255);
    }
    tr->has_overview_tag = 1;
    tr->has_id3_tags = 1;
    tr->analyzed = 1;
    if (hit) *hit = 1;
}

static int parse_id3v2_tags(FILE *f, pp_track *tr) {
    uint8_t hdr[10];
    if (fseek(f, 0, SEEK_SET) != 0 || fread(hdr, 1, 10, f) != 10) return 0;
    if (memcmp(hdr, "ID3", 3) != 0) return 0;
    uint8_t ver = hdr[3];
    if (ver != 3 && ver != 4) return 0;
    uint32_t tag_sz = read_synchsafe(hdr + 6);
    if (tag_sz == 0 || tag_sz > 8 * 1024 * 1024) return 0;
    size_t read_cap = (tag_sz > 262144u) ? 262144u : (size_t)tag_sz;
    uint8_t *buf = malloc(read_cap);
    if (!buf) return 0;
    size_t got = fread(buf, 1, read_cap, f);
    size_t pos = 0;
    int hit = 0;
    /* Skip extended header if flag bit 6 set */
    if ((hdr[5] & 0x40) && got >= 4) {
        uint32_t ex = (ver == 4) ? read_synchsafe(buf) : read_u32be_l(buf);
        if (ex < got) pos = (ver == 4) ? ex : (ex + 4);
    }
    while (pos + 10 <= got) {
        if (buf[pos] == 0) break; /* padding */
        char fid[5];
        memcpy(fid, buf + pos, 4); fid[4] = '\0';
        uint32_t fsz = (ver == 4) ? read_synchsafe(buf + pos + 4) : read_u32be_l(buf + pos + 4);
        pos += 10;
        if (fsz == 0 || pos + fsz > got) break;
        const uint8_t *fd = buf + pos;
        pos += fsz;

        char txt[PP_STR_MAX];
        if (strcmp(fid, "TIT2") == 0) {
            decode_id3_text(fd, fsz, txt, sizeof(txt));
            if (txt[0]) { snprintf(tr->title, sizeof(tr->title), "%s", txt); hit = 1; }
        } else if (strcmp(fid, "TPE1") == 0) {
            decode_id3_text(fd, fsz, txt, sizeof(txt));
            if (txt[0]) { snprintf(tr->artist, sizeof(tr->artist), "%s", txt); hit = 1; }
        } else if (strcmp(fid, "TALB") == 0) {
            decode_id3_text(fd, fsz, txt, sizeof(txt));
            if (txt[0]) snprintf(tr->album, sizeof(tr->album), "%s", txt);
        } else if (strcmp(fid, "TCON") == 0) {
            decode_id3_text(fd, fsz, txt, sizeof(txt));
            if (txt[0]) snprintf(tr->genre, sizeof(tr->genre), "%s", txt);
        } else if (strcmp(fid, "TBPM") == 0) {
            decode_id3_text(fd, fsz, txt, sizeof(txt));
            double bpm = atof(txt);
            if (bpm >= 40.0 && bpm <= 260.0 && tr->bpm < 30.0) {
                tr->bpm = bpm; tr->has_id3_tags = 1; tr->analyzed = 1; hit = 1;
            }
        } else if (strcmp(fid, "TKEY") == 0) {
            decode_id3_text(fd, fsz, txt, sizeof(txt));
            if (txt[0] && !tr->key_str[0]) {
                normalize_key_to_camelot(txt, tr->key_str, sizeof(tr->key_str));
                if (tr->key_str[0]) { tr->has_id3_tags = 1; hit = 1; }
            }
        } else if (strcmp(fid, "GEOB") == 0 && fsz > 6) {
            /* GEOB: <enc> <mime\0> <filename\0> <description\0> <binary object> */
            uint8_t enc = fd[0];
            size_t p = 1;
            while (p < fsz && fd[p] != 0) p++; /* mime */
            if (p < fsz) p++;
            /* filename */
            if (enc == 1 || enc == 2) {
                while (p + 1 < fsz && !(fd[p] == 0 && fd[p + 1] == 0)) p += 2;
                if (p + 1 < fsz) p += 2;
            } else {
                while (p < fsz && fd[p] != 0) p++;
                if (p < fsz) p++;
            }
            /* description */
            char desc[64] = {0};
            size_t di = 0;
            if (enc == 1 || enc == 2) {
                while (p + 1 < fsz && !(fd[p] == 0 && fd[p + 1] == 0)) {
                    uint16_t cp = (enc == 2) ? (uint16_t)(((uint16_t)fd[p] << 8) | fd[p + 1])
                                             : (uint16_t)(fd[p] | ((uint16_t)fd[p + 1] << 8));
                    if (cp != 0xFEFF && cp != 0xFFFE && di + 1 < sizeof(desc)) desc[di++] = (char)(cp & 0x7F);
                    p += 2;
                }
                if (p + 1 < fsz) p += 2;
            } else {
                while (p < fsz && fd[p] != 0) {
                    if (di + 1 < sizeof(desc)) desc[di++] = (char)fd[p];
                    p++;
                }
                if (p < fsz) p++;
            }
            desc[di] = '\0';
            if (p < fsz) {
                const uint8_t *obj = fd + p;
                size_t obj_len = fsz - p;
                if (strcmp(desc, "Serato Autotags") == 0) parse_serato_autotags(obj, obj_len, tr, &hit);
                else if (strcmp(desc, "Serato BeatGrid") == 0) parse_serato_beatgrid(obj, obj_len, tr, &hit);
                else if (strcmp(desc, "Serato Markers2") == 0) parse_serato_markers2(obj, obj_len, tr, &hit);
                else if (strcmp(desc, "Serato Overview") == 0) parse_serato_overview(obj, obj_len, tr, &hit);
            }
        }
    }
    free(buf);
    return hit;
}

static int parse_flac_vorbis_tags(FILE *f, pp_track *tr) {
    uint8_t mag[4];
    if (fseek(f, 0, SEEK_SET) != 0 || fread(mag, 1, 4, f) != 4) return 0;
    if (memcmp(mag, "fLaC", 4) != 0) return 0;
    int hit = 0;
    for (int blk = 0; blk < 16; blk++) {
        uint8_t bh[4];
        if (fread(bh, 1, 4, f) != 4) break;
        int is_last = (bh[0] & 0x80) != 0;
        int btype = bh[0] & 0x7F;
        uint32_t blen = ((uint32_t)bh[1] << 16) | ((uint32_t)bh[2] << 8) | (uint32_t)bh[3];
        if (btype == 4 && blen > 8 && blen <= 262144u) {
            uint8_t *vb = malloc(blen);
            if (!vb) break;
            if (fread(vb, 1, blen, f) == blen) {
                size_t p = 0;
                uint32_t vlen = read_u32le_l(vb + p); p += 4 + vlen;
                if (p + 4 <= blen) {
                    uint32_t cnt = read_u32le_l(vb + p); p += 4;
                    for (uint32_t i = 0; i < cnt && p + 4 <= blen; i++) {
                        uint32_t cl = read_u32le_l(vb + p); p += 4;
                        if (p + cl > blen) break;
                        const char *s = (const char *)(vb + p);
                        p += cl;
                        const char *eq = memchr(s, '=', cl);
                        if (!eq) continue;
                        size_t kl = (size_t)(eq - s);
                        size_t vl = cl - kl - 1;
                        char k[32], v[256];
                        if (kl >= sizeof(k)) kl = sizeof(k) - 1;
                        if (vl >= sizeof(v)) vl = sizeof(v) - 1;
                        memcpy(k, s, kl); k[kl] = '\0';
                        memcpy(v, eq + 1, vl); v[vl] = '\0';
                        if (strcasecmp(k, "TITLE") == 0 && v[0]) { snprintf(tr->title, sizeof(tr->title), "%s", v); hit = 1; }
                        else if (strcasecmp(k, "ARTIST") == 0 && v[0]) { snprintf(tr->artist, sizeof(tr->artist), "%s", v); hit = 1; }
                        else if (strcasecmp(k, "ALBUM") == 0 && v[0]) snprintf(tr->album, sizeof(tr->album), "%s", v);
                        else if (strcasecmp(k, "GENRE") == 0 && v[0]) snprintf(tr->genre, sizeof(tr->genre), "%s", v);
                        else if ((strcasecmp(k, "BPM") == 0 || strcasecmp(k, "TBPM") == 0) && tr->bpm < 30.0) {
                            double bpm = atof(v);
                            if (bpm >= 40.0 && bpm <= 260.0) { tr->bpm = bpm; tr->has_id3_tags = 1; tr->analyzed = 1; hit = 1; }
                        } else if ((strcasecmp(k, "INITIALKEY") == 0 || strcasecmp(k, "KEY") == 0 || strcasecmp(k, "TKEY") == 0) && !tr->key_str[0]) {
                            normalize_key_to_camelot(v, tr->key_str, sizeof(tr->key_str));
                            if (tr->key_str[0]) { tr->has_id3_tags = 1; hit = 1; }
                        } else if (strcasecmp(k, "SERATO_AUTOTAGS") == 0) {
                            parse_serato_autotags((const uint8_t *)eq + 1, cl - kl - 1, tr, &hit);
                        } else if (strcasecmp(k, "SERATO_MARKERS_V2") == 0) {
                            parse_serato_markers2((const uint8_t *)eq + 1, cl - kl - 1, tr, &hit);
                        }
                    }
                }
            }
            free(vb);
            break;
        } else {
            if (fseek(f, (long)blen, SEEK_CUR) != 0) break;
        }
        if (is_last) break;
    }
    return hit;
}

int pp_tags_read_file(const char *path, pp_track *tr) {
    if (!path || !path[0] || !tr) return 0;
    const char *dot = strrchr(path, '.');
    if (!dot) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    int hit = 0;
    if (strcasecmp(dot, ".flac") == 0) {
        hit = parse_flac_vorbis_tags(f, tr);
    } else if (strcasecmp(dot, ".mp3") == 0 || strcasecmp(dot, ".aiff") == 0 || strcasecmp(dot, ".aif") == 0) {
        hit = parse_id3v2_tags(f, tr);
    }
    fclose(f);
    return hit;
}

/* =========================================================================
 * 3c. Serato DJ Crate Reader (_Serato_/Subcrates/*.crate, strictly RO)
 * ========================================================================= */
static void parse_serato_crate_tracks(pp_app *app, int drive_idx, const pp_drive *drv,
                                      int pl_idx, const uint8_t *buf, size_t len) {
    size_t pos = 0;
    while (pos + 8 <= len) {
        char tag[5];
        memcpy(tag, buf + pos, 4); tag[4] = '\0';
        uint32_t clen = read_u32be_l(buf + pos + 4);
        pos += 8;
        if (pos + clen > len) break;
        if (strcmp(tag, "otrk") == 0) {
            /* Nested container: find ptrk (UTF-16BE relative path) */
            size_t sub = pos, end = pos + clen;
            while (sub + 8 <= end) {
                char st[5];
                memcpy(st, buf + sub, 4); st[4] = '\0';
                uint32_t sl = read_u32be_l(buf + sub + 4);
                sub += 8;
                if (sub + sl > end) break;
                if (strcmp(st, "ptrk") == 0 && sl >= 2) {
                    char rel[PP_PATH_MAX];
                    utf16be_to_utf8(buf + sub, sl, rel, sizeof(rel));
                    for (char *q = rel; *q; q++) if (*q == '\\') *q = '/';
                    const char *rp = rel;
                    while (*rp == '/') rp++;
                    if (rp[0]) {
                        char full[PP_PATH_MAX];
                        snprintf(full, sizeof(full), "%s/%s", drv->mount_path, rp);
                        pp_track tr;
                        memset(&tr, 0, sizeof(tr));
                        const char *base = strrchr(rp, '/');
                        base = base ? base + 1 : rp;
                        split_filename_meta(base, tr.artist, sizeof(tr.artist), tr.title, sizeof(tr.title));
                        snprintf(tr.path, sizeof(tr.path), "%s", full);
                        tr.drive_idx = (uint8_t)drive_idx;
                        tr.source = PP_SRC_SERATO;
                        tr.src_mask = PP_SRC_BIT_SERATO;
                        struct stat tst;
                        if (stat(full, &tst) == 0) tr.analyzed_ts = (uint32_t)tst.st_mtime;
                        pp_tags_read_file(full, &tr);
                        uint32_t tid = add_track(app, &tr);
                        if (tid != UINT32_MAX && pl_idx >= 0) pl_add_track(app, pl_idx, tid);
                    }
                }
                sub += sl;
            }
        }
        pos += clen;
    }
}

static void load_serato_crates(pp_app *app, int drive_idx, const pp_drive *drv) {
    char sc_dir[PP_PATH_MAX + 64];
    snprintf(sc_dir, sizeof(sc_dir), "%s/_Serato_/Subcrates", drv->mount_path);
    struct stat st;
    if (stat(sc_dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        snprintf(sc_dir, sizeof(sc_dir), "%s/_Serato_Backup/Subcrates", drv->mount_path);
        if (stat(sc_dir, &st) != 0 || !S_ISDIR(st.st_mode)) return;
    }
    DIR *dir = opendir(sc_dir);
    if (!dir) return;
    int root_pl = add_playlist(app, "Serato DJ", -1, drive_idx, 1, PP_SRC_SERATO);
    if (root_pl >= 0) app->playlists[root_pl].db_mtime = (uint32_t)st.st_mtime;

    struct dirent *de;
    while ((de = readdir(dir)) != NULL && app->playlist_count < PP_MAX_PLAYLISTS) {
        size_t nl = strlen(de->d_name);
        if (nl < 7 || strcasecmp(de->d_name + nl - 6, ".crate") != 0) continue;
        /* Convert "Parent%%Child.crate" -> "Parent / Child" */
        char pname[64];
        size_t j = 0;
        for (size_t i = 0; i < nl - 6 && j + 4 < sizeof(pname); i++) {
            if (de->d_name[i] == '%' && de->d_name[i + 1] == '%') {
                pname[j++] = ' '; pname[j++] = '/'; pname[j++] = ' ';
                i++;
            } else {
                pname[j++] = de->d_name[i];
            }
        }
        pname[j] = '\0';

        char cpath[PP_PATH_MAX + 128];
        snprintf(cpath, sizeof(cpath), "%s/%s", sc_dir, de->d_name);
        struct stat cst;
        if (stat(cpath, &cst) != 0 || cst.st_size <= 0 || cst.st_size > 8 * 1024 * 1024) continue;
        FILE *f = fopen(cpath, "rb");
        if (!f) continue;
        uint8_t *buf = malloc((size_t)cst.st_size);
        if (!buf) { fclose(f); continue; }
        size_t rd = fread(buf, 1, (size_t)cst.st_size, f);
        fclose(f);
        int pl_idx = add_playlist(app, pname, root_pl, drive_idx, 0, PP_SRC_SERATO);
        if (pl_idx >= 0) {
            app->playlists[pl_idx].src_mask = PP_SRC_BIT_SERATO;
            app->playlists[pl_idx].db_mtime = (uint32_t)cst.st_mtime;
        }
        parse_serato_crate_tracks(app, drive_idx, drv, pl_idx, buf, rd);
        free(buf);
    }
    closedir(dir);
}

/* =========================================================================
 * 3d. VirtualDJ database.xml + Playlists Reader (strictly RO)
 * ========================================================================= */
static int xml_get_attr(const char *tag, const char *attr, char *out, size_t cap) {
    if (!tag || !attr || !out || cap == 0) return 0;
    out[0] = '\0';
    size_t al = strlen(attr);
    const char *p = tag;
    while ((p = strstr(p, attr)) != NULL) {
        if ((p == tag || p[-1] == ' ' || p[-1] == '\t') && p[al] == '=') {
            const char *q = p + al + 1;
            char quote = *q;
            if (quote != '"' && quote != '\'') return 0;
            q++;
            size_t j = 0;
            while (*q && *q != quote && j + 1 < cap) {
                if (*q == '&') {
                    if (strncmp(q, "&amp;", 5) == 0) { out[j++] = '&'; q += 5; continue; }
                    if (strncmp(q, "&quot;", 6) == 0) { out[j++] = '"'; q += 6; continue; }
                    if (strncmp(q, "&apos;", 6) == 0) { out[j++] = '\''; q += 6; continue; }
                    if (strncmp(q, "&lt;", 4) == 0) { out[j++] = '<'; q += 4; continue; }
                    if (strncmp(q, "&gt;", 4) == 0) { out[j++] = '>'; q += 4; continue; }
                }
                out[j++] = *q++;
            }
            out[j] = '\0';
            return 1;
        }
        p += al;
    }
    return 0;
}

static void load_virtualdj_db(pp_app *app, int drive_idx, const pp_drive *drv) {
    char db_path[PP_PATH_MAX + 96];
    snprintf(db_path, sizeof(db_path), "%s/VirtualDJ/database.xml", drv->mount_path);
    struct stat st;
    if (stat(db_path, &st) != 0) {
        snprintf(db_path, sizeof(db_path), "%s/VirtualDJ Local Database/database.xml", drv->mount_path);
        if (stat(db_path, &st) != 0) return;
    }
    FILE *f = fopen(db_path, "r");
    if (!f) return;

    int root_pl = add_playlist(app, "VirtualDJ", -1, drive_idx, 1, PP_SRC_VIRTUALDJ);
    if (root_pl >= 0) app->playlists[root_pl].db_mtime = (uint32_t)st.st_mtime;

    char line[2048];
    pp_track cur;
    int in_song = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "<Song ")) {
            memset(&cur, 0, sizeof(cur));
            in_song = 1;
            char fp[PP_PATH_MAX];
            if (xml_get_attr(line, "FilePath", fp, sizeof(fp)) && fp[0]) {
                for (char *q = fp; *q; q++) if (*q == '\\') *q = '/';
                const char *rel = fp;
                /* Strip Windows drive letter (e.g. D:/) or mount prefix */
                if (isalpha((unsigned char)rel[0]) && rel[1] == ':') rel += 2;
                while (*rel == '/') rel++;
                if (strncmp(fp, drv->mount_path, strlen(drv->mount_path)) == 0)
                    snprintf(cur.path, sizeof(cur.path), "%s", fp);
                else
                    snprintf(cur.path, sizeof(cur.path), "%s/%s", drv->mount_path, rel);
                const char *base = strrchr(rel, '/');
                base = base ? base + 1 : rel;
                split_filename_meta(base, cur.artist, sizeof(cur.artist), cur.title, sizeof(cur.title));
            }
            cur.drive_idx = (uint8_t)drive_idx;
            cur.source = PP_SRC_VIRTUALDJ;
            cur.src_mask = PP_SRC_BIT_VDJ;
            cur.analyzed_ts = (uint32_t)st.st_mtime;
        } else if (in_song && strstr(line, "<Tags ")) {
            char v[PP_STR_MAX];
            if (xml_get_attr(line, "Author", v, sizeof(v)) && v[0]) snprintf(cur.artist, sizeof(cur.artist), "%s", v);
            else if (xml_get_attr(line, "Artist", v, sizeof(v)) && v[0]) snprintf(cur.artist, sizeof(cur.artist), "%s", v);
            if (xml_get_attr(line, "Title", v, sizeof(v)) && v[0]) snprintf(cur.title, sizeof(cur.title), "%s", v);
            if (xml_get_attr(line, "Album", v, sizeof(v)) && v[0]) snprintf(cur.album, sizeof(cur.album), "%s", v);
            if (xml_get_attr(line, "Genre", v, sizeof(v)) && v[0]) snprintf(cur.genre, sizeof(cur.genre), "%s", v);
            if (xml_get_attr(line, "Bpm", v, sizeof(v)) && v[0]) {
                double b = atof(v);
                if (b >= 40.0 && b <= 260.0) { cur.bpm = b; cur.has_id3_tags = 1; }
            }
            if (xml_get_attr(line, "Key", v, sizeof(v)) && v[0]) {
                normalize_key_to_camelot(v, cur.key_str, sizeof(cur.key_str));
                if (cur.key_str[0]) cur.has_id3_tags = 1;
            }
        } else if (in_song && strstr(line, "<Infos ")) {
            char v[64];
            if (xml_get_attr(line, "SongLength", v, sizeof(v))) {
                double sec = atof(v);
                if (sec > 0.0) cur.duration_ms = (uint32_t)(sec * 1000.0);
            }
        } else if (in_song && strstr(line, "<Scan ")) {
            char v[64];
            /* VirtualDJ Scan Bpm is inter-beat period in seconds: BPM = 60.0 / Scan.Bpm! */
            if (xml_get_attr(line, "Bpm", v, sizeof(v))) {
                double spb = atof(v);
                if (spb > 0.20 && spb < 1.50) {
                    cur.bpm = 60.0 / spb;
                    cur.analyzed = 1;
                    cur.grid_stable = 1;
                }
            }
            if (xml_get_attr(line, "Key", v, sizeof(v)) && v[0]) {
                normalize_key_to_camelot(v, cur.key_str, sizeof(cur.key_str));
            }
        } else if (in_song && strstr(line, "<Poi ")) {
            char vpos[32], vtype[32], vnum[16], vname[32];
            double pos_s = xml_get_attr(line, "Pos", vpos, sizeof(vpos)) ? atof(vpos) : -1.0;
            xml_get_attr(line, "Type", vtype, sizeof(vtype));
            int num = xml_get_attr(line, "Num", vnum, sizeof(vnum)) ? atoi(vnum) : 0;
            xml_get_attr(line, "Name", vname, sizeof(vname));
            if (pos_s >= 0.0) {
                uint32_t pms = (uint32_t)(pos_s * 1000.0);
                if (strcasecmp(vtype, "beatgrid") == 0) {
                    cur.first_beat_ms = pms;
                    cur.has_grid = 1;
                } else if (num >= 1 && num <= PP_MAX_HOTCUES && (vtype[0] == '\0' || strcasecmp(vtype, "cue") == 0)) {
                    int idx = num - 1;
                    cur.hotcues[idx].active = 1;
                    cur.hotcues[idx].pos_ms = pms;
                    cur.hotcues[idx].color = pp_hotcue_color(idx);
                    snprintf(cur.hotcues[idx].label, sizeof(cur.hotcues[idx].label), "%s", vname[0] ? vname : "CUE");
                }
            }
        } else if (in_song && strstr(line, "</Song>")) {
            in_song = 0;
            if (cur.path[0] && cur.title[0]) {
                pp_tags_read_file(cur.path, &cur);
                uint32_t tid = add_track(app, &cur);
                if (tid != UINT32_MAX && root_pl >= 0) pl_add_track(app, root_pl, tid);
            }
        }
    }
    fclose(f);
}

/* =========================================================================
 * 4. Recursive Folder / USB Scanner (MP3, WAV, FLAC, AIFF, OGG, M4A)
 * ========================================================================= */
static void scan_dir_rec(pp_app *app, int drive_idx, const char *dir_path,
                         int parent_pl, int depth, int *count_out) {
    if (depth > 5 || app->track_count >= PP_MAX_TRACKS || *count_out >= 4000) return;
    DIR *dir = opendir(dir_path);
    if (!dir) return;

    int cur_pl = parent_pl;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL && app->track_count < PP_MAX_TRACKS && *count_out < 4000) {
        if (de->d_name[0] == '.') continue;
        /* Skip internal DB & OpenPlatter folders */
        if (strcasecmp(de->d_name, "PIONEER") == 0 ||
            strcasecmp(de->d_name, "Engine Library") == 0 ||
            strcasecmp(de->d_name, "_Serato_") == 0 ||
            strcasecmp(de->d_name, "_Serato_Backup") == 0 ||
            strcasecmp(de->d_name, "VirtualDJ") == 0 ||
            strcasecmp(de->d_name, "VirtualDJ Local Database") == 0 ||
            strcasecmp(de->d_name, "openplatter") == 0 ||
            strcasecmp(de->d_name, "System Volume Information") == 0 ||
            strcasecmp(de->d_name, "$RECYCLE.BIN") == 0)
            continue;

        char full[PP_PATH_MAX];
        int n = snprintf(full, sizeof(full), "%s/%s", dir_path, de->d_name);
        if (n <= 0 || n >= (int)sizeof(full)) continue;

        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            int sub_pl = add_playlist(app, de->d_name, parent_pl, drive_idx, 1, PP_SRC_FOLDER);
            scan_dir_rec(app, drive_idx, full, sub_pl >= 0 ? sub_pl : parent_pl, depth + 1, count_out);
        } else if (S_ISREG(st.st_mode) && pp_is_audio_ext(de->d_name)) {
            pp_track tr;
            memset(&tr, 0, sizeof(tr));
            split_filename_meta(de->d_name, tr.artist, sizeof(tr.artist), tr.title, sizeof(tr.title));
            snprintf(tr.path, sizeof(tr.path), "%s", full);
            tr.drive_idx = (uint8_t)drive_idx;
            tr.source = PP_SRC_FOLDER;
            tr.src_mask = PP_SRC_BIT_DIR;
            tr.analyzed_ts = (uint32_t)st.st_mtime;
            /* Read ID3v2 / Serato GEOB / FLAC tags so previously analyzed tracks work immediately! */
            pp_tags_read_file(full, &tr);
            uint32_t tid = add_track(app, &tr);
            if (tid != UINT32_MAX) {
                pl_add_track(app, cur_pl, tid);
                (*count_out)++;
            }
        }
    }
    closedir(dir);
}

/* =========================================================================
 * 5. Smart Multi-Source Quality Scoring, Deduplication & Playlist Merging
 *
 * When the same audio file or same playlist name appears in BOTH Rekordbox
 * and Engine DJ (or raw folders), we NEVER destroy either database:
 *   - Track winner is picked by completeness (BPM, key, beatgrid, stability,
 *     hot cues, memory cues, waveform, tags) + recency (newer mtime).
 *   - Missing secondary fields on the winner are gap-filled from runner-up.
 *   - Duplicate playlists with identical normalized names are merged into a
 *     single RB+EDJ entry preserving winning track order + unique extras.
 * ========================================================================= */
static int count_active_cues(const pp_cue *cues) {
    int n = 0;
    for (int i = 0; i < PP_MAX_HOTCUES; i++) if (cues[i].active) n++;
    return n;
}

static int overview_has_signal(const pp_wf_sample *ov) {
    for (int i = 0; i < PP_WF_OVERVIEW_PTS; i += 8) {
        if (ov[i].low > 0 || ov[i].mid > 0 || ov[i].high > 0) return 1;
    }
    return 0;
}

int pp_track_quality_score(const pp_track *t) {
    if (!t) return 0;
    int s = 0;
    /* BPM stability */
    if (t->bpm >= 50.0 && t->bpm <= 200.0) s += 16;
    else if (t->bpm > 30.0 && t->bpm < 260.0) s += 8;
    /* Key validity */
    int kn = 0, km = 0;
    if (t->key_str[0] && pp_parse_camelot(t->key_str, &kn, &km)) s += 12;
    /* Beatgrid & stability */
    if (t->has_grid || t->first_beat_ms > 0) s += 14;
    if (t->grid_stable) s += 6;
    /* Waveform / analysis file */
    if (t->analyzed || overview_has_signal(t->overview)) s += 12;
    else if (t->anlz_path[0]) s += 10;
    /* Hot Cues & Memory Cues */
    int hc = count_active_cues(t->hotcues);
    if (hc > PP_MAX_HOTCUES) hc = PP_MAX_HOTCUES;
    s += hc * 4;
    int mc = t->mem_cue_count > 6 ? 6 : (t->mem_cue_count < 0 ? 0 : t->mem_cue_count);
    s += mc * 2;
    /* Metadata completeness */
    if (t->title[0]) s += 2;
    if (t->artist[0]) s += 2;
    if (t->album[0]) s += 1;
    if (t->genre[0]) s += 2;
    if (t->year > 0) s += 1;
    if (t->rating > 0) s += 2;
    if (t->duration_ms > 0) s += 2;
    if (t->bitrate_kbps > 0) s += 1;
    /* Analyzed DB stability bonus over raw folder scan */
    if (t->source == PP_SRC_REKORDBOX_OLD || t->source == PP_SRC_REKORDBOX_NEW || t->source == PP_SRC_ENGINE_DJ)
        s += 6;
    if (t->sample_rate >= 44100) s += 2;
    if (t->cached) s += 4;
    if (s > 255) s = 255;
    return s;
}

static void norm_pl_name(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    int prev_sp = 1;
    for (size_t i = 0; src && src[i] && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == ' ' || c == '\t' || c == '_' || c == '-') {
            if (!prev_sp) { dst[j++] = ' '; prev_sp = 1; }
        } else {
            dst[j++] = (char)tolower(c);
            prev_sp = 0;
        }
    }
    while (j > 0 && dst[j - 1] == ' ') j--;
    dst[j] = '\0';
}

static void norm_track_relkey(const pp_app *app, const pp_track *t, char *dst, size_t cap) {
    const char *p = t->path;
    if (t->drive_idx < app->drive_count && app->drives[t->drive_idx].mount_path[0]) {
        size_t ml = strlen(app->drives[t->drive_idx].mount_path);
        if (strncmp(p, app->drives[t->drive_idx].mount_path, ml) == 0) p += ml;
    }
    while (*p == '/' || *p == '\\') p++;
    size_t j = 0;
    for (size_t i = 0; p[i] && j + 1 < cap; i++) {
        char c = (p[i] == '\\') ? '/' : (char)tolower((unsigned char)p[i]);
        if (c == '/' && j > 0 && dst[j - 1] == '/') continue;
        dst[j++] = c;
    }
    dst[j] = '\0';
}

static const char *track_basename(const char *norm_path) {
    const char *sl = strrchr(norm_path, '/');
    return sl ? sl + 1 : norm_path;
}

static int tracks_are_same(const pp_track *a, const char *ka, const pp_track *b, const char *kb) {
    if (ka[0] && kb[0] && strcmp(ka, kb) == 0) return 1;
    /* Fallback: same filename + duration within 2s (when both have paths & durations) */
    if (ka[0] && kb[0]) {
        const char *ba = track_basename(ka);
        const char *bb = track_basename(kb);
        if (ba[0] && strcmp(ba, bb) == 0) {
            if (a->duration_ms == 0 || b->duration_ms == 0) return 1;
            uint32_t diff = (a->duration_ms > b->duration_ms) ? (a->duration_ms - b->duration_ms) : (b->duration_ms - a->duration_ms);
            if (diff <= 2000u) return 1;
        }
    }
    /* Demo / virtual tracks without filesystem path: exact title + artist match */
    if (!a->path[0] && !b->path[0] && a->title[0] && b->title[0] &&
        strcasecmp(a->title, b->title) == 0 && strcasecmp(a->artist, b->artist) == 0) {
        return 1;
    }
    return 0;
}

static void gap_fill_track(pp_track *win, const pp_track *lose) {
    win->src_mask |= lose->src_mask ? lose->src_mask : pp_src_bit(lose->source);
    if (!win->key_str[0] && lose->key_str[0]) snprintf(win->key_str, sizeof(win->key_str), "%s", lose->key_str);
    if (!win->artist[0] && lose->artist[0]) snprintf(win->artist, sizeof(win->artist), "%s", lose->artist);
    if (!win->album[0] && lose->album[0]) snprintf(win->album, sizeof(win->album), "%s", lose->album);
    if (!win->genre[0] && lose->genre[0]) snprintf(win->genre, sizeof(win->genre), "%s", lose->genre);
    if (win->bpm < 30.0 && lose->bpm >= 30.0) win->bpm = lose->bpm;
    if (win->duration_ms == 0 && lose->duration_ms > 0) win->duration_ms = lose->duration_ms;
    if (win->first_beat_ms == 0 && lose->first_beat_ms > 0) win->first_beat_ms = lose->first_beat_ms;
    if (win->bitrate_kbps == 0 && lose->bitrate_kbps > 0) win->bitrate_kbps = lose->bitrate_kbps;
    if (win->sample_rate == 0 && lose->sample_rate > 0) win->sample_rate = lose->sample_rate;
    if (win->year == 0 && lose->year > 0) win->year = lose->year;
    if (win->rating == 0 && lose->rating > 0) win->rating = lose->rating;
    if (!win->anlz_path[0] && lose->anlz_path[0]) snprintf(win->anlz_path, sizeof(win->anlz_path), "%s", lose->anlz_path);
    if (!win->has_grid && lose->has_grid) win->has_grid = 1;
    if (!win->grid_stable && lose->grid_stable) win->grid_stable = 1;
    if (!win->has_id3_tags && lose->has_id3_tags) win->has_id3_tags = 1;
    if (!win->has_overview_tag && lose->has_overview_tag) win->has_overview_tag = 1;
    if (win->autogain_db == 0.0f && lose->autogain_db != 0.0f) win->autogain_db = lose->autogain_db;
    if (!win->analyzed && lose->analyzed) win->analyzed = 1;
    if (!win->cached && lose->cached) win->cached = 1;
    if (lose->analyzed_ts > win->analyzed_ts) win->analyzed_ts = lose->analyzed_ts;
    if (!overview_has_signal(win->overview) && overview_has_signal(lose->overview))
        memcpy(win->overview, lose->overview, sizeof(win->overview));
    if (count_active_cues(win->hotcues) == 0 && count_active_cues(lose->hotcues) > 0)
        memcpy(win->hotcues, lose->hotcues, sizeof(win->hotcues));
    if (win->mem_cue_count == 0 && lose->mem_cue_count > 0) {
        memcpy(win->mem_cues, lose->mem_cues, sizeof(win->mem_cues));
        win->mem_cue_count = lose->mem_cue_count;
    }
    if (win->main_cue_ms == 0 && lose->main_cue_ms > 0) win->main_cue_ms = lose->main_cue_ms;
    win->quality_score = (uint8_t)pp_track_quality_score(win);
}

static int pl_has_track(const pp_playlist *pl, uint32_t tid) {
    for (int i = 0; i < pl->track_count; i++) if (pl->track_ids[i] == tid) return 1;
    return 0;
}

static int is_root_virtual_pl(const pp_playlist *pl) {
    if (pl->parent_idx == -1 && pl->is_folder) {
        if (strcmp(pl->name, "Engine DJ") == 0 ||
            strcmp(pl->name, "Rekordbox") == 0 ||
            strcmp(pl->name, "Rekordbox+") == 0 ||
            strcmp(pl->name, "Serato DJ") == 0 ||
            strcmp(pl->name, "VirtualDJ") == 0 ||
            strncmp(pl->name, "DIR: ", 5) == 0)
            return 1;
    }
    return 0;
}

void pp_library_merge_smart(pp_app *app) {
    if (!app || app->track_count <= 0) return;

    int nt = app->track_count;
    uint32_t *remap = malloc((size_t)nt * sizeof(uint32_t));
    char (*keys)[160] = calloc((size_t)nt, sizeof(*keys));
    if (!remap || !keys) { free(remap); free(keys); return; }

    for (int i = 0; i < nt; i++) {
        remap[i] = (uint32_t)i;
        app->tracks[i].src_mask |= pp_src_bit(app->tracks[i].source);
        app->tracks[i].quality_score = (uint8_t)pp_track_quality_score(&app->tracks[i]);
        norm_track_relkey(app, &app->tracks[i], keys[i], sizeof(keys[i]));
    }

    /* Deduplicate tracks, keeping the better-analyzed / newer / more stable winner */
    uint8_t *dropped = calloc((size_t)nt, 1);
    if (dropped) {
        for (int i = 0; i < nt; i++) {
            if (dropped[i]) continue;
            for (int j = i + 1; j < nt; j++) {
                if (dropped[j]) continue;
                if (!tracks_are_same(&app->tracks[i], keys[i], &app->tracks[j], keys[j])) continue;
                int si = (int)app->tracks[i].quality_score;
                int sj = (int)app->tracks[j].quality_score;
                /* Recency tie-breaker: >60s newer analysis gets +6 */
                if (app->tracks[i].analyzed_ts > app->tracks[j].analyzed_ts + 60u) si += 6;
                else if (app->tracks[j].analyzed_ts > app->tracks[i].analyzed_ts + 60u) sj += 6;
                /* Stability tie-breaker */
                if (app->tracks[i].grid_stable && !app->tracks[j].grid_stable) si += 4;
                else if (app->tracks[j].grid_stable && !app->tracks[i].grid_stable) sj += 4;

                if (sj > si) {
                    /* j wins over i: promote j data into slot i so indices stay stable */
                    pp_track loser = app->tracks[i];
                    app->tracks[i] = app->tracks[j];
                    app->tracks[i].id = (uint32_t)i;
                    gap_fill_track(&app->tracks[i], &loser);
                } else {
                    gap_fill_track(&app->tracks[i], &app->tracks[j]);
                }
                remap[j] = (uint32_t)i;
                dropped[j] = 1;
            }
        }
        /* Compact track array and rebuild final_remap for playlists */
        uint32_t *final_remap = malloc((size_t)nt * sizeof(uint32_t));
        if (final_remap) {
            int nw = 0;
            for (int i = 0; i < nt; i++) {
                if (!dropped[i]) {
                    if (nw != i) app->tracks[nw] = app->tracks[i];
                    app->tracks[nw].id = (uint32_t)nw;
                    final_remap[i] = (uint32_t)nw;
                    nw++;
                } else {
                    final_remap[i] = UINT32_MAX;
                }
            }
            for (int i = 0; i < nt; i++) {
                if (dropped[i]) {
                    uint32_t w = remap[i];
                    final_remap[i] = (w < (uint32_t)nt) ? final_remap[w] : 0;
                }
            }
            app->track_count = nw;

            /* Remap and deduplicate track IDs inside every playlist */
            for (int p = 0; p < app->playlist_count; p++) {
                pp_playlist *pl = &app->playlists[p];
                int dst = 0;
                for (int k = 0; k < pl->track_count; k++) {
                    uint32_t old_t = pl->track_ids[k];
                    if (old_t >= (uint32_t)nt) continue;
                    uint32_t new_t = final_remap[old_t];
                    if (new_t == UINT32_MAX || new_t >= (uint32_t)app->track_count) continue;
                    int dup = 0;
                    for (int z = 0; z < dst; z++) if (pl->track_ids[z] == new_t) { dup = 1; break; }
                    if (!dup) pl->track_ids[dst++] = new_t;
                }
                pl->track_count = dst;
            }
            free(final_remap);
        }
        free(dropped);
    }
    free(remap);
    free(keys);

    /* Merge duplicate playlists with identical normalized names across RB / Engine DJ */
    int np = app->playlist_count;
    if (np <= 1) return;
    uint8_t *pl_drop = calloc((size_t)np, 1);
    int *pl_remap = malloc((size_t)np * sizeof(int));
    if (!pl_drop || !pl_remap) { free(pl_drop); free(pl_remap); return; }
    for (int i = 0; i < np; i++) {
        pl_remap[i] = i;
        app->playlists[i].src_mask |= pp_src_bit(app->playlists[i].source);
    }

    for (int i = 0; i < np; i++) {
        if (pl_drop[i] || app->playlists[i].is_folder || is_root_virtual_pl(&app->playlists[i])) continue;
        char ni[64];
        norm_pl_name(app->playlists[i].name, ni, sizeof(ni));
        if (!ni[0]) continue;
        for (int j = i + 1; j < np; j++) {
            if (pl_drop[j] || app->playlists[j].is_folder || is_root_virtual_pl(&app->playlists[j])) continue;
            char nj[64];
            norm_pl_name(app->playlists[j].name, nj, sizeof(nj));
            if (strcmp(ni, nj) != 0) continue;

            pp_playlist *pi = &app->playlists[i];
            pp_playlist *pj = &app->playlists[j];

            /* Score both playlists (size + avg track quality + recency + DB source bonus) */
            int qi = 0, qj = 0;
            for (int k = 0; k < pi->track_count; k++)
                if (pi->track_ids[k] < (uint32_t)app->track_count) qi += app->tracks[pi->track_ids[k]].quality_score;
            for (int k = 0; k < pj->track_count; k++)
                if (pj->track_ids[k] < (uint32_t)app->track_count) qj += app->tracks[pj->track_ids[k]].quality_score;
            int si = pi->track_count * 2 + (pi->track_count ? qi / pi->track_count : 0) + (pi->source != PP_SRC_FOLDER ? 6 : 0);
            int sj = pj->track_count * 2 + (pj->track_count ? qj / pj->track_count : 0) + (pj->source != PP_SRC_FOLDER ? 6 : 0);
            if (pi->db_mtime > pj->db_mtime + 60u) si += 8;
            else if (pj->db_mtime > pi->db_mtime + 60u) sj += 8;

            if (sj > si) {
                /* Promote pj as primary order, append unique tracks from pi */
                uint32_t *orig_ids = pi->track_ids;
                int orig_cnt = pi->track_count;
                pi->track_ids = pj->track_ids;
                pi->track_count = pj->track_count;
                pj->track_ids = NULL;
                pj->track_count = 0;
                for (int k = 0; k < orig_cnt; k++)
                    if (!pl_has_track(pi, orig_ids[k])) pl_add_track(app, i, orig_ids[k]);
                free(orig_ids);
                pi->source = pj->source;
            } else {
                for (int k = 0; k < pj->track_count; k++)
                    if (!pl_has_track(pi, pj->track_ids[k])) pl_add_track(app, i, pj->track_ids[k]);
                free(pj->track_ids);
                pj->track_ids = NULL;
                pj->track_count = 0;
            }
            pi->src_mask |= pj->src_mask;
            {
                int n_dj = ((pi->src_mask & (PP_SRC_BIT_RB | PP_SRC_BIT_RBP)) != 0) +
                           ((pi->src_mask & PP_SRC_BIT_EDJ) != 0) +
                           ((pi->src_mask & PP_SRC_BIT_SERATO) != 0) +
                           ((pi->src_mask & PP_SRC_BIT_VDJ) != 0);
                if (n_dj >= 2) pi->source = PP_SRC_MERGED;
            }
            if (pj->db_mtime > pi->db_mtime) pi->db_mtime = pj->db_mtime;
            pi->merged_count++;
            pl_drop[j] = 1;
            pl_remap[j] = i;
        }
    }

    int nw = 0;
    int *compact_map = malloc((size_t)np * sizeof(int));
    if (compact_map) {
        for (int i = 0; i < np; i++) {
            if (!pl_drop[i]) {
                if (nw != i) app->playlists[nw] = app->playlists[i];
                compact_map[i] = nw++;
            } else {
                compact_map[i] = -1;
            }
        }
        for (int i = 0; i < nw; i++) {
            int par = app->playlists[i].parent_idx;
            if (par >= 0 && par < np) {
                int tgt = pl_drop[par] ? pl_remap[par] : par;
                app->playlists[i].parent_idx = (tgt >= 0 && tgt < np) ? compact_map[tgt] : -1;
            }
        }
        for (int b = 0; b < 4; b++) {
            int s = app->settings.playlist_bank[b];
            if (s >= 0 && s < np) {
                int tgt = pl_drop[s] ? pl_remap[s] : s;
                app->settings.playlist_bank[b] = (tgt >= 0 && tgt < np) ? compact_map[tgt] : -1;
            }
        }
        app->playlist_count = nw;
        free(compact_map);
    }
    free(pl_drop);
    free(pl_remap);
}

void pp_library_init(pp_app *app) {
    pthread_mutex_init(&app->lib_lock, NULL);
    ensure_track_cap(app, 512);
    ensure_pl_cap(app, 64);
}

void pp_library_free(pp_app *app) {
    pthread_mutex_lock(&app->lib_lock);
    for (int i = 0; i < app->playlist_count; i++)
        free(app->playlists[i].track_ids);
    free(app->playlists);
    free(app->tracks);
    app->playlists = NULL;
    app->tracks = NULL;
    app->playlist_count = app->track_count = 0;
    app->playlist_cap = app->track_cap = 0;
    pthread_mutex_unlock(&app->lib_lock);
}

void pp_library_rescan_all(pp_app *app) {
    pthread_mutex_lock(&app->lib_lock);
    for (int i = 0; i < app->playlist_count; i++)
        free(app->playlists[i].track_ids);
    app->playlist_count = 0;
    app->track_count = 0;

    for (int i = 0; i < app->drive_count; i++) {
        pp_drive *d = &app->drives[i];
        d->track_count = 0;
        if (!d->mounted || !d->mount_path[0]) continue;
        int before = app->track_count;

        if (d->has_engine_dj)
            load_engine_dj_db(app, i, d);
        if (d->has_rb_new && !d->has_rb_new_enc)
            load_rekordbox_new_db(app, i, d);
        if (d->has_rb_old)
            load_rekordbox_old_pdb(app, i, d);
        if (d->has_serato)
            load_serato_crates(app, i, d);
        if (d->has_vdj)
            load_virtualdj_db(app, i, d);

        /* Always expose Folders view (w/ ID3v2 / Serato GEOB / FLAC tag reading!) */
        char ftitle[64];
        snprintf(ftitle, sizeof(ftitle), "DIR: %s", d->label);
        int f_pl = add_playlist(app, ftitle, -1, i, 1, PP_SRC_FOLDER);
        int fcount = 0;
        scan_dir_rec(app, i, d->mount_path, f_pl, 0, &fcount);

        d->track_count = app->track_count - before;
    }

    /* Smart deduplication & merging across Rekordbox + Engine DJ + Serato + VirtualDJ + Folders */
    pp_library_merge_smart(app);

    pthread_mutex_unlock(&app->lib_lock);
    pp_library_rebuild_filter(app);
}

void pp_library_toggle_tag(pp_app *app, uint32_t track_id) {
    pthread_mutex_lock(&app->lib_lock);
    if (track_id < (uint32_t)app->track_count)
        app->tracks[track_id].tagged ^= 1;
    pthread_mutex_unlock(&app->lib_lock);
}

void pp_library_clear_tags(pp_app *app) {
    pthread_mutex_lock(&app->lib_lock);
    for (int i = 0; i < app->track_count; i++) app->tracks[i].tagged = 0;
    pthread_mutex_unlock(&app->lib_lock);
}

void pp_library_set_rating(pp_app *app, uint32_t track_id, uint8_t rating) {
    if (rating > 5) rating = 5;
    pthread_mutex_lock(&app->lib_lock);
    if (track_id < (uint32_t)app->track_count)
        app->tracks[track_id].rating = rating;
    pthread_mutex_unlock(&app->lib_lock);
}

void pp_library_mark_played(pp_app *app, uint32_t track_id) {
    pthread_mutex_lock(&app->lib_lock);
    if (track_id < (uint32_t)app->track_count)
        app->tracks[track_id].played = 1;
    pthread_mutex_unlock(&app->lib_lock);
}

int pp_library_find_adjacent(pp_app *app, uint32_t cur_track_id, int dir) {
    pthread_mutex_lock(&app->lib_lock);
    int res = -1;
    if (app->filtered_count > 0) {
        int pos = -1;
        for (int i = 0; i < app->filtered_count; i++) {
            if ((uint32_t)app->filtered_ids[i] == cur_track_id) { pos = i; break; }
        }
        if (pos < 0) res = app->filtered_ids[0];
        else {
            int np = pos + (dir >= 0 ? 1 : -1);
            if (np < 0) np = app->filtered_count - 1;
            if (np >= app->filtered_count) np = 0;
            res = app->filtered_ids[np];
        }
    } else if (app->track_count > 0) {
        int np = (int)cur_track_id + (dir >= 0 ? 1 : -1);
        if (np < 0) np = app->track_count - 1;
        if (np >= app->track_count) np = 0;
        res = np;
    }
    pthread_mutex_unlock(&app->lib_lock);
    return res;
}

static int str_icontains(const char *hay, const char *needle) {
    if (!needle || !needle[0]) return 1;
    if (!hay) return 0;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        if (strncasecmp(p, needle, nlen) == 0) return 1;
    }
    return 0;
}

static const pp_app *g_sort_app = NULL;
static int cmp_filtered_id(const void *a, const void *b) {
    const pp_app *app = g_sort_app;
    if (!app) return 0;
    int ia = *(const int *)a;
    int ib = *(const int *)b;
    if (ia < 0 || ia >= app->track_count || ib < 0 || ib >= app->track_count) return 0;
    const pp_track *ta = &app->tracks[ia];
    const pp_track *tb = &app->tracks[ib];
    switch (app->settings.sort_mode) {
        case 1: return strcasecmp(ta->title, tb->title);
        case 2: {
            int r = strcasecmp(ta->artist, tb->artist);
            return r != 0 ? r : strcasecmp(ta->title, tb->title);
        }
        case 3: return (ta->bpm < tb->bpm) ? -1 : (ta->bpm > tb->bpm ? 1 : 0);
        case 4: {
            int na = 0, ma = 0, nb = 0, mb = 0;
            pp_parse_camelot(ta->key_str, &na, &ma);
            pp_parse_camelot(tb->key_str, &nb, &mb);
            if (na != nb) return na - nb;
            return ma - mb;
        }
        case 5: return (int)tb->rating - (int)ta->rating;
        case 6: return (ta->duration_ms < tb->duration_ms) ? -1 : (ta->duration_ms > tb->duration_ms ? 1 : 0);
        default: return 0;
    }
}

void pp_library_rebuild_filter(pp_app *app) {
    pthread_mutex_lock(&app->lib_lock);
    app->filtered_count = 0;

    int mn = 0, mm = 1;
    double mbpm = 0.0;
    const char *mgenre = "";
    if (app->master_deck >= 0 && app->master_deck < PP_MAX_DECKS && app->decks[app->master_deck].loaded) {
        pp_parse_camelot(app->decks[app->master_deck].key_str, &mn, &mm);
        mbpm = app->decks[app->master_deck].bpm;
        uint32_t mtid = app->decks[app->master_deck].track_id;
        if (mtid < (uint32_t)app->track_count) mgenre = app->tracks[mtid].genre;
    }

    /* Mode 2: HISTORY (newest played first) */
    if (app->view == PP_VIEW_BROWSE && app->browse_mode == 2) {
        for (int h = app->history_count - 1; h >= 0 && app->filtered_count < PP_MAX_TRACKS; h--) {
            uint32_t tid = app->history[h].track_id;
            if (tid >= (uint32_t)app->track_count ||
                strcmp(app->tracks[tid].title, app->history[h].title) != 0) {
                int found = -1;
                for (int k = 0; k < app->track_count; k++) {
                    if (strcmp(app->tracks[k].title, app->history[h].title) == 0) {
                        found = k;
                        break;
                    }
                }
                if (found < 0) continue;
                tid = (uint32_t)found;
            }
            const pp_track *t = &app->tracks[tid];
            if (app->search_query[0] &&
                !str_icontains(t->title, app->search_query) &&
                !str_icontains(t->artist, app->search_query))
                continue;
            app->filtered_ids[app->filtered_count++] = (int)tid;
        }
        if (app->selected_row >= app->filtered_count)
            app->selected_row = app->filtered_count > 0 ? app->filtered_count - 1 : 0;
        if (app->track_scroll > app->selected_row)
            app->track_scroll = app->selected_row;
        pthread_mutex_unlock(&app->lib_lock);
        return;
    }

    int use_pl = (app->browse_mode == 0 && app->selected_pl >= 0 && app->selected_pl < app->playlist_count);
    int total = use_pl ? app->playlists[app->selected_pl].track_count : app->track_count;

    for (int i = 0; i < total && app->filtered_count < PP_MAX_TRACKS; i++) {
        uint32_t tid = use_pl ? app->playlists[app->selected_pl].track_ids[i] : (uint32_t)i;
        if (tid >= (uint32_t)app->track_count) continue;
        const pp_track *t = &app->tracks[tid];

        if (app->view == PP_VIEW_TAGLIST && !t->tagged) continue;
        /* Mode 1: MATCHING / RELATED TRACKS (CDJ-3000/XDJ-AZ customizable criteria) */
        if (app->view == PP_VIEW_BROWSE && app->browse_mode == 1) {
            if (app->master_deck >= 0 && app->master_deck < PP_MAX_DECKS &&
                app->decks[app->master_deck].loaded &&
                tid == app->decks[app->master_deck].track_id) continue;
            int mtype = app->settings.match_mode;
            int need_bpm = (mtype == 0 || mtype == 2);
            int need_key = (mtype == 0 || mtype == 1);
            int need_genre = (mtype == 3);
            if (need_bpm && mbpm > 30.0 && t->bpm > 30.0) {
                double diff_pct = fabs((t->bpm - mbpm) / mbpm) * 100.0;
                if (diff_pct > 6.5) continue;
            }
            if (need_key && mn > 0) {
                int tn = 0, tm = 1;
                if (!pp_parse_camelot(t->key_str, &tn, &tm) || !pp_camelot_compatible(mn, mm, tn, tm))
                    continue;
            }
            if (need_genre && mgenre[0]) {
                if (!t->genre[0] || strcasecmp(t->genre, mgenre) != 0) continue;
            }
        }
        if (app->search_query[0]) {
            if (!str_icontains(t->title, app->search_query) &&
                !str_icontains(t->artist, app->search_query) &&
                !str_icontains(t->genre, app->search_query) &&
                !str_icontains(t->key_str, app->search_query))
                continue;
        }
        if (app->filter.active) {
            if (app->filter.src_filter >= 0 && t->source != app->filter.src_filter) continue;
            if (app->filter.min_rating > 0 && t->rating < app->filter.min_rating) continue;
            if (app->filter.bpm_center > 0 && t->bpm > 1.0 &&
                fabs(t->bpm - (double)app->filter.bpm_center) > (double)app->filter.bpm_tol)
                continue;
            if (app->filter.key_match && mn > 0) {
                int tn = 0, tm = 1;
                if (!pp_parse_camelot(t->key_str, &tn, &tm) || !pp_camelot_compatible(mn, mm, tn, tm))
                    continue;
            }
        }
        app->filtered_ids[app->filtered_count++] = (int)tid;
    }

    if (app->settings.sort_mode > 0 && app->filtered_count > 1) {
        g_sort_app = app;
        qsort(app->filtered_ids, (size_t)app->filtered_count, sizeof(int), cmp_filtered_id);
        g_sort_app = NULL;
    }

    if (app->selected_row >= app->filtered_count)
        app->selected_row = app->filtered_count > 0 ? app->filtered_count - 1 : 0;
    if (app->track_scroll > app->selected_row)
        app->track_scroll = app->selected_row;
    pthread_mutex_unlock(&app->lib_lock);
}

/* Populate rich realistic demo drives & tracks (used ONLY with --demo flag) */
void pp_library_populate_demo(pp_app *app) {
    pthread_mutex_lock(&app->drives_lock);
    app->drive_count = 0;
    struct { const char *name; const char *lbl; uint8_t kind; uint64_t tot, fr; uint8_t rb1, rb2, edj; int cnt; } ds[] = {
        {"sda1",      "PRIME4 SSD 1TB", PP_DRV_INTERNAL_SATA, 953869, 412300, 1, 1, 1, 6},
        {"mmcblk0p1", "SDXC 256GB",     PP_DRV_SD,            244120, 118400, 1, 0, 1, 3},
        {"sdb1",      "SANDISK USB-A",  PP_DRV_USB,            61024,  28900, 1, 1, 0, 3},
        {"sdc1",      "KINGSTON HUB",   PP_DRV_USB,           122048,  91200, 0, 0, 0, 2},
    };
    for (int i = 0; i < 4; i++) {
        pp_drive *d = &app->drives[app->drive_count++];
        memset(d, 0, sizeof(*d));
        snprintf(d->dev_name, sizeof(d->dev_name), "%s", ds[i].name);
        snprintf(d->dev_node, sizeof(d->dev_node), "/dev/%s", ds[i].name);
        snprintf(d->label, sizeof(d->label), "%s", ds[i].lbl);
        snprintf(d->mount_path, sizeof(d->mount_path), "/media/%s", ds[i].name);
        snprintf(d->fs_type, sizeof(d->fs_type), "exfat");
        d->kind = ds[i].kind;
        d->locked = (ds[i].kind == PP_DRV_INTERNAL_SATA) ? 1 : 0;
        d->mounted = 1;
        d->total_mb = ds[i].tot;
        d->free_mb = ds[i].fr;
        d->has_rb_old = ds[i].rb1;
        d->has_rb_new = ds[i].rb2;
        d->has_engine_dj = ds[i].edj;
        d->op_writable = (i < 3) ? 1 : 0; /* 4th demo drive illustrates RO fallback! */
        d->has_op_cache = (i < 3) ? 1 : 0;
        d->has_op_history = (i < 2) ? 1 : 0;
        d->op_cache_files = (i == 0) ? 6 : (i == 1 ? 3 : (i == 2 ? 2 : 0));
        d->track_count = ds[i].cnt;
    }
    pthread_mutex_unlock(&app->drives_lock);

    pthread_mutex_lock(&app->lib_lock);
    int p_edj = add_playlist(app, "Mainstage Techno", -1, 0, 0, PP_SRC_ENGINE_DJ);
    int p_rb  = add_playlist(app, "Club House 2026",  -1, 0, 0, PP_SRC_REKORDBOX_OLD);
    int p_rbp = add_playlist(app, "Warmup Grooves",   -1, 2, 0, PP_SRC_REKORDBOX_NEW);
    int p_ser = add_playlist(app, "Serato Crate 26",  -1, 1, 0, PP_SRC_SERATO);
    int p_vdj = add_playlist(app, "VirtualDJ Set",    -1, 2, 0, PP_SRC_VIRTUALDJ);
    int p_dir = add_playlist(app, "USB Raw Folder",   -1, 3, 1, PP_SRC_FOLDER);
    /* Duplicate playlist from Engine DJ to demonstrate smart RB+EDJ merging live! */
    int p_dup = add_playlist(app, "Club House 2026",  -1, 1, 0, PP_SRC_ENGINE_DJ);
    (void)p_ser; (void)p_vdj;

    static const struct {
        const char *title, *artist, *key, *genre;
        double bpm; uint32_t dur_s; uint8_t drv, src, rating; int pl;
    } tracks[] = {
        {"Midnight Voltage",      "Klangwerk",        "8A", "Techno",     128.00, 342, 0, PP_SRC_ENGINE_DJ,     5, 0},
        {"Solar Horizon (Dub)",   "Marek & Vance",    "8A", "Melodic",    126.00, 398, 0, PP_SRC_REKORDBOX_OLD, 5, 1},
        {"Pulse Driver",          "Nina Kraft",       "9A", "Peak Time",  132.00, 315, 0, PP_SRC_ENGINE_DJ,     4, 0},
        {"Velvet Afterhours",     "Tomasz B.",        "7A", "Deep House", 122.00, 412, 0, PP_SRC_REKORDBOX_NEW, 4, 2},
        {"Subway Echoes",         "Analog Syndicate", "8B", "Tech House", 126.00, 356, 1, PP_SRC_REKORDBOX_OLD, 5, 1},
        {"Neon Skyline",          "DJ Nova",          "6A", "Progressive",128.00, 380, 1, PP_SRC_ENGINE_DJ,     3, 0},
        {"Acid Basement 303",     "Raw Signal",       "5A", "Acid",       134.00, 298, 2, PP_SRC_REKORDBOX_NEW, 4, 0},
        {"Golden Hour Groove",    "Lukas M.",         "11B","House",      124.00, 330, 2, PP_SRC_REKORDBOX_OLD, 5, 1},
        {"Strobe Therapy",        "Vektor",           "10A","Techno",     130.00, 364, 2, PP_SRC_ENGINE_DJ,     4, 0},
        {"Warehouse Raw Mix",     "Unknown Artist",   "8A", "USB",        128.00, 305, 3, PP_SRC_FOLDER,        3, 3},
        {"Live Cut #04",          "DJPD66",           "9A", "USB",        129.50, 274, 3, PP_SRC_FOLDER,        5, 3},
        {"Sunset Terrace",        "Kasia & Sol",      "7B", "Organic",    120.00, 421, 1, PP_SRC_REKORDBOX_NEW, 4, 2},
    };
    int pls[4] = { p_edj, p_rb, p_rbp, p_dir };
    for (int i = 0; i < 12; i++) {
        pp_track tr;
        memset(&tr, 0, sizeof(tr));
        snprintf(tr.title, sizeof(tr.title), "%s", tracks[i].title);
        snprintf(tr.artist, sizeof(tr.artist), "%s", tracks[i].artist);
        snprintf(tr.key_str, sizeof(tr.key_str), "%s", tracks[i].key);
        snprintf(tr.genre, sizeof(tr.genre), "%s", tracks[i].genre);
        tr.bpm = tracks[i].bpm;
        tr.duration_ms = tracks[i].dur_s * 1000U;
        tr.bitrate_kbps = 320;
        tr.sample_rate = 44100;
        tr.drive_idx = tracks[i].drv;
        tr.source = tracks[i].src;
        tr.src_mask = pp_src_bit(tracks[i].src);
        tr.rating = tracks[i].rating;
        tr.analyzed = 1;
        tr.has_grid = 1;
        tr.grid_stable = 1;
        tr.analyzed_ts = 1766000000u + (uint32_t)i * 600u;
        tr.tagged = (i == 0 || i == 2 || i == 10);
        float brk0 = 0.25f + 0.04f * (float)(i % 6);
        float brk1 = brk0 + 0.14f + 0.02f * (float)(i % 3);
        float bass_w = 0.72f + 0.28f * (float)((i * 3) % 4) / 3.0f;
        float mid_w  = 0.50f + 0.50f * (float)((i * 5 + 1) % 5) / 4.0f;
        float hi_w   = 0.35f + 0.55f * (float)((i * 7 + 2) % 4) / 3.0f;
        for (int k = 0; k < PP_WF_OVERVIEW_PTS; k++) {
            float t = (float)k / (float)PP_WF_OVERVIEW_PTS;
            float env = 0.24f + 0.74f * (t > 0.08f && t < 0.90f ? 1.0f : 0.40f);
            if (t > brk0 && t < brk1) env *= 0.30f; /* unique breakdown */
            float kick = 0.55f + 0.45f * fabsf(sinf(t * (140.0f + i * 19.0f) + (float)i));
            float mid  = 0.35f + 0.65f * fabsf(sinf(t * (63.0f + i * 11.0f) + (float)i * 1.9f));
            float hi   = 0.20f + 0.75f * fabsf(cosf(t * (190.0f + i * 23.0f) + (float)i * 0.7f));
            tr.overview[k].low  = (uint8_t)(kick * env * bass_w * 30.0f);
            tr.overview[k].mid  = (uint8_t)(mid  * env * mid_w  * 29.0f);
            tr.overview[k].high = (uint8_t)(hi   * env * hi_w   * 26.0f);
        }
        tr.hotcues[0] = (pp_cue){1, 0, 15000, 0, pp_hotcue_color(0), "INTRO"};
        tr.hotcues[1] = (pp_cue){1, 0, 60000, 0, pp_hotcue_color(1), "DROP 1"};
        tr.hotcues[2] = (pp_cue){1, 0, 145000, 0, pp_hotcue_color(2), "BREAK"};
        tr.hotcues[3] = (pp_cue){1, 0, 190000, 0, pp_hotcue_color(3), "DROP 2"};
        uint32_t tid = add_track(app, &tr);
        if (tid != UINT32_MAX) {
            pl_add_track(app, pls[tracks[i].pl], tid);
            if (i == 1 || i == 7) pl_add_track(app, p_dup, tid);
            if (i == 0 || i == 4 || i == 8) pl_add_track(app, p_ser, tid);
            if (i == 2 || i == 5 || i == 11) pl_add_track(app, p_vdj, tid);
        }
    }
    /* Duplicate weaker Engine DJ version of Solar Horizon (Dub) -> smart merge picks RB winner & tags RB+EDJ! */
    if (app->track_count > 1) {
        pp_track dup_tr = app->tracks[1];
        dup_tr.source = PP_SRC_ENGINE_DJ;
        dup_tr.src_mask = PP_SRC_BIT_EDJ;
        dup_tr.key_str[0] = '\0';
        memset(dup_tr.hotcues, 0, sizeof(dup_tr.hotcues));
        dup_tr.analyzed_ts = 1765000000u;
        uint32_t dtid = add_track(app, &dup_tr);
        if (dtid != UINT32_MAX) pl_add_track(app, p_dup, dtid);
    }
    pp_library_merge_smart(app);
    pthread_mutex_unlock(&app->lib_lock);
    pp_library_rebuild_filter(app);
}
