# `contract/` — the allocator-agnostic suite

The tests in this directory check what any correct allocator must honour: the C allocation contract, the C++ `new`/`delete` forms, the libc functions that allocate internally, blocks handed between threads, fork, exec and spawn.
They know nothing about MemHawk.
Their binaries contain no reference to the profiler's header layout or run modes — no `CheckMode`, no header mirror, no profiler type — and they pass with plain glibc, with jemalloc and with heaptrack preloaded in place of the profiler.

One workload body per test lives in `workloads/`, shared with `memhawk/` (see the top-level README).
The bodies include only `itest_support.h` and assert only allocator-neutral facts.
The profiler-specific suite compiles the same bodies against its own layer and adds its own checks on top.

## Running

```sh
ctest --test-dir out/build/ReleaseWithTests -R "^contract_" --output-on-failure
```

43 entries: twelve workloads under all three allocators, `pvalloc_zero` without jemalloc, `dl_iter_phdr` without heaptrack, and the three selfcheck cases under plain glibc only.
This suite is not growing; the counts in these three READMEs are of 2026-11-26, while the profiler-specific suite beside it gains tests under a second writer.
Every registration carries `TIMEOUT 30` and the label `contract`, plus the allocator label `jemalloc` or `heaptrack` where one applies.

One allocator:

```sh
ctest --test-dir out/build/ReleaseWithTests -L heaptrack
```

One workload's every registration:

```sh
ctest --test-dir out/build/ReleaseWithTests -R "^contract_alloc_contract"
```

One test:

```sh
ctest --test-dir out/build/ReleaseWithTests -R "^contract_alloc_contract_jemalloc$" --output-on-failure
```

## The three allocators

The two optional libraries are looked up at configure time and never installed; when one is missing, its registrations are not created.
Both libraries are looked up in the same directories, in the same order: `/usr/lib`, `/usr/lib64`, `/usr/local/lib`, `/usr/local/lib64` and — when `CMAKE_LIBRARY_ARCHITECTURE` names a multiarch directory, as on Debian and Ubuntu — `/usr/lib/<architecture>` and `/usr/local/lib/<architecture>`; `libjemalloc.so.2` directly in them, `libheaptrack_preload.so` in a `heaptrack` subdirectory of each, and nowhere else.
The configure output ends the lookup with two status lines, `-- integration tests: jemalloc found at <path>` and `-- integration tests: heaptrack found at <path>`, or the same line saying the library was not found and that its registrations are not created.
`find_file` caches a miss too: a library installed after the first configure is found only once its cache entry has been cleared (`ITEST_JEMALLOC` or `ITEST_HEAPTRACK` in `CMakeCache.txt`).

- **plain glibc** — no preload. This is the reference allocator the contract is written against, and the only allocator the selfcheck cases run under (see below).
- **jemalloc 5.4.0** — preloaded. It exports every function the workloads call except `reallocarray`.
- **heaptrack 1.5.0, its preload library alone** — preloaded, no collector, no `heaptrack` front end. It intercepts seven functions (`malloc`, `calloc`, `realloc`, `free`, `posix_memalign`, `aligned_alloc`, `valloc`) and none of the C++ operators, and passes every allocation through to glibc.

### What a registration does not see

A call to a function the preloaded allocator does not export resolves to glibc's own function, so that call bypasses the allocator — the allocation still happens, but through glibc, and the preloaded library never sees it.
That is not by itself a reason to skip a workload: heaptrack passes every allocation through to glibc, so glibc's own version of the missed function still works on its blocks, and the rest of the workload goes through the preloaded allocator.
Such a workload stays registered, and this table says which calls bypass what.

