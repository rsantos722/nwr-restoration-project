#!/bin/sh
# Build the native front end with mingw-w64 into build-shell/.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build-shell
${CROSS:-i686-w64-mingw32-gcc} -O2 -Wall -municode -mwindows -o build-shell/shell.exe tools/shell/shell.c \
    -lcomctl32 -lshell32 -luser32 -lgdi32 -ladvapi32 -lws2_32 -lgdiplus
echo "built build-shell/shell.exe"
