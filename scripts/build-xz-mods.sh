#!/usr/bin/env bash
# =============================================================================
# build-xz-mods.sh — Native Ubuntu/Debian Linux builder for OpticMystic/XZ-Mods
# companion ARM runtime (OpticMystic/xdj-xz-toolkit, MIT) strictly for
# Pioneer XDJ-XZ v1.26 on DualBoot Engine Prime4 (Denon Prime 4 / JC11).
#
# Runs 100% natively on Linux (Ubuntu/Debian) — NO PowerShell, NO Windows,
# NO Docker required! Mirrors scripts/shims/Makefile cross-compilation:
#   arm-linux-gnueabi-gcc -O2 -march=armv5t -mfloat-abi=soft
#     -fno-stack-protector -fno-builtin-bcmp -U_TIME_BITS -U_FILE_OFFSET_BITS
#     -fPIC -shared (linking against XDJ-XZ rootfs glibc 2.13).
#
# IMPORTANT:
#   - XDJ-XZ ONLY! Never install or LD_PRELOAD this library on XDJ-RX3.
#   - https://github.com/OpticMystic/XZ-Mods is the desktop app (Windows/macOS);
#     its open-source MIT device toolkit lives at:
#       https://github.com/OpticMystic/xdj-xz-toolkit.git
#     (mods/ + vendor/tools/xz_runtime/).
#   - Output: deploy/prime4/xzmods.so (+ xzmods.manifest + xzmods.conf)
#
# Options:
#   --modules=LIST       Comma-separated modules: stems,themes,games,all,none (default: all)
#   --xz-rootfs=PATH     Path to extracted XDJ-XZ v1.26 rootfs (auto-detected if omitted)
#   --write-config-only  Write xzmods.conf without cloning/compiling
#   --dry-run-plan       Inspect --src and print native Linux compile plan (JSON), then exit
#   --install-deps       Install missing Ubuntu/Debian cross-build deps (root/sudo)
#   --src=PATH           Use an existing local clone of OpticMystic/xdj-xz-toolkit
#   --repo=URL           Override git repository URL
#   --ref=BRANCH_OR_SHA  Override git branch/tag/commit (default: main)
#   --out=PATH           Output .so path (default: deploy/prime4/xzmods.so)
#   --optional           Exit 0 with warning if deps/clone/build fail
#   --check              Only verify whether Linux ARM cross-build tools exist
#   -h, --help           Show help
# =============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

XZ_MODS_DESKTOP_URL="https://github.com/OpticMystic/XZ-Mods"
XZ_MODS_REPO="${XZ_MODS_REPO:-https://github.com/OpticMystic/xdj-xz-toolkit.git}"
XZ_MODS_REF="${XZ_MODS_REF:-main}"
XZ_MODS_SRC="${XZ_MODS_SRC:-$REPO_ROOT/.cache/xz-mods-src}"
XZ_ROOTFS="${XZ_ROOTFS:-}"
OUT_SO="${XZ_MODS_OUT:-$REPO_ROOT/deploy/prime4/xzmods.so}"
MODULES_RAW="${XZ_MODS_MODULES:-all}"
CROSS="${CROSS:-arm-linux-gnueabi-}"

INSTALL_DEPS=0
OPTIONAL=0
CHECK_ONLY=0
USER_SRC=0
WRITE_CONFIG_ONLY=0
DRY_RUN_PLAN=0

for arg in "$@"; do
  case "$arg" in
    --modules=*)         MODULES_RAW="${arg#*=}" ;;
    --xz-rootfs=*)       XZ_ROOTFS="${arg#*=}" ;;
    --write-config-only) WRITE_CONFIG_ONLY=1 ;;
    --dry-run-plan)      DRY_RUN_PLAN=1 ;;
    --install-deps)      INSTALL_DEPS=1 ;;
    --optional)          OPTIONAL=1 ;;
    --check)             CHECK_ONLY=1 ;;
    --src=*)             XZ_MODS_SRC="${arg#*=}"; USER_SRC=1 ;;
    --repo=*)            XZ_MODS_REPO="${arg#*=}" ;;
    --ref=*)             XZ_MODS_REF="${arg#*=}" ;;
    --out=*)             OUT_SO="${arg#*=}" ;;
    -h|--help)
      sed -n '2,33p' "$0" | sed 's/^# \?//'
      exit 0
      ;;
    *)
      echo "[xz-mods][ERROR] Unknown option: $arg" >&2
      exit 2
      ;;
  esac
done

log()  { printf '[xz-mods] %s\n' "$*"; }
warn() { printf '[xz-mods][WARN] %s\n' "$*" >&2; }
die()  {
  printf '[xz-mods][ERROR] %s\n' "$*" >&2
  if [ "$OPTIONAL" -eq 1 ]; then
    warn "Continuing without xzmods.so (--optional); core XDJ-XZ/RX3 unaffected."
    exit 0
  fi
  exit 1
}

# Auto-detect extracted XDJ-XZ v1.26 rootfs if not explicitly passed
if [ -z "$XZ_ROOTFS" ]; then
  for cand in \
    "$REPO_ROOT/extracted/XDJXZ-rootfs" \
    "$REPO_ROOT/extracted/xz-rootfs" \
    "/data/xz-run"; do
    if [ -d "$cand/lib" ] && [ -x "$cand/lib/ld-linux.so.3" ]; then
      XZ_ROOTFS="$cand"
      break
    fi
  done
fi

