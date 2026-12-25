#!/bin/sh
# package-dowgrania.sh — build the DOWGRANIA/ folder copied to the deck with WinSCP.
#
#   scripts/package-dowgrania.sh --out=DOWGRANIA [--rx3=PATH] [--xz=PATH]
#
# It copies the extracted chroots and the rkb bundle as folders (no tarballs to
# unpack on Windows), plus fix-on-deck.sh with an embedded symlink manifest so
# the deck can repair what WinSCP/Windows loses.
set -eu

REPO_ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
OUT="$REPO_ROOT/DOWGRANIA"
RX3_SRC=""
XZ_SRC=""

for arg in "$@"; do
    case "$arg" in
        --out=*) OUT="${arg#*=}" ;;
        --rx3=*) RX3_SRC="${arg#*=}" ;;
        --xz=*)  XZ_SRC="${arg#*=}" ;;
        *) echo "unknown option: $arg" >&2; exit 2 ;;
    esac
done

log() { printf '[dowgrania] %s\n' "$*"; }
warn() { printf '[dowgrania][WARN] %s\n' "$*" >&2; }

copy_tree() {
    cp -al "$1" "$2" 2>/dev/null || cp -a "$1" "$2"
}

rm -rf "$OUT"
mkdir -p "$OUT/data/enginex"

if [ -n "$RX3_SRC" ] && [ -d "$RX3_SRC" ]; then
    log "copying XDJ-RX3 rootfs -> data/rbx3-run"
    copy_tree "$RX3_SRC" "$OUT/data/rbx3-run"
else
    warn "XDJ-RX3 rootfs not available; data/rbx3-run skipped"
fi

if [ -n "$XZ_SRC" ] && [ -d "$XZ_SRC" ]; then
    log "copying XDJ-XZ rootfs -> data/xz-run"
    copy_tree "$XZ_SRC" "$OUT/data/xz-run"
else
    warn "XDJ-XZ rootfs not available; data/xz-run skipped"
fi

RKB_SRC="$REPO_ROOT/deploy/prime4-enginex/rkb"
if [ -d "$RKB_SRC" ]; then
    log "copying rkb bundle -> data/enginex/rkb"
    cp -a "$RKB_SRC" "$OUT/data/enginex/rkb"
else
    warn "deploy/prime4-enginex/rkb not found; run the build first"
fi

if [ -x "$REPO_ROOT/openplatter/openplatter" ]; then
    mkdir -p "$OUT/data/enginex/rkb/assets"
    cp -f "$REPO_ROOT/openplatter/openplatter" "$OUT/data/enginex/rkb/assets/openplatter"
    chmod 0755 "$OUT/data/enginex/rkb/assets/openplatter"
    log "included OpenPlatter v1.0.0 by DJPD66 -> data/enginex/rkb/assets/openplatter"
fi

MOD_VER=""
if [ -f "$REPO_ROOT/mods/dual-os-switch/mod.json" ] && command -v python3 >/dev/null 2>&1; then
    MOD_VER="$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["version"])' "$REPO_ROOT/mods/dual-os-switch/mod.json" 2>/dev/null || true)"
fi
if [ -n "$MOD_VER" ] && [ -f "$REPO_ROOT/dual-os-switch-$MOD_VER.tar.gz" ]; then
    cp -a "$REPO_ROOT/dual-os-switch-$MOD_VER.tar.gz" "$OUT/"
    log "included dual-os-switch-$MOD_VER.tar.gz"
else
    for f in "$REPO_ROOT"/dual-os-switch-*.tar.gz; do
        if [ -f "$f" ]; then
            cp -a "$f" "$OUT/"
        fi
    done
fi

