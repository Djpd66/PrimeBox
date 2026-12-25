# DualBoot Engine Prime4

Run the standalone **rekordbox-based XDJ-RX3 (firmware v1.20) or XDJ-XZ (v1.26) runtime** on supported Denon DJ hardware running EngineX OS.

DualBootDenonEngine provides the compatibility layer, build tooling and EngineX integration needed to adapt the Pioneer DJ runtime to the target hardware. With **Dual Boot Switch 1.2.0**, you can choose between:

- **EngineX OS**
- **XDJ-RX3**
- **XDJ-XZ**

Supported targets:

| Device | Platform ID | Runtime |
|---|---|---|
| Denon DJ Prime 4 (1st generation) | `JC11` | XDJ-RX3 / XDJ-XZ |
| Denon DJ Prime GO | `JP11` | XDJ-RX3 / XDJ-XZ |

> **Important:** This repository does not include Pioneer DJ / AlphaTheta firmware, the `rbp` application, Denon firmware or rekordbox content. You must provide the required firmware and AES key yourself. The build tools extract and patch the files locally.

> **Full guide (Polish):** Open [index.html](index.html) for the architecture, firmware workflow, compatibility shims, touchscreen handling, runtime details and installation instructions. It is a static page and works offline.

---

## Features and project status

| Subsystem | Status | Notes |
|---|---|---|
| Firmware extraction and AES decryption | Working | XDJ-RX3 v1.20 and XDJ-XZ v1.26 |
| Display and rotation | Working | DirectFB fbdev; RGB565/RGB32 conversion and rotation |
| Touchscreen | Working | ILI2117 evdev input translated to the RX3 touch protocol |
| Hardware controls | Working | Buttons, knobs, faders and jog wheels on Prime 4 / Prime GO |
| USB / SD media | Working | Dual-slot USB + Prime 4 SD/SDHC/SDXC mount & safe eject (`usb-watch.sh eject sd`) on both XDJ-RX3 and XDJ-XZ |
| Waveforms & auto-analysis (`eng2rb`) | Working | Zero-dependency static C analyzer (WAV/AIFF/FLAC/MP3/M4A, 150 Hz `PWV3`–`PWV7`, `PQTZ`); streaming 4 KB DeviceSQL writer (`MAX_TRACKS = 2,000,000`), Smart Playlists-Only auto-mode above 25k tracks, playlist chunking |
| Engine DJ playlists (`m.db`) | Working | Strictly read-only import & `ro` mount protection (never alters Engine DJ playlists); automatic merge alongside Rekordbox in a zero-write shadow overlay |
| Multi-drive hub (`hub2` on `usb2`) | Working | 1–2 drives mount normally with full playlists; 3+ drives (internal SATA + SD + USB) expose extra drives read-only as subfolders under `usb2` + Row 4 Drive Switcher in the `[+]` HUD |
| Audio, Headphone CUE & SPLIT | Working | 44.1 kHz multi-channel ALSA / XMOS with `-EPIPE`/short-write retry; shared `/tmp/.dualboot_mixer` on both RX3 & XZ; strict 2-state `SPLIT` cue (`OFF` ↔ `ON`), rising-edge debounce, ~4 ms click-free smoothing, Color FX SVF bypass reset |
| Hardware LEDs & buttons | Working | Fixed Global `SHIFT` vs `TAG LIST` leak on Prime 4, `Shift+Sync/KeyLock/Vinyl/Slip` LED desync, jog/bend reset on Load, loop-exit pad resync, `LINK` LED feedback, single-owner eject blink timer |
| Beat FX / Sound Color FX | Working | Prime 4 control and display integration |
| XDJ-RX3 touch calibration patch | Working | NOPs `updateFactor` (`0x34F00C` / `0x34F018`) in `Calibration::dataHandler` so Pioneer calibration preserves ILI2117 touch accuracy |
| Prime 4 (JC11) build target | Working | Native Ubuntu/Debian Linux build pipeline |
| Dual Boot Switch 1.2.0 | Working | EngineX OS / XDJ-RX3 / XDJ-XZ selection (1.1.0 remains compatible on `test-482-prime4`) |
| `rx3-toolkit` mod (optional) | XDJ-RX3 only | Builds `Tratosca/rx3-toolkit` (`librx3_core.so` → `rx3toolkit.so`) with `clang`+`lld`; preloaded after Prime 4 shims with 8 s auto-fallback; **never loaded on XDJ-XZ** |
| `XZ-Mods` / `xdj-xz-toolkit` (optional) | XDJ-XZ only | Native Ubuntu/Debian Linux builder (`scripts/build-xz-mods.sh`, no PowerShell/Docker) for `OpticMystic/xdj-xz-toolkit` with module selection (`stems`, `themes`, `games`), `xzmods.conf`, `/data/xz-mods` & 8 s auto-fallback; **never loaded on XDJ-RX3** |

