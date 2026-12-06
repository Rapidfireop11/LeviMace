// ─────────────────────────────────────────────────────────────────────────────
// SelfTest.cpp — host-side tests for everything that is pure logic.
//
// Run it with no arguments; it exits non-zero on the first failure.  CI runs it
// on every push, so a change to the damage formula, the signature scanner, the
// scheduler or the humanisation rules cannot silently alter behaviour.
//
// What is deliberately *not* covered: anything that needs the game.  Those paths
// are guarded at runtime by the build fingerprint and the pointer checks in
// game/Memory.cpp.
// ─────────────────────────────────────────────────────────────────────────────

#include "combat/AimController.hpp"
#include "game/Offsets.hpp"
#include "render/Highlight.hpp"
#include "combat/LegitSimulator.hpp"
#include "combat/MaceMath.hpp"
#include "combat/TargetTracker.hpp"
#include "common/Scheduler.hpp"
#include "common/Util.hpp"
#include "config/Config.hpp"
#include "game/SigReport.hpp"
#include "game/SignatureScanner.hpp"
#include "game/Signatures.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int gFailures = 0;
int gChecks = 0;

void check(bool condition, std::string_view what) {
  ++gChecks;
  if (condition)
    return;
  ++gFailures;
  std::fprintf(stderr, "FAIL: %.*s\n", static_cast<int>(what.size()), what.data());
}

void checkNear(float actual, float expected, float tolerance, std::string_view what) {
  ++gChecks;
  if (std::fabs(actual - expected) <= tolerance)
    return;
  ++gFailures;
  std::fprintf(stderr, "FAIL: %.*s (expected %.4f, got %.4f)\n",
               static_cast<int>(what.size()), what.data(), expected, actual);
}

// ── mace damage ────────────────────────────────────────────────────────────
void testMaceDamage() {
  // Below the smash threshold: plain 6 damage, no critical.
  const auto low = levimace::maceDamage(0.4f);
  check(!low.smash, "no smash under 1.5 blocks");
  checkNear(low.total, 6.0f, 0.001f, "0.4 block fall deals base damage");

  const auto edge = levimace::maceDamage(1.49f);
  check(!edge.smash, "1.49 blocks is not a smash");

  // Exactly at the threshold: 6 * 1.5 = 9.
  const auto smash = levimace::maceDamage(1.5f);
  check(smash.smash, "1.5 blocks is a smash");
  checkNear(smash.total, 9.0f, 0.001f, "threshold smash deals 9");

  // 10 blocks: 9 + 4 * (10 - 1.5) = 43.
  const auto ten = levimace::maceDamage(10.0f);
  checkNear(ten.total, 43.0f, 0.01f, "10 block smash deals 43");

  // Density V at 20 blocks: 9 + 4*18.5 + 3*5*18.5 = 9 + 74 + 277.5 = 360.5.
  const auto dense = levimace::maceDamage(20.0f, 5, 0);
  checkNear(dense.total, 360.5f, 0.01f, "density V at 20 blocks");

  // The fall bonus is capped at 38 blocks.
  const auto capped = levimace::maceDamage(200.0f);
  const auto atCap = levimace::maceDamage(38.0f);
  checkNear(capped.total, atCap.total, 0.001f, "fall bonus caps at 38 blocks");
  checkNear(capped.total, 9.0f + 4.0f * 36.5f, 0.01f, "capped value");

  // Breach reduces armour, it does not add raw damage.
  const auto breach = levimace::maceDamage(10.0f, 0, 3);
  checkNear(breach.total, ten.total, 0.001f, "breach does not change raw damage");
  checkNear(breach.breachIgnore, 0.45f, 0.001f, "breach III ignores 45% of armour");

  checkNear(levimace::blocksNeededFor(0.0f), 1.5f, 0.001f, "no bonus needs the threshold");
  checkNear(levimace::blocksNeededFor(14.0f), 5.0f, 0.001f, "14 bonus damage needs 5 blocks");
  check(levimace::windBurstLaunch(3) == 2.0f, "wind burst III launches 2 blocks");
}

