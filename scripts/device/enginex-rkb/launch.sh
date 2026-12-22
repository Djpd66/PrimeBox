#!/bin/sh
# /data/enginex/rkb/launch.sh — Foreground launcher for EngineX Dual OS Switch Mod (test-482-prime4)
# Supports unified Pioneer XDJ-XZ (v1.26) & XDJ-RX3 (v1.20) selection via DUALBOOT_MODEL=xz|rx3|auto.
# Contract requirements:
#   - Regular executable file (chmod 0755), root-owned (0:0), NOT a symlink
#   - Stays in the foreground for the session duration
#   - Leaves stream-sync.service running when ENGINEX_RKB_MANAGED=1
#   - Lets enginex-rkb.service restore engine.service on exit

set -u

RKB_DIR="${ENGINEX_RKB_DIR:-/data/enginex/rkb}"
DATA_DIR="/data"

# Resolve asset from $RKB_DIR/assets first, falling back to /data
pick_asset() {
    if [ -e "$RKB_DIR/assets/$1" ]; then
        echo "$RKB_DIR/assets/$1"
    elif [ -e "$RKB_DIR/$1" ]; then
        echo "$RKB_DIR/$1"
    else
        echo "$DATA_DIR/$1"
    fi
}

# Target Pioneer model selection:
#   1. explicit DUALBOOT_MODEL=xz|rx3 wins;
#   2. otherwise a model chosen in the Dual Boot Switch UI is read from
#      /run/enginex/rkb-model (written by dual-os-helper 1.1.0, tmpfs);
#   3. otherwise auto prefers XDJ-XZ if installed, else XDJ-RX3.
DUALBOOT_MODEL="${DUALBOOT_MODEL:-auto}"
MODEL_FILE="${ENGINEX_RKB_MODEL_FILE:-/run/enginex/rkb-model}"
if [ "$DUALBOOT_MODEL" = "auto" ] && [ -f "$MODEL_FILE" ] && [ ! -L "$MODEL_FILE" ]; then
    REQ_MODEL=$(tr -d ' \t\r\n' < "$MODEL_FILE" 2>/dev/null || true)
    case "$REQ_MODEL" in
        rx3|xz) DUALBOOT_MODEL="$REQ_MODEL" ;;
    esac
fi
if [ "$DUALBOOT_MODEL" = "auto" ]; then
    if [ -x /data/xz-run/lib/ld-linux.so.3 ]; then
        DUALBOOT_MODEL="xz"
    else
        DUALBOOT_MODEL="rx3"
    fi
fi
export DUALBOOT_MODEL

# Test/diagnostic hook: print the resolved model and stop before touching hardware.
if [ "${DUALBOOT_MODEL_RESOLVE_ONLY:-0}" = "1" ]; then
    echo "$DUALBOOT_MODEL"
    exit 0
fi

if [ "$DUALBOOT_MODEL" = "xz" ]; then
    CHROOT_DIR="${CHROOT_DIR:-${XZ_RUN:-/data/xz-run}}"
    RBP_BIN=$(pick_asset rbp-audio-xz)
else
    CHROOT_DIR="${CHROOT_DIR:-${RBX3_RUN:-/data/rbx3-run}}"
    RBP_BIN=$(pick_asset rbp-audio-rx3)
fi
if [ ! -e "$RBP_BIN" ]; then
    RBP_BIN=$(pick_asset rbp-audio)
fi
export CHROOT_DIR

# Hardware detection (JC11 = Prime 4)
if [ -z "${DUALBOOT_DEVICE:-}" ] && [ -r /sys/firmware/devicetree/base/inmusic,product-code ]; then
    DUALBOOT_DEVICE=$(tr -d '\0\r\n' < /sys/firmware/devicetree/base/inmusic,product-code 2>/dev/null)
fi
[ -n "${DUALBOOT_DEVICE:-}" ] || DUALBOOT_DEVICE="JC11"
export DUALBOOT_DEVICE

