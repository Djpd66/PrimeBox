#!/usr/bin/env bash
# =============================================================================
# build-rx3-toolkit.sh — Build Tratosca/rx3-toolkit (librx3_core.so) strictly
# for Pioneer XDJ-RX3 v1.20 on DualBoot Engine Prime4 (Denon Prime 4 / JC11).
#
# IMPORTANT:
#   - XDJ-RX3 ONLY! Never install or LD_PRELOAD this library on XDJ-XZ.
#   - Upstream builds an ARMv7 LD_PRELOAD hook (build/librx3_core.so) using
#     clang + lld (-nostdlib). On Prime 4 we do NOT need the encrypted
#     autoexec.bin ISO — launch.sh loads /usr/lib/rx3toolkit.so directly
#     after fbshim.so, audioshim.so, and knobshim.so.
#   - Output: deploy/prime4/rx3toolkit.so (+ rx3toolkit.manifest)
#
# Options:
#   --install-deps       Install missing clang, lld, python3, git, make (root/sudo)
#   --src=PATH           Use an existing local clone of Tratosca/rx3-toolkit
#   --repo=URL           Override git repository URL
#   --ref=BRANCH_OR_SHA  Override git branch/tag/commit (default: main)
#   --out=PATH           Output .so path (default: deploy/prime4/rx3toolkit.so)
#   --optional           Exit 0 with warning if deps/clone/build fail
#   --check              Only verify whether clang/lld/python3/git/make exist
#   -h, --help           Show help
# =============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

RX3_TOOLKIT_REPO="${RX3_TOOLKIT_REPO:-https://github.com/Tratosca/rx3-toolkit.git}"
RX3_TOOLKIT_REF="${RX3_TOOLKIT_REF:-main}"
RX3_TOOLKIT_SRC="${RX3_TOOLKIT_SRC:-$REPO_ROOT/.cache/rx3-toolkit-src}"
OUT_SO="${RX3_TOOLKIT_OUT:-$REPO_ROOT/deploy/prime4/rx3toolkit.so}"

INSTALL_DEPS=0
OPTIONAL=0
CHECK_ONLY=0
USER_SRC=0

for arg in "$@"; do
  case "$arg" in
    --install-deps) INSTALL_DEPS=1 ;;
    --optional)     OPTIONAL=1 ;;
    --check)        CHECK_ONLY=1 ;;
    --src=*)        RX3_TOOLKIT_SRC="${arg#*=}"; USER_SRC=1 ;;
    --repo=*)       RX3_TOOLKIT_REPO="${arg#*=}" ;;
    --ref=*)        RX3_TOOLKIT_REF="${arg#*=}" ;;
    --out=*)        OUT_SO="${arg#*=}" ;;
    -h|--help)
      sed -n '2,23p' "$0" | sed 's/^# \?//'
      exit 0
      ;;
    *)
      echo "[rx3-toolkit][ERROR] Unknown option: $arg" >&2
      exit 2
      ;;
  esac
done

log()  { printf '[rx3-toolkit] %s\n' "$*"; }
warn() { printf '[rx3-toolkit][WARN] %s\n' "$*" >&2; }
die()  {
  printf '[rx3-toolkit][ERROR] %s\n' "$*" >&2
  if [ "$OPTIONAL" -eq 1 ]; then
    warn "Continuing without rx3-toolkit (--optional); core XDJ-RX3/XZ unaffected."
    exit 0
  fi
  exit 1
}

check_deps() {
  local missing=()
  command -v clang   >/dev/null 2>&1 || missing+=(clang)
  if ! command -v ld.lld >/dev/null 2>&1 && ! command -v lld >/dev/null 2>&1; then
    missing+=(lld)
  fi
  command -v python3 >/dev/null 2>&1 || missing+=(python3)
  command -v git     >/dev/null 2>&1 || missing+=(git)
  command -v make    >/dev/null 2>&1 || missing+=(make)
  if [ "${#missing[@]}" -gt 0 ]; then
    echo "${missing[*]}"
    return 1
  fi
  return 0
}

install_deps_ubuntu() {
  local missing_str="$1"
  command -v apt-get >/dev/null 2>&1 || return 1
  local pkgs=""
  for p in $missing_str; do
    case "$p" in
      clang)   pkgs="$pkgs clang" ;;
      lld)     pkgs="$pkgs lld" ;;
      python3) pkgs="$pkgs python3" ;;
      git)     pkgs="$pkgs git" ;;
      make)    pkgs="$pkgs make" ;;
    esac
  done
  [ -n "$pkgs" ] || return 0
  if [ "$(id -u)" -eq 0 ]; then
    log "Installing missing rx3-toolkit build deps:$pkgs ..."
    DEBIAN_FRONTEND=noninteractive apt-get update -qq
    # shellcheck disable=SC2086
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $pkgs
  elif command -v sudo >/dev/null 2>&1; then
    log "Installing missing rx3-toolkit build deps via sudo:$pkgs ..."
    sudo DEBIAN_FRONTEND=noninteractive apt-get update -qq
    # shellcheck disable=SC2086
    sudo DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $pkgs
  else
    return 1
  fi
}

