/* fbshim-tsc.c — combined LD_PRELOAD shim for Denon Prime GO (JP11) & Prime 4 (JC11).
 *
 * PART 1 (fb): make rbp (and DirectFB) believe the framebuffer matches the
 * target Pioneer player (1280x800 RGB565 line_length=2560 for XDJ-RX3;
 * 800x480 RGB565 line_length=1600 for XDJ-XZ) while the physical fb (800x1280
 * portrait or 1280x800 32bpp DRM fb) is left untouched — DirectFB fbdev performs
 * RGB565->RGB32 conversion, LUT scaling (fit/fill), and optional rotation.
 *
 * PART 2 (touch): emulate Pioneer's tsc2007 (/dev/tsc2007_2-0048) AND ak4187
 * (/dev/ak4187_2-0048, used by XDJ-XZ) by dynamically discovering and translating
 * the Linux evdev touchscreen (/dev/input/event*):
 *   ioctl(fd, 0x80046b00 / 0x80046a00, &x) -> return max X (=3)
 *   ioctl(fd, 0x40046b00 / 0x40046a00, &x) -> accept
 *   ioctl(fd, 0x80026b01 / 0x80026a01, &y) -> return max Y (=3900)
 *   ioctl(fd, 0x40026b01 / 0x40026a01, &y) -> accept
 *   read(fd, buf, 6) -> ts_data { u8 flag; u8 pad; u16 x; u16 y }
 * Coordinates are queried via EVIOCGABS and transformed according to
 * TOUCH_ROTATE / DFB_ROTATE / devicetree inmusic,panel-rotation and
 * DFB_SCALE_MODE (fit/fill) into rbp's calibrated logical coordinate space.
 *
 * Build: arm-linux-gnueabi-gcc -O2 -march=armv5t -mfloat-abi=soft -fno-stack-protector
 *   -fPIC -shared -o fbshim-tsc.so fbshim-tsc.c -L$RX3/usr/lib -L$RX3/lib
 *   -lc -lpthread -Wl,-rpath-link,$RX3/lib:$RX3/usr/lib
 */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#define open     __glibc_redirect_open
#define open64   __glibc_redirect_open64
#define openat   __glibc_redirect_openat
#define openat64 __glibc_redirect_openat64
#include <fcntl.h>
#undef open
#undef open64
#undef openat
#undef openat64
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <stdint.h>
#include <poll.h>
#include "glibc213_compat.h"
#include "dualboot_hud.h"

#ifndef FBIOGET_VSCREENINFO
#define FBIOGET_VSCREENINFO 0x4600
#define FBIOPUT_VSCREENINFO 0x4601
#define FBIOGET_FSCREENINFO 0x4602
#define FBIOPAN_DISPLAY     0x4606
#endif

struct fb_var_screeninfo {
    unsigned int xres, yres, xres_virtual, yres_virtual, xoffset, yoffset;
    unsigned int bits_per_pixel, grayscale;
    struct { unsigned int offset, length, msb_right; } red, green, blue, transp;
    unsigned int nonstd;
    unsigned int activate;
    unsigned int height, width;
    unsigned int accel_flags;
    unsigned int pixclock, left_margin, right_margin, upper_margin, lower_margin;
    unsigned int hsync_len, vsync_len, sync, vmode;
    unsigned int rotate;
    unsigned int colorspace;
    unsigned int reserved[4];
};

struct fb_fix_screeninfo {
    char id[16];
    unsigned long smem_start;
    unsigned int smem_len;
    unsigned int type;
    unsigned int type_aux;
    unsigned int visual;
    unsigned short xpanstep, ypanstep, ywrapstep;
    unsigned int line_length;
    unsigned long mmio_start;
    unsigned int mmio_len;
    unsigned int accel;
    unsigned short capabilities;
    unsigned short reserved[2];
};

/* ============ real syscalls (no libdl) ============ */
static int real_ioctl(int fd, unsigned long request, void *arg)
{
    return syscall(SYS_ioctl, fd, request, arg);
}
static int real_open(const char *p, int flags)
{
    return syscall(SYS_openat, AT_FDCWD, p, flags, 0);
}
static int real_openat(int dirfd, const char *p, int flags, mode_t mode)
{
    return syscall(SYS_openat, dirfd, p, flags, mode);
}
static ssize_t real_read(int fd, void *buf, size_t n)
{
    return syscall(SYS_read, fd, buf, n);
}
static ssize_t real_write(int fd, const void *buf, size_t n)
{
    return syscall(SYS_write, fd, buf, n);
}
static int real_close(int fd)
{
    return syscall(SYS_close, fd);
}
static int real_poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    return syscall(SYS_poll, fds, nfds, timeout);
}
static int real_pipe2(int fds[2])
{
#ifdef SYS_pipe2
    int r = (int)syscall(SYS_pipe2, fds, 0);
    if (r == 0 || errno != ENOSYS)
        return r;
#endif
    return (int)syscall(SYS_pipe, fds);
}

static void tlog(const char *fmt, ...)
{
    int saved_errno = errno;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        int fd = real_openat(AT_FDCWD, "/tmp/fbshim-tsc.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            size_t len = (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1);
            (void)real_write(fd, buf, len);
            real_close(fd);
        }
    }
    errno = saved_errno;
}

/* ============ PART 2: tsc2007 / ak4187 emulation ============ */
#define TSC_DEVICE     "/dev/tsc2007_2-0048"
#define AK_DEVICE      "/dev/ak4187_2-0048"

static int is_tsc_path(const char *p)
{
    return p && strstr(p, "tsc2007") != NULL;
}
static int is_ak_path(const char *p)
{
    return p && strstr(p, "ak4187") != NULL;
}
#define DEFAULT_EVDEV  "/dev/input/event0"
#define DEFAULT_MAX    2048
#define TSC_MAX_X      3
#define TSC_MAX_Y      3900
#define MAX_TRACK_FDS  1024
#define MAX_MT_SLOTS   16

struct input_event {
    struct { uint32_t sec, usec; } time;
    uint16_t type, code;
    int32_t  value;
};

struct my_input_absinfo {
    int32_t value;
    int32_t minimum;
    int32_t maximum;
    int32_t fuzz;
    int32_t flat;
    int32_t resolution;
};

#define EV_SYN          0x00
#define EV_KEY          0x01
#define EV_ABS          0x03
#define ABS_X           0x00
#define ABS_Y           0x01
#define ABS_MT_SLOT     0x2f
#define ABS_MT_X        0x35
#define ABS_MT_Y        0x36
#define ABS_MT_TID      0x39
#define BTN_TOUCH       0x14a
#define INPUT_PROP_DIR  0x01
#define SYN_REPORT      0

#define MY_EVIOCGNAME(len)    _IOC(_IOC_READ, 'E', 0x06, (len))
#define MY_EVIOCGPROP(len)    _IOC(_IOC_READ, 'E', 0x09, (len))
#define MY_EVIOCGBIT(ev, len) _IOC(_IOC_READ, 'E', 0x20 + (ev), (len))
#define MY_EVIOCGABS(abs)     _IOR('E', 0x40 + (abs), struct my_input_absinfo)
#define TEST_BIT(arr, bit)    (((arr)[(bit) / 8] >> ((bit) % 8)) & 1)

static char g_evdev_path[64] = DEFAULT_EVDEV;
static char g_evdev_name[128] = "";
static int  g_xmin = 0, g_xmax = DEFAULT_MAX - 1;
static int  g_ymin = 0, g_ymax = DEFAULT_MAX - 1;
static int  g_touch_rot = 90; /* 0, 90 (left), 180, 270 (right) */
static int  g_touch_swap_xy = 0;
static int  g_touch_inv_x   = 0;
static int  g_touch_inv_y   = 0;
static int  g_phys_w = 800, g_phys_h = 1280;
static int  g_log_w = 1280, g_log_h = 800;
static int  g_is_xz = 0;
static int  g_opened_ak = 0;
static int  g_scale_fit = 1;
static int  g_model_inited = 0;
static int  g_touch_verbose = 0;
static int  g_xz_swipe = 1; /* XDJ-XZ vertical swipe-to-scroll (TOUCH_XZ_SWIPE=0 disables) */

/* Optional calibration overrides for XDJ-XZ / XDJ-RX3 ADC space (from rbp defaultFactor) */
static int  g_xz_ak_minx = 824, g_xz_ak_spanx = 3208, g_xz_ak_miny = 925, g_xz_ak_spany = 3056;
static int  g_xz_tsc_minx = 77, g_xz_tsc_spanx = 3900, g_xz_tsc_miny = 90, g_xz_tsc_spany = 3864;
/* XDJ-RX3 v1.20 defaultFactor @ 0x026861d8:
 *   invertX=1 minX=37 stepX=994 spanX=3976; invertY=0 minY=72 stepY=964 spanY=3856.
 *   Use 41..4013 and 74..3924 so every pixel stays strictly > minX/minY and maps 1:1. */
static int  g_rx3_minx = 41, g_rx3_spanx = 3972, g_rx3_miny = 74, g_rx3_spany = 3850;

