"""The big world's live acceptance, one command, one launch of the game, PASS / FAIL by itself (docs/re/streamworld-re.md §14.7):

  python tests/autopilot/bigworld_run.py [--place sakae] [--stages objects,track,...] [--normal-priority] [--dry]

It waits for the game queue (pylib/gamelease.py), mounts All Forces (tools/allforces_launch.py), puts this build's two plugins, this
build's test range ground, the place's ground, buildings and woods (made here as the installer makes them) and four missions in, and
starts the game in the background (tests/autopilot/drive.py). What the scenes hold is made by the plugin: the first two missions are
empty ground with the player on it, no stock mission's map is used. Then, one after another (tests/autopilot/bigworld_analyze.py
judges each):

  the open test ground   objects    generated buildings from an extra pack laid, hit, photographed, let go; 20 pack cycles
                         track      the player towed 50 km round the track: digs, the far shot, tanks, memory
                         straight   50 km in one line, the room's origin moving with the player (docs §9.6 E1)
                         shift      the worlds moved under a tank at rest, two ways: along with their boxes and
                                    back, and the game's way, the boxes staying
                         creep      only when named: why an empty tank does not come to rest. A tank on the level and one on a slope,
                                    here and then on the stock plain (the fourth mission): what of ours writes the turret switched off,
                                    then everything of ours, then the turret's say in the game's own test for rest; the worlds
                                    moved 9 and 27 km off (src/creep_probe_logic.h)
  the stock plain        swap       a stock map after the streamed one and before the place's: the physics worlds' size there and back
  PLACE's own ground     place      soldiers round real buildings, every collision layer at one's walls, then 12 laps of the track over
                                    ground, buildings and woods: what was destroyed comes back destroyed; frames, memory
                         landing    3 km in one line and down onto the ground
                         room       the mission entered anew; a building's place with a soldier, an ant, an empty tank, the player on
                                    foot and the player in a tank in it as the building comes up
                         tank       only when named, the shortest there is (a load and about 20 s): the room stage's empty tank alone
                         bug        only when named, as short: its ant alone
  PLACE's own mission    battle     the player leaves the fight and comes back
                         win        each wave stands 20 s and is killed, until the mission itself is won
  the buildings as voxels, only when named and with no other stage (a launch without a cap on its frames, about 15 minutes):

    python tests/autopilot/bigworld_run.py --place sakae --stages voxelshift,voxel,voxelroom        (and --place prague)

  the open test ground   voxelshift the room's origin moved while ten blown up houses' blocks are in the air
  PLACE's own ground     voxel      one building holed (what is drawn, met and hit held against each other), one felled, then looked at from far
                                    off, where they are drawn merged, and once more back there; the tick's processor time, the frames, the memory
                         voxelroom  the mission entered anew; a soldier, a tank and an ant in the place of a building with a way out of it
                                    stay as it comes up again, one under a hole in the roof does not

These need nothing of what is installed but All Forces' test range: the place's tables of buildings with their voxels' recipes (.PROPS) and
packs are made here from the model pack and put in for the run, and with everything else put back after it. The photos and the probe's own
files are kept with the stage's (below; tests/autopilot/bigworld_voxel.py).

A stage that can no longer come to its end is given up at once, not at its limit, with the reason (tests/autopilot/bigworld_watch.py):
its mission's map never came or did not go live, the plugin never got the probe, the probe or the whole game stands still. The stages
that need what is missing are not begun and said so; none of it passes. What the machine did besides (free memory, the processes that
took the processor: tests/autopilot/machine_load.py) is kept as each stage begins and over it, and printed with a stage that is red
for its times.

Every file it puts in is recorded on disk with its original first (drive.place_file) and put back byte for byte once the game is closed;
one already there with the same bytes is left alone. Anything not put back fails the run; `python tests/autopilot/drive.py restore` puts
back what a killed run left. The four missions stand in rows of the test range's pack for the run (the range, and its first three
PvP presets), so the installed test range must have been put in once; nothing else of it is relied on.

--stages: only these (in the order above). --dry: everything made and checked, nothing of the game touched.
--normal-priority: the game at normal priority, no higher (default: below normal, drive.BELOW_NORMAL); the priority it was found at is in
the result either way (build/bigworld_run.json, and a line of the output).
Needs build.cmd's two plugins and `cmake --build build --target EDF6Autopilot`. The game must be closed. Kept in build/ of the last launch: bigworld_run.log
(its plugin rows), bigworld_run_autopilot.log, bigworld_run.json (the stages, for bigworld_analyze.py). Of each stage, as soon as it is over, in
build/bigworld_PLACE_STAGE/ until that stage of that place is run again: plugin.log, autopilot.log, stage.json (bigworld_analyze.py's two files,
of this stage alone), verdict.txt and its photos.
Run 23 of 2026-12-24: track 245 s, swap 20, place 805, landing 45, room 100, battle 91, win 100; the others not run then; `--stages creep` alone about 6. Each
stage's time is printed at the end. Exit code: 0 when every stage passed and everything is put back, else 1.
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
import bigworld_watch  # noqa: E402
import combined_arms_mission  # noqa: E402
import drive  # noqa: E402
import gamedir  # noqa: E402
import gamelease  # noqa: E402
import live_place  # noqa: E402
import launch_log  # noqa: E402
import machine_load  # noqa: E402
import make_bigmap  # noqa: E402
import make_edf5_campaign as packs  # noqa: E402
import streamworld  # noqa: E402
import streamworld_objects_run as objects_run  # noqa: E402
import streamworld_place  # noqa: E402
import world_fit  # noqa: E402

BUILD = os.path.join(drive.ROOT, 'build')
WORK = os.path.join(BUILD, 'bigworld_run')          # what is put in, made here
SAMPLE = os.path.join(WORK, 'sample')               # the generated buildings of the objects stage
KEPT = os.path.join(BUILD, 'bigworld_run.log')
PILOT = os.path.join(BUILD, 'bigworld_run_autopilot.log')
SAVED = os.path.join(BUILD, 'bigworld_run.json')
PLUGINS = ('EDF6VehicleCrew', 'EDF6AutoTurret')
INI = ('RangePlace=1', 'TerrainDestruction=1', 'StreamWorldProps=1', 'Debug=0')
ROWS = packs.definition_keys(packs.RANGE)[:4]        # open ground, the place's ground, the place's mission, the stock plain
TRACK_M, PLACE_M, PLACE_SPEED = 50000, 131000, 200   # the props' memory rule (streamworld_props_analyze.LEAST_LAPS) wants 12 laps of 10.8 km
RUN_ENDED = ('SWRUN done', 'SWRUN stop', 'SWRUN request refused', 'SWRUN refused')
MISSION_OF = {**dict.fromkeys(('objects', 'track', 'straight', 'shift', 'creep'), 0), **dict.fromkeys(('place', 'landing', 'room', 'tank', 'bug'), 1),
              **dict.fromkeys(('battle', 'win'), 2), 'swap': 3, 'voxelshift': 0, 'voxel': 1, 'voxelroom': 1}
ROOMS = {'room': 1, 'tank': 2, 'bug': 3, 'voxelroom': 4}      # src/streamworld_props.cpp kRoomSpans
ANEW = tuple(ROOMS)     # begins in its mission entered anew: landing leaves the player 3 km off, past the buildings, and place its ruins
LOAD_S = 600
STOPPED = ('SWRUN stop: asked', 'SWRUN idle', 'SWRUN refused: the streamed ground')
STOP_S = 30.0
SWAP_S = 90.0      # from the stock plain's start to its first frame


def folder(place: str, stage: str) -> str:
    """What is kept of a stage: no other place's launch and no other stage writes there."""
    return os.path.join(BUILD, f'bigworld_{place}_{stage}')


