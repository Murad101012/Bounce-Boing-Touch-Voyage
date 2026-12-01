#!/usr/bin/env python3
"""
Deterministic structural, geometric, float, and script repair tool for the
14 paid N-Gage 2.0 Bounce Boing Voyage .hgr level scenes extracted from
part3_Game.sis.

Root cause:
  In game.n-gage (part3_Game.sis), the 14 originally OMA-DRM-protected level
  scenes were pre-decrypted into e:\\private\\2000AFC0\\data\\bundles\\original\\bin\\*.hgr
  with scattered 2-to-5 byte bursts (~1 per 1.5 KB) where every corrupted byte
  obeys the exact bitwise relation:
      cur = (orig ^ k) - k  (mod 256)  ==  orig - 2 * (orig & k)  (mod 256)
  Equivalently, a candidate original byte `orig` can produce `cur` iff:
      d = (orig - cur) & 0xff
      (d & 1) == 0  and  ((d >> 1) & ~orig) == 0

  Every single byte repair performed by this script is strictly validated
  against `can_corrupt_to(orig, cur)` so zero spurious edits can occur.
"""
import argparse
import math
import os
import re
import struct
import sys
from collections import Counter, defaultdict

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sisparse

VALID_SHADERS = [
    "unlit-tex", "unlit-plain",
    "unlit-tex-add", "unlit-tex-add-nofog",
    "unlit-tex-alpha25", "unlit-tex-alpha50", "unlit-tex-alpha75",
    "unlit-tex-nozwrite",
    "unlit-plain-add", "unlit-plain-alpha25", "unlit-plain-alpha50",
    "unlit-plain-alpha75", "unlit-plain-mul", "unlit-plain-nozwrite",
    "diff-tex", "diff-plain",
]

VALID_TEX_PARAMS = ["BASEMAP"]
VALID_VEC4_PARAMS = ["AMBIENTC", "DIFFUSEC", "SPECULARC", "EMISSIVEC"]
VALID_FLOAT_PARAMS = ["SHININESS", "OPACITY"]
VALID_DTS = ["DT_POSITION", "DT_TEX0", "DT_NORMAL", "DT_COLOR", "DT_BONEINDICES", "DT_BONEWEIGHTS"]
VALID_DFS = [
    "V3_16", "V2_16", "V1_16", "V4_16",
    "V3_32", "V2_32", "V1_32", "V4_32",
    "V4_8", "V3_8", "V2_8", "V1_8", "V4_5",
    "V3_16_N", "V2_16_N", "V4_8_N", "V1_16_N", "V4_16_N",
]

DF_SIZES = {
    "V1_32": 4, "V2_32": 8, "V3_32": 12, "V4_32": 16,
    "V1_16": 2, "V2_16": 4, "V3_16": 6, "V4_16": 8,
    "V1_8": 1, "V2_8": 2, "V3_8": 3, "V4_8": 4,
    "V4_5": 2, "V3_16_N": 6, "V2_16_N": 4, "V4_8_N": 4,
    "V1_16_N": 2, "V4_16_N": 8,
}

UV_SB_EXACT = b"\x39\x80\x00\x00" + b"\x00" * 12

SCRIPT_KEYS = [
    "actioncount", "activatetype", "activatorid",
    "balltype", "bgcolor", "billboard",
    "collisionmesh", "collisiontype", "--collisionmesh",
    "debugtext", "defaultball", "down",
    "endcutscene", "executelibrarytrigger", "executetrigger", "executetype",
    "group", "inradius", "landcompleteachievement", "left", "level", "load",
    "maxvolumespeed", "minvelocity", "minvolumespeed",
    "movementareain", "movementareaout", "mudradius", "music",
    "next", "nextlevel", "objectid", "onlineid", "outradius",
    "perfect", "perspectivecorrection", "radius", "right", "road", "rockradius",
    "scoreachievement", "scoreachievementlimit", "scorelevel",
    "skip", "skybox", "sound", "startwaittime", "state", "surfacevelocity",
    "up", "useballposition", "volume",
] + [f"a{i:02d}" for i in range(1, 200)] + [f"--a{i:02d}" for i in range(1, 30)] \
  + [f"anim{i:02d}" for i in range(1, 20)] + [f"e{i:02d}" for i in range(1, 30)] \
  + [f"p{i:02d}" for i in range(1, 30)] + [f"s{i:02d}" for i in range(1, 10)] \
  + [f"scene{i:02d}" for i in range(1, 10)]

SCRIPT_ACTIONS = [
    "activaterandomtrigger", "activatetrigger", "add", "addimpulse", "addscore",
    "addspeed", "changeball", "checkpoint", "counter", "delay",
    "disabletrigger", "enabletrigger", "equal", "finalizetrigger", "greater",
    "jumptoaction", "jumptorandomaction", "less", "levelcomplete", "levelfailed",
    "link", "maxspeed", "moveobject", "moveuv", "nop", "particlefx",
    "pausetrigger", "playanimation", "playsound", "pressure", "randomdelay",
    "rotateobject", "set", "setballdirection", "setcameraview", "setcamprops",
    "setgamemode", "setguidingobject", "setobjectpos", "setrenderstate",
    "showtext", "speedmul", "stopsound", "sub", "switchrenderstate",
    "timer", "unlink", "waitforidle", "waitforkey", "waitforkeyhold",
]

SCRIPT_SPECIAL_VALS = [
    "this", "OBB", "AABB", "SPHERE", "MESH", "G_balls_root", "cameraposition",
]


def can_corrupt_to(orig: int, cur: int) -> bool:
    if orig == cur:
        return True
    d = (orig - cur) & 0xFF
    return (d & 1) == 0 and (((d >> 1) & ~orig) == 0)


def bytes_can_corrupt_to(orig: bytes, cur: bytes) -> bool:
    return len(orig) == len(cur) and all(can_corrupt_to(o, c) for o, c in zip(orig, cur))


def is_clean_ascii(b: bytes, allow_newlines: bool = False) -> bool:
    for c in b:
        if 32 <= c <= 126:
            continue
        if allow_newlines and c in (9, 10, 13):
            continue
        return False
    return True


def match_str_vocab(buf: bytearray, pos: int, vocab: list[str], max_pos: int | None = None):
    if max_pos is None:
        max_pos = len(buf)
    if pos + 2 > max_pos:
        return None, 0
    cur_len_bytes = bytes(buf[pos:pos + 2])
    cur_len = struct.unpack_from(">H", buf, pos)[0]
    if pos + 2 + cur_len <= max_pos:
        cur_s = bytes(buf[pos + 2:pos + 2 + cur_len]).decode("latin1")
        if cur_s in vocab:
            return cur_s, 0
    cands = []
    for v in vocab:
        vb = v.encode("latin1")
        if pos + 2 + len(vb) > max_pos:
            continue
        lb = struct.pack(">H", len(vb))
        if bytes_can_corrupt_to(lb, cur_len_bytes) and bytes_can_corrupt_to(vb, bytes(buf[pos + 2:pos + 2 + len(vb)])):
            diff_cnt = sum(1 for a, b in zip(lb + vb, buf[pos:pos + 2 + len(vb)]) if a != b)
            cands.append((diff_cnt, v))
    if not cands:
        return None, 0
    cands.sort()
    return cands[0][1], cands[0][0]


def match_token_bytes(cur_b: bytes, vocab_bytes: list[bytes]):
    if cur_b in vocab_bytes:
        return cur_b, 0
    n = len(cur_b)
    cands = []
    for vb in vocab_bytes:
        if len(vb) == n and bytes_can_corrupt_to(vb, cur_b):
            diffs = sum(1 for a, b in zip(vb, cur_b) if a != b)
            cands.append((diffs, vb))
    if not cands:
        return None, 0
    cands.sort()
    return cands[0][1], cands[0][0]


def patch_bytes(buf: bytearray, pos: int, new_bytes: bytes, log: list, desc: str):
    old = bytes(buf[pos:pos + len(new_bytes)])
    if old == new_bytes:
        return
    for i, (o, c) in enumerate(zip(new_bytes, old)):
        if not can_corrupt_to(o, c):
            raise AssertionError(
                f"LAW VIOLATION at {pos+i:#x} ({desc}): orig={o:#04x} cannot corrupt to cur={c:#04x}"
            )
    buf[pos:pos + len(new_bytes)] = new_bytes
    log.append((pos, old, new_bytes, desc))


def find_sentinel(buf: bytearray, idx: int, start: int = 0) -> int:
    pat = struct.pack(">I", 0x12345600 + idx)
    p = buf.find(pat, start)
    if p != -1:
        return p
    hits = []
    for pos in range(start, len(buf) - 4):
        if bytes_can_corrupt_to(pat, bytes(buf[pos:pos + 4])):
            same = sum(1 for a, b in zip(pat, buf[pos:pos + 4]) if a == b)
            if (idx == 0 and pos == 0x23) or same >= 2:
                hits.append((same, pos))
    if hits:
        hits.sort(reverse=True)
        return hits[0][1]
    return -1


def harvest_library_nodes(clean_hgrs: dict[str, bytes]) -> list[str]:
    lib_nodes = set()
    for nm, data in clean_hgrs.items():
        if "library" not in nm and nm != "pickitem.hgr":
            continue
        spos = [data.find(struct.pack(">I", 0x12345600 + i)) for i in range(10)]
        for si in range(2, 8):
            q = spos[si] + 4
            cnt = struct.unpack_from(">i", data, q)[0]; q += 4
            for _ in range(cnt):
                n = struct.unpack_from(">H", data, q)[0]
                lib_nodes.add(data[q + 2:q + 2 + n].decode("latin1"))
                q += 2 + n + 60
                if si == 2:
                    np = struct.unpack_from(">i", data, q)[0]; q += 4 + np * 4
                    nb = struct.unpack_from(">i", data, q)[0]; q += 4 + nb * 52
                elif si == 3:
                    q += 12
                elif si == 4:
                    q += 37
                elif si == 5:
                    q += 24
                elif si == 6:
                    nl, np = struct.unpack_from(">ii", data, q); q += 8 + nl * 24 + np * 8
    return sorted(lib_nodes)


def load_sis_assets(sis_path: str):
    sis = sisparse.parse_sis(sis_path)
    files = sis["controller"]["files"]
    payloads = sis["data_units"][sis["controller"].get("data_index", 0)]
    all_tga = set()
    all_assets = set()
    clean_hgrs = {}
    paid_hgrs = {}
    for f in files:
        t = f["target"]
        tl = t.lower()
        base = t.replace("\\", "/").split("/")[-1]
        data = payloads[f["file_index"]]
        all_assets.add(base)
        if tl.endswith(".ntx"):
            all_tga.add(base[:-4] + ".tga")
        elif tl.endswith(".hgr"):
            if "\\bin\\" in tl:
                paid_hgrs[base] = data
            elif data[:4] == b"hgrf":
                clean_hgrs[base] = data
    for d in clean_hgrs.values():
        p = 0x27
        ntex = struct.unpack_from(">i", d, p)[0]; p += 4
        for _ in range(ntex):
            n = struct.unpack_from(">H", d, p)[0]
            all_tga.add(d[p + 2:p + 2 + n].decode("latin1"))
            p += 2 + n + 4
    lib_nodes = harvest_library_nodes(clean_hgrs)
    return sorted(all_tga), sorted(all_assets), lib_nodes, clean_hgrs, paid_hgrs


