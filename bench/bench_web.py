#!/usr/bin/env python3
"""
Bob-C Zero-Node.js Browser & WebAssembly Studio End-to-End Test + Benchmark
Serves docs/ over 127.0.0.1 using Python's http.server and drives real Chromium
via Python Playwright to verify & benchmark:
  - Cold page + WASM load time (< 2000ms target)
  - SIMD128 backend eval + draft render
  - Portable Scalar fallback backend eval + draft render
  - Live editing + syntax error recovery (preserving last valid scene)
  - Orbit pointer drag + 2x2 quad view
  - Progressive path-trace start + cancellation
  - Local GLB & Blueprint SVG export
Writes results to bench/results/web_wasm_results.json.
"""
import functools
import http.server
import json
import os
import socketserver
import threading
import time
from playwright.sync_api import sync_playwright

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DOCS_DIR = os.path.join(ROOT, "docs")
OUT_JSON = os.path.join(ROOT, "bench", "results", "web_wasm_results.json")
os.makedirs(os.path.dirname(OUT_JSON), exist_ok=True)


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, format, *args):
        pass


def start_server():
    handler = functools.partial(QuietHandler, directory=DOCS_DIR)
    httpd = socketserver.TCPServer(("127.0.0.1", 0), handler)
    port = httpd.server_address[1]
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()
    return httpd, port


