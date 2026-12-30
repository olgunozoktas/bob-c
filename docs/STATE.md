# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (pushed cleanly to `origin/main` under continuous autonomous directive)
- **Active Milestone:** Phase 12 Completed, Verified & Pushed (8th & 9th Khronos glTF 2.0 Extensions `KHR_materials_volume` Beer-Lambert Volumetric Glass Absorption & `KHR_materials_iridescence` Airy Thin-Film Interference in both glTF Export/Lossless Round-Trip Import and CPU Path Tracer + Hero Asset #13 Trinocular Research Microscope proving ALL 9 Khronos Extensions + `COLOR_0` AO + `cameras[]` + 4ch `microscope_inspect` across Watertight QEM LOD0/1/2)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phases 1–11 (`2f8c1c8..bbe5ac8`)
1. Safe per-component LOD + Garland-Heckbert **watertight QEM edge-collapse** (`WT=ok` + UV, `COLOR_0`, & skinning weight transfer across LOD0/1/2).
2. Diagnostic render passes (`--mode mask|normal|depth`), deterministic camera override CLI (`--eye`/`--look`/`--fov`/`--ortho`), zero-alpha hidden collider proxies.
3. True glTF 2.0 node hierarchy, local pivots, quaternions & anchors (`pivot`, `parent`, `node_rot`, `anchor`) + hierarchical `import_glb()`.
4. 6.7× Agent-loop latency optimization in `bobc batch` & `bobc mcp` (`2.45–2.47 ms` median, `3.9 MB` peak RSS) + 13-tool MCP & NDJSON `audit --fix`.
5. General concave 2D `polygon(pts, h=, plane=)` extrusion, O(V+T) CSR crease-angle split corner normals (`smooth(deg)`), procedural PBR albedo & normal-map PNG baking into GLB.
6. Spec-compliant glTF 2.0 `animations[]` export (`anim_track`) with automatic `> 120°` rotation subdivision + multi-mode `unwrap("box"|"cyl"|"sphere")`.
7. Dual-lobe clearcoat + Burley/GGX anisotropic brushed-metal BRDF (`aniso`) + deterministic Fresnel clear-glass refraction + aliasing-free procedural 3D fBm bump + weathering (`wear`/`dirt`/`grime`/`sheen`).
8. Spec-compliant glTF 2.0 **Skeletal Skinning (`skins[]`, `JOINTS_0`, `WEIGHTS_0`, `inverseBindMatrices`)** + 4-bone smooth LBS + rigid single-bone bindings + `rig_clip()` one-line skeletal animation cycle exporter + orthogonal `TANGENT` `VEC4` export.
9. **Packed glTF 2.0 ORM Weathering Baking** (`metallicRoughnessTexture` + `occlusionTexture` + weathered albedo PNG) + **FNV-1a/memcmp Content-Hash GLB PNG Deduplication** (40–50% smaller multi-part GLBs) + **`bobc audit --fix` / `bobc_scene_autofix()`**.
10. **BVH-Accelerated Deterministic Hemispheric Crevice AO (`bake_ao`) & Composable Linear Vertex Gradient (`vcol_grad`) -> glTF 2.0 `COLOR_0`** exported, losslessly round-tripped, QEM-transferred, and shaded in CPU path tracer & draft renderer.

### Phase 12 (Current Commit)
11. **8th & 9th Khronos glTF 2.0 Extensions: `KHR_materials_volume` & `KHR_materials_iridescence`** (`src/core/internal.h`, `src/geom/mesh.c`, `src/lang/eval.c`, `src/lang/spec.c`, `src/codec/mesh_export.c`, `src/codec/mesh_import.c`):
    - Added `thickness`, `atten_dist`, `atten_color` (`KHR_materials_volume`) and `iridescence`, `irid_ior`, `irid_thickness` (`KHR_materials_iridescence`) to `mat(...)`, exported into glTF 2.0/GLB + `extensionsUsed`, and losslessly round-tripped in `import_glb()`.
12. **Physical Beer-Lambert Volumetric Absorption & Airy Thin-Film Interference BRDF in CPU Path Tracer** (`src/render/pathtrace.c`):
    - Implemented exact freestanding-WASM-compatible Beer-Lambert volumetric depth absorption (`pow(atten_color_lin, path_d / atten_dist)`) on exiting glass rays and physical RGB `(650nm, 510nm, 475nm)` Airy thin-film phase interference across glass reflections, direct Cook-Torrance specular, and metallic bounces.
13. **Hero Asset #13: Precision Trinocular Optical Research Microscope** (`deliverables/research_microscope/research_microscope.pipe`, `.glb` 1.3 MB + QEM `_LOD1` 960 KB + `_LOD2` 740 KB):
    - **100/100 `bobc audit`**, 25 glTF nodes (21 watertight meshes + 3 punctual studio lights + 1 embedded hero camera), **ALL 9 Khronos glTF 2.0 extensions** (4 volumetric Beer-Lambert materials: emerald Abbe condenser, ruby specimen crystal, slide, amber immersion-oil vial; 5 Airy iridescent materials: heat-blued titanium slide clips, 4 multi-coated AR objective lenses, widefield oculars), 8 `COLOR_0` BVH AO meshes, HDR `7.5` Köhler LED, velvet aperture & eyecups (`sheen=0.92`), 4-channel `microscope_inspect` clip, and watertight QEM **19,060 -> 9,810 -> 4,664 tris**.

---

## 2. Deliverables Produced, Audited (`100/100`) & Visually Verified (13 Models)

| Deliverable | Recipe & Exports | Audit / Geometry / Animations / KHR / QEM LOD | Verified Visual Renders |
|---|---|---|---|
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
ctest --preset release --output-on-failure         # 2/2 Passed (incl. Phase 12 Beer-Lambert Volume + Airy Iridescence round-trip test)
ctest --preset release-static --output-on-failure  # 2/2 Passed
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (ASan+LSan+UBSan clean)
bash tools/build_wasm.sh                           # docs/bobc_scalar.wasm (520K, 0 v128 verified!), bobc_simd128.wasm (517K)
python3 tests/test_lod_regression.py               # 100% PASS
python3 tests/test_articulation.py ...             # 33/33 GLBs PASS (all 11 articulated heroes LOD0/1/2, ALL 9 KHR verified!)
python3 tools/bench_agent_workflow.py ./build/release/bobc # 13/13 deliverables 3x byte-identical (mcp 2.45ms / 3.9MB RSS)
```

---

## 4. Next Autonomous Phase (Phase 11 — Ready to Launch)
1. **Engine-Grade Vertex Color (`COLOR_0`) & Ambient Occlusion Vertex Baking (`bake_ao()`)** in C23 (`src/geom/modifiers.c`, `src/codec/mesh_export.c`): compute raytraced/hemispheric crevice ambient occlusion directly onto vertices and export `COLOR_0` into GLB for instant contact darkening in lightweight mobile/WebGL/Godot/Unity shaders without needing extra AO textures!
2. **Hero Asset #12:** Sculpted Architectural / Mechanical Showcase proving vertex AO baking (`COLOR_0`) + full 7-KHR PBR suite!
