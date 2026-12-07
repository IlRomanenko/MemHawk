# `tests/integration/` — LD_PRELOAD integration tests for libmemhawk

> AI assisted folder

MemHawk ships as `libmemhawk.so` and is loaded into a process with `LD_PRELOAD`.
The GoogleTest suite covers the profiler's internals: config validation, logging, the writers, the tracking structures.
What no unit test can reach is the interception layer — the allocator and C++ `new`/`delete` entry points the profiler replaces, the 16-byte header it keeps in front of every block, the `mmap` fallback that serves allocations made before the profiler's constructor has run, and the loader hooks around `dlopen`/`dlclose`.
This directory holds the tests for that layer, in two suites:

- **`memhawk/`** — the profiler-specific suite: the run modes, the header checks, the guard allocator, the pre-init path, the linked binary, the controls.
  Its CTest entries run the profiler-aware binaries and are labelled `itest`.
- **`contract/`** — the allocator-agnostic suite: the allocation contract, the libc functions that allocate, threads, fork, exec, spawn.
  Its binaries know nothing about MemHawk. The CTest entries cover glibc, jemalloc, and Heaptrack and are labelled `contract`.

## Which suite a test belongs to

The rule is the assertion, not the workload: **does the check hold for every correct allocator, or only for this profiler?**
A check of the C allocation contract, of errno, of content preservation — anything a correct allocator must honour — belongs to `contract/`, where another allocator can fail it.
A check that reads the profiler's header, needs a trace id, needs the guard allocator or asserts a run mode belongs to `memhawk/`, where the profiler is always loaded.

