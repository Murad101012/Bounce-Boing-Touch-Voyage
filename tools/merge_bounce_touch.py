#!/usr/bin/env python3
"""Merge the 5 exclusive Bounce Touch levels into BBV's build/sis-game/ and
extend worldmap.hgr with a left-hand staircase branch from D_skybean02.
"""
import argparse
import math
import os
import struct
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(__file__))
import sisparse


def find_sentinels(buf: bytes) -> list[int]:
    return [buf.find(struct.pack(">I", 0x12345600 + i)) for i in range(11)]


def parse_textures(buf: bytes) -> tuple[list[tuple[str, int]], int]:
    p = 0x27
    ntex = struct.unpack_from(">i", buf, p)[0]; p += 4
    texs = []
    for _ in range(ntex):
        n = struct.unpack_from(">H", buf, p)[0]
        nm = buf[p + 2:p + 2 + n].decode("latin1")
        tt = struct.unpack_from(">i", buf, p + 2 + n)[0]
        texs.append((nm, tt))
        p += 2 + n + 4
    return texs, p


def parse_materials(buf: bytes, start: int, end: int) -> list[bytes]:
    p = start
    nmat = struct.unpack_from(">i", buf, p)[0]; p += 4
    mats = []
    for _ in range(nmat):
        m0 = p
        n = struct.unpack_from(">H", buf, p)[0]; p += 2 + n
        sn = struct.unpack_from(">H", buf, p)[0]; p += 2 + sn
        p += 4  # mflags
        nt = buf[p]; p += 1
        for _ in range(nt):
            pn = struct.unpack_from(">H", buf, p)[0]; p += 2 + pn + 2
        nv = buf[p]; p += 1
        for _ in range(nv):
            pn = struct.unpack_from(">H", buf, p)[0]; p += 2 + pn + 16
        nf = buf[p]; p += 1
        for _ in range(nf):
            pn = struct.unpack_from(">H", buf, p)[0]; p += 2 + pn + 4
        mats.append(buf[m0:p])
    assert p == end, f"mat end {p:#x} != {end:#x}"
    return mats


def remap_material_tex(mat_bytes: bytes, src_texs: list[tuple[str, int]], dst_tex_idx: dict[str, int]) -> bytes:
    out = bytearray(mat_bytes)
    p = 0
    n = struct.unpack_from(">H", out, p)[0]; p += 2 + n
    sn = struct.unpack_from(">H", out, p)[0]; p += 2 + sn
    p += 4
    nt = out[p]; p += 1
    for _ in range(nt):
        pn = struct.unpack_from(">H", out, p)[0]; p += 2 + pn
        old_ti = struct.unpack_from(">H", out, p)[0]
        if old_ti < len(src_texs):
            tnm = src_texs[old_ti][0]
            struct.pack_into(">H", out, p, dst_tex_idx[tnm])
        p += 2
    return bytes(out)


def parse_prims(buf: bytes, start: int, end: int) -> list[bytes]:
    p = start
    nprim = struct.unpack_from(">i", buf, p)[0]; p += 4
    prims = []
    for _ in range(nprim):
        p0 = p
        vtx, idx = struct.unpack_from(">ii", buf, p); p += 8
        nfmt = buf[p]; p += 1
        stride = 0
        for _ in range(nfmt):
            l1 = struct.unpack_from(">H", buf, p)[0]; dt = buf[p + 2:p + 2 + l1].decode("latin1"); p += 2 + l1
            l2 = struct.unpack_from(">H", buf, p)[0]; df = buf[p + 2:p + 2 + l2].decode("latin1"); p += 2 + l2
            if dt == "DT_POSITION" and df == "V3_16":
                stride += 6
            elif dt == "DT_TEX0" and df == "V2_16":
                stride += 4
            else:
                raise RuntimeError(f"Unsupported vertex fmt {dt}/{df}")
        p += 4 + 32  # mat(2) + ptype(2) + posSB(16) + uvSB(16)
        p += vtx * stride + idx * 2
        nb = buf[p]; p += 1 + nb
        prims.append(buf[p0:p])
    assert p == end, f"prim end {p:#x} != {end:#x}"
    return prims


def set_prim_mat(prim_bytes: bytes, new_mat: int) -> bytes:
    out = bytearray(prim_bytes)
    p = 8
    nfmt = out[p]; p += 1
    for _ in range(nfmt):
        l1 = struct.unpack_from(">H", out, p)[0]; p += 2 + l1
        l2 = struct.unpack_from(">H", out, p)[0]; p += 2 + l2
    struct.pack_into(">H", out, p, new_mat)
    return bytes(out)


