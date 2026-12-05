#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Game.hpp — the *only* place that knows how memory inside libminecraftpe.so
// is laid out.
//
// Everything above this layer (combat logic, UI, scheduler) talks to the game
// through IGameAccess, never through raw pointers.  That is what makes the mod
// portable across Minecraft builds: when a build moves a field or recompiles a
// function, only the profile table in Game.cpp / Offsets.hpp needs updating and
// the rest of the mod is untouched.
//
// Safety model (learned the hard way from the native PvP mods that ship for
// LeviLauncher):
//   * every pointer read is tag-stripped (top byte may be 0xb4/0xb5),
//   * every pointer is range/accessibility checked before it is dereferenced,
//   * every profile is rva-fingerprinted; a build that does not fingerprint
//     exactly is refused instead of being "hoped" correct,
//   * nothing is ever allocated/freed across the engine boundary (the engine
//     returns arrays we must never free).
// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "game/IEngineView.hpp"
#include "game/Types.hpp"

namespace levimace {

// ── engine contract ─────────────────────────────────────────────────────────
//
// A thin, explicit interface so the port can be exercised by a fake engine in
// the self-test binary.  The production implementation is EngineAccess, built
// on top of resolved engine functions + verified component offsets.
class IGameAccess {
public:
  virtual ~IGameAccess() = default;

  [[nodiscard]] virtual bool inWorld() const = 0;
  [[nodiscard]] virtual bool localPlayer(PlayerInfo &out) const = 0;
  [[nodiscard]] virtual ViewRotation viewRotation() const = 0;

  // Everything measured from the local player's feet.
  [[nodiscard]] virtual std::vector<PlayerInfo> nearbyPlayers(float range) const = 0;

  virtual bool canAttack(const PlayerInfo &target) const = 0;
  // True when the local player is actually gliding (elytra deployed).
  [[nodiscard]] virtual bool isGliding() const = 0;
  [[nodiscard]] virtual float fallDistance() const = 0;

  [[nodiscard]] virtual SlotQuery heldItem() const = 0;
  [[nodiscard]] virtual SlotQuery findItem(std::string_view name,
                                           float range = 64.0f) const = 0;

  virtual bool selectSlot(int slot) = 0;
  virtual bool attack(const PlayerInfo &target) = 0;
  virtual bool useItem() = 0;          // right click / use held item
  virtual bool useItemNow() = 0;       // same, but reported synchronously
  virtual bool startFlying() = 0;      // deploy elytra
  virtual void steerMovement(const Vec2 &move, bool jump, bool sprint) = 0;
  virtual void lookAt(const Vec3 &point) = 0;

  virtual void toast(std::string_view text) = 0;
  virtual void log(int level, std::string_view text) = 0;
};

// ── lifecycle ───────────────────────────────────────────────────────────────
//
// Implemented in Game.cpp.  Called once from the mod's enable().
struct EngineStatus {
  bool ready{};
  std::string build;               // profile name, "unlisted", or empty
  std::vector<std::string> missing; // unresolved anchors, human readable
  std::string detail;
};

class Game final : public IEngineView {
public:
  static Game &instance();

  // Directory the mod writes to (log, learned build files).  Set once by
  // LeviMaceMod::load(); empty means "do not write anything".
  static void setDataDir(std::filesystem::path dir);
  [[nodiscard]] static const std::filesystem::path &dataDir();

  // Resolve anchors and install the three hooks.  Idempotent.
  EngineStatus install();
  void uninstall();

  [[nodiscard]] bool ready() const;
  [[nodiscard]] const EngineStatus &status() const;
  [[nodiscard]] IGameAccess &access();

  // IEngineView: the camera query the aim controller needs.
  [[nodiscard]] ViewRotation viewRotation() const override;

  // Called from the engine's per-actor tick hook for the *client* local player.
  // Implemented by the bot layer; kept here so Game.cpp owns the hook bodies.
  static void onLocalTick();

private:
  Game();
  struct Impl;
  Impl *mImpl;
};

} // namespace levimace
