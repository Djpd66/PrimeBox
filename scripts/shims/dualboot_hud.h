/* dualboot_hud.h — Shared lightweight on-screen HUD overlay & hit-testing header
 * for DualBoot Engine Prime4 (XDJ-RX3 1280x800 & XDJ-XZ 800x480).
 *
 * Single source of truth used by BOTH:
 *   - scripts/shims/fbshim-tsc.c   (touch hit-test, 2-tap safe eject, settings & section IPC)
 *   - DirectFB systems/fbdev/fbdev.c (injected in scripts/build-dualboot-prime4.sh)
 *
 * Design goals:
 *   - Centered in the empty middle of the top bar by default (DUALBOOT_HUD_POS=top-center;
 *     also supports top-right|top-left|bottom-right) so it never overlaps XDJ-RX3's
 *     top-right INFO button or top-left deck header.
 *   - ZERO FLICKER on single-buffered Prime 4 /dev/fb0: pre-renders the HUD pills into
 *     a compact in-RAM ARGB overlay buffer and composites pixels INLINE during
 *     fbdev_rotate_primary(), so /dev/fb0 never gets overwritten without the HUD and
 *     never performs slow uncached framebuffer readbacks.
 *   - Clean compact top bar (ALWAYS visible): [+] drawer toggle and [SET] Utility button only.
 *   - Expanded [+] drawer adds:
 *       Row 2: XDJ sections without dedicated Prime 4 keys (SRC, INFO, TAG, LNK, RB, MIC)
 *       Row 3 (only when media is mounted): per-slot media eject badges:
 *         USB1 / USB2  (removable USB flash/HDD — 2-tap confirm eject!)
 *         SD1  / SD2   (Prime 4 SD/SDHC/SDXC card — 2-tap confirm eject!)
 *         INT [lock]   (Engine Prime 4 internal SATA drive — LOCKED, cannot eject!)
 *   - Pure C99, zero external dependencies, safe for glibc 2.13 ARM32 soft-float.
 */
#ifndef DUALBOOT_HUD_H
#define DUALBOOT_HUD_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/time.h>

#define DB_HUD_STATE_USB_PATH  "/tmp/dualboot_usb_state"
#define DB_HUD_STATE_UI_PATH   "/tmp/dualboot_hud_ui"
#define DB_HUD_EJECT_REQ_PATH  "/tmp/dualboot_eject_req"
#define DB_HUD_MENU_REQ_PATH   "/tmp/dualboot_menu_req"
#define DB_HUD_CMD_REQ_PATH    "/tmp/dualboot_hud_cmd"

#define DB_HUD_POS_TOP_CENTER   0
#define DB_HUD_POS_TOP_RIGHT    1
#define DB_HUD_POS_TOP_LEFT     2
#define DB_HUD_POS_BOTTOM_RIGHT 3

#define DB_HUD_BTN_NONE         0
#define DB_HUD_BTN_SLOT1        1
#define DB_HUD_BTN_SLOT2        2
#define DB_HUD_BTN_SETTINGS     3
#define DB_HUD_BTN_DRAWER       4
#define DB_HUD_BTN_SOURCE       5
#define DB_HUD_BTN_INFO         6
#define DB_HUD_BTN_TAGLIST      7
#define DB_HUD_BTN_LINK         8
#define DB_HUD_BTN_REKORDBOX    9
#define DB_HUD_BTN_MIC          10
#define DB_HUD_BTN_MOUNTS       11
#define DB_HUD_BTN_NAV_TOGGLE   12
#define DB_HUD_BTN_NAV_UP       13
#define DB_HUD_BTN_NAV_DOWN     14
#define DB_HUD_BTN_NAV_OK       15
#define DB_HUD_BTN_NAV_BACK     16
#define DB_HUD_BTN_REMOUNT      17

#define DB_HUD_MAX_DRIVES       6
#define DB_HUD_BTN_DRV0         20
#define DB_HUD_BTN_DRV_ACT0     (DB_HUD_BTN_DRV0 + DB_HUD_MAX_DRIVES)

#define DB_HUD_MAX_BTNS         32
#define DB_HUD_ARM_MS           4000ULL
#define DB_HUD_FLASH_MS         1500ULL

/* Pre-rendered in-RAM ARGB overlay dimensions (covers expanded MOUNTS panel with
 * up to 6 large rows, including XDJ-XZ 800x480 scaled 1.6x to 1280x768 on Prime 4). */
#define DB_HUD_OVL_MAX_W        680
#define DB_HUD_OVL_MAX_H        540

typedef struct {
    int enabled;
    int pos;
    int slot1_mounted;
    int slot1_internal;
    int slot1_is_sd;
    int slot2_mounted;
    int slot2_internal;
    int slot2_is_sd;
    int hub2_active;
    char slot1_dev[24];
    char slot2_dev[24];
    int ndrives;
    char drv_dev[DB_HUD_MAX_DRIVES][24];
    char drv_lbl[DB_HUD_MAX_DRIVES][8];
    int drv_kind[DB_HUD_MAX_DRIVES]; /* 0=usb, 1=sd, 2=int */
    int drv_slot[DB_HUD_MAX_DRIVES]; /* 0=hub/waiting, 1=usb1, 2=usb2 */
    int ejecting;
    int drawer_open;      /* 1 = show expanded XDJ section row (SRC/INFO/TAG/LNK/RB/MIC/NAV) */
    int mounts_open;      /* 1 = show dedicated MOUNTS panel with big MOUNT/UNMOUNT buttons */
    int nav_open;         /* 1 = show pinned touch browse bar (BK/UP/DN/OK) */
    int armed_slot;       /* 0, 1, or 2 — 2-tap confirm pending */
    int locked_slot;      /* 0, 1, or 2 — briefly flashed when user taps INT lock */
    int menu_flash;       /* 1 while SET button tap feedback is active */
    unsigned long long armed_until_ms;
    unsigned long long locked_until_ms;
    unsigned long long menu_until_ms;
} DualBootHudState;

typedef struct {
    int id;               /* DB_HUD_BTN_* */
    int x, y, w, h;       /* logical coords inside [0..log_w) x [0..log_h) */
    char label[12];
    int icon;             /* 0=none, 1=eject, 2=padlock, 3=gear, 4=drive */
    int is_locked;
    int is_armed;
    int is_sd;
    int is_active;
    int is_mount_cta;     /* 1 = bright emerald MOUNT button */
    int is_eject_cta;     /* 1 = coral/red UNMOUNT button */
} DualBootHudBtn;

typedef struct {
    int active;
    int x0, y0, w, h;     /* landscape screen coords inside [0..land_w) x [0..land_h) */
    uint32_t px[DB_HUD_OVL_MAX_W * DB_HUD_OVL_MAX_H]; /* 0xAARRGGBB; AA==0 transparent */
} DualBootHudOverlay;

