// ─────────────────────────────────────────────────────────────────────────────
// Game.cpp — the native engine binding.
//
// Responsibilities, in order:
//   1. locate libminecraftpe.so and its executable range,
//   2. resolve the seven anchors (pattern + rva fingerprint + build profile),
//   3. install exactly three hooks (and no more - see the note below),
//   4. expose the engine through IGameAccess using verified component offsets.
//
// WHY ONLY THREE HOOKS
//   The hooks are the game's hot path.  A fourth "convenience" hook on a
//   function that the engine calls thousands of times per tick is how native
//   mods end up corrupting the allocator: it changes the interleaving of the
//   engine's own calls and every one of those calls then runs inside our
//   detour.  The three below are the only entry points the bot actually needs:
//
//     GameModeAttack              - outbound attack: learn who we hit, and
//                                   remember the client-side GameMode.
//     LocalPlayerApplyTurnDelta   - inbound view input: the only place where a
//                                   rotation can be applied so that both the
//                                   camera and the packet agree.
//     NormalTick                  - per-tick heartbeat: run the state machine.
//
//   Everything else (positions, boxes, names) is read directly out of the
//   actor through verified component offsets, which is far cheaper and cannot
//   re-enter the engine.
// ─────────────────────────────────────────────────────────────────────────────

#include "game/Game.hpp"

#include "game/Hotbar.hpp"
#include "render/Highlight.hpp"

#include "game/Memory.hpp"
#include "game/Offsets.hpp"
#include "game/SigReport.hpp"
#include "game/Signatures.hpp"
#include "game/SignatureScanner.hpp"

#include "bot/Bot.hpp"
#include "ui/Hud.hpp"
#include "common/Log.hpp"

#include <pl/Logger.hpp>
#include <pl/Mod.hpp>
#include <pl/memory/Hook.hpp>

#include <link.h>

#include <android/log.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <span>
#include <string>
#include <vector>

namespace levimace {
namespace {

// ── engine function types ──────────────────────────────────────────────────
using AttackFn = bool (*)(void *gameMode, void *target, int synthetic, void *hitPos);
using ApplyTurnDeltaFn = void (*)(void *player, void *delta);
using NormalTickFn = void (*)(void *actor);
using IsPlayerFn = bool (*)(void *actor);
using UseItemFn = bool (*)(void *gameMode);

struct DistanceSortedActor {
  void *actor;
  float distance;
  float pad;
};

struct ActorVec {
  DistanceSortedActor *begin;
  DistanceSortedActor *end;
  DistanceSortedActor *cap;
};

using FetchNearbyFn = ActorVec (*)(void *actor, Vec3 *extent, int filter);

// ── resolved state ─────────────────────────────────────────────────────────
struct Resolved {
  std::uintptr_t address[sig::Count]{};
  const char *source[sig::Count]{}; // "scan" | "rva" | "missing"
  const sig::BuildProfile *profile{};
  bool coreComplete{};

  [[nodiscard]] void *fn(sig::Id id) const {
    return reinterpret_cast<void *>(address[id]);
  }
};

std::atomic<void *> g_attackTarget{nullptr};      // client GameMode*
std::atomic<void *> g_localPlayer{nullptr};       // client LocalPlayer*
std::atomic<void *> g_lastAttackActor{nullptr};   // last actor we hit
std::atomic<long long> g_lastAttackMs{0};

AttackFn g_attackOriginal = nullptr;
ApplyTurnDeltaFn g_applyTurnDeltaOriginal = nullptr;
NormalTickFn g_normalTickOriginal = nullptr;
IsPlayerFn g_isPlayer = nullptr;
UseItemFn g_useItemOriginal = nullptr;
// GameMode::useItem thunk address resolved from the profile's attack anchor is
// not stable across builds, so use-item is only enabled when its own anchor is
// present in the profile.  Until then it degrades to "not available" and the
// bot falls back to the grounded technique instead of pretending to boost.
FetchNearbyFn g_fetchNearby = nullptr;

std::atomic<bool> g_resolved{false};

// ── small helpers ──────────────────────────────────────────────────────────
template <typename T>
T load(const void *base, std::size_t offset) {
  T value{};
  if (base && mem::readable(static_cast<const char *>(base) + offset, sizeof(T)))
    __builtin_memcpy(&value, static_cast<const char *>(base) + offset, sizeof(T));
  return value;
}

struct ActorBox {
  float minX, minY, minZ;
  float maxX, maxY, maxZ;

  [[nodiscard]] bool sane() const {
    if (!std::isfinite(minX) || !std::isfinite(minY) || !std::isfinite(minZ) ||
        !std::isfinite(maxX) || !std::isfinite(maxY) || !std::isfinite(maxZ))
      return false;
    if (std::fabs(minX) > offsets::kMaxCoordinate || std::fabs(minZ) > offsets::kMaxCoordinate)
      return false;
    if (std::fabs(minY) > 2048.0f)
      return false;
    const float height = maxY - minY;
    return height > offsets::kMinActorHeight && height < offsets::kMaxActorHeight &&
           maxX > minX && maxZ > minZ;
  }

