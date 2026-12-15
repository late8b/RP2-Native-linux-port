# Ridge Racer 2 (`UCES-00422`) Profile

Native Linux port profile for **Ridge Racer 2 (Europe, Australia)** (`UCES-00422`) built on PSPRecomp / Yakumo.

## Supported Executable

- **Disc ID:** `UCES00422` (`UCES-00422`)
- **Module:** `RRPSP` v1.1 (monolithic relocatable PSP PRX, no code overlays, 32 MiB guest RAM)
- **Executable on disc:** `PSP_GAME/SYSDIR/BOOT.BIN` (unencrypted ELF)
- **Expected SHA-256 (`EBOOT.ELF`):** `a0d5e898cf83db745c6cff22df68035dbd4d8994371715972ae7df5751a881d4`
- **Entry:** `0x08804128` (`gp = 0x08A04480`)

## Local Setup

1. Place your Ridge Racer 2 (`UCES-00422`) `.iso` in `profiles/rr2/game/` and symlink it to `profiles/rr2/game/disc.iso`.
2. Extract `PSP_GAME/SYSDIR/BOOT.BIN` from the ISO to `profiles/rr2/game/EBOOT.ELF`.
3. Configure and build:

```bash
cmake -S . -B out/rr2 -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DPSPRECOMP_PROFILE=rr2 -DPSPRECOMP_GENERATED_JOBS=1
profiles/rr2/scripts/generate.sh out/rr2
cmake -S . -B out/rr2
cmake --build out/rr2 --target RidgeRacer2 -j2
ulimit -s 65536 && out/rr2/bin/RidgeRacer2
```
