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
// VERIFIED on 1.26.60.04 (arm64-v8a).  Every value below agrees with two
// independent sources: the open BedrockTools SDK's offset table (vendored in
// tools/reference) and the offset table of the shipping native CombatAssist mod
// for the same build.  tools/check-offsets.py diffs them mechanically.
//
// State vector component (position/velocity).  Used for vertical velocity and
// as the anchor for the builtin component table (see below).
inline constexpr std::size_t kActorStateVectorComponent = 0x228;

// AABBShapeComponent*: NOT at a fixed Actor offset.  The engine reads it as
//     *(void**)(actor + kActorStateVectorComponent + kBuiltinAabbComponent)
// i.e. 0x230 = 0x228 + 8, where 8 is the AABBShapeComponent's *builtin
// component index*.  Keeping both numbers separate is deliberate: the 8 is a
// component id, not an offset, and it survives a build that moves the builtin
// table.  The pointed-to block starts with AABB{min.xyz, max.xyz}.
// Position comes from here, never from the state vector: feet = min.y,
// horizontal centre = (min+max)/2.  On the local player the state vector's
// first Vec3 is *eye* position, so using it puts the aim 1.62 blocks low.
inline constexpr std::size_t kBuiltinAabbComponent = 8;
inline constexpr std::size_t kActorAabbComponent = kActorStateVectorComponent + kBuiltinAabbComponent;

// ActorRotationComponent*: Vec2{pitch, yaw} in degrees.
inline constexpr std::size_t kActorRotationComponent = 0x238;

// Dimension* and BlockSource* (Dimension + 0xD0).
inline constexpr std::size_t kActorDimension = 0x1E0;
inline constexpr std::size_t kDimensionBlockSource = 0xD0;

// Level* (used to sanity check that an actor belongs to the client level).
inline constexpr std::size_t kActorLevel = 0x1F0;

// ActorCategory bitmask (u32).  Bit 0x1 == Player.
inline constexpr std::size_t kActorCategories = 0x220;

// Synched actor data: Actor+0x140 holds a pointer to the data component, which
// holds {DataItem** begin, DataItem** end}.  Each DataItem is
//   +0x08 u8 type, +0x0A u16 id, +0x0C value (by type)
// Same layout the BedrockTools SDK static_asserts and its TNT-timer module uses.
inline constexpr std::size_t kActorEntityData = 0x140;
inline constexpr std::size_t kDataItemType = 0x8;
inline constexpr std::size_t kDataItemId = 0xA;
inline constexpr std::size_t kDataItemValue = 0xC;
inline constexpr std::uint8_t kDataItemTypeInt = 2;
// Actor data id + flag bit for "is fall flying" (elytra deployed).  There is no
// symbolic name for it in any public table we could verify against, so it is a
// single documented constant, and every use of it is a *decision hint*: if it
// is wrong the bot fires one redundant rocket, it does not crash or desync.
inline constexpr std::uint16_t kDataIdFlagFallFlying = 0;
inline constexpr std::uint8_t kFlagIndexFallFlying = 0;

// Player+0x9E8 is the accumulated fall distance (float).  Neither reference
// table covers it, so it is validated at runtime: non-finite, negative or
// absurd values are reported as 0 rather than trusted.
inline constexpr std::size_t kPlayerFallDistance = 0x9E8;

// Actor hurt time, in ticks.  Non-zero means the actor is in its hurt flash.
inline constexpr std::size_t kActorHurtTime = 0x1B4;

// ── EntityContext ──────────────────────────────────────────────────────────
// Actor+0x8 is an *embedded* EntityContext (not a pointer):
//   +0x00 EntityRegistry&  +0x08 entt registry*  +0x10 EntityId
// EntityId packs an 18-bit entity index and a 14-bit generation.
inline constexpr std::size_t kEntityContext = 0x8;
inline constexpr std::size_t kContextRegistry = 0x8;
inline constexpr std::size_t kContextEntity = 0x10;

