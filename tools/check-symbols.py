#!/usr/bin/env python3
"""check-symbols.py — verify the mod only imports what the preloader SDK declares.

Why this exists: a native mod that references an SDK entry point which does not
exist in the preloader the launcher ships will link, package and install
silently, then crash with `dlopen failed: cannot locate symbol ...` on the phone.
The build deliberately leaves preloader symbols unresolved, so nothing else
catches this class of error.

  python3 tools/check-symbols.py build-zig/libLeviMace.so /path/to/preloader-android/include

Fails when a symbol is undefined in the mod and is neither
  * declared by the SDK under the given include dir,
  * nor supplied by the platform (libc/libm/libdl/liblog/libandroid/compiler-rt).
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

# Symbols the Android platform provides at runtime.
PLATFORM_PREFIXES = (
    "__cxa_", "_ZSt", "_ZNSt", "_ZNKSt", "_ZdlPv", "_Znwm", "_ZdaPv", "_Znam",
    "__gxx_personality", "_Unwind_", "__android_log", "pthread_", "malloc",
    "free", "calloc", "realloc", "memcpy", "memmove", "memset", "memcmp",
    "strlen", "strnlen", "strcmp", "strncmp", "snprintf", "vsnprintf",
    "fopen", "fclose", "fread", "fwrite", "fseek", "ftell", "fflush", "fprintf",
    "abort", "clock_gettime", "nanosleep", "usleep", "dlopen", "dlsym", "dlclose",
    "dlerror", "dl_iterate_phdr", "mprotect", "sysconf", "open", "read", "close",
    "lseek", "write", "access", "getpid", "fmod", "fmodf", "sin", "cos", "tan",
    "atan2", "atan2f", "sqrt", "sqrtf", "pow", "powf", "floor", "ceil", "fabs",
    "rand", "srand", "getenv", "setlocale", "localeconv", "strtod", "strtol",
    "stdout", "stderr", "stdin", "__stack_chk_fail", "__errno",
)


# libc/libm/libdl/liblog/libandroid entry points seen in practice.  Kept exact
# rather than by prefix so a typo'd SDK name cannot slip through.
PLATFORM_EXACT = {
    "memchr", "strstr", "strtoull", "strtol", "strtod", "strtof", "remove",
    "rename", "fgets", "fputc", "fprintf", "vfprintf", "vasprintf", "setbuf",
    "mkdir", "syscall", "aligned_alloc", "dladdr", "newlocale", "uselocale",
    "catopen", "catgets", "catclose", "strftime_l", "strerror_r", "wcslen",
    "mbrtowc", "mbtowc", "wcrtomb", "mbsrtowcs", "wcsnrtombs", "mbsnrtowcs",
    "__ctype_b_loc", "__ctype_toupper_loc", "__ctype_tolower_loc",
    "__ctype_get_mb_cur_max", "__isoc99_sscanf", "__isoc99_fscanf",
    "__isoc99_scanf", "__sprintf_chk", "__fprintf_chk", "__snprintf_chk",
    "_ZSt9terminatev", "_ZSt17__throw_bad_allocv", "__cxa_throw",
    "__cxa_begin_catch", "__cxa_end_catch", "__cxa_rethrow",
    "__cxa_allocate_exception", "__cxa_free_exception", "__cxa_pure_virtual",
}


def undefined_symbols(library: Path) -> list[str]:
    out = subprocess.run(
        ["readelf", "--dyn-syms", "-W", str(library)],
        capture_output=True, text=True, check=True,
    ).stdout
    symbols = []
    for line in out.splitlines():
        fields = line.split()
        if len(fields) >= 8 and fields[6] == "UND":
            symbols.append(fields[7])
    return symbols


def sdk_symbols(include_dir: Path) -> set[str]:
    """Every name the SDK declares as PL_EXPORT, both mangled and plain."""
    names: set[str] = set()
    for header in include_dir.rglob("*.hpp"):
        text = header.read_text(errors="ignore")
        for match in re.finditer(r"PL_EXPORT[^;{]*?\b([A-Za-z_]\w*)\s*\(", text):
            names.add(match.group(1))
    return names


def demangle(symbols: list[str]) -> dict[str, str]:
    if not symbols:
        return {}
    out = subprocess.run(["c++filt"], input="\n".join(symbols),
                         capture_output=True, text=True).stdout.splitlines()
    return dict(zip(symbols, out))


def main() -> int:
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    library = Path(sys.argv[1])
    include_dir = Path(sys.argv[2])
    if not library.exists():
        print(f"error: {library} does not exist", file=sys.stderr)
        return 2
    if not include_dir.is_dir():
        print(f"error: {include_dir} is not a directory", file=sys.stderr)
        return 2

    declared = sdk_symbols(include_dir)
    undefined = undefined_symbols(library)
    pretty = demangle(undefined)

    problems: list[str] = []
    for symbol in undefined:
        # A versioned symbol (`memchr@GLIBC_2.17`) comes from a system library by
        # construction - preloader exports are never versioned.
        if "@" in symbol:
            continue
        if symbol.startswith(PLATFORM_PREFIXES):
            continue
        if symbol in PLATFORM_EXACT:
            continue
        # A C++ symbol references the SDK when any declared name appears as a
        # qualified segment of it.
        if any(f"::{name}(" in pretty[symbol] or pretty[symbol].startswith(name)
               or f"::{name}<" in pretty[symbol] for name in declared):
            continue
        if symbol in declared:
            continue
        problems.append(f"{symbol}  ->  {pretty[symbol]}")

    print(f"{library.name}: {len(undefined)} undefined symbols, "
          f"{len(declared)} declared by the SDK")
    if problems:
        print("not supplied by the preloader SDK or the platform:", file=sys.stderr)
        for problem in problems:
            print("  " + problem, file=sys.stderr)
        return 1
    print("every import is either SDK-declared or platform-provided")
    return 0


if __name__ == "__main__":
    sys.exit(main())
