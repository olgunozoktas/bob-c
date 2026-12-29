#!/usr/bin/env bash
set -euo pipefail

# Bob-C Unified Verification Script (Zero Node.js)
# Modes: parity | wasm | formal | low-end | mcp | repro | all
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MODE="${1:-all}"

run_parity() {
    echo "=== [verify:parity] Native AVX2 + Scalar unit & stress tests + C/C++ consumers ==="
    cmake --preset release -S "$ROOT_DIR" >/dev/null
    cmake --build --preset release -j"$(nproc)"
    ctest --test-dir "$ROOT_DIR/build/release" --output-on-failure
    "$ROOT_DIR/build/release/example_c_consumer"
    "$ROOT_DIR/build/release/example_cpp_consumer"

    cmake --preset release-scalar -S "$ROOT_DIR" >/dev/null
    cmake --build --preset release-scalar -j"$(nproc)"
    ctest --test-dir "$ROOT_DIR/build/release-scalar" --output-on-failure

    if command -v musl-gcc >/dev/null 2>&1; then
        echo "=== [verify:parity] Static musl CLI preset (release-static) ==="
        cmake --preset release-static -S "$ROOT_DIR" >/dev/null
        cmake --build --preset release-static -j"$(nproc)"
        ctest --test-dir "$ROOT_DIR/build/release-static" --output-on-failure
    fi

    # Verify optional GPUI-C/GSAP-C adapter compiles cleanly against public header & standard libbobc.a
    clang -std=c23 -O2 -I"$ROOT_DIR/include" "$ROOT_DIR/examples/gpui_gsap_adapter.c" \
        "$ROOT_DIR/build/release/libbobc.a" -lm -lpthread -o /tmp/bobc_gpui_adapter
    /tmp/bobc_gpui_adapter
    rm -f /tmp/bobc_gpui_adapter
}

run_wasm() {
    echo "=== [verify:wasm] Building freestanding scalar & SIMD128 WASM + verifying zero v128 ==="
    bash "$ROOT_DIR/tools/build_wasm.sh"
    local v128_count
    v128_count="$(wasm-dis "$ROOT_DIR/docs/bobc_scalar.wasm" | grep -c 'v128' || true)"
    echo "[verify:wasm] bobc_scalar.wasm v128 instruction count: $v128_count"
    if [[ "$v128_count" -ne 0 ]]; then
        echo "FAIL: bobc_scalar.wasm contains v128 instructions!" >&2
        exit 1
    fi
    ls -lh "$ROOT_DIR/docs/bobc_scalar.wasm" "$ROOT_DIR/docs/bobc_simd128.wasm" "$ROOT_DIR/docs/index.html" "$ROOT_DIR/docs/worker.js"
}

run_formal() {
    echo "=== [verify:formal] Running TLA+/TLC, CBMC, ASan/UBSan, and TSan ==="
    mkdir -p "$ROOT_DIR/formal/logs"
    local tlc_jar="${BOBC_TLC_JAR:-/home/antigravity/refs/tools/tla2tools.jar}"
    if [[ -f "$tlc_jar" ]] && command -v java >/dev/null 2>&1; then
        java -XX:+UseParallelGC -cp "$tlc_jar" tlc2.TLC -workers 4 -cleanup \
            -config "$ROOT_DIR/formal/tla/BobcLifecycle.cfg" \
            "$ROOT_DIR/formal/tla/BobcLifecycle.tla" | tee "$ROOT_DIR/formal/logs/tlc_lifecycle.log" | tail -n 6
    else
        echo "[verify:formal] SKIP TLC: java or tla2tools.jar missing"
    fi

    if command -v cbmc >/dev/null 2>&1; then
        cbmc -I"$ROOT_DIR/include" -I"$ROOT_DIR/src" "$ROOT_DIR/formal/cbmc/verify_kernel.c" "$ROOT_DIR/src/kernel/glb_pack.c" \
            --bounds-check --pointer-check --signed-overflow-check --unsigned-overflow-check --div-by-zero-check \
            | tee "$ROOT_DIR/formal/logs/cbmc_kernel.log" | tail -n 6
    else
        echo "[verify:formal] SKIP CBMC: cbmc not installed"
    fi

    cmake --preset sanitizer -S "$ROOT_DIR" >/dev/null
    cmake --build --preset sanitizer -j"$(nproc)"
    "$ROOT_DIR/build/sanitizer/bobc_unit_tests"
    "$ROOT_DIR/build/sanitizer/bobc_stress_tests"

    cmake --preset tsan -S "$ROOT_DIR" >/dev/null
    cmake --build --preset tsan -j"$(nproc)"
    "$ROOT_DIR/build/tsan/bobc_unit_tests"
    "$ROOT_DIR/build/tsan/bobc_stress_tests"

    echo "[verify:formal] Note: AnTT / AnTT-Polyglot status documented in formal/README.md"
}