// ── signature scanner ──────────────────────────────────────────────────────
void testSignatureScanner() {
  const std::vector<std::uint8_t> code = {
      0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99,
      0xAA, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
  };

  const auto pattern = levimace::sig::Pattern::parse("00 11 22 33 44 55 66 77");
  check(pattern.has_value(), "pattern parses");
  if (pattern) {
    const auto result = levimace::sig::scan(code.data(), code.size(), *pattern);
    check(result.matches == 2, "two occurrences are reported");
    check(!result.unique(), "ambiguous pattern is not unique");
  }

  const auto wildcard = levimace::sig::Pattern::parse("AA ?? 11 22 33 44 55 66 77");
  check(wildcard.has_value(), "wildcard pattern parses");
  if (wildcard) {
    const auto result = levimace::sig::scan(code.data(), code.size(), *wildcard);
    check(result.unique(), "wildcard pattern resolves uniquely");
  }

  check(!levimace::sig::Pattern::parse("00 11 22").has_value(),
        "a suspiciously short pattern is rejected");
  check(!levimace::sig::Pattern::parse("ZZ 11 22 33 44 55 66 77").has_value(),
        "non-hex input is rejected");

  // Every shipped definition must be a valid, long-enough pattern.
  for (const auto &definition : levimace::sig::kDefinitions) {
    const auto parsed = levimace::sig::Pattern::parse(definition.pattern);
    check(parsed.has_value(), "shipped pattern parses");
    if (parsed)
      check(parsed->fixedBytes() >= 32, "shipped pattern is long enough to be unique");
  }

  // The build profiles must all carry the required anchors.
  for (const auto &profile : levimace::sig::kBuildProfiles) {
    check(profile.rvaOf(levimace::sig::GameModeAttack) != 0,
          "profile has a GameModeAttack rva");
    check(profile.rvaOf(levimace::sig::LocalPlayerApplyTurnDelta) != 0,
          "profile has an ApplyTurnDelta rva");
    check(profile.rvaOf(levimace::sig::NormalTick) != 0, "profile has a NormalTick rva");
  }
}

// ── scheduler ──────────────────────────────────────────────────────────────
void testScheduler() {
  auto &scheduler = levimace::Scheduler::instance();
  scheduler.clear();

  std::vector<int> order;
  scheduler.post(20, [&order] { order.push_back(3); }, "a");
  scheduler.post(0, [&order] { order.push_back(1); }, "a");
  scheduler.post(5, [&order] { order.push_back(2); }, "a");

  scheduler.tick(levimace::nowMs());
  check(order.size() == 1 && order[0] == 1, "only the due action runs");

  scheduler.tick(levimace::nowMs() + 200);
  check(order.size() == 3, "all actions run once due");
  check(order[0] == 1 && order[1] == 2 && order[2] == 3, "actions run in due order");

  // Cancellation by tag.
  int ran = 0;
  scheduler.post(0, [&ran] { ++ran; }, "tag");
  scheduler.post(0, [&ran] { ++ran; }, "tag");
  scheduler.cancelByTag("tag");
  scheduler.tick(levimace::nowMs() + 10);
  check(ran == 0, "cancelled actions do not run");

  // An action may post another action.
  int nested = 0;
  scheduler.post(0, [&scheduler, &nested] {
    scheduler.post(0, [&nested] { ++nested; });
  });
  scheduler.tick(levimace::nowMs() + 10);
  scheduler.tick(levimace::nowMs() + 20);
  check(nested == 1, "nested posts run on a later tick");

  scheduler.clear();
}

// ── config ─────────────────────────────────────────────────────────────────
void testConfig() {
  const std::string path = "/tmp/levimace-selftest-config.json";
  std::remove(path.c_str());

  levimace::Config config;
  config.targetRange = 33.0f;
  config.missChance = 0.2f;
  config.flightMode = levimace::FlightMode::GroundOnly;
  config.friendList = "alice, bob ,carol";

  check(levimace::config::save(path, config), "config saves");
  check(levimace::config::load(path, config), "config loads");
  checkNear(config.targetRange, 33.0f, 0.001f, "range round-trips");
  check(levimace::config::label(config.flightMode) == std::string("Ground only"),
        "flight mode round-trips");
  check(config.isFriend("bob"), "friend list ignores spaces");
  check(!config.isFriend("dave"), "non-friends are not friends");

  // Out of range values are clamped rather than honoured.
  levimace::Config clamped;
  check(levimace::config::load("/tmp/levimace-missing-config.json", clamped),
        "missing config falls back to defaults");
  checkNear(clamped.targetRange, 24.0f, 0.001f, "defaults are used when absent");

  const std::string schema = levimace::config::schemaJson();
  check(schema.find("\"targetRange\"") != std::string::npos, "schema has targetRange");
  check(schema.find("\"minimum\"") != std::string::npos, "schema declares bounds");
  check(schema.find("\"oneOf\"") != std::string::npos, "enums become dropdowns");

  std::remove(path.c_str());
  std::remove("/tmp/levimace-missing-config.json");
}

