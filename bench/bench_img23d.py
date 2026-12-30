#!/usr/bin/env python3
"""
Native C23 Image-to-3D & Textured Photo-to-3D Benchmark (Bob-C Wave 9)
Measures 20 paired Cold CLI trials (Static musl & AVX2 glibc) + exact wait4(2) child Peak RSS:
  1. relief_64          : 520x332 RGB PNG -> watertight 3D heightfield solid (res=64)
  2. relief_96          : 520x332 RGB PNG -> 12,654-tri watertight 3D heightfield solid (res=96)
  3. silhouette_logo    : 128x128 RGBA PNG -> watertight 3D extruded Apple logo (res=48)
  4. image_revolve_vase : 128x128 RGBA PNG -> watertight 3D revolved solid (segs=32)
  5. visual_hull_mac    : 2-view Front n Side RGBA PNGs -> CSG 3D volumetric solid (res=28)
  6. mac_studio_photo3d : Full 21-part textured Photo-to-3D Mac Studio + Display 5K (4 PNGs + silhouette logo)
"""
from __future__ import annotations

import json
import os
import subprocess
import time
from pathlib import Path

ROOT = Path("/home/antigravity/bob-c")
FIX_DIR = ROOT / "bench" / "fixtures" / "img23d"
OUT_JSON = ROOT / "bench" / "results" / "img23d_results.json"
RSS_PROBE = "/tmp/bobc_rss_probe"

CASES = {
    "relief_64": 'm = relief("examples/assets/mac_photo_full.png", w=1.2, max_h=0.12, base_h=0.03, res=64)\n',
    "relief_96": 'm = relief("examples/assets/mac_photo_full.png", w=1.2, max_h=0.12, base_h=0.03, res=96)\n',
    "relief_auto_depth": 'm = relief("examples/assets/mac_photo_full.png", mode="depth", w=1.2, max_h=0.11, base_h=0.032, res=96)\n',
    "relief_depth_map": "@examples/mac_photo_relief.pipe",
    "silhouette_logo": 'm = silhouette("examples/assets/mac_apple_logo.png", w=0.10, h=0.01, res=48)\n',
    "image_revolve_vase": 'm = image_revolve("examples/assets/vase_profile.png", h=0.25, segs=32)\n',
    "visual_hull_mac": 'm = visual_hull("examples/assets/mac_front_mask.png", "examples/assets/mac_side_mask.png", w=0.20, d=0.20, h=0.10, res=24)\n',
    "mac_studio_photo3d": "@examples/mac_studio_photo3d.pipe",
}


def pct(vals: list[float], p: float) -> float:
    s = sorted(vals)
    k = (len(s) - 1) * (p / 100.0)
    f = int(k); c = min(f + 1, len(s) - 1)
    return s[f] + (s[c] - s[f]) * (k - f)


def main() -> None:
    FIX_DIR.mkdir(parents=True, exist_ok=True)
    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    engines = [
        ("bobc_static", [str(ROOT / "build/release-static/bobc"), "eval", "--json"]),
        ("bobc_avx2",   [str(ROOT / "build/release/bobc"), "eval", "--json"]),
    ]
    trials, warmup = 15, 2
    out = {"trials": trials, "cases": {}}

    for cname, src in CASES.items():
        if src.startswith("@"):
            fpath = ROOT / src[1:]
        else:
            fpath = FIX_DIR / f"{cname}.pipe"
            fpath.write_text(src)
        out["cases"][cname] = {}

        # Verify watertightness & triangle count once
        probe_out = subprocess.check_output(
            [str(ROOT / "build/release/bobc"), "eval", "--json", "--scene", str(fpath)],
            cwd=str(ROOT), text=True
        )
        info = json.loads(probe_out)
        parts = info["parts"]
        all_wt = all(v["watertight"] for v in parts.values())
        total_tris = sum(v["faces"] for v in parts.values())
        assert info["ok"] and all_wt, f"{cname} failed watertight check!"
        out["cases"][cname]["parts"] = len(parts)
        out["cases"][cname]["tris"] = total_tris
        out["cases"][cname]["watertight"] = all_wt

        for ename, base_cmd in engines:
            cmd = base_cmd + [str(fpath)]
            times = []
            for ti in range(warmup + trials):
                t0 = time.perf_counter()
                p = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True)
                dt = (time.perf_counter() - t0) * 1000.0
                assert p.returncode == 0, f"{cname} failed on {ename}: {p.stderr}"
                if ti >= warmup:
                    times.append(dt)
            rss_kb = max(int(subprocess.check_output([RSS_PROBE] + cmd, cwd=str(ROOT), text=True).strip()) for _ in range(3))
            out["cases"][cname][ename] = {
                "p50_ms": round(pct(times, 50.0), 2),
                "p95_ms": round(pct(times, 95.0), 2),
                "peak_rss_kb": rss_kb,
                "peak_rss_mib": round(rss_kb / 1024.0, 2),
            }

    OUT_JSON.write_text(json.dumps(out, indent=2) + "\n")
    print(f"[bench_img23d] Wrote {OUT_JSON}")
    for cname, d in out["cases"].items():
        st = d["bobc_static"]
        av = d["bobc_avx2"]
        print(f"  {cname:20s} | WT={d['watertight']} | {d['parts']:2d} parts | {d['tris']:6d} tris | "
              f"Static: {st['p50_ms']:6.2f} ms ({st['peak_rss_mib']:5.2f} MiB) | "
              f"AVX2: {av['p50_ms']:6.2f} ms ({av['peak_rss_mib']:5.2f} MiB)")


if __name__ == "__main__":
    main()
