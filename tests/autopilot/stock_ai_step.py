"""How long one step of the game's AI takes on the game's own biggest city map, read as the big world's battle reads it
(docs/re/npc-navmesh-re.md section 8), one command, one launch of the game:

  python tests/autopilot/stock_ai_step.py [--waves a,bc,carriers,boss] [--below-normal] [--dry]

NW_RINKAI01 with every file as the game's archives have it (its installed navigation is baked anew by tools/rebuild_navigation.py), and
on it the big-world mission of Sakae: the same friends, the same waves of the same enemies, one mission a wave, each site near
enough to be on this map's ground. The enemies are sent at the players at once. The probe (`probe streamworld aistep`,
src/aistep_probe_logic.h) reads the longest step of every ten seconds: 40 s with the player in the town, 40 s with the player held 150 m
outside the navigation (no route leads there), 10 s back. Nothing of how the game plays is changed but the player's health.

It waits for the game queue, mounts All Forces, and puts every file back byte for byte, as bigworld_run.py does; the installed test range
must be there. Muted. --dry: everything made and checked, the game not touched. About 12 minutes. The game runs at normal
priority, as the big world's battle was read (run 24 of 2026-12-24): --below-normal is easier on the desk, but reads long steps (967 ms that day)
that say nothing about the limits, and says so. Kept in build/:
stock_ai_step.log (the plugin's rows), stock_ai_step.json. Exit code 0: every wave was read and everything is back. It judges no limit:
the last lines give what MOST_AI_STEP_MS and MOST_AI_STEP_AWAY_MS (streamworld_analyze.py) are and what was read now.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import json
import os
import re
import shutil
import sys
import time

import allforces_launch
import bigworld_mission
import bigworld_run as bw
import bigworld_watch
import drive
import edf41_maps
import gamedir
import gamelease
import live_place
import launch_log
import make_bigmap
import streamworld
import streamworld_analyze as base
from combined_arms_mission import mission_rmpa

MAP = 'NW_RINKAI01'
MEMBERS = ('MAC', 'MAD', 'RAB', *edf41_maps.NAVMESH)
PLACE = 'sakae'
BUILD = bw.BUILD
WORK = os.path.join(BUILD, 'stock_ai_step')
KEPT = os.path.join(BUILD, 'stock_ai_step.log')
PILOT = os.path.join(BUILD, 'stock_ai_step_autopilot.log')
SAVED = os.path.join(BUILD, 'stock_ai_step.json')
INI = ('RangePlace=1', 'TerrainDestruction=0', 'StreamWorldProps=1', 'Debug=0')    # the installed dig data is of the installed MAC
# wave -> the comment its part of the mission's script begins with
WAVES = {'a': 'Site a: ', 'bc': 'Sites b and c ', 'carriers': 'The transports ', 'boss': 'Site d: '}
AWAY = (757.0, 40.0, -296.0)     # the navigation of both agents ends at x 607
PROBE = 'probe streamworld aistep x={:.0f} y={:.0f} z={:.0f}'.format(*AWAY)
PROBE_S, ROWS_OF = 150.0, 9
ENDED = ('AISTEP done', 'AISTEP stop:', 'AISTEP request refused')
# Where each point of the mission stands on this map: on the one connected walkable ground of the big agents, open for the radius that
# bigworld_mission gives the point, level within 2 m (found off line in the archives' NAVMESH_H). The sites are 280-820 m off.
SPOTS = {
    'heli': (8.0, 9.2, -309.0), 'player': (-11.0, 9.99, -296.0), 'tank_1': (32.0, 5.11, -312.0), 'tank_2': (-16.0, 9.9, -316.0),
    'apc': (22.0, 15.34, -338.0), 'patrol': (-8.0, 10.31, -332.0), 'squad_1': (12.0, 9.96, -284.0), 'squad_2': (-27.0, 9.89, -296.0),
    'squad_3': (38.0, 15.0, -334.0), 'a1': (353.0, -0.1, -208.0), 'a2': (288.0, 0.22, -289.0), 'a3': (370.0, -7.0, -261.0),
    'b1': (-332.0, 9.93, -233.0), 'b2': (-362.0, 9.91, -274.0), 'b3': (-286.0, 9.91, -254.0), 'c1': (386.0, -7.0, 399.0),
    'c2': (356.0, -7.0, 336.0), 'c3': (465.0, -7.0, 340.0), 'd1': (-380.0, -7.0, 430.0), 'd2': (-356.0, -7.0, 386.0), 'd3': (-336.0, -7.0, 454.0),
    'a_air': (353.0, 109.9, -208.0), 'b_air': (-332.0, 119.93, -233.0), 'c_air': (386.0, 103.0, 399.0), 'd_air': (-380.0, 103.0, 430.0)}


def plan() -> dict:
    """The place's plan (bigworld_mission.plans) with its points on this map."""
    p = bigworld_mission.plans()[PLACE]
    if set(p['points']) != set(SPOTS):
        raise SystemExit(f'the points of {PLACE}\'s mission are others now: {sorted(set(p["points"]) ^ set(SPOTS))}')
    return p | {'points': {n: [*SPOTS[n], v[3]] for n, v in p['points'].items()}}


