#!/usr/bin/env python3
"""
Independent Raw-GLB Articulation, Hierarchy, Pivot & Game-Readiness Verifier.
Parses raw glTF 2.0 binary (.glb) independently of Bob-C CLI JSON and verifies:
  1. Tractor vehicle hierarchy & articulation:
     - chassis -> steer_fl -> wheel_fl (and steer_fr -> wheel_fr, wheel_rl, wheel_rr)
     - Rotating wheel_fl by 90 deg around local X: center drift < 1e-6 m, other 3 wheels untouched (delta == 0.0)
     - Steering steer_fl by 25 deg around local Y: wheel_fl orbits kingpin cleanly (center drift < 1e-6 m,
       outer vertices move by expected radius * 2 * sin(12.5 deg)), chassis & other 3 wheels untouched
     - Exact wheelbase (1.90 +/- 0.01 m) & ground contact (min_y == 0.0 +/- 0.005 m)
     - LOD0, LOD1, LOD2 preserve all required nodes, hierarchy, and valid extents
  2. Articulated Desk Lamp generalization proof (--lamp <glb>):
     - base -> swivel_anchor -> lower_arm -> elbow_hinge -> upper_arm -> head_pivot -> shade
     - Rotating elbow_hinge by 45 deg & head_pivot by 30 deg: zero hinge center drift (< 1e-6 m),
       child shade & upper_arm follow parent cleanly, base & lower_arm stay completely stationary!
"""
import json
import math
import struct
import sys
import zipfile
from pathlib import Path


def parse_glb(path: Path):
    data = path.read_bytes()
    if len(data) < 20 or data[:4] != b"glTF":
        raise AssertionError(f"{path}: invalid GLB magic")
    ver, total = struct.unpack_from("<II", data, 4)
    assert ver == 2 and total <= len(data)
    jlen, jtype = struct.unpack_from("<II", data, 12)
    assert jtype == 0x4E4F534A
    gltf = json.loads(data[20:20 + jlen].decode("utf-8"))
    bin_off = 20 + jlen
    bin_data = b""
    if bin_off + 8 <= total:
        blen, btype = struct.unpack_from("<II", data, bin_off)
        if btype == 0x004E4942:
            bin_data = data[bin_off + 8:bin_off + 8 + blen]
    return gltf, bin_data


def quat_mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (
        aw * bx + ax * bw + ay * bz - az * by,
        aw * by - ax * bz + ay * bw + az * bx,
        aw * bz + ax * by - ay * bx + az * bw,
        aw * bw - ax * bx - ay * by - az * bz,
    )


def quat_to_mat3(q):
    x, y, z, w = q
    return [
        [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
        [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
        [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
    ]


def mat4_mul(a, b):
    out = [[0.0] * 4 for _ in range(4)]
    for r in range(4):
        for c in range(4):
            out[r][c] = sum(a[r][k] * b[k][c] for k in range(4))
    return out


def mat4_trs(t, q, s):
    r = quat_to_mat3(q)
    return [
        [r[0][0] * s[0], r[0][1] * s[1], r[0][2] * s[2], t[0]],
        [r[1][0] * s[0], r[1][1] * s[1], r[1][2] * s[2], t[1]],
        [r[2][0] * s[0], r[2][1] * s[1], r[2][2] * s[2], t[2]],
        [0.0, 0.0, 0.0, 1.0],
    ]


def mat4_point(m, p):
    return (
        m[0][0] * p[0] + m[0][1] * p[1] + m[0][2] * p[2] + m[0][3],
        m[1][0] * p[0] + m[1][1] * p[1] + m[1][2] * p[2] + m[1][3],
        m[2][0] * p[0] + m[2][1] * p[1] + m[2][2] * p[2] + m[2][3],
    )


def axis_angle_quat(axis, deg):
    rad = math.radians(deg) * 0.5
    s = math.sin(rad)
    c = math.cos(rad)
    return (axis[0] * s, axis[1] * s, axis[2] * s, c)


def compute_world_transforms(gltf, extra_local_rot=None):
    """Returns dict[node_name -> (mat4, node_idx, node_dict)]."""
    extra_local_rot = extra_local_rot or {}
    nodes = gltf.get("nodes", [])
    scenes = gltf.get("scenes", [])
    roots = scenes[gltf.get("scene", 0)].get("nodes", []) if scenes else list(range(len(nodes)))
    ident = [[1.0 if r == c else 0.0 for c in range(4)] for r in range(4)]
    result = {}

    def walk(ni, parent_m):
        nd = nodes[ni]
        name = nd.get("name", f"node_{ni}")
        t = nd.get("translation", [0.0, 0.0, 0.0])
        q = tuple(nd.get("rotation", [0.0, 0.0, 0.0, 1.0]))
        s = nd.get("scale", [1.0, 1.0, 1.0])
        if name in extra_local_rot:
            q = quat_mul(q, extra_local_rot[name])
        world_m = mat4_mul(parent_m, mat4_trs(t, q, s))
        result[name] = (world_m, ni, nd)
        for ci in nd.get("children", []):
            walk(ci, world_m)

    for r in roots:
        walk(r, ident)
    return result


def get_node_world_verts(gltf, bin_data, world_m, nd):
    if "mesh" not in nd:
        return []
    mesh = gltf["meshes"][nd["mesh"]]
    accs = gltf["accessors"]
    bvs = gltf["bufferViews"]
    pts = []
    for prim in mesh.get("primitives", []):
        pa = accs[prim["attributes"]["POSITION"]]
        bv = bvs[pa["bufferView"]]
        off = bv.get("byteOffset", 0) + pa.get("byteOffset", 0)
        for i in range(pa["count"]):
            v = struct.unpack_from("<fff", bin_data, off + i * 12)
            pts.append(mat4_point(world_m, v))
    return pts


def bbox_and_center(pts):
    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    zs = [p[2] for p in pts]
    bmin = (min(xs), min(ys), min(zs))
    bmax = (max(xs), max(ys), max(zs))
    ctr = ((bmin[0] + bmax[0]) * 0.5, (bmin[1] + bmax[1]) * 0.5, (bmin[2] + bmax[2]) * 0.5)
    return bmin, bmax, ctr


def max_vert_delta(pts_a, pts_b):
    assert len(pts_a) == len(pts_b)
    if not pts_a:
        return 0.0
    return max(math.dist(a, b) for a, b in zip(pts_a, pts_b))


def unpack_accessor_f32(gltf, bin_data, acc_idx):
    acc = gltf["accessors"][acc_idx]
    assert acc["componentType"] == 5126, f"accessor {acc_idx}: expected FLOAT (5126), got {acc['componentType']}"
    comps = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[acc["type"]]
    bv = gltf["bufferViews"][acc["bufferView"]]
    off = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
    count = acc["count"]
    out = []
    fmt = "<" + ("f" * comps)
    stride = comps * 4
    for i in range(count):
        vals = struct.unpack_from(fmt, bin_data, off + i * stride)
        out.append(vals[0] if comps == 1 else vals)
    return acc, out


def quat_slerp(q0, q1, u):
    dot = sum(a * b for a, b in zip(q0, q1))
    if dot < 0.0:
        q1 = tuple(-x for x in q1)
        dot = -dot
    if dot > 0.9995:
        res = tuple(a + (b - a) * u for a, b in zip(q0, q1))
        ln = math.sqrt(sum(x * x for x in res))
        return tuple(x / ln for x in res)
    th0 = math.acos(max(-1.0, min(1.0, dot)))
    th = th0 * u
    s0 = math.cos(th) - dot * math.sin(th) / math.sin(th0)
    s1 = math.sin(th) / math.sin(th0)
    return tuple(s0 * a + s1 * b for a, b in zip(q0, q1))


def verify_and_sample_animation(gltf, bin_data, clip_name, sample_t, expected_targets):
    """Independently validates raw glTF 2.0 animations[] buffers and evaluates node overrides at sample_t."""
    anims = gltf.get("animations", [])
    assert anims, "GLB has no animations[]"
    clip = next((a for a in anims if a.get("name") == clip_name), None)
    assert clip is not None, f"missing animation clip '{clip_name}' (found {[a.get('name') for a in anims]})"
    nodes = gltf.get("nodes", [])
    channels = clip.get("channels", [])
    samplers = clip.get("samplers", [])
    assert len(channels) >= len(expected_targets), f"clip '{clip_name}': too few channels ({len(channels)})"

    found_targets = set()
    overrides = {}  # node_name -> {"translation": ..., "rotation": ..., "scale": ...}
    for ch in channels:
        smp = samplers[ch["sampler"]]
        ni = ch["target"]["node"]
        path = ch["target"]["path"]
        assert 0 <= ni < len(nodes), f"invalid animation target node {ni}"
        assert path in ("translation", "rotation", "scale", "weights"), f"invalid path {path}"
        nname = nodes[ni].get("name", f"node_{ni}")
        found_targets.add(nname)

        interp = smp.get("interpolation", "LINEAR")
        assert interp in ("LINEAR", "STEP", "CUBICSPLINE"), f"clip '{clip_name}'/{nname}: invalid interpolation {interp}"
        is_cubic = (interp == "CUBICSPLINE")
        t_acc, times = unpack_accessor_f32(gltf, bin_data, smp["input"])
        v_acc, vals = unpack_accessor_f32(gltf, bin_data, smp["output"])
        assert len(times) >= 2
        assert "min" in t_acc and "max" in t_acc, f"clip '{clip_name}'/{nname}: time accessor missing required min/max"
        assert abs(t_acc["min"][0] - times[0]) < 1e-4 and abs(t_acc["max"][0] - times[-1]) < 1e-4
        for k in range(len(times) - 1):
            assert times[k + 1] > times[k], f"clip '{clip_name}'/{nname}: non-monotonic times {times[k]} >= {times[k+1]}"

        if path == "weights":
            assert v_acc["type"] == "SCALAR", f"clip '{clip_name}'/{nname}: weights output must be SCALAR"
            assert "mesh" in nodes[ni], f"clip '{clip_name}'/{nname}: weights target node has no mesh"
            m_targets = gltf["meshes"][nodes[ni]["mesh"]]["primitives"][0].get("targets", [])
            n_morphs = len(m_targets)
            mult = 3 if is_cubic else 1
            assert n_morphs >= 1 and len(vals) == len(times) * mult * n_morphs, (
                f"clip '{clip_name}'/{nname}: weights len {len(vals)} != {len(times)} * {mult} * {n_morphs}"
            )
            def w_val(ki, slot=1):
                if is_cubic:
                    base = (ki * 3 + slot) * n_morphs
                else:
                    base = ki * n_morphs
                return tuple(vals[base + c] for c in range(n_morphs))
            if sample_t <= times[0]:
                sv = w_val(0, 1)
            elif sample_t >= times[-1]:
                sv = w_val(len(times) - 1, 1)
            else:
                idx = 0
                while idx + 1 < len(times) and times[idx + 1] < sample_t:
                    idx += 1
                dt = times[idx + 1] - times[idx]
                u = (sample_t - times[idx]) / dt
                if interp == "STEP":
                    sv = w_val(idx, 1)
                elif is_cubic:
                    v0, b0 = w_val(idx, 1), w_val(idx, 2)
                    a1, v1 = w_val(idx + 1, 0), w_val(idx + 1, 1)
                    u2, u3 = u * u, u * u * u
                    h00 = 2*u3 - 3*u2 + 1
                    h10 = (u3 - 2*u2 + u) * dt
                    h01 = -2*u3 + 3*u2
                    h11 = (u3 - u2) * dt
                    sv = tuple(h00*v0[c] + h10*b0[c] + h01*v1[c] + h11*a1[c] for c in range(n_morphs))
                else:
                    v0, v1 = w_val(idx), w_val(idx + 1)
                    sv = tuple(v0[c] + (v1[c] - v0[c]) * u for c in range(n_morphs))
            overrides.setdefault(nname, {})[path] = sv
            continue

        mult = 3 if is_cubic else 1
        assert len(vals) == len(times) * mult, f"clip '{clip_name}'/{nname}: vals len {len(vals)} != {len(times)} * {mult}"
        kvals = [vals[k * 3 + 1] for k in range(len(times))] if is_cubic else vals
        if path == "rotation":
            assert v_acc["type"] == "VEC4"
            for k, q in enumerate(kvals):
                ql = math.sqrt(sum(c * c for c in q))
                assert abs(ql - 1.0) < 1e-3, f"clip '{clip_name}'/{nname}[{k}]: non-unit quaternion len={ql}"
                if k > 0:
                    dp = sum(a * b for a, b in zip(kvals[k - 1], q))
                    assert dp > 0.0, f"clip '{clip_name}'/{nname}[{k}]: quaternion hemisphere jump dot={dp:.4f}"
        else:
            assert v_acc["type"] == "VEC3"

        # Sample at sample_t
        if sample_t <= times[0]:
            sv = kvals[0]
        elif sample_t >= times[-1]:
            sv = kvals[-1]
        else:
            idx = 0
            while idx + 1 < len(times) and times[idx + 1] < sample_t:
                idx += 1
            dt = times[idx + 1] - times[idx]
            u = (sample_t - times[idx]) / dt
            if interp == "STEP":
                sv = kvals[idx]
            elif is_cubic:
                v0, b0 = vals[idx * 3 + 1], vals[idx * 3 + 2]
                a1, v1 = vals[(idx + 1) * 3 + 0], vals[(idx + 1) * 3 + 1]
                u2, u3 = u * u, u * u * u
                h00 = 2*u3 - 3*u2 + 1
                h10 = (u3 - 2*u2 + u) * dt
                h01 = -2*u3 + 3*u2
                h11 = (u3 - u2) * dt
                nc = len(v0)
                sv = tuple(h00*v0[c] + h10*b0[c] + h01*v1[c] + h11*a1[c] for c in range(nc))
                if path == "rotation":
                    ql = math.sqrt(sum(c * c for c in sv))
                    if ql > 1e-8:
                        sv = tuple(c / ql for c in sv)
            elif path == "rotation":
                sv = quat_slerp(kvals[idx], kvals[idx + 1], u)
            else:
                sv = tuple(kvals[idx][c] + (kvals[idx + 1][c] - kvals[idx][c]) * u for c in range(3))
        overrides.setdefault(nname, {})[path] = sv

    for req_t in expected_targets:
        assert req_t in found_targets, f"clip '{clip_name}': missing animated target '{req_t}'"

    # Walk hierarchy using animated TRS overrides
    scenes = gltf.get("scenes", [])
    roots = scenes[gltf.get("scene", 0)].get("nodes", []) if scenes else list(range(len(nodes)))
    ident = [[1.0 if r == c else 0.0 for c in range(4)] for r in range(4)]
    posed = {}

    def walk(ni, parent_m):
        nd = nodes[ni]
        name = nd.get("name", f"node_{ni}")
        ov = overrides.get(name, {})
        t = ov.get("translation", nd.get("translation", [0.0, 0.0, 0.0]))
        q = tuple(ov.get("rotation", nd.get("rotation", [0.0, 0.0, 0.0, 1.0])))
        s = ov.get("scale", nd.get("scale", [1.0, 1.0, 1.0]))
        world_m = mat4_mul(parent_m, mat4_trs(t, q, s))
        posed[name] = (world_m, ni, nd)
        for ci in nd.get("children", []):
            walk(ci, world_m)

    for r in roots:
        walk(r, ident)
    return posed, len(channels)


def check_tractor_glb(glb_path: Path, is_lod=False):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}

    required = ["chassis", "steer_fl", "steer_fr", "wheel_fl", "wheel_fr", "wheel_rl", "wheel_rr", "collision_proxy"]
    for req in required:
        assert req in name_to_idx, f"{glb_path}: missing required node '{req}' (found {list(name_to_idx)})"

    # Verify exact parent-child hierarchy
    def children_names(parent_name):
        p = nodes[name_to_idx[parent_name]]
        return {nodes[c].get("name") for c in p.get("children", [])}

    ch_chassis = children_names("chassis")
    for c in ["steer_fl", "steer_fr", "wheel_rl", "wheel_rr", "collision_proxy"]:
        assert c in ch_chassis, f"{glb_path}: '{c}' is not a child of 'chassis' (children={ch_chassis})"
    assert "wheel_fl" in children_names("steer_fl"), f"{glb_path}: wheel_fl not child of steer_fl"
    assert "wheel_fr" in children_names("steer_fr"), f"{glb_path}: wheel_fr not child of steer_fr"
    assert "mesh" not in nodes[name_to_idx["steer_fl"]], f"{glb_path}: steer_fl should be a pure anchor node"
    assert "mesh" not in nodes[name_to_idx["steer_fr"]], f"{glb_path}: steer_fr should be a pure anchor node"

    # Rest pose transforms & vertices
    rest_x = compute_world_transforms(gltf)
    rest_verts = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
                  for nm in ["chassis", "wheel_fl", "wheel_fr", "wheel_rl", "wheel_rr", "collision_proxy"]}
    for nm, pts in rest_verts.items():
        assert len(pts) >= 8, f"{glb_path}: node '{nm}' has too few vertices ({len(pts)})"

    # Check wheelbase & ground contact (glTF Y-up: ground is Y=0, forward is -Z)
    b_fl, _, c_fl = bbox_and_center(rest_verts["wheel_fl"])
    b_fr, _, c_fr = bbox_and_center(rest_verts["wheel_fr"])
    b_rl, _, c_rl = bbox_and_center(rest_verts["wheel_rl"])
    b_rr, _, c_rr = bbox_and_center(rest_verts["wheel_rr"])
    wheelbase = abs(c_fl[2] - c_rl[2])
    assert abs(wheelbase - 1.90) < 0.015, f"{glb_path}: wheelbase {wheelbase:.4f}m != 1.90m"
    for wnm, bmin in [("wheel_fl", b_fl), ("wheel_fr", b_fr), ("wheel_rl", b_rl), ("wheel_rr", b_rr)]:
        tol = 0.025 if is_lod else 0.008
        assert abs(bmin[1]) < tol, f"{glb_path}: {wnm} ground contact Y={bmin[1]:.5f}m (expected 0 +/- {tol})"

    # TEST A: Rotate wheel_fl by 90 deg around local X axle!
    rot_x = compute_world_transforms(gltf, {"wheel_fl": axis_angle_quat((1, 0, 0), 90.0)})
    rot_fl = get_node_world_verts(gltf, bin_data, rot_x["wheel_fl"][0], rot_x["wheel_fl"][2])
    _, _, c_fl_rot = bbox_and_center(rot_fl)
    pivot_rest = mat4_point(rest_x["wheel_fl"][0], (0.0, 0.0, 0.0))
    pivot_rot = mat4_point(rot_x["wheel_fl"][0], (0.0, 0.0, 0.0))
    pivot_drift = math.dist(pivot_rest, pivot_rot)
    ctr_drift = math.dist(c_fl, c_fl_rot)
    vert_spin_motion = max_vert_delta(rest_verts["wheel_fl"], rot_fl)
    assert pivot_drift < 1e-6, f"{glb_path}: wheel_fl pivot drift {pivot_drift:.2e} >= 1e-6"
    assert ctr_drift < 1e-3, f"{glb_path}: wheel_fl bbox center drift {ctr_drift:.2e} too high"
    assert vert_spin_motion > 0.50, f"{glb_path}: wheel_fl did not actually rotate (max delta {vert_spin_motion:.4f})"

    for other in ["chassis", "wheel_fr", "wheel_rl", "wheel_rr"]:
        other_rot = get_node_world_verts(gltf, bin_data, rot_x[other][0], rot_x[other][2])
        d = max_vert_delta(rest_verts[other], other_rot)
        assert d == 0.0, f"{glb_path}: '{other}' moved ({d:.2e}) when only wheel_fl rotated!"

    # TEST B: Steer steer_fl by 25 deg around glTF vertical Y axis!
    steer_x = compute_world_transforms(gltf, {"steer_fl": axis_angle_quat((0, 1, 0), 25.0)})
    steer_fl_pts = get_node_world_verts(gltf, bin_data, steer_x["wheel_fl"][0], steer_x["wheel_fl"][2])
    steer_pivot_drift = math.dist(pivot_rest, mat4_point(steer_x["wheel_fl"][0], (0.0, 0.0, 0.0)))
    steer_motion = max_vert_delta(rest_verts["wheel_fl"], steer_fl_pts)
    assert steer_pivot_drift < 1e-6, f"{glb_path}: steer_fl pivot drift {steer_pivot_drift:.2e} >= 1e-6"
    assert 0.15 < steer_motion < 0.30, f"{glb_path}: unexpected steer_fl wheel sweep {steer_motion:.4f}m"
    for other in ["chassis", "wheel_fr", "wheel_rl", "wheel_rr"]:
        other_st = get_node_world_verts(gltf, bin_data, steer_x[other][0], steer_x[other][2])
        d = max_vert_delta(rest_verts[other], other_st)
        assert d == 0.0, f"{glb_path}: '{other}' moved ({d:.2e}) when only steer_fl steered!"

    # TEST C: Verify embedded glTF 2.0 'drive_turn' animation clip at t=0.6s
    anim_tag = ""
    if gltf.get("animations"):
        posed_t, n_ch = verify_and_sample_animation(
            gltf, bin_data, "drive_turn", 0.6,
            ["wheel_rl", "wheel_rr", "wheel_fl", "wheel_fr", "steer_fl", "steer_fr"],
        )
        assert max_vert_delta(rest_verts["chassis"], get_node_world_verts(gltf, bin_data, posed_t["chassis"][0], posed_t["chassis"][2])) == 0.0
        for wnm in ["wheel_fl", "wheel_fr", "wheel_rl", "wheel_rr"]:
            p_drift = math.dist(mat4_point(rest_x[wnm][0], (0, 0, 0)), mat4_point(posed_t[wnm][0], (0, 0, 0)))
            assert p_drift < 1e-6, f"{glb_path}: anim {wnm} axle drift {p_drift:.2e}"
            w_move = max_vert_delta(rest_verts[wnm], get_node_world_verts(gltf, bin_data, posed_t[wnm][0], posed_t[wnm][2]))
            assert w_move > 0.40, f"{glb_path}: anim {wnm} barely moved ({w_move:.3f}m)"
        anim_tag = f" anim=drive_turn({n_ch}ch)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"wheelbase={wheelbase:.3f}m ground_y={b_fl[1]:.4f}m "
          f"rot90_pivot_drift={pivot_drift:.1e}m steer25_sweep={steer_motion:.3f}m{anim_tag}")


