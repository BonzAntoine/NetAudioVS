# NetAudioVS System Architecture

This document describes the cross-platform architecture (**macOS ≥ 12** and **Windows 10**) for NetAudioVS so that the AES67 networking engine is written once in **C++17** while the audio driver layer follows each operating system's native audio API.

---

## 1. Layered Architecture Overview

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
| (NetAudioVS.driver - User-Space)   |          | (User-Space)    | (.sys Kernel) |
+----------------+----------------+          +--------+--------+-------+-------+
                 |                                    |                |
                 | POSIX shm_open ("/NetAudioVSShmV1")   | Win32 FileMapping / IOCTL
                 +------------------+-----------------+----------------+
                                    |
                                    v
+-------------------------------------------------------------------------+
|                  NetAudioVS Daemon / Core AES67 Engine (C++17)             |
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

## 2. Why OS Drivers and the Network Engine Are Separated

1. **Real-Time Safety in Audio Callbacks:**
   OS audio callbacks (`DoIOOperation` in CoreAudio, `bufferSwitch` in ASIO, DPC/DMA in WaveRT) **must never** perform memory allocations, acquire heavy mutexes, or execute network socket system calls directly.
2. **OS Security & Sandboxing:**
   - On macOS 12+, `coreaudiod` runs inside a sandbox (`com.apple.audio.coreaudiod.sb`) as user `_coreaudiod`. Opening multicast/PTPv2 sockets inside a HAL plugin risks sandbox blocks or destabilizing system-wide macOS audio.
   - On Windows 10, kernel-mode WDM `.sys` drivers cannot directly use user-space Winsock.
   By decoupling the **audio driver** and the **network daemon** via a **Shared Memory Ring Buffer (`ShmBridge`)**, drivers perform deterministic microsecond memory copies while network threads run in the daemon process.

---

## 3. Core Components (`include/dvs/` & `src/core/`)

| Module | Responsibility | Status |
| :--- | :--- | :--- |
| `types.hpp` | DVS constants (max 64 ch, 16 flows, 4/6/10 ms) and configuration structs `EngineConfig`, `TxFlowConfig`, `RxRouteConfig`, `Aes67StreamInfo`. | Done |
| `net_socket` | Cross-platform UDP socket abstraction (macOS POSIX & Windows Winsock2), `join_multicast`, `set_dscp`, timeouts, and `list_interfaces()`. | Done |
| `ptp_clock` | PTPv2 listener (`224.0.1.129` ports `319`/`320`, Domain `0`), one-step & two-step (`Sync` + `Follow_Up`) support, alpha/beta PI servo filter, `ptp_ns → rtp_timestamp` conversion, and optional leader fallback. | Done |
| `sap_sdp` | SAP packet (`239.255.255.255:9875`) & AES67 SDP parser/builder (`L24/L16`, `a=ts-refclk`, `i=` channel labels), remote stream cache, and expired stream auto-pruning. | Done |
| `rtp_audio` | RTP header encoder/decoder + float32 ↔ big-endian L16/L24/L32 PCM, and RTP-timestamp-based `JitterBuffer` with gap/underrun/overrun detection. | Done |
| `shm_bridge` | Lock-free shared-memory ring buffer between the OS audio driver and network daemon (POSIX `shm_open` + Win32 `CreateFileMappingA`). | Done |
| `aes67_engine` | TX loop (PTPv2-synchronized 1 ms pacing → RTP multicast `239.69.x.x`) and RX loop (socket recv → unpack → `JitterBuffer` → `ShmBridge`/`WdmBridge`/`WasapiBridge`). | Done |

---

## 4. Shared Memory (`ShmBridge`) Design

Designed to comply with the macOS `coreaudiod` sandbox and Windows user/kernel bridges:

- **POSIX Object Name (macOS):** `"/NetAudioVSShmV1"` (13 characters, safely under the `PSHMNAMLEN` = 31 character limit on macOS; permissions `fchmod(fd, 0666)` so both `_coreaudiod` and standard users can read/write).
- **Memory Layout:**
  1. **Header (`ShmHeader`):** Magic number, SHM protocol version, `sample_rate`, `tx_channels`, `rx_channels`, `latency_ms`, atomic daemon & driver heartbeats, and underrun/overrun counters.
  2. **TX Ring Buffer (Driver → Engine → Network):** Holds audio played by the DAW into the virtual soundcard output. `write_frame` and `read_frame` indices use `std::atomic<uint64_t>` with `acquire/release` memory ordering.
  3. **RX Ring Buffer (Network → Engine → Driver):** Holds audio received from the network (M32 Live) to be read as virtual soundcard input in the DAW.
- **SHM Sample Format:** Interleaved `float32` (1 frame = `N` channels), with a ring capacity of ~200 ms to safely absorb DAW buffer size variations (64–2048 samples).

---

## 5. Audio Data Flow

### TX Path (DAW / Application → Midas M32 Live)
1. The DAW writes audio frames to the virtual **NetAudioVS** device (CoreAudio / ASIO / WDM).
2. The driver copies frames into the **TX Ring Buffer** in `ShmBridge`.
3. The TX thread in `Aes67Engine` wakes every **1 ms** (48 samples @ 48 kHz) following the `PtpClock` schedule.
4. For each active `TxFlowConfig` (max 8 channels per flow), the engine extracts the channel slice, packs an **L24** RTP packet with `rtp_timestamp = PtpClock::ptp_ns_to_rtp_timestamp(...)`, and sends it to multicast `239.69.10.x:5004` with DSCP `EF (46)`.
5. `SapSdpManager` announces the flow's SDP to `239.255.255.255:9875` so it appears in **Dante Controller** (in blue) and can be subscribed by the **DN32-DANTE**.

### RX Path (Midas M32 Live → DAW / Application)
1. DN32-DANTE (in AES67 mode) transmits a multicast flow to `239.69.x.x:5004` and announces it via SAP/SDP.
2. `SapSdpManager` discovers the flow; the user maps flow channels → local NetAudioVS channels via CLI/UI (`RxRouteConfig`).
3. The RX thread in `Aes67Engine` joins the target multicast group, receives UDP packets, unpacks **L24 → float32**, and pushes samples into a per-route `JitterBuffer` (target 4 / 6 / 10 ms).
4. The engine copies `JitterBuffer` output according to the channel map into the **RX Ring Buffer** in `ShmBridge`.
5. The driver reads from the RX Ring Buffer whenever the DAW callback requests audio input.
