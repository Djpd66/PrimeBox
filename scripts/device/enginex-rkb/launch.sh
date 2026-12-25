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
        rx3|xz|openplatter) DUALBOOT_MODEL="$REQ_MODEL" ;;
    esac
fi
if [ "$DUALBOOT_MODEL" = "auto" ]; then
    if [ -x /data/xz-run/lib/ld-linux.so.3 ]; then
        DUALBOOT_MODEL="xz"
    elif [ -x /data/rbx3-run/lib/ld-linux.so.3 ]; then
        DUALBOOT_MODEL="rx3"
    elif [ -x "$RKB_DIR/assets/openplatter" ] || [ -x /data/openplatter/openplatter ]; then
        DUALBOOT_MODEL="openplatter"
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

if [ "$DUALBOOT_MODEL" = "openplatter" ]; then
    PP_BIN="$(pick_asset openplatter)"
    [ -x "$PP_BIN" ] || PP_BIN="/data/openplatter/openplatter"
    if [ ! -x "$PP_BIN" ]; then
        echo "[dualboot-enginex] ERROR: missing executable openplatter binary ($PP_BIN)" >&2
        exit 1
    fi
    if [ "${ENGINEX_RKB_MANAGED:-0}" != "1" ]; then
        systemctl stop engine.service 2>/dev/null || true
    fi
    systemctl stop edisksd.service 2>/dev/null || true
    mkdir -p /data/openplatter/cache 2>/dev/null || true
    echo "[dualboot-enginex] starting native OpenPlatter v1.0.0 by DJPD66 ($PP_BIN)"
    DFB_ROTATE="${DFB_ROTATE:-none}" exec "$PP_BIN" >/data/openplatter.log 2>&1
fi

if [ "$DUALBOOT_MODEL" = "xz" ]; then
    CHROOT_DIR="${CHROOT_DIR:-${XZ_RUN:-/data/xz-run}}"
    RBP_BIN=$(pick_asset rbp-audio-xz)
else
    CHROOT_DIR="${CHROOT_DIR:-${RBX3_RUN:-/data/rbx3-run}}"
    RBP_BIN=$(pick_asset rbp-audio-rx3)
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
            *"/root/pdj/rbp"*|*"edb_streamd"*|*"/powerbtn"*|*"/eng2rb"*)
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
ENG2RB_BIN=$(pick_asset eng2rb)
KNOB_SO=$(pick_asset knobshim2.so)
AUDIO_SO=$(pick_asset audioshim.so)
FB_SO=$(pick_asset fbshim-tsc.so)
DFB_SO=$(pick_asset "libdirectfb_fbdev-rot16-$DUALBOOT_MODEL.so")
if [ ! -e "$DFB_SO" ]; then
    DFB_GENERIC=$(pick_asset libdirectfb_fbdev-rot16.so)
    if [ -e "$DFB_GENERIC" ]; then
        log_line "WARN: model-specific $DFB_SO missing; falling back to generic $DFB_GENERIC (may fail if DirectFB ABI/.so version differs!)"
        DFB_SO="$DFB_GENERIC"
    fi
fi

if [ ! -e "$RBP_BIN" ]; then
    log_line "ERROR: missing required runtime asset: $RBP_BIN (refusing to fall back to foreign rbp-audio inside $CHROOT_DIR! Rebuild with: sudo ./install.sh extracted/ --target=all --clean-build)" >&2
    exit 1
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

mkdir -p "$CHROOT_DIR/root/pdj" "$CHROOT_DIR/usr/lib" "$CHROOT_DIR/root/settings" || {
    log_line "ERROR: cannot create target directories in $CHROOT_DIR" >&2
    exit 1
}
chmod 755 "$CHROOT_DIR/root/settings" 2>/dev/null || true

cp "$RBP_BIN" "$CHROOT_DIR/root/pdj/rbp" || { log_line "ERROR: failed copying $RBP_BIN" >&2; exit 1; }
chmod 755 "$CHROOT_DIR/root/pdj/rbp"

cp "$KNOB_SO" "$CHROOT_DIR/root/pdj/knobshim.so" && cp "$KNOB_SO" "$CHROOT_DIR/usr/lib/knobshim.so" || { log_line "ERROR: failed copying knobshim2.so" >&2; exit 1; }
chmod 755 "$CHROOT_DIR/root/pdj/knobshim.so" "$CHROOT_DIR/usr/lib/knobshim.so"

