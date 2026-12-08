# Development Plan & Progress Tracker (`DEVELOPMENT_PLAN.md`)

This document tracks the current implementation status of each module in the `/Users/louis/Documents/project/dvs` repository, upcoming execution steps, and verification scenarios.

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
| **Core** | `include/dvs/shm_bridge.hpp`, `src/core/shm_bridge.cpp` | **Done (POSIX)** | `shm_open` + `fchmod 0666`, header + 200 ms float32 TX/RX rings. Windows side (`Local\NetAudioVSShmV1`) is still a stub. |
| **Core** | `include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp` | **Updated** | 1 ms threads: TX from SHM/test-tone → RTP multicast, per-route RX thread → `JitterBuffer` → SHM. TX automatically splits into 8 ch flows (`plan_tx_flows`); `set_rx_follow()` auto-subscribes to SAP streams. |
| **CLI** | `src/cli/main.cpp` | **Updated** | `interfaces`, `discover`, `run --tone/--tx-flow/--rx-route/--rx-follow/--seconds`. Without `--tx-flow`, 32 ch automatically splits into 4 flows. |
| **Tests** | `tests/test_aes67.cpp` | **Present & passing** | Covers PTP, SAP/SDP, RTP L16/L24, `JitterBuffer`, `ShmBridge`, `plan_tx_flows` (8/20/32/64 ch). |
| **macOS** | `drivers/macos_hal/` (`Info.plist`, `NetAudioVSPlugIn.cpp`, `install_macos_driver.sh`) | **Done (manual install required)** | 22-method `AudioServerPlugIn` + device/stream properties, `WriteMix`/`ReadInput` I/O over SHM. Verified in-process by `test_hal_plugin`. |
| **macOS UI** | `apps/macos/main.swift`, `build_app.sh` | **Done (builds OK)** | SwiftUI panel: interface picker, TX/RX channels, latency, test tone, PTP status, Start/Stop running `netaudiovs run`. |
| **Windows UI** | `apps/windows/main.cpp` | **Created & built on Windows x64** | Win32 panel for NIC selector, TX/RX channels, latency, tone, RX-follow, Start/Stop, and daemon logs. Not yet live-tested with M32. |
| **Windows** | `drivers/windows/asio/` | **Created & tested on Windows x64** | ASIO COM DLL ↔ `ShmBridge`; `test_asio_driver` tests bidirectional audio flow. Not yet tested in a real DAW. |
| **Windows** | `drivers/windows/wdm_wavert/` | **Not created yet** | No `.sys` source or `.inf` yet; requires PortCls/WaveRT implementation, WDK, signing, and device testing. |

> Latest validation on Windows x64: `build_windows.cmd` (MSVC, ASIO SDK 2.3.4) → core + `netaudiovs.exe` + `NetAudioVS_ASIO.dll`, `ctest` 2/2 passed (`test_aes67`, `test_asio_driver`). ASIO driver tested in-process over bidirectional shared memory; not yet tested in a real DAW or with Midas M32.

---

## 2. Next Execution Order

1. **Finish Core & CLI (Phase 1):**
   - Implement `shm_bridge.{hpp,cpp}` and `aes67_engine.{hpp,cpp}`.
   - Implement `src/cli/main.cpp` with:
     - `interfaces` — list active NICs & IPs.
     - `discover` — listen for SAP/SDP & PTPv2 on the LAN.
     - `run` — run the engine (send 1 kHz test tone / SHM bridge to TX multicast `239.69.10.1` + receive flows from M32).
   - `tests/test_aes67.cpp` is already present & passing for core modules; extend with `ShmBridge` and engine tests once implemented, then run `cmake -B build -DNETAUDIOVS_BUILD_MACOS_DRIVER=OFF && cmake --build build && ctest --test-dir build --output-on-failure`.
2. **Initial Field Test with Midas M32 Live (Without System Driver):**
   - Connect Mac to the DN32-DANTE LAN and run `netaudiovs` in test-tone mode.
   - Verify the blue stream appears in **Dante Controller** and routes into M32 channels.
   - Verify `netaudiovs` detects the AES67 multicast flow from M32 and `PtpClock` locks (`LOCKED`) to DN32-DANTE.
3. **Finish macOS HAL Driver (Phase 2):**
   - Create `drivers/macos_hal/Info.plist`, `NetAudioVSPlugIn.cpp`, and `install_macos_driver.sh`.
   - Build target `NetAudioVSDriver` on macOS 12+, install to `/Library/Audio/Plug-Ins/HAL/`, and test multi-channel I/O in a DAW (Logic/Reaper).
4. **Finish Windows 10 Modules (Phase 3):**
   - Add `asio/` and `wdm_wavert/` driver sources along with `.inf` files and Visual Studio/WDK build instructions.
   - Compile and test directly on the church Windows 10 PC.

---

## 3. Verification Checklist

- [ ] **Unit Tests (`ctest`):** All tests for PTPv2 parser, SAP/SDP, RTP L24/L16, `JitterBuffer`, and `ShmBridge` pass with zero warnings.
- [ ] **PTPv2 Lock:** Offset stabilizes when connected to DN32-DANTE over a Gigabit switch (with EEE disabled).
- [ ] **TX to M32:** Stream `239.69.10.1` appears blue in Dante Controller and clean audio reaches the Midas M32 Live.
- [ ] **RX from M32:** AES67 Multicast Flow (with AES67 checked) from DN32-DANTE is discovered via SAP/SDP and arrives cleanly at DAW inputs on macOS/Windows.
- [ ] **Buffer Resilience:** Test `4 ms`, `6 ms`, and `10 ms` latency options from `16×16` up to `64×64` channels without sustained xruns.
