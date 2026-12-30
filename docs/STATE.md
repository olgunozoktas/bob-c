# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (pushed cleanly to `origin/main` under continuous autonomous directive)
- **Active Milestone:** Phase 9 Completed, Verified & Pushed (Complete 6-Extension Khronos glTF 2.0 Suite `KHR_materials_{clearcoat,transmission,ior,anisotropy,sheen}` + `KHR_lights_punctual` + Embedded `cameras[]` w/ Exact Y-up Look Quaternions + Anisotropic `TANGENT` + `camera(eye=, target=)` Ergonomics + Hero Asset #10 Sculpted Grand Tourer Supercar with Dihedral Scissor Doors & 8-Channel `tourer_showcase`)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phases 1–8 (`2f8c1c8..298eb7f`)
1. Safe per-component LOD + Garland-Heckbert **watertight QEM edge-collapse** (`WT=ok` + UV & skinning weight transfer across LOD0/1/2).
2. Diagnostic render passes (`--mode mask|normal|depth`), deterministic camera override CLI (`--eye`/`--look`/`--fov`/`--ortho`), zero-alpha hidden collider proxies.
3. True glTF 2.0 node hierarchy, local pivots, quaternions & anchors (`pivot`, `parent`, `node_rot`, `anchor`) + hierarchical `import_glb()`.
4. 6.7× Agent-loop latency optimization in `bobc batch` & `bobc mcp` (`2.47 ms` median, `3.9–4.0 MB` peak RSS) + 13-tool MCP & NDJSON `audit --fix`.
5. General concave 2D `polygon(pts, h=, plane=)` extrusion, O(V+T) CSR crease-angle split corner normals (`smooth(deg)`), procedural PBR albedo & normal-map PNG baking into GLB.
6. Spec-compliant glTF 2.0 `animations[]` export (`anim_track`) with automatic `> 120°` rotation subdivision + multi-mode `unwrap("box"|"cyl"|"sphere")`.
7. Dual-lobe clearcoat + Burley/GGX anisotropic brushed-metal BRDF (`aniso`) + deterministic Fresnel clear-glass refraction + aliasing-free procedural 3D fBm bump + weathering (`wear`/`dirt`/`grime`/`sheen`).
8. Spec-compliant glTF 2.0 **Skeletal Skinning (`skins[]`, `JOINTS_0`, `WEIGHTS_0`, `inverseBindMatrices`)** + 4-bone smooth LBS + rigid single-bone bindings + `rig_clip()` one-line skeletal animation cycle exporter + orthogonal `TANGENT` `VEC4` export.
9. **Packed glTF 2.0 ORM Weathering Baking** (`metallicRoughnessTexture` + `occlusionTexture` + weathered albedo PNG) + **FNV-1a/memcmp Content-Hash GLB PNG Deduplication** (40–50% smaller multi-part GLBs) + **`bobc audit --fix` / `bobc_scene_autofix()`**.

### Phase 9 (Current Commit)
10. **Complete 6-Extension Khronos glTF 2.0 Suite (`KHR_materials_anisotropy`, `KHR_materials_sheen`, `KHR_lights_punctual`)** (`src/codec/mesh_export.c`):
    - Exports `KHR_materials_anisotropy` (`anisotropyStrength`, `anisotropyRotation`) alongside automatic orthogonal `TANGENT` `VEC4` attributes on brushed-metal meshes (`aniso > 0.01`).
    - Exports `KHR_materials_sheen` (`sheenColorFactor`, `sheenRoughnessFactor`) on velvety/fabric/Alcantara materials (`sheen > 0.01`).
    - Exports authored `light(...)` studio rigs into top-level `"extensions":{"KHR_lights_punctual":{"lights":[...]}}` + positioned/oriented scene light nodes across LOD0/1/2.
11. **Embedded glTF 2.0 `cameras[]` & `glb_look_quat_yup()`** (`src/codec/mesh_export.c`, `src/lang/eval.c`, `src/cli/main.c`):
    - Exports authored `camera(at|eye=, look|target=, fov=)` into glTF 2.0 `cameras[]` (perspective `yfov` or orthographic) with exact Shepperd Y-up look-at orientation quaternion (`dot = 1.000000`), preserved across LOD chains.
12. **Hero Asset #10: Sculpted Mid-Engine Grand Tourer Supercar** (`deliverables/grand_tourer/grand_tourer.pipe`, `.glb` 1.3 MB + QEM `_LOD1` 1.1 MB + `_LOD2` 704 KB):
    - **100/100 `bobc audit`**, 29 glTF nodes (21 watertight meshes + 4 anchors + 3 punctual studio lights + 1 embedded hero camera), **ALL 6 Khronos extensions**, smooth 11-point circular wheel arches, flush L-signature LED DRLs, Rosso Corsa clearcoat bodywork, carbon aero kit + swan-neck wing, Alcantara velvet (`sheen=0.88`) cockpit interior visible through `ior=1.52` panoramic canopy, anisotropic (`aniso=0.82`) 5-twin-spoke forged wheels + racing-gold 6-piston brake calipers (front calipers steer with knuckles without spinning!), dihedral scissor doors, and 8-channel `tourer_showcase` animation.

---

## 2. Deliverables Produced, Audited (`100/100`) & Visually Verified (10 Models)

| Deliverable | Recipe & Exports | Audit / Geometry / Animations / KHR / QEM LOD | Verified Visual Renders |
|---|---|---|---|
| **Grand Tourer Supercar** | `deliverables/grand_tourer/grand_tourer.pipe`, `.glb` (1.3 MB) + QEM `_LOD1/2` | **100/100**, 29 nodes, **ALL 6 KHR + `cameras[]` + ORM**, **`tourer_showcase` (8ch)** scissor doors + steer + 4-wheel spin, `ground_z=0.0000m`, QEM LOD0/1/2 | `tourer_studio_pbr.png`, `tourer_macro_wheel.png` |
| **6×6 Mars Expedition Rover** | `deliverables/expedition_rover/expedition_rover.pipe`, `.glb` (3.1 MB) + QEM `_LOD1/2` | **100/100**, 36 nodes (5 anchors), **`rover_traverse` (12ch)**, **20 ORM + PNG dedup + 14 `TANGENT` + KHR**, `ground_z=0.0000m`, QEM LOD0/1/2 | `rover_studio_pbr.png`, `rover_macro_mastcam.png`, `rover_quad.png` |
| **Skinned EVA Astronaut Explorer** | `deliverables/astronaut_explorer/astronaut_explorer.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 27 nodes (17 joints), **`skins[]` + `TANGENT` + ORM**, **`walk_cycle` + `wave_hello`**, QEM **26,136 -> 13,074 -> 6,546** (`rest_err=1.5e-7m`) | `astronaut_studio_pbr.png`, `astronaut_macro_visor.png`, `astronaut_quad.png` |
| **Luxury Chronograph Watch** | `deliverables/chronograph_watch/chronograph_watch.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 15 nodes, **`clockwork_sweep` (3ch)**, QEM **9,008 -> 4,812 -> 2,760** (`WT=ok`), `aniso=0.78`, sapphire `ior=1.77` | `watch_studio_pbr.png`, `watch_macro_dial.png` |
| **Photoreal Italian E61 Espresso Machine** | `deliverables/espresso_machine/espresso_machine.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 17 nodes, **`brew_cycle` (3ch)**, QEM **11,496 -> 5,816 -> 2,976** (`WT=ok`), baked albedo/normal + `TANGENT` | `espresso_studio_pbr.png`, `espresso_macro_e61.png`, `espresso_quad.png` |
| **5-Axis Animated Robot Arm** | `deliverables/robot_arm/robot_arm.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 12 nodes, **`pick_and_place` (6ch)**, QEM **4,564 -> 2,318 -> 1,212** (`WT=ok`, `g=1`), 2 `normalTexture`s + `TANGENT` | `robot_arm_studio_pbr.png`, `robot_arm_macro_wrist.png`, `qem_robot_lod1_pbr.png` |
| **Photorealistic Tractor (v3)** | `deliverables/tractor/tractor_photoreal.pipe`, `.glb` | **100/100**, 17 parts, 36,312 tris, `ORM` + `normalTexture` + `TANGENT`, `KHR_clearcoat+transmission+ior` | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png` |
| **Drivable Animated Game Tractor (v3)** | `deliverables/tractor/tractor_game_realistic.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 16 nodes, **`drive_turn` (6ch)**, QEM **8,076 -> 4,816 -> 3,108** (`WT=ok`, `g=7`) | `game_realistic_pbr.png`, `game_realistic_quad.png`, `qem_tractor_lod1/2_pbr.png` |
| **Stylized Strategy Tractor** | `deliverables/tractor/tractor_game_stylized.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 6 parts, QEM **4,608 -> 2,562 -> 1,548** (`LOD1/2 WT=ok`) | `game_stylized_pbr.png`, `game_stylized_iso_128px/64px.png` |
| **Articulated Metal Desk Lamp** | `deliverables/desk_lamp/desk_lamp.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 8 nodes, QEM **6,640 -> 3,320 -> 1,656** (`WT=ok`, `g=3`), `KHR_clearcoat` | `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `qem_lamp_lod2_pbr.png` |

---

## 3. Verified Commands & Exact Results

```bash
ctest --preset release --output-on-failure         # 2/2 Passed (incl. Phase 9 6-KHR + cameras[] test)
ctest --preset release-static --output-on-failure  # 2/2 Passed
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (ASan+LSan+UBSan clean)
bash tools/build_wasm.sh                           # docs/bobc_scalar.wasm (0 v128 verified!), bobc_simd128.wasm
python3 tests/test_lod_regression.py               # 100% PASS
python3 tests/test_articulation.py ...             # 24/24 GLBs PASS (tractor, lamp, robot, espresso, watch, astronaut, rover, tourer LOD0/1/2)
python3 tools/bench_agent_workflow.py ./build/release/bobc # 10/10 deliverables 3x byte-identical
```

---

## 4. Next Autonomous Phase (Phase 10 — Ready to Launch)
1. **glTF 2.0 `KHR_materials_emissive_strength` + Full Round-Trip `import_glb()` PBR Material/UV/Pivot Preservation** (`src/codec/mesh_export.c`, `src/codec/mesh_import.c`): preserve HDR bloom emissive intensities (`> 1.0`, e.g., LED DRLs, lasers, HUDs) cleanly in Three.js/Blender/Unreal/Godot AND preserve imported GLB PBR materials (`baseColorFactor`, `metallic`, `roughness`, `clearcoat`, `emissive`) on `import_glb()`!
2. **Hero Asset #11:** Vintage Twin-Lens / Rangefinder Mechanical Film Camera or Articulated Mechanical Turntable Gramophone proving HDR `KHR_materials_emissive_strength`, round-trip `import_glb()` kitbashing, full 7-extension KHR suite, and micro-precision horology/optics craftsmanship!
