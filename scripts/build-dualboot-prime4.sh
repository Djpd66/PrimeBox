#!/usr/bin/env bash
# =============================================================================
# build-dualboot-prime4.sh — Single-command Ubuntu builder for DualBoot Engine Prime4 (Prime 4 / GO)
#
# Typical workflow:
#   1) One-time root setup (installs ONLY missing Ubuntu packages + caches offline
#      Rust crates & DirectFB source so isolated non-root agents can build offline):
#        sudo ./scripts/build-dualboot-prime4.sh --install-deps
#
#   2) Isolated / non-root / single-command build (auto-checks deps & builds):
#        ./scripts/build-dualboot-prime4.sh --target=prime4
#
#   Or run once as root without flags to install missing deps AND build at once:
#        sudo ./scripts/build-dualboot-prime4.sh
#
# Options:
#   --install-deps       Check dependencies and install missing ones (needs root),
#                        plus vendor Cargo crates & cache DirectFB 1.4.16 source
#   --check              Only check dependencies and exit 0 (ok) or 1 (missing)
#   --no-install         Do not run apt-get even if root
#   --target=NAME        prime4 (JC11, default), primego (JP11), or all
#   --rx3=PATH           Path to extracted XDJ-RX3 rootfs (auto-detected)
#   --xz=PATH            Path to extracted XDJ-XZ rootfs (auto-detected)
#   --upd=PATH           Path to XDJ-RX3 .UPD firmware file (optional)
#   --upd-xz=PATH        Path to XDJ-XZ .UPD firmware file (optional)
#   --key=PATH           Path to keys/aes256.key (default: keys/aes256.key)
#   --key-xz=PATH        Path to keys/xz-aes256.key (default: keys/xz-aes256.key)
#   --directfb-src=PATH  Path to DirectFB 1.4.16 source tree (optional)
#   --skip-directfb      Skip building libdirectfb_fbdev.so
#   -h, --help           Show this help
# =============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
CACHE_DIR="$REPO_ROOT/.cache"

TARGET="prime4"
MODE="auto"          # auto | install-deps | check
NO_INSTALL=0
SKIP_DIRECTFB=0
RX3_ROOTFS="${RX3_ROOTFS:-}"
XZ_ROOTFS="${XZ_ROOTFS:-}"
UPD_PATH="${UPD_PATH:-}"
UPD_XZ_PATH="${UPD_XZ_PATH:-}"
KEY_PATH="${KEY_PATH:-$REPO_ROOT/keys/aes256.key}"
KEY_XZ_PATH="${KEY_XZ_PATH:-$REPO_ROOT/keys/xz-aes256.key}"
DIRECTFB_SRC="${DIRECTFB_SRC:-}"

for arg in "$@"; do
  case "$arg" in
    --install-deps)      MODE="install-deps" ;;
    --check)             MODE="check" ;;
    --no-install)        NO_INSTALL=1 ;;
    --skip-directfb)     SKIP_DIRECTFB=1 ;;
    --target=*)          TARGET="${arg#*=}" ;;
    --rx3=*)             RX3_ROOTFS="${arg#*=}" ;;
    --xz=*)              XZ_ROOTFS="${arg#*=}" ;;
    --upd=*)             UPD_PATH="${arg#*=}" ;;
    --upd-xz=*)          UPD_XZ_PATH="${arg#*=}" ;;
    --key=*)             KEY_PATH="${arg#*=}" ;;
    --key-xz=*)          KEY_XZ_PATH="${arg#*=}" ;;
    --directfb-src=*)    DIRECTFB_SRC="${arg#*=}" ;;
    -h|--help)
      sed -n '2,31p' "$0" | sed 's/^# \?//'
      exit 0
      ;;
    *)
      echo "Unknown option: $arg" >&2
      exit 2
      ;;
  esac
done

case "$TARGET" in
  prime4|JC11|jc11)    TARGET="prime4" ;;
  primego|JP11|jp11)   TARGET="primego" ;;
  all)                 TARGET="all" ;;
  *)
    echo "Invalid --target='$TARGET'. Expected prime4, primego, or all." >&2
    exit 2
    ;;
esac

log()  { printf '[dualboot] %s\n' "$*"; }
warn() { printf '[dualboot][WARN] %s\n' "$*" >&2; }
err()  { printf '[dualboot][ERROR] %s\n' "$*" >&2; }

# -----------------------------------------------------------------------------
# Pinned DirectFB 1.4.0 source (matches Pioneer XDJ-RX3 / XDJ-XZ stock ABI)
#
# tools/build-directfb/directfb-1.4.0-fbdev.diff is generated against this exact
# tag (DIRECTFB_1_4_0, ABI=9, _CSAID_NUM=0x10, no FusionObject in
# CoreSurfaceBuffer, libdirectfb-1.4.so.0 / directfb-1.4-0).
# -----------------------------------------------------------------------------
DIRECTFB_REPO="https://github.com/Distrotech/DirectFB.git"
DIRECTFB_BRANCH="DIRECTFB_1_4_0"
DIRECTFB_COMMIT="243d71d1cfa67ab3963590fe39b25d93a53333dc"

ensure_directfb_cache() {
  local d="$CACHE_DIR/directfb-1.4.0"
  if [ -d "$d/.git" ] \
     && [ "$(git -C "$d" rev-parse HEAD 2>/dev/null)" = "$DIRECTFB_COMMIT" ]; then
    # Drop generated/ignored leftovers (ltmain.sh, Makefiles, config.status)
    # so a stale broken symlink cannot poison the build.
    git -C "$d" clean -fdxq 2>/dev/null || true
    if [ -z "$(git -C "$d" status --porcelain 2>/dev/null)" ]; then
      return 0
    fi
  fi
  command -v git >/dev/null 2>&1 || return 1
  rm -rf "$d"
  mkdir -p "$CACHE_DIR"
  log "Cloning DirectFB branch $DIRECTFB_BRANCH (pinned $DIRECTFB_COMMIT) into $d ..."
  if ! git clone --depth 1 --branch "$DIRECTFB_BRANCH" "$DIRECTFB_REPO" "$d" 2>/dev/null; then
    rm -rf "$d"
    return 1
  fi
  if [ "$(git -C "$d" rev-parse HEAD 2>/dev/null)" != "$DIRECTFB_COMMIT" ]; then
    if ! git -C "$d" fetch --depth 1 origin "$DIRECTFB_COMMIT" 2>/dev/null \
       || ! git -C "$d" checkout -q FETCH_HEAD; then
      warn "DirectFB commit $DIRECTFB_COMMIT is not available from $DIRECTFB_REPO"
      rm -rf "$d"
      return 1
    fi
  fi
  chmod -R a+rX "$d" 2>/dev/null || true
  return 0
}

# Ensure common user toolchains (e.g. ~/.cargo/bin) are visible
export PATH="$HOME/.cargo/bin:/usr/local/cargo/bin:$PATH"

# -----------------------------------------------------------------------------
# 1. Dependency checking (respects already-installed binaries/packages)
# -----------------------------------------------------------------------------
has_dpkg() {
  command -v dpkg-query >/dev/null 2>&1 &&
    dpkg-query -W -f='${Status}' "$1" 2>/dev/null | grep -q '^install ok installed$'
}

MISSING_PKGS=()

check_cmd_or_pkg() {
  local cmd="$1"
  local pkg="$2"
  local label="${3:-$1}"
  if command -v "$cmd" >/dev/null 2>&1; then
    printf '  [OK]      %-28s (%s)\n' "$label" "$(command -v "$cmd")"
  else
    printf '  [MISSING] %-28s -> apt package: %s\n' "$label" "$pkg"
    MISSING_PKGS+=("$pkg")
  fi
}

check_pkg_only() {
  local pkg="$1"
  local check_file="${2:-}"
  if { [ -n "$check_file" ] && [ -e "$check_file" ]; } || has_dpkg "$pkg"; then
    printf '  [OK]      %-28s (package %s)\n' "$pkg" "$pkg"
  else
    printf '  [MISSING] %-28s -> apt package: %s\n' "$pkg" "$pkg"
    MISSING_PKGS+=("$pkg")
  fi
}

