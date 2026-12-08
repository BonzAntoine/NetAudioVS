#!/bin/bash
# Builds the NetAudioVS control app and bundles the daemon CLI inside it.
# Usage: ./build_app.sh [path-to-build-dir-with-netaudiovs]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
build_dir="${1:-$here/../../build}"
app="$here/NetAudioVS.app"

if [[ ! -x "$build_dir/netaudiovs" ]]; then
    echo "error: $build_dir/netaudiovs not found; build the CMake project first" >&2
    exit 1
fi

# Keep the UI slice in step with the universal CMake daemon/driver build.
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
archs="$(lipo -archs "$build_dir/netaudiovs")"

slices=()
for arch in $archs; do
    case "$arch" in
        x86_64) target="x86_64-apple-macos12.0" ;;
        arm64)  target="arm64-apple-macos12.0" ;;
        *) continue ;;
    esac
    out="$app/Contents/MacOS/NetAudioVS-$arch"
    swiftc -O -parse-as-library -target "$target" \
        -framework SwiftUI -framework AppKit \
        -o "$out" "$here/main.swift"
    slices+=("$out")
done

if [[ ${#slices[@]} -eq 0 ]]; then
    echo "error: could not determine architecture from $build_dir/netaudiovs" >&2
    exit 1
fi
lipo -create "${slices[@]}" -output "$app/Contents/MacOS/NetAudioVS"
rm -f "${slices[@]}"

cp "$build_dir/netaudiovs" "$app/Contents/Resources/netaudiovs"
touch "$app"
codesign --force --sign - "$app" >/dev/null 2>&1 || true
echo "Built $app ($(lipo -archs "$app/Contents/MacOS/NetAudioVS"))"
echo "Run with: open '$app'"
