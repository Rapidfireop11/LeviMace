# Architecture

This document explains how the mod is put together and, more importantly, *why*
each decision was made. The "why" sections exist because almost every one of
them is the fix for a crash or a silent no-op that native Bedrock mods hit on
this platform.

---

## 1. Layers

```
┌──────────────────────────────────────────────────────────────────────────┐
│ ui/Menu            Mod Menu modules  ── writes Config, saves to disk      │
│ ui/Hud             overlay + toggle button                               │
├──────────────────────────────────────────────────────────────────────────┤
│ bot/Bot            state machine, techniques, recovery                   │
│   combat/TargetTracker   who to fight                                    │
│   combat/AimController   how to point at them                            │
│   combat/LegitSimulator  how to make it look human                       │
│   combat/MaceMath        how much damage that will do                    │
├──────────────────────────────────────────────────────────────────────────┤
│ game/Game          anchors, hooks, IGameAccess                            │
│ game/InputBridge   movement / jump injection (+ capability probe)         │
│ game/Memory        pointer validation, /proc/self/maps, tagging           │
├──────────────────────────────────────────────────────────────────────────┤
│ common/            logging, RNG, clock, the tick-queue                    │
└──────────────────────────────────────────────────────────────────────────┘
```

Dependencies only point downwards. `combat/` and `common/` have no engine
dependency at all, which is why the self-test binary can link them on a desktop
and cover the parts most likely to be wrong.

---

## 2. Threading model

The engine has (at least) two threads that matter: the **game thread**, which
ticks actors, and the **UI thread**, which delivers touch and key events.

| Work | Thread | Rule |
| --- | --- | --- |
| Bot state machine, aim correction, engine calls | game thread | everything here may touch the engine |
| HUD touch callback, Mod Menu callbacks | UI thread | may only set flags / parse config |
| `submitDrawCommands` | game thread only | cross-thread submission corrupts the overlay's internal buffers |
| `Scheduler` | both (mutex) | actions always run on the game thread |

This is enforced by design: `Hud::markDirty()` is the only thing the UI thread
calls; `Hud::onGameTick()` does the actual submission from `normalTick`.

---

## 3. The three hooks, and why not more

### 3.1 `LocalPlayer::applyTurnDelta(player, Vec2* delta)`

The engine calls this with the view input for the frame; `delta` is
`{pitch, yaw}` in degrees and is applied to the player. Two properties make it
the right hook:

* the camera and the rotation the client sends to the server come from the same
  value, so there is no "aim here but report that" desync to be caught;
* it runs on the game thread with a valid player pointer.

Sign convention (pinned by the self-test): the **rotation component** uses
*positive pitch = looking down*, while a **positive delta pitch moves the view
up*. `AimController` therefore contributes `delta.x -= pitchCorrection`.

The delta is a *rate*, not a target. The controller recomputes the remaining
error every frame and contributes a bounded part of it, which is also what makes
the motion smooth instead of snappy.

### 3.2 `GameMode::attack(gameMode, actor, a2, hitPos)`

Called both by the client and by the server side of the process, on their own
threads. We use it for two things:

* learn the **client-side** `GameMode*` (the first one we see whose
  `GameMode+0x8` equals our local player);
* learn when a swing landed, to track combos.

`a2` must be `1` when calling it synthetically; `0` does not resolve on the
server.

### 3.3 `Actor::normalTick(actor)`

Called for every actor every tick. The detector is one pointer compare
(`actor == localPlayer`) before anything expensive runs; the hook is
deliberately doing no engine work of its own beyond that.

### Why not hook anything else

Every additional hook runs inside engine code that the engine calls at high
frequency. A "helpful" hook on a per-block or per-mob query function changes the
interleaving of the engine's own calls and has been observed to corrupt the
allocator. Anything we can do by *reading* (positions, boxes, inventory) is done
by reading.

---

## 4. Reading the engine

All reads go through `game/Memory.cpp`:

| Problem | Handling |
| --- | --- |
| Pointers are tagged (`0xb400…`, `0xb500…`) | `untag()` before every comparison or dereference |
| A pointer can be garbage (`0x4080…`, `0x8000…`) | `plausibleObject()`: tag check + `/proc/self/maps` readability |
| The engine returns vectors we do not own | read-only spans; never freed |
| Coordinates can be NaN/∞ | every box is sanity-checked before use |
| Function pointers read from memory can be bogus | `executable()` check before any indirect call |

AABB is the authoritative position source (`Actor+0x230`): feet = `min.y`,
horizontal centre = `(min+max)/2`. The state-vector component (`+0x228`) gives
*eye* position for the local player, so using it as "position" shifts the whole
aim down by 1.62 blocks. That bug is documented in `Offsets.hpp` so it does not
come back.

---

## 5. Build gating

`Signatures.hpp` holds two things:

1. **patterns** — 32–64 byte prologues matched against the module's executable
   segments; a match that is not unique is rejected,
