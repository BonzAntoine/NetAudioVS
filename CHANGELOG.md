# Changelog

All notable changes to the **NetAudioVS** (formerly **OpenDVS**) project are documented in this file.

## [0.4.2] - 2026-12-10

### Added
- **Built-in Soak Benchmark CLI (`netaudiovs bench`, `src/cli/main.cpp`, `docs/BENCHMARKS.md`):**
  - Added an automated `netaudiovs bench` subcommand measuring TX/RX packet rate & bandwidth, packet loss, late ticks, and PTPv2 lock % + `avg` / `p95` / `max` jitter percentiles, with `--label` and `--out` Markdown table export.
  - Published measured Windows ↔ macOS (`32×32`, `64×64`, and `Local TX-only`) benchmark results and full hardware/NIC testbench specs in `docs/BENCHMARKS.md`.

### Changed
- **Real-time `Aes67Engine` Tuning (`include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp`, `src/core/net_socket.cpp`, `src/core/ptp_clock.cpp`):**
  - Replaced hot-path `stats_mutex_` locking across RX threads and `io_loop` with lock-free `std::atomic` counters.
  - Increased `SO_RCVBUF` to `2 MB` per RX route and `SO_SNDBUF` to `1 MB`.
  - Elevated RX and PTP thread priorities (`THREAD_PRIORITY_HIGHEST` on Windows, `QOS_CLASS_USER_INTERACTIVE` on macOS), cutting `64×64` `late_ticks` by ~**16×–17×** (`10,351` → `612–634`) and stabilizing PTPv2 lock at **`100.0%`**.
- **Version Metadata:**
  - Bumped version metadata across CMake, core (`kVersionString`), Windows Control Panel/Installer (`NetAudioVS-v0.4.2-Win64-Setup.exe`), macOS bundles/installer (`NetAudioVS-v0.4.2-macOS.pkg`), and documentation to `0.4.2`.

### Fixed
- **macOS `.pkg` Bundle Relocation (`installer/macos/build_pkg.sh`):**
  - Disabled `pkgbuild` bundle relocation via `--component-plist` + `productbuild` so `NetAudioVS.app` always installs into `/Applications` instead of relocating to a pre-existing local build directory.

## [0.4.1] - 2026-12-10

### Added
- **`48x48` Channel Preset (`apps/windows/main.cpp`, `apps/macos/main.swift`, `docs/USER_GUIDE.md`):**
  - Added `48x48` (`6 × 8 ch` TX flows) to the symmetric `Channels (TX × RX)` preset selector on both Windows and macOS (automatically using the 2-column level meter layout).
- **8 Stereo WDM WaveRT Pairs (`drivers/windows/wdm_wavert/`):**
  - Split the Windows WDM WaveRT driver into 8 independent stereo pairs (`NetAudioVS TX1-2`..`NetAudioVS TX15-16` for Playback and `NetAudioVS RX1-2`..`NetAudioVS RX15-16` for Recording) with per-pair kernel ring buffers and `PKEY_Device_DeviceDesc` endpoint names so non-DAW Windows apps can route to separate channel pairs concurrently.
- **Documentation & Visuals (`README.md`, `docs/USER_GUIDE.md`, `docs/BENCHMARKS.md`):**
  - Added Windows & macOS UI screenshots to `README.md`, documented `CLOCK & STATUS` telemetry fields in `docs/USER_GUIDE.md`, and added `docs/BENCHMARKS.md` with full MacBook Pro `A1708` (`i5-6360U`, `ASIX AX88179B`) and Windows test node specifications.

### Changed
- **Version & Brand Assets:**
  - Bumped version metadata across CMake, core, Windows Control Panel/Installer (`NetAudioVS v0.4.1 Setup (x64)` & versioned `NetAudioVS-v0.4.1-Win64-Setup.exe`), and macOS bundles/installer (`NetAudioVS-v0.4.1-macOS.pkg`) to `0.4.1`.
  - Preserved the existing `.ico`/`.icns` app icon artwork while updating the SVG/PNG brand logos (`docs/assets/netaudiovs-logo-*.svg` / `.png`) to `NetAudioVS`.

### Fixed
- **PTPv2 Servo Tracking Error (`include/dvs/ptp_clock.hpp`, `src/core/ptp_clock.cpp`):**
  - Reported the actual PTPv2 servo tracking phase error in `PtpStatus::offset_ns` (`off=` in `CLOCK & STATUS`, `0ns` when `LEADER`) instead of the raw `PTP_epoch - steady_clock` base offset.
- **Windows Control Panel Header & Dropdown (`apps/windows/main.cpp`):**
  - Measured the full `NetAudioVS` title width with `wcslen` so the version label no longer overlaps the title, and increased the `Channels` combo dropdown height (`260 px` + `WS_VSCROLL`) so `64x64` is visible.
- **macOS `.pkg` Installer Relocation & System Volume Fix (`installer/macos/build_pkg.sh`):**
  - Switched to `productbuild` wrapping two non-relocatable (`BundleIsRelocatable = false`) component packages targeting `/Applications` and `/Library/Audio/Plug-Ins/HAL` so `Installer.app` always installs into `/Applications/NetAudioVS.app` without relocating or triggering macOS Signed System Volume errors.

## [0.4.0] - 2026-12-08

