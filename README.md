# MemHawk - High performance heap memory profiler

[![License](https://img.shields.io/github/license/IlRomanenko/MemHawk?style=flat-square)](LICENSE)
[![C++](https://img.shields.io/badge/C++-20-blue?style=flat-square&logo=c%2B%2B)](https://en.cppreference.com/)
[![Asan](https://img.shields.io/github/actions/workflow/status/IlRomanenko/MemHawk/sanitizers-asan.yaml?label=Asan&style=flat-square)](https://github.com/IlRomanenko/MemHawk/actions)
[![Tsan](https://img.shields.io/github/actions/workflow/status/IlRomanenko/MemHawk/sanitizers-tsan.yaml?label=Tsan&style=flat-square)](https://github.com/IlRomanenko/MemHawk/actions)
[![Clang-tidy](https://img.shields.io/github/actions/workflow/status/IlRomanenko/MemHawk/clang-tidy.yaml?label=Clang-tidy&style=flat-square)](https://github.com/IlRomanenko/MemHawk/actions)
[![Rust](https://img.shields.io/github/actions/workflow/status/IlRomanenko/MemHawk/rust.yaml?label=Rust&style=flat-square)](https://github.com/IlRomanenko/MemHawk/actions)

## Overview

MemHawk traces all memory allocations and summarizes them by stack traces. It helps you quickly identify the top-N memory allocation traces that are consuming the most memory — perfect for tracking down leaks in your application.

## Demo

![MemHawk live memory profiling](docs/memhawk-demo.webp)

## Features

| Feature | Description |
|---------|-------------|
| **Fast** | Thread-local allocation tracking and stack aggregation |
| **Accurate** | Exact mode tracks every allocation and free; optional byte sampling estimates allocation counts and sizes. |
| **Smart** | Groups allocations by stack traces, not millions of individual events |
| **Flexible** | DWARF debug info or frame pointers for stack unwinding |
| **Self-contained** | One `.so` with bundled dependencies linked statically. It uses the system's glibc, libstdc++ and libgcc_s. |
| **Grafana integration** | Realtime monitoring with second-by-second metrics |
| **Pprof export** | A profile for `go tool pprof`: top lists, flame graphs, source lines |
| **Heaptrack integration** | Output compatible with heaptrack GUI **(*)** |

> **(*)Note:** Heaptrack mode writes per-second samples, so allocation counts may differ from total (sizes are accurate). More info in the heaptrack section.

## Benchmarks

Median workload times are from one `ReleaseWithTests` campaign on an Intel Core i7-1165G7 with the CPU governor and energy-performance preference both set to `performance`. Each mixed case performed 4,915,200 allocations and frees and requested 58,442,433,600 bytes. Each mode and worker count had 20 measured runs after three warmups. Capture time includes launch through process exit and is reported separately. [Campaign settings and results](tests/perf/results.md#performance-governor-campaign) · [Capture sizes and file counts](tests/perf/results.md#capture-output)

| Profiler mode | 1 thread ms | 2 threads ms | 3 threads ms | 4 threads ms | 5 threads ms | 6 threads ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| glibc | 350.124 | 190.683 | 138.422 | 103.817 | 116.064 | 100.174 |
| MemHawk exact on glibc | 877.978 | 466.721 | 337.458 | 259.561 | 281.217 | 250.076 |
| MemHawk exact on jemalloc | 999.600 | 522.094 | 376.768 | 287.682 | 321.579 | 278.339 |
| MemHawk sampled on glibc | 413.828 | 221.623 | 161.690 | 120.414 | 134.048 | 115.390 |
| MemHawk sampled on jemalloc | 524.436 | 278.612 | 198.855 | 147.339 | 172.542 | 156.071 |
| jemalloc native sampling | 565.102 | 302.453 | 218.797 | 164.460 | 198.962 | 179.480 |
| jemalloc profiling off | 386.547 | 210.532 | 152.137 | 114.818 | 140.528 | 123.783 |
| gperftools TCMalloc heap profiling | 1341.594 | 1924.308 | 2352.509 | 2495.209 | 2526.051 | 2560.927 |
| gperftools TCMalloc profiling off | 87.690 | 47.955 | 34.730 | 26.694 | 31.895 | 27.240 |
| Bytehound | 2361.948 | 1495.573 | 1330.822 | 1522.655 | 1633.217 | 1557.692 |
| Heaptrack | 1171.645 | 1253.458 | 1296.818 | 1313.638 | 1355.006 | 1362.804 |

![Fixed-work profiler speedup relative to one worker](docs/benchmarks/perf-performance-governor-scaling.svg)

Each curve uses its own one-worker time.

![Median workload time relative to unprofiled glibc at the same worker count](docs/benchmarks/perf-performance-governor-relative-to-glibc.svg)

The second chart divides each mode's median by unprofiled glibc's median at the same worker count. A value of 1× matches glibc. Both sampled profilers used a configured 512 KiB mean interval and a 32-frame cap. At four workers on jemalloc, MemHawk sampling had a shorter workload time than native jemalloc sampling (147.339 vs 164.460 ms) and a shorter capture time (158.681 vs 167.320 ms). [Run settings and reproduction commands](tests/perf/README.md#run-a-campaign)

## How it works

MemHawk is one library, `libmemhawk.so`, and one command line tool, `symbolizer`.

The library is loaded into the process with `LD_PRELOAD` or linked into it. It takes over the allocator's entry points, from `malloc` and `free` to every C++ `new` and `delete` form, and records a stack trace for each allocation (in the default exact mode). Allocations with the same stack trace are summed up into one entry, so a profile grows with the number of distinct stack traces and not with the number of allocations. Once a second (`memhawk.dumping_period`) the library appends such a summary to a profile file: zstd-compressed protobuf messages that hold addresses and no symbols.

The `symbolizer` runs as a separate process. It reads the profile file, resolves the addresses to functions and source lines, and writes the result into ClickHouse for Grafana, saving its progress in PostgreSQL, or into a pprof profile. The profiled process never parses debug information.

## Quick Start

### Profiling with Grafana monitoring

#### 1. Download latest release or build memhawk locally

Visit `https://github.com/IlRomanenko/MemHawk/releases/latest`, download the latest artifacts and unpack them. The archive holds `memhawk/bin` (`symbolizer`), `memhawk/lib` (`libmemhawk.so`) and `memhawk/monitoring` (the Compose project).

#### 2. Start the containers in daemon mode

```bash
docker compose -f memhawk/monitoring/docker-compose.yaml up -d
```

The stack is PostgreSQL 18, ClickHouse 26.11 and Grafana 13.3.3. The Grafana image is built at the first start and downloads its plugins then; behind a proxy, set `HTTP_PROXY` and `HTTPS_PROXY` in `memhawk/monitoring/.env`. The ports are published on `127.0.0.1` only. If you change database ports or credentials in `.env`, see `symbolizer processor --help` for the matching options. Also update any changed credentials in `memhawk/monitoring/grafana/provisioning/datasources/datasources.yml`.

#### 3. Run your application under the memhawk profiler

```bash
LD_PRELOAD=./memhawk/lib/libmemhawk.so <your_application>
# Or use sampling mode
MEMHAWK_OPTS=sampling.enabled=1 LD_PRELOAD=./memhawk/lib/libmemhawk.so <your_application>
```

Default profiling mode will be `exact` - it will track every allocation. In order to use sampling mode instead set env variable `MEMHAWK_OPTS=sampling.enabled=1`.

**N.B.** `libmemhawk.so` uses the libstdc++ of the system. For a process without one, preload `libmemhawk_static_libstdcpp.so` instead.

#### 4. Symbolize the profile file while the application runs (or after it)

```bash
./memhawk/bin/symbolizer processor -f memhawk_<process_name>_<process_pid>_protobuf.binpb --watch
```

**N.B.** By default symbolification is done up to function level, in order to determine a specific code line, pass additional flag `--with-location`, however, it can bloat the timeseries table and make such graphs unreadable.

With `--watch` the importer stops by itself after 10 seconds without new data (`--waiting-timeout`), and the next run continues where the last one stopped. `--force` imports the whole profile again. `--sysroot DIR` looks for the binaries of the profile under `DIR`, for a profile recorded in a container or on another machine.

#### 5. Inspect the memory profile

Open <http://localhost:3000>, user `admin`, password `admin`. Choose the process, then click **Show full capture** to jump to the range of the capture. [What the dashboard shows](docs/grafana_mode.md#the-dashboard)

#### 6. Stop the containers and remove the data

```bash
docker compose -f memhawk/monitoring/docker-compose.yaml down -v
```

### Pprof export for the highest memory consumption

`symbolizer pprof` writes a pprof profile of the last snapshot at the peak live size (can be controlled with `--snapshot` option):

```bash
./memhawk/bin/symbolizer pprof \
  -f memhawk_<process_name>_<process_pid>_protobuf.binpb \
  -o memhawk.pprof.gz
go tool pprof -http=:8080 memhawk.pprof.gz
```

## MemHawk formats

There are several possible outputs of MemHawk library. Read more about them in the following links:

* [Grafana integration](docs/grafana_mode.md)
* [Heaptrack integration](docs/heaptrack_mode.md)
* [Text mode](docs/text_mode.md)
* [Pprof export for the highest memory consumption](#pprof-export-for-the-highest-memory-consumption)

## Building MemHawk

### Prerequisites

* Clang with C++20 support: the presets select `clang` and `clang++`
* A C++ standard library with `std::chrono::get_tzdb` support (libstdc++ 13.1 or newer)
* Ninja
* CMake 3.26 or newer
* Git: CMake fetches the third-party libraries
* GNU Make, Autoconf, Automake and Libtool: libunwind is built with them
* Rust 1.94 or newer

### Building

These commands will configure, build, and install the library into an artifacts directory within the project root.
The recommended configuration uses Clang, as it is the primary compiler used for development and testing.

```bash
git clone https://github.com/IlRomanenko/MemHawk.git
cd MemHawk
cmake -B build --preset Release -DCMAKE_INSTALL_PREFIX=./artifacts
cmake --build build --parallel $(nproc)
cmake --install build
```

The library takes the glibc of the system it is built on and does not load on an older one. The `Dockerfile` in the root of the repository builds the same artifacts on Ubuntu 18.04, for binaries that have to run on older distributions too.

### Running the integration tests

```bash
cmake --preset ReleaseWithTests
cmake --build out/build/ReleaseWithTests
ctest --test-dir out/build/ReleaseWithTests -L '^(contract|itest)$' --output-on-failure
```

The profiler test README records the results and which cases carry the `known-defect` label. [Known defects](tests/integration/memhawk/README.md#known-defects) · [Integration test guide](tests/integration/README.md)

## Integration

### 1. Primary usage via LD_PRELOAD

```bash
LD_PRELOAD=/path/to/libmemhawk.so ./your_application
```

### 2. Add as dependency via patchelf

With patchelf memhawk can be injected even into binaries with suid/guid, where LD_PRELOAD is often disabled for security reasons.

```bash
patchelf --add-needed /path/to/libmemhawk.so ./your_application
./your_application <your app args>
```

### 3. As a Linked Library

MemHawk can also be linked into your application. In that case, it's recommended to place it as the very first dependency in your target's link libraries. This ensures that MemHawk's interception mechanisms are set up before any other libraries.

## Configuration

MemHawk's behavior can be controlled via the `MEMHAWK_OPTS` environment variable. Multiple options can be separated by a colon (`:`).

Set `sampling.enabled=1` to sample allocation stacks with a mean interval of 512 KiB of requested bytes instead of tracking every allocation; `sampling.bytes_interval` changes the interval. The default is exact tracking.

```sh
MEMHAWK_OPTS=sampling.enabled=1 LD_PRELOAD="/path/to/libmemhawk.so" ./app
```

To see a full list of available options and their default values, run:

``` bash
MEMHAWK_OPTS=help=1 LD_PRELOAD=./libmemhawk.so date
```

**Example:** Change the log directory and the summary report period.

```bash
MEMHAWK_OPTS="logging.log_dir=/tmp:memhawk.dumping_period=5000" \
  LD_PRELOAD=./libmemhawk.so ./your_application
```

## Known limits

* Linux only. `LD_PRELOAD` has no effect on statically linked binaries and is often disabled for setuid binaries; see [Integration](#integration).
* A child that forks without `exec` gets no profile of its own.
* The library writes a summary once per `memhawk.dumping_period`, one second by default. A process killed with `SIGKILL` loses what was allocated after its last summary.
* The sampled mode estimates counts and sizes. The heaptrack mode writes per-second samples.
* Two integration tests are registered as known defects: a stack trace loses the frame of a plugin that was unloaded, and a double free can end with `SIGSEGV` where glibc ends with `SIGABRT`. [Known defects](tests/integration/memhawk/README.md#known-defects)

## License

MemHawk is licensed under the Apache-2.0 License. See the LICENSE file for details.
