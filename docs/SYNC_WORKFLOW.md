# macOS ↔ Windows Auto-Sync Guide via GitHub

This guide sets up the **safest and cleanest workflow** for developing NetAudioVS across **macOS** and **Windows** via GitHub (`BonzAntoine/netaudiovs`):
- **Background Auto-Pull:** Every 1 minute, both machines automatically pull updates from GitHub using `git pull --rebase --autostash` (safe even with uncommitted local edits, and automatically pauses on conflicts so files are never overwritten).
- **1-Command Push:** When finished editing on Mac or Windows, simply run `sync` to pull the latest changes + commit + push, keeping GitHub history clean. *(An `install-auto-sync` option is also available for full two-way background sync without manually running push.)*
- **Line Ending & File Permission Protection:** [.gitattributes](../.gitattributes) keeps `.sh` scripts in `LF` and Windows files (`.cmd`, `.ps1`, `.inf`, `.vcxproj`) in `CRLF`, while `core.fileMode false` on Windows prevents Windows from stripping macOS executable permissions.

---

## 1. Initial Setup (Once per Machine)

### On macOS
Ensure git credentials (`osxkeychain`) or SSH can run `git fetch origin` without prompting for a password, then run:
```bash
cd /Users/louis/Documents/project/dvs
chmod +x scripts/sync.sh
./scripts/sync.sh install-auto-pull 60
```

> **Important for macOS (`Operation not permitted` in `~/Documents`):**
> The `~/Documents` folder is protected by macOS TCC privacy rules, so background `launchd` jobs (`/bin/bash` & `git`) will be denied (`Operation not permitted`) accessing `~/Documents/project/dvs` unless you do one of the following:
> 1. **Easiest:** Move the repository folder outside `~/Documents` (for example to `~/Projects/dvs` or `~/Developer/dvs`), then re-run `./scripts/sync.sh install-auto-pull 60`.
> 2. **Or:** Grant Full Disk Access to `/bin/bash` and `/usr/bin/git` in **System Settings/Preferences → Security & Privacy → Privacy → Full Disk Access**.

Check background logs if needed:
```bash
tail -f /tmp/netaudiovs-gitsync.log
```

### On Windows 10
Ensure Git for Windows is installed and Git Credential Manager is signed into the `BonzAntoine` GitHub account. Open **PowerShell** inside the repo folder and run:
```powershell
Set-ExecutionPolicy -Scope CurrentUser RemoteSigned
.\scripts\sync.ps1 -Action install-auto-pull -IntervalSeconds 60
```

---

## 2. Daily Workflow

- **Receiving changes from the other machine:** Happens **automatically** every 1 minute in the background (or force manually with `./scripts/sync.sh pull` / `.\scripts\sync.ps1 -Action pull`).
- **Sending changes to the other machine:**
  - On **macOS**:
    ```bash
    ./scripts/sync.sh push "commit message"
    ```
  - On **Windows**:
    ```powershell
    .\scripts\sync.ps1 -Action push -Message "commit message"
    ```

---

## 3. Optional: Full Two-Way Auto-Sync Mode (No Push Command Needed)
If you want saved edits on one machine to auto-commit and auto-push to GitHub every 2 minutes:
- **macOS:** `./scripts/sync.sh install-auto-sync 120`
- **Windows:** `.\scripts\sync.ps1 -Action install-auto-sync -IntervalSeconds 120`

> **Note:** In full two-way mode, avoid editing the same file simultaneously on Mac and Windows. If a merge conflict occurs, auto-sync pauses automatically.

To stop the background job at any time:
- **macOS:** `./scripts/sync.sh uninstall-auto-sync`
- **Windows:** `.\scripts\sync.ps1 -Action uninstall-auto-sync`

---

## 4. Resolving Conflicts
1. Check conflicted files with `git status`.
2. Open the affected file(s) and keep the desired code (remove `<<<<<<<`, `=======`, `>>>>>>>` markers).
3. Complete the rebase:
   ```bash
   git add -A
   git rebase --continue
   ```
   Then run `push` as usual.
