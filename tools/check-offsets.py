#!/usr/bin/env python3
"""check-offsets.py — diff our field offsets against an independent offset table.

The offsets in src/game/Offsets.hpp are the one part of the mod where a single
wrong number silently corrupts the game instead of failing.  This script pins
them against the open BedrockTools SDK's table (or any file that declares
`namespace X { inline constexpr std::size_t name = value; }` groups), so a
mismatch is a build-time failure rather than a mystery crash on a phone.

    python3 tools/check-offsets.py /path/to/BedrockTools-main/include

The table is checked in BOTH directions where a pairing is declared below: a
missing entry means the SDK does not corroborate our number, which is exactly
what we want to see before shipping.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

# our name (in src/game/Offsets.hpp) -> (SDK namespace, SDK name)
PAIRS = {
    "kActorStateVectorComponent": ("Actor", "mStateVectorComponent"),
    "kActorRotationComponent": ("Actor", "mActorRotationComponent"),
    "kActorLevel": ("Actor", "mLevel"),
    "kActorDimension": ("Actor", "mDimension"),
    "kActorHurtTime": ("Actor", "mHurtTime"),
    "kActorCategories": ("Actor", "mCategories"),
    "kBuiltinAabbComponent": ("BuiltInActorComponents", "mAABBShapeComponent"),
    "kDimensionBlockSource": ("Dimension", "mBlockSource"),
    "kEntityContext": ("Actor", "mEntityContext"),
    "kPlayerName": ("Player", "mName"),
    "kPlayerInventory": ("Inventory", "PlayerInventory"),
    "kPlayerInventoryContainer": ("Inventory", "PlayerInventoryContainer"),
    "kFillingContainerItems": ("Inventory", "FillingContainerItems"),
    "kItemStackItemCounter": ("Inventory", "ItemStackItemCounter"),
    "kItemStackCount": ("Inventory", "ItemStackCount"),
    "kItemStackValid": ("Inventory", "ItemStackValid"),
    "kItemStackSize": ("Inventory", "ItemStackSize"),
    "kItemDescriptionIdVtableIndex": ("Inventory", "ItemGetDescriptionIdVtableIndex"),
    # ── rendering (world-space highlight) ─────────────────────────────────
    "kLevelRendererPlayer": ("LevelRenderer", "mLevelRendererPlayer"),
    "kClientInstanceLevelRenderer": ("ClientInstance", "mLevelRenderer"),
    "kScreenContextTessellator": ("ScreenContext", "mTessellator"),
    "kRenderMaterialGroupOffset": ("MaterialGroup", "mRenderMaterialGroupOffset"),
    "kOverlayMeshDataSize": ("OverlayMesh", "RenderMeshDataSize"),
    "kShaderColorDirty": ("ShaderColor", "mDirty"),
    "kCameraPosition": ("LevelRendererPlayer", "mCamPos"),
    # ── packets ───────────────────────────────────────────────────────────
    "kPacketPayloadOffset": ("Packet", "Size"),
}


# Constants defined outside the namespace scan (used to resolve derived sums).
KNOWN: dict[str, int] = {}


def const_map(text: str) -> dict[str, int]:
    """Collect `namespace X { ... inline constexpr ... name = value; }` pairs."""
    out: dict[str, int] = {}
    namespace = ""
    depth = 0
    for line in text.splitlines():
        line = line.strip()
        if line.startswith("//"):
            continue
        ns = re.search(r"namespace\s+([\w:]+)\s*\{", line)
        if ns:
            namespace = ns.group(1).split("::")[-1]
        depth += line.count("{") - line.count("}")
        # Integer literal, or a sum of already-known integer constants.  Floats
        # are skipped: `1.62f` must not be truncated to 1.
        m = re.search(r"inline constexpr [\w:]+\s+(\w+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)\s*;", line)
        if m:
            out[f"{namespace}::{m.group(1)}"] = int(m.group(2), 0)
        else:
            expr = re.search(r"inline constexpr [\w:]+\s+(\w+)\s*=\s*([\w\s+]+);", line)
            if expr:
                parts = [p.strip() for p in expr.group(2).split("+")]
                local = {k.split("::")[-1]: v for k, v in out.items()}
                if all(part in local or part in KNOWN for part in parts):
                    out[f"{namespace}::{expr.group(1)}"] = sum(
                        local.get(part, KNOWN.get(part, 0)) for part in parts)
        if depth <= 0:
            namespace = ""
    return out


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    sdk_root = Path(sys.argv[1])
    ours = Path("src/game/Offsets.hpp").read_text()
    # Fold a sum split across lines so the value is on the '=' line.
    ours = re.sub(r"=\s*\n\s*", "= ", ours)
    our_map = const_map(ours.replace("namespace levimace::offsets {", "namespace levimace {"))
    # Our file uses flat names in one namespace.
    flat = {k.split("::")[-1]: v for k, v in our_map.items()}
    KNOWN.update(flat)

    sdk: dict[str, int] = {}
    for header in sdk_root.rglob("*.hpp"):
        sdk.update(const_map(header.read_text(errors="ignore")))

    missing, mismatched, ok = [], [], 0
    for our_name, (ns, sdk_name) in PAIRS.items():
        key = f"{ns}::{sdk_name}"
        if our_name not in flat:
            missing.append(f"{our_name} is not defined in Offsets.hpp")
            continue
        if key not in sdk:
            missing.append(f"{our_name}: {key} is not in the SDK table")
            continue
        if flat[our_name] != sdk[key]:
            mismatched.append(f"{our_name} = {flat[our_name]:#x}, SDK {key} = {sdk[key]:#x}")
            continue
        ok += 1

    # Any derived offset that is a sum must still equal the sum.
    m = re.search(r"kActorAabbComponent\s*=\s*\n?\s*(\w+)\s*\+\s*(\w+)", ours)
    if m:
        left, right = m.group(1), m.group(2)
        if flat.get("kActorAabbComponent") != flat.get(left, 0) + flat.get(right, 0):
            mismatched.append("kActorAabbComponent is not the sum of its parts")

    print(f"checked {len(PAIRS)} offset pairings against {sdk_root}")
    for problem in missing:
        print("  not corroborated: " + problem)
    for problem in mismatched:
        print("  MISMATCH: " + problem, file=sys.stderr)
    print(f"  {ok} agree")
    return 1 if mismatched else 0


if __name__ == "__main__":
    sys.exit(main())
