<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/netaudiovs-logo-dark.svg">
    <source media="(prefers-color-scheme: light)" srcset="docs/assets/netaudiovs-logo-light.svg">
    <img alt="NetAudioVS — Open AES67 Virtual Soundcard" src="docs/assets/netaudiovs-logo-light.svg" width="240">
  </picture>
</p>

<h1 align="center">NetAudioVS — Open AES67 Virtual Soundcard</h1>

<p align="center">
  <em>Personal &amp; Church Internal Use · macOS (≥ 12) &amp; Windows 10/11 · Midas M32 Live + Klark Teknik DN32-DANTE (Brooklyn III)</em>
</p>

---

NetAudioVS is an open-standard **AES67** (IEEE 1588-2008 PTPv2, SAP/SDP, and RTP PCM) virtual soundcard project designed for internal non-profit (church) use so **macOS (≥ 12)** and **Windows 10** computers can exchange multi-channel audio over Ethernet with Dante devices that support AES67 mode—specifically the **Midas M32 Live** with a **Klark Teknik DN32-DANTE (Audinate Brooklyn III)** expansion card.

> **Important — Protocol Scope & Limitations**
> This project does **not** use or reverse-engineer Audinate's proprietary Dante protocol.
> - **Computer → Mixer:** Uses **SAP/SDP** (`239.255.255.255:9875`) so streams appear in **Dante Controller** as **AES67 (blue)** streams and can be routed directly to M32 input channels.
> - **Mixer → Computer:** Uses an **AES67 Multicast Flow** created on the DN32-DANTE in Dante Controller (max 8 channels per flow), then received and routed by the NetAudioVS application.
> - **Sample Rate:** AES67 interoperability on Dante devices runs fixed at **48 kHz** (L24 / L16 PCM, 1 ms packet time).

---

## Screenshots

### Windows Control Panel (`NetAudioVS v0.4.0`)

<p align="center">
  <img alt="NetAudioVS Windows Control Panel — 16x16 Routing Matrix, Level Meters, and PTPv2 Status" src="docs/assets/screenshot-windows-running.png" width="100%">
</p>
<p align="center">
  <sub>3-pane Control Panel running 16×16 AES67 routing between <code>NetAudioVS-Mac</code> and <code>NetAudioVS-Win</code> with live RX level meters and PTPv2 telemetry.</sub>
</p>

| Channel Presets (`2×2` – `64×64`) | Latency Buffers (`4 ms` / `6 ms` / `10 ms`) |
| :---: | :---: |
| <img alt="NetAudioVS Channel Presets" src="docs/assets/screenshot-windows-channels.png" width="100%"> | <img alt="NetAudioVS Latency Options" src="docs/assets/screenshot-windows-latency.png" width="100%"> |

### macOS Control Panel (`NetAudioVS v0.4.0`)

<p align="center">
  <img alt="NetAudioVS macOS Control Panel — 16x16 Routing Matrix, Level Meters, and PTPv2 LOCKED Status" src="docs/assets/screenshot-macos-running.png" width="100%">
</p>
<p align="center">
  <sub>Native SwiftUI Control Panel on macOS running 16×16 AES67 routing, live TX level meters, and PTPv2 locked to <code>NetAudioVS-Win</code>.</sub>
</p>

| Channel Presets (`2×2` – `64×64`) | Latency Buffers (`4 ms` / `6 ms` / `10 ms`) |
| :---: | :---: |
| <img alt="NetAudioVS macOS Channel Presets" src="docs/assets/screenshot-macos-channels.png" width="100%"> | <img alt="NetAudioVS macOS Latency Options" src="docs/assets/screenshot-macos-latency.png" width="100%"> |

---

## Feature Targets (Equivalent to Basic DVS over AES67)

- **Channels:** Configurable up to **64×64 @ 48 kHz** (and local driver support up to 32×32 @ 96 kHz).
- **Encoding:** 16-, 24-, or 32-bit PCM (AES67 wire format: L24 / L16).
- **Latency Buffers:** **4 ms, 6 ms, 10 ms**.
- **Flows:** Up to **16 flows** (max 8 channels per AES67 multicast flow for Brooklyn III compatibility).
- **Clocking:** **PTPv2 (IEEE 1588-2008) Domain 0** Follower + optional Leader fallback.
- **Platforms:**
  - **macOS ≥ 12 (Monterey):** CoreAudio HAL `AudioServerPlugIn` (user-space `.driver`, Universal Binary `x86_64;arm64`). *(Currently tested on Intel macOS only; **Apple Silicon has not been tested yet**.)*
  - **Windows 10:** ASIO (user-space `.dll`) and WDM/WaveRT (kernel-mode `.sys` via WDK).

---

## Directory Structure

