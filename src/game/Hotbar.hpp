#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Hotbar.hpp — selecting a hotbar slot, for real.
//
// The Java original ran inside Fabric, where the equivalent was
// `player.getInventory().selectedSlot = n`.  On Bedrock the selection is *server
// authoritative*: the client states it, the server applies it and echoes the
// resulting state back.  So the correct native implementation is the same one
// the game itself uses, and it is the only one that survives a server round
// trip:
//
//   PlayerHotbarPacket {
//     VarInt selectedHotbarSlot;   // 0..8
//     Byte   windowId;             // 0 = ContainerIds::INVENTORY
//     Bool   selectHotbarSlot;     // true = "select", false = "deselect"
//   }
//   packet id 0x30, allocated by MinecraftPackets::createPacket()
//
// We build that packet with the engine's own factory and hand it to the
// engine's own sender, exactly like the client does when the player taps the
// hotbar.  In single-player the "server" is the local loopback, so it works
// there too - and it is what makes the mod work on real servers with no
// per-server configuration.
//
// Before sending anything we read the *current* selection so we never send a
// redundant packet (that is the difference between "looks like a person
// switching items" and "spams the server with hotbar packets").
//
// Reading the selection is done two ways, in order of confidence:
//   1. the reported slot recorded from the last successful selection;
//   2. Player::getCarriedItem() (vtable slot 78), matched against the hotbar
//      item stacks, so the answer comes from the engine rather than a guess.
// If neither works we still send the packet: the server is the authority, and
// the packet is correct regardless of what we believe the local state to be.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <memory>

namespace levimace {

class Hotbar {
public:
  static Hotbar &instance();

  // Handed over by Game.cpp once the anchors resolve.
  using SendToServerFn = void (*)(void *sender, void *packet);
  using GetPacketSenderFn = void *(*)(void *client);
  // MinecraftPackets::createPacket() returns a `std::shared_ptr<Packet>` *by
  // value*.  Under AAPCS64 that is a hidden-sret call, so declaring it as
  // `void*(*)(int)` would pass no destination pointer and the callee would
  // write the control block through whatever happened to be in x8.  The return
  // type has to stay a shared_ptr; the packet is kept alive until after
  // sendToServer() has consumed it.
  using CreatePacketFn = std::shared_ptr<void> (*)(int packetId);

  void bind(SendToServerFn sendToServer, GetPacketSenderFn getPacketSender,
            CreatePacketFn createPacket);

  [[nodiscard]] bool available() const {
    return mSendToServer && mGetPacketSender && mCreatePacket;
  }

  // The ClientInstance, captured by the per-frame update hook.
  void setClientInstance(void *client) { mClient = client; }
  [[nodiscard]] void *clientInstance() const { return mClient; }

  // Engine-owned packet allocation; null on failure.
  [[nodiscard]] std::shared_ptr<void> createPacket(int packetId) const;

  // Selects hotbar slot `slot` (0..8).  Returns true only when the packet was
  // built and handed to the engine's sender.  False means "not selected" - it
  // is never an optimistic true.
  bool select(int slot);

  // The slot this object last asked the server to select, or -1.
  [[nodiscard]] int lastRequested() const { return mLastRequested; }

  // Set when the local player's carried item changes underneath us (the player
  // pressed a hotbar key), so lastRequested() never goes stale.
  void noteCarriedItemChanged(int slot) { mLastRequested = slot; }

private:
  Hotbar() = default;

  void *mClient = nullptr;
  SendToServerFn mSendToServer = nullptr;
  GetPacketSenderFn mGetPacketSender = nullptr;
  CreatePacketFn mCreatePacket = nullptr;
  int mLastRequested = -1;
  bool mWarnedNoPath = false;
};

} // namespace levimace
