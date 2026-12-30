"""Materialize only the desktop campaign additions from local inputs."""
import argparse, hashlib, os, struct, subprocess, sys, tempfile, zipfile, zlib
from pathlib import Path

def build(root, output, header):
    def run(name, *args):
        subprocess.run([sys.executable, root/'tools'/name, *args], cwd=root,
                       stdout=subprocess.DEVNULL, check=True)
    with tempfile.TemporaryDirectory() as staging:
        temp=Path(staging)
        parts=temp/'parts'
        parts.mkdir()
        game=temp/'game'
        game.mkdir()
        run('ngage_extract.py',root/'game.n-gage',parts)
        sis=parts/'part3_Game.sis'
        run('sisparse.py',sis,game)
        base={p.name for p in game.iterdir()}
        run('merge_bounce_touch.py','--sis',root/'bounce_touch.sisx','--bbv-sis',sis,'--out',game)
        payload={p.name:p.read_bytes() for p in game.iterdir() if p.name not in base}
        for f in (root/'assets/overrides').iterdir():
            if f.suffix in ('.hgr','.ntx','.prs'):
                payload[f.name]=f.read_bytes()
        required={'menu_title.ntx','splash_bounceboingvoyage.ntx','worldmap.hgr',
                  'wm_sign_bbv.ntx','wm_sign_bt.ntx','bt_skybean_level04.hgr',
                  'skybean_level01.hgr','mushroom_level01.hgr','mushroom_level03.hgr',
                  *('skybean_level%02d.hgr'%i for i in range(5,9))}
        if not required<=payload.keys():
            raise SystemExit('Missing '+str(required-payload.keys()))
        blob=bytearray()
        rows=[]
        for name,data in sorted(payload.items()):
            if not data or not name.replace('.','').replace('_','').isalnum():
                raise ValueError(name)
            rows.append('    {"%s",%du,%du},'%(name,len(blob),len(data)))
            blob.extend(data)
        if header:
            header.write_text('#define TOUCH_SIZE %du\n#define TOUCH_CRC 0x%08xu\nstatic const TouchItem touch_index[]={\n%s\n};\n'%(len(blob),zlib.crc32(blob),'\n'.join(rows)))
        output.write_bytes(blob)
        print('Touch:',len(rows),'files,',len(blob),'bytes',hashlib.sha256(blob).hexdigest())

if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('output',type=Path)
    parser.add_argument('--header',type=Path)
    parser.add_argument('--root',type=Path,default=Path.cwd())
    args=parser.parse_args()
    build(args.root.resolve(),args.output,args.header)
