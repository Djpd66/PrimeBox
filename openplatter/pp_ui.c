/*
 * pp_ui.c — 1:1 AlphaTheta XDJ-AZ 1280x800 Framebuffer GUI
 *           for OpenPlatter v1.0.0 by DJPD66.
 *
 * Pixel-faithful geometry matched directly to official AlphaTheta XDJ-AZ
 * 1280x800 screenshots (WAVEFORM, BROWSE, MIXER SETTINGS) using our baked
 * anti-aliased Liberation Sans font atlas (pp_aafont.h, zero external deps):
 *   - Pure #000000 canvas & waveform lanes, neutral #1A1A1A / #262626 / #333333 chrome
 *   - WAVEFORM view:
 *       * Clean 72px top status bar: WAVEFORM, outlined toggle boxes
 *         ([2 DECK | 4 DECK], [SINGLE | CONTINUE], [SMART CUE], [A. HOT CUE], [A. CUE]),
 *         minimal right icons + discreet utility menu access
 *       * Left deck info rail (DECK 1/2 blue accent headers, USB icon, KEY, BEAT JUMP, red Q)
 *       * Pure black scrolling waveforms with edge-only beat ticks (white beat, red bar),
 *         NO full vertical grid lines cutting across waveforms, "XX.X Bars" countdown,
 *         crisp 3-Band (#0055E2 / #D47A10 / #F8F3EA), RGB, or Blue waveforms
 *       * Right BEAT FX card (128.0 AUTO BPM, FX name, 3-slot grey-active beat strip,
 *         ms readout, X-PAD PARAMETER cyan BEAT bar + 1/16..1 ruler, blue-outlined ZOOM + GRID)
 *       * 2x4 compact HOT CUE label strips above 2x2 lower deck overview grid
 *       * 2x2 deck cards (Deck 1/2 blue badge, Deck 3/4 grey badge, ON AIR red pill,
 *         REMAIN/TIME large digits, Overview w/ colored phrase strip & Hot Cue flags,
 *         orange/white bordered BPM box + Q + pitch range/percent)
 *   - BROWSE view (Dark & Light):
 *       * Top bar: USB1 + Back + BROWSE + blue PREVIEW button + AAA + icons
 *       * Left icon rail: ARTIST, ALBUM, TRACK, KEY, PLAYLIST, HISTORY, MATCHING, FOLDER, REC
 *       * Full-width track list: wide mini-waveform + 50x50 artwork + single-line title
 *         (green playing track, Pioneer blue selected row w/ inline LOAD buttons!) +
 *         large BPM + green harmonic key highlights
 *       * Bottom 4-deck mini overview strip in XDJ-AZ order (3 | 1 | 2 | 4)
 *   - MIXER SETTINGS tab: authentic visual XDJ-AZ mixer routing diagram!
 *   - Toggleable bottom drawer: COLOR FX / HEADPHONES / MIC 1&2 / PADS / MASTER / ENGINEX
 */
#include "pp_ui.h"
#include "pp_font.h"
#include "pp_aafont.h"
#include "pp_dsp.h"
#include "pp_drives.h"
#include "pp_library.h"
#include "pp_hw.h"
#include "pp_updater.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* =========================================================================
 * Official XDJ-AZ Palette (DarkClub default + clean daylight Light mode)
 * ========================================================================= */
typedef struct {
    int      light;
    uint32_t bg;
    uint32_t wf_bg;
    uint32_t panel;      /* #1A1A1A */
    uint32_t panel_hdr;  /* #262626 */
    uint32_t panel_sel;  /* #666666 */
    uint32_t btn_bg;     /* #2A2A2E */
    uint32_t border;     /* #333333 */
    uint32_t border_hi;  /* #5A5E66 */
    uint32_t text;       /* #FFFFFF */
    uint32_t text_dim;   /* #B8BDC6 */
    uint32_t text_mute;  /* #7A7F88 */
    uint32_t row_alt;    /* #0B0B0D */
    uint32_t row_sel;    /* #0088FF */
    uint32_t play_green; /* #00EE38 */
    uint32_t blue;       /* #146EF5 */
    uint32_t blue_txt;   /* #2E88FF */
    uint32_t cyan;       /* #1CA8E2 */
    uint32_t orange;     /* #FF8811 */
    uint32_t red;        /* #E03A2E */
    uint32_t green;      /* #2EE052 */
    uint32_t bpm_box_bg;
    uint32_t bpm_box_bd;
    uint32_t bpm_box_tx;
} pp_theme;

static pp_theme get_theme(const pp_app *app) {
    pp_theme t;
    if (app->settings.theme_mode == PP_THEME_LIGHT) {
        t.light      = 1;
        t.bg         = 0xFFECEFF3u;
        t.wf_bg      = 0xFF000000u;
        t.panel      = 0xFFFFFFFFu;
        t.panel_hdr  = 0xFFE2E6ECu;
        t.panel_sel  = 0xFF0078D7u;
        t.btn_bg     = 0xFFF2F4F8u;
        t.border     = 0xFFC5CCD6u;
        t.border_hi  = 0xFF6E7887u;
        t.text       = 0xFF101318u;
        t.text_dim   = 0xFF3E4450u;
        t.text_mute  = 0xFF6E7684u;
        t.row_alt    = 0xFFF6F8FAu;
        t.row_sel    = 0xFF0088FFu;
        t.play_green = 0xFF089932u;
        t.blue       = 0xFF146EF5u;
        t.blue_txt   = 0xFF0B5CD6u;
        t.cyan       = 0xFF0B8AC2u;
        t.orange     = 0xFFE07000u;
        t.red        = 0xFFD93025u;
        t.green      = 0xFF16A34Au;
        t.bpm_box_bg = 0xFFFFFFFFu;
        t.bpm_box_bd = 0xFFE07000u;
        t.bpm_box_tx = 0xFFD46200u;
    } else {
        t.light      = 0;
        t.bg         = 0xFF000000u;
        t.wf_bg      = 0xFF000000u;
        t.panel      = 0xFF1A1A1Cu;
        t.panel_hdr  = 0xFF28282Bu;
        t.panel_sel  = 0xFF68686Cu;
        t.btn_bg     = 0xFF2A2A2Eu;
        t.border     = 0xFF3A3A3Eu;
        t.border_hi  = 0xFF646870u;
        t.text       = 0xFFFFFFFFu;
        t.text_dim   = 0xFFC0C4CCu;
        t.text_mute  = 0xFF80848Cu;
        t.row_alt    = 0xFF0A0A0Cu;
        t.row_sel    = 0xFF0088FFu;
        t.play_green = 0xFF00EE38u;
        t.blue       = 0xFF146EF5u;
        t.blue_txt   = 0xFF2E88FFu;
        t.cyan       = 0xFF1CA8E2u;
        t.orange     = 0xFFFF8811u;
        t.red        = 0xFFE03A2Eu;
        t.green      = 0xFF2EE052u;
        t.bpm_box_bg = 0xFF000000u;
        t.bpm_box_bd = 0xFFFF8811u;
        t.bpm_box_tx = 0xFFFF8811u;
    }
    return t;
}

static inline const char *pp_tr(const pp_app *app, const char *en, const char *pl) {
    return (app && app->settings.lang == PP_LANG_PL) ? pl : en;
}

static uint32_t pp_src_badge_color(const pp_theme *th, uint8_t mask) {
    int n_src = 0;
    if (mask & (PP_SRC_BIT_RB | PP_SRC_BIT_RBP)) n_src++;
    if (mask & PP_SRC_BIT_EDJ)    n_src++;
    if (mask & PP_SRC_BIT_SERATO) n_src++;
    if (mask & PP_SRC_BIT_VDJ)    n_src++;
    if (n_src >= 2) return th->green;                  /* Smart merged (RB+EDJ / MULTI / etc.) */
    if (mask & (PP_SRC_BIT_RB | PP_SRC_BIT_RBP)) return th->orange;  /* Rekordbox */
    if (mask & PP_SRC_BIT_EDJ)    return th->cyan;     /* Engine DJ */
    if (mask & PP_SRC_BIT_SERATO) return 0xFF9E7BFFu;  /* Serato DJ */
    if (mask & PP_SRC_BIT_VDJ)    return 0xFFE86AD0u;  /* VirtualDJ */
    return th->text_dim;
}

static uint32_t g_prev_fb[PP_SCREEN_W * PP_SCREEN_H];
static int      g_has_prev_fb = 0;

static const char *bfx_beat_label(int idx) {
    static const char *const lbl[9] = { "1/8", "1/4", "1/2", "3/4", "1", "2", "4", "8", "16" };
    return (idx >= 0 && idx < 9) ? lbl[idx] : "1";
}

static double bfx_beat_val(int idx) {
    static const double v[9] = { 0.125, 0.25, 0.5, 0.75, 1.0, 2.0, 4.0, 8.0, 16.0 };
    return (idx >= 0 && idx < 9) ? v[idx] : 1.0;
}

static const char *wf_mode_name(int m) {
    if (m == PP_WF_3BAND) return "3-BAND";
    if (m == PP_WF_RGB)   return "RGB";
    return "BLUE";
}

static const char *key_mode_name(int m) {
    if (m == PP_KEY_MUSICAL) return "MUS";
    if (m == PP_KEY_BOTH)    return "BOTH";
    return "CAM";
}

static void add_hit(pp_app *app, int x, int y, int w, int h, int action, int arg) {
    if (app->hit_count >= PP_MAX_HITS || w <= 0 || h <= 0) return;
    pp_hit *ht = &app->hits[app->hit_count++];
    ht->x = x; ht->y = y; ht->w = w; ht->h = h;
    ht->action = action; ht->arg = arg;
}

static void show_toast(pp_app *app, const char *msg) {
    snprintf(app->toast, sizeof(app->toast), "%s", msg ? msg : "");
    app->toast_until_ms = app->now_ms + 1900ULL;
}

static void switch_view(pp_app *app, int next_view) {
    if (app->view != next_view) {
        app->view_anim_from = app->view;
        app->view_anim_start_ms = app->now_ms;
        app->prev_view = app->view;
        app->view = next_view;
    }
}

static void fmt_time(double sec, int show_ms, char *out, size_t cap) {
    if (sec < 0.0) sec = 0.0;
    int m = (int)(sec / 60.0);
    int s = (int)sec % 60;
    int ms = (int)((sec - floor(sec)) * 1000.0);
    if (ms > 999) ms = 999;
    if (show_ms) snprintf(out, cap, "%02d:%02d.%03d", m, s, ms);
    else         snprintf(out, cap, "%02d:%02d", m, s);
}

static void aa_btn(uint32_t *fb, pp_app *app, int x, int y, int w, int h,
                   const char *label, const pp_aafont *f, uint32_t bg, uint32_t bd,
                   uint32_t tx, int rad, int act, int arg) {
    pp_fill_rrect(fb, x, y, w, h, rad, bg);
    if (bd != 0 && bd != bg) pp_rrect_outline(fb, x, y, w, h, rad, bd);
    if (label && label[0]) {
        char buf[80];
        pp_ascii_fold(label, buf, sizeof(buf));
        pp_aa_text_center(fb, f ? f : &PP_AA_XS, x, y, w, h, buf, tx);
    }
    if (act != PP_ACT_NONE) add_hit(app, x, y, w, h, act, arg);
}

/* =========================================================================
 * Minimalist Vector Icons (exact XDJ-AZ monochrome iconography)
 * ========================================================================= */
static void draw_icon_usb(uint32_t *fb, int x, int y, uint32_t col) {
    pp_fill_rect(fb, x + 2, y, 8, 5, col);
    pp_px(fb, x + 4, y + 2, 0xFF000000u);
    pp_px(fb, x + 7, y + 2, 0xFF000000u);
    pp_rect_outline(fb, x, y + 5, 12, 11, col);
    pp_fill_rect(fb, x + 5, y + 8, 2, 5, col);
    pp_px(fb, x + 4, y + 9, col);
    pp_px(fb, x + 7, y + 9, col);
}

static void draw_icon_globe(uint32_t *fb, int cx, int cy, uint32_t col) {
    pp_draw_circle_outline(fb, cx, cy, 10, 1, col);
    pp_fill_rect(fb, cx - 9, cy, 19, 1, col);
    pp_fill_rect(fb, cx - 8, cy - 4, 17, 1, col);
    pp_fill_rect(fb, cx - 8, cy + 4, 17, 1, col);
    pp_fill_rect(fb, cx, cy - 9, 1, 19, col);
    pp_draw_circle_outline(fb, cx - 3, cy, 8, 1, 0xFF000000u);
    pp_draw_circle_outline(fb, cx, cy, 10, 1, col);
    pp_fill_rect(fb, cx - 4, cy - 8, 1, 17, col);
    pp_fill_rect(fb, cx + 4, cy - 8, 1, 17, col);
}

static void draw_icon_wifi(uint32_t *fb, int cx, int cy, uint32_t col) {
    for (int r = 3; r <= 11; r += 4) {
        for (int a = -50; a <= 50; a += 4) {
            float rad = (float)(a - 90) * 3.1415926f / 180.0f;
            pp_px(fb, cx + (int)lroundf(cosf(rad) * r), cy + 5 + (int)lroundf(sinf(rad) * r), col);
            pp_px(fb, cx + (int)lroundf(cosf(rad) * (r + 1)), cy + 5 + (int)lroundf(sinf(rad) * (r + 1)), col);
        }
    }
    pp_fill_rrect(fb, cx - 2, cy + 4, 4, 4, 2, col);
}

static void draw_icon_bt(uint32_t *fb, int cx, int cy, uint32_t col) {
    pp_fill_rect(fb, cx, cy - 8, 1, 17, col);
    pp_draw_line(fb, cx, cy - 8, cx + 5, cy - 3, col);
    pp_draw_line(fb, cx + 5, cy - 3, cx - 4, cy + 5, col);
    pp_draw_line(fb, cx, cy + 8, cx + 5, cy + 3, col);
    pp_draw_line(fb, cx + 5, cy + 3, cx - 4, cy - 5, col);
}

static void draw_icon_info(uint32_t *fb, int cx, int cy, uint32_t bg, uint32_t fg) {
    for (int dy = -11; dy <= 11; dy++)
        for (int dx = -11; dx <= 11; dx++)
            if (dx * dx + dy * dy <= 121) pp_px(fb, cx + dx, cy + dy, bg);
    pp_aa_text_center(fb, &PP_AA_MD, cx - 10, cy - 11, 20, 22, "i", fg);
}

static void draw_icon_note(uint32_t *fb, int x, int y, uint32_t col) {
    pp_fill_rect(fb, x + 5, y, 2, 10, col);
    pp_fill_rect(fb, x + 5, y, 5, 2, col);
    pp_fill_rrect(fb, x + 1, y + 7, 5, 4, 2, col);
}

static void draw_sidebar_icon(uint32_t *fb, int kind, int cx, int cy, uint32_t col) {
    switch (kind) {
        case 0: /* ARTIST */
            pp_draw_circle_outline(fb, cx, cy - 5, 5, 2, col);
            pp_draw_circle_outline(fb, cx, cy + 8, 9, 2, col);
            pp_fill_rect(fb, cx - 11, cy + 9, 22, 10, 0xFF000000u);
            pp_fill_rect(fb, cx - 9, cy + 7, 19, 2, col);
            break;
        case 1: /* ALBUM */
            pp_rect_outline(fb, cx - 10, cy - 9, 20, 18, col);
            pp_fill_rect(fb, cx - 6, cy - 9, 1, 18, col);
            pp_draw_circle_outline(fb, cx + 2, cy, 5, 1, col);
            pp_fill_rect(fb, cx + 1, cy - 1, 3, 3, col);
            break;
        case 2: /* TRACK */
            pp_fill_rect(fb, cx + 1, cy - 8, 2, 14, col);
            pp_fill_rect(fb, cx + 1, cy - 8, 7, 2, col);
            pp_fill_rrect(fb, cx - 5, cy + 3, 7, 5, 2, col);
            break;
        case 3: /* KEY */
            pp_rect_outline(fb, cx - 11, cy - 8, 22, 16, col);
            pp_aa_text_center(fb, &PP_AA_XS, cx - 11, cy - 9, 22, 18, "b#", col);
            break;
        case 4: /* PLAYLIST */
            pp_rect_outline(fb, cx - 10, cy - 8, 20, 16, col);
            for (int i = 0; i < 3; i++) {
                pp_fill_rect(fb, cx - 6, cy - 4 + i * 4, 2, 2, col);
                pp_fill_rect(fb, cx - 2, cy - 4 + i * 4, 8, 2, col);
            }
            break;
        case 5: /* HISTORY */
            pp_rect_outline(fb, cx - 10, cy - 8, 18, 15, col);
            for (int i = 0; i < 3; i++) pp_fill_rect(fb, cx - 7, cy - 4 + i * 4, 9, 1, col);
            pp_draw_circle_outline(fb, cx + 6, cy + 4, 5, 1, col);
            break;
        case 6: /* MATCHING */
            pp_draw_circle_outline(fb, cx - 4, cy, 6, 2, col);
            pp_draw_circle_outline(fb, cx + 4, cy, 6, 2, col);
            break;
        case 7: /* FOLDER */
            pp_rect_outline(fb, cx - 10, cy - 7, 9, 4, col);
            pp_rect_outline(fb, cx - 10, cy - 4, 20, 12, col);
            break;
        default: /* REC */
            pp_draw_circle_outline(fb, cx, cy, 8, 2, col);
            pp_fill_rrect(fb, cx - 4, cy - 4, 8, 8, 4, col);
            break;
    }
}

/* =========================================================================
 * Official XDJ-AZ Waveform Color Rendering (3-Band / RGB / Blue)
 * ========================================================================= */
static uint32_t rgb_blend_sample(const pp_wf_sample *s, int played) {
    float l = (float)s->low / 26.0f;  if (l > 1.0f) l = 1.0f;
    float m = (float)s->mid / 30.0f;  if (m > 1.0f) m = 1.0f;
    float h = (float)s->high / 34.0f; if (h > 1.0f) h = 1.0f;
    float r = l * 255.0f + m * 175.0f + h * 70.0f;
    float g = l * 28.0f  + m * 85.0f  + h * 205.0f;
    float b = l * 65.0f  + m * 225.0f + h * 255.0f;
    if (r > 255.0f) r = 255.0f;
    if (g > 255.0f) g = 255.0f;
    if (b > 255.0f) b = 255.0f;
    uint32_t c = pp_rgb((uint8_t)r, (uint8_t)g, (uint8_t)b);
    return played ? pp_blend(0xFF000000u, c, 145) : c;
}

static void draw_layered_wf_col(uint32_t *fb, int x, int base_y, int max_h,
                                const pp_wf_sample *s, int wf_mode, int played) {
    if (wf_mode == PP_WF_3BAND) {
        /* Exact colors sampled from 02_waveform.jpg: royal blue, warm amber, cream-white */
        int hl = (s->low  * max_h) / 26; if (hl > max_h) hl = max_h;
        int hm = (s->mid  * max_h) / 34; if (hm > max_h) hm = max_h;
        int hh = (s->high * max_h) / 46; if (hh > max_h) hh = max_h;
        uint32_t c_lo = played ? 0xFF003690u : 0xFF005EF0u;
        uint32_t c_md = played ? 0xFF7D4B10u : 0xFFD98218u;
        uint32_t c_hi = played ? 0xFFB8B2A6u : 0xFFF8F4EAu;
        if (hl > 0) pp_fill_rect(fb, x, base_y - hl, 1, hl, c_lo);
        if (hm > 0) pp_fill_rect(fb, x, base_y - hm, 1, hm, c_md);
        if (hh > 0) pp_fill_rect(fb, x, base_y - hh, 1, hh, c_hi);
    } else if (wf_mode == PP_WF_BLUE) {
        int amp = ((s->low + s->mid + s->high) * max_h) / 60;
        if (amp > max_h) amp = max_h;
        if (amp < 1) return;
        int hm = (amp * 65) / 100, hh = (amp * 28) / 100;
        pp_fill_rect(fb, x, base_y - amp, 1, amp, played ? 0xFF003284u : 0xFF0068FFu);
        if (hm > 0) pp_fill_rect(fb, x, base_y - hm, 1, hm, played ? 0xFF1A5CB5u : 0xFF42B8FFu);
        if (hh > 0) pp_fill_rect(fb, x, base_y - hh, 1, hh, played ? 0xFF9EB0C8u : 0xFFFFFFFFu);
    } else {
        int amp = ((s->low + s->mid + s->high) * max_h) / 60;
        if (amp > max_h) amp = max_h;
        if (amp < 1) return;
        pp_fill_rect(fb, x, base_y - amp, 1, amp, rgb_blend_sample(s, played));
        int core = (s->high * max_h) / 48;
        if (core > 1) pp_fill_rect(fb, x, base_y - core, 1, core, played ? 0xFF9EB4CCu : 0xFFF4F8FFu);
    }
}

/* Smooth album art tile (for 50x50 Browse row thumbnails) */
static void draw_artwork(uint32_t *fb, int x, int y, int sz, uint32_t id, const char *key_str) {
    uint32_t c1 = pp_camelot_color(key_str);
    uint32_t hash = id * 2654435761u;
    uint32_t c2 = pp_rgb((uint8_t)(((hash >> 16) & 0x8F) + 35),
                         (uint8_t)(((hash >> 8)  & 0x8F) + 25),
                         (uint8_t)(( hash        & 0x8F) + 60));
    pp_fill_vgrad(fb, x, y, sz, sz, c2, 0xFF0C0E12u);
    int cx = x + sz / 2, cy = y + sz / 2;
    pp_draw_circle_outline(fb, cx, cy, sz / 3, 2, c1);
    pp_draw_circle_outline(fb, cx, cy, sz / 6, 1, 0xFFFFFFFFu);
    pp_fill_rect(fb, x + 3, y + sz - 5, sz - 6, 2, c1);
    pp_rect_outline(fb, x, y, sz, sz, 0xFF282C34u);
}

/* =========================================================================
 * Official XDJ-AZ Scrolling Waveform Lane (edge-only beat ticks!)
 * ========================================================================= */
