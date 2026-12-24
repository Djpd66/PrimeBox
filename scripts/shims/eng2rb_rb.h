/*
 * eng2rb_rb.h — Spec-compliant Pioneer Rekordbox writer & validator:
 *   - ANLZ0000.DAT: PMAI, PPTH, PVBR, PQTZ, PCOB, PWAV, PWV2
 *   - ANLZ0000.EXT: PMAI, PPTH, PWV3, PWV4 (color overview), PWV5 (color detail), PCO2
 *   - ANLZ0000.2EX: PMAI, PPTH, PWV6 (3-band overview), PWV7 (3-band detail)
 *   - export.pdb  : DeviceSQL 4096B paged database, all 20 tables (0..19)
 *
 * Compatible with BOTH Pioneer XDJ-RX3 (v1.20) AND Pioneer XDJ-XZ (v1.26).
 * All file writes go to temp files and atomically rename() on completion.
 */
#ifndef ENG2RB_RB_H
#define ENG2RB_RB_H

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>

#include "eng2rb_audio.h"
#include "eng2rb_sqlite.h"

/* ---------------- endian & atomic buffer helpers ---------------- */

static inline void rb_w16be(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void rb_w32be(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static inline void rb_w16le(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void rb_w32le(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline uint16_t rb_r16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t rb_r32le(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint32_t rb_r32be(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

typedef struct {
    uint8_t *d;
    size_t len;
    size_t cap;
} rb_buf;

static void rbb_free(rb_buf *b) { free(b->d); b->d = NULL; b->len = b->cap = 0; }

static int rbb_grow(rb_buf *b, size_t add)
{
    if (b->len + add <= b->cap) return 0;
    size_t nc = b->cap ? b->cap * 2 : 4096;
    while (nc < b->len + add) nc *= 2;
    uint8_t *p = (uint8_t *)realloc(b->d, nc);
    if (!p) return -1;
    b->d = p;
    b->cap = nc;
    return 0;
}

static int rbb_put(rb_buf *b, const void *src, size_t n)
{
    if (rbb_grow(b, n) != 0) return -1;
    memcpy(b->d + b->len, src, n);
    b->len += n;
    return 0;
}

static int rbb_zeros(rb_buf *b, size_t n)
{
    if (rbb_grow(b, n) != 0) return -1;
    memset(b->d + b->len, 0, n);
    b->len += n;
    return 0;
}

static int rbb_u8(rb_buf *b, uint8_t v) { return rbb_put(b, &v, 1); }
static int rbb_u16be(rb_buf *b, uint16_t v) { uint8_t t[2]; rb_w16be(t, v); return rbb_put(b, t, 2); }
static int rbb_u32be(rb_buf *b, uint32_t v) { uint8_t t[4]; rb_w32be(t, v); return rbb_put(b, t, 4); }
static int rbb_u16le(rb_buf *b, uint16_t v) { uint8_t t[2]; rb_w16le(t, v); return rbb_put(b, t, 2); }
static int rbb_u32le(rb_buf *b, uint32_t v) { uint8_t t[4]; rb_w32le(t, v); return rbb_put(b, t, 4); }

/* Decode next UTF-8 codepoint into BMP UTF-16 code unit (safe fallback to '?'). */
static uint32_t rb_next_utf8(const char **sp)
{
    const uint8_t *s = (const uint8_t *)(*sp);
    if (*s == 0) return 0;
    if (s[0] < 0x80) { *sp += 1; return s[0]; }
    if ((s[0] & 0xE0) == 0xC0 && (s[1] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
        *sp += 2;
        return cp;
    }
    if ((s[0] & 0xF0) == 0xE0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        *sp += 3;
        return cp;
    }
    if ((s[0] & 0xF8) == 0xF0 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        uint32_t cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
                      ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        *sp += 4;
        return cp;
    }
    *sp += 1;
    return '?';
}

static int rb_atomic_write(const char *path, const uint8_t *data, size_t len)
{
    char tmp[1024];
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    if (n <= 0 || (size_t)n >= sizeof(tmp)) return -1;
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return -1;
    size_t w = fwrite(data, 1, len, fp);
    int fl = fflush(fp);
    int cl = fclose(fp);
    if (w != len || fl != 0 || cl != 0) {
        unlink(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

/* ---------------- ANLZ section builders (.DAT / .EXT / .2EX) ---------------- */

static int anlz_add_ppth(rb_buf *b, const char *rb_path)
{
    rb_buf str = {0};
    const char *p = rb_path ? rb_path : "";
    while (*p) {
        uint32_t cp = rb_next_utf8(&p);
        if (cp <= 0xFFFF) {
            rbb_u16be(&str, (uint16_t)cp);
        } else {
            cp -= 0x10000;
            rbb_u16be(&str, (uint16_t)(0xD800 | (cp >> 10)));
            rbb_u16be(&str, (uint16_t)(0xDC00 | (cp & 0x3FF)));
        }
    }
    rbb_u16be(&str, 0); /* NUL terminator */
    /* Rekordbox aligns PPTH length to 4 bytes */
    while ((str.len & 3) != 0) rbb_u8(&str, 0);

    uint32_t hdr_len = 16;
    uint32_t tot_len = hdr_len + (uint32_t)str.len;
    rbb_put(b, "PPTH", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, tot_len);
    rbb_u32be(b, (uint32_t)str.len);
    int rc = rbb_put(b, str.d, str.len);
    rbb_free(&str);
    return rc;
}

static int anlz_add_pvbr(rb_buf *b, const audio_info *ai)
{
    uint32_t hdr_len = 16;
    uint32_t tot_len = 16 + 100 * 4 + 4;
    rbb_put(b, "PVBR", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, tot_len);
    rbb_u32be(b, 0);
    for (int i = 0; i < 100; i++) rbb_u32be(b, ai->has_vbr ? ai->vbr_pos[i] : 0);
    return rbb_u32be(b, 0);
}

static int anlz_add_pqtz(rb_buf *b, const audio_info *ai)
{
    double bpm = (ai->bpm >= 40.0 && ai->bpm <= 250.0) ? ai->bpm : 120.0;
    uint16_t bpm100 = (uint16_t)(bpm * 100.0 + 0.5);
    double beat_ms = 60000.0 / bpm;
    double first_ms = (double)ai->first_beat_ms;
    /* Apply LAME/iTunes start-offset delay compensation (EngineX OS #318) */
    if (ai->encoder_delay_ms > 0 && ai->encoder_delay_ms < 200) {
        first_ms += (double)ai->encoder_delay_ms;
    }
    while (first_ms >= beat_ms) first_ms -= beat_ms;
    uint32_t dur = ai->duration_ms ? ai->duration_ms : 1000;
    uint32_t max_beats = (uint32_t)((double)dur / beat_ms) + 1;
    if (max_beats > 20000) max_beats = 20000;
    if (max_beats == 0) max_beats = 1;

    uint32_t hdr_len = 24;
    uint32_t tot_len = hdr_len + max_beats * 8;
    rbb_put(b, "PQTZ", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, tot_len);
    rbb_u32be(b, 0);          /* unknown1 */
    rbb_u32be(b, 0x00800000); /* unknown2 (standard Rekordbox value) */
    rbb_u32be(b, max_beats);
    for (uint32_t i = 0; i < max_beats; i++) {
        uint8_t beat_num = (uint8_t)((i % 4) + 1);
        uint32_t t_ms = (uint32_t)(first_ms + (double)i * beat_ms + 0.5);
        rbb_u8(b, beat_num);
        rbb_u8(b, 0);
        rbb_u16be(b, bpm100);
        rbb_u32be(b, t_ms);
    }
    return 0;
}

static int anlz_add_pcob(rb_buf *b, int is_hot_list, const eng_cue *cues, int ncues)
{
    /* Collect matching entries */
    int idx[32];
    int cnt = 0;
    for (int i = 0; i < ncues && cnt < 32; i++) {
        if (is_hot_list && cues[i].is_hot) idx[cnt++] = i;
        else if (!is_hot_list && !cues[i].is_hot) idx[cnt++] = i;
    }
    uint32_t hdr_len = 24;
    uint32_t body_len = (uint32_t)cnt * 56;
    rbb_put(b, "PCOB", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, hdr_len + body_len);
    rbb_u32be(b, is_hot_list ? 1 : 0);
    rbb_u16be(b, (uint16_t)cnt);
    rbb_u16be(b, 0);
    rbb_u32be(b, (uint32_t)(is_hot_list ? cnt : 0)); /* memory_count / hot cue count */
    for (int k = 0; k < cnt; k++) {
        const eng_cue *c = &cues[idx[k]];
        rbb_put(b, "PCPT", 4);
        rbb_u32be(b, 28);
        rbb_u32be(b, 56);
        rbb_u32be(b, (uint32_t)(c->is_hot ? (c->slot + 1) : 0));
        rbb_u32be(b, 4); /* status: active */
        rbb_u32be(b, 0x00100000);
        rbb_u16be(b, 0); /* order_first */
        rbb_u16be(b, 0); /* order_last */
        rbb_u8(b, (uint8_t)(c->end_ms > c->ms ? 2 : 1)); /* type: 1=cue, 2=loop */
        rbb_u8(b, 0);
        rbb_u16be(b, 0x03E8);
        rbb_u32be(b, c->ms);
        rbb_u32be(b, c->end_ms > c->ms ? c->end_ms : 0xFFFFFFFFu);
        rbb_zeros(b, 16);
    }
    return 0;
}

static int anlz_add_pco2(rb_buf *b, int is_hot_list, const eng_cue *cues, int ncues)
{
    int idx[32];
    int cnt = 0;
    for (int i = 0; i < ncues && cnt < 32; i++) {
        if (is_hot_list && cues[i].is_hot) idx[cnt++] = i;
        else if (!is_hot_list && !cues[i].is_hot) idx[cnt++] = i;
    }
    rb_buf entries = {0};
    for (int k = 0; k < cnt; k++) {
        const eng_cue *c = &cues[idx[k]];
        rb_buf cstr = {0};
        const char *p = c->name;
        while (*p) {
            uint32_t cp = rb_next_utf8(&p);
            if (cp <= 0xFFFF) rbb_u16be(&cstr, (uint16_t)cp);
        }
        rbb_u16be(&cstr, 0);
        while ((cstr.len & 3) != 0) rbb_u8(&cstr, 0);

        uint32_t ehdr = 24;
        uint32_t etot = 48 + (uint32_t)cstr.len + 4;
        rbb_put(&entries, "PCP2", 4);
        rbb_u32be(&entries, ehdr);
        rbb_u32be(&entries, etot);
        rbb_u32be(&entries, (uint32_t)(c->is_hot ? (c->slot + 1) : 0));
        rbb_u8(&entries, (uint8_t)(c->end_ms > c->ms ? 2 : 1));
        rbb_u8(&entries, 0);
        rbb_u16be(&entries, 0x03E8);
        rbb_u32be(&entries, c->ms);
        rbb_u32be(&entries, c->end_ms > c->ms ? c->end_ms : 0xFFFFFFFFu);
        rbb_u8(&entries, 0);
        rbb_u8(&entries, 0); /* color_id */
        rbb_u16be(&entries, 0);
        rbb_zeros(&entries, 12);
        rbb_u32be(&entries, (uint32_t)cstr.len);
        rbb_put(&entries, cstr.d, cstr.len);
        rbb_u8(&entries, 0);
        rbb_u8(&entries, c->r);
        rbb_u8(&entries, c->g);
        rbb_u8(&entries, c->b);
        rbb_free(&cstr);
    }
    uint32_t hdr_len = 24;
    rbb_put(b, "PCO2", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, hdr_len + (uint32_t)entries.len);
    rbb_u32be(b, is_hot_list ? 1 : 0);
    rbb_u16be(b, (uint16_t)cnt);
    rbb_u16be(b, 0);
    rbb_u32be(b, 0);
    int rc = rbb_put(b, entries.d, entries.len);
    rbb_free(&entries);
    return rc;
}

/* Sample window helper for overview waveforms (PWAV=400, PWV2=100, PWV4=1200, PWV6=1200) */
static wf_entry wf_window_peak(const audio_info *ai, size_t col, size_t total_cols)
{
    wf_entry out = {0, 0, 0};
    if (!ai->wf || ai->wf_len == 0 || total_cols == 0) return out;
    size_t i0 = (col * ai->wf_len) / total_cols;
    size_t i1 = ((col + 1) * ai->wf_len) / total_cols;
    if (i1 <= i0) i1 = i0 + 1;
    if (i1 > ai->wf_len) i1 = ai->wf_len;
    for (size_t i = i0; i < i1; i++) {
        if (ai->wf[i].low > out.low) out.low = ai->wf[i].low;
        if (ai->wf[i].mid > out.mid) out.mid = ai->wf[i].mid;
        if (ai->wf[i].high > out.high) out.high = ai->wf[i].high;
    }
    return out;
}

static inline uint8_t wf_combined_height(wf_entry w)
{
    uint32_t h = w.low;
    if (w.mid > h) h = w.mid;
    if (w.high > h) h = w.high;
    if (h > 31) h = 31;
    return (uint8_t)h;
}

/* PWAV: 400-byte monochrome/blue overview */
static int anlz_add_pwav(rb_buf *b, const audio_info *ai)
{
    uint32_t hdr_len = 20;
    uint32_t data_len = 400;
    rbb_put(b, "PWAV", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, hdr_len + data_len);
    rbb_u32be(b, data_len);
    rbb_u32be(b, 0x00100000);
    for (size_t i = 0; i < 400; i++) {
        wf_entry w = wf_window_peak(ai, i, 400);
        uint8_t h = wf_combined_height(w);
        uint8_t white = (uint8_t)(w.high > 16 ? 5 : (w.mid > 18 ? 3 : 1));
        rbb_u8(b, (uint8_t)((white << 5) | h));
    }
    return 0;
}

/* PWV2: 100-byte tiny overview */
static int anlz_add_pwv2(rb_buf *b, const audio_info *ai)
{
    uint32_t hdr_len = 20;
    uint32_t data_len = 100;
    rbb_put(b, "PWV2", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, hdr_len + data_len);
    rbb_u32be(b, data_len);
    rbb_u32be(b, 0x00100000);
    for (size_t i = 0; i < 100; i++) {
        wf_entry w = wf_window_peak(ai, i, 100);
        uint8_t h = (uint8_t)(wf_combined_height(w) >> 1);
        if (h > 15) h = 15;
        rbb_u8(b, h);
    }
    return 0;
}

/* PWV3: 1B/entry scrolling blue/mono detail @ 150 Hz */
static int anlz_add_pwv3(rb_buf *b, const audio_info *ai)
{
    uint32_t n = (uint32_t)ai->wf_len;
    uint32_t hdr_len = 24;
    rbb_put(b, "PWV3", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, hdr_len + n);
    rbb_u32be(b, 1); /* bytes per entry */
    rbb_u32be(b, n);
    rbb_u32be(b, 0x00960000); /* standard Pioneer marker (150 Hz) */
    for (uint32_t i = 0; i < n; i++) {
        wf_entry w = ai->wf[i];
        uint8_t h = wf_combined_height(w);
        /* Top 3 bits = whiteness (0..7), low 5 bits = height (0..31) */
        uint8_t wh = (uint8_t)((w.high * 5 + w.mid * 2) / 31);
        if (wh > 7) wh = 7;
        rbb_u8(b, (uint8_t)((wh << 5) | h));
    }
    return 0;
}

/* PWV4: 1200x6B color overview (NXS2 / XDJ-XZ / XDJ-RX3 RGB preview!) */
static int anlz_add_pwv4(rb_buf *b, const audio_info *ai)
{
    uint32_t n = 1200;
    uint32_t hdr_len = 24;
    uint32_t data_len = n * 6;
    rbb_put(b, "PWV4", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, hdr_len + data_len);
    rbb_u32be(b, 6); /* bytes per entry */
    rbb_u32be(b, n);
    rbb_u32be(b, 0x00100000);
    for (size_t i = 0; i < n; i++) {
        wf_entry w = wf_window_peak(ai, i, n);
        uint8_t bh = wf_combined_height(w);
        uint8_t fh = (uint8_t)((w.low + w.mid + w.high) / 3);
        /* Standard Pioneer RGB color preview (bytes: unk, unk, back_h, front_h, R/G/B weights) */
        uint8_t r = (uint8_t)((w.low * 127) / 31);
        uint8_t g = (uint8_t)((w.mid * 127) / 31);
        uint8_t bl = (uint8_t)((w.high * 127) / 31);
        rbb_u8(b, 0);
        rbb_u8(b, r);
        rbb_u8(b, bh);
        rbb_u8(b, fh);
        rbb_u8(b, g);
        rbb_u8(b, bl);
    }
    return 0;
}

/* PWV5: 2B/entry RGB color BIG scrolling detail @ 150 Hz (XDJ-XZ & XDJ-RX3!) */
static int anlz_add_pwv5(rb_buf *b, const audio_info *ai)
{
    uint32_t n = (uint32_t)ai->wf_len;
    uint32_t hdr_len = 24;
    uint32_t data_len = n * 2;
    rbb_put(b, "PWV5", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, hdr_len + data_len);
    rbb_u32be(b, 2); /* bytes per entry */
    rbb_u32be(b, n);
    rbb_u32be(b, 0x00960000);
    for (uint32_t i = 0; i < n; i++) {
        wf_entry w = ai->wf[i];
        /* Rekordbox PWV5 16-bit BE: R(3 bits) | G(3 bits) | B(3 bits) | H(5 bits) | 00 */
        uint16_t r = (uint16_t)((w.low * 7u) / 31u);
        uint16_t g = (uint16_t)((w.mid * 7u) / 31u);
        uint16_t bl = (uint16_t)((w.high * 7u) / 31u);
        uint16_t h = wf_combined_height(w);
        uint16_t packed = (uint16_t)(((r & 7u) << 13) | ((g & 7u) << 10) |
                                     ((bl & 7u) << 7) | ((h & 31u) << 2));
        rbb_u16be(b, packed);
    }
    return 0;
}

/* PWV6: 1200x3B 3-Band preview (XDJ-RX3 / CDJ-3000!) */
static int anlz_add_pwv6(rb_buf *b, const audio_info *ai)
{
    uint32_t n = 1200;
    uint32_t hdr_len = 20;
    uint32_t data_len = n * 3;
    rbb_put(b, "PWV6", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, hdr_len + data_len);
    rbb_u32be(b, 3);
    rbb_u32be(b, n);
    /* Byte order in Rekordbox PWV6/PWV7: mid, high, low */
    for (size_t i = 0; i < n; i++) {
        wf_entry w = wf_window_peak(ai, i, n);
        rbb_u8(b, w.mid);
        rbb_u8(b, w.high);
        rbb_u8(b, w.low);
    }
    return 0;
}

/* PWV7: 3B/entry 3-Band BIG scrolling detail @ 150 Hz (XDJ-RX3 / CDJ-3000!) */
static int anlz_add_pwv7(rb_buf *b, const audio_info *ai)
{
    uint32_t n = (uint32_t)ai->wf_len;
    uint32_t hdr_len = 24;
    uint32_t data_len = n * 3;
    rbb_put(b, "PWV7", 4);
    rbb_u32be(b, hdr_len);
    rbb_u32be(b, hdr_len + data_len);
    rbb_u32be(b, 3);
    rbb_u32be(b, n);
    rbb_u32be(b, 0x00960000);
    /* Byte order in Rekordbox PWV7: mid, high, low (0..31) */
    for (uint32_t i = 0; i < n; i++) {
        wf_entry w = ai->wf[i];
        rbb_u8(b, w.mid);
        rbb_u8(b, w.high);
        rbb_u8(b, w.low);
    }
    return 0;
}

static int anlz_finish_and_write(const char *path, rb_buf *body)
{
    rb_buf file = {0};
    uint32_t hdr_len = 28;
    uint32_t tot_len = hdr_len + (uint32_t)body->len;
    rbb_put(&file, "PMAI", 4);
    rbb_u32be(&file, hdr_len);
    rbb_u32be(&file, tot_len);
    rbb_zeros(&file, 16);
    int rc = rbb_put(&file, body->d, body->len);
    if (rc == 0) rc = rb_atomic_write(path, file.d, file.len);
    rbb_free(&file);
    return rc;
}

static int rb_write_anlz_set(const char *anlz_dir, const char *rb_path,
                             const audio_info *ai, const eng_cue *cues, int ncues)
{
    char p[1024];
    rb_buf body = {0};

    /* 1) ANLZ0000.DAT (XDJ-RX3 + XDJ-XZ base: PPTH, PVBR, PQTZ, PCOB, PWAV, PWV2) */
    anlz_add_ppth(&body, rb_path);
    if (ai->file_type == 0x0001) anlz_add_pvbr(&body, ai);
    anlz_add_pqtz(&body, ai);
    anlz_add_pcob(&body, 1, cues, ncues); /* Hot cues */
    anlz_add_pcob(&body, 0, cues, ncues); /* Memory cues / loops */
    anlz_add_pwav(&body, ai);
    anlz_add_pwv2(&body, ai);
    snprintf(p, sizeof(p), "%s/ANLZ0000.DAT", anlz_dir);
    int rc = anlz_finish_and_write(p, &body);
    rbb_free(&body);
    if (rc != 0) return -1;

    /* 2) ANLZ0000.EXT (XDJ-XZ & XDJ-RX3 color waveforms: PWV3, PWV4, PWV5, PCO2) */
    anlz_add_ppth(&body, rb_path);
    anlz_add_pwv3(&body, ai);
    anlz_add_pwv4(&body, ai);
    anlz_add_pwv5(&body, ai);
    anlz_add_pco2(&body, 1, cues, ncues);
    anlz_add_pco2(&body, 0, cues, ncues);
    snprintf(p, sizeof(p), "%s/ANLZ0000.EXT", anlz_dir);
    rc = anlz_finish_and_write(p, &body);
    rbb_free(&body);
    if (rc != 0) return -1;

    /* 3) ANLZ0000.2EX (XDJ-RX3 3-band waveforms: PWV6, PWV7) */
    anlz_add_ppth(&body, rb_path);
    anlz_add_pwv6(&body, ai);
    anlz_add_pwv7(&body, ai);
    snprintf(p, sizeof(p), "%s/ANLZ0000.2EX", anlz_dir);
    rc = anlz_finish_and_write(p, &body);
    rbb_free(&body);
    return rc;
}

/* ---------------- DeviceSQL export.pdb builder (20 tables) ---------------- */

#define PDB_PAGE_SIZE 4096
#define PDB_NUM_TABLES 20

typedef struct {
    uint32_t id;
    uint32_t artist_id;
    uint32_t album_id;
    uint32_t genre_id;
    uint32_t key_id;
    uint32_t sample_rate;
    uint32_t file_size;
    uint32_t bitrate;
    uint32_t tempo; /* bpm * 100 */
    uint16_t year;
    uint16_t depth;
    uint16_t duration_s;
    uint16_t file_type;
    char title[192];
    char artist[192];
    char album[192];
    char genre[64];
    char key_name[24];
    char filename[192];
    char file_path[384];
    char anlz_path[128]; /* e.g. /PIONEER/USBANLZ/P001/00000001/ANLZ0000.DAT */
} pdb_track_rec;

typedef struct {
    uint32_t id;
    char name[128];
} pdb_named_rec;

typedef struct {
    uint32_t id;
    uint32_t parent_id;
    uint32_t sort_order;
    uint32_t is_folder;
    char name[128];
} pdb_playlist_rec;

typedef struct {
    uint32_t playlist_id;
    uint32_t track_id;
    uint32_t entry_index;
} pdb_pl_entry_rec;

typedef struct {
    uint8_t *pages;
    uint32_t num_pages;
    uint32_t cap_pages;
} pdb_writer;

static int pdb_alloc_page(pdb_writer *w, uint32_t *out_idx)
{
    if (w->num_pages >= w->cap_pages) {
        uint32_t nc = w->cap_pages ? w->cap_pages * 2 : 64;
        uint8_t *p = (uint8_t *)realloc(w->pages, (size_t)nc * PDB_PAGE_SIZE);
        if (!p) return -1;
        w->pages = p;
        w->cap_pages = nc;
    }
    uint32_t idx = w->num_pages++;
    memset(w->pages + (size_t)idx * PDB_PAGE_SIZE, 0, PDB_PAGE_SIZE);
    *out_idx = idx;
    return 0;
}

static void pdb_init_data_page(uint8_t *pg, uint32_t idx, uint32_t table_type, uint8_t flags)
{
    memset(pg, 0, PDB_PAGE_SIZE);
    rb_w32le(pg + 0x00, 0);
    rb_w32le(pg + 0x04, idx);
    rb_w32le(pg + 0x08, table_type);
    rb_w32le(pg + 0x0C, 0x3FFFFFFFu); /* next_page = none */
    rb_w32le(pg + 0x10, 1);           /* transaction */
    rb_w32le(pg + 0x14, 0);
    pg[0x1B] = flags;
}

static void pdb_finalize_page(uint8_t *pg, uint32_t nrows, const uint16_t *row_offs, uint16_t heap_used)
{
    uint32_t groups = (nrows + 15) / 16;
    uint32_t row_area = groups * 36;
    uint16_t free_sz = (uint16_t)((PDB_PAGE_SIZE - 0x28) - row_area - heap_used);
    uint32_t packed_rows = (nrows & 0x1FFFu) | ((nrows & 0x7FFu) << 13);
    pg[0x18] = (uint8_t)(packed_rows & 0xFFu);
    pg[0x19] = (uint8_t)((packed_rows >> 8) & 0xFFu);
    pg[0x1A] = (uint8_t)((packed_rows >> 16) & 0xFFu);
    rb_w16le(pg + 0x1C, free_sz);
    rb_w16le(pg + 0x1E, heap_used);
    rb_w16le(pg + 0x20, (uint16_t)nrows);
    rb_w16le(pg + 0x22, 0);

    for (uint32_t g = 0; g < groups; g++) {
        uint8_t *gend = pg + PDB_PAGE_SIZE - g * 36;
        uint16_t present = 0;
        for (uint32_t slot = 0; slot < 16; slot++) {
            uint32_t r = g * 16 + slot;
            if (r < nrows) {
                rb_w16le(gend - 2 - slot * 2, row_offs[r]);
                present |= (uint16_t)(1u << slot);
            }
        }
        rb_w16le(gend - 34, present);
        rb_w16le(gend - 36, 0);
    }
}

/* Append a DeviceSQL string (short ASCII when possible, UTF-16LE for Unicode). */
static int rbb_dsql_str(rb_buf *b, const char *s)
{
    if (!s) s = "";
    int pure_ascii = 1;
    size_t len = strlen(s);
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char)s[i] >= 0x80 || (unsigned char)s[i] < 0x20) {
            pure_ascii = 0;
            break;
        }
    }
    if (pure_ascii && len <= 126) {
        rbb_u8(b, (uint8_t)(((len + 1) << 1) | 1));
        if (len > 0) rbb_put(b, s, len);
        return 0;
    }
    if (pure_ascii) {
        rbb_u8(b, 0x40);
        rbb_u16le(b, (uint16_t)(len + 4));
        rbb_u8(b, 0);
        rbb_put(b, s, len);
        return 0;
    }
    /* Long UTF-16LE (supports Polish/accented characters natively on RX3/XZ!) */
    rb_buf u16 = {0};
    const char *p = s;
    while (*p && u16.len < 400) {
        uint32_t cp = rb_next_utf8(&p);
        if (cp <= 0xFFFF) rbb_u16le(&u16, (uint16_t)cp);
    }
    rbb_u8(b, 0x90);
    rbb_u16le(b, (uint16_t)(u16.len + 4));
    rbb_u8(b, 0);
    int rc = rbb_put(b, u16.d, u16.len);
    rbb_free(&u16);
    return rc;
}

/* Generic table emitter: packs encoded rows into linked 4096B data pages. */
static int pdb_emit_table(pdb_writer *w, uint32_t table_type,
                          rb_buf *rows, uint32_t nrows,
                          uint32_t *out_first, uint32_t *out_last, uint32_t *out_empty)
{
    uint32_t first = 0, prev = 0, cur = 0;
    if (nrows == 0) {
        if (pdb_alloc_page(w, &cur) != 0) return -1;
        pdb_init_data_page(w->pages + (size_t)cur * PDB_PAGE_SIZE, cur, table_type, 0x64);
        *out_first = cur; *out_last = cur; *out_empty = cur;
        return 0;
    }

    uint16_t row_offs[128];
    uint32_t page_rows = 0;
    uint16_t heap_used = 0;

    if (pdb_alloc_page(w, &cur) != 0) return -1;
    pdb_init_data_page(w->pages + (size_t)cur * PDB_PAGE_SIZE, cur, table_type, 0x24);
    first = cur;

    for (uint32_t i = 0; i < nrows; i++) {
        size_t rlen = (rows[i].len + 3u) & ~3u; /* 4-byte align row size */
        uint32_t next_groups = (page_rows + 1 + 15) / 16;
        size_t avail = (PDB_PAGE_SIZE - 0x28) - next_groups * 36;
        if (page_rows > 0 && (page_rows >= 120 || (size_t)heap_used + rlen > avail)) {
            uint8_t *pg = w->pages + (size_t)cur * PDB_PAGE_SIZE;
            pdb_finalize_page(pg, page_rows, row_offs, heap_used);
            prev = cur;
            if (pdb_alloc_page(w, &cur) != 0) return -1;
            pdb_init_data_page(w->pages + (size_t)cur * PDB_PAGE_SIZE, cur, table_type, 0x24);
            rb_w32le(w->pages + (size_t)prev * PDB_PAGE_SIZE + 0x0C, cur);
            page_rows = 0;
            heap_used = 0;
        }
        uint8_t *pg = w->pages + (size_t)cur * PDB_PAGE_SIZE;
        row_offs[page_rows] = heap_used;
        memcpy(pg + 0x28 + heap_used, rows[i].d, rows[i].len);
        heap_used = (uint16_t)(heap_used + rlen);
        page_rows++;
    }
    pdb_finalize_page(w->pages + (size_t)cur * PDB_PAGE_SIZE, page_rows, row_offs, heap_used);

    uint32_t empty = 0;
    if (pdb_alloc_page(w, &empty) != 0) return -1;
    pdb_init_data_page(w->pages + (size_t)empty * PDB_PAGE_SIZE, empty, table_type, 0x64);
    rb_w32le(w->pages + (size_t)cur * PDB_PAGE_SIZE + 0x0C, empty);

    *out_first = first;
    *out_last = cur;
    *out_empty = empty;
    return 0;
}

static void encode_track_row(rb_buf *r, const pdb_track_rec *t, uint32_t row_idx)
{
    /* Fixed 94 bytes (0x00..0x5D) + 21 x u16 string offsets (0x5E..0x87) = 0x88 (136) bytes */
    rbb_zeros(r, 0x88);
    uint8_t *h = r->d;
    rb_w16le(h + 0x00, 0x0024);
    rb_w16le(h + 0x02, (uint16_t)(row_idx * 0x20));
    rb_w32le(h + 0x04, 0x000C0700u);
    rb_w32le(h + 0x08, t->sample_rate ? t->sample_rate : 44100);
    rb_w32le(h + 0x0C, 0); /* composer_id */
    rb_w32le(h + 0x10, t->file_size);
    rb_w32le(h + 0x14, 0);
    rb_w16le(h + 0x18, 0x4A18);
    rb_w16le(h + 0x1A, 0x0300);
    rb_w32le(h + 0x1C, 0); /* artwork_id */
    rb_w32le(h + 0x20, t->key_id);
    rb_w32le(h + 0x24, 0); /* original_artist_id */
    rb_w32le(h + 0x28, 0); /* label_id */
    rb_w32le(h + 0x2C, 0); /* remixer_id */
    rb_w32le(h + 0x30, t->bitrate ? t->bitrate : 320);
    rb_w32le(h + 0x34, t->id); /* track_number */
    rb_w32le(h + 0x38, t->tempo ? t->tempo : 12000);
    rb_w32le(h + 0x3C, t->genre_id);
    rb_w32le(h + 0x40, t->album_id);
    rb_w32le(h + 0x44, t->artist_id);
    rb_w32le(h + 0x48, t->id);
    rb_w16le(h + 0x4C, 0); /* disc_number */
    rb_w16le(h + 0x4E, 0); /* play_count */
    rb_w16le(h + 0x50, t->year);
    rb_w16le(h + 0x52, t->depth ? t->depth : 16);
    rb_w16le(h + 0x54, t->duration_s);
    rb_w16le(h + 0x56, 0x0029);
    h[0x58] = 0; /* color_id */
    h[0x59] = 0; /* rating */
    rb_w16le(h + 0x5A, t->file_type ? t->file_type : 0x0001);
    rb_w16le(h + 0x5C, 0x0003);

    const char *strs[21] = {
        "",            /* 0: isrc */
        "",            /* 1: texter */
        "",            /* 2: unknown_string_2 */
        "",            /* 3: unknown_string_3 */
        "",            /* 4: unknown_string_4 */
        "",            /* 5: message */
        "",            /* 6: kuvo_public */
        "ON",          /* 7: autoload_hot_cues */
        "",            /* 8: unknown_string_5 */
        "",            /* 9: unknown_string_6 */
        "2026-01-01",  /* 10: date_added */
        "",            /* 11: release_date */
        "",            /* 12: mix_name */
        "",            /* 13: unknown_string_7 */
        t->anlz_path,  /* 14: analyze_path */
        "2026-01-01",  /* 15: analyze_date */
        "",            /* 16: comment */
        t->title,      /* 17: title */
        "",            /* 18: unknown_string_8 */
        t->filename,   /* 19: filename */
        t->file_path,  /* 20: file_path */
    };
    uint16_t offs[21];
    for (int i = 0; i < 21; i++) {
        offs[i] = (uint16_t)r->len;
        rbb_dsql_str(r, strs[i]);
    }
    for (int i = 0; i < 21; i++) rb_w16le(r->d + 0x5E + i * 2, offs[i]);
}

static void encode_named_row(rb_buf *r, uint32_t id, const char *name, int table_type)
{
    if (table_type == 2) {
        /* Artist */
        rbb_u16le(r, 0x0060);
        rbb_u16le(r, 0);
        rbb_u32le(r, id);
        rbb_u8(r, 0x03);
        rbb_u8(r, 0x0A); /* ofs_name = 10 */
        rbb_dsql_str(r, name);
    } else if (table_type == 3) {
        /* Album */
        rbb_zeros(r, 22);
        rb_w16le(r->d + 0x00, 0x0080);
        rb_w32le(r->d + 0x0C, id);
        r->d[0x14] = 0x03;
        r->d[0x15] = 0x16; /* ofs_name = 22 */
        rbb_dsql_str(r, name);
    } else if (table_type == 6) {
        /* Color */
        rbb_zeros(r, 8);
        rb_w16le(r->d + 0x04, (uint16_t)id);
        rb_w16le(r->d + 0x06, (uint16_t)id);
        rbb_dsql_str(r, name);
    } else {
        /* Genre (1), Label (4), Key (5) */
        rbb_u32le(r, id);
        rbb_dsql_str(r, name);
    }
}

static void encode_playlist_row(rb_buf *r, const pdb_playlist_rec *pl)
{
    rbb_u32le(r, pl->parent_id);
    rbb_u32le(r, 0);
    rbb_u32le(r, pl->sort_order);
    rbb_u32le(r, pl->id);
    rbb_u32le(r, pl->is_folder ? 4u : 0u);
    rbb_dsql_str(r, pl->name);
}

static void encode_pl_entry_row(rb_buf *r, const pdb_pl_entry_rec *pe)
{
    rbb_u32le(r, pe->entry_index);
    rbb_u32le(r, pe->track_id);
    rbb_u32le(r, pe->playlist_id);
}

static void encode_column_row(rb_buf *r, uint16_t id, uint16_t col_id, const char *name)
{
    rbb_u16le(r, id);
    rbb_u16le(r, col_id);
    /* Rekordbox encodes column name with UTF-16LE + leading 0xFA prefix */
    rbb_u8(r, 0x90);
    rb_buf u16 = {0};
    rbb_u16le(&u16, 0xFFFA);
    const char *p = name;
    while (*p) {
        uint32_t cp = rb_next_utf8(&p);
        if (cp <= 0xFFFF) rbb_u16le(&u16, (uint16_t)cp);
    }
    rbb_u16le(&u16, 0xFFFB);
    rbb_u16le(r, (uint16_t)(u16.len + 4));
    rbb_u8(r, 0);
    rbb_put(r, u16.d, u16.len);
    rbb_free(&u16);
}

static int __attribute__((unused)) rb_write_export_pdb(const char *pdb_path,
                               const pdb_track_rec *tracks, uint32_t ntracks,
                               const pdb_named_rec *genres, uint32_t ngenres,
                               const pdb_named_rec *artists, uint32_t nartists,
                               const pdb_named_rec *albums, uint32_t nalbums,
                               const pdb_named_rec *keys, uint32_t nkeys,
                               const pdb_playlist_rec *playlists, uint32_t nplaylists,
                               const pdb_pl_entry_rec *pl_entries, uint32_t npl_entries)
{
    pdb_writer w;
    memset(&w, 0, sizeof(w));
    uint32_t hdr_page = 0;
    if (pdb_alloc_page(&w, &hdr_page) != 0) return -1;

    uint32_t first[PDB_NUM_TABLES], last[PDB_NUM_TABLES], empty[PDB_NUM_TABLES];
    memset(first, 0, sizeof(first));
    memset(last, 0, sizeof(last));
    memset(empty, 0, sizeof(empty));

    /* Emit every table 0..19 */
    for (uint32_t t = 0; t < PDB_NUM_TABLES; t++) {
        rb_buf *rows = NULL;
        uint32_t nrows = 0;

        if (t == 0 && ntracks > 0) {
            rows = (rb_buf *)calloc(ntracks, sizeof(rb_buf));
            if (!rows) { free(w.pages); return -1; }
            nrows = ntracks;
            for (uint32_t i = 0; i < ntracks; i++) encode_track_row(&rows[i], &tracks[i], i);
        } else if (t == 1 && ngenres > 0) {
            rows = (rb_buf *)calloc(ngenres, sizeof(rb_buf));
            nrows = ngenres;
            for (uint32_t i = 0; i < ngenres; i++) encode_named_row(&rows[i], genres[i].id, genres[i].name, 1);
        } else if (t == 2 && nartists > 0) {
            rows = (rb_buf *)calloc(nartists, sizeof(rb_buf));
            nrows = nartists;
            for (uint32_t i = 0; i < nartists; i++) encode_named_row(&rows[i], artists[i].id, artists[i].name, 2);
        } else if (t == 3 && nalbums > 0) {
            rows = (rb_buf *)calloc(nalbums, sizeof(rb_buf));
            nrows = nalbums;
            for (uint32_t i = 0; i < nalbums; i++) encode_named_row(&rows[i], albums[i].id, albums[i].name, 3);
        } else if (t == 5 && nkeys > 0) {
            rows = (rb_buf *)calloc(nkeys, sizeof(rb_buf));
            nrows = nkeys;
            for (uint32_t i = 0; i < nkeys; i++) encode_named_row(&rows[i], keys[i].id, keys[i].name, 5);
        } else if (t == 6) {
            static const char *cols[8] = {"Pink","Red","Orange","Yellow","Green","Aqua","Blue","Purple"};
            rows = (rb_buf *)calloc(8, sizeof(rb_buf));
            nrows = 8;
            for (uint32_t i = 0; i < 8; i++) encode_named_row(&rows[i], i + 1, cols[i], 6);
        } else if (t == 7 && nplaylists > 0) {
            rows = (rb_buf *)calloc(nplaylists, sizeof(rb_buf));
            nrows = nplaylists;
            for (uint32_t i = 0; i < nplaylists; i++) encode_playlist_row(&rows[i], &playlists[i]);
        } else if (t == 8 && npl_entries > 0) {
            rows = (rb_buf *)calloc(npl_entries, sizeof(rb_buf));
            nrows = npl_entries;
            for (uint32_t i = 0; i < npl_entries; i++) encode_pl_entry_row(&rows[i], &pl_entries[i]);
        } else if (t == 16) {
            static const struct { uint16_t id, cid; const char *name; } bcols[] = {
                {1, 0x80, "GENRE"}, {2, 0x81, "ARTIST"}, {3, 0x82, "ALBUM"},
                {4, 0x83, "TRACK"}, {5, 0x85, "BPM"}, {6, 0x86, "RATING"},
                {7, 0x87, "YEAR"}, {8, 0x88, "REMIXER"}, {9, 0x89, "LABEL"},
                {10, 0x8A, "ORIGINAL ARTIST"}, {11, 0x8B, "KEY"}, {12, 0x8D, "BITRATE"},
                {13, 0x8E, "TIME"}, {14, 0x8F, "COMMENTS"}, {15, 0x90, "COLOR"},
                {16, 0x92, "PLAYLIST"}, {17, 0x93, "HISTORY"}, {18, 0x94, "FOLDER"}
            };
            nrows = (uint32_t)(sizeof(bcols) / sizeof(bcols[0]));
            rows = (rb_buf *)calloc(nrows, sizeof(rb_buf));
            for (uint32_t i = 0; i < nrows; i++) encode_column_row(&rows[i], bcols[i].id, bcols[i].cid, bcols[i].name);
        }

        int rc = pdb_emit_table(&w, t, rows, nrows, &first[t], &last[t], &empty[t]);
        if (rows) {
            for (uint32_t i = 0; i < nrows; i++) rbb_free(&rows[i]);
            free(rows);
        }
        if (rc != 0) { free(w.pages); return -1; }
    }

    /* Populate page 0 header */
    uint8_t *h0 = w.pages;
    rb_w32le(h0 + 0x00, 0);
    rb_w32le(h0 + 0x04, PDB_PAGE_SIZE);
    rb_w32le(h0 + 0x08, PDB_NUM_TABLES);
    rb_w32le(h0 + 0x0C, w.num_pages);
    rb_w32le(h0 + 0x10, 1); /* unknown */
    rb_w32le(h0 + 0x14, 1); /* sequence */
    rb_w32le(h0 + 0x18, 0); /* gap */
    for (uint32_t t = 0; t < PDB_NUM_TABLES; t++) {
        uint8_t *td = h0 + 0x1C + t * 16;
        rb_w32le(td + 0x00, t);
        rb_w32le(td + 0x04, empty[t]);
        rb_w32le(td + 0x08, first[t]);
        rb_w32le(td + 0x0C, last[t]);
    }

    int rc = rb_atomic_write(pdb_path, w.pages, (size_t)w.num_pages * PDB_PAGE_SIZE);
    free(w.pages);
    return rc;
}

/* ---------------- Streaming DeviceSQL export.pdb writer (<1 MB RAM) ---------------- */

typedef struct {
    FILE *fp;
    char tmp_path[1152];
    char final_path[1088];
    uint32_t num_pages;
    uint32_t first[PDB_NUM_TABLES];
    uint32_t last[PDB_NUM_TABLES];
    uint32_t empty[PDB_NUM_TABLES];
    /* active table state */
    uint32_t cur_table;
    uint32_t cur_page_idx;
    uint8_t pg[PDB_PAGE_SIZE];
    uint16_t row_offs[128];
    uint32_t page_rows;
    uint16_t heap_used;
    int table_open;
    int err;
} pdb_stream;

static int pdb_stream_write_page(pdb_stream *s, uint32_t page_idx, const uint8_t *buf)
{
    if (fseeko(s->fp, (off_t)page_idx * (off_t)PDB_PAGE_SIZE, SEEK_SET) != 0) return -1;
    if (fwrite(buf, 1, PDB_PAGE_SIZE, s->fp) != PDB_PAGE_SIZE) return -1;
    return 0;
}

static int pdb_stream_open(pdb_stream *s, const char *pdb_path)
{
    memset(s, 0, sizeof(*s));
    sq_copy_str(s->final_path, sizeof(s->final_path), pdb_path);
    snprintf(s->tmp_path, sizeof(s->tmp_path), "%s.tmp.%ld", pdb_path, (long)getpid());
    s->fp = fopen(s->tmp_path, "wb+");
    if (!s->fp) return -1;
    /* Reserve page 0 header */
    memset(s->pg, 0, PDB_PAGE_SIZE);
    if (fwrite(s->pg, 1, PDB_PAGE_SIZE, s->fp) != PDB_PAGE_SIZE) {
        fclose(s->fp); s->fp = NULL; unlink(s->tmp_path);
        return -1;
    }
    s->num_pages = 1;
    return 0;
}

static void pdb_stream_abort(pdb_stream *s)
{
    if (s->fp) { fclose(s->fp); s->fp = NULL; }
    if (s->tmp_path[0]) unlink(s->tmp_path);
}

static int pdb_stream_begin_table(pdb_stream *s, uint32_t table_type)
{
    if (s->err || table_type >= PDB_NUM_TABLES) return -1;
    s->cur_table = table_type;
    s->cur_page_idx = s->num_pages++;
    s->first[table_type] = s->cur_page_idx;
    s->last[table_type] = s->cur_page_idx;
    pdb_init_data_page(s->pg, s->cur_page_idx, table_type, 0x24);
    s->page_rows = 0;
    s->heap_used = 0;
    s->table_open = 1;
    return 0;
}

static int pdb_stream_put_row(pdb_stream *s, const uint8_t *row_data, size_t row_len)
{
    if (s->err || !s->table_open) return -1;
    size_t rlen = (row_len + 3u) & ~3u;
    if (rlen > PDB_PAGE_SIZE - 0x28 - 36) return -1;
    uint32_t next_groups = (s->page_rows + 1 + 15) / 16;
    size_t avail = (PDB_PAGE_SIZE - 0x28) - next_groups * 36;
    if (s->page_rows > 0 && (s->page_rows >= 120 || (size_t)s->heap_used + rlen > avail)) {
        uint32_t prev_idx = s->cur_page_idx;
        uint32_t next_idx = s->num_pages++;
        pdb_finalize_page(s->pg, s->page_rows, s->row_offs, s->heap_used);
        rb_w32le(s->pg + 0x0C, next_idx);
        if (pdb_stream_write_page(s, prev_idx, s->pg) != 0) { s->err = 1; return -1; }
        s->cur_page_idx = next_idx;
        s->last[s->cur_table] = next_idx;
        pdb_init_data_page(s->pg, next_idx, s->cur_table, 0x24);
        s->page_rows = 0;
        s->heap_used = 0;
    }
    s->row_offs[s->page_rows] = s->heap_used;
    memcpy(s->pg + 0x28 + s->heap_used, row_data, row_len);
    s->heap_used = (uint16_t)(s->heap_used + rlen);
    s->page_rows++;
    return 0;
}

static int pdb_stream_end_table(pdb_stream *s)
{
    if (s->err || !s->table_open) return -1;
    uint32_t t = s->cur_table;
    if (s->page_rows == 0) {
        /* Empty table: single empty sentinel page */
        pdb_init_data_page(s->pg, s->cur_page_idx, t, 0x64);
        if (pdb_stream_write_page(s, s->cur_page_idx, s->pg) != 0) { s->err = 1; return -1; }
        s->first[t] = s->cur_page_idx;
        s->last[t] = s->cur_page_idx;
        s->empty[t] = s->cur_page_idx;
    } else {
        uint32_t empty_idx = s->num_pages++;
        pdb_finalize_page(s->pg, s->page_rows, s->row_offs, s->heap_used);
        rb_w32le(s->pg + 0x0C, empty_idx);
        if (pdb_stream_write_page(s, s->cur_page_idx, s->pg) != 0) { s->err = 1; return -1; }
        s->last[t] = s->cur_page_idx;
        s->empty[t] = empty_idx;
        pdb_init_data_page(s->pg, empty_idx, t, 0x64);
        if (pdb_stream_write_page(s, empty_idx, s->pg) != 0) { s->err = 1; return -1; }
    }
    s->table_open = 0;
    return 0;
}

static int pdb_stream_finish(pdb_stream *s)
{
    if (s->err || !s->fp) { pdb_stream_abort(s); return -1; }
    memset(s->pg, 0, PDB_PAGE_SIZE);
    rb_w32le(s->pg + 0x00, 0);
    rb_w32le(s->pg + 0x04, PDB_PAGE_SIZE);
    rb_w32le(s->pg + 0x08, PDB_NUM_TABLES);
    rb_w32le(s->pg + 0x0C, s->num_pages);
    rb_w32le(s->pg + 0x10, 1);
    rb_w32le(s->pg + 0x14, 1);
    rb_w32le(s->pg + 0x18, 0);
    for (uint32_t t = 0; t < PDB_NUM_TABLES; t++) {
        uint8_t *td = s->pg + 0x1C + t * 16;
        rb_w32le(td + 0x00, t);
        rb_w32le(td + 0x04, s->empty[t]);
        rb_w32le(td + 0x08, s->first[t]);
        rb_w32le(td + 0x0C, s->last[t]);
    }
    if (pdb_stream_write_page(s, 0, s->pg) != 0 || fflush(s->fp) != 0) {
        pdb_stream_abort(s);
        return -1;
    }
    (void)fsync(fileno(s->fp));
    if (fclose(s->fp) != 0) { s->fp = NULL; unlink(s->tmp_path); return -1; }
    s->fp = NULL;
    if (rename(s->tmp_path, s->final_path) != 0) {
        unlink(s->tmp_path);
        return -1;
    }
    return 0;
}

/* ---------------- Read-only DeviceSQL export.pdb parser ---------------- */

static void dsql_append_utf8(char *out, size_t cap, size_t *pos, uint32_t cp)
{
    if (*pos + 4 >= cap) return;
    if (cp < 0x80) {
        out[(*pos)++] = (char)cp;
    } else if (cp < 0x800) {
        out[(*pos)++] = (char)(0xC0 | (cp >> 6));
        out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out[(*pos)++] = (char)(0xE0 | (cp >> 12));
        out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp <= 0x10FFFF) {
        out[(*pos)++] = (char)(0xF0 | (cp >> 18));
        out[(*pos)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[(*pos)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*pos)++] = (char)(0x80 | (cp & 0x3F));
    }
}

static void rb_read_dsql_str(const uint8_t *row, size_t row_len, size_t off, char *out, size_t cap)
{
    if (!cap) return;
    out[0] = 0;
    if (off >= row_len) return;
    uint8_t lead = row[off];
    if (lead & 1u) {
        size_t ln = (size_t)(lead >> 1);
        if (ln <= 1) return;
        size_t slen = ln - 1;
        if (off + 1 + slen > row_len) slen = row_len - (off + 1);
        if (slen >= cap) slen = cap - 1;
        memcpy(out, row + off + 1, slen);
        out[slen] = 0;
        return;
    }
    if (lead == 0x40 || lead == 0x90 || lead == 0x94) {
        if (off + 4 > row_len) return;
        uint16_t tot = rb_r16le(row + off + 1);
        if (tot <= 4) return;
        size_t blen = (size_t)(tot - 4);
        if (off + 4 + blen > row_len) blen = row_len - (off + 4);
        const uint8_t *src = row + off + 4;
        if (lead == 0x40) {
            if (blen >= cap) blen = cap - 1;
            memcpy(out, src, blen);
            out[blen] = 0;
        } else {
            size_t pos = 0;
            int is_be = (lead == 0x94);
            for (size_t i = 0; i + 1 < blen && pos + 4 < cap; i += 2) {
                uint16_t cu = is_be
                    ? (uint16_t)(((uint16_t)src[i] << 8) | src[i + 1])
                    : rb_r16le(src + i);
                if (cu == 0) break;
                if (cu >= 0xD800 && cu <= 0xDBFF && i + 3 < blen) {
                    uint16_t lo = is_be
                        ? (uint16_t)(((uint16_t)src[i + 2] << 8) | src[i + 3])
                        : rb_r16le(src + i + 2);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        uint32_t cp = 0x10000u + (((uint32_t)(cu - 0xD800u) << 10) | (uint32_t)(lo - 0xDC00u));
                        dsql_append_utf8(out, cap, &pos, cp);
                        i += 2;
                        continue;
                    }
                }
                if (cu >= 0xFFFA && cu <= 0xFFFB) continue;
                dsql_append_utf8(out, cap, &pos, cu);
            }
            out[pos] = 0;
        }
    }
}

typedef struct {
    pdb_track_rec *tracks;     uint32_t ntracks, cap_tracks;
    pdb_named_rec *genres;     uint32_t ngenres, cap_genres;
    pdb_named_rec *artists;    uint32_t nartists, cap_artists;
    pdb_named_rec *albums;     uint32_t nalbums, cap_albums;
    pdb_named_rec *keys;       uint32_t nkeys, cap_keys;
    pdb_playlist_rec *playlists; uint32_t nplaylists, cap_playlists;
    pdb_pl_entry_rec *pl_ents; uint32_t npl_ents, cap_pl_ents;
} pdb_parsed_db;

static void pdb_parsed_free(pdb_parsed_db *db)
{
    free(db->tracks); free(db->genres); free(db->artists);
    free(db->albums); free(db->keys); free(db->playlists); free(db->pl_ents);
    memset(db, 0, sizeof(*db));
}

static const char *pdb_lookup_named(const pdb_named_rec *arr, uint32_t n, uint32_t id)
{
    if (!id || !arr) return "";
    for (uint32_t i = 0; i < n; i++) {
        if (arr[i].id == id) return arr[i].name;
    }
    return "";
}

static int pdb_push_named(pdb_named_rec **arr, uint32_t *n, uint32_t *cap,
                          uint32_t max_n, uint32_t id, const char *name)
{
    if (!id || !name || !name[0] || *n >= max_n) return 0;
    if (*n >= *cap) {
        uint32_t nc = *cap ? (*cap * 2u) : 64u;
        if (nc > max_n) nc = max_n;
        pdb_named_rec *p = (pdb_named_rec *)realloc(*arr, (size_t)nc * sizeof(pdb_named_rec));
        if (!p) return -1;
        *arr = p; *cap = nc;
    }
    (*arr)[*n].id = id;
    sq_copy_str((*arr)[*n].name, sizeof((*arr)[*n].name), name);
    (*n)++;
    return 0;
}

typedef void (*pdb_row_fn)(const uint8_t *row, size_t row_len, void *ctx);

static void pdb_walk_table(const uint8_t *buf, size_t fsz, uint32_t npages,
                           uint32_t tidx, uint8_t *seen, pdb_row_fn cb, void *ctx)
{
    uint32_t ntables = rb_r32le(buf + 0x08);
    if (tidx >= ntables) return;
    const uint8_t *td = buf + 0x1C + (size_t)tidx * 16;
    uint32_t empty_cand = rb_r32le(td + 0x04);
    uint32_t cur = rb_r32le(td + 0x08);
    uint32_t last = rb_r32le(td + 0x0C);
    memset(seen, 0, npages);
    uint32_t guard = 0;
    while (cur != 0 && cur != empty_cand && cur < npages && guard++ < npages) {
        if (seen[cur]) break;
        seen[cur] = 1;
        size_t p_off = (size_t)cur * PDB_PAGE_SIZE;
        if (p_off + PDB_PAGE_SIZE > fsz) break;
        const uint8_t *pg = buf + p_off;
        uint32_t nxt = rb_r32le(pg + 0x0C);
        if ((pg[0x1B] & 0x40u) == 0) {
            uint32_t nr = pg[0x18] | ((uint32_t)(pg[0x19] & 0x1F) << 8);
            for (uint32_t ri = 0; ri < nr; ri++) {
                uint32_t gidx = ri / 16u;
                uint32_t slot = ri % 16u;
                size_t gbase = PDB_PAGE_SIZE - 36u * (size_t)(gidx + 1u);
                if (gbase < 0x28 || gbase + 36u > PDB_PAGE_SIZE) break;
                uint16_t flags = rb_r16le(pg + gbase + 2u);
                if (!(flags & (1u << slot))) continue;
                uint16_t roff = rb_r16le(pg + gbase + 34u - slot * 2u);
                if (0x28u + roff >= PDB_PAGE_SIZE) continue;
                const uint8_t *row = pg + 0x28u + roff;
                size_t rmax = PDB_PAGE_SIZE - (0x28u + roff);
                cb(row, rmax, ctx);
            }
        }
        if (cur == last) break;
        cur = nxt;
    }
}

typedef struct { pdb_parsed_db *db; uint32_t max_t, max_n, max_p, max_pe; int cur_table; } pdb_parse_ctx;

static void pdb_on_named_row(const uint8_t *row, size_t rlen, void *ctx)
{
    pdb_parse_ctx *c = (pdb_parse_ctx *)ctx;
    char nm[128] = {0};
    uint32_t id = 0;
    if (c->cur_table == 2) {
        if (rlen < 12) return;
        uint16_t st = rb_r16le(row);
        id = rb_r32le(row + 4);
        size_t ofs = (st == 0x64) ? (size_t)rb_r16le(row + 10) : (size_t)row[9];
        if (ofs < rlen) rb_read_dsql_str(row, rlen, ofs, nm, sizeof(nm));
        (void)pdb_push_named(&c->db->artists, &c->db->nartists, &c->db->cap_artists, c->max_n, id, nm);
    } else if (c->cur_table == 3) {
        if (rlen < 24) return;
        uint16_t st = rb_r16le(row);
        id = rb_r32le(row + 12);
        size_t ofs = (st == 0x84) ? (size_t)rb_r16le(row + 22) : (size_t)row[21];
        if (ofs < rlen) rb_read_dsql_str(row, rlen, ofs, nm, sizeof(nm));
        (void)pdb_push_named(&c->db->albums, &c->db->nalbums, &c->db->cap_albums, c->max_n, id, nm);
    } else if (c->cur_table == 1) {
        if (rlen < 5) return;
        id = rb_r32le(row);
        rb_read_dsql_str(row, rlen, 4, nm, sizeof(nm));
        (void)pdb_push_named(&c->db->genres, &c->db->ngenres, &c->db->cap_genres, c->max_n, id, nm);
    } else if (c->cur_table == 5) {
        if (rlen < 5) return;
        id = rb_r32le(row);
        rb_read_dsql_str(row, rlen, 4, nm, sizeof(nm));
        (void)pdb_push_named(&c->db->keys, &c->db->nkeys, &c->db->cap_keys, c->max_n, id, nm);
    }
}

static void pdb_on_track_row(const uint8_t *row, size_t rlen, void *ctx)
{
    pdb_parse_ctx *c = (pdb_parse_ctx *)ctx;
    pdb_parsed_db *db = c->db;
    if (rlen < 0x88 || db->ntracks >= c->max_t) return;
    if (db->ntracks >= db->cap_tracks) {
        uint32_t nc = db->cap_tracks ? db->cap_tracks * 2u : 128u;
        if (nc > c->max_t) nc = c->max_t;
        pdb_track_rec *p = (pdb_track_rec *)realloc(db->tracks, (size_t)nc * sizeof(pdb_track_rec));
        if (!p) return;
        db->tracks = p; db->cap_tracks = nc;
    }
    pdb_track_rec *t = &db->tracks[db->ntracks];
    memset(t, 0, sizeof(*t));
    t->sample_rate = rb_r32le(row + 0x08);
    t->file_size   = rb_r32le(row + 0x10);
    t->key_id      = rb_r32le(row + 0x20);
    t->bitrate     = rb_r32le(row + 0x30);
    t->tempo       = rb_r32le(row + 0x38);
    t->genre_id    = rb_r32le(row + 0x3C);
    t->album_id    = rb_r32le(row + 0x40);
    t->artist_id   = rb_r32le(row + 0x44);
    t->id          = rb_r32le(row + 0x48);
    t->year        = rb_r16le(row + 0x50);
    t->depth       = rb_r16le(row + 0x52);
    t->duration_s  = rb_r16le(row + 0x54);
    t->file_type   = rb_r16le(row + 0x5A);

    uint16_t o_anlz  = rb_r16le(row + 0x5E + 14 * 2);
    uint16_t o_title = rb_r16le(row + 0x5E + 17 * 2);
    uint16_t o_fname = rb_r16le(row + 0x5E + 19 * 2);
    uint16_t o_fpath = rb_r16le(row + 0x5E + 20 * 2);
    rb_read_dsql_str(row, rlen, o_anlz,  t->anlz_path, sizeof(t->anlz_path));
    rb_read_dsql_str(row, rlen, o_title, t->title,     sizeof(t->title));
    rb_read_dsql_str(row, rlen, o_fname, t->filename,  sizeof(t->filename));
    rb_read_dsql_str(row, rlen, o_fpath, t->file_path, sizeof(t->file_path));
    if (!t->file_path[0]) return;
    sq_copy_str(t->genre,    sizeof(t->genre),    pdb_lookup_named(db->genres,  db->ngenres,  t->genre_id));
    sq_copy_str(t->artist,   sizeof(t->artist),   pdb_lookup_named(db->artists, db->nartists, t->artist_id));
    sq_copy_str(t->album,    sizeof(t->album),    pdb_lookup_named(db->albums,  db->nalbums,  t->album_id));
    sq_copy_str(t->key_name, sizeof(t->key_name), pdb_lookup_named(db->keys,    db->nkeys,    t->key_id));
    db->ntracks++;
}

static void pdb_on_playlist_row(const uint8_t *row, size_t rlen, void *ctx)
{
    pdb_parse_ctx *c = (pdb_parse_ctx *)ctx;
    pdb_parsed_db *db = c->db;
    if (rlen < 21 || db->nplaylists >= c->max_p) return;
    if (db->nplaylists >= db->cap_playlists) {
        uint32_t nc = db->cap_playlists ? db->cap_playlists * 2u : 64u;
        if (nc > c->max_p) nc = c->max_p;
        pdb_playlist_rec *p = (pdb_playlist_rec *)realloc(db->playlists, (size_t)nc * sizeof(pdb_playlist_rec));
        if (!p) return;
        db->playlists = p; db->cap_playlists = nc;
    }
    pdb_playlist_rec *pl = &db->playlists[db->nplaylists];
    memset(pl, 0, sizeof(*pl));
    pl->parent_id  = rb_r32le(row + 0x00);
    pl->sort_order = rb_r32le(row + 0x08);
    pl->id         = rb_r32le(row + 0x0C);
    pl->is_folder  = (rb_r32le(row + 0x10) != 0) ? 1u : 0u;
    rb_read_dsql_str(row, rlen, 20, pl->name, sizeof(pl->name));
    if (!pl->id || !pl->name[0]) return;
    db->nplaylists++;
}

static void pdb_on_pl_entry_row(const uint8_t *row, size_t rlen, void *ctx)
{
    pdb_parse_ctx *c = (pdb_parse_ctx *)ctx;
    pdb_parsed_db *db = c->db;
    if (rlen < 12 || db->npl_ents >= c->max_pe) return;
    if (db->npl_ents >= db->cap_pl_ents) {
        uint32_t nc = db->cap_pl_ents ? db->cap_pl_ents * 2u : 256u;
        if (nc > c->max_pe) nc = c->max_pe;
        pdb_pl_entry_rec *p = (pdb_pl_entry_rec *)realloc(db->pl_ents, (size_t)nc * sizeof(pdb_pl_entry_rec));
        if (!p) return;
        db->pl_ents = p; db->cap_pl_ents = nc;
    }
    pdb_pl_entry_rec *pe = &db->pl_ents[db->npl_ents++];
    pe->entry_index = rb_r32le(row + 0x00);
    pe->track_id    = rb_r32le(row + 0x04);
    pe->playlist_id = rb_r32le(row + 0x08);
}

static int pdb_read_db(const char *path, pdb_parsed_db *out,
                       uint32_t max_t, uint32_t max_n, uint32_t max_p, uint32_t max_pe)
{
    memset(out, 0, sizeof(*out));
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < PDB_PAGE_SIZE || (sz % PDB_PAGE_SIZE) != 0 || sz > 64L * 1024L * 1024L) {
        fclose(fp);
        return -1;
    }
    size_t fsz = (size_t)sz;
    uint8_t *buf = (uint8_t *)malloc(fsz);
    if (!buf || fread(buf, 1, fsz, fp) != fsz) {
        free(buf); fclose(fp);
        return -1;
    }
    fclose(fp);

    uint32_t lpage = rb_r32le(buf + 0x04);
    uint32_t ntables = rb_r32le(buf + 0x08);
    uint32_t npages = (uint32_t)(fsz / PDB_PAGE_SIZE);
    if (lpage != PDB_PAGE_SIZE || ntables == 0 || ntables > 32) {
        free(buf);
        return -1;
    }
    uint8_t *seen = (uint8_t *)calloc(npages, 1);
    if (!seen) { free(buf); return -1; }

    pdb_parse_ctx ctx = { out, max_t, max_n, max_p, max_pe, 0 };
    static const int named_tabs[4] = { 1, 2, 3, 5 };
    for (int i = 0; i < 4; i++) {
        ctx.cur_table = named_tabs[i];
        pdb_walk_table(buf, fsz, npages, (uint32_t)named_tabs[i], seen, pdb_on_named_row, &ctx);
    }
    pdb_walk_table(buf, fsz, npages, 0, seen, pdb_on_track_row, &ctx);
    pdb_walk_table(buf, fsz, npages, 7, seen, pdb_on_playlist_row, &ctx);
    pdb_walk_table(buf, fsz, npages, 8, seen, pdb_on_pl_entry_row, &ctx);

    free(seen);
    free(buf);
    return 0;
}

/* ---------------- Built-in validators (--verify & --dump-anlz) ---------------- */

static int rb_dump_anlz(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) { fprintf(stderr, "cannot open %s\n", path); return 1; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 28) { fclose(fp); fprintf(stderr, "too small: %s\n", path); return 1; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf); fclose(fp); return 1;
    }
    fclose(fp);
    if (memcmp(buf, "PMAI", 4) != 0) {
        fprintf(stderr, "bad PMAI magic in %s\n", path);
        free(buf);
        return 1;
    }
    uint32_t hlen = rb_r32be(buf + 4);
    uint32_t tlen = rb_r32be(buf + 8);
    printf("%s: PMAI hdr=%u total=%u file=%ld\n", path, hlen, tlen, sz);
    if (tlen != (uint32_t)sz || hlen < 12 || hlen > tlen) {
        free(buf);
        return 1;
    }
    size_t pos = hlen;
    while (pos + 12 <= (size_t)sz) {
        char tag[5] = {0};
        memcpy(tag, buf + pos, 4);
        uint32_t sh = rb_r32be(buf + pos + 4);
        uint32_t st = rb_r32be(buf + pos + 8);
        if (st < 12 || sh > st || pos + st > (size_t)sz) {
            fprintf(stderr, "  CORRUPT section %s at %zu (hdr=%u tot=%u)\n", tag, pos, sh, st);
            free(buf);
            return 1;
        }
        printf("  %s hdr=%u tot=%u", tag, sh, st);
        if (strcmp(tag, "PWV3") == 0 || strcmp(tag, "PWV5") == 0 ||
            strcmp(tag, "PWV6") == 0 || strcmp(tag, "PWV7") == 0 ||
            strcmp(tag, "PWV4") == 0) {
            uint32_t bpe = rb_r32be(buf + pos + 12);
            uint32_t cnt = rb_r32be(buf + pos + 16);
            printf(" bpe=%u entries=%u", bpe, cnt);
            if (strcmp(tag, "PWV7") == 0 && sh + cnt * 3 <= st) {
                uint8_t mx_l = 0, mx_m = 0, mx_h = 0;
                for (uint32_t i = 0; i < cnt; i++) {
                    const uint8_t *e = buf + pos + sh + i * 3;
                    if (e[0] > mx_m) mx_m = e[0];
                    if (e[1] > mx_h) mx_h = e[1];
                    if (e[2] > mx_l) mx_l = e[2];
                }
                printf(" max(L=%u M=%u H=%u)", mx_l, mx_m, mx_h);
            }
        } else if (strcmp(tag, "PQTZ") == 0) {
            uint32_t nb = rb_r32be(buf + pos + 20);
            uint16_t bpm100 = (nb > 0 && sh + 4 <= st) ? (uint16_t)((buf[pos + sh + 2] << 8) | buf[pos + sh + 3]) : 0;
            printf(" beats=%u bpm=%.2f", nb, (double)bpm100 / 100.0);
        } else if (strcmp(tag, "PCOB") == 0 || strcmp(tag, "PCO2") == 0) {
            uint32_t ltype = rb_r32be(buf + pos + 12);
            uint16_t cnt = (uint16_t)((buf[pos + 16] << 8) | buf[pos + 17]);
            printf(" type=%u cues=%u", ltype, cnt);
        }
        printf("\n");
        pos += st;
    }
    free(buf);
    return (pos == (size_t)sz) ? 0 : 1;
}

static int rb_verify_pdb(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) { fprintf(stderr, "cannot open %s\n", path); return 1; }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < PDB_PAGE_SIZE || (sz % PDB_PAGE_SIZE) != 0) {
        fprintf(stderr, "invalid pdb size: %ld\n", sz);
        fclose(fp);
        return 1;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf); fclose(fp); return 1;
    }
    fclose(fp);
    uint32_t lpage = rb_r32le(buf + 0x04);
    uint32_t ntables = rb_r32le(buf + 0x08);
    uint32_t npages = rb_r32le(buf + 0x0C);
    if (lpage != PDB_PAGE_SIZE || ntables == 0 || ntables > 32 ||
        (uint64_t)npages * PDB_PAGE_SIZE != (uint64_t)sz) {
        fprintf(stderr, "bad header: lpage=%u ntables=%u npages=%u sz=%ld\n", lpage, ntables, npages, sz);
        free(buf);
        return 1;
    }
    uint32_t track_rows = 0;
    for (uint32_t t = 0; t < ntables; t++) {
        const uint8_t *td = buf + 0x1C + t * 16;
        uint32_t tt = rb_r32le(td + 0x00);
        uint32_t fp_i = rb_r32le(td + 0x08);
        uint32_t lp_i = rb_r32le(td + 0x0C);
        if (fp_i >= npages || lp_i >= npages) {
            fprintf(stderr, "table %u out-of-range pages %u..%u\n", tt, fp_i, lp_i);
            free(buf);
            return 1;
        }
        uint32_t cur = fp_i, guard = 0;
        while (guard++ < npages) {
            const uint8_t *pg = buf + (size_t)cur * PDB_PAGE_SIZE;
            if ((pg[0x1B] & 0x40) == 0) {
                uint32_t nr = pg[0x18] | ((uint32_t)(pg[0x19] & 0x1F) << 8);
                uint16_t used = rb_r16le(pg + 0x1E);
                uint32_t groups = (nr + 15) / 16;
                if (0x28 + used + groups * 36 > PDB_PAGE_SIZE) {
                    fprintf(stderr, "page %u overflow: nr=%u used=%u\n", cur, nr, used);
                    free(buf);
                    return 1;
                }
                if (tt == 0) track_rows += nr;
            }
            if (cur == lp_i) break;
            cur = rb_r32le(pg + 0x0C);
            if (cur >= npages) {
                fprintf(stderr, "table %u broken chain\n", tt);
                free(buf);
                return 1;
            }
        }
    }
    printf("OK: %s (pages=%u, tables=%u, tracks=%u)\n", path, npages, ntables, track_rows);
    free(buf);
    return 0;
}

#endif /* ENG2RB_RB_H */
