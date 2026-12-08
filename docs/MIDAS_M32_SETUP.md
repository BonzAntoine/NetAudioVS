# Midas M32 Live + Klark Teknik DN32-DANTE Setup Guide

Practical guide for connecting a **Midas M32 Live** (with a **Klark Teknik DN32-DANTE** expansion card) to **NetAudioVS** over a local church network.

---

## 1. Hardware & Network Prerequisites

1. **Cables & Switch:**
   - Use **Cat5e / Cat6** LAN cables rated for at least **Gigabit Ethernet (1000 Mbps)**.
   - Avoid Wi-Fi for AES67/PTP audio—multicast and PTPv2 timing are highly unstable over Wi-Fi. Connect your Mac/PC via a wired Ethernet port or a USB-C/Thunderbolt-to-Gigabit Ethernet adapter.
   - If using a **Managed Switch**, recommended settings are:
     - **IGMP Snooping:** Enabled (and ensure an active *IGMP Querier* exists on the audio VLAN so `239.69.x.x` and `239.255.255.255` multicast flows forward properly).
     - **EEE / Green Ethernet (802.3az):** **Disabled**! This power-saving feature frequently triggers clock drops on Dante/AES67.
     - **QoS / DSCP:** Prioritize DSCP `46` (EF) and `56` (CS7) in the highest priority queues.
2. **IP Subnet:**
   - Ensure the DN32-DANTE (Primary port) and the Mac/PC Ethernet interface are on the **same IPv4 subnet** (e.g., `192.168.10.x / 255.255.255.0` or Link-Local `169.254.x.x`).

---

## 2. Enabling AES67 Mode on Klark Teknik DN32-DANTE

The DN32-DANTE uses an **Audinate Brooklyn III** module that supports AES67 starting from firmware **v4.1.x / v4.2.x** and above.

1. Open **Dante Controller** on Mac or Windows.
2. Double-click the **DN32-DANTE** device to open **Device View**.
3. Check whether the **AES67 Config** tab is present:
   - If **missing**, open **Dante Updater** inside Dante Controller and update the DN32-DANTE firmware to the latest version that supports AES67.
4. In the **AES67 Config** tab:
   - Set **AES67 Mode** to **Enabled**.
   - Note/confirm the **Multicast Prefix** is in the `239.69.x.x` range (Audinate default).
   - Click **Reboot** on the DN32-DANTE device so AES67 mode takes effect.
5. Verify in Dante Controller's **Clock Status** tab:
   - DN32-DANTE must run at **48 kHz** (also match *Setup → Config → Sample Rate* on the Midas M32 Live to **48 kHz**!).

---

## 3. Routing on the Midas M32 Live

Make sure internal M32 routing is patched to/from the Expansion Card (`Card`):
- **Sending audio from M32 to Computer (TX via Card):**
  - On M32: open **Routing → Card Out** (select sources such as `Local 1-8`, `AES50 A1-8`, `Out 1-8`, or `P16 1-8`).
- **Receiving audio from Computer to M32 (RX via Card):**
  - On M32: open **Routing → Home / Inputs** (or **Aux In**), and select input blocks from `Card 1-8`, `Card 9-16`, etc.

---

## 4. Routing Computer → M32 (Using Dante Controller)

1. Launch **NetAudioVS** on Mac/Windows using the church Ethernet interface and TX flow configuration (e.g., `NetAudioVS-TX-1`, multicast `239.69.10.1`, port `5004`, 8 channels).
2. In **Dante Controller**, open the **Routing** tab:
   - Scroll to the far right of the **Transmitters** section — streams from NetAudioVS appear in **blue** (indicating third-party AES67).
   - Alternatively, open **Device View (DN32-DANTE) → Receive** tab and check **Available Channels** at the bottom.
3. Click the crosspoint connecting the **NetAudioVS (blue)** transmitter channels to **DN32-DANTE Receive Channels 1–8**.
4. Wait for the green checkmark icon to appear; audio from your DAW/computer now feeds `Card In 1–8` on the Midas M32 Live.

---

## 5. Routing M32 → Computer (AES67 Multicast Flow)

Because Dante Controller cannot remotely configure *Receive* subscriptions on third-party AES67 devices:

1. In **Dante Controller**, open **Device View (DN32-DANTE) → Transmit** tab.
2. Click the **Create Multicast Flow** icon (multicast wave icon in the toolbar).
3. **Check the "AES67" checkbox** in the Create Multicast Flow dialog (mandatory; if left unchecked, DN32-DANTE creates a standard Dante multicast flow instead of AES67!).
4. Select up to **8 channels** per flow (e.g., Transmit Ch 1–8 for Flow 1; create Flow 2 for Ch 9–16 if more channels are needed).
5. DN32-DANTE will announce that stream via SAP/SDP.
6. In the **NetAudioVS** app, discovered streams appear automatically → select that DN32-DANTE stream to route it into Virtual Soundcard input channels (Ch 1–8, 9–16, etc.).

---

## 6. Quick Troubleshooting

- **NetAudioVS stream does not appear in Dante Controller:**
  - Verify Mac/PC is using the correct wired **Ethernet** interface (not Wi-Fi) when running NetAudioVS.
  - Check that macOS/Windows firewalls do not block UDP ports `9875` (SAP), `319`/`320` (PTPv2), and `5004+` (RTP).
  - Verify the TX multicast prefix is in `239.x.x.x` and on the same subnet as DN32-DANTE.
- **Audio has clicks / glitches:**
  - Verify both M32 and NetAudioVS are set to **48 kHz**.
  - Increase the NetAudioVS latency buffer from `4 ms` to `6 ms` or `10 ms`.
  - Confirm PTPv2 status in NetAudioVS is `LOCKED` to the DN32-DANTE clock and not dropping due to cables or switch EEE.
