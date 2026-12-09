# Development Plan & Progress Tracker (`DEVELOPMENT_PLAN.md`)

This document tracks the current implementation status of each module in the **NetAudioVS** repository, upcoming execution steps, and verification scenarios.

---

## 1. Module Implementation Status

| Phase | File / Module | Status | Notes |
| :--- | :--- | :--- | :--- |
| **Setup** | `CMakeLists.txt` | **Present** | Targets `netaudiovs_core`, `netaudiovs`, `NetAudioVSDriver`, `test_aes67`. Unwritten sources are skipped automatically (status message during configure), keeping the build green. |
| **Core** | `include/dvs/types.hpp` | **Present** | Basic DVS constants (64 ch, 16 flows, 4/6/10 ms) & configuration structs. |
| **Core** | `include/dvs/net_socket.hpp`, `src/core/net_socket.cpp` | **Present** | UDP multicast, DSCP QoS, POSIX & Winsock2 interface enumeration. |
| **Core** | `include/dvs/ptp_clock.hpp`, `src/core/ptp_clock.cpp` | **Present** | PTPv2 Domain 0 parser, two-step/one-step follower servo, leader fallback. |
| **Core** | `include/dvs/sap_sdp.hpp`, `src/core/sap_sdp.cpp` | **Present** | SAP `239.255.255.255:9875` & AES67 SDP parser/builder. |
| **Core** | `include/dvs/rtp_audio.hpp`, `src/core/rtp_audio.cpp` | **Present** | RTP L16/L24/L32 codec & RTP-timestamp-based `JitterBuffer`. |
| **Core** | `include/dvs/shm_bridge.hpp`, `src/core/shm_bridge.cpp` | **Done (POSIX + Windows)** | `shm_open` + `fchmod 0666` on macOS/Linux; `CreateFileMappingA` (`Local\NetAudioVSShmV1`) on Windows; `session_id` re-attach, signal masks, and 10 Hz per-channel peak meters. |
| **Core** | `include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp` | **Done** | 1 ms threads: TX from SHM/WDM/WASAPI/test-tone → RTP multicast, per-route RX thread → `JitterBuffer` → SHM/WDM/WASAPI. Auto-splits TX into 8-ch flows; `set_rx_follow()` auto-subscribes to SAP streams. |
| **CLI** | `src/cli/main.cpp` | **Done** | `interfaces`, `discover`, `run` (`--tx/--rx/--latency/--tone/--rx-follow/--control`, etc.). |
| **Tests** | `tests/test_aes67.cpp`, `test_wdm_contract.cpp`, `test_wasapi_bridge.cpp`, `drivers/windows/asio/test_asio_driver.cpp` | **4/4 Passing (Windows)** | Covers PTP, SAP/SDP, RTP L16/L24, `JitterBuffer`, `ShmBridge`, `plan_tx_flows`, WDM IOCTL contract, WASAPI bridge, and ASIO driver. |
| **macOS** | `drivers/macos_hal/` (`Info.plist`, `NetAudioVSPlugIn.cpp`, `install_macos_driver.sh`) | **Done (Intel verified)** | `AudioServerPlugIn` (`2×2`–`64×64`), `WriteMix`/`ReadInput` over SHM, loaded by `coreaudiod`. |
| **macOS UI** | `apps/macos/main.swift`, `build_app.sh` | **Done (Intel verified)** | SwiftUI 3-pane control panel (`2×2`–`64×64` incl. `48×48`), universal `x86_64;arm64` build. |
| **Windows UI** | `apps/windows/main.cpp` | **Done & Live-Verified** | Native Win32 3-pane panel (Routing Matrix, Control Panel, Level Meters, WASAPI In/Loopback/Out). Live-tested with Midas M32 + DN32-DANTE and macOS. |
| **Windows ASIO** | `drivers/windows/asio/` | **Done & Live-Verified** | ASIO COM DLL (`NetAudioVS_ASIO.dll`) ↔ `ShmBridge` up to `64×64`; `test_asio_driver` passing and live-tested. |
| **Windows WDM** | `drivers/windows/wdm_wavert/` | **Done & Live-Verified** | Kernel PortCls WaveRT driver (`NetAudioVS_WaveRT.sys`) exposing 8 stereo pairs (`NetAudioVS TX1-2..15-16` & `RX1-2..15-16`) via `IOCTL_NETAUDIOVS_EXCHANGE_AUDIO` + Test Signing + `NetAudioVS-v0.4.2-Win64-Setup.exe`. |

> **Latest validation (`v0.4.2`):**
> - **Windows x64:** `.\installer\windows\build_installer.cmd` → `ctest` **4/4 passed**, `NetAudioVS_WaveRT.sys` signed & loaded, standalone `dist/NetAudioVS-v0.4.2-Win64-Setup.exe` built, and **Windows ↔ Midas M32 + DN32-DANTE** bidirectional AES67 + PTPv2 lock verified live.
> - **macOS ↔ Windows:** Bidirectional `16×16` AES67 streaming & PTPv2 sync verified live on Intel macOS (`lost=0`).

---

## 2. Current Roadmap & Remaining Verification

1. **Completed Milestones:**
   - Phase 1: Core AES67 engine (`PTPv2`, `SAP/SDP`, `RTP`, `ShmBridge`, `WASAPI`, `WdmBridge`) and CLI (`netaudiovs`).
   - Phase 2: macOS CoreAudio HAL driver (`NetAudioVS.driver`) and SwiftUI 3-pane Control Panel (`NetAudioVS.app`).
   - Phase 3: Windows Win32 3-pane Control Panel, ASIO driver (`NetAudioVS_ASIO.dll`), 8-pair stereo WDM/WaveRT driver (`NetAudioVS_WaveRT.sys`), and standalone `NetAudioVS-v0.4.2-Win64-Setup.exe`.
2. **Remaining / Next Work:**
   - **macOS Hardware Tests:** Live `macOS ↔ Midas M32 + DN32-DANTE` verification and **Apple Silicon (`arm64`)** runtime testing.
   - **High-Channel Soak Test:** 30–60 minute **`64×64`** multitrack recording soak test across `4 ms` / `6 ms` / `10 ms`.
   - **Long-Session Resilience:** Optional ASRC / micro-resampling clock-drift compensation and Windows/macOS auto-start + tray/menu-bar mode.

---

## 3. Verification Checklist

- [x] **Unit Tests (`ctest`):** 4/4 passed on Windows (`test_aes67`, `test_wdm_contract`, `test_wasapi_bridge`, `test_asio_driver`).
- [x] **PTPv2 Lock:** `LOCKED` to `DN-DANTE` Grandmaster (`00-1D-C1-...`) over wired Ethernet.
- [x] **TX to M32:** Stream appears blue in Dante Controller and clean audio reaches Midas M32 Live (verified on Windows).
- [x] **RX from M32:** AES67 Multicast Flow from `DN32-DANTE` discovered via SAP/SDP and received cleanly (verified on Windows).
- [x] **Cross-Platform LAN (`Windows ↔ macOS`):** `16×16` bidirectional streaming verified (`lost=0`).
- [ ] **macOS ↔ M32 & Apple Silicon (`arm64`):** Live verification on M-series Mac and physical M32 hardware.
- [ ] **Buffer Resilience (`64×64` Soak):** Extended `64×64` multitrack recording test across `4 ms`, `6 ms`, and `10 ms` without sustained xruns.