def parse_nodes_and_anims(buf: bytes, spos: list[int]):
    meshes, cams, lights, dums = [], [], [], []
    # Meshes
    p = spos[2] + 4
    nmesh = struct.unpack_from(">i", buf, p)[0]; p += 4
    for _ in range(nmesh):
        m0 = p
        nl = struct.unpack_from(">H", buf, p)[0]; nm = buf[p + 2:p + 2 + nl].decode("latin1")
        p += 2 + nl + 60
        np_ = struct.unpack_from(">i", buf, p)[0]; p += 4 + np_ * 4
        nb = struct.unpack_from(">i", buf, p)[0]; p += 4 + nb * 52
        meshes.append((nm, bytearray(buf[m0:p])))
    assert p == spos[3]

    # Cameras
    p = spos[3] + 4
    ncam = struct.unpack_from(">i", buf, p)[0]; p += 4
    for _ in range(ncam):
        c0 = p
        nl = struct.unpack_from(">H", buf, p)[0]; nm = buf[p + 2:p + 2 + nl].decode("latin1")
        p += 2 + nl + 60 + 12
        cams.append((nm, bytearray(buf[c0:p])))
    assert p == spos[4]

    # Lights
    p = spos[4] + 4
    nlt = struct.unpack_from(">i", buf, p)[0]; p += 4
    for _ in range(nlt):
        l0 = p
        nl = struct.unpack_from(">H", buf, p)[0]; nm = buf[p + 2:p + 2 + nl].decode("latin1")
        p += 2 + nl + 60 + 37
        lights.append((nm, bytearray(buf[l0:p])))
    assert p == spos[5]

    # Dummies
    p = spos[5] + 4
    ndum = struct.unpack_from(">i", buf, p)[0]; p += 4
    for _ in range(ndum):
        d0 = p
        nl = struct.unpack_from(">H", buf, p)[0]; nm = buf[p + 2:p + 2 + nl].decode("latin1")
        p += 2 + nl + 60 + 24
        dums.append((nm, bytearray(buf[d0:p])))
    assert p == spos[6]

    # Animations
    def kf_sz(cnt, dim):
        return 8 + (cnt * dim * 4 if cnt < 3 else dim * 8 + cnt * dim * 2)

    def f4_sz(cnt):
        return 4 + (cnt * 16 if cnt < 3 else 32 + cnt * 8)

    p = spos[8] + 4
    nanim = struct.unpack_from(">i", buf, p)[0]; p += 4
    anims = []
    for _ in range(nanim):
        a0 = p
        nl = struct.unpack_from(">H", buf, p)[0]; p += 2 + nl
        comp = buf[p + 4]; p += 5
        if comp == 0:
            for _ in range(3):
                cnt, dim = struct.unpack_from(">ii", buf, p)
                p += kf_sz(cnt, dim)
        else:
            c0 = struct.unpack_from(">i", buf, p)[0]; p += f4_sz(c0)
            c1, d1 = struct.unpack_from(">ii", buf, p); p += kf_sz(c1, d1)
            c2 = struct.unpack_from(">i", buf, p)[0]; p += f4_sz(c2) + 4
        anims.append(bytearray(buf[a0:p]))
    assert p == spos[9]
    return meshes, cams, lights, dums, anims


def make_static_anim(
    name: str,
    pos: tuple[float, float, float],
    rot_quat: tuple[float, float, float, float] = (0.0, 0.0, 0.0, 1.0),
) -> bytes:
    """Create a 1-keyframe comp=1 animation at `pos` with `rot_quat` and scale=1."""
    nb = name.encode("latin1")
    out = bytearray()
    out += struct.pack(">H", len(nb)) + nb
    out += bytes([0x1E, 0x1E, 0x1E, 0x00, 0x01])
    out += struct.pack(">i4f", 1, pos[0], pos[1], pos[2], 0.0)
    out += struct.pack(">ii4f", 1, 4, *rot_quat)
    out += struct.pack(">i4f", 1, 1.0, 1.0, 1.0, 0.0)
    out += struct.pack(">i", 0)
    return bytes(out)


def rename_anim(anim_bytes: bytes, new_name: str) -> bytes:
    nl = struct.unpack_from(">H", anim_bytes, 0)[0]
    nb = new_name.encode("latin1")
    return struct.pack(">H", len(nb)) + nb + anim_bytes[2 + nl:]


def make_mesh_node(name: str, mat12: tuple[float, ...], par: int, prim_idx: int, flags: int = 113, nid: int = 0) -> bytes:
    nb = name.encode("latin1")
    out = bytearray()
    out += struct.pack(">H", len(nb)) + nb
    out += struct.pack(">12f", *mat12)
    out += struct.pack(">iii", flags, nid, par)
    out += struct.pack(">ii", 1, prim_idx)
    out += struct.pack(">i", 0)  # nbones=0
    return bytes(out)


