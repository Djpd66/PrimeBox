/*
 * pp_hw.c — Native Denon Prime 4 Gen 1 (JC11) framebuffer, touchscreen,
 *           ALSA sequencer controller, RGB pad LEDs, 8 FX OLED mini-screens,
 *           and Left/Right Jog Wheel LCD display driver.
 */
#define _GNU_SOURCE
#include "pp_hw.h"
#include "pp_dsp.h"
#include "pp_drives.h"
#include "pp_library.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <poll.h>
#include <math.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <sound/asequencer.h>
#include <sys/stat.h>

static uint64_t hw_now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000ULL);
}

/* ---- Framebuffer state ---- */
static int g_fb_fd = -1;
static uint8_t *g_fb_map = NULL;
static size_t g_fb_len = 0;
static struct fb_var_screeninfo g_vinfo;
static struct fb_fix_screeninfo g_finfo;
static int g_fb_rot = 0; /* 0, 90, 180, 270 degrees CW */

/* ---- Multi-touch Type-B state (ILI2117 capacitive 10-finger panel) ---- */
#define PP_MT_SLOTS 10
typedef struct {
    int active;
    int id;
    int raw_x, raw_y;
} pp_mt_slot;

static int g_ts_fd = -1;
static int g_ts_min_x = 0, g_ts_max_x = 1279;
static int g_ts_min_y = 0, g_ts_max_y = 799;
static int g_ts_raw_x = 0, g_ts_raw_y = 0;
static int g_ts_down = 0;
static int g_ts_dirty = 0;
static int g_ts_was_down = 0;
static int g_mt_slot = 0;
static int g_mt_is_typeb = 0;
static pp_mt_slot g_mt[PP_MT_SLOTS];
static float g_mt_prev_dist = 0.0f;

/* ---- Rear Power button evdev state (Prime 4 JC11) ---- */
static int g_pwr_fd = -1;
static int g_pwr_down = 0;
static uint64_t g_pwr_down_ms = 0;
static int g_pwr_long_fired = 0;

/* ---- ALSA Sequencer (Prime 4 surface + Jog Wheel LCDs + 8 FX OLEDs) ---- */
static int g_seq_fd = -1;
static int g_seq_client = -1;
static int g_seq_in_port = -1;
static int g_seq_out_port = -1;

struct seq_dest { int client; int port; };
static struct seq_dest g_ctrl_dests[4];
static int g_ctrl_dests_n = 0;

struct wheel_dest { int present; int client; int port; uint8_t dev_id; int last_pb; int last_deck; };
static struct wheel_dest g_wheels[2];

static int g_shift_held[2] = {0, 0};
static int g_jog_msb[2] = {0, 0};
static int g_pitch_msb[2] = {0, 0};
static uint8_t g_last_oled_text[8][24];
static int g_last_led_state[4];
static uint64_t g_last_fb_ms = 0;

static void seq_send_note(int ch, int note, int vel) {
    if (g_seq_fd < 0 || g_seq_out_port < 0 || g_ctrl_dests_n == 0) return;
    struct snd_seq_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.queue = SNDRV_SEQ_QUEUE_DIRECT;
    ev.flags = SNDRV_SEQ_EVENT_LENGTH_FIXED;
    ev.type = SNDRV_SEQ_EVENT_NOTEON;
    ev.source.client = (unsigned char)g_seq_client;
    ev.source.port = (unsigned char)g_seq_out_port;
    ev.data.note.channel = (unsigned char)ch;
    ev.data.note.note = (unsigned char)note;
    ev.data.note.velocity = (unsigned char)(vel & 0x7F);
    for (int i = 0; i < g_ctrl_dests_n; i++) {
        ev.dest.client = (unsigned char)g_ctrl_dests[i].client;
        ev.dest.port = (unsigned char)g_ctrl_dests[i].port;
        (void)write(g_seq_fd, &ev, sizeof(ev));
    }
}

static void seq_send_sysex(const uint8_t *data, size_t len) {
    if (g_seq_fd < 0 || g_seq_out_port < 0 || g_ctrl_dests_n == 0 || !data || len > 128) return;
    uint8_t buf[sizeof(struct snd_seq_event) + 128];
    struct snd_seq_event *ev = (struct snd_seq_event *)buf;
    memset(ev, 0, sizeof(*ev));
    ev->queue = SNDRV_SEQ_QUEUE_DIRECT;
    ev->flags = SNDRV_SEQ_EVENT_LENGTH_VARIABLE;
    ev->type = SNDRV_SEQ_EVENT_SYSEX;
    ev->source.client = (unsigned char)g_seq_client;
    ev->source.port = (unsigned char)g_seq_out_port;
    ev->data.ext.len = (unsigned int)len;
    memcpy(buf + sizeof(*ev), data, len);
    for (int i = 0; i < g_ctrl_dests_n; i++) {
        ev->dest.client = (unsigned char)g_ctrl_dests[i].client;
        ev->dest.port = (unsigned char)g_ctrl_dests[i].port;
        (void)write(g_seq_fd, buf, sizeof(*ev) + len);
    }
}

/* Exact JC11 Prime 4 RGB LED SysEx */
static void p4_send_rgb(int ch, int idx, int r, int g, int b) {
    uint8_t msg[15] = {
        0xF0, 0x00, 0x02, 0x0B, 0x7F, 0x08, 0x03, 0x00, 0x05,
        (uint8_t)(ch & 0x7F), (uint8_t)(idx & 0x7F),
        (uint8_t)((r >> 1) & 0x7F), (uint8_t)((g >> 1) & 0x7F), (uint8_t)((b >> 1) & 0x7F),
        0xF7
    };
    seq_send_sysex(msg, sizeof(msg));
}

/* Exact JC11 Prime 4 FX OLED text SysEx (screens 0..7) */
static void p4_oled_text(int screen, const char *txt) {
    if (screen < 0 || screen > 7) return;
    if (strncmp((const char *)g_last_oled_text[screen], txt, 20) == 0) return;
    snprintf((char *)g_last_oled_text[screen], 24, "%s", txt);
    size_t tlen = strlen(txt);
    if (tlen > 20) tlen = 20;
    uint8_t msg[48];
    msg[0] = 0xF0; msg[1] = 0x00; msg[2] = 0x02; msg[3] = 0x0B;
    msg[4] = 0x00; msg[5] = 0x08; msg[6] = 0x08; msg[7] = 0x00;
    msg[8] = (uint8_t)(tlen + 4);
    msg[9] = (uint8_t)screen;
    msg[10] = 0x03; msg[11] = 0x01; msg[12] = 0x00;
    memcpy(msg + 13, txt, tlen);
    msg[13 + tlen] = 0xF7;
    seq_send_sysex(msg, 14 + tlen);
}

/* Exact JC11 Prime 4 Left/Right Jog Wheel LCD SysEx */
static void wheel_send_sysex(int w, const uint8_t *data, size_t len) {
    if (w < 0 || w > 1 || !g_wheels[w].present || g_seq_fd < 0) return;
    uint8_t buf[sizeof(struct snd_seq_event) + 64];
    struct snd_seq_event *ev = (struct snd_seq_event *)buf;
    memset(ev, 0, sizeof(*ev));
    ev->queue = SNDRV_SEQ_QUEUE_DIRECT;
    ev->flags = SNDRV_SEQ_EVENT_LENGTH_VARIABLE;
    ev->type = SNDRV_SEQ_EVENT_SYSEX;
    ev->source.client = (unsigned char)g_seq_client;
    ev->source.port = (unsigned char)g_seq_out_port;
    ev->dest.client = (unsigned char)g_wheels[w].client;
    ev->dest.port = (unsigned char)g_wheels[w].port;
    ev->data.ext.len = (unsigned int)len;
    memcpy(buf + sizeof(*ev), data, len);
    (void)write(g_seq_fd, buf, sizeof(*ev) + len);
}

