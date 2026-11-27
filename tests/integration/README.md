# `tests/integration/` — LD_PRELOAD integration tests for libmemhawk

MemHawk ships as `libmemhawk.so` and is loaded into a process with `LD_PRELOAD`.
The GoogleTest suite covers the profiler's internals: config validation, logging, the writers, the tracking structures.
What no unit test can reach is the interception layer — the allocator and C++ `new`/`delete` entry points the profiler replaces, the 16-byte header it keeps in front of every block, the `mmap` fallback that serves allocations made before the profiler's constructor has run, and the loader hooks around `dlopen`/`dlclose`.
This directory holds the tests for that layer, in two suites:

- **`memhawk/`** — the profiler-specific suite: the run modes, the header checks, the guard allocator, the pre-init path, the linked binary, the controls.
  Its 47 ctest entries run the profiler-aware binaries and are labelled `itest`.
- **`contract/`** — the allocator-agnostic suite: the allocation contract, the libc functions that allocate, threads, fork, exec, spawn.
  Its binaries know nothing about MemHawk; its 43 entries pass under plain glibc, under jemalloc and under heaptrack, and are labelled `contract`.

## Which suite a test belongs to

The rule is the assertion, not the workload: **does the check hold for every correct allocator, or only for this profiler?**
A check of the C allocation contract, of errno, of content preservation — anything a correct allocator must honour — belongs to `contract/`, where another allocator can fail it.
A check that reads the profiler's header, needs a trace id, needs the guard allocator or asserts a run mode belongs to `memhawk/`, where the profiler is always loaded.

The two suites share the workload code, so no workload exists twice and the two copies cannot drift (see [The shared workloads](#the-shared-workloads)).

A workload that fails under another allocator is never patched away: either it depended on something specific to glibc or to MemHawk and is corrected, or the other allocator behaves differently and that is recorded next to its registration.
The two skips `contract/` has today (see `contract/README.md`) are that record.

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
                            plus the two plugin sources and the stress workloads' neighbours.h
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

int main()
{
    itest::Init("contract_cpp_new_delete");
    return itest::workload::RunCppNewDelete();
}
```

```cpp
// memhawk/itest_cpp_new_delete.cpp: the profiler-aware build
#include "itest_support.h"
#include "../contract/workloads/cpp_new_delete.h"

int main()
{
    itest::Init("itest_cpp_new_delete");
    // one binary, every matrix mode: the registration declares the mode in the
    // environment, CheckMode verifies that the process matches it
    itest::CheckMode(itest::ModeFromEnv(itest::Mode::Preload));
    return itest::workload::RunCppNewDelete();
}
```

Which support header a workload body sees is decided by the include path of the suite that compiles it.
A shared body calls only the neutral ledger and asserts only what every correct allocator must honour, with one exception: the `perturb` and `double_free` cases of the selfcheck body assert glibc's own behaviour and are therefore registered under plain glibc only (see `contract/README.md`); a body must not call anything from the profiler layer.

The neutral header calls two hooks, and defines them as no-ops unless the suite defined them before including it — that is how `memhawk/itest_support.h` adds the profiler's header checks to the same ledger without a second copy of it.
The hooks, the ledger and the profiler layer are described in `contract/README.md` and `memhawk/README.md`.

Fifteen workloads are shared: `alloc_contract`, `alloc_sizes`, `aligned_realloc`, `cpp_new_delete`, `libc_allocators`, `dlopen`, `threads_handoff`, `fork_cases`, `fork_process`, `dl_iter_phdr`, `exit_call`, `not_joined_threads`, `rapid_threads`, `pvalloc_zero` and `selfcheck`.
`memhawk/` adds the glibc binding check, the pre-init path, the recorded profiles (text and protobuf), the guard cases and `header` control of the selfcheck, and the linked binary, which runs the shared contract workload with the profiler linked in rather than preloaded.

## Running

```sh
cmake --preset ReleaseWithTests && cmake --build out/build/ReleaseWithTests
ctest --test-dir out/build/ReleaseWithTests -R "^(itest|contract)_" --output-on-failure
```

With jemalloc and heaptrack installed, 90 ctest entries match that pattern.
The suite is growing while a second writer adds profiler-specific tests to `memhawk/`; every count in these three READMEs is of 2026-11-26.
Every registration carries `TIMEOUT 30`.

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

### Labels and counts

| Label | Entries | What carries it |
| --- | --- | --- |
| `itest` | 47 | every profiler-specific registration |
| `contract` | 43 | every allocator-agnostic registration |
| `preload` | 26 | `memhawk/` registrations that run the plain preload mode, the `tcache0` and `mmap` tunable variants included |
| `guard` | 11 | `memhawk/` registrations with the guard allocator loaded |
| `excluded` | 2 | `memhawk/` registrations that run the excluded mode |
| `linked` | 1 | the linked binary |
| `baseline` | 0 | the mode exists, but no registration uses it: the contract suite's plain-glibc runs are the without-profiler proof now |
| `jemalloc` | 13 | `contract/` registrations under jemalloc |
| `heaptrack` | 13 | `contract/` registrations under heaptrack |

`-L` matches each label on its own, so `-L guard` selects the eleven guard registrations and `-L heaptrack` the thirteen heaptrack ones.
The label counts above are what `ctest -N -L <label>` reports on this machine, as of 2026-11-26; on a machine without jemalloc or heaptrack installed, the `contract` entries for that allocator are not created.

## Reading more

- `contract/README.md` — the three allocators, what each registration does not see, the wrapper, the ledger, the workload bodies.
- `memhawk/README.md` — the run modes, the three judges, the interposed-symbol tables, the controls, the profiler-only workloads.
