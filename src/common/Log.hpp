#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Log.hpp — one short log path for the whole mod.
//
// Messages go to Android's logcat under the tag "LeviMace", so on a PC they are
// visible with:
//     adb logcat -s LeviMace
// The same lines are mirrored into <mod>/data/levimace.log (rotated at 512 KiB)
// because most players never have adb attached.
//
// Formatting is fmt (already vendored and used by preloader), so a log call
// cannot accidentally pass a std::string through varargs - that is undefined
// behaviour and was the first thing the Android build rejected.
//
// This is deliberately independent of pl::log::Logger so it also works from the
// loader callback and from the host self-test.
// ─────────────────────────────────────────────────────────────────────────────

#include "common/Platform.hpp"

#include <stdlib.h> // fmt references malloc/free in the global namespace

#include <fmt/format.h>

#include <string>
#include <string_view>

namespace levimace {

class Log {
public:
  template <typename... Args>
  static void i(fmt::format_string<Args...> format, Args &&...args) {
    emit(ANDROID_LOG_INFO, "I", fmt::vformat(format, fmt::make_format_args(args...)));
  }

  template <typename... Args>
  static void w(fmt::format_string<Args...> format, Args &&...args) {
    emit(ANDROID_LOG_WARN, "W", fmt::vformat(format, fmt::make_format_args(args...)));
  }

  template <typename... Args>
  static void e(fmt::format_string<Args...> format, Args &&...args) {
    emit(ANDROID_LOG_ERROR, "E", fmt::vformat(format, fmt::make_format_args(args...)));
  }

  template <typename... Args>
  static void d(fmt::format_string<Args...> format, Args &&...args) {
    emit(ANDROID_LOG_DEBUG, "D", fmt::vformat(format, fmt::make_format_args(args...)));
  }

  // Android priority (ANDROID_LOG_*) + pre-formatted text.
  static void raw(int priority, std::string_view text);

  // Called once from load(); enables the file mirror.
  static void attachFile(std::string_view path);
  static void detachFile();

private:
  static void emit(int priority, const char *level, const std::string &message);
};

} // namespace levimace
