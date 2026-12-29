# Bob-C Reference Manual

**Bob-C** is a portable **ISO C23** procedural 3D CAD, CSG, animation, drafting, and path-tracing engine (`libbobc.a` + `bobc` CLI + embedded `bobc mcp` + freestanding `bobc_scalar.wasm` / `bobc_simd128.wasm` + zero-Node.js browser studio).

## 1. Quick Start & Build Presets

```bash
# Check toolchain & environment
bash tools/doctor.sh

# Build native AVX2 release, scalar release, static musl CLI, ASan/UBSan, and TSan
cmake --preset release        && cmake --build --preset release -j$(nproc)
cmake --preset release-scalar && cmake --build --preset release-scalar -j$(nproc)
cmake --preset release-static && cmake --build --preset release-static -j$(nproc)
cmake --preset sanitizer      && cmake --build --preset sanitizer -j$(nproc)
cmake --preset tsan           && cmake --build --preset tsan -j$(nproc)

# Build freestanding WebAssembly (zero Node.js / npm)
bash tools/build_wasm.sh

# Run full verification suite
bash tools/verify.sh all
```

## 2. CLI Commands (`bobc`)

```text
bobc eval <script.pipe> [options]
  --json                 Machine-readable JSON scene report
  --critique             Enable Sculta-inspired craftsmanship warnings (thin walls, bores, near-touch)
  --set name=value       Override a top-level variable before evaluation
  --out <path.EXT>       Export mesh (GLB, glTF, STL, OBJ, 3MF, STEP, USDA, USDZ, PLY, OFF, AMF, DAE, X3D, WRL)
  --render <path.PNG|GIF|Y4M>  Render image or animation
  --mode draft|wire|section|pbr  Render mode (default: draft)
  --view iso|quad|front|top|right  Camera layout (--view quad renders 2x2 orthographic + iso sheet)
  --aa                   2x supersampled anti-aliasing for draft/wire/section renders
  --size WxH             Output resolution (default 640x360)
  --spp N                Samples per pixel for PBR path tracer
  --frames N --fps F     Animation frames and framerate
  --draw <path.svg>      Generate 3-view orthographic engineering drawing
  --callouts             Add bore & dimension callouts to SVG drawing
  --fit H7/g6            Add ISO tolerance band annotation to SVG drawing

bobc verify <file.pipe>  DFM & design-contract gate (--min-wall, --max-size XxYxZ, --no-overlap, --max-overhang, --min-vol, --max-vol, --require-visible, --json)
bobc bom <file.pipe>     Engineering Bill of Materials & Mass Properties (--unit m|cm|mm|in|ft, --density D, --json)
bobc diff OLD NEW        Semantic CAD diff between two .pipe revisions (delta_volume, delta_tris, added/removed/modified parts, --json)
bobc sweep <file.pipe>   Parametric sweep (--param P --range A:B[:N]) or binary-search solver (--target-vol V) (--json)
bobc serve <file.pipe>   Zero-dependency loopback (127.0.0.1) HTTP hot-reload preview studio + GLB/STL/SVG/PNG API (--port 8080, --view, --mode)
bobc doctor [--json]     Built-in environment, ABI, SIMD tier, and build-profile self-diagnostics
bobc spec [topic|--gbnf] Print language specification (incl. `agent` topic) or formal GBNF grammar for LLM decoding
bobc mcp                 Run embedded Node-free dual-framing JSON-RPC 2.0 MCP server over stdio
bobc version             Print version, ABI, and active SIMD tier
```

## 3. Embeddable C23 / C++20 Library API (`include/bobc/bobc.h`)

Core handle lifecycle (verified in `formal/tla/BobcLifecycle.tla`):
1. `bobc_ctx_create(alloc, budget)` / `bobc_ctx_destroy(ctx)` — owns memory budget, LRU pure-op cache, and runtime SIMD tier (`scalar`, `avx2+fma`, `wasm-simd128`, with `BOBC_FORCE_SCALAR=1` override).
2. `bobc_doc_create(ctx)` / `bobc_doc_destroy(doc)` — holds editable `.pipe` source, `--set` overrides, diagnostics, and O(1) `bobc_doc_checkpoint` / `bobc_doc_rollback` transactions.
3. `bobc_job_create(ctx, expected_revision)` / `bobc_job_cancel(job)` / `bobc_job_destroy(job)` — thread-safe atomic cancellation token checked across CSG, evaluation, rasterization, and per-scanline path tracing.
4. `bobc_doc_eval(doc, opts, job)` -> immutable `const bobc_scene_t *` via `bobc_doc_scene(doc)`.
5. `bobc_scene_part_report(scene, idx, &rep)` — watertightness (O(V+E) bucket-sorted `bobc_kernel_check_closed`), genus, components, volume, surface area, bounding box, wall-thickness proxy, bore count.
6. `bobc_render_rgba8(ctx, scene, opts, job, rgba_out)` & resumable `bobc_render_tile_rgba8(...)` for progressive 8-wide AVX2/scalar path tracing.
7. `bobc_scene_export(ctx, scene, opts, writer)` & `bobc_inspect_bytes(ctx, data, len, hint_fmt, &rep)`.

See `examples/c_consumer.c`, `examples/cpp_consumer.cpp`, and optional removable `examples/gpui_gsap_adapter.c`.

## 4. `.pipe` Language & Sculta Compatibility