# Parse and validate requested modules
MOD_STEMS=0
MOD_THEMES=0
MOD_GAMES=0
parse_modules() {
  local raw="${1,,}"
  raw="${raw// /}"
  if [ -z "$raw" ]; then
    echo "[xz-mods][ERROR] Empty --modules list. Expected: stems,themes,games,all, or none" >&2
    exit 2
  fi
  local IFS=','
  for tok in $raw; do
    case "$tok" in
      all|wszystko)
        MOD_STEMS=1
        MOD_THEMES=1
        MOD_GAMES=1
        ;;
      none|brak)
        MOD_STEMS=0
        MOD_THEMES=0
        MOD_GAMES=0
        ;;
      stems|stem|overcue)
        MOD_STEMS=1
        ;;
      themes|theme|motywy|ui)
        MOD_THEMES=1
        ;;
      games|game|gry|extras)
        MOD_GAMES=1
        ;;
      *)
        echo "[xz-mods][ERROR] Unknown XZ-Mods module '$tok'. Allowed: stems,themes,games,all,none" >&2
        exit 2
        ;;
    esac
  done
}

build_modules_csv() {
  local list=()
  [ "$MOD_STEMS" -eq 1 ] && list+=(stems)
  [ "$MOD_THEMES" -eq 1 ] && list+=(themes)
  [ "$MOD_GAMES" -eq 1 ] && list+=(games)
  if [ "${#list[@]}" -eq 0 ]; then
    echo "none"
  else
    local IFS=','
    echo "${list[*]}"
  fi
}

parse_modules "$MODULES_RAW"
MODULES_CSV="$(build_modules_csv)"

CONF_FILE="${OUT_SO%.so}.conf"
MANIFEST="${OUT_SO%.so}.manifest"
ORCH_OUT="$(dirname "$OUT_SO")/xzmods-orchestrator.sh"

write_conf() {
  mkdir -p "$(dirname "$CONF_FILE")"
  cat > "$CONF_FILE" <<EOF
# Generated by scripts/build-xz-mods.sh (native Ubuntu/Debian Linux build)
# Target: DualBoot Engine Prime4 (XDJ-XZ v1.26 ONLY)
# Desktop project: $XZ_MODS_DESKTOP_URL
# Device toolkit:  $XZ_MODS_REPO
XZMODS_MODULES=$MODULES_CSV
XZMODS_STEMS=$MOD_STEMS
XZMODS_THEMES=$MOD_THEMES
XZMODS_GAMES=$MOD_GAMES
EOF
  chmod 0644 "$CONF_FILE"
  if [ "$(id -u)" -eq 0 ] && [ -n "${SUDO_UID:-}" ] && [ -n "${SUDO_GID:-}" ]; then
    chown "$SUDO_UID:$SUDO_GID" "$CONF_FILE" 2>/dev/null || true
  fi
}

