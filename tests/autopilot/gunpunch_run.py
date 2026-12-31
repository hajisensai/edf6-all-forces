"""One command for the guns' punch, before against after (docs/plans/feature-gun-punch.md; plugin side src/gunpunch_bench.cpp):
takes the game queue, mounts All Forces, puts this build's EDF6VehicleCrew.dll in, enters the empty test range in the
background as a Fencer with the 30 mm Gallic cannon and, in that one launch,

  1. on foot: one shot of the Gallic cannon pictured with the switches off and on (the reference; the player's own camera);
  2. per vehicle (GDF-005, BMPT, Blacker, then the Varius as the second reference): boarded by the game's own ride, one
     shot of its gun pictured from abeam of the muzzle with GunPunchFx / GunBarrelRecoil / GunShake all 0, then all on, the
     ini hot-reloaded in between, the camera at one place; then a burst with the real pad's trigger held in the player's
     own view, on and off, every frame's drawn camera, aim and barrel logged.

Then the game is quit, everything put back, the pictures moved out of the game's folder to build/gunpunch/<time>/, and
gunpunch_analyze.py prints the verdict and writes the before / after sheets beside them.

  python tests/autopilot/gunpunch_run.py [--only GDF005,BMPT,BLACKER,VARIUS] [--no-foot] [--split] [--models DIR] [--audible]

--thermal: after the last vehicle burst, test white/black hot in first person on an equipped seat.
--thermal-isolate: also collect the sight cycle after cooldown with layers off, then with GPU effects off.
--split: each vehicle also one shot with only the fire (fx), only the shake and recoil (kick) and the fire without its
heat haze (cold), to look at; not judged.
--models: files a generator's --out wrote (make_gdf005.py: the barrels' own bones), put in for this run where they differ
from the installed ones and put back after it.
Silent throughout (drive.py's check fails the run otherwise); --audible plays the sound: ask the user first.
Needs build.cmd's build/Mods/Plugins/EDF6VehicleCrew.dll and build/tools/EDF6Autopilot.dll. The game must be closed.
Exit code: 0 when it passed, else 1.
"""
from __future__ import annotations

import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import filecmp
import glob
import os
import re
import shutil
import sys
import time
from collections.abc import Callable

import allforces_launch  # noqa: E402
import drive  # noqa: E402
import gamedir  # noqa: E402
import gamelease  # noqa: E402
import live_place  # noqa: E402
import gunpunch_analyze as analyze  # noqa: E402
import launch_log  # noqa: E402
import streamworld_props_analyze as launch  # noqa: E402

SWITCHES = ('GunPunchFx', 'GunBarrelRecoil', 'GunShake')
VEHICLES = {'GDF005': 'EDF6TR_GDF005_MISSION', 'BMPT': 'EDF6TR_BMPT_MISSION', 'BLACKER': 'V505_TANK_MISSION',
            'VARIUS': 'V601_TANK_AI'}
SECONDS = 420          # the longest stay; it quits as soon as the sets are through
BURST = 300            # game frames logged in a burst: the pad held the first HOLD_MS of them, the rest is the settling
HOLD_MS = 2800
INI = 'Plugins/EDF6VehicleCrew.ini'
# The turret stays as it is: decoupled, it goes after what the side camera looks at, and the sets fire apart.
BENCH_INI = ('RangePlace=1', 'DecoupledTurretCam=0', 'GpuFxHeatHaze=1')
LOADOUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'loadouts', 'fencer_gallic.ini')


# --split's shots: which of the switches a thing in the pictures comes from.
SPLIT = {'fx': ('GunPunchFx=1', 'GunBarrelRecoil=0', 'GunShake=0'), 'kick': ('GunPunchFx=0', 'GunBarrelRecoil=1', 'GunShake=1'),
         'cold': ('GunPunchFx=1', 'GunBarrelRecoil=0', 'GunShake=0', 'GpuFxHeatHaze=0')}


def settings(on: bool) -> tuple[str, ...]:
    return tuple(f'{key}={int(on)}' for key in SWITCHES)