| Call | plain glibc | jemalloc | heaptrack |
| --- | --- | --- | --- |
| `malloc`, `calloc`, `realloc`, `free` | glibc | jemalloc | heaptrack |
| `posix_memalign`, `aligned_alloc`, `valloc` | glibc | jemalloc | heaptrack |
| the twenty C++ `new`/`delete` operators | glibc | jemalloc | glibc |
| `pvalloc`, `memalign`, `malloc_usable_size`, `free_sized`, `free_aligned_sized` | glibc | jemalloc | glibc |
| `reallocarray` | glibc | glibc (its `realloc` call reaches the interposed `realloc`) | glibc (same) |

Three workloads make calls that bypass their allocator, and the comment above each registration names them:

- `alloc_contract` under heaptrack: `free_sized`, `free_aligned_sized`, `memalign`, `pvalloc`, `reallocarray` and `malloc_usable_size` are glibc's; under jemalloc, `reallocarray`.
- `alloc_sizes` under heaptrack: `pvalloc` and `malloc_usable_size` are glibc's.
- `libc_allocators` under jemalloc and heaptrack: `reallocarray` is glibc's, and its internal `realloc` call reaches the preloaded allocator.

The measured versions behind this table: jemalloc 5.4.0 and heaptrack 1.5.0 on glibc 2.44.
Whether CI's glibc version routes `reallocarray` to the interposed `realloc` the same way is one of the two facts only a CI run can settle: the call is exercised by `alloc_contract` and `libc_allocators` under jemalloc, and if it stops reaching the interposed `realloc` there, those registrations fail — which is the finding, not something to relax.

A heaptrack registration asserts one thing only: that the workload passes.
heaptrack's output is not parsed and nothing depends on its tools.

### The two skips

A test that fails under another allocator is reported, never patched away: either the test depended on something specific to glibc or MemHawk and is corrected, or the other allocator behaves differently and that is recorded at its registration.
The suite has two skips, each with its measurement in the comment above the registration:

- **`dl_iter_phdr` — not registered under heaptrack.**
  heaptrack 1.5.0 unwinds the stack on every allocation.
  With two threads allocating while a third calls `dl_iterate_phdr` and allocates inside the callback, one thread holds the loader lock and waits for libunwind's registry lock, which another thread holds while it waits for the loader lock.
  No thread moves: the workload deadlocks.
  An allocation inside the callback is legal — libunwind itself does it — so this is a defect in heaptrack, not in the test.
- **`pvalloc_zero` — not registered under jemalloc.**
  jemalloc 5.4.0 serves `pvalloc(0)` from an 8-byte size class once its small bins are in use, at offset 64 in a page.
  glibc, heaptrack and tcmalloc page-align it, and the contract of `pvalloc` — not MemHawk's — says a zero request still gets one page.
  The workload puts jemalloc's small bins into that state on purpose (64 small blocks kept live) and asserts page alignment, so it fails there by design.

## The heaptrack wrapper

heaptrack's preload library alone ignores `HEAPTRACK_OUTPUT`: without its collector it writes one uncompressed text dump per process, `heaptrack.<pid>`, into the working directory at exit — about 290 MB for `rapid_threads`, less than 30 KB for the rest.
`run_under_heaptrack.sh` gives every heaptrack run a directory of its own under the build tree, runs the binary from there, and removes the directory afterwards: after the run, and also when a `TERM`, `INT` or `HUP` signal reaches the wrapper while the run is going (the wrapper then ends the run and leaves with the status that signal gives).
A `KILL` leaves the directory behind, and that is what ctest sends at a test's timeout (measured with strace on this machine: `SIGSTOP`, then `SIGKILL`, to the test's processes), so a timed-out heaptrack run leaves its directory under `output/heaptrack/` until someone removes it.
Nothing is ever written into the repository or the rest of the build tree; a dump survives only in that one case.

```sh
sh tests/integration/contract/run_under_heaptrack.sh <absolute directory> <command...>
```

The directory must be an absolute path: the script changes out of it before removing it, so a relative one would survive.
The registrations pass it one under `tests/integration/output/heaptrack/`, one per test.

## The hardening environment

