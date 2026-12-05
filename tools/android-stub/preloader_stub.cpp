// ---------------------------------------------------------------------------
// libpreloader.so — import-only stand-in
// ---------------------------------------------------------------------------
// The launcher's libpreloader.so carries the SDK implementation.  It is NOT
// available on a build machine, so this fills the two roles a build needs:
//
//   1. a *link* target, so the mod records
//          DT_NEEDED libpreloader.so
//      exactly like every shipping LeviLauncher mod does;
//   2. a *symbol source* for `nm`, so a missing/misspelled SDK entry fails the
//      build instead of the phone.
//
// Nothing here is ever packaged or executed on a device.  Each function is a
// nullary stub: it exists for its name only.  Signatures are irrelevant because
// the real declarations live in pl/*.hpp; only the mangled names matter, and
// `extern "C"` is deliberately NOT used so C++ declarations keep their C++
// linkage and the mod binds to the same symbol the SDK declares.
//
// Keep this file in sync with the SDK by re-running:
//     tools/gen-preloader-stub.sh
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

// The stubs below intentionally take no arguments: the linker resolves by
// mangled name, and C++ overloading means the name encodes the real parameter
// types.  So the declarations have to match.  Rather than duplicate 36
// signatures by hand, we take the declarations from the SDK itself when it is
// available, and fall back to the plain C-ABI entry point.

#if __has_include(<pl/Mod.hpp>)
#define PL_STUB_HAS_SDK 1
#include <pl/Config.hpp>
#endif

// The only symbol the launcher resolves itself; implementing it here lets a
// sanity link succeed without the SDK present.
extern "C" __attribute__((visibility("default"), weak)) void *
PLGetModRegistrationForStub() {
  return nullptr;
}