def options(argv: list[str]) -> dict:
    o: dict = {'only': list(VEHICLES), 'foot': True, 'audible': False, 'models': None, 'split': False}
    rest = list(argv)
    while rest:
        a = rest.pop(0)
        if a == '--audible':
            o['audible'] = True
        elif a == '--split':
            o['split'] = True
        elif a == '--no-foot':
            o['foot'] = False
        elif a == '--models' and rest:
            o['models'] = os.path.abspath(rest.pop(0))
            if not os.path.isdir(o['models']):
                raise SystemExit(f'--models: no directory {o["models"]}')
        elif a == '--only' and rest:
            o['only'] = rest.pop(0).upper().split(',')
            unknown = [n for n in o['only'] if n not in VEHICLES]
            if unknown:
                raise SystemExit(f'--only takes {",".join(VEHICLES)}, not {",".join(unknown)}')
        else:
            raise SystemExit(f'unknown option {a}\n{__doc__}')
    return o


def plan(only: list[str], foot: bool, split: bool = False) -> list[tuple[str, str]]:
    """The run's steps in order: ('ini', 'off'|'on') and ('cmd', the probe's command). The switches change as few times as
    the pairs allow: each vehicle's four sets need two reloads."""
    steps: list[tuple[str, str]] = []
    state = 'off'     # the launch's ini

    def turn(to: str) -> None:
        nonlocal state
        if to != state:
            steps.append(('ini', to))
            state = to

    def both(rows: Callable[[str], list[str]]) -> None:
        first = state
        for tag in (first, 'on' if first == 'off' else 'off'):
            turn(tag)
            steps.extend(('cmd', c) for c in rows(tag))

    if foot:
        both(lambda tag: [f'foot tag={tag}'])
    for name in only:
        both(lambda tag, row=VEHICLES[name]: [f'shot row={row} tag={tag}', f'burst row={row} tag={tag} frames={BURST}'])
        for tag in SPLIT if split else ():
            turn(tag)
            steps.append(('cmd', f'shot row={VEHICLES[name]} tag={tag}'))
        if split:
            turn('on')
    steps.append(('cmd', 'finish'))
    return steps


class Session:
    """What `during` does with the game: the ini, the probe's commands, the pad, each waited for by its log row."""

    def __init__(self, game: str, gate: drive.Gate, log: str, start: int) -> None:
        self.game, self.gate, self.log, self.start = game, gate, log, start
        self.seen = 0
        self.failed: list[str] = []

    def wait(self, parts: tuple[str, ...], seconds: float) -> str | None:
        """The next row (from the last one taken) holding one of `parts`, or None after `seconds`."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            rows = launch.rows_since(self.log, self.start)
            for i in range(self.seen, len(rows)):
                if any(p in rows[i] for p in parts):
                    self.seen = i + 1
                    return rows[i]
            time.sleep(0.1)
        return None

    def ini(self, tag: str) -> None:
        with self.gate.writing():
            with open(os.path.join(self.game, 'Mods', INI), 'rb') as f:
                raw = f.read()
            drive.replace_placed(self.game, INI, drive.ini_text_with(raw, SPLIT.get(tag) or (*settings(tag == 'on'), 'GpuFxHeatHaze=1')))
        if self.wait(('CONFIG reloaded',), 15) is None:
            raise RuntimeError(f'the ini ({tag}) was not reloaded in 15 s')

    def probe(self, command: str) -> None:
        # A rendering gap is the only reason to re-fire. Keep each attempt
        # under a different set id, with its own two before-pictures.
        # Never retry based on the apparent quality of the shot.
        verb = command.split()[0]
        for attempt in range(1, 4):
            row = self._probe_once(command)
            if 'GUNPUNCH FAILED' in row:
                self.failed.append(f'{command}: {row.split("GUNPUNCH FAILED", 1)[1].strip()}')
                return
            if verb == 'finish' and re.search(r'\([1-9]\d* lost\)', row):
                self.failed.append(row)
            if verb not in ('shot', 'foot') or f'GUNPUNCH done {verb} ' not in row:
                return
            gap = re.search(r'\bgap=(\d+)\b', row)
            if not gap or int(gap[1]) == 0:
                return
            note = f'{command}, attempt {attempt}: no distinct Present at +{gap[1]}'
            if attempt == 3:
                self.failed.append(note)
                return
            print(note + ', repeating this complete shot', flush=True)

    def _probe_once(self, command: str) -> str:
        drive.command(self.game, 'probe gunpunch ' + command, self.gate)
        verb = command.split()[0]
        ends = ('GUNPUNCH done', 'GUNPUNCH FAILED', 'GUNPUNCH all pictures written')
        row = self.wait((f'GUNPUNCH ready {verb}', *ends), 110)
        if row is not None and 'GUNPUNCH ready' in row:
            # The game's own input path: the autopilot's pad, its right trigger (the primary fire on foot and aboard).
            # On foot the left one: gunpunch_run.py's loadout has the Gallic cannon in that hand (the set after the shield's).
            drive.key(self.game, 'pad_lt' if verb == 'foot' else 'pad_rt', HOLD_MS if verb == 'burst' else 400, self.gate)
            row = self.wait(ends, 30)
        if row is None:
            raise RuntimeError(f'no answer to "{command}" (see PROBE gunpunch in the autopilot log)')
        return row

    def run(self, steps: list[tuple[str, str]]) -> None:
        if self.wait(('DEBUGSPAWN on (the test range',), 120) is None:   # the mission runs before the range's panel is up
            raise RuntimeError('the test range did not come up in 120 s')
        for kind, what in steps:
            self.ini(what) if kind == 'ini' else self.probe(what)


def model_places(directory: str | None, game: str) -> tuple[str, ...]:
    """`directory`'s files as drive.run placements, those the mounted Mods already has byte for byte left out."""
    out = []
    for at, _, names in os.walk(directory) if directory else ():
        for name in names:
            path = os.path.join(at, name)
            dest = os.path.relpath(path, directory).replace(os.sep, '/')
            installed = os.path.join(game, 'Mods', *dest.split('/'))
            if not os.path.isfile(installed) or not filecmp.cmp(path, installed, shallow=False):
                out.append(f'{path}={dest}')
    return tuple(sorted(out))


