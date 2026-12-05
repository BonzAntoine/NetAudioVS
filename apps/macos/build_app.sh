#!/bin/bash
# Builds the OpenDVS control app and bundles the daemon CLI inside it.
# Usage: ./build_app.sh [path-to-build-dir-with-opendvs]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
build_dir="${1:-$here/../../build}"
app="$here/OpenDVS.app"

if [[ ! -x "$build_dir/opendvs" ]]; then
    echo "error: $build_dir/opendvs not found; build the CMake project first" >&2
    exit 1
fi

swiftc -O -parse-as-library \
    -framework SwiftUI -framework AppKit \
    -o "$app/Contents/MacOS/OpenDVS" "$here/main.swift"

cp "$build_dir/opendvs" "$app/Contents/Resources/opendvs"
codesign --force --sign - "$app" >/dev/null 2>&1 || true
echo "Built $app"
echo "Run with: open '$app'"
