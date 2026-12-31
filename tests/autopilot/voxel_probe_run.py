"""The voxel buildings' probe, one command, one launch of the game, a plain YES / NO for each unknown P1 to P8 of
docs/plan-2026-12-22-voxel-buildings.md §10 and for the first two fallbacks of its §13:

  python tests/autopilot/voxel_probe_run.py [--build DIR] [--items P2,P1,...] [--dry]

It waits for the game queue (pylib/gamelease.py), mounts All Forces (tools/allforces_launch.py), puts in a build's two plugins with
EDF6VehicleCrew's linker map, the streamed test range and one mission on its open ground with three generated buildings
(tools/worldmap_buildings.py sample), a tank and two squads, all made here, and starts the game in the background and muted
(tests/autopilot/drive.py). The probe itself (tests/autopilot/voxel_probe.cpp) runs in the game: those of its items that share
nothing (the camera, the physics' time, the count of hits) side by side, the others in order, P2 and P1 first; it asks for photos, taken here of the window however it is covered. pylib/voxel_judge.py says what it all means.

An item that fails or faults takes no other with it. When the game itself dies in one, the items after it are NODATA:
`--items` with those runs them alone (what an item needs is added).

--build DIR: whose Mods/Plugins DLLs and EDF6VehicleCrew.map go in (default: this worktree's build/; EDF6Autopilot.dll is always
this one's: cmake --build build --target EDF6Autopilot). The map must be of that very DLL.
A game that stands still (no beat of the probe for a minute) has its stacks kept in stacks.txt and is ended, if this run started it.
--dry: everything made and checked, nothing of the game touched.

Every file put in is recorded with its original first and put back byte for byte once the game is closed. The game must be closed.
Kept in build/voxel_probe/: autopilot.log, plugin.log, vb*.bin, the photos, verdict.json.
Exit code: 0 when P1 and P2 each have a yes or a no and everything is put back (a NO is an answer), else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from dataclasses import asdict, dataclass, field

import numpy as np

import allforces_launch  # noqa: E402
import bigworld_run as big  # noqa: E402
import combined_arms_mission as ca  # noqa: E402
import drive  # noqa: E402
import edf41_maps  # noqa: E402
import gamedir  # noqa: E402
import gamelaunch  # noqa: E402
import gamelease  # noqa: E402
import live_place  # noqa: E402
import launch_log  # noqa: E402
import make_bigmap  # noqa: E402
import make_voxel_fracture  # noqa: E402
import mdb  # noqa: E402
import streamworld  # noqa: E402
import streamworld_props as swp  # noqa: E402
import streamworld_props_buildings as buildings  # noqa: E402
import voxel_judge as judge  # noqa: E402

SOURCE = os.path.join(drive.ROOT, 'tests', 'autopilot', 'voxel_probe.cpp')
START = (-252., 225.)                                 # the player's place on the range (combined_arms_mission's Unit Lab), facing +z
HOUSE, BLOCK = (f'edf6bldpk_sample_000{i}' for i in (1, 3))        # building_gen.sample_footprints: the gabled one, the plain box
FIELD = ((HOUSE, 0, 75), (BLOCK, -60, 110), (HOUSE, -60, 150))    # voxel_probe.cpp kProbeField: the last hidden by the one before it
LANES, SQUAD_AFTER_S = (-30, -55), 20                 # voxel_probe.cpp kLaneX; the walls stand long before
SOLDIERS = ('app:/object/aiarmysoldier_s_af_leader.sgo', 'app:/object/aiarmysoldier_s_follower1.sgo')
TANK_AFTER_S = 8                                        # the streamed ground lies 4 to 5 s after the player: made before that, the tank falls 600 m
TANK = 'app:/object/v505_tank_mission.sgo'
INI = ('RangePlace=1', 'TerrainDestruction=1', 'StreamWorldProps=1', 'Debug=0', 'VoxelBuildings=0')     # the probe's own bodies and draws, nobody else's
BARE_M = 60.                                            # voxel_probe.cpp's farthest picture of a building is taken from within it
RUNTIME = ('VoxelTotals', 'VoxelRay', 'VoxelFallen', 'VoxelSootShown', 'VoxelSelfCheck', 'VoxelStands', 'VoxelHeard', 'VoxelWorking')  # src/voxel_runtime.h: only the acceptance needs them
STOCK_CITIES = ('NW_KITAGUNICITY',)                   # sampled for the vertex layouts a real building may have
FLIGHT = 'probe streamworld straight dist=6000 speed=800 alt=200 shiftat=2048'      # src/streamworld.cpp: out along +x, the origin moved on the way
CDB = r'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe'
STILL_S = 60                                          # the probe says a beat every 5 s from the scene's tick: this long without one, and the game stands
QUIET_S = 15                                          # longer than a game that has stopped has anything more to say of its frames
RATE = re.compile(r'FRAMERATE [\d.]+ s: ticks ([\d.]+)/s')        # src/frame_rate.cpp, every 5 s
FLOWN = re.compile(r'SWRUN (straight done|stop:|refused|request refused)')


@dataclass
class Plan:
    """One launch: what differs between the probe and the acceptance (voxel_run.py)."""
    work: str                                         # made and kept here, emptied first
    field: tuple[tuple[str, float, float], ...]       # (model, x, z from the player's start)
    squads: bool
    start: str = ''                                   # the probe's command, `out=` added
    symbols: tuple[str, ...] = ()                     # must be in the build's map
    build: str = ''
    ini: tuple[str, ...] = INI
    longest: int = 900                                # s in the mission
    photos: dict[str, np.ndarray] = field(default_factory=dict)

    def at(self, name: str) -> str:
        return os.path.join(self.work, name)


def prop_id(i: int) -> int:
    return 0x5658_0000_0000_0001 + i


def field_files(game: str, plan: Plan) -> dict[str, bytes]:
    """MAP/ files: the sample's pack and a props table with `plan.field` on it."""
    big.SAMPLE = plan.at('sample')
    big.sample_pack(game)
    with open(os.path.join(big.SAMPLE, 'sample.buildings.json'), encoding='utf-8') as f:
        table = json.load(f)
    pack = table['packs'][0] if isinstance(table['packs'][0], str) else table['blocks'][0]['objects'][0]['pack']
    blocks: dict[tuple[int, int], list[dict]] = {}
    for i, (model, dx, dz, *yaw) in enumerate(plan.field):
        x, z = START[0] + dx, START[1] + dz
        blocks.setdefault(swp.block_of(x, z), []).append({
            'id': f'{prop_id(i):016x}', 'model': model, 'pack': pack, 'pos': [x, 0., z], 'yaw_deg': yaw[0] if yaw else 0., 'dy': 0., 'durability': 4000., 'source': f'voxel:{i}'})
    table['blocks'] = [{'cx': cx, 'cz': cz, 'objects': objects} for (cx, cz), objects in sorted(blocks.items())]
    templates, props, fars = buildings.convert(table, buildings.donor(game))
    lost = buildings.unanswered(templates, big.SAMPLE)
    if lost or len(props) != len(plan.field):
        raise SystemExit(f'the props table is not whole: {len(props)} of {len(plan.field)}, unanswered {lost}')
    out = {f'MAP/{streamworld.RANGE_MAP}.PROPS': swp.write(templates, props, fars)}
    for name in os.listdir(big.SAMPLE):
        if not name.endswith('.json'):
            with open(os.path.join(big.SAMPLE, name), 'rb') as f:
                out[f'MAP/{name}'] = f.read()
    return out


