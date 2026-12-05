#include "ui/Menu.hpp"

#include "render/Highlight.hpp"

#include "bot/Bot.hpp"
#include "common/Log.hpp"
#include "LeviMaceMod.hpp"
#include "config/Config.hpp"

#include <fmt/format.h>
#include <pl/ModMenu.hpp>

#include <algorithm>
#include <string>
#include <vector>

namespace levimace {
namespace {

// The compile-time defaults, i.e. exactly what a fresh install gets.
const Config &defaults() {
  static const Config config;
  return config;
}

constexpr const char *kMainModule = "levimace";
constexpr const char *kCombatModule = "levimace_combat";
constexpr const char *kTechModule = "levimace_technique";
constexpr const char *kVisualsModule = "levimace_visuals";

struct PendingSave {
  bool dirty{};
};

PendingSave &pending() {
  static PendingSave save;
  return save;
}

// Applies one key from a menu callback onto the live config and persists it.
void applyKey(const std::string &key, const std::string &value) {
  Config config = Bot::instance().config();

  auto asFloat = [&value] {
    try {
      return std::stof(value);
    } catch (...) {
      return 0.0f;
    }
  };
  auto asInt = [&value] {
    try {
      return std::stoi(value);
    } catch (...) {
      return 0;
    }
  };
  const bool on = value == "true" || value == "1";

  if (key == "enabled") {
    config.enabled = on;
    Bot::instance().applyConfig(config);
    Bot::instance().setEnabled(on);
    pending().dirty = true;
    return;
  }
  if (key == "targetRange") {
    config.targetRange = std::clamp(asFloat(), 4.0f, 64.0f);
  } else if (key == "ignoreFriends") {
    config.ignoreFriends = on;
  } else if (key == "flightMode") {
    config.flightMode = static_cast<FlightMode>(std::clamp(asInt(), 0, 2));
  } else if (key == "attackHeight") {
    config.attackHeight = std::clamp(asFloat(), 6.0f, 40.0f);
  } else if (key == "diveStartHeight") {
    config.diveStartHeight = std::clamp(asFloat(), 2.0f, 24.0f);
  } else if (key == "maxAscent") {
    config.maxAscent = std::clamp(asFloat(), 10.0f, 80.0f);
  } else if (key == "useWindBurstChain") {
    config.useWindBurstChain = on;
  } else if (key == "autoRecover") {
    config.autoRecover = on;
  } else if (key == "groundCombo") {
    config.groundCombo = on;
  } else if (key == "attackRange") {
    config.attackRange = std::clamp(asFloat(), 2.0f, 6.0f);
  } else if (key == "aimTolerance") {
    config.aimTolerance = std::clamp(asFloat(), 1.0f, 20.0f);
  } else if (key == "swingCooldownMs") {
    config.swingCooldownMs = std::clamp(asInt(), 300, 2000);
  } else if (key == "swingWhileFalling") {
    config.swingWhileFalling = on;
  } else if (key == "autoSelectSlot") {
    config.autoSelectSlot = on;
  } else if (key == "highlightPlayers") {
    config.highlightPlayers = on;
    Highlight::instance().setEnabled(on);
  } else if (key == "highlightTargetOnly") {
    config.highlightTargetOnly = on;
  } else if (key == "highlightRange") {
    config.highlightRange = std::clamp(asFloat(), 8.0f, 128.0f);
  } else if (key == "highlightThickness") {
    config.highlightThickness = std::clamp(asFloat(), 0.005f, 0.1f);
  } else if (key == "humanisation") {
    config.humanisation = on;
  } else if (key == "aimSpeed") {
    config.aimSpeed = std::clamp(asFloat(), 40.0f, 900.0f);
  } else if (key == "aimWobble") {
    config.aimWobble = std::clamp(asFloat(), 0.0f, 6.0f);
  } else if (key == "missChance") {
    config.missChance = std::clamp(asFloat(), 0.0f, 0.5f);
  } else if (key == "missRampPerHit") {
    config.missRampPerHit = std::clamp(asFloat(), 0.0f, 0.3f);
  } else if (key == "jitterMs") {
    config.jitterMs = std::clamp(asFloat(), 0.0f, 120.0f);
  } else if (key == "simulatePing") {
    config.simulatePing = on;
  } else if (key == "simulatedPingMs") {
    config.simulatedPingMs = std::clamp(asFloat(), 0.0f, 150.0f);
  } else if (key == "debugLog") {
    config.debugLog = on;
  } else {
    Log::d("[menu] unknown key {}", key);
    return;
  }

  Bot::instance().applyConfig(config);
  config::save(LeviMaceMod::instance().configPath(), config);
  pending().dirty = true;
}

void onChanged(std::string_view, std::string_view key, std::string_view value) {
  applyKey(std::string(key), std::string(value));
}

void onToggle(std::string_view, bool enabled) {
  Config config = Bot::instance().config();
  config.enabled = enabled;
  Bot::instance().applyConfig(config);
  Bot::instance().setEnabled(enabled);
  pending().dirty = true;
}

} // namespace

Menu &Menu::instance() {
  static Menu menu;
  return menu;
}

bool Menu::registerUi(const std::string &modId, bool engineReady, const EngineStatus &status) {
  mModId = modId;

  if (!engineReady) {
    // A build the mod refuses to run on: explain it instead of showing controls
    // that would do nothing.
    pl::modmenu::ModuleBuilder diagnostics("levimace_status", "LeviMace (inactive)");
    diagnostics.description("LeviMace did not start on this Minecraft build.")
        .modId(mModId)
        .defaultEnabled(true)
        .config("reason", "Reason", pl::modmenu::ConfigType::Text,
                status.detail.empty() ? "unknown" : status.detail)
        .config("build", "Detected build", pl::modmenu::ConfigType::Text,
                status.build.empty() ? "unknown" : status.build);
    if (!diagnostics.registerModule())
      Log::w("[menu] diagnostics module registration failed");
    mRegistered = true;
    return true;
  }

  const auto config = Bot::instance().config();


  // Every default below reads from config::Config::defaults() instead of a
  // literal, so the menu, the shipped config.json and the code cannot disagree.

  pl::modmenu::ModuleBuilder main(kMainModule, "LeviMace");
  main.description("Automated mace combat.")
      .modId(mModId)
      .defaultEnabled(config.enabled)
      .onToggle(&onToggle)
      .onConfigChanged(&onChanged)
      .config("enabled", "Enabled", pl::modmenu::ConfigType::Toggle,
              config.enabled ? "true" : "false")
      .config("targetRange", "Target range (blocks)", pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().targetRange), "4", "64")
      .config("ignoreFriends", "Skip friends", pl::modmenu::ConfigType::Toggle, "true")
      .config("flightMode", "Flight technique", pl::modmenu::ConfigType::Radio, "0", "0", "2")
      .config("debugLog", "Verbose log", pl::modmenu::ConfigType::Toggle, "false");

