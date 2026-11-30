#!/usr/bin/env python3
"""Plot fixed-work profiler timing ratios by worker count as an SVG."""

import argparse
from collections import defaultdict
import html
import json
import math
from pathlib import Path
import statistics


STYLES = {
    "glibc": ("glibc", "#505866"),
    "memhawk-exact": ("MemHawk exact on glibc", "#1769aa"),
    "memhawk-exact-jemalloc": ("MemHawk exact on jemalloc", "#7b8c00"),
    "memhawk-sampled": ("MemHawk sampled on glibc", "#00796b"),
    "memhawk-sampled-jemalloc": ("MemHawk sampled on jemalloc", "#b247a0"),
    "jemalloc-sampled": ("jemalloc native sampling", "#c05600"),
    "jemalloc-off": ("jemalloc unprofiled", "#8b6a30"),
    "tcmalloc": ("gperftools TCMalloc profiling", "#b53d52"),
    "tcmalloc-off": ("gperftools TCMalloc unprofiled", "#7277b6"),
    "bytehound": ("Bytehound", "#7950a1"),
    "heaptrack": ("Heaptrack", "#40772e"),
}


def read_series(campaign: Path, group: str | None, against_glibc: bool) -> tuple[dict, dict]:
    rows = defaultdict(list)
    with (campaign / "runs.jsonl").open() as source:
        for line in source:
            row = json.loads(line)
            if row["status"] == "ok" and not row["warmup"]:
                rows[row["case"], row["mode"]].append(row)

    manifest = json.loads((campaign / "manifest.json").read_text())
    if group is None:
        groups = {case["scale_group"] for case in manifest["cases"] if case.get("scale_group")}
        if len(groups) != 1:
            raise ValueError(f"{campaign}: select a fixed-work group with --group")
        group = groups.pop()
    timings = defaultdict(dict)
    workloads = {}
    for case in manifest["cases"]:
        if case.get("scale_group") != group:
            continue
        for mode in manifest["modes"]:
            name = mode["name"]
            samples = rows[case["id"], name]
            if len(samples) < manifest["min_pairs"]:
                continue
            work = {(r["threads"], r["allocations"], r["frees"], r["requested_bytes"]) for r in samples}
            if len(work) != 1:
                continue
            workers, *totals = work.pop()
            workload = (case["benchmark"], case["env"], totals)
            if workloads.setdefault(workers, workload) != workload or workers in timings[name]:
                raise ValueError(f"{campaign}: conflicting workload at {workers} workers in {group}")
            timings[name][workers] = statistics.median(row["workload_ns"] for row in samples)

    series = {}
    for name, points in timings.items():
        if 1 not in points or len(points) < 2:
            continue
        if any(workloads[n][2] != workloads[1][2] for n in points):
            raise ValueError(f"{campaign}: workload totals change with worker count in {group}")
        if against_glibc:
            baseline = timings.get("glibc", {})
            if points.keys() - baseline.keys():
                raise ValueError(f"{campaign}: missing glibc timings for {name}")
            series[name] = {n: value / baseline[n] for n, value in points.items()}
        else:
            series[name] = {n: points[1] / value for n, value in points.items()}

    if not series:
        raise ValueError(f"{campaign}: no complete fixed-work scaling series for {group}")
    return series, workloads