static void wheel_apply_deck(int w, int deck_idx, int brightness) {
    if (w < 0 || w > 1 || !g_wheels[w].present) return;
    uint8_t id = g_wheels[w].dev_id;
    uint32_t col = pp_deck_color(deck_idx);
    uint8_t rr = (uint8_t)((col >> 16) & 0xFF);
    uint8_t rg = (uint8_t)((col >> 8) & 0xFF);
    uint8_t rb = (uint8_t)(col & 0xFF);
    static const uint8_t text_idx[4] = { 0x06, 0x07, 0x10, 0x08 }; /* 1, 2, 3, 4 */

    uint8_t br[11] = { 0xF0, 0x00, 0x02, 0x0B, id, 0x08, 0x7C, 0x00, 0x01,
                       (uint8_t)(brightness & 0x7F), 0xF7 };
    wheel_send_sysex(w, br, sizeof(br));

    uint8_t ring[19] = {
        0xF0, 0x00, 0x02, 0x0B, id, 0x08, 0x0B, 0x00, 0x09, 2,
        0x0F, 0x0F,
        (uint8_t)(rr >> 4), (uint8_t)(rr & 0x0F),
        (uint8_t)(rg >> 4), (uint8_t)(rg & 0x0F),
        (uint8_t)(rb >> 4), (uint8_t)(rb & 0x0F),
        0xF7
    };
    wheel_send_sysex(w, ring, sizeof(ring));

    uint8_t elems[14] = {
        0xF0, 0x00, 0x02, 0x0B, id, 0x08, 0x0A, 0x00, 0x04,
        0x04, 0x02, 0x00, text_idx[deck_idx & 3], 0xF7
    };
    wheel_send_sysex(w, elems, sizeof(elems));
    g_wheels[w].last_deck = deck_idx;
}

static void wheel_send_angle(int w, float angle_rad) {
    if (w < 0 || w > 1 || !g_wheels[w].present || g_seq_fd < 0) return;
    float a01 = angle_rad / 6.2831853f;
    while (a01 < 0.0f) a01 += 1.0f;
    while (a01 >= 1.0f) a01 -= 1.0f;
    int pb = (int)(a01 * 16383.0f) - 8192;
    if (pb < -8192) pb = -8192;
    if (pb > 8191) pb = 8191;
    if (pb == g_wheels[w].last_pb) return;
    g_wheels[w].last_pb = pb;
    struct snd_seq_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.queue = SNDRV_SEQ_QUEUE_DIRECT;
    ev.flags = SNDRV_SEQ_EVENT_LENGTH_FIXED;
    ev.type = SNDRV_SEQ_EVENT_PITCHBEND;
    ev.source.client = (unsigned char)g_seq_client;
    ev.source.port = (unsigned char)g_seq_out_port;
    ev.dest.client = (unsigned char)g_wheels[w].client;
    ev.dest.port = (unsigned char)g_wheels[w].port;
    ev.data.control.channel = 0;
    ev.data.control.value = pb;
    (void)write(g_seq_fd, &ev, sizeof(ev));
}

/* ---- Detect framebuffer rotation ---- */
static int detect_rotation(void) {
    const char *env = getenv("DFB_ROTATE");
    if (env) {
        if (strcmp(env, "none") == 0 || strcmp(env, "0") == 0) return 0;
        if (strcmp(env, "right") == 0 || strcmp(env, "90") == 0) return 90;
        if (strcmp(env, "180") == 0) return 180;
        if (strcmp(env, "left") == 0 || strcmp(env, "270") == 0) return 270;
    }
    if (g_vinfo.xres == 1280 && g_vinfo.yres == 800) return 0;
    if (g_vinfo.xres == 800 && g_vinfo.yres == 1280) return 90;
    return 0;
}

static int open_framebuffer(void) {
    g_fb_fd = open("/dev/fb0", O_RDWR);
    if (g_fb_fd < 0) return 0;
    if (ioctl(g_fb_fd, FBIOGET_FSCREENINFO, &g_finfo) < 0 ||
        ioctl(g_fb_fd, FBIOGET_VSCREENINFO, &g_vinfo) < 0) {
        close(g_fb_fd); g_fb_fd = -1; return 0;
    }
    g_fb_len = g_finfo.smem_len;
    g_fb_map = mmap(NULL, g_fb_len, PROT_READ | PROT_WRITE, MAP_SHARED, g_fb_fd, 0);
    if (g_fb_map == MAP_FAILED) {
        g_fb_map = NULL; close(g_fb_fd); g_fb_fd = -1; return 0;
    }
    g_fb_rot = detect_rotation();
    return 1;
}

static int open_touchscreen(void) {
    DIR *dir = opendir("/dev/input");
    if (!dir) return 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[128];
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        unsigned long evbits = 0;
        ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), &evbits);
        if (!(evbits & (1UL << EV_ABS))) { close(fd); continue; }
        struct input_absinfo ax, ay;
        if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) == 0 &&
            ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) == 0 &&
            ax.maximum > ax.minimum && ay.maximum > ay.minimum) {
            g_ts_fd = fd;
            g_ts_min_x = ax.minimum; g_ts_max_x = ax.maximum;
            g_ts_min_y = ay.minimum; g_ts_max_y = ay.maximum;
            closedir(dir);
            return 1;
        }
        if (ioctl(fd, EVIOCGABS(ABS_X), &ax) == 0 &&
            ioctl(fd, EVIOCGABS(ABS_Y), &ay) == 0 &&
            ax.maximum > ax.minimum && ay.maximum > ay.minimum) {
            g_ts_fd = fd;
            g_ts_min_x = ax.minimum; g_ts_max_x = ax.maximum;
            g_ts_min_y = ay.minimum; g_ts_max_y = ay.maximum;
            closedir(dir);
            return 1;
        }
        close(fd);
    }
    closedir(dir);
    return 0;
}

static int open_power_button(void) {
    DIR *dir = opendir("/dev/input");
    if (!dir) return 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (strncmp(de->d_name, "event", 5) != 0) continue;
        char path[128];
        snprintf(path, sizeof(path), "/dev/input/%s", de->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        unsigned long keybits[(KEY_MAX / (sizeof(unsigned long) * 8)) + 1];
        memset(keybits, 0, sizeof(keybits));
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) >= 0) {
            int pbit = KEY_POWER;
            if (keybits[pbit / (sizeof(unsigned long) * 8)] & (1UL << (pbit % (sizeof(unsigned long) * 8)))) {
                g_pwr_fd = fd;
                closedir(dir);
                return 1;
            }
        }
        close(fd);
    }
    closedir(dir);
    return 0;
}

