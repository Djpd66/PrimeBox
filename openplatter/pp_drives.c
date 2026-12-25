/*
 * pp_drives.c — Multi-drive discovery & safe mounting for OpenPlatter.
 *
 * Prime 4 Gen 1 (JC11) supports Internal 2.5" SATA SSD/HDD + SD card + multiple
 * USB sticks simultaneously — NO 2-slot limit! Internal SATA drives are ALWAYS
 * locked (cannot be unmounted by user tap or command).
 *
 * Engine DJ ("Engine Library/") and Rekordbox ("PIONEER/") directories are
 * strictly READ-ONLY in code (never modified). OpenPlatter stores its own
 * analysis cache and play history strictly inside "<mount>/openplatter/".
 */
#define _GNU_SOURCE
#include "pp_drives.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <ctype.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/mount.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <fcntl.h>

#define PP_MNT_BASE "/tmp/openplatter-mnt"
#define PP_SFTP_MNT "/tmp/openplatter-mnt/sftp_remote"

static uint64_t drv_now_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)(tv.tv_usec / 1000ULL);
}

static int file_exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static int dir_exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static void read_small_str(const char *path, char *out, size_t cap) {
    out[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (fgets(out, (int)cap, f)) {
        size_t n = strlen(out);
        while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' '))
            out[--n] = '\0';
    }
    fclose(f);
}

const char *pp_drive_kind_label(uint8_t kind) {
    switch (kind) {
        case PP_DRV_INTERNAL_SATA: return "SATA INT";
        case PP_DRV_SD:            return "SD CARD";
        case PP_DRV_USB:           return "USB";
        case PP_DRV_SFTP:          return "SFTP";
        default:                   return "MEDIA";
    }
}

static void pp_set_toast_drv(pp_app *app, const char *msg) {
    snprintf(app->toast, sizeof(app->toast), "%s", msg ? msg : "");
    app->toast_until_ms = drv_now_ms() + 2600ULL;
}

static int is_system_mountpoint(const char *mp) {
    if (!mp || !mp[0]) return 0;
    if (strcmp(mp, "/") == 0) return 1;
    if (strcmp(mp, "/data") == 0) return 1;
    if (strcmp(mp, "/boot") == 0) return 1;
    if (strcmp(mp, "/usr") == 0) return 1;
    if (strcmp(mp, "/var") == 0) return 1;
    if (strcmp(mp, "/home") == 0) return 1;
    if (strncmp(mp, "/boot/", 6) == 0) return 1;
    return 0;
}

static void probe_libraries(pp_drive *d) {
    d->has_rb_old = 0;
    d->has_rb_new = 0;
    d->has_rb_new_enc = 0;
    d->has_engine_dj = 0;
    if (!d->mounted || !d->mount_path[0]) return;

    char p[PP_PATH_MAX + 96];
    snprintf(p, sizeof(p), "%s/PIONEER/rekordbox/export.pdb", d->mount_path);
    if (file_exists(p)) d->has_rb_old = 1;
    else {
        snprintf(p, sizeof(p), "%s/pioneer/rekordbox/export.pdb", d->mount_path);
        if (file_exists(p)) d->has_rb_old = 1;
    }

    snprintf(p, sizeof(p), "%s/PIONEER/rekordbox/exportLibrary.db", d->mount_path);
    if (file_exists(p)) {
        d->has_rb_new = 1;
        /* Quick SQLite header check: unencrypted DB starts with "SQLite format 3\0" */
        FILE *f = fopen(p, "rb");
        if (f) {
            char hdr[16] = {0};
            if (fread(hdr, 1, 16, f) == 16 && memcmp(hdr, "SQLite format 3", 15) != 0)
                d->has_rb_new_enc = 1;
            fclose(f);
        }
    }

    snprintf(p, sizeof(p), "%s/Engine Library/Database2/m.db", d->mount_path);
    if (file_exists(p)) d->has_engine_dj = 1;
    else {
        snprintf(p, sizeof(p), "%s/Engine Library/m.db", d->mount_path);
        if (file_exists(p)) d->has_engine_dj = 1;
    }

    d->has_serato = 0;
    snprintf(p, sizeof(p), "%s/_Serato_/Subcrates", d->mount_path);
    struct stat sst;
    if (stat(p, &sst) == 0 && S_ISDIR(sst.st_mode)) d->has_serato = 1;
    else {
        snprintf(p, sizeof(p), "%s/_Serato_Backup/Subcrates", d->mount_path);
        if (stat(p, &sst) == 0 && S_ISDIR(sst.st_mode)) d->has_serato = 1;
    }

    d->has_vdj = 0;
    snprintf(p, sizeof(p), "%s/VirtualDJ/database.xml", d->mount_path);
    if (file_exists(p)) d->has_vdj = 1;
    else {
        snprintf(p, sizeof(p), "%s/VirtualDJ Local Database/database.xml", d->mount_path);
        if (file_exists(p)) d->has_vdj = 1;
    }

    pp_drives_probe_openplatter(d);
}

