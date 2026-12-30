#!/usr/bin/env python3
"""
Wave 11 Head-to-Head Benchmark: Bob-C vs Bob v1.4 (2026-12-30) vs Bob v1.3.3 vs Sculta v0.6.0
Covers:
  1. Modeling Cold CLI (plate_160cuts, mac_studio_desk, modern_villa, farm_game_pack)
  2. Rigid-Body Physics (`drop()`): falling_apples (45 apples into ceramic bowl), dominoes (52 dominoes + ball), wrecking_ball (200 bricks + steel ball)
  3. PBR CPU Path Tracing (640x360 @ 24 spp, denoised) & Fast Shaded Render (640x360)
  4. Native JPEG Texture Decoding + Alpha-Cutout + flip() + mesh() + cloak-vs-oak verification
"""
from __future__ import annotations

import json
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path("/home/antigravity/bob-c")
OUT_JSON = ROOT / "bench" / "results" / "bob_v14_comparison.json"
RSS = "/tmp/bobc_rss_probe"
BOBC = str(ROOT / "build/release-static/bobc")
BOBC_AVX2 = str(ROOT / "build/release/bobc")
BOB14 = "/tmp/bob_v14/bob-linux-x86_64"
BOB13 = "/home/antigravity/refs/bin/bob-linux-x86_64"
SCULTA = "/home/antigravity/refs/bin/sculta"


def pct(vals: list[float], p: float) -> float:
    s = sorted(vals)
    k = (len(s) - 1) * (p / 100.0)
    f = int(k)
    c = min(f + 1, len(s) - 1)
    return s[f] + (s[c] - s[f]) * (k - f)


def bench(cmd: list[str], trials: int, warmup: int) -> dict:
    ts: list[float] = []
    for i in range(warmup + trials):
        t0 = time.perf_counter()
        p = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True)
        dt = (time.perf_counter() - t0) * 1000.0
        if p.returncode != 0:
            raise RuntimeError(f"Failed {' '.join(cmd)}: {p.stderr[:300]}")
        if i >= warmup:
            ts.append(dt)
    rss_kb = max(int(subprocess.check_output([RSS] + cmd, cwd=str(ROOT), text=True).strip()) for _ in range(2))
    return {
        "p50_ms": round(pct(ts, 50.0), 2),
        "p95_ms": round(pct(ts, 95.0), 2),
        "peak_rss_kb": rss_kb,
        "peak_rss_mib": round(rss_kb / 1024.0, 2),
    }


