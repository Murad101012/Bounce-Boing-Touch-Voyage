#!/usr/bin/env python3
"""Verify col_hill03/col_hill04 collision ribbons in build/sis-game/skybean_level05.hgr.

Prints per-station slope/kink angles for prims 69/49 in world space and the
max |collision - visual| height difference along the track centerline.
Healthy output: bottom-corner kinks distributed (<= ~6 deg per transition in
the filleted runout), max height diff <= ~15 units.
Usage: python3 tools/check_skybean_ramps.py [path-to-skybean_level05.hgr]
"""
import math
import struct
import sys

sys.path.insert(0, "tools")
import merge_bounce_touch as M


def world_mat(info, idx):
    chain, cur = [], idx
    while 0 <= cur < len(info):
        chain.append(cur)
        cur = info[cur][2]
    W = [1., 0, 0, 0, 0, 1., 0, 0, 0, 0, 1., 0]
    for ci in reversed(chain):
        L = info[ci][1]
        W = [sum(W[r * 4 + k] * L[k * 4 + c] for k in range(3)) + (W[r * 4 + 3] if c == 3 else 0)
             for r in range(3) for c in range(4)]
    return W


def apply(W, p):
    x, y, z = p
    return (W[0] * x + W[1] * y + W[2] * z + W[3],
            W[4] * x + W[5] * y + W[6] * z + W[7],
            W[8] * x + W[9] * y + W[10] * z + W[11])


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "build/sis-game/skybean_level05.hgr"
    buf = open(path, "rb").read()
    spos = M.find_sentinels(buf)
    prims = M.parse_prims(buf, spos[1] + 4, spos[2])
    meshes, cams, lights, dums, _ = M.parse_nodes_and_anims(buf, spos)
    alln = meshes + cams + lights + dums
    info = []
    for i, (nm, b) in enumerate(alln):
        nl = struct.unpack_from(">H", b, 0)[0]
        info.append((nm, list(struct.unpack_from(">12f", b, 2 + nl)),
                     struct.unpack_from(">i", b, 2 + nl + 56)[0],
                     [struct.unpack_from(">i", b, 2 + nl + 64 + j * 4)[0]
                      for j in range(struct.unpack_from(">i", b, 2 + nl + 60)[0])] if i < len(meshes) else []))
    node_of_prim = {}
    for i, (nm, _m, _p, plist) in enumerate(info):
        for pi in plist:
            node_of_prim[pi] = i

    def surf_height(mesh_name, x, z):
        mi = [i for i, (nm, *_r) in enumerate(info) if nm == mesh_name][0]
        W = world_mat(info, mi)
        best = None
        for pi in info[mi][3]:
            _f, _m, _pt, _psb, _usb, verts, _uvs = M._decode_ramp_prim(prims[pi])
            ws = [apply(W, v) for v in verts]
            ioff = None
            tris = []
            # indices follow pos+uv blocks; recompute count from prim header
            _, idxn = struct.unpack_from(">ii", prims[pi], 0)
            # locate index block: header size mirrors _decode_ramp_prim layout
            hdr = 9
            for _ in range(prims[pi][8]):
                l1 = struct.unpack_from(">H", prims[pi], hdr)[0]; hdr += 2 + l1
                l2 = struct.unpack_from(">H", prims[pi], hdr)[0]; hdr += 2 + l2
            hdr += 36
            ioff = hdr + len(ws) * 10
            tris = [struct.unpack_from("<HHH", prims[pi], ioff + t * 6) for t in range(idxn // 3)]
            for t in tris:
                a, b, c = [ws[k] for k in t]
                v0 = (b[0] - a[0], b[2] - a[2]); v1 = (c[0] - a[0], c[2] - a[2]); v2 = (x - a[0], z - a[2])
                den = v0[0] * v1[1] - v1[0] * v0[1]
                if abs(den) < 1e-9:
                    continue
                u = (v2[0] * v1[1] - v1[0] * v2[1]) / den; v = (v0[0] * v2[1] - v2[0] * v0[1]) / den
                if u >= -1e-9 and v >= -1e-9 and u + v <= 1 + 1e-9:
                    y = a[1] + u * (b[1] - a[1]) + v * (c[1] - a[1])
                    if best is None or y > best:
                        best = y
        return best

    for pi, col_name, vis_name, xr in ((69, "col_hill03", "hill03", range(5450, 8100, 50)),
                                       (49, "col_hill04", "hill04", range(11050, 13750, 50))):
        mi = node_of_prim[pi]
        W = world_mat(info, mi)
        _f, _m, _pt, _psb, _usb, verts, _uvs = M._decode_ramp_prim(prims[pi])
        ws = [apply(W, v) for v in verts]
        nst = len(ws) // 4
        cents = [tuple(sum(ws[s * 4 + c][k] for c in range(4)) / 4 for k in range(3)) for s in range(nst)]
        print(f"\n{col_name} prim{pi}: {nst} stations")
        prev = None
        for i in range(1, len(cents)):
            ang = math.degrees(math.atan2(cents[i][1] - cents[i - 1][1], cents[i][0] - cents[i - 1][0]))
            kink = "" if prev is None else f" kink={ang - prev:+.1f}"
            print(f" S{i} cen=({cents[i][0]:.0f},{cents[i][1]:.0f}) slope={ang:.1f}{kink}")
            prev = ang
        mx, arg = 0.0, None
        for x in xr:
            a, b = surf_height(vis_name, x, -10037), surf_height(col_name, x, -10037)
            if a is not None and b is not None and abs(a - b) > mx:
                mx, arg = abs(a - b), (x, round(a), round(b))
        print(f" max|col-visual| height @Zc: {mx:.1f} at {arg}")


if __name__ == "__main__":
    main()
