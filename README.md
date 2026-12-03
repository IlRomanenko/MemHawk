# MemHawk - High performance heap memory profiler

[![License](https://img.shields.io/github/license/IlRomanenko/MemHawk?style=flat-square)](LICENSE)
[![C++](https://img.shields.io/badge/C++-20-blue?style=flat-square&logo=c%2B%2B)](https://en.cppreference.com/)
[![Asan](https://img.shields.io/github/actions/workflow/status/IlRomanenko/MemHawk/sanitizers-asan.yaml?label=Asan&style=flat-square)](https://github.com/IlRomanenko/MemHawk/actions)
[![Tsan](https://img.shields.io/github/actions/workflow/status/IlRomanenko/MemHawk/sanitizers-tsan.yaml?label=Tsan&style=flat-square)](https://github.com/IlRomanenko/MemHawk/actions)
[![Clang-tidy](https://img.shields.io/github/actions/workflow/status/IlRomanenko/MemHawk/clang-tidy.yaml?label=Clang-tidy&style=flat-square)](https://github.com/IlRomanenko/MemHawk/actions)

## Overview

MemHawk traces all memory allocations and summarizes them by stack traces. It helps you quickly identify the top-N memory allocation traces that are consuming the most memory — perfect for tracking down leaks in your application.


## Features

| Feature | Description |
|---------|-------------|
| **Fast** | Thread-local allocation tracking and stack aggregation |
| **Accurate** | Exact mode tracks every allocation and free; optional byte sampling estimates allocation counts and sizes. |
| **Smart** | Groups allocations by stack traces, not millions of individual events |
| **Flexible** | DWARF debug info or frame pointers for stack unwinding |
| **Self-contained** | Zero runtime deps — single `.so`, all deps are statically linked |
| **Grafana integration** | Realtime monitoring with second-by-second metrics |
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

## Quick Start

### Profiling with Grafana monitoring

![Grafana image](docs/grafana_sample.png)


#### 1. Download latest release or build memhawk locally

Visit `https://github.com/IlRomanenko/MemHawk/releases/latest`, download latest artifacts. Unpack them.

#### 2. Start containers in daemon mode

```bash
docker compose -f memhawk/monitoring/docker-compose.yaml up -d
```

#### 3. Run your application under memhawk profile

```bash
LD_PRELOAD=./memhawk/lib/libmemhawk.so <your_application>
```

#### 4. Load the profile file and symbolize it during(or after) application running

```bash
./memhawk/bin/symbolizer processor -f memhawk_<process_name>_<process_pid>_protobuf.binpb --watch
```

**N.B.** By default symbolification is done up to function level, in order to determine a specific code line, pass additional flag `with-location`, however, it can bloat the timeseries table and make such graphs unreadable.

#### 5. Inspect memory profiling

Open grafana ui: http://localhost:3000, user - `admin`, password - `admin`

#### 6. Stop containers and remove data

```bash
docker compose -f memhawk/monitoring/docker-compose.yaml down -v
```

## MemHawk formats

There are several possible outputs of MemHawk library. Read more about them in the following links:

* [Grafana integration](docs/grafana_mode.md)
* [Heaptrack integration](docs/heaptrack_mode.md)
* [Text mode](docs/text_mode.md)

## Building MemHawk

### Prerequisites

* A C++ compiler with C++20 support
* Rust 2024 edition
* CMake 3.25 or newer.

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

### Running the integration tests

```bash
cmake --preset ReleaseWithTests
cmake --build out/build/ReleaseWithTests
ctest --test-dir out/build/ReleaseWithTests -L '^(contract|itest)$' --output-on-failure
```

The profiler test README records the results and which cases carry the `known-defect` label. [Known defects and verification](tests/integration/memhawk/README.md#known-defects-and-verification) · [Integration test guide](tests/integration/README.md)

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

## License

MemHawk is licensed under the Apache-2.0 License. See the LICENSE file for details.
