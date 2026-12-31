"""Paired slot 4 deltas, split minus the mean of adjacent stock segments."""
from __future__ import annotations

import argparse
import math
import statistics
from pathlib import Path

if __name__ == "__main__":
    import _paths  # noqa: F401

T975 = (
    0, 12.706205, 4.302653, 3.182446, 2.776445, 2.570582, 2.446912, 2.364624, 2.306004, 2.262157, 2.228139,
    2.200985, 2.178813, 2.160369, 2.144787, 2.131450, 2.119905, 2.109816, 2.100922, 2.093024, 2.085963,
    2.079614, 2.073873, 2.068658, 2.063899, 2.059539, 2.055529, 2.051831, 2.048407, 2.045230, 2.042272,
    2.039513, 2.036933, 2.034515, 2.032245, 2.030108, 2.028094, 2.026192, 2.024394, 2.022691, 2.021075,
    2.019541, 2.018082, 2.016692, 2.015368, 2.014103, 2.012896, 2.011741, 2.010635, 2.009575, 2.008559,
    2.007584, 2.006647, 2.005746, 2.004879, 2.004045, 2.003241, 2.002465, 2.001717, 2.000995, 2.000298,
)
FIELDS = ("slot4", "p95", "guns", "wheels")


def interval(values):
    n = len(values)
    mean = statistics.fmean(values)
    # Keep the wider df=60 bound for longer runs.
    radius = T975[min(n-1, 60)] * statistics.stdev(values) / math.sqrt(n) if n > 1 else math.inf
    return mean, mean-radius, mean+radius


def analyze(logs):
    pairs = []
    faults = torn = overrun = 0
    for text in logs:
        rows = []
        fault_lines = reported = torn_lines = torn_count = 0
        for line in text.splitlines():
            fault_lines += "UNITSTEP FAULT " in line
            torn_lines += "UNITSTEP TORN" in line
            if "PERF UNITSTEP " not in line:
                continue
            fields = line.split("PERF UNITSTEP ", 1)[1].split()
            row = dict(s.split("=", 1) for s in fields if "=" in s)
            reported += int(row["faults"])
            torn_count += int(row.get("torn", 0))
            overrun += int(row.get("overrun", 0))
            rows.append(row)
        faults += max(fault_lines, reported)
        torn += max(torn_lines, torn_count)
        for left, mid, right in zip(rows[1:-3], rows[2:-2], rows[3:-1]):
            group = (left, mid, right)
            if [r["side"] for r in group] != ["stock", "split", "stock"]:
                continue
            if any(int(r["steps"]) < 300 or int(r["seg"]) != int(left["seg"])+i for i, r in enumerate(group)):
                continue
            pairs.append(group)
    ratios = {k: sum(int(m[k]) for _, m, _ in pairs) for k in ("used", "stock", "casts", "castused")}
    used = ratios["used"] / max(1, ratios["used"] + ratios["stock"])
    casts = ratios["castused"] / max(1, ratios["casts"])
    stats = {k: interval([float(m[k])-(float(a[k])+float(b[k]))/2 for a, m, b in pairs])
             for k in FIELDS if pairs}
    print(f"配对数={len(pairs)} used={used:.2%} castused={casts:.2%} faults={faults} torn={torn} overrun={overrun}")
    for k, (mean, low, high) in stats.items():
        print(f"{k} {mean:+.4f} ms/步，95% t 区间 [{low:+.4f}, {high:+.4f}]")
    if pairs:
        wait = statistics.fmean(float(m["wait"]) for _, m, _ in pairs)
        print(f"split wait={wait:.4f} ms/步")
    if len(pairs) < 12:
        print("样本不足")
    if faults or torn or overrun:
        return 2
    if len(pairs) < 12:
        return 3
    return 0 if (stats["slot4"][0] <= -0.5 and stats["slot4"][2] < -0.3 and
                 stats["p95"][0] <= 0 and used >= 0.7 and casts >= 0.8) else 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    args = parser.parse_args()
    raise SystemExit(analyze(path.read_text("utf-8", errors="replace") for path in args.logs))
