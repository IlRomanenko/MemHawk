# `memhawk/` — the profiler-specific suite

> AI assisted folder

The tests in this directory check MemHawk's own mechanics: the 16-byte header in front of every block and the `traceId` in it, the run modes, the guard allocator, the pre-init path and the linked binary.
Black-box only: the on-block header layout is mirrored from `source/memhawk/src/impl/alloc_info.h` instead of including it (only the mirror's size is pinned, by a `static_assert`), and the untouched glibc allocator is resolved through `dlvsym(RTLD_NEXT, name, "GLIBC_2.2.5")`, so the tests always see the allocator underneath the profiler.

The workload bodies are shared with `contract/`: one source per workload, compiled once against the neutral support header there and once against the profiler layer here (`memhawk/itest_support.h`, which defines the two ledger hooks and then includes the neutral header).
What a workload asserts about the allocation contract is described in `contract/README.md`; this README describes what the profiler suite adds to it and how it runs.

## Running

```sh
ctest --test-dir out/build/ReleaseWithTests -R "^itest_" --output-on-failure
```

The entries cover shared workloads, glibc symbol binding, the pre-init path, the linked binary, recorded profiles, and test controls.
Registrations carry the `itest` label and default to `TIMEOUT 30`, or `TIMEOUT 300` in an ASan or TSan build. `itest_fork_handlers_early` has a five-second timeout. The mode labels identify the active instrumentation where present. Cases labelled `known-defect` run locally by default and show as disabled when `MEMHAWK_SKIP_KNOWN_DEFECTS` is on.
In an ASan or TSan build every registration here is listed as disabled with the label `sanitizer-no-preload`: the executable's runtime serves malloc, and a preloaded profiler would crash in the loader (see the top-level README).

One workload's every registration:

```sh
ctest --test-dir out/build/ReleaseWithTests -R "^itest_dlopen"
```

One test:

```sh
ctest --test-dir out/build/ReleaseWithTests -R "^itest_alloc_contract_guard$" --output-on-failure
```

One mode:

```sh
ctest --test-dir out/build/ReleaseWithTests -L guard
```

## What a registration sets

CMake sets, per registration:

- `ITEST_MODE` — the mode the process must look like;
- `MEMHAWK_OPTS` — `logging.log_level=5:logging.main_log=false` plus the per-test profile file name under the build tree (`tests/integration/output/<test name>.binpb`);
- `MALLOC_PERTURB_=165` — the value glibc uses for its memory fill.

Two preload variants move glibc's allocator onto its slow paths through tunables:

- `<name>_tcache0` — `GLIBC_TUNABLES=glibc.malloc.tcache_count=0`: freed chunks consolidate, so glibc examines more metadata, and glibc fills freed memory (see Hardened glibc).
- `<name>_mmap` — `GLIBC_TUNABLES=glibc.malloc.mmap_threshold=4096:glibc.malloc.trim_threshold=8192`: most raw blocks are mmapped, and `realloc` takes glibc's `mremap` path.

Both are labelled `preload`, because that is the mode they run.
The full environment of every registration is recorded in the generated `CTestTestfile.cmake` in the build directory.

## Run modes

A workload reads `ITEST_MODE` and asserts that the process really looks like that mode (`CheckMode` in `itest_support.h`); a test is never green because nothing was checked.
One binary serves every matrix mode: its `main` takes the mode from the environment (`ModeFromEnv`) and lets `CheckMode` verify it.

| Mode | How it runs | The test asserts |
| --- | --- | --- |
| `preload` | `LD_PRELOAD=libmemhawk.so` | hooks active, profiler tracking, and no guard library loaded behind the profiler |
| `excluded` | preload, a `progname_regex` that matches nothing | hooks active (the header is present and checked), profiler not tracking |
| `guard` | `LD_PRELOAD=libmemhawk.so:libitest_guardalloc.so` | hooks active, profiler tracking, guard loaded after the profiler |
| `linked` | no preload; the binary is linked against `libmemhawk` | hooks active, profiler tracking |
| `baseline` | no preload | hooks not active — no registration uses it today: the contract suite's plain-glibc runs are the without-profiler proof now |

`itest_profile_sampling` is the one workload that does not call `CheckMode`: under sampling a skipped block carries no trace id, so `ProfilerTracking` would report a tracking profiler as absent. It requires the hooks to be active, and its header check fails for a block the profiler did not record.

"Hooks active" is detected with `dladdr` on `malloc`: the defining object's name must contain `libmemhawk`.
"Profiler tracking" rests on the `traceId` in the header of a freshly allocated block: `0` when the profiler is absent, `InvalidTraceId` for a pre-init block, at least `1` when the block is tracked.
"Guard loaded after the profiler" rests on load order: one `dl_iterate_phdr` pass must find `libitest_guardalloc` after `libmemhawk`.

A failing check (`ICHECK`, and every check inside the ledger) prints `FAIL <test name>: <message>` with file and line on stderr and ends the process with `_Exit(1)`: no atexit handler and no static destructor runs, so a failing fork child or worker thread cannot run the profiler's destructor.

## The three judges

Memory integrity is judged by three independent means: the ledger with the profiler layer's per-block check, hardened glibc, and the guard allocator.

### The ledger and the profiler layer (`itest_support.h`)

Every workload tracks its live blocks in the neutral ledger (a fixed static table, no heap use of its own, up to 4096 entries, guarded by a spin lock; its `Track`, `TrackZeroed`, `TrackPreserve`, `Check`, `CheckAll`, `Forget` and `Reallocated` are described in `contract/README.md`).
The profiler layer hooks the ledger at the two points the neutral header defines:

- the note hook stores, at registration, the header offset the profiler must carry for that block: `RawOffset(alignment)` — 16 for an alignment of at most 16, otherwise the alignment. The note travels with the entry across `Reallocated`, which is what makes an aligned block that goes through `realloc` checkable: the profiler keeps the block's old offset in its header while the block's required alignment drops to the allocator's own, so a hook that derived the offset from the new alignment would fail a correct header;
- the per-block hook runs after the ledger's own pattern and alignment checks, on every registered block, and — when the hooks of the profiler are active — verifies the 16-byte header mirrored from `alloc_info.h` (`size`, `offset`, `traceId`; only the mirror's size is pinned by a `static_assert`):
  - `size` equals the requested size — for a preserved block, whose real size could not be observed when it was allocated, it is at least the size the ledger recorded;
  - `offset` equals the entry's note;
  - the header itself, `ptr - offset`, is 16-aligned;
  - a preserved block carries `InvalidTraceId`; any other block carries `0` in `excluded` mode, where the hooks run but the profiler does not track, and a real id in every other mode, never `0` and never `InvalidTraceId`;
  - when no guard allocator is loaded and the block is not preserved, the real `malloc_usable_size` of the raw block at `ptr - offset` is at least `offset + size`, so header and user area fit inside a genuine glibc chunk.

