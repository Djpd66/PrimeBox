/*
 * pp_font.h — Crisp 5x7 geometric bitmap font renderer + anti-aliased-feel
 *             drawing primitives for OpenPlatter v1.0.0 (ARGB32 1280x800).
 *
 * Zero external dependencies (no FreeType/SDL_ttf needed).
 */
#ifndef PP_FONT_H
#define PP_FONT_H

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "pp_types.h"

/* 5x7 glyphs for printable ASCII 32..126 */
static const uint8_t pp_glyph5x7[95][5] = {
    {0x00,0x00,0x00,0x00,0x00}, /*   */
    {0x00,0x00,0x5F,0x00,0x00}, /* ! */
    {0x00,0x07,0x00,0x07,0x00}, /* " */
    {0x14,0x7F,0x14,0x7F,0x14}, /* # */
    {0x24,0x2A,0x7F,0x2A,0x12}, /* $ */
    {0x23,0x13,0x08,0x64,0x62}, /* % */
    {0x36,0x49,0x55,0x22,0x50}, /* & */
    {0x00,0x05,0x03,0x00,0x00}, /* ' */
    {0x00,0x1C,0x22,0x41,0x00}, /* ( */
    {0x00,0x41,0x22,0x1C,0x00}, /* ) */
    {0x14,0x08,0x3E,0x08,0x14}, /* * */
    {0x08,0x08,0x3E,0x08,0x08}, /* + */
    {0x00,0x50,0x30,0x00,0x00}, /* , */
    {0x08,0x08,0x08,0x08,0x08}, /* - */
    {0x00,0x60,0x60,0x00,0x00}, /* . */
    {0x20,0x10,0x08,0x04,0x02}, /* / */
    {0x3E,0x51,0x49,0x45,0x3E}, /* 0 */
    {0x00,0x42,0x7F,0x40,0x00}, /* 1 */
    {0x42,0x61,0x51,0x49,0x46}, /* 2 */
    {0x21,0x41,0x45,0x4B,0x31}, /* 3 */
    {0x18,0x14,0x12,0x7F,0x10}, /* 4 */
    {0x27,0x45,0x45,0x45,0x39}, /* 5 */
    {0x3C,0x4A,0x49,0x49,0x30}, /* 6 */
    {0x01,0x71,0x09,0x05,0x03}, /* 7 */
    {0x36,0x49,0x49,0x49,0x36}, /* 8 */
    {0x06,0x49,0x49,0x29,0x1E}, /* 9 */
    {0x00,0x36,0x36,0x00,0x00}, /* : */
    {0x00,0x56,0x36,0x00,0x00}, /* ; */
    {0x08,0x14,0x22,0x41,0x00}, /* < */
    {0x14,0x14,0x14,0x14,0x14}, /* = */
    {0x00,0x41,0x22,0x14,0x08}, /* > */
    {0x02,0x01,0x51,0x09,0x06}, /* ? */
    {0x32,0x49,0x79,0x41,0x3E}, /* @ */
    {0x7E,0x11,0x11,0x11,0x7E}, /* A */
    {0x7F,0x49,0x49,0x49,0x36}, /* B */
    {0x3E,0x41,0x41,0x41,0x22}, /* C */
    {0x7F,0x41,0x41,0x22,0x1C}, /* D */
    {0x7F,0x49,0x49,0x49,0x41}, /* E */
    {0x7F,0x09,0x09,0x09,0x01}, /* F */
    {0x3E,0x41,0x49,0x49,0x7A}, /* G */
    {0x7F,0x08,0x08,0x08,0x7F}, /* H */
    {0x00,0x41,0x7F,0x41,0x00}, /* I */
    {0x20,0x40,0x41,0x3F,0x01}, /* J */
    {0x7F,0x08,0x14,0x22,0x41}, /* K */
    {0x7F,0x40,0x40,0x40,0x40}, /* L */
    {0x7F,0x02,0x0C,0x02,0x7F}, /* M */
    {0x7F,0x04,0x08,0x10,0x7F}, /* N */
    {0x3E,0x41,0x41,0x41,0x3E}, /* O */
    {0x7F,0x09,0x09,0x09,0x06}, /* P */
    {0x3E,0x41,0x51,0x21,0x5E}, /* Q */
    {0x7F,0x09,0x19,0x29,0x46}, /* R */
    {0x46,0x49,0x49,0x49,0x31}, /* S */
    {0x01,0x01,0x7F,0x01,0x01}, /* T */
    {0x3F,0x40,0x40,0x40,0x3F}, /* U */
    {0x1F,0x20,0x40,0x20,0x1F}, /* V */
    {0x3F,0x40,0x38,0x40,0x3F}, /* W */
    {0x63,0x14,0x08,0x14,0x63}, /* X */
    {0x07,0x08,0x70,0x08,0x07}, /* Y */
    {0x61,0x51,0x49,0x45,0x43}, /* Z */
    {0x00,0x7F,0x41,0x41,0x00}, /* [ */
    {0x02,0x04,0x08,0x10,0x20}, /* \ */
    {0x00,0x41,0x41,0x7F,0x00}, /* ] */
    {0x04,0x02,0x01,0x02,0x04}, /* ^ */
    {0x40,0x40,0x40,0x40,0x40}, /* _ */
    {0x00,0x01,0x02,0x04,0x00}, /* ` */
    {0x20,0x54,0x54,0x54,0x78}, /* a */
    {0x7F,0x48,0x44,0x44,0x38}, /* b */
    {0x38,0x44,0x44,0x44,0x20}, /* c */
    {0x38,0x44,0x44,0x48,0x7F}, /* d */
    {0x38,0x54,0x54,0x54,0x18}, /* e */
    {0x08,0x7E,0x09,0x01,0x02}, /* f */
    {0x0C,0x52,0x52,0x52,0x3E}, /* g */
    {0x7F,0x08,0x04,0x04,0x78}, /* h */
    {0x00,0x44,0x7D,0x40,0x00}, /* i */
    {0x20,0x40,0x44,0x3D,0x00}, /* j */
    {0x7F,0x10,0x28,0x44,0x00}, /* k */
    {0x00,0x41,0x7F,0x40,0x00}, /* l */
    {0x7C,0x04,0x18,0x04,0x78}, /* m */
    {0x7C,0x08,0x04,0x04,0x78}, /* n */
    {0x38,0x44,0x44,0x44,0x38}, /* o */
    {0x7C,0x14,0x14,0x14,0x08}, /* p */
    {0x08,0x14,0x14,0x18,0x7C}, /* q */
    {0x7C,0x08,0x04,0x04,0x08}, /* r */
    {0x48,0x54,0x54,0x54,0x20}, /* s */
    {0x04,0x3F,0x44,0x40,0x20}, /* t */
    {0x3C,0x40,0x40,0x20,0x7C}, /* u */
    {0x1C,0x20,0x40,0x20,0x1C}, /* v */
    {0x3C,0x40,0x30,0x40,0x3C}, /* w */
    {0x44,0x28,0x10,0x28,0x44}, /* x */
    {0x0C,0x50,0x50,0x50,0x3C}, /* y */
    {0x44,0x64,0x54,0x4C,0x44}, /* z */
    {0x00,0x08,0x36,0x41,0x00}, /* { */
    {0x00,0x00,0x7F,0x00,0x00}, /* | */
    {0x00,0x41,0x36,0x08,0x00}, /* } */
    {0x08,0x04,0x08,0x10,0x08}  /* ~ */
};