#define MAX_TOUCH_CLIENTS 8

#ifndef O_CLOEXEC
#define O_CLOEXEC 02000000
#endif
#ifndef O_TMPFILE
#define O_TMPFILE 020200000
#endif

struct touch_client {
    int active;
    int wr_fd;
    int refs;
};

static int  evfd = -1;
static struct touch_client g_clients[MAX_TOUCH_CLIENTS];
static pthread_t reader_tid;
static int  reader_started = 0;

static unsigned char fake_touch_fd[MAX_TRACK_FDS]; /* 0=none, 1=tsc2007, 2=ak4187 */
static signed char   fd_client_slot[MAX_TRACK_FDS]; /* -1=none, 0..MAX_TOUCH_CLIENTS-1 */
static int  fd_client_inited = 0;
static unsigned char is_gpio_fd[MAX_TRACK_FDS];
static unsigned int   g_tsc_reg0 = TSC_MAX_X;
static unsigned short g_tsc_reg1 = TSC_MAX_Y;
static pthread_mutex_t g_touch_lock = PTHREAD_MUTEX_INITIALIZER;

static void init_fd_client_table_locked(void)
{
    if (fd_client_inited) return;
    for (int i = 0; i < MAX_TRACK_FDS; i++)
        fd_client_slot[i] = -1;
    for (int i = 0; i < MAX_TOUCH_CLIENTS; i++) {
        g_clients[i].active = 0;
        g_clients[i].wr_fd = -1;
        g_clients[i].refs = 0;
    }
    fd_client_inited = 1;
}

static void release_touch_fd_locked(int fd)
{
    if (fd < 0 || fd >= MAX_TRACK_FDS) return;
    init_fd_client_table_locked();
    int slot = fd_client_slot[fd];
    fake_touch_fd[fd] = 0;
    fd_client_slot[fd] = -1;
    if (slot >= 0 && slot < MAX_TOUCH_CLIENTS && g_clients[slot].active) {
        if (g_clients[slot].refs > 0)
            g_clients[slot].refs--;
        if (g_clients[slot].refs == 0) {
            if (g_clients[slot].wr_fd >= 0) {
                real_close(g_clients[slot].wr_fd);
                g_clients[slot].wr_fd = -1;
            }
            g_clients[slot].active = 0;
        }
    }
}

static void copy_tracked_fd_locked(int oldfd, int newfd)
{
    if (newfd < 0 || newfd >= MAX_TRACK_FDS) return;
    init_fd_client_table_locked();
    if (newfd != oldfd)
        release_touch_fd_locked(newfd);
    if (oldfd >= 0 && oldfd < MAX_TRACK_FDS) {
        is_gpio_fd[newfd] = is_gpio_fd[oldfd];
        fake_touch_fd[newfd] = fake_touch_fd[oldfd];
        int slot = fd_client_slot[oldfd];
        if (newfd != oldfd) {
            fd_client_slot[newfd] = (signed char)slot;
            if (slot >= 0 && slot < MAX_TOUCH_CLIENTS && g_clients[slot].active)
                g_clients[slot].refs++;
        }
    } else if (newfd != oldfd) {
        is_gpio_fd[newfd] = 0;
        fake_touch_fd[newfd] = 0;
        fd_client_slot[newfd] = -1;
    }
}

static int parse_rot_str(const char *s)
{
    if (!s || !*s) return -1;
    if (strcmp(s, "left") == 0 || strcmp(s, "90") == 0) return 90;
    if (strcmp(s, "right") == 0 || strcmp(s, "270") == 0) return 270;
    if (strcmp(s, "180") == 0) return 180;
    if (strcmp(s, "off") == 0 || strcmp(s, "none") == 0 || strcmp(s, "0") == 0) return 0;
    return db_atoi(s);
}

static int read_dt_u32_be(const char *path, int *out)
{
    int fd = real_open(path, O_RDONLY);
    if (fd < 0) return -1;
    unsigned char buf[4];
    ssize_t n = real_read(fd, buf, sizeof(buf));
    real_close(fd);
    if (n == 4) {
        *out = (int)(((uint32_t)buf[0] << 24) | ((uint32_t)buf[1] << 16) |
                     ((uint32_t)buf[2] << 8)  |  (uint32_t)buf[3]);
        return 0;
    }
    return -1;
}

static int env_int_default(const char *name, int defval)
{
    const char *v = getenv(name);
    if (!v || !*v) return defval;
    int parsed = db_atoi(v);
    return parsed > 0 ? parsed : defval;
}

static void init_model_fb_geom(void)
{
    if (g_model_inited) return;
    g_model_inited = 1;

    const char *m = getenv("DUALBOOT_MODEL");
    if (m && (strcasecmp(m, "xz") == 0 || strcasecmp(m, "XDJ-XZ") == 0 || strcasecmp(m, "xdjxz") == 0)) {
        g_is_xz = 1;
        g_log_w = 800;
        g_log_h = 480;
    } else if (g_opened_ak && (!m || !*m || strcasecmp(m, "auto") == 0)) {
        g_is_xz = 1;
        g_log_w = 800;
        g_log_h = 480;
    } else {
        g_is_xz = 0;
        g_log_w = 1280;
        g_log_h = 800;
    }

    const char *ew = getenv("FB_LOGICAL_W");
    const char *eh = getenv("FB_LOGICAL_H");
    if (ew && db_atoi(ew) > 0) g_log_w = db_atoi(ew);
    if (eh && db_atoi(eh) > 0) g_log_h = db_atoi(eh);

    const char *sc = getenv("DFB_SCALE_MODE");
    if (sc && strcmp(sc, "fill") == 0)
        g_scale_fit = 0;
    else
        g_scale_fit = 1;
}

static void init_touch_geometry(void)
{
    init_model_fb_geom();

    /* Query physical framebuffer dimensions if readable */
    int fbfd = real_open("/dev/fb0", O_RDONLY);
    if (fbfd >= 0) {
        struct fb_var_screeninfo rv;
        memset(&rv, 0, sizeof(rv));
        if (real_ioctl(fbfd, FBIOGET_VSCREENINFO, &rv) == 0 && rv.xres && rv.yres) {
            g_phys_w = (int)rv.xres;
            g_phys_h = (int)rv.yres;
        }
        real_close(fbfd);
    }

    /* Determine rotation: TOUCH_ROTATE > DFB_ROTATE > devicetree > fb geometry */
    int rot = parse_rot_str(getenv("TOUCH_ROTATE"));
    if (rot < 0) rot = parse_rot_str(getenv("DFB_ROTATE"));
    if (rot < 0) {
        int dt_rot = -1;
        if (read_dt_u32_be("/sys/firmware/devicetree/base/inmusic,panel-rotation", &dt_rot) == 0) {
            if (dt_rot == 0 || dt_rot == 90 || dt_rot == 180 || dt_rot == 270)
                rot = dt_rot;
        }
    }
    if (rot < 0) {
        rot = (g_phys_w < g_phys_h) ? 90 : 0;
    }
    g_touch_rot = ((rot % 360) + 360) % 360;

    const char *env_swap = getenv("TOUCH_SWAP_XY");
    if (env_swap && db_atoi(env_swap)) g_touch_swap_xy = 1;
    const char *env_ix = getenv("TOUCH_INVERT_X");
    if (env_ix && db_atoi(env_ix)) g_touch_inv_x = 1;
    const char *env_iy = getenv("TOUCH_INVERT_Y");
    if (env_iy && db_atoi(env_iy)) g_touch_inv_y = 1;
    const char *env_vb = getenv("TOUCH_VERBOSE");
    if (env_vb && db_atoi(env_vb)) g_touch_verbose = 1;
    const char *env_sw = getenv("TOUCH_XZ_SWIPE");
    if (env_sw && *env_sw)
        g_xz_swipe = (db_atoi(env_sw) != 0);
    else
        g_xz_swipe = 1;

    g_xz_ak_minx   = env_int_default("TOUCH_CALIB_MIN_X", g_xz_ak_minx);
    g_xz_ak_spanx  = env_int_default("TOUCH_CALIB_SPAN_X", g_xz_ak_spanx);
    g_xz_ak_miny   = env_int_default("TOUCH_CALIB_MIN_Y", g_xz_ak_miny);
    g_xz_ak_spany  = env_int_default("TOUCH_CALIB_SPAN_Y", g_xz_ak_spany);
    g_xz_tsc_minx  = env_int_default("TOUCH_CALIB_MIN_X", g_xz_tsc_minx);
    g_xz_tsc_spanx = env_int_default("TOUCH_CALIB_SPAN_X", g_xz_tsc_spanx);
    g_xz_tsc_miny  = env_int_default("TOUCH_CALIB_MIN_Y", g_xz_tsc_miny);
    g_xz_tsc_spany = env_int_default("TOUCH_CALIB_SPAN_Y", g_xz_tsc_spany);
    g_rx3_minx     = env_int_default("TOUCH_CALIB_MIN_X", g_rx3_minx);
    g_rx3_spanx    = env_int_default("TOUCH_CALIB_SPAN_X", g_rx3_spanx);
    g_rx3_miny     = env_int_default("TOUCH_CALIB_MIN_Y", g_rx3_miny);
    g_rx3_spany    = env_int_default("TOUCH_CALIB_SPAN_Y", g_rx3_spany);
}