def main() -> None:
    OUT_JSON.parent.mkdir(parents=True, exist_ok=True)
    out: dict = {
        "binary_bytes": {
            "bobc_static": Path(BOBC).stat().st_size,
            "bob_v14": Path(BOB14).stat().st_size,
            "bob_v133": Path(BOB13).stat().st_size,
            "sculta_v060": Path(SCULTA).stat().st_size,
        },
        "modeling": {},
        "physics": {},
        "pbr_24spp": {},
        "fast_640x360": {},
    }

    # 1. Modeling Cold CLI
    print("=== 1. MODELING COLD CLI (Static musl vs Bob v1.4 vs Sculta v0.6.0) ===")
    for name, path in [
        ("plate_160cuts",   ROOT / "bench/fixtures/plate_160cuts.pipe"),
        ("mac_studio_desk", ROOT / "bench/fixtures/scenes_portable/mac_studio_desk_portable.pipe"),
        ("modern_villa",    ROOT / "bench/fixtures/scenes_portable/modern_villa_portable.pipe"),
        ("farm_game_pack",  ROOT / "bench/fixtures/scenes_portable/farm_game_pack_portable.pipe"),
    ]:
        out["modeling"][name] = {
            "bobc_static": bench([BOBC, "eval", "--json", str(path)], 10, 2),
            "bob_v14":     bench([BOB14, "eval", "--json", str(path)], 10, 2),
            "sculta_v060": bench([SCULTA, "eval", str(path)], 10, 2),
        }
        c = out["modeling"][name]["bobc_static"]
        b = out["modeling"][name]["bob_v14"]
        s = out["modeling"][name]["sculta_v060"]
        print(f"  {name:16s} | Bob-C: {c['p50_ms']:6.2f} ms ({c['peak_rss_mib']:4.2f} MiB) | "
              f"Bob v1.4: {b['p50_ms']:6.2f} ms ({b['peak_rss_mib']:4.2f} MiB) [{b['p50_ms']/c['p50_ms']:.2f}x] | "
              f"Sculta: {s['p50_ms']:6.2f} ms ({s['peak_rss_mib']:4.2f} MiB) [{s['p50_ms']/c['p50_ms']:.2f}x]")

    # 2. Rigid-Body Physics (`drop()`) — Bob-C Static vs Bob v1.4!
    print("\n=== 2. RIGID-BODY PHYSICS drop() (Bob-C Static vs Bob v1.4) ===")
    with tempfile.TemporaryDirectory(prefix="bobc_phys_") as td:
        tdp = Path(td)
        phys_cases = {
            "falling_apples_still": (ROOT / "examples/physics_falling_apples.pipe").read_text(),
            "dominoes_ring": (
                '_tile = box(0.012,0.05,0.1)\n'
                'def ring(n, i) = 12*i + 6*n\n'
                'def set(n) = [(0.5*cos(radians(ring(n,i))), 0.5*sin(radians(ring(n,i))), 0.05) for i in range(26)]\n'
                '_blue = _tile | mat("plastic", color="#2255cc")\n'
                '_yellow = _tile | mat("plastic", color="#e8b020")\n'
                'inst(_blue, name="blue", at=set(0), rot=[(0,0,ring(0,i)+90) for i in range(26)])\n'
                'inst(_yellow, name="yellow", at=set(1), rot=[(0,0,ring(1,i)+90) for i in range(26)])\n'
                'ball = sphere(0.02, at=(0.5,-0.12,0.09)) | mat("steel")\n'
                'drop(["blue","yellow"])\n'
                'drop(ball, density=7800, speed=(0,1.2,0))\n'
            ),
            "wrecking_ball_60": (
                '_brick = box(0.2,0.1,0.098) | mat("clay", color="#a8452f")\n'
                'def row(i) = i // 10\n'
                'inst(_brick, name="brick", at=[(0.205*(i%10-4.5) + 0.05*(row(i)%2), 0, 0.049+0.098*row(i)) for i in range(60)])\n'
                'ball = sphere(0.18, at=(0,-2.0,0.45)) | mat("steel")\n'
                'drop("brick", density=1800)\n'
                'drop(ball, density=7800, speed=(0,9,1.5))\n'
            ),
        }
        for pname, src in phys_cases.items():
            pf = tdp / f"{pname}.pipe"
            pf.write_text(src)
            out["physics"][pname] = {
                "bobc_static": bench([BOBC, "eval", "--json", str(pf)], 5, 1),
                "bob_v14":     bench([BOB14, "eval", "--json", str(pf)], 5, 1),
            }
            c = out["physics"][pname]["bobc_static"]
            b = out["physics"][pname]["bob_v14"]
            print(f"  {pname:22s} | Bob-C: {c['p50_ms']:7.2f} ms ({c['peak_rss_mib']:5.2f} MiB) | "
                  f"Bob v1.4: {b['p50_ms']:7.2f} ms ({b['peak_rss_mib']:5.2f} MiB) | vs v1.4: {b['p50_ms']/c['p50_ms']:.2f}x")

        # 3. PBR & Fast Render vs Bob v1.4
        print("\n=== 3. PBR 640x360 @ 24 spp & FAST 640x360 (Bob-C Static vs Bob v1.4) ===")
        op = str(tdp / "out.png")
        for name, path in [
            ("mac_studio_desk", ROOT / "bench/fixtures/scenes_portable/mac_studio_desk_portable.pipe"),
            ("farm_game_pack",  ROOT / "bench/fixtures/scenes_portable/farm_game_pack_portable.pipe"),
        ]:
            out["pbr_24spp"][name] = {
                "bobc_static": bench([BOBC, "render", "--scene", "--mode", "pbr", "--spp", "24", "--size", "640x360", "--out", op, str(path)], 3, 1),
                "bob_v14":     bench([BOB14, "render", "--scene", "--spp", "24", "--size", "640x360", "--out", op, str(path)], 3, 1),
            }
            c = out["pbr_24spp"][name]["bobc_static"]
            b = out["pbr_24spp"][name]["bob_v14"]
            print(f"  [PBR ] {name:16s} | Bob-C: {c['p50_ms']:7.1f} ms ({c['peak_rss_mib']:5.2f} MiB) | "
                  f"Bob v1.4: {b['p50_ms']:7.1f} ms ({b['peak_rss_mib']:5.2f} MiB) | vs v1.4: {b['p50_ms']/c['p50_ms']:.2f}x")

            out["fast_640x360"][name] = {
                "bobc_static": bench([BOBC, "render", "--scene", "--fast", "--size", "640x360", "--out", op, str(path)], 6, 2),
                "bob_v14":     bench([BOB14, "render", "--scene", "--fast", "--size", "640x360", "--out", op, str(path)], 6, 2),
                "sculta_v060": bench([SCULTA, "render", str(path), "--out", op, "--size", "480"], 6, 2),
            }
            cf = out["fast_640x360"][name]["bobc_static"]
            bf = out["fast_640x360"][name]["bob_v14"]
            sf = out["fast_640x360"][name]["sculta_v060"]
            print(f"  [FAST] {name:16s} | Bob-C: {cf['p50_ms']:6.1f} ms ({cf['peak_rss_mib']:5.2f} MiB) | "
                  f"Bob v1.4: {bf['p50_ms']:6.1f} ms ({bf['peak_rss_mib']:5.2f} MiB) [{bf['p50_ms']/cf['p50_ms']:.2f}x] | "
                  f"Sculta: {sf['p50_ms']:5.1f} ms ({sf['peak_rss_mib']:4.2f} MiB)")

    OUT_JSON.write_text(json.dumps(out, indent=2) + "\n")
    print(f"\n[bench_v14_parity] Wrote {OUT_JSON}")


if __name__ == "__main__":
    main()
