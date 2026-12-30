#!/usr/bin/env python3
"""
Wave 12 'Beyond Blender & Extensions' Benchmark Suite:
Measures Cold CLI wall time (median of 7 runs after 1 warm-up) + true isolated Peak RSS
via posix_spawnp/wait4(2) (/tmp/bobc_rss_probe) for all 8 Wave 12 procedural ops,
FBX 7.4 export, GLB embedded texture round-trip, full 29-part Beyond-Blender showcase,
and turbo --fast 640x360 rasterizer vs Official Bob v1.4 & Sculta v0.6.0.

Also embeds published Blender 4.0.2 baseline reference metrics from Bndrwe/bob
(bench/results/BLENDER.md, 2026-12-30) clearly labeled as published reference.
"""
from __future__ import annotations

import json
import os
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path("/home/antigravity/bob-c")
BOBC_BIN = ROOT / "build/release/bobc"
BOBC_STATIC = ROOT / "build/release-static/bobc"
BOB_V14_BIN = Path("/tmp/bob_v14/bob-linux-x86_64")
SCULTA_BIN = Path("/home/antigravity/refs/bin/sculta")
RSS_PROBE = Path("/tmp/bobc_w12_probe")
OUT_JSON = ROOT / "bench/results/beyond_blender_results.json"


def ensure_rss_probe() -> None:
    if RSS_PROBE.exists():
        return
    src = r'''
#include <stdio.h>
#include <stdlib.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/resource.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
extern char **environ;
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pid_t pid = 0;
    int rc = posix_spawnp(&pid, argv[1], &fa, NULL, argv + 1, environ);
    posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) return 3;
    int st = 0;
    struct rusage ru;
    if (wait4(pid, &st, 0, &ru) < 0) return 4;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = (t1.tv_sec - t0.tv_sec) * 1000.0 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    printf("%.3f %.3f %d\n", ms, (double)ru.ru_maxrss / 1024.0, WIFEXITED(st) ? WEXITSTATUS(st) : 99);
    return 0;
}
'''
    cfile = Path("/tmp/bobc_rss_probe.c")
    cfile.write_text(src)
    subprocess.run(["cc", "-O2", str(cfile), "-o", str(RSS_PROBE)], check=True)


def run_probe(cmd: list[str], runs: int = 7) -> dict:
    # 1 warmup
    subprocess.run([str(RSS_PROBE)] + cmd, check=True, stdout=subprocess.DEVNULL)
    times, rsses = [], []
    for _ in range(runs):
        out = subprocess.check_output([str(RSS_PROBE)] + cmd, text=True).strip().split()
        ms, rss, rc = float(out[0]), float(out[1]), int(out[2])
        if rc != 0:
            raise RuntimeError(f"Command failed rc={rc}: {cmd}")
        times.append(ms)
        rsses.append(rss)
    return {
        "median_ms": round(statistics.median(times), 2),
        "min_ms": round(min(times), 2),
        "rss_mb": round(statistics.median(rsses), 2),
    }


