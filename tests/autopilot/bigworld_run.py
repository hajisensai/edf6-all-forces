"""The big world's live acceptance, one command, one launch of the game, PASS / FAIL by itself (docs/streamworld-re.md §14.7):

  python tests/autopilot/bigworld_run.py [--place sakae] [--stages objects,track,...] [--dry]

It waits for the game queue (pylib/gamelease.py), mounts All Forces (tools/allforces_launch.py), puts this build's two plugins, this
build's test range ground, the place's ground, buildings and woods (made here as the installer makes them) and four missions in, and
starts the game in the background (tests/autopilot/drive.py). What the scenes hold is made by the plugin: the first two missions are
empty ground with the player on it, no stock mission's map is used. Then, one after another (tests/autopilot/bigworld_analyze.py
judges each):

  the open test ground   objects    generated buildings from an extra pack laid, hit, photographed, let go; 20 pack cycles
                         track      the player towed 50 km round the track: digs, the far shot, tanks, memory
                         straight   50 km in one line, the room's origin moving with the player (docs §9.6 E1)
                         shift      the worlds moved under a tank at rest, three ways
                         creep      only when named: why an empty tank does not come to rest. A tank on the level and one on a slope,
                                    here and then on the stock plain (a fourth mission): what of ours writes the turret switched off,
                                    then everything of ours, then the turret's say in the game's own test for rest; the worlds
                                    moved 9 and 27 km off (src/creep_probe_logic.h)
  PLACE's own ground     place      soldiers round real buildings, one building's fall storey by storey, then 8 laps of the track over
                                    ground, buildings and woods: what was destroyed comes back destroyed; frames, memory
                         landing    3 km in one line and down onto the ground
  PLACE's own mission    battle     the player leaves the fight and comes back
                         win        each wave stands 20 s and is killed, until the mission itself is won

Every file it puts in is recorded on disk with its original first (drive.place_file) and put back byte for byte once the game is closed;
one already there with the same bytes is left alone. Anything not put back fails the run; `python tests/autopilot/drive.py restore` puts
back what a killed run left. The four missions stand in rows of the test range's pack for the run (the range, and its first three
PvP presets), so the installed test range must have been put in once; nothing else of it is relied on.

--stages: only these (in the order above). --dry: everything made and checked, nothing of the game touched.
Needs build.cmd's two plugins and `cmake --build build --target EDF6Autopilot`. The game must be closed. Kept in build/: bigworld_run.log
(this launch's plugin rows), bigworld_run_autopilot.log, bigworld_run.json (the stages, for bigworld_analyze.py) and bigworld_shots/.
About 50 minutes; `--stages creep` alone about 6. Exit code: 0 when every stage passed and everything is put back, else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import json
import os
import re
import shutil
import subprocess
import sys
import time

import allforces_launch  # noqa: E402
import bigworld_analyze as analyze  # noqa: E402
import bigworld_mission  # noqa: E402
import combined_arms_mission  # noqa: E402
import drive  # noqa: E402
import gamedir  # noqa: E402
import gamelease  # noqa: E402
import launch_log  # noqa: E402
import make_bigmap  # noqa: E402
import make_edf5_campaign as packs  # noqa: E402
import streamworld  # noqa: E402
import streamworld_objects_run as objects_run  # noqa: E402
import streamworld_place  # noqa: E402

BUILD = os.path.join(drive.ROOT, 'build')
WORK = os.path.join(BUILD, 'bigworld_run')          # what is put in, made here
SAMPLE = os.path.join(WORK, 'sample')               # the generated buildings of the objects stage
SHOTS = os.path.join(BUILD, 'bigworld_shots')
KEPT = os.path.join(BUILD, 'bigworld_run.log')
PILOT = os.path.join(BUILD, 'bigworld_run_autopilot.log')
SAVED = os.path.join(BUILD, 'bigworld_run.json')
PLUGINS = ('EDF6VehicleCrew', 'EDF6AutoTurret')
INI = ('RangePlace=1', 'TerrainDestruction=1', 'StreamWorldProps=1', 'Debug=0')
ROWS = packs.definition_keys(packs.RANGE)[:4]        # open ground, the place's ground, the place's mission, the stock plain
TRACK_M, PLACE_M, PLACE_SPEED = 50000, 100000, 200   # the props' memory rule wants 8 laps of 10.8 km
RUN_ENDED = ('SWRUN done', 'SWRUN stop', 'SWRUN request refused', 'SWRUN refused')
MISSION_OF = {**dict.fromkeys(('objects', 'track', 'straight', 'shift', 'creep'), 0), **dict.fromkeys(('place', 'landing'), 1),
              **dict.fromkeys(('battle', 'win'), 2)}
LOAD_S = 600


def options(argv: list[str]) -> dict:
    o = {'place': 'sakae', 'stages': analyze.STAGES, 'dry': False}
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a == '--place' and rest:
            o['place'] = rest.pop(0).lower()
        elif a == '--stages' and rest:
            named = rest.pop(0).split(',')
            o['stages'] = tuple(s for s in analyze.ALL if s in named)
            if set(named) - set(analyze.ALL):
                raise SystemExit(f'unknown stage in {",".join(named)}: {",".join(analyze.ALL)}')
        elif a == '--dry':
            o['dry'] = True
        else:
            raise SystemExit(f'unknown option {a}\n{__doc__}')
    if o['place'] not in bigworld_mission.plans():
        raise SystemExit(f'no such place: {o["place"]} ({" ".join(bigworld_mission.plans())})')
    return o


def empty(map_path: str, player: tuple) -> dict[str, bytes]:
    """The Unit Lab's script (the player on a map, nothing else) on another map; `player`: (where, what they face)."""
    script = combined_arms_mission.lab_files()[combined_arms_mission.LAB_SCRIPT]
    was = f'"{streamworld.RANGE_PATH}"'.encode()
    if script.count(was) != 1:
        raise SystemExit('the Unit Lab\'s script does not name its map once')
    return {'MISSION.AC': script.replace(was, f'"{map_path}"'.encode()), 'MISSION.RMPA': combined_arms_mission.mission_rmpa({'player': player})}


