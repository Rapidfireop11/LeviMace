#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Platform.hpp — the one place that knows whether we are on Android or on a
// desktop host running the self-test.
//
// The mod itself only ever builds for Android; the host build exists so the pure
// logic can be tested without a phone.  Keeping the #ifdef here means no other
// file in the project has to care.
// ─────────────────────────────────────────────────────────────────────────────

#if defined(__ANDROID__)
#include <android/log.h>
#define LEVIMACE_ANDROID 1
#else
#define LEVIMACE_ANDROID 0

#include <cstdarg>
#include <cstdio>

// Host stand-ins for the Android log priorities, so Log.cpp compiles unchanged.
enum {
  ANDROID_LOG_UNKNOWN = 0,
  ANDROID_LOG_DEFAULT,
  ANDROID_LOG_VERBOSE,
  ANDROID_LOG_DEBUG,
  ANDROID_LOG_INFO,
  ANDROID_LOG_WARN,
  ANDROID_LOG_ERROR,
  ANDROID_LOG_FATAL,
  ANDROID_LOG_SILENT,
};

// On the host the log goes to stderr; there is no logcat.
static inline int __android_log_print(int priority, const char *tag, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
static inline int __android_log_print(int priority, const char *tag, const char *fmt, ...) {
  (void)priority;
  std::fprintf(stderr, "[%s] ", tag ? tag : "?");
  va_list args;
  va_start(args, fmt);
  std::vfprintf(stderr, fmt, args);
  va_end(args);
  std::fputc('\n', stderr);
  return 0;
}
#endif