# --- fix-on-deck.sh ---------------------------------------------------------
# One self-contained script: the symlink manifests are embedded below, so the
# user only copies this file plus the folders.
FIX="$OUT/fix-on-deck.sh"
{
cat <<'HEADER'
#!/bin/sh
# fix-on-deck.sh — uruchom NA konsoli Denon Prime 4 jako root:
#   ssh root@<IP_KONSOLI> 'sh /data/fix-on-deck.sh'
#
# Naprawia to, co Windows/WinSCP gubi przy kopiowaniu folderow:
#   - odtwarza symlinki w /data/rbx3-run i /data/xz-run
#   - ustawia wlasciciela 0:0 i chmody (launch.sh/stop.sh 0755)
#   - sprawdza chrooty i waliduje kontrakt Dual Boot Switch
set -eu
DATA="${DUALBOOT_DATA_DIR:-/data}"
RKB="$DATA/enginex/rkb"
RX3="$DATA/rbx3-run"
XZ="$DATA/xz-run"
log() { printf '[fix] %s\n' "$*"; }
warn() { printf '[fix][WARN] %s\n' "$*" >&2; }
die() { printf '[fix][ERROR] %s\n' "$*" >&2; exit 1; }

if [ "${DUALBOOT_SKIP_ROOT:-0}" != "1" ] && [ "$(id -u)" != "0" ]; then
    die "uruchom jako root: ssh root@<IP_KONSOLI> 'sh /data/fix-on-deck.sh'"
fi

for d in "$RX3" "$XZ" "$RKB"; do
    if [ ! -d "$d" ]; then
        warn "brak katalogu $d — czy skopiowales foldery z DOWGRANIA/data?"
    fi
done

count=0
while IFS="$(printf '\t')" read -r tree path target; do
    case "$tree" in
        rx3) base="$RX3" ;;
        xz)  base="$XZ" ;;
        *)   continue ;;
    esac
    if [ ! -d "$base" ]; then
        continue
    fi
    dest="$base/$path"
    mkdir -p "$(dirname "$dest")"
    rm -rf "$dest"
    ln -s "$target" "$dest"
    count=$((count + 1))
done <<'MANIFEST'
HEADER

if [ -n "$RX3_SRC" ] && [ -d "$RX3_SRC" ]; then
    find "$RX3_SRC" -type l -printf 'rx3\t%P\t%l\n'
fi
if [ -n "$XZ_SRC" ] && [ -d "$XZ_SRC" ]; then
    find "$XZ_SRC" -type l -printf 'xz\t%P\t%l\n'
fi

cat <<'FOOTER'
MANIFEST
log "odtworzono $count symlinkow"

fix_tree() {
    if [ ! -d "$1" ]; then
        return 0
    fi
    chown -R 0:0 "$1" 2>/dev/null || true
    chmod -R a+rX "$1" 2>/dev/null || true
    for sub in bin sbin usr/bin usr/sbin lib usr/lib root/pdj; do
        if [ -d "$1/$sub" ]; then
            chmod -R a+x "$1/$sub" 2>/dev/null || true
        fi
    done
}

fix_tree "$RX3"
fix_tree "$XZ"

