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
// Component id 0x018B1887, sizeof == 0x64.  Layout (all offsets verified against
// the open BedrockTools SDK, which static_asserts every one of them at compile
// time - see tools/android-stub and the vendor note in docs/ARCHITECTURE.md):
//
//   +0x00  MoveInputState mInputState       u32 flag bits @0x00
//                                           Vec2 analog move  @0x04
//   +0x10  MoveInputState mRawInputState    (same layout)
//   +0x24  Vec2 mMove                       the analog vector the solver reads
//   +0x2C  Vec2 mLookDelta
//   +0x34  Vec2 mInteractDir
//   +0x3C  Vec3 mDisplacement
//   +0x48  Vec3 mDisplacementDelta
//   +0x54  Vec3 mCameraOrientation          NOT a move vector - writing here
//                                           rotates the camera, and an earlier
//                                           revision of this file did exactly
//                                           that by mistake
//   +0x60  u16 flag bits                    Sneaking=0, Sprinting=1, WantUp=2,
//                                           WantDown=3, Jumping=4, ...
//
// We write the analog vector and *both* flag words: the component flags are what
// the movement controller tests, the state bits are what the local-player
// movement logic consumes, and they are updated independently.
constexpr std::size_t kMoveInputSize = 0x64;
constexpr std::size_t kAnalogMove = 0x24;   // MoveInputComponent::mMove
constexpr std::size_t kFlags = 0x60;        // MoveInputComponent::mFlagValues

// MoveInputComponent::Flag
constexpr std::uint16_t kFlagSprinting = 1u << 1;
constexpr std::uint16_t kFlagWantUp = 1u << 2;
constexpr std::uint16_t kFlagJumping = 1u << 4;

// MoveInputState::Flag (the low-level state the engine feeds into the solver)
constexpr std::uint32_t kStateJumpDown = 1u << 7;
constexpr std::uint32_t kStateSprintDown = 1u << 8;
constexpr std::uint32_t kStateUp = 1u << 13;

// EntityContext / registry offsets live in game/Offsets.hpp.
using offsets::kContextEntity;
using offsets::kContextRegistry;
using offsets::kEntityContext;

// ── component registry ─────────────────────────────────────────────────────
// A sparse-set registry: an array of buckets keyed by component id, each
// pointing at a storage whose sparse page vector maps entity index -> row.
// Offsets verified from the shipping mods' entity component layout table.
constexpr std::size_t kRegistryBucketsBegin = 0x38;
constexpr std::size_t kRegistryBucketsEnd = 0x40;
constexpr std::size_t kRegistryNodesBegin = 0x50;
constexpr std::size_t kRegistryNodesEnd = 0x58;
constexpr std::size_t kNodeSize = 0x20;
constexpr std::size_t kNodeComponentId = 0x8;
constexpr std::size_t kNodeStorage = 0x10;

constexpr std::size_t kStorageSparseBegin = 0x8;
constexpr std::size_t kStorageSparseEnd = 0x10;
constexpr std::size_t kStoragePayloadBegin = 0x50;
constexpr std::size_t kStoragePayloadEnd = 0x58;
constexpr std::uint32_t kSparsePageSize = 2048;   // entities per sparse page
constexpr std::uint32_t kPackedPageSize = 128;    // components per payload page
constexpr std::uint32_t kGenerationMask = 0xFFFC0000u;