def mission(plan: Plan) -> dict[str, bytes]:
    """The Unit Lab's script with a tank 28 m beside the player, once the ground is there, and, 20 s in, a squad down each of the two lanes."""
    def at(dx: float, dz: float, y: float = 1.) -> tuple[float, float, float]:
        return START[0] + dx, y, START[1] + dz
    points = {'player': (at(0, 0), at(0, 100)), 'tank': (at(28, 0, 3.), at(28, 100, 3.))}
    nodes, routes = [], []
    late = ''
    if plan.squads:
        for k, dx in enumerate(LANES):
            name = f'lane{k}'
            points[f'squad{k}'] = (at(dx, -10), at(dx, 100))
            indices = list(range(len(nodes), len(nodes) + 4))
            routes.append(dict(i0=-1, name=name, namelen=len(name), idx=indices))
            for j, i in enumerate(indices):
                label = f'{name}_{j}'
                nodes.append(dict(index=i, links=indices[max(0, j - 1):j] + indices[j + 1:j + 2], id=10000 + i, name=label, namelen=len(label),
                                  pos=ca._vec(at(dx, -10 + 20 * j)), props={'items': [('rmpa_float_WayPointWidth', '-1')]}))
            late += (f'    CreateFriendSquad("squad{k}", 7.0, "{SOLDIERS[0]}", "{SOLDIERS[1]}", 3, 1.0, false)'
                     f'.SetAiRoute("{name}_0").SetAiEncountRouteCancel(false);\n')
    script = ca.lab_files()[ca.LAB_SCRIPT].decode('utf-8')

    def put(before: str, text: str) -> None:
        nonlocal script
        if script.count(before) != 1:
            raise SystemExit(f'the Unit Lab\'s script has not one {before!r}')
        script = script.replace(before, text + before)
    put('    PreloadPlayerResource();', ''.join(f'    Preload("{p}", -1);\n' for p in (TANK, *(SOLDIERS if plan.squads else ()))))
    put('    while (true)', f'    Wait({TANK_AFTER_S}.0);\n    CreateVehicle2("tank", "{TANK}", 1.0);\n' + (f'    Wait({SQUAD_AFTER_S - TANK_AFTER_S}.0);\n{late}' if plan.squads else ''))
    return {'MISSION.AC': script.encode('utf-8'), 'MISSION.RMPA': ca.mission_rmpa(points, routes, nodes)}


