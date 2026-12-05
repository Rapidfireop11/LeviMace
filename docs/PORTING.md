# Port notes: Java (Fabric) → native (LeviLauncher)

This file records exactly how the original mod maps onto this one, so behaviour
can be compared line by line and so nobody has to guess later.

## What the original is

`auto-elytra-mace-2.0.0 + Mojo Launcher.jar` is a **Fabric client mod for
Minecraft Java Edition 1.21.1**. Its classes:

| Class | Role |
| --- | --- |
| `AutoElytraMaceClient` | `ClientModInitializer`: registers the end-tick callback, the key bind, the renderer and the commands |
| `AutoElytraMaceLogic` | the bot: `tick()` plus `idle/boosting/swapToChest/diving/swapToElytra/fireUp` |
| `AutoElytraMaceLogic$Phase` | `IDLE, BOOSTING, SWAP_CHEST, DIVING, SWAP_ELYTRA, FIRE_UP` |
| `CommandRegistrar` | `/automace`, `/automace off`, `/automace player <name>` |
| `PlayerHighlightRenderer`, `WorldRenderRegistrar` | ESP boxes around nearby players |

It runs on Java Edition through Pojav/Mojo launcher — a JVM process, mixins, and
Java Edition networking. None of that exists on Android Bedrock, where the game
is a native ARM binary and LeviLauncher loads `.so` mods through Preloader. So
this is a **rewrite against the Bedrock engine**, not a transliteration.

## Behaviour mapping

| Original | Here | Notes |
| --- | --- | --- |
| `ClientTickEvents.END_CLIENT_TICK` | `Actor::normalTick` hook, filtered to the local player | Bedrock's equivalent per-tick callback |
| key bind toggle | volume-up + on-screen toggle button | a phone has no keyboard |
| `Phase.IDLE` | `BotState::Idle` | target selection, weapon check, human pause |
| `Phase.BOOSTING` | `BotState::Boosting` | jump, deploy elytra, fire rockets, drift over the target |
| `Phase.SWAP_CHEST` | *(removed)* | Bedrock has no "swap elytra for chestplate" step; bedrock's `elytra` is an item you glide with, and this mod does not do the chestplate trick (that is a separate mod, `ElytraChestplate`) |
| `Phase.DIVING` | `BotState::Diving` | nose over, hold the target, let gravity work |
| `Phase.SWAP_ELYTRA` | *(removed)* | same reason |
| `Phase.FIRE_UP` | part of `Boosting` / `Smashing` chain | wind-burst chaining re-enters `Boosting` |
| `findMace` / `findFirework` / `findChestplate` | `IGameAccess::findItem("mace"/"firework_rocket"/"water_bucket")` | reads the real inventory |
| `getTarget()` (nearest player in a cone) | `TargetTracker::select()` | plus engaged-target priority, friend list, height scoring |
| `aimAndFire` | `AimController` + `Bot::swing` | aim through the engine's own turn delta |
| `Math.random()` jitter | `LegitSimulator` + seeded `Rng` | reproducible when the seed is pinned |
| `/automace` commands | Mod Menu modules | a chat command needs a server-side command API that does not exist here |
| ESP renderer | `render/Highlight.cpp` | hooks the engine's own `renderLevel` and draws through its Tessellator, using the actor's real AABB |
| `player.getInventory().selectedSlot = n` | `Hotbar::select()` | sends the engine's `PlayerHotbarPacket`; the slot is server-authoritative, so this is what the client itself does |
| `SWAP_CHEST` / `SWAP_ELYTRA` inventory juggling | `Hotbar` + `ensureElytra()` | the swap is a hotbar selection followed by using the item, not an NBT edit |

## Deliberate differences

1. **Damage model.** The Java mod fires a rocket and dives; the smash bonus is
   computed by the *game*. This port additionally *predicts* the damage
   (`combat/MaceMath.cpp`) so it can decide between "climb more" and "swing now",
   using Bedrock's real numbers (1.5-block threshold, ×1.5, +4/block, density,
   breach, 38-block cap). The prediction is only used for decisions; the server
   still resolves the hit.
2. **Recovery.** Added water-bucket and slow-falling logic: on Bedrock a
   full-height dive without it is a death sentence.
3. **Ground fallback.** If the elytra or rockets are missing, or the movement
   layer is degraded, the bot uses grounded fall-smash combos instead of doing
   nothing.
4. **Version gate.** The port refuses to run on a build it cannot fingerprint.
   The Java mod relied on mixins that either apply or fail to load; a native mod
   that guesses offsets corrupts memory instead of throwing an exception.
5. **ESP is drawn in world space**, through the engine's world render pass, so
   it depth-tests against terrain like a vanilla block outline. It is not a
   screen-space overlay approximating positions.
6. **No chat commands.** Replaced by the Mod Menu and the settings schema.

## Things that were tempting and were left out

* **A fourth hook for "swing the arm"** — the arm animation is not inside
  `GameMode::attack`; adding a hook on the input path to fake it is exactly the
  kind of high-frequency hook that destabilises the process.
* **Writing the rotation component directly** — racy and, on some builds,
  read-only.
* **Freeing the array returned by `ActorFetchNearbyActorsSorted`** — the engine
  owns it; freeing it corrupts the heap.
* **Interpreting `a2 = 0`** on `GameMode::attack` — it does not resolve.
* **Comparing GameMode vtables to decide "same side"** — survival mode uses a
  derived class, so the vtable differs from the base; comparing `GameMode+0x8`
  against the local player is the only correct test.
