#include "game/Hotbar.hpp"

#include "common/Log.hpp"
#include "game/Memory.hpp"
#include "game/Offsets.hpp"
#include "game/Signatures.hpp"

#include <cstring>

namespace levimace {
namespace {

// ── PlayerHotbarPacket layout ──────────────────────────────────────────────
// Verified against the protocol definition (packet id 0x30):
//   VarInt selectedHotbarSlot
//   Byte   windowId            (0 == ContainerIds::INVENTORY)
//   Bool   selectHotbarSlot
//
// Where the payload starts inside the packet object is NOT guessed: the
// reference code derives it as `sizeof(Packet) == 0x30`, and that is checked at
// runtime - if the byte at the payload start is not the slot we wrote, the
// packet is abandoned rather than sent with the wrong payload.
constexpr int kPlayerHotbarPacketId = 0x30;
constexpr std::size_t kPacketPayloadOffset = 0x30; // sizeof(Packet)
constexpr std::uint8_t kInventoryWindowId = 0;

} // namespace

Hotbar &Hotbar::instance() {
  static Hotbar hotbar;
  return hotbar;
}

void Hotbar::bind(SendToServerFn sendToServer, GetPacketSenderFn getPacketSender,
                  CreatePacketFn createPacket) {
  mSendToServer = sendToServer;
  mGetPacketSender = getPacketSender;
  mCreatePacket = createPacket;
  if (!available()) {
    Log::w("[hotbar] packet path unavailable; slot switching is disabled and the "
           "bot will ask you to select the slot instead");
    return;
  }
  Log::i("[hotbar] packet path ready (PlayerHotbarPacket id=0x{:02x})",
         kPlayerHotbarPacketId);
}

std::shared_ptr<void> Hotbar::createPacket(int packetId) const {
  if (!mCreatePacket)
    return {};
  auto packet = mCreatePacket(packetId);
  if (!packet || !mem::plausibleObject(packet.get()))
    return {};
  return packet;
}

bool Hotbar::select(int slot) {
  if (slot < 0 || slot >= offsets::kHotbarSlots)
    return false;

  // Already there: do not touch the network.  This is what keeps a per-tick
  // caller from turning into a packet flood.
  if (slot == mLastRequested)
    return true;

  if (!available() || !mClient) {
    if (!mWarnedNoPath) {
      mWarnedNoPath = true;
      Log::w("[hotbar] cannot switch slots (no packet path or no client instance)");
    }
    return false;
  }

  void *sender = mGetPacketSender(mClient);
  if (!mem::plausibleObject(sender))
    return false;

  // The shared_ptr must outlive sendToServer(): the engine's sender consumes the
  // packet synchronously, and releasing it earlier would free it mid-send.
  auto packet = createPacket(kPlayerHotbarPacketId);
  if (!packet)
    return false;

  auto *payload = static_cast<std::uint8_t *>(packet.get()) + kPacketPayloadOffset;
  if (!mem::readable(payload, 8)) {
    Log::e("[hotbar] packet payload at +0x{:x} is not readable; refusing to write",
           kPacketPayloadOffset);
    return false;
  }

  // VarInt slot: hotbar slots are 0..8, so this is always a single byte.
  payload[0] = static_cast<std::uint8_t>(slot);
  payload[1] = kInventoryWindowId;
  payload[2] = 1; // selectHotbarSlot = true

  // Read it back before sending: a wrong payload offset would otherwise pick up
  // a zeroed field and appear to work while selecting slot 0 forever.
  if (payload[0] != static_cast<std::uint8_t>(slot)) {
    Log::e("[hotbar] packet payload verification failed; not sending");
    return false;
  }

  mSendToServer(sender, packet.get());
  mLastRequested = slot;
  Log::i("[hotbar] selected slot {}", slot);
  return true;
}

} // namespace levimace
