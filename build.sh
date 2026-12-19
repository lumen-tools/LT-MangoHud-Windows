#!/bin/bash
# Builds "LT MangoHud Windows Setup.exe" on Ubuntu 24.04 (cross-compile, MinGW).
# Usage: ./build.sh            (from the folder containing fork/ and installer/)
set -euo pipefail
cd "$(dirname "$0")"
ROOT="$PWD"

# 1) Tools
sudo DEBIAN_FRONTEND=noninteractive apt-get update -q
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -q mingw-w64 glslang-tools nsis ninja-build python3-mako p7zip-full curl osslsigncode openssl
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
ninja -C build64 src/LTMangoHudWindows.exe src/LTMangoHudStart.exe

# 4) Package
cd "$ROOT/installer"
cp "$ROOT/fork/build64/src/LTMangoHudWindows.exe" "$ROOT/fork/build64/src/LTMangoHudStart.exe" .
x86_64-w64-mingw32-strip LTMangoHudWindows.exe LTMangoHudStart.exe

# 5) Sign (UIAccess: the overlay above full screen games needs a signed program whose certificate Windows trusts).
#    Every build makes its own certificate, signs with it and deletes the private key; only the public certificate
#    goes into the setup, which adds it to the trusted certificates (replacing an earlier version's).
KEYDIR=$(mktemp -d)
# Not a CA certificate (basicConstraints CA:FALSE): openssl makes a CA certificate by default, and Windows rejects a
# CA certificate as the signer of a program ("basic constraint extension not observed") and refuses UIAccess.
openssl req -x509 -newkey rsa:3072 -nodes -days 7300 -subj "/CN=LT MangoHud Windows local signing (lumen-tools)" \
  -addext "basicConstraints=critical,CA:FALSE" \
  -addext "extendedKeyUsage=codeSigning" -addext "keyUsage=digitalSignature" \
  -keyout "$KEYDIR/key.pem" -out "$KEYDIR/cert.pem" 2>/dev/null
openssl x509 -in "$KEYDIR/cert.pem" -outform der -out LT-MangoHud-signing.cer
for f in LTMangoHudWindows.exe LTMangoHudStart.exe; do
  osslsigncode sign -certs "$KEYDIR/cert.pem" -key "$KEYDIR/key.pem" -h sha256 -n "LT MangoHud Windows" -in "$f" -out "$f.signed"
  mv "$f.signed" "$f"
done
rm -rf "$KEYDIR"
makensis -V2 installer.nsi
ls -la "LT MangoHud Windows Setup.exe"
