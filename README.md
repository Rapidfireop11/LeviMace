# LeviMace

Automated mace combat for **Minecraft Bedrock on Android**, packaged as a native
mod for **LeviLauncher**.

This is a port of the Java/Fabric mod *auto-elytra-mace (by Velox)* to
LeviLauncher's native mod format: the original `.jar` only runs under Fabric on
Java Edition (Pojav/Mojo), which is a different game, a different protocol and a
different mod loader. On Android there is no JVM modding path at all —
LeviLauncher loads `.so` libraries through Preloader — so the behaviour was
re-implemented from scratch in C++20 against the Bedrock engine, using the
techniques from native Bedrock mods that already ship for this launcher.

**What it does:** when a player comes into range, it towers up with fireworks,
noses over, dives, and smashes with the mace at the right fall distance, then
recovers (water bucket / slow falling) and does it again. Aim, timing and
mistakes are humanised. It is client-side: it sends normal player input, so it
works on servers exactly like playing normally does.

---

## Install (phone)

1. Build the `.levipack` (below) or download it from a release.
2. Open LeviLauncher → **Launch** → **Manage** → **Mods** → **Add Mod**, and pick
   `levimace-<version>-arm64-v8a.levipack`.
   You can also just tap the file in a file manager and choose LeviLauncher.
3. Enable the mod, then everything is configured in **Mods → LeviMace**.
4. Launch Minecraft. In game, **volume-up** toggles the bot, and the HUD shows
   what it is doing.

Requires an arm64 phone, Android 9+, and the Minecraft Bedrock versions listed in
`packaging/manifest.json.in` (1.26.60 — see
[docs/COMPATIBILITY.md](docs/COMPATIBILITY.md) for how the version gate works).

### Where the files live