static unsigned long long db_hud_now_ms(void)
{
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0)
        return 0;
    return (unsigned long long)tv.tv_sec * 1000ULL +
           (unsigned long long)(tv.tv_usec / 1000);
}

static int db_hud_atoi(const char *s)
{
    int v = 0;
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        v = v * 10 + (*s - '0');
        s++;
    }
    return v;
}

static unsigned long long db_hud_atoull(const char *s)
{
    unsigned long long v = 0;
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s >= '0' && *s <= '9') {
        v = v * 10ULL + (unsigned long long)(*s - '0');
        s++;
    }
    return v;
}

static int db_hud_read_file(const char *path, char *buf, size_t cap)
{
    int fd = (int)syscall(SYS_openat, AT_FDCWD, path, O_RDONLY, 0);
    if (fd < 0) return -1;
    ssize_t n = syscall(SYS_read, fd, buf, cap - 1);
    syscall(SYS_close, fd);
    if (n <= 0) {
        buf[0] = '\0';
        return 0;
    }
    buf[n] = '\0';
    return (int)n;
}

static int db_hud_kv_int(const char *buf, const char *key, int def_val)
{
    const char *p = strstr(buf, key);
    if (!p) return def_val;
    /* Require line start or newline before key to avoid suffix collisions */
    if (p != buf && p[-1] != '\n') return def_val;
    return db_hud_atoi(p + strlen(key));
}

static unsigned long long db_hud_kv_ull(const char *buf, const char *key)
{
    const char *p = strstr(buf, key);
    if (!p) return 0;
    if (p != buf && p[-1] != '\n') return 0;
    return db_hud_atoull(p + strlen(key));
}

static void db_hud_load_env(DualBootHudState *st)
{
    const char *en = getenv("DUALBOOT_HUD");
    st->enabled = (en && *en) ? (db_hud_atoi(en) != 0) : 1;

    const char *pos = getenv("DUALBOOT_HUD_POS");
    st->pos = DB_HUD_POS_TOP_CENTER;
    if (pos && *pos) {
        if (strcmp(pos, "top-center") == 0)
            st->pos = DB_HUD_POS_TOP_CENTER;
        else if (strcmp(pos, "top-right") == 0)
            st->pos = DB_HUD_POS_TOP_RIGHT;
        else if (strcmp(pos, "top-left") == 0)
            st->pos = DB_HUD_POS_TOP_LEFT;
        else if (strcmp(pos, "bottom-right") == 0)
            st->pos = DB_HUD_POS_BOTTOM_RIGHT;
    }
}

static void db_hud_kv_str(const char *buf, const char *key, char *out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = '\0';
    const char *p = strstr(buf, key);
    if (!p) return;
    if (p != buf && p[-1] != '\n') return;
    p += strlen(key);
    while (*p == ' ' || *p == '\t') p++;
    size_t i = 0;
    while (*p && *p != '\n' && *p != '\r' && i + 1 < cap) {
        out[i++] = *p++;
    }
    while (i > 0 && (out[i - 1] == ' ' || out[i - 1] == '\t')) i--;
    out[i] = '\0';
}

static void db_hud_parse_drives(const char *buf, DualBootHudState *st)
{
    char raw[256];
    st->ndrives = 0;
    memset(st->drv_dev, 0, sizeof(st->drv_dev));
    memset(st->drv_lbl, 0, sizeof(st->drv_lbl));
    memset(st->drv_kind, 0, sizeof(st->drv_kind));
    memset(st->drv_slot, 0, sizeof(st->drv_slot));
    db_hud_kv_str(buf, "all_drives=", raw, sizeof(raw));
    if (!raw[0]) return;

    int n_int = 0, n_sd = 0, n_usb = 0;
    const char *p = raw;
    while (*p && st->ndrives < DB_HUD_MAX_DRIVES) {
        while (*p == ',' || *p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != ',') p++;
        size_t len = (size_t)(p - start);
        if (len == 0) continue;
        char tok[40];
        if (len >= sizeof(tok)) len = sizeof(tok) - 1;
        memcpy(tok, start, len);
        tok[len] = '\0';

        char *colon = strchr(tok, ':');
        int kind = 0;
        if (colon) {
            *colon = '\0';
            const char *ks = colon + 1;
            if (strcmp(ks, "int") == 0) kind = 2;
            else if (strcmp(ks, "sd") == 0) kind = 1;
            else kind = 0;
        }
        if (!tok[0]) continue;
        int idx = st->ndrives++;
        snprintf(st->drv_dev[idx], sizeof(st->drv_dev[idx]), "%.23s", tok);
        st->drv_kind[idx] = kind;
        if (kind == 2) {
            n_int++;
            if (n_int == 1) snprintf(st->drv_lbl[idx], sizeof(st->drv_lbl[idx]), "INT");
            else snprintf(st->drv_lbl[idx], sizeof(st->drv_lbl[idx]), "INT%d", n_int % 10);
        } else if (kind == 1) {
            n_sd++;
            if (n_sd == 1) snprintf(st->drv_lbl[idx], sizeof(st->drv_lbl[idx]), "SD");
            else snprintf(st->drv_lbl[idx], sizeof(st->drv_lbl[idx]), "SD%d", n_sd % 10);
        } else {
            n_usb++;
            snprintf(st->drv_lbl[idx], sizeof(st->drv_lbl[idx]), "USB%d", n_usb % 10);
        }
        if (st->slot1_dev[0] && strcmp(st->slot1_dev, tok) == 0)
            st->drv_slot[idx] = 1;
        else if (!st->hub2_active && st->slot2_dev[0] && strcmp(st->slot2_dev, tok) == 0)
            st->drv_slot[idx] = 2;
        else
            st->drv_slot[idx] = 0;
    }
}