if [ "$CHECK_ONLY" -eq 1 ]; then
  if miss="$(check_deps)"; then
    log "OK: clang, lld, python3, git, make available"
    exit 0
  else
    warn "Missing tools for rx3-toolkit: $miss"
    exit 1
  fi
fi

if ! miss="$(check_deps)"; then
  if [ "$INSTALL_DEPS" -eq 1 ]; then
    if ! install_deps_ubuntu "$miss"; then
      die "Missing tools ($miss) and auto-install failed. Install clang lld python3 git make."
    fi
    miss="$(check_deps)" || die "Still missing tools after install: $miss"
  else
    die "Missing tools ($miss). Re-run with --install-deps or: sudo apt-get install -y clang lld python3 git make"
  fi
fi

# 1. Fetch or update Tratosca/rx3-toolkit source tree
if [ "$USER_SRC" -eq 1 ]; then
  [ -d "$RX3_TOOLKIT_SRC" ] || die "Provided --src directory does not exist: $RX3_TOOLKIT_SRC"
  log "Using local rx3-toolkit source: $RX3_TOOLKIT_SRC"
else
  mkdir -p "$(dirname "$RX3_TOOLKIT_SRC")"
  if [ -d "$RX3_TOOLKIT_SRC/.git" ]; then
    log "Updating cached rx3-toolkit ($RX3_TOOLKIT_REF) in $RX3_TOOLKIT_SRC ..."
    if ! git -C "$RX3_TOOLKIT_SRC" fetch --depth 1 origin "$RX3_TOOLKIT_REF" 2>/dev/null; then
      warn "Could not fetch updates from $RX3_TOOLKIT_REPO — continuing with cached checkout"
    else
      git -C "$RX3_TOOLKIT_SRC" checkout -q FETCH_HEAD || warn "Checkout FETCH_HEAD failed — keeping current HEAD"
    fi
  else
    log "Cloning $RX3_TOOLKIT_REPO ($RX3_TOOLKIT_REF) -> $RX3_TOOLKIT_SRC ..."
    rm -rf "$RX3_TOOLKIT_SRC"
    if ! git clone --depth 1 --branch "$RX3_TOOLKIT_REF" "$RX3_TOOLKIT_REPO" "$RX3_TOOLKIT_SRC" 2>/dev/null; then
      # Retry without --branch in case RX3_TOOLKIT_REF is a commit SHA
      if ! git clone --depth 1 "$RX3_TOOLKIT_REPO" "$RX3_TOOLKIT_SRC"; then
        die "Failed to clone $RX3_TOOLKIT_REPO"
      fi
      if [ "$RX3_TOOLKIT_REF" != "main" ]; then
        git -C "$RX3_TOOLKIT_SRC" fetch --depth 1 origin "$RX3_TOOLKIT_REF" && \
          git -C "$RX3_TOOLKIT_SRC" checkout -q FETCH_HEAD || \
          die "Failed to checkout ref $RX3_TOOLKIT_REF"
      fi
    fi
  fi
fi

SRC_REV="$(git -C "$RX3_TOOLKIT_SRC" rev-parse --short=12 HEAD 2>/dev/null || echo 'local')"
log "Source revision: $SRC_REV"

# 2. Static Prime 4 safety scan (warn loudly on watchdog/reboot/hardcoded mounts)
if grep -rnE '/dev/watchdog|system\(["'\'']reboot' "$RX3_TOOLKIT_SRC/mod" 2>/dev/null | head -n 5 | grep -q .; then
  warn "Upstream rx3-toolkit references /dev/watchdog or reboot — verify before gig use!"
fi

# 3. Build librx3_core.so using upstream Makefile (preferring soft-float & no bcmp)
BUILD_LOG="$REPO_ROOT/.cache/rx3-toolkit-build.log"
mkdir -p "$(dirname "$BUILD_LOG")"
rm -f "$BUILD_LOG"

EXTRA_CFLAGS="-fno-builtin-bcmp"
if [ -f "$RX3_TOOLKIT_SRC/Makefile" ] && grep -qE '^hook:' "$RX3_TOOLKIT_SRC/Makefile"; then
  log "Running: make -C $RX3_TOOLKIT_SRC hook (logging to $BUILD_LOG)"
  if ! make -C "$RX3_TOOLKIT_SRC" hook EXTRA_CFLAGS="$EXTRA_CFLAGS" >"$BUILD_LOG" 2>&1; then
    warn "make hook with EXTRA_CFLAGS failed; retrying default upstream 'make hook'..."
    if ! make -C "$RX3_TOOLKIT_SRC" hook >"$BUILD_LOG" 2>&1; then
      tail -n 30 "$BUILD_LOG" >&2 || true
      die "Upstream 'make hook' failed (see $BUILD_LOG)"
    fi
  fi