def limits(asked: dict) -> dict[str, float]:
    """The longest each stage's probe may take, its map's load along with it (creep: on each of its two grounds)."""
    return {'objects': objects_run.longest(asked) if asked else 0, 'track': 400 + TRACK_M / 400, 'straight': 180 + analyze.STRAIGHT_M / 400,
            'shift': 260, 'swap': SWAP_S, 'creep': analyze.CREEP_S, 'place': 700 + PLACE_M / PLACE_SPEED, 'landing': 180 + analyze.LANDING_M / 100,
            # src/streamworld_props.cpp RoomTick: the 45 s the player sits there, a tank's load and drop, 3 s of calm before each
            # or each given up at its minute
            'room': bigworld_watch.LIVE_S + 45 + 5 * 60, **dict.fromkeys(('tank', 'bug'), bigworld_watch.LIVE_S + 60),
            'battle': bigworld_watch.LIVE_S + 14 + 30 + 20 + 1 + 26,     # src/streamworld.cpp AwayStep: 14 s there, 30 s away, 20 s home, 1 s away
            'win': 1200, 'voxelshift': 420, 'voxel': 900, 'voxelroom': bigworld_watch.LIVE_S + 4 * (60 + 12 * 4)}


def map_names(place: str) -> tuple[str, ...]:
    """The map of each of the run's missions, as the plugin's rows name it."""
    paths = streamworld.RANGE_PATH, streamworld.place_path(place), streamworld.place_path(place), combined_arms_mission.MAP
    return tuple(os.path.splitext(os.path.basename(p))[0].upper() for p in paths)