static int name_looks_like_touch(const char *name)
{
    if (!name || !*name) return 0;
    return strcasestr(name, "touch") != NULL ||
           strcasestr(name, "goodix") != NULL ||
           strcasestr(name, "gt9") != NULL ||
           strcasestr(name, "ili") != NULL ||
           strcasestr(name, "ft5") != NULL ||
           strcasestr(name, "edt") != NULL ||
           strcasestr(name, "atmel") != NULL ||
           strcasestr(name, "mxt") != NULL ||
           strcasestr(name, "egalax") != NULL ||
           strcasestr(name, "hycon") != NULL ||
           strcasestr(name, "cst") != NULL;
}

static int probe_evdev_node(const char *path, int *score_out,
                            int *xmin_out, int *xmax_out,
                            int *ymin_out, int *ymax_out,
                            char *name_out, size_t name_sz)
{
    int fd = real_open(path, O_RDWR);
    if (fd < 0) fd = real_open(path, O_RDONLY);
    if (fd < 0) return -1;

    uint8_t evbits[8];
    uint8_t absbits[16];
    uint8_t keybits[96];
    uint8_t propbits[4];
    char devname[128];
    memset(evbits, 0, sizeof(evbits));
    memset(absbits, 0, sizeof(absbits));
    memset(keybits, 0, sizeof(keybits));
    memset(propbits, 0, sizeof(propbits));
    memset(devname, 0, sizeof(devname));

    if (real_ioctl(fd, MY_EVIOCGBIT(0, sizeof(evbits)), evbits) < 0 ||
        !TEST_BIT(evbits, EV_ABS)) {
        real_close(fd);
        return -1;
    }
    if (real_ioctl(fd, MY_EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits) < 0) {
        real_close(fd);
        return -1;
    }

    int has_mt = TEST_BIT(absbits, ABS_MT_X) && TEST_BIT(absbits, ABS_MT_Y);
    int has_st = TEST_BIT(absbits, ABS_X) && TEST_BIT(absbits, ABS_Y);
    if (!has_mt && !has_st) {
        real_close(fd);
        return -1;
    }

    (void)real_ioctl(fd, MY_EVIOCGNAME(sizeof(devname) - 1), devname);
    (void)real_ioctl(fd, MY_EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits);
    (void)real_ioctl(fd, MY_EVIOCGPROP(sizeof(propbits)), propbits);

    int has_btn_touch = TEST_BIT(evbits, EV_KEY) && TEST_BIT(keybits, BTN_TOUCH);
    int has_direct = TEST_BIT(propbits, INPUT_PROP_DIR);

    int score = 1;
    if (has_direct) score += 100;
    if (has_btn_touch) score += 50;
    if (has_mt) score += 20;
    if (has_st) score += 10;
    if (name_looks_like_touch(devname)) score += 5;

    struct my_input_absinfo ax, ay;
    memset(&ax, 0, sizeof(ax));
    memset(&ay, 0, sizeof(ay));

    if (has_mt) {
        (void)real_ioctl(fd, MY_EVIOCGABS(ABS_MT_X), &ax);
        (void)real_ioctl(fd, MY_EVIOCGABS(ABS_MT_Y), &ay);
    }
    if (ax.maximum <= ax.minimum && has_st)
        (void)real_ioctl(fd, MY_EVIOCGABS(ABS_X), &ax);
    if (ay.maximum <= ay.minimum && has_st)
        (void)real_ioctl(fd, MY_EVIOCGABS(ABS_Y), &ay);

    int xmin = 0, xmax = DEFAULT_MAX - 1;
    int ymin = 0, ymax = DEFAULT_MAX - 1;
    if (ax.maximum > ax.minimum) {
        xmin = ax.minimum;
        xmax = ax.maximum;
    }
    if (ay.maximum > ay.minimum) {
        ymin = ay.minimum;
        ymax = ay.maximum;
    }

    const char *ex = getenv("TOUCH_MAX_X");
    const char *ey = getenv("TOUCH_MAX_Y");
    if (ex && db_atoi(ex) > 0) { xmin = 0; xmax = db_atoi(ex) - 1; }
    if (ey && db_atoi(ey) > 0) { ymin = 0; ymax = db_atoi(ey) - 1; }

    if (score_out) *score_out = score;
    if (xmin_out) *xmin_out = xmin;
    if (xmax_out) *xmax_out = xmax;
    if (ymin_out) *ymin_out = ymin;
    if (ymax_out) *ymax_out = ymax;
    if (name_out && name_sz > 0) {
        snprintf(name_out, name_sz, "%s", devname);
    }

    return fd;
}

static int open_touch_evdev(void)
{
    const char *env_dev = getenv("TOUCH_DEV");
    if (env_dev && *env_dev) {
        int score = 0;
        snprintf(g_evdev_path, sizeof(g_evdev_path), "%s", env_dev);
        int fd = probe_evdev_node(g_evdev_path, &score,
                                  &g_xmin, &g_xmax, &g_ymin, &g_ymax,
                                  g_evdev_name, sizeof(g_evdev_name));
        if (fd >= 0) return fd;
        const char *ex = getenv("TOUCH_MAX_X");
        const char *ey = getenv("TOUCH_MAX_Y");
        if (ex && db_atoi(ex) > 0) { g_xmin = 0; g_xmax = db_atoi(ex) - 1; }
        if (ey && db_atoi(ey) > 0) { g_ymin = 0; g_ymax = db_atoi(ey) - 1; }
        return real_open(g_evdev_path, O_RDWR);
    }

    int best_fd = -1;
    int best_score = -1;
    int best_xmin = 0, best_xmax = DEFAULT_MAX - 1;
    int best_ymin = 0, best_ymax = DEFAULT_MAX - 1;
    char best_path[64] = "";
    char best_name[128] = "";

    for (int i = 0; i < 32; i++) {
        char candidate[64];
        char cand_name[128];
        int score = 0, cxmin = 0, cxmax = 0, cymin = 0, cymax = 0;
        snprintf(candidate, sizeof(candidate), "/dev/input/event%d", i);
        int fd = probe_evdev_node(candidate, &score,
                                  &cxmin, &cxmax, &cymin, &cymax,
                                  cand_name, sizeof(cand_name));
        if (fd < 0)
            continue;
        if (score > best_score) {
            if (best_fd >= 0)
                real_close(best_fd);
            best_fd = fd;
            best_score = score;
            best_xmin = cxmin;
            best_xmax = cxmax;
            best_ymin = cymin;
            best_ymax = cymax;
            snprintf(best_path, sizeof(best_path), "%s", candidate);
            snprintf(best_name, sizeof(best_name), "%s", cand_name);
        } else {
            real_close(fd);
        }
    }

    if (best_fd >= 0) {
        g_xmin = best_xmin;
        g_xmax = best_xmax;
        g_ymin = best_ymin;
        g_ymax = best_ymax;
        snprintf(g_evdev_path, sizeof(g_evdev_path), "%s", best_path);
        snprintf(g_evdev_name, sizeof(g_evdev_name), "%s", best_name);
        return best_fd;
    }

    snprintf(g_evdev_path, sizeof(g_evdev_path), "%s", DEFAULT_EVDEV);
    return real_open(g_evdev_path, O_RDWR);
}