# Pure-Python Linux build-plan generator: inspects upstream source tree directly
# (including parsing hints from build_hook.ps1 / Dockerfile.cross as plain text
# without executing PowerShell or Docker).
generate_linux_plan() {
  local src_dir="$1"
  local plan_out="$2"
  python3 - "$src_dir" "$REPO_ROOT" "$XZ_ROOTFS" "$MOD_STEMS" "$MOD_THEMES" "$MOD_GAMES" "$plan_out" <<'PY'
import json
import os
import re
import sys

src_dir, repo_root, xz_rootfs, mod_stems, mod_themes, mod_games, plan_out = sys.argv[1:8]
mod_stems = int(mod_stems) == 1
mod_themes = int(mod_themes) == 1
mod_games = int(mod_games) == 1

src_dir = os.path.abspath(src_dir)
repo_root = os.path.abspath(repo_root)

def read_text(path):
    try:
        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            return f.read()
    except OSError:
        return ""

def has_main_symbol(c_path):
    txt = read_text(c_path)
    # Strip C comments before scanning for a standalone main()
    txt = re.sub(r"/\*.*?\*/", "", txt, flags=re.S)
    txt = re.sub(r"//.*", "", txt)
    return bool(re.search(r"\b(?:int|void)\s+main\s*\(", txt))

def is_test_or_host_file(rel_path):
    low = rel_path.lower().replace("\\", "/")
    base = os.path.basename(low)
    if any(tok in low for tok in ("/test/", "/tests/", "/bench/", "/examples/", "/host/", "/windows/", "/win32/")):
        return True
    if base.startswith("test_") or base.endswith("_test.c") or base.startswith("bench_") or base.endswith("_win.c"):
        return True
    return False

# 1. Discover DirectFB 1.4 and toolkit include dirs natively on Linux
include_dirs = []
def add_inc(p):
    if p and os.path.isdir(p):
        ap = os.path.abspath(p)
        if ap not in include_dirs:
            include_dirs.append(ap)

for cand in (
    os.path.join(src_dir, "vendor", "tools", "xz_runtime"),
    os.path.join(src_dir, "vendor", "build"),
    os.path.join(src_dir, "vendor", "build", "include"),
    os.path.join(src_dir, "vendor", "build", "directfb"),
    os.path.join(src_dir, "vendor", "build", "directfb", "include"),
    os.path.join(src_dir, "mods"),
    os.path.join(src_dir, "mods", "include"),
    os.path.join(src_dir, "mods", "audio"),
    os.path.join(src_dir, "include"),
    os.path.join(repo_root, ".cache", "directfb-1.4.0", "include"),
    os.path.join(repo_root, ".cache", "directfb-1.4.0", "src"),
    os.path.join(repo_root, ".cache", "directfb-1.4.0", "lib"),
    os.path.join(repo_root, ".cache", "directfb-1.4.0", "lib", "direct"),
):
    add_inc(cand)

if xz_rootfs:
    for sub in ("usr/include/directfb", "usr/include"):
        add_inc(os.path.join(xz_rootfs, sub))

# 2. Extract plain-text -D defines, -l libs, and .c hints from build_hook.ps1 / Dockerfile.cross
extra_defines = []
extra_libs = []
hint_sources = []
hint_files = []
for rel in (
    os.path.join("vendor", "tools", "xz_runtime", "build_hook.ps1"),
    os.path.join("vendor", "tools", "xz_runtime", "Dockerfile.cross"),
    os.path.join("vendor", "tools", "xz_runtime", "orchestrator.sh"),
    "build_hook.ps1",
    "Dockerfile.cross",
):
    p = os.path.join(src_dir, rel)
    if not os.path.isfile(p):
        continue
    hint_files.append(rel.replace("\\", "/"))
    txt = read_text(p)
    # Match safe -DFOO or -DFOO=BAR tokens (ignore shell/PS variable expansions)
    for m in re.findall(r"(?:^|[\s\"'`])-D([A-Za-z_][A-Za-z0-9_]*(?:=[A-Za-z0-9_.\"'-]+)?)", txt):
        if "$" in m or "`" in m:
            continue
        tok = "-D" + m
        if tok not in extra_defines:
            extra_defines.append(tok)
    for m in re.findall(r"(?:^|[\s\"'`])-l([a-zA-Z0-9_+-]+)", txt):
        if m in ("dl", "pthread", "m", "rt", "z", "directfb", "direct", "fusion", "c", "gcc_s"):
            tok = "-l" + m
            if tok not in extra_libs:
                extra_libs.append(tok)
    for m in re.findall(r"([A-Za-z0-9_./\\-]+\.c)\b", txt):
        norm = m.replace("\\", "/").lstrip("./")
        for base in (src_dir, os.path.join(src_dir, "vendor", "tools", "xz_runtime"), os.path.join(src_dir, "mods")):
            cand = os.path.abspath(os.path.join(base, norm))
            if os.path.isfile(cand) and cand not in hint_sources:
                hint_sources.append(cand)

# 3. Collect core hook source(s) & module-selected companion sources
core_sources = []
optional_sources = []
excluded_sources = []

def add_src(bucket, path, reason_if_skip=None):
    ap = os.path.abspath(path)
    rel = os.path.relpath(ap, src_dir).replace("\\", "/")
    if is_test_or_host_file(rel):
        excluded_sources.append({"path": ap, "reason": "test/host file"})
        return
    if has_main_symbol(ap):
        excluded_sources.append({"path": ap, "reason": "contains main()"})
        return
    if ap not in core_sources and ap not in optional_sources:
        bucket.append(ap)
        # Also include its parent directory for local headers
        add_inc(os.path.dirname(ap))

# Core runtime hook sources (always required for XDJ-XZ runtime)
runtime_dir = os.path.join(src_dir, "vendor", "tools", "xz_runtime")
if os.path.isdir(runtime_dir):
    for root, _, files in os.walk(runtime_dir):
        for fn in sorted(files):
            if not fn.endswith(".c"):
                continue
            full = os.path.join(root, fn)
            rel = os.path.relpath(full, src_dir).replace("\\", "/")
            if "hook" in fn.lower():
                add_src(core_sources, full)
            else:
                add_src(optional_sources, full)

# Any .c explicitly referenced by build_hook.ps1 / Dockerfile.cross
for hs in hint_sources:
    rel_low = os.path.relpath(hs, src_dir).replace("\\", "/").lower()
    if any(k in rel_low for k in ("audio", "stem", "overcue")) and not mod_stems:
        excluded_sources.append({"path": hs, "reason": "stems module disabled"})
        continue
    if "theme" in rel_low and not mod_themes:
        excluded_sources.append({"path": hs, "reason": "themes module disabled"})
        continue
    if "game" in rel_low and not mod_games:
        excluded_sources.append({"path": hs, "reason": "games module disabled"})
        continue
    add_src(core_sources, hs)

# Module-scoped companion C sources under mods/
mods_dir = os.path.join(src_dir, "mods")
if os.path.isdir(mods_dir):
    for root, _, files in os.walk(mods_dir):
        for fn in sorted(files):
            if not fn.endswith(".c"):
                continue
            full = os.path.join(root, fn)
            rel_low = os.path.relpath(full, src_dir).replace("\\", "/").lower()
            is_stem = any(k in rel_low for k in ("audio", "stem", "overcue"))
            is_theme = "theme" in rel_low
            is_game = "game" in rel_low
            if is_stem and not mod_stems:
                excluded_sources.append({"path": full, "reason": "stems module disabled"})
                continue
            if is_theme and not mod_themes:
                excluded_sources.append({"path": full, "reason": "themes module disabled"})
                continue
            if is_game and not mod_games:
                excluded_sources.append({"path": full, "reason": "games module disabled"})
                continue
            add_src(optional_sources, full)

# Fallback: if no core hook found in vendor/tools/xz_runtime, promote any *hook*.c at top level
if not core_sources:
    for root, dirs, files in os.walk(src_dir):
        depth = os.path.relpath(root, src_dir).count(os.sep)
        if depth > 4:
            dirs[:] = []
            continue
        for fn in sorted(files):
            if fn.endswith(".c") and "hook" in fn.lower():
                add_src(core_sources, os.path.join(root, fn))

# Promote core_sources order so hook.c comes first
core_sources.sort(key=lambda p: (0 if os.path.basename(p).lower() == "hook.c" else 1, p))

# 4. Determine safe XDJ-XZ soft-float libraries available in rootfs (when supplied)
link_libs = []
def rootfs_has_lib(name):
    if not xz_rootfs:
        return name in ("dl", "pthread", "m", "rt")
    for sub in ("lib", "usr/lib"):
        d = os.path.join(xz_rootfs, sub)
        if not os.path.isdir(d):
            continue
        for fn in os.listdir(d):
            if fn == f"lib{name}.so" or fn.startswith(f"lib{name}.so.") or fn == f"lib{name}.a":
                return True
    return False

for candidate in ("dl", "pthread", "m", "rt", "z"):
    if f"-l{candidate}" in extra_libs or candidate in ("dl", "pthread"):
        if rootfs_has_lib(candidate):
            tok = f"-l{candidate}"
            if tok not in link_libs:
                link_libs.append(tok)

# Add DirectFB runtime libs only if requested by upstream hints and present in rootfs
for candidate in ("directfb", "direct", "fusion"):
    if f"-l{candidate}" in extra_libs and rootfs_has_lib(candidate):
        tok = f"-l{candidate}"
        if tok not in link_libs:
            link_libs.append(tok)

plan = {
    "src_dir": src_dir,
    "xz_rootfs": xz_rootfs,
    "modules": {
        "stems": mod_stems,
        "themes": mod_themes,
        "games": mod_games,
    },
    "hint_files": hint_files,
    "include_dirs": include_dirs,
    "extra_defines": extra_defines,
    "core_sources": core_sources,
    "optional_sources": optional_sources,
    "excluded_sources": excluded_sources,
    "link_libs": link_libs,
    "orchestrator": (
        os.path.join(runtime_dir, "orchestrator.sh")
        if os.path.isfile(os.path.join(runtime_dir, "orchestrator.sh"))
        else ""
    ),
}

with open(plan_out, "w", encoding="utf-8") as f:
    json.dump(plan, f, indent=2)
PY
}

