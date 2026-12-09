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

NetAudioVS is an open-standard **AES67** (IEEE 1588-2008 PTPv2, SAP/SDP, and RTP PCM) virtual soundcard project designed for internal non-profit (church) use so **macOS (≥ 12)** and **Windows 10/11** computers can exchange multi-channel audio over Ethernet with Dante devices that support AES67 mode—specifically the **Midas M32 Live** with a **Klark Teknik DN32-DANTE (Audinate Brooklyn III)** expansion card.

> **Important — Protocol Scope & Limitations**
> This project does **not** use or reverse-engineer Audinate's proprietary Dante protocol.
> - **Computer → Mixer:** Uses **SAP/SDP** (`239.255.255.255:9875`) so streams appear in **Dante Controller** as **AES67 (blue)** streams and can be routed directly to M32 input channels.
> - **Mixer → Computer:** Uses an **AES67 Multicast Flow** created on the DN32-DANTE in Dante Controller (max 8 channels per flow), then received and routed by the NetAudioVS application.
> - **Sample Rate:** AES67 interoperability on Dante devices runs fixed at **48 kHz** (L24 / L16 PCM, 1 ms packet time).

---

## Screenshots

### Windows Control Panel (`NetAudioVS v0.4.2`)

<p align="center">
  <img alt="NetAudioVS Windows Control Panel — 16x16 Routing Matrix, Level Meters, and PTPv2 Status" src="docs/assets/screenshot-windows-running.png" width="100%">
</p>
<p align="center">
  <sub>3-pane Control Panel running bidirectional 16×16 AES67 routing between <code>NetAudioVS-Mac</code> and <code>NetAudioVS-Win</code> with live TX/RX level meters and PTPv2 telemetry.</sub>
</p>

| Channel Presets (`2×2` – `64×64`, incl. `48×48`) | Latency Buffers (`4 ms` / `6 ms` / `10 ms`) |
| :---: | :---: |
| <img alt="NetAudioVS Channel Presets" src="docs/assets/screenshot-windows-channels.png" width="100%"> | <img alt="NetAudioVS Latency Options" src="docs/assets/screenshot-windows-latency.png" width="100%"> |

| WDM Playback Endpoints (`NetAudioVS TX1-2..15-16`) | WDM Recording Endpoints (`NetAudioVS RX1-2..15-16`) |
| :---: | :---: |
| <img alt="NetAudioVS Windows WDM Playback Endpoints" src="docs/assets/screenshot-windows-wdm-playback.png" width="340"> | <img alt="NetAudioVS Windows WDM Recording Endpoints" src="docs/assets/screenshot-windows-wdm-recording.png" width="340"> |

<p align="center">
  <img alt="NetAudioVS Network Telemetry in Windows Resource Monitor — 16x16 Bidirectional AES67 RTP, PTPv2, and SAP/SDP" src="docs/assets/screenshot-windows-network.jpg" width="100%">
</p>
<p align="center">
  <sub>Windows Resource Monitor during bidirectional 16×16 streaming: 2 TX + 2 RX RTP multicast flows (<code>239.69.x.x:5004</code>), PTPv2 (<code>224.0.1.129:319/320</code>), and SAP/SDP (<code>239.255.255.255:9875</code>) using ~2% of Ethernet.</sub>
</p>

### macOS Control Panel (`NetAudioVS v0.4.2`)

<p align="center">
  <img alt="NetAudioVS macOS Control Panel — 16x16 Routing Matrix, Level Meters, and PTPv2 LOCKED Status" src="docs/assets/screenshot-macos-running.png" width="100%">
</p>
<p align="center">
  <sub>Native SwiftUI Control Panel on macOS running bidirectional 16×16 AES67 routing, live TX/RX level meters, and PTPv2 locked to <code>NetAudioVS-Win</code> (<code>off=127805ns</code>).</sub>
</p>

| Channel Presets (`2×2` – `64×64`, incl. `48×48`) | Latency Buffers (`4 ms` / `6 ms` / `10 ms`) |
| :---: | :---: |
| <img alt="NetAudioVS macOS Channel Presets" src="docs/assets/screenshot-macos-channels.png" width="100%"> | <img alt="NetAudioVS macOS Latency Options" src="docs/assets/screenshot-macos-latency.png" width="100%"> |

