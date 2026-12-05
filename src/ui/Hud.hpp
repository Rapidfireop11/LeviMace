#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Hud.hpp — in-game status overlay and the floating on/off button.
//
// This is the Android equivalent of the Java mod's HUD: a small readout showing
// the state machine, the target and the current fall distance, plus one big
// button that toggles the bot (the Java mod bound that to a key, which does not
// exist on a phone).
//
// Two rules, both learned from mods that crashed:
//   1. submitDrawCommands() must be called from the GAME THREAD only.  Touch
//      callbacks and menu callbacks arrive on the UI thread, so they only set a
//      dirty flag; the tick hook does the actual submission.
//   2. The overlay lives under its own module id so hiding the button does not
//      disable the settings module (and vice versa).
// ─────────────────────────────────────────────────────────────────────────────

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <pl/ModMenu.hpp>

namespace levimace {

class Hud {
public:
  static Hud &instance();

  void initialize(const std::string &modId);
  void shutdown();

  // Registers the draw module + the toggle button.  Called once from enable().
  bool registerUi();

  // Cheap: only sets a flag.  Safe from any thread.
  void markDirty();
  void refresh();

  void showToast(std::string_view text);

  // Called from the game thread; submits draw commands when dirty.
  void onGameTick();

  [[nodiscard]] bool visible() const { return mVisible.load(); }

private:
  Hud() = default;

  void buildCommands(std::vector<pl::modmenu::DrawCommand> &commands);
  void pushText(std::vector<pl::modmenu::DrawCommand> &commands, float x, float y,
                const std::string &text, std::uint32_t color, float size);

  std::string mModId;
  std::atomic<bool> mDirty{true};
  std::atomic<bool> mVisible{true};
  std::atomic<bool> mRegistered{false};
  std::mutex mToastMutex;
  std::string mToast;
  std::int64_t mToastExpiry{0};
  std::int64_t mLastSubmit{0};
};

} // namespace levimace
