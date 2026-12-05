#!/usr/bin/env bash
# ─────────────────────────────────────────────────────────────────────────────
# build.sh — build LeviMace for Android (arm64-v8a) and package the .levipack
#
# Requires the Android NDK (r26+; r28c is what LeviLauncher mods are built with)
# and CMake.  Point ANDROID_NDK_HOME (or ANDROID_HOME) at the SDK/NDK:
#
#     export ANDROID_NDK_HOME=$HOME/Android/Sdk/ndk/28.2.13676358
#     ./scripts/build.sh                 # build + package
#     ./scripts/build.sh --host-test     # also run the self-test first
#
# Outputs:
#     build-arm64-v8a/levimace-<version>-arm64-v8a.levipack
#     build-arm64-v8a/libLeviMace.so
#
# The script enforces the three properties preloader needs, and fails the build
# if any of them regress:
#     1. exactly one exported symbol: PLGetModRegistration
#     2. no executable-stack / text-relocation surprise (16 KiB page alignment,
#        which Android 15+ requires for all native libraries)
#     3. the library is stripped before packaging
# ─────────────────────────────────────────────────────────────────────────────
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

ABI="${ABI:-arm64-v8a}"
API="${API:-28}"
BUILD_DIR="build-${ABI}"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
die() { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }

resolve_ndk() {
  for candidate in "${ANDROID_NDK_HOME:-}" "${ANDROID_NDK_ROOT:-}" \
                   "${ANDROID_HOME:-}/ndk/28.2.13676358" "${ANDROID_SDK_ROOT:-}/ndk/28.2.13676358"; do
    if [[ -n "${candidate}" && -f "${candidate}/build/cmake/android.toolchain.cmake" ]]; then
      printf '%s\n' "${candidate}"
      return 0
    fi
  done
  # Newest installed NDK, if any.
  for sdk in "${ANDROID_HOME:-}" "${ANDROID_SDK_ROOT:-}"; do
    if [[ -d "${sdk}/ndk" ]]; then
      local newest
      newest="$(ls -1 "${sdk}/ndk" | sort -V | tail -1)"
      if [[ -n "${newest}" && -f "${sdk}/ndk/${newest}/build/cmake/android.toolchain.cmake" ]]; then
        printf '%s\n' "${sdk}/ndk/${newest}"
        return 0
      fi
    fi
  done
  return 1
}

NDK="$(resolve_ndk || true)"
COMMON_CMAKE_ARGS=(
  -DCMAKE_BUILD_TYPE=Release
  -DMOD_VERSION="${MOD_VERSION:-1.0.0}"
)

if [[ "${1:-}" == "--host-test" ]]; then
  log "host self-test"
  cmake -S . -B build-host -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build build-host --target levimace_selftest -j"$(nproc)"
  ./build-host/levimace_selftest
fi

[[ -n "${NDK}" ]] || die "Android NDK not found. Set ANDROID_NDK_HOME (or ANDROID_HOME with an ndk/ folder)."
log "using NDK ${NDK}"

log "configure (${ABI}, android-${API})"
cmake -S . -B "${BUILD_DIR}" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="${NDK}/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI="${ABI}" \
  -DANDROID_PLATFORM="android-${API}" \
  -DANDROID_STL=c++_shared \
  "${COMMON_CMAKE_ARGS[@]}"

log "build"
cmake --build "${BUILD_DIR}" --target levi_package -j"$(nproc)"

SO="${BUILD_DIR}/libLeviMace.so"
[[ -f "${SO}" ]] || die "expected ${SO}"

# ── factory self-checks ────────────────────────────────────────────────────
readelf_bin="$(command -v llvm-readelf || command -v readelf || true)"
[[ -n "${readelf_bin}" ]] || die "readelf (or llvm-readelf) is required for the export check"

log "check: exported symbols"
EXPORTS="$("${readelf_bin}" --dyn-syms -W "${SO}" | awk '$7 != "UND" && $4 == "FUNC" && $5 == "GLOBAL" {print $8}' | sort -u | tr '\n' ' ')"
EXPECTED="PLGetModRegistration "
if [[ "${EXPORTS}" != "${EXPECTED}" ]]; then
  die "exports must be exactly [${EXPECTED}], got [${EXPORTS}]"
fi


# ── undefined-symbol check ─────────────────────────────────────────────────
# The link deliberately leaves the preloader API unresolved (the launcher
# supplies it at runtime), and -Wl,--unresolved-symbols=ignore-all would also
# hide a *missing definition of our own code* as a lazy-binding failure that
# only shows up as a crash on the phone.  So: fail if any undefined symbol
# belongs to this mod's own namespace.
if command -v readelf >/dev/null 2>&1; then
  missing="$(readelf --dyn-syms -W "${SO}" \
    | awk '$7 == "UND" {print $8}' \
    | c++filt | grep -E '^levimace::' || true)"
  if [[ -n "$missing" ]]; then
    printf '%s\n' "$missing" >&2
    die "the mod imports its own symbols - a definition is missing (see list above)"
  fi
  log "undefined-symbol check passed"
fi

log "check: 16 KiB page alignment"
ALIGN="$("${readelf_bin}" -lW "${SO}" | awk '/LOAD/{print $NF}' | sort -u | tr '\n' ' ')"
if [[ "${ALIGN}" != *"0x4000"* ]]; then
  die "native library must be aligned to 16 KiB (got: ${ALIGN})"
fi

log "check: no executable stack"
if "${readelf_bin}" -lW "${SO}" | grep -q 'GNU_STACK.*RWE'; then
  die "library requests an executable stack"
fi

log "check: imports vs the preloader SDK"
python3 "${ROOT}/tools/check-symbols.py" "${SO}" "${NDK_PRELOADER_INCLUDE:-${LEVI_PRELOADER_DIR:-build-arm64-v8a/_deps/preloader_android-src}/include}"

log "check: library size"
SIZE="$(stat -c%s "${SO}")"
if (( SIZE > 3_000_000 )); then
  die "libLeviMace.so is ${SIZE} bytes - it is not stripped (check the link flags)"
fi

PACK="$(ls -1 "${BUILD_DIR}"/*.levipack | head -1)"
[[ -f "${PACK}" ]] || die "the .levipack was not produced"

log "ok"
printf '   levipack : %s (%s bytes)\n' "${PACK}" "$(stat -c%s "${PACK}")"
printf '   library  : %s (%s bytes)\n' "${SO}" "$(stat -c%s "${SO}")"
printf '   sha256   : %s\n' "$(sha256sum "${SO}" | cut -d' ' -f1)"
