# Profiler benchmark results

## Performance-governor campaign

Measured November 28, 2026 with the `ReleaseWithTests` build. All 1,760 measured runs and 264 warmups passed. The six mixed cases each perform 1,228,800 allocations and frees and request 14,610,608,400 bytes using the current seeded schedule. The single-worker controls perform one million 64-byte allocations at one site and 750,000 at 1,024 sites. [Reproduction instructions](README.md#run-a-campaign)

| Setting | Value |
| --- | --- |
| CPU | 11th Gen Intel Core i7-1165G7, x86-64 |
| Topology | 1 socket, 4 cores, 8 logical CPUs, 2 logical CPUs per core |
| CPU affinity | CPUs 0–3, one logical CPU per core |
| Frequency | 2.80 GHz base, 4.70 GHz hardware maximum, 400 MHz hardware minimum |
| Cache | 192 KiB L1 data, 128 KiB L1 instruction, 5 MiB L2, 12 MiB L3 across the host |
| CPU power policy | `intel_pstate` with `performance` governor and energy-performance preference at launch and completion |
| OS and kernel | Arch Linux, Linux `7.2.15-arch1-1` |
| Build | Clang 23.1.4, `ReleaseWithTests` |
| Allocators and profilers | glibc 2.44, jemalloc 5.4.0, gperftools TCMalloc 2.19.2, Bytehound 0.11.0, Heaptrack 1.5.0 |
| Sampling | 512 KiB mean interval and a configured 32-frame cap in MemHawk and native jemalloc |
| Trial order and repeats | Seed `20261128`, 20 measured runs after 3 warmups per case and mode |

Frequency limits describe the hardware. The campaign did not log operating clocks. Five and six workers share four pinned cores. The earlier campaigns also used a different allocation schedule and timed live-slot setup, so this run provides a new baseline. [Workload and reproduction instructions](README.md)

### Comparisons and accounting

- On the four-worker mixed workload, the paired median Heaptrack / exact MemHawk ratio was 5.15× for workload time (bootstrap 95% interval 5.13–5.25) and 4.78× for capture time (4.72–4.89). On the single-worker 1,024-site workload the respective workload medians were 134.415 ms and 219.237 ms. Heaptrack records allocation events and MemHawk records stack aggregates.
- Chaining jemalloc increased the median workload time of both MemHawk modes at every mixed worker count. With jemalloc as the common allocator, the four-worker sampled MemHawk / native sampled jemalloc paired ratio was 0.89× for workload time (0.87–0.92) and 1.08× for capture time (1.07–1.10). The same pair on the 64-byte hot loop had a workload ratio of 2.57× (2.46–2.68).
- After timing, all 320 exact MemHawk protobuf captures were checked on both backing allocators. The verifier identified workload frames by executable-relative addresses. Summed counters matched the allocation count and requested bytes in each workload ledger, with zero live blocks and bytes at exit. The largest absolute error among the 20-run group means for sampled MemHawk on the mixed workload was 2.62% for counts and 0.20% for bytes. These errors refer to means of repeated runs.

### Timing variability

Workload time runs through the last worker's completion. Capture time measures launch through process exit. The following means, sample variances, and standard deviations use the 20 measured runs. Sample variance uses `n − 1` and has units of ms². [Regenerate the full summary](#regenerate-from-saved-runs)

| Case | Mode | Samples | Workload mean (ms) | Workload variance (ms²) | Workload SD (ms) | Capture mean (ms) | Capture variance (ms²) | Capture SD (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| mixed-1 | glibc | 20 | 99.9851 | 12.1073 | 3.47956 | 102.881 | 12.5947 | 3.5489 |
| mixed-1 | memhawk-exact | 20 | 249.027 | 166.83 | 12.9163 | 261.208 | 184.117 | 13.569 |
| mixed-1 | memhawk-sampled | 20 | 121.777 | 47.1541 | 6.86688 | 134.503 | 57.1713 | 7.56117 |
| mixed-1 | memhawk-exact-jemalloc | 20 | 267.502 | 230.846 | 15.1936 | 279.789 | 235.022 | 15.3304 |
| mixed-1 | memhawk-sampled-jemalloc | 20 | 149.198 | 22.3686 | 4.72955 | 161.613 | 28.0547 | 5.29667 |
| mixed-1 | jemalloc-sampled | 20 | 156.021 | 66.1906 | 8.13576 | 159.568 | 74.5043 | 8.63159 |
| mixed-1 | jemalloc-off | 20 | 105.561 | 25.0394 | 5.00394 | 108.191 | 25.5277 | 5.05249 |
| mixed-1 | tcmalloc | 20 | 358.838 | 167.955 | 12.9597 | 363.108 | 172.255 | 13.1246 |
| mixed-1 | tcmalloc-off | 20 | 25.1701 | 0.239706 | 0.489598 | 28.3319 | 0.41084 | 0.640968 |
| mixed-1 | bytehound | 20 | 640.449 | 623.506 | 24.9701 | 903.276 | 621.053 | 24.9209 |
| mixed-1 | heaptrack | 20 | 306.758 | 21.8765 | 4.67723 | 335.939 | 25.7768 | 5.07709 |
| mixed-2 | glibc | 20 | 54.3691 | 11.7469 | 3.42738 | 56.8767 | 11.2817 | 3.35883 |
| mixed-2 | memhawk-exact | 20 | 125.376 | 16.2501 | 4.03114 | 137.224 | 17.0403 | 4.12799 |
| mixed-2 | memhawk-sampled | 20 | 63.3653 | 8.27906 | 2.87734 | 75.5754 | 8.56814 | 2.92714 |
| mixed-2 | memhawk-exact-jemalloc | 20 | 135.174 | 56.2765 | 7.50177 | 147.281 | 57.5843 | 7.58843 |
| mixed-2 | memhawk-sampled-jemalloc | 20 | 74.3602 | 5.79781 | 2.40786 | 86.5013 | 8.92453 | 2.9874 |
| mixed-2 | jemalloc-sampled | 20 | 81.6214 | 10.7318 | 3.27594 | 84.7216 | 11.0578 | 3.32533 |
| mixed-2 | jemalloc-off | 20 | 57.0533 | 6.98636 | 2.64317 | 59.721 | 7.35659 | 2.7123 |
| mixed-2 | tcmalloc | 20 | 498.697 | 110.279 | 10.5014 | 502.855 | 109.664 | 10.4721 |
| mixed-2 | tcmalloc-off | 20 | 14.3482 | 0.84849 | 0.921135 | 17.7445 | 1.37986 | 1.17468 |
| mixed-2 | bytehound | 20 | 383.039 | 100.181 | 10.0091 | 715.267 | 120.346 | 10.9702 |
| mixed-2 | heaptrack | 20 | 321.659 | 53.8348 | 7.33722 | 349.235 | 48.1934 | 6.94215 |
| mixed-3 | glibc | 20 | 38.9382 | 2.54674 | 1.59585 | 41.089 | 2.62417 | 1.61993 |
| mixed-3 | memhawk-exact | 20 | 91.3821 | 13.0331 | 3.61013 | 103.226 | 14.7251 | 3.83732 |
| mixed-3 | memhawk-sampled | 20 | 45.9754 | 1.02395 | 1.01191 | 58.1058 | 1.15382 | 1.07416 |
| mixed-3 | memhawk-exact-jemalloc | 20 | 99.489 | 5.79804 | 2.40791 | 111.288 | 6.54611 | 2.55854 |
| mixed-3 | memhawk-sampled-jemalloc | 20 | 55.5858 | 7.93146 | 2.81629 | 67.3875 | 8.84651 | 2.97431 |
| mixed-3 | jemalloc-sampled | 20 | 60.9433 | 8.53806 | 2.922 | 64.0003 | 8.60416 | 2.93329 |
| mixed-3 | jemalloc-off | 20 | 42.1506 | 9.75862 | 3.12388 | 44.6931 | 9.54274 | 3.08913 |
| mixed-3 | tcmalloc | 20 | 599.992 | 14.9766 | 3.86997 | 606.007 | 28.195 | 5.3099 |
| mixed-3 | tcmalloc-off | 20 | 10.9168 | 0.563692 | 0.750794 | 14.5074 | 0.858648 | 0.926633 |
| mixed-3 | bytehound | 20 | 341.05 | 113.697 | 10.6629 | 751.217 | 269.753 | 16.4242 |
| mixed-3 | heaptrack | 20 | 339.041 | 38.0632 | 6.16954 | 368.763 | 69.9619 | 8.36432 |
| mixed-4 | glibc | 20 | 33.4415 | 128.752 | 11.3469 | 35.4142 | 135.255 | 11.6299 |
| mixed-4 | memhawk-exact | 20 | 69.6873 | 15.573 | 3.94626 | 81.3275 | 16.4743 | 4.05886 |
| mixed-4 | memhawk-sampled | 20 | 37.0742 | 18.3389 | 4.28239 | 50.0083 | 18.3206 | 4.28026 |
| mixed-4 | memhawk-exact-jemalloc | 20 | 78.5981 | 41.8782 | 6.47134 | 90.4774 | 47.2476 | 6.87369 |
| mixed-4 | memhawk-sampled-jemalloc | 20 | 41.7712 | 1.08069 | 1.03956 | 53.3896 | 1.26202 | 1.1234 |
| mixed-4 | jemalloc-sampled | 20 | 49.0295 | 48.333 | 6.9522 | 51.8249 | 49.6105 | 7.04348 |
| mixed-4 | jemalloc-off | 20 | 32.9154 | 14.3275 | 3.78516 | 35.251 | 14.034 | 3.74619 |
| mixed-4 | tcmalloc | 20 | 645.35 | 17.0441 | 4.12845 | 650.397 | 18.0052 | 4.24325 |
| mixed-4 | tcmalloc-off | 20 | 8.7153 | 0.187693 | 0.433235 | 12.3215 | 0.297608 | 0.545534 |
| mixed-4 | bytehound | 20 | 380.105 | 82.1974 | 9.06628 | 769.281 | 182.036 | 13.4921 |
| mixed-4 | heaptrack | 20 | 359.507 | 179.06 | 13.3813 | 388.765 | 206.885 | 14.3835 |
| mixed-5 | glibc | 20 | 37.6717 | 3.62501 | 1.90395 | 39.7045 | 3.7293 | 1.93114 |
| mixed-5 | memhawk-exact | 20 | 80.8291 | 20.9912 | 4.58162 | 92.2028 | 20.2601 | 4.50112 |
| mixed-5 | memhawk-sampled | 20 | 44.431 | 9.41066 | 3.06768 | 56.6503 | 9.16297 | 3.02704 |
| mixed-5 | memhawk-exact-jemalloc | 20 | 85.7774 | 23.7023 | 4.8685 | 97.9366 | 24.4086 | 4.94051 |
| mixed-5 | memhawk-sampled-jemalloc | 20 | 50.7374 | 7.99274 | 2.82714 | 62.4363 | 8.33689 | 2.88737 |
| mixed-5 | jemalloc-sampled | 20 | 54.9143 | 7.06975 | 2.6589 | 57.7223 | 7.48833 | 2.73648 |
| mixed-5 | jemalloc-off | 20 | 39.4259 | 3.14936 | 1.77464 | 41.7878 | 3.32185 | 1.82259 |
| mixed-5 | tcmalloc | 20 | 840.904 | 135.432 | 11.6375 | 845.851 | 138.828 | 11.7825 |
| mixed-5 | tcmalloc-off | 20 | 12.4018 | 1.57186 | 1.25374 | 14.9688 | 2.12371 | 1.4573 |
| mixed-5 | bytehound | 20 | 389.734 | 96.6633 | 9.83175 | 763.657 | 258.31 | 16.072 |
| mixed-5 | heaptrack | 20 | 380.765 | 52.0843 | 7.21695 | 408.887 | 52.2622 | 7.22926 |
| mixed-6 | glibc | 20 | 34.5908 | 7.23543 | 2.68988 | 36.5168 | 7.42445 | 2.72478 |
| mixed-6 | memhawk-exact | 20 | 76.3094 | 18.1398 | 4.25909 | 87.7919 | 19.4335 | 4.40835 |
| mixed-6 | memhawk-sampled | 20 | 39.7207 | 8.51166 | 2.91747 | 51.9359 | 9.11499 | 3.0191 |
| mixed-6 | memhawk-exact-jemalloc | 20 | 83.8858 | 22.9897 | 4.79476 | 96.8339 | 25.8354 | 5.08286 |
| mixed-6 | memhawk-sampled-jemalloc | 20 | 47.5422 | 9.54685 | 3.0898 | 59.2531 | 10.9984 | 3.31638 |
| mixed-6 | jemalloc-sampled | 20 | 52.7714 | 17.8058 | 4.21969 | 55.5233 | 18.208 | 4.26708 |
| mixed-6 | jemalloc-off | 20 | 37.5624 | 7.05923 | 2.65692 | 39.8178 | 7.07227 | 2.65937 |
| mixed-6 | tcmalloc | 20 | 1043.13 | 148.903 | 12.2026 | 1048.41 | 148.692 | 12.1939 |
| mixed-6 | tcmalloc-off | 20 | 11.9173 | 1.49792 | 1.2239 | 14.6162 | 1.77315 | 1.3316 |
| mixed-6 | bytehound | 20 | 362.316 | 81.0749 | 9.00416 | 786.114 | 274.179 | 16.5583 |
| mixed-6 | heaptrack | 20 | 384.287 | 61.1935 | 7.82263 | 412.8 | 62.1223 | 7.88177 |
| hot-1 | glibc | 20 | 6.02442 | 0.522821 | 0.723064 | 7.21538 | 0.593508 | 0.770395 |
| hot-1 | memhawk-exact | 20 | 108.632 | 20.5186 | 4.52974 | 119.475 | 27.3723 | 5.23185 |
| hot-1 | memhawk-sampled | 20 | 12.784 | 1.08638 | 1.04229 | 22.9686 | 1.49024 | 1.22076 |
| hot-1 | memhawk-exact-jemalloc | 20 | 109.183 | 53.2254 | 7.29557 | 120.34 | 55.2377 | 7.43221 |
| hot-1 | memhawk-sampled-jemalloc | 20 | 14.9812 | 9.64731 | 3.10601 | 25.6435 | 10.7011 | 3.27126 |
| hot-1 | jemalloc-sampled | 20 | 5.53489 | 0.212574 | 0.461057 | 7.24768 | 0.395324 | 0.628748 |
| hot-1 | jemalloc-off | 20 | 5.46729 | 0.51603 | 0.718352 | 6.84016 | 0.580187 | 0.7617 |
| hot-1 | tcmalloc | 20 | 257.622 | 159.659 | 12.6356 | 261.568 | 158.351 | 12.5838 |
| hot-1 | tcmalloc-off | 20 | 5.73969 | 0.489111 | 0.699364 | 8.48888 | 0.733336 | 0.85635 |
| hot-1 | bytehound | 20 | 446.555 | 190.121 | 13.7884 | 702.027 | 173.38 | 13.1674 |
| hot-1 | heaptrack | 20 | 128.686 | 11.7073 | 3.4216 | 145.505 | 19.3138 | 4.39475 |
| sites-1024 | glibc | 20 | 15.0445 | 0.857908 | 0.926233 | 16.4001 | 0.986881 | 0.993419 |
| sites-1024 | memhawk-exact | 20 | 224.502 | 123.801 | 11.1266 | 236.431 | 154.488 | 12.4293 |
| sites-1024 | memhawk-sampled | 20 | 20.8866 | 1.24756 | 1.11694 | 31.3044 | 1.5665 | 1.2516 |
| sites-1024 | memhawk-exact-jemalloc | 20 | 223.736 | 61.1876 | 7.82225 | 235.633 | 59.2863 | 7.69976 |
| sites-1024 | memhawk-sampled-jemalloc | 20 | 21.4996 | 0.466008 | 0.682648 | 32.2187 | 0.660641 | 0.812799 |
| sites-1024 | jemalloc-sampled | 20 | 15.657 | 0.930034 | 0.964383 | 17.4393 | 1.02387 | 1.01186 |
| sites-1024 | jemalloc-off | 20 | 16.0928 | 0.455963 | 0.67525 | 17.5705 | 0.473284 | 0.687956 |
| sites-1024 | tcmalloc | 20 | 200.284 | 28.9567 | 5.38114 | 204.75 | 28.3341 | 5.32298 |
| sites-1024 | tcmalloc-off | 20 | 15.7083 | 0.256903 | 0.506856 | 18.3995 | 0.263328 | 0.513155 |
| sites-1024 | bytehound | 20 | 342.463 | 59.4135 | 7.70801 | 599.961 | 81.5043 | 9.02798 |
| sites-1024 | heaptrack | 20 | 135.101 | 6.85401 | 2.61802 | 151.165 | 7.80317 | 2.79342 |

## Earlier powersave campaigns

Measured November 28, 2026 with the `ReleaseWithTests` build. The tables cover all seven profiler and allocator configurations in the full sweep and the independent repeat. The repeat used a different trial order and reran the one-, four-, and six-worker mixed cases and both one-worker controls.

### Host and run settings

| Setting | Value |
| --- | --- |
| CPU | Intel Core i7-1165G7, 11th generation, x86-64 |
| Topology | 1 socket, 4 cores, 8 logical CPUs, 2 logical CPUs per core |
| CPU affinity | Logical CPUs 0–3, one logical CPU on each physical core |
| Frequency | 2.80 GHz base, up to 4.70 GHz, 400 MHz hardware-reported minimum |
| Cache | 192 KiB L1 data and 128 KiB L1 instruction across four cores, 5 MiB L2 total, 12 MiB L3 |
| CPU governor recorded at launch | `powersave` in both campaign manifests |
| OS and kernel | Arch Linux, Linux `7.2.15-arch1-1` |
| Compiler | Clang 23.1.4 |
| Allocators | glibc 2.44 and jemalloc 5.4.0 |
| Sampling setup | 512 KiB mean interval and a 32-frame limit in both native jemalloc and MemHawk |
| Runs per case and configuration | 20 measured runs after 3 warmups |

Topology, cache, and frequency limits are host readings. Clock speeds and energy-performance preferences during the campaigns are unknown. Five and six workers share the same four pinned CPUs. Chained configurations preload MemHawk first and run jemalloc profiling off underneath. [Sampling settings](README.md#run-a-campaign)

### How to read the tables

Each mean and sample variance uses the successful measured runs in that row. Variance uses the sample denominator `n − 1` and is in ms². SD is the sample standard deviation in ms. Workload timing covers the measured worker interval. Capture timing covers launch through process exit, including capture finalization when enabled.

The mixed workload requests 14,215,775,400 bytes over 1,228,800 allocations at every worker count. `hot-1` runs one million 64-byte allocations from one site. `sites-1024` runs 750,000 allocations across 1,024 sites.

These campaigns used the xorshift-based mixed schedule and included live-slot setup in the mixed worker time. The current benchmark generates a different stream and moves scratch setup before timing. Use the executable hash recorded in each campaign for historical comparisons. [Mixed workload implementation](bench_mixed.cpp)

### Full sweep

1,120 measured runs with trial order seed `20261128`.

| Case | Mode | Samples | Workload mean (ms) | Workload variance (ms²) | Workload SD (ms) | Capture mean (ms) | Capture variance (ms²) | Capture SD (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| mixed-1 | glibc | 20 | 104.097 | 11.8537 | 3.44292 | 106.78 | 12.0478 | 3.471 |
| mixed-1 | memhawk-exact | 20 | 244.965 | 38.7034 | 6.2212 | 257.408 | 57.7476 | 7.59918 |
| mixed-1 | memhawk-sampled | 20 | 123.066 | 15.7675 | 3.97084 | 135.237 | 15.463 | 3.9323 |
| mixed-1 | memhawk-exact-jemalloc | 20 | 271.48 | 65.3501 | 8.08394 | 284.478 | 68.6005 | 8.28254 |
| mixed-1 | memhawk-sampled-jemalloc | 20 | 147.561 | 10.1512 | 3.1861 | 160.492 | 15.8518 | 3.98143 |
| mixed-1 | jemalloc-sampled | 20 | 156.288 | 72.8642 | 8.53605 | 159.784 | 78.0697 | 8.83571 |
| mixed-1 | jemalloc-off | 20 | 104.841 | 3.9609 | 1.9902 | 107.555 | 4.27507 | 2.06762 |
| mixed-2 | glibc | 20 | 55.9438 | 3.55544 | 1.88559 | 58.2062 | 4.04329 | 2.01079 |
| mixed-2 | memhawk-exact | 20 | 130.653 | 18.2888 | 4.27654 | 142.534 | 17.6549 | 4.20177 |
| mixed-2 | memhawk-sampled | 20 | 67.1571 | 10.8521 | 3.29426 | 79.1614 | 11.1519 | 3.33945 |
| mixed-2 | memhawk-exact-jemalloc | 20 | 144.907 | 34.9455 | 5.91147 | 156.865 | 36.2344 | 6.0195 |
| mixed-2 | memhawk-sampled-jemalloc | 20 | 80.4162 | 11.8834 | 3.44723 | 92.6214 | 12.6801 | 3.56091 |
| mixed-2 | jemalloc-sampled | 20 | 84.4326 | 5.89974 | 2.42894 | 87.5601 | 6.16466 | 2.48287 |
| mixed-2 | jemalloc-off | 20 | 58.1532 | 0.941826 | 0.970477 | 60.7738 | 0.822734 | 0.907047 |
| mixed-3 | glibc | 20 | 39.1258 | 5.99027 | 2.4475 | 41.2947 | 5.98751 | 2.44694 |
| mixed-3 | memhawk-exact | 20 | 93.8268 | 98.5472 | 9.92709 | 105.724 | 105.888 | 10.2902 |
| mixed-3 | memhawk-sampled | 20 | 46.7187 | 10.8914 | 3.30021 | 59.0492 | 12.8212 | 3.58067 |
| mixed-3 | memhawk-exact-jemalloc | 20 | 100.389 | 19.5485 | 4.42137 | 112.147 | 20.314 | 4.50711 |
| mixed-3 | memhawk-sampled-jemalloc | 20 | 56.0385 | 16.9826 | 4.121 | 67.8134 | 25.5502 | 5.05472 |
| mixed-3 | jemalloc-sampled | 20 | 59.1665 | 0.8866 | 0.941595 | 62.0659 | 1.16303 | 1.07844 |
| mixed-3 | jemalloc-off | 20 | 40.9365 | 3.38199 | 1.83902 | 43.3053 | 3.52695 | 1.87802 |
| mixed-4 | glibc | 20 | 31.9472 | 24.4146 | 4.94111 | 33.9876 | 24.7533 | 4.97527 |
| mixed-4 | memhawk-exact | 20 | 77.3819 | 262.38 | 16.1982 | 89.736 | 320.689 | 17.9078 |
| mixed-4 | memhawk-sampled | 20 | 36.6735 | 13.3771 | 3.65747 | 49.1386 | 14.5596 | 3.8157 |
| mixed-4 | memhawk-exact-jemalloc | 20 | 79.5576 | 159.608 | 12.6336 | 91.795 | 194.564 | 13.9486 |
| mixed-4 | memhawk-sampled-jemalloc | 20 | 44.5546 | 69.5151 | 8.33757 | 57.2563 | 82.4454 | 9.07995 |
| mixed-4 | jemalloc-sampled | 20 | 50.771 | 75.1831 | 8.67082 | 53.6198 | 81.1329 | 9.00738 |
| mixed-4 | jemalloc-off | 20 | 37.6389 | 73.8018 | 8.5908 | 40.0089 | 75.9198 | 8.71319 |
| mixed-5 | glibc | 20 | 36.0424 | 4.93072 | 2.22052 | 38.1449 | 4.77889 | 2.18607 |
| mixed-5 | memhawk-exact | 20 | 80.3479 | 58.4848 | 7.64753 | 92.015 | 58.6104 | 7.65574 |
| mixed-5 | memhawk-sampled | 20 | 41.5163 | 4.79894 | 2.19065 | 53.8867 | 6.61354 | 2.57168 |
| mixed-5 | memhawk-exact-jemalloc | 20 | 87.5059 | 37.6 | 6.13188 | 100.107 | 47.579 | 6.89775 |
| mixed-5 | memhawk-sampled-jemalloc | 20 | 48.1794 | 13.3214 | 3.64984 | 60.1665 | 16.2547 | 4.03172 |
| mixed-5 | jemalloc-sampled | 20 | 55.5257 | 21.326 | 4.618 | 58.3463 | 21.3999 | 4.626 |
| mixed-5 | jemalloc-off | 20 | 37.6587 | 10.1534 | 3.18645 | 39.9666 | 11.6333 | 3.41076 |
| mixed-6 | glibc | 20 | 37.7094 | 13.3588 | 3.65497 | 39.8546 | 13.5635 | 3.68287 |
| mixed-6 | memhawk-exact | 20 | 85.4643 | 34.8202 | 5.90087 | 97.8975 | 39.5775 | 6.29106 |
| mixed-6 | memhawk-sampled | 20 | 43.006 | 4.62282 | 2.15007 | 56.5455 | 6.45789 | 2.54124 |
| mixed-6 | memhawk-exact-jemalloc | 20 | 92.182 | 72.5205 | 8.5159 | 104.911 | 75.4917 | 8.6886 |
| mixed-6 | memhawk-sampled-jemalloc | 20 | 51.0376 | 18.9836 | 4.35702 | 64.0945 | 20.4864 | 4.52619 |
| mixed-6 | jemalloc-sampled | 20 | 55.734 | 14.3419 | 3.78707 | 58.6493 | 14.9948 | 3.87231 |
| mixed-6 | jemalloc-off | 20 | 39.4225 | 9.66712 | 3.1092 | 41.8533 | 9.06564 | 3.01092 |
| hot-1 | glibc | 20 | 6.15605 | 0.0600106 | 0.244971 | 7.40716 | 0.0574041 | 0.239592 |
| hot-1 | memhawk-exact | 20 | 113.714 | 40.7807 | 6.38598 | 124.545 | 39.634 | 6.29556 |
| hot-1 | memhawk-sampled | 20 | 13.1106 | 1.50443 | 1.22655 | 23.1766 | 1.73436 | 1.31695 |
| hot-1 | memhawk-exact-jemalloc | 20 | 113.193 | 9.22313 | 3.03696 | 124.339 | 9.48487 | 3.07975 |
| hot-1 | memhawk-sampled-jemalloc | 20 | 14.9484 | 2.94467 | 1.716 | 26.0507 | 4.54217 | 2.13124 |
| hot-1 | jemalloc-sampled | 20 | 5.6696 | 0.0606247 | 0.246221 | 7.20959 | 0.0586303 | 0.242137 |
| hot-1 | jemalloc-off | 20 | 5.49573 | 0.106938 | 0.327014 | 6.99822 | 0.149657 | 0.386855 |
| sites-1024 | glibc | 20 | 14.9535 | 0.179192 | 0.423311 | 16.2761 | 0.205711 | 0.453553 |
| sites-1024 | memhawk-exact | 20 | 232.179 | 31.3171 | 5.59617 | 243.824 | 28.6795 | 5.35533 |
| sites-1024 | memhawk-sampled | 20 | 21.3385 | 0.71879 | 0.847815 | 31.9472 | 2.38838 | 1.54544 |
| sites-1024 | memhawk-exact-jemalloc | 20 | 233.62 | 31.6291 | 5.62398 | 245.6 | 32.0807 | 5.66398 |
| sites-1024 | memhawk-sampled-jemalloc | 20 | 22.3375 | 0.619943 | 0.787365 | 33.5212 | 1.19847 | 1.09475 |
| sites-1024 | jemalloc-sampled | 20 | 16.1301 | 1.0309 | 1.01533 | 17.9461 | 1.17802 | 1.08537 |
| sites-1024 | jemalloc-off | 20 | 15.6079 | 0.158197 | 0.397739 | 17.1041 | 0.184562 | 0.429607 |

### Independent repeat

700 measured runs with trial order seed `31875`.

| Case | Mode | Samples | Workload mean (ms) | Workload variance (ms²) | Workload SD (ms) | Capture mean (ms) | Capture variance (ms²) | Capture SD (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| mixed-1 | glibc | 20 | 102.131 | 3.01817 | 1.73729 | 104.818 | 3.19539 | 1.78756 |
| mixed-1 | memhawk-exact | 20 | 247.725 | 53.9321 | 7.34385 | 259.657 | 53.8038 | 7.33511 |
| mixed-1 | memhawk-sampled | 20 | 122.868 | 10.6527 | 3.26384 | 135.178 | 13.0929 | 3.61841 |
| mixed-1 | memhawk-exact-jemalloc | 20 | 269.04 | 52.3715 | 7.23682 | 281.824 | 64.1224 | 8.00764 |
| mixed-1 | memhawk-sampled-jemalloc | 20 | 147.066 | 13.1083 | 3.62053 | 159.693 | 15.566 | 3.94538 |
| mixed-1 | jemalloc-sampled | 20 | 153.666 | 11.8585 | 3.44362 | 157.224 | 11.9386 | 3.45523 |
| mixed-1 | jemalloc-off | 20 | 106.592 | 26.46 | 5.14393 | 109.203 | 25.5216 | 5.05189 |
| mixed-4 | glibc | 20 | 30.3207 | 12.1095 | 3.47987 | 32.3482 | 12.1 | 3.47851 |
| mixed-4 | memhawk-exact | 20 | 69.1339 | 13.607 | 3.68877 | 80.6968 | 15.3573 | 3.91884 |
| mixed-4 | memhawk-sampled | 20 | 34.7201 | 0.299657 | 0.547409 | 46.7863 | 0.784337 | 0.885628 |
| mixed-4 | memhawk-exact-jemalloc | 20 | 76.5015 | 93.9082 | 9.69062 | 88.8651 | 96.1732 | 9.80679 |
| mixed-4 | memhawk-sampled-jemalloc | 20 | 41.2546 | 19.0844 | 4.36857 | 52.9089 | 19.6096 | 4.42828 |
| mixed-4 | jemalloc-sampled | 20 | 46.5177 | 20.6127 | 4.54013 | 49.4168 | 21.0825 | 4.59156 |
| mixed-4 | jemalloc-off | 20 | 34.6921 | 35.5031 | 5.95845 | 37.0898 | 36.0322 | 6.00268 |
| mixed-6 | glibc | 20 | 33.9419 | 4.52605 | 2.12745 | 35.9484 | 4.9097 | 2.21578 |
| mixed-6 | memhawk-exact | 20 | 77.2304 | 28.599 | 5.3478 | 88.9087 | 32.6932 | 5.7178 |
| mixed-6 | memhawk-sampled | 20 | 40.8686 | 13.8131 | 3.7166 | 53.3013 | 16.2721 | 4.03387 |
| mixed-6 | memhawk-exact-jemalloc | 20 | 87.8671 | 79.3756 | 8.9093 | 99.8449 | 80.6779 | 8.98209 |
| mixed-6 | memhawk-sampled-jemalloc | 20 | 48.7788 | 33.155 | 5.75804 | 60.5068 | 38.8911 | 6.23627 |
| mixed-6 | jemalloc-sampled | 20 | 52.9635 | 20.3523 | 4.51135 | 55.6477 | 20.3386 | 4.50983 |
| mixed-6 | jemalloc-off | 20 | 37.6792 | 13.22 | 3.63593 | 39.9995 | 13.8714 | 3.72443 |
| hot-1 | glibc | 20 | 6.14363 | 0.0398628 | 0.199657 | 7.35959 | 0.0564667 | 0.237627 |
| hot-1 | memhawk-exact | 20 | 114.027 | 22.1024 | 4.70132 | 125.179 | 22.7313 | 4.76773 |
| hot-1 | memhawk-sampled | 20 | 12.7365 | 0.0597277 | 0.244392 | 23.6603 | 4.99074 | 2.234 |
| hot-1 | memhawk-exact-jemalloc | 20 | 115.831 | 19.7905 | 4.44865 | 126.928 | 19.6556 | 4.43347 |
| hot-1 | memhawk-sampled-jemalloc | 20 | 14.3172 | 0.190671 | 0.436659 | 24.9357 | 0.377183 | 0.614152 |
| hot-1 | jemalloc-sampled | 20 | 5.68643 | 0.0580408 | 0.240917 | 7.30859 | 0.0802733 | 0.283326 |
| hot-1 | jemalloc-off | 20 | 5.8517 | 1.74781 | 1.32205 | 7.39129 | 1.96875 | 1.40312 |
| sites-1024 | glibc | 20 | 15.0484 | 0.165785 | 0.407167 | 16.3393 | 0.206221 | 0.454116 |
| sites-1024 | memhawk-exact | 20 | 233.061 | 39.8855 | 6.3155 | 244.315 | 39.5953 | 6.29248 |
| sites-1024 | memhawk-sampled | 20 | 21.8128 | 1.99212 | 1.41142 | 32.1215 | 2.48316 | 1.5758 |
| sites-1024 | memhawk-exact-jemalloc | 20 | 238.098 | 66.9846 | 8.18441 | 250.48 | 71.0356 | 8.42826 |
| sites-1024 | memhawk-sampled-jemalloc | 20 | 22.4662 | 2.04543 | 1.43018 | 33.3379 | 2.20325 | 1.48433 |
| sites-1024 | jemalloc-sampled | 20 | 16.0287 | 0.274407 | 0.523839 | 17.8474 | 0.377495 | 0.614406 |
| sites-1024 | jemalloc-off | 20 | 15.6044 | 0.0939233 | 0.306469 | 17.2097 | 0.119274 | 0.34536 |

## Regenerate from saved runs

```sh
python3 -B tests/perf/print_data.py out/perf/performance-governor-2026-11-28
python3 -B tests/perf/print_data.py out/perf/sampled-chain-post-refactor-2026-11-28
python3 -B tests/perf/print_data.py out/perf/sampled-chain-post-refactor-repeat-2026-11-28
```
