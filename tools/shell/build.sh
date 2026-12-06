#!/bin/sh
# Build the native front end with mingw-w64 into build-shell/.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build-shell
CC=${CROSS:-i686-w64-mingw32-gcc}
# Players must run the same build to race together; the lobby compares this.
VERSION=${NWR_VERSION:-$(git describe --tags --always --dirty 2>/dev/null || echo dev)}
UNSHIELD="
    tools/shell/unshield/component.c
    tools/shell/unshield/converter.c
    tools/shell/unshield/directory.c
    tools/shell/unshield/file.c
    tools/shell/unshield/file_group.c
    tools/shell/unshield/helper.c
    tools/shell/unshield/libunshield.c
    tools/shell/unshield/log.c
    tools/shell/unshield/md5/md5c.c
"
$CC -O2 -Wall -municode -mwindows -Itools/shell/unshield -Itools/common "-DNWR_VERSION=\"$VERSION\"" \
    -o build-shell/shell.exe tools/shell/shell.c tools/shell/extract.c tools/shell/joydlg.c tools/shell/aboutdlg.c $UNSHIELD \
    -Wl,-Bstatic -lz -Wl,-Bdynamic \
    -ldinput -ldxguid -lcomctl32 -lcomdlg32 -lshell32 -luser32 -lgdi32 -ladvapi32 -lws2_32 -lwinhttp -lgdiplus
echo "built build-shell/shell.exe ($VERSION)"
