#!/usr/bin/env python3
"""Plot fixed-work profiler timing ratios by worker count as an SVG."""

import argparse
import math
from collections import defaultdict
from pathlib import Path

from matplotlib import colormaps, rc_context
from matplotlib.figure import Figure
from matplotlib.ticker import MaxNLocator
from print_data import fixed_work_point, read_campaign

MODE_LABELS = {
    "memhawk-exact": "MemHawk exact on glibc",
    "memhawk-exact-jemalloc": "MemHawk exact on jemalloc",
    "memhawk-sampled": "MemHawk sampled on glibc",
    "memhawk-sampled-jemalloc": "MemHawk sampled on jemalloc",
    "jemalloc-sampled": "jemalloc native sampling",
    "jemalloc-off": "jemalloc unprofiled",
    "tcmalloc": "gperftools TCMalloc profiling",
    "tcmalloc-off": "gperftools TCMalloc unprofiled",
    "bytehound": "Bytehound",
    "heaptrack": "Heaptrack",
}


def read_series(
    campaign: Path, group: str | None, against_glibc: bool
) -> tuple[dict, dict, list[int]]:
    manifest, groups = read_campaign(campaign)
    if group is None:
        scale_groups = {
            case["scale_group"] for case in manifest["cases"] if case.get("scale_group")
        }
        if len(scale_groups) != 1:
            raise ValueError(f"{campaign}: select a fixed-work group with --group")
        group = scale_groups.pop()
    timings = defaultdict(dict)
    workloads = {}
    planned_workers = set()
    for case in manifest["cases"]:
        if case.get("scale_group") != group:
            continue
        if count := case["env"].get("THREADS"):
            planned_workers.add(count)
        for mode in manifest["modes"]:
            name = mode["name"]
            point = fixed_work_point(groups[case["id"], name], manifest["min_pairs"])
            if point is None:
                continue
            workers, totals, elapsed = point
            workload = (case["benchmark"], case["env"], totals)
            if (
                workloads.setdefault(workers, workload) != workload
                or workers in timings[name]
            ):
                raise ValueError(
                    f"{campaign}: conflicting workload at {workers} workers in {group}"
                )
            timings[name][workers] = elapsed

    if len({workload[2] for workload in workloads.values()}) > 1:
        raise ValueError(
            f"{campaign}: workload totals change with worker count in {group}"
        )

    series = {}
    baseline = timings.get("glibc", {})
    for name, points in timings.items():
        if against_glibc:
            ratios = {
                n: value / baseline[n] for n, value in points.items() if n in baseline
            }
            if ratios:
                series[name] = ratios
        elif 1 in points and len(points) >= 2:
            series[name] = {n: points[1] / value for n, value in points.items()}

    if not series:
        raise ValueError(f"{campaign}: no comparable fixed-work timings for {group}")
    return series, workloads, sorted(planned_workers | workloads.keys())


def save_svg(
    output: Path,
    series: dict,
    workers: list[int],
    against_glibc: bool,
    overlaid: dict[str, list[int]],
) -> None:
    values = [value for points in series.values() for value in points.values()]
    figure = Figure(figsize=(10.4, 4.7), layout="constrained")
    axes = figure.subplots()

    if against_glibc:
        title = "Workload time relative to unprofiled glibc"
        caption = "Same thread count and campaign · lower is faster · logarithmic scale"
        y_label = "Median time ÷ glibc median time"
        axes.set_yscale("log", base=2)
        axes.set_ylim(min(0.5, min(values) / 1.05), max(2, max(values) * 1.05))
    else:
        title = "Fixed-work speedup by worker count"
        caption = "Relative to the same mode at one thread · higher is faster"
        y_label = "One-thread time ÷ median time"
        axes.set_ylim(0, max(4, max(values) * 1.05))
        axes.yaxis.set_major_locator(MaxNLocator(nbins=8, integer=True))

    figure.suptitle(title, fontweight="bold")
    axes.set_title(caption, fontsize="small")
    ticks = sorted(set(workers).union(*overlaid.values()))
    axes.set(xlabel="Worker threads", ylabel=y_label, xticks=ticks, axisbelow=True)
    axes.yaxis.set_major_formatter("{x:g}×")
    axes.grid(alpha=0.3)
    axes.spines[["top", "right"]].set_visible(False)
    # Each adjacent pair is a dark and light shade. Use the distinct hues first.
    palette = colormaps["tab20"].colors
    axes.set_prop_cycle(color=palette[::2] + palette[1::2])

    for name, points in series.items():
        label = MODE_LABELS.get(name, name)
        if name in overlaid:
            label += " †"
        linestyle = (
            "--" if name in overlaid or (against_glibc and name == "glibc") else "-"
        )
        threads = overlaid.get(name, workers)
        ratios = [points.get(n, math.nan) for n in threads]
        axes.plot(
            threads, ratios, label=label, linestyle=linestyle, marker="o", markersize=4
        )

    axes.legend(loc="upper left", bbox_to_anchor=(1, 1), frameon=False)
    with rc_context({"svg.fonttype": "none", "svg.hashsalt": "memhawk"}):
        figure.savefig(
            output,
            format="svg",
            metadata={"Title": title, "Description": caption, "Date": None},
        )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("campaign", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument(
        "--group", help="manifest scale_group to plot when there is more than one"
    )
    parser.add_argument(
        "--normalize", choices=("one-thread", "glibc"), default="one-thread"
    )
    parser.add_argument(
        "--overlay",
        nargs="+",
        metavar="CAMPAIGN_OR_MODE",
        help="second campaign directory followed by the mode names to add",
    )
    args = parser.parse_args()
    against_glibc = args.normalize == "glibc"
    try:
        series, workloads, workers = read_series(
            args.campaign, args.group, against_glibc
        )
        overlaid = {}
        if args.overlay:
            campaign, *modes = args.overlay
            if not modes:
                raise ValueError("--overlay requires at least one mode")
            extra, other_workloads, other_workers = read_series(
                Path(campaign), args.group, against_glibc
            )
            for mode in modes:
                if mode not in extra or mode in series:
                    raise ValueError(
                        f"overlay mode is absent from the second campaign or already plotted: {mode}"
                    )
                if any(workloads.get(n) != other_workloads[n] for n in extra[mode]):
                    raise ValueError(f"overlay has a different workload for {mode}")
                series[mode] = extra[mode]
                overlaid[mode] = other_workers
        save_svg(args.output, series, workers, against_glibc, overlaid)
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
