# Rencana Pengembangan & Tracker Progress (`DEVELOPMENT_PLAN.md`)

Dokumen ini mencatat status aktual setiap modul di repositori `/Users/louis/Documents/project/dvs`, langkah lanjutan yang harus diselesaikan, dan skenario pengujiannya.

---

## 1. Status Implementasi Modul

| Fase | File / Modul | Status | Catatan |
| :--- | :--- | :--- | :--- |
| **Setup** | `CMakeLists.txt` | **Sudah ada** | Target `opendvs_core`, `opendvs`, `OpenDVSDriver`, `test_aes67`. Source yang belum ditulis otomatis diskip (pesan status saat configure), sehingga build tetap hijau. |
| **Core** | `include/dvs/types.hpp` | **Sudah ada** | Konstanta basic DVS (64 ch, 16 flow, 4/6/10 ms) & struct config. |
| **Core** | `include/dvs/net_socket.hpp`, `src/core/net_socket.cpp` | **Sudah ada** | UDP multicast, DSCP QoS, listing interface POSIX & Winsock2. |
| **Core** | `include/dvs/ptp_clock.hpp`, `src/core/ptp_clock.cpp` | **Sudah ada** | PTPv2 Domain 0 parser, two-step/one-step follower servo, leader fallback. |
| **Core** | `include/dvs/sap_sdp.hpp`, `src/core/sap_sdp.cpp` | **Sudah ada** | SAP `239.255.255.255:9875` & parser/builder SDP AES67. |
| **Core** | `include/dvs/rtp_audio.hpp`, `src/core/rtp_audio.cpp` | **Sudah ada** | RTP L16/L24/L32 codec & `JitterBuffer` berbasis RTP timestamp. |
| **Core** | `include/dvs/shm_bridge.hpp`, `src/core/shm_bridge.cpp` | **Selesai (POSIX)** | `shm_open` + `fchmod 0666`, header + ring TX/RX float32 200 ms. Sisi Windows (`Local\OpenDVSShmV1`) masih stub. |
| **Core** | `include/dvs/aes67_engine.hpp`, `src/core/aes67_engine.cpp` | **Diperbarui** | Thread 1 ms: TX dari SHM/test-tone → RTP multicast, RX thread per route → `JitterBuffer` → SHM. TX dipotong otomatis jadi flow 8 ch (`plan_tx_flows`); `set_rx_follow()` auto-subscribe stream SAP. |
| **CLI** | `src/cli/main.cpp` | **Diperbarui** | `interfaces`, `discover`, `run --tone/--tx-flow/--rx-route/--rx-follow/--seconds`. Tanpa `--tx-flow`, 32 ch otomatis jadi 4 flow. |
| **Tests** | `tests/test_aes67.cpp` | **Ada & lulus** | Cakupan: PTP, SAP/SDP, RTP L16/L24, `JitterBuffer`, `ShmBridge`, `plan_tx_flows` (8/20/32/64 ch). |
| **macOS** | `drivers/macos_hal/` (`Info.plist`, `OpenDVSPlugIn.cpp`, `install_macos_driver.sh`) | **Selesai (perlu install manual)** | `AudioServerPlugIn` 22 method + properti device/stream, IO `WriteMix`/`ReadInput` lewat SHM. Diverifikasi in-process oleh `test_hal_plugin`. |
| **macOS UI** | `apps/macos/main.swift`, `build_app.sh` | **Selesai (build OK)** | Panel SwiftUI: pilih interface, TX/RX channel, latency, test tone, status PTP, Start/Stop menjalankan `opendvs run`. |

> Validasi terbaru di macOS: clean build, 0 warning; `ctest` 2/2 lulus. TX 32 ch muncul sebagai 4 flow SAP. `--rx-follow` diuji dengan AES67 transmitter tiruan dan menerima RTP (`lost=0`). Belum ada uji dengan M32/Dante Controller fisik.

| **Windows** | `drivers/windows/asio/` & `drivers/windows/wdm_wavert/` | **Belum dibuat** | Template driver ASIO (Steinberg SDK) & WDM WaveRT (WDK) + `.inf`. |

---

## 2. Urutan Eksekusi Berikutnya

1. **Selesaikan Core & CLI (Fase 1):**
   - Implementasikan `shm_bridge.{hpp,cpp}` dan `aes67_engine.{hpp,cpp}`.
   - Implementasikan `src/cli/main.cpp` dengan fitur:
     - `interfaces` — daftar NIC & IP aktif.
     - `discover` — mendengarkan SAP/SDP & PTPv2 di LAN.
     - `run` — menjalankan engine (kirim test tone 1 kHz / bridge SHM ke TX multicast `239.69.10.1` + terima flow dari M32).
   - `tests/test_aes67.cpp` sudah ada & lulus untuk modul core; perluas dengan `ShmBridge` dan engine setelah modulnya ditulis, lalu jalankan `cmake -B build -DOPENDVS_BUILD_MACOS_DRIVER=OFF && cmake --build build && ctest --test-dir build --output-on-failure`.
2. **Uji Lapangan Awal dengan Midas M32 Live (Tanpa Driver Sistem):**
   - Sambungkan Mac ke LAN DN32-DANTE, jalankan `opendvs` dengan mode test tone.
   - Verifikasi stream biru muncul di **Dante Controller** dan masuk ke channel M32.
   - Verifikasi `opendvs` mendeteksi AES67 multicast flow dari M32 dan `PtpClock` terkunci (`LOCKED`) ke DN32-DANTE.
3. **Selesaikan macOS HAL Driver (Fase 2):**
   - Buat `drivers/macos_hal/Info.plist`, `OpenDVSPlugIn.cpp`, dan `install_macos_driver.sh`.
   - Build target `OpenDVSDriver` di macOS 12+, pasang ke `/Library/Audio/Plug-Ins/HAL/`, dan uji multi-channel I/O di DAW (Logic/Reaper).
4. **Selesaikan Modul Windows 10 (Fase 3):**
   - Tambahkan source driver `asio/` dan `wdm_wavert/` beserta file `.inf` dan panduan build Visual Studio/WDK.
   - Kompilasi dan uji langsung di PC Windows 10 gereja.

---

## 3. Daftar Periksa Pengujian (Verification Checklist)

- [ ] **Unit Test (`ctest`):** Seluruh pengujian parser PTPv2, SAP/SDP, RTP L24/L16, `JitterBuffer`, dan `ShmBridge` lulus tanpa warning.
- [ ] **PTPv2 Lock:** Offset stabil saat terhubung ke DN32-DANTE melalui switch Gigabit (tanpa EEE).
- [ ] **TX ke M32:** Aliran `239.69.10.1` tampil biru di Dante Controller dan audio jernih masuk ke Midas M32 Live.
- [ ] **RX dari M32:** AES67 Multicast Flow (dicentang AES67) dari DN32-DANTE terdeteksi via SAP/SDP dan masuk bersih ke input DAW di macOS/Windows.
- [ ] **Ketahanan Buffer:** Uji opsi latensi `4 ms`, `6 ms`, dan `10 ms` pada beban `16×16` hingga `64×64` channel tanpa *xrun* berkepanjangan.