check_dependencies() {
  MISSING_PKGS=()
  log "Checking Ubuntu build dependencies..."

  check_cmd_or_pkg arm-linux-gnueabi-gcc     gcc-arm-linux-gnueabi     "ARM soft-float C compiler"
  check_cmd_or_pkg arm-linux-gnueabi-objdump binutils-arm-linux-gnueabi "ARM binutils"
  check_pkg_only   libc6-dev-armel-cross     "/usr/arm-linux-gnueabi/include/stdio.h"
  check_cmd_or_pkg gcc                       gcc                       "Host C compiler"
  check_cmd_or_pkg g++                       g++                       "Host C++ compiler (fluxcomp)"
  check_cmd_or_pkg make                      make                      "GNU Make"
  check_cmd_or_pkg cargo                     cargo                     "Rust Cargo"
  check_cmd_or_pkg rustc                     rustc                     "Rust compiler"
  check_cmd_or_pkg python3                   python3                   "Python 3"
  check_cmd_or_pkg patchelf                  patchelf                  "patchelf"
  check_cmd_or_pkg patch                     patch                     "patch (DirectFB)"
  check_cmd_or_pkg 7z                        p7zip-full                "7-Zip (ISO extraction)"
  check_cmd_or_pkg unzip                     unzip                     "unzip"
  check_cmd_or_pkg bzip2                     bzip2                     "bzip2"
  check_cmd_or_pkg openssl                   openssl                   "openssl"
  check_cmd_or_pkg autoconf                  autoconf                  "autoconf (DirectFB)"
  check_cmd_or_pkg automake                  automake                  "automake (DirectFB)"
  check_cmd_or_pkg libtoolize                libtool                   "libtool (DirectFB)"
  check_cmd_or_pkg pkg-config                pkg-config                "pkg-config"
  check_cmd_or_pkg git                       git                       "git"
  check_cmd_or_pkg curl                      curl                      "curl"
  check_cmd_or_pkg file                      file                      "file"
  check_pkg_only   linux-libc-dev            "/usr/include/sound/asequencer.h"

  # Deduplicate MISSING_PKGS cleanly
  if [ "${#MISSING_PKGS[@]}" -gt 0 ]; then
    mapfile -t MISSING_PKGS < <(printf '%s\n' "${MISSING_PKGS[@]}" | awk '!seen[$0]++')
  fi
}

install_missing_dependencies() {
  if [ "${#MISSING_PKGS[@]}" -eq 0 ]; then
    log "All required dependencies are already installed."
    return 0
  fi

  if [ "$(id -u)" -ne 0 ]; then
    err "Missing packages: ${MISSING_PKGS[*]}"
    err "Run once as root to install missing dependencies:"
    err "  sudo $0 --install-deps"
    return 1
  fi

  if ! command -v apt-get >/dev/null 2>&1; then
    err "apt-get not found; please install manually: ${MISSING_PKGS[*]}"
    return 1
  fi

  log "Installing missing packages: ${MISSING_PKGS[*]}"
  DEBIAN_FRONTEND=noninteractive apt-get update
  DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends "${MISSING_PKGS[@]}"
}

prepare_offline_cache() {
  mkdir -p "$CACHE_DIR"

  # 1) Pre-vendor Cargo crates for rx3dec so isolated/offline non-root builds work
  if command -v cargo >/dev/null 2>&1 && [ ! -d "$CACHE_DIR/vendor" ]; then
    log "Caching Rust crates for tools/rx3dec into .cache/vendor ..."
    if (cd "$REPO_ROOT/tools/rx3dec" && cargo vendor "$CACHE_DIR/vendor" > "$CACHE_DIR/cargo-vendor.toml" 2>/dev/null); then
      chmod -R a+rX "$CACHE_DIR/vendor" "$CACHE_DIR/cargo-vendor.toml" 2>/dev/null || true
      log "Rust crates vendored cleanly into .cache/vendor."
    else
      warn "Could not vendor Rust crates (no internet or crates not cached); non-offline cargo will still work if online."
      rm -rf "$CACHE_DIR/vendor" "$CACHE_DIR/cargo-vendor.toml"
    fi
  fi

  # 2) Cache DirectFB 1.4 source tree at the pinned commit for offline builds
  if [ "$SKIP_DIRECTFB" -eq 0 ]; then
    if ensure_directfb_cache; then
      log "DirectFB 1.4 cached cleanly."
    else
      warn "Could not cache DirectFB branch $DIRECTFB_BRANCH (offline?); skipping cache."
    fi
  fi

  # 3) DirectFB 1.4.0 has no .flux files; only build fluxcomp if a newer tree needs it
  if [ "$SKIP_DIRECTFB" -eq 0 ] && [ -d "$CACHE_DIR/directfb-1.4.0" ]; then
    if find "$CACHE_DIR/directfb-1.4.0" -name '*.flux' -print -quit 2>/dev/null | grep -q .; then
      ensure_fluxcomp || true
    fi
  fi
}

ensure_fluxcomp() {
  local bin_dir="$CACHE_DIR/bin"
  local flux_bin="$bin_dir/fluxcomp"
  export PATH="$bin_dir:$PATH"
  if command -v fluxcomp >/dev/null 2>&1; then
    return 0
  fi
  command -v g++ >/dev/null 2>&1 || { warn "g++ missing; cannot build fluxcomp"; return 1; }
  local flux_src="$CACHE_DIR/flux"
  if [ ! -f "$flux_src/src/fluxcomp.cpp" ]; then
    command -v git >/dev/null 2>&1 || return 1
    log "Cloning DirectFB flux compiler into .cache/flux ..."
    rm -rf "$flux_src"
    git clone --depth 1 https://github.com/deniskropp/flux.git "$flux_src" 2>/dev/null || {
      rm -rf "$flux_src"
      return 1
    }
  fi
  mkdir -p "$bin_dir" "$CACHE_DIR/flux-inc"
  cat > "$CACHE_DIR/flux-inc/config.h" <<'FEOF'
#define PACKAGE "flux"
#define VERSION "1.4.4"
#define FLUXCOMP_MAJOR_VERSION 1
#define FLUXCOMP_MINOR_VERSION 4
#define FLUXCOMP_MICRO_VERSION 4
#define FLUXCOMP_VERSION "1.4.4"
FEOF
  log "Building host fluxcomp -> $flux_bin ..."
  g++ -O2 -I"$CACHE_DIR/flux-inc" "$flux_src/src/fluxcomp.cpp" -o "$flux_bin"
  chmod 0755 "$flux_bin"
}

check_dependencies

if [ "$MODE" = "check" ]; then
  if [ "${#MISSING_PKGS[@]}" -eq 0 ]; then
    log "Dependency check PASSED."
    exit 0
  else
    err "Dependency check FAILED. Missing: ${MISSING_PKGS[*]}"
    exit 1
  fi
fi

if [ "$MODE" = "install-deps" ]; then
  install_missing_dependencies
  prepare_offline_cache
  log "Root dependency setup & offline cache preparation complete."
  log "Now any isolated/non-root agent can build with: ./scripts/build-dualboot-prime4.sh --target=$TARGET"
  exit 0
fi

# MODE == auto
if [ "${#MISSING_PKGS[@]}" -gt 0 ]; then
  if [ "$(id -u)" -eq 0 ] && [ "$NO_INSTALL" -eq 0 ]; then
    install_missing_dependencies
    prepare_offline_cache
  else
    err "Cannot build: missing packages (${MISSING_PKGS[*]})."
    err "Run once as root first: sudo $0 --install-deps"
    exit 1
  fi
elif [ "$(id -u)" -eq 0 ] && [ "$NO_INSTALL" -eq 0 ]; then
  prepare_offline_cache
fi