static void transform_ex(int rx, int ry, int *lx, int *ly, int *sx_out, int *sy_out)
{
    int span_x = (g_xmax > g_xmin) ? (g_xmax - g_xmin + 1) : DEFAULT_MAX;
    int span_y = (g_ymax > g_ymin) ? (g_ymax - g_ymin + 1) : DEFAULT_MAX;
    int loc_xmin = g_xmin, loc_ymin = g_ymin;

    if (g_touch_swap_xy) {
        int tmp = rx; rx = ry; ry = tmp;
        tmp = loc_xmin; loc_xmin = loc_ymin; loc_ymin = tmp;
        tmp = span_x; span_x = span_y; span_y = tmp;
    }

    int nx = rx - loc_xmin;
    int ny = ry - loc_ymin;
    if (nx < 0) nx = 0; else if (nx >= span_x) nx = span_x - 1;
    if (ny < 0) ny = 0; else if (ny >= span_y) ny = span_y - 1;
    if (g_touch_inv_x) nx = span_x - 1 - nx;
    if (g_touch_inv_y) ny = span_y - 1 - ny;

    int px = (nx * g_phys_w) / span_x;
    int py = (ny * g_phys_h) / span_y;
    if (px < 0) px = 0; else if (px >= g_phys_w) px = g_phys_w - 1;
    if (py < 0) py = 0; else if (py >= g_phys_h) py = g_phys_h - 1;

    /* Map physical touch (px, py) to oriented landscape canvas (land_w x land_h) */
    int land_w = (g_touch_rot == 90 || g_touch_rot == 270) ? g_phys_h : g_phys_w;
    int land_h = (g_touch_rot == 90 || g_touch_rot == 270) ? g_phys_w : g_phys_h;
    int land_x, land_y;
    switch (g_touch_rot) {
    case 90:  /* left (CCW) */
        land_x = land_w - 1 - py;
        land_y = px;
        break;
    case 180:
        land_x = land_w - 1 - px;
        land_y = land_h - 1 - py;
        break;
    case 270: /* right (CW) */
        land_x = py;
        land_y = land_h - 1 - px;
        break;
    case 0:
    default:
        land_x = px;
        land_y = py;
        break;
    }

    /* Match DirectFB scaling viewport (fit vs fill) */
    int out_w = land_w, out_h = land_h, off_x = 0, off_y = 0;
    if ((g_log_w != land_w || g_log_h != land_h) && g_scale_fit) {
        if (land_w * g_log_h <= land_h * g_log_w) {
            out_w = land_w;
            out_h = (land_w * g_log_h) / g_log_w;
        } else {
            out_h = land_h;
            out_w = (land_h * g_log_w) / g_log_h;
        }
        off_x = (land_w - out_w) / 2;
        off_y = (land_h - out_h) / 2;
    }

    int vx = land_x - off_x;
    int vy = land_y - off_y;
    if (vx < 0) vx = 0; else if (vx >= out_w) vx = out_w - 1;
    if (vy < 0) vy = 0; else if (vy >= out_h) vy = out_h - 1;

    int screen_x = (vx * g_log_w) / out_w;
    int screen_y = (vy * g_log_h) / out_h;
    if (screen_x < 0) screen_x = 0; else if (screen_x >= g_log_w) screen_x = g_log_w - 1;
    if (screen_y < 0) screen_y = 0; else if (screen_y >= g_log_h) screen_y = g_log_h - 1;

    /* Convert logical screen coords into Pioneer's ADC ts_data calibration space.
     * XDJ-XZ v1.26 (ak4187, ti_tsc_=0): invertX=1 minX=822 spanX=3212; invertY=0 minY=923 spanY=3060
     *   commRxDataProc requires raw_x > 822 and raw_y > 923 to register press.
     * XDJ-XZ v1.26 (tsc2007, ti_tsc_=1): invertX=1 minX=75 spanX=3904; invertY=0 minY=88 spanY=3868
     * XDJ-RX3 v1.20 (defaultFactor @ 0x026861d8): invertX=1 minX=37 spanX=3976; invertY=0 minY=72 spanY=3856
     *   commRxDataProc drops any packet with raw_x <= 37 or raw_y <= 72 and divides by spanX/spanY! */
    int out_x, out_y;
    if (g_is_xz || g_opened_ak) {
        if (g_opened_ak) {
            out_x = g_xz_ak_minx + (((g_log_w - 1 - screen_x) * g_xz_ak_spanx) / (g_log_w - 1));
            out_y = g_xz_ak_miny + ((screen_y * g_xz_ak_spany) / (g_log_h - 1));
        } else {
            out_x = g_xz_tsc_minx + (((g_log_w - 1 - screen_x) * g_xz_tsc_spanx) / (g_log_w - 1));
            out_y = g_xz_tsc_miny + ((screen_y * g_xz_tsc_spany) / (g_log_h - 1));
        }
    } else {
        out_x = g_rx3_minx + (((g_log_w - 1 - screen_x) * g_rx3_spanx) / (g_log_w - 1));
        out_y = g_rx3_miny + ((screen_y * g_rx3_spany) / (g_log_h - 1));
    }

    *lx = out_x;
    *ly = out_y;
    if (sx_out) *sx_out = screen_x;
    if (sy_out) *sy_out = screen_y;
}

static void hud_write_req(const char *path, const char *payload)
{
    int fd = real_openat(AT_FDCWD, path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) {
        (void)real_write(fd, payload, strlen(payload));
        real_close(fd);
    }
}

static void hud_append_cmd(const char *payload)
{
    int fd = real_openat(AT_FDCWD, DB_HUD_CMD_REQ_PATH, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd >= 0) {
        (void)real_write(fd, payload, strlen(payload));
        real_close(fd);
    }
}

/* Returns 1 if touch-down at logical (sx, sy) hit an on-screen HUD button and
 * must be swallowed before reaching rbp. Works on both XDJ-RX3 and XDJ-XZ. */
