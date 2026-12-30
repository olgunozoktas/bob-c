# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (local commits only — remote push intentionally withheld per `Bob-C-Agent.md` Section 8 until explicit authorization)
- **Active Milestone:** Phase 4 Completed & Verified (glTF 2.0 `KHR_materials_clearcoat` / `KHR_materials_transmission` / `KHR_materials_ior` + Multi-Mode `unwrap("box"|"cyl"|"sphere")` & QEM UV Transfer)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phase 1 (`2f8c1c8`, `ab06299`)
1. **Safe Per-Component LOD Decimation + Exact Silhouette/Ground-Contact Preservation** (`src/geom/modifiers.c`, `src/cli/main.c`).
2. **Diagnostic Render Passes (`--mode mask|normal|depth`) + Deterministic Camera Override CLI + Zero-Alpha Hidden Collider Proxies**.
3. **True glTF 2.0 Node Hierarchy, Local Pivots, Quaternions & Anchors + Round-Trip GLB Import**.
4. **6.7× Agent-Loop Latency Optimization in `bobc batch` & `bobc mcp`** (`16.71 ms -> 2.70 ms`, `3.9 MB` RSS).

### Phase 2 (`fa5d8b0`)
5. **General Concave 2D `polygon(pts, h=, plane=)` Extrusion** (`src/lang/eval.c`).
6. **True O(V+T) CSR Crease-Angle Split Corner Normals (`smooth(angle=deg)`)** in BOTH PBR & GLB (`-13%` to `-32%` GLB size).
7. **Automatic Procedural PBR Albedo & Tangent-Space Normal-Map PNG Baking in GLB** (`src/codec/mesh_export.c`).

### Phase 3 (`c3e0760`)
8. **Spec-Compliant glTF 2.0 Keyframe Animation Export (`animations[]`) + `anim_track()` DSL** (`src/core/internal.h`, `src/core/api.c`, `src/lang/eval.c`, `src/codec/mesh_export.c`, `src/cli/main.c`):
   - Auto-subdivides rotation steps `> 120°` for smooth continuous `360°`/`563.5°` spins; preserved across `LOD0/LOD1/LOD2`.
   - Proven on `robot_arm.glb` (`pick_and_place`, 6ch) and `tractor_game_realistic.glb` (`drive_turn`, 6ch).
9. **Watertight Crease-Preserving Garland-Heckbert QEM Edge-Collapse LOD Simplifier** (`src/geom/modifiers.c`):
   - Symmetric 4×4 plane quadrics, boundary & `> 45°` mechanical-crease penalties, strict Link Condition, collinear CSG sliver preservation, normal-flip guard -> **100% `WT=ok`** across `desk_lamp`, `robot_arm`, `tractor_game_realistic`, and `tractor_game_stylized` LOD1/LOD2!

### Phase 4 (Current Commit)
10. **Standard glTF 2.0 `KHR_materials_clearcoat`, `KHR_materials_transmission` & `KHR_materials_ior` Extensions** (`src/codec/mesh_export.c`):
    - Automatically emits `"extensionsUsed":[...]` and per-material `KHR_materials_clearcoat`, `KHR_materials_transmission`, and `KHR_materials_ior` so automotive clearcoat paint & refractive glazing match Bob-C PBR in Blender, Unreal Engine, Unity, Godot, and Three.js (while keeping zero-alpha `collision_proxy` invisible `alphaMode:"BLEND"`).
11. **Multi-Mode UV Unwrapping (`unwrap(mode="box"|"cyl"|"sphere", axis=, scale=)`) + QEM UV Attribute Transfer** (`src/core/internal.h`, `src/geom/modifiers.c`, `src/lang/eval.c`):
    - Dominant-normal tri-planar box projection, cylindrical unwrap around any axis, spherical unwrap, AND linear UV interpolation & preservation across every `decimate_qem_component()` edge collapse!

---

## 2. Deliverables Produced & Visually Verified (5 Models, All 100% `WT=ok`)

