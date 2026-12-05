#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Types.hpp — plain data shared by every layer.
//
// Kept separate from Game.hpp so the pure-logic code (aim, targeting, the
// self-test) can use these without pulling in the engine binding.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <string>

namespace levimace {

struct Vec3 {
  float x{};
  float y{};
  float z{};

  [[nodiscard]] Vec3 operator+(const Vec3 &o) const { return {x + o.x, y + o.y, z + o.z}; }
  [[nodiscard]] Vec3 operator-(const Vec3 &o) const { return {x - o.x, y - o.y, z - o.z}; }
  [[nodiscard]] Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
  [[nodiscard]] float length() const;
  [[nodiscard]] float distanceTo(const Vec3 &o) const { return (*this - o).length(); }
  [[nodiscard]] float horizontalDistanceTo(const Vec3 &o) const;
  [[nodiscard]] Vec3 normalized() const;
  [[nodiscard]] bool finite() const;
};

struct Vec2 {
  float x{}; // pitch (degrees)
  float y{}; // yaw   (degrees)
};

// Screen-space rectangle in surface pixels (the same space preloader's
// submitDrawCommands() and its touch callback use).
struct Rect {
  float x{};
  float y{};
  float w{};
  float h{};
};

// A player, as far as the mod cares about it.
struct PlayerInfo {
  const void *handle{};
  std::string name;
  Vec3 feet{};
  // The actor's authoritative AABB, straight from AABBShapeComponent.  The
  // highlight draws this box rather than an approximation, so what you see is
  // the engine's hitbox.
  Vec3 boxMin{};
  Vec3 boxMax{};
  float top{};
  float health{20.0f};
  bool valid{};
  bool sameSideAsLocal{};
};

// Inventory slots the bot needs to reach by hotbar index (0..8).
struct SlotQuery {
  int slot{-1};          // -1 when absent
  int stackCount{};
  // Description id of the item, e.g. "minecraft:mace".  Empty when absent or
  // when the id could not be read; callers must treat empty as "not this item".
  std::string name;
};

// Engine view rotation, in degrees, Bedrock convention:
//   pitch: negative = looking up, positive = looking down (delta space is
//          inverted, see combat/AimController.cpp).
//   yaw:   0 = south, positive rotates towards west.
struct ViewRotation {
  float pitch{};
  float yaw{};
  bool valid{};
};

} // namespace levimace
