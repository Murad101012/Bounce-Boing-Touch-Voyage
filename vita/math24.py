"""Specialize verified ARM functions in private Vita units only."""
from pathlib import Path
import sys
from wave16 import SITE, inline, replace

kernels = {
    '716C4': ('f94565b43fa74fc0','bbv_matrix3(ctx)'),
    '7820C': ('e140e1126f3dfbff','bbv_rows(ctx,0)'),
    '7B644': ('b44cbad7bfdaaeb4','bbv_rows(ctx,1)'),
}
# Keep divisions, trigonometry and all non-arithmetic imports in the guest.
hot = {
    '340E8':'1f5273f10a8dde6c', '70F5C':'9a1ba875e8bb8653',
    '7292C':'ba8a49ad19c17bef', '71418':'98fff454372ea8cf',
    '70AE0':'61f71367ddb1c027', '71CC0':'ea53a87a01d70787',
    '71A24':'cc0cb7f06a7faa37', '78470':'9a40425945a33a5d',
    '7B420':'3d8fcfa7c60b050e', '9A1FC':'9dd13f251acfbdb3',
}

def specialize(text):
    for pc,(sig,call) in kernels.items():
        key='void f_000'+pc+'(Context *ctx) {'
        if key in text:
            text=replace(text,key,'\n}',sig,
                         lambda b: b.replace(key,key+'\n    if ('+call+') return;',1))
    for pc,sig in hot.items():
        key='void f_000'+pc+'('
        if key in text:
            text=replace(text,key,'\n}',sig,lambda b: SITE.sub(
                lambda m: inline(m).replace('LIKELY(budget_', 'LIKELY(BBV_USE_MATH && budget_'),b))
    return '#include "math24.h"\n'+text

if __name__=='__main__':
    Path(sys.argv[2]).write_text(specialize(Path(sys.argv[1]).read_text()))