Every registration sets `MALLOC_PERTURB_=165` and nothing else.
`MALLOC_CHECK_` was dropped on 2026-11-26: on glibc 2.44 it loads nothing unless `libc_malloc_debug.so.0` is preloaded by hand; with that library active it makes the plain-glibc contract run fail (`aligned_alloc(0, 32)` returns null without `EINVAL`); and stacked after the profiler it never sees a raw block.
`MALLOC_PERTURB_` hardens glibc's allocator: it has no effect on jemalloc's own blocks, and the cases that judge the fill and the free-time checks run under plain glibc — the three selfcheck cases below.

## The ledger (`itest_support.h`)

Every workload tracks its live blocks in the ledger: a fixed static table of up to 4096 entries, no heap use of its own, guarded by a spin lock.
The ledger fills each block with a byte pattern derived from its address and re-reads the pattern on demand, so a wrong copy from a neighbour or a write through a stale pointer is seen.

- `Track(ptr, size, alignment = kMallocAlignment)` — checks the block does not overlap a live one, fills it with its pattern, registers it.
- `TrackZeroed(...)` — asserts every byte is zero first, then registers as `Track`. What `calloc` hands back is tracked this way.
- `TrackPreserve(...)` — the block already holds its pattern, written before the ledger could be used; the workload filled it itself with `detail::SeedOf` and `detail::FillPattern`. It is registered and verified from now on, never rewritten. The size is a lower bound: the allocator may hand out a preserved block larger than the request.
  The workloads here never call it; the pre-init workload of the profiler suite does.
- `Check`, `CheckAll` — re-read every live block against its pattern.
- `Forget(ptr)` — checks, then unregisters: call right before `free`.
- `Size`, `Count`, `Tracks` — the bookkeeping a workload needs to phrase its own assertions.
- `Reallocated(oldPtr, newPtr, newSize)` — call after `realloc` returned: checks that the bytes up to the smaller of the old and the new size still hold the old pattern, then registers the new pointer with the allocator's own alignment and the old entry's note.

Every entry also carries an opaque `size_t` note, asked from the note hook at registration and carried across `Reallocated` — unless the old block was preserved, in which case the new registration is a fresh tracked block.
The neutral ledger never reads the note; the profiler layer does (see `memhawk/README.md`).

### The alignment rule

`Blocks().Track(ptr, size)` registers a block with the alignment `malloc` itself promises: `alignof(std::max_align_t)` for a block larger than a pointer, `alignof(void*)` for one of up to eight bytes — jemalloc and tcmalloc align a block of up to eight bytes to eight, and the default is a tag (`kMallocAlignment`, value 0) for that promise, not a fixed value.
`Blocks().Track(ptr, size, a)` registers the alignment the call asked for, and the ledger requires every registered block to be aligned to exactly what was registered.
The ledger checks nothing else about alignment: the profiler layer adds its own rule on top, and that rule lives in `memhawk/`.

### The two extension hooks

The neutral header calls two hooks and defines them as no-ops unless the suite defined them before including it, so a suite can teach the ledger what it alone knows:

- the note hook, `ITEST_LEDGER_NOTE(alignment, preserved)`, asked at registration for the entry's note — in the neutral build the note is always 0;
- the per-block hook, `ITEST_BLOCK_EXTRA_CHECK(ptr, size, alignment, note, preserved)`, called on every registered block in `Check`, `CheckAll`, `Forget` and `Reallocated`, after the ledger's own pattern and alignment checks.

A hook gets only what a ledger knows: the pointer, the size, the alignment, whether the block was registered with `TrackPreserve`, and the entry's note.

### What the ledger cannot see

Writes that stay inside a block's allocator slack — harmless by the contract, and under an allocator whose usable size legitimately reaches into the next chunk's `prev_size` field not even detectable.
Damage to a block after `Forget` dropped it.
And anything about the profiler: there is no header, no mode and no trace id here — `contract/` has no notion of either.

## The selfcheck cases

