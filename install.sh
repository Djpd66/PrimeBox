#!/bin/sh
# install.sh - full automated DualBoot Engine Prime4 setup for XDJ-XZ (v1.26) & XDJ-RX3 (v1.20):
#   1) select target (--target=xz|rx3|all, or interactive menu)
#   2) download official Pioneer/AlphaTheta firmware (.UPD)
#   3) download official GPL archives and extract/verify keys/xz-aes256.key & keys/aes256.key
#   4) decrypt ISO, unpack cramfs/gui/pdj without loop mounts, compile ARM32 shims
#      + patched rbp-audio-{xz,rx3} + DirectFB, and assemble DOWGRANIA/
#      (folders to copy with WinSCP + fix-on-deck.sh for symlinks/modes)
#
# Usage:
#   ./install.sh [output-dir] [options]
#
# Examples:
#   ./install.sh extracted/ --target=xz
#   ./install.sh extracted/ --target=rx3
#   ./install.sh extracted/ --target=all
#   ./install.sh extracted/ --target=xz --download-only
#
# Options:
#   --target=MODEL   Target firmware(s): xz, rx3, or all (interactive menu if omitted on TTY)
#   --download-only  Download firmware + extract AES key(s) only (skip build)
#   --skip-build     Alias for --download-only
#   --skip-key       Download & unzip firmware zip(s) only (skip GPL & build)
#   --key-only       Extract AES key(s) from GPL archive only (skip build)
#   --force-key      Re-download GPL archives even if key file exists
#   --with-rx3-toolkit    Build Tratosca/rx3-toolkit hook for XDJ-RX3 ONLY (default for rx3/all)
#   --no-rx3-toolkit      Skip building Tratosca/rx3-toolkit (stock XDJ-RX3)
#   --require-rx3-toolkit Fail build if rx3-toolkit cannot be built (default: warn & continue)
#   --rx3-toolkit-src=DIR Use existing local Tratosca/rx3-toolkit clone instead of cloning
#   --with-xz-mods        Build/configure OpticMystic/XZ-Mods (xdj-xz-toolkit) for XDJ-XZ ONLY
#   --no-xz-mods          Skip building OpticMystic/XZ-Mods (stock XDJ-XZ)
#   --xz-mods=LIST        Modules to enable for XDJ-XZ: stems,themes,games,all,none (default: all)
#   --require-xz-mods     Fail build if XZ-Mods cannot be built (default: warn & continue)
#   --xz-mods-src=DIR     Use existing local OpticMystic/xdj-xz-toolkit clone instead of cloning
#   --with-openplatter    Build & include standalone OpenPlatter v1.0.0 by DJPD66 (XDJ-AZ inspired)
#   --no-openplatter      Skip building OpenPlatter
#   --clean-build         Clean stale build outputs (.cache/directfb-build, deploy/, DOWGRANIA/) before rebuilding
#   --keep-gpl-tmp        Keep temporary unpacked GPL files in <output-dir>/.gpl-tmp-<model>
#   -h, --help            Show this help
set -eu

GPL_PAGE_URL="https://www.pioneerdj.com/en/support/open-source-code-distribution/gnu-open-source-license/"

# Official XDJ-RX3 v1.20 firmware + GPL source archives:
RX3_FW_URL="https://downloads.support.alphatheta.com/firmwares/all-in-one-dj-systems/XDJ-RX3/XDJ-RX3_v120.zip"
RX3_GPL_PART0_URL="https://files.microcms-assets.io/assets/3b9e29ce734e49babfedb3f8d1e728e3/f7f69f5f428841898c6d98f9976c23bb/A9BEE4F7-6932-4E11-8D9F-5288F5F79EC2.zip"
RX3_GPL_PART1_URL="https://files.microcms-assets.io/assets/3b9e29ce734e49babfedb3f8d1e728e3/5b39b9d79cc747c2b31ff39e22074bad/57CB205B-D45A-4143-BC09-22D8400074C2.zip"
RX3_GPL_LTIB_URL="https://files.microcms-assets.io/assets/3b9e29ce734e49babfedb3f8d1e728e3/2f135c9d3358435db4d4177bd1227d8e/012B9233-2FBD-4556-A8D2-A19D4DDDC8A5.zip"

# Official XDJ-XZ v1.26 firmware + GPL source archives:
XZ_FW_URL="https://downloads.support.alphatheta.com/firmwares/all-in-one-dj-systems/XDJ-XZ/XDJXZ_v126.zip"
XZ_GPL_PART0_URL="https://files.microcms-assets.io/assets/3b9e29ce734e49babfedb3f8d1e728e3/c111011dece644809c0b8fb98cd48bc3/CDBEF6FF-4AEB-4CC2-93FE-16B8D8EC9132.zip"
XZ_GPL_PART1_URL="https://files.microcms-assets.io/assets/3b9e29ce734e49babfedb3f8d1e728e3/3936f89830bb4eebaf486b2d4a632112/B42B6EDE-945B-418A-A9DF-E954C8D501ED.zip"
XZ_GPL_LTIB_URL="https://files.microcms-assets.io/assets/3b9e29ce734e49babfedb3f8d1e728e3/9d561d3f6eb14fa09b69cc8de88ff8a7/EDC0270D-DE11-4F2F-BAC5-301126684B69.zip"

SCRIPT_DIR="$(CDPATH= cd -- "$(dirname "$0")" && pwd)"
REPO_ROOT="$SCRIPT_DIR"
export PATH="$REPO_ROOT/.cache/bin:$HOME/.cargo/bin:/usr/local/cargo/bin:$PATH"

DEST="."
DEST_SET=0
TARGET=""
SKIP_FW=0
SKIP_KEY=0
SKIP_BUILD=0
FORCE_KEY=0
CLEAN_BUILD=0
KEEP_GPL_TMP=0
WITH_RX3_TOOLKIT=1
RX3_TOOLKIT_EXPLICIT=0
REQUIRE_RX3_TOOLKIT=0
RX3_TOOLKIT_SRC_OPT=""
WITH_XZ_MODS=1
XZ_MODS_EXPLICIT=0
REQUIRE_XZ_MODS=0
XZ_MODS_SRC_OPT=""
XZ_MODS_MODULES="all"
WITH_OPENPLATTER=1
OPENPLATTER_EXPLICIT=0

