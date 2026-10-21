#!/usr/bin/env python3
"""
Close the loop between the compiler and the decompiled sources.

Ghidra's function signatures are its own best guess, and a few call sites
pass fewer arguments than the signature declares. The compiler knows
exactly which calls and how many arguments are missing, so read its errors
and patch the call sites.

    tools/fixargs.py <error-log> <source-dir>

Repeat until the log is clean.
"""
import os
import re
import sys

# "too few arguments to function 'FUN_x'; expected 3, have 1"
# GCC quotes names with a Unicode right single quote in some locales.
TOO_FEW = re.compile(
    r"^(?P<file>[^:]+):(?P<line>\d+):(?P<col>\d+): error: too few arguments "
    r"to function [\u0027\u2018\u2019](?P<fn>[A-Za-z_]\w*)[\u0027\u2018\u2019]; "
    r"expected (?P<want>\d+), have (?P<have>\d+)")


def split_args(text, open_idx):
    """Return the argument spans of the call starting at open_idx."""
    depth = 0
    i = open_idx
    while i < len(text):
        c = text[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if depth == 0 and c == ")":
                return text[open_idx + 1:i], i
        elif c == '"':
            i += 1
            while i < len(text) and text[i] != '"':
                i += 1
        i += 1
    return None, open_idx


def main():
    log, srcdir = sys.argv[1], sys.argv[2]
    fixes = {}
    for line in open(log, encoding="utf-8", errors="replace"):
        m = TOO_FEW.match(line.strip())
        if not m:
            continue
        path = m.group("file")
        if not os.path.isabs(path):
            path = os.path.join(srcdir, path)
        fixes.setdefault(path, []).append(
            (int(m.group("line")), int(m.group("col")), m.group("fn"),
             int(m.group("want")), int(m.group("have"))))

    total = 0
    for path, items in fixes.items():
        if not os.path.exists(path):
            continue
        lines = open(path, encoding="utf-8", errors="replace").read().split("\n")
        # Apply from the bottom up so earlier line numbers stay valid.
        for ln, col, fn, want, have in sorted(items, reverse=True):
            idx = ln - 1
            if idx >= len(lines):
                continue
            line = lines[idx]
            pos = line.find(fn + "(")
            if pos < 0:
                continue
            open_idx = pos + len(fn)
            inner, close = split_args(line, open_idx)
            if inner is None:
                continue
            args = [a.strip() for a in inner.split(",")] if inner.strip() else []
            if len(args) != have:
                continue
            missing = want - have
            args += ["0"] * missing
            # keep the opening parenthesis
            lines[idx] = (line[:open_idx] + "(" + ",".join(args)
                          + line[close:])
            total += 1
        open(path, "w").write("\n".join(lines))
    print(f"patched {total} call sites")


if __name__ == "__main__":
    main()
