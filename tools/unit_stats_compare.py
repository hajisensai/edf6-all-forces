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
        if not warm or warm[0] != key or int(warm[1]["steps"]) != WARM or int(fields["steps"]) != phase:
            warm = previous = None
            continue
        check_split(key, fields)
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
        old = old_time = new = new_time = 0
        for a, t, b, u in sample:
            old += a
            old_time += t
            new += b
            new_time += u
        if not old:
            return math.inf if new else None
        return (new * old_time) / (old * new_time)

    point = ratio(values)
    if point is None or math.isinf(point) or not point:
        return point, None, None
    # 整对抽样。抽到双方都没有事件时，比值没有定义，保守地给上下界各留出这一份概率。
    draws = [ratio(rng.choices(values, k=n)) for _ in range(SAMPLES)]
    ordered = sorted(x for x in draws if x is not None)
    lower = SAMPLES//20 - (SAMPLES-len(ordered))
    upper = 19*SAMPLES//20
    return point, (ordered[lower] if lower >= 0 else 0), (ordered[upper] if upper < len(ordered) else math.inf)


def analyze(lines):
    try:
        pairs = list(paired(lines))
    except (ValueError, KeyError) as exc:
        print(f"实验无效，{exc}")
        return 2
    print(f"相邻完整配对 {len(pairs)} 组，均已舍去前 5 秒，单开 wheels 或 seats 的段不配对")
    for key, label in (("used", "炮手"), ("castused", "轮子")):
        total = sum(b[key] for _, b in pairs)
        print(f"{label}采用 {key}={total}" + ("" if total else "，该项没有被对照到"))
    failed = insufficient = False
    for side, label in (("F", "我方"), ("E", "敌方")):
        for name, numerator, denominator in (
                ("每秒伤害", "dmg"+side, "steps"),
                ("每单位秒命中数（含友伤和打建筑）", "hits"+side, "units"+side),
                ("每分钟击杀", "kills"+side, "steps"),
                ("平均存活数", "units"+side, "steps")):
            values = [(a[numerator], a[denominator], b[numerator], b[denominator])
                      for a, b in pairs if a[denominator] > 0 and b[denominator] > 0]
            skipped = len(pairs) - len(values)
            note = f" 无样本跳过 {skipped} 组" if skipped else ""
            if len(values) < 3:
                insufficient = True
                print(f"{label}{name} 样本不足，{len(values)} 组{note}" if values else f"{label}{name} 无样本")
                continue
            point, low, high = interval(values)
            if point is None or math.isinf(point):
                insufficient = True
                result = "无事件，不参与判定" if point is None else "从零出现"
            elif point == 0:
                failed = True
                result = "降到零，新/旧 0.0000"
            else:
                changed = high < 0.8 or low > 1.25
                failed |= changed
                result = f"新/旧 {point:.4f}，90% 区间 [{low:.4f}, {high:.4f}]"
                if changed:
                    note += " 有明显变化"
            print(f"{label}{name} {result}，{len(values)} 组{note}")
    for name in ("below", "stuck"):
        stock = sum(a[name] for a, _ in pairs)
        split = sum(b[name] for _, b in pairs)
        failed |= split - stock >= max(3, 2*math.sqrt(split+stock))
        print(f"{name} 旧 {stock} 新 {split} 差 {split-stock:+d}" if pairs else f"{name} 无样本")
    if failed:
        print("有明显变化")
    if insufficient:
        print("样本不足，关键指标需要至少 3 组有效配对并有可比较的事件")
        return 3
    return int(failed)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    with parser.parse_args().log.open(encoding="utf-8", errors="replace") as log:
        raise SystemExit(analyze(log))
