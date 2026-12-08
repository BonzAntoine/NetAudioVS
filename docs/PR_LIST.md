# NetAudioVS — Daftar PR (Backlog & Implementation Plan)

Dokumen ini mencatat daftar pekerjaan / rencana PR (*Pull Request* / tugas lanjutan) untuk **NetAudioVS** agar dapat dikerjakan bertahap.

---

## PR #1 — Windows Auto-Start, Auto-Engine & Minimize-to-Tray (Prioritas Utama)
- **Status:** `[ ]` Belum dieksekusi (Plan disetujui)
- **Target File:**
  - `apps/windows/main.cpp`
  - `installer/windows/installer_ui.cpp`
  - `installer/windows/uninstall.cmd`
  - `CHANGELOG.md`

### Rencana Implementasi
1. **Single-Instance Guard & Argumen `--tray` (`apps/windows/main.cpp`):**
   - Gunakan named mutex `Local\NetAudioVSControlSingleInstance`. Jika instance kedua dijalankan (mis. dari shortcut) saat app sedang tersembunyi di tray, kirim custom window message untuk memunculkan window yang sudah ada lalu keluar.
   - Jika dijalankan dengan argumen `--tray`, mulai dalam kondisi `SW_HIDE` (langsung masuk ke *Show hidden icons* tanpa mengganggu desktop saat boot).
2. **System Tray (*Show hidden icons*) & Minimize Behavior (`apps/windows/main.cpp`):**
   - Daftarkan ikon tray via `Shell_NotifyIconW` (`MAKEINTRESOURCEW(101)`) dengan tooltip status dinamis (`NetAudioVS v... · RUNNING / STOPPED`).
   - Tangani `TaskbarCreated` agar ikon tray otomatis muncul kembali bila `explorer.exe` restart.
   - Saat **Minimize** (`WM_SIZE` `SIZE_MINIMIZED`): sembunyikan window dari taskbar (`ShowWindow(hwnd, SW_HIDE)`) agar masuk ke area *Show hidden icons* sementara engine tetap aktif.
   - **Klik kiri / Double-click tray:** tampilkan kembali window (`SW_SHOW` + `SW_RESTORE` + `SetForegroundWindow`).
   - **Klik kanan tray:** menu konteks berisi **Open NetAudioVS**, **Start / Stop Engine**, dan **Exit NetAudioVS**.
   - **Clean Shutdown:** tangani `WM_QUERYENDSESSION` / `WM_ENDSESSION` untuk `save_config()`, `save_routing()`, `stop_daemon()`, dan menghapus ikon tray saat PC dimatikan/restart.
3. **Auto-Start Windows Login & Auto-Start Engine (`apps/windows/main.cpp`):**
   - Tambah 2 toggle di Control Panel:
     - **Start at Windows login** (tulis/hapus `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\NetAudioVS` → `"<path>\NetAudioVSControl.exe" --tray`).
     - **Auto-start engine on launch** (simpan `AutoStartEngine=1` di `%APPDATA%\NetAudioVS\config.ini`).
   - Tambah retry NIC saat boot (`TIMER_AUTOSTART` tiap 2 detik hingga ~30 detik) untuk menunggu port Ethernet / DHCP selesai mendapatkan IP sebelum memanggil `start_daemon()`.
4. **Installer & Uninstaller (`installer/windows/installer_ui.cpp`, `installer/windows/uninstall.cmd`):**
   - Tambah checkbox installer: **`Start NetAudioVS minimized at Windows login`**.
   - Bersihkan key `Run\NetAudioVS` (baik `HKCU` maupun `HKLM`) di `uninstall.cmd`.

---

## PR #2 — macOS Auto-Start & Menu Bar Mode
- **Status:** `[ ]` Menunggu PR #1 Windows selesai
- **Target File:**
  - `apps/macos/main.swift`
  - `CHANGELOG.md`
- **Ringkasan Plan:**
  - Tambah toggle **Start at login** menggunakan `LaunchAgent` per-user (`~/Library/LaunchAgents/com.netaudiovs.control.plist`, `RunAtLoad = true`) dengan flag `--background`.
  - Tambah toggle **Auto-start engine on launch** (`UserDefaults`) + retry NIC saat boot.
  - Tambah ikon Menu Bar (`NSStatusItem`) untuk **Show Control Panel**, **Start / Stop**, dan **Quit**.