| Deliverable | Recipe & Exports | Geometry / Hierarchy / Animations / Extensions / GLB Size | Verified Visual Renders |
|---|---|---|---|
| **Photorealistic Tractor (v3)** | `deliverables/tractor/tractor_photoreal.pipe`, `.glb` (1.66 MB) | 17 parts, 36,312 tris, 1 baked `normalTexture`, `KHR_materials_clearcoat` + `transmission` + `ior` | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png`, `photoreal_quad.png`, `photoreal_mask.png`, `photoreal_normal.png`, `photoreal_depth.png` |
| **Drivable Animated Game Tractor (v3)** | `deliverables/tractor/tractor_game_realistic.pipe`, `.glb` (487 KB) + QEM `_LOD1` + `_LOD2` | 16 nodes, **glTF `drive_turn` (6ch)** across LOD0/1/2, QEM **8,076 -> 4,816 -> 3,108** tris (all `WT=ok`, `g=7`), `KHR_materials_clearcoat` + `transmission` + `ior` | `game_realistic_pbr.png`, `game_realistic_quad.png`, `qem_tractor_lod1_pbr.png`, `qem_tractor_lod2_pbr.png` |
| **Stylized Strategy Tractor** | `deliverables/tractor/tractor_game_stylized.pipe`, `.glb` (217 KB) + QEM `_LOD1` + `_LOD2` | 6 parts, QEM **4,608 -> 2,562 -> 1,548** tris (LOD1/2 `WT=ok`), 5 bold materials | `game_stylized_pbr.png`, `game_stylized_iso_128px.png`, `game_stylized_iso_64px.png`, `game_stylized_silhouette_128px.png` |
| **Articulated Metal Desk Lamp** | `deliverables/desk_lamp/desk_lamp.pipe`, `.glb` (254 KB) + QEM `_LOD1` + `_LOD2` | 8-node articulated chain, QEM **6,640 -> 3,320 -> 1,656** tris (all `WT=ok`, exact `g=3`), `KHR_materials_clearcoat` | `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `desk_lamp_quad.png`, `desk_lamp_mask.png`, `qem_lamp_lod2_pbr.png` |
| **5-Axis Animated Industrial Robot Arm** | `deliverables/robot_arm/robot_arm.pipe`, `.glb` (318 KB) + QEM `_LOD1` + `_LOD2` | 12-node 5-axis chain, **glTF `pick_and_place` (6ch)** across LOD0/1/2, QEM **4,564 -> 2,318 -> 1,212** tris (all `WT=ok`, `g=1`), 2 baked `normalTexture`s + `KHR_materials_clearcoat` | `robot_arm_studio_pbr.png`, `robot_arm_macro_wrist.png`, `robot_arm_quad.png`, `robot_arm_mask.png`, `robot_arm_normal.png`, `qem_robot_lod1_pbr.png` |

---

## 3. Verified Commands & Exact Results

```bash
# CTest across all 3 native presets (100% PASS)
ctest --preset release --output-on-failure         # 2/2 Passed (0.22s)
ctest --preset release-static --output-on-failure  # 2/2 Passed (0.51s)
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (0.96s, ASan+LSan+UBSan clean)

# Freestanding WebAssembly build (0 v128 scalar verified)
bash tools/build_wasm.sh
# -> docs/bobc_scalar.wasm (474K, 0 v128), docs/bobc_simd128.wasm (471K)

# Independent raw-GLB LOD, articulation, animation & KHR extension suites (100% PASS)
python3 tests/test_lod_regression.py
python3 tests/test_articulation.py --tractor ... --lamp ... --robot ...

# 20-Variation Agent Workflow Benchmark + 3-Repeat Determinism (deliverables/benchmark_report.json)
python3 tools/bench_agent_workflow.py ./build/release/bobc
# -> cold_cli:          median=5.58ms  p95=8.08ms  rss=13.9MB  bytes=174240  valid=100.0%
# -> warm_batch_ndjson: median=2.74ms  p95=3.29ms  rss= 3.9MB  bytes=167666  valid=100.0%
# -> persistent_mcp:    median=2.70ms  p95=3.13ms  rss= 3.9MB  bytes=171108  valid=100.0%
# -> 3x Determinism:    100% byte-identical across all 5 deliverables
```

---

## 4. Next Autonomous Phase Candidates
1. **Interactive Self-Contained 3D Showcase & Live glTF Animation Player**: Self-contained HTML viewer loading and playing `drive_turn` & `pick_and_place` with interactive LOD0/1/2 switching.
2. **True PBR Clearcoat Dual-Lobe Specular & Micro-Detail (edge-wear / dirt / scratches) in `pathtrace.c`**: Physical dual-lobe Fresnel clearcoat shading inside Bob-C's CPU path tracer matching `KHR_materials_clearcoat`.
3. **Remote Push:** Pending explicit user authorization (`git push origin main`).