| macOS Sound Preferences (`Virtual`) | Audio MIDI Setup (`16 ins / 16 outs @ 48 kHz`) |
| :---: | :---: |
| <img alt="NetAudioVS in macOS Sound Preferences" src="docs/assets/screenshot-macos-sound.png" width="380"> | <img alt="NetAudioVS in macOS Audio MIDI Setup" src="docs/assets/screenshot-macos-audiomidi.png" width="380"> |

---

## Features

- **Channels:** Symmetric presets **`2×2`**, **`4×4`**, **`8×8`**, **`16×16`**, **`32×32`**, **`48×48`**, and **`64×64`** @ **48 kHz**.
- **Encoding:** 16-, 24-, or 32-bit PCM (AES67 wire format: L24 / L16, 1 ms packet time).
- **Latency Buffers:** **4 ms, 6 ms, 10 ms**.
- **Flows:** Auto-split into **8-channel AES67 multicast flows** (e.g., `6 × 8 ch` for `48×48`, `8 × 8 ch` for `64×64`) for Dante Brooklyn III compatibility.
- **Clocking:** **PTPv2 (IEEE 1588-2008) Domain 0** Follower + optional Leader fallback.
- **Platforms:**
  - **macOS ≥ 12 (Monterey+):** CoreAudio HAL `AudioServerPlugIn` (`NetAudioVS.driver`, Universal Binary `x86_64;arm64`, up to `64×64`) + native SwiftUI Control Panel (`NetAudioVS-v0.4.2-macOS.pkg`). *(Verified on Intel macOS; **Apple Silicon `arm64` runtime has not been tested on physical hardware yet** — M-series testers welcome!)*
  - **Windows 10/11 (x64):** ASIO (`NetAudioVS_ASIO.dll`, up to `64×64`), WDM/WaveRT (`NetAudioVS_WaveRT.sys`, 8 stereo pairs **`NetAudioVS TX1-2..15-16`** & **`RX1-2..15-16`**), WASAPI bridge (`In` / `Loopback` / `Out`), and standalone installer (`NetAudioVS-v0.4.2-Win64-Setup.exe`).

---

## Directory Structure

```text
NetAudioVS/
├── CMakeLists.txt
├── README.md
├── CHANGELOG.md
├── docs/
│   ├── assets/                # Brand logos, icons, & UI screenshots
│   ├── USER_GUIDE.md          # End-user installation, UI, & troubleshooting guide
│   ├── ARCHITECTURE.md        # Engine architecture, shared memory IPC, and OS drivers
│   ├── PROTOCOL_AES67.md      # PTPv2, SAP/SDP, RTP L24/L16, and QoS DSCP specifications
│   ├── MIDAS_M32_SETUP.md     # Midas M32 Live + DN32-DANTE & network switch setup guide
│   ├── PLATFORM_MACOS.md      # Build, CoreAudio sandbox, & .driver installation on macOS 12+
│   ├── PLATFORM_WINDOWS.md    # Building & signing ASIO + WDM/WaveRT drivers on Windows 10/11
│   └── DEVELOPMENT_PLAN.md    # Module status, roadmap, & testing checklist
├── include/dvs/               # C++17 core engine headers
├── src/
│   ├── core/                  # Socket, PTPv2, SAP/SDP, RTP, SHM, WASAPI, & engine
│   └── cli/                   # CLI daemon & router (`netaudiovs`)
├── apps/
│   ├── macos/                 # SwiftUI Control Panel (`NetAudioVS.app`)
│   └── windows/               # Native Win32 Control Panel (`NetAudioVSControl.exe`)
├── drivers/
│   ├── macos_hal/             # CoreAudio AudioServerPlugIn (`NetAudioVS.driver`)
│   └── windows/               # Windows ASIO DLL, WDM/WaveRT kernel driver, & setup helpers
├── installer/                 # Standalone Windows (`NetAudioVS-v*-Win64-Setup.exe`) & macOS (`.pkg`) installers
└── tests/                     # Unit tests (`ctest`)
```