for arg in "$@"; do
    case "$arg" in
        --target=*)          TARGET="${arg#*=}" ;;
        --download-only|--skip-build) SKIP_BUILD=1 ;;
        --skip-key)          SKIP_KEY=1; SKIP_BUILD=1 ;;
        --key-only)          SKIP_FW=1; SKIP_BUILD=1 ;;
        --force-key)         FORCE_KEY=1 ;;
        --with-rx3-toolkit)  WITH_RX3_TOOLKIT=1; RX3_TOOLKIT_EXPLICIT=1 ;;
        --no-rx3-toolkit)    WITH_RX3_TOOLKIT=0; RX3_TOOLKIT_EXPLICIT=1 ;;
        --require-rx3-toolkit) WITH_RX3_TOOLKIT=1; REQUIRE_RX3_TOOLKIT=1; RX3_TOOLKIT_EXPLICIT=1 ;;
        --rx3-toolkit-src=*) WITH_RX3_TOOLKIT=1; RX3_TOOLKIT_SRC_OPT="${arg#*=}"; RX3_TOOLKIT_EXPLICIT=1 ;;
        --with-xz-mods)      WITH_XZ_MODS=1; XZ_MODS_EXPLICIT=1 ;;
        --no-xz-mods)        WITH_XZ_MODS=0; XZ_MODS_EXPLICIT=1 ;;
        --xz-mods=*)         XZ_MODS_MODULES="${arg#*=}"; WITH_XZ_MODS=1; XZ_MODS_EXPLICIT=1 ;;
        --require-xz-mods)   WITH_XZ_MODS=1; REQUIRE_XZ_MODS=1; XZ_MODS_EXPLICIT=1 ;;
        --xz-mods-src=*)     WITH_XZ_MODS=1; XZ_MODS_SRC_OPT="${arg#*=}"; XZ_MODS_EXPLICIT=1 ;;
        --with-openplatter)  WITH_OPENPLATTER=1; OPENPLATTER_EXPLICIT=1 ;;
        --no-openplatter)    WITH_OPENPLATTER=0; OPENPLATTER_EXPLICIT=1 ;;
        --clean-build)       CLEAN_BUILD=1 ;;
        --keep-gpl-tmp)      KEEP_GPL_TMP=1 ;;
        -h|--help)
            sed -n '2,37p' "$0" | sed 's/^# \?//'
            exit 0
            ;;
        -*)
            echo "!! unknown option: $arg" >&2
            exit 2
            ;;
        *)
            if [ "$DEST_SET" -eq 0 ]; then
                DEST="$arg"
                DEST_SET=1
            else
                echo "!! unexpected positional argument: $arg" >&2
                exit 2
            fi
            ;;
    esac
done

if [ -z "$TARGET" ]; then
    if [ -t 0 ]; then
        echo "Select target firmware / runtime to download/build:"
        echo "  1) XDJ-XZ  (v1.26)"
        echo "  2) XDJ-RX3 (v1.20)"
        echo "  3) All     (XDJ-XZ + XDJ-RX3 unified Dual OS bundle)"
        echo "  4) OpenPlatter ONLY (v1.0.0 by DJPD66, XDJ-AZ standalone, no Pioneer FW needed)"
        printf "Choice [1-4, default 3]: "
        read -r CHOICE || CHOICE="3"
        case "$CHOICE" in
            1) TARGET="xz" ;;
            2) TARGET="rx3" ;;
            ""|3) TARGET="all" ;;
            4) TARGET="openplatter"; WITH_OPENPLATTER=1; OPENPLATTER_EXPLICIT=1 ;;
            *) echo "!! invalid choice: $CHOICE" >&2; exit 2 ;;
        esac
    else
        TARGET="all"
    fi
fi

case "$TARGET" in
    rx3|xz|all|openplatter) ;;
    *)
        echo "!! invalid --target='$TARGET'. Expected rx3, xz, all, or openplatter." >&2
        exit 2
        ;;
esac

# Interactive prompt asking whether to install stock XDJ-RX3 only or add Tratosca/rx3-toolkit (XDJ-RX3 ONLY)
if [ "$SKIP_BUILD" -eq 0 ] && [ "$RX3_TOOLKIT_EXPLICIT" -eq 0 ] && [ -t 0 ]; then
    case "$TARGET" in
        rx3|all)
            echo
            echo "Wersja XDJ-RX3 (Tratosca/rx3-toolkit dziala WYLACZNIE na XDJ-RX3):"
            echo "  1) Tylko stock XDJ-RX3"
            echo "  2) XDJ-RX3 + Tratosca/rx3-toolkit (Stems, Touch Cue, FX Freq, Key Shift, Samples)"
            printf "Wybor [1-2, domyslnie 2]: "
            read -r RX3_TK_ANS || RX3_TK_ANS="2"
            case "$RX3_TK_ANS" in
                1|stock|STOCK|n|N|nie|NIE|no|NO) WITH_RX3_TOOLKIT=0 ;;
                ""|2|t|T|tak|TAK|y|Y|yes|YES)    WITH_RX3_TOOLKIT=1 ;;
                *) echo "!! nieznany wybor '$RX3_TK_ANS' — domyslnie 2 (XDJ-RX3 + rx3-toolkit)" >&2; WITH_RX3_TOOLKIT=1 ;;
            esac
            ;;
    esac
fi

# Interactive 2-step prompt asking whether to install OpticMystic/XZ-Mods and which modules (XDJ-XZ ONLY)
if [ "$SKIP_BUILD" -eq 0 ] && [ "$XZ_MODS_EXPLICIT" -eq 0 ] && [ -t 0 ]; then
    case "$TARGET" in
        xz|all)
            echo
            echo "Wersja XDJ-XZ (OpticMystic/XZ-Mods / xdj-xz-toolkit dziala WYLACZNIE na XDJ-XZ):"
            echo "  1) Tylko stock XDJ-XZ"
            echo "  2) XDJ-XZ + OpticMystic/XZ-Mods (Stems, Themes, Games)"
            printf "Wybor [1-2, domyslnie 2]: "
            read -r XZ_MOD_ANS || XZ_MOD_ANS="2"
            case "$XZ_MOD_ANS" in
                1|stock|STOCK|n|N|nie|NIE|no|NO) WITH_XZ_MODS=0 ;;
                ""|2|t|T|tak|TAK|y|Y|yes|YES)
                    WITH_XZ_MODS=1
                    echo
                    echo "Ktore moduly XZ-Mods zainstalowac (XDJ-XZ v1.26)?"
                    echo "  1) Wszystko (stems,themes,games)"
                    echo "  2) Tylko Stems (OverCue / izolacja sciezek)"
                    echo "  3) Tylko Themes (motywy ekranu / UI)"
                    echo "  4) Tylko Games / Extras"
                    echo "  5) Wlasny wybor (np. stems,themes)"
                    printf "Wybor [1-5, domyslnie 1]: "
                    read -r XZ_MOD_SEL || XZ_MOD_SEL="1"
                    case "$XZ_MOD_SEL" in
                        ""|1|all|ALL)       XZ_MODS_MODULES="all" ;;
                        2|stems|STEMS)      XZ_MODS_MODULES="stems" ;;
                        3|themes|THEMES)    XZ_MODS_MODULES="themes" ;;
                        4|games|GAMES)      XZ_MODS_MODULES="games" ;;
                        5|custom|CUSTOM)
                            printf "Podaj moduly oddzielone przecinkiem (stems,themes,games): "
                            read -r XZ_MOD_CUSTOM || XZ_MOD_CUSTOM="all"
                            XZ_MODS_MODULES="${XZ_MOD_CUSTOM:-all}"
                            ;;
                        *)
                            echo "!! nieznany wybor '$XZ_MOD_SEL' — domyslnie 1 (stems,themes,games)" >&2
                            XZ_MODS_MODULES="all"
                            ;;
                    esac
                    ;;
                *) echo "!! nieznany wybor '$XZ_MOD_ANS' — domyslnie 2 (XDJ-XZ + XZ-Mods: all)" >&2; WITH_XZ_MODS=1; XZ_MODS_MODULES="all" ;;
            esac
            ;;
    esac
fi

