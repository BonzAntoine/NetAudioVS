# Changelog

Semua perubahan penting pada proyek **OpenDVS** dicatat di dokumen ini.

## [0.2.1] - 2026-12-07

### Fixed
- `drivers/windows/wdm_wavert/` (`common.hpp`, `adapter.cpp`, `wavert.cpp`, `OpenDVS_WaveRT.inf`): Mengganti kernel timer `KeSetTimerEx` (~15.6 ms pada Windows 10 2004+ / 11 yang menyebabkan 750 vs 512 frame clamp / *periodic clicking*) ke `ExAllocateTimer(..., EX_TIMER_HIGH_RESOLUTION)` 1 ms, memperbaiki chunking `ProcessTick()` agar tidak membuang frame, serta menambahkan *pre-buffer priming* (`192` frame / 4 ms) dan `Reset()` pada `WdmAudioRing` TX/RX untuk menghilangkan klik nol-sampel.
- `drivers/windows/wdm_wavert/OpenDVS_WaveRT.inf` & `drivers/windows/wdm_wavert/wavert.cpp`: Mendaftarkan interface kategori `KSCATEGORY_REALTIME` (`{EB115FFC-10C8-4964-831D-6DCB02E6F23F}`) serta `OpenDVS.OEM.AddReg` (`PKEY_AudioEndpoint_Association`, `PKEY_AudioEndpoint_Supports_EventDriven_Mode`, `PKEY_AudioEngine_OEMFormat` 48 kHz 32-bit stereo PCM) agar Windows Audio Engine membentuk `MixFormat`, volume endpoint, dan VU meter bar di Sound Control Panel (`mmsys.cpl`) tanpa error `AUDCLNT_E_UNSUPPORTED_FORMAT` (`0x88890008`).
- `drivers/windows/asio/OpenDvsAsioDriver.cpp` & `tests/test_asio_driver.cpp`: Memperbaiki `timer_loop()` ASIO agar memakai `timeBeginPeriod(1)`, `THREAD_PRIORITY_TIME_CRITICAL`, dan `CreateWaitableTimerExW` (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`) untuk mencegah jitter pada buffer kecil DAW; memperbaiki re-attach `ShmBridge` saat daemon restart/ubah channel; serta mengamankan lifecycle `start()` / `disposeBuffers()` / validasi `createBuffers()`.
- `include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp`, & `tests/test_aes67.cpp`: Memperbaiki perhitungan timestamp RTP TX (`Aes67Engine::next_tx_timestamp`) agar naik presisi sebesar `+frames` (48 sampel) per paket serta memakai `CreateWaitableTimerExW` (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`) di `io_loop()` Windows — menghilangkan jeda ~48 sampel nol berulang dan packet drop pada `JitterBuffer` penerima akibat *scheduler wakeup jitter* Windows.
- `src/core/wasapi_bridge.cpp`: Menambahkan *pre-buffer priming* (`10 ms + 1` sampel) pada `FloatRing` TX agar `tx_ring` tidak menyentuh kosong setiap batas kuantum 10 ms WASAPI shared mode.
- `drivers/macos_hal/OpenDVSPlugIn.cpp`: Menyimpan channel count terakhir yang dinegosiasikan CoreAudio (`negotiatedInCh`/`negotiatedOutCh`), melakukan re-attach `ShmBridge` saat `StartIO`, melakukan remapping frame antar-channel bila jumlah channel SHM daemon berbeda dari format CoreAudio yang di-cache (mencegah *stride corruption* dan noise/clipping saat memakai `2x2` di atas cache `16ch`), serta men-zero-fill buffer penuh ketika SHM belum aktif.
- `include/dvs/wasapi_bridge.hpp`, `src/core/wasapi_bridge.cpp`, & `src/core/aes67_engine.cpp`: Mencegah *double-capture* `+6 dB` (clipping) ketika `WASAPI In Loopback` menangkap perangkat `OpenDVS Virtual Audio` bersamaan dengan `WDM WaveRT`, serta menonaktifkan `WASAPI Out` otomatis dengan pesan diagnostik bila endpoint-nya sama persis dengan `WASAPI In Loopback` (mencegah positive feedback loop RX→TX).
- Memindahkan `#include "dvs/wdm_ioctl.hpp"` dan helper Q31 di `src/core/wdm_bridge.cpp` ke dalam `#ifdef _WIN32` agar build macOS tidak gagal mencari `<windows.h>`.
- Membungkus `WasapiBridge::Impl* impl_` di `include/dvs/wasapi_bridge.hpp` dan `src/core/wasapi_bridge.cpp` dengan `#ifdef _WIN32` untuk menghilangkan compiler warning `-Wunused-private-field` di macOS.

## [0.2.0] - 2026-12-07

