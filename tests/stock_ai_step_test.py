"""tests/autopilot/stock_ai_step.py with no game: its missions, options, and what it makes of a launch's rows.

python tests/stock_ai_step_test.py"""
import os
import sys

import bigworld_mission
import stock_ai_step as st
import streamworld_analyze as sa

checks, failures = 0, []


def check(ok: bool, what: str) -> None:
    global checks
    checks += 1
    if not ok:
        failures.append(what)
        print('FAIL', what)


files = st.missions(tuple(st.WAVES))
check(len(files) == 8 and all(files.values()), 'a mission of two files for each wave')
scripts = [d.decode('utf-8-sig') for k, d in files.items() if k.endswith('.AC')]
theirs = bigworld_mission.script(st.PLACE, st.plan()).decode('utf-8-sig')
makes = [line for line in theirs.split('\n') if 'CreateEnemy' in line and line.startswith('    CreateEnemy')]
mine = [[line for line in s.split('\n') if line.startswith('    CreateEnemy')] for s in scripts]
check(sorted(sum(mine, [])) == sorted(makes) and all(mine), 'the four waves together make what the place\'s mission makes, each its own')
for s in scripts:
    check(s.count(f'app:/Map/{st.MAP}.mac') == 1 and 'AF_PLACE' not in s, 'on the game\'s own map only')
    check(s.count('{') == s.count('}') and s.count('SendTeamEncount(TEAM_ID_ENEMY);') == 2 and 'MissionClear();' not in s.split('void Main()')[1], 'whole, the enemies sent, never won')
    check(s.split('void Main()')[1].count('CreateFriendSquad') == theirs.split('void Main()')[1].count('CreateFriendSquad') > 0, 'the same friends')
p = st.plan()['points']
near = [(a, b) for a in p for b in p if a < b and ('_air' in a) == ('_air' in b) and ((p[a][0] - p[b][0]) ** 2 + (p[a][2] - p[b][2]) ** 2) ** .5 < p[a][3] + p[b][3]]
check(not near, f'no two points in one another\'s ground: {near}')
check(st.options([])['waves'] == ('a', 'bc', 'carriers', 'boss') and st.options(['--waves', 'boss,a', '--dry'])['waves'] == ('a', 'boss'), 'the waves in their order')
for bad in (['--waves', 'z'], ['--place', 'sakae']):
    try:
        st.options(bad)
        check(False, f'{bad} taken')
    except SystemExit:
        check(True, f'{bad} refused')

ROW = '9 AISTEP row={} away={} ms={} counted={} foes={} allies=14 player=(1,2,3)'
whole = ['1 AISTEP request queued: aistep x=1', '1 AISTEP begin at=(1.0,2.0,3.0) away=(1.0,2.0,3.0)',
         *(ROW.format(i, int(i >= 4), 700 if i == 8 else 300 if i == 2 else 40, int(i != 1), 0 if i == 1 else 38) for i in range(9)), '9 AISTEP done']
got, why = st.read(whole)
check(why is None and got == {'here': 300, 'away': 700, 'foes': 38, 'allies': 14}, f'read: {got} {why}')
broken = {'not over': whole[:-1], 'stopped': [*whole[:5], '9 AISTEP stop: no player on foot, or in a room'], 'a row lost': whole[:5] + whole[6:], 'no rows': whole[-1:],
          'no enemy': [r.replace('foes=38', 'foes=0') for r in whole], 'no AI': [r.replace('ms=700', 'ms=0').replace('ms=300', 'ms=0').replace('ms=40', 'ms=0') for r in whole], 'nothing': []}
for what, rows in broken.items():
    got, why = st.read(rows)
    check(got is None and bool(why), f'{what}: not read')
lines, ok, got = st.verdict({'a': whole, 'bc': whole}, 'normal')
check(ok and set(got) == {'a', 'bc'} and any(f'MOST_AI_STEP_MS: {sa.MOST_AI_STEP_MS} ' in x and x.endswith('300 at the worst, at normal priority') for x in lines), f'both read: {lines}')
check(not st.verdict({'a': whole, 'bc': []}, 'normal')[1] and not st.verdict({}, 'normal')[1], 'one wave not read, or none: not whole')
# Run 24 of 2026-12-24 read 967 ms at below normal priority: no number to put a limit by.
for other in ('below normal', '', 'normal (setting normal refused, error 5)'):
    lines, ok, got = st.verdict({'a': whole}, other)
    check(ok and got and not any('at the worst' in x for x in lines) and any(x.startswith('NOT FOR THE LIMITS') for x in lines), f'read at {other!r}: {lines}')
check(st.options([])['normal'] and not st.options(['--below-normal'])['normal'], 'at normal priority unless asked')
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'src', 'aistep_probe_logic.h'), encoding='utf-8') as f:
    text = f.read()
check('kRowMs=10000,kHereMs=40000,kAwayMs=40000,kBackMs=10000' in text and st.ROWS_OF == 9, 'nine rows, as the plugin says them')
print(f'stock_ai_step: {checks} checks, {len(failures)} failed')
sys.exit(bool(failures))
