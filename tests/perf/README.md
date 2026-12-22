# Profiler overhead benchmarks

Use the same optimized workloads to measure application time and time from launch through native capture finalization. MemHawk writes protobuf captures in both modes. Analysis, symbolization, ClickHouse, and Grafana run outside this suite. The allocation counts in the results describe work completed by the benchmark. Profile accounting has its own checks in `tests/integration`.

## Build and verify

```sh
cmake --preset ReleaseWithTests
cmake --build out/build/ReleaseWithTests --target \
  memhawk bench_hot_loop bench_cardinality bench_mixed bench_threadpool bench_thread_churn bench_recursion
ctest --test-dir out/build/ReleaseWithTests -L '^perf$' --output-on-failure
```

The runner needs Linux and Python 3.11 or newer. The runner and report generator use the Python standard library. The benchmark also builds standalone with `cmake -S tests/perf -B out/perf-build -DCMAKE_BUILD_TYPE=Release`. Pass that build directory as the first argument to `run_all.sh`.

## Run a campaign

From the repository root, select the modes you want to require. The comparison campaign runs 4,915,200 allocation/free pairs per mixed case, with single-worker controls of 4,000,000 hot-loop pairs and 3,000,000 pairs across 1,024 sites. The clean glibc baseline is always enabled. [Published campaign settings](results.md#regenerate-from-saved-runs)

```sh
MEMHAWK_LIB="$PWD/out/build/ReleaseWithTests/source/memhawk/libmemhawk.so" \
BYTEHOUND_LIB=/path/to/libbytehound.so \
tests/perf/run_all.sh --manifest tests/perf/sampling-comparison.json \
  --output out/perf/comparison --runs 20 --warmups 3 --seed 20261128 \
  --sampling-interval-bytes 524288 \
  --mode memhawk-exact --mode memhawk-sampled --mode memhawk-exact-tcmalloc --mode memhawk-sampled-tcmalloc \
  --mode heaptrack --mode bytehound \
  --mode tcmalloc --mode tcmalloc-off --mode jemalloc-sampled --mode jemalloc-off
```

- Use a fresh output directory. It contains the resolved manifest, one JSON record per run, stdout and stderr logs, and a Markdown summary.
- By default, the runner removes regular native capture files after each run, including warmups and partial captures from failed runs. Run records retain capture sizes and file counts for successful runs. Pass `--save-captures` to keep the files for inspection or profile verification.
- Without `--mode`, the runner lists unavailable modes and runs the available ones. A mode selected explicitly fails setup if its dependency is missing. Use `JEMALLOC_LIB`, `TCMALLOC_LIB`, `BYTEHOUND_LIB`, or `HEAPTRACK_LIB` to select a library. Set `HEAPTRACK` to select a matching Heaptrack CLI.
- Set `--sampling-interval-bytes` to choose the average sampling interval (default 524288). Use a power of two when comparing with jemalloc. Native jemalloc runs use cumulative raw samples and a stack limit of 32. MemHawk writes weighted estimates using the existing protobuf fields. `jemalloc-sampled` needs jemalloc 5.4.0 or newer: older versions do not know `prof_bt_max` and abort, because the runner sets `abort_conf:true`.
- The two `-tcmalloc` MemHawk modes preload MemHawk first, tcmalloc second, and leave `HEAPPROFILE` unset, so its heap profiler stays off. An untimed loader probe verifies the four allocator bindings and saves its log under `preflight/`. Each workload also checks the first malloc provider. Use `--manifest tests/perf/sampling-comparison.json` for the bounded four-thread sweep and two single-thread workload controls.
- Use `--manifest` to adjust the workloads or replay the cases from a versioned saved manifest. Each case gives a benchmark name and integer environment settings. Set `--runs N` to choose the number of measured runs per case and mode. The default is 20, with three additional warmups controlled by `--warmups`. The original `--repeats N` spelling is an alias. Use `--warmups 0 --runs 1` with a short manifest for a smoke run.
- Run with the CPU affinity you intend to measure. The published host used the `performance` governor and energy-performance preference. Check the manifest for recorded settings. Reserve capture space before running the event profilers.

The mode names distinguish sampled jemalloc from legacy gperftools TCMalloc using `HEAPPROFILE`. The allocator-only controls help separate allocator performance from the added profiling work. Native capture format and profiling capabilities accompany the reported results.

## High-core scaling campaign

The high-core sweep uses 1, 2, 4, 8, 16, 32, 64, and 128 workers. Every case performs 8,388,608 allocation/free pairs with 4,096 live slots across the workers. The runner skips cases whose `min_physical_cores` exceeds the cores in its Linux CPU affinity, counting SMT siblings once. The campaign starts at eight available physical cores, and an eight-core machine runs through eight workers. Run it without a CPU-affinity restriction when the machine has more cores available. Record the socket, NUMA configuration, and affinity when publishing results. [Campaign manifest](high-core-scaling.json)

```sh
MEMHAWK_LIB="$PWD/out/build/ReleaseWithTests/source/memhawk/libmemhawk.so" \
tests/perf/run_all.sh --manifest tests/perf/high-core-scaling.json \
  --output out/perf/high-core --runs 20 --warmups 3 --seed 20261128 \
  --timeout 60 --stop-after-timeout
```

The 60-second timeout applies to each workload and profiler invocation, including capture finalization. A timeout kills the process group. With `--stop-after-timeout`, the affected profiler skips its remaining repeats at that worker count and can run at the next worker count. The campaign writes its summary and returns a failure status for timed-out runs. The summary shows timed-out, skipped, and failed runs, including warmups. When all cases are skipped for insufficient cores or unavailable topology, the command reports the reasons and exits successfully before checking profiler dependencies.

Report fixed-work speedup along with absolute workload and capture times against the same-worker glibc baseline. Include run completion counts, peak RSS, capture file counts, and total capture sizes. Exact aggregation, sampling, and event recording capture different levels of detail. The repeating schedule can fill different fractions of the live slots as the worker count changes. Each worker frees its own allocations. Cross-thread frees and contention patterns in real applications need separate measurements.

## Workloads and output

| Workload | Tunables |
| --- | --- |
| `hot_loop` | Repeated allocation/free pairs. `ALLOC_SIZE` selects the request size. |
| `cardinality` | Cycles through distinct call sites. Use `SITES` between 1 and 1,024 and set `ALLOC_SIZE`. |
| `mixed` | Replays a seeded allocation schedule with a bounded live set. Set `MIN_SIZE`, `MAX_SIZE`, and `LIVE_CAP`. For fixed-work scaling, set `SHARED_SCHEDULE=1` and use a multiple of 4,096 iterations per worker. |
| `threadpool` | Sustained work with separate allocation sites for workers and a fixed-size ring. |
| `thread_churn` | Creates workers in rounds. Set `ROUNDS`, `THREADS_PER`, and `ALLOCS_PER`. |
| `recursion` | Varies `DEPTH` while `ITERS` holds the number of allocations constant. |

Except for `thread_churn`, set `THREADS` and `ITERS` for the worker count and per-worker operation count. `BENCH_SEED` selects the mixed schedule. Programs report one `PERF_RESULT` line with workload nanoseconds, completed work, the allocation provider, and the application's peak RSS before teardown.

The mixed workload generates its schedule before timing starts with `std::mt19937_64` and standard integer distributions. Separate engines keep the size and call-site sequence steady when `LIVE_CAP` changes. Reuse the same executable and seed to replay a schedule. The published campaign used this schedule for every mode. [Mixed workload implementation](bench_mixed.cpp)

A campaign reports the median workload time and capture time, workload throughput, the number and total size of native capture files per run, and paired ratios for both timing fields. The timing variability table shows the mean (ms), sample variance (ms²), and sample standard deviation (ms) for both timing fields. It uses successful measured runs only. Variance and standard deviation require at least two samples. Each comparison pair shares a randomized block. Paired ratios and bootstrap intervals use complete pairs and show the pair count. [Performance-governor results and capture verification](results.md#performance-governor-campaign)

The manifest records the CPU governors and energy-performance preferences exposed by Linux at campaign start. Compare them along with CPU affinity before attributing a change in raw time to the profiler.

Generate a complete Markdown report with the timing, scaling, and capture-size tables:

```sh
python3 -B tests/perf/print_data.py out/perf/comparison > out/perf/comparison/report.md
```

Pass `--capture-output CASE` to print just the Markdown capture table for a case such as `mixed-4`.

The default mixed cases hold total allocations, requested bytes, and aggregate live-set capacity fixed as the worker count increases from one to four. Set `scale_group` to group fixed-work cases in a manifest. The report compares each profiler with its own one-worker time and flags cases with unequal work. Install the [plotting dependency](requirements.txt) in your Python environment to generate SVG charts from a completed campaign with Matplotlib.

```sh
python3 -m pip install -r tests/perf/requirements.txt
python3 -B tests/perf/plot_scaling.py out/perf/comparison out/perf/comparison/scaling.svg
python3 -B tests/perf/plot_scaling.py out/perf/comparison out/perf/comparison/relative-to-glibc.svg --normalize glibc
```

The glibc chart divides median workload times by the glibc median at the same worker count in the same campaign. Gaps mark worker counts where a mode or its baseline had too few successful runs. Use `--overlay CAMPAIGN MODE [MODE ...]` to add modes from another campaign with matching workloads. Each added mode uses its own campaign’s glibc baseline.

## Extend the suite

Add a C++ workload to the CMake target list and a case to `campaign.json`. Use `common.h` to emit the shared result format. Add a profiler or configuration to the registry in `test_all.py`. Specify its launcher, environment, capture pattern, and comparison references. The scheduler, validation, and report consume the registry.
