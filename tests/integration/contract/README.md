# `contract/` — the allocator-agnostic suite

> AI assisted folder

The tests in this directory check what any correct allocator must honour: the C allocation contract, the C++ `new`/`delete` forms, the libc functions that allocate internally, blocks handed between threads, fork, exec and spawn.
They know nothing about MemHawk.
Their binaries are independent of the profiler's header layout and run modes. The suite exercises plain glibc and preloaded jemalloc and Heaptrack.

One workload body per test lives in `workloads/`, shared with `memhawk/` (see the top-level README).
The bodies include only `itest_support.h` and assert only allocator-neutral facts.
The profiler-specific suite compiles the same bodies against its own layer and adds its own checks on top.

## Running

```sh
ctest --test-dir out/build/ReleaseWithTests -R "^contract_" --output-on-failure
```

Every registration carries `TIMEOUT 30` and the label `contract`, plus the allocator label `jemalloc` or `heaptrack` where one applies.
`ITEST_EXPECT_ALLOCATOR` makes `itest::Init()` verify the `malloc` provider: `libc`, the path of the preloaded library, or `sanitizer` in an ASan or TSan build. The missing-preload control checks that a loader fallback to glibc produces the expected failure and exit status. The sanitizer controls check the third value from both sides: `contract_sanitizer_without_runtime` refuses it in a build without a sanitizer runtime, and `contract_sanitizer_refuses_libc` refuses `libc` in a build with one.
The self-exec workloads restore `LD_PRELOAD` before spawning a fresh image because Heaptrack clears it at startup.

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

The two optional libraries are looked up at configure time. CMake registers variants for each library it finds. Configure with `-DMEMHAWK_SKIP_EXTERNAL_ITESTS=ON` to skip both sets of variants.
Both libraries are looked up in the same directories, in the same order: `/usr/lib`, `/usr/lib64`, `/usr/local/lib`, `/usr/local/lib64` and — when `CMAKE_LIBRARY_ARCHITECTURE` names a multiarch directory, as on Debian and Ubuntu — `/usr/lib/<architecture>` and `/usr/local/lib/<architecture>`; `libjemalloc.so.2` directly in them, `libheaptrack_preload.so` in a `heaptrack` subdirectory of each, and nowhere else.
The configure output ends the lookup with two status lines, `-- integration tests: jemalloc found at <path>` and `-- integration tests: heaptrack found at <path>`, or the same line saying the library was not found and that its registrations are not created.
To redo discovery of a cached path, clear its cache entry (`ITEST_JEMALLOC` or `ITEST_HEAPTRACK`) before reconfiguring.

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
With other glibc versions, `reallocarray` coverage depends on whether glibc routes its call to the interposed `realloc`.

The Heaptrack registrations verify the malloc provider and the workload's allocator contract. They do not parse Heaptrack's output.

### Known failures

These entries carry `known-defect`. They run locally by default and show as disabled when `MEMHAWK_SKIP_KNOWN_DEFECTS` is on.

- `contract_pvalloc_zero_jemalloc` exposes an alignment deviation after warming the small bins. The test requires a page-aligned block with positive usable size, as observed under glibc.
- `contract_dl_iter_phdr_heaptrack` has timed out with concurrent allocation and loader callbacks.
- `contract_fork_busy_heaptrack` has failed when a fork child hit its watchdog.
- `contract_dlopen_threads_heaptrack` has timed out intermittently during concurrent plugin load and unload.

On jemalloc 5.3.0, `contract_alloc_contract_jemalloc` and `contract_alloc_sizes_jemalloc` can fail when an oversized `realloc` of a live block returns null and leaves `errno` unchanged. The tests require `ENOMEM`.

## ASan and TSan builds

In a build with the `ASAN` or `TSAN` option the runtime of the sanitizer is linked into every test executable and serves `malloc` from its own allocator. The contract registrations then run against that allocator, without any preload, and expect `ITEST_EXPECT_ALLOCATOR=sanitizer`. The jemalloc and Heaptrack variants are not registered.

The workloads are compiled with the sanitizer, so this configuration checks the workloads and the ledger themselves for memory errors and data races.

The following registrations carry the `skip-under-sanitizers` label in every build and are disabled in ASan and TSan builds:

- `contract_aligned_realloc` and `contract_alloc_contract` pass an `aligned_alloc` size that is not a multiple of the alignment. glibc, jemalloc and heaptrack accept it; the sanitizer runtimes reject the call.
- `contract_cpp_new_delete` and `contract_cpp_new_handler` require an oversized throwing `new` to throw `std::bad_alloc`. The sanitizer runtimes stop the process with an out-of-memory report instead.
- `contract_selfcheck_perturb` needs the fill of a fresh block that `MALLOC_PERTURB_` makes glibc do, and `contract_selfcheck_double_free` glibc's abort on a double free.
- `contract_fork_busy` is skipped because of intermittent leak reports.