else
  die "Upstream Makefile missing 'hook:' target in $RX3_TOOLKIT_SRC — repo layout may have changed"
fi

# 4. Locate built librx3_core.so
BUILT_SO=""
for cand in \
  "$RX3_TOOLKIT_SRC/build/librx3_core.so" \
  "$RX3_TOOLKIT_SRC/librx3_core.so"; do
  if [ -f "$cand" ]; then
    BUILT_SO="$cand"
    break
  fi
done
if [ -z "$BUILT_SO" ]; then
  BUILT_SO="$(find "$RX3_TOOLKIT_SRC" -maxdepth 4 -type f -name 'librx3_core*.so' 2>/dev/null | head -n 1 || true)"
fi
[ -n "$BUILT_SO" ] && [ -f "$BUILT_SO" ] || die "Build succeeded but librx3_core.so was not found in $RX3_TOOLKIT_SRC"

log "Built hook: $BUILT_SO ($(wc -c < "$BUILT_SO" | tr -d ' ') bytes)"

# 5. Strict ARM32 soft-float EABI5 / glibc 2.13 compatibility checks
if command -v readelf >/dev/null 2>&1; then
  hdr="$(readelf -h "$BUILT_SO" 2>/dev/null || true)"
  if ! printf '%s\n' "$hdr" | grep -q 'ELF32' || ! printf '%s\n' "$hdr" | grep -q 'ARM'; then
    die "Incompatible binary (expected ELF32 ARM): $BUILT_SO"
  fi
  if ! printf '%s\n' "$hdr" | grep -qE 'DYN \(Shared object file\)'; then
    die "Incompatible binary (expected ET_DYN shared object): $BUILT_SO"
  fi
  attrs="$(readelf -A "$BUILT_SO" 2>/dev/null || true)"
  if printf '%s\n' "$attrs" | grep -q 'Tag_ABI_VFP_args: VFP registers'; then
    die "Incompatible ABI: $BUILT_SO uses hard-float (VFP registers), but XDJ-RX3 rbp is soft-float EABI5!"
  fi
fi

if command -v nm >/dev/null 2>&1; then
  undefs="$(nm -u -D "$BUILT_SO" 2>/dev/null || true)"
  # Clang -O2 can emit bcmp instead of memcmp, which glibc 2.13 does NOT export
  if printf '%s\n' "$undefs" | grep -qw 'bcmp'; then
    die "Incompatible symbol: $BUILT_SO references undefined 'bcmp' (absent in XDJ-RX3 glibc 2.13)!"
  fi
  bad_syms="$(printf '%s\n' "$undefs" | grep -E '__isoc23_|_time64|__clock_.*64|__gettimeofday64|__nanosleep64' || true)"
  if [ -n "$bad_syms" ]; then
    die "Incompatible glibc 2.34+/t64 symbols in $BUILT_SO: $(printf '%s' "$bad_syms" | tr '\n' ' ')"
  fi
fi

if command -v readelf >/dev/null 2>&1; then
  bad_vers="$(readelf -V "$BUILT_SO" 2>/dev/null | grep -oE 'GLIBC_2\.(1[4-9]|[2-9][0-9])' | sort -u | tr '\n' ' ' || true)"
  if [ -n "$bad_vers" ]; then
    die "Incompatible glibc symbol versions in $BUILT_SO (max 2.13 on XDJ-RX3): $bad_vers"
  fi
fi

# 6. Install into deploy/prime4/rx3toolkit.so + manifest
mkdir -p "$(dirname "$OUT_SO")"
install -m 0755 "$BUILT_SO" "$OUT_SO"
sha="$(sha256sum "$OUT_SO" | awk '{print $1}')"
sz="$(wc -c < "$OUT_SO" | tr -d ' ')"

MANIFEST="${OUT_SO%.so}.manifest"
cat > "$MANIFEST" <<EOF
name=rx3-toolkit
source_repo=$RX3_TOOLKIT_REPO
source_ref=$RX3_TOOLKIT_REF
source_rev=$SRC_REV
target_model=rx3
target_firmware=XDJ-RX3-v1.20
output_file=$(basename "$OUT_SO")
size_bytes=$sz
sha256=$sha
abi_verified=arm32-softfloat-glibc213-no-bcmp
EOF
chmod 0644 "$MANIFEST"

# Keep outputs accessible if invoked under sudo
if [ "$(id -u)" -eq 0 ] && [ -n "${SUDO_UID:-}" ] && [ -n "${SUDO_GID:-}" ]; then
  chown "$SUDO_UID:$SUDO_GID" "$OUT_SO" "$MANIFEST" 2>/dev/null || true
fi

log "OK: installed $OUT_SO ($sz bytes, sha256:${sha:0:12}, rev:$SRC_REV)"
log "    XDJ-RX3 ONLY — launch.sh disables it automatically on XDJ-XZ."
