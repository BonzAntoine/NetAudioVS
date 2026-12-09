# NetAudioVS User Guide

**NetAudioVS** is an open-standard **AES67** virtual soundcard (PTPv2 IEEE 1588-2008, SAP/SDP, and RTP PCM) for **Windows 10/11** and **macOS (>= 12)**. It allows computers to exchange multi-channel audio (`2x2` up to `64x64` @ 48 kHz) over wired Ethernet with other NetAudioVS computers or Dante devices that have AES67 mode enabled (such as **Midas M32 + DN32-DANTE**).

---

## Table of Contents
1. [Requirements & Network Setup](#1-requirements--network-setup)
2. [Windows Installation](#2-windows-installation)
3. [macOS Installation](#3-macos-installation)
4. [Main Window Overview (3-Pane UI)](#4-main-window-overview-3-pane-ui)
5. [Common Usage Scenarios](#5-common-usage-scenarios)
6. [CLI Usage (Optional)](#6-cli-usage-optional)
7. [Diagnostics & Troubleshooting](#7-diagnostics--troubleshooting)
8. [Config Locations & Uninstalling](#8-config-locations--uninstalling)

---

## 1. Requirements & Network Setup

- **Wired Ethernet Required (LAN):** Do not use Wi-Fi. **PTPv2** clock synchronization and 1 ms RTP audio packets are highly sensitive to Wi-Fi jitter.
- **Same Subnet:** Ensure all computers and Dante mixers share the same IPv4 subnet (e.g. `192.168.90.x`).
- **Switch Multicast:** On managed switches, ensure multicast traffic for `239.255.255.255` (SAP), `224.0.1.129` (PTPv2), and `239.69.x.x` (RTP audio) is allowed. If IGMP Snooping is enabled, make sure an **IGMP Querier** is active on the switch.
- **Sample Rate:** Fixed at **48,000 Hz** (AES67/Dante interoperability standard).

---

## 2. Windows Installation

### Installing with `NetAudioVS-v0.4.2-Win64-Setup.exe`
1. Run **`NetAudioVS-v0.4.2-Win64-Setup.exe`** as Administrator.
2. Select the components you need:
   - **`NetAudioVS Control Panel, WASAPI Bridge & AES67 Daemon` (Required):** Installs the core app and daemon into `C:\Program Files\NetAudioVS\`.
   - **`NetAudioVS ASIO Driver`:** For DAWs (Reaper, Cubase, Studio One, Adobe Audition, etc.). **Works without Windows Test Mode.**
   - **`NetAudioVS WDM WaveRT Driver`:** Creates 8 stereo pairs of virtual endpoints in Windows Sound Settings — **`NetAudioVS TX1-2`** through **`NetAudioVS TX15-16`** (Playback) and **`NetAudioVS RX1-2`** through **`NetAudioVS RX15-16`** (Recording) for browsers, YouTube, OBS, ProPresenter, Zoom, etc.
   - **`Create Desktop/Start Menu Shortcuts & Allow Firewall`:** Creates shortcuts and automatically adds the Windows Firewall inbound rule for `netaudiovs.exe`.
3. Click **Install** and wait for completion.

### Important Note: Windows Test Signing Mode (WDM Driver Only)
- Because `NetAudioVS_WaveRT.sys` is a kernel-mode driver and is currently signed with a test certificate (`NetAudioVS_Test.cer`) rather than a Microsoft Attestation/WHQL signature, Windows requires **Test Signing Mode** only when using the **WDM WaveRT Driver**:
  - If **Secure Boot is OFF**, the installer automatically runs `bcdedit /set testsigning on` and prompts you to **Restart** to finish WDM setup.
  - If **Secure Boot is ON**, the installer warns that Test Mode could not be enabled. You can still use **ASIO** and **WASAPI** normally without Test Mode.
- To turn Test Mode off later (disables WDM virtual soundcard only; ASIO and WASAPI continue to work):
  ```cmd
  bcdedit /set testsigning off
  ```
  Then **Restart** your PC.

---

## 3. macOS Installation

> [!NOTE]
> The build system targets Universal Binary (`x86_64` + `arm64`) by default, but **Apple Silicon Macs have not been tested yet** (all macOS testing so far was done on Intel macOS).

### Option A: Installing with `NetAudioVS-v0.4.2-macOS.pkg` (Recommended)
1. Download **`NetAudioVS-v0.4.2-macOS.pkg`** from GitHub Releases.
2. Right-click the `.pkg` → **Open** (required for ad-hoc signed packages in macOS Gatekeeper) and follow the installer prompts.
   - This installs **`/Applications/NetAudioVS.app`** (with the bundled `netaudiovs` engine), **`/Library/Audio/Plug-Ins/HAL/NetAudioVS.driver`**, and restarts `coreaudiod` automatically.

### Option B: Building from Source

1. Ensure Xcode Command Line Tools and CMake are installed.
2. Build the core daemon, CoreAudio HAL driver, and macOS app:
   ```bash
   git pull origin main
   cmake -B build -DCMAKE_BUILD_TYPE=Release
   cmake --build build -j
   ctest --test-dir build --output-on-failure
   sudo ./drivers/macos_hal/install_macos_driver.sh
   ./apps/macos/build_app.sh
   ```
3. Launch **`apps/macos/NetAudioVS.app`** (or copy it to `/Applications`).
4. The **`NetAudioVS`** audio device appears in **System Settings -> Sound** and **Audio MIDI Setup** (16x16 default, automatically resizing to match your `2x2`–`64x64` preset when started).

---

## 4. Main Window Overview (3-Pane UI)

Both Windows and macOS share a unified **single-window 3-pane layout**:

### A. Left Pane — Routing Matrix (`TX × RX`)
Dante-Controller-style crosspoint routing matrix:
- **Columns (Top):** Remote transmitters (**REMOTE TX**) discovered via SAP/SDP (`239.255.255.255:9875`), grouped per flow (up to 8 channels per flow).
- **Rows (Left):** Local receiver channels (**LOCAL RX `1..N`**), showing a live **mini level meter** on the far left and the patched source label (green = stream online, orange = offline/waiting).
- **Toolbar Controls:**
  - **`Auto-follow: ON/OFF`:** Automatically subscribes newly discovered AES67 TX flows to free local RX channels. When OFF, NetAudioVS uses your manual crosspoint patches (persisted automatically).
  - **`1:1 All`:** Patches all available remote TX channels sequentially (`1->1, 2->2, ...`) to local RX channels.
  - **`Clear All`:** Clears all active RX patches.
  - **`[1:1]` button on each flow header:** Patches that specific flow `1:1` starting at RX 1.
- **Click any (`TX × RX`) intersection:** Green checkmark = connected; click again to unpatch.
- **Bottom Status Bar:** Hover over any cell to inspect device name, channel, multicast IP, RTP port, and connection status.

### B. Center Pane — Control Panel
1. **DEVICE**
   - **`Device name`:** Name advertised on the AES67 network / Dante Controller (default: `NetAudioVS`). Editable while `STOPPED`.
2. **NETWORK**
   - Select the **Ethernet interface** connected to the audio LAN, plus a **Refresh** button.
3. **AUDIO (`AUDIO & WINDOWS BRIDGES`)**
   - **`Channels (TX × RX)`:** Choose symmetric channel count preset: **`2x2`**, **`4x4`**, **`8x8`**, **`16x16`**, **`32x32`**, **`48x48`**, or **`64x64`**.
   - **`Latency`:** Network jitter buffer: **`4 ms`**, **`6 ms`**, or **`10 ms`** (`4 ms` for clean wired LAN; raise to `6–10 ms` on busier networks).
   - **`WASAPI In (TX)` *(Windows only)*:**
     - `None (WDM / ASIO only)`: Captures TX only from WDM or ASIO.
     - `Loopback: ...`: Captures audio currently playing on a Windows playback endpoint into AES67 TX (works **without Test Mode**).
     - `Capture: ...`: Captures a physical Windows mic/interface input into AES67 TX.
   - **`WASAPI Out (RX)` *(Windows only)*:**
     - `None (WDM / ASIO only)`: RX goes only to WDM and ASIO.
     - Select a physical speaker/headphone/interface to play AES67 RX audio directly on Windows.
   - **`Sample rate`:** Fixed at `48,000 Hz`.
4. **TEST SIGNAL**
   - **`Send 1 kHz test tone`** + **`Ch`:** Replaces TX output with a 1 kHz sine wave on the selected channel for quick network verification.
5. **FLOWS**
   - Displays the number of 8-channel TX flows (`tx / 8`, e.g. `16x16` -> `2 x 8 ch`, `64x64` -> `8 x 8 ch`).
   - **`Auto-follow discovered AES67 RX flows`:** Synced with the Routing Matrix toolbar toggle.
6. **CLOCK & STATUS**
   - **PTPv2 Badge & Clock ID:** **`LOCKED`** (green, locked to an external Grandmaster), **`LEADER`** (blue, acting as Grandmaster), or **`FREE`** (orange, unsynced), followed by the active Grandmaster's EUI-64 Clock ID (e.g. `50-3E-AA-FF-FE-E8-67-75`).
   - **`PTP Leader fallback`:** Enable **only** when there is no external Dante/PTP Grandmaster on the network (e.g., computer-to-computer testing). Leave OFF when connected to a Dante mixer (even if left ON, NetAudioVS automatically steps down when an external Grandmaster is present).
   - **Live Status Line:** Displays `tx=... pkt  rx=... pkt  lost=...  shm_under=...  tx_clip=...  rx_clip=...  ptp=... off=...ns`. See [Section 7](#7-diagnostics--troubleshooting) for what each field means.

### C. Right Pane — `LEVEL METERS`
Real-time per-channel peak meters (`-60..0 dBFS`: green -> yellow -> red on clip) for every active channel (`1..N`):
- **`TX` column:** Audio entering NetAudioVS and being transmitted to the network.
- **`RX` column:** Audio received from the network and routed to local outputs/drivers.
- In `48x48` and `64x64` modes, the panel splits into 2 columns (`1–32` and `33–48` / `33–64`) so all channels remain visible without scrolling.

---

## 5. Common Usage Scenarios

### Scenario A: Windows <-> macOS Audio Exchange (No Mixer)
1. Connect both computers to the same switch/router via **wired Ethernet**.
2. Enable **`PTP Leader fallback`** on **one** computer (e.g., Windows). Leave it OFF on the other.
3. Select the Ethernet interface and channel preset (e.g., `8x8` or `16x16`) and press **Start** on both machines.
4. Confirm one side shows **`LEADER`** and the other **`LOCKED`**.
5. **Send from Mac:** Set macOS Sound Output (or DAW output) to **NetAudioVS** -> verify **`TX`** meters move on Mac.
6. **Receive on Windows:**
   - In the Windows Routing Matrix, confirm `NetAudioVS-Mac` channels are patched to `RX` (green checkmarks).
   - Verify **`RX`** meters move in the right pane on Windows.
   - To hear on Windows speakers: set **`WASAPI Out (RX)`** to your speaker device, or use **NetAudioVS ASIO** in a DAW.

---

### Scenario B: Dante Mixer Integration (Midas M32 + DN32-DANTE)
1. **Enable AES67 on the Mixer (Dante Controller):**
   - Double-click the mixer (`M32` / `DN32-DANTE`) -> **AES67 Config** tab -> set **AES67 Mode** to **Enabled** (reboot the Dante card if prompted).
2. **Computer -> Mixer (NetAudioVS TX -> Mixer Input):**
   - Start NetAudioVS on the computer (`PTP Leader fallback` OFF so the mixer remains clock master).
   - Open **Dante Controller** -> under **Transmitters**, your computer appears with blue AES67 icons (`<Device name> : NetAudioVS-TX-1`, etc., 8 channels per flow).
   - Patch crosspoints to the mixer's **Receivers**.
3. **Mixer -> Computer (Mixer Output -> NetAudioVS RX):**
   - In **Dante Controller**, double-click the mixer -> **Transmit** tab -> **Create Multicast Flow** -> check **AES67** -> select up to **8 channels** per flow -> **Create**.
   - In **NetAudioVS**, the mixer's AES67 TX flow appears automatically as columns in the **Routing Matrix (`TX × RX`)**.
   - Use `Auto-follow` or click cells manually to route mixer channels to `RX 1..64`.

---

### Scenario C: Multitrack DAW (`16x16` / `32x32` / `64x64`)
- **Windows:**
  1. In NetAudioVS Control Panel, select your preset (e.g., `32x32`), set `WASAPI In/Out = None`, and click **Start**.
  2. In your DAW (Reaper / Cubase / Studio One / Audition), select **ASIO -> `NetAudioVS ASIO`**.
  3. Enable input channels `1..32` and output channels `1..32`.
- **macOS:**
  1. Select your channel preset in NetAudioVS and click **Start**.
  2. In your DAW (Logic / Audition / Reaper), select **`NetAudioVS`** for both Input and Output devices.

---

### Scenario D: Capturing Browser / YouTube / Zoom Audio on Windows
- **With Test Mode ON & WDM installed:**
  - Set Windows Sound Output to **`NetAudioVS TX1-2`** (or any pair up to **`TX15-16`**) for playback, or record from **`NetAudioVS RX1-2`** (up to **`RX15-16`**).
- **Without Test Mode (WDM not installed):**
  - Keep Windows playback on your normal speakers/headset, then set **`WASAPI In (TX)` -> `Loopback: Default Playback`** (or `Loopback: Speakers ...`) in NetAudioVS. System audio is captured directly into AES67 TX.

---

## 6. CLI Usage (Optional)

The `netaudiovs` daemon can also run headless from a terminal:
```bash
# List usable IPv4 interfaces
netaudiovs interfaces

# Listen for SAP/SDP announcements on the LAN for 10 seconds
netaudiovs discover 192.168.90.239 10

# Run a 16x16 engine with auto-follow and a 1 kHz test tone on Ch 1
netaudiovs run --iface 192.168.90.239 --tx 16 --rx 16 --latency 4 --rx-follow --tone --tone-ch 1
```

---

## 7. Diagnostics & Troubleshooting

### Understanding the `CLOCK & STATUS` Telemetry

Example status line:
```text
PTPv2 (IEEE 1588-2008)        LEADER · 50-3E-AA-FF-FE-E8-67-75
tx=13095 pkt  rx=0 pkt  lost=0  shm_under=618960  tx_clip=0  rx_clip=0  ptp=LEADER off=0ns
```

| Field | Meaning | What is normal? |
| :--- | :--- | :--- |
| **`LOCKED` / `LEADER` / `FREE`** + Clock ID | Current **PTPv2 (IEEE 1588-2008)** clock role and the active Grandmaster's EUI-64 Clock ID. | **`LOCKED`** when synced to an external Dante/PTP Grandmaster, or **`LEADER`** when this machine is acting as the fallback Grandmaster (`0ns` offset). |
| **`tx=<n> pkt`** | Total RTP audio packets **transmitted** onto the LAN. | Continuously increments while the engine is running. |
| **`rx=<n> pkt`** | Total RTP audio packets **received** from subscribed LAN streams. | Increments when at least one RX channel is patched to an active transmitter (`0` when no remote stream is patched/received). |
| **`lost=<n>`** | Number of expected RX RTP packets lost or dropped on the network. | Should stay `0` on a healthy wired Ethernet LAN. |
| **`shm_under=<n>`** | Shared-memory **TX underrun frames** — audio frames where the local driver/bridge (ASIO/WDM/CoreAudio/WASAPI) had no audio buffered when a TX packet was sent (silence is transmitted instead). | **Normal to increase rapidly when idle** (e.g. `+48,000/sec` at 48 kHz when no DAW/app is playing audio). Only investigate if it keeps climbing *during active playback* (raise **Latency** or check DAW buffer settings). |
| **`tx_clip=<n>`** | Number of TX audio samples reaching or exceeding `0 dBFS` before transmission. | Should be `0`. Values `> 0` indicate digital clipping at the input source. |
| **`rx_clip=<n>`** | Number of RX audio samples reaching or exceeding `0 dBFS` upon receipt. | Should be `0`. Values `> 0` indicate the remote transmitter is clipping. |
| **`ptp=...`** | Current PTPv2 engine state (`LEADER`, `LOCKED`, or `FREE`). | `LEADER` or `LOCKED`. |
| **`off=<n>ns`** | PTPv2 **servo tracking error** (phase offset relative to the locked Grandmaster, in nanoseconds). | `0ns` when `LEADER`; typically within tens of microseconds to sub-millisecond when `LOCKED` over wired Ethernet (user-space socket timestamps). |

### Common Symptoms & Fixes

Use the **LEVEL METERS (`TX` & `RX`)** and the **CLOCK & STATUS** telemetry line to isolate issues quickly:

| Symptom | Check in UI | Likely Cause & Fix |
| :--- | :--- | :--- |
| **No sound at all** | Sender **TX** meters are **silent** | Audio from app/DAW is not reaching NetAudioVS. Check OS Sound Output / ASIO driver / `WASAPI In`, and confirm **Start** was pressed. |
| **No sound at all** | Sender **TX** moves, receiver **RX** is **silent** | Check **Routing Matrix** (patched/green?), check `tx=... pkt` & `rx=... pkt` incrementing, check Windows Firewall (`netaudiovs.exe`), ensure wired LAN on same subnet. |
| **No sound at all** | Receiver **RX** moves, but speakers/DAW are **silent** | Audio reached NetAudioVS! Issue is local output: check **`WASAPI Out (RX)`**, Windows volume, or DAW input channel mapping. |
| **Dropouts / clicks** | `lost > 0` or `ptp=FREE` | Wi-Fi or bad Ethernet cable, or unsynced clocks. Use wired Ethernet, verify one `LEADER` and others `LOCKED`, or raise **Latency** to `6 ms` / `10 ms`. |
| **Distortion / clipping** | `tx_clip > 0`, `rx_clip > 0`, or red peak bars | Source level exceeds `0 dBFS`. Lower output gain/volume in the DAW or source app. |
| **Dante mixer TX missing in Matrix** | Matrix is empty | **AES67 Mode** is not enabled on the Dante card, or the mixer flow is standard Dante unicast instead of an **AES67 Multicast Flow**. |
| **WDM Device Code 52 in Device Manager** | *NetAudioVS TX1-2..15-16* missing | Windows Test Mode is OFF (`testsigning off`). Re-enable Test Mode + reboot for WDM, or use ASIO/WASAPI. |

---

## 8. Config Locations & Uninstalling

- **Saved Configuration:**
  - **Windows:** `%APPDATA%\NetAudioVS\config.ini` (panel settings) and `%APPDATA%\NetAudioVS\routing.txt` (Routing Matrix patches).
  - **macOS:** `UserDefaults` for `NetAudioVS.app`.
- **Uninstall on Windows:**
  - Run **`Uninstall NetAudioVS`** from the Start Menu (`NetAudioVS\Uninstall NetAudioVS`) or Windows *Apps & Features* to remove the WDM WaveRT driver, unregister `NetAudioVS_ASIO.dll`, delete firewall rules, shortcuts, and installation files.
- **Uninstall on macOS:**
  - Remove `/Library/Audio/Plug-Ins/HAL/NetAudioVS.driver` (with `sudo`), restart CoreAudio (`sudo killall -9 coreaudiod`), and delete `NetAudioVS.app`.
