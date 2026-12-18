#!/bin/sh
# install-bundle-on-deck.sh — run this ON the Denon Prime 4 as root.
#
# Windows/WinSCP workflow: copy these files to /data in BINARY mode and do
# NOT extract them on Windows (the rootfs tarballs contain symlinks):
#
#   /data/prime4-enginex-rkb.tar.gz
#   /data/rbx3-run.tar.gz
#   /data/xz-run.tar.gz
#   /data/install-bundle-on-deck.sh
#
# Then, over SSH:
#
#   ssh root@<DECK_IP> 'sh /data/install-bundle-on-deck.sh'
#
# The script extracts both chroots (preserving symlinks and ownership), the
# rkb bundle, fixes permissions (0:0, launch.sh/stop.sh 0755) and validates
# the Dual Boot Switch contract.
set -eu

DATA_DIR="${1:-/data}"
RKB_TAR="$DATA_DIR/prime4-enginex-rkb.tar.gz"
RX3_TAR="$DATA_DIR/rbx3-run.tar.gz"
XZ_TAR="$DATA_DIR/xz-run.tar.gz"
RKB_DIR="/data/enginex/rkb"
RX3_DIR="/data/rbx3-run"
XZ_DIR="/data/xz-run"

log() { printf '[install] %s\n' "$*"; }
warn() { printf '[install][WARN] %s\n' "$*" >&2; }
die() { printf '[install][ERROR] %s\n' "$*" >&2; exit 1; }

[ "$(id -u)" -eq 0 ] || die "run as root (ssh root@<DECK_IP>)"
[ -f "$RKB_TAR" ] || die "missing $RKB_TAR — copy it from deploy/prime4-enginex/"

if [ -f "$RX3_TAR" ]; then
    log "extracting $(basename "$RX3_TAR") -> $RX3_DIR"
    mkdir -p "$RX3_DIR"
    tar -xzpf "$RX3_TAR" -C "$RX3_DIR"
else
    warn "$RX3_TAR not found — the XDJ-RX3 model will not start"
fi

if [ -f "$XZ_TAR" ]; then
    log "extracting $(basename "$XZ_TAR") -> $XZ_DIR"
    mkdir -p "$XZ_DIR"
    tar -xzpf "$XZ_TAR" -C "$XZ_DIR"
else
    warn "$XZ_TAR not found — the XDJ-XZ model will not start"
fi

log "extracting $(basename "$RKB_TAR") -> $RKB_DIR"
mkdir -p "$RKB_DIR"
tar -xzpf "$RKB_TAR" -C "$RKB_DIR"

log "fixing ownership and permissions"
chown -R 0:0 "$RKB_DIR" 2>/dev/null || true
[ -d "$RX3_DIR" ] && chown -R 0:0 "$RX3_DIR" 2>/dev/null || true
[ -d "$XZ_DIR" ] && chown -R 0:0 "$XZ_DIR" 2>/dev/null || true

chmod 0755 "$RKB_DIR" 2>/dev/null || true
chmod 0755 "$RKB_DIR/launch.sh" "$RKB_DIR/stop.sh" 2>/dev/null || true
chmod 0644 "$RKB_DIR/meta.json" "$RKB_DIR/profile" 2>/dev/null || true
if [ -d "$RKB_DIR/assets" ]; then
    chmod 0755 "$RKB_DIR/assets" 2>/dev/null || true
    find "$RKB_DIR/assets" -type f -exec chmod 0755 {} \; 2>/dev/null || true
fi

if [ -f "$RX3_DIR/lib/ld-linux.so.3" ]; then
    log "XDJ-RX3 chroot ready: $RX3_DIR"
else
    warn "XDJ-RX3 chroot incomplete: $RX3_DIR/lib/ld-linux.so.3 missing"
fi
if [ -f "$XZ_DIR/lib/ld-linux.so.3" ]; then
    log "XDJ-XZ chroot ready: $XZ_DIR"
else
    warn "XDJ-XZ chroot incomplete: $XZ_DIR/lib/ld-linux.so.3 missing"
fi

if command -v enginex-rkb-switch >/dev/null 2>&1; then
    enginex-rkb-switch validate || warn "enginex-rkb-switch validate failed (check /data/enginex/rkb)"
fi

log "Done."
log "Control Center -> Dual Boot now offers EngineX / XDJ-RX3 / XDJ-XZ."
log "Remove the tarballs from $DATA_DIR when you no longer need them."
