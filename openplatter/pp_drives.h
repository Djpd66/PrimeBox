/*
 * pp_drives.h — Multi-drive manager for OpenPlatter v1.0.0 by DJPD66.
 *
 * Simultaneously discovers and manages >2 storage devices on Denon Prime 4 Gen 1:
 *   - Internal 2.5" SATA SSD/HDD (HARD-LOCKED: cannot be unmounted!)
 *   - SD / SDHC / SDXC card slot
 *   - All front/rear USB drives and USB hub drives
 */
#ifndef PP_DRIVES_H
#define PP_DRIVES_H

#include "pp_types.h"

void pp_drives_init(pp_app *app);
void pp_drives_scan(pp_app *app);
int  pp_drives_mount(pp_app *app, int idx);
int  pp_drives_unmount(pp_app *app, int idx, int force_confirm);
int  pp_drives_is_locked(const pp_app *app, int idx);
void pp_drives_tick(pp_app *app);
const char *pp_drive_kind_label(uint8_t kind);
int  pp_drives_find_for_path(const pp_app *app, const char *path);
int  pp_drives_pick_writable(const pp_app *app);
int  pp_drives_ensure_openplatter(pp_app *app, int idx, const char *subdir, char *out_dir, size_t cap);
void pp_drives_probe_openplatter(pp_drive *d);
int  pp_sftp_validate(const char *host, int port, const char *user, const char *remote_path, char *err_out, size_t err_cap);
int  pp_sftp_mount(pp_app *app);
int  pp_sftp_unmount(pp_app *app);

#endif