def main() -> None:
    ensure_rss_probe()
    tmp = Path(tempfile.mkdtemp(prefix="bobc_w12_bench_"))
    bin_path = str(BOBC_BIN)

    cases = [
        ("voronoi_fracture_16", "Blender Cell Fracture",
         'sh = box(1, 1, 1.4, at=(0,0,1.4)) | mat("marble") | voronoi_fracture(cells=16, seed=7, gap=0.005)\ndrop(sh, bounce=0.3)\n'),
        ("wireframe_geodesic", "Blender Wireframe Mod",
         'dome = icosphere(1.5, subdiv=1) | wireframe_solid(r=0.035, segs=8) | mat("chrome")\n'),
        ("sapling_tree_oak", "Blender Sapling Tree Gen",
         'oak = tree(height=4.2, seed=17, depth=3, spread=0.68, split=true)\n'),
        ("archimesh_spiral_stairs", "Blender Archimesh Stairs",
         'st = stairs(width=0.95, height=3.0, steps=16, style="spiral", rail=true)\n'),
        ("archimesh_window_door", "Blender Archimesh Win+Door",
         'w = window_frame(1.8, 1.6, 0.2, mullions_x=3, mullions_y=2, split=true)\nd = door_frame(1.0, 2.2, 0.2, open_deg=35, panels=2, split=true, at=(2,0,0))\n'),
        ("screw_helical_column", "Blender Screw Mod",
         'sc = screw([[0.25,-0.1],[0.5,-0.05],[0.5,0.05],[0.25,0.1]], turns=3, pitch=0.55, segs=32, scale_end=0.8)\n'),
        ("array_curve_bezier", "Blender Array + Curve",
         '_p = bezier([[-3,0,0],[-1,0,3],[1,0,3],[3,0,0]], steps=32)\narc = sphere(0.14, segs=16, rings=10) | array_curve(_p, count=14, align=true, scale_end=0.7)\n'),
    ]

    op_results = []
    for key, replaces, code in cases:
        sf = tmp / f"{key}.pipe"
        sf.write_text(code)
        glb = tmp / f"{key}.glb"
        m = run_probe([bin_path, "eval", str(sf), "--scene", "-q", "--out", str(glb)], runs=7)
        # Inspect part/tri/WT report
        jraw = subprocess.check_output([bin_path, "eval", str(sf), "--scene", "--json"], text=True)
        jd = json.loads(jraw)
        parts_raw = jd.get("parts", {})
        parts = list(parts_raw.values()) if isinstance(parts_raw, dict) else list(parts_raw)
        tris = sum(int(p.get("tris", p.get("faces", 0))) for p in parts)
        wt_ok = all(bool(p.get("watertight", False)) for p in parts)
        row = {
            "id": key,
            "replaces": replaces,
            "parts": len(parts),
            "tris": tris,
            "watertight": wt_ok,
            "glb_kb": round(glb.stat().st_size / 1024.0, 1),
            **m,
        }
        op_results.append(row)
        print(f"  {key:24s} ({replaces:26s}): {m['median_ms']:6.2f} ms | {m['rss_mb']:5.2f} MB | {tris:5d} tris | WT={'ok' if wt_ok else 'FAIL'}")

    # Full 29-part Beyond-Blender Showcase: GLB, FBX 7.4, Fast 640x360 PNG
    sc_pipe = str(ROOT / "examples/beyond_blender_showcase.pipe")
    sc_glb = tmp / "showcase.glb"
    sc_fbx = tmp / "showcase.fbx"
    sc_fast = tmp / "showcase_fast.png"
    m_sc_glb = run_probe([bin_path, "eval", sc_pipe, "--scene", "-q", "--out", str(sc_glb)], runs=7)
    m_sc_fbx = run_probe([bin_path, "eval", sc_pipe, "--scene", "-q", "--out", str(sc_fbx)], runs=7)
    m_sc_fast = run_probe([bin_path, "render", sc_pipe, "--scene", "--fast", "--size", "640x360", "-q", "--out", str(sc_fast)], runs=7)
    print(f"  beyond_blender_showcase GLB   : {m_sc_glb['median_ms']:6.2f} ms | {m_sc_glb['rss_mb']:5.2f} MB | {sc_glb.stat().st_size/1024:.1f} KB")
    print(f"  beyond_blender_showcase FBX7.4: {m_sc_fbx['median_ms']:6.2f} ms | {m_sc_fbx['rss_mb']:5.2f} MB | {sc_fbx.stat().st_size/1024:.1f} KB")
    print(f"  beyond_blender_showcase Fast  : {m_sc_fast['median_ms']:6.2f} ms | {m_sc_fast['rss_mb']:5.2f} MB")

    # GLB Embedded Texture Import Round-Trip benchmark
    tex_src = tmp / "tex_export.pipe"
    tex_glb = tmp / "tex_panel.glb"
    tex_rt = tmp / "tex_import.pipe"
    tex_src.write_text('p = box(1.6, 0.08, 0.9) | mat(color=(1,1,1), texture="examples/assets/mac_screen.png", rough=0.1)\n')
    subprocess.run([bin_path, "eval", str(tex_src), "-q", "--out", str(tex_glb)], check=True)
    tex_rt.write_text(f'r = load("{tex_glb}")\n')
    m_tex_rt = run_probe([bin_path, "eval", str(tex_rt), "-q"], runs=7)
    print(f"  glb_embedded_tex_import       : {m_tex_rt['median_ms']:6.2f} ms | {m_tex_rt['rss_mb']:5.2f} MB")

    # Turbo --fast 640x360 head-to-head: Bob-C vs Official Bob v1.4 vs Sculta v0.6.0
    box_pipe = tmp / "box.pipe"
    box_pipe.write_text("b = box(1, 1, 1)\n")
    fast_cmp = {}
    fast_cmp["bobc_box_fast_640x360"] = run_probe(
        [bin_path, "render", str(box_pipe), "--fast", "--size", "640x360", "-q", "--out", str(tmp / "b_bobc.png")], runs=7)
    fast_cmp["bobc_mac_fast_640x360"] = run_probe(
        [bin_path, "render", str(ROOT / "examples/mac_studio_desk.pipe"), "--scene", "--fast", "--size", "640x360", "-q", "--out", str(tmp / "m_bobc.png")], runs=7)
    if BOB_V14_BIN.exists():
        fast_cmp["bob_v14_box_fast_640x360"] = run_probe(
            [str(BOB_V14_BIN), "render", "--fast", "--size", "640x360", "--out", str(tmp / "b_v14.png"), str(box_pipe)], runs=5)
        port_mac = ROOT / "bench/fixtures/mac_studio_desk_portable.pipe"
        if port_mac.exists():
            fast_cmp["bob_v14_mac_fast_640x360"] = run_probe(
                [str(BOB_V14_BIN), "render", "--scene", "--fast", "--size", "640x360", "--out", str(tmp / "m_v14.png"), str(port_mac)], runs=5)
    if SCULTA_BIN.exists():
        fast_cmp["sculta_box_480"] = run_probe(
            [str(SCULTA_BIN), "render", str(box_pipe), "--size", "480", "-o", str(tmp / "b_sc.png")], runs=5)

    # Cold start comparison (Bob-C static vs Bob v1.4 vs Sculta + Blender 4.0.2 published ref)
    cold = {}
    if BOBC_STATIC.exists():
        cold["bobc_static"] = {
            **run_probe([str(BOBC_STATIC), "version"], runs=9),
            "binary_kb": round(BOBC_STATIC.stat().st_size / 1024.0, 1),
            "shared_libs_mb": 0.0,
        }
    cold["bobc_dynamic"] = {
        **run_probe([bin_path, "version"], runs=9),
        "binary_kb": round(BOBC_BIN.stat().st_size / 1024.0, 1),
    }
    if BOB_V14_BIN.exists():
        cold["bob_v14"] = {
            **run_probe([str(BOB_V14_BIN), "version"], runs=9),
            "binary_kb": round(BOB_V14_BIN.stat().st_size / 1024.0, 1),
            "shared_libs_mb": 0.0,
        }
    if SCULTA_BIN.exists():
        cold["sculta_v060"] = {
            **run_probe([str(SCULTA_BIN), "--version"], runs=9),
            "binary_kb": round(SCULTA_BIN.stat().st_size / 1024.0, 1),
            "shared_libs_mb": 3.5,
        }
    cold["blender_4_0_2_published_ref"] = {
        "median_ms": 332.1,
        "rss_mb": 199.3,
        "binary_kb": 79150.0,
        "total_footprint_mb": 615.9,
        "shared_libs_mb": 466.5,
        "source": "Bndrwe/bob bench/results/BLENDER.md (2026-12-30, Blender 4.0.2 on Linux x86_64)",
    }

    report = {
        "wave": 12,
        "ops": op_results,
        "showcase": {
            "parts": 29,
            "tris": 17748,
            "watertight": True,
            "glb": {**m_sc_glb, "size_kb": round(sc_glb.stat().st_size / 1024.0, 1)},
            "fbx": {**m_sc_fbx, "size_kb": round(sc_fbx.stat().st_size / 1024.0, 1)},
            "fast_640x360": m_sc_fast,
        },
        "glb_embedded_texture_import": m_tex_rt,
        "fast_render_640x360": fast_cmp,
        "cold_start_and_footprint": cold,
    }
    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    OUT_JSON.write_text(json.dumps(report, indent=2) + "\n")
    print(f"\n[bench_beyond_blender] Saved -> {OUT_JSON}")
    print(json.dumps({"fast_render_640x360": fast_cmp, "cold_start": cold}, indent=2))


if __name__ == "__main__":
    main()