if [ -d "$RKB" ]; then
    # Napraw ewentualne znaki CRLF (Windows/WinSCP tryb tekstowy) w skryptach i JSON/profile
    for tf in "$RKB/launch.sh" "$RKB/stop.sh" "$RKB/meta.json" "$RKB/profile" "$RKB/assets/fix-dev.sh" "$RKB/assets/usb-watch.sh"; do
        if [ -f "$tf" ] && grep -q "$(printf '\r')" "$tf" 2>/dev/null; then
            warn "wykryto CRLF w $tf — konwertuje do LF"
            tr -d '\r' < "$tf" > "$tf.lf.tmp" && mv -f "$tf.lf.tmp" "$tf"
        fi
    done
    chown -R 0:0 "$RKB" 2>/dev/null || true
    chmod 0755 "$RKB" 2>/dev/null || true
    chmod 0755 "$RKB/launch.sh" "$RKB/stop.sh" 2>/dev/null || true
    chmod 0644 "$RKB/meta.json" "$RKB/profile" 2>/dev/null || true
    if [ -d "$RKB/assets" ]; then
        chmod 0755 "$RKB/assets" 2>/dev/null || true
        find "$RKB/assets" -type f -exec chmod 0755 {} \; 2>/dev/null || true
    fi
    # Sprawdz komplet wymaganych binarek w assets/
    for req in fix-dev.sh usb-watch.sh powerbtn knobshim2.so audioshim.so fbshim-tsc.so; do
        [ -f "$RKB/assets/$req" ] || warn "BRAK wymaganego pliku: $RKB/assets/$req (launch.sh zrobi fallback albo pominie funkcje!)"
    done
    if [ ! -f "$RKB/assets/rbp-audio" ] && [ ! -f "$RKB/assets/rbp-audio-rx3" ] && [ ! -f "$RKB/assets/rbp-audio-xz" ]; then
        warn "BRAK rbp-audio / rbp-audio-rx3 / rbp-audio-xz w $RKB/assets"
    fi
    if [ ! -f "$RKB/assets/libdirectfb_fbdev-rot16.so" ] && [ ! -f "$RKB/assets/libdirectfb_fbdev-rot16-rx3.so" ] && [ ! -f "$RKB/assets/libdirectfb_fbdev-rot16-xz.so" ]; then
        warn "BRAK libdirectfb_fbdev-rot16.so w $RKB/assets"
    fi
    for dfb_so in "$RKB/assets/libdirectfb_fbdev-rot16.so" "$RKB/assets/libdirectfb_fbdev-rot16-rx3.so" "$RKB/assets/libdirectfb_fbdev-rot16-xz.so"; do
        [ -f "$dfb_so" ] || continue
        if command -v strings >/dev/null 2>&1; then
            if strings "$dfb_so" 2>/dev/null | grep -q 'SetRegion#' && strings "$dfb_so" 2>/dev/null | grep -q 'primaryUpdateRegion#'; then
                log "OK DirectFB $(basename "$dfb_so"): SetRegion# + primaryUpdateRegion# obecne"
            else
                warn "STARY/BLEDNY DirectFB $(basename "$dfb_so"): BRAK SetRegion# lub primaryUpdateRegion#!"
            fi
        elif grep -aq 'SetRegion#' "$dfb_so" 2>/dev/null && grep -aq 'primaryUpdateRegion#' "$dfb_so" 2>/dev/null; then
            log "OK DirectFB $(basename "$dfb_so"): SetRegion# + primaryUpdateRegion# obecne"
        else
            warn "STARY/BLEDNY DirectFB $(basename "$dfb_so"): BRAK SetRegion# lub primaryUpdateRegion#!"
        fi
    done
    if [ -f "$RKB/assets/fix-dev.sh" ] && ! grep -q 'CHROOT=' "$RKB/assets/fix-dev.sh" 2>/dev/null; then
        warn "STARY fix-dev.sh wykryty w $RKB/assets — ignoruje CHROOT_DIR i psuje start XDJ-XZ!"
    fi
    if [ -f "$RKB/assets/usb-watch.sh" ] && ! grep -q 'dualboot_ejected' "$RKB/assets/usb-watch.sh" 2>/dev/null; then
        warn "STARY usb-watch.sh wykryty w $RKB/assets — brak obslugi dual-slot USB/SD i bezpiecznego Eject!"
    fi
    if [ -f "$RKB/assets/usb-watch.sh" ] && ! grep -q 'is_sd_card' "$RKB/assets/usb-watch.sh" 2>/dev/null; then
        warn "STARY usb-watch.sh wykryty w $RKB/assets — brak obslugi karty SD/SDHC/SDXC Prime 4!"
    fi
    if [ -f "$RKB/launch.sh" ] && ! grep -q 'powerbtn' "$RKB/launch.sh" 2>/dev/null; then
        warn "STARY launch.sh wykryty w $RKB — brak startu przycisku zasilania powerbtn!"
    fi
    if [ -f "$RKB/assets/eng2rb" ]; then
        log "OK eng2rb obecny w $RKB/assets (waveformy 150 Hz 3-band + playlisty/foldery Engine m.db)"
    else
        warn "BRAK $RKB/assets/eng2rb — zwykle USB Rekordbox zadzialaja normalnie, ale brak auto-analizy i importu playlist Engine DJ! Przebuduj przez ./install.sh."
    fi
    if [ -f "$RKB/assets/rx3toolkit.so" ]; then
        log "OK rx3toolkit.so obecny w $RKB/assets (Tratosca/rx3-toolkit — TYLKO XDJ-RX3, pomijany na XDJ-XZ; wylacznik: /data/rx3-toolkit.off)"
    else
        log "INFO rx3toolkit.so brak w $RKB/assets — XDJ-RX3 uruchomi sie w trybie stock (opcjonalnie przebuduj z clang+lld)"
    fi
    if [ -f "$RKB/assets/xzmods.so" ]; then
        _xzm="$(sed -n 's/^XZMODS_MODULES=//p' "$RKB/assets/xzmods.conf" 2>/dev/null | tail -n 1 || true)"
        log "OK xzmods.so obecny w $RKB/assets (OpticMystic/XZ-Mods — TYLKO XDJ-XZ, moduly: ${_xzm:-all}; pomijany na XDJ-RX3; wylacznik: /data/xz-mods.off)"
    elif [ -f "$RKB/assets/xzmods.conf" ]; then
        _xzm="$(sed -n 's/^XZMODS_MODULES=//p' "$RKB/assets/xzmods.conf" 2>/dev/null | tail -n 1 || true)"
        log "INFO xzmods.conf obecny (moduly: ${_xzm:-none}), ale brak xzmods.so — XDJ-XZ uruchomi sie w trybie stock"
    else
        log "INFO xzmods.so brak w $RKB/assets — XDJ-XZ uruchomi sie w trybie stock (opcjonalnie --with-xz-mods)"
    fi
