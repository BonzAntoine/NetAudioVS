# OpenDVS — Open AES67 Virtual Soundcard (Personal / Church Internal Use)

OpenDVS adalah proyek *virtual soundcard* berbasis standar terbuka **AES67** (IEEE 1588-2008 PTPv2, SAP/SDP, dan RTP PCM) yang dirancang untuk penggunaan internal non-profit (gereja) agar komputer **macOS (≥ 12)** dan **Windows 10** dapat bertukar audio multi-channel lewat Ethernet dengan perangkat Dante yang mendukung mode AES67—khususnya **Midas M32 Live** dengan expansion card **Klark Teknik DN32-DANTE (Audinate Brooklyn II)**.

> **Penting — Cakupan & Batasan Protokol**
> Proyek ini **tidak** menggunakan atau melakukan *reverse engineering* terhadap protokol proprietary Audinate Dante.
> - **Arah Komputer → Mixer:** Menggunakan **SAP/SDP** (`239.255.255.255:9875`) sehingga stream muncul di **Dante Controller** sebagai aliran **AES67 (warna biru)** dan dapat langsung di-route ke channel input M32.
> - **Arah Mixer → Komputer:** Menggunakan **AES67 Multicast Flow** yang dibuat pada DN32-DANTE di Dante Controller (maks. 8 channel per flow), lalu diterima dan di-route oleh aplikasi OpenDVS.
> - **Sample Rate:** Interoperabilitas AES67 pada perangkat Dante berjalan tetap di **48 kHz** (L24 / L16 PCM, *packet time* 1 ms).

---

## Target Fitur (Setara Basic DVS di Jalur AES67)

- **Channel:** Konfigurabel hingga **64×64 @ 48 kHz** (dan dukungan lokal hingga 32×32 @ 96 kHz pada driver).
- **Encoding:** PCM 16-, 24-, atau 32-bit (wire format AES67: L24 / L16).
- **Latency Buffer:** **4 ms, 6 ms, 10 ms**.
- **Flows:** Hingga **16 flow** (maks. 8 channel per AES67 multicast flow untuk kompatibilitas Brooklyn II).
- **Clocking:** **PTPv2 (IEEE 1588-2008) Domain 0** Follower + opsi Leader fallback.
- **Platform:**
  - **macOS ≥ 12 (Monterey):** CoreAudio HAL `AudioServerPlugIn` (`.driver` user-space).
  - **Windows 10:** ASIO (`.dll` user-space) dan WDM/WaveRT (`.sys` kernel-mode via WDK).

---

## Struktur Direktori

```text
dvs/
├── CMakeLists.txt
├── README.md
├── docs/
│   ├── ARCHITECTURE.md        # Arsitektur engine, IPC shared memory, dan driver OS
│   ├── PROTOCOL_AES67.md      # Spesifikasi PTPv2, SAP/SDP, RTP L24/L16, QoS DSCP
│   ├── MIDAS_M32_SETUP.md     # Panduan setting Midas M32 Live + DN32-DANTE & switch
│   ├── PLATFORM_MACOS.md      # Build, sandbox CoreAudio, & install .driver di macOS 12+
│   ├── PLATFORM_WINDOWS.md    # Build & signing driver ASIO + WDM/WaveRT di Windows 10
│   └── DEVELOPMENT_PLAN.md    # Status modul saat ini, roadmap, & checklist pengujian
├── include/dvs/               # Header C++17 core engine
├── src/
│   ├── core/                  # Implementasi socket, PTPv2, SAP/SDP, RTP, SHM, engine
│   └── cli/                   # CLI daemon & router (rencana)
├── drivers/
│   ├── macos_hal/             # CoreAudio AudioServerPlugIn (rencana)
│   └── windows/               # Windows ASIO & WDM WaveRT driver (rencana)
└── tests/                     # Unit tests (rencana)
```

---

## Status Pengembangan Saat Ini

Lihat detail lengkap di [docs/DEVELOPMENT_PLAN.md](docs/DEVELOPMENT_PLAN.md).

