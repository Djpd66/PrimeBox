#!/bin/sh
# tests/test-xz-mods.sh — contract & safety smoke tests for XDJ-XZ-only
# OpticMystic/XZ-Mods (xdj-xz-toolkit) integration on DualBoot Engine Prime4.
set -eu

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LAUNCH="$REPO_ROOT/scripts/device/enginex-rkb/launch.sh"
LAUNCH_DEPLOY="$REPO_ROOT/deploy/prime4-enginex/rkb/launch.sh"
STOP="$REPO_ROOT/scripts/device/enginex-rkb/stop.sh"
STOP_DEPLOY="$REPO_ROOT/deploy/prime4-enginex/rkb/stop.sh"
PROFILE="$REPO_ROOT/scripts/device/enginex-rkb/profile"
PROFILE_DEPLOY="$REPO_ROOT/deploy/prime4-enginex/rkb/profile"
BUILDER="$REPO_ROOT/scripts/build-xz-mods.sh"
INSTALL_SH="$REPO_ROOT/install.sh"
PKG_SH="$REPO_ROOT/scripts/package-dowgrania.sh"
BUILD_EX="$REPO_ROOT/scripts/build-enginex-prime4.sh"

FAILS=0
fail() { echo "FAIL: $*" >&2; FAILS=$((FAILS + 1)); }

# 1. Syntax checks
sh -n "$LAUNCH" || fail "launch.sh syntax error"
sh -n "$STOP" || fail "stop.sh syntax error"
bash -n "$BUILDER" || fail "build-xz-mods.sh syntax error"
sh -n "$INSTALL_SH" || fail "install.sh syntax error"
sh -n "$PKG_SH" || fail "package-dowgrania.sh syntax error"
bash -n "$BUILD_EX" || fail "build-enginex-prime4.sh syntax error"

# 2. Mirror integrity
cmp -s "$LAUNCH" "$LAUNCH_DEPLOY" || fail "launch.sh mirror out of sync"
cmp -s "$STOP" "$STOP_DEPLOY" || fail "stop.sh mirror out of sync"
cmp -s "$PROFILE" "$PROFILE_DEPLOY" || fail "profile mirror out of sync"

# 3. XDJ-XZ-only gating and LD_PRELOAD order in launch.sh
grep -q 'if \[ "\$DUALBOOT_MODEL" = "xz" \]; then' "$LAUNCH" \
    || fail "launch.sh missing strict DUALBOOT_MODEL=xz gate"
grep -q 'ACTIVE_LD_PRELOAD="\${BASE_LD_PRELOAD}:\${XZ_MODS_SO}"' "$LAUNCH" \
    || fail "launch.sh must append xzmods.so AFTER Prime 4 shims"
grep -q 'rm -f "\$CHROOT_DIR/root/pdj/xzmods.so" "\$CHROOT_DIR/usr/lib/xzmods.so"' "$LAUNCH" \
    || fail "launch.sh must clean stale xzmods.so on XDJ-RX3 / disabled"
grep -q 'DUALBOOT_XZ_MODS:-1' "$LAUNCH" \
    || fail "launch.sh missing DUALBOOT_XZ_MODS toggle"
grep -q '/data/xz-mods.off' "$LAUNCH" \
    || fail "launch.sh missing /data/xz-mods.off opt-out marker"
grep -q 'DUALBOOT_XZ_MODS_AUTO_FALLBACK' "$LAUNCH" \
    || fail "launch.sh missing gig-safe auto-fallback guard"
grep -q '/data/xz-mods' "$LAUNCH" \
    || fail "launch.sh missing internal writable /data/xz-mods runtime dir"
grep -q 'XZMODS_MODULES="\$XZMODS_MODULES"' "$LAUNCH" \
    || fail "launch.sh missing XZMODS_MODULES export to rbp"
grep -q 'unmount_tree_under "\$d/data/xz-mods"' "$STOP" \
    || fail "stop.sh missing unmount for /data/xz-mods"

# 4. Profile defaults
grep -q '^DUALBOOT_XZ_MODS=1$' "$PROFILE" \
    || fail "profile missing DUALBOOT_XZ_MODS=1"
grep -q '^DUALBOOT_XZ_MODS_AUTO_FALLBACK=1$' "$PROFILE" \
    || fail "profile missing DUALBOOT_XZ_MODS_AUTO_FALLBACK=1"