def missions(place: str) -> dict[str, bytes]:
    """dest under Mods -> bytes of the run's four missions, in the folders of ROWS."""
    plan = bigworld_mission.plans()[place]
    spots = bigworld_mission.spots(plan)
    own = {rel.rsplit('/', 1)[1]: data for rel, data in bigworld_mission.files(place, plan).items()}
    here = ((-252., 1., 225.), (-252., 1., 325.))
    four = (empty(streamworld.RANGE_PATH, here), empty(streamworld.place_path(place), spots['player']), own, empty(combined_arms_mission.MAP, here))
    return {f'MISSION/{key}/{name}': data for key, files in zip(ROWS, four) for name, data in files.items()}


def written(folder: str, files: dict[str, bytes]) -> list[str]:
    """`files` (dest under Mods -> bytes) written below `folder`: SRC=DEST for drive.py."""
    out = []
    for dest, data in files.items():
        path = os.path.join(folder, dest.replace('/', '__'))
        os.makedirs(folder, exist_ok=True)
        with open(path, 'wb') as f:
            f.write(data)
        out.append(f'{path}={dest}')
    return out


def sample_pack(game: str) -> None:
    """The sample buildings' pack made anew (tools/worldmap_buildings.py sample)."""
    shutil.rmtree(SAMPLE, ignore_errors=True)
    subprocess.run([sys.executable, '-B', os.path.join(drive.ROOT, 'tools', 'worldmap_buildings.py'), 'sample', '--out', SAMPLE, '--game', game],
                   check=True, stdout=subprocess.DEVNULL)


