#!/usr/bin/env python3
"""
AI Agent Control Channel Benchmark for Bob-C (Apples-to-Apples Parametric Iteration).
Varies plate width `w` on EVERY iteration (2.40 + 0.01*i -> 2.80 + 0.01*i) so warm
channels execute REAL CSG booleans on the edited part while reusing the LRU cache for
the unchanged `boss` part (zero 100%-cache-hit bias!).

Compares end-to-end 5-step CAD iteration loop latency (P50/P95 ms & ops/sec):
  1. Cold Static CLI (5 process spawns)
  2. Persistent MCP stdio (5 sequential JSON-RPC calls)
  3. Warm Loopback HTTP REST API (`bobc serve`: POST /api/eval x2, POST /api/verify, GET /api/bom, GET /api/state)
  4. Shell NDJSON `bobc batch` (1 warm process, 5 zero-boilerplate JSONL lines)
  5. Persistent MCP stdio `batch` (1 JSON-RPC round-trip for all 5 steps)
And separately measures:
  6. Direct In-Process `libbobc.so` ctypes FFI (2-eval parametric loop + part bounds, zero-IPC)
"""
from __future__ import annotations

import ctypes
import json
import signal
import statistics
import subprocess
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RES_DIR = ROOT / "bench" / "results"
OUT_JSON = RES_DIR / "agent_api_results.json"


def make_scripts(step: int) -> tuple[str, str]:
    w1 = 2.40 + 0.01 * step
    w2 = 2.80 + 0.01 * step
    s1 = (
        f'w = {w1:.3f}\n'
        'plate = box(w, 1.6, 0.35) | cut(cyl(0.22, 0.6, at=(-0.6, 0, 0))) | cut(cyl(0.22, 0.6, at=(0.6, 0, 0))) | mat("aluminum")\n'
        'boss = cyl(0.32, 0.5, at=(0, 0, 0.43)) | cut(cyl(0.14, 0.7, at=(0, 0, 0.43))) | mat("steel")\n'
    )
    s2 = (
        f'w = {w2:.3f}\n'
        'plate = box(w, 1.6, 0.35) | cut(cyl(0.22, 0.6, at=(-0.7, 0, 0))) | cut(cyl(0.22, 0.6, at=(0.7, 0, 0))) | mat("aluminum")\n'
        'boss = cyl(0.32, 0.5, at=(0, 0, 0.43)) | cut(cyl(0.14, 0.7, at=(0, 0, 0.43))) | mat("steel")\n'
    )
    return s1, s2


def pct(vals: list[float], p: float) -> float:
    s = sorted(vals)
    if not s:
        return 0.0
    k = (len(s) - 1) * (p / 100.0)
    f = int(k)
    c = min(f + 1, len(s) - 1)
    return s[f] + (s[c] - s[f]) * (k - f)


def summarize(samples_ms: list[float], ops_per_iter: int = 5) -> dict:
    p50 = pct(samples_ms, 50.0)
    p95 = pct(samples_ms, 95.0)
    mean = statistics.mean(samples_ms)
    return {
        "iters": len(samples_ms),
        "ops_per_iter": ops_per_iter,
        "p50_ms": round(p50, 4),
        "p95_ms": round(p95, 4),
        "mean_ms": round(mean, 4),
        "per_op_p50_ms": round(p50 / ops_per_iter, 4),
        "ops_per_sec": round((ops_per_iter * 1000.0) / max(p50, 1e-6), 1),
    }


