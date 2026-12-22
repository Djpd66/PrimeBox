/*
 * powerbtn.c — Lightweight static ARM32 daemon for Denon Prime 4 (JC11) & Prime GO (JP11).
 *
 * Monitors the hardware KEY_POWER (116) gpio-keys evdev node while DualBoot
 * Engine Prime4 (rbp) is running (engine.service stopped, so nobody handles
 * short power-button presses). On KEY_POWER press it executes a clean shutdown
 * script (stops rbp/edb_streamd/usb-watch, notifies umount, syncs, unmounts all
 * external media, and powers off cleanly via systemctl poweroff / poweroff).
 *
 * Build (no sysroot required):
 *   arm-linux-gnueabi-gcc -O2 -march=armv5t -mfloat-abi=soft -static -o powerbtn powerbtn.c
 *
 * Usage:
 *   powerbtn [shutdown_cmd]
 *   powerbtn --check   (print discovered KEY_POWER evdev node and exit)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define EV_KEY     0x01
#define KEY_POWER  116

#define MY_EVIOCGNAME(len)    _IOC(_IOC_READ, 'E', 0x06, (len))
#define MY_EVIOCGBIT(ev, len) _IOC(_IOC_READ, 'E', 0x20 + (ev), (len))
#define TEST_BIT(arr, bit)    (((arr)[(bit) / 8] >> ((bit) % 8)) & 1)

struct raw_input_event {
    uint32_t sec;
    uint32_t usec;
    uint16_t type;
    uint16_t code;
    int32_t  value;
};

static volatile sig_atomic_t g_stop = 0;

static void on_sig(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void plog(const char *msg)
{
    int fd = open("/data/powerbtn.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0)
        return;
    time_t now = time(NULL);
    struct tm *tm = localtime(&now);
    char line[384];
    int n;
    if (tm) {
        n = snprintf(line, sizeof(line), "[%04d-%02d-%02d %02d:%02d:%02d] %s\n",
                     tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                     tm->tm_hour, tm->tm_min, tm->tm_sec, msg);
    } else {
        n = snprintf(line, sizeof(line), "%s\n", msg);
    }
    if (n > 0) {
        if (n >= (int)sizeof(line))
            n = (int)sizeof(line) - 1;
        ssize_t w = write(fd, line, (size_t)n);
        (void)w;
    }
    close(fd);
}

static int find_power_evdev(char *path_out, size_t path_sz, char *name_out, size_t name_sz)
{
    const char *env_dev = getenv("POWERBTN_DEV");
    if (env_dev && *env_dev) {
        int fd = open(env_dev, O_RDONLY);
        if (fd >= 0) {
            snprintf(path_out, path_sz, "%s", env_dev);
            if (name_out && name_sz > 0) {
                name_out[0] = '\0';
                (void)ioctl(fd, MY_EVIOCGNAME(name_sz - 1), name_out);
            }
            return fd;
        }
    }

    int best_fd = -1;
    int best_score = -1;
    char best_path[64] = "";
    char best_name[128] = "";

    for (int i = 0; i < 32; i++) {
        char cand[64];
        snprintf(cand, sizeof(cand), "/dev/input/event%d", i);
        int fd = open(cand, O_RDONLY);
        if (fd < 0)
            continue;

        uint8_t evbits[8];
        uint8_t keybits[96];
        char name[128];
        memset(evbits, 0, sizeof(evbits));
        memset(keybits, 0, sizeof(keybits));
        memset(name, 0, sizeof(name));

        if (ioctl(fd, MY_EVIOCGBIT(0, sizeof(evbits)), evbits) < 0 ||
            !TEST_BIT(evbits, EV_KEY)) {
            close(fd);
            continue;
        }
        if (ioctl(fd, MY_EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) < 0 ||
            !TEST_BIT(keybits, KEY_POWER)) {
            close(fd);
            continue;
        }

        (void)ioctl(fd, MY_EVIOCGNAME(sizeof(name) - 1), name);
        int score = 10;
        if (strcasestr(name, "gpio-keys") != NULL)
            score += 50;
        else if (strcasestr(name, "power") != NULL || strcasestr(name, "pwr") != NULL)
            score += 30;

        if (score > best_score) {
            if (best_fd >= 0)
                close(best_fd);
            best_fd = fd;
            best_score = score;
            snprintf(best_path, sizeof(best_path), "%s", cand);
            snprintf(best_name, sizeof(best_name), "%s", name);
        } else {
            close(fd);
        }
    }

    if (best_fd >= 0) {
        snprintf(path_out, path_sz, "%s", best_path);
        if (name_out && name_sz > 0)
            snprintf(name_out, name_sz, "%s", best_name);
    }
    return best_fd;
}

static void run_clean_poweroff(const char *hook_cmd)
{
    plog("KEY_POWER pressed — starting clean shutdown");

    if (hook_cmd && *hook_cmd) {
        pid_t pid = fork();
        if (pid == 0) {
            execl("/bin/sh", "sh", "-c", hook_cmd, (char *)NULL);
            _exit(127);
        } else if (pid > 0) {
            int st = 0;
            for (int i = 0; i < 60; i++) { /* up to 6s */
                if (waitpid(pid, &st, WNOHANG) == pid)
                    break;
                usleep(100000);
            }
        }
    } else {
        /* Default safe teardown sequence */
        int rc = system(
            "if [ -x /data/enginex/rkb/stop.sh ]; then /bin/sh /data/enginex/rkb/stop.sh >/dev/null 2>&1 || true; fi; "
            "sync; "
            "for m in /data/rbx3-run/media/usb1/* /data/rbx3-run/media/usb2/* /data/xz-run/media/usb1/* /data/xz-run/media/usb2/* /media/usb1/* /media/usb2/*; do "
            "  mountpoint -q \"$m\" 2>/dev/null && umount \"$m\" 2>/dev/null || umount -l \"$m\" 2>/dev/null || true; "
            "done; "
            "sync"
        );
        (void)rc;
    }

    plog("Calling systemctl poweroff (fallback: poweroff)");
    sync();
    int rc = system("systemctl poweroff 2>/dev/null || /sbin/poweroff 2>/dev/null || poweroff 2>/dev/null");
    (void)rc;
}

