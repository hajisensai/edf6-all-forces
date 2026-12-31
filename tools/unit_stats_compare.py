"""比较同一局内相邻的 stock 和 split 段，去掉各段前五秒。"""
from __future__ import annotations

import argparse
import math
from pathlib import Path
import random

if __name__ == "__main__":
    import _paths  # noqa: F401

WARM = 5 * 60
SAMPLES = 10000
COUNTERS = ("hitsF", "hitsE", "dmgF", "dmgE", "unitsF", "unitsE",
            "killsF", "killsE", "below", "stuck", "steps", "dispatched", "used", "castused")


def check_split(key, counts):
    if key[1] == "split" and (int(counts["dispatched"]) <= 0 or int(counts["used"])+int(counts["castused"]) <= 0):
        raise ValueError(f"第 {key[0]} 段 split 未成功派发或未采用任何结果")


def paired(lines):
    warm = previous = None
    for line in lines:
        if "UNITSTEP FAULT " in line or "UNITSTEP TORN" in line:
            raise ValueError("并行批故障")
        if "PERF UNITSTATS " not in line and "PERF UNITWARM " not in line:
            continue
        fields = dict(word.split("=", 1) for word in line.split() if "=" in word)
        key = (int(fields["seg"]), fields["side"], int(fields["length"]))
        if int(fields["faults"]) or int(fields["disabled"]):
            raise ValueError(f"第 {key[0]} 段发生故障或并行路径已停用")
        if key[1] in ("wheels", "seats"):
            warm = previous = None
            continue
        phase = int(fields["phase"])
        if phase == WARM:
            warm = key, fields
            continue
        if phase != key[2] or phase <= WARM:
            continue
        check_split(key, fields)
        if not warm or warm[0] != key or int(warm[1]["steps"]) != WARM or int(fields["steps"]) != phase:
            warm = previous = None
            continue
        delta = {name: int(fields[name]) - int(warm[1][name]) for name in COUNTERS}
        warm = None
        if min(delta.values()) < 0:
            raise ValueError("段内累计值倒退")
        check_split(key, delta)
        if previous:
            (index, side, length), other = previous
            if index+1 == key[0] and length == key[2] and {side, key[1]} == {"stock", "split"}:
                yield (other, delta) if side == "stock" else (delta, other)
                previous = None
                continue
        previous = key, delta


def interval(values):
    rng = random.Random(123102)
    n = len(values)

    def ratio(sample):
        return sum(new for _, new in sample) / sum(old for old, _ in sample)

    draws = sorted(ratio(rng.choices(values, k=n)) for _ in range(SAMPLES))
    return ratio(values), draws[SAMPLES//20], draws[19*SAMPLES//20]


def analyze(lines):
    try:
        pairs = list(paired(lines))
    except (ValueError, KeyError) as exc:
        print(f"实验无效，{exc}")
        return 2
    print(f"相邻完整配对 {len(pairs)} 组，均已舍去前 5 秒，单开 wheels 或 seats 的段不配对")
    failed = False
    limits = []
    for side, label in (("F", "我方"), ("E", "敌方")):
        for name, numerator, denominator, scale in (
                ("每秒伤害", "dmg"+side, "steps", 60),
                ("每单位秒命中数（含友伤和打建筑）", "hits"+side, "units"+side, 60),
                ("每分钟击杀", "kills"+side, "steps", 3600)):
            values = [(a[numerator]*scale/a[denominator], b[numerator]*scale/b[denominator])
                      for a, b in pairs if all(r[numerator] and r[denominator] for r in (a, b))]
            skipped = len(pairs) - len(values)
            if not values:
                print(f"{label}{name} 无样本")
                continue
            point, low, high = interval(values)
            changed = high < 0.8 or low > 1.25
            failed |= changed
            note = " 有明显变化" if changed else ""
            limits.append(f"{label}{name} 样本 {len(values)} 对，只能排除大于 {(high-low)/2:.2%} 的变化")
            if skipped:
                note += f" 无样本跳过 {skipped} 组"
            print(f"{label}{name} 新/旧 {point:.4f}，90% 区间 [{low:.4f}, {high:.4f}]，"
                  f"{len(values)} 组{note}")
    for name in ("below", "stuck"):
        stock = sum(a[name] for a, _ in pairs)
        split = sum(b[name] for _, b in pairs)
        failed |= split - stock >= max(3, 2*math.sqrt(split+stock))
        print(f"{name} 旧 {stock} 新 {split} 差 {split-stock:+d}" if pairs else f"{name} 无样本")
    if failed:
        print("有明显变化")
    else:
        for limit in limits:
            print(limit)
    return int(failed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    with parser.parse_args().log.open(encoding="utf-8", errors="replace") as log:
        raise SystemExit(analyze(log))