cp "$AUDIO_SO" "$CHROOT_DIR/root/pdj/audioshim.so" && cp "$AUDIO_SO" "$CHROOT_DIR/usr/lib/audioshim.so" || { log_line "ERROR: failed copying audioshim.so" >&2; exit 1; }
chmod 755 "$CHROOT_DIR/root/pdj/audioshim.so" "$CHROOT_DIR/usr/lib/audioshim.so"

cp "$FB_SO" "$CHROOT_DIR/root/pdj/fbshim.so" && cp "$FB_SO" "$CHROOT_DIR/usr/lib/fbshim.so" || { log_line "ERROR: failed copying fbshim-tsc.so" >&2; exit 1; }
chmod 755 "$CHROOT_DIR/root/pdj/fbshim.so" "$CHROOT_DIR/usr/lib/fbshim.so"

CRASH_SO_PRELOAD=""
if [ "${DUALBOOT_CRASHCATCH:-1}" != "0" ]; then
    CRASH_CAND=$(pick_asset crashcatch.so)
    if [ -f "$CRASH_CAND" ]; then
        if cp "$CRASH_CAND" "$CHROOT_DIR/usr/lib/crashcatch.so" 2>/dev/null; then
            chmod 755 "$CHROOT_DIR/usr/lib/crashcatch.so"
            CRASH_SO_PRELOAD="/usr/lib/crashcatch.so:"
            log_line "crashcatch enabled ($CRASH_CAND -> /usr/lib/crashcatch.so)"
        else
            log_line "WARN: failed copying crashcatch.so from $CRASH_CAND"
        fi
    else
        log_line "WARN: crashcatch.so missing (rebuild with ./install.sh to capture SIGSEGV pc/lr)"
    fi
fi

# Optional Tratosca/rx3-toolkit runtime hook — STRICTLY XDJ-RX3 ONLY (NEVER XDJ-XZ).
RX3_TOOLKIT_SO=""
RX3_TOOLKIT_ENABLED=0
RX3_TOOLKIT_OFF_FILE="${RX3_TOOLKIT_OFF_FILE:-/data/rx3-toolkit.off}"
if [ "$DUALBOOT_MODEL" = "rx3" ]; then
    RX3_TOOLKIT_CAND=$(pick_asset rx3toolkit.so)
    if [ "${DUALBOOT_RX3_TOOLKIT:-1}" = "0" ] || [ -e "$RX3_TOOLKIT_OFF_FILE" ]; then
        log_line "rx3-toolkit disabled (DUALBOOT_RX3_TOOLKIT=${DUALBOOT_RX3_TOOLKIT:-1}, off_file=$RX3_TOOLKIT_OFF_FILE)"
        rm -f "$CHROOT_DIR/root/pdj/rx3toolkit.so" "$CHROOT_DIR/usr/lib/rx3toolkit.so"
    elif [ -f "$RX3_TOOLKIT_CAND" ]; then
        if cp "$RX3_TOOLKIT_CAND" "$CHROOT_DIR/root/pdj/rx3toolkit.so" && \
           cp "$RX3_TOOLKIT_CAND" "$CHROOT_DIR/usr/lib/rx3toolkit.so"; then
            chmod 755 "$CHROOT_DIR/root/pdj/rx3toolkit.so" "$CHROOT_DIR/usr/lib/rx3toolkit.so"
            RX3_TOOLKIT_SO="/usr/lib/rx3toolkit.so"
            RX3_TOOLKIT_ENABLED=1
            # Writable internal Prime 4 runtime dir (keeps user USB/SD drives 100% zero-write)
            mkdir -p /data/rx3-toolkit "$CHROOT_DIR/data/rx3-toolkit" "$CHROOT_DIR/tmp/rx3-toolkit" 2>/dev/null || true
            if [ -d /data/rx3-toolkit ] && ! mountpoint -q "$CHROOT_DIR/data/rx3-toolkit" 2>/dev/null; then
                mount --bind /data/rx3-toolkit "$CHROOT_DIR/data/rx3-toolkit" 2>/dev/null || true
            fi
            log_line "rx3-toolkit enabled for XDJ-RX3 ($RX3_TOOLKIT_CAND -> /usr/lib/rx3toolkit.so)"
        else
            log_line "WARN: failed copying rx3toolkit.so — continuing with stock XDJ-RX3"
            rm -f "$CHROOT_DIR/root/pdj/rx3toolkit.so" "$CHROOT_DIR/usr/lib/rx3toolkit.so"
        fi
    else
        log_line "rx3-toolkit not installed (rx3toolkit.so absent) — running stock XDJ-RX3"
        rm -f "$CHROOT_DIR/root/pdj/rx3toolkit.so" "$CHROOT_DIR/usr/lib/rx3toolkit.so"
    fi
