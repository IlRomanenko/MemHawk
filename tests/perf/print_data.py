#!/usr/bin/env python3
import csv
import sys
import math
from collections import defaultdict

rows = defaultdict(dict)
profilers = []

with open(sys.argv[1]) as f:
    for row in csv.DictReader(f):
        b, mode = row['bench'], row['mode']
        rows[b][mode] = row
        if mode != 'baseline' and mode not in profilers:
            profilers.append(mode)

if not rows:
    sys.exit(0)

W = 11

def fmt_ratio(r):
    return f"{r:.2f}x" if not math.isnan(r) else "nan"

# Header
hdr = f"{'benchmark':<22}  {'baseline_ms':>{W}}"
for p in profilers:
    hdr += f"  {(p+'_ms'):>{W}}  {'(x)':>5}"
print(hdr)
print("─" * len(hdr))

for b, modes in rows.items():
    bl = modes.get('baseline')
    if not bl:
        continue
    bl_ms = int(bl['time_ms'])
    line = f"{b:<22}  {bl_ms:{W}}"
    for p in profilers:
        pm = modes.get(p)
        if pm:
            pm_ms = int(pm['time_ms'])
            r = pm_ms / bl_ms if bl_ms > 0 else math.nan
            line += f"  {pm_ms:{W}}  {fmt_ratio(r):>5}"
        else:
            line += f"  {'n/a':>{W}}  {'n/a':>5}"
    print(line)