void pp_drives_probe_openplatter(pp_drive *d) {
    if (!d) return;
    d->op_writable = 0;
    d->has_op_cache = 0;
    d->has_op_history = 0;
    d->op_cache_files = 0;
    if (!d->mounted || !d->mount_path[0]) return;

    char op[PP_PATH_MAX + 64];
    snprintf(op, sizeof(op), "%s/openplatter", d->mount_path);

    /* Never write to a remote SFTP mount unless user explicitly enabled RW */
    if (d->kind != PP_DRV_SFTP || strcasecmp(d->fs_type, "sshfs-rw") == 0) {
        if (dir_exists(op)) {
            if (access(op, W_OK | X_OK) == 0) d->op_writable = 1;
        } else if (access(d->mount_path, W_OK | X_OK) == 0) {
            d->op_writable = 1;
        }
    }

    char cdir[PP_PATH_MAX + 80];
    snprintf(cdir, sizeof(cdir), "%s/cache", op);
    DIR *dir = opendir(cdir);
    if (dir) {
        d->has_op_cache = 1;
        struct dirent *de;
        while ((de = readdir(dir)) != NULL) {
            const char *dot = strrchr(de->d_name, '.');
            if (dot && strcmp(dot, ".ppan") == 0) d->op_cache_files++;
        }
        closedir(dir);
    }

    char hfile[PP_PATH_MAX + 96];
    snprintf(hfile, sizeof(hfile), "%s/history/history.txt", op);
    if (file_exists(hfile)) d->has_op_history = 1;
}

int pp_drives_find_for_path(const pp_app *app, const char *path) {
    if (!app || !path || !path[0]) return -1;
    int best = -1;
    size_t best_len = 0;
    for (int i = 0; i < app->drive_count; i++) {
        const pp_drive *d = &app->drives[i];
        if (!d->mounted || !d->mount_path[0]) continue;
        size_t ml = strlen(d->mount_path);
        while (ml > 1 && d->mount_path[ml - 1] == '/') ml--;
        if (strncmp(path, d->mount_path, ml) == 0 &&
            (path[ml] == '/' || path[ml] == '\0')) {
            if (ml > best_len) {
                best_len = ml;
                best = i;
            }
        }
    }
    return best;
}

int pp_drives_pick_writable(const pp_app *app) {
    if (!app) return -1;
    /* Prefer mounted writable Internal SATA, then SD, then USB, then writable SFTP */
    int best = -1;
    int best_prio = 99;
    for (int i = 0; i < app->drive_count; i++) {
        const pp_drive *d = &app->drives[i];
        if (!d->mounted || !d->mount_path[0] || !d->op_writable) continue;
        if (d->kind == PP_DRV_SFTP && !app->settings.sftp_rw) continue;
        int prio = 4;
        if (d->kind == PP_DRV_INTERNAL_SATA) prio = 0;
        else if (d->kind == PP_DRV_SD) prio = 1;
        else if (d->kind == PP_DRV_USB) prio = 2;
        else if (d->kind == PP_DRV_SFTP) prio = 3;
        if (prio < best_prio) { best_prio = prio; best = i; }
    }
    return best;
}

int pp_drives_ensure_openplatter(pp_app *app, int idx, const char *subdir, char *out_dir, size_t cap) {
    if (!app || idx < 0 || idx >= app->drive_count || !out_dir || cap == 0) return -1;
    out_dir[0] = '\0';
    pp_drive *d = &app->drives[idx];
    if (!d->mounted || !d->mount_path[0]) return -1;
    if (d->kind == PP_DRV_SFTP && !app->settings.sftp_rw) return -1;
    if (!d->op_writable) return -1;

    /* Strict subdir allowlist (no traversal, never Engine Library or PIONEER) */
    if (subdir && subdir[0]) {
        if (strcmp(subdir, "cache") != 0 &&
            strcmp(subdir, "history") != 0 &&
            strcmp(subdir, "exports") != 0 &&
            strcmp(subdir, "playlists") != 0)
            return -1;
    }

    char op[PP_PATH_MAX + 64];
    int n = snprintf(op, sizeof(op), "%s/openplatter", d->mount_path);
    if (n <= 0 || n >= (int)sizeof(op)) return -1;
    if (mkdir(op, 0755) != 0 && errno != EEXIST) {
        d->op_writable = 0;
        return -1;
    }
    if (subdir && subdir[0]) {
        int m = snprintf(out_dir, cap, "%s/%s", op, subdir);
        if (m <= 0 || m >= (int)cap) return -1;
        if (mkdir(out_dir, 0755) != 0 && errno != EEXIST) {
            d->op_writable = 0;
            out_dir[0] = '\0';
            return -1;
        }
        if (strcmp(subdir, "cache") == 0) d->has_op_cache = 1;
        if (strcmp(subdir, "history") == 0) d->has_op_history = 1;
    } else {
        snprintf(out_dir, cap, "%s", op);
    }
    return 0;
}

