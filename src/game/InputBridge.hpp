#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// InputBridge.hpp — how the bot presses buttons.
//
// HONESTY FIRST
//   There is no public "pretend the player pressed jump" API on LeviLauncher's
//   preloader: pl::input only *delivers* events from Android to the mod.  So the
//   bot writes the same structures the engine reads from the touch controls,
//   and calls the same virtual functions the touch controls call.  Each path has
//   a different confidence level, and the mod reports it at runtime:
//
//   VERIFIED (ship-usable)
//     * view rotation      - hook on LocalPlayer::applyTurnDelta (see
//                            combat/AimController.cpp)
//     * attack             - GameMode::attack
//     * use item           - GameMode::useItem
//
//   BEST EFFORT (guarded, degrades to "no movement" and says so)
//     * movement / jump    - MoveInputComponent: analog vector at +0x24 and the
//                            flag words at +0x00/+0x60.  Verified against the
//                            BedrockTools SDK's static_asserted layout.
//
//   NOT AN INPUT CONCERN
//     * hotbar selection   - the selected slot is server-authoritative state,
//                            so it is selected with a PlayerHotbarPacket rather
//                            than by writing an input field.  selectHotbarSlot()
//                            delegates to Hotbar and reports whether the packet
//                            was actually sent.
//
//   Nothing here ever writes to a page unless a writability probe passed, and
//   every failure path logs exactly once.  A degraded input layer must never
//   become a crash.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <string_view>

#include "game/Game.hpp"

namespace levimace {

struct InputCapabilities {
  bool movement{};
  bool jump{};
  bool hotbar{};
  bool useItem{};
  std::string_view reason; // why a capability is missing
};

class InputBridge {
public:
  static InputBridge &instance();

  // Probes the engine once per world join.  Safe to call repeatedly.
  void refresh();

  [[nodiscard]] InputCapabilities capabilities() const;

  // ── movement ───────────────────────────────────────────────────────────
  // strafe: -1 (left) .. 1 (right); forward: -1 (back) .. 1 (forward)
  void setMovement(float strafe, float forward, bool jump, bool sprint);
  void stopMovement();

  // ── actions ────────────────────────────────────────────────────────────
  void pressJump();
  void pressUse();
  // Selects a hotbar slot through Hotbar (PlayerHotbarPacket).  Returns true
  // only when the packet was handed to the engine's sender.
  bool selectHotbarSlot(int slot);

  // ── engine-facing helpers (used by Game.cpp) ────────────────────────────
  // Returns the MoveInputComponent for the local player, or nullptr.
  [[nodiscard]] void *moveInputComponent() const;
  [[nodiscard]] void *localPlayer() const;

private:
  InputBridge() = default;

  bool resolveMoveInput();
  bool probeWritable(void *address, std::size_t size);

  mutable InputCapabilities mCapabilities;
  void *mMoveInput{};
  std::int64_t mNextProbe{0};
};

} // namespace levimace