# Interactive prompt asking whether to install standalone OpenPlatter v1.0.0 by DJPD66 (XDJ-AZ inspired)
if [ "$SKIP_BUILD" -eq 0 ] && [ "$OPENPLATTER_EXPLICIT" -eq 0 ] && [ -t 0 ]; then
    echo
    echo "Czy zainstalowac dodatkowe oprogramowanie OpenPlatter v1.0.0 by DJPD66?"
    echo "  (Autorski system 1:1 inspirowany XDJ-AZ + funkcje CDJ-3000, >2 dyski, blokada SATA,"
    echo "   Engine DJ + Rekordbox stary/nowy, ekrany jog/FX, Color FX, Stems, 60 FPS)"
    printf "Zainstalowac OpenPlatter? [T/n, domyslnie T]: "
    read -r PP_ANS || PP_ANS="T"
    case "$PP_ANS" in
        n|N|nie|NIE|no|NO|0) WITH_OPENPLATTER=0 ;;
        ""|t|T|tak|TAK|y|Y|yes|YES|1) WITH_OPENPLATTER=1 ;;
        *) WITH_OPENPLATTER=1 ;;
    esac
fi

mkdir -p "$DEST"
DEST="$(CDPATH= cd -- "$DEST" && pwd)"

ensure_system_deps() {
    if [ "$SKIP_BUILD" -eq 0 ]; then
        if ! bash "$REPO_ROOT/scripts/build-dualboot-prime4.sh" --check >/dev/null 2>&1; then
            if [ "$(id -u)" -eq 0 ]; then
                echo "[+] checking/installing missing build dependencies & DirectFB 1.4.0 cache..."
                bash "$REPO_ROOT/scripts/build-enginex-prime4.sh" --install-deps
            elif command -v sudo >/dev/null 2>&1; then
                echo "[+] requesting sudo to install missing build dependencies..."
                sudo bash "$REPO_ROOT/scripts/build-enginex-prime4.sh" --install-deps
            else
                echo "!! missing dependencies; run as root or install packages via bash scripts/build-enginex-prime4.sh --install-deps" >&2
                exit 1
            fi
        fi
    else
        MISSING_DL=""
        for cmd in unzip bzip2 tar python3 openssl; do
            command -v "$cmd" >/dev/null 2>&1 || MISSING_DL="$MISSING_DL $cmd"
        done
        if ! command -v curl >/dev/null 2>&1 && ! command -v wget >/dev/null 2>&1; then
            MISSING_DL="$MISSING_DL curl"
        fi
        if [ -n "$MISSING_DL" ]; then
            if [ "$(id -u)" -eq 0 ] && command -v apt-get >/dev/null 2>&1; then
                echo "[+] installing missing download tools:$MISSING_DL ..."
                DEBIAN_FRONTEND=noninteractive apt-get update -qq
                # shellcheck disable=SC2086
                DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $MISSING_DL
            elif command -v sudo >/dev/null 2>&1 && command -v apt-get >/dev/null 2>&1; then
                # shellcheck disable=SC2086
                sudo DEBIAN_FRONTEND=noninteractive apt-get update -qq && sudo DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends $MISSING_DL
            else
                echo "!! missing required tools:$MISSING_DL" >&2
                exit 1
            fi
        fi
    fi
}

verify_repo_patches() {
    [ "$SKIP_BUILD" -eq 0 ] || return 0
    PATCH_FAIL=0
    check_file_marker() {
        f="$1"
        pat="$2"
        label="$3"
        if [ ! -f "$REPO_ROOT/$f" ] || ! grep -q -F -- "$pat" "$REPO_ROOT/$f" 2>/dev/null; then
            echo "!! OUTDATED/MISSING FIX: $f ($label)" >&2
            PATCH_FAIL=1
        fi
    }
    check_file_marker "tools/build-directfb/directfb-1.4.0-fbdev.diff" "primaryUpdateRegion#" "DirectFB primaryUpdateRegion fix"
    check_file_marker "tools/build-directfb/directfb-1.4.0-fbdev.diff" "SetRegion#" "DirectFB SetRegion trace/fix"
    check_file_marker "scripts/shims/powerbtn.c" "KEY_POWER" "rear power button daemon"
    check_file_marker "scripts/shims/knobshim2.c" "request_usb_eject" "Media Eject button handler"
    check_file_marker "scripts/shims/knobshim2.c" "dualboot_eject_req" "safe eject IPC"
    check_file_marker "scripts/shims/knobshim2.c" "poll_hud_menu_req" "on-screen Settings/Utility button IPC (RX3+XZ)"
    check_file_marker "scripts/shims/dualboot_hud.h" "db_hud_draw" "shared on-screen HUD overlay (eject+lock+settings, RX3+XZ)"
    check_file_marker "scripts/shims/fbshim-tsc.c" "BTN_TOUCH" "touchscreen BTN_TOUCH fallback"
    check_file_marker "scripts/shims/fbshim-tsc.c" "hud_handle_touch_down" "on-screen HUD touch handler (RX3+XZ)"
    check_file_marker "scripts/shims/fbshim-tsc.c" "raw_ev" "touchscreen raw event diagnostics"
    check_file_marker "scripts/shims/eng2rb.c" "--out-root" "eng2rb zero-write shadow mode"
    check_file_marker "scripts/shims/eng2rb_rb.h" "pdb_read_db" "eng2rb read-only Rekordbox parser for merge"
    check_file_marker "scripts/device/usb-watch.sh" "dualboot_ejected" "dual-slot USB/SD + safe eject watcher"
    check_file_marker "scripts/device/usb-watch.sh" "apply_shadow_mount" "usb-watch zero-write overlay/bind shadow mount"
    check_file_marker "scripts/device/usb-watch.sh" "is_sd_card" "Prime 4 SD/SDHC/SDXC card slot support"
    check_file_marker "scripts/device/usb-watch.sh" "timeout_mode" "BusyBox timeout compatibility"
    check_file_marker "scripts/device/enginex-rkb/launch.sh" "powerbtn" "powerbtn launcher hook"
    check_file_marker "scripts/device/enginex-rkb/launch.sh" "ENG2RB_BIN" "eng2rb launcher hook"
    check_file_marker "scripts/device/enginex-rkb/launch.sh" "rx3toolkit.so" "XDJ-RX3-only rx3-toolkit launcher gate"
    check_file_marker "scripts/device/enginex-rkb/launch.sh" "xzmods.so" "XDJ-XZ-only XZ-Mods launcher gate"
    check_file_marker "scripts/device/enginex-rkb/launch.sh" 'DFB_ROTATE="right"' "Prime 4 portrait rotation (right/270)"
    check_file_marker "scripts/device/enginex-rkb/stop.sh" "powerbtn" "powerbtn stop hook"
    check_file_marker "scripts/build-rx3-toolkit.sh" "librx3_core.so" "rx3-toolkit ARM32 builder script"
    check_file_marker "scripts/build-xz-mods.sh" "OpticMystic/xdj-xz-toolkit" "XZ-Mods ARM32 builder script"
    if [ "$PATCH_FAIL" -ne 0 ]; then
        echo "!! Repo files are out of date. Sync the latest repository files before running ./install.sh." >&2
        exit 1
    fi
    echo "[+] pre-flight check OK: all current Prime 4 fixes present in repo"
}