static void probe_space(pp_drive *d) {
    if (!d->mounted || !d->mount_path[0]) return;
    struct statvfs st;
    if (statvfs(d->mount_path, &st) == 0 && st.f_blocks > 0) {
        uint64_t bsz = st.f_frsize ? st.f_frsize : st.f_bsize;
        d->total_mb = ((uint64_t)st.f_blocks * bsz) / (1024ULL * 1024ULL);
        d->free_mb  = ((uint64_t)st.f_bavail * bsz) / (1024ULL * 1024ULL);
    }
}

static int find_mount_for_dev(const char *devnode, char *mp_out, size_t mp_cap,
                              char *fs_out, size_t fs_cap) {
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return 0;
    char dev[128], mp[PP_PATH_MAX], fs[64], rest[256];
    int found = 0;
    while (fscanf(f, "%127s %511s %63s %255[^\n]", dev, mp, fs, rest) >= 3) {
        if (strcmp(dev, devnode) == 0) {
            /* Decode \040 spaces from /proc/mounts */
            size_t j = 0;
            for (size_t i = 0; mp[i] && j + 1 < mp_cap; i++) {
                if (mp[i] == '\\' && mp[i+1] == '0' && mp[i+2] == '4' && mp[i+3] == '0') {
                    mp_out[j++] = ' ';
                    i += 3;
                } else {
                    mp_out[j++] = mp[i];
                }
            }
            mp_out[j] = '\0';
            snprintf(fs_out, fs_cap, "%s", fs);
            found = 1;
            break;
        }
    }
    fclose(f);
    return found;
}

static uint8_t classify_block_device(const char *base_disk, const char *mp) {
    char sp[256], buf[256];

    if (strncmp(base_disk, "mmcblk", 6) == 0) {
        snprintf(sp, sizeof(sp), "/sys/block/%s/device/type", base_disk);
        read_small_str(sp, buf, sizeof(buf));
        if (strcmp(buf, "SD") == 0 || strcmp(buf, "SDHC") == 0 || strcmp(buf, "SDXC") == 0)
            return PP_DRV_SD;
        return PP_DRV_UNKNOWN; /* internal eMMC — skip */
    }

    if (strncmp(base_disk, "sd", 2) != 0)
        return PP_DRV_UNKNOWN;

    /* Check if removable (USB sticks report 1; internal SATA HDD/SSD reports 0) */
    snprintf(sp, sizeof(sp), "/sys/block/%s/removable", base_disk);
    read_small_str(sp, buf, sizeof(buf));
    int removable = (buf[0] == '1');

    char linkbuf[512] = {0};
    snprintf(sp, sizeof(sp), "/sys/block/%s", base_disk);
    ssize_t ln = readlink(sp, linkbuf, sizeof(linkbuf) - 1);
    if (ln > 0) {
        linkbuf[ln] = '\0';
        /* Prime 4 internal 2.5" SATA bay sits on AHCI / SATA / platform host or non-removable non-USB */
        if (strstr(linkbuf, "sata") || strstr(linkbuf, "ahci") ||
            strstr(linkbuf, "ata") || strstr(linkbuf, "pci") ||
            (!removable && !strstr(linkbuf, "usb"))) {
            return PP_DRV_INTERNAL_SATA;
        }
        /* Prime 4 internal SATA via USB-SATA bridge (common on JC11): detect by model/mountpoint or non-removable */
        if (!removable) return PP_DRV_INTERNAL_SATA;
    }

    if (mp && (strcasestr(mp, "sata") || strcasestr(mp, "internal") || strcasestr(mp, "hdd")))
        return PP_DRV_INTERNAL_SATA;

    /* Check sysfs model string for "SATA" / "SSD" / "Prime" internal bay */
    snprintf(sp, sizeof(sp), "/sys/block/%s/device/model", base_disk);
    read_small_str(sp, buf, sizeof(buf));
    if (!removable && buf[0]) return PP_DRV_INTERNAL_SATA;

    return PP_DRV_USB;
}