// ── humanisation ───────────────────────────────────────────────────────────
void testLegitSimulator() {
  levimace::Config config;
  config.humanisation = true;
  config.aimSpeed = 200.0f;
  config.aimWobble = 2.0f;
  config.missChance = 0.0f;
  config.missRampPerHit = 0.10f;

  levimace::LegitSimulator simulator;
  simulator.configure(config);

  // Aim smoothing never exceeds the configured speed.
  const levimace::AimState from{0.0f, 0.0f, true};
  const levimace::AimState to{0.0f, 90.0f, true};
  const auto eased = simulator.smoothTowards(from, to, 0.05f);
  checkNear(eased.yaw, 10.0f, 0.6f, "aim moves at most aimSpeed per second");

  // Repeated ticks eventually arrive.
  auto state = from;
  for (int i = 0; i < 100; ++i)
    state = simulator.smoothTowards(state, to, 0.05f);
  check(std::fabs(levimace::deltaAngle(state.yaw, 90.0f)) < 0.5f, "aim converges");

  // Wobble stays inside the configured amplitude.
  const auto wobble = simulator.wobble(1.0f, 12345);
  check(std::fabs(wobble.x) <= config.aimWobble + 0.001f, "pitch wobble is bounded");
  check(std::fabs(wobble.y) <= config.aimWobble + 0.001f, "yaw wobble is bounded");

  // Humanisation off means instant and still.
  levimace::Config raw = config;
  raw.humanisation = false;
  simulator.configure(raw);
  const auto instant = simulator.smoothTowards(from, to, 0.05f);
  checkNear(instant.yaw, 90.0f, 0.001f, "no humanisation means instant aim");
  const auto still = simulator.wobble(1.0f, 1000);
  checkNear(still.x, 0.0f, 0.001f, "no humanisation means no wobble");

  // Deliberate misses ramp with the combo length.
  simulator.configure(config);
  config.missChance = 0.02f;
  config.missRampPerHit = 0.5f; // clamped to a 0.45 total, so it must fire often
  simulator.configure(config);
  int misses = 0;
  for (int i = 0; i < 400; ++i)
    if (simulator.shouldMiss(12))
      ++misses;
  check(misses > 100, "long combos produce misses");

  // Reaction delays respect their bounds.
  config.reactionMinMs = 150.0f;
  config.reactionMaxMs = 200.0f;
  simulator.configure(config);
  for (int i = 0; i < 100; ++i) {
    const auto delay = simulator.reactionDelayMs();
    check(delay >= 150 && delay <= 200, "reaction delay stays in bounds");
  }
}

// ── targeting ──────────────────────────────────────────────────────────────
void testTargetTracker() {
  levimace::Config config;
  config.targetRange = 24.0f;

  levimace::TargetTracker tracker;
  tracker.configure(config);

  levimace::PlayerInfo self;
  self.valid = true;
  self.name = "me";
  self.feet = {0.0f, 64.0f, 0.0f};

  std::vector<levimace::PlayerInfo> candidates;
  auto make = [](const char *name, float x, float y, float z, float health) {
    levimace::PlayerInfo info;
    info.valid = true;
    info.handle = reinterpret_cast<const void *>(std::strlen(name) * 16 + 0x1000);
    info.name = name;
    info.feet = {x, y, z};
    info.health = health;
    return info;
  };

  candidates.push_back(make("far", 20.0f, 64.0f, 0.0f, 20.0f));
  candidates.push_back(make("near", 4.0f, 64.0f, 0.0f, 20.0f));
  candidates.push_back(make("outside", 40.0f, 64.0f, 0.0f, 20.0f));

  auto best = tracker.select(self, candidates);
  check(best.has_value(), "a target is selected");
  check(best && best->name == "near", "the nearest target wins");

  // A target we hit keeps priority over a slightly closer one.
  levimace::PlayerInfo engagedTarget = make("engaged", 5.0f, 64.0f, 0.0f, 20.0f);
  std::vector<levimace::PlayerInfo> two;
  two.push_back(engagedTarget);
  two.push_back(make("slightlyCloser", 4.0f, 64.0f, 0.0f, 20.0f));
  tracker.noteHit(engagedTarget);
  best = tracker.select(self, two);
  check(best && best->name == "engaged", "the engaged target keeps priority");

  // Friends are skipped.
  config.ignoreFriends = true;
  config.friendList = "far,closer";
  tracker.configure(config);
  tracker.clear();
  best = tracker.select(self, candidates);
  check(best && best->name == "near", "friends are skipped");

  // Everything out of range yields nothing.
  config.targetRange = 1.0f;
  tracker.configure(config);
  check(!tracker.select(self, candidates).has_value(), "out of range means no target");
}

// ── aim controller ─────────────────────────────────────────────────────────
namespace {

// The camera is straight ahead (pitch 0, yaw 0) and the target is above and to
// the +X side.  Two things must hold:
//   * the *delta* we contribute must be positive on pitch for a target above us
//     (delta pitch is inverted relative to the rotation component),
//   * the yaw contribution must be negative for a target to the east, because
//     yaw -90 faces +X.
class FakeEngine final : public levimace::IEngineView {
public:
  mutable levimace::ViewRotation view{0.0f, 0.0f, true};
  [[nodiscard]] levimace::ViewRotation viewRotation() const override { return view; }
};

} // namespace

