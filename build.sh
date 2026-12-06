#!/bin/bash
# Builds "LT MangoHud Windows Setup.exe" on Ubuntu 24.04 (cross-compile, MinGW).
# Usage: ./build.sh            (from the folder containing fork/ and installer/)
set -euo pipefail
cd "$(dirname "$0")"
ROOT="$PWD"

# 1) Tools
sudo DEBIAN_FRONTEND=noninteractive apt-get update -q
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -q mingw-w64 glslang-tools nsis ninja-build python3-mako p7zip-full curl
pip install --break-system-packages -q meson mako

# 2) Intel Graphics Control Library header. It is under the Intel Software
#    License Agreement (not MIT), so it is not stored in this repository but
#    downloaded from Intel's repository at a fixed commit.
IGCL_COMMIT=1db55c364b15649427a71a05d950ab9c1eaf9a07
IGCL_H="$ROOT/fork/include/thirdparty/igcl_api.h"
if [ ! -f "$IGCL_H" ]; then
  mkdir -p "$(dirname "$IGCL_H")"
  curl -fsSL -o "$IGCL_H" \
    "https://raw.githubusercontent.com/intel/drivers.gpu.control-library/$IGCL_COMMIT/include/igcl_api.h"
fi

# 3) Build the app (64-bit only). The subproject sources (imgui, implot, spdlog,
#    MinHook, Vulkan headers) are stored in fork/subprojects.
cd "$ROOT/fork"
if [ ! -d build64 ]; then
  meson setup build64 --cross-file mingw64.txt --buildtype=release -Dtests=disabled
fi
ninja -C build64 src/LTMangoHudWindows.exe

# 4) Package
cd "$ROOT/installer"
cp "$ROOT/fork/build64/src/LTMangoHudWindows.exe" .
x86_64-w64-mingw32-strip LTMangoHudWindows.exe
makensis -V2 installer.nsi
ls -la "LT MangoHud Windows Setup.exe"