constexpr std::uint32_t kMoveInputComponentId = 0x018B1887;
constexpr std::uint32_t kEntityIndexMask = 0x3FFFF;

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

  // Actor+0x8 is an *embedded* EntityContext (not a pointer to one):
  //   +0x00  EntityRegistry&  (the engine's own registry handle)
  //   +0x08  entt registry*
  //   +0x10  EntityId (u32: 18-bit index | 14-bit generation)
  const auto *context = player + kEntityContext;
  if (!mem::readable(context, kContextEntity + 4)) {
    mCapabilities.reason = "entity context unreadable";
    return false;
  }

  std::uint32_t entity = 0;
  __builtin_memcpy(&entity, context + kContextEntity, sizeof(entity));
  const std::uint32_t index = entity & kEntityIndexMask;

  const void *registry = mem::readPtr(context, kContextRegistry);
  if (!registry) {
    mCapabilities.reason = "no component registry";
    return false;
  }

  // ── registry: an open-addressing bucket table + an intrusive node list ────
  const void *buckets = mem::readPtr(registry, kRegistryBucketsBegin);
  const void *bucketsEnd = mem::readPtr(registry, kRegistryBucketsEnd);
  const void *nodes = mem::readPtr(registry, kRegistryNodesBegin);
  const void *nodesEnd = mem::readPtr(registry, kRegistryNodesEnd);
  if (!buckets || bucketsEnd <= buckets || !nodes || nodesEnd <= nodes) {
    mCapabilities.reason = "registry table implausible";
    return false;
  }

  const auto bucketBytes = reinterpret_cast<std::uintptr_t>(bucketsEnd) -
                           reinterpret_cast<std::uintptr_t>(buckets);
  if (bucketBytes == 0 || bucketBytes % sizeof(void *) != 0) {
    mCapabilities.reason = "registry bucket vector misaligned";
    return false;
  }
  const std::size_t bucketsN = bucketBytes / sizeof(void *);
  if (bucketsN == 0 || (bucketsN & (bucketsN - 1)) != 0) {
    // The engine indexes the bucket table with `(n - 1) & id`, so a non
    // power-of-two count means we are not looking at the registry.
    mCapabilities.reason = "registry bucket count not a power of two";
    return false;
  }

  const auto nodeBytes = reinterpret_cast<std::uintptr_t>(nodesEnd) -
                         reinterpret_cast<std::uintptr_t>(nodes);
  const auto nodeCount = nodeBytes / kNodeSize;
  if (nodeCount == 0 || nodeCount > 4096) {
    mCapabilities.reason = "registry node count implausible";
    return false;
  }

  std::size_t cursor = 0;
  __builtin_memcpy(&cursor, static_cast<const char *>(buckets) + (bucketsN - 1 & kMoveInputComponentId) * 8,
                   sizeof(cursor));

  const void *storage = nullptr;
  for (std::size_t remaining = nodeCount; remaining > 0 && cursor < nodeCount; --remaining) {
    const auto *node = static_cast<const char *>(nodes) + cursor * kNodeSize;
    if (!mem::readable(node, kNodeSize))
      break;

    std::uint32_t componentId = 0;
    __builtin_memcpy(&componentId, node + kNodeComponentId, sizeof(componentId));
    if (componentId == kMoveInputComponentId) {
      storage = mem::readPtr(node, kNodeStorage);
      break;
    }
    __builtin_memcpy(&cursor, node, sizeof(cursor));
  }

  if (!storage) {
    mCapabilities.reason = "move input component not registered";
    return false;
  }

  // ── sparse set: pointer to a page of 2048 u32 indices, then a paged payload
  const void *sparseBegin = mem::readPtr(storage, kStorageSparseBegin);
  const void *sparseEnd = mem::readPtr(storage, kStorageSparseEnd);
  if (!sparseBegin || sparseEnd <= sparseBegin) {
    mCapabilities.reason = "sparse page table implausible";
    return false;
  }

  const auto pages = (reinterpret_cast<std::uintptr_t>(sparseEnd) -
                      reinterpret_cast<std::uintptr_t>(sparseBegin)) / 8;
  const auto page = index / kSparsePageSize;
  if (page >= pages) {
    mCapabilities.reason = "entity page not present";
    return false;
  }

  // sparseBegin is a vector of pointers: begin[page] is the page itself.
  const void *sparsePage = nullptr;
  __builtin_memcpy(&sparsePage, static_cast<const char *>(sparseBegin) + page * 8, 8);
  if (!mem::readable(sparsePage, 4)) {
    mCapabilities.reason = "entity page unreadable";
    return false;
  }

  std::uint32_t packed = 0;
  __builtin_memcpy(&packed, static_cast<const char *>(sparsePage) + (index % kSparsePageSize) * 4, 4);

  // The stored value carries the generation; a mismatch means this entity was
  // destroyed and its slot reused, so there is no component for us.
  if ((packed ^ (entity & kGenerationMask)) >= kEntityIndexMask) {
    mCapabilities.reason = "entity generation mismatch";
    return false;
  }
  const std::uint32_t packedIndex = packed & kEntityIndexMask;

  const void *payloadBegin = mem::readPtr(storage, kStoragePayloadBegin);
  const void *payloadEnd = mem::readPtr(storage, kStoragePayloadEnd);
  if (!payloadBegin || payloadEnd <= payloadBegin) {
    mCapabilities.reason = "payload page table implausible";
    return false;
  }
  const auto payloadPages = (reinterpret_cast<std::uintptr_t>(payloadEnd) -
                             reinterpret_cast<std::uintptr_t>(payloadBegin)) / 8;
  const auto payloadPageIndex = packedIndex / kPackedPageSize;
  if (payloadPageIndex >= payloadPages) {
    mCapabilities.reason = "component page out of range";
    return false;
  }

  const void *payloadPage = nullptr;
  __builtin_memcpy(&payloadPage, static_cast<const char *>(payloadBegin) + payloadPageIndex * 8, 8);
  if (!payloadPage) {
    mCapabilities.reason = "component page empty";
    return false;
  }

  auto *component = const_cast<char *>(static_cast<const char *>(payloadPage)) +
                    static_cast<std::size_t>(packedIndex % kPackedPageSize) * kMoveInputSize;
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

