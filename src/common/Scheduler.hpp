#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Scheduler.hpp — timed actions, executed on the game thread.
//
// The bot decides on the game thread but many decisions take real time
// (a firework takes ~20 ticks to climb, a dive is a sequence of look changes,
// a shield break is "axe, hit, mace, hit").  A naive implementation sleeps, and
// sleeping on the game thread freezes the game.  Instead every action is posted
// here with a due time and executed from the tick hook.
//
// Two properties matter and both are tested in the self-test binary:
//   * order is by (due time, insertion order) so equal timestamps stay FIFO,
//   * actions may post new actions; posting from inside a tick is safe.
//
// The queue is guarded by a mutex because the HUD touch callback and the mod
// menu callbacks arrive on the UI thread, not the game thread.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace levimace {

class Scheduler {
public:
  using Action = std::function<void()>;
  using Id = std::uint64_t;

  static Scheduler &instance();

  // Schedules `action` to run no earlier than `delayMs` from now.  Returns an
  // id that can be cancelled.
  Id post(std::int64_t delayMs, Action action, std::string tag = {});

  // Convenience: run at the next tick.
  Id postNext(Action action, std::string tag = {});

  bool cancel(Id id);
  void cancelByTag(const std::string &tag);
  void clear();

  // Runs everything that is due.  Called from the game-thread tick hook only.
  void tick(std::int64_t nowMs);

  [[nodiscard]] std::size_t pending() const;

private:
  Scheduler() = default;

  struct Entry {
    Id id{};
    std::int64_t due{};
    std::uint64_t order{};
    std::string tag;
    Action action;
    bool cancelled{};
  };

  mutable std::mutex mMutex;
  std::vector<Entry> mEntries;
  Id mNextId{1};
  std::uint64_t mOrder{};
};

} // namespace levimace