def options(argv: list[str]) -> dict:
    o = {'place': 'sakae', 'stages': analyze.STAGES, 'dry': False, 'normal': False}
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
        elif a == '--normal-priority':
            o['normal'] = True
        else:
            raise SystemExit(f'unknown option {a}\n{__doc__}')
    if voxels(o) and set(o['stages']) - set(analyze.VOXEL):
        raise SystemExit(f'{",".join(analyze.VOXEL)} are a launch of their own: their frames run without a cap')
    if o['place'] not in bigworld_mission.plans():
        raise SystemExit(f'no such place: {o["place"]} ({" ".join(bigworld_mission.plans())})')
    return o


def voxels(o: dict) -> bool:
    return bool(set(o['stages']) & set(analyze.VOXEL))


def settings_of(o: dict) -> tuple[str, ...]:
    if not voxels(o):
        return INI
    import bigworld_voxel
    return bigworld_voxel.INI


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
    if voxels(o):
        import bigworld_voxel
        import make_voxel_fracture
        for name in bigworld_voxel.PROBES:
            shutil.rmtree(folder(o['place'], name), ignore_errors=True)
            os.makedirs(folder(o['place'], name))
        items.append(f'{os.path.join(BUILD, "EDF6VehicleCrew.map")}=Plugins/EDF6VehicleCrew.map')       # the probe finds the runtime by it
        ranged, buildings = bigworld_voxel.sample(game, o['place'])
        items += written(os.path.join(WORK, 'range'), {**ranged, **buildings, **make_voxel_fracture.build(game), **missions(o['place'])})
    else:
        items += written(os.path.join(WORK, 'range'), {**streamworld.range_assets(game), **missions(o['place'])})
    ground, _ = streamworld_place.ground_files(game, o['place'], os.path.join(WORK, 'place'))
    items += ground
    if voxels(o):
        bigworld_voxel.field(o['place'], items)
    probe, asked = '', {}
    if 'objects' in o['stages']:
        sample_pack(game)
        asked = objects_run.options(['--pack-dir', SAMPLE, '--row', 'sample', '--shots', os.path.join(folder(o['place'], 'objects'), 'shots')])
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
        self.first_pilot = len(drive.rows(game))
        self.mission, self.entries = 0, 0
        self.since = 0                      # the plugin's rows when the mission was asked for
        self.dead: dict[int, str] = {}      # a mission nothing more can be run in: why
        self.over: str | None = None        # nothing at all can: why
        self.left: int | None = None        # the mission a stage that did not come to its end may still run in

    def rows(self) -> list[str]:
        return launch_log.rows_since(self.log, self.start)

    def wait(self, done, seconds: float, stuck) -> str | None:  # noqa: ANN001 - done() -> bool, stuck() -> bigworld_watch.Stuck | None
        """None once done(), else why it never was; what else cannot be run now is kept (dead, over)."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if done():
                return None
            if not drive.game_pids():
                self.over = 'the game exited'
                return self.over
            got = stuck()
            if got:
                if got.rest == 'game':
                    self.over = got.why
                elif got.rest == 'mission':
                    self.dead[self.mission] = got.why
                return got.why
            time.sleep(1)
        return f'not over in {seconds:.0f} s'

    def ended(self, name: str, first: int, texts: tuple[str, ...], pilot=lambda: False) -> str | None:  # noqa: ANN001
        """The stage's probe waited for: one of `texts` in the plugin's rows from `first` on, or pilot()."""
        watch = bigworld_watch.Watch(name, map_names(self.o['place'])[self.mission], self.mission != 3, analyze.FIRST[name])
        rows: list[str] = []

        def done() -> bool:
            rows[:] = self.rows()
            return any(t in r for r in rows[first:] for t in texts) or pilot()
        return self.wait(done, limits(self.asked)[name], lambda: watch.look(rows[self.since:], rows[first:], time.monotonic()))

    def settings(self, mission: int) -> None:
        """The ini the mission wants."""
        if mission == 2:
            # what the battle's probe and its count of the fight want; the frames are judged before
            with self.gate.writing():
                drive.replace_placed(self.game, 'Plugins/EDF6VehicleCrew.ini', drive.ini_with(self.game, ('Debug=1',)))

    def enter(self, mission: int) -> str | None:
        """The run's mission `mission` entered (None), or why not."""
        if mission == self.mission:
            return None
        self.settings(mission)
        name = f'range:{mission}'
        seen, self.entries, self.since = len(drive.rows(self.game)), self.entries + 1, len(self.rows())
        drive.command(self.game, drive.next_command(name, 1), self.gate)
        loading = bigworld_watch.Still()
        why = self.wait(lambda: drive.entry_outcome(drive.rows(self.game)[seen:], self.entries) is not None, LOAD_S,
                        lambda: loading.look(self.rows()[self.since:], time.monotonic()))
        if not why:
            how, got = drive.entry_outcome(drive.rows(self.game)[seen:], self.entries)
            if how != 'entered':
                why = got
            else:
                self.mission = mission
                why = drive.entry_mismatch(got, *((drive.mission_target(self.game, name)[0]), 1, drive.mission_target(self.game, name)[1]))
        if not why:
            return None
        self.dead[mission] = f'mission {name}: {why}'
        return self.dead[mission]

    def stop(self) -> str | None:
        """What the last stage left running stopped, so that this one can begin (else `SWRUN refused: a run is going`): None, or why not."""
        if self.left != self.mission:      # nothing left, or in a mission that is over
            return None
        first = len(self.rows())
        drive.command(self.game, 'probe streamworld stop', self.gate)
        why = self.wait(lambda: any(t in r for r in self.rows()[first:] for t in STOPPED), STOP_S, lambda: None)
        if not why:
            self.left = None
        return why and f'what the stage before left running could not be stopped: {why}'

    def ask(self, name: str, first: int) -> str | None:
        """The stage's probe handed over and waited for: None, or why it is not over."""
        def send(*lines: str) -> None:
            drive.command(self.game, '\n'.join(lines), self.gate)
        if name == 'objects':
            send(self.probe)
            return self.ended(name, first, objects_run.ENDED)
        if name == 'track':
            send(f'probe streamworld racetrack dist={TRACK_M} speed=400 slots=9 digs=3 tow=1 outer=1')
            return self.ended(name, first, RUN_ENDED)
        if name == 'straight':
            send(f'probe streamworld straight dist={analyze.STRAIGHT_M:.0f} speed=400')
            return self.ended(name, first, ('SWRUN straight done', *RUN_ENDED[1:]))
        if name == 'shift':
            # A for the way there and back, B what the game does (StreamWorldMoveLocal keeps the boxes). C is B with every body's
            # caches thrown away, which nothing but the probe does: ask for it by hand if B is ever red
            send('probe swshift mode=AB d=2000 n=6 wait=10')
            return self.ended(name, first, ('SWSHIFT done', 'SWSHIFT stop:', 'SWSHIFT request refused', 'SWSHIFT refused'))
        if name == 'swap':
            return self.ended(name, first, (analyze.FIRST[name],))     # no probe: the plugin says it at the first frame
        if name == 'creep':
            for mission in (0, 3):   # the streamed ground, the stock plain
                why = self.enter(mission)
                if why:
                    return why
                here = len(self.rows()) if mission else first
                send('probe swshift creep')
                why = self.ended(name, here, ('SWCREEP done', 'SWCREEP stop:', 'SWSHIFT request refused', 'SWSHIFT refused'))
                if why:
                    return why
            return None
        if name == 'place':
            send('probe swprops destroy=6 break=4 settle=60 walk=3 layers=1',
                 f'probe streamworld racetrack dist={PLACE_M} speed={PLACE_SPEED} slots=9 digs=3 tow=1 outer=1')
            return self.ended(name, first, RUN_ENDED)
        if name == 'landing':
            send(f'probe streamworld straight dist={analyze.LANDING_M:.0f} speed=100 alt=200')
            return self.ended(name, first, ('SWRUN straight done', *RUN_ENDED[1:]))
        if name in ANEW:
            send(f'probe swprops room={ROOMS[name]}')
            return self.ended(name, first, ('SWROOM done', 'SWROOM stop:', 'SWPTEST request refused'))
        if name in ('voxelshift', 'voxel'):
            import bigworld_voxel
            import voxel_probe_run
            seen, plan = len(drive.rows(self.game)), bigworld_voxel.plan_of(self.o['place'], name)
            watch = voxel_probe_run.Watch(self.game, plan, self.gate, self.log, self.start)
            live = self.live(name)
            if live:
                return live
            watch()
            self.done[name] |= {'pilot': drive.rows(self.game)[seen:], 'work': plan.work,
                                'cap': [r for r in self.rows() if 'FRAMERATE FrameRateCap=' in r][-1:]}      # said once, in the launch's first rows
            if not drive.game_pids():
                self.over = 'the game exited'
            return watch.why
        if name == 'battle':
            send('probe streamworld away')
            return self.ended(name, first, ('SWBATTLE over', *RUN_ENDED[1:]))
        seen = len(drive.rows(self.game))
        send(drive.cycle_command(1, 3600, False), 'probe streamworld win')
        why = self.ended(name, first, ('SWRUN stop: win', 'SWRUN refused', 'SWRUN request refused'),
                         lambda: any('CYCLE result=' in r for r in drive.rows(self.game)[seen:]))
        self.done[name]['pilot'] = [r for r in drive.rows(self.game)[seen:] if 'CYCLE' in r]
        return why

    def live(self, name: str) -> str | None:
        """The mission's own ground laid under the player (None), or why not: the probe has no wait of its own for a map."""
        row, still = f'STREAMWORLD live on {map_names(self.o["place"])[self.mission]}:', bigworld_watch.Still()
        why = self.wait(lambda: any(row in r for r in self.rows()[self.since:]), bigworld_watch.MAP_S + bigworld_watch.LIVE_S,
                        lambda: still.look(self.rows()[self.since:], time.monotonic()))
        if why:
            self.dead[self.mission] = f'{name}: its ground did not go live: {why}'
        return self.dead.get(self.mission)

    def stage(self, name: str) -> None:
        first, piloted = (len(self.rows()), len(drive.rows(self.game))) if self.done else (0, self.first_pilot)   # the first stage's own load too
        print(f'--- {name}', flush=True)
        stage = self.done[name] = {'rows': [first, first], 'why': None, 'place': self.o['place'],
                                   'dist': {'track': TRACK_M, 'place': PLACE_M, 'straight': analyze.STRAIGHT_M,
                                            'landing': analyze.LANDING_M}.get(name)}
        before = machine_load.look()
        time.sleep(1)
        began = machine_load.look()
        stage['machine'] = {'before': machine_load.between(before, began)}
        print(f'    {machine_load.text(stage["machine"]["before"])}', flush=True)
        if name in ANEW and any(MISSION_OF[n] == self.mission for n in self.done if n != name):
            self.mission = -1
        try:
            stage['why'] = self.enter(MISSION_OF[name]) or self.stop() or self.ask(name, first)
        except drive.RunEnded as e:
            stage['why'] = self.over = str(e)
        if stage['why']:
            self.left = self.mission
        stage['rows'][1] = len(self.rows())
        stage['machine']['over'] = machine_load.between(began, machine_load.look())
        stage['secs'] = stage['machine']['over']['secs']
        print(f'    {stage["why"] or "over"} ({stage["rows"][1] - first} rows, {stage["secs"]:.0f} s)', flush=True)
        pilot = drive.rows(self.game)
        keep(self.o['place'], name, stage, self.rows()[first:stage['rows'][1]], pilot[piloted if piloted <= len(pilot) else 0:])   # a log begun anew: all of it

    def __call__(self) -> None:
        for name in self.o['stages']:
            why = self.over or self.dead.get(MISSION_OF[name])
            if why:
                self.done[name] = {'rows': [0, 0], 'skipped': why}
                print(f'--- {name}: not run: {why}', flush=True)
            else:
                self.stage(name)


