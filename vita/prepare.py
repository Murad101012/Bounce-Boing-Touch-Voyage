"""Apply Vita adapters to disposable copies of the current shared sources."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

base = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--check', action='store_true')
parser.add_argument('output', nargs='?', type=Path, default=base.parent/'build/vita/runtime')
args = parser.parse_args()
out = args.output.resolve()
if not args.check:
    if not out.is_relative_to((base.parent/'build/vita').resolve()) and out.is_relative_to(base.parent) and not out.is_relative_to(base.parent/"tmp"):
        parser.error('Use build/vita/runtime or an external temporary directory')
    out.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=None if args.check else out) as tmp:
    tree = Path(tmp).resolve()
    src = tree / 'tools/armlift'
    src.mkdir(parents=True)
    env = {k:v for k,v in os.environ.items() if not k.startswith('GIT_')}
    env['GIT_CEILING_DIRECTORIES'] = str(tree.parent)
    names = ('harness.c', 'gles_renderer.h')
    for name in names:
        original = (base.parent/'tools/armlift'/name).read_bytes()
        (src/name).write_bytes(original)
        patch = base/'patches'/(name+'.patch')
        result = subprocess.run(['git','apply','--whitespace=nowarn',patch], cwd=tree, env=env)
        if result.returncode or (src/name).read_bytes() == original:
            raise SystemExit(f'Review {patch} against upstream {name}. Build stopped.')
    if not args.check:
        for name in names:
            os.replace(src/name, out/name)