if [ -z "${DFB_ROTATE:-}" ]; then
    VSZ=$(cat /sys/class/graphics/fb0/virtual_size 2>/dev/null || true)
    case "$VSZ" in
        1280,*) DFB_ROTATE="none" ;;
        *)
            DT_ROT=$(od -An -td4 --endian=big /sys/firmware/devicetree/base/inmusic,panel-rotation 2>/dev/null | tr -d ' \n' || true)
            case "$DT_ROT" in
                0)   DFB_ROTATE="none" ;;
                180) DFB_ROTATE="180" ;;
                270) DFB_ROTATE="left" ;;
                *)   DFB_ROTATE="right" ;;
            esac
            ;;
    esac
fi
export DFB_ROTATE
export DFB_CONVERT_32="${DFB_CONVERT_32:-1}"
export DFB_SCALE_MODE="${DFB_SCALE_MODE:-fit}"
export AUDIOSHIM_MIX_DECKS="${AUDIOSHIM_MIX_DECKS:-auto}"
export USBWATCH_MODE="${USBWATCH_MODE:-all}"

echo "[dualboot-enginex] starting launch.sh (managed=${ENGINEX_RKB_MANAGED:-0}, model=$DUALBOOT_MODEL, device=$DUALBOOT_DEVICE, chroot=$CHROOT_DIR, rot=$DFB_ROTATE, scale=$DFB_SCALE_MODE)"

LAUNCH_LOG="${ENGINEX_LAUNCH_LOG:-/data/dualboot-launch.log}"
log_line() {
    _msg="[$(date '+%F %T' 2>/dev/null || echo 'now')] [dualboot-enginex] $*"
    echo "$_msg"
    echo "$_msg" >> "$LAUNCH_LOG" 2>/dev/null || true
}
: > "$LAUNCH_LOG" 2>/dev/null || true
log_line "starting launch.sh (managed=${ENGINEX_RKB_MANAGED:-0}, model=$DUALBOOT_MODEL, device=$DUALBOOT_DEVICE, chroot=$CHROOT_DIR, rot=$DFB_ROTATE, scale=$DFB_SCALE_MODE, model_file=$MODEL_FILE)"

# If launched manually outside enginex-rkb.service, stop engine.service;
# when managed by Dual OS Switch (ENGINEX_RKB_MANAGED=1), enginex-rkb.service handles engine.service
# and stream-sync.service MUST stay running so Web Console :8080 can Return to Engine OS.
if [ "${ENGINEX_RKB_MANAGED:-0}" != "1" ]; then
    systemctl stop engine.service 2>/dev/null || true
fi
systemctl stop edisksd.service 2>/dev/null || true
sleep 1

# Prime 4 hardware preparation
if [ "$DUALBOOT_DEVICE" = "JC11" ]; then
    [ -w /sys/bus/platform/devices/sd-mux/state ] && echo external > /sys/bus/platform/devices/sd-mux/state 2>/dev/null || true
    [ -w /sys/module/snd_usb_midi/parameters/midi_buffer_size ] && echo 65536 > /sys/module/snd_usb_midi/parameters/midi_buffer_size 2>/dev/null || true
    [ -w /sys/class/misc/mali0/device/dvfs ] && echo 0 > /sys/class/misc/mali0/device/dvfs 2>/dev/null || true
fi

# Kill any stale DualBoot Engine Prime4 processes from an interrupted run
# (scan /proc/*/cmdline directly because BusyBox ps w can truncate/omit /root/pdj/rbp)
kill_runtime_procs() {
    _sig="${1:--9}"
    _inc_watch="${2:-1}"
    for _pdir in /proc/[0-9]*; do
        _pid="${_pdir#/proc/}"
        [ "$_pid" = "$$" ] && continue
        [ -r "$_pdir/cmdline" ] || continue
        _cmd="$(tr '\0' ' ' < "$_pdir/cmdline" 2>/dev/null || true)"
        case "$_cmd" in
            *"/root/pdj/rbp"*|*"edb_streamd"*|*"/powerbtn"*)
                kill "$_sig" "$_pid" 2>/dev/null || true
                ;;
            *"usb-watch"*)
                [ "$_inc_watch" = "1" ] && kill "$_sig" "$_pid" 2>/dev/null || true
                ;;
        esac
    done
}
kill_runtime_procs -9 1