# 5. Builder script safety checks (ARM32 soft-float, no bcmp, glibc <= 2.13)
grep -q 'Tag_ABI_VFP_args: VFP registers' "$BUILDER" \
    || fail "build-xz-mods.sh missing hard-float ABI rejection"
grep -q "grep -qw 'bcmp'" "$BUILDER" \
    || fail "build-xz-mods.sh missing bcmp rejection"
grep -q 'GLIBC_2' "$BUILDER" \
    || fail "build-xz-mods.sh missing glibc version ceiling check"
grep -q 'OpticMystic/XZ-Mods' "$BUILDER" \
    || fail "build-xz-mods.sh missing OpticMystic/XZ-Mods reference"
grep -q 'OpticMystic/xdj-xz-toolkit' "$BUILDER" \
    || fail "build-xz-mods.sh missing OpticMystic/xdj-xz-toolkit reference"

# 6. No forbidden legacy naming
for f in "$BUILDER" "$LAUNCH" "$STOP" "$INSTALL_SH" "$PKG_SH" "$PROFILE" "$BUILD_EX"; do
    if grep -rniE 'primebox' "$f" >/dev/null 2>&1; then
        fail "forbidden legacy name found in $f"
    fi
done

# 7. install.sh, build-enginex-prime4.sh & package-dowgrania.sh wiring
grep -q 'build-xz-mods.sh' "$INSTALL_SH" \
    || fail "install.sh does not invoke build-xz-mods.sh"
grep -q -- '--with-xz-mods' "$INSTALL_SH" \
    || fail "install.sh missing --with-xz-mods flag"
grep -q -- '--no-xz-mods' "$INSTALL_SH" \
    || fail "install.sh missing --no-xz-mods flag"
grep -q -- '--xz-mods=' "$INSTALL_SH" \
    || fail "install.sh missing --xz-mods= flag"
grep -q 'Ktore moduly XZ-Mods zainstalowac' "$INSTALL_SH" \
    || fail "install.sh missing interactive XZ-Mods module selection prompt"
grep -q 'xzmods.so' "$BUILD_EX" \
    || fail "build-enginex-prime4.sh missing xzmods.so bundling"
grep -q 'xzmods.conf' "$BUILD_EX" \
    || fail "build-enginex-prime4.sh missing xzmods.conf bundling"
grep -q 'xzmods.so' "$PKG_SH" \
    || fail "package-dowgrania.sh missing xzmods.so reporting/docs"

# 8. CLI help + --write-config-only functional test + invalid module rejection
bash "$BUILDER" --help >/dev/null || fail "build-xz-mods.sh --help failed"
sh "$INSTALL_SH" --help | grep -q -- '--xz-mods=' \
    || fail "install.sh --help missing xz-mods options"

TMP_XZ="$(mktemp -d)"
trap 'rm -rf "$TMP_XZ"' EXIT
bash "$BUILDER" --modules=stems,themes --write-config-only --out="$TMP_XZ/xzmods.so" >/dev/null \
    || fail "build-xz-mods.sh --write-config-only failed"
[ -f "$TMP_XZ/xzmods.conf" ] || fail "xzmods.conf not generated"
grep -q '^XZMODS_MODULES=stems,themes$' "$TMP_XZ/xzmods.conf" || fail "unexpected XZMODS_MODULES in xzmods.conf"
grep -q '^XZMODS_STEMS=1$' "$TMP_XZ/xzmods.conf" || fail "expected XZMODS_STEMS=1"
grep -q '^XZMODS_THEMES=1$' "$TMP_XZ/xzmods.conf" || fail "expected XZMODS_THEMES=1"
grep -q '^XZMODS_GAMES=0$' "$TMP_XZ/xzmods.conf" || fail "expected XZMODS_GAMES=0"

if bash "$BUILDER" --modules=bogus_mod --write-config-only --out="$TMP_XZ/xzmods.so" >/dev/null 2>&1; then
    fail "build-xz-mods.sh accepted invalid module name"
fi

# 9. Native Ubuntu/Debian Linux build checks (no PowerShell/Docker dependency)
grep -q -- '--xz-rootfs=' "$INSTALL_SH" \
    || fail "install.sh does not pass --xz-rootfs= to build-xz-mods.sh"