static inline uint32_t pp_blend(uint32_t dst, uint32_t src, uint8_t alpha) {
    if (alpha == 0) return dst;
    if (alpha == 255) return src | 0xFF000000u;
    uint32_t inv = 255u - alpha;
    uint32_t r = (((src >> 16) & 0xFFu) * alpha + ((dst >> 16) & 0xFFu) * inv) / 255u;
    uint32_t g = (((src >> 8)  & 0xFFu) * alpha + ((dst >> 8)  & 0xFFu) * inv) / 255u;
    uint32_t b = (( src        & 0xFFu) * alpha + ( dst        & 0xFFu) * inv) / 255u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static inline uint32_t pp_rgb(uint8_t r, uint8_t g, uint8_t b) {
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

static inline void pp_px(uint32_t *fb, int x, int y, uint32_t col) {
    if ((unsigned)x < PP_SCREEN_W && (unsigned)y < PP_SCREEN_H)
        fb[y * PP_SCREEN_W + x] = col | 0xFF000000u;
}

static inline void pp_px_a(uint32_t *fb, int x, int y, uint32_t col, uint8_t a) {
    if ((unsigned)x < PP_SCREEN_W && (unsigned)y < PP_SCREEN_H) {
        int idx = y * PP_SCREEN_W + x;
        fb[idx] = pp_blend(fb[idx], col, a);
    }
}

static inline void pp_fill_rect(uint32_t *fb, int x, int y, int w, int h, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > PP_SCREEN_W ? PP_SCREEN_W : x + w;
    int y1 = y + h > PP_SCREEN_H ? PP_SCREEN_H : y + h;
    col |= 0xFF000000u;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + py * PP_SCREEN_W;
        for (int px = x0; px < x1; px++) row[px] = col;
    }
}

static inline void pp_fill_rect_a(uint32_t *fb, int x, int y, int w, int h, uint32_t col, uint8_t a) {
    if (w <= 0 || h <= 0 || a == 0) return;
    if (a == 255) { pp_fill_rect(fb, x, y, w, h, col); return; }
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > PP_SCREEN_W ? PP_SCREEN_W : x + w;
    int y1 = y + h > PP_SCREEN_H ? PP_SCREEN_H : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = fb + py * PP_SCREEN_W;
        for (int px = x0; px < x1; px++) row[px] = pp_blend(row[px], col, a);
    }
}

