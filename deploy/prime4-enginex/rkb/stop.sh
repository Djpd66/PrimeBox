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
            *"/root/pdj/rbp"*|*"edb_streamd"*|*"usb-watch"*|*"/powerbtn"*)
                kill "$_sig" "$_pid" 2>/dev/null || true
                ;;
        esac
    done
}

kill_runtime_procs -TERM
sleep 1
kill_runtime_procs -9

sync
for d in "${CHROOT_DIR:-}" "${XZ_RUN:-/data/xz-run}" "${RBX3_RUN:-/data/rbx3-run}"; do
    [ -n "$d" ] || continue
    for s in usb1 usb2; do
        mountpoint -q "$d/media/$s/sda1" && { umount "$d/media/$s/sda1" 2>/dev/null || umount -l "$d/media/$s/sda1" 2>/dev/null || true; }
    done
done
for s in usb1 usb2; do
    mountpoint -q "/media/$s/sda1" && { umount "/media/$s/sda1" 2>/dev/null || umount -l "/media/$s/sda1" 2>/dev/null || true; }
done
rm -f /tmp/guard_LocalDBServer /tmp/req_LocalDBServer /tmp/dualboot_eject_req /tmp/dualboot_usb_state

systemctl start edisksd.service 2>/dev/null || true
exit 0