```text
dvs/
├── CMakeLists.txt
├── README.md
├── docs/
│   ├── assets/                # Brand logos & sized icon assets for GitHub docs
│   ├── ARCHITECTURE.md        # Engine architecture, shared memory IPC, and OS drivers
│   ├── PROTOCOL_AES67.md      # PTPv2, SAP/SDP, RTP L24/L16, and QoS DSCP specifications
│   ├── MIDAS_M32_SETUP.md     # Midas M32 Live + DN32-DANTE & network switch setup guide
│   ├── PLATFORM_MACOS.md      # Build, CoreAudio sandbox, & .driver installation on macOS 12+
│   ├── PLATFORM_WINDOWS.md    # Building & signing ASIO + WDM/WaveRT drivers on Windows 10
│   └── DEVELOPMENT_PLAN.md    # Current module status, roadmap, & testing checklist
├── include/dvs/               # C++17 core engine headers
├── src/
│   ├── core/                  # Socket, PTPv2, SAP/SDP, RTP, SHM, and engine implementations
│   └── cli/                   # CLI daemon & router (planned)
├── drivers/
│   ├── macos_hal/             # CoreAudio AudioServerPlugIn (planned)
│   └── windows/               # Windows ASIO & WDM WaveRT drivers (planned)
└── tests/                     # Unit tests (planned)
```

---

## Current Development Status

See full details in [docs/DEVELOPMENT_PLAN.md](docs/DEVELOPMENT_PLAN.md).

- **Already implemented:**
  - [CMakeLists.txt](CMakeLists.txt)
  - [include/dvs/types.hpp](include/dvs/types.hpp)
  - [include/dvs/net_socket.hpp](include/dvs/net_socket.hpp) & [src/core/net_socket.cpp](src/core/net_socket.cpp)
  - [include/dvs/ptp_clock.hpp](include/dvs/ptp_clock.hpp) & [src/core/ptp_clock.cpp](src/core/ptp_clock.cpp)
  - [include/dvs/sap_sdp.hpp](include/dvs/sap_sdp.hpp) & [src/core/sap_sdp.cpp](src/core/sap_sdp.cpp)
  - [include/dvs/rtp_audio.hpp](include/dvs/rtp_audio.hpp) & [src/core/rtp_audio.cpp](src/core/rtp_audio.cpp)
  - [include/dvs/shm_bridge.hpp](include/dvs/shm_bridge.hpp) & [src/core/shm_bridge.cpp](src/core/shm_bridge.cpp) — POSIX SHM (macOS/Linux)
  - [include/dvs/aes67_engine.hpp](include/dvs/aes67_engine.hpp) & [src/core/aes67_engine.cpp](src/core/aes67_engine.cpp)
  - [src/cli/main.cpp](src/cli/main.cpp) — `netaudiovs interfaces | discover | run`
  - [tests/test_aes67.cpp](tests/test_aes67.cpp) — assertions for PTP, SAP/SDP, RTP L16/L24, `JitterBuffer`, `ShmBridge`
  - [`drivers/macos_hal/`](drivers/macos_hal/) — CoreAudio HAL plug-in + manual install script
  - [`apps/macos/main.swift`](apps/macos/main.swift) — SwiftUI control panel

- **Build + test (macOS 12.7.6):** `cmake -S . -B build -DNETAUDIOVS_BUILD_MACOS_DRIVER=ON`, `cmake --build build`, `ctest --test-dir build --output-on-failure` — 2/2 passed; plugin build & audio I/O tested in-process.
- **Architecture:** builds produce universal binaries (`x86_64` + `arm64`) for the driver, daemon, and UI app. On Apple Silicon (M Series), the HAL plug-in **must** contain an `arm64` slice — `coreaudiod`'s driver-service process on Apple Silicon is arm64-only, and Rosetta does not translate dylibs into an arm64 process.
- **System-wide HAL installation** requires `sudo`: `sudo ./drivers/macos_hal/install_macos_driver.sh`. Afterward NetAudioVS should appear in Audio MIDI Setup; actual installation/loading has not yet been verified.
- The UI is built with `./apps/macos/build_app.sh`, then `open apps/macos/NetAudioVS.app`.

- **Next stage (not yet implemented):**
  - `drivers/windows/` — ASIO + WDM/WaveRT (requires Windows + WDK)

> Verified on macOS 12.7.6 (AppleClang): 0-warning build, `ctest` 2/2 passed, and:
> - TX 32 ch → 4 AES67 flows (`239.69.10.1`–`.4`), all 4 discovered via SAP by `netaudiovs discover`.
> - `--rx-follow` auto-subscribes to third-party AES67 streams (tested with a mock transmitter): route appears, `rx` increments, `lost=0`.
> - HAL driver tested in-process (`test_hal_plugin`); SwiftUI app builds and launches.
>
> Not yet verified: driver loading by `coreaudiod` after installation (requires admin) and live testing with Midas M32 / Dante Controller.

---

## Supporting Documentation

1. [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Component design & real-time data flow.
2. [docs/PROTOCOL_AES67.md](docs/PROTOCOL_AES67.md) — AES67 network packet details & Dante compatibility.
3. [docs/MIDAS_M32_SETUP.md](docs/MIDAS_M32_SETUP.md) — Configuring M32 Live, DN32-DANTE, Dante Controller, and the church network switch.
4. [docs/PLATFORM_MACOS.md](docs/PLATFORM_MACOS.md) — CoreAudio HAL plugin development & installation on macOS ≥ 12.
5. [docs/PLATFORM_WINDOWS.md](docs/PLATFORM_WINDOWS.md) — ASIO + WDM/WaveRT development & installation on Windows 10.
6. [docs/DEVELOPMENT_PLAN.md](docs/DEVELOPMENT_PLAN.md) — Progress tracker & testing guide.
