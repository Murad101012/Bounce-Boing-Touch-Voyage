#!/usr/bin/env python3
"""Remove the DRM/CAF plugin validation gate from generated game code.

The shipped game reaches BCE3A/BCF74 through BC7A8.  Those routines depend on
the CAF/BounceBVCrack protection layer, so the portable build accepts the
plugin object without running that gate.  This is a porting decision, not an
emulation of the crack DLL.
"""
import argparse
from pathlib import Path

ANCHOR = """L_000BC7A8:
    BLOCK_TO(0x000BC7A8u, 7, out_of_budget_0);
"""
PATCH = """L_000BC7A8:
    BLOCK_TO(0x000BC7A8u, 7, out_of_budget_0);
    /* Portable build: DRM/CAF plugin validation stripped. */
    { ctx->r[0] = 0u; RETURN_TO_T(reg14_); }
"""
MARKER = "DRM/CAF plugin validation stripped"


PLUGIN_ANCHOR = """L_0009A958:
    BLOCK_TO(0x0009A958u, 4, out_of_budget_0);
"""
PLUGIN_PATCH = """L_0009A958:
    BLOCK_TO(0x0009A958u, 4, out_of_budget_0);
    /* Portable build: plugin factory bypass is permanent (no DRM emulation). */
    { extern uint32_t hle_plugin_object(void);
      { uint32_t hp = hle_plugin_object(); if (reg0_) mem_write32(ctx, reg0_, hp); ctx->r[0] = 0u; ctx->r[1] = 0u; RETURN_TO_T(reg14_); } }
"""
PLUGIN_MARKER = "plugin factory bypass is permanent"

def strip_file(path, anchor, patch, marker):
    text = path.read_text()
    if marker in text:
        print(f"already stripped {path}")
        return 0
    if anchor not in text:
        raise SystemExit(f"missing anchor in {path}")
    path.write_text(text.replace(anchor, patch, 1))
    print(f"stripped in {path}")
    return 0

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--generated", type=Path, default=Path("build/recomp/game"))
    args = parser.parse_args()
    rc = strip_file(args.generated / "code032.c", ANCHOR, PATCH, MARKER)
    if rc:
        return rc
    plugin = args.generated / "code026.c"
    if PLUGIN_MARKER in plugin.read_text():
        print(f"already stripped {plugin}")
        return 0
    text = plugin.read_text()
    if "STRIP_PLUGIN_INIT" in text:
        # Old env-gated bypass: replace the whole line with permanent version.
        import re
        text = re.sub(r'\{ extern uint32_t hle_plugin_object\(void\);\s*\n\s*if \(getenv\("STRIP_PLUGIN_INIT"\)\).*\}\s*\}',
                      '{ extern uint32_t hle_plugin_object(void);\n      { uint32_t hp = hle_plugin_object(); if (reg0_) mem_write32(ctx, reg0_, hp); ctx->r[0] = 0u; ctx->r[1] = 0u; RETURN_TO_T(reg14_); } } /* plugin factory bypass is permanent */',
                      text, count=1)
        if PLUGIN_MARKER in text:
            plugin.write_text(text)
            print(f"made permanent {plugin}")
            return 0
        raise SystemExit("old plugin bypass anchor changed; update strip_validation.py")
    if PLUGIN_ANCHOR not in text:
        raise SystemExit(f"missing plugin anchor in {plugin}")
    plugin.write_text(text.replace(PLUGIN_ANCHOR, PLUGIN_PATCH, 1))
    print(f"stripped plugin init in {plugin}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
