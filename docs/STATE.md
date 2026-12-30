# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (pushed cleanly to `origin/main` after user authorization)
- **Active Milestone:** Phase 5 Completed, Verified & Pushed (Dual-Lobe Clearcoat + Aliasing-Free Procedural 3D fBm Bump + Weathering `wear`/`dirt`/`grime`/`sheen`, Photoreal Italian E61 Espresso Machine with `brew_cycle`, Live glTF 2.0 Animation Showcase `docs/live_showcase.html`, Native C23 `bobc audit` Quality Gate)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phases 1–4 (`2f8c1c8`, `ab06299`, `fa5d8b0`, `c3e0760`, `1062ff3`)
1. Safe per-component LOD decimation + silhouette/ground-contact preservation + Garland-Heckbert **watertight QEM edge-collapse** (`WT=ok` + UV transfer across LOD0/1/2).
2. Diagnostic render passes (`--mode mask|normal|depth`), deterministic camera override CLI (`--eye`/`--look`/`--fov`/`--ortho`), zero-alpha hidden collider proxies.
3. True glTF 2.0 node hierarchy, local pivots, quaternions & anchors (`pivot`, `parent`, `node_rot`, `anchor`) + hierarchical `import_glb()`.
4. 6.7× Agent-loop latency optimization in `bobc batch` & `bobc mcp` (`2.47 ms` median, `3.9 MB` peak RSS).
5. General concave 2D `polygon(pts, h=, plane=)` extrusion, O(V+T) CSR crease-angle split corner normals (`smooth(deg)`), automatic procedural PBR albedo & normal-map PNG baking into GLB.
6. Spec-compliant glTF 2.0 `animations[]` export (`anim_track`) with automatic `> 120°` rotation subdivision (preserved across LOD0/1/2) + `KHR_materials_clearcoat`, `KHR_materials_transmission`, `KHR_materials_ior` + multi-mode `unwrap("box"|"cyl"|"sphere")`.

### Phase 5 (Current Commit)
7. **Energy-Conserving Dual-Lobe PBR Clearcoat + Aliasing-Free Procedural 3D fBm Bump + Physical Weathering (`wear`/`dirt`/`grime`/`sheen`) & Full Shader Parity** (`src/render/pathtrace.c`):
   - Dual-lobe Fresnel topcoat attenuation + Smith GGX clearcoat lobe + grazing-angle `sheen`.
   - Scale-invariant procedural 3D fBm micro-grain bump (`eps*freq == 0.08`, zero finite-difference speckle on wood, cast iron, and rubber) + flowing longitudinal `BOBC_SHADER_WOOD` + full `STRIPES`/`WAVE`/`RIPPLE`/`GRADIENT`/`VORONOI` parity.
   - Physical `wear` (bare metal exposure), `dirt` (ground-up dust), and `grime` (recessed oil/soot darkening).
8. **Native C23 Agent-First Asset Quality Gate (`bobc audit`)** (`src/cli/main.c`, `src/lang/spec.c`):
   - Single-command `< 5 ms` automated quality gate checking watertightness, exact ground seating, dangling parents/animations, and polygon/draw-call budgets with a 0–100 craftsmanship score (`--json` or text; exits `0` on PASS, `2` on FAIL). All 6 deliverables pass **100/100**.
9. **Interactive Live glTF 2.0 Animation & QEM LOD Showcase** (`docs/live_showcase.html`, `docs/assets/`):
   - Real-time Three.js `GLTFLoader` + `AnimationMixer` player with timeline scrubbing, LOD0/LOD1/LOD2 live switching, wireframe, and turntable for all hero assets (`pick_and_place`, `drive_turn`, `brew_cycle`).

---

## 2. Deliverables Produced, Audited (`100/100`) & Visually Verified (6 Models)

