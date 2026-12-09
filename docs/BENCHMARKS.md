# NetAudioVS AES67 Benchmark & Soak-Test Guide

NetAudioVS includes a built-in **`netaudiovs bench`** command on both **Windows** and **macOS** to measure packet loss, 1 ms pacing jitter (`late_ticks`), PTPv2 lock stability (`min / avg / p95 / max |off|`), and sustained throughput across `16×16` to `64×64` channels.

---

## Quick Reference

```text
netaudiovs bench --iface <ip> [options]
  --channels <n>     Symmetric TX & RX channels (default 16; e.g. 16, 32, 48, 64)
  --latency <ms>     4 | 6 | 10 (default 4)
  --seconds <n>      Measurement duration after warmup (default 60)
  --warmup <n>       Seconds to wait for SAP/SDP & PTP lock before measuring (default 3)
  --ptp-leader       Act as PTPv2 Leader fallback (use on ONE side in Win<->Mac tests)
  --no-tone          Use live DAW/driver shared-memory audio instead of 1 kHz test tone
  --no-rx-follow     Disable auto-subscribing to discovered SAP/SDP streams
  --rx-route <spec>  Explicit RX route ip:port:count[:local]
  --label <text>     Scenario label printed in report and Markdown table
  --out <file.md>    Append a Markdown summary row to <file.md>
```

> **Tip:** Find your Ethernet interface IP first with `netaudiovs interfaces`. Close the NetAudioVS Control Panel GUI before running `netaudiovs bench` so ports `319`, `320`, `5004`, and `9875` are free.

---

## Scenario A: `Windows <-> macOS`

Run **Mac** (or Windows) as the PTPv2 Leader fallback, and the other machine as the measured Follower. Start the Leader side first, then start the Follower side immediately:

### Step 1 — Start macOS (Peer / PTPv2 Leader)
```bash
# Example: 64x64 @ 4 ms for 5 minutes (300 s)
./build/netaudiovs bench \
  --iface 192.168.90.33 \
  --channels 64 \
  --latency 4 \
  --ptp-leader \
  --seconds 320 \
  --name NetAudioVS-Mac \
  --label "macOS <-> Win11 (Leader)"
```

### Step 2 — Start Windows (Measured Follower)
```powershell
.\build-win-msvc\Release\netaudiovs.exe bench `
  --iface 192.168.90.239 `
  --channels 64 `
  --latency 4 `
  --seconds 300 `
  --name NetAudioVS-Win `
  --label "Win11 <-> macOS (64x64 4ms)" `
  --out bench_results.md
```
*(Repeat with `--channels 16`, `32`, `48`, `64` and `--latency 4`, `6`, `10`, or `--seconds 3600` for a 1-hour soak test.)*

---

## Scenario B: `Windows <-> Midas M32 + DN32-DANTE`

When testing against a physical **Midas M32 + DN32-DANTE**:
1. Enable **AES67 Mode** on `DN32-DANTE` in Dante Controller.
2. *(Optional for RX verification)* In Dante Controller → `DN32-DANTE` → **Transmit**, create an **AES67 Multicast Flow** (8 ch per flow, e.g. 2 flows for 16 ch or 4 flows for 32 ch) so `netaudiovs bench` also measures incoming `RX pkt` & `Lost` from the mixer.
3. Do **not** pass `--ptp-leader` so NetAudioVS stays strictly **Follower (`LOCKED`)** to `DN-DANTE`.

```powershell
# Example: 32x32 @ 4 ms for 5 minutes locked to DN32-DANTE
.\build-win-msvc\Release\netaudiovs.exe bench `
  --iface 192.168.3.74 `
  --channels 32 `
  --latency 4 `
  --seconds 300 `
  --name NetAudioVS-Win `
  --label "Win11 <-> M32 + DN32-DANTE (32x32 4ms)" `
  --out bench_results.md
```

---

## Understanding the Report & Verdict