static void draw_scrolling_wf(pp_app *app, uint32_t *fb, int deck_idx,
                              int x, int y, int w, int h, int is_4d) {
    pp_deck *d = &app->decks[deck_idx];
    pp_fill_rect(fb, x, y, w, h, 0xFF000000u);

    int tick_h = is_4d ? 8 : 13;
    int wf_y = y + tick_h + 2;
    int wf_h = h - (tick_h * 2) - 4;
    if (wf_h < 20) wf_h = 20;
    int mid_y = wf_y + wf_h / 2;
    int max_amp = (wf_h / 2) - 2;
    if (max_amp < 6) max_amp = 6;
    /* Official XDJ-AZ playhead sits ~28% from left of waveform lane */
    int head_x = x + (w * 28) / 100;

    if (!d->loaded || d->total_frames == 0 || d->sample_rate == 0) {
        pp_aa_text_center(fb, &PP_AA_SM, x, y, w, h, "NO TRACK LOADED", 0xFF555960u);
        return;
    }

    double zoom_mul = 0.45 + (double)app->settings.wf_zoom * 0.25;
    double px_per_sec = 72.0 * zoom_mul;
    double cur_sec = d->pos_frames / (double)d->sample_rate;
    double bpm = d->bpm > 20.0 ? d->bpm : (d->native_bpm > 20.0 ? d->native_bpm : 120.0);
    double beat_sec = 60.0 / bpm;
    double first_beat_sec = (double)d->first_beat_ms / 1000.0;

    /* Subtle translucent amber loop region */
    if (d->loop_active && d->loop_out_frames > d->loop_in_frames) {
        double ls = (double)d->loop_in_frames / (double)d->sample_rate;
        double le = (double)d->loop_out_frames / (double)d->sample_rate;
        int lx0 = head_x + (int)((ls - cur_sec) * px_per_sec);
        int lx1 = head_x + (int)((le - cur_sec) * px_per_sec);
        if (lx0 < x) lx0 = x;
        if (lx1 > x + w) lx1 = x + w;
        if (lx1 > lx0) pp_fill_rect_a(fb, lx0, wf_y, lx1 - lx0, wf_h, 0xFFFF9500u, 56);
    }

    /* Edge-ONLY beat ticks (EXACT match to 02_waveform.jpg — NO grid lines over waveform!) */
    double vis_left_s = cur_sec - (double)(head_x - x) / px_per_sec;
    double vis_right_s = cur_sec + (double)(x + w - head_x) / px_per_sec;
    int b0 = (int)floor((vis_left_s - first_beat_sec) / beat_sec) - 1;
    int b1 = (int)ceil((vis_right_s - first_beat_sec) / beat_sec) + 1;
    for (int bi = b0; bi <= b1; bi++) {
        double bs = first_beat_sec + bi * beat_sec;
        int bx = head_x + (int)((bs - cur_sec) * px_per_sec);
        if (bx < x || bx >= x + w) continue;
        int mod4 = ((bi % 4) + 4) % 4;
        uint32_t tc = (mod4 == 0) ? 0xFFE03A2Eu : 0xFFC8CCD4u;
        int tw = (mod4 == 0) ? 2 : 1;
        pp_fill_rect(fb, bx, y + 2, tw, tick_h, tc);
        pp_fill_rect(fb, bx, y + h - tick_h - 2, tw, tick_h, tc);
        if (!is_4d && mod4 == 0 && bx > head_x + 30 && bx + 18 < x + w) {
            int bar_no = (bi / 4) + 1;
            if (bar_no > 0 && (bar_no % 4 == 0)) {
                char bn[8];
                snprintf(bn, sizeof(bn), "%d", bar_no);
                pp_aa_text(fb, &PP_AA_XS, bx + 5, y + h - tick_h - 3, bn, 0xFF9CA3AFu);
            }
        }
    }

    /* Dense smooth scrolling waveform (3-Band / RGB / Blue) */
    int step = app->settings.perf_fast_render ? 2 : 1;
    int wf_mode = app->settings.wf_mode;
    for (int px = 0; px < w; px += step) {
        double t_s = cur_sec + (double)((x + px) - head_x) / px_per_sec;
        if (t_s < 0.0) continue;
        pp_wf_sample smp = {0, 0, 0};
        if (d->wf_detail && d->wf_len > 0) {
            int si = (int)(t_s * (double)PP_WF_RATE_HZ);
            if (si < 0 || (size_t)si >= d->wf_len) continue;
            smp = d->wf_detail[si];
        } else {
            double dur_s = (double)d->total_frames / (double)d->sample_rate;
            if (t_s > dur_s || dur_s <= 0.0) continue;
            int oi = (int)((t_s / dur_s) * (double)PP_WF_OVERVIEW_PTS);
            if (oi < 0 || oi >= PP_WF_OVERVIEW_PTS) continue;
            smp = d->overview[oi];
        }
        int played = (x + px < head_x);
        if (wf_mode == PP_WF_3BAND) {
            int hl = (smp.low  * max_amp) / 25; if (hl > max_amp) hl = max_amp;
            int hm = (smp.mid  * max_amp) / 33; if (hm > max_amp) hm = max_amp;
            int hh = (smp.high * max_amp) / 44; if (hh > max_amp) hh = max_amp;
            uint32_t c_lo = played ? 0xFF003284u : 0xFF005EF0u;
            uint32_t c_md = played ? 0xFF7D4B10u : 0xFFD98218u;
            uint32_t c_hi = played ? 0xFFB8B2A6u : 0xFFF8F4EAu;
            if (hl > 0) pp_fill_rect(fb, x + px, mid_y - hl, step, hl * 2 + 1, c_lo);
            if (hm > 0) pp_fill_rect(fb, x + px, mid_y - hm, step, hm * 2 + 1, c_md);
            if (hh > 0) pp_fill_rect(fb, x + px, mid_y - hh, step, hh * 2 + 1, c_hi);
        } else if (wf_mode == PP_WF_BLUE) {
            int amp = ((smp.low + smp.mid + smp.high) * max_amp) / 58;
            if (amp > max_amp) amp = max_amp;
            if (amp < 1) continue;
            int hm = (amp * 64) / 100, hh = (amp * 28) / 100;
            pp_fill_rect(fb, x + px, mid_y - amp, step, amp * 2 + 1, played ? 0xFF002E7Bu : 0xFF0068FFu);
            if (hm > 0) pp_fill_rect(fb, x + px, mid_y - hm, step, hm * 2 + 1, played ? 0xFF1A5CB5u : 0xFF42B8FFu);
            if (hh > 0) pp_fill_rect(fb, x + px, mid_y - hh, step, hh * 2 + 1, played ? 0xFF9EB0C8u : 0xFFFFFFFFu);
        } else {
            int amp = ((smp.low + smp.mid + smp.high) * max_amp) / 58;
            if (amp > max_amp) amp = max_amp;
            if (amp < 1) continue;
            pp_fill_rect(fb, x + px, mid_y - amp, step, amp * 2 + 1, rgb_blend_sample(&smp, played));
            int core = (smp.high * max_amp) / 42;
            if (core > 1) pp_fill_rect(fb, x + px, mid_y - core, step, core * 2 + 1, played ? 0xFF95A8C0u : 0xFFF4F8FFu);
        }
    }

    /* Hot Cue markers */
    for (int i = 0; i < PP_MAX_HOTCUES; i++) {
        if (!d->hotcues[i].active) continue;
        double cs = (double)d->hotcues[i].pos_ms / 1000.0;
        int cx = head_x + (int)((cs - cur_sec) * px_per_sec);
        if (cx < x + 2 || cx >= x + w - 16) continue;
        uint32_t hc = d->hotcues[i].color ? d->hotcues[i].color : pp_hotcue_color(i);
        pp_fill_rect(fb, cx, y + tick_h, 1, h - tick_h * 2, hc);
        pp_fill_rect(fb, cx, y + 1, 13, 12, hc);
        char lbl[2] = { (char)('A' + i), '\0' };
        pp_aa_text_center(fb, &PP_AA_XS, cx, y, 13, 13, lbl, 0xFF000000u);
    }

    /* "42.4 Bars" countdown right above the playhead needle (EXACT 02_waveform.jpg!) */
    if (!is_4d) {
        double dur_s = (double)d->total_frames / (double)d->sample_rate;
        double rem_bars = (dur_s - cur_sec) / (beat_sec * 4.0);
        if (rem_bars < 0.0) rem_bars = 0.0;
        char btxt[24];
        snprintf(btxt, sizeof(btxt), "%.1f Bars", rem_bars);
        int btw = pp_aa_text_w(&PP_AA_XS, btxt);
        pp_fill_rect(fb, head_x - btw - 12, y + 1, btw + 8, 13, 0xFF000000u);
        pp_aa_text_right(fb, &PP_AA_XS, head_x - 8, y + 2, btxt, d->is_master ? 0xFFFF8811u : 0xFFD0D4DCu);
    }

    /* XDJ-AZ / XDJ-RX3 SLIP Mode Background Playhead & Span */
    int show_slip = (d->slip_active || d->censor_active || d->slip_paused ||
                     (d->slip_mode && fabs(d->slip_frames - d->pos_frames) > 1500.0));
    if (show_slip) {
        double slip_sec = d->slip_frames / (double)d->sample_rate;
        int sx = head_x + (int)((slip_sec - cur_sec) * px_per_sec);
        uint32_t slip_col = d->censor_active ? 0xFFFF2D55u : 0xFFFF3B30u;
        /* Subtle red/orange translucent span connecting live playhead to background slip head */
        int r0 = (sx < head_x) ? sx : head_x;
        int r1 = (sx < head_x) ? head_x : sx;
        if (r0 < x) r0 = x;
        if (r1 > x + w) r1 = x + w;
        if (r1 > r0) pp_fill_rect_a(fb, r0, wf_y, r1 - r0, wf_h, slip_col, 42);
        /* Red top/bottom accent frame while actively slipping */
        pp_fill_rect(fb, x, y, w, 2, slip_col);
        pp_fill_rect(fb, x, y + h - 2, w, 2, slip_col);
        if (sx >= x + 2 && sx < x + w - 2) {
            /* Visible ghost playhead needle + crisp SLIP flag above it */
            pp_fill_rect(fb, sx - 1, y, 2, h, slip_col);
            pp_fill_rect(fb, sx - 16, y + 1, 34, 13, slip_col);
            pp_aa_text_center(fb, &PP_AA_XS, sx - 16, y, 34, 14, d->censor_active ? "CEN" : "SLIP", 0xFFFFFFFFu);
        } else if (sx >= x + w - 2) {
            /* Off-screen right indicator (exact XDJ-AZ/CDJ-3000 behavior) */
            pp_fill_rect(fb, x + w - 58, y + 4, 54, 15, slip_col);
            pp_aa_text_center(fb, &PP_AA_XS, x + w - 58, y + 3, 54, 16, "SLIP >>", 0xFFFFFFFFu);
        } else {
            /* Off-screen left indicator */
            pp_fill_rect(fb, x + 4, y + 4, 54, 15, slip_col);
            pp_aa_text_center(fb, &PP_AA_XS, x + 4, y + 3, 54, 16, "<< SLIP", 0xFFFFFFFFu);
        }
    }

    /* Crisp white playhead line */
    pp_fill_rect(fb, head_x - 1, y, 2, h, 0xFFFFFFFFu);

    add_hit(app, x, y, w, h, PP_ACT_DECK_TOUCH_CUE, deck_idx);
}

/* =========================================================================
 * Overview Waveform Bar w/ Colored Bottom Phrase Strip + Top Hot Cue Flags
 * ========================================================================= */
static void draw_overview_bar(pp_app *app, uint32_t *fb, int deck_idx,
                              int x, int y, int w, int h, int show_flags) {
    pp_deck *d = &app->decks[deck_idx];
    pp_fill_rect(fb, x, y, w, h, 0xFF000000u);
    if (!d->loaded || d->total_frames == 0) {
        pp_fill_rect(fb, x, y + h - 2, w, 2, 0xFF333336u);
        return;
    }
    int flag_h = show_flags ? 13 : 0;
    int ph_h   = (h >= 34) ? 9 : 5;
    int wf_top = y + flag_h;
    int wf_bot = y + h - ph_h - 3;
    int wf_max = wf_bot - wf_top;
    if (wf_max < 8) wf_max = 8;

    double frac = d->pos_frames / (double)d->total_frames;
    if (frac < 0.0) frac = 0.0;
    if (frac > 1.0) frac = 1.0;
    int nx = x + (int)(frac * (w - 2));

    for (int i = 0; i < w; i++) {
        int oi = (i * PP_WF_OVERVIEW_PTS) / w;
        if (oi >= PP_WF_OVERVIEW_PTS) oi = PP_WF_OVERVIEW_PTS - 1;
        draw_layered_wf_col(fb, x + i, wf_bot, wf_max, &d->overview[oi], app->settings.wf_mode, (x + i) < nx);
    }

    /* Crisp white horizontal baseline separating overview & phrase strip (02_waveform.jpg!) */
    pp_fill_rect(fb, x, wf_bot + 1, w, 2, 0xFFD0D4DCu);

    /* Colored phrase strip along bottom edge */
    double dur_ms = (double)d->total_frames * 1000.0 / (d->sample_rate ? d->sample_rate : 44100.0);
    if (dur_ms > 1.0) {
        for (int i = 0; i < d->phrase_count; i++) {
            int px0 = x + (int)((double)d->phrases[i].start_ms * w / dur_ms);
            int px1 = x + (int)((double)d->phrases[i].end_ms * w / dur_ms);
            if (px1 > x + w) px1 = x + w;
            if (px1 > px0) pp_fill_rect(fb, px0, wf_bot + 4, px1 - px0 - 1, ph_h, pp_phrase_color(d->phrases[i].kind));
        }
        /* Hot Cue letter flags sitting neatly above the waveform */
        for (int i = 0; i < PP_MAX_HOTCUES; i++) {
            if (!d->hotcues[i].active) continue;
            int cx = x + (int)((double)d->hotcues[i].pos_ms * w / dur_ms);
            if (cx < x || cx >= x + w - 2) continue;
            uint32_t hc = d->hotcues[i].color ? d->hotcues[i].color : pp_hotcue_color(i);
            if (show_flags) {
                int fx = cx;
                if (fx > x + w - 12) fx = x + w - 12;
                pp_fill_rect(fb, fx, y, 11, 11, hc);
                char fl[2] = { (char)('A' + i), '\0' };
                pp_aa_text_center(fb, &PP_AA_XS, fx, y - 2, 11, 14, fl, 0xFF000000u);
            }
            pp_fill_rect(fb, cx, wf_top, 1, wf_bot - wf_top + 1, hc);
        }
    }

    /* XDJ-AZ / XDJ-RX3 SLIP background playhead on overview waveform */
    if (d->slip_active || d->censor_active || d->slip_paused ||
        (d->slip_mode && fabs(d->slip_frames - d->pos_frames) > 1500.0)) {
        double sfrac = d->slip_frames / (double)d->total_frames;
        if (sfrac < 0.0) sfrac = 0.0;
        if (sfrac > 1.0) sfrac = 1.0;
        int sx = x + (int)(sfrac * (w - 2));
        int r0 = (sx < nx) ? sx : nx;
        int r1 = (sx < nx) ? nx : sx;
        if (r1 > r0) pp_fill_rect_a(fb, r0, wf_top, r1 - r0, wf_bot - wf_top + 1, 0xFFFF3B30u, 52);
        pp_fill_rect(fb, sx, wf_top - 2, 2, wf_bot - wf_top + 6, 0xFFFF3B30u);
    }

    /* White playhead bar with small cue triangle at bottom */
    pp_fill_rect(fb, nx, wf_top - 2, 2, wf_bot - wf_top + 6, 0xFFFFFFFFu);
    add_hit(app, x, y, w, h, PP_ACT_DECK_SEEK, deck_idx);
}

/* =========================================================================
 * Official XDJ-AZ Top Status Bar (WAVEFORM view — 72px pure #000000!)
 * ========================================================================= */
static void draw_waveform_topbar(pp_app *app, uint32_t *fb, const pp_theme *th) {
    pp_fill_rect(fb, 0, 0, PP_SCREEN_W, 72, th->bg);
    pp_aa_text(fb, &PP_AA_LG, 18, 21, "WAVEFORM", th->text);

    /* XDJ-AZ top status/control strip matching hardware layout */
    int bx = 188, by = 19, bh = 34;

    /* [ 2 DECK | 4 DECK ] */
    int w1 = 122;
    pp_fill_rect(fb, bx, by, w1, bh, th->bg);
    pp_rect_outline(fb, bx, by, w1, bh, th->border);
    pp_fill_rect(fb, bx + w1 / 2, by + 7, 1, bh - 14, th->border);
    aa_btn(fb, app, bx + 1, by + 1, w1 / 2 - 2, bh - 2, "2 DECK", &PP_AA_XS,
           th->bg, 0, !app->settings.four_deck_view ? th->blue_txt : th->text_dim, 0, PP_ACT_TOGGLE_4DECK, 0);
    aa_btn(fb, app, bx + w1 / 2 + 1, by + 1, w1 / 2 - 2, bh - 2, "4 DECK", &PP_AA_XS,
           th->bg, 0, app->settings.four_deck_view ? th->blue_txt : th->text_dim, 0, PP_ACT_TOGGLE_4DECK, 1);
    bx += w1 + 4;

    /* [ 3-BAND | RGB | BLUE ] compact WF mode switch */
    aa_btn(fb, app, bx, by, 62, bh, wf_mode_name(app->settings.wf_mode), &PP_AA_XS,
           th->bg, th->border, th->blue_txt, 0, PP_ACT_TOGGLE_WFMODE, 0);
    bx += 66;

    /* [ SINGLE / CONT ] XDJ-AZ Play Mode */
    aa_btn(fb, app, bx, by, 62, bh, app->settings.play_mode_cont ? "CONT." : "SINGLE", &PP_AA_XS,
           th->bg, th->border, app->settings.play_mode_cont ? th->orange : th->blue_txt, 0, PP_ACT_SET_OPTION, 13);
    bx += 66;

    /* [ SMART CUE ] */
    aa_btn(fb, app, bx, by, 76, bh, "SMART CUE", &PP_AA_XS,
           th->bg, th->border, app->settings.smart_cue ? th->green : th->text_dim, 0, PP_ACT_SET_OPTION, 8);
    bx += 80;

    /* [ A.H.CUE ] Hot Cue Auto Load */
    aa_btn(fb, app, bx, by, 64, bh, "A.H.CUE", &PP_AA_XS,
           th->bg, th->border, app->settings.hotcue_autoload ? th->blue_txt : th->text_dim, 0, PP_ACT_SET_OPTION, 14);
    bx += 68;

    /* [ A. CUE ] */
    aa_btn(fb, app, bx, by, 54, bh, "A. CUE", &PP_AA_XS,
           th->bg, th->border, app->settings.auto_cue ? th->blue_txt : th->text_dim, 0, PP_ACT_SET_OPTION, 2);
    bx += 58;

    /* [ SHORTCUT ] quick XDJ-AZ menu */
    aa_btn(fb, app, bx, by, 76, bh, "SHORTCUT", &PP_AA_XS,
           th->bg, th->border, app->view == PP_VIEW_SHORTCUT ? th->blue_txt : th->text_dim, 0, PP_ACT_VIEW, PP_VIEW_SHORTCUT);
    bx += 80;

    /* [ BROWSE ] */
    aa_btn(fb, app, bx, by, 68, bh, pp_tr(app, "BROWSE", "LISTA"), &PP_AA_XS,
           th->bg, th->border, th->text_dim, 0, PP_ACT_VIEW, PP_VIEW_BROWSE);
    bx += 72;

    /* [ SHIFT ] touchscreen modifier for clearing pads */
    aa_btn(fb, app, bx, by, 48, bh, "SHIFT", &PP_AA_XS,
           app->shift_ui ? th->orange : th->bg, app->shift_ui ? th->orange : th->border,
           app->shift_ui ? 0xFF000000u : th->text_dim, 0, PP_ACT_SHIFT_UI, 0);
    bx += 52;

    /* [ MENU ] subtle box for utility/settings */
    aa_btn(fb, app, bx, by, 50, bh, "MENU", &PP_AA_XS,
           th->bg, th->border, th->text_dim, 0, PP_ACT_VIEW, PP_VIEW_SETTINGS);

    /* Right XDJ-AZ minimal status cluster: Globe, Wi-Fi, BT, 0:00:00, white (i) */
    pp_fill_rect(fb, 948, 22, 1, 28, th->border);
    draw_icon_globe(fb, 982, 36, th->text);
    draw_icon_wifi(fb, 1024, 36, th->text);
    draw_icon_bt(fb, 1060, 36, th->text);
    int rec_sec = (int)(app->now_ms / 1000ULL);
    char clk[16];
    snprintf(clk, sizeof(clk), "%d:%02d:%02d", rec_sec / 3600, (rec_sec / 60) % 60, rec_sec % 60);
    pp_aa_text(fb, &PP_AA_SM, 1110, 28, clk, th->text_dim);
    pp_fill_rect(fb, 1192, 22, 1, 28, th->border);
    draw_icon_info(fb, 1236, 36, th->text, th->bg);
    add_hit(app, 1212, 12, 48, 48, PP_ACT_VIEW, PP_VIEW_INFO);
    add_hit(app, 960, 14, 120, 44, PP_ACT_VIEW, PP_VIEW_DRIVES);
}

/* =========================================================================
 * Sub-view Navigation Bar (BROWSE / UTILITY / DRIVES / GRID)
 * ========================================================================= */
static void draw_utility_topbar(pp_app *app, uint32_t *fb, const pp_theme *th, const char *title) {
    pp_fill_rect(fb, 0, 0, PP_SCREEN_W, 56, th->panel);
    pp_fill_rect(fb, 0, 55, PP_SCREEN_W, 1, th->border);

    /* Back arrow box -> Perform */
    aa_btn(fb, app, 10, 10, 44, 36, "<", &PP_AA_MD, th->panel_hdr, th->border, th->text, 2, PP_ACT_VIEW, PP_VIEW_PERF);
    pp_aa_text(fb, &PP_AA_LG, 68, 13, title, th->text);

    /* Discreet nav boxes right */
    int rx = PP_SCREEN_W - 14;
    rx -= 72;
    aa_btn(fb, app, rx, 12, 72, 32, "ENGINEX", &PP_AA_XS, 0xFF331418u, th->red, 0xFFFF8882u, 2, PP_ACT_EXIT_TO_ENGINEX, 0);
    rx -= 58;
    aa_btn(fb, app, rx, 12, 52, 32, th->light ? pp_tr(app, "LIGHT", "JASNY") : pp_tr(app, "DARK", "CIEM."), &PP_AA_XS, th->btn_bg, th->border, th->text_dim, 2, PP_ACT_THEME_TOGGLE, 0);
    rx -= 62;
    aa_btn(fb, app, rx, 12, 56, 32, key_mode_name(app->settings.key_display_mode), &PP_AA_XS, th->btn_bg, th->border, th->blue_txt, 2, PP_ACT_KEY_MODE_CYCLE, 0);
    rx -= 68;
    aa_btn(fb, app, rx, 12, 62, 32, pp_tr(app, "SOURCE", "ZRODLO"), &PP_AA_XS,
           app->view == PP_VIEW_DRIVES ? th->blue : th->btn_bg, th->border,
           app->view == PP_VIEW_DRIVES ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_VIEW, PP_VIEW_DRIVES);
    rx -= 74;
    aa_btn(fb, app, rx, 12, 68, 32, pp_tr(app, "BROWSE", "LISTA"), &PP_AA_XS,
           app->view == PP_VIEW_BROWSE ? th->blue : th->btn_bg, th->border,
           app->view == PP_VIEW_BROWSE ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_VIEW, PP_VIEW_BROWSE);
    rx -= 88;
    aa_btn(fb, app, rx, 12, 82, 32, "WAVEFORM", &PP_AA_XS,
           app->view == PP_VIEW_PERF ? th->blue : th->btn_bg, th->border,
           app->view == PP_VIEW_PERF ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_VIEW, PP_VIEW_PERF);
}

/* =========================================================================
 * Left Deck Strip (1:1 02_waveform.jpg: 2 stacked matte cards w/ blue header)
 * ========================================================================= */
static void draw_left_deck_info(pp_app *app, uint32_t *fb, const pp_theme *th, int y, int h) {
    int rw = 172;
    if (app->settings.four_deck_view) {
        int card_h = (h - 9) / 4;
        for (int di = 0; di < 4; di++) {
            pp_deck *d = &app->decks[di];
            int cy = y + di * (card_h + 3);
            int ch = (di == 3) ? (h - di * (card_h + 3)) : card_h;
            int active_blue = (di == app->active_left_deck || di == app->active_right_deck);

            pp_fill_rect(fb, 0, cy, rw, ch, th->panel);
            pp_rect_outline(fb, 0, cy, rw, ch, th->border);
            pp_fill_rect(fb, 1, cy + 1, rw - 2, 22, th->panel_hdr);
            pp_fill_rect(fb, 1, cy + 1, 18, 22, active_blue ? th->blue : th->text_mute);

            char hdr[16];
            snprintf(hdr, sizeof(hdr), "DECK %d", di + 1);
            pp_aa_text(fb, &PP_AA_SMB, 25, cy + 4, hdr, active_blue ? th->blue_txt : th->text_dim);

            const char *src_lbl = "USB1";
            if (d->loaded && d->track_id < (uint32_t)app->track_count) {
                int drv = app->tracks[d->track_id].drive_idx;
                if (drv >= 0 && drv < app->drive_count) src_lbl = pp_drive_kind_label(app->drives[drv].kind);
            }
            char kf[16];
            pp_format_key(d->key_str[0] ? d->key_str : "--", app->settings.key_display_mode, kf, sizeof(kf));
            pp_aa_text(fb, &PP_AA_XS, 10, cy + 32, src_lbl, th->text_dim);
            pp_aa_text(fb, &PP_AA_SM, 10, cy + 50, kf, th->text);
            if (d->slip_mode || d->censor_active)
                pp_aa_text_right(fb, &PP_AA_XS, rw - 42, cy + 52, "SLIP", d->slip_active || d->censor_active ? th->red : th->orange);
            pp_aa_text_right(fb, &PP_AA_SM, rw - 10, cy + 50, d->quantize ? "Q 1" : "Q -", d->quantize ? th->red : th->text_mute);
            aa_btn(fb, app, rw - 26, cy + 2, 22, 20, "^", &PP_AA_XS, th->panel_hdr, th->border, th->text_dim, 1, PP_ACT_VIEW, PP_VIEW_DRIVES);
        }
        return;
    }

    int card_h = (h - 6) / 2;
    for (int slot = 0; slot < 2; slot++) {
        int di = (slot == 0) ? app->active_left_deck : app->active_right_deck;
        pp_deck *d = &app->decks[di];
        int cy = y + slot * (card_h + 6);
        int ch = (slot == 1) ? (h - slot * (card_h + 6)) : card_h;

        pp_fill_rect(fb, 0, cy, rw, ch, th->panel);
        pp_rect_outline(fb, 0, cy, rw, ch, th->border);

        /* Header stripe: blue left cap + DECK 1/2 + eject triangle */
        pp_fill_rect(fb, 1, cy + 1, rw - 2, 24, th->panel_hdr);
        pp_fill_rect(fb, 1, cy + 1, 18, 24, th->blue);
        char hdr[16];
        snprintf(hdr, sizeof(hdr), "DECK %d", di + 1);
        pp_aa_text(fb, &PP_AA_SMB, 25, cy + 5, hdr, th->blue_txt);
        aa_btn(fb, app, rw - 28, cy + 2, 24, 22, "^", &PP_AA_XS, th->panel_hdr, th->border, th->text_dim, 1, PP_ACT_VIEW, PP_VIEW_DRIVES);

        /* Row 1: USB icon + USB1 / SATA */
        int r1 = cy + 38;
        draw_icon_usb(fb, 12, r1, th->text);
        const char *src_lbl = "USB1";
        if (d->loaded && d->track_id < (uint32_t)app->track_count) {
            int drv = app->tracks[d->track_id].drive_idx;
            if (drv >= 0 && drv < app->drive_count) src_lbl = pp_drive_kind_label(app->drives[drv].kind);
        }
        pp_aa_text(fb, &PP_AA_MD, 36, r1 - 2, src_lbl, th->text);

        /* Row 2: KEY + Ebm/8A + right key-shift button */
        int r2 = cy + 74;
        pp_fill_rect(fb, 6, r2 - 6, rw - 12, 1, th->border);
        pp_aa_text(fb, &PP_AA_XS, 12, r2 + 6, "KEY", th->text_mute);
        char kf[16];
        pp_format_key(d->key_str[0] ? d->key_str : "--", app->settings.key_display_mode, kf, sizeof(kf));
        pp_aa_text(fb, &PP_AA_MD, 48, r2 + 1, kf, th->text);
        aa_btn(fb, app, rw - 34, r2 - 2, 26, 26, ">", &PP_AA_XS, th->btn_bg, th->border, th->text, 1, PP_ACT_DECK_KEY_SHIFT, di * 100 + (d->key_shift + 1 + 12));

        /* Row 3: BEAT JUMP (live configurable size, default 4!) */
        int r3 = cy + 112;
        pp_fill_rect(fb, 6, r3 - 6, rw - 12, 1, th->border);
        pp_aa_text(fb, &PP_AA_XS, 12, r3, "BEAT", th->text_mute);
        pp_aa_text(fb, &PP_AA_XS, 12, r3 + 11, "JUMP", th->text_mute);
        char bjtxt[12];
        if (d->beatjump_beats < 0.9) snprintf(bjtxt, sizeof(bjtxt), "1/2");
        else snprintf(bjtxt, sizeof(bjtxt), "%.0f", d->beatjump_beats);
        pp_aa_text(fb, &PP_AA_MD, 50, r3 + 2, bjtxt, th->text);
        add_hit(app, 8, r3 - 4, rw - 16, 32, PP_ACT_BEATJUMP_SIZE, di);

        /* Row 4: Red Q + Quantize value + XDJ-AZ SLIP pill */
        int r4 = cy + 152;
        pp_fill_rect(fb, 6, r4 - 6, rw - 12, 1, th->border);
        pp_aa_text(fb, &PP_AA_SMB, 12, r4 + 3, "Q", d->quantize ? th->red : th->text_mute);
        pp_aa_text(fb, &PP_AA_MD, 48, r4, d->quantize ? "1" : "-", d->quantize ? th->red : th->text_mute);
        if (d->slip_mode || d->censor_active) {
            uint32_t sbg = (d->slip_active || d->censor_active) ? 0xFFFF3B30u : th->orange;
            pp_fill_rect(fb, rw - 64, r4 + 2, 54, 18, sbg);
            pp_aa_text_center(fb, &PP_AA_XS, rw - 64, r4 + 1, 54, 20, d->censor_active ? "CEN" : "SLIP",
                              (d->slip_active || d->censor_active) ? 0xFFFFFFFFu : 0xFF000000u);
        }
    }
}

