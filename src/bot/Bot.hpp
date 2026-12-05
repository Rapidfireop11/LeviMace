#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Bot.hpp — the mace bot.
//
// This is the direct port of the Java mod's logic:
//
//   IDLE -> BOOSTING -> SWAP_CHEST -> DIVING -> SWAP_ELYTRA -> FIRE_UP
//        -> (back to BOOSTING)
//
// with the extra techniques the Bedrock version needs (wind-burst chaining,
// ground smash, water-bucket recovery, shield break) and the safety interlocks
// that a native mod must have (a build that does not fingerprint, a world that
// has not loaded, a player in a menu).
//
// HOW A CYCLE WORKS
//   1. IDLE      pick the closest allowed target;
//   2. BOOSTING  jump, deploy the elytra, aim up, fire a rocket until we are
//                `attackHeight` above the target;
//   3. ALIGNING  nose over and hold the target in view while we settle;
//   4. DIVING    point straight down at the target and let gravity do the work;
//   5. SMASH     swing once we are inside attack range and have fallen at least
//                1.5 blocks (that is the mace smash threshold);
//   6. RECOVERY  water bucket / slow falling, then back to IDLE or straight into
//                another dive if wind burst kept us airborne.
//
// Every state runs on the game thread from the normalTick hook, so it is
// allowed to touch the engine.  State changes that need to happen after a delay
// are posted to Scheduler, never slept on.
// ─────────────────────────────────────────────────────────────────────────────

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "combat/AimController.hpp"
#include "combat/LegitSimulator.hpp"
#include "combat/MaceMath.hpp"
#include "combat/TargetTracker.hpp"
#include "config/Config.hpp"
#include "game/Game.hpp"

namespace levimace {

enum class BotState : std::uint8_t {
  Disabled,
  Idle,
  Boosting,
  Aligning,
  Diving,
  Smashing,
  Recovering,
  GroundCombo,
  Stunned,   // target lost / no mace / no elytra; waiting before retrying
};

class Bot {
public:
  static Bot &instance();

  // ── lifecycle ───────────────────────────────────────────────────────────
  void load(const Config &config, const std::string &configPath);
  void setEnabled(bool enabled);
  void applyConfig(const Config &config);
  [[nodiscard]] Config config() const;
  [[nodiscard]] bool enabled() const { return mEnabled.load(); }

  // ── engine callbacks (game thread) ──────────────────────────────────────
  void onLocalTick();
  void onViewDelta(void *player, void *delta);
  void onAttack(void *actor);

  // ── input requests (any thread) ─────────────────────────────────────────
  bool requestSlot(int slot);
  bool requestUse();
  bool requestJump();
  void requestLook(const Vec3 &point);
  void setMoveInput(const Vec2 &move, bool jump, bool sprint);
  void toast(std::string_view text);

  // ── status for the HUD / menu ───────────────────────────────────────────
  [[nodiscard]] BotState state() const { return mState.load(); }
  static const char *stateName(BotState state);
  [[nodiscard]] std::string targetName() const;
  [[nodiscard]] std::int64_t lastHitMs() const { return mLastHitMs.load(); }
  [[nodiscard]] int comboCount() const { return mCombo.load(); }

  static std::int64_t nowMs();

private:
  Bot();

  // state machine
  void step(const PlayerInfo &self, const std::optional<PlayerInfo> &target);
  void enter(BotState next, const char *reason);
  void enterIdle(const PlayerInfo &self, const std::optional<PlayerInfo> &target);
  void enterBoosting(const PlayerInfo &self, const PlayerInfo &target);
  void enterAligning(const PlayerInfo &self, const PlayerInfo &target);
  void enterDiving(const PlayerInfo &self, const PlayerInfo &target);
  void enterSmashing(const PlayerInfo &self, const PlayerInfo &target);
  void enterRecovering(const PlayerInfo &self);
  void enterGroundCombo(const PlayerInfo &self, const PlayerInfo &target);

  void tickBoosting(const PlayerInfo &self, const PlayerInfo &target);
  void tickAligning(const PlayerInfo &self, const PlayerInfo &target);
  void tickDiving(const PlayerInfo &self, const PlayerInfo &target);
  void tickSmashing(const PlayerInfo &self, const PlayerInfo &target);
  void tickRecovering(const PlayerInfo &self);
  void tickGroundCombo(const PlayerInfo &self, const PlayerInfo &target);

  // helpers
  [[nodiscard]] bool ensureMace();
  [[nodiscard]] bool ensureElytra();
  [[nodiscard]] bool fireworkReady() const;
  [[nodiscard]] float heightAboveTarget(const PlayerInfo &self, const PlayerInfo &target) const;
  void swing(const PlayerInfo &target, bool deliberateMiss);
  void applyMoveFor(const PlayerInfo &self, const PlayerInfo &target, float forward);

  void loadFriendList();

  std::atomic<bool> mEnabled{false};
  std::atomic<BotState> mState{BotState::Disabled};
  std::atomic<std::int64_t> mLastHitMs{0};
  std::atomic<int> mCombo{0};
  std::atomic<std::int64_t> mStateSince{0};
  std::atomic<std::int64_t> mNextSwingMs{0};

  // Hotbar slot this bot last selected (see ensureMace/ensureElytra).
  int mSelectedSlot = -1;
  // Round-trip bookkeeping for slot switching: the request is rate limited and
  // success is confirmed from the carried item, not from the send.
  static constexpr std::uint32_t kSlotRequestIntervalMs = 250;
  static constexpr std::uint32_t kSlotConfirmTimeoutMs = 2000;
  std::uint64_t mLastSlotRequestMs = 0;
  std::uint64_t mSlotRequestedAtMs = 0;
  std::uint64_t mLastElytraRequestMs = 0;
  std::uint64_t mElytraRequestedAtMs = 0;
  bool holdItem(std::string_view itemId, int slot, std::uint64_t &lastRequestMs,
                std::uint64_t &requestedAtMs);
  void updateHighlightsOnly(const Config &config);
  void publishHighlights(const PlayerInfo &self,
                         const std::vector<PlayerInfo> &nearby,
                         const std::optional<PlayerInfo> &target, const Config &config);

  mutable std::mutex mConfigMutex;
  Config mConfig;
  std::string mConfigPath;

  // Wall clock of the previous turn-delta callback, for the aim integrator.
  mutable std::atomic<std::int64_t> mLastAimMs{0};

  TargetTracker mTracker;
  LegitSimulator mSimulator;
  AimController mAim;

  std::int64_t mNextFireworkMs{0};
  std::int64_t mNextRecoveryCheckMs{0};
  std::string mTargetName;
  bool mSelectWarned{false};
};

} // namespace levimace