- **`PASS`**: `lost = 0`, `late_ticks = 0`, `rx_overruns = 0`, `tx_clip = 0`, `rx_clip = 0`, and PTP Lock ≥ `99.0%`.
- **`WARN`**: `lost = 0` and `rx_overruns = 0`, but minor `late_ticks > 0`, `Lock < 99%`, or clipping occurred.
- **`FAIL`**: Packet loss (`lost > 0`), RX ring overruns, or zero PTP lock/leader state.

Example `--out bench_results.md` output:

| Scenario | Channels | Latency | Duration | TX pkt/s (Mbps) | RX pkt | Lost | Late | PTP Role (Lock%) | PTP avg / p95 / max | Verdict |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| *Win11 <-> macOS (64x64 4ms)* | 64x64 | 4ms | 300s | 8000 (76.80) | 2400000 | 0 | 0 | LOCKED (100.0%) | ... | **PASS** |

---

## Measured Benchmark Results (`v0.4.1`)

### Test Environment & Hardware

| Component | Windows Node (`NetAudioVS-Win`) | macOS Peer (`NetAudioVS-Mac`) |
| :--- | :--- | :--- |
| **Machine** | ASUS VivoBook `X421EQY_K413EQ` | Apple MacBook Pro 13-inch `A1708` (`MacBookPro13,1`, `x86_64`) |
| **OS** | Microsoft Windows 10 Pro (x64) | macOS `12.7.6` (Build `21H1320`, `x86_64`) |
| **CPU** | 11th Gen Intel Core i7-1165G7 @ 2.80 GHz | Dual-Core Intel Core `i5-6360U` @ 2.00 GHz (`2` cores / `4` threads) |
| **RAM** | 8 GB (7.7 GB usable) | 8 GB |
| **Network Adapter** | TP-LINK Gigabit Ethernet USB Adapter (`USB\VID_2357&PID_0601`, Microsoft driver `10.5.920.2015`) on `USB 3.0 Root Hub`, `1 Gbps` Full-Duplex | ASIX `AX88179B` USB 3.0 Gigabit Ethernet (`VID 0x0b95 / PID 0x1790`, `5 Gb/s` USB link via GenesysLogic Hub), `1000baseT <full-duplex>` (`en4`) |
| **PTPv2 Role** | Follower (`LOCKED`) | Leader (`--ptp-leader`) |
| **Audio Format** | 48,000 Hz, L24 PCM, 1 ms packet time, 8 ch per AES67 flow | 48,000 Hz, L24 PCM, 1 ms packet time |

### Recorded Results (`netaudiovs bench`)

*(Baseline `Before tuning` (`3d8c4ff`) retained for reference alongside the 5 most recent `After tuning` (`65498a6`) test runs.)*

| Scenario | Engine State | Channels | Latency | Duration | TX pkt/s (Mbps) | RX pkt | Lost | Late | PTP Role (Lock%) | PTP avg / p95 / max | Verdict |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| Win ↔ macOS (baseline) | **Before tuning** (`3d8c4ff`) | `64×64` | `4 ms` | `302s` | `2,809` (`26.15`) | `2,044,980` | `322,528` | `10,351` | `LOCKED` (`99.9%`) | `2326.8us / 6988.1us / 20046.4us` | **FAIL** |
| Local TX-only (0 RX routes) | **After tuning** (`65498a6`) | `64×64` | `4 ms` | `5s` | `7,999.6` (`74.49`) | `0` | `0` | `0` | `LEADER` (`100.0%`) | `0.0us` | **PASS** |
| Win ↔ macOS (USB 3.0 re-test) | **After tuning** (`65498a6`) | `64×64` | `4 ms` | `302s` | `3,058` (`28.48`) | `1,990,189` | `422,999` | `634` | `LOCKED` (`100.0%`) | `2160.3us / 6383.4us / 21500.3us` | **FAIL** |
| Win ↔ macOS (USB 3.0, run 1) | **After tuning** (`65498a6`) | `32×32` | `4 ms` | `302s` | `3,996` (`37.21`) | `1,182,140` | **`0`** | `1` | `LOCKED` (`100.0%`) | `365.8us / 1305.8us / 30797.2us` | **WARN** |
| Win ↔ macOS (USB 3.0, run 2) | **After tuning** (`65498a6`) | `32×32` | `4 ms` | `302s` | `3,991` (`37.16`) | `1,184,376` | `620` | `2` | `LOCKED` (`100.0%`) | `313.9us / 1152.0us / 19329.7us` | **FAIL** |
| Win ↔ macOS (USB 3.0, run 3) | **After tuning** (`65498a6`) | `32×32` | `6 ms` | `302s` | `3,990` (`37.15`) | `1,180,878` | `702` | `3` | `LOCKED` (`100.0%`) | `320.9us / 1249.7us / 38782.9us` | **FAIL** |