/* =========================================================================
 * Dual Right BEAT FX 1 & BEAT FX 2 Cards (Prime 4 Gen 1 Left/Right OLEDs!)
 * ========================================================================= */
static void draw_single_beat_fx_card(pp_app *app, uint32_t *fb, const pp_theme *th,
                                     int unit, int x, int y, int w, int h) {
    pp_mixer *mx = &app->mixer;
    pp_deck *md = &app->decks[app->master_deck & 3];
    double fx_bpm = (mx->tap_bpm > 30.0) ? mx->tap_bpm : (md->bpm > 20.0 ? md->bpm : 128.0);

    int mode   = (unit == 0) ? mx->bfx_mode     : mx->bfx2_mode;
    int on     = (unit == 0) ? mx->bfx_on       : mx->bfx2_on;
    int bidx   = (unit == 0) ? mx->bfx_beat_idx : mx->bfx2_beat_idx;
    float xpad = (unit == 0) ? mx->bfx_xpad_x   : mx->bfx2_xpad_x;
    double ms  = (60000.0 / fx_bpm) * bfx_beat_val(bidx);

    int act_mode = (unit == 0) ? PP_ACT_BFX_MODE     : PP_ACT_BFX2_MODE;
    int act_tog  = (unit == 0) ? PP_ACT_BFX_TOGGLE   : PP_ACT_BFX2_TOGGLE;
    int act_dec  = (unit == 0) ? PP_ACT_BFX_BEAT_DEC : PP_ACT_BFX2_BEAT_DEC;
    int act_inc  = (unit == 0) ? PP_ACT_BFX_BEAT_INC : PP_ACT_BFX2_BEAT_INC;
    int act_xpad = (unit == 0) ? PP_ACT_BFX_XPAD     : PP_ACT_BFX2_XPAD;

    pp_fill_rect(fb, x, y, w, h, th->bg);
    pp_rect_outline(fb, x, y, w, h, on ? th->blue : th->border);

    /* #28282B BEAT FX 1 / BEAT FX 2 header + OLED L/R indicator */
    pp_fill_rect(fb, x + 1, y + 1, w - 2, 20, th->panel_hdr);
    pp_aa_text(fb, &PP_AA_XS, x + 8, y + 5, unit == 0 ? "BEAT FX 1" : "BEAT FX 2", th->text);
    pp_aa_text_right(fb, &PP_AA_XS, x + w - 7, y + 5, unit == 0 ? "OLED L" : "OLED R", on ? th->blue_txt : th->text_mute);

    /* BPM readout + compact AUTO pill */
    char bbuf[16];
    snprintf(bbuf, sizeof(bbuf), "%.1f", fx_bpm);
    pp_aa_text(fb, &PP_AA_MD, x + 10, y + 25, bbuf, th->text);
    pp_fill_rrect(fb, x + w - 48, y + 27, 40, 14, 2, th->text);
    pp_aa_text_center(fb, &PP_AA_XS, x + w - 48, y + 26, 40, 16, "AUTO", th->bg);

    /* Big FX Name button (tap cycles 18 Beat FX; highlights blue when ON) */
    aa_btn(fb, app, x + 6, y + 50, w - 12, 30, pp_bfx_name(mode), &PP_AA_MD,
           on ? th->blue : th->bg, on ? th->blue : th->border,
           on ? 0xFFFFFFFFu : th->text, 2, act_mode, 1);

    /* Spacious 3-slot beat fraction strip: [ prev | [ cur ] | next ] */
    int bi_prev = bidx > 0 ? bidx - 1 : 0;
    int bi_next = bidx < 8 ? bidx + 1 : 8;
    int sw = (w - 4) / 3;
    int sy = y + 84, sh = 30;
    aa_btn(fb, app, x + 2,          sy, sw, sh, bfx_beat_label(bi_prev), &PP_AA_SM, th->bg, th->border, th->text_dim, 0, act_dec, 0);
    aa_btn(fb, app, x + 2 + sw,     sy, sw, sh, bfx_beat_label(bidx),    &PP_AA_SM, on ? th->blue : th->panel_sel, th->border, 0xFFFFFFFFu, 0, act_tog, 0);
    aa_btn(fb, app, x + 2 + sw * 2, sy, w - 4 - sw * 2, sh, bfx_beat_label(bi_next), &PP_AA_SM, th->bg, th->border, th->text_dim, 0, act_inc, 0);

    /* TIME + ms */
    pp_aa_text(fb, &PP_AA_XS, x + 10, y + 122, "TIME", th->text_mute);
    char msbuf[20];
    snprintf(msbuf, sizeof(msbuf), "%.0f ms", ms);
    pp_aa_text_right(fb, &PP_AA_SMB, x + w - 10, y + 120, msbuf, th->text);

    /* Clean cyan X-PAD PARAMETER bar + minimal tick ruler */
    int bar_y = y + h - 30;
    uint32_t xp_bg = (app->settings.theme_mode == PP_THEME_LIGHT) ? 0xFF5A6576u : th->panel_hdr;
    pp_fill_rect(fb, x + 4, bar_y, w - 8, 13, xp_bg);
    int fw = (int)((float)(w - 8) * (xpad < 0.0f ? 0.0f : (xpad > 1.0f ? 1.0f : xpad)));
    if (fw < 8) fw = 8;
    pp_fill_rect(fb, x + 4, bar_y, fw, 13, th->cyan);
    pp_aa_text_center(fb, &PP_AA_XS, x + 4, bar_y, w - 8, 13, "X-PAD BEAT", 0xFFFFFFFFu);

    static const char *const rul[6] = { "1/16", "1/8", "1/4", "1/2", "3/4", "1" };
    int rw_seg = (w - 8) / 6;
    for (int i = 0; i < 6; i++) {
        int rx = x + 4 + i * rw_seg;
        if (i > 0) pp_fill_rect(fb, rx, bar_y + 14, 1, 10, th->border);
        pp_aa_text_center(fb, &PP_AA_XS, rx, bar_y + 13, rw_seg, 13, rul[i], th->text_dim);
    }
    add_hit(app, x + 4, bar_y, w - 8, 26, act_xpad, 0);
}

static void draw_right_beat_fx(pp_app *app, uint32_t *fb, const pp_theme *th, int x, int y, int w, int h) {
    int btn_area = 44;
    int gap = 8;
    int avail = h - btn_area - gap;
    int c1_h = avail / 2;
    int c2_h = avail - c1_h;

    if (c1_h >= 150) {
        draw_single_beat_fx_card(app, fb, th, 0, x, y, w, c1_h);
        draw_single_beat_fx_card(app, fb, th, 1, x, y + c1_h + gap, w, c2_h);
    } else {
        /* Compact mode when bottom drawer is open: show active FX1 card cleanly */
        draw_single_beat_fx_card(app, fb, th, 0, x, y, w, h - btn_area);
    }

    /* Bottom Zoom (blue outline!) + Grid (plain!) buttons exactly like 02_waveform.jpg */
    int zy = y + h - 38;
    aa_btn(fb, app, x + 8,  zy, 78, 34, "ZOOM", &PP_AA_SMB, th->bg, th->blue, th->blue_txt, 1, PP_ACT_ZOOM_IN, 0);
    aa_btn(fb, app, x + 94, zy, 76, 34, "GRID", &PP_AA_SMB, th->bg, 0, th->text_dim, 1, PP_ACT_GRID_OPEN, app->master_deck);
}

/* =========================================================================
 * Compact HOT CUE 2x4 Label Strip (above 2x2 lower deck grid — 02_waveform.jpg!)
 * ========================================================================= */
static void draw_hotcue_label_grid(pp_app *app, uint32_t *fb, const pp_theme *th,
                                   int deck_idx, int x, int y, int w) {
    pp_deck *d = &app->decks[deck_idx];
    pp_fill_rect(fb, x, y + 6, (w - 92) / 2, 1, th->border);
    pp_aa_text_center(fb, &PP_AA_XS, x + (w - 92) / 2, y - 1, 92, 14, "HOT CUE", th->text_mute);
    pp_fill_rect(fb, x + (w + 92) / 2, y + 6, (w - 92) / 2, 1, th->border);

    int cw = (w - 12) / 4;
    static const char *const hnames[8] = {
        "Intro", "Phase A 1", "Phase A 2", "Break 1",
        "After break", "Phase B 2", "Build", "After build"
    };
    for (int i = 0; i < 8; i++) {
        int col = i % 4, row = i / 4;
        int cx = x + col * (cw + 4);
        int cy = y + 14 + row * 24;
        int active = d->hotcues[i].active;
        uint32_t hc = active ? (d->hotcues[i].color ? d->hotcues[i].color : pp_hotcue_color(i)) : th->text_mute;

        pp_fill_rect(fb, cx, cy, cw, 20, th->panel);
        pp_fill_rect(fb, cx + 1, cy + 2, 16, 16, hc);
        char letter[2] = { (char)('A' + i), '\0' };
        pp_aa_text_center(fb, &PP_AA_XS, cx + 1, cy + 1, 16, 18, letter, 0xFF000000u);
        const char *hlabel = active ? (d->hotcues[i].label[0] ? d->hotcues[i].label : hnames[i]) : "--:--";
        pp_aa_text_clip(fb, &PP_AA_XS, cx + 22, cy + 3, cw - 26, hlabel, active ? th->text : th->text_dim);
        add_hit(app, cx, cy, cw, 20, PP_ACT_DECK_HOTCUE, deck_idx * 10 + i);
    }
}

/* =========================================================================
 * Official XDJ-AZ 2x2 Lower Deck Card (1:1 02_waveform.jpg!)
 * ========================================================================= */
static void draw_xdj_deck_row(pp_app *app, uint32_t *fb, const pp_theme *th,
                              int deck_idx, int x, int y, int w, int h) {
    pp_deck *d = &app->decks[deck_idx];
    int tall = (h >= 150);
    int is_blue = (deck_idx < 2);
    uint32_t badge_bg = is_blue ? th->blue : 0xFF666A70u;
    uint32_t badge_fg = is_blue ? 0xFFFFFFFFu : 0xFF101318u;

    pp_fill_rect(fb, x, y, w, h, th->bg);
    pp_rect_outline(fb, x, y, w, h, th->border);

    /* Title header bar */
    pp_fill_rect(fb, x + 1, y + 1, w - 2, 30, th->panel);
    pp_fill_rect(fb, x + 1, y + 1, 44, 30, badge_bg);
    pp_aa_text_center(fb, &PP_AA_XS, x + 1, y + 1, 44, 13, "DECK", badge_fg);
    char dn[4];
    snprintf(dn, sizeof(dn), "%d", deck_idx + 1);
    pp_aa_text_center(fb, &PP_AA_MD, x + 1, y + 12, 44, 18, dn, badge_fg);

    draw_icon_note(fb, x + 52, y + 10, th->text_dim);
    char ta[PP_STR_MAX];
    pp_ascii_fold(d->loaded ? d->title : "Not Loaded", ta, sizeof(ta));
    pp_aa_text_clip(fb, &PP_AA_MD, x + 70, y + 6, w - 230, ta, th->text);

    if (d->slip_mode || d->censor_active) {
        int s_act = (d->slip_active || d->censor_active);
        int sx_b = x + w - (tall ? 132 : 224);
        pp_fill_rect(fb, sx_b, y + 5, 50, 22, s_act ? 0xFFFF3B30u : th->orange);
        pp_aa_text_center(fb, &PP_AA_XS, sx_b, y + 5, 50, 22, d->censor_active ? "CENS" : "SLIP",
                          s_act ? 0xFFFFFFFFu : 0xFF000000u);
    }
    if (d->playing) {
        pp_fill_rect(fb, x + w - (tall ? 76 : 168), y + 5, 62, 22, th->red);
        pp_aa_text_center(fb, &PP_AA_XS, x + w - (tall ? 76 : 168), y + 5, 62, 22, "ON AIR", 0xFFFFFFFFu);
    }
    add_hit(app, x + 1, y + 1, w - (tall ? 140 : 230), 30, PP_ACT_DECK_PLAY, deck_idx);

    double pos_s = d->sample_rate ? d->pos_frames / (double)d->sample_rate : 0.0;
    double dur_s = d->sample_rate ? (double)d->total_frames / (double)d->sample_rate : 0.0;
    double disp_s = d->time_remain ? (dur_s - pos_s) : pos_s;
    if (disp_s < 0.0) disp_s = 0.0;
    char tbuf[16];
    fmt_time(disp_s, 0, tbuf, sizeof(tbuf));
    int ms_val = (int)((disp_s - floor(disp_s)) * 1000.0);
    if (ms_val < 0) ms_val = 0;
    if (ms_val > 999) ms_val = 999;
    char msbuf[8];
    snprintf(msbuf, sizeof(msbuf), ".%03d", ms_val);

    char bbuf[16], pstr[16];
    snprintf(bbuf, sizeof(bbuf), "%.1f", d->bpm);
    snprintf(pstr, sizeof(pstr), "%+.2f%%", d->pitch_pct);
    int is_wide = (d->tempo_range >= 3);
    uint32_t bbd = d->is_master ? th->orange : th->text_dim;
    uint32_t btx = d->is_master ? th->orange : th->text;

    if (tall) {
        /* 1:1 XDJ-AZ / XDJ-RX3 2-Deck Card:
         * Row 1: Header (DECK | Title | ON AIR)
         * Row 2: Horizontal Info Strip (TRACK 01 | REMAIN/TIME 03:44.123 | TEMPO +0.00% | BPM MASTER 128.0)
         * Row 3: FULL-WIDTH STRETCHED overview waveform (612px wide!)
         * Row 4: Sleek quick transport micro-buttons */
        int iy = y + 34, ih = 66;
        pp_fill_rect(fb, x + 1, iy - 2, w - 2, ih + 4, th->bpm_box_bg);
        pp_fill_rect(fb, x + 1, iy + ih + 2, w - 2, 1, th->border);

        /* TRACK ## column + red QUANTIZE pill */
        pp_aa_text(fb, &PP_AA_XS, x + 10, iy + 2, "TRACK", th->text_dim);
        char trknum[8];
        snprintf(trknum, sizeof(trknum), "%02d", (int)((d->track_id % 99) + 1));
        pp_aa_text(fb, &PP_AA_LG, x + 10, iy + 18, trknum, th->text);
        if (d->quantize) {
            pp_fill_rect(fb, x + 8, iy + 48, 66, 13, th->red);
            pp_aa_text_center(fb, &PP_AA_XS, x + 8, iy + 47, 66, 15, "QUANTIZE", 0xFFFFFFFFu);
        }
        pp_fill_rect(fb, x + 78, iy + 6, 1, ih - 12, th->border);

        /* REMAIN / TIME + huge MM:SS + .XXX ms (tap toggles REMAIN <-> ELAPSED!) */
        pp_aa_text(fb, &PP_AA_XS, x + 88, iy + 2, d->time_remain ? "REMAIN / TIME" : "ELAPSED / TIME", th->text_dim);
        pp_aa_text(fb, &PP_AA_XL, x + 86, iy + 18, tbuf, th->text);
        pp_aa_text(fb, &PP_AA_SM, x + 224, iy + 36, msbuf, th->text_dim);
        add_hit(app, x + 80, iy, 200, ih, PP_ACT_TIME_MODE, deck_idx);
        pp_fill_rect(fb, x + 292, iy + 6, 1, ih - 12, th->border);

        /* TEMPO column */
        pp_aa_text(fb, &PP_AA_XS, x + 306, iy + 2, "TEMPO", th->text_dim);
        pp_aa_text_right(fb, &PP_AA_XS, x + 464, iy + 2, pp_tempo_range_label(d->tempo_range), is_wide ? th->red : th->green);
        pp_aa_text(fb, &PP_AA_LG, x + 306, iy + 20, pstr, th->text);
        if (d->master_tempo) pp_aa_text(fb, &PP_AA_XS, x + 306, iy + 49, "MT", th->blue_txt);
        if (d->slip_mode)    pp_aa_text(fb, &PP_AA_XS, x + 334, iy + 49, "SLIP", th->orange);
        if (d->loop_active)  pp_aa_text(fb, &PP_AA_XS, x + 372, iy + 49, "LOOP", th->orange);
        if (app->settings.emergency_loop) pp_aa_text(fb, &PP_AA_XS, x + 414, iy + 49, "E-LP", th->green);
        pp_fill_rect(fb, x + 476, iy + 6, 1, ih - 12, th->border);

        /* BPM / MASTER box (exact XDJ-AZ look!) */
        int bx = x + w - 140, bw_box = 132, bh_box = 58;
        pp_fill_rect(fb, bx, iy + 4, bw_box, bh_box, th->bg);
        pp_rect_outline(fb, bx, iy + 4, bw_box, bh_box, bbd);
        pp_aa_text(fb, &PP_AA_XS, bx + 8, iy + 8, "BPM", d->is_master ? th->orange : th->text_dim);
        if (d->is_master) {
            pp_fill_rect(fb, bx + 62, iy + 6, 66, 16, th->orange);
            pp_aa_text_center(fb, &PP_AA_XS, bx + 62, iy + 5, 66, 18, "MASTER", 0xFF000000u);
        }
        pp_aa_text_right(fb, &PP_AA_XL, bx + bw_box - 8, iy + 20, bbuf, btx);

        /* FULL-WIDTH STRETCHED overview waveform across entire 2-Deck card! (612px wide!) */
        int ov_x = x + 8;
        int ov_y = iy + ih + 8;
        int ov_w = w - 16;
        int ov_h = h - (ov_y - y) - 46;
        if (ov_w > 120 && ov_h > 36) {
            draw_overview_bar(app, fb, deck_idx, ov_x, ov_y, ov_w, ov_h, 1);
        }

        /* Bottom quick transport micro-buttons cleanly aligned under full-width waveform */
        int ty = y + h - 38;
        aa_btn(fb, app, x + 8,   ty, 54, 29, d->playing ? "PAUSE" : "PLAY", &PP_AA_XS, d->playing ? th->green : th->btn_bg, th->border, d->playing ? 0xFF000000u : th->text, 2, PP_ACT_DECK_PLAY, deck_idx);
        aa_btn(fb, app, x + 66,  ty, 48, 29, "SYNC", &PP_AA_XS, d->sync_on ? th->blue : th->btn_bg, th->border, d->sync_on ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_DECK_SYNC, deck_idx);
        aa_btn(fb, app, x + 118, ty, 36, 29, "MT", &PP_AA_XS, d->master_tempo ? th->blue : th->btn_bg, th->border, d->master_tempo ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_DECK_MT, deck_idx);
        aa_btn(fb, app, x + 158, ty, 44, 29, "SLIP", &PP_AA_XS,
               (d->slip_active || d->censor_active) ? 0xFFFF3B30u : (d->slip_mode ? th->orange : th->btn_bg),
               (d->slip_active || d->censor_active) ? 0xFFFF3B30u : th->border,
               (d->slip_active || d->censor_active) ? 0xFFFFFFFFu : (d->slip_mode ? 0xFF000000u : th->text_dim),
               2, PP_ACT_DECK_SLIP, deck_idx);
        aa_btn(fb, app, x + 206, ty, 52, 29, "K-SYN", &PP_AA_XS, th->btn_bg, th->border, th->blue_txt, 2, PP_ACT_DECK_KEY_SYNC, deck_idx);
        aa_btn(fb, app, x + 262, ty, 54, 29, d->loop_active ? "LP ON" : "LOOP", &PP_AA_XS, d->loop_active ? th->orange : th->btn_bg, th->border, d->loop_active ? 0xFF000000u : th->text_dim, 2, PP_ACT_DECK_LOOP_TOGGLE, deck_idx);
        aa_btn(fb, app, x + 320, ty, 66, 29, "CENSOR", &PP_AA_XS, d->censor_active ? th->red : th->btn_bg, th->border, d->censor_active ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_DECK_CENSOR, deck_idx);
        aa_btn(fb, app, x + 390, ty, 56, 29, "BKSPN", &PP_AA_XS, th->btn_bg, th->orange, th->orange, 2, PP_ACT_DECK_BACKSPIN, deck_idx);
        aa_btn(fb, app, x + 450, ty, 56, 29, "M.CUE", &PP_AA_XS, th->btn_bg, th->border, th->text_dim, 2, PP_ACT_MEM_CUE_ADD, deck_idx);
        aa_btn(fb, app, x + w - 110, ty, 102, 29, "MASTER", &PP_AA_XS, d->is_master ? th->orange : th->btn_bg, d->is_master ? th->orange : th->border, d->is_master ? 0xFF000000u : th->text_dim, 2, PP_ACT_DECK_MASTER, deck_idx);
    } else {
        /* Compact 4-Deck card (2x2 grid) */
        int bx = x + w - 100, bw_box = 98, bh_box = 56;
        pp_fill_rect(fb, bx, y + 1, bw_box, bh_box, th->bpm_box_bg);
        pp_rect_outline(fb, bx, y + 1, bw_box, bh_box, bbd);
        pp_aa_text(fb, &PP_AA_XS, bx + 6, y + 4, "BPM", d->is_master ? th->orange : th->text_dim);
        if (d->is_master) {
            pp_fill_rect(fb, bx + 36, y + 2, 60, 15, th->orange);
            pp_aa_text_center(fb, &PP_AA_XS, bx + 36, y + 1, 60, 16, "MASTER", 0xFF000000u);
        }
        pp_aa_text_right(fb, &PP_AA_LG, bx + bw_box - 6, y + 20, bbuf, btx);

        pp_aa_text(fb, &PP_AA_XS, bx + 8, y + 66, "Q", d->quantize ? th->red : th->text_mute);
        pp_aa_text_right(fb, &PP_AA_XS, bx + bw_box - 6, y + 66, pp_tempo_range_label(d->tempo_range), is_wide ? th->red : th->green);
        pp_aa_text_center(fb, &PP_AA_XS, bx, y + 86, bw_box, 18, pstr, th->text_dim);

        pp_aa_text(fb, &PP_AA_XS, x + 10, y + 40, d->time_remain ? "REMAIN / TIME" : "ELAPSED / TIME", th->text_dim);
        pp_aa_text(fb, &PP_AA_LG, x + 8, y + 58, tbuf, th->text);
        add_hit(app, x + 2, y + 34, 114, h - 36, PP_ACT_TIME_MODE, deck_idx);

        int ov_x = x + 124;
        int ov_w = (bx - 8) - ov_x;
        int ov_h = h - 46;
        if (ov_w > 60 && ov_h > 30) {
            draw_overview_bar(app, fb, deck_idx, ov_x, y + 38, ov_w, ov_h, 1);
        }
    }
}

/* =========================================================================
 * Toggleable Bottom Drawer (COLOR FX / HEADPHONES / MIC 1&2 / PADS / MASTER)
 * ========================================================================= */
