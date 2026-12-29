# Bob-C — Fast, Watertight, Agent-First 3D CAD, CSG, Game Asset & Path-Tracing Engine in ISO C23 + WebAssembly

[![C23](https://img.shields.io/badge/C-ISO%20C23-blue.svg)](#quick-start)
[![WASM](https://img.shields.io/badge/WASM-330%20KB%20Zero--Node-purple.svg)](#freestanding-webassembly--browser-studio)
[![License: MIT](https://img.shields.io/badge/License-MIT-green.svg)](LICENSE)

**Bob-C** is a portable, zero-dependency **ISO C23** procedural 3D modeling, exact CSG boolean, CAD drafting, game-asset export, and PBR CPU path-tracing engine that ships as:
- A single **710 KB** static musl CLI (`bobc`) / **598 KB** glibc CLI with **built-in sandboxed 11-tool MCP server** (`bobc mcp --root DIR`) and **zero-dependency loopback studio** (`bobc serve`),
- An embeddable **C23 / C++20 static library** (`libbobc.a` + `include/bobc/bobc.h`),
- **Freestanding WebAssembly** (`docs/bobc_simd128.wasm` **330 KB** & `docs/bobc_scalar.wasm` **335 KB** with verified **0 `v128` SIMD instructions** and **zero Node.js / npm / bundlers**).

Runs natively across **Linux (x86_64/ARM64)**, **macOS (Apple Silicon NEON + Intel)**, **Windows (MSVC/MinGW Win32 threads & AVX2)**, and **any modern browser**.

---

## Highlights & Verified Benchmarks

Head-to-head on **20 balanced paired trials** against pinned **Bob v1.3.3** (`Bndrwe/bob`) and **Sculta v0.6.0** (`wrong-nebula/sculta`) — full methodology and raw data in [`bench/BENCHMARK_REPORT.md`](bench/BENCHMARK_REPORT.md):

| Metric | Bob-C Static (musl) | Bob-C In-Process (`libbobc`) | Bob v1.3.3 (musl) | Sculta v0.6.0 (musl) |
| --- | ---: | ---: | ---: | ---: |
| **Native Binary Size** (incl. MCP + `serve`) | **710 KB** | `libbobc.a` | 1,220 KB (no MCP) | 7,418 KB CLI + 7,166 KB MCP |
| **Freestanding WASM Size** (zero Node.js) | **330 KB** SIMD128 / **335 KB** scalar | — | N/A | ~3,000 KB (wasm-pack) |
| **32-Task Watertight & Exact Genus** | **32/32 (100%)** | **32/32 (100%)** | 32/32 (100%) | 32/32 (100%) |
| **42 Official Bob v1.3.3 Examples** | **42/42 (601/601 parts WT)** | **42/42 (100%)** | 42/42 | Partial |
| **32-Task Geomean Speed** | **1.256x vs Bob / 2.340x vs Sculta (32/32 sweep)** | **4.741x vs Bob / 8.830x vs Sculta (32/32 sweep)** | 1.000x (ref) | 0.537x vs Bob |
| **`plate_160cuts` (160 holes, g=160)** | **11.99 ms** (**3.52 MiB** RAM) | — | 44.57 ms (8.70 MiB) | 110.39 ms (12.53 MiB) |
| **Peak RSS on `pipe_tee`** | **2.14 MiB** | — | 2.57 MiB | 6.07 MiB |

---

## Built for Games, Videos, Industrial CAD & AI Agents

### Game-Engine & Video Ready (Blender, Unity, Unreal Engine 5, Godot 4, Defold, Three.js)
- **Optimized glTF 2.0 / GLB & OBJ**: Crease-angle smooth vertex normals, hash-deduplicated `(pos, normal, uv)` vertex sharing, automatic `TEXCOORD_0` UVs (authored `unwrap()` or triplanar projection), **automatic 16-bit `UNSIGNED_SHORT` indices** (`<= 65,534` verts), full PBR `metallicFactor` / `roughnessFactor` / `emissiveFactor` / `alphaMode: "BLEND"`, and OBJ `v/vt/vn`.
- **Automatic Multi-LOD Chains**: `--lod 0.5,0.25` generates `_LOD1`, `_LOD2` decimated assets automatically alongside every export (`bobc eval` & `bobc convert`).
- **360° Turntable Video & Compositing**: `--turntable --frames 36 --fps 24 --fast --aa -o spin.gif` (or `.y4m` video) + `--transparent` RGBA compositing (in both Draft and PBR path tracer) + built-in skeletons, walk/run/wave cycles, and GIF89a/Y4M encoders (zero FFmpeg/ImageMagick).
- **Procedural Detail**: `displace(amp, freq, seed)` normal-directed FBM surface displacement, `subsurf` (true Catmull-Clark), `deform` (`twist`, `taper`, `bend`, `shear`, `noise`), `terrain`, `scatter`, and `smooth_add` / `smooth_cut` / `smooth_intersect` Surface Nets.

### Engineering CAD & `.pipe` Language (Bob v1.3.3 + Sculta-Pipe + ManifoldCAD/BOSL2)
- **25+ Primitives**: `box`, `cyl`, `cone`, `sphere`, `ellipsoid`, `capsule`, `icosphere`, `torus`, `pipe`, `plane`, `hull`, `revolve`, `extrude2d` (with `twist`, `scale_top`, `divs`), `tube`, `arc_tube`, `sweep`, `loft` (full 3D), `sheet`, `gear`, `thread`, `text3d`, `terrain`, `counterbore`, `countersink`, `rib` / `gusset`.
- **Exact CSG & Topology**: Skewed-coordinate `RayGrid`, per-operand vertex-reuse `vmap`, overlap-clipped BVH, exact 2D `face_region` cutter, Jordan-Brouwer Union-Find, O(N) 2D axial through-prism cutter, `slice(z)` -> 2D sketch, `split_parts()` component decomposition, exact-90° rotation fast path, and `bobc convert IN -o a.glb,b.step,c.3mf --repair --center --lod 0.5`.
- **15+ Export Codecs**: GLB, glTF, STL (bin/ascii), OBJ, 3MF, STEP AP214, USDA, USDZ, PLY, OFF, AMF, DAE, X3D, WRL, and 3-view orthographic SVG with `--callouts` and ISO `--fit H7/g6` tolerances.

### Agent-First Sandboxed MCP Server (`bobc mcp`)
- **Zero Node.js**, single binary, recursive-descent JSON parser, dual framing (newline JSON-RPC 2.0 & `Content-Length`), and canonical **`--root <DIR>` filesystem sandbox** + **`--max-mem <MB>`** budget enforcement.
- **11 MCP Tools**: `spec` (incl. formal GBNF grammar), `eval` (incremental patch + semantic diff), `tx` (O(1) checkpoint/rollback), `inspect` (watertight, genus, wall, bores, COM, overhang %, single & 4-view `view="all"` visibility audit), `measure` (clearance/overlap matrix, Z-slice), `verify` (DFM + `require_visible` gate with repair hints), `bom` (material densities, mass_g, assembly COM), `render` (draft/wire/section/pbr, 2x SSAA `aa`, `transparent`, inline base64 PNG `image` block), `export`, `sweep` (bisection target-volume solver), `live_preview`.

---

## Quick Start

### Build & Verify (Linux / macOS / Windows via CMake)

```bash
# Release (AVX2+FMA on x86_64, NEON on Apple Silicon/ARM64, scalar fallback everywhere)
cmake --preset release && cmake --build --preset release -j
ctest --preset release --output-on-failure

# Portable static musl CLI (Linux, ~710 KB single file with 256 KiB slab arena)
cmake --preset release-static && cmake --build --preset release-static -j

# Freestanding WebAssembly (zero Node.js / npm)
bash tools/build_wasm.sh

# Full verification gate (unit + stress + MCP + WASM 0-v128 + TLC + CBMC + ASan/UBSan + TSan + reproducibility)
bash tools/verify.sh all
```

### Example CLI Commands

```bash
# Self-diagnostics
./build/release/bobc doctor --json

# Game-ready GLB + automatic Unity/Unreal/Godot/Blender LOD1 & LOD2
./build/release/bobc eval model.pipe -o hero.glb --lod 0.5,0.25

# 360-degree anti-aliased turntable GIF / Y4M video
./build/release/bobc render model.pipe --fast --aa --turntable --frames 36 --fps 24 -o spin.gif

# Multi-target mesh repair & conversion
./build/release/bobc convert raw.stl -o clean.glb,clean.step,clean.obj --repair --center --lod 0.5 --json

# Machine-verifiable DFM + 4-view visibility gate
./build/release/bobc verify model.pipe --min-wall 0.05 --no-overlap --require-visible --json

# Sandboxed Agent-First MCP server
./build/release/bobc mcp --root ./workspace --max-mem 256

# Local zero-dependency hot-reload studio
./build/release/bobc serve model.pipe --port 8080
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

- **[`REFERENCE.md`](REFERENCE.md)** — Full CLI, C23/C++20 API, `.pipe` language, and MCP manual.
- **[`FEATURE_PARITY.md`](FEATURE_PARITY.md)** — Feature-by-feature comparison vs Bob v1.3.3 and Sculta v0.6.0.
- **[`bench/BENCHMARK_REPORT.md`](bench/BENCHMARK_REPORT.md)** — Complete 32-task, 7-fixture, in-process, and Chromium WASM benchmark report.
- **[`formal/README.md`](formal/README.md)** — Formal verification matrix: TLA+/TLC (`1573` states, `0` errors), CBMC (`0/231` failed), Clang ASan/UBSan & TSan (all PASS), plus honest toolchain-blocked status for AnTT / AnTT-Polyglot.
- **[`dist/SHA256SUMS.txt`](dist/SHA256SUMS.txt)** & **[`dist/bobc.sbom.cdx.json`](dist/bobc.sbom.cdx.json)** — Reproducible artifact checksums and CycloneDX SBOM.

## License

[MIT](LICENSE)