  [[nodiscard]] Vec3 centre() const {
    return {(minX + maxX) * 0.5f, (minY + maxY) * 0.5f, (minZ + maxZ) * 0.5f};
  }
  [[nodiscard]] Vec3 feet() const { return {(minX + maxX) * 0.5f, minY, (minZ + maxZ) * 0.5f}; }
};

// The AABB component pointer lives at Actor+0x230 and the component itself
// begins with the six floats of the box.  This is the authoritative position
// source; see Offsets.hpp.
bool actorBox(const void *actor, ActorBox &out) {
  const auto *component = mem::readPtr(actor, offsets::kActorAabbComponent);
  if (!component)
    return false;
  if (!mem::readable(component, sizeof(ActorBox)))
    return false;
  ActorBox box{};
  __builtin_memcpy(&box, component, sizeof(box));
  if (!box.sane())
    return false;
  out = box;
  return true;
}

bool actorRotation(const void *actor, Vec2 &out) {
  const auto *component = mem::readPtr(actor, offsets::kActorRotationComponent);
  if (!component || !mem::readable(component, sizeof(Vec2)))
    return false;
  Vec2 rotation{};
  __builtin_memcpy(&rotation, component, sizeof(rotation));
  if (!std::isfinite(rotation.x) || !std::isfinite(rotation.y))
    return false;
  out = rotation;
  return true;
}

std::uint32_t actorCategories(const void *actor) {
  return load<std::uint32_t>(actor, offsets::kActorCategories);
}

// ItemStack+0x8 is a pointer to a refcounted counter whose *first* field is the
// Item*.  Reading the stack field as if it were the Item directly yields a
// pointer into the counter (or, worse, a plausible-looking garbage pointer) and
// every "is a mace in the inventory" test then fails.  References confirm the
// extra hop; it is cheap, so it is always taken.
const void *itemOfStack(const void *stack) {
  const auto *counter = mem::readPtr(stack, offsets::kItemStackItemCounter);
  if (!counter)
    return nullptr;
  const auto *item = mem::readPtr(counter, offsets::kItemCounterItem);
  return item;
}

// Description id, taken out of the Item's vtable.
//
// Upstream returns a C++ `std::string` by value, so the caller supplies a hidden
// out-parameter as the first argument.  Reading it as a `const char *` return
// gives the low half of a padding register, i.e. garbage that occasionally
// happens to be a valid pointer.  We pass the out-parameter explicitly and only
// trust the result if the string looks like an item identifier.
bool itemDescription(const void *item, std::string &out) {
  out.clear();
  if (!mem::plausibleObject(item))
    return false;
  const auto vtable = load<const void *>(item, 0);
  if (!mem::plausibleObject(vtable))
    return false;
  const auto *slot = static_cast<const void *const *>(vtable) +
                     offsets::kItemDescriptionIdVtableIndex;
  if (!mem::readable(slot, sizeof(void *)))
    return false;
  using DescriptionFn = void (*)(std::string *, const void *);
  auto fn = reinterpret_cast<DescriptionFn>(const_cast<void *>(*slot));
  if (!mem::executable(reinterpret_cast<const void *>(fn)))
    return false;

  std::string value;
  fn(&value, item);
  // An id is short, printable and namespaced ("minecraft:mace"); anything else
  // means the call did not do what we expected and must not influence a
  // decision.
  if (value.empty() || value.size() > 128)
    return false;
  for (char c : value) {
    const auto u = static_cast<unsigned char>(c);
    if (u < 0x20 || u > 0x7e)
      return false;
  }
  if (value.find(':') == std::string::npos)
    return false;
  out = std::move(value);
  return true;
}

bool sameSideGameMode(void *gameMode) {
  const auto local = g_localPlayer.load(std::memory_order_relaxed);
  if (!gameMode || !local)
    return false;
  // GameMode+0x8 is the Player this GameMode drives.  Comparing identity (not
  // vtable) is the only reliable test: survival mode uses a derived GameMode
  // whose vtable differs from the base class, so a vtable comparison silently
  // picks up the *server-side* GameMode and the client then attacks nothing.
  return mem::untag(mem::readPtr(gameMode, offsets::kGameModePlayer)) ==
         mem::untag(local);
}

std::string playerName(const void *player) {
  // Player+0xB28 is a std::string.  Read defensively: libc++ string is
  // {char* data, size_t size, size_t capacity|flag}, with short strings living
  // inline in the object.
  const auto *field = static_cast<const char *>(player) + offsets::kPlayerName;
  std::uintptr_t dataPtr = 0;
  std::size_t size = 0;
  if (!mem::readable(field, 24))
    return {};
  __builtin_memcpy(&dataPtr, field, sizeof(dataPtr));
  __builtin_memcpy(&size, field + 8, sizeof(size));

  // Long strings store a heap pointer; short ones live inline.
  const char *text = nullptr;
  if ((dataPtr >> 56) == 0x00 || (dataPtr >> 56) == 0xb4 || (dataPtr >> 56) == 0xb5) {
    if (mem::readable(reinterpret_cast<const void *>(dataPtr), 1))
      text = reinterpret_cast<const char *>(dataPtr);
  }
  if (!text)
    text = field;
  if (size == 0 || size > 64 || !mem::readable(text, size))
    return {};

  std::string name(text, size);
  for (char &c : name) {
    if (static_cast<unsigned char>(c) < 0x20)
      c = '?';
  }
  return name;
}

// ── hook bodies ────────────────────────────────────────────────────────────

// Outbound attack.  Runs on the thread that initiated the attack; the client
// instance and the server instance both call it, so the same-side check is what
// keeps us from learning the server's GameMode as "ours".
bool attackDetour(void *gameMode, void *target, int synthetic, void *hitPos) {
  if (gameMode && target && mem::plausibleObject(gameMode) && mem::plausibleObject(target)) {
    if (!g_attackTarget.load(std::memory_order_relaxed))
      g_attackTarget.store(gameMode, std::memory_order_relaxed);

    if (sameSideGameMode(gameMode) || !g_localPlayer.load(std::memory_order_relaxed)) {
      g_lastAttackActor.store(target, std::memory_order_relaxed);
      g_lastAttackMs.store(Bot::nowMs(), std::memory_order_relaxed);
      Bot::instance().onAttack(target);
    }
  }
  if (g_attackOriginal)
    return g_attackOriginal(gameMode, target, synthetic, hitPos);
  return false;
}

// Inbound view delta.  This is where every rotation the bot wants actually
// lands: we adjust the delta in place, so the game applies it exactly as if the
// player had moved their thumb, and the client sends the same rotation to the
// server.  Stealth-wise this is the important property - there is no separate
// "set rotation" packet.
void applyTurnDeltaDetour(void *player, void *delta) {
  if (player && mem::plausibleObject(player)) {
    if (!g_localPlayer.load(std::memory_order_relaxed))
      g_localPlayer.store(player, std::memory_order_relaxed);
    Bot::instance().onViewDelta(player, delta);
  }
  if (g_applyTurnDeltaOriginal)
    g_applyTurnDeltaOriginal(player, delta);
}

// Per-tick heartbeat.  Actor::normalTick is called for every actor, so the work
// is gated on "is this the client local player" before anything expensive runs.
void normalTickDetour(void *actor) {
  if (g_normalTickOriginal)
    g_normalTickOriginal(actor);

  const auto local = g_localPlayer.load(std::memory_order_relaxed);
  if (!local || actor != local)
    return;

  Bot::instance().onLocalTick();
}

// ── render / frame detours ─────────────────────────────────────────────────

using RenderLevelFn = void (*)(void *_this, void *screenContext, void *a3);
using ClientUpdateFn = void *(*)(void *clientInstance, bool flag);
using SendToServerFn = void (*)(void *sender, void *packet);
using GetPacketSenderFn = void *(*)(void *clientInstance);

RenderLevelFn g_renderLevelOriginal = nullptr;
ClientUpdateFn g_clientUpdateOriginal = nullptr;

// Virtual slot 2 on RenderMaterialGroup: getMaterial(HashedString).
constexpr std::size_t kMaterialGroupGetMaterialSlot = 2;

void renderLevelDetour(void *_this, void *screenContext, void *a3) {
  // Draw *after* the original, which is what the verified reference mods do:
  // renderLevel finishes the level's own geometry, so an immediate mesh render
  // issued afterwards lands on top of it with the pass' state still current.
  // (Drawing before the call means the pass has not set up its mesh state yet.)
  if (g_renderLevelOriginal)
    g_renderLevelOriginal(_this, screenContext, a3);
  Highlight::instance().onRenderLevel(_this, screenContext);
}

void *clientUpdateDetour(void *clientInstance, bool flag) {
  if (mem::plausibleObject(clientInstance))
    Hotbar::instance().setClientInstance(clientInstance);
  if (g_clientUpdateOriginal)
    return g_clientUpdateOriginal(clientInstance, flag);
  return nullptr;
}

// ── HashedString ───────────────────────────────────────────────────────────
// HashedString is { uint64 hash; std::string str; const HashedString* lastMatch }.
// The engine's getMaterial() only reads the string, but the *layout* has to be
// right or the string it reads is garbage: mirroring the struct (rather than
// passing a bare std::string) is what the verified reference mods do.
struct HashedString {
  std::uint64_t hash{0};
  std::string str;
  mutable const HashedString *lastMatch{nullptr};

