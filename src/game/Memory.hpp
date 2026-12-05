#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Memory.hpp — defensive reads from the game process.
//
// Every read the mod performs goes through here.  The rules are the distilled
// crash history of shipping native PvP mods on Android:
//
//   1. Pointers are *tagged* on this platform.  A perfectly good heap pointer
//      can look like 0xb4000071b6955da8; the top byte is a hardware tag, not
//      part of the address.  Anything that compares pointers must strip it
//      first, or it will classify valid pointers as garbage (and vice versa).
//   2. A pointer obtained from the engine must be proven to point at readable
//      memory before it is dereferenced.  We prove it from /proc/self/maps.
//   3. The engine hands out vectors it owns.  Those must never be freed by us;
//      we only ever read them.
//   4. Reads are bounded and sanity-checked.  A NaN AABB or a coordinate at
//      infinity is treated as "no data", never as "0,0,0".
// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace levimace::mem {

// Strips the AArch64 top-byte tag from a pointer value.
[[nodiscard]] inline std::uintptr_t untag(const void *p) {
  return reinterpret_cast<std::uintptr_t>(p) & 0x00FFFFFFFFFFFFFFULL;
}

// True when the pointer (tag stripped) points inside a readable mapping of the
// process.  Cached; call refreshMaps() after the game finishes loading if you
// need to re-scan (not normally necessary).
[[nodiscard]] bool readable(const void *p, std::size_t size = 1);

// Same question for executable mappings.  Used before calling through a
// function pointer that was read out of engine memory.
[[nodiscard]] bool executable(const void *p);

// True when the pointer looks like a plausible engine object pointer: non-null,
// tagged only with the tags this platform uses, and readable.  This is the
// check that keeps bogus values (0x4080000000000001 etc.) from being jumped to.
[[nodiscard]] bool plausibleObject(const void *p);

// Reads a pointer-sized field out of an object, after validating both the
// object and the resulting pointer.  Returns nullptr instead of a bad pointer.
[[nodiscard]] const void *readPtr(const void *object, std::size_t offset);

template <typename T>
[[nodiscard]] std::optional<T> readObject(const void *base, std::size_t offset) {
  if (!base || !readable(static_cast<const char *>(base) + offset, sizeof(T)))
    return std::nullopt;
  T value{};
  __builtin_memcpy(&value, static_cast<const char *>(base) + offset, sizeof(T));
  return value;
}

// Reads a vector<{T,float,float}>-like range [begin,end) that the engine owns.
// Both endpoints are validated first; a bad range yields an empty span instead
// of a crash.
struct EngineRange {
  const void *begin{};
  const void *end{};
  std::size_t stride{};
  [[nodiscard]] std::size_t count() const;
};

[[nodiscard]] EngineRange readRange(const void *object, std::size_t beginOffset,
                                    std::size_t endOffset, std::size_t stride);

// Called once at install time; parses /proc/self/maps.
bool refreshMaps();

// Base address and size of the loaded libminecraftpe.so image, 0 if absent.
struct ModuleInfo {
  std::uintptr_t base{};
  std::uintptr_t size{};
  bool present() const { return base != 0 && size != 0; }
};

[[nodiscard]] ModuleInfo minecraftModule();

// Converts an in-process address to an rva (offset from module base).
[[nodiscard]] std::uintptr_t toRva(std::uintptr_t address);

} // namespace levimace::mem
