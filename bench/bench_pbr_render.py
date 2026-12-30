#!/usr/bin/env python3
"""
Wave 10 PBR CPU Path Tracing & Fast Shaded Rendering Benchmark:
Bob-C Wave 10 (Adaptive Variance Sampling + GGX Specular NEE + Albedo/Normal Guided Denoiser)
vs Bob v1.3.3 (pinned musl AVX2) vs Sculta v0.6.0 (fast shaded only; no PBR path tracer).

Measures paired Cold CLI trials + exact posix_spawn/wait4(2) child Peak RSS on identical
portable .pipe scenes (`bench/fixtures/scenes_portable/`).
"""
from __future__ import annotations

import json
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path("/home/antigravity/bob-c")
SCENES_DIR = ROOT / "bench" / "fixtures" / "scenes_portable"
OUT_JSON = ROOT / "bench" / "results" / "pbr_render_results.json"
RSS_PROBE = "/tmp/bobc_rss_probe"

BOBC_AVX2 = str(ROOT / "build/release/bobc")
BOBC_STATIC = str(ROOT / "build/release-static/bobc")
BOB_BIN = "/home/antigravity/refs/bin/bob-linux-x86_64"
SCULTA_BIN = "/home/antigravity/refs/bin/sculta"


def pct(vals: list[float], p: float) -> float:
    s = sorted(vals)
    k = (len(s) - 1) * (p / 100.0)
    f = int(k)
    c = min(f + 1, len(s) - 1)
    return s[f] + (s[c] - s[f]) * (k - f)


def bench_cmd(cmd: list[str], trials: int, warmup: int) -> dict:
    times: list[float] = []
    for i in range(warmup + trials):
        t0 = time.perf_counter()
        p = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True)
        dt = (time.perf_counter() - t0) * 1000.0
        if p.returncode != 0:
            raise RuntimeError(f"Failed {' '.join(cmd)}: {p.stderr[:300]}")
        if i >= warmup:
            times.append(dt)
    rss_kb = max(int(subprocess.check_output([RSS_PROBE] + cmd, cwd=str(ROOT), text=True).strip()) for _ in range(2))
    return {
        "p50_ms": round(pct(times, 50.0), 1),
        "p95_ms": round(pct(times, 95.0), 1),
        "peak_rss_kb": rss_kb,
        "peak_rss_mib": round(rss_kb / 1024.0, 2),
    }


def main() -> None:
    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    scenes = [
        ("mac_studio_desk", SCENES_DIR / "mac_studio_desk_portable.pipe"),
        ("modern_villa",    SCENES_DIR / "modern_villa_portable.pipe"),
        ("farm_game_pack",  SCENES_DIR / "farm_game_pack_portable.pipe"),
    ]
    out: dict = {"size": "640x360", "pbr_spp": 24, "pbr": {}, "fast": {}}

    with tempfile.TemporaryDirectory(prefix="bobc_pbr_bench_") as td:
        out_png = str(Path(td) / "out.png")

        # 1. PBR CPU Path Tracing (640x360 @ 24 spp, denoised): Bob-C AVX2 vs Bob-C Static vs Bob v1.3.3
        for sname, spath in scenes:
            out["pbr"][sname] = {}
            pbr_engines = [
                ("bobc_avx2",   [BOBC_AVX2,   "render", "--scene", "--mode", "pbr", "--spp", "24", "--size", "640x360", "--out", out_png, str(spath)]),
                ("bobc_static", [BOBC_STATIC, "render", "--scene", "--mode", "pbr", "--spp", "24", "--size", "640x360", "--out", out_png, str(spath)]),
                ("bob_v133",    [BOB_BIN,     "render", "--scene", "--spp", "24", "--size", "640x360", "--out", out_png, str(spath)]),
            ]
            for ename, cmd in pbr_engines:
                out["pbr"][sname][ename] = bench_cmd(cmd, trials=5, warmup=1)
            av = out["pbr"][sname]["bobc_avx2"]
            st = out["pbr"][sname]["bobc_static"]
            bo = out["pbr"][sname]["bob_v133"]
            print(f"[PBR  24spp] {sname:16s} | Bob-C AVX2: {av['p50_ms']:7.1f} ms ({av['peak_rss_mib']:5.2f} MiB) | "
                  f"Bob-C Static: {st['p50_ms']:7.1f} ms ({st['peak_rss_mib']:5.2f} MiB) | "
                  f"Bob v1.3.3: {bo['p50_ms']:7.1f} ms ({bo['peak_rss_mib']:5.2f} MiB) | "
                  f"Speedup: {bo['p50_ms']/av['p50_ms']:.2f}x")

        # 2. Fast Shaded Preview (640x360): Bob-C Static vs Bob-C AVX2 vs Bob v1.3.3 vs Sculta v0.6.0
        for sname, spath in scenes:
            out["fast"][sname] = {}
            fast_engines = [
                ("bobc_static", [BOBC_STATIC, "render", "--scene", "--fast", "--size", "640x360", "--out", out_png, str(spath)]),
                ("bobc_avx2",   [BOBC_AVX2,   "render", "--scene", "--fast", "--size", "640x360", "--out", out_png, str(spath)]),
                ("bob_v133",    [BOB_BIN,     "render", "--scene", "--fast", "--size", "640x360", "--out", out_png, str(spath)]),
                ("sculta_v060", [SCULTA_BIN,  "render", str(spath), "--out", out_png, "--size", "480"]),
            ]
            for ename, cmd in fast_engines:
                out["fast"][sname][ename] = bench_cmd(cmd, trials=8, warmup=2)
            st = out["fast"][sname]["bobc_static"]
            bo = out["fast"][sname]["bob_v133"]
            sc = out["fast"][sname]["sculta_v060"]
            print(f"[FAST 640p ] {sname:16s} | Bob-C Static: {st['p50_ms']:6.1f} ms ({st['peak_rss_mib']:5.2f} MiB) | "
                  f"Bob v1.3.3: {bo['p50_ms']:6.1f} ms ({bo['peak_rss_mib']:5.2f} MiB) | "
                  f"Sculta: {sc['p50_ms']:6.1f} ms ({sc['peak_rss_mib']:5.2f} MiB)")

    OUT_JSON.write_text(json.dumps(out, indent=2) + "\n")
    print(f"[bench_pbr_render] Wrote {OUT_JSON}")


if __name__ == "__main__":
    main()