Three registrations run the selfcheck workload under plain glibc only, because the behaviour they check is glibc's, not an allocator contract:

- `contract_selfcheck_pattern` — flips one byte of a tracked block and passes only when the ledger prints its own `FAIL contract_selfcheck: pattern` line: the proof that the ledger can fail.
- `contract_selfcheck_perturb` — the positive control for `MALLOC_PERTURB_`: every byte of a fresh 5000-byte block (larger than the tcache ever serves) must hold `0x5A`, 165 xor 255.
- `contract_selfcheck_double_free` — frees a block twice; hardened glibc must abort, so the mistake is committed in a forked child and the parent judges it (`JudgeMistake`, the shared body): the registration passes only on the judge's line, `judge: double free: the child died from signal 6`, never on a crash of its own and not with `WILL_FAIL`, which would also pass a run that fails for any other reason.

The profiler suite keeps its own copies of these three and adds its own cases; see `memhawk/README.md`.

## The workloads

Each workload below has three registrations — `contract_<name>`, `contract_<name>_jemalloc`, `contract_<name>_heaptrack` — unless the skips above say otherwise; the one exception is `selfcheck`, which has three plain-glibc cases (`pattern`, `perturb` and `double_free`) and no allocator variants.
The bodies are shared with `memhawk/`; that suite runs them under the profiler and asserts its own mechanics on top.

