# Compatibility and the version gate

LeviMace only runs on Minecraft Bedrock builds it has been verified against.
This page explains why, and how to add a new build.

## Why a gate at all

A native mod works by calling functions inside `libminecraftpe.so` and reading
fields inside engine objects. None of that is a stable ABI: a patch release can
move a field, inline a function, or reorder a vtable. If the mod keeps running on
an unverified build it can:

* read a wrong offset as a coordinate and drive the camera into nonsense,
* call a function at the right "name" but the wrong address,
* or, worst case, write into a page the loader mapped read-only and take the
  whole process down with it.

So the mod identifies the build first and refuses if it does not recognise it.
The refusal is visible (a panel in the mod menu and `data/unsupported_build.txt`),
not silent.

## How the gate decides

1. **Patterns** (`src/game/Signatures.hpp`) are scanned over the module's
   executable segments. A pattern must match **exactly once**. Two matches is a
   failure, not a success with a guess.
2. **Fingerprint.** Each resolved address is converted to an rva (offset from
   the library's load base) and compared against the profiles. A profile matches
   when at least four of its non-zero rvas equal the resolved rvas, and all
   checked rvas agree. Version strings are never trusted.
3. **Core anchors.** `GameModeAttack`, `LocalPlayerApplyTurnDelta` and
   `NormalTick` must be present, otherwise nothing is installed.

## Verified builds

| Build | Profile | Added |
| --- | --- | --- |
| 1.26.60.4 | `kBuildProfiles[0]` | initial |
| 1.26.62.1 | `kBuildProfiles[1]` | initial |
| 1.26.66 | `kBuildProfiles[2]` | initial |

`packaging/manifest.json.in` lists the matching `minecraft_versions` globs so
LeviLauncher greys the mod out on builds it does not know about, too.

## Adding a build

You need that build's `libminecraftpe.so` (pull it from your own installed
Minecraft; it is ~340 MB).

1. **Scan the existing patterns.**
   ```bash
   python3 tools/sigscan.py --so libminecraftpe.so --defs src/game/Signatures.hpp
   ```
   It prints, for every definition, the number of matches and the rva of a
   unique match. A pattern with two matches must be extended before it can be
   used.

2. **If a pattern no longer matches**, derive a new one from the new rva:
   ```bash
   python3 tools/sigscan.py --so libminecraftpe.so --around 0x1009d7d8 --length 48
   ```
   and confirm it is unique with `--pattern`.

3. **Re-verify the component offsets** in `src/game/Offsets.hpp`. The fastest
   check is the nearby-actor function named in that file: disassemble its
   prologue and confirm the AABB component offset it loads (`ldr x8,[x0,#0x230]`
   on the current builds). If it moved, every read moves with it.

4. **Add a profile** to `kBuildProfiles` in
   `src/game/Signatures.hpp`, with the new rvas, plus the `GameMode` /
   `SurvivalMode` VTable rvas if you want the mode reported in the log.

5. **Add the version glob** to `MOD_MINECRAFT_VERSIONS` in `CMakeLists.txt` and
   to `packaging/manifest.json.in`.

6. **Run the self-test** (`./scripts/build.sh --host-test`) and then check the
   runtime log on the device:
   ```
   adb logcat -s LeviMace
   ```
   You are looking for `[gate] build=<version> ready` and one `[sig] … resolved`
   line per anchor. If you see `refusing to run`, the gate is doing its job.

## What "verified" means for the geometry path

The offsets that matter most (`Actor+0x230` AABB, `+0x238` rotation) are also
checked at runtime: an actor box is rejected when its height is outside
0.05–6.0 blocks or its coordinates are not finite. That covers the case where a
build moves a field but the anchors still resolve — the bot then simply finds no
valid targets instead of acting on garbage.
