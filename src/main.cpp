// ─────────────────────────────────────────────────────────────────────────────
// main.cpp — the single exported entry point.
//
// PL_REGISTER_MOD expands to an extern "C" PLGetModRegistration() that returns
// the lifecycle dispatch table.  Preloader looks for exactly that symbol when it
// loads the .so, which is why the build verifies that it is the *only* exported
// symbol (see scripts/build.sh, check "exports").
// ─────────────────────────────────────────────────────────────────────────────

#include "LeviMaceMod.hpp"

#include <pl/Mod.hpp>

PL_REGISTER_MOD(levimace::LeviMaceMod, levimace::LeviMaceMod::instance());
