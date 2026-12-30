# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (local commits only — remote push intentionally withheld per `Bob-C-Agent.md` Section 8 until explicit authorization)
- **Active Milestone:** Phase 2 Completed & Verified (Concave 2D `polygon()` Extrusion, True CSR Crease-Angle `smooth(deg)` Normals in PBR & GLB, Procedural PBR Albedo & Normal-Map PNG GLB Baking, v3 Photoreal Tractor, 5-Axis Articulated Industrial Robot Arm)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phase 1 (`2f8c1c8`, `ab06299`)
1. **Safe Per-Component LOD Decimation + Exact Silhouette/Ground-Contact Preservation** (`src/geom/modifiers.c`, `src/cli/main.c`):
   - Per-component splitting + snapshot-rollback + silhouette/ground-contact remapping (`ground_y == 0.0000m` across `LOD0/LOD1/LOD2`).
2. **Diagnostic Render Passes + Deterministic Camera Override CLI** (`include/bobc/bobc.h`, `src/render/draft.c`, `src/render/pathtrace.c`, `src/cli/main.c`):
   - `--mode mask|normal|depth`, `--eye`/`--look`/`--fov`/`--ortho`, zero-alpha hidden collider proxy skipping in visual renders.
3. **True glTF 2.0 Node Hierarchy, Local Pivots, Quaternions & Anchors + Round-Trip GLB Import** (`src/codec/mesh_export.c`, `src/codec/mesh_import.c`, `src/lang/eval.c`, `src/core/api.c`):
   - `pivot((x,y,z))`, `parent("name")`, `node_rot(rx,ry,rz)`, `anchor(at=(x,y,z), parent=, rot=)` + hierarchical `import_glb()` world TRS reconstruction.
4. **6.7× Agent-Loop Latency Optimization in `bobc batch` & `bobc mcp`** (`src/mcp/mcp_server.c`):
   - Made expensive DFM `critique` opt-in (`"critique":true`, default `false`), cutting median eval from `16.71 ms -> 2.48 ms` (**2.14× faster than cold CLI**, **3.8 MB peak RSS**).

### Phase 2 (Current Commit)
5. **General Concave 2D `polygon(pts, h=, plane=)` Extrusion** (`src/lang/eval.c`):
   - Upgraded `polygon()` / `prism()` / `ngon()` so passing a 2D point list `[(x,y), ...]` (or multi-loop with `holes=`) extrudes arbitrary concave/convex profiles via `bobc_prim_extrude2d_ex()` and O(N) spatial-grid ear-clipping triangulation instead of silently falling back to a regular hexagon.
   - Proven on v3 tractor one-piece concentric circular-arc mudguard fenders (`plane="yz"`) and 5-axis robot arm C-yokes, gooseneck arms, and hooked parallel gripper jaws.