# -----------------------------------------------------------------------------
# 2. Build tools/rx3dec (Rust, works offline if .cache/vendor exists)
# -----------------------------------------------------------------------------
log "Building tools/rx3dec..."
RX3DEC_BIN="$REPO_ROOT/tools/rx3dec/target/release/rx3dec"
if [ -d "$CACHE_DIR/vendor" ] && [ -s "$CACHE_DIR/cargo-vendor.toml" ]; then
  CARGO_TEMP_CFG="$REPO_ROOT/tools/rx3dec/.cargo-offline.toml"
  cp "$CACHE_DIR/cargo-vendor.toml" "$CARGO_TEMP_CFG"
  trap 'rm -f "$REPO_ROOT/tools/rx3dec/.cargo-offline.toml"' EXIT
  (cd "$REPO_ROOT/tools/rx3dec" && cargo build --release --offline --config "$CARGO_TEMP_CFG")
  rm -f "$CARGO_TEMP_CFG"
else
  (cd "$REPO_ROOT/tools/rx3dec" && cargo build --release)
fi
[ -x "$RX3DEC_BIN" ] || { err "rx3dec binary not produced"; exit 1; }
log "Built $RX3DEC_BIN"

# -----------------------------------------------------------------------------
# 3. Locate or extract XDJ-RX3 & XDJ-XZ rootfs + patched rbp-audio-{rx3,xz}
# -----------------------------------------------------------------------------
detect_rx3_rootfs() {
  if [ -n "$RX3_ROOTFS" ] && [ -f "$RX3_ROOTFS/lib/libc.so.6" ]; then
    echo "$RX3_ROOTFS"
    return 0
  fi
  for cand in \
    "$REPO_ROOT/extracted/XDJRX3-rootfs" \
    "$REPO_ROOT/extracted/XDJRX3" \
    "$REPO_ROOT/extracted/rootfs"; do
    if [ -f "$cand/lib/libc.so.6" ]; then
      echo "$cand"
      return 0
    fi
  done
  return 1
}

detect_xz_rootfs() {
  if [ -n "$XZ_ROOTFS" ] && [ -f "$XZ_ROOTFS/lib/libc.so.6" ]; then
    echo "$XZ_ROOTFS"
    return 0
  fi
  for cand in \
    "$REPO_ROOT/extracted/XDJXZ-rootfs" \
    "$REPO_ROOT/extracted/XDJXZ"; do
    if [ -f "$cand/lib/libc.so.6" ]; then
      echo "$cand"
      return 0
    fi
  done
  return 1
}