def prepare(game: str, o: dict) -> tuple[list[str], str, dict]:
    """(SRC=DEST of all that goes in, the objects stage's probe, its options). Reads the game's own files only."""
    shutil.rmtree(WORK, ignore_errors=True)
    os.makedirs(WORK)
    items = [f'{os.path.join(BUILD, "Mods", "Plugins", n + ".dll")}=Plugins/{n}.dll' for n in PLUGINS]
    items += written(os.path.join(WORK, 'range'), {**streamworld.range_assets(game), **missions(o['place'])})
    ground, _ = streamworld_place.ground_files(game, o['place'], os.path.join(WORK, 'place'))
    items += ground
    probe, asked = '', {}
    if 'objects' in o['stages']:
        sample_pack(game)
        asked = objects_run.options(['--pack-dir', SAMPLE, '--row', 'sample', '--shots', SHOTS])
        probe, extra = objects_run.request(asked, game)
        items += written(os.path.join(WORK, 'objects'), {f'MAP/{name}': data for name, data in extra.items()})
    dests = [i.partition('=')[2].lower() for i in items]
    twice = sorted({d for d in dests if dests.count(d) > 1})
    if twice:
        raise SystemExit(f'two files for one place: {", ".join(twice)}')
    return items, probe, asked


def unlike(game: str, items: list[str]) -> list[str]:
    """The items whose file is not already in Mods byte for byte."""
    return [i for i in items if drive._sha(i.partition('=')[0]) != drive._sha(os.path.join(game, 'Mods', i.partition('=')[2]))]


def lacking(mods: str, place: str) -> list[str]:
    """What the installed All Forces (its Mods tree `mods`) must have and has not: the range's pack rows, the vehicles the place's
    mission makes."""
    out = [f'{key}: not installed' for key in ROWS if not os.path.isdir(os.path.join(mods, 'MISSION', *key.split('/')))]
    script = bigworld_mission.script(place, bigworld_mission.plans()[place]).decode('utf-8-sig')
    for name in sorted({n.upper() for n in re.findall(r'app:/object/(edf6tr_\w+\.sgo)', script, re.IGNORECASE)}):
        if not os.path.isfile(os.path.join(mods, 'OBJECT', name)):
            out.append(f'OBJECT/{name}: not installed')
    return out


