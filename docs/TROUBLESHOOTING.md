# Troubleshooting

Start with the log:

```bash
adb logcat -s LeviMace           # while the game runs
# or, on the phone, no PC needed:
#   <instance>/mods/levimace/data/levimace.log
```

The mod logs its decisions at `info`, its problems at `warn`, and every engine
call it refuses at `error`.

## The mod does not appear in the Mods list

| Check | Fix |
| --- | --- |
| The `.levipack` is a plain ZIP with one `levimace/` folder | re-package with `./scripts/package.sh` |
| `manifest.json` `entry` matches the file | must be `libLeviMace.so` |
| Right ABI | arm64-v8a only; a 32-bit phone cannot load a 64-bit library |
| Launcher version | needs a LeviLauncher build with native mod support |

## "Unsupported Minecraft build"

The gate refused to install hooks. This is the safe outcome — see
[docs/COMPATIBILITY.md](COMPATIBILITY.md). Either install a verified build, or add
a profile for yours with `tools/sigscan.py`.

`data/unsupported_build.txt` contains the exact anchors that failed, which is the
useful part of a bug report.

## The bot aims but does not fly

`movement unavailable` in the HUD means the `MoveInputComponent` chain did not
verify on this build: the bot keeps aiming and attacking, but cannot jump or
strafe. Add the build's component offset, or use `flightMode = 2` (grounded
combos) meanwhile.

## It attacks, but never kills

1. Fall height. Mace smash needs a **≥1.5 block** fall; below that you deal base
   damage. The HUD's *fall* value is the one to watch.
2. `attackRange` too short: you swing, the server disagrees. Raise to `3.4`.
3. Shield. Native mods cannot reliably break a shield; use an axe manually.
4. `attackHeight` too low: the dive is forgiving, but the swing happens on the
   way down, so give it room.

## It runs into walls / spins in place

Usually `aimSpeed` at its default with a very close target: the correction
saturates. Raise `aimSpeed` to 240–300, or raise `swingCooldownMs` so it settles
first.

## The game freezes when I enable it

That is a hook that resolved to the wrong address. Report the build with the log;
the gate should have caught it, and the log will say which anchor lied.

## Nothing happens on a server, single-player works

The intended behaviour is identical (only normal player input is sent), so check:

* you are not in a lobby that disables PvP (`/pvp off`, hub worlds);
* the server does not strip fireworks (some do, for lag);
* you have permission for the item you are trying to use.

If the server has an anti-cheat, expect to be caught eventually — the pattern of
"perfect aim at a fixed cadence" is detectable no matter how much wobble is
added. Humanisation raises the cost of detection, it does not remove it.

## Reporting

Include: phone model, Android version, Minecraft version, launcher version, the
whole `levimace.log`, and `unsupported_build.txt` if it exists.
