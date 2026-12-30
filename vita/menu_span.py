"""Patch only the private Vita compilation unit, never generated sources."""
from pathlib import Path
import sys
src,dst=map(Path,sys.argv[1:])
text=src.read_text()
for label,cost in [('3D2A4',38),('3D33C',11),('3D368',2),('3D370',30),('3D3E8',5)]:
    if text.count(f'L_000{label}:\n    BLOCK_TO(0x000{label}u, {cost},')!=1:
        raise SystemExit('Unexpected sprite routine at '+label)
key='L_0003D2A4:\n'
text=text.replace(key,key+"""    {
        unsigned span=bbv_menu_span(ctx,reg13_,reg0_,reg2_,reg9_,reg4_,reg7_,
                                    reg8_,&reg10_,&reg11_,&budget_);
        reg4_+=span;
        reg7_+=span;
    }
""")
dst.write_text('#include "recomp.h"\n#include "menu_span.h"\n'+text)
