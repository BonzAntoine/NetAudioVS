# Panduan Pengembangan & Instalasi macOS (≥ 12 Monterey)

Dokumen ini menjelaskan implementasi driver virtual audio pada **macOS 12+** menggunakan **CoreAudio HAL `AudioServerPlugIn`** serta kendala sandbox yang perlu diperhatikan.

---

## 1. Kenapa Menggunakan `AudioServerPlugIn` (Bukan Kext)?

- Sejak macOS Catalina/Big Sur/Monterey (12+), Apple menghapus/membatasi *kernel extension* (`.kext`) pihak ketiga.
- **`AudioServerPlugIn`** berjalan sepenuhnya di **user-space** di dalam daemon sistem `coreaudiod`.
- Tidak memerlukan *kext signing* atau menonaktifkan SIP (*System Integrity Protection*), dan muncul secara native di **Audio MIDI Setup**, **Logic Pro**, **Reaper**, **Pro Tools**, **OBS**, **Zoom**, dll.

---

## 2. Aturan Sandbox `coreaudiod` pada macOS 12+

Hasil inspeksi profil sandbox `/System/Library/Sandbox/Profiles/com.apple.audio.coreaudiod.sb` di macOS 12.7.6 menunjukkan:
- **Diizinkan:** `(allow ipc-posix-shm)` — komunikasi POSIX Shared Memory via `shm_open()` + `mmap()`.
- **Dibatasi:** Akses baca/tulis file sembarangan di `/tmp` atau home directory diblokir sandbox.

**Implikasi Implementasi di `OpenDVSPlugIn.cpp` & `ShmBridge`:**
1. **Gunakan `shm_open`**, bukan file biasa di `/tmp`.
2. **Panjang nama `shm_open` di macOS maksimal 31 karakter** (termasuk `/` di depan). Gunakan nama pendek seperti `"/OpenDVSShmV1"`.
3. **Permission lintas user:** `coreaudiod` berjalan sebagai user `_coreaudiod`, sedangkan daemon/CLI OpenDVS berjalan sebagai user login biasa. Saat membuat objek SHM, panggil `fchmod(fd, 0666)` agar kedua proses dapat melakukan `mmap` baca/tulis tanpa `EACCES`.

---

## 3. Struktur Bundle `OpenDVS.driver`

Target CMake `OpenDVSDriver` menghasilkan bundle macOS:

```text
OpenDVS.driver/
└── Contents/
    ├── Info.plist        # CFBundlePackageType = BNDL, AudioServerPlugIn factory UUID
    └── MacOS/
        └── OpenDVS       # Mach-O dynamic/bundle binary
```

### Properti Penting di `AudioServerPlugIn`
- **Factory Function:** `OpenDVS_Create` terdaftar di `Info.plist` pada key `CFPlugInFactories` dengan tipe interface `443ABAB8-E7B3-491A-B985-BEB9187030DB` (`kAudioServerPlugInTypeUUID`).
- **Factory harus menerima UUID apa pun.** `coreaudiod` memanggil factory dengan `kAudioServerPlugInDriverInterfaceUUID` (`EEA5773D-…`), bukan type UUID. Kalau factory menolak dan mengembalikan `NULL`, host crash dengan `EXC_BAD_ACCESS` di `0x20` dan log menampilkan `Failed to load driver service!`.
- **Bundle wajib ditandatangani.** Bundle tanpa tanda tangan ditolak; `install_macos_driver.sh` melakukan `codesign --sign -` (ad-hoc) setelah copy.
- **Channel & Sample Rate:**
  - Default `48000.0 Hz` (mendukung `44100`, `48000`, `88200`, `96000` Hz sesuai tabel device).
  - Format stream internal CoreAudio: `kAudioFormatLinearPCM` `Float32` interleaved (atau non-interleaved), sesuai yang diekspos oleh DAW.
  - Jumlah channel TX/RX (hingga `64×64`) dibaca dari header `ShmBridge` (atau default `16×16` jika daemon belum berjalan).
- **Zero-Allocation di `DoIOOperation`:**
  - Fungsi `DoIOOperation` berjalan di *real-time audio thread* CoreAudio (`AURemoteIO`). Hanya lakukan baca/tulis ke ring buffer `ShmBridge` (atau `memset` nol jika daemon belum aktif).

---

## 4. Build & Instalasi di macOS

### Prasyarat
- Xcode Command Line Tools (`clang++`, `CoreAudio.framework`, `CoreFoundation.framework`)
- `cmake` ≥ 3.16

### Langkah Build (setelah semua target sumber selesai)
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### Instalasi Driver HAL (memerlukan `sudo`)
```bash
sudo cp -R build/OpenDVS.driver /Library/Audio/Plug-Ins/HAL/
sudo killall coreaudiod
```

### Verifikasi & Debugging
1. Cek apakah driver termuat oleh sistem:
   ```bash
   system_profiler SPAudioDataType
   ```
   atau buka aplikasi **Audio MIDI Setup** (`/Applications/Utilities/Audio MIDI Setup.app`) dan pastikan perangkat **OpenDVS** muncul dengan input & output channel sesuai konfigurasi.
2. Pantau log `coreaudiod` jika driver gagal dimuat:
   ```bash
   log stream --predicate 'process == "coreaudiod"' --level debug
   ```
3. Untuk menghapus driver:
   ```bash
   sudo rm -rf /Library/Audio/Plug-Ins/HAL/OpenDVS.driver
   sudo killall coreaudiod
   ```