  explicit HashedString(const char *text) : str(text ? text : "") {
    // FNV-1a, the same hash the engine uses.  A wrong hash would only cost a
    // map miss (the string is authoritative), but there is no reason to get it
    // wrong.
    constexpr std::uint64_t kOffset = 0xCBF29CE484222325ULL;
    constexpr std::uint64_t kPrime = 0x100000001B3ULL;
    std::uint64_t value = kOffset;
    for (char ch : str)
      value = static_cast<std::uint64_t>(static_cast<unsigned char>(ch)) ^ (kPrime * value);
    hash = value;
  }
};

// Resolves the engine's line material out of RenderMaterialGroupCommon.
//
// RenderMaterialGroupCommon's body starts by materialising the group; the
// reference implementation decodes that ADRP+ADD pair (two instructions) and
// adds 32 to get the RenderMaterialGroup*.  We do the same, but bounds-check the
// result before use.
std::uintptr_t resolveAdrpAdd(const std::uint32_t *insns, std::size_t count,
                              std::uint32_t targetReg) {
  if (!mem::readable(insns, count * sizeof(std::uint32_t)))
    return 0;
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint32_t insn = insns[i];
    if ((insn & 0x1F) != targetReg)
      continue;

    // ADRP
    if ((insn & 0x9F000000) == 0x90000000) {
      const std::uintptr_t page =
          (reinterpret_cast<std::uintptr_t>(&insns[i]) & ~0xFFFULL) +
          (static_cast<std::int64_t>(static_cast<std::uint64_t>(
               ((insn >> 3) & 0x1FFFFC) | ((insn >> 29) & 3)) << 43) >> 31);
      for (std::size_t j = i + 1; j < count; ++j) {
        const std::uint32_t add = insns[j];
        if ((add & 0xFF000000) == 0x91000000 && ((add >> 5) & 0x1F) == targetReg &&
            (add & 0x1F) == targetReg) {
          std::uint32_t imm12 = (add >> 10) & 0xFFF;
          if (add & 0x400000)
            imm12 <<= 12;
          return page + imm12;
        }
        if ((add & 0x1F) == targetReg)
          break;
      }
    }
    // ADR
    if ((insn & 0x9F000000) == 0x10000000) {
      const std::int64_t imm = static_cast<std::int64_t>(static_cast<std::uint64_t>(
          ((insn >> 3) & 0x1FFFFC) | (insn >> 29)) << 43) >> 43;
      return reinterpret_cast<std::uintptr_t>(&insns[i]) + imm;
    }
  }
  return 0;
}

// Reads the "selection_box" (line) material the engine uses for block outlines.
Highlight::MaterialPtr resolveLineMaterial(const Resolved &r) {
  const auto groupCommon = r.address[sig::RenderMaterialGroup];
  if (!groupCommon)
    return {};

  const auto groupAddr =
      resolveAdrpAdd(reinterpret_cast<const std::uint32_t *>(groupCommon), 2, 0);
  if (!groupAddr)
    return {};
  auto *group = reinterpret_cast<void *>(groupAddr + offsets::kRenderMaterialGroupOffset);
  if (!mem::plausibleObject(group))
    return {};

  const auto vtable = load<const void *>(group, 0);
  if (!mem::plausibleObject(vtable))
    return {};
  const auto *slot = static_cast<const void *const *>(vtable) +
                     kMaterialGroupGetMaterialSlot;
  if (!mem::readable(slot, sizeof(void *)))
    return {};
  using GetMaterialFn = Highlight::MaterialPtr (*)(void *group, const void *hashedString);
  auto getMaterial = reinterpret_cast<GetMaterialFn>(const_cast<void *>(*slot));
  if (!mem::executable(reinterpret_cast<const void *>(getMaterial)))
    return {};

  HashedString name("selection_box");
  if (!mem::readable(name.str.data(), name.str.size()))
    return {};
  // A shared_ptr is returned in two registers, so it must be received as the
  // 16-byte struct.  Reading only the first register loses the control block.
  Highlight::MaterialPtr material = getMaterial(group, &name);
  if (!material || !mem::plausibleObject(material.data[0]))
    return {};
  return material;
}

// ── resolution ─────────────────────────────────────────────────────────────
void logResolved(const Resolved &r) {
  for (std::size_t i = 0; i < sig::Count; ++i) {
    const auto &def = sig::kDefinitions[i];
    if (r.address[i]) {
      Log::i("[sig] {} resolved rva={:#x} via {}", def.name,
             mem::toRva(r.address[i]), r.source[i] ? r.source[i] : "?");
    } else if (def.required) {
      Log::e("[sig] {} MISSING", def.name);
    } else {
      Log::w("[sig] {} not found (optional)", def.name);
    }
  }
}

// Scans the module's executable segments for one definition.
struct ScanContext {
  const sig::Pattern *pattern{};
  std::uintptr_t address{};
  std::size_t matches{};
};

std::uintptr_t scanDefinition(const sig::Definition &def, std::size_t &matchesOut) {
  matchesOut = 0;

  const auto pattern = sig::Pattern::parse(def.pattern);
  if (!pattern)
    return 0;

  if (!mem::minecraftModule().present())
    return 0;

  ScanContext context;
  context.pattern = &*pattern;

  // The game library is ~340 MB with several executable PT_LOAD segments, so we
  // walk its program headers instead of assuming one contiguous text mapping.
  dl_iterate_phdr(
      [](struct dl_phdr_info *info, size_t, void *data) -> int {
        auto *context = static_cast<ScanContext *>(data);
        const char *name = info->dlpi_name ? info->dlpi_name : "";
        if (!std::strstr(name, "libminecraftpe.so"))
          return 0;

        for (int i = 0; i < info->dlpi_phnum; ++i) {
          const auto &header = info->dlpi_phdr[i];
          if (header.p_type != PT_LOAD || (header.p_flags & PF_X) == 0)
            continue;
          const auto *start = reinterpret_cast<const void *>(info->dlpi_addr + header.p_vaddr);
          const auto size = static_cast<std::size_t>(header.p_memsz);
          const auto result = sig::scan(start, size, *context->pattern);
          context->matches += result.matches;
          if (result.unique())
            context->address = result.address;
        }
        return 1;
      },
      &context);

  matchesOut = context.matches;
  return context.address;
}

// Writes a digest of what the scan saw to the mod's data directory.  Called on
// every install, whether or not the build is known: on an unlisted build this is
// the only way to measure the anchors, because the 200 MB library cannot leave
// the device.  Cheap enough to always produce - 17 patterns, and the fuzzy pass
// only runs for the ones that failed.
void writeBuildReport(const Resolved &r, const EngineStatus &status,
                      const mem::ModuleInfo &module) {
  std::vector<sig::AnchorReport> anchors;
  anchors.reserve(sig::Count);

  for (const auto &def : sig::kDefinitions) {
    sig::AnchorReport anchor;
    anchor.name = def.name;
    anchor.required = def.required;
    anchor.exactMatches = r.address[def.id] ? 1 : 0;
    anchor.rva = r.address[def.id] ? mem::toRva(r.address[def.id]) : 0;
    anchors.push_back(std::move(anchor));
  }

  // Only the anchors that did not resolve get the fuzzy treatment: the others
  // already have a trustworthy rva.
  const sig::ModuleScan scan = [](const sig::Pattern &pattern) {
    ScanContext context;
    context.pattern = &pattern;

    dl_iterate_phdr(
        [](struct dl_phdr_info *info, size_t, void *data) -> int {
          auto *context = static_cast<ScanContext *>(data);
          const char *name = info->dlpi_name ? info->dlpi_name : "";
          if (!std::strstr(name, "libminecraftpe.so"))
            return 0;
          for (int i = 0; i < info->dlpi_phnum; ++i) {
            const auto &header = info->dlpi_phdr[i];
            if (header.p_type != PT_LOAD || (header.p_flags & PF_X) == 0)
              continue;
            const auto *start =
                reinterpret_cast<const void *>(info->dlpi_addr + header.p_vaddr);
            const auto size = static_cast<std::size_t>(header.p_memsz);
            const auto result = sig::scan(start, size, *context->pattern);
            context->matches += result.matches;
            if (result.unique())
              context->address = result.address;
          }
          return 1;
        },
        &context);

    sig::ScanResult out;
    out.address = context.address;
    out.matches = context.matches;
    return out;
  };

  for (std::size_t i = 0; i < sig::kDefinitions.size(); ++i) {
    if (anchors[i].exactMatches == 1)
      continue;
    sig::annotate(anchors[i], sig::kDefinitions[i].pattern, scan);
  }

  const std::string report = sig::renderReport(anchors, status.build, module.size);

  const auto path = Game::dataDir() / "build-report.txt";
  if (path.empty())
    return;

  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if (!stream) {
    Log::w("[gate] could not write {}", path.string());
    return;
  }
  stream << report;
  stream.close();

  // The log is the primary place a player looks, so mirror the summary into it.
  // Line by line: the file logger takes one line at a time and a report that
  // spans several would be mangled by the prefix.
  std::istringstream lines(report);
  for (std::string line; std::getline(lines, line);)
    if (!line.empty())
      Log::i("[report] {}", line);
  Log::i("[gate] wrote {} - share this file to port the build", path.string());
}

// A build whose patterns all resolved but whose fingerprint is new: record the
// rvas we measured so the next launch recognises it, and so the user can commit
// them as a permanent profile.  This is deliberately *not* a silent "assume it
// is fine": the file is written, the log says exactly what was learned, and the
// only thing we trust is a byte pattern that matched uniquely.
void learnBuild(const Resolved &r, const mem::ModuleInfo &module) {
  std::uint64_t fingerprint = 1469598103934665603ull; // FNV-1a
  for (const auto &def : sig::kDefinitions) {
    const auto rva = r.address[def.id] ? mem::toRva(r.address[def.id]) : 0;
    for (int byte = 0; byte < 8; ++byte) {
      fingerprint ^= (rva >> (byte * 8)) & 0xff;
      fingerprint *= 1099511628211ull;
    }
  }

  const auto path = Game::dataDir() / ("build-" + std::to_string(fingerprint & 0xffffffull) + ".json");
  if (std::filesystem::exists(path))
    return;

  nlohmann::json json;
  json["fingerprint"] = fingerprint;
  json["moduleBase"] = module.base;
  json["moduleSize"] = module.size;
  for (const auto &def : sig::kDefinitions) {
    if (!r.address[def.id])
      continue;
    std::ostringstream rva;
    rva << "0x" << std::hex << mem::toRva(r.address[def.id]);
    json[def.name] = rva.str();
  }

  std::error_code error;
  std::filesystem::create_directories(path.parent_path(), error);
  std::ofstream stream(path);
  if (!stream) {
    Log::w("[gate] could not write {}", path.string());
    return;
  }
  stream << json.dump(2) << "\n";
  Log::i("[gate] learned an unknown build, wrote {} - please report this file", path.string());
}

const sig::BuildProfile *matchProfile(const Resolved &r) {
  // Fingerprint: a profile matches when at least four of its non-zero rvas
  // equal the resolved rvas.  Four independent functions agreeing is
  // statistically conclusive for a given build.
  for (const auto &profile : sig::kBuildProfiles) {
    int hits = 0;
    int checked = 0;
    for (const auto &entry : profile.entries) {
      if (entry.id == sig::Count || entry.rva == 0 || r.address[entry.id] == 0)
        continue;
      ++checked;
      if (mem::toRva(r.address[entry.id]) == entry.rva)
        ++hits;
    }
    if (checked >= 4 && hits >= 4 && hits == checked)
      return &profile;
  }
  return nullptr;
}

// Reads an actor's synched flag word (Actor data id holding a uint64 bitmask).
// Returns nullptr when the data component, the slot or the type is not what we
// expect, so callers can stay neutral instead of trusting a wrong number.
const std::uint64_t *synchedFlag(const void *actor, std::uint16_t dataId) {
  const void *wrapper = mem::readPtr(actor, offsets::kActorEntityData);
  if (!wrapper)
    return nullptr;
  const void *component = mem::readPtr(wrapper, 0);
  if (!component)
    return nullptr;

  void *const *begin = nullptr;
  void *const *end = nullptr;
  __builtin_memcpy(&begin, component, sizeof(begin));
  __builtin_memcpy(&end, static_cast<const char *>(component) + sizeof(void *), sizeof(end));
  if (!begin || !end || end <= begin || !mem::readable(begin, sizeof(void *)))
    return nullptr;

  const auto count = static_cast<std::size_t>(end - begin);
  if (dataId >= count)
    return nullptr;
  const void *item = begin[dataId];
  if (!item || !mem::readable(item, offsets::kDataItemValue + 8))
    return nullptr;

  std::uint8_t type = 0;
  std::uint16_t id = 0;
  __builtin_memcpy(&type, static_cast<const char *>(item) + offsets::kDataItemType, sizeof(type));
  __builtin_memcpy(&id, static_cast<const char *>(item) + offsets::kDataItemId, sizeof(id));
  if (id != dataId)
    return nullptr;
  // Flags are an int64 data item; anything else here means the slot moved.
  if (type != offsets::kDataItemTypeInt)
    return nullptr;
  return reinterpret_cast<const std::uint64_t *>(static_cast<const char *>(item) +
                                                 offsets::kDataItemValue);
}

// ── the IGameAccess implementation ─────────────────────────────────────────
class EngineAccess final : public IGameAccess {
public:
  [[nodiscard]] bool inWorld() const override {
    const auto local = g_localPlayer.load(std::memory_order_relaxed);
    if (!local)
      return false;
    ActorBox box{};
    return actorBox(local, box);
  }

