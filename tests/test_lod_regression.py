#!/usr/bin/env python3
"""
Independent GLB LOD & Scene-Scope Regression Test (Bob-C-Agent Section 2).

Runs the REAL `bobc` CLI binary on:
  1. A fixed multi-part small-body + thin-parts + 4-wheel fixture (independent of examples)
  2. The extracted Stylized Farm Tractor from examples/farm_game_pack.pipe
  3. A second complex scene (examples/modern_villa.pipe)

Independently parses each binary `.glb` from raw bytes (ignoring CLI JSON output!):
  - Reads active scene (`scenes[scene].nodes`), traverses node tree & transforms
  - Reads every primitive's POSITION buffer & INDICES buffer directly from BIN chunk
  - Computes actual world-space bounding boxes and connected triangle components per node
  - Fails if ANY part disappears, has 0 triangles, collapses flat along any non-zero axis,
    or loses connected components (e.g., 4 wheels -> 2 wheels).
"""
from __future__ import annotations

import json
import math
import struct
import subprocess
import sys
import tempfile
from collections import deque
from pathlib import Path

ROOT = Path("/home/antigravity/bob-c")
BOBC = Path(sys.argv[1]) if len(sys.argv) > 1 else (ROOT / "build/release/bobc")

FIXED_FIXTURE = """\
# Fixed multi-part regression fixture: small body + thin roof + 4 thin posts + thin exhaust + 4 wheels
body = join([
    box(1.2, 1.4, 0.85, at=(0, 0, 0.95)),
    box(1.1, 0.95, 0.72, at=(0, -0.55, 1.55)),
]) | mat("pine", color=(0.14, 0.44, 0.18), rough=0.45)
roof = box(1.30, 1.05, 0.10, at=(0, -0.55, 2.52)) | mat("ceramic", color=(0.88, 0.88, 0.85))
posts = join([
    box(0.06, 0.06, 0.85, at=(-0.54, -0.98, 2.08)),
    box(0.06, 0.06, 0.85, at=( 0.54, -0.98, 2.08)),
    box(0.06, 0.06, 0.85, at=(-0.54, -0.12, 2.08)),
    box(0.06, 0.06, 0.85, at=( 0.54, -0.12, 2.08)),
]) | mat("steel", color=(0.15, 0.16, 0.18))
exhaust = cyl(0.055, 0.95, segs=12, at=(0.45, 0.65, 1.72)) | mat("steel", color=(0.12, 0.13, 0.15))
wheels = join([
    cyl(0.68, 0.36, segs=24, axis="x", at=(-0.78, -0.60, 0.68)),
    cyl(0.68, 0.36, segs=24, axis="x", at=( 0.78, -0.60, 0.68)),
    cyl(0.42, 0.24, segs=18, axis="x", at=(-0.68,  0.90, 0.42)),
    cyl(0.42, 0.24, segs=18, axis="x", at=( 0.68,  0.90, 0.42)),
]) | mat("rubber", color=(0.10, 0.10, 0.11))
"""


def mat4_ident():
    return [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]


def mat4_mul(a, b):
    # Column-major glTF 4x4 multiply: a * b
    out = [0.0] * 16
    for c in range(4):
        for r in range(4):
            out[c * 4 + r] = sum(a[k * 4 + r] * b[c * 4 + k] for k in range(4))
    return out


def node_local_mat4(nd: dict):
    if "matrix" in nd:
        return list(nd["matrix"])
    t = nd.get("translation", [0.0, 0.0, 0.0])
    q = nd.get("rotation", [0.0, 0.0, 0.0, 1.0])
    s = nd.get("scale", [1.0, 1.0, 1.0])
    x, y, z, w = q
    xx, yy, zz = x * x, y * y, z * z
    xy, xz, yz = x * y, x * z, y * z
    wx, wy, wz = w * x, w * y, w * z
    return [
        (1 - 2 * (yy + zz)) * s[0], (2 * (xy + wz)) * s[0], (2 * (xz - wy)) * s[0], 0.0,
        (2 * (xy - wz)) * s[1], (1 - 2 * (xx + zz)) * s[1], (2 * (yz + wx)) * s[1], 0.0,
        (2 * (xz + wy)) * s[2], (2 * (yz - wx)) * s[2], (1 - 2 * (xx + yy)) * s[2], 0.0,
        t[0], t[1], t[2], 1.0,
    ]


def xform_pt(m, p):
    x, y, z = p
    return (
        m[0] * x + m[4] * y + m[8] * z + m[12],
        m[1] * x + m[5] * y + m[9] * z + m[13],
        m[2] * x + m[6] * y + m[10] * z + m[14],
    )