if [ "$WRITE_CONFIG_ONLY" -eq 1 ]; then
  write_conf
  log "Wrote config $CONF_FILE (modules=$MODULES_CSV)"
  exit 0
fi

if [ "$DRY_RUN_PLAN" -eq 1 ]; then
  [ -d "$XZ_MODS_SRC" ] || { echo "[xz-mods][ERROR] --dry-run-plan requires existing --src=DIR ($XZ_MODS_SRC)" >&2; exit 2; }
  tmp_plan="$(mktemp)"
  trap 'rm -f "$tmp_plan"' EXIT
  generate_linux_plan "$XZ_MODS_SRC" "$tmp_plan"
  cat "$tmp_plan"
  exit 0
fi

if [ "$MODULES_CSV" = "none" ]; then
  write_conf
  rm -f "$OUT_SO" "$MANIFEST" "$ORCH_OUT"
  log "No modules selected (modules=none); wrote $CONF_FILE and cleared stale xzmods.so"
  exit 0
fi

check_deps() {
  local missing=()
  if ! command -v "${CROSS}gcc" >/dev/null 2>&1 && ! command -v clang >/dev/null 2>&1; then
    missing+=(gcc-arm-linux-gnueabi)
  fi
  if ! command -v "${CROSS}readelf" >/dev/null 2>&1 && ! command -v readelf >/dev/null 2>&1; then
    missing+=(binutils-arm-linux-gnueabi)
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
  local pkgs="pkg-config zlib1g-dev"
  for p in $missing_str; do
    case "$p" in
      gcc-arm-linux-gnueabi)      pkgs="$pkgs gcc-arm-linux-gnueabi binutils-arm-linux-gnueabi clang lld" ;;
      binutils-arm-linux-gnueabi) pkgs="$pkgs binutils-arm-linux-gnueabi" ;;
      clang)                      pkgs="$pkgs clang" ;;
      lld)                        pkgs="$pkgs lld" ;;
      python3)                    pkgs="$pkgs python3" ;;
      git)                        pkgs="$pkgs git" ;;
      make)                       pkgs="$pkgs make" ;;
    esac
  done
  if [ "$(id -u)" -eq 0 ]; then
    log "Installing Ubuntu/Debian ARM32 cross-build deps:$pkgs ..."
    DEBIAN_FRONTEND=noninteractive apt-get update -qq
    # shellcheck disable=SC2086
    DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $pkgs
  elif command -v sudo >/dev/null 2>&1; then
    log "Installing Ubuntu/Debian ARM32 cross-build deps via sudo:$pkgs ..."
    sudo DEBIAN_FRONTEND=noninteractive apt-get update -qq
    # shellcheck disable=SC2086
    sudo DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $pkgs
  else
    return 1
  fi
}

if [ "$CHECK_ONLY" -eq 1 ]; then
  if miss="$(check_deps)"; then
    log "OK: Linux ARM32 cross-build tools available (CROSS=$CROSS, modules=$MODULES_CSV, xz_rootfs=${XZ_ROOTFS:-none})"
    exit 0
  else
    warn "Missing tools for xz-mods: $miss"
    exit 1
  fi
fi

# Always persist chosen module configuration for runtime/inspection
write_conf
log "Selected XDJ-XZ modules: $MODULES_CSV (stems=$MOD_STEMS, themes=$MOD_THEMES, games=$MOD_GAMES)"
[ -n "$XZ_ROOTFS" ] && log "Using XDJ-XZ v1.26 rootfs sysroot: $XZ_ROOTFS" \
  || warn "No XDJ-XZ rootfs found (--xz-rootfs=PATH) — symbol/NEEDED verification will be limited."