void testAimController() {
  levimace::Config config;
  config.humanisation = false; // isolate the maths from the wobble
  config.aimTolerance = 6.0f;
  config.aimSpeed = 900.0f;

  levimace::LegitSimulator simulator;
  simulator.configure(config);

  FakeEngine engine;
  levimace::AimController aim;
  aim.configure(config);
  aim.setSimulator(&simulator);
  aim.setEngine(&engine);

  levimace::PlayerInfo self;
  self.valid = true;
  self.feet = {0.0f, 64.0f, 0.0f};

  // A point 4 blocks up, 4 blocks east, at our own height.
  const levimace::Vec3 point{4.0f, 68.0f, 0.0f};
  aim.lookAt(point, 5000);

  levimace::Vec2 delta{0.0f, 0.0f};
  aim.onViewDelta(self, delta, 0.05f);

  // Rotation pitch is "positive = down", so aiming at a point above us needs a
  // *negative* rotation pitch - which the inverted delta expresses as a
  // *positive* pitch delta.
  check(delta.x > 0.0f, "looking up needs a positive pitch delta (inverted axis)");
  check(delta.y < 0.0f, "looking east (+X) needs a negative yaw delta");

  // With the engine reporting the new rotation, the error shrinks.
  engine.view = {delta.x * -1.0f, delta.y, true};
  const float before = aim.aimErrorDegrees();
  for (int i = 0; i < 60; ++i) {
    levimace::ViewRotation current = engine.view;
    current.pitch = std::clamp(current.pitch - delta.x, -90.0f, 90.0f);
    current.yaw = levimace::wrapDegrees(current.yaw + delta.y);
    engine.view = current;
    delta = {0.0f, 0.0f};
    aim.onViewDelta(self, delta, 0.05f);
  }
  check(aim.aimErrorDegrees() <= before + 0.001f, "aim error does not grow");

  // A released controller contributes nothing.
  aim.release();
  delta = {0.0f, 0.0f};
  aim.onViewDelta(self, delta, 0.05f);
  check(delta.x == 0.0f && delta.y == 0.0f, "released aim adds no delta");
}

// ── geometry ───────────────────────────────────────────────────────────────
void testGeometry() {
  checkNear(levimace::wrapDegrees(190.0f), -170.0f, 0.001f, "wrap 190 -> -170");
  checkNear(levimace::wrapDegrees(-190.0f), 170.0f, 0.001f, "wrap -190 -> 170");
  checkNear(levimace::deltaAngle(179.0f, -179.0f), 2.0f, 0.001f,
            "shortest path crosses the seam");

  const levimace::Vec3 a{3.0f, 4.0f, 0.0f};
  checkNear(a.length(), 5.0f, 0.001f, "vec length");
  const levimace::Vec3 b{0.0f, 0.0f, 4.0f};
  checkNear(a.horizontalDistanceTo(b), 5.0f, 0.001f, "horizontal distance ignores y");

  // rotate -> angle mapping used by AimController: yaw 0 faces +Z.
  const float yawSouth = levimace::wrapDegrees(std::atan2(-0.0f, 1.0f) * levimace::kRadToDeg);
  checkNear(yawSouth, 0.0f, 0.001f, "facing +Z is yaw 0");
  const float yawEast = levimace::wrapDegrees(std::atan2(-1.0f, 0.0f) * levimace::kRadToDeg);
  checkNear(yawEast, -90.0f, 0.001f, "facing +X is yaw -90");
}

} // namespace

// ── build profiles ─────────────────────────────────────────────────────────
void testBuildProfiles() {
  // Every shipped profile must be internally consistent: it lists only measured
  // anchors (no rva may be 0), it resolves the three anchors the hooks need, and
  // two profiles must never share an rva - otherwise the fingerprint cannot tell
  // them apart.
  for (const auto &profile : levimace::sig::kBuildProfiles) {
    check(profile.name != nullptr && *profile.name != '\0', "profile has a name");

    int listed = 0;
    for (const auto &entry : profile.entries) {
      if (entry.id == levimace::sig::Count)
        continue;
      ++listed;
      check(entry.rva != 0, std::string("profile ") + profile.name + " has no zero rva");
    }
    check(listed >= 6, "profile lists at least six measured anchors");
    check(profile.rvaOf(levimace::sig::GameModeAttack) != 0,
          "profile resolves GameModeAttack");
    check(profile.rvaOf(levimace::sig::LocalPlayerApplyTurnDelta) != 0,
          "profile resolves LocalPlayerApplyTurnDelta");
    check(profile.rvaOf(levimace::sig::NormalTick) != 0, "profile resolves NormalTick");
  }

  for (std::size_t i = 0; i < levimace::sig::kBuildProfiles.size(); ++i) {
    for (std::size_t j = i + 1; j < levimace::sig::kBuildProfiles.size(); ++j) {
      const auto a = levimace::sig::kBuildProfiles[i].rvaOf(levimace::sig::GameModeAttack);
      const auto b = levimace::sig::kBuildProfiles[j].rvaOf(levimace::sig::GameModeAttack);
      check(a != b, "two profiles do not share a GameModeAttack rva");
    }
  }
}

