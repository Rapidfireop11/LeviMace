#include "combat/AimController.hpp"

#include "common/Log.hpp"
#include "common/Util.hpp"
#include "game/Offsets.hpp"

#include <algorithm>
#include <cmath>

namespace levimace {

void AimController::configure(const Config &config) {
  mConfig = config;
  mTolerance = std::max(1.0f, config.aimTolerance);
}

void AimController::lookAt(const Vec3 &point, std::int64_t holdMs) {
  if (!point.finite())
    return;
  mPoint = point;
  mActive = true;
  const std::int64_t latency = mSimulator ? mSimulator->pingDelayMs() : 0;
  mExpiry = nowMs() + std::max<std::int64_t>(50, holdMs + latency);
}

void AimController::release() {
  mActive = false;
  mSmoothed.valid = false;
}

bool AimController::active() const { return mActive && nowMs() <= mExpiry; }

Vec2 AimController::desiredAngles(const PlayerInfo &self, const Vec3 &point) const {
  // Aim at the chest, not the feet: aiming at the feet makes the crosshair drop
  // below a jumping target and lands hits on the legs of tall mobs only.
  const Vec3 eye{self.feet.x, self.feet.y + offsets::kEyeHeight, self.feet.z};
  const Vec3 aimPoint{point.x, point.y + offsets::kPlayerHeight * 0.5f, point.z};

  const float dx = aimPoint.x - eye.x;
  const float dy = aimPoint.y - eye.y;
  const float dz = aimPoint.z - eye.z;

  const float horizontal = std::sqrt(dx * dx + dz * dz);

  // Bedrock yaw: 0 faces +Z (south); -Z (north) is 180; +X (east) is -90.
  const float yaw = wrapDegrees(std::atan2(-dx, dz) * kRadToDeg);
  // Rotation component pitch is positive *downwards*.
  const float pitch = wrapDegrees(std::atan2(-dy, horizontal) * kRadToDeg);

  return {pitch, yaw};
}

bool AimController::onViewDelta(const PlayerInfo &self, Vec2 &delta, float dtSeconds) {
  if (!mActive || nowMs() > mExpiry) {
    mActive = false;
    return false;
  }
  if (!self.valid)
    return false;

  if (!mEngine)
    return false;
  ViewRotation view = mEngine->viewRotation();
  if (!view.valid)
    return false;

  AimState current{view.pitch, view.yaw, true};
  const Vec2 desired = desiredAngles(self, mPoint);

  AimState target{desired.x, desired.y, true};
  if (mSimulator) {
    // Human wobble on top of the exact angle, so the crosshair never sits
    // perfectly still while tracking.
    const Vec2 wobble = mSimulator->wobble(1.0f, nowMs());
    target.pitch = clampf(target.pitch + wobble.x, -90.0f, 90.0f);
    target.yaw = wrapDegrees(target.yaw + wobble.y);
  }

  AimState next = mSimulator ? mSimulator->smoothTowards(current, target, dtSeconds)
                             : target;

  // The correction we contribute is the difference between where the engine is
  // about to move the view and where we want it.
  const float pitchCorrection = next.pitch - current.pitch;
  const float yawCorrection = deltaAngle(current.yaw, next.yaw);

  // The delta's pitch axis is inverted relative to the rotation component:
  // a positive delta pitch moves the view up, while a positive rotation pitch
  // means "looking down".  The self-test pins this down.
  delta.x -= pitchCorrection;
  delta.y += yawCorrection;

  mSmoothed = next;
  mAimError = std::fabs(deltaAngle(view.yaw, desired.y));
  return mAimError <= mTolerance;
}

} // namespace levimace