  [[nodiscard]] bool localPlayer(PlayerInfo &out) const override {
    const auto local = g_localPlayer.load(std::memory_order_relaxed);
    if (!local)
      return false;
    ActorBox box{};
    if (!actorBox(local, box))
      return false;

    out = {};
    out.handle = local;
    out.feet = box.feet();
    out.top = box.maxY;
    out.boxMin = {box.minX, box.minY, box.minZ};
    out.boxMax = {box.maxX, box.maxY, box.maxZ};
    out.name = playerName(local);
    out.valid = true;
    out.sameSideAsLocal = true;
    return true;
  }

  [[nodiscard]] ViewRotation viewRotation() const override {
    ViewRotation view;
    const auto local = g_localPlayer.load(std::memory_order_relaxed);
    Vec2 rotation{};
    if (local && actorRotation(local, rotation)) {
      view.pitch = rotation.x;
      view.yaw = rotation.y;
      view.valid = true;
    }
    return view;
  }

  [[nodiscard]] std::vector<PlayerInfo> nearbyPlayers(float range) const override {
    std::vector<PlayerInfo> result;
    const auto local = g_localPlayer.load(std::memory_order_relaxed);
    if (!local || !g_fetchNearby)
      return result;

    PlayerInfo self;
    if (!localPlayer(self))
      return result;

    // The engine's own nearby-actor query sorts by distance and applies the
    // "is this actor interesting" filter for us.  We pass a generous extent and
    // filter by the player bit afterwards.  The returned vector is owned by the
    // engine and must never be freed.
    Vec3 extent{range, range, range};
    const ActorVec raw = g_fetchNearby(local, &extent, 0);
    if (!raw.begin || !raw.end || raw.end <= raw.begin)
      return result;

    const auto count = std::min<std::size_t>(
        static_cast<std::size_t>(raw.end - raw.begin), 128);

    for (std::size_t i = 0; i < count; ++i) {
      DistanceSortedActor entry{};
      __builtin_memcpy(&entry, raw.begin + i, sizeof(entry));
      if (!mem::plausibleObject(entry.actor))
        continue;
      if (mem::untag(entry.actor) == mem::untag(local))
        continue;

      // Bit 0x1 of the category mask is Player.  When the read fails we fall
      // back to the engine's own predicate rather than dropping the candidate.
      const auto categories = actorCategories(entry.actor);
      bool isPlayer = (categories & 0x1u) != 0;
      if (categories == 0 && g_isPlayer)
        isPlayer = g_isPlayer(entry.actor);
      if (!isPlayer)
        continue;

      ActorBox box{};
      if (!actorBox(entry.actor, box))
        continue;

      PlayerInfo info;
      info.handle = entry.actor;
      info.feet = box.feet();
      info.top = box.maxY;
      info.boxMin = {box.minX, box.minY, box.minZ};
      info.boxMax = {box.maxX, box.maxY, box.maxZ};
      info.name = playerName(entry.actor);
      info.valid = true;
      info.health = load<float>(entry.actor, 0x2C0);      // best effort
      if (!std::isfinite(info.health) || info.health <= 0.0f)
        info.health = 20.0f;
      info.sameSideAsLocal = false;
      result.push_back(std::move(info));
    }
    return result;
  }