static int open_alsa_seq(void) {
    g_seq_fd = open("/dev/snd/seq", O_RDWR | O_NONBLOCK);
    if (g_seq_fd < 0) return 0;
    if (ioctl(g_seq_fd, SNDRV_SEQ_IOCTL_CLIENT_ID, &g_seq_client) < 0) {
        close(g_seq_fd); g_seq_fd = -1; return 0;
    }
    struct snd_seq_port_info pinfo;
    memset(&pinfo, 0, sizeof(pinfo));
    pinfo.addr.client = (unsigned char)g_seq_client;
    snprintf(pinfo.name, sizeof(pinfo.name), "OpenPlatter-In");
    pinfo.capability = SNDRV_SEQ_PORT_CAP_WRITE | SNDRV_SEQ_PORT_CAP_SUBS_WRITE;
    pinfo.type = SNDRV_SEQ_PORT_TYPE_APPLICATION;
    if (ioctl(g_seq_fd, SNDRV_SEQ_IOCTL_CREATE_PORT, &pinfo) < 0) {
        close(g_seq_fd); g_seq_fd = -1; return 0;
    }
    g_seq_in_port = pinfo.addr.port;

    memset(&pinfo, 0, sizeof(pinfo));
    pinfo.addr.client = (unsigned char)g_seq_client;
    snprintf(pinfo.name, sizeof(pinfo.name), "OpenPlatter-Out");
    pinfo.capability = SNDRV_SEQ_PORT_CAP_READ | SNDRV_SEQ_PORT_CAP_SUBS_READ;
    pinfo.type = SNDRV_SEQ_PORT_TYPE_APPLICATION;
    if (ioctl(g_seq_fd, SNDRV_SEQ_IOCTL_CREATE_PORT, &pinfo) == 0)
        g_seq_out_port = pinfo.addr.port;

    /* Discover Prime 4 controller & left/right wheel displays */
    struct snd_seq_client_info cinfo;
    memset(&cinfo, 0, sizeof(cinfo));
    cinfo.client = -1;
    while (ioctl(g_seq_fd, SNDRV_SEQ_IOCTL_QUERY_NEXT_CLIENT, &cinfo) == 0) {
        if (cinfo.client == g_seq_client || cinfo.client < 16) continue;
        struct snd_seq_port_info pi;
        memset(&pi, 0, sizeof(pi));
        pi.addr.client = cinfo.client;
        pi.addr.port = (unsigned char)-1;
        while (ioctl(g_seq_fd, SNDRV_SEQ_IOCTL_QUERY_NEXT_PORT, &pi) == 0) {
            if (strstr(pi.name, "Wheel Display") || strstr(pi.name, "wheel display")) {
                int w = (strstr(pi.name, "Right") || strstr(pi.name, "right") || pi.addr.port == 2) ? 1 : 0;
                g_wheels[w].present = 1;
                g_wheels[w].client = cinfo.client;
                g_wheels[w].port = pi.addr.port;
                g_wheels[w].dev_id = (uint8_t)(w == 0 ? 0x05 : 0x06);
                g_wheels[w].last_pb = -99999;
                g_wheels[w].last_deck = -1;
                if (g_seq_out_port >= 0) {
                    struct snd_seq_port_subscribe sub;
                    memset(&sub, 0, sizeof(sub));
                    sub.sender.client = (unsigned char)g_seq_client;
                    sub.sender.port = (unsigned char)g_seq_out_port;
                    sub.dest.client = (unsigned char)cinfo.client;
                    sub.dest.port = (unsigned char)pi.addr.port;
                    ioctl(g_seq_fd, SNDRV_SEQ_IOCTL_SUBSCRIBE_PORT, &sub);
                }
            } else if (strstr(cinfo.name, "PRIME") || strstr(cinfo.name, "Prime") ||
                       strstr(cinfo.name, "JC11") || strstr(cinfo.name, "Denon")) {
                if (pi.capability & SNDRV_SEQ_PORT_CAP_READ) {
                    struct snd_seq_port_subscribe sub;
                    memset(&sub, 0, sizeof(sub));
                    sub.sender.client = (unsigned char)cinfo.client;
                    sub.sender.port = (unsigned char)pi.addr.port;
                    sub.dest.client = (unsigned char)g_seq_client;
                    sub.dest.port = (unsigned char)g_seq_in_port;
                    ioctl(g_seq_fd, SNDRV_SEQ_IOCTL_SUBSCRIBE_PORT, &sub);
                }
                if ((pi.capability & SNDRV_SEQ_PORT_CAP_WRITE) && g_ctrl_dests_n < 4 && g_seq_out_port >= 0) {
                    struct snd_seq_port_subscribe sub;
                    memset(&sub, 0, sizeof(sub));
                    sub.sender.client = (unsigned char)g_seq_client;
                    sub.sender.port = (unsigned char)g_seq_out_port;
                    sub.dest.client = (unsigned char)cinfo.client;
                    sub.dest.port = (unsigned char)pi.addr.port;
                    ioctl(g_seq_fd, SNDRV_SEQ_IOCTL_SUBSCRIBE_PORT, &sub);
                    g_ctrl_dests[g_ctrl_dests_n].client = cinfo.client;
                    g_ctrl_dests[g_ctrl_dests_n].port = pi.addr.port;
                    g_ctrl_dests_n++;
                }
            }
        }
    }

    /* Wake wheel displays */
    static const uint8_t inq[] = { 0xF0, 0x7E, 0x00, 0x06, 0x01, 0xF7 };
    for (int w = 0; w < 2; w++) {
        if (g_wheels[w].present) {
            uint8_t dec[10] = { 0xF0, 0x00, 0x02, 0x0B, g_wheels[w].dev_id, 0x08, 0x10, 0x00, 0x00, 0xF7 };
            wheel_send_sysex(w, inq, sizeof(inq));
            wheel_send_sysex(w, dec, sizeof(dec));
            wheel_apply_deck(w, w, 105);
        }
    }
    return g_ctrl_dests_n > 0;
}

int pp_hw_init(pp_app *app) {
    memset(g_last_oled_text, 0, sizeof(g_last_oled_text));
    memset(g_last_led_state, -1, sizeof(g_last_led_state));
    if (app->headless) return 0;
    int fb_ok = open_framebuffer();
    open_touchscreen();
    open_power_button();
    int seq_ok = open_alsa_seq();
    app->hw_connected = fb_ok || seq_ok;
    return fb_ok ? 0 : -1;
}

void pp_hw_shutdown(pp_app *app) {
    (void)app;
    if (g_seq_fd >= 0) { close(g_seq_fd); g_seq_fd = -1; }
    if (g_ts_fd >= 0)  { close(g_ts_fd);  g_ts_fd = -1; }
    if (g_pwr_fd >= 0) { close(g_pwr_fd); g_pwr_fd = -1; }
    if (g_fb_map)      { munmap(g_fb_map, g_fb_len); g_fb_map = NULL; }
    if (g_fb_fd >= 0)  { close(g_fb_fd); g_fb_fd = -1; }
}

void pp_hw_present_fb(const uint32_t *argb) {
    if (!g_fb_map || !argb) return;
    int bpp = g_vinfo.bits_per_pixel;
    int stride = (int)g_finfo.line_length;
    int pw = (int)g_vinfo.xres;
    int ph = (int)g_vinfo.yres;

    if (g_fb_rot == 0 && bpp == 32 && pw == PP_SCREEN_W && ph == PP_SCREEN_H && stride == PP_SCREEN_W * 4) {
        memcpy(g_fb_map, argb, (size_t)PP_SCREEN_W * PP_SCREEN_H * 4);
        return;
    }

    for (int y = 0; y < PP_SCREEN_H; y++) {
        for (int x = 0; x < PP_SCREEN_W; x++) {
            int dx = x, dy = y;
            if (g_fb_rot == 90)       { dx = pw - 1 - y; dy = x; }
            else if (g_fb_rot == 180) { dx = pw - 1 - x; dy = ph - 1 - y; }
            else if (g_fb_rot == 270) { dx = y; dy = ph - 1 - x; }
            if ((unsigned)dx >= (unsigned)pw || (unsigned)dy >= (unsigned)ph) continue;
            uint32_t p = argb[y * PP_SCREEN_W + x];
            if (bpp == 32) {
                *(uint32_t *)(g_fb_map + dy * stride + dx * 4) = p;
            } else if (bpp == 16) {
                uint16_t r = (uint16_t)((p >> 19) & 0x1F);
                uint16_t g = (uint16_t)((p >> 10) & 0x3F);
                uint16_t b = (uint16_t)((p >> 3)  & 0x1F);
                *(uint16_t *)(g_fb_map + dy * stride + dx * 2) = (uint16_t)((r << 11) | (g << 5) | b);
            }
        }
    }
}

