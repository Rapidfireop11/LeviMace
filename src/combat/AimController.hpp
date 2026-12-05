#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// AimController.hpp — turns "look at that player" into engine rotation input.
//
// THE KEY MECHANISM
//   Bedrock's client applies view input in LocalPlayer::applyTurnDelta(player,
//   Vec2* delta) where delta is {pitch, yaw} in *degrees*.  If we hook that
//   function and add our correction to the delta before the original runs, the
//   camera moves and - crucially - the same rotation is what the client reports
//   to the server.  There is no separate "look" packet to be caught sending,
//   and no camera desync.
//
//   Consequences that shaped this design:
//     * The delta is a *rate*, not a target.  We therefore compute the remaining
//       error every frame and contribute only part of it, bounded by the
//       configured degrees/second.  Writing the full error every frame fights
//       the engine and produces visible snapping.
//     * The delta's pitch axis is INVERTED relative to the rotation component.
//       The rotation component uses "positive pitch = looking down", but a
//       positive delta pitch moves the view UP.  So to look at something above
//       us we add a positive pitch delta.  Getting this backwards is the single
//       most common cause of a bot that aims at the sky or at its own feet, so
//       the sign is asserted in the self-test.
//     * We never write the rotation component directly.  Writing it is racy
//       (the engine rewrites it from input every frame) and on some builds it
//       is mapped read-only, which crashes.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>

#include "combat/LegitSimulator.hpp"
#include "config/Config.hpp"
#include "game/Game.hpp"
#include "game/IEngineView.hpp"

namespace levimace {

class AimController {
public:
  void configure(const Config &config);
  void setSimulator(LegitSimulator *simulator) { mSimulator = simulator; }
  void setEngine(const IEngineView *engine) { mEngine = engine; }

  // Requests that the view be pointed at `point` until `holdMs` elapses.
  void lookAt(const Vec3 &point, std::int64_t holdMs = 400);
  void release();
  [[nodiscard]] bool active() const;

  // Called from the applyTurnDelta hook.  Adds this frame's correction to the
  // engine's own delta.  Returns true when the view is settled on target.
  bool onViewDelta(const PlayerInfo &self, Vec2 &delta, float dtSeconds);

  // Degrees between the current view and the target point, in the horizontal
  // plane (this is what decides "is the crosshair on them").
  [[nodiscard]] float aimErrorDegrees() const { return mAimError; }
  [[nodiscard]] bool onTarget() const { return mAimError <= mTolerance; }

private:
  [[nodiscard]] Vec2 desiredAngles(const PlayerInfo &self, const Vec3 &point) const;

  Config mConfig;
  LegitSimulator *mSimulator{};
  const IEngineView *mEngine{};
  Vec3 mPoint{};
  bool mActive{};
  std::int64_t mExpiry{0};
  float mAimError{180.0f};
  float mTolerance{6.0f};
  AimState mSmoothed{};
};

} // namespace levimace
