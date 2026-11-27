#!/usr/bin/env python3
import argparse
from pathlib import Path

PATCHES = [
    ('RETURNED_T(0x000BC7B8u);\nL_000BC7B8:',
     'RETURNED_T(0x000BC7B8u);\nL_000BC7B8:\n    fprintf(stderr, "BCE3A ret=0x%08X\\n", reg0_);',
     'BCE3A ret='),
    ('RETURNED_T(0x000BC7C0u);\nL_000BC7C0:',
     'RETURNED_T(0x000BC7C0u);\nL_000BC7C0:\n    fprintf(stderr, "BCF74 ret=0x%08X\\n", reg0_);',
     'BCF74 ret='),
    ('RETURNED_T(0x000BC648u);\nL_000BC648:',
     'RETURNED_T(0x000BC648u);\nL_000BC648:\n    fprintf(stderr, "BD658 ret=0x%08X\\n", reg0_);',
     'BD658 ret='),
    ('L_000BCF0C:',
     'L_000BCF0C:\n    fprintf(stderr, "after C108C ret=0x%08X r6=0x%08X\\n", reg0_, reg6_);',
     'after C108C ret='),
    ('L_000BCBF4:',
     'L_000BCBF4:\n    fprintf(stderr, "BCB46 methodret=0x%08X sp=0x%08X\\n", reg0_, reg13_);',
     'BCB46 methodret='),
]

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--generated', type=Path, default=Path('build/recomp/game'))
    args = parser.parse_args()
    source = args.generated / 'code032.c'
    text = source.read_text()
    changed = False
    if '#include <stdio.h>' not in text:
        text = text.replace('#include "functions.h"', '#include "functions.h"\n#include <stdio.h>', 1)
        changed = True
    for old, new, marker in PATCHES:
        if marker in text:
            continue
        if old not in text:
            raise SystemExit(f'missing anchor: {marker}')
        text = text.replace(old, new, 1)
        changed = True
    if changed:
        source.write_text(text)
        print(f'instrumented {source}')
    else:
        print(f'already instrumented {source}')
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
