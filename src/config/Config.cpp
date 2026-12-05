#include "config/Config.hpp"

#include "common/Log.hpp"
#include "common/Util.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace levimace {
namespace {

using nlohmann::ordered_json;

std::string trimmed(std::string_view text) {
  std::size_t begin = 0;
  std::size_t end = text.size();
  while (begin < end && std::isspace(static_cast<unsigned char>(text[begin])))
    ++begin;
  while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])))
    --end;
  return std::string(text.substr(begin, end - begin));
}

template <typename T>
void readNumber(const nlohmann::json &json, const char *key, T &target, T low, T high) {
  if (!json.contains(key))
    return;
  const auto &value = json.at(key);
  if (!value.is_number())
    return;
  T parsed = static_cast<T>(value.get<double>());
  target = std::clamp<T>(parsed, low, high);
}

void readBool(const nlohmann::json &json, const char *key, bool &target) {
  if (json.contains(key) && json.at(key).is_boolean())
    target = json.at(key).get<bool>();
}

void readString(const nlohmann::json &json, const char *key, std::string &target) {
  if (json.contains(key) && json.at(key).is_string())
    target = json.at(key).get<std::string>();
}

void readEnum(const nlohmann::json &json, const char *key, int &target, int low, int high) {
  if (!json.contains(key) || !json.at(key).is_number_integer())
    return;
  target = std::clamp(json.at(key).get<int>(), low, high);
}

// One place that lists every setting once: load, save and the schema all walk
// this table, which is what keeps them from drifting apart.
struct Field {
  const char *key;
  enum class Kind { Bool, Number, Integer, Text, Enum, ReadOnly } kind;
  const char *title;
  const char *description;
  double minimum;
  double maximum;
  std::vector<std::string> options; // for Enum
};