else
    # Safety guarantee: never leave or preload rx3-toolkit inside XDJ-XZ chroot
    rm -f "$CHROOT_DIR/root/pdj/rx3toolkit.so" "$CHROOT_DIR/usr/lib/rx3toolkit.so"
fi

# Optional OpticMystic/XZ-Mods (xdj-xz-toolkit) runtime hook — STRICTLY XDJ-XZ ONLY (NEVER XDJ-RX3).
XZ_MODS_SO=""
XZ_MODS_ENABLED=0
XZ_MODS_OFF_FILE="${XZ_MODS_OFF_FILE:-/data/xz-mods.off}"
XZMODS_MODULES="none"
XZMODS_STEMS="0"
XZMODS_THEMES="0"
XZMODS_GAMES="0"
if [ "$DUALBOOT_MODEL" = "xz" ]; then
    XZ_MODS_CAND=$(pick_asset xzmods.so)
    XZ_MODS_CONF_CAND=$(pick_asset xzmods.conf)
    if [ -f "$XZ_MODS_CONF_CAND" ]; then
        _m=$(sed -n 's/^XZMODS_MODULES=\([a-z0-9,]*\)$/\1/p' "$XZ_MODS_CONF_CAND" | tail -n 1 || true)
        _s=$(sed -n 's/^XZMODS_STEMS=\([01]\)$/\1/p' "$XZ_MODS_CONF_CAND" | tail -n 1 || true)
        _t=$(sed -n 's/^XZMODS_THEMES=\([01]\)$/\1/p' "$XZ_MODS_CONF_CAND" | tail -n 1 || true)
        _g=$(sed -n 's/^XZMODS_GAMES=\([01]\)$/\1/p' "$XZ_MODS_CONF_CAND" | tail -n 1 || true)
        [ -n "$_m" ] && XZMODS_MODULES="$_m"
        [ -n "$_s" ] && XZMODS_STEMS="$_s"
        [ -n "$_t" ] && XZMODS_THEMES="$_t"
        [ -n "$_g" ] && XZMODS_GAMES="$_g"
    fi
    if [ "${DUALBOOT_XZ_MODS:-1}" = "0" ] || [ -e "$XZ_MODS_OFF_FILE" ]; then
        log_line "xz-mods disabled (DUALBOOT_XZ_MODS=${DUALBOOT_XZ_MODS:-1}, off_file=$XZ_MODS_OFF_FILE)"
        rm -f "$CHROOT_DIR/root/pdj/xzmods.so" "$CHROOT_DIR/usr/lib/xzmods.so"
    elif [ -f "$XZ_MODS_CAND" ]; then
        if cp "$XZ_MODS_CAND" "$CHROOT_DIR/root/pdj/xzmods.so" && \
           cp "$XZ_MODS_CAND" "$CHROOT_DIR/usr/lib/xzmods.so"; then
            chmod 755 "$CHROOT_DIR/root/pdj/xzmods.so" "$CHROOT_DIR/usr/lib/xzmods.so"
            XZ_MODS_SO="/usr/lib/xzmods.so"
            XZ_MODS_ENABLED=1
            # Writable internal Prime 4 runtime dir (keeps user USB/SD drives 100% zero-write)
            mkdir -p /data/xz-mods "$CHROOT_DIR/data/xz-mods" "$CHROOT_DIR/tmp/xz-mods" 2>/dev/null || true
            if [ -d /data/xz-mods ] && ! mountpoint -q "$CHROOT_DIR/data/xz-mods" 2>/dev/null; then
                mount --bind /data/xz-mods "$CHROOT_DIR/data/xz-mods" 2>/dev/null || true
            fi
            log_line "xz-mods enabled for XDJ-XZ ($XZ_MODS_CAND -> /usr/lib/xzmods.so, modules=$XZMODS_MODULES)"
        else
            log_line "WARN: failed copying xzmods.so — continuing with stock XDJ-XZ"
            rm -f "$CHROOT_DIR/root/pdj/xzmods.so" "$CHROOT_DIR/usr/lib/xzmods.so"
        fi
    else
        log_line "xz-mods not installed (xzmods.so absent, configured modules=$XZMODS_MODULES) — running stock XDJ-XZ"
        rm -f "$CHROOT_DIR/root/pdj/xzmods.so" "$CHROOT_DIR/usr/lib/xzmods.so"
    fi