On top of the ledger's own rule — a block is aligned to its registered alignment, and a plain `Track` is registered with the alignment `malloc` itself promises — the profiler layer requires every user pointer to be 16-aligned, in every mode the hooks are active.

Two rules are relaxed on purpose:

- A preserved block may report a header `size` up to `alignment - 1` bytes larger than requested, because the pre-init path stores the rest of the mapping as the size; the rule there is `size >= requested`.
- After a block has been through `realloc`, only 16-byte alignment is asserted: plain glibc loses the extended alignment too. The header's offset is still checked, against the note the old entry carried over.

What this judge cannot see: writes that stay inside a block's allocator slack (glibc's usable size legitimately reaches into the next chunk's `prev_size` field; under `guard`, the rounding of the profiler's raw blocks is the guard's to check), and a block whose header was already corrupted before the first check of the workload — which is what the `itest_selfcheck_header` control is for.
The header mirror can drift from `source/memhawk/src/impl/alloc_info.h`: only its size is pinned at compile time, so a field that moves or changes its type shows up as a failing header check at run time (an offset or a size that does not match), not as a compile error.

### Hardened glibc

Every registration runs with `MALLOC_PERTURB_=165`.

- `MALLOC_PERTURB_=165` makes glibc fill a freed chunk with `0xA5` and a fresh one with `0x5A` (165 xor 255).
  The one exception is the tcache: a chunk of up to about 1 KiB that a thread has just freed is handed back to that thread from its cache with no fill in either direction.
  A chunk past that maximum never enters the tcache, so its freed memory is filled in every variant; only smaller chunks are filled solely in the `tcache0` variants, where the tcache is off and every free takes the consolidating paths.
  A block the tcache never serves comes back filled on allocation in every registration — under the tunables too, an mmapped block included — and that is what makes a missing zero-fill in `calloc` visible; the `itest_selfcheck_perturb` control requires it (a fresh 5000-byte block, every byte `0x5A`).
- glibc's own free-time checks — the consistency checking it does on the allocator's own paths (invalid pointer, invalid size, double free, corrupted top or bins) — are active in every registration, and they fire when the affected chunk or bin is touched again, which is why every workload frees everything it allocated, except the blocks the recorded-profile workloads keep live for the final snapshot.
  The `itest_selfcheck_double_free` control requires them.

What they cannot see: damage to a chunk or bin that the workload never touches again, a read of freed memory in the default registrations, and anything outside glibc's own checks.

### The guard allocator (`itest_guardalloc.cpp`)

`libitest_guardalloc.so` is preloaded right after the profiler.
The workload's `malloc` still resolves to the profiler, because it comes first in the search order; the profiler's `dlsym(RTLD_NEXT, "malloc")` resolves to the guard.
Every raw allocation of the profiler then gets its own anonymous mapping:

```text
[slack][guard header 16 B][user area][PROT_NONE guard page]
```