static inline void pp_fill_vgrad(uint32_t *fb, int x, int y, int w, int h, uint32_t top, uint32_t bot) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int x1 = x + w > PP_SCREEN_W ? PP_SCREEN_W : x + w;
    int tr = (top >> 16) & 255, tg = (top >> 8) & 255, tb = top & 255;
    int br = (bot >> 16) & 255, bg = (bot >> 8) & 255, bb = bot & 255;
    for (int i = 0; i < h; i++) {
        int py = y + i;
        if ((unsigned)py >= PP_SCREEN_H) continue;
        int r = tr + (br - tr) * i / (h > 1 ? h - 1 : 1);
        int g = tg + (bg - tg) * i / (h > 1 ? h - 1 : 1);
        int b = tb + (bb - tb) * i / (h > 1 ? h - 1 : 1);
        uint32_t c = pp_rgb((uint8_t)r, (uint8_t)g, (uint8_t)b);
        uint32_t *row = fb + py * PP_SCREEN_W;
        for (int px = x0; px < x1; px++) row[px] = c;
    }
}

static inline void pp_rect_outline(uint32_t *fb, int x, int y, int w, int h, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    pp_fill_rect(fb, x, y, w, 1, col);
    pp_fill_rect(fb, x, y + h - 1, w, 1, col);
    pp_fill_rect(fb, x, y, 1, h, col);
    pp_fill_rect(fb, x + w - 1, y, 1, h, col);
}

static inline void pp_fill_rrect(uint32_t *fb, int x, int y, int w, int h, int rad, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    if (rad <= 0) { pp_fill_rect(fb, x, y, w, h, col); return; }
    if (rad * 2 > w) rad = w / 2;
    if (rad * 2 > h) rad = h / 2;
    pp_fill_rect(fb, x + rad, y, w - 2 * rad, h, col);
    pp_fill_rect(fb, x, y + rad, rad, h - 2 * rad, col);
    pp_fill_rect(fb, x + w - rad, y + rad, rad, h - 2 * rad, col);
    int r2 = rad * rad;
    for (int dy = 0; dy < rad; dy++) {
        for (int dx = 0; dx < rad; dx++) {
            int ddx = rad - 1 - dx;
            int ddy = rad - 1 - dy;
            if (ddx * ddx + ddy * ddy <= r2) {
                pp_px(fb, x + dx, y + dy, col);
                pp_px(fb, x + w - 1 - dx, y + dy, col);
                pp_px(fb, x + dx, y + h - 1 - dy, col);
                pp_px(fb, x + w - 1 - dx, y + h - 1 - dy, col);
            }
        }
    }
}