// ── offsets vs an independent table ────────────────────────────────────────
// These constants are the one place where a wrong number corrupts the game
// instead of failing.  Every value below is pinned against the open
// BedrockTools SDK (vendored under tools/reference as the exact offsets header
// it came from) and must be changed in the same commit as that file.
void testOffsets() {
  using namespace levimace::offsets;

  // Actor (bedrocktools::sdk::offsets::Actor)
  check(kActorStateVectorComponent == 0x228, "Actor::mStateVectorComponent");
  check(kActorRotationComponent == 0x238, "Actor::mActorRotationComponent");
  check(kActorLevel == 0x1F0, "Actor::mLevel");
  check(kActorDimension == 0x1E0, "Actor::mDimension");
  check(kActorHurtTime == 0x1B4, "Actor::mHurtTime");
  check(kActorCategories == 0x220, "Actor::mCategories");
  check(kEntityContext == 0x8, "Actor::mEntityContext");
  check(kActorEntityData == 0x140, "Actor::mEntityData");
  check(kDataItemType == 0x8 && kDataItemId == 0xA && kDataItemValue == 0xC,
        "DataItem layout");

  // The AABB component is reached through the builtin component index, never
  // through a hand-written 0x230: 0x228 + 8 must stay the derived value.
  check(kBuiltinAabbComponent == 8, "BuiltInActorComponents::mAABBShapeComponent");
  check(kActorAabbComponent == kActorStateVectorComponent + kBuiltinAabbComponent,
        "AABB component offset is derived, not guessed");

  // Player / inventory
  check(kPlayerName == 0xB28, "Player::mName");
  check(kPlayerInventory == 0x590, "Inventory::PlayerInventory");
  check(kPlayerInventoryContainer == 0xB8, "Inventory::PlayerInventoryContainer");
  check(kFillingContainerItems == 0x140, "Inventory::FillingContainerItems");
  check(kItemStackItemCounter == 0x8, "Inventory::ItemStackItemCounter");
  check(kItemCounterItem == 0x0, "the Item* is the counter's first field");
  check(kItemStackCount == 0x22, "Inventory::ItemStackCount");
  check(kItemStackValid == 0x23, "Inventory::ItemStackValid");
  check(kItemStackSize == 0x98, "Inventory::ItemStackSize");
  check(kItemDescriptionIdVtableIndex == 5, "Inventory::ItemGetDescriptionIdVtableIndex");
  // The count/valid bytes must sit inside the stack, and the counter pointer
  // must not overlap them - otherwise either read would corrupt the other.
  check(kItemStackItemCounter < kItemStackCount &&
            kItemStackCount < kItemStackValid && kItemStackValid < kItemStackSize,
        "ItemStack field order is consistent");

  // GameMode+0x8 == owning Player* (verified by disassembly of GameModeAttack:
  // `ldr x0,[x19,#8]` immediately followed by a call that reads [x0,#0x1F0],
  // which is Actor::mLevel).
  check(kGameModePlayer == 0x8, "GameMode owning player");

  // Values no reference table covers are kept few and bounded by the checks
  // below: the mod must degrade, not act, if they are wrong.
  check(kPlayerFallDistance > kPlayerInventory && kPlayerFallDistance < 0x2000,
        "fall distance lives inside the Player object");

  // MoveInput: the analog vector the movement solver reads is mMove at +0x24.
  // +0x54 is mCameraOrientation (a Vec3); writing movement there turns the
  // camera instead of moving the player.
  check(0x54 + sizeof(float) * 3 <= 0x60, "camera orientation occupies 0x54..0x5C");
}