grep -q 'arm-linux-gnueabi-' "$BUILDER" \
    || fail "build-xz-mods.sh missing arm-linux-gnueabi- Linux cross-compiler"
grep -q 'U_TIME_BITS' "$BUILDER" \
    || fail "build-xz-mods.sh missing glibc 2.13 -U_TIME_BITS guard"
grep -q 'march=armv5t' "$BUILDER" \
    || fail "build-xz-mods.sh missing -march=armv5t soft-float target"
grep -q 'mfloat-abi=soft' "$BUILDER" \
    || fail "build-xz-mods.sh missing -mfloat-abi=soft"

FAKE_SRC="$TMP_XZ/fake-toolkit"
FAKE_ROOTFS="$TMP_XZ/fake-xz-rootfs"
mkdir -p "$FAKE_SRC/vendor/tools/xz_runtime" "$FAKE_SRC/mods/audio" "$FAKE_SRC/mods/themes" "$FAKE_SRC/mods/games" "$FAKE_ROOTFS/lib"
touch "$FAKE_ROOTFS/lib/libdl.so.2" "$FAKE_ROOTFS/lib/libpthread.so.0" "$FAKE_ROOTFS/lib/libz.so.1"
printf 'void xz_hook_init(void) {}\n' > "$FAKE_SRC/vendor/tools/xz_runtime/hook.c"
printf 'void overcue_init(void) {}\n' > "$FAKE_SRC/mods/audio/overcue_stream.c"
printf 'int main(void) { return 0; }\n' > "$FAKE_SRC/mods/audio/cli_helper.c"
printf 'void theme_apply(void) {}\n' > "$FAKE_SRC/mods/themes/theme_ui.c"
printf 'void game_tick(void) {}\n' > "$FAKE_SRC/mods/games/snake_game.c"
cat > "$FAKE_SRC/vendor/tools/xz_runtime/build_hook.ps1" <<'PS1'
$cflags = "-DFOO_FROM_PS1=1 -DUSE_OVER_CUE"
$libs = "-lz -ldl -lpthread"
PS1

PLAN_STEMS="$TMP_XZ/plan_stems.json"
bash "$BUILDER" --src="$FAKE_SRC" --xz-rootfs="$FAKE_ROOTFS" --modules=stems --dry-run-plan > "$PLAN_STEMS" \
    || fail "build-xz-mods.sh --dry-run-plan (stems) failed"
python3 - "$PLAN_STEMS" <<'PY' || fail "native Linux build plan (stems) failed assertions"
import json, sys
p = json.load(open(sys.argv[1]))
core = " ".join(p["core_sources"])
opt = " ".join(p["optional_sources"])
exc = " ".join(e["path"] for e in p["excluded_sources"])
assert "hook.c" in core, f"missing hook.c in {core}"
assert "overcue_stream.c" in opt, f"missing overcue_stream.c in {opt}"
assert "cli_helper.c" not in core and "cli_helper.c" not in opt and "cli_helper.c" in exc, "main() helper not excluded"
assert "theme_ui.c" not in opt and "theme_ui.c" in exc, "themes should be excluded when --modules=stems"
assert "snake_game.c" not in opt and "snake_game.c" in exc, "games should be excluded when --modules=stems"
assert "-DFOO_FROM_PS1=1" in p["extra_defines"], f"missing parsed -D flag: {p['extra_defines']}"
assert "-lz" in p["link_libs"] and "-ldl" in p["link_libs"], f"missing rootfs libs: {p['link_libs']}"
PY

PLAN_THEMES="$TMP_XZ/plan_themes.json"
bash "$BUILDER" --src="$FAKE_SRC" --xz-rootfs="$FAKE_ROOTFS" --modules=themes --dry-run-plan > "$PLAN_THEMES" \
    || fail "build-xz-mods.sh --dry-run-plan (themes) failed"
python3 - "$PLAN_THEMES" <<'PY' || fail "native Linux build plan (themes) failed assertions"
import json, sys
p = json.load(open(sys.argv[1]))
opt = " ".join(p["optional_sources"])
assert "theme_ui.c" in opt, f"missing theme_ui.c in {opt}"
assert "overcue_stream.c" not in opt, "overcue_stream.c should be excluded when --modules=themes"
PY

if [ "$FAILS" -ne 0 ]; then
    echo "$FAILS failure(s)" >&2
    exit 1
fi
echo "test-xz-mods: OK"
