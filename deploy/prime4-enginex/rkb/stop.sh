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

for p in $(ps w | awk '$0 ~ /[r]oot\/pdj\/[r]bp|[e]db_streamd|[u]sb-watch|[p]owerbtn/ {print $1}'); do
    kill -TERM "$p" 2>/dev/null || true
done

sleep 1

for p in $(ps w | awk '$0 ~ /[r]oot\/pdj\/[r]bp|[e]db_streamd|[u]sb-watch|[p]owerbtn/ {print $1}'); do
    kill -9 "$p" 2>/dev/null || true
done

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