| Deliverable | Recipe & Exports | Audit / Geometry / Animations / KHR / QEM LOD | Verified Visual Renders |
|---|---|---|---|
| **Photorealistic Tractor (v3)** | `deliverables/tractor/tractor_photoreal.pipe`, `.glb` (1.66 MB) | **100/100**, 17 parts, 36,312 tris, 1 baked `normalTexture`, `KHR_clearcoat+transmission+ior` | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png`, `photoreal_quad/mask/normal/depth.png` |
| **Drivable Animated Game Tractor (v3)** | `deliverables/tractor/tractor_game_realistic.pipe`, `.glb` (487 KB) + QEM `_LOD1/2` | **100/100**, 16 nodes, **`drive_turn` (6ch)**, QEM **8,076 -> 4,816 -> 3,108** (`WT=ok`, `g=7`), KHR=3 | `game_realistic_pbr.png`, `game_realistic_quad.png`, `qem_tractor_lod1/2_pbr.png` |
| **Stylized Strategy Tractor** | `deliverables/tractor/tractor_game_stylized.pipe`, `.glb` (217 KB) + QEM `_LOD1/2` | **100/100**, 6 parts, QEM **4,608 -> 2,562 -> 1,548** (`LOD1/2 WT=ok`) | `game_stylized_pbr.png`, `game_stylized_iso_128px/64px.png`, `game_stylized_silhouette_128px.png` |
| **Articulated Metal Desk Lamp** | `deliverables/desk_lamp/desk_lamp.pipe`, `.glb` (254 KB) + QEM `_LOD1/2` | **100/100**, 8 nodes, QEM **6,640 -> 3,320 -> 1,656** (`WT=ok`, `g=3`), `KHR_clearcoat` | `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `desk_lamp_quad/mask.png`, `qem_lamp_lod2_pbr.png` |
| **5-Axis Animated Robot Arm** | `deliverables/robot_arm/robot_arm.pipe`, `.glb` (318 KB) + QEM `_LOD1/2` | **100/100**, 12 nodes, **`pick_and_place` (6ch)**, QEM **4,564 -> 2,318 -> 1,212** (`WT=ok`, `g=1`), 2 `normalTexture`s + `KHR_clearcoat` | `robot_arm_studio_pbr.png`, `robot_arm_macro_wrist.png`, `robot_arm_quad/mask/normal.png`, `qem_robot_lod1_pbr.png` |
| **Photoreal Italian E61 Espresso Machine** | `deliverables/espresso_machine/espresso_machine.pipe`, `.glb` (862 KB) + QEM `_LOD1/2` | **100/100**, 17 nodes, **`brew_cycle` (3ch)**, QEM **11,496 -> 5,816 -> 2,976** (`WT=ok`), 4+ baked wood/bump textures + KHR=3 | `espresso_studio_pbr.png`, `espresso_macro_e61.png`, `espresso_quad.png` |

---

## 3. Verified Commands & Exact Results

```bash
ctest --preset release --output-on-failure         # 2/2 Passed (0.21s)
ctest --preset release-static --output-on-failure  # 2/2 Passed (0.45s)
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (0.65s, ASan+LSan+UBSan clean)
bash tools/build_wasm.sh                           # docs/bobc_scalar.wasm (477K, 0 v128), bobc_simd128.wasm (473K)
python3 tests/test_lod_regression.py               # 100% PASS
python3 tests/test_articulation.py ...             # 12/12 GLBs PASS (tractor, lamp, robot, espresso LOD0/1/2)
python3 tools/bench_agent_workflow.py ./build/release/bobc
# -> cold_cli:          median=5.24ms  p95=5.51ms  rss=13.9MB  valid=100.0%
# -> warm_batch_ndjson: median=2.47ms  p95=2.65ms  rss= 3.9MB  valid=100.0% (2.12x vs CLI)
# -> persistent_mcp:    median=2.49ms  p95=3.32ms  rss= 3.9MB  valid=100.0% (2.10x vs CLI)
# -> 3x Determinism:    100% byte-identical across all 6 deliverables
```

---

## 4. Next Autonomous Phase Candidates (Phase 6)
1. **Expose `audit` in `bobc mcp` and `bobc batch` + Zero-Alloc Auto-Repair (`bobc audit --fix`)**: Bring the 0–100 craftsmanship auditor into the persistent MCP/NDJSON agent loops (`< 2.5 ms`).
2. **True Procedural Surface Micro-Wear & Anisotropic Brushed-Metal Shading + New Architectural/Mechanical Showcase Asset**.
3. **Update `docs/index.html` and `README.md` with Phase 1–5 live showcase links, renders, and benchmark updates.**
