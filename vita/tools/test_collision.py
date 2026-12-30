"""Compare the generated 20098 loop with and without the Vita shortcuts."""
from pathlib import Path
import subprocess
import tempfile
import sys
root=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(root/"vita"))
from wave16 import transform

def run(*args):
    subprocess.run(args,cwd=root,check=True)

src=root/"build/recomp/game/code003.c"
obj=root/"build/recomp/host-obj"
if not (obj/"code000.o").exists():
    obj=root/"build/recomp/obj"
(root/"tmp").mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=root/"tmp") as td:
    d=Path(td)
    fast=transform(src)
    assert 'reg5_+=bbv_sweep_prefix(' in fast and 'if (bbv_face_setup(ctx))' in fast
    assert 'bbv_collision_start();' in fast
    drift=d/src.name
    drift.write_text(src.read_text().replace("/* 00020444 ", "/* 00020444  ",1))
    assert 'reg5_+=bbv_sweep_prefix(' not in transform(drift)
    lo=fast.index('void f_00020098(')
    body=fast[lo:fast.index('\n}',lo)+2]
    pre=fast[:fast.index('#include "functions.h"')]+ '#include "functions.h"\n'
    flags=['-O1','-ffp-contract=off','-fno-strict-aliasing','-Ibuild/recomp/game','-Ivita','-DBBV_DIRECT_IMPORTS']
    for name,extra in [('before',[]),('after',['-DBBV_COLLISION'])]:
        file=d/(name+'.c')
        file.write_text(pre+body.replace('void f_00020098(', 'void '+name+'('))
        run('cc',*flags,*extra,'-c',file,'-o',d/(name+'.o'))
    wraps=['-Wl,--wrap=f_'+s for s in '00078808 000D2D28 000D2D84 000781AC 0007795C 000BE154 000D30FC 000CC4DC 000CC4F4 000CC4EC 000CC4FC 000CC50C'.split()]
    run('cc','-no-pie',*flags,'-DBBV_COLLISION','-DBBV_COLLISION_JOBS',
        'vita/tools/test_collision.c','vita/fast_math.c',d/'before.o',d/'after.o',
        *obj.glob('*.o'),*Path(str(obj)+'-nr').glob('*.o'),*wraps,'-lm','-o',d/'test')
    run(d/'test')