  [[nodiscard]] bool canAttack(const PlayerInfo &target) const override {
    if (!target.valid)
      return false;
    // Never attack a player on the same side (same entity as local player).
    const auto local = g_localPlayer.load(std::memory_order_relaxed);
    if (local && mem::untag(local) == mem::untag(target.handle))
      return false;
    return true;
  }

  [[nodiscard]] bool isGliding() const override {
    const auto local = g_localPlayer.load(std::memory_order_relaxed);
    if (!local)
      return false;
    // "Fall flying" is a flag inside synched actor data, not a plain field, so
    // it is read through the data component (verified layout, see Offsets.hpp)
    // rather than at a guessed Actor offset.
    const auto flag = synchedFlag(local, offsets::kDataIdFlagFallFlying);
    return flag && (*flag & (1u << offsets::kFlagIndexFallFlying)) != 0;
  }

  [[nodiscard]] float fallDistance() const override {
    const auto local = g_localPlayer.load(std::memory_order_relaxed);
    if (!local)
      return 0.0f;
    const float distance = load<float>(local, offsets::kPlayerFallDistance);
    // Never act on a nonsense fall distance; the caller treats 0 as "not
    // falling", which is the safe direction.
    if (!std::isfinite(distance) || distance < 0.0f || distance > 4096.0f)
      return 0.0f;
    return distance;
  }