else
    # Safety guarantee: never leave or preload xz-mods inside XDJ-RX3 chroot
    rm -f "$CHROOT_DIR/root/pdj/xzmods.so" "$CHROOT_DIR/usr/lib/xzmods.so"
fi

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
if command -v readelf >/dev/null 2>&1; then
    _dfb_needed="$(readelf -d "$DFB_SYS_DIR/libdirectfb_fbdev.so" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p' | tr '\n' ' ')"
    log_line "DirectFB module installed: $DFB_SYS_DIR/libdirectfb_fbdev.so (from $DFB_SO; NEEDED: ${_dfb_needed:-unknown})"
    for _need in $_dfb_needed; do
        if [ ! -e "$CHROOT_DIR/lib/$_need" ] && [ ! -e "$CHROOT_DIR/usr/lib/$_need" ]; then
            log_line "WARN: DirectFB module requires '$_need', missing in $CHROOT_DIR/lib or usr/lib!"
        fi
    done
else
    log_line "DirectFB module installed: $DFB_SYS_DIR/libdirectfb_fbdev.so (from $DFB_SO)"
fi

rm -f /tmp/guard_LocalDBServer /tmp/req_LocalDBServer /tmp/knobshim.log /tmp/audioshim.log /tmp/fbshim-tsc.log /tmp/rx3-toolkit.log /tmp/xz-mods.log /tmp/dfbdig*.log /tmp/crash.log /tmp/rot_surface.dump /tmp/dualboot_hud_ui /tmp/dualboot_hud_ui.tmp /tmp/dualboot_menu_req /tmp/dualboot_hud_cmd /tmp/dualboot_eject_req
rm -f /data/rbp-p.log /data/edb_d.log

export EDB_BIN=/usr/bin
EDB_PID=""
if [ ! -x "$CHROOT_DIR/usr/bin/edb_streamd" ]; then
    log_line "WARN: $CHROOT_DIR/usr/bin/edb_streamd missing or not executable — USB/DB loading may fail"
else
    chroot "$CHROOT_DIR" /lib/ld-linux.so.3 /usr/bin/edb_streamd >/data/edb_d.log 2>&1 &
    EDB_PID=$!
    sleep 1
    if ! kill -0 "$EDB_PID" 2>/dev/null; then
        log_line "WARN: edb_streamd exited early (see /data/edb_d.log)"
        tail -n 10 /data/edb_d.log >> "$LAUNCH_LOG" 2>/dev/null || true
    else
        log_line "edb_streamd running (pid=$EDB_PID)"
    fi
fi

sh "$USB_WATCH" stop >/dev/null 2>&1 || true

RBP_PID=""
STOPPING=0

unmount_tree_under() {
    _root="${1%/}"
    [ -n "$_root" ] || return 0
    _mps=$(awk -v p="$_root" '$2 == p || index($2, p "/") == 1 { print $2 }' /proc/mounts 2>/dev/null | sort -r)
    for _mp in $_mps; do
        umount "$_mp" 2>/dev/null || umount -l "$_mp" 2>/dev/null || true
    done
}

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
        unmount_tree_under "$CHROOT_DIR/media/$s/sda1"
        unmount_tree_under "/media/$s/sda1"
    done
    unmount_tree_under /tmp/dualboot-extra
    unmount_tree_under "$CHROOT_DIR/data/rx3-toolkit"
    unmount_tree_under "$CHROOT_DIR/data/xz-mods"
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

BASE_LD_PRELOAD="${CRASH_SO_PRELOAD}/usr/lib/fbshim.so:/usr/lib/audioshim.so:/usr/lib/knobshim.so"
if [ "$DUALBOOT_MODEL" = "rx3" ] && [ "$RX3_TOOLKIT_ENABLED" -eq 1 ] && [ -n "$RX3_TOOLKIT_SO" ]; then
    ACTIVE_LD_PRELOAD="${BASE_LD_PRELOAD}:${RX3_TOOLKIT_SO}"
elif [ "$DUALBOOT_MODEL" = "xz" ] && [ "$XZ_MODS_ENABLED" -eq 1 ] && [ -n "$XZ_MODS_SO" ]; then
    ACTIVE_LD_PRELOAD="${BASE_LD_PRELOAD}:${XZ_MODS_SO}"
else
    ACTIVE_LD_PRELOAD="$BASE_LD_PRELOAD"
