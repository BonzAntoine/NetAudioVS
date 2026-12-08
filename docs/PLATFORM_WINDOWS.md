# Windows 10 Development & Installation Guide (ASIO & WDM/WaveRT)

> **Current status:** Windows x64 core/CLI and ASIO DLL are built and tested. The WDM/WaveRT kernel driver is **not yet implemented** in this baseline document; the section below describes future design requirements rather than an install-ready binary. ASIO requires the separate Steinberg SDK, whose license is not bundled.
>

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
- Not yet tested in a real DAW (Cubase/Reaper) or with Midas M32 hardware.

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

## 3. Windows WDM / WaveRT Virtual Audio Driver (`drivers/windows/wdm_wavert/`) — Design Notes

> **Status: not yet implemented in this note.** Earlier baseline without `.sys` or WaveRT `.inf` sources. Treat this section as design notes for that effort rather than a pre-installed package guide.

### How It Works
- Uses the **PortCls WaveRT Miniport** model (`portcls.sys`) based on the official Windows Driver Kit sample (`SYSVAD` / Virtual Audio Device).
- Creates virtual Playback (virtual Speakers → TX to network) and Capture (virtual Microphone/Line ← RX from network) devices visible in **Windows Sound Settings** and all WDM/WASAPI/MME applications.
- Audio exchange between kernel `.sys` and the user-space `netaudiovs.exe` daemon uses mapped cyclic buffers or `DeviceIoControl` (*inverted call* / shared section).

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