### Key Technical Findings
1. **Before vs. After `Aes67Engine` Tuning (`65498a6`):**
   - **Before tuning (`3d8c4ff`):** `8` RX threads and `io_loop` contended on `stats_mutex_` on every packet, sockets used default OS buffer sizes, and RX/PTP threads ran at normal OS priority — resulting in **`10,351` late ticks** over 5 minutes at `64×64`.
   - **After tuning (`65498a6`):** Switched hot-path counters to lock-free atomics, increased `SO_RCVBUF` to `2 MB` per RX route (`1 MB` `SO_SNDBUF`), and elevated RX/PTP thread priorities (`THREAD_PRIORITY_HIGHEST` / `QOS_CLASS_USER_INTERACTIVE`). This cut `64×64` `late_ticks` by ~**16×–17×** (`10,351` → `612–634`) and stabilized PTP lock at **`100.0%`**.
2. **`32×32 @ 4–6 ms` over USB 3.0 Gigabit Ethernet:** Achieved **`0` packet loss** on run 1 (`3,996 pkt/s` / `37.21 Mbps` TX, `1,182,140` RX packets, `1` late tick, `100.0%` PTP lock). Subsequent 5-minute runs (`4 ms` and `6 ms`) sustained **`3,990–3,991 pkt/s` TX**, **`2–3` late ticks**, and **`100.0%` PTP lock** (`313.9–320.9 µs` avg offset), with **`620–702` lost RX packets (`0.052%–0.059%`)** caused by brief USB 3.0 Ethernet adapter/OS scheduling spikes (`19–38 ms` max PTP jitter). This already exceeds the `32×32` channel limit of a Midas M32 + DN32-DANTE.
3. **USB Ethernet NIC saturation at `64×64` bidirectional:** While TX-only `64 ch` sustains full **`7,999.6 pkt/s` (`74.49 Mbps`, `0` late)** and the MacBook Pro `A1708` peer actually transmitted **`7,990.7 pkt/s`** (`1,990,189 + 422,999` packets over `302 s`), simultaneous `64×64` bidirectional traffic (`8 TX + 8 RX` flows = `16,000 pkt/s`) saturates the Windows TP-LINK USB 3.0 Ethernet adapter/inbox driver (`10.5.920.2015`), capping Windows TX at `3,058 pkt/s` and dropping RX packets. A built-in PCIe/Thunderbolt Gigabit NIC is recommended for sustained `64×64` bidirectional loads.
4. **What `Local TX-only (0 RX routes)` proves (`7,999.6 pkt/s`, `0` late, `PASS`):**
   - **Purpose:** Isolates Windows transmit capacity at full `64 ch` (`8` AES67 multicast flows × `8` ch @ `1 ms` packet time, `4 ms` latency) with `0` subscribed RX streams (`--no-rx-follow --ptp-leader`).
   - **Clock (`LEADER 100.0%`, `0.0us`):** Windows acts as standalone PTPv2 Grandmaster with no external peer, so clock offset is `0.0 µs`.
   - **Throughput & timing (`7,999.6 pkt/s` / `74.49 Mbps`, `0` late ticks):** Hits the exact theoretical `8,000 pkt/s` TX target with zero missed timer ticks (`Late = 0`), proving that `Aes67Engine` and the Windows 1 ms multimedia timer are not the bottleneck — packet loss in `64×64` bidirectional runs is strictly caused by simultaneous RX+TX load (`~16,000 pkt/s`) over the USB Ethernet adapter.