def symbols(runtime: bool) -> tuple[str, ...]:
    """The decorated names voxel_probe.cpp looks up."""
    with open(SOURCE, encoding='utf-8') as f:
        names = re.findall(r'\{"(\?[^"]+)",&api\.', f.read())
    if len(names) < 10:
        raise SystemExit(f'only {len(names)} names found in {SOURCE}')
    return tuple(n for n in names if runtime or not any(f'?{r}@' in n for r in RUNTIME))


def build_problems(plan: Plan) -> list[str]:
    """What the build whose plugins go in is missing: a DLL, its map, a name in it."""
    out = [f'{p}: missing' for p in plugin_files(plan) if not os.path.isfile(p)]
    if out:
        return out
    dll, map_path = plugin_files(plan)[0], plugin_files(plan)[-2]
    with open(dll, 'rb') as f:
        head = f.read(0x1000)
    stamp = struct.unpack_from('<I', head, struct.unpack_from('<I', head, 0x3C)[0] + 8)[0]
    with open(map_path, encoding='utf-8', errors='replace') as f:
        text = f.read()
    m = re.search(r'^ Timestamp is ([0-9a-f]+)', text, re.M)
    if not m or int(m[1], 16) != stamp:
        out.append(f'{map_path}: not the map of {dll}')
    have = {ln.split()[1] for ln in text.splitlines() if ln.startswith(' 0001:') and len(ln.split()) > 3}
    return out + [f'{map_path}: no {name}' for name in plan.symbols if name not in have]


def plugin_files(plan: Plan) -> list[str]:
    return [*(os.path.join(plan.build, 'Mods', 'Plugins', n + '.dll') for n in big.PLUGINS), os.path.join(plan.build, 'EDF6VehicleCrew.map'),
            os.path.join(big.BUILD, 'tools', drive.NAME + '.dll')]