if ! miss="$(check_deps)"; then
  if [ "$INSTALL_DEPS" -eq 1 ]; then
    if ! install_deps_ubuntu "$miss"; then
      die "Missing tools ($miss) and auto-install failed. Install: sudo apt-get install -y gcc-arm-linux-gnueabi binutils-arm-linux-gnueabi clang lld python3 git make zlib1g-dev pkg-config"
    fi
    miss="$(check_deps)" || die "Still missing tools after install: $miss"
  else
    die "Missing tools ($miss). Re-run with --install-deps or: sudo apt-get install -y gcc-arm-linux-gnueabi binutils-arm-linux-gnueabi clang lld python3 git make zlib1g-dev pkg-config"
  fi
fi

# 1. Fetch or update OpticMystic/xdj-xz-toolkit (MIT companion to XZ-Mods)
if [ "$USER_SRC" -eq 1 ]; then
  [ -d "$XZ_MODS_SRC" ] || die "Provided --src directory does not exist: $XZ_MODS_SRC"
  log "Using local xdj-xz-toolkit source: $XZ_MODS_SRC"
else
  mkdir -p "$(dirname "$XZ_MODS_SRC")"
  if [ -d "$XZ_MODS_SRC/.git" ]; then
    log "Updating cached xdj-xz-toolkit ($XZ_MODS_REF) in $XZ_MODS_SRC ..."
    if ! git -C "$XZ_MODS_SRC" fetch --depth 1 origin "$XZ_MODS_REF" 2>/dev/null; then
      warn "Could not fetch updates from $XZ_MODS_REPO — continuing with cached checkout"
    else
      git -C "$XZ_MODS_SRC" checkout -q FETCH_HEAD || warn "Checkout FETCH_HEAD failed — keeping current HEAD"
    fi
  else
    log "Cloning $XZ_MODS_REPO ($XZ_MODS_REF) -> $XZ_MODS_SRC ..."
    rm -rf "$XZ_MODS_SRC"
    if ! git clone --depth 1 --branch "$XZ_MODS_REF" "$XZ_MODS_REPO" "$XZ_MODS_SRC" 2>/dev/null; then
      if ! git clone --depth 1 "$XZ_MODS_REPO" "$XZ_MODS_SRC"; then
        die "Failed to clone $XZ_MODS_REPO (desktop repo: $XZ_MODS_DESKTOP_URL)"
      fi
      if [ "$XZ_MODS_REF" != "main" ]; then
        git -C "$XZ_MODS_SRC" fetch --depth 1 origin "$XZ_MODS_REF" && \
          git -C "$XZ_MODS_SRC" checkout -q FETCH_HEAD || \
          die "Failed to checkout ref $XZ_MODS_REF"
      fi
    fi
  fi
fi

SRC_REV="$(git -C "$XZ_MODS_SRC" rev-parse --short=12 HEAD 2>/dev/null || echo 'local')"
log "Source revision: $SRC_REV"

# 2. Ensure DirectFB 1.4.0 headers exist natively on Linux (reuse install.sh cache)
DFB_CACHE="$REPO_ROOT/.cache/directfb-1.4.0"
if [ ! -d "$DFB_CACHE/include" ] && [ ! -d "$XZ_MODS_SRC/vendor/build" ] && command -v git >/dev/null 2>&1; then
  log "Fetching DirectFB 1.4.0 headers into $DFB_CACHE (pinned commit)..."
  mkdir -p "$REPO_ROOT/.cache"
  if git clone --depth 1 --branch DIRECTFB_1_4_0 https://github.com/Distrotech/DirectFB.git "$DFB_CACHE" >>/dev/null 2>&1; then
    DFB_PIN="243d71d1cfa67ab3963590fe39b25d93a53333dc"
    if [ "$(git -C "$DFB_CACHE" rev-parse HEAD 2>/dev/null || true)" != "$DFB_PIN" ]; then
      git -C "$DFB_CACHE" fetch --depth 1 origin "$DFB_PIN" >/dev/null 2>&1 \
        && git -C "$DFB_CACHE" checkout -q FETCH_HEAD >/dev/null 2>&1 || true
    fi
  else
    warn "Could not clone DirectFB 1.4.0 headers — continuing with repo/rootfs headers"
  fi
fi

# 3. Static Prime 4 safety scan (warn loudly on watchdog/reboot/hardcoded mounts)
for scan_dir in "$XZ_MODS_SRC/mods" "$XZ_MODS_SRC/vendor/tools/xz_runtime"; do
  if [ -d "$scan_dir" ]; then
    if grep -rnE '/dev/watchdog|system\(["'\'']reboot' "$scan_dir" 2>/dev/null | head -n 5 | grep -q .; then
      warn "Upstream xdj-xz-toolkit references /dev/watchdog or reboot in $scan_dir — verify before gig use!"
    fi
  fi
done

# 4. Build Linux compilation plan (pure Python, NO PowerShell / NO Docker)
BUILD_DIR="$REPO_ROOT/.cache/xz-mods-build"
BUILD_LOG="$REPO_ROOT/.cache/xz-mods-build.log"
PLAN_JSON="$BUILD_DIR/plan.json"
mkdir -p "$BUILD_DIR"
rm -f "$BUILD_LOG" "$PLAN_JSON"
rm -rf "$BUILD_DIR/obj"
mkdir -p "$BUILD_DIR/obj"

generate_linux_plan "$XZ_MODS_SRC" "$PLAN_JSON"
log "Linux build plan generated ($PLAN_JSON)"

# Helper to select the best native Linux ARM32 soft-float compiler
CC_BIN=""
CC_MODE=""
if command -v "${CROSS}gcc" >/dev/null 2>&1; then
  CC_BIN="${CROSS}gcc"
  CC_MODE="gcc"