`ASAN_OPTIONS` or `TSAN_OPTIONS` carries `allocator_may_return_null=1`, so an oversized `malloc`, `calloc` or nothrow `new` returns null as under glibc; `contract_alloc_sizes` relies on it.

Every registration in a sanitizer build has a 300-second timeout.

ThreadSanitizer does not see the lock of the dynamic loader, so it cannot know that the destructor run by the last `dlclose` of the plugin happens after the calls of the other threads into it. `contract_dlopen_threads` therefore runs with the suppressions of `tsan_reusable_plugin.supp`, which name the plugin's module.

## The heaptrack wrapper

heaptrack's preload library alone ignores `HEAPTRACK_OUTPUT`: without its collector it writes one uncompressed text dump per process, `heaptrack.<pid>`, into the working directory at exit — about 290 MB for `rapid_threads`, about 6 MB for `exit_call`, about 2 MB for `thread_churn`, and kilobytes for most others.
`run_under_heaptrack.sh` gives every heaptrack run a directory of its own under the build tree, runs the binary from there, and removes the directory afterwards: after the run, and also when a `TERM`, `INT` or `HUP` signal reaches the wrapper while the run is going (the wrapper then ends the run and leaves with the status that signal gives).
A timed-out run killed by CTest can leave files under `output/heaptrack/` because `SIGKILL` prevents cleanup.

```sh
sh tests/integration/contract/run_under_heaptrack.sh <absolute output directory> <command...>
```

The registrations pass an absolute output directory under `tests/integration/output/heaptrack/`. The wrapper creates and removes a unique subdirectory for each invocation.

## The hardening environment

Every registration sets `MALLOC_PERTURB_=165`. The controls for glibc's fill and double-free diagnostics run under plain glibc.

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
- `PrepareReallocation(oldPtr)` removes the old entry and saves its metadata before a resize that must succeed. After `realloc` returns, `Reallocated(metadata, newPtr, newSize)` checks that the bytes up to the smaller of the two sizes still hold the old pattern, then registers the new pointer with malloc alignment and the saved note.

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

Five registrations run the selfcheck workload under plain glibc only. The first three check glibc's behaviour, not an allocator contract:

- `contract_selfcheck_pattern` — flips one byte of a tracked block and passes only when the ledger prints its own `FAIL contract_selfcheck: pattern` line: the proof that the ledger can fail.
- `contract_selfcheck_perturb` — the positive control for `MALLOC_PERTURB_`: every byte of a fresh 5000-byte block (larger than the tcache ever serves) must hold `0x5A`, 165 xor 255.
- `contract_selfcheck_double_free` frees a block twice in a fork child. The control requires the parent to exit 0 and print `judge: double free: the child died from signal 6`.

The other two check the core dump policy of `itest::Init()`, which lowers the soft core dump limit to 0 unless `ITEST_CORE_DUMPS` is `1` (see "Core dumps" in `../README.md`):

- `contract_selfcheck_core_limit` — the limit must be 0 after `Init`, and from the hard limit `ITEST_CORE_DUMPS=1` must keep it while `0` lowers it again. The control passes only on `selfcheck: core dump limit is 0`.
- `contract_selfcheck_core_dumps_value` — `ITEST_CORE_DUMPS=yes` must stop the process before its case runs: exit 1 and `FAIL contract_selfcheck: ITEST_CORE_DUMPS must be 0 or 1`.

The profiler suite keeps its own copies of `pattern`, `perturb`, `double_free` and `core_limit`, and adds its own cases; see `memhawk/README.md`.

## The workloads

The contract matrix registers workloads for glibc and each available optional allocator. The `selfcheck` cases exercise plain glibc behavior.
The bodies are shared with `memhawk/`; that suite runs them under the profiler and asserts its own mechanics on top.