extract_firmware_rootfs() {
  local label="$1"
  local upd_file="$2"
  local key_file="$3"
  local iso_path="$4"
  local iso_dir="$5"
  local rootfs_out="$6"

  log "Decrypting and extracting $label firmware from $upd_file..."
  mkdir -p "$iso_dir" "$rootfs_out"
  if [ ! -s "$iso_path" ]; then
    "$RX3DEC_BIN" "$upd_file" "$key_file" "$iso_path"
  fi
  if [ ! -f "$iso_dir/images/rootfs.cramfs" ]; then
    7z x -y "$iso_path" -o"$iso_dir" >/dev/null
  fi
  if [ ! -f "$rootfs_out/lib/libc.so.6" ]; then
    python3 "$REPO_ROOT/tools/uncramfs.py" "$iso_dir/images/rootfs.cramfs" "$rootfs_out"
  fi
  if [ ! -d "$rootfs_out/root/gui/pset" ] && [ -f "$iso_dir/images/gui.tar.gz" ]; then
    mkdir -p "$rootfs_out/root/gui"
    tar -xzf "$iso_dir/images/gui.tar.gz" -C "$rootfs_out/root/gui"
  fi
  if [ ! -f "$rootfs_out/root/pdj/rbp" ] && [ -f "$iso_dir/images/pdj.tar.gz" ]; then
    mkdir -p "$rootfs_out/root/pdj"
    tar -xzf "$iso_dir/images/pdj.tar.gz" -C "$rootfs_out/root"
  fi
  if [ -f "$iso_dir/images/settings.tar.gz" ] && [ ! -d "$rootfs_out/root/settings" ]; then
    local first_ent
    first_ent="$(tar -tzf "$iso_dir/images/settings.tar.gz" 2>/dev/null | head -n 1 || true)"
    case "$first_ent" in
      settings/*|./settings/*)
        tar -xzf "$iso_dir/images/settings.tar.gz" -C "$rootfs_out/root"
        ;;
      *)
        mkdir -p "$rootfs_out/root/settings"
        tar -xzf "$iso_dir/images/settings.tar.gz" -C "$rootfs_out/root/settings"
        ;;
    esac
  fi
}

if ! RX3_ROOTFS="$(detect_rx3_rootfs)"; then
  if [ -z "$UPD_PATH" ]; then
    UPD_PATH="$(find "$REPO_ROOT/extracted" -maxdepth 3 -type f \( -iname 'XDJRX3.UPD' -o -iname 'XDJ-RX3.UPD' \) 2>/dev/null | head -n 1 || true)"
  fi
  if [ -n "$UPD_PATH" ] && [ -f "$UPD_PATH" ] && [ -f "$KEY_PATH" ]; then
    extract_firmware_rootfs "XDJ-RX3" "$UPD_PATH" "$KEY_PATH" \
      "$REPO_ROOT/extracted/XDJRX3.iso" "$REPO_ROOT/extracted/XDJRX3" "$REPO_ROOT/extracted/XDJRX3-rootfs"
    RX3_ROOTFS="$(detect_rx3_rootfs || true)"
  fi
fi

if ! XZ_ROOTFS="$(detect_xz_rootfs)"; then
  if [ -z "$UPD_XZ_PATH" ]; then
    UPD_XZ_PATH="$(find "$REPO_ROOT/extracted" -maxdepth 3 -type f \( -iname 'XDJXZ.UPD' -o -iname 'XDJ-XZ.UPD' \) 2>/dev/null | head -n 1 || true)"
  fi
  if [ -n "$UPD_XZ_PATH" ] && [ -f "$UPD_XZ_PATH" ] && [ -f "$KEY_XZ_PATH" ]; then
    extract_firmware_rootfs "XDJ-XZ" "$UPD_XZ_PATH" "$KEY_XZ_PATH" \
      "$REPO_ROOT/extracted/XDJXZ.iso" "$REPO_ROOT/extracted/XDJXZ" "$REPO_ROOT/extracted/XDJXZ-rootfs"
    XZ_ROOTFS="$(detect_xz_rootfs || true)"
  fi
fi

RBP_RX3_PATCHED="$REPO_ROOT/extracted/rbp-audio-rx3"
RBP_XZ_PATCHED="$REPO_ROOT/extracted/rbp-audio-xz"
RBP_PATCHED="$REPO_ROOT/extracted/rbp-audio"

if [ -n "$RX3_ROOTFS" ]; then
  STOCK_RBP=""
  for cand in "$RX3_ROOTFS/root/pdj/rbp" "$RX3_ROOTFS/pdj/rbp" "$REPO_ROOT/extracted/XDJRX3/pdj/rbp"; do
    if [ -f "$cand" ]; then
      STOCK_RBP="$cand"
      break
    fi
  done
  if [ -n "$STOCK_RBP" ]; then
    log "Patching XDJ-RX3 rbp ($STOCK_RBP -> $RBP_RX3_PATCHED)..."
    mkdir -p "$(dirname "$RBP_RX3_PATCHED")"
    python3 "$REPO_ROOT/tools/patch-rbp/rbp_patch.py" --target=rx3 "$STOCK_RBP" -o "$RBP_RX3_PATCHED"
    cp -f "$RBP_RX3_PATCHED" "$RBP_PATCHED"
  fi
fi

if [ -n "$XZ_ROOTFS" ]; then
  STOCK_XZ_RBP=""
  for cand in "$XZ_ROOTFS/root/pdj/rbp" "$XZ_ROOTFS/pdj/rbp" "$REPO_ROOT/extracted/XDJXZ/pdj/rbp"; do
    if [ -f "$cand" ]; then
      STOCK_XZ_RBP="$cand"
      break
    fi
  done
  if [ -n "$STOCK_XZ_RBP" ]; then
    log "Patching XDJ-XZ rbp ($STOCK_XZ_RBP -> $RBP_XZ_PATCHED)..."
    mkdir -p "$(dirname "$RBP_XZ_PATCHED")"
    python3 "$REPO_ROOT/tools/patch-rbp/rbp_patch.py" --target=xz "$STOCK_XZ_RBP" -o "$RBP_XZ_PATCHED"
    [ -f "$RBP_PATCHED" ] || cp -f "$RBP_XZ_PATCHED" "$RBP_PATCHED"
  fi
fi

# Pick sysroot for soft-float glibc-2.13 shims + DirectFB build
SHIM_SYSROOT=""
if [ -n "$RX3_ROOTFS" ] && [ -f "$RX3_ROOTFS/lib/libdl.so.2" ]; then
  SHIM_SYSROOT="$RX3_ROOTFS"
elif [ -n "$XZ_ROOTFS" ] && [ -f "$XZ_ROOTFS/lib/libdl.so.2" ]; then
  SHIM_SYSROOT="$XZ_ROOTFS"
fi

# -----------------------------------------------------------------------------
# 4. Compile ARM32 soft-float static tools & shims
# -----------------------------------------------------------------------------
log "Building static ARM32 helpers (seqinject2, udplog, powerbtn, eng2rb)..."
make -s -C "$REPO_ROOT/scripts/shims" seqinject2 udplog powerbtn eng2rb

SHIMS_BUILT=0
if [ -n "$SHIM_SYSROOT" ]; then
  log "Building ARM32 soft-float LD_PRELOAD shims against sysroot: $SHIM_SYSROOT"
  make -s -C "$REPO_ROOT/scripts/shims" clean
  make -s -C "$REPO_ROOT/scripts/shims" all check RX3="$SHIM_SYSROOT"

  # Fail if any GLIBC > 2.7, __isoc23_/_time64, or hard-float tag sneaks in
  for f in knobshim2.so audioshim.so fbshim-tsc.so gpioshim.so tscshim.so crashcatch.so; do
    BAD_VER=$(arm-linux-gnueabi-objdump -T "$REPO_ROOT/scripts/shims/$f" 2>/dev/null \
      | grep -oE 'GLIBC_[0-9]+\.[0-9]+' \
      | awk -F_ '{split($2,v,"."); if (v[1]+0>2 || (v[1]+0==2 && v[2]+0>7)) print}' | sort -u || true)
    if [ -n "$BAD_VER" ]; then
      err "$f references unsupported GLIBC > 2.7 symbols: $BAD_VER"
      arm-linux-gnueabi-objdump -T "$REPO_ROOT/scripts/shims/$f" 2>/dev/null \
        | grep -E 'GLIBC_2\.(8|9|[1-9][0-9])' >&2 || true
      exit 1
    fi
    BAD_SYM=$(arm-linux-gnueabi-nm -u -D "$REPO_ROOT/scripts/shims/$f" 2>/dev/null \
      | grep -E '__isoc23_|_time64|__clock_.*64|__gettimeofday64|__nanosleep64|__select64|__pselect64|__ppoll64|__time64' || true)
    if [ -n "$BAD_SYM" ]; then
      err "$f references unsupported glibc 2.34+/2.38+/time64 symbols (incompatible with glibc 2.13 chroot): $BAD_SYM"
      exit 1
    fi
    if arm-linux-gnueabi-readelf -A "$REPO_ROOT/scripts/shims/$f" 2>/dev/null | grep -qi 'Tag_ABI_VFP_args'; then
      err "$f is hard-float (must be soft-float EABI5)"
      exit 1
    fi
  done
  # Verify every DT_NEEDED library of the built shims exists inside each present target rootfs
  for r_pair in "rx3:$RX3_ROOTFS" "xz:$XZ_ROOTFS"; do
    r_id="${r_pair%%:*}"
    r_root="${r_pair#*:}"
    [ -n "$r_root" ] && [ -d "$r_root/lib" ] || continue
    for f in knobshim2.so audioshim.so fbshim-tsc.so gpioshim.so tscshim.so crashcatch.so; do
      [ -f "$REPO_ROOT/scripts/shims/$f" ] || continue
      for need in $(arm-linux-gnueabi-readelf -d "$REPO_ROOT/scripts/shims/$f" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p'); do
        if [ ! -e "$r_root/lib/$need" ] && [ ! -e "$r_root/usr/lib/$need" ]; then
          err "$f requires '$need', which is MISSING from $r_id rootfs ($r_root/lib or usr/lib)!"
          exit 1
        fi
      done
    done
    log "Verified shim DT_NEEDED libraries exist in $r_id rootfs ($r_root)."
  done
  SHIMS_BUILT=1
else
  warn "Neither RX3 nor XZ rootfs found (set --rx3=PATH / --xz=PATH)."
  warn "Running ARM32 soft-float object compilation check on all C shims (no proprietary sysroot needed)..."
  OBJ_DIR="$CACHE_DIR/shim-objs"
  mkdir -p "$OBJ_DIR"
  for src in "$REPO_ROOT"/scripts/shims/*.c; do
    base="$(basename "$src" .c)"
    arm-linux-gnueabi-gcc -O2 -march=armv5t -mfloat-abi=soft -fno-stack-protector \
      -fPIC -Wall -Wextra -Wno-unused-parameter -c "$src" -o "$OBJ_DIR/$base.o"
    if arm-linux-gnueabi-readelf -A "$OBJ_DIR/$base.o" 2>/dev/null | grep -qi 'Tag_ABI_VFP_args'; then
      err "$base.o is hard-float!"
      exit 1
    fi
  done
  log "All C shims compiled cleanly to ARMv5T soft-float object files in $OBJ_DIR."
fi

# -----------------------------------------------------------------------------
# 5. Build patched DirectFB fbdev module separately for each model sysroot
# -----------------------------------------------------------------------------
build_directfb_for_sysroot() {
  local m_id="$1"
  local m_root="$2"
  local m_out="$3"
  local dfb_log="$CACHE_DIR/directfb-build-$m_id.log"
  local dfb_work="$CACHE_DIR/directfb-build-$m_id"

  log "Building patched DirectFB fbdev module for $m_id against $m_root (patch: $(basename "$DFB_PATCH"), log: $dfb_log)..."
  rm -rf "$dfb_work" "$m_out"
  cp -a "$DIRECTFB_SRC" "$dfb_work"
  set +e
  (
    set -e
    cd "$dfb_work"
    patch -p1 --fuzz=0 < "$DFB_PATCH"
    grep -q 'primaryUpdateRegion#' systems/fbdev/fbdev.c
    grep -q 'SetRegion#' systems/fbdev/fbdev.c

    # Inject shared zero-flicker on-screen HUD overlay (USB/SD eject w/ internal-SATA lock +
    # [+] section drawer + SET Utility button) for both XDJ-RX3 (1280x800) and XDJ-XZ (800x480).
    # Composites pixels INLINE during fbdev_rotate_primary() BEFORE storing to /dev/fb0 so
    # single-buffered Prime 4 scanout NEVER flickers and NEVER reads back uncached fb0 MMIO.
    if [ -f "$REPO_ROOT/scripts/shims/dualboot_hud.h" ]; then
      cp -f "$REPO_ROOT/scripts/shims/dualboot_hud.h" systems/fbdev/dualboot_hud.h
      python3 - <<'PYEOF'
p = "systems/fbdev/fbdev.c"
src = open(p, "r").read()
inc = '#include "dualboot_hud.h"\n'
if inc not in src:
    anchor = "extern FBDev *dfb_fbdev;"
    assert anchor in src, "missing anchor extern FBDev *dfb_fbdev"
    src = src.replace(anchor, inc + anchor, 1)

if "db_hud_prepare_overlay(" not in src:
    fs = src.find("fbdev_rotate_primary(")
    assert fs >= 0, "missing fbdev_rotate_primary"
    fe = src.find("\nFBDev *dfb_fbdev", fs)
    assert fe > fs, "missing end of fbdev_rotate_primary"
    body = src[fs:fe]

    old_tail = """     if (deg == 0 && out_w == sw && out_h == sh && off_x == 0 && off_y == 0) {
          if (src_bpp == 2) {
               const unsigned int *lut = dfb_rgb565_lut;
               for (dy = 0; dy < sh; dy++) {
                    const unsigned short *srow = (const unsigned short *)(src + dy * spitch);
                    unsigned int       *drow = (unsigned int *)(dst + dy * fpitch);
                    for (dx = 0; dx < sw; dx++)
                         drow[dx] = lut[srow[dx]];
               }
          } else {
               size_t row_bytes = (size_t)sw * 4;
               if ((size_t)spitch == row_bytes && (size_t)fpitch == row_bytes) {
                    memcpy( dst, src, (size_t)sh * row_bytes );
               } else {
                    for (dy = 0; dy < sh; dy++)
                         memcpy( dst + dy * fpitch, src + dy * spitch, row_bytes );
               }
          }
          return;
     }

     if (sw != c_sw || sh != c_sh || out_w != c_ow || out_h != c_oh) {
          for (dx = 0; dx < out_w; dx++)
               x_lut[dx] = (dx * sw) / out_w;
          for (dy = 0; dy < out_h; dy++)
               y_lut[dy] = (dy * sh) / out_h;
          c_sw = sw; c_sh = sh; c_ow = out_w; c_oh = out_h;
     }

     if (deg == 0) {
          for (dy = 0; dy < out_h; dy++) {
               unsigned int *drow = (unsigned int *)(dst + (off_y + dy) * fpitch) + off_x;
               if (src_bpp == 2) {
                    const unsigned short *srow = (const unsigned short *)(src + y_lut[dy] * spitch);
                    const unsigned int *lut = dfb_rgb565_lut;
                    for (dx = 0; dx < out_w; dx++)
                         drow[dx] = lut[srow[x_lut[dx]]];
               } else {
                    const unsigned int *srow = (const unsigned int *)(src + y_lut[dy] * spitch);
                    for (dx = 0; dx < out_w; dx++)
                         drow[dx] = srow[x_lut[dx]];
               }
          }
          return;
     }

     for (dy = 0; dy < out_h; dy++) {
          int ly = off_y + dy;
          if (src_bpp == 2) {
               const unsigned short *srow = (const unsigned short *)(src + y_lut[dy] * spitch);
               const unsigned int *lut = dfb_rgb565_lut;
               for (dx = 0; dx < out_w; dx++) {
                    int lx = off_x + dx;
                    unsigned int px = lut[srow[x_lut[dx]]];
                    unsigned int *dp;
                    if (deg == 90)
                         dp = (unsigned int *)(dst + (land_w - 1 - lx) * fpitch + ly * 4);
                    else if (deg == 270)
                         dp = (unsigned int *)(dst + lx * fpitch + (land_h - 1 - ly) * 4);
                    else
                         dp = (unsigned int *)(dst + (land_h - 1 - ly) * fpitch + (land_w - 1 - lx) * 4);
                    dp[0] = px;
               }
          } else {
               const unsigned int *srow = (const unsigned int *)(src + y_lut[dy] * spitch);
               for (dx = 0; dx < out_w; dx++) {
                    int lx = off_x + dx;
                    unsigned int px = srow[x_lut[dx]];
                    unsigned int *dp;
                    if (deg == 90)
                         dp = (unsigned int *)(dst + (land_w - 1 - lx) * fpitch + ly * 4);
                    else if (deg == 270)
                         dp = (unsigned int *)(dst + lx * fpitch + (land_h - 1 - ly) * 4);
                    else
                         dp = (unsigned int *)(dst + (land_h - 1 - ly) * fpitch + (land_w - 1 - lx) * 4);
                    dp[0] = px;
               }
          }
     }"""

    new_tail = """     const DualBootHudOverlay *hud_ovl = db_hud_prepare_overlay( land_w, land_h, off_x, off_y, out_w, out_h, sw, sh );

     if (deg == 0 && out_w == sw && out_h == sh && off_x == 0 && off_y == 0) {
          if (src_bpp == 2) {
               const unsigned int *lut = dfb_rgb565_lut;
               for (dy = 0; dy < sh; dy++) {
                    const unsigned short *srow = (const unsigned short *)(src + dy * spitch);
                    unsigned int       *drow = (unsigned int *)(dst + dy * fpitch);
                    if (hud_ovl && dy >= hud_ovl->y0 && dy < hud_ovl->y0 + hud_ovl->h) {
                         for (dx = 0; dx < sw; dx++)
                              drow[dx] = db_hud_composite_px( hud_ovl, dx, dy, lut[srow[dx]] );
                    } else {
                         for (dx = 0; dx < sw; dx++)
                              drow[dx] = lut[srow[dx]];
                    }
               }
          } else {
               size_t row_bytes = (size_t)sw * 4;
               if (!hud_ovl && (size_t)spitch == row_bytes && (size_t)fpitch == row_bytes) {
                    memcpy( dst, src, (size_t)sh * row_bytes );
               } else {
                    for (dy = 0; dy < sh; dy++) {
                         if (hud_ovl && dy >= hud_ovl->y0 && dy < hud_ovl->y0 + hud_ovl->h) {
                              const unsigned int *srow = (const unsigned int *)(src + dy * spitch);
                              unsigned int *drow = (unsigned int *)(dst + dy * fpitch);
                              for (dx = 0; dx < sw; dx++)
                                   drow[dx] = db_hud_composite_px( hud_ovl, dx, dy, srow[dx] );
                         } else {
                              memcpy( dst + dy * fpitch, src + dy * spitch, row_bytes );
                         }
                    }
               }
          }
          return;
     }

     if (sw != c_sw || sh != c_sh || out_w != c_ow || out_h != c_oh) {
          for (dx = 0; dx < out_w; dx++)
               x_lut[dx] = (dx * sw) / out_w;
          for (dy = 0; dy < out_h; dy++)
               y_lut[dy] = (dy * sh) / out_h;
          c_sw = sw; c_sh = sh; c_ow = out_w; c_oh = out_h;
     }

     if (deg == 0) {
          for (dy = 0; dy < out_h; dy++) {
               int ly = off_y + dy;
               int hud_row = (hud_ovl && ly >= hud_ovl->y0 && ly < hud_ovl->y0 + hud_ovl->h);
               unsigned int *drow = (unsigned int *)(dst + ly * fpitch) + off_x;
               if (src_bpp == 2) {
                    const unsigned short *srow = (const unsigned short *)(src + y_lut[dy] * spitch);
                    const unsigned int *lut = dfb_rgb565_lut;
                    if (hud_row) {
                         for (dx = 0; dx < out_w; dx++)
                              drow[dx] = db_hud_composite_px( hud_ovl, off_x + dx, ly, lut[srow[x_lut[dx]]] );
                    } else {
                         for (dx = 0; dx < out_w; dx++)
                              drow[dx] = lut[srow[x_lut[dx]]];
                    }
               } else {
                    const unsigned int *srow = (const unsigned int *)(src + y_lut[dy] * spitch);
                    if (hud_row) {
                         for (dx = 0; dx < out_w; dx++)
                              drow[dx] = db_hud_composite_px( hud_ovl, off_x + dx, ly, srow[x_lut[dx]] );
                    } else {
                         for (dx = 0; dx < out_w; dx++)
                              drow[dx] = srow[x_lut[dx]];
                    }
               }
          }
          return;
     }

     for (dy = 0; dy < out_h; dy++) {
          int ly = off_y + dy;
          int hud_row = (hud_ovl && ly >= hud_ovl->y0 && ly < hud_ovl->y0 + hud_ovl->h);
          if (src_bpp == 2) {
               const unsigned short *srow = (const unsigned short *)(src + y_lut[dy] * spitch);
               const unsigned int *lut = dfb_rgb565_lut;
               for (dx = 0; dx < out_w; dx++) {
                    int lx = off_x + dx;
                    unsigned int px = lut[srow[x_lut[dx]]];
                    if (hud_row)
                         px = db_hud_composite_px( hud_ovl, lx, ly, px );
                    unsigned int *dp;
                    if (deg == 90)
                         dp = (unsigned int *)(dst + (land_w - 1 - lx) * fpitch + ly * 4);
                    else if (deg == 270)
                         dp = (unsigned int *)(dst + lx * fpitch + (land_h - 1 - ly) * 4);
                    else
                         dp = (unsigned int *)(dst + (land_h - 1 - ly) * fpitch + (land_w - 1 - lx) * 4);
                    dp[0] = px;
               }
          } else {
               const unsigned int *srow = (const unsigned int *)(src + y_lut[dy] * spitch);
               for (dx = 0; dx < out_w; dx++) {
                    int lx = off_x + dx;
                    unsigned int px = srow[x_lut[dx]];
                    if (hud_row)
                         px = db_hud_composite_px( hud_ovl, lx, ly, px );
                    unsigned int *dp;
                    if (deg == 90)
                         dp = (unsigned int *)(dst + (land_w - 1 - lx) * fpitch + ly * 4);
                    else if (deg == 270)
                         dp = (unsigned int *)(dst + lx * fpitch + (land_h - 1 - ly) * 4);
                    else
                         dp = (unsigned int *)(dst + (land_h - 1 - ly) * fpitch + (land_w - 1 - lx) * 4);
                    dp[0] = px;
               }
          }
     }"""

    assert old_tail in body, "fbdev_rotate_primary body did not match expected DirectFB diff block"
    body = body.replace(old_tail, new_tail, 1)
    src = src[:fs] + body + src[fe:]

open(p, "w").write(src)
print("[dualboot] Injected zero-flicker inline dualboot_hud.h compositor into fbdev_rotate_primary")
PYEOF
    fi

    # Match Pioneer stock DFB_CORE_SYSTEM_ABI_VERSION from THIS model's own rootfs
    STOCK_DFB_SYS="$(ls "$m_root"/usr/lib/directfb-1.4-*/systems/libdirectfb_fbdev.so 2>/dev/null | head -n 1 || true)"
    if [ -n "$STOCK_DFB_SYS" ] && [ -f "$STOCK_DFB_SYS" ]; then
      STOCK_ABI="$(arm-linux-gnueabi-objdump -d "$STOCK_DFB_SYS" 2>/dev/null \
        | grep -B 12 'direct_modules_register@plt' \
        | awk '/mov[[:space:]]+r1,[[:space:]]*#[0-9]+/ { sub(/.*#/, "", $0); sub(/[^0-9].*/, "", $0); v=$0 } END { print v }')"
      if [ -n "$STOCK_ABI" ] && [ "$STOCK_ABI" -gt 0 ] 2>/dev/null; then
        sed -i -E "s|^#define[[:space:]]+DFB_CORE_SYSTEM_ABI_VERSION[[:space:]]+[0-9]+|#define DFB_CORE_SYSTEM_ABI_VERSION          $STOCK_ABI|" src/core/system.h
        echo "[dualboot] [$m_id] Matched stock DFB_CORE_SYSTEM_ABI_VERSION=$STOCK_ABI (from $STOCK_DFB_SYS)"
      else
        echo "[dualboot] [$m_id] WARN: could not extract DFB_CORE_SYSTEM_ABI_VERSION from $STOCK_DFB_SYS"
      fi
    else
      echo "[dualboot] [$m_id] WARN: no stock libdirectfb_fbdev.so found under $m_root/usr/lib/directfb-1.4-*/systems/"
    fi

    # Add automatic post-system_initialize trace logging to /tmp/dfbdig.log.
    # Leave enabled while bringing up new hardware; disable later with DFB_TRACE=0.
    if [ "${DFB_TRACE:-1}" != "0" ]; then
      python3 - <<'PYEOF'
