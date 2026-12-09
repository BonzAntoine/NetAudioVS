# macOS Development & Installation Guide (≥ 12 Monterey)

This document describes the virtual audio driver implementation on **macOS 12+** using **CoreAudio HAL `AudioServerPlugIn`** along with sandbox constraints to keep in mind.

---

## 1. Why Use `AudioServerPlugIn` (Instead of a Kext)?

- Since macOS Catalina/Big Sur/Monterey (12+), Apple deprecated and restricted third-party kernel extensions (`.kext`).
- **`AudioServerPlugIn`** runs entirely in **user-space** inside the `coreaudiod` system daemon.
- It does not require kext signing or disabling SIP (*System Integrity Protection*), and appears natively in **Audio MIDI Setup**, **Logic Pro**, **Reaper**, **Pro Tools**, **OBS**, **Zoom**, etc.

---

## 2. `coreaudiod` Sandbox Rules on macOS 12+

Inspecting the `/System/Library/Sandbox/Profiles/com.apple.audio.coreaudiod.sb` sandbox profile on macOS 12.7.6 shows:
- **Allowed:** `(allow ipc-posix-shm)` — POSIX Shared Memory communication via `shm_open()` + `mmap()`.
- **Restricted:** Arbitrary file reads/writes in `/tmp` or user home directories are blocked by the sandbox.

**Implementation Implications in `NetAudioVSPlugIn.cpp` & `ShmBridge`:**
1. **Use `shm_open`**, not regular files in `/tmp`.
2. **Maximum `shm_open` name length on macOS is 31 characters** (including the leading `/`). Use a short name such as `"/NetAudioVSShmV1"`.
3. **Cross-user permissions:** `coreaudiod` runs as user `_coreaudiod`, whereas the NetAudioVS daemon/CLI runs as the logged-in user. When creating the SHM object, call `fchmod(fd, 0666)` so both processes can `mmap` read/write without `EACCES`.

---

## 3. `NetAudioVS.driver` Bundle Structure

CMake target `NetAudioVSDriver` produces a macOS bundle:

```text
NetAudioVS.driver/
└── Contents/
    ├── Info.plist        # CFBundlePackageType = BNDL, AudioServerPlugIn factory UUID
    └── MacOS/
        └── NetAudioVS       # Mach-O dynamic/bundle binary
```

### Key Properties in `AudioServerPlugIn`
- **Factory Function:** `NetAudioVS_Create` registered in `Info.plist` under `CFPlugInFactories` with interface type `443ABAB8-E7B3-491A-B985-BEB9187030DB` (`kAudioServerPlugInTypeUUID`).
- **Channels & Sample Rate:**
  - Default `48000.0 Hz` (supports `44100`, `48000`, `88200`, `96000` Hz per the device rate table).
  - Internal CoreAudio stream format: `kAudioFormatLinearPCM` `Float32` interleaved (or non-interleaved), as exposed to DAWs.
  - TX/RX channel counts (up to `64×64`) are read from the `ShmBridge` header (or default to `16×16` if the daemon is not yet running).
- **Zero-Allocation in `DoIOOperation`:**
  - `DoIOOperation` executes on CoreAudio's real-time audio thread (`AURemoteIO`). Only perform reads/writes against the `ShmBridge` ring buffers (or `memset` zero-fill if the daemon is inactive).

---

## 4. Building & Installing on macOS

### Prerequisites
- Xcode Command Line Tools (`clang++`, `CoreAudio.framework`, `CoreFoundation.framework`)
- `cmake` ≥ 3.16

> **Current status (`v0.4.2`):** `NetAudioVS.driver` and `NetAudioVS.app` build as Universal Binaries (`x86_64;arm64`) and are verified live on **Intel macOS** (including bidirectional `16×16` AES67 streaming with Windows). **Apple Silicon (`arm64`)** and live `macOS ↔ M32` testing are not yet verified.

### Build & Package Steps

To build from source and optionally create a standalone `.pkg` installer (`dist/NetAudioVS-v0.4.2-macOS.pkg`):
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./apps/macos/build_app.sh
./installer/macos/build_pkg.sh
```

### Installing the HAL Driver (requires `sudo`)
```bash
sudo cp -R build/NetAudioVS.driver /Library/Audio/Plug-Ins/HAL/
sudo killall coreaudiod
```

### Verification & Debugging
1. Check whether the driver is loaded by the system:
   ```bash
   system_profiler SPAudioDataType
   ```
   or open **Audio MIDI Setup** (`/Applications/Utilities/Audio MIDI Setup.app`) and verify that **NetAudioVS** appears with the configured input & output channels.
2. Monitor `coreaudiod` logs if the driver fails to load:
   ```bash
   log stream --predicate 'process == "coreaudiod"' --level debug
   ```
3. To uninstall the driver:
   ```bash
   sudo rm -rf /Library/Audio/Plug-Ins/HAL/NetAudioVS.driver
   sudo killall coreaudiod
   ```
