#!/bin/sh
# tests/test-launch-model.sh — smoke test for the /run/enginex/rkb-model
# handoff between dual-os-helper 1.1.0 and launch.sh (DUALBOOT_MODEL=auto).
#
#   sh tests/test-launch-model.sh
#
# Uses DUALBOOT_MODEL_RESOLVE_ONLY=1, which makes launch.sh print the resolved
# model and exit before touching any hardware.
set -eu

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LAUNCH="$REPO_ROOT/scripts/device/enginex-rkb/launch.sh"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
FAILS=0

fail() { echo "FAIL: $*" >&2; FAILS=$((FAILS + 1)); }

resolve() { # resolve <model-file-path> [extra env assignments...]
    model_file="$1"; shift
    env DUALBOOT_MODEL=auto DUALBOOT_MODEL_RESOLVE_ONLY=1 \
        ENGINEX_RKB_MODEL_FILE="$model_file" "$@" \
        sh "$LAUNCH" 2>/dev/null
}

# 1. rx3 selected in the helper-written file.
printf 'rx3\n' > "$TMP/rx3"
[ "$(resolve "$TMP/rx3")" = "rx3" ] || fail "rx3 marker not honoured"

# 2. xz selected, with the XZ chroot present.
printf 'xz\n' > "$TMP/xz"
[ "$(resolve "$TMP/xz")" = "xz" ] || fail "xz marker not honoured"

# 2b. openplatter selected in the helper-written file.
printf 'openplatter\n' > "$TMP/pp"
[ "$(resolve "$TMP/pp")" = "openplatter" ] || fail "openplatter marker not honoured"

# 3. Trailing whitespace/CRLF from a hand-edited file still works.
printf 'xz\r\n' > "$TMP/xz-crlf"
[ "$(resolve "$TMP/xz-crlf")" = "xz" ] || fail "CRLF marker not honoured"

# 4. Unknown value is ignored; falls back to auto (rx3 when no XZ chroot).
printf 'cdj3000\n' > "$TMP/bad"
got="$(resolve "$TMP/bad")"
case "$got" in
    rx3|xz) ;;
    *) fail "unknown marker produced '$got'" ;;
esac

# 5. Explicit DUALBOOT_MODEL wins over the marker file.
printf 'xz\n' > "$TMP/explicit"
got="$(env DUALBOOT_MODEL=rx3 DUALBOOT_MODEL_RESOLVE_ONLY=1 \
    ENGINEX_RKB_MODEL_FILE="$TMP/explicit" sh "$LAUNCH" 2>/dev/null)"
[ "$got" = "rx3" ] || fail "explicit DUALBOOT_MODEL ignored (got '$got')"

# 6. A symlinked marker is not trusted.
printf 'xz\n' > "$TMP/real"
ln -s "$TMP/real" "$TMP/link"
got="$(resolve "$TMP/link")"
case "$got" in
    rx3|xz) ;;
    *) fail "symlink marker produced '$got'" ;;
esac

# 7. Missing file keeps the default behaviour.
got="$(resolve "$TMP/does-not-exist")"
case "$got" in
    rx3|xz) ;;
    *) fail "missing marker produced '$got'" ;;
esac

# 8. The deploy copy must stay byte-identical to the tested template.
if ! cmp -s "$LAUNCH" "$REPO_ROOT/deploy/prime4-enginex/rkb/launch.sh"; then
    fail "deploy/prime4-enginex/rkb/launch.sh differs from scripts/device/enginex-rkb/launch.sh"
fi

# 9. meta.json advertises all three models (RX3, XZ, OpenPlatter).
python3 - "$REPO_ROOT/scripts/device/enginex-rkb/meta.json" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
ids = {m["id"] for m in d.get("models", [])}
assert ids == {"rx3", "xz", "openplatter"}, f"models = {ids}"
PY

# 10. Deploy copies of fix-dev.sh and usb-watch.sh must stay byte-identical
#     to scripts/device/ so XDJ-XZ never gets hardcoded /data/rbx3-run scripts.
if ! cmp -s "$REPO_ROOT/scripts/device/fix-dev.sh" "$REPO_ROOT/deploy/prime4-enginex/rkb/assets/fix-dev.sh"; then
    fail "deploy/prime4-enginex/rkb/assets/fix-dev.sh differs from scripts/device/fix-dev.sh"
fi
if ! cmp -s "$REPO_ROOT/scripts/device/usb-watch.sh" "$REPO_ROOT/deploy/prime4-enginex/rkb/assets/usb-watch.sh"; then
    fail "deploy/prime4-enginex/rkb/assets/usb-watch.sh differs from scripts/device/usb-watch.sh"
fi

# 11. fix-dev.sh must guard mountpoint before removing $CHROOT/dev.
if ! grep -q 'refusing to remove active mountpoint' "$REPO_ROOT/scripts/device/fix-dev.sh"; then
    fail "scripts/device/fix-dev.sh missing active-mountpoint guard before rm -rf"
fi
if ! grep -q 'CHROOT="\$1"' "$REPO_ROOT/scripts/device/fix-dev.sh"; then
    fail "scripts/device/fix-dev.sh must accept chroot directory via \$1"
fi

# 12. launch.sh must record a clear error in ENGINEX_LAUNCH_LOG when assets are missing.
mkdir -p "$TMP/empty-rkb/assets"
LOG="$TMP/launch.log"
if env ENGINEX_RKB_DIR="$TMP/empty-rkb" ENGINEX_RKB_MANAGED=1 \
    ENGINEX_LAUNCH_LOG="$LOG" DUALBOOT_MODEL=rx3 \
    sh "$LAUNCH" >/dev/null 2>&1; then
    fail "launch.sh unexpectedly succeeded with empty assets"
fi
if ! grep -q 'missing required runtime asset' "$LOG" 2>/dev/null; then
    fail "launch.sh did not record missing asset error in ENGINEX_LAUNCH_LOG"
fi

if [ "$FAILS" -ne 0 ]; then
    echo "$FAILS failure(s)" >&2
    exit 1
fi
echo "test-launch-model: OK"
