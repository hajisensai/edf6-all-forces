import io
from contextlib import redirect_stdout

from unit_step_report import analyze

checks = 0


def check(text, code, expected):
    global checks
    out = io.StringIO()
    with redirect_stdout(out):
        result = analyze([text])
    if result != code or expected not in out.getvalue():
        raise AssertionError((result, out.getvalue()))
    checks += 2


def log(delta, slope=0):
    lines = []
    for i in range(29):
        side = "split" if i % 2 else "stock"
        ms = 10 + slope*i + (delta if i % 2 else 0)
        lines.append(f"PERF UNITSTEP seg={i} side={side} steps=540 slot4={ms} p95={ms+2} "
                     "begin=0.1 wait=0.2 guns=1 wheels=1 seats=10 used=7 stock=3 "
                     "cars=8 casts=10 castused=8 caststock=2 rows=2 faults=0 torn=0 overrun=0")
    return "\n".join(lines)


saving = log(-0.8)
check(saving, 0, "slot4 -0.8000")
check(log(0), 1, "配对数=12")
check(log(0, 0.25), 1, "slot4 +0.0000")
check(saving.replace("faults=0", "faults=1", 1), 2, "faults=1")
check(saving.replace("seg=3 side=split steps=540", "seg=3 side=split steps=299"), 3, "样本不足")
check(saving.replace("castused=8", "castused=7"), 1, "castused=70.00%")
check(saving.replace("used=7 stock=3", "used=6 stock=4"), 1, "used=60.00%")
check(saving + "\nUNITSTEP FAULT seats 4", 2, "faults=1")
check(saving.replace("torn=0", "torn=1", 1), 2, "torn=1")
check(saving.replace("overrun=0", "overrun=2", 1), 2, "overrun=2")
check(saving + "\nUNITSTEP TORN seats", 2, "torn=1")
check("UNITSTEP TORN", 2, "torn=1")
print(f"unit_step_report {checks} checks")