---

## Current Development Status (`v0.4.2`)

See [CHANGELOG.md](CHANGELOG.md), [docs/USER_GUIDE.md](docs/USER_GUIDE.md), and [docs/DEVELOPMENT_PLAN.md](docs/DEVELOPMENT_PLAN.md) for details.

- **Implemented & Verified:**
  - **AES67 Core Engine:** IEEE 1588-2008 PTPv2 (Leader & Follower), SAP/SDP discovery, RTP L16/L24, `JitterBuffer`, `ShmBridge`, and dynamic `2×2`–`64×64` channel routing matrix with 10 Hz per-channel level metering.
  - **macOS (`≥ 12`, tested on Intel macOS):**
    - CoreAudio HAL `AudioServerPlugIn` (`drivers/macos_hal/NetAudioVS.driver`), loaded by `coreaudiod`.
    - Native SwiftUI Control Panel (`apps/macos/NetAudioVS.app`) built as Universal Binary (`x86_64;arm64`).
    - Build & package: `cmake -S . -B build -DNETAUDIOVS_BUILD_MACOS_DRIVER=ON && cmake --build build && ./apps/macos/build_app.sh && ./installer/macos/build_pkg.sh` (or install HAL manually with `sudo ./drivers/macos_hal/install_macos_driver.sh`).
  - **Windows (`10/11`, tested on x64):**
    - Native Win32 3-pane Control Panel (`apps/windows/NetAudioVSControl.exe`).
    - ASIO driver (`NetAudioVS_ASIO.dll`), kernel-mode WDM/WaveRT driver (`NetAudioVS_WaveRT.sys`), WASAPI bridge (`In` / `Loopback` / `Out`), and standalone installer (`dist/NetAudioVS-v0.4.2-Win64-Setup.exe`).
    - Windows `ctest`: **4/4 passed** (`test_aes67`, `test_wdm_contract`, `test_wasapi_bridge`, `test_asio_driver`).
  - **Cross-Platform & Hardware Verification:**
    - Live **16×16 bidirectional** AES67 streaming and PTPv2 clock sync verified between `NetAudioVS-Win` and `NetAudioVS-Mac` (`lost=0`).
    - **Windows ↔ Midas M32 + DN32-DANTE** (bidirectional: Windows TX → M32, DN32-DANTE AES67 Multicast Flow → Windows RX, & PTPv2 locked to `DN-DANTE`) verified live.

- **Not Yet Verified:**
  - **Apple Silicon (`arm64`) hardware:** Universal Binary (`x86_64;arm64`) is configured, but runtime behavior on M-series Macs has not been tested yet.
  - **macOS ↔ Midas M32 + DN32-DANTE live test:** End-to-end macOS bidirectional routing with physical M32 / DN32-DANTE hardware.

---

## Supporting Documentation

1. [docs/USER_GUIDE.md](docs/USER_GUIDE.md) — End-user setup, 3-pane UI walkthrough, telemetry reference, & troubleshooting.
2. [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Component design & real-time data flow.
3. [docs/PROTOCOL_AES67.md](docs/PROTOCOL_AES67.md) — AES67 network packet details & Dante compatibility.
4. [docs/MIDAS_M32_SETUP.md](docs/MIDAS_M32_SETUP.md) — Configuring M32 Live, DN32-DANTE, Dante Controller, and the church network switch.
5. [docs/PLATFORM_MACOS.md](docs/PLATFORM_MACOS.md) — CoreAudio HAL plugin development & installation on macOS ≥ 12.
6. [docs/PLATFORM_WINDOWS.md](docs/PLATFORM_WINDOWS.md) — ASIO + WDM/WaveRT development & installation on Windows 10/11.
7. [docs/DEVELOPMENT_PLAN.md](docs/DEVELOPMENT_PLAN.md) — Progress tracker & testing guide.
8. [docs/BENCHMARKS.md](docs/BENCHMARKS.md) — `netaudiovs bench` soak-test & `Win <-> Mac` / `Win <-> M32` benchmark guide.