- **`alloc_contract`** — the `malloc` family contract: 23 sizes from 0 to 16 MiB, allocated next to each other and re-checked after every step; two `malloc(0)` calls that must not return the same block; `calloc` zeroing, its zero-count cases `(0, 0)`, `(0, 8)` and `(8, 0)`, and its overflow rejection with `ENOMEM`; the `realloc` chain — one block is taken through the sizes 50, 100, 5000, 70000, 1 MiB, 300 and 64 KiB, and after every step the bytes up to the smaller of the old and the new size still hold their pattern and the block is still aligned the way a plain allocation must be (whether the allocator grew the block in place or moved it is not observed: the old and the new pointer are never compared); a null pointer acts as `malloc`; an oversized request rejected with `ENOMEM` and the original block intact; `realloc(p, 0)` accepted either way — null, or a block that is not live in the ledger and can be freed (MemHawk pins its own outcome, null, in the profiler suite's binding test); `free(NULL)`, `free_sized`, `free_aligned_sized`, `reallocarray`, `malloc_usable_size`; the aligned families `aligned_alloc`, `posix_memalign`, `memalign`, `valloc`, `pvalloc` with alignments 1 to 65536 and sizes 0 to 70000 — `pvalloc` skips 0, which is the workload `pvalloc_zero` — with alignment and page rounding asserted on every block; and the invalid-alignment rejections — `aligned_alloc(0, n)` and `aligned_alloc(24, n)` must fail with `EINVAL` and set `errno`, and `posix_memalign` with 0, 24 or 3 must return `EINVAL` and leave `*memptr` and `errno` untouched.
  The oversized and folded calls go through `volatile` function pointers, so the optimizer cannot fold them away.
  The workload uses `dlsym` for the two sized frees so it can exercise the exports of MemHawk, jemalloc and glibc 2.43 or later regardless of which glibc headers were used to build it.
- **`alloc_sizes`** — oversized requests (`malloc`, `calloc`, `realloc`, `aligned_alloc`, `posix_memalign`) must fail with `ENOMEM` and a failed `realloc` must leave the original bytes intact; `posix_memalign` must report `ENOMEM` and leave the output pointer alone; `calloc` zeroing with a usable-size check; `posix_memalign` at sizes around the alignment boundary; `pvalloc` page rounding, all with usable-size checks.
  What glibc rejects and MemHawk copies — the overflowing `valloc` and `pvalloc`, the `errno` half of the overflowing `posix_memalign`, and the alignments past the profiler's 32-bit offset field — is asserted by the profiler suite's own part of this workload, not here.
- **`aligned_realloc`** — `aligned_alloc(1024, 728)` grown by `realloc` to 747 bytes: null checks, the 1024-byte alignment and the pattern checked through the ledger before the `realloc`, and the preserved bytes checked through the ledger's `Reallocated`. The alignment is checked by the ledger on purpose: a `ptr % 1024` written out after the call is deleted by the optimizer, which takes the alignment argument of `aligned_alloc` as a promise about the result.
- **`cpp_new_delete`** — the C++ forms: scalar and array `new`/`delete` for trivial and non-trivial types, where a constructor fills a pattern and the destructor checks it; a throwing constructor, so the matching `operator delete` runs during unwinding; over-aligned types (`alignas(64)`, `alignas(4096)`) through `new`, `new[]` and `std::vector`; the nothrow array forms returning null and the throwing array form throwing `std::bad_alloc` for an impossible size; sized `delete`, and the aligned `delete` forms through the typed deletes of the over-aligned types; and the nine forms no `new`-expression reaches (`CheckDirectFormsCase`), called directly through `volatile` pointers to their overloads so the optimizer cannot fold the calls away — the two scalar nothrow `new` forms (null for an impossible size), the two scalar throwing forms (`std::bad_alloc`), and the seven `delete` forms, each releasing a live tracked block whose pattern was verified right before the call.
  On top of that, the allocations the standard library makes itself: `std::string`, `std::vector` growth and `shrink_to_fit`, `std::function`, `std::shared_ptr`, an exception in flight, `std::thread` arguments.
- **`libc_allocators`** — libc functions that allocate internally: `strdup`, `strndup`, `asprintf`, `getline`, `getdelim`, `open_memstream`, `realpath`, `getcwd(NULL, 0)`, `opendir`/`readdir`/`closedir`, `glob`, `regcomp`/`regfree`, `scandir`, `setlocale` with `strftime` and a 200-digit `snprintf`, `tmpfile`, `fopen` with `setvbuf` and `fclose`, `fnmatch`, `reallocarray`.
  `getdelim` reads an `fmemopen` stream of 100 records of three `';'`-separated fields and every field is compared with what was written; the `fopen` case creates a file under `/tmp` whose name ends in the process id, gives it a 4 KiB buffer with `setvbuf`, writes and reads back about 20 KiB byte for byte, closes it and removes the file.
  Ten tracked neighbour blocks are live for the whole run and re-checked after every call, so a libc allocation that damages one of them is seen.
  They are not placed next to the libc allocations: an overflow of a libc buffer is seen only by the profiler suite's guard variant.
  The `strdup` buffer is grown with `realloc` and compared byte for byte with the original string, including its terminator. The grown block enters the ledger before it is freed. Other buffers and objects from libc are released with the API that owns them.
- **`dlopen`** — the loader and plugin lifetimes: a plugin (`workloads/plugin.cpp`) whose constructor allocates three canary blocks inside `dlopen`, re-checked until just before the close; its `__thread` variable in the `global-dynamic` TLS model, so four worker threads force dynamic TLS allocation and call the plugin's allocating entry points a hundred rounds each; then blocks cross threads: each thread allocates eight blocks through `itest_plugin_alloc` and publishes the pointers, and once every thread has (a counter as the barrier), frees the eight blocks of another thread through `itest_plugin_free`, which verifies over here the pattern filled over there; `dlsym` resolves an existing symbol, misses a missing one, and `dlerror` reports the miss and clears it; `dlopen(NULL)` plus `dlsym` on the main program; failed loads — a missing file, and a bad plugin's undefined symbol under `RTLD_NOW`; a second `dlopen` of the same file bumps the reference count without running the constructor again, and two `dlcloses` close it.
  The second close runs the plugin's destructor inside the loader: it re-checks the three canary blocks, frees them, allocates and frees two more blocks of 64 and 300 bytes, and writes one line into a marker file next to the plugin (`ITEST_PLUGIN_MARKER`, set by the workload, its name ending in the process id); after the last `dlclose` the test reads that line, checks it and removes the file.
  Thirty tracked blocks surround the whole sequence and thirty more follow the close, so damage to the test's own heap state is seen.
  The registration forwards `ITEST_PLUGIN` and `ITEST_PLUGIN_BAD`, the two plugin paths.
- **`threads_handoff`** — blocks crossing threads: a producer hands 200 blocks to a consumer through a static single-producer ring, and the consumer verifies from its own thread the patterns the producer filled; a thread allocates 16 blocks and exits without freeing them, and the main thread checks and frees them after the join; `thread_local` objects allocate in their constructor and free in their destructor while the thread is being torn down, one of them also allocating and freeing inside its destructor; a detached thread frees half of 100 tracked blocks while the main thread keeps running `CheckAll` over the rest; and a `pthread_key` destructor allocates and frees after glibc has reclaimed the exiting thread's thread-specific data.
- **`fork_cases`** — the process boundaries: three idle threads parked on a condition variable and fifty tracked blocks stay alive across every fork.
  A fork child frees a block the parent allocated and allocates thirty of its own; a fork plus `execv` of the binary itself (`--child`, with the parent's `argv[0]`) runs a tracked child through a full allocation cycle and a normal shutdown; `system("true")` and `popen` spawn `/bin/sh` through `posix_spawn`; three of the test's own atfork handlers allocate and free around the forks (glibc runs `prepare` handlers in reverse registration order and parent and child handlers in registration order, so these allocate outside the profiler's handler window — see `memhawk/README.md` for how the profiler's own handlers are ordered); three more fork children allocate right after their fork.
  The fork and exec children arm a 5-second alarm, so a hang in one of them ends as a signal the parent reports instead of the 30-second timeout (the two shells cannot be armed: a hang in one of them ends at the timeout). Every fork child leaves through `_exit`, so no atexit handler or static destructor runs in the child's copy of the process; the exec'd child exits normally.
  What the children write, and which profiles the parent checks, is decided by the caller: the workload takes its three profiler-related options — the children's `MEMHAWK_OPTS`, the children's output directory and the parent's profile path — through a `ForkCaseOptions` structure.
  The neutral `main` passes none of them: the children inherit the environment, and no profile is checked.
  The profiler-aware `main` reads the three variables from the environment and requires all three; see `memhawk/README.md`.
- **`fork_process`** — forks; the child fills and drains a four-million-element list; the parent asserts that the child exited 0 and re-checks its neighbours.
- **`dl_iter_phdr`** — eight threads call `dl_iterate_phdr` 100000 times each, stressing the loader lock.
- **`exit_call`** — eight detached threads allocate and clear lists, then `main` calls `exit()` directly: function-scope destructors do not run, and whatever a library finalizes through its library destructor must survive it.
- **`not_joined_threads`** — eight detached threads that are never joined; `main` checks its neighbours and returns while they are running.
- **`rapid_threads`** — 250 iterations of 32 joined threads each, stressing allocator-side thread bookkeeping under high churn.
- **`thread_churn`** — 200 threads one after the other, each allocating 256 blocks of 64 bytes at one call site, under a soft descriptor limit of 64 that the workload sets before the first thread exists. At least half of that limit must be free before the first thread; otherwise the workload says so and fails. The first block of the first thread stays live and enters the ledger, so in the profiler-aware build its header is checked once the last thread is gone. At most 4 more descriptors may be open then than before: a library that keeps a descriptor for every thread that has exited fails here.
- **`pvalloc_zero`** — keeps four page-aligned neighbours and 64 small blocks live, then checks that `pvalloc(0)` returns a page-aligned block with positive usable size.
- **`cpp_new_handler`** — makes an impossible request through each C++ allocation form with a handler installed. Checks the handler call and the throwing or nothrow result against the host runtime's behavior.
- **`fork_handlers`** — a needed library (`workloads/fork_handlers_lib.cpp`) registers atfork handlers in its constructor. The order relative to an allocator's handlers depends on when the allocator registers. `prepare` allocates 70,000 bytes and checks them, and `parent` and `child` check and release the block. Fifty forks; the child requires exactly one child run and no parent run, the parent the reverse. The child leaves through `exit()` on even rounds and `_exit()` on odd ones.
- **`fork_handlers_early`** — the executable registers from its ELF preinit array, before ordinary shared library constructors. The forking thread allocates and frees a 64-byte block to warm that size class, then its prepare handler allocates a block of the same size. Both processes check the handler counts and the patterned block. The parent frees the block after `fork()` returns. The child uses only the inherited data and `_exit()`. The jemalloc registration enables its thread cache and disables profiling and background threads so the prepare allocation can use the warm cache.
- **`exit_order`** — a needed library allocates a 797-byte block in its constructor and, in its ELF destructor, allocates and releases blocks of 41, 1029 and 16387 bytes, releases the first block and writes `exit_order: needed library finalized` to stdout. The judge (`verify_exit_order.sh`) requires exit status 0 and exactly that line on stdout: the allocator must still serve a library's finalizer, whichever destructor runs before it. Registered with a return from `main` and with an explicit `exit(0)`.
- **`fork_busy`** — four threads allocate, fill, check and free blocks without pause while the main thread forks 200 times. Each child checks the 25 inherited blocks, frees five of them in its own copy, allocates and releases one of its own, and leaves by `exit()`, `_exit()` or `execve` of this binary (which must exit 17). After every fork the parent's ledger must still hold exactly its blocks with their patterns, so the child's writes stayed in its copy.
- **`dlopen_threads`** — four threads load, call and unload a plugin (`workloads/plugin_reusable.cpp`) 200 times each while four threads allocate and free three tracked blocks per round, all eight restarting together each round. The plugin checks its own blocks, and at the end `RTLD_NOLOAD` must find the module unloaded.
- **`tls_plugin`** — a plugin exports a function whose function-local `thread_local` object allocates 1543 bytes in its constructor and frees them in its destructor. Eight threads call it; the plugin is closed while they are alive, which must destroy none of the blocks; when the threads exit, every destructor must still run with its block intact.
- **`realloc_threads`** — one block (89 bytes at first) is handed around four threads in a strict ring through 5000 `realloc` calls that alternate between about 41 and about 2053 bytes; the ledger compares the preserved bytes and re-checks the block after every call.
- **`selfcheck`** — the cases under plain glibc only, described above.

Eight of the workloads — `dl_iter_phdr`, `exit_call`, `fork_process`, `not_joined_threads` and `rapid_threads`, and also `fork_handlers`, `exit_order` and `tls_plugin` — share `workloads/neighbours.h`: ten tracked blocks of 300 bytes allocated at the start of the run, re-checked once the workload is done, freed last, so silent corruption of a neighbour is seen.
In `not_joined_threads` that re-check runs before `main` returns, with the threads still allocating: it covers the start of the run, and the exit status is what judges the shutdown.

## Running a workload by hand

A contract binary can run directly. CTest registrations set `MALLOC_PERTURB_=165`, the expected provider, and the preload for a non-glibc provider.
With no preload and no variables at all, a workload runs the same checks against plain glibc:

```sh
out/build/ReleaseWithTests/tests/integration/contract/contract_alloc_contract
```

The exceptions are the workloads that take something from the environment or the command line: `dlopen` (`ITEST_PLUGIN`, `ITEST_PLUGIN_BAD`), `dlopen_threads` (`ITEST_REUSABLE_PLUGIN`) and `tls_plugin` (`ITEST_TLS_PLUGIN`) read their plugin paths from the environment, and `fork_cases` and `fork_busy` take a `--child` argument. The paths and arguments they want are in the generated `CTestTestfile.cmake` of the build directory.
