"""Specialize only verified sections in Vita's private generated C copies."""
from hashlib import sha256
from pathlib import Path
import re
import sys

# These guest routines make frequent soft-float calls. Keep the exact
# operation order of fast_math.c, the dirty-register spill and guest budget.
SECTIONS = {
    '1D85C':'029ca29674e00445', '1E9D0':'70ba3797457becbf',
    '1EEF8':'f3f38a202c3f8364', '1FA68':'f33e1e02cd0997fc',
    '20098':'474f81151ceea6b2',
}
OPS={'4DC':'x+y','4F4':'x*y','4FC':'y-x','50C':'x-y'}
SITE=re.compile(r'(    reg14_ = (0x[0-9A-F]{8}u); reg15_ = 0x000CC(4DC|4F4|4FC|50C)u;\n(?:#.*\n)*)'
                r'(    CALL\(f_000CC\3\);\n    RETURNED\(\2\);)')

def inline(m):
    return m[1]+'''    if (LIKELY(budget_ >= 1 && !ctx->thumb && !ctx->exit &&
               ctx->depth < RECOMP_DEPTH_LIMIT)) {
        float x,y;
        memcpy(&x,&reg0_,4); memcpy(&y,&reg1_,4);
        float result = '''+OPS[m[3]]+''';
        memcpy(&reg0_,&result,4);
        --budget_;
        reg15_=reg14_;
        SYNC_OUT();
        ctx->r[0]=reg0_; ctx->r[15]=reg15_;
    } else {
'''+m[4]+'''
    }'''

def replace(text, key, end, signature, edit):
    a=text.find(key)
    b=text.find(end,a)
    if a<0 or b<0 or sha256(text[a:b].encode()).hexdigest()[:16]!=signature:
        print('Vita: retained changed ARM section',key.strip(),file=sys.stderr)
        return text
    return text[:a]+edit(text[a:b])+text[b:]

def triangle(block):
    return '''    if (bbv_triangle_args(ctx,reg4_,reg13_,&reg12_,&reg3_,
            &reg6_,&reg7_,&reg8_,&reg9_,&reg10_,&reg11_)) {
        reg0_=reg4_; reg1_=reg4_+4; reg2_=reg12_;
    } else {
'''+block+'''    }
'''

def project_batch(block):
    # One CALL synchronizes the complete register file. On early return
    # RETURNED dispatches to the original continuation, including retries.
    return block.replace('    CALL(f_000D30FC);', """#if defined(BBV_DIRECT_IMPORTS) && !defined(BBV_SCALAR_SCENE)
    if (budget_>=744 && !ctx->thumb && !ctx->exit &&
        ctx->depth<RECOMP_DEPTH_LIMIT) {
        extern void bbv_project_triangle(Context *);
        CALL(bbv_project_triangle);
        RETURNED(0x000A37F4u);
        goto L_000A37F4;
    }
#endif
    CALL(f_000D30FC);""", 1)

def collision(body):
    # The enclosing function hash also covers all continuation labels,
    # register spills, branches and budget charges.
    body=SITE.sub(inline,body)
    return body.replace("L_00020444:\n", """L_00020444:
#ifdef BBV_COLLISION
    reg5_+=bbv_sweep_prefix(ctx,reg13_,reg5_,reg9_,&budget_);
#endif
""").replace("L_00020504:\n", """L_00020504:
#if defined(BBV_COLLISION) && defined(BBV_DIRECT_IMPORTS)
    if (budget_>=154 && !ctx->thumb && !ctx->exit && ctx->depth<=RECOMP_DEPTH_LIMIT-3) {
        /* 20504..20650 never modify NZCV. Reproduce the complete
         * register state at the 20654 return, including the saved LR. */
        ctx->r[4]=reg4_; ctx->r[5]=reg5_; ctx->r[6]=reg6_; ctx->r[7]=reg7_;
        ctx->r[9]=reg9_; ctx->r[12]=reg12_; ctx->r[13]=reg13_;
        ctx->n=flag_n_; ctx->z=flag_z_; ctx->c=flag_c_; ctx->v=flag_v_;
        if (bbv_face_setup(ctx)) {
            ctx->budget=budget_-154;
            SYNC_IN();
            goto L_00020654;
        }
    }
#endif
""")

def measure_collision(body):
    return body.replace("    CALL(f_00020098);", """#ifdef NGA_PROFILE
    {
        uint64_t started=bbv_collision_start();
        CALL(f_00020098);
        bbv_collision_end(started);
    }
#else
    CALL(f_00020098);
#endif""")

def transform(src):
    text=src.read_text()
    if src.name=='code003.c':
        text=replace(text,'void f_00020D40(', '\n}', '1d0cf039b2f91994', measure_collision)
        root=text.find('void f_0001FF08(')
        digest=sha256(text[root:text.find('\n}',root)].encode()).hexdigest()[:16]
        for fn,signature in SECTIONS.items():
            text=replace(text,'void f_000'+fn+'(', '\n}',signature,
                         collision if fn=='20098' and digest=='c8f4e6309c459ac8'
                         else lambda body:SITE.sub(inline,body))
        text='''#include "recomp.h"
#include "profile.h"
#ifdef BBV_COLLISION
extern unsigned bbv_sweep_prefix(Context *,uint32_t,uint32_t,uint32_t,int32_t *);
extern int bbv_face_setup(Context *);
#endif
'''+text
    elif src.name=='code027.c':
        text=replace(text,'    /* 000A3708 ','    /* 000A3790 ',
                     '8b84e9f0cbf5f0c2',triangle)
        text=replace(text,'    /* 000A3790 ','L_000A37F4:',
                     'f6ec8e3aa59f438b',project_batch)
        text='#include "recomp.h"\n#include "wave16.h"\n'+text
    else:
        raise ValueError(src)
    return text

if __name__=='__main__':
    src,dst=map(Path,sys.argv[1:])
    dst.write_text(transform(src))
