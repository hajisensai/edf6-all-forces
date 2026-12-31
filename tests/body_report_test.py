"""Exercise the actual command, including missing samples and truncated sweeps."""
from pathlib import Path
import subprocess
import sys
import tempfile

SCRIPT = Path(__file__).resolve().parents[1] / 'tools' / 'body_report.py'
LOG = """[16:55:14.000] PERF BODIES total=20 broad=18 fixed=3 key=3 moving=12 active=1/2/10 still=1/1/5 reach=1/2/4/3 stillreach=1/0/2/2 census_ms=0.250
PERF BODIES QUALITY q0=2 q15=8
PERF BODIES OWNER class=Tank sgo=A bodies=7 active=4 still=3
PERF BODIES OWNER class=Soldier sgo=B bodies=9 active=6 still=4
[16:55:19.123] PERF BURST begin=12345 ms=150.0 build=30.0 finish=107.0 bodies=18 overlaps=20 cut=1
PERF BURST OWNER class=Map sgo=- ref=00000000 dead=0 bodies=2 active=0 quality=0 overlaps=1 self=0 xyz=0,0,0
PERF BURST OWNER class=Tank sgo=A ref=12345678 dead=0 bodies=5 active=4 quality=1 overlaps=10 self=3 xyz=1,2,3
PERF BURST OWNER class=Soldier sgo=B ref=12345679 dead=1 bodies=4 active=2 quality=2 overlaps=5 self=0 xyz=4,5,6
PERF BURST OWNER class=Tank sgo=C ref=1234567A dead=0 bodies=3 active=2 quality=0 overlaps=3 self=1 xyz=4,0,3
PERF BURST OWNER class=remaining sgo=- ref=00000000 dead=0 bodies=4 active=1 quality=0 overlaps=15 self=2 xyz=0,0,0
PERF BURST PAIR a=Map b=A overlaps=1
PERF BURST PAIR a=A b=B overlaps=4
PERF BURST PAIR a=A b=C overlaps=2
PERF BURST PAIR a=B b=D overlaps=3
PERF BODIES total=30 broad=24 fixed=4 key=4 moving=16 active=0/1/15 still=0/0/2 reach=2/8/4/1 stillreach=0/1/1/0 census_ms=1.250
PERF BODIES QUALITY q15=15
PERF BODIES OWNER class=Tank sgo=A bodies=10 active=8 still=2
PERF BODIES OWNER class=Tank sgo=C bodies=8 active=7 still=0
[16:55:25.000] PERF BURST begin=456 ms=45.0 build=10.0 finish=35.0 bodies=24 overlaps=0 cut=0
"""

checks = 0


def check(condition, detail):
    global checks
    checks += 1
    if not condition:
        raise AssertionError(detail)


def run(path, text):
    path.write_text(text, encoding='utf-8')
    return subprocess.run([sys.executable, '-X', 'utf8', str(SCRIPT), str(path)],
                          capture_output=True, encoding='utf-8', check=False)


with tempfile.TemporaryDirectory(dir=Path.cwd()) as directory:
    log = Path(directory) / 'vehiclecrew.log'
    result = run(log, LOG)
    check(result.returncode == 0, result.stderr)
    output = result.stdout
    for expected in (
            '刚体普查（2 次）', 'total 25.000 / 30', 'active.moving 12.500 / 15',
            'stillreach.beyond 1.000 / 2', 'census_ms 0.750 / 1.25',
            'q0 1.000 / 2', 'q15 11.500 / 15',
            '静止 28.00%，800 米外 16.00%，交集 8.00%，并集 36.00%',
            'Tank/A active=12 peak=8 bodies=17 still=5', '暴涨快照（2 次',
            '[16:55:19.123] begin=12345 ms=150.0 build=30.0 finish=107.0',
            'cut=1 self=6/20 (30.00%) 已截断', 'Tank/A#12345678 dead=0',
            'Soldier/B#12345679 dead=1', 'Tank/C#1234567A', '配对 B + D overlaps=3',
            '[16:55:25.000] begin=456', 'cut=0 self=0/0 (无样本)'):
        check(expected in output, output)
    check(output.index('Tank/A active') < output.index('Tank/C active') < output.index('Soldier/B active'), output)
    check(output.count('  对象 ') == 3 and 'remaining' not in output, output)
    check(output.count('  配对 ') == 3 and '配对 Map' not in output, output)
    check(output.index('配对 A + B') < output.index('配对 B + D') < output.index('配对 A + C'), output)
    empty = run(log, '')
    check(empty.returncode == 2, empty)
    check('没有 PERF BODIES' in empty.stderr, empty)
print(f'body_report: {checks} checks passed')