int main(int argc, char **argv)
{
    int check_only = 0;
    const char *hook_cmd = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--check") == 0)
            check_only = 1;
        else if (!hook_cmd)
            hook_cmd = argv[i];
    }

    char path[64] = "";
    char name[128] = "";
    int fd = find_power_evdev(path, sizeof(path), name, sizeof(name));
    if (check_only) {
        if (fd >= 0) {
            printf("powerbtn: found %s (%s)\n", path, name[0] ? name : "unknown");
            close(fd);
            return 0;
        }
        fprintf(stderr, "powerbtn: no KEY_POWER evdev device found\n");
        return 1;
    }

    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);

    while (!g_stop) {
        if (fd < 0) {
            fd = find_power_evdev(path, sizeof(path), name, sizeof(name));
            if (fd < 0) {
                sleep(2);
                continue;
            }
        }

        char msg[224];
        snprintf(msg, sizeof(msg), "watching %s (%s) for KEY_POWER(%d)",
                 path, name[0] ? name : "unknown", KEY_POWER);
        plog(msg);

        struct raw_input_event ev;
        while (!g_stop) {
            ssize_t n = read(fd, &ev, sizeof(ev));
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                break;
            }
            if (n != (ssize_t)sizeof(ev))
                continue;

            if (ev.type == EV_KEY && ev.code == KEY_POWER && ev.value == 1) {
                close(fd);
                fd = -1;
                run_clean_poweroff(hook_cmd);
                /* Give systemd/kernel time to cut power; if still alive, wait before re-arming */
                sleep(15);
                break;
            }
        }

        if (fd >= 0) {
            close(fd);
            fd = -1;
        }
        if (!g_stop)
            sleep(1);
    }

    plog("powerbtn exiting");
    return 0;
}