static int has_partition_children(const char *disk) {
    char p[128];
    snprintf(p, sizeof(p), "/sys/block/%s", disk);
    DIR *dir = opendir(p);
    if (!dir) return 0;
    struct dirent *de;
    size_t dlen = strlen(disk);
    int found = 0;
    while ((de = readdir(dir)) != NULL) {
        if (strncmp(de->d_name, disk, dlen) == 0 &&
            (isdigit((unsigned char)de->d_name[dlen]) ||
             (de->d_name[dlen] == 'p' && isdigit((unsigned char)de->d_name[dlen + 1])))) {
            found = 1;
            break;
        }
    }
    closedir(dir);
    return found;
}

static int is_system_disk(const char *disk) {
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) return 0;
    char dev[128], mp[PP_PATH_MAX], rest[256];
    size_t dlen = strlen(disk);
    char prefix[80];
    snprintf(prefix, sizeof(prefix), "/dev/%s", disk);
    int sys = 0;
    while (fscanf(f, "%127s %511s %255[^\n]", dev, mp, rest) >= 2) {
        if (is_system_mountpoint(mp) && strncmp(dev, prefix, dlen + 5) == 0) {
            char next = dev[dlen + 5];
            if (next == '\0' || isdigit((unsigned char)next) || next == 'p') {
                sys = 1;
                break;
            }
        }
    }
    fclose(f);
    return sys;
}

static void add_drive_entry(pp_app *app, const char *devname, const char *devnode,
                            uint8_t kind, const char *label, const char *mp,
                            const char *fs, int mounted) {
    if (app->drive_count >= PP_MAX_DRIVES) return;
    /* Deduplicate by mount_path or dev_node */
    for (int i = 0; i < app->drive_count; i++) {
        if (devnode[0] && strcmp(app->drives[i].dev_node, devnode) == 0) return;
        if (mp[0] && strcmp(app->drives[i].mount_path, mp) == 0) return;
    }

    pp_drive *d = &app->drives[app->drive_count++];
    memset(d, 0, sizeof(*d));
    snprintf(d->dev_name, sizeof(d->dev_name), "%s", devname);
    snprintf(d->dev_node, sizeof(d->dev_node), "%s", devnode);
    d->kind = kind;
    /* ABSOLUTE SAFETY RULE: Internal Prime 4 SATA SSD/HDD is ALWAYS locked! */
    d->locked = (kind == PP_DRV_INTERNAL_SATA) ? 1 : 0;
    d->mounted = (uint8_t)(mounted ? 1 : 0);
    if (mp && mp[0]) snprintf(d->mount_path, sizeof(d->mount_path), "%s", mp);
    if (fs && fs[0]) snprintf(d->fs_type, sizeof(d->fs_type), "%s", fs);

    if (label && label[0]) {
        snprintf(d->label, sizeof(d->label), "%s", label);
    } else if (kind == PP_DRV_INTERNAL_SATA) {
        snprintf(d->label, sizeof(d->label), "INTERNAL SATA");
    } else if (kind == PP_DRV_SD) {
        snprintf(d->label, sizeof(d->label), "SD CARD (%s)", devname);
    } else {
        snprintf(d->label, sizeof(d->label), "USB %s", devname);
    }

    if (d->mounted) {
        probe_space(d);
        probe_libraries(d);
    }
}

static void add_block_part(pp_app *app, const char *base_disk, const char *part_name) {
    char devnode[64], mp[PP_PATH_MAX] = {0}, fs[24] = {0};
    snprintf(devnode, sizeof(devnode), "/dev/%s", part_name);
    int mounted = find_mount_for_dev(devnode, mp, sizeof(mp), fs, sizeof(fs));
    if (mounted && is_system_mountpoint(mp)) return;

    uint8_t kind = classify_block_device(base_disk, mp);
    if (kind == PP_DRV_UNKNOWN) return;

    /* Friendly label from sysfs model or mount basename */
    char lbl[48] = {0};
    if (mounted && mp[0]) {
        const char *slash = strrchr(mp, '/');
        if (slash && slash[1]) snprintf(lbl, sizeof(lbl), "%s", slash + 1);
    }
    if (!lbl[0]) {
        char sp[256], model[48] = {0};
        snprintf(sp, sizeof(sp), "/sys/block/%s/device/model", base_disk);
        read_small_str(sp, model, sizeof(model));
        if (kind == PP_DRV_INTERNAL_SATA)
            snprintf(lbl, sizeof(lbl), "%s", model[0] ? model : "INTERNAL SATA");
        else if (kind == PP_DRV_SD)
            snprintf(lbl, sizeof(lbl), "SD %s", part_name);
        else
            snprintf(lbl, sizeof(lbl), "%s", model[0] ? model : part_name);
    }

    /* Check total size from sysfs when not mounted */
    add_drive_entry(app, part_name, devnode, kind, lbl, mp, fs, mounted);
    pp_drive *d = &app->drives[app->drive_count - 1];
    if (!d->mounted && d->total_mb == 0) {
        char sp[256], szs[64] = {0};
        snprintf(sp, sizeof(sp), "/sys/block/%s/%s/size", base_disk, part_name);
        read_small_str(sp, szs, sizeof(szs));
        if (!szs[0]) {
            snprintf(sp, sizeof(sp), "/sys/block/%s/size", base_disk);
            read_small_str(sp, szs, sizeof(szs));
        }
        unsigned long long sectors = strtoull(szs, NULL, 10);
        if (sectors > 0) d->total_mb = (uint64_t)(sectors / 2048ULL);
    }
}

