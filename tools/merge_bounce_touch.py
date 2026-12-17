#!/usr/bin/env python3
"""Merge the 5 exclusive Bounce Touch levels into BBV's build/sis-game/ and
extend worldmap.hgr with a left-hand staircase branch from D_skybean02.
"""
import os
import struct
import sys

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
        new_meshes.append((rname, bytearray(make_mesh_node(rname, rmat12, -1, 48))))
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
        ("D_bt01", "skybean_level05.hgr", "D_skybean02", "D_bt02", "bt_skybean05", None),
        ("D_bt02", "skybean_level07.hgr", "D_bt01", "D_bt03", "bt_skybean07", None),
        ("D_bt03", "skybean_level06.hgr", "D_bt02", "D_bt04", "bt_skybean06", None),
        ("D_bt04", "bt_skybean_level04.hgr", "D_bt03", "D_bt05", "bt_skybean04", None),
        ("D_bt05", "skybean_level08.hgr", "D_bt04", None, "bt_skybean08", "bt_skybean08_head"),
    ]
    for dname, lvl_file, right_n, left_n, anim1, anim3 in bt_levels:
        lines = [f"load={lvl_file}", f"right={right_n}"]
        if left_n:
            lines.append(f"left={left_n}")
            lines.append(f"nextlevel={left_n}")
        lines.append("level=3")
        lines.append(f"anim01={anim1}")
        lines.append("anim02=bounce_hover,1")
        if anim3:
            lines.append(f"anim03={anim3}")
        new_props.append((dname, "\r\n".join(lines)))

    for ri in range(5):
        new_props.append((f"road_bt0{ri + 1}", "road=n2,n3"))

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


def _make_flat_ramp_prim(mat_idx: int, world_tx: tuple[float, float, float],
                         stations: list[tuple[float, float]],
                         z_left: float = -10320.0, z_right: float = -9760.0) -> bytes:
    """Build a clean, flat-in-Z ramp collision prim from (world_x, world_y) stations."""
    wx, wy, wz = world_tx
    ly_l = z_left - wz
    ly_r = z_right - wz
    lverts = []
    for xw, yw in stations:
        lx = xw - wx
        lz = -(yw - wy)
        lverts.append((lx, ly_l, lz))
        lverts.append((lx, ly_r, lz))

    bx = min(v[0] for v in lverts)
    by = min(v[1] for v in lverts)
    bz = min(v[2] for v in lverts)
    span = max(
        max(v[0] for v in lverts) - bx,
        max(v[1] for v in lverts) - by,
        max(v[2] for v in lverts) - bz,
        1.0,
    )
    scale = span / 30000.0

    tris = []
    for i in range(len(stations) - 1):
        a, b, c, d = 2 * i, 2 * i + 1, 2 * (i + 1), 2 * (i + 1) + 1
        tris.append((a, c, b))
        tris.append((b, c, d))

    out = bytearray()
    out += struct.pack(">ii", len(lverts), len(tris) * 3)
    out += bytes([2])
    for dt, df in (("DT_POSITION", "V3_16"), ("DT_TEX0", "V2_16")):
        dt_b, df_b = dt.encode("latin1"), df.encode("latin1")
        out += struct.pack(">H", len(dt_b)) + dt_b
        out += struct.pack(">H", len(df_b)) + df_b
    out += struct.pack(">HH", mat_idx, 3)
    out += struct.pack(">4f", scale, bx, by, bz)
    out += struct.pack(">4f", 1.0 / 4096.0, 0.0, 0.0, 0.0)
    for lx, ly, lz in lverts:
        px = int(round((lx - bx) / scale))
        py = int(round((ly - by) / scale))
        pz = int(round((lz - bz) / scale))
        out += struct.pack("<hhhHH", px, py, pz, 0, 0)
    for a, b, c in tris:
        out += struct.pack("<HHH", a, b, c)
    out += bytes([0])  # nbones = 0
    return bytes(out)


