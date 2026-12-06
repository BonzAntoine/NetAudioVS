# Panduan Sync Otomatis macOS ↔ Windows via GitHub

Panduan ini menyiapkan alur kerja **terbaik dan paling aman** untuk mengembangkan OpenDVS di **macOS** dan **Windows** lewat GitHub (`BonzAntoine/opendvs`):
- **Auto-Pull di background:** Setiap 1 menit, kedua laptop otomatis menarik pembaruan dari GitHub menggunakan `git pull --rebase --autostash` (aman bila ada edit lokal yang belum di-commit, dan otomatis berhenti bila ada konflik agar file tidak rusak).
- **1-Perintah Push:** Saat selesai mengedit di Mac atau Windows, cukup jalankan `sync` untuk pull terbaru + commit + push, sehingga history GitHub tetap rapi. *(Tersedia juga opsi `install-auto-sync` jika ingin dua arah penuh tanpa klik push.)*
- **Perlindungan Line Ending & File Permission:** [.gitattributes](../.gitattributes) menjaga `.sh` tetap `LF` dan file Windows (`.cmd`, `.ps1`, `.inf`, `.vcxproj`) tetap `CRLF`, serta `core.fileMode false` di Windows mencegah Windows menghapus izin eksekusi skrip macOS.

---

## 1. Setup Awal (Sekali Saja di Setiap Laptop)

### Di macOS
Pastikan git credential (`osxkeychain`) atau SSH sudah bisa `git fetch origin` tanpa password, lalu jalankan:
```bash
cd /Users/louis/Documents/project/dvs
chmod +x scripts/sync.sh
./scripts/sync.sh install-auto-pull 60
```

> **Penting untuk macOS (`Operation not permitted` di `~/Documents`):**
> Folder `~/Documents` dilindungi oleh privasi TCC macOS, sehingga background `launchd` (`/bin/bash` & `git`) akan ditolak (`Operation not permitted`) saat mengakses `~/Documents/project/dvs` kecuali kamu melakukan salah satu dari dua hal berikut:
> 1. **Paling mudah:** Pindahkan folder repo keluar dari `~/Documents` (misalnya ke `~/Projects/dvs` atau `~/Developer/dvs`), lalu jalankan ulang `./scripts/sync.sh install-auto-pull 60`.
> 2. **Atau:** Tambahkan `/bin/bash` dan `/usr/bin/git` ke **System Settings/Preferences → Security & Privacy → Privacy → Full Disk Access**.

Cek log background jika perlu:
```bash
tail -f /tmp/opendvs-gitsync.log
```

### Di Windows 10
Pastikan Git for Windows terpasang dan Git Credential Manager sudah login ke akun GitHub `BonzAntoine`. Buka **PowerShell** di folder repo lalu jalankan:
```powershell
Set-ExecutionPolicy -Scope CurrentUser RemoteSigned
.\scripts\sync.ps1 -Action install-auto-pull -IntervalSeconds 60
```

---

## 2. Alur Kerja Harian

- **Menerima perubahan dari laptop lain:** Terjadi **otomatis** setiap 1 menit di background (atau paksa manual dengan `./scripts/sync.sh pull` / `.\scripts\sync.ps1 -Action pull`).
- **Mengirim perubahan ke laptop lain:**
  - Di **macOS**:
    ```bash
    ./scripts/sync.sh push "pesan perubahan"
    ```
  - Di **Windows**:
    ```powershell
    .\scripts\sync.ps1 -Action push -Message "pesan perubahan"
    ```

---

## 3. Opsional: Mode Full Two-Way Auto-Sync (Tanpa Perintah Push)
Jika ingin perubahan yang disimpan di satu laptop otomatis ter-commit dan ter-push ke GitHub setiap 2 menit:
- **macOS:** `./scripts/sync.sh install-auto-sync 120`
- **Windows:** `.\scripts\sync.ps1 -Action install-auto-sync -IntervalSeconds 120`

> **Catatan:** Pada mode full two-way, hindari mengedit file yang sama di Mac dan Windows secara bersamaan. Jika terjadi konflik, auto-sync akan berhenti sementara.

Untuk mematikan background job kapan saja:
- **macOS:** `./scripts/sync.sh uninstall-auto-sync`
- **Windows:** `.\scripts\sync.ps1 -Action uninstall-auto-sync`

---

## 4. Jika Terjadi Konflik
1. Cek file yang bermasalah dengan `git status`.
2. Buka file terkait, pilih kode yang benar (hapus penanda `<<<<<<<`, `=======`, `>>>>>>>`).
3. Selesaikan rebase:
   ```bash
   git add -A
   git rebase --continue
   ```
   Lalu jalankan `push` seperti biasa.