  if (!main.registerModule())
    Log::w("[menu] main module registration failed");

  pl::modmenu::ModuleBuilder combat(kCombatModule, "LeviMace combat");
  combat.description("Attack timing and reach.")
      .modId(mModId)
      .defaultEnabled(true)
      .onConfigChanged(&onChanged)
      .config("attackRange", "Attack range (blocks)", pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().attackRange), "2", "6")
      .config("aimTolerance", "Aim tolerance (degrees)",
              pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().aimTolerance), "1", "20")
      .config("swingCooldownMs", "Minimum time between hits (ms)",
              pl::modmenu::ConfigType::SliderInt,
              std::to_string(defaults().swingCooldownMs), "300", "2000")
      .config("swingWhileFalling", "Require a 1.5 block fall before swinging",
              pl::modmenu::ConfigType::Toggle, "true")
      .config("humanisation", "Humanise input", pl::modmenu::ConfigType::Toggle, "true")
      .config("aimSpeed", "Aim speed (deg/s)", pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().aimSpeed), "40", "900")
      .config("aimWobble", "Aim wobble (degrees)", pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().aimWobble), "0", "6")
      .config("missChance", "Miss chance", pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().missChance), "0", "0.5")
      .config("jitterMs", "Timing jitter (ms)", pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().jitterMs), "0", "120");

  if (!combat.registerModule())
    Log::w("[menu] combat module registration failed");

  pl::modmenu::ModuleBuilder technique(kTechModule, "LeviMace technique");
  technique.description("Dive heights and recovery.")
      .modId(mModId)
      .defaultEnabled(true)
      .onConfigChanged(&onChanged)
      .config("attackHeight", "Attack height (blocks)", pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().attackHeight), "1", "40")
      .config("diveStartHeight", "Dive start height (blocks)",
              pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().diveStartHeight), "2", "24")
      .config("maxAscent", "Maximum ascent (blocks)", pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().maxAscent), "10", "80")
      .config("useWindBurstChain", "Wind burst chaining", pl::modmenu::ConfigType::Toggle,
              "true")
      .config("autoRecover", "Automatic recovery", pl::modmenu::ConfigType::Toggle, "true")
      .config("groundCombo", "Ground smash combos", pl::modmenu::ConfigType::Toggle, "true")
      .config("simulatePing", "Simulate network latency", pl::modmenu::ConfigType::Toggle,
              "true")
      .config("simulatedPingMs", "Simulated latency (ms)",
              pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().simulatedPingMs), "0", "150");

  if (!technique.registerModule())
    Log::w("[menu] technique module registration failed");

  // ── visuals + automation ────────────────────────────────────────────────
  pl::modmenu::ModuleBuilder visuals(kVisualsModule, "LeviMace - Visuals");
  visuals.description("Player highlight and automatic slot switching.")
      .modId(mModId)
      .defaultEnabled(true)
      .onToggle([](std::string_view, bool) {})
      .config("highlightPlayers", "Highlight players (ESP)",
              pl::modmenu::ConfigType::Toggle, defaults().highlightPlayers ? "true" : "false")
      .config("highlightRange", "Highlight range (blocks)",
              pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().highlightRange), "8", "128")
      .config("highlightTargetOnly", "Highlight only the current target",
              pl::modmenu::ConfigType::Toggle, "false")
      .config("highlightThickness", "Box line thickness",
              pl::modmenu::ConfigType::SliderFloat,
              fmt::format("{}", defaults().highlightThickness), "0.005", "0.1")
      .config("autoSelectSlot", "Switch hotbar slot automatically",
              pl::modmenu::ConfigType::Toggle, defaults().autoSelectSlot ? "true" : "false");

  if (!visuals.registerModule())
    Log::w("[menu] visuals module registration failed");

  mRegistered = true;
  Log::i("[menu] registered 4 modules");
  return true;
}

void Menu::shutdown() {
  if (!mRegistered)
    return;

  // Changes are persisted per key (Bot + config::save at unload), so there is
  // nothing left to flush here beyond clearing the flag.
  pending().dirty = false;

  for (const char *id : {kMainModule, kCombatModule, kTechModule, kVisualsModule,
                          "levimace_status"})
    pl::modmenu::unregisterModule(id);

  mRegistered = false;
}

void Menu::reload() {
  // Config is re-read on load(); nothing cached here beyond the module table.
}

} // namespace levimace
