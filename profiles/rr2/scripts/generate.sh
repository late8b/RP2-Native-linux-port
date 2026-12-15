#!/usr/bin/env bash
# Analyze the decrypted Ridge Racer 2 ELF and regenerate the AOT corpus.
set -euo pipefail

profile_dir="$(cd "$(dirname "$0")/.." && pwd)"
repo_dir="$(cd "$profile_dir/../.." && pwd)"
build_dir="${1:-$repo_dir/out/rr2}"
elf="$profile_dir/game/EBOOT.ELF"

if [[ ! -f "$elf" ]]; then
    echo "missing $elf; extract PSP_GAME/SYSDIR/BOOT.BIN from your Ridge Racer 2 ISO first" >&2
    exit 1
fi

cmake --build "$build_dir" --target psp_analyze psp_recomp
mkdir -p "$profile_dir/analysis" "$profile_dir/generated"
"$build_dir/psp_analyze" "$elf" "$profile_dir/analysis/report.json"
"$build_dir/psp_recomp" "$elf" --auto "$profile_dir/generated"