static void map_ts_xy(int rx, int ry, int *sx, int *sy) {
    float nx = (float)(rx - g_ts_min_x) / (float)(g_ts_max_x - g_ts_min_x);
    float ny = (float)(ry - g_ts_min_y) / (float)(g_ts_max_y - g_ts_min_y);
    if (nx < 0.0f) nx = 0.0f;
    if (nx > 1.0f) nx = 1.0f;
    if (ny < 0.0f) ny = 0.0f;
    if (ny > 1.0f) ny = 1.0f;
    if (g_fb_rot == 90)       { *sx = (int)(ny * (PP_SCREEN_W - 1)); *sy = (int)((1.0f - nx) * (PP_SCREEN_H - 1)); }
    else if (g_fb_rot == 180) { *sx = (int)((1.0f - nx) * (PP_SCREEN_W - 1)); *sy = (int)((1.0f - ny) * (PP_SCREEN_H - 1)); }
    else if (g_fb_rot == 270) { *sx = (int)((1.0f - ny) * (PP_SCREEN_W - 1)); *sy = (int)(nx * (PP_SCREEN_H - 1)); }
    else                      { *sx = (int)(nx * (PP_SCREEN_W - 1)); *sy = (int)(ny * (PP_SCREEN_H - 1)); }
}

int pp_hw_poll_touch(pp_touch_ev *out) {
    out->type = 0;
    out->scale_delta = 1.0f;
    if (g_ts_fd < 0) return 0;
    struct input_event ev;
    while (read(g_ts_fd, &ev, sizeof(ev)) == sizeof(ev)) {
        if (ev.type == EV_ABS) {
            if (ev.code == ABS_MT_SLOT) {
                g_mt_is_typeb = 1;
                if (ev.value >= 0 && ev.value < PP_MT_SLOTS) g_mt_slot = ev.value;
            } else if (ev.code == ABS_MT_TRACKING_ID) {
                if (g_mt_slot >= 0 && g_mt_slot < PP_MT_SLOTS) {
                    if (ev.value >= 0) {
                        g_mt[g_mt_slot].active = 1;
                        g_mt[g_mt_slot].id = ev.value;
                    } else {
                        g_mt[g_mt_slot].active = 0;
                        g_mt[g_mt_slot].id = -1;
                    }
                }
                g_ts_down = (ev.value >= 0);
                g_ts_dirty = 1;
            } else if (ev.code == ABS_MT_POSITION_X) {
                g_ts_raw_x = ev.value;
                if (g_mt_slot >= 0 && g_mt_slot < PP_MT_SLOTS) g_mt[g_mt_slot].raw_x = ev.value;
                g_ts_dirty = 1;
            } else if (ev.code == ABS_MT_POSITION_Y) {
                g_ts_raw_y = ev.value;
                if (g_mt_slot >= 0 && g_mt_slot < PP_MT_SLOTS) g_mt[g_mt_slot].raw_y = ev.value;
                g_ts_dirty = 1;
            } else if (ev.code == ABS_X) {
                if (!g_mt_is_typeb) { g_ts_raw_x = ev.value; g_ts_dirty = 1; }
            } else if (ev.code == ABS_Y) {
                if (!g_mt_is_typeb) { g_ts_raw_y = ev.value; g_ts_dirty = 1; }
            }
        } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
            if (!g_mt_is_typeb) {
                g_ts_down = ev.value ? 1 : 0;
                g_ts_dirty = 1;
            }
        } else if (ev.type == EV_SYN && ev.code == SYN_REPORT && g_ts_dirty) {
            g_ts_dirty = 0;
            if (g_mt_is_typeb) {
                int act_idx[2] = {-1, -1};
                int act_n = 0;
                for (int i = 0; i < PP_MT_SLOTS && act_n < 2; i++) {
                    if (g_mt[i].active) act_idx[act_n++] = i;
                }
                if (act_n >= 2) {
                    int x0, y0, x1, y1;
                    map_ts_xy(g_mt[act_idx[0]].raw_x, g_mt[act_idx[0]].raw_y, &x0, &y0);
                    map_ts_xy(g_mt[act_idx[1]].raw_x, g_mt[act_idx[1]].raw_y, &x1, &y1);
                    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
                    float dist = sqrtf(dx * dx + dy * dy);
                    out->x = (x0 + x1) / 2;
                    out->y = (y0 + y1) / 2;
                    if (g_mt_prev_dist > 10.0f && dist > 10.0f) {
                        float ratio = dist / g_mt_prev_dist;
                        if (fabsf(ratio - 1.0f) >= 0.06f) {
                            out->type = 4; /* pinch zoom */
                            out->scale_delta = ratio;
                            g_mt_prev_dist = dist;
                            return 1;
                        }
                    } else {
                        g_mt_prev_dist = dist;
                    }
                    g_ts_was_down = 1;
                    continue;
                }
                g_mt_prev_dist = 0.0f;
                if (act_n == 1) {
                    map_ts_xy(g_mt[act_idx[0]].raw_x, g_mt[act_idx[0]].raw_y, &out->x, &out->y);
                    out->type = g_ts_was_down ? 2 : 1;
                    g_ts_was_down = 1;
                    return 1;
                }
                if (g_ts_was_down) {
                    map_ts_xy(g_ts_raw_x, g_ts_raw_y, &out->x, &out->y);
                    out->type = 3;
                    g_ts_was_down = 0;
                    return 1;
                }
                continue;
            }
            map_ts_xy(g_ts_raw_x, g_ts_raw_y, &out->x, &out->y);
            if (g_ts_down && !g_ts_was_down) out->type = 1;
            else if (g_ts_down && g_ts_was_down) out->type = 2;
            else if (!g_ts_down && g_ts_was_down) out->type = 3;
            g_ts_was_down = g_ts_down;
            if (out->type) return 1;
        }
    }
    return 0;
}

static void hw_toast(pp_app *app, const char *msg) {
    if (!app || !msg) return;
    snprintf(app->toast, sizeof(app->toast), "%s", msg);
    app->toast_until_ms = hw_now_ms() + 1800ULL;
}

