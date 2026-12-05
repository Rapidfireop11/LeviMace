#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Signatures.hpp — byte patterns used to find engine functions inside
// libminecraftpe.so, plus the per-build rva fingerprints that identify which
// game build is actually loaded.
//
// How resolution works (three layers, in this order):
//   1. pattern scan   — the pattern bytes must match *exactly once* in the
//                       module's executable range; two hits is treated as a
//                       failure (ambiguous anchors are how mods break silently
//                       on a new game version).
//   2. rva fingerprint— the resolved offset-from-module-base must equal the
//                       recorded rva for one of the known build profiles.
//                       This is what distinguishes 1.26.60 from 1.26.62 from
//                       1.26.66; a version string is never trusted.
//   3. known-rva     — if the pattern itself stopped matching (Mojang
//                       recompiled), the recorded rva is still used as a
//                       fallback *only* when the archive for that build has a
//                       verified value, and the hit is logged as "rva".
//
// A build that matches no profile is refused (fail-closed).  The one exception
// is the geometry path (AABB / rotation component reads) which is validated at
// runtime instead: if the AABB of the local player does not look like a player
// box, the bot disables itself rather than acting on garbage.
// ─────────────────────────────────────────────────────────────────────────────

#include <array>
#include <cstddef>
#include <cstdint>

namespace levimace::sig {

enum Id : std::size_t {
  VersionString,
  GameModeAttack,
  ActorFetchNearbyActorsSorted,
  ActorIsPlayer,
  LocalPlayerApplyTurnDelta,
  BlockSourceIsSolidBlockingBlock,
  NormalTick,
  Count,
};

struct Definition {
  Id id;
  const char *name;
  const char *pattern;
  bool required;
};

// The patterns below are 40+ bytes of the function prologue.  They are long on
// purpose: a short prologue (`stp x29,x30,...`) matches hundreds of functions
// and would anchor to the wrong one after any rebuild.
inline constexpr std::array<Definition, Count> kDefinitions{{
    {Id::VersionString, "VersionString",
     "FF 03 01 D1 FD 7B 02 A9 F4 4F 03 A9 FD 83 00 91 54 D0 3B D5 F3 03 08 AA 88 16 40 F9 A8 83 1F F8 E8 03 00 91 AC FF FF 97 C2 4B F9 B0 42 E4 31 91",
     /*required=*/false},

    {Id::GameModeAttack, "GameModeAttack",
     "FF 43 07 D1 FD 7B 18 A9 FC CB 00 F9 F8 5F 1A A9 F6 57 1B A9 F4 4F 1C A9 FD 03 06 91 58 D0 3B D5 F3 03 00 AA F4 03 03 AA 08 17 40 F9 F5 03 02 2A",
     /*required=*/true},

    {Id::ActorFetchNearbyActorsSorted, "ActorFetchNearbyActorsSorted",
     "FF 83 03 D1 FD 7B 08 A9 FC 6F 09 A9 FA 67 0A A9 F8 5F 0B A9 F6 57 0C A9 F4 4F 0D A9 FD 03 02 91 5B D0 3B D5 F3 03 08 AA F5 03 02 2A 68 17 40 F9",
     /*required=*/true},

    {Id::ActorIsPlayer, "ActorIsPlayer",
     "09 08 40 F9 EA B1 84 52 AA 2B BF 72 2B A1 43 A9 08 01 0B CB 08 FD 43 D3 08 05 00 51 0C 01 0A 8A 08 18 40 B9 6B 0D 0C 8B 2C 29 40 F9 6B 01 40 F9 7F 05 00 B1 40 03 00 54 8B 15 0B 8B 6D 09 40 B9",
     /*required=*/true},

    {Id::LocalPlayerApplyTurnDelta, "LocalPlayerApplyTurnDelta",
     "FF C3 02 D1 E8 33 00 FD FD 7B 07 A9 F8 5F 08 A9 F6 57 09 A9 F4 4F 0A A9 FD C3 01 91 56 D0 3B D5 F3 03 00 AA F4 03 01 AA C8 16 40 F9 A8 83 1E F8 00 54 46 F9 08 00 40 F9 09 F9 42 F9 E8 83 00 91",
     /*required=*/true},

    {Id::BlockSourceIsSolidBlockingBlock, "BlockSourceIsSolidBlockingBlock",
     "09 00 40 F9 23 08 40 B9 28 08 40 29 24 DD 40 F9 E1 03 08 2A 80 00 1F D6 FF 03 01 D1 FD 7B 02 A9",
     /*required=*/false},

    {Id::NormalTick, "NormalTick",
     "E8 0F 19 FC FD 7B 01 A9 FC 6F 02 A9 FA 67 03 A9 F8 5F 04 A9 F6 57 05 A9 F4 4F 06 A9 FD 43 00 91 FF C3 09 D1 54 D0 3B D5 F3 03 00 AA 88 16 40 F9",
     /*required=*/true},
}};

// ── build profiles ──────────────────────────────────────────────────────────
//
// rva == offset from the start of the mapped libminecraftpe.so image, which is
// stable for a given build regardless of where the loader placed it.
struct BuildEntry {
  Id id;
  std::uintptr_t rva;
};

struct BuildProfile {
  const char *name;
  // GameMode / SurvivalMode vtables, resolved from RTTI:
  //   typeinfo("GameMode") -> .rela.dyn RELATIVE relocation -> vptr
  // Used only to report which mode the local player is in.
  std::uintptr_t gameModeVtable;
  std::uintptr_t survivalModeVtable;
  BuildEntry entries[8];