def text(path: str, lines: list[str]) -> None:
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')


def keep(place: str, name: str, stage: dict, rows: list[str], pilot: list[str]) -> None:
    """A stage's own rows and what bigworld_analyze.py reads of it, in its folder: here whatever becomes of the launch after it."""
    here = folder(place, name)
    os.makedirs(here, exist_ok=True)
    text(os.path.join(here, 'plugin.log'), rows)
    text(os.path.join(here, 'autopilot.log'), pilot)
    keep_stage(place, name, stage, len(rows))


def keep_stage(place: str, name: str, stage: dict, rows: int) -> None:
    with open(os.path.join(folder(place, name), 'stage.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump({'asked': [name], 'stages': {name: stage | {'rows': [0, rows]}}}, f, indent=1)


def tails(place: str, stages: dict[str, dict], launch: list[str]) -> None:
    """What a voxel stage's world said once the stage was over (the next one's rows, or the end of the launch) told to that stage, here and in
    its folder: its judge has to answer for it, the next one's does not."""
    import bigworld_voxel
    for name in bigworld_voxel.PROBES:
        stage = stages.get(name)
        if stage and not stage.get('skipped'):
            stage['tail'] = bigworld_voxel.tail(launch, stage['rows'][1])
            keep_stage(place, name, stage, stage['rows'][1] - stage['rows'][0])


def read(path: str) -> bytes | None:
    try:
        with open(path, 'rb') as f:
            return f.read()
    except OSError:
        return None


def longest(o: dict, asked: dict) -> int:
    """Seconds the whole launch may take: every stage's own limit and the loads."""
    each = limits(asked)
    return round(sum(each[s] * (2 if s == 'creep' else 1) + 15 for s in o['stages'])) + 2 * LOAD_S + 60 + 120 * sum(s in o['stages'] for s in ANEW)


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
    settings = tuple('Debug=1' if s == 'Debug=0' and first == 2 else s for s in settings_of(o))
    rc = 1
    drive.BELOW_NORMAL = not o['normal']
    try:
        rc = drive.run(game, f'range:{first}' if first else 'range', 1, longest(o, asked), PILOT, place=tuple(unlike(game, items)), ini=settings,
                       during=run, gate=gate, calls=0)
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


def save(run: dict) -> None:
    with open(SAVED, 'w', encoding='utf-8', newline='\n') as f:
        json.dump(run, f, indent=1)


def main(argv: list[str]) -> int:
    if any(a in ('-h', '--help') for a in argv):
        print(__doc__)
        return 0
    o = options(argv)
    for path in (*(os.path.join(BUILD, 'Mods', 'Plugins', n + '.dll') for n in PLUGINS), os.path.join(BUILD, 'tools', drive.NAME + '.dll')):
        if not os.path.isfile(path):
            print(f'{path} is missing: build.cmd, then cmake --build build --target EDF6Autopilot')
            return 1
    if voxels(o):
        import bigworld_voxel
        import voxel_probe_run
        if bad := voxel_probe_run.build_problems(bigworld_voxel.plan_of(o['place'], 'voxel')):
            print('\n'.join(['the build is not whole (build.cmd, cmake --build build --target EDF6Autopilot):', *bad]))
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
    for name in o['stages']:
        if name not in analyze.VOXEL_PROBES:           # theirs is what prepare() has just written
            shutil.rmtree(folder(o['place'], name), ignore_errors=True)
    with gamelease.lease(game, 'bigworld_run.py ' + ' '.join(argv)):
        allforces_launch.mount(game, for_game=True)
        try:
            gone = lacking(os.path.join(game, 'Mods'), o['place'])
            if gone:
                print('\n'.join(['the test range is not installed whole:', *gone]))
                return 1
            stock = world_fit.big_world(drive.ini_with(game, settings_of(o)))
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
        to = os.path.join(folder(o['place'], 'objects'), 'shots')
        mine = objects_run.collect_shots(objects_run.analyze.this_run(rows[shots['rows'][0]:shots['rows'][1]]), to)
        shots['shots'] = objects_run.judge_shots(mine, SAMPLE, to, objects_run.row_items(asked['row'])) if mine else None
    tails(o['place'], stages, rows)
    saved = {'asked': o['stages'], 'stages': stages, 'ini': stock, 'priority': {'asked': drive.CLASSES[drive.wanted_class()], 'found': drive.priority}}
    save(saved)   # before the verdict: a judge that breaks leaves what it broke on
    lines, ok = analyze.judge(rows, stages, o['stages'], stock)
    save(saved | {'verdict': lines})
    print('\n'.join(lines))
    for name in o['stages']:
        if os.path.isdir(folder(o['place'], name)):
            text(os.path.join(folder(o['place'], name), 'verdict.txt'), analyze.of_stage(lines, name))
    print(f'the game at {drive.priority or "unknown"} priority ({drive.CLASSES[drive.wanted_class()]} asked)')
    if rc:
        print(f'FAIL drive.py rc {rc} (said above)')
    for why in left:
        print('FAIL ' + why)
    broke = bool(rc or left)
    print('FAIL' if broke else analyze.last_line(lines, ok))
    return 0 if ok and not broke else 1


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