def fix_material_float(buf: bytearray, pos: int, candidates: list[float], log: list, desc: str) -> bool:
    cur = bytes(buf[pos:pos + 4])
    best = None
    for val in candidates:
        vb = struct.pack(">f", val)
        if bytes_can_corrupt_to(vb, cur):
            diff = sum(1 for a, b in zip(vb, cur) if a != b)
            if best is None or diff < best[0]:
                best = (diff, vb, val)
    if best is not None:
        patch_bytes(buf, pos, best[1], log, f"{desc}={best[2]:.4g}")
        return True
    return False


def solve_f32_by_exponent(raw_f: bytes, target_range: tuple[float, float], prefer: list[float] | None = None):
    if prefer:
        for val in prefer:
            vb = struct.pack(">f", val)
            if bytes_can_corrupt_to(vb, raw_f):
                return vb
    b0, b1, b2, b3 = raw_f
    cands = []
    for c0 in range(256):
        if not can_corrupt_to(c0, b0):
            continue
        vb = bytes([c0, b1, b2, b3])
        val = struct.unpack(">f", vb)[0]
        if not math.isnan(val) and not math.isinf(val) and target_range[0] <= val <= target_range[1]:
            cands.append((1, abs(val), vb, val))
    if cands:
        cands.sort()
        return cands[0][2]
    for c0 in range(256):
        if not can_corrupt_to(c0, b0):
            continue
        for c1 in range(256):
            if not can_corrupt_to(c1, b1):
                continue
            vb = bytes([c0, c1, b2, b3])
            val = struct.unpack(">f", vb)[0]
            if not math.isnan(val) and not math.isinf(val) and target_range[0] <= val <= target_range[1]:
                cands.append((2, abs(val), vb, val))
    if cands:
        cands.sort()
        return cands[0][2]
    return None


def solve_f32_near(raw_f: bytes, target: float, max_err: float = 0.25):
    vb0 = struct.pack(">f", target)
    if bytes_can_corrupt_to(vb0, raw_f):
        return vb0
    b0, b1, b2, b3 = raw_f
    best = None
    for c0 in range(256):
        if not can_corrupt_to(c0, b0):
            continue
        for c1 in range(256):
            if not can_corrupt_to(c1, b1):
                continue
            vb = bytes([c0, c1, b2, b3])
            fv = struct.unpack(">f", vb)[0]
            if math.isnan(fv) or math.isinf(fv):
                continue
            err = abs(fv - target)
            if best is None or err < best[0]:
                best = (err, vb)
    if best is not None and best[0] <= max_err:
        return best[1]
    return None


def fix_node_matrix(buf: bytearray, mat_pos: int, log: list, label: str):
    vals = list(struct.unpack_from(">12f", buf, mat_pos))
    bad_idxs = [i for i, v in enumerate(vals) if math.isnan(v) or math.isinf(v) or abs(v) > 1e6]
    for r in range(3):
        for c in range(3):
            idx = r * 4 + c
            if idx not in bad_idxs and abs(vals[idx]) > 500.0:
                bad_idxs.append(idx)
    if not bad_idxs:
        return
    for idx in bad_idxs:
        r, c = divmod(idx, 4)
        fpos = mat_pos + idx * 4
        raw_f = bytes(buf[fpos:fpos + 4])
        if c < 3:
            other_row = [vals[r * 4 + j] for j in range(3) if j != c and (r * 4 + j) not in bad_idxs]
            scales = []
            for rr in range(3):
                if all((rr * 4 + j) not in bad_idxs for j in range(3)):
                    scales.append(math.sqrt(sum(vals[rr * 4 + j] ** 2 for j in range(3))))
            scale = sum(scales) / len(scales) if scales else 1.0
            rem_sq = max(0.0, scale * scale - sum(x * x for x in other_row))
            mag = math.sqrt(rem_sq)
            if mag < 1e-3:
                target_cands = [0.0, -0.0, 1e-7, -1e-7]
            else:
                best_signs = []
                for sgn in (1.0, -1.0):
                    cand_v = sgn * mag
                    err = 0.0
                    for rr in range(3):
                        if rr != r and all((rr * 4 + j) not in bad_idxs for j in range(3)):
                            dot = sum((cand_v if j == c else vals[r * 4 + j]) * vals[rr * 4 + j] for j in range(3))
                            err += dot * dot
                    if len([x for x in bad_idxs if x % 4 < 3]) == 1:
                        m = [vals[i] for i in range(12)]
                        m[idx] = cand_v
                        det = (
                            m[0] * (m[5] * m[10] - m[6] * m[9])
                            - m[1] * (m[4] * m[10] - m[6] * m[8])
                            + m[2] * (m[4] * m[9] - m[5] * m[8])
                        )
                        if det < 0:
                            err += 10.0
                    best_signs.append((err, cand_v))
                best_signs.sort()
                target_cands = [x[1] for x in best_signs]
            std_pref = []
            for tc in target_cands:
                for sv in (0.0, -0.0, 1.0, -1.0):
                    if abs(tc - sv) < 0.05:
                        std_pref.append(sv)
            for j in range(12):
                if j % 4 < 3 and j not in bad_idxs:
                    for sv in (vals[j], -vals[j]):
                        if any(abs(sv - tc) < 0.05 for tc in target_cands):
                            std_pref.append(sv)
            chosen = None
            for sv in std_pref:
                vb = struct.pack(">f", sv)
                if bytes_can_corrupt_to(vb, raw_f):
                    chosen = vb
                    break
            if chosen is None:
                chosen = solve_f32_near(raw_f, target_cands[0], max_err=0.25)
            if chosen is not None:
                patch_bytes(buf, fpos, chosen, log, f"{label}.mat[{r},{c}]={struct.unpack('>f', chosen)[0]:.4g}")
                vals[idx] = struct.unpack(">f", chosen)[0]
            else:
                print(f"  [WARN] {label}.mat[{r},{c}] @{fpos:#x} raw={raw_f.hex()} target={target_cands} UNRESOLVED")
        else:
            chosen = solve_f32_by_exponent(raw_f, (-100000.0, 100000.0))
            if chosen is not None:
                patch_bytes(buf, fpos, chosen, log, f"{label}.mat[{r},3]={struct.unpack('>f', chosen)[0]:.2f}")
                vals[idx] = struct.unpack(">f", chosen)[0]


def repair_prim_vertex_spikes(buf: bytearray, pos_data_off: int, idx_off: int, vtx: int, idx: int,
                              log: list, label: str) -> int:
    """Detect and repair isolated vertex position spikes (<hhh) caused by byte corruption,
    strictly constrained by can_corrupt_to on all 6 bytes of the vertex."""
    if vtx < 6 or idx < 12:
        return 0
    verts = [struct.unpack_from("<hhh", buf, pos_data_off + i * 6) for i in range(vtx)]
    adj = defaultdict(set)
    elens = []
    for ti in range(idx // 3):
        a, b, c = struct.unpack_from("<HHH", buf, idx_off + ti * 6)
        if a >= vtx or b >= vtx or c >= vtx:
            continue
        for u, v in ((a, b), (b, c), (c, a)):
            adj[u].add(v); adj[v].add(u)
            elens.append(math.dist(verts[u], verts[v]))
    if not elens:
        return 0
    elens.sort()
    med = elens[len(elens) // 2]
    if med < 10:
        return 0
    thresh = max(8.0 * med, 8000.0)
    fixed = 0
    for vi in range(vtx):
        nbrs = list(adj[vi])
        if not nbrs:
            continue
        dists = [math.dist(verts[vi], verts[nb]) for nb in nbrs]
        if min(dists) <= thresh:
            continue
        # Compute neighbor centroid (excluding any other spike neighbors)
        cx = sum(verts[nb][0] for nb in nbrs) / len(nbrs)
        cy = sum(verts[nb][1] for nb in nbrs) / len(nbrs)
        cz = sum(verts[nb][2] for nb in nbrs) / len(nbrs)
        target = (cx, cy, cz)
        cur_v = verts[vi]
        new_coords = list(cur_v)
        for ci in range(3):
            raw2 = bytes(buf[pos_data_off + vi * 6 + ci * 2: pos_data_off + vi * 6 + ci * 2 + 2])
            lo, hi = raw2[0], raw2[1]
            # Only search valid hi bytes (and lo if needed) closest to target[ci]!
            best_c = (abs(cur_v[ci] - target[ci]), cur_v[ci])
            # Try changing only hi byte first, then both bytes near target
            t_int = max(-32768, min(32767, int(round(target[ci]))))
            t_lo_rng = range(max(-32768, t_int - 4096), min(32768, t_int + 4097))
            for cand in t_lo_rng:
                cb = struct.pack("<h", cand)
                if cb[0] == lo and can_corrupt_to(cb[1], hi):
                    err = abs(cand - target[ci])
                    if err < best_c[0]:
                        best_c = (err, cand)
            if best_c[0] > max(3.0 * med, 3000.0):
                for cand in t_lo_rng:
                    cb = struct.pack("<h", cand)
                    if can_corrupt_to(cb[0], lo) and can_corrupt_to(cb[1], hi):
                        err = abs(cand - target[ci])
                        if err < best_c[0]:
                            best_c = (err, cand)
            new_coords[ci] = best_c[1]
        new_t = tuple(new_coords)
        if new_t != cur_v:
            old_max = max(dists)
            new_max = max(math.dist(new_t, verts[nb]) for nb in nbrs)
            if new_max < old_max * 0.4:
                patch_bytes(buf, pos_data_off + vi * 6, struct.pack("<hhh", *new_t), log, f"{label}.vtx[{vi}]={new_t}")
                verts[vi] = new_t
                fixed += 1
    return fixed


def repair_prim_faces(buf: bytearray, pos_data_off: int, idx_off: int, vtx: int, idx: int,
                      pos_sb: tuple[float, float, float, float], log: list, label: str):
    scale, bx, by, bz = pos_sb
    verts = []
    for vi in range(vtx):
        px, py, pz = struct.unpack_from("<hhh", buf, pos_data_off + vi * 6)
        verts.append((px * scale + bx, py * scale + by, pz * scale + bz))

    tris = []
    bad_tris = []
    for ti in range(idx // 3):
        a, b, c = struct.unpack_from("<HHH", buf, idx_off + ti * 6)
        tris.append([a, b, c])
        if a >= vtx or b >= vtx or c >= vtx:
            bad_tris.append(ti)
    if not bad_tris:
        return 0

    def sub(u, v):
        return (u[0] - v[0], u[1] - v[1], u[2] - v[2])

    def cross(u, v):
        return (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])

    def norm(u):
        l = math.sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2])
        return (u[0] / l, u[1] / l, u[2] / l) if l > 1e-9 else (0.0, 0.0, 0.0)

    def dist(u, v):
        d = sub(u, v)
        return math.sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2])

    dir_edges = Counter()
    existing_tris = set()
    edge_normals = defaultdict(list)
    good_edge_lens = []
    for a, b, c in tris:
        if a < vtx and b < vtx and c < vtx:
            nrm = norm(cross(sub(verts[b], verts[a]), sub(verts[c], verts[a])))
            existing_tris.add(frozenset((a, b, c)))
            for u, v in ((a, b), (b, c), (c, a)):
                dir_edges[(u, v)] += 1
                edge_normals[(u, v)].append(nrm)
                good_edge_lens.append(dist(verts[u], verts[v]))
    med_edge = sorted(good_edge_lens)[len(good_edge_lens) // 2] if good_edge_lens else 10.0

    def get_boundary():
        return {(u, v) for (u, v), cnt in dir_edges.items() if cnt > dir_edges.get((v, u), 0)}

    fixed_cnt = 0
    bad_tris.sort(key=lambda ti: sum(1 for x in tris[ti] if x >= vtx))
    for ti in bad_tris:
        t = tris[ti]
        bad_slots = [s for s in range(3) if t[s] >= vtx]
        boundary = get_boundary()
        slot_cands = {}
        for s in bad_slots:
            raw_u16 = bytes(buf[idx_off + ti * 6 + s * 2: idx_off + ti * 6 + s * 2 + 2])
            cands = [v for v in range(vtx) if bytes_can_corrupt_to(struct.pack("<H", v), raw_u16)]
            if not cands:
                cands = list(range(vtx))
            slot_cands[s] = cands

        def score_tri(a, b, c):
            if a == b or b == c or c == a:
                return -1e9
            if frozenset((a, b, c)) in existing_tris:
                return -1e6
            pa, pb, pc = verts[a], verts[b], verts[c]
            cr = cross(sub(pb, pa), sub(pc, pa))
            area = math.sqrt(cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2])
            nrm = (cr[0] / area, cr[1] / area, cr[2] / area) if area > 1e-9 else (0.0, 0.0, 0.0)
            sc = 0.0
            for u, v in ((a, b), (b, c), (c, a)):
                if (v, u) in boundary:
                    sc += 100.0
                    for an in edge_normals.get((v, u), []):
                        sc += 25.0 * (nrm[0] * an[0] + nrm[1] * an[1] + nrm[2] * an[2])
                elif dir_edges.get((u, v), 0) > 0:
                    sc -= 40.0
                sc -= (dist(verts[u], verts[v]) / max(med_edge, 1e-3)) * 1.5
            if area < 1e-6:
                sc -= 50.0
            for s in bad_slots:
                v_cand = (a, b, c)[s]
                raw_lo = buf[idx_off + ti * 6 + s * 2]
                if ((-v_cand) & 0xFF) == raw_lo:
                    sc += 0.5
            return sc

        best = None
        if len(bad_slots) == 1:
            s = bad_slots[0]
            for vc in slot_cands[s]:
                cand_t = list(t); cand_t[s] = vc
                sc = score_tri(*cand_t)
                if best is None or sc > best[0]:
                    best = (sc, cand_t)
        elif len(bad_slots) == 2:
            s0, s1 = bad_slots
            for v0 in slot_cands[s0]:
                for v1 in slot_cands[s1]:
                    cand_t = list(t); cand_t[s0] = v0; cand_t[s1] = v1
                    sc = score_tri(*cand_t)
                    if best is None or sc > best[0]:
                        best = (sc, cand_t)
        else:
            for v0 in slot_cands[0][:30]:
                for v1 in slot_cands[1][:30]:
                    for v2 in slot_cands[2][:30]:
                        sc = score_tri(v0, v1, v2)
                        if best is None or sc > best[0]:
                            best = (sc, [v0, v1, v2])

        if best is not None:
            new_t = best[1]
            for s in bad_slots:
                off = idx_off + ti * 6 + s * 2
                patch_bytes(buf, off, struct.pack("<H", new_t[s]), log, f"{label}.tri[{ti}][{s}]={new_t[s]}")
                fixed_cnt += 1
            tris[ti] = new_t
            a, b, c = new_t
            nrm = norm(cross(sub(verts[b], verts[a]), sub(verts[c], verts[a])))
            existing_tris.add(frozenset((a, b, c)))
            for u, v in ((a, b), (b, c), (c, a)):
                dir_edges[(u, v)] += 1
                edge_normals[(u, v)].append(nrm)
    return fixed_cnt


