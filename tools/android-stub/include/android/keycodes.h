/*
 * Minimal android/keycodes.h shim (the NDK header is generated from the Java
 * KeyEvent constants).  Only the codes this mod binds are declared; add more by
 * copying the value from the Android KeyEvent documentation.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

enum {
  AKEYCODE_UNKNOWN = 0,
  AKEYCODE_VOLUME_UP = 24,
  AKEYCODE_VOLUME_DOWN = 25,
};

#ifdef __cplusplus
}
#endif
