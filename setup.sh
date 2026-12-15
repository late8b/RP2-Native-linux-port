#!/usr/bin/env bash
# One-command setup, AOT recompilation, and build for Ridge Racer 2 (UCES-00422).
#
# Usage:
#   ./setup.sh /path/to/RidgeRacer2.iso [--in-place]
#   ./setup.sh                           # auto-detects an .iso placed in profiles/rr2/game/
#
# Environment overrides:
#   RR2_BUILD_DIR   Build directory (default: out/rr2)
#   RR2_JOBS        Parallel build jobs (default: 2)
#   RR2_FFMPEG      bundled | system | OFF (default: system if libavcodec/libavutil found, else bundled)
#   CMAKE_PREFIX_PATH  Optional prefix containing preinstalled SDL3
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROFILE_DIR="$ROOT_DIR/profiles/rr2"
GAME_DIR="$PROFILE_DIR/game"
BUILD_DIR="${RR2_BUILD_DIR:-$ROOT_DIR/out/rr2}"
JOBS="${RR2_JOBS:-2}"
EXPECTED_SHA256="a0d5e898cf83db745c6cff22df68035dbd4d8994371715972ae7df5751a881d4"

ISO_ARG=""
IN_PLACE=0

for arg in "$@"; do
    case "$arg" in
        --in-place)
            IN_PLACE=1
            ;;
        -h|--help)
            sed -n '2,12p' "$0" | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        -*)
            echo "error: unknown option: $arg" >&2
            exit 2
            ;;
        *)
            if [[ -n "$ISO_ARG" ]]; then
                echo "error: unexpected extra argument: $arg" >&2
                exit 2
            fi
            ISO_ARG="$arg"
            ;;
    esac
done

# 1. Locate the user's Ridge Racer 2 (UCES-00422) ISO image
mkdir -p "$GAME_DIR"
DISC_ISO="$GAME_DIR/disc.iso"

if [[ -n "$ISO_ARG" ]]; then
    if [[ ! -f "$ISO_ARG" ]]; then
        echo "error: ISO file not found: $ISO_ARG" >&2
        exit 1
    fi
    ISO_ABS="$(cd "$(dirname "$ISO_ARG")" && pwd)/$(basename "$ISO_ARG")"
    if [[ "$IN_PLACE" -eq 1 ]]; then
        ln -sfn "$ISO_ABS" "$DISC_ISO"
    else
        if [[ "$(python3 -c 'import os,sys; print(os.path.realpath(sys.argv[1]))' "$ISO_ABS")" != \
              "$(python3 -c 'import os,sys; print(os.path.realpath(sys.argv[1]))' "$DISC_ISO")" ]]; then
            echo "[1/5] Copying ISO to profiles/rr2/game/disc.iso (pass --in-place to symlink instead)..."
            cp -f "$ISO_ABS" "$DISC_ISO"
        fi
    fi
elif [[ ! -e "$DISC_ISO" ]]; then
    shopt -s nullglob
    candidates=("$GAME_DIR"/*.iso "$GAME_DIR"/*.ISO)
    shopt -u nullglob
    if [[ ${#candidates[@]} -eq 1 ]]; then
        ln -sfn "$(basename "${candidates[0]}")" "$DISC_ISO"
    elif [[ ${#candidates[@]} -gt 1 ]]; then
        echo "error: multiple .iso files found in $GAME_DIR; pass the desired ISO path explicitly." >&2
        exit 1
    else
        echo "error: no Ridge Racer 2 (UCES-00422) ISO found." >&2
        echo "Usage: ./setup.sh /path/to/RidgeRacer2.iso [--in-place]" >&2
        echo "   or place your .iso in profiles/rr2/game/ and re-run ./setup.sh" >&2
        exit 1
    fi
fi

# 2. Extract PSP_GAME/SYSDIR/BOOT.BIN -> profiles/rr2/game/EBOOT.ELF
EBOOT_ELF="$GAME_DIR/EBOOT.ELF"
echo "[2/5] Extracting PSP_GAME/SYSDIR/BOOT.BIN from ISO..."
TMP_EXTRACT="$(mktemp -d)"
trap 'rm -rf "$TMP_EXTRACT"' EXIT
python3 "$PROFILE_DIR/tools/extract_iso.py" "$DISC_ISO" "$TMP_EXTRACT" "/PSP_GAME/SYSDIR/BOOT.BIN"
if [[ ! -f "$TMP_EXTRACT/PSP_GAME/SYSDIR/BOOT.BIN" ]]; then
    echo "error: PSP_GAME/SYSDIR/BOOT.BIN was not found inside the ISO." >&2
    exit 1
fi
cp -f "$TMP_EXTRACT/PSP_GAME/SYSDIR/BOOT.BIN" "$EBOOT_ELF"

ACTUAL_SHA256="$(python3 -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$EBOOT_ELF")"
if [[ "$ACTUAL_SHA256" != "$EXPECTED_SHA256" ]]; then
    echo "error: EBOOT.ELF SHA-256 mismatch!" >&2
    echo "  expected: $EXPECTED_SHA256 (Ridge Racer 2 Europe/Australia, UCES-00422)" >&2
    echo "  actual:   $ACTUAL_SHA256" >&2
    rm -f "$EBOOT_ELF"
    exit 1
fi
echo "      Verified UCES-00422 executable ($ACTUAL_SHA256)"

# 3. Configure CMake
echo "[3/5] Configuring CMake in $BUILD_DIR..."
CMAKE_ARGS=(
    -S "$ROOT_DIR"
    -B "$BUILD_DIR"
    -DCMAKE_BUILD_TYPE=Release
    -DPSPRECOMP_PROFILE=rr2
    -DPSPRECOMP_BUILD_TESTS=OFF
    -DPSPRECOMP_GENERATED_JOBS=1
)

if command -v ninja >/dev/null 2>&1; then
    CMAKE_ARGS+=(-G Ninja)
fi

if [[ -n "${RR2_FFMPEG:-}" ]]; then
    CMAKE_ARGS+=("-DMHP3RD_FFMPEG=$RR2_FFMPEG")
elif command -v pkg-config >/dev/null 2>&1 && pkg-config --exists libavcodec libavutil; then
    CMAKE_ARGS+=(-DMHP3RD_FFMPEG=system)
else
    CMAKE_ARGS+=(-DMHP3RD_FFMPEG=bundled)
fi

cmake "${CMAKE_ARGS[@]}"

# 4. Run AOT analysis and C++ code generation from the user's EBOOT.ELF
echo "[4/5] Analyzing and recompiling Ridge Racer 2 ELF to C++..."
"$PROFILE_DIR/scripts/generate.sh" "$BUILD_DIR"

# 5. Reconfigure so CMake picks up generated/*.cpp and build the native binary
echo "[5/5] Building RidgeRacer2 (this may take several minutes on the first build)..."
cmake "$BUILD_DIR"
cmake --build "$BUILD_DIR" --target RidgeRacer2 -j"$JOBS"

echo ""
echo "Build complete! Launch the game with:"
echo "  ./play.sh"