static void draw_mixer_pad_drawer(pp_app *app, uint32_t *fb, const pp_theme *th, int y, int h) {
    pp_mixer *mx = &app->mixer;
    int di = app->active_left_deck;
    pp_deck *d = &app->decks[di];
    pp_fill_rect(fb, 0, y, PP_SCREEN_W, h, th->panel);
    pp_fill_rect(fb, 0, y, PP_SCREEN_W, 2, th->blue);

    int ry = y + 8;
    aa_btn(fb, app, 8, ry, 92, 26, pp_cfx_name(mx->cfx_mode), &PP_AA_XS,
           mx->cfx_on ? th->blue : th->btn_bg, mx->cfx_on ? th->blue_txt : th->border,
           0xFFFFFFFFu, 2, PP_ACT_CFX_MODE, 1);
    aa_btn(fb, app, 104, ry, 42, 26, mx->cfx_on ? "ON" : "OFF", &PP_AA_XS,
           mx->cfx_on ? th->orange : th->btn_bg, th->border,
           mx->cfx_on ? 0xFF000000u : th->text_dim, 2, PP_ACT_CFX_TOGGLE, 0);
    pp_fill_rect(fb, 152, ry + 5, 92, 16, th->bg);
    pp_fill_rect(fb, 153, ry + 6, (int)(mx->cfx_param * 90), 14, th->cyan);
    pp_rect_outline(fb, 152, ry + 5, 92, 16, th->border);
    add_hit(app, 152, ry, 92, 26, PP_ACT_CFX_PARAM, 0);

    int hx = 260;
    for (int i = 0; i < 4; i++) {
        char lbl[4];
        snprintf(lbl, sizeof(lbl), "%d", i + 1);
        aa_btn(fb, app, hx + i * 30, ry, 26, 26, lbl, &PP_AA_XS,
               mx->pfl[i] ? th->orange : th->btn_bg, th->border,
               mx->pfl[i] ? 0xFF000000u : th->text_dim, 2, PP_ACT_HP_OPT, 10 + i);
    }
    aa_btn(fb, app, hx + 124, ry, 52, 26, mx->split_cue ? "SPLIT" : "STER", &PP_AA_XS,
           mx->split_cue ? th->blue : th->btn_bg, th->border,
           mx->split_cue ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_HP_OPT, 0);
    char mbuf[20];
    snprintf(mbuf, sizeof(mbuf), "MIX %d%%", (int)(mx->cue_mix * 100));
    aa_btn(fb, app, hx + 180, ry, 62, 26, mbuf, &PP_AA_XS, th->btn_bg, th->border, th->text_dim, 2, PP_ACT_HP_OPT, 2);

    int mcx = 516;
    aa_btn(fb, app, mcx, ry, 48, 26, "MIC1", &PP_AA_XS, mx->mic_on[0] ? th->red : th->btn_bg, th->border, mx->mic_on[0] ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_MIC_OPT, 0);
    aa_btn(fb, app, mcx + 52, ry, 48, 26, "MIC2", &PP_AA_XS, mx->mic_on[1] ? th->red : th->btn_bg, th->border, mx->mic_on[1] ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_MIC_OPT, 1);
    aa_btn(fb, app, mcx + 104, ry, 54, 26, mx->mic_talkover ? "TALK" : "T-OFF", &PP_AA_XS, mx->mic_talkover ? th->orange : th->btn_bg, th->border, mx->mic_talkover ? 0xFF000000u : th->text_dim, 2, PP_ACT_MIC_OPT, 2);

    int vx = 696;
    pp_aa_text(fb, &PP_AA_XS, vx, ry + 6, "MST", th->text_mute);
    for (int ch_i = 0; ch_i < 2; ch_i++) {
        float lvl = (ch_i == 0) ? mx->master_meter_l : mx->master_meter_r;
        int my = ry + 4 + ch_i * 10;
        for (int s = 0; s < 24; s++) {
            uint32_t c = (s >= 20) ? th->red : (s >= 16 ? th->orange : th->green);
            if (lvl < (float)(s + 1) / 24.0f) c = 0xFF22242Au;
            pp_fill_rect(fb, vx + 34 + s * 10, my, 8, 7, c);
        }
    }
    aa_btn(fb, app, PP_SCREEN_W - 186, ry, 84, 26, "ENGINEX", &PP_AA_XS, 0xFF331418u, th->red, 0xFFFF8882u, 2, PP_ACT_EXIT_TO_ENGINEX, 0);
    aa_btn(fb, app, PP_SCREEN_W - 96, ry, 88, 26, "HIDE v", &PP_AA_XS, th->btn_bg, th->border_hi, th->text, 2, PP_ACT_TOGGLE_PAD_BAR, 0);

    int py = y + 42, tx = 8;
    for (int m = 0; m < PP_PAD_COUNT; m++) {
        int on = (d->pad_mode == m);
        aa_btn(fb, app, tx, py, 79, 24, pp_pad_mode_name(m), &PP_AA_XS,
               on ? th->blue : th->btn_bg, on ? th->blue_txt : th->border,
               on ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_DECK_PAD_MODE, di * 100 + m);
        tx += 83;
    }
    aa_btn(fb, app, 1010, py, 74, 24, "REV", &PP_AA_XS, d->reverse ? th->red : th->btn_bg, th->border, d->reverse ? 0xFFFFFFFFu : th->text, 2, PP_ACT_DECK_REVERSE, di);
    aa_btn(fb, app, 1090, py, 84, 24, "CENSOR", &PP_AA_XS, d->censor_active ? th->orange : th->btn_bg, th->border, d->censor_active ? 0xFF000000u : th->text, 2, PP_ACT_DECK_CENSOR, di);
    aa_btn(fb, app, 1180, py, 90, 24, "BKSPIN", &PP_AA_XS, th->btn_bg, th->orange, th->orange, 2, PP_ACT_DECK_BACKSPIN, di);

    int pad_y = y + 72, pad_h = h - 78, pw = (PP_SCREEN_W - 16 - 7 * 6) / 8;
    for (int i = 0; i < 8; i++) {
        int px = 8 + i * (pw + 6);
        char lbl[24];
        uint32_t bg = th->bg, bd = th->border_hi, fg = th->text;
        int act = PP_ACT_DECK_HOTCUE, arg = di * 10 + i;
        if (d->pad_mode == PP_PAD_HOTCUE || d->pad_mode == PP_PAD_GATE_CUE) {
            snprintf(lbl, sizeof(lbl), "%s %c", d->pad_mode == PP_PAD_GATE_CUE ? "GATE" : "CUE", 'A' + i);
            if (d->hotcues[i].active) { bd = d->hotcues[i].color; bg = pp_blend(0xFF0B0D11u, bd, 155); }
        } else if (d->pad_mode == PP_PAD_AUTO_LOOP || d->pad_mode == PP_PAD_LOOP_ROLL) {
            static const char *const ls[8] = { "1/4", "1/2", "1", "2", "4", "8", "16", "32" };
            snprintf(lbl, sizeof(lbl), "%s %s", d->pad_mode == PP_PAD_LOOP_ROLL ? "ROLL" : "LP", ls[i]);
            bd = d->pad_mode == PP_PAD_LOOP_ROLL ? th->cyan : th->orange;
            act = (d->pad_mode == PP_PAD_LOOP_ROLL) ? PP_ACT_DECK_LOOP_ROLL : PP_ACT_DECK_LOOP_TOGGLE;
            arg = di * 100 + i;
        } else if (d->pad_mode == PP_PAD_SLICER || d->pad_mode == PP_PAD_SLICE_LOOP) {
            snprintf(lbl, sizeof(lbl), "SLICE %d", i + 1);
            bd = (d->slicer_active && d->slicer_slice == i) ? th->cyan : th->blue;
            act = PP_ACT_DECK_SLICER; arg = di * 100 + (d->pad_mode == PP_PAD_SLICE_LOOP ? 10 : 0) + i;
        } else if (d->pad_mode == PP_PAD_BEATJUMP) {
            static const char *const bj[8] = { "-16", "-8", "-4", "-1", "+1", "+4", "+8", "+16" };
            snprintf(lbl, sizeof(lbl), "JUMP %s", bj[i]);
            bd = th->cyan; act = PP_ACT_DECK_BEATJUMP; arg = di * 100 + i;
        } else if (d->pad_mode == PP_PAD_KEYSHIFT) {
            snprintf(lbl, sizeof(lbl), "KEY %+d", i - 4);
            bd = pp_camelot_color(d->key_str); act = PP_ACT_DECK_KEY_SHIFT; arg = di * 100 + (i - 4 + 12);
        } else if (d->pad_mode == PP_PAD_PAD_FX) {
            static const char *const pfx[8] = { "ECHO 1/2", "ROLL 1/4", "ROLL 1/8", "TRANS", "FILTER", "FLANGER", "SPIRAL", "BRAKE" };
            snprintf(lbl, sizeof(lbl), "%s", pfx[i]);
            bd = (mx->pad_fx_active == i) ? th->cyan : th->red;
            if (mx->pad_fx_active == i) bg = pp_blend(0xFF0B0D11u, th->red, 140);
            act = PP_ACT_DECK_PAD_FX; arg = di * 10 + i;
        } else if (d->pad_mode == PP_PAD_MEM_CUE) {
            snprintf(lbl, sizeof(lbl), "MEM %d", i + 1);
            bd = (i < d->mem_cue_count) ? th->red : th->border;
            if (i < d->mem_cue_count) bg = pp_blend(0xFF0B0D11u, th->red, 120);
            act = PP_ACT_DECK_MEM_CUE_PAD; arg = di * 10 + i;
        } else if (d->pad_mode == PP_PAD_STEMS) {
            static const char *const st[8] = { "VOCAL", "DRUMS", "BASS", "INST", "MUTE V", "MUTE D", "MUTE B", "MUTE I" };
            snprintf(lbl, sizeof(lbl), "%s", st[i]);
            int si = i & 3;
            bd = d->stem_mute[si] ? th->red : th->green;
            act = PP_ACT_DECK_STEM_MUTE; arg = di * 10 + si;
        } else {
            static const char *const sm[8] = { "AIR HORN", "SIREN", "LASER", "CRASH", "NOISE", "SUB DROP", "SWEEP", "RISER" };
            snprintf(lbl, sizeof(lbl), "%s", sm[i]);
            bd = 0xFFD946EFu; act = PP_ACT_DECK_SAMPLER; arg = i;
        }
        aa_btn(fb, app, px, pad_y, pw, pad_h, lbl, &PP_AA_SMB, bg, bd, fg, 2, act, arg);
    }
}

/* =========================================================================
 * PERFORM / WAVEFORM VIEW (1:1 02_waveform.jpg!)
 * ========================================================================= */
static void render_perform(pp_app *app, uint32_t *fb, const pp_theme *th) {
    draw_waveform_topbar(app, fb, th);

    int drawer_h = app->pad_bar_open ? 128 : 0;
    int top_y = 80;
    int wf_total_h = 396 - (drawer_h > 0 ? 110 : 0);

    /* Left deck info rail (2 cards: DECK 1 & DECK 2) */
    draw_left_deck_info(app, fb, th, top_y, wf_total_h);

    /* Center stacked scrolling waveforms (x = 178..1056) + tiny drawer arrow tab (1056..1084) */
    int wf_x = 178;
    int wf_w = 876;
    int is_4d = app->settings.four_deck_view;
    if (is_4d) {
        int lh = (wf_total_h - 6) / 4;
        for (int i = 0; i < 4; i++) {
            draw_scrolling_wf(app, fb, i, wf_x, top_y + i * (lh + 2), wf_w, (i == 3) ? (wf_total_h - i * (lh + 2)) : lh, 1);
        }
    } else {
        int lh = (wf_total_h - 4) / 2;
        draw_scrolling_wf(app, fb, app->active_left_deck,  wf_x, top_y,          wf_w, lh, 0);
        draw_scrolling_wf(app, fb, app->active_right_deck, wf_x, top_y + lh + 4, wf_w, wf_total_h - lh - 4, 0);
    }

    /* Sleek right-edge triangle button toggles Mixer/Pads/Color FX drawer! */
    int arr_x = wf_x + wf_w + 4;
    aa_btn(fb, app, arr_x, top_y + wf_total_h / 2 - 28, 26, 56,
           app->pad_bar_open ? "<" : ">", &PP_AA_SMB, th->panel_hdr, th->border, th->text, 2, PP_ACT_TOGGLE_PAD_BAR, 0);

    /* Right BEAT FX rail (x = 1090..1274) */
    draw_right_beat_fx(app, fb, th, 1090, top_y, 184, wf_total_h);

    /* Compact HOT CUE 2x4 label strips (y = top_y + wf_total_h + 10) */
    int hc_y = top_y + wf_total_h + 10;
    if (!app->pad_bar_open) {
        draw_hotcue_label_grid(app, fb, th, app->active_left_deck,  6,   hc_y, 628);
        draw_hotcue_label_grid(app, fb, th, app->active_right_deck, 646, hc_y, 628);
    }

    /* Lower Deck Grid: ONLY 2 decks in 2-DECK mode (XDJ-AZ!), 4 decks (2x2) in 4-DECK mode */
    int grid_y = app->pad_bar_open ? (hc_y + 2) : (hc_y + 66);
    int grid_h = (PP_SCREEN_H - drawer_h - 4) - grid_y;
    if (is_4d) {
        int rh = (grid_h - 6) / 2;
        draw_xdj_deck_row(app, fb, th, 0, 6,   grid_y,          628, rh);
        draw_xdj_deck_row(app, fb, th, 1, 646, grid_y,          628, rh);
        draw_xdj_deck_row(app, fb, th, 2, 6,   grid_y + rh + 6, 628, grid_h - rh - 6);
        draw_xdj_deck_row(app, fb, th, 3, 646, grid_y + rh + 6, 628, grid_h - rh - 6);
    } else {
        draw_xdj_deck_row(app, fb, th, app->active_left_deck,  6,   grid_y, 628, grid_h);
        draw_xdj_deck_row(app, fb, th, app->active_right_deck, 646, grid_y, 628, grid_h);
    }

    if (app->pad_bar_open) draw_mixer_pad_drawer(app, fb, th, PP_SCREEN_H - drawer_h, drawer_h);
}

/* =========================================================================
 * BROWSE VIEW (1:1 01_browse.jpg + 08_mcms3.png inline LOAD buttons!)
 * ========================================================================= */
static void render_browse(pp_app *app, uint32_t *fb, const pp_theme *th) {
    /* Top Bar (72px pure #000000 matching 01_browse.jpg!) */
    pp_fill_rect(fb, 0, 0, PP_SCREEN_W, 72, th->bg);
    pp_fill_rect(fb, 0, 71, PP_SCREEN_W, 1, th->border);

    /* Active Drive box (top left) */
    pp_fill_rect(fb, 0, 0, 100, 71, th->panel);
    draw_icon_usb(fb, 44, 16, th->text);
    const char *drv_lbl = (app->drive_count > 0) ? pp_drive_kind_label(app->drives[0].kind) : "USB 1";
    pp_aa_text_center(fb, &PP_AA_XS, 0, 42, 100, 20, drv_lbl, th->text);
    add_hit(app, 0, 0, 100, 71, PP_ACT_VIEW, PP_VIEW_DRIVES);

    /* Back arrow box -> WAVEFORM */
    aa_btn(fb, app, 110, 10, 56, 52, "<", &PP_AA_LG, th->panel, th->border, th->text_dim, 0, PP_ACT_VIEW, PP_VIEW_PERF);
    const char *b_hdr = (app->browse_mode == 2) ? pp_tr(app, "HISTORY", "HISTORIA") :
                        (app->browse_mode == 1) ? pp_tr(app, "MATCHING", "DOPASOWANIE") :
                        (app->selected_pl >= 0) ? pp_tr(app, "PLAYLISTS", "PLAYLISTY") :
                                                  pp_tr(app, "BROWSE", "BIBLIOTEKA");
    pp_aa_text(fb, &PP_AA_LG, 184, 21, b_hdr, th->text);

    /* Bright blue PREVIEW button + A A A box + status icons */
    int sel_tid = 0;
    if (app->selected_row >= 0 && app->selected_row < app->filtered_count)
        sel_tid = app->filtered_ids[app->selected_row];
    aa_btn(fb, app, 672, 0, 112, 71, pp_tr(app, "PREVIEW", "ODSLUCH"), &PP_AA_SMB, th->blue, 0, 0xFFFFFFFFu, 0, PP_ACT_PREVIEW_TRACK, sel_tid);
    pp_fill_rect(fb, 788, 0, 112, 71, th->panel_hdr);
    pp_aa_text(fb, &PP_AA_XS, 814, 30, "A", th->text_dim);
    pp_aa_text(fb, &PP_AA_MD, 836, 25, "A", th->text);
    pp_fill_rect(fb, 835, 48, 13, 2, th->text);
    pp_aa_text(fb, &PP_AA_LG, 862, 18, "A", th->text_dim);

    draw_icon_globe(fb, 954, 36, th->text);
    draw_icon_wifi(fb, 998, 36, th->text);
    draw_icon_bt(fb, 1038, 36, th->text);
    aa_btn(fb, app, 1074, 18, 56, 36, th->light ? "DARK" : "LIGHT", &PP_AA_XS, th->panel, th->border, th->text_dim, 2, PP_ACT_THEME_TOGGLE, 0);
    aa_btn(fb, app, 1136, 18, 54, 36, key_mode_name(app->settings.key_display_mode), &PP_AA_XS, th->panel, th->border, th->blue_txt, 2, PP_ACT_KEY_MODE_CYCLE, 0);
    draw_icon_info(fb, 1236, 36, th->text, th->bg);
    add_hit(app, 1212, 12, 48, 48, PP_ACT_VIEW, PP_VIEW_INFO);

    /* Left Vertical Icon Sidebar (100px wide, 9 items, exact 01_browse.jpg!) */
    int body_y = 72, bot_h = 96;
    int body_h = PP_SCREEN_H - body_y - bot_h;
    int rail_w = 100;
    pp_fill_rect(fb, 0, body_y, rail_w, body_h, th->light ? th->panel_hdr : 0xFF18181Au);
    pp_fill_rect(fb, rail_w - 1, body_y, 1, body_h, th->border);

    struct { const char *lbl; int act; int arg; int active; } rail[9] = {
        { pp_tr(app, "ARTIST", "WYKON."),     PP_ACT_SORT_MODE,   1, app->settings.sort_mode == 1 },
        { "ALBUM",                             PP_ACT_SORT_MODE,   2, app->settings.sort_mode == 2 },
        { pp_tr(app, "TRACK", "UTWORY"),      PP_ACT_BROWSE_MODE, 0, app->browse_mode == 0 && app->selected_pl == -1 },
        { pp_tr(app, "KEY", "TONACJA"),       PP_ACT_SORT_MODE,   4, app->settings.sort_mode == 4 },
        { pp_tr(app, "PLAYLIST", "PLAYLISTA"),PP_ACT_SELECT_PL,   0, app->browse_mode == 0 && app->selected_pl >= 0 },
        { pp_tr(app, "HISTORY", "HISTORIA"),  PP_ACT_BROWSE_MODE, 2, app->browse_mode == 2 },
        { pp_tr(app, "MATCHING", "DOPASUJ"),  PP_ACT_BROWSE_MODE, 1, app->browse_mode == 1 },
        { pp_tr(app, "FOLDER", "DYSKI"),      PP_ACT_VIEW,        PP_VIEW_DRIVES, 0 },
        { pp_tr(app, "TAG LIST", "TAGI"),     PP_ACT_VIEW,        PP_VIEW_TAGLIST, 0 },
    };
    int ih = body_h / 9;
    for (int i = 0; i < 9; i++) {
        int iy = body_y + i * ih;
        uint32_t bg = rail[i].active ? th->panel_sel : (th->light ? th->panel : 0xFF28282Cu);
        uint32_t fg = rail[i].active ? 0xFFFFFFFFu : th->text_dim;
        pp_fill_rect(fb, 0, iy, rail_w - 1, ih - 2, bg);
        draw_sidebar_icon(fb, i, 50, iy + ih / 2 - 9, fg);
        pp_aa_text_center(fb, &PP_AA_XS, 2, iy + ih - 22, rail_w - 6, 18, rail[i].lbl, fg);
        add_hit(app, 0, iy, rail_w - 1, ih - 2, rail[i].act, rail[i].arg);
    }

    /* Optional 260px Playlist Drawer when PLAYLIST is selected (shows ALL RB / EDJ / RB+EDJ merged playlists!) */
    int show_pl_drawer = (app->browse_mode == 0 && app->selected_pl >= 0);
    int pl_w = show_pl_drawer ? 260 : 0;
    if (show_pl_drawer) {
        int px = rail_w;
        pp_fill_rect(fb, px, body_y, pl_w, body_h, th->light ? th->row_alt : 0xFF121216u);
        pp_fill_rect(fb, px + pl_w - 1, body_y, 1, body_h, th->border_hi);
        pp_fill_rect(fb, px, body_y, pl_w - 1, 36, th->panel_hdr);
        pp_fill_rect(fb, px, body_y + 35, pl_w - 1, 1, th->border);
        char phdr[48];
        snprintf(phdr, sizeof(phdr), "%s [%d]", pp_tr(app, "PLAYLISTS", "PLAYLISTY"), app->playlist_count);
        pp_aa_text(fb, &PP_AA_SM, px + 10, body_y + 10, phdr, th->blue_txt);
        aa_btn(fb, app, px + pl_w - 54, body_y + 5, 46, 26, pp_tr(app, "ALL", "WSZ"), &PP_AA_XS,
               th->btn_bg, th->border, th->text_dim, 2, PP_ACT_SELECT_PL, -1);

        int prowh = 52;
        int pmax = (body_h - 36) / prowh;
        int pscroll = app->pl_scroll;
        if (pscroll < 0) pscroll = 0;
        if (app->playlist_count == 0) {
            pp_aa_text_center(fb, &PP_AA_XS, px + 6, body_y + 80, pl_w - 12, 24,
                              pp_tr(app, "NO PLAYLISTS FOUND", "BRAK PLAYLIST"), th->text_mute);
        }
        for (int i = 0; i < pmax; i++) {
            int pidx = pscroll + i;
            if (pidx >= app->playlist_count) break;
            const pp_playlist *pl = &app->playlists[pidx];
            int py_i = body_y + 36 + i * prowh;
            int psel = (pidx == app->selected_pl);
            pp_fill_rect(fb, px, py_i, pl_w - 1, prowh - 1, psel ? th->row_sel : ((i & 1) ? th->row_alt : th->panel));
            pp_fill_rect(fb, px, py_i + prowh - 1, pl_w - 1, 1, th->border);
            char pna[PP_STR_MAX];
            pp_ascii_fold(pl->name, pna, sizeof(pna));
            pp_aa_text_clip(fb, &PP_AA_SM, px + 10, py_i + 7, pl_w - 22, pna, psel ? 0xFFFFFFFFu : th->text);
            char badge[16];
            pp_source_mask_badge(pl->src_mask, pl->source, badge, sizeof(badge));
            uint32_t bcol = pp_src_badge_color(th, pl->src_mask ? pl->src_mask : pp_src_bit(pl->source));
            pp_fill_rrect(fb, px + 10, py_i + 29, 58, 16, 2, psel ? 0xFF003B73u : th->bg);
            pp_rrect_outline(fb, px + 10, py_i + 29, 58, 16, 2, psel ? 0xFFFFFFFFu : bcol);
            pp_aa_text_center(fb, &PP_AA_XS, px + 10, py_i + 28, 58, 18, badge, psel ? 0xFFFFFFFFu : bcol);
            char pcnt[32];
            if (pl->merged_count > 1)
                snprintf(pcnt, sizeof(pcnt), "%d trk (%dx)", pl->track_count, pl->merged_count);
            else
                snprintf(pcnt, sizeof(pcnt), "%d %s", pl->track_count, pp_tr(app, "trk", "utw"));
            pp_aa_text_right(fb, &PP_AA_XS, px + pl_w - 12, py_i + 30, pcnt, psel ? 0xFFE6F3FFu : th->text_dim);
            add_hit(app, px, py_i, pl_w - 1, prowh - 1, PP_ACT_SELECT_PL, pidx);
        }
    }

    /* Full-width Column Header (36px, #333333) */
    int list_x = rail_w + pl_w;
    int list_w = PP_SCREEN_W - list_x;
    pp_fill_rect(fb, list_x, body_y, list_w, 36, th->panel_hdr);
    pp_fill_rect(fb, list_x, body_y + 35, list_w, 1, th->border);
    pp_aa_text(fb, &PP_AA_SM, list_x + 12, body_y + 10, pp_tr(app, "Preview", "Podglad"), th->text_dim);
    char tcnt[64];
    int total_items = (app->browse_mode == 2) ? app->history_count : app->filtered_count;
    if (app->browse_mode == 1) {
        snprintf(tcnt, sizeof(tcnt), "%s [%04d]", pp_tr(app, "Matching", "Dopasowane"), total_items);
        pp_aa_text(fb, &PP_AA_SM, list_x + (show_pl_drawer ? 204 : 266), body_y + 10, tcnt, th->blue_txt);
        char mlbl[32];
        snprintf(mlbl, sizeof(mlbl), "MATCH: %s", pp_match_mode_name(app->settings.match_mode));
        aa_btn(fb, app, list_x + list_w - 434, body_y + 4, 144, 28, mlbl, &PP_AA_XS, th->btn_bg, th->blue_txt, th->blue_txt, 2, PP_ACT_MATCH_MODE, -1);
    } else if (show_pl_drawer && app->selected_pl < app->playlist_count) {
        char pln[32];
        pp_ascii_fold(app->playlists[app->selected_pl].name, pln, sizeof(pln));
        snprintf(tcnt, sizeof(tcnt), "%.18s [%d]", pln, total_items);
        pp_aa_text(fb, &PP_AA_SM, list_x + 204, body_y + 10, tcnt, th->blue_txt);
    } else {
        snprintf(tcnt, sizeof(tcnt), "%s [%04d]", app->browse_mode == 2 ? pp_tr(app, "History", "Historia") : pp_tr(app, "Track", "Utwor"), total_items);
        pp_aa_text(fb, &PP_AA_SM, list_x + 266, body_y + 10, tcnt, th->blue_txt);
    }
    aa_btn(fb, app, list_x + list_w - 282, body_y + 4, 62, 28, pp_tr(app, "SORT", "SORT."), &PP_AA_XS, th->btn_bg, th->border, th->text_dim, 2, PP_ACT_SORT_MODE, -1);
    pp_aa_text(fb, &PP_AA_SM, list_x + list_w - 196, body_y + 10, "BPM", th->text_dim);
    pp_aa_text(fb, &PP_AA_SM, list_x + list_w - 92,  body_y + 10, pp_tr(app, "Key", "Ton."), th->text_dim);

    /* Master deck key for green harmonic key highlights (1:1 01_browse.jpg!) */
    int master_cam = atoi(app->decks[app->master_deck & 3].key_str);

    int row_y = body_y + 36;
    int row_h = 54;
    int max_rows = (body_y + body_h - row_y) / row_h;
    int scroll = (app->browse_mode == 2) ? app->history_scroll : app->track_scroll;

    if (total_items == 0 && app->browse_mode == 1) {
        const char *mmsg = (app->master_deck >= 0 && app->decks[app->master_deck].loaded)
            ? pp_tr(app, "NO MATCHING TRACKS - TAP MATCH CRITERIA ABOVE", "BRAK PASUJACYCH - ZMIEN KRYTERIUM POWYZEJ")
            : pp_tr(app, "LOAD A TRACK ON MASTER DECK TO FILTER MATCHING", "ZALADUJ UTWOR NA DECK MASTER");
        pp_aa_text_center(fb, &PP_AA_SM, list_x + 20, row_y + 80, list_w - 40, 28, mmsg, th->text_dim);
    }

    for (int r = 0; r < max_rows; r++) {
        int idx = scroll + r;
        if (idx >= total_items) break;
        int ry = row_y + r * row_h;
        int sel = (idx == app->selected_row);

        const char *title = "", *raw_key = "";
        double bpm = 0.0;
        uint32_t tid = 0;
        int is_playing = 0;
        const pp_wf_sample *ov = NULL;
        if (app->browse_mode == 2) {
            title = app->history[idx].title; raw_key = app->history[idx].key_str;
            bpm = app->history[idx].bpm; tid = app->history[idx].track_id;
        } else {
            int ftid = app->filtered_ids[idx];
            if (ftid < 0 || ftid >= app->track_count) continue;
            const pp_track *tr = &app->tracks[ftid];
            title = tr->title; raw_key = tr->key_str; bpm = tr->bpm; tid = tr->id; ov = tr->overview;
            for (int d = 0; d < PP_MAX_DECKS; d++)
                if (app->decks[d].loaded && app->decks[d].playing && app->decks[d].track_id == tid) is_playing = 1;
        }

        uint32_t bg = sel ? th->row_sel : ((r & 1) ? th->row_alt : th->bg);
        pp_fill_rect(fb, list_x, ry, list_w, row_h - 1, bg);
        pp_fill_rect(fb, list_x, ry + row_h - 1, list_w, 1, th->border);

        /* Wide lush Overview Mini-Waveform (192x48) — tap = Touch Preview */
        int mwx = list_x + 2, mwy = ry + 3, mww = 192, mwh = row_h - 7;
        pp_fill_rect(fb, mwx, mwy, mww, mwh, 0xFF000000u);
        if (ov) {
            for (int px = 0; px < mww; px++) {
                int oi = (px * PP_WF_OVERVIEW_PTS) / mww;
                draw_layered_wf_col(fb, mwx + px, mwy + mwh - 1, mwh - 3, &ov[oi], app->settings.wf_mode, 0);
            }
        }
        add_hit(app, mwx, mwy, mww, mwh, PP_ACT_PREVIEW_TRACK, (int)tid);

        /* 50x50 Square Album Artwork Thumbnail flush right beside waveform */
        draw_artwork(fb, list_x + 196, ry + 2, 50, tid, raw_key);

        /* Music note + big crisp Title (high-contrast green if playing!) */
        uint32_t pg_col = (app->settings.theme_mode == PP_THEME_LIGHT) ? (sel ? 0xFF55FF88u : 0xFF008A22u) : (sel ? 0xFF38FF6Eu : th->play_green);
        uint32_t tx_col = is_playing ? pg_col : (sel ? 0xFFFFFFFFu : th->text);
        draw_icon_note(fb, list_x + 258, ry + 21, tx_col);
        char ta[PP_STR_MAX];
        pp_ascii_fold(title, ta, sizeof(ta));
        int max_ld = app->settings.four_deck_view ? 4 : 2;
        int ld_w = (max_ld == 2) ? 68 : 46;
        int ld_step = (max_ld == 2) ? 74 : 52;
        int ld_block = max_ld * ld_step;
        int title_max = (sel && app->browse_mode != 2) ? (list_w - 498 - ld_block) : (list_w - 500);
        if (title_max < 120) title_max = 120;
        pp_aa_text_clip(fb, &PP_AA_MD, list_x + 280, ry + 16, title_max, ta, tx_col);

        /* Selected Row inline LOAD buttons: LD 1/2 in 2-DECK mode, LD 1..4 in 4-DECK mode! */
        if (sel && app->browse_mode != 2) {
            int lx = list_x + list_w - 210 - ld_block;
            for (int d = 0; d < max_ld; d++) {
                char ld[12];
                snprintf(ld, sizeof(ld), "LD %d", d + 1);
                aa_btn(fb, app, lx + d * ld_step, ry + 11, ld_w, 32, ld, &PP_AA_XS,
                       0xFFE8EAEEu, 0, 0xFF101318u, 2, PP_ACT_LOAD_TRACK, (int)tid * 10 + d);
            }
        }

        /* BPM */
        char bbuf[16];
        snprintf(bbuf, sizeof(bbuf), "%.1f", bpm);
        pp_aa_text_right(fb, &PP_AA_MD, list_x + list_w - 118, ry + 16, bbuf, tx_col);

        /* Compact Source Badge (RB+EDJ / RB+ / RB / EDJ / DIR) under BPM */
        if (app->browse_mode != 2) {
            const pp_track *tr_s = &app->tracks[app->filtered_ids[idx]];
            char sbadge[16];
            pp_source_mask_badge(tr_s->src_mask, tr_s->source, sbadge, sizeof(sbadge));
            uint32_t scol = pp_src_badge_color(th, tr_s->src_mask ? tr_s->src_mask : pp_src_bit(tr_s->source));
            pp_aa_text_right(fb, &PP_AA_XS, list_x + list_w - 118, ry + 36, sbadge, sel ? 0xFFE6F3FFu : scol);
        }

        /* Harmonic Key cell: solid bright green #00EE38 when compatible (01_browse.jpg!) */
        int kcam = atoi(raw_key);
        int match = (master_cam > 0 && kcam > 0 && (kcam == master_cam || abs(kcam - master_cam) == 1 || abs(kcam - master_cam) == 11));
        char kf[16];
        pp_format_key(raw_key, app->settings.key_display_mode, kf, sizeof(kf));
        if (match) {
            pp_fill_rect(fb, list_x + list_w - 102, ry + 1, 100, row_h - 3, th->play_green);
            pp_aa_text(fb, &PP_AA_MD, list_x + list_w - 86, ry + 16, kf, 0xFF000000u);
        } else {
            pp_aa_text(fb, &PP_AA_MD, list_x + list_w - 86, ry + 16, kf, sel ? 0xFFFFFFFFu : th->text);
        }

        add_hit(app, list_x + 250, ry, (sel && app->browse_mode != 2) ? (list_w - 470 - ld_block) : (list_w - 250), row_h - 1,
                app->browse_mode == 2 ? PP_ACT_HISTORY_LOAD : PP_ACT_SELECT_TRACK, idx);
    }

    /* Bottom Mini Overview Strip: ONLY 2 decks (1 | 2) in 2-DECK mode, 4 (3 | 1 | 2 | 4) in 4-DECK mode! */
    int bot_y = PP_SCREEN_H - bot_h;
    pp_fill_rect(fb, 0, bot_y, PP_SCREEN_W, bot_h, th->bg);
    pp_fill_rect(fb, 0, bot_y, PP_SCREEN_W, 2, th->border_hi);
    int n_bot = app->settings.four_deck_view ? 4 : 2;
    static const int order4[4] = { 2, 0, 1, 3 };
    static const int order2[2] = { 0, 1 };
    int dw = PP_SCREEN_W / n_bot;
    for (int i = 0; i < n_bot; i++) {
        int di = (n_bot == 4) ? order4[i] : order2[i];
        int dx = i * dw;
        pp_deck *d = &app->decks[di];
        int is_b = (di < 2);
        pp_fill_rect(fb, dx, bot_y + 2, dw - 2, 22, th->panel);
        pp_fill_rect(fb, dx, bot_y + 2, 22, 22, is_b ? th->blue : 0xFF666A70u);
        char dn[4];
        snprintf(dn, sizeof(dn), "%d", di + 1);
        pp_aa_text_center(fb, &PP_AA_XS, dx, bot_y + 1, 22, 22, dn, is_b ? 0xFFFFFFFFu : 0xFF101318u);
        char ta[48];
        pp_ascii_fold(d->loaded ? d->title : "Not Loaded", ta, sizeof(ta));
        pp_aa_text_clip(fb, &PP_AA_XS, dx + 28, bot_y + 5, dw - 74, ta, th->text);
        char kf[12];
        pp_format_key(d->key_str, app->settings.key_display_mode, kf, sizeof(kf));
        pp_aa_text_right(fb, &PP_AA_XS, dx + dw - 6, bot_y + 5, kf, th->text_dim);

        double pos_s = d->sample_rate ? (d->pos_frames / (double)d->sample_rate) : 0.0;
        double dur_s = d->sample_rate ? ((double)d->total_frames / (double)d->sample_rate) : 0.0;
        double rem = d->time_remain ? (dur_s - pos_s) : pos_s;
        if (rem < 0.0) rem = 0.0;
        char tb[16];
        fmt_time(rem, 0, tb, sizeof(tb));
        pp_aa_text(fb, &PP_AA_XS, dx + 6, bot_y + 30, d->time_remain ? "REMAIN" : "ELAPSED", th->text_mute);
        pp_aa_text(fb, &PP_AA_MD, dx + 6, bot_y + 52, tb, th->text);
        add_hit(app, dx + 2, bot_y + 26, 78, bot_h - 28, PP_ACT_TIME_MODE, di);
        char bb[12];
        snprintf(bb, sizeof(bb), "%.1f", d->bpm);
        pp_aa_text_right(fb, &PP_AA_SM, dx + dw - 8, bot_y + 28, bb, d->is_master ? th->orange : th->text);
        draw_overview_bar(app, fb, di, dx + 82, bot_y + 44, dw - 90, 46, 1);
    }
}

