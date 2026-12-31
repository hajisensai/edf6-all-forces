"""Exercise the actual command, including missing samples and truncated sweeps."""
from pathlib import Path
import subprocess
import sys
import tempfile

SCRIPT = Path(__file__).resolve().parents[1] / 'tools' / 'body_report.py'
LOG = """[16:55:14.000] PERF BODIES total=20 broad=18 fixed=3 key=3 moving=12 active=1/2/10 still=1/1/5 reach=1/2/4/3 stillreach=1/0/2/2 player=1 census_ms=0.250
PERF BODIES QUALITY q0=2 q15=8
PERF BODIES OWNER class=Tank sgo=A bodies=7 active=4 still=3
PERF BODIES OWNER class=Soldier sgo=B bodies=9 active=6 still=4
[16:55:19.123] PERF BURST phase=begin begin=12345 step=30 ms=150.0 base=3.0 build=30.0 finish=107.0 postsolve=34.12 commands=12 caches=10 bodies=18 overlaps=20 cluster=9 cut=1 rest=0
PERF BURST CACHECLASS a=Tank/A b=Soldier/B caches=10
PERF BURST OWNER class=Map sgo=- ref=00000000 dead=0 bodies=2 active=0 quality=0 kinds=2/0/0 layers=00000001 seen_steps=10 form=-1 overlaps=1 self=0 xyz=0,0,0
PERF BURST OWNER class=Tank sgo=A ref=12345678 dead=0 bodies=5 active=4 quality=1 kinds=0/5/0 layers=00020000 seen_steps=0 form=4 overlaps=10 self=3 xyz=1,2,3
PERF BURST OWNER class=Soldier sgo=B ref=12345679 dead=1 bodies=4 active=2 quality=2 kinds=0/0/4 layers=000001C0 seen_steps=-1 form=-1 overlaps=5 self=0 xyz=4,5,6
PERF BURST OWNER class=Tank sgo=C ref=1234567A dead=0 bodies=3 active=2 quality=0 kinds=0/0/3 layers=00000001 seen_steps=3 form=-1 overlaps=3 self=1 xyz=4,0,3
PERF BURST OWNER class=remaining sgo=- ref=00000000 dead=0 bodies=4 active=1 quality=0 kinds=0/0/4 layers=00000001 seen_steps=11 form=-1 overlaps=15 self=2 xyz=0,0,0
PERF BURST PAIR a=Map b=A layers=00000001/00020000 overlaps=1 box_depth=0.50
PERF BURST PAIR a=A b=B layers=00020000/000001C0 overlaps=4 box_depth=2.50
PERF BURST PAIR a=A b=C layers=00020000/00000001 overlaps=2 box_depth=1.50
PERF BURST PAIR a=B b=D layers=00000001/00000080 overlaps=3 box_depth=1.25
PERF BURST CACHE a=Tank/A#12345678 b=Soldier/B#12345679 layers=00020000/000001C0 caches=10
PERF BODIES total=30 broad=24 fixed=4 key=4 moving=16 active=0/1/15 still=0/0/2 reach=2/8/4/1 stillreach=0/1/1/0 player=1 census_ms=1.250
PERF BODIES QUALITY q15=15
PERF BODIES OWNER class=Tank sgo=A bodies=10 active=8 still=2
PERF BODIES OWNER class=Tank sgo=C bodies=8 active=7 still=0
[16:55:25.000] PERF BURST phase=end begin=456 step=80 ms=3.0 base=3.0 build=1.0 finish=2.0 postsolve=0.15 commands=0 caches=5 bodies=24 overlaps=0 cluster=0 cut=0 rest=0
PERF BURST CACHECLASS a=Soldier/B b=Tank/A caches=5
PERF BURST CACHE a=Soldier/B#00000001 b=Tank/A#00000002 layers=00000040/00020000 caches=5
"""
HOLD = """[16:55:24.125] PERF BURST phase=hold begin=337 step=60 ms=151.0 base=3.0 build=32.0 finish=104.0 postsolve=40.22 commands=15 caches=24 bodies=24 overlaps=15 cluster=11 cut=0 rest=0
PERF BURST CACHECLASS a=Tank/A b=Soldier/B caches=20
PERF BURST CACHECLASS a=Tank/C b=Tank/C caches=4
PERF BURST CACHE a=Tank/A#12345678 b=Soldier/B#12345679 layers=00020000/000001C0 caches=12
PERF BURST CACHE a=Soldier/B#12345677 b=Tank/A#12345676 layers=00000080/00020000 caches=8
PERF BURST CACHE a=Tank/C#12345675 b=Tank/C#12345675 layers=00000040/00000080 caches=4
"""

