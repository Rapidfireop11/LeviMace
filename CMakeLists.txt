# ─────────────────────────────────────────────────────────────────────────────
# LeviMace — native mod for LeviLauncher (Android, Minecraft Bedrock)
#
# Two ways to build:
#
#   1. Android NDK + CMake (what CI and a normal desktop use):
#        cmake -B build-arm64 -G Ninja \
#              -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
#              -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28
#        cmake --build build-arm64 --target levi_package
#
#   2. The host self-test (no NDK needed):
#        cmake -B build-host && cmake --build build-host --target levimace_selftest
#        ./build-host/levimace_selftest
#
# The preloader SDK is taken from LEVI_PRELOADER_DIR when set (point it at a
# checkout of LiteLDev/preloader-android), otherwise from FetchContent.
# ─────────────────────────────────────────────────────────────────────────────

cmake_minimum_required(VERSION 3.22)

project(levimace LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ── mod metadata (also rendered into manifest.json) ─────────────────────────
set(MOD_ID "levimace" CACHE STRING "Package directory name inside the .levipack")
set(MOD_NAME "LeviMace" CACHE STRING "Display name in LeviLauncher")
set(MOD_AUTHOR "LeviMace" CACHE STRING "Author shown in LeviLauncher")
set(MOD_VERSION "1.0.0" CACHE STRING "Mod version")
set(MOD_LIBRARY_NAME "LeviMace" CACHE STRING "Native library name (lib<name>.so)")
set(LEVI_PRELOADER_TAG "0.2.3" CACHE STRING "Preloader release the mod is built against")

set(MOD_MINECRAFT_VERSIONS
    "[\"1.26.*\"]"
    CACHE STRING "Raw JSON array for manifest.json minecraft_versions")

# ── dependencies ───────────────────────────────────────────────────────────
include(FetchContent)

if(DEFINED LEVI_PRELOADER_DIR AND EXISTS "${LEVI_PRELOADER_DIR}/include/pl/Mod.hpp")
    set(LEVI_PRELOADER_INCLUDE_DIR "${LEVI_PRELOADER_DIR}/include")
    message(STATUS "LeviMace: using preloader SDK from ${LEVI_PRELOADER_DIR}")
else()
    # Pin a RELEASE tag, never a branch: the Mod Menu API (ConfigType::Text,
    # submitHudEditorElements, ...) differs between tags, and an unreleased HEAD
    # does not build against the SDK the launcher ships.
    FetchContent_Declare(
        preloader_android
        GIT_REPOSITORY https://github.com/LiteLDev/preloader-android.git
        GIT_TAG ${LEVI_PRELOADER_TAG}
    )
    FetchContent_MakeAvailable(preloader_android)
    set(LEVI_PRELOADER_INCLUDE_DIR "${preloader_android_SOURCE_DIR}/include")
    message(STATUS "LeviMace: using preloader SDK from FetchContent")
endif()

# fmt is vendored because preloader's headers include <fmt/format.h>.
add_library(levimace_fmt INTERFACE)
target_include_directories(levimace_fmt INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/fmt/include")
add_library(levimace_json INTERFACE)
target_include_directories(levimace_json INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nlohmann")

# ── sources shared by the mod and the self-test ────────────────────────────
set(LEVIMACE_CORE_SOURCES
    src/common/Log.cpp
    src/common/Util.cpp
    src/common/Scheduler.cpp
    src/config/Config.cpp
    src/combat/MaceMath.cpp
    src/combat/LegitSimulator.cpp
    src/combat/AimController.cpp
    src/combat/TargetTracker.cpp
    src/game/SignatureScanner.cpp
    src/game/SigReport.cpp
    src/game/Memory.cpp
    src/game/Vec.cpp
)

set(LEVIMACE_MOD_SOURCES
    ${LEVIMACE_CORE_SOURCES}
    src/bot/Bot.cpp
    src/game/Game.cpp
    src/game/Hotbar.cpp
    src/game/InputBridge.cpp
    src/render/Highlight.cpp
    src/ui/Hud.cpp
    src/ui/Menu.cpp
    src/LeviMaceMod.cpp
    src/main.cpp
)

# ── host build (self-test) ─────────────────────────────────────────────────
if(NOT ANDROID)
    add_executable(levimace_selftest
        ${LEVIMACE_CORE_SOURCES}
        src/selftest/SelfTest.cpp
    )
    target_include_directories(levimace_selftest PRIVATE src third_party/nlohmann)
    target_compile_options(levimace_selftest PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(levimace_selftest PRIVATE levimace_json dl)

    message(STATUS "LeviMace: host build enabled, target levimace_selftest")
    return()
endif()

# ── Android build ──────────────────────────────────────────────────────────
if(NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(WARNING "LeviMace targets arm64-v8a; building for ${CMAKE_ANDROID_ARCH_ABI} is untested")
endif()

add_library(${MOD_LIBRARY_NAME} SHARED ${LEVIMACE_MOD_SOURCES})

target_include_directories(${MOD_LIBRARY_NAME} PRIVATE
    src
    "${LEVI_PRELOADER_INCLUDE_DIR}"
    third_party/nlohmann
)

target_compile_options(${MOD_LIBRARY_NAME} PRIVATE
    -fvisibility=hidden
    -fvisibility-inlines-hidden
    -Wall -Wextra -Wno-unused-parameter
)

target_link_options(${MOD_LIBRARY_NAME} PRIVATE
    "-Wl,-z,max-page-size=16384"
    "-Wl,--gc-sections"
)

find_library(log-lib log REQUIRED)
find_library(android-lib android REQUIRED)
find_library(dl-lib dl REQUIRED)

target_link_libraries(${MOD_LIBRARY_NAME} PRIVATE
    ${log-lib}
    ${android-lib}
    ${dl-lib}
    levimace_fmt
    levimace_json
)

# Preloader symbols are resolved at runtime: the launcher loads libpreloader.so
# first and it exports everything the SDK declares.  Leaving them unresolved at
# link time is what every shipping LeviLauncher mod does.
target_link_options(${MOD_LIBRARY_NAME} PRIVATE "-Wl,--unresolved-symbols=ignore-all")

if(NOT CMAKE_STRIP)
    message(FATAL_ERROR "CMAKE_STRIP is required to strip the packaged library.")
endif()

add_custom_command(TARGET ${MOD_LIBRARY_NAME} POST_BUILD
    COMMAND "${CMAKE_STRIP}" --strip-unneeded "$<TARGET_FILE:${MOD_LIBRARY_NAME}>"
    COMMENT "Stripping $<TARGET_FILE_NAME:${MOD_LIBRARY_NAME}>"
)

# ── manifest + package ─────────────────────────────────────────────────────
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/packaging/manifest.json.in"
    "${CMAKE_CURRENT_BINARY_DIR}/manifest.json"
    @ONLY
)

# The .levipack holds its files at the ROOT of the archive (manifest.json,
# libX.so, icon.png, config/); LeviLauncher derives the mod's folder name from
# manifest.id.  This matches the layout of the native mods that ship for it.
set(LEVI_PACKAGE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/package")
set(LEVI_PACKAGE_MOD_DIR "${LEVI_PACKAGE_ROOT}")
set(LEVI_PACKAGE_FILE
    "${CMAKE_CURRENT_BINARY_DIR}/${MOD_ID}-${MOD_VERSION}-${CMAKE_ANDROID_ARCH_ABI}.levipack")

add_custom_target(levi_package
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${LEVI_PACKAGE_ROOT}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${LEVI_PACKAGE_MOD_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy "$<TARGET_FILE:${MOD_LIBRARY_NAME}>"
            "${LEVI_PACKAGE_MOD_DIR}/lib${MOD_LIBRARY_NAME}.so"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_BINARY_DIR}/manifest.json"
            "${LEVI_PACKAGE_MOD_DIR}/manifest.json"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/packaging/icon.png"
            "${LEVI_PACKAGE_MOD_DIR}/icon.png"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${LEVI_PACKAGE_MOD_DIR}/config"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/packaging/defaults"
            "${LEVI_PACKAGE_MOD_DIR}/config"
    COMMAND "${CMAKE_COMMAND}" -E chdir "${LEVI_PACKAGE_ROOT}" "${CMAKE_COMMAND}" -E tar cf
            "${LEVI_PACKAGE_FILE}" --format=zip manifest.json "lib${MOD_LIBRARY_NAME}.so" icon.png config
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    DEPENDS ${MOD_LIBRARY_NAME}
    COMMENT "Packaging ${MOD_ID} ${MOD_VERSION} as a .levipack"
    VERBATIM
)