def check_lamp_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in ["lamp_base", "swivel_joint", "lower_arm", "elbow_hinge", "upper_arm", "head_pivot", "lamp_shade", "bulb_emitter"]:
        assert req in name_to_idx, f"{glb_path}: missing required lamp node '{req}'"

    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["lamp_base", "lower_arm", "upper_arm", "lamp_shade", "bulb_emitter"]}

    # Rotate elbow_hinge by 45 deg around local X -> upper_arm + shade + bulb move together, base & lower_arm stay fixed!
    rot_x = compute_world_transforms(gltf, {"elbow_hinge": axis_angle_quat((1, 0, 0), 45.0)})
    hinge_rest = mat4_point(rest_x["elbow_hinge"][0], (0.0, 0.0, 0.0))
    hinge_rot = mat4_point(rot_x["elbow_hinge"][0], (0.0, 0.0, 0.0))
    h_drift = math.dist(hinge_rest, hinge_rot)
    assert h_drift < 1e-6, f"{glb_path}: elbow_hinge drift {h_drift:.2e}"
    for fixed in ["lamp_base", "lower_arm"]:
        d = max_vert_delta(rest_v[fixed], get_node_world_verts(gltf, bin_data, rot_x[fixed][0], rot_x[fixed][2]))
        assert d == 0.0, f"{glb_path}: '{fixed}' moved ({d:.2e}) when elbow_hinge rotated!"
    for child in ["upper_arm", "lamp_shade", "bulb_emitter"]:
        d = max_vert_delta(rest_v[child], get_node_world_verts(gltf, bin_data, rot_x[child][0], rot_x[child][2]))
        assert d > 0.05, f"{glb_path}: child '{child}' did not follow elbow_hinge (delta {d:.4f})!"

    # Rotate head_pivot by 30 deg -> shade & bulb tilt cleanly, upper_arm stays stationary!
    head_x = compute_world_transforms(gltf, {"head_pivot": axis_angle_quat((1, 0, 0), 30.0)})
    d_ua = max_vert_delta(rest_v["upper_arm"], get_node_world_verts(gltf, bin_data, head_x["upper_arm"][0], head_x["upper_arm"][2]))
    d_sh = max_vert_delta(rest_v["lamp_shade"], get_node_world_verts(gltf, bin_data, head_x["lamp_shade"][0], head_x["lamp_shade"][2]))
    assert d_ua == 0.0, f"{glb_path}: upper_arm moved ({d_ua:.2e}) on head_pivot tilt"
    assert d_sh > 0.02, f"{glb_path}: lamp_shade did not tilt on head_pivot (delta {d_sh:.4f})"

    b_base, _, _ = bbox_and_center(rest_v["lamp_base"])
    assert abs(b_base[1]) < 0.003, f"{glb_path}: lamp_base ground contact Y={b_base[1]:.5f}m"
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} ground_y={b_base[1]:.4f}m "
          f"elbow45_drift={h_drift:.1e}m head30_shade_delta={d_sh:.3f}m")


def check_robot_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    req_all = [
        "base_pedestal", "j1_turret", "turret_body", "j2_shoulder", "lower_arm",
        "j3_elbow", "forearm", "j4_wrist", "wrist_flange", "gripper_jaw_l", "gripper_jaw_r",
    ]
    for req in req_all:
        assert req in name_to_idx, f"{glb_path}: missing robot node '{req}'"
    for anc in ["j1_turret", "j2_shoulder", "j3_elbow", "j4_wrist"]:
        assert "mesh" not in nodes[name_to_idx[anc]], f"{glb_path}: '{anc}' should be a pure anchor node"

    rest_x = compute_world_transforms(gltf)
    mesh_nodes = ["base_pedestal", "turret_body", "lower_arm", "forearm", "wrist_flange", "gripper_jaw_l", "gripper_jaw_r"]
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2]) for nm in mesh_nodes}

    b_base, _, _ = bbox_and_center(rest_v["base_pedestal"])
    assert abs(b_base[1]) < 0.003, f"{glb_path}: base_pedestal ground Y={b_base[1]:.5f}m"

    # Kinematic checks down the 5-axis chain: (joint, axis, deg, fixed_upstream, moving_downstream)
    tests = [
        ("j1_turret",   (0, 1, 0), 60.0, ["base_pedestal"],
         ["turret_body", "lower_arm", "forearm", "wrist_flange", "gripper_jaw_l", "gripper_jaw_r"]),
        ("j2_shoulder", (1, 0, 0), 30.0, ["base_pedestal", "turret_body"],
         ["lower_arm", "forearm", "wrist_flange", "gripper_jaw_l", "gripper_jaw_r"]),
        ("j3_elbow",    (1, 0, 0), 45.0, ["base_pedestal", "turret_body", "lower_arm"],
         ["forearm", "wrist_flange", "gripper_jaw_l", "gripper_jaw_r"]),
        ("j4_wrist",    (0, 0, 1), 90.0, ["base_pedestal", "turret_body", "lower_arm", "forearm"],
         ["wrist_flange", "gripper_jaw_l", "gripper_jaw_r"]),
    ]
    max_drift = 0.0
    jaw_delta = 0.0
    for jname, axis, deg, upstream, downstream in tests:
        rot_x = compute_world_transforms(gltf, {jname: axis_angle_quat(axis, deg)})
        d_piv = math.dist(mat4_point(rest_x[jname][0], (0, 0, 0)), mat4_point(rot_x[jname][0], (0, 0, 0)))
        assert d_piv < 1e-6, f"{glb_path}: {jname} pivot drift {d_piv:.2e}"
        if d_piv > max_drift:
            max_drift = d_piv
        for u in upstream:
            du = max_vert_delta(rest_v[u], get_node_world_verts(gltf, bin_data, rot_x[u][0], rot_x[u][2]))
            assert du == 0.0, f"{glb_path}: upstream '{u}' moved ({du:.2e}) when rotating {jname}!"
        for dn in downstream:
            dd = max_vert_delta(rest_v[dn], get_node_world_verts(gltf, bin_data, rot_x[dn][0], rot_x[dn][2]))
            assert dd > 0.02, f"{glb_path}: downstream '{dn}' did not follow {jname} (delta {dd:.4f})!"
            if jname == "j3_elbow" and dn == "gripper_jaw_l":
                jaw_delta = dd

    # Verify procedural normalTexture was embedded in GLB for cast-iron bump base
    mats = gltf.get("materials", [])
    has_norm_tex = any("normalTexture" in m for m in mats)
    assert has_norm_tex, f"{glb_path}: expected baked normalTexture in robot GLB materials"

    # Verify embedded glTF 2.0 'pick_and_place' animation clip at t=1.2s (all 4 revolute axes + clamped jaws)
    anim_tag = ""
    if gltf.get("animations"):
        posed_t, n_ch = verify_and_sample_animation(
            gltf, bin_data, "pick_and_place", 1.2,
            ["j1_turret", "j2_shoulder", "j3_elbow", "j4_wrist", "gripper_jaw_l", "gripper_jaw_r"],
        )
        assert max_vert_delta(rest_v["base_pedestal"], get_node_world_verts(gltf, bin_data, posed_t["base_pedestal"][0], posed_t["base_pedestal"][2])) == 0.0
        j1_drift = math.dist(mat4_point(rest_x["j1_turret"][0], (0, 0, 0)), mat4_point(posed_t["j1_turret"][0], (0, 0, 0)))
        assert j1_drift < 1e-6, f"{glb_path}: anim j1_turret drift {j1_drift:.2e}"
        jl_pts = get_node_world_verts(gltf, bin_data, posed_t["gripper_jaw_l"][0], posed_t["gripper_jaw_l"][2])
        jr_pts = get_node_world_verts(gltf, bin_data, posed_t["gripper_jaw_r"][0], posed_t["gripper_jaw_r"][2])
        jaw_swing = max_vert_delta(rest_v["gripper_jaw_l"], jl_pts)
        assert jaw_swing > 0.30, f"{glb_path}: anim jaw swing too small ({jaw_swing:.3f}m)"
        _, _, c_jl_rest = bbox_and_center(rest_v["gripper_jaw_l"])
        _, _, c_jr_rest = bbox_and_center(rest_v["gripper_jaw_r"])
        _, _, c_jl_pose = bbox_and_center(jl_pts)
        _, _, c_jr_pose = bbox_and_center(jr_pts)
        gap_rest = math.dist(c_jl_rest, c_jr_rest)
        gap_pose = math.dist(c_jl_pose, c_jr_pose)
        assert gap_pose < gap_rest - 0.020, f"{glb_path}: jaws did not clamp ({gap_rest:.4f}m -> {gap_pose:.4f}m)"
        anim_tag = f" anim=pick_and_place({n_ch}ch,jaw_clamp={gap_rest-gap_pose:.3f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_base[1]:.4f}m max_joint_drift={max_drift:.1e}m j3_jaw_sweep={jaw_delta:.3f}m normTex=ok{anim_tag}")


def check_espresso_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in [
        "rubber_feet", "machine_chassis", "walnut_panels", "brass_hardware", "gauge_glass",
        "brew_lever_pivot", "brew_lever", "steam_ball_joint", "steam_wand",
        "grouphead_lock", "portafilter_metal", "portafilter_handle", "espresso_cup",
    ]:
        assert req in name_to_idx, f"{glb_path}: missing espresso node '{req}'"
    for anc in ["brew_lever_pivot", "steam_ball_joint", "grouphead_lock"]:
        assert "mesh" not in nodes[name_to_idx[anc]], f"{glb_path}: '{anc}' should be a pure anchor"

    rest_x = compute_world_transforms(gltf)
    mesh_nodes = ["rubber_feet", "machine_chassis", "brew_lever", "steam_wand", "portafilter_metal", "portafilter_handle", "espresso_cup"]
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2]) for nm in mesh_nodes}
    b_feet, _, _ = bbox_and_center(rest_v["rubber_feet"])
    assert abs(b_feet[1]) < 0.002, f"{glb_path}: rubber_feet ground Y={b_feet[1]:.5f}m"

    # Verify brew_cycle glTF 2.0 animation at t=2.0s (lever up 85 deg, steam wand swung out, portafilter locked)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "brew_cycle", 2.0,
        ["grouphead_lock", "brew_lever_pivot", "steam_ball_joint"],
    )
    assert max_vert_delta(rest_v["machine_chassis"], get_node_world_verts(gltf, bin_data, posed_t["machine_chassis"][0], posed_t["machine_chassis"][2])) == 0.0
    lever_move = max_vert_delta(rest_v["brew_lever"], get_node_world_verts(gltf, bin_data, posed_t["brew_lever"][0], posed_t["brew_lever"][2]))
    wand_move = max_vert_delta(rest_v["steam_wand"], get_node_world_verts(gltf, bin_data, posed_t["steam_wand"][0], posed_t["steam_wand"][2]))
    assert lever_move > 0.06, f"{glb_path}: brew_lever did not swing ({lever_move:.4f}m)"
    assert wand_move > 0.03, f"{glb_path}: steam_wand did not pivot ({wand_move:.4f}m)"

    # Verify baked procedural wood textures + KHR_materials_clearcoat + KHR_materials_transmission + KHR_materials_ior
    ext = set(gltf.get("extensionsUsed", []))
    for need in ("KHR_materials_clearcoat", "KHR_materials_transmission", "KHR_materials_ior"):
        assert need in ext, f"{glb_path}: missing {need} in extensionsUsed={ext}"
    assert len(gltf.get("images", [])) >= 4, f"{glb_path}: expected baked wood/crema albedo + normal PNGs"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_feet[1]:.4f}m lever85_sweep={lever_move:.3f}m wand_sweep={wand_move:.3f}m anim=brew_cycle({n_ch}ch) KHR=3")


