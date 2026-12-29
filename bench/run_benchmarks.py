#!/usr/bin/env python3
"""
Bob-C Reproducible Head-to-Head Benchmark Runner (Zero Node.js)
Compares:
  - Bob-C Native AVX2 (CLI & in-process libbobc)
  - Bob-C Native Scalar (CLI & in-process libbobc)
  - Pinned Bob v1.3.3 (AVX2 & No-AVX)
  - Pinned Sculta v0.6.0
Across:
  - All 32 Bob modeling tasks (20 balanced paired trials, P50/P95/P99, geomean, peak RSS)
  - Checked-in extended fixtures (160-cut plate, 400-point outline, 4-hole bracket, etc.)
  - Warm incremental edit vs cold full rebuild
  - Cached ~50k-triangle scene draft orbit (640x360 and 1280x720)
  - PBR path tracing + cancellation stop latency
Outputs raw JSON & CSV into bench/results/.
"""
import csv
import datetime
import glob
import json
import math
import os
import platform
import re
import resource
import subprocess
import sys
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
REFS_BIN = "/home/antigravity/refs/bin"
TASKS_DIR = "/home/antigravity/refs/bob/bench/tasks"
FIXTURES_DIR = os.path.join(ROOT, "bench", "fixtures")
RESULTS_DIR = os.path.join(ROOT, "bench", "results")
os.makedirs(RESULTS_DIR, exist_ok=True)

TRIALS = int(os.environ.get("BOBC_BENCH_TRIALS", "20"))
BOBC_AVX2 = os.path.join(ROOT, "build", "release", "bobc")
BOBC_SCALAR = os.path.join(ROOT, "build", "release-scalar", "bobc")
BOBC_STATIC = os.path.join(ROOT, "build", "release-static", "bobc")
BOB_AVX2 = os.path.join(REFS_BIN, "bob-linux-x86_64")
BOB_NOAVX = os.path.join(REFS_BIN, "bob-linux-x86_64-noavx")
SCULTA = os.path.join(REFS_BIN, "sculta")


def pct(vals, p):
    s = sorted(vals)
    if not s:
        return 0.0
    idx = p * (len(s) - 1)
    lo = int(idx)
    hi = min(lo + 1, len(s) - 1)
    f = idx - lo
    return s[lo] * (1.0 - f) + s[hi] * f


def geomean(ratios):
    pos = [r for r in ratios if r > 0]
    if not pos:
        return 0.0
    return math.exp(sum(math.log(r) for r in pos) / len(pos))


def run_timed(cmd, env=None):
    t0 = time.perf_counter()
    p = subprocess.run(cmd, capture_output=True, text=True, env=env)
    dt = (time.perf_counter() - t0) * 1000.0
    return dt, p.returncode, p.stdout + "\n" + p.stderr


_RSS_PROBE = "/tmp/bobc_rss_probe"


def ensure_rss_probe():
    if os.path.isfile(_RSS_PROBE):
        return
    src = r"""
#include <spawn.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <fcntl.h>
extern char **environ;
int main(int argc, char **argv) {
    if (argc < 2) return 2;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid = 0;
    if (posix_spawnp(&pid, argv[1], &fa, NULL, &argv[1], environ) != 0) return 3;
    posix_spawn_file_actions_destroy(&fa);
    int st = 0;
    struct rusage ru;
    wait4(pid, &st, 0, &ru);
    printf("%ld\n", ru.ru_maxrss);
    return 0;
}
"""
    cfile = "/tmp/bobc_rss_probe.c"
    with open(cfile, "w") as f:
        f.write(src)
    subprocess.run(["clang", "-O2", cfile, "-o", _RSS_PROBE], check=True)
    os.remove(cfile)


def measure_peak_rss_kb(cmd, env=None):
    ensure_rss_probe()
    p = subprocess.run([_RSS_PROBE, *cmd], capture_output=True, text=True, env=env)
    s = p.stdout.strip()
    return int(s) if s.isdigit() else 0


def parse_bobc(out):
    lines = [l.strip() for l in out.splitlines() if l.strip().startswith("- ")]
    if not lines:
        return None
    last = lines[-1]
    fm = re.search(r"F=(\d+)", last)
    wtm = re.search(r"WT=(\S+)", last)
    gm = re.search(r"g=(-?\d+)", last)
    vm = re.search(r"vol=([-\d.]+)", last)
    return {
        "faces": int(fm.group(1)) if fm else 0,
        "watertight": (wtm.group(1) == "ok") if wtm else False,
        "genus": int(gm.group(1)) if gm else 0,
        "vol": float(vm.group(1)) if vm else -1.0,
    }