/* ---- Process all Prime 4 Gen 1 physical controls via ALSA Sequencer ---- */
void pp_hw_poll_midi(pp_app *app) {
    if (g_seq_fd < 0) return;
    struct snd_seq_event ev;
    while (read(g_seq_fd, &ev, sizeof(ev)) >= (ssize_t)sizeof(ev)) {
        if (ev.type == SNDRV_SEQ_EVENT_CONTROLLER) {
            int ch = ev.data.control.channel;
            int cc = (int)ev.data.control.param;
            int val = ev.data.control.value;
            float v01 = (float)val / 127.0f;

            if (ch >= 0 && ch <= 3) {
                /* Mixer channels 1..4 */
                if (cc == 3)  app->mixer.trim[ch] = v01 * 2.0f;
                else if (cc == 4) app->mixer.eq_hi[ch] = v01 * 2.0f;
                else if (cc == 6) app->mixer.eq_mid[ch] = v01 * 2.0f;
                else if (cc == 8) app->mixer.eq_lo[ch] = v01 * 2.0f;
                else if (cc == 11) app->mixer.color[ch] = v01 * 2.0f - 1.0f;
                else if (cc == 14) {
                    float prev = app->mixer.fader[ch];
                    app->mixer.fader[ch] = v01;
                    /* Fader Start L/R (Prime 4 Gen 1 switches) */
                    int fs_l = (ch == app->active_left_deck && app->mixer.fader_start_l);
                    int fs_r = (ch == app->active_right_deck && app->mixer.fader_start_r);
                    if (fs_l || fs_r) {
                        if (prev <= 0.02f && v01 > 0.03f && app->decks[ch].loaded && !app->decks[ch].playing)
                            pp_dsp_play_toggle(app, ch);
                        else if (prev > 0.03f && v01 <= 0.02f && app->decks[ch].playing)
                            pp_dsp_cue_press(app, ch, 1);
                    }
                } else if (cc == 15) {
                    /* Explicit 3-way Crossfader Assign: 0..42=A, 43..84=THRU, 85..127=B */
                    uint8_t next = (val < 43) ? 1 : (val < 85 ? 0 : 2);
                    if (app->mixer.xf_assign[ch] != next) {
                        app->mixer.xf_assign[ch] = next;
                        static const char *const xl[3] = {"THRU", "A", "B"};
                        char mb[48];
                        snprintf(mb, sizeof(mb), "CH %d X-FADER: %s", ch + 1, xl[next]);
                        hw_toast(app, mb);
                    }
                } else if (cc == 16) {
                    /* Channel USB/LINE source switch */
                    uint8_t next = (val >= 64) ? 1 : 0;
                    if (app->mixer.ch_src[ch] != next) {
                        app->mixer.ch_src[ch] = next;
                        char mb[48];
                        snprintf(mb, sizeof(mb), "CH %d SRC: %s", ch + 1, next ? "LINE (EXT)" : "USB / DECK");
                        hw_toast(app, mb);
                    }
                }
            } else if (ch == 4 || ch == 5) {
                int side = ch - 4;
                int dk = side == 0 ? app->active_left_deck : app->active_right_deck;
                if (cc == 0x37) g_jog_msb[side] = val;
                else if (cc == 0x4D) {
                    int raw = ((g_jog_msb[side] << 7) | val);
                    if (raw >= 8192) raw -= 16384;
                    if (g_shift_held[side] || app->shift_ui)
                        pp_dsp_jog_fast_seek(app, dk, (float)raw);
                    else
                        pp_dsp_jog(app, dk, (float)raw, app->decks[dk].jog_touched);
                } else if (cc == 0x1F) g_pitch_msb[side] = val;
                else if (cc == 0x4B) {
                    int raw = (g_pitch_msb[side] << 7) | val;
                    double s = ((double)raw / 8192.0) - 1.0;
                    pp_dsp_tempo_slider(app, dk, s);
                } else if (cc == 32) {
                    int delta = (val < 64) ? val : val - 128;
                    if (g_shift_held[side]) {
                        if (delta > 0) pp_dsp_beatjump(app, dk, app->decks[dk].beatjump_beats);
                        else if (delta < 0) pp_dsp_beatjump(app, dk, -app->decks[dk].beatjump_beats);
                    } else {
                        if (delta > 0) pp_dsp_loop_scale(app, dk, 2.0);
                        else if (delta < 0) pp_dsp_loop_scale(app, dk, 0.5);
                    }
                }
            } else if (ch == 6) {
                /* FX1 (Left Bank -> Left 4 OLEDs) */
                if (cc == 1) app->mixer.bfx_mode = (app->mixer.bfx_mode + (val < 64 ? 1 : PP_BFX_COUNT - 1)) % PP_BFX_COUNT;
                else if (cc == 3) app->mixer.bfx_route = (app->mixer.bfx_route + (val < 64 ? 1 : 5)) % 6;
                else if (cc == 4) app->mixer.bfx_depth = v01;
            } else if (ch == 7) {
                /* FX2 (Right Bank -> Right 4 OLEDs) */
                if (cc == 1) app->mixer.bfx2_mode = (app->mixer.bfx2_mode + (val < 64 ? 1 : PP_BFX_COUNT - 1)) % PP_BFX_COUNT;
                else if (cc == 3) app->mixer.bfx2_route = (app->mixer.bfx2_route + (val < 64 ? 1 : 5)) % 6;
                else if (cc == 4) app->mixer.bfx2_depth = v01;
            } else if (ch == 15) {
                /* Global section */
                if (cc == 5) {
                    int delta = (val < 64) ? val : val - 128;
                    if (app->view == PP_VIEW_BROWSE || app->view == PP_VIEW_TAGLIST) {
                        app->selected_row += delta;
                        if (app->selected_row < 0) app->selected_row = 0;
                        if (app->selected_row >= app->filtered_count)
                            app->selected_row = app->filtered_count > 0 ? app->filtered_count - 1 : 0;
                    }
                } else if (cc == 9) app->mixer.cue_mix = v01;
                else if (cc == 10) app->mixer.cue_gain = v01;
                else if (cc == 14) {
                    float prev_xf = app->mixer.xfader;
                    app->mixer.xfader = v01;
                    if (app->mixer.fader_start_l && prev_xf >= 0.96f && v01 < 0.92f) {
                        int d = app->active_left_deck;
                        if (app->decks[d].loaded && !app->decks[d].playing) pp_dsp_play_toggle(app, d);
                    }
                    if (app->mixer.fader_start_r && prev_xf <= 0.04f && v01 > 0.08f) {
                        int d = app->active_right_deck;
                        if (app->decks[d].loaded && !app->decks[d].playing) pp_dsp_play_toggle(app, d);
                    }
                } else if (cc == 15) {
                    app->mixer.xf_contour = (int)(v01 * 100.0f);
                    app->mixer.xfader_curve = (app->mixer.xf_contour < 25) ? 0 : (app->mixer.xf_contour < 75 ? 1 : 2);
                    app->settings.xfader_curve = app->mixer.xfader_curve;
                } else if (cc == 16) {
                    app->mixer.zone_vol = v01;
                } else if (cc == 17) {
                    app->mixer.mic_gain[0] = v01 * 1.5f;
                } else if (cc == 18) {
                    app->mixer.mic_gain[1] = v01 * 1.5f;
                } else if (cc == 19) {
                    app->mixer.mic_eq_hi[0] = v01 * 2.0f;
                } else if (cc == 20) {
                    app->mixer.mic_eq_lo[0] = v01 * 2.0f;
                } else if (cc == 21) {
                    app->mixer.mic_eq_hi[1] = v01 * 2.0f;
                } else if (cc == 22) {
                    app->mixer.mic_eq_lo[1] = v01 * 2.0f;
                } else if (cc == 23) {
                    app->mixer.mic_echo = v01;
                }
            }
        } else if (ev.type == SNDRV_SEQ_EVENT_NOTEON || ev.type == SNDRV_SEQ_EVENT_NOTEOFF) {
            int ch = ev.data.note.channel;
            int note = ev.data.note.note;
            int down = (ev.type == SNDRV_SEQ_EVENT_NOTEON && ev.data.note.velocity > 0);

            if (ch >= 0 && ch <= 3 && down) {
                if (note == 13) app->mixer.pfl[ch] ^= 1;
                else if (note == 15) {
                    app->mixer.xf_assign[ch] = (app->mixer.xf_assign[ch] + 1) % 3;
                    pp_dsp_save_settings(app);
                    static const char *const xl[3] = {"THRU", "A", "B"};
                    char mb[48];
                    snprintf(mb, sizeof(mb), "CH %d X-FADER: %s", ch + 1, xl[app->mixer.xf_assign[ch] % 3]);
                    hw_toast(app, mb);
                } else if (note == 16) {
                    app->mixer.ch_src[ch] ^= 1;
                    char mb[48];
                    snprintf(mb, sizeof(mb), "CH %d SRC: %s", ch + 1, app->mixer.ch_src[ch] ? "LINE (EXT)" : "USB / DECK");
                    hw_toast(app, mb);
                }
            } else if (ch == 4 || ch == 5) {
                int side = ch - 4;
                int dk = side == 0 ? app->active_left_deck : app->active_right_deck;
                if (note == 28) { g_shift_held[side] = down; app->shift_ui = (g_shift_held[0] || g_shift_held[1]); }
                else if (note == 33) pp_dsp_jog_touch(app, dk, down);
                else if (note == 9) {
                    if (down && (g_shift_held[side] || app->shift_ui))
                        pp_dsp_backspin(app, dk);
                    else
                        pp_dsp_cue_press(app, dk, down);
                } else if (note == 36 && (g_shift_held[side] || app->shift_ui)) {
                    /* Shift+Slip = Censor (momentary slip-reverse) */
                    pp_dsp_censor_toggle(app, dk, down);
                } else if (note >= 15 && note <= 22 && app->decks[dk].pad_mode == PP_PAD_GATE_CUE) {
                    pp_dsp_gate_cue(app, dk, note - 15, down);
                } else if (note >= 15 && note <= 22 && app->decks[dk].pad_mode == PP_PAD_PAD_FX) {
                    pp_dsp_pad_fx(app, dk, note - 15, down);
                } else if (note >= 15 && note <= 22 && !down &&
                           (app->decks[dk].pad_mode == PP_PAD_SLICER || app->decks[dk].pad_mode == PP_PAD_SLICE_LOOP)) {
                    app->decks[dk].slicer_held_pad = -1;
                } else if (down) {
                    if (note == 10) {
                        if (g_shift_held[side] || app->shift_ui) pp_dsp_release_fx(app, dk);
                        else pp_dsp_play_toggle(app, dk);
                    } else if (note == 8) {
                        if (g_shift_held[side] || app->shift_ui) pp_dsp_set_master(app, dk);
                        else pp_dsp_sync_toggle(app, dk);
                    } else if (note == 34) {
                        if (g_shift_held[side] || app->shift_ui) pp_dsp_tempo_range_cycle(app, dk);
                        else app->decks[dk].master_tempo ^= 1;
                    } else if (note == 35) {
                        if (g_shift_held[side] || app->shift_ui) pp_dsp_reverse_toggle(app, dk);
                        else app->decks[dk].vinyl_mode ^= 1;
                    } else if (note == 36) pp_dsp_slip_toggle(app, dk);
                    else if (note == 6) {
                        if (g_shift_held[side] || app->shift_ui) pp_dsp_track_skip(app, dk, -1);
                        else pp_dsp_beatjump(app, dk, -app->decks[dk].beatjump_beats);
                    } else if (note == 7) {
                        if (g_shift_held[side] || app->shift_ui) pp_dsp_track_skip(app, dk, +1);
                        else pp_dsp_beatjump(app, dk, app->decks[dk].beatjump_beats);
                    } else if (note == 37) {
                        if (g_shift_held[side] || app->shift_ui) pp_dsp_reloop(app, dk);
                        else pp_dsp_loop_in(app, dk);
                    } else if (note == 38) {
                        pp_dsp_loop_out(app, dk);
                    } else if (note == 39) {
                        if (g_shift_held[side] || app->shift_ui) pp_dsp_reloop(app, dk);
                        else pp_dsp_loop_toggle(app, dk, app->decks[dk].loop_beats, 0);
                    } else if (note == 40) pp_dsp_pitch_bend_btn(app, dk, -1);
                    else if (note == 41) pp_dsp_pitch_bend_btn(app, dk, +1);
                    else if (note >= 11 && note <= 14) {
                        int m = note - 11;
                        if (g_shift_held[side] || app->shift_ui) m += 4;
                        /* Double-pressing current pad mode cycles into extended bank (PAD FX / MEM CUE / SAMPLER / STEMS) */
                        if (app->decks[dk].pad_mode == m && m + 8 < PP_PAD_COUNT) m += 8;
                        if (m < PP_PAD_COUNT) app->decks[dk].pad_mode = m;
                    } else if (note >= 15 && note <= 22) {
                        int pad = note - 15;
                        int pm = app->decks[dk].pad_mode;
                        int sh = g_shift_held[side] || app->shift_ui;
                        if (pm == PP_PAD_HOTCUE) pp_dsp_hotcue(app, dk, pad, sh);
                        else if (pm == PP_PAD_MEM_CUE) pp_dsp_mem_cue_pad(app, dk, pad, sh);
                        else if (pm == PP_PAD_AUTO_LOOP) {
                            if (sh) {
                                app->decks[dk].loop_active = 0;
                                app->decks[dk].slip_loop_active = 0;
                            } else {
                                static const double lbs[8] = {0.25,0.5,1,2,4,8,16,32};
                                pp_dsp_loop_toggle(app, dk, lbs[pad], 0);
                            }
                        } else if (pm == PP_PAD_LOOP_ROLL) {
                            if (sh) {
                                app->decks[dk].loop_active = 0;
                                app->decks[dk].slip_loop_active = 0;
                            } else {
                                static const double lbs[8] = {0.125,0.25,0.5,1,2,4,8,16};
                                pp_dsp_loop_toggle(app, dk, lbs[pad], 1);
                            }
                        } else if (pm == PP_PAD_SLICER) {
                            pp_dsp_slicer_pad(app, dk, pad, 0);
                        } else if (pm == PP_PAD_SLICE_LOOP) {
                            pp_dsp_slicer_pad(app, dk, pad, 1);
                        } else if (pm == PP_PAD_BEATJUMP) {
                            static const double bjs[8] = {-16,-8,-4,-1,1,4,8,16};
                            pp_dsp_beatjump(app, dk, bjs[pad]);
                        } else if (pm == PP_PAD_KEYSHIFT) {
                            pp_dsp_key_shift(app, dk, sh ? 0 : (pad - 4));
                        } else if (pm == PP_PAD_SAMPLER) {
                            pp_dsp_sampler_trigger(app, pad);
                        } else if (pm == PP_PAD_STEMS && pad < 4) {
                            if (sh) {
                                for (int s = 0; s < 4; s++) app->decks[dk].stem_mute[s] = 0;
                            } else {
                                app->decks[dk].stem_mute[pad] ^= 1;
                            }
                        }
                    }
                }
            } else if (ch == 6 && down) {
                if (note == 6) app->mixer.bfx_on ^= 1;
                else if (note == 7) pp_dsp_release_fx(app, app->active_left_deck);
                else if (note == 9 && app->mixer.bfx_beat_idx > 0) app->mixer.bfx_beat_idx--;
                else if (note == 10 && app->mixer.bfx_beat_idx < 8) app->mixer.bfx_beat_idx++;
            } else if (ch == 7 && down) {
                if (note == 6) app->mixer.bfx2_on ^= 1;
                else if (note == 7) app->decks[app->active_right_deck].quantize ^= 1;
                else if (note == 9 && app->mixer.bfx2_beat_idx > 0) app->mixer.bfx2_beat_idx--;
                else if (note == 10 && app->mixer.bfx2_beat_idx < 8) app->mixer.bfx2_beat_idx++;
            } else if (ch == 15 && down) {
                if (note == 7) app->view = (app->view == PP_VIEW_BROWSE) ? PP_VIEW_PERF : PP_VIEW_BROWSE;
                else if (note == 3) app->view = PP_VIEW_PERF;
                else if (note == 20) app->view = (app->view == PP_VIEW_DRIVES) ? PP_VIEW_PERF : PP_VIEW_DRIVES;
                else if (note == 21) { app->mixer.mic_on[0] ^= 1; hw_toast(app, app->mixer.mic_on[0] ? "MIC 1: ON AIR" : "MIC 1: OFF"); }
                else if (note == 22) { app->mixer.mic_on[1] ^= 1; hw_toast(app, app->mixer.mic_on[1] ? "MIC 2: ON AIR" : "MIC 2: OFF"); }
                else if (note == 23) { app->mixer.fader_start_l ^= 1; pp_dsp_save_settings(app); hw_toast(app, app->mixer.fader_start_l ? "FADER START L: ON" : "FADER START L: OFF"); }
                else if (note == 24) { app->mixer.fader_start_r ^= 1; pp_dsp_save_settings(app); hw_toast(app, app->mixer.fader_start_r ? "FADER START R: ON" : "FADER START R: OFF"); }
                else if (note == 25) {
                    app->mixer.zone_mode = (app->mixer.zone_mode + 1) % 3;
                    pp_dsp_save_settings(app);
                    static const char *const zl[3] = {"ZONE: BOOTH", "ZONE: MASTER", "ZONE: DECK 4"};
                    hw_toast(app, zl[app->mixer.zone_mode % 3]);
                } else if (note == 26) {
                    app->mixer.mic_talkover = (app->mixer.mic_talkover + 1) % 3;
                    pp_dsp_save_settings(app);
                    static const char *const tl[3] = {"TALKOVER: OFF", "TALKOVER: NORMAL", "TALKOVER: ADVANCED"};
                    hw_toast(app, tl[app->mixer.mic_talkover % 3]);
                } else if (note == 27) {
                    app->mixer.eq_iso_mode ^= 1;
                    app->settings.eq_iso_mode = app->mixer.eq_iso_mode;
                    pp_dsp_save_settings(app);
                    hw_toast(app, app->mixer.eq_iso_mode ? "EQ MODE: ISOLATOR" : "EQ MODE: EQ");
                } else if (note == 11) {
                    app->mixer.split_cue ^= 1;
                    hw_toast(app, app->mixer.split_cue ? "HEADPHONES: MONO SPLIT" : "HEADPHONES: STEREO");
                } else if (note == 12) app->mixer.cfx_mode = PP_CFX_FILTER;
                else if (note == 13) app->mixer.cfx_mode = PP_CFX_DUB_ECHO;
                else if (note == 14) app->mixer.cfx_mode = PP_CFX_SWEEP;
                else if (note == 15) app->mixer.cfx_mode = PP_CFX_NOISE;
                else if (note == 1 && app->filtered_count > 0)
                    pp_dsp_load_track(app, app->active_left_deck, (uint32_t)app->filtered_ids[app->selected_row]);
                else if (note == 2 && app->filtered_count > 0)
                    pp_dsp_load_track(app, app->active_right_deck, (uint32_t)app->filtered_ids[app->selected_row]);
                else if (note == 28) app->active_left_deck = 0;
                else if (note == 29) app->active_right_deck = 1;
                else if (note == 30) app->active_left_deck = 2;
                else if (note == 31) app->active_right_deck = 3;
            }
        }
    }
}

