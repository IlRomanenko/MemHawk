# `tests/perf/` — overhead-characterization benchmarks for memhawk

A small suite designed to **expose memhawk's strengths and weaknesses with measurement**, not stress it for the sake of stressing. Each benchmark targets one dimension of the design.

## What each benchmark targets

| Benchmark            | Dimension exercised                              | Memhawk path it stresses                                            |
| -------------------- | ------------------------------------------------ | ------------------------------------------------------------------- |
| `bench_hot_loop`     | Single call site, hot loop                       | Per-thread LRU best case → headline overhead lower bound            |
| `bench_cardinality`  | N distinct call sites, configurable              | Global `StacktraceTracker` spinlock as N exceeds LRU                |
| `bench_mixed`        | 16 sites, log-uniform sizes 8B–64KB              | Realistic steady-state — closest to a typical server workload       |
| `bench_threadpool`   | Many threads, disjoint sites                     | `WorkerUpdateData` sweep cost and `m_thTrackersMt` contention       |
| `bench_thread_churn` | Rapid create/destroy threads                     | `RegisterThread` + `~ThreadTrackerFinalizer` recycling path         |
| `bench_recursion`    | Deep recursive function with per-frame allocs    | `CollapseRecursion` (AVX-512 / scalar) cardinality reduction        |

## What this suite is *not*

- Not a substitute for `bench_allocs.cpp` — the headline number from `bench_hot_loop` should match it, that's the cross-check.
- Not a benchmark of the allocator. The host process's `malloc` is just the work primitive; we measure the *delta* between instrumented and uninstrumented runs.
- Not a benchmark of symbolization. The symbolizer is offline; runtime overhead is the only thing tested here.

## How to build

The `CMakeLists.txt` here is **standalone** — it doesn't depend on memhawk itself. Build separately:

```bash
cmake -S perf -B perf/build -DCMAKE_BUILD_TYPE=Release
cmake --build perf/build -j
```

That gives you six executables in `perf/build/`, each runnable directly.

## How to run

Easiest: the driver script runs each benchmark first without instrumentation, then with `LD_PRELOAD=libmemhawk.so`, and prints a comparison table.

```bash
# Assumes libmemhawk.so is in out/dev/ (default dev build); pass a different path if needed.
./perf/run_all.sh

# Or with explicit paths:
./perf/run_all.sh /path/to/libmemhawk.so.2.0.00 ./perf/build
```

Raw results go to `perf/results.csv`. The summary table prints to stdout.

Manual invocation (single benchmark, baseline):

```bash
THREADS=8 ITERS=$((1<<22)) ./perf/build/bench_hot_loop
```

Manual invocation (with memhawk):

```bash
LD_PRELOAD=./out/dev/libmemhawk.so.2.0.00 \
  MEMHAWK_OPTS=logging.log_level=warning \
  THREADS=8 ITERS=$((1<<22)) \
  ./perf/build/bench_hot_loop
```

## Tunables (environment variables)

All benchmarks accept `THREADS` and `ITERS`. Defaults are sized for ~1–10 seconds per run on a modern desktop. Override for longer/shorter runs.

Per-benchmark:

- `bench_cardinality`: `SITES` (default 1024, capped at 1024), `ALLOC_SIZE` (default 64)
- `bench_mixed`: `LIVE_CAP` (default 4096), `MIN_SIZE` / `MAX_SIZE` (default 8 / 65536)
- `bench_threadpool`: defaults to `2 × hardware_concurrency` threads
- `bench_thread_churn`: `ROUNDS` (256), `THREADS_PER` (16), `ALLOCS_PER` (1024)
- `bench_recursion`: `DEPTH` (64)

## Output format

Each benchmark writes one CSV-ish line to stdout, e.g.:

```
bench=hot_loop,threads=8,iters=4194304,allocs=67108864,time_ms=1234,allocs_per_sec=54381903
```

Anything else (warnings, info) goes to stderr. The driver script aggregates stdout lines.

## Suggested first experiments

Once built, the most informative two-hour pass is:

1. **Headline number.** `bench_hot_loop` baseline vs instrumented. Should land around 2.5×; if it's much higher, something regressed.
2. **Realistic number.** `bench_mixed` baseline vs instrumented. This is the number to publish alongside the headline.
3. **Cardinality sweep.** `bench_cardinality` with `SITES=64, 256, 1024`. The overhead ratio at each setting tells you whether the LRU is doing its job (flat overhead) or the global tracker is being hammered (rising overhead).
4. **Thread scaling.** `bench_threadpool` with `THREADS=1, 4, 16, 64`. Sub-linear scaling means the worker iteration is stalling host threads on `m_thTrackersMt`.
5. **Recursion collapse.** `bench_recursion` with `DEPTH=8, 64, 256`. Flat overhead means the collapse is doing its job; growing overhead means something is up.
6. **Thread churn.** `bench_thread_churn` measures registration + finalization cost. High overhead here points at the `m_thTrackersMt` spinlock and the LRU rebuild cost per new thread.

If you graph (3), (4), (5) as line charts, that's the most defensible "where the costs are" story you can publish.

## Caveats

- The benchmarks all use `[[gnu::noinline]]` on allocation-site helpers so the unwinder sees distinct frames. If your compiler aggressively ignores the attribute, the site distinction collapses and `bench_cardinality` becomes equivalent to `bench_hot_loop`. Verify with `objdump -d` if results look wrong.
- `bench_thread_churn` creates many short-lived threads. On systems with low default thread-stack limits (`ulimit -s`), large `THREADS_PER` × `ROUNDS` may exhaust VMA limits.
- Reported `allocs_per_sec` counts both allocations and frees as "allocations" for throughput — it's a rate metric, not a strict alloc count. Compare apples to apples (same benchmark, baseline vs instrumented).
- These benchmarks do not exercise the protobuf writer's serialization cost. To measure that, you'd want a workload long enough to flush several snapshots and compare against `MEMHAWK_OPTS=memhawk.writers.proto_writer.enabled=false`.

## Adding a new benchmark

1. Create `bench_<name>.cpp` using `common.h`.
2. Add `bench_<name>` to the `PERF_BENCHES` list in `CMakeLists.txt`.
3. Add an entry to the `BENCHES` array in `run_all.sh`.
4. Add a row to the table at the top of this README explaining what it measures.

Keep each benchmark focused on **one dimension**. If you find yourself adding multiple knobs that change what's being measured, split into two benchmarks.
