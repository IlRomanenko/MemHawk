# `manual/` — hand-run programs, not tests

Nothing in this directory is registered in CTest and nothing here asserts: the two programs exist to be run by hand, under the profiler or an allocator, and looked at.

- `test_binary` — a demo workload with MemHawk linked in: a million list nodes, a million short allocations through a two-deep call chain, 42 threads. It prints a checksum that nothing compares; the profile it writes is the point.
- `bench_allocs [workers]` — one hand-run benchmark: every worker fills and drains a list of four million nodes. Prints one time in milliseconds, from a single run, with no warm-up.
- `run_benchmarks.sh` — runs `bench_allocs` under plain glibc, MemHawk, jemalloc, tcmalloc and heaptrack. It does not check that a preload took effect, so a missing library prints a glibc timing under the wrong heading.
- `benchmark_res.txt` — the output of that script on one machine, kept as a note.

The built programs are copied to `out/dev/` next to `libmemhawk.so`.

The measured benchmarks are in [`../perf/`](../perf/README.md), and the tests are in [`../integration/`](../integration/README.md).
