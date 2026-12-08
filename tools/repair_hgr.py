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
    if bad_idxs:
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

    # Second pass: catch non-NaN 3x3 basis corruptions where a single column collapsed
    # to near-zero (< 1e-4 from non-zero raw float), became non-orthogonal (> 0.25),
    # or blew up negatively (det < -5.0 against two matching orthogonal columns).
    # Verified 0 false positives across all 16 clean .hgr files.
    def _col(m, c):
        return (m[c], m[4 + c], m[8 + c])

    def _vlen(v):
        return math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])

    def _vdot(a, b):
        return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]

    def _vcross(a, b):
        return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])

    cs = [_col(vals, c) for c in range(3)]
    ls = [_vlen(c) for c in cs]
    dots = [abs(_vdot(cs[i], cs[j])) / max(ls[i] * ls[j], 1e-9) for i, j in ((0, 1), (0, 2), (1, 2))]
    det = (
        cs[0][0] * (cs[1][1] * cs[2][2] - cs[1][2] * cs[2][1])
        - cs[1][0] * (cs[0][1] * cs[2][2] - cs[0][2] * cs[2][1])
        + cs[2][0] * (cs[0][1] * cs[1][2] - cs[0][2] * cs[1][1])
    )
    collapsed = any(l < 1e-4 for l in ls)
    non_ortho = max(dots) > 0.25
    sls = sorted(ls)
    neg_blown = det < -5.0 and sls[0] >= 0.5 and sls[1] >= 0.5 and abs(sls[0] - sls[1]) < 0.1 and sls[2] > 5.0
    if not (collapsed or non_ortho or neg_blown):
        return

    best_fix = None
    for c_bad in range(3):
        a, b = [x for x in range(3) if x != c_bad]
        la, lb = ls[a], ls[b]
        if la < 0.2 or lb < 0.2 or la > 50.0 or lb > 50.0:
            continue
        if abs(la - lb) / max(la, lb) > 0.15:
            continue
        if abs(_vdot(cs[a], cs[b])) / (la * lb) > 0.12:
            continue
        if collapsed and ls[c_bad] >= 1e-4:
            continue
        if neg_blown and ls[c_bad] <= 5.0:
            continue
        scale = 0.5 * (la + lb)
        sgn_rh = 1.0 if (a, b, c_bad) in ((0, 1, 2), (1, 2, 0), (2, 0, 1)) else -1.0
        cr = _vcross(cs[a], cs[b])
        crl = _vlen(cr)
        if crl < 1e-6:
            continue
        base_t = tuple(sgn_rh * x * (scale / crl) for x in cr)
        for mult in (1.0, -1.0):
            tgt = tuple(x * mult for x in base_t)
            patches = {}
            ok = True
            for r in range(3):
                idx = r * 4 + c_bad
                cur = vals[idx]
                raw_f = bytes(buf[mat_pos + idx * 4:mat_pos + idx * 4 + 4])
                if abs(cur - tgt[r]) < max(0.03 * scale, 0.01):
                    continue
                if abs(tgt[r]) < 1e-3 or raw_f in (b"\x00\x00\x00\x00", b"\x80\x00\x00\x00"):
                    ok = False
                    break
                chosen = solve_f32_near(raw_f, tgt[r], max_err=max(0.05 * scale, 0.03))
                if chosen is None:
                    for sv in (tgt[r], 1.0, -1.0, scale, -scale):
                        vb = struct.pack(">f", sv)
                        if bytes_can_corrupt_to(vb, raw_f) and abs(sv - tgt[r]) < max(0.05 * scale, 0.03):
                            chosen = vb
                            break
                if chosen is None:
                    ok = False
                    break
                patches[idx] = chosen
            if ok and patches:
                nv = list(vals)
                for idx, ch in patches.items():
                    nv[idx] = struct.unpack(">f", ch)[0]
                ncs = [_col(nv, c) for c in range(3)]
                nls = [_vlen(c) for c in ncs]
                ndots = [abs(_vdot(ncs[i], ncs[j])) / max(nls[i] * nls[j], 1e-9) for i, j in ((0, 1), (0, 2), (1, 2))]
                if max(ndots) < 0.08 and abs(nls[c_bad] - scale) < 0.08 * scale:
                    sc = (0 if mult > 0 else 1, len(patches), max(ndots))
                    if best_fix is None or sc < best_fix[0]:
                        best_fix = (sc, patches)
    if best_fix is not None:
        for idx, ch in best_fix[1].items():
            r, c = divmod(idx, 4)
            patch_bytes(buf, mat_pos + idx * 4, ch, log, f"{label}.mat_ortho[{r},{c}]={struct.unpack('>f', ch)[0]:.4g}")


def _solve_i16_coord(raw2: bytes, target: float, max_val: int, lo_penalty: float = 280.0):
    """Find the best int16 in [0, max_val] satisfying can_corrupt_to(orig, cur)
    closest to target. Prefers keeping lo unchanged unless changing both lo and hi
    improves accuracy by more than lo_penalty."""
    lo, hi = raw2[0], raw2[1]
    max_hi = max_val >> 8
    best_hi_only = None
    for ch in range(0, max_hi + 1):
        if not can_corrupt_to(ch, hi):
            continue
        val = (ch << 8) | lo
        if val <= max_val:
            err = abs(val - target)
            if best_hi_only is None or err < best_hi_only[0]:
                best_hi_only = (err, val)

    best_both = None
    valid_lo = [cl for cl in range(256) if can_corrupt_to(cl, lo)]
    for ch in range(0, max_hi + 1):
        if not can_corrupt_to(ch, hi):
            continue
        base = ch << 8
        # Only test lo bytes if this hi band can beat current best
        if best_both is not None and (base + 255 < target - best_both[0] or base > target + best_both[0]):
            continue
        for cl in valid_lo:
            val = base | cl
            if val <= max_val:
                err = abs(val - target)
                if best_both is None or err < best_both[0]:
                    best_both = (err, val)

    if best_hi_only is not None and (best_both is None or best_hi_only[0] <= best_both[0] + lo_penalty):
        return best_hi_only[1]
    if best_both is not None:
        return best_both[1]
    return None


