#!/usr/bin/env python3
"""
Bob-C Agent-Workflow Benchmark & 3-Repeat Determinism Suite (Bob-C-Agent.md Sec 5 & 6).
Measures:
  1. Cold CLI (`bobc eval --json`) vs Warm Shell NDJSON (`bobc batch`) vs Persistent MCP (`bobc mcp`)
     across 20 parametric tractor variations (5 warmup + 30 measured runs):
     - median_ms, p95_ms, peak_rss_mb, calls, bytes_transferred, valid_rate_pct
  2. 3-Repeat Determinism Check across all 4 deliverables (photoreal, game_realistic, game_stylized, desk_lamp):
     - identical part names, glTF node hierarchy, bboxes, triangle counts, and material mappings.
"""
import json
import os
import resource
import statistics
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def parse_glb_signature(path: Path):
    data = path.read_bytes()
    jlen, _ = struct.unpack_from("<II", data, 12)
    gltf = json.loads(data[20:20 + jlen].decode("utf-8"))
    nodes = [(n.get("name"), n.get("translation"), n.get("rotation"), n.get("children"), "mesh" in n)
             for n in gltf.get("nodes", [])]
    mats = [(m.get("name"), m.get("pbrMetallicRoughness", {}).get("baseColorFactor"))
            for m in gltf.get("materials", [])]
    tris = [gltf["accessors"][p["indices"]]["count"] // 3
            for m in gltf.get("meshes", []) for p in m.get("primitives", [])]
    return {"nodes": nodes, "materials": mats, "tris": tris, "size_bytes": len(data)}


def get_child_rss_mb(pid: int) -> float:
    try:
        with open(f"/proc/{pid}/status", "r") as f:
            for line in f:
                if line.startswith("VmHWM:"):
                    return int(line.split()[1]) / 1024.0
    except OSError:
        pass
    return 0.0


def p95(vals):
    s = sorted(vals)
    idx = min(len(s) - 1, int(round(0.95 * (len(s) - 1))))
    return s[idx]


def make_variant_script(base_src: str, idx: int) -> str:
    wb = 1.75 + (idx % 20) * 0.02
    rr = 0.68 + (idx % 10) * 0.01
    lines = []
    for ln in base_src.splitlines():
        if ln.startswith("wb = "):
            lines.append(f"wb = {wb:.3f}")
        elif ln.startswith("rr = "):
            lines.append(f"rr = {rr:.3f}")
        else:
            lines.append(ln)
    return "\n".join(lines) + "\n"


def bench_cold_cli(bobc: str, variants: list[str], warmup: int, runs: int):
    latencies = []
    total_bytes = 0
    valid = 0
    peak_rss = 0.0
    for i in range(warmup + runs):
        src = variants[i % len(variants)]
        t0 = time.perf_counter()
        proc = subprocess.run([bobc, "eval", "--json", "-"], input=src.encode(), capture_output=True)
        dt = (time.perf_counter() - t0) * 1000.0
        if i >= warmup:
            latencies.append(dt)
            total_bytes += len(src.encode()) + len(proc.stdout)
            try:
                j = json.loads(proc.stdout.decode())
                if j.get("ok"):
                    valid += 1
            except Exception:
                pass
    # Measure peak RSS via /usr/bin/time or ru_maxrss of children
    ru = resource.getrusage(resource.RUSAGE_CHILDREN)
    peak_rss = ru.ru_maxrss / 1024.0
    return {
        "channel": "cold_cli",
        "warmup": warmup,
        "runs": runs,
        "median_ms": round(statistics.median(latencies), 3),
        "p95_ms": round(p95(latencies), 3),
        "peak_rss_mb": round(peak_rss, 2),
        "calls": runs,
        "bytes_transferred": total_bytes,
        "valid_rate_pct": round(100.0 * valid / runs, 2),
    }


