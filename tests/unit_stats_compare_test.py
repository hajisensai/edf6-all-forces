"""Synthetic paired segments exercise the same command line as a captured log."""
from pathlib import Path
import subprocess
import sys
import tempfile

SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "unit_stats_compare.py"


def log(ratios, event="", empty=False, counts=(0, 3), wheels=False):
    for seg in range(len(ratios)*2):
        new = (0, 1, 1, 0)[seg % 4]
        ratio = ratios[seg//2] if new else 1
        for phase in (300, 600, 1200):
            tag = "UNITWARM" if phase == 300 else "UNITSTATS"
            # A large asymmetric warm-up would hide a regression if left in.
            warm = 50000*new
            n = 0 if empty else (phase-300)//3
            extra = counts[new] if seg < 2 and phase == 1200 else 0
            yield (f"PERF {tag} t={20*seg+phase//60} seg={seg} side={'split' if new else 'stock'} "
                   f"phase={phase} length=1200 steps={phase} unitsF={n*60} unitsE={n*30} "
                   f"dmgF={warm+round(n*ratio)} dmgE={n} hitsF={n} hitsE={n} killsF={n} killsE={n} "
                   f"teamkill={new*phase} other={new*phase} dispatched={new*phase} used={0 if wheels else new*phase} "
                   f"castused={new*phase if wheels else 0} faults=0 disabled=0 "
                   f"below={warm+(extra if event=='below' else 0)} stuck={extra if event=='stuck' else 0}")


def metric(name, old, new):
    for line in log([1]*len(old)):
        fields = dict(word.split("=") for word in line.split() if "=" in word)
        if fields["phase"] != "300":
            values = new if fields["side"] == "split" else old
            value = values[int(fields["seg"])//2]
            if fields["phase"] == "600":
                value //= 3
            line = line.replace(f"{name}={fields[name]}", f"{name}={value}")
        yield line


def main():
    checks = 0
    def change(old, new):
        return [s.replace(old, new) if "seg=1 " in s else s for s in log([1]*3)]

    tail = [s.replace("steps=1200", "steps=2").replace("dispatched=1200 used=1200", "dispatched=0 used=0")
            if "seg=1 " in s else s for s in log([1]*4)]
    # Keep hits per unit-second fixed so survival alone must trip the gate.
    fewer = [s.replace("hitsE=300", "hitsE=150").replace("hitsE=100", "hitsE=50") if "side=split" in s else s
             for s in metric("unitsE", [9000]*3, [4500]*3)]
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "run.log"
        cases = [
            (log([1]*4), 0, "90% 区间 [1.0000, 1.0000]"),
            (log([1.4]*4), 1, "有明显变化"),
            (log([0.6]*4), 1, "有明显变化"),
            (log([1]*3, "below"), 0, "below 旧 0 新 3"),
            (log([1]*3, "stuck"), 0, "stuck 旧 0 新 3"),
            (log([1]*3, "below", counts=(4, 12)), 1, "below 旧 4 新 12 差 +8"),
            (log([1]*3, "below", counts=(4, 11)), 0, "below 旧 4 新 11 差 +7"),
            (log([1]*3, "stuck", counts=(4, 12)), 1, "stuck 旧 4 新 12 差 +8"),
            (log([1]*3, "stuck", counts=(4, 11)), 0, "stuck 旧 4 新 11 差 +7"),
            (log([1]*2, empty=True), 3, "无样本"),
            ([], 3, "无样本"),
            (log([1.2]), 3, "样本不足"),
            (log([1]*2), 3, "样本不足"),
            (log([0.4, 1.6]*3), 0, "新/旧 1.0000，90% 区间 [0.6000, 1.4000]"),
            (metric("killsF", [10]*4, [0, 0, 0, 10]), 1, "我方每分钟击杀 新/旧 0.2500"),
            (metric("killsE", [1]*3, [0]*3), 1, "敌方每分钟击杀 降到零"),
            (metric("killsF", [0]*3, [0]*3), 3, "我方每分钟击杀 无事件"),
            (metric("killsE", [0]*3, [1]*3), 3, "敌方每分钟击杀 从零出现"),
            (metric("hitsF", [1]*3, [0]*3), 1, "降到零"),
            (log([0]*3), 1, "我方每秒伤害 降到零"),
            (metric("killsF", [0, 0, 10], [10, 0, 0]), 0, "新/旧 1.0000，90% 区间 [0.0000, inf]"),
            (metric("unitsE", [9000]*3, [9000, 9000, 0]), 3, "无样本跳过 1 组"),
            (metric("unitsF", [100, 100, 400], [200]*3), 0, "我方每单位秒命中数（含友伤和打建筑） 新/旧 1.0000"),
            (fewer, 1, "敌方平均存活数 新/旧 0.5000"),
            (tail, 0, "相邻完整配对 3 组"),
            ([s.replace("faults=0", "faults=1") if "steps=2 " in s else s for s in tail], 2, "实验无效"),
            ([s.replace("disabled=0", "disabled=1") if "steps=2 " in s else s for s in tail], 2, "实验无效"),
            (log([1]*3), 0, "轮子采用 castused=0，该项没有被对照到"),
            (log([1]*3, wheels=True), 0, "炮手采用 used=0，该项没有被对照到"),
            (change("used=1200 castused=0", "used=300 castused=900"), 0, "轮子采用 castused=900"),
            (change("used=1200 castused=0", "used=300 castused=900"), 0, "炮手采用 used=1800"),
            (log([1]*4), 0, "每单位秒命中数（含友伤和打建筑）"),
            (log([1]*4), 0, "相邻完整配对 4 组"),
            (log([0.8]*3), 0, "0.8000"),
            (log([1.25]*3), 0, "1.2500"),
            ([s for s in log([1.4]*2) if "seg=1 " not in s and "seg=2 " not in s], 3, "无样本"),
            (change("side=split", "side=wheels"), 3, "相邻完整配对 2 组"),
            (change("side=split", "side=seats"), 3, "相邻完整配对 2 组"),
            (change("side=split", "side=seats"), 3, "单开 wheels 或 seats 的段不配对"),
            (change("dispatched=1200", "dispatched=0"), 2, "实验无效"),
            (change("used=1200", "used=0"), 2, "实验无效"),
            (change("used=1200", "used=300"), 2, "实验无效"),
            (change("dispatched=1200", "dispatched=300"), 2, "实验无效"),
            (change("used=1200 castused=0", "used=300 castused=900"), 0, "相邻完整配对 3 组"),
            (change("disabled=0", "disabled=1"), 2, "实验无效"),
            (change("faults=0", "faults=1"), 2, "实验无效"),
            ([s.replace("faults=0", "faults=1") if "seg=0 " in s else s for s in log([1])], 2, "实验无效"),
            ([s.replace("disabled=0", "disabled=1") if "seg=0 " in s else s for s in log([1])], 2, "实验无效"),
            ([*log([1]), "UNITSTEP FAULT audit torn=0 overrun=1"], 2, "实验无效"),
        ]
        failures = []
        for lines, code, expected in cases:
            path.write_text("\n".join(lines), encoding="utf-8")
            result = subprocess.run([sys.executable, "-B", "-X", "utf8", str(SCRIPT), str(path)],
                                    capture_output=True, encoding="utf-8", check=False)
            if result.returncode != code or expected not in result.stdout or "只能排除" in result.stdout:
                failures.append(f"expected {code} {expected}, got {result.returncode}\n{result.stdout}{result.stderr}")
            checks += 3
        assert not failures, "\n".join(failures)
    print(f"unit_stats_compare {checks} checks")


if __name__ == "__main__":
    main()