def captures(game: str) -> set[str]:
    return set(glob.glob(os.path.join(game, 'Captures', 'gunpunch_*')))


def main(argv: list[str]) -> int:
    if any(a in ('-h', '--help') for a in argv):
        print(__doc__)
        return 0
    isolate = '--thermal-isolate' in argv
    thermal = '--thermal' in argv or isolate
    o = options([a for a in argv if a not in ('--thermal','--thermal-isolate')])
    audible = o['audible']
    crew = os.path.join(drive.ROOT, 'build', 'Mods', 'Plugins', 'EDF6VehicleCrew.dll')
    pilot = os.path.join(drive.ROOT, 'build', 'tools', drive.NAME + '.dll')
    for path, how in ((crew, 'build.cmd'), (pilot, 'cmake --build build --target EDF6Autopilot')):
        if not os.path.isfile(path):
            print(f'{path} is missing: {how} first')
            return 1
    game = gamedir.find_or_dev()
    if drive.game_pids():
        print('the game is running: close it first (this run never touches a running game)')
        return 1
    steps = plan(o['only'], o['foot'], o['split'])
    out = os.path.join(drive.ROOT, 'build', 'gunpunch', time.strftime('%Y%m%d_%H%M%S'))
    problems: list[str] = []
    rows: list[str] = []
    rc = 1
    with gamelease.lease(game, 'gunpunch_run.py ' + ' '.join(argv)):
        had_captures = os.path.isdir(os.path.join(game, 'Captures'))
        before = captures(game)
        allforces_launch.mount(game, for_game=True)
        try:
            absent = [VEHICLES[n] for n in o['only'] if VEHICLES[n].startswith('EDF6TR_')
                      and not os.path.isfile(os.path.join(game, 'Mods', 'OBJECT', VEHICLES[n] + '.SGO'))]
            if absent:
                print('the test range is not installed (no ' + ', '.join(absent) + '): install All Forces with it first')
                return 1
            log = os.path.join(drive.plugins(game), 'EDF6VehicleCrew.log')
            start = launch.log_size(log)
            gate = drive.Gate()
            session = Session(game, gate, log, start)

            def during() -> None:
                try:
                    if thermal:
                        session.run(steps[:-1])
                        drive.key(game, '56', 180, gate)
                        time.sleep(.8)
                        passes = (('', 1, 1), ('layers_off_', 1, 0), ('fx_off_', 0, 0)) if isolate else (('', 1, 1),)
                        for prefix, gpu, layers in passes:
                            if prefix:
                                print('Thermal isolation', prefix, flush=True)
                                with gate.writing():
                                    with open(os.path.join(game,'Mods',INI),'rb') as f:
                                        raw = f.read()
                                    edits = (f'GpuFx={gpu}',f'GpuFxLayers={layers}')
                                    drive.replace_placed(game,INI,drive.ini_text_with(raw,edits))
                                if session.wait(('CONFIG reloaded',),15) is None:
                                    raise RuntimeError('thermal configuration did not reload')
                                # Full heat at t=0 reaches the 2.5% removal
                                # threshold at 18.45 s. Never reset it by hand.
                                time.sleep(21)
                            loop_start = len(launch.rows_since(log,start))
                            for label in ('optical', 'white', 'black', 'return'):
                                if label != 'optical':
                                    drive.key(game, '4E+pad_ls+pad_rs', 180, gate)
                                if label == 'white':
                                    time.sleep(.4)
                                    drive.key(game, 'pad_rt', 300, gate)
                                time.sleep(.25 if label == 'white' else 1.2)
                                os.makedirs(out, exist_ok=True)
                                drive.shot(os.path.join(out, f'thermal_{prefix}{label}.png'))
                            captured = launch.rows_since(log,start)[loop_start:]
                            presses = [row.split('requested=')[-1].strip() for row in captured if 'THERMAL input ' in row]
                            if presses != ['1','2','0']:
                                problems.append(f'thermal {prefix}input cycle {presses}')
                            for mode in (1, 2):
                                active = [row for row in captured if f'THERMAL active mode={mode} ' in row]
                                if not active:
                                    problems.append(f'thermal {prefix}mode {mode} was never composited')
                                elif prefix:
                                    match = re.search(r'ownBarrel=(\d+)', active[0])
                                    if not match or (int(match[1])>0) != (mode==2):
                                        problems.append(f'wrong cooled/fired barrel state {prefix}mode={mode}: {active[0]}')
                        session.probe('finish')
                    else:
                        session.run(steps)
                except drive.RunEnded:
                    problems.append('the run ended before its sets were through')
                except (OSError, RuntimeError) as e:
                    problems.append(str(e))

            rc = drive.run(game, 'range', 1, SECONDS, None, place=(f'{crew}=Plugins/EDF6VehicleCrew.dll', *model_places(o['models'], game)),
                           ini=(*BENCH_INI, *settings(False), *(('FirstPerson=1', 'FirstPersonStart=0','FirstPersonKey=0x56',
                                'VehicleThermal=1','VehicleThermalKey=0x4E','VehicleThermalButton=192') if thermal else ())), loadout=LOADOUT, during=during, gate=gate,
                           audible=audible, nudge=False)
            problems += session.failed
            rows = launch.launch_rows(log, start)
        finally:
            if drive.game_pids():
                print('!!! the game is still running: All Forces stays mounted (allforces_launch.recover)')
            else:
                allforces_launch.unmount(game)
                new = sorted(captures(game) - before)
                os.makedirs(out, exist_ok=True)
                for path in new:        # this run's own files only
                    for name in os.listdir(path):
                        shutil.move(os.path.join(path, name), os.path.join(out, name))
                    os.rmdir(path)
                if not had_captures and os.path.isdir(os.path.join(game, 'Captures')) and not os.listdir(os.path.join(game, 'Captures')):
                    os.rmdir(os.path.join(game, 'Captures'))
                with open(os.path.join(out, 'EDF6VehicleCrew.log'), 'w', encoding='utf-8', newline='\n') as f:
                    f.write('\n'.join(rows) + '\n')
    problems += [r for r in rows if r.startswith(launch_log.LOST)] + launch.crash(rows)
    if rc:
        problems.append(f'drive.py ended with {rc} (its own rows above: a leak of sound, a crash, something not put back)')
    if not os.path.isfile(os.path.join(out, analyze.LOG)):
        print('\n'.join(['no pictures were taken:', *problems, 'log: ' + os.path.join(out, 'EDF6VehicleCrew.log'), 'FAIL']))
        return 1
    print('\npictures and log:', out)
    return analyze.report(out, [VEHICLES[n] for n in o['only']], o['foot'], problems)


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