def make_dummy_node(name: str, pos: tuple[float, float, float], par: int = -1) -> bytes:
    nb = name.encode("latin1")
    mat12 = (
        1.0, 0.0, 0.0, pos[0],
        0.0, 0.0, -1.0, pos[1],
        0.0, 1.0, 0.0, pos[2],
    )
    out = bytearray()
    out += struct.pack(">H", len(nb)) + nb
    out += struct.pack(">12f", *mat12)
    out += struct.pack(">iii", 0x31, 0, par)
    out += struct.pack(">6f", -20.0, -20.0, -20.0, 20.0, 20.0, 20.0)
    return bytes(out)


def parse_userprops(buf: bytes, start: int) -> list[tuple[str, str]]:
    up = buf[start:]
    cnt = struct.unpack_from(">i", up, 0)[0]
    q = 4
    props = []
    for _ in range(cnt):
        kl = struct.unpack_from(">H", up, q)[0]; k = up[q + 2:q + 2 + kl].decode("latin1"); q += 2 + kl
        vl = struct.unpack_from(">H", up, q)[0]; v = up[q + 2:q + 2 + vl].decode("latin1"); q += 2 + vl
        props.append((k, v))
    assert q == len(up), f"userprop end {q} != {len(up)}"
    return props


def build_worldmap(bbv_wm: bytes, bt_wm: bytes) -> bytes:
    bbv_spos = find_sentinels(bbv_wm)
    bt_spos = find_sentinels(bt_wm)

    bbv_texs, bbv_mat_off = parse_textures(bbv_wm)
    bt_texs, bt_mat_off = parse_textures(bt_wm)
    new_texs = list(bbv_texs) + [
        ("bt_worldmap_sheet_02.tga", 0),
        ("bt_worldmap_sheet_03.tga", 0),
    ]
    dst_tex_idx = {nm: i for i, (nm, _) in enumerate(new_texs)}
    dst_tex_idx["worldmap_sheet_02.tga"] = dst_tex_idx["bt_worldmap_sheet_02.tga"]
    dst_tex_idx["worldmap_sheet_03.tga"] = dst_tex_idx["bt_worldmap_sheet_03.tga"]

    bbv_mats = parse_materials(bbv_wm, bbv_mat_off, bbv_spos[1])
    bt_mats = parse_materials(bt_wm, bt_mat_off, bt_spos[1])

    bbv_prims = parse_prims(bbv_wm, bbv_spos[1] + 4, bbv_spos[2])
    bt_prims = parse_prims(bt_wm, bt_spos[1] + 4, bt_spos[2])

    bbv_meshes, bbv_cams, bbv_lights, bbv_dums, bbv_anims = parse_nodes_and_anims(bbv_wm, bbv_spos)
    bt_meshes, bt_cams, bt_lights, bt_dums, bt_anims = parse_nodes_and_anims(bt_wm, bt_spos)
    bt_node_base = len(bt_meshes) + len(bt_cams) + len(bt_lights)

    # Locate BT statue meshes to import
    bt_mesh_map = {nm: (i, data) for i, (nm, data) in enumerate(bt_meshes)}
    # Statues for the 5 exclusive BT levels (order: level05, level07, level06, level04, level08)
    bt_statue_specs = [
        ("bt_skybean05", "skybean05", 0),
        ("bt_skybean07", "skybean07", 1),
        ("bt_skybean06", "skybean06", 2),
        ("bt_skybean04", "skybean04", 3),
        ("bt_skybean08", "skybean08", 4),
        ("bt_skybean08_head", "skybean08_head", 4),
    ]

    # Remap & append BT materials and prims for those 6 statue meshes
    new_mats = list(bbv_mats)
    new_prims = list(bbv_prims)
    imported_statues = []

    for dst_name, src_name, dum_slot in bt_statue_specs:
        src_mi, src_data = bt_mesh_map[src_name]
        nl = struct.unpack_from(">H", src_data, 0)[0]
        mat12 = struct.unpack_from(">12f", src_data, 2 + nl)
        np_ = struct.unpack_from(">i", src_data, 2 + nl + 60)[0]
        assert np_ == 1
        src_pi = struct.unpack_from(">i", src_data, 2 + nl + 64)[0]
        pbytes = bt_prims[src_pi]
        # Read prim mat index
        p = 8
        nfmt = pbytes[p]; p += 1
        for _ in range(nfmt):
            l1 = struct.unpack_from(">H", pbytes, p)[0]; p += 2 + l1
            l2 = struct.unpack_from(">H", pbytes, p)[0]; p += 2 + l2
        old_mi = struct.unpack_from(">H", pbytes, p)[0]
        new_mi = len(new_mats)
        new_mats.append(remap_material_tex(bt_mats[old_mi], bt_texs, dst_tex_idx))
        new_pi = len(new_prims)
        new_prims.append(set_prim_mat(pbytes, new_mi))
        imported_statues.append((dst_name, mat12, dum_slot, new_pi, bt_anims[src_mi]))

    # We will insert 5 road meshes (reusing BBV prim 48 = scoreroad01) + 6 statue meshes = 11 new meshes
    n_new_meshes = 5 + len(imported_statues)
    old_non_mesh_start = len(bbv_meshes)  # 60
    old_dum_start = len(bbv_meshes) + len(bbv_cams) + len(bbv_lights)  # 62

    # Shift existing parent indices >= old_non_mesh_start by +n_new_meshes
    def shift_par(node_buf: bytearray):
        nl = struct.unpack_from(">H", node_buf, 0)[0]
        par = struct.unpack_from(">i", node_buf, 2 + nl + 56)[0]
        if par >= old_non_mesh_start:
            struct.pack_into(">i", node_buf, 2 + nl + 56, par + n_new_meshes)

    for _, nb in bbv_meshes + bbv_cams + bbv_lights + bbv_dums:
        shift_par(nb)

    # New dummy indices after shifting
    first_new_dum_idx = old_dum_start + n_new_meshes + len(bbv_dums)

    # Positions for 5 pedestals extending left (-X) from D_skybean02 (-218.7, 24.8, 98.6)
    bt_positions = [
        (-358.7, 32.4, 98.6),
        (-498.7, 32.4, 98.6),
        (-638.7, 32.4, 98.6),
        (-778.7, 32.4, 98.6),
        (-918.7, 32.4, 98.6),
    ]
    road_mat_rot = (1.0, 0.0, 0.0, 0.0, -0.0, -1.0, 0.0, 1.0, -0.0)
    road_xs = [-288.7, -428.7, -568.7, -708.7, -848.7]

    new_meshes = list(bbv_meshes)
    new_mesh_anims = list(bbv_anims[:len(bbv_meshes)])

    for ri, rx in enumerate(road_xs):
        rname = f"road_bt0{ri + 1}"
        rmat12 = (
            road_mat_rot[0], road_mat_rot[1], road_mat_rot[2], rx,
            road_mat_rot[3], road_mat_rot[4], road_mat_rot[5], -11.634,
            road_mat_rot[6], road_mat_rot[7], road_mat_rot[8], 98.6,
        )
        road_pi = len(new_prims)
        new_prims.append(bbv_prims[48])  # dedicated copy so each road locks independently
        new_meshes.append((rname, bytearray(make_mesh_node(rname, rmat12, -1, road_pi))))
        new_mesh_anims.append(bytearray(make_static_anim(rname, (rx, -11.634, 98.6))))

    for dst_name, mat12, dum_slot, prim_idx, src_anim in imported_statues:
        par_idx = first_new_dum_idx + dum_slot
        new_meshes.append((dst_name, bytearray(make_mesh_node(dst_name, mat12, par_idx, prim_idx))))
        new_mesh_anims.append(bytearray(rename_anim(src_anim, dst_name)))

    new_dums = list(bbv_dums)
    new_dum_anims = list(bbv_anims[old_dum_start:])
    dum_rot_quat = (0.7071067690849304, 0.0, 0.0, 0.7071067690849304)
    for di, pos in enumerate(bt_positions):
        dname = f"D_bt0{di + 1}"
        new_dums.append((dname, bytearray(make_dummy_node(dname, pos, -1))))
        new_dum_anims.append(bytearray(make_static_anim(dname, pos, dum_rot_quat)))

    all_anims = (
        new_mesh_anims
        + bbv_anims[len(bbv_meshes):old_dum_start]
        + new_dum_anims
    )

    # Update userprops
    props = parse_userprops(bbv_wm, bbv_spos[9] + 4)
    new_props = []
    for k, v in props:
        if k == "D_skybean02" and "left=" not in v:
            v = v.replace("right=D_score01\r\n", "right=D_score01\r\nleft=D_bt01\r\n")
        new_props.append((k, v))

    bt_levels = [
        ("D_bt01", "skybean_level05.hgr", "D_skybean02", "D_bt02", "bt_skybean05", None, 101),
        ("D_bt02", "skybean_level07.hgr", "D_bt01", "D_bt03", "bt_skybean07", None, 102),
        ("D_bt03", "skybean_level06.hgr", "D_bt02", "D_bt04", "bt_skybean06", None, 103),
        ("D_bt04", "bt_skybean_level04.hgr", "D_bt03", "D_bt05", "bt_skybean04", None, 104),
        ("D_bt05", "skybean_level08.hgr", "D_bt04", None, "bt_skybean08", "bt_skybean08_head", 105),
    ]
    for dname, lvl_file, right_n, left_n, anim1, anim3, lvl_id in bt_levels:
        lines = [f"load={lvl_file}", f"right={right_n}"]
        if left_n:
            lines.append(f"left={left_n}")
            lines.append(f"nextlevel={left_n}")
        lines.append(f"level={lvl_id}")
        lines.append(f"anim01={anim1}")
        lines.append("anim02=bounce_hover,1")
        if anim3:
            lines.append(f"anim03={anim3}")
        new_props.append((dname, "\r\n".join(lines)))

    bt_roads = ["road=n2,n3", "road=n3,b1", "road=n3,b2", "road=n3,b3", "road=n3,b4"]
    for ri, rprop in enumerate(bt_roads):
        new_props.append((f"road_bt0{ri + 1}", rprop))

    # Assemble final HGR
    out = bytearray()
    out += bbv_wm[:0x27]
    out += struct.pack(">i", len(new_texs))
    for nm, tt in new_texs:
        nb = nm.encode("latin1")
        out += struct.pack(">H", len(nb)) + nb + struct.pack(">i", tt)
    out += struct.pack(">i", len(new_mats))
    for mb in new_mats:
        out += mb
    out += struct.pack(">I", 0x12345601)
    out += struct.pack(">i", len(new_prims))
    for pb in new_prims:
        out += pb
    out += struct.pack(">I", 0x12345602)
    out += struct.pack(">i", len(new_meshes))
    for _, nb in new_meshes:
        out += nb
    out += struct.pack(">I", 0x12345603)
    out += struct.pack(">i", len(bbv_cams))
    for _, nb in bbv_cams:
        out += nb
    out += struct.pack(">I", 0x12345604)
    out += struct.pack(">i", len(bbv_lights))
    for _, nb in bbv_lights:
        out += nb
    out += struct.pack(">I", 0x12345605)
    out += struct.pack(">i", len(new_dums))
    for _, nb in new_dums:
        out += nb
    out += bbv_wm[bbv_spos[6]:bbv_spos[8]]  # lines + others (empty)
    out += struct.pack(">I", 0x12345608)
    out += struct.pack(">i", len(all_anims))
    for ab in all_anims:
        out += ab
    out += struct.pack(">I", 0x12345609)
    out += struct.pack(">i", len(new_props))
    for k, v in new_props:
        kb = k.encode("latin1")
        vb = v.encode("latin1")
        out += struct.pack(">H", len(kb)) + kb + struct.pack(">H", len(vb)) + vb
    return bytes(out)


