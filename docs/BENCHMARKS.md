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