fi

start_rbp_proc() {
    _preload="$1"
    chroot "$CHROOT_DIR" env \
        HOME=/root \
        DUALBOOT_MODEL="$DUALBOOT_MODEL" \
        DUALBOOT_DEVICE="$DUALBOOT_DEVICE" \
        DFB_ROTATE="$DFB_ROTATE" \
        DFB_CONVERT_32="$DFB_CONVERT_32" \
        DFB_SCALE_MODE="$DFB_SCALE_MODE" \
        DFBARGS="${DFBARGS:-system=fbdev,no-vt,no-cursor,no-hardware,disable-module=gal}" \
        AUDIOSHIM_MIX_DECKS="$AUDIOSHIM_MIX_DECKS" \
        DUALBOOT_HUD="${DUALBOOT_HUD:-1}" \
        DUALBOOT_HUD_POS="${DUALBOOT_HUD_POS:-top-center}" \
        JOG_PPR="${JOG_PPR:-512}" \
        JOG_VERBOSE="${JOG_VERBOSE:-0}" \
        TEMPO_VERBOSE="${TEMPO_VERBOSE:-0}" \
        TOUCH_VERBOSE="${TOUCH_VERBOSE:-1}" \
        RX3_TOOLKIT_PLATFORM="prime4" \
        RX3_TOOLKIT_RUNTIME="/data/rx3-toolkit" \
        XZMODS_PLATFORM="prime4" \
        XZMODS_RUNTIME="/data/xz-mods" \
        XZMODS_MODULES="$XZMODS_MODULES" \
        XZMODS_STEMS="$XZMODS_STEMS" \
        XZMODS_THEMES="$XZMODS_THEMES" \
        XZMODS_GAMES="$XZMODS_GAMES" \
        LD_PRELOAD="$_preload" \
        /lib/ld-linux.so.3 /root/pdj/rbp $RBP_NET_FLAG </dev/null >/data/rbp-p.log 2>&1 &
    RBP_PID=$!
}

RBP_START_TS=$(date +%s 2>/dev/null || echo 0)
start_rbp_proc "$ACTIVE_LD_PRELOAD"
log_line "launched rbp (pid=$RBP_PID, net_flag=${RBP_NET_FLAG:-autoip}, ld_preload=$ACTIVE_LD_PRELOAD)"

# Start rear KEY_POWER button clean-shutdown watcher (Prime 4 / Prime GO)
POWERBTN_PID=""
if [ -x "$POWERBTN_BIN" ]; then
    nohup "$POWERBTN_BIN" >/dev/null 2>&1 &
    POWERBTN_PID=$!
    log_line "powerbtn watcher started (pid=$POWERBTN_PID, bin=$POWERBTN_BIN)"
fi

# Wait briefly for udev_usb1 FIFO to open, then start usb-watch
wait_for_rbp_fifo() {
    for _ in $(seq 1 30); do
        kill -0 "$RBP_PID" 2>/dev/null || break
        if ls -l "/proc/$RBP_PID/fd" 2>/dev/null | grep -q udev_usb1; then
            break
        fi
        sleep 0.5
    done
}
wait_for_rbp_fifo

if kill -0 "$RBP_PID" 2>/dev/null; then
    CHROOT_DIR="$CHROOT_DIR" DUALBOOT_MODEL="$DUALBOOT_MODEL" ENG2RB_BIN="$ENG2RB_BIN" sh "$USB_WATCH" start >/dev/null 2>&1 || true
    log_line "rbp alive; usb-watch started for chroot=$CHROOT_DIR"
else
    log_line "ERROR: rbp exited during startup before opening udev_usb1"
fi

# Foreground wait while rbp stays alive
RC=0
wait "$RBP_PID" || RC=$?