def count_components(verts: list[tuple[float, float, float]], tris: list[tuple[int, int, int]]) -> int:
    if not tris:
        return 0
    # Weld spatially identical vertices (glTF splits normals at hard creases!)
    vmap = {}
    uv_ids = []
    for x, y, z in verts:
        key = (round(x * 1e4), round(y * 1e4), round(z * 1e4))
        if key not in vmap:
            vmap[key] = len(vmap)
        uv_ids.append(vmap[key])
    n = len(vmap)
    adj = [[] for _ in range(n)]
    used = [False] * n
    for a, b, c in tris:
        ua, ub, uc = uv_ids[a], uv_ids[b], uv_ids[c]
        if ua == ub or ub == uc or ua == uc:
            continue
        used[ua] = used[ub] = used[uc] = True
        adj[ua].extend((ub, uc))
        adj[ub].extend((ua, uc))
        adj[uc].extend((ua, ub))
    seen = [False] * n
    comps = 0
    for i in range(n):
        if not used[i] or seen[i]:
            continue
        comps += 1
        dq = deque([i])
        seen[i] = True
        while dq:
            cur = dq.popleft()
            for nb in adj[cur]:
                if not seen[nb]:
                    seen[nb] = True
                    dq.append(nb)
    return comps


def parse_glb_independent(path: Path) -> list[dict]:
    data = path.read_bytes()
    assert len(data) >= 28, f"{path}: truncated GLB"
    magic, ver, total_len = struct.unpack_from("<4sII", data, 0)
    assert magic == b"glTF" and ver == 2 and total_len <= len(data), f"{path}: invalid GLB header"
    jlen, jtype = struct.unpack_from("<II", data, 12)
    assert jtype == 0x4E4F534A, f"{path}: missing JSON chunk"
    gltf = json.loads(data[20:20 + jlen].decode("utf-8"))
    bin_off = 20 + jlen
    blen, btype = struct.unpack_from("<II", data, bin_off)
    assert btype == 0x004E4942, f"{path}: missing BIN chunk"
    bin_buf = data[bin_off + 8:bin_off + 8 + blen]

    bvs = gltf.get("bufferViews", [])
    accs = gltf.get("accessors", [])
    meshes = gltf.get("meshes", [])
    nodes = gltf.get("nodes", [])
    scenes = gltf.get("scenes", [])
    sc_idx = gltf.get("scene", 0)
    assert sc_idx < len(scenes), f"{path}: invalid scene index"

    def read_pos(acc_i: int):
        a = accs[acc_i]
        bv = bvs[a["bufferView"]]
        off = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
        cnt = a["count"]
        return [struct.unpack_from("<fff", bin_buf, off + i * 12) for i in range(cnt)]

    def read_idx(acc_i: int):
        a = accs[acc_i]
        bv = bvs[a["bufferView"]]
        off = bv.get("byteOffset", 0) + a.get("byteOffset", 0)
        cnt = a["count"]
        ct = a["componentType"]
        fmt, stride = ("<H", 2) if ct == 5123 else ("<I", 4)
        vals = [struct.unpack_from(fmt, bin_buf, off + i * stride)[0] for i in range(cnt)]
        return [(vals[i], vals[i + 1], vals[i + 2]) for i in range(0, cnt - 2, 3)]

    results = []

    def visit(ni: int, parent_m):
        nd = nodes[ni]
        wm = mat4_mul(parent_m, node_local_mat4(nd))
        if "mesh" in nd:
            m = meshes[nd["mesh"]]
            all_verts = []
            all_tris = []
            for pr in m.get("primitives", []):
                pos = read_pos(pr["attributes"]["POSITION"])
                tris = read_idx(pr["indices"]) if "indices" in pr else [(i, i + 1, i + 2) for i in range(0, len(pos) - 2, 3)]
                base = len(all_verts)
                wpos = [xform_pt(wm, p) for p in pos]
                all_verts.extend(wpos)
                for a, b, c in tris:
                    assert 0 <= a < len(pos) and 0 <= b < len(pos) and 0 <= c < len(pos), f"{path}: OOB index"
                    all_tris.append((base + a, base + b, base + c))
            if all_verts:
                xs = [p[0] for p in all_verts]
                ys = [p[1] for p in all_verts]
                zs = [p[2] for p in all_verts]
                bbox = ([min(xs), min(ys), min(zs)], [max(xs), max(ys), max(zs)])
                ext = [bbox[1][k] - bbox[0][k] for k in range(3)]
            else:
                bbox = ([0, 0, 0], [0, 0, 0])
                ext = [0, 0, 0]
            results.append({
                "name": nd.get("name", f"node_{ni}"),
                "verts": len(all_verts),
                "tris": len(all_tris),
                "comps": count_components(all_verts, all_tris),
                "bbox": bbox,
                "ext": ext,
            })
        for ch in nd.get("children", []):
            visit(ch, wm)

    for rn in scenes[sc_idx].get("nodes", []):
        visit(rn, mat4_ident())
    return results


