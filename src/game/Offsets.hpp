#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Offsets.hpp — field offsets inside libminecraftpe.so structures.
//
// IMPORTANT: these are *not* guessed.  Each block carries the evidence that
// produced it, and the ones marked VERIFIED were confirmed two independent
// ways on a shipping Android build.  If you update this file for a new
// Minecraft version, update the evidence comment in the same commit.
//
// Two independent sources agree on the 1.26.6x layout:
//   1. Disassembly of the engine functions we anchor to (the nearby-actor
//      fetch routine reads the AABB component with `ldr x8,[x0,#0x230]` and
//      then `ldp s0,s3,[x8]` / `ldp s5,s6,[x8,#8]` / `[x8,#0x10]`).
//   2. The offset tables that ship with the open-source native mods already
//      built for LeviLauncher on this same game build.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>

namespace levimace::offsets {

// ── Actor ──────────────────────────────────────────────────────────────────
// VERIFIED 1.26.60 / 1.26.62 / 1.26.66 (arm64-v8a)
// AABBShapeComponent*: the pointed-to block starts with AABB{min.xyz, max.xyz}.
// The *component* is authoritative for position: feet = min.y, horizontal
// centre = (min+max)/2.  Never use the state-vector component for position -
// on the local player it returns eye position (feet + 1.62) and using it puts
// the whole aim 1.62 blocks low.
inline constexpr std::size_t kActorAabbComponent = 0x230;

// ActorRotationComponent*: Vec2{pitch, yaw} in degrees.
inline constexpr std::size_t kActorRotationComponent = 0x238;

// State vector component (position/velocity).  Used for vertical velocity.
inline constexpr std::size_t kActorStateVectorComponent = 0x228;

// Dimension* and BlockSource* (Dimension + 0xD0).
inline constexpr std::size_t kActorDimension = 0x1E0;
inline constexpr std::size_t kDimensionBlockSource = 0xD0;

// Level* (used to sanity check that an actor belongs to the client level).
inline constexpr std::size_t kActorLevel = 0x1F0;

// ActorCategory bitmask (u32).  Bit 0x1 == Player.
inline constexpr std::size_t kActorCategories = 0x220;

// Actor hurt time, in ticks.  Non-zero means the actor is in its hurt flash.
inline constexpr std::size_t kActorHurtTime = 0x1B4;

// ── Player ─────────────────────────────────────────────────────────────────
// GameMode* owned by a player.
inline constexpr std::size_t kPlayerGameMode = 0xA08;
// PlayerInventory (Container*) ...
inline constexpr std::size_t kPlayerInventory = 0x590;
// ... whose FillingContainer item vector starts here.
inline constexpr std::size_t kPlayerInventoryContainer = 0xB8;
inline constexpr std::size_t kFillingContainerItems = 0x140;

// ── ItemStack ──────────────────────────────────────────────────────────────
inline constexpr std::size_t kItemStackItem = 0x8;   // Item*
inline constexpr std::size_t kItemStackCount = 0x22; // u8, 0 == empty
inline constexpr std::size_t kItemStackSize = 0x98;

// Item description id: virtual slot 5 of Item returns const char* ("minecraft:elytra").
inline constexpr std::size_t kItemDescriptionIdVtableIndex = 5;

// ── GameMode ───────────────────────────────────────────────────────────────
// GameMode + 0x8 == the Player* this GameMode belongs to.  This is the *only*
// correct way to tell the client-side GameMode from the server-side one; both
// exist in the process and they run on different threads.
inline constexpr std::size_t kGameModePlayer = 0x8;

// ── Geometry ───────────────────────────────────────────────────────────────
inline constexpr float kEyeHeight = 1.62f;
inline constexpr float kPlayerHeight = 1.80f;

// ── Sanity bounds ──────────────────────────────────────────────────────────
// Any AABB outside these is treated as garbage and rejected.
inline constexpr float kMinActorHeight = 0.05f;
inline constexpr float kMaxActorHeight = 6.0f;
inline constexpr float kMaxCoordinate = 3.0e7f;

} // namespace levimace::offsets
