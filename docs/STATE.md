# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-31 UTC
- **Branch:** `main` (pushed cleanly to `origin/main` under continuous autonomous directive)
- **Active Milestone:** Phase 21 Completed, Verified & Pushed (17th Official Khronos glTF 2.0 Extension `KHR_mesh_quantization` Compact Game-Engine Vertex Quantization + `extensionsRequired` + Lossless `import_glb()` Decode + Zero-FFmpeg Articulated Keyframe Animation Video & GIF Renderer `--anim-clip`/`--animate` in CPU PBR & Draft + Hero Asset #22 Renaissance Da Vinci Mechanical Ornithopter)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phases 1–20 (`2f8c1c8..db68435`)
1. Safe per-component LOD + Garland-Heckbert **watertight QEM edge-collapse** (`WT=ok` + UV, `COLOR_0`, GPU instances, morph targets, skinning weights & material variants transfer across LOD0/1/2).
2. Diagnostic render passes (`--mode mask|normal|depth`), deterministic camera override CLI (`--eye`/`--look`/`--fov`/`--ortho`, `--camera <name>`, `--mat-variant <name>`, `--anim-time <sec>`), zero-alpha hidden collider proxies.
3. True glTF 2.0 node hierarchy, local pivots, quaternions & anchors (`pivot`, `parent`, `node_rot`, `anchor`) + hierarchical `import_glb()`.
4. Ultra-fast Agent-loop channels in `bobc batch` & `bobc mcp` (`3.9–4.1 MB` RSS) + 13-tool MCP & NDJSON `audit --fix`.
5. General concave 2D `polygon(pts, h=, holes=, plane=)` extrusion, O(V+T) CSR crease-angle split corner normals (`smooth(deg)`), procedural PBR albedo & normal-map PNG baking into GLB.
6. Spec-compliant glTF 2.0 `animations[]` export (`anim_track`) with `LINEAR`, `STEP`, and overshoot-free Fritsch-Carlson `CUBICSPLINE` Hermite tangents + quaternion hemisphere continuity + multi-mode `unwrap("box"|"cyl"|"sphere")`.
7. Dual-lobe clearcoat (`clearcoat_roughness=`) + rotated Burley/GGX anisotropic brushed-metal BRDF (`aniso`/`aniso_rot=`) + tinted velvet/silk sheen (`sheen_color=`/`sheen_roughness=`) + **backlit translucent subsurface scattering (`KHR_materials_diffuse_transmission`)** + deterministic Fresnel clear-glass refraction + aliasing-free procedural 3D fBm bump + weathering (`wear`/`dirt`/`grime`).
8. Spec-compliant glTF 2.0 **Skeletal Skinning (`skins[]`, `JOINTS_0`, `WEIGHTS_0`, `inverseBindMatrices`)** + 4-bone smooth LBS + rigid single-bone bindings + `rig_clip()` + orthogonal `TANGENT` `VEC4`.
9. **Packed glTF 2.0 ORM Weathering Baking** (`metallicRoughnessTexture` + `occlusionTexture` + weathered albedo PNG) + **FNV-1a/memcmp Content-Hash GLB PNG Deduplication** + **`bobc audit --fix` / `bobc_scene_autofix()`**.
10. **BVH-Accelerated Crevice AO (`bake_ao`) & Vertex Gradient (`vcol_grad`) -> glTF 2.0 `COLOR_0`**.
11. **Named Multi-Camera `cameras[]` Export** + **Native glTF 2.0 Morph Targets (`morph_target`) & `"weights"` Animation Channel** + **Production-Grade Hierarchical OpenUSD (`.usda` & Apple/Pixar 64-Byte-Aligned `.usdz` with `variantSet "livery"`, `PointInstancer`, `Camera`, `UsdLux`, `timeSamples` & `primvars:displayColor`)**.

### Phase 21 (Current Commit)
12. **17th Official Khronos glTF 2.0 Extension: `KHR_mesh_quantization` Compact Game-Engine GLB Export & Lossless `import_glb()` Decode** (`src/core/internal.h`, `src/lang/eval.c`, `src/codec/mesh_export.c`, `src/codec/mesh_import.c`, `src/cli/main.c`, `src/lang/spec.c`):
    - Added opt-in `quantize(true)` `.pipe` statement AND `--quantize` CLI flag (propagated cleanly across QEM `LOD0/LOD1/LOD2` while keeping legacy non-quantized recipes 100% bit-identical).
    - Quantizes `NORMAL` to normalized `SHORT` (`5122`, `byteStride: 8`, 15-bit precision, 33% smaller), `TANGENT` to normalized `BYTE` (`5120`, 75% smaller), `COLOR_0` to normalized `UNSIGNED_SHORT` (`5123`, 50% smaller), and `TEXCOORD_0` to normalized `UNSIGNED_SHORT` (`5123`, 50% smaller whenever UVs lie in `[0,1]`), declaring `"KHR_mesh_quantization"` in both `"extensionsUsed"` AND `"extensionsRequired"`.
    - Upgraded `import_glb()` to parse `bufferView.byteStride` and decode quantized `5123`/`5121` UVs and `COLOR_0` back to floating-point cleanly (100% freestanding scalar WASM clean).
13. **Zero-FFmpeg Articulated Keyframe Animation Video & GIF Renderer (`bobc render --anim-clip <name> / --animate --frames N --fps F --out anim.gif|.y4m`)** (`src/anim/anim.c`, `src/core/internal.h`, `src/cli/main.c`, `src/lang/spec.c`):
    - Added `bobc_scene_clip_duration()` and upgraded the multi-frame `.gif` / `.y4m` renderer to step seamlessly through `t = 0 .. duration` via `bobc_scene_apply_anim_pose()` / `bobc_scene_restore_anim_pose()` per frame in **either CPU PBR Path-Traced OR Draft mode**, composable with `--camera <name>`, `--mat-variant <name>`, and `--turntable` (orbiting camera while animating!).
14. **Hero Asset #22: Renaissance Leonardo da Vinci Mechanical Ornithopter** (`deliverables/davinci_ornithopter/davinci_ornithopter.pipe`, `.glb` + QEM `_LOD1/2` + `.usda` + `.usdz` + **`ornithopter_flight_pbr.gif`**):
    - **100/100 `bobc audit`**, 28 glTF nodes, **ALL 17 official glTF 2.0 extensions (`KHR_mesh_quantization` + `extensionsRequired` + `KHR_materials_diffuse_transmission` backlit oiled-parchment bat wings + 3 switchable Renaissance liveries `Florentine Walnut`/`Medici Crimson`/`Venetian Verdigris` + 132× GPU instances + 2 wing-flex morph targets + 7ch `CUBICSPLINE`/`LINEAR`/`STEP` `ornithopter_flight` + 3 named cameras + 64-byte-aligned OpenUSD `.usdz`)**, watertight QEM **29,108 -> 14,586 -> 7,396 tris**, plus **live 16-frame zero-FFmpeg CPU PBR Animated GIF (`ornithopter_flight_pbr.gif`)**!

---

## 2. Deliverables Produced, Audited (`100/100`) & Visually Verified (22 Models)

| Deliverable | Recipe & Exports | Audit / Geometry / Animations / KHR / QEM LOD | Verified Visual Renders |
|---|---|---|---|
| **Da Vinci Mechanical Ornithopter** | `deliverables/davinci_ornithopter/davinci_ornithopter.pipe`, `.glb` + QEM `_LOD1/2` + **`.usda` / `.usdz` (64B)** | **100/100**, 28 nodes, **ALL 17 EXT (`KHR_mesh_quantization` + `KHR_materials_diffuse_transmission`!) + PBR Anim GIF + 3 Liveries + 132× GPU Inst + 2 Wing Morphs + 3 Cams + OpenUSD `variantSet`**, **`ornithopter_flight` (7ch)**, QEM **29,108 -> 14,586 -> 7,396** | `ornithopter_studio_pbr.png`, `ornithopter_action_flap_pbr.png`, **`ornithopter_flight_pbr.gif`**, `ornithopter_crimson_variant_pbr.png`, `ornithopter_macro_gearbox.png` |
| **18th-Century Royal Galleon Tall Ship** | `deliverables/royal_galleon/royal_galleon.pipe`, `.glb` + QEM `_LOD1/2` + **`.usda` / `.usdz` (64B)** | **100/100**, 26 nodes, **ALL 16 EXT (`KHR_materials_diffuse_transmission`!) + `--anim-time 1.2` + 3 Liveries + 128× GPU Inst + 2 Sail Morphs + 3 Cams + OpenUSD `variantSet`**, **`galleon_voyage` (6ch)**, QEM **19,002 -> 9,832 -> 5,430** | `galleon_studio_pbr.png`, `galleon_action_gust_pbr.png`, `galleon_armada_variant_pbr.png`, `galleon_macro_stern.png` |
| **Kyoto Five-Tier Pagoda Shrine** | `deliverables/kyoto_pagoda/kyoto_pagoda.pipe`, `.glb` + QEM `_LOD1/2` + **`.usda` / `.usdz` (64B)** | **100/100**, 30 nodes, **ALL 15 EXT + Fine PBR + 3 Liveries + 120× GPU Inst + 2 Morphs + 3 Cams + OpenUSD `variantSet`**, **`kyoto_twilight` (5ch)**, QEM **40,512 -> 20,820 -> 10,994** | `pagoda_studio_pbr.png`, `pagoda_kinkaku_variant_pbr.png`, `pagoda_macro_sanctuary.png` |
| **Victorian 4-4-0 Steam Locomotive** | `deliverables/steam_locomotive/steam_locomotive.pipe`, `.glb` (2.1 MB) + QEM `_LOD1/2` | **100/100**, 38 nodes, **ALL 15 EXT (`KHR_materials_variants` 3 liveries) + `CUBICSPLINE` & `STEP` + 3 Named `cameras[]` + 2 Morphs + 124× GPU Inst**, **`steam_express` (6ch)**, QEM **34,516 -> 19,160 -> 9,960** | `loco_studio_pbr.png`, `loco_emerald_variant_pbr.png`, `loco_macro_valve_gear.png` |
| **9-Foot Concert Grand Piano** | `deliverables/concert_grand_piano/concert_grand_piano.pipe`, `.glb` (808 KB) + QEM `_LOD1/2` | **100/100**, 35 nodes, **ALL 14 EXT + Fine PBR + `CUBICSPLINE` & `STEP` + 3 Named `cameras[]` + 2 Morphs + 149× GPU Inst**, **`concert_recital` (6ch)**, QEM **12,312 -> 6,364 -> 3,636** | `piano_studio_pbr.png`, `piano_macro_keyboard.png` |
| **Brass & Holographic Celestial Orrery** | `deliverables/celestial_orrery/celestial_orrery.pipe`, `.glb` (1.2 MB) + QEM `_LOD1/2` | **100/100**, 22 nodes, **ALL 14 EXT (`unlit` + `uv_transform` + `gpu_inst=120`) + Morphs (2) + `COLOR_0` + ORM + `cameras[]`**, **`orrery_orbit` (5ch)**, QEM **17,312 -> 9,496 -> 4,820** | `orrery_studio_pbr.png`, `orrery_macro_sun_gears.png` |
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
ctest --preset release --output-on-failure         # 2/2 Passed (incl. Phase 21 KHR_mesh_quantization + animated GIF test)
ctest --preset release-static --output-on-failure  # 2/2 Passed
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (ASan+LSan+UBSan clean + ASan davinci_ornithopter LOD, USDZ & animated GIF clean)
bash tools/build_wasm.sh                           # docs/bobc_scalar.wasm (586K, 0 v128 verified!), bobc_simd128.wasm (581K)
python3 tests/test_lod_regression.py               # 100% PASS
python3 tests/test_articulation.py ...             # 60/60 GLBs PASS + 3x 64B USDZ alignment PASS!
python3 tools/bench_agent_workflow.py ./build/release/bobc # 22/22 deliverables 3x byte-identical
```

---

## 4. Next Autonomous Phase (Phase 22 — Ready to Launch)
1. **Production-Grade OpenUSD `UsdSkel` Skeletal Animation Export + Procedural Studio Softbox / Sun-Disc HDR Environment Map Reflection Upgrade (`pathtrace.c` specular softboxes & crisp horizon sky lighting) + glTF 2.0 `KHR_xmp_json_ld` Asset Provenance / Copyright Metadata (18th Official Extension!)** in C23 (`src/codec/mesh_export.c`, `src/render/pathtrace.c`, `src/lang/eval.c`, `src/core/internal.h`).
2. **Hero Asset #23:** Articulated Underwater Deep-Sea Bathyscaphe / Bioluminescent Submersible OR Vintage Steam-Powered Brass Diving Suit (proving **ALL 18 Official glTF 2.0 Extensions**, softbox specular studio reflections, animated PBR GIF, OpenUSD `UsdSkel` + `variantSet` + 64B `.usdz`, and QEM LOD0/1/2)!