def run_wasm_bench():
    httpd, port = start_server()
    url = f"http://127.0.0.1:{port}/index.html"
    console_errors = []
    page_errors = []
    results = {}

    try:
        with sync_playwright() as p:
            browser = p.chromium.launch(headless=True)
            context = browser.new_context(viewport={"width": 1280, "height": 800}, accept_downloads=True)
            page = context.new_page()
            page.on("console", lambda m: console_errors.append(m.text) if m.type == "error" else None)
            page.on("pageerror", lambda e: page_errors.append(str(e)))

            # 1. Cold load + initial WASM SIMD128 eval & render
            t0 = time.perf_counter()
            page.goto(url, wait_until="domcontentloaded")
            page.wait_for_function(
                "() => document.getElementById('tierBadge').textContent.includes('wasm') && "
                "document.getElementById('inspector').textContent.includes('plate')",
                timeout=15000,
            )
            cold_load_ms = (time.perf_counter() - t0) * 1000.0
            tier_simd = page.locator("#tierBadge").inner_text()
            eval_simd = page.locator("#evalTime").inner_text()
            hud_simd = page.locator("#hud").inner_text()

            # Check canvas actually drew non-empty pixels
            nonzero_px = page.evaluate("""() => {
                const c = document.getElementById('canvas');
                const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
                let n = 0;
                for (let i = 0; i < d.length; i += 4) if (d[i] !== 0 || d[i+1] !== 0 || d[i+2] !== 0) n++;
                return n;
            }""")
            assert nonzero_px > 1000, f"Canvas appears blank ({nonzero_px} nonzero px)"

            # 2. Live edit + syntax error recovery
            page.fill("#editor", "broken = box(1, 2,")
            page.click("#runBtn")
            page.wait_for_function("() => document.getElementById('diagBox').classList.contains('err')", timeout=5000)
            diag_err_text = page.locator("#diagBox").inner_text()

            # Recover with valid edit
            t_rec = time.perf_counter()
            page.fill("#editor", "gear_part = gear(16, module=0.2, h=0.3, bore=0.4) | mat('brass')")
            page.click("#runBtn")
            page.wait_for_function(
                "() => !document.getElementById('diagBox').classList.contains('err') && "
                "document.getElementById('inspector').textContent.includes('gear_part')",
                timeout=10000,
            )
            recover_ms = (time.perf_counter() - t_rec) * 1000.0

            # 3. Switch to 2x2 quad view & simulate orbit drag (wait on real renderStatus completion)
            page.evaluate("() => { document.getElementById('renderStatus').textContent = 'pending'; }")
            page.select_option("#viewSelect", "7")
            page.wait_for_function("() => document.getElementById('renderStatus').textContent.startsWith('draft')", timeout=10000)
            page.select_option("#viewSelect", "0")
            page.wait_for_function("() => document.getElementById('renderStatus').textContent.startsWith('draft')", timeout=10000)
            box = page.locator("#canvas").bounding_box()
            page.evaluate("() => { document.getElementById('renderStatus').textContent = 'orbiting'; }")
            t_orb = time.perf_counter()
            page.mouse.move(box["x"] + box["width"] / 2, box["y"] + box["height"] / 2)
            page.mouse.down()
            for step in range(5):
                page.mouse.move(box["x"] + box["width"] / 2 + step * 18, box["y"] + box["height"] / 2 - step * 8)
            page.mouse.up()
            page.wait_for_function("() => document.getElementById('renderStatus').textContent.startsWith('draft')", timeout=10000)
            orbit_drag_ms = (time.perf_counter() - t_orb) * 1000.0

            # 4. Progressive PBR path trace + real cancel round-trip check
            page.evaluate("() => { document.getElementById('renderStatus').textContent = 'starting_pt'; }")
            page.select_option("#modeSelect", "1")
            page.wait_for_function("() => document.getElementById('renderStatus').textContent.startsWith('pathtrace')", timeout=10000)
            t_can = time.perf_counter()
            page.click("#cancelBtn")
            page.wait_for_function("() => document.getElementById('renderStatus').textContent === 'Canceled'", timeout=5000)
            cancel_ui_ms = (time.perf_counter() - t_can) * 1000.0
            page.select_option("#modeSelect", "0")
            page.wait_for_function("() => document.getElementById('renderStatus').textContent.startsWith('draft')", timeout=10000)

            # 5. Export GLB & SVG locally (triggers blob download)
            with page.expect_download(timeout=10000) as dl_glb:
                page.click("button[data-ext='glb']")
            glb_path = dl_glb.value.path()
            glb_bytes = os.path.getsize(glb_path) if glb_path and os.path.exists(glb_path) else 0

            with page.expect_download(timeout=10000) as dl_svg:
                page.click("button[data-ext='svg']")
            svg_path = dl_svg.value.path()
            svg_bytes = os.path.getsize(svg_path) if svg_path and os.path.exists(svg_path) else 0

            # 6. Switch to Portable Scalar WASM backend & benchmark same bracket scene
            page.select_option("#backendSelect", "scalar")
            page.wait_for_function(
                "() => document.getElementById('tierBadge').textContent.includes('scalar')",
                timeout=15000,
            )
            page.select_option("#sampleSelect", "bracket")
            page.wait_for_function(
                "() => document.getElementById('inspector').textContent.includes('plate')",
                timeout=15000,
            )
            tier_scalar = page.locator("#tierBadge").inner_text()
            eval_scalar = page.locator("#evalTime").inner_text()
            hud_scalar = page.locator("#hud").inner_text()

            # 7. Micro-benchmark directly on both WASM modules inside the browser (5 runs each)
            wasm_direct = page.evaluate(r"""async () => {
                const script = "r = 0.5\nplate = box(4.0, 2.0, 0.4) | bevel(vertical, 0.25, segs=6) | cut(cyl(r, 0.6, segs=48)) | cut(cyl(0.22, 0.6, segs=24), at=[(1.4,0.5,0),(-1.4,0.5,0),(1.4,-0.5,0),(-1.4,-0.5,0)])\n";
                async function benchMod(url) {
                    const bytes = await (await fetch(url)).arrayBuffer();
                    const { instance } = await WebAssembly.instantiate(bytes, {});
                    const w = instance.exports;
                    w.bobc_wasm_init(256);
                    const times = [];
                    const renderTimes = [];
                    for (let i = 0; i < 5; i++) {
                        const s = script.replace('r = 0.5', 'r = ' + (0.45 + i * 0.02).toFixed(3));
                        const e = new TextEncoder().encode(s);
                        const ptr = w.bobc_wasm_alloc(e.length + 1);
                        const u8 = new Uint8Array(w.memory.buffer);
                        u8.set(e, ptr); u8[ptr + e.length] = 0;
                        const t0 = performance.now();
                        w.bobc_wasm_set_source(ptr, e.length);
                        w.bobc_wasm_free(ptr);
                        const rc = w.bobc_wasm_eval(0, 0);
                        times.push(performance.now() - t0);
                        if (rc !== 0) throw new Error('wasm eval failed: ' + rc);
                        const tr0 = performance.now();
                        w.bobc_wasm_render_draft(640, 360, 0, 0, 3, -3, 2, 0, 0, 0, 1);
                        renderTimes.push(performance.now() - tr0);
                    }
                    times.sort((a,b)=>a-b);
                    renderTimes.sort((a,b)=>a-b);
                    return {
                        wasm_bytes: bytes.byteLength,
                        eval_p50_ms: times[2],
                        draft_640x360_p50_ms: renderTimes[2],
                        peak_bytes: w.bobc_wasm_peak_bytes()
                    };
                }
                return {
                    simd128: await benchMod('./bobc_simd128.wasm'),
                    scalar:  await benchMod('./bobc_scalar.wasm')
                };
            }""")

            results = {
                "cold_load_ms": round(cold_load_ms, 2),
                "tier_simd_badge": tier_simd,
                "eval_simd_text": eval_simd,
                "hud_simd": hud_simd,
                "tier_scalar_badge": tier_scalar,
                "eval_scalar_text": eval_scalar,
                "hud_scalar": hud_scalar,
                "canvas_nonzero_pixels": nonzero_px,
                "error_diag_shown": len(diag_err_text) > 0,
                "error_recovery_ms": round(recover_ms, 2),
                "orbit_drag_total_ms": round(orbit_drag_ms, 2),
                "cancel_ui_ms": round(cancel_ui_ms, 2),
                "export_glb_bytes": glb_bytes,
                "export_svg_bytes": svg_bytes,
                "wasm_direct_bench": wasm_direct,
                "console_errors": console_errors,
                "page_errors": page_errors,
            }
            browser.close()
    finally:
        httpd.shutdown()

    with open(OUT_JSON, "w") as f:
        json.dump(results, f, indent=2)
    print(json.dumps(results, indent=2))
    assert not console_errors, f"Browser console errors: {console_errors}"
    assert not page_errors, f"Browser page errors: {page_errors}"
    assert results["export_glb_bytes"] > 1000, "GLB export failed"
    assert results["export_svg_bytes"] > 200, "SVG export failed"
    print("[bench_web] PASS: Zero-Node.js WASM Studio verified end-to-end (SIMD128 + Scalar)!")


if __name__ == "__main__":
    run_wasm_bench()