void pp_drives_init(pp_app *app) {
    mkdir(PP_MNT_BASE, 0755);
    pp_drives_scan(app);
}

void pp_drives_scan(pp_app *app) {
    pthread_mutex_lock(&app->drives_lock);
    app->drive_count = 0;

    /* 1. Optional test/custom media root (e.g. --media-root=/tmp/test_drives) */
    if (app->media_root[0] && dir_exists(app->media_root)) {
        DIR *dir = opendir(app->media_root);
        if (dir) {
            struct dirent *de;
            while ((de = readdir(dir)) != NULL && app->drive_count < PP_MAX_DRIVES) {
                if (de->d_name[0] == '.') continue;
                char sub[PP_PATH_MAX];
                snprintf(sub, sizeof(sub), "%s/%s", app->media_root, de->d_name);
                if (!dir_exists(sub)) continue;
                uint8_t kind = PP_DRV_USB;
                if (strcasestr(de->d_name, "sata") || strcasestr(de->d_name, "internal"))
                    kind = PP_DRV_INTERNAL_SATA;
                else if (strcasestr(de->d_name, "sd"))
                    kind = PP_DRV_SD;
                char devn[64];
                snprintf(devn, sizeof(devn), "virt:%s", de->d_name);
                add_drive_entry(app, de->d_name, devn, kind, de->d_name, sub, "virt", 1);
            }
            closedir(dir);
        }
        pthread_mutex_unlock(&app->drives_lock);
        return;
    }

    /* 2. Scan all real block devices on Prime 4 (SATA + SD + all USB/hub ports) */
    DIR *bdir = opendir("/sys/block");
    if (bdir) {
        struct dirent *de;
        while ((de = readdir(bdir)) != NULL && app->drive_count < PP_MAX_DRIVES) {
            const char *name = de->d_name;
            if (name[0] == '.') continue;
            if (strncmp(name, "sd", 2) != 0 && strncmp(name, "mmcblk", 6) != 0)
                continue;
            if (is_system_disk(name)) continue;

            if (classify_block_device(name, NULL) == PP_DRV_UNKNOWN) continue;

            if (has_partition_children(name)) {
                char pdir_path[256];
                snprintf(pdir_path, sizeof(pdir_path), "/sys/block/%s", name);
                DIR *pdir = opendir(pdir_path);
                if (pdir) {
                    struct dirent *pde;
                    size_t dlen = strlen(name);
                    while ((pde = readdir(pdir)) != NULL && app->drive_count < PP_MAX_DRIVES) {
                        if (strncmp(pde->d_name, name, dlen) == 0 &&
                            (isdigit((unsigned char)pde->d_name[dlen]) ||
                             (pde->d_name[dlen] == 'p' && isdigit((unsigned char)pde->d_name[dlen + 1])))) {
                            add_block_part(app, name, pde->d_name);
                        }
                    }
                    closedir(pdir);
                }
            } else {
                add_block_part(app, name, name);
            }
        }
        closedir(bdir);
    }

    /* 3. Also pick up any pre-mounted EngineX media directories under /media */
    static const char *const media_roots[] = { "/media", "/tmp/dualboot-extra", PP_MNT_BASE, NULL };
    for (int r = 0; media_roots[r] && app->drive_count < PP_MAX_DRIVES; r++) {
        DIR *mdir = opendir(media_roots[r]);
        if (!mdir) continue;
        struct dirent *de;
        while ((de = readdir(mdir)) != NULL && app->drive_count < PP_MAX_DRIVES) {
            if (de->d_name[0] == '.') continue;
            char sub[PP_PATH_MAX];
            snprintf(sub, sizeof(sub), "%s/%s", media_roots[r], de->d_name);
            if (!dir_exists(sub)) continue;
            /* Check non-empty */
            DIR *chk = opendir(sub);
            int nonempty = 0;
            if (chk) {
                struct dirent *ce;
                while ((ce = readdir(chk)) != NULL) {
                    if (ce->d_name[0] != '.') { nonempty = 1; break; }
                }
                closedir(chk);
            }
            if (!nonempty) continue;
            uint8_t kind = PP_DRV_USB;
            if (strcasestr(de->d_name, "sata") || strcasestr(de->d_name, "internal"))
                kind = PP_DRV_INTERNAL_SATA;
            else if (strcasestr(de->d_name, "sd"))
                kind = PP_DRV_SD;
            add_drive_entry(app, de->d_name, "", kind, de->d_name, sub, "auto", 1);
        }
        closedir(mdir);
    }

    /* Sort: Internal SATA first (locked), then SD, then USB */
    for (int i = 0; i < app->drive_count - 1; i++) {
        for (int j = i + 1; j < app->drive_count; j++) {
            if (app->drives[j].kind < app->drives[i].kind) {
                pp_drive tmp = app->drives[i];
                app->drives[i] = app->drives[j];
                app->drives[j] = tmp;
            }
        }
    }

    pthread_mutex_unlock(&app->drives_lock);
}

