"""Create a two-build update without redistributing campaign data."""
import argparse
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('release', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    release = args.release
    if not release.name.endswith('-Release.vpk') or args.output.suffix != '.pyz':
        parser.error('Expected a -Release.vpk and a destination .pyz')
    profile = release.with_name(release.name.replace('-Release.vpk', '-Profile.vpk'))
    manifests = {}
    files = {}
    for path in (release, profile):
        with ZipFile(path) as src:
            manifests[path.name] = {
                key: [src.getinfo(key).file_size, hashlib.sha256(src.read(key)).hexdigest()]
                for key in src.namelist()
            }
            if b'LKBB00001' not in src.read('sce_sys/param.sfo') or 'runtime/touch.bin' not in src.namelist():
                raise SystemExit('Expected a complete BBV build')
            files[path.name+'/eboot.bin'] = src.read('eboot.bin')
            for key in ('sce_sys/param.sfo', 'licenses/BBV-UI-OFL.txt'):
                files[key] = src.read(key)
    a, b = manifests.values()
    if a.keys() != b.keys() or {k for k in a if a[k] != b[k]} != {'eboot.bin'}:
        raise SystemExit('Inconsistent Release and Profile packages')
    with ZipFile(args.output, 'w', compression=ZIP_DEFLATED, compresslevel=9) as patch:
        patch.write(Path(__file__).with_name('assemble_pair.py'), '__main__.py')
        patch.writestr('manifest.json', json.dumps(manifests))
        for name, data in files.items():
            patch.writestr(name, data)


if __name__ == '__main__':
    main()