static void db_hud_read_usb_state(DualBootHudState *st)
{
    char buf[1024];
    int ur = db_hud_read_file(DB_HUD_STATE_USB_PATH, buf, sizeof(buf));
    if (ur > 0) {
        db_hud_kv_str(buf, "slot1=", st->slot1_dev, sizeof(st->slot1_dev));
        db_hud_kv_str(buf, "slot2=", st->slot2_dev, sizeof(st->slot2_dev));
        st->slot1_mounted  = (st->slot1_dev[0] != '\0');
        st->slot1_internal = db_hud_kv_int(buf, "slot1_internal=", 0) ? 1 : 0;
        st->slot1_is_sd    = db_hud_kv_int(buf, "slot1_is_sd=", 0) ? 1 : 0;
        st->slot2_mounted  = (st->slot2_dev[0] != '\0');
        st->slot2_internal = db_hud_kv_int(buf, "slot2_internal=", 0) ? 1 : 0;
        st->slot2_is_sd    = db_hud_kv_int(buf, "slot2_is_sd=", 0) ? 1 : 0;
        st->hub2_active    = db_hud_kv_int(buf, "hub2_active=", 0) ? 1 : 0;
        st->ejecting       = db_hud_kv_int(buf, "ejecting=", 0) ? 1 : 0;
        db_hud_parse_drives(buf, st);
    } else if (ur < 0) {
        st->slot1_dev[0]   = '\0';
        st->slot2_dev[0]   = '\0';
        st->slot1_mounted  = 0;
        st->slot1_internal = 0;
        st->slot1_is_sd    = 0;
        st->slot2_mounted  = 0;
        st->slot2_internal = 0;
        st->slot2_is_sd    = 0;
        st->hub2_active    = 0;
        st->ndrives        = 0;
        st->ejecting       = 0;
    }
    /* ur == 0 preserves previous USB snapshot across any transient 0-byte read */
}

static void db_hud_read_ui_state(DualBootHudState *st, unsigned long long now)
{
    char buf[512];
    int ir = db_hud_read_file(DB_HUD_STATE_UI_PATH, buf, sizeof(buf));
    if (ir > 0) {
        st->drawer_open = db_hud_kv_int(buf, "drawer_open=", 0) ? 1 : 0;
        st->mounts_open = db_hud_kv_int(buf, "mounts_open=", 0) ? 1 : 0;
        st->nav_open    = db_hud_kv_int(buf, "nav_open=", 0) ? 1 : 0;
        if (st->mounts_open) st->drawer_open = 0;
        int as = db_hud_kv_int(buf, "armed_slot=", 0);
        unsigned long long au = db_hud_kv_ull(buf, "armed_until=");
        if ((as == 1 || as == 2) && au > now) {
            st->armed_slot = as;
            st->armed_until_ms = au;
        } else {
            st->armed_slot = 0;
            st->armed_until_ms = 0;
        }
        int ls = db_hud_kv_int(buf, "locked_slot=", 0);
        unsigned long long lu = db_hud_kv_ull(buf, "locked_until=");
        if ((ls == 1 || ls == 2) && lu > now) {
            st->locked_slot = ls;
            st->locked_until_ms = lu;
        } else {
            st->locked_slot = 0;
            st->locked_until_ms = 0;
        }
        unsigned long long mu = db_hud_kv_ull(buf, "menu_until=");
        if (mu > now) {
            st->menu_flash = 1;
            st->menu_until_ms = mu;
        } else {
            st->menu_flash = 0;
            st->menu_until_ms = 0;
        }
    } else if (ir < 0) {
        st->drawer_open     = 0;
        st->mounts_open     = 0;
        st->nav_open        = 0;
        st->armed_slot      = 0;
        st->armed_until_ms  = 0;
        st->locked_slot     = 0;
        st->locked_until_ms = 0;
        st->menu_flash      = 0;
        st->menu_until_ms   = 0;
    } else {
        /* ir == 0: preserve toggles, expire timers */
        if (st->armed_until_ms <= now)  { st->armed_slot = 0;  st->armed_until_ms = 0; }
        if (st->locked_until_ms <= now) { st->locked_slot = 0; st->locked_until_ms = 0; }
        if (st->menu_until_ms <= now)   { st->menu_flash = 0;  st->menu_until_ms = 0; }
    }
}

static void __attribute__((unused)) db_hud_read_state(DualBootHudState *st, unsigned long long now)
{
    db_hud_load_env(st);
    if (!st->enabled) {
        memset(st, 0, sizeof(*st));
        return;
    }
    db_hud_read_usb_state(st);
    db_hud_read_ui_state(st, now);
}

static void __attribute__((unused)) db_hud_write_ui_state(const DualBootHudState *st)
{
    char buf[256];
    int n = snprintf(buf, sizeof(buf),
                     "drawer_open=%d\n"
                     "mounts_open=%d\n"
                     "nav_open=%d\n"
                     "armed_slot=%d\narmed_until=%llu\n"
                     "locked_slot=%d\nlocked_until=%llu\n"
                     "menu_until=%llu\n",
                     st->drawer_open ? 1 : 0,
                     st->mounts_open ? 1 : 0,
                     st->nav_open ? 1 : 0,
                     st->armed_slot, st->armed_until_ms,
                     st->locked_slot, st->locked_until_ms,
                     st->menu_until_ms);
    if (n <= 0) return;
    /* Atomic temp-file + rename so readers never observe a half-written/truncated file */
    const char *tmp_path = "/tmp/dualboot_hud_ui.tmp";
    int fd = (int)syscall(SYS_openat, AT_FDCWD, tmp_path,
                          O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) {
        (void)syscall(SYS_write, fd, buf, (size_t)n);
        syscall(SYS_close, fd);
        if (rename(tmp_path, DB_HUD_STATE_UI_PATH) == 0)
            return;
    }
    fd = (int)syscall(SYS_openat, AT_FDCWD, DB_HUD_STATE_UI_PATH,
                      O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) {
        (void)syscall(SYS_write, fd, buf, (size_t)n);
        syscall(SYS_close, fd);
    }
}

/* Compute exact HUD button layout in logical screen coordinates [0..log_w) x [0..log_h).
 * Collapsed top bar (ALWAYS visible): [+] [MOUNTS] [SET]
 * Expanded [+] drawer: SRC INFO TAG LNK RB MIC NAV
 * Expanded [MOUNTS] panel: large per-drive rows with intuitive MOUNT / UNMOUNT / LOCK
 * Pinned NAV bar (when nav_open && !drawer_open && !mounts_open): BK UP DN OK */