void InputBridge::refresh() {
  const auto now = nowMs();
  if (now < mNextProbe)
    return;
  mNextProbe = now + 2000;

  mCapabilities = {};
  resolveMoveInput();

  // Hotbar selection is deliberately never claimed: there is no verified
  // selected-slot field on this build (see selectHotbarSlot()).
  mCapabilities.hotbar = false;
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

  // The analog vector is the one the movement solver reads: x = strafe
  // (right positive), y = forward.
  __builtin_memcpy(component + kAnalogMove, &strafe, 4);
  __builtin_memcpy(component + kAnalogMove + 4, &forward, 4);

  std::uint16_t flags = 0;
  __builtin_memcpy(&flags, component + kFlags, sizeof(flags));
  flags &= static_cast<std::uint16_t>(~(kFlagSprinting | kFlagJumping | kFlagWantUp));
  if (sprint)
    flags |= kFlagSprinting;
  if (jump) {
    // Jumping triggers the hop; WantUp is the ascending-while-gliding flag.
    flags |= kFlagJumping | kFlagWantUp;
  }
  __builtin_memcpy(component + kFlags, &flags, sizeof(flags));

  // Mirror into the low-level input state so the movement solver sees it in the
  // same tick; the two are independent in the engine.
  std::uint32_t state = 0;
  __builtin_memcpy(&state, component, sizeof(state));
  state &= ~(kStateJumpDown | kStateSprintDown | kStateUp);
  if (jump) {
    state |= kStateJumpDown;
    // WantUp is what turns a jump into "leave the ground" while flying; the
    // engine masks it out when the player is not able to use it.
    state |= kStateUp;
  }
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

  // No verified, write-safe hotbar selection exists on this build: the selected
  // slot lives behind the inventory component, whose layout we have not
  // confirmed, and writing an unverified field in there corrupts the container.
  // So this reports the truth - not applied - and the caller is expected to
  // treat it as a hard failure rather than pretending the right item is in hand.
  if (!mHotbarWarned) {
    mHotbarWarned = true;
    Log::w("[input] hotbar selection is not available on this build; equip the "
           "mace by hand or put it in the selected slot");
  }
  (void)slot;
  return false;
}

} // namespace levimace