/* =========================================================================
 * SETTINGS / UTILITY (with authentic XDJ-AZ MIXER diagram from 04_feat06.jpg!)
 * ========================================================================= */
static void draw_mixer_diagram(pp_app *app, uint32_t *fb, const pp_theme *th, int px, int py, int pw) {
    pp_mixer *mx = &app->mixer;
    pp_settings *st = &app->settings;

    /* Top row: MIC Settings card | Recording/Limiter card */
    int c1w = (pw - 18) / 2;
    pp_fill_rect(fb, px, py, c1w, 86, th->panel);
    pp_rect_outline(fb, px, py, c1w, 86, th->border);
    pp_aa_text_center(fb, &PP_AA_SM, px, py + 6, c1w, 20, "MIC Settings (Prime 4: MIC 1 & 2)", th->text_dim);
    aa_btn(fb, app, px + 18, py + 34, 120, 36, mx->mic_on[0] ? "MIC 1 ON" : "MIC 1 OFF", &PP_AA_XS, mx->mic_on[0] ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_MIC_OPT, 0);
    aa_btn(fb, app, px + 146, py + 34, 120, 36, mx->mic_on[1] ? "MIC 2 ON" : "MIC 2 OFF", &PP_AA_XS, mx->mic_on[1] ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_MIC_OPT, 1);
    aa_btn(fb, app, px + 274, py + 34, c1w - 292, 36, mx->mic_talkover ? "TALKOVER: ON" : "TALKOVER: OFF", &PP_AA_XS, mx->mic_talkover ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_MIC_OPT, 2);

    int c2x = px + c1w + 18;
    pp_fill_rect(fb, c2x, py, c1w, 86, th->panel);
    pp_rect_outline(fb, c2x, py, c1w, 86, th->border);
    pp_aa_text_center(fb, &PP_AA_SM, c2x, py + 6, c1w, 20, "Master Limiter & Output", th->text_dim);
    aa_btn(fb, app, c2x + 18, py + 34, 130, 36, st->limiter_on ? "LIMITER ON" : "LIMITER OFF", &PP_AA_XS, st->limiter_on ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_MIXER_OPT, 0);
    aa_btn(fb, app, c2x + 156, py + 34, 110, 36, (st->limiter_thresh_db <= -3.0f ? "-3 dB" : (st->limiter_thresh_db <= -1.0f ? "-1 dB" : "0 dB")), &PP_AA_XS, th->btn_bg, th->border, th->text, 1, PP_ACT_MIXER_OPT, 1);
    aa_btn(fb, app, c2x + 274, py + 34, c1w - 292, 36, mx->master_mono ? "MONO" : "STEREO", &PP_AA_XS, mx->master_mono ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_MIXER_OPT, 3);

    /* Center Mixer Hardware Silhouette Diagram (1:1 04_feat06.jpg!) */
    int mx_cx = px + pw / 2;
    int diag_w = 210, diag_h = 280, diag_y = py + 114;
    int diag_x = mx_cx - diag_w / 2;
    pp_fill_rect(fb, diag_x, diag_y, diag_w, diag_h, 0xFF3A3D44u);
    pp_rect_outline(fb, diag_x, diag_y, diag_w, diag_h, th->border_hi);
    for (int ch = 0; ch < 4; ch++) {
        int fx = diag_x + 22 + ch * 36;
        for (int k = 0; k < 4; k++) pp_draw_circle_outline(fb, fx + 10, diag_y + 28 + k * 34, 9, 2, 0xFF14161Au);
        pp_fill_rect(fb, fx + 9, diag_y + 168, 2, 62, 0xFF14161Au);
        pp_fill_rect(fb, fx + 3, diag_y + 190 - ch * 8, 14, 6, 0xFF0A0C0Fu);
    }
    pp_fill_rect(fb, diag_x + 48, diag_y + 252, 86, 2, 0xFF14161Au);
    pp_fill_rect(fb, diag_x + 86, diag_y + 244, 10, 18, 0xFF0A0C0Fu);

    /* Left side callouts: EQ/ISO | Headphones */
    int lx = px + 18, lw = diag_x - lx - 32;
    pp_fill_rect(fb, lx, diag_y + 38, lw, 68, th->panel);
    pp_rect_outline(fb, lx, diag_y + 38, lw, 68, th->border);
    pp_fill_rect(fb, lx + lw, diag_y + 72, 32, 1, th->border_hi);
    pp_aa_text_center(fb, &PP_AA_XS, lx, diag_y + 42, lw, 16, "EQ / ISO", th->text_dim);
    aa_btn(fb, app, lx + 14, diag_y + 62, (lw - 34) / 2, 34, "EQ", &PP_AA_SMB, !mx->eq_iso_mode ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_MIXER_OPT, 4);
    aa_btn(fb, app, lx + 20 + (lw - 34) / 2, diag_y + 62, (lw - 34) / 2, 34, "ISO", &PP_AA_SMB, mx->eq_iso_mode ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_MIXER_OPT, 4);

    pp_fill_rect(fb, lx, diag_y + 144, lw, 108, th->panel);
    pp_rect_outline(fb, lx, diag_y + 144, lw, 108, th->border);
    pp_fill_rect(fb, lx + lw, diag_y + 196, 32, 1, th->border_hi);
    pp_aa_text_center(fb, &PP_AA_XS, lx, diag_y + 150, lw, 16, "Headphones", th->text_dim);
    aa_btn(fb, app, lx + 14, diag_y + 172, (lw - 34) / 2, 34, "STEREO", &PP_AA_XS, !mx->split_cue ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_HP_OPT, 0);
    aa_btn(fb, app, lx + 20 + (lw - 34) / 2, diag_y + 172, (lw - 34) / 2, 34, "MONO SPLIT", &PP_AA_XS, mx->split_cue ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_HP_OPT, 0);
    aa_btn(fb, app, lx + 14, diag_y + 212, lw - 28, 30, mx->peak_hold ? "PEAK HOLD: ON" : "PEAK HOLD: OFF", &PP_AA_XS, mx->peak_hold ? th->btn_bg : th->bg, th->border, th->text_dim, 1, PP_ACT_MIXER_OPT, 7);

    /* Right side callouts: Channel Fader Curve | Crossfader Curve */
    int rx = diag_x + diag_w + 32, rw = (px + pw - 18) - rx;
    pp_fill_rect(fb, rx, diag_y + 38, rw, 86, th->panel);
    pp_rect_outline(fb, rx, diag_y + 38, rw, 86, th->border);
    pp_fill_rect(fb, rx - 32, diag_y + 80, 32, 1, th->border_hi);
    pp_aa_text_center(fb, &PP_AA_XS, rx, diag_y + 44, rw, 16, "Channel Fader Curve", th->text_dim);
    const char *cf_lbl[3] = { "LINEAR", "EXP", "SHARP" };
    for (int i = 0; i < 3; i++) {
        int bw = (rw - 28) / 3;
        aa_btn(fb, app, rx + 10 + i * (bw + 4), diag_y + 68, bw, 42, cf_lbl[i], &PP_AA_XS,
               mx->ch_fader_curve == i ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_MIXER_OPT, 6);
    }

    pp_fill_rect(fb, rx, diag_y + 156, rw, 86, th->panel);
    pp_rect_outline(fb, rx, diag_y + 156, rw, 86, th->border);
    pp_fill_rect(fb, rx - 32, diag_y + 198, 32, 1, th->border_hi);
    pp_aa_text_center(fb, &PP_AA_XS, rx, diag_y + 162, rw, 16, "Crossfader Curve", th->text_dim);
    const char *xf_lbl[3] = { "SMOOTH", "MIX", "CUT" };
    for (int i = 0; i < 3; i++) {
        int bw = (rw - 28) / 3;
        aa_btn(fb, app, rx + 10 + i * (bw + 4), diag_y + 186, bw, 42, xf_lbl[i], &PP_AA_XS,
               mx->xfader_curve == i ? th->blue : th->btn_bg, th->border, 0xFFFFFFFFu, 1, PP_ACT_MIXER_OPT, 5);
    }

    /* Bottom row: Crossfader Assign + USB/LINE Source (Prime 4 order: DECK 3 | DECK 1 | DECK 2 | DECK 4) */
    int ay = diag_y + diag_h + 18;
    pp_fill_rect(fb, px, ay, pw, 120, th->panel);
    pp_rect_outline(fb, px, ay, pw, 120, th->border);
    pp_aa_text_center(fb, &PP_AA_XS, px, ay + 6, pw, 16, "Crossfader Assign (A / THRU / B)  &  Input Source (USB / LINE)", th->text_dim);
    static const char *const dn_ord[4] = { "DECK 3", "DECK 1", "DECK 2", "DECK 4" };
    static const int ch_map[4] = { 2, 0, 1, 3 };
    int gw = (pw - 54) / 4;
    for (int i = 0; i < 4; i++) {
        int ch = ch_map[i];
        int gx = px + 14 + i * (gw + 8);
        pp_aa_text_center(fb, &PP_AA_XS, gx, ay + 24, gw, 14, dn_ord[i], th->text_dim);
        uint8_t xa = mx->xf_assign[ch];
        aa_btn(fb, app, gx, ay + 42, gw / 3 - 2, 30, "A", &PP_AA_XS, xa == 1 ? th->blue : th->btn_bg, th->border, xa == 1 ? 0xFFFFFFFFu : th->text_dim, 0, PP_ACT_XF_ASSIGN, ch * 10 + 1);
        aa_btn(fb, app, gx + gw / 3, ay + 42, gw / 3 - 2, 30, "THRU", &PP_AA_XS, xa == 0 ? th->blue : th->btn_bg, th->border, xa == 0 ? 0xFFFFFFFFu : th->text_dim, 0, PP_ACT_XF_ASSIGN, ch * 10 + 0);
        aa_btn(fb, app, gx + (gw * 2) / 3, ay + 42, gw / 3 - 2, 30, "B", &PP_AA_XS, xa == 2 ? th->blue : th->btn_bg, th->border, xa == 2 ? 0xFFFFFFFFu : th->text_dim, 0, PP_ACT_XF_ASSIGN, ch * 10 + 2);
        int is_ln = (mx->ch_src[ch] == 1);
        aa_btn(fb, app, gx, ay + 78, gw - 4, 30, is_ln ? "SRC: LINE (EXT)" : "SRC: USB / DECK", &PP_AA_XS,
               is_ln ? th->orange : th->btn_bg, is_ln ? th->orange : th->border,
               is_ln ? 0xFF000000u : th->text_dim, 1, PP_ACT_CH_SRC, ch);
    }

    /* Prime 4 Gen 1 hardware switches strip: Fader Start L/R, X-Fader Contour, ZONE Output */
    int zy = ay + 132;
    pp_fill_rect(fb, px, zy, pw, 72, th->panel);
    pp_rect_outline(fb, px, zy, pw, 72, th->border);
    int sw = (pw - 56) / 4;
    char clbl[32];
    snprintf(clbl, sizeof(clbl), "CONTOUR: %d%%", mx->xf_contour);
    static const char *const zlbls[3] = { "ZONE: BOOTH", "ZONE: MASTER", "ZONE: DECK 4" };
    aa_btn(fb, app, px + 14,               zy + 16, sw, 40, mx->fader_start_l ? "FADER START L: ON" : "FADER START L: OFF", &PP_AA_XS, mx->fader_start_l ? th->blue : th->btn_bg, th->border, mx->fader_start_l ? 0xFFFFFFFFu : th->text_dim, 1, PP_ACT_ZONE_OPT, 0);
    aa_btn(fb, app, px + 22 + sw,          zy + 16, sw, 40, mx->fader_start_r ? "FADER START R: ON" : "FADER START R: OFF", &PP_AA_XS, mx->fader_start_r ? th->blue : th->btn_bg, th->border, mx->fader_start_r ? 0xFFFFFFFFu : th->text_dim, 1, PP_ACT_ZONE_OPT, 1);
    aa_btn(fb, app, px + 30 + sw * 2,      zy + 16, sw, 40, clbl, &PP_AA_XS, th->btn_bg, th->blue_txt, th->text, 1, PP_ACT_ZONE_OPT, 2);
    aa_btn(fb, app, px + 38 + sw * 3,      zy + 16, sw, 40, zlbls[mx->zone_mode % 3], &PP_AA_XS, th->btn_bg, th->orange, th->orange, 1, PP_ACT_ZONE_OPT, 3);
}