def bench_cold_static_cli(static_bin: Path, td: Path, warmup: int, iters: int) -> dict:
    samples = []
    for i in range(warmup + iters):
        s1, s2 = make_scripts(i)
        f1 = td / f"v1_{i}.pipe"
        f2 = td / f"v2_{i}.pipe"
        f1.write_text(s1)
        f2.write_text(s2)
        t0 = time.perf_counter()
        subprocess.run([str(static_bin), "eval", "--json", str(f1)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run([str(static_bin), "eval", "--json", str(f2)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run([str(static_bin), "verify", "--no-overlap", "--require-visible", "--json", str(f2)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run([str(static_bin), "bom", "--unit", "mm", "--json", str(f2)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run([str(static_bin), "eval", "--json", str(f2)], check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        dt = (time.perf_counter() - t0) * 1000.0
        if i >= warmup:
            samples.append(dt)
    return summarize(samples, 5)


def bench_mcp_sequential(bin_path: Path, td: Path, warmup: int, iters: int) -> dict:
    proc = subprocess.Popen(
        [str(bin_path), "mcp", "--root", str(td)],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True, bufsize=1,
    )
    assert proc.stdin and proc.stdout
    try:
        req_id = 1
        def call(name: str, args: dict) -> dict:
            nonlocal req_id
            payload = {"jsonrpc": "2.0", "id": req_id, "method": "tools/call", "params": {"name": name, "arguments": args}}
            req_id += 1
            proc.stdin.write(json.dumps(payload) + "\n")
            proc.stdin.flush()
            return json.loads(proc.stdout.readline())

        samples = []
        for i in range(warmup + iters):
            s1, s2 = make_scripts(i)
            t0 = time.perf_counter()
            r1 = call("eval", {"script": s1})
            r2 = call("eval", {"script": s2})
            r3 = call("verify", {"no_overlap": True, "require_visible": True})
            r4 = call("bom", {"unit": "mm"})
            r5 = call("inspect", {})
            dt = (time.perf_counter() - t0) * 1000.0
            assert not r1["result"].get("isError") and not r2["result"].get("isError")
            assert not r3["result"].get("isError") and not r4["result"].get("isError") and not r5["result"].get("isError")
            if i >= warmup:
                samples.append(dt)
        return summarize(samples, 5)
    finally:
        proc.stdin.close()
        proc.wait(timeout=5)


def bench_mcp_batch(bin_path: Path, td: Path, warmup: int, iters: int) -> dict:
    proc = subprocess.Popen(
        [str(bin_path), "mcp", "--root", str(td)],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True, bufsize=1,
    )
    assert proc.stdin and proc.stdout
    try:
        samples = []
        for i in range(warmup + iters):
            s1, s2 = make_scripts(i)
            batch_args = {
                "stop_on_error": True,
                "calls": [
                    {"tool": "eval", "args": {"script": s1}},
                    {"tool": "eval", "args": {"script": s2}},
                    {"tool": "verify", "args": {"no_overlap": True, "require_visible": True}},
                    {"tool": "bom", "args": {"unit": "mm"}},
                    {"tool": "inspect", "args": {}},
                ],
            }
            payload = {"jsonrpc": "2.0", "id": i + 1, "method": "tools/call", "params": {"name": "batch", "arguments": batch_args}}
            t0 = time.perf_counter()
            proc.stdin.write(json.dumps(payload) + "\n")
            proc.stdin.flush()
            resp = json.loads(proc.stdout.readline())
            dt = (time.perf_counter() - t0) * 1000.0
            assert not resp["result"].get("isError"), resp
            if i >= warmup:
                samples.append(dt)
        return summarize(samples, 5)
    finally:
        proc.stdin.close()
        proc.wait(timeout=5)


def bench_shell_ndjson(bin_path: Path, td: Path, warmup: int, iters: int) -> dict:
    proc = subprocess.Popen(
        [str(bin_path), "batch", "--root", str(td)],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        text=True, bufsize=1,
    )
    assert proc.stdin and proc.stdout
    try:
        samples = []
        for i in range(warmup + iters):
            s1, s2 = make_scripts(i)
            cmds = [
                json.dumps({"cmd": "eval", "script": s1, "json": True}) + "\n",
                json.dumps({"cmd": "eval", "script": s2, "json": True}) + "\n",
                json.dumps({"cmd": "verify", "no_overlap": True, "require_visible": True}) + "\n",
                json.dumps({"cmd": "bom", "unit": "mm"}) + "\n",
                json.dumps({"cmd": "inspect"}) + "\n",
            ]
            t0 = time.perf_counter()
            for c in cmds:
                proc.stdin.write(c)
                proc.stdin.flush()
                r = json.loads(proc.stdout.readline())
                assert r.get("ok") is True, r
            dt = (time.perf_counter() - t0) * 1000.0
            if i >= warmup:
                samples.append(dt)
        return summarize(samples, 5)
    finally:
        proc.stdin.close()
        proc.wait(timeout=5)


def bench_http_rest(bin_path: Path, td: Path, warmup: int, iters: int) -> dict:
    f1 = td / "serve.pipe"
    f1.write_text(make_scripts(0)[0])
    port = 18842
    srv = subprocess.Popen(
        [str(bin_path), "serve", str(f1), "--port", str(port)],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
    )
    base = f"http://127.0.0.1:{port}"
    try:
        for _ in range(40):
            try:
                with urllib.request.urlopen(f"{base}/api/state", timeout=1) as r:
                    if r.status == 200:
                        break
            except Exception:
                time.sleep(0.03)
        else:
            raise RuntimeError("bobc serve did not become ready")

        samples = []
        for i in range(warmup + iters):
            s1, s2 = make_scripts(i)
            b1 = s1.encode("utf-8")
            b2 = s2.encode("utf-8")
            t0 = time.perf_counter()
            req1 = urllib.request.Request(f"{base}/api/eval", data=b1, method="POST")
            with urllib.request.urlopen(req1, timeout=5) as r:
                assert json.loads(r.read())["ok"] is True
            req2 = urllib.request.Request(f"{base}/api/eval", data=b2, method="POST")
            with urllib.request.urlopen(req2, timeout=5) as r:
                assert json.loads(r.read())["ok"] is True
            req3 = urllib.request.Request(f"{base}/api/verify?no_overlap=1&require_visible=1", data=b"", method="POST")
            with urllib.request.urlopen(req3, timeout=5) as r:
                assert json.loads(r.read())["ok"] is True
            with urllib.request.urlopen(f"{base}/api/bom?unit=mm", timeout=5) as r:
                assert json.loads(r.read())["ok"] is True
            with urllib.request.urlopen(f"{base}/api/state", timeout=5) as r:
                assert json.loads(r.read())["ok"] is True
            dt = (time.perf_counter() - t0) * 1000.0
            if i >= warmup:
                samples.append(dt)
        return summarize(samples, 5)
    finally:
        srv.send_signal(signal.SIGTERM)
        srv.wait(timeout=3)


def bench_libbobc_ctypes_2eval(lib_path: Path, warmup: int, iters: int) -> dict:
    """Separate apples-to-apples 2-eval + bounds in-process FFI benchmark (varying `w` per iter)."""
    lib = ctypes.CDLL(str(lib_path))
    lib.bobc_ctx_create.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    lib.bobc_ctx_create.restype = ctypes.c_void_p
    lib.bobc_ctx_destroy.argtypes = [ctypes.c_void_p]
    lib.bobc_doc_create.argtypes = [ctypes.c_void_p]
    lib.bobc_doc_create.restype = ctypes.c_void_p
    lib.bobc_doc_destroy.argtypes = [ctypes.c_void_p]
    lib.bobc_doc_set_source.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t]
    lib.bobc_doc_set_source.restype = ctypes.c_int
    lib.bobc_doc_eval.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
    lib.bobc_doc_eval.restype = ctypes.c_int
    lib.bobc_doc_scene.argtypes = [ctypes.c_void_p]
    lib.bobc_doc_scene.restype = ctypes.c_void_p
    lib.bobc_scene_part_count.argtypes = [ctypes.c_void_p]
    lib.bobc_scene_part_count.restype = ctypes.c_size_t
    lib.bobc_scene_bounds.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_double), ctypes.POINTER(ctypes.c_double)]
    lib.bobc_scene_bounds.restype = ctypes.c_int

    ctx = lib.bobc_ctx_create(None, None)
    doc = lib.bobc_doc_create(ctx)
    bmin = (ctypes.c_double * 3)()
    bmax = (ctypes.c_double * 3)()
    try:
        samples = []
        for i in range(warmup + iters):
            s1, s2 = make_scripts(i)
            b1 = s1.encode("utf-8")
            b2 = s2.encode("utf-8")
            t0 = time.perf_counter()
            assert lib.bobc_doc_set_source(doc, b1, len(b1)) == 0
            assert lib.bobc_doc_eval(doc, None, None) == 0
            assert lib.bobc_doc_set_source(doc, b2, len(b2)) == 0
            assert lib.bobc_doc_eval(doc, None, None) == 0
            sc = lib.bobc_doc_scene(doc)
            assert lib.bobc_scene_part_count(sc) == 2
            assert lib.bobc_scene_bounds(sc, bmin, bmax) == 0
            dt = (time.perf_counter() - t0) * 1000.0
            if i >= warmup:
                samples.append(dt)
        return summarize(samples, 2)
    finally:
        lib.bobc_doc_destroy(doc)
        lib.bobc_ctx_destroy(ctx)


def main() -> None:
    RES_DIR.mkdir(parents=True, exist_ok=True)
    bin_avx2 = ROOT / "build" / "release" / "bobc"
    bin_static = ROOT / "build" / "release-static" / "bobc"
    lib_shared = ROOT / "build" / "release" / "libbobc.so"
    if not bin_static.is_file():
        bin_static = bin_avx2

    warmup = 3
    iters = 20
    with tempfile.TemporaryDirectory(prefix="bobc_agent_bench_") as tdir:
        td = Path(tdir)
        res = {
            "workload": "5-step parametric CAD loop (varying plate width `w` every trial -> real CSG + unchanged-part LRU cache reuse): eval(v1) -> eval(v2) -> verify(no_overlap+4-view visible) -> bom(mm) -> inspect",
            "warmup": warmup,
            "iters": iters,
            "channels": {
                "cold_static_cli": bench_cold_static_cli(bin_static, td, warmup, iters),
                "mcp_5_calls": bench_mcp_sequential(bin_avx2, td, warmup, iters),
                "http_rest_api": bench_http_rest(bin_avx2, td, warmup, iters),
                "shell_ndjson_batch": bench_shell_ndjson(bin_avx2, td, warmup, iters),
                "mcp_batch_1_call": bench_mcp_batch(bin_avx2, td, warmup, iters),
            },
        }
        base_p50 = res["channels"]["cold_static_cli"]["p50_ms"]
        for k, v in res["channels"].items():
            v["speedup_vs_cold_cli"] = round(base_p50 / max(v["p50_ms"], 1e-6), 2)
        if lib_shared.is_file():
            res["ffi_2eval"] = bench_libbobc_ctypes_2eval(lib_shared, warmup, iters)

    OUT_JSON.write_text(json.dumps(res, indent=2) + "\n")
    print(f"[bench_agent_api] Wrote {OUT_JSON}")
    for k, v in res["channels"].items():
        print(f"  {k:22s}: P50={v['p50_ms']:7.3f} ms | P95={v['p95_ms']:7.3f} ms | {v['ops_per_sec']:8.1f} ops/s | {v['speedup_vs_cold_cli']:6.2f}x vs Cold CLI")
    if "ffi_2eval" in res:
        f = res["ffi_2eval"]
        print(f"  {'libbobc_ffi (2-eval)':22s}: P50={f['p50_ms']:7.3f} ms | P95={f['p95_ms']:7.3f} ms | {f['per_op_p50_ms']:.3f} ms/eval | {f['ops_per_sec']:8.1f} evals/s")


if __name__ == "__main__":
    main()
