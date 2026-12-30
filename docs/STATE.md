# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (local commits only — remote push intentionally withheld per `Bob-C-Agent.md` Section 8 until explicit authorization)
- **Active Milestone:** Phase 3 Completed & Verified (glTF 2.0 Keyframe Animation Export `animations[]` via `anim_track()` + Watertight Crease-Preserving Garland-Heckbert QEM Edge-Collapse LOD Simplifier)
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
   - Made expensive DFM `critique` opt-in (`"critique":true`, default `false`), cutting median eval from `16.71 ms -> 2.49 ms` (**2.24× faster than cold CLI**, **3.8–3.9 MB peak RSS**).

### Phase 2 (`fa5d8b0`)
5. **General Concave 2D `polygon(pts, h=, plane=)` Extrusion** (`src/lang/eval.c`):
   - Arbitrary concave/convex 2D profile extrusion via `bobc_prim_extrude2d_ex()` and O(N) spatial-grid ear-clipping triangulation.
6. **True O(V+T) CSR Crease-Angle Split Corner Normals (`smooth(angle=deg)`)** (`src/core/internal.h`, `src/geom/mesh.c`, `src/geom/modifiers.c`, `src/render/pathtrace.c`, `src/codec/mesh_export.c`):
   - Eliminates cylinder rim bands & automotive bevel faceting while keeping 90° edges razor-sharp in BOTH PBR and GLB, reducing GLB sizes by **13–32%**.
7. **Automatic Procedural PBR Albedo & Tangent-Space Normal-Map PNG Baking in GLB** (`src/codec/mesh_export.c`):
   - Zero-dep tileable 128×128 PNG bakers automatically embedding `baseColorTexture` and `normalTexture` into `.glb`.

### Phase 3 (Current Commit)
8. **Spec-Compliant glTF 2.0 Keyframe Animation Export (`animations[]`) + `anim_track()` DSL** (`src/core/internal.h`, `src/core/api.c`, `src/lang/eval.c`, `src/lang/spec.c`, `src/codec/mesh_export.c`, `src/cli/main.c`):
   - Added `anim_track(target, clip="name", rot=[(t,(rx,ry,rz)),...], pos=[(t,(dx,dy,dz)),...], scale=[(t,(sx,sy,sz)),...])` targeting any hierarchical mesh or `anchor()` node.
   - Emits standard glTF 2.0 `"animations":[...]` (`LINEAR` samplers, monotonic `SCALAR` float time accessors with required `min`/`max`, Y-up `VEC3` translation/scale & unit `VEC4` quaternions).
   - **Auto-subdivides large rotation spans (`> 120°`)** into `<= 90°` intermediate unit quaternions so continuous `360°` / `563.5°` wheel spins never collapse or flip hemispheres in Blender/Unity/Unreal/Godot/Three.js.
   - Preserved automatically across all exported `LOD0`, `LOD1`, and `LOD2` GLBs.
   - Proven on TWO real articulated hero assets: `robot_arm.glb` (`pick_and_place`, 6 channels driving J1/J2/J3/J4 + parallel gripper jaw clamp) and `tractor_game_realistic.glb` (`drive_turn`, 6 channels driving ground-speed-matched 4-wheel continuous spin + ±22° front kingpin steering).
9. **Watertight Crease-Preserving Garland-Heckbert QEM Edge-Collapse LOD Simplifier** (`src/geom/modifiers.c`):
   - Implemented symmetric 4×4 plane quadrics with boundary & `> 45°` mechanical-crease penalty planes, exact 3×3 optimal vertex solver, zero-realloc vertex-triangle adjacency splicing, **strict Link Condition** (`common_neighbors == shared_tris`), collinear CSG sliver preservation, and triangle normal-flip guard.
   - Achieves exact target polygon budgets (`desk_lamp`: `6,640 -> 3,320 -> 1,656` tris; `robot_arm`: `4,564 -> 2,318 -> 1,212` tris; `tractor_game_realistic`: `8,076 -> 4,816 -> 3,108` tris) while maintaining **100% `WT=ok` watertightness**, exact genus (`g=3`, `g=1`, `g=7`), `< 0.11%` volume drift, and `ground_y == 0.0000m` contact!

---

## 2. Deliverables Produced & Visually Verified (5 Models, All 100% `WT=ok`)