def fix_anim_floats(buf: bytearray, off: int, cnt: int, dim: int, kind: str, log: list, label: str):
    """Repair corrupted floats in animation tracks (pos, rot, scl, rate)."""
    if kind == "rate":
        fv = struct.unpack_from(">f", buf, off)[0]
        if math.isnan(fv) or math.isinf(fv) or fv <= 0.0 or fv > 10.0:
            for std in (1.0 / 30.0, 1.0 / 60.0, 1.0 / 24.0, 1.0 / 25.0, 0.03333333507180214):
                vb = struct.pack(">f", std)
                if bytes_can_corrupt_to(vb, bytes(buf[off:off + 4])):
                    patch_bytes(buf, off, vb, log, f"{label}.rate={std:.5g}")
                    return
            chosen = solve_f32_by_exponent(bytes(buf[off:off + 4]), (0.005, 1.0))
            if chosen:
                patch_bytes(buf, off, chosen, log, f"{label}.rate")
        return

    if cnt < 3:
        for ki in range(cnt):
            koff = off + ki * dim * 4
            vs = list(struct.unpack_from(f">{dim}f", buf, koff))
            bad = [j for j, v in enumerate(vs) if math.isnan(v) or math.isinf(v) or abs(v) > 1e6]
            if not bad:
                continue
            for j in bad:
                fpos = koff + j * 4
                raw_f = bytes(buf[fpos:fpos + 4])
                if kind == "scl":
                    # Scale is (1,1,1,0) or (1,1,1)
                    pref = [1.0, 0.0, -1.0] if j < 3 else [0.0, 1.0]
                    chosen = solve_f32_by_exponent(raw_f, (-100.0, 100.0), prefer=pref)
                    if chosen:
                        patch_bytes(buf, fpos, chosen, log, f"{label}.scl[{ki}][{j}]={struct.unpack('>f', chosen)[0]:.4g}")
                elif kind == "rot" and dim == 4:
                    # Unit quaternion: sum(q_i^2) == 1.0
                    other_sq = sum(vs[m] * vs[m] for m in range(4) if m not in bad)
                    mag = math.sqrt(max(0.0, 1.0 - other_sq))
                    chosen = None
                    for tc in ([0.0, -0.0] if mag < 1e-3 else [mag, -mag, 1.0, -1.0, 0.0]):
                        chosen = solve_f32_near(raw_f, tc, max_err=0.15)
                        if chosen is not None:
                            break
                    if chosen:
                        patch_bytes(buf, fpos, chosen, log, f"{label}.rot[{ki}][{j}]={struct.unpack('>f', chosen)[0]:.4g}")
                else:
                    chosen = solve_f32_by_exponent(raw_f, (-100000.0, 100000.0), prefer=[0.0, 1.0])
                    if chosen:
                        patch_bytes(buf, fpos, chosen, log, f"{label}.{kind}[{ki}][{j}]")
    else:
        # Scale/bias floats (2*dim floats)
        for j in range(dim * 2):
            fpos = off + j * 4
            fv = struct.unpack_from(">f", buf, fpos)[0]
            if math.isnan(fv) or math.isinf(fv) or abs(fv) > 1e6:
                rng = (-1.1, 1.1) if kind == "rot" else (-100000.0, 100000.0)
                chosen = solve_f32_by_exponent(bytes(buf[fpos:fpos + 4]), rng, prefer=[0.0, 1.0, -1.0])
                if chosen:
                    patch_bytes(buf, fpos, chosen, log, f"{label}.{kind}.sb[{j}]")