def strip_showtext_from_hgr(buf: bytes) -> bytes:
    """Remove showtext actions (and their pacing delay) from level userprops."""
    spos = find_sentinels(buf)
    props = parse_userprops(buf, spos[9] + 4)
    new_props = []
    for k, v in props:
        if "showtext" in v:
            lines = v.split("\r\n")
            kept = []
            i = 0
            while i < len(lines):
                ln = lines[i]
                # Drop delay immediately before showtext, and drop showtext itself
                if "=showtext," in ln:
                    if kept and "=delay," in kept[-1]:
                        kept.pop()
                    i += 1
                    continue
                kept.append(ln)
                i += 1
            # Renumber aNN= actions sequentially
            renum = []
            act_idx = 1
            for ln in kept:
                if len(ln) >= 4 and ln[0] == "a" and ln[1:3].isdigit() and ln[3] == "=":
                    renum.append(f"a{act_idx:02d}{ln[3:]}")
                    act_idx += 1
                else:
                    renum.append(ln)
            v = "\r\n".join(renum)
        new_props.append((k, v))
    out = bytearray(buf[:spos[9] + 4])
    out += struct.pack(">i", len(new_props))
    for k, v in new_props:
        kb = k.encode("latin1")
        vb = v.encode("latin1")
        out += struct.pack(">H", len(kb)) + kb + struct.pack(">H", len(vb)) + vb
    return bytes(out)