fi

if [ -x "$RX3/lib/ld-linux.so.3" ]; then
    log "XDJ-RX3 chroot gotowy: $RX3"
    [ -f "$RKB/assets/rbp-audio-rx3" ] || warn "BRAK $RKB/assets/rbp-audio-rx3 dla obecnego chroota XDJ-RX3! Przebuduj z --target=all."
    [ -f "$RKB/assets/libdirectfb_fbdev-rot16-rx3.so" ] || warn "BRAK $RKB/assets/libdirectfb_fbdev-rot16-rx3.so dla obecnego chroota XDJ-RX3! Przebuduj z --target=all."
else
    warn "XDJ-RX3 chroot niekompletny: brak wykonywalnego $RX3/lib/ld-linux.so.3"
fi
if [ -x "$XZ/lib/ld-linux.so.3" ]; then
    log "XDJ-XZ chroot gotowy: $XZ"
    [ -f "$RKB/assets/rbp-audio-xz" ] || warn "BRAK $RKB/assets/rbp-audio-xz dla obecnego chroota XDJ-XZ! Przebuduj z --target=all."
    [ -f "$RKB/assets/libdirectfb_fbdev-rot16-xz.so" ] || warn "BRAK $RKB/assets/libdirectfb_fbdev-rot16-xz.so dla obecnego chroota XDJ-XZ! Przebuduj z --target=all."
else
    warn "XDJ-XZ chroot niekompletny: brak wykonywalnego $XZ/lib/ld-linux.so.3"
fi

if command -v readelf >/dev/null 2>&1; then
    for dfb_lbl in "generic:libdirectfb_fbdev-rot16.so" "rx3:libdirectfb_fbdev-rot16-rx3.so" "xz:libdirectfb_fbdev-rot16-xz.so"; do
        _lbl="${dfb_lbl%%:*}"
        _fn="${dfb_lbl#*:}"
        if [ -f "$RKB/assets/$_fn" ]; then
            log "DirectFB NEEDED ($_lbl): $(readelf -d "$RKB/assets/$_fn" 2>/dev/null | awk '/NEEDED/ && /directfb|direct|fusion/ {print $NF}' | tr '\n' ' ')"
        fi
    done
fi