  [[nodiscard]] constexpr std::uintptr_t rvaOf(Id id) const {
    for (const auto &e : entries) {
      if (e.id == id) return e.rva;
    }
    return 0;
  }
};

inline constexpr std::array<BuildProfile, 3> kBuildProfiles{{
    // ── Minecraft 1.26.60.4 ────────────────────────────────────────────────
    {"1.26.60.4", 0x13d227d0, 0x13d22900,
     {
         {Id::VersionString, 0xfaff884},
         {Id::GameModeAttack, 0x1009cba4},
         {Id::ActorFetchNearbyActorsSorted, 0xfdb3228},
         {Id::ActorIsPlayer, 0xfd8e120},
         {Id::LocalPlayerApplyTurnDelta, 0xaf5fd50},
         {Id::BlockSourceIsSolidBlockingBlock, 0x1037352c},
         {Id::NormalTick, 0xaf5e460},
         {Id::Count, 0},
     }},

    // ── Minecraft 1.26.62.1 ────────────────────────────────────────────────
    {"1.26.62.1", 0x13d22e28, 0x13d22f58,
     {
         {Id::VersionString, 0}, // pattern no longer matches on this build
         {Id::GameModeAttack, 0x1009d290},
         {Id::ActorFetchNearbyActorsSorted, 0xfdb3914},
         {Id::ActorIsPlayer, 0xfd8e80c},
         {Id::LocalPlayerApplyTurnDelta, 0xaf60090},
         {Id::BlockSourceIsSolidBlockingBlock, 0x10373c18},
         {Id::NormalTick, 0xaf5e7a0},
         {Id::Count, 0},
     }},

    // ── Minecraft 1.26.66 ──────────────────────────────────────────────────
    {"1.26.66", 0x13d23360, 0x13d23490,
     {
         {Id::VersionString, 0},
         {Id::GameModeAttack, 0x1009d7d8},
         {Id::ActorFetchNearbyActorsSorted, 0xfdb3e5c},
         {Id::ActorIsPlayer, 0xfd8ed54},
         {Id::LocalPlayerApplyTurnDelta, 0xaf60400},
         {Id::BlockSourceIsSolidBlockingBlock, 0x10374160},
         {Id::NormalTick, 0xaf5eb10},
         {Id::Count, 0},
     }},
}};

} // namespace levimace::sig