verify_built_bundle() {
    ASSETS_DIR="$REPO_ROOT/deploy/prime4-enginex/rkb/assets"
    [ -d "$ASSETS_DIR" ] || { echo "!! missing $ASSETS_DIR after build" >&2; exit 1; }
    for req in fix-dev.sh usb-watch.sh powerbtn eng2rb knobshim2.so audioshim.so fbshim-tsc.so; do
        [ -f "$ASSETS_DIR/$req" ] || { echo "!! missing built asset: $ASSETS_DIR/$req" >&2; exit 1; }
    done
    grep -q 'dualboot_ejected' "$ASSETS_DIR/usb-watch.sh" 2>/dev/null || {
        echo "!! built usb-watch.sh is stale (missing dualboot_ejected)" >&2
        exit 1
    }
    grep -q 'is_sd_card' "$ASSETS_DIR/usb-watch.sh" 2>/dev/null || {
        echo "!! built usb-watch.sh is stale (missing is_sd_card)" >&2
        exit 1
    }
    DFB_FOUND=0
    for dfb_so in "$ASSETS_DIR/libdirectfb_fbdev-rot16.so" "$ASSETS_DIR/libdirectfb_fbdev-rot16-rx3.so" "$ASSETS_DIR/libdirectfb_fbdev-rot16-xz.so"; do
        [ -f "$dfb_so" ] || continue
        DFB_FOUND=1
        if ! python3 - "$dfb_so" <<'PY'
import sys
data = open(sys.argv[1], "rb").read()
missing = [s for s in (b"SetRegion#", b"primaryUpdateRegion#") if s not in data]
if missing:
    print("Missing markers: " + ", ".join(m.decode() for m in missing), file=sys.stderr)
    sys.exit(1)
PY
        then
            echo "!! built DirectFB module is BROKEN/STALE: $dfb_so" >&2
            exit 1
        fi
    done
    [ "$DFB_FOUND" -eq 1 ] || { echo "!! no libdirectfb_fbdev-rot16*.so found in $ASSETS_DIR" >&2; exit 1; }
    echo "[+] verified fresh build assets:"
    for af in "$ASSETS_DIR/powerbtn" "$ASSETS_DIR/eng2rb" "$ASSETS_DIR/knobshim2.so" "$ASSETS_DIR/fbshim-tsc.so" "$ASSETS_DIR/rx3toolkit.so" "$ASSETS_DIR/xzmods.so" "$ASSETS_DIR/xzmods.conf" "$ASSETS_DIR/usb-watch.sh" "$ASSETS_DIR"/libdirectfb_fbdev-rot16*.so; do
        [ -f "$af" ] || continue
        sz="$(wc -c < "$af" | tr -d ' ')"
        h="$(sha256sum "$af" 2>/dev/null | awk '{print substr($1,1,12)}')"
        printf '    [OK] %-34s %8s B  sha256:%s\n' "$(basename "$af")" "$sz" "${h:-n/a}"
    done
    if [ -n "$RX3_ROOTFS_READY" ] && [ ! -f "$ASSETS_DIR/rx3toolkit.so" ]; then
        echo "    [INFO] rx3toolkit.so not bundled (XDJ-RX3 will run stock; use --with-rx3-toolkit with clang+lld)"
    fi
    if [ -n "$XZ_ROOTFS_READY" ] && [ ! -f "$ASSETS_DIR/xzmods.so" ]; then
        echo "    [INFO] xzmods.so not bundled (XDJ-XZ will run stock; use --with-xz-mods --xz-mods=stems,themes,games)"
    fi
}

verify_repo_patches
ensure_system_deps

download_file() {
    url="$1"
    out="$2"
    tmp="$out.part"
    if command -v curl >/dev/null 2>&1; then
        if [ -f "$tmp" ]; then
            curl -L --fail -C - --progress-bar -o "$tmp" "$url"
        else
            curl -L --fail --progress-bar -o "$tmp" "$url"
        fi
    elif command -v wget >/dev/null 2>&1; then
        wget -c -O "$tmp" "$url"
    else
        echo "!! need curl or wget" >&2
        return 1
    fi
    mv -f "$tmp" "$out"
}

verify_key_candidate() {
    cand="$1"
    upd="${2:-}"

    [ -f "$cand" ] && [ -s "$cand" ] || return 1

    # Effective key is first line, >= 31 bytes (matches tools/rx3dec).
    first_len="$(head -n 1 "$cand" | tr -d '\r\n' | wc -c | awk '{print $1}')"
    if [ "${first_len:-0}" -lt 31 ]; then
        return 1
    fi

    # If .UPD, openssl and python3 are available, cryptographically verify sector 64 == CD001.
    if [ -n "$upd" ] && [ -f "$upd" ] && command -v openssl >/dev/null 2>&1 && command -v python3 >/dev/null 2>&1; then
        python3 - "$cand" "$upd" <<'PY'
import subprocess, sys

key_path, upd_path = sys.argv[1], sys.argv[2]
with open(key_path, "rb") as f:
    raw = f.read()

first_line = raw.split(b"\n", 1)[0]
key = bytearray(32)
n = min(len(first_line), 31)
key[:n] = first_line[:n]
key_hex = bytes(key).hex()
iv_hex = (64).to_bytes(4, "little").ljust(16, b"\x00").hex()

with open(upd_path, "rb") as f:
    f.seek(64 * 512)
    sector = f.read(512)

if len(sector) != 512:
    sys.exit(1)

proc = subprocess.run(
    ["openssl", "enc", "-aes-256-cbc", "-d", "-nopad", "-K", key_hex, "-iv", iv_hex],
    input=sector,
    capture_output=True,
)
if proc.returncode != 0 or proc.stdout[1:6] != b"CD001":
    sys.exit(1)
PY
        return $?
    fi

    return 0
}

scrape_gpl_urls() {
    # Fallback: parse live AlphaTheta GPL page in case asset hashes rotate.
    page_tmp="$1"
    section="$2"
    prefix="$3"
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL "$GPL_PAGE_URL" -o "$page_tmp" || return 1
    elif command -v wget >/dev/null 2>&1; then
        wget -q -O "$page_tmp" "$GPL_PAGE_URL" || return 1
    else
        return 1
    fi
    command -v python3 >/dev/null 2>&1 || return 1
    python3 - "$page_tmp" "$section" "$prefix" <<'PY'
import re, sys
with open(sys.argv[1], "r", encoding="utf-8", errors="ignore") as f:
    html = f.read()
section = re.escape(sys.argv[2])
prefix = sys.argv[3].lower()
m = re.search(rf'<h3[^>]*>\s*{section}\s*</h3>(.*?)<h3>', html, re.I | re.S)
if not m:
    sys.exit(1)
links = re.findall(r'<a[^>]+href=["\']([^"\']+)["\'][^>]*>(.*?)</a>', m.group(1), re.I | re.S)
for href, label in links:
    lbl = re.sub(r'\s+', ' ', label).strip()
    if prefix in lbl.lower() or "ltib_patch" in lbl.lower():
        print(f"{lbl}\t{href.strip()}")
PY
}

find_and_verify_key() {
    search_root="$1"
    upd="$2"

    OLD_IFS_FIND="$IFS"
    IFS='
'
    for cand in $(find "$search_root" -type f \( -name 'aes256.key' -o -name '*aes256*.key' \) 2>/dev/null | sort); do
        if verify_key_candidate "$cand" "$upd"; then
            IFS="$OLD_IFS_FIND"
            printf '%s\n' "$cand"
            return 0
        fi
    done
    IFS="$OLD_IFS_FIND"
    return 1
}

