#pragma once

// Small, dependency-free helpers shared by every layer.  Header-only on
// purpose: they are used from the game thread and must inline.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <random>

namespace levimace {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kDegToRad = kPi / 180.0f;
inline constexpr float kRadToDeg = 180.0f / kPi;

// Minecraft's tick rate. One tick == 50 ms.
inline constexpr float kTickSeconds = 0.05f;
inline constexpr float kTicksPerSecond = 20.0f;

[[nodiscard]] inline std::int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// Seconds elapsed between two nowMs() readings, clamped so a scheduler hiccup
// (debugger pause, app frozen in the background) cannot make the aim controller
// integrate a huge step.
[[nodiscard]] inline float secondsBetween(std::int64_t fromMs, std::int64_t toMs,
                                         float maxSeconds = 0.25f) {
  const auto delta = static_cast<float>(toMs - fromMs) / 1000.0f;
  return std::clamp(delta, 0.0f, maxSeconds);
}

// Wraps an angle into (-180, 180].
[[nodiscard]] inline float wrapDegrees(float degrees) {
  degrees = std::fmod(degrees + 180.0f, 360.0f);
  if (degrees < 0.0f)
    degrees += 360.0f;
  return degrees - 180.0f;
}

// Shortest signed rotation from `from` to `to`, in (-180, 180].
[[nodiscard]] inline float deltaAngle(float from, float to) {
  return wrapDegrees(to - from);
}

[[nodiscard]] inline float lerp(float a, float b, float t) {
  return a + (b - a) * t;
}

[[nodiscard]] inline float clampf(float value, float low, float high) {
  return value < low ? low : (value > high ? high : value);
}

[[nodiscard]] inline float approach(float current, float target, float maxStep) {
  const float diff = target - current;
  if (std::fabs(diff) <= maxStep)
    return target;
  return current + std::copysign(maxStep, diff);
}

// Seeded per session; every decision the bot makes that should look human goes
// through here so the sequence is reproducible when a seed is pinned (log
// reports include it, which makes "it behaved strangely" reproducible).
class Rng {
public:
  static Rng &instance();

  void seed(std::uint64_t value);
  [[nodiscard]] std::uint64_t seed() const { return mSeed; }

  [[nodiscard]] float unit();                       // [0, 1)
  [[nodiscard]] float range(float low, float high);  // [low, high)
  [[nodiscard]] int intRange(int low, int high);     // [low, high]
  [[nodiscard]] bool chance(float probability);      // true with p
  [[nodiscard]] float gaussian(float mean, float deviation);

private:
  Rng();
  std::uint64_t mSeed{};
  std::mt19937_64 mEngine;
};

// Formats "%s" style strings without pulling in <format> on every TU.
[[nodiscard]] std::string format(const char *fmt, ...)
    __attribute__((format(printf, 1, 2)));

} // namespace levimace
