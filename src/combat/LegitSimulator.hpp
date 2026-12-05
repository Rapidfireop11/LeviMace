#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// LegitSimulator.hpp — makes the bot's input look like a person's.
//
// This is a straight port of the humanisation rules from the Java mod this mod
// replaces (auto-elytra-mace by Velox), plus the ones that turned out to matter
// on Bedrock: aim smoothing, organic wobble on two independent frequencies,
// reaction delay, random flicks, strafe changes, and deliberate misses that get
// more likely the longer a combo runs.
//
// Everything here is deterministic given the RNG, which is why the self-test can
// assert on it.
//
// The simulator never decides *what* to do - it decides *how* the doing looks.
// Every value it produces is bounded, so a bad config cannot make the bot spin.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>

#include "config/Config.hpp"
#include "game/Game.hpp"

namespace levimace {

struct AimState {
  float pitch{};
  float yaw{};
  bool valid{};
};

class LegitSimulator {
public:
  void configure(const Config &config);

  // ── aim ────────────────────────────────────────────────────────────────
  // Smoothly rotates `current` towards `target`, honouring the configured
  // degrees-per-second limit and adding organic wobble.
  AimState smoothTowards(const AimState &current, const AimState &target,
                         float dtSeconds);

  // Wobble vector for an intensity in 0..1, in degrees.  Two sine oscillators
  // with unrelated frequencies, so the crosshair drifts in a lazy figure of
  // eight instead of a perfect circle (a dead giveaway).
  Vec2 wobble(float intensity, std::int64_t nowMs) const;

  // Occasional fast flick, as if the thumb slipped.
  Vec2 maybeFlick();

  // ── timing ─────────────────────────────────────────────────────────────
  // Delay before the bot reacts to a newly appeared threat.
  std::int64_t reactionDelayMs();
  // Small noise added to any action's nominal delay.
  std::int64_t jitter(std::int64_t baseMs);
  // Delay that would be experienced with a real connection.
  std::int64_t pingDelayMs() const;
  // Fake "thinking" pause before committing to an engage.
  std::int64_t engagePauseMs();

  // ── decisions ──────────────────────────────────────────────────────────
  // True when this swing should intentionally miss.
  bool shouldMiss(int comboCount);
  // True when a slightly suboptimal technique should be chosen instead.
  bool shouldPlaySuboptimal();
  // True when this reaction should be late by a noticeable amount.
  bool shouldReactLate();
  // True when taking damage should produce a nervous, random adjustment.
  bool shouldPanic();
  // Strafe input in -1..1 that flips every few hundred milliseconds.
  float strafeInput(float dtSeconds);
  // Occasional small unprompted movement.
  bool randomMicroMove();

  // Called whenever a hit lands or a combo is broken.
  void onHit();
  void onMiss();
  void resetCombo();

  [[nodiscard]] int comboCount() const { return mCombo; }

private:
  Config mConfig;
  int mCombo{};
  float mStrafe{0.0f};
  float mStrafeTarget{0.0f};
  std::int64_t mNextStrafeFlip{0};
  // Phase accumulators keep the wobble continuous across frames.
  float mWobblePhasePitch{0.0f};
  float mWobblePhaseYaw{0.0f};
};

} // namespace levimace
