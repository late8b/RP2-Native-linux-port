# Ridge Racer 2 (`UCES-00422`) — Native Port

Standalone native Linux port of **Ridge Racer 2 (Europe, Australia)** (`UCES-00422`), built on the PSPRecomp / Yakumo static recompiler and Vulkan GE renderer. Includes the bonus **Crash Havoc** minigame (press `F7` or open `Esc -> Crash Havoc`).

> **No game data is included.** You must supply your own legally obtained Ridge Racer 2 (`UCES-00422`) PSP UMD `.iso` image. The setup script extracts `PSP_GAME/SYSDIR/BOOT.BIN` from your ISO and recompiles it locally on your machine.

## Supported Disc

- **Title:** Ridge Racer 2 (Europe, Australia)
- **Disc ID:** `UCES-00422` (`UCES00422`)
- **Executable (`PSP_GAME/SYSDIR/BOOT.BIN`):** SHA-256 `a0d5e898cf83db745c6cff22df68035dbd4d8994371715972ae7df5751a881d4`

## Prerequisites (Linux)

You need a C++20 compiler (`g++` or `clang++`), `cmake` (>= 3.20), `ninja` (recommended), `python3`, Vulkan headers/loader, `glslangValidator` (`glslang-tools`), FFmpeg (`libavcodec` + `libavutil`), and SDL3 (if SDL3 is not installed on your system, CMake will automatically download and build SDL3 3.2.10).

### Ubuntu / Debian / Linux Mint

```bash
sudo apt-get update
sudo apt-get install -y \
    build-essential cmake ninja-build pkg-config python3 ccache \
    libvulkan-dev glslang-tools libavcodec-dev libavutil-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev \
    libxi-dev libxss-dev libwayland-dev libxkbcommon-dev \
    libdbus-1-dev libudev-dev libasound2-dev libpulse-dev
```

*(Or run `sudo profiles/rr2/scripts/install_deps.sh` for the X11/Wayland/audio dev libraries needed when building SDL3 from source.)*

### Fedora

```bash
sudo dnf install -y \
    gcc-c++ cmake ninja-build pkgconf-pkg-config python3 ccache \
    vulkan-loader-devel glslang ffmpeg-free-devel SDL3-devel
```

### Arch Linux

```bash
sudo pacman -S --needed \
    base-devel cmake ninja pkgconf python ccache \
    vulkan-headers vulkan-icd-loader glslang ffmpeg sdl3
```

## Quick Start

Run the setup script with the path to your Ridge Racer 2 (`UCES-00422`) `.iso`:

```bash
./setup.sh /path/to/RidgeRacer2.iso
```

Pass `--in-place` to symlink the ISO instead of copying it into `profiles/rr2/game/disc.iso`:

```bash
./setup.sh /path/to/RidgeRacer2.iso --in-place
```

You can also drop your `.iso` into `profiles/rr2/game/` and run `./setup.sh` with no arguments.

Once the build finishes, launch the game with:

```bash
./play.sh
```

### Build Options

- `RR2_JOBS=4 ./setup.sh ...` — parallel compile jobs (default `2`; generated AOT units use significant RAM per job).
- `RR2_FFMPEG=bundled` / `system` / `OFF` — control whether FFmpeg is built locally, taken from `pkg-config`, or disabled.
- `CMAKE_PREFIX_PATH=/path/to/sdl3` — point CMake at a preinstalled SDL3 prefix if you prefer not to fetch SDL3.

## Controls & Features

- **`Esc`**: Open the in-game overlay menu (video, audio, controls, saves, Crash Havoc).
- **`F7`**: Toggle the **Crash Havoc** bonus minigame anytime.
- Gamepads and keyboard bindings can be configured under `Esc -> Controls`.

## Manual Build Steps

If you prefer to run CMake manually:

```bash
# 1. Place your ISO at profiles/rr2/game/disc.iso and extract BOOT.BIN:
python3 profiles/rr2/tools/extract_iso.py profiles/rr2/game/disc.iso /tmp/rr2_boot /PSP_GAME/SYSDIR/BOOT.BIN
cp /tmp/rr2_boot/PSP_GAME/SYSDIR/BOOT.BIN profiles/rr2/game/EBOOT.ELF

# 2. Configure, generate AOT C++ units, and build:
cmake -S . -B out/rr2 -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DPSPRECOMP_PROFILE=rr2 -DPSPRECOMP_GENERATED_JOBS=1 -DMHP3RD_FFMPEG=system
profiles/rr2/scripts/generate.sh out/rr2
cmake out/rr2
cmake --build out/rr2 --target RidgeRacer2 -j2

# 3. Play:
./play.sh
```

## Licensing

- The PSPRecomp runtime, recompiler, and host port are licensed under the MIT License (see `LICENSE`).
- Ad hoc networking code under `profiles/rr2/host/adhoc/` is licensed under `GPL-3.0-or-later` with the Classpath exception (see `profiles/rr2/host/adhoc/README.md`).
- Third-party components and provenance are documented in `SOURCE_PROVENANCE.md`.
# RP2-Native-linux-port
# RP2-Native-linux-port
