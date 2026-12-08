#!/usr/bin/env python3
"""gen_hostdef.py -- the module-definition file of the host's C ABI.

Lists every C-linkage function the given archives define (llvm-nm: external text symbols whose
names are not C++-mangled), which is what a plugin can bind to. Compiler and CRT helpers are
left out.

    gen_hostdef.py --nm llvm-nm --out radhost.def LIB...
"""
import argparse
import re
import subprocess
import sys

SKIP = re.compile(r"^(_|\?|@|\.|main$|wmain$|WinMain$|DllMain$|atexit$|at_quick_exit$|"
                  r"mainCRTStartup|rad_w32_|__)")
# POSIX names of win/compat: each module links its own copy.
COMPAT = None


def defined(nm, lib):
    out = subprocess.run([nm, "--defined-only", "--extern-only", "--format=posix", lib],
                         check=True, capture_output=True, text=True).stdout
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 2 and parts[1] in ("T", "t"):
            yield parts[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--nm", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--exclude", action="append", default=[], help="archive whose symbols are left out")
    ap.add_argument("libs", nargs="+")
    a = ap.parse_args()
    drop = set()
    for lib in a.exclude:
        drop.update(defined(a.nm, lib))
    names = set()
    for lib in a.libs:
        for s in defined(a.nm, lib):
            if not SKIP.match(s) and s not in drop:
                names.add(s)
    with open(a.out, "w", newline="\n") as f:
        f.write("EXPORTS\n")
        for s in sorted(names):
            f.write(f"    {s}\n")
    print(f"{a.out}: {len(names)} functions")
    return 0


if __name__ == "__main__":
    sys.exit(main())