FIX_DEV=$(pick_asset fix-dev.sh)
USB_WATCH=$(pick_asset usb-watch.sh)
POWERBTN_BIN=$(pick_asset powerbtn)
KNOB_SO=$(pick_asset knobshim2.so)
AUDIO_SO=$(pick_asset audioshim.so)
FB_SO=$(pick_asset fbshim-tsc.so)
DFB_SO=$(pick_asset "libdirectfb_fbdev-rot16-$DUALBOOT_MODEL.so")
if [ ! -e "$DFB_SO" ]; then
    DFB_SO=$(pick_asset libdirectfb_fbdev-rot16.so)
fi

for req in "$FIX_DEV" "$USB_WATCH" "$RBP_BIN" "$KNOB_SO" "$AUDIO_SO" "$FB_SO" "$DFB_SO"; do
    if [ ! -e "$req" ]; then
        log_line "ERROR: missing required runtime asset: $req (triggering fallback to EngineX OS)" >&2
        exit 1
    fi
done

if [ ! -d "$CHROOT_DIR/lib" ] || [ ! -x "$CHROOT_DIR/lib/ld-linux.so.3" ]; then
    log_line "ERROR: missing soft-float chroot for model=$DUALBOOT_MODEL at $CHROOT_DIR (missing executable lib/ld-linux.so.3)" >&2
    exit 1
fi

log_line "assets verified: rbp=$RBP_BIN dfb=$DFB_SO fix_dev=$FIX_DEV usb_watch=$USB_WATCH"

if ! sh "$FIX_DEV" "$CHROOT_DIR" >> "$LAUNCH_LOG" 2>&1; then
    log_line "ERROR: fix-dev.sh failed for chroot=$CHROOT_DIR (see $LAUNCH_LOG)" >&2
    exit 1
fi

mkdir -p "$CHROOT_DIR/root/pdj" "$CHROOT_DIR/usr/lib" || {
    log_line "ERROR: cannot create target directories in $CHROOT_DIR" >&2
    exit 1
}

cp "$RBP_BIN" "$CHROOT_DIR/root/pdj/rbp" || { log_line "ERROR: failed copying $RBP_BIN" >&2; exit 1; }
chmod 755 "$CHROOT_DIR/root/pdj/rbp"

cp "$KNOB_SO" "$CHROOT_DIR/root/pdj/knobshim.so" && cp "$KNOB_SO" "$CHROOT_DIR/usr/lib/knobshim.so" || { log_line "ERROR: failed copying knobshim2.so" >&2; exit 1; }
chmod 755 "$CHROOT_DIR/root/pdj/knobshim.so" "$CHROOT_DIR/usr/lib/knobshim.so"

cp "$AUDIO_SO" "$CHROOT_DIR/root/pdj/audioshim.so" && cp "$AUDIO_SO" "$CHROOT_DIR/usr/lib/audioshim.so" || { log_line "ERROR: failed copying audioshim.so" >&2; exit 1; }
chmod 755 "$CHROOT_DIR/root/pdj/audioshim.so" "$CHROOT_DIR/usr/lib/audioshim.so"

cp "$FB_SO" "$CHROOT_DIR/root/pdj/fbshim.so" && cp "$FB_SO" "$CHROOT_DIR/usr/lib/fbshim.so" || { log_line "ERROR: failed copying fbshim-tsc.so" >&2; exit 1; }
chmod 755 "$CHROOT_DIR/root/pdj/fbshim.so" "$CHROOT_DIR/usr/lib/fbshim.so"

DFB_SYS_DIR=""
for d in "$CHROOT_DIR"/usr/lib/directfb-1.4-*/systems; do
    [ -d "$d" ] && DFB_SYS_DIR="$d" && break