import os, re

def inject_after_decls(src, func_name, stmt):
    pat = re.compile(r'(^[a-zA-Z_][a-zA-Z0-9_*\s]*\b' + re.escape(func_name) + r'\s*\([^;{]*\)\s*\{)', re.M)
    m = pat.search(src)
    if not m:
        return src, False
    start = m.end()
    chunk = src[start:start + 1500]
    if stmt in chunk[:400]:
        return src, False
    blank = re.search(r'\n[ \t]*\n', chunk)
    close = chunk.find('\n}')
    if blank and (close == -1 or blank.start() < close):
        pos = start + blank.end()
        return src[:pos] + '     ' + stmt + '\n' + src[pos:], True
    return src[:start] + '\n     ' + stmt + '\n' + src[start:], True

def log_stmt(msg, limit=0):
    if limit > 0:
        return ('{ static int _tc = 0; if (_tc++ < %d) { FILE *_f = fopen("/tmp/dfbdig.log","a"); '
                'if (_f) { fprintf(_f, "%s (call=%%d)\\n", _tc); fclose(_f); } } }') % (limit, msg)
    return '{ FILE *_f = fopen("/tmp/dfbdig.log","a"); if (_f) { fprintf(_f, "%s\\n"); fclose(_f); } }' % msg

fbdev_c = "systems/fbdev/fbdev.c"
if os.path.isfile(fbdev_c):
    with open(fbdev_c, "r") as f:
        s = f.read()
    for marker, msg in [
        ('shared->orig_cmap_memory = SHMALLOC', 'step: orig_cmap SHMALLOC'),
        ('dfb_surface_pool_initialize( core, &fbdevSurfacePoolFuncs', 'step: surface_pool_init'),
    ]:
        if msg not in s and marker in s:
            s = s.replace(marker, log_stmt(msg) + '\n     ' + marker, 1)
    if 'system_initialize: returning DFB_OK' not in s:
        s = s.replace('return DFB_OK;\n\n\nerror:', log_stmt('system_initialize: returning DFB_OK') + '\n     return DFB_OK;\n\n\nerror:', 1)
    if 'system_initialize: ERROR ret=' not in s:
        s = s.replace('error:\n     if (shared) {',
                      'error:\n     { FILE *_f = fopen("/tmp/dfbdig.log","a"); if (_f) { fprintf(_f, "system_initialize: ERROR ret=%d\\n", (int)ret); fclose(_f); } }\n     if (shared) {', 1)
    for fn, msg, lim in [
        ('system_get_info',   'trace: system_get_info', 2),
        ('system_join',       'trace: system_join', 2),
        ('primaryInitScreen', 'trace: primaryInitScreen', 0),
        ('primaryInitLayer',  'trace: primaryInitLayer', 0),
        ('primaryTestRegion', 'trace: primaryTestRegion', 3),
        ('primarySetRegion',  'trace: primarySetRegion', 3),
        ('primaryFlipRegion', 'trace: primaryFlipRegion', 3),
        ('dfb_fbdev_set_mode','trace: dfb_fbdev_set_mode', 3),
    ]:
        s, _ = inject_after_decls(s, fn, log_stmt(msg, lim))
    with open(fbdev_c, "w") as f:
        f.write(s)

