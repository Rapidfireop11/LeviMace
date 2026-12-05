#!/usr/bin/env python3
"""sigscan.py — find and validate engine anchors inside libminecraftpe.so.

Three modes:

  Scan the patterns shipped in the mod against a game library:
      python3 tools/sigscan.py --so libminecraftpe.so --defs src/game/Signatures.hpp

  Dump bytes at an address (hex rva) to build a new pattern:
      python3 tools/sigscan.py --so libminecraftpe.so --around 0x1009d7d8 --length 48

  Check that a pattern is unique:
      python3 tools/sigscan.py --so libminecraftpe.so --pattern "FF 43 07 D1 ..."

It parses the ELF program headers itself, so it works on the 340 MB arm64
library without any Android tooling, and it only scans executable segments -
which is where a function prologue can actually live.
"""

from __future__ import annotations

import argparse
import re
import struct
import sys
from pathlib import Path

PT_LOAD = 1
PF_X = 1


# ── ELF ────────────────────────────────────────────────────────────────────
class Elf:
    """Minimal 64-bit little-endian ELF reader, enough to get PT_LOAD segments."""

    def __init__(self, path: Path) -> None:
        self.data = path.read_bytes()
        data = self.data
        if data[:4] != b"\x7fELF":
            raise SystemExit(f"{path} is not an ELF file")
        if data[4] != 2:
            raise SystemExit("only 64-bit ELF is supported")
        if data[5] != 1:
            raise SystemExit("only little-endian ELF is supported")

        (self.e_phoff,) = struct.unpack_from("<Q", data, 0x20)
        (self.e_phentsize,) = struct.unpack_from("<H", data, 0x36)
        (self.e_phnum,) = struct.unpack_from("<H", data, 0x38)

        # mtime-ish build id: the .note.gnu.build-id is not needed, but the
        # first 8 bytes of the text segment make a stable nickname.
        self.segments: list[tuple[int, int, int]] = []  # (vaddr, filesz, flags)
        for index in range(self.e_phnum):
            base = self.e_phoff + index * self.e_phentsize
            p_type, p_flags = struct.unpack_from("<II", data, base)
            if p_type != PT_LOAD:
                continue
            (p_offset, p_vaddr, _paddr, p_filesz) = struct.unpack_from("<QQQQ", data, base + 8)
            self.segments.append((p_vaddr, p_offset, p_filesz, p_flags))

    def executable_ranges(self):
        for vaddr, offset, size, flags in self.segments:
            if flags & PF_X:
                yield vaddr, offset, size

    def read_virtual(self, vaddr: int, length: int) -> bytes:
        for seg_vaddr, seg_offset, seg_size, _flags in self.segments:
            if seg_vaddr <= vaddr < seg_vaddr + seg_size:
                start = seg_offset + (vaddr - seg_vaddr)
                return self.data[start:start + length]
        raise SystemExit(f"0x{vaddr:x} is not inside any loaded segment")


def parse_pattern(text: str) -> tuple[bytes, bytes]:
    """'AA BB ?? CC' -> (bytes, mask). Mask byte 1 means 'must match'."""
    values = bytearray()
    mask = bytearray()
    for token in text.split():
        if token in ("??", "?", "**"):
            values.append(0)
            mask.append(0)
            continue
        if len(token) != 2:
            raise SystemExit(f"bad pattern token {token!r}")
        values.append(int(token, 16))
        mask.append(1)
    if not values:
        raise SystemExit("empty pattern")
    return bytes(values), bytes(mask)


def scan_range(data: bytes, start: int, size: int, pattern: bytes, mask: bytes, limit: int = 8):
    """Returns (virtual addresses of matches, total matches)."""
    hits: list[int] = []
    total = 0
    view = data[start:start + size]
    anchor = mask.index(1)
    needle = pattern[anchor]
    index = 0
    end = len(view) - len(pattern)
    while index <= end:
        found = view.find(needle, index + anchor)
        if found < 0:
            break
        index = found - anchor
        if index < 0:
            index += 1
            continue
        window = view[index:index + len(pattern)]
        if all(not mask[i] or window[i] == pattern[i] for i in range(len(pattern))):
            total += 1
            if len(hits) < limit:
                hits.append((index, window.hex(" ").upper()))
        index += 1
    return hits, total


def load_definitions(path: Path) -> list[tuple[str, str]]:
    """Pull (name, pattern) pairs out of Signatures.hpp."""
    text = path.read_text()
    entries: list[tuple[str, str]] = []
    # Definition{Id::Name, "Name", "PATTERN", ...}
    for match in re.finditer(r'\{\s*Id::(\w+)\s*,\s*"([^"]+)"\s*,\s*"([0-9A-Fa-f?*\s]+)"', text):
        entries.append((match.group(2), " ".join(match.group(3).split())))
    return entries


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--so", required=True, type=Path)
    parser.add_argument("--defs", type=Path, default=Path("src/game/Signatures.hpp"))
    parser.add_argument("--around", help="hex rva to dump bytes at")
    parser.add_argument("--length", type=int, default=48)
    parser.add_argument("--pattern", help="pattern to check for uniqueness")
    args = parser.parse_args()

    elf = Elf(args.so)
    print(f"{args.so}: {len(elf.segments)} PT_LOAD segments")
    for vaddr, _offset, size, flags in elf.segments:
        kind = "exec" if flags & PF_X else "    "
        print(f"  {kind}  vaddr 0x{vaddr:08x}  size 0x{size:x}")

    if args.pattern:
        pattern, mask = parse_pattern(args.pattern)
        for vaddr, offset, size, flags in elf.segments:
            if not flags & PF_X:
                continue
            hits, total = scan_range(elf.data, offset, size, pattern, mask)
            for index, window in hits:
                print(f"  match at rva 0x{vaddr + index:x}")
            if total:
                print(f"  {total} match(es)")
                return 0 if total == 1 else 2
        print("  no match")
        return 1

    if args.around:
        rva = int(args.around, 16)
        data = elf.read_virtual(rva, args.length)
        print(f"rva 0x{rva:x} ({len(data)} bytes):")
        print("  " + data.hex(" ").upper())
        return 0

    print("\ndefinitions from", args.defs)
    failed = 0
    for name, pattern_text in load_definitions(args.defs):
        pattern, mask = parse_pattern(pattern_text)
        resolved = 0
        where = ""
        for vaddr, offset, size, flags in elf.segments:
            if not flags & PF_X:
                continue
            hits, total = scan_range(elf.data, offset, size, pattern, mask)
            resolved += total
            if total and not where:
                where = f"0x{vaddr + hits[0][0]:x}"
        status = "unique" if resolved == 1 else ("AMBIGUOUS" if resolved else "MISSING")
        print(f"  {name:<34} {status:<10} {resolved:>2} hit(s)  {where}")
        if resolved != 1:
            failed += 1
    return 0 if failed == 0 else 2


if __name__ == "__main__":
    sys.exit(main())
