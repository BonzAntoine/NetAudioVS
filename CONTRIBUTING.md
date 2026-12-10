# Contributing to NetAudioVS

Thank you for your interest in **NetAudioVS**! Contributions, bug reports, Apple Silicon (`arm64`) runtime tests, and AES67 hardware interoperability reports are very welcome.

## Scope & Open-Standards Policy
- **Open Standards Only:** NetAudioVS implements open **AES67** standards (**PTPv2 IEEE 1588-2008**, **SAP/SDP**, **RTP L24/L16**). Do **not** submit reverse-engineered proprietary protocols or GPL/AGPL-licensed code (this repository uses a permissive license — see [LICENSE](LICENSE)).
- **No Proprietary SDKs Bundled:** Steinberg ASIO SDK headers must remain external (`ASIO_SDK_DIR`).

## How to Contribute (Fork & Pull Request)
1. **Fork** this repository to your own GitHub account.
2. Create a feature or fix branch from `main` (e.g., `git checkout -b fix/ptp-jitter-report`).
3. Keep changes focused and verify builds & tests pass:
   - **Windows (x64):**
     ```cmd
     cmake -S . -B build-win-msvc -G "Visual Studio 18 2022" -A x64
     cmake --build build-win-msvc --config Release
     ctest --test-dir build-win-msvc -C Release --output-on-failure
     ```
   - **macOS (`x86_64;arm64`):**
     ```bash
     cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
     cmake --build build -j
     ctest --test-dir build --output-on-failure
     ```
4. Open a **Pull Request** against `main` with a clear description of what changed and how it was tested.

## Hardware Interop & Apple Silicon Testing
If you do not write C++/Swift code, you can still make a huge contribution by running `netaudiovs bench` on:
- **Apple Silicon Macs** (`M1` / `M2` / `M3` / `M4`)
- **PCIe / Thunderbolt Gigabit NICs** (`32×32` and `64×64` soak tests)
- **Physical AES67 / RAVENNA / Dante-in-AES67-mode hardware** (mixers, stageboxes, interfaces)

Please submit your results using the **Hardware Interop / Apple Silicon Report** issue template!
