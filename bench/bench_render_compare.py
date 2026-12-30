#!/usr/bin/env python3
"""
Head-to-head 3-Engine Rendering Benchmark & Side-by-Side Visual Capture:
  Bob-C vs Bob v1.3.3 vs Sculta v0.6.0 on mac_studio_desk_portable.pipe

Measures both Fast Shaded Preview AND Photorealistic PBR Path Tracing (where supported):
  - Elapsed render time (ms)
  - Exact child Peak RSS memory via /tmp/bobc_rss_probe (posix_spawnp + wait4)
  - Saves side-by-side PNG renders to docs/assets/ and artifact directory
"""
from __future__ import annotations

import json
import os
import subprocess
import time
from pathlib import Path

ROOT = Path("/home/antigravity/bob-c")
ART_DIR = Path("/home/antigravity/.gemini/jetski/brain/v1/default/jetski_remote_agents_3p_devbox/972ebafd-2fa7-4201-abaa-56b968f76c0f")
DOCS_ASSETS = ROOT / "docs" / "assets"
SCENE = ROOT / "bench" / "fixtures" / "scenes_portable" / "mac_studio_desk_portable.pipe"
OUT_JSON = ROOT / "bench" / "results" / "render_compare_results.json"
RSS_PROBE = "/tmp/bobc_rss_probe"


def run_and_measure(cmd: list[str]) -> dict:
    t0 = time.perf_counter()
    p = subprocess.run(cmd, capture_output=True, text=True)
    dt_ms = (time.perf_counter() - t0) * 1000.0
    if p.returncode != 0:
        return {"ok": False, "error": (p.stderr or p.stdout).strip()[:200]}
    rss_kb = int(subprocess.check_output([RSS_PROBE] + cmd, text=True).strip())
    return {
        "ok": True,
        "ms": round(dt_ms, 2),
        "peak_rss_kb": rss_kb,
        "peak_rss_mib": round(rss_kb / 1024.0, 2),
    }


def main() -> None:
    DOCS_ASSETS.mkdir(parents=True, exist_ok=True)
    jobs = [
        (
            "bobc_fast",
            "Bob-C Fast Shaded (800x600 AA)",
            ART_DIR / "compare_mac_bobc_fast.png",
            [str(ROOT / "build/release/bobc"), "eval", "--scene", "--fast", "--aa", "--view", "iso", "--size", "800x600",
             "--render", str(ART_DIR / "compare_mac_bobc_fast.png"), str(SCENE)],
        ),
        (
            "bobc_pbr32",
            "Bob-C PBR Path Trace (800x600, 32 spp)",
            ART_DIR / "compare_mac_bobc_pbr.png",
            [str(ROOT / "build/release/bobc"), "eval", "--scene", "--mode", "pbr", "--spp", "32", "--size", "800x600",
             "--render", str(ART_DIR / "compare_mac_bobc_pbr.png"), str(SCENE)],
        ),
        (
            "bob_fast",
            "Bob v1.3.3 Fast Shaded (800x600)",
            ART_DIR / "compare_mac_bob_fast.png",
            ["/home/antigravity/refs/bin/bob-linux-x86_64", "eval", "--scene", "--fast", "--size", "800x600",
             "--render", str(ART_DIR / "compare_mac_bob_fast.png"), str(SCENE)],
        ),
        (
            "bob_pbr32",
            "Bob v1.3.3 PBR Path Trace (800x600, 32 spp)",
            ART_DIR / "compare_mac_bob_pbr.png",
            ["/home/antigravity/refs/bin/bob-linux-x86_64", "eval", "--scene", "--spp", "32", "--size", "800x600",
             "--render", str(ART_DIR / "compare_mac_bob_pbr.png"), str(SCENE)],
        ),
        (
            "sculta_shaded",
            "Sculta v0.6.0 Shaded Preview (800px AA, no PBR)",
            ART_DIR / "compare_mac_sculta_shaded.png",
            ["/home/antigravity/refs/bin/sculta", "render", "--scene", "--view", "iso", "--mode", "shaded", "--aa", "--size", "800",
             "--out", str(ART_DIR / "compare_mac_sculta_shaded.png"), str(SCENE)],
        ),
    ]
    results = {}
    for key, label, out_png, cmd in jobs:
        r = run_and_measure(cmd)
        r["label"] = label
        r["file"] = out_png.name
        results[key] = r
        if r["ok"]:
            print(f"  {key:14s}: {r['ms']:8.2f} ms | Peak RAM={r['peak_rss_mib']:6.2f} MiB | {out_png.name}")
        else:
            print(f"  {key:14s}: FAILED ({r['error']})")

    OUT_JSON.write_text(json.dumps(results, indent=2) + "\n")
    print(f"[bench_render_compare] Wrote {OUT_JSON}")


if __name__ == "__main__":
    main()
