#!/usr/bin/env python3
"""
Repair the corpus' object constructors.

The SDK's constructors initialise the object the caller has in r0 and
return r0 unchanged.  The decompiler could not see that r0 survives
the call, so it read the return value as a fresh allocation and wrote
the call as a call with no arguments.

Where a caller passes its *own* r0 on, the corpus' version is wrong in
a way that matters: it builds a new object and leaves the caller's
object empty.  The machine code says which case it is - if nothing
writes r0 between the function's entry and the call, the constructor
gets the caller's own r0.

This script rewrites those functions to use their first parameter.

Usage:
    tools/fixctors.py <e32> <corpus-dir> <out-dir>
"""
import os
import re
import shutil
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import e32parse as E
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB

# The SDK's constructors.
CONSTRUCTORS = (0x64D78, 0x64D8C, 0x64DC4)

# The call the corpus writes for a constructor.
CALL = re.compile(r"=\s*\(\s*undefined4\s*\*\s*\)\s*FUN_(00064d78|00064d8c|00064dc4)\s*\(\s*\)\s*;")


def main():
    if len(sys.argv) < 4:
        print(__doc__)
        return 1
    e32_path, src, dst = sys.argv[1:4]
    os.makedirs(dst, exist_ok=True)

    h = E.parse(e32_path)
    code = h["payload"][h["code_offset"]:h["code_offset"] + h["code_size"]]
    cb = h["code_base"]

    md_arm = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    md_thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
    md_arm.detail = True
    md_thumb.detail = True

    def disasm_best(addr):
        """Disassemble at the address; the function is ARM or Thumb."""
        best = None
        for md in (md_arm, md_thumb):
            insns = list(md.disasm(code[addr - cb:addr - cb + 256], addr))
            if best is None or len(insns) > len(best[1]):
                best = (md, insns)
        return best[1]

    fixed = 0
    for f in sorted(os.listdir(src)):
        if not f.endswith(".c"):
            shutil.copy2(os.path.join(src, f), os.path.join(dst, f))
            continue
        text = open(os.path.join(src, f), errors="replace").read()
        # These are string tables (the port defines them as arrays), so
        # &TABLE[i] would step by the whole table instead of one entry.
        for table in ("PTR_LAB_000eb5f8", "PTR_LAB_000eb628",
                      "PTR_LAB_000ebb74", "PTR_LAB_000ebef8"):
            text = text.replace("(&%s)[" % table, "%s[" % table)
        m = re.match(r"^([0-9a-f]{8})_", f)
        if not m:
            shutil.copy2(os.path.join(src, f), os.path.join(dst, f))
            continue
        addr = int(m.group(1), 16)

        # Does the function hand its own r0 to a constructor?
        passes_own = False
        for ins in disasm_best(addr):
            if ins.mnemonic in ("bl", "blx"):
                target = ins.operands[0].imm if ins.operands else 0
                if target in CONSTRUCTORS:
                    passes_own = True
                break
            if ins.mnemonic.startswith("pop") and "r0" in ins.op_str:
                pass
            try:
                _, written = ins.regs_access()
            except Exception:
                written = ()
            if 0 in written:
                # r0 was written before the call: the constructor gets
                # something else.
                passes_own = False
                break

        if f.startswith("00065020_"):
            text = text.replace(
                "FUN_00064cb4();",
                "FUN_00064cb4((int)DAT_00400234 + 0x190, *param_1);", 1)
        if f.startswith("00065070_"):
            text = text.replace(
                "FUN_00064cb4();",
                "FUN_00064cb4((int)DAT_00400234 + 0x190, *param_1);", 1)
        # In-place initialisers that only touch their first parameter.
        # The decompiler typed the return as pointer because callers use
        # it, but left the body at 0.
        if f.startswith(("0005fc28_", "0005f77c_", "0007885c_", "000bffa8_", "0001164c_")):
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("0005c11c_"):
            # Small object factory: allocates through FUN_00064d78 and
            # must hand the new object back to its caller.
            text = text.replace("void FUN_0005c11c(void)",
                                "void *FUN_0005c11c(void)", 1)
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("0009aa04_"):
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("0009ab6c_"):
            text = text.replace('#include "legacy.h"',
                                '#include "legacy.h"\nextern void *port_renderer_create(void);', 1)
            text = text.replace("  FUN_0009aa04(iVar1);\n  return 0;",
                                "  FUN_0009aa04(iVar1);\n  (void)iVar1;\n  return port_renderer_create();", 1)
        if f.startswith("0001a5a4_"):
            text = text.replace("FUN_0005beb0();", "FUN_0005beb0(param_1, param_2);", 1)
        # The ARM integer division helper returns the quotient in r0
        # and the remainder in r1.  Ghidra kept the quotient where a
        # caller used it, but a caller that discards the quotient reads
        # the remainder from an uninitialised extraout_r1 local.  Give
        # every such local the remainder of the same call.
        m = re.search(r"\bextraout_r1(?:_\d+)?\b", text)
        if m and "dfpaeabi_ord20(" in text:
            names = sorted(set(re.findall(r"\bextraout_r1(?:_\d+)?\b", text)))
            def divmod_call(call):
                indent, args = call.group(1), call.group(2)
                parts = args.split(",")
                if len(parts) != 2:
                    return call.group(0)
                n, d = parts[0].strip(), parts[1].strip()
                assign = " ".join(
                    "%s = ((%s) ? (unsigned int)(%s) %% (unsigned int)(%s) : 0);"
                    % (name, d, n, d)
                    for name in names)
                return indent + assign
            text = re.sub(
                r"(?m)^([ \t]*)dfpaeabi_ord20\(([^;]*)\);",
                divmod_call, text)
        if f.startswith("000dd7e4_"):
            # The hash table uses the remainder (r1) from the ARM
            # division helper, which the decompiler left as an
            # uninitialised extraout_r1 local.
            text = text.replace(
                "  dfpaeabi_ord20(uVar2 & 0x7fffffff,param_3);\n"
                "  param_2 = param_2 + extraout_r1 * 0x10;",
                "  param_2 = param_2"
                " + ((uVar2 & 0x7fffffff) % param_3) * 0x10;", 1)
        if f.startswith("0007f6e8_"):
            # Tail-call wrapper: r0 is the object plus 8, r1 is the
            # descriptor the decompiler dropped.
            text = text.replace("FUN_0007f6e8(int param_1)",
                                "FUN_0007f6e8(int param_1, undefined4 param_2)", 1)
            text = text.replace("FUN_00065070(param_1 + 8);",
                                "FUN_00065070(param_1 + 8, param_2);", 1)
        if f.startswith("000cea4c_"):
            # The vtable lives in the code section; the decompiler
            # emitted a function at its address instead of a table.
            text = text.replace("*param_1 = FUN_000f0460;",
                                "*param_1 = (undefined4)&PTR_LoadingScreenScene__vfunc_0_000f0460;", 1)
        if f.startswith("0002f240_"):
            text = text.replace("*piVar7 = (int)FUN_000f0460;",
                                "*piVar7 = (int)&PTR_LoadingScreenScene__vfunc_0_000f0460;", 1)
        if f.startswith("0003a100_"):
            # The descriptor argument (r1) is used by the copy ctor and
            # was dropped from the signature.
            text = text.replace("int FUN_0003a100(int param_1)",
                                "int FUN_0003a100(int param_1,undefined4 param_2)", 1)
            text = text.replace("FUN_00064fcc(auStack_1c);",
                                "FUN_00064fcc(auStack_1c,param_2);", 1)
        if f.startswith("0006b500_"):
            # Forwarding wrapper: the ARM body passes r1/r2 through to
            # FUN_0006b1f4; the decompiler dropped them.
            text = text.replace("undefined4 FUN_0006b500(undefined4 param_1)",
                                "undefined4 FUN_0006b500(undefined4 param_1,"
                                "undefined4 param_2,undefined4 param_3)", 1)
            text = text.replace("FUN_0006b1f4();",
                                "FUN_0006b1f4(param_1,param_2,param_3);", 1)
        if f.startswith(("0002639c_", "00054d44_", "00021ee4_",
                         "000132a4_", "00051bb0_")):
            # Object factories: FUN_00064d78 returns the allocation
            # base in r0 and the ARM epilogue still has it.  The
            # decompiler returned 0, so callers stored null.
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("00008e9c_"):
            text = text.replace("  IAudioManager__vfunc_3();\n", "", 1)
        if f.startswith("00008b90_"):
            # The allocator result is forwarded in r0 to the base ctor.
            text = text.replace("undefined4 * FUN_00008b90(void)",
                                "undefined4 * FUN_00008b90(int param_1)", 1)
            text = text.replace("puVar1 = (undefined4 *)FUN_0000a5d8();",
                                "puVar1 = (undefined4 *)FUN_0000a5d8(param_1);", 1)
            text = text.replace("(**(code **)(*(int *)puVar1[0x15] + 0x18))(local_24);",
                                "(**(code **)(*(int *)puVar1[0x15] + 0x18))(puVar1[0x15],local_24);", 1)
        if f.startswith("0003373c_"):
            # The first thing the frame update does is hand its own
            # object to the arena/network step in r0; the decompiler
            # dropped the argument.
            text = text.replace("FUN_00033094();",
                                "FUN_00033094(param_1);", 1)
            # The scene self-update and draw methods take the scene
            # object in r0; the decompiler dropped both arguments.
            for off in ("0xc", "0x10"):
                text = text.replace(
                    "(**(code **)(**(int **)(*(int *)(param_1 + 0x124) + iVar1 * 4) + %s))();" % off,
                    "(**(code **)(**(int **)(*(int *)(param_1 + 0x124) + iVar1 * 4) + %s))(*(int **)(*(int *)(param_1 + 0x124) + iVar1 * 4));" % off,
                    1)
        if f.startswith("0005c21c_"):
            # AddRef helper: the virtual add-ref call receives the
            # object itself in r0.
            text = text.replace(
                "(**(code **)(*param_2 + 0x3c))();",
                "(**(code **)(*param_2 + 0x3c))(param_2);", 1)
        if f.startswith("0005c24c_"):
            # Release helper: both the virtual reset and the final
            # destroy call get the object in r0.
            text = text.replace(
                "(**(code **)(*(int *)*param_1 + 0x40))();",
                "(**(code **)(*(int *)*param_1 + 0x40))(*param_1);", 1)
            text = text.replace(
                "(**(code **)(*piVar1 + 4))();",
                "(**(code **)(*piVar1 + 4))(piVar1);", 1)
        if f.startswith("00033950_"):
            # Scene child draw call receives the child pointer in r0.
            text = text.replace(
                "(**(code **)(**(int **)(*(int *)(param_1 + 0x124) + iVar2 * 4) + 0x14))();",
                "(**(code **)(**(int **)(*(int *)(param_1 + 0x124) + iVar2 * 4) + 0x14))(*(int **)(*(int *)(param_1 + 0x124) + iVar2 * 4));", 1)
        if f.startswith("000d6410_"):
            # drtaeabi_ord146 takes the allocator/deallocator too; the
            # decompiler dropped the last two arguments, so it called a
            # random address instead of the allocator.
            text = text.replace(
                "drtaeabi_ord146(iVar8,0xc,8,FUN_0002f1fc,FUN_000d1be0)",
                "drtaeabi_ord146(iVar8,0xc,8,FUN_0002f1fc,FUN_000d1be0,"
                "libpthread_ord12,libm_ord76)", 1)
        if f.startswith("000365f8_"):
            # File-read result is one contiguous {buffer,length,capacity} struct.
            text = text.replace("  undefined4 local_34;\n  int local_30;\n  undefined4 local_2c;",
                                "  undefined4 local_34[3];", 1)
            text = text.replace("  local_34 = 0;\n  local_30 = 0;\n  local_2c = 0;",
                                "  local_34[0] = 0;\n  local_34[1] = 0;\n  local_34[2] = 0;", 1)
            text = text.replace("uVar4,uVar3,&local_34)", "uVar4,uVar3,&local_34[0])", 1)
            text = text.replace("FUN_00064dd0(auStack_38,local_34)", "FUN_00064dd0(auStack_38,local_34[0])", 1)
            text = text.replace("0x13 < local_30", "0x13 < local_34[1]", 1)
            text = text.replace("iVar7 = local_30 + -0x15;", "iVar7 = local_34[1] + -0x15;", 1)
            text = text.replace("uVar4,local_34,iVar7)", "uVar4,local_34[0],iVar7)", 1)
            text = text.replace("libm_ord76(local_34);", "libm_ord76(local_34[0]);", 1)
        if f.startswith("00036488_"):
            # Release is called with the service object in r0.
            text = text.replace("(**(code **)(*local_10 + 4))();",
                                "(**(code **)(*local_10 + 4))(local_10);", 1)
        if f.startswith("000648b4_"):
            # In-place destructor; the caller keeps using r0 as the
            # enclosing allocation's base.
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("0003a250_"):
            # The resource entry is constructed in place in the vector;
            # ARM returns that entry in r0, but the decompiler returned 0.
            text = text.replace("  return 0;\n}", "  return piVar4;\n}", 1)
            # The decompiler gave the temporary object's vector its own
            # local, but the original object base covers that local.
            # Without the object-layout writes it starts as garbage.
            text = text.replace("undefined4 local_5c [3];",
                                "undefined4 local_5c [3] = {0, 0, 0};", 1)
        if f.startswith("0004f54c_"):
            # In-place constructor of the resource manager; the
            # decompiler dropped the object argument and the base call.
            text = text.replace("int FUN_0004f54c(void)",
                                "int FUN_0004f54c(int param_1)", 1)
            text = text.replace("FUN_0003a994();", "FUN_0003a994(param_1);", 1)
        if f.startswith("0001b808_"):
            # FUN_0001a99c resumes with the app object FUN_0001a5a4
            # just returned in r0.
            text = text.replace("FUN_0001a99c();", "FUN_0001a99c(uVar2);", 1)
        if f.startswith("0005be88_"):
            # FUN_0006b438 takes the path descriptor from r1.
            text = text.replace("FUN_0005be88(int param_1)",
                                "FUN_0005be88(int param_1, undefined4 param_2)", 1)
            text = text.replace("FUN_0006b438(auStack_214);",
                                "FUN_0006b438(auStack_214,param_2);", 1)
        if f.startswith("0006569c_"):
            # FUN_00065104 indexes the name table with this object's
            # first word; the decompiler dropped the argument.
            text = text.replace("FUN_00065104();", "FUN_00065104(param_1);", 1)
        if f.startswith("000662e4_"):
            # The decompiled number parser is a soft-float emulation
            # built from the platform's double helpers.  Those helpers
            # return their result in edx:eax, but the corpus' import
            # declarations type them as 32-bit pointers, so the parser
            # lost every double's high word and returned zero.  The
            # parser's observable contract is a prefix strtod: return
            # the bits, the end pointer, and a nonzero status when no
            # number was consumed.
            text = (
                '#include "legacy.h"\n'
                '#include <stdlib.h>\n'
                '\n'
                'ulonglong FUN_000662e4(char *param_1,undefined4 *param_2,'
                'undefined4 *param_3)\n'
                '{\n'
                '  undefined4 unused_end;\n'
                '  undefined4 status;\n'
                '  char *end;\n'
                '  double value;\n'
                '\n'
                '  if (param_3 == (undefined4 *)0x0) {\n'
                '    param_3 = &status;\n'
                '  }\n'
                '  *param_3 = 0;\n'
                '  if (param_2 == (undefined4 *)0x0) {\n'
                '    param_2 = &unused_end;\n'
                '  }\n'
                '  *param_2 = (undefined4)(uintptr_t)param_1;\n'
                '  if (param_1 == (char *)0x0 || *param_1 == \'\\0\') {\n'
                '    return 0;\n'
                '  }\n'
                '  value = strtod(param_1,&end);\n'
                '  if (end == param_1) {\n'
                '    *param_3 = 0x2ff;\n'
                '    return 0;\n'
                '  }\n'
                '  *param_2 = (undefined4)(uintptr_t)end;\n'
                '  return *(ulonglong *)&value;\n'
                '}\n'
            )
        if f.startswith("00086860_"):
            # local_58 is the particle-system text parser object (0x2c
            # bytes); Ghidra left only four bytes for it.
            text = text.replace("  undefined *local_58 [4];",
                                "  undefined1 local_58 [0x2c];", 1)
            # The ARM epilogue releases the parser's descriptor pair at
            # +0x10/+8 and then resets the parser's vtable; Ghidra
            # represented those as unrelated stack locals and used the
            # return value of FUN_00065020 with the wrong offsets.
            text = text.replace(
                "  local_58[0] = DAT_000f10c4;\n"
                "  dfpaeabi_ord40(local_38,LAB_000cf898_cb);\n"
                "  libm_ord76(local_44);\n"
                "  iVar2 = FUN_00065020(auStack_48);\n"
                "  iVar2 = FUN_00065020(iVar2 + -8);\n"
                "  FUN_00064da0(iVar2 + -8);\n"
                "  FUN_00067b04(local_2c);\n",
                "  *(undefined4 *)local_58 = DAT_000f10c4;\n"
                "  dfpaeabi_ord40(local_38,LAB_000cf898_cb);\n"
                "  libm_ord76(local_44);\n"
                "  FUN_00065020((int *)(local_58 + 0x10));\n"
                "  FUN_00065020((int *)(local_58 + 8));\n"
                "  FUN_00064da0((undefined4 *)local_58);\n"
                "  FUN_00067b04(local_2c);\n", 1)
        if f.startswith("0006e0d4_"):
            # The boolean-value lowercasing loop lost the character
            # argument to tolower; every character became a stale-stack
            # byte, so "true"/"false" never matched.
            text = text.replace(
                "        uVar1 = libc_ord221();\n",
                "        uVar1 = libc_ord221(\n"
                "            *(char *)(*(int *)(param_1 + 0x14) + iVar2));\n", 1)
        if f.startswith("0006e354_"):
            # The integer check was written against the ARM soft-float
            # compare helper, which reports equality in the CPSR flags.
            # Ghidra could not see those flags, and dfpaeabi_ord2 /
            # libpthread_ord24 were still stubs, so this always returned
            # zero.  Do the conversion and equality test directly on the
            # parsed double bits.
            text = text.replace(
                "    uVar3 = dfpaeabi_ord2((int)uVar6,uVar2);\n"
                "    uVar7 = libstdcpp_ord450();\n"
                "    libpthread_ord24((int)uVar7,(int)((ulonglong)uVar7 >> 0x20),"
                "(int)uVar6,uVar2);\n"
                "    if (!(bool)uVar5) {\n",
                "    uVar3 = (undefined4)(int)*(double *)&uVar6;\n"
                "    if (*(double *)&uVar6 != (double)(int)uVar3) {\n", 1)
        if f.startswith("0006e5b0_"):
            # The float-valued property parser tail-calls dfpaeabi_ord12
            # (__aeabi_d2f) with the double returned by FUN_000662e4.
            # Ghidra dropped both the double and the conversion argument,
            # so every float property (colour, size, rate, ...) became
            # zero.
            if "  ulonglong parsed;\n" not in text:
                text = text.replace("  int local_14;\n",
                                    "  int local_14;\n"
                                    "  ulonglong parsed;\n", 1)
            text = text.replace(
                "  FUN_000662e4(*(undefined4 *)(param_1 + 0x14),0,&local_14);\n",
                "  parsed = FUN_000662e4(*(undefined4 *)(param_1 + 0x14),0,"
                "&local_14);\n", 1)
            text = text.replace(
                "  dfpaeabi_ord12();\n"
                "  return 0;\n",
                "  {\n"
                "    float value = (float)*(double *)&parsed;\n"
                "    return (void *)(uintptr_t)*(uint32_t *)&value;\n"
                "  }\n", 1)
        if f.startswith("0006b514_"):
            # The ARM gives the second half of the path buffer the
            # remaining capacity 0xfd - strlen(first).  Ghidra used the
            # unrelated auStack_16 local as the buffer end, which is at a
            # lower address, so the capacity was negative and every asset
            # path was rejected as too long.
            text = text.replace(
                "  iVar1 = FUN_000660b8(puVar5,auStack_16 + -(int)puVar5,param_3);",
                "  iVar1 = FUN_000660b8(puVar5,0xfd - iVar1,param_3);", 1)
        if f.startswith("000660b8_"):
            # Descriptor-to-C-string copy.  Ghidra invented a fourth
            # parameter from r3 (it is only assigned from extraout_r3 in
            # the lazy-init path), but every caller passes three.  The
            # uninitialized value made the copy stop early and report
            # truncation for ordinary short asset paths.
            if "  param_4 = 0;\n" not in text:
                text = text.replace(
                    "  int extraout_r3;\n",
                    "  int extraout_r3;\n\n  param_4 = 0;\n", 1)
        if f.startswith("000859b0_"):
            # The frame-rate range test was emitted inverted: the
            # decompiler put the frame-count checks on the invalid side,
            # then fell through to the frame-rate error unconditionally.
            # Valid data (textureFrameRate=0 in bounce.prs) therefore ran
            # the error formatter and crashed.  Flip the test so the
            # frame-count block runs for valid rates and the existing
            # view test takes the normal return.
            text = text.replace(
                "    if ((bVar10 || iVar8 < 0 != bVar11) || "
                "(0xff000000 < uVar6 << 1)) {\n",
                "    if (!((bVar10 || iVar8 < 0 != bVar11) || "
                "(0xff000000 < uVar6 << 1))) {\n", 1)
        if f.startswith("0006e068_"):
            # Tail call to FUN_0006df94; the decompiler discarded the
            # lookup result, so optional keys were always treated as
            # present and parsed.
            text = text.replace(
                "  FUN_0006df94(param_1,param_2,param_1 + 0x14);\n"
                "  return 0;\n",
                "  return FUN_0006df94(param_1,param_2,param_1 + 0x14);\n", 1)
        if f.startswith("0006d650_"):
            # FUN_00065144 takes (descriptor, index); ARM keeps the
            # current index in r1 at every call.
            text = text.replace("FUN_00065144(param_1 + 8)",
                                "FUN_00065144(param_1 + 8, *param_2)")
            text = text.replace(
                "      if (iVar2 + 1 < *(int *)(param_1 + 0xc)) {\n"
                "        iVar2 = FUN_00065144(param_1 + 8, *param_2);",
                "      if (iVar2 + 1 < *(int *)(param_1 + 0xc)) {\n"
                "        iVar2 = FUN_00065144(param_1 + 8, iVar2 + 1);", 1)
        if f.startswith("000d6a3c_"):
            # These are the vector element constructor/destructor callbacks
            # at 0xcf870/0xcf898.  The decompiler emitted empty stubs, so
            # freshly allocated descriptor pairs stayed zero instead of -1.
            text = text.replace(
                "static void LAB_000cf870_cb(void) { }\n"
                "static void LAB_000cf898_cb(void) { }\n"
                '#include "legacy.h"',
                '#include "legacy.h"\n'
                "static void LAB_000cf870_cb(void *object) {\n"
                "    FUN_00064dc4(object);\n"
                "    FUN_00064dc4((char *)object + 4);\n"
                "}\n"
                "static void LAB_000cf898_cb(void *object) {\n"
                "    FUN_00065020((int *)((char *)object + 4));\n"
                "    FUN_00065020((int *)object);\n"
                "}", 1)
            # pcStack_2c and local_28 are also not laid out as a contiguous
            # pair; the +4/-4 arithmetic stepped into iVar4.
            text = text.replace(
                "      iVar3 = FUN_00064dc4(&pcStack_2c);\n"
                "      FUN_00064dc4(iVar3 + 4);\n",
                "      FUN_00064dc4(&pcStack_2c);\n"
                "      FUN_00064dc4(&local_28);\n", 1)
            text = text.replace(
                "      iVar3 = FUN_00065020(&local_28);\n"
                "      FUN_00065020(iVar3 + -4);\n",
                "      FUN_00065020(&local_28);\n"
                "      FUN_00065020(&pcStack_2c);\n", 1)
        if f.startswith("000dc2e8_"):
            # Descriptor pair locals are laid out in reverse order; every
            # return-value +/- 4 access misses its partner.
            text = text.replace(
                "  iVar1 = FUN_00064fcc(auStack_2c,iVar5);\n"
                "  FUN_00064fcc(iVar1 + 4,iVar5 + 4);\n",
                "  FUN_00064fcc(auStack_2c,iVar5);\n"
                "  FUN_00064fcc(auStack_28,iVar5 + 4);\n", 1)
            text = text.replace(
                "      iVar1 = FUN_00064fcc(auStack_34,iVar5);\n"
                "      FUN_00064fcc(iVar1 + 4,iVar5 + 4);\n",
                "      FUN_00064fcc(auStack_34,iVar5);\n"
                "      FUN_00064fcc(auStack_30,iVar5 + 4);\n", 1)
            text = text.replace(
                "      iVar1 = FUN_00065020(auStack_30);\n"
                "      FUN_00065020(iVar1 + -4);\n",
                "      FUN_00065020(auStack_30);\n"
                "      FUN_00065020(auStack_34);\n", 1)
            text = text.replace(
                "  iVar2 = FUN_00065020(auStack_28);\n"
                "  FUN_00065020(iVar2 + -4);\n",
                "  FUN_00065020(auStack_28);\n"
                "  FUN_00065020(auStack_2c);\n", 1)
        if f.startswith("00065ea0_"):
            # The ARM tail-calls strcmp and returns its result; the
            # decompiler discarded the value, so every binary-search
            # comparison looked equal.
            text = text.replace(
                "  thunk_EXT_FUN_0000015e(puVar1,param_2);\n"
                "  return 0;\n",
                "  return thunk_EXT_FUN_0000015e(puVar1,param_2);\n", 1)
        if f.startswith("00065e24_"):
            # Same dropped strcmp result in the property-table
            # quicksort comparator; every comparison returned 0, so
            # the table stayed in insertion order and binary search
            # could never find a key.
            text = text.replace(
                "  thunk_EXT_FUN_0000015e(puVar1,puVar2);\n"
                "  return 0;\n",
                "  return thunk_EXT_FUN_0000015e(puVar1,puVar2);\n", 1)
        if f.startswith("00067094_"):
            # The token scanner lost the character argument on its
            # second isspace check, so it consumed the rest of the line.
            text = text.replace("thunk_EXT_FUN_000000be()",
                                "thunk_EXT_FUN_000000be(*pcVar2)", 1)
        if f.startswith("00065c8c_"):
            # The upper-caser lost its argument in the decompilation.
            text = text.replace("bVar1 = libc_ord232();",
                                "bVar1 = libc_ord232(bVar1);", 1)
        if f.startswith("00065bf4_"):
            text = text.replace("bVar1 = libc_ord221();",
                                "bVar1 = libc_ord221(bVar1);", 1)
        if f.startswith("0008655c_"):
            # local_2c (the builder object) and local_20 (its length)
            # are not adjacent in the host frame, so write the length
            # by name instead of through the builder pointer.
            text = text.replace(
                "  iVar1 = FUN_00067a6c(local_2c,0x100);\n"
                "  *(undefined4 *)(iVar1 + 0xc) = 0x100;\n",
                "  FUN_00067a6c(local_2c,0x100);\n"
                "  local_20 = 0x100;\n", 1)
            # ARM uses the return value of FUN_000654d4 as the argument
            # to FUN_00070a10; the decompiler dropped it.
            text = text.replace(
                "  FUN_000654d4(auStack_34);\n"
                "  iVar1 = FUN_00070a10();\n",
                "  iVar1 = FUN_00070a10(FUN_000654d4(auStack_34));\n", 1)
        if f.startswith("0006d1cc_"):
            # Every FUN_00065144 call carries the current source index in
            # r1; Ghidra dropped it as an unread register.
            text = text.replace("FUN_00065144(param_1 + 8)",
                                "FUN_00065144(param_1 + 8,*param_2)")
        if f.startswith("0006d280_"):
            text = text.replace("FUN_00065144(param_1 + 8)",
                                "FUN_00065144(param_1 + 8,*param_2)")
            # This is the key-lowercasing loop.  Both the isspace check
            # and the tolower call lost their character argument; the
            # stale stack value made every key character 'l'.
            text = text.replace("thunk_EXT_FUN_000000be()",
                                "thunk_EXT_FUN_000000be(local_28)", 1)
            text = text.replace("local_28 = libc_ord221();",
                                "local_28 = libc_ord221(local_28);", 1)
        if f.startswith("0006d3c4_"):
            text = text.replace("FUN_00065144(param_1 + 8,*param_2,param_3)",
                                "FUN_00065144(param_1 + 8,*param_2)")
            text = text.replace("FUN_00065144(param_1 + 8)",
                                "FUN_00065144(param_1 + 8,*param_2)")
        if f.startswith("0006d5e4_"):
            text = text.replace("FUN_00065144(param_1 + 8)",
                                "FUN_00065144(param_1 + 8,param_2 + 1)")
        if f.startswith("0006da10_"):
            text = text.replace(
                "          FUN_00065144(local_2c,iVar7);\n"
                "          iVar3 = thunk_EXT_FUN_000000be();",
                "          iVar3 = thunk_EXT_FUN_000000be(\n"
                "              FUN_00065144(local_2c,iVar7));", 1)
            # The decompiler split auStack_38 and the local_3c pair
            # across the same frame slots.  auStack_38 is released
            # explicitly above; the pair cleanup must not decrement that
            # slot a second time.
            text = text.replace(
                "  iVar2 = FUN_00065020(&local_3c);\n"
                "  FUN_00065020(iVar2 + -4);",
                "  FUN_00065020(&local_3c);", 1)
            # The decompiler laid local_4c below local_50, so the
            # iVar7 + 4 / iVar7 - 4 pair arithmetic points outside both.
            text = text.replace(
                "      iVar7 = FUN_00064dc4(&local_50);\n"
                "      FUN_00064dc4(iVar7 + 4);\n",
                "      FUN_00064dc4(&local_50);\n"
                "      FUN_00064dc4(&local_4c);\n", 1)
            text = text.replace(
                "      iVar7 = FUN_00065020(&local_4c);\n"
                "      FUN_00065020(iVar7 + -4);\n",
                "      FUN_00065020(&local_4c);\n"
                "      FUN_00065020(&local_50);\n", 1)
            # The same split-local problem affects every descriptor pair in
            # this function.  Use the named locals directly rather than the
            # return-value +/- 4 arithmetic.
            text = text.replace(
                "  iVar2 = FUN_00064dc4(&uStack_40);\n"
                "  FUN_00064dc4(iVar2 + 4);\n"
                "  iVar2 = FUN_00064fcc(&uStack_48,&uStack_40);\n"
                "  FUN_00064fcc(iVar2 + 4,&local_3c);\n",
                "  FUN_00064dc4(&uStack_40);\n"
                "  FUN_00064dc4(&local_3c);\n"
                "  FUN_00064fcc(&uStack_48,&uStack_40);\n"
                "  FUN_00064fcc(&local_44,&local_3c);\n", 1)
            text = text.replace(
                "      iVar2 = FUN_00064dc4(&local_5c);\n"
                "      FUN_00064dc4(iVar2 + 4);\n",
                "      FUN_00064dc4(&local_5c);\n"
                "      FUN_00064dc4(&local_58);\n", 1)
            text = text.replace(
                "      iVar2 = FUN_00064fcc(auStack_64,&local_5c);\n"
                "      FUN_00064fcc(iVar2 + 4,&local_58);\n",
                "      FUN_00064fcc(auStack_64,&local_5c);\n"
                "      FUN_00064fcc(auStack_60,&local_58);\n", 1)
            text = text.replace(
                "      iVar2 = FUN_00065020(auStack_60);\n"
                "      FUN_00065020(iVar2 + -4);\n"
                "      iVar2 = FUN_00065020(&local_58);\n"
                "      FUN_00065020(iVar2 + -4);\n",
                "      FUN_00065020(auStack_60);\n"
                "      FUN_00065020(auStack_64);\n"
                "      FUN_00065020(&local_58);\n"
                "      FUN_00065020(&local_5c);\n", 1)
        if f.startswith("00087324_"):
            # ARM constructs this object in place in the caller's 0x37c
            # allocation; Ghidra made it a no-arg factory.
            text = text.replace("void *FUN_00087324(void)",
                                "void *FUN_00087324(int param_1)", 1)
            text = text.replace(
                "  puVar1 = (undefined4 *)FUN_00064d78();",
                "  puVar1 = (undefined4 *)param_1;", 1)
            text = text.replace("  return 0;", "  return param_1;", 1)
        if f.startswith("0007b190_"):
            # The vtable call at +0xc takes the same object that ARM keeps
            # in r0.
            text = text.replace(
                "(**(code **)(*(int *)param_1[10] + 0xc))();",
                "(**(code **)(*(int *)param_1[10] + 0xc))(param_1[10]);", 1)
        if f.startswith("0001ad58_"):
            # ARM keeps the vfunc "this" in r0 across the call.
            text = text.replace("  FUN_0005bf8c();",
                                "  FUN_0005bf8c(param_1);", 1)
            text = text.replace("    iVar4 = FUN_000147f0();",
                                "    iVar4 = FUN_000147f0(iVar4);", 1)
        if f.startswith("0004ea2c_"):
            # ARM FUN_0004ea2c ignores incoming r0, allocates the base
            # object, then constructs the next subobject *inside* it at
            # +0x14.  The calloc-based FUN_00064d78 override turned that
            # nested constructor into a second allocation and the function
            # returned a pointer before it, corrupting the heap.
            text = text.replace(
                "  undefined4 *puVar1;\n  undefined4 *puVar1;\n",
                "  undefined4 *puVar1;\n", 1)
            if "  undefined4 *puVar1;\n" not in text:
                text = text.replace(
                    "  undefined4 *puVar2;\n",
                    "  undefined4 *puVar2;\n  undefined4 *puVar1;\n", 1)
            text = text.replace(
                "  puVar2 = (undefined4 *)FUN_00064d78();",
                "  puVar1 = (undefined4 *)FUN_00064d78();\n  puVar2 = puVar1;", 1)
            text = text.replace(
                "  puVar2 = (undefined4 *)FUN_00064d78();",
                "  puVar2 = (undefined4 *)((int)puVar1 + 0x14);", 1)
        if f.startswith("00079f34_"):
            # FUN_0005f794 writes a four-word object to local_24; the
            # decompiler split it into adjacent 4-byte locals.
            text = text.replace(
                "  undefined4 local_24;\n  undefined4 local_20;\n"
                "  undefined4 uStack_1c;\n  undefined4 uStack_18;",
                "  undefined4 local_24[4];", 1)
            text = text.replace("*(undefined4 *)(param_1 + 0xf0) = local_20;",
                                "*(undefined4 *)(param_1 + 0xf0) = local_24[1];", 1)
            text = text.replace("*(undefined4 *)(param_1 + 0xf4) = uStack_1c;",
                                "*(undefined4 *)(param_1 + 0xf4) = local_24[2];", 1)
            text = text.replace("*(undefined4 *)(param_1 + 0xf8) = uStack_18;",
                                "*(undefined4 *)(param_1 + 0xf8) = local_24[3];", 1)
        if f.startswith("00059bf4_"):
            # The application object is 0x24 bytes; Ghidra allocated four
            # stack bytes for it, so the constructor stampeded the frame.
            text = text.replace(
                "  undefined1 auStack_58 [4];",
                "  undefined1 auStack_58 [0x28];", 1)
        if f.startswith("000770a4_"):
            # In-place initialiser; ARM leaves the object in r0 and the
            # caller uses that as the return value.
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("00084588_"):
            # Constructor similarly returns the object base.
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("000d3b78_"):
            # __aeabi_vec_new3 calls this constructor with the new
            # object in r0; the decompiler typed it as a no-arg factory
            # and passed stack garbage to the base initialiser.
            text = text.replace("int FUN_000d3b78(void)", "int FUN_000d3b78(int param_1)", 1)
            text = text.replace("  iVar1 = FUN_00064dc4();", "  iVar1 = FUN_00064dc4(param_1);", 1)
            text = text.replace("  return iVar1;\n}", "  return param_1;\n}", 1)
        if f.startswith("0007f330_"):
            # ARM still has r1/r2/r3 (the load arguments) live at the
            # path-conversion call; the decompiler dropped all three.
            text = text.replace(
                "iVar1 = FUN_0006b438(auStack_22c);",
                "iVar1 = FUN_0006b438(auStack_22c,param_2,param_3,param_4);", 1)
        if f.startswith("0007a8d8_"):
            # The texture object is built in the 0x28-byte allocation and
            # handed back to the caller; the decompiler returned 0.
            text = text.replace("    return 0;", "    return (void *)iVar1;", 1)
        if f.startswith("000bbfe4_"):
            # Allocation factory: the decompiler lost r0 on the way out.
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("0005c0e8_"):
            # In-place constructor: r0 is the caller's storage and r1 the
            # base constructor argument.  The decompiler dropped both and
            # treated the result as a fresh allocation.
            text = text.replace("void * FUN_0005c0e8(void)",
                                "void * FUN_0005c0e8(int param_1,undefined4 param_2)", 1)
            text = text.replace("void *FUN_0005c0e8(void)",
                                "void *FUN_0005c0e8(int param_1,undefined4 param_2)", 1)
            text = text.replace("FUN_0005c29c();",
                                "FUN_0005c29c(param_1,param_2);", 1)
            text = text.replace("  return 0;", "  return puVar1;", 1)
        if f.startswith("0006148c_"):
            # The caller allocates the 0x28-byte object and expects r0
            # back from this in-place constructor.
            text = text.replace("  return 0;", "  return puVar1;", 1)
        if f.startswith("0007d0b8_"):
            # FUN_0006148c initialises the object allocated by the caller;
            # the decompiler emitted a no-argument factory call.
            text = text.replace("FUN_0006148c();", "FUN_0006148c(param_1);", 1)
        if f.startswith("0006f484_"):
            # Scripts name their textures .tga, but the shipped assets are
            # NTX.  Route the .tga extension to the NTX parser so the
            # fallback in nga_assets finds the right container.
            text = text.replace("      uVar1 = 2;", "      uVar1 = 0xb;", 1)
        if f.startswith("0006ef28_"):
            # The pixel blit takes nine arguments; the decompiler kept
            # only five and let the rest fall off the stack.
            text = text.replace(
                "        FUN_0005fe68(&param_6,iVar7,&param_8,param_7,iVar9);",
                "        FUN_0005fe68(&param_6,iVar7,&param_8,param_7,\n"
                "                     (int *)(param_1 + 0x434),local_44[0],\n"
                "                     param_1 + 0x438,param_1 + 0x28,\n"
                "                     *(int *)(param_1 + 0xc));")
        if f.startswith(("0006f6c0_", "0006ef28_", "0006e8ac_")):
            # FileReader's "get name" slot takes (out, self) in r0/r1.
            # The decompiler dropped the self argument, so the generated
            # call passed whatever happened to be in r1.
            text = text.replace(
                "(**(code **)(**(int **)(param_1 + 8) + 0x14))(auStack_1b4);",
                "(**(code **)(**(int **)(param_1 + 8) + 0x14))"
                "(auStack_1b4,*(int **)(param_1 + 8));")
            text = text.replace(
                "(**(code **)(**(int **)(param_1 + 8) + 0x14))"
                "(&iStack_1b4);",
                "(**(code **)(**(int **)(param_1 + 8) + 0x14))"
                "(&iStack_1b4,*(int **)(param_1 + 8));")
            text = text.replace(
                "(**(code **)(**(int **)(param_1 + 8) + 0x14))"
                "(auStack_19c);",
                "(**(code **)(**(int **)(param_1 + 8) + 0x14))"
                "(auStack_19c,*(int **)(param_1 + 8));")
        if f.startswith("0007eb30_"):
            # Every constructor in this chain is collapsed onto the
            # caller's object by the in-place repair above; the last
            # one's pointer arithmetic would return 0x64 bytes before
            # the object.
            text = text.replace("return puVar1 + -0x19;",
                                "return (undefined4 *)param_1;")
            # The temporary ref/handle pair must stay adjacent.  C no
            # longer lays the two scalar locals out in the original
            # order, so use one object for the pair.
            text = text.replace("  int local_28;\n  int *local_24;",
                                "  int local_28;\n  int *local_24;\n"
                                "  int local_obj[2] = {0, 0};", 1)
            text = text.replace(
                "  local_24 = (int *)0x0;\n"
                "  local_28 = 0;\n"
                "  FUN_00064dc4(&local_24);\n"
                "  iVar2 = local_28;\n"
                "  if (local_28 != 0) {\n"
                "    *(int *)(local_28 + 4) = *(int *)(local_28 + 4) + 1;\n"
                "  }",
                "  local_24 = (int *)&local_obj[1];\n"
                "  local_28 = local_obj[0];\n"
                "  FUN_00064dc4((undefined4 *)local_24);\n"
                "  iVar2 = local_28;\n"
                "  if (local_28 != 0) {\n"
                "    *(int *)(local_28 + 4) = *(int *)(local_28 + 4) + 1;\n"
                "  }", 1)
            text = text.replace("  FUN_00065070(iVar3,&local_24);\n"
                                "  FUN_000d0fd0(&local_28);",
                                "  FUN_00065070(iVar3,local_24);\n"
                                "  FUN_000d0fd0((int)&local_obj[0]);", 1)
        if f.startswith("0007d46c_"):
            text = text.replace("FUN_0005fa78();", "FUN_0005fa78(param_1);", 1)
            text = text.replace("return 0;", "return puVar1;")
        if f.startswith("000d3d94_"):
            text = text.replace("int FUN_000d3d94(void)",
                                "int FUN_000d3d94(undefined4 param_1)", 1)
            text = text.replace("FUN_00064dc4();", "FUN_00064dc4(param_1);", 1)
        if f.startswith("0005c29c_"):
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("0005fa78_"):
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("000bc268_"):
            # Constructor wrapper: initialise the caller's object.
            text = text.replace("void *FUN_000bc268(void)",
                                "void *FUN_000bc268(undefined4 *param_1)", 1)
            text = text.replace("FUN_000bffa8();",
                                "FUN_000bffa8(param_1);", 1)
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("0005a850_"):
            # The back-buffer factory takes six arguments; the
            # decompiler dropped the last two (count and the out slot).
            text = text.replace(
                ",&local_40,0x10010);",
                ",&local_40,0x10010,3,param_1 + 0x88);", 1)
        if f.startswith("0005a850_"):
            # The display-configuration vtable calls dropped their self
            # argument, so GetSize wrote through the wrong stack slot.
            text = text.replace(
                "(**(code **)(**(int **)(param_1 + 0x7c) + 0x14))(&local_48);",
                "(**(code **)(**(int **)(param_1 + 0x7c) + 0x14))"
                "(*(int **)(param_1 + 0x7c),&local_48);")
            text = text.replace(
                "local_c0 = (**(code **)(**(int **)(param_1 + 0x7c) + 0x18))();",
                "local_c0 = (**(code **)(**(int **)(param_1 + 0x7c) + 0x18))"
                "(*(int **)(param_1 + 0x7c));")
        if f.startswith("0005a850_"):
            # GetSize writes a two-word size; the decompiler kept the
            # size and format in reused scalar temporaries which the C
            # compiler no longer lays out together.
            pair = "  int cfg_size[2] = {0, 0};\n  int cfg_format = 0;"
            while text.count(pair) > 1:
                text = text.replace(pair + "\n" + pair, pair, 1)
            if pair not in text:
                text = text.replace("  int local_c0;",
                                    "  int local_c0;\n" + pair, 1)
            text = text.replace("(&local_48)", "(cfg_size)")
            text = text.replace("iVar3 = local_44;", "iVar3 = cfg_size[1];")
            text = text.replace("iVar9 = local_48;", "iVar9 = cfg_size[0];")
            text = text.replace(
                "local_c0 = (**(code **)(**(int **)(param_1 + 0x7c) + 0x18))",
                "cfg_format = (**(code **)(**(int **)(param_1 + 0x7c) + 0x18))")
            text = text.replace("&& local_c0 == 0x10010",
                                "&& cfg_format == 0x10010")
        if f.startswith("00062a70_"):
            # The descriptor wrapper initialises the caller's object;
            # the decompiler dropped the first parameter.
            text = text.replace("  iVar1 = FUN_00064dc4();",
                                "  iVar1 = FUN_00064dc4(param_1);", 1)
        if f.startswith("00065ef8_"):
            # The descriptor allocator takes the combined length; the
            # decompiler dropped it.
            text = text.replace("  iVar1 = FUN_00067188();",
                                "  iVar1 = FUN_00067188(iVar1 + iVar2);", 1)
        if f.startswith("0006558c_"):
            # The descriptor comparison calls Length() on both strings;
            # the decompiler dropped the first descriptor argument.
            text = text.replace("  iVar1 = FUN_00065104();",
                                "  iVar1 = FUN_00065104(param_1);", 1)
        if f.startswith("0003a5bc_"):
            # The resource vtable entry takes the descriptor as its
            # second argument; the decompiler dropped it.
            text = text.replace(
                "(**(code **)(*param_1 + 0xa4))(param_1);",
                "(**(code **)(*param_1 + 0xa4))(param_1,piVar3);")
        if f.startswith("0006f484_"):
            # The extension test takes the descriptor whose last three
            # characters it compares; the decompiler dropped it.
            text = text.replace("iVar2 = FUN_00065104();",
                                "iVar2 = FUN_00065104(param_1);", 1)
        if f.startswith("0006e7c0_"):
            # The read slot takes the destination buffer and the
            # byte count as well as the stream; the decompiler kept
            # only the stream argument.
            text = text.replace(
                "iVar1 = (**(code **)(*param_1 + 8))(param_1);",
                "iVar1 = (**(code **)(*param_1 + 8))(param_1,param_2,param_3);", 1)
        if f.startswith("0006a300_"):
            # The stream read returns the number of bytes the
            # underlying reader actually transferred.
            text = text.replace(
                "  param_1[4] = param_1[4] + local_18;\n  return 0;",
                "  param_1[4] = param_1[4] + local_18;\n  return local_18;", 1)
        if f.startswith("0006e8ac_"):
            # The NTX header is one contiguous 14-byte block.  The
            # decompiler split its fields into separate stack slots, so
            # only the version got read; unpack the rest here.
            text = text.replace(
                "  FUN_0006e7c0(*(undefined4 *)(param_1 + 8),&local_30,0xe);\n",
                "  FUN_0006e7c0(*(undefined4 *)(param_1 + 8),&local_30,0xe);\n"
                "  {\n"
                "    unsigned char *hdr = (unsigned char *)&local_30;\n"
                "    local_2e = *(unsigned short *)(hdr + 2);\n"
                "    local_2c = *(unsigned short *)(hdr + 4);\n"
                "    local_2a = *(unsigned short *)(hdr + 6);\n"
                "    local_28 = *(unsigned short *)(hdr + 8);\n"
                "    local_26 = *(unsigned short *)(hdr + 10);\n"
                "  }\n", 1)
        if f.startswith("0006ebdc_"):
            # The format dispatch passes its own object to the
            # per-format readers; the decompiler dropped that argument.
            text = text.replace("FUN_0006fc00();",
                                "FUN_0006fc00(param_1);")
            text = text.replace("FUN_0006e8ac();",
                                "FUN_0006e8ac(param_1);")
            text = text.replace("FUN_0006f6c0();",
                                "FUN_0006f6c0(param_1);")
        if f.startswith("0006b794_"):
            # In-place stream/filter constructor: initialise the
            # caller's object and hand it back.
            text = text.replace("void *FUN_0006b794(void)",
                                "void *FUN_0006b794(undefined4 param_1)", 1)
            text = text.replace(
                "puVar1 = (undefined4 *)FUN_00064d78();",
                "puVar1 = (undefined4 *)FUN_00064d78(param_1);", 1)
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("00067bb4_"):
            # In-place initialiser: hand the caller's object back.
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("0005fd10_"):
            # Stores the value in the caller's slot and hands the slot
            # back in r0; the decompiler left it returning 0.
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("0006b9e8_"):
            # Destructor returns the object it was given in r0; the
            # caller uses that pointer to reach the surrounding fields.
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("0006a23c_"):
            # Vtable methods receive the file object in r0; the
            # decompiler emitted the calls without the argument.
            text = text.replace(
                "(**(code **)(*(int *)param_1[5] + 0x50))();",
                "(**(code **)(*(int *)param_1[5] + 0x50))(param_1[5]);", 1)
            text = text.replace(
                "(**(code **)(*(int *)param_1[5] + 4))();",
                "(**(code **)(*(int *)param_1[5] + 4))(param_1[5]);", 1)
        if f.startswith("00039d0c_"):
            # Adds an element to the object's array and hands the new
            # element back in r0; the decompiler left it returning 0.
            text = text.replace(
                "  piVar4[9] = *(int *)(param_1 + 0x1c) << 0xf;\n  return 0;",
                "  piVar4[9] = *(int *)(param_1 + 0x1c) << 0xf;\n  return piVar4;", 1)
            text = text.replace(
                "static void LAB_00039afc_cb(void) { }",
                "static void LAB_00039afc_cb(void *p)\n"
                "{\n"
                "  int *q = (int *)p;\n"
                "  q[0] = 0;\n"
                "  q[1] = -1;\n"
                "  for (int i = 2; i < 10; i++) q[i] = 0;\n"
                "}", 1)
        if f.startswith("000d8c78_"):
            # The element constructor zeroes the pointer slot; the
            # decompiler emitted an empty callback.
            text = text.replace(
                "static void LAB_000d471c_cb(void) { }",
                "static void LAB_000d471c_cb(void *p) { *(void **)p = 0; }", 1)
        if f.startswith("0006ce24_"):
            # In-place constructor: base ctor runs on the caller's object
            # and the object pointer is handed back in r0.
            if "FUN_00064d78" not in text:
                text = text.replace(
                    "  puVar1 = (undefined4 *)param_1;",
                    "  FUN_00064d78((undefined4 *)param_1);\n"
                    "  puVar1 = (undefined4 *)param_1;", 1)
            text = text.replace("  return 0;\n}", "  return (void *)param_1;\n}", 1)
        if f.startswith("00025df8_"):
            # The byte buffer is one 0x18-byte object (data pointer,
            # length, capacity, read position); keep its fields in one
            # array so the compiler cannot separate them.
            text = text.replace(
                "  undefined1 auStack_7c [8];\n  undefined4 local_74;",
                "  undefined4 auStack_7c [6];", 1)
            text = text.replace(
                "FUN_0006a300(auStack_64,local_74,uVar3);",
                "FUN_0006a300(auStack_64,auStack_7c[2],uVar3);", 1)
            # 0xcf3ec is an empty constructor in the code section, but
            # the corpus has no function there and treats it as text
            # data.  Pass a null constructor instead.
            text = text.replace("DAT_000cf3ec", "0", 1)
        if f.startswith("0008cbac_"):
            # MemoryStream is a 0x18-byte object; the decompiler split
            # its fields into auStack_2a0 [8] + local_298, which made the
            # following FileReader overlap +0x10/+0x14 and corrupted the
            # scene header.
            text = text.replace("undefined1 auStack_2a0 [8];",
                                "undefined1 auStack_2a0 [24];", 1)
            # FUN_00090e60 writes the scene header through +0x2c
            # (version at +0x20); an eight-word local put the tail
            # out of bounds and let later locals overwrite the version.
            text = text.replace("int local_2d0 [8];",
                                "int local_2d0 [0xc];", 1)
            text = text.replace("FUN_0006a300(auStack_288,local_298,uVar1);",
                                "FUN_0006a300(auStack_288,"
                                "*(undefined4 *)(auStack_2a0 + 8),uVar1);", 1)
            # The platform-index getter takes the file's platform index.
            text = text.replace("FUN_0005c204();",
                                "FUN_0005c204(iVar2);", 1)
            # FUN_0006b500/FUN_0006b1f4 build a Path object: six
            # words followed by a 500-byte path buffer.  The decompiler
            # left only a 100-byte buffer and a 4-byte slot.
            text = text.replace("undefined1 auStack_a8c [100];",
                                "undefined1 auStack_a8c [524];", 1)
            text = text.replace("undefined1 auStack_a90 [4];",
                                "undefined1 auStack_a90 [4];\n"
                                "  undefined1 local_a94_path [524];", 1)
            text = text.replace(
                "FUN_0006b500(&local_a94,auStack_5d8,local_7fc);",
                "FUN_0006b500(local_a94_path,auStack_5d8,"
                "local_7fc);", 1)
            text = text.replace("undefined4 local_ac0 [5];",
                                "undefined4 local_ac0 [131];", 1)
            # local_7fc/local_7f8/local_7f4 are one growable string
            # (data pointer, length, capacity).  GCC does not keep the
            # three separate locals adjacent, so FUN_0006c608 wrote the
            # object past local_7fc and corrupted the stack.
            text = text.replace(
                "  int local_7fc;\n"
                "  uint local_7f8;\n"
                "  uint local_7f4;\n",
                "  int local_7f_data[3];\n", 1)
            text = text.replace("local_7fc", "local_7f_data[0]")
            text = text.replace("local_7f8", "local_7f_data[1]")
            text = text.replace("local_7f4", "local_7f_data[2]")
            # The user-property-set object is 0x2c bytes; the
            # decompiler declared only two words and the constructor
            # wrote past the end.
            text = text.replace("undefined *local_8ac [2];",
                                "undefined *local_8ac [0x10];", 1)
            text = text.replace("FUN_0006cf34(local_8ac,local_8ac);",
                                "FUN_0006cf34(local_8ac);", 1)
            # The raw cleanup releases the descriptor once; the
            # decompiler chained a second release through the return
            # value and then freed descriptor-8.
            text = text.replace(
                "    iVar2 = FUN_00065020(auStack_89c);\n"
                "    iVar2 = FUN_00065020(iVar2 + -8);\n"
                "    FUN_00064da0(iVar2 + -8);\n",
                "    FUN_00065020(auStack_89c);\n", 1)
        if f.startswith("0008cbac_"):
            # Three growable-array headers were split into scalar locals;
            # each header is {data, count, capacity}.
            text = text.replace(
                "  int local_838;\n"
                "  undefined4 local_834;\n"
                "  undefined4 local_830;\n"
                "  int local_82c;\n"
                "  int local_828;\n"
                "  undefined4 local_824;\n"
                "  int local_820;\n"
                "  int local_81c;\n"
                "  undefined4 local_818;\n",
                "  int local_838[3];\n"
                "  int local_82c[3];\n"
                "  int local_820[3];\n", 1)
            text = text.replace(
                "  local_820 = 0;\n"
                "  local_834 = 0;\n"
                "  local_81c = 0;\n"
                "  local_818 = 0;\n"
                "  local_824 = 0;\n"
                "  local_838 = 0;\n"
                "  local_82c = 0;\n"
                "  local_830 = 0;\n"
                "  local_828 = 0;\n",
                "  local_820[0] = 0;\n"
                "  local_820[1] = 0;\n"
                "  local_820[2] = 0;\n"
                "  local_838[0] = 0;\n"
                "  local_838[1] = 0;\n"
                "  local_838[2] = 0;\n"
                "  local_82c[0] = 0;\n"
                "  local_82c[1] = 0;\n"
                "  local_82c[2] = 0;\n", 1)
            text = text.replace("&local_838,&local_82c,&local_820",
                                "local_838,local_82c,local_820")
            text = text.replace("local_828", "local_82c[1]")
            text = text.replace("local_81c", "local_820[1]")
            text = text.replace("local_82c + iVar", "local_82c[0] + iVar")
            text = text.replace("local_838 + iVar", "local_838[0] + iVar")
            text = text.replace("local_820 + iVar", "local_820[0] + iVar")
            text = text.replace("libm_ord76(local_838);",
                                "libm_ord76(local_838[0]);", 1)
            text = text.replace(
                "dfpaeabi_ord40(local_82c,FUN_00065020);",
                "dfpaeabi_ord40(local_82c[0],FUN_00065020);", 1)
            text = text.replace(
                "dfpaeabi_ord40(local_820,FUN_000d4c34);",
                "dfpaeabi_ord40(local_820[0],FUN_000d4c34);", 1)
            # The material-array assignment virtual takes the destination
            # object and the new material pointer.
            text = text.replace(
                "(**(code **)(*local_888 + 0x14))();",
                "(**(code **)(*local_888 + 0x14))(local_888,local_88c);", 1)
            # The scene's near/far/FOV validation branches on ARM compare
            # flags that the decompiler folded into stale booleans.
            text = text.replace(
                "      bVar27 = 0x38d1b716 < uVar11;\n"
                "      if ((((int)uVar11 < 0x38d1b717) && "
                "(bVar27 = false, uVar11 << 1 < 0xff000001)) ||\n"
                "         (libstdcpp_ord992(uVar12,uVar11), !bVar27)) {",
                "      if ((((int)uVar11 < 0x38d1b717) && "
                "((uint)(uVar11 << 1) <= 0xff000000)) ||\n"
                "         (!libstdcpp_ord992(uVar12,uVar11))) {", 1)
            text = text.replace(
                "      uVar28 = 0x4e6e6b27 < uVar12;\n"
                "      if ((0x4e6e6b28 < (int)uVar12) && "
                "(uVar28 = false, uVar12 << 1 < 0xff000001))\n"
                "      goto LAB_0008e460;\n"
                "      dfpaeabi_ord1(0x3cd67750,local_884);\n"
                "      if ((bool)uVar28) {\n"
                "        libstdcpp_ord992(0x4047f1e6,local_884);\n"
                "      }\n"
                "      if (!(bool)uVar28) {",
                "      if (((int)uVar12 > 0x4e6e6b28) && "
                "((uint)(uVar12 << 1) <= 0xff000000))\n"
                "      goto LAB_0008e460;\n"
                "      if ((!dfpaeabi_ord1(0x3cd67750,local_884)) ||\n"
                "          (!libstdcpp_ord992(0x4047f1e6,local_884))) {", 1)
            text = text.replace(
                "      dfpaeabi_ord1(0,local_890);\n"
                "      if ((!(bool)uVar28) || "
                "(libstdcpp_ord992(0x40490fdb,local_890), !(bool)uVar28)) {",
                "      if ((!dfpaeabi_ord1(0,local_890)) ||\n"
                "          (!libstdcpp_ord992(0x40490fdb,local_890))) {", 1)
            text = text.replace(
                "      dfpaeabi_ord1(0,uVar1);\n"
                "      if ((bool)uVar28) {\n"
                "        libstdcpp_ord992(0x40490fdb,uVar1);\n"
                "      }\n"
                "      if (!(bool)uVar28) {",
                "      if ((!dfpaeabi_ord1(0,uVar1)) ||\n"
                "          (!libstdcpp_ord992(0x40490fdb,uVar1))) {", 1)
            text = text.replace(
                "      iVar2 = iVar3;\n"
                "      if (iVar3 < 0x186a1) {\n"
                "        iVar2 = iVar14;\n"
                "      }\n"
                "      iVar15 = iVar2 + -100000;\n"
                "      bVar27 = iVar2 == 100000;\n"
                "      bVar26 = SBORROW4(iVar2,100000);\n"
                "      if (iVar2 < 0x186a1) {\n"
                "        bVar26 = SBORROW4(iVar14,iVar3);\n"
                "        iVar15 = iVar14 - iVar3;\n"
                "        bVar27 = iVar14 == iVar3;\n"
                "      }\n"
                "      if (!bVar27 && iVar15 < 0 == bVar26) {",
                "      if ((100000 < iVar3) || (100000 < iVar14) || "
                "(iVar3 < iVar14)) {", 1)
        if f.startswith("00092b70_"):
            # The mesh's format getter still takes the mesh object.
            text = text.replace(
                "uVar2 = (**(code **)(*piVar6 + 0xac))();",
                "uVar2 = (**(code **)(*piVar6 + 0xac))(piVar6);", 1)
            text = text.replace(
                "uVar2 = (**(code **)(*(int *)*param_1 + 0xac))();",
                "uVar2 = (**(code **)(*(int *)*param_1 + 0xac))"
                "((int *)*param_1);", 1)
            # The per-attribute copy receives the vertex count as a
            # sixth argument (ARM keeps it in the saved fp register).
            text = text.replace(
                "(**(code **)(*(int *)*param_1 + 0x4c))"
                "((int *)*param_1,iVar7,0,local_60,local_168,puVar5);",
                "(**(code **)(*(int *)*param_1 + 0x4c))"
                "((int *)*param_1,iVar7,0,local_60,local_168,puVar5);", 1)
            # The bounds/culling helper takes the vertex buffer, format,
            # vertex count, source bounds, and three output vectors.
            text = text.replace(
                "FUN_000620e4(local_60,local_168,puVar5,&local_44,auStack_178);",
                "FUN_000620e4(local_60,local_168,puVar5,&local_44,"
                "auStack_188,auStack_178,&local_18c);", 1)
        if f.startswith("0005c2fc_"):
            # Both virtual calls in the smart-pointer release helper pass
            # the held object as this.
            text = text.replace(
                "(**(code **)(*(int *)*param_1 + 0xc))();",
                "(**(code **)(*(int *)*param_1 + 0xc))(*param_1);", 1)
            text = text.replace(
                "(**(code **)(*piVar1 + 4))();",
                "(**(code **)(*piVar1 + 4))(piVar1);", 1)
        if f.startswith("0005e91c_"):
            # Mesh attribute copy helper: r0=mesh, r1=attribute index,
            # r2=0, r3=source, stack0=format, stack1=vertex count.
            text = text.replace(
                "void *FUN_0005e91c(int *param_1,undefined4 param_2,int param_3,"
                "undefined4 param_4,undefined4 param_5)",
                "void *FUN_0005e91c(int *param_1,undefined4 param_2,int param_3,"
                "undefined4 param_4,undefined4 param_5,undefined4 param_6)", 1)
            text = text.replace(
                "iVar1 = FUN_0006166c(param_1 + 0x1a);",
                "iVar1 = FUN_0006166c(param_1 + 0x1a,param_2);", 1)
            text = text.replace(
                "FUN_000617a4(param_5);\n"
                "    FUN_00061ee0(iStack_24,iStack_28,iVar1,param_4);",
                "iVar2 = FUN_000617a4(param_5);\n"
                "    FUN_00061ee0(iStack_24,iStack_28,iVar1,param_4,"
                "iVar2,param_5,param_6);", 1)
            text = text.replace("  int iVar1;\n", "  int iVar1;\n  int iVar2;\n", 1)
        if f.startswith("000bb3cc_"):
            # Constructor returns the newly allocated renderer object.
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("000614d8_"):
            # Bitfield initializer: ARM leaves r0 as the supplied object.
            text = text.replace("  return 0;", "  return param_1;", 1)
        if f.startswith("00081a10_"):
            # In-place constructor: ARM leaves r0 as the supplied object.
            text = text.replace("  return 0;", "  return param_1;", 1)
        if f.startswith("00063df4_"):
            # Descriptor constructor: ARM returns the base at iVar1-8.
            text = text.replace("  return 0;", "  return (void *)(iVar1 + -8);", 1)
        if f.startswith("000656f8_"):
            # The descriptor lookup takes the descriptor pointer in r0.
            text = text.replace("iVar1 = FUN_00065104();",
                                "iVar1 = FUN_00065104(param_1);", 1)
        if f.startswith("000d7794_"):
            # DAT_000d1020 is the no-op element constructor at 0xd1020;
            # the decompiler emitted its code bytes as a data pointer.
            text = text.replace("drtaeabi_ord146(iVar6,0x38,0,"
                                "DAT_000d1020,0,libpthread_ord12,libm_ord76)",
                                "drtaeabi_ord146(iVar6,0x38,0,"
                                "0,0,libpthread_ord12,libm_ord76)", 1)
        if f.startswith("000d3c44_"):
            # Vector element constructor: r0 is the destination element.
            text = text.replace("int FUN_000d3c44(void)",
                                "int FUN_000d3c44(int param_1)", 1)
            text = text.replace("iVar1 = FUN_00064dc4();",
                                "iVar1 = FUN_00064dc4(param_1);", 1)
        if f.startswith("000d4e1c_"):
            # Raw code builds a full AnimationItem at sp+4; the
            # decompiler spread it over local_bc/pcStack_b8/local_b4/
            # local_a0 at the top of the frame.  With the in-place
            # constructor that overwrites the argument slots.
            text = text.replace("  int *local_a0;\n",
                                "  int *local_a0;\n"
                                "  undefined4 auStack_temp [0x27];\n", 1)
            text = text.replace("FUN_000cd2a8(&local_bc)",
                                "FUN_000cd2a8(auStack_temp)")
            text = text.replace("local_bc = (code *)DAT_000efee8;",
                                "auStack_temp[0] = DAT_000efee8;")
            text = text.replace("local_a0", "(*(int **)(auStack_temp + 7))")
            text = text.replace("int *(*(int **)(auStack_temp + 7));",
                                "int *local_a0;")
            text = text.replace("dfpaeabi_ord40(local_b4,",
                                "dfpaeabi_ord40(auStack_temp[2],")
            text = text.replace("FUN_00064da0(&local_bc);",
                                "FUN_00064da0(auStack_temp);")
        if f.startswith("000cd0ac_"):
            # Same stack-temporary problem as FUN_000d5d20: the raw
            # shrink loop builds a full AnimationProperty at sp, but
            # the decompiler reused the outgoing-argument words.
            text = text.replace("  undefined1 auStack_98 [124];\n",
                                "  undefined1 auStack_98 [124];\n"
                                "  undefined1 auStack_temp [0x7c];\n", 1)
            text = text.replace("FUN_000ce750(&pcStack_114)",
                                "FUN_000ce750(auStack_temp)")
            text = text.replace("FUN_00064da0(&pcStack_114)",
                                "FUN_00064da0(auStack_temp)")
        if f.startswith("000d5d20_"):
            # The decompiler reused the 3-word outgoing-argument area as
            # a temporary AnimationProperty even though the raw code
            # gives it a full 0x7c-byte stack object at sp.  With the
            # in-place constructor this overwrote the host frame.
            text = text.replace("  undefined1 auStack_a0 [124];\n",
                                "  undefined1 auStack_a0 [124];\n"
                                "  undefined1 auStack_temp [0x7c];\n", 1)
            text = text.replace("FUN_000ce750(&puStack_198)",
                                "FUN_000ce750(auStack_temp)")
            text = text.replace("FUN_00064da0(&puStack_198)",
                                "FUN_00064da0(auStack_temp)")
        if f.startswith("000cd1e0_"):
            # AnimationItem copy constructor: in-place destination, source
            # in param_2, and r0 returns the destination.  Callers use
            # that return as the item for the vector append helper.
            text = text.replace("  return 0;\n}", "  return (void *)param_1;\n}", 1)
        if f.startswith("00012fb4_"):
            # Vector append helper: r0 is the vector, r1 the source
            # AnimationItem.  The decompiler dropped the second argument.
            text = text.replace("void *FUN_00012fb4(int *param_1)",
                                "void *FUN_00012fb4(int *param_1,int param_2)", 1)
            text = text.replace("FUN_000cd1e0(auStack_a4);",
                                "FUN_000cd1e0(auStack_a4,param_2);", 1)
        if f.startswith("000ce6ac_"):
            # Copy constructor returns its destination in r0; the
            # decompiler dropped the return, so callers passed NULL as
            # the source to the vector append helper.
            text = text.replace("  return 0;\n}", "  return (void *)param_1;\n}", 1)
        if f.startswith("000cd0ac_"):
            # Vector append helper: r0 is the vector and r1 the source
            # item.  The decompiler kept only the vector argument and
            # left the temporary copy constructor without a source.
            text = text.replace("void *FUN_000cd0ac(int param_1)",
                                "void *FUN_000cd0ac(int param_1,int param_2)", 1)
            text = text.replace("FUN_000ce6ac(auStack_98);",
                                "FUN_000ce6ac(auStack_98,param_2);", 1)
        if f.startswith("000127e0_"):
            # The resource lookup vfunc takes the manager (r0) and the
            # resource index (r1) that ARM kept from the function entry.
            text = text.replace(
                "(**(code **)(*(int *)DAT_00400088 + 0x70))();",
                "(**(code **)(*(int *)DAT_00400088 + 0x70))"
                "(DAT_00400088,param_2);", 1)
        if f.startswith("000133d4_"):
            # The whole animation-item is one stack object at sp+0xf4.
            # Ghidra split it into auStack_204 plus dozens of adjacent
            # locals; GCC does not preserve their order or adjacency.
            # Keep one backing array and address the fields through it.
            text = text.replace(
                "  undefined1 auStack_204 [8];\n  undefined1 auStack_1fc [12];",
                "  undefined1 auStack_204 [0xb0];", 1)
            text = text.replace(
                "  undefined1 auStack_204 [0xa0];",
                "  undefined1 auStack_204 [0xb0];", 1)
            text = text.replace(
                "  int *(*(int **)(auStack_204 + 0x1c));\n", "")
            text = text.replace(
                "FUN_000d5d20(auStack_1fc,",
                "FUN_000d5d20((int *)(auStack_204 + 8),")
            fields = [
                ("local_1f0", 0x14, False), ("local_1ec", 0x18, False),
                ("local_1e8", 0x1c, True), ("local_1e4", 0x20, False),
                ("uStack_1e0", 0x24, False), ("uStack_1dc", 0x28, False),
                ("uStack_1d8", 0x2c, False), ("uStack_1d4", 0x30, False),
                ("uStack_1d0", 0x34, False), ("local_1cc", 0x38, False),
                ("local_1c8", 0x3c, False), ("uStack_1c4", 0x40, False),
                ("uStack_1c0", 0x44, False), ("local_1bc", 0x48, False),
                ("local_1b8", 0x4c, False), ("local_1b4", 0x50, False),
                ("local_1b0", 0x54, False), ("local_1ac", 0x58, False),
                ("local_1a8", 0x5c, False), ("uStack_1a4", 0x60, False),
                ("uStack_1a0", 0x64, False), ("uStack_19c", 0x68, False),
                ("uStack_198", 0x6c, False), ("uStack_194", 0x70, False),
                ("local_190", 0x74, False), ("uStack_18c", 0x78, False),
                ("uStack_188", 0x7c, False), ("uStack_184", 0x80, False),
                ("uStack_180", 0x84, False), ("uStack_17c", 0x88, False),
                ("local_178", 0x8c, False), ("uStack_174", 0x90, False),
                ("uStack_170", 0x94, False), ("local_16c", 0x98, False),
                ("local_168", 0x9c, False), ("uStack_164", 0xa0, False),
                ("uStack_160", 0xa4, False), ("uStack_15c", 0xa8, False),
            ]
            for name, off, is_ptr in fields:
                text = re.sub(
                    r"(?m)^  (?:undefined4|int\s*\*)\s*%s;\n" % name,
                    "", text)
                cast = "int **" if is_ptr else "undefined4 *"
                repl = "(*(%s)(auStack_204 + 0x%x))" % (cast, off)
                text = re.sub(r"\b%s\b" % name, repl, text)
        if f.startswith("000cd2a8_"):
            # In-place animation-item constructor: r0 is the caller's
            # object.  The calloc-based FUN_00064d78 override made this
            # look like a no-arg factory, so callers that ignored the
            # return left their stack object uninitialised.
            text = text.replace("int FUN_000cd2a8(void)",
                                "int FUN_000cd2a8(int param_1)", 1)
            text = text.replace(
                "puVar1 = (undefined4 *)FUN_00064d78();",
                "puVar1 = (undefined4 *)param_1;", 1)
        if f.startswith("000ce750_"):
            # In-place animation-property constructor: r0 is the
            # caller's object.  Keeping it in place also lets the
            # __aeabi_vec_new3 callback initialise elements directly.
            text = text.replace("void *FUN_000ce750(void)",
                                "void *FUN_000ce750(int param_1)", 1)
            text = text.replace(
                "puVar1 = (undefined4 *)FUN_00064d78();",
                "puVar1 = (undefined4 *)param_1;", 1)
            # The decompiler dropped the object from the return value.
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("00064e38_"):
            # First pass only needs the encoded byte count, but the
            # decompiler passed the converter object as the output end
            # pointer.  Its address is below auStack_68, so the encoder
            # saw negative capacity and returned zero for every char.
            text = text.replace(
                "FUN_000676e4(auStack_48,auStack_68,auStack_48,"
                "&local_78,local_74);",
                "FUN_000676e4(auStack_48,auStack_68,auStack_68 + 32,"
                "&local_78,local_74);", 1)
        if f.startswith("0006cf34_"):
            # In-place user-property-set constructor: r0 is the object.
            text = text.replace("void *FUN_0006cf34(void)",
                                "void *FUN_0006cf34(undefined4 *param_1)", 1)
            text = text.replace(
                "puVar1 = (undefined4 *)FUN_00064d78();",
                "puVar1 = param_1;", 1)
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("000d188c_") or f.startswith("000cf638_") or \
           f.startswith("000cf7bc_") or f.startswith("000cfa68_") or \
           f.startswith("000d17f8_") or f.startswith("000d1958_"):
            # Descriptor copy constructor: r0 is the destination and r1
            # the source, both dropped by the decompiler.
            text = text.replace("iVar1 = FUN_00064fcc();",
                                "iVar1 = FUN_00064fcc(param_1,param_2);", 1)
        if f.startswith("000d3d10_") or f.startswith("000d39a0_") or \
           f.startswith("000d3aac_"):
            # Vector element constructors: r0 is the destination element.
            text = text.replace("int FUN_000d3d10(void)",
                                "int FUN_000d3d10(int param_1)", 1)
            text = text.replace("int FUN_000d39a0(void)",
                                "int FUN_000d39a0(int param_1)", 1)
            text = text.replace("int FUN_000d3aac(void)",
                                "int FUN_000d3aac(int param_1)", 1)
            text = text.replace("iVar1 = FUN_00064dc4();",
                                "iVar1 = FUN_00064dc4(param_1);", 1)
        if f.startswith("00062968_"):
            # The object base is supplied by the caller in r0.
            text = text.replace("void *FUN_00062968(void)",
                                "void *FUN_00062968(int param_1)", 1)
            text = text.replace("iVar1 = FUN_00064dc4();",
                                "iVar1 = FUN_00064dc4(param_1);", 1)
            text = text.replace("  return 0;\n}",
                                "  return (void *)(iVar1 + -8);\n}", 1)
        if f.startswith("000671f0_thunk_FUN_00062968"):
            # Tail branch to FUN_00062968: forward the caller's r0.
            text = text.replace("void *thunk_FUN_00062968(void)",
                                "void *thunk_FUN_00062968(int param_1)", 1)
            text = text.replace("iVar1 = FUN_00064dc4();",
                                "iVar1 = FUN_00064dc4(param_1);", 1)
            text = text.replace("  return 0;\n}",
                                "  return (void *)(iVar1 + -8);\n}", 1)
        if f.startswith("00062bd8_") or f.startswith("00062ddc_"):
            # The first parameter is the object base passed in r0.
            text = text.replace("iVar1 = FUN_00064dc4();",
                                "iVar1 = FUN_00064dc4(param_1);", 1)
        if f.startswith("000914c8_"):
            # DAT_000d1b30 is a no-op element constructor (bx lr).
            text = text.replace(
                "drtaeabi_ord146(iVar9,0x10,0,DAT_000d1b30,0)",
                "drtaeabi_ord146(iVar9,0x10,0,0,0)", 1)
        if f.startswith("00091ccc_"):
            # The first growable-vector helper call still takes its
            # destination and the stream object.
            text = text.replace("    FUN_00091834();\n",
                                "    FUN_00091834(&local_30,param_2);\n", 1)
        if f.startswith("000920d8_"):
            # The raw code compares the type against the constants
            # 0xf4000 and 0xf3fff.  Ghidra turned those into addresses
            # of undefined globals, which link as zero.
            text = text.replace("&UNK_000f4000", "(undefined *)0xf4000")
            text = text.replace("&UNK_000f3fff", "(undefined *)0xf3fff")
        # 0xf13f0 is a vtable in the code section, not a function.  The
        # decompiler emitted its address as a function pointer, so the
        # objects pointed at host code instead of the table.
        text = text.replace("*puVar2 = FUN_000f13f0;",
                            "*puVar2 = (undefined4)&PTR_FUN_000f13f0;")
        text = text.replace("*piVar3 = (int)FUN_000f13f0;",
                            "*piVar3 = (int)&PTR_FUN_000f13f0;")
        text = text.replace("*param_1 = FUN_000f13f0;",
                            "*param_1 = (undefined4)&PTR_FUN_000f13f0;")
        if f.startswith("0005f754_"):
            # In-place constructor: ARM returns the object pointer in r0.
            text = text.replace("  *puVar1 = &PTR_LAB_000f0fd0;\n"
                                "  return 0;",
                                "  *puVar1 = &PTR_LAB_000f0fd0;\n"
                                "  return puVar1;", 1)
        if f.startswith("0005c368_"):
            # In-place scene-node constructor.  r0 is the destination and
            # the base pointer is returned after constructing +0x68.
            text = text.replace("void *FUN_0005c368(void)",
                                "void *FUN_0005c368(undefined4 param_1)", 1)
            text = text.replace("puVar1 = (undefined4 *)FUN_0005f754();",
                                "puVar1 = (undefined4 *)FUN_0005f754(param_1);", 1)
            text = text.replace("  *(undefined1 *)(iVar2 + 8) = 0;\n"
                                "  return 0;",
                                "  *(undefined1 *)(iVar2 + 8) = 0;\n"
                                "  return puVar1;", 1)
        if f.startswith("0007c428_"):
            # r0 carries the allocated node into its base constructor.
            text = text.replace("puVar1 = (undefined4 *)FUN_0005c368();",
                                "puVar1 = (undefined4 *)FUN_0005c368(param_1);", 1)
        if f.startswith("0007a570_"):
            # Mesh factory: r0..r3 plus two stack arguments from
            # FUN_00092b70 (mesh manager, primitive type, vertex data,
            # vertex count, face count, and a trailing value).
            text = text.replace(
                "void *FUN_0007a570(undefined4 param_1,undefined4 param_2,undefined4 param_3)",
                "void *FUN_0007a570(undefined4 param_1,undefined4 param_2,"
                "undefined4 param_3,undefined4 param_4,undefined4 param_5,"
                "undefined4 param_6)", 1)
            text = text.replace(
                "FUN_0007c428(iVar1,param_1,param_2,param_3);",
                "FUN_0007c428(iVar1,param_1,param_2,param_3,param_4,param_5);",
                1)
            text = text.replace("    return 0;\n  }\n  return 0;",
                                "    return (void *)iVar1;\n  }\n  return 0;", 1)
        if f.startswith("000cf9d4_"):
            # Descriptor copy constructor: ARM passes r0=dst, r1=src.
            # The decompiler dropped both arguments.
            text = text.replace("iVar1 = FUN_00064fcc();",
                                "iVar1 = (int)FUN_00064fcc(param_1,param_2);", 1)
        if f.startswith("0006ceb0_"):
            # Tail call to the inner object's vtable +0x14: r0 stays the
            # output descriptor, r1 becomes the inner object.
            text = text.replace(
                "(**(code **)(**(int **)(param_2 + 8) + 0x14))();",
                "return ((void *(*)(undefined4,int *))"
                "(**(code **)(**(int **)(param_2 + 8) + 0x14)))"
                "(param_1,*(int **)(param_2 + 8));", 1)
        if f.startswith("00065f98_"):
            # ARM passes the combined descriptor length in r0.
            text = text.replace("FUN_00067188();",
                                "FUN_00067188(iVar1 + iVar2);", 1)
        if f.startswith("00009714_"):
            # ARM passes the sound descriptor in r1 to the stream ctor.
            text = text.replace("FUN_00069cc8(auStack_7c);",
                                "FUN_00069cc8(auStack_7c,param_2);", 1)
        if f.startswith("0003b8a4_"):
            # ARM keeps r0 from FUN_00009230 as the argument to FUN_00009f1c.
            text = text.replace("  FUN_00009230();\n  FUN_00009f1c();",
                                "  FUN_00009f1c(FUN_00009230());", 1)
            text = text.replace(
                "(**(code **)(**(int **)(*(int *)(param_1 + 8) + 0x158) + 0x18))();",
                "(**(code **)(**(int **)(*(int *)(param_1 + 8) + 0x158) + 0x18))"
                "(*(int **)(*(int *)(param_1 + 8) + 0x158));", 1)
            text = text.replace(
                "(**(code **)(**(int **)(*(int *)(param_1 + 8) + 0x140) + 0x18))();",
                "(**(code **)(**(int **)(*(int *)(param_1 + 8) + 0x140) + 0x18))"
                "(*(int **)(*(int *)(param_1 + 8) + 0x140));", 1)
        if f.startswith("0000a5d0_"):
            # Tail wrapper: forwards r0/r1/r2 and supplies r3=0.
            text = text.replace("void *FUN_0000a5d0(void)",
                                "void *FUN_0000a5d0(int param_1,undefined4 param_2,"
                                "undefined4 param_3)", 1)
            text = text.replace("  FUN_0000a390();",
                                "  FUN_0000a390(param_1,param_2,param_3,0);", 1)
        if f.startswith("0001b6ac_"):
            # The two empty strings are inline text blobs at 0x1b78c;
            # DAT_0001b78c above is the generated pointer variable and
            # is not what the ARM passes here.
            text = text.replace("DAT_0001b78c",
                                "(char *)(g_text_data + 79756)")
            text = text.replace("char *local_34 [5];\n  undefined4 uStack_20;",
                                "char *local_34[6];")
            text = text.replace("uStack_20 = 0;", "local_34[5] = 0;", 1)
        if f.startswith("000d7474_"):
            # The vector's constructor is the tiny bx-lr helper at
            # 0xd0ed8; DAT_000d0ed8 is its literal-pool address, not a
            # callable data pointer.
            text = text.replace(
                "drtaeabi_ord146(iVar4,0x80,0,DAT_000d0ed8,0)",
                "drtaeabi_ord146(iVar4,0x80,0,"
                "(void (*)(void *))port_animation_frame_ctor,0)", 1)
            text = "extern void port_animation_frame_ctor(void *);\n" + text
        if f.startswith("00085668_"):
            # The two animation parameter blocks are contiguous ten-word
            # records.  Keep them as arrays so d6fa4 sees the same layout
            # as the ARM stack object.
            text = text.replace(
                "  undefined4 local_74;\n"
                "  undefined4 uStack_70;\n"
                "  undefined4 uStack_6c;\n"
                "  undefined4 uStack_68;\n"
                "  undefined4 uStack_64;\n"
                "  undefined4 uStack_60;\n"
                "  undefined4 uStack_5c;\n"
                "  undefined4 local_58;\n"
                "  undefined4 local_54;\n"
                "  undefined4 local_50;\n"
                "  undefined4 local_4c;\n"
                "  undefined4 uStack_48;\n"
                "  undefined4 uStack_44;\n"
                "  undefined4 uStack_40;\n"
                "  undefined4 uStack_3c;\n"
                "  undefined4 uStack_38;\n"
                "  undefined4 uStack_34;\n"
                "  undefined4 local_30;\n"
                "  undefined4 local_2c;\n"
                "  undefined4 local_28;",
                "  undefined4 local_74[10];\n"
                "  undefined4 local_4c[10];\n"
                "  int iVar7;")
            text = text.replace(
                "  local_4c = 0;\n"
                "  uStack_48 = 0;\n"
                "  uStack_44 = 0;\n"
                "  uStack_40 = 0;\n"
                "  uStack_3c = 0;\n"
                "  uStack_38 = 0;\n"
                "  uStack_34 = 0;\n"
                "  local_28 = 0;\n"
                "  local_2c = 0;\n"
                "  local_30 = 0;",
                "  for (iVar7 = 0; iVar7 < 10; iVar7 = iVar7 + 1) {\n"
                "    local_4c[iVar7] = 0;\n"
                "  }")
            text = text.replace("&local_4c)", "&local_4c[0])", 1)
            text = text.replace("libm_ord76(local_30)", "libm_ord76(local_4c[7])", 1)
            text = text.replace(
                "  local_74 = 0;\n"
                "  uStack_70 = 0;\n"
                "  uStack_6c = 0;\n"
                "  uStack_68 = 0;\n"
                "  uStack_64 = 0;\n"
                "  uStack_60 = 0;\n"
                "  uStack_5c = 0;\n"
                "  local_50 = 0;\n"
                "  local_54 = 0;\n"
                "  local_58 = 0;",
                "  for (iVar7 = 0; iVar7 < 10; iVar7 = iVar7 + 1) {\n"
                "    local_74[iVar7] = 0;\n"
                "  }")
            text = text.replace("&local_74)", "&local_74[0])", 1)
            text = text.replace("libm_ord76(local_58)", "libm_ord76(local_74[7])", 1)
        if f.startswith("00085918_"):
            # FUN_00085668 takes the particle system descriptor.
            text = text.replace("  FUN_00085668();",
                                "  FUN_00085668(param_1);", 1)
            text = text.replace(
                "  undefined4 local_34;\n"
                "  undefined4 uStack_30;\n"
                "  undefined4 uStack_2c;\n"
                "  undefined4 uStack_28;\n"
                "  undefined4 uStack_24;\n"
                "  undefined4 local_20;\n"
                "  undefined4 uStack_1c;\n"
                "  undefined4 local_18;\n"
                "  undefined4 local_14;\n"
                "  undefined4 local_10;",
                "  undefined4 local_34[10];\n"
                "  int iVar2;")
            text = text.replace(
                "  local_34 = 0;\n"
                "  uStack_30 = 0;\n"
                "  uStack_2c = 0;\n"
                "  uStack_28 = 0;\n"
                "  uStack_24 = 0;\n"
                "  local_20 = 0;\n"
                "  uStack_1c = 0;\n"
                "  local_18 = 0;\n"
                "  local_14 = 0;\n"
                "  local_10 = 0;",
                "  for (iVar2 = 0; iVar2 < 10; iVar2 = iVar2 + 1) {\n"
                "    local_34[iVar2] = 0;\n"
                "  }")
            text = text.replace("&local_34)", "&local_34[0])", 1)
            text = text.replace("libm_ord76(local_18)", "libm_ord76(local_34[7])", 1)
        if f.startswith("0007d904_"):
            # The BASEMAP check is a two-argument strcmp; the decompiler
            # dropped the shader name.
            text = text.replace('thunk_EXT_FUN_0000015e("BASEMAP")',
                                'thunk_EXT_FUN_0000015e("BASEMAP",param_2)', 1)
        if f.startswith("0007a934_"):
            # The N3D texture loader receives the source descriptor in
            # r1; the decompiler dropped it from the copy constructor.
            text = text.replace(
                "int * FUN_0007a934(int *param_1)",
                "int * FUN_0007a934(int *param_1,undefined4 param_2)", 1)
            text = text.replace("FUN_00064fcc(auStack_2c);",
                                "FUN_00064fcc(auStack_2c,param_2);", 1)
        if f.startswith("0007ac34_"):
            # FUN_0006b438 builds a Path object (six words plus a
            # 500-byte path buffer); the decompiler kept only 12 bytes.
            # local_21c is really Path[3], the normalized path pointer
            # passed to the descriptor constructor.
            text = text.replace("undefined1 auStack_228 [12];",
                                "undefined1 auStack_228 [524];", 1)
            text = text.replace(
                "FUN_00064dd0(auStack_22c,local_21c);",
                "FUN_00064dd0(auStack_22c,"
                "*(undefined4 *)(auStack_228 + 0xc));", 1)
            # The shader-template lookup receives its name descriptor in
            # r1; the path conversion call lost that argument.
            text = text.replace("FUN_0006b438(auStack_228);",
                                "FUN_0006b438(auStack_228,param_2);", 1)
            # The template object's virtual getters need their this pointer.
            text = text.replace(
                "uVar1 = (**(code **)(**(int **)(*(int *)(param_1 + 0x44) + iVar6 * 4) + 0x74))();",
                "uVar1 = (**(code **)(**(int **)(*(int *)(param_1 + 0x44) + iVar6 * 4) + 0x74))"
                "(*(int **)(*(int *)(param_1 + 0x44) + iVar6 * 4));")
            text = text.replace(
                "uVar2 = (**(code **)(**(int **)(*(int *)(param_1 + 0x44) + iVar6 * 4) + 0x78))();",
                "uVar2 = (**(code **)(**(int **)(*(int *)(param_1 + 0x44) + iVar6 * 4) + 0x78))"
                "(*(int **)(*(int *)(param_1 + 0x44) + iVar6 * 4));")
            text = text.replace(
                "uVar1 = (**(code **)(*local_1c + 0x14))();",
                "uVar1 = (**(code **)(*local_1c + 0x14))(local_1c);")
        if f.startswith("0007eb30_"):
            # The flattened constructor body reassigns the base vtable
            # for each nested subobject.  The object returned to the
            # caller is the f1420-based resource cache; keep that vtable
            # so +0x14 dispatches to FUN_0007f330 (load), not a nested
            # subobject's deleting destructor.
            # The decompiler also folded a nested subobject's field
            # initialisation back onto the parent.  +0xc holds the
            # texture service passed in r1 (stored above at iVar2+4);
            # zeroing it here detached every resource cache from its
            # file/texture backend.
            text = text.replace("  puVar1[3] = 0;\n", "")
            # The same stale flattened block addresses the parent object
            # through iVar3 and writes zero to what is actually +0xc.
            text = text.replace(
                "  *(undefined4 *)(iVar3 + -0x14) = 0;\n", "")
            for v in ("DAT_000f1690", "DAT_000f16a0", "DAT_000f16b0"):
                text = text.replace("  *puVar1 = %s;\n" % v, "", 1)
            text = text.replace(
                "  puVar1[8] = 0;\n  return (undefined4 *)param_1;",
                "  puVar1[8] = 0;\n  *puVar1 = (undefined4 *)&PTR_FUN_000f1420;\n"
                "  return (undefined4 *)param_1;", 1)
        if f.startswith("0006aef0_"):
            # The implementation's deleting destructor lives at
            # 0xd0adc, which is not a corpus symbol; dispatch through
            # the raw vtable word would jump to the unrelocated RVA.
            text = text.replace(
                "(**(code **)(*piVar1 + 4))();",
                "FUN_000d0adc(piVar1);", 1)
            if "FUN_000d0adc" in text and "extern void FUN_000d0adc" not in text:
                text = text.replace(
                    '#include "legacy.h"',
                    '#include "legacy.h"\nextern void FUN_000d0adc(void *);', 1)
        if f.startswith("00064d78_"):
            # Constructors return this; the "return 0" is not what ARM
            # leaves in r0.
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("0006aaa8_"):
            # Two objects are involved: the small FindFile value the
            # caller owns and the large implementation block.  The
            # decompiler aliased both to param_1.
            text = text.replace(
                "  undefined4 *puVar5;\n",
                "  undefined4 *puVar5;\n  undefined4 *impl;\n", 1)
            text = text.replace(
                "    puVar5 = (undefined4 *)param_1;\n"
                "    *puVar5 = DAT_000f127c;\n",
                "    impl = (undefined4 *)iVar4;\n"
                "    *impl = DAT_000f127c;\n"
                "    impl[1] = 0;\n", 1)
            text = text.replace(
                "    puVar5 = (undefined4 *)FUN_00064d78(iVar4);\n"
                "    *puVar5 = &DAT_000f127c;\n",
                "    impl = (undefined4 *)iVar4;\n"
                "    *impl = DAT_000f127c;\n"
                "    impl[1] = 0;\n", 1)
            text = text.replace(
                "    puVar5 = (undefined4 *)FUN_00064d78();\n"
                "    *puVar5 = DAT_000f127c;\n",
                "    impl = (undefined4 *)iVar4;\n"
                "    *impl = DAT_000f127c;\n"
                "    impl[1] = 0;\n", 1)
            text = text.replace(
                "    puVar5 = (undefined4 *)FUN_00064d78(iVar4);\n"
                "    impl = puVar5;\n"
                "    *impl = DAT_000f127c;\n",
                "    impl = (undefined4 *)iVar4;\n"
                "    *impl = DAT_000f127c;\n"
                "    impl[1] = 0;\n", 1)
            text = text.replace(
                "FUN_00064fcc(puVar5 + 2,auStack_34)",
                "FUN_00064fcc(impl + 2,auStack_34)", 1)
        if f.startswith("000cfd58_"):
            # Entry-count call is made on the file-manager wrapper.
            text = text.replace(
                "(**(code **)(**(int **)(param_1 + 0x330) + 0x28))();",
                "(**(code **)(**(int **)(param_1 + 0x330) + 0x28))"
                "(*(int **)(param_1 + 0x330));", 1)
        if f.startswith("000cfafc_"):
            # Entry-count call is made on the file-manager wrapper.
            text = text.replace(
                "iVar1 = (**(code **)(**(int **)(param_1 + 0x330) + 0x28))();",
                "iVar1 = (**(code **)(**(int **)(param_1 + 0x330) + 0x28))"
                "(*(int **)(param_1 + 0x330));", 1)
        if f.startswith("000d0308_"):
            # Same wrapper receiver in the iterator's count call.
            text = text.replace(
                "iVar1 = (**(code **)(**(int **)(param_1 + 0x330) + 0x28))();",
                "iVar1 = (**(code **)(**(int **)(param_1 + 0x330) + 0x28))"
                "(*(int **)(param_1 + 0x330));", 1)
        if f.startswith("000d01ac_"):
            # Directory-search calls pass the file-manager wrapper as
            # this and the path in param_2; the corpus dropped both.
            text = text.replace(
                "void *FUN_000d01ac(int param_1)",
                "void *FUN_000d01ac(int param_1,int param_2)", 1)
            text = text.replace(
                "(**(code **)(**(int **)(param_1 + 0x330) + 0x14))();",
                "(**(code **)(**(int **)(param_1 + 0x330) + 0x14))"
                "(*(int **)(param_1 + 0x330),param_2);", 1)
            text = text.replace(
                "(**(code **)(**(int **)(param_1 + 0x330) + 0x28))();",
                "(**(code **)(**(int **)(param_1 + 0x330) + 0x28))"
                "(*(int **)(param_1 + 0x330));", 1)
        if f.startswith("000d98e8_"):
            # Append-to-vector: the descriptor to copy is param_2 and
            # is already in r1 when the copy constructor is called.
            text = text.replace(
                "void *FUN_000d98e8(int *param_1)",
                "void *FUN_000d98e8(int *param_1,int *param_2)", 1)
            text = text.replace(
                "FUN_00064fcc(auStack_1c);",
                "FUN_00064fcc((int *)auStack_1c,param_2);", 1)
        if f.startswith("0006aaa8_"):
            # The IFileManager call passes the manager object as this;
            # the corpus dropped it.
            text = text.replace(
                "uVar6 = (**(code **)(**(int **)(iVar4 + 0x20c) + 0x18))();",
                "uVar6 = (**(code **)(**(int **)(iVar4 + 0x20c) + 0x18))"
                "(*(undefined4 *)(iVar4 + 0x20c));", 1)
        if f.startswith("00050868_"):
            # In-place constructor: ARM returns the object base held
            # in r0 after the last member is initialised.
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("0003b8a4_LoadingScreenScene__vfunc_6"):
            # The menu item calls pass the local string descriptor as
            # the seventh argument; the decompiler dropped it after
            # storing it in local_38.
            for sel in ("0x71", "0x72", "0xc"):
                text = text.replace(
                    ",%s,1,0,\n                                 0xffffffff);"
                    % sel,
                    ",%s,1,0,\n                                 0xffffffff,local_38);"
                    % sel, 1)
            text = text.replace(
                "  iVar1 = FUN_00065104();",
                "  iVar1 = FUN_00065104((int *)uVar4);", 1)
            # ARM leaves r0 from FUN_0005c018 in place as the argument to
            # FUN_0001b6ac; the decompiler emitted a no-arg call.
            text = text.replace(
                "  FUN_0001b6ac();",
                "  FUN_0001b6ac(FUN_0005c018());", 1)
        if f.startswith("000671f4_"):
            # Copy constructor builds its result in the caller's
            # destination buffer; the decompiler dropped both args.
            text = text.replace(
                "int FUN_000671f4(undefined4 param_1,int param_2)",
                "int FUN_000671f4(int *param_1,int param_2)", 1)
            text = text.replace(
                "  iVar1 = FUN_00064fcc();",
                "  iVar1 = (int)FUN_00064fcc(param_1,(int *)param_2);", 1)
        if f.startswith("0006ce70_") or f.startswith("0006bb50_thunk_FUN_0006ce70"):
            # Skip/seek-forward: the decompiler dropped the offset and
            # the underlying stream argument from the vtable call.
            text = text.replace(
                "(int param_1)\n",
                "(int param_1,int param_2)\n", 1)
            text = text.replace(
                "iVar1 = (**(code **)(**(int **)(param_1 + 8) + 0xc))();",
                "iVar1 = (**(code **)(**(int **)(param_1 + 8) + 0xc))"
                "(*(int **)(param_1 + 8),param_2);", 1)
        if f.startswith("0006c0cc_"):
            # Big-endian 32-bit reader.  The decompiler turned the
            # in-place byte swap into pointer arithmetic before the
            # local.
            text = text.replace(
                "  puVar3 = (undefined4 *)&stack0xfffffffc;\n"
                "  puVar2 = &local_8;\n"
                "  while( true ) {\n"
                "    bVar4 = puVar2 != puVar3;\n"
                "    if (bVar4) {\n"
                "      puVar3 = (undefined4 *)((int)puVar3 + -1);\n"
                "    }\n"
                "    if (!bVar4 || puVar3 == puVar2) break;\n"
                "    uVar1 = *(undefined1 *)puVar2;\n"
                "    *(undefined1 *)puVar2 = *(undefined1 *)puVar3;\n"
                "    *(undefined1 *)puVar3 = uVar1;\n"
                "    puVar2 = (undefined4 *)((int)puVar2 + 1);\n"
                "  }\n"
                "  return local_8;\n",
                "  return __builtin_bswap32(local_8);\n", 1)
        if f.startswith("000673cc_"):
            # In-place stream/decoder constructor; missing base call and
            # returns the object in r0 like the other ctors.
            text = text.replace(
                "  puVar1 = (undefined4 *)param_1;\n"
                "  *puVar1 = &PTR_LAB_000f1668;",
                "  FUN_00064d78((undefined4 *)param_1);\n"
                "  puVar1 = (undefined4 *)param_1;\n"
                "  *puVar1 = &PTR_LAB_000f1668;", 1)
            text = text.replace("      return 0;", "      return (void *)param_1;")
            text = text.replace("  return 0;\n}", "  return (void *)param_1;\n}", 1)
        if f.startswith("000cee40_"):
            # Vector element constructor: the decompiler dropped the
            # element argument from the in-place calls.
            text = text.replace(
                "int FUN_000cee40(void)\n"
                "\n"
                "{\n"
                "  int iVar1;\n"
                "  \n"
                "  iVar1 = FUN_00064dc4();\n"
                "  iVar1 = FUN_00064dc4(iVar1 + 4);\n"
                "  *(undefined4 *)(iVar1 + 4) = 0xffffffff;\n"
                "  iVar1 = FUN_00064dc4(iVar1 + 8);\n"
                "  return iVar1 + -0xc;\n"
                "}\n",
                "int FUN_000cee40(int *param_1)\n"
                "\n"
                "{\n"
                "  FUN_00064dc4(param_1);\n"
                "  FUN_00064dc4(param_1 + 1);\n"
                "  param_1[2] = -1;\n"
                "  FUN_00064dc4(param_1 + 3);\n"
                "  return (int)param_1;\n"
                "}\n", 1)
        if f.startswith("000d60c8_"):
            # The 16-byte temporary descriptor was split into four locals
            # accessed via pointer arithmetic.  GCC may place them
            # non-contiguously, so the loop re-fill read stale stack.
            text = text.replace(
                "  undefined1 auStack_34 [4];\n"
                "  undefined1 auStack_30 [4];\n"
                "  undefined4 local_2c;\n"
                "  undefined1 auStack_28 [4];\n",
                "  undefined4 auStack_34 [4];\n", 1)
            text = text.replace(
                "FUN_00065070(iVar6 + 4,auStack_30);",
                "FUN_00065070(iVar6 + 4,auStack_34 + 1);", 1)
            text = text.replace(
                "*(undefined4 *)(iVar6 + 8) = local_2c;",
                "*(undefined4 *)(iVar6 + 8) = auStack_34[2];", 1)
            text = text.replace(
                "FUN_00065070(iVar6 + 0xc,auStack_28);",
                "FUN_00065070(iVar6 + 0xc,auStack_34 + 3);", 1)
            text = text.replace(
                "iVar1 = FUN_00065020(auStack_28);",
                "iVar1 = FUN_00065020(auStack_34 + 3);", 1)
            text = text.replace(
                "  code *pcStack_44;\n"
                "  code *pcStack_40;\n"
                "  undefined1 auStack_38 [4];\n"
                "  undefined4 auStack_34 [4];\n",
                "  undefined4 pcStack_44 [4];\n"
                "  undefined4 auStack_34 [4];\n", 1)
            text = text.replace(
                "pcStack_44 = libpthread_ord12;",
                "pcStack_44[0] = (undefined4)libpthread_ord12;", 1)
            text = text.replace(
                "pcStack_40 = libm_ord76;",
                "pcStack_44[1] = (undefined4)libm_ord76;", 1)
            text = text.replace(
                "FUN_00065020(auStack_38)",
                "FUN_00065020((int *)pcStack_44 + 3)", 2)
        if f.startswith("000511dc_"):
            # The stream wrapper is larger than the decompiler's 8-byte
            # stack slot, and its +8 field was split into a separate
            # uninitialised local.  Read the field from the wrapper.
            text = text.replace("undefined1 auStack_70 [8];",
                                "undefined1 auStack_70 [0x18];", 1)
            text = text.replace(
                "FUN_0006a300(auStack_58,local_68,uVar7);",
                "FUN_0006a300(auStack_58,*(undefined4 *)(auStack_70 + 8),uVar7);", 1)
            text = text.replace(
                "  undefined1 auStack_34 [12];\n"
                "  undefined1 auStack_28 [4];\n",
                "  undefined4 auStack_34 [4];\n", 1)
            text = text.replace(
                "  iVar3 = FUN_00065020(auStack_28);\n"
                "  iVar3 = FUN_00065020(iVar3 + -8);\n"
                "  FUN_00065020(iVar3 + -4);\n",
                "  FUN_00065020(auStack_34 + 3);\n"
                "  FUN_00065020(auStack_34 + 1);\n"
                "  FUN_00065020(auStack_34);\n", 1)
        if f.startswith("0006c19c_"):
            # Reads a big-endian 16-bit value.  The decompiler turned the
            # ARM byte-swap loop into pointer arithmetic on stack shorts.
            if "unsigned char b[2];" not in text:
                head = text.split("{", 1)[0]
                text = (head +
                        "{\n"
                        "  unsigned char b[2];\n"
                        "  (**(code **)(*param_1 + 0x18))(param_1,b,2);\n"
                        "  return (short)((b[0] << 8) | b[1]);\n"
                        "}\n")
        if f.startswith("0006ce48_"):
            # Advances the stream position, forwards the caller's buffer
            # and count to the stream's read method, and returns the
            # underlying read count.
            text = text.replace(
                "void *FUN_0006ce48(int param_1)",
                "void *FUN_0006ce48(int param_1,undefined4 param_2,int param_3)", 1)
            text = text.replace(
                "iVar1 = (**(code **)(**(int **)(param_1 + 8) + 8))();",
                "iVar1 = (**(code **)(**(int **)(param_1 + 8) + 8))"
                "(*(int *)(param_1 + 8),param_2,param_3);", 1)
            text = text.replace("  return 0;\n}", "  return (void *)iVar1;\n}", 1)
        if f.startswith("0006bb64_"):
            # Tail-call thunk forwarding the stream, buffer and count.
            text = text.replace("void *thunk_FUN_0006ce48(void)",
                                "void *thunk_FUN_0006ce48(int param_1,undefined4 param_2,int param_3)", 1)
            text = text.replace("FUN_0006ce48();",
                                "FUN_0006ce48(param_1,param_2,param_3);", 1)
        if f.startswith("0006bb78_"):
            # The helper receives the stream object in r0 and forwards
            # the caller's buffer and count.
            text = text.replace("FUN_0006ce48(param_1);",
                                "FUN_0006ce48(param_1,param_2,param_3);", 1)
            text = text.replace("iVar1 = FUN_0006ce48();",
                                "iVar1 = (int)FUN_0006ce48(param_1,param_2,param_3);", 1)
        if f.startswith("0006bc34_"):
            # The helper receives the stream object at -0x10 and forwards
            # the caller's buffer and count.
            text = text.replace("iVar1 = FUN_0006ce48(piVar4);",
                                "iVar1 = (int)FUN_0006ce48(piVar4,param_2,param_3);", 1)
        if f.startswith("0006bac0_"):
            # In-place constructor: it and its base ctor both receive the
            # caller's object, which is handed back in r0.
            text = text.replace("void *FUN_0006bac0(void)",
                                "void *FUN_0006bac0(int param_1,int param_2)", 1)
            text = text.replace(
                "puVar1 = (undefined4 *)FUN_0006ce24();",
                "puVar1 = (undefined4 *)param_1;\n"
                "  FUN_0006ce24(param_1,param_2);", 1)
            text = text.replace("  return 0;\n}", "  return puVar1;\n}", 1)
        if f.startswith("00090e60_"):
            # In-place constructor; the decompiler dropped both args and
            # mistook the base-call result for an allocation.
            text = text.replace(
                "int * FUN_00090e60(void)",
                "int * FUN_00090e60(int param_1,int param_2)", 1)
            text = text.replace(
                "piVar1 = (int *)FUN_0006bac0();",
                "piVar1 = (int *)FUN_0006bac0(param_1,param_2);", 1)
        if f.startswith("0003b8a4_"):
            # The popup-scene vtable method receives the popup object in
            # r0; the decompiler emitted the call with no argument.
            text = text.replace(
                "(**(code **)(**(int **)(*(int *)(param_1 + 8) + 0x14c) + 0x18))();",
                "{\n"
                "        int popup = *(int *)(*(int *)(param_1 + 8) + 0x14c);\n"
                "        (**(code **)(*(int *)popup + 0x18))(popup);\n"
                "      }", 1)
        if f.startswith("0004e37c_"):
            # The queued-scene vtable method receives the scene object
            # in r0; the decompiler emitted the call with no argument.
            text = text.replace(
                "(**(code **)(**(int **)(*(int *)(param_1 + 0x80) + iVar3 * 4) + 0x18))();",
                "{\n"
                "        int *queued = *(int **)(*(int *)(param_1 + 0x80) + iVar3 * 4);\n"
                "        (**(code **)(*queued + 0x18))(queued);\n"
                "      }", 1)
        if f.startswith("0005a3a4_"):
            # SysNGI's constructor hands back the object in r0.  The
            # decompiler typed the return but left the body returning 0.
            text = text.replace("  return 0;\n}", "  return param_1;\n}", 1)
        if f.startswith("0005c074_"):
            # FUN_0005c074 is itself an in-place constructor: it hands
            # the caller's r0 straight to FUN_00064dc4, then fills it
            # in.  The decompiler dropped the parameter.
            text = text.replace("int FUN_0005c074(void)",
                                "int FUN_0005c074(int param_1)", 1)
            text = text.replace(
                "iVar1 = FUN_00064dc4();",
                "iVar1 = FUN_00064dc4(param_1);", 1)

        if passes_own:
            # The first parameter is the object.
            pm = re.search(r"^\w[\w ]*\**\s*\w+\s*\(([^,)]*)", text, re.M)
            if pm:
                ids = re.findall(r"[A-Za-z_]\w*", pm.group(1))
                param = ids[-1] if ids else None
            else:
                param = None
            if param in (None, "void"):
                # The function takes no parameter, so the object it
                # passes on is the caller's own - repairing that needs
                # the call chain repaired too.
                param = None
            if param:
                text = CALL.sub(
                    lambda mm: "= (undefined4 *)%s;" % param, text)
                text = text.replace("= FUN_00064dc4();",
                                    "= FUN_00064dc4(%s);" % param)
                fixed += 1
        # IResources::vfunc_37/38 are plain field accessors.  The
        # decompiler emitted their calls without the object argument.
        text = text.replace(
            "(**(code **)(*(int *)DAT_00400088 + 0x94))()",
            "(**(code **)(*(int *)DAT_00400088 + 0x94))(DAT_00400088)")
        text = text.replace(
            "(**(code **)(*(int *)DAT_00400088 + 0x98))()",
            "(**(code **)(*(int *)DAT_00400088 + 0x98))(DAT_00400088)")
        # Scene vfunc_4 receives the scene object in r0 and hands it to
        # the shared timer helper.  The decompiler dropped the argument,
        # so the helper wrote a random float at offset +0x34 of whatever
        # stale pointer was in r0, corrupting the base data path string.
        text = text.replace("FUN_00035f44();", "FUN_00035f44(param_1);")
        with open(os.path.join(dst, f), "w") as fh:
            fh.write(text)

    print("constructors repaired: %d" % fixed)
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