static int hud_handle_touch_down(int sx, int sy)
{
    DualBootHudState st;
    DualBootHudBtn btns[DB_HUD_MAX_BTNS];
    unsigned long long now = db_hud_now_ms();

    memset(&st, 0, sizeof(st));
    db_hud_read_state(&st, now);
    if (!st.enabled)
        return 0;

    int n = db_hud_compute_layout(g_log_w, g_log_h, &st, btns, DB_HUD_MAX_BTNS);
    int hit = db_hud_hit_test(sx, sy, btns, n);

    if (hit == DB_HUD_BTN_NONE) {
        /* Any tap outside cancels a pending 2-tap eject confirmation or closes drawer/mounts (keeps nav_open). */
        if (st.armed_slot != 0 || st.drawer_open || st.mounts_open) {
            st.armed_slot = 0;
            st.armed_until_ms = 0;
            st.drawer_open = 0;
            st.mounts_open = 0;
            db_hud_write_ui_state(&st);
            tlog("hud: outside tap closed drawer/mounts or cleared armed eject\n");
        }
        return 0;
    }

    if (hit == DB_HUD_BTN_DRAWER) {
        st.drawer_open = st.drawer_open ? 0 : 1;
        st.mounts_open = 0;
        st.armed_slot = 0;
        st.armed_until_ms = 0;
        db_hud_write_ui_state(&st);
        tlog("hud: drawer %s (model=%s)\n",
             st.drawer_open ? "opened" : "closed", g_is_xz ? "xz" : "rx3");
        return 1;
    }

    if (hit == DB_HUD_BTN_MOUNTS) {
        st.mounts_open = st.mounts_open ? 0 : 1;
        st.drawer_open = 0;
        st.armed_slot = 0;
        st.armed_until_ms = 0;
        db_hud_write_ui_state(&st);
        tlog("hud: mounts panel %s (model=%s, ndrives=%d)\n",
             st.mounts_open ? "opened" : "closed", g_is_xz ? "xz" : "rx3", st.ndrives);
        return 1;
    }

    if (hit == DB_HUD_BTN_SETTINGS) {
        hud_write_req(DB_HUD_MENU_REQ_PATH, "open\n");
        st.drawer_open = 0;
        st.mounts_open = 0;
        st.armed_slot = 0;
        st.armed_until_ms = 0;
        st.menu_flash = 1;
        st.menu_until_ms = now + DB_HUD_FLASH_MS;
        db_hud_write_ui_state(&st);
        tlog("hud: settings button tapped (%d,%d) model=%s -> %s\n",
             sx, sy, g_is_xz ? "xz" : "rx3", DB_HUD_MENU_REQ_PATH);
        return 1;
    }

    if (hit == DB_HUD_BTN_NAV_TOGGLE) {
        st.nav_open = st.nav_open ? 0 : 1;
        st.drawer_open = 0;
        st.mounts_open = 0;
        st.armed_slot = 0;
        st.armed_until_ms = 0;
        db_hud_write_ui_state(&st);
        tlog("hud: touch nav bar %s (model=%s)\n",
             st.nav_open ? "opened" : "closed", g_is_xz ? "xz" : "rx3");
        return 1;
    }

    if (hit == DB_HUD_BTN_NAV_BACK || hit == DB_HUD_BTN_NAV_UP ||
        hit == DB_HUD_BTN_NAV_DOWN || hit == DB_HUD_BTN_NAV_OK) {
        const char *cmd = NULL;
        switch (hit) {
        case DB_HUD_BTN_NAV_BACK: cmd = "back\n"; break;
        case DB_HUD_BTN_NAV_UP:   cmd = "scroll:-1\n"; break;
        case DB_HUD_BTN_NAV_DOWN: cmd = "scroll:+1\n"; break;
        case DB_HUD_BTN_NAV_OK:   cmd = "sel\n"; break;
        default: break;
        }
        if (cmd)
            hud_append_cmd(cmd);
        return 1;
    }

    if (hit == DB_HUD_BTN_REMOUNT) {
        hud_write_req(DB_HUD_EJECT_REQ_PATH, "remount\n");
        st.mounts_open = 0;
        st.armed_slot = 0;
        st.armed_until_ms = 0;
        db_hud_write_ui_state(&st);
        tlog("hud: requested remount from MOUNTS panel\n");
        return 1;
    }

    if (hit >= DB_HUD_BTN_SOURCE && hit <= DB_HUD_BTN_MIC) {
        const char *cmd = NULL;
        switch (hit) {
        case DB_HUD_BTN_SOURCE:    cmd = "source\n"; break;
        case DB_HUD_BTN_INFO:      cmd = "info\n"; break;
        case DB_HUD_BTN_TAGLIST:   cmd = "taglist\n"; break;
        case DB_HUD_BTN_LINK:      cmd = "link\n"; break;
        case DB_HUD_BTN_REKORDBOX: cmd = "rekordbox\n"; break;
        case DB_HUD_BTN_MIC:       cmd = "mic\n"; break;
        default: break;
        }
        if (cmd) {
            hud_append_cmd(cmd);
            tlog("hud: section command %s (model=%s)\n",
                 cmd, g_is_xz ? "xz" : "rx3");
        }
        st.drawer_open = 0;
        st.armed_slot = 0;
        st.armed_until_ms = 0;
        db_hud_write_ui_state(&st);
        return 1;
    }

    if (hit >= DB_HUD_BTN_DRV0 && hit < DB_HUD_BTN_DRV0 + DB_HUD_MAX_DRIVES) {
        int idx = hit - DB_HUD_BTN_DRV0;
        if (idx >= 0 && idx < st.ndrives && st.drv_dev[idx][0]) {
            if (st.drv_slot[idx] == 1 || st.drv_slot[idx] == 2) {
                hud_append_cmd((st.drv_slot[idx] == 2) ? "browse_usb2\n" : "browse_usb1\n");
                tlog("hud: drive %s (%s) active on slot %d -> auto-browse\n",
                     st.drv_lbl[idx], st.drv_dev[idx], st.drv_slot[idx]);
            } else {
                char payload[48];
                snprintf(payload, sizeof(payload), "swap %s\n", st.drv_dev[idx]);
                hud_write_req(DB_HUD_EJECT_REQ_PATH, payload);
                tlog("hud: requested playlist swap to %s (%s)\n",
                     st.drv_lbl[idx], st.drv_dev[idx]);
            }
        }
        st.drawer_open = 0;
        st.mounts_open = 0;
        st.armed_slot = 0;
        st.armed_until_ms = 0;
        db_hud_write_ui_state(&st);
        return 1;
    }

    if (hit >= DB_HUD_BTN_DRV_ACT0 && hit < DB_HUD_BTN_DRV_ACT0 + DB_HUD_MAX_DRIVES) {
        int idx = hit - DB_HUD_BTN_DRV_ACT0;
        if (idx >= 0 && idx < st.ndrives && st.drv_dev[idx][0]) {
            int slot = st.drv_slot[idx];
            int is_int = (st.drv_kind[idx] == 2);
            if (is_int) {
                st.armed_slot = 0;
                st.armed_until_ms = 0;
                st.locked_slot = (slot == 1 || slot == 2) ? slot : 1;
                st.locked_until_ms = now + DB_HUD_FLASH_MS;
                db_hud_write_ui_state(&st);
                tlog("hud: REFUSED unmount of internal Engine Prime 4 drive %s\n", st.drv_dev[idx]);
                return 1;
            }
            if (slot == 1 || slot == 2) {
                if (st.armed_slot == slot && st.armed_until_ms > now) {
                    hud_write_req(DB_HUD_EJECT_REQ_PATH, (slot == 2) ? "2\n" : "1\n");
                    st.mounts_open = 0;
                    st.armed_slot = 0;
                    st.armed_until_ms = 0;
                    db_hud_write_ui_state(&st);
                    tlog("hud: confirmed safe unmount of removable slot %d (%s)\n", slot, st.drv_dev[idx]);
                } else {
                    st.armed_slot = slot;
                    st.armed_until_ms = now + DB_HUD_ARM_MS;
                    st.locked_slot = 0;
                    st.locked_until_ms = 0;
                    db_hud_write_ui_state(&st);
                    tlog("hud: armed safe unmount of removable slot %d (%s, tap again within 4s)\n", slot, st.drv_dev[idx]);
                }
                return 1;
            }
            /* Waiting/hub drive -> MOUNT (promote to full-playlist slot + usb-watch auto-browses) */
            char payload[48];
            snprintf(payload, sizeof(payload), "swap %s\n", st.drv_dev[idx]);
            hud_write_req(DB_HUD_EJECT_REQ_PATH, payload);
            st.mounts_open = 0;
            st.drawer_open = 0;
            st.armed_slot = 0;
            st.armed_until_ms = 0;
            db_hud_write_ui_state(&st);
            tlog("hud: MOUNT requested for %s (%s)\n", st.drv_lbl[idx], st.drv_dev[idx]);
        }
        return 1;
    }

    if (hit == DB_HUD_BTN_SLOT1 || hit == DB_HUD_BTN_SLOT2) {
        int slot = (hit == DB_HUD_BTN_SLOT2) ? 2 : 1;
        int is_internal = (slot == 2) ? st.slot2_internal : st.slot1_internal;
        if (is_internal) {
            /* Double-lock: never request eject of Prime 4 internal SATA drive */
            st.armed_slot = 0;
            st.armed_until_ms = 0;
            st.locked_slot = slot;
            st.locked_until_ms = now + DB_HUD_FLASH_MS;
            db_hud_write_ui_state(&st);
            tlog("hud: REFUSED eject of internal Engine Prime 4 drive on slot %d\n", slot);
            return 1;
        }
        if (st.armed_slot == slot && st.armed_until_ms > now) {
            hud_write_req(DB_HUD_EJECT_REQ_PATH, (slot == 2) ? "2\n" : "1\n");
            st.drawer_open = 0;
            st.mounts_open = 0;
            st.armed_slot = 0;
            st.armed_until_ms = 0;
            db_hud_write_ui_state(&st);
            tlog("hud: confirmed safe eject of removable slot %d\n", slot);
        } else {
            st.armed_slot = slot;
            st.armed_until_ms = now + DB_HUD_ARM_MS;
            st.locked_slot = 0;
            st.locked_until_ms = 0;
            db_hud_write_ui_state(&st);
            tlog("hud: armed safe eject of removable slot %d (tap again within 4s)\n", slot);
        }
        return 1;
    }
    return 0;
}

static void push_touch(int flag, int x, int y)
{
    unsigned char buf[6];
    buf[0] = (unsigned char)(flag ? 1 : 0);
    buf[1] = 0;
    buf[2] = (unsigned char)(x & 0xff);
    buf[3] = (unsigned char)((x >> 8) & 0xff);
    buf[4] = (unsigned char)(y & 0xff);
    buf[5] = (unsigned char)((y >> 8) & 0xff);

    pthread_mutex_lock(&g_touch_lock);
    init_fd_client_table_locked();
    for (int i = 0; i < MAX_TOUCH_CLIENTS; i++) {
        if (!g_clients[i].active || g_clients[i].wr_fd < 0)
            continue;
        ssize_t w = real_write(g_clients[i].wr_fd, buf, 6);
        if (w < 0 && errno == EPIPE) {
            real_close(g_clients[i].wr_fd);
            g_clients[i].wr_fd = -1;
            g_clients[i].active = 0;
            g_clients[i].refs = 0;
        }
    }
    pthread_mutex_unlock(&g_touch_lock);
}