The two suites share the workload code, so no workload exists twice and the two copies cannot drift (see [The shared workloads](#the-shared-workloads)).

Keep regressions registered and record known failures next to their registrations. Use `mark_known_defect()` to label the affected tests. They run by default. Negative controls require both the expected status and the expected diagnostic. The allocator-neutral harness checks which library supplies `malloc` when a registration declares an expected provider.

## Layout

```text
tests/integration/
  CMakeLists.txt            the registration helpers, shared by both suites; adds the two subdirectories
  contract/                 allocator-agnostic suite
    CMakeLists.txt
    itest_support.h         the neutral support: failure helpers and the ledger, with two extension hooks
    run_under_heaptrack.sh  gives a heaptrack run a directory of its own and removes it afterwards
    contract_<name>.cpp     one thin main per shared workload, for the neutral build
    workloads/              the shared workload sources: one .h and one .cpp per workload, no main,
                            plus the plugin and helper-library sources, the stress workloads' neighbours.h,
                            and child_profiles.h for the workloads that check their children's profiles
    README.md
  memhawk/                  profiler-specific suite
    CMakeLists.txt
    itest_support.h         the profiler layer: defines the hooks, then includes the neutral header
    itest_<name>.cpp        one thin main per shared workload, for the profiler-aware build
    itest_alloc_sizes_profiler.h, .cpp   profiler-only additions to the allocation-size workload
    itest_guardalloc.cpp    the guard allocator (libitest_guardalloc.so)
    itest_glibc_bindings.cpp, itest_preinit_alloc.cpp,
    itest_profile_record.cpp   the profiler-only workloads, with no shared body
    check_profile_record.cmake  the script the profile_record registration runs
    check_fork_profiles.cmake   gives each fork test run its own profile directory
    profile/                the recorded-profile workloads with their CMake checker and checker binary
    README.md
```

## The shared workloads

Each workload has one source, `contract/workloads/<name>.cpp`, that exports one function and has no `main`.
It is compiled twice: once against the neutral support header of `contract/`, once against the profiler layer of `memhawk/`, and each build gets its own thin `main`:

```cpp
// contract/contract_cpp_new_delete.cpp: the neutral build
#include "itest_support.h"
#include "workloads/cpp_new_delete.h"

#include <string_view>

int main(int argc, char** argv)
{
    itest::Init("contract_cpp_new_delete");
    if (argc == 2 && std::string_view(argv[1]) == "--new-handler")
    {
        return itest::workload::RunCppNewHandler();
    }
    return itest::workload::RunCppNewDelete();
}
```

```cpp
// memhawk/itest_cpp_new_delete.cpp: the profiler-aware build
#include "../contract/workloads/cpp_new_delete.h"
#include "itest_support.h"

#include <string_view>

int main(int argc, char** argv)
{
    itest::Init("itest_cpp_new_delete");
    // one binary, every matrix mode: the registration declares the mode in the
    // environment, CheckMode verifies that the process matches it
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    if (argc == 2 && std::string_view(argv[1]) == "--new-handler")
    {
        return itest::workload::RunCppNewHandler();
    }
    return itest::workload::RunCppNewDelete();
}
```

Which support header a workload body sees is decided by the include path of the suite that compiles it.
A shared body calls only the neutral ledger and asserts only what every correct allocator must honour. The selfcheck body is the exception: its `perturb` and `double_free` cases assert glibc's own behaviour and its `core_limit` case the limit that `Init` sets, so `contract/` registers them under plain glibc only (see `contract/README.md`). A body must not call anything from the profiler layer.

The neutral header calls two hooks, and defines them as no-ops unless the suite defined them before including it — that is how `memhawk/itest_support.h` adds the profiler's header checks to the same ledger without a second copy of it.
The hooks, the ledger and the profiler layer are described in `contract/README.md` and `memhawk/README.md`.

Twenty-three workloads are shared: `alloc_contract`, `alloc_sizes`, `aligned_realloc`, `cpp_new_delete`, `libc_allocators`, `pvalloc_zero`, `dlopen`, `dlopen_threads`, `threads_handoff`, `fork_cases`, `fork_process`, `fork_busy`, `fork_handlers`, `fork_handlers_early`, `exit_order`, `dl_iter_phdr`, `exit_call`, `not_joined_threads`, `rapid_threads`, `tls_plugin`, `realloc_threads`, `thread_churn` and `selfcheck`.
`memhawk/` adds the glibc binding check, the pre-init path, the bootstrap `realloc(p, 0)` check, the recorded profiles (text and protobuf, with and without sampling, and the thread churn under its descriptor limit), the guard cases and `header` control of the selfcheck, and the linked binary, which runs the shared contract workload with the profiler linked in rather than preloaded.

## Running

```sh
cmake --preset ReleaseWithTests && cmake --build out/build/ReleaseWithTests
ctest --test-dir out/build/ReleaseWithTests -R "^(itest|contract)_" --output-on-failure
```

The default timeout is 30 seconds, or 300 seconds in an ASan or TSan build, where process start-up is much slower. `itest_fork_handlers_early` has a five-second timeout.

The shared GitHub Actions workflow disables known defects and skips the external provider matrix. CTest lists known defects as `Not Run (Disabled)` and omits the jemalloc and Heaptrack contract variants. To reproduce that configuration locally:

```sh
cmake --preset ReleaseWithTests -DMEMHAWK_SKIP_KNOWN_DEFECTS=ON -DMEMHAWK_SKIP_EXTERNAL_ITESTS=ON
cmake --build out/build/ReleaseWithTests
ctest --test-dir out/build/ReleaseWithTests -L '^(contract|itest)$' --output-on-failure
```

Both options default to OFF. The local build registers the external variants when their preload libraries are installed. Bytehound runs through the [performance campaign runner](../perf/README.md).

To re-enable and run the known cases separately:

```sh
cmake --preset ReleaseWithTests -DMEMHAWK_SKIP_KNOWN_DEFECTS=OFF
ctest --test-dir out/build/ReleaseWithTests -L '^known-defect$' --output-on-failure
```

One suite:

```sh
ctest --test-dir out/build/ReleaseWithTests -R "^itest_"
ctest --test-dir out/build/ReleaseWithTests -R "^contract_"
```

One label:

```sh
ctest --test-dir out/build/ReleaseWithTests -L guard
```

One test:

```sh
ctest --test-dir out/build/ReleaseWithTests -R "^itest_alloc_contract_guard$" --output-on-failure
```

### ASan and TSan builds

The `SanitizeAsan` and `SanitizeTsan` presets link the sanitizer runtime into every test executable. The runtime defines `malloc` in the executable and serves every allocation from its own allocator, so no preloaded library can replace it: a registration that loads the profiler would crash in the loader. In such a build:

- The contract registrations run against the runtime's allocator and expect `ITEST_EXPECT_ALLOCATOR=sanitizer`.
- Every registration that loads the profiler keeps its name and labels, and is listed as disabled with the label `sanitizer-no-preload`.
- Cases that cannot pass under the sanitizer runtimes' allocator carry `skip-under-sanitizers` and are listed as disabled.
- The jemalloc and Heaptrack variants are not registered.
- An oversized allocation request returns null, as under glibc, through `allocator_may_return_null=1` in `ASAN_OPTIONS` or `TSAN_OPTIONS`.
- Every registration carries `TIMEOUT 300`. `contract_fork_busy` forks 200 children: 68 s under TSan, 16 s under ASan, under a second in a plain build.

```sh
cmake --preset SanitizeTsan && cmake --build out/build/SanitizeTsan
ctest --test-dir out/build/SanitizeTsan -L '^contract$' --output-on-failure
```

The workloads are compiled with the sanitizer, so this configuration checks the workloads and their ledger for memory errors and data races. ThreadSanitizer does not see the lock of the dynamic loader, so `contract_dlopen_threads` runs with the suppressions of `contract/tsan_reusable_plugin.supp`.

### Core dumps

By default, `itest::Init()` lowers the soft `RLIMIT_CORE` to 0 and preserves the hard limit. Forked and exec'd children inherit that limit. Failures before `Init()` follow the inherited limit and the host's core dump policy.

To debug a crash with a core, keep the limit of the shell for one run; nothing has to be rebuilt:

```sh
ITEST_CORE_DUMPS=1 ctest --test-dir out/build/ReleaseWithTests -R "^itest_fork_cases$" --output-on-failure
```

`ITEST_CORE_DUMPS` takes `0` (the default) or `1`; any other value fails the test before its case runs. The `selfcheck_core_limit` controls verify the limit, and they unset the variable for their own run, so they stay green when the whole suite runs with it set. They require that `Init` left the hard limit as it found it and lowered the soft one. When the shell's own limit is already 0 they say nothing about the lowering, and when the hard limit is 0 as well (a shell after `ulimit -c 0`, which lowers both) they cannot try the two settings either.

### Labels

| Label | What carries it |
| --- | --- |
| `itest` | MemHawk-specific registrations |
| `contract` | Allocator-neutral registrations |
| `preload`, `guard`, `excluded`, `linked` | MemHawk run modes |
| `jemalloc`, `heaptrack` | Optional allocator contract registrations |
| `known-defect` | Registered cases with a documented failure or timeout |
| `sanitizer-no-preload` | Profiler registrations of an ASan or TSan build, listed and disabled |
| `skip-under-sanitizers` | Cases that the ASan and TSan runtimes' allocator cannot serve; listed and disabled in those builds |

Use `ctest -N -L <label>` to list the registrations available in the configured build.

## Reading more

- `contract/README.md` — the three allocators, what each registration does not see, the wrapper, the ledger, the workload bodies.
- `memhawk/README.md` — the run modes, the three judges, the interposed-symbol tables, the controls, the profiler-only workloads.
