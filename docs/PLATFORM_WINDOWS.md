# Panduan Pengembangan & Instalasi Windows 10 (ASIO & WDM/WaveRT)

Dokumen ini menjelaskan arsitektur, prasyarat build, serta prosedur penandatanganan (*driver signing*) untuk **Windows 10 (x64)** agar OpenDVS mendukung baik **ASIO** (untuk DAW) maupun **WDM/WaveRT** (untuk seluruh audio sistem Windows seperti OBS, Zoom, Browser, dll.).

> **Catatan Lingkungan Build:** Kompilasi driver Windows (`ASIO .dll` dan `WDM .sys`) harus dijalankan di mesin **Windows 10/11** karena membutuhkan toolchain **MSVC** dan **Windows Driver Kit (WDK)**.

---

## 1. Jembatan IPC Shared Memory di Windows

Di Windows, `ShmBridge` menggunakan Win32 Named File Mapping (`CreateFileMappingA` / `OpenFileMappingA` dengan nama seperti `"Local\\OpenDVSShmV1"` untuk user-space ASIO, atau `"Global\\OpenDVSShmV1"` / IOCTL untuk driver kernel WDM).

Untuk akurasi waktu pengiriman paket RTP `1 ms` di thread TX daemon Windows:
- Aktifkan resolusi timer 1 ms lewat `timeBeginPeriod(1)` (`winmm.lib`) dan prioritaskan thread TX menggunakan **MMCSS** (`AvSetMmThreadCharacteristicsW(L"Pro Audio", ...)`).

---

## 2. Windows ASIO Driver (`drivers/windows/asio/`)

### Cara Kerja
- ASIO adalah **in-process COM DLL** (`OpenDVS_ASIO.dll`) yang dimuat langsung oleh DAW (Cubase, Reaper, Studio One, Pro Tools, dll.).
- Tidak memerlukan *kernel driver signing*.

### Prasyarat Build
1. **Visual Studio 2019/2022** (Desktop development with C++) & **CMake**.
2. **Steinberg ASIO SDK** (unduh gratis dari situs developer Steinberg setelah menyetujui lisensi Steinberg; tidak dibundel langsung di repositori ini karena aturan lisensi distribusi Steinberg).
3. Berikan path SDK saat konfigurasi CMake:
   ```powershell
   cmake -B build -DOPENDVS_BUILD_WINDOWS_ASIO=ON -DSTEINBERG_ASIO_SDK="C:\SDKs\ASIOSDK2.3"
   cmake --build build --config Release
   ```

### Registrasi ASIO DLL
Jalankan Command Prompt sebagai **Administrator**:
```bat
regsvr32 C:\path\to\OpenDVS_ASIO.dll
```
Untuk melepas registrasi:
```bat
regsvr32 /u C:\path\to\OpenDVS_ASIO.dll
```

---

## 3. Windows WDM / WaveRT Virtual Audio Driver (`drivers/windows/wdm_wavert/`)

### Cara Kerja
- Menggunakan model **PortCls WaveRT Miniport** (`portcls.sys`) berbasis sample resmi Windows Driver Kit (`SYSVAD` / Virtual Audio Device).
- Membuat perangkat Playback (Speaker virtual → TX ke jaringan) dan Capture (Microphone/Line virtual ← RX dari jaringan) yang muncul di **Windows Sound Settings** dan semua aplikasi WDM/WASAPI/MME.
- Pertukaran audio antara kernel `.sys` dan daemon user-space `opendvs.exe` dilakukan lewat buffer siklik yang dipetakan atau `DeviceIoControl` (*inverted call* / shared section).

### Prasyarat Build
1. **Visual Studio 2022**
2. **Windows 10/11 SDK**
3. **Windows Driver Kit (WDK)** dengan versi yang cocok dengan Windows SDK (diinstal beserta *Spectre-mitigated libs* di Visual Studio Installer).

### Kebijakan Driver Signing Windows 10 (64-bit)
Windows 10 x64 **menolak** memuat driver kernel `.sys` yang tidak ditandatangani. Untuk **penggunaan pribadi / internal gereja** tanpa membeli sertifikat EV Code Signing:

1. **Aktifkan Test Signing Mode** di PC Windows 10 (Command Prompt Administrator):
   ```bat
   bcdedit /set testsigning on
   ```
   Lalu **Restart** PC (akan muncul watermark kecil *"Test Mode"* di pojok kanan bawah layar).
2. **Buat sertifikat uji lokal & tandatangani `.sys` / `.cat`:**
   Gunakan `makecert` / `New-SelfSignedCertificate` + `signtool` dari WDK, dan install sertifikat tersebut ke `Trusted Root Certification Authorities` dan `Trusted Publishers` di mesin lokal.
3. **Install driver melalui Device Manager / `devcon` / `pnputil`:**
   ```bat
   pnputil /add-driver OpenDVS_WaveRT.inf /install
   ```

> Jika suatu saat ingin mendistribusikan ke banyak PC tanpa mengaktifkan Test Mode, driver `.sys` harus ditandatangani lewat proses Microsoft Hardware Dev Center (EV Certificate + attestation signing).