### Added
- **Windows ASIO Driver (`OpenDVS_ASIO.dll`):**
  - `drivers/windows/asio/OpenDvsAsioDriver.cpp`, `OpenDVSAsio.def`, `register_asio.cmd`, `unregister_asio.cmd`, dan `drivers/windows/CMakeLists.txt`: Driver ASIO 64-bit in-process COM yang menjembatani DAW Windows ke `ShmBridge` (`OpenDVSShmV1`), mendukung multi-channel `Int32LSB` hingga 64 channel TX/RX.
- **Windows WDM WaveRT Virtual Audio Driver (`OpenDVS_WaveRT.sys`):**
  - `include/dvs/wdm_ioctl.hpp`, `include/dvs/wdm_bridge.hpp`, `src/core/wdm_bridge.cpp`: Kontrak IOCTL Q31 (`\\.\OpenDVSWaveRT`, `IOCTL_OPENDVS_GET_STATUS`, `IOCTL_OPENDVS_EXCHANGE_AUDIO`) dan `WdmBridge` user-space yang terintegrasi ke `Aes67Engine`.
  - `drivers/windows/wdm_wavert/` (`adapter.cpp`, `topology.cpp`, `wavert.cpp`, `common.hpp`, `OpenDVS_WaveRT.inf`, `OpenDVS_WaveRT.vcxproj`, `build_wdm.cmd`, `sign_and_install_wdm.cmd`): PortCls WaveRT miniport driver untuk Windows 10/11 (`Speakers` playback & `Line` capture 48 kHz 16-bit / 32-bit PCM).
- **Windows WASAPI Bridge (Shared Mode & Loopback):**
  - `include/dvs/wasapi_bridge.hpp` & `src/core/wasapi_bridge.cpp`: `WasapiBridge` untuk enumerasi endpoint Windows WASAPI (`IMMDeviceEnumerator`), capture mikrofon/line-in (`IAudioCaptureClient`), desktop playback loopback (`AUDCLNT_STREAMFLAGS_LOOPBACK`), dan playback (`IAudioRenderClient`) dengan konversi format/rate otomatis (`AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM`).
- **CLI & PTPv2 Leader Fallback (`--ptp-leader`):**
  - `src/cli/main.cpp`: Subcommand `opendvs wasapi-list` serta opsi `opendvs run`: `--ptp-leader` (mengaktifkan `ptp_leader_fallback` agar OpenDVS menjadi PTPv2 Grandmaster jika belum ada clock Dante di LAN), `--wasapi-in <dev>`, `--wasapi-loopback [dev]`, dan `--wasapi-out <dev>`.
- **Control Panel Windows & macOS Feature Parity:**
  - `apps/windows/main.cpp` (`OpenDVSControl.exe`): UI Win32 dark mode yang menyamai desain aplikasi macOS (`#1A1C1F` / `#2E3033` card layout, header bar `RUNNING`/`STOPPED`, custom rounded toggle switch, badge PTP `LOCKED`/`LEADER`/`FREE`, pilihan NIC + Refresh, **Device name** (`--name`), TX/RX, latensi, **Tone ch**, `--rx-follow`, **PTP Leader fallback** (`--ptp-leader`), dropdown **WASAPI In (TX)** / **WASAPI Out (RX)**, serta auto-save & restore konfigurasi + posisi jendela di `%APPDATA%\OpenDVS\config.ini`).
  - `apps/macos/main.swift` & `apps/macos/build_app.sh` (`OpenDVS.app`): Menambahkan toggle **PTP Leader fallback** (`--ptp-leader`), kontrol **Tone channel** (`--tone-ch`), badge status PTP (`LOCKED` / `LEADER` / `free`), tampilan diagnostik `RX skip:`, input `Device name`, auto-save & restore konfigurasi (`UserDefaults` + `frameAutosaveName`), serta build Universal Binary (`x86_64;arm64`).
- **Windows Automated Installer (`dist/OpenDVS-Setup.exe`):**
  - `installer/windows/` (`build_installer.cmd`, `wdm_setup.cpp`, `installer_ui.cpp`, `setup_sfx.cpp`, `setup_sfx.rc`, `requireAdmin.manifest`, `install_wdm.cmd`, `uninstall.cmd`): Build system & self-extracting installer ber-UAC yang menginstal `OpenDVS_ASIO.dll` (`regsvr32`), `OpenDVS_WaveRT.sys` (`pnputil` + SetupAPI root node), sertifikat Test Signing lokal, `opendvs.exe`, dan `OpenDVSControl.exe` ke `C:\Program Files\OpenDVS` serta Start Menu shortcut.
- **Unit & Contract Tests:**
  - `tests/test_aes67.cpp` (menambahkan `test_ptp_leader_fallback` + uji SDP custom device name).
  - `tests/test_asio_driver.cpp`, `tests/test_wdm_contract.cpp`, dan `tests/test_wasapi_bridge.cpp`.