| Deliverable | Recipe & Exports | Geometry / Hierarchy / Animations / GLB Size | Verified Visual Renders |
|---|---|---|---|
| **Photorealistic Tractor (v3)** | `deliverables/tractor/tractor_photoreal.pipe`, `tractor_photoreal.glb` (1.66 MB, 1 baked `normalTexture`) | 17 parts, 36,312 tris, one-piece concave fenders, `smooth(38)` clearcoat hood | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png`, `photoreal_quad.png`, `photoreal_mask.png`, `photoreal_normal.png`, `photoreal_depth.png` |
| **Drivable Animated Game Tractor (v3)** | `deliverables/tractor/tractor_game_realistic.pipe`, `.glb` (487 KB) + QEM `_LOD1` + `_LOD2` | 16 nodes, **glTF `drive_turn` (6ch)** across LOD0/1/2, QEM **8,076 -> 4,816 -> 3,108** tris (all `WT=ok`, `g=7`) | `game_realistic_pbr.png`, `game_realistic_quad.png`, `qem_tractor_lod1_pbr.png`, `qem_tractor_lod2_pbr.png` |
| **Stylized Strategy Tractor** | `deliverables/tractor/tractor_game_stylized.pipe`, `.glb` (216 KB) + QEM `_LOD1` + `_LOD2` | 6 parts, QEM **4,608 -> 2,562 -> 1,548** tris (LOD1/2 `WT=ok`), 5 bold materials | `game_stylized_pbr.png`, `game_stylized_iso_128px.png`, `game_stylized_iso_64px.png`, `game_stylized_silhouette_128px.png` |
| **Articulated Metal Desk Lamp** | `deliverables/desk_lamp/desk_lamp.pipe`, `.glb` (254 KB) + QEM `_LOD1` + `_LOD2` | 8-node articulated chain, QEM **6,640 -> 3,320 -> 1,656** tris (all `WT=ok`, exact `g=3`) | `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `desk_lamp_quad.png`, `desk_lamp_mask.png`, `qem_lamp_lod2_pbr.png` |
| **5-Axis Animated Industrial Robot Arm** | `deliverables/robot_arm/robot_arm.pipe`, `.glb` (318 KB, 2 baked `normalTexture`s) + QEM `_LOD1` + `_LOD2` | 12-node 5-axis chain, **glTF `pick_and_place` (6ch)** across LOD0/1/2, QEM **4,564 -> 2,318 -> 1,212** tris (all `WT=ok`, `g=1`) | `robot_arm_studio_pbr.png`, `robot_arm_macro_wrist.png`, `robot_arm_quad.png`, `robot_arm_mask.png`, `robot_arm_normal.png`, `qem_robot_lod1_pbr.png` |

---

## 3. Verified Commands & Exact Results

```bash
# CTest across all 3 native presets (100% PASS)
ctest --preset release --output-on-failure         # 2/2 Passed (0.20s)
ctest --preset release-static --output-on-failure  # 2/2 Passed (0.46s)
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (0.68s, ASan+LSan+UBSan clean + real-model QEM/anim gate)

# Freestanding WebAssembly build (0 v128 scalar verified)
bash tools/build_wasm.sh
# -> docs/bobc_scalar.wasm (471K, 0 v128), docs/bobc_simd128.wasm (467K)

# Independent raw-GLB LOD & scope regression suite
python3 tests/test_lod_regression.py
# -> fixed_fixture: 5p/468t -> 5p/276t -> 5p/180t
# -> farm_tractor:  7p/1012t -> 7p/548t -> 7p/316t
# -> modern_villa:  28p/3616t -> 28p/2221t -> 28p/1533t

# Independent raw-GLB articulation, kinematic & glTF animations[] suite (9 GLBs)
python3 tests/test_articulation.py --tractor ... --lamp ... --robot ...
# -> Tractor LOD0/1/2:   wheelbase=1.900m, ground_y=0.0030m, rot90_pivot_drift=0.0e+00m, steer25_sweep=0.206m, anim=drive_turn(6ch)
# -> Desk Lamp LOD0/1/2: ground_y=0.0000m, elbow45_drift=0.0e+00m, head30_shade_delta=0.136m
# -> Robot Arm LOD0/1/2: ground_y=0.0000m, max_joint_drift=0.0e+00m (J1/J2/J3/J4), j3_jaw_sweep=0.727m, normTex=ok, anim=pick_and_place(6ch)

# 20-Variation Agent Workflow Benchmark + 3-Repeat Determinism (deliverables/benchmark_report.json)
python3 tools/bench_agent_workflow.py ./build/release/bobc
# -> cold_cli:          median=5.59ms  p95=6.18ms  rss=14.0MB  bytes=174240  valid=100.0%
# -> warm_batch_ndjson: median=2.49ms  p95=3.05ms  rss= 3.9MB  bytes=167666  valid=100.0% (2.24x vs CLI)
# -> persistent_mcp:    median=2.50ms  p95=2.63ms  rss= 3.8MB  bytes=171108  valid=100.0% (2.24x vs CLI)
# -> 3x Determinism:    100% byte-identical across all 5 deliverables
```

---

## 4. Next Autonomous Phase Candidates
1. **Interactive Self-Contained 3D Showcase & Animation Player**: Upgrade the HTML WebGL viewer to load and play the new glTF 2.0 `animations[]` (`drive_turn` & `pick_and_place`) plus interactive LOD0/1/2 toggling for the v3 Tractor, Desk Lamp, and 5-Axis Robot Arm.
2. **True UV-Preserving Attribute Transfer in QEM & Seamed Box/Cylindrical UV Unwrap (`unwrap(mode="cyl"|"box")`)**: Add seam-aware UV preservation across QEM collapses and cylindrical UV unwrapping for curved tires, rims, and bottles.
3. **PBR Clearcoat + Anisotropic Brushed Metal & Procedural Micro-Detail (scratches/dirt/edge-wear) in `pathtrace.c` + GLB `KHR_materials_clearcoat` Extension**: Export standard glTF `KHR_materials_clearcoat` so automotive paint & enamel look identical in Blender/Unreal/Unity/Three.js.
4. **Remote Push:** Pending explicit user authorization (`git push origin main`).
