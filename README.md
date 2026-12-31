# Bob-C — Fast, Watertight, Agent-First 3D CAD, CSG, Game Asset & Path-Tracing Engine in ISO C23 + WebAssembly

[![C23](https://img.shields.io/badge/C-ISO%20C23-blue.svg)](#quick-start)
[![WASM](https://img.shields.io/badge/WASM-330%20KB%20Zero--Node-purple.svg)](https://olgunozoktas.github.io/bob-c/)
[![Live Docs & Charts](https://img.shields.io/badge/Docs%20%26%20Charts-GitHub%20Pages-10b981.svg)](https://olgunozoktas.github.io/bob-c/showcase.html)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

> **Live Public Site, Animated glTF 2.0 + Skinned Character + QEM LOD Showcase & Browser Studio (Zero Node.js):**
> - **[Interactive glTF 2.0 18-Extension, KHR_xmp_json_ld, KHR_mesh_quantization, KHR_materials_diffuse_transmission, KHR_materials_variants, OpenUSD UsdSkel & USDZ, CUBICSPLINE/STEP, Multi-Camera, Morph Targets, Skinned & QEM LOD Showcase](https://olgunozoktas.github.io/bob-c/live_showcase.html)** (play & scrub live **`abyssal_dive` Jules Verne Deep-Sea Brass & Crystal Bathyscaphe (ALL 18 Official glTF 2.0 Extensions incl. `KHR_xmp_json_ld` + `KHR_mesh_quantization` + Backlit Quartz Specimen Chambers + 3 Collector Liveries + 136× GPU Instancing + 2 Morphs + 64B OpenUSD `.usdz`!)**, **`ornithopter_flight` Da Vinci Mechanical Ornithopter**, **`galleon_voyage` 18th-Century Royal Galleon Tall Ship**, **`kyoto_twilight` Kyoto Five-Tier Pagoda Shrine**, **`steam_express` Victorian 4-4-0 Steam Locomotive**, **`concert_recital` 9-Foot Concert Grand Piano**, **`orrery_orbit` Celestial Orrery**, **`turbofan_spool` Jet Turbofan**, **`spectrometer_sweep` Optical Prism Spectrometer**, **`windmill_breeze` Alpine Windmill**, **`microscope_inspect` Research Microscope**, **`telescope_slew` Equatorial Telescope**, **`camera_shutter` Rangefinder Camera**, **`tourer_showcase` Grand Tourer**, **`rover_traverse` 6×6 Mars Rover**, **`walk_cycle`/`wave_hello` 17-bone glTF `skins[]` + OpenUSD `UsdSkel`**, `clockwork_sweep`, `brew_cycle`, `pick_and_place`, `drive_turn` and toggle watertight `LOD0/LOD1/LOD2` live!)
> - **[60 FPS Photorealistic PBR 3D WebGL Viewer](https://olgunozoktas.github.io/bob-c/viewer3d.html)** (orbit Mac Studio + Studio Display 5K, Modern Villa, A-Frame Cabin & Farm Game Pack with Cook-Torrance GGX PBR + IBL reflections!)
> - **[Public Docs, 3D Gallery & Benchmark Charts](https://olgunozoktas.github.io/bob-c/showcase.html)**
> - **[Interactive Freestanding WASM 3D Studio](https://olgunozoktas.github.io/bob-c/)** (edit `.pipe` code & export GLB/USDZ/STL/OBJ/STEP locally in your browser!)

**Bob-C** is a portable, zero-dependency **ISO C23** procedural 3D modeling, exact CSG boolean, CAD drafting, watertight Garland-Heckbert QEM LOD, **Asset Provenance & Rights Metadata (`KHR_xmp_json_ld` — 18th Official glTF 2.0 Extension + OpenUSD `doc`/`customLayerData` via `meta(...)`)**, **Production-Grade OpenUSD `UsdSkel` Skeletal Rigging & Animation (`SkelRoot`, `Skeleton`, `SkelBindingAPI`, `primvars:skel:jointIndices/jointWeights`, `SkelAnimation`)**, **Procedural Museum Studio Softbox HDR IBL (`world(studio=true)`)**, **Compact Game-Engine Vertex Quantization (`KHR_mesh_quantization` — 17th Official glTF 2.0 Extension via `quantize(true)` / `--quantize` emitting normalized `SHORT`/`USHORT`/`BYTE` attributes + `extensionsRequired` + lossless `import_glb()` decode)**, **Zero-FFmpeg Articulated Keyframe Animation Video & GIF Renderer (`bobc render --anim-clip <name> --frames N --fps F --out anim.gif|.y4m` in CPU PBR or Draft mode, optionally combined with `--turntable`, `--camera` & `--mat-variant`)**, **Backlit Translucent Subsurface Scattering (`KHR_materials_diffuse_transmission` — 16th Official glTF 2.0 Extension)**, **Real-Time Keyframe Pose Rendering (`--anim-time <sec>`)**, **Hierarchical OpenUSD (`.usda` & Apple/Pixar 64-Byte-Aligned `.usdz`)**, **Multi-Livery Switchable Materials (`KHR_materials_variants`)**, **Fine PBR Controls (`clearcoat_roughness`, `sheen_color`, `sheen_roughness`, `aniso_rot`)**, **glTF 2.0 Morph Targets**, **`CUBICSPLINE` & `STEP` animation**, **Named Multi-Camera `cameras[]`**, **Hardware GPU Instancing (`EXT_mesh_gpu_instancing`)**, **BVH Crevice AO (`COLOR_0`)**, hierarchical & **skeletal glTF 2.0 (`skins[]`, `TANGENT`, packed ORM, PNG dedup, ALL 18 Official glTF 2.0 Extensions with lossless `import_glb()` round-trip)**, game-asset export, and PBR CPU path-tracing engine that ships as:
- A single **static musl CLI (`bobc`)** with **4 ultra-fast AI-agent control channels**: sandboxed **13-tool MCP** (incl. single-turn `batch` & 0–100 craftsmanship `audit --fix` auto-repair/ground-seating), zero-boilerplate **Shell NDJSON** (`bobc batch --root DIR`, **2.63 ms** median / **4.0 MB** RSS across 20 parametric variations), **Warm Loopback HTTP REST API + Live Preview** (`bobc serve`), and sub-ms **Static CLI**,
- An embeddable **C23 / C++20 static & shared library** (`libbobc.a` + `libbobc.so` / `libbobc.dylib` / `bobc.dll` + `include/bobc/bobc.h`) with zero-IPC bridges for **Blender, Unity, Unreal Engine, Godot 4, and Defold**,
- **Freestanding WebAssembly** (`docs/bobc_simd128.wasm` & `docs/bobc_scalar.wasm` with verified **0 `v128` SIMD instructions** and **zero Node.js / npm / bundlers**).

Runs natively across **Linux (x86_64/ARM64)**, **macOS (Apple Silicon NEON + Intel)**, **Windows (MSVC/MinGW Win32 threads & AVX2)**, and **any modern browser**.

---

## Procedural 3D Showcase (Victorian Deep-Sea Submersibles, Renaissance Mechanisms, Naval Architecture, Kyoto Architecture, Steam Rail, Concert Instruments, Astronomical Horology, Aerospace Propulsion, Optical Metrology, Biomes & GPU Instancing, Automotive, Skinned Characters, Robotics, Vehicles & Game Assets)

All hero assets below are written in pure `.pipe` code, pass **`bobc audit` 100/100** with **100% watertight (`WT=ok`)** manifold topology across `LOD0/LOD1/LOD2`, are PBR CPU path-traced by Bob-C (**`world(studio=true)` rectangular softbox HDR catchlights**, **backlit translucent `KHR_materials_diffuse_transmission` subsurface scattering**, dual-lobe clearcoat with explicit `clearcoat_roughness`, rotated Burley/GGX anisotropic brushed metal `aniso_rot`, tinted velvet/silk `sheen_color`+`sheen_roughness`, **Abbe chromatic dispersion**, **Beer-Lambert volumetric glass absorption**, **Airy thin-film optical interference**, **dielectric specular tint**, **unlit holographic shading**, BVH-baked `COLOR_0` crevice AO, hardware GPU-instanced arrays, aliasing-free procedural 3D fBm bump & weathering), and export native **glTF 2.0 (ALL 18 Official Extensions incl. `KHR_xmp_json_ld` + `KHR_mesh_quantization` + `KHR_materials_diffuse_transmission` + `KHR_materials_variants` + `CUBICSPLINE`/`STEP` + Named `cameras[]` + Morph Targets + `EXT_mesh_gpu_instancing` + `skins[]` + `COLOR_0` + `TANGENT` + Packed ORM) + Hierarchical OpenUSD `.usda`/`.usdz` (incl. `UsdSkel` + `customLayerData`)** for Apple VisionOS/QuickLook, NVIDIA Omniverse, Blender, Unity, Unreal Engine, Godot & Defold:

| [Jules Verne Deep-Sea Brass Bathyscaphe — Nautilus Brass](deliverables/deep_bathyscaphe/deep_bathyscaphe.pipe) (`100/100`, `ALL 18 EXT`, `KHR_xmp_json_ld`, `USDZ=64B`) | [Zero-FFmpeg Articulated Abyssal Dive PBR GIF (`--anim-clip`)](deliverables/deep_bathyscaphe/deep_bathyscaphe.pipe) (`16-Frame CPU PBR GIF`) | [Crystal-Quartz Dome, Brass Helm & Velvet Cockpit Macro](deliverables/deep_bathyscaphe/deep_bathyscaphe.pipe) (`--camera macro_viewport` + `Abyssal Cobalt`) |
| :---: | :---: | :---: |
| ![Deep-Sea Brass Bathyscaphe Studio PBR](docs/assets/bathyscaphe_studio_pbr.png) | ![Deep-Sea Brass Bathyscaphe Abyssal Dive Animated PBR GIF](docs/assets/bathyscaphe_dive_pbr.gif) | ![Deep-Sea Bathyscaphe Crystal Viewport & Cockpit Macro](docs/assets/bathyscaphe_macro_viewport.png) |
| **ALL 18 official glTF 2.0 extensions (`KHR_xmp_json_ld` + `KHR_mesh_quantization` + `extensionsRequired` + 64B OpenUSD `.usdz` with `customLayerData`)**: museum softbox HDR reflections (`world(studio=true)`), backlit frosted-quartz bioluminescent specimen chambers (`KHR_materials_diffuse_transmission`), 3 collector liveries (`Nautilus Brass` / `Abyssal Cobalt` / `Bathysphere Crimson`), 136× GPU instances & QEM **28,852 -> 14,432 -> 7,282 tris** ([Live 3D + Livery Switcher](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Rendered directly by Bob-C in pure ISO C23 (`bobc render --mode pbr --anim-clip abyssal_dive --frames 16 --fps 10 --out bathyscaphe_dive_pbr.gif`) with **zero FFmpeg**: 8-channel `abyssal_dive` clip driving twin articulated brass manipulator arms, spinning 5-blade shrouded bronze screw, blooming iridescent sonar array & flaring ballast vents (morph targets), pitching hydroplanes, sweeping searchlight turret & `STEP` sonar beacon | Native `--camera macro_viewport` close-up through the thick refractive crystal-quartz dome (`transmission=0.95`, `ior=1.54`, `dispersion=0.055`, Beer-Lambert cyan glass volume + museum softbox catchlight) revealing the crimson velvet captain's chair (`sheen=0.88`), spoked brass helm wheel, unlit illuminated compass binnacle & 32 GPU-instanced hex bezel bolts (plus `Abyssal Cobalt` livery in [`docs/assets/bathyscaphe_cobalt_variant_pbr.png`](docs/assets/bathyscaphe_cobalt_variant_pbr.png)) |

| [Da Vinci Mechanical Ornithopter — Florentine Walnut](deliverables/davinci_ornithopter/davinci_ornithopter.pipe) (`100/100`, `ALL 17 EXT`, `KHR_mesh_quantization`, `USDZ=64B`) | [Zero-FFmpeg Articulated PBR Flapping Animation (`--anim-clip`)](deliverables/davinci_ornithopter/davinci_ornithopter.pipe) (`16-Frame CPU PBR GIF`) | [Clockwork Spur-Gear Drive & Backlit Parchment Macro](deliverables/davinci_ornithopter/davinci_ornithopter.pipe) (`--camera macro_gearbox` + `Medici Crimson`) |
| :---: | :---: | :---: |
| ![Da Vinci Ornithopter Studio PBR](docs/assets/ornithopter_studio_pbr.png) | ![Da Vinci Ornithopter Flapping Flight Animated PBR GIF](docs/assets/ornithopter_flight_pbr.gif) | ![Da Vinci Ornithopter Clockwork Gearbox Macro](docs/assets/ornithopter_macro_gearbox.png) |
| **ALL 17 official glTF 2.0 extensions (`KHR_mesh_quantization` + `extensionsRequired` + 64B OpenUSD `.usdz`)**: sunlit backlit oiled-parchment bat-rib wings (`KHR_materials_diffuse_transmission`), sculpted open-truss walnut boat, optical glass bow astrolabe, 3 liveries (`Florentine Walnut` / `Medici Crimson` / `Venetian Verdigris`), 132× GPU instances & QEM **29,108 -> 14,586 -> 7,396 tris** ([Live 3D + Livery Switcher](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Rendered directly by Bob-C in pure ISO C23 (`bobc render --mode pbr --anim-clip ornithopter_flight --frames 16 --fps 10 --out ornithopter_flight_pbr.gif`) with **zero FFmpeg**: live `CUBICSPLINE` flapping wings, aeroelastic wing-flex morph targets, spinning brass involute spur gear, pitching fan tail & `STEP`-snapped wind vane | Native `--camera macro_gearbox` close-up of the meshing involute brass & bronze clockwork gears (`aniso_rot=90`), Florentine brass-capped glowing alabaster oil lantern, curved steamed-ash fuselage U-ribs with GPU-instanced rivets & leather pilot cradle (plus `Medici Crimson` variant in [`docs/assets/ornithopter_crimson_variant_pbr.png`](docs/assets/ornithopter_crimson_variant_pbr.png)) |

| [18th-Century Royal Galleon Tall Ship — Royal Navy Gold](deliverables/royal_galleon/royal_galleon.pipe) (`100/100`, `ALL 16 EXT`, `USDZ=64B`) | [Live Keyframe Action Pose (`--anim-time 1.2`)](deliverables/royal_galleon/royal_galleon.pipe) (`CUBICSPLINE` Heeled Hull + Billowing Sails!) | [Same Asset Switched to `Crimson Armada` (`--mat-variant`)](deliverables/royal_galleon/royal_galleon.pipe) & [Stern Gallery Macro](deliverables/royal_galleon/royal_galleon.pipe) |
| :---: | :---: | :---: |
| ![Royal Galleon Studio PBR](docs/assets/galleon_studio_pbr.png) | ![Royal Galleon Mid-Gust Action Pose PBR](docs/assets/galleon_action_gust_pbr.png) | ![Royal Galleon Crimson Armada Variant PBR](docs/assets/galleon_armada_variant_pbr.png) |
| **ALL 16 official glTF 2.0 extensions + 64-byte-aligned OpenUSD `.usdz`**: sunlit backlit translucent linen sails & alabaster stern lantern (`KHR_materials_diffuse_transmission`), sculpted cutwater tumblehome oak hull, recessed teak waist deck, full standing rigging, 128× GPU instances (`20` bronze cannons + `48` hull studs + `60` V-bow/wake foam crests) & QEM **19,002 -> 9,832 -> 5,430 tris** ([Live 3D + Livery Switcher](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Native **`bobc render --anim-time 1.2 --camera action_gust_cam`** evaluating the 6-channel `galleon_voyage` clip live in C23: heeled oak hull (`ship_hull`), hierarchically swung main yardarm (`main_yard_arm`), morphed billowing canvas sails (`sail_billow=0.95`), lockstep-posed GPU-instanced cannons/studs, turned helm wheel, deflected rudder & `STEP`-snapped swallowtail pennant | Zero-duplication **`KHR_materials_variants`** (`Royal Navy Gold` / `Crimson Armada` / `Obsidian Corsair`) rendered via `bobc render --mat-variant "Crimson Armada"` — shifting hull to crimson lacquer and sails to sunset-amber translucency (plus `--camera macro_stern_gallery` close-up in [`docs/assets/galleon_macro_stern.png`](docs/assets/galleon_macro_stern.png)) |

| [Kyoto Five-Tier Pagoda Shrine — Vermilion Imperial](deliverables/kyoto_pagoda/kyoto_pagoda.pipe) (`100/100`, `ALL 15 EXT`, `USDZ=64B`) | [Same Asset Switched to `Golden Kinkaku` (`--mat-variant`)](deliverables/kyoto_pagoda/kyoto_pagoda.pipe) (`KHR_materials_variants` + USD `variantSet`) | [Sanctuary Gateway, Jade Lantern, Raden Pearl & Curling Incense Macro](deliverables/kyoto_pagoda/kyoto_pagoda.pipe) (`--camera macro_sanctuary`) |
| :---: | :---: | :---: |
| ![Kyoto Pagoda Shrine Vermilion Imperial PBR](docs/assets/pagoda_studio_pbr.png) | ![Kyoto Pagoda Shrine Golden Kinkaku Variant PBR](docs/assets/pagoda_kinkaku_variant_pbr.png) | ![Kyoto Pagoda Shrine Sanctuary Macro](docs/assets/pagoda_macro_sanctuary.png) |
| **ALL 15 official glTF 2.0 extensions + 64-byte-aligned OpenUSD `.usdz`**: authentic 3-bay cinnabar urushi lacquer columns (`clearcoat_roughness=0.028`), sweeping upturned patinated bronze eaves (`aniso_rot=90`), 9-ring gilded bronze `sorin` finial, 120× GPU instances (`64` brackets + `20` corner finials + `36` Zen cobbles), 5ch `kyoto_twilight` & QEM **40,512 -> 20,820 -> 10,994 tris** ([Live 3D + Livery Switcher](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Zero-duplication **`KHR_materials_variants`** + OpenUSD **`variantSet "livery"`** switching (`Vermilion Imperial` / `Golden Kinkaku` / `Moonlit Cedar`) rendered natively via `bobc render --mat-variant "Golden Kinkaku"` — transforming the pagoda into brushed gold leaf (`aniso_rot=45`, `clearcoat_roughness=0.045`) and dark obsidian slate roofs | Native `bobc render --camera macro_sanctuary` close-up of the open *giboshi*-flanked sanctuary gateway, continuous morphing incense ribbon (`incense_sway`/`incense_curl`), iridescent mother-of-pearl `raden` medallion, gold-sheen brocade banners (`sheen_color`, `sheen_roughness=0.22`), articulated gilded prayer wheel & volumetric emerald jade Toro lantern |

| [Victorian 4-4-0 Steam Locomotive — Royal Crimson](deliverables/steam_locomotive/steam_locomotive.pipe) (`100/100`, `ALL 15 EXT`, `3 Liveries`) | [Same GLB Switched to `Emerald Express` (`KHR_materials_variants`)](deliverables/steam_locomotive/steam_locomotive.pipe) (`--mat-variant`) | [Valve Gear, Crosshead & Brass Rivets Macro](deliverables/steam_locomotive/steam_locomotive.pipe) (`--camera macro_valve_gear`) |
| :---: | :---: | :---: |
| ![Victorian Steam Locomotive Royal Crimson PBR](docs/assets/loco_studio_pbr.png) | ![Victorian Steam Locomotive Emerald Express Variant PBR](docs/assets/loco_emerald_variant_pbr.png) | ![Victorian Steam Locomotive Valve Gear Macro](docs/assets/loco_macro_valve_gear.png) |
| **ALL 15 official glTF 2.0 extensions in 1 GLB**: 3 switchable historic liveries (`Royal Crimson`, `Emerald Express`, `Midnight Iron`) preserved across QEM **34,516 -> 19,160 -> 9,960 tris**, hollow brass headlamp with Fresnel crystal lens (`dispersion` + `volume`), 124× GPU instances (`96` radial rivets + `28` sleepers), morphing steam plume (`plume_billow`, `plume_drift`) & 6ch `steam_express` ([Live 3D + Livery Switcher](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Zero-duplication **`KHR_materials_variants`** livery switching rendered natively via `bobc render --mat-variant "Emerald Express"` — swaps boiler, cab, tender & spoked driving wheels instantaneously while keeping brass domes, rivets, copper feedwater pipe & valve gear intact | Native `bobc render --camera macro_valve_gear` close-up of steel piston rod & crosshead block, connecting/coupling rods, spoked driving wheels, radial GPU-instanced brass rivets along boiler bands, copper feedwater pipe & oak-sleeper steel track |

| [9-Foot Concert Grand Piano](deliverables/concert_grand_piano/concert_grand_piano.pipe) (`100/100`, `CUBICSPLINE`+`STEP`, `3 Cams`, `ALL 14 EXT`) | [88-Key Ivory/Ebony Deck, Crystal Lamp & Sheet Music Macro](deliverables/concert_grand_piano/concert_grand_piano.pipe) (`149× GPU Inst` + `Morphs`) |
| :---: | :---: |
| ![Concert Grand Piano PBR](docs/assets/piano_studio_pbr.png) | ![Concert Grand Piano Keyboard & Crystal Lamp Macro](docs/assets/piano_macro_keyboard.png) |
| **ALL 14 glTF extensions + `CUBICSPLINE`/`STEP` + 3 Named Cameras in 1 GLB (808 KB!)**: concave S-curve ebony clearcoat rim (`polygon()` + hole), Sitka spruce soundboard (`KHR_texture_transform`), bronzed cast-iron harp (`aniso=0.68`, 4 acoustic holes), 2-morph vibrating strings (`CUBICSPLINE` weights), lid & sustain pedal (`CUBICSPLINE`), 3 articulated chord keys (`STEP`), 149× GPU instances, 3 named `cameras[]` & QEM **12,312 -> 6,876 -> 3,762** ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up of the 88-key beveled ivory & ebony keyboard deck (2-3-2-3 octave layout + crimson felt keybed strip `sheen=0.94`), gloss fallboard, filigree music desk holding open sheet music, brass-stemmed cut-crystal pianist's lamp (`transmission` + `volume` + `iridescence` + `dispersion` + `emissiveStrength=3.6`) & unlit emerald tuner jewel |

| [Antique Brass & Holographic Celestial Orrery](deliverables/celestial_orrery/celestial_orrery.pipe) (`100/100`, `ALL 14 EXT`, `Morphs`, `120× GPU Inst`) | [Sapphire Volumetric Earth, Morphing Solar Corona & Brass Gears Macro](deliverables/celestial_orrery/celestial_orrery.pipe) (`unlit` + `uv_transform`) |
| :---: | :---: |
| ![Antique Brass Celestial Orrery PBR](docs/assets/orrery_studio_pbr.png) | ![Celestial Orrery Sapphire Earth & Clockwork Gears Macro](docs/assets/orrery_macro_sun_gears.png) |
| **ALL 14 official glTF 2.0 extensions + Morph Targets in 1 GLB (1.2 MB!)**: turned Georgian walnut drum (`KHR_texture_transform` + ORM + `TANGENT`), midnight velvet (`sheen=0.92`), unlit cyan holographic ecliptic rings & 48 GPU constellation stars (`KHR_materials_unlit`), 72 GPU zodiac studs, morphing solar corona (`solar_flare_expand`/`solar_pulse_twist`) & 5ch nested `orrery_orbit` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up of Beer-Lambert volumetric sapphire Earth (`ior=1.66`, `dispersion=0.82`) refracting the HDR `6.2` solar core & meshing involute brass clockwork gears (`aniso=0.80`), surrounded by the iridescent morphing solar corona, nested silver Moon & unlit cyan holographic orbits |

| [Cutaway High-Bypass Jet Turbofan Engine](deliverables/jet_turbofan/jet_turbofan.pipe) (`100/100`, `Morph Targets`, `ALL 12 EXT`, `88× GPU Inst`) | [Heat-Blued Inconel Combustor, Plasma Turbine & Morphing Nozzle Macro](deliverables/jet_turbofan/jet_turbofan.pipe) (`targets[]` + `"weights"` anim) |
| :---: | :---: |
| ![Cutaway Jet Turbofan PBR](docs/assets/turbofan_studio_pbr.png) | ![Jet Turbofan Combustor & Morphing Nozzle Macro](docs/assets/turbofan_macro_core.png) |
| **glTF 2.0 Morph Targets + ALL 12 official extensions in 1 GLB (718 KB!)**: variable-area afterburner exhaust nozzle with 2 live blend shapes (`afterburner_open`, `thrust_vector_up`) animated via `"weights"` alongside 720° `fan_rotor` spin, **88× GPU-instanced bolts & radial bypass vanes**, volumetric sapphire sight-glasses & QEM LOD morph preservation ([Live 3D + Morph Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up of iridescent heat-blued Inconel combustor (`KHR_materials_iridescence`), molten plasma core (`emissiveStrength=3.6`) behind dark Inconel flame-tube ribs & turbine vanes, brushed copper manifolds, 64 GPU-instanced hex bolts & taper-aligned chrome nozzle actuators |

| [Brass & Diamond Optical Prism Spectrometer](deliverables/optical_spectrometer/optical_spectrometer.pipe) (`100/100`, `ALL 12 EXT`, `108× GPU Inst`) | [Equilateral Flint Dispersion Prism & 108× GPU Knurl Macro](deliverables/optical_spectrometer/optical_spectrometer.pipe) (`dispersion` + `specular`) |
| :---: | :---: |
| ![Brass Optical Prism Spectrometer PBR](docs/assets/spectrometer_studio_pbr.png) | ![Optical Flint Dispersion Prism Macro](docs/assets/spectrometer_macro_prism.png) |
| **ALL 12 official glTF 2.0 extensions in 1 GLB (842 KB!)**: equilateral flint dispersion prism (`dispersion=0.95`), diamond calibrator (`ior=2.42`, `dispersion=1.15`), sapphire-tinted specular ebony tray & pearl (`KHR_materials_specular`), **108× GPU-instanced degree ticks & knurls**, HDR `8.5` slit lamp & 3ch `spectrometer_sweep` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up of Abbe chromatic spectral edge fringing inside the equilateral flint prism over crimson velvet (`sheen=0.92`), reflected across the radially brushed silver degree circle with 72 engraved index ticks & 36 brass knurl studs (`EXT_mesh_gpu_instancing`) |

| [Alpine Windmill & Forest Biome Diorama](deliverables/alpine_windmill/alpine_windmill.pipe) (`100/100`, `ALL 10 EXT`, `94× GPU Inst`) | [Windmill Sails, Stone Steps & Footbridge Macro](deliverables/alpine_windmill/alpine_windmill.pipe) (`EXT_mesh_gpu_instancing` + `sheen`) |
| :---: | :---: |
| ![Alpine Windmill Diorama PBR](docs/assets/windmill_studio_pbr.png) | ![Alpine Windmill Sails & Forest Macro](docs/assets/windmill_macro_sails.png) |
| **94 hardware GPU instances** (`EXT_mesh_gpu_instancing`: 28 spruce trunks + 28 canopies + 22 mossy boulders + 16 oak posts from 4 prototypes, 5,864 tris total!), `COLOR_0` sculpted alpine terrain, volumetric turquoise Beer-Lambert stream, oxidized copper weathervane & 360° `windmill_breeze` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up of weathered plaster tower, timber gallery & cast-iron hub clearing linen `sheen=0.85` sails, glowing HDR cottage windows (`emissiveStrength=4.6`), arched oak footbridge & GPU-instanced alpine spruce forest |

| [Trinocular Research Microscope](deliverables/research_microscope/research_microscope.pipe) (`100/100`, `ALL 9 KHR`, `microscope_inspect`) | [Volumetric Ruby Crystal, Emerald Condenser & Iridescent Ti Clips Macro](deliverables/research_microscope/research_microscope.pipe) (`volume` + `iridescence`) |
| :---: | :---: |
| ![Trinocular Research Microscope PBR](docs/assets/microscope_studio_pbr.png) | ![Volumetric Ruby Crystal & Iridescent Optics Macro](docs/assets/microscope_macro_optics.png) |
| Pearl-ivory clearcoat C-arm, gunmetal cast-iron base (`COLOR_0` AO + ORM), 4-objective revolving turret, dual 35° binocular eyepieces, amber immersion-oil vial (`KHR_materials_volume`) & 4ch `microscope_inspect` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up of Beer-Lambert volumetric ruby specimen (`ior=1.76`) illuminated by HDR Köhler LED through emerald Abbe condenser (`KHR_materials_volume`), heat-blued Airy iridescent Ti clips (`KHR_materials_iridescence`) & brushed AR objectives |

| [Brass Equatorial Refractor Telescope](deliverables/brass_telescope/brass_telescope.pipe) (`100/100`, `COLOR_0` AO, `ALL 7 KHR`) | [Equatorial Mount, Finder Scope & HDR Reticle Macro](deliverables/brass_telescope/brass_telescope.pipe) (`aniso=0.84`, `emissive=6.5`) |
| :---: | :---: |
| ![Brass Equatorial Refractor Telescope PBR](docs/assets/telescope_studio_pbr.png) | ![Equatorial Mount & Finder Scope Macro](docs/assets/telescope_macro_mount.png) |
| Fluted 12-groove cast-iron Doric pier (`bake_ao` + `vcol_grad` -> `COLOR_0` `0.08..0.99` preserved across QEM LOD0/1/2), mahogany eyepiece tray, achromatic doublet (`ior=1.52`), velvet baffles (`sheen=0.90`) & 4ch `telescope_slew` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up of brushed lacquered brass OTA (`aniso=0.84`), dual-ring 8×50 finder scope reflecting HDR red night-vision reticle (`emissiveStrength=6.5`), knurled focuser & polar equatorial head |

| [Vintage Rangefinder Camera](deliverables/vintage_camera/vintage_camera.pipe) (`100/100`, `ALL 7 KHR`, `camera_shutter`) | [50mm f/1.4 Flint Glass & 8-Blade Diaphragm Macro](deliverables/vintage_camera/vintage_camera.pipe) (`ior=1.62`, `aniso=0.82`) |
| :---: | :---: |
| ![Vintage Rangefinder Camera PBR](docs/assets/camera_studio_pbr.png) | ![50mm f/1.4 Lens Optics Macro](docs/assets/camera_macro_lens.png) |
| Brushed satin-chrome deck (`aniso=0.82`), Vulcanite leatherette (`sheen` + ORM), HDR amber meter (`emissiveStrength=6.5`), articulated advance lever, focus ring & shutter dial ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up through curved `ior=1.62` flint-glass element revealing recessed blued-steel 8-blade optical iris, slim brass filter ring & knurled focus barrel |

| [Grand Tourer Supercar](deliverables/grand_tourer/grand_tourer.pipe) (`100/100`, `6 KHR`, `cameras[]`, `tourer_showcase`) | [Forged 5-Twin-Spoke Rim & Gold Caliper Macro](deliverables/grand_tourer/grand_tourer.pipe) (`aniso=0.82`, `ORM`, `TANGENT`) |
| :---: | :---: |
| ![Grand Tourer Supercar PBR](docs/assets/tourer_studio_pbr.png) | ![Grand Tourer Forged Wheel Macro](docs/assets/tourer_macro_wheel.png) |
| Mid-engine Rosso Corsa clearcoat coupe, carbon aero kit, Alcantara `sheen=0.88` interior, `ior=1.52` canopy, dihedral scissor doors & `tourer_showcase` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up of brushed anisotropic (`KHR_materials_anisotropy`) forged monoblock rim, center-lock boss, circular wheel arch & 6-piston racing-gold caliper |

| [6×6 Mars Expedition Rover](deliverables/expedition_rover/expedition_rover.pipe) (`100/100`, `36 nodes`, `12ch rover_traverse`, `20 ORM`) | [Mastcam-Z Multi-Coated Optics Macro](deliverables/expedition_rover/expedition_rover.pipe) (`ior=1.52`, `clearcoat`, `ORM`) |
| :---: | :---: |
| ![6x6 Mars Expedition Rover PBR](docs/assets/rover_studio_pbr.png) | ![Mars Rover Mastcam-Z Optics Macro](docs/assets/rover_macro_mastcam.png) |
| Rocker-bogie titanium suspension, 6 chevron wheels, 4-wheel counter-steer, gold Kapton MLI, MMRTG, baked ORM + PNG dedup & `rover_traverse` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Close-up of articulated pan/tilt Mastcam-Z turret: weathered aerospace housing, machined brass bezels, sapphire-coated sensors & clear `ior=1.52` lenses |

| [Skinned EVA Astronaut Explorer](deliverables/astronaut_explorer/astronaut_explorer.pipe) (`100/100`, `17 joints`, `walk_cycle` + `wave_hello`) | [Luxury Chronograph Watch](deliverables/chronograph_watch/chronograph_watch.pipe) (`100/100`, `15 nodes`, `clockwork_sweep`) |
| :---: | :---: |
| ![Skinned EVA Astronaut Explorer PBR](docs/assets/astronaut_studio_pbr.png) | ![Luxury Chronograph Watch PBR](docs/assets/watch_studio_pbr.png) |
| 17-bone glTF 2.0 `skins[]`, 4-bone smooth LBS + rigid helmet/PLSS, `TANGENT` normal map, `walk_cycle` & `wave_hello` across QEM LOD0/1/2 ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Anisotropic brushed steel (`aniso=0.78`), concave lugs, domed sapphire (`ior=1.77`), open-heart `gear(18)` & `clockwork_sweep` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) |

| [Italian E61 Espresso Machine](deliverables/espresso_machine/espresso_machine.pipe) (`100/100`, `17 nodes`, `brew_cycle`) | [5-Axis Animated Robot Arm](deliverables/robot_arm/robot_arm.pipe) (`100/100`, `12 nodes`, `pick_and_place`) |
| :---: | :---: |
| ![Italian E61 Espresso Machine PBR](docs/assets/espresso_studio_pbr.png) | ![5-Axis Robot Arm PBR](docs/assets/robot_arm_studio_pbr.png) |
| Mirror-chrome E61 boiler, walnut side panels (baked albedo + normal PNGs), articulated brew lever/wand/portafilter & `brew_cycle` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | 5-axis kinematic chain with zero hinge drift, 2 baked normal maps, `pick_and_place` (6ch) & watertight QEM LOD0/1/2 ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) |

| [Photoreal Utility Tractor (v3)](deliverables/tractor/tractor_photoreal.pipe) (`100/100`, `36,312 tris`, `KHR=3`) | [Beyond-Blender Courtyard Showcase](examples/beyond_blender_showcase.pipe) (`29/29 WT`, `59.99 ms` GLB) |
| :---: | :---: |
| ![Photoreal Tractor PBR](docs/assets/photoreal_studio_pbr.png) | ![Beyond-Blender Showcase PBR](docs/assets/beyond_blender_showcase_pbr.png) |
| Concave fenders, clearcoat enamel, refractive glass cab, weathered mud/wear + animated drivable game twin `drive_turn` ([Live 3D + Animation](https://olgunozoktas.github.io/bob-c/live_showcase.html)) | Voronoi Cell Fracture + 6-DOF Physics, Geodesic Wireframe, Sapling Tree, Spiral Stairs, Archimesh Window/Door, Screw & Bezier Array + FBX 7.4 ([3D PBR Viewer](https://olgunozoktas.github.io/bob-c/viewer3d.html?model=blender)) |

| [Modern Mediterranean Villa](examples/modern_villa.pipe) (`28/28 WT`, `2.45 ms`) | [Nordic A-Frame Cabin](examples/aframe_cabin.pipe) (`14/14 WT`, `2.11 ms`) |
| :---: | :---: |
| ![Modern Villa PBR](docs/assets/modern_villa_pbr.jpg) | ![A-Frame Cabin PBR](docs/assets/aframe_cabin_pbr.jpg) |
| Two-story concrete & glass villa, pool, pergola, solar roof & trees ([3D PBR Viewer](https://olgunozoktas.github.io/bob-c/viewer3d.html?model=villa)) | Hollow A-frame shell, glazed gable, stone chimney & firepit ([3D PBR Viewer](https://olgunozoktas.github.io/bob-c/viewer3d.html?model=cabin)) |

| [Farm Game 3D Asset Pack](examples/farm_game_pack.pipe) (`30/30 WT`, `8.51 ms`) | [6-DOF Physics: 45 Falling Apples](examples/physics_falling_apples.pipe) (`46/46 WT`, `65.9 ms`) |
| :---: | :---: |
| ![Farm Game Pack PBR](docs/assets/farm_game_pack_pbr.jpg) | ![Physics 45 Apples PBR](docs/assets/physics_falling_apples_pbr.png) |
| Red barn, silo, windmill, tractor, hay bales, pumpkins & fence ([3D PBR Viewer](https://olgunozoktas.github.io/bob-c/viewer3d.html?model=farm)) | 45 glossy apples settling into a concave ceramic bowl — 18.7x–42.5x faster than Bob v1.4 ([3D PBR Viewer](https://olgunozoktas.github.io/bob-c/viewer3d.html?model=apples)) |

---

## Visual Benchmark Charts & Verified Results

Generated deterministically via [`bench/generate_charts.py`](bench/generate_charts.py) from paired Cold CLI + `wait4(2)` Peak RSS benchmark JSON against pinned **Bob v1.4**, **Bob v1.3.3** (`Bndrwe/bob`), **Sculta v0.6.0** (`wrong-nebula/sculta`), and published **Blender 4.0.2** reference baselines — full report in [`bench/BENCHMARK_REPORT.md`](bench/BENCHMARK_REPORT.md):

![Bob-C Wave 12 Beyond-Blender Generators, FBX 7.4 & Footprint Benchmark](docs/assets/bench_beyond_blender.svg)

![Bob-C Wave 12 vs Bob v1.4 Physics, Modeling, Turbo Fast Render & PBR Benchmark](docs/assets/bench_bob_v14.svg)

![Bob-C Modeling Performance vs Bob v1.3.3 and Sculta v0.6.0](docs/assets/bench_speed_geomean.svg)

![Real-World 3D Scenes Benchmark: Mac Studio, Modern Villa, A-Frame Cabin & Farm Game Pack](docs/assets/bench_realworld_scenes.svg)

![Native C23 Zero-Dependency Image-to-3D Performance](docs/assets/bench_img23d.svg)

![Wave 10 PBR CPU Path Tracing and Fast Render Benchmark](docs/assets/bench_pbr_render.svg)

![AI Agent Control Channel Latency and Throughput](docs/assets/bench_agent_channels.svg)

![Binary Size, Freestanding WASM and Peak RAM Footprint](docs/assets/bench_footprint.svg)

### 1. Modeling Engine vs Bob v1.3.3 & Sculta v0.6.0

| Metric | Bob-C Static (musl) | Bob-C In-Process (`libbobc`) | Bob v1.3.3 (musl) | Sculta v0.6.0 (musl) |
| --- | ---: | ---: | ---: | ---: |
| **Native Binary Size** (incl. MCP + `batch` + `serve`) | **730 KB** | `libbobc.a` / `.so` | 1,220 KB (no MCP) | 7,418 KB CLI + 7,166 KB MCP |
| **Freestanding WASM Size** (zero Node.js) | **330 KB** SIMD128 / **335 KB** scalar | — | N/A | ~3,000 KB (wasm-pack) |
| **32-Task Watertight & Exact Genus** | **32/32 (100%)** | **32/32 (100%)** | 32/32 (100%) | 32/32 (100%) |
| **42 Official Bob v1.3.3 Examples** | **42/42 (601/601 parts WT)** | **42/42 (100%)** | 42/42 | Partial |
| **32-Task Geomean Speed** | **1.260x vs Bob (25/32 wins) / 2.362x vs Sculta (32/32 sweep)** | **3.819x vs Bob / 7.158x vs Sculta (32/32 sweep)** | 1.000x (ref) | 0.533x vs Bob |
| **`plate_160cuts` (160 holes, g=160)** | **11.73 ms** (**3.45 MiB** RAM) | **11.37 ms** (AVX2) | 44.23 ms (8.70 MiB) | 109.98 ms (12.55 MiB) |
| **Peak RSS on `pipe_tee`** | **2.07 MiB** | — | 2.70 MiB | 5.89 MiB |

### 2. AI Agent Control Channel Latency & Throughput (5-Step Parametric CAD Loop)
Measured across 20 trials varying plate width `w` on **every** iteration (executing real CSG booleans on the edited plate while reusing the warm LRU cache for the unchanged boss; 5-step `eval(v1) -> eval(v2) -> verify(no_overlap + 4-view visible) -> bom(mm) -> inspect` loop via [`bench/bench_agent_api.py`](bench/bench_agent_api.py)):

| Control Channel | P50 (5-step loop) | P95 | Per-Op P50 | Throughput | Speedup vs Cold CLI | Best For |
| --- | ---: | ---: | ---: | ---: | ---: | --- |
| **Cold Static CLI (5 spawns)** | **9.291 ms** | 9.690 ms | 1.858 ms | **538 ops/s** | **1.00x** | One-off CI & stateless shell |
| **Warm Loopback HTTP REST (`bobc serve`)** | **4.448 ms** | 4.654 ms | 0.890 ms | **1,124 ops/s** | **2.09x** | Agents + live browser UI + Godot/Defold/cURL |
| **Shell NDJSON (`bobc batch --root`)** | **3.967 ms** | 4.226 ms | 0.793 ms | **1,260 ops/s** | **2.34x** | Fast shell agents (zero JSON-RPC boilerplate) |
| **Persistent MCP stdio (5 sequential calls)** | **3.939 ms** | 4.216 ms | 0.788 ms | **1,269 ops/s** | **2.36x** | Standard MCP hosts |
| **MCP `batch` tool (1 JSON-RPC round-trip)** | **3.572 ms** | 3.812 ms | 0.714 ms | **1,400 ops/s** | **2.60x** | Single-turn multi-step LLM workflows (saves 4 turns!) |

- **Zero-IPC Shared Library FFI (`libbobc.so` via Python `ctypes`, separate 2-eval parametric loop + bounds with varying `w`)**: **0.615 ms** P50 (**0.308 ms/eval**, **3,251 evals/s**) — ideal for Blender, Unity, Unreal Engine, and Python hosts.

### 3. Real-World 3D Scenes: Bob-C vs Bob v1.3.3 vs Sculta v0.6.0 (20 Paired Trials + Exact Child Peak RAM)
Identical portable `.pipe` scripts (`bench/fixtures/scenes_portable/`) verified on all three engines (`bench/bench_realworld_scenes.py` + `posix_spawnp`/`wait4(2)` Peak RSS):

| Real-World Scene | Bob-C Static (musl) | Bob v1.3.3 (musl) | Sculta v0.6.0 (musl) | Bob-C Advantage |
| --- | ---: | ---: | ---: | --- |
| **Mac Studio + Studio Display 5K** | **4.56 ms** · **1.70 MiB** | 5.36 ms · 2.07 MiB | 9.46 ms · 4.91 MiB | **1.18x vs Bob · 2.07x & 2.89x less RAM vs Sculta** |
| **Modern Villa (Pool + Pergola)** | **3.32 ms** · **1.70 MiB** | 3.23 ms · 1.70 MiB | 5.84 ms · 4.75 MiB | **Lowest RAM · 1.76x & 2.79x less RAM vs Sculta** |
| **Nordic A-Frame Cabin** | **3.81 ms** · **1.34 MiB** | 4.25 ms · 1.45 MiB | 7.57 ms · 4.87 MiB | **1.12x vs Bob · 1.99x & 3.63x less RAM vs Sculta** |
| **Farm Game 3D Asset Pack** | **3.60 ms** · **1.82 MiB** | 3.67 ms · 1.95 MiB | 5.47 ms · 5.00 MiB | **1.02x vs Bob · 1.52x & 2.75x less RAM vs Sculta** |

---

## Built for Games, Videos, Industrial CAD & AI Agents

### Game-Engine & Video Ready (Blender, Unity, Unreal Engine 5, Godot 4, Defold, Three.js)
- **Zero-IPC Shared Library & Engine Bridges**: `libbobc.so` / `libbobc.dylib` / `bobc.dll` with ready-to-use integrations in [`examples/blender_bridge.py`](examples/blender_bridge.py) (Blender `ctypes`), [`examples/unity_bobc.cs`](examples/unity_bobc.cs) (Unity C# `DllImport`), [`examples/godot_bobc.gd`](examples/godot_bobc.gd) (Godot 4 GDScript live HTTP), and [`examples/defold_bobc.lua`](examples/defold_bobc.lua) (Defold Lua + LOD export).
- **Optimized glTF 2.0 / GLB & OBJ**: Crease-angle smooth vertex normals, hash-deduplicated `(pos, normal, uv)` vertex sharing, automatic `TEXCOORD_0` UVs (authored `unwrap()` or triplanar projection), **automatic 16-bit `UNSIGNED_SHORT` indices** (`<= 65,534` verts), full PBR `metallicFactor` / `roughnessFactor` / `emissiveFactor` / `alphaMode: "BLEND"`, and OBJ `v/vt/vn`.
- **Automatic Multi-LOD Chains**: `--lod 0.5,0.25` generates `_LOD1`, `_LOD2` decimated assets automatically alongside every export (`bobc eval` & `bobc convert`).
- **360° Turntable Video & Compositing**: `--turntable --frames 36 --fps 24 --fast --aa -o spin.gif` (or `.y4m` video) + `--transparent` RGBA compositing (in both Draft and PBR path tracer) + built-in skeletons, walk/run/wave cycles, and GIF89a/Y4M encoders (zero FFmpeg/ImageMagick).
- **Procedural Detail**: `displace(amp, freq, seed)` normal-directed FBM surface displacement, `subsurf` (true Catmull-Clark), `deform` (`twist`, `taper`, `bend`, `shear`, `noise`), `terrain`, `scatter`, and `smooth_add` / `smooth_cut` / `smooth_intersect` Surface Nets.

### Engineering CAD & `.pipe` Language (Bob v1.3.3 + Sculta-Pipe + ManifoldCAD/BOSL2)
- **25+ Primitives**: `box`, `cyl`, `cone`, `sphere`, `ellipsoid`, `capsule`, `icosphere`, `torus`, `pipe`, `plane`, `hull`, `revolve`, `extrude2d` (with `twist`, `scale_top`, `divs`), `tube`, `arc_tube`, `sweep`, `loft` (full 3D), `sheet`, `gear`, `thread`, `text3d`, `terrain`, `counterbore`, `countersink`, `rib` / `gusset`.
- **Exact CSG & Topology**: Skewed-coordinate `RayGrid`, per-operand vertex-reuse `vmap`, overlap-clipped BVH, exact 2D `face_region` cutter, Jordan-Brouwer Union-Find, O(N) 2D axial through-prism cutter, `slice(z)` -> 2D sketch, `split_parts()` component decomposition, exact-90° rotation fast path, and `bobc convert IN -o a.glb,b.step,c.3mf --repair --center --lod 0.5`.
- **15+ Export Codecs**: GLB, glTF, STL (bin/ascii), OBJ, 3MF, STEP AP214, USDA, USDZ, PLY, OFF, AMF, DAE, X3D, WRL, and 3-view orthographic SVG with `--callouts` and ISO `--fit H7/g6` tolerances.

### Ultra-Fast Sandboxed AI Agent Interfaces
- **Shell NDJSON (`bobc batch --root DIR --max-mem MB`)**: Keeps one warm process + LRU cache alive; reads 1 JSON command per line (`{"cmd":"eval","script":"..."}`, `verify`, `bom`, `inspect`, `export`, `render`, `sweep`) and replies with 1 strict single-line JSONL object containing `elapsed_ms` — **2.34x faster than cold CLI** with zero JSON-RPC framing overhead and strict canonical `--root` path sandboxing.
- **12-Tool Sandboxed MCP (`bobc mcp --root DIR --max-mem MB`)**: Zero Node.js, dual framing (newline JSON-RPC 2.0 & `Content-Length`), exposes `spec`, `eval`, `tx`, `inspect`, `measure`, `verify`, `bom`, `render` (2x SSAA + inline base64 PNG), `export`, `sweep`, `live_preview`, and **`batch`** (executes multi-step pipelines in **ONE** round-trip, **2.60x faster than cold CLI** while saving 4 LLM turns).
- **Warm Loopback HTTP REST API (`bobc serve model.pipe --port 8765`)**: `POST /api/eval` (raw `.pipe` body <= 2 MiB, zero JSON escaping), `POST /api/verify?no_overlap=1&require_visible=1` (4-view visibility + overlap gate), `GET /api/bom?unit=mm`, `GET /api/model.glb`, `GET /api/render.png` — updates the live browser viewport simultaneously.

---

## Quick Start

### Build & Verify (Linux / macOS / Windows via CMake)

```bash
# Release (AVX2+FMA on x86_64, NEON on Apple Silicon/ARM64, scalar fallback everywhere) + libbobc shared lib
cmake --preset release && cmake --build --preset release -j
ctest --preset release --output-on-failure

# Portable static musl CLI (Linux, ~730 KB single file with 256 KiB slab arena)
cmake --preset release-static && cmake --build --preset release-static -j

# Freestanding WebAssembly (zero Node.js / npm)
bash tools/build_wasm.sh

# Full verification gate (unit + stress + MCP/batch/REST/FFI + WASM 0-v128 + TLC + CBMC + ASan/UBSan + TSan + reproducibility)
bash tools/verify.sh all
```

### Example CLI & Agent Commands

```bash
# Self-diagnostics
./build/release/bobc doctor --json

# Ultra-fast persistent Shell NDJSON agent pipeline (sandboxed to ./workspace)
printf '{"cmd":"eval","script":"p = box(2,2,0.5) | cut(cyl(0.3,1)) | mat(\\"aluminum\\")"}\n{"cmd":"verify","no_overlap":true}\n{"cmd":"export","out":"part.glb"}\n' \
  | ./build/release/bobc batch --root ./workspace --max-mem 256

# Warm loopback HTTP REST API + Live Preview (curl or any agent/game engine)
./build/release/bobc serve model.pipe --port 8765
curl -s -X POST http://127.0.0.1:8765/api/eval --data-binary @model.pipe
curl -s -X POST "http://127.0.0.1:8765/api/verify?no_overlap=1&require_visible=1"
curl -s "http://127.0.0.1:8765/api/bom?unit=mm"

# Game-ready multi-part GLB + automatic LOD1 & LOD2 (pass --scene for all parts; omitting --scene exports last part only)
./build/release/bobc eval model.pipe --scene --json -o hero.glb --lod 0.5,0.25

# 360-degree anti-aliased turntable GIF / Y4M video
./build/release/bobc render model.pipe --fast --aa --turntable --frames 36 --fps 24 -o spin.gif

# Sandboxed 12-tool Agent-First MCP server (incl. single-turn `batch`)
./build/release/bobc mcp --root ./workspace --max-mem 256
```

---

## Freestanding WebAssembly & Browser Studio

Open `docs/` locally with any static file server (zero Node.js):

```bash
python3 -m http.server 8088 --directory docs --bind 127.0.0.1
```

- `docs/bobc_simd128.wasm` (330 KB): WebAssembly SIMD128 build.
- `docs/bobc_scalar.wasm` (335 KB): Pure baseline WASM verified to contain **0 `v128` instructions**.
- `docs/index.html` & `docs/worker.js`: Auto-detecting Web Worker CAD & progressive path-tracing studio with instant cancellation and local GLB/STL/OBJ/3MF/STEP/SVG/PNG export.

---

## Verification & Documentation

- **[`REFERENCE.md`](REFERENCE.md)** — Full CLI, C23/C++20 API, `.pipe` language, Shell NDJSON, HTTP REST, and MCP manual.
- **[`FEATURE_PARITY.md`](FEATURE_PARITY.md)** — Feature-by-feature comparison vs Bob v1.3.3 and Sculta v0.6.0.
- **[`bench/BENCHMARK_REPORT.md`](bench/BENCHMARK_REPORT.md)** — Complete 32-task, 7-fixture, 6-channel AI Agent API, in-process, and Chromium WASM benchmark report.
- **[`formal/README.md`](formal/README.md)** — Formal verification matrix: TLA+/TLC (`1573` states, `0` errors), CBMC (`0/231` failed), Clang ASan/UBSan & TSan (all PASS), plus honest toolchain-blocked status for AnTT / AnTT-Polyglot.
- **[`dist/SHA256SUMS.txt`](dist/SHA256SUMS.txt)** & **[`dist/bobc.sbom.cdx.json`](dist/bobc.sbom.cdx.json)** — Reproducible artifact checksums and CycloneDX SBOM.

## License

[MIT](LICENSE)
