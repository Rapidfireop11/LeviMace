#include "bot/Bot.hpp"

#include "game/Hotbar.hpp"
#include "game/Offsets.hpp"
#include "render/Highlight.hpp"

#include "common/Log.hpp"
#include "common/Scheduler.hpp"
#include "common/Util.hpp"
#include "game/InputBridge.hpp"
#include "game/Offsets.hpp"
#include "ui/Hud.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

namespace levimace {
namespace {

// Fireworks refill slowly and one rocket is worth ~20 ticks of climb; firing
// more often than this just wastes them.
constexpr std::int64_t kFireworkIntervalMs = 650;

// While recovering we watch the ground this often.
constexpr std::int64_t kRecoveryPollMs = 60;

// A state that produces no progress for this long is abandoned.
constexpr std::int64_t kStateTimeoutMs = 12000;

// Ground smash needs a small hop so the fall distance crosses 1.5 blocks.
constexpr std::int64_t kGroundHopIntervalMs = 900;

} // namespace

Bot::Bot() { mSimulator.configure(mConfig); }

Bot &Bot::instance() {
  static Bot bot;
  return bot;
}

std::int64_t Bot::nowMs() { return levimace::nowMs(); }

void Bot::load(const Config &config, const std::string &configPath) {
  {
    std::lock_guard<std::mutex> lock(mConfigMutex);
    mConfig = config;
    mConfigPath = configPath;
  }
  loadFriendList();
  mTracker.configure(config);
  mSimulator.configure(config);
  mAim.configure(config);
  mAim.setSimulator(&mSimulator);
  mAim.setEngine(&Game::instance());

  // The highlight is a renderer concern, but it is configured here, so this is
  // the one place that keeps the two in sync on load and on reload.
  Highlight::instance().setEnabled(config.highlightPlayers);

  if (config.rngSeed != 0)
    Rng::instance().seed(config.rngSeed);

  Log::i("bot loaded (flight={} seed={:#x})", config::label(config.flightMode),
         static_cast<unsigned long long>(Rng::instance().seed()));
}

void Bot::applyConfig(const Config &config) {
  {
    std::lock_guard<std::mutex> lock(mConfigMutex);
    mConfig = config;
  }
  loadFriendList();
  mTracker.configure(config);
  mSimulator.configure(config);
  mAim.configure(config);
  mAim.setSimulator(&mSimulator);
  mAim.setEngine(&Game::instance());
}

Config Bot::config() const {
  std::lock_guard<std::mutex> lock(mConfigMutex);
  return mConfig;
}

void Bot::loadFriendList() {
  // Nothing to precompute today (Config::isFriend parses on demand), but this
  // is where a future "friends from the launcher account list" import goes.
}

void Bot::setEnabled(bool enabled) {
  const bool was = mEnabled.exchange(enabled);
  if (was == enabled)
    return;

  if (enabled) {
    mSimulator.resetCombo();
    enter(BotState::Idle, "enabled");
    Hud::instance().refresh();
    toast(enabled ? "LeviMace on" : "LeviMace off");
  } else {
    mTracker.clear();
    mAim.release();
    enter(BotState::Disabled, "disabled");
    Hud::instance().refresh();
    toast(enabled ? "LeviMace on" : "LeviMace off");
  }
  Log::i("bot {}", enabled ? "enabled" : "disabled");
}

// ── engine callbacks ───────────────────────────────────────────────────────

void Bot::onLocalTick() {
  Scheduler::instance().tick(nowMs());

  const auto config = this->config();
  const bool botEnabled = mEnabled.load(std::memory_order_relaxed);

  if (!botEnabled) {
    mState.store(BotState::Disabled, std::memory_order_relaxed);
    // The highlight is a visual, not an action: it keeps tracking players while
    // the bot is off, so ESP on its own is a usable feature.  This costs one
    // nearby-player scan per tick, and only when it is actually enabled.
    if (config.highlightPlayers)
      updateHighlightsOnly(config);
    return;
  }

  if (!Game::instance().ready())
    return;

  PlayerInfo self;
  if (!Game::instance().access().localPlayer(self) || !self.valid) {
    mState.store(BotState::Idle, std::memory_order_relaxed);
    return;
  }

  // One nearby-player scan per tick, shared by targeting and the highlight, so
  // the ESP never costs a second registry walk.
  const auto nearby = Game::instance().access().nearbyPlayers(
      std::max(config.targetRange, config.highlightRange));
  const auto target = mTracker.select(self, nearby);
  publishHighlights(self, nearby, target, config);

  if (!target) {
    mTargetName.clear();
    if (mState.load() != BotState::Idle && mState.load() != BotState::Disabled)
      enter(BotState::Idle, "no target");
    mAim.release();
  } else {
    mTargetName = target->name;
  }

  // Abandon a state that is getting nowhere instead of hammering it forever.
  if (mState.load() != BotState::Idle && mState.load() != BotState::Disabled &&
      nowMs() - mStateSince.load() > kStateTimeoutMs && !mTracker.hasTarget()) {
    enter(BotState::Idle, "timeout");
  }

  step(self, target);
  Hud::instance().refresh();
}

void Bot::onViewDelta(void *player, void *delta) {
  // Runs inside the engine's own turn-delta application, so it must be cheap
  // and must never throw or allocate in the common case.
  if (!mEnabled.load(std::memory_order_relaxed) || !player || !delta)
    return;

  // A rotated view that we are not aiming should not be "corrected" back: the
  // controller releases as soon as the state machine stops asking for a target.
  if (mState.load(std::memory_order_relaxed) == BotState::Disabled)
    return;

  PlayerInfo self;
  if (!Game::instance().access().localPlayer(self) || !self.valid)
    return;

  Vec2 viewDelta{};
  std::memcpy(&viewDelta, delta, sizeof(viewDelta));

  // The controller folds its correction into the *incoming* delta, so the game
  // applies "player input + our correction" in one step and the client sends
  // exactly one rotation to the server.
  const float dt = secondsBetween(mLastAimMs.load(std::memory_order_relaxed), nowMs());
  mLastAimMs.store(nowMs(), std::memory_order_relaxed);
  if (mAim.onViewDelta(self, viewDelta, dt))
    std::memcpy(delta, &viewDelta, sizeof(viewDelta));
}

void Bot::onAttack(void *actor) {
  if (!mEnabled.load(std::memory_order_relaxed) || !actor)
    return;
  mLastHitMs.store(nowMs(), std::memory_order_relaxed);
  const int combo = mCombo.fetch_add(1) + 1;
  mSimulator.onHit();
  Hud::instance().markDirty();
  if (mConfig.debugLog)
    Log::d("[hit] actor={} combo={} t={}", actor, combo, nowMs());
}

// ── state machine ──────────────────────────────────────────────────────────

void Bot::step(const PlayerInfo &self, const std::optional<PlayerInfo> &target) {
  switch (mState.load()) {
  case BotState::Disabled:
    return;

  case BotState::Idle:
    enterIdle(self, target);
    return;

  case BotState::Boosting:
    if (target) tickBoosting(self, *target);
    else enter(BotState::Idle, "target lost");
    return;

  case BotState::Aligning:
    if (target) tickAligning(self, *target);
    else enter(BotState::Idle, "target lost");
    return;

  case BotState::Diving:
    if (target) tickDiving(self, *target);
    else enter(BotState::Idle, "target lost");
    return;

  case BotState::Smashing:
    if (target) tickSmashing(self, *target);
    else enter(BotState::Idle, "target lost");
    return;

  case BotState::Recovering:
    tickRecovering(self);
    return;

  case BotState::GroundCombo:
    if (target) tickGroundCombo(self, *target);
    else enter(BotState::Idle, "target lost");
    return;

  case BotState::Stunned:
    // Safety stop: wait for a human to look at the log.
    return;
  }
}

void Bot::enter(BotState next, const char *reason) {
  const auto previous = mState.exchange(next);
  mStateSince.store(nowMs(), std::memory_order_relaxed);
  if (previous != next) {
    if (mConfig.debugLog || next == BotState::Stunned)
      Log::d("[state] {} -> {} ({})", stateName(previous), stateName(next), reason);
    Hud::instance().markDirty();
  }
}

void Bot::enterIdle(const PlayerInfo &self, const std::optional<PlayerInfo> &target) {
  auto &access = Game::instance().access();

  if (!target) {
    // Idle behaviour: pick a standing position, do not wander off a cliff.
    access.steerMovement({0.0f, 0.0f}, false, false);
    return;
  }

  const auto config = this->config();

  if (config.flightMode == FlightMode::GroundOnly) {
    if (config.groundCombo) {
      enterGroundCombo(self, *target);
      return;
    }
  }

  // Decide whether a dive is possible at all: we need a mace and, for anything
  // except GroundOnly, an elytra plus rockets.
  if (!ensureMace()) {
    enter(BotState::Stunned, "no mace in hotbar");
    toast("LeviMace: no mace");
    return;
  }

  if (config.flightMode != FlightMode::GroundOnly) {
    if (!ensureElytra()) {
      // No elytra: fall back to the ground combo rather than doing nothing.
      if (config.groundCombo) {
        enterGroundCombo(self, *target);
        return;
      }
      enter(BotState::Stunned, "no elytra");
      toast("LeviMace: no elytra");
      return;
    }
    if (!fireworkReady() && config.flightMode == FlightMode::TowerToDive) {
      if (config.groundCombo) {
        enterGroundCombo(self, *target);
        return;
      }
      enter(BotState::Stunned, "no fireworks");
      toast("LeviMace: no fireworks");
      return;
    }
  }

  // Human pause before committing.  Sometimes people finish a swing first.
  const auto pause = mSimulator.engagePauseMs() + mSimulator.reactionDelayMs();
  if (pause > 0) {
    Scheduler::instance().post(pause, [this] {
      if (mEnabled.load() && mState.load() == BotState::Idle && mTracker.hasTarget()) {
        // The next tick will re-enter Idle and pick a technique.
        mStateSince.store(0);
      }
    }, "engage");
  }

  enterBoosting(self, *target);
}

void Bot::enterBoosting(const PlayerInfo &self, const PlayerInfo &target) {
  auto &access = Game::instance().access();
  (void)target;

  // Step 1: look up so the rocket boost goes up, not into a wall.
  access.lookAt({self.feet.x, self.feet.y + 30.0f, self.feet.z});
  mAim.release();

  // Step 2: jump (this is also how the elytra is deployed once airborne).
  access.steerMovement({0.0f, 1.0f}, true, true);
  if (!requestJump()) {
    // No jump means no elytra deploy; say so once instead of spinning here.
    enter(BotState::Stunned, "jump input unavailable");
    return;
  }

  if (!Game::instance().access().isGliding() &&
      mConfig.flightMode == FlightMode::TowerToDive) {
    // Jumping twice with an elytra equipped starts flight; the second request
    // is posted rather than sent in the same tick so the first jump registers.
    Scheduler::instance().post(120, [this] {
      if (mEnabled.load())
        Game::instance().access().startFlying();
    }, "deploy");
  }

  mNextFireworkMs = nowMs() + kFireworkIntervalMs;
  enter(BotState::Boosting, "start ascent");
}

void Bot::tickBoosting(const PlayerInfo &self, const PlayerInfo &target) {
  auto &access = Game::instance().access();
  const auto config = this->config();

  const float height = heightAboveTarget(self, target);

  // Ceiling: never climb past maxAscent, and stop early once we are at the
  // configured attack height *and* the horizontal error is small.
  if (height >= config.attackHeight) {
    enterAligning(self, target);
    return;
  }
  if (height >= config.maxAscent) {
    Log::w("[bot] ascent ceiling reached at {:.1f} blocks", height);
    enterAligning(self, target);
    return;
  }

  // Keep the nose up while climbing.
  access.lookAt({self.feet.x, self.feet.y + 30.0f, self.feet.z});

  // Drift towards the target horizontally while we climb, so the dive is short.
  const float dx = target.feet.x - self.feet.x;
  const float dz = target.feet.z - self.feet.z;
  const float distance = std::sqrt(dx * dx + dz * dz);
  if (distance > 6.0f) {
    const float yaw = wrapDegrees(std::atan2(-dx, dz) * kRadToDeg);
    ViewRotation view = access.viewRotation();
    if (view.valid) {
      const float correction = deltaAngle(view.yaw, yaw);
      access.steerMovement({0.0f, clampf(correction / 45.0f, -1.0f, 1.0f)}, false, false);
    }
  } else {
    access.steerMovement({0.0f, 0.0f}, false, false);
  }

  if (config.flightMode == FlightMode::TowerToDive) {
    const auto now = nowMs();
    if (now >= mNextFireworkMs && fireworkReady()) {
      access.useItem();
      mNextFireworkMs = now + kFireworkIntervalMs + mSimulator.jitter(0);
    }
  } else if (config.flightMode == FlightMode::WindChargeLoop) {
    // Wind charges give a smaller but renewable boost; fire on the same cadence.
    const auto now = nowMs();
    if (now >= mNextFireworkMs) {
      access.useItem();
      mNextFireworkMs = now + kFireworkIntervalMs;
    }
  }
}

void Bot::enterAligning(const PlayerInfo &self, const PlayerInfo &target) {
  // Nose over: level the pitch so we do not keep climbing while we line up.
  auto &access = Game::instance().access();
  Vec3 chest = target.feet;
  chest.y += offsets::kPlayerHeight * 0.5f;
  access.lookAt(chest);
  mAim.lookAt(chest, 1500);
  access.steerMovement({0.0f, 0.0f}, false, false);
  enter(BotState::Aligning, "align");
}

void Bot::tickAligning(const PlayerInfo &self, const PlayerInfo &target) {
  const auto config = this->config();

  Vec3 chest = target.feet;
  chest.y += offsets::kPlayerHeight * 0.5f;
  mAim.lookAt(chest, 400);

  const float horizontal = self.feet.horizontalDistanceTo(target.feet);
  const float height = heightAboveTarget(self, target);

  // Start the dive when we are above the target and close enough horizontally
  // that gravity will carry us onto them.
  if (height >= config.diveStartHeight && (horizontal < 12.0f || height > config.attackHeight)) {
    enterDiving(self, target);
    return;
  }

  // Not high enough after all: climb more.
  if (height < config.diveStartHeight) {
    const auto pause = mSimulator.reactionDelayMs();
    Scheduler::instance().post(pause, [this] {
      if (mEnabled.load() && mState.load() == BotState::Aligning)
        enter(BotState::Boosting, "climb more");
    }, "climb");
  }
}

void Bot::enterDiving(const PlayerInfo &self, const PlayerInfo &target) {
  auto &access = Game::instance().access();
  Vec3 chest = target.feet;
  chest.y += offsets::kPlayerHeight * 0.4f;
  access.lookAt(chest);
  mAim.lookAt(chest, 6000);
  // Full forward while diving: the elytra converts pitch into speed and we need
  // to arrive at the target, not above it.
  access.steerMovement({0.0f, 1.0f}, false, false);
  mNextSwingMs = 0;
  enter(BotState::Diving, "dive");
}

void Bot::tickDiving(const PlayerInfo &self, const PlayerInfo &target) {
  auto &access = Game::instance().access();
  const auto config = this->config();

  Vec3 chest = target.feet;
  chest.y += offsets::kPlayerHeight * 0.4f;
  mAim.lookAt(chest, 400);

  const float horizontal = self.feet.horizontalDistanceTo(target.feet);
  const float height = heightAboveTarget(self, target);
  const float fall = access.fallDistance();

  // Too far horizontally: steer with movement, not just the nose, otherwise the
  // dive undershoots and we smash the ground next to them.
  if (horizontal > config.attackRange * 0.75f) {
    const float dx = target.feet.x - self.feet.x;
    const float dz = target.feet.z - self.feet.z;
    const float yaw = wrapDegrees(std::atan2(-dx, dz) * kRadToDeg);
    ViewRotation view = access.viewRotation();
    if (view.valid) {
      const float correction = deltaAngle(view.yaw, yaw);
      access.steerMovement({0.0f, clampf(correction / 30.0f, -1.0f, 1.0f)}, false, false);
    }
  } else {
    access.steerMovement({0.0f, 1.0f}, false, false);
  }

  // Smash conditions: inside reach, and the fall is long enough to matter.
  const bool inReach = horizontal <= config.attackRange && height <= 3.0f && height > -2.0f;
  const bool fallEnough = !config.swingWhileFalling || fall >= kMaceSmashThreshold;

  if (inReach && fallEnough && mAim.onTarget()) {
    enterSmashing(self, target);
    return;
  }

  // If we are clearly below the target and still falling, we missed: recover.
  if (height < -4.0f && fall > 2.0f) {
    enterRecovering(self);
    return;
  }
}

void Bot::enterSmashing(const PlayerInfo &self, const PlayerInfo &target) {
  enter(BotState::Smashing, "smash");
  tickSmashing(self, target);
}

void Bot::tickSmashing(const PlayerInfo &self, const PlayerInfo &target) {
  const auto config = this->config();
  const auto now = nowMs();

  if (now < mNextSwingMs)
    return;

  const float horizontal = self.feet.horizontalDistanceTo(target.feet);
  const float fall = Game::instance().access().fallDistance();
  const float damage = maceDamage(fall).total;

  // Respect the aim cone: swinging while the crosshair is off the target is
  // both a wasted swing and a very visible one.
  if (horizontal > config.attackRange || !mAim.onTarget()) {
    enter(BotState::Diving, "re-align");
    return;
  }

  // Deliberate miss: a bot that never misses is a bot that gets reported.
  const bool deliberateMiss = mSimulator.shouldMiss(mSimulator.comboCount());
  swing(target, deliberateMiss);

  Log::i("[smash] target={} fall={:.1f} dmg~{:.1f} miss={}", target.name, fall, damage,
         deliberateMiss ? 1 : 0);

  mNextSwingMs = now + config.swingCooldownMs + mSimulator.jitter(0);

  if (!deliberateMiss) {
    mTracker.noteHit(target);
    mCombo.store(mCombo.load() + 1);
  } else {
    mCombo.store(0);
    mSimulator.onMiss();
  }

  // Wind burst keeps us airborne after the hit: go straight back up for a
  // second smash instead of landing.
  if (config.useWindBurstChain && config.flightMode != FlightMode::GroundOnly) {
    Scheduler::instance().post(260, [this] {
      if (!mEnabled.load())
        return;
      PlayerInfo me;
      if (Game::instance().access().localPlayer(me))
        enter(BotState::Boosting, "wind burst chain");
    }, "chain");
  } else {
    enterRecovering(self);
  }
}

void Bot::enterRecovering(const PlayerInfo &self) {
  auto &access = Game::instance().access();
  const auto config = this->config();

  // Stop diving and level out.
  access.lookAt({self.feet.x + 1.0f, self.feet.y - 1.0f, self.feet.z});
  mAim.release();
  access.steerMovement({0.0f, 0.0f}, false, false);

  if (config.autoRecover) {
    // Water bucket first: it is instant and needs no effect.
    const auto bucket = access.findItem("water_bucket");
    if (bucket.slot >= 0) {
      access.selectSlot(bucket.slot);
      access.useItem();
    }
  }

  mNextRecoveryCheckMs = nowMs() + kRecoveryPollMs;
  enter(BotState::Recovering, "recover");
}

void Bot::tickRecovering(const PlayerInfo &self) {
  auto &access = Game::instance().access();
  const auto now = nowMs();

  if (now < mNextRecoveryCheckMs)
    return;
  mNextRecoveryCheckMs = now + kRecoveryPollMs;

  // Once the fall has been arrested (or we are standing), go back to work.
  const float fall = access.fallDistance();
  if (fall < 0.5f) {
    (void)ensureMace();
    enter(BotState::Idle, "recovered");
    return;
  }

  // Still falling fast: try the bucket again if we have one (it may have been
  // on cooldown when the smash landed).
  if (mConfig.autoRecover) {
    const auto bucket = access.findItem("water_bucket");
    if (bucket.slot >= 0) {
      access.selectSlot(bucket.slot);
      access.useItem();
    }
  }
}

void Bot::enterGroundCombo(const PlayerInfo &self, const PlayerInfo &target) {
  auto &access = Game::instance().access();
  Vec3 chest = target.feet;
  chest.y += offsets::kPlayerHeight * 0.5f;
  access.lookAt(chest);
  mAim.lookAt(chest, 2000);
  mNextSwingMs = 0;
  enter(BotState::GroundCombo, "ground combo");
}

void Bot::tickGroundCombo(const PlayerInfo &self, const PlayerInfo &target) {
  auto &access = Game::instance().access();
  const auto config = this->config();
  const auto now = nowMs();

  Vec3 chest = target.feet;
  chest.y += offsets::kPlayerHeight * 0.5f;
  mAim.lookAt(chest, 400);

  const float horizontal = self.feet.horizontalDistanceTo(target.feet);

  // Walk into reach, then hop so the fall crosses the smash threshold.
  float forward = 0.0f;
  if (horizontal > config.attackRange * 0.8f)
    forward = 1.0f;

  const bool jump = (now / kGroundHopIntervalMs) % 2 == 1;
  access.steerMovement({mSimulator.strafeInput(kTickSeconds), forward}, jump, true);

  const float fall = access.fallDistance();
  const bool inReach = horizontal <= config.attackRange;
  const bool fallEnough = !config.swingWhileFalling || fall >= kMaceSmashThreshold;

  if (!inReach || !fallEnough || !mAim.onTarget() || now < mNextSwingMs)
    return;

  const bool deliberateMiss = mSimulator.shouldMiss(mSimulator.comboCount());
  swing(target, deliberateMiss);
  mNextSwingMs = now + config.swingCooldownMs + mSimulator.jitter(0);

  if (deliberateMiss) {
    mSimulator.onMiss();
    mCombo.store(0);
  } else {
    mTracker.noteHit(target);
    mSimulator.onHit();
    mCombo.store(mCombo.load() + 1);
  }

  Log::i("[ground] target={} fall={:.1f} miss={}", target.name, fall, deliberateMiss ? 1 : 0);
}

// ── player highlight (ESP) ─────────────────────────────────────────────────

// Builds the box list for the highlight renderer.  The boxes come from the
// engine's AABB component via PlayerInfo::feet/top, so they are the real hitbox
// and not an approximation.
void Bot::publishHighlights(const PlayerInfo &self,
                            const std::vector<PlayerInfo> &nearby,
                            const std::optional<PlayerInfo> &target,
                            const Config &config) {
  auto &highlight = Highlight::instance();
  if (!config.highlightPlayers || !highlight.enabled()) {
    highlight.clear();
    return;
  }

  HighlightStyle style;
  style.targetColor = config.highlightTargetColor;
  style.otherColor = config.highlightOtherColor;
  style.range = config.highlightRange;
  highlight.setStyle(style);

  std::vector<HighlightBox> boxes;
  boxes.reserve(nearby.size());
  const float grow = config.highlightThickness > 0.0f ? config.highlightThickness : 0.0f;
  for (const auto &player : nearby) {
    if (!player.valid || player.feet.horizontalDistanceTo(self.feet) > config.highlightRange)
      continue;
    const bool isTarget = target && player.handle == target->handle;
    if (config.highlightTargetOnly && !isTarget)
      continue;

    // The engine's own AABB, grown by the configured line width so the outline
    // sits just outside the hitbox instead of z-fighting with the player model.
    const Vec3 min = player.boxMin;
    const Vec3 max = player.boxMax;
    if (!min.finite() || !max.finite() || max.y <= min.y)
      continue;

    HighlightBox box;
    box.min = {min.x - grow, min.y - grow, min.z - grow};
    box.max = {max.x + grow, max.y + grow, max.z + grow};
    box.color = isTarget ? config.highlightTargetColor : config.highlightOtherColor;
    box.target = isTarget;
    boxes.push_back(box);
  }
  highlight.publish(std::move(boxes));
}

// Highlight-only tick used while the bot is disabled (see onLocalTick).
void Bot::updateHighlightsOnly(const Config &config) {
  if (!Game::instance().ready() || !Highlight::instance().available()) {
    Highlight::instance().clear();
    return;
  }
  PlayerInfo self;
  if (!Game::instance().access().localPlayer(self) || !self.valid) {
    Highlight::instance().clear();
    return;
  }
  publishHighlights(self,
                    Game::instance().access().nearbyPlayers(config.highlightRange),
                    std::nullopt, config);
}

// ── helpers ────────────────────────────────────────────────────────────────

// Requests hotbar `slot` (rate limited) and reports whether `itemId` is in hand.
//
// The distinction this helper exists for: sending the packet is not success.
// The server applies the selection and echoes it, so "is it in hand yet" is the
// only honest answer.  Passing a null itemId where the slot does not matter
// (e.g. the elytra, whose effect fires from a packet of its own) just requests.
bool Bot::holdItem(std::string_view itemId, int slot, std::uint64_t &lastRequestMs,
                   std::uint64_t &requestedAtMs) {
  auto &access = Game::instance().access();
  if (slot < 0 || slot >= offsets::kHotbarSlots)
    return false;

  // Already holding it: nothing to do, nothing to send.
  if (!itemId.empty()) {
    const auto held = access.heldItem();
    if (!held.name.empty() && held.name.find(itemId) != std::string::npos)
      return true;
  }

  // Off by the player's choice: they own the selection.
  if (!config().autoSelectSlot)
    return false;

  const auto now = nowMs();
  if (now - lastRequestMs >= kSlotRequestIntervalMs) {
    lastRequestMs = now;
    if (access.selectSlot(slot)) {
      mSelectedSlot = slot;
      requestedAtMs = now;
    }
  }

  // Success this tick still requires the item to be in hand, which can only
  // happen after the server echoes the selection.
  if (!itemId.empty()) {
    const auto held = access.heldItem();
    if (!held.name.empty() && held.name.find(itemId) != std::string::npos)
      return true;
  }
  return false;
}

bool Bot::ensureMace() {
  auto &access = Game::instance().access();
  const auto mace = access.findItem("mace");
  if (mace.slot < 0)
    return false;

  // An off-hand mace is already usable without touching the hotbar.
  if (mace.slot >= offsets::kHotbarSlots)
    return true;

  const bool inHand = holdItem("mace", mace.slot, mLastSlotRequestMs, mSlotRequestedAtMs);
  if (!inHand && config().autoSelectSlot && mSlotRequestedAtMs != 0 &&
      nowMs() - mSlotRequestedAtMs > kSlotConfirmTimeoutMs && !mSelectWarned) {
    mSelectWarned = true;
    Log::w("[bot] the hotbar switch was sent but the mace never arrived in hand "
           "(slot {})", mace.slot);
  }
  return inHand;
}

bool Bot::ensureElytra() {
  auto &access = Game::instance().access();
  const auto elytra = access.findItem("elytra");
  if (elytra.slot < 0)
    return false;

  // An elytra in the off-hand or the armour slot is already equipped and needs
  // no hotbar slot; only an elytra that lives in the hotbar has to be selected.
  if (elytra.slot >= offsets::kHotbarSlots)
    return true;

  // Same request/confirm path as the mace.  The elytra's *effect* comes from
  // using the item, so being selected is the goal here rather than being held,
  // but the confirmation still comes from the carried item.
  return holdItem("elytra", elytra.slot, mLastElytraRequestMs, mElytraRequestedAtMs);
}

bool Bot::fireworkReady() const {
  const auto rocket = Game::instance().access().findItem("firework_rocket");
  if (rocket.slot < 0)
    return false;
  if (rocket.slot >= offsets::kHotbarSlots)
    return true; // off-hand rockets work without switching anything
  // A hotbar rocket can be selected, so it counts as ready; the boost step
  // selects it right before using it.
  return config().autoSelectSlot || rocket.slot == mSelectedSlot;
}

float Bot::heightAboveTarget(const PlayerInfo &self, const PlayerInfo &target) const {
  return self.feet.y - target.feet.y;
}

void Bot::swing(const PlayerInfo &target, bool deliberateMiss) {
  auto &access = Game::instance().access();

  // Never swing without a mace *in hand*: the whole damage model assumes one,
  // and swinging a pickaxe at somebody just looks broken.  This checks the
  // carried item rather than the hotbar contents, because a mace sitting in a
  // slot the player is not holding would swing empty air.
  const auto held = access.heldItem();
  if (held.name.empty() || held.name.find("mace") == std::string::npos) {
    if (mConfig.debugLog)
      Log::d("[swing] refused, no mace in hand (holding '{}')", held.name);
    return;
  }

  if (deliberateMiss) {
    // Aim a couple of degrees off so the swing genuinely misses: sending a real
    // attack at nothing is what a person does when they mistime.
    Vec3 offset = target.feet;
    offset.x += Rng::instance().range(-1.2f, 1.2f);
    offset.z += Rng::instance().range(-1.2f, 1.2f);
    access.lookAt(offset);
    return;
  }

  access.lookAt(target.feet);
  access.attack(target);
}

void Bot::applyMoveFor(const PlayerInfo &self, const PlayerInfo &target, float forward) {
  (void)self;
  (void)target;
  Game::instance().access().steerMovement({mSimulator.strafeInput(kTickSeconds), forward}, false,
                                          forward > 0.0f);
}

// ── input requests ─────────────────────────────────────────────────────────

bool Bot::requestSlot(int slot) {
  if (slot < 0 || slot >= offsets::kHotbarSlots)
    return false;
  // The hotbar is server-authoritative state: the selection is made by sending
  // the engine's own PlayerHotbarPacket (see Hotbar.hpp).  This returns true
  // only when the packet was actually handed to the engine's sender.
  const bool ok = Hotbar::instance().select(slot);
  if (ok)
    mSelectedSlot = slot;
  return ok;
}

bool Bot::requestUse() {
  // Right-click semantics are per item, so this goes through the engine's own
  // use-item entry point rather than being faked at the input layer.
  return Game::instance().access().useItemNow();
}

bool Bot::requestJump() {
  InputBridge::instance().pressJump();
  return true;
}

void Bot::requestLook(const Vec3 &point) {
  PlayerInfo self;
  if (!Game::instance().access().localPlayer(self))
    return;
  mAim.lookAt(point, 600);
}

void Bot::setMoveInput(const Vec2 &move, bool jump, bool sprint) {
  InputBridge::instance().setMovement(move.x, move.y, jump, sprint);
}

void Bot::toast(std::string_view text) {
  Log::i("[toast] {}", std::string(text));
  Hud::instance().showToast(text);
}

const char *Bot::stateName(BotState state) {
  switch (state) {
  case BotState::Disabled: return "disabled";
  case BotState::Idle: return "idle";
  case BotState::Boosting: return "boosting";
  case BotState::Aligning: return "aligning";
  case BotState::Diving: return "diving";
  case BotState::Smashing: return "smashing";
  case BotState::Recovering: return "recovering";
  case BotState::GroundCombo: return "ground";
  case BotState::Stunned: return "stunned";
  }
  return "?";
}

std::string Bot::targetName() const { return mTargetName; }

} // namespace levimace