elif command -v clang >/dev/null 2>&1 && (command -v ld.lld >/dev/null 2>&1 || command -v lld >/dev/null 2>&1); then
  CC_BIN="clang"
  CC_MODE="clang"
fi

# Base glibc-2.13-safe ARM32 soft-float flags (mirrors scripts/shims/Makefile)
BASE_CFLAGS=(
  -O2 -march=armv5t -mfloat-abi=soft
  -fno-stack-protector -fno-builtin-bcmp -fPIC
  -U_TIME_BITS -U_FILE_OFFSET_BITS
  -Wall -Wno-unused-parameter -Wno-unused-function
  -DXZMODS_PLATFORM_PRIME4=1
  -DXZMODS_STEMS="$MOD_STEMS"
  -DXZMODS_THEMES="$MOD_THEMES"
  -DXZMODS_GAMES="$MOD_GAMES"
)
if [ "$CC_MODE" = "clang" ]; then
  BASE_CFLAGS=(--target=arm-linux-gnueabi "${BASE_CFLAGS[@]}")
fi

BASE_LDFLAGS=(-shared)
if [ "$CC_MODE" = "clang" ]; then
  BASE_LDFLAGS+=(-fuse-ld=lld)
fi
if [ -n "$XZ_ROOTFS" ] && [ -d "$XZ_ROOTFS/lib" ]; then
  BASE_LDFLAGS+=("-L$XZ_ROOTFS/lib")
  [ -d "$XZ_ROOTFS/usr/lib" ] && BASE_LDFLAGS+=("-L$XZ_ROOTFS/usr/lib")
  if [ -d "$XZ_ROOTFS/usr/lib" ]; then
    BASE_LDFLAGS+=("-Wl,-rpath-link,$XZ_ROOTFS/lib:$XZ_ROOTFS/usr/lib")
  else
    BASE_LDFLAGS+=("-Wl,-rpath-link,$XZ_ROOTFS/lib")
  fi
fi

# Load parsed plan values safely
mapfile -t PLAN_INCS < <(python3 -c 'import json,sys; print("\n".join(json.load(open(sys.argv[1]))["include_dirs"]))' "$PLAN_JSON")
mapfile -t PLAN_DEFS < <(python3 -c 'import json,sys; print("\n".join(json.load(open(sys.argv[1]))["extra_defines"]))' "$PLAN_JSON")
mapfile -t PLAN_CORE < <(python3 -c 'import json,sys; print("\n".join(json.load(open(sys.argv[1]))["core_sources"]))' "$PLAN_JSON")
mapfile -t PLAN_OPT  < <(python3 -c 'import json,sys; print("\n".join(json.load(open(sys.argv[1]))["optional_sources"]))' "$PLAN_JSON")
mapfile -t PLAN_LIBS < <(python3 -c 'import json,sys; print("\n".join(json.load(open(sys.argv[1]))["link_libs"]))' "$PLAN_JSON")
PLAN_ORCH="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["orchestrator"])' "$PLAN_JSON")"

EXTRA_INC_FLAGS=()
for inc in "${PLAN_INCS[@]}"; do
  [ -n "$inc" ] && EXTRA_INC_FLAGS+=("-I$inc")
done
EXTRA_DEF_FLAGS=()
for def in "${PLAN_DEFS[@]}"; do
  [ -n "$def" ] && EXTRA_DEF_FLAGS+=("$def")
done
EXTRA_LIB_FLAGS=()
for lb in "${PLAN_LIBS[@]}"; do
  [ -n "$lb" ] && EXTRA_LIB_FLAGS+=("$lb")
done

BUILT_SO=""

# Strategy A: native Makefile hook/runtime target (if upstream provides one)
try_make_target() {
  local mk_dir="$1"
  local mk_target="$2"
  [ -f "$mk_dir/Makefile" ] || return 1
  grep -qE "^${mk_target}:" "$mk_dir/Makefile" || return 1
  local extra_cf="-fno-builtin-bcmp -mfloat-abi=soft -U_TIME_BITS -U_FILE_OFFSET_BITS -DXZMODS_STEMS=$MOD_STEMS -DXZMODS_THEMES=$MOD_THEMES -DXZMODS_GAMES=$MOD_GAMES"
  log "Strategy A: make -C $mk_dir $mk_target (logging to $BUILD_LOG)"
  if make -C "$mk_dir" "$mk_target" CROSS="$CROSS" EXTRA_CFLAGS="$extra_cf" >>"$BUILD_LOG" 2>&1; then
    return 0
  fi
  if make -C "$mk_dir" "$mk_target" >>"$BUILD_LOG" 2>&1; then
    return 0
  fi
  return 1
}

for mk_dir in "$XZ_MODS_SRC" "$XZ_MODS_SRC/vendor/tools/xz_runtime" "$XZ_MODS_SRC/mods"; do
  for tgt in hook runtime xz-hook; do
    if try_make_target "$mk_dir" "$tgt"; then
      break 2
    fi
  done
done

