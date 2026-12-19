# DualBoot Engine Prime4

Run the standalone **rekordbox-based XDJ-RX3 (firmware v1.20) or XDJ-XZ (v1.26) runtime** on supported Denon DJ hardware running EngineX OS.

PrimeBox provides the compatibility layer, build tooling and EngineX integration needed to adapt the Pioneer DJ runtime to the target hardware. With **Dual Boot Switch 1.2.0**, you can choose between:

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
| USB / SD media | Working | rekordbox database support (`export.pdb`) |
| Audio | Working | 44.1 kHz, master and headphone outputs; multi-channel ALSA / XMOS |
| Beat FX / Sound Color FX | Working | Prime 4 control and display integration |
| Prime 4 (JC11) build target | Working | Ubuntu build pipeline |
| Dual Boot Switch 1.2.0 | Working | EngineX OS / XDJ-RX3 / XDJ-XZ selection |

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
```

The model-selection smoke test checks the launcher hand-off without requiring a physical deck. It does not replace testing on the target hardware.

---

## Repository layout

```text
PrimeBox/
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

PrimeBox is an independent interoperability and preservation project. It is **not affiliated with, sponsored by or endorsed by** Pioneer DJ, AlphaTheta, Denon DJ or inMusic.

All product names and trademarks belong to their respective owners and are used only to identify compatible products. Compatibility does not imply authorization or endorsement by those companies.

Original project code is licensed under the MIT License (see [LICENSE](LICENSE)). DirectFB patches remain subject to LGPL-2.1, and third-party components retain their respective licenses. See the relevant source directories and license files for details.