static void *reader_thread(void *arg)
{
    struct input_event ev;
    int rx = 0, ry = 0;
    int st_x = 0, st_y = 0;
    int st_has_xy = 0;
    int btn_touch_down = 0;
    int cur_slot = 0;
    int active_slot = -1;
    int mt_seen = 0;
    int slot_down[MAX_MT_SLOTS];
    int slot_has_xy[MAX_MT_SLOTS];
    int slot_x[MAX_MT_SLOTS];
    int slot_y[MAX_MT_SLOTS];
    int last_flag = 0, last_x = 0, last_y = 0;
    int hud_swallow = 0;
    int hold_frames = 0;
    int swipe_eligible = 0, swipe_active = 0;
    int swipe_start_sx = 0, swipe_start_sy = 0, swipe_anchor_sy = 0;
    unsigned long long last_push_ms = 0;
    int diag_events = 0;
    int diag_errs = 0;
    (void)arg;

    memset(slot_down, 0, sizeof(slot_down));
    memset(slot_has_xy, 0, sizeof(slot_has_xy));
    memset(slot_x, 0, sizeof(slot_x));
    memset(slot_y, 0, sizeof(slot_y));

    /* Protect rbp if a touch fd is ever closed via raw syscall (bypassing close()). */
    sigset_t pipe_set;
    sigemptyset(&pipe_set);
    sigaddset(&pipe_set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe_set, NULL);

    for (;;) {
        if (last_flag > 0 && !hud_swallow) {
            struct pollfd pfd;
            pfd.fd = evfd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int pr = real_poll(&pfd, 1, 16);
            if (pr == 0) {
                /* Match real resistive tsc2007/ak4187 continuous sample streaming while held.
                 * Pioneer's Touchscreen Calibration (Calibration::dataHandler) and long-press
                 * handlers rely on repeated flag=1 samples even when a finger is stationary. */
                push_touch(1, last_x, last_y);
                last_push_ms = db_monotonic_ms();
                hold_frames++;
                if (g_touch_verbose && (hold_frames == 1 || hold_frames == 25 || hold_frames == 100)) {
                    tlog("touch: hold stream frame=%d out=(%d,%d)\n", hold_frames, last_x, last_y);
                }
                continue;
            }
            if (pr < 0 && errno == EINTR)
                continue;
        }
        ssize_t n = real_read(evfd, &ev, sizeof(ev));
        if (n != (ssize_t)sizeof(ev)) {
            if (n < 0 && (errno == EINTR || errno == EAGAIN))
                continue;
            if (diag_errs < 5) {
                tlog("touch: evdev read n=%d expected=%d errno=%d\n",
                     (int)n, (int)sizeof(ev), errno);
                diag_errs++;
            }
            if (last_flag > 0) {
                push_touch(0, last_x, last_y);
                last_flag = 0;
                hold_frames = 0;
            }
            btn_touch_down = 0;
            st_has_xy = 0;
            active_slot = -1;
            cur_slot = 0;
            mt_seen = 0;
            memset(slot_down, 0, sizeof(slot_down));
            memset(slot_has_xy, 0, sizeof(slot_has_xy));
            real_close(evfd);
            evfd = -1;
            while (evfd < 0) {
                evfd = open_touch_evdev();
                if (evfd < 0)
                    usleep(500000);
            }
            tlog("touch: evdev reopened %s (%s)\n",
                 g_evdev_path, g_evdev_name[0] ? g_evdev_name : "unknown");
            continue;
        }
        if (diag_events < 12) {
            tlog("touch: raw_ev type=%u code=%u val=%d\n",
                 (unsigned)ev.type, (unsigned)ev.code, (int)ev.value);
            diag_events++;
        }
        switch (ev.type) {
        case EV_ABS:
            if (ev.code == ABS_MT_SLOT) {
                if (ev.value >= 0 && ev.value < MAX_MT_SLOTS)
                    cur_slot = ev.value;
            } else if (ev.code == ABS_MT_X) {
                mt_seen = 1;
                if (cur_slot >= 0 && cur_slot < MAX_MT_SLOTS) {
                    slot_x[cur_slot] = ev.value;
                    slot_has_xy[cur_slot] |= 1;
                }
            } else if (ev.code == ABS_MT_Y) {
                mt_seen = 1;
                if (cur_slot >= 0 && cur_slot < MAX_MT_SLOTS) {
                    slot_y[cur_slot] = ev.value;
                    slot_has_xy[cur_slot] |= 2;
                }
            } else if (ev.code == ABS_MT_TID) {
                mt_seen = 1;
                if (cur_slot >= 0 && cur_slot < MAX_MT_SLOTS) {
                    if (ev.value >= 0) {
                        slot_down[cur_slot] = 1;
                        if (active_slot < 0)
                            active_slot = cur_slot;
                    } else {
                        slot_down[cur_slot] = 0;
                        slot_has_xy[cur_slot] = 0;
                        if (cur_slot == active_slot) {
                            active_slot = -1;
                            for (int s = 0; s < MAX_MT_SLOTS; s++) {
                                if (slot_down[s]) { active_slot = s; break; }
                            }
                        }
                    }
                }
            } else if (ev.code == ABS_X) {
                st_x = ev.value;
                st_has_xy |= 1;
            } else if (ev.code == ABS_Y) {
                st_y = ev.value;
                st_has_xy |= 2;
            }
            break;
        case EV_KEY:
            if (ev.code == BTN_TOUCH)
                btn_touch_down = ev.value ? 1 : 0;
            break;
        case EV_SYN:
            if (ev.code == SYN_REPORT) {
                int cur_flag = 0;
                if (active_slot >= 0 && slot_down[active_slot]) {
                    cur_flag = 1;
                    if (slot_has_xy[active_slot] == 3 || st_has_xy != 3) {
                        rx = slot_x[active_slot];
                        ry = slot_y[active_slot];
                    } else {
                        rx = st_x;
                        ry = st_y;
                    }
                } else if (btn_touch_down) {
                    cur_flag = 1;
                    if (mt_seen && cur_slot >= 0 && cur_slot < MAX_MT_SLOTS && slot_has_xy[cur_slot] == 3) {
                        rx = slot_x[cur_slot];
                        ry = slot_y[cur_slot];
                    } else if (st_has_xy == 3) {
                        rx = st_x;
                        ry = st_y;
                    }
                } else {
                    cur_flag = 0;
                }

                int lx, ly, sx, sy;
                transform_ex(rx, ry, &lx, &ly, &sx, &sy);
                if (cur_flag && last_flag <= 0) {
                    swipe_active = 0;
                    swipe_eligible = 0;
                    if (hud_handle_touch_down(sx, sy)) {
                        hud_swallow = 1;
                        hold_frames = 0;
                        last_flag = 1;
                        last_x = lx;
                        last_y = ly;
                        break;
                    }
                    hud_swallow = 0;
                    if (g_is_xz && g_xz_swipe && sy >= 58 && sy <= (g_log_h - 38)) {
                        swipe_eligible = 1;
                        swipe_start_sx = sx;
                        swipe_start_sy = sy;
                        swipe_anchor_sy = sy;
                    }
                }
                if (hud_swallow) {
                    if (!cur_flag) {
                        hud_swallow = 0;
                        hold_frames = 0;
                        last_flag = 0;
                        swipe_active = 0;
                        swipe_eligible = 0;
                    }
                    break;
                }
                if (swipe_active) {
                    if (!cur_flag) {
                        swipe_active = 0;
                        swipe_eligible = 0;
                        hold_frames = 0;
                        last_flag = 0;
                        break;
                    }
                    int dy_step = sy - swipe_anchor_sy;
                    const int step_px = 26;
                    while (dy_step <= -step_px) {
                        /* Finger dragged UP -> scroll DOWN list */
                        hud_append_cmd("scroll:+1\n");
                        swipe_anchor_sy -= step_px;
                        dy_step = sy - swipe_anchor_sy;
                    }
                    while (dy_step >= step_px) {
                        /* Finger dragged DOWN -> scroll UP list */
                        hud_append_cmd("scroll:-1\n");
                        swipe_anchor_sy += step_px;
                        dy_step = sy - swipe_anchor_sy;
                    }
                    break;
                }
                if (cur_flag && last_flag > 0 && swipe_eligible) {
                    int dx_tot = sx - swipe_start_sx;
                    int dy_tot = sy - swipe_start_sy;
                    int adx = (dx_tot < 0) ? -dx_tot : dx_tot;
                    int ady = (dy_tot < 0) ? -dy_tot : dy_tot;
                    if (ady >= 22 && ady * 2 > adx * 3) {
                        /* Vertical browse swipe detected: cancel pending rbp tap press cleanly */
                        swipe_active = 1;
                        swipe_eligible = 0;
                        push_touch(0, last_x, last_y);
                        usleep(4000);
                        push_touch(0, last_x, last_y);
                        if (dy_tot < 0)
                            hud_append_cmd("scroll:+1\n");
                        else
                            hud_append_cmd("scroll:-1\n");
                        swipe_anchor_sy = sy;
                        if (g_touch_verbose)
                            tlog("touch: XZ vertical swipe engaged at (%d,%d) dy=%d\n", sx, sy, dy_tot);
                        break;
                    } else if (adx >= 22) {
                        /* Horizontal drag (waveform / slider) -> keep 100% native to rbp */
                        swipe_eligible = 0;
                    }
                }
                if (cur_flag != last_flag || (cur_flag && (lx != last_x || ly != last_y))) {
                    unsigned long long now_ms = db_monotonic_ms();
                    if (cur_flag && last_flag <= 0) {
                        /* Touch down: emit 3 frames spaced by 6ms so TouchAdValueHysteresis
                         * (which drops initial frame(s) after idle) reliably accepts quick taps. */
                        push_touch(1, lx, ly);
                        usleep(6000);
                        push_touch(1, lx, ly);
                        usleep(6000);
                        push_touch(1, lx, ly);
                        last_push_ms = db_monotonic_ms();
                        hold_frames = 0;
                    } else if (!cur_flag && last_flag > 0) {
                        /* Touch up: emit 2 frames spaced by 4ms so lifts never get dropped. */
                        push_touch(0, lx, ly);
                        usleep(4000);
                        push_touch(0, lx, ly);
                        hold_frames = 0;
                        swipe_eligible = 0;
                        swipe_active = 0;
                    } else {
                        /* Throttle capacitive 120-240Hz drag reports to ~60Hz so resistive
                         * ak4187/tsc2007 pipe never lags behind finger. */
                        if (now_ms >= last_push_ms && (now_ms - last_push_ms) < 16ULL) {
                            last_x = lx;
                            last_y = ly;
                            break;
                        }
                        push_touch(cur_flag, lx, ly);
                        if (cur_flag)
                            last_push_ms = now_ms;
                    }
                    if (g_touch_verbose || cur_flag != last_flag) {
                        tlog("touch: proto=%s raw=(%d,%d) screen=(%d,%d) flag=%d -> out=(%d,%d)\n",
                             g_opened_ak ? "ak4187" : "tsc2007", rx, ry, sx, sy, cur_flag, lx, ly);
                    }
                    last_flag = cur_flag;
                    last_x = lx;
                    last_y = ly;
                } else if (cur_flag && last_flag > 0) {
                    /* Keep streaming ~60Hz even when evdev delivers unchanged ABS_MT_PRESSURE/etc. */
                    unsigned long long now_ms = db_monotonic_ms();
                    if (now_ms >= last_push_ms && (now_ms - last_push_ms) >= 16ULL) {
                        push_touch(1, last_x, last_y);
                        last_push_ms = now_ms;
                        hold_frames++;
                        if (g_touch_verbose && (hold_frames == 1 || hold_frames == 25 || hold_frames == 100)) {
                            tlog("touch: hold stream frame=%d out=(%d,%d)\n", hold_frames, last_x, last_y);
                        }
                    }
                }
            }
            break;
        default:
            break;
        }
    }
    return NULL;
}

