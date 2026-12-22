#!/bin/sh
# uninstall-on-deck.sh — Safely stop XDJ-RX3 / XDJ-XZ, unmount all chroot & USB
# bind-mounts in reverse order, remove /data/rbx3-run, /data/xz-run, and
# /data/enginex/rkb, and return control to EngineX OS.
#
# Run directly on Prime 4 (over SSH):
#   sh uninstall-on-deck.sh
#
# Optional env flags:
#   KEEP_LOGS=1   keep /data/*.log files for inspection
#   NO_START=1    do not restart engine.service afterwards
set -u

RKB_DIR="${ENGINEX_RKB_DIR:-/data/enginex/rkb}"

echo "[uninstall] Stopping enginex-rkb.service..."
if command -v enginex-rkb-switch >/dev/null 2>&1; then
    enginex-rkb-switch stop 2>/dev/null || true
fi
systemctl stop enginex-rkb.service 2>/dev/null || true

if [ -f "$RKB_DIR/assets/usb-watch.sh" ]; then
    sh "$RKB_DIR/assets/usb-watch.sh" stop 2>/dev/null || true
elif [ -f /data/usb-watch.sh ]; then
    sh /data/usb-watch.sh stop 2>/dev/null || true
fi

# Scan /proc/*/cmdline directly (BusyBox ps w can hide /root/pdj/rbp)
kill_runtime_procs() {
    _sig="${1:--9}"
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

# Unmount all chroot bind-mounts in strict reverse depth order
for _m in $(awk '$2 ~ /^\/data\/(rbx3-run|xz-run)(\/|$)/ {print $2}' /proc/mounts 2>/dev/null | sort -r); do
    echo "[uninstall] umount: $_m"
    umount "$_m" 2>/dev/null || umount -l "$_m" 2>/dev/null || true
done

# Unmount temporary Pioneer USB slot mounts (does NOT unmount EngineX /media/<Label>)
for _m in /media/usb1/sda1 /media/usb2/sda1; do
    if mountpoint -q "$_m" 2>/dev/null; then
        echo "[uninstall] umount: $_m"
        umount "$_m" 2>/dev/null || umount -l "$_m" 2>/dev/null || true
    fi
done

sync

# Hard safety gate: NEVER rm -rf a chroot if any mountpoint remains underneath it
for _d in /data/rbx3-run /data/xz-run; do
    if awk -v p="$_d" '$2 == p || index($2, p "/") == 1 {found=1} END {exit !found}' /proc/mounts 2>/dev/null; then
        echo "[uninstall] ERROR: active mountpoint still exists under $_d — aborting removal for safety!" >&2
        awk -v p="$_d" '$2 == p || index($2, p "/") == 1 {print "  " $2}' /proc/mounts >&2
        exit 1
    fi
done

echo "[uninstall] Removing /data/rbx3-run, /data/xz-run, and $RKB_DIR..."
rm -rf /data/rbx3-run /data/xz-run "$RKB_DIR"

rm -f /tmp/guard_LocalDBServer /tmp/req_LocalDBServer \
      /tmp/dualboot_eject_req /tmp/dualboot_ejected /tmp/dualboot_usb_state \
      /tmp/udev_usb1 /tmp/udev_usb2 /tmp/udev_usbctn1 /tmp/udev_usbctn2 \
      /tmp/usbwatch.pid /tmp/knobshim.log /tmp/audioshim.log /tmp/fbshim-tsc.log \
      /tmp/dfbdig*.log /tmp/rot_surface.dump

if [ "${KEEP_LOGS:-0}" != "1" ]; then
    rm -f /data/dualboot-launch.log /data/rbp-p.log /data/edb_d.log \
          /data/usbwatch.log /data/powerbtn.log
fi

rmdir /media/usb1/sda1 /media/usb2/sda1 /media/usb1 /media/usb2 2>/dev/null || true

if [ "${NO_START:-0}" != "1" ]; then
    echo "[uninstall] Switching back to EngineX OS..."
    systemctl start edisksd.service 2>/dev/null || true
    systemctl start engine.service 2>/dev/null || true
fi

echo "[uninstall] Done! Remaining mounts under /data/(rbx3-run|xz-run):"
awk '$2 ~ /^\/data\/(rbx3-run|xz-run)(\/|$)/ {print "  " $2}' /proc/mounts || true
echo "[uninstall] engine.service: $(systemctl is-active engine.service 2>/dev/null || echo unknown)"