static int db_hud_compute_layout(int log_w, int log_h,
                                 const DualBootHudState *st,
                                 DualBootHudBtn *btns, int max_btns)
{
    if (!st || !st->enabled || !btns || max_btns <= 0 || log_w <= 200 || log_h <= 120)
        return 0;

    int compact  = (log_w < 1000);
    int btn_h    = compact ? 26 : 32;
    int top_gap  = compact ? 8  : 12;
    int row_gap  = compact ? 6  : 8;
    int sec_gap  = compact ? 6  : 8;
    int margin   = compact ? 3  : 4;
    int drw_w    = compact ? 38 : 48;
    int mnt_w    = compact ? 72 : 90;
    int set_w    = compact ? 54 : 68;
    int sec_w    = compact ? 42 : 54;

    int y = (st->pos == DB_HUD_POS_BOTTOM_RIGHT)
            ? (log_h - margin - btn_h)
            : margin;

    int count = 0;
    DualBootHudBtn row1[3];
    memset(row1, 0, sizeof(row1));

    /* Primary clean top row: [+] [MOUNTS] [SET] */
    row1[count].id = DB_HUD_BTN_DRAWER;
    row1[count].w = drw_w; row1[count].h = btn_h;
    row1[count].is_active = st->drawer_open;
    snprintf(row1[count].label, sizeof(row1[count].label), st->drawer_open ? "X" : "+");
    count++;

    row1[count].id = DB_HUD_BTN_MOUNTS;
    row1[count].w = mnt_w; row1[count].h = btn_h;
    row1[count].icon = 4; /* drive icon */
    row1[count].is_active = st->mounts_open;
    snprintf(row1[count].label, sizeof(row1[count].label), "MOUNTS");
    count++;

    row1[count].id = DB_HUD_BTN_SETTINGS;
    row1[count].w = set_w; row1[count].h = btn_h;
    row1[count].icon = 3; /* gear */
    row1[count].is_active = st->menu_flash;
    snprintf(row1[count].label, sizeof(row1[count].label), "SET");
    count++;

    int total_w = 0;
    for (int i = 0; i < count; i++)
        total_w += row1[i].w + (i > 0 ? top_gap : 0);

    /* Optional horizontal shift for top-center mode (default +15% right on XDJ-RX3
     * so top bar clears rx3-toolkit's REMAIN bar while staying left of INFO). */
    int shift_px = 0;
    if (st->pos == DB_HUD_POS_TOP_CENTER) {
        const char *sp = getenv("DUALBOOT_HUD_SHIFT_PCT");
        int pct = compact ? 0 : 15;
        if (sp && *sp) {
            int neg = 0;
            const char *q = sp;
            while (*q == ' ' || *q == '\t') q++;
            if (*q == '-') { neg = 1; q++; }
            else if (*q == '+') { q++; }
            if (*q >= '0' && *q <= '9') {
                int v = db_hud_atoi(q);
                if (v > 40) v = 40;
                pct = neg ? -v : v;
            }
        }
        shift_px = (log_w * pct) / 100;
    }
    int anchor_cx = (log_w / 2) + shift_px;

    int x;
    if (st->pos == DB_HUD_POS_TOP_LEFT)
        x = margin;
    else if (st->pos == DB_HUD_POS_TOP_CENTER)
        x = anchor_cx - (total_w / 2);
    else
        x = log_w - margin - total_w;
    if (x < margin) x = margin;
    if (x + total_w > log_w - margin) x = log_w - margin - total_w;

    int out = 0;
    for (int i = 0; i < count && out < max_btns; i++) {
        row1[i].x = x;
        row1[i].y = y;
        btns[out++] = row1[i];
        x += row1[i].w + top_gap;
    }

    int next_y = (st->pos == DB_HUD_POS_BOTTOM_RIGHT)
                 ? (y - row_gap - btn_h)
                 : (y + btn_h + row_gap);

    /* Dedicated [MOUNTS] panel: large finger-friendly rows with explicit MOUNT / UNMOUNT / LOCK */
    if (st->mounts_open) {
        int m_row_h   = compact ? 36 : 46;
        int m_gap     = compact ? 6  : 8;
        int drv_w     = compact ? 156 : 210;
        int act_w     = compact ? 116 : 154;
        int panel_w   = drv_w + m_gap + act_w;
        int px;
        if (st->pos == DB_HUD_POS_TOP_LEFT)
            px = margin;
        else if (st->pos == DB_HUD_POS_TOP_CENTER)
            px = anchor_cx - (panel_w / 2);
        else
            px = log_w - margin - panel_w;
        if (px < margin) px = margin;
        if (px + panel_w > log_w - margin) px = log_w - margin - panel_w;

        int ry = (st->pos == DB_HUD_POS_BOTTOM_RIGHT)
                 ? (y - m_gap - m_row_h)
                 : (y + btn_h + m_gap);
        int dir = (st->pos == DB_HUD_POS_BOTTOM_RIGHT) ? -1 : 1;

        int n_rows = 0;
        if (st->ndrives > 0) {
            int nd = st->ndrives;
            if (nd > DB_HUD_MAX_DRIVES) nd = DB_HUD_MAX_DRIVES;
            for (int i = 0; i < nd && out + 1 < max_btns; i++) {
                int slot = st->drv_slot[i];
                int is_act = (slot == 1 || slot == 2);
                int is_int = (st->drv_kind[i] == 2);
                int is_sd  = (st->drv_kind[i] == 1);
                int is_armed = (!is_int && is_act && st->armed_slot == slot);

                /* Left big button: drive name + active status (tapping active opens Browse, inactive mounts + opens Browse) */
                DualBootHudBtn *b_drv = &btns[out++];
                memset(b_drv, 0, sizeof(*b_drv));
                b_drv->id = DB_HUD_BTN_DRV0 + i;
                b_drv->x = px; b_drv->y = ry;
                b_drv->w = drv_w; b_drv->h = m_row_h;
                b_drv->icon = is_int ? 2 : 4;
                b_drv->is_active = is_act;
                b_drv->is_sd     = is_sd;
                b_drv->is_locked = is_int;
                if (is_act)
                    snprintf(b_drv->label, sizeof(b_drv->label), "%s S%d", st->drv_lbl[i], slot);
                else if (st->hub2_active)
                    snprintf(b_drv->label, sizeof(b_drv->label), "%s HUB", st->drv_lbl[i]);
                else
                    snprintf(b_drv->label, sizeof(b_drv->label), "%s", st->drv_lbl[i]);

                /* Right big action button: MOUNT (green) / UNMOUNT (red) / EJ? (amber) / LOCK (amber padlock) */
                DualBootHudBtn *b_act = &btns[out++];
                memset(b_act, 0, sizeof(*b_act));
                b_act->id = DB_HUD_BTN_DRV_ACT0 + i;
                b_act->x = px + drv_w + m_gap; b_act->y = ry;
                b_act->w = act_w; b_act->h = m_row_h;
                b_act->is_sd     = is_sd;
                b_act->is_locked = is_int;
                b_act->is_armed  = is_armed;
                if (is_int) {
                    b_act->icon = 2;
                    snprintf(b_act->label, sizeof(b_act->label), "LOCK");
                } else if (is_act) {
                    b_act->is_eject_cta = 1;
                    if (st->ejecting) {
                        snprintf(b_act->label, sizeof(b_act->label), "WAIT..");
                    } else if (is_armed) {
                        b_act->icon = 1;
                        snprintf(b_act->label, sizeof(b_act->label), "EJ?");
                    } else {
                        b_act->icon = 1;
                        snprintf(b_act->label, sizeof(b_act->label), "UNMOUNT");
                    }
                } else {
                    b_act->is_mount_cta = 1;
                    snprintf(b_act->label, sizeof(b_act->label), "MOUNT");
                }

                ry += dir * (m_row_h + m_gap);
                n_rows++;
            }
        } else {
            /* Fallback when all_drives= is not populated yet: slot1 / slot2 rows */
            for (int s = 1; s <= 2 && out + 1 < max_btns; s++) {
                int mounted = (s == 1) ? st->slot1_mounted : st->slot2_mounted;
                if (!mounted) continue;
                int is_int = (s == 1) ? st->slot1_internal : st->slot2_internal;
                int is_sd  = (s == 1) ? st->slot1_is_sd : st->slot2_is_sd;
                int is_armed = (!is_int && st->armed_slot == s);

                DualBootHudBtn *b_drv = &btns[out++];
                memset(b_drv, 0, sizeof(*b_drv));
                b_drv->id = (s == 1) ? DB_HUD_BTN_SLOT1 : DB_HUD_BTN_SLOT2;
                b_drv->x = px; b_drv->y = ry;
                b_drv->w = drv_w; b_drv->h = m_row_h;
                b_drv->icon = is_int ? 2 : 4;
                b_drv->is_active = 1;
                b_drv->is_sd     = is_sd;
                b_drv->is_locked = is_int;
                snprintf(b_drv->label, sizeof(b_drv->label),
                         is_int ? "INT S%d" : (is_sd ? "SD%d ON" : "USB%d ON"), s);

                DualBootHudBtn *b_act = &btns[out++];
                memset(b_act, 0, sizeof(*b_act));
                b_act->id = (s == 1) ? DB_HUD_BTN_SLOT1 : DB_HUD_BTN_SLOT2;
                b_act->x = px + drv_w + m_gap; b_act->y = ry;
                b_act->w = act_w; b_act->h = m_row_h;
                b_act->is_sd     = is_sd;
                b_act->is_locked = is_int;
                b_act->is_armed  = is_armed;
                if (is_int) {
                    b_act->icon = 2;
                    snprintf(b_act->label, sizeof(b_act->label), "LOCK");
                } else {
                    b_act->is_eject_cta = 1;
                    b_act->icon = st->ejecting ? 0 : 1;
                    snprintf(b_act->label, sizeof(b_act->label),
                             st->ejecting ? "WAIT.." : (is_armed ? "EJ?" : "UNMOUNT"));
                }
                ry += dir * (m_row_h + m_gap);
                n_rows++;
            }
        }

        if (n_rows == 0 && out < max_btns) {
            DualBootHudBtn *b = &btns[out++];
            memset(b, 0, sizeof(*b));
            b->id = DB_HUD_BTN_REMOUNT;
            b->x = px; b->y = ry;
            b->w = panel_w; b->h = m_row_h;
            b->is_mount_cta = 1;
            snprintf(b->label, sizeof(b->label), "REMOUNT");
        }
        return out;
    }

    /* Expanded [+] drawer: unmapped XDJ sections + NAV touch bar toggle */
    if (st->drawer_open) {
        static const struct { int id; const char *lbl; } k_secs[7] = {
            { DB_HUD_BTN_SOURCE,     "SRC"  },
            { DB_HUD_BTN_INFO,       "INFO" },
            { DB_HUD_BTN_TAGLIST,    "TAG"  },
            { DB_HUD_BTN_LINK,       "LNK"  },
            { DB_HUD_BTN_REKORDBOX,  "RB"   },
            { DB_HUD_BTN_MIC,        "MIC"  },
            { DB_HUD_BTN_NAV_TOGGLE, "NAV"  },
        };
        int row2_w = 7 * sec_w + 6 * sec_gap;
        int rx;
        if (st->pos == DB_HUD_POS_TOP_LEFT)
            rx = margin;
        else if (st->pos == DB_HUD_POS_TOP_CENTER)
            rx = anchor_cx - (row2_w / 2);
        else
            rx = log_w - margin - row2_w;
        if (rx < margin) rx = margin;
        if (rx + row2_w > log_w - margin) rx = log_w - margin - row2_w;
        for (int s = 0; s < 7 && out < max_btns; s++) {
            DualBootHudBtn *b = &btns[out++];
            memset(b, 0, sizeof(*b));
            b->id = k_secs[s].id;
            b->x = rx; b->y = next_y;
            b->w = sec_w; b->h = btn_h;
            if (b->id == DB_HUD_BTN_NAV_TOGGLE)
                b->is_active = st->nav_open;
            snprintf(b->label, sizeof(b->label), "%s", k_secs[s].lbl);
            rx += sec_w + sec_gap;
        }
        return out;
    }

    /* Optional pinned touch browse navigation bar (useful on XDJ-XZ for 1-tap scrolling & folders) */
    if (st->nav_open) {
        static const struct { int id; const char *lbl; } k_nav[4] = {
            { DB_HUD_BTN_NAV_BACK, "BK" },
            { DB_HUD_BTN_NAV_UP,   "UP" },
            { DB_HUD_BTN_NAV_DOWN, "DN" },
            { DB_HUD_BTN_NAV_OK,   "OK" },
        };
        int nw = compact ? 52 : 66;
        int nh = compact ? 32 : 38;
        int ng = compact ? 8  : 10;
        int ny = (st->pos == DB_HUD_POS_BOTTOM_RIGHT)
                 ? (y - row_gap - nh)
                 : (y + btn_h + row_gap);
        int row_w = 4 * nw + 3 * ng;
        int nx;
        if (st->pos == DB_HUD_POS_TOP_LEFT)
            nx = margin;
        else if (st->pos == DB_HUD_POS_TOP_CENTER)
            nx = anchor_cx - (row_w / 2);
        else
            nx = log_w - margin - row_w;
        if (nx < margin) nx = margin;
        if (nx + row_w > log_w - margin) nx = log_w - margin - row_w;
        for (int i = 0; i < 4 && out < max_btns; i++) {
            DualBootHudBtn *b = &btns[out++];
            memset(b, 0, sizeof(*b));
            b->id = k_nav[i].id;
            b->x = nx; b->y = ny;
            b->w = nw; b->h = nh;
            if (b->id == DB_HUD_BTN_NAV_OK) b->is_mount_cta = 1;
            snprintf(b->label, sizeof(b->label), "%s", k_nav[i].lbl);
            nx += nw + ng;
        }
    }
    return out;
}

