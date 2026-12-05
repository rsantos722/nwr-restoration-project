#!/bin/sh
# Build the 32-bit Windows ActiveX host with mingw-w64 into build-wine-host/.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build-wine-host
${CROSS:-i686-w64-mingw32-gcc} -O2 -Wall -mwindows -Itools/common -o build-wine-host/host.exe tools/wine-host/host.c \
    -lole32 -loleaut32 -luuid -ldxguid -luser32 -lgdi32 -ladvapi32 \
    -Wl,--disable-nxcompat  # the 2001 engine runs ATL thunks from the heap; DEP kills it on Windows
echo "built build-wine-host/host.exe"