static void ensure_reader_locked(void)
{
    if (reader_started)
        return;
    init_touch_geometry();
    evfd = open_touch_evdev();
    if (evfd < 0) {
        tlog("fbshim-tsc: failed to open evdev touch (%s, errno=%d)\n", g_evdev_path, errno);
        return;
    }
    if (pthread_create(&reader_tid, NULL, reader_thread, NULL) != 0) {
        real_close(evfd);
        evfd = -1;
        return;
    }
    reader_started = 1;
    int c_minx = g_is_xz ? (g_opened_ak ? g_xz_ak_minx : g_xz_tsc_minx) : g_rx3_minx;
    int c_spanx = g_is_xz ? (g_opened_ak ? g_xz_ak_spanx : g_xz_tsc_spanx) : g_rx3_spanx;
    int c_miny = g_is_xz ? (g_opened_ak ? g_xz_ak_miny : g_xz_tsc_miny) : g_rx3_miny;
    int c_spany = g_is_xz ? (g_opened_ak ? g_xz_ak_spany : g_xz_tsc_spany) : g_rx3_spany;
    tlog("fbshim-tsc: ready model=%s dev=%s (%s) abs=[%d..%d]x[%d..%d] phys=%dx%d log=%dx%d rot=%d scale=%s proto=%s adc=[%d..%d]x[%d..%d]\n",
         g_is_xz ? "xz" : "rx3",
         g_evdev_path,
         g_evdev_name[0] ? g_evdev_name : "unknown",
         g_xmin, g_xmax, g_ymin, g_ymax,
         g_phys_w, g_phys_h, g_log_w, g_log_h,
         g_touch_rot, g_scale_fit ? "fit" : "fill",
         g_opened_ak ? "ak4187" : "tsc2007",
         c_minx, c_minx + c_spanx, c_miny, c_miny + c_spany);
}

static int tsc_open_impl(int is_ak, int flags)
{
    int fds[2] = { -1, -1 };
    int slot = -1;

    pthread_mutex_lock(&g_touch_lock);
    init_fd_client_table_locked();
    if (is_ak) {
        g_opened_ak = 1;
        const char *m = getenv("DUALBOOT_MODEL");
        if (!m || !*m || strcasecmp(m, "auto") == 0) {
            g_is_xz = 1;
            g_log_w = 800;
            g_log_h = 480;
        }
    }
    ensure_reader_locked();

    for (int i = 0; i < MAX_TOUCH_CLIENTS; i++) {
        if (!g_clients[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&g_touch_lock);
        errno = EMFILE;
        return -1;
    }
    if (real_pipe2(fds) < 0) {
        pthread_mutex_unlock(&g_touch_lock);
        return -1;
    }

    /* Write end is ALWAYS non-blocking + close-on-exec so reader_thread never stalls
     * if rbp opens an auxiliary fd (e.g. for ioctl/probe) and never reads from it. */
    int wfl = (int)syscall(SYS_fcntl, fds[1], F_GETFL, 0);
    if (wfl >= 0)
        (void)syscall(SYS_fcntl, fds[1], F_SETFL, wfl | O_NONBLOCK);
    (void)syscall(SYS_fcntl, fds[1], F_SETFD, FD_CLOEXEC);

    /* Read end strictly mirrors the caller's requested O_NONBLOCK / O_CLOEXEC flags. */
    if (flags & O_NONBLOCK) {
        int rfl = (int)syscall(SYS_fcntl, fds[0], F_GETFL, 0);
        if (rfl >= 0 && !(rfl & O_NONBLOCK))
            (void)syscall(SYS_fcntl, fds[0], F_SETFL, rfl | O_NONBLOCK);
    }
    if (flags & O_CLOEXEC)
        (void)syscall(SYS_fcntl, fds[0], F_SETFD, FD_CLOEXEC);

    g_clients[slot].active = 1;
    g_clients[slot].wr_fd = fds[1];
    g_clients[slot].refs = 1;
    if (fds[0] >= 0 && fds[0] < MAX_TRACK_FDS) {
        fake_touch_fd[fds[0]] = is_ak ? 2 : 1;
        fd_client_slot[fds[0]] = (signed char)slot;
    }
    if (g_touch_verbose) {
        tlog("touch: rbp_open dev=%s fd=%d slot=%d flags=0x%x nonblock=%d\n",
             is_ak ? AK_DEVICE : TSC_DEVICE, fds[0], slot, flags, (flags & O_NONBLOCK) ? 1 : 0);
    }
    pthread_mutex_unlock(&g_touch_lock);
    return fds[0];
}

/* ============ entry points ============ */

static void maybe_log_settings_open(const char *pathname, int fd)
{
    static char seen[32][96];
    static int seen_n = 0;
    if (fd >= 0 || !pathname || !*pathname)
        return;
    if (!strcasestr(pathname, "backlight") &&
        !strcasestr(pathname, "brightness") &&
        !strcasestr(pathname, "pwm") &&
        !strcasestr(pathname, "calib") &&
        !strcasestr(pathname, "touchpanel") &&
        !strcasestr(pathname, "settings") &&
        !strcasestr(pathname, "eeprom") &&
        !strcasestr(pathname, "nvram") &&
        !strcasestr(pathname, "standby") &&
        !strcasestr(pathname, "dimmer"))
        return;
    int saved_errno = errno;
    pthread_mutex_lock(&g_touch_lock);
    for (int i = 0; i < seen_n; i++) {
        if (strncmp(seen[i], pathname, sizeof(seen[i]) - 1) == 0) {
            pthread_mutex_unlock(&g_touch_lock);
            errno = saved_errno;
            return;
        }
    }
    if (seen_n < 32) {
        snprintf(seen[seen_n], sizeof(seen[seen_n]), "%s", pathname);
        seen_n++;
        pthread_mutex_unlock(&g_touch_lock);
        tlog("settings: open miss path=%s errno=%d\n", pathname, saved_errno);
    } else {
        pthread_mutex_unlock(&g_touch_lock);
    }
    errno = saved_errno;
}

static void track_regular_fd(int fd, const char *pathname)
{
    maybe_log_settings_open(pathname, fd);
    if (fd < 0 || fd >= MAX_TRACK_FDS)
        return;
    unsigned char gpio = (pathname && strstr(pathname, "gpiodrv")) ? 1 : 0;
    pthread_mutex_lock(&g_touch_lock);
    release_touch_fd_locked(fd);
    is_gpio_fd[fd] = gpio;
    pthread_mutex_unlock(&g_touch_lock);
}

int open(const char *pathname, int flags, ...)
{
    mode_t mode = 0;
    va_list ap;
    if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) {
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    if (pathname && strcmp(pathname, "/dev/mem") == 0) {
        errno = EACCES;
        return -1;
    }
    if (is_tsc_path(pathname))
        return tsc_open_impl(0, flags);
    if (is_ak_path(pathname))
        return tsc_open_impl(1, flags);
    int fd = real_openat(AT_FDCWD, pathname, flags, mode);
    track_regular_fd(fd, pathname);
    return fd;
}

int open64(const char *pathname, int flags, ...)
{
    mode_t mode = 0;
    va_list ap;
    if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) {
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    if (pathname && strcmp(pathname, "/dev/mem") == 0) {
        errno = EACCES;
        return -1;
    }
    if (is_tsc_path(pathname))
        return tsc_open_impl(0, flags);
    if (is_ak_path(pathname))
        return tsc_open_impl(1, flags);
    int fd = real_openat(AT_FDCWD, pathname, flags | O_LARGEFILE, mode);
    track_regular_fd(fd, pathname);
    return fd;
}

int openat(int dirfd, const char *pathname, int flags, ...)
{
    mode_t mode = 0;
    va_list ap;
    if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) {
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    if (pathname && strcmp(pathname, "/dev/mem") == 0) {
        errno = EACCES;
        return -1;
    }
    if (is_tsc_path(pathname))
        return tsc_open_impl(0, flags);
    if (is_ak_path(pathname))
        return tsc_open_impl(1, flags);
    int fd = real_openat(dirfd, pathname, flags, mode);
    track_regular_fd(fd, pathname);
    return fd;
}

int openat64(int dirfd, const char *pathname, int flags, ...)
{
    mode_t mode = 0;
    va_list ap;
    if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) {
        va_start(ap, flags);
        mode = va_arg(ap, mode_t);
        va_end(ap);
    }
    if (pathname && strcmp(pathname, "/dev/mem") == 0) {
        errno = EACCES;
        return -1;
    }
    if (is_tsc_path(pathname))
        return tsc_open_impl(0, flags);
    if (is_ak_path(pathname))
        return tsc_open_impl(1, flags);
    int fd = real_openat(dirfd, pathname, flags | O_LARGEFILE, mode);
    track_regular_fd(fd, pathname);
    return fd;
}