static void render_settings(pp_app *app, uint32_t *fb, const pp_theme *th) {
    draw_utility_topbar(app, fb, th, pp_tr(app, "MIXER SETTINGS / UTILITY", "USTAWIENIA MIKSERA / SYSTEM"));

    int top_h = 56;
    const char *tnames[PP_SET_TAB_COUNT] = {
        pp_tr(app, "MIXER", "MIKSER"),
        pp_tr(app, "AUDIO / ENH", "AUDIO / KOMP."),
        pp_tr(app, "DISPLAY", "EKRAN / JEZYK"),
        pp_tr(app, "DECK / PLAY", "DECK / GRA"),
        pp_tr(app, "MIC 1 & 2", "MIKROFONY"),
        pp_tr(app, "SFTP DRIVE", "DYSK SFTP"),
        "PC / MIDI",
        pp_tr(app, "DRIVES", "NOSNIKI"),
        pp_tr(app, "ABOUT", "O PROGRAMIE")
    };
    int tw = 192;
    pp_fill_rect(fb, 0, top_h, tw, PP_SCREEN_H - top_h, th->panel);
    pp_fill_rect(fb, tw - 1, top_h, 1, PP_SCREEN_H - top_h, th->border);
    for (int i = 0; i < PP_SET_TAB_COUNT; i++) {
        int on = (app->settings_tab == i);
        aa_btn(fb, app, 10, top_h + 14 + i * 50, tw - 21, 42, tnames[i], &PP_AA_SMB,
               on ? th->blue : th->btn_bg, on ? th->blue_txt : th->border,
               on ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_SET_TAB, i);
    }

    int px = tw + 24, py = top_h + 22, pw = PP_SCREEN_W - tw - 48;
    pp_mixer *mx = &app->mixer;
    pp_settings *st = &app->settings;

    if (app->settings_tab == PP_SET_MIXER) {
        draw_mixer_diagram(app, fb, th, px, py, pw);
    } else if (app->settings_tab == PP_SET_AUDIO) {
        pp_aa_text(fb, &PP_AA_LG, px, py - 4, "GLOBAL COMPRESSOR & ENHANCER", th->text);
        pp_aa_text(fb, &PP_AA_SM, px, py + 32, "Mixed In Key / Platinum Notes-style mastering bus with gentle auto-gain leveling.", th->text_dim);
        int ry = py + 62;
        char cth[24], crt[24], cmk[24], eam[24];
        snprintf(cth, sizeof(cth), "%.0f dB", st->comp_thresh_db);
        snprintf(crt, sizeof(crt), "%.1f : 1", st->comp_ratio);
        snprintf(cmk, sizeof(cmk), "+%.1f dB", st->comp_makeup_db);
        snprintf(eam, sizeof(eam), "%d%%", (int)(st->enhancer_amount * 100.0f));
        struct { const char *lbl; const char *val; int arg; } arows[] = {
            { "GLOBAL BUS COMPRESSOR",     st->comp_on ? "ON" : "OFF", 0 },
            { "COMPRESSOR THRESHOLD",      cth, 1 },
            { "COMPRESSOR RATIO",          crt, 2 },
            { "COMPRESSOR MAKEUP GAIN",    cmk, 3 },
            { "HARMONIC CLARITY ENHANCER", st->enhancer_on ? "ON" : "OFF", 4 },
            { "ENHANCER AMOUNT",           eam, 5 },
            { "AUTO-GAIN LEVELER",         st->auto_gain_on ? "ON" : "OFF", 6 },
        };
        for (int i = 0; i < 7; i++) {
            pp_fill_rrect(fb, px, ry, pw, 54, 2, th->panel);
            pp_rrect_outline(fb, px, ry, pw, 54, 2, th->border);
            pp_aa_text(fb, &PP_AA_SMB, px + 18, ry + 18, arows[i].lbl, th->text);
            aa_btn(fb, app, px + pw - 210, ry + 9, 194, 36, arows[i].val, &PP_AA_SMB, th->btn_bg, th->blue_txt, th->blue_txt, 2, PP_ACT_AUDIO_OPT, arows[i].arg);
            ry += 62;
        }
        pp_fill_rrect(fb, px, ry + 10, pw, 72, 2, th->panel);
        pp_rrect_outline(fb, px, ry + 10, pw, 72, 2, th->border_hi);
        char grlbl[64];
        snprintf(grlbl, sizeof(grlbl), "LIVE COMPRESSOR GAIN REDUCTION: -%.1f dB", mx->comp_gr_db);
        pp_aa_text(fb, &PP_AA_SMB, px + 18, ry + 22, grlbl, th->orange);
        pp_fill_rect(fb, px + 18, ry + 48, pw - 36, 18, th->bg);
        float grf = mx->comp_gr_db / 12.0f;
        if (grf < 0.0f) grf = 0.0f;
        if (grf > 1.0f) grf = 1.0f;
        pp_fill_rect(fb, px + 18, ry + 48, (int)((pw - 36) * grf), 18, th->orange);
    } else if (app->settings_tab == PP_SET_DISPLAY) {
        pp_aa_text(fb, &PP_AA_LG, px, py - 4, pp_tr(app, "DISPLAY, THEME & LANGUAGE", "EKRAN, MOTYW I JEZYK"), th->text);
        int ry = py + 44;

        /* Language switcher row (English default / Polski) */
        pp_fill_rrect(fb, px, ry, pw, 48, 2, th->panel);
        pp_rrect_outline(fb, px, ry, pw, 48, 2, th->blue);
        pp_aa_text(fb, &PP_AA_SMB, px + 18, ry + 15, pp_tr(app, "LANGUAGE / JEZYK", "JEZYK / LANGUAGE"), th->text);
        aa_btn(fb, app, px + pw - 294, ry + 7, 134, 34, "ENGLISH", &PP_AA_SMB,
               st->lang == PP_LANG_EN ? th->blue : th->btn_bg,
               st->lang == PP_LANG_EN ? th->blue_txt : th->border,
               st->lang == PP_LANG_EN ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_LANG_SET, PP_LANG_EN);
        aa_btn(fb, app, px + pw - 150, ry + 7, 134, 34, "POLSKI", &PP_AA_SMB,
               st->lang == PP_LANG_PL ? th->blue : th->btn_bg,
               st->lang == PP_LANG_PL ? th->blue_txt : th->border,
               st->lang == PP_LANG_PL ? 0xFFFFFFFFu : th->text_dim, 2, PP_ACT_LANG_SET, PP_LANG_PL);
        ry += 56;

        struct { const char *lbl; const char *val; int act; int arg; } drows[] = {
            { pp_tr(app, "INTERFACE THEME", "MOTYW INTERFEJSU"),        st->theme_mode == PP_THEME_LIGHT ? pp_tr(app, "LIGHT (DAY)", "JASNY (DZIEN)") : pp_tr(app, "DARK (CLUB)", "CIEMNY (KLUB)"), PP_ACT_THEME_TOGGLE, 0 },
            { pp_tr(app, "WAVEFORM COLOR MODE", "TRYB KOLOROW FALI"),   wf_mode_name(st->wf_mode), PP_ACT_TOGGLE_WFMODE, 0 },
            { pp_tr(app, "KEY NOTATION FORMAT", "FORMAT TONACJI"),      st->key_display_mode == PP_KEY_MUSICAL ? "MUSICAL (Am)" : (st->key_display_mode == PP_KEY_BOTH ? "BOTH (8A/Am)" : "CAMELOT (8A)"), PP_ACT_KEY_MODE_CYCLE, 0 },
            { pp_tr(app, "DECK VIEW LAYOUT", "UKLAD DECKOW"),           st->four_deck_view ? "4-DECK (2x2)" : "2-DECK", PP_ACT_TOGGLE_4DECK, -1 },
            { pp_tr(app, "RENDER ENGINE MODE", "SILNIK RENDERU"),       st->perf_fast_render ? pp_tr(app, "FAST (LOW CPU)", "SZYBKI (NISKIE CPU)") : pp_tr(app, "HIGH QUALITY", "WYSOKA JAKOSC"), PP_ACT_SET_OPTION, 10 },
            { pp_tr(app, "COLOR CODING (KEYS)", "KOLOROWANIE TONACJI"), st->color_coding ? pp_tr(app, "ON", "WL") : pp_tr(app, "OFF", "WYL"), PP_ACT_SET_OPTION, 11 },
            { pp_tr(app, "TIME DISPLAY MODE", "TRYB CZASU"),            st->time_remain ? pp_tr(app, "REMAIN", "POZOST.") : pp_tr(app, "ELAPSED", "UPLYNELO"), PP_ACT_SET_OPTION, 12 },
        };
        for (int i = 0; i < 7; i++) {
            pp_fill_rrect(fb, px, ry, pw, 48, 2, th->panel);
            pp_rrect_outline(fb, px, ry, pw, 48, 2, th->border);
            pp_aa_text(fb, &PP_AA_SMB, px + 18, ry + 15, drows[i].lbl, th->text);
            aa_btn(fb, app, px + pw - 220, ry + 7, 204, 34, drows[i].val, &PP_AA_SMB, th->btn_bg, th->blue_txt, th->blue_txt, 2, drows[i].act, drows[i].arg);
            ry += 56;
        }
    } else if (app->settings_tab == PP_SET_DECK) {
        pp_aa_text(fb, &PP_AA_LG, px, py - 4, pp_tr(app, "DECK & PLAYBACK OPTIONS", "OPCJE DECKA I ODTWARZANIA"), th->text);
        int ry = py + 50;
        char bj_lbl[24];
        snprintf(bj_lbl, sizeof(bj_lbl), "%.1g %s", pp_dsp_default_beatjump(st->default_beatjump_idx), pp_tr(app, "BEATS", "BITOW"));
        struct { const char *lbl; const char *val; int arg; } drows[] = {
            { pp_tr(app, "PLAY LOCK (BLOCK LOAD ON PLAY)", "BLOKADA LADOWANIA PODCZAS GRY"), st->play_lock ? pp_tr(app, "ON", "WL") : pp_tr(app, "OFF", "WYL"), 0 },
            { pp_tr(app, "PLAY MODE (SINGLE / CONTINUE)",  "TRYB GRY (SINGLE / CIAGLY)"),    st->play_mode_cont ? "CONTINUE" : "SINGLE", 13 },
            { pp_tr(app, "QUANTIZE DEFAULT",               "KWANTYZACJA DOMYSLNA"),          st->quantize_default ? pp_tr(app, "ON", "WL") : pp_tr(app, "OFF", "WYL"), 1 },
            { "AUTO CUE",                                                                     st->auto_cue ? pp_tr(app, "ON", "WL") : pp_tr(app, "OFF", "WYL"), 2 },
            { pp_tr(app, "HOT CUE AUTO LOAD (A.HOT CUE)",  "AUTO LADOWANIE HOT CUE"),        st->hotcue_autoload ? pp_tr(app, "ON", "WL") : pp_tr(app, "OFF", "WYL"), 14 },
            { pp_tr(app, "SMART CUE (HOT CUE -> CUE)",     "SMART CUE (HOT CUE -> CUE)"),    st->smart_cue ? pp_tr(app, "ON", "WL") : pp_tr(app, "OFF", "WYL"), 8 },
            { pp_tr(app, "EMERGENCY LOOP (AUTO 4-BEAT)",   "PETLA AWARYJNA (4 BITY)"),       st->emergency_loop ? pp_tr(app, "ON", "WL") : pp_tr(app, "OFF", "WYL"), 9 },
            { pp_tr(app, "VINYL MODE DEFAULT",             "TRYB VINYL DOMYSLNY"),           st->vinyl_default ? pp_tr(app, "ON", "WL") : pp_tr(app, "OFF", "WYL"), 3 },
            { pp_tr(app, "AUTO ANALYZE UNSCANNED FILES",   "AUTO-ANALIZA NOWYCH PLIKOW"),    st->auto_analyze ? pp_tr(app, "ON", "WL") : pp_tr(app, "OFF", "WYL"), 4 },
            { pp_tr(app, "SYNC MODE",                      "TRYB SYNC"),                     st->sync_mode_beat ? "BEAT SYNC" : "BPM SYNC", 5 },
            { pp_tr(app, "DEFAULT BEAT JUMP SIZE",         "DOMYSLNY SKOK BEAT JUMP"),       bj_lbl, 7 },
            { pp_tr(app, "STORAGE: <drive>/openplatter/ (RB/EDJ RO)", "ZAPIS: <dysk>/openplatter/ (RB/EDJ RO)"), pp_tr(app, "SAFE RW", "BEZP. RW"), 6 },
        };
        for (int i = 0; i < 12; i++) {
            pp_fill_rrect(fb, px, ry, pw, 40, 2, th->panel);
            pp_rrect_outline(fb, px, ry, pw, 40, 2, th->border);
            pp_aa_text(fb, &PP_AA_SM, px + 18, ry + 11, drows[i].lbl, th->text);
            aa_btn(fb, app, px + pw - 210, ry + 5, 194, 30, drows[i].val, &PP_AA_SM, th->btn_bg, th->orange, th->orange, 2, PP_ACT_SET_OPTION, drows[i].arg);
            ry += 46;
        }
    } else if (app->settings_tab == PP_SET_MIC) {
        pp_aa_text(fb, &PP_AA_LG, px, py - 4, "DUAL MICROPHONE (MIC 1 & MIC 2)", th->text);
        int ry = py + 50;
        char g1[16], g2[16], ec[16], td[16];
        snprintf(g1, sizeof(g1), "%d%%", (int)(mx->mic_gain[0] * 100));
        snprintf(g2, sizeof(g2), "%d%%", (int)(mx->mic_gain[1] * 100));
        snprintf(ec, sizeof(ec), "%d%%", (int)(mx->mic_echo * 100));
        snprintf(td, sizeof(td), "%.0f dB", mx->mic_talkover_db);
        struct { const char *lbl; const char *val; int arg; } mrows[] = {
            { "MIC 1 (XLR/TRS COMBO) ENABLE", mx->mic_on[0] ? "ON AIR" : "MUTED", 0 },
            { "MIC 2 (XLR/TRS COMBO) ENABLE", mx->mic_on[1] ? "ON AIR" : "MUTED", 1 },
            { "TALKOVER MODE",                mx->mic_talkover == 2 ? "ADVANCED" : (mx->mic_talkover == 1 ? "NORMAL" : "OFF"), 2 },
            { "TALKOVER ATTENUATION",         td, 3 },
            { "MIC 1 GAIN",                   g1, 4 },
            { "MIC 2 GAIN",                   g2, 5 },
            { "MIC ECHO SEND",                ec, 6 },
        };
        for (int i = 0; i < 7; i++) {
            pp_fill_rrect(fb, px, ry, pw, 54, 2, th->panel);
            pp_rrect_outline(fb, px, ry, pw, 54, 2, th->border);
            pp_aa_text(fb, &PP_AA_SMB, px + 18, ry + 18, mrows[i].lbl, th->text);
            aa_btn(fb, app, px + pw - 210, ry + 9, 194, 36, mrows[i].val, &PP_AA_SMB, th->btn_bg,
                   (i < 2 && mx->mic_on[i]) ? th->red : th->blue_txt,
                   (i < 2 && mx->mic_on[i]) ? th->red : th->text, 2, PP_ACT_MIC_OPT, mrows[i].arg);
            ry += 62;
        }
    } else if (app->settings_tab == PP_SET_SFTP) {
        pp_aa_text(fb, &PP_AA_LG, px, py - 4, "SFTP REMOTE DRIVE MOUNT (RO DEFAULT)", th->text);
        pp_aa_text(fb, &PP_AA_SM, px, py + 30, "Password stays in RAM only (never logged or saved to disk). Runs sshfs via execvp.", th->text_dim);
        char portbuf[16];
        snprintf(portbuf, sizeof(portbuf), "%d", st->sftp_port > 0 ? st->sftp_port : 22);
        char masked[32];
        size_t plen = strlen(st->sftp_pass);
        if (plen > 20) plen = 20;
        memset(masked, '*', plen); masked[plen] = '\0';
        const char *flbl[5] = { "HOST / IP", "PORT", "USERNAME", "PASSWORD (MASKED)", "REMOTE DIR" };
        const char *fval[5] = { st->sftp_host, portbuf, st->sftp_user, masked, st->sftp_path };
        int fy = py + 58;
        for (int i = 0; i < 5; i++) {
            int on = (app->sftp_edit_field == i);
            pp_fill_rrect(fb, px, fy, pw, 44, 2, th->panel);
            pp_rrect_outline(fb, px, fy, pw, 44, 2, on ? th->blue_txt : th->border);
            pp_aa_text(fb, &PP_AA_SMB, px + 14, fy + 13, flbl[i], th->text_dim);
            pp_aa_text(fb, &PP_AA_SMB, px + 220, fy + 13, fval[i][0] ? fval[i] : "(tap to edit)", on ? th->blue_txt : th->text);
            add_hit(app, px, fy, pw, 44, PP_ACT_SFTP_FIELD, i);
            fy += 50;
        }
        aa_btn(fb, app, px, fy + 6, 230, 38, st->sftp_rw ? "MODE: READ-WRITE" : "MODE: READ-ONLY (SAFE)", &PP_AA_SMB,
               st->sftp_rw ? 0xFF4A1D08u : 0xFF0E3A2Bu, st->sftp_rw ? th->orange : th->green,
               st->sftp_rw ? th->orange : th->green, 2, PP_ACT_SFTP_TOGGLE_RW, 0);
        aa_btn(fb, app, px + 244, fy + 6, 170, 38, "MOUNT SFTP", &PP_AA_SMB, 0xFF0E3A2Bu, th->green, th->green, 2, PP_ACT_SFTP_MOUNT, 0);
        aa_btn(fb, app, px + 428, fy + 6, 160, 38, "UNMOUNT", &PP_AA_SMB, th->btn_bg, th->red, th->red, 2, PP_ACT_SFTP_UNMOUNT, 0);
        if (app->sftp_status[0]) pp_aa_text(fb, &PP_AA_SM, px + 602, fy + 16, app->sftp_status, th->orange);

        const char *rows_k[4] = { "1234567890.-", "qwertyuiop/", "asdfghjkl_:", "zxcvbnm@" };
        int ky = fy + 58;
        for (int r = 0; r < 4; r++) {
            int n = (int)strlen(rows_k[r]), kw = 60, kx = px;
            for (int c = 0; c < n; c++) {
                char kl[2] = { rows_k[r][c], '\0' };
                aa_btn(fb, app, kx, ky, kw, 40, kl, &PP_AA_SMB, th->btn_bg, th->border, th->text, 2, PP_ACT_SFTP_KEY, rows_k[r][c]);
                kx += kw + 6;
            }
            if (r == 3) {
                aa_btn(fb, app, kx, ky, 126, 40, "BACKSPACE", &PP_AA_XS, th->btn_bg, th->orange, th->orange, 2, PP_ACT_SFTP_KEY, 8);
                aa_btn(fb, app, kx + 134, ky, 96, 40, "CLEAR", &PP_AA_XS, th->btn_bg, th->red, th->red, 2, PP_ACT_SFTP_KEY, 127);
            }
            ky += 46;
        }
    } else if (app->settings_tab == PP_SET_MIDI) {
        pp_aa_text(fb, &PP_AA_LG, px, py - 4, "REKORDBOX 5 / 6 / 7 PC & MAC MIDI MODE", th->text);
        int ry = py + 50;
        for (int m = 0; m < PP_RB_CTRL_COUNT; m++) {
            int on = (st->rb_ctrl_mode == m);
            char lbl[64];
            if (m == 0) snprintf(lbl, sizeof(lbl), "OFF  (STANDALONE PRIME 4)");
            else snprintf(lbl, sizeof(lbl), "REKORDBOX MIDI: %s PROFILE", pp_rb_ctrl_name(m));
            aa_btn(fb, app, px, ry, pw, 54, lbl, &PP_AA_MD,
                   on ? th->blue : th->panel, on ? th->blue_txt : th->border,
                   on ? 0xFFFFFFFFu : th->text, 2, PP_ACT_RB_MODE, m);
            ry += 64;
        }
        aa_btn(fb, app, px, ry + 12, 360, 44, "EXPORT REKORDBOX .MIDI.CSV TEMPLATE", &PP_AA_SMB, 0xFF0E3A2Bu, th->green, th->green, 2, PP_ACT_RB_EXPORT_MAP, 0);
        pp_fill_rrect(fb, px, ry + 78, pw, 130, 3, th->panel);
        pp_rrect_outline(fb, px, ry + 78, pw, 130, 3, th->orange);
        pp_aa_text(fb, &PP_AA_SMB, px + 18, ry + 92, "IMPORTANT TECHNICAL NOTE (HONEST HARDWARE LIMIT):", th->orange);
        pp_aa_text(fb, &PP_AA_SM, px + 18, ry + 120, "1) Full MIDI Learn mapping works across Rekordbox 5, 6, and 7 via USB-MIDI / ALSA.", th->text);
        pp_aa_text(fb, &PP_AA_SM, px + 18, ry + 146, "2) Proprietary Pioneer USB HID Hardware Unlock requires genuine Pioneer/AlphaTheta hardware.", th->text_dim);
        pp_aa_text(fb, &PP_AA_SM, px + 18, ry + 172, pp_tr(app, "3) Exported .midi.csv saves to <drive>/openplatter/exports/ (fallback /data/openplatter/).", "3) Plik .midi.csv zapisuje sie w <dysk>/openplatter/exports/ (awaryjnie /data/openplatter/)."), th->text_dim);
    } else if (app->settings_tab == PP_SET_DRIVES) {
        switch_view(app, PP_VIEW_DRIVES);
    } else if (app->settings_tab == PP_SET_ABOUT) {
        pp_fill_rrect(fb, px, py + 12, pw, 354, 4, th->panel);
        pp_rrect_outline(fb, px, py + 12, pw, 354, 4, th->blue);
        pp_aa_text(fb, &PP_AA_XL, px + 32, py + 40, pp_tr(app, "Version 1.0.0  -  OpenPlatter by DJPD66", "Wersja 1.0.0  -  OpenPlatter by DJPD66"), th->text);
        pp_aa_text(fb, &PP_AA_MD, px + 32, py + 94, pp_tr(app, "Inspired by Pioneer / AlphaTheta XDJ-AZ", "Inspirowane konsola Pioneer / AlphaTheta XDJ-AZ"), th->orange);
        pp_aa_text(fb, &PP_AA_SM, px + 32, py + 138, pp_tr(app, "Standalone C/framebuffer DJ engine for Denon Prime 4 Gen 1 (JC11, RK3288, 4-core, 2 GB RAM).", "Autonomiczny silnik DJ C/framebuffer dla Denon Prime 4 Gen 1 (JC11, RK3288, 4 rdzenie, 2 GB RAM)."), th->text);
        pp_aa_text(fb, &PP_AA_SM, px + 32, py + 164, pp_tr(app, "Bootable directly via EngineX Dual Boot Switch 1.2.1 alongside Engine DJ & XDJ-XZ.", "Uruchamiany przez EngineX Dual Boot Switch 1.2.1 obok Engine DJ i XDJ-XZ."), th->text_dim);
        pp_aa_text(fb, &PP_AA_SM, px + 32, py + 200, "18 Dual Beat FX + LOW/MID/HI Iso, 6 Color FX, Release FX, 12 Pad Modes (incl. PAD FX & MEM CUE),", th->text_dim);
        pp_aa_text(fb, &PP_AA_SM, px + 32, py + 226, "Fader Start L/R, X-Fader Contour, USB/LINE, ZONE->Booth, Dual MIC 1/2, Talkover, EN/PL UI,", th->text_dim);
        pp_aa_text(fb, &PP_AA_SM, px + 32, py + 252, pp_tr(app, "Smart merge: RB + Engine DJ + Serato .crate + VirtualDJ + ID3v2/GEOB/FLAC tags.", "Inteligentne scalanie: RB + Engine DJ + Serato .crate + VirtualDJ + tagi ID3v2/GEOB/FLAC."), th->text_dim);
        pp_aa_text(fb, &PP_AA_SMB, px + 32, py + 294, pp_tr(app, "Engine/PIONEER/Serato/VDJ: RO (untouched) | OpenPlatter: <drive>/openplatter/ (or /data).", "Engine/PIONEER/Serato/VDJ: RO (nietkniete) | OpenPlatter: <dysk>/openplatter/ (lub /data)."), th->green);
        pp_aa_text(fb, &PP_AA_SM, px + 32, py + 322, pp_tr(app, "Rear power button: short hold (<2s) reboots EngineX; >=2s opens shutdown confirmation.", "Przycisk Power: krotko (<2s) restart EngineX; >=2s okno wylaczenia konsoli."), th->text_dim);

        /* OTA Update Card (https://djpd.pl/openplatter/update.php) */
        int uy = py + 382;
        pp_fill_rrect(fb, px, uy, pw, 124, 4, th->panel);
        pp_rrect_outline(fb, px, uy, pw, 124, 4, app->update_state == 3 ? th->green : th->border_hi);
        pp_aa_text(fb, &PP_AA_MD, px + 24, uy + 14, pp_tr(app, "SOFTWARE UPDATE  (djpd.pl)", "AKTUALIZACJA OPROGRAMOWANIA  (djpd.pl)"), th->text);
        const char *ust = app->update_status[0] ? app->update_status : pp_tr(app, "Server: https://djpd.pl/openplatter/update.php", "Serwer: https://djpd.pl/openplatter/update.php");
        pp_aa_text(fb, &PP_AA_SM, px + 24, uy + 48, ust, app->update_state == 3 ? th->green : (app->update_state == 5 ? th->orange : th->text_dim));
        if (app->update_changelog[0])
            pp_aa_text_clip(fb, &PP_AA_XS, px + 24, uy + 78, pw - 420, app->update_changelog, th->text_dim);
        aa_btn(fb, app, px + pw - 216, uy + 16, 194, 40, pp_tr(app, "CHECK UPDATES", "SPRAWDZ AKTUAL."), &PP_AA_XS, th->blue, th->blue_txt, 0xFFFFFFFFu, 2, PP_ACT_UPDATE_CHECK, 0);
        if (app->update_state == 3) {
            char dlbl[40];
            snprintf(dlbl, sizeof(dlbl), "%s v%s", pp_tr(app, "DOWNLOAD", "POBIERZ"), app->update_latest);
            aa_btn(fb, app, px + pw - 216, uy + 68, 194, 40, dlbl, &PP_AA_XS, 0xFF0E3A2Bu, th->green, th->green, 2, PP_ACT_UPDATE_INSTALL, 0);
        }
    }
}

/* =========================================================================
 * DRIVES / GRID / SEARCH / FILTER / TAG LIST / INFO / POWER MODAL
 * ========================================================================= */
static void render_drives(pp_app *app, uint32_t *fb, const pp_theme *th) {
    draw_utility_topbar(app, fb, th, pp_tr(app, "SOURCE / DRIVES", "ZRODLA / NOSNIKI"));
    int top_h = 56;
    pp_aa_text(fb, &PP_AA_SM, 24, top_h + 20,
               pp_tr(app, "Engine/PIONEER/Serato/VDJ: RO (UNTOUCHED)  |  CACHE & HISTORY: <drive>/openplatter/ (FALLBACK /data)",
                          "Engine/PIONEER/Serato/VDJ: RO (NIETKNIETE)  |  CACHE I HISTORIA: <dysk>/openplatter/ (LUB /data)"),
               th->text_dim);
    aa_btn(fb, app, PP_SCREEN_W - 180, top_h + 12, 156, 36, pp_tr(app, "RESCAN ALL", "SKANUJ WSZYSTKO"), &PP_AA_SMB, th->btn_bg, th->blue_txt, th->blue_txt, 2, PP_ACT_DRIVE_RESCAN, 0);

    int dy = top_h + 62;
    for (int i = 0; i < app->drive_count && dy + 72 < PP_SCREEN_H - 16; i++) {
        pp_drive *drv = &app->drives[i];
        pp_fill_rrect(fb, 24, dy, PP_SCREEN_W - 48, 66, 2, th->panel);
        pp_rrect_outline(fb, 24, dy, PP_SCREEN_W - 48, 66, 2, drv->locked ? th->orange : (drv->mounted ? th->green : th->border));
        pp_draw_drive_icon(fb, 40, dy + 22, drv->locked ? th->orange : th->blue_txt);
        char title[120];
        const char *m_tag = !drv->mounted ? pp_tr(app, "UNMOUNTED", "ODMONTOWANY") :
                            (drv->op_writable ? "MOUNTED [OP: RW]" : "MOUNTED [RO -> /data]");
        snprintf(title, sizeof(title), "%s  (%s)  -  %s", drv->label[0] ? drv->label : drv->dev_name,
                 pp_drive_kind_label(drv->kind), m_tag);
        pp_aa_text(fb, &PP_AA_MD, 66, dy + 10, title, th->text);
        char info[192];
        snprintf(info, sizeof(info), "%s | %llu / %llu MB free | %d %s | %s%s%s%s%s%s%s (cache:%d%s)",
                 drv->fs_type[0] ? drv->fs_type : "auto",
                 (unsigned long long)drv->free_mb, (unsigned long long)drv->total_mb, drv->track_count,
                 pp_tr(app, "tracks", "utw."),
                 drv->has_engine_dj ? "ENGINE " : "", drv->has_rb_old ? "RB-PDB " : "", drv->has_rb_new ? "RB-PLUS " : "",
                 drv->has_serato ? "SERATO " : "", drv->has_vdj ? "VDJ " : "",
                 drv->has_op_cache ? "OP-CACHE " : "", drv->has_op_history ? "OP-HIST " : "",
                 drv->op_cache_files, drv->has_op_history ? " +HIST" : "");
        pp_aa_text(fb, &PP_AA_SM, 66, dy + 36, info, th->text_dim);

        if (drv->locked) {
            pp_draw_lock_icon(fb, PP_SCREEN_W - 220, dy + 26, th->orange);
            pp_aa_text(fb, &PP_AA_SMB, PP_SCREEN_W - 198, dy + 24, pp_tr(app, "LOCKED (SATA)", "ZABLOK. (SATA)"), th->orange);
        } else if (drv->mounted) {
            aa_btn(fb, app, PP_SCREEN_W - 290, dy + 15, 120, 36, pp_tr(app, "BROWSE", "PRZEGLADAJ"), &PP_AA_SMB, th->btn_bg, th->blue_txt, th->blue_txt, 2, PP_ACT_DRIVE_BROWSE, i);
            aa_btn(fb, app, PP_SCREEN_W - 160, dy + 15, 120, 36, drv->eject_armed ? pp_tr(app, "CONFIRM!", "POTWIERDZ!") : pp_tr(app, "EJECT", "WYSUN"), &PP_AA_SMB,
                   drv->eject_armed ? th->red : th->btn_bg, th->red,
                   drv->eject_armed ? 0xFFFFFFFFu : th->red, 2, PP_ACT_DRIVE_UNMOUNT, i);
        } else {
            aa_btn(fb, app, PP_SCREEN_W - 160, dy + 15, 120, 36, pp_tr(app, "MOUNT", "ZAMONTUJ"), &PP_AA_SMB, th->btn_bg, th->green, th->green, 2, PP_ACT_DRIVE_MOUNT, i);
        }
        dy += 76;
    }
}

static void render_grid_editor(pp_app *app, uint32_t *fb, const pp_theme *th) {
    draw_utility_topbar(app, fb, th, "BEAT GRID EDITOR");
    int di = app->grid_deck & 3;
    pp_deck *d = &app->decks[di];
    char hdr[80];
    snprintf(hdr, sizeof(hdr), "DECK %d   |   %.2f BPM   |   1st Beat %u ms", di + 1, d->native_bpm, d->first_beat_ms);
    pp_aa_text(fb, &PP_AA_MD, 24, 76, hdr, th->text_dim);

    draw_scrolling_wf(app, fb, di, 24, 114, PP_SCREEN_W - 48, 300, 0);

    int by = 450;
    aa_btn(fb, app, 24,   by, 190, 58, "SET 1ST BEAT", &PP_AA_SMB, th->blue, th->blue_txt, 0xFFFFFFFFu, 2, PP_ACT_GRID_SET_ONE, di);
    aa_btn(fb, app, 228,  by, 140, 58, "SHIFT -10ms",  &PP_AA_SMB, th->btn_bg, th->border_hi, th->text, 2, PP_ACT_GRID_SHIFT, di * 1000 - 10 + 500);
    aa_btn(fb, app, 380,  by, 140, 58, "SHIFT +10ms",  &PP_AA_SMB, th->btn_bg, th->border_hi, th->text, 2, PP_ACT_GRID_SHIFT, di * 1000 + 10 + 500);
    aa_btn(fb, app, 534,  by, 120, 58, "BPM /2",       &PP_AA_SMB, th->btn_bg, th->orange, th->orange, 2, PP_ACT_GRID_BPM, di * 10 + 0);
    aa_btn(fb, app, 666,  by, 120, 58, "BPM x2",       &PP_AA_SMB, th->btn_bg, th->orange, th->orange, 2, PP_ACT_GRID_BPM, di * 10 + 1);
    aa_btn(fb, app, 798,  by, 120, 58, "BPM -0.1",     &PP_AA_SMB, th->btn_bg, th->border_hi, th->text, 2, PP_ACT_GRID_BPM, di * 10 + 2);
    aa_btn(fb, app, 930,  by, 120, 58, "BPM +0.1",     &PP_AA_SMB, th->btn_bg, th->border_hi, th->text, 2, PP_ACT_GRID_BPM, di * 10 + 3);
    aa_btn(fb, app, 1064, by, 192, 58, d->grid_locked ? "GRID LOCKED" : "LOCK GRID", &PP_AA_SMB,
           d->grid_locked ? th->orange : th->btn_bg, th->orange,
           d->grid_locked ? 0xFF000000u : th->orange, 2, PP_ACT_GRID_LOCK, di);
}

