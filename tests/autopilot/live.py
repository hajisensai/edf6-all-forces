"""One background launch. Save the JSON case to run it again. Ctrl+C finishes via drive.run's quit and restore.

  python tests/autopilot/live.py [tmp/live.json] [--loadout FILE] [--seconds 1800]
Uses the worktree's EDF6VehicleCrew and EDF6Autopilot builds. See docs/notes/live-tests.md.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import signal
import sys
import threading
import time
from pathlib import Path

import _paths_autopilot  # noqa: F401
import config_keys
import drive
import gamedir
import gamelease
import perfrun
import live_place
import support_config

EXAMPLE = {'mission': 'range', 'difficulty': 1, 'ini': {'PerfHud': 1}, 'steps': ['mem', 'expect MEM cmd commit']}
# The file is an overlay. Removing a key restores the value at launch, never the previous edit.
BASE = ('LivePerf=1', 'Debug=1')
KEYS = {k.name: k for k in config_keys.KEYS}
LOADOUT = 'Plugins/' + drive.LOADOUT


def parse(raw: bytes, game: str) -> dict:
    case = json.loads(raw.decode('utf-8-sig'))
    if not isinstance(case, dict) or case.keys() - {'mission', 'difficulty', 'ini', 'steps', 'reenter'}:
        raise ValueError('expected an object with mission, difficulty, ini, steps, reenter')
    mission = case.setdefault('mission', 'range')
    diff = case.setdefault('difficulty', 1)
    if not isinstance(mission, str) or not re.fullmatch('[A-Za-z0-9:]{1,31}', mission):
        raise ValueError('invalid mission')
    row, content = drive.mission_target(game, mission)
    if not 0 <= row <= 2147483647 or ((':' in mission or mission.lower() == 'range') and not content):
        raise ValueError(f'invalid row or missing mission pack: {mission}')
    if type(diff) is not int or not 0 <= diff <= 4 or type(case.setdefault('reenter', False)) is not bool:
        raise ValueError('difficulty must be 0..4 and reenter must be boolean')
    ini = case.setdefault('ini', {})
    if not isinstance(ini, dict):
        raise ValueError('ini must be an object')
    for name, value in ini.items():
        if name not in KEYS or name in perfrun.FIXED:
            raise ValueError(f'{name}: unknown or startup-only setting')
        if type(value) not in (int, float, str) or not str(value).strip() or not str(value).isprintable():
            raise ValueError(f'{name}: use a single-line value')
        if KEYS[name].type == config_keys.BOOL or name in ('NpcParallelThink', 'ObjectUpdateMT'):
            if str(value) not in ('0', '1'):
                raise ValueError(f'{name}: use 0 or 1')
        if name == 'FrameRateCap' and (type(value) is not int or value not in (-1, 0, 1) and not 61 <= value <= 1000):
            raise ValueError('FrameRateCap: use -1, 0, 1 or 61..1000')
    steps = case.setdefault('steps', [])
    if not isinstance(steps, list):
        raise ValueError('steps must be an array')
    for step in steps:
        if not isinstance(step, str) or not step.isprintable() or step.strip() != step:
            raise ValueError('use one line per step')
        op, _, arg = step.partition(' ')
        if step in ('mem', 'shot', 'fps') or (op in ('expect', 'crew') and arg):
            continue
        if op == 'probe' and arg and arg.isascii() and len(step) <= 400:
            continue
        if op == 'wait' and 0 <= float(arg) <= 120:
            continue
        if op == 'key' and re.fullmatch(r'[\w+]+ [0-9]{1,5}', arg):
            spec, ms = arg.split()
            if 0 < int(ms) <= 30000 and all(k.lower() in drive.KEYS or re.fullmatch('[0-9a-fA-F]{1,2}', k)
                                          for k in spec.split('+')):
                continue
        raise ValueError(f'invalid step: {step}')
    return case


def settings(case: dict) -> tuple[str, ...]:
    return BASE + tuple(f'{key}={value}' for key, value in case['ini'].items())


def value(payload: bytes, key: str) -> str:
    return support_config.get(payload.decode('utf-8-sig'), key) or config_keys.ini_value(KEYS[key])


def fresh(log: str, mark: tuple[int, int]) -> str:
    return (perfrun.run_log(log, mark) or b'').decode('utf-8', errors='replace')


class Live:
    def __init__(self, game: str, file: Path, loadout: Path | None, out: Path):
        self.game, self.file, self.loadout, self.out = game, file, loadout, out
        self.auto = str(Path(drive.plugins(game), drive.NAME + '.log'))
        self.crew = perfrun.plugin_log(game)
        self.launch_mark = perfrun.log_mark(self.crew)
        self.stop = threading.Event()
        self.gate = drive.Gate()
        self.entry = self.round = self.limit = 0
        self.ok = False
        self.original = drive.ini_with(game, ())
        self.current = self.read()
        self.case = parse(self.current[0], game)
        self.payload = drive.ini_text_with(self.original, settings(self.case))
        self.cold_off = value(self.payload, 'FrameRateCap') == '0'

    def read(self):
        # mtime also lets a save of the same case explicitly repeat the test.
        data = self.file.read_bytes()
        kit = self.loadout.read_bytes() if self.loadout else None
        if kit is not None and b'[loadout]' not in kit.lower():
            raise ValueError('loadout needs a [Loadout] section')
        return data, kit, self.file.stat().st_mtime_ns

    def pause(self, seconds: float) -> None:
        if self.stop.wait(seconds) or self.gate.state != drive.Gate.OPEN:
            raise drive.RunEnded('live session ended')

    def wait(self, log: str, mark: tuple[int, int], pattern: str, count: int = 1) -> str:
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            hits = [s for s in fresh(log, mark).splitlines() if re.search(pattern, s)]
            if len(hits) >= count:
                return hits[-1]
            self.pause(.2)
        raise TimeoutError(f'no fresh {pattern} in {Path(log).name}')

    def enter(self, case: dict, seen: int, mark: tuple[int, int]) -> None:
        why = perfrun.wait_next(self.game, self.entry, seen, 600, case['mission'], case['difficulty'], self.gate)
        if not why:
            why = perfrun.wait_ready(self.crew, mark, self.gate, 600)
        if why:
            raise RuntimeError(why)

    def apply(self, snapshot, case: dict, payload: bytes) -> None:
        # Configuration errors are rejected before this point. Lost acknowledgements are fatal:
        # a later case must never be run against settings whose state is unknown.
        changed = {k for k in self.case['ini'].keys() | case['ini'].keys()
                   if value(payload, k) != value(self.payload, k)}
        kit_changed = snapshot[1] != self.current[1]
        next_mission = (kit_changed or case['reenter'] or bool(perfrun.REENTRY & changed)
                        or any(case[k] != self.case[k] for k in ('mission', 'difficulty')))
        mark = perfrun.log_mark(self.crew)
        if Path(drive.plugins(self.game), 'EDF6VehicleCrew.ini').read_bytes() != self.payload:
            raise RuntimeError('game ini changed outside this test; left untouched')
        if payload != self.payload:
            with self.gate.writing():
                drive.replace_placed(self.game, perfrun.INI_DEST, payload)
            why = perfrun.wait_reload(self.crew, mark, perfrun.RELOAD_TIMEOUT, self.gate)
            if why:
                raise RuntimeError(why)
        if 'FrameRateCap' in changed:
            self.wait(self.crew, mark, rf'FRAMERATE display \d+ Hz, cap {value(payload, "FrameRateCap")}:')
        if kit_changed:
            with self.gate.writing():
                drive.replace_placed(self.game, LOADOUT, snapshot[1])
        if next_mission:
            print('Re-entering', case['mission'], '(same process)', flush=True)
            seen = len(drive.rows(self.game))
            drive.command(self.game, drive.next_command(case['mission'], case['difficulty']), self.gate)
            self.entry += 1
            self.enter(case, seen, mark)
        if 'HavokMultithread' in changed:
            enabled = value(payload, 'HavokMultithread')
            why = perfrun.wait_havok(self.crew, mark, enabled, self.gate)
            if why:
                raise RuntimeError(why)
        if 'ObjectUpdateMT' in changed:
            self.wait(self.crew, mark, 'OBJMT active=' + value(payload, 'ObjectUpdateMT'))
        self.current, self.case, self.payload = snapshot, case, payload

    def run_case(self) -> None:
        self.round += 1
        self.ok = False
        print(f'[{self.round}] {self.case}', flush=True)
        auto, crew = perfrun.log_mark(self.auto), perfrun.log_mark(self.crew)
        for i, step in enumerate(self.case['steps']):
            self.pause(0)
            op, _, arg = step.partition(' ')
            if op in ('probe', 'mem'):
                sent = perfrun.log_mark(self.auto)
                drive.command(self.game, step, self.gate)
                self.wait(self.auto, sent, r'\] CMD ' + re.escape(step) + '$')
            elif op == 'key':
                spec, ms = arg.split()
                drive.key(self.game, spec, int(ms), self.gate)
            elif op == 'wait':
                self.pause(float(arg))
            elif op == 'shot':
                drive.shot(str(self.out / f'{self.round}-{i}.png'))
            elif op == 'fps':
                # First five-second period may include a previous case or loading.
                clean = r'FRAMERATE [\d.]+ s: ticks .*; 0\.0% of the frames loading '
                print(self.wait(self.crew, perfrun.log_mark(self.crew), clean, 2), flush=True)
            else:
                log, mark = (self.crew, crew) if op == 'crew' else (self.auto, auto)
                print(self.wait(log, mark, re.escape(arg)), flush=True)
        self.ok = True
        print(f'[{self.round}] OK', flush=True)

    def watch(self) -> None:
        try:
            self.enter(self.case, 0, self.launch_mark)
            while True:
                try:
                    self.run_case()
                except TimeoutError as e:
                    print(f'[{self.round}] FAILED: {e}; edit to retry', flush=True)
                if self.limit and self.round >= self.limit:
                    return
                last_error = ''
                while True:
                    self.pause(.3)
                    try:
                        snapshot = self.read()
                        if snapshot == self.current:
                            continue
                        self.pause(.25)
                        if snapshot != self.read():
                            continue
                        case = parse(snapshot[0], self.game)
                        payload = drive.ini_text_with(self.original, settings(case))
                        if self.cold_off and value(payload, 'FrameRateCap') != '0':
                            raise ValueError('FrameRateCap started at 0: start with a nonzero cap to switch it live')
                    except (OSError, ValueError) as e:
                        if last_error != str(e):
                            print(f'Edit ignored: {e}', flush=True)
                            last_error = str(e)
                        continue
                    self.ok = False
                    self.apply(snapshot, case, payload)
                    break
        except drive.RunEnded:
            pass
        except Exception as e:
            self.ok = False
            print(f'Live test stopped: {e}', flush=True)


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('file', nargs='?', type=Path, default=Path('tmp/live.json'))
    p.add_argument('--loadout', type=Path)
    p.add_argument('--seconds', type=int, default=1800)
    p.add_argument('--rounds', type=int, default=0, help='exit after N rounds (default: keep watching)')
    p.add_argument('--audible', action='store_true', help='play the sound (default: silent); ask the user first')
    args = p.parse_args()
    if args.rounds < 0:
        p.error('--rounds cannot be negative')
    if args.seconds < 1:
        p.error('--seconds must be positive')
    if os.environ.get(live_place.HERE) and not args.rounds and not sys.stdin.isatty():
        args.rounds = 1    # on a test laptop nobody saves the case again
    if not args.file.exists():
        args.file.parent.mkdir(parents=True, exist_ok=True)
        with args.file.open('x', encoding='utf-8') as f:
            json.dump(EXAMPLE, f, indent=2)
    game = gamedir.find_or_dev()
    dll = Path(drive.ROOT, 'build/Mods/Plugins/EDF6VehicleCrew.dll')
    if not dll.is_file() or not Path(drive.ROOT, 'build/tools/EDF6Autopilot.dll').is_file():
        p.error('build EDF6VehicleCrew and EDF6Autopilot first')
    with gamelease.lease(game, 'live.py ' + str(args.file)), drive.test_mount(game):
        out = Path('tmp', 'live-' + time.strftime('%Y%m%d-%H%M%S'))
        out.mkdir(parents=True)
        live = Live(game, args.file, args.loadout, out)
        live.limit = args.rounds
        print('Watching', args.file.resolve(), 'Ctrl+C to finish. Output:', out.resolve(), flush=True)
        previous = signal.signal(signal.SIGINT, lambda *_: live.stop.set())
        try:
            rc = drive.run(game, live.case['mission'], live.case['difficulty'], args.seconds, str(out / 'autopilot.log'),
                           extra=('running',), nudge=False, gate=live.gate, during=live.watch, ini=settings(live.case),
                           place=(f'{dll}=Plugins/{dll.name}',), loadout=str(args.loadout) if args.loadout else None, audible=args.audible)
            return rc or int(not live.ok or live.round < live.limit)
        finally:
            signal.signal(signal.SIGINT, previous)


if __name__ == '__main__':
    raise SystemExit(live_place.run(main, __file__))