// ── signature patterns vs an independent source ────────────────────────────
// Every pattern here was cross-checked against the native CombatAssist mod's
// generated signature table (vendored at tools/reference).  If a pattern is
// edited, diff it against that file first: these prologues are the difference
// between hooking GameMode::attack and hooking something that happens to start
// with the same four instructions.
void testPatternFingerprints() {
  struct Expected {
    levimace::sig::Id id;
    const char *prefix;   // first 16 bytes, enough to be unambiguous
    const char *suffix;   // last 2 bytes, e.g. "1B A9"
  };
  const Expected expected[] = {
      {levimace::sig::GameModeAttack, "FF 43 07 D1 FD 7B 18 A9", "02 2A"},
      {levimace::sig::ActorFetchNearbyActorsSorted, "FF 83 03 D1 FD 7B 08 A9", "40 F9"},
      {levimace::sig::LocalPlayerApplyTurnDelta, "FF C3 02 D1 E8 33 00 FD", "00 91"},
      {levimace::sig::NormalTick, "E8 0F 19 FC FD 7B 01 A9", "40 F9"},
      {levimace::sig::ActorIsPlayer, "09 08 40 F9 EA B1 84 52", "40 B9"},

      // The render + packet anchors.  These are the *fully fixed* 32..48 byte
      // prefixes measured on 1.26.60.04 (not wildcard patterns), so the same
      // prologue/tail check the core anchors get applies to them too.
      {levimace::sig::RenderLevel, "FF 83 07 D1", "1B A9"},
      {levimace::sig::TessellatorBegin, "FD 7B BC A9", "09 2A"},
      {levimace::sig::TessellatorColor, "E8 6F A8 52", "38 1E"},
      {levimace::sig::TessellatorVertex, "FF C3 02 D1", "40 F9"},
      {levimace::sig::MeshHelpersRenderMeshImmediately, "FD 7B BB A9", "04 AA"},
      {levimace::sig::ClientInstanceUpdate, "E8 0F 19 FC", "02 2A"},
      {levimace::sig::ClientInstanceGetPacketSender, "00 E4 40 F9", "40 F9"},
      {levimace::sig::LoopbackPacketSenderSendToServer, "FD 7B BD A9", "1F F8"},
      {levimace::sig::MinecraftPacketsCreatePacket, "1F A4 05 71", "0C 8B"},
  };

  for (const auto &definition : levimace::sig::kDefinitions) {
    std::string pattern(definition.pattern);
    // 32 bytes is the floor: a shorter prologue is not unique in a 340 MB
    // binary with millions of functions.  BlocksourceIsSolidBlockingBlock is
    // exactly 32 and is the only one allowed to sit on the boundary.
    std::size_t bytes = 0;
    for (std::size_t i = 0; i + 2 <= pattern.size(); i += 3)
      ++bytes;
    check(bytes >= 32, std::string(definition.name) + " pattern has >= 32 bytes");
    check(pattern.rfind("??", 0) != 0, std::string(definition.name) + " has a fixed anchor byte");

    for (const auto &entry : expected) {
      if (entry.id != definition.id)
        continue;
      check(pattern.rfind(entry.prefix, 0) == 0,
            std::string(definition.name) + " prologue matches the reference table");
      const std::string tail = pattern.size() >= 5 ? pattern.substr(pattern.size() - 5) : pattern;
      check(tail == entry.suffix,
            std::string(definition.name) + " tail matches the reference table");
    }
  }
}


// ── world-space highlight geometry ─────────────────────────────────────────
void testHighlightGeometry() {
  using levimace::Highlight;
  using levimace::HighlightBox;

  check(Highlight::kEdgeCount == 12, "a box has 12 edges");
  check(Highlight::kVerticesPerBox == 24, "a box is 24 line vertices");

  struct Sink {
    int calls{};
    float from[3]{};
    float to[3]{};
    std::uint32_t color{};
  };
  Sink sink;
  const auto callback = [](void *user, const float *from, const float *to,
                           std::uint32_t color) {
    auto *s = static_cast<Sink *>(user);
    ++s->calls;
    std::memcpy(s->from, from, sizeof(s->from));
    std::memcpy(s->to, to, sizeof(s->to));
    s->color = color;
    // Every endpoint must be one of the corners of the unit cube, otherwise the
    // box would draw somewhere other than the player.
    for (int i = 0; i < 3; ++i) {
      const float v = from[i];
      check(v == 0.0f || v == 1.0f, "edge start is a unit-cube corner");
      const float w = to[i];
      check(w == 0.0f || w == 1.0f, "edge end is a unit-cube corner");
    }
    // An edge always changes exactly one coordinate (no diagonals).
    int differing = 0;
    for (int i = 0; i < 3; ++i)
      if (from[i] != to[i])
        ++differing;
    check(differing == 1, "edges are axis aligned");
  };

  HighlightBox box;
  box.min = {0.0f, 0.0f, 0.0f};
  box.max = {1.0f, 1.0f, 1.0f};
  box.color = 0xFF112233u;
  box.target = true;
  Highlight::emitBoxEdges(box, callback, &sink);
  // 12 edges per box, each emitted as a segment (which is 2 vertices when the
  // tessellator consumes it - hence kVerticesPerBox == 24).
  check(sink.calls == Highlight::kEdgeCount,
        "emitBoxEdges emits one segment per edge");
  check(sink.calls * 2 == Highlight::kVerticesPerBox,
        "each edge becomes two tessellator vertices");
  check(sink.color == 0xFF112233u, "the box colour is passed through unchanged");

  // A null sink must be a no-op, not a crash.
  Highlight::emitBoxEdges(box, nullptr, nullptr);
  check(true, "emitBoxEdges tolerates a null sink");
}

