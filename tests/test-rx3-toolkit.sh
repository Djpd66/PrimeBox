#!/bin/sh
# tests/test-rx3-toolkit.sh — contract & safety smoke tests for XDJ-RX3-only
# Tratosca/rx3-toolkit integration on DualBoot Engine Prime4.
set -eu

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LAUNCH="$REPO_ROOT/scripts/device/enginex-rkb/launch.sh"
LAUNCH_DEPLOY="$REPO_ROOT/deploy/prime4-enginex/rkb/launch.sh"
BUILDER="$REPO_ROOT/scripts/build-rx3-toolkit.sh"
INSTALL_SH="$REPO_ROOT/install.sh"
PKG_SH="$REPO_ROOT/scripts/package-dowgrania.sh"
PROFILE="$REPO_ROOT/scripts/device/enginex-rkb/profile"

FAILS=0
fail() { echo "FAIL: $*" >&2; FAILS=$((FAILS + 1)); }

# 1. Syntax checks
sh -n "$LAUNCH" || fail "launch.sh syntax error"
bash -n "$BUILDER" || fail "build-rx3-toolkit.sh syntax error"
sh -n "$INSTALL_SH" || fail "install.sh syntax error"
sh -n "$PKG_SH" || fail "package-dowgrania.sh syntax error"

# 2. Mirror integrity
cmp -s "$LAUNCH" "$LAUNCH_DEPLOY" || fail "launch.sh mirror out of sync"

# 3. XDJ-RX3-only gating and LD_PRELOAD order in launch.sh
grep -q 'if \[ "\$DUALBOOT_MODEL" = "rx3" \]; then' "$LAUNCH" \
    || fail "launch.sh missing strict DUALBOOT_MODEL=rx3 gate"
grep -q 'ACTIVE_LD_PRELOAD="\${BASE_LD_PRELOAD}:\${RX3_TOOLKIT_SO}"' "$LAUNCH" \
    || fail "launch.sh must append rx3toolkit.so AFTER Prime 4 shims"
grep -q 'rm -f "\$CHROOT_DIR/root/pdj/rx3toolkit.so" "\$CHROOT_DIR/usr/lib/rx3toolkit.so"' "$LAUNCH" \
    || fail "launch.sh must clean stale rx3toolkit.so on XDJ-XZ / disabled"
grep -q 'DUALBOOT_RX3_TOOLKIT:-1' "$LAUNCH" \
    || fail "launch.sh missing DUALBOOT_RX3_TOOLKIT toggle"
grep -q '/data/rx3-toolkit.off' "$LAUNCH" \
    || fail "launch.sh missing /data/rx3-toolkit.off opt-out marker"
grep -q 'DUALBOOT_RX3_TOOLKIT_AUTO_FALLBACK' "$LAUNCH" \
    || fail "launch.sh missing gig-safe auto-fallback guard"
grep -q '/data/rx3-toolkit' "$LAUNCH" \
    || fail "launch.sh missing internal writable /data/rx3-toolkit runtime dir"

# 4. Profile defaults
grep -q '^DUALBOOT_RX3_TOOLKIT=1$' "$PROFILE" \
    || fail "profile missing DUALBOOT_RX3_TOOLKIT=1"
grep -q '^DUALBOOT_RX3_TOOLKIT_AUTO_FALLBACK=1$' "$PROFILE" \
    || fail "profile missing DUALBOOT_RX3_TOOLKIT_AUTO_FALLBACK=1"

# 5. Builder script safety checks (ARM32 soft-float, no bcmp, glibc <= 2.13)
grep -q 'Tag_ABI_VFP_args: VFP registers' "$BUILDER" \
    || fail "build-rx3-toolkit.sh missing hard-float ABI rejection"
grep -q "grep -qw 'bcmp'" "$BUILDER" \
    || fail "build-rx3-toolkit.sh missing bcmp rejection"
grep -q 'GLIBC_2' "$BUILDER" \
    || fail "build-rx3-toolkit.sh missing glibc version ceiling check"
grep -q 'Tratosca/rx3-toolkit' "$BUILDER" \
    || fail "build-rx3-toolkit.sh missing upstream repo reference"

# 6. No forbidden legacy naming
for f in "$BUILDER" "$LAUNCH" "$INSTALL_SH" "$PKG_SH" "$PROFILE"; do
    if grep -rniE 'primebox' "$f" >/dev/null 2>&1; then
        fail "forbidden legacy name found in $f"
    fi
done

# 7. install.sh & package-dowgrania.sh wiring
grep -q 'build-rx3-toolkit.sh' "$INSTALL_SH" \
    || fail "install.sh does not invoke build-rx3-toolkit.sh"
grep -q -- '--no-rx3-toolkit' "$INSTALL_SH" \
    || fail "install.sh missing --no-rx3-toolkit flag"
grep -q -- '--with-rx3-toolkit' "$INSTALL_SH" \
    || fail "install.sh missing --with-rx3-toolkit flag"
grep -q 'rx3toolkit.so' "$PKG_SH" \
    || fail "package-dowgrania.sh missing rx3toolkit.so reporting/docs"

# 8. Simulated CLI help & --optional behavior on missing tools
bash "$BUILDER" --help >/dev/null || fail "build-rx3-toolkit.sh --help failed"
sh "$INSTALL_SH" --help | grep -q -- '--with-rx3-toolkit' \
    || fail "install.sh --help missing rx3-toolkit options"

# 9. Verify usb-watch.sh preserves top-level RX3_STEMS/ & RX3_RUNTIME/ in shadow view
USBW="$REPO_ROOT/scripts/device/usb-watch.sh"
grep -q '\[ "\$name" = "PIONEER" \] && continue' "$USBW" \
    || fail "usb-watch.sh shadow view may drop non-PIONEER top-level folders (RX3_STEMS/RX3_RUNTIME)"

if [ "$FAILS" -ne 0 ]; then
    echo "$FAILS failure(s)" >&2
    exit 1
fi
echo "test-rx3-toolkit: OK"