/* Return button ID at logical touch coords (sx, sy), or DB_HUD_BTN_NONE.
 * Uses generous padding on top-row pills and tighter padding on stacked MOUNTS rows
 * so adjacent large buttons never steal taps. */
static int __attribute__((unused)) db_hud_hit_test(int sx, int sy,
                           const DualBootHudBtn *btns, int count)
{
    int best_id = DB_HUD_BTN_NONE;
    long best_d2 = 0;
    for (int i = 0; i < count; i++) {
        int pad_x = (btns[i].h >= 34) ? 4 : 6;
        int pad_y = (btns[i].h >= 34) ? 3 : 8;
        int x0 = btns[i].x - pad_x;
        int x1 = btns[i].x + btns[i].w + pad_x;
        int y0 = (btns[i].y <= pad_y) ? 0 : (btns[i].y - pad_y);
        int y1 = btns[i].y + btns[i].h + pad_y;
        if (sx >= x0 && sx < x1 && sy >= y0 && sy < y1) {
            long cx = btns[i].x + btns[i].w / 2;
            long cy = btns[i].y + btns[i].h / 2;
            long dx = (long)sx - cx;
            long dy = (long)sy - cy;
            long d2 = dx * dx + dy * dy;
            if (best_id == DB_HUD_BTN_NONE || d2 < best_d2) {
                best_id = btns[i].id;
                best_d2 = d2;
            }
        }
    }
    return best_id;
}

