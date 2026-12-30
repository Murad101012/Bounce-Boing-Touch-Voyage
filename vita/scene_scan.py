"""Specialize two local loops only for a known lift of the Vita image."""
import hashlib
from pathlib import Path
import sys

sites = {
    'code017.c': ('0006DA88', '''
    {
        unsigned skip=bbv_comment_prefix(ctx,reg13_,reg5_,reg6_,budget_);
        reg5_+=skip;
        budget_-=(int32_t)(skip*22u); /* 5 + 7 + 6 + 3 + 1 */
    }
'''),
    'code022.c': ('00083AB0', '''
    if (budget_>=16 && !ctx->thumb && !ctx->exit && ctx->depth<RECOMP_DEPTH_LIMIT) {
        uint32_t obj,mat,val;
        if (bbv_material_pair(ctx,reg9_,reg8_,&obj,&mat,&val)) {
            /* Same spills as both CALLs, including the first one's live
             * callee-saved registers. Neither accessor changes NZCV. */
            ctx->r[0]=reg0_=val;
            ctx->r[1]=reg1_=0x7dabcu;
            ctx->r[4]=reg4_;
            ctx->r[5]=reg5_=mat;
            ctx->r[6]=reg6_=obj;
            ctx->r[7]=reg7_; ctx->r[8]=reg8_; ctx->r[9]=reg9_;
            ctx->r[10]=reg10_; ctx->r[11]=reg11_; ctx->r[13]=reg13_;
            ctx->r[14]=ctx->r[15]=reg14_=reg15_=0x83adcu;
            ctx->n=flag_n_; ctx->z=flag_z_; ctx->c=flag_c_; ctx->v=flag_v_;
            ctx->budget=(budget_-=16); /* 6 + 2 + 5 + 3 */
            goto L_00083ADC;
        }
    }
'''),
}
expected = {'code017.c': '459aaf2c0d9096d864c3f04c865d9a4bf89efd5afb3132559fa4ec4bed736b37', 'code022.c': '14e32d81c2ea3bfafb3f8e8374ea95f8a8869179e5ac5138457ab77a0f311e02'}

def specialize(path):
    source = path.read_text()
    pc, code = sites[path.name]
    label = 'L_' + pc + ':\n'
    if hashlib.sha256(source.encode()).hexdigest() != expected[path.name] or source.count(label) != 1:
        print('Different lift, using original loop in', path, file=sys.stderr)
        return source
    guard = '#if defined(BBV_DIRECT_IMPORTS) && !defined(BBV_SCALAR_SCENE)\n'
    source = source.replace('#include "recomp.h"\n', '#include "recomp.h"\n#include "scene_scan.h"\n', 1)
    return source.replace(label, label + guard + code + '#endif\n')

if __name__ == '__main__':
    Path(sys.argv[2]).write_text(specialize(Path(sys.argv[1])))