pool_c = "systems/fbdev/fbdev_surface_pool.c"
if os.path.isfile(pool_c):
    with open(pool_c, "r") as f:
        p = f.read()
    if '#include <stdio.h>' not in p:
        p = '#include <stdio.h>\n' + p
    for fn, msg, lim in [
        ('fbdevInitPool',       'trace: fbdevInitPool', 0),
        ('fbdevJoinPool',       'trace: fbdevJoinPool', 0),
        ('fbdevTestConfig',     'trace: fbdevTestConfig', 3),
        ('fbdevAllocateBuffer', 'trace: fbdevAllocateBuffer', 3),
        ('fbdevLock',           'trace: fbdevLock', 5),
    ]:
        p, _ = inject_after_decls(p, fn, log_stmt(msg, lim))
    with open(pool_c, "w") as f:
        f.write(p)
PYEOF
      echo "[dualboot] [$m_id] Added post-system_initialize DirectFB trace hooks -> /tmp/dfbdig.log (DFB_TRACE=1)"
    fi

    # Provide glibc 2.13 compat_shim.c expected by systems/fbdev/Makefile.am
    if [ ! -f systems/fbdev/compat_shim.c ]; then
      cat > systems/fbdev/compat_shim.c <<'CEOF'
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define fstat __glibc_redirect_fstat
#include <sys/stat.h>
#undef fstat
#include <sys/syscall.h>
#include <unistd.h>

int __fxstat(int ver, int fd, struct stat *buf)
{
    (void)ver;
    return (int)syscall(SYS_fstat, fd, buf);
}