def script(p: dict, wave: str) -> bytes:
    """The place's mission script with this map and one of its waves, whose enemies are sent at once; it never ends by itself."""
    text = bigworld_mission.script(PLACE, p).decode('utf-8-sig')
    was = f'"app:/Map/{streamworld.place_map(PLACE)}.mac"'
    head, *parts = text.split('\n    // ')
    mine = [x for x in parts if x.startswith(WAVES[wave])]
    if head.count(was) != 1 or len(mine) != 1 or len(parts) != len(WAVES):
        raise SystemExit(f'{PLACE}\'s mission script is not as this was written for ({wave})')
    lines = [x for x in mine[0].split('\n')[1:] if not re.match(r'    (Fight\(\w+\)|Wait\(3\.0\)|MissionClear\(\));', x) and x.strip() not in ('', '}')]
    body = '\n'.join(lines).replace('    Wait(20.0);\n', '')       # its flyers with it: the most there are at once
    if 'CreateEnemy' not in body:
        raise SystemExit(f'{PLACE}\'s wave {wave} makes no enemy')
    return (head.replace(was, f'"app:/Map/{MAP}.mac"') + f'\n    // {mine[0].splitlines()[0]}\n{body}\n    SendTeamEncount(TEAM_ID_ENEMY);\n'
            '    while (true) {\n        Wait(1.0);\n    }\n}\n').encode('utf-8-sig')


def missions(waves: tuple[str, ...]) -> dict[str, bytes]:
    """dest under Mods -> bytes, a mission for each wave in the test range pack's first rows."""
    p = plan()
    points = mission_rmpa(bigworld_mission.spots(p))
    return {f'MISSION/{key}/{name}': data for key, w in zip(bw.ROWS, waves) for name, data in (('MISSION.AC', script(p, w)), ('MISSION.RMPA', points))}


def options(argv: list[str]) -> dict:
    o = {'waves': tuple(WAVES), 'normal': True, 'dry': False, 'place': PLACE}
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a == '--waves' and rest:
            named = rest.pop(0).split(',')
            if set(named) - set(WAVES):
                raise SystemExit(f'unknown wave in {",".join(named)}: {",".join(WAVES)}')
            o['waves'] = tuple(w for w in WAVES if w in named)
        elif a == '--dry':
            o['dry'] = True
        elif a == '--below-normal':
            o['normal'] = False
        else:
            raise SystemExit(f'unknown option {a}\n{__doc__}')
    return o