  [[nodiscard]] SlotQuery heldItem() const override {
    const auto local = g_localPlayer.load(std::memory_order_relaxed);
    SlotQuery query;
    if (!local)
      return query;
    const auto *inventory = mem::readPtr(local, offsets::kPlayerInventory);
    if (!inventory)
      return query;
    const auto *container = mem::readPtr(inventory, offsets::kPlayerInventoryContainer);
    if (!container)
      return query;

    // Hotbar slot 0 is the first element of the container's item vector.
    const auto range = mem::readRange(container, offsets::kFillingContainerItems,
                                      offsets::kFillingContainerItems + 8,
                                      offsets::kItemStackSize);
    if (range.count() == 0)
      return query;

    const auto *stack = static_cast<const char *>(range.begin);
    const auto count = load<std::uint8_t>(stack, offsets::kItemStackCount);
    if (count == 0)
      return query;

    query.slot = 0;
    query.stackCount = count;
    std::string id;
    if (itemDescription(itemOfStack(stack), id))
      query.name = std::move(id);
    return query;
  }

  [[nodiscard]] SlotQuery findItem(std::string_view name, float range) const override {
    (void)range;
    SlotQuery query;
    const auto local = g_localPlayer.load(std::memory_order_relaxed);
    if (!local)
      return query;
    const auto *inventory = mem::readPtr(local, offsets::kPlayerInventory);
    if (!inventory)
      return query;
    const auto *container = mem::readPtr(inventory, offsets::kPlayerInventoryContainer);
    if (!container)
      return query;

    const auto items = mem::readRange(container, offsets::kFillingContainerItems,
                                      offsets::kFillingContainerItems + 8,
                                      offsets::kItemStackSize);
    const auto count = std::min<std::size_t>(items.count(), 36);
    for (std::size_t i = 0; i < count; ++i) {
      const auto *stack = static_cast<const char *>(items.begin) + i * offsets::kItemStackSize;
      if (load<std::uint8_t>(stack, offsets::kItemStackCount) == 0)
        continue;
      std::string id;
      if (!itemDescription(itemOfStack(stack), id))
        continue;
      if (id.find(name) != std::string::npos) {
        query.slot = static_cast<int>(i);
        query.stackCount = load<std::uint8_t>(stack, offsets::kItemStackCount);
        query.name = std::move(id);
        return query;
      }
    }
    return query;
  }

