# Panduan Setup Midas M32 Live + Klark Teknik DN32-DANTE

Panduan praktis menghubungkan **Midas M32 Live** (dengan expansion card **Klark Teknik DN32-DANTE**) ke **OpenDVS** di jaringan lokal gereja.

---

## 1. Prasyarat Hardware & Jaringan

1. **Kabel & Switch:**
   - Gunakan kabel LAN **Cat5e / Cat6** minimal **Gigabit Ethernet (1000 Mbps)**.
   - Hindari Wi-Fi untuk audio AES67/PTP—multicast dan timing PTPv2 sangat tidak stabil di Wi-Fi. Sambungkan Mac/PC lewat port Ethernet langsung atau adapter USB-C/Thunderbolt-to-Gigabit Ethernet.
   - Jika memakai **Managed Switch**, konfigurasi yang direkomendasikan:
     - **IGMP Snooping:** Enable (dan pastikan ada *IGMP Querier* aktif di VLAN audio agar multicast `239.69.x.x` dan `239.255.255.255` mengalir dengan benar).
     - **EEE / Green Ethernet (802.3az):** **Disable**! Fitur hemat daya ini sering memicu *clock drop* pada Dante/AES67.
     - **QoS / DSCP:** Prioritaskan DSCP `46` (EF) dan `56` (CS7) di antrean tertinggi.
2. **Subnet IP:**
   - Pastikan DN32-DANTE (port Primary) dan Ethernet Mac/PC berada di **subnet IPv4 yang sama** (misal `192.168.10.x / 255.255.255.0` atau Link-Local `169.254.x.x`).

---

## 2. Mengaktifkan Mode AES67 di Klark Teknik DN32-DANTE

DN32-DANTE menggunakan modul **Audinate Brooklyn II** yang mendukung AES67 mulai firmware **v4.1.x / v4.2.x** ke atas.

1. Buka aplikasi **Dante Controller** di Mac atau Windows.
2. Klik dua kali perangkat **DN32-DANTE** untuk membuka jendela **Device View**.
3. Cek apakah terdapat tab **AES67 Config**:
   - Jika **belum ada**, buka menu **Dante Updater** di Dante Controller dan perbarui firmware kartu DN32-DANTE ke versi terbaru yang mendukung AES67.
4. Di tab **AES67 Config**:
   - Ubah **AES67 Mode** menjadi **Enabled**.
   - Catat/pastikan **Multicast Prefix** berada di rentang `239.69.x.x` (default Audinate).
   - Klik **Reboot** pada perangkat DN32-DANTE agar mode AES67 aktif.
5. Verifikasi di tab **Clock Status** Dante Controller:
   - DN32-DANTE harus beroperasi di **48 kHz** (samakan juga *Setup → Config → Sample Rate* di Midas M32 Live menjadi **48 kHz**!).

---

## 3. Routing di Midas M32 Live

Pastikan routing internal M32 sudah diarahkan ke Expansion Card (`Card`):
- **Mengirim audio dari M32 ke Komputer (TX via Card):**
  - Di M32: masuk ke **Routing → Card Out** (pilih sumber mis. `Local 1-8`, `AES50 A1-8`, `Out 1-8`, atau `P16 1-8`).
- **Menerima audio dari Komputer ke M32 (RX via Card):**
  - Di M32: masuk ke **Routing → Home / Inputs** (atau **Aux In**), pilih blok input dari `Card 1-8`, `Card 9-16`, dst.

---

## 4. Routing Arah Komputer → M32 (Menggunakan Dante Controller)

1. Jalankan **OpenDVS** di Mac/Windows dengan interface Ethernet gereja dan konfigurasi TX flow (mis. `OpenDVS-TX-1`, multicast `239.69.10.1`, port `5004`, 8 channel).
2. Di **Dante Controller**, buka tab **Routing**:
   - Gulir ke sisi paling kanan di bagian **Transmitters** — stream dari OpenDVS akan muncul dengan warna **biru** (penanda AES67 pihak ketiga).
   - Atau buka **Device View (DN32-DANTE) → tab Receive**, lalu lihat bagian bawah pada **Available Channels**.
3. Klik silang antara channel **OpenDVS (biru)** ke **Receive Channel 1–8 DN32-DANTE**.
4. Tunggu ikon centang hijau muncul; audio dari DAW/komputer kini masuk ke `Card In 1–8` di Midas M32 Live.

---

## 5. Routing Arah M32 → Komputer (AES67 Multicast Flow)

Karena Dante Controller tidak bisa mengatur *Receive* pada perangkat AES67 pihak ketiga secara remote:

1. Di **Dante Controller**, buka **Device View (DN32-DANTE) → tab Transmit**.
2. Klik ikon **Create Multicast Flow** (ikon gelombang multicast di toolbar).
3. **Centang kotak "AES67"** pada dialog pembuatan multicast flow (wajib dicentang; jika tidak dicentang, DN32-DANTE akan membuat Dante multicast biasa, bukan AES67!).
4. Pilih maksimal **8 channel** per flow (mis. Transmit Ch 1–8 untuk Flow 1; buat Flow 2 untuk Ch 9–16 jika perlu lebih banyak channel).
5. DN32-DANTE akan menyiarkan stream tersebut via SAP/SDP.
6. Di aplikasi **OpenDVS**, daftar stream yang ditemukan akan muncul otomatis → pilih stream DN32-DANTE tersebut untuk diarahkan ke channel input Virtual Soundcard (Ch 1–8, 9–16, dst.).

---

## 6. Troubleshooting Cepat

- **Stream OpenDVS tidak muncul di Dante Controller:**
  - Pastikan Mac/PC memakai interface **Ethernet** yang benar (bukan Wi-Fi) saat menjalankan OpenDVS.
  - Cek Firewall macOS/Windows tidak memblokir UDP port `9875` (SAP), `319`/`320` (PTPv2), dan `5004+` (RTP).
  - Pastikan multicast prefix TX berada di `239.x.x.x` dan subnet sama dengan DN32-DANTE.
- **Audio terdengar klik / *glitches*:**
  - Pastikan M32 dan OpenDVS sama-sama di **48 kHz**.
  - Naikkan buffer latensi OpenDVS dari `4 ms` ke `6 ms` atau `10 ms`.
  - Cek status PTPv2 di OpenDVS sudah `LOCKED` ke clock DN32-DANTE dan tidak terputus akibat kabel/EEE switch.