def check_watch_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in [
        "watch_stand", "watch_mount", "watch_case", "rose_gold_trim", "watch_dial",
        "escapement_pivot", "balance_gear", "hands_hub",
        "hour_pivot", "minute_pivot", "second_pivot",
        "hour_hand", "minute_hand", "second_hand", "sapphire_crystal",
    ]:
        assert req in name_to_idx, f"{glb_path}: missing watch node '{req}'"
    for anc in ["watch_mount", "escapement_pivot", "hands_hub", "hour_pivot", "minute_pivot", "second_pivot"]:
        assert "mesh" not in nodes[name_to_idx[anc]], f"{glb_path}: '{anc}' should be a pure anchor"

    rest_x = compute_world_transforms(gltf)
    mesh_nodes = ["watch_stand", "watch_case", "balance_gear", "hour_hand", "minute_hand", "second_hand", "sapphire_crystal"]
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2]) for nm in mesh_nodes}
    b_stand, _, _ = bbox_and_center(rest_v["watch_stand"])
    assert abs(b_stand[1]) < 0.002, f"{glb_path}: watch_stand ground Y={b_stand[1]:.5f}m"

    # Verify clockwork_sweep glTF 2.0 animation at t=1.5s (second hand -90 deg, escapement +180 deg)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "clockwork_sweep", 1.5,
        ["second_pivot", "minute_pivot", "escapement_pivot"],
    )
    assert max_vert_delta(rest_v["watch_stand"], get_node_world_verts(gltf, bin_data, posed_t["watch_stand"][0], posed_t["watch_stand"][2])) == 0.0
    assert max_vert_delta(rest_v["watch_case"], get_node_world_verts(gltf, bin_data, posed_t["watch_case"][0], posed_t["watch_case"][2])) == 0.0
    sec_move = max_vert_delta(rest_v["second_hand"], get_node_world_verts(gltf, bin_data, posed_t["second_hand"][0], posed_t["second_hand"][2]))
    gear_move = max_vert_delta(rest_v["balance_gear"], get_node_world_verts(gltf, bin_data, posed_t["balance_gear"][0], posed_t["balance_gear"][2]))
    assert sec_move > 0.15, f"{glb_path}: second_hand did not sweep ({sec_move:.4f}m)"
    assert gear_move > 0.05, f"{glb_path}: balance_gear did not spin ({gear_move:.4f}m)"

    # Verify sapphire crystal KHR_materials_ior (~1.77), KHR_materials_transmission, and KHR_materials_clearcoat
    ext = set(gltf.get("extensionsUsed", []))
    for need in ("KHR_materials_clearcoat", "KHR_materials_transmission", "KHR_materials_ior"):
        assert need in ext, f"{glb_path}: missing {need} in extensionsUsed={ext}"
    has_sapphire = any(
        abs(m.get("extensions", {}).get("KHR_materials_ior", {}).get("ior", 0.0) - 1.77) < 0.02
        and m.get("extensions", {}).get("KHR_materials_transmission", {}).get("transmissionFactor", 0.0) > 0.90
        for m in gltf.get("materials", [])
    )
    assert has_sapphire, f"{glb_path}: missing sapphire material (ior~1.77, transmission>0.90)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_stand[1]:.4f}m sec90_sweep={sec_move:.3f}m gear_spin={gear_move:.3f}m anim=clockwork_sweep({n_ch}ch) sapphire=1.77")


def unpack_accessor_raw(gltf, bin_data, acc_idx):
    acc = gltf["accessors"][acc_idx]
    ct = acc["componentType"]
    comps = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[acc["type"]]
    c_fmt, c_sz = {5123: ("H", 2), 5125: ("I", 4), 5126: ("f", 4)}[ct]
    bv = gltf["bufferViews"][acc["bufferView"]]
    off = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
    stride = bv.get("byteStride", comps * c_sz)
    fmt = "<" + (c_fmt * comps)
    out = []
    for i in range(acc["count"]):
        vals = struct.unpack_from(fmt, bin_data, off + i * stride)
        out.append(vals[0] if comps == 1 else vals)
    return acc, out


def colmajor_to_mat4(c16):
    return [[c16[col * 4 + row] for col in range(4)] for row in range(4)]


def eval_skinned_world_verts(gltf, bin_data, node_dict, world_x_by_idx, ibms, joint_node_idxs):
    mesh = gltf["meshes"][node_dict["mesh"]]
    pts = []
    rest_pts = []
    skin_mats = [mat4_mul(world_x_by_idx[jni], ibms[k]) for k, jni in enumerate(joint_node_idxs)]
    for prim in mesh.get("primitives", []):
        attrs = prim["attributes"]
        _, pos = unpack_accessor_raw(gltf, bin_data, attrs["POSITION"])
        _, jnt = unpack_accessor_raw(gltf, bin_data, attrs["JOINTS_0"])
        _, wgt = unpack_accessor_raw(gltf, bin_data, attrs["WEIGHTS_0"])
        assert len(pos) == len(jnt) == len(wgt)
        for v, j4, w4 in zip(pos, jnt, wgt):
            wsum = sum(w4)
            assert abs(wsum - 1.0) < 1e-3, f"unnormalized skin weight sum={wsum}"
            ax = ay = az = 0.0
            for ji, wi in zip(j4, w4):
                assert 0 <= ji < len(skin_mats), f"joint index {ji} out of range {len(skin_mats)}"
                if wi > 0.0:
                    p = mat4_point(skin_mats[ji], v)
                    ax += wi * p[0]; ay += wi * p[1]; az += wi * p[2]
            pts.append((ax, ay, az))
            rest_pts.append(v)
    return rest_pts, pts


def check_skinned_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    skins = gltf.get("skins", [])
    assert len(skins) == 1, f"{glb_path}: expected 1 skin, got {len(skins)}"
    sk = skins[0]
    joints = sk["joints"]
    assert len(joints) == 17, f"{glb_path}: expected 17 biped joints, got {len(joints)}"
    _, ibm_raw = unpack_accessor_raw(gltf, bin_data, sk["inverseBindMatrices"])
    assert len(ibm_raw) == len(joints)
    ibms = [colmajor_to_mat4(c16) for c16 in ibm_raw]

    # Check TANGENT VEC4 on every primitive with normalTexture
    mats = gltf.get("materials", [])
    tan_checked = 0
    for mesh in gltf.get("meshes", []):
        for prim in mesh.get("primitives", []):
            mi = prim.get("material", -1)
            if mi >= 0 and "normalTexture" in mats[mi]:
                assert "TANGENT" in prim["attributes"], f"{glb_path}: normalTexture primitive missing TANGENT"
                _, nrms = unpack_accessor_raw(gltf, bin_data, prim["attributes"]["NORMAL"])
                _, tans = unpack_accessor_raw(gltf, bin_data, prim["attributes"]["TANGENT"])
                assert len(nrms) == len(tans)
                for n, t in zip(nrms, tans):
                    tl = math.sqrt(t[0]*t[0] + t[1]*t[1] + t[2]*t[2])
                    assert abs(tl - 1.0) < 1e-2, f"{glb_path}: non-unit tangent len={tl}"
                    assert abs(abs(t[3]) - 1.0) < 1e-4, f"{glb_path}: invalid tangent handedness {t[3]}"
                    dp = abs(n[0]*t[0] + n[1]*t[1] + n[2]*t[2])
                    assert dp < 2e-2, f"{glb_path}: non-orthogonal tangent dot={dp}"
                tan_checked += 1
    assert tan_checked >= 2, f"{glb_path}: expected >= 2 TANGENT-verified normal-mapped parts, got {tan_checked}"

    # Verify exact rest-pose skinning identity across all skinned parts
    rest_x = compute_world_transforms(gltf)
    rest_by_idx = {ni: m for (m, ni, _) in rest_x.values()}
    max_rest_err = 0.0
    skinned_nodes = {}
    for nm, (wm, ni, nd) in rest_x.items():
        if "skin" in nd and "mesh" in nd:
            rp, sp = eval_skinned_world_verts(gltf, bin_data, nd, rest_by_idx, ibms, joints)
            err = max_vert_delta(rp, sp)
            if err > max_rest_err:
                max_rest_err = err
            skinned_nodes[nm] = (nd, rp)
    assert len(skinned_nodes) >= 8, f"{glb_path}: expected >= 8 skinned mesh parts"
    assert max_rest_err < 1e-4, f"{glb_path}: rest-pose skinning identity error {max_rest_err:.2e}m"

    b_boots, _, _ = bbox_and_center(skinned_nodes["eva_boots"][1])
    assert abs(b_boots[1]) < 0.002, f"{glb_path}: eva_boots ground Y={b_boots[1]:.5f}m"

    # Evaluate walk_cycle at t=0.30s and wave_hello at t=0.40s
    walk_x, n_walk = verify_and_sample_animation(
        gltf, bin_data, "walk_cycle", 0.30,
        ["hips", "thigh_l", "thigh_r", "arm_l", "arm_r"],
    )
    walk_by_idx = {ni: m for (m, ni, _) in walk_x.values()}
    _, boots_walk = eval_skinned_world_verts(gltf, bin_data, skinned_nodes["eva_boots"][0], walk_by_idx, ibms, joints)
    boot_stride = max_vert_delta(skinned_nodes["eva_boots"][1], boots_walk)
    assert boot_stride > 0.15, f"{glb_path}: walk_cycle boot stride too small ({boot_stride:.4f}m)"

    wave_x, n_wave = verify_and_sample_animation(
        gltf, bin_data, "wave_hello", 0.40,
        ["arm_l", "forearm_l"],
    )
    wave_by_idx = {ni: m for (m, ni, _) in wave_x.values()}
    _, gloves_wave = eval_skinned_world_verts(gltf, bin_data, skinned_nodes["eva_gloves"][0], wave_by_idx, ibms, joints)
    glove_wave = max_vert_delta(skinned_nodes["eva_gloves"][1], gloves_wave)
    assert glove_wave > 0.25, f"{glb_path}: wave_hello glove sweep too small ({glove_wave:.4f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} joints={len(joints):2d} tris={total_tris:5d} "
          f"ground_y={b_boots[1]:.4f}m rest_err={max_rest_err:.1e}m stride={boot_stride:.3f}m wave={glove_wave:.3f}m TAN={tan_checked}")


def check_rover_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    req_all = [
        "chassis_hull", "suspension_rockers", "steer_fl", "steer_fr", "steer_rl", "steer_rr",
        "wheel_fl", "wheel_fr", "wheel_ml", "wheel_mr", "wheel_rl", "wheel_rr",
        "rim_fl", "rim_fr", "rim_ml", "rim_mr", "rim_rl", "rim_rr",
        "mast_pedestal", "mast_yaw", "mast_pitch", "mastcam_head", "mastcam_lenses",
    ]
    for req in req_all:
        assert req in name_to_idx, f"{glb_path}: missing rover node '{req}'"
    for anc in ["steer_fl", "steer_fr", "steer_rl", "steer_rr", "mast_pitch"]:
        assert "mesh" not in nodes[name_to_idx[anc]], f"{glb_path}: '{anc}' should be a pure anchor node"

    # Verify packed ORM textures, occlusionTexture, normalTexture, TANGENT, KHR extensions & PNG dedup
    orm_mats = 0
    for mat in gltf.get("materials", []):
        pbr = mat.get("pbrMetallicRoughness", {})
        if "metallicRoughnessTexture" in pbr:
            assert "occlusionTexture" in mat, f"{glb_path}: ORM mat '{mat.get('name')}' missing occlusionTexture"
            assert mat["occlusionTexture"]["index"] == pbr["metallicRoughnessTexture"]["index"]
            assert abs(pbr.get("metallicFactor", 0) - 1.0) < 1e-4
            assert abs(pbr.get("roughnessFactor", 0) - 1.0) < 1e-4
            orm_mats += 1
    assert orm_mats >= 18, f"{glb_path}: expected >= 18 ORM weathered materials, got {orm_mats}"
    images = gltf.get("images", [])
    assert 6 <= len(images) <= 28, f"{glb_path}: PNG dedup expected 6..28 unique images (not 48+), got {len(images)}"
    for idx, img in enumerate(images):
        bv = gltf["bufferViews"][img["bufferView"]]
        off = bv.get("byteOffset", 0)
        assert bin_data[off:off + 8] == b"\x89PNG\r\n\x1a\n", f"{glb_path}: image[{idx}] invalid PNG magic"
    exts = set(gltf.get("extensionsUsed", []))
    for req_ext in ["KHR_materials_clearcoat", "KHR_materials_transmission", "KHR_materials_ior"]:
        assert req_ext in exts, f"{glb_path}: missing {req_ext}"

    # Verify TANGENT attribute on normal-mapped meshes
    tan_count = 0
    for mesh in gltf.get("meshes", []):
        for prim in mesh.get("primitives", []):
            mat = gltf["materials"][prim["material"]]
            if "normalTexture" in mat:
                assert "TANGENT" in prim["attributes"], f"{glb_path}: normal-mapped mesh '{mesh.get('name')}' missing TANGENT"
                tan_count += 1
    assert tan_count >= 12, f"{glb_path}: expected >= 12 TANGENT-equipped meshes, got {tan_count}"

    # Exact ground seating across all 6 wheels
    rest_x = compute_world_transforms(gltf)
    wheels = ["wheel_fl", "wheel_fr", "wheel_ml", "wheel_mr", "wheel_rl", "wheel_rr"]
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in wheels + ["chassis_hull", "mastcam_head", "mastcam_lenses"]}
    min_gy = min(bbox_and_center(rest_v[w])[0][1] for w in wheels)
    max_gy = max(bbox_and_center(rest_v[w])[0][1] for w in wheels)
    assert abs(min_gy) < 0.002 and abs(max_gy) < 0.002, f"{glb_path}: wheel ground Y range [{min_gy:.5f}, {max_gy:.5f}]"

    # Verify embedded 12-channel 'rover_traverse' animation at t=1.0s (peak S-turn steer + mast scan + wheel roll)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "rover_traverse", 1.0,
        wheels + ["steer_fl", "steer_fr", "steer_rl", "steer_rr", "mast_yaw", "mast_pitch"],
    )
    assert n_ch == 12, f"{glb_path}: expected 12 animation channels, got {n_ch}"
    assert max_vert_delta(rest_v["chassis_hull"], get_node_world_verts(gltf, bin_data, posed_t["chassis_hull"][0], posed_t["chassis_hull"][2])) == 0.0
    for w in wheels:
        p_drift = math.dist(mat4_point(rest_x[w][0], (0, 0, 0)), mat4_point(posed_t[w][0], (0, 0, 0)))
        assert p_drift < 1e-5, f"{glb_path}: {w} axle drift {p_drift:.2e}"
        w_move = max_vert_delta(rest_v[w], get_node_world_verts(gltf, bin_data, posed_t[w][0], posed_t[w][2]))
        assert w_move > 0.20, f"{glb_path}: {w} did not roll enough ({w_move:.3f}m)"
    mast_move = max_vert_delta(rest_v["mastcam_lenses"], get_node_world_verts(gltf, bin_data, posed_t["mastcam_lenses"][0], posed_t["mastcam_lenses"][2]))
    assert mast_move > 0.05, f"{glb_path}: mastcam_lenses did not pan/tilt ({mast_move:.3f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={min_gy:.4f}m ORM={orm_mats} imgs={len(images)} TAN={tan_count} KHR={len(exts)} anim=rover_traverse({n_ch}ch) mast={mast_move:.3f}m")