int fstat(int fd, struct stat *buf)
{
    return (int)syscall(SYS_fstat, fd, buf);
}

unsigned long __fdelt_chk(unsigned long d)
{
    return d / (8 * sizeof(unsigned long));
}

/* Forward glibc 2.38+ C23 redirections (Ubuntu 24.04+) to classic glibc 2.4 symbols
 * present in Pioneer's glibc 2.13 chroot. Kept hidden so they never pollute LD_PRELOAD. */
extern long int __classic_strtol(const char *, char **, int) __asm__("strtol");
extern unsigned long int __classic_strtoul(const char *, char **, int) __asm__("strtoul");
extern long long int __classic_strtoll(const char *, char **, int) __asm__("strtoll");
extern unsigned long long int __classic_strtoull(const char *, char **, int) __asm__("strtoull");
extern int __classic_vsscanf(const char *, const char *, __builtin_va_list) __asm__("vsscanf");

__attribute__((visibility("hidden")))
long int __isoc23_strtol(const char *nptr, char **endptr, int base)
{
    return __classic_strtol(nptr, endptr, base);
}

__attribute__((visibility("hidden")))
unsigned long int __isoc23_strtoul(const char *nptr, char **endptr, int base)
{
    return __classic_strtoul(nptr, endptr, base);
}

__attribute__((visibility("hidden")))
long long int __isoc23_strtoll(const char *nptr, char **endptr, int base)
{
    return __classic_strtoll(nptr, endptr, base);
}

__attribute__((visibility("hidden")))
unsigned long long int __isoc23_strtoull(const char *nptr, char **endptr, int base)
{
    return __classic_strtoull(nptr, endptr, base);
}

__attribute__((visibility("hidden")))
int __isoc23_sscanf(const char *str, const char *fmt, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int r = __classic_vsscanf(str, fmt, ap);
    __builtin_va_end(ap);
    return r;
}

/* Forward glibc 2.28+ fcntl/fcntl64 redirections (Ubuntu 22.04/24.04+) directly
 * to the kernel syscall so libdirectfb_fbdev.so never requires GLIBC_2.28. */
#ifdef SYS_fcntl64
__attribute__((visibility("hidden")))
int fcntl64(int fd, int cmd, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, cmd);
    unsigned long arg = __builtin_va_arg(ap, unsigned long);
    __builtin_va_end(ap);
    return (int)syscall(SYS_fcntl64, fd, cmd, arg);
}
#endif

__attribute__((visibility("hidden")))
int fcntl(int fd, int cmd, ...)
{
    __builtin_va_list ap;
    __builtin_va_start(ap, cmd);
    unsigned long arg = __builtin_va_arg(ap, unsigned long);
    __builtin_va_end(ap);
#ifdef SYS_fcntl64
    return (int)syscall(SYS_fcntl64, fd, cmd, arg);
#else
    return (int)syscall(SYS_fcntl, fd, cmd, arg);
#endif
}
CEOF
    fi

    export PATH="$CACHE_DIR/bin:$PATH"
    export CC=arm-linux-gnueabi-gcc
    export CFLAGS="-O2 -march=armv5t -mfloat-abi=soft -fno-stack-protector -U_TIME_BITS -U_FILE_OFFSET_BITS -Wno-int-conversion -Wno-incompatible-pointer-types -Wno-implicit-function-declaration -Wno-implicit-int -Wno-deprecated-declarations -Wno-unused-result -Wno-format -Wno-format-truncation -Wno-stringop-overflow -Wno-discarded-qualifiers --sysroot=$m_root"
    export LDFLAGS="-L$m_root/lib -L$m_root/usr/lib --sysroot=$m_root -Wl,-rpath-link,$m_root/lib:$m_root/usr/lib"

    aclocal -I m4
    libtoolize --copy --force >/dev/null 2>&1 || true
    if [ ! -s ltmain.sh ]; then
      log "libtoolize produced no usable ltmain.sh; using bundled copy"
      rm -f ltmain.sh
      cp -f "$REPO_ROOT/tools/build-directfb/ltmain.sh" ltmain.sh
    fi
    [ -s ltmain.sh ] || { err "cannot provide ltmain.sh"; exit 1; }
    autoconf
    if autoheader --version >/dev/null 2>&1; then
      autoheader
    fi
    automake -Wno-portability --add-missing --copy

    ./configure --enable-maintainer-mode \
      --host=arm-linux-gnueabi \
      --prefix=/usr \
      --disable-x11 --disable-sdl --disable-vnc --disable-avifile \
      --disable-video4linux --disable-video4linux2 \
      --disable-freetype --disable-png --disable-jpeg --disable-gif \
      --disable-armasm \
      --with-gfxdrivers=none --with-inputdrivers=none \
      --disable-osx --disable-devmem
    make -j"$(nproc)" -C include
    make -j"$(nproc)" -C lib/direct
    make -j"$(nproc)" -C lib/fusion
    make -j"$(nproc)" -C src
    make -j"$(nproc)" -C systems/fbdev libdirectfb_fbdev.la
    if [ -e "$m_root/usr/lib/libdirectfb-1.4.so.0" ] && [ ! -e "$m_root/usr/lib/libdirectfb-1.4.so.6" ]; then
      for s in libdirect-1.4.so.6 libfusion-1.4.so.6 libdirectfb-1.4.so.6; do
        patchelf --replace-needed "$s" "${s%.6}.0" systems/fbdev/.libs/libdirectfb_fbdev.so 2>/dev/null || true
      done
    elif [ -e "$m_root/usr/lib/libdirectfb-1.4.so.6" ] && [ ! -e "$m_root/usr/lib/libdirectfb-1.4.so.0" ]; then
      for s in libdirect-1.4.so.0 libfusion-1.4.so.0 libdirectfb-1.4.so.0; do
        patchelf --replace-needed "$s" "${s%.0}.6" systems/fbdev/.libs/libdirectfb_fbdev.so 2>/dev/null || true
      done
    fi
    cp systems/fbdev/.libs/libdirectfb_fbdev.so "$m_out"
  ) >"$dfb_log" 2>&1
  local dfb_rc=$?
  set -e
  if [ "$dfb_rc" -ne 0 ]; then
    err "DirectFB build for $m_id failed (log: $dfb_log)."
    grep -E 'error:|Error [0-9]|FAILED|cannot find|No such file' "$dfb_log" | tail -n 15 >&2 || true
    echo "--- last 15 log lines ---" >&2
    tail -n 15 "$dfb_log" >&2
    exit 1
  fi
  local bad_glibc
  bad_glibc=$(arm-linux-gnueabi-objdump -T "$m_out" 2>/dev/null \
    | grep -oE 'GLIBC_[0-9]+\.[0-9]+' \
    | awk -F_ '{split($2,v,"."); if (v[1]+0>2 || (v[1]+0==2 && v[2]+0>7)) print}' | sort -u || true)
  if [ -n "$bad_glibc" ]; then
    err "$m_out references unsupported GLIBC > 2.7 symbols: $bad_glibc"
    arm-linux-gnueabi-objdump -T "$m_out" 2>/dev/null \
      | grep -E 'GLIBC_2\.(8|9|[1-9][0-9])' >&2 || true
    exit 1
  fi
  local bad_sym
  bad_sym=$(arm-linux-gnueabi-nm -u -D "$m_out" 2>/dev/null \
    | grep -E '__isoc23_|_time64|__clock_.*64|__gettimeofday64|__nanosleep64|__select64|__pselect64|__ppoll64|__time64' || true)
  if [ -n "$bad_sym" ]; then
    err "$m_out references unsupported glibc 2.34+/2.38+/time64 symbols: $bad_sym"
    exit 1
  fi
  if ! python3 - "$m_out" <<'PY'
import sys
data = open(sys.argv[1], "rb").read()
missing = [s for s in (b"SetRegion#", b"primaryUpdateRegion#") if s not in data]
if missing:
    print("Missing markers: " + ", ".join(m.decode() for m in missing), file=sys.stderr)
    sys.exit(1)
