#!/bin/bash
# Packages NetAudioVS.app and NetAudioVS.driver into a standalone macOS .pkg installer.
# Usage: ./installer/macos/build_pkg.sh [--build] [--version X.Y.Z]
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
build_dir="$root/build"
dist_dir="$root/dist"
do_build=0
version=""

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build)   do_build=1; shift ;;
        --version) version="${2:-}"; shift 2 ;;
        *) echo "Unknown option: $1" >&2; exit 1 ;;
    esac
done

if [[ -z "$version" ]]; then
    version="$(sed -n 's/.*kVersionString = "\([^"]*\)".*/\1/p' "$root/include/dvs/types.hpp" | head -n1)"
    version="${version:-0.4.1}"
fi

if [[ $do_build -eq 1 || ! -d "$build_dir/NetAudioVS.driver" || ! -x "$build_dir/netaudiovs" ]]; then
    cmake -S "$root" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release -DNETAUDIOVS_BUILD_MACOS_DRIVER=ON
    cmake --build "$build_dir" -j
fi

if [[ $do_build -eq 1 || ! -x "$root/apps/macos/NetAudioVS.app/Contents/MacOS/NetAudioVS" ]]; then
    "$root/apps/macos/build_app.sh" "$build_dir"
fi

stage="$(mktemp -d)"
trap 'rm -rf "$stage"' EXIT

mkdir -p "$stage/Applications" "$stage/Library/Audio/Plug-Ins/HAL" "$dist_dir"
ditto "$root/apps/macos/NetAudioVS.app" "$stage/Applications/NetAudioVS.app"
ditto "$build_dir/NetAudioVS.driver" "$stage/Library/Audio/Plug-Ins/HAL/NetAudioVS.driver"

codesign --force --deep --sign - "$stage/Applications/NetAudioVS.app" >/dev/null 2>&1 || true
codesign --force --deep --sign - "$stage/Library/Audio/Plug-Ins/HAL/NetAudioVS.driver" >/dev/null 2>&1 || true
chmod +x "$here/scripts/postinstall"

out_pkg="$dist_dir/NetAudioVS-v${version}-macOS.pkg"
rm -f "$out_pkg"

pkgbuild \
    --root "$stage" \
    --scripts "$here/scripts" \
    --identifier "org.netaudiovs.pkg" \
    --version "$version" \
    --install-location "/" \
    "$out_pkg"

echo "Built macOS installer package: $out_pkg"
