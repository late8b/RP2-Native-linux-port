#pragma once

// Identity of the one release this profile supports. The hashes match
// config/mhp3rd_npjb40001.toml and the profile README.
namespace mhp3rd::install {

// DISC_ID in PSP_GAME/PARAM.SFO.
inline constexpr const char *kDiscId = "UCES00422";
inline constexpr const char *kDiscIdDisplay = "UCES-00422";
inline constexpr const char *kGameTitle = "Ridge Racer 2";

inline constexpr const char *kExecutablePathOnDisc = "PSP_GAME/SYSDIR/BOOT.BIN";
inline constexpr const char *kParamSfoPathOnDisc = "PSP_GAME/PARAM.SFO";

// SHA-256 of PSP_GAME/SYSDIR/EBOOT.BIN as it is on the disc.
inline constexpr const char *kEncryptedExecutableSha256 =
    "b7e6d4676df838a5326d835e0cb77a7377d454960f352e66f9fe50cde9996981";
// SHA-256 of the executable the recompiled code was generated from (BOOT.BIN).
inline constexpr const char *kExecutableSha256 = "a0d5e898cf83db745c6cff22df68035dbd4d8994371715972ae7df5751a881d4";

} // namespace mhp3rd::install
