#include "ui/Hud.hpp"

#include "render/Highlight.hpp"

#include "game/Hotbar.hpp"

#include "bot/Bot.hpp"
#include "common/Log.hpp"
#include "common/Util.hpp"
#include "config/Config.hpp"
#include "game/Game.hpp"
#include "game/InputBridge.hpp"

#include <pl/ModMenu.hpp>

#include <algorithm>
#include <cstdio>

namespace levimace {
namespace {

constexpr const char *kHudModuleId = "levimace_hud";
constexpr const char *kButtonId = "levimace_toggle";

// ARGB colours matching the LeviLauncher dark theme.
constexpr std::uint32_t kBackground = 0xCC101418;
constexpr std::uint32_t kTextPrimary = 0xFFE6EDF3;
constexpr std::uint32_t kTextDim = 0xFF8B949E;
constexpr std::uint32_t kAccentOn = 0xFF3FB950;
constexpr std::uint32_t kAccentOff = 0xFFF85149;
constexpr std::uint32_t kAccentBusy = 0xFFD29922;

constexpr float kPanelWidth = 210.0f;
constexpr float kPanelHeight = 86.0f;
constexpr float kPadding = 10.0f;

std::uint32_t colourFor(BotState state, bool enabled) {
  if (!enabled || state == BotState::Disabled)
    return kAccentOff;
  switch (state) {
  case BotState::Stunned:
    return kAccentOff;
  case BotState::Idle:
    return kTextDim;
  default:
    return kAccentOn;
  }
}

} // namespace

Hud &Hud::instance() {
  static Hud hud;
  return hud;
}

void Hud::initialize(const std::string &modId) {
  mModId = modId;
  mDirty.store(true);
}

void Hud::shutdown() {
  if (!mRegistered.exchange(false))
    return;
  pl::modmenu::unregisterButton(kButtonId);
  pl::modmenu::unregisterModule(kHudModuleId);
}

bool Hud::registerUi() {
  if (mRegistered.load())
    return true;

  pl::modmenu::ModuleBuilder module(kHudModuleId, "LeviMace HUD");
  module.description("State readout and the on/off button.")
      .modId(mModId)
      .defaultEnabled(true);

  if (!module.registerModule()) {
    Log::e("[hud] could not register the HUD module");
    return false;
  }

  // The toggle button is a Toggle so its visual state matches the bot state and
  // LeviLauncher remembers it between launches.
  pl::modmenu::ButtonBuilder button(kButtonId, "LeviMace");
  button.moduleId(kHudModuleId)
      .modId(mModId)
      .label("Mace")
      .behavior(pl::modmenu::ButtonBehavior::Toggle)
      .defaultVisible(true)
      .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
      .styleColors(0xFF1F6FEB, 0xFF8B949E, 0xFF30363D)
      .sizeScale(1.0f, 1.0f)
      .onEvent([](std::string_view, pl::modmenu::ButtonEvent event, float value) {
        if (event == pl::modmenu::ButtonEvent::Click) {
          Bot::instance().setEnabled(value > 0.5f);
        } else if (event == pl::modmenu::ButtonEvent::StateChanged) {
          Bot::instance().setEnabled(value > 0.5f);
        }
      });

  if (!button.registerButton())
    Log::w("[hud] toggle button was not registered");

  mRegistered.store(true);
  mDirty.store(true);
  return true;
}

void Hud::markDirty() { mDirty.store(true, std::memory_order_relaxed); }

void Hud::refresh() { markDirty(); }

void Hud::showToast(std::string_view text) {
  {
    std::lock_guard<std::mutex> lock(mToastMutex);
    mToast.assign(text);
    mToastExpiry = nowMs() + 2200;
  }
  markDirty();
}

void Hud::pushText(std::vector<pl::modmenu::DrawCommand> &commands, float x, float y,
                   const std::string &text, std::uint32_t color, float size) {
  pl::modmenu::DrawCommand command;
  command.type = pl::modmenu::DrawCommandType::Text;
  command.x = x;
  command.y = y;
  command.text = text;
  command.color = color;
  command.size = size;
  commands.push_back(std::move(command));
}

void Hud::buildCommands(std::vector<pl::modmenu::DrawCommand> &commands) {
  const auto &bot = Bot::instance();
  const bool enabled = bot.enabled();

  // Background panel.
  pl::modmenu::DrawCommand panel;
  panel.type = pl::modmenu::DrawCommandType::RectFilled;
  panel.x = 24.0f;
  panel.y = 120.0f;
  panel.w = kPanelWidth;
  panel.h = kPanelHeight;
  panel.color = kBackground;
  commands.push_back(panel);

  // State line.
  char stateLine[96];
  std::snprintf(stateLine, sizeof(stateLine), "LeviMace  %s",
                enabled ? Bot::stateName(bot.state()) : "off");
  pushText(commands, panel.x + kPadding, panel.y + kPadding, stateLine,
           colourFor(bot.state(), enabled), 15.0f);

  // Target line.
  const std::string target = bot.targetName();
  pushText(commands, panel.x + kPadding, panel.y + kPadding + 20.0f,
           target.empty() ? "no target" : ("target: " + target), kTextPrimary, 13.0f);

  // Height / fall line, straight out of the engine.
  const auto &access = Game::instance().access();
  const float fall = access.fallDistance();
  const std::string combo = "combo " + std::to_string(bot.comboCount());
  char line[96];
  std::snprintf(line, sizeof(line), "fall %.1fb  %s", fall, combo.c_str());
  pushText(commands, panel.x + kPadding, panel.y + kPadding + 38.0f, line, kTextDim, 12.0f);

  // Capability warnings: if a layer is degraded, say so instead of looking like
  // the bot is simply ignoring the player.
  float warnY = panel.y + kPadding + 54.0f;
  if (!InputBridge::instance().capabilities().movement) {
    pushText(commands, panel.x + kPadding, warnY, "movement unavailable",
             kAccentBusy, 11.0f);
    warnY += 14.0f;
  }
  if (!Hotbar::instance().available()) {
    pushText(commands, panel.x + kPadding, warnY, "slot switching unavailable",
             kAccentBusy, 11.0f);
    warnY += 14.0f;
  }
  if (bot.config().highlightPlayers && !Highlight::instance().available()) {
    pushText(commands, panel.x + kPadding, warnY, "highlight unavailable",
             kAccentBusy, 11.0f);
  }

  // Toast.
  {
    std::lock_guard<std::mutex> lock(mToastMutex);
    if (!mToast.empty() && nowMs() < mToastExpiry) {
      pushText(commands, 24.0f, panel.y + kPanelHeight + 12.0f, mToast, kTextPrimary, 14.0f);
    }
  }
}

void Hud::onGameTick() {
  if (!mRegistered.load())
    return;

  // Throttled: 10 Hz is enough for a status panel and keeps the overlay from
  // dominating the frame when the game is already busy.
  const auto now = nowMs();
  if (!mDirty.load() || now - mLastSubmit < 60)
    return;
  mDirty.store(false);
  mLastSubmit = now;

  if (!mVisible.load()) {
    static const std::vector<pl::modmenu::DrawCommand> empty;
    pl::modmenu::submitDrawCommands(kHudModuleId, empty);
    return;
  }

  std::vector<pl::modmenu::DrawCommand> commands;
  commands.reserve(8);
  buildCommands(commands);
  pl::modmenu::submitDrawCommands(kHudModuleId, commands);
}

} // namespace levimace