static void render_simple_overlay(pp_app *app, uint32_t *fb, const pp_theme *th) {
    const char *t = (app->view == PP_VIEW_SEARCH) ? pp_tr(app, "SEARCH", "SZUKAJ") :
                    (app->view == PP_VIEW_FILTER) ? pp_tr(app, "FILTER", "FILTR") :
                    (app->view == PP_VIEW_SHORTCUT) ? pp_tr(app, "SHORTCUT", "SKROTY") :
                    (app->view == PP_VIEW_TAGLIST) ? pp_tr(app, "TAG LIST", "LISTA TAGOW") :
                                                     pp_tr(app, "INFO", "INFORMACJE");
    draw_utility_topbar(app, fb, th, t);
    int top_h = 56;

    if (app->view == PP_VIEW_SHORTCUT) {
        pp_settings *st = &app->settings;
        int gw = (PP_SCREEN_W - 96) / 3, gh = 56;
        struct { const char *lbl; const char *val; int act; int arg; int on; } sc[15] = {
            { "DECK LAYOUT",     st->four_deck_view ? "4 DECK (2x2)" : "2 DECK",           PP_ACT_TOGGLE_4DECK, -1, st->four_deck_view },
            { "WAVEFORM COLOR",  wf_mode_name(st->wf_mode),                                 PP_ACT_TOGGLE_WFMODE, 0, 1 },
            { "KEY DISPLAY",     key_mode_name(st->key_display_mode),                       PP_ACT_KEY_MODE_CYCLE, 0, 1 },
            { "TIME MODE (ALL)", st->time_remain ? "REMAIN" : "ELAPSED",                    PP_ACT_SET_OPTION, 12, st->time_remain },
            { "PLAY MODE",       st->play_mode_cont ? "CONTINUE" : "SINGLE",                PP_ACT_SET_OPTION, 13, st->play_mode_cont },
            { "SMART CUE",       st->smart_cue ? "ON" : "OFF",                              PP_ACT_SET_OPTION, 8, st->smart_cue },
            { "HOT CUE AUTOLOAD",st->hotcue_autoload ? "ON" : "OFF",                        PP_ACT_SET_OPTION, 14, st->hotcue_autoload },
            { "AUTO CUE",        st->auto_cue ? "ON" : "OFF",                               PP_ACT_SET_OPTION, 2, st->auto_cue },
            { "EMERGENCY LOOP",  st->emergency_loop ? "ON (4 BEAT)" : "OFF",                PP_ACT_SET_OPTION, 9, st->emergency_loop },
            { "QUANTIZE",        st->quantize_default ? "ON" : "OFF",                       PP_ACT_SET_OPTION, 1, st->quantize_default },
            { "PLAY LOCK",       st->play_lock ? "ON" : "OFF",                              PP_ACT_SET_OPTION, 0, st->play_lock },
            { "INTERFACE THEME", st->theme_mode ? "LIGHT (DAY)" : "DARK (CLUB)",            PP_ACT_THEME_TOGGLE, 0, st->theme_mode },
            { "SHIFT MODIFIER",  app->shift_ui ? "ON (PAD CLEAR)" : "OFF",                  PP_ACT_SHIFT_UI, 0, app->shift_ui },
            { "SYNC MODE",       st->sync_mode_beat ? "BEAT SYNC" : "BPM SYNC",             PP_ACT_SET_OPTION, 5, st->sync_mode_beat },
            { "BEAT JUMP SIZE",  pp_dsp_default_beatjump(st->default_beatjump_idx) < 0.9 ? "1/2 BEAT" : "CYCLE SIZE", PP_ACT_SET_OPTION, 7, 1 },
        };
        for (int i = 0; i < 15; i++) {
            int col = i % 3, row = i / 3;
            int sx = 32 + col * (gw + 16), sy = top_h + 22 + row * (gh + 10);
            pp_fill_rrect(fb, sx, sy, gw, gh, 3, th->panel);
            pp_rrect_outline(fb, sx, sy, gw, gh, 3, sc[i].on ? th->blue : th->border);
            pp_aa_text(fb, &PP_AA_XS, sx + 14, sy + 8, sc[i].lbl, th->text_dim);
            pp_aa_text(fb, &PP_AA_SM, sx + 14, sy + 28, sc[i].val, sc[i].on ? th->blue_txt : th->text);
            add_hit(app, sx, sy, gw, gh, sc[i].act, sc[i].arg);
        }
        /* XDJ-AZ 4-Slot Playlist Bank */
        int pby = top_h + 368;
        pp_aa_text(fb, &PP_AA_SMB, 32, pby, "PLAYLIST BANK (XDJ-AZ QUICK RECALL)", th->text_dim);
        int bw = (PP_SCREEN_W - 96) / 4;
        for (int b = 0; b < 4; b++) {
            char bl[48];
            int slot = st->playlist_bank[b];
            if (slot >= 0 && slot < app->playlist_count) snprintf(bl, sizeof(bl), "BANK %d: %s", b + 1, app->playlists[slot].name);
            else snprintf(bl, sizeof(bl), "BANK %d: (EMPTY)", b + 1);
            aa_btn(fb, app, 32 + b * (bw + 10), pby + 28, bw, 48, bl, &PP_AA_XS, th->panel, th->border_hi, th->text, 2, PP_ACT_PL_BANK_OPEN, b);
        }
        /* Touch Gestures Guide */
        int gy = pby + 102;
        pp_fill_rrect(fb, 32, gy, PP_SCREEN_W - 64, 178, 4, th->panel);
        pp_rrect_outline(fb, 32, gy, PP_SCREEN_W - 64, 178, 4, th->border_hi);
        pp_aa_text(fb, &PP_AA_SMB, 52, gy + 16, "TOUCH GESTURES (XDJ-AZ / ENGINEX / PRIME 4 CAPACITIVE PANEL)", th->orange);
        pp_aa_text(fb, &PP_AA_SM, 52, gy + 48,  "1. 2-Finger PINCH / SPREAD on scrolling waveform  ->  Smooth waveform Zoom In / Out", th->text);
        pp_aa_text(fb, &PP_AA_SM, 52, gy + 74,  "2. Drag horizontally on overview waveform  ->  Needle Search / Instant Seek", th->text);
        pp_aa_text(fb, &PP_AA_SM, 52, gy + 100, "3. Drag horizontally on scrolling waveform  ->  Touch Cue (headphone preview)", th->text);
        pp_aa_text(fb, &PP_AA_SM, 52, gy + 126, "4. Slide on X-PAD BEAT / COLOR FX bar  ->  Live parameter control  |  Tap TIME -> REMAIN/ELAPSED", th->text);
        pp_aa_text(fb, &PP_AA_SM, 52, gy + 150, "5. Swipe UP/DOWN in Browse -> Scroll list  |  Swipe LEFT/RIGHT on top bar -> WAVEFORM <-> BROWSE", th->text_dim);
        return;
    }

    if (app->view == PP_VIEW_SEARCH) {
        pp_fill_rrect(fb, 32, top_h + 32, PP_SCREEN_W - 64, 54, 2, th->panel);
        pp_rrect_outline(fb, 32, top_h + 32, PP_SCREEN_W - 64, 54, 2, th->blue);
        pp_aa_text(fb, &PP_AA_MD, 52, top_h + 49, app->search_query[0] ? app->search_query : "Type track, artist, or key...", th->text);
        const char *rows_q[3] = { "QWERTYUIOP", "ASDFGHJKL", "ZXCVBNM0123" };
        int ky = top_h + 126;
        for (int r = 0; r < 3; r++) {
            int n = (int)strlen(rows_q[r]), kw = 82, kx = 60 + r * 32;
            for (int c = 0; c < n; c++) {
                char kl[2] = { rows_q[r][c], '\0' };
                aa_btn(fb, app, kx, ky, kw, 58, kl, &PP_AA_MD, th->btn_bg, th->border_hi, th->text, 2, PP_ACT_SEARCH_KEY, rows_q[r][c]);
                kx += kw + 10;
            }
            ky += 70;
        }
        aa_btn(fb, app, 180, ky + 12, 340, 56, "SPACE", &PP_AA_MD, th->btn_bg, th->border_hi, th->text, 2, PP_ACT_SEARCH_KEY, ' ');
        aa_btn(fb, app, 540, ky + 12, 220, 56, "BACKSPACE", &PP_AA_SMB, th->btn_bg, th->orange, th->orange, 2, PP_ACT_SEARCH_KEY, 8);
        aa_btn(fb, app, 780, ky + 12, 220, 56, "SHOW RESULTS", &PP_AA_SMB, th->blue, th->blue_txt, 0xFFFFFFFFu, 2, PP_ACT_VIEW, PP_VIEW_BROWSE);
    } else if (app->view == PP_VIEW_FILTER) {
        aa_btn(fb, app, 32, top_h + 60, 320, 56, app->filter.active ? "FILTER: ACTIVE" : "FILTER: OFF", &PP_AA_MD,
               app->filter.active ? th->green : th->btn_bg, th->blue, th->text, 2, PP_ACT_FILTER_OPT, 0);
        aa_btn(fb, app, 380, top_h + 60, 320, 56, app->filter.key_match ? "HARMONIC KEY MATCH: ON" : "HARMONIC KEY MATCH: OFF", &PP_AA_SMB,
               app->filter.key_match ? th->blue : th->btn_bg, th->blue, th->text, 2, PP_ACT_FILTER_OPT, 1);
        char bbuf[40];
        snprintf(bbuf, sizeof(bbuf), "BPM TOLERANCE: +/-%d", app->filter.bpm_tol);
        aa_btn(fb, app, 728, top_h + 60, 320, 56, bbuf, &PP_AA_SMB, th->btn_bg, th->orange, th->orange, 2, PP_ACT_FILTER_OPT, 2);
        aa_btn(fb, app, 32, top_h + 150, 260, 54, "APPLY & BROWSE", &PP_AA_SMB, th->blue, th->blue_txt, 0xFFFFFFFFu, 2, PP_ACT_VIEW, PP_VIEW_BROWSE);
    } else {
        int ly = top_h + 44;
        if (app->view == PP_VIEW_TAGLIST) {
            for (int i = 0; i < app->track_count && ly + 42 < PP_SCREEN_H - 40; i++) {
                if (!app->tracks[i].tagged) continue;
                char ln[128];
                snprintf(ln, sizeof(ln), "%s - %s  (%.1f BPM | %s)", app->tracks[i].artist, app->tracks[i].title, app->tracks[i].bpm, app->tracks[i].key_str);
                aa_btn(fb, app, 32, ly, PP_SCREEN_W - 64, 38, ln, &PP_AA_SMB, th->panel, th->border, th->text, 2, PP_ACT_LOAD_TRACK, i * 10);
                ly += 44;
            }
            if (ly == top_h + 44) pp_aa_text(fb, &PP_AA_SM, 32, ly + 12, "No tagged tracks yet.", th->text_dim);
        } else {
            pp_deck *d = &app->decks[app->master_deck & 3];
            char l1[128], l2[128], l3[160], l4[160];
            snprintf(l1, sizeof(l1), "MASTER DECK %d: %s - %s", d->deck_idx + 1, d->artist, d->title);
            snprintf(l2, sizeof(l2), "BPM %.2f | KEY %s | DRIVES: %d | TRACKS: %d | PLAYLISTS: %d", d->bpm, d->key_str, app->drive_count, app->track_count, app->playlist_count);
            snprintf(l3, sizeof(l3), "OPENPLATTER CACHE: %d files (%llu KB) | fallback: %s", app->cache_file_count, (unsigned long long)app->cache_total_kb, app->cache_dir);
            if (d->loaded && d->track_id < (uint32_t)app->track_count) {
                const pp_track *mt = &app->tracks[d->track_id];
                char sb[16];
                pp_source_mask_badge(mt->src_mask, mt->source, sb, sizeof(sb));
                snprintf(l4, sizeof(l4), "SOURCE: %s  |  QUALITY SCORE: %d  |  GRID: %s  |  LANG: %s",
                         sb, mt->quality_score, mt->has_grid ? (mt->grid_stable ? "STABLE" : "OK") : "NONE",
                         app->settings.lang == PP_LANG_PL ? "POLSKI" : "ENGLISH");
            } else {
                snprintf(l4, sizeof(l4), "LANG: %s  |  HISTORY: <drive>/openplatter/history/history.txt",
                         app->settings.lang == PP_LANG_PL ? "POLSKI" : "ENGLISH");
            }
            pp_aa_text(fb, &PP_AA_MD, 32, ly, l1, th->text);
            pp_aa_text(fb, &PP_AA_SM, 32, ly + 32, l2, th->blue_txt);
            pp_aa_text(fb, &PP_AA_SM, 32, ly + 60, l3, th->green);
            pp_aa_text(fb, &PP_AA_SM, 32, ly + 88, l4, th->cyan);
            pp_aa_text(fb, &PP_AA_XL, 32, ly + 136, PP_APP_CREDIT, th->orange);
            pp_aa_text(fb, &PP_AA_MD, 32, ly + 184, PP_APP_INSPIRED, th->text_dim);
        }
    }
}

static void render_power_modal(pp_app *app, uint32_t *fb, const pp_theme *th) {
    pp_fill_rect_a(fb, 0, 0, PP_SCREEN_W, PP_SCREEN_H, 0xFF000000u, 195);
    int mw = 580, mh = 250;
    int mx = (PP_SCREEN_W - mw) / 2, my = (PP_SCREEN_H - mh) / 2;
    pp_fill_rrect(fb, mx, my, mw, mh, 4, th->panel);
    pp_rrect_outline(fb, mx, my, mw, mh, 4, th->red);
    pp_aa_text_center(fb, &PP_AA_LG, mx, my + 24, mw, 36, pp_tr(app, "POWER OFF CONSOLE?", "WYLACZYC KONSOLE?"), th->text);
    pp_aa_text_center(fb, &PP_AA_SM, mx, my + 68, mw, 24, pp_tr(app, "Hold <2s = Reboot EngineX   |   Hold >=2s = Power Off", "Krotko <2s = Restart EngineX   |   Dlugo >=2s = Wylacz"), th->text_dim);
    aa_btn(fb, app, mx + 28,  my + 134, 166, 62, pp_tr(app, "POWER OFF", "WYLACZ"),      &PP_AA_SMB, 0xFF7F1D1Du, th->red,   0xFFFFFFFFu, 3, PP_ACT_POWER_CONFIRM, 0);
    aa_btn(fb, app, mx + 207, my + 134, 166, 62, pp_tr(app, "REBOOT ENGINEX", "RESTART EX"), &PP_AA_SMB, th->btn_bg,  th->orange, th->orange,   3, PP_ACT_POWER_REBOOT_EX, 0);
    aa_btn(fb, app, mx + 386, my + 134, 166, 62, pp_tr(app, "CANCEL", "ANULUJ"),         &PP_AA_SMB, th->btn_bg,  th->blue, th->text,  3, PP_ACT_POWER_CANCEL, 0);
}

/* =========================================================================
 * Boot Loading Splash Screen (shown live on /dev/fb0 during Prime 4 startup)
 * ========================================================================= */
void pp_ui_render_boot(const pp_app *app, uint32_t *fb, int pct, const char *stage) {
    if (!fb) return;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    pp_fill_rect(fb, 0, 0, PP_SCREEN_W, PP_SCREEN_H, 0xFF000000u);

    /* Subtle top & bottom AlphaTheta accent hairlines */
    pp_fill_rect(fb, 0, 0, PP_SCREEN_W, 3, 0xFF0099FFu);
    pp_fill_rect(fb, 0, PP_SCREEN_H - 3, PP_SCREEN_W, 3, 0xFF0099FFu);

    /* Center brand badge card */
    int cw = 720, ch = 310;
    int cx = (PP_SCREEN_W - cw) / 2;
    int cy = (PP_SCREEN_H - ch) / 2 - 20;
    pp_fill_rrect(fb, cx, cy, cw, ch, 8, 0xFF101318u);
    pp_rrect_outline(fb, cx, cy, cw, ch, 8, 0xFF283447u);
    pp_fill_rect(fb, cx + 180, cy + 54, cw - 360, 2, 0xFF0099FFu);

    pp_aa_text_center(fb, &PP_AA_XL, cx, cy + 72, cw, 56, "OpenPlatter", 0xFFFFFFFFu);
    pp_aa_text_center(fb, &PP_AA_MD, cx, cy + 128, cw, 28, pp_tr(app, "Version 1.0.0  -  by DJPD66", "Wersja 1.0.0  -  by DJPD66"), 0xFF00B8FFu);
    pp_aa_text_center(fb, &PP_AA_SM, cx, cy + 162, cw, 24, pp_tr(app, "Inspired by Pioneer / AlphaTheta XDJ-AZ", "Inspirowane konsola Pioneer / AlphaTheta XDJ-AZ"), 0xFFFF9500u);

    /* Progress bar */
    int bx = cx + 64, by = cy + 216, bw = cw - 128, bh = 16;
    pp_fill_rrect(fb, bx, by, bw, bh, 4, 0xFF1D222Bu);
    pp_rrect_outline(fb, bx, by, bw, bh, 4, 0xFF334155u);
    int fw = (bw * pct) / 100;
    if (fw > 4) pp_fill_rrect(fb, bx, by, fw, bh, 4, 0xFF00B8FFu);

    char pbuf[24];
    snprintf(pbuf, sizeof(pbuf), "%d%%", pct);
    pp_aa_text(fb, &PP_AA_SM, bx, by + 28, stage ? stage : pp_tr(app, "Initializing system...", "Inicjalizacja systemu..."), 0xFFD0D8E4u);
    pp_aa_text_center(fb, &PP_AA_SMB, bx + bw - 60, by + 26, 60, 22, pbuf, 0xFF00B8FFu);

    pp_aa_text_center(fb, &PP_AA_XS, 0, PP_SCREEN_H - 46, PP_SCREEN_W, 20,
                      "Denon Prime 4 Gen 1 (RK3288, 4-core, 2 GB RAM)  |  Engine Library/PIONEER: RO  |  openplatter/: RW (fallback /data)", 0xFF6B788Cu);
}

/* =========================================================================
 * Main Render Entrypoint + ~140ms View Transition Crossfade (zero idle copy)
 * ========================================================================= */
void pp_ui_render(pp_app *app, uint32_t *fb) {
    pthread_mutex_lock(&app->ui_lock);
    app->hit_count = 0;

    pp_theme th = get_theme(app);
    pp_fill_rect(fb, 0, 0, PP_SCREEN_W, PP_SCREEN_H, th.bg);

    switch (app->view) {
        case PP_VIEW_PERF:     render_perform(app, fb, &th); break;
        case PP_VIEW_BROWSE:   render_browse(app, fb, &th); break;
        case PP_VIEW_SETTINGS: render_settings(app, fb, &th); break;
        case PP_VIEW_DRIVES:   render_drives(app, fb, &th); break;
        case PP_VIEW_GRID:     render_grid_editor(app, fb, &th); break;
        default:               render_simple_overlay(app, fb, &th); break;
    }

    if (app->power_prompt_open) render_power_modal(app, fb, &th);

    /* Only run crossfade memcpy during active transitions (saves ~240 MB/s on RK3288!) */
    if (g_has_prev_fb && app->view_anim_start_ms > 0 && app->now_ms >= app->view_anim_start_ms) {
        uint64_t dt = app->now_ms - app->view_anim_start_ms;
        if (dt < 140ULL) {
            uint8_t a = (uint8_t)(dt * 255ULL / 140ULL);
            size_t total = (size_t)PP_SCREEN_W * PP_SCREEN_H;
            for (size_t i = 0; i < total; i++) fb[i] = pp_blend(g_prev_fb[i], fb[i], a);
        } else {
            app->view_anim_start_ms = 0;
            memcpy(g_prev_fb, fb, (size_t)PP_SCREEN_W * PP_SCREEN_H * sizeof(uint32_t));
        }
    } else if (!g_has_prev_fb) {
        memcpy(g_prev_fb, fb, (size_t)PP_SCREEN_W * PP_SCREEN_H * sizeof(uint32_t));
        g_has_prev_fb = 1;
    }

    if (app->toast[0] && app->now_ms < app->toast_until_ms) {
        int tw = 440, th_h = 36;
        int tx = (PP_SCREEN_W - tw) / 2, ty = 78;
        pp_fill_rrect(fb, tx, ty, tw, th_h, 3, th.panel);
        pp_rrect_outline(fb, tx, ty, tw, th_h, 3, th.blue);
        pp_aa_text_center(fb, &PP_AA_SMB, tx, ty, tw, th_h, app->toast, th.text);
    }

    pthread_mutex_unlock(&app->ui_lock);
}

/* =========================================================================
 * Touch Dispatcher (preserves every PP_ACT_* hitbox)
 * ========================================================================= */
static void edit_sftp_char(pp_app *app, int ch) {
    char *dst = NULL;
    size_t cap = 0;
    char port_tmp[16];
    if (app->sftp_edit_field == 0)      { dst = app->settings.sftp_host; cap = sizeof(app->settings.sftp_host); }
    else if (app->sftp_edit_field == 1) {
        snprintf(port_tmp, sizeof(port_tmp), "%d", app->settings.sftp_port > 0 ? app->settings.sftp_port : 22);
        dst = port_tmp; cap = sizeof(port_tmp);
    }
    else if (app->sftp_edit_field == 2) { dst = app->settings.sftp_user; cap = sizeof(app->settings.sftp_user); }
    else if (app->sftp_edit_field == 3) { dst = app->settings.sftp_pass; cap = sizeof(app->settings.sftp_pass); }
    else                                { dst = app->settings.sftp_path; cap = sizeof(app->settings.sftp_path); }

    size_t n = strlen(dst);
    if (ch == 127) { dst[0] = '\0'; }
    else if (ch == 8) { if (n > 0) dst[n - 1] = '\0'; }
    else if (ch >= 32 && ch < 127 && n + 1 < cap) { dst[n] = (char)ch; dst[n + 1] = '\0'; }

    if (app->sftp_edit_field == 1) {
        int p = atoi(port_tmp);
        if (p < 0) p = 0;
        if (p > 65535) p = 65535;
        app->settings.sftp_port = p;
    }
}

/* Active multi-touch gesture drag state */
static pp_hit g_drag_hit = {0, 0, 0, 0, PP_ACT_NONE, 0};
static int g_drag_start_x = 0, g_drag_start_y = 0;
static int g_drag_last_y = 0;
static int g_drag_in_browse = 0;
static int g_drag_in_header = 0;
static int g_held_pad_fx_deck = -1, g_held_pad_fx_idx = -1;
static int g_held_gate_deck = -1, g_held_gate_idx = -1;

void pp_ui_handle_pinch(pp_app *app, int cx, int cy, float scale_delta) {
    (void)cx;
    if (!app || app->view != PP_VIEW_PERF) return;
    if (cy < 72 || cy > 500) return; /* Only pinch inside waveform area */
    static float accum = 1.0f;
    accum *= scale_delta;
    if (accum >= 1.15f) {
        if (app->settings.wf_zoom < 6) {
            app->settings.wf_zoom++;
            char zb[32];
            snprintf(zb, sizeof(zb), "WAVEFORM ZOOM: %d / 6", app->settings.wf_zoom);
            show_toast(app, zb);
        }
        accum = 1.0f;
    } else if (accum <= 0.87f) {
        if (app->settings.wf_zoom > 0) {
            app->settings.wf_zoom--;
            char zb[32];
            snprintf(zb, sizeof(zb), "WAVEFORM ZOOM: %d / 6", app->settings.wf_zoom);
            show_toast(app, zb);
        }
        accum = 1.0f;
    }
}

