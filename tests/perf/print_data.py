#!/usr/bin/env python3
"""Rebuild a benchmark report from the saved manifest and samples."""

import argparse
import json
import math
import random
import statistics
from collections import defaultdict
from pathlib import Path


def read_campaign(
    directory: Path, *, include_warmups: bool = False
) -> tuple[dict, dict]:
    manifest = json.loads((directory / "manifest.json").read_text())
    groups = defaultdict(list)
    with (directory / "runs.jsonl").open() as samples:
        for line in samples:
            row = json.loads(line)
            if include_warmups or not row["warmup"]:
                groups[row["case"], row["mode"]].append(row)
    return manifest, groups


def fixed_work_point(
    rows: list[dict], min_samples: int
) -> tuple[int, tuple[int, int, int], float] | None:
    samples = [row for row in rows if not row["warmup"] and row["status"] == "ok"]
    if len(samples) < min_samples:
        return None
    work = {
        (row["threads"], row["allocations"], row["frees"], row["requested_bytes"])
        for row in samples
    }
    if len(work) != 1:
        return None
    workers, allocations, frees, requested_bytes = work.pop()
    return (
        workers,
        (allocations, frees, requested_bytes),
        statistics.median(row["workload_ns"] for row in samples),
    )


def paired_interval(ratios: list[float]) -> tuple[float, float, float]:
    rng = random.Random(9371)
    estimates = sorted(
        statistics.median(rng.choices(ratios, k=len(ratios))) for _ in range(2000)
    )
    return statistics.median(ratios), estimates[50], estimates[1949]


def timing_statistics(timings_ns: list[int]) -> tuple[str, str, str]:
    if not timings_ns:
        return "—", "—", "—"
    mean_ms = f"{statistics.mean(timings_ns) / 1e6:.6g}"
    if len(timings_ns) == 1:
        return mean_ms, "—", "—"
    variance_ms2 = statistics.variance(timings_ns) / 1e12
    return mean_ms, f"{variance_ms2:.6g}", f"{math.sqrt(variance_ms2):.6g}"


def capture_statistics(samples: list[dict]) -> tuple[str, str]:
    if not samples:
        return "—", "—"
    size = statistics.median(row["output_bytes"] for row in samples)
    files = "—"
    if all(row.get("captures") is not None for row in samples):
        files = f"{statistics.median(len(row['captures']) for row in samples):g}"
    return files, f"{size / 1024:,.2f}"


def capture_table(directory: Path, case: str) -> str:
    manifest, groups = read_campaign(directory)
    if not any(spec["id"] == case for spec in manifest["cases"]):
        raise ValueError(f"unknown campaign case: {case}")
    lines = [
        "| Mode | Capture files | Total capture size (KiB) |",
        "| --- | ---: | ---: |",
    ]
    for spec in manifest["modes"]:
        mode = spec["name"]
        samples = [row for row in groups[case, mode] if row["status"] == "ok"]
        files, size = capture_statistics(samples)
        lines.append(f"| {mode} | {files} | {size} |")
    return "\n".join(lines) + "\n"


def scaling_table(manifest: dict, groups: dict) -> list[str]:
    series = defaultdict(dict)
    for case in manifest["cases"]:
        if not case.get("scale_group"):
            continue
        for mode in manifest["modes"]:
            point = fixed_work_point(
                groups[case["id"], mode["name"]], manifest["min_pairs"]
            )
            if point is None:
                continue
            workers, totals, elapsed = point
            series[case["scale_group"], mode["name"]][workers] = (elapsed, totals)

    lines = []
    for (group, mode), cases in series.items():
        if 1 not in cases:
            continue
        single, expected = cases[1]
        for workers, (elapsed, totals) in sorted(cases.items()):
            speedup = (
                f"{single / elapsed:.2f}×" if totals == expected else "Different work"
            )
            lines.append(
                f"| {group} | {mode} | {workers} | {elapsed / 1e6:.3f} | {speedup} |"
            )
    if not lines:
        return []
    return [
        "",
        "| Scale group | Mode | Workers | Median workload ms | Speedup vs own 1 worker |",
        "| --- | --- | ---: | ---: | ---: |",
        *lines,
    ]


