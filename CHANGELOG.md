# Changelog

Semua perubahan penting pada proyek **OpenDVS** dicatat di dokumen ini.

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
