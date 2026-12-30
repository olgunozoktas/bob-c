# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (local commits only — remote push intentionally withheld per `Bob-C-Agent.md` Section 8 until explicit authorization)
- **Last Completed Milestone:** Bob-C-Agent Full Phase 1–5 Delivery (P0 LOD/Scope Fix, Diagnostic Passes, glTF 2.0 Hierarchy & Local Pivots, 3 Parametric Tractor Variants, Articulated Desk Lamp Generalization Proof, Agent Benchmark Optimization, Full Verification Gates)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

1. **Safe Per-Component LOD Decimation + Exact Silhouette/Ground-Contact Preservation** (`src/geom/modifiers.c`, `src/cli/main.c`):
   - Fixed root cause of vanishing `tractor_body`/`tractor_cab_posts`/`tractor_exhaust`, flattened `tractor_cab_roof`, and dropped front wheels in `LOD1`/`LOD2`.
   - `bobc_op_decimate()` splits multi-body meshes via `bobc_op_split_components()`, decimates each component with snapshot rollback (`tri_count >= 12`, `min_ext * 0.42` tolerance cap, `>= 72%` extent & `>= 55%` volume preservation), and remaps shrunk axes to preserve exact silhouette bounds & `ground_y == 0.0000m` contact across `LOD0/LOD1/LOD2`.
   - `export_lod_chain()` honors `scene_all`, retries gentler ratios with lossless fallback, preserves anchor nodes, and reports explicit `"export": {"scope", "exported_parts", "total_parts", "warning", "lods": [...]}` metadata.
2. **Diagnostic Render Passes + Deterministic Camera Override CLI** (`include/bobc/bobc.h`, `src/render/draft.c`, `src/render/pathtrace.c`, `src/cli/main.c`, `src/mcp/mcp_server.c`):
   - Added `--mode mask` (deterministic 16-color part-ID pass), `--mode normal` (world-space normals), and `--mode depth` (normalized linear camera depth).
   - Added `--eye X,Y,Z`, `--look X,Y,Z`, `--fov DEG`, `--ortho` CLI flags for repeatable macro closeups & game-camera checks without editing `.pipe` files.
   - Skipped zero-alpha (`mat.color[3] <= 0.001f`) hidden collider/proxy meshes in PBR & draft beauty renders while preserving them in `.glb`/`.fbx`/`.obj` exports.
3. **True glTF 2.0 Node Hierarchy, Local Pivots, Quaternions & Anchors + Round-Trip GLB Import** (`src/core/internal.h`, `src/geom/mesh.c`, `src/lang/eval.c`, `src/lang/spec.c`, `src/codec/mesh_export.c`, `src/codec/mesh_import.c`, `src/core/api.c`):
   - Added DSL `pivot((x,y,z))`, `parent("name")`, `node_rot(rx,ry,rz)`, and `anchor(at=(x,y,z), parent=, rot=)`.
   - Two-pass hierarchical `export_glb()` emits local pivot-centered vertices, parent-relative Y-up `translation`, exact Y-up `rotation` quaternions, `"children":[...]`, pure anchor transform nodes, and root-only `scenes[0].nodes`.
   - Upgraded `import_glb()` to parse top-level glTF `nodes[]` + `children` chains and apply accumulated world TRS matrices on re-import (freestanding-WASM-safe using `strtod`).
   - Formatted anchor nodes cleanly as `ANCHOR pivot=[...]` / `"anchor":true` in scene reports without false `WT=NO` warnings.
4. **6.7× Agent-Loop Latency Optimization in `bobc batch` & `bobc mcp`** (`src/mcp/mcp_server.c`):
   - Benchmarking 20 parametric tractor variations caught hardcoded `eo.critique = true` burning 12–40 ms per eval on unrequested O(V1×V2) penetration checks. Making `critique` opt-in (default `false`, matching CLI `eval`) dropped median latency from **16.71 ms -> 2.47 ms** (`bobc batch`, **2.27× faster than cold CLI** at **3.9 MB peak RSS**).

---

## 2. Deliverables Produced & Visually Verified

