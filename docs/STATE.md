# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-31 UTC
- **Branch:** `main` (pushed cleanly to `origin/main` under continuous autonomous directive)
- **Active Milestone:** Phase 15 Completed, Verified & Pushed (Native glTF 2.0 Morph Targets / Blend Shapes `morph_target()` -> `targets[]`, `weights[]`, `extras.targetNames`, `"path":"weights"` SCALAR Animation Channel, QEM LOD Morph Transfer, CPU PBR/Draft Default-Weight Deformation + Hero Asset #16 Cutaway High-Bypass Jet Turbofan Engine proving Morphing Variable-Area Afterburner Nozzle + 720° Fan Spin + ALL 12 glTF 2.0 Extensions + 88× GPU Instances across Watertight QEM LOD0/1/2)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phases 1–14 (`2f8c1c8..dd1f095`)
1. Safe per-component LOD + Garland-Heckbert **watertight QEM edge-collapse** (`WT=ok` + UV, `COLOR_0`, GPU instances, morph targets & skinning weight transfer across LOD0/1/2).
2. Diagnostic render passes (`--mode mask|normal|depth`), deterministic camera override CLI (`--eye`/`--look`/`--fov`/`--ortho`), zero-alpha hidden collider proxies.
3. True glTF 2.0 node hierarchy, local pivots, quaternions & anchors (`pivot`, `parent`, `node_rot`, `anchor`) + hierarchical `import_glb()`.
4. 6.7× Agent-loop latency optimization in `bobc batch` & `bobc mcp` (`2.30–2.54 ms` median, `3.9–4.1 MB` peak RSS) + 13-tool MCP & NDJSON `audit --fix`.
5. General concave 2D `polygon(pts, h=, plane=)` extrusion, O(V+T) CSR crease-angle split corner normals (`smooth(deg)`), procedural PBR albedo & normal-map PNG baking into GLB.
6. Spec-compliant glTF 2.0 `animations[]` export (`anim_track`) with automatic `> 120°` rotation subdivision + multi-mode `unwrap("box"|"cyl"|"sphere")`.
7. Dual-lobe clearcoat + Burley/GGX anisotropic brushed-metal BRDF (`aniso`) + deterministic Fresnel clear-glass refraction + aliasing-free procedural 3D fBm bump + weathering (`wear`/`dirt`/`grime`/`sheen`).
8. Spec-compliant glTF 2.0 **Skeletal Skinning (`skins[]`, `JOINTS_0`, `WEIGHTS_0`, `inverseBindMatrices`)** + 4-bone smooth LBS + rigid single-bone bindings + `rig_clip()` one-line skeletal animation cycle exporter + orthogonal `TANGENT` `VEC4` export.
9. **Packed glTF 2.0 ORM Weathering Baking** (`metallicRoughnessTexture` + `occlusionTexture` + weathered albedo PNG) + **FNV-1a/memcmp Content-Hash GLB PNG Deduplication** (40–50% smaller multi-part GLBs) + **`bobc audit --fix` / `bobc_scene_autofix()`**.
10. **BVH-Accelerated Deterministic Hemispheric Crevice AO (`bake_ao`) & Composable Linear Vertex Gradient (`vcol_grad`) -> glTF 2.0 `COLOR_0`** exported, losslessly round-tripped, QEM-transferred, and shaded in CPU path tracer & draft renderer.
11. **8th & 9th Khronos glTF 2.0 Extensions (`KHR_materials_volume` & `KHR_materials_iridescence`)**: physical Beer-Lambert volumetric glass absorption & Airy thin-film optical interference in CPU Path Tracer + lossless `import_glb()` round-trip.
12. **10th glTF 2.0 Extension (`EXT_mesh_gpu_instancing`)**: hardware GPU instancing + biome surface scatter (`gpu_scatter` & `gpu_instances`), QEM LOD instance preservation, and CPU Path Tracer / Draft instanced rendering.
13. **11th & 12th Khronos glTF 2.0 Extensions (`KHR_materials_dispersion` & `KHR_materials_specular`) + Lossless `EXT_mesh_gpu_instancing` Round-Trip**: unbiased spectral RGB Abbe chromatic dispersion (`656nm`/`587nm`/`486nm`) + tinted dielectric Fresnel reflectance in CPU path tracer + full lossless GLB round-trip.

### Phase 15 (Current Commit)
14. **Native glTF 2.0 Morph Targets / Blend Shapes & `"weights"` Animation Channel** (`src/core/internal.h`, `src/core/api.c`, `src/cli/main.c`, `src/geom/mesh.c`, `src/geom/modifiers.c`, `src/lang/eval.c`, `src/lang/spec.c`, `src/codec/mesh_export.c`, `src/render/pathtrace.c`, `src/render/draft.c`):
    - Added `bobc_morph_target_t` per-mesh blend shape storage (`morph_target(target, name=, weight=)` / `blend_shape(...)`, up to 16 targets per mesh), linear 3×3 delta transformation across `move`/`rot`/`scale`/`mirror`, and variable-stride `BOBC_ANIM_PATH_WEIGHTS` animation tracks (`anim_track(..., weights=[(t, [w0, w1]), ...])`).
    - Exported spec-compliant glTF 2.0 `primitives[0].targets[]` (`POSITION` `VEC3` delta accessors with exact `min`/`max`), `mesh.weights[]`, `mesh.extras.targetNames[]`, and `"path":"weights"` `SCALAR` animation output accessors (`count = keyframes * morph_count`).
    - Interpolated & preserved morph target deltas across Garland-Heckbert QEM `decimate` edge collapses, `split_components`, and `join` so LOD0 -> LOD1 -> LOD2 keep full morph animations intact!
    - Applied active `default_weight` morph deformation in both CPU PBR Path Tracer (with recomputed deformed smooth normals) and Draft rasterizer (100% freestanding-WASM compatible!).
15. **Hero Asset #16: Cutaway High-Bypass Jet Turbofan Engine** (`deliverables/jet_turbofan/jet_turbofan.pipe`, `.glb` 718 KB + QEM `_LOD1` 568 KB + `_LOD2` 431 KB):
    - **100/100 `bobc audit`**, 26 glTF nodes (21 watertight parts + 4 studio lights + 1 embedded camera), **ALL 12 official glTF 2.0 extensions + Morph Targets + `"weights"` animation in ONE GLB**, **88 hardware GPU instances** (`64` hex flange bolts + `24` radially aligned bypass stator vanes), variable-area afterburner exhaust nozzle with 2 live blend shapes (`afterburner_open`, `thrust_vector_up`) + 720° 20-blade titanium `fan_rotor` spin in `turbofan_spool`, iridescent heat-blued Inconel combustor & molten plasma core, volumetric sapphire hydraulic sight-glasses, and watertight QEM **13,488 -> 8,136 -> 4,934 tris** preserving BOTH morph targets (`d=0.078m/0.042m`) and all 88 GPU instances across LOD0/1/2!

---

## 2. Deliverables Produced, Audited (`100/100`) & Visually Verified (16 Models)

| Deliverable | Recipe & Exports | Audit / Geometry / Animations / KHR / QEM LOD | Verified Visual Renders |
|---|---|---|---|
| **Cutaway High-Bypass Jet Turbofan** | `deliverables/jet_turbofan/jet_turbofan.pipe`, `.glb` (718 KB) + QEM `_LOD1/2` | **100/100**, 26 nodes, **Morph Targets (2) + `"weights"` anim + ALL 12 EXT (`gpu_inst=88`) + `COLOR_0` + `cameras[]`**, **`turbofan_spool` (2ch)**, QEM **13,488 -> 8,136 -> 4,934** | `turbofan_studio_pbr.png`, `turbofan_macro_core.png` |
| **Brass Optical Prism Spectrometer** | `deliverables/optical_spectrometer/optical_spectrometer.pipe`, `.glb` (842 KB) + QEM `_LOD1/2` | **100/100**, 24 nodes, **ALL 12 EXT (`dispersion=3`, `specular=4`, `gpu_inst=108` + Volume + Iridescence) + `COLOR_0` + `cameras[]`**, **`spectrometer_sweep` (3ch)**, QEM **5,744 -> 2,944 -> 1,546** | `spectrometer_studio_pbr.png`, `spectrometer_macro_prism.png` |
| **Alpine Windmill & Forest Diorama** | `deliverables/alpine_windmill/alpine_windmill.pipe`, `.glb` (1.4 MB) + QEM `_LOD1/2` | **100/100**, 21 nodes, **ALL 10 EXT (`EXT_mesh_gpu_instancing` 94× + Volume + Iridescence) + `COLOR_0` + `cameras[]`**, **`windmill_breeze` (360°)**, QEM **5,864 -> 3,594 -> 2,458** | `windmill_studio_pbr.png`, `windmill_macro_sails.png` |
| **Trinocular Research Microscope** | `deliverables/research_microscope/research_microscope.pipe`, `.glb` (1.3 MB) + QEM `_LOD1/2` | **100/100**, 25 nodes, **ALL 9 KHR (`vol=4`, `irid=5`) + `COLOR_0` AO + `cameras[]`**, **`microscope_inspect` (4ch)**, QEM **19,060 -> 9,810 -> 4,664** | `microscope_studio_pbr.png`, `microscope_macro_optics.png` |
| **Brass Equatorial Telescope** | `deliverables/brass_telescope/brass_telescope.pipe`, `.glb` (2.2 MB) + QEM `_LOD1/2` | **100/100**, 26 nodes, **`COLOR_0` AO (`0.08..0.99` on 12m) + ALL 7 KHR + `cameras[]`**, **`telescope_slew` (4ch)**, QEM **19,280 -> 9,958 -> 4,740** | `telescope_studio_pbr.png`, `telescope_macro_mount.png` |
| **Vintage Rangefinder Camera** | `deliverables/vintage_camera/vintage_camera.pipe`, `.glb` (963 KB) + QEM `_LOD1/2` | **100/100**, 19 nodes, **ALL 7 KHR + `cameras[]` + ORM**, **`camera_shutter` (4ch)** advance lever/dial/focus/rewind, `ground_z=0.0000m`, QEM LOD0/1/2 | `camera_studio_pbr.png`, `camera_macro_lens.png` |
| **Grand Tourer Supercar** | `deliverables/grand_tourer/grand_tourer.pipe`, `.glb` (1.3 MB) + QEM `_LOD1/2` | **100/100**, 29 nodes, **6 KHR + `cameras[]` + ORM**, **`tourer_showcase` (8ch)** scissor doors + steer + 4-wheel spin, `ground_z=0.0000m` | `tourer_studio_pbr.png`, `tourer_macro_wheel.png` |
| **6×6 Mars Expedition Rover** | `deliverables/expedition_rover/expedition_rover.pipe`, `.glb` (3.1 MB) + QEM `_LOD1/2` | **100/100**, 36 nodes (5 anchors), **`rover_traverse` (12ch)**, **20 ORM + PNG dedup + 14 `TANGENT`**, `ground_z=0.0000m` | `rover_studio_pbr.png`, `rover_macro_mastcam.png`, `rover_quad.png` |
| **Skinned EVA Astronaut Explorer** | `deliverables/astronaut_explorer/astronaut_explorer.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 27 nodes (17 joints), **`skins[]` + `TANGENT` + ORM**, **`walk_cycle` + `wave_hello`**, QEM **26,136 -> 13,074 -> 6,546** | `astronaut_studio_pbr.png`, `astronaut_macro_visor.png`, `astronaut_quad.png` |
| **Luxury Chronograph Watch** | `deliverables/chronograph_watch/chronograph_watch.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 15 nodes, **`clockwork_sweep` (3ch)**, QEM **9,008 -> 4,812 -> 2,760**, `aniso=0.78`, sapphire `ior=1.77` | `watch_studio_pbr.png`, `watch_macro_dial.png` |
| **Photoreal Italian E61 Espresso Machine** | `deliverables/espresso_machine/espresso_machine.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 17 nodes, **`brew_cycle` (3ch)**, QEM **11,496 -> 5,816 -> 2,976**, baked albedo/normal + `TANGENT` | `espresso_studio_pbr.png`, `espresso_macro_e61.png`, `espresso_quad.png` |
| **5-Axis Animated Robot Arm** | `deliverables/robot_arm/robot_arm.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 12 nodes, **`pick_and_place` (6ch)**, QEM **4,564 -> 2,318 -> 1,212**, 2 `normalTexture`s + `TANGENT` | `robot_arm_studio_pbr.png`, `robot_arm_macro_wrist.png`, `qem_robot_lod1_pbr.png` |
| **Photorealistic Tractor (v3)** | `deliverables/tractor/tractor_photoreal.pipe`, `.glb` | **100/100**, 17 parts, 36,312 tris, `ORM` + `normalTexture` + `TANGENT`, `KHR_clearcoat+transmission+ior` | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png` |
| **Drivable Animated Game Tractor (v3)** | `deliverables/tractor/tractor_game_realistic.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 16 nodes, **`drive_turn` (6ch)**, QEM **8,076 -> 4,816 -> 3,108** | `game_realistic_pbr.png`, `game_realistic_quad.png`, `qem_tractor_lod1/2_pbr.png` |
| **Stylized Strategy Tractor** | `deliverables/tractor/tractor_game_stylized.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 6 parts, QEM **4,608 -> 2,562 -> 1,548** | `game_stylized_pbr.png`, `game_stylized_iso_128px/64px.png` |
| **Articulated Metal Desk Lamp** | `deliverables/desk_lamp/desk_lamp.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 8 nodes, QEM **6,640 -> 3,320 -> 1,656**, `KHR_clearcoat` | `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `qem_lamp_lod2_pbr.png` |

---

## 3. Verified Commands & Exact Results

```bash
ctest --preset release --output-on-failure         # 2/2 Passed (incl. Phase 15 Morph Targets + weights anim + QEM preservation test)
ctest --preset release-static --output-on-failure  # 2/2 Passed
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (ASan+LSan+UBSan clean + ASan jet_turbofan LOD export clean)
bash tools/build_wasm.sh                           # docs/bobc_scalar.wasm (548K, 0 v128 verified!), bobc_simd128.wasm (542K)
python3 tests/test_lod_regression.py               # 100% PASS
python3 tests/test_articulation.py ...             # 42/42 GLBs PASS (all 14 articulated heroes LOD0/1/2, Morph Targets + ALL 12 glTF extensions!)
python3 tools/bench_agent_workflow.py ./build/release/bobc # 16/16 deliverables 3x byte-identical (batch 2.51ms / 4.1MB RSS, mcp 2.54ms / 4.0MB RSS)
```

---

## 4. Next Autonomous Phase (Phase 16 — Launching Next)
1. **Lossless Morph Target `import_glb()` Round-Trip + 13th & 14th glTF 2.0 Extensions (`KHR_texture_transform` UV tiling/offset/rotation + `KHR_materials_unlit` cel/emissive/hologram surfaces)** in C23 (`src/core/internal.h`, `src/geom/mesh.c`, `src/lang/eval.c`, `src/codec/mesh_export.c`, `src/codec/mesh_import.c`, `src/render/pathtrace.c`).
2. **Hero Asset #17:** Brass Celestial Orrery / Holographic Planetarium (proving ALL 14 glTF 2.0 extensions + Morph Targets + GPU-instanced starfield/gear teeth + multi-planet orbital `animations[]`!).
