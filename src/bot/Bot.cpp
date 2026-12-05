#include "bot/Bot.hpp"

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

  if (!mEnabled.load(std::memory_order_relaxed)) {
    mState.store(BotState::Disabled, std::memory_order_relaxed);
    return;
  }

  if (!Game::instance().ready())
    return;

  PlayerInfo self;
  if (!Game::instance().access().localPlayer(self) || !self.valid) {
    mState.store(BotState::Idle, std::memory_order_relaxed);
    return;
  }

  const auto config = this->config();
  const auto target = mTracker.select(self, Game::instance().access().nearbyPlayers(
                                                   config.targetRange));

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

// ── helpers ────────────────────────────────────────────────────────────────

bool Bot::ensureMace() {
  auto &access = Game::instance().access();
  const auto mace = access.findItem("mace");
  if (mace.slot < 0 || mace.slot > 8)
    return false;

  // The mod cannot change the selected hotbar slot on this build (there is no
  // verified field for it), so the mace has to be the slot the player selected.
  // We verify what we *can*: that a mace exists in the hotbar.  If the player
  // selected something else, the swing does nothing - which is a lot better
  // than silently swapping items through an unverified write.
  if (!mSelectWarned) {
    mSelectWarned = true;
    toast("LeviMace: select your mace slot");
    Log::w("[bot] the mace is in hotbar slot {}; select it - this build cannot "
           "switch slots for you", mace.slot);
  }
  return true;
}

bool Bot::ensureElytra() {
  return Game::instance().access().findItem("elytra").slot >= 0;
}

bool Bot::fireworkReady() const {
  return Game::instance().access().findItem("firework_rocket").slot >= 0;
}

float Bot::heightAboveTarget(const PlayerInfo &self, const PlayerInfo &target) const {
  return self.feet.y - target.feet.y;
}

void Bot::swing(const PlayerInfo &target, bool deliberateMiss) {
  auto &access = Game::instance().access();

  // Never swing without a mace in the hotbar: the whole damage model assumes
  // one, and swinging a pickaxe at somebody just looks broken.
  const auto mace = access.findItem("mace");
  if (mace.slot < 0 || mace.slot > 8) {
    if (mConfig.debugLog)
      Log::d("[swing] refused, no mace in the hotbar");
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
  if (slot < 0 || slot > 8)
    return false;
  // The engine only exposes a write-safe hotbar selection on some builds, so
  // the request reports whether it was actually applied (see InputBridge).
  return InputBridge::instance().selectHotbarSlot(slot);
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