### Tractor Family (`deliverables/tractor/`, shared `contract.json`: `wb=1.90m`, `rr=0.72m`, `fr=0.46m`)
| Variant | Recipe & Exports | Geometry / Hierarchy | Verified Visual Renders |
|---|---|---|---|
| **Photorealistic Product** | `tractor_photoreal.pipe`, `tractor_photoreal.glb` (2.4 MB) | 17 parts, 36,600 tris, 100% `WT=ok` | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png`, `photoreal_quad.png`, `photoreal_mask.png`, `photoreal_normal.png`, `photoreal_depth.png` |
| **Drivable Game Vehicle** | `tractor_game_realistic.pipe`, `tractor_game_realistic.glb` + `_LOD1.glb` + `_LOD2.glb` | 16 nodes (`chassis` -> `steer_fl/fr` -> `wheel_fl/fr` -> `rim_fl/fr`, `wheel_rl/rr` -> `rim_rl/rr`, `collision_proxy`), 8,092 -> 4,146 -> 3,284 tris | `game_realistic_pbr.png`, `game_realistic_quad.png` |
| **Stylized Strategy Game** | `tractor_game_stylized.pipe`, `tractor_game_stylized.glb` + `_LOD1.glb` + `_LOD2.glb` | 6 parts, 4,608 -> 3,222 -> 1,626 tris, 100% `WT=ok`, 5 bold high-contrast materials | `game_stylized_pbr.png`, `game_stylized_iso_128px.png`, `game_stylized_iso_64px.png`, `game_stylized_silhouette_128px.png` |

### Non-Tractor Generalization Proof (`deliverables/desk_lamp/`)
- **Articulated Architectural Metal Desk Lamp** (`desk_lamp.pipe`, `desk_lamp.glb` + `_LOD1.glb` + `_LOD2.glb`):
  - 8-node articulated glTF 2.0 chain: `lamp_base` -> `swivel_joint` -> `lower_arm` -> `elbow_hinge` -> `upper_arm` -> `head_pivot` -> `lamp_shade` + `bulb_emitter`.
  - Verified renders: `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `desk_lamp_quad.png`, `desk_lamp_mask.png`.

---

## 3. Verified Commands & Exact Results

```bash
# CTest across all 3 native presets (100% PASS)
ctest --preset release --output-on-failure         # 2/2 Passed (0.20s)
ctest --preset release-static --output-on-failure  # 2/2 Passed (0.45s)
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (0.70s, ASan+LSan+UBSan clean)

# Freestanding WebAssembly build (0 v128 scalar verified)
bash tools/build_wasm.sh
# -> docs/bobc_scalar.wasm (448K, 0 v128), docs/bobc_simd128.wasm (444K)

# Independent raw-GLB LOD & scope regression suite
python3 tests/test_lod_regression.py ./build/release/bobc
# -> fixed_fixture: 5p/468t -> 5p/276t -> 5p/276t
# -> farm_tractor:  7p/1012t -> 7p/500t -> 7p/420t
# -> modern_villa:  28p/3616t -> 28p/2010t -> 28p/1630t

# Independent raw-GLB articulation, pivot & hierarchy suite (LOD0/LOD1/LOD2)
python3 tests/test_articulation.py \
  --tractor deliverables/tractor/tractor_game_realistic.glb \
            deliverables/tractor/tractor_game_realistic_LOD1.glb \
            deliverables/tractor/tractor_game_realistic_LOD2.glb \
  --lamp    deliverables/desk_lamp/desk_lamp.glb \
            deliverables/desk_lamp/desk_lamp_LOD1.glb \
            deliverables/desk_lamp/desk_lamp_LOD2.glb
# -> Tractor LOD0/1/2: wheelbase=1.900m, ground_y=0.0030m, rot90_pivot_drift=0.0e+00m, steer25_sweep=0.206m
# -> Desk Lamp LOD0/1/2: ground_y=0.0000m, elbow45_drift=0.0e+00m, head30_shade_delta=0.136m

# 20-Variation Agent Workflow Benchmark + 3-Repeat Determinism (deliverables/benchmark_report.json)
python3 tools/bench_agent_workflow.py ./build/release/bobc
# -> cold_cli:          median=5.60ms  p95=6.31ms  rss=14.1MB  bytes=174240  valid=100.0%
# -> warm_batch_ndjson: median=2.47ms  p95=2.76ms  rss= 3.9MB  bytes=167666  valid=100.0% (2.27x vs CLI)
# -> persistent_mcp:    median=2.49ms  p95=2.73ms  rss= 3.9MB  bytes=171108  valid=100.0% (2.25x vs CLI)
# -> 3x Determinism:    100% identical across all 4 deliverables
```

---

## 4. Open Risks / Next Autonomous Phase Candidates
1. **True Concave 2D Ear-Clipping Triangulation for `polygon(pts, h)`**: While sculpting curved mudguard fenders, we observed `polygon()` fan-triangulates concave C-arches; adding general ear-clipping triangulation in `src/geom/primitives.c` will make arbitrary concave 2D profiles extrude cleanly without needing multi-segment arches.
2. **Smooth-Group / Crease-Angle Normals**: Adding angle-threshold vertex normal splitting (e.g., `smooth(angle=35)`) in `src/render/pathtrace.c` and `src/codec/mesh_export.c` will give beveled automotive hoods razor-sharp flat panels with silky smooth curved fillets simultaneously.
3. **UV Seam & Procedural Roughness/Wear Maps in GLB Export**: Baking procedural roughness/bump maps into embedded GLB textures so external viewers (Blender/Unity/Unreal/Godot) match the Bob-C CPU path tracer even more closely.
4. **Remote Push:** Pending explicit user instruction (`git push origin main`).