/* Minimal crisp 5x7 uppercase bitmap font (only chars used by HUD labels). */
static const uint8_t *db_hud_glyph(char c)
{
    static const uint8_t g_blank[7] = {0,0,0,0,0,0,0};
    static const uint8_t g_A[7] = {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11};
    static const uint8_t g_B[7] = {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E};
    static const uint8_t g_C[7] = {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E};
    static const uint8_t g_D[7] = {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C};
    static const uint8_t g_E[7] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F};
    static const uint8_t g_F[7] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10};
    static const uint8_t g_G[7] = {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F};
    static const uint8_t g_H[7] = {0x11,0x11,0x11,0x1F,0x11,0x11,0x11};
    static const uint8_t g_I[7] = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E};
    static const uint8_t g_J[7] = {0x07,0x02,0x02,0x02,0x12,0x12,0x0C};
    static const uint8_t g_K[7] = {0x11,0x12,0x14,0x18,0x14,0x12,0x11};
    static const uint8_t g_L[7] = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F};
    static const uint8_t g_M[7] = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11};
    static const uint8_t g_N[7] = {0x11,0x19,0x15,0x13,0x11,0x11,0x11};
    static const uint8_t g_O[7] = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E};
    static const uint8_t g_P[7] = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10};
    static const uint8_t g_R[7] = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11};
    static const uint8_t g_S[7] = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E};
    static const uint8_t g_T[7] = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04};
    static const uint8_t g_U[7] = {0x11,0x11,0x11,0x11,0x11,0x11,0x0E};
    static const uint8_t g_V[7] = {0x11,0x11,0x11,0x11,0x11,0x0A,0x04};
    static const uint8_t g_W[7] = {0x11,0x11,0x11,0x15,0x15,0x1B,0x11};
    static const uint8_t g_X[7] = {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11};
    static const uint8_t g_Y[7] = {0x11,0x11,0x0A,0x04,0x04,0x04,0x04};
    static const uint8_t g_Z[7] = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F};
    static const uint8_t g_PLUS[7] = {0x00,0x04,0x04,0x1F,0x04,0x04,0x00};
    static const uint8_t g_0[7] = {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E};
    static const uint8_t g_1[7] = {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E};
    static const uint8_t g_2[7] = {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F};
    static const uint8_t g_3[7] = {0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E};
    static const uint8_t g_4[7] = {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02};
    static const uint8_t g_5[7] = {0x1F,0x10,0x10,0x1E,0x01,0x01,0x1E};
    static const uint8_t g_6[7] = {0x0E,0x10,0x10,0x1E,0x11,0x11,0x0E};
    static const uint8_t g_7[7] = {0x1F,0x01,0x02,0x04,0x08,0x08,0x08};
    static const uint8_t g_8[7] = {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E};
    static const uint8_t g_9[7] = {0x0E,0x11,0x11,0x0F,0x01,0x01,0x0E};
    static const uint8_t g_Q[7] = {0x0E,0x11,0x01,0x06,0x04,0x00,0x04}; /* ? */
    static const uint8_t g_DOT[7] = {0x00,0x00,0x00,0x00,0x00,0x06,0x06};

    switch (c) {
    case 'A': return g_A; case 'B': return g_B; case 'C': return g_C;
    case 'D': return g_D; case 'E': return g_E; case 'F': return g_F;
    case 'G': return g_G; case 'H': return g_H; case 'I': return g_I;
    case 'J': return g_J; case 'K': return g_K; case 'L': return g_L;
    case 'M': return g_M; case 'N': return g_N; case 'O': return g_O;
    case 'P': return g_P; case 'R': return g_R; case 'S': return g_S;
    case 'T': return g_T; case 'U': return g_U; case 'V': return g_V;
    case 'W': return g_W; case 'X': return g_X; case 'Y': return g_Y;
    case 'Z': return g_Z; case '+': return g_PLUS;
    case '0': return g_0; case '1': return g_1; case '2': return g_2;
    case '3': return g_3; case '4': return g_4; case '5': return g_5;
    case '6': return g_6; case '7': return g_7; case '8': return g_8;
    case '9': return g_9;
    case '?': return g_Q; case '.': return g_DOT;
    default:  return g_blank;
    }
}

static inline void db_hud_ovl_put(DualBootHudOverlay *ovl, int lx, int ly,
                                  uint32_t rgb, unsigned int alpha)
{
    int ox = lx - ovl->x0;
    int oy = ly - ovl->y0;
    if (ox < 0 || ox >= ovl->w || oy < 0 || oy >= ovl->h)
        return;
    ovl->px[oy * ovl->w + ox] = ((alpha & 0xFFU) << 24) | (rgb & 0x00FFFFFFU);
}

static void db_hud_ovl_draw_icon(DualBootHudOverlay *ovl, int x, int y,
                                 int icon, uint32_t fg)
{
    /* 9x9 crisp pixel icons */
    static const uint16_t k_eject[9] = {
        0x000, 0x010, 0x038, 0x07C, 0x0FE, 0x000, 0x0FE, 0x0FE, 0x000
    };
    static const uint16_t k_lock[9] = {
        0x038, 0x044, 0x044, 0x0FE, 0x0FE, 0x0EE, 0x0EE, 0x0FE, 0x000
    };
    static const uint16_t k_gear[9] = {
        0x054, 0x0FE, 0x139, 0x0C6, 0x1C7, 0x0C6, 0x139, 0x0FE, 0x054
    };
    static const uint16_t k_drive[9] = {
        0x000, 0x0FE, 0x101, 0x101, 0x1FF, 0x10D, 0x10D, 0x1FF, 0x000
    };
    const uint16_t *bmp = NULL;
    if (icon == 1) bmp = k_eject;
    else if (icon == 2) bmp = k_lock;
    else if (icon == 3) bmp = k_gear;
    else if (icon == 4) bmp = k_drive;
    if (!bmp) return;

    for (int r = 0; r < 9; r++) {
        for (int c = 0; c < 9; c++) {
            if ((bmp[r] >> (8 - c)) & 1U)
                db_hud_ovl_put(ovl, x + c, y + r, fg, 255);
        }
    }
}