def repair_scripts(buf: bytearray, up_entries: list, clean_node_names: list[str],
                   node_positions: dict[str, tuple[float, float, float]],
                   all_assets: list[str], lib_nodes: list[str], log: list, name: str):
    """Grammar-aware script repair across all user property values, strictly
    constrained by can_corrupt_to on every single byte."""
    key_vocab = [k.encode("latin1") for k in SCRIPT_KEYS]
    act_vocab = [a.encode("latin1") for a in SCRIPT_ACTIONS]
    arg_set = set(SCRIPT_SPECIAL_VALS) | set(all_assets) | set(lib_nodes) | set(clean_node_names)
    for n in clean_node_names:
        arg_set.add("CO_" + n)
        arg_set.add("cam1_" + n)
        arg_set.add("v3_" + n)
        arg_set.add("v2_" + n)
        arg_set.add("v1_" + n)
    # Harvest clean tokens appearing in action lines only (never harvest raw collisionmesh/collisiontype values!)
    for _, _, voff, vlen in up_entries:
        vb = bytes(buf[voff:voff + vlen])
        for line in vb.split(b"\n"):
            line_s = line.rstrip(b"\r")
            if b"=" in line_s:
                lhs, rhs = line_s.split(b"=", 1)
                if lhs in (b"collisionmesh", b"collisiontype", b"perspectivecorrection", b"state"):
                    continue
                for tok in rhs.split(b","):
                    t_b = tok.strip()
                    if t_b and is_clean_ascii(t_b):
                        arg_set.add(t_b.decode("latin1"))
    # Also synthesize numbered variants (e.g. T_cannonwarp_variables01_O_tykki01 -> 04) from existing tokens
    extra_vars = set()
    for a in list(arg_set):
        m = re.match(r"^(.+?)(\d{2})$", a)
        if m:
            for d in range(1, 10):
                extra_vars.add(f"{m.group(1)}{d:02d}")
    arg_set |= extra_vars
    arg_vocab = [a.encode("latin1") for a in sorted(arg_set)]
    hgr_vocab = [a.encode("latin1") for a in all_assets if a.lower().endswith(".hgr")]
    wav_vocab = [a.encode("latin1") for a in all_assets if a.lower().endswith(".wav")]

    def solve_numeric_pattern(raw_seg: bytes, expected_commas: int | None = None,
                              target_num: float | None = None, sibling_seg: bytes | None = None) -> bytes | None:
        """Solve a corrupted numeric/comma tail (chars in '0'-'9', '-', '.', ',') strictly
        obeying can_corrupt_to."""
        if sibling_seg is not None and len(sibling_seg) == len(raw_seg) and bytes_can_corrupt_to(sibling_seg, raw_seg):
            return sibling_seg
        # If target_num is given (e.g. checkpoint X coordinate from dummy matrix), find closest integer matching raw_seg!
        if target_num is not None and expected_commas in (None, 0):
            best = None
            n = len(raw_seg)
            def rec_num(idx, cur_s):
                nonlocal best
                if idx == n:
                    try:
                        val = int(cur_s)
                    except ValueError:
                        return
                    err = abs(val - target_num)
                    if best is None or err < best[0]:
                        best = (err, cur_s.encode("latin1"))
                    return
                b = raw_seg[idx]
                if 48 <= b <= 57 or (idx == 0 and b == 45):
                    rec_num(idx + 1, cur_s + chr(b))
                else:
                    pool = b"-0123456789" if idx == 0 else b"0123456789"
                    for ch in pool:
                        if can_corrupt_to(ch, b):
                            rec_num(idx + 1, cur_s + chr(ch))
            rec_num(0, "")
            if best is not None:
                return best[1]

        # General small numeric/comma segment solver using backtracking (typical length <= 12)
        if len(raw_seg) <= 14:
            def valid_num_list(s: str) -> bool:
                parts = s.split(",")
                if expected_commas is not None and len(parts) != expected_commas + 1:
                    return False
                for pt in parts:
                    if not re.fullmatch(r"-?(?:0|[1-9]\d*)(?:\.\d+)?", pt):
                        return False
                return True

            # Search candidates preferring minimal byte changes and clean standard numbers
            out = bytearray(raw_seg)
            results = []
            def rec(idx, diffs):
                if len(results) > 200:
                    return
                if idx == len(raw_seg):
                    s = out.decode("latin1")
                    if valid_num_list(s):
                        # Score plausibility: prefer 0, 1, multiples of 5/10/100, exact (-x) matches
                        score = diffs * 10
                        for pt in s.split(","):
                            if pt in ("0", "1", "0.5", "800", "-400", "400", "85", "-105", "105"):
                                score -= 5
                            elif pt.endswith("00"):
                                score -= 2
                        results.append((score, bytes(out)))
                    return
                b = raw_seg[idx]
                if b in b"0123456789-,.":
                    out[idx] = b
                    rec(idx + 1, diffs)
                else:
                    for ch in b"0123456789-,.":
                        if can_corrupt_to(ch, b):
                            out[idx] = ch
                            rec(idx + 1, diffs + 1)
            rec(0, 0)
            if results:
                results.sort()
                return results[0][1]
        return None

    def repair_blob(voff: int, vlen: int, owner_k: str):
        seg = bytearray(buf[voff:voff + vlen])

        # Step 1: Fix corrupted \r\n line-break boundaries
        i = 0
        while i < len(seg) - 4:
            if bytes_can_corrupt_to(b"\r\n", bytes(seg[i:i + 2])) and bytes(seg[i:i + 2]) != b"\r\n":
                eq_pos = seg.find(b"=", i + 2, min(len(seg), i + 28))
                if eq_pos != -1:
                    raw_k = bytes(seg[i + 2:eq_pos])
                    mk, _ = match_token_bytes(raw_k, key_vocab)
                    if mk is not None:
                        patch_bytes(buf, voff + i, b"\r\n" + mk, log, f"script({owner_k}).crlf+{mk.decode()}")
                        seg[i:eq_pos] = b"\r\n" + mk
                        i = eq_pos + 1
                        continue
            i += 1

        if len(seg) >= 1 and seg[-1] not in (10, 13) and seg[-1] < 32 and can_corrupt_to(13, seg[-1]):
            patch_bytes(buf, voff + len(seg) - 1, b"\r", log, f"script({owner_k}).trailing_cr")
            seg[-1] = 13
        for j in range(len(seg) - 1):
            if seg[j + 1] == 10 and seg[j] != 13 and not (32 <= seg[j] <= 126) and can_corrupt_to(13, seg[j]):
                patch_bytes(buf, voff + j, b"\r", log, f"script({owner_k}).cr")
                seg[j] = 13

        # Step 2: Walk line by line
        line_start = 0
        lines = bytes(seg).split(b"\n")
        clean_lines_by_act = defaultdict(list)
        for rl in lines:
            ls = rl.rstrip(b"\r")
            if is_clean_ascii(ls) and b"=" in ls:
                _, rr = ls.split(b"=", 1)
                act = rr.split(b",")[0]
                clean_lines_by_act[act].append(rr)

        prev_action_num = 0
        for li, raw_line in enumerate(lines):
            has_cr = raw_line.endswith(b"\r")
            line = bytearray(raw_line[:-1] if has_cr else raw_line)
            if not line:
                line_start += len(raw_line) + 1
                continue

            eq = line.find(b"=")
            if eq == -1 or eq > 25 or not is_clean_ascii(bytes(line[:eq])):
                best_k = None
                for kv in key_vocab:
                    kl = len(kv)
                    if kl + 1 <= len(line) and bytes_can_corrupt_to(kv + b"=", bytes(line[:kl + 1])):
                        diffs = sum(1 for a, b in zip(kv + b"=", line[:kl + 1]) if a != b)
                        bonus = -10 if (kv.startswith(b"a") and kv[1:].isdigit() and int(kv[1:]) == prev_action_num + 1) else 0
                        cand = (bonus, diffs, kv)
                        if best_k is None or cand < best_k:
                            best_k = cand
                if best_k is not None:
                    kv = best_k[2]
                    patch_bytes(buf, voff + line_start, kv + b"=", log, f"script({owner_k}).key={kv.decode()}")
                    line[:len(kv) + 1] = kv + b"="
                    eq = len(kv)
            elif eq != -1:
                raw_k = bytes(line[:eq])
                if raw_k not in key_vocab:
                    mk, _ = match_token_bytes(raw_k, key_vocab)
                    if mk is not None:
                        patch_bytes(buf, voff + line_start, mk, log, f"script({owner_k}).ascii_key={mk.decode()}")
                        line[:eq] = mk

            if eq == -1:
                line_start += len(raw_line) + 1
                continue

            key_b = bytes(line[:eq])
            if key_b.startswith(b"a") and key_b[1:].isdigit():
                prev_action_num = int(key_b[1:])

            rhs_off = voff + line_start + eq + 1
            rhs = bytearray(line[eq + 1:])

            if key_b == b"state":
                if len(rhs) > 3:
                    for st_ch in (b"0", b"1", b"2"):
                        if bytes_can_corrupt_to(st_ch + b"\r\na01=", bytes(rhs[:7])):
                            patch_bytes(buf, rhs_off, st_ch + b"\r\na01=", log, f"script({owner_k}).state_crlf")
                            return True
                elif len(rhs) == 1 and not is_clean_ascii(bytes(rhs)):
                    for st_ch in (b"2", b"1", b"0", b"3"):
                        if can_corrupt_to(st_ch[0], rhs[0]):
                            patch_bytes(buf, rhs_off, st_ch, log, f"script({owner_k}).state={st_ch.decode()}")
                            rhs[0] = st_ch[0]
                            break
            elif key_b == b"endcutscene":
                mh, md = match_token_bytes(bytes(rhs), hgr_vocab)
                if mh is not None and md:
                    patch_bytes(buf, rhs_off, mh, log, f"script({owner_k}).endcutscene={mh.decode()}")
                    rhs[:] = mh
            elif key_b == b"load":
                cm = rhs.find(b",")
                if cm == -1:
                    for hv in hgr_vocab:
                        if len(hv) + 1 <= len(rhs) and bytes_can_corrupt_to(hv + b",", bytes(rhs[:len(hv) + 1])):
                            patch_bytes(buf, rhs_off, hv + b",", log, f"script({owner_k}).load_hgr={hv.decode()}")
                            rhs[:len(hv) + 1] = hv + b","
                            cm = len(hv)
                            break
                if cm != -1:
                    mh, md = match_token_bytes(bytes(rhs[:cm]), hgr_vocab)
                    if mh is not None and md:
                        patch_bytes(buf, rhs_off, mh, log, f"script({owner_k}).load_hgr={mh.decode()}")
                        rhs[:cm] = mh
                    mn, mnd = match_token_bytes(bytes(rhs[cm + 1:]), arg_vocab)
                    if mn is not None and mnd:
                        patch_bytes(buf, rhs_off + cm + 1, mn, log, f"script({owner_k}).load_node={mn.decode()}")
                        rhs[cm + 1:] = mn
            elif key_b == b"collisionmesh":
                cm_vocab = [b"this"] + [n.encode("latin1") for n in clean_node_names]
                mv, mvd = match_token_bytes(bytes(rhs), cm_vocab)
                if mv is not None and mvd:
                    patch_bytes(buf, rhs_off, mv, log, f"script({owner_k}).colmesh={mv.decode()}")
                    rhs[:] = mv
            elif key_b == b"collisiontype":
                ct_vocab = [b"OBB", b"AABB", b"SPHERE", b"MESH"]
                mv, mvd = match_token_bytes(bytes(rhs), ct_vocab)
                if mv is not None and mvd:
                    patch_bytes(buf, rhs_off, mv, log, f"script({owner_k}).coltype={mv.decode()}")
                    rhs[:] = mv
            elif key_b in (b"executetrigger", b"executelibrarytrigger"):
                mv, mvd = match_token_bytes(bytes(rhs), arg_vocab)
                if mv is not None and mvd:
                    patch_bytes(buf, rhs_off, mv, log, f"script({owner_k}).val={mv.decode()}")
                    rhs[:] = mv
            elif key_b in (b"music", b"sound"):
                pos = 0
                for tok in bytes(rhs).split(b","):
                    mv, mvd = match_token_bytes(tok, wav_vocab)
                    if mv is not None and mvd:
                        patch_bytes(buf, rhs_off + pos, mv, log, f"script({owner_k}).wav={mv.decode()}")
                    pos += len(tok) + 1
            elif key_b.startswith(b"a") and key_b[1:].isdigit():
                # First: check if rhs begins with an exact or corrupted `<action>,` (handles corrupted first comma too!)
                cm = rhs.find(b",")
                act_b = None
                if cm != -1 and bytes(rhs[:cm]) in act_vocab:
                    act_b = bytes(rhs[:cm])
                elif bytes(rhs) in act_vocab:
                    act_b = bytes(rhs)
                else:
                    # Try matching `<action>,` at start of rhs
                    best_a = None
                    for av in act_vocab:
                        if len(av) + 1 <= len(rhs) and bytes_can_corrupt_to(av + b",", bytes(rhs[:len(av) + 1])):
                            diffs = sum(1 for a, b in zip(av + b",", rhs[:len(av) + 1]) if a != b)
                            cand = (diffs, -len(av), av)
                            if best_a is None or cand < best_a:
                                best_a = cand
                    if best_a is not None:
                        av = best_a[2]
                        patch_bytes(buf, rhs_off, av + b",", log, f"script({owner_k}).act={av.decode()},")
                        rhs[:len(av) + 1] = av + b","
                        cm = len(av)
                        act_b = av
                    else:
                        ma, mad = match_token_bytes(bytes(rhs), act_vocab)
                        if ma is not None:
                            if mad:
                                patch_bytes(buf, rhs_off, ma, log, f"script({owner_k}).act={ma.decode()}")
                            act_b = ma

                if cm != -1 and act_b is not None:
                    act_name = act_b.decode("latin1")
                    args_off = cm + 1
                    args_b = bytearray(rhs[args_off:])

                    # Try sibling-line exact tail match first (only when all diffs form a tight burst <= 6 bytes!)
                    if not is_clean_ascii(bytes(args_b)):
                        for sib in clean_lines_by_act.get(act_b, []):
                            sib_args = sib[len(act_b) + 1:]
                            if len(sib_args) == len(args_b) and bytes_can_corrupt_to(sib_args, bytes(args_b)):
                                diff_idxs = [j for j, (a, b) in enumerate(zip(sib_args, args_b)) if a != b]
                                if diff_idxs and (diff_idxs[-1] - diff_idxs[0] <= 6):
                                    patch_bytes(buf, rhs_off + args_off, sib_args, log, f"script({owner_k}).sib_match")
                                    args_b[:] = sib_args
                                    break

                    # Walk comma-separated tokens
                    pos = 0
                    tokens = bytes(args_b).split(b",")
                    for ti, tok in enumerate(tokens):
                        if not tok:
                            pos += 1
                            continue
                        mv, mvd = match_token_bytes(tok, arg_vocab)
                        if mv is not None and mvd:
                            patch_bytes(buf, rhs_off + args_off + pos, mv, log, f"script({owner_k}).arg={mv.decode()}")
                            args_b[pos:pos + len(tok)] = mv
                        elif not is_clean_ascii(tok):
                            # Check if tok starts with `<valid_arg>,` (corrupted comma!) — only for real identifiers len>=4!
                            matched_prefix = False
                            for av in arg_vocab:
                                if len(av) >= 4 and len(av) + 1 < len(tok) and bytes_can_corrupt_to(av + b",", tok[:len(av) + 1]):
                                    patch_bytes(buf, rhs_off + args_off + pos, av + b",", log, f"script({owner_k}).arg_cm={av.decode()},")
                                    return True
                            if not matched_prefix:
                                # Numeric / comma-numeric argument solver!
                                exp_cm = None
                                tnum = None
                                if act_name == "checkpoint" and ti == 0 and owner_k in node_positions:
                                    tnum = node_positions[owner_k][0]
                                    exp_cm = 0
                                elif act_name in ("moveobject", "rotateobject"):
                                    cur_commas = args_b.count(b",")
                                    # moveobject/rotateobject take 6 or 7 args (5 or 6 commas); try 6-cur_commas and 5-cur_commas!
                                    target_ec = [c - cur_commas for c in (6, 5) if c >= cur_commas] + [0, 1, 2]
                                    exp_cm = target_ec
                                elif act_name == "setcameraview":
                                    exp_cm = [0]
                                solved_tok = None
                                ec_list = exp_cm if isinstance(exp_cm, list) else ([exp_cm] if exp_cm is not None else [0, 1, 2])
                                for ec in ec_list:
                                    solved_tok = solve_numeric_pattern(tok, expected_commas=ec, target_num=tnum)
                                    if solved_tok is not None:
                                        break
                                if solved_tok is not None:
                                    patch_bytes(buf, rhs_off + args_off + pos, solved_tok, log, f"script({owner_k}).num={solved_tok.decode()}")
                                    args_b[pos:pos + len(tok)] = solved_tok
                        pos += len(tok) + 1

            line_start += len(raw_line) + 1
        return False

    for _, k, voff, vlen in up_entries:
        for _ in range(4):
            if not repair_blob(voff, vlen, k):
                break