run_mcp() {
    echo "=== [verify:mcp] Testing 11-tool Agent-First MCP server (dual-framing + inline PNG + BOM) & CLI verify/bom/diff/sweep/serve ==="
    python3 - "$ROOT_DIR/build/release/bobc" <<'PY'
import base64, json, os, signal, subprocess, sys, tempfile, time, urllib.request
bobc = sys.argv[1]
with tempfile.TemporaryDirectory() as td:
    png_out = os.path.join(td, "mcp_render.png")
    glb_out = os.path.join(td, "mcp_export.glb")
    reqs = [
        {"params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"verify","version":"1.0"}},"method":"initialize","id":1,"jsonrpc":"2.0"},
        {"jsonrpc":"2.0","id":2,"method":"tools/list","params":{}},
        {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"spec","arguments":{"topic":"agent"}}},
        {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"arguments":{"source":"r = 0.2\npart = box(2,1,0.5) | cut(cyl(r, 1)) | mat(\"steel\")"},"name":"bobc_eval"}},
        {"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"bobc_tx","arguments":{"action":"checkpoint","tag":"v1"}}},
        {"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"eval","arguments":{"script":"part = box(4,1,0.5)"}}},
        {"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"tx","arguments":{"action":"rollback","tag":"v1"}}},
        {"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"inspect","arguments":{"visibility":True,"view":"all"}}},
        {"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"measure","arguments":{"part":"part","z":0.0}}},
        {"jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"verify","arguments":{"require_watertight":True,"require_visible":True,"max_size":[3,2,1]}}},
        {"jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"render","arguments":{"out":png_out,"view":"quad","mode":"draft","aa":True,"width":160,"height":120,"inline_image":True}}},
        {"jsonrpc":"2.0","id":12,"method":"tools/call","params":{"name":"export","arguments":{"out":glb_out}}},
        {"jsonrpc":"2.0","id":13,"method":"tools/call","params":{"name":"sweep","arguments":{"param":"r","min":0.1,"max":0.4,"target_volume":0.9,"part":"part"}}},
        {"jsonrpc":"2.0","id":14,"method":"tools/call","params":{"name":"bom","arguments":{"unit":"cm"}}},
        {"jsonrpc":"2.0","id":15,"method":"tools/call","params":{"name":"render","arguments":{"out":"../escape.png"}}},
        {"jsonrpc":"2.0","id":16,"method":"tools/call","params":{"name":"sweep","arguments":{"param":"no_such_var","min":0.1,"max":0.5}}},
        {"jsonrpc":"2.0","id":17,"method":"unknown/method","params":{}}
    ]
    payload = "".join(json.dumps(r) + "\n" for r in reqs)
    proc = subprocess.run([bobc, "mcp"], input=payload, capture_output=True, text=True, timeout=20)
    assert proc.returncode == 0, f"mcp exit {proc.returncode}: {proc.stderr}"
    lines = [l for l in proc.stdout.splitlines() if l.strip().startswith("{")]
    assert len(lines) == 17, f"expected 17 JSON-RPC responses, got {len(lines)}"
    resps = [json.loads(l) for l in lines]
    for r in resps[:14]:
        assert "error" not in r, f"MCP RPC error: {r}"
        if "result" in r and "isError" in r["result"]:
            assert not r["result"]["isError"], f"MCP tool isError=true: {r}"
    assert len(resps[1]["result"]["tools"]) == 12, "expected 12 MCP tools"
    inspect_obj = json.loads(resps[7]["result"]["content"][0]["text"])
    vol = inspect_obj["parts"][0]["volume"]
    assert 0.85 < vol < 1.0, f"rollback failed: expected vol ~0.937, got {vol}"
    assert "center_of_mass" in inspect_obj["parts"][0] and "overhang_pct" in inspect_obj["parts"][0]
    vis_all = inspect_obj["visibility"]["parts"]["part"]
    assert vis_all["max_pixels"] > 100 and vis_all["hidden_everywhere"] is False and len(vis_all["views"]) == 4, vis_all
    meas_obj = json.loads(resps[8]["result"]["content"][0]["text"])
    assert meas_obj["area"] > 1.5
    ver_obj = json.loads(resps[9]["result"]["content"][0]["text"])
    assert ver_obj["passed"] is True and any(c["check"] == "visible" and c["passed"] for c in ver_obj["checks"]), ver_obj
    assert os.path.isfile(png_out) and os.path.getsize(png_out) > 100
    assert len(resps[10]["result"]["content"]) == 2 and resps[10]["result"]["content"][1]["type"] == "image"
    assert base64.b64decode(resps[10]["result"]["content"][1]["data"])[:8] == b"\x89PNG\r\n\x1a\n"
    assert os.path.isfile(glb_out) and os.path.getsize(glb_out) > 100
    sw_obj = json.loads(resps[12]["result"]["content"][0]["text"])
    assert sw_obj["abs_error"] < 0.01, sw_obj
    bom_obj = json.loads(resps[13]["result"]["content"][0]["text"])
    assert bom_obj["ok"] is True and bom_obj["all_watertight"] is True
    assert abs(bom_obj["parts"][0]["density_g_cm3"] - 7.85) < 1e-3 and bom_obj["total_mass_g"] > 6.5
    assert resps[14]["result"]["isError"] is True, "render path traversal must be rejected"
    assert resps[15]["result"]["isError"] is True, "sweep missing param must be rejected"
    assert resps[16]["error"]["code"] == -32601

    # Verify case-insensitive Content-Length framing & -32700 parse error
    body = json.dumps({"jsonrpc":"2.0","id":77,"method":"ping"}).encode()
    framed = f"CONTENT-LENGTH: {len(body)}\r\n\r\n".encode() + body
    p2 = subprocess.run([bobc, "mcp"], input=framed, capture_output=True, timeout=10)
    assert p2.stdout.startswith(b"Content-Length:") and json.loads(p2.stdout.split(b"\r\n\r\n", 1)[1])["id"] == 77
    p3 = subprocess.run([bobc, "mcp"], input="{invalid json\n", capture_output=True, text=True, timeout=10)
    assert json.loads(p3.stdout.strip())["error"]["code"] == -32700

    # Verify Agent-First CLI subcommands: doctor, verify, bom, diff, sweep, --aa
    doc_json = json.loads(subprocess.check_output([bobc, "doctor", "--json"], text=True))
    assert doc_json["ok"] is True and doc_json["mcp_tools"] == 12 and doc_json["batch_ndjson"] is True and doc_json["http_rest_api"] is True and doc_json["zero_node"] is True and doc_json["build"] == "dynamic-glibc", doc_json
    st_bin_doc = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(bobc))), "build", "release-static", "bobc")
    if os.path.isfile(st_bin_doc):
        sdoc_json = json.loads(subprocess.check_output([st_bin_doc, "doctor", "--json"], text=True))
        assert sdoc_json["ok"] is True and sdoc_json["build"] == "static-musl-slab", sdoc_json
    f1, f2 = os.path.join(td, "a.pipe"), os.path.join(td, "b.pipe")
    open(f1, "w").write("s = 1.0\np = box(s, s, s) | mat(\"aluminum\")\n")
    open(f2, "w").write("s = 2.0\np = box(s, s, s)\n")
    f_ov = os.path.join(td, "ov.pipe")
    open(f_ov, "w").write("a = box(2,2,2)\nb = box(1,1,1)\n")
    f_bore = os.path.join(td, "bore_pin.pipe")
    open(f_bore, "w").write("plate = box(4,4,1) | cut(cyl(0.5, 2))\npin = cyl(0.495, 2)\n")
    assert subprocess.run([bobc, "verify", "--max-size", "1.5x1.5x1.5", "--require-visible", "--json", f1], capture_output=True).returncode == 0
    assert subprocess.run([bobc, "verify", "--max-size", "1.5x1.5x1.5", "--json", f2], capture_output=True).returncode == 1
    assert subprocess.run([bobc, "verify", "--no-overlap", "--json", f_ov], capture_output=True).returncode == 1, "nested solids must fail --no-overlap"
    assert subprocess.run([bobc, "verify", "--require-visible", "--json", f_ov], capture_output=True).returncode == 1, "completely occluded inner box must fail --require-visible"
    assert subprocess.run([bobc, "verify", "--no-overlap", "--json", f_bore], capture_output=True).returncode == 0, "pin in bored plate must pass --no-overlap"
    aa_png = os.path.join(td, "aa.png")
    assert subprocess.run([bobc, "render", "--aa", "--fast", "--view", "iso", "--size", "160x120", "-o", aa_png, f1], capture_output=True).returncode == 0
    assert os.path.isfile(aa_png) and os.path.getsize(aa_png) > 100
    bom_cli = json.loads(subprocess.check_output([bobc, "bom", "--unit", "cm", "--json", f1], text=True))
    assert bom_cli["ok"] is True and abs(bom_cli["total_mass_g"] - 2.70) < 1e-2
    assert subprocess.run([bobc, "bom", "--unit", "km", "--json", f1], capture_output=True).returncode == 1
    diff_out = json.loads(subprocess.check_output([bobc, "diff", "--json", f1, f2], text=True))
    assert abs(diff_out["delta_volume"] - 7.0) < 1e-4
    sw_cli = json.loads(subprocess.check_output([bobc, "sweep", "--param", "s", "--range", "1:3", "--target-vol", "8.0", "--json", f1], text=True))
    assert abs(sw_cli["solved_value"] - 2.0) < 1e-3
    assert subprocess.run([bobc, "sweep", "--param", "box", "--range", "1:2:2", "--json", f1], capture_output=True).returncode == 1
    vis_out = json.loads(subprocess.check_output([bobc, "eval", "--json", "--visibility", f1], text=True))
    assert vis_out["visibility"]["parts"]["p"]["pixels"] > 100 and vis_out["visibility"]["parts"]["p"]["visible_pct"] > 0.1
    vdir = os.path.join(td, "variants_out")
    vlines = subprocess.check_output([bobc, "eval", "--json", "--variant", "s=1", "--variant", "s=2", "--out-dir", vdir, "--ext", "glb", f1], text=True).strip().splitlines()
    assert len(vlines) == 2 and os.path.getsize(os.path.join(vdir, "a_v0.glb")) > 64 and os.path.getsize(os.path.join(vdir, "a_v1.glb")) > 64

    # Wave 7 checks: MCP --root sandbox, game-ready GLB (TEXCOORD_0 + 16-bit indices + smooth + emissive/blend), --lod, --turntable, convert --repair, CAD/game DSL ops
    sb_dir = os.path.join(td, "sandbox")
    os.makedirs(sb_dir, exist_ok=True)
    sb_reqs = [
        {"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"eval","arguments":{"script":"a = sphere(0.5, segs=16, rings=10) | smooth() | mat(\"glass\")"}}},
        {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"export","arguments":{"out":"ok_in_root.glb"}}},
        {"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"export","arguments":{"out":"/tmp/escape_forbidden.glb"}}},
        {"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"render","arguments":{"out":"trans.png","transparent":True,"aa":True,"width":64,"height":48}}},
    ]
    psb = subprocess.run([bobc, "mcp", "--root", sb_dir, "--max-mem", "128"], input="\n".join(json.dumps(r) for r in sb_reqs) + "\n", capture_output=True, text=True, timeout=15)
    assert psb.returncode == 0, psb.stderr
    sb_res = {json.loads(l)["id"]: json.loads(l)["result"] for l in psb.stdout.strip().splitlines() if l.strip()}
    assert not sb_res[2]["isError"] and os.path.isfile(os.path.join(sb_dir, "ok_in_root.glb"))
    assert sb_res[3]["isError"], "MCP --root MUST reject writes outside root"
    assert not sb_res[4]["isError"] and os.path.isfile(os.path.join(sb_dir, "trans.png"))
    # Inspect GLB JSON chunk for TEXCOORD_0, 16-bit UNSIGNED_SHORT (5123), and alphaMode BLEND
    glb_raw = open(os.path.join(sb_dir, "ok_in_root.glb"), "rb").read()
    jlen = int.from_bytes(glb_raw[12:16], "little")
    gltf_j = json.loads(glb_raw[20:20+jlen].decode("utf-8"))
    prim_attrs = gltf_j["meshes"][0]["primitives"][0]["attributes"]
    assert "TEXCOORD_0" in prim_attrs and "NORMAL" in prim_attrs and "POSITION" in prim_attrs, prim_attrs
    idx_acc = gltf_j["accessors"][gltf_j["meshes"][0]["primitives"][0]["indices"]]
    assert idx_acc["componentType"] == 5123, f"expected 16-bit indices (5123), got {idx_acc}"
    assert gltf_j["materials"][0].get("alphaMode") == "BLEND", gltf_j["materials"][0]

    # Wave 7 convert --repair -o a.obj,b.step --lod 0.5 --json + --turntable GIF
    conv_obj = os.path.join(td, "conv.obj")
    conv_stp = os.path.join(td, "conv.step")
    conv_j = json.loads(subprocess.check_output([bobc, "convert", os.path.join(sb_dir, "ok_in_root.glb"), "-o", f"{conv_obj},{conv_stp}", "--repair", "--center", "--lod", "0.5", "--json"], text=True))
    assert conv_j["ok"] is True and conv_j["repaired"] is True and os.path.isfile(os.path.join(td, "conv_LOD1.obj")), conv_j
    assert "vt " in open(conv_obj).read() and "vn " in open(conv_obj).read()

    f_w7 = os.path.join(td, "w7_cad.pipe")
    open(f_w7, "w").write(
        "plate = box(2, 2, 0.5) | cut(counterbore(0.15, 0.6, 0.28, 0.2, at=(0.4, 0, 0.26))) | cut(countersink(0.12, 0.6, 0.24, 90, at=(-0.4, 0, 0.26)))\n"
        "stiffener = rib(0.6, 0.5, 0.12, at=(0, 0, 0.25))\n"
        "twisted = rect2d(0.6, 0.4) | extrude2d(0.8, twist=45, scale_top=0.75, divs=8)\n"
        "sliced = twisted | slice(0.4) | extrude2d(0.1)\n"
        "rock = icosphere(0.4, subdiv=2) | displace(0.04, 3.0, seed=7)\n"
        "_two = box(0.2, 0.2, 0.2, at=(-1,0,0)) | join(box(0.2, 0.2, 0.2, at=(1,0,0)))\n"
        "_parts = _two | split_parts()\n"
        "assert len(_parts) == 2\n"
    )
    w7_out = json.loads(subprocess.check_output([bobc, "eval", "--json", f_w7], text=True))
    assert w7_out["ok"] is True and len(w7_out["parts"]) == 5, w7_out
    for pname, pt in w7_out["parts"].items():
        assert pt["watertight"] is True, f"Wave 7 part {pname} not watertight: {pt}"
    tt_gif = os.path.join(td, "spin.gif")
    assert subprocess.run([bobc, "render", "--fast", "--turntable", "--frames", "6", "--fps", "12", "--size", "96x72", "-o", tt_gif, f1], capture_output=True).returncode == 0
    assert os.path.isfile(tt_gif) and open(tt_gif, "rb").read(6) == b"GIF89a"

    # Verify loopback bobc serve HTTP endpoints + HTTP 400/405 + clean SIGTERM on both glibc & static musl
    import socket as _sock
    bins_to_serve = [bobc]
    static_bin = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(bobc))), "build", "release-static", "bobc")
    if os.path.isfile(static_bin):
        bins_to_serve.append(static_bin)
    for idx_b, bpath in enumerate(bins_to_serve):
        port = 18765 + idx_b
        srv = subprocess.Popen([bpath, "serve", f1, "--port", str(port), "--view", "quad"], stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            for _ in range(30):
                try:
                    with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/state", timeout=1) as r:
                        st_j = json.loads(r.read().decode())
                        assert st_j["ok"] is True and st_j["revision"] >= 1 and st_j["default_view"] == "quad"
                        break
                except Exception:
                    time.sleep(0.05)
            else:
                raise AssertionError(f"bobc serve ({bpath}) did not become ready")
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/", timeout=2) as r:
                html = r.read()
                assert b"Bob-C Live Studio" in html and b"innerHTML" not in html
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/render.png?view=quad&mode=draft", timeout=5) as r:
                assert r.read()[:8] == b"\x89PNG\r\n\x1a\n"
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/model.glb", timeout=5) as r:
                assert r.read()[:4] == b"glTF"
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/drawing.svg", timeout=5) as r:
                assert b"<svg" in r.read()
            # Wave 8 Warm Loopback HTTP REST API (POST /api/eval, POST /api/verify, GET /api/bom)
            req_ev = urllib.request.Request(
                f"http://127.0.0.1:{port}/api/eval",
                data=b'plate = box(2,2,0.5) | cut(cyl(0.3,1)) | mat("aluminum")\n',
                method="POST",
            )
            with urllib.request.urlopen(req_ev, timeout=5) as r:
                ev_j = json.loads(r.read().decode())
                assert ev_j["ok"] is True and "plate" in ev_j["parts"], ev_j
            req_vf = urllib.request.Request(
                f"http://127.0.0.1:{port}/api/verify?no_overlap=1&require_visible=1",
                data=b"",
                method="POST",
            )
            with urllib.request.urlopen(req_vf, timeout=5) as r:
                vf_j = json.loads(r.read().decode())
                assert vf_j["ok"] is True and vf_j["watertight"] is True and vf_j["overlaps"] == 0 and vf_j["occluded"] == 0, vf_j
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/bom?unit=cm", timeout=5) as r:
                bom_h = json.loads(r.read().decode())
                assert bom_h["ok"] is True and bom_h["unit"] == "cm" and bom_h["total_mass_g"] > 1.0, bom_h
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/bom?unit=um", timeout=5) as r:
                bom_um = json.loads(r.read().decode())
                assert bom_um["ok"] is True and bom_um["unit"] == "um", bom_um
            # Reject malformed HTTP, POST to non-POST endpoint, GET /api/eval -> 405, truncated POST -> 400, HEAD -> 0 body bytes
            with _sock.create_connection(("127.0.0.1", port), timeout=2) as s_bad:
                s_bad.sendall(b"GARBAGE\r\n\r\n")
                assert b"400 Bad Request" in s_bad.recv(256)
            with _sock.create_connection(("127.0.0.1", port), timeout=2) as s_post:
                s_post.sendall(b"POST /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
                assert b"405 Method Not Allowed" in s_post.recv(256)
            with _sock.create_connection(("127.0.0.1", port), timeout=2) as s_get_ev:
                s_get_ev.sendall(b"GET /api/eval HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
                assert b"405 Method Not Allowed" in s_get_ev.recv(256)
            with _sock.create_connection(("127.0.0.1", port), timeout=2) as s_trunc:
                s_trunc.sendall(b"POST /api/eval HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 100\r\n\r\na = box(1,1,1)")
                s_trunc.shutdown(_sock.SHUT_WR)
                assert b"400 Bad Request" in s_trunc.recv(512)
            with _sock.create_connection(("127.0.0.1", port), timeout=2) as s_head:
                s_head.sendall(b"HEAD /api/state HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")
                raw_h = b""
                while True:
                    ch = s_head.recv(1024)
                    if not ch: break
                    raw_h += ch
                assert b"200 OK" in raw_h and raw_h.split(b"\r\n\r\n", 1)[1] == b""
        finally:
            srv.send_signal(signal.SIGTERM)
            rc_srv = srv.wait(timeout=2)
            assert rc_srv == 0, f"bobc serve ({bpath}) did not exit cleanly on SIGTERM (rc={rc_srv})"

    # Wave 8 MCP `batch` single-turn pipeline + nested batch rejection + non-JSON brace text safety
    b_reqs = [
        {"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"batch","arguments":{
            "stop_on_error": True,
            "calls": [
                {"tool":"eval","args":{"script":"p = box(2,2,0.5) | cut(cyl(0.3,1)) | mat(\"steel\")","json":True}},
                {"tool":"verify","args":{"no_overlap":True,"require_visible":True}},
                {"tool":"bom","args":{"unit":"mm"}},
                {"tool":"export","args":{"out":"batched.glb"}}
            ]
        }}},
        {"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"batch","arguments":{
            "calls": [{"tool":"batch","args":{"calls":[]}}]
        }}}
    ]
    pb = subprocess.run([bobc, "mcp", "--root", sb_dir], input="\n".join(json.dumps(r) for r in b_reqs) + "\n", capture_output=True, text=True, timeout=15)
    assert pb.returncode == 0, pb.stderr
    b_res = {json.loads(l)["id"]: json.loads(l)["result"] for l in pb.stdout.strip().splitlines() if l.strip()}
    assert not b_res[1]["isError"], b_res[1]
    b1_obj = json.loads(b_res[1]["content"][0]["text"])
    assert b1_obj["ok"] is True and b1_obj["executed"] == 4 and os.path.isfile(os.path.join(sb_dir, "batched.glb")), b1_obj
    assert b_res[2]["isError"] is True, "nested MCP batch must be rejected"

    # Wave 8 Shell NDJSON `bobc batch --root` runner + json:true single-line framing + malformed line recovery + sandbox enforcement
    nd_lines = [
        json.dumps({"cmd":"eval","script":"k = box(1,1,1) | mat(\"aluminum\")","json":True}),
        "not valid json line",
        json.dumps({"cmd":"verify","no_overlap":True}),
        json.dumps({"cmd":"bom","unit":"cm"}),
        json.dumps({"cmd":"export","out":"ndjson_ok.glb"}),
        json.dumps({"cmd":"export","out":"/tmp/ndjson_escape.glb"}),
    ]
    pnd = subprocess.run([bobc, "batch", "--root", sb_dir, "--max-mem", "128"], input="\n".join(nd_lines) + "\n", capture_output=True, text=True, timeout=15)
    assert pnd.returncode == 0, pnd.stderr
    nd_out = [json.loads(l) for l in pnd.stdout.strip().splitlines() if l.strip()]
    assert len(nd_out) == 6 and nd_out[0]["ok"] is True and nd_out[1]["ok"] is False, nd_out
    assert all(nd_out[i]["ok"] is True for i in (2, 3, 4)), nd_out
    assert os.path.isfile(os.path.join(sb_dir, "ndjson_ok.glb"))
    assert nd_out[5]["ok"] is False, "bobc batch --root MUST reject out-of-root escape"

    # Wave 8 shared library libbobc.so ctypes bridge smoke test (Blender/Python zero-IPC)
    root_repo = os.path.dirname(os.path.dirname(os.path.dirname(bobc)))
    lib_so = os.path.join(root_repo, "build", "release", "libbobc.so")
    if os.path.isfile(lib_so):
        ffi_out = subprocess.check_output([sys.executable, os.path.join(root_repo, "examples", "blender_bridge.py")], text=True)
        assert "part[0]:" in ffi_out and "part[1]:" in ffi_out, ffi_out

    print(f"[verify:mcp] PASS: 12 MCP tools (incl. batch) + Shell NDJSON batch + Warm HTTP REST API + libbobc FFI + dual framing + inline PNG + BOM + CLI verify/bom/diff/sweep/serve (glibc+musl SIGTERM, mass={bom_obj['total_mass_g']:.2f}g, solve r={sw_obj['solved_value']:.4f})")
