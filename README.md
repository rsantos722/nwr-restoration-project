# NWR 2000 Restoration

Native preservation project for **NASCAR Web Racing (2000 version)** distributed on the 2001 EA Sports Online Demo Disc.

The unmodified original game engine runs natively on modern Windows (as well as Wine). The game supports solo or two player races over LAN or internet with AI opponents (max field size of 16). This project provides a minimal launcher that replaces the lost online functionality the game needs to run. I have not added any additional features to the game that were not already included apart from the two unused car skins, all the launcher does is wire up the ability to actually launch it.

No original game files are included in this repository or in releases. You must provide the EA Sports Online Demo Disc image, which the launcher will extract (`CRC:555f4693` / `MD5:a9732b61a5f86562d0c7a2440bd725b7`).

![Launcher](docs/launcher.png)

![Gameplay](docs/gameplay.png)

See [docs/original.md](docs/original.md) for reverse-engineering notes on the original binaries, registry keys, launch parameters, and file formats.

## Playing (Windows)

1. Download and extract the [latest release](https://github.com/rsantos722/nwr-restoration-project/releases) zip.
2. Run `shell.exe`. On first launch, select your EA Sports Online Demo Disc image (`.bin`, `.cue`, or `.iso`) or `data1.cab` from a mounted disc to extract the game files once.

To update, replace `shell.exe` and `host.exe` with the new ones; your extracted files and settings are kept. **File → Reinstall game files...** extracts the disc again, which repairs a damaged install and adds files that newer versions extract (such as the original EA window icons).

Windows may show a **SmartScreen** warning on first run because the binaries are unsigned (**More info → Run anyway**), and a **Windows Defender Firewall** prompt because the launcher listens for LAN games/rooms (UDP 28100, TCP 28101) and the game engine opens UDP 10000 for peer-to-peer racing. No administrator privileges are required.

### Multiplayer

- **LAN:** hosted games appear in the lobby list automatically (UDP 28100).
- **Online via VPN (easiest):** use Tailscale, ZeroTier, or similar; enter the host's VPN IP in **IP or hostname** and click **Join**.
- **Online direct:** hosting attempts UPnP forwarding for **TCP 28101** and **UDP 10000** and prints the public IP in the room log. If UPnP is unavailable, forward those two ports manually on the host's router.

### Building from Source

Requires mingw-w64 (`i686-w64-mingw32-gcc` and `zlib`):

```sh
sh tools/wine-host/build.sh
sh tools/shell/build.sh
```

Run `build-shell\shell.exe` (pass `--debug` for engine `debug.txt`/`dbgparam.txt` logs). For CLI launches or Wine/macOS, see `tools/wine-host/play.ps1` and `tools/wine-host/play.sh`.

## Format Tools & Track Viewer

Requires CMake 3.24+, a C++20 compiler, and optionally `libjpeg(-turbo)` and `SDL3` (`brew install cmake ninja jpeg-turbo sdl3` on macOS).

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

`nwr-tests` checks every track if game data is at `unpacked/NASCAR/NASCARHiQ/data` or `NWR_DATA_DIR` is set.

```sh
# Inspect .grd / .jpc / .jpm files
build/nwr-dump $DATA/track/atl.grd $DATA/track/atl.jpc $DATA/cflag.jpm

# Fly around a track (W/S/A/D, Q/E, arrows, Shift; P prints camera)
build/nwr-trackview --data $DATA --track BRI

# Render one frame to BMP without a window
build/nwr-trackview --data $DATA --track ATL --shot atl.bmp
```