checks = 0


def check(condition, detail):
    global checks
    checks += 1
    if not condition:
        raise AssertionError(detail)


def run(path, text, *extra):
    path.write_text(text, encoding='utf-8')
    return subprocess.run([sys.executable, '-X', 'utf8', str(SCRIPT), str(path), *extra],
                          capture_output=True, encoding='utf-8', check=False)


def observation(body, name='Spent', *, round_id=1, crowd=300, sgo='A', live=False,
                fate='sleepable', steps=120, caller='AA', stamp='00:00:12.000'):
    return (f'[{stamp}] PERF BODIES WAKE class={name} sgo={sgo} id={body:X} round={round_id} '
            f'crowd={crowd} dead={int(not live)} owned=1 quality=2 layer=3 steps={steps} asleep=0 never=0 '
            f'counter=0/9 resets=0 mates=0 speed=0.001 writes=0,0,0,0,0,0 writers={caller},0,0,0 '
            f'fate={"alive" if live else fate} gone=0\n')


def compound(a, b, *, children=(64, 64), dead='0/0', group=1):
    return (f'PERF BURST COMPOUND a={a} b={b} children={children[0]}/{children[1]} '
            f'product={children[0]*children[1]} depth=0.30 layers=3/3 dead={dead} form=-1/-1 same_group={group}\n')