class Stages:
    """The run inside the launch (drive.run's `during`): each stage's probe handed over, waited for, its rows' bounds kept."""

    def __init__(self, game: str, o: dict, probe: str, asked: dict, log: str, start, gate: drive.Gate) -> None:  # noqa: ANN001
        self.game, self.o, self.probe, self.asked, self.log, self.start, self.gate = game, o, probe, asked, log, start, gate
        self.done: dict[str, dict] = {}
        self.mission, self.entries = 0, 0

    def rows(self) -> list[str]:
        return launch_log.rows_since(self.log, self.start)

    def wait(self, over, seconds: float) -> str | None:  # noqa: ANN001 - over() -> bool
        """None once over(), else why it never was."""
        end = time.time() + seconds
        while time.time() < end:
            if over():
                return None
            if not drive.game_pids():
                return 'the game exited'
            time.sleep(1)
        return f'not over in {seconds:.0f} s'

    def ended(self, first: int, texts: tuple[str, ...], seconds: float) -> str | None:
        return self.wait(lambda: any(t in r for r in self.rows()[first:] for t in texts), seconds)

    def enter(self, mission: int) -> str | None:
        """The run's mission `mission` entered (None), or why not."""
        if mission == self.mission:
            return None
        if mission == 2:
            # what the battle's probe and its count of the fight want; the frames are judged before
            with self.gate.writing():
                drive.replace_placed(self.game, 'Plugins/EDF6VehicleCrew.ini', drive.ini_with(self.game, ('Debug=1',)))
        name = f'range:{mission}'
        seen, self.entries = len(drive.rows(self.game)), self.entries + 1
        drive.command(self.game, drive.next_command(name, 1), self.gate)
        why = self.wait(lambda: drive.entry_outcome(drive.rows(self.game)[seen:], self.entries) is not None, LOAD_S)
        if why:
            return f'mission {name}: {why}'
        how, got = drive.entry_outcome(drive.rows(self.game)[seen:], self.entries)
        if how != 'entered':
            return f'mission {name}: {got}'
        self.mission = mission
        bad = drive.entry_mismatch(got, *((drive.mission_target(self.game, name)[0]), 1, drive.mission_target(self.game, name)[1]))
        return f'mission {name}: {bad}' if bad else None

    def ask(self, name: str, first: int) -> str | None:
        """The stage's probe handed over and waited for: None, or why it is not over."""
        def send(*lines: str) -> None:
            drive.command(self.game, '\n'.join(lines), self.gate)
        if name == 'objects':
            send(self.probe)
            return self.ended(first, objects_run.ENDED, objects_run.longest(self.asked))
        if name == 'track':
            send(f'probe streamworld racetrack dist={TRACK_M} speed=400 slots=9 digs=3 tow=1')
            return self.ended(first, RUN_ENDED, 400 + TRACK_M / 400)
        if name == 'straight':
            send(f'probe streamworld straight dist={analyze.STRAIGHT_M:.0f} speed=400')
            return self.ended(first, ('SWRUN straight done', *RUN_ENDED[1:]), 180 + analyze.STRAIGHT_M / 400)
        if name == 'shift':
            send('probe swshift mode=ABC d=2000 n=6 wait=10')
            return self.ended(first, ('SWSHIFT done', 'SWSHIFT stop:', 'SWSHIFT request refused', 'SWSHIFT refused'), 340)
        if name == 'creep':
            for mission in (0, 3):   # the streamed ground, the stock plain
                why = self.enter(mission)
                if why:
                    return why
                here = len(self.rows()) if mission else first
                send('probe swshift creep')
                why = self.ended(here, ('SWCREEP done', 'SWCREEP stop:', 'SWSHIFT request refused'), analyze.CREEP_S)
                if why:
                    return why
            return None
        if name == 'place':
            send('probe swprops destroy=6 break=4 settle=60 walk=3 storeys=1',
                 f'probe streamworld racetrack dist={PLACE_M} speed={PLACE_SPEED} slots=9 digs=3 tow=1')
            return self.ended(first, RUN_ENDED, 700 + PLACE_M / PLACE_SPEED)
        if name == 'landing':
            send(f'probe streamworld straight dist={analyze.LANDING_M:.0f} speed=100 alt=200')
            return self.ended(first, ('SWRUN straight done', *RUN_ENDED[1:]), 180 + analyze.LANDING_M / 100)
        if name == 'battle':
            send('probe streamworld away')
            why = self.ended(first, ('SWBATTLE return', *RUN_ENDED[1:]), 400)
            time.sleep(10)   # some of the fight after it
            return why
        seen = len(drive.rows(self.game))
        send(drive.cycle_command(1, 3600, False), 'probe streamworld win')
        why = self.wait(lambda: any('CYCLE result=' in r for r in drive.rows(self.game)[seen:]) or
                        any('SWRUN stop: win' in r or 'SWRUN re' in r and 'refused' in r for r in self.rows()[first:]), 1200)
        self.done[name]['pilot'] = [r for r in drive.rows(self.game)[seen:] if 'CYCLE' in r]
        return why

    def __call__(self) -> None:
        try:
            for name in self.o['stages']:
                first = len(self.rows()) if self.done else 0   # the first stage's own load too
                print(f'--- {name}', flush=True)
                stage = self.done[name] = {'rows': [first, first], 'why': None, 'place': self.o['place'],
                                           'dist': {'track': TRACK_M, 'place': PLACE_M, 'straight': analyze.STRAIGHT_M,
                                                    'landing': analyze.LANDING_M}.get(name)}
                stage['why'] = self.enter(MISSION_OF[name]) or self.ask(name, first)
                stage['rows'][1] = len(self.rows())
                print(f'    {stage["why"] or "over"} ({stage["rows"][1] - first} rows)', flush=True)
                if not drive.game_pids():
                    return
        except drive.RunEnded as e:
            if self.done:
                last = self.done[list(self.done)[-1]]
                last['why'] = str(e)
                last['rows'][1] = max(last['rows'][1], len(self.rows()))


def read(path: str) -> bytes | None:
    try:
        with open(path, 'rb') as f:
            return f.read()
    except OSError:
        return None


