/*
 * Minimal jni.h shim.
 *
 * Preloader's ModContext exposes a JavaVM* so a mod *can* talk to the JVM, but
 * this mod never does: the whole point of the port is that everything happens
 * in native code inside the game process.  We still need the type to exist
 * because <pl/Mod.hpp> includes <jni.h>.  The shim mirrors the NDK's opaque
 * declarations, which is all that is required to hold a pointer.
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t jint;
typedef jint jsize;
typedef int32_t jboolean;
typedef int8_t jbyte;
typedef uint16_t jchar;
typedef int16_t jshort;
typedef int64_t jlong;
typedef float jfloat;
typedef double jdouble;
typedef int32_t jfieldID;
typedef int32_t jmethodID;
typedef void *jobject;
typedef jobject jclass;
typedef jobject jstring;
typedef jobject jthrowable;
typedef jobject jarray;
typedef jarray jbyteArray;

typedef const struct JNINativeInterface *JNIEnv;
typedef const struct JNIInvokeInterface *JavaVM;

struct JNIInvokeInterface {
  void *reserved0;
  void *reserved1;
  void *reserved2;
  jint (*DestroyJavaVM)(JavaVM *vm);
  jint (*AttachCurrentThread)(JavaVM *vm, void **penv, void *args);
  jint (*DetachCurrentThread)(JavaVM *vm);
  jint (*GetEnv)(JavaVM *vm, void **penv, jint version);
  jint (*AttachCurrentThreadAsDaemon)(JavaVM *vm, void **penv, void *args);
};

#ifdef __cplusplus
} /* extern "C" */
#endif
