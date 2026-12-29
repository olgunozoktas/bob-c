# Bob-C Four-Agent Independent Review — Merged Defect Register

Frozen audit snapshot from four independent clean-context reviewers:
- Agent 1 (`3d08d1af`): Compatibility & Correctness
- Agent 2 (`6c687a6a`): Performance & Resources
- Agent 3 (`777edc58`): Platform & Delivery
- Agent 4 (`9e4546af`): Formal Verification & Lifecycle

## Confirmed P0 Blockers (All Fixed in Remediation Commit)
1. **[P0-Compat-1]** `src/geom/sketch2d.c:354` — Ear-clipping loop guard shrank with `rem`, breaking every polygon with >= 36 vertices (`outline_400pts`, `circle2d(segs>=40)`, `gear`).
2. **[P0-Compat-2 / P0-Formal-3]** `src/lang/eval.c:651-677` — NULL-pointer SEGV on `keys(0.5, [1, 2])` + unchecked OOM derefs in `eval.c` and `parser.c:548`.
3. **[P0-Compat-3]** `src/lang/eval.c:284-294` — Blanket `consumed = true` in `env_get()` hid active assembly parts (`on(base)`), diverging from both Bob v1.3.3 and Sculta v0.6.0.
4. **[P0-Perf-1 / P0-Formal-5]** `src/geom/mesh.c:264-306` & `src/geom/csg.c:458-694` — ASan-confirmed heap-buffer-overflow on OOM (`UINT32_MAX` vert index passed to `bobc_mesh_add_tri`), partial `realloc` `uv_u` UAF & `current_bytes` budget leak, and `bobc_ctx_create` custom-allocator `realloc_fn == NULL` corruption.
5. **[P0-Formal-1 / P1-Perf-6]** `src/core/internal.h:513` & `src/render/pathtrace.c:481` — Live TSan-confirmed data race on `volatile int canceled` (must be `_Atomic int`).
6. **[P0-Formal-2]** `src/geom/csg.c:942-946` — Live ASan SEGV freeing uninitialized stack `bvh_b` when `csg_bvh_init(&bvh_a)` fails on OOM.
7. **[P0-Platform-1]** `docs/index.html:215` — DOM XSS via unescaped `${name}` interpolated into `innerHTML` in `renderInspector()`.
8. **[P0-Platform-2]** `dist/SHA256SUMS.txt` & `dist/bobc.sbom.cdx.json` — Stale WASM hashes after `-fno-builtin` rebuild.
9. **[P0-Platform-3 / P1-Compat-10]** `src/mcp/mcp_server.c` & `tools/verify.sh:74-96` — Missing advertised `render` tool, flat JSON parser/ID escaping bug, silent hang on unknown RPC methods, and `verify.sh mcp` ignoring `result.isError`.
10. **[P0-Platform-4]** Missing `.dockerignore` causing `Dockerfile` to copy host `build/` cache into `/work/build/`.
11. **[P0-Platform-5 / P0-Perf-3]** `CMakePresets.json` — `-flto=thin` on `release` made `libbobc.a` unlinkable by standard `clang`/`gcc` AND caused a 5–14% slowdown vs `release-scalar`.
12. **[P0-Perf-2]** `bench/BENCHMARK_REPORT.md` & `bench/bench_web.py` — Apples-to-oranges in-process vs cold CLI headline comparison and hardcoded `wait_for_timeout` in `bench_web.py`.
13. **[P0-Formal-4]** `formal/README.md:9` — Listed wrong TLA+ invariant names (must match `BobcLifecycle.cfg` exactly).

## High-Impact P1 Fixes Included
- `src/geom/primitives.c:870` (`terrain()` bottom skirt fan -> watertight)
- `src/geom/modifiers.c:93` (`is_axis_box_like()` exact corner check -> stops corrupting rotated boxes)
- `src/lang/parser.c:358-382` & `eval.c:1742` (`not` precedence, `2 ** -2`, string `+`/`==`, `del()`, wire `loft`/`sheet`)
- `src/geom/csg.c:1120` (BVH nearest-triangle pruning in `mesh_sdf_at` -> ~50x faster `remesh`/`smooth`)
- `src/kernel/closed.c:29-72` (32-bit `wasm32` `size_t` overflow guards + `bool oom` + `@antt` annotations)
- `src/codec/mesh_export.c:250,630` (4 GiB GLB overflow check before `(uint32_t)` cast + real JSON glTF export)
- `src/render/pathtrace.c:406-543` (`pthread_create` failure fallback + per-scanline cancellation polling)
- `src/core/api.c:75,306-345` (`bobc_scene_set_part` retain-before-release, `bobc_doc_rollback` OOM guard, snapshot revision check)
- `src/wasm/wasm_libc.c` & `wasm_exports.c` & `docs/worker.js` (`writeUtf8` OOM guard, re-init UAF fix, JSON error escaping, `%x` hex + `calloc` overflow)
- `formal/cbmc/verify_kernel.c` (verify real `glb_pack.c` functions + `bobc_checked_mul_sz`)
- `examples/gpui_gsap_adapter.c` (`strlen(src)`), `tools/verify.sh` (self-contained fixture + `bobc_stress_tests` under ASan/TSan), `tools/repro_check.sh` (`--target bobc-cli` + valid CycloneDX `bom-ref` + `sha256sum -c`), `REFERENCE.md`, `FEATURE_PARITY.md`, `feature_parity.json` (100% factual alignment).

## Independent Cross-Verification Sign-Off
- **Agent 1 (`3d08d1af`) verifying Agent 3 & Agent 4 fixes**: **6/6 PASS** (`sha256sum -c` 7/7 OK, CycloneDX 1.5 valid, TSan unit+stress 0 races, ASan/UBSan 0 traps, CBMC `0 of 231 failed` on production `src/kernel/glb_pack.c`, MCP 10/10 round-trips, standalone glTF 2.0 JSON verified).
- **Agent 4 (`9e4546af`) verifying Agent 1 & Agent 2 fixes**: Caught 2 subtle bonus P1s (`is_cyl_prism_like()` matching 4-corner Z-rotated rectangular boxes on `bevel()`, and stale `content_hash` in `bobc_mesh_transform()`/`weld()`/`flip_winding()` causing pure-op cache collisions) plus 3 P2 OOM `NULL` checks (`eval.c:1442,1458`, `parser.c:346`). All fixed, covered in `tests/test_all.c`, and re-verified with full `bash tools/verify.sh all` passing (100% clean).