find_built_so() {
  local cand
  for cand in \
    "$XZ_MODS_SRC/build/libxz-directfb-hook-repo-built-abi14.so" \
    "$XZ_MODS_SRC/build/libxz-directfb-hook.so" \
    "$XZ_MODS_SRC/build/libxz_mods.so" \
    "$XZ_MODS_SRC/build/xzmods.so" \
    "$XZ_MODS_SRC/vendor/tools/xz_runtime/libxz-directfb-hook-repo-built-abi14.so" \
    "$XZ_MODS_SRC/vendor/tools/xz_runtime/libxz-directfb-hook.so" \
    "$XZ_MODS_SRC/libxz-directfb-hook.so"; do
    if [ -f "$cand" ]; then
      echo "$cand"
      return 0
    fi
  done
  find "$XZ_MODS_SRC" -maxdepth 5 -type f \( -name 'libxz*hook*.so' -o -name 'libxz*mod*.so' -o -name 'xzmods*.so' \) 2>/dev/null | head -n 1 || true
}
BUILT_SO="$(find_built_so)"

# Strategy B: native Ubuntu/Debian Linux ARM32 soft-float compilation directly
# from discovered C sources + parsed build_hook.ps1/Dockerfile.cross flags.
if [ -z "$BUILT_SO" ] && [ -n "$CC_BIN" ] && [ "${#PLAN_CORE[@]}" -gt 0 ]; then
  log "Strategy B: native Linux ARM32 soft-float compile with $CC_BIN (${#PLAN_CORE[@]} core, ${#PLAN_OPT[@]} optional source(s))"
  {
    echo "=== build-xz-mods.sh native Linux build ==="
    echo "CC=$CC_BIN ($CC_MODE)"
    echo "XZ_ROOTFS=${XZ_ROOTFS:-<none>}"
    echo "MODULES=$MODULES_CSV"
    echo "DEFINES=${EXTRA_DEF_FLAGS[*]:-<none>}"
    echo "LIBS=${EXTRA_LIB_FLAGS[*]:-<none>}"
  } >> "$BUILD_LOG"

  CORE_OBJS=()
  CORE_OK=1
  idx=0
  for src in "${PLAN_CORE[@]}"; do
    [ -n "$src" ] || continue
    obj="$BUILD_DIR/obj/core_${idx}_$(basename "${src%.c}").o"
    idx=$((idx + 1))
    echo "[cc core] $src -> $obj" >> "$BUILD_LOG"
    if ! "$CC_BIN" "${BASE_CFLAGS[@]}" "${EXTRA_DEF_FLAGS[@]}" "${EXTRA_INC_FLAGS[@]}" -c "$src" -o "$obj" >>"$BUILD_LOG" 2>&1; then
      warn "Core source failed to compile: $src (see $BUILD_LOG)"
      CORE_OK=0
      break
    fi
    CORE_OBJS+=("$obj")
  done

  OPT_OBJS=()
  if [ "$CORE_OK" -eq 1 ]; then
    for src in "${PLAN_OPT[@]}"; do
      [ -n "$src" ] || continue
      obj="$BUILD_DIR/obj/opt_${idx}_$(basename "${src%.c}").o"
      idx=$((idx + 1))
      echo "[cc opt] $src -> $obj" >> "$BUILD_LOG"
      if "$CC_BIN" "${BASE_CFLAGS[@]}" "${EXTRA_DEF_FLAGS[@]}" "${EXTRA_INC_FLAGS[@]}" -c "$src" -o "$obj" >>"$BUILD_LOG" 2>&1; then
        OPT_OBJS+=("$obj")
      else
        warn "Skipping optional module source that failed to compile cleanly on Linux: $(basename "$src") (see $BUILD_LOG)"
      fi
    done

    CAND_SO="$BUILD_DIR/xzmods.so"
    rm -f "$CAND_SO"
    echo "[ld full] ${CORE_OBJS[*]} ${OPT_OBJS[*]:-} -> $CAND_SO" >> "$BUILD_LOG"
    if "$CC_BIN" "${BASE_LDFLAGS[@]}" -o "$CAND_SO" "${CORE_OBJS[@]}" "${OPT_OBJS[@]}" "${EXTRA_LIB_FLAGS[@]}" >>"$BUILD_LOG" 2>&1; then
      BUILT_SO="$CAND_SO"
    elif [ "${#OPT_OBJS[@]}" -gt 0 ]; then
      warn "Linking with optional module objects failed; retrying core hook object(s) only..."
      echo "[ld core-only] ${CORE_OBJS[*]} -> $CAND_SO" >> "$BUILD_LOG"
      if "$CC_BIN" "${BASE_LDFLAGS[@]}" -o "$CAND_SO" "${CORE_OBJS[@]}" "${EXTRA_LIB_FLAGS[@]}" >>"$BUILD_LOG" 2>&1; then
        BUILT_SO="$CAND_SO"
      fi
    fi

    # Final fallback: retry with explicit undefined symbol tolerance disabled only if libdl/libc order matters
    if [ -z "$BUILT_SO" ] && [ -n "$XZ_ROOTFS" ] && [ -f "$XZ_ROOTFS/lib/libdl.so.2" ]; then
      echo "[ld rxz-libdl] ${CORE_OBJS[*]} -> $CAND_SO" >> "$BUILD_LOG"
      if "$CC_BIN" "${BASE_LDFLAGS[@]}" -o "$CAND_SO" "${CORE_OBJS[@]}" "$XZ_ROOTFS/lib/libdl.so.2" -lc "${EXTRA_LIB_FLAGS[@]}" >>"$BUILD_LOG" 2>&1; then
        BUILT_SO="$CAND_SO"
      fi
    fi
  fi
fi

if [ -z "$BUILT_SO" ] || [ ! -f "$BUILT_SO" ]; then
  [ -f "$BUILD_LOG" ] && tail -n 30 "$BUILD_LOG" >&2 || true
  die "Native Linux ARM32 build failed for $XZ_MODS_SRC (log: $BUILD_LOG, plan: $PLAN_JSON)"
fi