“Working” describes the current project test status; hardware and firmware combinations may still behave differently. See [Known limitations and safety](#known-limitations-and-safety).

---

## Quick start

### 1. Build on Ubuntu

Clone the repository and provide the firmware/key inputs required by the installer. Then run:

```bash
sudo ./install.sh extracted/ --target=all
```

The installer builds the required runtime components and prepares a `DOWGRANIA/` directory containing the files intended for transfer to the deck.

The exact inputs and build details are documented in [index.html](index.html). Do not commit firmware, extracted vendor binaries or private keys to this repository.

### 2. Transfer the payload

Use WinSCP in **binary** transfer mode. Copy the generated folders/files to the matching locations on the device:

| Local path | Destination on the deck |
|---|---|
| `DOWGRANIA/data/rbx3-run` | `/data/rbx3-run` |
| `DOWGRANIA/data/xz-run` | `/data/xz-run` |
| `DOWGRANIA/data/enginex/rkb` | `/data/enginex/rkb` |
| `DOWGRANIA/fix-on-deck.sh` | `/data/fix-on-deck.sh` |
| `DOWGRANIA/dual-os-switch-1.2.0.tar.gz` | EngineX Web Console → Mods |

Copy directories as directories; do not flatten their contents. The generated `fix-on-deck.sh` script repairs permissions and symlinks that may not survive a Windows file-transfer workflow.

### 3. Repair and validate on the device

Connect to the deck over SSH and run:

```bash
ssh root@YOUR_DECK 'sh /data/fix-on-deck.sh'
```

Review the script output and resolve any reported validation errors before switching runtimes.

### 4. Select the runtime

After installing the Dual Boot Switch mod, use **Control Center → Dual Boot** to select **EngineX OS**, **XDJ-RX3** or **XDJ-XZ**.

The Mod Hub panel also provides runtime and boot-mode controls. The EngineX Web Console runs on port `:8080`; its core “Switch OS” entry is not the model selector. See the full guide for the available control surfaces and boot modes.

---

## Using `install.sh`

`install.sh` is the main automated setup script. It can download the official firmware ZIP, obtain the matching AES key from the vendor's GPL source archives, extract the firmware, build the compatibility components and assemble the `DOWGRANIA/` transfer package.

Run it from the repository root on Ubuntu:

```bash
chmod +x install.sh
./install.sh --help
```

The first argument is the output/work directory. If omitted, the current directory is used. The target is selected with `--target`.

### Full installation build

Build both supported runtimes and create the combined Dual Boot package:

```bash
sudo ./install.sh extracted/ --target=all
```

Build only one runtime:

```bash
sudo ./install.sh extracted/ --target=rx3
sudo ./install.sh extracted/ --target=xz
```

Targets:

| Option | What it builds |
|---|---|
| `--target=rx3` | XDJ-RX3 firmware v1.20 |
| `--target=xz` | XDJ-XZ firmware v1.26 |
| `--target=all` | Both runtimes and the unified Dual Boot package |

If `--target` is omitted in an interactive terminal, the script displays a menu. In a non-interactive session, it defaults to `all`.

The script checks for required build tools and may request root privileges (or use `sudo`) to install missing Ubuntu dependencies. Run the full build with an account that can use `sudo`. Downloads and extracted working files are stored under the chosen output directory; the AES key files are placed in the repository's `keys/` directory.

### Download and key-only modes

These modes are useful when you want to prepare inputs separately from compilation:

```bash
# Download firmware and obtain/extract the AES key, but skip compilation
./install.sh extracted/ --target=rx3 --download-only

# Same as --download-only
./install.sh extracted/ --target=xz --skip-build

# Download/unzip firmware only; skip GPL key extraction and build
./install.sh extracted/ --target=all --skip-key

# Extract the AES key from GPL archives only; do not download firmware or build
./install.sh extracted/ --target=rx3 --key-only

# Force re-download of GPL archives and re-extract the key
./install.sh extracted/ --target=all --force-key
```

Notes:
- `--download-only` and `--skip-build` still perform the firmware/key preparation steps; they do not compile the runtime.
- `--skip-key` skips key extraction as well as compilation. Use it only when you intentionally want the firmware ZIP download/unpack step without preparing keys.
- `--key-only` skips firmware download and compilation. It searches the vendor GPL archives for the key.
- Existing firmware downloads and valid key files are reused where possible. `--force-key` tells the script to fetch GPL archives again.
- `--keep-gpl-tmp` keeps temporary unpacked GPL files for troubleshooting. Without it, the script removes those temporary GPL working files after successful key extraction.

### All options

| Option | Description |
|---|---|
| `--target=MODEL` | Select `xz`, `rx3` or `all`. |
| `--download-only` | Download firmware and extract/verify AES key(s); skip build. |
| `--skip-build` | Alias for `--download-only`. |
| `--skip-key` | Skip GPL/key extraction and build. |
| `--key-only` | Skip firmware download and build; extract AES key(s) only. |
| `--force-key` | Re-download GPL archives even if a key file already exists. |
| `--with-rx3-toolkit` / `--no-rx3-toolkit` | Enable or skip `Tratosca/rx3-toolkit` (**XDJ-RX3 only**). |
| `--require-rx3-toolkit` | Fail build if `rx3-toolkit` cannot be compiled (default: warn & continue). |
| `--rx3-toolkit-src=DIR` | Use an existing local `Tratosca/rx3-toolkit` checkout. |
| `--with-xz-mods` / `--no-xz-mods` | Enable or skip `OpticMystic/XZ-Mods` / `xdj-xz-toolkit` (**XDJ-XZ only**). |
| `--xz-mods=LIST` | Select XDJ-XZ modules: `stems`, `themes`, `games`, `all`, or `none` (default: `all`). |
| `--require-xz-mods` | Fail build if `XZ-Mods` cannot be compiled (default: warn & continue). |
| `--xz-mods-src=DIR` | Use an existing local `OpticMystic/xdj-xz-toolkit` checkout. |
| `--clean-build` | Clean stale build outputs (`.cache/directfb-build*`, `deploy/`, `DOWGRANIA/`). |
| `--keep-gpl-tmp` | Keep temporary GPL extraction files in the output directory. |
| `-h`, `--help` | Print the script's usage information. |

### What happens when it finishes?

A successful full build creates or updates `DOWGRANIA/` in the repository root (not inside the output directory). It contains the directory structure and files intended for transfer to the deck, including `fix-on-deck.sh` and the Dual Boot Switch archive.

Continue with [Transfer the payload](#2-transfer-the-payload) and [Repair and validate on the device](#3-repair-and-validate-on-the-device) in the Quick start section. Read `DOWGRANIA/PRZECZYTAJ.txt` for the generated Polish transfer notes.

If the script stops with an error, keep the terminal output. Check that the selected target, available disk space, network connection and required build dependencies are correct before rerunning it. Do not share AES keys or proprietary firmware when asking for help.

---

## Dual Boot Switch 1.2.0

The mod integrates runtime selection into EngineX:

- Control Center **Dual Boot** tile.
- Mod Hub panel with status and runtime selection.
- Optional boot prompt and alternate-boot modes.
- Web Console integration for returning to EngineX OS.

The selected model is stored temporarily in `/run/enginex/rkb-model` (tmpfs). The runtime launcher uses that value when `DUALBOOT_MODEL=auto`:

| Selection | Runtime directory |
|---|---|
| XDJ-RX3 | `/data/rbx3-run` |
| XDJ-XZ | `/data/xz-run` |
| EngineX OS | Return to the native EngineX environment |

The model selection is runtime state, not a bootloader replacement. A normal power cycle returns to EngineX OS.

Rebuild the mod archive with:

```bash
./scripts/build-dual-os-switch.sh
```

The script reads the version from `mods/dual-os-switch/mod.json`, runs Go formatting, vetting and tests, cross-compiles static ARM helper binaries for armv7 and arm64, then creates a reproducible archive at the repository root. The current module version is **1.2.0**, so the generated file is `dual-os-switch-1.2.0.tar.gz`. The packaging step copies the generated versioned archive into `DOWGRANIA/`.

---

## Build and verification

Useful build commands:

```bash
# Install missing build dependencies
sudo ./scripts/build-dualboot-prime4.sh --install-deps

# Build for Prime 4 or Prime GO
./scripts/build-dualboot-prime4.sh --target=prime4
./scripts/build-dualboot-prime4.sh --target=primego

# Build the EngineX runtime package
./scripts/build-enginex-prime4.sh

# Build the Dual Boot Switch mod
./scripts/build-dual-os-switch.sh
```

Run the available checks:

```bash
cd mods/dual-os-switch/src/dual-os-switch
go vet ./...
go test -race ./...

cd -
sh tests/test-launch-model.sh
sh tests/test-rx3-toolkit.sh
sh tests/test-xz-mods.sh
sh tests/test-eng2rb.sh
```

The smoke tests check the launcher hand-off, XDJ-RX3-only `rx3-toolkit` and XDJ-XZ-only `XZ-Mods` gating/fallback/native-Linux-plan contracts, `eng2rb` audio analysis, Engine DJ `m.db` read-only import, DeviceSQL `export.pdb` / `ANLZ0000.{DAT,EXT,2EX}` output, and dual-library safety invariants without requiring a physical deck. They do not replace testing on the target hardware.

---

## Libraries, Waveforms & Prime 4 SD Card

The runtime bundles **`eng2rb`** (compiled and packaged into `DOWGRANIA/data/enginex/rkb/assets/eng2rb` by `install.sh` / `build-enginex-prime4.sh`). It runs out-of-process at low priority (`nice -n 15`, `ionice -c 3`) with **`--out-root`**, so the **physical USB, SD card or SATA drive is never written to** — zero renamed files, zero backup copies, zero markers on your media (even works with an SD card `LOCK` switch enabled).

### Automatic zero-write shadow merge (no manual toggles)

Generated `export.pdb` and `ANLZ0000.{DAT,EXT,2EX}` files live strictly on the console (`/tmp/eng2rb-shadow/usb{1,2}` when `/tmp` has ≥ 256 MB free, otherwise `/data/eng2rb-shadow/usb{1,2}`) and are exposed to `rbp` via a read-only **multi-lower `overlayfs`** (with automatic fallback to a read-only `tmpfs` `mount --bind` view on kernels without `overlayfs`):

| Media contents | Automatic behavior (zero writes to media) |
|---|---|
| Rekordbox only (`export.pdb`, no `m.db`, no loose tracks) | `eng2rb` exits cleanly (`2`) — **direct mount, zero shadow overhead** |
| Engine DJ only (`Engine Library/Database2/m.db`) | Reads `m.db` read-only; writes playlists, nested folders, track order, cues/loops & 150 Hz waveforms to shadow |
| **Both Rekordbox + Engine DJ** | Reads **both** read-only and merges them in shadow: keeps Rekordbox playlists & original `ANLZ` intact at root, adds Engine DJ playlists/folders under a dedicated **`Engine DJ`** root folder (zero duplicate tracks) |
| Loose audio files (WAV/AIFF/FLAC/MP3/M4A) | Analyzed into shadow with 150 Hz waveforms (`PWV3`/`PWV5`/`PWV7`), beatgrid (`PQTZ`) and playlist **“DualBootDenonEngine Analyzed”** |

### Per-drive control markers & SD card eject

- `DUALBOOTDENONENGINE-WAVE-OFF` or `ENGINEX-RB-OFF` on a drive root disables `eng2rb` completely for that drive.
- `DUALBOOTDENONENGINE_AUTO_ANALYZE=0` disables background analysis globally in `usb-watch.sh`.
- **Prime 4 SD card slot (`/dev/mmcblk*`):** supported on both **XDJ-RX3** and **XDJ-XZ** (`device/type` in `SD`/`SDHC`/`SDXC` or non-`MMC` with `removable=1`; internal eMMC/boot/rpmb/system mounts are always excluded). External SD cards are always treated as removable and appear with `slot1_is_sd` / `slot2_is_sd` in `/tmp/dualboot_usb_state`. Safely unmount with:

```bash
sh /data/usb-watch.sh eject sd
```

If an audio track is currently open on the drive, `eng2rb` defers the `rbp` mount refresh until playback stops.

### Large libraries (2 TB+), read-only Engine DJ protection & 3+ drives

- **Streaming DeviceSQL writer:** `eng2rb` streams 4 KB pages with `MAX_TRACKS = 2,000,000`, automatically switches to **Smart Playlists-Only** mode above `25,000` tracks, and supports playlist chunking (`--playlist-chunk`, `--chunk-size`) to stay lightweight on the Prime 4's 2 GB RAM RK3288.
- **Strict read-only (`ro`) safety:** physical SATA, USB and SD drives are mounted read-only under XDJ-RX3 / XDJ-XZ so Pioneer firmware cannot corrupt your Engine DJ playlists when returning to EngineX OS.
- **Multi-drive `hub2` on `usb2`:** Pioneer firmware natively provides 2 slots (`usb1`, `usb2`). With 1–2 drives connected they mount directly with full playlists; with **3+ drives** (e.g., internal SATA + SD + front/rear USB), `usb1` gets the primary Rekordbox → internal SATA drive with playlists, while `usb2` exposes remaining drives read-only as subfolders (`SATA_*`, `SD_*`, `USB_*`) for browsing via `FOLDERS` and switching via Row 4 of the `[+]` HUD drawer.

---

## Optional `Tratosca/rx3-toolkit` mod (XDJ-RX3 only)

`install.sh` integrates [`Tratosca/rx3-toolkit`](https://github.com/Tratosca/rx3-toolkit) via `scripts/build-rx3-toolkit.sh` **strictly for XDJ-RX3 v1.20** — it is never copied into or preloaded inside the XDJ-XZ runtime.

- **Build options (on Ubuntu VPS):** interactive `install.sh` asks on TTY (`1) Tylko stock XDJ-RX3` vs `2) XDJ-RX3 + Tratosca/rx3-toolkit`). Non-interactive builds enable it by default with `--optional` (missing `clang`/`lld` or network errors warn and still build stock XDJ-RX3/XZ). Flags: `--with-rx3-toolkit`, `--no-rx3-toolkit`, `--require-rx3-toolkit`, `--rx3-toolkit-src=DIR`.
- **No `autoexec.bin` needed:** `build-rx3-toolkit.sh` compiles `librx3_core.so`, verifies ELF32 ARM EABI5 soft-float, rejects `bcmp` and `GLIBC_2.14+`/`__isoc23_`/`_time64`, and installs it as `assets/rx3toolkit.so` (+ `rx3toolkit.manifest`).
- **Prime 4 compatibility:** `launch.sh` loads `/usr/lib/rx3toolkit.so` **after** `fbshim.so:audioshim.so:knobshim.so`, keeping Prime 4 display/touch, Master (CH 1–2) & Headphone (CH 3–4) routing (for Touch Cue), and Color FX/Beat FX controls intact. `usb-watch.sh` preserves top-level `RX3_STEMS/` and `RX3_RUNTIME/` directories read-only in its zero-write shadow overlay, and `launch.sh` bind-mounts a writable internal `/data/rx3-toolkit` directory (`RX3_TOOLKIT_RUNTIME=/data/rx3-toolkit`, `RX3_TOOLKIT_PLATFORM=prime4`).
- **Honest limitation:** upstream `rx3-toolkit` currently targets USB-resident `RX3_RUNTIME/` writes; under our zero-write shadow overlay, reading `RX3_STEMS/` and `RX3_RUNTIME/settings.cfg` works without modifying your USB/SD, while direct writes back to the media return read-only (`EROFS`) unless upstream honors `RX3_TOOLKIT_RUNTIME`.
- **Gig-safe toggle & auto-fallback:** disable anytime with `touch /data/rx3-toolkit.off` or `DUALBOOT_RX3_TOOLKIT=0` in `/data/enginex/rkb/profile`. If `rbp` exits non-zero within the first 8 s with `rx3toolkit.so` loaded, `launch.sh` saves `/data/rbp-p-rx3toolkit-crash.log` and automatically relaunches stock XDJ-RX3.

---

## Optional `OpticMystic/XZ-Mods` / `xdj-xz-toolkit` (XDJ-XZ only)

`install.sh` integrates [`OpticMystic/XZ-Mods`](https://github.com/OpticMystic/XZ-Mods) via its open-source MIT companion device toolkit [`OpticMystic/xdj-xz-toolkit`](https://github.com/OpticMystic/xdj-xz-toolkit) (`scripts/build-xz-mods.sh`) **strictly for XDJ-XZ v1.26** — it is never copied into or preloaded inside the XDJ-RX3 runtime.

- **Native Ubuntu/Debian Linux build (no PowerShell, no Docker):** `scripts/build-xz-mods.sh` installs missing cross-build deps (`gcc-arm-linux-gnueabi`, `binutils-arm-linux-gnueabi`, `clang`, `lld`, `zlib1g-dev`, `pkg-config`), reuses `.cache/directfb-1.4.0`, extracts `-D` defines and `-l` flags from upstream `build_hook.ps1` / `Dockerfile.cross` as plain text, filters out `main()`/test files, and compiles with `-march=armv5t -mfloat-abi=soft -U_TIME_BITS -U_FILE_OFFSET_BITS -fno-builtin-bcmp` against `--xz-rootfs=$XZ_ROOTFS_READY` (glibc ≤ 2.13, `NEEDED` verified).
- **Interactive 2-step prompt in `install.sh`:** for `--target=xz` or `--target=all` on a TTY, `install.sh` asks (1) stock XDJ-XZ vs XDJ-XZ + XZ-Mods and (2) which modules to enable (`all`, `stems`, `themes`, `games`, or a custom comma-separated list). CLI equivalents: `--with-xz-mods`, `--no-xz-mods`, `--xz-mods=stems,themes`, `--require-xz-mods`, `--xz-mods-src=DIR`.
- **Dry-run build plan:** inspect discovered sources and flags without compiling using `bash scripts/build-xz-mods.sh --src=/path/to/xdj-xz-toolkit --modules=stems --dry-run-plan`.
- **Runtime isolation & gig-safe fallback:** `launch.sh` saves module flags in `assets/xzmods.conf`, exports `XZMODS_PLATFORM=prime4`, `XZMODS_RUNTIME=/data/xz-mods`, and `XZMODS_MODULES`/`XZMODS_STEMS`/`XZMODS_THEMES`/`XZMODS_GAMES`, bind-mounts internal writable `/data/xz-mods` (zero writes to USB/SD), and loads `/usr/lib/xzmods.so` **after** `fbshim.so:audioshim.so:knobshim.so`. Disable anytime with `touch /data/xz-mods.off` or `DUALBOOT_XZ_MODS=0` in `/data/enginex/rkb/profile`. Early exit (≤ 8 s) saves `/data/rbp-p-xzmods-crash.log` and automatically relaunches stock XDJ-XZ.

---

## On-screen HUD buttons (XDJ-RX3 & XDJ-XZ)

Both **XDJ-RX3 (`1280×800`)** and **XDJ-XZ (`800×480`)** render a compact, well-spaced translucent pill bar centered at the top edge (`scripts/shims/dualboot_hud.h`, injected inline into DirectFB `fbdev_rotate_primary` and hit-tested in `fbshim-tsc.c`):

- **Always-visible top bar**: only **`+`** (expandable drawer toggle) and **`SET`** (gear icon — opens Pioneer's native **UTILITY / Settings** menu via `/tmp/dualboot_menu_req` → `knobshim2.c`).
- **`+` (expanded drawer — Row 2)**: XDJ-RX3/XZ sections without a dedicated Prime 4 hardware key — **`SRC`** (`k_source`), **`INFO`** (`k_info`), **`TAG`** (`k_taglist`), **`LNK`** (`k_link`), **`RB`** (`k_rekordbox`), and **`MIC`** (`k_mic`) — sent via `/tmp/dualboot_hud_cmd` → `knobshim2.c`. Tapping outside or picking a section closes the drawer.
- **`+` (expanded drawer — Row 3, when media is mounted)**:
  - **`USB1` / `SD1` / `USB2` / `SD2`** (removable media): **2-tap safe eject** (first tap arms amber `EJ?` for 4 s; second tap requests safe unmount via `/tmp/dualboot_eject_req`; tapping outside cancels).
  - **`INT` (padlock icon)**: Engine Prime 4 internal SATA drive — **double-locked** against accidental unmount (refused in both `fbshim-tsc.c` and `usb-watch.sh`, flashes amber `LOCK`).
- **`+` (expanded drawer — Row 4, Drive Switcher)**: shown when multiple drives are connected so you can quickly switch active media slots without leaving the deck UI.
- Configure in `/data/enginex/rkb/profile`: `DUALBOOT_HUD=1` (`0` to hide) and `DUALBOOT_HUD_POS=top-center` (`top-center`, `top-right`, `top-left`, or `bottom-right`).

---

## Repository layout

```text
DualBootDenonEngine/
├── README.md
├── index.html                 Full project guide (Polish)
├── install.sh                 Firmware/build/package pipeline
├── deploy/                    EngineX payloads and installers
├── mods/dual-os-switch/       Dual Boot Switch sources (Go + QML)
├── scripts/                   Build and on-device scripts
│   └── shims/                 LD_PRELOAD compatibility shims (C)
├── tests/                     Runtime-selection tests
├── tools/                     Firmware and build utilities
├── keys/                      Local AES key input (gitignored)
└── DOWGRANIA/                 Generated transfer package
```

Generated build output and locally supplied vendor files may not be present in a fresh checkout.

---

## Architecture at a glance

The build pipeline extracts the ARM32 soft-float runtime from the supplied XDJ firmware, applies interoperability patches, and packages it for the EngineX environment.

At runtime, compatibility components bridge differences between the two hardware platforms:

- **Display:** patched DirectFB fbdev support, pixel-format conversion and rotation.
- **Touch:** ILI2117 input events translated to the XDJ-RX3 touch interface.
- **Controls:** Prime 4 / Prime GO MIDI and SysEx translated to runtime key events.
- **Audio:** JUCE/ALSA compatibility and multi-channel output routing.
- **Media:** USB/SD monitoring and rekordbox database integration.
- **Launcher:** selects the matching runtime and provides a path back to EngineX OS.

For implementation details, memory maps, environment variables and troubleshooting, see [index.html](index.html).

---

## Known limitations and safety

- This is an experimental, hardware-specific interoperability project. Back up important data and make sure you understand the recovery procedure before installing anything.
- Installing third-party software may affect device stability, warranty coverage or vendor support. A mistake or incompatible payload can make the device unusable.
- The project does not modify the bootloader as part of its documented runtime-selection design; nevertheless, this is not a guarantee that every installation or failure mode is risk-free.
- Use only firmware and keys you are legally entitled to access. Firmware decryption, modification and execution may be restricted by local law or vendor terms.
- Never download or redistribute firmware, proprietary applications, database content or keys from this repository's issue discussions or external mirrors.

If you encounter a problem, include the device model, EngineX version, selected runtime, build command and relevant logs when opening an issue. Do not attach proprietary firmware or secret keys.

---

## Legal and licensing

DualBootDenonEngine is an independent interoperability and preservation project. It is **not affiliated with, sponsored by or endorsed by** Pioneer DJ, AlphaTheta, Denon DJ or inMusic.

All product names and trademarks belong to their respective owners and are used only to identify compatible products. Compatibility does not imply authorization or endorsement by those companies.

Original project code is licensed under the MIT License (see [LICENSE](LICENSE)). DirectFB patches remain subject to LGPL-2.1, and third-party components retain their respective licenses. See the relevant source directories and license files for details.