unpack_archive_file() {
    archive="$1"
    out_dir="$2"
    mkdir -p "$out_dir"

    case "$archive" in
        *.tar.gz|*.tgz)
            tar -xzf "$archive" -C "$out_dir" 2>/dev/null || return 1
            ;;
        *.tar.bz2|*.tbz2)
            tar -xjf "$archive" -C "$out_dir" 2>/dev/null || return 1
            ;;
        *.tar.xz|*.txz)
            tar -xJf "$archive" -C "$out_dir" 2>/dev/null || return 1
            ;;
        *.tar)
            tar -xf "$archive" -C "$out_dir" 2>/dev/null || return 1
            ;;
        *.zip)
            unzip -oq "$archive" -d "$out_dir" 2>/dev/null || return 1
            ;;
        *.squashfs|*.sqsh)
            if command -v unsquashfs >/dev/null 2>&1; then
                unsquashfs -f -d "$out_dir" "$archive" >/dev/null 2>&1 || return 1
            elif command -v 7z >/dev/null 2>&1; then
                7z x -y -o"$out_dir" "$archive" >/dev/null 2>&1 || return 1
            else
                return 1
            fi
            ;;
        *.cramfs|*.img|*.cpio)
            if command -v 7z >/dev/null 2>&1; then
                7z x -y -o"$out_dir" "$archive" >/dev/null 2>&1 && return 0
            fi
            if [ "$(id -u)" -eq 0 ] && mount -t cramfs -o loop,ro "$archive" "$out_dir" 2>/dev/null; then
                tmp_copy="${out_dir}_copy"
                mkdir -p "$tmp_copy"
                cp -a "$out_dir/." "$tmp_copy/" 2>/dev/null || true
                umount "$out_dir" 2>/dev/null || true
                rm -rf "$out_dir"
                mv "$tmp_copy" "$out_dir"
                return 0
            fi
            return 1
            ;;
        *)
            return 1
            ;;
    esac
    return 0
}

RX3_ROOTFS_READY=""
XZ_ROOTFS_READY=""

prepare_model_firmware() {
    model="$1"

    if [ "$model" = "xz" ]; then
        MODEL_LABEL="XDJ-XZ (v1.26)"
        FW_URL="$XZ_FW_URL"
        ZIP_NAME="XDJXZ_v126.zip"
        UPD_N1="XDJXZ.UPD"
        UPD_N2="XDJ-XZ.UPD"
        KEY_OUT="$REPO_ROOT/keys/xz-aes256.key"
        GPL_PART0_URL="$XZ_GPL_PART0_URL"
        GPL_PART1_URL="$XZ_GPL_PART1_URL"
        GPL_LTIB_URL="$XZ_GPL_LTIB_URL"
        GPL_PREFIX="pioneerdj_xdj_xz"
        GPL_SECTION="XDJ-XZ"
        ISO_PATH="$DEST/XDJXZ.iso"
        ISO_DIR="$DEST/XDJXZ"
        ROOTFS_DIR="$DEST/XDJXZ-rootfs"
    else
        MODEL_LABEL="XDJ-RX3 (v1.20)"
        FW_URL="$RX3_FW_URL"
        ZIP_NAME="XDJ-RX3_v120.zip"
        UPD_N1="XDJRX3.UPD"
        UPD_N2="XDJ-RX3.UPD"
        KEY_OUT="$REPO_ROOT/keys/aes256.key"
        GPL_PART0_URL="$RX3_GPL_PART0_URL"
        GPL_PART1_URL="$RX3_GPL_PART1_URL"
        GPL_LTIB_URL="$RX3_GPL_LTIB_URL"
        GPL_PREFIX="pioneerdj_xdj_rx3"
        GPL_SECTION="XDJ-RX3"
        ISO_PATH="$DEST/XDJRX3.iso"
        ISO_DIR="$DEST/XDJRX3"
        ROOTFS_DIR="$DEST/XDJRX3-rootfs"
    fi

    echo
    echo "========================================================================="
    echo "[+] Processing $MODEL_LABEL"
    echo "========================================================================="

    # Step 1: Download & unzip firmware (.UPD)
    if [ "$SKIP_FW" -eq 0 ]; then
        OUT="$DEST/$ZIP_NAME"
        if [ -f "$OUT" ]; then
            echo "[=] $OUT already exists, skipping firmware download"
        else
            echo "[+] downloading $FW_URL"
            download_file "$FW_URL" "$OUT"
        fi
        echo "[+] sha256: $(sha256sum "$OUT" 2>/dev/null | awk '{print $1}')"
        echo "[+] unzipping $OUT -> $DEST"
        if command -v unzip >/dev/null 2>&1; then
            unzip -o "$OUT" -d "$DEST" >/dev/null
        else
            echo "!! unzip not found; install unzip" >&2
            exit 1
        fi
    fi

    UPD_FILE="$(find "$DEST" -maxdepth 3 -type f \( -iname "$UPD_N1" -o -iname "$UPD_N2" \) 2>/dev/null | head -n 1 || true)"
    [ -n "$UPD_FILE" ] && echo "[+] firmware UPD: $UPD_FILE"

    # Step 2: Obtain & verify AES key from AlphaTheta GPL archives
    if [ "$SKIP_KEY" -eq 0 ]; then
        NEED_KEY=1
        if [ "$FORCE_KEY" -eq 0 ] && [ -f "$KEY_OUT" ]; then
            if verify_key_candidate "$KEY_OUT" "$UPD_FILE"; then
                echo "[=] $KEY_OUT already exists and is valid, skipping GPL download"
                NEED_KEY=0
            else
                echo "[!] existing $KEY_OUT failed verification, re-extracting from GPL archives"
            fi
        fi

        if [ "$NEED_KEY" -eq 1 ]; then
            command -v unzip >/dev/null 2>&1 || { echo "!! unzip is required" >&2; exit 1; }
            command -v tar   >/dev/null 2>&1 || { echo "!! tar is required" >&2; exit 1; }
            command -v bzip2 >/dev/null 2>&1 || { echo "!! bzip2 is required" >&2; exit 1; }

            GPL_TMP="$DEST/.gpl-tmp-$model"
            GPL_ZIPS="$GPL_TMP/zips"
            GPL_PARTS="$GPL_TMP/parts"
            GPL_SRC="$GPL_TMP/src"
            GPL_NESTED="$GPL_TMP/nested"
            mkdir -p "$GPL_ZIPS" "$GPL_PARTS" "$GPL_SRC" "$GPL_NESTED"

            echo "[+] fetching $MODEL_LABEL GPL source archives for $(basename "$KEY_OUT") ..."

            PART0_ZIP="$GPL_ZIPS/${GPL_PREFIX}.tar.bz2.00.zip"
            PART1_ZIP="$GPL_ZIPS/${GPL_PREFIX}.tar.bz2.01.zip"

            if ! { [ -f "$PART0_ZIP" ] || download_file "$GPL_PART0_URL" "$PART0_ZIP"; } || \
               ! { [ -f "$PART1_ZIP" ] || download_file "$GPL_PART1_URL" "$PART1_ZIP"; }; then
                echo "[!] direct GPL link failed; querying $GPL_PAGE_URL ..."
                SCRAPED="$(scrape_gpl_urls "$GPL_TMP/gpl_page.html" "$GPL_SECTION" "$GPL_PREFIX" || true)"
                LIVE_P0="$(printf '%s\n' "$SCRAPED" | awk -F'\t' -v p="$GPL_PREFIX" 'index(tolower($1), p ".tar.bz2.00"){print $2; exit}')"
                LIVE_P1="$(printf '%s\n' "$SCRAPED" | awk -F'\t' -v p="$GPL_PREFIX" 'index(tolower($1), p ".tar.bz2.01"){print $2; exit}')"
                LIVE_LTIB="$(printf '%s\n' "$SCRAPED" | awk -F'\t' '/ltib_patch/{print $2; exit}')"
                [ -n "$LIVE_P0" ] && GPL_PART0_URL="$LIVE_P0"
                [ -n "$LIVE_P1" ] && GPL_PART1_URL="$LIVE_P1"
                [ -n "$LIVE_LTIB" ] && GPL_LTIB_URL="$LIVE_LTIB"
                [ -f "$PART0_ZIP" ] || download_file "$GPL_PART0_URL" "$PART0_ZIP"
                [ -f "$PART1_ZIP" ] || download_file "$GPL_PART1_URL" "$PART1_ZIP"
            fi

            echo "[+] unzipping GPL archive parts..."
            unzip -oq "$PART0_ZIP" -d "$GPL_PARTS"
            unzip -oq "$PART1_ZIP" -d "$GPL_PARTS"

            PARTS_LIST="$(find "$GPL_PARTS" -type f -name "${GPL_PREFIX}.tar.bz2.*" | sort)"
            if [ -z "$PARTS_LIST" ]; then
                echo "!! could not find ${GPL_PREFIX}.tar.bz2.* inside downloaded zips" >&2
                exit 1
            fi

            echo "[+] reassembling & extracting ${GPL_PREFIX}.tar.bz2.* (this may take a minute)..."
            OLD_IFS_PARTS="$IFS"
            IFS='
'
            # shellcheck disable=SC2086
            cat $PARTS_LIST | tar --warning=no-unknown-keyword -xjf - -C "$GPL_SRC"
            IFS="$OLD_IFS_PARTS"

            FOUND_KEY="$(find_and_verify_key "$GPL_SRC" "$UPD_FILE" || true)"

            if [ -z "$FOUND_KEY" ]; then
                echo "[+] searching nested archives/images inside unpacked GPL tree..."
                NEST_IDX=0
                CANDIDATE_ARCHIVES="$(find "$GPL_SRC" -type f \( \
                    -name '*.tar.gz' -o -name '*.tgz' -o -name '*.tar.bz2' -o -name '*.tbz2' \
                    -o -name '*.tar.xz' -o -name '*.txz' -o -name '*.tar' -o -name '*.zip' \
                    -o -name '*.squashfs' -o -name '*.sqsh' -o -name '*.cramfs' -o -name '*.cpio' \
                \) 2>/dev/null | awk '{
                    p = tolower($0)
                    if (p ~ /(pdj|rx3|xz|rootfs|fs|patch|etc|usr|local|key|app)/) print "0 " $0;
                    else print "1 " $0;
                }' | sort | cut -d' ' -f2-)"

                OLD_IFS="$IFS"
                IFS='
