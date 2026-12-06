#!/usr/bin/env bash
# ─────────────────────────────────────────────────────────────────────────────
# build-zig.sh — build LeviMace with a self-contained zig toolchain.
#
# This is the "no Android Studio" path: zig ships clang, lld and the Android
# sysroot stubs, and it is ~60 MB from pip.  It produces the same artifact as
# scripts/build.sh, without CMake.
#
#     pip install ziglang
#     ./scripts/build-zig.sh
#
# What it needs from the environment:
#   ZIG          path to the zig binary (auto-detected from the pip package)
#   PRELOADER    a checkout of LiteLDev/preloader-android (auto-fetched)
#
# Why the flags look unusual: zig's Android target needs the x86_64-linux-gnu
# variant, so the build links against it with a stub exporting exactly the
# libpreloader.so symbols the SDK declares (tools/android-stub/preloader_stub.cpp).
# The stub is compile-and-link-time only; the packaged manifest never references
# it.
# ─────────────────────────────────────────────────────────────────────────────
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

OUT="${OUT:-build-zig}"
OBJ="${OUT}/obj"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
die() { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }

if [[ -z "${ZIG:-}" ]]; then
  ZIG="$(python3 - <<'PY' 2>/dev/null || true
import os, ziglang
print(os.path.join(os.path.dirname(ziglang.__file__), "zig"))
PY
)"
fi
[[ -n "${ZIG}" && -x "${ZIG}" ]] || die "zig not found; run: pip install ziglang"

# Preloader release the mod is built against.  This must be a RELEASE tag: the
# SDK's Mod Menu API (ConfigType::Text, submitHudEditorElements, ...) only exists
# on newer tags, and the enum's values are ABI - a mod built against a different
# release than the one the launcher ships will misbehave in the menu instead of
# failing loudly.
PRELOADER_TAG="${PRELOADER_TAG:-0.2.3}"

if [[ -z "${PRELOADER:-}" ]]; then
  PRELOADER="${OUT}/preloader-android"
  if [[ ! -f "${PRELOADER}/include/pl/Mod.hpp" ]]; then
    log "fetching the preloader SDK"
    git clone --depth 1 --branch "${PRELOADER_TAG:-0.2.3}" \
      https://github.com/LiteLDev/preloader-android.git "${PRELOADER}"
  fi
fi

mkdir -p "${OBJ}"

FLAGS=(
  c++
  -target aarch64-linux-gnu
  -std=c++20
  -O2
  -fPIC
  -D__ANDROID__
  -DFMT_HEADER_ONLY
  -fvisibility=hidden
  -fvisibility-inlines-hidden
  -Wall -Wextra -Wno-unused-parameter
  -Isrc
  -Ithird_party/fmt/include
  -Ithird_party
  -Ithird_party/nlohmann
  -Itools/android-stub/include
  -I"${PRELOADER}/include"
)

SOURCES=(
  src/common/Log.cpp src/common/Util.cpp src/common/Scheduler.cpp
  src/config/Config.cpp
  src/combat/MaceMath.cpp src/combat/LegitSimulator.cpp
  src/combat/AimController.cpp src/combat/TargetTracker.cpp
  src/game/SignatureScanner.cpp src/game/SigReport.cpp src/game/Memory.cpp src/game/Vec.cpp
  src/bot/Bot.cpp src/game/Game.cpp src/game/Hotbar.cpp src/game/InputBridge.cpp
  src/render/Highlight.cpp
  src/ui/Hud.cpp src/ui/Menu.cpp
  src/LeviMaceMod.cpp src/main.cpp
)

log "compiling ${#SOURCES[@]} translation units"
for source in "${SOURCES[@]}"; do
  object="${OBJ}/$(basename "${source%.cpp}").o"
  "${ZIG}" "${FLAGS[@]}" -c "${source}" -o "${object}"
done

log "linking libLeviMace.so"
# --strip-all is essential: without it the archive's debug info makes a 17 MB
# library, which the launcher has to unpack on every start.  With it the same
# library is ~1.3 MB, in line with the other native mods.
"${ZIG}" c++ -target aarch64-linux-gnu -shared \
  -Wl,--strip-all \
  -Wl,-z,max-page-size=16384 \
  -Wl,--gc-sections \
  -o "${OUT}/libLeviMace.so" "${OBJ}"/*.o

LIB="${OUT}/libLeviMace.so"

if command -v readelf >/dev/null 2>&1; then
  exports="$(readelf --dyn-syms -W "${LIB}" \
    | awk '$7 != "UND" && $4 == "FUNC" && $5 == "GLOBAL" {print $8}' | sort -u | tr '\n' ' ')"
  if [[ "${exports}" != "PLGetModRegistration " ]]; then
    die "exports must be exactly PLGetModRegistration, got [${exports}]"
  fi
  log "export check passed"

# ── undefined-symbol check ─────────────────────────────────────────────────
# The link deliberately leaves the preloader API unresolved (the launcher
# supplies it at runtime), and -Wl,--unresolved-symbols=ignore-all would also
# hide a *missing definition of our own code* as a lazy-binding failure that
# only shows up as a crash on the phone.  So: fail if any undefined symbol
# belongs to this mod's own namespace.
if command -v readelf >/dev/null 2>&1; then
  missing="$(readelf --dyn-syms -W "${LIB}" \
    | awk '$7 == "UND" {print $8}' \
    | c++filt | grep -E '^levimace::' || true)"
  if [[ -n "$missing" ]]; then
    printf '%s\n' "$missing" >&2
    die "the mod imports its own symbols - a definition is missing (see list above)"
  fi
  log "undefined-symbol check passed"
fi

# ── SDK contract check ─────────────────────────────────────────────────────
# Everything the mod imports that is not platform-provided must be declared by
# the preloader release we build against; otherwise the launcher's dlopen fails
# on the phone with "cannot locate symbol".
log "check: imports vs preloader ${PRELOADER_TAG}"
python3 "${ROOT}/tools/check-symbols.py" "${LIB}" "${PRELOADER}/include"
fi

log "done: ${OUT}/libLeviMace.so ($(stat -c%s "${OUT}/libLeviMace.so") bytes)"