def _decode_ramp_prim(pb: bytes):
    """Decode a planar POS(V3_16)+TEX0(V2_16) prim: position block (vtx*6) then
    UV block (vtx*4) then indices. (Vertex data is planar, NOT interleaved --
    see repair_prim_uvs in repair_hgr.py: UVs live at data_off + vtx*6.)"""
    vtx, idx = struct.unpack_from(">ii", pb, 0)
    pos = 8
    nfmt = pb[pos]; pos += 1
    fmts = []
    for _ in range(nfmt):
        l1 = struct.unpack_from(">H", pb, pos)[0]; dt = pb[pos + 2:pos + 2 + l1].decode("latin1"); pos += 2 + l1
        l2 = struct.unpack_from(">H", pb, pos)[0]; df = pb[pos + 2:pos + 2 + l2].decode("latin1"); pos += 2 + l2
        fmts.append((dt, df))
    assert fmts == [("DT_POSITION", "V3_16"), ("DT_TEX0", "V2_16")], fmts
    mat, ptype = struct.unpack_from(">HH", pb, pos); pos += 4
    posSB = struct.unpack_from(">4f", pb, pos); pos += 16
    uvSB = struct.unpack_from(">4f", pb, pos); pos += 16
    scale, bx, by, bz = posSB
    verts = []
    for i in range(vtx):
        px, py, pz = struct.unpack_from("<hhh", pb, pos + i * 6)
        verts.append((bx + scale * px, by + scale * py, bz + scale * pz))
    uvs = [struct.unpack_from("<HH", pb, pos + vtx * 6 + i * 4) for i in range(vtx)]
    return fmts, mat, ptype, posSB, uvSB, verts, uvs