The user area ends exactly where the guard page begins, and `free` unmaps the whole mapping.
A wrong size, a stray write past the end, a use-after-free, a double free, or a free of a pointer the guard never handed out faults or aborts at the exact spot.
Not every catch prints a message: the overflow and the use-after-free are a bare `SIGSEGV`.
The `itest_guardalloc: ...` line on stderr comes from the catches that can still speak: a free or a `realloc` of a pointer the guard never handed out (which is what a double free comes down to), a damaged block header, an overwritten slack.
`free` looks the pointer up in a fixed table and verifies a private 16-byte header; `realloc` never returns the same pointer.
The rounding of a block — the bytes between its requested size and the guard page, at most `alignment - 1` — is filled with `0xB7` when the block is created and verified when it is freed or reallocated; a changed byte aborts with `itest_guardalloc: slack of <pointer> was overwritten`, so an overrun that stops short of the guard page is caught too.
Nothing writes there legitimately: the profiler puts its header at the start of the raw block and the client's data right after it.
Inside, the guard uses only `mmap`, `munmap`, `mprotect`, `write` and the page-size query, so it cannot disturb the heap it watches.

What it cannot see: the pre-init path, which allocates through the profiler's own `mmap` and never reaches the guard — and, under the guard, glibc's own free-time checks, because every raw block of the profiler is an anonymous mapping that glibc's allocator never sees.
Every raw allocation costs one `mmap` and one `munmap`, so only workloads with small iteration counts are registered under the guard.

## The workloads

Twenty-three of this suite's binaries run a shared workload body under the profiler — the linked binary among them, with the profiler linked in rather than preloaded — and the others run workloads that have no shared body: the pre-init path, the glibc binding check, the bootstrap `realloc(p, 0)` check and the recorded-profile workloads other than the thread churn, which runs the shared body.
The table below lists both kinds; `contract/README.md` describes what the shared bodies assert about the allocation contract.

| Workload | Binary | Registrations |
| --- | --- | --- |
| `alloc_contract` | `itest_alloc_contract.cpp` | `preload`, `excluded`, `tcache0`, `mmap`, `guard` |
| `alloc_contract`, profiler linked in | `itest_linked_binary.cpp` | `linked` |
| `alloc_sizes` | `itest_alloc_sizes.cpp` (+ `itest_alloc_sizes_profiler.cpp`) | `preload` |
| `aligned_realloc` | `itest_aligned_realloc.cpp` | `preload` |
| `cpp_new_delete` | `itest_cpp_new_delete.cpp` | `preload`, `mmap`, `guard`; its new-handler case: `itest_cpp_new_handler` (`preload`) |
| `libc_allocators` | `itest_libc_allocators.cpp` | `preload`, `tcache0`, `guard` |
| `glibc_bindings` | `itest_glibc_bindings.cpp` | `preload`, `excluded`, `guard`, wrong-provider control |
| `preinit_alloc` | `itest_preinit_alloc.cpp` | `preload`, `tcache0`, `guard` |
| `profile_record` | `itest_profile_record.cpp` | `preload`: the registration `itest_profile_record` |
| protobuf recording | `itest_profile_record.cpp` (handoff), `profile/itest_profile_batch.cpp` (batch), `profile/itest_profile_sampling.cpp` (sampling), `profile/itest_profile_thread_churn.cpp` (thread churn) | `preload`: `itest_profile_proto_handoff`, `itest_profile_proto_batch`, `itest_profile_proto_sampling`, `itest_profile_proto_thread_churn` |
| `dlopen` | `itest_dlopen.cpp` | `preload`, `tcache0`, `guard` |
| `threads_handoff` | `itest_threads_handoff.cpp` | `preload`, `tcache0`, `guard` |
| `fork_cases` | `itest_fork_cases.cpp` | `preload`, and `preload` with the mmap tunables |
| `fork_process`, `dl_iter_phdr`, `exit_call`, `not_joined_threads`, `rapid_threads` | one binary each | `preload` only, labelled `itest` |
| `pvalloc_zero` | `itest_pvalloc_zero.cpp` | `preload`, `guard` |
| `fork_handlers` | `itest_fork_handlers.cpp` | `preload` only, without the proto writer |
| `fork_handlers_early` | `itest_fork_handlers_early.cpp` | `preload` only, without the proto writer |
| `exit_order` | `itest_exit_order.cpp` | `preload` and `guard`, each returning from `main` and calling `exit()` |
| `fork_busy` | `itest_fork_busy.cpp` | `preload` only, with one profile per exec'd child |
| `dlopen_threads` | `itest_dlopen_threads.cpp` | `preload`, `guard` |
| `tls_plugin` | `itest_tls_plugin.cpp` | `preload`, `guard` |
| `realloc_threads` | `itest_realloc_threads.cpp` | `preload`, `guard` |
| `selfcheck` | `itest_selfcheck.cpp` | the controls below |

The contract suite provides the plain-glibc baseline.
`libc_allocators` has no `mmap` variant on purpose: with the tunables, every neighbour block past 4096 bytes becomes an isolated mapping that no libc allocation can touch, so the damage the workload looks for cannot be seen there at all.
`threads_handoff` has no `mmap` variant because every block of that workload stays far below the tunable's threshold, so the isolated-mapping paths would never be reached.
`tcache0` is registered where it earns its place: `libc_allocators`, `threads_handoff` and `dlopen` use it because glibc then really fills freed memory (it skips the fill for chunks of up to about 1 KiB that go to the tcache), so a libc call or a cross-thread release that keeps reading a released buffer is seen there.