- **Sudah dibuat:**
  - [CMakeLists.txt](CMakeLists.txt)
  - [include/dvs/types.hpp](include/dvs/types.hpp)
  - [include/dvs/net_socket.hpp](include/dvs/net_socket.hpp) & [src/core/net_socket.cpp](src/core/net_socket.cpp)
  - [include/dvs/ptp_clock.hpp](include/dvs/ptp_clock.hpp) & [src/core/ptp_clock.cpp](src/core/ptp_clock.cpp)
  - [include/dvs/sap_sdp.hpp](include/dvs/sap_sdp.hpp) & [src/core/sap_sdp.cpp](src/core/sap_sdp.cpp)
  - [include/dvs/rtp_audio.hpp](include/dvs/rtp_audio.hpp) & [src/core/rtp_audio.cpp](src/core/rtp_audio.cpp)
  - [include/dvs/shm_bridge.hpp](include/dvs/shm_bridge.hpp) & [src/core/shm_bridge.cpp](src/core/shm_bridge.cpp) — SHM POSIX (macOS/Linux)
  - [include/dvs/aes67_engine.hpp](include/dvs/aes67_engine.hpp) & [src/core/aes67_engine.cpp](src/core/aes67_engine.cpp)
  - [src/cli/main.cpp](src/cli/main.cpp) — `opendvs interfaces | discover | run`
  - [tests/test_aes67.cpp](tests/test_aes67.cpp) — assert checks PTP, SAP/SDP, RTP L16/L24, `JitterBuffer`, `ShmBridge`
  - [`drivers/macos_hal/`](drivers/macos_hal/) — CoreAudio HAL plug-in + manual install script
  - [`apps/macos/main.swift`](apps/macos/main.swift) — SwiftUI control panel

- **Build + test (macOS 12.7.6):** `cmake -S . -B build -DOPENDVS_BUILD_MACOS_DRIVER=ON`, `cmake --build build`, `ctest --test-dir build --output-on-failure` — 2/2 lulus; plugin build & audio I/O diuji in-process.
- **Arsitektur:** build menghasilkan universal binary (`x86_64` + `arm64`) untuk driver, daemon, dan app UI. Di M Series, HAL plug-in **harus** punya slice `arm64` — proses driver-service milik `coreaudiod` di Apple Silicon hanya arm64, dan Rosetta tidak menerjemahkan dylib ke dalam proses arm64.
- **Install HAL system-wide** perlu `sudo`: `sudo ./drivers/macos_hal/install_macos_driver.sh`. Setelah itu OpenDVS seharusnya muncul di Audio MIDI Setup; install/load aktual belum diverifikasi.
- UI dibuild dengan `./apps/macos/build_app.sh`, lalu `open apps/macos/OpenDVS.app`.


- **Tahap berikutnya (belum dibuat):**
  - `drivers/windows/` — ASIO + WDM/WaveRT (butuh Windows + WDK)

> Terverifikasi di macOS 12.7.6 (AppleClang): build 0 warning, `ctest` 2/2 lulus, dan:
> - TX 32 ch → 4 flow AES67 (`239.69.10.1`–`.4`), keempatnya ditemukan lewat SAP oleh `opendvs discover`.
> - `--rx-follow` auto-subscribe stream AES67 pihak ketiga (uji dengan transmitter tiruan): route muncul, `rx` bertambah, `lost=0`.
> - Driver HAL teruji in-process (`test_hal_plugin`); app SwiftUI ter-build dan berjalan.
>
> Belum terverifikasi: pemuatan driver oleh `coreaudiod` setelah install (butuh admin), dan uji nyata dengan Midas M32 / Dante Controller.

---

## Daftar Dokumentasi Penunjang

1. [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — Desain komponen & aliran data real-time.
2. [docs/PROTOCOL_AES67.md](docs/PROTOCOL_AES67.md) — Detail paket jaringan AES67 & kompatibilitas Dante.
3. [docs/MIDAS_M32_SETUP.md](docs/MIDAS_M32_SETUP.md) — Konfigurasi M32 Live, DN32-DANTE, Dante Controller, dan switch jaringan gereja.
4. [docs/PLATFORM_MACOS.md](docs/PLATFORM_MACOS.md) — Pengembangan & instalasi CoreAudio HAL plugin pada macOS ≥ 12.
5. [docs/PLATFORM_WINDOWS.md](docs/PLATFORM_WINDOWS.md) — Pengembangan & instalasi ASIO + WDM/WaveRT pada Windows 10.
6. [docs/DEVELOPMENT_PLAN.md](docs/DEVELOPMENT_PLAN.md) — Tracker progres & panduan testing.