def verify_lod_chain(label: str, pipe_path: Path, expected_parts: int, min_comps_by_name: dict[str, int]):
    with tempfile.TemporaryDirectory(prefix=f"lod_{label}_") as td:
        td_p = Path(td)
        base_glb = td_p / f"{label}.glb"
        subprocess.run(
            [str(BOBC), "eval", str(pipe_path), "--scene", "--json", "-o", str(base_glb), "--lod", "0.5,0.25"],
            check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
        )
        lod0 = parse_glb_independent(base_glb)
        lod1 = parse_glb_independent(td_p / f"{label}_LOD1.glb")
        lod2 = parse_glb_independent(td_p / f"{label}_LOD2.glb")

        errors = []
        if len(lod0) != expected_parts:
            errors.append(f"[{label}] LOD0 expected {expected_parts} parts, got {len(lod0)}")
        lod0_map = {p["name"]: p for p in lod0}
        for lname, lod in [("LOD1", lod1), ("LOD2", lod2)]:
            lmap = {p["name"]: p for p in lod}
            if len(lod) != len(lod0):
                missing = sorted(set(lod0_map) - set(lmap))
                errors.append(f"[{label}] {lname} lost parts: got {len(lod)}/{len(lod0)} (missing: {missing})")
            for name, p0 in lod0_map.items():
                if name not in lmap:
                    continue
                pl = lmap[name]
                if pl["tris"] < 4 or pl["verts"] < 4:
                    errors.append(f"[{label}] {lname} part '{name}' collapsed to {pl['tris']} tris / {pl['verts']} verts")
                for ax, axn in enumerate("XYZ"):
                    if p0["ext"][ax] > 0.02 and pl["ext"][ax] < p0["ext"][ax] * 0.55:
                        errors.append(
                            f"[{label}] {lname} part '{name}' flattened on {axn}: "
                            f"{p0['ext'][ax]:.3f} -> {pl['ext'][ax]:.3f}"
                        )
                if name in min_comps_by_name and pl["comps"] < min_comps_by_name[name]:
                    errors.append(
                        f"[{label}] {lname} part '{name}' lost components: "
                        f"expected >= {min_comps_by_name[name]}, got {pl['comps']}"
                    )
        print(
            f"  [{label:16s}] LOD0={len(lod0)}p/{sum(p['tris'] for p in lod0)}t | "
            f"LOD1={len(lod1)}p/{sum(p['tris'] for p in lod1)}t | "
            f"LOD2={len(lod2)}p/{sum(p['tris'] for p in lod2)}t"
        )
        return errors


def main() -> int:
    all_errors = []
    with tempfile.TemporaryDirectory(prefix="bobc_lod_reg_") as td:
        td_p = Path(td)
        # 1. Fixed small-body + thin-parts fixture
        fix_p = td_p / "fixed_fixture.pipe"
        fix_p.write_text(FIXED_FIXTURE)
        all_errors.extend(verify_lod_chain("fixed_fixture", fix_p, 5, {"wheels": 4, "posts": 4}))

        # 2. Extracted tractor from examples/farm_game_pack.pipe
        farm_lines = (ROOT / "examples/farm_game_pack.pipe").read_text().splitlines()
        tr_lines = []
        in_tr = False
        for ln in farm_lines:
            if ln.startswith("# ---- 5. Stylized Farm Tractor"):
                in_tr = True
            elif ln.startswith("# ---- 6."):
                in_tr = False
            if in_tr:
                tr_lines.append(ln)
        tr_p = td_p / "tractor.pipe"
        tr_p.write_text("\n".join(tr_lines) + "\n")
        all_errors.extend(verify_lod_chain("farm_tractor", tr_p, 7, {"tractor_tires": 4, "tractor_hubs": 4, "tractor_cab_posts": 4}))

        # 3. Single-part default (no --scene) must preserve backwards compatibility
        last_glb = td_p / "last.glb"
        subprocess.run([str(BOBC), "eval", str(tr_p), "-o", str(last_glb)], check=True, stdout=subprocess.DEVNULL)
        last_nodes = parse_glb_independent(last_glb)
        if len(last_nodes) != 1 or last_nodes[0]["name"] != "tractor_headlights":
            all_errors.append(f"[scope_compat] expected 1 node tractor_headlights without --scene, got {last_nodes}")

        # 4. Second real-world model: modern_villa.pipe
        villa_p = ROOT / "examples/modern_villa.pipe"
        all_errors.extend(verify_lod_chain("modern_villa", villa_p, 28, {}))

    if all_errors:
        print("FAILED LOD/GLB REGRESSION CHECKS:")
        for e in all_errors:
            print("  FAIL:", e)
        return 1
    print("ALL INDEPENDENT GLB LOD & SCOPE REGRESSION CHECKS PASSED!")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
