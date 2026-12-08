#!/bin/bash
# Checks whether the NetAudioVS HAL plug-in is loaded and visible as an audio device.
# Usage: ./verify_macos_driver.sh
set -uo pipefail

target="/Library/Audio/Plug-Ins/HAL/NetAudioVS.driver"
user_target="$HOME/Library/Audio/Plug-Ins/HAL/NetAudioVS.driver"

echo "== installed plug-ins =="
ls -ld "$target" 2>/dev/null || echo "  (not installed in /Library)"
ls -ld "$user_target" 2>/dev/null || echo "  (not installed in ~/Library)"

for bundle in "$target" "$user_target"; do
    [[ -d "$bundle" ]] || continue
    echo "== $bundle =="
    codesign -dv "$bundle" 2>&1 | grep -E 'Identifier|Signature' || true
    if codesign --verify --strict "$bundle" 2>/dev/null; then
        echo "  signature: OK"
    else
        echo "  signature: INVALID (coreaudiod will refuse to load it)"
    fi
done

echo
echo "== device visible to the system? =="
if system_profiler SPAudioDataType 2>/dev/null | grep -qi netaudiovs; then
    system_profiler SPAudioDataType 2>/dev/null | grep -i -B2 -A6 netaudiovs
else
    echo "  NetAudioVS not listed yet."
    echo "  If the signature is OK, restart the audio daemon:"
    echo "      sudo killall coreaudiod"
    echo "  then re-run this script."
fi

echo
echo "== recent coreaudiod plug-in errors =="
log show --predicate 'process == "coreaudiod"' --last 5m --style compact 2>/dev/null \
    | grep -iE 'NetAudioVS|Failed to load driver service' | tail -8
