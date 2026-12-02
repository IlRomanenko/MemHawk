# Profiler benchmark results

## Performance-governor campaign

Measured December 2, 2026 with the `ReleaseWithTests` build. 1,759 of 1,760 measured runs and all 264 warmups passed. One measured run of sampled MemHawk on the four-worker mixed case was killed by SIGPIPE during start-up and is not part of its statistics. The six mixed cases each performed 4,915,200 allocations and frees and requested 58,442,433,600 bytes. The single-worker controls performed 4,000,000 64-byte allocations at one site and 3,000,000 at 1,024 sites. [Saved campaign and reproduction instructions](#regenerate-from-saved-runs)

| Setting | Value |
| --- | --- |
| CPU | 11th Gen Intel Core i7-1165G7, x86-64 |
| Topology | 1 socket, 4 cores, 8 logical CPUs, 2 logical CPUs per core |
| Frequency | 2.80 GHz base, 4.70 GHz hardware maximum, 400 MHz hardware minimum |
| Cache | 192 KiB L1 data, 128 KiB L1 instruction, 5 MiB L2, 12 MiB L3 across the host |
| CPU power policy | `intel_pstate` with `performance` governor and energy-performance preference at launch and completion |
| OS and kernel | Arch Linux, Linux `7.2.15-arch1-1` |
| Build | Clang 23.1.4, `ReleaseWithTests` |
| Allocators and profilers | glibc 2.44, jemalloc 5.4.0, gperftools TCMalloc 2.19.2, Bytehound 0.11.0, Heaptrack 1.5.0 |
| Sampling | 512 KiB mean interval and a configured 32-frame cap in MemHawk and native jemalloc |
| Trial order and repeats | Seed `20261128`, 20 measured runs after 3 warmups per case and mode |

Frequency limits describe the hardware. The campaign did not log operating clocks. [Workload and reproduction instructions](README.md)

### Comparisons and accounting

- On the four-worker mixed workload, the paired median Heaptrack / exact MemHawk ratio was 5.11× for workload time (bootstrap 95% interval 5.00–5.19) and 5.01× for capture time (4.92–5.10). On the single-worker 1,024-site workload the respective workload medians were 523.523 ms and 826.485 ms. Heaptrack records allocation events and MemHawk records stack aggregates.
- Chaining jemalloc increased the median workload time of both MemHawk modes at every mixed worker count. With jemalloc as the common allocator, the four-worker sampled MemHawk / native sampled jemalloc paired ratio was 0.89× for workload time (0.86–0.94) and 0.94× for capture time (0.91–1.00). The same pair on the 64-byte hot loop had a workload ratio of 2.22× (2.18–2.27).
- In a separate run of the MemHawk modes with the same workloads, all 320 exact MemHawk protobuf captures were checked on both backing allocators. The verifier identified workload frames by executable-relative addresses. Summed counters matched the allocation count and requested bytes in each workload ledger, with zero live blocks and bytes at exit. The largest absolute error among the 20-run group means for sampled MemHawk on the mixed workload was 1.09% for counts and 0.15% for bytes. These errors refer to means of repeated runs.

### Capture output

The four-worker mixed case produced the following capture files. Each column gives the median per successful measured run. Total size sums the nonempty native capture files matched by the runner. Stack aggregates, sampled profiles, and event streams retain different levels of detail.

| Mode | Capture files | Total capture size (KiB) |
| --- | ---: | ---: |
| glibc | 0 | 0.00 |
| memhawk-exact | 1 | 2.62 |
| memhawk-sampled | 1 | 2.30 |
| memhawk-exact-jemalloc | 1 | 2.80 |
| memhawk-sampled-jemalloc | 1 | 2.49 |
| jemalloc-sampled | 1 | 8.98 |
| jemalloc-off | 0 | 0.00 |
| tcmalloc | 55 | 448.82 |
| tcmalloc-off | 0 | 0.00 |
| bytehound | 1 | 242,994.42 |
| heaptrack | 1 | 38,344.07 |

The full summary includes capture counts and sizes for every case. [Regenerate the summary or capture table](#regenerate-from-saved-runs)

### Timing variability

Workload time runs through the last worker's completion. Capture time measures launch through process exit. The following means, sample variances, and standard deviations use the 20 measured runs. Sample variance uses `n − 1` and has units of ms². [Regenerate the full summary](#regenerate-from-saved-runs)

| Case | Mode | Samples | Workload mean (ms) | Workload variance (ms²) | Workload SD (ms) | Capture mean (ms) | Capture variance (ms²) | Capture SD (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| mixed-1 | glibc | 20 | 352.155 | 31.8687 | 5.64524 | 354.945 | 32.3231 | 5.68534 |
| mixed-1 | memhawk-exact | 20 | 876.373 | 141.843 | 11.9098 | 889.545 | 136.169 | 11.6691 |
| mixed-1 | memhawk-sampled | 20 | 413.497 | 19.1721 | 4.37859 | 425.642 | 19.387 | 4.40307 |
| mixed-1 | memhawk-exact-jemalloc | 20 | 1001.45 | 398.648 | 19.9662 | 1014.91 | 389.474 | 19.7351 |
| mixed-1 | memhawk-sampled-jemalloc | 20 | 527.162 | 74.2207 | 8.61514 | 539.724 | 74.0454 | 8.60496 |
| mixed-1 | jemalloc-sampled | 20 | 566.181 | 24.1296 | 4.91219 | 570.636 | 32.531 | 5.7036 |
| mixed-1 | jemalloc-off | 20 | 388.428 | 38.4514 | 6.20092 | 391.416 | 38.5946 | 6.21245 |
| mixed-1 | tcmalloc | 20 | 1338.75 | 538.786 | 23.2118 | 1342.86 | 541.817 | 23.277 |
| mixed-1 | tcmalloc-off | 20 | 87.9704 | 1.33019 | 1.15334 | 91.0218 | 1.43911 | 1.19963 |
| mixed-1 | bytehound | 20 | 2370.43 | 894.982 | 29.9163 | 2634.64 | 993.505 | 31.5199 |
| mixed-1 | heaptrack | 20 | 1170.68 | 105.064 | 10.2501 | 1205.44 | 103.257 | 10.1615 |
| mixed-2 | glibc | 20 | 190.375 | 20.8885 | 4.5704 | 192.932 | 20.6995 | 4.54967 |
| mixed-2 | memhawk-exact | 20 | 468.81 | 94.9124 | 9.7423 | 480.527 | 95.7947 | 9.78748 |
| mixed-2 | memhawk-sampled | 20 | 221.48 | 21.4897 | 4.6357 | 233.844 | 18.6671 | 4.32054 |
| mixed-2 | memhawk-exact-jemalloc | 20 | 523.035 | 145.501 | 12.0624 | 536.258 | 165.09 | 12.8487 |
| mixed-2 | memhawk-sampled-jemalloc | 20 | 277.97 | 54.4828 | 7.38124 | 290.028 | 54.6378 | 7.39174 |
| mixed-2 | jemalloc-sampled | 20 | 303.6 | 28.0013 | 5.29163 | 307.141 | 29.5603 | 5.43694 |
| mixed-2 | jemalloc-off | 20 | 211.957 | 27.6245 | 5.2559 | 214.691 | 28.0117 | 5.29261 |
| mixed-2 | tcmalloc | 20 | 1925.61 | 772.12 | 27.7871 | 1930.2 | 768.009 | 27.713 |
| mixed-2 | tcmalloc-off | 20 | 48.0118 | 1.08624 | 1.04223 | 51.2804 | 1.14139 | 1.06836 |
| mixed-2 | bytehound | 20 | 1508.82 | 3673.54 | 60.6097 | 1993.3 | 3040.11 | 55.1372 |
| mixed-2 | heaptrack | 20 | 1253.13 | 733.809 | 27.0889 | 1286.95 | 718.825 | 26.8109 |
| mixed-3 | glibc | 20 | 139.428 | 8.69554 | 2.94882 | 141.843 | 8.1345 | 2.85211 |
| mixed-3 | memhawk-exact | 20 | 337.874 | 26.3568 | 5.13389 | 350.678 | 39.9397 | 6.31978 |
| mixed-3 | memhawk-sampled | 20 | 164.102 | 30.777 | 5.5477 | 176.502 | 36.6565 | 6.05446 |
| mixed-3 | memhawk-exact-jemalloc | 20 | 379.71 | 63.6065 | 7.97537 | 391.852 | 64.3802 | 8.02373 |
| mixed-3 | memhawk-sampled-jemalloc | 20 | 200.253 | 17.4706 | 4.17978 | 211.96 | 17.8639 | 4.22657 |
| mixed-3 | jemalloc-sampled | 20 | 221.211 | 51.2368 | 7.15799 | 224.349 | 50.4581 | 7.10339 |
| mixed-3 | jemalloc-off | 20 | 153.656 | 12.9116 | 3.59327 | 156.254 | 12.8825 | 3.58922 |
| mixed-3 | tcmalloc | 20 | 2345.21 | 403.451 | 20.0861 | 2350.29 | 403.693 | 20.0921 |
| mixed-3 | tcmalloc-off | 20 | 35.3086 | 4.56495 | 2.13657 | 38.992 | 5.31072 | 2.3045 |
| mixed-3 | bytehound | 20 | 1330.77 | 689.534 | 26.259 | 2108.02 | 3372.8 | 58.0758 |
| mixed-3 | heaptrack | 20 | 1300.21 | 345.187 | 18.5792 | 1333.96 | 351.556 | 18.7498 |
| mixed-4 | glibc | 20 | 104.419 | 4.66703 | 2.16033 | 106.46 | 4.74888 | 2.17919 |
| mixed-4 | memhawk-exact | 20 | 260.426 | 83.4222 | 9.13357 | 271.622 | 85.6342 | 9.25388 |
| mixed-4 | memhawk-sampled | 19 | 123.401 | 71.1924 | 8.43756 | 135.755 | 72.3076 | 8.50339 |
| mixed-4 | memhawk-exact-jemalloc | 20 | 288.74 | 107.51 | 10.3687 | 300.878 | 104.114 | 10.2036 |
| mixed-4 | memhawk-sampled-jemalloc | 20 | 152.383 | 83.5587 | 9.14104 | 164.085 | 84.0698 | 9.16896 |
| mixed-4 | jemalloc-sampled | 20 | 169.673 | 66.1179 | 8.13129 | 172.601 | 66.1679 | 8.13436 |
| mixed-4 | jemalloc-off | 20 | 119.393 | 92.2922 | 9.60688 | 121.75 | 93.1954 | 9.65378 |
| mixed-4 | tcmalloc | 20 | 2495.04 | 384.694 | 19.6136 | 2500.06 | 384.792 | 19.6161 |
| mixed-4 | tcmalloc-off | 20 | 29.483 | 25.8825 | 5.08749 | 33.167 | 26.9712 | 5.19338 |
| mixed-4 | bytehound | 20 | 1516.44 | 1159.33 | 34.049 | 2271.64 | 4929.18 | 70.2081 |
| mixed-4 | heaptrack | 20 | 1316.36 | 213.072 | 14.597 | 1349.87 | 212.731 | 14.5853 |
| mixed-5 | glibc | 20 | 115.979 | 2.32377 | 1.52439 | 118.085 | 2.33219 | 1.52715 |
| mixed-5 | memhawk-exact | 20 | 281.714 | 16.3959 | 4.04919 | 293.116 | 17.3862 | 4.16968 |
| mixed-5 | memhawk-sampled | 20 | 133.864 | 1.3882 | 1.17822 | 146.449 | 1.52496 | 1.23489 |
| mixed-5 | memhawk-exact-jemalloc | 20 | 322.604 | 42.3539 | 6.50799 | 335.377 | 64.5047 | 8.03148 |
| mixed-5 | memhawk-sampled-jemalloc | 20 | 173.023 | 6.22142 | 2.49428 | 184.701 | 6.3723 | 2.52434 |
| mixed-5 | jemalloc-sampled | 20 | 199.44 | 1.62232 | 1.2737 | 202.411 | 1.83639 | 1.35514 |
| mixed-5 | jemalloc-off | 20 | 142.587 | 22.9624 | 4.79191 | 145.16 | 22.3708 | 4.72978 |
| mixed-5 | tcmalloc | 20 | 2526.36 | 179.889 | 13.4123 | 2531.64 | 179.632 | 13.4027 |
| mixed-5 | tcmalloc-off | 20 | 31.63 | 0.758357 | 0.870837 | 35.4656 | 0.991273 | 0.995627 |
| mixed-5 | bytehound | 20 | 1643.45 | 3646.94 | 60.3899 | 2404.58 | 7243.82 | 85.1106 |
| mixed-5 | heaptrack | 20 | 1354.05 | 261.825 | 16.181 | 1387.63 | 270.188 | 16.4374 |
| mixed-6 | glibc | 20 | 100.539 | 4.06692 | 2.01666 | 102.6 | 4.35296 | 2.08637 |
| mixed-6 | memhawk-exact | 20 | 251.028 | 72.7494 | 8.52933 | 263.035 | 70.1224 | 8.37391 |
| mixed-6 | memhawk-sampled | 20 | 116.036 | 8.27248 | 2.87619 | 128.347 | 8.45378 | 2.90754 |
| mixed-6 | memhawk-exact-jemalloc | 20 | 280.506 | 56.2887 | 7.50258 | 292.651 | 59.6163 | 7.72116 |
| mixed-6 | memhawk-sampled-jemalloc | 20 | 155.251 | 31.5387 | 5.61593 | 167.3 | 33.6106 | 5.79747 |
| mixed-6 | jemalloc-sampled | 20 | 179.709 | 63.495 | 7.96838 | 183.028 | 63.9987 | 7.99992 |
| mixed-6 | jemalloc-off | 20 | 126.137 | 29.5186 | 5.4331 | 128.492 | 29.2519 | 5.4085 |
| mixed-6 | tcmalloc | 20 | 2593.65 | 23164.5 | 152.199 | 2599.08 | 23153.5 | 152.163 |
| mixed-6 | tcmalloc-off | 20 | 27.3798 | 0.384168 | 0.619813 | 31.1739 | 0.625632 | 0.790969 |
| mixed-6 | bytehound | 20 | 1553.08 | 4076.91 | 63.8507 | 2543.22 | 4930.59 | 70.2181 |
| mixed-6 | heaptrack | 20 | 1359.77 | 135.28 | 11.631 | 1392.81 | 135.841 | 11.6551 |
| hot-1 | glibc | 20 | 22.4408 | 0.987993 | 0.993978 | 23.6495 | 1.03441 | 1.01706 |
| hot-1 | memhawk-exact | 20 | 388.906 | 66.9798 | 8.18412 | 399.823 | 72.941 | 8.54055 |
| hot-1 | memhawk-sampled | 20 | 36.6859 | 0.24645 | 0.496437 | 46.5385 | 0.283654 | 0.532591 |
| hot-1 | memhawk-exact-jemalloc | 20 | 393.996 | 52.6391 | 7.25528 | 404.932 | 53.2025 | 7.294 |
| hot-1 | memhawk-sampled-jemalloc | 20 | 43.7902 | 3.61811 | 1.90213 | 54.7902 | 6.72659 | 2.59357 |
| hot-1 | jemalloc-sampled | 20 | 19.8781 | 1.42656 | 1.19439 | 21.6456 | 1.39156 | 1.17965 |
| hot-1 | jemalloc-off | 20 | 19.7351 | 0.201397 | 0.448772 | 21.1367 | 0.216764 | 0.465579 |
| hot-1 | tcmalloc | 20 | 982.418 | 146.391 | 12.0992 | 987.109 | 155.977 | 12.4891 |
| hot-1 | tcmalloc-off | 20 | 20.6853 | 0.405182 | 0.636539 | 23.3965 | 0.443521 | 0.665974 |
| hot-1 | bytehound | 20 | 1728.13 | 774.553 | 27.8308 | 1990.71 | 766.578 | 27.6871 |
| hot-1 | heaptrack | 20 | 496.583 | 208.92 | 14.4541 | 511.597 | 207.573 | 14.4074 |
| sites-1024 | glibc | 20 | 56.7302 | 8.19559 | 2.86279 | 58.1461 | 8.19663 | 2.86298 |
| sites-1024 | memhawk-exact | 20 | 825.777 | 61.6696 | 7.853 | 836.884 | 62.4842 | 7.90469 |
| sites-1024 | memhawk-sampled | 20 | 68.7894 | 15.0675 | 3.88169 | 79.7389 | 26.7139 | 5.16855 |
| sites-1024 | memhawk-exact-jemalloc | 20 | 835.338 | 188.822 | 13.7413 | 847.471 | 186.184 | 13.6449 |
| sites-1024 | memhawk-sampled-jemalloc | 20 | 67.2131 | 11.6397 | 3.4117 | 78.188 | 12.7527 | 3.57109 |
| sites-1024 | jemalloc-sampled | 20 | 59.1677 | 10.8922 | 3.30034 | 61.0862 | 10.7315 | 3.27589 |
| sites-1024 | jemalloc-off | 20 | 58.53 | 3.2415 | 1.80042 | 60.054 | 3.29016 | 1.81388 |
| sites-1024 | tcmalloc | 20 | 768.016 | 488.388 | 22.0995 | 772.792 | 505.337 | 22.4797 |
| sites-1024 | tcmalloc-off | 20 | 57.6706 | 7.41359 | 2.72279 | 60.4162 | 7.29614 | 2.70114 |
| sites-1024 | bytehound | 20 | 1322.49 | 431.792 | 20.7796 | 1585.21 | 434.018 | 20.8331 |
| sites-1024 | heaptrack | 20 | 524.013 | 85.2248 | 9.23173 | 539.156 | 85.9686 | 9.27193 |

## Regenerate from saved runs

The archive contains the sanitized `manifest.json`, `runs.jsonl`, and `capture-ledger.jsonl`. The summary uses the manifest and run records to produce timing statistics, paired bootstrap intervals, and capture file counts and sizes. The ledger contains the observed and expected allocation counters for each checked capture. [Download the December 2 campaign data](../../docs/benchmarks/perf-performance-governor-2026-12-02-2230.tar.gz)

Run from the repository root.

```sh
campaign_dir=out/perf/published-performance-governor-2026-12-02
mkdir -p "$campaign_dir"
tar -xzf docs/benchmarks/perf-performance-governor-2026-12-02-2230.tar.gz -C "$campaign_dir"
python3 -B tests/perf/print_data.py "$campaign_dir" > "$campaign_dir/summary.md"
python3 -B tests/perf/print_data.py "$campaign_dir" --capture-output mixed-4 > "$campaign_dir/capture-output.md"
```

Use the same directory with the [plotting commands](README.md#workloads-and-output) to regenerate both charts.

To rerun the published workload, pass `--manifest "$campaign_dir/manifest.json"` and a fresh `--output` to the campaign command. Add `--save-captures` for profile verification. [Campaign command](README.md#run-a-campaign)