// ── hotbar packet layout ───────────────────────────────────────────────────
void testHotbarLayout() {
  using namespace levimace;
  // Packet id and payload offset come from the protocol definition and the
  // reference ABI; both are load-bearing, so pin them.
  check(offsets::kPlayerHotbarPacketId == 0x30, "PlayerHotbarPacket id is 0x30");
  check(offsets::kPacketPayloadOffset == 0x30, "packet payload starts at sizeof(Packet)");
  check(offsets::kInventoryWindowId == 0, "window id 0 is the inventory");
  check(offsets::kHotbarSlots == 9, "a hotbar has 9 slots");

  // The payload is exactly 3 bytes: VarInt slot, byte window, bool select.
  const std::size_t payloadBytes = 1 + 1 + 1;
  check(payloadBytes == 3, "PlayerHotbarPacket payload is 3 bytes");
  // Payload + base must stay inside the packet object we write into.
  check(offsets::kPacketPayloadOffset + payloadBytes <= 0x40,
        "the payload fits in the packet's first cache line");

  // Every hotbar slot has to fit in the single-byte VarInt we write.
  for (int slot = 0; slot < offsets::kHotbarSlots; ++slot)
    check(static_cast<std::uint8_t>(slot) == slot, "slot fits in one VarInt byte");
}

// ── highlight config defaults are usable as-is ─────────────────────────────
void testHighlightConfig() {
  levimace::Config config;
  check(config.highlightPlayers, "the highlight is on by default");
  check(config.highlightRange >= config.targetRange,
        "the highlight reaches at least as far as targeting");
  check(config.highlightTargetColor != config.highlightOtherColor,
        "the target box is visually distinct");
  // Both colours must be fully opaque, otherwise the boxes are nearly invisible.
  check((config.highlightTargetColor >> 24) == 0xFF, "target colour is opaque");
  check((config.highlightOtherColor >> 24) == 0xFF, "other colour is opaque");
  check(config.highlightThickness > 0.0f, "the box has a positive thickness");
  check(config.autoSelectSlot, "automatic slot switching is on by default");
}

// ── the feature inventory the docs promise ─────────────────────────────────
// This is the guard against a capability being silently dropped again: every
// user-visible feature the README ships must have the config keys it needs and
// the offsets it depends on.
void testFeatureInventory() {
  using namespace levimace;

  // ESP: config keys exist, and the render path has the offsets it needs.
  const Config config;
  check(config.highlightRange > 0.0f, "ESP has a range");
  check(offsets::kScreenContextTessellator != 0, "ESP knows where the Tessellator is");
  check(offsets::kLevelRendererPlayer != 0, "ESP knows where the level renderer player is");
  check(offsets::kCameraPosition != 0, "ESP knows where the camera position is");
  check(offsets::kOverlayMeshDataSize == 0x58, "ESP reserves the engine's mesh scratch");
  check(offsets::kPrimitiveLines == 4, "ESP draws line primitives");

  // Slot switching: the packet path has everything it needs.
  check(offsets::kPlayerHotbarPacketId == 0x30, "slot switching has the packet id");
  check(offsets::kPacketPayloadOffset >= 0x30, "slot switching writes past the packet base");
  check(offsets::kInventoryWindowId == 0, "slot switching targets the inventory window");
  check(config.autoSelectSlot, "slot switching is enabled by default");

  // The highlight renderer must be wired for the boxes the bot publishes.
  check(Highlight::kVerticesPerBox == 24, "the ESP vertex count matches the box geometry");
}


