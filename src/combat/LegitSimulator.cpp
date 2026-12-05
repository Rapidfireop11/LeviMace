#include "combat/LegitSimulator.hpp"

#include "common/Util.hpp"

#include <algorithm>
#include <cmath>

namespace levimace {
namespace {

// Two oscillation speeds that share no simple ratio.  Using "the same sine for
// pitch and yaw" makes the crosshair trace a circle, which is instantly
// recognisable in a recording; 1.7 Hz and 0.9 Hz produce a drifting, uneven
// path that reads as hand tremor.
constexpr float kPitchHz = 0.9f;
constexpr float kYawHz = 1.7f;

// Keep the wobble response to the intensity parameter gentle: at intensity 1
// the configured wobble is applied at full amplitude, never more.
constexpr float kMaxWobbleDegrees = 6.0f;

} // namespace

void LegitSimulator::configure(const Config &config) {
  mConfig = config;
  mNextStrafeFlip = nowMs() + static_cast<std::int64_t>(Rng::instance().range(300, 700));
}

Vec2 LegitSimulator::wobble(float intensity, std::int64_t nowMsValue) const {
  if (!mConfig.humanisation)
    return {0.0f, 0.0f};

  const float seconds = static_cast<float>(nowMsValue) / 1000.0f;
  const float amplitude =
      std::clamp(mConfig.aimWobble * std::clamp(intensity, 0.0f, 1.0f), 0.0f,
                 kMaxWobbleDegrees);

  const float pitch = std::sin(seconds * kPitchHz * 2.0f * kPi + mWobblePhasePitch) * amplitude;
  const float yaw = std::sin(seconds * kYawHz * 2.0f * kPi + mWobblePhaseYaw) * amplitude;
  return {pitch, yaw};
}

AimState LegitSimulator::smoothTowards(const AimState &current, const AimState &target,
                                       float dtSeconds) {
  AimState result = current;
  if (!target.valid)
    return result;
  if (!current.valid) {
    result.pitch = target.pitch;
    result.yaw = target.yaw;
    result.valid = true;
    return result;
  }

  const float dt = std::clamp(dtSeconds, 0.001f, 0.1f);

  float maxStep = 180.0f; // instant when humanisation is off
  if (mConfig.humanisation) {
    maxStep = std::max(10.0f, mConfig.aimSpeed) * dt;
    // Ease out as we approach the target: people slow down before the crosshair
    // settles, they do not arrive at constant speed.
    const float remaining = std::fabs(deltaAngle(current.yaw, target.yaw));
    if (remaining < 8.0f)
      maxStep *= 0.35f + 0.65f * (remaining / 8.0f);
  }

  result.yaw = current.yaw + std::clamp(deltaAngle(current.yaw, target.yaw), -maxStep, maxStep);
  result.pitch =
      current.pitch + std::clamp(target.pitch - current.pitch, -maxStep, maxStep);

  result.yaw = wrapDegrees(result.yaw);
  result.pitch = clampf(result.pitch, -90.0f, 90.0f);
  result.valid = true;
  return result;
}

Vec2 LegitSimulator::maybeFlick() {
  if (!mConfig.humanisation || !Rng::instance().chance(0.02f))
    return {0.0f, 0.0f};
  const float magnitude = Rng::instance().range(0.6f, 2.2f);
  const float angle = Rng::instance().range(-kPi, kPi);
  return {std::sin(angle) * magnitude, std::cos(angle) * magnitude};
}

std::int64_t LegitSimulator::reactionDelayMs() {
  if (!mConfig.humanisation)
    return 0;
  const float low = std::max(0.0f, mConfig.reactionMinMs);
  const float high = std::max(low, mConfig.reactionMaxMs);
  return static_cast<std::int64_t>(Rng::instance().range(low, high));
}

std::int64_t LegitSimulator::jitter(std::int64_t baseMs) {
  if (!mConfig.humanisation || mConfig.jitterMs <= 0.0f)
    return baseMs;
  const float noise = Rng::instance().gaussian(0.0f, mConfig.jitterMs * 0.5f);
  return std::max<std::int64_t>(0, baseMs + static_cast<std::int64_t>(noise));
}

std::int64_t LegitSimulator::pingDelayMs() const {
  if (!mConfig.humanisation || !mConfig.simulatePing)
    return 0;
  return static_cast<std::int64_t>(std::max(0.0f, mConfig.simulatedPingMs));
}

std::int64_t LegitSimulator::engagePauseMs() {
  // Not every fight starts the instant a target appears.  Sometimes people
  // finish what they were doing first.
  if (!mConfig.humanisation)
    return 0;
  return static_cast<std::int64_t>(Rng::instance().range(0.0f, 900.0f));
}

bool LegitSimulator::shouldMiss(int comboCount) {
  if (!mConfig.humanisation)
    return false;

  float chance = std::clamp(mConfig.missChance, 0.0f, 1.0f);
  // The longer the combo, the more likely the next swing is a whiff.  A bot
  // that lands twenty hits in a row is not a person.
  const int extra = std::max(0, comboCount - 3);
  chance += static_cast<float>(extra) * std::max(0.0f, mConfig.missRampPerHit);
  return Rng::instance().chance(std::clamp(chance, 0.0f, 0.45f));
}

bool LegitSimulator::shouldPlaySuboptimal() {
  return mConfig.humanisation && Rng::instance().chance(0.08f);
}

bool LegitSimulator::shouldReactLate() {
  return mConfig.humanisation && Rng::instance().chance(0.05f);
}

bool LegitSimulator::shouldPanic() {
  return mConfig.humanisation && Rng::instance().chance(0.02f);
}

float LegitSimulator::strafeInput(float dtSeconds) {
  const auto now = nowMs();
  if (now >= mNextStrafeFlip) {
    // Pick a new strafe direction; 0 is allowed and reads as "standing still
    // for a moment", which is what a person does while re-aiming.
    const float choice = Rng::instance().unit();
    mStrafeTarget = choice < 0.45f ? -1.0f : (choice < 0.9f ? 1.0f : 0.0f);
    mNextStrafeFlip = now + static_cast<std::int64_t>(Rng::instance().range(300, 700));
  }

  const float step = 6.0f * std::clamp(dtSeconds, 0.001f, 0.1f);
  mStrafe = approach(mStrafe, mStrafeTarget, step);
  if (!mConfig.humanisation)
    return 0.0f;
  return clampf(mStrafe, -1.0f, 1.0f);
}

bool LegitSimulator::randomMicroMove() {
  return mConfig.humanisation && Rng::instance().chance(0.05f);
}

void LegitSimulator::onHit() { ++mCombo; }

void LegitSimulator::onMiss() { mCombo = 0; }

void LegitSimulator::resetCombo() { mCombo = 0; }

} // namespace levimace
