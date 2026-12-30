# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (pushed cleanly to `origin/main` under continuous autonomous directive)
- **Active Milestone:** Phase 7 Completed, Verified & Pushed (Spec-Compliant glTF 2.0 Skeletal Skinning `skins[]` + `JOINTS_0`/`WEIGHTS_0`/`inverseBindMatrices`, Smooth 4-Bone LBS + QEM Skinning Transfer, `rig_clip()` Skeletal Cycle Exporter, Lengyel/MikkTSpace `TANGENT` `VEC4` Attribute Export, Hero Asset #8 Skinned EVA Astronaut Explorer with `walk_cycle` & `wave_hello`, Multi-Clip Live Showcase)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phases 1–6 (`2f8c1c8..9dc314f`)
1. Safe per-component LOD + Garland-Heckbert **watertight QEM edge-collapse** (`WT=ok` + UV & skinning weight transfer across LOD0/1/2).
2. Diagnostic render passes (`--mode mask|normal|depth`), deterministic camera override CLI (`--eye`/`--look`/`--fov`/`--ortho`), zero-alpha hidden collider proxies.
3. True glTF 2.0 node hierarchy, local pivots, quaternions & anchors (`pivot`, `parent`, `node_rot`, `anchor`) + hierarchical `import_glb()`.
4. 6.7× Agent-loop latency optimization in `bobc batch` & `bobc mcp` (`2.44 ms` median, `4.0 MB` peak RSS) + 13-tool MCP & NDJSON `audit`.
5. General concave 2D `polygon(pts, h=, plane=)` extrusion, O(V+T) CSR crease-angle split corner normals (`smooth(deg)`), procedural PBR albedo & normal-map PNG baking into GLB.
6. Spec-compliant glTF 2.0 `animations[]` export (`anim_track`) with automatic `> 120°` rotation subdivision + `KHR_materials_clearcoat`, `KHR_materials_transmission`, `KHR_materials_ior` + multi-mode `unwrap("box"|"cyl"|"sphere")`.
7. Dual-lobe clearcoat + Burley/GGX anisotropic brushed-metal BRDF (`aniso`) + deterministic Fresnel clear-glass refraction + aliasing-free procedural 3D fBm bump + weathering (`wear`/`dirt`/`grime`/`sheen`) + `docs/live_showcase.html`.

### Phase 7 (Current Commit)
8. **Spec-Compliant glTF 2.0 Skeletal Skinning (`skins[]`, `JOINTS_0`, `WEIGHTS_0`, `inverseBindMatrices`) & Hierarchical 4-Bone LBS** (`src/anim/anim.c`, `src/geom/modifiers.c`, `src/codec/mesh_export.c`):
   - Upgraded `bobc_rig_solve_fk()` to true hierarchical 3×3 world rotation matrices (`posed_mat[9]`) and `bobc_rig_bind_mesh()` to smooth top-4 inverse-distance heat weights (`1/(d^2+eps)^3`, pruned & normalized to `1.0`) with rest-pose preservation for GPU skinning and rigid single-bone bindings (`bind(rig, "head")`).
   - Preserves skeletal skinning weights & rigid single-bone bindings across single- and multi-component QEM LOD decimation (`LOD0/LOD1/LOD2`).
   - Exports full glTF 2.0 joint node trees, column-major `MAT4` `inverseBindMatrices` (`rest_err = 1.5e-7 m`), `JOINTS_0` (`u16` VEC4), `WEIGHTS_0` (`f32` VEC4), and `"skins":[...]`, plus bone-node animation target resolution in `mesh_export.c` and `bobc audit` (CLI + MCP).
9. **One-Line Skeletal Cycle Exporter `rig_clip()`** (`src/lang/eval.c`, `src/lang/spec.c`):
   - `rig_clip(rig, "walk"|"run"|"wave"|"idle"|"flap", clip=, duration=, samples=, style=)` exports full multi-bone periodic skeletal animation clips directly into glTF 2.0 `animations[]`.
10. **Engine-Exact `TANGENT` (`VEC4` Lengyel/MikkTSpace Ortho-Basis) GLB Export** (`src/codec/mesh_export.c`):
    - Automatically computes and exports unit-length, normal-orthogonal `TANGENT` `VEC4` (with `±1` bitangent handedness) on every primitive with a `normalTexture` for exact normal mapping in Unity, Unreal Engine, Godot, Blender, and Three.js.
11. **Hero Asset #8: Skinned & Animated EVA Astronaut Explorer** (`deliverables/astronaut_explorer/astronaut_explorer.pipe`, `.glb` + QEM `_LOD1`/`_LOD2`):
    - **100/100 `bobc audit`**, 27 glTF nodes (10 skinned meshes + 17 biped joints), woven suit with baked `normalTexture` + `TANGENT`, dark anodized visor bezel + 24K gold reflective visor, PLSS backpack, glowing HUD, dual embedded skeletal clips (`walk_cycle` + `wave_hello`) playable live with multi-clip switcher in `docs/live_showcase.html`.

---

## 2. Deliverables Produced, Audited (`100/100`) & Visually Verified (8 Models)

| Deliverable | Recipe & Exports | Audit / Geometry / Animations / KHR / QEM LOD | Verified Visual Renders |
|---|---|---|---|
| **Skinned EVA Astronaut Explorer** | `deliverables/astronaut_explorer/astronaut_explorer.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 27 nodes (17 joints), **`skins[]` + `TANGENT`**, **`walk_cycle` + `wave_hello`**, QEM **26,136 -> 13,074 -> 6,546** (`rest_err=1.5e-7m`, `stride=0.456m`, `wave=0.871m`) | `astronaut_studio_pbr.png`, `astronaut_macro_visor.png`, `astronaut_quad.png` |
| **Luxury Chronograph Watch** | `deliverables/chronograph_watch/chronograph_watch.pipe`, `.glb` (515 KB) + QEM `_LOD1/2` | **100/100**, 15 nodes, **`clockwork_sweep` (3ch)**, QEM **9,008 -> 4,812 -> 2,760** (`WT=ok`), `aniso=0.78`, sapphire `ior=1.77` KHR=3 | `watch_studio_pbr.png`, `watch_macro_dial.png` |
| **Photoreal Italian E61 Espresso Machine** | `deliverables/espresso_machine/espresso_machine.pipe`, `.glb` (862 KB) + QEM `_LOD1/2` | **100/100**, 17 nodes, **`brew_cycle` (3ch)**, QEM **11,496 -> 5,816 -> 2,976** (`WT=ok`), 4+ baked textures + `TANGENT` + KHR=3 | `espresso_studio_pbr.png`, `espresso_macro_e61.png`, `espresso_quad.png` |
| **5-Axis Animated Robot Arm** | `deliverables/robot_arm/robot_arm.pipe`, `.glb` (318 KB) + QEM `_LOD1/2` | **100/100**, 12 nodes, **`pick_and_place` (6ch)**, QEM **4,564 -> 2,318 -> 1,212** (`WT=ok`, `g=1`), 2 `normalTexture`s + `TANGENT` + `KHR_clearcoat` | `robot_arm_studio_pbr.png`, `robot_arm_macro_wrist.png`, `qem_robot_lod1_pbr.png` |
| **Photorealistic Tractor (v3)** | `deliverables/tractor/tractor_photoreal.pipe`, `.glb` (1.66 MB) | **100/100**, 17 parts, 36,312 tris, `normalTexture` + `TANGENT`, `KHR_clearcoat+transmission+ior` | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png` |
| **Drivable Animated Game Tractor (v3)** | `deliverables/tractor/tractor_game_realistic.pipe`, `.glb` (487 KB) + QEM `_LOD1/2` | **100/100**, 16 nodes, **`drive_turn` (6ch)**, QEM **8,076 -> 4,816 -> 3,108** (`WT=ok`, `g=7`), KHR=3 | `game_realistic_pbr.png`, `game_realistic_quad.png`, `qem_tractor_lod1/2_pbr.png` |
| **Stylized Strategy Tractor** | `deliverables/tractor/tractor_game_stylized.pipe`, `.glb` (217 KB) + QEM `_LOD1/2` | **100/100**, 6 parts, QEM **4,608 -> 2,562 -> 1,548** (`LOD1/2 WT=ok`) | `game_stylized_pbr.png`, `game_stylized_iso_128px/64px.png` |
| **Articulated Metal Desk Lamp** | `deliverables/desk_lamp/desk_lamp.pipe`, `.glb` (254 KB) + QEM `_LOD1/2` | **100/100**, 8 nodes, QEM **6,640 -> 3,320 -> 1,656** (`WT=ok`, `g=3`), `KHR_clearcoat` | `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `qem_lamp_lod2_pbr.png` |

---

## 3. Verified Commands & Exact Results

```bash
ctest --preset release --output-on-failure         # 2/2 Passed (incl. Phase 7 skins[] + TANGENT unit test)
ctest --preset release-static --output-on-failure  # 2/2 Passed
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (ASan+LSan+UBSan clean)
bash tools/build_wasm.sh                           # docs/bobc_scalar.wasm (0 v128 verified!), bobc_simd128.wasm
python3 tests/test_lod_regression.py               # 100% PASS
python3 tests/test_articulation.py ...             # 18/18 GLBs PASS (tractor, lamp, robot, espresso, watch, skinned astronaut LOD0/1/2)
python3 tools/bench_agent_workflow.py ./build/release/bobc # 8/8 deliverables 3x byte-identical
```

---

## 4. Next Autonomous Phase (Phase 8 — Starting Now)
1. **Procedural PBR Weathering ORM Texture Baking (`metallicRoughnessTexture` + `occlusionTexture` + weathered albedo PNGs)** into GLB whenever `wear`/`dirt`/`grime` are set, achieving 100% visual parity between Bob-C CPU path tracer and Unity/Unreal/Godot/Blender/Three.js!
2. **Automated Repair & Auto-Grounding (`bobc audit --fix --out fixed.glb`)** in CLI + MCP/batch: one-command auto-repair of open meshes + auto-seating `ground_z == 0.0000m`!
3. **Hero Asset #9:** Heavy Weathered Off-Road Expedition / Relic Mechanical Asset proving baked ORM `metallicRoughnessTexture` + `occlusionTexture` + `TANGENT` + `KHR_materials_*` + `bobc audit --fix`!