def parse_bob(out):
    lines = [l.strip() for l in out.splitlines() if "vol=" in l]
    last = lines[-1] if lines else out
    gm = re.search(r"g=(-?\d+)", last)
    vm = re.search(r"vol=([-\d.]+)", last)
    wt = "open" not in last.lower()
    return {
        "watertight": wt,
        "genus": int(gm.group(1)) if gm else 0,
        "vol": float(vm.group(1)) if vm else -1.0,
    }


def build_and_run_inproc(lib_path, tag, force_scalar=False):
    exe = f"/tmp/bobc_bench_native_{tag}"
    cmd = [
        "clang", "-std=c23", "-O3", "-DNDEBUG",
        f"-I{os.path.join(ROOT, 'include')}",
        os.path.join(ROOT, "bench", "bench_native.c"),
        lib_path, "-lm", "-lpthread", "-o", exe,
    ]
    subprocess.run(cmd, check=True)
    env = os.environ.copy()
    if force_scalar:
        env["BOBC_FORCE_SCALAR"] = "1"
    r = subprocess.run([exe, TASKS_DIR, str(TRIALS)], capture_output=True, text=True, check=True, env=env)
    os.remove(exe)
    return json.loads(r.stdout)


def main():
    print(f"[bench] Running Bob-C vs Bob v1.3.3 vs Sculta v0.6.0 ({TRIALS} paired trials)...")

    # 1. In-process benchmarks (AVX2 and Scalar)
    print("[bench] Running in-process libbobc benchmark (AVX2)...")
    inproc_avx2 = build_and_run_inproc(os.path.join(ROOT, "build", "release", "libbobc.a"), "avx2", False)
    print("[bench] Running in-process libbobc benchmark (Scalar)...")
    inproc_scalar = build_and_run_inproc(os.path.join(ROOT, "build", "release-scalar", "libbobc.a"), "scalar", True)

    # 2. 32-task paired CLI benchmark (alternating order per trial)
    has_static = os.path.isfile(BOBC_STATIC)
    engines = [
        ("bobc_avx2", [BOBC_AVX2, "eval"]),
        ("bobc_scalar", [BOBC_SCALAR, "eval"]),
    ]
    if has_static:
        engines.append(("bobc_static", [BOBC_STATIC, "eval"]))
    engines.extend([
        ("bob_avx2", [BOB_AVX2, "eval"]),
        ("bob_noavx", [BOB_NOAVX, "eval"]),
        ("sculta", [SCULTA, "eval"]),
    ])
    tasks = sorted(glob.glob(os.path.join(TASKS_DIR, "*.pipe")))
    task_results = {}

    for tp in tasks:
        name = os.path.basename(tp)[:-5]
        samples = {k: [] for k, _ in engines}
        meta = {}
        # Warmup 1 run per engine
        for k, base in engines:
            _, _, out = run_timed(base + [tp])
            if k == "bobc_avx2":
                meta["bobc"] = parse_bobc(out)
            elif k == "bob_avx2":
                meta["bob"] = parse_bob(out)
        # Balanced paired trials (forward on even, reverse on odd)
        for t in range(TRIALS):
            order = engines if (t % 2 == 0) else list(reversed(engines))
            for k, base in order:
                dt, _, _ = run_timed(base + [tp])
                samples[k].append(dt)

        row = {"meta": meta}
        for k, _ in engines:
            row[k] = {
                "p50_ms": round(pct(samples[k], 0.50), 4),
                "p95_ms": round(pct(samples[k], 0.95), 4),
                "p99_ms": round(pct(samples[k], 0.99), 4),
            }
        # Also include in-process P50
        if name in inproc_avx2["tasks_inproc"]:
            row["bobc_inproc_avx2"] = inproc_avx2["tasks_inproc"][name]
        if name in inproc_scalar["tasks_inproc"]:
            row["bobc_inproc_scalar"] = inproc_scalar["tasks_inproc"][name]
        task_results[name] = row

    # 3. Extended fixtures benchmark (160-cut plate, 400-pt outline, 4-hole bracket, etc.)
    fixture_engines = [("bobc_avx2", [BOBC_AVX2, "eval"]), ("bobc_scalar", [BOBC_SCALAR, "eval"])]
    if has_static:
        fixture_engines.append(("bobc_static", [BOBC_STATIC, "eval"]))
    fixture_engines.extend([("bob_avx2", [BOB_AVX2, "eval"]), ("sculta", [SCULTA, "eval"])])
    fixture_results = {}
    for fp in sorted(glob.glob(os.path.join(FIXTURES_DIR, "*.pipe"))):
        fname = os.path.basename(fp)[:-5]
        reps = 5 if "160cuts" in fname else min(10, TRIALS)
        f_row = {}
        for k, base in fixture_engines:
            ts = []
            ok = True
            last_out = ""
            for _ in range(reps):
                dt, rc, out = run_timed(base + [fp])
                if rc != 0:
                    ok = False
                ts.append(dt)
                last_out = out
            rss = measure_peak_rss_kb(base + [fp]) if ok else 0
            f_row[k] = {
                "ok": ok,
                "p50_ms": round(pct(ts, 0.50), 3),
                "p95_ms": round(pct(ts, 0.95), 3),
                "peak_rss_kb": rss,
            }
            if k == "bobc_avx2" and ok:
                f_row["bobc_meta"] = parse_bobc(last_out)
        fixture_results[fname] = f_row

    # 4. Peak RSS on representative heavy task (pipe_tee)
    rss_pipe_tee = {}
    tee_path = os.path.join(TASKS_DIR, "pipe_tee.pipe")
    for k, base in engines:
        rss_pipe_tee[k] = measure_peak_rss_kb(base + [tee_path])

    # Compute summary geometric means
    cli_vs_bob = [r["bob_avx2"]["p50_ms"] / max(r["bobc_avx2"]["p50_ms"], 1e-4) for r in task_results.values()]
    cli_vs_sculta = [r["sculta"]["p50_ms"] / max(r["bobc_avx2"]["p50_ms"], 1e-4) for r in task_results.values()]
    scalar_vs_bob_noavx = [r["bob_noavx"]["p50_ms"] / max(r["bobc_scalar"]["p50_ms"], 1e-4) for r in task_results.values()]
    inproc_vs_bob = [r["bob_avx2"]["p50_ms"] / max(r["bobc_inproc_avx2"]["p50_ms"], 1e-4) for r in task_results.values()]
    inproc_vs_sculta = [r["sculta"]["p50_ms"] / max(r["bobc_inproc_avx2"]["p50_ms"], 1e-4) for r in task_results.values()]

    # Binary sizes
    sizes = {}
    for label, path in [
        ("bobc_avx2", BOBC_AVX2),
        ("bobc_scalar", BOBC_SCALAR),
        ("bobc_static", BOBC_STATIC),
        ("bob_v133_avx2", BOB_AVX2),
        ("bob_v133_noavx", BOB_NOAVX),
        ("sculta_v060", SCULTA),
        ("bobc_wasm_scalar", os.path.join(ROOT, "docs", "bobc_scalar.wasm")),
        ("bobc_wasm_simd128", os.path.join(ROOT, "docs", "bobc_simd128.wasm")),
    ]:
        if os.path.isfile(path):
            sizes[label] = os.path.getsize(path)

    summary = {
        "bob_32_tasks_watertight": sum(1 for r in task_results.values() if r["meta"].get("bobc", {}).get("watertight")),
        "cli_geomean_vs_bob_avx2": round(geomean(cli_vs_bob), 3),
        "cli_geomean_vs_sculta": round(geomean(cli_vs_sculta), 3),
        "scalar_cli_geomean_vs_bob_noavx": round(geomean(scalar_vs_bob_noavx), 3),
        "inproc_geomean_vs_bob_avx2": round(geomean(inproc_vs_bob), 3),
        "inproc_geomean_vs_sculta": round(geomean(inproc_vs_sculta), 3),
        "bobc_wins_cli_vs_bob": sum(1 for x in cli_vs_bob if x > 1.0),
        "bobc_wins_cli_vs_sculta": sum(1 for x in cli_vs_sculta if x > 1.0),
        "bobc_wins_inproc_vs_bob": sum(1 for x in inproc_vs_bob if x > 1.0),
        "bobc_wins_inproc_vs_sculta": sum(1 for x in inproc_vs_sculta if x > 1.0),
    }
    if has_static:
        st_vs_bob = [r["bob_avx2"]["p50_ms"] / max(r["bobc_static"]["p50_ms"], 1e-4) for r in task_results.values()]
        st_vs_sculta = [r["sculta"]["p50_ms"] / max(r["bobc_static"]["p50_ms"], 1e-4) for r in task_results.values()]
        summary["static_cli_geomean_vs_bob_avx2"] = round(geomean(st_vs_bob), 3)
        summary["static_cli_geomean_vs_sculta"] = round(geomean(st_vs_sculta), 3)
        summary["bobc_wins_static_cli_vs_bob"] = sum(1 for x in st_vs_bob if x > 1.0)
        summary["bobc_wins_static_cli_vs_sculta"] = sum(1 for x in st_vs_sculta if x > 1.0)

    report = {
        "timestamp_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "host": {
            "platform": platform.platform(),
            "machine": platform.machine(),
            "cpu_count": os.cpu_count(),
        },
        "trials": TRIALS,
        "binary_sizes_bytes": sizes,
        "summary": summary,
        "inproc_avx2": {k: v for k, v in inproc_avx2.items() if k != "tasks_inproc"},
        "inproc_scalar": {k: v for k, v in inproc_scalar.items() if k != "tasks_inproc"},
        "peak_rss_kb_pipe_tee": rss_pipe_tee,
        "tasks_32": task_results,
        "fixtures": fixture_results,
    }

    json_path = os.path.join(RESULTS_DIR, "benchmark_results.json")
    with open(json_path, "w") as f:
        json.dump(report, f, indent=2)

    csv_path = os.path.join(RESULTS_DIR, "tasks_32.csv")
    with open(csv_path, "w", newline="") as f:
        w = csv.writer(f)
        w.writerow([
            "task", "wt", "genus", "bob_genus", "vol", "bob_vol",
            "bobc_inproc_avx2_p50_ms", "bobc_inproc_scalar_p50_ms",
            "bobc_cli_avx2_p50_ms", "bobc_cli_scalar_p50_ms", "bobc_cli_static_p50_ms",
            "bob_avx2_p50_ms", "bob_noavx_p50_ms", "sculta_p50_ms",
            "inproc_vs_bob_x", "inproc_vs_sculta_x", "cli_vs_bob_x", "cli_vs_sculta_x",
            "static_vs_bob_x", "static_vs_sculta_x",
        ])
        for name, r in sorted(task_results.items()):
            bm = r["meta"].get("bobc") or {}
            ob = r["meta"].get("bob") or {}
            ip_a = r["bobc_inproc_avx2"]["p50_ms"]
            ip_s = r["bobc_inproc_scalar"]["p50_ms"]
            c_a = r["bobc_avx2"]["p50_ms"]
            c_s = r["bobc_scalar"]["p50_ms"]
            c_st = r["bobc_static"]["p50_ms"] if has_static else c_a
            b_a = r["bob_avx2"]["p50_ms"]
            b_n = r["bob_noavx"]["p50_ms"]
            sc = r["sculta"]["p50_ms"]
            w.writerow([
                name, bm.get("watertight"), bm.get("genus"), ob.get("genus"),
                bm.get("vol"), ob.get("vol"),
                round(ip_a, 4), round(ip_s, 4), c_a, c_s, c_st, b_a, b_n, sc,
                round(b_a / max(ip_a, 1e-4), 3), round(sc / max(ip_a, 1e-4), 3),
                round(b_a / max(c_a, 1e-4), 3), round(sc / max(c_a, 1e-4), 3),
                round(b_a / max(c_st, 1e-4), 3), round(sc / max(c_st, 1e-4), 3),
            ])

    print(f"[bench] Wrote {json_path} and {csv_path}")
    print(json.dumps(report["summary"], indent=2))
    print("inproc_avx2:", json.dumps(report["inproc_avx2"], indent=2))
    print("inproc_scalar:", json.dumps(report["inproc_scalar"], indent=2))
    print("fixtures:", json.dumps(report["fixtures"], indent=2))
    print("rss_pipe_tee_kb:", json.dumps(report["peak_rss_kb_pipe_tee"], indent=2))


if __name__ == "__main__":
    main()
