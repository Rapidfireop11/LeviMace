/*
 * Minimal android/log.h shim.
 *
 * The real header lives in the Android NDK (<ndk>/toolchains/llvm/prebuilt/<host>/sysroot/usr/include/android/log.h).  This shim exists only so that the
 * project can be compiled on a machine without the NDK (for example the CI
 * "syntax/ABI check" job, or a plain zig/clang cross build): it declares the
 * exact same prototypes that the NDK declares, so code compiled against this
 * shim and code compiled against the NDK are ABI-identical.
 */
#pragma once

#include <stdarg.h>
#include <stdint.h>
#include <sys/cdefs.h>

#ifndef __BEGIN_DECLS
#define __BEGIN_DECLS
#define __END_DECLS
#endif

__BEGIN_DECLS

typedef enum android_LogPriority {
  ANDROID_LOG_UNKNOWN = 0,
  ANDROID_LOG_DEFAULT,
  ANDROID_LOG_VERBOSE,
  ANDROID_LOG_DEBUG,
  ANDROID_LOG_INFO,
  ANDROID_LOG_WARN,
  ANDROID_LOG_ERROR,
  ANDROID_LOG_FATAL,
  ANDROID_LOG_SILENT,
} android_LogPriority;

int __android_log_write(int prio, const char *tag, const char *text);
int __android_log_print(int prio, const char *tag, const char *fmt, ...)
    __attribute__((__format__(printf, 3, 4)));
int __android_log_vprint(int prio, const char *tag, const char *fmt, va_list ap);
void __android_log_assert(const char *cond, const char *tag, const char *fmt,
                          ...)
    __attribute__((__noreturn__));

__END_DECLS