static inline void pp_rrect_outline(uint32_t *fb, int x, int y, int w, int h, int rad, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    if (rad <= 0) { pp_rect_outline(fb, x, y, w, h, col); return; }
    pp_fill_rect(fb, x + rad, y, w - 2 * rad, 1, col);
    pp_fill_rect(fb, x + rad, y + h - 1, w - 2 * rad, 1, col);
    pp_fill_rect(fb, x, y + rad, 1, h - 2 * rad, col);
    pp_fill_rect(fb, x + w - 1, y + rad, 1, h - 2 * rad, col);
    for (int dy = 0; dy < rad; dy++) {
        for (int dx = 0; dx < rad; dx++) {
            int ddx = rad - 1 - dx;
            int ddy = rad - 1 - dy;
            int dist2 = ddx * ddx + ddy * ddy;
            if (dist2 <= rad * rad && dist2 >= (rad - 1) * (rad - 1)) {
                pp_px(fb, x + dx, y + dy, col);
                pp_px(fb, x + w - 1 - dx, y + dy, col);
                pp_px(fb, x + dx, y + h - 1 - dy, col);
                pp_px(fb, x + w - 1 - dx, y + h - 1 - dy, col);
            }
        }
    }
}

static inline void pp_draw_circle_outline(uint32_t *fb, int cx, int cy, int r, int thick, uint32_t col) {
    int ro2 = r * r;
    int ri = r - thick;
    int ri2 = ri > 0 ? ri * ri : 0;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= ro2 && d2 >= ri2) pp_px(fb, cx + dx, cy + dy, col);
        }
    }
}

static inline void pp_draw_arc(uint32_t *fb, int cx, int cy, int r, int thick, float frac, uint32_t col) {
    if (frac <= 0.0f) return;
    if (frac > 1.0f) frac = 1.0f;
    int steps = r * 8;
    if (steps < 24) steps = 24;
    for (int i = 0; i <= (int)(steps * frac); i++) {
        float a = -1.5707963f + (6.2831853f * (float)i) / (float)steps;
        for (int t = 0; t < thick; t++) {
            int px = cx + (int)lroundf(cosf(a) * (float)(r - t));
            int py = cy + (int)lroundf(sinf(a) * (float)(r - t));
            pp_px(fb, px, py, col);
        }
    }
}

