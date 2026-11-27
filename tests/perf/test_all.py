#!/usr/bin/env python3
"""
perf/test_all.py — benchmark driver.

Usage:  python3 test_all.py [build-dir]

To add a profiler: append a Profiler entry to PROFILERS below.

Library path overrides (env vars):
    MEMHAWK_LIB  HEAPTRACK_LIB  JEMALLOC_LIB  TCMALLOC_LIB  BYTEHOUND_LIB
"""

import atexit, csv, math, os, shutil, subprocess, sys, tempfile
from dataclasses import dataclass, field
from pathlib import Path

HERE      = Path(__file__).resolve().parent
REPO      = HERE.parent
BUILD_DIR = Path(sys.argv[1]) if len(sys.argv) > 1 else HERE / "build"
RESULTS   = HERE / "results.csv"

BENCHES = [
    "bench_hot_loop",
    "bench_cardinality",
    "bench_mixed",
    "bench_threadpool",
    "bench_thread_churn",
    "bench_recursion",
]

# ---------------------------------------------------------------------------
# Profiler registry — add new entries here
# ---------------------------------------------------------------------------

@dataclass
class Profiler:
    name: str
    candidates: list[str]                    # first existing path wins
    env: dict[str, str] = field(default_factory=dict)

def _override(var: str) -> str:
    return os.environ.get(var) or ""

_tmpdir = tempfile.mkdtemp(prefix="perf_bench_")
atexit.register(shutil.rmtree, _tmpdir, ignore_errors=True)

PROFILERS: list[Profiler] = [
    Profiler(
        name="memhawk",
        candidates=[
            _override("MEMHAWK_LIB"),
            str(REPO / "out/dev/libmemhawk.so.2.0.00"),
        ],
        env={"MEMHAWK_OPTS": "logging.log_level=3"},
    ),
    Profiler(
        name="heaptrack",
        candidates=[
            _override("HEAPTRACK_LIB"),
            "/usr/lib/heaptrack/libheaptrack_preload.so",
            "/usr/lib64/heaptrack/libheaptrack_preload.so",
            str(REPO / "out/dev/libheaptrack_preload.so"),
        ],
        env={"HEAPTRACK_OUTPUT": "/dev/null"},
    ),
    Profiler(
        name="jemalloc",
        candidates=[
            _override("JEMALLOC_LIB"),
            "/usr/lib/libjemalloc.so.2",
            "/usr/lib64/libjemalloc.so.2",
        ],
        env={"MALLOC_CONF": "prof:true"},
    ),
    Profiler(
        name="tcmalloc",
        candidates=[
            _override("TCMALLOC_LIB"),
            "/usr/lib/libtcmalloc_and_profiler.so.4",
            "/usr/lib64/libtcmalloc_and_profiler.so.4",
            "/usr/lib/libtcmalloc_and_profiler.so",
        ],
        env={"HEAPPROFILE": f"{_tmpdir}/tc"},
    ),
    Profiler(
        name="bytehound",
        candidates=[
            _override("BYTEHOUND_LIB"),
            "/usr/lib/libbytehound.so",
            str(Path.home() / ".local/lib/libbytehound.so"),
            "/opt/bytehound/libbytehound.so",
        ],
        env={"BYTEHOUND_OUTPUT_PATH": "/dev/null"},
    ),
]

# ---------------------------------------------------------------------------
# Core logic
# ---------------------------------------------------------------------------

def find_lib(candidates: list[str]) -> str | None:
    for c in filter(None, candidates):
        if Path(c).is_file():
            return c
    return None

def run_bench(exe: Path, lib: str | None = None, extra_env: dict | None = None) -> dict | None:
    env = os.environ.copy()
    if lib:
        env["LD_PRELOAD"] = lib
    if extra_env:
        env.update(extra_env)
    try:
        r = subprocess.run(str(exe), env=env, capture_output=True, text=True, timeout=300)
        line = r.stdout.splitlines()[0] if r.stdout.strip() else ""
        if not line:
            return None
        return dict(kv.split("=", 1) for kv in line.split(","))
    except Exception:
        return None

def print_table(results: dict) -> None:
    profiler_names: list[str] = []
    for modes in results.values():
        for m in modes:
            if m != "baseline" and m not in profiler_names:
                profiler_names.append(m)

    W = 11
    hdr = f"{'benchmark':<22}  {'baseline_ms':>{W}}"
    for p in profiler_names:
        hdr += f"  {p + '_ms':>{W}}  {'(x)':>5}"
    print(hdr)
    print("─" * len(hdr))

    for bench, modes in results.items():
        bl = modes.get("baseline")
        if not bl:
            continue
        bl_ms = int(bl["time_ms"])
        line = f"{bench:<22}  {bl_ms:{W}}"
        for p in profiler_names:
            pm = modes.get(p)
            if pm:
                pm_ms = int(pm["time_ms"])
                r = pm_ms / bl_ms if bl_ms > 0 else math.nan
                ratio = f"{r:.2f}x" if not math.isnan(r) else "  nan"
                line += f"  {pm_ms:{W}}  {ratio:>5}"
            else:
                line += f"  {'n/a':>{W}}  {'n/a':>5}"
        print(line)

# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main() -> None:
    if not BUILD_DIR.is_dir():
        sys.exit(
            f"error: build dir not found: {BUILD_DIR}\n"
            f"  cmake -S {HERE} -B {BUILD_DIR} -DCMAKE_BUILD_TYPE=Release"
            f" && cmake --build {BUILD_DIR} -j"
        )

    # Detect libraries
    print()
    active: list[tuple[Profiler, str]] = []
    for p in PROFILERS:
        lib = find_lib(p.candidates)
        if lib:
            active.append((p, lib))
            print(f"  found   {p.name:<14} {lib}", file=sys.stderr)
        else:
            print(f"  skip    {p.name:<14} (not found)", file=sys.stderr)

    print(f"\nBenchmarks: {len(BENCHES)}   Modes: baseline + {len(active)} profiler(s)\n")

    results: dict[str, dict[str, dict]] = {}
    csv_rows: list[dict] = []

    for bench_name in BENCHES:
        exe = BUILD_DIR / bench_name
        if not exe.is_file():
            print(f"  skip: {bench_name} (not built)", file=sys.stderr)
            continue

        results[bench_name] = {}
        print(f"  {bench_name:<26}", end="", flush=True)

        row = run_bench(exe)
        if row:
            results[bench_name]["baseline"] = row
            csv_rows.append({"mode": "baseline", **row})
        print(" baseline", end="", flush=True)

        for profiler, lib in active:
            row = run_bench(exe, lib=lib, extra_env=profiler.env)
            if row:
                results[bench_name][profiler.name] = row
                csv_rows.append({"mode": profiler.name, **row})
            else:
                print(f"\n  warn: {bench_name} [{profiler.name}] produced no output", file=sys.stderr)
            print(f" {profiler.name}", end="", flush=True)

        print()

    if csv_rows:
        fieldnames = ["mode"] + [k for k in csv_rows[0] if k != "mode"]
        with open(RESULTS, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=fieldnames)
            w.writeheader()
            w.writerows(csv_rows)
        print(f"\nResults → {RESULTS}\n")

    print()
    print_table(results)


if __name__ == "__main__":
    main()