- **`alloc_contract`** — the `malloc` family contract: 23 sizes from 0 to 16 MiB, allocated next to each other and re-checked after every step; two `malloc(0)` calls that must not return the same block; `calloc` zeroing, its zero-count cases `(0, 0)`, `(0, 8)` and `(8, 0)`, and its overflow rejection with `ENOMEM`; the `realloc` chain — one block is taken through the sizes 50, 100, 5000, 70000, 1 MiB, 300 and 64 KiB, and after every step the bytes up to the smaller of the old and the new size still hold their pattern and the block is still aligned the way a plain allocation must be (whether the allocator grew the block in place or moved it is not observed: the old and the new pointer are never compared); a null pointer acts as `malloc`; an oversized request rejected with `ENOMEM` and the original block intact; `realloc(p, 0)` accepted either way — null, or a block that is not live in the ledger and can be freed (MemHawk pins its own outcome, null, in the profiler suite's binding test); `free(NULL)`, `free_sized`, `free_aligned_sized`, `reallocarray`, `malloc_usable_size`; the aligned families `aligned_alloc`, `posix_memalign`, `memalign`, `valloc`, `pvalloc` with alignments 1 to 65536 and sizes 0 to 70000 — `pvalloc` skips 0, which is the workload `pvalloc_zero` — with alignment and page rounding asserted on every block; and the invalid-alignment rejections — `aligned_alloc(0, n)` and `aligned_alloc(24, n)` must fail with `EINVAL` and set `errno`, and `posix_memalign` with 0, 24 or 3 must return `EINVAL` and leave `*memptr` and `errno` untouched.
  The oversized and folded calls go through `volatile` function pointers, so the optimizer cannot fold them away.
- **`alloc_sizes`** — oversized requests (`malloc`, `calloc`, `realloc`, `aligned_alloc`, `posix_memalign`) must fail with `ENOMEM` and a failed `realloc` must leave the original bytes intact; `posix_memalign` must report `ENOMEM` and leave the output pointer alone; `calloc` zeroing with a usable-size check; `posix_memalign` at sizes around the alignment boundary; `pvalloc` page rounding, all with usable-size checks.
  What glibc rejects and MemHawk copies — the overflowing `valloc` and `pvalloc`, the `errno` half of the overflowing `posix_memalign`, and the alignments past the profiler's 32-bit offset field — is asserted by the profiler suite's own part of this workload, not here.
- **`aligned_realloc`** — `aligned_alloc(1024, 728)` grown by `realloc` to 747 bytes: null checks, an alignment assertion, and the preserved bytes checked through the ledger's `Reallocated`.
- **`cpp_new_delete`** — the C++ forms: scalar and array `new`/`delete` for trivial and non-trivial types, where a constructor fills a pattern and the destructor checks it; a throwing constructor, so the matching `operator delete` runs during unwinding; over-aligned types (`alignas(64)`, `alignas(4096)`) through `new`, `new[]` and `std::vector`; the nothrow array forms returning null and the throwing array form throwing `std::bad_alloc` for an impossible size; sized `delete`, and the aligned `delete` forms through the typed deletes of the over-aligned types; and the nine forms no `new`-expression reaches (`CheckDirectFormsCase`), called directly through `volatile` pointers to their overloads so the optimizer cannot fold the calls away — the two scalar nothrow `new` forms (null for an impossible size), the two scalar throwing forms (`std::bad_alloc`), and the seven `delete` forms, each releasing a live tracked block whose pattern was verified right before the call.
  On top of that, the allocations the standard library makes itself: `std::string`, `std::vector` growth and `shrink_to_fit`, `std::function`, `std::shared_ptr`, an exception in flight, `std::thread` arguments.
- **`libc_allocators`** — libc functions that allocate internally: `strdup`, `strndup`, `asprintf`, `getline`, `getdelim`, `open_memstream`, `realpath`, `getcwd(NULL, 0)`, `opendir`/`readdir`/`closedir`, `glob`, `regcomp`/`regfree`, `scandir`, `setlocale` with `strftime` and a 200-digit `snprintf`, `tmpfile`, `fopen` with `setvbuf` and `fclose`, `fnmatch`, `reallocarray`.
  `getdelim` reads an `fmemopen` stream of 100 records of three `';'`-separated fields and every field is compared with what was written; the `fopen` case creates a file under `/tmp` whose name ends in the process id, gives it a 4 KiB buffer with `setvbuf`, writes and reads back about 20 KiB byte for byte, closes it and removes the file.
  Ten tracked neighbour blocks surround every call and are re-checked after it, so a libc allocation that damages a neighbour is seen.
  The `strdup` buffer is grown with `realloc` and compared byte for byte with the original string, including its terminator. The grown block enters the ledger before it is freed. Other buffers and objects from libc are released with the API that owns them.
- **`dlopen`** — the loader and plugin lifetimes: a plugin (`workloads/plugin.cpp`) whose constructor allocates three canary blocks inside `dlopen`, re-checked until just before the close; its `__thread` variable in the `global-dynamic` TLS model, so four worker threads force dynamic TLS allocation and call the plugin's allocating entry points a hundred rounds each; then blocks cross threads: each thread allocates eight blocks through `itest_plugin_alloc` and publishes the pointers, and once every thread has (a counter as the barrier), frees the eight blocks of another thread through `itest_plugin_free`, which verifies over here the pattern filled over there; `dlsym` resolves an existing symbol, misses a missing one, and `dlerror` reports the miss and clears it; `dlopen(NULL)` plus `dlsym` on the main program; failed loads — a missing file, and a bad plugin's undefined symbol under `RTLD_NOW`; a second `dlopen` of the same file bumps the reference count without running the constructor again, and two `dlcloses` close it.
  The second close runs the plugin's destructor inside the loader: it re-checks the three canary blocks, frees them, allocates and frees two more blocks of 64 and 300 bytes, and writes one line into a marker file next to the plugin (`ITEST_PLUGIN_MARKER`, set by the workload, its name ending in the process id); after the last `dlclose` the test reads that line, checks it and removes the file.
  Thirty tracked blocks surround the whole sequence and thirty more follow the close, so damage to the test's own heap state is seen.
  The registration forwards `ITEST_PLUGIN` and `ITEST_PLUGIN_BAD`, the two plugin paths.
- **`threads_handoff`** — blocks crossing threads: a producer hands 200 blocks to a consumer through a static single-producer ring, and the consumer verifies from its own thread the patterns the producer filled; a thread allocates 16 blocks and exits without freeing them, and the main thread checks and frees them after the join; `thread_local` objects allocate in their constructor and free in their destructor while the thread is being torn down, one of them also allocating and freeing inside its destructor; a detached thread frees half of 100 tracked blocks while the main thread keeps running `CheckAll` over the rest; and a `pthread_key` destructor allocates and frees after glibc has reclaimed the exiting thread's thread-specific data.
- **`fork_cases`** — the process boundaries: three idle threads parked on a condition variable and fifty tracked blocks stay alive across every fork.
  A fork child frees a block the parent allocated and allocates thirty of its own; a fork plus `execv` of the binary itself (`--child`, with the parent's `argv[0]`) runs a tracked child through a full allocation cycle and a normal shutdown; `system("true")` and `popen` spawn `/bin/sh` through `posix_spawn`; three of the test's own atfork handlers allocate and free around the forks (glibc runs `prepare` handlers in reverse registration order and parent and child handlers in registration order, so these allocate outside the profiler's handler window — see `memhawk/README.md` for how the profiler's own handlers are ordered); three more fork children allocate right after their fork.
  Every child arms a 5-second alarm, so a hang ends as a signal the parent reports instead of the 30-second timeout, and every child leaves through `_exit`, so no atexit handler or static destructor runs in the child's copy of the process.
  What the children write, and which profiles the parent checks, is decided by the caller: the workload takes its three profiler-related options — the children's `MEMHAWK_OPTS`, the children's output directory and the parent's profile path — through a `ForkCaseOptions` structure.
  The neutral `main` passes none of them: the children inherit the environment, and no profile is checked.
  The profiler-aware `main` reads the three variables from the environment and requires all three; see `memhawk/README.md`.
- **`fork_process`** — forks; the child fills and drains a four-million-element list; the parent asserts that the child exited 0 and re-checks its neighbours.
- **`dl_iter_phdr`** — eight threads call `dl_iterate_phdr` 100000 times each, stressing the loader lock.
  Not registered under heaptrack: it deadlocks there (see the skips above).
- **`exit_call`** — eight detached threads allocate and clear lists, then `main` calls `exit()` directly: function-scope destructors do not run, and whatever a library finalizes through its library destructor must survive it.
- **`not_joined_threads`** — eight detached threads that are never joined; `main` checks its neighbours and returns while they are running.
- **`rapid_threads`** — 250 iterations of 32 joined threads each, stressing allocator-side thread bookkeeping under high churn.
- **`pvalloc_zero`** — `pvalloc(0)` is a contract of its own: a zero request still gets one page, page-aligned.
  The workload first keeps four page-aligned neighbours and 64 small blocks of 1 to 64 bytes live — the state in which jemalloc's small bins are in use and its `pvalloc(0)` would come out at offset 64 in a page — and then asserts that `pvalloc(0)` still returns a page-aligned block.
  Not registered under jemalloc (see the skips above).
- **`selfcheck`** — the three cases under plain glibc only, described above.

Five of the workloads — `dl_iter_phdr`, `exit_call`, `fork_process`, `not_joined_threads` and `rapid_threads` — share `workloads/neighbours.h`: ten tracked blocks of 300 bytes allocated at the start of the run, re-checked once the workload is done, freed last, so silent corruption of a neighbour is seen.

## Running a workload by hand

A contract binary needs no environment: no mode is declared, no profiler writes a profile, and the registration adds nothing but `MALLOC_PERTURB_=165` and, for the jemalloc and heaptrack entries, the preload.
With no preload and no variables at all, a workload runs the same checks against plain glibc:

```sh
out/build/ReleaseWithTests/tests/integration/contract/contract_alloc_contract
```

The one exception is `dlopen`, which reads `ITEST_PLUGIN` and `ITEST_PLUGIN_BAD` from the environment; the paths it wants are in the generated `CTestTestfile.cmake` of the build directory.