log "Built hook natively on Linux: $BUILT_SO ($(wc -c < "$BUILT_SO" | tr -d ' ') bytes)"

# 5. Strict ARM32 soft-float EABI5 / glibc 2.13 compatibility checks
READELF_BIN="readelf"
NM_BIN="nm"
command -v "${CROSS}readelf" >/dev/null 2>&1 && READELF_BIN="${CROSS}readelf"
command -v "${CROSS}nm" >/dev/null 2>&1 && NM_BIN="${CROSS}nm"

if command -v "$READELF_BIN" >/dev/null 2>&1; then
  hdr="$("$READELF_BIN" -h "$BUILT_SO" 2>/dev/null || true)"
  if ! printf '%s\n' "$hdr" | grep -q 'ELF32' || ! printf '%s\n' "$hdr" | grep -q 'ARM'; then
    die "Incompatible binary (expected ELF32 ARM): $BUILT_SO"
  fi
  if ! printf '%s\n' "$hdr" | grep -qE 'DYN \(Shared object file\)'; then
    die "Incompatible binary (expected ET_DYN shared object): $BUILT_SO"
  fi
  attrs="$("$READELF_BIN" -A "$BUILT_SO" 2>/dev/null || true)"
  if printf '%s\n' "$attrs" | grep -q 'Tag_ABI_VFP_args: VFP registers'; then
    die "Incompatible ABI: $BUILT_SO uses hard-float (VFP registers), but XDJ-XZ rbp is soft-float EABI5!"
  fi
fi

if command -v "$NM_BIN" >/dev/null 2>&1; then
  undefs="$("$NM_BIN" -u -D "$BUILT_SO" 2>/dev/null || true)"
  if printf '%s\n' "$undefs" | grep -qw 'bcmp'; then
    die "Incompatible symbol: $BUILT_SO references undefined 'bcmp' (absent in XDJ-XZ glibc 2.13)!"
  fi
  bad_syms="$(printf '%s\n' "$undefs" | grep -E '__isoc23_|_time64|__clock_.*64|__gettimeofday64|__nanosleep64|__select64|__pselect64|__ppoll64' || true)"
  if [ -n "$bad_syms" ]; then
    die "Incompatible glibc 2.34+/t64 symbols in $BUILT_SO: $(printf '%s' "$bad_syms" | tr '\n' ' ')"
  fi
fi

if command -v "$READELF_BIN" >/dev/null 2>&1; then
  bad_vers="$("$READELF_BIN" -V "$BUILT_SO" 2>/dev/null | grep -oE 'GLIBC_2\.(1[4-9]|[2-9][0-9])' | sort -u | tr '\n' ' ' || true)"
  if [ -n "$bad_vers" ]; then
    die "Incompatible glibc symbol versions in $BUILT_SO (max 2.13 on XDJ-XZ): $bad_vers"
  fi
  if [ -n "$XZ_ROOTFS" ] && [ -d "$XZ_ROOTFS/lib" ]; then
    needed_libs="$("$READELF_BIN" -d "$BUILT_SO" 2>/dev/null | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p' || true)"
    for nlib in $needed_libs; do
      if [ ! -e "$XZ_ROOTFS/lib/$nlib" ] && [ ! -e "$XZ_ROOTFS/usr/lib/$nlib" ]; then
        warn "NEEDED library '$nlib' not found in $XZ_ROOTFS/{lib,usr/lib} — verify before gig use!"
      fi
    done
  fi
fi

# 6. Install into deploy/prime4/xzmods.so + manifest + conf (+ LF-normalized orchestrator if present)
mkdir -p "$(dirname "$OUT_SO")"
install -m 0755 "$BUILT_SO" "$OUT_SO"
sha="$(sha256sum "$OUT_SO" | awk '{print $1}')"
sz="$(wc -c < "$OUT_SO" | tr -d ' ')"

if [ -n "$PLAN_ORCH" ] && [ -f "$PLAN_ORCH" ]; then
  tr -d '\r' < "$PLAN_ORCH" > "$ORCH_OUT"
  chmod 0755 "$ORCH_OUT"
  sh -n "$ORCH_OUT" 2>/dev/null || warn "Upstream orchestrator.sh has bash-specific syntax (check before running under BusyBox ash)"
fi

cat > "$MANIFEST" <<EOF
name=xz-mods
build_host=linux-native
compiler=${CC_BIN:-makefile}
desktop_repo=$XZ_MODS_DESKTOP_URL
source_repo=$XZ_MODS_REPO
source_ref=$XZ_MODS_REF
source_rev=$SRC_REV
target_model=xz
target_firmware=XDJ-XZ-v1.26
modules=$MODULES_CSV
output_file=$(basename "$OUT_SO")
size_bytes=$sz
sha256=$sha
abi_verified=arm32-softfloat-glibc213-no-bcmp
EOF
chmod 0644 "$MANIFEST"

if [ "$(id -u)" -eq 0 ] && [ -n "${SUDO_UID:-}" ] && [ -n "${SUDO_GID:-}" ]; then
  chown "$SUDO_UID:$SUDO_GID" "$OUT_SO" "$MANIFEST" "$CONF_FILE" 2>/dev/null || true
  [ -f "$ORCH_OUT" ] && chown "$SUDO_UID:$SUDO_GID" "$ORCH_OUT" 2>/dev/null || true
fi

log "OK: installed $OUT_SO ($sz bytes, sha256:${sha:0:12}, rev:$SRC_REV, modules=$MODULES_CSV, cc=${CC_BIN:-makefile})"
log "    XDJ-XZ ONLY — launch.sh disables it automatically on XDJ-RX3."
