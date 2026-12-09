# Windows 10 Development & Installation Guide (ASIO & WDM/WaveRT)

> **Current status (`v0.4.1`):** Windows x64 Control Panel (`NetAudioVSControl.exe`), CLI daemon (`netaudiovs.exe`), ASIO driver (`NetAudioVS_ASIO.dll`), kernel WDM/WaveRT driver (`NetAudioVS_WaveRT.sys`), and standalone installer (`dist/NetAudioVS-v0.4.1-Win64-Setup.exe`) are all implemented, signed (Test Signing), passing `ctest` (4/4), and verified live with Midas M32 + DN32-DANTE. ASIO requires the separate Steinberg SDK, whose license is not bundled.

This document describes the architecture, build prerequisites, and driver signing procedure for **Windows 10 (x64)** so NetAudioVS can support both **ASIO** (for DAWs) and **WDM/WaveRT** (for system-wide Windows audio such as OBS, Zoom, browsers, etc.).

> **Build Environment Note:** Compiling Windows drivers (`ASIO .dll` and `WDM .sys`) must be done on a **Windows 10/11** machine because it requires the **MSVC** toolchain and the **Windows Driver Kit (WDK)**.

---

## 1. Shared Memory IPC Bridge on Windows

On Windows, `ShmBridge` uses Win32 Named File Mapping (`CreateFileMappingA` / `OpenFileMappingA` with names such as `"Local\\NetAudioVSShmV1"` for user-space ASIO, or `"Global\\NetAudioVSShmV1"` / IOCTL for the kernel WDM driver).

For accurate `1 ms` RTP packet pacing in the Windows daemon TX thread:
- Enable 1 ms timer resolution via `timeBeginPeriod(1)` (`winmm.lib`) and elevate the TX thread priority using **MMCSS** (`AvSetMmThreadCharacteristicsW(L"Pro Audio", ...)`).

---

## 2. Windows ASIO Driver (`drivers/windows/asio/`)

### How It Works
- ASIO is an **in-process COM DLL** (`NetAudioVS_ASIO.dll`) loaded directly by DAWs (Cubase, Reaper, Studio One, Pro Tools, etc.).
- Does not require kernel driver signing.

### Build Prerequisites
1. **Visual Studio 2022** (Desktop development with C++) & **CMake**.
2. **Steinberg ASIO SDK** (free download from the Steinberg developer portal after accepting Steinberg's license agreement; not bundled directly in this repository due to Steinberg redistribution terms).
3. Pass the SDK path when configuring CMake:
   ```powershell
   cmake -B build-win -A x64 -DNETAUDIOVS_BUILD_WINDOWS_ASIO=ON -DSTEINBERG_ASIO_SDK="C:\SDKs\ASIOSDK2.3\ASIOSDK"
   cmake --build build-win --config Release
   ctest --test-dir build-win -C Release --output-on-failure
   ```
   Or run `build_windows.cmd` (uses `STEINBERG_ASIO_SDK`, default `C:\SDKs\ASIOSDK2.3\ASIOSDK`).

### Current ASIO Driver Scope
- Source: `drivers/windows/asio/NetAudioVSAsioDriver.cpp` (COM `IASIO`, Int32 LSB, 48 kHz, 64–4096 frames).
- Audio flows through `ShmBridge` to the `netaudiovs run` daemon; the daemon must be running first, otherwise `ASIOInit` fails with "daemon not running".
- Automated verification: `tests/test_asio_driver.cpp` loads the DLL, allocates buffers, and verifies TX/RX audio actually transfers across shared memory (`ctest`).
- Verified: `tests/test_asio_driver.cpp` passes in `ctest` and bidirectional AES67 audio with Midas M32 + DN32-DANTE is verified live.

### Registering the ASIO DLL
Open Command Prompt as **Administrator**:
```bat
drivers\windows\asio\register_asio.cmd
```
or manually:
```bat
regsvr32 C:\path\to\NetAudioVS_ASIO.dll
```
To unregister:
```bat
drivers\windows\asio\unregister_asio.cmd
```

---

## 3. Windows WDM / WaveRT Virtual Audio Driver (`drivers/windows/wdm_wavert/`)

> **Status (`v0.4.1`): Implemented & Verified.**

### How It Works
- Uses the **PortCls WaveRT Miniport** model (`portcls.sys`) with 8 independent stereo subdevice pairs (`Wave1`/`Topology1` through `Wave8`/`Topology8`).
- Creates 8 Playback endpoints (**`NetAudioVS TX1-2`** through **`NetAudioVS TX15-16`**) and 8 Recording endpoints (**`NetAudioVS RX1-2`** through **`NetAudioVS RX15-16`**) visible in **Windows Sound Settings** and all WDM/WASAPI/MME applications.
- Audio exchange between the kernel `.sys` driver and the user-space `netaudiovs.exe` daemon uses `IOCTL_NETAUDIOVS_EXCHANGE_AUDIO` over per-pair Q31 PCM kernel ring buffers (`WdmBridge`).
- Build & sign with `drivers\windows\wdm_wavert\build_wdm.cmd` and `sign_and_install_wdm.cmd`, or package everything into `dist\NetAudioVS-v0.4.1-Win64-Setup.exe` via `installer\windows\build_installer.cmd`.

### Build Prerequisites
1. **Visual Studio 2022**
2. **Windows 10/11 SDK**
3. **Windows Driver Kit (WDK)** matching the installed Windows SDK version (installed alongside *Spectre-mitigated libs* in the Visual Studio Installer).

### Windows 10 (64-bit) Driver Signing Policy
Windows 10 x64 **refuses** to load unsigned `.sys` kernel drivers. For **personal / internal church use** without purchasing an EV Code Signing certificate:

1. **Enable Test Signing Mode** on the Windows 10 PC (Administrator Command Prompt):
   ```bat
   bcdedit /set testsigning on
   ```
   Then **Restart** the PC (a small *"Test Mode"* watermark will appear in the bottom-right corner of the screen).
2. **Create a local test certificate & sign `.sys` / `.cat`:**
   Use `makecert` / `New-SelfSignedCertificate` + `signtool` from the WDK, and install that certificate into both `Trusted Root Certification Authorities` and `Trusted Publishers` on the local machine.
3. **Install the driver via Device Manager / `devcon` / `pnputil`:**
   ```bat
   pnputil /add-driver NetAudioVS_WaveRT.inf /install
   ```

> If you ever need to distribute to multiple PCs without enabling Test Mode, the `.sys` driver must be signed through the Microsoft Hardware Dev Center process (EV Certificate + attestation signing).