void pp_hw_sync_feedback(pp_app *app) {
    uint64_t now = hw_now_ms();
    if (g_seq_fd < 0 || now - g_last_fb_ms < 50ULL) return;
    g_last_fb_ms = now;

    /* 1. Sync Left/Right Jog Wheel LCD displays */
    int dks[2] = { app->active_left_deck, app->active_right_deck };
    for (int w = 0; w < 2; w++) {
        if (!g_wheels[w].present) continue;
        if (g_wheels[w].last_deck != dks[w])
            wheel_apply_deck(w, dks[w], app->settings.jog_brightness);
        wheel_send_angle(w, app->decks[dks[w]].jog_angle);
    }

    /* 2. Sync 8 FX OLED mini-screens (0..3 = Beat FX 1, 4..7 = Beat FX 2) */
    static const char *const beat_lbls[9] = {"1/8","1/4","1/2","3/4","1/1","2/1","4/1","8/1","16/1"};
    static const char *const route_lbls[6] = {"CH 1","CH 2","CH 3","CH 4","MST","MIC"};
    static const char *const mroute_lbls[3] = {"MIC1","MIC2","M1+2"};
    char buf[24];
    p4_oled_text(0, pp_bfx_name(app->mixer.bfx_mode));
    p4_oled_text(1, beat_lbls[app->mixer.bfx_beat_idx % 9]);
    p4_oled_text(2, app->mixer.bfx_route == 5 ? mroute_lbls[app->mixer.mic_fx_route % 3] : route_lbls[app->mixer.bfx_route % 6]);
    snprintf(buf, sizeof(buf), app->mixer.bfx_on ? "FX1 ON %d%%" : "FX1 OFF %d%%", (int)(app->mixer.bfx_depth * 100.0f));
    p4_oled_text(3, buf);

    p4_oled_text(4, pp_bfx_name(app->mixer.bfx2_mode));
    p4_oled_text(5, beat_lbls[app->mixer.bfx2_beat_idx % 9]);
    p4_oled_text(6, app->mixer.bfx2_route == 5 ? mroute_lbls[app->mixer.mic_fx_route % 3] : route_lbls[app->mixer.bfx2_route % 6]);
    snprintf(buf, sizeof(buf), app->mixer.bfx2_on ? "FX2 ON %d%%" : "FX2 OFF %d%%", (int)(app->mixer.bfx2_depth * 100.0f));
    p4_oled_text(7, buf);

    /* 3. Sync Deck Play/Cue/Sync + full Performance Pad RGB LEDs (all 12 modes!) */
    for (int side = 0; side < 2; side++) {
        int d = dks[side];
        int ch = 4 + side;
        const pp_deck *dk = &app->decks[d];
        int hc_mask = 0;
        for (int p = 0; p < 8; p++) if (dk->hotcues[p].active) hc_mask |= (1 << p);
        int st_mask = (dk->stem_mute[0] << 0) | (dk->stem_mute[1] << 1) | (dk->stem_mute[2] << 2) | (dk->stem_mute[3] << 3);
        int slip_blink = dk->slip_mode ? ((dk->slip_active || dk->censor_active) ? (int)((now / 140ULL) & 1ULL) : (int)((now / 320ULL) & 1ULL)) : 0;
        int slip_led = (dk->slip_mode || dk->censor_active) ? (app->settings.slip_flash ? (slip_blink ? 127 : 18) : 127) : 0;
        int sig = (dk->playing << 0) ^ (dk->sync_on << 1) ^ (dk->loop_active << 2) ^ (dk->master_tempo << 3)
                ^ (dk->pad_mode << 4) ^ (hc_mask << 8) ^ (st_mask << 16)
                ^ ((dk->slicer_slice & 7) << 20) ^ ((dk->mem_cue_count & 15) << 23)
                ^ (((app->mixer.pad_fx_active + 1) & 15) << 27) ^ ((dk->key_shift + 12) * 31)
                ^ (dk->slip_mode * 97) ^ (dk->slip_active * 131) ^ (dk->censor_active * 173)
                ^ (dk->vinyl_mode * 53) ^ (slip_led * 7);
        if (sig == g_last_led_state[side]) continue;
        g_last_led_state[side] = sig;

        seq_send_note(ch, 10, dk->playing ? 127 : 24);
        seq_send_note(ch, 9,  dk->loaded ? 127 : 20);
        seq_send_note(ch, 8,  dk->sync_on ? 127 : 0);
        seq_send_note(ch, 34, dk->master_tempo ? 127 : 0);
        seq_send_note(ch, 35, dk->vinyl_mode ? 127 : 0);
        seq_send_note(ch, 36, slip_led);
        seq_send_note(ch, 39, dk->loop_active ? 127 : 0);

        for (int p = 0; p < 8; p++) {
            uint32_t col = pp_hotcue_color(p);
            int lit = 0;
            switch (dk->pad_mode) {
                case PP_PAD_HOTCUE:
                    col = dk->hotcues[p].active ? dk->hotcues[p].color : pp_hotcue_color(p);
                    lit = dk->hotcues[p].active;
                    break;
                case PP_PAD_GATE_CUE:
                    col = (dk->gate_cue_held && dk->gate_cue_pad == p) ? PP_COL_WHITE : (dk->hotcues[p].active ? PP_COL_YELLOW : PP_COL_AMBER);
                    lit = dk->hotcues[p].active;
                    break;
                case PP_PAD_AUTO_LOOP:
                    col = PP_COL_AMBER;
                    lit = dk->loop_active;
                    break;
                case PP_PAD_LOOP_ROLL:
                    col = PP_COL_CYAN;
                    lit = dk->slip_loop_active;
                    break;
                case PP_PAD_SLICER:
                case PP_PAD_SLICE_LOOP:
                    col = (dk->slicer_active && dk->slicer_slice == p) ? PP_COL_WHITE : (dk->pad_mode == PP_PAD_SLICE_LOOP ? PP_COL_MAGENTA : PP_COL_BLUE);
                    lit = (dk->slicer_active && dk->slicer_slice == p);
                    break;
                case PP_PAD_BEATJUMP:
                    col = (p < 4) ? PP_COL_CYAN : PP_COL_GREEN;
                    lit = 1;
                    break;
                case PP_PAD_KEYSHIFT:
                    col = ((p - 4) == dk->key_shift) ? PP_COL_WHITE : PP_COL_BLUE;
                    lit = ((p - 4) == dk->key_shift || p == 4);
                    break;
                case PP_PAD_PAD_FX:
                    col = (app->mixer.pad_fx_active == p) ? PP_COL_WHITE : PP_COL_RED;
                    lit = (app->mixer.pad_fx_active == p);
                    break;
                case PP_PAD_MEM_CUE:
                    col = PP_COL_RED;
                    lit = (p < dk->mem_cue_count);
                    break;
                case PP_PAD_SAMPLER:
                    col = PP_COL_MAGENTA;
                    lit = 1;
                    break;
                case PP_PAD_STEMS:
                    if (p < 4) { col = dk->stem_mute[p] ? PP_COL_RED : PP_COL_GREEN; lit = 1; }
                    else { col = dk->stem_mute[p - 4] ? PP_COL_RED : PP_COL_BLUE; lit = dk->stem_mute[p - 4]; }
                    break;
                default:
                    col = pp_deck_color(d);
                    lit = (p < 4);
                    break;
            }
            int div = lit ? 1 : 6;
            p4_send_rgb(ch, 15 + p, ((col >> 16) & 255) / div, ((col >> 8) & 255) / div, (col & 255) / div);
        }
    }
}