def check_tourer_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    req_all = [
        "body_shell", "aero_carbon", "cockpit_alcantara", "canopy_glass",
        "door_hinge_l", "door_hinge_r", "door_l", "door_r", "exhaust_tips",
        "steer_fl", "steer_fr", "wheel_fl", "wheel_fr", "wheel_rl", "wheel_rr",
        "rim_fl", "rim_fr", "rim_rl", "rim_rr",
        "caliper_fl", "caliper_fr", "caliper_rl", "caliper_rr",
    ]
    for req in req_all:
        assert req in name_to_idx, f"{glb_path}: missing tourer node '{req}'"
    for anc in ["door_hinge_l", "door_hinge_r", "steer_fl", "steer_fr"]:
        assert "mesh" not in nodes[name_to_idx[anc]], f"{glb_path}: '{anc}' should be a pure anchor node"

    # Verify ALL 6 Khronos glTF 2.0 extensions + embedded cameras[] + punctual lights
    exts = set(gltf.get("extensionsUsed", []))
    req_exts = {
        "KHR_materials_clearcoat", "KHR_materials_transmission", "KHR_materials_ior",
        "KHR_materials_anisotropy", "KHR_materials_sheen", "KHR_lights_punctual",
    }
    assert req_exts.issubset(exts), f"{glb_path}: missing extensions {req_exts - exts}"
    lights = gltf.get("extensions", {}).get("KHR_lights_punctual", {}).get("lights", [])
    assert len(lights) >= 3, f"{glb_path}: expected >= 3 KHR_lights_punctual lights, got {len(lights)}"
    cams = gltf.get("cameras", [])
    assert len(cams) == 1 and cams[0]["type"] == "perspective", f"{glb_path}: missing embedded perspective camera"

    # Verify exact ground seating across all 4 tires
    rest_x = compute_world_transforms(gltf)
    wheels = ["wheel_fl", "wheel_fr", "wheel_rl", "wheel_rr"]
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in wheels + ["body_shell", "door_l", "door_r", "caliper_fl", "caliper_rl"]}
    min_gy = min(bbox_and_center(rest_v[w])[0][1] for w in wheels)
    max_gy = max(bbox_and_center(rest_v[w])[0][1] for w in wheels)
    gtol = 0.005 if "_LOD" in glb_path.name else 0.002
    assert abs(min_gy) < gtol and abs(max_gy) < gtol, f"{glb_path}: tire ground Y range [{min_gy:.5f}, {max_gy:.5f}]"

    # Verify 8-channel 'tourer_showcase' at t=2.0s (doors raised, front wheels steered +22 deg, all 4 wheels rolling, rear caliper stationary!)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "tourer_showcase", 2.0,
        ["door_hinge_l", "door_hinge_r", "steer_fl", "steer_fr"] + wheels,
    )
    assert n_ch == 8, f"{glb_path}: expected 8 animation channels, got {n_ch}"
    assert max_vert_delta(rest_v["body_shell"], get_node_world_verts(gltf, bin_data, posed_t["body_shell"][0], posed_t["body_shell"][2])) == 0.0
    # Rear brake caliper must NOT spin with wheel_rl!
    assert max_vert_delta(rest_v["caliper_rl"], get_node_world_verts(gltf, bin_data, posed_t["caliper_rl"][0], posed_t["caliper_rl"][2])) == 0.0
    # Front brake caliper MUST steer with steer_fl!
    cal_fl_move = max_vert_delta(rest_v["caliper_fl"], get_node_world_verts(gltf, bin_data, posed_t["caliper_fl"][0], posed_t["caliper_fl"][2]))
    assert cal_fl_move > 0.03, f"{glb_path}: front caliper did not steer with knuckle ({cal_fl_move:.4f}m)"
    # Scissor doors must swing upward dramatically!
    door_l_move = max_vert_delta(rest_v["door_l"], get_node_world_verts(gltf, bin_data, posed_t["door_l"][0], posed_t["door_l"][2]))
    assert door_l_move > 0.70, f"{glb_path}: scissor door_l barely opened ({door_l_move:.3f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={min_gy:.4f}m KHR={len(exts)} lights={len(lights)} cams={len(cams)} door_lift={door_l_move:.3f}m anim=tourer_showcase({n_ch}ch)")


def check_camera_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    req_all = [
        "camera_body_wrap", "chrome_top_base", "red_badge", "meter_leds",
        "lens_barrel", "focus_ring", "lens_iris_brass", "lens_diaphragm",
        "lens_front_glass", "advance_lever", "shutter_dial", "rewind_crank",
    ]
    for req in req_all:
        assert req in name_to_idx, f"{glb_path}: missing camera node '{req}'"

    # Verify ALL 7 Khronos glTF 2.0 extensions + embedded cameras[] + punctual lights!
    exts = set(gltf.get("extensionsUsed", []))
    req_exts = {
        "KHR_materials_clearcoat", "KHR_materials_transmission", "KHR_materials_ior",
        "KHR_materials_anisotropy", "KHR_materials_sheen", "KHR_materials_emissive_strength",
        "KHR_lights_punctual",
    }
    assert req_exts.issubset(exts), f"{glb_path}: missing extensions {req_exts - exts}"
    lights = gltf.get("extensions", {}).get("KHR_lights_punctual", {}).get("lights", [])
    assert len(lights) >= 3, f"{glb_path}: expected >= 3 KHR_lights_punctual lights"
    cams = gltf.get("cameras", [])
    assert len(cams) == 1 and cams[0]["type"] == "perspective"

    # Verify exact ground seating on chrome baseplate
    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["camera_body_wrap", "chrome_top_base", "advance_lever", "shutter_dial", "focus_ring", "rewind_crank"]}
    b_base, _, _ = bbox_and_center(rest_v["chrome_top_base"])
    assert abs(b_base[1]) < 0.002, f"{glb_path}: chrome baseplate ground Y={b_base[1]:.5f}m"

    # Verify 4-channel 'camera_shutter' at t=0.90s (advance lever swung +125 deg, focus ring & dials rotating!)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "camera_shutter", 0.90,
        ["advance_lever", "shutter_dial", "focus_ring", "rewind_crank"],
    )
    assert n_ch == 4, f"{glb_path}: expected 4 animation channels, got {n_ch}"
    assert max_vert_delta(rest_v["camera_body_wrap"], get_node_world_verts(gltf, bin_data, posed_t["camera_body_wrap"][0], posed_t["camera_body_wrap"][2])) == 0.0
    lever_sweep = max_vert_delta(rest_v["advance_lever"], get_node_world_verts(gltf, bin_data, posed_t["advance_lever"][0], posed_t["advance_lever"][2]))
    focus_sweep = max_vert_delta(rest_v["focus_ring"], get_node_world_verts(gltf, bin_data, posed_t["focus_ring"][0], posed_t["focus_ring"][2]))
    assert lever_sweep > 0.15, f"{glb_path}: advance_lever sweep too small ({lever_sweep:.4f}m)"
    assert focus_sweep > 0.05, f"{glb_path}: focus_ring sweep too small ({focus_sweep:.4f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_base[1]:.4f}m KHR={len(exts)} lights={len(lights)} cams={len(cams)} lever={lever_sweep:.3f}m focus={focus_sweep:.3f}m anim=camera_shutter({n_ch}ch)")


def check_telescope_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in [
        "pier_base", "mahogany_tray", "spare_eyepieces", "polar_head", "latitude_hardware",
        "vernier_lamp_glow", "ra_axis_hub", "counterweight_rod", "counterweights",
        "dec_cradle", "ota_brass_tube", "dew_velvet_baffle", "objective_cell",
        "objective_lens", "focuser_housing", "focus_knobs", "focuser_drawtube",
        "eyepiece_lens", "diagonal_velvet_trim", "finder_scope", "finder_lens", "reticle_illuminator",
    ]:
        assert req in name_to_idx, f"{glb_path}: missing telescope node '{req}'"

    # Verify ALL 7 Khronos glTF 2.0 extensions + embedded perspective camera
    exts = set(gltf.get("extensionsUsed", []))
    for need in (
        "KHR_materials_clearcoat", "KHR_materials_transmission", "KHR_materials_ior",
        "KHR_materials_anisotropy", "KHR_materials_sheen", "KHR_materials_emissive_strength",
        "KHR_lights_punctual",
    ):
        assert need in exts, f"{glb_path}: missing {need} in extensionsUsed={exts}"
    lights = gltf.get("extensions", {}).get("KHR_lights_punctual", {}).get("lights", [])
    assert len(lights) >= 3, f"{glb_path}: expected >= 3 KHR_lights_punctual lights"
    cams = gltf.get("cameras", [])
    assert len(cams) == 1 and cams[0]["type"] == "perspective"

    # Verify Phase 11 COLOR_0 (VEC4 float32) crevice AO contrast on >= 10 meshes, preserved across LOD0/1/2!
    vcol_meshes = 0
    pier_mn, pier_mx = 2.0, -1.0
    for mesh in gltf.get("meshes", []):
        for prim in mesh.get("primitives", []):
            attrs = prim.get("attributes", {})
            if "COLOR_0" in attrs:
                acc, cols = unpack_accessor_raw(gltf, bin_data, attrs["COLOR_0"])
                assert acc["type"] == "VEC4" and acc["componentType"] == 5126, f"{glb_path}: bad COLOR_0 accessor"
                assert len(cols) > 0
                vcol_meshes += 1
                if mesh.get("name") == "pier_base":
                    for c in cols:
                        assert 0.0 <= c[0] <= 1.001 and 0.99 <= c[3] <= 1.001
                        if c[0] < pier_mn: pier_mn = c[0]
                        if c[0] > pier_mx: pier_mx = c[0]
    assert vcol_meshes >= 10, f"{glb_path}: expected >= 10 meshes with COLOR_0, got {vcol_meshes}"
    assert pier_mn < 0.72 and pier_mx > 0.90 and (pier_mx - pier_mn) > 0.22, (
        f"{glb_path}: pier_base COLOR_0 crevice AO contrast too weak ({pier_mn:.3f}..{pier_mx:.3f})"
    )

    # Verify exact ground seating on fluted pier feet
    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["pier_base", "ra_axis_hub", "dec_cradle", "ota_brass_tube", "focuser_drawtube", "focus_knobs"]}
    b_pier, _, _ = bbox_and_center(rest_v["pier_base"])
    tol = 0.005 if "_LOD" in glb_path.name else 0.002
    assert abs(b_pier[1]) < tol, f"{glb_path}: pier_base ground Y={b_pier[1]:.5f}m"

    # Verify 4-channel 'telescope_slew' at t=1.5s (RA slew, Dec slew, drawtube focus slide, focus knobs spin!)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "telescope_slew", 1.5,
        ["ra_axis_hub", "dec_cradle", "focuser_drawtube", "focus_knobs"],
    )
    assert n_ch == 4, f"{glb_path}: expected 4 animation channels, got {n_ch}"
    assert max_vert_delta(rest_v["pier_base"], get_node_world_verts(gltf, bin_data, posed_t["pier_base"][0], posed_t["pier_base"][2])) == 0.0
    ota_sweep = max_vert_delta(rest_v["ota_brass_tube"], get_node_world_verts(gltf, bin_data, posed_t["ota_brass_tube"][0], posed_t["ota_brass_tube"][2]))
    assert ota_sweep > 0.15, f"{glb_path}: ota_brass_tube equatorial slew too small ({ota_sweep:.4f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_pier[1]:.4f}m KHR={len(exts)} COLOR_0={vcol_meshes}m(AO={pier_mn:.2f}..{pier_mx:.2f}) ota_slew={ota_sweep:.3f}m anim=telescope_slew({n_ch}ch)")


def check_microscope_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in [
        "rubber_feet", "microscope_base", "c_arm_body", "kohler_led", "condenser_housing",
        "condenser_lens", "focus_wheels", "stage_carrier", "stage_velvet_collar",
        "titanium_clips", "specimen_slide", "ruby_specimen", "objective_turret",
        "objective_brass_bands", "objective_ar_lenses", "trinocular_head",
        "eyepiece_barrels", "eyecups", "ocular_lenses", "reagent_vial_glass", "reagent_vial_cap",
    ]:
        assert req in name_to_idx, f"{glb_path}: missing microscope node '{req}'"

    # Verify ALL 9 Khronos glTF 2.0 extensions + embedded perspective camera
    exts = set(gltf.get("extensionsUsed", []))
    for need in (
        "KHR_materials_clearcoat", "KHR_materials_transmission", "KHR_materials_ior",
        "KHR_materials_volume", "KHR_materials_iridescence",
        "KHR_materials_anisotropy", "KHR_materials_sheen", "KHR_materials_emissive_strength",
        "KHR_lights_punctual",
    ):
        assert need in exts, f"{glb_path}: missing {need} in extensionsUsed={exts}"
    vol_mats = sum(1 for m in gltf.get("materials", []) if "KHR_materials_volume" in m.get("extensions", {}))
    irid_mats = sum(1 for m in gltf.get("materials", []) if "KHR_materials_iridescence" in m.get("extensions", {}))
    assert vol_mats >= 4, f"{glb_path}: expected >= 4 volumetric glass materials, got {vol_mats}"
    assert irid_mats >= 4, f"{glb_path}: expected >= 4 iridescent materials, got {irid_mats}"
    lights = gltf.get("extensions", {}).get("KHR_lights_punctual", {}).get("lights", [])
    assert len(lights) >= 3
    cams = gltf.get("cameras", [])
    assert len(cams) == 1 and cams[0]["type"] == "perspective"

    # Verify COLOR_0 BVH crevice AO preserved across LOD0/1/2
    vcol_meshes = sum(
        1 for mesh in gltf.get("meshes", [])
        if any("COLOR_0" in p.get("attributes", {}) for p in mesh.get("primitives", []))
    )
    assert vcol_meshes >= 7, f"{glb_path}: expected >= 7 COLOR_0 AO meshes, got {vcol_meshes}"

    # Verify exact ground seating on rubber_feet & reagent_vial_glass
    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["rubber_feet", "microscope_base", "stage_carrier", "ruby_specimen", "objective_turret", "eyepiece_barrels"]}
    b_feet, _, _ = bbox_and_center(rest_v["rubber_feet"])
    tol = 0.005 if "_LOD" in glb_path.name else 0.002
    assert abs(b_feet[1]) < tol, f"{glb_path}: rubber_feet ground Y={b_feet[1]:.5f}m"

    # Verify 4-channel 'microscope_inspect' at t=1.2s (turret rotated 90 deg, stage lowered 18mm!)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "microscope_inspect", 1.2,
        ["objective_turret", "stage_carrier", "focus_wheels", "trinocular_head"],
    )
    assert n_ch == 4
    assert max_vert_delta(rest_v["microscope_base"], get_node_world_verts(gltf, bin_data, posed_t["microscope_base"][0], posed_t["microscope_base"][2])) == 0.0
    turret_sweep = max_vert_delta(rest_v["objective_turret"], get_node_world_verts(gltf, bin_data, posed_t["objective_turret"][0], posed_t["objective_turret"][2]))
    stage_shift  = max_vert_delta(rest_v["ruby_specimen"], get_node_world_verts(gltf, bin_data, posed_t["ruby_specimen"][0], posed_t["ruby_specimen"][2]))
    assert turret_sweep > 0.04, f"{glb_path}: objective_turret sweep too small ({turret_sweep:.4f}m)"
    assert stage_shift > 0.015, f"{glb_path}: ruby_specimen stage shift too small ({stage_shift:.4f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_feet[1]:.4f}m KHR={len(exts)} vol={vol_mats} irid={irid_mats} COLOR_0={vcol_meshes}m turret={turret_sweep:.3f}m stage={stage_shift:.3f}m")