static inline void pp_draw_line(uint32_t *fb, int x0, int y0, int x1, int y1, uint32_t col) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        pp_px(fb, x0, y0, col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static inline void pp_draw_char(uint32_t *fb, int x, int y, char ch, int scale, uint32_t col) {
    if (scale < 1) scale = 1;
    unsigned char uc = (unsigned char)ch;
    if (uc < 32 || uc > 126) uc = '?';
    const uint8_t *g = pp_glyph5x7[uc - 32];
    for (int cx = 0; cx < 5; cx++) {
        uint8_t bits = g[cx];
        for (int cy = 0; cy < 7; cy++) {
            if (bits & (1u << cy)) {
                if (scale == 1) pp_px(fb, x + cx, y + cy, col);
                else pp_fill_rect(fb, x + cx * scale, y + cy * scale, scale, scale, col);
            }
        }
    }
}

static inline int pp_text_w(const char *s, int scale) {
    if (!s || !*s) return 0;
    return (int)strlen(s) * (6 * scale) - scale;
}

static inline void pp_draw_text(uint32_t *fb, int x, int y, const char *s, int scale, uint32_t col) {
    if (!s) return;
    int adv = 6 * scale;
    while (*s) {
        if (*s == '\n') { s++; continue; }
        pp_draw_char(fb, x, y, *s, scale, col);
        x += adv;
        if (x >= PP_SCREEN_W) break;
        s++;
    }
}

static inline void pp_draw_text_clip(uint32_t *fb, int x, int y, int max_w, const char *s, int scale, uint32_t col) {
    if (!s || max_w <= 0) return;
    int adv = 6 * scale;
    int drawn = 0;
    while (*s && drawn + 5 * scale <= max_w) {
        pp_draw_char(fb, x + drawn, y, *s, scale, col);
        drawn += adv;
        s++;
    }
}

static inline void pp_draw_text_bold(uint32_t *fb, int x, int y, const char *s, int scale, uint32_t col) {
    pp_draw_text(fb, x, y, s, scale, col);
    pp_draw_text(fb, x + (scale > 1 ? 1 : 0), y, s, scale, col);
}

static inline void pp_draw_text_center(uint32_t *fb, int x, int y, int w, int h, const char *s, int scale, uint32_t col) {
    if (!s) return;
    int tw = pp_text_w(s, scale);
    int th = 7 * scale;
    int tx = x + (w - tw) / 2;
    int ty = y + (h - th) / 2;
    pp_draw_text_clip(fb, tx < x + 2 ? x + 2 : tx, ty, w - 4, s, scale, col);
}

/* Fold simple UTF-8 Polish accents to clean ASCII for bitmap display */
static inline void pp_ascii_fold(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0) return;
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x80) {
            dst[j++] = (char)c;
        } else if (c == 0xC4 && src[i + 1]) {
            unsigned char c2 = (unsigned char)src[++i];
            if (c2 == 0x84) dst[j++] = 'A';
            else if (c2 == 0x85) dst[j++] = 'a';
            else if (c2 == 0x86) dst[j++] = 'C';
            else if (c2 == 0x87) dst[j++] = 'c';
            else if (c2 == 0x98) dst[j++] = 'E';
            else if (c2 == 0x99) dst[j++] = 'e';
            else dst[j++] = '?';
        } else if (c == 0xC5 && src[i + 1]) {
            unsigned char c2 = (unsigned char)src[++i];
            if (c2 == 0x81) dst[j++] = 'L';
            else if (c2 == 0x82) dst[j++] = 'l';
            else if (c2 == 0x83) dst[j++] = 'N';
            else if (c2 == 0x84) dst[j++] = 'n';
            else if (c2 == 0x9A) dst[j++] = 'S';
            else if (c2 == 0x9B) dst[j++] = 's';
            else if (c2 == 0xB9 || c2 == 0xBB) dst[j++] = 'Z';
            else if (c2 == 0xBA || c2 == 0xBC) dst[j++] = 'z';
            else dst[j++] = '?';
        } else if (c == 0xC3 && src[i + 1]) {
            unsigned char c2 = (unsigned char)src[++i];
            if (c2 == 0x93) dst[j++] = 'O';
            else if (c2 == 0xB3) dst[j++] = 'o';
            else dst[j++] = '?';
        } else if ((c & 0xE0) == 0xC0 && src[i + 1]) {
            i++;
        } else if ((c & 0xF0) == 0xE0 && src[i + 1] && src[i + 2]) {
            i += 2;
        }
    }
    dst[j] = '\0';
}

/* Padlock icon for locked internal Prime 4 SATA SSD/HDD */
static inline void pp_draw_lock_icon(uint32_t *fb, int x, int y, uint32_t col) {
    pp_rect_outline(fb, x + 2, y, 8, 7, col);
    pp_fill_rect(fb, x, y + 5, 12, 8, col);
    pp_fill_rect(fb, x + 5, y + 8, 2, 3, PP_COL_BG);
}

/* Drive icon */
static inline void pp_draw_drive_icon(uint32_t *fb, int x, int y, uint32_t col) {
    pp_rect_outline(fb, x, y + 1, 14, 10, col);
    pp_fill_rect(fb, x + 2, y + 8, 10, 1, col);
    pp_px(fb, x + 11, y + 4, col);
    pp_px(fb, x + 10, y + 4, col);
}

/* Camelot key color (Harmonic mixing wheel like XDJ-AZ / CDJ-3000) */
static inline uint32_t pp_camelot_color(const char *key) {
    if (!key || !key[0]) return PP_COL_TEXT_DIM;
    int num = atoi(key);
    static const uint32_t wheel[13] = {
        PP_COL_TEXT_DIM,
        0xFF56E39Fu, /* 1 */
        0xFF39D9B8u, /* 2 */
        0xFF28D7E8u, /* 3 */
        0xFF29A9FFu, /* 4 */
        0xFF4A7BFFu, /* 5 */
        0xFF7B61FFu, /* 6 */
        0xFFB956FFu, /* 7 */
        0xFFFF4DA6u, /* 8 */
        0xFFFF5263u, /* 9 */
        0xFFFF7A2Eu, /* 10 */
        0xFFFFB224u, /* 11 */
        0xFFB6E32Eu  /* 12 */
    };
    return (num >= 1 && num <= 12) ? wheel[num] : PP_COL_TEXT_DIM;
}

#endif