def _rebuild_ramp_prim(pb: bytes, stations_idx: list[list[int]], skirt_idx: list[int]) -> bytes:
    """Rebuild a col_hill ramp prim as a clean planar ribbon.

    stations_idx: 8 stations x 4 vertex indices (outer_l, inner_l, inner_r, outer_r).
    Work is done in prim-local floats (lx, ly, lz); world = node_mat * local with
    worldX~lx, worldY~-lz (height), worldZ~ly (lateral).

    Two defects are repaired, both reported as the ball bouncing sideways off
    the hill at the bottom of the steep face:
    * U-trough banking: outer columns sit ~25-30 units higher than inner ones
      at every station (lz of outer = inner), twisting every quad.
    * Stations 3-6 are sharp 16-22deg concave kinks (bottom corner where the
      -52deg steep face meets the runout, then the lip stations where the
      slope reverses and steepens to the launch lip). At the speed reached
      down the face the discrete sphere solver digs into each kink and
      ejects the ball sideways off the ribbon -- reported first at station
      3, then (after filleting 3/4) at the lip stations 5/6. All four
      corners are filleted with quadratic-Bezier insert stations (tangent
      length 110 local units, deviation from the authored corner <= ~10
      units, well under a ball radius and invisible against the separate
      visual hill mesh).
    """
    fmts, mat, ptype, posSB, uvSB, verts, uvs = _decode_ramp_prim(pb)
    scale, bx, by, bz = posSB

    # Original stations as (pos, uv) per column, with banking flattened:
    # every column takes the inner-left column's lz (height).
    stations = []
    for grp in stations_idx:
        gz = verts[grp[1]][2]
        stations.append([( (verts[vi][0], verts[vi][1], gz), uvs[vi]) for vi in grp])

    def dist(p, q):
        return math.dist(p, q)

    def lerp_pt(a, b, t):
        return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))

    def lerp_uv(a, b, t):
        return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)

    def fillet(k, tangent=110.0):
        """5 stations replacing corner station k: tangent pts + 3 Bezier pts."""
        out = []
        for c in range(4):
            (pa, ua), (pb_, ub), (pc, uc) = stations[k - 1][c], stations[k][c], stations[k + 1][c]
            dab, dbc = dist(pa, pb_), dist(pb_, pc)
            t1 = lerp_pt(pb_, pa, tangent / dab); u1 = lerp_uv(ub, ua, tangent / dab)
            t2 = lerp_pt(pb_, pc, tangent / dbc); u2 = lerp_uv(ub, uc, tangent / dbc)
            pts = []
            for t in (0.0, 0.25, 0.5, 0.75, 1.0):
                mt = 1.0 - t
                p = tuple(mt * mt * t1[i] + 2 * mt * t * pb_[i] + t * t * t2[i] for i in range(3))
                uv = (mt * mt * u1[0] + 2 * mt * t * ub[0] + t * t * u2[0],
                      mt * mt * u1[1] + 2 * mt * t * ub[1] + t * t * u2[1])
                pts.append((p, uv))
            out.append(pts)
        # transpose: 5 stations x 4 columns
        return [[out[c][j] for c in range(4)] for j in range(5)]

    new_stations = []
    for k in range(8):
        if k in (3, 4, 5, 6):
            new_stations += fillet(k)
        else:
            new_stations.append(stations[k])

    verts_new, uvs_new = [], []
    for grp in new_stations:
        for p, uv in grp:
            verts_new.append(p); uvs_new.append(uv)
    skirt_pos = []
    for vi in skirt_idx:
        skirt_pos.append((verts[vi], uvs[vi]))
    for p, uv in skirt_pos:
        verts_new.append(p); uvs_new.append(uv)

    tris = []
    for si in range(len(new_stations) - 1):
        a, b = si * 4, (si + 1) * 4
        for c in range(3):
            tris.append((a + c, a + c + 1, b + c + 1))
            tris.append((b + c + 1, b + c, a + c))
    if skirt_pos:
        sk0, sk1 = len(new_stations) * 4, len(new_stations) * 4 + 1
        tris += [(sk0, 1, 0), (sk1, 3, 2), (sk0, sk1, 2), (2, 1, sk0)]

    out = bytearray()
    out += struct.pack(">ii", len(verts_new), len(tris) * 3)
    out += bytes([len(fmts)])
    for dt, df in fmts:
        dtb, dfb = dt.encode("latin1"), df.encode("latin1")
        out += struct.pack(">H", len(dtb)) + dtb + struct.pack(">H", len(dfb)) + dfb
    out += struct.pack(">HH", mat, ptype)
    out += struct.pack(">4f", *posSB)
    out += struct.pack(">4f", *uvSB)
    for (lx, ly, lz) in verts_new:
        q = [max(-32768, min(32767, int(round((v - b) / scale))))
             for v, b in ((lx, bx), (ly, by), (lz, bz))]
        out += struct.pack("<hhh", *q)
    for (u, v) in uvs_new:
        out += struct.pack("<HH", max(0, min(65535, int(round(u)))), max(0, min(65535, int(round(v)))))
    for a, b, c in tris:
        out += struct.pack("<HHH", a, b, c)
    out += bytes([0])  # nbones
    return bytes(out)


