"""Rebuild both verified VPKs with matching resources from a local copy."""
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import zipfile


def verified(archive, manifest):
    for key, (size, digest) in manifest.items():
        if archive.getinfo(key).file_size != size:
            raise ValueError(key)
        if hashlib.sha256(archive.read(key)).hexdigest() != digest:
            raise ValueError(key)


def matches(path, manifest):
    with zipfile.ZipFile(path) as archive:
        if sorted(archive.namelist()) != sorted(manifest):
            raise ValueError(path.name)
        verified(archive, manifest)


def candidates(app, out):
    if len(sys.argv) > 1:
        yield Path(sys.argv[1])
        return
    for folder in dict.fromkeys([out, app.parent, Path('build/vita/BBV-Vita'),
                                 Path('build/vita'), Path('.')]):
        yield from sorted(folder.glob('*[0-9]*.vpk'), reverse=True)


def resources(app, out, keep):
    for path in candidates(app, out):
        try:
            with zipfile.ZipFile(path) as src:
                sfo = 'sce_sys/param.sfo'
                if src.getinfo(sfo).file_size > 8192 or b'LKBB00001' not in src.read(sfo):
                    continue
                verified(src, keep)
                data = {key: src.read(key) for key in keep}
        except (KeyError, ValueError, zipfile.BadZipFile, OSError):
            continue
        print('Ресурсы проверены', path)
        return data
    raise SystemExit('Нужен совместимый VPK с Touch (0.20–0.23). '
                     'Положи его рядом с обновлением или укажи путь после имени .pyz.')


def main():
    app = Path(sys.argv[0]).resolve()
    out = app.parent if app.parent.name == 'BBV-Vita' else app.parent / 'BBV-Vita'
    out.mkdir(exist_ok=True)
    with zipfile.ZipFile(app) as patch:
        builds = json.loads(patch.read('manifest.json'))
        todo = {}
        for name, manifest in builds.items():
            if Path(name).name != name or not name.endswith('.vpk'):
                raise ValueError(name)
            target = out / name
            if target.exists():
                try:
                    matches(target, manifest)
                except (KeyError, ValueError, zipfile.BadZipFile):
                    raise SystemExit('Файл отличается, сохрани его под другим именем ' + str(target))
                print('Уже готово', target)
            else:
                todo[name] = manifest
        if not todo:
            return
        shared = next(iter(todo.values()))
        keep = {k: v for k, v in shared.items() if k != 'eboot.bin' and k not in patch.namelist()}
        base = resources(app, out, keep)
        with tempfile.TemporaryDirectory(dir=out) as folder:
            for name, manifest in todo.items():
                temp = Path(folder) / name
                with zipfile.ZipFile(temp, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=9) as dst:
                    for key in manifest:
                        src = name + '/eboot.bin' if key == 'eboot.bin' else key
                        dst.writestr(key, base[key] if key in base else patch.read(src))
                matches(temp, manifest)
            for name in todo:
                target = out / name
                if target.exists():
                    raise SystemExit('Файл уже существует ' + str(target))
                os.replace(Path(folder) / name, target)
                print('Готово', target)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, zipfile.BadZipFile) as error:
        raise SystemExit('Не удалось проверить или записать VPK. ' + str(error))