void pp_hw_poll_power(pp_app *app) {
    if (!app) return;
    uint64_t now = hw_now_ms();
    if (g_pwr_fd >= 0) {
        struct input_event ev;
        while (read(g_pwr_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            if (ev.type == EV_KEY &&
                (ev.code == KEY_POWER || ev.code == KEY_SUSPEND || ev.code == KEY_SLEEP)) {
                if (ev.value == 1 && !g_pwr_down) {
                    g_pwr_down = 1;
                    g_pwr_down_ms = now;
                    g_pwr_long_fired = 0;
                } else if (ev.value == 0 && g_pwr_down) {
                    uint64_t held = now - g_pwr_down_ms;
                    g_pwr_down = 0;
                    if (!g_pwr_long_fired && held < 2000ULL) {
                        /* Short hold/press: cleanly return to EngineX OS */
                        app->reboot_to_enginex = 1;
                        app->running = 0;
                    }
                }
            }
        }
    }
    if (g_pwr_down && !g_pwr_long_fired && (now - g_pwr_down_ms) >= 2000ULL) {
        /* Held >= 2s: ask user to confirm shutdown */
        g_pwr_long_fired = 1;
        app->power_prompt_open = 1;
    }
}

int pp_hw_export_rekordbox_midi_csv(pp_app *app, char *out_path, size_t cap) {
    if (!app) return -1;
    char root[PP_PATH_MAX], exp_dir[PP_PATH_MAX + 32], fpath[PP_PATH_MAX + 96];
    snprintf(root, sizeof(root), "%s", app->cache_dir[0] ? app->cache_dir : "/data/openplatter/cache");
    size_t l = strlen(root);
    while (l > 1 && root[l - 1] == '/') root[--l] = '\0';
    char *sl = strrchr(root, '/');
    if (sl && sl != root && strcmp(sl + 1, "cache") == 0) *sl = '\0';
    mkdir(root, 0755);
    snprintf(exp_dir, sizeof(exp_dir), "%s/exports", root);
    mkdir(exp_dir, 0755);

    const char *mname = pp_rb_ctrl_name(app->settings.rb_ctrl_mode ? app->settings.rb_ctrl_mode : PP_RB_CTRL_XDJ_RX3);
    snprintf(fpath, sizeof(fpath), "%s/openplatter_%s_rekordbox.midi.csv", exp_dir, mname);

    FILE *f = fopen(fpath, "w");
    if (!f) return -1;
    fprintf(f, "@meta,name=OpenPlatter %s,type=MIDI,version=1.0,author=DJPD66\n", mname);
    fprintf(f, "# Ready for Rekordbox 5/6/7 MIDI Learn (Note: official USB HID Hardware Unlock requires genuine Pioneer hardware)\n");
    fprintf(f, "PlayPause,Button,900A,900A,Fast,Deck1,,\n");
    fprintf(f, "Cue,Button,9009,9009,Fast,Deck1,,\n");
    fprintf(f, "Sync,Button,9008,9008,Fast,Deck1,,\n");
    fprintf(f, "PlayPause,Button,910A,910A,Fast,Deck2,,\n");
    fprintf(f, "Cue,Button,9109,9109,Fast,Deck2,,\n");
    fprintf(f, "Sync,Button,9108,9108,Fast,Deck2,,\n");
    fprintf(f, "CrossFader,Fader,B00E,,Fast,Mixer,,\n");
    fprintf(f, "ChannelFader1,Fader,B00E,,Fast,Mixer1,,\n");
    fprintf(f, "ChannelFader2,Fader,B10E,,Fast,Mixer2,,\n");
    if (app->settings.rb_ctrl_mode == PP_RB_CTRL_XDJ_AZ) {
        fprintf(f, "ChannelFader3,Fader,B20E,,Fast,Mixer3,,\n");
        fprintf(f, "ChannelFader4,Fader,B30E,,Fast,Mixer4,,\n");
    }
    fprintf(f, "BeatFXOnOff,Button,9606,9606,Fast,FX,,\n");
    fprintf(f, "ColorFXOnOff,Button,9706,9706,Fast,FX,,\n");
    fprintf(f, "BrowseRotary,Rotary,B005,,Fast,Browse,,\n");
    fclose(f);

    if (out_path && cap > 0) snprintf(out_path, cap, "%s", fpath);
    app->last_export_ok = 1;
    snprintf(app->last_export_path, sizeof(app->last_export_path), "%s", fpath);
    snprintf(app->toast, sizeof(app->toast), "MIDI CSV saved (%s)", mname);
    app->toast_until_ms = hw_now_ms() + 2600ULL;
    return 0;
}

int pp_hw_dump_ppm(const uint32_t *argb, const char *path) {
    if (!argb || !path) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", PP_SCREEN_W, PP_SCREEN_H);
    uint8_t row[PP_SCREEN_W * 3];
    for (int y = 0; y < PP_SCREEN_H; y++) {
        for (int x = 0; x < PP_SCREEN_W; x++) {
            uint32_t p = argb[y * PP_SCREEN_W + x];
            row[x * 3]     = (uint8_t)((p >> 16) & 0xFF);
            row[x * 3 + 1] = (uint8_t)((p >> 8) & 0xFF);
            row[x * 3 + 2] = (uint8_t)(p & 0xFF);
        }
        fwrite(row, 1, sizeof(row), f);
    }
    fclose(f);
    return 0;
}
