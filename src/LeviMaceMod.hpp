#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// LeviMaceMod.hpp — the preloader lifecycle object.
//
// LeviLauncher (Android) loads native mods through Preloader, not LeviLamina.
// The mod exports exactly one symbol, PLGetModRegistration(), produced by
// PL_REGISTER_MOD in main.cpp.  The loader then calls, in order:
//
//   load()    — the game library exists but no world is open yet; use it to
//               create directories, read config, write the schema.
//   enable()  — the game is about to enter a world; install hooks here.
//   disable() — the game is leaving the world; remove hooks, stop the bot.
//   unload()  — final teardown before the library is unloaded.
//
// Everything is idempotent: LeviLauncher calls enable/disable again whenever the
// mod is toggled in the launcher.
// ─────────────────────────────────────────────────────────────────────────────

#include <string>

#include <pl/Mod.hpp>

namespace levimace {

class LeviMaceMod {
public:
  static LeviMaceMod &instance();

  LeviMaceMod();

  bool load(pl::mod::ModContext &context);
  bool enable(pl::mod::ModContext &context);
  bool disable(pl::mod::ModContext &context);
  bool unload(pl::mod::ModContext &context);

  [[nodiscard]] pl::mod::ModContext *context() const { return mContext; }
  [[nodiscard]] const std::string &configPath() const { return mConfigPath; }
  [[nodiscard]] const std::string &modId() const { return mModId; }

private:
  pl::mod::ModContext *mContext{};
  std::string mConfigPath;
  std::string mModId;
  bool mLoaded{};
  bool mEnabled{};
};

} // namespace levimace
