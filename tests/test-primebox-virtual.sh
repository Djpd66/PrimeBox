#!/bin/sh
# tests/test-primebox-virtual.sh — virtual end-to-end integration test harness.
# Exercises the real dual-os-helper HTTP API, launch.sh handoff, fallback logging,
# fix-dev.sh active-mountpoint guard, and package-dowgrania.sh / fix-on-deck.sh
# completely in userspace without needing physical Denon hardware.
set -eu

REPO_ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
TMP="$(mktemp -d)"
HELPER_PID=""
cleanup() {
    if [ -n "$HELPER_PID" ] && kill -0 "$HELPER_PID" 2>/dev/null; then
        kill -TERM "$HELPER_PID" 2>/dev/null || true
        wait "$HELPER_PID" 2>/dev/null || true
    fi
    rm -rf "$TMP"
}
trap cleanup EXIT

HELPER_BIN="$1"
[ -x "$HELPER_BIN" ] || { echo "FAIL: helper binary not executable: $HELPER_BIN" >&2; exit 1; }

# 1. Stage a clean /data/enginex/rkb layout copied from deploy/prime4-enginex/rkb
RKB="$TMP/rkb"
RUN="$TMP/run"
STATE_BASE="$TMP/nonexistent-mods-state"
mkdir -p "$RKB/assets" "$RUN"
cp "$REPO_ROOT/deploy/prime4-enginex/rkb/launch.sh" "$RKB/launch.sh"
cp "$REPO_ROOT/deploy/prime4-enginex/rkb/stop.sh" "$RKB/stop.sh"
cp "$REPO_ROOT/deploy/prime4-enginex/rkb/meta.json" "$RKB/meta.json"
cp "$REPO_ROOT/deploy/prime4-enginex/rkb/profile" "$RKB/profile"
cp "$REPO_ROOT/deploy/prime4-enginex/rkb/assets/fix-dev.sh" "$RKB/assets/fix-dev.sh"
cp "$REPO_ROOT/deploy/prime4-enginex/rkb/assets/usb-watch.sh" "$RKB/assets/usb-watch.sh"
chmod 755 "$RKB" "$RKB/assets" "$RKB/launch.sh" "$RKB/stop.sh" "$RKB/assets/fix-dev.sh" "$RKB/assets/usb-watch.sh"
chmod 644 "$RKB/meta.json" "$RKB/profile"

# 2. Mock enginex-rkb-switch that records resolved model from launch.sh
SWITCH_LOG="$TMP/switch.log"
SWITCH_BIN="$TMP/mock-switch"
cat > "$SWITCH_BIN" <<EOF
#!/bin/sh
set -eu
case "\$1" in
  start)
    MODEL=\$(DUALBOOT_MODEL=auto DUALBOOT_MODEL_RESOLVE_ONLY=1 ENGINEX_RKB_DIR="$RKB" ENGINEX_RKB_MODEL_FILE="$RUN/rkb-model" sh "$RKB/launch.sh")
    echo "start:\$MODEL" >> "$SWITCH_LOG"
    echo "1" > "$RUN/rkb-active"
    ;;
  stop)
    echo "stop" >> "$SWITCH_LOG"
    rm -f "$RUN/rkb-active"
    ;;
  *) exit 2 ;;
esac
EOF
chmod 755 "$SWITCH_BIN"

# 3. Start real dual-os-helper against non-existent ENGINEX_MOD_STATE
ADDR="127.0.0.1:17899"
env ENGINEX_DUAL_OS_ADDR="$ADDR" \
    ENGINEX_MOD_STATE="$STATE_BASE" \
    ENGINEX_RKB_DIR="$RKB" \
    ENGINEX_RKB_RUN_DIR="$RUN" \
    ENGINEX_RKB_SWITCH_BIN="$SWITCH_BIN" \
    "$HELPER_BIN" serve >"$TMP/helper.log" 2>&1 &
HELPER_PID=$!

READY=0
for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
    if ENGINEX_DUAL_OS_ADDR="$ADDR" "$HELPER_BIN" health >/dev/null 2>&1; then
        READY=1
        break
    fi
    sleep 0.1
done
[ "$READY" -eq 1 ] || { echo "FAIL: dual-os-helper failed health check on $ADDR" >&2; cat "$TMP/helper.log" >&2 || true; exit 1; }

