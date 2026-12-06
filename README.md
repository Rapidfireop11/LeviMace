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

It also **highlights nearby players in world space** (boxes drawn inside the
engine's own render pass, so they occlude behind terrain) and **selects the mace
slot by itself** using the same hotbar packet the game sends when you tap the
hotbar. Both are documented in
[docs/CONFIGURATION.md](docs/CONFIGURATION.md).

---

## Install (phone)

1. Build the `.levipack` (below) or download it from a release.
2. Open LeviLauncher → **Launch** → **Manage** → **Mods** → **Add Mod**, and pick
   `levimace-<version>-arm64-v8a.levipack`.
   You can also just tap the file in a file manager and choose LeviLauncher.
3. Enable the mod, then everything is configured in **Mods → LeviMace**.
4. Launch Minecraft. In game, **volume-up** toggles the bot, and the HUD shows
   what it is doing.

Requires an arm64 phone, Android 9+, and Minecraft Bedrock 1.26.x. A measured
profile ships for 1.26.60.04; on any other build the mod bytescans the library at
load and either learns the build or refuses with a report you can share — see
[docs/COMPATIBILITY.md](docs/COMPATIBILITY.md).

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
./scripts/stage-mod.sh             # -> mods/levimace/ (the unpacked form)
```

`scripts/stage-mod.sh` produces the folder that goes **inside** LeviLauncher's
`mods/` directory — `mods/levimace/{manifest.json,libLeviMace.so,icon.png,config/}`
— by unpacking the archive you just built, so the two can never disagree.

### Tests

```bash
cmake -S . -B build-host && cmake --build build-host --target levimace_selftest
./build-host/levimace_selftest     # 429 checks over damage, aim, timing, config,
                                   # anchors, highlight geometry and the hotbar layout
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

## Player highlight (ESP) and automatic slot switching

Both are implemented in world/engine terms rather than faked in screen space.

### Player highlight

`src/render/Highlight.cpp` hooks `LevelRenderer::renderLevel` — the engine's own
per-frame world render pass — and draws through the **same Tessellator** the
level uses. Geometry is emitted camera-relative (world position minus
`LevelRendererPlayer::mCamPos`), batched as lines, and submitted with the
engine's `selection_box` material, which is the material vanilla uses for block
outlines. The boxes therefore depth-test against terrain exactly like a vanilla
outline, and the shader colour is saved and restored around the draw so nothing
leaks into the rest of the frame.

The box itself is the actor's authoritative AABB (the engine's
`AABBShapeComponent`, the same source used for targeting), not a guessed capsule,
so it matches the real hitbox. The current target is drawn in a distinct colour.

Settings: `highlightPlayers`, `highlightRange`, `highlightTargetOnly`,
`highlightTargetColor`, `highlightOtherColor`, `highlightThickness`.

### Automatic slot switching

The selected hotbar slot is **server-authoritative** state in Bedrock: the client
states it, the server applies it and echoes it back. That is why a client-side
field poke is the wrong approach — it desynchronises and gets rolled back mid
smash. `src/game/Hotbar.cpp` sends the engine's own `PlayerHotbarPacket`
(id `0x30`: VarInt slot, window id `0` = inventory, select flag), allocated by
the game's own `MinecraftPackets::createPacket` and handed to the game's own
`LoopbackPacketSender::sendToServer`. This is byte-for-byte what the client sends
when the player taps the hotbar, so it works identically in single-player (the
loopback is the server) and on any server, with no per-server setup and no
commands.

Before sending, the target slot is checked against the hotbar range, the payload
is written and read back, and a slot that is already selected is not re-sent, so
a per-tick caller cannot become a packet flood. Inventory lookups resolve the
item through the real refcounted-counter indirection
(`ItemStack+0x8 -> counter -> Item*`), so "is there a mace" is answered from the
item's own description id rather than a name guess.

Settings: `autoSelectSlot` (default on). Turning it off hands the selection back
to you; the mod then verifies the mace is actually in hand before swinging.

## Remaining constraints

1. **Movement and jump injection is best-effort.** There is no public
   "press jump" API in Preloader, so the bot writes the engine's own
   `MoveInputComponent`. That component is located through a verified pointer
   chain and every page is probed before it is written, but the field offsets are
   version-dependent: if the chain does not verify, the HUD shows
   *"movement unavailable"* and the bot stays on the ground rather than crashing.
   Aim and attack keep working.
2. **No arm-swing animation** on synthetic attacks, matching the other native
   Bedrock mods.
3. **Version-gated.** Only 1.26.60.04 ships a measured profile (17 anchors, all
   with fixed-byte patterns and measured rvas). On any other 1.26.x build the
   mod bytescans the library at load: anchors that match uniquely are real
   evidence and the build is remembered, and anything that does not match is
   written to `data/build-report.txt` with a local byte window so a pattern can
   be re-cut for that build. A build whose *core* anchors do not resolve stays
   inactive and says why. Guessing offsets on an unknown build corrupts memory.
4. **Anti-cheat.** Everything here is normal player input and ordinary client
   rendering, but "perfect aim at a fixed cadence" is a behavioural signature.
   Humanisation reduces it; nothing removes it. Use it where you are allowed to.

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
    Game                   anchors, the hooks, IGameAccess
    Hotbar                 PlayerHotbarPacket: server-authoritative slot selection
    Offsets.hpp            every field offset, with its evidence
    Signatures.hpp         byte patterns + per-build rva fingerprints
    SignatureScanner       unique-match pattern search
    Memory                 tagged pointers, /proc/self/maps validation
    InputBridge            movement/jump injection and its capability probe
  render/Highlight         world-space player boxes through the engine's Tessellator
  bot/Bot.{hpp,cpp}        the state machine
  ui/Hud, ui/Menu          overlay + Mod Menu modules
  selftest/                host tests
packaging/                 manifest template, icon, default config
scripts/                   build.sh, build-zig.sh, package.sh, stage-mod.sh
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