const std::vector<Field> &fields() {
  static const std::vector<Field> table = {
      {"version", Field::Kind::ReadOnly, "Config version", "", 0, 0, {}},

      {"enabled", Field::Kind::Bool, "Enabled", "Master switch for the bot.", 0, 0, {}},

      {"targetRange", Field::Kind::Number, "Target range (blocks)",
       "How far away a target may be before the bot ignores it.", 4, 64, {}},
      {"ignoreFriends", Field::Kind::Bool, "Skip friends",
       "Players named in the friend list are never targeted.", 0, 0, {}},
      {"friendList", Field::Kind::Text, "Friend list",
       "Comma separated player names.", 0, 0, {}},

      {"flightMode", Field::Kind::Enum, "Flight technique",
       "TowerToDive: firework up, then dive. WindChargeLoop: stay airborne with wind "
       "charges. GroundOnly: never fly.",
       0, 0, {"TowerToDive", "WindChargeLoop", "GroundOnly"}},
      {"attackHeight", Field::Kind::Number, "Attack height (blocks)",
       "Preferred height above the target before the dive begins.", 6, 40, {}},
      {"diveStartHeight", Field::Kind::Number, "Dive start height (blocks)",
       "Height difference at which the nose-over into the dive happens.", 2, 24, {}},
      {"maxAscent", Field::Kind::Number, "Maximum ascent (blocks)",
       "Never climb higher than this above the target.", 10, 80, {}},
      {"useWindBurstChain", Field::Kind::Bool, "Wind burst chaining",
       "Dive again immediately while wind burst keeps you airborne.", 0, 0, {}},
      {"autoRecover", Field::Kind::Bool, "Automatic recovery",
       "Place a water bucket or use slow falling after a smash.", 0, 0, {}},
      {"groundCombo", Field::Kind::Bool, "Ground smash combos",
       "Allow grounded fall-smash attacks when flying is unsafe.", 0, 0, {}},

      {"attackRange", Field::Kind::Number, "Attack range (blocks)",
       "Horizontal reach required before swinging.", 2, 6, {}},
      {"aimTolerance", Field::Kind::Number, "Aim tolerance (degrees)",
       "Never swing while the crosshair is further than this from the target.", 1, 20, {}},
      {"swingCooldownMs", Field::Kind::Integer, "Minimum time between hits (ms)",
       "Mace recovery is about 1.65 s at full charge; this is the floor.", 300, 2000, {}},
      {"swingWhileFalling", Field::Kind::Bool, "Require a 1.5 block fall before swinging",
       "Require a 1.5 block fall so the mace smash bonus applies.", 0, 0, {}},

      {"highlightPlayers", Field::Kind::Bool, "Highlight players (ESP)",
       "Draw a world-space box around nearby players. Works in single-player and "
       "on servers; it needs no server permission because nothing leaves the client.",
       0, 0, {}},
      {"highlightRange", Field::Kind::Number, "Highlight range (blocks)",
       "How far away a player is still highlighted.", 8, 128, {}},
      {"highlightTargetOnly", Field::Kind::Bool, "Highlight only the current target",
       "Draw one box instead of one per nearby player.", 0, 0, {}},
      {"highlightTargetColor", Field::Kind::Integer, "Target box colour (ARGB)",
       "32-bit colour, for example 4282352984 is green.", 0, 4294967295.0, {}},
      {"highlightOtherColor", Field::Kind::Integer, "Other boxes colour (ARGB)",
       "32-bit colour used for players that are not the current target.", 0,
       4294967295.0, {}},
      {"highlightThickness", Field::Kind::Number, "Box line thickness",
       "Size of the line box in world units.", 0.005, 0.1, {}},

      {"autoSelectSlot", Field::Kind::Bool, "Switch hotbar slot automatically",
       "Selects the mace slot with the same hotbar packet the game sends when you "
       "tap the hotbar. Turn this off to pick the slot yourself.", 0, 0, {}},

      {"humanisation", Field::Kind::Bool, "Humanise input",
       "Aim smoothing, reaction time, timing jitter and deliberate misses.", 0, 0, {}},
      {"aimSpeed", Field::Kind::Number, "Aim speed (degrees/second)",
       "Maximum rotation speed. Lower looks more human, higher tracks better.", 40, 900, {}},
      {"aimWobble", Field::Kind::Number, "Aim wobble (degrees)",
       "Amount of idle sway while tracking a target.", 0, 6, {}},
      {"reactionMinMs", Field::Kind::Number, "Fastest reaction (ms)",
       "Shortest delay before the bot starts tracking a new threat.", 60, 400, {}},
      {"reactionMaxMs", Field::Kind::Number, "Slowest reaction (ms)",
       "Longest delay before the bot starts tracking a new threat.", 200, 900, {}},
      {"missChance", Field::Kind::Number, "Miss chance",
       "Probability of deliberately missing a swing (0 to 0.5).", 0, 0.5, {}},
      {"missRampPerHit", Field::Kind::Number, "Miss ramp per extra hit",
       "Extra miss chance added for every hit beyond a three hit combo.", 0, 0.3, {}},
      {"jitterMs", Field::Kind::Number, "Timing jitter (ms)",
       "Random variation added to every timed action.", 0, 120, {}},
      {"simulatePing", Field::Kind::Bool, "Simulate network latency",
       "Delay actions as if the connection had latency.", 0, 0, {}},
      {"simulatedPingMs", Field::Kind::Number, "Simulated latency (ms)",
       "Latency used when simulation is on.", 0, 150, {}},

      {"debugLog", Field::Kind::Bool, "Verbose log",
       "Adds [dbg] lines to logcat and to data/levimace.log.", 0, 0, {}},
      {"rngSeed", Field::Kind::Integer, "Random seed",
       "0 picks a new seed every session. Set it to reproduce a session.", 0, 4294967295.0, {}},
  };
  return table;
}

void writeJsonFile(const std::string &path, const ordered_json &value) {
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);

  const std::string temp = path + ".tmp";
  {
    std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
    if (!stream)
      return;
    stream << value.dump(2) << '\n';
    if (!stream.good())
      return;
  }
  std::filesystem::rename(temp, path, ec);
  if (ec) {
    std::filesystem::remove(path, ec);
    ec.clear();
    std::filesystem::rename(temp, path, ec);
  }
}

} // namespace

