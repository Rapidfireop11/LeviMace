#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Menu.hpp — the in-game settings menu (LeviLauncher Mod Menu modules).
//
// The launcher already renders config.json from config.schema.json, but that
// page is outside the game.  This registers the subset a player actually
// changes mid-fight as Mod Menu modules so it can be reached from the pause
// menu without alt-tabbing out of the game.
//
// Each module maps 1:1 onto a Config group, and every control calls back into
// Bot::applyConfig + config::save so the two views never disagree.
// ─────────────────────────────────────────────────────────────────────────────

#include "game/Game.hpp"

#include <string>

namespace levimace {

class Menu {
public:
  static Menu &instance();

  // `engineReady` false registers a read-only "why is this not working" module
  // instead of the live controls.
  bool registerUi(const std::string &modId, bool engineReady, const EngineStatus &status);
  void shutdown();

  // Re-reads the config into the menu (used when config.json changed on disk).
  void reload();

private:
  Menu() = default;

  std::string mModId;
  bool mRegistered{};
};

} // namespace levimace
