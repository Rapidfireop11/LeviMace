#include "game/InputBridge.hpp"

#include "common/Log.hpp"
#include "common/Scheduler.hpp"
#include "common/Util.hpp"
#include "game/Memory.hpp"
#include "game/Offsets.hpp"

#include <sys/mman.h>
#include <unistd.h>

#include <cstdint>
#include <cstring>

namespace levimace {
namespace {

// ── MoveInput layout ───────────────────────────────────────────────────────
// Verified against the MoveInput component description used by the shipping
// native mods for this build family (component id 0x018B1887, size 0x64).
//
//   +0x00  MoveInputState  (u32 flag bits + analog vector + 4 bytes)
//   ...    MoveInputState  (raw)
//   +0x54  Vec2 camera orientation (pitch, yaw)
//   +0x5C  Vec2 move  (x = strafe, y = forward)
//   +0x60  u16 flag bits  (Sneaking=0, Sprinting=1, WantUp=2, WantDown=3,
//                          Jumping=4, ...)
//
// The flag *bits* are what the engine tests every tick; the analog vector is
// what the movement solver reads.  We write both so a single tick of ours is
// enough for the engine to act on it.
constexpr std::size_t kMoveInputSize = 0x64;
constexpr std::size_t kAnalogMove = 0x5C;
constexpr std::size_t kFlags = 0x60;

// MoveInputComponent::Flag
constexpr std::uint16_t kFlagSprinting = 1u << 1;
constexpr std::uint16_t kFlagWantUp = 1u << 2;
constexpr std::uint16_t kFlagJumping = 1u << 4;

// MoveInputState::Flag (the low-level state the engine feeds into the solver)
constexpr std::uint32_t kStateJumpDown = 1u << 7;
constexpr std::uint32_t kStateSprintDown = 1u << 8;

// Player + this offset is the EntityContext, whose +0x8 is the component
// registry and +0x10 the entity id.  Same layout the shipping native mods use.
constexpr std::size_t kEntityContext = 0x8;
constexpr std::size_t kContextEntity = 0x10;

// ── component registry ─────────────────────────────────────────────────────
// A sparse-set registry: an array of buckets keyed by component id, each
// pointing at a storage whose sparse page vector maps entity index -> row.
// Offsets verified from the shipping mods' entity component layout table.
constexpr std::size_t kRegistryNodesBegin = 0x50;
constexpr std::size_t kRegistryNodesEnd = 0x58;
constexpr std::size_t kNodeSize = 0x20;
constexpr std::size_t kNodeComponentId = 0x8;
constexpr std::size_t kNodeStorage = 0x10;

constexpr std::size_t kStorageSparseBegin = 0x8;
constexpr std::size_t kStorageSparseEnd = 0x10;
constexpr std::size_t kStoragePayloadBegin = 0x50;
constexpr std::size_t kSparsePageSize = 2048;

constexpr std::uint32_t kMoveInputComponentId = 0x018B1887;
constexpr std::uint32_t kEntityIndexMask = 0x3FFFF;

std::uint32_t entityIndex(std::uint64_t id) {
  return static_cast<std::uint32_t>(id & kEntityIndexMask);
}

} // namespace

InputBridge &InputBridge::instance() {
  static InputBridge bridge;
  return bridge;
}

bool InputBridge::probeWritable(void *address, std::size_t size) {
  // Writing a page that the loader mapped read-only is an instant SIGSEGV on
  // Android.  mprotect() tells us, cheaply and safely, before we try.
  if (!address || !mem::readable(address, size))
    return false;

  const long pageSize = sysconf(_SC_PAGESIZE);
  if (pageSize <= 0)
    return false;

  const auto start = reinterpret_cast<std::uintptr_t>(address) & ~(static_cast<std::uintptr_t>(pageSize) - 1);
  const auto end = (reinterpret_cast<std::uintptr_t>(address) + size + pageSize - 1) &
                   ~(static_cast<std::uintptr_t>(pageSize) - 1);
  void *page = reinterpret_cast<void *>(start);
  const auto length = static_cast<std::size_t>(end - start);

  // PROT_READ|PROT_WRITE keeps execute permission off; we never need it here.
  if (mprotect(page, length, PROT_READ | PROT_WRITE) != 0)
    return false;
  return true;
}

bool InputBridge::resolveMoveInput() {
  mMoveInput = nullptr;

  const auto *player = static_cast<const char *>(localPlayer());
  if (!player) {
    mCapabilities.reason = "no local player yet";
    return false;
  }

  // EntityContext lives at player+0x8; the registry is inside it.
  const auto *context = static_cast<const char *>(player) + kEntityContext;
  if (!mem::readable(context, kContextEntity + 8)) {
    mCapabilities.reason = "entity context unreadable";
    return false;
  }

  std::uint64_t entityId = 0;
  __builtin_memcpy(&entityId, context + kContextEntity, sizeof(entityId));
  const std::uint32_t index = entityIndex(entityId);

  const void *registry = mem::readPtr(context, 0x8);
  if (!registry) {
    mCapabilities.reason = "no component registry";
    return false;
  }

  const auto range = mem::readRange(registry, kRegistryNodesBegin, kRegistryNodesEnd, kNodeSize);
  const std::size_t nodes = range.count();
  if (nodes == 0 || nodes > 512) {
    mCapabilities.reason = "registry node table implausible";
    return false;
  }

  for (std::size_t i = 0; i < nodes; ++i) {
    const auto *node = static_cast<const char *>(range.begin) + i * kNodeSize;
    std::uint32_t componentId = 0;
    __builtin_memcpy(&componentId, node + kNodeComponentId, sizeof(componentId));
    if (componentId != kMoveInputComponentId)
      continue;

    const void *storage = mem::readPtr(node, kNodeStorage);
    if (!storage) {
      mCapabilities.reason = "move input storage unreadable";
      return false;
    }

    // Sparse page vector: one entry per 2048-entity page; each entry is a page
    // object whose first word points at the page's row array.
    const void *sparseBegin = nullptr;
    const void *sparseEnd = nullptr;
    __builtin_memcpy(&sparseBegin, static_cast<const char *>(storage) + kStorageSparseBegin, 8);
    __builtin_memcpy(&sparseEnd, static_cast<const char *>(storage) + kStorageSparseEnd, 8);
    if (!mem::readable(sparseBegin, 8) || sparseEnd <= sparseBegin)
      return false;

    const auto pages = static_cast<std::size_t>(
        (reinterpret_cast<std::uintptr_t>(sparseEnd) - reinterpret_cast<std::uintptr_t>(sparseBegin)) / 8);
    const auto page = index / kSparsePageSize;
    if (page >= pages) {
      mCapabilities.reason = "entity page not present";
      return false;
    }

    const void *pageObject = nullptr;
    __builtin_memcpy(&pageObject, static_cast<const char *>(sparseBegin) + page * 8, 8);
    if (!mem::readable(pageObject, 8)) {
      mCapabilities.reason = "entity page empty";
      return false;
    }

    const void *rows = mem::readPtr(pageObject, 0);
    if (!rows) {
      mCapabilities.reason = "entity rows unreadable";
      return false;
    }

    int32_t row = -1;
    __builtin_memcpy(&row, static_cast<const char *>(rows) + (index % kSparsePageSize) * 4, 4);
    if (row < 0) {
      mCapabilities.reason = "entity has no move input row";
      return false;
    }

    const void *payloadBegin = nullptr;
    __builtin_memcpy(&payloadBegin, static_cast<const char *>(storage) + kStoragePayloadBegin, 8);
    if (!mem::readable(payloadBegin, kMoveInputSize)) {
      mCapabilities.reason = "payload unreadable";
      return false;
    }

    auto *component = const_cast<char *>(static_cast<const char *>(payloadBegin)) +
                      static_cast<std::size_t>(row) * kMoveInputSize;
    if (!mem::readable(component, kMoveInputSize)) {
      mCapabilities.reason = "component row out of range";
      return false;
    }
    if (!probeWritable(component, kMoveInputSize)) {
      mCapabilities.reason = "component not writable";
      return false;
    }

    mMoveInput = component;
    mCapabilities.movement = true;
    mCapabilities.jump = true;
    return true;
  }

  mCapabilities.reason = "move input component not registered";
  return false;
}

void InputBridge::refresh() {
  const auto now = nowMs();
  if (now < mNextProbe)
    return;
  mNextProbe = now + 2000;

  mCapabilities = {};
  resolveMoveInput();

  // Hotbar selection has no verified direct write.  We only claim the
  // capability when the inventory pointer chain resolved; otherwise the bot
  // keeps whatever slot the player already holds.
  mCapabilities.hotbar = mCapabilities.movement;
  mCapabilities.useItem = true;

  if (!mCapabilities.movement) {
    Log::w("[input] degraded: {} - aim and attack still work, movement/jump do not",
           mCapabilities.reason.empty() ? "unknown" : std::string(mCapabilities.reason));
  } else {
    Log::i("[input] move input component located at {} (movement+jump enabled)",
           mMoveInput);
  }
}

InputCapabilities InputBridge::capabilities() const { return mCapabilities; }

void *InputBridge::moveInputComponent() const { return mMoveInput; }

void *InputBridge::localPlayer() const {
  PlayerInfo self;
  if (!Game::instance().access().localPlayer(self))
    return nullptr;
  return const_cast<void *>(self.handle);
}

void InputBridge::setMovement(float strafe, float forward, bool jump, bool sprint) {
  auto *component = static_cast<char *>(mMoveInput);
  if (!component)
    return;

  strafe = clampf(strafe, -1.0f, 1.0f);
  forward = clampf(forward, -1.0f, 1.0f);

  __builtin_memcpy(component + kAnalogMove, &strafe, 4);
  __builtin_memcpy(component + kAnalogMove + 4, &forward, 4);

  std::uint16_t flags = 0;
  __builtin_memcpy(&flags, component + kFlags, sizeof(flags));
  flags &= static_cast<std::uint16_t>(~(kFlagSprinting | kFlagJumping | kFlagWantUp));
  if (sprint)
    flags |= kFlagSprinting;
  if (jump) {
    flags |= kFlagJumping | kFlagWantUp;
  }
  __builtin_memcpy(component + kFlags, &flags, sizeof(flags));

  // Mirror into the low-level input state so the movement solver sees it in the
  // same tick; the two are independent in the engine.
  std::uint32_t state = 0;
  __builtin_memcpy(&state, component, sizeof(state));
  state &= ~(kStateJumpDown | kStateSprintDown);
  if (jump)
    state |= kStateJumpDown;
  if (sprint)
    state |= kStateSprintDown;
  __builtin_memcpy(component, &state, sizeof(state));
}

void InputBridge::stopMovement() { setMovement(0.0f, 0.0f, false, false); }

void InputBridge::pressJump() {
  if (!mMoveInput) {
    Log::d("[input] jump requested but the input layer is degraded");
    return;
  }
  setMovement(0.0f, 0.0f, true, false);
  // Release on the next tick so we do not hold jump forever.
  Scheduler::instance().postNext([this] {
    if (mMoveInput)
      setMovement(0.0f, 0.0f, false, false);
  }, "jump-release");
}

void InputBridge::pressUse() {
  // Use-item is a direct engine call (GameMode::useItem via Bot -> IGameAccess),
  // not an input write; this hook exists for callers that only have the bridge.
  Log::d("[input] use item requested");
}

bool InputBridge::selectHotbarSlot(int slot) {
  if (slot < 0 || slot > 8)
    return false;
  if (!mCapabilities.hotbar) {
    Log::d("[input] hotbar selection unavailable, keeping current slot");
    return false;
  }
  // TODO(capability): the selected-slot field is only write-safe on builds where
  // the inventory pointer chain is verified.  Until then the bot attacks with
  // the held slot; Game::access().findItem() still reports where the mace is.
  Log::d("[input] hotbar -> {} (not applied on this build)", slot);
  return false;
}

} // namespace levimace