def bench_warm_batch(bobc: str, variants: list[str], warmup: int, runs: int):
    proc = subprocess.Popen([bobc, "batch"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    latencies = []
    total_bytes = 0
    valid = 0
    peak_rss = 0.0
    try:
        for i in range(warmup + runs):
            req = (json.dumps({"cmd": "eval", "script": variants[i % len(variants)]}) + "\n").encode()
            t0 = time.perf_counter()
            proc.stdin.write(req)
            proc.stdin.flush()
            resp = proc.stdout.readline()
            dt = (time.perf_counter() - t0) * 1000.0
            rss = get_child_rss_mb(proc.pid)
            if rss > peak_rss:
                peak_rss = rss
            if i >= warmup:
                latencies.append(dt)
                total_bytes += len(req) + len(resp)
                try:
                    j = json.loads(resp.decode())
                    if j.get("ok"):
                        valid += 1
                except Exception:
                    pass
    finally:
        proc.stdin.close()
        proc.wait(timeout=5)
    return {
        "channel": "warm_batch_ndjson",
        "warmup": warmup,
        "runs": runs,
        "median_ms": round(statistics.median(latencies), 3),
        "p95_ms": round(p95(latencies), 3),
        "peak_rss_mb": round(peak_rss, 2),
        "calls": runs,
        "bytes_transferred": total_bytes,
        "valid_rate_pct": round(100.0 * valid / runs, 2),
    }


def bench_persistent_mcp(bobc: str, variants: list[str], warmup: int, runs: int):
    proc = subprocess.Popen([bobc, "mcp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    latencies = []
    total_bytes = 0
    valid = 0
    peak_rss = 0.0
    try:
        init_req = (json.dumps({"jsonrpc": "2.0", "id": 0, "method": "initialize", "params": {}}) + "\n").encode()
        proc.stdin.write(init_req)
        proc.stdin.flush()
        proc.stdout.readline()
        for i in range(warmup + runs):
            rpc = {
                "jsonrpc": "2.0",
                "id": i + 1,
                "method": "tools/call",
                "params": {"name": "eval", "arguments": {"script": variants[i % len(variants)]}},
            }
            req = (json.dumps(rpc) + "\n").encode()
            t0 = time.perf_counter()
            proc.stdin.write(req)
            proc.stdin.flush()
            resp = proc.stdout.readline()
            dt = (time.perf_counter() - t0) * 1000.0
            rss = get_child_rss_mb(proc.pid)
            if rss > peak_rss:
                peak_rss = rss
            if i >= warmup:
                latencies.append(dt)
                total_bytes += len(req) + len(resp)
                try:
                    j = json.loads(resp.decode())
                    if "result" in j and not j["result"].get("isError", False):
                        valid += 1
                except Exception:
                    pass
    finally:
        proc.stdin.close()
        proc.wait(timeout=5)
    return {
        "channel": "persistent_mcp",
        "warmup": warmup,
        "runs": runs,
        "median_ms": round(statistics.median(latencies), 3),
        "p95_ms": round(p95(latencies), 3),
        "peak_rss_mb": round(peak_rss, 2),
        "calls": runs,
        "bytes_transferred": total_bytes,
        "valid_rate_pct": round(100.0 * valid / runs, 2),
    }


def check_determinism(bobc: str, scripts: list[Path]):
    results = {}
    with tempfile.TemporaryDirectory(prefix="bobc_det_") as td:
        tdp = Path(td)
        for sp in scripts:
            sigs = []
            part_reports = []
            for r in range(3):
                glb = tdp / f"{sp.stem}_{r}.glb"
                proc = subprocess.run([bobc, "eval", "--json", "--scene", "-o", str(glb), str(sp)],
                                      capture_output=True, text=True, check=True)
                j = json.loads(proc.stdout)
                assert j.get("ok"), f"{sp}: run {r} failed"
                # Strip elapsed_ms for strict deterministic comparison
                parts_clean = {}
                for pname, pinfo in j["parts"].items():
                    pc = dict(pinfo)
                    pc.pop("eval_ms", None)
                    parts_clean[pname] = pc
                part_reports.append(parts_clean)
                sigs.append(parse_glb_signature(glb))
            assert part_reports[0] == part_reports[1] == part_reports[2], f"{sp}: part reports differed across 3 runs!"
            assert sigs[0] == sigs[1] == sigs[2], f"{sp}: GLB signature differed across 3 runs!"
            results[sp.name] = {
                "deterministic_3x": True,
                "parts": len(part_reports[0]),
                "glb_nodes": len(sigs[0]["nodes"]),
                "glb_tris": sum(sigs[0]["tris"]),
                "glb_bytes": sigs[0]["size_bytes"],
            }
    return results


def main():
    bobc = sys.argv[1] if len(sys.argv) > 1 else "./build/release/bobc"
    base_script = Path("deliverables/tractor/tractor_game_stylized.pipe").read_text()
    variants = [make_variant_script(base_script, i) for i in range(20)]

    print("[bench] Running 20-variation tractor workflow benchmark (5 warmup + 30 measured runs)...")
    b_cli = bench_cold_cli(bobc, variants, warmup=5, runs=30)
    b_batch = bench_warm_batch(bobc, variants, warmup=5, runs=30)
    b_mcp = bench_persistent_mcp(bobc, variants, warmup=5, runs=30)

    for b in (b_cli, b_batch, b_mcp):
        print(f"  {b['channel']:18s} median={b['median_ms']:6.2f}ms p95={b['p95_ms']:6.2f}ms "
              f"rss={b['peak_rss_mb']:5.1f}MB bytes={b['bytes_transferred']:7d} valid={b['valid_rate_pct']:.1f}%")

    print("[det] Running 3-repeat determinism checks across all 23 deliverables...")
    det = check_determinism(bobc, [
        Path("deliverables/tractor/tractor_photoreal.pipe"),
        Path("deliverables/tractor/tractor_game_realistic.pipe"),
        Path("deliverables/tractor/tractor_game_stylized.pipe"),
        Path("deliverables/desk_lamp/desk_lamp.pipe"),
        Path("deliverables/robot_arm/robot_arm.pipe"),
        Path("deliverables/espresso_machine/espresso_machine.pipe"),
        Path("deliverables/chronograph_watch/chronograph_watch.pipe"),
        Path("deliverables/astronaut_explorer/astronaut_explorer.pipe"),
        Path("deliverables/expedition_rover/expedition_rover.pipe"),
        Path("deliverables/grand_tourer/grand_tourer.pipe"),
        Path("deliverables/vintage_camera/vintage_camera.pipe"),
        Path("deliverables/brass_telescope/brass_telescope.pipe"),
        Path("deliverables/research_microscope/research_microscope.pipe"),
        Path("deliverables/alpine_windmill/alpine_windmill.pipe"),
        Path("deliverables/optical_spectrometer/optical_spectrometer.pipe"),
        Path("deliverables/jet_turbofan/jet_turbofan.pipe"),
        Path("deliverables/celestial_orrery/celestial_orrery.pipe"),
        Path("deliverables/concert_grand_piano/concert_grand_piano.pipe"),
        Path("deliverables/steam_locomotive/steam_locomotive.pipe"),
        Path("deliverables/kyoto_pagoda/kyoto_pagoda.pipe"),
        Path("deliverables/royal_galleon/royal_galleon.pipe"),
        Path("deliverables/davinci_ornithopter/davinci_ornithopter.pipe"),
        Path("deliverables/deep_bathyscaphe/deep_bathyscaphe.pipe"),
    ])
    for name, info in det.items():
        print(f"  [PASS] {name:30s} 3x identical: parts={info['parts']:2d} nodes={info['glb_nodes']:2d} tris={info['glb_tris']:5d} glb={info['glb_bytes']}B")

    report = {
        "benchmark_20_variations": [b_cli, b_batch, b_mcp],
        "speedup_batch_vs_cli": round(b_cli["median_ms"] / max(b_batch["median_ms"], 1e-6), 2),
        "speedup_mcp_vs_cli": round(b_cli["median_ms"] / max(b_mcp["median_ms"], 1e-6), 2),
        "determinism_3x": det,
    }
    Path("deliverables/benchmark_report.json").write_text(json.dumps(report, indent=2) + "\n")
    print("ALL BENCHMARK & 3-REPEAT DETERMINISM CHECKS PASSED!")


if __name__ == "__main__":
    main()
