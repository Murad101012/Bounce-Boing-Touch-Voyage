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
            text = text.replace("  int local_c0;",
                                "  int local_c0;\n  int cfg_size[2] = {0, 0};\n"
                                "  int cfg_format = 0;", 1)
            text = text.replace("(&local_48)", "(cfg_size)")
            text = text.replace("iVar3 = local_44;", "iVar3 = cfg_size[1];")
            text = text.replace("iVar9 = local_48;", "iVar9 = cfg_size[0];")
            text = text.replace(
                "local_c0 = (**(code **)(**(int **)(param_1 + 0x7c) + 0x18))",
                "cfg_format = (**(code **)(**(int **)(param_1 + 0x7c) + 0x18))")
            text = text.replace("&& local_c0 == 0x10010",
                                "&& cfg_format == 0x10010")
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
        with open(os.path.join(dst, f), "w") as fh:
            fh.write(text)

    print("constructors repaired: %d" % fixed)
    return 0


if __name__ == "__main__":
    sys.exit(main() or 0)