PY
}

run_low_end() {
    echo "=== [verify:low-end] Testing forced-scalar mode, tiny-budget OOM safety, and low-end draft/export ==="
    BOBC_FORCE_SCALAR=1 "$ROOT_DIR/build/release/bobc_unit_tests"
    BOBC_FORCE_SCALAR=1 "$ROOT_DIR/build/release-scalar/bobc_unit_tests"
    "$ROOT_DIR/build/release-scalar/bobc" eval "$ROOT_DIR/bench/fixtures/bracket_4hole.pipe" --critique --draw /tmp/bobc_lowend.svg --callouts --fit H7/g6 --render /tmp/bobc_lowend.png --view quad --size 320x180
    test -s /tmp/bobc_lowend.svg && test -s /tmp/bobc_lowend.png
    rm -f /tmp/bobc_lowend.svg /tmp/bobc_lowend.png
    echo "[verify:low-end] PASS: scalar forced mode + quad render + SVG callouts/fit verified"
}

run_repro() {
    echo "=== [verify:repro] Running two-path reproducibility, SHA256SUMS, and SBOM ==="
    bash "$ROOT_DIR/tools/repro_check.sh"
    (cd "$ROOT_DIR" && sha256sum -c "$ROOT_DIR/dist/SHA256SUMS.txt")
}

case "$MODE" in
    parity)  run_parity ;;
    wasm)    run_wasm ;;
    formal)  run_formal ;;
    mcp)     run_mcp ;;
    low-end) run_low_end ;;
    repro)   run_repro ;;
    all)
        run_parity
        run_wasm
        run_mcp
        run_low_end
        run_formal
        run_repro
        ;;
    *)
        echo "Usage: $0 [parity|wasm|formal|low-end|mcp|repro|all]" >&2
        exit 2
        ;;
esac
echo "=== [verify:$MODE] ALL CHECKS PASSED ==="
