#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// SigReport.hpp — describe what the engine scan actually saw, so an unknown
// Minecraft build can be ported without shipping a 200 MB library around.
//
// The library lives on the player's phone and is far too large to hand back, so
// the measurement has to happen in-process.  Two kinds of evidence come out:
//
//   * anchors matching exactly once -> a measured rva, usable as-is.
//   * anchors matching zero times   -> the *local* byte window around the
//     nearest surviving fragment of the pattern, so a fresh pattern can be cut
//     for the new build.  A prologue pattern that no longer matches is almost
//     always still findable by shortening it: a rebuild perturbs the body, not
//     the first few instructions, so the same function is located by lowering
//     the required match length and reading what is actually there.
//
// This is diagnostic code only.  It never writes to the engine and never
// installs a hook; it reads memory the process has already mapped.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "game/SignatureScanner.hpp"

namespace levimace::sig {

// Local window captured around a fuzzy match: long enough to contain a fresh
// 40-byte prologue with room to spare.
inline constexpr std::size_t kWindowBytes = 48;

// Shortest prefix worth reporting.  Below this a pattern matches hundreds of
// functions and the window would be meaningless.
inline constexpr std::size_t kMinPrefixFixed = 12;

// The caller supplies the engine scan, so this file stays free of Android-only
// headers and can be exercised by the host self-test.
using ModuleScan = std::function<ScanResult(const Pattern &)>;

struct AnchorReport {
  std::string name;
  bool required{};

  std::size_t exactMatches{};   // what the gate acts on
  std::uintptr_t rva{};         // valid only when exactMatches == 1

  // Filled in only when the exact scan found nothing.
  bool fuzzy{};
  std::size_t prefixBytes{};    // fixed bytes in the shortened pattern
  std::uintptr_t fuzzyRva{};
  std::string prefix;           // the shortened pattern
  std::string window;           // kWindowBytes at fuzzyRva, uppercase hex
};

// Shortens a hex pattern to its first `fixedBytes` fixed bytes, keeping
// wildcards in place.  `coveredFixed` reports how many fixed bytes survived.
std::string truncatePattern(std::string_view pattern, std::size_t fixedBytes,
                            std::size_t *coveredFixed = nullptr);

// Counts the fixed (non-wildcard) bytes in a pattern.
std::size_t fixedBytesIn(std::string_view pattern);

// Finds the longest short enough that it matches exactly once.  Searches from
// `startFixed` down to kMinPrefixFixed.  Returns 0 when nothing matched once.
std::size_t longestUniquePrefix(std::string_view pattern, const ModuleScan &scan,
                                std::size_t *addressOut, std::size_t *coveredOut,
                                std::size_t startFixed);

// Uppercase hex of `bytes` at `address`, or an empty string when unreadable.
std::string hexWindow(std::uintptr_t address, std::size_t bytes = kWindowBytes);

// Fills in the fuzzy fields of one anchor.
void annotate(AnchorReport &anchor, std::string_view pattern, const ModuleScan &scan);

// Renders the whole report as plain text.
std::string renderReport(const std::vector<AnchorReport> &anchors, std::string_view build,
                         std::uintptr_t moduleSize);

} // namespace levimace::sig
