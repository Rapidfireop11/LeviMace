#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// SignatureScanner.hpp — byte-pattern search with strict uniqueness.
//
// Patterns are written the way every Bedrock modding tool writes them:
//
//     "FF 43 07 D1 FD 7B 18 A9 ?? ?? ..."
//
// '??' is a wildcard byte.  The scan reports the *number* of matches, because
// a pattern that matches twice is worse than no pattern at all: it anchors to
// an arbitrary one of them and the mod then pokes the wrong function.
// Callers must treat matches != 1 as failure.
//
// This file has no Android dependencies, which is what lets the self-test
// binary exercise it on a desktop machine.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace levimace::sig {

class Pattern {
public:
  // Parses a hex pattern ("AA BB ?? CC").  Returns nullopt on malformed input,
  // on an empty pattern, or on a pattern shorter than 8 fixed bytes (too weak).
  static std::optional<Pattern> parse(std::string_view text);

  [[nodiscard]] std::size_t size() const { return mBytes.size(); }
  [[nodiscard]] std::size_t fixedBytes() const { return mFixed; }
  [[nodiscard]] const std::vector<std::uint8_t> &bytes() const { return mBytes; }
  [[nodiscard]] const std::vector<std::uint8_t> &mask() const { return mMask; }
  [[nodiscard]] bool matchesAt(const std::uint8_t *data) const;

private:
  std::vector<std::uint8_t> mBytes;
  std::vector<std::uint8_t> mMask; // 0xFF = must match, 0x00 = wildcard
  std::size_t mFixed{};
};

struct ScanResult {
  std::uintptr_t address{};     // first match, 0 when none
  std::size_t matches{};        // total matches; must be 1 to be usable
  [[nodiscard]] bool unique() const { return matches == 1 && address != 0; }
};

// Scans [begin, begin + size) for every non-overlapping-by-one occurrence.
// Stops counting after `maxReported` matches (enough to know it is ambiguous).
ScanResult scan(const void *begin, std::size_t size, const Pattern &pattern,
                std::size_t maxReported = 4);

} // namespace levimace::sig
