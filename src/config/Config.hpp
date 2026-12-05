#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Config.hpp — the mod's settings, their persistence and their UI schema.
//
// Three things live here, and they are deliberately in one file so a new
// setting cannot be half-added:
//
//   1. Config      — a plain aggregate with defaults that are safe on servers.
//   2. serialise()  — writes <mod>/config/config.json (hand-rolled JSON writer,
//                     no dependency, atomic rename so a crash cannot leave a
//                     truncated file).
//   3. schemaJson() — writes <mod>/config/config.schema.json.
//
// WHAT THE SCHEMA IS FOR
//   LeviLauncher renders a mod's settings page from config.schema.json.  Every
//   property with a "type" becomes a control; "enum" becomes a dropdown;
//   "minimum"/"maximum" become slider bounds; "description" becomes the help
//   text.  That is the reason this mod needs no Java at all: the settings UI is
//   data, not code.
//
//   The same schema is used for the in-game Mod Menu registrations in
//   ui/Menu.cpp, so both places show identical wording.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace levimace {

// How the bot is allowed to get above the target.
enum class FlightMode : std::uint8_t {
  TowerToDive = 0,    // firework straight up, then dive  (classic)
  WindChargeLoop = 1, // stay airborne with wind charges, dive from height
  GroundOnly = 2,     // never fly; grounded fall-smash only
};

struct Config {
  int version = 1;

  // master switch (also mirrored by the HUD button and the volume key)
  bool enabled = false;

  // ── targeting ────────────────────────────────────────────────────────────
  float targetRange = 24.0f;
  bool ignoreFriends = true;
  std::string friendList; // comma separated, case sensitive

  // ── technique ────────────────────────────────────────────────────────────
  FlightMode flightMode = FlightMode::TowerToDive;
  float attackHeight = 6.0f;     // preferred height above the target
  float diveStartHeight = 12.0f; // height above target at which the dive starts
  float maxAscent = 40.0f;       // hard ceiling above the target
  bool useWindBurstChain = true; // re-dive while wind burst keeps us airborne
  bool autoRecover = true;       // water bucket / slow falling after a smash
  bool groundCombo = true;       // grounded fall-smash when flying is unsafe

  // ── combat ───────────────────────────────────────────────────────────────
  float attackRange = 3.2f;    // horizontal blocks
  float aimTolerance = 5.0f;   // degrees; never swing outside this cone
  int swingCooldownMs = 650;   // mace recovery is ~1.65 s at full charge
  bool swingWhileFalling = true;

  // ── player highlight (ESP) ───────────────────────────────────────────────
  bool highlightPlayers = true;   // world-space box around every nearby player
  float highlightRange = 48.0f;   // blocks; independent of the target range
  bool highlightTargetOnly = false;
  // ARGB.  The target uses the first colour, everyone else the second.
  std::uint32_t highlightTargetColor = 0xFF3FB950u;
  std::uint32_t highlightOtherColor = 0xFF5C6B7Cu;
  // Line width in world units (0.02 is roughly a vanilla block outline).
  float highlightThickness = 0.02f;

  // ── automatic slot switching ─────────────────────────────────────────────
  // Select the mace slot automatically via the engine's hotbar packet.  Turning
  // this off means the player selects it, which is also supported.
  bool autoSelectSlot = true;

  // ── humanisation ─────────────────────────────────────────────────────────
  bool humanisation = true;
  float aimSpeed = 180.0f;    // degrees per second
  float aimWobble = 1.2f;     // degrees of sway while tracking
  float reactionMinMs = 120.0f;
  float reactionMaxMs = 260.0f;
  float missChance = 0.12f;
  float missRampPerHit = 0.04f;
  float jitterMs = 40.0f;
  bool simulatePing = true;
  float simulatedPingMs = 90.0f;

  // ── safety ───────────────────────────────────────────────────────────────
  bool debugLog = false;
  std::uint32_t rngSeed = 0; // 0 = fresh random seed per session

  // Friend list parsed once on load.
  [[nodiscard]] bool isFriend(std::string_view name) const;
};

// ── persistence ─────────────────────────────────────────────────────────────
namespace config {

// Loads config.json, merging onto defaults (missing keys keep their default,
// unknown keys are ignored, a corrupt file falls back to defaults and is
// rewritten).  Returns false only when the file cannot be written at all.
bool load(const std::string &path, Config &out);

// Writes config.json through a temporary file + rename.
bool save(const std::string &path, const Config &value);

// JSON-Schema document as consumed by LeviLauncher (and by the Mod Menu).
std::string schemaJson();

// Human-readable name, used by the log and both UIs.
const char *label(FlightMode mode);

} // namespace config

} // namespace levimace