  bool selectSlot(int slot) override {
    // Hotbar selection goes through the input layer (the same path a thumb
    // tap takes), so the engine marks the slot dirty and sends the held-item
    // packet itself.  Bot::requestSlot() owns that queue.
    return Bot::instance().requestSlot(slot);
  }

  bool attack(const PlayerInfo &target) override {
    if (!g_attackOriginal || !target.handle)
      return false;
    // Use the *client* GameMode that we learned from a real attack.  If we have
    // not seen one yet we refuse: guessing would either do nothing or, worse,
    // drive the server-side GameMode from the client thread.
    auto *gameMode = g_attackTarget.load(std::memory_order_relaxed);
    if (!gameMode || !mem::plausibleObject(gameMode))
      return false;

    Vec3 hit = target.feet;
    hit.y += 0.9f;
    const bool ok = g_attackOriginal(gameMode, const_cast<void *>(target.handle), 1, &hit);
    if (ok) {
      g_lastAttackActor.store(const_cast<void *>(target.handle), std::memory_order_relaxed);
      g_lastAttackMs.store(Bot::nowMs(), std::memory_order_relaxed);
    }
    return ok;
  }

  bool useItemNow() override {
    if (!g_useItemOriginal || !mem::executable(reinterpret_cast<const void *>(g_useItemOriginal)))
      return false;
    if (!g_localPlayer.load(std::memory_order_relaxed))
      return false;
    auto *gameMode = g_attackTarget.load(std::memory_order_relaxed);
    if (!gameMode || !mem::plausibleObject(gameMode))
      return false;
    // Only if something is actually in hand: with an empty hand the engine's
    // use path is a no-op that still costs a round of inventory sync.
    const auto held = heldItem();
    if (held.slot < 0)
      return false;
    return g_useItemOriginal(gameMode);
  }

  bool useItem() override {
    // "Use item" is an input action, not a direct engine call: the input layer
    // is what applies the correct item-use semantics for the current context
    // (bucket placement, rocket boost, chorus fruit, ...).
    return Bot::instance().requestUse();
  }

  bool startFlying() override {
    // Jumping while an elytra is equipped is what starts flight; the input
    // bridge owns that write.
    return Bot::instance().requestJump();
  }

  void steerMovement(const Vec2 &move, bool jump, bool sprint) override {
    Bot::instance().setMoveInput(move, jump, sprint);
  }

  void lookAt(const Vec3 &point) override { Bot::instance().requestLook(point); }

  void toast(std::string_view text) override { Bot::instance().toast(text); }

  void log(int level, std::string_view text) override {
    Log::raw(level, text);
  }
};

EngineAccess gAccess;

} // namespace

// ── Game ───────────────────────────────────────────────────────────────────
struct Game::Impl {
  EngineStatus status;
  Resolved resolved;
  std::atomic<bool> installed{false};
};

Game &Game::instance() {
  static Game game;
  return game;
}

Game::Game() : mImpl(new Impl()) {}

bool Game::ready() const { return mImpl->status.ready; }

const EngineStatus &Game::status() const { return mImpl->status; }

std::filesystem::path &dataDirStorage() {
  static std::filesystem::path dir;
  return dir;
}

void Game::setDataDir(std::filesystem::path dir) { dataDirStorage() = std::move(dir); }

const std::filesystem::path &Game::dataDir() { return dataDirStorage(); }

IGameAccess &Game::access() { return gAccess; }

ViewRotation Game::viewRotation() const { return gAccess.viewRotation(); }

void Game::onLocalTick() {
  // Both run on the game thread: the bot's state machine first (so the HUD shows
  // this tick's state), then the overlay submission.  Hud::onGameTick() throttles
  // itself and is safe when the bot is disabled, which is exactly when the panel
  // still needs to say "off".
  Bot::instance().onLocalTick();
  Hud::instance().onGameTick();
}