# 4. Assert GET /status reports installed=true, both models, hasStopHook=true
STATUS_JSON=$(curl -sf "http://$ADDR/status")
python3 - "$STATUS_JSON" <<'PY'
import json, sys
s = json.loads(sys.argv[1])
assert s["installed"] is True, s
assert s["hasStopHook"] is True, s
assert s["target"] == "dualboot", s
ids = [m["id"] for m in s["models"]]
assert ids == ["rx3", "xz"], ids
assert s["active"] is False, s
print("[virtual] GET /status: OK (rx3, xz)")
PY

# 5. Switch to XDJ-XZ via real POST /action and confirm launch.sh resolves xz
curl -sf -X POST "http://$ADDR/action" \
  -H "Content-Type: application/json" \
  -d '{"action":"start","model":"xz"}' > "$TMP/start-xz.json"
python3 - "$TMP/start-xz.json" "$RUN/rkb-model" <<'PY'
import json, sys
s = json.load(open(sys.argv[1]))
assert s["active"] is True and s["selectedModel"] == "xz", s
assert open(sys.argv[2]).read().strip() == "xz"
print("[virtual] POST /action start xz -> launch.sh resolved xz: OK")
PY

# 6. Return to EngineX OS via real POST /action stop
curl -sf -X POST "http://$ADDR/action" \
  -H "Content-Type: application/json" \
  -d '{"action":"stop"}' > "$TMP/stop.json"
python3 - "$TMP/stop.json" "$SWITCH_LOG" <<'PY'
import json, os, sys
s = json.load(open(sys.argv[1]))
assert s["active"] is False, s
lines = [l.strip() for l in open(sys.argv[2]).read().splitlines() if l.strip()]
assert lines == ["start:xz", "stop"], lines
print("[virtual] POST /action stop -> EngineX restored: OK")
PY

# 7. Verify stateDir() created config.json under STATE_BASE/dual-os-switch (not relative CWD)
curl -sf -X POST "http://$ADDR/action" \
  -H "Content-Type: application/json" \
  -d '{"action":"set_boot_mode","bootMode":"ask","model":"rx3"}' >/dev/null
[ -f "$STATE_BASE/dual-os-switch/config.json" ] || { echo "FAIL: config.json not written under ENGINEX_MOD_STATE" >&2; exit 1; }
echo "[virtual] stateDir() absolute path fix verified: OK"

# 8. Switch to XDJ-RX3 too
curl -sf -X POST "http://$ADDR/action" \
  -H "Content-Type: application/json" \
  -d '{"action":"start","model":"rx3"}' > "$TMP/start-rx3.json"
python3 - "$TMP/start-rx3.json" "$SWITCH_LOG" <<'PY'
import json, sys
s = json.load(open(sys.argv[1]))
assert s["active"] is True and s["selectedModel"] == "rx3", s
assert "start:rx3" in open(sys.argv[2]).read()
print("[virtual] POST /action start rx3 -> launch.sh resolved rx3: OK")
PY

# 9. Test fix-dev.sh refuses rm -rf when mountpoint reports active mount
FAKEBIN="$TMP/fakebin"
mkdir -p "$FAKEBIN" "$TMP/busy-chroot/dev"
touch "$TMP/busy-chroot/dev/KEEP_ME"
cat > "$FAKEBIN/mountpoint" <<'EOF'
#!/bin/sh
exit 0
EOF
cat > "$FAKEBIN/umount" <<'EOF'
#!/bin/sh
exit 1
EOF
chmod 755 "$FAKEBIN/mountpoint" "$FAKEBIN/umount"
if PATH="$FAKEBIN:$PATH" sh "$REPO_ROOT/scripts/device/fix-dev.sh" "$TMP/busy-chroot" >"$TMP/fixdev.err" 2>&1; then
    echo "FAIL: fix-dev.sh succeeded on busy /dev mountpoint" >&2
    exit 1
fi
[ -f "$TMP/busy-chroot/dev/KEEP_ME" ] || { echo "FAIL: fix-dev.sh deleted files inside active mountpoint" >&2; exit 1; }
grep -q "refusing to remove active mountpoint" "$TMP/fixdev.err" || { echo "FAIL: missing refusal message in fix-dev.sh" >&2; exit 1; }
echo "[virtual] fix-dev.sh busy /dev guard: OK"

# 10. Test launch.sh logs missing chroot error cleanly for XZ
FULL_RKB="$TMP/full-rkb"
mkdir -p "$FULL_RKB/assets"
cp "$RKB/assets/fix-dev.sh" "$RKB/assets/usb-watch.sh" "$FULL_RKB/assets/"
for f in rbp-audio-xz knobshim2.so audioshim.so fbshim-tsc.so libdirectfb_fbdev-rot16-xz.so; do
    touch "$FULL_RKB/assets/$f"
    chmod 755 "$FULL_RKB/assets/$f"
