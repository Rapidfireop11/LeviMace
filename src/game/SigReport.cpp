#include "game/SigReport.hpp"

#include "game/Memory.hpp"

#include <algorithm>
#include <cstdio>
#include <optional>
#include <sstream>

namespace levimace::sig {
namespace {

struct Parsed {
  std::vector<std::uint8_t> bytes;
  std::vector<std::uint8_t> mask; // 0xFF fixed, 0x00 wildcard
  bool ok{};
};

Parsed parseRaw(std::string_view text) {
  Parsed out;
  int high = -1;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == ' ' || c == '\t' || c == '\n') {
      if (high >= 0) // a lone nibble is malformed
        return {};
      continue;
    }
    if (c == '?' || c == '*') {
      if (high >= 0)
        return {};
      // "??" is one wildcard byte; a lone '?' is read the same way.
      if (i + 1 < text.size() && (text[i + 1] == '?' || text[i + 1] == '*'))
        ++i;
      out.bytes.push_back(0);
      out.mask.push_back(0);
      continue;
    }
    int value = -1;
    if (c >= '0' && c <= '9')
      value = c - '0';
    else if (c >= 'A' && c <= 'F')
      value = c - 'A' + 10;
    else if (c >= 'a' && c <= 'f')
      value = c - 'a' + 10;
    else
      return {};
    if (high < 0) {
      high = value;
    } else {
      out.bytes.push_back(static_cast<std::uint8_t>((high << 4) | value));
      out.mask.push_back(0xFF);
      high = -1;
    }
  }
  if (high >= 0 || out.bytes.empty())
    return {};
  out.ok = true;
  return out;
}

std::string renderPrefix(const Parsed &parsed, std::size_t cut) {
  std::ostringstream text;
  for (std::size_t i = 0; i < cut; ++i) {
    if (i)
      text << ' ';
    if (!parsed.mask[i]) {
      text << "??";
    } else {
      char byte[4]{};
      std::snprintf(byte, sizeof(byte), "%02X", static_cast<unsigned>(parsed.bytes[i]));
      text << byte;
    }
  }
  return text.str();
}

} // namespace

std::size_t fixedBytesIn(std::string_view pattern) {
  const auto parsed = parseRaw(pattern);
  if (!parsed.ok)
    return 0;
  return static_cast<std::size_t>(
      std::count(parsed.mask.begin(), parsed.mask.end(), std::uint8_t{0xFF}));
}

std::string truncatePattern(std::string_view pattern, std::size_t fixedBytes,
                            std::size_t *coveredFixed) {
  const auto parsed = parseRaw(pattern);
  if (!parsed.ok || fixedBytes == 0)
    return {};

  std::size_t fixed = 0;
  std::size_t cut = 0;
  for (std::size_t i = 0; i < parsed.bytes.size(); ++i) {
    if (parsed.mask[i])
      ++fixed;
    cut = i + 1;
    if (fixed >= fixedBytes)
      break;
  }
  if (fixed == 0)
    return {};
  if (coveredFixed)
    *coveredFixed = fixed;
  return renderPrefix(parsed, cut);
}

std::size_t longestUniquePrefix(std::string_view pattern, const ModuleScan &scan,
                                std::size_t *addressOut, std::size_t *coveredOut,
                                std::size_t startFixed) {
  if (addressOut)
    *addressOut = 0;
  if (coveredOut)
    *coveredOut = 0;
  if (!scan)
    return 0;

  const auto total = fixedBytesIn(pattern);
  if (total < kMinPrefixFixed)
    return 0;

  const auto start = std::min(startFixed, total);
  for (std::size_t want = start;; --want) {
    std::size_t covered = 0;
    const auto text = truncatePattern(pattern, want, &covered);
    if (!text.empty()) {
      if (const auto compiled = Pattern::parse(text)) {
        const auto result = scan(*compiled);
        if (result.unique()) {
          if (addressOut)
            *addressOut = result.address;
          if (coveredOut)
            *coveredOut = covered;
          return covered;
        }
      }
    }
    if (want <= kMinPrefixFixed)
      break;
  }
  return 0;
}

std::string hexWindow(std::uintptr_t address, std::size_t bytes) {
  if (!address || bytes == 0)
    return {};
  const auto *start = reinterpret_cast<const void *>(address);
  if (!mem::readable(start, bytes))
    return {};

  std::ostringstream out;
  const auto *data = static_cast<const std::uint8_t *>(start);
  for (std::size_t i = 0; i < bytes; ++i) {
    if (i)
      out << ' ';
    char byte[4]{};
    std::snprintf(byte, sizeof(byte), "%02X", static_cast<unsigned>(data[i]));
    out << byte;
  }
  return out.str();
}

void annotate(AnchorReport &anchor, std::string_view pattern, const ModuleScan &scan) {
  if (anchor.exactMatches == 1 || !scan)
    return;

  // Start a little below the full length: the fixed-byte count of the original
  // pattern is the ceiling, and shortening by a couple of bytes is usually
  // enough to survive a rebuild.
  std::uintptr_t address = 0;
  std::size_t covered = 0;
  const auto total = fixedBytesIn(pattern);
  const auto start = total >= 2 ? total - 2 : total;
  if (longestUniquePrefix(pattern, scan, &address, &covered, start) == 0)
    return;

  anchor.fuzzy = true;
  anchor.prefixBytes = covered;
  anchor.fuzzyRva = address;
  anchor.prefix = truncatePattern(pattern, covered);
  anchor.window = hexWindow(address);
}

std::string renderReport(const std::vector<AnchorReport> &anchors, std::string_view build,
                         std::uintptr_t moduleSize) {
  std::ostringstream out;
  out << "LeviMace build report\n";
  out << "build: " << build << "\n";

  char size[32]{};
  std::snprintf(size, sizeof(size), "0x%lX",
                static_cast<unsigned long>(moduleSize));
  out << "moduleSize: " << size << "\n\n";

  std::size_t ok = 0;
  std::size_t missing = 0;
  for (const auto &anchor : anchors) {
    out << "[" << anchor.name << "]" << (anchor.required ? " required" : " optional") << "\n";
    if (anchor.exactMatches == 1) {
      char line[96]{};
      std::snprintf(line, sizeof(line), "  exact: 1 match rva 0x%lX\n",
                    static_cast<unsigned long>(anchor.rva));
      out << line;
      ++ok;
    } else {
      out << "  exact: " << anchor.exactMatches << " matches\n";
      if (anchor.fuzzy) {
        char line[128]{};
        std::snprintf(line, sizeof(line), "  fuzzy: %zu fixed bytes, 1 match rva 0x%lX\n",
                      anchor.prefixBytes, static_cast<unsigned long>(anchor.fuzzyRva));
        out << line;
        out << "  prefix: " << anchor.prefix << "\n";
        out << "  window: " << anchor.window << "\n";
      } else {
        out << "  fuzzy: none\n";
        ++missing;
      }
    }
    out << "\n";
  }

  out << "summary: " << ok << " exact, " << (anchors.size() - ok) << " not exact, "
      << missing << " with no fragment at all\n";
  if (moduleSize == 0)
    out << "note: the game library was not mapped when this ran\n";
  return out.str();
}

} // namespace levimace::sig