void pp_ui_handle_touch(pp_app *app, int type, int x, int y) {
    if (!app) return;
    pp_mixer *mx = &app->mixer;
    pp_settings *st = &app->settings;

    if (type == 3) {
        /* Release held momentary pads (GATE CUE & PAD FX) */
        if (g_held_pad_fx_idx >= 0) {
            pp_dsp_pad_fx(app, g_held_pad_fx_deck, g_held_pad_fx_idx, 0);
            g_held_pad_fx_idx = -1;
        }
        if (g_held_gate_idx >= 0) {
            pp_dsp_gate_cue(app, g_held_gate_deck, g_held_gate_idx, 0);
            g_held_gate_idx = -1;
        }
        /* Top bar horizontal swipe switches WAVEFORM <-> BROWSE */
        if (g_drag_in_header) {
            int dx = x - g_drag_start_x;
            if (dx < -110 && app->view == PP_VIEW_PERF) switch_view(app, PP_VIEW_BROWSE);
            else if (dx > 110 && app->view == PP_VIEW_BROWSE) switch_view(app, PP_VIEW_PERF);
        }
        g_drag_hit.action = PP_ACT_NONE;
        g_drag_in_browse = 0;
        g_drag_in_header = 0;
        mx->bfx_xpad_active = 0;
        mx->bfx2_xpad_active = 0;
        return;
    }

    if (type == 2) {
        /* Continuous drag gestures: Overview Needle Search, Touch Cue, X-Pad, Color FX, Browse Swipe Scroll */
        if (g_drag_hit.w > 0) {
            if (g_drag_hit.action == PP_ACT_DECK_SEEK) {
                pp_dsp_seek_frac(app, g_drag_hit.arg, (double)(x - g_drag_hit.x) / (double)g_drag_hit.w);
                return;
            } else if (g_drag_hit.action == PP_ACT_DECK_TOUCH_CUE) {
                pp_dsp_trigger_touch_cue(app, g_drag_hit.arg, (double)(x - g_drag_hit.x) / (double)g_drag_hit.w);
                return;
            } else if (g_drag_hit.action == PP_ACT_BFX_XPAD) {
                float f = (float)(x - g_drag_hit.x) / (float)g_drag_hit.w;
                if (f < 0.0f) f = 0.0f;
                if (f > 1.0f) f = 1.0f;
                mx->bfx_xpad_x = f;
                mx->bfx_beat_idx = (int)(f * 5.99f);
                mx->bfx_xpad_active = 1;
                return;
            } else if (g_drag_hit.action == PP_ACT_BFX2_XPAD) {
                float f = (float)(x - g_drag_hit.x) / (float)g_drag_hit.w;
                if (f < 0.0f) f = 0.0f;
                if (f > 1.0f) f = 1.0f;
                mx->bfx2_xpad_x = f;
                mx->bfx2_beat_idx = (int)(f * 5.99f);
                mx->bfx2_xpad_active = 1;
                return;
            } else if (g_drag_hit.action == PP_ACT_CFX_PARAM) {
                float f = (float)(x - g_drag_hit.x) / (float)g_drag_hit.w;
                if (f < 0.0f) f = 0.0f;
                if (f > 1.0f) f = 1.0f;
                mx->cfx_param = f;
                return;
            }
        }
        if (g_drag_in_browse) {
            int dy = g_drag_last_y - y;
            if (abs(dy) >= 28) {
                int step = (dy > 0) ? 1 : -1;
                if (app->browse_mode == 0 && app->selected_pl >= 0 && g_drag_start_x < 360) {
                    app->pl_scroll += step;
                    if (app->pl_scroll < 0) app->pl_scroll = 0;
                    if (app->pl_scroll >= app->playlist_count)
                        app->pl_scroll = app->playlist_count > 0 ? app->playlist_count - 1 : 0;
                } else if (app->browse_mode == 2) {
                    app->history_scroll += step;
                    if (app->history_scroll < 0) app->history_scroll = 0;
                    if (app->history_scroll >= app->history_count)
                        app->history_scroll = app->history_count > 0 ? app->history_count - 1 : 0;
                } else {
                    app->track_scroll += step;
                    if (app->track_scroll < 0) app->track_scroll = 0;
                    if (app->track_scroll >= app->filtered_count)
                        app->track_scroll = app->filtered_count > 0 ? app->filtered_count - 1 : 0;
                }
                g_drag_last_y = y;
            }
        }
        return;
    }

    if (type != 1) return;

    g_drag_start_x = x;
    g_drag_start_y = y;
    g_drag_last_y = y;
    g_drag_in_header = (y < 72);
    g_drag_in_browse = (app->view == PP_VIEW_BROWSE && x >= 100 && y >= 108 && y < PP_SCREEN_H - 96);

    pthread_mutex_lock(&app->ui_lock);
    pp_hit hit = {0, 0, 0, 0, PP_ACT_NONE, 0};
    for (int i = app->hit_count - 1; i >= 0; i--) {
        const pp_hit *h = &app->hits[i];
        if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h) {
            hit = *h;
            break;
        }
    }
    pthread_mutex_unlock(&app->ui_lock);

    g_drag_hit = hit;
    if (hit.action == PP_ACT_NONE) return;

    switch (hit.action) {
        case PP_ACT_VIEW:            switch_view(app, hit.arg); break;
        case PP_ACT_CLOSE_OVERLAY:   switch_view(app, PP_VIEW_PERF); break;
        case PP_ACT_TOGGLE_4DECK:
            if (hit.arg == 0) st->four_deck_view = 0;
            else if (hit.arg == 1) st->four_deck_view = 1;
            else st->four_deck_view = !st->four_deck_view;
            if (!st->four_deck_view) { app->active_left_deck = 0; app->active_right_deck = 1; }
            pp_dsp_save_settings(app);
            show_toast(app, st->four_deck_view ? "4-DECK VIEW" : "2-DECK VIEW");
            break;
        case PP_ACT_TIME_MODE: {
            int di = hit.arg & 3;
            app->decks[di].time_remain = !app->decks[di].time_remain;
            char tb[32];
            snprintf(tb, sizeof(tb), "DECK %d: %s", di + 1, app->decks[di].time_remain ? "REMAIN" : "ELAPSED");
            show_toast(app, tb);
        } break;
        case PP_ACT_BEATJUMP_SIZE: {
            int di = hit.arg & 3;
            pp_dsp_beatjump_size_cycle(app, di);
            char jb[32];
            if (app->decks[di].beatjump_beats < 0.9) snprintf(jb, sizeof(jb), "BEAT JUMP: 1/2 BEAT");
            else snprintf(jb, sizeof(jb), "BEAT JUMP: %.0f BEATS", app->decks[di].beatjump_beats);
            show_toast(app, jb);
        } break;
        case PP_ACT_TOGGLE_WFMODE:   st->wf_mode = (st->wf_mode + 1) % 3; pp_dsp_save_settings(app); show_toast(app, wf_mode_name(st->wf_mode)); break;
        case PP_ACT_THEME_TOGGLE:    st->theme_mode = !st->theme_mode; pp_dsp_save_settings(app); show_toast(app, st->theme_mode ? "LIGHT THEME" : "DARK THEME"); break;
        case PP_ACT_KEY_MODE_CYCLE:  st->key_display_mode = (st->key_display_mode + 1) % 3; pp_dsp_save_settings(app); show_toast(app, key_mode_name(st->key_display_mode)); break;
        case PP_ACT_ZOOM_IN:         st->wf_zoom = (st->wf_zoom >= 6) ? 0 : (st->wf_zoom + 1); break;
        case PP_ACT_ZOOM_OUT:        if (st->wf_zoom > 0) st->wf_zoom--; break;
        case PP_ACT_TOGGLE_PAD_BAR:  app->pad_bar_open = !app->pad_bar_open; break;

        case PP_ACT_DECK_PLAY:       pp_dsp_play_toggle(app, hit.arg); break;
        case PP_ACT_DECK_SYNC:       pp_dsp_sync_toggle(app, hit.arg); break;
        case PP_ACT_DECK_MASTER:     pp_dsp_set_master(app, hit.arg); break;
        case PP_ACT_DECK_MT:         app->decks[hit.arg & 3].master_tempo = !app->decks[hit.arg & 3].master_tempo; break;
        case PP_ACT_DECK_KEY_SYNC:   pp_dsp_key_sync(app, hit.arg); break;
        case PP_ACT_DECK_KEY_SHIFT:  pp_dsp_key_shift(app, hit.arg / 100, (hit.arg % 100) - 12); break;
        case PP_ACT_DECK_RANGE:      pp_dsp_tempo_range_cycle(app, hit.arg); break;
        case PP_ACT_DECK_SLIP:       pp_dsp_slip_toggle(app, hit.arg & 3); break;
        case PP_ACT_DECK_REVERSE:    pp_dsp_reverse_toggle(app, hit.arg); break;
        case PP_ACT_DECK_CENSOR:     pp_dsp_censor_toggle(app, hit.arg, !app->decks[hit.arg & 3].censor_active); break;
        case PP_ACT_DECK_BACKSPIN:   pp_dsp_backspin(app, hit.arg); break;
        case PP_ACT_DECK_LOOP_TOGGLE:{
            int di = hit.arg >= 100 ? hit.arg / 100 : hit.arg;
            double b = hit.arg >= 100 ? pow(2.0, (double)(hit.arg % 100) - 2.0) : app->decks[di & 3].loop_beats;
            pp_dsp_loop_toggle(app, di, b, 0);
        } break;
        case PP_ACT_DECK_LOOP_ROLL:{
            int di = hit.arg / 100;
            double b = pow(2.0, (double)(hit.arg % 100) - 3.0);
            pp_dsp_loop_toggle(app, di, b, 1);
        } break;
        case PP_ACT_DECK_LOOP_HALF:  pp_dsp_loop_scale(app, hit.arg, 0.5); break;
        case PP_ACT_DECK_LOOP_DOUBLE:pp_dsp_loop_scale(app, hit.arg, 2.0); break;
        case PP_ACT_DECK_HOTCUE: {
            int di = hit.arg / 10, pi = hit.arg % 10;
            if (app->decks[di & 3].pad_mode == PP_PAD_GATE_CUE && !app->shift_ui) {
                g_held_gate_deck = di; g_held_gate_idx = pi;
                pp_dsp_gate_cue(app, di, pi, 1);
            } else {
                pp_dsp_hotcue(app, di, pi, app->shift_ui);
            }
        } break;
        case PP_ACT_DECK_PAD_MODE:   app->decks[(hit.arg / 100) & 3].pad_mode = hit.arg % 100; break;
        case PP_ACT_DECK_SAMPLER:    pp_dsp_sampler_trigger(app, hit.arg & 7); break;
        case PP_ACT_DECK_SLICER:     pp_dsp_slicer_pad(app, (hit.arg / 100) & 3, hit.arg % 10, (hit.arg / 10) % 10); break;
        case PP_ACT_DECK_PAD_FX: {
            int di = (hit.arg / 10) & 3, pi = hit.arg % 10;
            g_held_pad_fx_deck = di; g_held_pad_fx_idx = pi;
            pp_dsp_pad_fx(app, di, pi, 1);
        } break;
        case PP_ACT_DECK_MEM_CUE_PAD:pp_dsp_mem_cue_pad(app, (hit.arg / 10) & 3, hit.arg % 10, app->shift_ui); break;
        case PP_ACT_MEM_CUE_ADD:     pp_dsp_mem_cue_add(app, hit.arg & 3); break;
        case PP_ACT_DECK_STEM_MUTE:  { int di = (hit.arg / 10) & 3, si = hit.arg % 10; app->decks[di].stem_mute[si & 3] = !app->decks[di].stem_mute[si & 3]; } break;
        case PP_ACT_DECK_BEATJUMP:   {
            static const double bj[8] = { -16, -8, -4, -1, 1, 4, 8, 16 };
            pp_dsp_beatjump(app, hit.arg / 100, bj[(hit.arg % 100) & 7]);
        } break;
        case PP_ACT_DECK_SEEK:       if (hit.w > 0) pp_dsp_seek_frac(app, hit.arg, (double)(x - hit.x) / (double)hit.w); break;
        case PP_ACT_DECK_TOUCH_CUE:  if (hit.w > 0) pp_dsp_trigger_touch_cue(app, hit.arg, (double)(x - hit.x) / (double)hit.w); break;

        case PP_ACT_CFX_MODE:        mx->cfx_mode = (mx->cfx_mode + 1) % PP_CFX_COUNT; break;
        case PP_ACT_CFX_TOGGLE:      mx->cfx_on = !mx->cfx_on; break;
        case PP_ACT_CFX_PARAM:       if (hit.w > 0) mx->cfx_param = (float)(x - hit.x) / (float)hit.w; break;
        case PP_ACT_BFX_MODE:        mx->bfx_mode = (mx->bfx_mode + 1) % PP_BFX_COUNT; break;
        case PP_ACT_BFX_TOGGLE:      mx->bfx_on = !mx->bfx_on; break;
        case PP_ACT_BFX_ROUTE:       mx->bfx_route = hit.arg; break;
        case PP_ACT_BFX_BEAT_DEC:    if (mx->bfx_beat_idx > 0) mx->bfx_beat_idx--; break;
        case PP_ACT_BFX_BEAT_INC:    if (mx->bfx_beat_idx < 8) mx->bfx_beat_idx++; break;
        case PP_ACT_BFX_XPAD:        if (hit.w > 0) { mx->bfx_xpad_x = (float)(x - hit.x) / (float)hit.w; mx->bfx_xpad_active = 1; } break;
        case PP_ACT_BFX2_MODE:       mx->bfx2_mode = (mx->bfx2_mode + 1) % PP_BFX_COUNT; break;
        case PP_ACT_BFX2_TOGGLE:     mx->bfx2_on = !mx->bfx2_on; break;
        case PP_ACT_BFX2_ROUTE:      mx->bfx2_route = hit.arg; break;
        case PP_ACT_BFX2_BEAT_DEC:   if (mx->bfx2_beat_idx > 0) mx->bfx2_beat_idx--; break;
        case PP_ACT_BFX2_BEAT_INC:   if (mx->bfx2_beat_idx < 8) mx->bfx2_beat_idx++; break;
        case PP_ACT_BFX2_XPAD:       if (hit.w > 0) { mx->bfx2_xpad_x = (float)(x - hit.x) / (float)hit.w; mx->bfx2_xpad_active = 1; } break;
        case PP_ACT_BFX_ASSIGN:      {
            int u = (hit.arg / 10) & 1, bit = hit.arg % 10;
            if (bit >= 0 && bit <= 4) mx->bfx_assign[u] ^= (1 << bit);
        } break;
        case PP_ACT_BFX_FREQ:
            if (hit.arg == 0) mx->bfx_freq_lo = !mx->bfx_freq_lo;
            else if (hit.arg == 1) mx->bfx_freq_mid = !mx->bfx_freq_mid;
            else mx->bfx_freq_hi = !mx->bfx_freq_hi;
            break;
        case PP_ACT_RELEASE_FX:      pp_dsp_release_fx(app, hit.arg); break;

        case PP_ACT_BROWSE_MODE:     app->browse_mode = hit.arg; app->selected_row = 0; app->track_scroll = 0; pp_library_rebuild_filter(app); break;
        case PP_ACT_SELECT_PL:       app->selected_pl = hit.arg; app->browse_mode = 0; app->track_scroll = 0; app->selected_row = 0; pp_library_rebuild_filter(app); break;
        case PP_ACT_SELECT_TRACK:    app->selected_row = hit.arg; break;
        case PP_ACT_PREVIEW_TRACK:   pp_dsp_trigger_touch_preview(app, (uint32_t)hit.arg, 0.25); show_toast(app, "TOUCH PREVIEW (HEADPHONES)"); break;
        case PP_ACT_LOAD_TRACK: {
            int tid = hit.arg / 10, di = hit.arg % 10;
            int rc = pp_dsp_load_track(app, di, (uint32_t)tid);
            if (rc == -2) show_toast(app, "PLAY LOCK ACTIVE - PAUSE DECK FIRST");
            else switch_view(app, PP_VIEW_PERF);
        } break;
        case PP_ACT_TAG_TRACK:       pp_library_toggle_tag(app, (uint32_t)hit.arg); break;
        case PP_ACT_SET_RATING:      pp_library_set_rating(app, (uint32_t)(hit.arg / 10), (uint8_t)(hit.arg % 10)); break;
        case PP_ACT_SORT_MODE:       st->sort_mode = (hit.arg >= 0) ? hit.arg : ((st->sort_mode + 1) % 7); pp_library_rebuild_filter(app); break;
        case PP_ACT_MATCH_MODE:      st->match_mode = (hit.arg >= 0) ? hit.arg : ((st->match_mode + 1) % 4); pp_library_rebuild_filter(app); { char mm[48]; snprintf(mm, sizeof(mm), "MATCH: %s", pp_match_mode_name(st->match_mode)); show_toast(app, mm); } break;
        case PP_ACT_SHIFT_UI:        app->shift_ui = !app->shift_ui; show_toast(app, app->shift_ui ? "SHIFT: ON (TAP PAD TO CLEAR)" : "SHIFT: OFF"); break;
        case PP_ACT_PL_BANK_OPEN:    if (st->playlist_bank[hit.arg & 3] >= 0) { app->selected_pl = st->playlist_bank[hit.arg & 3]; app->browse_mode = 0; pp_library_rebuild_filter(app); } break;
        case PP_ACT_HISTORY_EXPORT: {
            char ep[PP_PATH_MAX];
            if (pp_dsp_history_export_m3u(app, ep, sizeof(ep)) == 0) show_toast(app, "EXPORTED HISTORY .M3U8");
            else show_toast(app, "HISTORY EXPORT FAILED");
        } break;
        case PP_ACT_HISTORY_CLEAR:   pp_dsp_history_clear(app); show_toast(app, "HISTORY CLEARED"); break;
        case PP_ACT_HISTORY_LOAD:
            if (hit.arg >= 0 && hit.arg < app->history_count)
                pp_dsp_load_track(app, app->active_left_deck, app->history[hit.arg].track_id);
            break;

        case PP_ACT_DRIVE_RESCAN:    pp_drives_scan(app); pp_library_rescan_all(app); show_toast(app, "DRIVES RESCANNED [RO]"); break;
        case PP_ACT_DRIVE_MOUNT:     pp_drives_mount(app, hit.arg); pp_library_rescan_all(app); break;
        case PP_ACT_DRIVE_UNMOUNT: {
            int rc = pp_drives_unmount(app, hit.arg, 0);
            if (rc == -2) show_toast(app, "INTERNAL SATA IS LOCKED");
            else if (rc == 1) show_toast(app, "TAP AGAIN TO CONFIRM EJECT");
            else if (rc == 0) show_toast(app, "DRIVE EJECTED SAFELY");
        } break;
        case PP_ACT_DRIVE_BROWSE:    switch_view(app, PP_VIEW_BROWSE); break;

        case PP_ACT_SET_TAB:         app->settings_tab = hit.arg; switch_view(app, PP_VIEW_SETTINGS); break;
        case PP_ACT_SET_OPTION:
            switch (hit.arg) {
                case 0: st->play_lock = !st->play_lock; break;
                case 1: st->quantize_default = !st->quantize_default; break;
                case 2: st->auto_cue = !st->auto_cue; break;
                case 3: st->vinyl_default = !st->vinyl_default; break;
                case 4: st->auto_analyze = !st->auto_analyze; break;
                case 5: st->sync_mode_beat = !st->sync_mode_beat; break;
                case 7:
                    st->default_beatjump_idx = (st->default_beatjump_idx + 1) % 8;
                    for (int i = 0; i < PP_MAX_DECKS; i++)
                        app->decks[i].beatjump_beats = pp_dsp_default_beatjump(st->default_beatjump_idx);
                    break;
                case 8:  st->smart_cue = !st->smart_cue; break;
                case 9:  st->emergency_loop = !st->emergency_loop; show_toast(app, st->emergency_loop ? "EMERGENCY LOOP: ON" : "EMERGENCY LOOP: OFF"); break;
                case 10: st->perf_fast_render = !st->perf_fast_render; break;
                case 11: st->color_coding = !st->color_coding; break;
                case 12:
                    st->time_remain = !st->time_remain;
                    for (int i = 0; i < PP_MAX_DECKS; i++) app->decks[i].time_remain = st->time_remain;
                    break;
                case 13: st->play_mode_cont = !st->play_mode_cont; show_toast(app, st->play_mode_cont ? "PLAY MODE: CONTINUE" : "PLAY MODE: SINGLE"); break;
                case 14: st->hotcue_autoload = !st->hotcue_autoload; show_toast(app, st->hotcue_autoload ? "A.HOT CUE: ON" : "A.HOT CUE: OFF"); break;
                default: break;
            }
            pp_dsp_save_settings(app);
            break;
        case PP_ACT_LANG_SET:
            st->lang = (hit.arg == PP_LANG_PL) ? PP_LANG_PL : PP_LANG_EN;
            pp_dsp_save_settings(app);
            app->view_anim_from = app->view;
            app->view_anim_start_ms = app->now_ms;
            show_toast(app, st->lang == PP_LANG_PL ? "JEZYK: POLSKI (PRZELADOWANO)" : "LANGUAGE: ENGLISH (RELOADED)");
            break;
        case PP_ACT_XF_ASSIGN: {
            int ch = (hit.arg / 10) & 3, mode = hit.arg % 10;
            mx->xf_assign[ch] = (uint8_t)(mode % 3);
            pp_dsp_save_settings(app);
        } break;
        case PP_ACT_CH_SRC: {
            int ch = hit.arg & 3;
            mx->ch_src[ch] ^= 1;
            show_toast(app, mx->ch_src[ch] ? "CHANNEL SRC: LINE (EXT)" : "CHANNEL SRC: USB / DECK");
        } break;
        case PP_ACT_ZONE_OPT:
            if (hit.arg == 0) mx->fader_start_l = !mx->fader_start_l;
            else if (hit.arg == 1) mx->fader_start_r = !mx->fader_start_r;
            else if (hit.arg == 2) mx->xf_contour = (mx->xf_contour + 25) % 125;
            else if (hit.arg == 3) mx->zone_mode = (mx->zone_mode + 1) % 3;
            pp_dsp_save_settings(app);
            break;
        case PP_ACT_UPDATE_CHECK:
            pp_updater_check(app);
            show_toast(app, app->update_status);
            break;
        case PP_ACT_UPDATE_INSTALL:
            pp_updater_download(app);
            show_toast(app, app->update_status);
            break;
        case PP_ACT_MIXER_OPT:
            switch (hit.arg) {
                case 0: st->limiter_on = !st->limiter_on; break;
                case 1: st->limiter_thresh_db = (st->limiter_thresh_db <= -3.0f) ? -1.0f : ((st->limiter_thresh_db <= -1.0f) ? 0.0f : -3.0f); break;
                case 2: mx->master_att_db = (mx->master_att_db <= -9.0f) ? 0.0f : (mx->master_att_db - 3.0f); break;
                case 3: mx->master_mono = !mx->master_mono; break;
                case 4: mx->eq_iso_mode = !mx->eq_iso_mode; st->eq_iso_mode = mx->eq_iso_mode; break;
                case 5: mx->xfader_curve = (mx->xfader_curve + 1) % 3; st->xfader_curve = mx->xfader_curve; break;
                case 6: mx->ch_fader_curve = (mx->ch_fader_curve + 1) % 3; st->ch_fader_curve = mx->ch_fader_curve; break;
                case 7: mx->peak_hold = !mx->peak_hold; break;
                default: break;
            }
            pp_dsp_save_settings(app);
            break;
        case PP_ACT_AUDIO_OPT:
            switch (hit.arg) {
                case 0: st->comp_on = !st->comp_on; break;
                case 1: st->comp_thresh_db = (st->comp_thresh_db <= -20.0f) ? -6.0f : (st->comp_thresh_db - 4.0f); break;
                case 2: st->comp_ratio = (st->comp_ratio >= 6.0f) ? 1.5f : (st->comp_ratio + 1.5f); break;
                case 3: st->comp_makeup_db = (st->comp_makeup_db >= 6.0f) ? 0.0f : (st->comp_makeup_db + 1.5f); break;
                case 4: st->enhancer_on = !st->enhancer_on; break;
                case 5: st->enhancer_amount = (st->enhancer_amount >= 0.9f) ? 0.2f : (st->enhancer_amount + 0.2f); break;
                case 6: st->auto_gain_on = !st->auto_gain_on; break;
                default: break;
            }
            pp_dsp_save_settings(app);
            break;
        case PP_ACT_HP_OPT:
            if (hit.arg == 0) mx->split_cue = !mx->split_cue;
            else if (hit.arg == 1) mx->hp_mono = !mx->hp_mono;
            else if (hit.arg == 2) mx->cue_mix = (mx->cue_mix >= 0.95f) ? 0.0f : (mx->cue_mix + 0.25f);
            else if (hit.arg >= 10 && hit.arg < 14) mx->pfl[hit.arg - 10] = !mx->pfl[hit.arg - 10];
            break;
        case PP_ACT_MIC_OPT:
            if (hit.arg == 0) mx->mic_on[0] = !mx->mic_on[0];
            else if (hit.arg == 1) mx->mic_on[1] = !mx->mic_on[1];
            else if (hit.arg == 2) mx->mic_talkover = (mx->mic_talkover + 1) % 3;
            else if (hit.arg == 3) mx->mic_talkover_db = (mx->mic_talkover_db <= -24.0f) ? -6.0f : (mx->mic_talkover_db - 6.0f);
            else if (hit.arg == 4) mx->mic_gain[0] = (mx->mic_gain[0] >= 1.4f) ? 0.4f : (mx->mic_gain[0] + 0.2f);
            else if (hit.arg == 5) mx->mic_gain[1] = (mx->mic_gain[1] >= 1.4f) ? 0.4f : (mx->mic_gain[1] + 0.2f);
            else if (hit.arg == 6) mx->mic_echo = (mx->mic_echo >= 0.9f) ? 0.0f : (mx->mic_echo + 0.2f);
            break;

        case PP_ACT_SFTP_FIELD:     app->sftp_edit_field = hit.arg % 5; break;
        case PP_ACT_SFTP_KEY:       edit_sftp_char(app, hit.arg); break;
        case PP_ACT_SFTP_TOGGLE_RW: st->sftp_rw = !st->sftp_rw; pp_dsp_save_settings(app); break;
        case PP_ACT_SFTP_MOUNT:     pp_sftp_mount(app); show_toast(app, app->sftp_status); break;
        case PP_ACT_SFTP_UNMOUNT:   pp_sftp_unmount(app); show_toast(app, app->sftp_status); break;

        case PP_ACT_RB_MODE:        st->rb_ctrl_mode = hit.arg % PP_RB_CTRL_COUNT; st->rb_ctrl_active = (st->rb_ctrl_mode != 0); pp_dsp_save_settings(app); show_toast(app, pp_rb_ctrl_name(st->rb_ctrl_mode)); break;
        case PP_ACT_RB_EXPORT_MAP: {
            char mp[PP_PATH_MAX];
            if (pp_hw_export_rekordbox_midi_csv(app, mp, sizeof(mp)) == 0) show_toast(app, "EXPORTED REKORDBOX .MIDI.CSV");
            else show_toast(app, "MIDI CSV EXPORT FAILED");
        } break;

        case PP_ACT_GRID_OPEN:      app->grid_deck = hit.arg & 3; switch_view(app, PP_VIEW_GRID); break;
        case PP_ACT_GRID_SET_ONE:   pp_dsp_grid_set_downbeat(app, hit.arg); break;
        case PP_ACT_GRID_SHIFT:     pp_dsp_grid_shift_ms(app, hit.arg / 1000, (hit.arg % 1000) - 500); break;
        case PP_ACT_GRID_BPM: {
            int di = hit.arg / 10, op = hit.arg % 10;
            if (op == 0) pp_dsp_grid_bpm_adjust(app, di, 0.5, 0.0);
            else if (op == 1) pp_dsp_grid_bpm_adjust(app, di, 2.0, 0.0);
            else if (op == 2) pp_dsp_grid_bpm_adjust(app, di, 1.0, -0.1);
            else pp_dsp_grid_bpm_adjust(app, di, 1.0, +0.1);
        } break;
        case PP_ACT_GRID_LOCK:      app->decks[hit.arg & 3].grid_locked = !app->decks[hit.arg & 3].grid_locked; break;

        case PP_ACT_SEARCH_KEY: {
            size_t n = strlen(app->search_query);
            if (hit.arg == 8) { if (n > 0) app->search_query[n - 1] = '\0'; }
            else if (n + 1 < sizeof(app->search_query)) { app->search_query[n] = (char)hit.arg; app->search_query[n + 1] = '\0'; }
            pp_library_rebuild_filter(app);
        } break;
        case PP_ACT_FILTER_OPT:
            if (hit.arg == 0) app->filter.active = !app->filter.active;
            else if (hit.arg == 1) app->filter.key_match = !app->filter.key_match;
            else if (hit.arg == 2) app->filter.bpm_tol = (app->filter.bpm_tol >= 16) ? 2 : (app->filter.bpm_tol + 2);
            pp_library_rebuild_filter(app);
            break;

        case PP_ACT_POWER_CONFIRM:   app->shutdown_requested = 1; app->power_prompt_open = 0; app->running = 0; break;
        case PP_ACT_POWER_REBOOT_EX: app->reboot_to_enginex = 1;  app->power_prompt_open = 0; app->running = 0; break;
        case PP_ACT_POWER_CANCEL:    app->power_prompt_open = 0; break;
        case PP_ACT_EXIT_TO_ENGINEX: app->reboot_to_enginex = 1; app->running = 0; break;
        default: break;
    }
}