- **Primitives**: `box`/`cube`, `cyl`/`cylinder`, `cone`, `sphere`/`uvsphere`, `ellipsoid`, `capsule`, `icosphere`, `torus`, `pipe`/`tube_cyl`, `polygon`/`prism`/`ngon`, `plane`, `hull` (deterministic 3D convex hull), `extrude2d`, `revolve`/`lathe`, `tube`, `arc_tube`, `sweep`, `loft`, `sheet`, `gear`, `thread`/`helix`, `text3d`/`text`, `terrain`.
- **2D Sketches & Curves**: `rect2d`, `circle2d`, `ellipse2d`, `slot2d`, `regpoly2d`, `fillet2d`, `chamfer2d`, `offset2d`, `cut2d`, `union2d`, `intersect2d`, `extrude2d`, `spline`, `bezier`, `nurbs`, `resample`, `follow`.
- **Booleans & Smooth CSG**: `add`/`union`, `cut`/`subtract`/`difference`, `intersect`, `join`, `smooth_add`/`sadd`, `smooth_cut`/`scut`, `smooth_intersect`/`sintersect`, `remesh`.
- **Transforms & Modifiers**: `move`/`translate`, `rot`/`rotate`, `scale`, `on`, `mirror`, `array`, `polar`, `bevel`, `shell`/`solidify`, `inset`, `offset`, `bisect`, `subsurf` (true Catmull-Clark), `decimate`, `unwrap`, `repair`, `deform` (`bend`, `twist`, `taper`, `shear`, `noise`), `scatter`, `smooth`/`flat`, `del`/`remove`.
- **Materials, Scene & Queries**: 22+ presets (`steel`, `aluminum`, `brass`, `copper`, `gold`, `platinum`, `oak`, `walnut`, `marble`, `glass`, `ceramic`, `porcelain`, `stone`, `rubber`, `pla`, etc.), `ground`, `world`, `light`, `camera`, `volume`, `size_x`/`y`/`z`, `bbox`, `clearance`, `swing_clear`, `slide_clear`, `section`, `section_area`, `section_loops`, `grounded`, `connected`, `features`/`facts`.
- **Animation & Rigging**: `t`, `frame`, `frames`, `fps`, `clips`, `ease`, `lerp`, `keys`, `skeleton` (`biped`, `bird`, `quadruped`), `pose`, `cycle`, `reach`, `bind`.

## 5. Embedded Agent-First MCP Server (`bobc mcp`)

Runs over stdin/stdout with zero Node.js runtime, full recursive-descent JSON parsing, and automatic dual framing (line-delimited JSON-RPC 2.0 AND case-insensitive `Content-Length: N\r\n\r\n`; returns `-32700` on Parse Error and `-32601` for unknown RPC methods). Exposes **11 Agent-First tools** (also accepts `bobc_*` aliases):
- `spec` (`topic`: `"gbnf"`, `"agent"`, `"materials"`, `"scene"`, `"anim"`, `"cli"`, `"all"`)
- `eval` (`script`/`source`, `old_text`+`new_text` patch, and/or parametric `set` overrides; returns report + semantic diff vs previous valid revision)
- `tx` (O(1) `checkpoint` / `rollback` / `undo` / `list` / `reset`)
- `inspect` (full JSON per-part invariants + `center_of_mass` + `overhang_pct` + optional `visibility: true` single-view or `view: "all"` 4-view `iso/front/top/right` occlusion audit with `hidden_everywhere`, or external mesh `file`)
- `measure` (`part_a`+`part_b` clearance/interference, `part`+`z` cross-section, or `all_pairs` collision matrix)
- `verify` (DFM contract gate: `require_watertight`, `min_wall`, `max_size`, `no_overlap`, `min_volume`, `max_volume`, `max_overhang_pct`, `require_visible` -> `passed`, `checks`, and actionable `fixes`)
- `bom` (Engineering Bill of Materials & Mass Properties: per-part material density, `volume_cm3`, `surface_area_cm2`, `mass_g`, `overhang_pct`, `center_of_mass`, plus `total_mass_g`, `total_mass_kg`, and `assembly_com`)
- `render` (`mode`: draft/wire/section/pbr, `view`: iso/quad/front/top/right, `aa: true` 2x SSAA, `width`, `height`, `spp`, optional `out` path, and `inline_image: true` returning standard MCP base64 PNG `image` block for multimodal agents)
- `export` (any of 15+ formats including SVG with `callouts` and `fit`)
- `sweep` (parametric design-space sweep OR deterministic 16-iteration bisection solver for `target_volume`, with optional `apply: true`)
- `live_preview` (returns local offline loopback WASM studio & `bobc serve` info)

## 6. Freestanding WebAssembly & Static Web Studio (`docs/`)

- `docs/bobc_scalar.wasm` (318 KB / 325,195 B): pure baseline WASM, **verified zero `v128` SIMD instructions** via `wasm-dis`.
- `docs/bobc_simd128.wasm` (313 KB / 320,756 B): identical exported C ABI compiled with `-msimd128`.
- `docs/worker.js` & `docs/index.html`: zero-Node.js, zero-bundler static studio that auto-detects browser WASM SIMD128 support (with manual toggle), runs evaluation and progressive path tracing off the main thread with instant cancellation, includes one-click Copy Agent JSON, and exports GLB/STL/OBJ/3MF/STEP/SVG/PNG locally.

```bash
# Preview locally (zero Node.js)
python3 -m http.server 8088 --directory docs --bind 127.0.0.1
```

## 7. Docker Workflows

```bash
docker compose run --rm native-test
docker compose run --rm web-test
docker compose up preview
```
