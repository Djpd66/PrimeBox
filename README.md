# DualBoot Engine Prime4

Run the standalone **rekordbox-based XDJ-RX3 (firmware v1.20) or XDJ-XZ (v1.26) runtime** on supported Denon DJ hardware running EngineX OS.

PrimeBox provides the compatibility layer, build tooling and EngineX integration needed to adapt the Pioneer DJ runtime to the target hardware. With **Dual Boot Switch 1.1.0**, you can choose between:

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
| Dual Boot Switch 1.1.0 | Working | EngineX OS / XDJ-RX3 / XDJ-XZ selection |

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
| `DOWGRANIA/dual-os-switch-1.1.0.tar.gz` | EngineX Web Console → Mods |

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

## Dual Boot Switch 1.1.0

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

The build produces static ARM helper binaries for armv7 and arm64.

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
