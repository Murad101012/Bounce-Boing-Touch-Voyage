"""Instrument a private copy of the game code in profile builds only."""
import sys
from hashlib import sha256
import re
from pathlib import Path

sites = "29F28 29F3C 29F70 29F8C 29FAC 29FC8 2A0A0 2A0E4 2A110 2A1E4 2A20C".split()
src = Path(sys.argv[1]).read_text()
start = src.index("void f_00029D5C(Context *ctx) {")
end = src.index("\n}", start)
body = src[start:end]
# The emitted blocks debit 5 + 2 + 7 + 3 even for the taken zero branch.
# Keep the generated last iteration so dirty registers and the resume PC
# are published exactly as for the ordinary direct-import shortcut.
lo,hi=body.find("L_00029F98:\n"),body.find("L_00029FD4:\n")
if lo>=0 and hi>lo and sha256(body[lo:hi].encode()).hexdigest()==(
        "3174f53ac7847864e698ed6ed8944cdc8fb96147bd88cdb7d5926ec981f7d3a4"):
    body=body.replace("L_00029F98:\n", """L_00029F98:
#if defined(BBV_DIRECT_IMPORTS) && !defined(BBV_SCALAR_SCENE)
    {
        extern unsigned bbv_batch_zeros(Context *,uint32_t,uint32_t,uint32_t,int32_t);
        unsigned n=bbv_batch_zeros(ctx,reg4_,reg5_,reg6_,budget_);
        if (n) {
            reg5_+=n;
            budget_-=17*(int32_t)n;
            flag_n_=1; flag_z_=flag_c_=flag_v_=0;
        }
    }
#endif
""")
else:
    print("Vita: scene loop changed, kept scalar dispatch",file=sys.stderr)
for site in sites:
    marker = "reg14_ = 0x000" + site + "u;"
    if body.count(marker) != 1:
        raise ValueError("Unexpected return site " + site)
    pos = body.index(marker)
    call = body.index("CALL(", pos)
    if not body.startswith("CALL(recomp_call);", call):
        raise ValueError("Expected indirect call at " + site)
    code = "{ BBV_SCOPE(BBV_LR_" + site + "); CALL(recomp_call); }"
    if site == "29FAC":
        # Keep pump boundaries, tracing, Thumb and partial budgets in the dispatcher.
        code = """{
#ifdef BBV_DIRECT_IMPORTS
        extern int bbv_try_zero_dispatch(void);
        if (reg15_==0x000D2914u && !ctx->thumb && budget_>=8 &&
            ctx->depth<RECOMP_DEPTH_LIMIT && !ctx->exit && bbv_try_zero_dispatch()) {
            budget_-=2;
            reg0_=0;
            reg15_=reg14_;
            ctx->r[15]=reg15_;
        } else
#endif
        """ + code + """
    }"""
    body = body[:call] + code + body[call+len("CALL(recomp_call);"):]
# These calls formerly blended into the exclusive scene timer. Keep their
# intervals in the same phase, tagging only the largest uninterrupted span.
body=re.sub(r'CALL\(f_000(64DD0|65E24|65020|629F4|D1958|1A16C|62924|654D4|181FC|84C08|27518)\);',
            lambda m: 'BBV_SCENE_MARK(0x'+m[1]+'u); '+m[0]+' BBV_SCENE_MARK(0);',body)
Path(sys.argv[2]).write_text('#include "profile.h"\n' + src[:start] + body + src[end:])