def report(directory: Path) -> str:
    manifest, groups = read_campaign(directory, include_warmups=True)
    lines = ["| Mode | Capability | Version |", "| --- | --- | --- |"]
    for mode in manifest["modes"]:
        lines.append(
            f"| {mode['name']} | {mode['capability']} | {mode['version'] or 'see capture manifest'} |"
        )
    for mode, reason in manifest["unavailable"].items():
        lines.append(f"| {mode} | Unavailable | {reason} |")
    if governors := manifest.get("power_governors"):
        lines.extend(
            ["", f"CPU governors recorded at launch were `{' / '.join(governors)}`."]
        )
    if preferences := manifest.get("energy_performance_preferences"):
        lines.extend(
            [
                "",
                f"CPU energy-performance preferences at launch were `{' / '.join(preferences)}`.",
            ]
        )
    if "available_physical_cores" in manifest:
        lines.extend(
            [
                "",
                f"CPU affinity covered {manifest['available_physical_cores']} physical cores.",
            ]
        )
    if manifest.get("save_captures") is False:
        lines.extend(
            [
                "",
                "The runner records capture sizes and file counts before removing native capture files.",
            ]
        )
    lines.extend(
        [
            "",
            "Capture file counts and total sizes are medians over successful measured runs.",
            "",
            "| Case | Mode | Runs | Workload ms | Capture ms | M alloc/s | Peak RSS MiB | Capture files | Capture KiB | vs glibc |",
            "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
        ]
    )
    variability = []
    comparisons = []
    incomplete = []
    for case in manifest["cases"]:
        name = case["id"]
        good = {}
        for mode in manifest["modes"]:
            key = mode["name"]
            good[key] = {
                row["block"]: row
                for row in groups[name, key]
                if not row["warmup"] and row["status"] == "ok"
            }
        baseline = good.get("glibc", {})
        for mode, samples in good.items():
            rows = groups[name, mode]
            timed_out = sum(bool(row.get("timed_out")) for row in rows)
            skipped = sum(row["status"] == "skipped" for row in rows)
            failed = sum(row["status"] == "failed" for row in rows) - timed_out
            if timed_out or skipped or failed:
                incomplete.append(
                    f"| {name} | {mode} | {timed_out} | {skipped} | {failed} |"
                )
            total = sum(not row["warmup"] for row in rows)
            counts = f"{len(samples)}/{total}"
            workload_times = [row["workload_ns"] for row in samples.values()]
            capture_times = [row["capture_ns"] for row in samples.values()]
            timings = (
                *timing_statistics(workload_times),
                *timing_statistics(capture_times),
            )
            variability.append(
                f"| {name} | {mode} | {len(samples)} | {' | '.join(timings)} |"
            )
            if not samples:
                lines.append(
                    f"| {name} | {mode} | {counts} | — | — | — | — | — | — | — |"
                )
                continue
            elapsed = statistics.median(workload_times)
            capture = statistics.median(capture_times)
            rss = statistics.median(row["peak_rss_kib"] for row in samples.values())
            files, size = capture_statistics(list(samples.values()))
            rate = statistics.median(
                row["allocations"] * 1000 / row["workload_ns"]
                for row in samples.values()
            )
            shared = samples.keys() & baseline.keys()
            slowdown = (
                statistics.median(
                    samples[i]["workload_ns"] / baseline[i]["workload_ns"]
                    for i in shared
                )
                if shared
                else None
            )
            scaled = f"{slowdown:.2f}×" if slowdown else "—"
            lines.append(
                f"| {name} | {mode} | {counts} | {elapsed / 1e6:.3f} | {capture / 1e6:.3f} | "
                f"{rate:.2f} | {rss / 1024:.2f} | {files} | {size} | {scaled} |"
            )
        for spec in manifest["modes"]:
            mode = spec["name"]
            for reference in spec["compare_to"]:
                if reference not in good:
                    continue
                matched = sorted(good[mode].keys() & good[reference].keys())
                if len(matched) < max(3, manifest["min_pairs"]):
                    comparisons.append(
                        f"| {name} | {mode} / {reference} | {len(matched)} | "
                        "— | Inconclusive | — | Inconclusive |"
                    )
                    continue
                timing_comparisons = []
                for field in ("workload_ns", "capture_ns"):
                    ratios = [
                        good[mode][i][field] / good[reference][i][field]
                        for i in matched
                    ]
                    median, low, high = paired_interval(ratios)
                    direction = (
                        reference if low > 1 else mode if high < 1 else "Inconclusive"
                    )
                    timing_comparisons.extend(
                        (f"{median:.2f}× [{low:.2f}, {high:.2f}]", direction)
                    )
                comparisons.append(
                    f"| {name} | {mode} / {reference} | {len(matched)} | "
                    f"{' | '.join(timing_comparisons)} |"
                )
    if skipped_cases := manifest.get("skipped_cases"):
        lines.extend(
            ["", "### Skipped cases", "", "| Case | Reason |", "| --- | --- |"]
        )
        lines.extend(f"| {case} | {reason} |" for case, reason in skipped_cases.items())
    if incomplete:
        lines.extend(
            [
                "",
                "### Incomplete runs",
                "",
                "Counts include warmups and measured runs.",
                "",
                "| Case | Mode | Timed out | Skipped after timeout | Other failures |",
                "| --- | --- | ---: | ---: | ---: |",
                *incomplete,
            ]
        )
    lines.extend(
        [
            "",
            "### Timing variability",
            "",
            "Means use all successful measured runs. Sample variance uses n − 1 in the denominator, "
            "and SD is the sample standard deviation. Variance and SD require at least two samples.",
            "",
            "| Case | Mode | Samples | Workload mean (ms) | Workload variance (ms²) | Workload SD (ms) | "
            "Capture mean (ms) | Capture variance (ms²) | Capture SD (ms) |",
            "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
            *variability,
        ]
    )
    if comparisons:
        lines.extend(
            [
                "",
                "### Paired timing comparisons",
                "",
                "Median time ratios and 95% bootstrap intervals use matched blocks.",
                "",
                "| Case | Mode / reference | Pairs | Workload time ratio | Faster workload | Capture time ratio | Faster capture |",
                "| --- | --- | ---: | ---: | --- | ---: | --- |",
                *comparisons,
            ]
        )
    lines.extend(scaling_table(manifest, groups))
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("campaign", type=Path)
    parser.add_argument(
        "--capture-output",
        metavar="CASE",
        help="print the capture output table for one case",
    )
    args = parser.parse_args()
    try:
        markdown = (
            capture_table(args.campaign, args.capture_output)
            if args.capture_output
            else report(args.campaign)
        )
    except ValueError as error:
        parser.error(str(error))
    print(markdown, end="")
