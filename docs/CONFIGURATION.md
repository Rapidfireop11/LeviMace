# Controls and settings

Everything lives in **LeviLauncher → Mods → LeviMace**. The panel has three
pages: *LeviMace* (core behaviour), *Combat* (what counts as a hit) and
*Technique* (which trick it uses). A fourth *Status* page only appears when
something is wrong and explains what.

## Controls

| Control | Action |
| --- | --- |
| **Volume-up** | toggle the bot on/off |
| HUD button (top-left) | same toggle, for when volume keys are remapped |
| Mod Menu → *Enabled* | same toggle, persistent |

The HUD shows the current state, the target's name and distance, the fall height
and the predicted damage. The overlay can be hidden from the *LeviMace* page.

## Settings

### LeviMace

| Key | Default | Meaning |
| --- | --- | --- |
| `enabled` | `false` | master switch (the volume key flips this and saves it) |
| `targetRange` | `24` | maximum distance, in blocks, to look for a target |
| `ignoreFriends` | `true` | never attack names on the friend list |
| `flightMode` | `0` | `0` = tower → dive, `1` = dive from current height, `2` = grounded combos only |
| `debugLog` | `false` | verbose logging to `data/levimace.log` |
| `showHud` | `true` | overlay visibility |
| `friendList` | `[]` | player names to skip |

### Combat

| Key | Default | Meaning |
| --- | --- | --- |
| `attackHeight` | `6` | how far above the target the dive starts |
| `diveStartHeight` | `12` | how much altitude is needed before committing to a dive |
| `maxAscent` | `40` | stop climbing at this height |
| `attackRange` | `3.2` | swing when this close |
| `aimTolerance` | `5` | how many degrees of error still count as "on target" |
| `swingCooldownMs` | `650` | minimum time between swings |
| `swingWhileFalling` | `true` | allow the swing during the fall |
| `useWindBurstChain` | `true` | re-launch with wind burst after a hit |

### Technique

| Key | Default | Meaning |
| --- | --- | --- |
| `humanisation` | `true` | enable all of the below |
| `aimSpeed` | `180` | maximum turn rate, degrees per second |
| `aimWobble` | `1.2` | wobble amplitude, degrees |
| `missChance` | `0.12` | chance to deliberately miss a fresh target |
| `missRampPerHit` | `0.04` | extra miss chance per hit in a long combo |
| `jitterMs` | `40` | timing noise on every scheduled action |
| `simulatePing` | `true` | add a reaction delay before reacting |
| `simulatedPingMs` | `90` | the delay, in milliseconds |
| `autoRecover` | `true` | slow falling / water bucket after a dive |
| `groundCombo` | `true` | fall back to grounded smashes when flight is unavailable |
| `reactionMinMs` / `reactionMaxMs` | `120` / `260` | reaction window when a new target appears |

All values are clamped on load *and* on write, so a hand-edited `config.json`
cannot put the mod into a state the code does not expect.

## Requirement: select your mace slot

This build has no verified way to change the selected hotbar slot, so **put the
mace in the slot you have selected before enabling the bot**. The mod checks that
a mace is in the hotbar and refuses to swing without one; it cannot switch to it
for you. (Writing an unverified field inside the inventory container is how mods
corrupt item stacks.)

## Notes

* **Swing cadence.** `swingCooldownMs` is a floor. The real interval is
  `cooldown + jitter ± 40 ms`, and it is longer while the aim error is above
  `aimTolerance`.
* **Turning it off mid-flight** stops all actions immediately but does not
  teleport you anywhere; you keep falling, which is your own problem at that
  point. `autoRecover` still runs if it was already committed to a recovery.
* **Presets.** The mace-only preset is `flightMode=0, attackHeight=6,
  useWindBurstChain=false`; the aggressive one lowers `aimTolerance` to `2.5` and
  `swingCooldownMs` to `500`.