def snapshot(phase, pairs):
    return (f'[00:01:01.001] PERF BURST phase={phase} begin=717 step=137 ms=170.6 base=3 build=24 '
            f'finish=130.1 postsolve=39.12 commands=1 caches=400 bodies=1 overlaps=0 cluster=0 '
            f'cut=1 compounds={len(pairs)}\n' + ''.join(pairs))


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
    check('暴涨 1（时长 5.877 秒，相隔 50 步）' in output, output)
    check('缓存总差 +5（begin 步 30 减 end 步 80）' in output, output)
    check('postsolve=34.12 commands=12 caches=10 cluster=9' in output, output)
    check('layers=00020000/000001C0 box_depth=2.50' in output, output)
    check('seen_steps=0/未测 form=4/未测' in output, output)
    check('commands=0' in output and 'form=-1' not in output, output)
    before, after = LOG.split('[16:55:25.000]')
    full = before + HOLD + '[16:55:25.000]' + after
    result = run(log, full)
    check(result.returncode == 0, result.stderr)
    output = result.stdout
    check('暴涨快照（3 次，共 1 组）' in output, output)
    check('缓存总差 +19（hold 步 60 减 end 步 80）' in output, output)
    check(output.index('Soldier/B + Tank/A 缓存差 +15') < output.index('Tank/C + Tank/C 缓存差 未知'), output)
    check('Tank/C + Tank/C 缓存差 +4' not in output, output)
    both = full.replace('caches=24 bodies', 'caches=26 bodies').replace('caches=4\n', 'caches=6\n')
    both = both.replace('caches=5 bodies', 'caches=7 bodies').replace(
        'PERF BURST CACHECLASS a=Soldier/B', 'PERF BURST CACHECLASS a=Tank/C b=Tank/C caches=2\nPERF BURST CACHECLASS a=Soldier/B')
    ranked = run(log, both).stdout
    check(ranked.index('Soldier/B + Tank/A 缓存差 +15') < ranked.index('Tank/C + Tank/C 缓存差 +4'), ranked)
    check('postsolve=40.22 commands=15 caches=24 cluster=11' in output, output)
    later = HOLD.replace('16:55:24.125', '16:55:29.125').replace('step=60', 'step=70').replace('caches=24', 'caches=22').replace('caches=12', 'caches=10').replace('caches=20', 'caches=18')
    result = run(log, before + HOLD + later + '[16:55:30.000]' + after)
    check(result.returncode == 0 and '缓存总差 +19（hold 步 60 减 end 步 80）' in result.stdout, result)
    linked = LOG.replace('a=A b=B', 'a=Soldier/B#12345679 b=Tank/A#12345678')
    result = run(log, linked)
    check('box_depth=2.50 seen_steps=0/未测 form=4/未测' in result.stdout, result.stdout)
    result = run(log, LOG.replace('caches=5', 'caches=15'))
    check('Soldier/B + Tank/A 缓存差 -5' in result.stdout, result.stdout)
    result = run(log, before + HOLD + LOG)
    check(result.returncode == 0, result.stderr)
    check('暴涨 1（没拍到结束）' in result.stdout and '暴涨 2（时长' in result.stdout, result.stdout)
    check(result.stdout.count('缓存总差') == 1, result.stdout)
    result = run(log, before + HOLD)
    check(result.returncode == 0 and '没拍到结束' in result.stdout and '缓存总差' not in result.stdout, result)
    result = run(log, LOG.replace('commands=12', 'commands=-1').replace('postsolve=34.12', 'postsolve=-1.00')
                 .replace('base=3.0', 'base=-1.0').replace('caches=5', 'caches=-1'))
    check(result.returncode == 0, result.stderr)
    check('base=未测 postsolve=未测 commands=未测' in result.stdout, result.stdout)
    check('caches=未测' in result.stdout and '缓存差未测' in result.stdout and '缓存总差' not in result.stdout, result.stdout)
    result = run(log, full + 'PERF BURST CACHES refused total=43 walked=20 strangers=0\n')
    check(result.returncode == 0 and '缓存字段作废' in result.stdout, result)
    check(result.stdout.count('caches=未测') == 3 and '缓存总差' not in result.stdout, result.stdout)
    check('postsolve=40.22 commands=15' in result.stdout, result.stdout)
    result = run(log, LOG.replace('16:55:19.123', '23:59:59.800').replace('16:55:25.000', '00:00:01.300'))
    check('时长 1.500 秒' in result.stdout, result.stdout)
    sample = (
        'PERF BODIES total=10 broad=10 fixed=0 key=0 moving=10 active=0/0/10 still=0/0/0 '
        'reach=10/0/0/0 stillreach=0/0/0/0 player=1 census_ms=0.5\n')
    missing = sample.replace('player=1', 'player=0').replace('reach=10/0/0/0', 'reach=0/0/0/10').replace(
        'still=0/0/0', 'still=0/0/10').replace('stillreach=0/0/0/0', 'stillreach=0/0/0/10')
    result = run(log, missing + sample * 4)
    for expected in ('距离有效样本 4/5', '累计 50，静止 20.00%', '累计 40，静止 0.00%', 'reach.100 10.000 / 10',
                     'reach.beyond 0.000 / 0', '800 米外 0.00%，交集 0.00%，并集 0.00%', '并集 20% 判定 未达到'):
        check(expected in result.stdout, result)
    result = run(log, sample.replace('reach=10/0/0/0', 'reach=8/0/0/2'))
    check('并集 20% 判定 达到' in result.stdout, result)
    result = run(log, missing + sample.replace(' player=1', ''))
    check('距离有效样本 0/2' in result.stdout and '并集 20% 判定 未知' in result.stdout, result)
    result = run(log, LOG.replace('cut=1', 'cut=1 self_unknown=5'))
    check('self=6/15 (40.00%) 自身重叠未知 5 对' in result.stdout, result)
    bad = 'PERF BURST CACHES refused total=43 walked=20 strangers=0\n'
    for boundary in ('[12:00:00.001] EDF6VehicleCrew 1.2.3 loading (build abc, test)\n',
                     '[12:00:00.002] MISSION start: per-object state dropped, resources preloaded\n'):
        result = run(log, LOG + boundary + full + bad + boundary + LOG)
        check(result.stdout.count('缓存总差 +5') == 2 and result.stdout.count('caches=未测') == 3, result)
        check(result.stdout.count('缓存字段作废') == 1 and result.stdout.count('刚体普查（2 次）') == 3, result)
        result = run(log, before + boundary + '[16:55:25.000]' + after)
        check('没拍到结束' in result.stdout and '没拍到开始' in result.stdout and '缓存总差' not in result.stdout, result)
    result = run(log, LOG.replace('phase=end', 'phase=end refused=1'))
    check(result.stdout.count('caches=未测') == 2 and '缓存总差' not in result.stdout, result)
    # Only six of the eleven caches are on the object leaderboard.
    reversal = LOG.replace('caches=5 bodies', 'caches=60 bodies').replace(
        'b=Tank/A caches=5', 'b=Tank/A caches=11').replace('caches=5\n', 'caches=6\n')
    reversal += 'PERF BURST CACHECLASS a=Map/- b=Other/- caches=49\n'
    result = run(log, reversal)
    check('Soldier/B + Tank/A 缓存差 -1' in result.stdout and '缓存差 +4' not in result.stdout, result)
    check('Map/- + Other/- 缓存差 未知' in result.stdout and '缓存差 -49' not in result.stdout, result)
    check('缓存类别 Soldier/B + Tank/A caches=11' in result.stdout and 'rest=0' in result.stdout, result)
    legacy = '\n'.join(line for line in LOG.splitlines() if ' CACHECLASS ' not in line)
    result = run(log, legacy)
    check('缓存差未知' in result.stdout and 'Soldier/B + Tank/A 缓存差' not in result.stdout, result)
    check(result.stdout.count('本日志没有该项数据') == 2, result.stdout)
    check('暴涨归因：A=' not in result.stdout, result.stdout)
    check(run(log, LOG, '--require-sim02').returncode == 1, 'legacy report accepted')
    heli, plane = 'Vehicle506_Helicopter/CH#12345000', 'VehicleFixedWing/J#12341000'
    robot = 'Monster/UFOROBO401#00FF1100'
    other = 'Vehicle/Generic#10000100'
    cases = {
        'A': [compound(plane, heli, dead='0/1')],
        'B': [compound(robot, robot)],
        'C': [compound(robot, robot, group=0)],
        'E': [compound(heli, robot, children=(65, 63))],
        'S': [compound(heli, other, dead='0/1')],
    }
    cases['D'] = []
    for route, pairs in cases.items():
        text = sample + (snapshot('begin', pairs) if pairs else '') + observation(1)
        output = run(log, text).stdout
        verdict = '暴涨归因：' + ' '.join(f'{letter}={int(letter == route)}' for letter in 'ABCDES')
        check(verdict in output, output)
        if pairs:
            check('ms=170.6 postsolve=39.12' in output and 'children=' in output, output)
    check('E=1' in run(log, sample + snapshot('begin', [])).stdout, 'measured empty case')
    different = compound(robot, robot).replace('same_group=1', 'same_group=1 same_owner=0')
    check('C=1' in run(log, sample + snapshot('begin', [different])).stdout, 'different owners')
    detour = (sample + snapshot('begin', cases['A'])
              + snapshot('hold', [compound(robot, robot, children=(338, 482))])
              + snapshot('end', [compound(plane, other, children=(700, 901))]))
    output = run(log, detour).stdout
    check('暴涨归因：A=0 B=1' in output and 'product=162916' in output, output)
    bad = detour.replace('162916', '800')
    check('暴涨归因：A=' not in run(log, bad).stdout, 'inconsistent count accepted')
    check('暴涨归因：A=' not in run(log, detour + 'PERF BURST CACHES refused total=3\n').stdout,
          'refused cache accepted')

    def batch(n=4, **opts):
        return ''.join(observation(i, **opts) for i in range(n))

    alive_beside = sample + batch() + ''.join(observation(i+4, live=True, crowd=9999) for i in range(4))
    output = run(log, alive_beside).stdout
    check('白名单类名：Spent' in output and '可停用估计 300 个；门槛 300：达到' in output, output)
    check('存活参考 n=4 crowd=9999.00' in output, output)
    two_sgos = sample + ''.join(observation(i, crowd=200, sgo=('B' if i%2 else 'A'),
                                         caller='BB' if i else 'CC') for i in range(4))
    output = run(log, two_sgos).stdout
    check('writer=BB sgo=A,B' in output and '可停用估计 200 个；门槛 300：未达到' in output, output)
    two_rounds = sample + batch(crowd=400) + observation(0, 'Other', round_id=2)
    output = run(log, two_rounds).stdout
    check('可停用估计 200 个；门槛 300：未达到' in output, output)
    short = sample + batch(3, crowd=500) + observation(3, steps=30, crowd=500)
    check('白名单类名：无' in run(log, short).stdout, 'short sample counted')
    same = sample + batch(crowd=375) + observation(4, crowd=375, fate='written')
    output = run(log, same).stdout
    check('可停用估计 300 个；门槛 300：达到' in output, output)  # exactly 80%
    check('白名单类名：无' in run(log, same + observation(5, crowd=375, fate='written')).stdout, 'under 80%')
    boundary = '[00:03:00.000] MISSION start: per-object state dropped, resources preloaded\n'
    output = run(log, sample + batch(crowd=400) + boundary + sample + batch(crowd=200)).stdout
    check('可停用估计 300 个；门槛 300：达到' in output and '重复刚体' not in output, output)
    output = run(log, sample + batch(name='none').replace('dead=1 owned=1','dead=0 owned=0')).stdout
    check('白名单类名：none' in output, output)

    # Validate the command's observation gate on a single measured
    # mission. Do not combine two short logs to pass the gate.
    evidence = sample + ''.join(observation(i, name=f'Class{i//4}', round_id=r+1, stamp=f'00:{r:02d}:10.000')
                              for r in range(6) for i in range(34))
    check(run(log, evidence, '--require-sim02').returncode == 0, 'complete evidence')
    for partial in (evidence.replace('00:05:10', '00:05:09'), evidence + 'PERF BODIES WAKE FAULT reason=read\n',
                    evidence.replace('00:03:10.000] PERF BODIES WAKE class=Class0 sgo=A id=0 ',
                                     '00:03:10.000] PERF BODIES WAKE class=Class0 sgo=A id=1 '),
                    evidence.replace('[00:03:10.000] ', boundary + '[00:03:10.000] ', 1)):
        check(run(log, partial, '--require-sim02').returncode == 1, 'invalid strict acceptance')
    events = ('PERF PHYSBURST TALLY qpc=661 largest=32768 counted=1 walked=32767 dropped=2\n'
              'PERF PHYSBURST PAIR qpc=661 n=17890 of=32768 ids=7,8 owner=04,05 layer=6,3 shape=11,11\n'
              'PERF PHYSBURST TALLY qpc=673 largest=100000 counted=0 walked=0 dropped=0\n')
    output = run(log, sample + events).stdout
    check('命令范围 qpc=661 读取=32767/32768 榜外未登记=2 仅部分' in output, output)
    check('刚体号 7,8 命令 17890/32768' in output and '命令范围 qpc=673 未采样' in output, output)
    check('暴涨归因：本日志没有该项数据' in output, output)
    reversed_clock = evidence.replace('00:04:10', '00:02:09')
    check(run(log, reversed_clock, '--require-sim02').returncode == 1, 'backward time accepted')
    empty = run(log, '')
    check(empty.returncode == 2, empty)
    check('没有 PERF BODIES' in empty.stderr, empty)
print(f'body_report: {checks} checks passed')