'
                for arch in $CANDIDATE_ARCHIVES; do
                    [ -f "$arch" ] || continue
                    NEST_IDX=$((NEST_IDX + 1))
                    SUB_OUT="$GPL_NESTED/n_$NEST_IDX"
                    if unpack_archive_file "$arch" "$SUB_OUT"; then
                        FOUND_KEY="$(find_and_verify_key "$SUB_OUT" "$UPD_FILE" || true)"
                        if [ -n "$FOUND_KEY" ]; then
                            break
                        fi
                    fi
                done

                if [ -z "$FOUND_KEY" ]; then
                    DEEP_ARCHIVES="$(find "$GPL_NESTED" -type f \( \
                        -name '*.tar.gz' -o -name '*.tgz' -o -name '*.tar.bz2' -o -name '*.tbz2' \
                        -o -name '*.tar.xz' -o -name '*.txz' -o -name '*.tar' -o -name '*.zip' \
                        -o -name '*.squashfs' -o -name '*.sqsh' -o -name '*.cramfs' -o -name '*.cpio' \
                    \) 2>/dev/null | sort)"
                    for arch2 in $DEEP_ARCHIVES; do
                        [ -f "$arch2" ] || continue
                        NEST_IDX=$((NEST_IDX + 1))
                        SUB_OUT2="$GPL_NESTED/n_$NEST_IDX"
                        if unpack_archive_file "$arch2" "$SUB_OUT2"; then
                            FOUND_KEY="$(find_and_verify_key "$SUB_OUT2" "$UPD_FILE" || true)"
                            if [ -n "$FOUND_KEY" ]; then
                                break
                            fi
                        fi
                    done
                fi
                IFS="$OLD_IFS"
            fi

            if [ -z "$FOUND_KEY" ]; then
                echo "[+] checking ltib_patch.tar.gz..."
                LTIB_ZIP="$GPL_ZIPS/ltib_patch.tar.gz.zip"
                if download_file "$GPL_LTIB_URL" "$LTIB_ZIP" 2>/dev/null; then
                    unzip -oq "$LTIB_ZIP" -d "$GPL_PARTS"
                    for lt in "$GPL_PARTS"/ltib_patch*; do
                        [ -f "$lt" ] || continue
                        unpack_archive_file "$lt" "$GPL_NESTED/ltib" || true
                    done
                    FOUND_KEY="$(find_and_verify_key "$GPL_NESTED/ltib" "$UPD_FILE" || true)"
                fi
            fi

            if [ -z "$FOUND_KEY" ]; then
                echo "!! $(basename "$KEY_OUT") was not found automatically inside the unpacked GPL tree." >&2
                echo "   Temp files kept at: $GPL_TMP" >&2
                exit 1
            fi

            mkdir -p "$(dirname "$KEY_OUT")"
            cp -f "$FOUND_KEY" "$KEY_OUT.tmp"
            chmod 600 "$KEY_OUT.tmp"
            mv -f "$KEY_OUT.tmp" "$KEY_OUT"

            if [ -n "$UPD_FILE" ] && command -v openssl >/dev/null 2>&1 && command -v python3 >/dev/null 2>&1; then
                echo "[+] OK: extracted & cryptographically verified $KEY_OUT (sector 64 CD001 OK)"
            else
                echo "[+] OK: extracted $KEY_OUT (from $FOUND_KEY)"
            fi

            if [ "$KEEP_GPL_TMP" -eq 0 ]; then
                echo "[+] cleaning up temporary GPL files ($GPL_TMP)..."
                rm -rf "$GPL_TMP"
            else
                echo "[=] keeping temporary GPL files at $GPL_TMP"
            fi
        fi
    fi

    # Step 3a: Decrypt & unpack ISO/cramfs/gui/pdj/settings if building
    if [ "$SKIP_BUILD" -eq 0 ] && [ -n "$UPD_FILE" ] && [ -f "$KEY_OUT" ]; then
        RX3DEC_BIN="$REPO_ROOT/tools/rx3dec/target/release/rx3dec"
        if [ ! -x "$RX3DEC_BIN" ]; then
            echo "[+] building tools/rx3dec..."
            (cd "$REPO_ROOT/tools/rx3dec" && cargo build --release)
        fi

        if [ ! -s "$ISO_PATH" ]; then
            echo "[+] decrypting $UPD_FILE -> $ISO_PATH..."
            "$RX3DEC_BIN" "$UPD_FILE" "$KEY_OUT" "$ISO_PATH"
        else
            echo "[=] $ISO_PATH already exists, skipping rx3dec"
        fi

        if [ ! -f "$ISO_DIR/images/rootfs.cramfs" ]; then
            echo "[+] extracting $ISO_PATH -> $ISO_DIR..."
            7z x -y "$ISO_PATH" -o"$ISO_DIR" >/dev/null
        else
            echo "[=] $ISO_DIR already extracted"
        fi

        if [ ! -f "$ROOTFS_DIR/lib/libc.so.6" ]; then
            echo "[+] extracting rootfs.cramfs (pure Python, no loop mount needed) -> $ROOTFS_DIR..."
            rm -rf "$ROOTFS_DIR"
            python3 "$REPO_ROOT/tools/uncramfs.py" "$ISO_DIR/images/rootfs.cramfs" "$ROOTFS_DIR"
        else
            echo "[=] $ROOTFS_DIR base rootfs already present"
        fi

        if [ ! -d "$ROOTFS_DIR/root/gui/pset" ] && [ -f "$ISO_DIR/images/gui.tar.gz" ]; then
            echo "[+] extracting images/gui.tar.gz -> $ROOTFS_DIR/root/gui..."
            mkdir -p "$ROOTFS_DIR/root/gui"
            tar -xzf "$ISO_DIR/images/gui.tar.gz" -C "$ROOTFS_DIR/root/gui"
        fi

        if [ ! -f "$ROOTFS_DIR/root/pdj/rbp" ] && [ -f "$ISO_DIR/images/pdj.tar.gz" ]; then
            echo "[+] extracting images/pdj.tar.gz -> $ROOTFS_DIR/root..."
            mkdir -p "$ROOTFS_DIR/root/pdj"
            tar -xzf "$ISO_DIR/images/pdj.tar.gz" -C "$ROOTFS_DIR/root"
        fi

        if [ -f "$ISO_DIR/images/settings.tar.gz" ] && [ ! -d "$ROOTFS_DIR/root/settings" ]; then
            echo "[+] extracting images/settings.tar.gz..."
            FIRST_ENT="$(tar -tzf "$ISO_DIR/images/settings.tar.gz" 2>/dev/null | head -n 1 || true)"
            case "$FIRST_ENT" in
                settings/*|./settings/*)
                    tar -xzf "$ISO_DIR/images/settings.tar.gz" -C "$ROOTFS_DIR/root"
                    ;;
                *)
                    mkdir -p "$ROOTFS_DIR/root/settings"
                    tar -xzf "$ISO_DIR/images/settings.tar.gz" -C "$ROOTFS_DIR/root/settings"
                    ;;
            esac
        fi

        if [ "$model" = "xz" ]; then
            XZ_ROOTFS_READY="$ROOTFS_DIR"
        else
            RX3_ROOTFS_READY="$ROOTFS_DIR"
        fi
    fi
}

case "$TARGET" in
    xz)  prepare_model_firmware xz ;;
    rx3) prepare_model_firmware rx3 ;;
    all)
        prepare_model_firmware xz
        prepare_model_firmware rx3
        ;;
    openplatter)
        echo "[=] target=openplatter — skipping Pioneer firmware downloads"
        ;;
esac

build_openplatter() {
    [ "$WITH_OPENPLATTER" -eq 1 ] || return 0
    if [ ! -f "$REPO_ROOT/openplatter/Makefile" ]; then
        echo "[!] openplatter/Makefile not found — skipping OpenPlatter"
        return 0
    fi
    echo
    echo "[+] building OpenPlatter v1.0.0 by DJPD66 (ARM32 standalone, XDJ-AZ inspired)..."
    mkdir -p "$REPO_ROOT/deploy/prime4-enginex/rkb/assets"
    if make -C "$REPO_ROOT/openplatter" arm; then
        cp -f "$REPO_ROOT/openplatter/openplatter" "$REPO_ROOT/deploy/prime4-enginex/rkb/assets/openplatter"
        chmod 0755 "$REPO_ROOT/deploy/prime4-enginex/rkb/assets/openplatter"
        echo "[+] OpenPlatter built -> deploy/prime4-enginex/rkb/assets/openplatter"
    else
        echo "!! WARNING: could not cross-compile OpenPlatter ARM32 (install gcc-arm-linux-gnueabi or gcc-arm-linux-gnueabihf)" >&2
    fi
}

# -----------------------------------------------------------------------------
# Step 3b: Compile shims, patched rbp-audio, DirectFB & package EngineX bundle
# -----------------------------------------------------------------------------
if [ "$SKIP_BUILD" -eq 0 ] && { [ -n "$XZ_ROOTFS_READY" ] || [ -n "$RX3_ROOTFS_READY" ]; }; then
    echo
    echo "[+] starting unified Prime 4 (EngineX Dual OS Switch) build..."

    if ! bash "$REPO_ROOT/scripts/build-dualboot-prime4.sh" --check >/dev/null 2>&1; then
        if [ "$(id -u)" -eq 0 ]; then
            echo "[+] installing missing Ubuntu build dependencies..."
            bash "$REPO_ROOT/scripts/build-enginex-prime4.sh" --install-deps
        else
            echo "!! missing build dependencies; run as root first:" >&2
            echo "   sudo bash ./scripts/build-enginex-prime4.sh --install-deps" >&2
            exit 1
        fi
    fi

    if [ "$CLEAN_BUILD" -eq 1 ]; then
        if [ "$TARGET" = "rx3" ] || [ "$TARGET" = "xz" ]; then
            echo "!! UWAGA: --clean-build z --target=$TARGET usuwa deploy/ i DOWGRANIA/ oraz pomija drugi model!" >&2
            echo "   Aby zbudowac i spakowac JEDNOCZESNIE XDJ-RX3 i XDJ-XZ, uzyj: --target=all --clean-build" >&2
        fi
        echo "[+] --clean-build: clearing stale build caches (deploy/, DOWGRANIA/, .cache/directfb-build*, .cache/libdirectfb_fbdev*.so)..."
        rm -rf "$REPO_ROOT/deploy/prime4" "$REPO_ROOT/deploy/prime4-enginex" "$REPO_ROOT/DOWGRANIA" \
               "$REPO_ROOT/.cache/directfb-build"* "$REPO_ROOT/.cache/libdirectfb_fbdev"*.so
        make -s -C "$REPO_ROOT/scripts/shims" clean 2>/dev/null || true
    else
        # Always drop stale DirectFB work trees and cached .so so updated diffs always rebuild cleanly
        rm -rf "$REPO_ROOT/.cache/directfb-build"* "$REPO_ROOT/.cache/libdirectfb_fbdev"*.so
    fi

    if [ ! -f "$REPO_ROOT/.cache/directfb-1.4.0/autogen.sh" ] && command -v git >/dev/null 2>&1; then
        echo "[+] caching DirectFB 1.4.0 source tree (.cache/directfb-1.4.0, pinned commit)..."
        rm -rf "$REPO_ROOT/.cache/directfb-1.4.0"
        mkdir -p "$REPO_ROOT/.cache"
        git clone --depth 1 --branch DIRECTFB_1_4_0 https://github.com/Distrotech/DirectFB.git \
            "$REPO_ROOT/.cache/directfb-1.4.0" || true
        if [ -d "$REPO_ROOT/.cache/directfb-1.4.0/.git" ]; then
            DFB_PIN="243d71d1cfa67ab3963590fe39b25d93a53333dc"
            if [ "$(git -C "$REPO_ROOT/.cache/directfb-1.4.0" rev-parse HEAD 2>/dev/null || true)" != "$DFB_PIN" ]; then
                git -C "$REPO_ROOT/.cache/directfb-1.4.0" fetch --depth 1 origin "$DFB_PIN" 2>/dev/null \
                    && git -C "$REPO_ROOT/.cache/directfb-1.4.0" checkout -q FETCH_HEAD || true
            fi
        fi
    fi

    BUILD_ARGS=""
    [ -n "$XZ_ROOTFS_READY" ]  && BUILD_ARGS="$BUILD_ARGS --xz=$XZ_ROOTFS_READY"
    [ -n "$RX3_ROOTFS_READY" ] && BUILD_ARGS="$BUILD_ARGS --rx3=$RX3_ROOTFS_READY"

    # Build optional Tratosca/rx3-toolkit hook strictly for XDJ-RX3 (never for XDJ-XZ)
    if [ "$WITH_RX3_TOOLKIT" -eq 1 ] && [ -n "$RX3_ROOTFS_READY" ]; then
        echo "[+] building Tratosca/rx3-toolkit hook (XDJ-RX3 ONLY — ignored on XDJ-XZ)..."
        RX3_TK_ARGS="--install-deps"
        [ "$REQUIRE_RX3_TOOLKIT" -eq 0 ] && RX3_TK_ARGS="$RX3_TK_ARGS --optional"
        [ -n "$RX3_TOOLKIT_SRC_OPT" ] && RX3_TK_ARGS="$RX3_TK_ARGS --src=$RX3_TOOLKIT_SRC_OPT"
        # shellcheck disable=SC2086
        bash "$REPO_ROOT/scripts/build-rx3-toolkit.sh" $RX3_TK_ARGS
    elif [ -n "$RX3_ROOTFS_READY" ]; then
        echo "[=] skipping rx3-toolkit (--no-rx3-toolkit); XDJ-RX3 will run stock"
        rm -f "$REPO_ROOT/deploy/prime4/rx3toolkit.so" "$REPO_ROOT/deploy/prime4/rx3toolkit.manifest"
    else
        echo "[=] target is XDJ-XZ only — rx3-toolkit strictly skipped"
        rm -f "$REPO_ROOT/deploy/prime4/rx3toolkit.so" "$REPO_ROOT/deploy/prime4/rx3toolkit.manifest"
    fi

    # Build/configure optional OpticMystic/XZ-Mods (xdj-xz-toolkit) strictly for XDJ-XZ (never for XDJ-RX3)
    if [ "$WITH_XZ_MODS" -eq 1 ] && [ -n "$XZ_ROOTFS_READY" ]; then
        echo "[+] building OpticMystic/XZ-Mods ($XZ_MODS_MODULES) natively on Linux (XDJ-XZ ONLY — ignored on XDJ-RX3)..."
        XZ_MOD_ARGS="--install-deps --modules=$XZ_MODS_MODULES --xz-rootfs=$XZ_ROOTFS_READY"
        [ "$REQUIRE_XZ_MODS" -eq 0 ] && XZ_MOD_ARGS="$XZ_MOD_ARGS --optional"
        [ -n "$XZ_MODS_SRC_OPT" ] && XZ_MOD_ARGS="$XZ_MOD_ARGS --src=$XZ_MODS_SRC_OPT"
        # shellcheck disable=SC2086
        bash "$REPO_ROOT/scripts/build-xz-mods.sh" $XZ_MOD_ARGS
    elif [ -n "$XZ_ROOTFS_READY" ]; then
        echo "[=] skipping XZ-Mods (--no-xz-mods); XDJ-XZ will run stock"
        rm -f "$REPO_ROOT/deploy/prime4/xzmods.so" "$REPO_ROOT/deploy/prime4/xzmods.manifest" "$REPO_ROOT/deploy/prime4/xzmods.conf"
    else
        echo "[=] target is XDJ-RX3 only — XZ-Mods strictly skipped"
        rm -f "$REPO_ROOT/deploy/prime4/xzmods.so" "$REPO_ROOT/deploy/prime4/xzmods.manifest" "$REPO_ROOT/deploy/prime4/xzmods.conf"
    fi

    echo "[+] compiling shims, patched rbp-audio, DirectFB & packaging EngineX bundle..."
    # shellcheck disable=SC2086
    bash "$REPO_ROOT/scripts/build-enginex-prime4.sh" $BUILD_ARGS
    verify_built_bundle

fi

if [ "$SKIP_BUILD" -eq 0 ] && [ "$WITH_OPENPLATTER" -eq 1 ]; then
    build_openplatter
fi

# -----------------------------------------------------------------------------
# Step 4: assemble DOWGRANIA/ (folders for WinSCP + deck repair script)
# -----------------------------------------------------------------------------
DOWGRANIA="$REPO_ROOT/DOWGRANIA"

package_dowgrania() {
    set -- --out="$DOWGRANIA"
    if [ -n "$RX3_ROOTFS_READY" ]; then set -- "$@" "--rx3=$RX3_ROOTFS_READY"; fi
    if [ -n "$XZ_ROOTFS_READY" ];  then set -- "$@" "--xz=$XZ_ROOTFS_READY"; fi
    sh "$REPO_ROOT/scripts/package-dowgrania.sh" "$@"
}

if package_dowgrania; then
    cat <<'PL'
=========================================================================
GOTOWE. Folder DOWGRANIA/ zawiera swiezo skompilowany i zweryfikowany
komplet plikow na Denon Prime 4 (DirectFB SetRegion#+primaryUpdateRegion#,
powerbtn, eng2rb zero-write shadow — zero zapisu na USB/SD + automatyczne
laczenie playlist Rekordbox i Engine DJ, USB/SD dual-slot + eject sd,
opcjonalny mod Tratosca/rx3-toolkit WYLACZNIE dla XDJ-RX3 z auto-fallback,
opcjonalny mod OpticMystic/XZ-Mods WYLACZNIE dla XDJ-XZ z auto-fallback).

Przed wgraniem na czysto (NA PRIME 4 przez SSH) — bezpiecznie odmontuj
stare bind-mounty zanim usuniesz katalogi:
  systemctl stop enginex-rkb.service 2>/dev/null || true
  for m in $(awk '$2 ~ /^\/data\/(rbx3-run|xz-run)(\/|$)/ {print $2}' /proc/mounts | sort -r); do umount "$m" || umount -l "$m"; done
  rm -rf /data/rbx3-run /data/xz-run /data/enginex/rkb /data/fix-on-deck.sh

Skopiuj przez WinSCP (tryb BINARNY, bez rozpakowywania na Windows):
  1) DOWGRANIA/data/rbx3-run      ->  /data/rbx3-run
  2) DOWGRANIA/data/xz-run        ->  /data/xz-run
  3) DOWGRANIA/data/enginex/rkb   ->  /data/enginex/rkb  (utworz /data/enginex)
  4) DOWGRANIA/fix-on-deck.sh     ->  /data/fix-on-deck.sh
  5) DOWGRANIA/dual-os-switch-<wersja>.tar.gz -> wgraj w EngineX Web Console -> Mods
     (1.1.0 dziala na test-482-prime4; dla 1.2.0 przebuduj ./scripts/build-dual-os-switch.sh)

Nastepnie na konsoli (SSH):
     ssh root@<IP_KONSOLI> 'sh /data/fix-on-deck.sh'

Skrypt odtworzy symlinki, usunie ewentualne CRLF, zweryfikuje DirectFB
(SetRegion# + primaryUpdateRegion#), powerbtn, usb-watch.sh, ustawi
wlasciciela 0:0 i chmody (0755) oraz wykona enginex-rkb-switch validate.
Po uruchomieniu: Control Center -> Dual Boot: EngineX / XDJ-RX3 / XDJ-XZ.

Szczegoly (po polsku): DOWGRANIA/PRZECZYTAJ.txt
=========================================================================
PL
else
    echo
    echo "!! Nie udalo sie utworzyc DOWGRANIA/ (brak rootfs lub deploy/prime4-enginex?)." >&2
    echo "   Uruchom ponownie: ./install.sh $DEST --target=$TARGET" >&2
fi