int pp_drives_is_locked(const pp_app *app, int idx) {
    if (idx < 0 || idx >= app->drive_count) return 1;
    const pp_drive *d = &app->drives[idx];
    return d->locked || d->kind == PP_DRV_INTERNAL_SATA;
}

int pp_drives_mount(pp_app *app, int idx) {
    pthread_mutex_lock(&app->drives_lock);
    if (idx < 0 || idx >= app->drive_count) {
        pthread_mutex_unlock(&app->drives_lock);
        return -1;
    }
    pp_drive *d = &app->drives[idx];
    if (d->mounted) {
        probe_space(d);
        probe_libraries(d);
        pthread_mutex_unlock(&app->drives_lock);
        return 0;
    }
    if (!d->dev_node[0] || strncmp(d->dev_node, "/dev/", 5) != 0) {
        pthread_mutex_unlock(&app->drives_lock);
        return -1;
    }
    mkdir(PP_MNT_BASE, 0755);
    char mp[PP_PATH_MAX];
    snprintf(mp, sizeof(mp), "%s/%s", PP_MNT_BASE, d->dev_name);
    mkdir(mp, 0755);

    /* Mount RW so OpenPlatter can save ONLY to <mount>/openplatter/{cache,history}.
     * Engine Library/ and PIONEER/ are never opened for writing by OpenPlatter.
     * Falls back cleanly to MS_RDONLY if a card is physically write-protected. */
    static const char *const fss[] = { "exfat", "vfat", "ntfs3", "ntfs", "ext4", "ext3", "hfsplus", NULL };
    int ok = 0, ro_fallback = 0;
    for (int i = 0; fss[i]; i++) {
        unsigned long flags = MS_NOSUID | MS_NODEV | MS_NOATIME;
        if (mount(d->dev_node, mp, fss[i], flags, (strcmp(fss[i], "vfat") == 0) ? "flush" : NULL) == 0) {
            snprintf(d->fs_type, sizeof(d->fs_type), "%s", fss[i]);
            ok = 1;
            break;
        }
    }
    if (!ok) {
        char cmd[512];
        snprintf(cmd, sizeof(cmd), "mount -o rw,nosuid,nodev,noatime '%s' '%s' >/dev/null 2>&1",
                 d->dev_node, mp);
        if (system(cmd) == 0) ok = 1;
    }
    if (!ok) {
        for (int i = 0; fss[i]; i++) {
            unsigned long flags = MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOATIME;
            if (mount(d->dev_node, mp, fss[i], flags, NULL) == 0) {
                snprintf(d->fs_type, sizeof(d->fs_type), "%s", fss[i]);
                ok = 1; ro_fallback = 1;
                break;
            }
        }
    }
    if (!ok) {
        char cmd[512];
        snprintf(cmd, sizeof(cmd), "mount -o ro,nosuid,nodev,noatime '%s' '%s' >/dev/null 2>&1",
                 d->dev_node, mp);
        if (system(cmd) == 0) { ok = 1; ro_fallback = 1; }
    }
    if (ok) {
        d->mounted = 1;
        snprintf(d->mount_path, sizeof(d->mount_path), "%s", mp);
        probe_space(d);
        probe_libraries(d);
        if (ro_fallback) d->op_writable = 0;
        char msg[96];
        snprintf(msg, sizeof(msg), "Mounted %s (%s)", d->label, d->op_writable ? "OP RW" : "RO");
        pp_set_toast_drv(app, msg);
    } else {
        pp_set_toast_drv(app, "Mount failed (check FS/root)");
    }
    pthread_mutex_unlock(&app->drives_lock);
    return ok ? 0 : -1;
}

