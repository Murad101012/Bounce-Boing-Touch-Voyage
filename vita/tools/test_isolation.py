"""Check shared edits survive staging and conflicting updates stop the build."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

root = Path(__file__).resolve().parents[2]
(root/'tmp').mkdir(exist_ok=True)
with tempfile.TemporaryDirectory(dir=root/'tmp') as tmp:
    base = Path(tmp)
    (base/'vita').mkdir()
    shutil.copytree(root/'vita/patches', base/'vita/patches')
    script = base/'vita/prepare.py'
    shutil.copy(root/'vita/prepare.py', script)
    src = base/'tools/armlift'
    src.mkdir(parents=True)
    files = ['harness.c','gles_renderer.h']
    for f in files:
        (src/f).write_bytes((root/'tools/armlift'/f).read_bytes()+b'\n/* shared change */\n')
    originals = [(src/f).read_bytes() for f in files]
    cmd = [sys.executable, script]
    subprocess.run(cmd+['--check'], check=True)
    assert not (base/'build').exists()
    subprocess.run(cmd, check=True)
    out = base/'build/vita/runtime'
    staged = [(out/f).read_bytes() for f in files]
    assert all(b'/* shared change */' in data for data in staged)
    assert [(src/f).read_bytes() for f in files] == originals
    (src/files[-1]).write_text('/* incompatible upstream rewrite */')
    failure = subprocess.run(cmd, capture_output=True)
    assert failure.returncode and b'Build stopped' in failure.stderr
    assert [(out/f).read_bytes() for f in files] == staged
    print('PASS shared edits, isolated output and conflict detection')
