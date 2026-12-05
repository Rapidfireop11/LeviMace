#include "combat/MaceMath.hpp"

#include <algorithm>
#include <cmath>

namespace levimace {

MaceDamage maceDamage(float blocksFallen, int densityLevel, int breachLevel) {
  MaceDamage result;

  if (!std::isfinite(blocksFallen) || blocksFallen < kMaceSmashThreshold) {
    // Below the threshold this is an ordinary 6 damage hit - no smash, no
    // critical, no bonus.  Swinging here is almost always a mistake.
    result.base = kMaceBaseDamage;
    result.total = result.base;
    return result;
  }

  const float fallen = std::min(blocksFallen, kMaceMaxFallBlocks);
  const float beyond = fallen - kMaceSmashThreshold;

  result.smash = true;
  result.base = kMaceBaseDamage * kMaceSmashMultiplier;         // 9.0
  result.fallBonus = kMaceFallBonusPerBlock * beyond;           // 4.0 / block
  result.densityBonus =
      kMaceDensityPerLevelPerBlock * static_cast<float>(std::clamp(densityLevel, 0, 5)) * beyond;
  result.breachIgnore =
      kMaceBreachPerLevel * static_cast<float>(std::clamp(breachLevel, 0, 3));
  result.total = result.base + result.fallBonus + result.densityBonus;
  return result;
}

float blocksNeededFor(float desiredBonusDamage) {
  if (desiredBonusDamage <= 0.0f)
    return kMaceSmashThreshold;
  return kMaceSmashThreshold + desiredBonusDamage / kMaceFallBonusPerBlock;
}

float maceKnockback(float damage, float weightRatio) {
  // Bedrock knockback is roughly proportional to damage with a small base
  // impulse; heavier targets move less.  Only used for "will this push them off
  // the ledge" style decisions, so an approximation is fine as long as it is
  // monotonic.
  const float base = 0.4f;
  const float scale = 0.08f;
  const float weight = std::clamp(weightRatio, 0.25f, 4.0f);
  return (base + damage * scale) / weight;
}

float windBurstLaunch(int level) {
  switch (std::clamp(level, 0, 3)) {
  case 1: return 1.0f;
  case 2: return 1.5f;
  case 3: return 2.0f;
  default: return 0.0f;
  }
}

bool shouldKeepClimbing(float blocksFallen) {
  return blocksFallen < kMaceMaxFallBlocks;
}

} // namespace levimace