/* Prepare (and cache) the pre-rendered in-RAM HUD sprite in landscape coords.
 * Polls UI state every 16 ms for instant tap response and USB state every 250 ms.
 * Returns NULL when HUD is disabled. */
static const DualBootHudOverlay * __attribute__((unused))
db_hud_prepare_overlay(int land_w, int land_h,
                       int off_x, int off_y, int out_w, int out_h,
                       int log_w, int log_h)
{
    static unsigned long long s_last_ui_poll_ms = 0;
    static unsigned long long s_last_usb_poll_ms = 0;
    static DualBootHudState s_state;
    static int s_inited = 0;
    static DualBootHudOverlay s_ovl;
    static DualBootHudBtn s_cached_btns[DB_HUD_MAX_BTNS];
    static int s_cached_n = -1;
    static int s_cached_locked = -1;
    static int s_cached_geom[6] = {-1, -1, -1, -1, -1, -1};

    if (land_w <= 0 || land_h <= 0 || out_w <= 0 || out_h <= 0 || log_w <= 0 || log_h <= 0)
        return NULL;

    unsigned long long now = db_hud_now_ms();
    if (!s_inited || now < s_last_ui_poll_ms || now - s_last_ui_poll_ms >= 16ULL) {
        db_hud_load_env(&s_state);
        if (s_state.enabled)
            db_hud_read_ui_state(&s_state, now);
        s_last_ui_poll_ms = now;
    }
    if (s_state.enabled &&
        (!s_inited || now < s_last_usb_poll_ms || now - s_last_usb_poll_ms >= 250ULL)) {
        db_hud_read_usb_state(&s_state);
        s_last_usb_poll_ms = now;
    }
    s_inited = 1;
    if (!s_state.enabled) {
        s_ovl.active = 0;
        return NULL;
    }

    DualBootHudBtn btns[DB_HUD_MAX_BTNS];
    int n = db_hud_compute_layout(log_w, log_h, &s_state, btns, DB_HUD_MAX_BTNS);
    if (n <= 0) {
        s_ovl.active = 0;
        return NULL;
    }

    int geom_same = (s_cached_n == n &&
                     s_cached_locked == s_state.locked_slot &&
                     s_cached_geom[0] == off_x && s_cached_geom[1] == off_y &&
                     s_cached_geom[2] == out_w && s_cached_geom[3] == out_h &&
                     s_cached_geom[4] == log_w && s_cached_geom[5] == log_h &&
                     memcmp(s_cached_btns, btns, (size_t)n * sizeof(btns[0])) == 0);
    if (geom_same && s_ovl.active)
        return &s_ovl;

    int min_x = land_w, min_y = land_h, max_x = 0, max_y = 0;
    for (int i = 0; i < n; i++) {
        int bx = off_x + (btns[i].x * out_w) / log_w;
        int by = off_y + (btns[i].y * out_h) / log_h;
        int bw = (btns[i].w * out_w) / log_w;
        int bh = (btns[i].h * out_h) / log_h;
        if (bw < 16 || bh < 12) continue;
        if (bx < min_x) min_x = bx;
        if (by < min_y) min_y = by;
        if (bx + bw > max_x) max_x = bx + bw;
        if (by + bh > max_y) max_y = by + bh;
    }
    if (min_x < 0) min_x = 0;
    if (min_y < 0) min_y = 0;
    if (max_x > land_w) max_x = land_w;
    if (max_y > land_h) max_y = land_h;
    int ow = max_x - min_x;
    int oh = max_y - min_y;
    if (ow <= 0 || oh <= 0) {
        s_ovl.active = 0;
        return NULL;
    }
    if (ow > DB_HUD_OVL_MAX_W) ow = DB_HUD_OVL_MAX_W;
    if (oh > DB_HUD_OVL_MAX_H) oh = DB_HUD_OVL_MAX_H;

    s_ovl.x0 = min_x;
    s_ovl.y0 = min_y;
    s_ovl.w  = ow;
    s_ovl.h  = oh;
    memset(s_ovl.px, 0, (size_t)ow * (size_t)oh * sizeof(uint32_t));

    for (int i = 0; i < n; i++) {
        const DualBootHudBtn *b = &btns[i];
        int bx = off_x + (b->x * out_w) / log_w;
        int by = off_y + (b->y * out_h) / log_h;
        int bw = (b->w * out_w) / log_w;
        int bh = (b->h * out_h) / log_h;
        if (bw < 16 || bh < 12) continue;

        uint32_t bg     = 0x101620U;
        uint32_t border = 0x3B82F6U;
        uint32_t fg     = 0xF1F5F9U;
        uint32_t icon_c = 0x93C5FDU;

        if (b->id == DB_HUD_BTN_SETTINGS) {
            if (b->is_active) {
                bg = 0x0EA5E9U; border = 0xE0F2FEU; fg = 0xFFFFFFU; icon_c = 0xFFFFFFU;
            } else {
                bg = 0x111827U; border = 0x64748BU; fg = 0xE2E8F0U; icon_c = 0x38BDF8U;
            }
        } else if (b->id == DB_HUD_BTN_MOUNTS) {
            if (b->is_active) {
                bg = 0x065F46U; border = 0x34D399U; fg = 0xFFFFFFU; icon_c = 0xA7F3D0U;
            } else {
                bg = 0x0F1D1AU; border = 0x10B981U; fg = 0xD1FAE5U; icon_c = 0x34D399U;
            }
        } else if (b->id == DB_HUD_BTN_DRAWER || b->id == DB_HUD_BTN_NAV_TOGGLE) {
            if (b->is_active) {
                bg = 0x1E293BU; border = 0x38BDF8U; fg = 0xE0F2FEU;
            } else {
                bg = 0x111827U; border = 0x64748BU; fg = 0xCBD5E1U;
            }
        } else if (b->is_mount_cta) {
            bg = 0x047857U; border = 0x34D399U; fg = 0xFFFFFFU; icon_c = 0xA7F3D0U;
        } else if (b->is_armed) {
            bg = 0xB45309U; border = 0xFCD34DU; fg = 0xFFFFFFU; icon_c = 0xFEF08AU;
        } else if (b->is_eject_cta) {
            bg = 0x7F1D1DU; border = 0xF87171U; fg = 0xFEF2F2U; icon_c = 0xFCA5A5U;
        } else if (b->is_locked && (b->id >= DB_HUD_BTN_DRV0 || b->id == DB_HUD_BTN_SLOT1 || b->id == DB_HUD_BTN_SLOT2)) {
            bg = 0x1E1B16U;
            border = (s_state.locked_slot != 0) ? 0xF59E0BU : 0xD97706U;
            fg     = (s_state.locked_slot != 0) ? 0xFEF08AU : 0xFDE68AU;
            icon_c = 0xF59E0BU;
        } else if (b->id >= DB_HUD_BTN_DRV0 && b->id < DB_HUD_BTN_DRV_ACT0) {
            if (b->is_active) {
                bg = 0x0C4A6EU; border = 0x38BDF8U; fg = 0xFFFFFFU; icon_c = 0x7DD3FCU;
            } else if (b->is_sd) {
                bg = 0x0B1D19U; border = 0x10B981U; fg = 0xD1FAE5U; icon_c = 0x6EE7B7U;
            } else {
                bg = 0x0F172AU; border = 0x64748BU; fg = 0xE2E8F0U; icon_c = 0x93C5FDU;
            }
        } else if (b->id >= DB_HUD_BTN_NAV_UP && b->id <= DB_HUD_BTN_NAV_BACK) {
            bg = 0x172033U; border = 0x38BDF8U; fg = 0xF0F9FFU;
        } else if (b->id >= DB_HUD_BTN_SOURCE) {
            bg = 0x0F172AU; border = 0x475569U; fg = 0xE2E8F0U;
        } else if (b->is_sd) {
            bg = 0x0F1E1AU; border = 0x10B981U; fg = 0xECFDF5U; icon_c = 0x6EE7B7U;
        } else {
            bg = 0x17141CU; border = 0xEF4444U; fg = 0xFEF2F2U; icon_c = 0xFCA5A5U;
        }

        unsigned int fill_a = (b->is_armed || b->is_active || b->is_mount_cta || b->is_eject_cta) ? 236U : 212U;
        for (int py = 0; py < bh; py++) {
            for (int px = 0; px < bw; px++) {
                int is_corner = ((px == 0 || px == bw - 1) && (py == 0 || py == bh - 1));
                if (is_corner) continue;
                int is_border = (px == 0 || px == bw - 1 || py == 0 || py == bh - 1);
                db_hud_ovl_put(&s_ovl, bx + px, by + py,
                               is_border ? border : bg,
                               is_border ? 245U : fill_a);
            }
        }

        int len = (int)strlen(b->label);
        int text_w = len * 6 - (len > 0 ? 1 : 0);
        int icon_w = (b->icon != 0) ? 12 : 0;
        int total_cw = icon_w + text_w;
        int cx = bx + (bw - total_cw) / 2;
        int ty = by + (bh - 7) / 2;

        if (b->icon == 3 || b->icon == 4) {
            db_hud_ovl_draw_icon(&s_ovl, cx, by + (bh - 9) / 2, b->icon, icon_c);
            cx += 12;
        }
        for (int ci = 0; ci < len; ci++) {
            const uint8_t *gl = db_hud_glyph(b->label[ci]);
            for (int gy = 0; gy < 7; gy++) {
                for (int gx = 0; gx < 5; gx++) {
                    if ((gl[gy] >> (4 - gx)) & 1U)
                        db_hud_ovl_put(&s_ovl, cx + gx, ty + gy, fg, 255U);
                }
            }
            cx += 6;
        }
        if (b->icon == 1 || b->icon == 2) {
            db_hud_ovl_draw_icon(&s_ovl, cx + 2, by + (bh - 9) / 2, b->icon, icon_c);
        }
    }

    memcpy(s_cached_btns, btns, (size_t)n * sizeof(btns[0]));
    s_cached_n = n;
    s_cached_locked = s_state.locked_slot;
    s_cached_geom[0] = off_x; s_cached_geom[1] = off_y;
    s_cached_geom[2] = out_w; s_cached_geom[3] = out_h;
    s_cached_geom[4] = log_w; s_cached_geom[5] = log_h;
    s_ovl.active = 1;
    return &s_ovl;
}

