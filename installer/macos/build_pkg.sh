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

stage_app="$stage/app"
stage_drv="$stage/drv"
mkdir -p "$stage_app" "$stage_drv" "$dist_dir"
ditto "$root/apps/macos/NetAudioVS.app" "$stage_app/NetAudioVS.app"
ditto "$build_dir/NetAudioVS.driver" "$stage_drv/NetAudioVS.driver"

codesign --force --deep --sign - "$stage_app/NetAudioVS.app" >/dev/null 2>&1 || true
codesign --force --deep --sign - "$stage_drv/NetAudioVS.driver" >/dev/null 2>&1 || true
chmod +x "$here/scripts/postinstall"

disable_relocate() {
    local root_dir="$1"
    local plist_path="$2"
    pkgbuild --analyze --root "$root_dir" "$plist_path" >/dev/null
    /usr/bin/python3 - "$plist_path" << 'PY'
import plistlib, sys
with open(sys.argv[1], "rb") as f:
    items = plistlib.load(f)
for item in items:
    item["BundleIsRelocatable"] = False
with open(sys.argv[1], "wb") as f:
    plistlib.dump(items, f)
PY
}

app_plist="$stage/app.plist"
drv_plist="$stage/drv.plist"
disable_relocate "$stage_app" "$app_plist"
disable_relocate "$stage_drv" "$drv_plist"

app_pkg="$stage/NetAudioVS-app.pkg"
drv_pkg="$stage/NetAudioVS-driver.pkg"
pkgbuild \
    --root "$stage_app" \
    --component-plist "$app_plist" \
    --identifier "org.netaudiovs.app.pkg" \
    --version "$version" \
    --install-location "/Applications" \
    "$app_pkg"

pkgbuild \
    --root "$stage_drv" \
    --component-plist "$drv_plist" \
    --scripts "$here/scripts" \
    --identifier "org.netaudiovs.driver.pkg" \
    --version "$version" \
    --install-location "/Library/Audio/Plug-Ins/HAL" \
    "$drv_pkg"

out_pkg="$dist_dir/NetAudioVS-v${version}-macOS.pkg"
rm -f "$out_pkg"

productbuild \
    --package "$app_pkg" \
    --package "$drv_pkg" \
    "$out_pkg"

echo "Built macOS installer package: $out_pkg"
