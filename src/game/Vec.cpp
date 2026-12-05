// Vec3 helpers are declared in Game.hpp but defined here so they can be used by
// the pure-logic layer (and the self-test) without linking the engine binding.

#include "game/Game.hpp"

#include <cmath>

namespace levimace {

float Vec3::length() const { return std::sqrt(x * x + y * y + z * z); }

float Vec3::horizontalDistanceTo(const Vec3 &other) const {
  const float dx = x - other.x;
  const float dz = z - other.z;
  return std::sqrt(dx * dx + dz * dz);
}

Vec3 Vec3::normalized() const {
  const float len = length();
  if (len <= 1e-6f)
    return {0.0f, 0.0f, 0.0f};
  return {x / len, y / len, z / len};
}

bool Vec3::finite() const {
  return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
}

} // namespace levimace