def _add_speedmul_executetype(buf: bytes) -> bytes:
    """Add executetype=0 to T_speedmul01/02 userprops (if missing).

    Every OBB trigger in the native BBV levels carries executetype=0; the BT
    speedmul triggers on both hill runouts lack it. Whatever the BBV engine
    defaults to without the key, aligning these two triggers with every
    other passable OBB trigger in the game is the safe reading. Their
    actions (greater,speed01,850 / speedmul,100) are unchanged."""
    spos = find_sentinels(buf)
    props = parse_userprops(buf, spos[9] + 4)
    new_props = []
    for k, v in props:
        if k in ("T_speedmul01", "T_speedmul02") and "executetype" not in v:
            v = v.replace("collisiontype=OBB\r\n", "collisiontype=OBB\r\nexecutetype=0\r\n", 1)
        new_props.append((k, v))
    out = bytearray(buf[:spos[9] + 4])
    out += struct.pack(">i", len(new_props))
    for k, v in new_props:
        kb = k.encode("latin1")
        vb = v.encode("latin1")
        out += struct.pack(">H", len(kb)) + kb + struct.pack(">H", len(vb)) + vb
    return bytes(out)


def fix_skybean_level05_ramps(buf: bytes) -> bytes:
    """Rebuild col_hill03 (prim 69) / col_hill04 (prim 49) collision ribbons:
    flatten U-trough banking and fillet the runout kinks (stations 3,4,5,6)
    so the ball no longer digs in and bounces sideways off the hill. See
    _rebuild_ramp_prim. Vertex indices below are the authored BT layout
    (first two stations interleaved, seam duplicates in prim 69)."""
    buf = _add_speedmul_executetype(buf)
    spos = find_sentinels(buf)
    prims = parse_prims(buf, spos[1] + 4, spos[2])
    # prim 69: stations as authored; verts 22-25 duplicate station 0 (seam),
    # 36/37 are the start-skirt drop verts.
    prims[69] = _rebuild_ramp_prim(
        prims[69],
        [[0, 3, 5, 7], [1, 2, 4, 6], [8, 9, 10, 11], [12, 13, 14, 15],
         [16, 17, 18, 19], [20, 21, 26, 27], [28, 29, 30, 31], [32, 33, 34, 35]],
        [36, 37],
    )
    prims[49] = _rebuild_ramp_prim(
        prims[49],
        [[0, 3, 5, 7], [1, 2, 4, 6], [8, 9, 10, 11], [12, 13, 14, 15],
         [16, 17, 18, 19], [20, 21, 22, 23], [24, 25, 26, 27], [28, 29, 30, 31]],
        [],
    )
    out = bytearray(buf[:spos[1] + 4])
    out += struct.pack(">i", len(prims))
    for pb in prims:
        out += pb
    out += buf[spos[2]:]
    return bytes(out)