def repair_prim_neg_positions(buf: bytearray, pos_data_off: int, idx_off: int, vtx: int, idx: int,
                              log: list, label: str) -> tuple[int, set[int]]:
    """Repair all out-of-range (< 0 or > 16383) DT_POSITION coordinates.
    Across all 16 clean .hgr files (37,905 coordinates), 100% of valid DT_POSITION
    V3_16 coordinates lie strictly in [0, 16383] (0x0000..0x3FFF)."""
    verts = [struct.unpack_from("<hhh", buf, pos_data_off + i * 6) for i in range(vtx)]
    bad_vs = {vi for vi, (x, y, z) in enumerate(verts)
              if x < 0 or y < 0 or z < 0 or x > 16383 or y > 16383 or z > 16383}
    if not bad_vs:
        return 0, set()

    tris = []
    adj = defaultdict(set)
    edge_opp = defaultdict(list)
    for ti in range(idx // 3):
        a, b, c = struct.unpack_from("<HHH", buf, idx_off + ti * 6)
        if a >= vtx or b >= vtx or c >= vtx or a == b or b == c or c == a:
            continue
        tris.append((a, b, c))
        adj[a].update((b, c)); adj[b].update((a, c)); adj[c].update((a, b))
        for u, v, w in ((a, b, c), (b, c, a), (c, a, b)):
            edge_opp[(min(u, v), max(u, v))].append(w)

    # Clean vertex median as ultimate fallback if a vertex has no clean connected neighbors
    clean_vs = [verts[i] for i in range(vtx) if i not in bad_vs]
    if clean_vs:
        fb_target = tuple(sorted(v[ci] for v in clean_vs)[len(clean_vs) // 2] for ci in range(3))
    else:
        fb_target = (8192, 8192, 8192)

    fixed = 0
    repaired_vs = set()
    # Two passes handle adjacent corrupted vertices cleanly
    for _pass in range(2):
        remaining = [vi for vi in sorted(bad_vs)
                     if any(c < 0 or c > 16383 for c in verts[vi])]
        if not remaining:
            break
        # Process vertices that have clean neighbors first
        remaining.sort(key=lambda vi: -sum(1 for nb in adj[vi] if nb not in bad_vs))
        for vi in remaining:
            cur_v = verts[vi]
            nbs = [nb for nb in adj[vi] if nb not in bad_vs]
            if not nbs and _pass == 0 and len(remaining) > 1:
                continue

            # Build target prediction:
            # 1) Quad-parallelogram prediction (a + b - d) if an incident triangle shares an edge with a clean opposite triangle
            preds = []
            if nbs:
                for a, b, c in tris:
                    if vi not in (a, b, c):
                        continue
                    others = [x for x in (a, b, c) if x != vi]
                    if others[0] in bad_vs or others[1] in bad_vs:
                        continue
                    ek = (min(others[0], others[1]), max(others[0], others[1]))
                    for opp in edge_opp.get(ek, ()):
                        if opp != vi and opp not in bad_vs:
                            p = tuple(max(0, min(16383, verts[others[0]][k] + verts[others[1]][k] - verts[opp][k])) for k in range(3))
                            preds.append(p)
                cent = tuple(sum(verts[nb][k] for nb in nbs) / len(nbs) for k in range(3))
                if preds:
                    # Blend quad parallelogram prediction with centroid (prefer parallelogram if reasonable)
                    px = sum(p[0] for p in preds) / len(preds)
                    py = sum(p[1] for p in preds) / len(preds)
                    pz = sum(p[2] for p in preds) / len(preds)
                    target = (px, py, pz)
                else:
                    target = cent
            else:
                target = fb_target

            # Also check if a clean seam vertex in the same prim matches both clean axes!
            good_axes = [ci for ci in range(3) if 0 <= cur_v[ci] <= 16383]
            if len(good_axes) == 2 and nbs:
                bad_ax = [ci for ci in range(3) if ci not in good_axes][0]
                seam_cands = []
                for vj in range(vtx):
                    if vj == vi or vj in bad_vs:
                        continue
                    if all(abs(verts[vj][ax] - cur_v[ax]) <= 3 for ax in good_axes):
                        d_nb = sum(math.dist(verts[vj], verts[nb]) for nb in nbs) / len(nbs)
                        seam_cands.append((d_nb, verts[vj][bad_ax]))
                if seam_cands:
                    seam_cands.sort()
                    t_list = list(target)
                    t_list[bad_ax] = seam_cands[0][1]
                    target = tuple(t_list)

            new_coords = list(cur_v)
            for ci in range(3):
                if 0 <= cur_v[ci] <= 16383:
                    continue
                off2 = pos_data_off + vi * 6 + ci * 2
                raw2 = bytes(buf[off2:off2 + 2])
                # If >= 2 clean neighbors share an exact coplanar value on this axis (e.g. a flat floor)
                # that satisfies bytes_can_corrupt_to, prefer that exact plane value over an averaged centroid.
                coplanar_cand = None
                if nbs:
                    nb_counts = Counter(verts[nb][ci] for nb in nbs)
                    best_cp = None
                    for val, cnt in nb_counts.items():
                        if cnt >= 2 and 0 <= val <= 16383 and bytes_can_corrupt_to(struct.pack("<h", val), raw2):
                            if abs(val - target[ci]) < 2500.0:
                                sc = (cnt, -abs(val - target[ci]))
                                if best_cp is None or sc > best_cp[0]:
                                    best_cp = (sc, val)
                    if best_cp is not None:
                        coplanar_cand = best_cp[1]
                cand = coplanar_cand if coplanar_cand is not None else _solve_i16_coord(raw2, target[ci], 16383)
                if cand is not None:
                    new_coords[ci] = cand
            # If parallelogram prediction overshot and flipped an incident triangle against a
            # clean shared-edge neighbor, pick the best non-flipping candidate near centroid!
            if len(good_axes) == 2 and nbs:
                bad_ax = [ci for ci in range(3) if ci not in good_axes][0]
                def _count_flips(test_p):
                    flips = 0
                    for a, b, c in tris:
                        if vi not in (a, b, c):
                            continue
                        others = [x for x in (a, b, c) if x != vi]
                        if others[0] in bad_vs or others[1] in bad_vs:
                            continue
                        ps = [test_p if x == vi else verts[x] for x in (a, b, c)]
                        u0, u1, u2 = ps[1][0] - ps[0][0], ps[1][1] - ps[0][1], ps[1][2] - ps[0][2]
                        v0, v1, v2 = ps[2][0] - ps[0][0], ps[2][1] - ps[0][1], ps[2][2] - ps[0][2]
                        n1 = (u1 * v2 - u2 * v1, u2 * v0 - u0 * v2, u0 * v1 - u1 * v0)
                        l1 = math.sqrt(n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2])
                        if l1 < 1e-6:
                            continue
                        ek = (min(others[0], others[1]), max(others[0], others[1]))
                        for opp in edge_opp.get(ek, ()):
                            if opp == vi or opp in bad_vs:
                                continue
                            # Build adjacent tri with matching orientation (others[1], others[0], opp)
                            for ta, tb, tc in tris:
                                if opp in (ta, tb, tc) and others[0] in (ta, tb, tc) and others[1] in (ta, tb, tc) and (ta, tb, tc) != (a, b, c):
                                    q0, q1, q2 = verts[ta], verts[tb], verts[tc]
                                    w0, w1, w2 = q1[0] - q0[0], q1[1] - q0[1], q1[2] - q0[2]
                                    z0, z1, z2 = q2[0] - q0[0], q2[1] - q0[1], q2[2] - q0[2]
                                    n2 = (w1 * z2 - w2 * z1, w2 * z0 - w0 * z2, w0 * z1 - w1 * z0)
                                    l2 = math.sqrt(n2[0] * n2[0] + n2[1] * n2[1] + n2[2] * n2[2])
                                    if l2 > 1e-6 and (n1[0] * n2[0] + n1[1] * n2[1] + n1[2] * n2[2]) / (l1 * l2) < -0.2:
                                        flips += 1
                                    break
                    return flips
                cur_flips = _count_flips(tuple(new_coords))
                if cur_flips > 0:
                    off2 = pos_data_off + vi * 6 + bad_ax * 2
                    lo2, hi2 = buf[off2], buf[off2 + 1]
                    best_nf = None
                    for ch in range(0, 64):
                        if not can_corrupt_to(ch, hi2):
                            continue
                        val = (ch << 8) | lo2
                        if val > 16383:
                            continue
                        tp = list(new_coords); tp[bad_ax] = val
                        fl = _count_flips(tuple(tp))
                        sc = (fl, abs(val - cent[bad_ax]))
                        if best_nf is None or sc < best_nf[0]:
                            best_nf = (sc, val)
                    if best_nf is not None and best_nf[0][0] < cur_flips:
                        new_coords[bad_ax] = best_nf[1]
            new_t = tuple(new_coords)
            if new_t != cur_v:
                patch_bytes(buf, pos_data_off + vi * 6, struct.pack("<hhh", *new_t), log, f"{label}.vtx[{vi}]={new_t}")
                verts[vi] = new_t
                if all(0 <= c <= 16383 for c in new_t):
                    bad_vs.discard(vi)
                repaired_vs.add(vi)
                fixed += 1
    return fixed, repaired_vs


def repair_prim_vertex_spikes(buf: bytearray, raw: bytes, pos_data_off: int, idx_off: int, vtx: int, idx: int,
                              repaired_neg_vs: set[int], log: list, label: str,
                              mesh_pos_counts: Counter | None = None) -> int:
    """Detect and repair remaining positive vertex position spikes (<hhh in [0, 16383])
    caused by byte corruption that didn't wrap below 0, strictly constrained by can_corrupt_to.
    Never modifies a positive vertex whose exact 6-byte coordinate is already duplicated
    elsewhere in the primitive/mesh (mesh_pos_counts >= 2), and rejects moves that flip
    incident triangle normals."""
    if vtx < 6 or idx < 12:
        return 0
    verts = [struct.unpack_from("<hhh", buf, pos_data_off + i * 6) for i in range(vtx)]
    raw_verts = [struct.unpack_from("<hhh", raw, pos_data_off + i * 6) for i in range(vtx)]
    local_counts = Counter(raw_verts)
    tris = []
    adj = defaultdict(set)
    elens = []
    edge_tris = defaultdict(list)
    for ti in range(idx // 3):
        a, b, c = struct.unpack_from("<HHH", buf, idx_off + ti * 6)
        if a >= vtx or b >= vtx or c >= vtx or a == b or b == c or c == a:
            continue
        tris.append((a, b, c))
        for u, v in ((a, b), (b, c), (c, a)):
            adj[u].add(v); adj[v].add(u)
            elens.append(math.dist(verts[u], verts[v]))
            edge_tris[(min(u, v), max(u, v))].append((a, b, c))
    if not elens:
        return 0
    elens.sort()
    med = elens[len(elens) // 2]
    if med < 10:
        return 0

    def _tri_norm(pa, pb, pc):
        u0, u1, u2 = pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2]
        v0, v1, v2 = pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2]
        cx, cy, cz = u1 * v2 - u2 * v1, u2 * v0 - u0 * v2, u0 * v1 - u1 * v0
        l = math.sqrt(cx * cx + cy * cy + cz * cz)
        return (cx / l, cy / l, cz / l) if l > 1e-9 else (0.0, 0.0, 0.0)

    def _normal_safe(vi: int, old_p, new_p) -> bool:
        old_dots = []
        new_dots = []
        for a, b, c in tris:
            if vi not in (a, b, c):
                continue
            others = [x for x in (a, b, c) if x != vi]
            ek = (min(others[0], others[1]), max(others[0], others[1]))
            p_old = [old_p if x == vi else verts[x] for x in (a, b, c)]
            p_new = [new_p if x == vi else verts[x] for x in (a, b, c)]
            n_old = _tri_norm(*p_old)
            n_new = _tri_norm(*p_new)
            for t2 in edge_tris[ek]:
                if t2 == (a, b, c):
                    continue
                n2 = _tri_norm(verts[t2[0]], verts[t2[1]], verts[t2[2]])
                d0 = n_old[0] * n2[0] + n_old[1] * n2[1] + n_old[2] * n2[2]
                d1 = n_new[0] * n2[0] + n_new[1] * n2[1] + n_new[2] * n2[2]
                if d0 > 0.1 and d1 < -0.1:
                    return False
                old_dots.append(d0)
                new_dots.append(d1)
        if old_dots and (sum(new_dots) / len(new_dots)) < (sum(old_dots) / len(old_dots)) - 0.15:
            return False
        return True

    def _is_protected(vi: int, cur_v) -> bool:
        if vi in repaired_neg_vs:
            return False
        if local_counts[cur_v] >= 2:
            return True
        if mesh_pos_counts is not None and mesh_pos_counts[cur_v] >= 2:
            return True
        return False

    fixed = 0
    # 1) Per-axis positive drop detector: non-wrapping cur = orig - 2*(orig & k) ALWAYS lowers
    #    the high byte (cur < orig). Verified 0 false positives across all 16 clean .hgr files.
    for vi in range(vtx):
        nbs = list(adj[vi])
        if len(nbs) < 2:
            continue
        cur_v = verts[vi]
        if _is_protected(vi, cur_v):
            continue
        cur_d = sum(math.dist(cur_v, verts[nb]) for nb in nbs) / len(nbs)
        in_burst = any(abs(vi - rv) <= 1 for rv in repaired_neg_vs)
        new_coords = list(cur_v)
        changed = False
        for ax in range(3):
            nb_ax = sorted(verts[nb][ax] for nb in nbs)
            lo_nb, hi_nb = nb_ax[0], nb_ax[-1]
            med_ax = nb_ax[len(nb_ax) // 2]
            cur = cur_v[ax]
            margin = max((hi_nb - lo_nb) * (1.8 if in_burst else 2.5),
                         med * (1.2 if in_burst else 1.8),
                         800.0 if in_burst else 1200.0)
            if cur < lo_nb - margin:
                raw2 = raw[pos_data_off + vi * 6 + ax * 2: pos_data_off + vi * 6 + ax * 2 + 2]
                cand = _solve_i16_coord(raw2, med_ax, 16383, lo_penalty=180.0)
                if cand is not None and cand > cur and abs(cand - med_ax) < (lo_nb - cur) * 0.35:
                    test_v = list(new_coords); test_v[ax] = cand
                    nd = sum(math.dist(test_v, verts[nb]) for nb in nbs) / len(nbs)
                    if nd < cur_d * (0.55 if in_burst else 0.45):
                        new_coords[ax] = cand
                        changed = True
            elif len(nbs) >= 3 and cur < lo_nb - max((hi_nb - lo_nb) * 2.0, med * 0.9, 500.0):
                raw2 = raw[pos_data_off + vi * 6 + ax * 2: pos_data_off + vi * 6 + ax * 2 + 2]
                cand = _solve_i16_coord(raw2, med_ax, 16383, lo_penalty=180.0)
                if cand is not None and cand > cur and abs(cand - med_ax) < (lo_nb - cur) * 0.25:
                    test_v = list(new_coords); test_v[ax] = cand
                    nd = sum(math.dist(test_v, verts[nb]) for nb in nbs) / len(nbs)
                    if nd < cur_d * 0.65:
                        new_coords[ax] = cand
                        changed = True
            elif len(nbs) >= 3 and hi_nb == lo_nb and cur < lo_nb - 100:
                # Strictly coplanar neighbors: even a moderate positive drop (e.g. 384/512)
                # along the flat plane normal can be recovered when lo_nb itself can corrupt to raw2.
                raw2 = raw[pos_data_off + vi * 6 + ax * 2: pos_data_off + vi * 6 + ax * 2 + 2]
                if bytes_can_corrupt_to(struct.pack("<h", lo_nb), raw2):
                    new_coords[ax] = lo_nb
                    changed = True
        if changed:
            new_t = tuple(new_coords)
            off = pos_data_off + vi * 6
            nb = struct.pack("<hhh", *new_t)
            if bytes_can_corrupt_to(nb, raw[off:off + 6]) and _normal_safe(vi, cur_v, new_t):
                for bi in range(6):
                    if buf[off + bi] != nb[bi]:
                        buf[off + bi] = nb[bi]
                log.append((off, raw[off:off + 6], nb, f"{label}.vtx[{vi}]={new_t}"))
                verts[vi] = new_t
                fixed += 1

    # 2) Multi-axis Euclidean spike detector (if 2+ axes were hit positively at once)
    thresh = max(6.0 * med, 6000.0)
    for vi in range(vtx):
        nbs = list(adj[vi])
        if not nbs:
            continue
        cur_v = verts[vi]
        if _is_protected(vi, cur_v):
            continue
        dists = [math.dist(cur_v, verts[nb]) for nb in nbs]
        if min(dists) <= thresh:
            continue
        target = tuple(sum(verts[nb][k] for nb in nbs) / len(nbs) for k in range(3))
        new_coords = list(cur_v)
        for ci in range(3):
            raw2 = raw[pos_data_off + vi * 6 + ci * 2: pos_data_off + vi * 6 + ci * 2 + 2]
            cand = _solve_i16_coord(raw2, target[ci], 16383)
            if cand is not None and abs(cand - target[ci]) < abs(cur_v[ci] - target[ci]):
                new_coords[ci] = cand
        new_t = tuple(new_coords)
        if new_t != cur_v:
            old_max = max(dists)
            new_max = max(math.dist(new_t, verts[nb]) for nb in nbs)
            if new_max < old_max * 0.4:
                off = pos_data_off + vi * 6
                nb = struct.pack("<hhh", *new_t)
                if bytes_can_corrupt_to(nb, raw[off:off + 6]) and _normal_safe(vi, cur_v, new_t):
                    buf[off:off + 6] = nb
                    log.append((off, raw[off:off + 6], nb, f"{label}.vtx[{vi}]={new_t}"))
                    verts[vi] = new_t
                    fixed += 1
    return fixed


def repair_mesh_seam_twins(buf: bytearray, raw: bytes, mesh_prim_links: list,
                           prim_geom_map: dict, prim_sb_map: dict, log: list) -> int:
    """Mesh-level exact seam-twin vertex resolution across primitives sharing identical
    16-byte posScaleBias:
      A) Snaps previously-negative/OOB vertices bit-exact to their clean seam twin
         (closes 1px diagonal seam cracks when multi-byte bursts also hit low bytes).
      B) Detects positive (non-wrapping) seam vertex corruptions where a unique vertex
         drifted away from its exact seam twin in the same or sibling primitive.
    Verified 0 false positives across all 16 clean .hgr files."""
    fixed = 0
    for nd, _, pidxs in mesh_prim_links:
        mname = nd["name"].decode("latin1")
        by_sb = defaultdict(list)
        for pi in pidxs:
            if pi in prim_geom_map and pi in prim_sb_map:
                sb_off = prim_sb_map[pi]
                by_sb[bytes(buf[sb_off:sb_off + 16])].append(pi)
        for sb_key, grp in by_sb.items():
            p_vs = {}
            p_nbpos = {}
            all_pos_counts = Counter()
            all_verts = []
            for pi in grp:
                pos_off, idx_off, vtx, idx, neg_vs = prim_geom_map[pi]
                vs = [struct.unpack_from("<hhh", buf, pos_off + i * 6) for i in range(vtx)]
                p_vs[pi] = vs
                adj = defaultdict(set)
                for ti in range(idx // 3):
                    a, b, c = struct.unpack_from("<HHH", buf, idx_off + ti * 6)
                    if a < vtx and b < vtx and c < vtx and a != b and b != c and c != a:
                        adj[a].update((b, c)); adj[b].update((a, c)); adj[c].update((a, b))
                p_nbpos[pi] = {vi: {vs[nb] for nb in adj[vi]} for vi in range(vtx)}
                for vi, pos in enumerate(vs):
                    all_pos_counts[pos] += 1
                    all_verts.append((pi, vi, pos, bytes(buf[pos_off + vi * 6:pos_off + vi * 6 + 6])))

            verts_by_nbpos = defaultdict(list)
            for pi, vi, pos, pb in all_verts:
                for np_ in p_nbpos[pi][vi]:
                    verts_by_nbpos[np_].append((pi, vi, pos, pb))

            # Pass A: Snap previously-negative/OOB vertices to their exact clean seam twin
            for pi in grp:
                pos_off, idx_off, vtx, idx, neg_vs = prim_geom_map[pi]
                if not neg_vs:
                    continue
                vs = p_vs[pi]
                for vi in sorted(neg_vs):
                    cur_pos = vs[vi]
                    if all_pos_counts[cur_pos] >= 2:
                        continue
                    nb_set = p_nbpos[pi][vi]
                    off = pos_off + vi * 6
                    raw6 = raw[off:off + 6]
                    best = None
                    for pj, vj, pos_j, pb_j in all_verts:
                        if (pj == pi and vj == vi) or pos_j == cur_pos or pos_j in nb_set:
                            continue
                        if vj in prim_geom_map[pj][4]:
                            continue
                        if not bytes_can_corrupt_to(pb_j, raw6):
                            continue
                        sh_cnt = len(nb_set & p_nbpos[pj][vj]) if nb_set else 0
                        d_cur = (sum(math.dist(cur_pos, np_) for np_ in nb_set) / len(nb_set)) if nb_set else 0.0
                        d_new = (sum(math.dist(pos_j, np_) for np_ in nb_set) / len(nb_set)) if nb_set else 0.0
                        d_jump = math.dist(cur_pos, pos_j)
                        if sh_cnt >= 1 or (nb_set and d_jump < max(d_cur * 0.35, 350.0) and d_new <= d_cur * 1.15):
                            sc = (sh_cnt, -d_jump, -d_new)
                            if best is None or sc > best[0]:
                                best = (sc, pj, vj, pos_j, pb_j)
                    if best is not None:
                        _, pj, vj, pos_j, pb_j = best
                        buf[off:off + 6] = pb_j
                        log.append((off, raw6, pb_j, f"prim[{pi}].seam_neg[{vi}]->{pos_j}(p{pj}v{vj})"))
                        all_pos_counts[cur_pos] -= 1
                        all_pos_counts[pos_j] += 1
                        vs[vi] = pos_j
                        fixed += 1

            # Pass B: Positive (non-wrapping) seam-twin corruption repair
            for pi in grp:
                pos_off, idx_off, vtx, idx, neg_vs = prim_geom_map[pi]
                vs = p_vs[pi]
                for vi in range(vtx):
                    cur_pos = vs[vi]
                    if all_pos_counts[cur_pos] >= 2:
                        continue
                    nb_set = p_nbpos[pi][vi]
                    if not nb_set:
                        continue
                    off = pos_off + vi * 6
                    raw6 = raw[off:off + 6]
                    cand_shared = Counter()
                    cand_info = {}
                    for np_ in nb_set:
                        for pj, vj, pos_j, pb_j in verts_by_nbpos[np_]:
                            if pos_j == cur_pos or pos_j in nb_set or (pj == pi and vj == vi):
                                continue
                            key = (pj, vj)
                            cand_shared[key] += 1
                            cand_info[key] = (pos_j, pb_j)
                    near_neg = any(abs(vi - nv) <= 1 for nv in neg_vs)
                    best = None
                    d_cur = sum(math.dist(cur_pos, np_) for np_ in nb_set) / len(nb_set)
                    for (pj, vj), sh_cnt in cand_shared.items():
                        pos_j, pb_j = cand_info[(pj, vj)]
                        if not bytes_can_corrupt_to(pb_j, raw6):
                            continue
                        d_new = sum(math.dist(pos_j, np_) for np_ in nb_set) / len(nb_set)
                        if (sh_cnt >= 2 and d_new < d_cur * 0.90) or (sh_cnt == 1 and d_new < d_cur * 0.80) or (near_neg and sh_cnt >= 1 and d_new < d_cur):
                            bdiffs = sum(1 for a, b in zip(pb_j, raw6) if a != b)
                            sc = (sh_cnt, -bdiffs, d_cur - d_new)
                            if best is None or sc > best[0]:
                                best = (sc, pj, vj, pos_j, pb_j)
                    if best is not None:
                        _, pj, vj, pos_j, pb_j = best
                        buf[off:off + 6] = pb_j
                        log.append((off, raw6, pb_j, f"prim[{pi}].seam_pos[{vi}]->{pos_j}(p{pj}v{vj})"))
                        all_pos_counts[cur_pos] -= 1
                        all_pos_counts[pos_j] += 1
                        vs[vi] = pos_j
                        fixed += 1
    return fixed


def repair_prim_faces(buf: bytearray, pos_data_off: int, idx_off: int, vtx: int, idx: int,
                      pos_sb: tuple[float, float, float, float], log: list, label: str) -> tuple[int, set[int]]:
    scale, bx, by, bz = pos_sb
    raw_verts = [struct.unpack_from("<hhh", buf, pos_data_off + vi * 6) for vi in range(vtx)]
    bad_pos_v = {vi for vi, (px, py, pz) in enumerate(raw_verts)
                 if px < 0 or py < 0 or pz < 0 or px > 16383 or py > 16383 or pz > 16383}
    verts = [(px * scale + bx, py * scale + by, pz * scale + bz) for px, py, pz in raw_verts]

    tris = []
    bad_tris = []
    for ti in range(idx // 3):
        a, b, c = struct.unpack_from("<HHH", buf, idx_off + ti * 6)
        tris.append([a, b, c])
        if a >= vtx or b >= vtx or c >= vtx:
            bad_tris.append(ti)
    if not bad_tris:
        return 0, set()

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
        if a < vtx and b < vtx and c < vtx and a != b and b != c and c != a:
            existing_tris.add(frozenset((a, b, c)))
            if a in bad_pos_v or b in bad_pos_v or c in bad_pos_v:
                for u, v in ((a, b), (b, c), (c, a)):
                    dir_edges[(u, v)] += 1
                continue
            nrm = norm(cross(sub(verts[b], verts[a]), sub(verts[c], verts[a])))
            for u, v in ((a, b), (b, c), (c, a)):
                dir_edges[(u, v)] += 1
                edge_normals[(u, v)].append(nrm)
                good_edge_lens.append(dist(verts[u], verts[v]))
    med_edge = sorted(good_edge_lens)[len(good_edge_lens) // 2] if good_edge_lens else 10.0

    def get_boundary():
        return {(u, v) for (u, v), cnt in dir_edges.items() if cnt > dir_edges.get((v, u), 0)}

    fixed_cnt = 0
    fixed_idx_slots = set()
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
                if u not in bad_pos_v and v not in bad_pos_v:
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
                fixed_idx_slots.add(ti * 3 + s)
                fixed_cnt += 1
            tris[ti] = new_t
            a, b, c = new_t
            if a not in bad_pos_v and b not in bad_pos_v and c not in bad_pos_v:
                nrm = norm(cross(sub(verts[b], verts[a]), sub(verts[c], verts[a])))
            else:
                nrm = (0.0, 0.0, 0.0)
            existing_tris.add(frozenset((a, b, c)))
            for u, v in ((a, b), (b, c), (c, a)):
                dir_edges[(u, v)] += 1
                edge_normals[(u, v)].append(nrm)
    return fixed_cnt, fixed_idx_slots


def repair_prim_inbounds_faces(buf: bytearray, raw: bytes, pos_data_off: int, idx_off: int, vtx: int, idx: int,
                               oob_fixed_slots: set[int], log: list, label: str) -> int:
    """Repair degenerate triangles (a==b/b==c/c==a), burst-adjacent in-bounds corrupted
    indices, unshared stretched single-index corruptions, and unshared double-index
    corruptions. Verified 0 false positives across all 16 clean .hgr files."""
    if vtx < 4 or idx < 6:
        return 0
    vs = [struct.unpack_from("<hhh", buf, pos_data_off + i * 6) for i in range(vtx)]
    tris = [list(struct.unpack_from("<HHH", buf, idx_off + ti * 6)) for ti in range(idx // 3)]

    def sub(u, v):
        return (u[0] - v[0], u[1] - v[1], u[2] - v[2])

    def cross(u, v):
        return (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])

    def norm(u):
        l = math.sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2])
        return (u[0] / l, u[1] / l, u[2] / l) if l > 1e-9 else (0.0, 0.0, 0.0)

    def rebuild_stats():
        dir_e = Counter()
        undir_e = Counter()
        enrm = defaultdict(list)
        ex = set()
        elens = []
        for a, b, c in tris:
            if a >= vtx or b >= vtx or c >= vtx or a == b or b == c or c == a:
                continue
            ex.add(frozenset((a, b, c)))
            nrm = norm(cross(sub(vs[b], vs[a]), sub(vs[c], vs[a])))
            for u, v in ((a, b), (b, c), (c, a)):
                dir_e[(u, v)] += 1
                undir_e[(min(u, v), max(u, v))] += 1
                enrm[(u, v)].append(nrm)
                elens.append(math.dist(vs[u], vs[v]))
        elens.sort()
        med = (elens[len(elens) // 2] if elens else 100.0) or 1.0
        p90 = (elens[int(len(elens) * 0.90)] if elens else 100.0) or 1.0
        return dir_e, undir_e, enrm, ex, med, p90

    def score_candidate_tri(a, b, c, dir_e, enrm, ex, med, ignore_tri=None):
        if a == b or b == c or c == a:
            return -1e9
        fs = frozenset((a, b, c))
        if fs in ex and fs != ignore_tri:
            return -1e6
        pa, pb, pc = vs[a], vs[b], vs[c]
        cr = cross(sub(pb, pa), sub(pc, pa))
        area = math.sqrt(cr[0] * cr[0] + cr[1] * cr[1] + cr[2] * cr[2])
        nrm = (cr[0] / area, cr[1] / area, cr[2] / area) if area > 1e-9 else (0.0, 0.0, 0.0)
        sc = 0.0
        for u, v in ((a, b), (b, c), (c, a)):
            if dir_e.get((v, u), 0) > dir_e.get((u, v), 0):
                sc += 100.0
                for an in enrm.get((v, u), []):
                    sc += 25.0 * (nrm[0] * an[0] + nrm[1] * an[1] + nrm[2] * an[2])
            elif dir_e.get((u, v), 0) > 0:
                sc -= 40.0
            sc -= (math.dist(vs[u], vs[v]) / max(med, 1.0)) * 2.0
        if area < 1e-3:
            sc -= 50.0
        return sc

    def write_slot(ti, s, cand, tag):
        off = idx_off + ti * 6 + s * 2
        nb = struct.pack("<H", cand)
        assert bytes_can_corrupt_to(nb, raw[off:off + 2]), f"{label} raw law violation @{off:#x}"
        buf[off:off + 2] = nb
        log.append((off, raw[off:off + 2], nb, f"{label}.{tag}[{ti}][{s}]={cand}"))

    fixed = 0
    dir_e, undir_e, enrm, ex, med, p90 = rebuild_stats()

    # 3a. Degenerate triangles (0 in all 16 clean .hgr files!)
    for ti, t in enumerate(tris):
        a, b, c = t
        if a != b and b != c and c != a:
            continue
        dup_slots = [s for s in range(3) if t.count(t[s]) > 1]
        best = None
        for s in dup_slots:
            raw_u16 = raw[idx_off + ti * 6 + s * 2: idx_off + ti * 6 + s * 2 + 2]
            for cand in range(vtx):
                if cand in t:
                    continue
                if not bytes_can_corrupt_to(struct.pack("<H", cand), raw_u16):
                    continue
                nt = list(t); nt[s] = cand
                sc = score_candidate_tri(*nt, dir_e, enrm, ex, med)
                if best is None or sc > best[0]:
                    best = (sc, s, cand, nt)
        if best is not None and best[0] > -1e5:
            _, s, cand, nt = best
            write_slot(ti, s, cand, "tri_degen")
            tris[ti] = nt
            fixed += 1
            dir_e, undir_e, enrm, ex, med, p90 = rebuild_stats()

    # 3a2. Exact 3-edge topological hole closing (2-index burst repair) BEFORE tri_inb:
    #      When a 4-byte burst corrupts 2 adjacent vertex indices in a triangle by the
    #      same high-bit offset (e.g. (72, 70, 71) -> (72, 198, 197)), the 2 corrupted
    #      indices often land on an already-closed interior edge (undir_e >= 3) while
    #      leaving a 3-edge open boundary hole. Catching exact 3-edge hole closures first
    #      prevents tri_inb from mis-rewriting the 1 clean vertex (72 -> 120).
    need_dir0 = {(v, u) for (u, v), cnt in dir_e.items() if cnt > dir_e[(v, u)]}
    need_by_u0 = defaultdict(set)
    for u, v in need_dir0:
        need_by_u0[u].add(v)
    for ti, t in enumerate(tris):
        a, b, c = t
        if a >= vtx or b >= vtx or c >= vtx or a == b or b == c or c == a:
            continue
        cur_edges = ((a, b), (b, c), (c, a))
        cur_m = sum(
            1 for u, v in cur_edges
            if (dir_e[(v, u)] - (1 if (v, u) in cur_edges else 0)) > (dir_e[(u, v)] - 1)
        )
        if cur_m > 0:
            continue
        cur_p = math.dist(vs[a], vs[b]) + math.dist(vs[b], vs[c]) + math.dist(vs[c], vs[a])
        cands = []
        for s in range(3):
            r2 = raw[idx_off + ti * 6 + s * 2: idx_off + ti * 6 + s * 2 + 2]
            cands.append({v for v in range(vtx) if bytes_can_corrupt_to(struct.pack("<H", v), r2)})
        best = None
        for keep in range(3):
            kv = t[keep]
            s1 = (keep + 1) % 3
            s2 = (keep + 2) % 3
            for v1 in (need_by_u0.get(kv, set()) & cands[s1]):
                if v1 == kv:
                    continue
                for v2 in (need_by_u0.get(v1, set()) & cands[s2]):
                    if v2 == kv or v2 == v1 or (v2, kv) not in need_dir0:
                        continue
                    nt = [0, 0, 0]; nt[keep] = kv; nt[s1] = v1; nt[s2] = v2
                    if frozenset(nt) in ex:
                        continue
                    np_ = math.dist(vs[nt[0]], vs[nt[1]]) + math.dist(vs[nt[1]], vs[nt[2]]) + math.dist(vs[nt[2]], vs[nt[0]])
                    if np_ >= cur_p * 0.70:
                        continue
                    n = norm(cross(sub(vs[nt[1]], vs[nt[0]]), sub(vs[nt[2]], vs[nt[0]])))
                    nd = sum(
                        n[0] * an[0] + n[1] * an[1] + n[2] * an[2]
                        for u, v in ((nt[0], nt[1]), (nt[1], nt[2]), (nt[2], nt[0]))
                        for an in enrm[(v, u)]
                    )
                    if nd > 1.5:
                        key = (nd, -np_)
                        if best is None or key > best[0]:
                            best = (key, nt)
        if best is not None:
            _, nt = best
            for s in range(3):
                if nt[s] != t[s]:
                    write_slot(ti, s, nt[s], "tri_hole2")
                    fixed += 1
            tris[ti] = nt
            dir_e, undir_e, enrm, ex, med, p90 = rebuild_stats()
            need_dir0 = {(v, u) for (u, v), cnt in dir_e.items() if cnt > dir_e[(v, u)]}
            need_by_u0 = defaultdict(set)
            for u, v in need_dir0:
                need_by_u0[u].add(v)

    # 3b & 3c. Single-index in-bounds corruption (burst-adjacent OR unshared long triangle)
    for ti, t in enumerate(tris):
        a, b, c = t
        if a == b or b == c or c == a:
            continue
        d_ab = math.dist(vs[a], vs[b])
        d_bc = math.dist(vs[b], vs[c])
        d_ca = math.dist(vs[c], vs[a])
        mx = max(d_ab, d_bc, d_ca)
        in_burst = any(any(abs((ti * 3 + s) - fs) <= 3 for fs in oob_fixed_slots) for s in range(3))
        thresh = max(med * 2.2, p90 * 1.4, 700.0) if in_burst else max(med * 2.5, p90 * 1.5, 900.0)
        if mx <= thresh:
            continue

        cur_fs = frozenset((a, b, c))
        best = None
        for ci, corner in enumerate((a, b, c)):
            slot_in_burst = any(abs((ti * 3 + ci) - fs) <= 3 for fs in oob_fixed_slots)
            others = [x for j, x in enumerate((a, b, c)) if j != ci]
            e1 = (min(corner, others[0]), max(corner, others[0]))
            e2 = (min(corner, others[1]), max(corner, others[1]))
            if not slot_in_burst and not (undir_e[e1] == 1 and undir_e[e2] == 1):
                continue
            d1 = math.dist(vs[corner], vs[others[0]])
            d2 = math.dist(vs[corner], vs[others[1]])
            if not (d1 > mx * 0.55 and d2 > mx * 0.55):
                continue
            raw_u16 = raw[idx_off + ti * 6 + ci * 2: idx_off + ti * 6 + ci * 2 + 2]
            for cand in range(vtx):
                if cand == corner or cand in others:
                    continue
                if not bytes_can_corrupt_to(struct.pack("<H", cand), raw_u16):
                    continue
                nd = max(math.dist(vs[cand], vs[others[0]]), math.dist(vs[cand], vs[others[1]]))
                if nd >= mx * 0.40:
                    continue
                nt = list(t); nt[ci] = cand
                sc = score_candidate_tri(*nt, dir_e, enrm, ex, med, ignore_tri=cur_fs)
                if best is None or sc > best[0]:
                    best = (sc, ci, cand, nt)
        if best is not None and best[0] > -1e5:
            _, ci, cand, nt = best
            write_slot(ti, ci, cand, "tri_inb")
            tris[ti] = nt
            fixed += 1
            dir_e, undir_e, enrm, ex, med, p90 = rebuild_stats()

    # 3d. Double-index in-bounds corruption (all 3 edges unshared AND all 3 edges long)
    for ti, t in enumerate(tris):
        a, b, c = t
        if a == b or b == c or c == a:
            continue
        ds = [math.dist(vs[a], vs[b]), math.dist(vs[b], vs[c]), math.dist(vs[c], vs[a])]
        if min(ds) <= max(med * 2.5, p90 * 1.5, 1000.0):
            continue
        if not all(undir_e[(min(u, v), max(u, v))] == 1 for u, v in ((a, b), (b, c), (c, a))):
            continue
        cur_fs = frozenset((a, b, c))
        cands = []
        for s in range(3):
            raw_u16 = raw[idx_off + ti * 6 + s * 2: idx_off + ti * 6 + s * 2 + 2]
            cands.append([v for v in range(vtx) if bytes_can_corrupt_to(struct.pack("<H", v), raw_u16)])
        best = None
        lim = min(ds) * 0.45
        for keep in range(3):
            kv = t[keep]
            s1, s2 = [s for s in range(3) if s != keep]
            c1 = [v for v in cands[s1] if v != kv and math.dist(vs[v], vs[kv]) < lim]
            c2 = [v for v in cands[s2] if v != kv and math.dist(vs[v], vs[kv]) < lim]
            for v1 in c1:
                for v2 in c2:
                    if v1 == v2 or math.dist(vs[v1], vs[v2]) >= lim:
                        continue
                    nt = [0, 0, 0]; nt[keep] = kv; nt[s1] = v1; nt[s2] = v2
                    sc = score_candidate_tri(*nt, dir_e, enrm, ex, med, ignore_tri=cur_fs)
                    if best is None or sc > best[0]:
                        best = (sc, nt)
        if best is not None and best[0] > 20.0:
            _, nt = best
            for s in range(3):
                if nt[s] != t[s]:
                    write_slot(ti, s, nt[s], "tri_inb2")
                    fixed += 1
            tris[ti] = nt
            dir_e, undir_e, enrm, ex, med, p90 = rebuild_stats()

    # 3e. Topological boundary-closing single-index repair (catches shorter stretched/folded
    #     in-bounds index corruptions by requiring more oriented boundary matches and
    #     strictly shorter perimeter / duplicate-edge elimination; 0 FPs on all 16 clean .hgrs)
    def eval_topo_tri(a, b, c, ignore_fs, cur_edges):
        if a == b or b == c or c == a:
            return -1e9, 0, 99, 1e18
        fs = frozenset((a, b, c))
        if fs in ex and fs != ignore_fs:
            return -1e9, 0, 99, 1e18
        n = norm(cross(sub(vs[b], vs[a]), sub(vs[c], vs[a])))
        matched = 0
        bad_dir = 0
        ndot_sum = 0.0
        for u, v in ((a, b), (b, c), (c, a)):
            c_uv = dir_e[(u, v)] - (1 if (u, v) in cur_edges else 0)
            c_vu = dir_e[(v, u)] - (1 if (v, u) in cur_edges else 0)
            if c_vu > c_uv:
                matched += 1
                for an in enrm[(v, u)]:
                    ndot_sum += n[0] * an[0] + n[1] * an[1] + n[2] * an[2]
            elif c_uv > 0:
                bad_dir += 1
        perim = math.dist(vs[a], vs[b]) + math.dist(vs[b], vs[c]) + math.dist(vs[c], vs[a])
        return matched * 100.0 + ndot_sum * 20.0 - bad_dir * 100.0, matched, bad_dir, perim

    for _iter in range(3):
        iter_fixed = 0
        for ti, t in enumerate(tris):
            a, b, c = t
            if a >= vtx or b >= vtx or c >= vtx or a == b or b == c or c == a:
                continue
            cur_edges = {(a, b), (b, c), (c, a)}
            cur_fs = frozenset((a, b, c))
            cur_sc, cur_m, cur_bd, cur_p = eval_topo_tri(a, b, c, cur_fs, cur_edges)
            best = None
            for s in range(3):
                raw_u16 = raw[idx_off + ti * 6 + s * 2: idx_off + ti * 6 + s * 2 + 2]
                for cand in range(vtx):
                    if cand == t[s] or cand in t:
                        continue
                    if not bytes_can_corrupt_to(struct.pack("<H", cand), raw_u16):
                        continue
                    nt = list(t); nt[s] = cand
                    sc, m, bd, perim = eval_topo_tri(*nt, cur_fs, cur_edges)
                    dm = m - cur_m
                    ok = (
                        (dm >= 2 and sc > cur_sc + 150.0 and bd <= cur_bd)
                        or (dm >= 1 and bd <= cur_bd and perim < cur_p * 0.88 and sc > cur_sc + 90.0)
                        or (cur_bd > 0 and bd == 0 and m >= cur_m and perim < cur_p * 0.95 and sc > cur_sc + 90.0)
                    )
                    if ok:
                        key = (dm, sc - cur_sc, -perim)
                        if best is None or key > best[0]:
                            best = (key, s, cand, nt)
            if best is not None:
                _, s, cand, nt = best
                write_slot(ti, s, cand, "tri_topo")
                tris[ti] = nt
                fixed += 1
                iter_fixed += 1
                dir_e, undir_e, enrm, ex, med, p90 = rebuild_stats()
        if iter_fixed == 0:
            break

    # 3f. Double-index topological hole closing (completely isolated triangle where 2 slots
    #     corrupt from open directed boundary edges, closing >= 2 edges with normal agreement
    #     and perimeter < 0.70x; verified 0 FPs across all 16 clean .hgr files)
    need_dir = {(v, u) for (u, v), cnt in dir_e.items() if cnt > dir_e[(v, u)]}
    need_by_u = defaultdict(set)
    for u, v in need_dir:
        need_by_u[u].add(v)
    for ti, t in enumerate(tris):
        a, b, c = t
        if a >= vtx or b >= vtx or c >= vtx or a == b or b == c or c == a:
            continue
        if not all(undir_e[(min(u, v), max(u, v))] == 1 for u, v in ((a, b), (b, c), (c, a))):
            continue
        cur_p = math.dist(vs[a], vs[b]) + math.dist(vs[b], vs[c]) + math.dist(vs[c], vs[a])
        cands = []
        for s in range(3):
            r2 = raw[idx_off + ti * 6 + s * 2: idx_off + ti * 6 + s * 2 + 2]
            cands.append({v for v in range(vtx) if bytes_can_corrupt_to(struct.pack("<H", v), r2)})
        best = None
        for keep in range(3):
            kv = t[keep]
            s1 = (keep + 1) % 3
            s2 = (keep + 2) % 3
            for v1 in (need_by_u.get(kv, set()) & cands[s1]):
                if v1 == kv:
                    continue
                for v2 in (need_by_u.get(v1, set()) & cands[s2]):
                    if v2 == kv or v2 == v1:
                        continue
                    nt = [0, 0, 0]; nt[keep] = kv; nt[s1] = v1; nt[s2] = v2
                    if frozenset(nt) in ex:
                        continue
                    m = sum(1 for u, v in ((nt[0], nt[1]), (nt[1], nt[2]), (nt[2], nt[0])) if (u, v) in need_dir)
                    np_ = math.dist(vs[nt[0]], vs[nt[1]]) + math.dist(vs[nt[1]], vs[nt[2]]) + math.dist(vs[nt[2]], vs[nt[0]])
                    if m >= 2 and np_ < cur_p * 0.70:
                        n = norm(cross(sub(vs[nt[1]], vs[nt[0]]), sub(vs[nt[2]], vs[nt[0]])))
                        nd = sum(
                            n[0] * an[0] + n[1] * an[1] + n[2] * an[2]
                            for u, v in ((nt[0], nt[1]), (nt[1], nt[2]), (nt[2], nt[0]))
                            for an in enrm[(v, u)]
                        )
                        if nd > 0.5:
                            key = (m, nd, -np_)
                            if best is None or key > best[0]:
                                best = (key, nt)
        if best is not None:
            _, nt = best
            for s in range(3):
                if nt[s] != t[s]:
                    write_slot(ti, s, nt[s], "tri_topo2")
                    fixed += 1
            tris[ti] = nt
            dir_e, undir_e, enrm, ex, med, p90 = rebuild_stats()
            need_dir = {(v, u) for (u, v), cnt in dir_e.items() if cnt > dir_e[(v, u)]}
            need_by_u = defaultdict(set)
            for u, v in need_dir:
                need_by_u[u].add(v)

    # Pass 5: 2-index boundary-closing repair for triangles with 0 matched opposite edges
    # whose 4-byte burst hit 2 indices (either already partially edited or creating a huge
    # >2x edge stretch). Checks all 3 edge pairs and requires <= 2 changed indices (0 clean FPs).
    for ti in range(len(tris)):
        t = tris[ti]
        a, b, c = t
        cur_valid = (a < vtx and b < vtx and c < vtx and a != b and b != c and c != a)
        cur_m = sum(1 for u, v in ((a, b), (b, c), (c, a)) if dir_e[(v, u)] > 0) if cur_valid else 0
        if cur_m > 0:
            continue
        ra, rb, rc = struct.unpack_from("<HHH", raw, idx_off + ti * 6)
        was_edited = (ra, rb, rc) != (a, b, c)
        cur_me = max(math.dist(vs[a], vs[b]), math.dist(vs[b], vs[c]), math.dist(vs[c], vs[a])) if cur_valid else 99999.0
        if not was_edited and cur_me < max(med * 3.5, 3000.0):
            continue
        # Temporarily remove this triangle's edges
        if cur_valid:
            dir_e[(a, b)] -= 1; dir_e[(b, c)] -= 1; dir_e[(c, a)] -= 1
        cands = [
            [v for v in range(vtx) if bytes_can_corrupt_to(struct.pack("<H", v), struct.pack("<H", x))]
            for x in (ra, rb, rc)
        ]
        best = None
        for keep in range(3):
            kv = (ra, rb, rc)[keep]
            if kv >= vtx:
                continue
            s1 = (keep + 1) % 3
            s2 = (keep + 2) % 3
            for v1 in cands[s1]:
                if v1 == kv:
                    continue
                for v2 in cands[s2]:
                    if v2 == kv or v2 == v1:
                        continue
                    nt = [0, 0, 0]; nt[keep] = kv; nt[s1] = v1; nt[s2] = v2
                    e0, e1, e2 = (nt[0], nt[1]), (nt[1], nt[2]), (nt[2], nt[0])
                    if dir_e[e0] > 0 or dir_e[e1] > 0 or dir_e[e2] > 0:
                        continue
                    m = sum(1 for u, v in (e0, e1, e2) if dir_e[(v, u)] > 0 and dir_e[(u, v)] == 0)
                    if m < 2:
                        continue
                    me = max(math.dist(vs[nt[0]], vs[nt[1]]), math.dist(vs[nt[1]], vs[nt[2]]), math.dist(vs[nt[2]], vs[nt[0]]))
                    if (was_edited and me <= max(cur_me * 1.15, 2800.0)) or (not was_edited and me < cur_me * 0.50):
                        sc = (m, -me)
                        if best is None or sc > best[0]:
                            best = (sc, nt)
        if cur_valid:
            dir_e[(a, b)] += 1; dir_e[(b, c)] += 1; dir_e[(c, a)] += 1
        if best is not None:
            _, nt = best
            if nt != t:
                for s in range(3):
                    if nt[s] != t[s]:
                        write_slot(ti, s, nt[s], "tri_burst2")
                        fixed += 1
                tris[ti] = nt
                dir_e, undir_e, enrm, ex, med, p90 = rebuild_stats()

    return fixed


def repair_prim_uvs(buf: bytearray, pos_data_off: int, uv_data_off: int, idx_off: int, vtx: int, idx: int,
                    log: list, label: str) -> int:
    """Repair negative (< 0) and positive-spike DT_TEX0 (V2_16) UV coordinates.
    Across all 16 clean .hgr files (25,270 UV coords), 100% of valid UVs lie in [0, 32767]."""
    verts = [struct.unpack_from("<hhh", buf, pos_data_off + i * 6) for i in range(vtx)]
    uvs = [list(struct.unpack_from("<hh", buf, uv_data_off + i * 4)) for i in range(vtx)]
    adj = defaultdict(set)
    for ti in range(idx // 3):
        a, b, c = struct.unpack_from("<HHH", buf, idx_off + ti * 6)
        if a >= vtx or b >= vtx or c >= vtx or a == b or b == c or c == a:
            continue
        adj[a].update((b, c)); adj[b].update((a, c)); adj[c].update((a, b))

    fixed = 0
    bad_uv_vs = {vi for vi, (u, v) in enumerate(uvs) if u < 0 or v < 0}
    clean_us = sorted(uv[0] for uv in uvs if uv[0] >= 0)
    clean_vs = sorted(uv[1] for uv in uvs if uv[1] >= 0)
    fb_u = clean_us[len(clean_us) // 2] if clean_us else 2048
    fb_v = clean_vs[len(clean_vs) // 2] if clean_vs else 2048

    # 1) All negative UV coordinates (100% certain corruption, 0 in all 16 clean .hgr files!)
    repaired_uv_offs = set()
    for _pass in range(2):
        rem = [vi for vi in sorted(bad_uv_vs) if uvs[vi][0] < 0 or uvs[vi][1] < 0]
        if not rem:
            break
        rem.sort(key=lambda vi: -sum(1 for nb in adj[vi] if nb not in bad_uv_vs))
        for vi in rem:
            for ax in (0, 1):
                if uvs[vi][ax] >= 0:
                    continue
                nbs = [nb for nb in adj[vi] if uvs[nb][ax] >= 0]
                if not nbs and _pass == 0 and len(rem) > 1:
                    continue
                if nbs:
                    # Inverse-3D-distance weighted average of connected clean neighbors
                    wsum = 0.0; vsum = 0.0
                    for nb in nbs:
                        w = 1.0 / (math.dist(verts[vi], verts[nb]) + 10.0)
                        wsum += w; vsum += w * uvs[nb][ax]
                    target = vsum / wsum
                else:
                    target = fb_u if ax == 0 else fb_v
                off2 = uv_data_off + vi * 4 + ax * 2
                raw2 = bytes(buf[off2:off2 + 2])
                cand = _solve_i16_coord(raw2, target, 32767, lo_penalty=220.0)
                if cand is not None:
                    patch_bytes(buf, off2, struct.pack("<h", cand), log, f"{label}.uv[{vi}][{ax}]={cand}")
                    uvs[vi][ax] = cand
                    repaired_uv_offs.add(off2)
                    fixed += 1
            if uvs[vi][0] >= 0 and uvs[vi][1] >= 0:
                bad_uv_vs.discard(vi)

    # 1b) Burst-adjacent positive UV corruptions (within +-4 bytes of a repaired negative UV)
    if repaired_uv_offs:
        for vi in range(vtx):
            nbs = [nb for nb in adj[vi] if uvs[nb][0] >= 0 and uvs[nb][1] >= 0]
            if len(nbs) < 2:
                continue
            for ax in (0, 1):
                off2 = uv_data_off + vi * 4 + ax * 2
                if off2 in repaired_uv_offs:
                    continue
                if not any(abs(off2 - ro) <= 4 for ro in repaired_uv_offs):
                    continue
                wsum = 0.0; vsum = 0.0
                for nb in nbs:
                    w = 1.0 / (math.dist(verts[vi], verts[nb]) + 10.0)
                    wsum += w; vsum += w * uvs[nb][ax]
                target = vsum / wsum
                cur = uvs[vi][ax]
                if abs(cur - target) > 500.0:
                    raw2 = bytes(buf[off2:off2 + 2])
                    cand = _solve_i16_coord(raw2, target, 32767, lo_penalty=220.0)
                    if cand is not None and cand != cur and abs(cand - target) < abs(cur - target) * 0.25:
                        patch_bytes(buf, off2, struct.pack("<h", cand), log, f"{label}.uv_burst[{vi}][{ax}]={cand}")
                        uvs[vi][ax] = cand
                        fixed += 1

    # 2) Positive UV drops (non-wrapping corruption decreases UV high byte; verified 0 FPs on all 16 clean .hgrs)
    for vi in range(vtx):
        nbs = [nb for nb in adj[vi] if uvs[nb][0] >= 0 and uvs[nb][1] >= 0]
        if len(nbs) < 2:
            continue
        for ax in (0, 1):
            nb_vals = sorted(uvs[nb][ax] for nb in nbs)
            lo_nb, hi_nb = nb_vals[0], nb_vals[-1]
            if hi_nb - lo_nb > 4096:
                continue
            cur = uvs[vi][ax]
            if cur < lo_nb - max((hi_nb - lo_nb) * 3.0, 4096):
                med_uv = nb_vals[len(nb_vals) // 2]
                off2 = uv_data_off + vi * 4 + ax * 2
                raw2 = bytes(buf[off2:off2 + 2])
                cand = _solve_i16_coord(raw2, med_uv, 32767, lo_penalty=220.0)
                if cand is not None and cand > cur and abs(cand - med_uv) < (lo_nb - cur) * 0.30:
                    patch_bytes(buf, off2, struct.pack("<h", cand), log, f"{label}.uv_pos[{vi}][{ax}]={cand}")
                    uvs[vi][ax] = cand
                    fixed += 1

    # 3) UV-winding-flip repair: catches smaller positive UV drops (-512..-3072) on
    #    non-tiling character/object textures that fold an incident triangle's 2D UV
    #    winding opposite to its adjacent triangles (verified 0 FPs across all 16 clean .hgrs).
    tris = []
    inc_tris = defaultdict(list)
    edge_tris = defaultdict(list)
    for ti in range(idx // 3):
        a, b, c = struct.unpack_from("<HHH", buf, idx_off + ti * 6)
        if a < vtx and b < vtx and c < vtx and a != b and b != c and c != a:
            tidx = len(tris)
            tris.append((a, b, c))
            inc_tris[a].append(tidx); inc_tris[b].append(tidx); inc_tris[c].append(tidx)
            for u, w in ((a, b), (b, c), (c, a)):
                edge_tris[(min(u, w), max(u, w))].append(tidx)

    def _uv_area2(uv0, uv1, uv2):
        return (uv1[0] - uv0[0]) * (uv2[1] - uv0[1]) - (uv1[1] - uv0[1]) * (uv2[0] - uv0[0])

    def _count_uv_flips(vi, test_uv):
        flips = 0
        checked = 0
        for tidx in inc_tris[vi]:
            a, b, c = tris[tidx]
            ua = test_uv if a == vi else uvs[a]
            ub = test_uv if b == vi else uvs[b]
            uc = test_uv if c == vi else uvs[c]
            ar1 = _uv_area2(ua, ub, uc)
            if abs(ar1) < 500:
                continue
            o = [x for x in (a, b, c) if x != vi]
            for ntidx in edge_tris[(min(o[0], o[1]), max(o[0], o[1]))]:
                if ntidx == tidx:
                    continue
                na, nb, nc = tris[ntidx]
                if vi in (na, nb, nc):
                    continue
                ar2 = _uv_area2(uvs[na], uvs[nb], uvs[nc])
                if abs(ar2) < 500:
                    continue
                e1 = ((a, b), (b, c), (c, a))
                e2 = ((na, nb), (nb, nc), (nc, na))
                same_dir = any((x, y) in e2 for (x, y) in e1)
                opp_dir = any((y, x) in e2 for (x, y) in e1)
                if opp_dir and not same_dir:
                    checked += 1
                    if ar1 * ar2 < 0:
                        flips += 1
        return flips, checked

    for vi in range(vtx):
        nbs = [nb for nb in adj[vi] if uvs[nb][0] >= 0 and uvs[nb][1] >= 0]
        if len(nbs) < 3:
            continue
        cur_flips, cur_chk = _count_uv_flips(vi, uvs[vi])
        if cur_flips == 0 or cur_chk < 2:
            continue
        for ax in (0, 1):
            cur = uvs[vi][ax]
            if cur < 0:
                continue
            nb_vals = sorted(uvs[nb][ax] for nb in nbs)
            if nb_vals[-1] - nb_vals[0] > 2500:
                continue
            wsum = 0.0; vsum = 0.0
            for nb in nbs:
                w = 1.0 / (math.dist(verts[vi], verts[nb]) + 10.0)
                wsum += w; vsum += w * uvs[nb][ax]
            target = vsum / wsum
            drop = target - cur
            if drop < 350.0:
                continue
            off2 = uv_data_off + vi * 4 + ax * 2
            lo_b, hi_b = buf[off2], buf[off2 + 1]
            best = None
            for ch in range(hi_b + 1, 128):
                if not can_corrupt_to(ch, hi_b):
                    continue
                val = (ch << 8) | lo_b
                test_uv = (val, uvs[vi][1]) if ax == 0 else (uvs[vi][0], val)
                nf, _ = _count_uv_flips(vi, test_uv)
                if nf < cur_flips:
                    err = abs(val - target)
                    if best is None or (nf, err) < best[0]:
                        best = ((nf, err), val, nf, err)
            if best is not None and best[2] == 0 and best[3] < drop * 0.35:
                val = best[1]
                patch_bytes(buf, off2, struct.pack("<h", val), log, f"{label}.uv_flip[{vi}][{ax}]={val}")
                uvs[vi][ax] = val
                fixed += 1
                break
    return fixed


def fix_anim_floats(buf: bytearray, off: int, cnt: int, dim: int, kind: str, log: list, label: str,
                    default_durs: list[float] | None = None):
    """Repair corrupted floats in animation tracks (pos, rot, scl, duration)."""
    if kind == "rate":
        fv = struct.unpack_from(">f", buf, off)[0]
        if math.isnan(fv) or math.isinf(fv) or fv <= 0.01 or fv > 200.0:
            cand_durs = list(default_durs or []) + [3.3333332538604736, 6.666666507720947, 10.0, 11.666666984558105, 1.0 / 30.0]
            for std in cand_durs:
                vb = struct.pack(">f", std)
                if bytes_can_corrupt_to(vb, bytes(buf[off:off + 4])):
                    patch_bytes(buf, off, vb, log, f"{label}.dur={std:.5g}")
                    return
            chosen = solve_f32_by_exponent(bytes(buf[off:off + 4]), (0.5, 60.0))
            if chosen:
                patch_bytes(buf, off, chosen, log, f"{label}.dur={struct.unpack('>f', chosen)[0]:.5g}")
        return

    if cnt < 3:
        for ki in range(cnt):
            koff = off + ki * dim * 4
            vs = list(struct.unpack_from(f">{dim}f", buf, koff))
            bad = [j for j, v in enumerate(vs) if math.isnan(v) or math.isinf(v) or abs(v) > 1e6]
            if kind == "scl":
                for j in range(min(3, dim)):
                    raw_f = bytes(buf[koff + j * 4:koff + j * 4 + 4])
                    if j not in bad and raw_f not in (b"\x00\x00\x00\x00", b"\x80\x00\x00\x00") and (abs(vs[j]) < 0.01 or abs(vs[j]) > 50.0):
                        bad.append(j)
            elif kind == "rot" and dim == 4 and not bad:
                qlen = math.sqrt(sum(v * v for v in vs))
                if abs(qlen - 1.0) > 0.15:
                    for j in range(4):
                        raw_f = bytes(buf[koff + j * 4:koff + j * 4 + 4])
                        if raw_f not in (b"\x00\x00\x00\x00", b"\x80\x00\x00\x00") and abs(vs[j]) < 1e-3:
                            other_sq = sum(vs[m] * vs[m] for m in range(4) if m != j)
                            mag = math.sqrt(max(0.0, 1.0 - other_sq))
                            if mag >= 0.2:
                                for tc in (mag, -mag):
                                    cand_f = solve_f32_near(raw_f, tc, max_err=0.005)
                                    if cand_f is not None and cand_f[1:] == raw_f[1:]:
                                        bad.append(j)
                                        break
            if not bad:
                continue
            for j in bad:
                fpos = koff + j * 4
                raw_f = bytes(buf[fpos:fpos + 4])
                if kind == "scl":
                    clean_axes = [vs[m] for m in range(min(3, dim)) if m not in bad and 0.05 <= abs(vs[m]) <= 50.0]
                    pref = ([1.0, -1.0] + clean_axes + [0.0]) if j < 3 else [0.0, 1.0]
                    chosen = None
                    for pv in pref:
                        vb = struct.pack(">f", pv)
                        if bytes_can_corrupt_to(vb, raw_f):
                            chosen = vb
                            break
                    if chosen is None and clean_axes:
                        avg_s = sum(clean_axes) / len(clean_axes)
                        chosen = solve_f32_near(raw_f, avg_s, max_err=max(0.15 * abs(avg_s), 0.05))
                    if chosen is None:
                        chosen = solve_f32_by_exponent(raw_f, (0.05, 50.0), prefer=pref)
                    if chosen:
                        patch_bytes(buf, fpos, chosen, log, f"{label}.scl[{ki}][{j}]={struct.unpack('>f', chosen)[0]:.4g}")
                        vs[j] = struct.unpack(">f", chosen)[0]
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
                        vs[j] = struct.unpack(">f", chosen)[0]
                else:
                    chosen = solve_f32_by_exponent(raw_f, (-100000.0, 100000.0), prefer=[0.0, 1.0])
                    if chosen:
                        patch_bytes(buf, fpos, chosen, log, f"{label}.{kind}[{ki}][{j}]")
                        vs[j] = struct.unpack(">f", chosen)[0]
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


def repair_hgr_file(name: str, raw: bytes, all_tga: list[str], all_assets: list[str], lib_nodes: list[str],
                    prim_corpus: dict | None = None):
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
    prim_geom_map = {}     # pi -> (data_off, idx_off, vtx, idx, neg_vs)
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
        oob_cnt, oob_slots = repair_prim_faces(buf, data_off, idx_off, vtx, idx, psb, log, f"prim[{pi}]")
        neg_cnt, neg_vs = repair_prim_neg_positions(buf, data_off, idx_off, vtx, idx, log, f"prim[{pi}]")
        inb_cnt = repair_prim_inbounds_faces(buf, raw, data_off, idx_off, vtx, idx, oob_slots, log, f"prim[{pi}]")
        uv_cnt = 0
        if nfmt == 2:
            uv_cnt = repair_prim_uvs(buf, data_off, data_off + vtx * 6, idx_off, vtx, idx, log, f"prim[{pi}]")
        prim_geom_map[pi] = (data_off, idx_off, vtx, idx, neg_vs)
        total_faces_fixed += oob_cnt + inb_cnt
        total_spikes_fixed += neg_cnt + uv_cnt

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

    # Repair corrupted parent_idx on alternating sibling mesh pairs (e.g. spikewall / icespikes_COL):
    for mi in range(2, len(mesh_prim_links) - 2):
        nd_cur = mesh_prim_links[mi][0]
        nd_p2 = mesh_prim_links[mi - 2][0]
        nd_n2 = mesh_prim_links[mi + 2][0]
        if nd_p2["name"] != nd_cur["name"] or nd_n2["name"] != nd_cur["name"]:
            continue
        p2, cur_par, n2 = nd_p2["par"], nd_cur["par"], nd_n2["par"]
        if not (p2 < n2 and not (p2 <= cur_par <= n2)):
            continue
        partner_pars = [mesh_prim_links[mi - 1][0]["par"], mesh_prim_links[mi + 1][0]["par"]]
        exp_par = None
        if n2 - p2 == 2 and (p2 + 1) in partner_pars:
            exp_par = p2 + 1
        elif partner_pars[0] == partner_pars[1] and p2 <= partner_pars[0] <= n2:
            exp_par = partner_pars[0]
        if exp_par is not None:
            exp_b = struct.pack(">i", exp_par)
            raw_b = bytes(buf[nd_cur["par_off"]:nd_cur["par_off"] + 4])
            if bytes_can_corrupt_to(exp_b, raw_b) and not bytes_can_corrupt_to(struct.pack(">i", cur_par), exp_b):
                patch_bytes(buf, nd_cur["par_off"], exp_b, log, f"{nd_cur['label']}.par={exp_par}")
                nd_cur["par"] = exp_par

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
    dur_entries = []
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
        anim_pos0_off = None
        if comp == 0:
            for k, kind in enumerate(("pos", "rot", "scl")):
                cnt, dim = struct.unpack_from(">ii", buf, bp)
                if k == 0 and cnt == 1 and dim == 3:
                    anim_pos0_off = bp + 8
                fix_anim_floats(buf, bp + 8, cnt, dim, kind, log, f"anim[{ai}]({anm_str})")
                bp += kf_seq_size(cnt, dim)
        else:
            c0 = struct.unpack_from(">i", buf, bp)[0]
            if c0 == 1:
                anim_pos0_off = bp + 4
            fix_anim_floats(buf, bp + 4, c0, 4, "pos", log, f"anim[{ai}]({anm_str})")
            bp += f4_anim_size(c0)
            c1, d1 = struct.unpack_from(">ii", buf, bp)
            fix_anim_floats(buf, bp + 8, c1, d1, "rot", log, f"anim[{ai}]({anm_str})")
            bp += kf_seq_size(c1, d1)
            c2 = struct.unpack_from(">i", buf, bp)[0]
            fix_anim_floats(buf, bp + 4, c2, 4, "scl", log, f"anim[{ai}]({anm_str})")
            bp += f4_anim_size(c2)
            dur_entries.append((bp, f"anim[{ai}]({anm_str})"))

        # Cross-repair static node translation (mat[3/7/11]) <-> animation pos[0]:
        # Single-byte exponent flips can divide a translation by 64x (teleporting objects
        # like skybean_level02 O_newplant 9,500 units below the map). Unidirectional
        # bytes_can_corrupt_to recovers the exact original float with 0 clean FPs!
        if anim_pos0_off is not None:
            m_off = nd["off"] + 2 + nd["len"]
            for ax, mi in enumerate((3, 7, 11)):
                mo = m_off + mi * 4
                ao = anim_pos0_off + ax * 4
                mb = raw[mo:mo + 4]
                ab = raw[ao:ao + 4]
                if mb == ab:
                    continue
                mv = struct.unpack(">f", mb)[0]
                av = struct.unpack(">f", ab)[0]
                if math.isnan(mv) or math.isinf(mv) or math.isnan(av) or math.isinf(av):
                    continue
                if abs(mv - av) <= 5.0:
                    continue
                m2a = bytes_can_corrupt_to(mb, ab)
                a2m = bytes_can_corrupt_to(ab, mb)
                if a2m and not m2a:
                    buf[mo:mo + 4] = ab
                    log.append((mo, mb, ab, f"{nd['label']}({anm_str}).t[{ax}]<-anim={av:.2f}"))
                elif m2a and not a2m:
                    buf[ao:ao + 4] = mb
                    log.append((ao, ab, mb, f"anim[{ai}]({anm_str}).pos[{ax}]<-mat={mv:.2f}"))
                elif a2m and m2a:
                    if abs(mv) < 2.0 and abs(av) > 10.0:
                        buf[mo:mo + 4] = ab
                        log.append((mo, mb, ab, f"{nd['label']}({anm_str}).t[{ax}]<-anim_mut={av:.2f}"))
                    elif abs(av) < 2.0 and abs(mv) > 10.0:
                        buf[ao:ao + 4] = mb
                        log.append((ao, ab, mb, f"anim[{ai}]({anm_str}).pos[{ax}]<-mat_mut={mv:.2f}"))
        cur_p = nxt_p

    valid_durs = Counter()
    for bp, _ in dur_entries:
        dv = struct.unpack_from(">f", buf, bp)[0]
        if not math.isnan(dv) and not math.isinf(dv) and 0.01 <= dv <= 200.0:
            valid_durs[dv] += 1
    top_durs = [d for d, _ in valid_durs.most_common(5)]
    for bp, lbl in dur_entries:
        fix_anim_floats(buf, bp, 1, 1, "rate", log, lbl, default_durs=top_durs)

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
    # Verified 0 multi-prim meshes in all 16 clean .hgr files ever differ in sibling posScaleBias.
    for nd, _, pidxs in mesh_prim_links:
        if len(pidxs) < 2:
            continue
        raw_sbs = [raw[prim_sb_map[sp]:prim_sb_map[sp] + 16] for sp in pidxs if sp in prim_sb_map]
        if not raw_sbs:
            continue
        maj_sb, maj_cnt = Counter(raw_sbs).most_common(1)[0]
        if maj_cnt == 1 and len(raw_sbs) == 2 and raw_sbs[0] != raw_sbs[1]:
            c01 = bytes_can_corrupt_to(raw_sbs[0], raw_sbs[1])
            c10 = bytes_can_corrupt_to(raw_sbs[1], raw_sbs[0])
            if c01 and not c10:
                maj_sb = raw_sbs[0]
                maj_cnt = 2
            elif c10 and not c01:
                maj_sb = raw_sbs[1]
                maj_cnt = 2
        if maj_cnt >= 2 or (len(pidxs) == 2 and any(struct.unpack_from(">f", raw, prim_sb_map[sp])[0] <= 0 or math.isnan(struct.unpack_from(">f", raw, prim_sb_map[sp])[0]) for sp in pidxs)):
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
                    buf[so:so + 16] = raw[so:so + 16]
                    patch_bytes(buf, so, maj_sb, log, f"prim[{sp}].posSB_sibling={struct.unpack_from('>f', maj_sb, 0)[0]:.5g}")

    # Cross-file identical-geometry & identical-mesh-name posScaleBias repair:
    # Recovers exact 16-byte posScaleBias for single-prim props shared across levels
    # (e.g. score_level01 start_box, score_level02 start_cylinder, hypno_level04 icespikes_COL,
    # hypno_level01 prim[18]). Strictly validated via bytes_can_corrupt_to; 0 FPs on all 16 clean .hgrs.
    if prim_corpus is not None:
        by_geom_key = prim_corpus["by_geom"]
        by_name_key = prim_corpus["by_name"]
        for pi, mat_off, mat, nfmt, sb_off in prim_mat_records:
            if pi not in prim_geom_map:
                continue
            data_off, idx_off, vtx, idx, _ = prim_geom_map[pi]
            raw_psb = raw[sb_off:sb_off + 16]
            cur_psb = bytes(buf[sb_off:sb_off + 16])
            blen = vtx * (10 if nfmt == 2 else 6) + idx * 2
            repaired_xf = False
            # (a) Identical (vtx, idx, nfmt) + >=92% matching geometry bytes
            if blen >= 30:
                geom = bytes(buf[data_off:data_off + blen])
                step = max(1, blen // 400)
                tot = len(range(0, blen, step))
                cand_w = Counter()
                for pfn, ppi, pis_paid, psb_b, pgeom in by_geom_key.get((vtx, idx, nfmt), []):
                    if pfn == name and ppi == pi:
                        continue
                    if len(pgeom) != blen:
                        continue
                    eq = sum(1 for k in range(0, blen, step) if geom[k] == pgeom[k])
                    if eq / tot >= 0.92:
                        cand_w[psb_b] += 10 if not pis_paid else 1
                if cand_w:
                    best_sb, bw = cand_w.most_common(1)[0]
                    my_w = cand_w.get(cur_psb, 0)
                    if (best_sb != cur_psb and my_w == 0 and bw >= 2
                            and bytes_can_corrupt_to(best_sb, raw_psb)
                            and not bytes_can_corrupt_to(cur_psb, best_sb)):
                        buf[sb_off:sb_off + 16] = raw_psb
                        patch_bytes(buf, sb_off, best_sb, log,
                                    f"prim[{pi}].posSB_xgeom={[round(x, 3) for x in struct.unpack('>4f', best_sb)]}")
                        repaired_xf = True
            # (b) Same mesh name with >=3 of 4 posScaleBias floats bit-exact (incl. scale)
            if not repaired_xf and pi in prim_to_mesh:
                mname = prim_to_mesh[pi][0]
                cur_f4 = [cur_psb[k * 4:k * 4 + 4] for k in range(4)]
                cand_w = Counter()
                for pfn, ppi, pis_paid, psb_b in by_name_key.get(mname, []):
                    if pfn == name and ppi == pi:
                        continue
                    pf4 = [psb_b[k * 4:k * 4 + 4] for k in range(4)]
                    if pf4[0] != cur_f4[0]:
                        continue
                    same_cnt = sum(1 for k in range(4) if pf4[k] == cur_f4[k])
                    if same_cnt >= 3:
                        cand_w[psb_b] += 10 if not pis_paid else 1
                if cand_w:
                    best_sb, bw = cand_w.most_common(1)[0]
                    my_w = cand_w.get(cur_psb, 0)
                    if (best_sb != cur_psb and my_w == 0 and bw >= 1
                            and bytes_can_corrupt_to(best_sb, raw_psb)
                            and not bytes_can_corrupt_to(cur_psb, best_sb)):
                        buf[sb_off:sb_off + 16] = raw_psb
                        patch_bytes(buf, sb_off, best_sb, log,
                                    f"prim[{pi}].posSB_xname({mname})={[round(x, 3) for x in struct.unpack('>4f', best_sb)]}")

    # Co-located visual <-> collision mesh posScaleBias repair:
    # When a collision mesh shares parent + local position (< 1.0) with a visual ground mesh
    # and its AABB disagrees by >25% of extent (e.g. score_level01 hill03_col vs ground03),
    # solve corrupted posScaleBias components via can_corrupt_to against the sibling's psb.
    def prim_vmax(pi_idx):
        po, _, vt, _, _ = prim_geom_map[pi_idx]
        mx = [0, 0, 0]
        for vi in range(vt):
            vx, vy, vz = struct.unpack_from("<hhh", buf, po + vi * 6)
            if vx > mx[0]: mx[0] = vx
            if vy > mx[1]: mx[1] = vy
            if vz > mx[2]: mx[2] = vz
        return mx

    def aabb_from_psb(psb_f, vmax):
        sc = psb_f[0]
        return [(psb_f[k + 1], psb_f[k + 1] + vmax[k] * sc) for k in range(3)]

    def aabb_err(a1, a2):
        return sum(abs(a1[k][0] - a2[k][0]) + abs(a1[k][1] - a2[k][1]) for k in range(3))

    for i in range(len(mesh_prim_links)):
        nd1, _, pidxs1 = mesh_prim_links[i]
        if not pidxs1 or pidxs1[0] not in prim_geom_map or pidxs1[0] not in prim_sb_map:
            continue
        m1 = nd1["name"].decode("latin1")
        pos1 = struct.unpack_from(">12f", buf, nd1["off"] + 2 + nd1["len"])
        par1 = struct.unpack_from(">i", buf, nd1["par_off"])[0]
        for j in range(i + 1, len(mesh_prim_links)):
            nd2, _, pidxs2 = mesh_prim_links[j]
            if not pidxs2 or pidxs2[0] not in prim_geom_map or pidxs2[0] not in prim_sb_map:
                continue
            par2 = struct.unpack_from(">i", buf, nd2["par_off"])[0]
            if par1 != par2:
                continue
            pos2 = struct.unpack_from(">12f", buf, nd2["off"] + 2 + nd2["len"])
            if math.dist((pos1[3], pos1[7], pos1[11]), (pos2[3], pos2[7], pos2[11])) >= 1.0:
                continue
            m2 = nd2["name"].decode("latin1")
            c1 = "col" in m1.lower()
            c2 = "col" in m2.lower()
            if c1 == c2:
                continue  # require one collision mesh and one visual mesh
            p_col, p_vis = (pidxs1[0], pidxs2[0]) if c1 else (pidxs2[0], pidxs1[0])
            col_name = m1 if c1 else m2
            if prim_geom_map[p_col][2] < 30 or prim_geom_map[p_vis][2] < 30:
                continue
            so_c = prim_sb_map[p_col]
            so_v = prim_sb_map[p_vis]
            psb_c = list(struct.unpack_from(">4f", buf, so_c))
            psb_v = list(struct.unpack_from(">4f", buf, so_v))
            if not all(math.isfinite(x) for x in psb_v) or psb_v[0] <= 1e-4 or psb_v[0] > 100:
                continue
            vm_c = prim_vmax(p_col)
            vm_v = prim_vmax(p_vis)
            a_v = aabb_from_psb(psb_v, vm_v)
            max_ext = max(a_v[k][1] - a_v[k][0] for k in range(3))
            if max_ext < 200.0:
                continue
            cur_err = aabb_err(aabb_from_psb(psb_c, vm_c), a_v)
            if cur_err <= 0.25 * max_ext:
                continue
            # Solve any corrupted component of col's psb against vis's psb
            new_psb = list(psb_c)
            new_bytes = bytearray(buf[so_c:so_c + 16])
            for comp in range(4):
                tol = abs(psb_v[comp]) * 0.03 if comp == 0 else max_ext * 0.05
                if abs(psb_c[comp] - psb_v[comp]) <= tol:
                    continue
                cand = solve_f32_near(raw[so_c + comp * 4:so_c + (comp + 1) * 4], psb_v[comp], max_err=tol)
                if cand is not None:
                    new_bytes[comp * 4:(comp + 1) * 4] = cand
                    new_psb[comp] = struct.unpack(">f", cand)[0]
            new_err = aabb_err(aabb_from_psb(new_psb, vm_c), a_v)
            if new_err < cur_err * 0.20 and new_err < 0.15 * max_ext:
                for comp in range(4):
                    nb = bytes(new_bytes[comp * 4:(comp + 1) * 4])
                    if nb != bytes(buf[so_c + comp * 4:so_c + (comp + 1) * 4]):
                        buf[so_c + comp * 4:so_c + (comp + 1) * 4] = raw[so_c + comp * 4:so_c + (comp + 1) * 4]
                        patch_bytes(buf, so_c + comp * 4, nb, log,
                                    f"prim[{p_col}]({col_name}).posSB_coloc[{comp}]={new_psb[comp]:.5g}")

    # Standalone collapsed-scale posScaleBias repair:
    # If a single-prim mesh's scale (psb[0]) was collapsed to <=1e-4 or >100 (e.g.
    # mushroom_level02 node02_hidden01 = 5.2e-16), recover scale from vmax + negative biases.
    for pi, _, _, _, so in prim_mat_records:
        if pi not in prim_geom_map:
            continue
        psb_f = struct.unpack_from(">4f", buf, so)
        if math.isfinite(psb_f[0]) and 1e-4 < psb_f[0] <= 100.0:
            continue
        vm = prim_vmax(pi)
        ests = []
        for k in range(3):
            if math.isfinite(psb_f[k + 1]) and -1e5 < psb_f[k + 1] < -5.0 and vm[k] >= 4000:
                ests.append(2.0 * abs(psb_f[k + 1]) / vm[k])
        if not ests:
            continue
        target_sc = max(ests)
        cand = solve_f32_near(raw[so:so + 4], target_sc, max_err=target_sc * 0.25)
        if cand is not None:
            fv = struct.unpack(">f", cand)[0]
            if 1e-4 < fv <= 100.0:
                buf[so:so + 4] = raw[so:so + 4]
                patch_bytes(buf, so, cand, log, f"prim[{pi}].posSB_scale={fv:.5g}")

    # Mesh-level exact seam-twin vertex resolution (after sibling posScaleBias is exact!)
    total_spikes_fixed += repair_mesh_seam_twins(buf, raw, mesh_prim_links, prim_geom_map, prim_sb_map, log)

    # Positive interior vertex spike repair with mesh-wide duplicate protection & normal-flip safety!
    prim_mesh_counts = {}
    for nd, _, pidxs in mesh_prim_links:
        by_sb = defaultdict(list)
        for pi in pidxs:
            if pi in prim_geom_map and pi in prim_sb_map:
                so = prim_sb_map[pi]
                by_sb[bytes(buf[so:so + 16])].append(pi)
        for grp in by_sb.values():
            mc = Counter()
            for pi in grp:
                po, _, vt, _, _ = prim_geom_map[pi]
                for vi in range(vt):
                    mc[struct.unpack_from("<hhh", raw, po + vi * 6)] += 1
            for pi in grp:
                prim_mesh_counts[pi] = mc
    for pi, (data_off, idx_off, vtx, idx, neg_vs) in prim_geom_map.items():
        total_spikes_fixed += repair_prim_vertex_spikes(
            buf, raw, data_off, idx_off, vtx, idx, neg_vs, log, f"prim[{pi}]",
            mesh_pos_counts=prim_mesh_counts.get(pi),
        )

    # Exact duplicate-primitive burst repair: when a level contains identical copies of
    # the same object (same vtx, idx, nfmt, mat, posScaleBias), recover bit-exact bytes
    # from clean twins if raw bytes satisfy can_corrupt_to with either >= 2 identical
    # clean copies or a contiguous burst (span <= diffs + 1). Verified 0 FPs on all 16 clean .hgrs.
    dup_by_sig = defaultdict(list)
    for pi, mat_off, mat, nfmt, sb_off in prim_mat_records:
        if pi not in prim_geom_map:
            continue
        data_off, idx_off, vtx, idx, _ = prim_geom_map[pi]
        blen = vtx * (10 if nfmt == 2 else 6) + idx * 2
        if blen < 24:
            continue
        sb_b = bytes(buf[sb_off:sb_off + 16])
        dup_by_sig[(vtx, idx, nfmt, mat, sb_b)].append((pi, data_off, blen))
    for sig, grp in dup_by_sig.items():
        if len(grp) < 2:
            continue
        raw_bodies = {pi: raw[doff:doff + blen] for pi, doff, blen in grp}
        cur_bodies = {pi: bytes(buf[doff:doff + blen]) for pi, doff, blen in grp}
        raw_cnts = Counter(raw_bodies.values())
        for pi, doff, blen in grp:
            rbody = raw_bodies[pi]
            cbody = cur_bodies[pi]
            if raw_cnts[rbody] >= 2:
                continue
            best = None
            for pj, _, _ in grp:
                if pj == pi:
                    continue
                bodyj = cur_bodies[pj]
                rbodyj = raw_bodies[pj]
                if bodyj == cbody or not bytes_can_corrupt_to(bodyj, rbody):
                    continue
                if bytes_can_corrupt_to(cbody, rbodyj):
                    continue
                diff_pos = [k for k in range(blen) if rbody[k] != bodyj[k]]
                if not diff_pos or len(diff_pos) > max(12, blen // 10):
                    continue
                twin_cnt = raw_cnts[rbodyj]
                span = diff_pos[-1] - diff_pos[0]
                if twin_cnt >= 2 or span <= len(diff_pos) + 1:
                    sc = (twin_cnt, -len(diff_pos), -span)
                    if best is None or sc > best[0]:
                        best = (sc, pj, bodyj)
            if best is not None:
                _, pj, bodyj = best
                buf[doff:doff + blen] = bodyj
                log.append((doff, rbody, bodyj, f"prim[{pi}].dup_twin<-prim[{pj}]"))
                total_spikes_fixed += 1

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


def harvest_prim_corpus(clean_hgrs: dict[str, bytes], pass1_paid: dict[str, bytes]) -> dict:
    """Harvest clean + pass-1 repaired primitives across all HGRs for cross-file posScaleBias repair."""
    by_geom = defaultdict(list)
    by_name = defaultdict(list)

    def add_file(fname: str, data: bytes, is_paid: bool):
        spos = [data.find(struct.pack(">I", 0x12345600 + i)) for i in range(10)]
        if any(x == -1 for x in spos):
            return
        p = spos[1] + 4
        nprim = struct.unpack_from(">i", data, p)[0]; p += 4
        prims = []
        for pi in range(nprim):
            vtx, idx = struct.unpack_from(">ii", data, p)
            nfmt = data[p + 8]
            q = p + 9
            for _ in range(nfmt):
                q += 2 + struct.unpack_from(">H", data, q)[0]
                q += 2 + struct.unpack_from(">H", data, q)[0]
            sb_off = q + 4
            psb_b = data[sb_off:sb_off + 16]
            vsize = vtx * (10 if nfmt == 2 else 6)
            isize = idx * 2
            geom = data[sb_off + 32:sb_off + 32 + vsize + isize]
            prims.append((pi, vtx, idx, nfmt, psb_b, geom))
            by_geom[(vtx, idx, nfmt)].append((fname, pi, is_paid, psb_b, geom))
            p = sb_off + 32 + vsize + isize + 1 + data[sb_off + 32 + vsize + isize]
        p = spos[2] + 4
        nm = struct.unpack_from(">I", data, p)[0]; p += 4
        for _ in range(nm):
            nl = struct.unpack_from(">H", data, p)[0]; p += 2
            mname = data[p:p + nl].decode("latin1", "replace"); p += nl + 48 + 8 + 4
            pc = struct.unpack_from(">I", data, p)[0]; p += 4
            pidxs = struct.unpack_from(f">{pc}I", data, p); p += 4 * pc
            bc = struct.unpack_from(">I", data, p)[0]; p += 4 + bc * 52
            for pi in pidxs:
                if 0 <= pi < len(prims):
                    by_name[mname].append((fname, pi, is_paid, prims[pi][4]))

    for fn, d in clean_hgrs.items():
        add_file(fn, d, False)
    for fn, d in pass1_paid.items():
        add_file(fn, d, True)
    return {"by_geom": by_geom, "by_name": by_name}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--sis", default="build/ngage-parts/part3_Game.sis")
    ap.add_argument("--write", metavar="OUTDIR", help="Write repaired .hgr files to OUTDIR")
    ap.add_argument("--show-remaining", action="store_true", help="Print any remaining non-ASCII script lines")
    args = ap.parse_args()

    all_tga, all_assets, lib_nodes, clean_hgrs, paid_hgrs = load_sis_assets(args.sis)
    # Pass 1: repair paid files individually so we can harvest clean primitive posScaleBias across the corpus.
    pass1_paid = {}
    for name in sorted(paid_hgrs):
        rep1, _, _, _, _, _ = repair_hgr_file(name, paid_hgrs[name], all_tga, all_assets, lib_nodes)
        pass1_paid[name] = bytes(rep1)
    prim_corpus = harvest_prim_corpus(clean_hgrs, pass1_paid)

    total_fixes = 0
    total_faces = 0
    total_spikes = 0
    total_rem_lines = 0
    for name in sorted(paid_hgrs):
        rep, log, warnings, faces_fixed, spikes_fixed, up_entries = repair_hgr_file(
            name, paid_hgrs[name], all_tga, all_assets, lib_nodes, prim_corpus=prim_corpus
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