---

## PR #3 — Stabilitas Live Jangka Panjang & Fitur Tambahan
- **Status:** `[ ]` Backlog
- **Daftar Item:**
  1. `[ ]` **Kompensasi *Clock Drift* (ASRC / micro-resampling):** Menjaga kestabilan ring buffer untuk sesi live 1–3+ jam ketika clock lokal sedikit berbeda ppm dari PTPv2 Grandmaster Dante (`src/core/aes67_engine.cpp`, `src/core/wasapi_bridge.cpp`).
  2. `[x]` **Auto-reattach `session_id` di Driver ASIO Windows** *(Selesai di `v0.3.11`, `6381f7c`)*: Menyamakan mekanisme `session_id` yang sudah ada di CoreAudio macOS agar DAW Windows tetap aman jika daemon di-Stop/Start (`drivers/windows/asio/NetAudioVSAsioDriver.cpp`).
  3. `[x]` **Label Nama Channel SDP di Routing Matrix** *(Selesai di `v0.3.12`)*: Menampilkan label `i=` dari SDP di kolom TX Routing Matrix (bukan hanya nomor `1..8`) (`apps/windows/main.cpp`, `apps/macos/main.swift`).
  4. `[x]` **Info PTP Grandmaster ID & Timeout SAP Lebih Cepat** *(Selesai di `v0.3.12`)*: Menampilkan ID clock Grandmaster di **CLOCK & STATUS** serta mempercepat deteksi stream offline menjadi 30 detik (`src/core/sap_sdp.cpp`).

---

## PR #4 — Soak Test `64×64`, Verifikasi Hardware & Stabilitas Produksi
- **Status:** `[ ]` Backlog Verifikasi & QA
- **Daftar Item:**
  1. `[ ]` **Soak Test `64×64` Multitrack Recording (30–60 menit):**
     - Jalankan mode **`64×64`** (8 TX flow + 8 RX flow = `16.000 pkt/detik`) dengan seluruh 64 channel aktif dan lakukan multitrack recording 64 track di DAW pada latency **`4 ms`**, **`6 ms`**, dan **`10 ms`**.
     - Pastikan `lost=0`, `shm_under` tidak naik saat playback/recording aktif, `off=` PTP tetap konsisten, dan hasil rekaman bebas *click/pop*. *(Catatan: tes `8×8` hanya menguji 1/8 beban flow/paket sehingga belum cukup mewakili `64×64`.)*
  2. `[ ]` **Verifikasi Aliran Balik `Mixer → Komputer` (DN32-DANTE AES67 Multicast Flow) & `macOS ↔ M32`:**
     - Buat **AES67 Multicast Flow** (max 8 ch/flow) pada `DN32-DANTE` di Dante Controller, lalu verifikasi stream muncul di Routing Matrix dan masuk bersih ke Windows & macOS.
     - Pastikan **PTP Leader fallback = OFF** di seluruh komputer saat terhubung ke mixer Dante.
  3. `[ ]` **Uji Recovery / Hot-plug LAN & Stop/Start Engine:**
     - Uji cabut-colok kabel Ethernet dan **Stop → Start** engine saat DAW masih terbuka/aktif untuk memastikan driver ASIO (`NetAudioVS_ASIO.dll`) dan CoreAudio HAL (`NetAudioVS.driver`) pulih otomatis tanpa *hang*.
  4. `[ ]` **Verifikasi Hardware Apple Silicon (`arm64`):**
     - Uji compile/install & runtime `NetAudioVS.driver` + `NetAudioVS.app` pada Mac Apple Silicon (M-series), termasuk verifikasi *ad-hoc code signing* untuk `coreaudiod`.
  5. `[ ]` **Checklist Tuning OS / NIC & GitHub Release `v0.4.0`:**
     - Dokumentasikan/terapkan checklist produksi (matikan **Sleep**, **EEE / Green Ethernet**, dan **Wi-Fi** saat live; pastikan rule **Windows Firewall** aktif).
     - Publikasikan **GitHub Release `v0.4.0`** dengan lampiran `dist/NetAudioVS-Setup.exe`.
