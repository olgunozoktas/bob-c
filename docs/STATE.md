# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (pushed cleanly to `origin/main` under continuous autonomous directive)
- **Active Milestone:** Phase 6 Completed, Verified & Pushed (Burley/GGX Anisotropic Brushed-Metal BRDF, Deterministic Fresnel Crystal-Clear Sapphire Refraction & Shadow Pass-Through, `mat(aniso=, wear=, dirt=, grime=)` Wiring, 13-Tool MCP & NDJSON `audit`, Hero Asset #7 Luxury Chronograph Watch with `clockwork_sweep`, Live Showcase + README/Docs Refresh)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phases 1–5 (`2f8c1c8..f9274c9`)
1. Safe per-component LOD decimation + silhouette/ground-contact preservation + Garland-Heckbert **watertight QEM edge-collapse** (`WT=ok` + UV transfer across LOD0/1/2).
2. Diagnostic render passes (`--mode mask|normal|depth`), deterministic camera override CLI (`--eye`/`--look`/`--fov`/`--ortho`), zero-alpha hidden collider proxies.
3. True glTF 2.0 node hierarchy, local pivots, quaternions & anchors (`pivot`, `parent`, `node_rot`, `anchor`) + hierarchical `import_glb()`.
4. 6.7× Agent-loop latency optimization in `bobc batch` & `bobc mcp` (`2.44 ms` median, `4.0 MB` peak RSS).
5. General concave 2D `polygon(pts, h=, plane=)` extrusion, O(V+T) CSR crease-angle split corner normals (`smooth(deg)`), automatic procedural PBR albedo & normal-map PNG baking into GLB.
6. Spec-compliant glTF 2.0 `animations[]` export (`anim_track`) with automatic `> 120°` rotation subdivision (preserved across LOD0/1/2) + `KHR_materials_clearcoat`, `KHR_materials_transmission`, `KHR_materials_ior` + multi-mode `unwrap("box"|"cyl"|"sphere")`.
7. Energy-conserving dual-lobe clearcoat + aliasing-free procedural 3D fBm bump (`eps*freq == 0.08`) + weathering (`wear`/`dirt`/`grime`/`sheen`) + native `bobc audit` CLI gate + `docs/live_showcase.html`.

### Phase 6 (Current Commit)
8. **Burley/GGX Anisotropic Brushed-Metal BRDF + Deterministic Fresnel Clear-Glass Refraction** (`src/render/pathtrace.c`, `src/lang/eval.c`):
   - Tangent-stretched anisotropic GGX microfacet distribution (`aniso`), wired end-to-end in `mat(aniso=, wear=, dirt=, grime=)` plus `gradient`/`voronoi` shaders.
   - Deterministic Fresnel sky reflection + Snell refraction split on clear refractive glass (`trans > 0.50`), specular-only direct NEE (zero milky diffuse veil), glass shadow-ray pass-through with `has_glass` fast `any_hit` early-out, and transparent glass G-buffer for noise-free A-Trous denoising behind sapphire watch crystals and pressure gauges.
   - Stochastic single-light indirect NEE sampling on multi-light studio scenes.
9. **13-Tool MCP & Warm Shell NDJSON `audit` Integration** (`src/mcp/mcp_server.c`):
   - Exposed the 0–100 craftsmanship & game-readiness auditor directly in `bobc mcp` (`tools/list` = 13 tools) and `bobc batch` (`5.00 ms` warm audit on a 9,008-tri multi-part animated watch).
10. **Hero Asset #7: Luxury Mechanical Chronograph Watch** (`deliverables/chronograph_watch/chronograph_watch.pipe`, `.glb` + QEM `_LOD1`/`_LOD2`):
    - **100/100 `bobc audit`**, 15 nodes (9 mesh parts + 6 anchors), `aniso=0.78` brushed steel case + concave lugs + oyster bracelet, fluted rose-gold bezel/crown/pushers/12 batons, midnight-blue sunburst dial, 18-tooth involute open-heart balance gear, domed `ior=1.77` sapphire crystal, 10:10 watchmaker pose, and `clockwork_sweep` glTF 2.0 animation (`3ch`).

---

## 2. Deliverables Produced, Audited (`100/100`) & Visually Verified (7 Models)

| Deliverable | Recipe & Exports | Audit / Geometry / Animations / KHR / QEM LOD | Verified Visual Renders |
|---|---|---|---|
| **Photorealistic Tractor (v3)** | `deliverables/tractor/tractor_photoreal.pipe`, `.glb` (1.66 MB) | **100/100**, 17 parts, 36,312 tris, 1 baked `normalTexture`, `KHR_clearcoat+transmission+ior` | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png` |
| **Drivable Animated Game Tractor (v3)** | `deliverables/tractor/tractor_game_realistic.pipe`, `.glb` (487 KB) + QEM `_LOD1/2` | **100/100**, 16 nodes, **`drive_turn` (6ch)**, QEM **8,076 -> 4,816 -> 3,108** (`WT=ok`, `g=7`), KHR=3 | `game_realistic_pbr.png`, `game_realistic_quad.png`, `qem_tractor_lod1/2_pbr.png` |
| **Stylized Strategy Tractor** | `deliverables/tractor/tractor_game_stylized.pipe`, `.glb` (217 KB) + QEM `_LOD1/2` | **100/100**, 6 parts, QEM **4,608 -> 2,562 -> 1,548** (`LOD1/2 WT=ok`) | `game_stylized_pbr.png`, `game_stylized_iso_128px/64px.png` |
| **Articulated Metal Desk Lamp** | `deliverables/desk_lamp/desk_lamp.pipe`, `.glb` (254 KB) + QEM `_LOD1/2` | **100/100**, 8 nodes, QEM **6,640 -> 3,320 -> 1,656** (`WT=ok`, `g=3`), `KHR_clearcoat` | `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `qem_lamp_lod2_pbr.png` |
| **5-Axis Animated Robot Arm** | `deliverables/robot_arm/robot_arm.pipe`, `.glb` (318 KB) + QEM `_LOD1/2` | **100/100**, 12 nodes, **`pick_and_place` (6ch)**, QEM **4,564 -> 2,318 -> 1,212** (`WT=ok`, `g=1`), 2 `normalTexture`s + `KHR_clearcoat` | `robot_arm_studio_pbr.png`, `robot_arm_macro_wrist.png`, `qem_robot_lod1_pbr.png` |
| **Photoreal Italian E61 Espresso Machine** | `deliverables/espresso_machine/espresso_machine.pipe`, `.glb` (862 KB) + QEM `_LOD1/2` | **100/100**, 17 nodes, **`brew_cycle` (3ch)**, QEM **11,496 -> 5,816 -> 2,976** (`WT=ok`), 4+ baked wood/bump textures + KHR=3 | `espresso_studio_pbr.png`, `espresso_macro_e61.png` (crystal-clear gauges!), `espresso_quad.png` |
| **Luxury Chronograph Watch** | `deliverables/chronograph_watch/chronograph_watch.pipe`, `.glb` (515 KB) + QEM `_LOD1/2` | **100/100**, 15 nodes, **`clockwork_sweep` (3ch)**, QEM **9,008 -> 4,812 -> 2,760** (`WT=ok`), `aniso=0.78`, sapphire `ior=1.77` KHR=3 | `watch_studio_pbr.png`, `watch_macro_dial.png` |

---

## 3. Verified Commands & Exact Results

```bash
ctest --preset release --output-on-failure         # 2/2 Passed (0.27s)
ctest --preset release-static --output-on-failure  # 2/2 Passed (0.53s)
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (0.90s, ASan+LSan+UBSan clean)
bash tools/build_wasm.sh                           # docs/bobc_scalar.wasm (480K, 0 v128), bobc_simd128.wasm (476K)
python3 tests/test_lod_regression.py               # 100% PASS
python3 tests/test_articulation.py ...             # 15/15 GLBs PASS (tractor, lamp, robot, espresso, watch LOD0/1/2)
python3 tools/bench_agent_workflow.py ./build/release/bobc
# -> cold_cli:          median=5.55ms  p95=6.47ms  rss=13.9MB  valid=100.0%
# -> warm_batch_ndjson: median=2.44ms  p95=3.42ms  rss= 4.0MB  valid=100.0% (2.27x vs CLI)
# -> persistent_mcp:    median=2.57ms  p95=3.00ms  rss= 4.0MB  valid=100.0% (2.16x vs CLI)
# -> 3x Determinism:    100% byte-identical across all 7 deliverables
```

---

## 4. Next Autonomous Phase (Phase 7 — Starting Now)
1. **Spec-Compliant glTF 2.0 Skinned Mesh & Skeletal Animation Export (`skins[]`, `JOINTS_0`, `WEIGHTS_0`, `inverseBindMatrices`)** + smooth 4-bone Linear Blend Skinning + `rig_clip(rig, "walk"|"run"|"wave"|"idle", clip=, duration=)` exporting full bone animation clips (preserved across QEM LOD0/1/2!).
2. **Engine-Exact `TANGENT` (`VEC4`) Attribute Export** on GLB primitives with `normalTexture` for flawless Unity/Unreal/Godot/Blender/Three.js normal mapping.
3. **Hero Asset #8:** Articulated Skinned Biped Explorer / Mecha Character with live `walk_cycle` & `wave_hello` skeletal clips, verified independently in Python raw-GLB skinning matrix math + PBR studio renders + live Three.js showcase!