def _load_sis_files(sis_path: str) -> dict[str, bytes]:
    if sis_path.lower().endswith(".zip"):
        with zipfile.ZipFile(sis_path, "r") as zf:
            sis_names = [n for n in zf.namelist() if n.lower().endswith((".sis", ".sisx"))]
            if not sis_names:
                raise SystemExit(f"No .sis/.sisx inside {sis_path}")
            with tempfile.NamedTemporaryFile(suffix=".sis", delete=False) as tf:
                tf.write(zf.read(sis_names[0]))
                tmp_path = tf.name
        try:
            sis = sisparse.parse_sis(tmp_path)
        finally:
            os.unlink(tmp_path)
    else:
        sis = sisparse.parse_sis(sis_path)
    files = sis["controller"]["files"]
    payloads = sis["data_units"][sis["controller"].get("data_index", 0)]
    return {f["target"].replace("\\", "/").split("/")[-1]: payloads[f["file_index"]] for f in files}


def _find_bt_sis(root: str, explicit: str | None) -> str:
    candidates = [explicit] if explicit else [
        os.path.join(root, "bounce_touch.sisx"),
        os.path.join(root, "bounce_touch.sis"),
        os.path.join(root, "Bounce-Touch_Symbian_EN_S60-5th.zip"),
        os.path.join(root, "tmp", "bounce_touch", "Bounce Touch (S60 5th)(Misc).sis"),
    ]
    for c in candidates:
        if c and os.path.isfile(c):
            return c
    raise SystemExit("Bounce Touch SISX not found (expected bounce_touch.sisx in repo root)")


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap = argparse.ArgumentParser(description="Merge Bounce Touch exclusive levels into BBV.")
    ap.add_argument("--sis", default=None, help="Path to Bounce Touch .sisx/.sis/.zip")
    ap.add_argument("--bbv-sis", default=os.path.join(root, "build", "ngage-parts", "part3_Game.sis"),
                    help="Path to BBV part3_Game.sis (for clean base worldmap.hgr)")
    ap.add_argument("--out", default=os.path.join(root, "build", "sis-game"),
                    help="Destination sis-game directory")
    args = ap.parse_args()

    sis_path = _find_bt_sis(root, args.sis)
    out_dir = args.out
    os.makedirs(out_dir, exist_ok=True)
    bt = _load_sis_files(sis_path)

    # Copy non-colliding Bounce Touch resource files (textures/models/props) needed by BT levels
    copied_extra = 0
    for name, blob in bt.items():
        if not name.lower().endswith((".ntx", ".hgr", ".prs")):
            continue
        if name in ("worldmap.hgr", "worldmap_sheet_02.ntx", "worldmap_sheet_03.ntx"):
            continue
        dst = os.path.join(out_dir, name)
        if not os.path.exists(dst):
            open(dst, "wb").write(blob)
            copied_extra += 1

    # Extract BT worldmap sprite sheets under non-colliding names
    for sheet in ("worldmap_sheet_02.ntx", "worldmap_sheet_03.ntx"):
        open(os.path.join(out_dir, f"bt_{sheet}"), "wb").write(bt[sheet])

    # Write the 5 exclusive BT levels with blank showtext popups removed
    bt_level_map = {
        "skybean_level05.hgr": "skybean_level05.hgr",
        "skybean_level07.hgr": "skybean_level07.hgr",
        "skybean_level06.hgr": "skybean_level06.hgr",
        "skybean_level04.hgr": "bt_skybean_level04.hgr",
        "skybean_level08.hgr": "skybean_level08.hgr",
    }
    for src_name, dst_name in bt_level_map.items():
        cleaned = strip_showtext_from_hgr(bt[src_name])
        if dst_name == "skybean_level05.hgr":
            cleaned = fix_skybean_level05_ramps(cleaned)
        open(os.path.join(out_dir, dst_name), "wb").write(cleaned)

    # Load clean unmodified BBV worldmap.hgr from part3_Game.sis (idempotent across reruns)
    if os.path.isfile(args.bbv_sis):
        bbv_wm = _load_sis_files(args.bbv_sis)["worldmap.hgr"]
    elif os.path.isfile(os.path.join(root, "tmp", "bbv_worldmap_orig.hgr")):
        bbv_wm = open(os.path.join(root, "tmp", "bbv_worldmap_orig.hgr"), "rb").read()
    else:
        bbv_wm = open(os.path.join(out_dir, "worldmap.hgr"), "rb").read()

    merged_wm = build_worldmap(bbv_wm, bt["worldmap.hgr"])
    open(os.path.join(out_dir, "worldmap.hgr"), "wb").write(merged_wm)
    print(f"Merged Bounce Touch ({copied_extra} extra assets); worldmap.hgr: {len(bbv_wm)} -> {len(merged_wm)} bytes")


if __name__ == "__main__":
    main()
