#!/bin/sh
# Play the original game under Wine.
#
#   tools/wine-host/play.sh [host | join <ip>] [KEY=VALUE ...]
#
# host (default) starts a race and waits for an opponent; join connects to a
# host. KEY=VALUE pairs override the launch parameters below, for example
#   tools/wine-host/play.sh host TRACKNAME=BRI NUMLAPS=10 DRIVERID=9
#
# Requires Wine, i686-w64-mingw32-gcc, and the game extracted to unpacked/.
set -eu
cd "$(dirname "$0")/../.."
ROOT=$(pwd)

MODE=host
case "${1:-}" in
    host) shift ;;
    join) MODE=join; HOSTIP=${2:?usage: play.sh join <ip>}; shift 2 ;;
esac

GAME="$ROOT/unpacked/Registered_NASCAR/NASCARHiQ/eanascrx.dll"
[ -f "$GAME" ] || { echo "missing $GAME; run tools/extract_disc.py first" >&2; exit 1; }
HOST_EXE="$ROOT/build-wine-host/host.exe"
if [ ! -x "$HOST_EXE" ] || [ tools/wine-host/host.c -nt "$HOST_EXE" ]; then
    sh tools/wine-host/build.sh
fi

export WINEPREFIX="$ROOT/out/wine/prefix" WINEDEBUG=-all
[ -d "$WINEPREFIX/drive_c" ] || wineboot -i >/dev/null 2>&1
winpath() { winepath -w "$1" 2>/dev/null; }
for key in 'HKLM\Software\EACom\Update' 'HKLM\Software\Wow6432Node\EACom\Update'; do
    wine reg add "$key\NascarHiQ" /v InstallDirectory /d "$(winpath "$ROOT/unpacked/NASCAR/NASCARHiQ")" /f >/dev/null 2>&1
    wine reg add "$key\GTShare" /v InstallDirectory /d "$(winpath "$ROOT/unpacked/GTShare/GTShare")" /f >/dev/null 2>&1
done

# The engine writes debug.txt/dbgparam.txt to its working directory.
SESSION="$ROOT/out/wine/$MODE"
mkdir -p "$SESSION"
{
    # Defaults; the original setup control produced the same keys.
    # Auth/score URLs point at a closed local port: the dead EA service fails
    # fast; host.exe answers the engine's "Authorization Error" box unseen.
    cat <<EOF
WIDTH=640
HEIGHT=480
TRACKNAME=ATL
DRIVERID=1
DRIVERNAME=Player
NUMLAPS=3
FIELDSIZE=2
DAMAGE=1
DRAWDIST=1
QUALIFY=0
FLATSHADED=0
LEADERBOARD=0
INPUT=0
EAAUTHURL=http://127.0.0.1:9/Authorize
EACONTEXTID=0
EASCOREURL=http://127.0.0.1:9/Score
EASCOREID=0
EOF
    # The engine picks its role from which key is present.
    if [ "$MODE" = host ]; then echo "MASTER=1"; else echo "HOSTIP=$HOSTIP"; fi
    for kv in "$@"; do echo "$kv"; done
} > "$SESSION/params.txt"

cd "$SESSION"
exec wine "$(winpath "$HOST_EXE")" --dll "$(winpath "$GAME")" \
    --params "$(winpath "$SESSION/params.txt")" --title "NASCAR Web Racing ($MODE)"
