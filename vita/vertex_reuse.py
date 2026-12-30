"""Specialize ARM BL D30FC at direct triangle call sites in private copies."""
from pathlib import Path
import re
import sys

CALL = re.compile(
    r'(    reg14_ = (0x[0-9A-F]{8}u); reg15_ = 0x000D30FCu;\n(?:#.*\n)*)'
    r'    CALL\(f_000D30FC\);\n    RETURNED\(\2\);')
HIT = """    {
        unsigned old = 256;
        if (LIKELY(!ctx->thumb && !ctx->exit && budget_ >= 19 &&
                   ctx->depth < RECOMP_DEPTH_LIMIT))
            old = bbv_reuse_vertex(READ_PAGES(ctx), WRITE_PAGES(ctx), reg13_, reg3_);
        if (old < 256) {
            reg0_ = 0; reg1_ = old;
            flag_n_ = flag_v_ = 0; flag_z_ = flag_c_ = 1;
            budget_ -= 19;
            reg15_ = reg14_;
            /* Later generated calls only spill dirty registers. Keep the full
             * first spill and publish result flags even on partial spills. */
            SYNC_OUT();
            ctx->n = ctx->v = 0; ctx->z = ctx->c = 1;
#ifdef NGA_PROFILE
            extern unsigned bbv_vertex_reuses;
            ++bbv_vertex_reuses;
#endif
        } else {
            CALL(f_000D30FC);
            RETURNED(RETURN_PC);
        }
    }"""

def transform(text):
    def hook(m):
        if int(m[2][:-1], 16) & 3:
            raise ValueError('Unaligned vertex return PC')
        return m[1] + HIT.replace('RETURN_PC', m[2])
    result, n = CALL.subn(hook, text)
    if not n or n != text.count('CALL(f_000D30FC);'):
        raise ValueError('Unexpected D30FC call site. Check the generated ARM code.')
    return '#include "recomp.h"\n#include "vertex_reuse.h"\n' + result

if __name__ == '__main__':
    src, dst = map(Path, sys.argv[1:])
    dst.write_text(transform(src.read_text()))