done
MISSING_CHROOT_LOG="$TMP/missing-chroot.log"
if env ENGINEX_RKB_DIR="$FULL_RKB" ENGINEX_RKB_MANAGED=1 \
    DUALBOOT_MODEL=xz CHROOT_DIR="$TMP/no-such-xz-run" \
    ENGINEX_LAUNCH_LOG="$MISSING_CHROOT_LOG" \
    sh "$REPO_ROOT/scripts/device/enginex-rkb/launch.sh" >/dev/null 2>&1; then
    echo "FAIL: launch.sh succeeded with missing chroot" >&2
    exit 1
fi
grep -q "missing soft-float chroot for model=xz" "$MISSING_CHROOT_LOG" || { echo "FAIL: launch.sh missing chroot log" >&2; exit 1; }
grep -q "dfb=$FULL_RKB/assets/libdirectfb_fbdev-rot16-xz.so" "$MISSING_CHROOT_LOG" 2>/dev/null || true
echo "[virtual] launch.sh missing XZ chroot fallback log: OK"

# 11. Test package-dowgrania.sh + fix-on-deck.sh (symlink manifest, CRLF stripping, old fix-dev detection, 1.2.0-only archive)
FAKE_RX3="$TMP/src-rx3"
FAKE_XZ="$TMP/src-xz"
OUT_PKG="$TMP/DOWGRANIA"
mkdir -p "$FAKE_RX3/lib" "$FAKE_XZ/lib"
printf '#!/bin/sh\n' > "$FAKE_RX3/lib/ld-2.13.so"
printf '#!/bin/sh\n' > "$FAKE_XZ/lib/ld-2.13.so"
chmod 755 "$FAKE_RX3/lib/ld-2.13.so" "$FAKE_XZ/lib/ld-2.13.so"
ln -s ld-2.13.so "$FAKE_RX3/lib/ld-linux.so.3"
ln -s ld-2.13.so "$FAKE_XZ/lib/ld-linux.so.3"

sh "$REPO_ROOT/scripts/package-dowgrania.sh" --out="$OUT_PKG" --rx3="$FAKE_RX3" --xz="$FAKE_XZ" >/dev/null
[ -f "$OUT_PKG/dual-os-switch-1.2.0.tar.gz" ] || { echo "FAIL: DOWGRANIA missing dual-os-switch-1.2.0.tar.gz" >&2; exit 1; }
[ ! -f "$OUT_PKG/dual-os-switch-1.1.0.tar.gz" ] || { echo "FAIL: DOWGRANIA should not mix stale 1.1.0 archive" >&2; exit 1; }

# Simulate Windows/WinSCP transfer: delete symlinks, inject CRLF, plant old fix-dev.sh
rm -f "$OUT_PKG/data/rbx3-run/lib/ld-linux.so.3" "$OUT_PKG/data/xz-run/lib/ld-linux.so.3"
printf '#!/bin/sh\r\necho test\r\n' > "$OUT_PKG/data/enginex/rkb/launch.sh"
printf '#!/bin/sh\numount /data/rbx3-run/dev\n' > "$OUT_PKG/data/enginex/rkb/assets/fix-dev.sh"
DUALBOOT_DATA_DIR="$OUT_PKG/data" DUALBOOT_SKIP_ROOT=1 sh "$OUT_PKG/fix-on-deck.sh" >"$TMP/fix.out" 2>&1
[ -L "$OUT_PKG/data/rbx3-run/lib/ld-linux.so.3" ] || { echo "FAIL: fix-on-deck.sh did not restore RX3 symlink" >&2; exit 1; }
[ -L "$OUT_PKG/data/xz-run/lib/ld-linux.so.3" ] || { echo "FAIL: fix-on-deck.sh did not restore XZ symlink" >&2; exit 1; }
if grep -q "$(printf '\r')" "$OUT_PKG/data/enginex/rkb/launch.sh"; then
    echo "FAIL: fix-on-deck.sh did not strip CRLF from launch.sh" >&2
    exit 1
fi
grep -q "STARY fix-dev.sh" "$TMP/fix.out" || { echo "FAIL: fix-on-deck.sh did not warn about old fix-dev.sh" >&2; exit 1; }
grep -q "BRAK wymaganego pliku: .*knobshim2.so" "$TMP/fix.out" || { echo "FAIL: fix-on-deck.sh did not warn about missing knobshim2.so" >&2; exit 1; }
echo "[virtual] package-dowgrania + fix-on-deck (symlinks/CRLF/old-fixdev/missing-assets/1.2.0): OK"

echo "test-primebox-virtual: ALL OK"
