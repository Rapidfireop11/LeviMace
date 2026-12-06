# Compatibility and the build gate

LeviMace reaches into `libminecraftpe.so`: it hooks three functions and reads a
handful of fields. None of that is a stable ABI, so the mod identifies the build
before it touches anything, and it refuses when it cannot.

## How the gate decides

1. **Byte patterns.** Each anchor is a 32–64 byte prologue that must match
   **exactly once** in the module's executable segments. Two matches is a
   failure, not a "pick the first one": that is how a mod hooks the wrong
   function and corrupts memory.
2. **Fingerprint.** Resolved addresses are converted to rvas (offset from the
   module base) and hashed. A profile matches only when **every** rva it lists
   agrees. Version strings are never trusted.
3. **Unknown build.** If all the patterns resolve but the fingerprint is new,
   the mod logs every rva, writes `data/build-<fingerprint>.json`, and
   **continues**: a byte pattern that matched uniquely is real evidence. The next
   launch of that build then matches a profile.
4. **Failure.** If a core anchor (`GameMode::attack`,
   `LocalPlayer::applyTurnDelta`, `Actor::normalTick`) pattern does not resolve,
   nothing is installed. The Mod Menu shows *LeviMace (inactive)* with the exact
   missing anchors, and `data/unsupported_build.txt` records them.

## Verified builds

| Build | Status | Evidence |
| --- | --- | --- |
| **1.26.60.04** (arm64-v8a) | profile shipped | all seven patterns resolve to measured rvas; field offsets agree with the BedrockTools SDK and with the CombatAssist mod's own table |

`1.26.*` is listed in the manifest, not `1.26.60.*`. The manifest gate can only
express "the launcher may load this"; it cannot express "the anchors resolve".
Listing the single measured build made the mod unloadable — and therefore
untestable — on every newer build. The runtime gate below is the one that
actually decides, and it is the one that can be wrong safely.

That is the only build a profile is shipped for, **on purpose**. Extrapolating
an rva for a build nobody scanned produces a plausible-looking number that
points at the wrong instruction — the single worst failure mode this project
can have. Every other build goes through step 3 above, which is safe and
self-documenting.

## Porting a new build

`data/build-report.txt` is written on every launch, whether the build is known or
not. For each of the 17 anchors it records:

* `exact: 1 match rva 0x…` — the anchor resolved; this rva is usable as-is.
* `exact: 0 matches` plus `fuzzy: N fixed bytes, 1 match rva 0x…`, the shortened
  `prefix`, and a 48-byte `window` at that address — the function survived the
  rebuild but its prologue changed, and the window is the bytes to cut a new
  pattern from.

An anchor with `fuzzy: none` is the only real work: nothing in the new image
resembles it, so it has to be found another way. Everything else can be turned
into a `BuildProfile` directly, and the windows mean the 200 MB library never has
to leave the device.

More than four anchors agreeing with a profile makes the build fingerprinted and
the profile's rvas usable as a fallback, which is how a partially-matched build
still runs.

## The offsets are pinned twice over

`src/game/Offsets.hpp` is the only file with raw layout numbers. Two independent
references are vendored under `tools/reference/`:

* `bedrocktools-*.hpp` — the open BedrockTools SDK's offset table (it
  `static_assert`s the `MoveInput` layout at compile time),
* `combatassist-signatures.hpp` — the generated signature/rva table from a
  shipping native Bedrock PvP mod.

`tools/check-offsets.py` diffs ours against the SDK table (18 pairings), and the
self-test pins every value plus the five function prologues. A change to either
side fails the build.

### One offset worth calling out

The AABB (hitbox) component is **not** a fixed Actor field. It is read as

```c
*(void**)(actor + kActorStateVectorComponent + kBuiltinAabbComponent)  // 0x228 + 8
```

where the `8` is the AABB component's *builtin component index*, not an offset.
It is kept as two constants so a build that moves the builtin table cannot
silently produce the right-looking sum of two wrong numbers.

## Adding a build properly

You need that build's `libminecraftpe.so` (it is ~340 MB; take it from your own
installation).

```bash
# 1. do the shipped patterns still resolve, and where?
python3 tools/sigscan.py --so libminecraftpe.so --defs src/game/Signatures.hpp

# 2. if a pattern stopped matching, dump bytes around the old rva and derive a
#    new one, then prove it is unique:
python3 tools/sigscan.py --so libminecraftpe.so --around 0x1009cba4 --length 64
python3 tools/sigscan.py --so libminecraftpe.so --pattern "<new pattern>"

# 3. verify the field offsets the same way (the nearby-actor routine loads the
#    AABB component with `ldr x8,[x0,#0x230]`):
python3 tools/sigscan.py --so libminecraftpe.so --around 0xfdb3228 --length 96

# 4. add a BuildProfile with the measured rvas
# 5. add the version glob to MOD_MINECRAFT_VERSIONS and packaging/manifest.json.in
# 6. ./scripts/build.sh --host-test
```

Then confirm on the device:

```bash
adb logcat -s LeviMace
```

You want `[gate] ...` lines showing each anchor resolved with `via scan`, and
`[gate] build=1.26.60.04`. If you see `refusing to run`, the gate is working and
`data/unsupported_build.txt` names what is missing.

## The geometry is checked at runtime, too

The offsets most likely to move are the ones used for positions. Every actor box
is validated before use: coordinates must be finite, the box must be between
0.05 and 6.0 blocks tall, and it must not be degenerate. A moved field therefore
makes the bot find no valid targets and log `no targets`, instead of aiming at
garbage coordinates.