bool Config::isFriend(std::string_view name) const {
  std::size_t start = 0;
  while (start < friendList.size()) {
    const auto comma = friendList.find(',', start);
    const auto piece = std::string_view(friendList).substr(
        start, comma == std::string::npos ? std::string::npos : comma - start);
    if (!trimmed(piece).empty() && trimmed(piece) == name)
      return true;
    if (comma == std::string::npos)
      break;
    start = comma + 1;
  }
  return false;
}

namespace config {

bool load(const std::string &path, Config &out) {
  Config value; // defaults

  bool needsWrite = false;
  ordered_json json = ordered_json::object();

  if (std::filesystem::exists(path)) {
    try {
      std::ifstream stream(path, std::ios::binary);
      stream >> json;
      if (!json.is_object()) {
        json = ordered_json::object();
        needsWrite = true;
      }
    } catch (const std::exception &ex) {
      Log::w("config: {} is unreadable ({}), using defaults", path, ex.what());
      json = ordered_json::object();
      needsWrite = true;
    }
  } else {
    needsWrite = true;
  }

  readBool(json, "enabled", value.enabled);

  readNumber(json, "targetRange", value.targetRange, 4.0f, 64.0f);
  readBool(json, "ignoreFriends", value.ignoreFriends);
  readString(json, "friendList", value.friendList);

  int flightMode = static_cast<int>(value.flightMode);
  readEnum(json, "flightMode", flightMode, 0, 2);
  value.flightMode = static_cast<FlightMode>(flightMode);
  readNumber(json, "attackHeight", value.attackHeight, 6.0f, 40.0f);
  readNumber(json, "diveStartHeight", value.diveStartHeight, 2.0f, 24.0f);
  readNumber(json, "maxAscent", value.maxAscent, 10.0f, 80.0f);
  readBool(json, "useWindBurstChain", value.useWindBurstChain);
  readBool(json, "autoRecover", value.autoRecover);
  readBool(json, "groundCombo", value.groundCombo);

  readNumber(json, "attackRange", value.attackRange, 2.0f, 6.0f);
  readNumber(json, "aimTolerance", value.aimTolerance, 1.0f, 20.0f);
  readNumber(json, "swingCooldownMs", value.swingCooldownMs, 300, 2000);
  readBool(json, "swingWhileFalling", value.swingWhileFalling);

  readBool(json, "humanisation", value.humanisation);
  readNumber(json, "aimSpeed", value.aimSpeed, 40.0f, 900.0f);
  readNumber(json, "aimWobble", value.aimWobble, 0.0f, 6.0f);
  readNumber(json, "reactionMinMs", value.reactionMinMs, 60.0f, 400.0f);
  readNumber(json, "reactionMaxMs", value.reactionMaxMs, 200.0f, 900.0f);
  readNumber(json, "missChance", value.missChance, 0.0f, 0.5f);
  readNumber(json, "missRampPerHit", value.missRampPerHit, 0.0f, 0.3f);
  readNumber(json, "jitterMs", value.jitterMs, 0.0f, 120.0f);
  readBool(json, "simulatePing", value.simulatePing);
  readNumber(json, "simulatedPingMs", value.simulatedPingMs, 0.0f, 150.0f);

  readBool(json, "highlightPlayers", value.highlightPlayers);
  readNumber(json, "highlightRange", value.highlightRange, 8.0f, 128.0f);
  readBool(json, "highlightTargetOnly", value.highlightTargetOnly);
  readNumber(json, "highlightTargetColor", value.highlightTargetColor, 0u, 4294967295u);
  readNumber(json, "highlightOtherColor", value.highlightOtherColor, 0u, 4294967295u);
  readNumber(json, "highlightThickness", value.highlightThickness, 0.005f, 0.1f);
  readBool(json, "autoSelectSlot", value.autoSelectSlot);
  readBool(json, "debugLog", value.debugLog);
  readNumber(json, "rngSeed", value.rngSeed, 0u, 4294967295u);

  // Reaction bounds must stay ordered or the scheduler degenerates.
  if (value.reactionMaxMs < value.reactionMinMs)
    value.reactionMaxMs = value.reactionMinMs;

  out = value;

  if (needsWrite || json.value("version", 0) != value.version) {
    if (!save(path, value))
      Log::w("config: cannot write {}", path);
  }
  return true;
}

bool save(const std::string &path, const Config &value) {
  ordered_json json = ordered_json::object();
  json["version"] = value.version;
  json["enabled"] = value.enabled;

  json["targetRange"] = value.targetRange;
  json["ignoreFriends"] = value.ignoreFriends;
  json["friendList"] = value.friendList;

  json["flightMode"] = static_cast<int>(value.flightMode);
  json["attackHeight"] = value.attackHeight;
  json["diveStartHeight"] = value.diveStartHeight;
  json["maxAscent"] = value.maxAscent;
  json["useWindBurstChain"] = value.useWindBurstChain;
  json["autoRecover"] = value.autoRecover;
  json["groundCombo"] = value.groundCombo;

  json["attackRange"] = value.attackRange;
  json["aimTolerance"] = value.aimTolerance;
  json["swingCooldownMs"] = value.swingCooldownMs;
  json["swingWhileFalling"] = value.swingWhileFalling;

  json["humanisation"] = value.humanisation;
  json["aimSpeed"] = value.aimSpeed;
  json["aimWobble"] = value.aimWobble;
  json["reactionMinMs"] = value.reactionMinMs;
  json["reactionMaxMs"] = value.reactionMaxMs;
  json["missChance"] = value.missChance;
  json["missRampPerHit"] = value.missRampPerHit;
  json["jitterMs"] = value.jitterMs;
  json["simulatePing"] = value.simulatePing;
  json["simulatedPingMs"] = value.simulatedPingMs;

  json["highlightPlayers"] = value.highlightPlayers;
  json["highlightRange"] = value.highlightRange;
  json["highlightTargetOnly"] = value.highlightTargetOnly;
  json["highlightTargetColor"] = value.highlightTargetColor;
  json["highlightOtherColor"] = value.highlightOtherColor;
  json["highlightThickness"] = value.highlightThickness;
  json["autoSelectSlot"] = value.autoSelectSlot;
  json["debugLog"] = value.debugLog;
  json["rngSeed"] = value.rngSeed;

  writeJsonFile(path, json);
  return std::filesystem::exists(path);
}

std::string schemaJson() {
  ordered_json schema = ordered_json::object();
  schema["$schema"] = "https://json-schema.org/draft/2020-12/schema";
  schema["title"] = "LeviMace settings";
  schema["description"] =
      "Automated mace combat: elytra dive, smash timing, recovery and humanised aim.";
  schema["type"] = "object";

  ordered_json properties = ordered_json::object();
  for (const auto &field : fields()) {
    ordered_json property = ordered_json::object();
    switch (field.kind) {
    case Field::Kind::Bool:
      property["type"] = "boolean";
      break;
    case Field::Kind::Number:
      property["type"] = "number";
      property["minimum"] = field.minimum;
      property["maximum"] = field.maximum;
      break;
    case Field::Kind::Integer:
      property["type"] = "integer";
      property["minimum"] = field.minimum;
      property["maximum"] = field.maximum;
      break;
    case Field::Kind::Text:
      property["type"] = "string";
      break;
    case Field::Kind::Enum: {
      property["type"] = "integer";
      ordered_json options = ordered_json::array();
      for (std::size_t i = 0; i < field.options.size(); ++i) {
        ordered_json option = ordered_json::object();
        option["value"] = static_cast<int>(i);
        option["title"] = field.options[i];
        options.push_back(std::move(option));
      }
      property["oneOf"] = std::move(options);
      break;
    }
    case Field::Kind::ReadOnly:
      property["type"] = "integer";
      property["readOnly"] = true;
      break;
    }

    if (field.title && *field.title)
      property["title"] = field.title;
    if (field.description && *field.description)
      property["description"] = field.description;

    properties[field.key] = std::move(property);
  }

  schema["properties"] = std::move(properties);
  return schema.dump(2);
}

const char *label(FlightMode mode) {
  switch (mode) {
  case FlightMode::TowerToDive: return "Tower then dive";
  case FlightMode::WindChargeLoop: return "Wind charge loop";
  case FlightMode::GroundOnly: return "Ground only";
  }
  return "Tower then dive";
}

} // namespace config
} // namespace levimace