These shared workloads take profiler-specific input or have additional profiler checks.

- **`itest_alloc_sizes_profiler.cpp`** — the part of the allocation-size workload that was measured to hold for glibc and MemHawk and for neither jemalloc nor heaptrack: its `.preinit_array` section, which checks the overflow arithmetic of the pre-init path on the way; the overflowing `valloc` and `pvalloc`, which must fail with `ENOMEM` (jemalloc serves `pvalloc(SIZE_MAX)` with a small block and returns null without touching `errno` for the other two); the full `posix_memalign` overflow check, whose `errno` half is MemHawk's own; and the two rejections caused by the width of the profiler's 32-bit offset field — an alignment of 2^32 must fail, which glibc 2.44 would happily serve.
  The shared body keeps the checks that hold for every allocator.
- **`fork_cases`** — `check_fork_profiles.cmake` creates a fresh directory per run with separate paths for the parent's profile and the children's profiles. The script keeps profiles from failed runs. The workload compares the original prefix of the parent's profile before and after the first three cases. It requires startup frames from the shells launched by `system` and `popen`, which may exit via `_exit()`. It requires a later snapshot from the exec'd test binary, identified by the filename that uses the parent's `argv[0]`.
  The profiler registers its atfork handlers before `main`. The test's later handlers run before the profiler takes its locks in `prepare` and after it releases them in `parent` and `child`.
- **`fork_handlers_early`** — registers the workload from the executable's preinit array. The earlier registration makes its prepare allocation run while MemHawk holds its fork locks on the affected builds. The child checks inherited data and uses `_exit()`. The glibc and jemalloc runs use the same workload through the contract suite.
- **`fork_busy`** — uses the same script and requires one `memhawk_exe_<pid>_protobuf.binpb` with a post-startup snapshot per exec'd child. Children that call `exit()` without exec exercise profiler shutdown after fork with no tracking worker.
- **`pvalloc_zero`** — the same body as the contract suite's, registered here under `preload` and `guard`: the profiler must page-align `pvalloc(0)` too, with the same 64 small blocks live that make jemalloc fail the case.
- **`itest_cpp_new_handler`** — the new-handler case of the `cpp_new_delete` workload (`--new-handler`): an impossible request through each of the eight `operator new` forms with a handler installed that counts its calls and throws `std::bad_alloc`.
  Every form must call the handler exactly once; the four throwing forms must throw `std::bad_alloc` and the four nothrow forms must return null.
  The case does not cover a handler that returns so that the retry can succeed, or one that throws another exception type.
  `contract_cpp_new_handler` runs the same case in the contract suite, without the profiler.
  Registered in `preload` only.

Profiler-specific workloads also cover initialization, symbol bindings and recorded profiles.