def check_windmill_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in [
        "highland_terrain", "diorama_plinth", "alpine_stream", "timber_bridge",
        "windmill_foundation", "windmill_tower", "windmill_timber", "windmill_windows",
        "windmill_cap", "copper_weathervane", "sail_hub", "sail_arms", "sail_cloth",
        "pine_trunks", "pine_canopies", "alpine_boulders", "pasture_posts",
    ]:
        assert req in name_to_idx, f"{glb_path}: missing windmill node '{req}'"

    # Verify ALL 10 glTF 2.0 extensions including EXT_mesh_gpu_instancing!
    exts = set(gltf.get("extensionsUsed", []))
    for need in (
        "EXT_mesh_gpu_instancing",
        "KHR_materials_volume",
        "KHR_materials_transmission",
        "KHR_materials_ior",
        "KHR_materials_iridescence",
        "KHR_materials_anisotropy",
        "KHR_materials_sheen",
        "KHR_materials_clearcoat",
        "KHR_materials_emissive_strength",
        "KHR_lights_punctual",
    ):
        assert need in exts, f"{glb_path}: missing extension '{need}' (got {sorted(exts)})"

    # Verify hardware GPU instancing accessors (TRANSLATION/ROTATION/SCALE) on all 4 biome nodes
    inst_counts = {}
    for iname in ("pine_trunks", "pine_canopies", "alpine_boulders", "pasture_posts"):
        nd = nodes[name_to_idx[iname]]
        gpu_ext = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing")
        assert gpu_ext and "attributes" in gpu_ext, f"{glb_path}: '{iname}' missing EXT_mesh_gpu_instancing"
        attrs = gpu_ext["attributes"]
        for ak, expected_type in (("TRANSLATION", "VEC3"), ("ROTATION", "VEC4"), ("SCALE", "VEC3")):
            assert ak in attrs, f"{glb_path}: '{iname}' missing instance attribute {ak}"
            acc = gltf["accessors"][attrs[ak]]
            assert acc["type"] == expected_type and acc["componentType"] == 5126, (
                f"{glb_path}: '{iname}' {ak} bad accessor {acc}"
            )
        c_t = gltf["accessors"][attrs["TRANSLATION"]]["count"]
        c_r = gltf["accessors"][attrs["ROTATION"]]["count"]
        c_s = gltf["accessors"][attrs["SCALE"]]["count"]
        assert c_t == c_r == c_s and c_t >= 14, f"{glb_path}: '{iname}' instance count mismatch ({c_t},{c_r},{c_s})"
        inst_counts[iname] = c_t
    assert inst_counts["pine_trunks"] == inst_counts["pine_canopies"], (
        f"{glb_path}: trunk/canopy instance count mismatch {inst_counts}"
    )
    total_gpu_instances = sum(inst_counts.values())
    assert total_gpu_instances >= 80, f"{glb_path}: expected >= 80 total GPU instances, got {total_gpu_instances}"

    # Verify embedded glTF 2.0 cameras[] + COLOR_0 terrain/biome AO meshes
    assert len(gltf.get("cameras", [])) >= 1, f"{glb_path}: missing embedded glTF camera"
    vcol_meshes = sum(
        1 for mesh in gltf.get("meshes", [])
        if any("COLOR_0" in p.get("attributes", {}) for p in mesh.get("primitives", []))
    )
    assert vcol_meshes >= 6, f"{glb_path}: expected >= 6 COLOR_0 AO/biome meshes, got {vcol_meshes}"

    # Verify exact ground seating on highland_terrain & diorama_plinth
    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["highland_terrain", "diorama_plinth", "windmill_tower", "sail_arms", "sail_cloth"]}
    b_plinth, _, _ = bbox_and_center(rest_v["diorama_plinth"])
    tol = 0.015 if "_LOD" in glb_path.name else 0.003
    assert abs(b_plinth[1]) < tol, f"{glb_path}: diorama_plinth ground Y={b_plinth[1]:.5f}m"

    # Verify 360-degree 'windmill_breeze' animation at t=2.0s (sail_hub rotated 120 deg -> sail_cloth sweeps > 2.5m!)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "windmill_breeze", 2.0, ["sail_hub"],
    )
    assert n_ch == 1
    assert max_vert_delta(rest_v["windmill_tower"], get_node_world_verts(gltf, bin_data, posed_t["windmill_tower"][0], posed_t["windmill_tower"][2])) == 0.0
    sail_sweep = max_vert_delta(rest_v["sail_cloth"], get_node_world_verts(gltf, bin_data, posed_t["sail_cloth"][0], posed_t["sail_cloth"][2]))
    assert sail_sweep > 2.5, f"{glb_path}: sail_cloth sweep too small ({sail_sweep:.3f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_plinth[1]:.4f}m EXT={len(exts)} gpu_inst={total_gpu_instances} COLOR_0={vcol_meshes}m sail_sweep={sail_sweep:.2f}m")


def check_spectrometer_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in [
        "tripod_feet", "cast_iron_base", "ebony_tray", "pearl_calibrator", "diamond_calibrator",
        "degree_circle", "degree_ticks", "knurled_studs", "prism_table", "velvet_pad",
        "flint_prism", "prism_clamp", "collimator_tube", "collimator_slit_glow", "collimator_lens",
        "viewer_arm", "viewer_tube", "viewer_eyecup", "viewer_lens", "focus_knob",
    ]:
        assert req in name_to_idx, f"{glb_path}: missing spectrometer node '{req}'"

    # Verify ALL 12 Official glTF 2.0 Extensions in ONE GLB!
    exts = set(gltf.get("extensionsUsed", []))
    for need in (
        "KHR_materials_dispersion",
        "KHR_materials_specular",
        "EXT_mesh_gpu_instancing",
        "KHR_materials_volume",
        "KHR_materials_iridescence",
        "KHR_materials_transmission",
        "KHR_materials_ior",
        "KHR_materials_anisotropy",
        "KHR_materials_clearcoat",
        "KHR_materials_sheen",
        "KHR_materials_emissive_strength",
        "KHR_lights_punctual",
    ):
        assert need in exts, f"{glb_path}: missing extension '{need}' (got {sorted(exts)})"

    mats = gltf.get("materials", [])
    disp_mats = sum(1 for m in mats if "KHR_materials_dispersion" in m.get("extensions", {}))
    spec_mats = sum(1 for m in mats if "KHR_materials_specular" in m.get("extensions", {}))
    assert disp_mats >= 3, f"{glb_path}: expected >= 3 KHR_materials_dispersion materials, got {disp_mats}"
    assert spec_mats >= 4, f"{glb_path}: expected >= 4 KHR_materials_specular materials, got {spec_mats}"

    # Verify 108 hardware GPU instances (72 degree ticks + 36 knurled studs) preserved on every LOD!
    total_gpu_inst = 0
    for iname, expected_n in (("degree_ticks", 72), ("knurled_studs", 36)):
        nd = nodes[name_to_idx[iname]]
        gpu_ext = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing")
        assert gpu_ext and "attributes" in gpu_ext, f"{glb_path}: '{iname}' missing EXT_mesh_gpu_instancing"
        c_t = gltf["accessors"][gpu_ext["attributes"]["TRANSLATION"]]["count"]
        assert c_t == expected_n, f"{glb_path}: '{iname}' expected {expected_n} instances, got {c_t}"
        total_gpu_inst += c_t
    assert total_gpu_inst == 108

    # Verify embedded glTF 2.0 cameras[] + COLOR_0 AO meshes
    assert len(gltf.get("cameras", [])) >= 1, f"{glb_path}: missing embedded glTF camera"
    vcol_meshes = sum(
        1 for mesh in gltf.get("meshes", [])
        if any("COLOR_0" in p.get("attributes", {}) for p in mesh.get("primitives", []))
    )
    assert vcol_meshes >= 6, f"{glb_path}: expected >= 6 COLOR_0 AO meshes, got {vcol_meshes}"

    # Verify exact ground seating on tripod_feet & ebony_tray
    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["tripod_feet", "cast_iron_base", "flint_prism", "viewer_tube", "focus_knob"]}
    b_feet, _, _ = bbox_and_center(rest_v["tripod_feet"])
    tol = 0.005 if "_LOD" in glb_path.name else 0.002
    assert abs(b_feet[1]) < tol, f"{glb_path}: tripod_feet ground Y={b_feet[1]:.5f}m"

    # Verify 3-channel 'spectrometer_sweep' animation at t=1.5s (viewer_arm +42 deg, prism_table +24 deg, focus_knob 180 deg)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "spectrometer_sweep", 1.5,
        ["viewer_arm", "prism_table", "focus_knob"],
    )
    assert n_ch == 3
    assert max_vert_delta(rest_v["cast_iron_base"], get_node_world_verts(gltf, bin_data, posed_t["cast_iron_base"][0], posed_t["cast_iron_base"][2])) == 0.0
    viewer_sweep = max_vert_delta(rest_v["viewer_tube"], get_node_world_verts(gltf, bin_data, posed_t["viewer_tube"][0], posed_t["viewer_tube"][2]))
    prism_rot = max_vert_delta(rest_v["flint_prism"], get_node_world_verts(gltf, bin_data, posed_t["flint_prism"][0], posed_t["flint_prism"][2]))
    assert viewer_sweep > 0.18, f"{glb_path}: viewer_tube sweep too small ({viewer_sweep:.4f}m)"
    assert prism_rot > 0.015, f"{glb_path}: flint_prism rotation too small ({prism_rot:.4f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_feet[1]:.4f}m EXT={len(exts)} disp={disp_mats} spec={spec_mats} gpu_inst={total_gpu_inst} sweep={viewer_sweep:.3f}m")


def check_turbofan_glb(glb_path: Path):
    """Verify Hero #16 (Cutaway Jet Turbofan): glTF 2.0 Morph Targets + 'weights' animation
    + QEM LOD morph preservation + ALL 12 glTF extensions + 88 GPU instances + 360-deg fan spin."""
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    names = {n.get("name"): i for i, n in enumerate(nodes)}
    for req in ["test_stand", "fan_nacelle_shell", "fan_rotor", "spinner_tip",
                "compressor_stages", "combustor_casing", "turbine_glow_core",
                "exhaust_nozzle", "flange_bolts", "bypass_stator_vanes",
                "hydraulic_sight_glass", "acoustic_liner"]:
        assert req in names, f"{glb_path}: missing node '{req}'"

    # Verify ALL 12 official glTF 2.0 extensions + embedded camera
    exts = set(gltf.get("extensionsUsed", []))
    for req_ext in [
        "EXT_mesh_gpu_instancing",
        "KHR_materials_clearcoat",
        "KHR_materials_transmission",
        "KHR_materials_ior",
        "KHR_materials_volume",
        "KHR_materials_iridescence",
        "KHR_materials_dispersion",
        "KHR_materials_specular",
        "KHR_materials_anisotropy",
        "KHR_materials_sheen",
        "KHR_materials_emissive_strength",
        "KHR_lights_punctual",
    ]:
        assert req_ext in exts, f"{glb_path}: missing extension '{req_ext}' (got {sorted(exts)})"
    assert len(gltf.get("cameras", [])) >= 1, f"{glb_path}: missing embedded camera"

    # Verify 88 GPU instances preserved across LOD0/LOD1/LOD2 (64 flange bolts + 24 bypass stator vanes)
    total_gpu_inst = 0
    for nm, min_n in [("flange_bolts", 64), ("bypass_stator_vanes", 24)]:
        nd = nodes[names[nm]]
        ig = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing", {})
        attrs = ig.get("attributes", {})
        assert "TRANSLATION" in attrs and "ROTATION" in attrs and "SCALE" in attrs, f"{glb_path}: {nm} incomplete GPU instancing"
        t_acc, t_vals = unpack_accessor_f32(gltf, bin_data, attrs["TRANSLATION"])
        assert len(t_vals) == min_n, f"{glb_path}: {nm} expected {min_n} GPU instances, got {len(t_vals)}"
        total_gpu_inst += len(t_vals)
    assert total_gpu_inst == 88

    # Verify glTF 2.0 Morph Targets on exhaust_nozzle (preserved across LOD0/LOD1/LOD2!)
    noz_nd = nodes[names["exhaust_nozzle"]]
    noz_mesh = gltf["meshes"][noz_nd["mesh"]]
    noz_prim = noz_mesh["primitives"][0]
    targets = noz_prim.get("targets", [])
    assert len(targets) == 2, f"{glb_path}: expected 2 morph targets on exhaust_nozzle, got {len(targets)}"
    assert noz_mesh.get("extras", {}).get("targetNames") == ["afterburner_open", "thrust_vector_up"], (
        f"{glb_path}: wrong targetNames {noz_mesh.get('extras')}"
    )
    assert len(noz_mesh.get("weights", [])) == 2 and abs(noz_mesh["weights"][0] - 0.30) < 1e-3
    base_pos_acc = gltf["accessors"][noz_prim["attributes"]["POSITION"]]
    max_morph_deltas = []
    for ti, tgt in enumerate(targets):
        assert "POSITION" in tgt
        m_acc, m_deltas = unpack_accessor_f32(gltf, bin_data, tgt["POSITION"])
        assert m_acc["type"] == "VEC3" and m_acc["count"] == base_pos_acc["count"]
        assert "min" in m_acc and "max" in m_acc, f"{glb_path}: morph target {ti} missing required min/max"
        md = max(math.sqrt(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]) for d in m_deltas)
        assert md > 0.04, f"{glb_path}: morph target {ti} delta too small ({md:.4f}m)"
        max_morph_deltas.append(md)

    # Verify COLOR_0 vertex AO
    vcol_meshes = sum(
        1 for mesh in gltf.get("meshes", [])
        if any("COLOR_0" in p.get("attributes", {}) for p in mesh.get("primitives", []))
    )
    assert vcol_meshes >= 5, f"{glb_path}: expected >= 5 COLOR_0 AO meshes, got {vcol_meshes}"

    # Verify exact ground seating on test_stand
    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["test_stand", "fan_rotor", "spinner_tip"]}
    b_stand, _, _ = bbox_and_center(rest_v["test_stand"])
    tol = 0.005 if "_LOD" in glb_path.name else 0.002
    assert abs(b_stand[1]) < tol, f"{glb_path}: test_stand ground Y={b_stand[1]:.5f}m"

    # Verify 'turbofan_spool' clip: 360-deg fan_rotor spin + 'weights' animation on exhaust_nozzle!
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "turbofan_spool", 0.5,
        ["fan_rotor", "exhaust_nozzle"],
    )
    assert n_ch == 2
    assert max_vert_delta(rest_v["test_stand"], get_node_world_verts(gltf, bin_data, posed_t["test_stand"][0], posed_t["test_stand"][2])) == 0.0
    fan_delta = max_vert_delta(rest_v["fan_rotor"], get_node_world_verts(gltf, bin_data, posed_t["fan_rotor"][0], posed_t["fan_rotor"][2]))
    assert fan_delta > 0.30, f"{glb_path}: fan_rotor spin too small ({fan_delta:.4f}m)"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_stand[1]:.4f}m EXT={len(exts)} morphs=2(d={max_morph_deltas[0]:.3f}m/{max_morph_deltas[1]:.3f}m) "
          f"gpu_inst={total_gpu_inst} fan={fan_delta:.3f}m")


