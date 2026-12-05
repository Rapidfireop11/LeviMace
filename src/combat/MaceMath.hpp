#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// MaceMath.hpp — Bedrock Edition mace damage, knockback and smash rules.
//
// These are *predictions*, used to decide whether a swing is worth taking; the
// server is always the authority.  Getting them right is what makes the bot
// choose "keep climbing" over "swing now" at the right moment.
//
// Bedrock mace (1.21+):
//   base damage             6.0
//   a swing only counts as a smash when the attacker has fallen >= 1.5 blocks
//   smash multiplier        1.5x   (so 9.0 at the 1.5 block threshold)
//   fall bonus              4.0 per block fallen beyond 1.5, capped at 38 blocks
//   density                 +3.0 per level per block fallen beyond 1.5
//   breach                  ignores 15% of armour per level (max 3)
//   wind burst              launches the attacker (and nearby actors) upwards
//
// All of this is covered by the self-test binary, so a "fix" to the formula
// cannot silently change behaviour.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>

namespace levimace {

inline constexpr float kMaceBaseDamage = 6.0f;
inline constexpr float kMaceSmashThreshold = 1.5f;
inline constexpr float kMaceSmashMultiplier = 1.5f;
inline constexpr float kMaceFallBonusPerBlock = 4.0f;
inline constexpr float kMaceDensityPerLevelPerBlock = 3.0f;
inline constexpr float kMaceMaxFallBlocks = 38.0f;
inline constexpr float kMaceBreachPerLevel = 0.15f;

struct MaceDamage {
  bool smash{};        // did this swing qualify as a smash
  float base{};        // after the critical multiplier
  float fallBonus{};
  float densityBonus{};
  float total{};       // before armour
  float breachIgnore{}; // 0..0.45 of armour ignored
};

// blocksFallen: distance fallen since leaving the ground/elytra, in blocks.
MaceDamage maceDamage(float blocksFallen, int densityLevel = 0, int breachLevel = 0);

// Blocks we still need to fall for the next smash to be worth it.
float blocksNeededFor(float desiredBonusDamage);

// Knockback magnitude the target receives, in blocks, used to decide whether a
// hit will send someone off a ledge.
float maceKnockback(float damage, float weightRatio = 1.0f);

// Vertical launch that wind burst gives the attacker on a successful smash.
float windBurstLaunch(int level);

// True when a fall of this length still benefits from more height.
bool shouldKeepClimbing(float blocksFallen);

} // namespace levimace