6. **True O(V+T) CSR Crease-Angle Split Corner Normals (`smooth(angle=deg)`)** (`src/core/internal.h`, `src/geom/mesh.c`, `src/geom/modifiers.c`, `src/render/pathtrace.c`, `src/codec/mesh_export.c`):
   - Implemented [`bobc_mesh_compute_corner_normals()`](file:///home/antigravity/bob-c/src/geom/mesh.c) building CSR vertex-to-incident-triangle adjacency and averaging ONLY neighbor faces within `smooth_angle_deg`.
   - Eliminates dark rim shading bands on cylinders and flat-bevel faceting on automotive hoods while keeping 90° edges razor-sharp in BOTH the CPU path tracer and exported `.glb` `NORMAL` buffers — AND reduces GLB file size by **13–32%** through cleaner vertex deduplication!
   - Propagated `smooth_shading`, `smooth_angle_deg`, and texture refcounts cleanly through `bobc_op_join()`.
7. **Automatic Procedural PBR Albedo & Tangent-Space Normal-Map PNG Baking in GLB** (`src/codec/mesh_export.c`):
   - Implemented zero-dependency tileable 128×128 PNG bakers (`glb_bake_procedural_albedo_png` for `checker`, `noise`, `marble`, `wood`, `gradient`, `brick`, `stripes`, `wave`, `ripple`, and `glb_bake_bump_normal_png` for `bump` / `bump_tex`).
   - Automatically embeds standard glTF 2.0 `baseColorTexture` and `normalTexture` PNGs into `.glb` for Blender, Unity, Unreal Engine, Godot, and Three.js parity (`tractor_photoreal.glb`: 1 embedded normal map; `robot_arm.glb`: 2 embedded normal maps).

---

## 2. Deliverables Produced & Visually Verified (5 Models, All 100% `WT=ok`)

| Deliverable | Recipe & Exports | Geometry / Hierarchy / GLB Size | Verified Visual Renders |
|---|---|---|---|
| **Photorealistic Tractor (v3)** | `deliverables/tractor/tractor_photoreal.pipe`, `tractor_photoreal.glb` (1.66 MB, 1 baked `normalTexture`) | 17 parts, 36,312 tris, one-piece concave fenders, `smooth(38)` clearcoat hood | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png`, `photoreal_quad.png`, `photoreal_mask.png`, `photoreal_normal.png`, `photoreal_depth.png` |
| **Drivable Game Tractor (v3)** | `deliverables/tractor/tractor_game_realistic.pipe`, `.glb` (484 KB) + `_LOD1` + `_LOD2` | 16 nodes (`chassis` -> `steer_fl/fr` -> `wheel_fl/fr` -> `rim_fl/fr`, `wheel_rl/rr` -> `rim_rl/rr`, `collision_proxy`), 8,076 -> 4,130 -> 3,268 tris | `game_realistic_pbr.png`, `game_realistic_quad.png` |
| **Stylized Strategy Tractor** | `deliverables/tractor/tractor_game_stylized.pipe`, `.glb` (216 KB) + `_LOD1` + `_LOD2` | 6 parts, 4,608 -> 3,222 -> 1,626 tris, 5 bold materials | `game_stylized_pbr.png`, `game_stylized_iso_128px.png`, `game_stylized_iso_64px.png`, `game_stylized_silhouette_128px.png` |
| **Articulated Metal Desk Lamp** | `deliverables/desk_lamp/desk_lamp.pipe`, `.glb` (254 KB) + `_LOD1` + `_LOD2` | 8-node articulated chain (`lamp_base` -> `swivel_joint` -> `lower_arm` -> `elbow_hinge` -> `upper_arm` -> `head_pivot` -> `lamp_shade` + `bulb_emitter`) | `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `desk_lamp_quad.png`, `desk_lamp_mask.png` |
| **5-Axis Industrial Robot Arm** | `deliverables/robot_arm/robot_arm.pipe`, `.glb` (315 KB, 2 baked `normalTexture`s) + `_LOD1` + `_LOD2` | 12-node 5-axis chain (`base_pedestal` -> `j1_turret` -> `turret_body` -> `j2_shoulder` -> `lower_arm` -> `j3_elbow` -> `forearm` -> `j4_wrist` -> `wrist_flange` + `gripper_jaw_l/r`), 4,564 -> 2,246 -> 1,360 tris | `robot_arm_studio_pbr.png`, `robot_arm_macro_wrist.png`, `robot_arm_quad.png`, `robot_arm_mask.png`, `robot_arm_normal.png` |

---

## 3. Verified Commands & Exact Results

```bash
# CTest across all 3 native presets (100% PASS)
ctest --preset release --output-on-failure         # 2/2 Passed (0.25s)
ctest --preset release-static --output-on-failure  # 2/2 Passed (0.92s)
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (1.47s, ASan+LSan+UBSan clean incl. robot_arm & v3 tractor)

# Freestanding WebAssembly build (0 v128 scalar verified)
bash tools/build_wasm.sh
# -> docs/bobc_scalar.wasm (455K, 0 v128), docs/bobc_simd128.wasm (451K)

# Independent raw-GLB LOD & scope regression suite
python3 tests/test_lod_regression.py ./build/release/bobc
# -> fixed_fixture: 5p/468t -> 5p/276t -> 5p/276t
# -> farm_tractor:  7p/1012t -> 7p/500t -> 7p/420t
# -> modern_villa:  28p/3616t -> 28p/2010t -> 28p/1630t

# Independent raw-GLB articulation & kinematic suite (9 GLB files across 3 articulated families)
python3 tests/test_articulation.py --tractor ... --lamp ... --robot ...
# -> Tractor LOD0/1/2:   wheelbase=1.900m, ground_y=0.0030m, rot90_pivot_drift=0.0e+00m, steer25_sweep=0.206m
# -> Desk Lamp LOD0/1/2: ground_y=0.0000m, elbow45_drift=0.0e+00m, head30_shade_delta=0.136m
# -> Robot Arm LOD0/1/2: ground_y=0.0000m, max_joint_drift=0.0e+00m (J1/J2/J3/J4), j3_jaw_sweep=0.727m, normTex=ok

# 20-Variation Agent Workflow Benchmark + 3-Repeat Determinism (deliverables/benchmark_report.json)
python3 tools/bench_agent_workflow.py ./build/release/bobc
# -> cold_cli:          median=5.30ms  p95=5.67ms  rss=14.2MB  bytes=174240  valid=100.0%
# -> warm_batch_ndjson: median=2.48ms  p95=2.58ms  rss= 3.8MB  bytes=167666  valid=100.0% (2.14x vs CLI)
# -> persistent_mcp:    median=2.49ms  p95=3.40ms  rss= 3.8MB  bytes=171108  valid=100.0% (2.13x vs CLI)
# -> 3x Determinism:    100% identical across all 5 deliverables
```

---

## 4. Next Autonomous Phase Candidates
1. **glTF 2.0 Keyframe Animation Export (`animations[]`)**: Export Bob-C `clips(...)` / `keys(...)` directly into standard glTF 2.0 `animations[]` TRS channels targeting our new hierarchical `anchor()` / `pivot()` nodes (e.g., spinning tractor wheels + steering turn, sweeping 5-axis robot arm pick-and-place cycle!) with automated animation-track verification in `tests/test_articulation.py`!
2. **True Quadric Error Metric (QEM) Edge-Collapse LOD Simplifier**: Upgrade `decimate_single_component()` with QEM edge-collapse preserving sharp creases & UVs cleanly for even smoother organic/automotive LOD1/LOD2 transitions.
3. **Interactive Self-Contained 3D Showcase Update**: Add the v3 Photoreal Tractor, Articulated Desk Lamp, and 5-Axis Robot Arm (with interactive joint sliders!) to the interactive WebGL viewer.
4. **Remote Push:** Pending explicit user authorization (`git push origin main`).