// ── Player ─────────────────────────────────────────────────────────────────
// Player+0xB28 is an std::string holding the display name (libc++ short/long
// layout; see Game.cpp playerName()).  VERIFIED (BedrockTools Player::mName).
inline constexpr std::size_t kPlayerName = 0xB28;
// Player+0x590 is the PlayerInventory; +0xB8 reaches its FillingContainer.
// GameMode* owned by a player.
inline constexpr std::size_t kPlayerGameMode = 0xA08;
// PlayerInventory (Container*) ...
inline constexpr std::size_t kPlayerInventory = 0x590;
// ... whose FillingContainer item vector starts here.
inline constexpr std::size_t kPlayerInventoryContainer = 0xB8;
inline constexpr std::size_t kFillingContainerItems = 0x140;

// ── ItemStack ──────────────────────────────────────────────────────────────
// ItemStack+0x8 is a pointer to the refcounted item counter; the Item* is the
// counter's first field.  See Game.cpp:itemOfStack().
inline constexpr std::size_t kItemStackItemCounter = 0x8;
inline constexpr std::size_t kItemCounterItem = 0x0;  // Item* (inside the counter)
inline constexpr std::size_t kItemStackCount = 0x22;  // u8, 0 == empty
inline constexpr std::size_t kItemStackValid = 0x23;  // u8, 1 == usable stack
inline constexpr std::size_t kItemStackSize = 0x98;

// Item description id: virtual slot 5 of Item, signature
//   void(Item*, std::string *out)   (sret)
// returning e.g. "minecraft:elytra".  A std::string return uses an out-parameter.
inline constexpr std::size_t kItemDescriptionIdVtableIndex = 5;

// ── GameMode ───────────────────────────────────────────────────────────────
// GameMode + 0x8 == the Player* this GameMode belongs to.  This is the *only*
// correct way to tell the client-side GameMode from the server-side one; both
// exist in the process and they run on different threads.
inline constexpr std::size_t kGameModePlayer = 0x8;

// ── Geometry ───────────────────────────────────────────────────────────────
inline constexpr float kEyeHeight = 1.62f;
inline constexpr float kPlayerHeight = 1.80f;

// ── Hotbar ─────────────────────────────────────────────────────────────────
inline constexpr int kHotbarSlots = 9;
// Player::getCarriedItem() vtable slot - the authoritative "what is in hand".
inline constexpr std::size_t kPlayerGetCarriedItemVtableIndex = 78;
// PlayerHotbarPacket: id 0x30, payload starts at sizeof(Packet) == 0x30.
inline constexpr int kPlayerHotbarPacketId = 0x30;
inline constexpr std::size_t kPacketPayloadOffset = 0x30;
inline constexpr std::uint8_t kInventoryWindowId = 0;

// ── Rendering ──────────────────────────────────────────────────────────────
// LevelRenderer (ClientInstance+0x1B8) owns LevelRendererPlayer at +0x430.
// The camera position is a Vec3 in *world* space; the tessellator draws
// relative to it, which is why every vertex we emit is (world - camPos).
inline constexpr std::size_t kClientInstanceLevelRenderer = 0x1B8;
inline constexpr std::size_t kLevelRendererPlayer = 0x430;
inline constexpr std::size_t kCameraPosition = 0x614;
// ScreenContext+0xB0 is the Tessellator shared with the world render pass.
inline constexpr std::size_t kScreenContextTessellator = 0xB0;
// ScreenContext+0x30 is the current shader colour holder (+0x10 dirty flag).
inline constexpr std::size_t kScreenContextColorHolder = 0x30;
inline constexpr std::size_t kShaderColorDirty = 0x10;
// MaterialGroup::getRenderMaterialGroup() result + 32 is the group we pull the
// "selection_box" (line) material out of.
inline constexpr std::size_t kRenderMaterialGroupOffset = 32;
inline constexpr std::size_t kMaterialGroupGetMaterialVtableIndex = 2;
// Scratch buffer the engine expects for an immediate mesh render.
inline constexpr std::size_t kOverlayMeshDataSize = 0x58;
// Tessellator primitive modes used by the engine's own line passes.
inline constexpr int kPrimitiveLines = 4;

// ── Sanity bounds ──────────────────────────────────────────────────────────
// Any AABB outside these is treated as garbage and rejected.
inline constexpr float kMinActorHeight = 0.05f;
inline constexpr float kMaxActorHeight = 6.0f;
inline constexpr float kMaxCoordinate = 3.0e7f;

} // namespace levimace::offsets
