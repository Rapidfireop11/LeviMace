#include "common/Scheduler.hpp"

#include "common/Util.hpp"

#include <algorithm>

namespace levimace {

Scheduler &Scheduler::instance() {
  static Scheduler scheduler;
  return scheduler;
}

Scheduler::Id Scheduler::post(std::int64_t delayMs, Action action, std::string tag) {
  if (!action)
    return 0;

  std::lock_guard<std::mutex> lock(mMutex);
  Entry entry;
  entry.id = mNextId++;
  entry.due = nowMs() + std::max<std::int64_t>(0, delayMs);
  entry.order = mOrder++;
  entry.tag = std::move(tag);
  entry.action = std::move(action);
  mEntries.push_back(std::move(entry));
  return mEntries.back().id;
}

Scheduler::Id Scheduler::postNext(Action action, std::string tag) {
  return post(0, std::move(action), std::move(tag));
}

bool Scheduler::cancel(Id id) {
  std::lock_guard<std::mutex> lock(mMutex);
  for (auto &entry : mEntries) {
    if (entry.id == id) {
      entry.cancelled = true;
      return true;
    }
  }
  return false;
}

void Scheduler::cancelByTag(const std::string &tag) {
  std::lock_guard<std::mutex> lock(mMutex);
  for (auto &entry : mEntries) {
    if (entry.tag == tag)
      entry.cancelled = true;
  }
}

void Scheduler::clear() {
  std::lock_guard<std::mutex> lock(mMutex);
  mEntries.clear();
}

std::size_t Scheduler::pending() const {
  std::lock_guard<std::mutex> lock(mMutex);
  return std::count_if(mEntries.begin(), mEntries.end(),
                       [](const Entry &e) { return !e.cancelled; });
}

void Scheduler::tick(std::int64_t now) {
  std::vector<Entry> due;
  {
    std::lock_guard<std::mutex> lock(mMutex);

    for (auto &entry : mEntries) {
      if (entry.cancelled || entry.due > now)
        continue;
      due.push_back(std::move(entry));
      entry.cancelled = true; // mark as consumed
    }

    // Drop consumed entries.  Move-based, so actions run outside the lock.
    mEntries.erase(std::remove_if(mEntries.begin(), mEntries.end(),
                                  [](const Entry &e) { return e.cancelled; }),
                   mEntries.end());
  }

  std::sort(due.begin(), due.end(), [](const Entry &a, const Entry &b) {
    if (a.due != b.due)
      return a.due < b.due;
    return a.order < b.order;
  });

  for (auto &entry : due) {
    // An action may itself post or cancel; it runs without the lock held.
    if (entry.action)
      entry.action();
  }
}

} // namespace levimace
