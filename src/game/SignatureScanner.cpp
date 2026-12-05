#include "game/SignatureScanner.hpp"

#include <cstring>

namespace levimace::sig {
namespace {

int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

} // namespace

std::optional<Pattern> Pattern::parse(std::string_view text) {
  Pattern result;
  std::size_t fixed = 0;

  std::size_t i = 0;
  while (i < text.size()) {
    const char c = text[i];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
      ++i;
      continue;
    }

    // Wildcard tokens: "?", "??", "**".
    if (c == '?' || c == '*') {
      if (c == '?' && i + 1 < text.size() && text[i + 1] == '?')
        i += 2;
      else if (c == '*' && i + 1 < text.size() && text[i + 1] == '*')
        i += 2;
      else
        ++i;
      result.mBytes.push_back(0);
      result.mMask.push_back(0);
      continue;
    }

    // Two hex digits, optionally written as "AABB" without a space.
    const int hi = hexDigit(c);
    if (hi < 0) return std::nullopt;
    if (i + 1 >= text.size()) return std::nullopt;
    const int lo = hexDigit(text[i + 1]);
    if (lo < 0) return std::nullopt;

    result.mBytes.push_back(static_cast<std::uint8_t>((hi << 4) | lo));
    result.mMask.push_back(0xFF);
    ++fixed;
    i += 2;
  }

  if (result.mBytes.empty() || fixed < 8)
    return std::nullopt;

  result.mFixed = fixed;
  return result;
}

bool Pattern::matchesAt(const std::uint8_t *data) const {
  for (std::size_t i = 0; i < mBytes.size(); ++i) {
    if (mMask[i] && data[i] != mBytes[i])
      return false;
  }
  return true;
}

ScanResult scan(const void *begin, std::size_t size, const Pattern &pattern,
                std::size_t maxReported) {
  ScanResult result;
  if (!begin || size < pattern.size() || pattern.size() == 0)
    return result;

  const auto *data = static_cast<const std::uint8_t *>(begin);
  const std::size_t last = size - pattern.size();

  // Anchor on the first fixed byte to keep the scan linear in practice.
  const auto &bytes = pattern.bytes();
  const auto &mask = pattern.mask();
  std::size_t anchor = 0;
  for (; anchor < bytes.size(); ++anchor) {
    if (mask[anchor])
      break;
  }

  for (std::size_t i = 0; i <= last; ++i) {
    if (data[i + anchor] != bytes[anchor])
      continue;
    if (!pattern.matchesAt(data + i))
      continue;

    if (result.matches == 0)
      result.address = reinterpret_cast<std::uintptr_t>(data + i);
    ++result.matches;
    if (result.matches >= maxReported)
      return result;
  }

  return result;
}

} // namespace levimace::sig