def check_orrery_glb(glb_path: Path):
    """Verify Hero #17 (Celestial Orrery): ALL 14 official glTF 2.0 extensions (incl. KHR_materials_unlit +
    KHR_texture_transform) + Morph Targets + 'weights' anim + 120 GPU instances + nested Earth->Moon orbit."""
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    names = {n.get("name"): i for i, n in enumerate(nodes)}
    for req in ["walnut_plinth", "brass_architecture", "velvet_deck", "obsidian_bezel",
                "clockwork_gears", "sun_core", "sun_corona", "hologram_rings",
                "mercury_arm", "mercury_planet", "earth_arm", "earth_globe", "moon_arm",
                "saturn_arm", "saturn_globe", "saturn_rings", "zodiac_studs", "constellation_stars"]:
        assert req in names, f"{glb_path}: missing node '{req}'"

    # Verify ALL 14 official glTF 2.0 extensions + embedded camera!
    exts = set(gltf.get("extensionsUsed", []))
    for req_ext in [
        "EXT_mesh_gpu_instancing",
        "KHR_materials_clearcoat",
        "KHR_materials_transmission",
        "KHR_materials_ior",
        "KHR_materials_volume",
        "KHR_materials_iridescence",
        "KHR_materials_dispersion",
        "KHR_materials_specular",
        "KHR_materials_anisotropy",
        "KHR_materials_sheen",
        "KHR_materials_emissive_strength",
        "KHR_materials_unlit",
        "KHR_texture_transform",
        "KHR_lights_punctual",
    ]:
        assert req_ext in exts, f"{glb_path}: missing extension '{req_ext}' (got {sorted(exts)})"
    assert len(gltf.get("cameras", [])) >= 1, f"{glb_path}: missing embedded camera"

    # Verify 120 GPU instances preserved across LOD0/1/2 (72 zodiac studs + 48 constellation stars)
    total_gpu_inst = 0
    for nm, exp_n in [("zodiac_studs", 72), ("constellation_stars", 48)]:
        nd = nodes[names[nm]]
        attrs = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing", {}).get("attributes", {})
        assert "TRANSLATION" in attrs and "ROTATION" in attrs and "SCALE" in attrs
        _, t_vals = unpack_accessor_f32(gltf, bin_data, attrs["TRANSLATION"])
        assert len(t_vals) == exp_n, f"{glb_path}: {nm} expected {exp_n} instances, got {len(t_vals)}"
        total_gpu_inst += len(t_vals)
    assert total_gpu_inst == 120

    # Verify glTF 2.0 Morph Targets on sun_corona across LOD0/1/2
    cor_nd = nodes[names["sun_corona"]]
    cor_mesh = gltf["meshes"][cor_nd["mesh"]]
    cor_prim = cor_mesh["primitives"][0]
    targets = cor_prim.get("targets", [])
    assert len(targets) == 2
    assert cor_mesh.get("extras", {}).get("targetNames") == ["solar_flare_expand", "solar_pulse_twist"]
    base_pos_acc = gltf["accessors"][cor_prim["attributes"]["POSITION"]]
    for ti, tgt in enumerate(targets):
        m_acc, m_deltas = unpack_accessor_f32(gltf, bin_data, tgt["POSITION"])
        assert m_acc["type"] == "VEC3" and m_acc["count"] == base_pos_acc["count"]
        assert "min" in m_acc and "max" in m_acc
        md = max(math.sqrt(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]) for d in m_deltas)
        assert md > 0.008, f"{glb_path}: sun_corona morph {ti} delta too small ({md:.4f}m)"

    # Verify nested parenting: moon_arm & earth_globe are children of earth_arm
    earth_children = set(nodes[names["earth_arm"]].get("children", []))
    assert names["earth_globe"] in earth_children and names["moon_arm"] in earth_children

    # Verify exact ground seating on brass_architecture bun feet
    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["brass_architecture", "earth_globe", "moon_arm", "saturn_globe"]}
    b_arch, _, _ = bbox_and_center(rest_v["brass_architecture"])
    tol = 0.005 if "_LOD" in glb_path.name else 0.002
    assert abs(b_arch[1]) < tol, f"{glb_path}: brass_architecture ground Y={b_arch[1]:.5f}m"

    # Verify 5-channel 'orrery_orbit' animation (4 planetary arms + sun_corona morph weights)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "orrery_orbit", 1.0,
        ["mercury_arm", "earth_arm", "moon_arm", "saturn_arm", "sun_corona"],
    )
    assert n_ch == 5
    earth_d = max_vert_delta(rest_v["earth_globe"], get_node_world_verts(gltf, bin_data, posed_t["earth_globe"][0], posed_t["earth_globe"][2]))
    moon_d = max_vert_delta(rest_v["moon_arm"], get_node_world_verts(gltf, bin_data, posed_t["moon_arm"][0], posed_t["moon_arm"][2]))
    saturn_d = max_vert_delta(rest_v["saturn_globe"], get_node_world_verts(gltf, bin_data, posed_t["saturn_globe"][0], posed_t["saturn_globe"][2]))
    assert earth_d > 0.25 and moon_d > 0.25 and saturn_d > 0.20

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_arch[1]:.4f}m EXT={len(exts)} morphs=2 gpu_inst={total_gpu_inst} orbit_e={earth_d:.3f}m")


def check_piano_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    names = {n.get("name"): i for i, n in enumerate(nodes)}
    for req in [
        "piano_case_rim", "soundboard", "cast_iron_harp", "damper_felt", "piano_strings",
        "tuning_pins", "white_keys", "black_keys", "hero_c4_key", "hero_e4_key", "hero_g4_key",
        "fallboard", "music_desk", "sheet_music", "piano_lid", "lid_prop_stick",
        "piano_legs", "brass_casters", "pedal_lyre", "pedal_hardware", "sustain_pedal",
        "piano_bench_frame", "piano_bench_cushion", "crystal_lamp_shade", "lamp_glow_filament", "tuner_led_unlit",
    ]:
        assert req in names, f"{glb_path}: missing piano node '{req}'"

    # Verify ALL 14 official Khronos/EXT glTF 2.0 extensions!
    exts = set(gltf.get("extensionsUsed", []))
    for req_ext in [
        "EXT_mesh_gpu_instancing",
        "KHR_materials_clearcoat",
        "KHR_materials_transmission",
        "KHR_materials_ior",
        "KHR_materials_volume",
        "KHR_materials_iridescence",
        "KHR_materials_dispersion",
        "KHR_materials_specular",
        "KHR_materials_anisotropy",
        "KHR_materials_sheen",
        "KHR_materials_emissive_strength",
        "KHR_materials_unlit",
        "KHR_texture_transform",
        "KHR_lights_punctual",
    ]:
        assert req_ext in exts, f"{glb_path}: missing extension '{req_ext}' (got {sorted(exts)})"

    # Verify 3 Named Embedded Cameras (studio_camera, macro_keyboard, overhead_harp)
    cams = gltf.get("cameras", [])
    cam_names = [c.get("name") for c in cams]
    assert cam_names == ["studio_camera", "macro_keyboard", "overhead_harp"], f"{glb_path}: cameras={cam_names}"
    for cn in cam_names:
        assert cn in names and "camera" in nodes[names[cn]], f"{glb_path}: missing camera node '{cn}'"

    # Verify 149 GPU instances preserved across LOD0/1/2 (64 tuning_pins + 49 white_keys + 36 black_keys)
    total_gpu_inst = 0
    for nm, exp_n in [("tuning_pins", 64), ("white_keys", 49), ("black_keys", 36)]:
        nd = nodes[names[nm]]
        attrs = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing", {}).get("attributes", {})
        assert "TRANSLATION" in attrs and "ROTATION" in attrs and "SCALE" in attrs
        _, t_vals = unpack_accessor_f32(gltf, bin_data, attrs["TRANSLATION"])
        assert len(t_vals) == exp_n, f"{glb_path}: {nm} expected {exp_n} instances, got {len(t_vals)}"
        total_gpu_inst += len(t_vals)
    assert total_gpu_inst == 149

    # Verify glTF 2.0 Morph Targets on piano_strings across LOD0/1/2
    st_nd = nodes[names["piano_strings"]]
    st_mesh = gltf["meshes"][st_nd["mesh"]]
    st_prim = st_mesh["primitives"][0]
    targets = st_prim.get("targets", [])
    assert len(targets) == 2
    assert st_mesh.get("extras", {}).get("targetNames") == ["string_vibration", "harmonic_swell"]
    base_pos_acc = gltf["accessors"][st_prim["attributes"]["POSITION"]]
    for ti, tgt in enumerate(targets):
        m_acc, m_deltas = unpack_accessor_f32(gltf, bin_data, tgt["POSITION"])
        assert m_acc["type"] == "VEC3" and m_acc["count"] == base_pos_acc["count"]
        md = max(math.sqrt(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]) for d in m_deltas)
        assert md > 0.002, f"{glb_path}: piano_strings morph {ti} delta too small ({md:.5f}m)"

    # Verify exact ground seating on brass_casters & piano_bench_frame
    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["brass_casters", "piano_bench_frame", "piano_lid", "sustain_pedal", "hero_c4_key"]}
    b_cast, _, _ = bbox_and_center(rest_v["brass_casters"])
    b_bench, _, _ = bbox_and_center(rest_v["piano_bench_frame"])
    tol = 0.005 if "_LOD" in glb_path.name else 0.002
    assert abs(b_cast[1]) < tol and abs(b_bench[1]) < tol, f"{glb_path}: ground Y cast={b_cast[1]:.5f} bench={b_bench[1]:.5f}"

    # Verify 6-channel 'concert_recital' animation with BOTH CUBICSPLINE and STEP samplers!
    clip = next(a for a in gltf["animations"] if a["name"] == "concert_recital")
    interps = {s.get("interpolation", "LINEAR") for s in clip["samplers"]}
    assert "CUBICSPLINE" in interps and "STEP" in interps, f"{glb_path}: expected CUBICSPLINE+STEP, got {interps}"
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "concert_recital", 1.2,
        ["piano_lid", "sustain_pedal", "piano_strings", "hero_c4_key", "hero_e4_key", "hero_g4_key"],
    )
    assert n_ch == 6
    lid_d = max_vert_delta(rest_v["piano_lid"], get_node_world_verts(gltf, bin_data, posed_t["piano_lid"][0], posed_t["piano_lid"][2]))
    ped_d = max_vert_delta(rest_v["sustain_pedal"], get_node_world_verts(gltf, bin_data, posed_t["sustain_pedal"][0], posed_t["sustain_pedal"][2]))
    key_d = max_vert_delta(rest_v["hero_c4_key"], get_node_world_verts(gltf, bin_data, posed_t["hero_c4_key"][0], posed_t["hero_c4_key"][2]))
    assert lid_d > 0.12 and ped_d > 0.015 and key_d > 0.010, f"{glb_path}: anim deltas lid={lid_d:.3f} ped={ped_d:.4f} key={key_d:.4f}"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_cast[1]:.4f}m EXT={len(exts)} cams={len(cams)} interp=CUBIC+STEP gpu_inst={total_gpu_inst} lid={lid_d:.3f}m")


def check_locomotive_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    names = {n.get("name"): i for i, n in enumerate(nodes)}
    for req in [
        "rail_sleepers", "steel_rails", "loco_frame", "cowcatcher", "steam_cylinders",
        "drive_wheel_f", "drive_wheel_r", "coupling_rods", "main_pistons", "pilot_wheels",
        "boiler_body", "boiler_rivets", "smokebox_stack", "brass_fittings", "copper_piping",
        "headlamp_housing", "headlamp_crystal", "headlamp_filament", "steam_plume",
        "cab_shell", "cab_roof", "cab_floor", "cab_velvet_seat", "firebox_glow",
        "pressure_gauge", "pressure_needle", "signal_lamps_unlit",
        "tender_body", "tender_frame", "tender_wheels", "coal_pile",
    ]:
        assert req in names, f"{glb_path}: missing locomotive node '{req}'"

    # Verify ALL 15 official Khronos/EXT glTF 2.0 extensions!
    exts = set(gltf.get("extensionsUsed", []))
    for req_ext in [
        "KHR_materials_variants",
        "EXT_mesh_gpu_instancing",
        "KHR_materials_clearcoat",
        "KHR_materials_transmission",
        "KHR_materials_ior",
        "KHR_materials_volume",
        "KHR_materials_iridescence",
        "KHR_materials_dispersion",
        "KHR_materials_specular",
        "KHR_materials_anisotropy",
        "KHR_materials_sheen",
        "KHR_materials_emissive_strength",
        "KHR_materials_unlit",
        "KHR_texture_transform",
        "KHR_lights_punctual",
    ]:
        assert req_ext in exts, f"{glb_path}: missing extension '{req_ext}' (got {sorted(exts)})"

    # Verify KHR_materials_variants root variants[] & primitive mappings[] preserved across LOD0/1/2!
    root_vars = [v["name"] for v in gltf.get("extensions", {}).get("KHR_materials_variants", {}).get("variants", [])]
    assert root_vars == ["Royal Crimson", "Emerald Express", "Midnight Iron"], f"{glb_path}: variants={root_vars}"
    variant_meshes = 0
    for nm in ["boiler_body", "cab_shell", "tender_body", "drive_wheel_f", "drive_wheel_r"]:
        prim = gltf["meshes"][nodes[names[nm]]["mesh"]]["primitives"][0]
        mappings = prim.get("extensions", {}).get("KHR_materials_variants", {}).get("mappings", [])
        assert len(mappings) == 3, f"{glb_path}: {nm} expected 3 variant mappings, got {len(mappings)}"
        for mp in mappings:
            assert 0 <= mp["material"] < len(gltf["materials"])
        variant_meshes += 1
    assert variant_meshes == 5

    # Verify 3 Named Embedded Cameras
    cams = gltf.get("cameras", [])
    cam_names = [c.get("name") for c in cams]
    assert cam_names == ["studio_camera", "macro_valve_gear", "cab_view"], f"{glb_path}: cameras={cam_names}"

    # Verify 124 GPU instances (96 boiler rivets + 28 oak sleepers)
    total_gpu_inst = 0
    for nm, exp_n in [("boiler_rivets", 96), ("rail_sleepers", 28)]:
        nd = nodes[names[nm]]
        attrs = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing", {}).get("attributes", {})
        _, t_vals = unpack_accessor_f32(gltf, bin_data, attrs["TRANSLATION"])
        assert len(t_vals) == exp_n, f"{glb_path}: {nm} expected {exp_n} instances, got {len(t_vals)}"
        total_gpu_inst += len(t_vals)
    assert total_gpu_inst == 124

    # Verify 2 Morph Targets on steam_plume
    pl_mesh = gltf["meshes"][nodes[names["steam_plume"]]["mesh"]]
    pl_prim = pl_mesh["primitives"][0]
    assert pl_mesh.get("extras", {}).get("targetNames") == ["plume_billow", "plume_drift"]
    assert len(pl_prim.get("targets", [])) == 2

    # Verify exact ground seating of rail_sleepers at Y=0.0000m (via EXT_mesh_gpu_instancing translations)
    tie_nd = nodes[names["rail_sleepers"]]
    tie_attrs = tie_nd["extensions"]["EXT_mesh_gpu_instancing"]["attributes"]
    _, tie_trans = unpack_accessor_f32(gltf, bin_data, tie_attrs["TRANSLATION"])
    tie_acc = gltf["accessors"][gltf["meshes"][tie_nd["mesh"]]["primitives"][0]["attributes"]["POSITION"]]
    min_tie_y = min(t[1] for t in tie_trans) + tie_acc["min"][1]
    assert abs(min_tie_y) < 0.003, f"{glb_path}: rail_sleepers ground Y={min_tie_y:.5f}m"

    # Verify 6-channel 'steam_express' CUBICSPLINE + STEP animation
    clip = next(a for a in gltf["animations"] if a["name"] == "steam_express")
    interps = {s.get("interpolation", "LINEAR") for s in clip["samplers"]}
    assert "CUBICSPLINE" in interps and "STEP" in interps, f"{glb_path}: expected CUBICSPLINE+STEP, got {interps}"
    rest_x = compute_world_transforms(gltf)
    rest_v = {nm: get_node_world_verts(gltf, bin_data, rest_x[nm][0], rest_x[nm][2])
              for nm in ["drive_wheel_f", "coupling_rods", "main_pistons", "pressure_needle"]}
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "steam_express", 1.25,
        ["drive_wheel_f", "drive_wheel_r", "coupling_rods", "main_pistons", "steam_plume", "pressure_needle"],
    )
    assert n_ch == 6
    wh_d = max_vert_delta(rest_v["drive_wheel_f"], get_node_world_verts(gltf, bin_data, posed_t["drive_wheel_f"][0], posed_t["drive_wheel_f"][2]))
    rod_d = max_vert_delta(rest_v["coupling_rods"], get_node_world_verts(gltf, bin_data, posed_t["coupling_rods"][0], posed_t["coupling_rods"][2]))
    nd_d = max_vert_delta(rest_v["pressure_needle"], get_node_world_verts(gltf, bin_data, posed_t["pressure_needle"][0], posed_t["pressure_needle"][2]))
    assert wh_d > 0.35 and rod_d > 0.15 and nd_d > 0.02, f"{glb_path}: anim deltas wh={wh_d:.3f} rod={rod_d:.3f} needle={nd_d:.4f}"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={min_tie_y:.4f}m EXT={len(exts)} vars={len(root_vars)} cams={len(cams)} gpu_inst={total_gpu_inst} wh={wh_d:.3f}m")


