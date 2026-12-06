# Arsitektur Sistem OpenDVS

Dokumen ini menjelaskan arsitektur lintas platform (**macOS ≥ 12** dan **Windows 10**) untuk OpenDVS agar engine jaringan AES67 ditulis satu kali dalam **C++17** sementara lapisan driver audio mengikuti API native masing-masing sistem operasi.

---

## 1. Gambaran Umum Lapisan (Layered Architecture)

```text
+-------------------------------------------------------------------------+
|                        DAW / OBS / System Audio                         |
|           (Logic, Reaper, Pro Tools, Cubase, vMix, Browser)             |
+------------------------------------+------------------------------------+
                                     |
         +---------------------------+---------------------------+
         | macOS (>= 12)                                         | Windows 10
         v                                                       v
+---------------------------------+          +---------------------------------+
| CoreAudio HAL AudioServerPlugIn |          | ASIO DLL        | WDM WaveRT    |
| (OpenDVS.driver - User-Space)   |          | (User-Space)    | (.sys Kernel) |
+----------------+----------------+          +--------+--------+-------+-------+
                 |                                    |                |
                 | POSIX shm_open ("/OpenDVSShmV1")   | Win32 FileMapping / IOCTL
                 +------------------+-----------------+----------------+
                                    |
                                    v
+-------------------------------------------------------------------------+
|                  OpenDVS Daemon / Core AES67 Engine (C++17)             |
|  - ShmBridge (lock-free SPSC ring buffer TX & RX, max 64x64 ch)         |
|  - PtpClock (IEEE 1588-2008 Domain 0 Follower + PI Servo)               |
|  - SapSdpManager (239.255.255.255:9875 announce & discovery)            |
|  - RtpCodec & JitterBuffer (L24/L16 @ 48 kHz, 4/6/10 ms latency)        |
|  - NetSocket (POSIX sockets / Winsock2, IGMP multicast, DSCP QoS)       |
+------------------------------------+------------------------------------+
                                     |
                                     v (Gigabit Ethernet LAN)
+-------------------------------------------------------------------------+
|         Midas M32 Live + Klark Teknik DN32-DANTE (AES67 Mode)           |
+-------------------------------------------------------------------------+
```

---

## 2. Alasan Pemisahan Driver OS vs Engine Jaringan

1. **Real-Time Safety di Audio Callback:**
   Callback audio OS (`DoIOOperation` di CoreAudio, `bufferSwitch` di ASIO, DPC/DMA di WaveRT) **tidak boleh** melakukan alokasi memori, lock mutex berat, atau system call socket jaringan secara langsung.
2. **Keamanan & Sandbox OS:**
   - Di macOS 12+, `coreaudiod` berjalan di dalam sandbox (`com.apple.audio.coreaudiod.sb`) sebagai user `_coreaudiod`. Akses socket multicast/PTPv2 dari dalam HAL plugin rawan terhalang sandbox atau memengaruhi stabilitas seluruh audio sistem macOS.
   - Di Windows 10, driver kernel WDM `.sys` tidak mudah memakai Winsock user-space secara langsung.
   Dengan memisahkan **driver audio** dan **daemon jaringan** lewat **Shared Memory Ring Buffer (`ShmBridge`)**, driver hanya melakukan copy memori deterministik (mikrodetik), sedangkan thread jaringan berjalan di proses daemon.

---

## 3. Komponen Inti (`include/dvs/` & `src/core/`)