def read(rows: list[str]) -> tuple[dict | None, str | None]:
    """One wave's rows: ({'here', 'away': the longest step in ms, 'foes', 'allies': the most seen}, None), or (None, why it was not read)."""
    if not any('AISTEP done' in r for r in rows):
        return None, next((r.partition(' ')[2] for r in rows if 'AISTEP stop' in r or 'AISTEP request refused' in r), 'the probe never came to its end')
    got = [p for r in rows if (p := base.parse(r, 'AISTEP')) and 'ms' in p]
    if [p.get('row') for p in got] != list(range(ROWS_OF)):
        return None, f'rows {[p.get("row") for p in got]} of {ROWS_OF}: the game stood still for more than ten seconds'
    seen = [p for p in got if p.get('counted')]
    foes = max((p['foes'] for p in seen), default=0)
    if not foes:
        return None, 'no enemy was there'
    out = {'here': max(p['ms'] for p in got if not p['away']), 'away': max(p['ms'] for p in got if p['away']), 'foes': foes,
           'allies': max(p['allies'] for p in seen)}
    return (out, None) if out['here'] > 0 and out['away'] > 0 else (None, 'the AI made no step (ms=0)')


LIKE = 'normal'     # the priority bigworld_run.py's battle was read at, and MOST_AI_STEP_MS is to be read at


def verdict(waves: dict[str, list[str]], priority: str) -> tuple[list[str], bool, dict]:
    """(lines, every wave was read, what was read). `priority`: the game's, read back from it (drive.priority)."""
    lines, whole, out = [], True, {}
    for name, rows in waves.items():
        got, why = read(rows)
        if got is None:
            whole = False
            lines.append(f'NOT READ {name}: {why}')
            continue
        out[name] = got
        lines.append(f'{name}: player in the town {got["here"]:.0f} ms, out of reach {got["away"]:.0f} ms ({got["foes"]} enemies, {got["allies"]} friends)')
    if out and priority != LIKE:
        lines.append(f'NOT FOR THE LIMITS: read at {priority or "unknown"} priority, bigworld_run.py\'s battle at {LIKE}: MOST_AI_STEP_MS ({base.MOST_AI_STEP_MS}) and '
                     f'MOST_AI_STEP_AWAY_MS ({base.MOST_AI_STEP_AWAY_MS}) stay as they are')
    elif out:
        for k, name, now in (('here', 'MOST_AI_STEP_MS', base.MOST_AI_STEP_MS), ('away', 'MOST_AI_STEP_AWAY_MS', base.MOST_AI_STEP_AWAY_MS)):
            lines.append(f'{name}: {now} now (run 25 of 2026-12-24); the game\'s own map took {max(g[k] for g in out.values()):.0f} at the worst, at {priority} priority')
    return lines, whole and bool(out), out


class Waves(bw.Stages):
    """The run inside the launch: each wave's mission entered, its probe waited for."""

    def settings(self, mission: int) -> None:
        pass     # one ini for all of them

    def __call__(self) -> None:
        for i, name in enumerate(self.o['waves']):
            first = len(self.rows()) if self.done else 0
            print(f'--- {name}', flush=True)
            self.done[name] = {'rows': [first, first], 'why': None}
            still = bigworld_watch.Still()

            def ended() -> bool:
                return any(t in r for r in self.rows()[first:] for t in ENDED)     # noqa: B023 - called within this turn
            try:
                why = self.over or self.enter(i)
                if not why:
                    drive.command(self.game, PROBE, self.gate)
                    why = self.wait(ended, PROBE_S, lambda: still.look(self.rows()[self.since:], time.monotonic()))    # noqa: B023
            except drive.RunEnded as e:
                why = self.over = str(e)
            self.done[name] |= {'rows': [first, len(self.rows())], 'why': why}
            print(f'    {why or "over"}', flush=True)


def prepare(game: str, o: dict) -> list[str]:
    """SRC=DEST of all that goes in. Reads the game's own files only."""
    shutil.rmtree(WORK, ignore_errors=True)
    archives = edf41_maps.Archives(game)
    stock = {f'MAP/{MAP}.{m}': archives.read(f'{MAP}.{m}') for m in MEMBERS}
    return [f'{os.path.join(BUILD, "Mods", "Plugins", n + ".dll")}=Plugins/{n}.dll' for n in bw.PLUGINS] + bw.written(WORK, {**stock, **missions(o['waves'])})