done
if [ -z "$DFB_SYS_DIR" ]; then
    if [ "$DUALBOOT_MODEL" = "xz" ]; then
        DFB_SYS_DIR="$CHROOT_DIR/usr/lib/directfb-1.4-0/systems"
    else
        DFB_SYS_DIR="$CHROOT_DIR/usr/lib/directfb-1.4-6/systems"
    fi
    mkdir -p "$DFB_SYS_DIR"
fi
cp "$DFB_SO" "$DFB_SYS_DIR/libdirectfb_fbdev.so" || { log_line "ERROR: failed copying DirectFB module to $DFB_SYS_DIR" >&2; exit 1; }
chmod 755 "$DFB_SYS_DIR/libdirectfb_fbdev.so"
# Disable Pioneer's i.MX6 Vivante GPU driver (crashes/tears down DirectFB on Prime 4)
DFB_GFX_DIR="$(dirname "$DFB_SYS_DIR")/gfxdrivers"
if [ -f "$DFB_GFX_DIR/libdirectfb_gal.so" ]; then
    mv -f "$DFB_GFX_DIR/libdirectfb_gal.so" "$DFB_GFX_DIR/libdirectfb_gal.so.disabled"
    log_line "Disabled Vivante gfxdriver: $DFB_GFX_DIR/libdirectfb_gal.so.disabled"
fi
log_line "DirectFB module installed: $DFB_SYS_DIR/libdirectfb_fbdev.so (from $DFB_SO)"

rm -f /tmp/guard_LocalDBServer /tmp/req_LocalDBServer /tmp/knobshim.log /tmp/audioshim.log /tmp/fbshim-tsc.log /tmp/dfbdig*.log /tmp/rot_surface.dump
rm -f /data/rbp-p.log /data/edb_d.log

export EDB_BIN=/usr/bin
chroot "$CHROOT_DIR" /lib/ld-linux.so.3 /usr/bin/edb_streamd >/data/edb_d.log 2>&1 &
EDB_PID=$!
sleep 1
if ! kill -0 "$EDB_PID" 2>/dev/null; then
    log_line "WARN: edb_streamd exited early (see /data/edb_d.log)"
    tail -n 10 /data/edb_d.log >> "$LAUNCH_LOG" 2>/dev/null || true
else
    log_line "edb_streamd running (pid=$EDB_PID)"
fi

sh "$USB_WATCH" stop >/dev/null 2>&1 || true

RBP_PID=""
STOPPING=0

cleanup() {
    STOPPING=1
    echo "[dualboot-enginex] shutting down..."
    sh "$USB_WATCH" stop >/dev/null 2>&1 || true
    if [ -n "$RBP_PID" ] && kill -0 "$RBP_PID" 2>/dev/null; then
        kill -TERM "$RBP_PID" 2>/dev/null || true
        for _ in 1 2 3 4 5 6; do
            kill -0 "$RBP_PID" 2>/dev/null || break
            sleep 0.5
        done
        kill -9 "$RBP_PID" 2>/dev/null || true
    fi
    if [ -n "${EDB_PID:-}" ] && kill -0 "$EDB_PID" 2>/dev/null; then
        kill -TERM "$EDB_PID" 2>/dev/null || true
        sleep 0.5
        kill -9 "$EDB_PID" 2>/dev/null || true
    fi
    if [ -n "${POWERBTN_PID:-}" ] && kill -0 "$POWERBTN_PID" 2>/dev/null; then
        kill -TERM "$POWERBTN_PID" 2>/dev/null || true
    fi
    kill_runtime_procs -9 0
    sync
    for s in usb1 usb2; do
        mountpoint -q "$CHROOT_DIR/media/$s/sda1" && { umount "$CHROOT_DIR/media/$s/sda1" 2>/dev/null || umount -l "$CHROOT_DIR/media/$s/sda1" 2>/dev/null || true; }
        mountpoint -q "/media/$s/sda1" && { umount "/media/$s/sda1" 2>/dev/null || umount -l "/media/$s/sda1" 2>/dev/null || true; }
    done
    systemctl start edisksd.service 2>/dev/null || true
}

trap 'cleanup; exit 0' TERM INT
trap 'cleanup' EXIT