int pp_drives_unmount(pp_app *app, int idx, int force_confirm) {
    pthread_mutex_lock(&app->drives_lock);
    if (idx < 0 || idx >= app->drive_count) {
        pthread_mutex_unlock(&app->drives_lock);
        return -1;
    }
    pp_drive *d = &app->drives[idx];

    /* HARD SAFETY LOCK: Internal Prime 4 SATA SSD/HDD can NEVER be unmounted! */
    if (d->locked || d->kind == PP_DRV_INTERNAL_SATA) {
        pp_set_toast_drv(app, "INTERNAL SATA LOCKED (cannot unmount)");
        pthread_mutex_unlock(&app->drives_lock);
        return -2;
    }
    if (!d->mounted) {
        pthread_mutex_unlock(&app->drives_lock);
        return 0;
    }

    uint64_t now = drv_now_ms();
    if (!force_confirm && (!d->eject_armed || now > d->eject_arm_ms)) {
        d->eject_armed = 1;
        d->eject_arm_ms = now + 4000ULL;
        char msg[96];
        snprintf(msg, sizeof(msg), "Tap UNMOUNT again to eject %s", d->label);
        pp_set_toast_drv(app, msg);
        pthread_mutex_unlock(&app->drives_lock);
        return 1; /* needs 2nd tap */
    }

    d->eject_armed = 0;
    if (strncmp(d->mount_path, PP_MNT_BASE, strlen(PP_MNT_BASE)) == 0) {
        sync();
        if (umount(d->mount_path) == 0 || umount2(d->mount_path, MNT_DETACH) == 0) {
            d->mounted = 0;
            d->mount_path[0] = '\0';
            d->has_rb_old = d->has_rb_new = d->has_engine_dj = 0;
            char msg[96];
            snprintf(msg, sizeof(msg), "Safe to remove %s", d->label);
            pp_set_toast_drv(app, msg);
            pthread_mutex_unlock(&app->drives_lock);
            return 0;
        }
    }
    pp_set_toast_drv(app, "Drive managed externally or busy");
    pthread_mutex_unlock(&app->drives_lock);
    return -1;
}

void pp_drives_tick(pp_app *app) {
    uint64_t now = drv_now_ms();
    pthread_mutex_lock(&app->drives_lock);
    for (int i = 0; i < app->drive_count; i++) {
        if (app->drives[i].eject_armed && now > app->drives[i].eject_arm_ms)
            app->drives[i].eject_armed = 0;
    }
    pthread_mutex_unlock(&app->drives_lock);
}

/* =========================================================================
 * Secure SFTP Remote Mount (strict allowlist + fork/execvp, zero shell!)
 * Default mode is Read-Only (-o ro). Password passed via stdin pipe only.
 * ========================================================================= */
static int is_safe_host_char(unsigned char c) {
    return isalnum(c) || c == '.' || c == '-' || c == ':';
}

static int is_safe_user_char(unsigned char c) {
    return isalnum(c) || c == '_' || c == '-' || c == '.';
}

static int is_safe_path_char(unsigned char c) {
    return isalnum(c) || c == '/' || c == '_' || c == '-' || c == '.' || c == ' ';
}

int pp_sftp_validate(const char *host, int port, const char *user, const char *remote_path,
                     char *err_out, size_t err_cap) {
    if (!host || !host[0] || strlen(host) >= 90) {
        if (err_out) snprintf(err_out, err_cap, "Invalid SFTP host");
        return -1;
    }
    for (size_t i = 0; host[i]; i++) {
        if (!is_safe_host_char((unsigned char)host[i])) {
            if (err_out) snprintf(err_out, err_cap, "Bad char in SFTP host");
            return -1;
        }
    }
    if (host[0] == '-') {
        if (err_out) snprintf(err_out, err_cap, "Host cannot start with -");
        return -1;
    }
    if (port < 1 || port > 65535) {
        if (err_out) snprintf(err_out, err_cap, "Port must be 1..65535");
        return -1;
    }
    if (!user || !user[0] || strlen(user) >= 60 || user[0] == '-') {
        if (err_out) snprintf(err_out, err_cap, "Invalid SFTP username");
        return -1;
    }
    for (size_t i = 0; user[i]; i++) {
        if (!is_safe_user_char((unsigned char)user[i])) {
            if (err_out) snprintf(err_out, err_cap, "Bad char in SFTP user");
            return -1;
        }
    }
    const char *rp = (remote_path && remote_path[0]) ? remote_path : "/";
    if (rp[0] != '/' || strlen(rp) >= 180 || strstr(rp, "..") != NULL) {
        if (err_out) snprintf(err_out, err_cap, "Remote path must start with / (no ..)");
        return -1;
    }
    for (size_t i = 0; rp[i]; i++) {
        if (!is_safe_path_char((unsigned char)rp[i])) {
            if (err_out) snprintf(err_out, err_cap, "Bad char in remote path");
            return -1;
        }
    }
    return 0;
}

