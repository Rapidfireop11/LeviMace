#include "common/Util.hpp"

#include <cstdarg>
#include <cstdio>
#include <string>

namespace levimace {

Rng::Rng() {
  // A fresh seed per process start: two sessions must not make the same
  // "random" mistakes in the same order.
  std::random_device device;
  mSeed = (static_cast<std::uint64_t>(device()) << 32) ^ device();
  mEngine.seed(mSeed);
  if (mSeed == 0)
    mSeed = 0x9E3779B97F4A7C15ull;
}

Rng &Rng::instance() {
  static Rng rng;
  return rng;
}

void Rng::seed(std::uint64_t value) {
  mSeed = value ? value : 1;
  mEngine.seed(mSeed);
}

float Rng::unit() {
  return std::uniform_real_distribution<float>(0.0f, 1.0f)(mEngine);
}

float Rng::range(float low, float high) {
  if (high <= low)
    return low;
  return std::uniform_real_distribution<float>(low, high)(mEngine);
}

int Rng::intRange(int low, int high) {
  if (high <= low)
    return low;
  return std::uniform_int_distribution<int>(low, high)(mEngine);
}

bool Rng::chance(float probability) {
  if (probability <= 0.0f)
    return false;
  if (probability >= 1.0f)
    return true;
  return unit() < probability;
}

float Rng::gaussian(float mean, float deviation) {
  if (deviation <= 0.0f)
    return mean;
  return std::normal_distribution<float>(mean, deviation)(mEngine);
}

std::string format(const char *fmt, ...) {
  char buffer[512];
  va_list args;
  va_start(args, fmt);
  const int written = std::vsnprintf(buffer, sizeof(buffer), fmt, args);
  va_end(args);
  if (written <= 0)
    return {};
  if (static_cast<std::size_t>(written) < sizeof(buffer))
    return std::string(buffer, static_cast<std::size_t>(written));

  std::string result(static_cast<std::size_t>(written), '\0');
  va_start(args, fmt);
  std::vsnprintf(result.data(), result.size() + 1, fmt, args);
  va_end(args);
  return result;
}

} // namespace levimace
