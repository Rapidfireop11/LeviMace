#include "combat/TargetTracker.hpp"

#include "common/Util.hpp"

#include <algorithm>
#include <cmath>

namespace levimace {
namespace {

// How long a target keeps priority after we hit it.
constexpr std::int64_t kEngagedHoldMs = 6000;

// A target we are already fighting must also be inside this multiplier of the
// best distance to keep priority, otherwise running at a fresh target 3 blocks
// away beats turning around.
constexpr float kEngagedDistanceSlack = 1.5f;

} // namespace

void TargetTracker::configure(const Config &config) { mConfig = config; }

// Compares two engine handles after stripping the AArch64 top-byte tag.
bool TargetTracker::memUntagEquals(const void *a, const void *b) {
  const auto left = reinterpret_cast<std::uintptr_t>(a) & 0x00FFFFFFFFFFFFFFULL;
  const auto right = reinterpret_cast<std::uintptr_t>(b) & 0x00FFFFFFFFFFFFFFULL;
  return left != 0 && left == right;
}

bool TargetTracker::allowed(const PlayerInfo &candidate) const {
  if (!candidate.valid || !candidate.handle)
    return false;

  if (mConfig.ignoreFriends && mConfig.isFriend(candidate.name))
    return false;

  // Name is the only reliable signal we have for "this is a player and not a
  // mob" on some builds; the engine already filtered to actors with the player
  // bit, but an empty name means we should not trust it.
  // A target with no readable name is something we failed to identify; the
  // Java mod only ever attacked named players, so we do the same.
  if (candidate.name.empty())
    return false;

  return true;
}

float TargetTracker::scoreCandidate(const PlayerInfo &self, const PlayerInfo &candidate,
                                    std::int64_t nowMsValue) const {
  const float horizontal = self.feet.horizontalDistanceTo(candidate.feet);
  const float vertical = candidate.feet.y - self.feet.y;

  // Base score: closer is better, squared so the nearest target wins clearly
  // instead of tying with runners-up.
  float score = 1000.0f / (1.0f + horizontal * horizontal);

  // Height: a target far above us is a bad dive (we would have to climb first
  // and would arrive slow); a target slightly below us is ideal for a smash.
  if (vertical < -3.0f)
    score *= 1.10f;
  else if (vertical > 8.0f)
    score *= 0.70f;

  // Finish what we started.
  if (mLastHit && memUntagEquals(mLastHit, candidate.handle) &&
      nowMsValue - mLastHitMs <= kEngagedHoldMs) {
    score *= 2.5f;
  }

  // Low health targets are worth more, but never enough to cross the map.
  if (candidate.health > 0.0f) {
    const float healthFactor = std::clamp(1.6f - candidate.health / 20.0f, 0.6f, 1.6f);
    score *= healthFactor;
  }

  return score;
}

std::optional<PlayerInfo> TargetTracker::select(const PlayerInfo &self,
                                                const std::vector<PlayerInfo> &candidates) {
  const auto now = nowMs();

  std::optional<TargetCandidate> best;
  float engagedHorizontal = -1.0f;

  // First pass: find where the engaged target is, so the distance slack can be
  // applied consistently.
  for (const auto &candidate : candidates) {
    if (mLastHit && memUntagEquals(mLastHit, candidate.handle) &&
        now - mLastHitMs <= kEngagedHoldMs) {
      engagedHorizontal = self.feet.horizontalDistanceTo(candidate.feet);
      break;
    }
  }

  for (const auto &candidate : candidates) {
    if (!allowed(candidate))
      continue;

    const float horizontal = self.feet.horizontalDistanceTo(candidate.feet);
    if (horizontal > mConfig.targetRange)
      continue;

    const bool engaged = mLastHit && memUntagEquals(mLastHit, candidate.handle) &&
                         now - mLastHitMs <= kEngagedHoldMs;

    // scoreCandidate already boosts the actor we hit; here we only demote
    // everyone else once they are far away from the fight we are already in.
    float score = scoreCandidate(self, candidate, now);
    if (!engaged && engagedHorizontal > 0.0f &&
        horizontal > engagedHorizontal * kEngagedDistanceSlack) {
      score *= 0.85f;
    }

    if (best && score <= best->score)
      continue;

    TargetCandidate entry;
    entry.info = candidate;
    entry.score = score;
    entry.horizontalDistance = horizontal;
    entry.heightDifference = candidate.feet.y - self.feet.y;
    entry.engaged = engaged;
    best = std::move(entry);
  }

  mBest = best;
  return best ? std::optional<PlayerInfo>(best->info) : std::nullopt;
}

void TargetTracker::noteHit(const PlayerInfo &target) {
  if (!target.handle)
    return;
  mLastHit = target.handle;
  mLastHitMs = nowMs();
}

void TargetTracker::clear() {
  mBest.reset();
  mLastHit = nullptr;
  mLastHitMs = 0;
}

std::string TargetTracker::currentName() const {
  return mBest ? mBest->info.name : std::string();
}

bool TargetTracker::hasTarget() const { return mBest.has_value(); }

} // namespace levimace
