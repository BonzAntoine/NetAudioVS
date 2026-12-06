# Spesifikasi Protokol AES67 & Interoperabilitas Dante (Brooklyn II)

Dokumen ini merangkum parameter jaringan dan format paket yang digunakan oleh **OpenDVS** agar dapat berkomunikasi langsung dengan **Klark Teknik DN32-DANTE** (modul Audinate Brooklyn II) dalam mode **AES67**.

---

## 1. Ringkasan Parameter Jaringan

| Komponen | Standar | Multicast IP / Port | Keterangan |
| :--- | :--- | :--- | :--- |
| **Media Clocking** | IEEE 1588-2008 (**PTPv2**) | `224.0.1.129` UDP `319` (Event), `320` (General) | **Domain wajib `0`** untuk AES67 Dante. |
| **Discovery** | **SAP** (RFC 2974) + **SDP** (RFC 4566) | `239.255.255.255` UDP `9875` | Membawa payload `application/sdp`. |
| **Audio Transport** | **RTP/AVP** (RFC 3550 / AES67) | `239.69.x.x` UDP `5004`+ | Wajib rentang `239.x.x.x` agar bisa di-subscribe oleh Brooklyn II. |
| **Format Audio** | Uncompressed PCM **L24** / **L16** | — | **48 kHz**, `ptime=1 ms` (48 samples/paket), maks **8 ch/flow**. |

---

## 2. PTPv2 Synchronization (Domain 0)

Perangkat Dante native memakai PTPv1 antar sesama perangkat Dante, namun saat **AES67 Mode** diaktifkan pada DN32-DANTE, kartu tersebut ikut menjalankan **PTPv2 (IEEE 1588-2008) Domain `0`**.

- **Pesan yang diproses oleh `PtpClock`:**
  - `0x0` **Sync** (Event port `319`): Bisa *one-step* (timestamp langsung di paket Sync) atau *two-step* (`flagField` bit `0x0200` aktif, diikuti pesan Follow_Up).
  - `0x8` **Follow_Up** (General port `320`): Membawa `preciseOriginTimestamp` untuk paket Sync berpasangan.
  - `0xB` **Announce** (General port `320`): Identitas Grandmaster (`clockIdentity` 8-byte EUI-64).
- **Konversi ke RTP Timestamp:**
  $$\text{RTP\_TS} = \left\lfloor \frac{\text{PTP\_ns} \times \text{SampleRate}}{10^9} \right\rfloor \bmod 2^{32}$$
  Perhitungan di [src/core/ptp_clock.cpp](../src/core/ptp_clock.cpp) memisahkan detik penuh dan sisa nanodetik agar bebas dari *64-bit integer overflow*.
- **Clock Servo:** Menggunakan filter alpha/beta (PI) agar *jitter* penjadwalan socket OS (macOS/Windows) tidak langsung menggeser clock audio secara kasar.

---

## 3. Format SAP & SDP

### Header SAP (`SapSdpManager::build_sap_packet`)
- Byte 0: `0x20` (Version 1, IPv4, Announcement) atau `0x24` (`T=1` untuk deletion saat stop).
- Byte 1: `0x00` (`auth_len = 0`).
- Byte 2–3: `msg_id_hash` (16-bit FNV-1a unik per flow).
- Byte 4–7: IPv4 asal pengirim (NIC aktif).
- Payload MIME: `"application/sdp\0"` diikuti teks SDP.

### Contoh SDP yang Dihasilkan OpenDVS
```sdp
v=0
o=- 1000 0 IN IP4 192.168.10.50
s=OpenDVS-Church : OpenDVS-TX-1
i=8 channels: Ch 1, Ch 2, Ch 3, Ch 4, Ch 5, Ch 6, Ch 7, Ch 8
c=IN IP4 239.69.10.1/32
t=0 0
a=clock-domain:PTPv2 0
m=audio 5004 RTP/AVP 96
a=rtpmap:96 L24/48000/8
a=ptime:1
a=ts-refclk:ptp=IEEE1588-2008:00-1D-C1-FF-FE-00-00-01:0
a=mediaclk:direct=0
```

**Catatan kompatibilitas Dante Controller:**
- Jika `c=IN IP4` tidak berada di rentang `239.x.x.x` (misalnya `224.x.x.x`), kartu **Brooklyn II (DN32-DANTE)** tidak akan bisa melakukan subscribe. Gunakan `239.69.x.x`.
- `a=ts-refclk` sebaiknya berisi Grandmaster ID aktif yang diterima oleh `PtpClock` agar Dante Controller memverifikasi kecocokan domain clock dengan benar.
- Di Dante Controller, flow di atas muncul berwarna **biru** pada sisi kanan tab **Routing** dan pada daftar **Available Channels** di tab *Receive* DN32-DANTE.

---

## 4. Payload RTP Audio (`RtpCodec`)

- **Header RTP (12 byte):**
  - `V=2`, `PT=96` (atau `97`/`98` sesuai SDP), `Sequence Number` naik +1 tiap paket, `Timestamp` naik +48 tiap paket (untuk `48 kHz` @ `1 ms`), `SSRC` acak unik per flow.
- **Encoding L24 (24-bit Big-Endian Signed PCM):**
  - 3 byte per sample per channel, urutan frame interleaved: `[F0_Ch0, F0_Ch1, ..., F0_ChN-1, F1_Ch0, ...]`.
  - Contoh 8 channel @ 48 kHz, 1 ms/paket:
    $$\text{Payload} = 48 \text{ frame} \times 8 \text{ ch} \times 3 \text{ byte} = 1152 \text{ byte}$$
    Total paket UDP = `12 + 1152 = 1164 byte` (aman di bawah MTU Ethernet 1500 byte tanpa fragmentasi IP).

---

## 5. Quality of Service (DSCP / DiffServ)

Jika switch jaringan gereja menggunakan *managed switch* dengan QoS aktif:
- **PTPv2 Event/Leader:** DSCP **`46` (EF / Expedited Forwarding)** atau `56` (CS7) — prioritas tertinggi.
- **RTP Audio:** DSCP **`46` (EF)** atau **`34` (AF41)**.
- Matikan **Energy Efficient Ethernet (EEE / Green Ethernet / 802.3az)** pada switch dan port Ethernet komputer karena EEE menyebabkan lonjakan latensi dan putus-nyambung *PTPv2 sync*.