def launch(game: str, o: dict, items: list[str]) -> tuple[int, dict[str, dict], list[str]]:
    """(drive.py's exit code, the waves, what was not put back)."""
    ini = os.path.join(game, 'Mods', make_bigmap.INI)
    ini_before = bw.read(ini)
    log = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
    start, gate, rc = launch_log.mark(log), drive.Gate(), 1
    run = Waves(game, o, '', {}, log, start, gate)
    drive.BELOW_NORMAL = not o['normal']
    try:
        rc = drive.run(game, 'range', 1, round(len(o['waves']) * (bw.LOAD_S + PROBE_S)) + 60, PILOT, place=tuple(bw.unlike(game, items)), ini=INI, during=run, gate=gate, calls=0)
    finally:
        with open(KEPT, 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(launch_log.launch_rows(log, start)) + '\n')
        left = []
        if drive.game_pids():
            left.append('the game is still running: everything put in stays (python tests/autopilot/drive.py restore once it is closed)')
        else:
            if ini_before is not None and bw.read(ini) != ini_before:
                with open(ini, 'wb') as f:
                    f.write(ini_before)
            if drive.anything_left(game) and not drive.restore_placed(game):
                left.append(f'not everything is put back: {drive.placed_dir(game)}')
    return rc, run.done, left


def main(argv: list[str]) -> int:
    if any(a in ('-h', '--help') for a in argv):
        print(__doc__)
        return 0
    o = options(argv)
    for path in (*(os.path.join(BUILD, 'Mods', 'Plugins', n + '.dll') for n in bw.PLUGINS), os.path.join(BUILD, 'tools', drive.NAME + '.dll')):
        if not os.path.isfile(path):
            print(f'{path} is missing: build.cmd, then cmake --build build --target EDF6Autopilot')
            return 1
    game = gamedir.find_or_dev()
    items = prepare(game, o)
    print(f'{len(items)} files made ready ({sum(os.path.getsize(i.partition("=")[0]) for i in items) / 1e6:.0f} MB): {MAP}, {" ".join(o["waves"])}')
    if o['dry']:
        return 0
    if drive.game_pids():
        print('the game is running: close it first (this run never touches a running game)')
        return 1
    for path in (KEPT, PILOT, SAVED):
        if os.path.exists(path):
            os.remove(path)
    with gamelease.lease(game, 'stock_ai_step.py ' + ' '.join(argv)):
        allforces_launch.mount(game, for_game=True)
        try:
            gone = bw.lacking(os.path.join(game, 'Mods'), PLACE)
            if gone:
                print('\n'.join(['the test range is not installed whole:', *gone]))
                return 1
            rc, done, left = launch(game, o, items)
        finally:
            if drive.game_pids():
                print('!!! the game is still running: All Forces stays mounted (allforces_launch.recover)')
            else:
                allforces_launch.unmount(game)
    with open(KEPT, encoding='utf-8', errors='replace') as f:
        rows = f.read().splitlines()
    lines, whole, got = verdict({w: rows[slice(*done[w]['rows'])] if w in done else [] for w in o['waves']}, drive.priority)
    with open(SAVED, 'w', encoding='utf-8', newline='\n') as f:
        json.dump({'map': MAP, 'read': got, 'waves': done, 'priority': drive.priority, 'for_limits': drive.priority == LIKE}, f, indent=1)
    print('\n'.join(lines))
    print(f'the game at {drive.priority or "unknown"} priority')
    left += [f'{w}: {d["why"]}' for w, d in done.items() if d['why']]
    if rc:
        left.append(f'drive.py rc {rc} (said above)')
    print('\n'.join('FAIL ' + why for why in left))
    print('READ' if whole and not left else 'FAIL')
    return 0 if whole and not left else 1


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
