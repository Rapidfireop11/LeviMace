#!/usr/bin/env bash
# ─────────────────────────────────────────────────────────────────────────────
# stage-mod.sh — produce the folder that goes inside LeviLauncher's mods/ dir.
#
#     mods/
#       levimace/                 <- folder name comes from manifest.id
#         manifest.json
#         libLeviMace.so
#         icon.png
#         config/config.json
#
# This is the *unpacked* form of the .levipack, which is what the launcher ends
# up with after it imports the archive.  Both are produced from one build so
# they can never drift: staging reads the archive rather than re-copying files.
#
# The staged folder is a build product (`.gitignore`: mods/), the same as the
# archive, because a binary blob in git would go stale against the source.
#
# Usage:
#     ./scripts/stage-mod.sh                       # uses the packaged archive
#     ./scripts/stage-mod.sh build-zig/libLeviMace.so
# ─────────────────────────────────────────────────────────────────────────────
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

VERSION="${MOD_VERSION:-1.0.0}"
PACK="${ROOT}/levimace-${VERSION}-arm64-v8a.levipack"
STAGE="${ROOT}/mods"

log() { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
die() { printf '\033[1;31merror:\033[0m %s\n' "$*" >&2; exit 1; }

# If a library was given, (re)build the archive from it first so the folder and
# the archive are the same mod.
if [[ $# -ge 1 ]]; then
  [[ -f "$1" ]] || die "$1 does not exist"
  log "packaging $1"
  ./scripts/package.sh "$1" >/dev/null
fi

[[ -f "${PACK}" ]] || die "${PACK} is missing - build and package first"

log "staging ${STAGE}"
rm -rf "${STAGE}"
python3 - "${PACK}" "${STAGE}" <<'PY'
import json
import sys
import zipfile
from pathlib import Path

pack, stage = Path(sys.argv[1]), Path(sys.argv[2])
with zipfile.ZipFile(pack) as archive:
    manifest = json.loads(archive.read("manifest.json"))
    mod_id = manifest.get("id")
    if not mod_id or "/" in mod_id or mod_id in (".", ".."):
        raise SystemExit(f"manifest id {mod_id!r} is not a usable folder name")

    out = stage / mod_id
    for name in archive.namelist():
        if name.endswith("/"):
            continue
        if name not in ("manifest.json", "icon.png", "config/config.json") and not name.endswith(".so"):
            raise SystemExit(f"unexpected file in package: {name}")
        target = out / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(archive.read(name))

    # Sanity: the entry point named by the manifest must actually be there.
    entry = out / manifest.get("entry", "")
    if not entry.is_file():
        raise SystemExit(f"manifest entry {manifest.get('entry')!r} is not in the package")

    print(f"   {mod_id}/  ({len(archive.namelist())} entries, type={manifest.get('type')})")
PY

log "ok: drop ${STAGE}/ into the launcher's mods folder (or import the .levipack)"
