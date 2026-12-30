# Bob-C Autonomous Engineering State (`docs/STATE.md`)

- **Updated:** 2026-12-30 UTC
- **Branch:** `main` (pushed cleanly to `origin/main` under continuous autonomous directive)
- **Active Milestone:** Phase 8 Completed, Verified & Pushed (Packed glTF 2.0 ORM Weathering Baking `metallicRoughnessTexture` + `occlusionTexture` + Weathered Albedo PNGs, Exact FNV-1a Content-Hash GLB PNG Deduplication shrinking multi-part GLBs 40%+, `bobc audit --fix [--out FILE] [--lod ...]` & MCP/Batch `"fix": true` Auto-Remediation, Hero Asset #9 Heavy Weathered 6×6 Mars Expedition Rover with 12-Channel `rover_traverse`)
- **Untouched Baseline Files Verified:** `examples/farm_game_pack.pipe` (0 diff)

---

## 1. Engine Improvements Implemented & Proven in C23

### Phases 1–7 (`2f8c1c8..4cf97a8`)
1. Safe per-component LOD + Garland-Heckbert **watertight QEM edge-collapse** (`WT=ok` + UV & skinning weight transfer across LOD0/1/2).
2. Diagnostic render passes (`--mode mask|normal|depth`), deterministic camera override CLI (`--eye`/`--look`/`--fov`/`--ortho`), zero-alpha hidden collider proxies.
3. True glTF 2.0 node hierarchy, local pivots, quaternions & anchors (`pivot`, `parent`, `node_rot`, `anchor`) + hierarchical `import_glb()`.
4. 6.7× Agent-loop latency optimization in `bobc batch` & `bobc mcp` (`2.46–2.48 ms` median, `3.7–3.8 MB` peak RSS) + 13-tool MCP & NDJSON `audit`.
5. General concave 2D `polygon(pts, h=, plane=)` extrusion, O(V+T) CSR crease-angle split corner normals (`smooth(deg)`), procedural PBR albedo & normal-map PNG baking into GLB.
6. Spec-compliant glTF 2.0 `animations[]` export (`anim_track`) with automatic `> 120°` rotation subdivision + `KHR_materials_clearcoat`, `KHR_materials_transmission`, `KHR_materials_ior` + multi-mode `unwrap("box"|"cyl"|"sphere")`.
7. Dual-lobe clearcoat + Burley/GGX anisotropic brushed-metal BRDF (`aniso`) + deterministic Fresnel clear-glass refraction + aliasing-free procedural 3D fBm bump + weathering (`wear`/`dirt`/`grime`/`sheen`) + `docs/live_showcase.html`.
8. Spec-compliant glTF 2.0 **Skeletal Skinning (`skins[]`, `JOINTS_0`, `WEIGHTS_0`, `inverseBindMatrices`)** + 4-bone smooth LBS + rigid single-bone bindings + `rig_clip()` one-line skeletal animation cycle exporter + engine-exact orthogonal `TANGENT` `VEC4` export.

### Phase 8 (Current Commit)
9. **Packed glTF 2.0 ORM Weathering Baking (`metallicRoughnessTexture` + `occlusionTexture` + Weathered Albedo PNG)** (`src/codec/mesh_export.c`):
   - Automatically bakes seamless 128×128 glTF 2.0 packed ORM textures (`R = Ambient Occlusion`, `G = Roughness`, `B = Metallic`) and matching weathered albedo PNGs whenever `wear`, `dirt`, or `grime` are authored — sharing the single ORM PNG buffer between `metallicRoughnessTexture` (`metallicFactor=1, roughnessFactor=1`) and `occlusionTexture` (`strength=0.85`).
10. **Byte-Exact Content-Hash GLB PNG Deduplication (`glb_emit_image_dedup`)** (`src/codec/mesh_export.c`):
    - Deduplicates identical albedo, ORM, normal, and user PNGs by FNV-1a hash + `memcmp` across all parts in a scene, shrinking multi-part weathered GLBs by **40%–50%** (e.g. 6×6 Mars Rover `5.2 MB -> 3.1 MB` LOD0, `4.3 MB -> 2.2 MB` LOD2) with zero quality loss.
11. **One-Command Auto-Remediation (`bobc audit --fix [--out FILE] [--lod R1,R2]` & MCP/Batch `"fix": true`)** (`src/core/api.c`, `src/cli/main.c`, `src/mcp/mcp_server.c`):
    - `bobc_scene_autofix()` repairs any open mesh part in place via `bobc_op_repair()` and shifts floating/sunk scenes synchronously (vertices, custom pivots, anchors, bound skeletons, and absolute translation tracks) onto exact `ground_z = 0.0000m`, verified in `< 0.10 ms` via warm `bobc batch`.
12. **Hero Asset #9: Heavy Weathered 6×6 Mars Expedition Rover** (`deliverables/expedition_rover/expedition_rover.pipe`, `.glb` 3.1 MB + QEM `_LOD1` 2.7 MB + `_LOD2` 2.2 MB):
    - **100/100 `bobc audit`**, 36 glTF nodes (31 watertight meshes + 5 steering/gimbal anchors), 20 ORM weathered materials deduplicated into compact PNGs, `TANGENT` on all 14 normal-mapped meshes, `KHR=3` (`clearcoat + transmission + ior`), 6 chevron wheels seated at `ground_z = 0.0000m`, 4-wheel counter-steering, rocker-bogie titanium suspension, gold Kapton MLI, symmetric 8-fin MMRTG, articulated pan/tilt Mastcam-Z turret with sapphire-coated multi-element optics, and 12-channel `rover_traverse` animation.

---

## 2. Deliverables Produced, Audited (`100/100`) & Visually Verified (9 Models)

| Deliverable | Recipe & Exports | Audit / Geometry / Animations / KHR / QEM LOD | Verified Visual Renders |
|---|---|---|---|
| **6×6 Mars Expedition Rover** | `deliverables/expedition_rover/expedition_rover.pipe`, `.glb` (3.1 MB) + QEM `_LOD1/2` | **100/100**, 36 nodes (5 anchors), **`rover_traverse` (12ch)**, **20 ORM + PNG dedup + 14 `TANGENT` + KHR=3**, `ground_z=0.0000m`, QEM LOD0/1/2 | `rover_studio_pbr.png`, `rover_macro_mastcam.png`, `rover_quad.png` |
| **Skinned EVA Astronaut Explorer** | `deliverables/astronaut_explorer/astronaut_explorer.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 27 nodes (17 joints), **`skins[]` + `TANGENT` + ORM**, **`walk_cycle` + `wave_hello`**, QEM **26,136 -> 13,074 -> 6,546** (`rest_err=1.5e-7m`) | `astronaut_studio_pbr.png`, `astronaut_macro_visor.png`, `astronaut_quad.png` |
| **Luxury Chronograph Watch** | `deliverables/chronograph_watch/chronograph_watch.pipe`, `.glb` (515 KB) + QEM `_LOD1/2` | **100/100**, 15 nodes, **`clockwork_sweep` (3ch)**, QEM **9,008 -> 4,812 -> 2,760** (`WT=ok`), `aniso=0.78`, sapphire `ior=1.77` KHR=3 | `watch_studio_pbr.png`, `watch_macro_dial.png` |
| **Photoreal Italian E61 Espresso Machine** | `deliverables/espresso_machine/espresso_machine.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 17 nodes, **`brew_cycle` (3ch)**, QEM **11,496 -> 5,816 -> 2,976** (`WT=ok`), baked albedo/normal + `TANGENT` + KHR=3 | `espresso_studio_pbr.png`, `espresso_macro_e61.png`, `espresso_quad.png` |
| **5-Axis Animated Robot Arm** | `deliverables/robot_arm/robot_arm.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 12 nodes, **`pick_and_place` (6ch)**, QEM **4,564 -> 2,318 -> 1,212** (`WT=ok`, `g=1`), 2 `normalTexture`s + `TANGENT` + `KHR_clearcoat` | `robot_arm_studio_pbr.png`, `robot_arm_macro_wrist.png`, `qem_robot_lod1_pbr.png` |
| **Photorealistic Tractor (v3)** | `deliverables/tractor/tractor_photoreal.pipe`, `.glb` | **100/100**, 17 parts, 36,312 tris, `ORM` + `normalTexture` + `TANGENT`, `KHR_clearcoat+transmission+ior` | `photoreal_studio_pbr.png`, `photoreal_oblique_pbr.png`, `photoreal_macro_tire_rim.png`, `photoreal_macro_headlight_grille.png` |
| **Drivable Animated Game Tractor (v3)** | `deliverables/tractor/tractor_game_realistic.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 16 nodes, **`drive_turn` (6ch)**, QEM **8,076 -> 4,816 -> 3,108** (`WT=ok`, `g=7`), KHR=3 | `game_realistic_pbr.png`, `game_realistic_quad.png`, `qem_tractor_lod1/2_pbr.png` |
| **Stylized Strategy Tractor** | `deliverables/tractor/tractor_game_stylized.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 6 parts, QEM **4,608 -> 2,562 -> 1,548** (`LOD1/2 WT=ok`) | `game_stylized_pbr.png`, `game_stylized_iso_128px/64px.png` |
| **Articulated Metal Desk Lamp** | `deliverables/desk_lamp/desk_lamp.pipe`, `.glb` + QEM `_LOD1/2` | **100/100**, 8 nodes, QEM **6,640 -> 3,320 -> 1,656** (`WT=ok`, `g=3`), `KHR_clearcoat` | `desk_lamp_studio_pbr.png`, `desk_lamp_macro_elbow.png`, `qem_lamp_lod2_pbr.png` |

---

## 3. Verified Commands & Exact Results

```bash
ctest --preset release --output-on-failure         # 2/2 Passed (incl. Phase 8 ORM + dedup + autofix test)
ctest --preset release-static --output-on-failure  # 2/2 Passed
ctest --preset sanitizer --output-on-failure       # 2/2 Passed (ASan+LSan+UBSan clean)
bash tools/build_wasm.sh                           # docs/bobc_scalar.wasm (0 v128 verified!), bobc_simd128.wasm
python3 tests/test_lod_regression.py               # 100% PASS
python3 tests/test_articulation.py ...             # 21/21 GLBs PASS (tractor, lamp, robot, espresso, watch, astronaut, rover LOD0/1/2)
python3 tools/bench_agent_workflow.py ./build/release/bobc # 9/9 deliverables 3x byte-identical
```

---

## 4. Next Autonomous Phase (Phase 9 — Starting Next)
1. **glTF 2.0 `KHR_materials_anisotropy` & `KHR_materials_sheen` Export** (`src/codec/mesh_export.c`): achieve 100% cross-engine material parity for brushed metals (`aniso`) and velvety fabrics/suits (`sheen`) in Three.js, Blender 4+, Unreal Engine, and Godot 4!
2. **glTF 2.0 `KHR_lights_punctual` & Embedded `cameras[]` Scene Export** (`src/codec/mesh_export.c`): export authored `light(...)` studio rigs and `camera(...)` setups cleanly into glTF/GLB so Three.js, Blender, Unity, and Unreal open Bob-C scenes with studio lighting & hero framing out-of-the-box!
3. **Hero Asset #10:** Sculpted Supercar / Grand Tourer Coupe (`deliverables/grand_tourer/grand_tourer.pipe`) proving full 5-extension KHR PBR suite (`clearcoat + transmission + ior + anisotropy + sheen`), baked ORM + PNG dedup, `KHR_lights_punctual`, articulated doors + 4 steerable/spinning wheels, and embedded `tourer_showcase` animation!
