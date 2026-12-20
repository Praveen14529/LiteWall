#!/usr/bin/env bash
# Cross-compiles LiteWall.exe on Linux / WSL / CI.
#   sudo apt install g++-mingw-w64-x86-64-posix curl
#   ./scripts/build.sh          ->  dist/LiteWall.exe
set -euo pipefail
cd "$(dirname "$0")/.."

# Pinned copy of the Media Foundation "Media Engine" header from mingw-w64
# (not bundled in this repo; downloaded once and verified by SHA-256).
HDR_COMMIT="d3ebccee8801867aaeb0fe8c0e813945392718e1"
HDR_SHA256="2b2cc626b6e491919f71de919a1eb9948383e3309a54996c4bfb62dfd8de01c2"
HDR_URL="https://raw.githubusercontent.com/mingw-w64/mingw-w64/${HDR_COMMIT}/mingw-w64-headers/include/mfmediaengine.h"

mkdir -p third_party dist
if ! echo "${HDR_SHA256}  third_party/mfmediaengine.h" | sha256sum -c --status 2>/dev/null; then
  echo "Downloading mfmediaengine.h (pinned commit ${HDR_COMMIT:0:10})..."
  curl -fsSL "$HDR_URL" -o third_party/mfmediaengine.h
  echo "${HDR_SHA256}  third_party/mfmediaengine.h" | sha256sum -c -
fi

CXX=x86_64-w64-mingw32-g++-posix
RC=x86_64-w64-mingw32-windres

$RC src/app.rc -O coff -o dist/app.res
$CXX -std=c++17 -Os -s -fno-exceptions -fno-rtti -fno-threadsafe-statics \
  -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -static -static-libgcc -static-libstdc++ -mwindows -municode \
  -Wall -Wextra -Wno-unused-parameter -Wno-cast-function-type \
  -Ithird_party src/litewall.cpp dist/app.res -o dist/LiteWall.exe \
  -lmfplat -lole32 -loleaut32 -luuid -lshell32 -lshlwapi -lcomdlg32 \
  -luser32 -ladvapi32 -lgdi32 -lmsimg32 -ldwmapi
rm -f dist/app.res
echo "Built: $(ls -la dist/LiteWall.exe | awk '{print $5" bytes"}')"
sha256sum dist/LiteWall.exe