# Ethernet (eth0): preserve EngineX Web Console :8080 / DHCP / Internet IP when configured (-a),
# or allow Pioneer AutoIP when DUALBOOT_AUTOIP=1 or eth0 has no IPv4 address.
RBP_NET_FLAG="-a"
case "${DUALBOOT_AUTOIP:-auto}" in
    1|yes|true) RBP_NET_FLAG="" ;;
    0|no|false) RBP_NET_FLAG="-a" ;;
    *)
        if ! ip -4 addr show dev eth0 2>/dev/null | grep -q 'inet ' && \
           ! ifconfig eth0 2>/dev/null | grep -q 'inet '; then
            RBP_NET_FLAG=""
        fi
        ;;
esac

chroot "$CHROOT_DIR" env \
    HOME=/root \
    DUALBOOT_MODEL="$DUALBOOT_MODEL" \
    DUALBOOT_DEVICE="$DUALBOOT_DEVICE" \
    DFB_ROTATE="$DFB_ROTATE" \
    DFB_CONVERT_32="$DFB_CONVERT_32" \
    DFB_SCALE_MODE="$DFB_SCALE_MODE" \
    DFBARGS="${DFBARGS:-system=fbdev,no-vt,no-cursor,no-hardware,disable-module=gal}" \
    AUDIOSHIM_MIX_DECKS="$AUDIOSHIM_MIX_DECKS" \
    JOG_PPR="${JOG_PPR:-512}" \
    JOG_VERBOSE="${JOG_VERBOSE:-0}" \
    TEMPO_VERBOSE="${TEMPO_VERBOSE:-0}" \
    TOUCH_VERBOSE="${TOUCH_VERBOSE:-1}" \
    LD_PRELOAD=/usr/lib/fbshim.so:/usr/lib/audioshim.so:/usr/lib/knobshim.so \
    /lib/ld-linux.so.3 /root/pdj/rbp $RBP_NET_FLAG </dev/null >/data/rbp-p.log 2>&1 &
RBP_PID=$!
log_line "launched rbp (pid=$RBP_PID, net_flag=${RBP_NET_FLAG:-autoip})"

# Start rear KEY_POWER button clean-shutdown watcher (Prime 4 / Prime GO)
POWERBTN_PID=""
if [ -x "$POWERBTN_BIN" ]; then
    nohup "$POWERBTN_BIN" >/dev/null 2>&1 &
    POWERBTN_PID=$!
    log_line "powerbtn watcher started (pid=$POWERBTN_PID, bin=$POWERBTN_BIN)"
fi

# Wait briefly for udev_usb1 FIFO to open, then start usb-watch
for _ in $(seq 1 30); do
    kill -0 "$RBP_PID" 2>/dev/null || break
    if ls -l "/proc/$RBP_PID/fd" 2>/dev/null | grep -q udev_usb1; then
        break
    fi
    sleep 0.5
done

if kill -0 "$RBP_PID" 2>/dev/null; then
    CHROOT_DIR="$CHROOT_DIR" DUALBOOT_MODEL="$DUALBOOT_MODEL" sh "$USB_WATCH" start >/dev/null 2>&1 || true
    log_line "rbp alive; usb-watch started for chroot=$CHROOT_DIR"
else
    log_line "ERROR: rbp exited during startup before opening udev_usb1"
fi

# Foreground wait while rbp stays alive
RC=0
wait "$RBP_PID" || RC=$?
if [ "$STOPPING" -eq 1 ]; then
    RC=0
fi
if [ "$RC" -ne 0 ]; then
    log_line "ERROR: rbp exited with code=$RC (systemd will restore EngineX OS)"
    {
        echo "--- tail /data/rbp-p.log ---"
        tail -n 30 /data/rbp-p.log 2>/dev/null || true
        echo "--- tail /data/edb_d.log ---"
        tail -n 15 /data/edb_d.log 2>/dev/null || true
    } >> "$LAUNCH_LOG" 2>/dev/null || true
else
    log_line "launch.sh exiting cleanly (code=0)"
fi
exit "$RC"