### Changed
- `include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp`, `src/cli/main.cpp`, `src/core/rtp_audio.cpp`, & `tests/test_aes67.cpp`:
  - Menggunakan prefix multicast TX default per-host (`Aes67Engine::default_tx_multicast_prefix` -> `239.69.<host-octet>.1, .2, ...`) agar sesi OpenDVS Windows dan macOS tidak bertabrakan pada alamat `239.69.10.1:5004`.
  - Menonaktifkan multicast loopback TX (`set_multicast_loop(false)`), memfilter paket SSRC TX lokal di `rx_loop()`, mengunci `RxRouteState` pada SSRC aktif per rute, serta memperbaiki `track_rx_sequence()` dan `JitterBuffer::push_packet()` agar paket out-of-order / duplikat / jump tidak memicu wraparound `uint16_t` (~35 juta/detik) pada counter `lost=`.
  - Memperbaiki urutan deteksi status PTP di CLI `cmd_run` agar mode `LEADER` tampil sebagai `ptp=LEADER` alih-alih `LOCKED`.
- `CMakeLists.txt`: Menambahkan `OPENDVS_STATIC_RUNTIME` (`/MT` secara default untuk distribusi Windows portabel tanpa ketergantungan `VCRUNTIME140.dll`), target `OpenDVSControl`, `opendvs_wdm_setup`, `opendvs_setup_ui`, linking `ole32 avrt uuid` pada MSVC, serta registrasi `test_wdm_contract` dan `test_wasapi_bridge`.
- `include/dvs/shm_bridge.hpp` & `src/core/shm_bridge.cpp`: Menambahkan opsi namespace `Global\` (`bool global = false`) untuk akses shared-memory lintas sesi di Windows.
- `include/dvs/types.hpp`, `include/dvs/aes67_engine.hpp`, & `src/core/aes67_engine.cpp`: Mengintegrasikan `WdmBridge` dan `WasapiBridge` secara paralel bersama `ShmBridge` (ASIO) dalam loop `tx_tick` dan `rx_tick`.
- `.gitignore` & `build_windows.cmd`: Menambahkan pengecualian output build Windows (`build-win-msvc/`, `dist/`, `drivers/windows/wdm_wavert/out/`, `*.zip`, `*.res`, `*.aps`) dan skrip build MSVC otomatis.

### Fixed
- Menghapus blok `[SignatureAttributes]` / `DRMLevel=1300` dari `drivers/windows/wdm_wavert/OpenDVS_WaveRT.inf` serta menyesuaikan discrete `KSDATARANGE_AUDIO` 16-bit/32-bit 48 kHz & `DataRangeIntersection` di `wavert.cpp` untuk driver *test-signed*.

## [0.1.1] - 2026-12-06

### Added
- **Universal Binary macOS (`x86_64;arm64`):**
  - `CMakeLists.txt` kini mengatur `CMAKE_OSX_ARCHITECTURES="x86_64;arm64"` secara default pada macOS agar HAL plug-in (`OpenDVS.driver`) memiliki slice `arm64` yang dibutuhkan proses driver-service `coreaudiod` di Apple Silicon sekaligus slice `x86_64` untuk Intel Mac.
  - `apps/macos/build_app.sh` otomatis mendeteksi arsitektur dari binary `opendvs` via `lipo -archs`, mengkompilasi slice SwiftUI untuk setiap arsitektur, lalu menggabungkannya dengan `lipo -create`.
- **Konfigurasi Device Name di SwiftUI App:**
  - `apps/macos/main.swift` menambahkan input `Device name` (default `"OpenDVS-Church"`) pada bagian Device yang diteruskan melalui flag `--name` saat menjalankan `opendvs run`, sehingga nama pengirim di Dante Controller bisa disesuaikan langsung dari UI.
- **Test Coverage:**
  - `tests/test_aes67.cpp` menambahkan pengujian roundtrip nama session/device kustom (`"My Studio DVS"`) pada `SapSdpManager::build_sdp` dan `parse_sdp`.
- **RX auto-follow diagnostics:** `Aes67Engine::rx_follow_notes()` dan CLI `RX skip:` kini menjelaskan alasan SAP flow tidak bisa di-subscribe (jumlah channel, sample rate, kapasitas RX, atau kegagalan join multicast).

### Changed
- `README.md` diperbarui untuk menjelaskan build universal binary (`x86_64` + `arm64`), alasan kebutuhan slice `arm64` di Apple Silicon, serta penyederhanaan perintah `install_macos_driver.sh` dan `build_app.sh`.
- UI device name diteruskan ke `opendvs run --name`; custom sender name terverifikasi muncul di pengumuman SAP/SDP lewat `opendvs discover`.

## [0.1.0] - 2026-12-06

### Added
- **Core AES67 Engine (`opendvs_core`, C++17 / CMake):**
  - `net_socket`: Abstraksi UDP multicast, QoS DSCP (`EF 46`), dan enumerasi interface jaringan (macOS/POSIX & Windows Winsock2).
  - `ptp_clock`: Sinkronisasi IEEE 1588-2008 PTPv2 (Domain `0`) dengan dukungan one-step & two-step (`Sync` + `Follow_Up`), filter servo PI, konversi timestamp PTP → RTP, dan opsi leader fallback.
  - `sap_sdp`: Announcer & listener SAP (`239.255.255.255:9875`) serta parser/builder SDP AES67 (`L24`/`L16`, `a=ts-refclk`, label channel) yang kompatibel dengan Dante Controller (muncul sebagai transmitter AES67 biru).
  - `rtp_audio`: Codec RTP L16/L24/L32 dan `JitterBuffer` berbasis RTP timestamp dengan opsi target latensi `4 ms`, `6 ms`, atau `10 ms`.
  - `shm_bridge`: Ring buffer *lock-free* lintas proses (`shm_open` + `fchmod 0666` pada POSIX/macOS agar kompatibel dengan sandbox `coreaudiod`, serta `CreateFileMappingA`/`MapViewOfFile` pada Windows).
  - `aes67_engine`: Thread pacing `1 ms` (termasuk `timeBeginPeriod(1)` di Windows), pemecahan TX otomatis menjadi flow maks. 8 channel untuk kompatibilitas Audinate Brooklyn II (`plan_tx_flows`), mode `--rx-follow`, dan generator test tone 1 kHz.
- **CLI Daemon (`opendvs`):**
  - Subcommand `interfaces`, `discover`, dan `run` (`--iface`, `--tx`, `--rx`, `--latency`, `--rate`, `--name`, `--tone`, `--tx-flow`, `--rx-route`, `--rx-follow`, `--seconds`).
- **macOS CoreAudio HAL Driver (`OpenDVS.driver`, macOS ≥ 12):**
  - `drivers/macos_hal/OpenDVSPlugIn.cpp`, `Info.plist`, `install_macos_driver.sh`, dan `verify_macos_driver.sh`.
- **macOS SwiftUI Control App (`OpenDVS.app`):**
  - `apps/macos/main.swift`, `build_app.sh`, dan `OpenDVS.app/Contents/Info.plist`.
- **Unit & Integration Tests:**
  - `tests/test_aes67.cpp` (PTPv2, SAP/SDP, RTP L16/L24, `JitterBuffer`, `ShmBridge`, `plan_tx_flows`).
  - `tests/test_hal_plugin.cpp` (pengujian in-process `AudioServerPlugIn` beserta jalur audio TX/RX lewat `ShmBridge`).
- **Dokumentasi & Git Setup:**
  - `README.md`, `docs/ARCHITECTURE.md`, `docs/PROTOCOL_AES67.md`, `docs/MIDAS_M32_SETUP.md`, `docs/PLATFORM_MACOS.md`, `docs/PLATFORM_WINDOWS.md`, `docs/DEVELOPMENT_PLAN.md`, dan `.gitignore`.

### Fixed
- Memperbaiki `QueryInterfaceImpl` di `drivers/macos_hal/OpenDVSPlugIn.cpp` agar mengembalikan double pointer `AudioServerPlugInDriverRef` (`&gInterface`) bukan `&gDriverInterface`, yang sebelumnya menyebabkan crash `SIGSEGV` di `0x20` pada `Core-Audio-Driver-Service` saat `Initialize`.
- Menambahkan properti CoreAudio `kAudioPlugInPropertyDeviceList`, `kAudioPlugInPropertyTranslateUIDToDevice`, `kAudioDevicePropertyIsHidden`, `kAudioDevicePropertyPreferredChannelsForStereo`, dan `kAudioObjectPropertyControlList`, serta `thread_local` pada `string_desc` di `OpenDVSPlugIn.cpp`.
- Memperbarui `tests/test_hal_plugin.cpp` agar memverifikasi `QueryInterface` mengembalikan `ref` dan memanggil `Initialize` melalui pointer tersebut.
- Memisahkan field `win_handle_` (`_WIN32`) dan `fd_` (POSIX) di `include/dvs/shm_bridge.hpp` untuk menghilangkan warning `-Wunused-private-field` saat build di macOS.

### Known Gaps / Planned
- Driver Windows 10 (`drivers/windows/asio/` dan `drivers/windows/wdm_wavert/`) belum dibuat dan baru terdokumentasi di `docs/PLATFORM_WINDOWS.md`.
- Adaptasi Linux (`AF_PACKET` di `net_socket.cpp` dan bridge JACK/PipeWire) belum dibuat.
- Uji lapangan langsung dengan hardware Midas M32 Live + Klark Teknik DN32-DANTE belum dilakukan.