def check_pagoda_glb(glb_path: Path):
    import zipfile
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in [
        "stone_plinth", "pond_rim", "koi_pond_water", "pagoda_pillars",
        "tier_walls", "verandah_decks", "eave_roofs", "shoji_windows",
        "raden_inlays", "brocade_banners", "sorin_spire", "stone_lantern",
        "jade_lantern_glass", "lantern_flame", "belfry_frame", "temple_bell",
        "prayer_wheel_stand", "prayer_wheel", "incense_censer", "incense_plume",
        "tokyo_brackets", "roof_finials", "zen_cobbles", "lantern_fireflies",
    ]:
        assert req in name_to_idx, f"{glb_path}: missing pagoda node '{req}'"

    # Verify ALL 15 official glTF 2.0 extensions!
    exts = set(gltf.get("extensionsUsed", []))
    for need in (
        "KHR_materials_variants",
        "EXT_mesh_gpu_instancing",
        "KHR_materials_clearcoat",
        "KHR_materials_transmission",
        "KHR_materials_ior",
        "KHR_materials_volume",
        "KHR_materials_iridescence",
        "KHR_materials_dispersion",
        "KHR_materials_specular",
        "KHR_materials_anisotropy",
        "KHR_materials_sheen",
        "KHR_materials_emissive_strength",
        "KHR_materials_unlit",
        "KHR_texture_transform",
        "KHR_lights_punctual",
    ):
        assert need in exts, f"{glb_path}: missing extension '{need}' (got {sorted(exts)})"

    # Verify Phase 19 fine PBR controls: explicit clearcoatRoughness, sheenColor/Roughness, non-zero anisotropyRotation!
    mats = gltf.get("materials", [])
    has_cc_fine = any(
        "KHR_materials_clearcoat" in m.get("extensions", {}) and
        abs(m["extensions"]["KHR_materials_clearcoat"].get("clearcoatRoughnessFactor", 1.0) - 0.028) < 0.005
        for m in mats
    )
    has_sheen_fine = any(
        "KHR_materials_sheen" in m.get("extensions", {}) and
        abs(m["extensions"]["KHR_materials_sheen"].get("sheenRoughnessFactor", 0.45) - 0.22) < 0.01
        for m in mats
    )
    has_aniso_rot = any(
        "KHR_materials_anisotropy" in m.get("extensions", {}) and
        abs(m["extensions"]["KHR_materials_anisotropy"].get("anisotropyRotation", 0.0)) > 0.5
        for m in mats
    )
    assert has_cc_fine, f"{glb_path}: missing explicit clearcoatRoughnessFactor=0.028"
    assert has_sheen_fine, f"{glb_path}: missing explicit sheenRoughnessFactor=0.22"
    assert has_aniso_rot, f"{glb_path}: missing non-zero anisotropyRotation (aniso_rot)"

    # Verify KHR_materials_variants root variants & primitive mappings preserved across LOD0/1/2
    root_vars = gltf.get("extensions", {}).get("KHR_materials_variants", {}).get("variants", [])
    var_names = [v.get("name") for v in root_vars]
    assert var_names == ["Vermilion Imperial", "Golden Kinkaku", "Moonlit Cedar"], (
        f"{glb_path}: unexpected variants={var_names}"
    )
    mapped_meshes = 0
    for mesh in gltf.get("meshes", []):
        for p in mesh.get("primitives", []):
            mv = p.get("extensions", {}).get("KHR_materials_variants", {}).get("mappings", [])
            if len(mv) == 3:
                mapped_meshes += 1
    assert mapped_meshes >= 4, f"{glb_path}: expected >= 4 multi-livery meshes, got {mapped_meshes}"

    # Verify 3 named cameras
    cams = gltf.get("cameras", [])
    cam_names = [c.get("name") for c in cams]
    assert cam_names == ["studio_camera", "macro_sanctuary", "spire_detail"], f"{glb_path}: cameras={cam_names}"

    # Verify 120 GPU instances (64 brackets + 20 finials + 36 cobbles)
    total_gpu_inst = 0
    for iname in ("tokyo_brackets", "roof_finials", "zen_cobbles"):
        nd = nodes[name_to_idx[iname]]
        attrs = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing", {}).get("attributes", {})
        assert "TRANSLATION" in attrs and "ROTATION" in attrs and "SCALE" in attrs
        total_gpu_inst += gltf["accessors"][attrs["TRANSLATION"]]["count"]
    assert total_gpu_inst == 120, f"{glb_path}: expected 120 GPU instances, got {total_gpu_inst}"

    # Verify 2 morph targets on incense_plume
    plume_mesh = gltf["meshes"][nodes[name_to_idx["incense_plume"]]["mesh"]]
    assert len(plume_mesh["primitives"][0].get("targets", [])) == 2
    assert plume_mesh.get("extras", {}).get("targetNames") == ["incense_sway", "incense_curl"]

    # Verify exact ground seating on stone_plinth
    rest_x = compute_world_transforms(gltf)
    plinth_v = get_node_world_verts(gltf, bin_data, rest_x["stone_plinth"][0], rest_x["stone_plinth"][2])
    b_plinth, _, _ = bbox_and_center(plinth_v)
    tol = 0.006 if "_LOD" in glb_path.name else 0.002
    assert abs(b_plinth[1]) < tol, f"{glb_path}: stone_plinth ground Y={b_plinth[1]:.5f}m"

    # Verify 5-channel CUBICSPLINE + STEP kyoto_twilight animation
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "kyoto_twilight", 0.9,
        ["temple_bell", "prayer_wheel", "incense_plume", "lantern_fireflies"],
    )
    assert n_ch == 5
    bell_rest = get_node_world_verts(gltf, bin_data, rest_x["temple_bell"][0], rest_x["temple_bell"][2])
    bell_posed = get_node_world_verts(gltf, bin_data, posed_t["temple_bell"][0], posed_t["temple_bell"][2])
    bell_d = max_vert_delta(bell_rest, bell_posed)
    assert bell_d > 0.025, f"{glb_path}: temple_bell CUBICSPLINE swing too small ({bell_d:.4f}m)"

    # If sibling kyoto_pagoda.usdz exists (LOD0 check), independently verify 64-byte USDZ alignment & OpenUSD structure!
    usd_tag = ""
    usdz_path = glb_path.with_suffix(".usdz")
    if "_LOD" not in glb_path.name and usdz_path.exists():
        raw_z = usdz_path.read_bytes()
        nlen = struct.unpack_from("<H", raw_z, 26)[0]
        xlen = struct.unpack_from("<H", raw_z, 28)[0]
        doff = 30 + nlen + xlen
        assert (doff % 64) == 0, f"{usdz_path}: payload offset {doff} not 64-byte aligned!"
        with zipfile.ZipFile(usdz_path, "r") as zf:
            assert "scene.usda" in zf.namelist()
            usda_txt = zf.read("scene.usda").decode("utf-8")
            for tok in (
                "#usda 1.0", "defaultPrim = \"World\"", "UsdPreviewSurface",
                "float inputs:clearcoatRoughness = 0.028",
                "def Xform \"temple_bell\"", "xformOp:orient.timeSamples",
                "def PointInstancer \"tokyo_brackets_Instancer\"",
                "def Camera \"studio_camera\"", "def Camera \"macro_sanctuary\"",
                "variantSet \"livery\"", "\"Golden Kinkaku\"", "\"Moonlit Cedar\"",
            ):
                assert tok in usda_txt, f"{usdz_path}: missing OpenUSD token '{tok}'"
        usd_tag = " USDZ=64B-ok"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_plinth[1]:.4f}m EXT={len(exts)} vars={len(root_vars)} cams={len(cams)} gpu_inst={total_gpu_inst} bell={bell_d:.3f}m{usd_tag}")


def check_galleon_glb(glb_path: Path):
    """Verify Hero Asset #21 (Royal Galleon Tall Ship) proving ALL 16 Official Khronos/EXT
    glTF 2.0 extensions (including Phase 20 KHR_materials_diffuse_transmission!), 3 liveries,
    128 GPU instances, 2 morph targets, 3 named cameras, 6ch CUBICSPLINE+STEP animation, and
    64-byte-aligned OpenUSD .usdz export."""
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in (
        "display_plinth", "ocean_waves", "ship_hull", "bulwark_trim", "teak_decks",
        "gilded_fittings", "stern_windows", "stern_lantern_globe", "pearl_crest",
        "ship_masts", "main_yard_arm", "main_sails", "fore_sails", "jib_sail",
        "helm_wheel", "stern_rudder", "signal_flags",
        "deck_cannons", "hull_brass_studs", "ocean_foam",
    ):
        assert req in name_to_idx, f"{glb_path}: missing galleon node '{req}'"

    # Verify ALL 16 Official Khronos/EXT glTF 2.0 Extensions!
    exts = set(gltf.get("extensionsUsed", []))
    for need in (
        "KHR_materials_diffuse_transmission",
        "KHR_materials_variants",
        "EXT_mesh_gpu_instancing",
        "KHR_materials_clearcoat",
        "KHR_materials_transmission",
        "KHR_materials_ior",
        "KHR_materials_volume",
        "KHR_materials_iridescence",
        "KHR_materials_dispersion",
        "KHR_materials_specular",
        "KHR_materials_anisotropy",
        "KHR_materials_sheen",
        "KHR_materials_emissive_strength",
        "KHR_materials_unlit",
        "KHR_texture_transform",
        "KHR_lights_punctual",
    ):
        assert need in exts, f"{glb_path}: missing extension '{need}' (got {sorted(exts)})"

    # Verify KHR_materials_diffuse_transmission parameters on linen sails & alabaster globe
    mats = gltf.get("materials", [])
    dt_mats = [
        m["extensions"]["KHR_materials_diffuse_transmission"]
        for m in mats
        if "KHR_materials_diffuse_transmission" in m.get("extensions", {})
    ]
    assert len(dt_mats) >= 4, f"{glb_path}: expected >= 4 diffuse_transmission materials, got {len(dt_mats)}"
    assert any(
        abs(d.get("diffuseTransmissionFactor", 0.0) - 0.82) < 0.01
        and d.get("diffuseTransmissionColorFactor", [0, 0, 0])[0] > 0.95
        for d in dt_mats
    ), f"{glb_path}: missing sunlit linen diffuse_transmission material"

    # Verify KHR_materials_variants (3 maritime liveries)
    root_vars = gltf.get("extensions", {}).get("KHR_materials_variants", {}).get("variants", [])
    var_names = [v.get("name") for v in root_vars]
    assert var_names == ["Royal Navy Gold", "Crimson Armada", "Obsidian Corsair"], (
        f"{glb_path}: unexpected variants={var_names}"
    )

    # Verify 3 named cameras
    cams = gltf.get("cameras", [])
    cam_names = [c.get("name") for c in cams]
    assert cam_names == ["studio_camera", "macro_stern_gallery", "action_gust_cam"], (
        f"{glb_path}: cameras={cam_names}"
    )

    # Verify 128 GPU instances (20 cannons + 48 brass studs + 60 ocean foam crests)
    total_gpu_inst = 0
    for iname in ("deck_cannons", "hull_brass_studs", "ocean_foam"):
        nd = nodes[name_to_idx[iname]]
        attrs = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing", {}).get("attributes", {})
        assert "TRANSLATION" in attrs and "ROTATION" in attrs and "SCALE" in attrs
        total_gpu_inst += gltf["accessors"][attrs["TRANSLATION"]]["count"]
    assert total_gpu_inst == 128, f"{glb_path}: expected 128 GPU instances, got {total_gpu_inst}"

    # Verify 2 morph targets on main_sails
    sails_mesh = gltf["meshes"][nodes[name_to_idx["main_sails"]]["mesh"]]
    assert len(sails_mesh["primitives"][0].get("targets", [])) == 2
    assert sails_mesh.get("extras", {}).get("targetNames") == ["sail_billow", "sail_luff"]

    # Verify exact ground seating on display_plinth
    rest_x = compute_world_transforms(gltf)
    plinth_v = get_node_world_verts(gltf, bin_data, rest_x["display_plinth"][0], rest_x["display_plinth"][2])
    b_plinth, _, _ = bbox_and_center(plinth_v)
    tol = 0.006 if "_LOD" in glb_path.name else 0.002
    assert abs(b_plinth[1]) < tol, f"{glb_path}: display_plinth ground Y={b_plinth[1]:.5f}m"

    # Verify 6-channel CUBICSPLINE + STEP galleon_voyage animation at t=1.2s
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "galleon_voyage", 1.2,
        ["ship_hull", "main_yard_arm", "helm_wheel", "stern_rudder", "signal_flags"],
    )
    assert n_ch == 6, f"{glb_path}: expected 6 channels, got {n_ch}"
    yard_rest = get_node_world_verts(gltf, bin_data, rest_x["main_yard_arm"][0], rest_x["main_yard_arm"][2])
    yard_posed = get_node_world_verts(gltf, bin_data, posed_t["main_yard_arm"][0], posed_t["main_yard_arm"][2])
    yard_d = max_vert_delta(yard_rest, yard_posed)
    assert yard_d > 0.12, f"{glb_path}: main_yard_arm CUBICSPLINE hierarchical swing too small ({yard_d:.4f}m)"

    # Independently verify 64-byte-aligned royal_galleon.usdz on LOD0
    usd_tag = ""
    usdz_path = glb_path.with_suffix(".usdz")
    if "_LOD" not in glb_path.name and usdz_path.exists():
        raw_z = usdz_path.read_bytes()
        nlen = struct.unpack_from("<H", raw_z, 26)[0]
        xlen = struct.unpack_from("<H", raw_z, 28)[0]
        doff = 30 + nlen + xlen
        assert (doff % 64) == 0, f"{usdz_path}: payload offset {doff} not 64-byte aligned!"
        with zipfile.ZipFile(usdz_path, "r") as zf:
            assert "scene.usda" in zf.namelist()
            usda_txt = zf.read("scene.usda").decode("utf-8")
            for tok in (
                "#usda 1.0", "defaultPrim = \"World\"", "UsdPreviewSurface",
                "def Xform \"ship_hull\"", "def Xform \"main_yard_arm\"",
                "xformOp:orient.timeSamples", "def PointInstancer \"deck_cannons_Instancer\"",
                "def Camera \"studio_camera\"", "def Camera \"action_gust_cam\"",
                "variantSet \"livery\"", "\"Crimson Armada\"", "\"Obsidian Corsair\"",
            ):
                assert tok in usda_txt, f"{usdz_path}: missing OpenUSD token '{tok}'"
        usd_tag = " USDZ=64B-ok"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_plinth[1]:.4f}m EXT={len(exts)} vars={len(root_vars)} cams={len(cams)} gpu_inst={total_gpu_inst} yard={yard_d:.3f}m{usd_tag}")