| Path (inside the launcher's data dir) | What |
| --- | --- |
| `<instance>/mods/levimace/manifest.json` | mod metadata |
| `<instance>/mods/levimace/libLeviMace.so` | the native mod |
| `<instance>/mods/levimace/config/config.json` | your settings |
| `<instance>/mods/levimace/config/config.schema.json` | drives the settings UI in LeviLauncher |
| `<instance>/mods/levimace/data/levimace.log` | log, for bug reports |

---

## Build

### With the Android NDK (recommended)

```bash
export ANDROID_NDK_HOME=$HOME/Android/Sdk/ndk/28.2.13676358
./scripts/build.sh                 # builds + packages the .levipack
./scripts/build.sh --host-test     # ...and runs the logic tests first
```

Output: `build-arm64-v8a/levimace-1.0.0-arm64-v8a.levipack`.

### Without Android Studio (single toolchain)

```bash
pip install ziglang
./scripts/build-zig.sh             # -> build-zig/libLeviMace.so
./scripts/package.sh build-zig/libLeviMace.so
```

### Tests

```bash
cmake -S . -B build-host && cmake --build build-host --target levimace_selftest
./build-host/levimace_selftest     # 183 checks over damage, aim, timing, config
```

CI runs the tests and the Android build on every push.

The build fails if the library exports anything other than
`PLGetModRegistration`, if it is not 16 KiB-page aligned, or if it asks for an
executable stack — the three things that make a launcher refuse or crash on a
mod.

---

## How it works

```
                 ┌──────────────────────────── game thread ───────────────────────────┐
 Android input ──► LocalPlayer::applyTurnDelta ──► (AimController adds its correction)
                 │                                                                    │
                 │   GameMode::attack ───────────► (we learn the client-side GameMode) │
                 │   Actor::normalTick ──────────► Bot state machine ──► Scheduler     │
                 └────────────────────────────────────────────────────────────────────┘
```

Three hooks, no more:

| Hook | Why |
| --- | --- |
| `LocalPlayer::applyTurnDelta` | the only place where a rotation reaches both the camera *and* the movement we send to the server |
| `GameMode::attack` | gives us the client-side `GameMode*` and tells us when a swing landed |
| `Actor::normalTick` | per-tick heartbeat for the state machine |

Everything else — positions, hitboxes, names, inventory — is read directly out of
the actor through verified component offsets, which cannot re-enter the engine.

The state machine is the original mod's cycle, with Bedrock's extra techniques:

```
IDLE ─► BOOSTING ─► ALIGNING ─► DIVING ─► SMASHING ─► RECOVERING ─┐
  ▲                                        │                       │
  └────────────────────────────────────────┴───────────────────────┘
                (wind burst chaining keeps it airborne)
```

Read [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the detail and
[docs/PORTING.md](docs/PORTING.md) for the exact mapping from the Java mod's
classes to this codebase.

---

## Honest limitations

These are the parts a native Android port cannot do as cleanly as the Fabric
original, and the mod says so at runtime instead of pretending:

1. **Movement and jump injection is best-effort.** There is no public
   "press jump" API in Preloader, so the bot writes the engine's own
   `MoveInputComponent`. That component is located through a verified pointer
   chain and every page is probed before it is written, but the field offsets are
   version-dependent: if the chain does not verify, the HUD shows
   *"movement unavailable"* and the bot stays on the ground rather than crashing.
   Aim and attack keep working.
2. **There is no ESP / player highlight.** The Java mod drew boxes around
   players. Drawing world-space geometry needs a render hook that is not part of
   the documented SDK; faking it through the HUD overlay would show boxes in
   screen space, which is worse than nothing. Not included.
3. **No arm-swing animation** on synthetic attacks, matching the other native
   Bedrock mods.
4. **No hotbar switching.** There is no verified field for the selected hotbar
   slot, so the mace must be in the slot you have selected. The mod checks for a
   mace and refuses to swing without one; it will not fake a swap through an
   unverified write into the inventory container.
5. **Version-gated.** Only 1.26.60.04 ships a measured profile. Other builds are
   fingerprinted, logged and remembered, but if the byte patterns fail to resolve
   the mod stays inactive and says why. Guessing offsets on an unknown build
   corrupts memory.
6. **Anti-cheat.** Everything here is normal player input, but "perfect aim at a
   fixed cadence" is a behavioural signature. Humanisation reduces it; nothing
   removes it. Use it where you are allowed to.

---

## Layout

```
src/
  main.cpp                 PL_REGISTER_MOD - the only exported symbol
  LeviMaceMod.{hpp,cpp}    load / enable / disable / unload
  config/Config.{hpp,cpp}  settings, JSON persistence, settings schema
  common/                  log, RNG, clock, tick-queue
  combat/
    MaceMath               Bedrock mace damage and smash rules
    TargetTracker          who to fight
    LegitSimulator         aim smoothing, wobble, reaction time, misses
    AimController          rotation -> applyTurnDelta correction
  game/
    Game                   anchors, the three hooks, IGameAccess
    Offsets.hpp            every field offset, with its evidence
    Signatures.hpp         byte patterns + per-build rva fingerprints
    SignatureScanner       unique-match pattern search
    Memory                 tagged pointers, /proc/self/maps validation
    InputBridge            movement/jump injection and its capability probe
  bot/Bot.{hpp,cpp}        the state machine
  ui/Hud, ui/Menu          overlay + Mod Menu modules
  selftest/                host tests
packaging/                 manifest template, icon, default config
scripts/                   build.sh, build-zig.sh, package.sh
third_party/               fmt (for preloader's headers), nlohmann/json
```

## Credits and licences

* Ported from **auto-elytra-mace** by *Velox* (MIT), whose behaviour and
  humanisation rules this follows.
* Built against **LeviLauncher** / **Preloader** by LiteLDev.
* Field offsets were cross-checked against the open **BedrockTools** SDK (MIT,
  RadiantByte) and the offset table of the native **CombatAssist** mod; both
  references are vendored under `tools/reference/` and diffed by
  `tools/check-offsets.py` on every build. The seven byte patterns match
  CombatAssist's generated signature table byte for byte.
* `third_party/fmt` — MIT. `third_party/nlohmann` — MIT.

This project is MIT licensed; see [LICENSE](LICENSE).
