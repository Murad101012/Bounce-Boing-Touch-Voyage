#!/usr/bin/env python3
"""
Assess how far the Ghidra decompiled C is from being compilable.

Scans the decompiled corpus and counts the gaps that a source-to-source
pass would have to close:

  * ARM register-argument convention  (in_r4, in_r5, ...)
  * stack-argument convention        (in_stack_00000008, ...)
  * implicit return type             (a function with no return type)
  * Ghidra placeholder types         (undefined1..undefined8, code, byte)
  * unresolved symbols               (FUN_*, DAT_*, LAB_*, *_ord*)
"""
import os
import re
import sys
from collections import Counter

TYPES = {
    "undefined1", "undefined2", "undefined3", "undefined4", "undefined5",
    "undefined6", "undefined7", "undefined8", "undefined", "code", "byte",
    "short", "ushort", "ulonglong", "longlong", "uint", "int", "char", "bool",
    "void", "float", "double", "wchar_t",
}


def main(root):
    files = []
    for d in sorted(os.listdir(root)):
        p = os.path.join(root, d)
        if os.path.isdir(p):
            files += [os.path.join(p, f) for f in sorted(os.listdir(p))
                      if f.endswith(".c")]

    stats = Counter()
    reg_args = Counter()
    unresolved = Counter()
    ret_types = Counter()
    type_words = Counter()
    func_total = 0

    fn_re = re.compile(r"^([A-Za-z_][\w \*]*?)\s*([A-Za-z_]\w*)\s*\(([^)]*)\)\s*$",
                       re.M)

    for path in files:
        src = open(path, errors="replace").read()
        stats["files"] += 1
        for m in re.finditer(r"\bin_r(\d+)\b", src):
            reg_args["in_r" + m.group(1)] += 1
        for m in re.finditer(r"\bin_stack_([0-9a-f]{8})\b", src):
            reg_args["in_stack_*"] += 1
        for m in re.finditer(r"\bFUN_[0-9a-f]+\b", src):
            unresolved["FUN_*"] += 1
        for m in re.finditer(r"\bDAT_[0-9a-f]+\b", src):
            unresolved["DAT_*"] += 1
        for m in re.finditer(r"\bLAB_[0-9a-f]+\b", src):
            unresolved["LAB_*"] += 1
        for m in re.finditer(r"\b([a-z]+_ord\d+)\b", src):
            unresolved["import"] += 1
        for w in re.findall(r"\b([A-Za-z_]\w*)\b", src):
            if w in TYPES:
                type_words[w] += 1
        # function definitions: line that ends with ')' and starts a body
        for m in fn_re.finditer(src):
            head = m.group(1).strip()
            func_total += 1
            if not head:
                ret_types["(none)"] += 1
            else:
                ret_types[head.split()[-1]] += 1

    print(f"files            : {stats['files']}")
    print(f"function defs    : {func_total}")
    print()
    print("ARM register/stack argument use (per function this must be fixed):")
    tot = sum(reg_args.values())
    for k, v in reg_args.most_common():
        print(f"   {k:<16} {v:>7} uses")
    print(f"   {'TOTAL':<16} {tot:>7}")
    print()
    print("unresolved symbol references:")
    for k, v in unresolved.most_common():
        print(f"   {k:<16} {v:>7}")
    print()
    print("placeholder type usage:")
    for k, v in type_words.most_common(12):
        print(f"   {k:<16} {v:>7}")
    print()
    print("declared return types (top 12):")
    for k, v in ret_types.most_common(12):
        print(f"   {k:<16} {v:>7}")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else
         os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                      "build", "decompiled"))
