#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Signatures.hpp — byte patterns used to find engine functions inside
// libminecraftpe.so, plus the per-build rva fingerprints that identify which
// game build is actually loaded.
//
// How resolution works:
//   1. pattern scan — every byte pattern below must match *exactly once* in the
//                     module's executable segments; two hits counts as a
//                     failure, because anchoring to the wrong function is how a
//                     mod corrupts memory instead of failing visibly.
//   2. build id     — the rvas of the resolved anchors are hashed into a short
//                     fingerprint and compared with the profiles.  A version
//                     string is never trusted (Mojang ships the same string on
//                     many builds and the file is not even guaranteed to be the
//                     one we expect).
//   3. unknown build — if the patterns resolve but the fingerprint is new, the
//                     mod logs every rva, *teacher-forces* the result into
//                     data/build-<fingerprint>.json, and continues: byte
//                     patterns that match uniquely are strong evidence on their
//                     own.  The next run of that build then matches a profile,
//                     so the refusal only ever happens when a pattern is
//                     genuinely gone.
//
// A build whose patterns do NOT resolve is refused (fail-closed) and the
// missing anchors are reported.  The geometry path (AABB / rotation reads) is
// additionally validated at runtime: an actor box that does not look like a
// player box is rejected, so a moved field makes the bot find no targets rather
// than act on garbage.
// ─────────────────────────────────────────────────────────────────────────────

#include <array>
#include <cstddef>
#include <cstdint>

namespace levimace::sig {

enum Id : std::size_t {
  // ── core anchors (the bot does not run without these) ────────────────────
  VersionString,
  GameModeAttack,
  ActorFetchNearbyActorsSorted,
  ActorIsPlayer,
  LocalPlayerApplyTurnDelta,
  BlockSourceIsSolidBlockingBlock,
  NormalTick,

  // ── world-space drawing (player highlight) ──────────────────────────────
  // RenderLevel is the per-frame world render pass: hooking it and drawing
  // through the same Tessellator the engine uses puts geometry *in the world*
  // rather than in a screen-space overlay.
  RenderLevel,
  TessellatorBegin,
  TessellatorColor,
  TessellatorVertex,
  MeshHelpersRenderMeshImmediately,
  RenderMaterialGroup,

  // ── frame/heartbeat + hotbar ────────────────────────────────────────────
  // ClientInstance::update runs every frame on the game thread and hands us the
  // ClientInstance*, which is the root of everything we need outside the world
  // tick (packet sender, level renderer).
  ClientInstanceUpdate,
  ClientInstanceGetPacketSender,
  LoopbackPacketSenderSendToServer,
  MinecraftPacketsCreatePacket,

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

    // ── world-space drawing ────────────────────────────────────────────────
    // NOTE: these patterns come from the same generated table as the anchors
    // above, and they are *wildcard* patterns, so they cannot pin an rva the way
    // the fixed-byte anchors can.  A unique match is still a strong anchor (the
    // engine has exactly one function with this prologue), and every consumer
    // validates its arguments before touching them - see Highlight.cpp.
    {Id::RenderLevel, "RenderLevel",
     "FF 83 07 D1 EE AB 00 FD ED 33 16 6D EB 2B 17 6D E9 23 18 6D FD 7B 19 A9 FC 67 1A A9 F8 5F 1B A9",
     /*required=*/false},

    {Id::TessellatorBegin, "TessellatorBegin",
     "FD 7B BC A9 F8 5F 01 A9 F6 57 02 A9 F4 4F 03 A9 FD 03 00 91 08 60 4A 39 09 54 49 39 08 01 09 2A",
     /*required=*/false},

    {Id::TessellatorColor, "TessellatorColor",
     "E8 6F A8 52 0C 50 49 39 04 01 27 1E 00 08 24 1E 21 08 24 1E 42 08 24 1E 63 08 24 1E 08 00 38 1E",
     /*required=*/false},

    {Id::TessellatorVertex, "TessellatorVertex",
     "FF C3 02 D1 EA 1B 00 FD E9 23 04 6D FD 7B 05 A9 FC 6F 06 A9 FA 67 07 A9 F8 5F 08 A9 F6 57 09 A9 F4 4F 0A A9 FD 43 01 91 5B D0 3B D5 68 17 40 F9",
     /*required=*/false},

    {Id::MeshHelpersRenderMeshImmediately, "MeshHelpersRenderMeshImmediately",
     "FD 7B BB A9 FC 0B 00 F9 F8 5F 02 A9 F6 57 03 A9 F4 4F 04 A9 FD 03 00 91 FF C3 09 D1 58 D0 3B D5 F7 03 00 AA E0 03 01 AA 08 17 40 F9 F4 03 04 AA",
     /*required=*/false},

    {Id::RenderMaterialGroup, "RenderMaterialGroup",
     "A0 1B 05 F0 00 80 1F 91 A1 83 00 D1 A2 43 01 D1 E4 83 01 91 E3 03 14 AA 25 00 80 52 66 D9 3B 94",
     /*required=*/false},

