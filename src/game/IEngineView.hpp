#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// IEngineView.hpp — the single engine query the aim controller needs.
//
// AimController only ever asks "where is the camera pointing?".  Depending on it
// on the concrete Game binding would drag the hook installation, /proc parsing
// and the whole engine surface into the self-test, so it takes this tiny
// interface instead.  In the mod it is backed by Game::access(); in tests it is
// backed by a fake.
// ─────────────────────────────────────────────────────────────────────────────

#include "game/Types.hpp"

namespace levimace {

class IEngineView {
public:
  virtual ~IEngineView() = default;
  [[nodiscard]] virtual ViewRotation viewRotation() const = 0;
};

} // namespace levimace
