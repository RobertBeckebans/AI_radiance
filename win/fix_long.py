#!/usr/bin/env python3
"""fix_long.py -- make the tree's 64-bit integers 64-bit on Windows.

The tree was written for LP64: `long` holds sizes, offsets and pointers, in host code and in the
signatures of device kernels alike. Windows is LLP64 (`long` is 32 bits on the host while the
amdgcn device pass keeps it at 64), so a kernel's host-side launch stub and its device body would
disagree about every `long` argument, and host arithmetic would truncate.

This rewrites, in C/C++ source text and outside comments:

  long                  -> long long        (not `long long`, not `long double`)
  123L, 1UL, 0xffUL     -> 123LL, 1ULL ...  (integer literals only)
  strtol, strtoul, atol, labs, stol, stoul, lround*, lrint*  -> their long long forms
  "%ld" "%5lu" "%lx"    -> "%lld" ...       (inside string literals)

`long long` is 64 bits on every platform the tree builds for, so the result is still correct on
Linux. The rewrite is idempotent: run it again after merging upstream changes.

    python win/fix_long.py [--check] DIR_OR_FILE...
"""
import os
import re
import sys

EXTS = {".c", ".cc", ".cpp", ".h", ".hpp", ".hip", ".inc"}

FUNCS = {
    "strtol": "strtoll", "strtoul": "strtoull", "atol": "atoll", "labs": "llabs",
    "stol": "stoll", "stoul": "stoull",
    "lround": "llround", "lroundf": "llroundf", "lroundl": "llroundl",
    "lrint": "llrint", "lrintf": "llrintf", "lrintl": "llrintl",
}

IDENT = re.compile(r"[A-Za-z_][A-Za-z_0-9]*")
# An integer literal with a single-l suffix. Floats (a '.', or a decimal exponent) never match
# because the scanner only hands over pp-numbers that pass INT_L below.
INT_L = re.compile(r"^(0[xX][0-9a-fA-F']+|0[bB][01']+|[0-9][0-9']*)([uU]?[lL]|[lL][uU])$")
PPNUM = re.compile(r"\.?[0-9](?:[eEpP][+-]|[A-Za-z_0-9'.])*")
FMT_L = re.compile(r"(%[-+ #0]*(?:\*|\d+)?(?:\.(?:\*|\d+))?)l(?=[diuxXo])")
RAW_OPEN = re.compile(r'R"([^ ()\\\t\v\f\n]{0,16})\(')


def fix_number(tok):
    m = INT_L.match(tok)
    if not m:
        return tok
    suf = m.group(2)
    return m.group(1) + suf.replace("l", "ll").replace("L", "LL")


def next_ident(src, i):
    """The identifier that follows position i, skipping whitespace and line continuations."""
    n = len(src)
    while i < n and (src[i] in " \t\r\n" or (src[i] == "\\" and i + 1 < n and src[i + 1] in "\r\n")):
        i += 1
    m = IDENT.match(src, i)
    return (m.group(0), m.end()) if m else (None, i)


KEEP = "fix_long: keep"


def transform(src):
    """Rewrites `src`. A line carrying the marker `fix_long: keep` is left exactly as written:
    for the few places that mean the platform's own `long` (an overload set that must cover it)."""
    if KEEP not in src:
        return transform_text(src)
    out = []
    run = []
    for line in src.splitlines(keepends=True):
        if KEEP in line:
            out.append(transform_text("".join(run)))
            run = []
            out.append(line)
        else:
            run.append(line)
    out.append(transform_text("".join(run)))
    return "".join(out)


def transform_text(src):
    out = []
    i, n = 0, len(src)
    while i < n:
        c = src[i]
        # comments
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            j = i
            while True:
                k = src.find("\n", j)
                if k < 0:
                    k = n
                    break
                # a backslash-newline continues a line comment
                b = k - 1
                if b >= 0 and src[b] == "\r":
                    b -= 1
                if b >= 0 and src[b] == "\\":
                    j = k + 1
                    continue
                break
            out.append(src[i:k])
            i = k
            continue
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            k = src.find("*/", i + 2)
            k = n if k < 0 else k + 2
            out.append(src[i:k])
            i = k
            continue
        if c == '"':
            j = i + 1
            while j < n and src[j] != '"':
                if src[j] == "\\":
                    j += 1
                elif src[j] == "\n":
                    break
                j += 1
            j = min(j + 1, n)
            out.append(FMT_L.sub(r"\1ll", src[i:j]))
            i = j
            continue
        if c == "'":
            # a char literal, or a digit separator (handled inside PPNUM, so this is a literal)
            j = i + 1
            while j < n and src[j] != "'":
                if src[j] == "\\":
                    j += 1
                elif src[j] == "\n":
                    break
                j += 1
            j = min(j + 1, n)
            out.append(src[i:j])
            i = j
            continue
        if c.isdigit() or (c == "." and i + 1 < n and src[i + 1].isdigit()):
            m = PPNUM.match(src, i)
            out.append(fix_number(m.group(0)))
            i = m.end()
            continue
        if c.isalpha() or c == "_":
            m = IDENT.match(src, i)
            tok = m.group(0)
            i = m.end()
            if tok in ("R", "LR", "uR", "UR", "u8R") and i < n and src[i] == '"':
                r = RAW_OPEN.match(src, i - 1)
                if r:
                    close = ")" + r.group(1) + '"'
                    k = src.find(close, r.end())
                    k = n if k < 0 else k + len(close)
                    out.append(tok[:-1] + FMT_L.sub(r"ll", src[i - 1:k]))
                    i = k
                    continue
            if tok == "long":
                nxt, end = next_ident(src, i)
                if nxt in ("long", "double"):
                    out.append(src[m.start():end])   # `long long`, `long double`: as written
                    i = end
                else:
                    out.append("long long")
            elif tok in FUNCS:
                out.append(FUNCS[tok])
            else:
                out.append(tok)
            continue
        out.append(c)
        i += 1
    return "".join(out)


def files_of(paths):
    for p in paths:
        if os.path.isfile(p):
            yield p
            continue
        for root, dirs, names in os.walk(p):
            dirs[:] = [d for d in dirs if d not in (".git", "node_modules") and not d.startswith("build")]
            for nm in names:
                if os.path.splitext(nm)[1] in EXTS:
                    yield os.path.join(root, nm)


def main(argv):
    check = "--check" in argv
    paths = [a for a in argv if not a.startswith("--")]
    if not paths:
        print(__doc__)
        return 2
    changed = 0
    for f in files_of(paths):
        with open(f, "r", encoding="utf-8", errors="surrogateescape", newline="") as fh:
            src = fh.read()
        dst = transform(src)
        if dst != src:
            changed += 1
            if check:
                print("would change", f)
            else:
                with open(f, "w", encoding="utf-8", errors="surrogateescape", newline="") as fh:
                    fh.write(dst)
    print(f"{changed} file(s) {'would change' if check else 'changed'}")
    return 1 if (check and changed) else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
