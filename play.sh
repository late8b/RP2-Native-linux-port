#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
BUILD_DIR="${RR2_BUILD_DIR:-$ROOT_DIR/out/rr2}"
BIN="$BUILD_DIR/bin/RidgeRacer2"

if [[ ! -x "$BIN" ]]; then
    echo "error: RidgeRacer2 binary not found at $BIN" >&2
    echo "Run ./setup.sh /path/to/RidgeRacer2.iso first." >&2
    exit 1
fi

ulimit -s 65536 2>/dev/null || true
exec "$BIN" "$ROOT_DIR/profiles/rr2/game" "$@"