### Changed
- **Project Rebrand (`OpenDVS` -> `NetAudioVS`):**
  - Renamed the application, CLI daemon (`netaudiovs`), Control Panel (`NetAudioVSControl.exe` / `NetAudioVS.app`), ASIO driver (`NetAudioVS_ASIO.dll`), WDM WaveRT driver (`NetAudioVS_WaveRT.sys`), macOS CoreAudio HAL (`NetAudioVS.driver`), installer (`NetAudioVS-Setup.exe`), shared-memory bridge (`NetAudioVSShmV1`), documentation, and tests from `OpenDVS` to **NetAudioVS** while preserving all audio/network functionality.
  - Added MIT `LICENSE` with third-party SDK & trademark notices.
  - Bumped version metadata to `0.4.0`.

### Fixed
- **macOS App Bundle Build Script (`apps/macos/build_app.sh`):**
  - Created `NetAudioVS.app/Contents/MacOS` and `Contents/Resources` before invoking `swiftc` so universal binary compilation succeeds on fresh clones where empty bundle directories are not tracked by Git.

## [0.3.12] - 2026-12-08

### Added
- **SDP Channel Labels in Routing Matrix (`apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - Displayed parsed SDP channel labels (`i=`) in the Routing Matrix hover status bar (`TX Ch 1 (Label)`) and in wide (`>= 54 px`) channel column headers on both Windows and macOS.
- **PTP Grandmaster ID Display (`src/cli/main.cpp`, `apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - Included the active PTPv2 Grandmaster Clock ID in `--control` `@SIG` telemetry and displayed it beside `LOCKED` / `LEADER` in the **CLOCK & STATUS** badge.

### Changed
- **Faster SAP Stale Stream Pruning (`src/core/sap_sdp.cpp`):**
  - Reduced the stale SAP stream expiry window from `90 s` to `30 s` (~3 missed 10 s announcements) so disconnected transmitters clear faster from the Routing Matrix.
  - Bumped version metadata to `0.3.12`.

## [0.3.11] - 2026-12-08

### Fixed
- **Windows `64x64` Meter Panel Reflow (`apps/windows/main.cpp`):**
  - Re-ran `layout()` on channel preset selection (`CBN_SELCHANGE`) so switching to/from `64x64` immediately resizes the **LEVEL METERS** column (`250 px <-> 300 px`) without requiring a manual window resize.
- **Manual Routing Preset Preservation (`apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - Stopped overwriting saved manual routing presets (`routing.txt` / `UserDefaults`) while **Auto-follow** is enabled, and restored the saved manual preset when stopping an `Auto-follow` session.
- **Windows ASIO Shared-Memory Session Tracking (`drivers/windows/asio/OpenDvsAsioDriver.cpp`):**
  - Tracked `shm_.session_id()` inside `OpenDvsAsioDriver` so `connect_shm()` / `start()` detects restarted daemon sessions cleanly.
  - Bumped version metadata to `0.3.11`.

## [0.3.10] - 2026-12-08

### Fixed
- **Windows Routing Matrix Toolbar Button Overlap (`apps/windows/main.cpp`):**
  - Replaced the three child `BS_OWNERDRAW` toolbar buttons (`Auto-follow: ON`, `1:1 All`, `Clear All`) with double-buffered canvas-painted buttons (`draw_toolbar_pill` + `matrix_toolbar_rects`) and `WM_LBUTTONDOWN` hit-testing, eliminating Win32 child-button overlap and clipping on resize.
  - Bumped version metadata to `0.3.10`.

## [0.3.9] - 2026-12-08

### Changed
- **Default Device Name Cleanup (`include/dvs/types.hpp`, `apps/macos/main.swift`, `apps/windows/main.cpp`, `docs/PROTOCOL_AES67.md`):**
  - Replaced all `OpenDVS-Church` default device-name references, UI placeholders, and SDP examples with `OpenDVS`, and added automatic migration from legacy saved configs (`UserDefaults` on macOS and `.ini` on Windows) so existing installations switch to `OpenDVS` cleanly.
  - Bumped version metadata to `0.3.9`.

## [0.3.8] - 2026-12-08

### Fixed
- **Live Status Line Wrapping (`apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - Enabled 2-line wrapping and expanded the **CLOCK & STATUS** telemetry box height (`18 px -> 34 px` on Windows, `lineLimit(3)` on macOS) so long status lines (`tx=... rx=... lost=... shm_under=... tx_clip=... rx_clip=... ptp=... off=...`) are no longer clipped in the 440 px center column.
  - Bumped version metadata to `0.3.8`.

## [0.3.7] - 2026-12-08

### Changed
- **Unified Single-Window 3-Pane UI (`apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - Embedded the **Routing Matrix (`TX × RX`)** permanently on the **left** side of the main window (removing the separate popup window and header button).
  - Kept the Control Panel cards (`DEVICE`, `NETWORK`, `AUDIO`, `TEST SIGNAL`, `FLOWS`, `CLOCK & STATUS`) in the **center** column.
  - Moved **LEVEL METERS** to the **right** column as paired horizontal `TX` / `RX` dBFS bars per channel (`1..N`, auto-splitting into 2 columns at `64x64` so all channels remain visible without scrolling).
  - Replaced the Windows multiline `logEdit` textbox (which stalled once its 64 KB buffer filled) with a single-line live status update inside **CLOCK & STATUS**, matching macOS.
  - Bumped version metadata to `0.3.7`.

## [0.3.6] - 2026-12-08

### Changed
- **Unified `TX × RX` Channel Preset Dropdown (`apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - Replaced separate `TX channels` and `RX channels` inputs in both Windows and macOS Control Panels with a single symmetric **Channels (`TX × RX`)** dropdown offering `2x2`, `4x4`, `8x8`, `16x16`, `32x32`, and `64x64` presets (automatically snapping existing saved configs to the matching preset).
  - Bumped version metadata to `0.3.6`.

## [0.3.5] - 2026-12-08

### Added
- **Per-Channel Live Level Meters (`src/core/aes67_engine.cpp`, `src/cli/main.cpp`, `apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - The engine now tracks per-channel peak levels for every active TX channel (audio sent to the network) and RX channel (audio received from the network) over 100 ms windows (`EngineStats::tx_peaks` / `rx_peaks`), encoded as `0` (silence), `1..254` (`-60..0 dBFS`) or `255` (clip) by `Aes67Engine::encode_meter_level()`.
  - `--control` mode now emits a `@MTR\t<tx_n>\t<rx_n>\t<tx_hex>\t<rx_hex>` line (and `@SIG`) at ~10 Hz.
  - Windows and macOS Control Panels gained a **LEVEL METERS** card with segmented green/yellow/red bars per TX and RX channel, and the Routing Matrix RX row LED was replaced by a live mini meter, so you can see right away whether audio actually enters or leaves each channel.

### Fixed
- **Silent Audio After Daemon Restart on macOS (`include/dvs/shm_bridge.hpp`, `src/core/shm_bridge.cpp`, `drivers/macos_hal/OpenDVSPlugIn.cpp`):**
  - Restarting the OpenDVS daemon (Stop/Start, or app relaunch) while an app kept the CoreAudio device running left the HAL plug-in mapped to the old, unlinked shared-memory segment, so TX and RX were both silent until CoreAudio fully restarted IO. Each segment now carries a unique `session_id`; the HAL watcher detects a new session and requests a device configuration change to re-attach (also resetting RX priming).
  - Bumped version metadata to `0.3.5`.

## [0.3.4] - 2026-12-08

### Fixed
- **macOS CoreAudio HAL RX Priming Cushion & Premature Underrun Wipe (`drivers/macos_hal/OpenDVSPlugIn.cpp`):**
  - Updated `ReadInput` priming threshold to `min(4800, safeFrames + max(safeFrames / 2, 528))` frames (preserving `576` frames for `48`-frame buffers while guaranteeing at least `528` frames / `11 ms` headroom after `512`/`1024`-frame CoreAudio reads instead of hovering `64` frames above underrun).
  - Changed the underrun reset guard from `buffered < safeFrames` to `buffered == 0` so minor CoreAudio callback wakeup jitter reads available buffered samples smoothly instead of zeroing out an entire `512`–`1024`-frame callback (`10–21 ms` dropout).
- **Adaptive TX Shared-Memory Burst Priming (`include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp`):**
  - Tracked `prev_tx_shm_avail_` and peak write burst size `tx_shm_burst_frames_` (up to `50 ms`) inside `Aes67Engine::tx_tick()`, dynamically raising `shm_prime_frames` to `max(base_prime, tx_shm_burst_frames_ + 4 * frames)` and resetting `tx_shm_primed_` cleanly only on full drain (`shm_avail == 0`), eliminating recurring `12 ms` dropouts when Chrome/`AUHAL` or DAWs negotiate `512`–`2048`-frame CoreAudio callbacks.
  - Bumped version metadata to `0.3.4`.

## [0.3.3] - 2026-12-08

### Fixed
- **Stale `--rx-patch` Channel Width Mismatch (`src/core/aes67_engine.cpp`, `apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - Reconciled active `RxRouteState` channel count, bit depth, sample rate, and `rx_patches_` metadata whenever live SAP/SDP announcements arrive (even with `Auto-follow` disabled), and updated `rx_loop()` to lock/refresh `channel_count` & `bit_depth` safely instead of caching the startup width for the life of the thread. Prevents `4x` sample decimation and `JitterBuffer` `36`-frame silence gaps when a sender switches from `8 ch` to `2 ch` while an older preset specifies `8 ch`.
  - Stopped passing cached `routing.txt` / `UserDefaults` `--rx-patch` entries at startup when **`Auto-follow`** is enabled so auto-follow always binds to the transmitter's current live SAP channel layout cleanly.
  - Bumped version metadata to `0.3.3`.

## [0.3.1] - 2026-12-08

### Fixed
- **Routing Matrix Header & Toolbar Readability (`apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - Enforced a minimum `216 px` width per TX flow group (expanding narrow `1`–`4 ch` flows cleanly while keeping `8+ ch` flows compact at `30 px`/ch), increased the flow banner to `40 px` with 2-line wrap, widened the RX sidebar to `228 px`, shortened the toolbar counter label so it no longer truncates (`...`), and added a bottom hover detail bar displaying full stream/channel/multicast info.
  - Bumped version metadata to `0.3.1`.

## [0.3.0] - 2026-12-07

### Added
- **Dante-Controller-Style `TX × RX` Routing Matrix UI (`apps/windows/main.cpp`, `apps/macos/main.swift`):**
  - Added a dedicated resizable **Routing Matrix (`TX × RX`)** window to both the Windows (`Win32` double-buffered dark matrix) and macOS (`SwiftUI` `RoutingMatrixView`) Control Panels, displaying discovered SAP/SDP transmitters as columns grouped per flow and local OpenDVS RX channels (`1..64`) as rows with hover crosshairs, live RX signal LEDs, per-flow `[1:1]` buttons, **`1:1 All`**, **`Clear All`**, live **`Auto-follow`** toggle, and persistent preset storage (`%APPDATA%\OpenDVS\routing.txt` on Windows, `UserDefaults` JSON on macOS).
- **Per-Channel Crosspoint Engine & Live Control IPC (`include/dvs/types.hpp`, `include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp`, `src/cli/main.cpp`):**
  - Added `RxPatchEntry`, live `set_rx_patch()` / `clear_rx_patch()` / `clear_all_rx_patches()`, single-socket flow sharing per multicast stream with arbitrary `src_channel -> local_rx_channel` crosspoint & fan-out mapping, raised `kMaxFlows` to `64`, implemented `RxRouteConfig::stream_channel_offset`, and added `tx_signal_mask` / `rx_signal_mask` signal telemetry.
  - Added `opendvs run --control` (`stdin` commands `PATCH`, `UNPATCH`, `CLEAR_PATCHES`, `RX_FOLLOW`, `TONE`, `QUIT` and `@STREAM` / `@PATCH` / `@SIG` snapshots) and `--rx-patch` CLI options.
- **Dynamic CoreAudio Channel Notification (`drivers/macos_hal/OpenDVSPlugIn.cpp`, `tests/test_hal_plugin.cpp`):**
  - Stored `AudioServerPlugInHostRef` in `InitializeImpl` and added a non-blocking SHM channel watcher that triggers `PropertiesChanged` when daemon TX/RX channel counts change (`2`, `4`, `8`, `16`, `32`, `64`) without restarting `coreaudiod`.
- **Matrix Unit Tests (`tests/test_aes67.cpp`):** Added `test_rx_routing_matrix_patches` covering crosspoint assignment, flow sharing, fan-out, pruning, and `64`-channel routing.

### Changed
- Bumped shared version strings and bundle metadata (`kVersionString`, `CMakeLists.txt`, `Info.plist`, Windows installer `DisplayVersion`) to `0.3.0`.

## [0.2.4] - 2026-12-07

### Fixed
- **WASAPI Shared-Mode Quantum Alignment (`src/core/wasapi_bridge.cpp`):**
  - Queried `IAudioClient::GetDevicePeriod(&defPeriod, &minPeriod)` (e.g. `10 ms` = `480` frames/quantum on Realtek Audio) and sized `dur` (`>= 4 * defPeriod`), `lowWater` (`periodFrames + 96`), and `calc_rx_prime_frames()` (`>= 15 ms` / `716+` frames). Previously `lowWater` (`432` frames) and `rxPrimeFrames` (`192` frames) sat below a single `480`-frame Realtek Audio Engine period, causing `padding` to stay trapped `< lowWater` and repeatedly starve/zero-stuff at `~100 Hz`.
- **Version Metadata:** Bumped shared `kVersionString`, CMake, Windows UI/installer, CLI, and macOS `Info.plist`/SwiftUI fallback to `0.2.4`.

## [0.2.3] - 2026-12-07

### Added
- **App Version Display & CLI Flag:**
  - Defined shared `dvs::kVersionString` (`"0.2.3"`) in `include/dvs/types.hpp` and updated `CMakeLists.txt` (`VERSION 0.2.3`), `apps/macos/OpenDVS.app/Contents/Info.plist`, `drivers/macos_hal/Info.plist`, and `installer/windows/installer_ui.cpp` (`DisplayVersion`).
  - Displayed `v0.2.3` in both the Windows (`apps/windows/main.cpp`) and macOS (`apps/macos/main.swift`) Control Panel headers and window titles, plus `opendvs --version` / startup banner (`src/cli/main.cpp`).
- **De-Click & SHM Buffer Tests (`tests/test_aes67.cpp`):** Added `test_jitter_buffer_declick_ramp` and `test_shm_buffered_counts`.

### Fixed
- **ShmBridge TX Priming & macOS HAL RX Priming (`include/dvs/shm_bridge.hpp`, `src/core/shm_bridge.cpp`, `include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp`, `drivers/macos_hal/OpenDVSPlugIn.cpp`):**
  - Added `ShmBridge::tx_buffered_frames()` / `rx_buffered_frames()` and gated `Aes67Engine::tx_tick()` with a `12 ms` (`576`-frame) SHM TX prime cushion so `512`-frame CoreAudio / ASIO callbacks (`10.67 ms`) do not cause periodic `16`-sample zero cutouts before the next callback lands.
  - Added matching `rxPrimed` gating in `OpenDVSPlugIn.cpp` (`DoIOOperationImpl` input) so macOS HAL input waits for a full CoreAudio frame quantum before reading `shm_.rx_ring`, and updated `tests/test_hal_plugin.cpp` to verify both unprimed silence and `576`-frame primed RX output.
  - Set `QOS_CLASS_USER_INTERACTIVE` on macOS `Aes67Engine::io_loop()` and widened the `late_ticks` phase-reset tolerance from `2 ms` to `15 ms` to avoid dropping TX ticks on short OS wakeup jitter.
- **JitterBuffer De-Click Ramp & WASAPI Watermark Alignment (`include/dvs/rtp_audio.hpp`, `src/core/rtp_audio.cpp`, `src/core/wasapi_bridge.cpp`):**
  - Updated `JitterBuffer::pull_frames()` to linearly ramp out partial underrun tails and apply a `32`-frame fade-in after underrun recovery instead of cutting straight to `0.0f` for an entire target latency window.
  - Aligned `WasapiBridge::Impl::output_loop()` (`dur >= 15 * 20000`, `lowWater > rxPrimeFrames`) so WASAPI always retains buffered audio during a `rx_ring` re-prime, added `32`-frame fade-in after `reset_prime()`, and clamped `Float32` WASAPI render output to `[-1.0f, 1.0f]`.

## [0.2.2] - 2026-12-07

### Added
- **App Icons & GitHub Brand Assets:**
  - Generated cropped and properly proportioned multi-resolution icons: `apps/windows/OpenDVS.ico` & `installer/windows/OpenDVS.ico` (`16`–`256 px`), `apps/macos/OpenDVS.app/Contents/Resources/OpenDVS.icns` (`16`–`1024 px`, Apple HIG sizing), raster assets (`docs/assets/opendvs-icon.png`, `opendvs-logo-dark.png`, `opendvs-logo-light.png`), and adaptive vector SVG logos (`docs/assets/opendvs-icon.svg`, `opendvs-logo-dark.svg`, `opendvs-logo-light.svg`).
  - Integrated icon resources into Windows EXEs and SFX installer (`apps/windows/OpenDVS.rc`, `installer/windows/OpenDVS_ui.rc`, `installer/windows/setup_sfx.rc`, `installer/windows/build_installer.cmd`, `CMakeLists.txt`, `apps/windows/main.cpp`, `installer/windows/installer_ui.cpp`) and macOS app bundle (`apps/macos/OpenDVS.app/Contents/Info.plist`, `apps/macos/main.swift`, `apps/macos/build_app.sh`).
- **Clip Telemetry & Multi-Channel Stress Coverage:**
  - Added `tx_clips` / `rx_clips` counters to `EngineStats` (`include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp`) and printed `tx_clip=` / `rx_clip=` in `opendvs run` telemetry (`src/cli/main.cpp`).
  - Added `test_multichannel_zero_alloc_scaling` (`8x8`, `16x16`, `32x32`, `64x64` zero-reallocation `pack_packet_into` roundtrip) in `tests/test_aes67.cpp` and `OpenDVS` endpoint feedback-guard checks in `tests/test_wasapi_bridge.cpp`.

### Changed
- **Documentation Translation & Hardware Reference (`README.md`, `CHANGELOG.md`, `docs/*.md`):**
  - Translated all Markdown documentation to English, added `<picture>` light/dark header logo rendering in `README.md`, and updated Klark Teknik DN32-DANTE module references from `Audinate Brooklyn II` to `Audinate Brooklyn III`.
- **Zero-Allocation 64×64 Engine Path (`include/dvs/rtp_audio.hpp`, `src/core/rtp_audio.cpp`, `src/core/aes67_engine.cpp`):**
  - Added `RtpCodec::pack_packet_into()` reusing pre-allocated per-flow `TxFlowState::packet` buffers, pre-reserved `rx_loop()` decode buffers, and batched `stats_mutex_` updates once per 1 ms TX tick.

### Fixed
- **WASAPI Playback Zero-Stuffing Crackling (`src/core/wasapi_bridge.cpp`):** Added `rx_ring` pre-buffer priming (`max(sample_rate / 100, latency_ms)`), `FloatRing::pull_available()`, and `FloatRing::reset_prime()` so `Impl::output_loop()` pulls only contiguous buffered frames without mid-stream re-prime stalls or stuffing partial zero-filled silence into the playback device (`AUDCLNT_BUFFERFLAGS_SILENT` only when below `lowWater`).
- **WASAPI RX↔TX Feedback Guards (`include/dvs/wasapi_bridge.hpp`, `src/core/wasapi_bridge.cpp`, `src/core/aes67_engine.cpp`):** Automatically disabled `WASAPI Out` when pointing to `OpenDVS` playback (including via `Default Playback Device`) and disabled `WASAPI In` non-loopback capture when pointing to `Line (OpenDVS)`.
- **Windows Control Panel UI (`apps/windows/main.cpp`, `CMakeLists.txt`):** Enabled `/utf-8` on MSVC targets, escaped `\u00B7` separators, added `SS_NOPREFIX` / `DT_NOPREFIX` so `&` in section headers does not turn into underscores, replaced classic white-button `ComboBox` controls with dark rounded owner-drawn dropdowns (`dark_combo_proc`, `setup_modern_combo`, `draw_combo_item`), and wrapped borderless input/log boxes in rounded dark containers.

## [0.2.1] - 2026-12-07

### Fixed
- `drivers/windows/wdm_wavert/` (`common.hpp`, `adapter.cpp`, `wavert.cpp`, `OpenDVS_WaveRT.inf`): Replaced kernel timer `KeSetTimerEx` (~15.6 ms on Windows 10 2004+ / 11 causing 750 vs 512 frame clamping / periodic clicking) with 1 ms `ExAllocateTimer(..., EX_TIMER_HIGH_RESOLUTION)`, fixed `ProcessTick()` chunking so frames are not dropped, and added pre-buffer priming (`192` frames / 4 ms) and `Reset()` on `WdmAudioRing` TX/RX to eliminate zero-sample clicks.
- `drivers/windows/wdm_wavert/OpenDVS_WaveRT.inf` & `drivers/windows/wdm_wavert/wavert.cpp`: Registered the `KSCATEGORY_REALTIME` interface (`{EB115FFC-10C8-4964-831D-6DCB02E6F23F}`) and `OpenDVS.OEM.AddReg` (`PKEY_AudioEndpoint_Association`, `PKEY_AudioEndpoint_Supports_EventDriven_Mode`, `PKEY_AudioEngine_OEMFormat` 48 kHz 32-bit stereo PCM) so Windows Audio Engine builds `MixFormat`, endpoint volume controls, and the VU meter bar in Sound Control Panel (`mmsys.cpl`) without `AUDCLNT_E_UNSUPPORTED_FORMAT` (`0x88890008`).
- `drivers/windows/asio/OpenDvsAsioDriver.cpp` & `tests/test_asio_driver.cpp`: Fixed ASIO `timer_loop()` to use `timeBeginPeriod(1)`, `THREAD_PRIORITY_TIME_CRITICAL`, and `CreateWaitableTimerExW` (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`) to prevent jitter on small DAW buffer sizes; fixed `ShmBridge` re-attach when the daemon restarts or changes channel count; and hardened `start()` / `disposeBuffers()` lifecycle and `createBuffers()` validation.
- `include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp`, & `tests/test_aes67.cpp`: Fixed TX RTP timestamp calculation (`Aes67Engine::next_tx_timestamp`) to increment accurately by `+frames` (48 samples) per packet and used `CreateWaitableTimerExW` (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`) in Windows `io_loop()` — eliminating recurring ~48-sample zero gaps and packet drops in the receiver `JitterBuffer` caused by Windows scheduler wakeup jitter.
- `src/core/wasapi_bridge.cpp`: Added pre-buffer priming (`10 ms + 1` samples) on `FloatRing` TX so `tx_ring` does not hit empty on every 10 ms WASAPI shared-mode quantum boundary.
- `drivers/macos_hal/OpenDVSPlugIn.cpp`: Stored the last CoreAudio-negotiated channel count (`negotiatedInCh`/`negotiatedOutCh`), re-attached `ShmBridge` in `StartIO`, remapped frames across channels when the daemon SHM channel count differs from CoreAudio's cached format (preventing stride corruption and noise/clipping when using `2x2` over a cached `16ch` stream), and zero-filled the full buffer when SHM is inactive.
- `include/dvs/wasapi_bridge.hpp`, `src/core/wasapi_bridge.cpp`, & `src/core/aes67_engine.cpp`: Prevented `+6 dB` double-capture (clipping) when `WASAPI In Loopback` captures the `OpenDVS Virtual Audio` device alongside `WDM WaveRT`, and automatically disabled `WASAPI Out` with a diagnostic message when its endpoint matches `WASAPI In Loopback` (preventing an RX→TX positive feedback loop).
- Moved `#include "dvs/wdm_ioctl.hpp"` and Q31 helpers in `src/core/wdm_bridge.cpp` inside `#ifdef _WIN32` so macOS builds do not fail looking for `<windows.h>`.
- Wrapped `WasapiBridge::Impl* impl_` in `include/dvs/wasapi_bridge.hpp` and `src/core/wasapi_bridge.cpp` with `#ifdef _WIN32` to eliminate the `-Wunused-private-field` compiler warning on macOS.

## [0.2.0] - 2026-12-07

### Added
- **Windows ASIO Driver (`OpenDVS_ASIO.dll`):**
  - `drivers/windows/asio/OpenDvsAsioDriver.cpp`, `OpenDVSAsio.def`, `register_asio.cmd`, `unregister_asio.cmd`, and `drivers/windows/CMakeLists.txt`: 64-bit in-process COM ASIO driver bridging Windows DAWs to `ShmBridge` (`OpenDVSShmV1`), supporting multi-channel `Int32LSB` up to 64 TX/RX channels.
- **Windows WDM WaveRT Virtual Audio Driver (`OpenDVS_WaveRT.sys`):**
  - `include/dvs/wdm_ioctl.hpp`, `include/dvs/wdm_bridge.hpp`, `src/core/wdm_bridge.cpp`: Q31 IOCTL contract (`\\.\OpenDVSWaveRT`, `IOCTL_OPENDVS_GET_STATUS`, `IOCTL_OPENDVS_EXCHANGE_AUDIO`) and user-space `WdmBridge` integrated into `Aes67Engine`.
  - `drivers/windows/wdm_wavert/` (`adapter.cpp`, `topology.cpp`, `wavert.cpp`, `common.hpp`, `OpenDVS_WaveRT.inf`, `OpenDVS_WaveRT.vcxproj`, `build_wdm.cmd`, `sign_and_install_wdm.cmd`): PortCls WaveRT miniport driver for Windows 10/11 (`Speakers` playback & `Line` capture at 48 kHz 16-bit / 32-bit PCM).
- **Windows WASAPI Bridge (Shared Mode & Loopback):**
  - `include/dvs/wasapi_bridge.hpp` & `src/core/wasapi_bridge.cpp`: `WasapiBridge` for enumerating Windows WASAPI endpoints (`IMMDeviceEnumerator`), microphone/line-in capture (`IAudioCaptureClient`), desktop playback loopback (`AUDCLNT_STREAMFLAGS_LOOPBACK`), and playback (`IAudioRenderClient`) with automatic format/rate conversion (`AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM`).
- **CLI & PTPv2 Leader Fallback (`--ptp-leader`):**
  - `src/cli/main.cpp`: Added `opendvs wasapi-list` subcommand and `opendvs run` options: `--ptp-leader` (enables `ptp_leader_fallback` so OpenDVS becomes PTPv2 Grandmaster if no Dante clock is present on the LAN), `--wasapi-in <dev>`, `--wasapi-loopback [dev]`, and `--wasapi-out <dev>`.
- **Windows & macOS Control Panel Feature Parity:**
  - `apps/windows/main.cpp` (`OpenDVSControl.exe`): Win32 dark-mode UI matching the macOS app design (`#1A1C1F` / `#2E3033` card layout, `RUNNING`/`STOPPED` header bar, custom rounded toggle switches, PTP `LOCKED`/`LEADER`/`FREE` badge, NIC selector + Refresh, **Device name** (`--name`), TX/RX, latency, **Tone ch**, `--rx-follow`, **PTP Leader fallback** (`--ptp-leader`), **WASAPI In (TX)** / **WASAPI Out (RX)** dropdowns, plus auto-save & restore of settings and window position in `%APPDATA%\OpenDVS\config.ini`).
  - `apps/macos/main.swift` & `apps/macos/build_app.sh` (`OpenDVS.app`): Added **PTP Leader fallback** (`--ptp-leader`) toggle, **Tone channel** (`--tone-ch`) control, PTP status badge (`LOCKED` / `LEADER` / `free`), `RX skip:` diagnostics display, `Device name` input, auto-save & restore of settings (`UserDefaults` + `frameAutosaveName`), and Universal Binary build (`x86_64;arm64`).
- **Windows Automated Installer (`dist/OpenDVS-Setup.exe`):**
  - `installer/windows/` (`build_installer.cmd`, `wdm_setup.cpp`, `installer_ui.cpp`, `setup_sfx.cpp`, `setup_sfx.rc`, `requireAdmin.manifest`, `install_wdm.cmd`, `uninstall.cmd`): Build system & UAC-elevated self-extracting installer that installs `OpenDVS_ASIO.dll` (`regsvr32`), `OpenDVS_WaveRT.sys` (`pnputil` + SetupAPI root node), local Test Signing certificate, `opendvs.exe`, and `OpenDVSControl.exe` into `C:\Program Files\OpenDVS` along with a Start Menu shortcut.
- **Unit & Contract Tests:**
  - `tests/test_aes67.cpp` (added `test_ptp_leader_fallback` + custom SDP device name tests).
  - `tests/test_asio_driver.cpp`, `tests/test_wdm_contract.cpp`, and `tests/test_wasapi_bridge.cpp`.

### Changed
- `include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp`, `src/cli/main.cpp`, `src/core/rtp_audio.cpp`, & `tests/test_aes67.cpp`:
  - Used per-host default TX multicast prefix (`Aes67Engine::default_tx_multicast_prefix` -> `239.69.<host-octet>.1, .2, ...`) so Windows and macOS OpenDVS sessions do not collide on `239.69.10.1:5004`.
  - Disabled TX multicast loopback (`set_multicast_loop(false)`), filtered local TX SSRC packets in `rx_loop()`, locked `RxRouteState` to the active SSRC per route, and fixed `track_rx_sequence()` and `JitterBuffer::push_packet()` so out-of-order / duplicate / jumped packets do not trigger `uint16_t` wraparound (~35 million/sec) on the `lost=` counter.
  - Fixed PTP status detection order in CLI `cmd_run` so `LEADER` mode displays as `ptp=LEADER` instead of `LOCKED`.
- `CMakeLists.txt`: Added `OPENDVS_STATIC_RUNTIME` (`/MT` by default for portable Windows distribution without `VCRUNTIME140.dll` dependency), targets `OpenDVSControl`, `opendvs_wdm_setup`, `opendvs_setup_ui`, linking `ole32 avrt uuid` on MSVC, and registering `test_wdm_contract` and `test_wasapi_bridge`.
- `include/dvs/shm_bridge.hpp` & `src/core/shm_bridge.cpp`: Added `Global\` namespace option (`bool global = false`) for cross-session shared-memory access on Windows.
- `include/dvs/types.hpp`, `include/dvs/aes67_engine.hpp`, & `src/core/aes67_engine.cpp`: Integrated `WdmBridge` and `WasapiBridge` in parallel alongside `ShmBridge` (ASIO) in the `tx_tick` and `rx_tick` loops.
- `.gitignore` & `build_windows.cmd`: Added ignores for Windows build outputs (`build-win-msvc/`, `dist/`, `drivers/windows/wdm_wavert/out/`, `*.zip`, `*.res`, `*.aps`) and automated MSVC build script.

### Fixed
- Removed `[SignatureAttributes]` / `DRMLevel=1300` block from `drivers/windows/wdm_wavert/OpenDVS_WaveRT.inf` and adjusted discrete 16-bit/32-bit 48 kHz `KSDATARANGE_AUDIO` and `DataRangeIntersection` in `wavert.cpp` for test-signed drivers.

## [0.1.1] - 2026-12-06

### Added
- **macOS Universal Binary (`x86_64;arm64`):**
  - `CMakeLists.txt` now sets `CMAKE_OSX_ARCHITECTURES="x86_64;arm64"` by default on macOS so the HAL plug-in (`OpenDVS.driver`) includes the `arm64` slice required by `coreaudiod`'s driver-service process on Apple Silicon as well as the `x86_64` slice for Intel Macs.
  - `apps/macos/build_app.sh` automatically detects architectures from the `opendvs` binary via `lipo -archs`, compiles SwiftUI slices for each architecture, and merges them using `lipo -create`.
- **Device Name Configuration in SwiftUI App:**
  - `apps/macos/main.swift` adds a `Device name` input (default `"OpenDVS-Church"`) in the Device section passed via `--name` when launching `opendvs run`, allowing the sender name in Dante Controller to be customized directly from the UI.
- **Test Coverage:**
  - `tests/test_aes67.cpp` adds custom session/device name roundtrip tests (`"My Studio DVS"`) for `SapSdpManager::build_sdp` and `parse_sdp`.
- **RX auto-follow diagnostics:** `Aes67Engine::rx_follow_notes()` and CLI `RX skip:` now report why a SAP flow cannot be subscribed (channel count, sample rate, RX capacity, or multicast join failure).

### Changed
- Updated `README.md` to document Universal Binary builds (`x86_64` + `arm64`), why the `arm64` slice is required on Apple Silicon, and simplified `install_macos_driver.sh` / `build_app.sh` instructions.
- UI device name is passed to `opendvs run --name`; custom sender name verified appearing in SAP/SDP announcements via `opendvs discover`.

## [0.1.0] - 2026-12-06

### Added
- **Core AES67 Engine (`opendvs_core`, C++17 / CMake):**
  - `net_socket`: UDP multicast abstraction, DSCP QoS (`EF 46`), and network interface enumeration (macOS/POSIX & Windows Winsock2).
  - `ptp_clock`: IEEE 1588-2008 PTPv2 synchronization (Domain `0`) supporting one-step & two-step (`Sync` + `Follow_Up`), PI servo filter, PTP → RTP timestamp conversion, and optional leader fallback.
  - `sap_sdp`: SAP announcer & listener (`239.255.255.255:9875`) and AES67 SDP parser/builder (`L24`/`L16`, `a=ts-refclk`, channel labels) compatible with Dante Controller (appears as a blue AES67 transmitter).
  - `rtp_audio`: L16/L24/L32 RTP codec and RTP-timestamp-based `JitterBuffer` with selectable `4 ms`, `6 ms`, or `10 ms` target latency.
  - `shm_bridge`: Cross-process lock-free ring buffer (`shm_open` + `fchmod 0666` on POSIX/macOS for `coreaudiod` sandbox compatibility, and `CreateFileMappingA`/`MapViewOfFile` on Windows).
  - `aes67_engine`: `1 ms` pacing threads (including `timeBeginPeriod(1)` on Windows), automatic TX splitting into max 8-channel flows for Audinate Brooklyn III compatibility (`plan_tx_flows`), `--rx-follow` mode, and 1 kHz test tone generator.
- **CLI Daemon (`opendvs`):**
  - `interfaces`, `discover`, and `run` subcommands (`--iface`, `--tx`, `--rx`, `--latency`, `--rate`, `--name`, `--tone`, `--tx-flow`, `--rx-route`, `--rx-follow`, `--seconds`).
- **macOS CoreAudio HAL Driver (`OpenDVS.driver`, macOS ≥ 12):**
  - `drivers/macos_hal/OpenDVSPlugIn.cpp`, `Info.plist`, `install_macos_driver.sh`, and `verify_macos_driver.sh`.
- **macOS SwiftUI Control App (`OpenDVS.app`):**
  - `apps/macos/main.swift`, `build_app.sh`, and `OpenDVS.app/Contents/Info.plist`.
- **Unit & Integration Tests:**
  - `tests/test_aes67.cpp` (PTPv2, SAP/SDP, RTP L16/L24, `JitterBuffer`, `ShmBridge`, `plan_tx_flows`).
  - `tests/test_hal_plugin.cpp` (in-process `AudioServerPlugIn` tests including TX/RX audio paths over `ShmBridge`).
- **Documentation & Git Setup:**
  - `README.md`, `docs/ARCHITECTURE.md`, `docs/PROTOCOL_AES67.md`, `docs/MIDAS_M32_SETUP.md`, `docs/PLATFORM_MACOS.md`, `docs/PLATFORM_WINDOWS.md`, `docs/DEVELOPMENT_PLAN.md`, and `.gitignore`.

### Fixed
- Fixed `QueryInterfaceImpl` in `drivers/macos_hal/OpenDVSPlugIn.cpp` to return a double pointer `AudioServerPlugInDriverRef` (`&gInterface`) instead of `&gDriverInterface`, which previously caused a `SIGSEGV` crash at `0x20` in `Core-Audio-Driver-Service` during `Initialize`.
- Added CoreAudio properties `kAudioPlugInPropertyDeviceList`, `kAudioPlugInPropertyTranslateUIDToDevice`, `kAudioDevicePropertyIsHidden`, `kAudioDevicePropertyPreferredChannelsForStereo`, and `kAudioObjectPropertyControlList`, plus `thread_local` on `string_desc` in `OpenDVSPlugIn.cpp`.
- Updated `tests/test_hal_plugin.cpp` to verify that `QueryInterface` returns `ref` and calls `Initialize` through that pointer.
- Separated `win_handle_` (`_WIN32`) and `fd_` (POSIX) fields in `include/dvs/shm_bridge.hpp` to eliminate the `-Wunused-private-field` warning when building on macOS.

### Known Gaps / Planned
- Windows 10 drivers (`drivers/windows/asio/` and `drivers/windows/wdm_wavert/`) were not yet created and were only documented in `docs/PLATFORM_WINDOWS.md`.
- Linux adaptation (`AF_PACKET` in `net_socket.cpp` and JACK/PipeWire bridge) has not been created yet.
- Live field testing with Midas M32 Live + Klark Teknik DN32-DANTE hardware has not yet been performed.