| Modul | Tanggung Jawab | Status |
| :--- | :--- | :--- |
| `types.hpp` | Konstanta DVS (max 64 ch, 16 flow, 4/6/10 ms), struct konfigurasi `EngineConfig`, `TxFlowConfig`, `RxRouteConfig`, `Aes67StreamInfo`. | Selesai |
| `net_socket` | Abstraksi UDP socket lintas platform (macOS POSIX & Windows Winsock2), `join_multicast`, `set_dscp`, timeout, dan `list_interfaces()`. | Selesai |
| `ptp_clock` | Listener PTPv2 (`224.0.1.129` port `319`/`320`, Domain `0`), dukungan one-step & two-step (`Sync` + `Follow_Up`), PI servo alpha/beta filter, konversi `ptp_ns → rtp_timestamp`, serta optional leader fallback. | Selesai |
| `sap_sdp` | Parser & generator paket SAP (`239.255.255.255:9875`) dan SDP AES67 (`L24/L16`, `a=ts-refclk`, `i=` label channel), cache stream remote, & auto-prune stream kedaluwarsa. | Selesai |
| `rtp_audio` | Encoder/decoder header RTP + PCM float32 ↔ big-endian L16/L24/L32, serta `JitterBuffer` berbasis RTP timestamp dengan deteksi gap/underrun/overrun. | Selesai |
| `shm_bridge` | Shared memory lock-free ring buffer antara driver audio OS dan daemon jaringan. | Selesai (POSIX) |
| `aes67_engine` | Loop TX (1 ms pacing sinkron PTPv2 → RTP multicast `239.69.x.x`) dan loop RX (socket recv → unpack → `JitterBuffer` → `ShmBridge`). | Selesai |

---

## 4. Desain Shared Memory (`ShmBridge`)

Agar kompatibel dengan `coreaudiod` sandbox di macOS dan Windows user/kernel bridge:

- **Nama objek POSIX (macOS):** `"/OpenDVSShmV1"` (13 karakter, aman di bawah batas `PSHMNAMLEN` = 31 karakter di macOS; izin `fchmod(fd, 0666)` agar `_coreaudiod` dan user biasa sama-sama bisa membaca/menulis).
- **Layout memori:**
  1. **Header (`ShmHeader`):** Magic number, versi protokol SHM, `sample_rate`, `tx_channels`, `rx_channels`, `latency_ms`, atomic heartbeat daemon & driver, serta counter underrun/overrun.
  2. **TX Ring Buffer (Driver → Engine → Jaringan):** Menampung audio yang diputar DAW ke output virtual soundcard. Indeks `write_frame` dan `read_frame` memakai `std::atomic<uint64_t>` dengan *memory ordering* `acquire/release`.
  3. **RX Ring Buffer (Jaringan → Engine → Driver):** Menampung audio yang diterima dari jaringan (M32 Live) untuk dibaca sebagai input virtual soundcard di DAW.
- **Format sampel di SHM:** `float32` interleaved (per frame = `N` channel), berukuran kapasitas ring sekitar 200 ms agar aman terhadap variasi *buffer size* DAW (64–2048 samples).

---

## 5. Aliran Data Audio

### Arah TX (DAW / Aplikasi → Midas M32 Live)
1. DAW menulis frame audio ke device virtual **OpenDVS** (CoreAudio / ASIO / WDM).
2. Driver menyalin frame ke **TX Ring Buffer** di `ShmBridge`.
3. Thread TX di `Aes67Engine` bangun tiap **1 ms** (48 samples @ 48 kHz) mengikuti jadwal clock `PtpClock`.
4. Untuk setiap `TxFlowConfig` aktif (maks. 8 channel per flow), engine mengambil slice channel terkait, mengemas paket RTP **L24** dengan `rtp_timestamp = PtpClock::ptp_ns_to_rtp_timestamp(...)`, lalu mengirim ke multicast `239.69.10.x:5004` dengan DSCP `EF (46)`.
5. `SapSdpManager` menyiarkan SDP flow tersebut ke `239.255.255.255:9875` sehingga muncul di **Dante Controller** (warna biru) dan diterima oleh **DN32-DANTE**.

### Arah RX (Midas M32 Live → DAW / Aplikasi)
1. DN32-DANTE (mode AES67) mengirim multicast flow ke `239.69.x.x:5004` dan mengumumkannya lewat SAP/SDP.
2. `SapSdpManager` mendeteksi flow tersebut; pengguna memetakan flow → channel lokal OpenDVS via CLI/UI (`RxRouteConfig`).
3. Thread RX di `Aes67Engine` join grup multicast terkait, menerima paket UDP, unpack **L24 → float32**, lalu memasukkan ke `JitterBuffer` per route (target 4 / 6 / 10 ms).
4. Engine menyalin output `JitterBuffer` sesuai channel mapping ke **RX Ring Buffer** di `ShmBridge`.
5. Driver membaca dari RX Ring Buffer saat callback DAW meminta audio input.

