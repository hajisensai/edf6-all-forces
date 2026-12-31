"""Synthetic paired segments exercise the same command line as a captured log."""
from pathlib import Path
import subprocess
import sys
import tempfile

SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "unit_stats_compare.py"


def log(ratios, event="", empty=False, counts=(0, 3)):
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
                   f"teamkill={new*phase} other={new*phase} dispatched={new*phase} used={new*phase} "
                   f"castused=0 faults=0 disabled=0 "
                   f"below={warm+(extra if event=='below' else 0)} stuck={extra if event=='stuck' else 0}")


def main():
    checks = 0
    def change(old, new):
        return [s.replace(old, new) if "seg=1 " in s else s for s in log([1]*3)]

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
            (log([1]*2, empty=True), 0, "无样本"),
            ([], 0, "无样本"),
            (log([0.4, 1.6]*3), 0, "样本 6 对，只能排除大于 40.00% 的变化"),
            (log([1]*4), 0, "每单位秒命中数（含友伤和打建筑）"),
            (log([1]*4), 0, "相邻完整配对 4 组"),
            (log([0.8]*3), 0, "0.8000"),
            (log([1.25]*3), 0, "1.2500"),
            ([s for s in log([1.4]*2) if "seg=1 " not in s and "seg=2 " not in s], 0, "无样本"),
            (change("side=split", "side=wheels"), 0, "相邻完整配对 2 组"),
            (change("side=split", "side=seats"), 0, "相邻完整配对 2 组"),
            (change("side=split", "side=seats"), 0, "单开 wheels 或 seats 的段不配对"),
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
        for lines, code, expected in cases:
            path.write_text("\n".join(lines), encoding="utf-8")
            result = subprocess.run([sys.executable, "-B", "-X", "utf8", str(SCRIPT), str(path)],
                                    capture_output=True, encoding="utf-8", check=False)
            assert result.returncode == code, (result.stdout, result.stderr)
            assert expected in result.stdout, result.stdout
            checks += 2
    print(f"unit_stats_compare {checks} checks")


if __name__ == "__main__":
    main()
