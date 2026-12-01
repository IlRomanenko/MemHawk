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

Median workload times are from one `ReleaseWithTests` campaign on an Intel Core i7-1165G7 with the CPU governor and energy-performance preference both set to `performance`. Each mixed case performed 1,228,800 allocations and frees and requested 14,610,608,400 bytes. Each mode and worker count had 20 measured runs after three warmups. Capture time includes launch through process exit and is reported separately. [Host settings, variability, and workload controls](tests/perf/results.md#performance-governor-campaign). [Capture verification and controls](tests/perf/results.md#performance-governor-campaign)

| Profiler mode | 1 thread ms | 2 threads ms | 3 threads ms | 4 threads ms | 5 threads ms | 6 threads ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| glibc | 99.127 | 53.069 | 38.489 | 30.220 | 37.934 | 34.565 |
| MemHawk exact on glibc | 249.851 | 125.234 | 90.502 | 68.622 | 80.016 | 76.365 |
| MemHawk exact on jemalloc | 270.977 | 133.900 | 99.048 | 75.861 | 85.040 | 82.252 |
| MemHawk sampled on glibc | 118.540 | 62.894 | 45.704 | 35.757 | 43.373 | 39.385 |
| MemHawk sampled on jemalloc | 149.119 | 73.866 | 54.947 | 41.716 | 50.164 | 47.445 |
| jemalloc native sampling | 156.673 | 81.193 | 59.920 | 46.148 | 55.165 | 51.670 |
| jemalloc profiling off | 104.779 | 56.443 | 41.177 | 31.838 | 39.388 | 37.397 |
| gperftools TCMalloc heap profiling | 360.795 | 499.197 | 600.265 | 646.305 | 843.955 | 1047.089 |
| gperftools TCMalloc profiling off | 25.154 | 14.179 | 10.615 | 8.558 | 12.122 | 11.990 |
| Bytehound | 651.304 | 381.500 | 342.406 | 379.913 | 388.668 | 361.446 |
| Heaptrack | 306.400 | 320.044 | 338.739 | 355.550 | 379.662 | 383.610 |

![Fixed-work profiler speedup relative to one worker](docs/benchmarks/perf-performance-governor-scaling.svg)

Each curve uses its own one-worker time. Five and six workers share the same four pinned physical cores.

![Median workload time relative to unprofiled glibc at the same worker count](docs/benchmarks/perf-performance-governor-relative-to-glibc.svg)

The second chart divides each mode's median by unprofiled glibc's median at the same worker count. A value of 1× matches glibc. Both sampled profilers used a configured 512 KiB mean interval and a 32-frame cap. At four workers on jemalloc, MemHawk sampling had a shorter workload time than native jemalloc sampling (41.716 vs 46.148 ms) and a longer capture time (53.288 vs 48.880 ms). [Run settings and reproduction commands](tests/perf/README.md#run-a-campaign)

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