EngineStatus Game::install() {
  EngineStatus &status = mImpl->status;
  status = {};

  if (mImpl->installed.load())
    return status;

  if (!mem::refreshMaps()) {
    status.detail = "libminecraftpe.so is not mapped yet";
    Log::w("[gate] {}", status.detail);
    return status;
  }

  const auto module = mem::minecraftModule();
  Log::i("[gate] libminecraftpe.so base={:#x} size={:#x}", module.base, module.size);

  Resolved &r = mImpl->resolved;

  for (const auto &def : sig::kDefinitions) {
    std::size_t matches = 0;
    const auto address = scanDefinition(def, matches);
    if (matches == 1 && address) {
      r.address[def.id] = address;
      r.source[def.id] = "scan";
    } else if (matches > 1) {
      Log::w("[sig] {} ambiguous ({} matches) - refused", def.name, matches);
    }
  }

  // Fingerprint what we found against the known builds, then (only if the
  // pattern for a required anchor failed) fall back to that build's rva.
  const auto *profile = matchProfile(r);
  if (profile) {
    status.build = profile->name;
    r.profile = profile;
    for (const auto &entry : profile->entries) {
      if (entry.id == sig::Count || entry.rva == 0)
        continue;
      if (r.address[entry.id])
        continue;
      r.address[entry.id] = module.base + entry.rva;
      r.source[entry.id] = "rva";
    }
  } else {
    status.build = "unlisted";
    learnBuild(r, module);
  }

  logResolved(r);

  // Always leave behind a digest of what the scan saw.  On an unlisted build it
  // is the only way to measure the anchors: the library is far too large to
  // move off the device, so the measurement has to happen where it is mapped.
  writeBuildReport(r, status, module);

  for (const auto &def : sig::kDefinitions) {
    if (def.required && !r.address[def.id])
      status.missing.push_back(def.name);
  }

  if (!r.address[sig::LocalPlayerApplyTurnDelta] || !r.address[sig::GameModeAttack] ||
      !r.address[sig::NormalTick]) {
    status.detail = "core anchors unresolved - refusing to run";
    Log::e("[gate] {}", status.detail);
    return status;
  }

  g_isPlayer = reinterpret_cast<IsPlayerFn>(r.fn(sig::ActorIsPlayer));
  g_fetchNearby = reinterpret_cast<FetchNearbyFn>(r.fn(sig::ActorFetchNearbyActorsSorted));

  if (!g_isPlayer && !status.missing.empty())
    Log::w("[gate] ActorIsPlayer unavailable - falling back to category bits");

  const bool hookedAttack =
      pl::memory::hook(r.fn(sig::GameModeAttack),
                       reinterpret_cast<void *>(&attackDetour),
                       reinterpret_cast<void **>(&g_attackOriginal),
                       pl::memory::HookPriority::Normal) == 0;

  const bool hookedTurn =
      pl::memory::hook(r.fn(sig::LocalPlayerApplyTurnDelta),
                       reinterpret_cast<void *>(&applyTurnDeltaDetour),
                       reinterpret_cast<void **>(&g_applyTurnDeltaOriginal),
                       pl::memory::HookPriority::Normal) == 0;

  const bool hookedTick =
      pl::memory::hook(r.fn(sig::NormalTick),
                       reinterpret_cast<void *>(&normalTickDetour),
                       reinterpret_cast<void **>(&g_normalTickOriginal),
                       pl::memory::HookPriority::Normal) == 0;

  if (!hookedAttack || !hookedTurn || !hookedTick) {
    status.detail = "hook installation failed";
    Log::e("[gate] attack={} turn={} tick={}", hookedAttack, hookedTurn, hookedTick);
    uninstall();
    return status;
  }

  // ── optional: per-frame client update (hotbar packet path) ──────────────
  // Not fatal: without it the bot still works, it just cannot switch slots.
  const bool hookedClientUpdate =
      r.address[sig::ClientInstanceUpdate] != 0 &&
      pl::memory::hook(r.fn(sig::ClientInstanceUpdate),
                       reinterpret_cast<void *>(&clientUpdateDetour),
                       reinterpret_cast<void **>(&g_clientUpdateOriginal),
                       pl::memory::HookPriority::Normal) == 0;

  Hotbar::instance().bind(
      reinterpret_cast<Hotbar::SendToServerFn>(r.fn(sig::LoopbackPacketSenderSendToServer)),
      reinterpret_cast<Hotbar::GetPacketSenderFn>(r.fn(sig::ClientInstanceGetPacketSender)),
      reinterpret_cast<Hotbar::CreatePacketFn>(r.fn(sig::MinecraftPacketsCreatePacket)));
  if (!hookedClientUpdate)
    Log::w("[gate] no per-frame update hook; hotbar switching needs the client instance");

  // ── optional: world-space highlight ────────────────────────────────────
  // Requires the render anchors *and* the engine's line material.  If any of
  // them is missing we do not install the hook at all, so there is no detour
  // running for nothing.
  const auto lineMaterial = resolveLineMaterial(r);
  Highlight::instance().bindFunctions(
      reinterpret_cast<Highlight::TessBeginFn>(r.fn(sig::TessellatorBegin)),
      reinterpret_cast<Highlight::TessColorFn>(r.fn(sig::TessellatorColor)),
      reinterpret_cast<Highlight::TessVertexFn>(r.fn(sig::TessellatorVertex)),
      reinterpret_cast<Highlight::RenderMeshFn>(r.fn(sig::MeshHelpersRenderMeshImmediately)),
      lineMaterial);

  if (Highlight::instance().available() && r.address[sig::RenderLevel]) {
    const bool hookedRender =
        pl::memory::hook(r.fn(sig::RenderLevel),
                         reinterpret_cast<void *>(&renderLevelDetour),
                         reinterpret_cast<void **>(&g_renderLevelOriginal),
                         pl::memory::HookPriority::Normal) == 0;
    if (!hookedRender)
      Log::w("[gate] RenderLevel hook failed; player highlight disabled");
  } else {
    Log::w("[gate] world-space highlight unavailable; no RenderLevel hook installed");
  }

  g_resolved.store(true);
  mImpl->installed.store(true);

  status.ready = true;
  status.detail = "ready";
  // The report was written before the profile was known to be usable; rewrite it
  // now that every optional anchor has had its chance to resolve.
  writeBuildReport(r, status, module);
  Log::i("[gate] build={} ready (profile={})", status.build,
         profile ? profile->name : "none");
  return status;
}

void Game::uninstall() {
  if (!mImpl->installed.exchange(false))
    return;

  g_resolved.store(false);

  if (g_normalTickOriginal)
    pl::memory::unhook(mImpl->resolved.fn(sig::NormalTick),
                       reinterpret_cast<void *>(&normalTickDetour));
  if (g_applyTurnDeltaOriginal)
    pl::memory::unhook(mImpl->resolved.fn(sig::LocalPlayerApplyTurnDelta),
                       reinterpret_cast<void *>(&applyTurnDeltaDetour));
  if (g_attackOriginal)
    pl::memory::unhook(mImpl->resolved.fn(sig::GameModeAttack),
                       reinterpret_cast<void *>(&attackDetour));

  g_normalTickOriginal = nullptr;
  g_applyTurnDeltaOriginal = nullptr;
  g_attackOriginal = nullptr;

  g_attackTarget.store(nullptr);
  g_localPlayer.store(nullptr);
  g_lastAttackActor.store(nullptr);
}

} // namespace levimace
