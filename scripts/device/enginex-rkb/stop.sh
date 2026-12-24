#!/bin/sh
# /data/enginex/rkb/stop.sh — Pre-stop cleanup hook for EngineX Dual OS Switch Mod
# Invoked by enginex-rkb-switch stop with an 8s bounded timeout before stopping enginex-rkb.service.
# Contract: chmod 0755, root-owned (0:0), regular non-symlink file.

set -u

RKB_DIR="${ENGINEX_RKB_DIR:-/data/enginex/rkb}"

if [ -x "$RKB_DIR/assets/usb-watch.sh" ]; then
    sh "$RKB_DIR/assets/usb-watch.sh" stop 2>/dev/null || true
elif [ -x /data/usb-watch.sh ]; then
    sh /data/usb-watch.sh stop 2>/dev/null || true
fi

kill_runtime_procs() {
    _sig="$1"
    for _pdir in /proc/[0-9]*; do
        _pid="${_pdir#/proc/}"
        [ "$_pid" = "$$" ] && continue
        [ -r "$_pdir/cmdline" ] || continue
        _cmd="$(tr '\0' ' ' < "$_pdir/cmdline" 2>/dev/null || true)"
        case "$_cmd" in
            *"/root/pdj/rbp"*|*"edb_streamd"*|*"usb-watch"*|*"/powerbtn"*|*"/eng2rb"*)
                kill "$_sig" "$_pid" 2>/dev/null || true
                ;;
        esac
    done
}

unmount_tree_under() {
    _root="${1%/}"
    [ -n "$_root" ] || return 0
    _mps=$(awk -v p="$_root" '$2 == p || index($2, p "/") == 1 { print $2 }' /proc/mounts 2>/dev/null | sort -r)
    for _mp in $_mps; do
        umount "$_mp" 2>/dev/null || umount -l "$_mp" 2>/dev/null || true
    done
}

kill_runtime_procs -TERM
sleep 1
kill_runtime_procs -9

sync
for d in "${CHROOT_DIR:-}" "${XZ_RUN:-/data/xz-run}" "${RBX3_RUN:-/data/rbx3-run}"; do
    [ -n "$d" ] || continue
    for s in usb1 usb2; do
        unmount_tree_under "$d/media/$s/sda1"
    done
    unmount_tree_under "$d/data/rx3-toolkit"
    unmount_tree_under "$d/data/xz-mods"
done
for s in usb1 usb2; do
    unmount_tree_under "/media/$s/sda1"
done
unmount_tree_under /tmp/dualboot-extra
rm -f /tmp/guard_LocalDBServer /tmp/req_LocalDBServer /tmp/dualboot_eject_req /tmp/dualboot_usb_state /tmp/dualboot_hud_ui /tmp/dualboot_hud_ui.tmp /tmp/dualboot_menu_req /tmp/dualboot_hud_cmd

systemctl start edisksd.service 2>/dev/null || true
exit 0