def bare(plan: Plan):
    """Where no grass may stand: all of the field, and as far round it as the eye of any picture. A blade before a wall is drawn and
    never met; no picture can be held against the rays with it there."""
    xs, zs = [START[0] + dx for dx in (0., *(f[1] for f in plan.field))], [START[1] + dz for dz in (0., *(f[2] for f in plan.field))]
    x0, x1, z0, z1 = min(xs) - BARE_M, max(xs) + BARE_M, min(zs) - BARE_M, max(zs) + BARE_M
    return lambda x, z: (x >= x0) & (x <= x1) & (z >= z0) & (z <= z1)


def broken_faces(items: list[str], made: dict[str, bytes]) -> list[str]:
    """What goes in as the broken faces' pack, a line a file: it must be what the generator of this very checkout has just made."""
    out, at = [], {dest.lower(): src for src, _, dest in (i.partition('=') for i in items)}
    for name, data in sorted(made.items()):
        have = big.read(at[name.lower()]) if name.lower() in at else None
        if have != data:
            raise SystemExit(f'{name}: what goes in is not what make_voxel_fracture.py makes')
        out.append(f'{name} sha256={hashlib.sha256(data).hexdigest()} bytes={len(data)}')
    return out


def prepare(game: str, plan: Plan) -> list[str]:
    """SRC=DEST of all that goes in. Reads the game's own files only; nothing of an earlier run is used again."""
    shutil.rmtree(plan.work, ignore_errors=True)
    os.makedirs(plan.work)
    fracture = make_voxel_fracture.build(game)
    files = {**streamworld.range_assets(game, bare(plan)), **field_files(game, plan), **fracture, **{f'MISSION/{big.ROWS[0]}/{n}': d for n, d in mission(plan).items()}}
    items = [f'{src}=Plugins/{os.path.basename(src)}' for src in plugin_files(plan)[:-1]]
    items += big.written(plan.at('put'), files)
    said = broken_faces(items, fracture)
    with open(plan.at('fracture.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(said) + '\n')
    print('\n'.join(said))
    return items


# ---- in the launch ----
def stacks(pid: int, out: str, symbols_in: str) -> str | None:
    """Every thread's stack and time of a game that stands, into `out`: read from outside (cdb -pv), nothing of it is stopped or changed.
    What went wrong, None: nothing."""
    try:
        with open(out, 'w', encoding='utf-8', errors='replace') as f:
            subprocess.run([CDB, '-pv', '-p', str(pid), '-y', symbols_in, '-c', '.lines -d; !runaway 7; ~*k 24; q'], stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT, timeout=180,
                           check=False)
    except (OSError, subprocess.TimeoutExpired) as e:
        return str(e)
    return None


class Watch:
    """drive.run's `during`: hands the probe its command, answers its photo requests, ends when it is done."""

    def __init__(self, game: str, plan: Plan, gate: drive.Gate, log: str = '', start: object = None) -> None:
        self.game, self.plan, self.gate = game, plan, gate
        self.log, self.start = log, start             # EDF6VehicleCrew.log and where this launch's rows begin in it
        self.flying: tuple[str, int] | None = None    # the flight asked for by this name, and how many rows that log had then
        self.had: int | None = None                   # how many rows of the plugin's there were when the probe had been QUIET_S without one
        self.last = ''                                # what the probe said it does or waits for
        self.why: str | None = 'the mission was never entered'

    def photo(self, name: str) -> None:
        try:
            hwnd = drive.game_window()
            if not hwnd:
                raise RuntimeError('no game window')
            img = drive.capture(hwnd).convert('RGB')
            img.save(self.plan.at(name + '.png'))
            self.plan.photos[name] = np.asarray(img)
        except (OSError, RuntimeError, AssertionError) as e:
            print(f'    photo {name}: {e}', flush=True)

    def stands(self, since: float) -> None:
        """The game stands, or the probe alone: its stacks kept, and the one this run started ended (never another), so that the run goes on to put everything back."""
        rates = [float(m[1]) for r in self.plugin_rows()[self.had:] if (m := RATE.search(r))]
        what = f'the game went on ({rates[-1]:.1f} ticks/s) but the probe did not' if rates and rates[-1] > 0 else 'the game stood still'
        self.why = f'{what}: no beat of it for {since:.0f} s; the last it said: {self.last or "nothing, not even that it was asked"}'
        started = self.gate.started
        print(f'!!! {self.why}', flush=True)
        if not started or not started.alive() or started.pid not in drive.game_pids():
            print('    not this run\'s own game: left as it is', flush=True)
            return
        bad = stacks(started.pid, self.plan.at('stacks.txt'), os.path.join(self.plan.build, 'Mods', 'Plugins'))
        print(f'    its stacks: {bad or self.plan.at("stacks.txt")}', flush=True)
        gamelaunch.abandon(self.game, started, None)

    def plugin_rows(self) -> list[str]:
        """What the plugin has said in this launch: its frames too, whatever the probe does."""
        return launch_log.launch_rows(self.log, self.start)

    def flight(self) -> None:
        """The flight's end, however it ended, told to the probe that waits for it."""
        if self.flying is None:
            return
        name, had = self.flying
        over = next((r for r in self.plugin_rows()[had:] if FLOWN.search(r)), None)
        if over:
            print(f'    {over}', flush=True)
            drive.command(self.game, f'probe voxel ack {name}', self.gate)
            self.flying = None

    def __call__(self) -> None:
        try:
            seen = len(drive.rows(self.game))
            drive.command(self.game, f'probe voxel start out={self.plan.work}{self.plan.start}', self.gate)
            beat, stopped = time.monotonic(), None
            end = beat + self.plan.longest
            while time.monotonic() < end:
                rows = drive.rows(self.game)
                for row in rows[seen:]:
                    m = re.search(r'\bVXPROBE (begin|end|fault|shot|fly|done|refused|stop|beat|doing|numberless)(?![-\w]) ?(.*)', row)
                    if not m:
                        continue
                    beat, self.had = time.monotonic(), None
                    if m[1] in ('beat', 'doing', 'begin'):
                        self.last = f'{m[1]} {m[2]}'.strip()
                    if m[1] in ('beat', 'doing'):
                        continue
                    if m[1] == 'shot':
                        self.photo(m[2].strip())
                        drive.command(self.game, f'probe voxel ack {m[2].strip()}', self.gate)
                    else:
                        print(f'    {m[1]} {m[2]}', flush=True)
                    if m[1] == 'fly':
                        self.flying = m[2].strip(), len(self.plugin_rows())
                        drive.command(self.game, FLIGHT, self.gate)
                    if m[1] == 'stop':
                        stopped = f'the probe gave up: {m[2]}'
                    if m[1] in ('done', 'refused'):
                        self.why = stopped if m[1] == 'done' else f'refused {m[2]}'
                        return
                seen = len(rows)
                self.flight()
                if not drive.game_pids():
                    self.why = 'the game exited'
                    return
                if self.had is None and time.monotonic() - beat > QUIET_S:
                    self.had = len(self.plugin_rows())
                if time.monotonic() - beat > STILL_S:
                    self.stands(time.monotonic() - beat)
                    return
                time.sleep(0.1)
            self.why = f'not over in {self.plan.longest} s; the last the probe said: {self.last or "nothing"}'
        except drive.RunEnded as e:
            self.why = str(e)


def launch(game: str, plan: Plan, items: list[str]) -> tuple[int, str | None, list[str]]:
    """(drive.py's exit code, why the probe was not over, what was not put back)."""
    ini = os.path.join(game, 'Mods', make_bigmap.INI)
    ini_before = big.read(ini)
    log = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
    start, gate = launch_log.mark(log), drive.Gate()
    watch = Watch(game, plan, gate, log, start)
    rc, left = 1, []
    try:
        rc = drive.run(game, 'range', 1, plan.longest + big.LOAD_S, plan.at('autopilot.log'), place=tuple(big.unlike(game, items)), ini=plan.ini, during=watch, gate=gate)
    finally:
        with open(plan.at('plugin.log'), 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(launch_log.launch_rows(log, start)) + '\n')
        if drive.game_pids():
            left.append('the game is still running: everything put in stays (python tests/autopilot/drive.py restore once it is closed)')
        else:
            if ini_before is not None and big.read(ini) != ini_before:
                with open(ini, 'wb') as f:
                    f.write(ini_before)
            if drive.anything_left(game) and not drive.restore_placed(game):
                left.append(f'not everything is put back: {drive.placed_dir(game)}')
    return rc, watch.why, left


@dataclass
class Ended:
    """How the whole launch went: `broke`, why it did not run to its end; `left`, what was not put back. Either may be so without the other."""
    rows: list[str] = field(default_factory=list)     # the autopilot's
    broke: list[str] = field(default_factory=list)
    left: list[str] = field(default_factory=list)


def go(game: str, plan: Plan, items: list[str], what: str) -> Ended:
    """The whole launch, mounted and queued for."""
    with gamelease.lease(game, what):
        allforces_launch.mount(game, for_game=True)
        try:
            if not os.path.isdir(os.path.join(game, 'Mods', 'MISSION', *big.ROWS[0].split('/'))):
                print(f'{big.ROWS[0]}: the test range is not installed')
                return Ended(broke=['not launched: the test range is not installed'])
            rc, why, left = launch(game, plan, items)
        finally:
            if drive.game_pids():
                print('!!! the game is still running: All Forces stays mounted (allforces_launch.recover)')
            else:
                allforces_launch.unmount(game)
    rows, plugin = lines_of(plan.at('autopilot.log')), lines_of(plan.at('plugin.log'))
    broke = ([f'the probe: {why}'] if why else []) + ([f'drive.py rc {rc} (said above)'] if rc else []) + crashes([*rows, *plugin])
    for line in left + broke:
        print('FAIL ' + line)
    return Ended(rows, broke, left)


def crashes(rows: list[str]) -> list[str]:
    """What the plugins' own crash handler said (src/crash_dump.cpp), where and in which dump. A game that dies as it is closed has answered
    everything and ends like any other (city, 2026-12-24, twice): only this says so."""
    return list(dict.fromkeys(f'crashed: {m[1]}' for r in rows if (m := re.search(r'\bCRASH unhandled exception: (.*)', r))))


def lines_of(path: str) -> list[str]:
    return (big.read(path) or b'').decode('utf-8', 'replace').splitlines()


# ---- the vertices ----
def layout(mesh: mdb.Mesh) -> str:
    """As voxel_probe.cpp writes one: name, channel, format, offset."""
    return ','.join(f'{e.name}{e.channel}:{e.fmt}@{e.offset}' for e in mesh.elems)


def models(rab: bytes):  # noqa: ANN201 - yields (file name, mdb.Mdb)
    for f in mdb.rab_read(rab).files:
        if f.name.lower().endswith('.mdb'):
            yield f.name, mdb.mdb_read(f.data)


def vertices(plan: Plan, rows: list[str]) -> dict[int, str | None]:
    """Which mesh of the pack each vertex buffer read back is, byte for byte."""
    known = {}
    for name in os.listdir(plan.at('sample')):
        if name.upper().endswith('.RAB'):
            for model, md in models(big.read(os.path.join(plan.at('sample'), name))):
                known.update({mesh.vdata: f'{model} mesh {i}.{j}' for i, o in enumerate(md.objects) for j, mesh in enumerate(o.meshes)})
    out = {}
    for row in judge.Rows(rows, 'VXPROBE').of('P3'):
        if 'read' in row.words and row.kv.get('written') == '1':
            i = int(row.kv['geometry'])
            out[i] = known.get(big.read(plan.at(f'vb{i}.bin')))
    return out


def layouts(game: str, plan: Plan) -> dict[str, dict[str, int]]:
    """{where: {vertex layout: meshes}} of the generated buildings and of the sampled stock cities."""
    out = {}
    archives = edf41_maps.Archives(game)
    pack = next(n for n in os.listdir(plan.at('sample')) if n.upper().endswith('.RAB'))
    for where, rab in (('generated', big.read(os.path.join(plan.at('sample'), pack))), *((c, archives.read(f'{c}.RAB')) for c in STOCK_CITIES)):
        seen: dict[str, int] = {}
        for _, md in models(rab):
            for mesh in (m for o in md.objects for m in o.meshes):
                seen[layout(mesh)] = seen.get(layout(mesh), 0) + 1
        out[where] = dict(sorted(seen.items(), key=lambda kv: -kv[1]))
    return out


# ---- one command ----
def options(argv: list[str], doc: str) -> dict:
    o = {'build': big.BUILD, 'items': judge.ITEMS, 'dry': False}
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a == '--build' and rest:
            o['build'] = os.path.abspath(rest.pop(0))
        elif a == '--items' and rest:
            named = tuple(rest.pop(0).upper().split(','))
            if set(named) - set(judge.ITEMS):
                raise SystemExit(f'unknown item in {",".join(named)}: {",".join(judge.ITEMS)}')
            o['items'] = judge.with_needs(named)
        elif a == '--dry':
            o['dry'] = True
        else:
            raise SystemExit(f'unknown option {a}\n{doc}')
    return o


def ready(game: str, plan: Plan) -> list[str] | None:
    """Everything made and checked: what goes in, None when something is missing (said)."""
    if re.search(r'\s', plan.work):
        raise SystemExit(f'{plan.work}: the probe\'s command cannot carry a folder with blanks')
    bad = build_problems(plan)
    if bad:
        print('\n'.join(['the build is not whole (build.cmd, cmake --build build --target EDF6Autopilot, or --build DIR):', *bad]))
        return None
    items = prepare(game, plan)
    print(f'{len(items)} files made ready ({sum(os.path.getsize(i.partition("=")[0]) for i in items) / 1e6:.0f} MB) in {plan.work}')
    return items


def asked(items: tuple[str, ...]) -> str:
    return f' items={",".join(judge.runs(items))}'


def running() -> bool:
    if drive.game_pids():
        print('the game is running: close it first (this run never touches a running game)')
        return True
    return False


def main(argv: list[str]) -> int:
    if any(a in ('-h', '--help') for a in argv):
        print(__doc__)
        return 0
    o = options(argv, __doc__)
    plan = Plan(os.path.join(big.BUILD, 'voxel_probe'), FIELD, 'P8' in o['items'], asked(o['items']), symbols(False), o['build'])
    game = gamedir.find_or_dev()
    items = ready(game, plan)
    if items is None:
        return 1
    kinds = layouts(game, plan)
    for where, seen in kinds.items():
        print(f'vertex layouts, {where}: ' + '; '.join(f'{n} x {k}' for k, n in seen.items()))
    if o['dry']:
        return 0
    if running():
        return 1
    ended = go(game, plan, items, 'voxel_probe_run.py ' + ' '.join(argv))
    verdicts = judge.probe(ended.rows, plan.photos, {'vertices': vertices(plan, ended.rows)}, o['items'])
    with open(plan.at('verdict.json'), 'w', encoding='utf-8', newline='\n') as f:
        json.dump({'verdicts': [asdict(v) for v in verdicts], 'layouts': kinds}, f, ensure_ascii=False, indent=1)
    for v in verdicts:
        print(v.line())
        print(''.join(f'           {fact}\n' for fact in v.facts[:12]), end='')
    print('RULING ' + judge.ruling(verdicts))
    answered = judge.gates_answered(verdicts) or not set(judge.GATES) <= set(o['items'])
    ok = answered and not ended.broke and not ended.left
    print('ANSWERED' if ok else 'NOT ANSWERED')
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