/* Inline per-pixel compositor called inside fbdev_rotate_primary BEFORE storing
 * the pixel to /dev/fb0 — guarantees 0% flicker on single-buffered scanout. */
static inline uint32_t db_hud_composite_px(const DualBootHudOverlay *ovl,
                                           int lx, int ly, uint32_t bg)
{
    int ox = lx - ovl->x0;
    if ((unsigned int)ox >= (unsigned int)ovl->w)
        return bg;
    int oy = ly - ovl->y0;
    if ((unsigned int)oy >= (unsigned int)ovl->h)
        return bg;
    uint32_t sp = ovl->px[oy * ovl->w + ox];
    unsigned int a = sp >> 24;
    if (!a)
        return bg;
    if (a >= 255U)
        return 0xFF000000U | (sp & 0x00FFFFFFU);
    unsigned int inv = 255U - a;
    unsigned int r = (((sp >> 16) & 0xFFU) * a + ((bg >> 16) & 0xFFU) * inv) / 255U;
    unsigned int g = (((sp >>  8) & 0xFFU) * a + ((bg >>  8) & 0xFFU) * inv) / 255U;
    unsigned int b = (( sp        & 0xFFU) * a + ( bg        & 0xFFU) * inv) / 255U;
    return 0xFF000000U | (r << 16) | (g << 8) | b;
}

/* Optional post-pass draw helper (used by unit tests / fallback paths). */
static void __attribute__((unused)) db_hud_draw(unsigned char *dst, int fw, int fh, int fpitch,
                        int deg, int land_w, int land_h,
                        int off_x, int off_y, int out_w, int out_h,
                        int log_w, int log_h)
{
    if (!dst || fw <= 0 || fh <= 0 || fpitch <= 0)
        return;
    const DualBootHudOverlay *ovl =
        db_hud_prepare_overlay(land_w, land_h, off_x, off_y, out_w, out_h, log_w, log_h);
    if (!ovl || !ovl->active)
        return;
    for (int oy = 0; oy < ovl->h; oy++) {
        int ly = ovl->y0 + oy;
        for (int ox = 0; ox < ovl->w; ox++) {
            uint32_t sp = ovl->px[oy * ovl->w + ox];
            if (!(sp >> 24)) continue;
            int lx = ovl->x0 + ox;
            int row, col;
            if (deg == 90) { row = land_w - 1 - lx; col = ly; }
            else if (deg == 270) { row = lx; col = land_h - 1 - ly; }
            else if (deg == 180) { row = land_h - 1 - ly; col = land_w - 1 - lx; }
            else { row = ly; col = lx; }
            if (col < 0 || col >= fw || row < 0 || row >= fh) continue;
            uint32_t *dp = (uint32_t *)(dst + row * fpitch + col * 4);
            *dp = db_hud_composite_px(ovl, lx, ly, *dp);
        }
    }
}

#endif /* DUALBOOT_HUD_H */
