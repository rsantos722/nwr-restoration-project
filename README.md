# nwr-restoration-project

Project to make the 2001 build of **NASCAR Web Racing** from the EA Sports Online Demo Disc playable again. This project is still in its early stages, and nothing is playable at the moment.

No original game files are in this repository. You must provide a copy of the EA Sports Online Demo Disc (CRC:555f4693 
MD5: a9732b61a5f86562d0c7a2440bd725b7 SHA1: 97e306b251e2525a42f4c19eb5583bd875f41fbd).

See [docs/original.md](docs/original.md) for reverse-engineering notes on the original binaries, registry keys, launch parameters, and unparsed formats.

## Build & Test

Requires CMake 3.24+, a C++20 compiler, and optionally `libjpeg(-turbo)` and `SDL3` (`brew install cmake ninja jpeg-turbo sdl3` on macOS).

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

`nwr-tests` checks every track if game data is at `unpacked/NASCAR/NASCARHiQ/data` or `NWR_DATA_DIR` is set.

## Tools

```sh
# Extract game files from a disc image (.bin/) into unpacked/ (needs unshield)
tools/extract_disc.py /path/to/eacom_classics.bin

# Inspect .grd / .jpc / .jpm files
build/nwr-dump $DATA/track/atl.grd $DATA/track/atl.jpc $DATA/cflag.jpm

# Fly around a track (W/S/A/D, Q/E, arrows, Shift; P prints camera)
build/nwr-trackview --data $DATA --track BRI

# Render one frame to BMP without a window
build/nwr-trackview --data $DATA --track ATL --shot atl.bmp
```

`$DATA` is the `NASCAR/NASCARHiQ/data` directory. Track codes: `ATL` `BRI` `DAR` `LAS` `MAR` `PHO` `POC` `SEA` `TAL` `WAT`.