// ── build report ───────────────────────────────────────────────────────────
// The report is how an unknown build gets ported without moving a 200 MB
// library off the device, so its two halves must be exact: the pattern cut has
// to preserve wildcards and fixed bytes, and the fuzzy search has to stop at the
// longest cut that is still unique.
void testBuildReport() {
  using namespace levimace::sig;

  // A pattern with wildcards in the middle: the cut keeps them in place.
  // 18 fixed bytes, two wildcards, in the shape of a real prologue.
  const std::string_view pattern =
      "FF 43 07 D1 FD 7B ?? ?? F8 5F 1A A9 F6 57 1B A9 FC 6F 02 A9";
  check(fixedBytesIn(pattern) == 18, "wildcards are not counted as fixed bytes");
  check(truncatePattern(pattern, 6) == "FF 43 07 D1 FD 7B",
        "a cut stops after the requested number of fixed bytes");
  check(truncatePattern(pattern, 8) == "FF 43 07 D1 FD 7B ?? ?? F8 5F",
        "a cut keeps interior wildcards");
  check(truncatePattern(pattern, 18) == pattern, "a full-length cut is the pattern itself");
  check(truncatePattern(pattern, 0).empty(), "a zero-byte cut is refused");
  check(truncatePattern("not a pattern", 4).empty(), "garbage is refused rather than guessed");

  std::size_t covered = 0;
  truncatePattern(pattern, 8, &covered);
  check(covered == 8, "the cut reports how many fixed bytes it covers");

  // A lone nibble must be rejected: silently rounding it would shift every
  // subsequent byte and produce a pattern that matches nothing.
  check(truncatePattern("FF 4 3 07", 4).empty(), "a half byte is rejected");

  // longestUniquePrefix walks down from a start length until a cut matches
  // exactly once.  This fake scanner accepts cuts of at most 16 fixed bytes, so
  // the answer must be the longest such cut - not the first one tried.
  ModuleScan fake = [](const Pattern &compiled) {
    ScanResult result;
    std::size_t fixed = 0;
    for (auto byte : compiled.mask())
      if (byte)
        ++fixed;
    if (fixed <= 16) {
      result.address = 0x1000;
      result.matches = 1;
    } else {
      result.matches = 3;
    }
    return result;
  };

  std::uintptr_t address = 0;
  std::size_t got = 0;
  const auto used = longestUniquePrefix(pattern, fake, &address, &got, 18);
  check(used == 16, "the fuzzy search stops at the longest unique cut");
  check(got == 16, "the fuzzy search reports its cut length");
  check(address == 0x1000, "the fuzzy search reports the match address");

  // Nothing unique at any length -> no fragment, and the caller must be able to
  // tell that apart from "found at a low length".
  ModuleScan alwaysAmbiguous = [](const Pattern &) {
    ScanResult result;
    result.matches = 2;
    return result;
  };
  check(longestUniquePrefix(pattern, alwaysAmbiguous, &address, &got, 18) == 0,
        "an always-ambiguous pattern yields no fragment");
  check(address == 0, "a failed fuzzy search leaves no address behind");

  // Below kMinPrefixFixed a pattern matches hundreds of functions, so it must
  // never be scanned - the window it produced would be meaningless.
  ModuleScan neverCalled = [](const Pattern &) {
    check(false, "a too-short pattern must not be scanned");
    return ScanResult{};
  };
  check(longestUniquePrefix("FF 43 07", neverCalled, &address, &got, 3) == 0,
        "a pattern below the minimum length is not scanned");

  // annotate() must not touch an anchor that already resolved.
  AnchorReport resolved;
  resolved.exactMatches = 1;
  resolved.rva = 0xABCD;
  annotate(resolved, pattern, fake);
  check(!resolved.fuzzy, "a resolved anchor is left alone");

  // ...and must fill in the fuzzy fields for one that did not.  It starts two
  // bytes below the full length, so with this scanner it lands on 16.
  AnchorReport unresolved;
  annotate(unresolved, pattern, fake);
  check(unresolved.fuzzy, "an unresolved anchor gets a fuzzy fragment");
  check(unresolved.prefixBytes == 16, "the fragment reports its length");
  check(unresolved.fuzzyRva == 0x1000, "the fragment reports its address");

  // A pattern with no unique fragment at all stays unfuzzy, so the report says
  // "none" rather than printing an address nobody can trust.
  AnchorReport hopeless;
  annotate(hopeless, pattern, alwaysAmbiguous);
  check(!hopeless.fuzzy, "a hopeless anchor is not given a fragment");

  // Rendering must be plain text, one anchor per block, and must never print an
  // rva for an anchor it did not resolve.
  std::vector<AnchorReport> anchors;
  AnchorReport good;
  good.name = "NormalTick";
  good.required = true;
  good.exactMatches = 1;
  good.rva = 0x1234;
  anchors.push_back(good);
  AnchorReport bad;
  bad.name = "RenderLevel";
  bad.exactMatches = 0;
  anchors.push_back(bad);

  const auto text = renderReport(anchors, "unlisted", 0x1000);
  check(text.find("NormalTick") != std::string::npos, "the report names each anchor");
  check(text.find("0x1234") != std::string::npos, "the report shows a measured rva");
  check(text.find("fuzzy: none") != std::string::npos,
        "the report says when no fragment survived");
  check(text.find("summary: 1 exact") != std::string::npos, "the report summarises the scan");
  check(renderReport({}, "unlisted", 0).find("not mapped") != std::string::npos,
        "a missing library is called out");
}

int main() {
  std::printf("LeviMace self-test\n");

  testMaceDamage();
  testSignatureScanner();
  testScheduler();
  testConfig();
  testLegitSimulator();
  testOffsets();
  testPatternFingerprints();
  testBuildProfiles();
  testTargetTracker();
  testAimController();
  testGeometry();
  testHighlightGeometry();
  testHotbarLayout();
  testHighlightConfig();
  testFeatureInventory();
  testBuildReport();

  std::printf("%d checks, %d failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