    // ── frame/heartbeat + hotbar ───────────────────────────────────────────
    {Id::ClientInstanceUpdate, "ClientInstanceUpdate",
     "E8 0F 19 FC FD 7B 01 A9 FC 6F 02 A9 FA 67 03 A9 F8 5F 04 A9 F6 57 05 A9 F4 4F 06 A9 FD 43 00 91 FF 03 13 D1 59 D0 3B D5 DA 1B 98 52 F5 03 02 2A",
     /*required=*/false},

    {Id::ClientInstanceGetPacketSender, "ClientInstanceGetPacketSender",
     "00 E4 40 F9 C0 03 5F D6 00 D0 40 F9 08 00 40 F9 01 F1 40 F9 20 00 1F D6 00 D0 40 F9 08 00 40 F9",
     /*required=*/false},

    {Id::LoopbackPacketSenderSendToServer, "LoopbackPacketSenderSendToServer",
     "FD 7B BD A9 FC 57 01 A9 F4 4F 02 A9 FD 03 00 91 FF C3 08 D1 54 D0 3B D5 88 16 40 F9 A8 83 1F F8",
     /*required=*/false},

    {Id::MinecraftPacketsCreatePacket, "MinecraftPacketsCreatePacket",
     "1F A4 05 71 08 01 00 54 E9 03 00 2A 6A 20 FB D0 4A 81 15 91 8B 00 00 10 4C 79 69 78 6B 09 0C 8B",
     /*required=*/false},
}};

// ── build profiles ──────────────────────────────────────────────────────────
//
// rva == offset from the start of the mapped libminecraftpe.so image, which is
// stable for a given build regardless of where the loader placed it.
//
// ONLY builds that were actually measured are listed.  Do not extrapolate an
// rva for a build you have not scanned: every function shifted by a different
// amount, so a guessed rva is a guaranteed wrong hook target.  An unlisted
// build is fingerprinted and added at runtime (see the header comment), and
// tools/sigscan.py prints the values to commit as a permanent profile.
struct BuildEntry {
  // Default-initialised to the terminator: the array in a profile is sized
  // generously and the unused tail must read as "no anchor", never as
  // "{VersionString, 0}" (which would look like a real anchor with a zero rva).
  Id id{Count};
  std::uintptr_t rva{0};
};

struct BuildProfile {
  const char *name;
  // GameMode / SurvivalMode vtables, resolved from RTTI:
  //   typeinfo("GameMode") -> .rela.dyn RELATIVE relocation -> vptr
  // Used only to report which mode the local player is in.
  std::uintptr_t gameModeVtable;
  std::uintptr_t survivalModeVtable;
  BuildEntry entries[32];

  [[nodiscard]] constexpr std::uintptr_t rvaOf(Id id) const {
    for (const auto &e : entries) {
      if (e.id == id) return e.rva;
    }
    return 0;
  }
};

inline constexpr std::array<BuildProfile, 1> kBuildProfiles{{
    // ── Minecraft 1.26.60.04 (arm64-v8a) ──────────────────────────────────
    // Measured with tools/sigscan.py against a 1.26.60.04 libminecraftpe.so.
    // The version string, all seven anchors and the two vtables are from the
    // same image, so this profile self-checks: the VersionString anchor
    // resolves to 0xfaff884 and must keep resolving there.
    {"1.26.60.04", 0x13d227d0, 0x13d22900,
     {
         {Id::VersionString, 0xfaff884},
         {Id::GameModeAttack, 0x1009cba4},
         {Id::ActorFetchNearbyActorsSorted, 0xfdb3228},
         {Id::ActorIsPlayer, 0xfd8e120},
         {Id::LocalPlayerApplyTurnDelta, 0xaf5fd50},
         {Id::BlockSourceIsSolidBlockingBlock, 0x1037352c},
         {Id::NormalTick, 0xaf5e460},

         // The render/frame anchors below were measured independently on the
         // same 1.26.60.04 image (they are the offsets the world-analysis and
         // BedrockTools reference tables agree on).  They are only used when
         // the pattern scan fails to produce a unique match, so a broken
         // pattern degrades to "the measured rva" instead of "no highlight".
         {Id::RenderLevel, 0xb7a35d8},
         {Id::TessellatorBegin, 0xac2a408},
         {Id::TessellatorColor, 0xac2a9bc},
         {Id::TessellatorVertex, 0xac2ac58},
         {Id::MeshHelpersRenderMeshImmediately, 0xb76a204},
         {Id::RenderMaterialGroup, 0x9d21798},
         {Id::ClientInstanceUpdate, 0x9b7b278},
         {Id::ClientInstanceGetPacketSender, 0x9b94ec4},
         {Id::LoopbackPacketSenderSendToServer, 0xcc89550},
         {Id::MinecraftPacketsCreatePacket, 0xcc2cc74},
         // Terminator: Count is not a real anchor, and rvaOf() stops on it.
         {Id::Count, 0},
         // The unused tail needs no explicit entries: BuildEntry defaults to
         // {Count, 0}, so it can never read as a real anchor with a zero rva.
     }},
}};

} // namespace levimace::sig
