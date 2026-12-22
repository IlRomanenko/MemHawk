# Profiler benchmark results

## Performance-governor campaign

Measured December 23, 2026 with the `ReleaseWithTests` build. All 1,320 measured runs and 198 warmups passed. The four mixed cases each performed 4,915,200 allocations and frees and requested 58,442,433,600 bytes. The single-worker controls performed 4,000,000 64-byte allocations at one site and 3,000,000 at 1,024 sites. [Saved campaign and reproduction instructions](#regenerate-from-saved-runs)

| Setting | Value |
| --- | --- |
| CPU | 11th Gen Intel Core i7-1165G7, x86-64 |
| Topology | 1 socket, 4 cores, 8 logical CPUs, 2 logical CPUs per core |
| Frequency | 2.80 GHz base, 4.70 GHz hardware maximum, 400 MHz hardware minimum |
| Cache | 192 KiB L1 data, 128 KiB L1 instruction, 5 MiB L2, 12 MiB L3 across the host |
| CPU power policy | `intel_pstate` with `performance` governor and energy-performance preference at launch and completion |
| OS and kernel | Arch Linux, Linux `7.3.9-arch1-1` |
| Build | Clang 23.1.7, `ReleaseWithTests` |
| Allocators and profilers | glibc 2.44, jemalloc 5.4.0, gperftools TCMalloc 2.19.3, Bytehound 0.11.0, Heaptrack 1.5.0 |
| Sampling | 512 KiB mean interval and a configured 32-frame cap in MemHawk and native jemalloc |
| Trial order and repeats | Seed `20261128`, 20 measured runs after 3 warmups per case and mode |

Frequency limits describe the hardware. The campaign did not log operating clocks. [Workload and reproduction instructions](README.md)

### Comparisons and accounting

- On the four-worker mixed workload, the paired median Heaptrack / exact MemHawk ratio was 4.95× for workload time (bootstrap 95% interval 4.86–5.10) and 4.86× for capture time (4.77–5.00). On the single-worker 1,024-site workload the respective workload medians were 486.685 ms and 628.854 ms. Heaptrack records allocation events and MemHawk records stack aggregates.
- With TCMalloc as the backing allocator, both MemHawk modes had a lower median workload time than on glibc at every mixed worker count. At four workers the paired ratios of each TCMalloc-backed mode against the glibc-backed one were 0.71× for exact MemHawk workload time (0.69–0.73) and 0.73× for capture time (0.71–0.75), and 0.42× for sampled MemHawk workload time (0.36–0.47) and 0.47× for capture time (0.41–0.52).
- With TCMalloc as the common allocator, the four-worker paired ratios against TCMalloc with profiling off were 6.90× for exact MemHawk workload time (6.69–6.98) and 6.55× for capture time (6.36–6.73), and 2.01× for sampled MemHawk workload time (1.78–2.21) and 2.19× for capture time (2.01–2.38). The paired ratio of exact MemHawk against gperftools TCMalloc heap profiling, which records every allocation as exact MemHawk does, was 0.074× for workload time (0.073–0.077) and 0.079× for capture time (0.078–0.082).
- In a separate run of the MemHawk modes with the same workloads, all 240 exact MemHawk protobuf captures were checked on both backing allocators. The verifier identified workload frames by executable-relative addresses. Summed counters matched the allocation count and requested bytes in each workload ledger, with zero live blocks and bytes at exit. The largest absolute error among the 20-run group means for sampled MemHawk on the mixed workload was 1.29% for counts and 0.11% for bytes. These errors refer to means of repeated runs.

### Capture output

The four-worker mixed case produced the following capture files. Each column gives the median per successful measured run. Total size sums the nonempty native capture files matched by the runner. Stack aggregates, sampled profiles, and event streams retain different levels of detail.

| Mode | Capture files | Total capture size (KiB) |
| --- | ---: | ---: |
| glibc | 0 | 0.00 |
| memhawk-exact | 1 | 2.76 |
| memhawk-sampled | 1 | 2.47 |
| memhawk-exact-tcmalloc | 1 | 3.27 |
| memhawk-sampled-tcmalloc | 1 | 3.00 |
| jemalloc-sampled | 1 | 9.12 |
| jemalloc-off | 0 | 0.00 |
| tcmalloc | 55 | 449.09 |
| tcmalloc-off | 0 | 0.00 |
| bytehound | 1 | 242,833.46 |
| heaptrack | 1 | 38,314.70 |

The full summary includes capture counts and sizes for every case. [Regenerate the summary or capture table](#regenerate-from-saved-runs)

### Timing variability

Workload time runs through the last worker's completion. Capture time measures launch through process exit. The following means, sample variances, and standard deviations use the 20 measured runs. Sample variance uses `n − 1` and has units of ms². [Regenerate the full summary](#regenerate-from-saved-runs)

| Case | Mode | Samples | Workload mean (ms) | Workload variance (ms²) | Workload SD (ms) | Capture mean (ms) | Capture variance (ms²) | Capture SD (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| mixed-1 | glibc | 20 | 358.148 | 21.071 | 4.59032 | 360.942 | 21.0547 | 4.58854 |
| mixed-1 | memhawk-exact | 20 | 885.438 | 118.174 | 10.8708 | 898.54 | 140.686 | 11.8611 |
| mixed-1 | memhawk-sampled | 20 | 423.691 | 7.10451 | 2.66543 | 436.03 | 9.3292 | 3.05437 |
| mixed-1 | memhawk-exact-tcmalloc | 20 | 562.661 | 239.418 | 15.4731 | 575.33 | 238.403 | 15.4403 |
| mixed-1 | memhawk-sampled-tcmalloc | 20 | 142.829 | 27.403 | 5.23479 | 154.637 | 27.4246 | 5.23685 |
| mixed-1 | jemalloc-sampled | 20 | 558.115 | 45.2613 | 6.72765 | 561.163 | 45.0827 | 6.71436 |
| mixed-1 | jemalloc-off | 20 | 383.957 | 14.3957 | 3.79417 | 386.451 | 14.9131 | 3.86174 |
| mixed-1 | tcmalloc | 20 | 1369.11 | 248.584 | 15.7666 | 1372.7 | 247.817 | 15.7422 |
| mixed-1 | tcmalloc-off | 20 | 88.6898 | 2.28399 | 1.51129 | 91.6904 | 2.69885 | 1.64282 |
| mixed-1 | bytehound | 20 | 2244.84 | 754.137 | 27.4616 | 2507.87 | 754.733 | 27.4724 |
| mixed-1 | heaptrack | 20 | 1121.23 | 318.9 | 17.8578 | 1151.96 | 319.34 | 17.8701 |
| mixed-2 | glibc | 20 | 194.427 | 67.6487 | 8.22489 | 196.996 | 66.333 | 8.14451 |
| mixed-2 | memhawk-exact | 20 | 475.152 | 191.111 | 13.8243 | 487.812 | 201.733 | 14.2033 |
| mixed-2 | memhawk-sampled | 20 | 224.729 | 9.34425 | 3.05684 | 236.68 | 9.29845 | 3.04934 |
| mixed-2 | memhawk-exact-tcmalloc | 20 | 317.888 | 89.7444 | 9.47335 | 331.191 | 100.08 | 10.004 |
| mixed-2 | memhawk-sampled-tcmalloc | 20 | 81.0611 | 14.7404 | 3.83933 | 93.5485 | 14.9376 | 3.86492 |
| mixed-2 | jemalloc-sampled | 20 | 299.268 | 32.7613 | 5.72375 | 302.004 | 32.8212 | 5.72898 |
| mixed-2 | jemalloc-off | 20 | 208.687 | 11.9039 | 3.4502 | 211.152 | 11.8305 | 3.43956 |
| mixed-2 | tcmalloc | 20 | 1932.36 | 1088.2 | 32.9879 | 1936.56 | 1090.08 | 33.0163 |
| mixed-2 | tcmalloc-off | 20 | 48.3832 | 2.87135 | 1.6945 | 51.6411 | 2.8582 | 1.69062 |
| mixed-2 | bytehound | 20 | 1403.64 | 212.688 | 14.5838 | 1956.96 | 294.451 | 17.1596 |
| mixed-2 | heaptrack | 20 | 1224.1 | 491.83 | 22.1772 | 1254.49 | 498.953 | 22.3372 |
| mixed-3 | glibc | 20 | 141.448 | 10.8645 | 3.29614 | 143.875 | 10.7821 | 3.28361 |
| mixed-3 | memhawk-exact | 20 | 338.368 | 138.092 | 11.7513 | 350.109 | 139.833 | 11.8251 |
| mixed-3 | memhawk-sampled | 20 | 163.842 | 0.244535 | 0.494504 | 176.448 | 3.28855 | 1.81344 |
| mixed-3 | memhawk-exact-tcmalloc | 20 | 230.788 | 53.3428 | 7.30361 | 243.611 | 60.5988 | 7.78452 |
| mixed-3 | memhawk-sampled-tcmalloc | 20 | 59.4874 | 9.86778 | 3.1413 | 72.0086 | 10.1862 | 3.19158 |
| mixed-3 | jemalloc-sampled | 20 | 212.938 | 9.66541 | 3.10892 | 216.106 | 12.2347 | 3.49782 |
| mixed-3 | jemalloc-off | 20 | 148.841 | 11.0351 | 3.32191 | 151.282 | 11.4413 | 3.3825 |
| mixed-3 | tcmalloc | 20 | 2346.06 | 309.274 | 17.5862 | 2350.53 | 309.307 | 17.5871 |
| mixed-3 | tcmalloc-off | 20 | 34.6949 | 0.0440978 | 0.209995 | 38.0612 | 0.160433 | 0.40054 |
| mixed-3 | bytehound | 20 | 1242.81 | 1102.09 | 33.1978 | 2077.29 | 325.647 | 18.0457 |
| mixed-3 | heaptrack | 20 | 1278.31 | 450.434 | 21.2234 | 1308.56 | 470.831 | 21.6986 |
| mixed-4 | glibc | 20 | 107.152 | 20.984 | 4.58082 | 109.26 | 21.4112 | 4.62722 |
| mixed-4 | memhawk-exact | 20 | 261.403 | 83.8338 | 9.15608 | 272.501 | 83.9473 | 9.16228 |
| mixed-4 | memhawk-sampled | 20 | 131.451 | 92.7242 | 9.62934 | 144.824 | 92.7037 | 9.62827 |
| mixed-4 | memhawk-exact-tcmalloc | 20 | 189.643 | 129.46 | 11.3781 | 202.763 | 130.409 | 11.4197 |
| mixed-4 | memhawk-sampled-tcmalloc | 20 | 54.8245 | 68.7953 | 8.2943 | 67.7024 | 76.2373 | 8.7314 |
| mixed-4 | jemalloc-sampled | 20 | 169.213 | 128.903 | 11.3535 | 172.424 | 132.759 | 11.5221 |
| mixed-4 | jemalloc-off | 20 | 121.708 | 101.046 | 10.0522 | 124.105 | 100.654 | 10.0327 |
| mixed-4 | tcmalloc | 20 | 2500.84 | 307.599 | 17.5385 | 2505.32 | 307.467 | 17.5347 |
| mixed-4 | tcmalloc-off | 20 | 28.2291 | 16.5056 | 4.06271 | 31.6435 | 17.2344 | 4.15144 |
| mixed-4 | bytehound | 20 | 1472.57 | 2112.53 | 45.9622 | 2300.48 | 11304.8 | 106.324 |
| mixed-4 | heaptrack | 20 | 1294.16 | 110.771 | 10.5248 | 1324.06 | 110.244 | 10.4997 |
| hot-1 | glibc | 20 | 22.9873 | 1.00982 | 1.0049 | 24.1796 | 0.971631 | 0.985713 |
| hot-1 | memhawk-exact | 20 | 400.634 | 118.017 | 10.8636 | 412.177 | 124.698 | 11.1668 |
| hot-1 | memhawk-sampled | 20 | 38.2079 | 2.91347 | 1.70689 | 48.3287 | 2.75725 | 1.6605 |
| hot-1 | memhawk-exact-tcmalloc | 20 | 409.122 | 102.89 | 10.1435 | 421.141 | 100.747 | 10.0373 |
| hot-1 | memhawk-sampled-tcmalloc | 20 | 41.0852 | 0.262714 | 0.512557 | 52.4235 | 0.293367 | 0.541633 |
| hot-1 | jemalloc-sampled | 20 | 20.3233 | 0.203615 | 0.451237 | 22.0581 | 0.305176 | 0.552427 |
| hot-1 | jemalloc-off | 20 | 19.823 | 0.18377 | 0.428684 | 21.5148 | 0.216488 | 0.465282 |
| hot-1 | tcmalloc | 20 | 1016.97 | 111.9 | 10.5783 | 1021.12 | 119.389 | 10.9265 |
| hot-1 | tcmalloc-off | 20 | 20.8076 | 0.340505 | 0.583528 | 23.2253 | 0.422136 | 0.64972 |
| hot-1 | bytehound | 20 | 1668.58 | 778.413 | 27.9001 | 1931.42 | 770.488 | 27.7577 |
| hot-1 | heaptrack | 20 | 463.928 | 57.7916 | 7.60208 | 476.88 | 57.0841 | 7.5554 |
| sites-1024 | glibc | 20 | 54.6401 | 2.57623 | 1.60506 | 55.9542 | 2.70851 | 1.64576 |
| sites-1024 | memhawk-exact | 20 | 628.851 | 55.9768 | 7.48177 | 641.507 | 66.457 | 8.15212 |
| sites-1024 | memhawk-sampled | 20 | 69.9594 | 1.98947 | 1.41049 | 80.4238 | 2.28946 | 1.51309 |
| sites-1024 | memhawk-exact-tcmalloc | 20 | 627.487 | 152.507 | 12.3494 | 641.175 | 159.463 | 12.6279 |
| sites-1024 | memhawk-sampled-tcmalloc | 20 | 71.4972 | 0.963843 | 0.981755 | 83.4151 | 1.384 | 1.17644 |
| sites-1024 | jemalloc-sampled | 20 | 57.9082 | 0.422229 | 0.649792 | 60.0369 | 0.441831 | 0.664704 |
| sites-1024 | jemalloc-off | 20 | 55.7035 | 3.30774 | 1.81872 | 57.3948 | 3.37278 | 1.83651 |
| sites-1024 | tcmalloc | 20 | 780.541 | 76.0822 | 8.72251 | 785.748 | 112.622 | 10.6123 |
| sites-1024 | tcmalloc-off | 20 | 58.2682 | 3.79566 | 1.94825 | 60.9591 | 3.80683 | 1.95111 |
| sites-1024 | bytehound | 20 | 1261.21 | 307.719 | 17.5419 | 1524.15 | 314.593 | 17.7368 |
| sites-1024 | heaptrack | 20 | 490.242 | 84.1173 | 9.17155 | 503.463 | 85.3701 | 9.23959 |

## Regenerate from saved runs

The archive contains the sanitized `manifest.json`, `runs.jsonl`, and `capture-ledger.jsonl`. The summary uses the manifest and run records to produce timing statistics, paired bootstrap intervals, and capture file counts and sizes. The ledger contains the observed and expected allocation counters for each checked capture. [Download the December 23 campaign data](../../docs/benchmarks/perf-performance-governor-2026-12-23-0008.tar.gz)

Run from the repository root.

```sh
campaign_dir=out/perf/published-performance-governor-2026-12-23
mkdir -p "$campaign_dir"
tar -xzf docs/benchmarks/perf-performance-governor-2026-12-23-0008.tar.gz -C "$campaign_dir"
python3 -B tests/perf/print_data.py "$campaign_dir" > "$campaign_dir/summary.md"
python3 -B tests/perf/print_data.py "$campaign_dir" --capture-output mixed-4 > "$campaign_dir/capture-output.md"
```

Use the same directory with the [plotting commands](README.md#workloads-and-output) to regenerate both charts.

To rerun the published workload, pass `--manifest "$campaign_dir/manifest.json"` and a fresh `--output` to the campaign command. Add `--save-captures` for profile verification. [Campaign command](README.md#run-a-campaign)
