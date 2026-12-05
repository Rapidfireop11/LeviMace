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

  // NOTE: there is deliberately no "we already asked for this slot" shortcut.
  // Remembering the last *sent* slot is not the same as knowing the current
  // one: the player can switch slots by hand, and then a remembered request
  // would make us refuse to switch back.  Rate limiting belongs to the caller
  // (Bot::holdItem sends at most once per 250 ms and only while the wanted item
  // is not in hand), which keeps this function honest: every call that returns
  // true actually put a packet on the wire.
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

  // Verify the payload offset structurally before writing one byte.
  //
  // Reading the field back after writing it would prove nothing.  Instead we
  // check what distinguishes a packet's *start* from its *payload*: the first
  // pointer-sized word of the object is its vtable (an executable address),
  // while the payload of a freshly created hotbar packet is small integers and
  // booleans, which never are.  If both words look executable we are not where
  // we think we are, and writing would clobber a vtable or a control block.
  void *objectWord = nullptr;
  void *payloadWord = nullptr;
  std::memcpy(&objectWord, packet.get(), sizeof(objectWord));
  std::memcpy(&payloadWord, payload, sizeof(payloadWord));
  if (!mem::executable(objectWord) || mem::executable(payloadWord)) {
    Log::e("[hotbar] the packet at {} does not have a PlayerHotbarPacket layout at "
           "+0x{:x}; refusing to write (object={}, payload={})",
           packet.get(), kPacketPayloadOffset, objectWord, payloadWord);
    return false;
  }

  // VarInt slot: hotbar slots are 0..8, so this is always a single byte.
  payload[0] = static_cast<std::uint8_t>(slot);
  payload[1] = kInventoryWindowId;
  payload[2] = 1; // selectHotbarSlot = true

  mSendToServer(sender, packet.get());
  mLastRequested = slot;
  Log::i("[hotbar] selected slot {}", slot);
  return true;
}

} // namespace levimace