int pp_sftp_mount(pp_app *app) {
    char err[96] = {0};
    int port = app->settings.sftp_port > 0 ? app->settings.sftp_port : 22;
    const char *rpath = app->settings.sftp_path[0] ? app->settings.sftp_path : "/";

    if (pp_sftp_validate(app->settings.sftp_host, port, app->settings.sftp_user, rpath,
                         err, sizeof(err)) != 0) {
        snprintf(app->sftp_status, sizeof(app->sftp_status), "ERR: %s", err);
        pp_set_toast_drv(app, app->sftp_status);
        return -1;
    }

    mkdir(PP_MNT_BASE, 0755);
    mkdir(PP_SFTP_MNT, 0755);

    char remote[360];
    snprintf(remote, sizeof(remote), "%s@%s:%s", app->settings.sftp_user, app->settings.sftp_host, rpath);
    char opts[256];
    snprintf(opts, sizeof(opts),
             "%s,port=%d,nosuid,nodev,reconnect,ConnectTimeout=6,StrictHostKeyChecking=accept-new%s",
             app->settings.sftp_rw ? "rw" : "ro",
             port,
             app->settings.sftp_pass[0] ? ",password_stdin" : ",BatchMode=yes");

    int pfd[2] = { -1, -1 };
    if (app->settings.sftp_pass[0]) {
        if (pipe(pfd) != 0) {
            snprintf(app->sftp_status, sizeof(app->sftp_status), "ERR: pipe failed");
            return -1;
        }
    }

    pid_t pid = fork();
    if (pid < 0) {
        if (pfd[0] >= 0) { close(pfd[0]); close(pfd[1]); }
        snprintf(app->sftp_status, sizeof(app->sftp_status), "ERR: fork failed");
        return -1;
    }
    if (pid == 0) {
        if (pfd[0] >= 0) {
            dup2(pfd[0], STDIN_FILENO);
            close(pfd[0]);
            close(pfd[1]);
        }
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        char *const args[] = { "sshfs", remote, PP_SFTP_MNT, "-o", opts, NULL };
        execvp("sshfs", args);
        _exit(127);
    }

    if (pfd[0] >= 0) {
        close(pfd[0]);
        size_t plen = strlen(app->settings.sftp_pass);
        if (plen > 0) {
            (void)write(pfd[1], app->settings.sftp_pass, plen);
            (void)write(pfd[1], "\n", 1);
        }
        close(pfd[1]);
    }

    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
        app->sftp_mounted = 1;
        snprintf(app->sftp_status, sizeof(app->sftp_status), "MOUNTED (%s) %s:%d",
                 app->settings.sftp_rw ? "RW" : "RO", app->settings.sftp_host, port);
        pthread_mutex_lock(&app->drives_lock);
        add_drive_entry(app, "sftp", "sftp:remote", PP_DRV_SFTP, app->settings.sftp_host,
                        PP_SFTP_MNT, "sshfs", 1);
        pthread_mutex_unlock(&app->drives_lock);
        pp_set_toast_drv(app, app->sftp_status);
        return 0;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
        snprintf(app->sftp_status, sizeof(app->sftp_status), "ERR: sshfs not installed on OS");
    } else {
        snprintf(app->sftp_status, sizeof(app->sftp_status), "ERR: SFTP auth/connect failed");
    }
    pp_set_toast_drv(app, app->sftp_status);
    return -1;
}

int pp_sftp_unmount(pp_app *app) {
    pid_t pid = fork();
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) { dup2(devnull, STDOUT_FILENO); dup2(devnull, STDERR_FILENO); close(devnull); }
        char *const args[] = { "fusermount", "-u", PP_SFTP_MNT, NULL };
        execvp("fusermount", args);
        _exit(127);
    }
    int status = 0;
    if (pid > 0) waitpid(pid, &status, 0);
    if (umount2(PP_SFTP_MNT, MNT_DETACH) == 0 || (WIFEXITED(status) && WEXITSTATUS(status) == 0) || app->sftp_mounted) {
        app->sftp_mounted = 0;
        snprintf(app->sftp_status, sizeof(app->sftp_status), "DISCONNECTED");
        pthread_mutex_lock(&app->drives_lock);
        for (int i = 0; i < app->drive_count; i++) {
            if (app->drives[i].kind == PP_DRV_SFTP) {
                if (i + 1 < app->drive_count)
                    memmove(&app->drives[i], &app->drives[i + 1],
                            (size_t)(app->drive_count - i - 1) * sizeof(pp_drive));
                app->drive_count--;
                break;
            }
        }
        pthread_mutex_unlock(&app->drives_lock);
        pp_set_toast_drv(app, "SFTP disconnected");
        return 0;
    }
    snprintf(app->sftp_status, sizeof(app->sftp_status), "Not mounted");
    return -1;
}