- **`itest_preinit_alloc`** — the pre-init path and the hand-over: a function in `.preinit_array` allocates with `malloc`, `calloc`, `aligned_alloc`, `posix_memalign`, `valloc` and `pvalloc` before the profiler's constructor runs, so every block takes the profiler's `mmap` fallback and carries the `InvalidTraceId` marker.
  After initialization the test registers the blocks with `TrackPreserve`, checks pattern, alignment and header (the offset is the value the block's family fixes — 16, or the alignment), reads `malloc_usable_size`, grows and shrinks them (the first `realloc` hands each block over to the tracked path, the second is an ordinary tracked-to-tracked one), interleaves them with fresh tracked blocks, and frees the one untouched block still carrying the marker.
  Runs in `preload`, `tcache0` and `guard` (a without-profiler run has no header to verify, and in `excluded` the handed-over block would carry no trace id).
- **`itest_glibc_bindings`** — what the executable binds to: every public allocator and loader reference, and the runtime lookups of the compatibility names, must resolve inside the MemHawk DSO — each address is checked with `dladdr` against the base of the malloc provider the process actually runs under.
  It then allocates through `__libc_calloc`, grows the block through public `realloc` and releases it through `__libc_free`, and the ledger checks zero initialization, the preserved bytes and the profiler's header across that hand-off.
  It also pins MemHawk's `realloc(p, 0)` to return null; the shared contract workload accepts either outcome, so the two suites assert the two halves of that contract between them.
  Runs in `preload`, `excluded` and `guard`, plus the wrong-provider control: a preload run that hands the provider check a real glibc address on purpose, and passes only on the `FAIL itest_glibc_bindings: calloc resolved outside the malloc provider` line it then prints.
- **`itest_profile_record`** — what the profiler writes about four blocks, read back from its text summary: the workload allocates a retained 1 MiB block, hands a 2 MiB block to another thread to free, and grows a 3 MiB block to 4 MiB, then prints the four trace ids.
  The registration — a CMake script, `check_profile_record.cmake` — runs the preloaded child in a fresh directory of its own, requires the four distinct ids on stdout, and reads the final summary: the external `ByTotalCount` rows of the four traces must show exactly 1 MiB live for the retained block, zero live blocks for the cross-thread free and for the original realloc block, exactly 4 MiB live for the grown one, and one allocation per row.
  The per-trace checks exclude the profiler's incidental runtime allocations from the expected counts.
- **`itest_profile_proto_handoff`, `itest_profile_proto_batch`** — the checker binary reads the framed, Zstd-compressed messages using the generated protobuf types. It compares each workload trace's live bytes, live allocations, live overhead, lifetime allocation count and lifetime allocated bytes with the expected values. In every snapshot it compares the reconstructed sum of all traces with the process totals.
  The handoff scenario records the `itest_profile_record` workload; the batch scenario records `profile/itest_profile_batch.cpp`, whose four allocations of 19, 257, 4099 and 8197 bytes at one call site must share one trace id, then partial-frees them, fails an oversized `realloc` on the first, retains a `posix_memalign(256, 513)` block, and releases a `calloc` block through `realloc(p, 0)` — the outcome the binding test pins, exercised here for its accounting.
  Both registrations run the workload through `profile/check_profile_proto.cmake`, which gives the run a directory of its own and removes it afterwards.
- **`itest_profile_proto_sampling`** — runs `profile/itest_profile_sampling.cpp` at an interval of 32 bytes. It makes 2048 allocations of 0 or 24 bytes, each followed by a deliberately failing `realloc` and a successful one. Every fourth replacement stays live, and a second thread frees the rest.
  The workload checks every block header, requires a sampled zero-byte request and all four transitions between skipped and sampled, and accepts 639 to 815 sampled requests out of 1365 requests of 24 bytes. The bounds are nearly five standard deviations from the expected count of 728.
  It then prints a ledger of the weights it expects for the blocks the profiler did select, and the checker requires each trace's five counters to match exactly: the ledger keeps the weights in units of 1 / 512 like the profiler, whose scale the registration pins, and rounds them the same way.
  The profiler rounds each count per trace and rounds the process total independently. The checker allows half a unit per trace, rounded down, for each of the two scaled count fields. It compares the three byte fields exactly.
- **`itest_profile_proto_thread_churn`** — runs the shared `thread_churn` workload (`contract/workloads/thread_churn.cpp`), which lowers the soft descriptor limit to 64 before 200 threads come and go one after the other, each allocating 256 blocks of 64 bytes at one call site. It requires that at least half the limit is free before the first thread and that at most 4 more descriptors are open at the end than before.
  The first block of the first thread stays live. The profiler-aware main prints its trace id with the ledger of that trace — 51,200 allocations of 64 bytes and one live block — and the checker requires the trace's five counters in the final snapshot to match exactly.
  A thread that cannot unwind, because the unwinder ran out of descriptors, gets no trace: its allocations are recorded under trace id 0, and the count of the workload's trace falls. The libunwind v1.10.0-rc1 release kept two descriptors for every thread that had exited; under this limit it lost the trace after 29 threads, with 7,424 of the 51,200 allocations recorded and the other 43,776 under trace id 0.
- **`itest_profile_fork_child`** — with the text writer enabled, checks that a child that forks without exec leaves no separate profile. The parent allocates one 1 MiB block and forks.
  The child allocates a block of its own, resizes and frees it, frees the block it inherited from the parent, and leaves through `exit()`, which runs the profiler's shutdown in the child. The parent requires that its own block is untouched. Whether the child tracks its blocks is not asserted.
  The script `profile/check_profile_fork_child.cmake` requires the parent's PID and trace id and the child's PID on stdout, that the run directory holds no file of the child's, and that the last dump of the parent's summary shows the parent's block live exactly once.
- **`itest_linked_binary`** — runs the shared allocation contract workload with the profiler linked into the binary.
  The constructor order differs: the C++ runtime's constructors run before the profiler's, so their allocations take the pre-init path.
  Runs in `linked` only — a preloaded guard library would come first in the search order and take over the binary's `malloc`.

## Controls

Ten registrations exist to prove the judges, the mode guard, the provider check and the core dump policy, not the profiler: each one commits a mistake, or checks that an instrument is switched on, and passes only when the suite notices.
Eight of the ten exercise intentional failures. Four require the check's `FAIL ...` line and exit 1. Four require the fork judge's `judge: ...` line and exit 0 after the child fails in the expected way.
The other two pass with exit status 0 while their instrument works.
A red control is therefore not a finding about the profiler: it is a broken judge, or a profiler that let the mistake through.

- `itest_selfcheck_pattern` (`preload`) — flips one byte of a tracked block.
  It passes when the ledger exits 1 and prints `FAIL itest_selfcheck: pattern`.
- `itest_selfcheck_perturb` (`preload`) — the positive control for `MALLOC_PERTURB_`: every byte of a fresh 5000-byte block must be `0x5A` (165 xor 255).
  It passes with exit status 0 while its instrument works, and turns red when the byte fill is missing.
- `itest_selfcheck_core_limit` (`preload`) — the core dump policy of `itest::Init()` with the profiler loaded: the soft core dump limit is 0 after `Init`, and `ITEST_CORE_DUMPS=1` keeps the limit of the parent.
  It passes only on `selfcheck: core dump limit is 0`; see "Core dumps" in `../README.md`.
- `itest_selfcheck_header` (`preload`) — flips one byte of a tracked block's header `size` field, which the block's pattern never covers.
  It passes only on the `FAIL itest_selfcheck: the header size does not match` line: the proof that the profiler layer's per-block check is in use, not compiled out or skipped.
- `itest_mode_mismatch` (`preload`) — the contract workload with the profiler preloaded but registered as `baseline` (the `ENV` entry comes after `ITEST_MODE` and overrides it).
  The process does not look like the mode it declares, so the workload must stop at its mode check; it passes only on the `FAIL itest_alloc_contract: expected mode` line.
- `itest_glibc_bindings_wrong_provider` (`preload`) — the binding check with a real glibc address handed to its provider check on purpose; it passes only on the `FAIL itest_glibc_bindings: calloc resolved outside the malloc provider` line.
- `itest_selfcheck_overflow_guard` (`guard`) — writes 64 bytes past a 40-byte block; the guard page must kill the child with `SIGSEGV` (11). The child writes one line to its stderr right before that write, and the judge requires it: the same signal from the step before does not pass.
- `itest_selfcheck_use_after_free_guard` (`guard`) — writes to a block after `free`; the guard has unmapped it, so the write must kill the child with `SIGSEGV` (11), again after the line the child writes right before the write.
- `itest_selfcheck_foreign_free_guard` (`guard`) — frees a block that the untouched glibc allocator handed out; the guard must abort the child with `SIGABRT` (6) after its own line, `itest_guardalloc: free of a pointer that was not allocated here 0x...`.
- `itest_selfcheck_double_free` (`preload`) frees a block twice with MemHawk loaded. The judge checks for `SIGABRT` (6), the signal expected by the plain glibc contract control.

### How a crashing control is judged

The last four run the faulting operation in a fork child so the parent can check its signal (`JudgeMistake` in `contract/workloads/selfcheck.cpp`).
The child commits the mistake with its stderr on a pipe and a 10-second alarm armed, and leaves normally if nothing stopped it.
The parent waits for the child, reads its stderr to the end, and judges: only when the child died from the expected signal — and, for the foreign free, its stderr holds the guard's diagnostic — does the parent print its one line, `judge: <case>: the child died from signal N`, and return 0.
The control requires both exit status 0 and the judge's diagnostic at the start of the output. A failure reports the unexpected status and the workload output.

- a child that returns from the mistake: `judge: overflow: the child exited with status 0; it was to die from signal 11; its stderr: nothing`;
- a death from another signal — a hang in the child ends on its alarm: `judge: overflow: the child died from signal 14, not from the expected 11`;
- a missing diagnostic: `judge: foreign free: the child died from the expected signal 6, but its stderr does not hold "itest_guardalloc: ..."; its stderr: <the child's first line>`;
- a setup error (`pipe2`, `fork`, `waitpid`, `read`), each with its errno;
- a guard that is missing: the binary then stops at its mode check with `FAIL itest_selfcheck: expected mode guard, got preload` and exit 1, before it forks, and no `judge:` line is printed.

So a guard that is missing, a guard that lets the mistake through, and a crash of another kind all turn the control red.

The selfcheck is split across the two suites: the cases `pattern`, `perturb`, `double_free` and `core_limit` are one shared workload (`contract/workloads/selfcheck.cpp`), registered here under the names above and in `contract/` under plain glibc only, where the same cases prove the neutral ledger, the perturb fill, glibc's double-free abort and the core dump limit of `Init` without a profiler in the process.
The guard cases and the `header` control exist only here.
A guard case run by hand under a plain preload stops at its mode check — `expected mode guard` — before it forks; an unknown case name in this binary meets the mode check before the unknown-case message.

## Interposed symbols: where each is exercised

`source/memhawk/src/overrides-libc.h` lists every symbol `libmemhawk.so` defines.
The tables say which test and which case reaches each one.
They were derived from the sources and, for the C++ forms, from a run under gdb that recorded which test function is on the stack each time the profiler's form is hit: the optimizer picks the sized or the aligned `delete` for a typed `delete` expression, so the source alone does not settle which form a case calls.
"Direct" means the case calls the form through a `volatile` function pointer to that overload.
The workload bodies are shared with `contract/`, so the same cases run there against whatever allocator is loaded — but the forms resolve to the profiler's only in this suite.

### The twenty C++ forms

All in the `cpp_new_delete` workload.

| Form | Case that calls it |
| --- | --- |
| `operator new(size_t)` | `CheckSingleAndArrayNewCase` (`new Bytes57`), `CheckThrowingNewCase` (`new Throws`), `CheckSizedDeleteCase`, `CheckStdFunctionAndExceptionsCase` (the standard library's own allocations), `CheckDirectFormsCase` (direct: an impossible size throws `std::bad_alloc`) |
| `operator new(size_t, nothrow)` | `CheckDirectFormsCase` (direct: null for an impossible size) |
| `operator new(size_t, align_val_t)` | `CheckAlignedNewCase` (`new A64`), `CheckDirectFormsCase` (direct: an impossible size throws `std::bad_alloc`) |
| `operator new(size_t, align_val_t, nothrow)` | `CheckDirectFormsCase` (direct: null for an impossible size) |
| `operator new[](size_t)` | `CheckArrayNewCase`, `CheckSingleAndArrayNewCase`, `CheckGuardedArrayNewCase`, `CheckBadAllocCase` (direct: an impossible size throws `std::bad_alloc`), `CheckDirectFormsCase` |
| `operator new[](size_t, nothrow)` | `CheckNothrowHugeNewCase` (direct: null for an impossible size) |
| `operator new[](size_t, align_val_t)` | `CheckAlignedNewCase` (`new A64[5]`), `CheckDirectFormsCase` (`new A64[3]`) |
| `operator new[](size_t, align_val_t, nothrow)` | `CheckNothrowHugeNewCase` (direct: null for an impossible size) |
| `operator delete(void*)` | `CheckDirectFormsCase` (direct), `CheckThrowingNewCase`, `CheckStdFunctionAndExceptionsCase` |
| `operator delete(void*, size_t)` | `CheckSingleAndArrayNewCase` (`delete` of a `Bytes57`), `CheckSizedDeleteCase` (direct), `CheckThrowingNewCase` |
| `operator delete(void*, nothrow)` | `CheckDirectFormsCase` (direct) |
| `operator delete(void*, align_val_t)` | `CheckDirectFormsCase` (direct) |
| `operator delete(void*, align_val_t, nothrow)` | `CheckDirectFormsCase` (direct) |
| `operator delete(void*, size_t, align_val_t)` | `CheckAlignedNewCase` (`delete` of an `A64`), `CheckDirectFormsCase` (direct) |
| `operator delete[](void*)` | `CheckArrayNewCase`, `CheckSingleAndArrayNewCase`, `CheckDirectFormsCase` (direct) |
| `operator delete[](void*, size_t)` | `CheckGuardedArrayNewCase` (`delete[]` of a `Guarded[25]`) |
| `operator delete[](void*, nothrow)` | `CheckDirectFormsCase` (direct) |
| `operator delete[](void*, align_val_t)` | `CheckAlignedNewCase` (`delete[]` of an `A64[5]`) |
| `operator delete[](void*, align_val_t, nothrow)` | `CheckDirectFormsCase` (direct) |
| `operator delete[](void*, size_t, align_val_t)` | `CheckDirectFormsCase` (direct) |

`itest_cpp_new_handler` reaches the failure path of the eight `operator new` forms of this table: with a handler installed, each form must call it once before it throws `std::bad_alloc` or returns null. The cases in the table run with no handler installed.

The nine direct forms are the nine that no `new`-expression reaches at this project's `-O3 -flto`.
The undefined symbols of the built `itest_cpp_new_delete` are exactly these twenty, which is the proof that the binary references every form:

```sh
readelf -W --dyn-syms out/build/ReleaseWithTests/tests/integration/memhawk/itest_cpp_new_delete \
  | grep ' UND ' | grep -oE '_Z(n[wm]|dl|na|da)[A-Za-z0-9_]*' | sort -u | c++filt
```

### The C family

| Symbol | Test and case |
| --- | --- |
| `malloc` | `itest_alloc_contract`: `CheckSizesCase` (23 sizes and two `malloc(0)`), `CheckReallocCase`, `CheckMiscCase`; `itest_preinit_alloc` (`.preinit_array`: `malloc(100)`, `malloc(140)`) |
| `free` | `itest_alloc_contract`: every case frees its blocks again; `CheckMiscCase` also `free(NULL)` |
| `calloc` | `itest_alloc_contract`: `CheckCallocCase` (`(0, 0)`, `(0, 8)`, `(8, 0)`, `(300, 37)` and an overflow); `itest_preinit_alloc` (`.preinit_array`: `calloc(9, 13)`) |
| `realloc` | `itest_alloc_contract`: `CheckReallocCase` (the size chain, an overflow, a null pointer, size 0); `itest_preinit_alloc` (the hand-over of a pre-init block); `itest_aligned_realloc` |
| `aligned_alloc` | `itest_alloc_contract`: `CheckAlignedCase` (ten alignments, five sizes) and `CheckRejectionsCase`; `CheckMiscCase` (the block for `free_aligned_sized`); `itest_preinit_alloc` (`.preinit_array`: `aligned_alloc(4096, 300)`); `itest_aligned_realloc` |
| `posix_memalign` | `itest_alloc_contract`: `CheckAlignedCase` and `CheckRejectionsCase`; `itest_preinit_alloc` (`.preinit_array`: `posix_memalign(64, 200)`) |
| `memalign` | `itest_alloc_contract`: `CheckAlignedCase` (`memalign(4096, 100)`) |
| `valloc` | `itest_alloc_contract`: `CheckAlignedCase`; `itest_preinit_alloc` (`.preinit_array`: `valloc(5000)`) |
| `pvalloc` | `itest_alloc_contract`: `CheckAlignedCase`; `itest_pvalloc_zero`; `itest_preinit_alloc` (`.preinit_array`: `pvalloc(5000)`) |
| `free_sized` | `itest_alloc_contract`: `CheckMiscCase`, through the name looked up in the running process |
| `free_aligned_sized` | `itest_alloc_contract`: `CheckMiscCase`, through the name looked up in the running process |
| `malloc_usable_size` | `itest_alloc_contract`: `CheckMiscCase` (`NULL` and a live block) and `CheckAlignedCase` (the `pvalloc` blocks); `itest_pvalloc_zero`; `itest_preinit_alloc` (a pre-init block) |

`itest_alloc_sizes` drives `malloc`, `calloc`, `realloc`, `aligned_alloc`, `valloc`, `pvalloc` and `posix_memalign` again with oversized requests, on the pre-init path as well as after initialization — its shared body holds for every allocator, and `itest_alloc_sizes_profiler.cpp` adds the checks that hold for glibc and MemHawk alone.

### The two loader functions

| Symbol | Test and case |
| --- | --- |
| `dlopen` | `itest_dlopen` (`main`): the plugin (`RTLD_NOW`), a second load of the same file, `dlopen(NULL, RTLD_NOW)`, a nonexistent path and the bad plugin — the last two must fail |
| `dlclose` | `itest_dlopen` (`main`): the two closes of the plugin; the last one runs the plugin's destructor inside the loader |

### Aliases

`overrides-libc.h` also defines `__libc_malloc`, `__libc_free`, `__libc_realloc`, `__libc_calloc`, `__libc_memalign`, `__libc_valloc`, `__posix_memalign` and `cfree`.
Each is an alias of a function in the tables above and resolves to the same code.
No workload calls them by that name: `itest_glibc_bindings` looks them up by name to check what they resolve to, and that test is described with the workloads above.

## Deliberately not asserted

- `memalign` with an alignment of 0 or not a power of two — today's behaviour is a known deviation.
- The alignment of a block after a `realloc` that moved it — plain glibc loses the extended alignment too; only 16-byte alignment is asserted after any `realloc`.

## Known defects

| Registration | Result |
| --- | --- |
| `itest_profile_plugin_trace_unloaded` | Failed because the emitted trace lost the plugin frame after unload. `itest_profile_plugin_trace_loaded` passed. |
| `itest_selfcheck_double_free` | Can report `SIGSEGV` where the plain glibc control reports `SIGABRT`. |

## Other limits

- `itest_dl_iter_phdr` passed in the default `ReleaseWithTests` build. It has deadlocked in builds with `MEMHAWK_SELF_PROFILING` enabled.
- The shared workload resolves MemHawk's sized-free functions at runtime. The `reallocarray` coverage depends on how the host glibc routes the call to `realloc`.

## Practical notes

### Running a workload by hand

A workload run from the shell does not get the environment its ctest registration provides:

- `ITEST_MODE` — the binary asserts its mode and fails immediately when the variable is missing;
- `MEMHAWK_OPTS` — the logging settings and the output file name of the profile writer;
- `MALLOC_PERTURB_=165`;
- `GLIBC_TUNABLES` — set only by the `tcache0` and `mmap` variants, with one of the two values `glibc.malloc.tcache_count=0` or `glibc.malloc.mmap_threshold=4096:glibc.malloc.trim_threshold=8192`;
- for the dlopen workload, `ITEST_PLUGIN` and `ITEST_PLUGIN_BAD`;
- for the fork workloads, create an empty `ITEST_CHILD_OUT` for each run and set `ITEST_CHILD_MEMHAWK_OPTS` with that directory as `logging.log_dir`. Omit the child's filename so it uses the PID-based default. For `fork_cases`, set `ITEST_PROFILE` to the parent's profile path outside the child directory, matching the filename in the parent's `MEMHAWK_OPTS`.

With the profiler preloaded and no `MEMHAWK_OPTS`, the profiler writes a profile file into the current directory.
A hand run keeps its profile under the build tree, where the registrations put theirs:

```sh
cmake -E env \
  LD_PRELOAD=out/build/ReleaseWithTests/source/memhawk/libmemhawk.so \
  MALLOC_PERTURB_=165 \
  ITEST_MODE=preload \
  MEMHAWK_OPTS='logging.log_level=5:logging.main_log=false:memhawk.writers.proto_writer.filename=out/build/ReleaseWithTests/tests/integration/output/itest_alloc_contract.binpb' \
  out/build/ReleaseWithTests/tests/integration/memhawk/itest_alloc_contract
```

Never run a workload under heaptrack with the repository or the build tree as the working directory: its preload library drops a `heaptrack.<pid>` dump into the working directory at exit (the contract suite's wrapper exists for that reason).

### clang-tidy on a header

Listing a header as an input file fails in this repository.
Check a header through a `.cpp` that includes it instead, with `-header-filter` naming the header — from the repository root, one `.cpp` at a time:

```sh
clang-tidy -p out/build/ReleaseWithTests --quiet \
  -header-filter='tests/integration/.*\.h' \
  tests/integration/memhawk/itest_alloc_contract.cpp
```

The filter names every header of the suite, so one run covers `itest_support.h` through any workload that includes it.