PY
  then
    err "$m_out was built without SetRegion#/primaryUpdateRegion#!"
    exit 1
  fi
  local needed_list
  needed_list="$(arm-linux-gnueabi-readelf -d "$m_out" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p' | tr '\n' ' ')"
  for need in $needed_list; do
    if [ ! -e "$m_root/lib/$need" ] && [ ! -e "$m_root/usr/lib/$need" ]; then
      err "DirectFB module $m_out requires '$need', which is MISSING from $m_id rootfs ($m_root/lib or usr/lib)!"
      exit 1
    fi
  done
  local abi_note
  abi_note="$(grep 'Matched stock DFB_CORE_SYSTEM_ABI_VERSION' "$dfb_log" | tail -n 1 || true)"
  log "Built DirectFB for $m_id: $m_out (${abi_note:-ABI=default}; NEEDED: $needed_list)"
}

DFB_SO_OUT="$CACHE_DIR/libdirectfb_fbdev-rot16.so"
if [ "$SKIP_DIRECTFB" -eq 0 ] && [ -n "$SHIM_SYSROOT" ]; then
  rm -f "$DFB_SO_OUT" "$CACHE_DIR/libdirectfb_fbdev-rot16-rx3.so" "$CACHE_DIR/libdirectfb_fbdev-rot16-xz.so"
  if [ -z "$DIRECTFB_SRC" ]; then
    ensure_directfb_cache || true
    if [ -f "$CACHE_DIR/directfb-1.4.0/autogen.sh" ]; then
      DIRECTFB_SRC="$CACHE_DIR/directfb-1.4.0"
    elif [ -f "$CACHE_DIR/directfb-1.4.16/autogen.sh" ]; then
      DIRECTFB_SRC="$CACHE_DIR/directfb-1.4.16"
    fi
  fi
  if [ -n "$DIRECTFB_SRC" ] && [ -d "$DIRECTFB_SRC" ]; then
    DFB_PATCH="$REPO_ROOT/tools/build-directfb/directfb-1.4.0-fbdev.diff"
    DFB_IS_140=1
    if find "$DIRECTFB_SRC" -name '*.flux' -print -quit 2>/dev/null | grep -q .; then
      err "DirectFB source $DIRECTFB_SRC contains .flux files (1.4.16), but only directfb-1.4.0-fbdev.diff includes primaryUpdateRegion/rotation fixes."
      err "Remove .cache/directfb-1.4.16 and ensure .cache/directfb-1.4.0 (commit $DIRECTFB_COMMIT) is used."
      exit 1
    fi
    if ! grep -q 'primaryUpdateRegion#' "$DFB_PATCH" 2>/dev/null || ! grep -q 'SetRegion#' "$DFB_PATCH" 2>/dev/null; then
      err "Outdated DirectFB patch: $DFB_PATCH is missing primaryUpdateRegion# or SetRegion#!"
      err "Update tools/build-directfb/directfb-1.4.0-fbdev.diff from the latest repository before building."
      exit 1
    fi
    for pair in "rx3:$RX3_ROOTFS" "xz:$XZ_ROOTFS"; do
      m_id="${pair%%:*}"
      m_root="${pair#*:}"
      [ -n "$m_root" ] && [ -d "$m_root/usr/lib" ] && [ -f "$m_root/lib/libdl.so.2" ] || continue
      build_directfb_for_sysroot "$m_id" "$m_root" "$CACHE_DIR/libdirectfb_fbdev-rot16-$m_id.so"
    done
    # Keep generic libdirectfb_fbdev-rot16.so for backward compatibility (prefer rx3, else xz)
    if [ -f "$CACHE_DIR/libdirectfb_fbdev-rot16-rx3.so" ]; then
      cp -f "$CACHE_DIR/libdirectfb_fbdev-rot16-rx3.so" "$DFB_SO_OUT"
    elif [ -f "$CACHE_DIR/libdirectfb_fbdev-rot16-xz.so" ]; then
      cp -f "$CACHE_DIR/libdirectfb_fbdev-rot16-xz.so" "$DFB_SO_OUT"
    fi
  else
    warn "DirectFB source not cached; skipping libdirectfb_fbdev.so build (run --install-deps or pass --directfb-src=PATH)."
  fi
fi

# -----------------------------------------------------------------------------
# 6. Package deploy bundle(s)
# -----------------------------------------------------------------------------
package_target() {
  local tgt="$1"
  local dev_code="JP11"
  local watch_mode="rear"
  if [ "$tgt" = "prime4" ]; then
    dev_code="JC11"
    watch_mode="all"
  fi

  local out="$REPO_ROOT/deploy/$tgt"
  mkdir -p "$out"

  cp "$REPO_ROOT/scripts/device/fix-dev.sh" \
     "$REPO_ROOT/scripts/device/usb-watch.sh" \
     "$REPO_ROOT/scripts/device/start-rb.sh" \
     "$REPO_ROOT/scripts/device/restart-knob2.sh" \
     "$REPO_ROOT/scripts/device/launcher.conf" \
     "$out/"
  chmod +x "$out/"*.sh

  cp "$REPO_ROOT/scripts/shims/seqinject2" "$REPO_ROOT/scripts/shims/udplog" "$REPO_ROOT/scripts/shims/powerbtn" "$out/"
  chmod 755 "$out/seqinject2" "$out/udplog" "$out/powerbtn"
  if [ -f "$REPO_ROOT/scripts/shims/eng2rb" ]; then
    cp "$REPO_ROOT/scripts/shims/eng2rb" "$out/"
    chmod 755 "$out/eng2rb"
  fi

  if [ "$SHIMS_BUILT" -eq 1 ]; then
    cp "$REPO_ROOT/scripts/shims/knobshim2.so" \
       "$REPO_ROOT/scripts/shims/audioshim.so" \
       "$REPO_ROOT/scripts/shims/fbshim-tsc.so" \
       "$REPO_ROOT/scripts/shims/crashcatch.so" \
       "$out/"
  fi

  if [ -f "$RBP_PATCHED" ]; then
    cp "$RBP_PATCHED" "$out/rbp-audio"
    chmod 755 "$out/rbp-audio"
  fi
  if [ -f "$RBP_RX3_PATCHED" ]; then
    cp "$RBP_RX3_PATCHED" "$out/rbp-audio-rx3"
    chmod 755 "$out/rbp-audio-rx3"
  fi
  if [ -f "$RBP_XZ_PATCHED" ]; then
    cp "$RBP_XZ_PATCHED" "$out/rbp-audio-xz"
    chmod 755 "$out/rbp-audio-xz"
  fi

  for dfb_f in "$DFB_SO_OUT" "$CACHE_DIR/libdirectfb_fbdev-rot16-rx3.so" "$CACHE_DIR/libdirectfb_fbdev-rot16-xz.so"; do
    if [ -f "$dfb_f" ]; then
      cp "$dfb_f" "$out/$(basename "$dfb_f")"
      chmod 755 "$out/$(basename "$dfb_f")"
    fi
  done

  cat > "$out/dualboot-target.env" <<EOF
# Target preset generated by build-dualboot-prime4.sh
DUALBOOT_MODEL=auto
DUALBOOT_DEVICE=$dev_code
DUALBOOT_AUTOIP=auto
USBWATCH_MODE=$watch_mode
DFB_CONVERT_32=1
DFB_SCALE_MODE=fit
AUDIOSHIM_MIX_DECKS=auto
EOF

  log "Packaged deploy/$tgt ($dev_code)"
}

if [ "$TARGET" = "all" ]; then
  package_target prime4
  package_target primego
else
  package_target "$TARGET"
fi

# Preserve non-root / isolated agent writability if invoked via sudo/root
if [ "$(id -u)" -eq 0 ]; then
  for d in "$CACHE_DIR" "$REPO_ROOT/deploy" "$REPO_ROOT/tools/rx3dec/target"; do
    [ -e "$d" ] || continue
    if [ -n "${SUDO_UID:-}" ] && [ -n "${SUDO_GID:-}" ]; then
      chown -R "$SUDO_UID:$SUDO_GID" "$d" 2>/dev/null || true
    fi
    chmod -R a+rwX "$d" 2>/dev/null || true
  done
fi

log "Build complete."
