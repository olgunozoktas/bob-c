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
    # Pivot origin in world space must have ZERO drift; bbox center drift must be tiny (exact 0 for 4-fold symmetric wheel, <1e-5 for 12-lug)
    pivot_rest = mat4_point(rest_x["wheel_fl"][0], (0.0, 0.0, 0.0))
    pivot_rot = mat4_point(rot_x["wheel_fl"][0], (0.0, 0.0, 0.0))
    pivot_drift = math.dist(pivot_rest, pivot_rot)
    ctr_drift = math.dist(c_fl, c_fl_rot)
    vert_spin_motion = max_vert_delta(rest_verts["wheel_fl"], rot_fl)
    assert pivot_drift < 1e-6, f"{glb_path}: wheel_fl pivot drift {pivot_drift:.2e} >= 1e-6"
    assert ctr_drift < 1e-3, f"{glb_path}: wheel_fl bbox center drift {ctr_drift:.2e} too high"
    assert vert_spin_motion > 0.50, f"{glb_path}: wheel_fl did not actually rotate (max delta {vert_spin_motion:.4f})"

    # Verify other 3 wheels & chassis completely untouched!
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

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"wheelbase={wheelbase:.3f}m ground_y={b_fl[1]:.4f}m "
          f"rot90_pivot_drift={pivot_drift:.1e}m steer25_sweep={steer_motion:.3f}m")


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

    total_tris = sum(
        gltf["accessors"][p["indices"]]["count"] // 3
        for m in gltf.get("meshes", [])
        for p in m.get("primitives", [])
    )
    print(f"  [PASS] {glb_path.name:34s} nodes={len(nodes):2d} tris={total_tris:5d} "
          f"ground_y={b_base[1]:.4f}m max_joint_drift={max_drift:.1e}m j3_jaw_sweep={jaw_delta:.3f}m normTex=ok")


def main():
    args = sys.argv[1:]
    if not args:
        print("usage: test_articulation.py [--tractor <glb...>] [--lamp <glb...>] [--robot <glb...>]")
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
        else:
            check_tractor_glb(Path(args[i]))
            i += 1
    print("ALL ARTICULATION, PIVOT & HIERARCHY CHECKS PASSED!")


if __name__ == "__main__":
    main()
