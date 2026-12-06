#!/bin/bash
# Installs the OpenDVS CoreAudio HAL plug-in. Requires sudo (writes to /Library).
# Run:  sudo ./install_macos_driver.sh [path/to/OpenDVS.driver]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
driver="${1:-$here/../../build/OpenDVS.driver}"
target="/Library/Audio/Plug-Ins/HAL"

if [[ $EUID -ne 0 ]]; then
    echo "error: run this with sudo" >&2
    exit 1
fi
if [[ ! -d "$driver" ]]; then
    echo "error: $driver not found; build target OpenDVSDriver first" >&2
    exit 1
fi
already_signed_ok() { codesign --verify --strict "$1" >/dev/null 2>&1; }

mkdir -p "$target"
rm -rf "$target/OpenDVS.driver"
cp -R "$driver" "$target/"
chown -R root:wheel "$target/OpenDVS.driver"
chmod -R 755 "$target/OpenDVS.driver"

# coreaudiod refuses to load an unsigned/adhoc-invalid HAL plug-in.
codesign --force --deep --sign - "$target/OpenDVS.driver"
if ! already_signed_ok "$target/OpenDVS.driver"; then
    echo "error: code signature verification failed" >&2
    exit 1
fi

echo "Installed $target/OpenDVS.driver"
echo "Restarting coreaudiod so the device appears in Audio MIDI Setup..."
killall coreaudiod || true
echo "Done. Look for 'OpenDVS' in Audio MIDI Setup / DAW device list."
echo "Uninstall with: sudo rm -rf $target/OpenDVS.driver && sudo killall coreaudiod"