def make_svg(series: dict, against_glibc: bool, overlaid: set[str]) -> str:
    workers = sorted({n for points in series.values() for n in points})
    values = [value for points in series.values() for value in points.values()]
    width, height = 1040, 470
    left, top, plot_width, plot_height = 90, 70, 625, 322
    bottom, right = top + plot_height, left + plot_width
    if against_glibc:
        title = "Workload time relative to unprofiled glibc"
        caption = "Same thread count and campaign · lower is faster · logarithmic scale"
        y_label = "Median time ÷ glibc median time"
        lo = min(-1, math.floor(math.log2(min(values))))
        hi = max(1, math.ceil(math.log2(max(values))))
        ticks = [2.0**n for n in range(lo, hi + 1)]

        def y(value):
            return bottom - (math.log2(value) - lo + 0.12) * plot_height / (hi - lo + 0.24)
    else:
        title = "Fixed-work speedup by worker count"
        caption = "Relative to the same mode at one thread · higher is faster"
        y_label = "One-thread time ÷ median time"
        hi = max(4, math.ceil(max(values)))
        ticks = range(0, hi + 1, max(1, math.ceil(hi / 8)))

        def y(value):
            return bottom - value * plot_height / hi

    def x(n):
        return left + 12 + (n - min(workers)) * (plot_width - 24) / (max(workers) - min(workers))

    midpoint = left + plot_width / 2
    output = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" role="img">',
        f'<title>{title}</title>',
        f'<desc>{caption}.</desc>',
        '<style>text{font:15px sans-serif;fill:#253047}.grid{stroke:#e1e5eb}.axis{stroke:#687484}'
        '.heading{font-size:22px;font-weight:700}.caption{font-size:14px;fill:#526175}</style>',
        '<rect width="100%" height="100%" fill="white"/>',
        f'<text class="heading" x="{midpoint}" y="29" text-anchor="middle">{title}</text>',
        f'<text class="caption" x="{midpoint}" y="52" text-anchor="middle">{caption}</text>',
    ]
    for tick in ticks:
        output.extend([
            f'<line class="grid" x1="{left}" x2="{right}" y1="{y(tick):.1f}" y2="{y(tick):.1f}"/>',
            f'<text x="{left - 12}" y="{y(tick) + 5:.1f}" text-anchor="end">{tick:g}×</text>',
        ])
    for n in workers:
        output.extend([
            f'<line class="grid" x1="{x(n):.1f}" x2="{x(n):.1f}" y1="{top}" y2="{bottom}"/>',
            f'<text x="{x(n):.1f}" y="{bottom + 25}" text-anchor="middle">{n}</text>',
        ])
    output.extend([
        f'<line class="axis" x1="{left}" x2="{left}" y1="{top}" y2="{bottom}"/>',
        f'<line class="axis" x1="{left}" x2="{right}" y1="{bottom}" y2="{bottom}"/>',
    ])
    for index, (name, points) in enumerate(series.items()):
        label, color = STYLES.get(name, (name, "#384667"))
        if name in overlaid:
            label += " †"
        dash = ' stroke-dasharray="7 5"' if name in overlaid or (against_glibc and name == "glibc") else ""
        path = " ".join(("M" if i == 0 else "L") + f" {x(n):.1f} {y(value):.1f}"
                        for i, (n, value) in enumerate(sorted(points.items())))
        output.append(f'<path d="{path}" fill="none" stroke="{color}" stroke-width="2.5"{dash}/>')
        for n, value in sorted(points.items()):
            tip = html.escape(f"{label} · {n} workers · {value:.3f}×")
            output.append(f'<circle cx="{x(n):.1f}" cy="{y(value):.1f}" r="3.5" fill="{color}">'
                          f'<title>{tip}</title></circle>')
        legend_y = top + 15 + index * 27
        output.extend([
            f'<line x1="741" x2="769" y1="{legend_y}" y2="{legend_y}" stroke="{color}" stroke-width="3"{dash}/>',
            f'<text x="779" y="{legend_y + 5}">{html.escape(label)}</text>',
        ])
    mid_y = top + plot_height / 2
    output.extend([
        f'<text x="{midpoint}" y="{height - 20}" text-anchor="middle">Worker threads</text>',
        f'<text x="23" y="{mid_y}" text-anchor="middle" transform="rotate(-90 23 {mid_y})">{y_label}</text>',
        '</svg>',
    ])
    return "\n".join(output) + "\n"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("campaign", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--group", help="manifest scale_group to plot when there is more than one")
    parser.add_argument("--normalize", choices=("one-thread", "glibc"), default="one-thread")
    parser.add_argument("--overlay", nargs="+", metavar="CAMPAIGN_OR_MODE",
                        help="second campaign directory followed by the mode names to add")
    args = parser.parse_args()
    against_glibc = args.normalize == "glibc"
    try:
        series, workloads = read_series(args.campaign, args.group, against_glibc)
        overlaid = set()
        if args.overlay:
            campaign, *modes = args.overlay
            if not modes:
                raise ValueError("--overlay requires at least one mode")
            extra, other_workloads = read_series(Path(campaign), args.group, against_glibc)
            for mode in modes:
                if mode not in extra or mode in series:
                    raise ValueError(f"overlay mode is absent from the second campaign or already plotted: {mode}")
                if any(workloads.get(n) != other_workloads[n] for n in extra[mode]):
                    raise ValueError(f"overlay has a different workload for {mode}")
                series[mode] = extra[mode]
                overlaid.add(mode)
        args.output.write_text(make_svg(series, against_glibc, overlaid))
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