# Gig-safe automatic fallback: if XDJ-RX3 rbp exits early with rx3-toolkit enabled,
# retry once immediately WITHOUT rx3toolkit.so so the gig is never killed.
RBP_END_TS=$(date +%s 2>/dev/null || echo 0)
RBP_UPTIME=$((RBP_END_TS - RBP_START_TS))
BOOT_GRACE="${RX3_TOOLKIT_BOOT_GRACE:-8}"
if [ "$STOPPING" -eq 0 ] && [ "$RC" -ne 0 ] && \
   [ "$DUALBOOT_MODEL" = "rx3" ] && [ "$RX3_TOOLKIT_ENABLED" -eq 1 ] && \
   [ "${DUALBOOT_RX3_TOOLKIT_AUTO_FALLBACK:-1}" != "0" ] && \
   [ "$RBP_UPTIME" -le "$BOOT_GRACE" ]; then
    log_line "WARN: rbp exited early (code=$RC after ${RBP_UPTIME}s) with rx3-toolkit enabled — falling back to stock XDJ-RX3 without rx3toolkit.so"
    cp -f /data/rbp-p.log /data/rbp-p-rx3toolkit-crash.log 2>/dev/null || true
    RX3_TOOLKIT_ENABLED=0
    start_rbp_proc "$BASE_LD_PRELOAD"
    log_line "relaunched stock XDJ-RX3 rbp (pid=$RBP_PID, ld_preload=$BASE_LD_PRELOAD)"
    wait_for_rbp_fifo
    if kill -0 "$RBP_PID" 2>/dev/null; then
        CHROOT_DIR="$CHROOT_DIR" DUALBOOT_MODEL="$DUALBOOT_MODEL" ENG2RB_BIN="$ENG2RB_BIN" sh "$USB_WATCH" start >/dev/null 2>&1 || true
        log_line "fallback stock XDJ-RX3 alive; usb-watch ensured for chroot=$CHROOT_DIR"
    fi
    RC=0
    wait "$RBP_PID" || RC=$?
fi

# Gig-safe automatic fallback: if XDJ-XZ rbp exits early with xz-mods enabled,
# retry once immediately WITHOUT xzmods.so so the gig is never killed.
XZ_BOOT_GRACE="${XZ_MODS_BOOT_GRACE:-8}"
if [ "$STOPPING" -eq 0 ] && [ "$RC" -ne 0 ] && \
   [ "$DUALBOOT_MODEL" = "xz" ] && [ "$XZ_MODS_ENABLED" -eq 1 ] && \
   [ "${DUALBOOT_XZ_MODS_AUTO_FALLBACK:-1}" != "0" ] && \
   [ "$RBP_UPTIME" -le "$XZ_BOOT_GRACE" ]; then
    log_line "WARN: rbp exited early (code=$RC after ${RBP_UPTIME}s) with xz-mods enabled — falling back to stock XDJ-XZ without xzmods.so"
    cp -f /data/rbp-p.log /data/rbp-p-xzmods-crash.log 2>/dev/null || true
    XZ_MODS_ENABLED=0
    start_rbp_proc "$BASE_LD_PRELOAD"
    log_line "relaunched stock XDJ-XZ rbp (pid=$RBP_PID, ld_preload=$BASE_LD_PRELOAD)"
    wait_for_rbp_fifo
    if kill -0 "$RBP_PID" 2>/dev/null; then
        CHROOT_DIR="$CHROOT_DIR" DUALBOOT_MODEL="$DUALBOOT_MODEL" ENG2RB_BIN="$ENG2RB_BIN" sh "$USB_WATCH" start >/dev/null 2>&1 || true
        log_line "fallback stock XDJ-XZ alive; usb-watch ensured for chroot=$CHROOT_DIR"
    fi
    RC=0
    wait "$RBP_PID" || RC=$?
fi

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
        echo "--- tail /tmp/dfbdig.log ---"
        tail -n 20 /tmp/dfbdig.log 2>/dev/null || true
        echo "--- tail /tmp/knobshim.log ---"
        tail -n 20 /tmp/knobshim.log 2>/dev/null || true
        echo "--- tail /tmp/audioshim.log ---"
        tail -n 20 /tmp/audioshim.log 2>/dev/null || true
        echo "--- tail /tmp/fbshim-tsc.log ---"
        tail -n 20 /tmp/fbshim-tsc.log 2>/dev/null || true
        if [ -f /tmp/crash.log ]; then
            echo "--- tail /tmp/crash.log ---"
            tail -n 20 /tmp/crash.log 2>/dev/null || true
        fi
        if [ -f /tmp/rx3-toolkit.log ]; then
            echo "--- tail /tmp/rx3-toolkit.log ---"
            tail -n 20 /tmp/rx3-toolkit.log 2>/dev/null || true
        fi
        if [ -f /tmp/xz-mods.log ]; then
            echo "--- tail /tmp/xz-mods.log ---"
            tail -n 20 /tmp/xz-mods.log 2>/dev/null || true
        fi
    } >> "$LAUNCH_LOG" 2>/dev/null || true
else
    log_line "launch.sh exiting cleanly (code=0)"
fi
exit "$RC"