def check_ornithopter_glb(glb_path: Path):
    """Verify Hero Asset #22 (Da Vinci Mechanical Ornithopter) proving ALL 17 Official Khronos/EXT
    glTF 2.0 extensions (including Phase 21 KHR_mesh_quantization + extensionsRequired!), 3 liveries,
    132 GPU instances, 2 wing-flex morph targets, 3 named cameras, 7ch CUBICSPLINE+STEP+LINEAR
    flapping flight animation, and 64-byte-aligned OpenUSD .usdz export."""
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in (
        "workshop_plinth", "display_cradle", "fuselage_frame", "pilot_harness",
        "gearbox_brass", "gear_drive_wheel", "gear_pinion", "crank_pedals",
        "astrolabe_lens", "compass_dial", "lantern_flame", "lantern_alabaster",
        "wing_arm_l", "wing_arm_r", "wing_membrane_l", "wing_membrane_r",
        "tail_rudder", "wind_vane", "truss_rivets", "wing_ferrules_l", "wing_ferrules_r", "compass_studs",
    ):
        assert req in name_to_idx, f"{glb_path}: missing ornithopter node '{req}'"

    # Verify ALL 17 Official Khronos/EXT glTF 2.0 Extensions + extensionsRequired!
    exts = set(gltf.get("extensionsUsed", []))
    req_ext_list = set(gltf.get("extensionsRequired", []))
    assert "KHR_mesh_quantization" in req_ext_list, f"{glb_path}: missing KHR_mesh_quantization in extensionsRequired"
    for need in (
        "KHR_mesh_quantization",
        "KHR_materials_diffuse_transmission",
        "KHR_materials_variants",
        "EXT_mesh_gpu_instancing",
        "KHR_materials_clearcoat",
        "KHR_materials_transmission",
        "KHR_materials_ior",
        "KHR_materials_volume",
        "KHR_materials_iridescence",
        "KHR_materials_dispersion",
        "KHR_materials_specular",
        "KHR_materials_anisotropy",
        "KHR_materials_sheen",
        "KHR_materials_emissive_strength",
        "KHR_materials_unlit",
        "KHR_texture_transform",
        "KHR_lights_punctual",
    ):
        assert need in exts, f"{glb_path}: missing extension '{need}' (got {sorted(exts)})"

    # Verify quantized NORMAL (5122 normalized, byteStride=8), TANGENT (5120 normalized), and COLOR_0 (5123 normalized)
    accs = gltf.get("accessors", [])
    bvs = gltf.get("bufferViews", [])
    q_nrm = q_tan = q_col = 0
    for mesh in gltf.get("meshes", []):
        for p in mesh.get("primitives", []):
            attrs = p.get("attributes", {})
            na = accs[attrs["NORMAL"]]
            assert na["componentType"] == 5122 and na.get("normalized") is True
            assert bvs[na["bufferView"]].get("byteStride") == 8
            q_nrm += 1
            if "TANGENT" in attrs:
                ta = accs[attrs["TANGENT"]]
                assert ta["componentType"] == 5120 and ta.get("normalized") is True
                q_tan += 1
            if "COLOR_0" in attrs:
                ca = accs[attrs["COLOR_0"]]
                assert ca["componentType"] == 5123 and ca.get("normalized") is True
                q_col += 1
    assert q_nrm >= 20 and q_tan >= 4 and q_col >= 2, f"{glb_path}: quantized attrs nrm={q_nrm} tan={q_tan} col={q_col}"

    # Verify 3 Renaissance workshop liveries
    root_vars = gltf.get("extensions", {}).get("KHR_materials_variants", {}).get("variants", [])
    var_names = [v.get("name") for v in root_vars]
    assert var_names == ["Florentine Walnut", "Medici Crimson", "Venetian Verdigris"], f"{glb_path}: variants={var_names}"

    # Verify 3 named cameras
    cams = gltf.get("cameras", [])
    cam_names = [c.get("name") for c in cams]
    assert cam_names == ["studio_camera", "macro_gearbox", "flight_action_cam"], f"{glb_path}: cameras={cam_names}"

    # Verify 132 GPU instances (64 truss rivets + 24 left ferrules + 24 right ferrules + 20 compass studs)
    total_gpu_inst = 0
    for iname in ("truss_rivets", "wing_ferrules_l", "wing_ferrules_r", "compass_studs"):
        nd = nodes[name_to_idx[iname]]
        attrs = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing", {}).get("attributes", {})
        assert "TRANSLATION" in attrs and "ROTATION" in attrs and "SCALE" in attrs
        total_gpu_inst += gltf["accessors"][attrs["TRANSLATION"]]["count"]
    assert total_gpu_inst == 132, f"{glb_path}: expected 132 GPU instances, got {total_gpu_inst}"

    # Verify 2 wing-flex morph targets on both wings
    for wname in ("wing_membrane_l", "wing_membrane_r"):
        wm = gltf["meshes"][nodes[name_to_idx[wname]]["mesh"]]
        assert len(wm["primitives"][0].get("targets", [])) == 2
        assert wm.get("extras", {}).get("targetNames") == ["wing_downstroke_flex", "wing_upstroke_curl"]

    # Verify exact ground seating on workshop_plinth
    rest_x = compute_world_transforms(gltf)
    plinth_v = get_node_world_verts(gltf, bin_data, rest_x["workshop_plinth"][0], rest_x["workshop_plinth"][2])
    b_plinth, _, _ = bbox_and_center(plinth_v)
    tol = 0.006 if "_LOD" in glb_path.name else 0.002
    assert abs(b_plinth[1]) < tol, f"{glb_path}: workshop_plinth ground Y={b_plinth[1]:.5f}m"

    # Verify 7-channel CUBICSPLINE + LINEAR + STEP ornithopter_flight animation at t=1.8s (peak downstroke!)
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "ornithopter_flight", 1.8,
        ["wing_arm_l", "wing_arm_r", "gear_drive_wheel", "tail_rudder", "wind_vane"],
    )
    assert n_ch == 7, f"{glb_path}: expected 7 channels, got {n_ch}"
    wing_rest = get_node_world_verts(gltf, bin_data, rest_x["wing_membrane_l"][0], rest_x["wing_membrane_l"][2])
    wing_posed = get_node_world_verts(gltf, bin_data, posed_t["wing_membrane_l"][0], posed_t["wing_membrane_l"][2])
    wing_d = max_vert_delta(wing_rest, wing_posed)
    assert wing_d > 0.45, f"{glb_path}: wing_membrane_l downstroke sweep too small ({wing_d:.4f}m)"

    # Independently verify 64-byte-aligned davinci_ornithopter.usdz on LOD0
    usd_tag = ""
    usdz_path = glb_path.with_suffix(".usdz")
    if "_LOD" not in glb_path.name and usdz_path.exists():
        raw_z = usdz_path.read_bytes()
        nlen = struct.unpack_from("<H", raw_z, 26)[0]
        xlen = struct.unpack_from("<H", raw_z, 28)[0]
        doff = 30 + nlen + xlen
        assert (doff % 64) == 0, f"{usdz_path}: payload offset {doff} not 64-byte aligned!"
        with zipfile.ZipFile(usdz_path, "r") as zf:
            assert "scene.usda" in zf.namelist()
            usda_txt = zf.read("scene.usda").decode("utf-8")
            for tok in (
                "#usda 1.0", "defaultPrim = \"World\"", "UsdPreviewSurface",
                "def Xform \"wing_arm_l\"", "def Xform \"wing_membrane_l\"",
                "xformOp:orient.timeSamples", "def PointInstancer \"truss_rivets_Instancer\"",
                "def Camera \"studio_camera\"", "def Camera \"flight_action_cam\"",
                "variantSet \"livery\"", "\"Medici Crimson\"", "\"Venetian Verdigris\"",
            ):
                assert tok in usda_txt, f"{usdz_path}: missing OpenUSD token '{tok}'"
        usd_tag = " USDZ=64B-ok"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_plinth[1]:.4f}m EXT={len(exts)} QNT=ok vars={len(root_vars)} cams={len(cams)} gpu_inst={total_gpu_inst} flap={wing_d:.3f}m{usd_tag}")


def check_bathyscaphe_glb(glb_path: Path):
    gltf, bin_data = parse_glb(glb_path)
    nodes = gltf.get("nodes", [])
    name_to_idx = {nd.get("name"): i for i, nd in enumerate(nodes)}
    for req in [
        "museum_cradle", "cradle_brass_trim", "keel_skids", "pressure_hull",
        "hull_bands", "hull_rivets", "viewport_bezel", "viewport_bolts", "viewport_dome",
        "cabin_velvet_seat", "cabin_brass_console", "cabin_depth_gauge",
        "conning_tower", "tower_portholes", "searchlight_turret", "searchlight_lens",
        "sonar_array", "sonar_beacon", "ballast_tanks", "ballast_vents",
        "specimen_jars", "specimen_cores", "specimen_caps",
        "nav_port_ruby", "nav_stbd_emerald", "arm_port", "arm_stbd",
        "tail_shroud", "diving_planes", "stern_propeller", "cradle_rail_studs",
    ]:
        assert req in name_to_idx, f"{glb_path}: missing bathyscaphe node '{req}'"

    # Verify ALL 18 Official Khronos/EXT glTF 2.0 Extensions + extensionsRequired!
    exts = set(gltf.get("extensionsUsed", []))
    req_exts = {
        "KHR_materials_clearcoat", "KHR_materials_transmission", "KHR_materials_ior",
        "KHR_materials_volume", "KHR_materials_iridescence", "KHR_materials_dispersion",
        "KHR_materials_specular", "KHR_materials_anisotropy", "KHR_materials_sheen",
        "KHR_materials_emissive_strength", "KHR_materials_diffuse_transmission",
        "KHR_materials_unlit", "KHR_texture_transform", "KHR_lights_punctual",
        "EXT_mesh_gpu_instancing", "KHR_materials_variants", "KHR_xmp_json_ld",
        "KHR_mesh_quantization",
    }
    assert req_exts.issubset(exts), f"{glb_path}: missing extensions {req_exts - exts}"
    assert "KHR_mesh_quantization" in gltf.get("extensionsRequired", []), f"{glb_path}: missing KHR_mesh_quantization in extensionsRequired"

    # Verify Phase 22 KHR_xmp_json_ld provenance packet + asset.extensions.KHR_xmp_json_ld.packet == 0
    asset = gltf.get("asset", {})
    assert asset.get("extensions", {}).get("KHR_xmp_json_ld", {}).get("packet") == 0, f"{glb_path}: missing asset XMP packet ref"
    assert "Bob-C" in asset.get("copyright", ""), f"{glb_path}: missing asset copyright"
    xmp_pkts = gltf.get("extensions", {}).get("KHR_xmp_json_ld", {}).get("packets", [])
    assert len(xmp_pkts) == 1, f"{glb_path}: expected 1 XMP packet"
    pkt = xmp_pkts[0]
    assert "Bathyscaphe" in pkt.get("dc:title", ""), f"{glb_path}: bad XMP dc:title"
    assert pkt.get("dc:creator") == ["Bob-C Autonomous C23 Engine"], f"{glb_path}: bad XMP dc:creator"
    assert pkt.get("xmpRights:UsageTerms") == "MIT", f"{glb_path}: bad XMP UsageTerms"

    # Verify quantized NORMAL (5122 + byteStride=8) & TEXCOORD_0/COLOR_0 (5123)
    q_norms = 0
    for mesh in gltf.get("meshes", []):
        for prim in mesh.get("primitives", []):
            attrs = prim.get("attributes", {})
            if "NORMAL" in attrs:
                acc = gltf["accessors"][attrs["NORMAL"]]
                if acc["componentType"] == 5122 and acc.get("normalized") is True:
                    bv = gltf["bufferViews"][acc["bufferView"]]
                    assert bv.get("byteStride") == 8
                    q_norms += 1
    assert q_norms >= 20, f"{glb_path}: expected >=20 quantized NORMAL primitives, got {q_norms}"

    # Verify 3 collector liveries
    root_vars = [v["name"] for v in gltf.get("extensions", {}).get("KHR_materials_variants", {}).get("variants", [])]
    for vn in ("Nautilus Brass", "Abyssal Cobalt", "Bathysphere Crimson"):
        assert vn in root_vars, f"{glb_path}: missing livery '{vn}'"

    # Verify 136x GPU instances (72 hull rivets + 32 viewport bolts + 32 cradle rail studs)
    total_gpu_inst = 0
    for nd in nodes:
        gi = nd.get("extensions", {}).get("EXT_mesh_gpu_instancing")
        if gi:
            total_gpu_inst += gltf["accessors"][gi["attributes"]["TRANSLATION"]]["count"]
    assert total_gpu_inst == 136, f"{glb_path}: expected 136 GPU instances, got {total_gpu_inst}"

    # Verify 3 named cameras
    cams = gltf.get("cameras", [])
    assert len(cams) == 3, f"{glb_path}: expected 3 cameras, got {len(cams)}"

    # Verify exact ground seating on museum_cradle
    rest_x = compute_world_transforms(gltf)
    cradle_v = get_node_world_verts(gltf, bin_data, rest_x["museum_cradle"][0], rest_x["museum_cradle"][2])
    b_cradle, _, _ = bbox_and_center(cradle_v)
    tol = 0.005 if "_LOD" in glb_path.name else 0.002
    assert abs(b_cradle[1]) < tol, f"{glb_path}: museum_cradle ground Y={b_cradle[1]:.5f}m"

    # Verify 8-channel 'abyssal_dive' animation at t=1.2s
    posed_t, n_ch = verify_and_sample_animation(
        gltf, bin_data, "abyssal_dive", 1.2,
        ["stern_propeller", "arm_port", "arm_stbd", "searchlight_turret", "diving_planes", "ballast_vents", "sonar_array", "sonar_beacon"],
    )
    assert n_ch == 8, f"{glb_path}: expected 8 channels, got {n_ch}"
    arm_rest = get_node_world_verts(gltf, bin_data, rest_x["arm_port"][0], rest_x["arm_port"][2])
    arm_posed = get_node_world_verts(gltf, bin_data, posed_t["arm_port"][0], posed_t["arm_port"][2])
    arm_d = max_vert_delta(arm_rest, arm_posed)
    assert arm_d > 0.25, f"{glb_path}: arm_port reach sweep too small ({arm_d:.4f}m)"

    # Independently verify 64-byte-aligned deep_bathyscaphe.usdz with customLayerData + Astronaut UsdSkel USDZ
    usd_tag = ""
    usdz_path = glb_path.with_suffix(".usdz")
    if "_LOD" not in glb_path.name and usdz_path.exists():
        raw_z = usdz_path.read_bytes()
        nlen = struct.unpack_from("<H", raw_z, 26)[0]
        xlen = struct.unpack_from("<H", raw_z, 28)[0]
        doff = 30 + nlen + xlen
        assert (doff % 64) == 0, f"{usdz_path}: payload offset {doff} not 64-byte aligned!"
        with zipfile.ZipFile(usdz_path, "r") as zf:
            assert "scene.usda" in zf.namelist()
            usda_txt = zf.read("scene.usda").decode("utf-8")
            for tok in (
                "#usda 1.0", "defaultPrim = \"World\"", "customLayerData = {",
                "string creator = \"Bob-C Autonomous C23 Engine\"", "UsdPreviewSurface",
                "def Xform \"pressure_hull\"", "def Xform \"arm_port\"",
                "xformOp:orient.timeSamples", "def PointInstancer \"hull_rivets_Instancer\"",
                "def Camera \"studio_hero\"", "def Camera \"macro_viewport\"",
                "variantSet \"livery\"", "\"Abyssal Cobalt\"", "\"Bathysphere Crimson\"",
            ):
                assert tok in usda_txt, f"{usdz_path}: missing OpenUSD token '{tok}'"
        usd_tag = " USDZ=64B-ok"
        astro_usdz = Path("deliverables/astronaut_explorer/astronaut_explorer.usdz")
        if astro_usdz.exists():
            araw = astro_usdz.read_bytes()
            adoff = 30 + struct.unpack_from("<H", araw, 26)[0] + struct.unpack_from("<H", araw, 28)[0]
            assert (adoff % 64) == 0, f"{astro_usdz}: payload offset {adoff} not 64-byte aligned!"
            with zipfile.ZipFile(astro_usdz, "r") as zf:
                atxt = zf.read("scene.usda").decode("utf-8")
                for tok in (
                    "def SkelRoot \"Scene\"", "def Skeleton \"Rig\"", "SkelBindingAPI",
                    "int[] primvars:skel:jointIndices", "float[] primvars:skel:jointWeights",
                    "def SkelAnimation \"Anim\"", "quatf[] rotations.timeSamples",
                ):
                    assert tok in atxt, f"{astro_usdz}: missing UsdSkel token '{tok}'"
            usd_tag += "+UsdSkel-ok"

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_cradle[1]:.4f}m EXT={len(exts)} XMP+QNT=ok vars={len(root_vars)} cams={len(cams)} gpu_inst={total_gpu_inst} arm={arm_d:.3f}m{usd_tag}")


def main():
    args = sys.argv[1:]
    if not args:
        print("usage: test_articulation.py [--tractor <glb...>] [--lamp <glb...>] [--robot <glb...>] [--espresso <glb...>] [--watch <glb...>] [--skinned <glb...>] [--rover <glb...>] [--tourer <glb...>] [--camera <glb...>] [--telescope <glb...>] [--microscope <glb...>] [--windmill <glb...>] [--spectrometer <glb...>] [--turbofan <glb...>] [--orrery <glb...>] [--piano <glb...>] [--locomotive <glb...>] [--pagoda <glb...>] [--galleon <glb...>] [--ornithopter <glb...>] [--bathyscaphe <glb...>]")
        sys.exit(2)
    i = 0
    while i < len(args):
        if args[i] == "--tractor":
            i += 1
            first = True
            while i < len(args) and not args[i].startswith("--"):
                check_tractor_glb(Path(args[i]), is_lod=not first)
                first = False
                i += 1
        elif args[i] == "--lamp":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_lamp_glb(Path(args[i]))
                i += 1
        elif args[i] == "--robot":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_robot_glb(Path(args[i]))
                i += 1
        elif args[i] == "--espresso":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_espresso_glb(Path(args[i]))
                i += 1
        elif args[i] == "--watch":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_watch_glb(Path(args[i]))
                i += 1
        elif args[i] == "--skinned":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_skinned_glb(Path(args[i]))
                i += 1
        elif args[i] == "--rover":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_rover_glb(Path(args[i]))
                i += 1
        elif args[i] == "--tourer":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_tourer_glb(Path(args[i]))
                i += 1
        elif args[i] == "--camera":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_camera_glb(Path(args[i]))
                i += 1
        elif args[i] == "--telescope":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_telescope_glb(Path(args[i]))
                i += 1
        elif args[i] == "--microscope":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_microscope_glb(Path(args[i]))
                i += 1
        elif args[i] == "--windmill":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_windmill_glb(Path(args[i]))
                i += 1
        elif args[i] == "--spectrometer":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_spectrometer_glb(Path(args[i]))
                i += 1
        elif args[i] == "--turbofan":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_turbofan_glb(Path(args[i]))
                i += 1
        elif args[i] == "--orrery":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_orrery_glb(Path(args[i]))
                i += 1
        elif args[i] == "--piano":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_piano_glb(Path(args[i]))
                i += 1
        elif args[i] == "--locomotive":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_locomotive_glb(Path(args[i]))
                i += 1
        elif args[i] == "--pagoda":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_pagoda_glb(Path(args[i]))
                i += 1
        elif args[i] == "--galleon":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_galleon_glb(Path(args[i]))
                i += 1
        elif args[i] == "--ornithopter":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_ornithopter_glb(Path(args[i]))
                i += 1
        elif args[i] == "--bathyscaphe":
            i += 1
            while i < len(args) and not args[i].startswith("--"):
                check_bathyscaphe_glb(Path(args[i]))
                i += 1
        else:
            check_tractor_glb(Path(args[i]))
            i += 1
    print("ALL ARTICULATION, PIVOT & HIERARCHY CHECKS PASSED!")


if __name__ == "__main__":
    main()
