"""Specialize only recognized RGB565 fade loops in a temporary build copy."""
from pathlib import Path
import sys
source, output=map(Path,sys.argv[1:])
s=source.read_text()
for label,cost,idx,mode in [('25390',36,1,0),('25438',22,0,1),('254A8',36,0,2),('25548',43,1,3)]:
    key='L_000'+label+':\n'
    if s.count(key)!=1 or not s.split(key)[1].startswith('    BLOCK_TO(0x000'+label+'u, '+str(cost)+','):
        raise SystemExit('Unexpected fade code at '+label)
    alpha='reg0_' if mode in (0,3) else '0u'
    scale='65536u' if mode==0 else 'reg4_'
    s=s.replace(key,key+f"""    if (reg2_ > reg{idx}_ + 1u && reg2_ <= 1048576u && budget_ >= {cost}*2) {{
        uint32_t run=bbv_fade_span(ctx,reg5_,reg6_,reg{idx}_,reg2_,{scale},{alpha},{mode},budget_/{cost}-1);
        reg{idx}_+=run;
        budget_-=run*{cost};
    }}
""")
output.write_text('#include "recomp.h"\n#include "fade.h"\n'+s)