def fix_skybean_level05_ramps(buf: bytes) -> bytes:
    """Replace pinched col_hill03/col_hill04 collision meshes with clean flat-in-Z ramps."""
    spos = find_sentinels(buf)
    prims = parse_prims(buf, spos[1] + 4, spos[2])
    meshes, cams, lights, dums, _ = parse_nodes_and_anims(buf, spos)
    all_nodes = meshes + cams + lights + dums

    def world_tx(idx: int) -> tuple[float, float, float]:
        tx, ty, tz = 0.0, 0.0, 0.0
        cur = idx
        while 0 <= cur < len(all_nodes):
            b = all_nodes[cur][1]
            nl = struct.unpack_from(">H", b, 0)[0]
            m = struct.unpack_from(">12f", b, 2 + nl)
            # Only root N_02 etc. has -90 deg X rot; accumulate rotated offset cleanly
            # Actually compute full 3x4 chain:
            cur = struct.unpack_from(">i", b, 2 + nl + 56)[0]
        # Full 3x4 chain
        chain = []
        cur = idx
        while 0 <= cur < len(all_nodes):
            chain.append(cur)
            b = all_nodes[cur][1]
            nl = struct.unpack_from(">H", b, 0)[0]
            cur = struct.unpack_from(">i", b, 2 + nl + 56)[0]
        mat = [1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0]
        for ci in reversed(chain):
            b = all_nodes[ci][1]
            nl = struct.unpack_from(">H", b, 0)[0]
            lm = list(struct.unpack_from(">12f", b, 2 + nl))
            nxt = [0.0] * 12
            for r in range(3):
                for c in range(4):
                    nxt[r * 4 + c] = (
                        mat[r * 4 + 0] * lm[0 * 4 + c]
                        + mat[r * 4 + 1] * lm[1 * 4 + c]
                        + mat[r * 4 + 2] * lm[2 * 4 + c]
                        + (mat[r * 4 + 3] if c == 3 else 0.0)
                    )
            mat = nxt
        return (mat[3], mat[7], mat[11])

    ramp_specs = {
        9: (69, [
            (5400.0, -5917.0), (5700.0, -6184.0), (6000.0, -6423.0),
            (6300.0, -6676.0), (6600.0, -6882.0), (6900.0, -7088.0),
            (7200.0, -7480.0), (7500.0, -7713.0), (7800.0, -7635.0),
            (8100.0, -7600.0),
        ]),
        18: (49, [
            (11010.0, -7953.0), (11300.0, -8186.0), (11600.0, -8520.0),
            (11900.0, -8853.0), (12200.0, -9187.0), (12500.0, -9363.0),
            (12800.0, -9477.0), (13100.0, -9750.0), (13400.0, -9709.0),
            (13756.0, -9654.0),
        ]),
    }
    for mi, (pi, stations) in ramp_specs.items():
        prims[pi] = _make_flat_ramp_prim(2, world_tx(mi), stations)

    out = bytearray(buf[:spos[1] + 4])
    out += struct.pack(">i", len(prims))
    for pb in prims:
        out += pb
    out += buf[spos[2]:]
    return bytes(out)


def main():
    sis_path = "tmp/bounce_touch/Bounce Touch (S60 5th)(Misc).sis"
    sis = sisparse.parse_sis(sis_path)
    files = sis["controller"]["files"]
    payloads = sis["data_units"][sis["controller"].get("data_index", 0)]
    bt = {f["target"].replace("\\", "/").split("/")[-1]: payloads[f["file_index"]] for f in files}

    # Extract BT worldmap sprite sheets under non-colliding names
    for sheet in ("worldmap_sheet_02.ntx", "worldmap_sheet_03.ntx"):
        open(f"build/sis-game/bt_{sheet}", "wb").write(bt[sheet])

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
        open(f"build/sis-game/{dst_name}", "wb").write(cleaned)

    bbv_wm = open("tmp/bbv_worldmap_orig.hgr", "rb").read()
    merged_wm = build_worldmap(bbv_wm, bt["worldmap.hgr"])
    open("build/sis-game/worldmap.hgr", "wb").write(merged_wm)
    print(f"worldmap.hgr updated: {len(bbv_wm)} -> {len(merged_wm)} bytes")


if __name__ == "__main__":
    main()
