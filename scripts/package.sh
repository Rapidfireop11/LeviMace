#!/usr/bin/env bash
# ─────────────────────────────────────────────────────────────────────────────
# package.sh — turn a built libLeviMace.so into a .levipack
#
# A .levipack is a plain ZIP whose contents sit at the root:
#
#     manifest.json
#     libLeviMace.so
#     icon.png
#     config/config.json
#
# That is the layout every shipping LeviLauncher mod uses (checked against
# AutoBow, AutoTotem, ElytraChestplate, TrajectoryPreview) — the launcher unpacks
# the archive straight into <instance>/mods/<id>/, with the folder name coming
# from manifest.id, not from a directory inside the zip.
#
# Usage:
#     ./scripts/package.sh build-arm64-v8a/libLeviMace.so
#     ./scripts/package.sh build-zig/libLeviMace.so
# ─────────────────────────────────────────────────────────────────────────────
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

SO="${1:-build-arm64-v8a/libLeviMace.so}"
VERSION="${MOD_VERSION:-1.0.0}"
STAGE="${TMPDIR:-/tmp}/levimace-package"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
die() { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }

[[ -f "${SO}" ]] || die "${SO} does not exist - build first (scripts/build.sh)"
[[ -f packaging/manifest.json.in ]] || die "packaging/manifest.json.in is missing"
[[ -f packaging/icon.png ]] || die "packaging/icon.png is missing"

log "staging"
rm -rf "${STAGE}"
mkdir -p "${STAGE}/config"
cp -f "${SO}" "${STAGE}/libLeviMace.so"
cp -f packaging/icon.png "${STAGE}/icon.png"
cp -f packaging/defaults/config.json "${STAGE}/config/config.json"

# Render the manifest from the template.
python3 - "${VERSION}" > "${STAGE}/manifest.json" <<'PY'
import json
import sys

version = sys.argv[1]
manifest = {
    "type": "preload-native",
    "name": "LeviMace",
    "id": "levimace",
    "author": "LeviMace",
    "description": (
        "Automated mace combat for Minecraft Bedrock on Android: elytra tower, "
        "dive, smash, wind-burst chains and water-bucket recovery, with humanised "
        "aim and timing. Selects the mace slot automatically and highlights "
        "nearby players in world space. Client side, works on servers."
    ),
    "version": version,
    "entry": "libLeviMace.so",
    "icon": "icon.png",
    "overwrite_files": ["icon.png"],
    "overwrite_folders": [],
    # 1.26.60 is the only build with a *measured profile* (pinned rvas).  That
    # is not the same as the only build the mod can run on: every anchor is
    # found by bytescanning the library at load, and a build whose patterns
    # miss is either learned from a partial match or refused with a report
    # written for the developer.  Listing only 1.26.60 made the launcher skip
    # the mod on newer builds, which cannot be tested at all - so the range is
    # open and the gate stays the thing that decides.
    "minecraft_versions": ["1.26.*"],
}
json.dump(manifest, sys.stdout, indent=2)
sys.stdout.write("\n")
PY

PACK="${ROOT}/levimace-${VERSION}-arm64-v8a.levipack"
rm -f "${PACK}"
log "zipping"
( cd "${STAGE}" && zip -qr -9 "${PACK}" manifest.json libLeviMace.so icon.png config )

log "verifying"
python3 - "${PACK}" <<'PY'
import json
import sys
import zipfile

path = sys.argv[1]
with zipfile.ZipFile(path) as archive:
    names = archive.namelist()
    required = {"manifest.json", "libLeviMace.so", "icon.png"}
    missing = required - set(names)
    if missing:
        raise SystemExit(f"package is missing {sorted(missing)}")
    nested = [n for n in names if n.count("/") and not n.startswith("config/")]
    if nested:
        raise SystemExit(f"unexpected nested paths: {nested}")
    manifest = json.loads(archive.read("manifest.json"))
    if manifest.get("entry") != "libLeviMace.so":
        raise SystemExit("manifest entry does not point at libLeviMace.so")
    if manifest.get("type") != "preload-native":
        raise SystemExit("manifest type must be preload-native")
    for field in ("name", "id", "version", "author"):
        if not manifest.get(field):
            raise SystemExit(f"manifest is missing {field}")
    if archive.getinfo("libLeviMace.so").file_size < 100_000:
        raise SystemExit("libLeviMace.so looks truncated")
print("   manifest ok, entries:", len(names))
PY

log "ok: ${PACK} ($(stat -c%s "${PACK}") bytes)"