def longest(o: dict, asked: dict) -> int:
    """Seconds the whole launch may take: every stage's own limit and the loads."""
    each = {'objects': objects_run.longest(asked) if asked else 0, 'track': 525, 'straight': 305, 'shift': 340, 'creep': 2 * analyze.CREEP_S, 'place': 1200, 'landing': 210,
            'battle': 410, 'win': 1200}
    return sum(each[s] for s in o['stages']) + 2 * LOAD_S + 60


def launch(game: str, o: dict, items: list[str], probe: str, asked: dict) -> tuple[int, dict[str, dict], list[str]]:
    """(drive.py's exit code, the stages, what was not put back)."""
    ini = os.path.join(game, 'Mods', make_bigmap.INI)
    ini_before = read(ini)
    log = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
    start = launch_log.mark(log)
    gate = drive.Gate()
    run = Stages(game, o, probe, asked, log, start, gate)
    first = MISSION_OF[o['stages'][0]]
    run.mission = first
    settings = tuple('Debug=1' if s == 'Debug=0' and first == 2 else s for s in INI)
    rc = 1
    try:
        rc = drive.run(game, f'range:{first}' if first else 'range', 1, longest(o, asked), PILOT, place=tuple(unlike(game, items)), ini=settings,
                       during=run, gate=gate)
    finally:
        with open(KEPT, 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(launch_log.launch_rows(log, start)) + '\n')
        left = []
        if drive.game_pids():
            left.append('the game is still running: everything put in stays (python tests/autopilot/drive.py restore once it is closed)')
        else:
            if ini_before is not None and read(ini) != ini_before:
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
    for path in (*(os.path.join(BUILD, 'Mods', 'Plugins', n + '.dll') for n in PLUGINS), os.path.join(BUILD, 'tools', drive.NAME + '.dll')):
        if not os.path.isfile(path):
            print(f'{path} is missing: build.cmd, then cmake --build build --target EDF6Autopilot')
            return 1
    game = gamedir.find_or_dev()
    items, probe, asked = prepare(game, o)
    size = sum(os.path.getsize(i.partition('=')[0]) for i in items)
    print(f'{len(items)} files made ready ({size / 1e6:.0f} MB) for {o["place"]}')
    if o['dry']:
        return 0
    if drive.game_pids():
        print('the game is running: close it first (this run never touches a running game)')
        return 1
    for path in (KEPT, PILOT, SAVED):
        if os.path.exists(path):
            os.remove(path)
    shutil.rmtree(SHOTS, ignore_errors=True)
    with gamelease.lease(game, 'bigworld_run.py ' + ' '.join(argv)):
        allforces_launch.mount(game, for_game=True)
        try:
            gone = lacking(os.path.join(game, 'Mods'), o['place'])
            if gone:
                print('\n'.join(['the test range is not installed whole:', *gone]))
                return 1
            rc, stages, left = launch(game, o, items, probe, asked)
        finally:
            if drive.game_pids():
                print('!!! the game is still running: All Forces stays mounted (allforces_launch.recover)')
            else:
                allforces_launch.unmount(game)
    with open(KEPT, encoding='utf-8', errors='replace') as f:
        rows = f.read().splitlines()
    shots = stages.get('objects')
    if shots:
        mine = objects_run.collect_shots(objects_run.analyze.this_run(rows[shots['rows'][0]:shots['rows'][1]]), SHOTS)
        shots['shots'] = objects_run.judge_shots(mine, SAMPLE, SHOTS, objects_run.row_items(asked['row'])) if mine else None
    with open(SAVED, 'w', encoding='utf-8', newline='\n') as f:
        json.dump({'asked': o['stages'], 'stages': stages}, f, indent=1)
    lines, ok = analyze.judge(rows, stages, o['stages'])
    print('\n'.join(lines))
    if rc:
        print(f'FAIL drive.py rc {rc} (said above)')
    for why in left:
        print('FAIL ' + why)
    ok = ok and not rc and not left
    print('PASS' if ok else 'FAIL')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