ssize_t read(int fd, void *buf, size_t count)
{
    if (fd >= 0 && fd < MAX_TRACK_FDS && is_gpio_fd[fd] && count >= 1) {
        memset(buf, 0, 1);
        return 1;
    }
    int is_touch = (fd >= 0 && fd < MAX_TRACK_FDS && fake_touch_fd[fd]);
    /* Match real tsc2007/ak4187 char device semantics: deliver one 6-byte ts_data frame per read(). */
    size_t req = (is_touch && count > 6) ? 6 : count;
    ssize_t r = real_read(fd, buf, req);
    if (g_touch_verbose && is_touch) {
        static int diag_reads = 0;
        if (diag_reads < 16) {
            int saved_errno = errno;
            diag_reads++;
            if (r >= 6 && buf) {
                const unsigned char *b = (const unsigned char *)buf;
                int tx = (int)b[2] | ((int)b[3] << 8);
                int ty = (int)b[4] | ((int)b[5] << 8);
                tlog("touch: rbp_read fd=%d req=%u got=%d flag=%u x=%d y=%d\n",
                     fd, (unsigned)count, (int)r, (unsigned)b[0], tx, ty);
            } else {
                tlog("touch: rbp_read fd=%d req=%u got=%d errno=%d\n",
                     fd, (unsigned)count, (int)r, saved_errno);
            }
            errno = saved_errno;
        }
    }
    return r;
}

int dup(int oldfd)
{
    int n = (int)syscall(SYS_dup, oldfd);
    if (n >= 0) {
        pthread_mutex_lock(&g_touch_lock);
        copy_tracked_fd_locked(oldfd, n);
        pthread_mutex_unlock(&g_touch_lock);
    }
    return n;
}

int dup2(int oldfd, int newfd)
{
    int n = (int)syscall(SYS_dup2, oldfd, newfd);
    if (n >= 0) {
        pthread_mutex_lock(&g_touch_lock);
        copy_tracked_fd_locked(oldfd, n);
        pthread_mutex_unlock(&g_touch_lock);
    }
    return n;
}

#ifdef SYS_dup3
int dup3(int oldfd, int newfd, int flags)
{
    int n = (int)syscall(SYS_dup3, oldfd, newfd, flags);
    if (n >= 0) {
        pthread_mutex_lock(&g_touch_lock);
        copy_tracked_fd_locked(oldfd, n);
        pthread_mutex_unlock(&g_touch_lock);
    }
    return n;
}
#endif

int close(int fd)
{
    if (fd >= 0 && fd < MAX_TRACK_FDS) {
        pthread_mutex_lock(&g_touch_lock);
        is_gpio_fd[fd] = 0;
        release_touch_fd_locked(fd);
        pthread_mutex_unlock(&g_touch_lock);
    }
    return real_close(fd);
}

int poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    if (fds && nfds == 1 && fds[0].fd >= 0 && fds[0].fd < MAX_TRACK_FDS && is_gpio_fd[fds[0].fd]) {
        /* GpioManager is polling /dev/gpiodrv for hardware interrupts that never occur.
         * Without this, polling on a regular file stub spins at 100% CPU under SCHED_FIFO RT priority 98. */
        if (timeout < 0) {
            sleep(3600);
            return 0;
        } else if (timeout > 0) {
            usleep((useconds_t)timeout * 1000);
            return 0;
        } else {
            return 0;
        }
    }
    return real_poll(fds, nfds, timeout);
}

int ioctl(int fd, unsigned long request, ...)
{
    void *arg;
    va_list ap;
    va_start(ap, request);
    arg = va_arg(ap, void *);
    va_end(ap);

    /* tsc2007 (0x6b) & ak4187 (0x6a) emulated ioctls */
    switch (request) {
    case 0x80046b00:            /* _IOR(0x6b,0,4): read max X */
    case 0x80046a00: {          /* _IOR(0x6a,0,4): read max X */
        unsigned int *p = (unsigned int *)arg;
        pthread_mutex_lock(&g_touch_lock);
        if (p) *p = g_tsc_reg0;
        pthread_mutex_unlock(&g_touch_lock);
        return 0;
    }
    case 0x40046b00:            /* _IOW(0x6b,0,4): write max X */
    case 0x40046a00: {          /* _IOW(0x6a,0,4): write max X */
        if (arg) {
            unsigned int v = *(const unsigned int *)arg;
            pthread_mutex_lock(&g_touch_lock);
            g_tsc_reg0 = v;
            pthread_mutex_unlock(&g_touch_lock);
            if (g_touch_verbose)
                tlog("touch: rbp_ioctl write reg0=%u (req=0x%lx)\n", v, request);
        }
        return 0;
    }
    case 0x80026b01:            /* _IOR(0x6b,1,2): read max Y */
    case 0x80026a01: {          /* _IOR(0x6a,1,2): read max Y */
        unsigned short *p = (unsigned short *)arg;
        pthread_mutex_lock(&g_touch_lock);
        if (p) *p = g_tsc_reg1;
        pthread_mutex_unlock(&g_touch_lock);
        return 0;
    }
    case 0x40026b01:            /* _IOW(0x6b,1,2): write max Y */
    case 0x40026a01: {          /* _IOW(0x6a,1,2): write max Y */
        if (arg) {
            unsigned short v = *(const unsigned short *)arg;
            pthread_mutex_lock(&g_touch_lock);
            g_tsc_reg1 = v;
            pthread_mutex_unlock(&g_touch_lock);
            if (g_touch_verbose)
                tlog("touch: rbp_ioctl write reg1=%u (req=0x%lx)\n", (unsigned)v, request);
        }
        return 0;
    }
    default:
        break;
    }

    if (fd >= 0 && fd < MAX_TRACK_FDS && fake_touch_fd[fd]) {
        if (g_touch_verbose) {
            static int diag_ioctls = 0;
            if (diag_ioctls < 8) {
                diag_ioctls++;
                tlog("touch: rbp_ioctl fd=%d req=0x%lx\n", fd, request);
            }
        }
        unsigned long type = (request >> 8) & 0xff;
        if (type == 0x6a || type == 0x6b)
            return 0;
    }

    /* Fast-path non-framebuffer ioctls without locks */
    if ((request & 0xffff) < 0x4600 || (request & 0xffff) > 0x4620) {
        return real_ioctl(fd, request, arg);
    }

    init_model_fb_geom();

    /* Framebuffer ioctls */
    switch (request) {
    case FBIOGET_VSCREENINFO: {
        struct fb_var_screeninfo *v = arg;
        int res = real_ioctl(fd, request, v);
        if (res == 0 && v) {
            if (v->xres && v->yres) {
                g_phys_w = (int)v->xres;
                g_phys_h = (int)v->yres;
            }
            v->xres = (unsigned int)g_log_w; v->yres = (unsigned int)g_log_h;
            v->xres_virtual = (unsigned int)g_log_w; v->yres_virtual = (unsigned int)g_log_h;
            v->bits_per_pixel = 16;
            v->grayscale = 0; v->nonstd = 0;
            v->red.offset = 11; v->red.length = 5; v->red.msb_right = 0;
            v->green.offset = 5; v->green.length = 6; v->green.msb_right = 0;
            v->blue.offset = 0; v->blue.length = 5; v->blue.msb_right = 0;
            v->transp.offset = 0; v->transp.length = 0; v->transp.msb_right = 0;
            v->rotate = 0;
        }
        return res;
    }
    case FBIOGET_FSCREENINFO: {
        struct fb_fix_screeninfo *f = arg;
        int res = real_ioctl(fd, request, f);
        if (res == 0 && f)
            f->line_length = (unsigned int)(g_log_w * 2);
        return res;
    }
    case FBIOPUT_VSCREENINFO:
        return 0;
    case FBIOPAN_DISPLAY: {
        static unsigned long long last_pan_ns;
        unsigned long long now_ns = db_monotonic_ns();
        if (last_pan_ns > 0 && now_ns > last_pan_ns) {
            unsigned long long elapsed_ns = now_ns - last_pan_ns;
            if (elapsed_ns < 16666666ULL)
                db_sleep_ns((long)(16666666ULL - elapsed_ns));
        }
        last_pan_ns = db_monotonic_ns();
        return real_ioctl(fd, request, arg);
    }
    default:
        return real_ioctl(fd, request, arg);
    }
}
