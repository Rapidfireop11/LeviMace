#include "LeviMaceMod.hpp"

#include "bot/Bot.hpp"
#include "common/Log.hpp"
#include "common/Scheduler.hpp"
#include "common/Util.hpp"
#include "config/Config.hpp"
#include "game/Game.hpp"
#include "game/InputBridge.hpp"
#include "ui/Hud.hpp"
#include "ui/Menu.hpp"

#include <pl/Input.hpp>
#include <pl/Logger.hpp>
#include <pl/Mod.hpp>

#include <android/keycodes.h>

#include <filesystem>
#include <fstream>

namespace levimace {
namespace {

// Volume-up toggles the bot.  Volume keys are the only keys a phone reliably
// delivers to the game view while a world is open, and they are not used by
// Minecraft itself.
constexpr int kToggleKey = AKEYCODE_VOLUME_UP;

void writeFile(const std::filesystem::path &path, const std::string &contents) {
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  if (!stream)
    return;
  stream << contents << '\n';
}

} // namespace

LeviMaceMod &LeviMaceMod::instance() {
  static LeviMaceMod mod;
  return mod;
}

LeviMaceMod::LeviMaceMod() {
  // Nothing touching the engine may run here: this constructor runs while the
  // loader is still resolving the library.
}

bool LeviMaceMod::load(pl::mod::ModContext &context) {
  mContext = &context;
  mModId = context.id().empty() ? "levimace" : context.id();

  auto &logger = context.logger();
  logger.info("loading LeviMace");

  std::error_code ec;
  std::filesystem::create_directories(context.dataDir(), ec);
  std::filesystem::create_directories(context.configDir(), ec);

  // Everything the mod writes (log, learned build fingerprints) goes here.
  Game::setDataDir(context.dataDir());

  // Mirror the log to a file the player can share without adb.
  Log::attachFile((context.dataDir() / "levimace.log").string());

  mConfigPath = (context.configDir() / "config.json").string();

  Config config;
  if (!config::load(mConfigPath, config)) {
    logger.warn("could not read {}, using defaults", mConfigPath);
  }

  // Ship the schema next to the config: this is what LeviLauncher renders as
  // the mod's settings page.
  writeFile(context.configDir() / "config.schema.json", config::schemaJson());

  Bot::instance().load(config, mConfigPath);
  Hud::instance().initialize(mModId);

  mLoaded = true;
  Log::i("LeviMace {} loaded (config {})", context.info().version, mConfigPath);
  return true;
}

bool LeviMaceMod::enable(pl::mod::ModContext &context) {
  if (mEnabled)
    return true;

  Log::i("enabling");

  const auto status = Game::instance().install();
  if (!status.ready) {
    // Refusing to run is the correct behaviour: acting on an unverified build
    // is how mods corrupt saves and crash phones.
    Log::e("[gate] not starting: {} (build={})", status.detail, status.build);
    for (const auto &missing : status.missing)
      Log::e("[gate] missing anchor: {}", missing);
    if (context.modRootPath().has_parent_path()) {
      std::string report = "LeviMace did not start on this Minecraft build.\n";
      report += "build: " + status.build + "\n";
      report += "detail: " + status.detail + "\n";
      if (!status.missing.empty()) {
        report += "unresolved anchors:\n";
        for (const auto &name : status.missing)
          report += "  - " + name + "\n";
      }
      report += "\nSee docs/COMPATIBILITY.md for how to add this build.\n";
      writeFile(context.dataDir() / "unsupported_build.txt", report);
    }
    // Still register the UI so the player can see *why* it is not working.
    Menu::instance().registerUi(context.id(), false, status);
    Hud::instance().registerUi();
    mEnabled = true;
    return true;
  }

  InputBridge::instance().refresh();

  Menu::instance().registerUi(context.id(), true, status);
  Hud::instance().registerUi();

  // Volume-up toggles the bot while a world is open.
  pl::input::registerKeyCallback([](const pl::input::KeyEvent &event) -> bool {
    if (event.keyCode != kToggleKey)
      return false;
    if (!event.isKeyDown)
      return true; // consume the release so the system does not see it
    Bot::instance().setEnabled(!Bot::instance().enabled());
    return true;
  });

  // Apply the saved switch state.
  Bot::instance().setEnabled(Bot::instance().config().enabled);

  mEnabled = true;
  Log::i("enabled on build {} (profile {})", status.build, status.detail);
  return true;
}

bool LeviMaceMod::disable(pl::mod::ModContext &context) {
  (void)context;
  if (!mEnabled)
    return true;

  Log::i("disabling");

  Bot::instance().setEnabled(false);
  Scheduler::instance().clear();
  Game::instance().uninstall();
  Hud::instance().shutdown();
  Menu::instance().shutdown();

  mEnabled = false;
  return true;
}

bool LeviMaceMod::unload(pl::mod::ModContext &context) {
  (void)context;
  disable(*mContext);

  // Persist the current settings so a launch from the launcher starts where we
  // left off.
  config::save(mConfigPath, Bot::instance().config());

  Log::detachFile();
  mLoaded = false;
  mContext = nullptr;
  return true;
}

} // namespace levimace