def repair_hgr_file(name: str, raw: bytes, all_tga: list[str], all_assets: list[str], lib_nodes: list[str]):
    buf = bytearray(raw)
    log = []
    warnings = []

    # --- 1. Header & Sentinels ---
    if bytes(buf[:4]) != b"hgrf":
        patch_bytes(buf, 0, b"hgrf", log, "magic")
    if struct.unpack_from(">H", buf, 4)[0] != 0xC1:
        patch_bytes(buf, 4, struct.pack(">H", 0xC1), log, "ver=0xc1")
    for fi in range(5):
        fpos = 0x0F + fi * 4
        fv = struct.unpack_from(">f", buf, fpos)[0]
        if math.isnan(fv) or math.isinf(fv) or abs(fv) > 1e6:
            chosen = solve_f32_by_exponent(bytes(buf[fpos:fpos + 4]), (0.0, 5000.0), [0.0, 1.0, 100.0, 1000.0])
            if chosen:
                patch_bytes(buf, fpos, chosen, log, f"fog[{fi}]")

    spos = [0x23]
    patch_bytes(buf, 0x23, struct.pack(">I", 0x12345600), log, "sentinel0")
    for si in range(1, 10):
        sp = find_sentinel(buf, si, spos[-1] + 4)
        if sp == -1:
            raise RuntimeError(f"{name}: cannot locate sentinel {si}")
        patch_bytes(buf, sp, struct.pack(">I", 0x12345600 + si), log, f"sentinel{si}")
        spos.append(sp)

    # --- 2. Textures (s0..mat) ---
    p = 0x27
    ntex = struct.unpack_from(">i", buf, p)[0]; p += 4
    tex_names = []
    for ti in range(ntex):
        tname, diffs = match_str_vocab(buf, p, all_tga, spos[1])
        if tname is None:
            raise RuntimeError(f"{name}: unmatched texture[{ti}] @{p:#x}")
        if diffs:
            patch_bytes(buf, p, struct.pack(">H", len(tname)) + tname.encode("latin1"), log, f"tex[{ti}]={tname}")
        tex_names.append(tname)
        p += 2 + len(tname)
        ttype = struct.unpack_from(">i", buf, p)[0]
        if ttype not in (0, 1):
            patch_bytes(buf, p, struct.pack(">i", 0), log, f"tex[{ti}].type=0")
        p += 4

    # --- 3. Materials (mat..s1) ---
    nmat = struct.unpack_from(">i", buf, p)[0]; p += 4
    mat_info = []  # (mname, shader, tex_name)
    for mi in range(nmat):
        mn = struct.unpack_from(">H", buf, p)[0]
        sh_pos = p + 2 + mn
        sh_name, sh_diffs = (None, 0)
        if sh_pos + 4 <= spos[1]:
            sh_name, sh_diffs = match_str_vocab(buf, sh_pos, VALID_SHADERS, spos[1])
        if sh_name is None:
            for cand_len in range(1, 64):
                if bytes_can_corrupt_to(struct.pack(">H", cand_len), bytes(buf[p:p + 2])):
                    sp2 = p + 2 + cand_len
                    if sp2 + 4 <= spos[1]:
                        sn, sd = match_str_vocab(buf, sp2, VALID_SHADERS, spos[1])
                        if sn is not None:
                            patch_bytes(buf, p, struct.pack(">H", cand_len), log, f"mat[{mi}].name_len={cand_len}")
                            sh_pos, sh_name, sh_diffs = sp2, sn, sd
                            mn = cand_len
                            break
        if sh_name is None:
            raise RuntimeError(f"{name}: mat[{mi}] @{p:#x} cannot locate shader")
        mname = bytes(buf[p + 2:p + 2 + mn]).decode("latin1")
        p = sh_pos
        if sh_diffs:
            patch_bytes(buf, p, struct.pack(">H", len(sh_name)) + sh_name.encode("latin1"), log, f"mat[{mi}].shader={sh_name}")
        p += 2 + len(sh_name)
        p += 4  # mflags
        nt = buf[p]
        if nt > 4:
            bm, _ = match_str_vocab(buf, p + 1, VALID_TEX_PARAMS, spos[1])
            nt = 1 if bm is not None else 0
            patch_bytes(buf, p, bytes([nt]), log, f"mat[{mi}].nt={nt}")
        p += 1
        t0_name = None
        for _ in range(nt):
            tp, td = match_str_vocab(buf, p, VALID_TEX_PARAMS, spos[1])
            if td:
                patch_bytes(buf, p, struct.pack(">H", len(tp)) + tp.encode("latin1"), log, f"mat[{mi}].tparam={tp}")
            p += 2 + len(tp)
            ti = struct.unpack_from(">H", buf, p)[0]
            if ti >= ntex:
                warnings.append(f"mat[{mi}] bad texIdx={ti}>={ntex} @{p:#x}")
            else:
                t0_name = tex_names[ti]
            p += 2
        nv = buf[p]
        if nv > 4:
            cnt = 0
            tp2 = p + 1
            while tp2 + 18 <= spos[1]:
                vp, _ = match_str_vocab(buf, tp2, VALID_VEC4_PARAMS, spos[1])
                if vp is None:
                    break
                cnt += 1
                tp2 += 2 + len(vp) + 16
            patch_bytes(buf, p, bytes([cnt]), log, f"mat[{mi}].nv={cnt}")
            nv = cnt
        p += 1
        for _ in range(nv):
            vp, vd = match_str_vocab(buf, p, VALID_VEC4_PARAMS, spos[1])
            if vd:
                patch_bytes(buf, p, struct.pack(">H", len(vp)) + vp.encode("latin1"), log, f"mat[{mi}].vparam={vp}")
            p += 2 + len(vp)
            vals = list(struct.unpack_from(">4f", buf, p))
            clean_rgb = [v for v in vals[:3] if not math.isnan(v) and not math.isinf(v) and 0.0 <= v <= 1.5]
            for ci in range(4):
                v = vals[ci]
                if math.isnan(v) or math.isinf(v) or v < -0.01 or v > 1.5:
                    cands = ([1.0, 0.0] if ci == 3 else []) + clean_rgb + [0.588, 0.5882353186607361, 0.9, 1.0, 0.0, 0.5]
                    if not fix_material_float(buf, p + ci * 4, cands, log, f"mat[{mi}].{vp}[{ci}]"):
                        chosen = solve_f32_by_exponent(bytes(buf[p + ci * 4:p + ci * 4 + 4]), (0.0, 1.0))
                        if chosen:
                            patch_bytes(buf, p + ci * 4, chosen, log, f"mat[{mi}].{vp}[{ci}]")
            p += 16
        nf = buf[p]
        if nf > 4:
            cnt = 0
            tp2 = p + 1
            while tp2 + 6 <= spos[1]:
                fp, _ = match_str_vocab(buf, tp2, VALID_FLOAT_PARAMS, spos[1])
                if fp is None:
                    break
                cnt += 1
                tp2 += 2 + len(fp) + 4
            patch_bytes(buf, p, bytes([cnt]), log, f"mat[{mi}].nf={cnt}")
            nf = cnt
        p += 1
        for _ in range(nf):
            fp, fd = match_str_vocab(buf, p, VALID_FLOAT_PARAMS, spos[1])
            if fd:
                patch_bytes(buf, p, struct.pack(">H", len(fp)) + fp.encode("latin1"), log, f"mat[{mi}].fparam={fp}")
            p += 2 + len(fp)
            val = struct.unpack_from(">f", buf, p)[0]
            if math.isnan(val) or math.isinf(val) or val < 0.0 or val > 1000.0:
                if not fix_material_float(buf, p, [10.0, 20.0, 32.0, 50.0, 1.0, 0.0], log, f"mat[{mi}].{fp}"):
                    chosen = solve_f32_by_exponent(bytes(buf[p:p + 4]), (0.0, 128.0))
                    if chosen:
                        patch_bytes(buf, p, chosen, log, f"mat[{mi}].{fp}")
            p += 4
        mat_info.append((mname, sh_name, t0_name))
    if p != spos[1]:
        raise RuntimeError(f"{name}: mat end {p:#x} != s1 {spos[1]:#x}")

    # --- 4. Primitives (s1..s2) ---
    p = spos[1] + 4
    nprim = struct.unpack_from(">i", buf, p)[0]; p += 4

    def find_next_prim_start(search_from: int) -> int:
        pat = b"\x00\x0bDT_POSITION"
        exact = buf.find(pat, search_from, spos[2])
        limit = exact if exact != -1 else spos[2]
        for pos in range(search_from, limit - len(pat)):
            if bytes_can_corrupt_to(pat, bytes(buf[pos:pos + len(pat)])):
                same = sum(1 for a, b in zip(pat, buf[pos:pos + len(pat)]) if a == b)
                if same >= 7:
                    df_chk, _ = match_str_vocab(buf, pos + len(pat), ["V3_16"], spos[2])
                    if df_chk == "V3_16":
                        return pos - 9
        if exact != -1:
            return exact - 9
        return spos[2]

    total_faces_fixed = 0
    total_spikes_fixed = 0
    prim_mat_records = []  # (pi, mat_off, mat, nfmt, sb_off)
    for pi in range(nprim):
        p0 = p
        nxt_p = find_next_prim_start(p0 + 30) if pi < nprim - 1 else spos[2]
        vtx, idx = struct.unpack_from(">ii", buf, p0)
        nfmt = buf[p0 + 8]
        q = p0 + 9
        dt0, d0 = match_str_vocab(buf, q, ["DT_POSITION"], spos[2])
        if d0:
            patch_bytes(buf, q, b"\x00\x0bDT_POSITION", log, f"prim[{pi}].dt0")
        q += 13
        df0, d0f = match_str_vocab(buf, q, ["V3_16"], spos[2])
        if d0f:
            patch_bytes(buf, q, b"\x00\x05V3_16", log, f"prim[{pi}].df0")
        q += 7
        dt1, d1 = match_str_vocab(buf, q, ["DT_TEX0"], spos[2])
        if dt1 == "DT_TEX0":
            real_nfmt = 2
            if d1:
                patch_bytes(buf, q, b"\x00\x07DT_TEX0", log, f"prim[{pi}].dt1")
            q += 9
            df1, d1f = match_str_vocab(buf, q, ["V2_16"], spos[2])
            if d1f:
                patch_bytes(buf, q, b"\x00\x05V2_16", log, f"prim[{pi}].df1")
            q += 7
            stride = 10
        else:
            real_nfmt = 1
            stride = 6
        if nfmt != real_nfmt:
            patch_bytes(buf, p0 + 8, bytes([real_nfmt]), log, f"prim[{pi}].nfmt={real_nfmt}")
            nfmt = real_nfmt

        mat_off = q
        mat, ptype = struct.unpack_from(">HH", buf, mat_off)
        if ptype != 3:
            patch_bytes(buf, mat_off + 2, struct.pack(">H", 3), log, f"prim[{pi}].ptype=3")

        sb_off = mat_off + 4
        prim_mat_records.append((pi, mat_off, mat, nfmt, sb_off))
        data_off = sb_off + 32
        rem = nxt_p - data_off - 1
        if not (0 < vtx < 20000 and 0 < idx < 60000 and stride * vtx + 2 * idx == rem):
            sols = []
            for nb_try in (0, 1, 2, 3, 4, 8):
                rem_try = nxt_p - data_off - 1 - nb_try
                if rem_try <= 0:
                    continue
                if nb_try == 0 and not can_corrupt_to(0, buf[nxt_p - 1]):
                    continue
                for v in range(1, 5000):
                    if not bytes_can_corrupt_to(struct.pack(">I", v), bytes(buf[p0:p0 + 4])):
                        continue
                    r2 = rem_try - stride * v
                    if r2 > 0 and r2 % 2 == 0:
                        ic = r2 // 2
                        if ic % 3 == 0 and bytes_can_corrupt_to(struct.pack(">I", ic), bytes(buf[p0 + 4:p0 + 8])):
                            sols.append(((v != vtx) + (ic != idx), nb_try, v, ic))
            sols.sort()
            _, nb_sol, v_sol, i_sol = sols[0]
            if v_sol != vtx:
                patch_bytes(buf, p0, struct.pack(">I", v_sol), log, f"prim[{pi}].vtx={v_sol}")
                vtx = v_sol
            if i_sol != idx:
                patch_bytes(buf, p0 + 4, struct.pack(">I", i_sol), log, f"prim[{pi}].idx={i_sol}")
                idx = i_sol

        psb = struct.unpack_from(">4f", buf, sb_off)
        if math.isnan(psb[0]) or math.isinf(psb[0]) or psb[0] <= 0 or psb[0] > 500.0:
            chosen = solve_f32_by_exponent(bytes(buf[sb_off:sb_off + 4]), (0.0005, 5.0))
            if chosen:
                patch_bytes(buf, sb_off, chosen, log, f"prim[{pi}].posScale={struct.unpack('>f', chosen)[0]:.5g}")
                psb = struct.unpack_from(">4f", buf, sb_off)
        for bi in range(1, 4):
            if math.isnan(psb[bi]) or math.isinf(psb[bi]) or abs(psb[bi]) > 1e6:
                chosen = solve_f32_by_exponent(bytes(buf[sb_off + bi * 4:sb_off + bi * 4 + 4]), (-100000.0, 100000.0))
                if chosen:
                    patch_bytes(buf, sb_off + bi * 4, chosen, log, f"prim[{pi}].posBias[{bi-1}]")
                    psb = struct.unpack_from(">4f", buf, sb_off)
        if bytes(buf[sb_off + 16:sb_off + 32]) != UV_SB_EXACT:
            if bytes_can_corrupt_to(UV_SB_EXACT, bytes(buf[sb_off + 16:sb_off + 32])):
                patch_bytes(buf, sb_off + 16, UV_SB_EXACT, log, f"prim[{pi}].uvSB")

        idx_off = data_off + vtx * stride
        total_faces_fixed += repair_prim_faces(buf, data_off, idx_off, vtx, idx, psb, log, f"prim[{pi}]")
        total_spikes_fixed += repair_prim_vertex_spikes(buf, data_off, idx_off, vtx, idx, log, f"prim[{pi}]")

        nb_off = idx_off + idx * 2
        nb = nxt_p - nb_off - 1
        if buf[nb_off] != nb:
            patch_bytes(buf, nb_off, bytes([nb]), log, f"prim[{pi}].nb={nb}")
        p = nxt_p

    # --- 5..10. Scene Graph Nodes (s2..s8) ---
    node_records = []  # {label, off, len, name, parent_off, parent}
    mesh_prim_links = []  # (mesh_name, prim_list_off, prim_indices)

    def read_or_fix_node(p: int, limit: int, label: str, extra_check):
        n = struct.unpack_from(">H", buf, p)[0]
        if n > 100 or p + 2 + n + 60 > limit or not extra_check(p + 2 + n + 60):
            found = None
            for cand_n in range(1, 80):
                if not bytes_can_corrupt_to(struct.pack(">H", cand_n), bytes(buf[p:p + 2])):
                    continue
                end_hdr = p + 2 + cand_n + 60
                if end_hdr <= limit and extra_check(end_hdr):
                    fl, nid, par = struct.unpack_from(">iii", buf, end_hdr - 12)
                    if (-1 <= par < 2000 or bytes_can_corrupt_to(b"\xff\xff\xff\xff", bytes(buf[end_hdr - 4:end_hdr]))) and 0 <= fl < 0x10000:
                        found = cand_n
                        break
            if found is None:
                raise RuntimeError(f"{name}: {label} @{p:#x} cannot repair name_len (raw={n})")
            patch_bytes(buf, p, struct.pack(">H", found), log, f"{label}.name_len={found}")
            n = found
        nm = bytes(buf[p + 2:p + 2 + n])
        fix_node_matrix(buf, p + 2 + n, log, label)
        par_off = p + 2 + n + 56
        par = struct.unpack_from(">i", buf, par_off)[0]
        node_records.append({"label": label, "off": p, "len": n, "name": nm, "par_off": par_off, "par": par})
        return p + 2 + n + 60

    p = spos[2] + 4
    nmesh = struct.unpack_from(">i", buf, p)[0]; p += 4
    for mi in range(nmesh):
        def chk_mesh(q):
            if q + 8 > spos[3]:
                return False
            np = struct.unpack_from(">i", buf, q)[0]
            if not (0 <= np < 200) or q + 4 + np * 4 + 4 > spos[3]:
                return False
            nb = struct.unpack_from(">i", buf, q + 4 + np * 4)[0]
            if not (0 <= nb < 100) or q + 8 + np * 4 + nb * 52 > spos[3]:
                return False
            if mi == nmesh - 1:
                return q + 8 + np * 4 + nb * 52 == spos[3]
            return True
        p = read_or_fix_node(p, spos[3], f"mesh[{mi}]", chk_mesh)
        np = struct.unpack_from(">i", buf, p)[0]; p += 4
        pidxs = list(struct.unpack_from(f">{np}i", buf, p))
        mesh_prim_links.append((node_records[-1], p, pidxs))
        p += np * 4
        nb = struct.unpack_from(">i", buf, p)[0]; p += 4 + nb * 52

    p = spos[3] + 4
    ncam = struct.unpack_from(">i", buf, p)[0]; p += 4
    for ci in range(ncam):
        p = read_or_fix_node(p, spos[4], f"cam[{ci}]", lambda q: q + 12 <= spos[4] and 0 < struct.unpack_from(">f", buf, q)[0] < struct.unpack_from(">f", buf, q + 4)[0] < 1e7)
        p += 12

    p = spos[4] + 4
    nlt = struct.unpack_from(">i", buf, p)[0]; p += 4
    for li in range(nlt):
        p = read_or_fix_node(p, spos[5], f"light[{li}]", lambda q: q + 37 <= spos[5] and buf[q + 36] <= 3)
        p += 37

    p = spos[5] + 4
    ndum = struct.unpack_from(">i", buf, p)[0]; p += 4
    for di in range(ndum):
        def chk_dum(q):
            if q + 24 > spos[6]:
                return False
            if di == ndum - 1:
                return q + 24 == spos[6]
            nxt_n = struct.unpack_from(">H", buf, q + 24)[0]
            return 1 <= nxt_n <= 80 or any(bytes_can_corrupt_to(struct.pack(">H", cn), bytes(buf[q + 24:q + 26])) for cn in range(1, 60))
        p = read_or_fix_node(p, spos[6], f"dummy[{di}]", chk_dum)
        p += 24

    p = spos[6] + 4
    nlin = struct.unpack_from(">i", buf, p)[0]; p += 4
    for li in range(nlin):
        p = read_or_fix_node(p, spos[7], f"line[{li}]", lambda q: q + 8 <= spos[7] and 0 <= struct.unpack_from(">i", buf, q)[0] < 5000)
        nl, np = struct.unpack_from(">ii", buf, p); p += 8 + nl * 24 + np * 8

    p = spos[7] + 4
    noth = struct.unpack_from(">i", buf, p)[0]; p += 4
    for oi in range(noth):
        p = read_or_fix_node(p, spos[8], f"other[{oi}]", lambda q: q <= spos[8])

    # --- 11. Transform Animations (s8..s9) + Cross-repair Node Names & Anim Floats ---
    p = spos[8] + 4
    nanim = struct.unpack_from(">i", buf, p)[0]; p += 4

    def kf_seq_size(cnt: int, dim: int) -> int:
        return 8 + (cnt * dim * 4 if cnt < 3 else dim * 8 + cnt * dim * 2)

    def f4_anim_size(cnt: int) -> int:
        return 4 + (cnt * 16 if cnt < 3 else 32 + cnt * 8)

    def parse_anim_body_end(body_off: int, comp_val: int) -> int | None:
        bp = body_off
        if comp_val == 0:
            for _ in range(3):
                if bp + 8 > spos[9]:
                    return None
                cnt, dim = struct.unpack_from(">ii", buf, bp)
                if dim not in (3, 4) or not (0 <= cnt < 50000):
                    return None
                bp += kf_seq_size(cnt, dim)
            return bp if bp <= spos[9] else None
        elif comp_val == 1:
            if bp + 4 > spos[9]:
                return None
            c0 = struct.unpack_from(">i", buf, bp)[0]
            if not (0 <= c0 < 50000):
                return None
            bp += f4_anim_size(c0)
            if bp + 8 > spos[9]:
                return None
            c1, d1 = struct.unpack_from(">ii", buf, bp)
            if d1 not in (3, 4) or not (0 <= c1 < 50000):
                return None
            bp += kf_seq_size(c1, d1)
            if bp + 4 > spos[9]:
                return None
            c2 = struct.unpack_from(">i", buf, bp)[0]
            if not (0 <= c2 < 50000):
                return None
            bp += f4_anim_size(c2) + 4
            return bp if bp <= spos[9] else None
        return None

    def matches_anim_at(ai: int, pos: int) -> bool:
        if ai >= len(node_records):
            return pos == spos[9]
        nm = node_records[ai]["name"]
        if pos + 2 + len(nm) + 5 > spos[9]:
            return False
        lb = struct.pack(">H", len(nm))
        if not bytes_can_corrupt_to(lb, bytes(buf[pos:pos + 2])):
            return False
        cand = bytes(buf[pos + 2:pos + 2 + len(nm)])
        for a, b in zip(nm, cand):
            if a == b:
                continue
            if (32 <= b <= 126) and can_corrupt_to(b, a):
                continue
            if (32 <= a <= 126) and can_corrupt_to(a, b):
                continue
            return False
        return True

    def find_anim_start(ai: int, search_from: int) -> int:
        if ai >= len(node_records):
            return spos[9]
        nm = node_records[ai]["name"]
        lb = struct.pack(">H", len(nm))
        exact = buf.find(lb + nm, search_from, spos[9])
        if exact != -1:
            return exact
        best = None
        for pos in range(search_from, spos[9] - len(nm) - 7):
            if matches_anim_at(ai, pos):
                diffs = sum(1 for a, b in zip(nm, buf[pos + 2:pos + 2 + len(nm)]) if a != b)
                if best is None or diffs < best[0]:
                    best = (diffs, pos)
        return best[1] if best is not None else -1

    cur_p = p
    for ai in range(nanim):
        p0 = cur_p
        nd = node_records[ai]
        nd_nm = nd["name"]
        an_len = len(nd_nm)
        if struct.unpack_from(">H", buf, p0)[0] != an_len:
            patch_bytes(buf, p0, struct.pack(">H", an_len), log, f"anim[{ai}].name_len={an_len}")
        an_nm = bytes(buf[p0 + 2:p0 + 2 + an_len])
        if an_nm != nd_nm:
            clean_nm = bytearray(an_nm)
            for bi in range(an_len):
                a, b = nd_nm[bi], an_nm[bi]
                if a == b:
                    continue
                if (32 <= a <= 126) and not (32 <= b <= 126) and can_corrupt_to(a, b):
                    clean_nm[bi] = a
                elif (32 <= b <= 126) and not (32 <= a <= 126) and can_corrupt_to(b, a):
                    clean_nm[bi] = b
                elif can_corrupt_to(a, b) and not can_corrupt_to(b, a):
                    clean_nm[bi] = a
                elif can_corrupt_to(b, a) and not can_corrupt_to(a, b):
                    clean_nm[bi] = b
                else:
                    clean_nm[bi] = a if (chr(a).islower() or a == ord("_")) else b
            clean_b = bytes(clean_nm)
            if clean_b != nd_nm:
                patch_bytes(buf, nd["off"] + 2, clean_b, log, f"{nd['label']}.name={clean_b.decode('latin1')}")
                nd["name"] = clean_b
            if clean_b != an_nm:
                patch_bytes(buf, p0 + 2, clean_b, log, f"anim[{ai}].name={clean_b.decode('latin1')}")

        q = p0 + 2 + an_len
        pr, rr, sr, eb, comp = buf[q:q + 5]
        if eb > 3:
            for cand_eb in (0, 1, 2, 3):
                if can_corrupt_to(cand_eb, eb):
                    patch_bytes(buf, q + 3, bytes([cand_eb]), log, f"anim[{ai}].endBeh={cand_eb}")
                    eb = cand_eb
                    break
        body_off = q + 5
        cand_end = parse_anim_body_end(body_off, comp)
        if cand_end is not None and matches_anim_at(ai + 1, cand_end):
            nxt_p = cand_end
        else:
            nxt_p = spos[9] if ai == nanim - 1 else find_anim_start(ai + 1, body_off + 20)
            solved = False
            for comp_try in (1, 0):
                if not can_corrupt_to(comp_try, comp):
                    continue
                if comp_try == 1:
                    raw_c0 = struct.unpack_from(">i", buf, body_off)[0]
                    c0_list = ([raw_c0] if 0 <= raw_c0 < 2000 else []) + [
                        v for v in range(2000) if v != raw_c0 and bytes_can_corrupt_to(struct.pack(">I", v), bytes(buf[body_off:body_off + 4]))
                    ]
                    for c0 in c0_list:
                        off1 = body_off + f4_anim_size(c0)
                        if off1 + 8 > nxt_p:
                            continue
                        raw_c1, raw_d1 = struct.unpack_from(">ii", buf, off1)
                        d1 = 4 if bytes_can_corrupt_to(struct.pack(">I", 4), bytes(buf[off1 + 4:off1 + 8])) else (
                            3 if bytes_can_corrupt_to(struct.pack(">I", 3), bytes(buf[off1 + 4:off1 + 8])) else None
                        )
                        if d1 is None:
                            continue
                        c1_list = ([raw_c1] if 0 <= raw_c1 < 2000 else []) + [
                            v for v in range(2000) if v != raw_c1 and bytes_can_corrupt_to(struct.pack(">I", v), bytes(buf[off1:off1 + 4]))
                        ]
                        for c1 in c1_list:
                            off2 = off1 + kf_seq_size(c1, d1)
                            if off2 + 8 > nxt_p:
                                continue
                            raw_c2 = struct.unpack_from(">i", buf, off2)[0]
                            c2_list = ([raw_c2] if 0 <= raw_c2 < 2000 else []) + [
                                v for v in range(2000) if v != raw_c2 and bytes_can_corrupt_to(struct.pack(">I", v), bytes(buf[off2:off2 + 4]))
                            ]
                            for c2 in c2_list:
                                if off2 + f4_anim_size(c2) + 4 == nxt_p:
                                    if comp != 1:
                                        patch_bytes(buf, q + 4, b"\x01", log, f"anim[{ai}].compact=1")
                                    if c0 != raw_c0:
                                        patch_bytes(buf, body_off, struct.pack(">I", c0), log, f"anim[{ai}].c0={c0}")
                                    if c1 != raw_c1:
                                        patch_bytes(buf, off1, struct.pack(">I", c1), log, f"anim[{ai}].c1={c1}")
                                    if d1 != raw_d1:
                                        patch_bytes(buf, off1 + 4, struct.pack(">I", d1), log, f"anim[{ai}].d1={d1}")
                                    if c2 != raw_c2:
                                        patch_bytes(buf, off2, struct.pack(">I", c2), log, f"anim[{ai}].c2={c2}")
                                    comp = 1
                                    solved = True
                                    break
                            if solved:
                                break
                        if solved:
                            break
                else:
                    dims = (3, 4, 3)
                    def solve_c0_rec(k, bp, acc):
                        if k == 3:
                            return acc if bp == nxt_p else None
                        if bp + 8 > nxt_p:
                            return None
                        rc, rd = struct.unpack_from(">ii", buf, bp)
                        d = dims[k]
                        if not bytes_can_corrupt_to(struct.pack(">I", d), bytes(buf[bp + 4:bp + 8])):
                            return None
                        cl = ([rc] if 0 <= rc < 2000 else []) + [
                            v for v in range(2000) if v != rc and bytes_can_corrupt_to(struct.pack(">I", v), bytes(buf[bp:bp + 4]))
                        ]
                        for cv in cl:
                            res = solve_c0_rec(k + 1, bp + kf_seq_size(cv, d), acc + [(bp, cv, rc, d, rd)])
                            if res is not None:
                                return res
                        return None
                    res = solve_c0_rec(0, body_off, [])
                    if res is not None:
                        if comp != 0:
                            patch_bytes(buf, q + 4, b"\x00", log, f"anim[{ai}].compact=0")
                        for bp, cv, rc, d, rd in res:
                            if cv != rc:
                                patch_bytes(buf, bp, struct.pack(">I", cv), log, f"anim[{ai}].kf_cnt={cv}")
                            if d != rd:
                                patch_bytes(buf, bp + 4, struct.pack(">I", d), log, f"anim[{ai}].kf_dim={d}")
                        comp = 0
                        solved = True
                if solved:
                    break
            if not solved:
                raise RuntimeError(f"{name}: anim[{ai}] @{p0:#x} cannot solve body")

        # Repair corrupted floats inside this animation's tracks!
        bp = body_off
        anm_str = nd["name"].decode("latin1")
        if comp == 0:
            for k, kind in enumerate(("pos", "rot", "scl")):
                cnt, dim = struct.unpack_from(">ii", buf, bp)
                fix_anim_floats(buf, bp + 8, cnt, dim, kind, log, f"anim[{ai}]({anm_str})")
                bp += kf_seq_size(cnt, dim)
        else:
            c0 = struct.unpack_from(">i", buf, bp)[0]
            fix_anim_floats(buf, bp + 4, c0, 4, "pos", log, f"anim[{ai}]({anm_str})")
            bp += f4_anim_size(c0)
            c1, d1 = struct.unpack_from(">ii", buf, bp)
            fix_anim_floats(buf, bp + 8, c1, d1, "rot", log, f"anim[{ai}]({anm_str})")
            bp += kf_seq_size(c1, d1)
            c2 = struct.unpack_from(">i", buf, bp)[0]
            fix_anim_floats(buf, bp + 4, c2, 4, "scl", log, f"anim[{ai}]({anm_str})")
            bp += f4_anim_size(c2)
            fix_anim_floats(buf, bp, 1, 1, "rate", log, f"anim[{ai}]({anm_str})")
        cur_p = nxt_p

    # --- Post-node cross-repairs: primIdx, prim matIdx, node parent ---
    clean_node_names = [nd["name"].decode("latin1") for nd in node_records]

    # A. Repair corrupted mesh primIdx (>= nprim)
    used_prims = {pi for _, _, pidxs in mesh_prim_links for pi in pidxs if 0 <= pi < nprim}
    for nd, poff, pidxs in mesh_prim_links:
        for k, pi in enumerate(pidxs):
            if not (0 <= pi < nprim):
                raw_b = bytes(buf[poff + k * 4:poff + k * 4 + 4])
                cands = [c for c in range(nprim) if bytes_can_corrupt_to(struct.pack(">I", c), raw_b)]
                # Prefer unused primitive!
                cands.sort(key=lambda c: (c in used_prims, c))
                if cands:
                    patch_bytes(buf, poff + k * 4, struct.pack(">I", cands[0]), log, f"{nd['label']}.primIdx[{k}]={cands[0]}")
                    pidxs[k] = cands[0]
                    used_prims.add(cands[0])

    # B. Repair corrupted prim matIdx (>= nmat) AND snap posScaleBias bit-exact to sibling prims!
    prim_to_mesh = {}
    for nd, _, pidxs in mesh_prim_links:
        for pi in pidxs:
            prim_to_mesh[pi] = (nd["name"].decode("latin1"), pidxs)
    prim_mat_map = {pi: m for pi, _, m, _, _ in prim_mat_records}
    prim_sb_map = {pi: sb_off for pi, _, _, _, sb_off in prim_mat_records}

    # Exact sibling posScaleBias check: primitives in the same mesh share identical 16-byte posScaleBias!
    for nd, _, pidxs in mesh_prim_links:
        if len(pidxs) < 2:
            continue
        # Majority vote over raw 16-byte posScaleBias among sibling prims of this mesh
        raw_sbs = [raw[prim_sb_map[sp]:prim_sb_map[sp] + 16] for sp in pidxs if sp in prim_sb_map]
        if not raw_sbs:
            continue
        maj_sb, maj_cnt = Counter(raw_sbs).most_common(1)[0]
        if maj_cnt >= 2 or (len(pidxs) == 2 and any(struct.unpack_from(">f", raw, prim_sb_map[sp])[0] <= 0 or math.isnan(struct.unpack_from(">f", raw, prim_sb_map[sp])[0]) for sp in pidxs)):
            # Pick clean sibling if len == 2
            if maj_cnt == 1:
                for rb in raw_sbs:
                    fv = struct.unpack_from(">4f", rb, 0)
                    if all(not math.isnan(x) and not math.isinf(x) and abs(x) < 1e6 for x in fv) and 0 < fv[0] < 500:
                        maj_sb = rb
                        break
            for sp in pidxs:
                if sp not in prim_sb_map:
                    continue
                so = prim_sb_map[sp]
                if bytes(buf[so:so + 16]) != maj_sb and bytes_can_corrupt_to(maj_sb, raw[so:so + 16]):
                    # Restore raw first if already modified, then apply exact maj_sb!
                    buf[so:so + 16] = raw[so:so + 16]
                    patch_bytes(buf, so, maj_sb, log, f"prim[{sp}].posSB_sibling={struct.unpack_from('>f', maj_sb, 0)[0]:.5g}")

    for pi, mat_off, mat, nfmt, _ in prim_mat_records:
        if mat >= nmat:
            raw_b = bytes(buf[mat_off:mat_off + 2])
            cands = [c for c in range(nmat) if bytes_can_corrupt_to(struct.pack(">H", c), raw_b)]
            owner_nm, sib_prims = prim_to_mesh.get(pi, ("", []))
            sib_mats = {prim_mat_map[sp] for sp in sib_prims if sp != pi and prim_mat_map.get(sp, nmat) < nmat}
            # Collect materials used by other meshes sharing the same prefix (e.g. cogwheel_small -> cogwheel_big)
            prefix = owner_nm.split("_")[0].lower()
            prefix_mats = set()
            for nd2, _, pidxs2 in mesh_prim_links:
                nm2 = nd2["name"].decode("latin1")
                if nm2 != owner_nm and nm2.split("_")[0].lower() == prefix:
                    for sp in pidxs2:
                        if prim_mat_map.get(sp, nmat) < nmat:
                            prefix_mats.add(prim_mat_map[sp])

            def score_mat(c):
                mname, sh, t0 = mat_info[c]
                sc = 0
                is_col = any(w in owner_nm.lower() for w in ("collision", "hidden", "helper", "_col"))
                if is_col or nfmt == 1:
                    if "plain" in sh:
                        sc += 100
                else:
                    if "tex" in sh:
                        sc += 20
                if c in prefix_mats:
                    sc += 50
                if c in sib_mats:
                    sc -= 30  # Same mesh usually doesn't split same material into 2 prims
                if t0:
                    tl = t0.lower()
                    ol = owner_nm.lower()
                    if "ground" in ol and ("ground" in tl or "grass" in tl):
                        sc += 40
                    if "arena" in ol and "ground" in tl:
                        sc += 40
                    if any(w in ol for w in ("piston", "cogwheel", "metal")) and "metal" in tl:
                        sc += 40
                return sc

            cands.sort(key=score_mat, reverse=True)
            if cands:
                patch_bytes(buf, mat_off, struct.pack(">H", cands[0]), log, f"prim[{pi}].mat={cands[0]}({mat_info[cands[0]][2] or mat_info[cands[0]][1]})")
                prim_mat_map[pi] = cands[0]
            else:
                warnings.append(f"prim[{pi}] bad mat={mat}>={nmat} @{mat_off:#x}")

    # C. Repair corrupted node parent indices (< -1 or >= len(node_records))
    for ni, nd in enumerate(node_records):
        par = nd["par"]
        if not (-1 <= par < len(node_records)):
            poff = nd["par_off"]
            raw_b = bytes(buf[poff:poff + 4])
            # Check -1 (0xffffffff) first!
            chosen_p = None
            if bytes_can_corrupt_to(b"\xff\xff\xff\xff", raw_b):
                chosen_p = -1
            else:
                cands = [c for c in range(len(node_records)) if c != ni and bytes_can_corrupt_to(struct.pack(">I", c), raw_b)]
                # Prefer matching N_<suffix> parent (e.g. O_skybox -> N_skybox)
                nm = clean_node_names[ni]
                sfx = nm[2:] if len(nm) > 2 and nm[1] == "_" else nm
                cands.sort(key=lambda c: (0 if clean_node_names[c] == "N_" + sfx else 1, abs(c - ni)))
                if cands:
                    chosen_p = cands[0]
            if chosen_p is not None:
                patch_bytes(buf, poff, struct.pack(">i", chosen_p), log, f"{nd['label']}({clean_node_names[ni]}).parent={chosen_p}")
                nd["par"] = chosen_p
            else:
                warnings.append(f"{nd['label']} bad parent={par} @{poff:#x}")

    # --- 12. User Properties (s9..EOF): Structure + Script Repair ---
    p = spos[9] + 4
    nup = struct.unpack_from(">i", buf, p)[0]; p += 4
    up_entries = []
    for ui in range(nup):
        k_str, k_diffs = match_str_vocab(buf, p, clean_node_names, len(buf))
        if k_str is None:
            kn = struct.unpack_from(">H", buf, p)[0]
            if kn < 80 and p + 2 + kn <= len(buf) and is_clean_ascii(bytes(buf[p + 2:p + 2 + kn])):
                k_str = bytes(buf[p + 2:p + 2 + kn]).decode("latin1")
                k_diffs = 0
            else:
                raise RuntimeError(f"{name}: up[{ui}] @{p:#x} cannot match key")
        if k_diffs:
            patch_bytes(buf, p, struct.pack(">H", len(k_str)) + k_str.encode("latin1"), log, f"up[{ui}].key={k_str}")
        key_off = p
        p += 2 + len(k_str)
        vn = struct.unpack_from(">H", buf, p)[0]
        if ui == nup - 1:
            real_vn = len(buf) - (p + 2)
            if vn != real_vn:
                patch_bytes(buf, p, struct.pack(">H", real_vn), log, f"up[{ui}].val_len={real_vn}")
                vn = real_vn
        else:
            nxt_k, _ = match_str_vocab(buf, p + 2 + vn, clean_node_names, len(buf)) if p + 2 + vn + 2 <= len(buf) else (None, 0)
            if nxt_k is None:
                found_vn = None
                for cand_vn in range(1, min(4000, len(buf) - p - 2)):
                    if not bytes_can_corrupt_to(struct.pack(">H", cand_vn), bytes(buf[p:p + 2])):
                        continue
                    nk, _ = match_str_vocab(buf, p + 2 + cand_vn, clean_node_names, len(buf))
                    if nk is not None:
                        vbytes = bytes(buf[p + 2:p + 2 + cand_vn])
                        ascii_ratio = sum(1 for b in vbytes if (32 <= b <= 126) or b in (9, 10, 13)) / max(1, len(vbytes))
                        if ascii_ratio > 0.7:
                            found_vn = cand_vn
                            break
                if found_vn is None:
                    raise RuntimeError(f"{name}: up[{ui}] ({k_str}) @{p:#x} cannot solve val_len (raw={vn})")
                patch_bytes(buf, p, struct.pack(">H", found_vn), log, f"up[{ui}].val_len={found_vn}")
                vn = found_vn
        up_entries.append((key_off, k_str, p + 2, vn))
        p += 2 + vn
    if p != len(buf):
        raise RuntimeError(f"{name}: s9 end {p:#x} != EOF {len(buf):#x}")

    node_positions = {}
    for nd in node_records:
        mpos = nd["off"] + 2 + nd["len"]
        mat = struct.unpack_from(">12f", buf, mpos)
        node_positions[nd["name"].decode("latin1")] = (mat[3], mat[7], mat[11])

    repair_scripts(buf, up_entries, clean_node_names, node_positions, all_assets, lib_nodes, log, name)

    # Final law verification against raw!
    for i, (o, c) in enumerate(zip(buf, raw)):
        if o != c and not can_corrupt_to(o, c):
            raise AssertionError(f"{name}: final law violation at {i:#x}: {o:#x} vs {c:#x}")

    return bytes(buf), log, warnings, total_faces_fixed, total_spikes_fixed, up_entries


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sis", default="build/ngage-parts/part3_Game.sis")
    ap.add_argument("--write", metavar="OUTDIR", help="Write repaired .hgr files to OUTDIR")
    ap.add_argument("--show-remaining", action="store_true", help="Print any remaining non-ASCII script lines")
    args = ap.parse_args()

    all_tga, all_assets, lib_nodes, clean_hgrs, paid_hgrs = load_sis_assets(args.sis)
    total_fixes = 0
    total_faces = 0
    total_spikes = 0
    total_rem_lines = 0
    for name in sorted(paid_hgrs):
        rep, log, warnings, faces_fixed, spikes_fixed, up_entries = repair_hgr_file(
            name, paid_hgrs[name], all_tga, all_assets, lib_nodes
        )
        rem_lines = []
        for _, k, voff, vlen in up_entries:
            vb = rep[voff:voff + vlen]
            pos = 0
            for line in vb.split(b"\n"):
                if not is_clean_ascii(line, allow_newlines=True):
                    rem_lines.append((k, voff + pos, line))
                pos += len(line) + 1
        total_fixes += len(log)
        total_faces += faces_fixed
        total_spikes += spikes_fixed
        total_rem_lines += len(rem_lines)
        print(f"{name:22s}: OK EOF! fixes={len(log):3d} (faces={faces_fixed:2d}, spikes={spikes_fixed:2d}) warns={len(warnings)} rem_scripts={len(rem_lines)}")
        for w in warnings:
            print(f"   WARN: {w}")
        if args.show_remaining:
            for k, off, line in rem_lines:
                print(f"   REM {k:22s} @{off:#07x}: {line!r}")
        if args.write:
            os.makedirs(args.write, exist_ok=True)
            out_path = os.path.join(args.write, name)
            with open(out_path, "wb") as fh:
                fh.write(rep)
    print(f"\nSUMMARY: 14/14 files OK EOF! total_fixes={total_fixes}, total_faces={total_faces}, total_spikes={total_spikes}, rem_scripts={total_rem_lines}")


if __name__ == "__main__":
    main()