2. **build profiles** — the measured rvas of those anchors, per build. A profile
   matches only when *every* rva it lists agrees; a version string is never
   trusted.

An unlisted build whose patterns all resolve is fingerprinted, logged and
written to `data/build-<id>.json` — a unique pattern match is real evidence, so
the mod runs and the file can be turned into a permanent profile. If a *pattern*
fails to resolve, `Game::install()` refuses, `LeviMaceMod::enable()` registers a
diagnostic panel instead of the controls, and `data/unsupported_build.txt` names
the missing anchors.

---

## 6. Input injection

`InputBridge` is the only place that writes to the engine.

* **movement / jump**: find the local player's `EntityContext` → component
  registry → sparse set for component id `0x018B1887` → payload row. Every
  pointer is validated, the row is checked against `mprotect(PROT_READ|PROT_WRITE)`
  before the first write, and the analog vector and the flag word are written
  together so the movement solver sees a consistent state within one tick.
* **hotbar**: not an input write, because the selected slot is
  server-authoritative state. `Hotbar` sends the engine's own
  `PlayerHotbarPacket` (`0x30`: VarInt slot, window id `0` = inventory, select
  flag) through the game's `MinecraftPackets::createPacket` and
  `LoopbackPacketSender::sendToServer`, i.e. exactly what the client transmits
  when the player taps the hotbar. The payload offset is verified by reading back
  the byte just written; a slot that is already selected is not re-sent. This is
  what makes switching work on a server: the server owns the selection, so a
  client-side field write would be rolled back.

If the movement chain does not verify, the HUD shows **"movement unavailable"**
and the bot falls back to the grounded technique. Aiming and attacking continue
to work, because they do not depend on it.

---

## 6b. World-space rendering (player highlight)

`Highlight` hooks `LevelRenderer::renderLevel(void* this, ScreenContext* ctx, void* a3)`,
which is the per-frame world render pass.

* the Tessellator comes out of `ScreenContext+0xB0`, so geometry joins the same
  pipeline as the level;
* `LevelRenderer+0x430 -> LevelRendererPlayer`, whose `mCamPos` (`+0x614`) is the
  camera origin: every vertex is emitted as `world - camPos`, the space the
  tessellator works in;
* `Tessellator::begin(mode=4 /*lines*/, vertexCount)`, `color(r,g,b,a)`,
  `vertex(x,y,z)`, then `MeshHelpers::renderMeshImmediately` with the
  `selection_box` material (resolved from `RenderMaterialGroupCommon`'s
  ADRP+ADD pair) and a `0x58`-byte mesh scratch buffer;
* the shader colour holder (`ScreenContext+0x30`, dirty flag `+0x10`) is saved
  and restored around the draw.

Each box is built from the actor's `AABBShapeComponent` — the same authoritative
box targeting uses — so the highlight is the real hitbox. If any anchor or the
material fails to resolve, the detour is never installed and no drawing happens.

## 7. Humanisation

`LegitSimulator` is applied to every aim update and every timed action:

* aim is bounded by `aimSpeed` (°/s) and eases out near the target,
* two independent sine oscillators (0.9 Hz pitch, 1.7 Hz yaw) give a drifting
  wobble rather than a perfect circle,
* reaction delays are drawn from `[reactionMinMs, reactionMaxMs]` per new threat,
* every scheduled action gets ±jitter,
* deliberate misses start at `missChance` and grow by `missRampPerHit` for each
  hit beyond a three-hit combo, capped at 45%,
* strafe direction flips every 300–700 ms, including "stand still for a moment".

Everything is deterministic given the RNG seed, which is logged at load so a
session can be replayed.

---

## 8. Failure modes and what happens

| Situation | Behaviour |
| --- | --- |
| unknown Minecraft build | fingerprint + log + `data/build-<id>.json`, then run if all patterns resolved |
| patterns no longer resolve | refuse to install hooks; diagnostic panel; `unsupported_build.txt` |
| `libminecraftpe.so` not mapped yet | retry on the next `enable()` |
| movement component not found | aim/attack only, HUD warning |
| no mace / no elytra / no rockets | `Stunned` state, one toast, no spam |
| target lost mid-dive | return to `Idle`, recover if airborne |
| state makes no progress for 12 s | reset to `Idle` |
| config.json corrupt | defaults, file rewritten |

---

## 9. Testing

`src/selftest/SelfTest.cpp` covers: mace damage at the threshold, the 38-block
cap, density and breach, the signature scanner (unique vs ambiguous), the
shipped patterns' length, build profiles' required rvas, scheduler ordering and
nesting, config round-trip and schema, humanisation bounds, target scoring and
friend filtering, the aim sign convention with a fake engine, and angle maths.

It is deliberately *not* a test of the engine binding: that cannot be executed
without a phone. What *is* testable about the binding is tested: every field
offset is pinned (232 checks), the five function prologues are pinned against the
reference signature table, the AABB offset is asserted to be a derived sum rather
than a guessed number, and `tools/check-offsets.py` diffs the whole table against
the vendored SDK on every build.
