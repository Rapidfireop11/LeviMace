#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// TargetTracker.hpp — decides *who* the bot fights.
//
// Ported from the Java mod's targeting (nearest visible player inside a cone)
// and hardened with what the native Bedrock mods learned:
//
//   * the last actor we actually hit gets priority while it stays in range,
//     because switching targets mid-fight is the fastest way to lose,
//   * distance dominates the score, but a target we have already damaged wins
//     ties - finishing a kill beats starting a new one,
//   * players on the friend list, creative/spectator players and anyone on the
//     wrong side are filtered before scoring,
//   * a target that is in a wall or far below us scores badly, because diving
//     at it means eating fall damage for nothing.
//
// All filtering is explicit and testable; the tracker does no I/O and no memory
// reads of its own - it is handed snapshots from IGameAccess.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "config/Config.hpp"
#include "game/Game.hpp"

namespace levimace {

struct TargetCandidate {
  PlayerInfo info;
  float score{};
  float horizontalDistance{};
  float heightDifference{}; // positive when the target is above us
  bool engaged{};           // we hit this one recently
};

class TargetTracker {
public:
  void configure(const Config &config);

  // `self` is the local player, `candidates` is the snapshot from
  // IGameAccess::nearbyPlayers().  Returns the best target, if any.
  std::optional<PlayerInfo> select(const PlayerInfo &self,
                                   const std::vector<PlayerInfo> &candidates);

  // Marks the actor we just hit; it keeps priority for `holdMs`.
  void noteHit(const PlayerInfo &target);
  void clear();

  [[nodiscard]] std::string currentName() const;
  [[nodiscard]] bool hasTarget() const;
  [[nodiscard]] const std::optional<TargetCandidate> &best() const { return mBest; }

  // Score one candidate, exposed for the self-test.
  [[nodiscard]] float scoreCandidate(const PlayerInfo &self, const PlayerInfo &candidate,
                                     std::int64_t nowMs) const;

private:
  [[nodiscard]] bool allowed(const PlayerInfo &candidate) const;
  static bool memUntagEquals(const void *a, const void *b);

  Config mConfig;
  std::optional<TargetCandidate> mBest;
  const void *mLastHit{};
  std::int64_t mLastHitMs{0};
};

} // namespace levimace