if command -v nm >/dev/null 2>&1 && [ -d "$RKB/assets" ]; then
    for so in "$RKB/assets"/*.so; do
        [ -f "$so" ] || continue
        if nm -u -D "$so" 2>/dev/null | grep -qE '__isoc23_|_time64|__clock_.*64|__gettimeofday64|__nanosleep64'; then
            warn "NIEZGODNY glibc: $so wymaga symbolu glibc 2.34+/t64/__isoc23_ (brak w glibc 2.13) — przebuduj shimy!"
        fi
    done
fi

if command -v enginex-rkb-switch >/dev/null 2>&1; then
    enginex-rkb-switch validate || warn "enginex-rkb-switch validate zglosil blad"
fi

log "Gotowe."
log "Control Center -> Dual Boot: EngineX / XDJ-RX3 / XDJ-XZ."
log "Po probie uruchomienia sprawdz: tail -n 50 /data/dualboot-launch.log /data/rbp-p.log"
log "Jesli kafelek nadal pokazuje 'Not installed', zrestartuj mod lub urzadzenie."
FOOTER
} > "$FIX"
chmod 0755 "$FIX"

# --- PRZECZYTAJ.txt --------------------------------------------------------
cat > "$OUT/PRZECZYTAJ.txt" <<'TXT'
DualBoot Engine Prime4 — co wgrac na Denon Prime 4
==================================================

Kopiuj przez WinSCP w trybie BINARNY. NIE rozpakowuj i NIE konwertuj plikow.
Foldery kopiuj w calosci (WinSCP moze zgubic symlinki — skrypt je odtworzy).

1) Folder:
     DOWGRANIA/data/rbx3-run
   skopiuj do:
     /data/rbx3-run

2) Folder:
     DOWGRANIA/data/xz-run
   skopiuj do:
     /data/xz-run

3) Folder:
     DOWGRANIA/data/enginex/rkb
   skopiuj do:
     /data/enginex/rkb
   (jesli /data/enginex nie istnieje, utworz go)

4) Plik:
     DOWGRANIA/fix-on-deck.sh
   skopiuj do:
     /data/fix-on-deck.sh

5) Mod (jesli jeszcze nie zainstalowany):
     DOWGRANIA/dual-os-switch-<wersja>.tar.gz (1.1.0 dziala na test-482-prime4;
     1.2.0 po przebudowie build-dual-os-switch.sh zawiera poprawke stateDir)
   wgraj przez EngineX Web Console -> Mods i wlacz go.

Nastepnie zaloguj sie na konsole po SSH i uruchom:

   ssh root@<IP_KONSOLI> 'sh /data/fix-on-deck.sh'

Skrypt:
  - odtworzy symlinki w obu chrootach (Windows je gubi),
  - wykryje/usunie znaki CRLF w skryptach,
  - sprawdzi komplet plikow w assets/ oraz zgodnosc fix-dev.sh / usb-watch.sh,
  - ustawi wlasciciela 0:0 i chmody (launch.sh/stop.sh 0755),
  - sprawdzi chrooty i wykona enginex-rkb-switch validate.

Diagnostyka po fallbacku do EngineX OS:
   tail -n 60 /data/dualboot-launch.log /data/rbp-p.log /data/edb_d.log
   journalctl -u enginex-rkb.service -n 50 --no-pager

Po zakonczeniu: Control Center -> Dual Boot pokaze
EngineX / XDJ-RX3 / XDJ-XZ. Wybierz model i potwierdz.

Uwaga: wiersz "Dual OS Switch" w Web Console (:8080) nalezy do rdzenia
EngineX i nie wyswietla nazw modeli. Liste modeli masz w Control Center,
panelu Mod Hub oraz w ekranie wyboru przy starcie.

Nowe funkcje (eng2rb zero-write shadow + karta SD):
  - ZERO zapisow na pendrive / karte SD / dysk SATA! Wszystko dziala
    w lokalnym shadow-overlay (/tmp lub /data na konsoli; dziala nawet
    z przelacznikiem LOCK na karcie SD).
  - Auto-analiza nieprzeanalizowanych plikow (WAV/AIFF/FLAC/MP3/M4A) w tle:
    duzy waveform 150 Hz (PWV3/PWV5/PWV7), beatgrid (PQTZ) i playlista
    "DualBootDenonEngine Analyzed".
  - Playlisty, zagniezdzone foldery, hot cue i loopy z Engine DJ
    (Engine Library/Database2/m.db czytane wylacznie READ-ONLY).
  - Obie biblioteki (Rekordbox + Engine DJ) na jednym nosniku:
    automatycznie laczone BEZ zadnych markerow i BEZ podmieniania plikow!
    Oryginalne playlisty Rekordbox zostaja na korzeniu (z oryginalnymi
    ANLZ z pendrive'a), a playlisty Engine DJ pojawiaja sie rownolegle
    w folderze "Engine DJ".
  - Wylaczenie auto-analizy na konkretnym nosniku: utworz pusty plik
      DUALBOOTDENONENGINE-WAVE-OFF   (lub ENGINEX-RB-OFF)
  - Karta SD/SDHC/SDXC Prime 4 dziala w obu trybach (XDJ-RX3 i XDJ-XZ).
    Bezpieczne odmontowanie karty SD: sh /data/usb-watch.sh eject sd

Mod Tratosca/rx3-toolkit (TYLKO XDJ-RX3 — NIGDY nie laduje sie na XDJ-XZ):
  - Jesli podczas ./install.sh zbudowano rx3toolkit.so (wymaga clang + lld),
    launch.sh automatycznie laduje go WYLACZNIE w trybie XDJ-RX3 PO shimach
    Prime 4 (fbshim.so:audioshim.so:knobshim.so:rx3toolkit.so).
  - Folder RX3_STEMS/ oraz RX3_RUNTIME/ na pendrive/SD jest automatycznie
    zachowany i widoczny w trybie zero-write shadow overlay.
  - Wewnetrzny zapisywalny katalog na konsoli: /data/rx3-toolkit
    (USB/SD pozostaja nietkniete — zero zapisow na nosnik).
  - Bezpieczenstwo na imprezie (auto-fallback): jesli rbp z rx3toolkit.so
    wyjdzie bledem w pierwszych 8s, launch.sh zapisuje log
    /data/rbp-p-rx3toolkit-crash.log i automatycznie uruchamia stockowy XDJ-RX3.
  - Reczne wylaczenie bez przeinstalowywania:
      touch /data/rx3-toolkit.off
    lub DUALBOOT_RX3_TOOLKIT=0 w /data/enginex/rkb/profile.
    Ponowne wlaczenie: rm -f /data/rx3-toolkit.off

Mod OpticMystic/XZ-Mods / xdj-xz-toolkit (TYLKO XDJ-XZ — NIGDY nie laduje sie na XDJ-RX3):
  - Jesli podczas ./install.sh wybrano XZ-Mods i zbudowano xzmods.so, launch.sh
    automatycznie laduje go WYLACZNIE w trybie XDJ-XZ PO shimach Prime 4
    (fbshim.so:audioshim.so:knobshim.so:xzmods.so).
  - Wybrane moduly (stems, themes, games) zapisywane sa w assets/xzmods.conf
    i przekazywane jako XZMODS_MODULES / XZMODS_STEMS / XZMODS_THEMES / XZMODS_GAMES.
  - Wewnetrzny zapisywalny katalog na konsoli: /data/xz-mods
    (USB/SD pozostaja nietkniete — zero zapisow na nosnik).
  - Bezpieczenstwo na imprezie (auto-fallback): jesli rbp z xzmods.so
    wyjdzie bledem w pierwszych 8s, launch.sh zapisuje log
    /data/rbp-p-xzmods-crash.log i automatycznie uruchamia stockowy XDJ-XZ.
  - Reczne wylaczenie bez przeinstalowywania:
      touch /data/xz-mods.off
    lub DUALBOOT_XZ_MODS=0 w /data/enginex/rkb/profile.
    Ponowne wlaczenie: rm -f /data/xz-mods.off

Przyciski ekranowe HUD (OBIE konsole: XDJ-RX3 i XDJ-XZ):
  - Czysty pasek na srodku gornej krawedzi ekranu (nie zaslania przycisku INFO):
      * Staly gorny pasek: tylko [+] (menu) oraz [SET] (trybik — otwiera menu
        UTILITY/Ustawienia na XDJ-RX3 i XDJ-XZ).
      * Po kliknieciu [+] — wiersz 2: sekcje bez dedykowanego klawisza na Prime 4:
        SRC (SOURCE), INFO, TAG (Tag List), LNK (LINK), RB (Rekordbox MIDI), MIC.
      * Po kliknieciu [+] — wiersz 3 (tylko gdy nosnik jest podlaczony):
        USB1/SD1 oraz USB2/SD2 — bezpieczne odmontowanie (2x klik w ciagu 4s;
        klik poza menu anuluje); INT (klodka) — dysk wewnetrzny SATA Prime 4
        podwojnie zablokowany przed odmontowaniem.
  - Konfiguracja w /data/enginex/rkb/profile:
      DUALBOOT_HUD=1                    (0 = ukryj pasek)
      DUALBOOT_HUD_POS=top-center       (top-center | top-right | top-left | bottom-right)
TXT

log "DOWGRANIA ready: $OUT"
