"""tools/busy_gate.py in tools/perfrun.py's own legs, on a made-up clock and made-up loads: pauses, flutter, a machine busy to the end,
the two memory marks, A and B with the same seconds next to each other. Nothing is started, nothing sleeps."""
from __future__ import annotations

import contextlib
import csv
import io
import json
import os
import subprocess
import sys
import tempfile
import time as real_time
from unittest.mock import Mock, patch

import busy_gate as bg
import drive
import perf_report
import perf_standard as ps
import perfrun

failures: list[str] = []


def check(ok: object, what: str) -> None:
    print('ok  ' if ok else 'FAIL', what)
    if not ok:
        failures.append(what)


# Model the same fractions on a small CI runner and a workstation.
CALM = bg.Load(0.5 * bg.CORES, 9000.0, 20.0)
CPU = bg.Load(15.0 / 16 * bg.CORES, 9000.0, 20.0)


class World:
    """The clock everything runs on; each whole second of it the machine's load goes to `busy`."""

    def __init__(self, series, limit: float = 600.0, gpu: bool = True) -> None:
        self.t, self.series, self.quits = 0.0, series, 0
        self.busy = bg.Busy(limit, gpu=gpu, clock=lambda: self.t, sleep=self.sleep)
        self.commands: list[float] = []   # when a mission was asked for
        self.gate = drive.Gate()
        self.gate.started = Mock(pid=1)

    def sleep(self, seconds: float) -> None:
        end = self.t + seconds
        while int(self.t) < int(end):
            self.t = float(int(self.t) + 1)
            self.busy.feed(self.series(self.t))
        self.t = end

    # perfrun's `time`
    def time(self) -> float:
        return 1_790_000_000.0 + self.t

    def monotonic(self) -> float:
        return self.t

    localtime, strftime = staticmethod(real_time.localtime), staticmethod(real_time.strftime)

    def popen(self, args, **_):   # noqa: ANN001 - rip_sampler and typeperf
        world = self

        class Process:
            returncode = 0
            left = float(args[2]) if args[0] == perfrun.SAMPLER else 0.0
            ran = 0.0

            def communicate(self, timeout=None):  # noqa: ANN001
                step = min(timeout or self.left, self.left)
                world.sleep(step)
                self.left, self.ran = self.left - step, self.ran + step
                if self.left > 1e-9 and not os.path.exists(args[5]):
                    raise subprocess.TimeoutExpired('rip_sampler', timeout)
                with open(args[4], 'w', encoding='utf-8') as f:
                    f.write(f'C total {self.ran * 1000:.0f}\n')
                end = int(world.time() * 1_000_000)
                if self.left > 1e-9:
                    self.returncode = 6
                note = 'incomplete: stop requested\n' if self.returncode else ''
                return '', f'ran {self.ran * 1000:.0f} ms\nsamples 0\nwindow_us {end-round(self.ran*1e6)} {end}\n' + note

            def wait(self, timeout=None):  # noqa: ANN001
                return 0

            def kill(self) -> None:
                pass
        return Process()

    def dead(self) -> None:
        self.quits += 1
        self.gate.end(drive.Gate.QUITTING)

    @contextlib.contextmanager
    def around(self):  # noqa: ANN201
        def watch(busy, *_):  # noqa: ANN001
            busy.quit = self.dead
        entered = lambda *_, **k: self.sleep(20)   # noqa: E731 - a mission's loading
        with (patch.object(perfrun, 'time', self), patch.object(perfrun.subprocess, 'Popen', self.popen),
              patch.object(perfrun, 'watch_busy', watch), patch.object(perfrun, 'wait_reload', lambda *a: self.sleep(0.5)),
              patch.object(perfrun, 'wait_next', entered), patch.object(perfrun, 'needs_population', lambda *a: False),
              patch.object(perfrun, 'machine_times', lambda: None), patch.object(perfrun, 'run_log', lambda *a: b''),
              patch.object(drive, 'game_pids', lambda: [1]), patch.object(drive, 'replace_placed', lambda *a: None),
              patch.object(drive, 'ini_text_with', lambda *a: b''), patch.object(drive, 'rows', lambda *a: []),
              patch.object(drive, 'command', lambda game, text, gate=None: self.commands.append(self.t)),
              contextlib.redirect_stdout(io.StringIO())):
            yield


def flip(world: World, rounds: int = 4, setting: str = 'A=1') -> list[dict]:
    """perfrun --flip bench:2000 through run_legs; each leg's marks."""
    legs = perfrun.flip_legs([perfrun.leg_option('bench:2000')], [setting], rounds)
    n = len(legs)
    marks: list[dict] = [{} for _ in legs]
    with tempfile.TemporaryDirectory() as d, world.around():
        dirs = [os.path.join(d, leg['name']) for leg in legs]
        perfrun.run_legs(d, legs, [None] * n, [30.0] + [2.0] * (n - 1), [1] * n, dirs, marks, [[]] * n,
                         {'gate': world.gate, 'written': False, 'ini': b'', 'busy': world.busy, 'settle': 2.0, 'launch_mark': (0, 0)},
                         {'cpu': 10, 'stacks': 0, 'interval': 2, 'flip': [setting], 'stops': [ps.parse_stop('pre>=1', True)],
                          'leg_timeout': 900.0, 'next_reboot': False})
        perfrun.busy_ended(world.busy, marks)
    return marks


def seconds(marks: list[dict]) -> list[list[float] | None]:
    zero = 1_790_000_000.0
    return [[x - zero for x in m['windows']['cpu']] if 'windows' in m else None for m in marks]


def burst(begin: float, end: float, load: bg.Load = CPU):  # noqa: ANN201
    return lambda t: load if begin <= t < end else CALM


def balanced(got: list, begin: float, end: float) -> bool:
    """Every leg ten seconds, a pair's two legs next to each other, none in the load (its first 3 s are not known for one yet)."""
    whole = all(w and abs(w[1] - w[0] - 10) < 0.01 for w in got)
    return whole and all(got[k + 1][0] - got[k][1] < 5 for k in range(0, len(got), 2)) and \
        all(w[1] <= begin + 3.5 or w[0] >= end for w in got)


def latch() -> None:
    a = bg.Latch(12, 10, 3, 4)
    states = [a.feed(t, v) for t, v in enumerate([13, 13, 11, 13, 13, 13, 13])]
    check(states == [False] * 6 + [True] and a.began == 3, 'a pause begins after 3 s past the mark on end, counted from the first of them')
    states = [a.feed(t, v) for t, v in enumerate([9, 9, 9, 11, 9, 9, 9, 9, 9], 10)]
    check(states == [True] * 8 + [False], 'it ends after 4 s under the lower mark on end')
    m = bg.latches(False)['memory']
    check([m.feed(t, v) for t, v in enumerate([2600, 2000, 2000, 2000, 3000, 3600])] == [False, False, False, True, True, True],
          'memory: low is bad, between the marks the pause stays')
    check(a.feed(99, None) is False, 'a value not read changes nothing')


def flutter() -> None:
    edge = 0.85 * bg.CORES
    delta = bg.CORES / 32
    w = World(lambda t: bg.Load(edge + (delta if int(t) % 3 else -delta), 9000.0, 0.0))
    got = flip(w)
    check(w.busy.pauses == 0 and w.busy.waited == 0 and all('windows' in m for m in got), 'a load to and fro over the mark: never paused')
    low = 0.75 * bg.CORES
    w = World(lambda t: CALM if t < 70 or t > 130 else CPU if t < 80 else
              bg.Load(low + (delta if int(t) % 3 else -delta), 9000.0, 0.0))
    got = flip(w)
    check(w.busy.pauses == 1 and balanced(seconds(got), 70, 130), 'to and fro over the lower mark: one pause, not one a swing')


def pairs() -> None:
    w = World(lambda t: CALM)
    got = seconds(flip(w))
    check(balanced(got, 1e9, 1e9) and w.busy.waited == 0, 'a calm machine: eight legs, no waiting')
    calm_end = got[-1][1]
    # A1 50..60, B1 62.5..72.5, B2 75..85, A2 87.5..97.5
    for begin, what in ((52, 'the first leg of all (entered by the launch)'), (65, 'the second of the first pair'),
                        (77, 'the first of a pair'), (92, 'the second of a pair'), (30, "the first leg's warm-up"), (5, 'the loading')):
        w = World(burst(begin, begin + 40))
        marks = flip(w)
        got = seconds(marks)
        order = sorted(range(8), key=lambda k: got[k][0] if got[k] else 0)
        check(balanced(got, begin, begin + 40) and w.busy.pauses == 1 and order == list(range(8)) and not w.commands,
              f'busy in {what}: each leg 10 s, pairs adjacent, no leg in the load, the mission not entered again')
    check(got[-1][1] - calm_end < 60, 'a load gone before the battle costs no more than itself')
    w = World(burst(92, 132))
    first = seconds(flip(w))[:2]
    check(first == [[50.0, 60.0], [62.5, 72.5]], 'the pairs before the pause are kept')
    w = World(burst(85, 125))
    marks = flip(w, setting='PreloadMode=0')
    got = seconds(marks)
    check(all(g and abs(g[1] - g[0] - 10) < 0.01 for g in got) and len(w.commands) == 8 and w.busy.pauses == 1
          and not any(88 <= t < 125 for t in w.commands),
          'a switch that re-enters: only the leg cut into again, by a `next` of its own, none during the pause')


def limits() -> None:
    w = World(burst(77, 1e9))
    marks = flip(w)
    got = seconds(marks)
    check(got[:2] != [None, None] and got[2:] == [None] * 6 and all('--busy-wait' in m.get('ended', '') and 'error' not in m for m in marks[2:]),
          'busy to the end: the pair before it is kept, the rest say why they are not there')
    check(abs(w.busy.waited + w.busy.voided - 600) < 1 and w.t < 77 + 610, 'never past --busy-wait')
    with tempfile.TemporaryDirectory() as d, contextlib.redirect_stdout(io.StringIO()):
        for i, m in enumerate(marks):
            os.makedirs(os.path.join(d, str(i)))
            with open(os.path.join(d, str(i), 'run.json'), 'w', encoding='utf-8') as f:
                json.dump({'scenario': 'bench:2000', 'variant': 'AB'[i % 2], 'leg': i, 'busy': w.busy.summary(), **m}, f)
        kept: list = []
        with patch.object(ps, 'keep', lambda *a: kept.append(a)):
            text = perfrun.conclude(d, {'legs': marks, 'stops': [ps.parse_stop('pre>=1', True)], 'again': None}, [('bench:2000', {})],
                                    {'ruler': '1'}, 0)
    check('VERDICT: UNCLEAR' in text and '--busy-wait' in text and not kept, 'too little sampled: UNCLEAR, why, and not kept as a result')
    w = World(lambda t: CPU if int(t) % 16 < 8 else CALM, limit=200)
    flip(w)
    check(w.busy.over and w.busy.voided > 0 and w.t < 600, 'a load that comes and goes: the samples thrown away count, it ends too')
    w = World(burst(77, 1e9), limit=0)
    flip(w)
    check(w.busy.over and w.t < 90, '--busy-wait 0: the first pause is the end')


def memory() -> None:
    low = bg.Load(CALM.others, 2000.0, 20.0)
    w = World(burst(77, 100, low))
    got = seconds(flip(w))
    check(balanced(got, 77, 100) and w.quits == 0 and w.busy.log[0]['cause'] == 'memory', 'commit low: paused, gone on with, the game left alone')
    w = World(lambda t: CALM if t < 95 else low if t < 110 else bg.Load(CALM.others, 900.0, 20.0))
    marks = flip(w)
    got = seconds(marks)
    check(w.quits == 1 and (w.busy.over or '').startswith('memory') and w.t < 116 and all(got[:2]) and not any(got[2:])
          and marks[4]['ended'] == w.busy.over, 'commit nearly gone: the game quit once, within seconds, the pair before it kept, the reason said')
    w = World(lambda t: bg.Load(CALM.others, 900.0 if 90 <= t < 91 else 9000.0, 20.0))
    flip(w)
    check(w.quits == 0 and w.busy.pauses == 0, 'one low reading is not it')


def one_build() -> None:
    w = World(burst(40, 70))
    marks: dict = {}
    with tempfile.TemporaryDirectory() as d, w.around():
        perfrun.sample(d, 30.0, 20, 0, 2, marks, started=w.gate.started, busy=w.busy)
        files = sorted(os.listdir(d))
        with open(os.path.join(d, 'cpu.txt'), encoding='utf-8') as f:
            total = int(f.read().split()[-1])
    zero = 1_790_000_000.0
    spans = [[a - zero, b - zero] for a, b in marks['windows']['spans']]
    check(sum(b - a for a, b in spans) >= 20 and spans[0][0] == 30 and spans[0][1] <= 40.3 and spans[1][0] >= 70 and len(spans) == 2,
          f'one build: the seconds before the pause stay, the clock stands, it goes on after it ({spans})')
    a, b = marks['windows']['sampled']
    check(abs((b - a) * 1000 - total) < 300 and files == ['cpu.txt'], 'the files are those of the longest stretch, `sampled` what they cover')
    check(marks['windows']['cpu'] == marks['windows']['spans'][0] and marks['windows']['cpu'][1] < b - 2,
          '`cpu` ends where the load began, before it was known for one')
    w = World(burst(47, 70))  # pause confirmed at 50, exactly as communicate returns normally
    marks = {}
    with tempfile.TemporaryDirectory() as d, w.around():
        perfrun.sample(d, 30.0, 20, 0, 2, marks, started=w.gate.started, busy=w.busy)
    spans = [[a - zero, b - zero] for a, b in marks['windows'].get('spans', [])]
    check(len(spans) == 2 and spans[0] == [30, 47] and spans[1][0] >= 70 and spans[1][1]-spans[1][0] == 3,
          f'pause during final communicate: exclude the whole busy tail and complete the missing seconds ({spans})')
    w = World(burst(40, 70))
    marks = {}
    with tempfile.TemporaryDirectory() as d, w.around():
        os.makedirs(os.path.join(d, 'span-1'))
        for name in ('kept.txt', 'stop'):
            with open(os.path.join(d, 'span-1', name), 'w', encoding='utf-8') as f:
                f.write(name)
        perfrun.sample(d, 30.0, 22, 0, 2, marks, started=w.gate.started, busy=w.busy)
        left = sorted(os.listdir(d)), sorted(os.listdir(os.path.join(d, 'span-1')))
    a, b = (x - zero for x in marks['windows']['cpu'])
    check(a >= 70 and b - a >= 11.9 and 'sampled' not in marks['windows'],
          f'the longest is by its clean seconds: 12 of them, not 10 and 3 more under the load ({a}, {b})')
    check(left == (['cpu.txt', 'span-1'], ['kept.txt', 'stop']), f'a span-1 of an earlier run is neither used nor removed ({left})')
    w = World(burst(5, 1e9), limit=60)
    marks = {}
    with tempfile.TemporaryDirectory() as d, w.around():
        perfrun.sample(d, 30.0, 20, 0, 2, marks, started=w.gate.started, busy=w.busy)
    check('windows' not in marks and '--busy-wait' in marks['ended'] and 'error' not in marks and w.t < 95, 'nothing sampled by the limit: said, no error')


def rows_cut() -> None:
    begin = real_time.mktime((2026, 12, 31, 23, 59, 57, 0, 0, -1))
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, 'gpu.csv'), 'w', encoding='utf-8') as f:
            f.write('"(PDH-CSV 4.0)","a, b"\n' + ''.join(
                f'"{real_time.strftime("%m/%d/%Y %H:%M:%S", real_time.localtime(begin + k))}.250","{k}"\n' for k in range(6)) + '"01/01/20')
        with open(os.path.join(d, 'presentmon.csv'), 'w', encoding='utf-8') as f:
            f.write('Application,TimeInSeconds\n' + ''.join(f'EDF6.exe,{k}.25\n' for k in range(6)))
        perf_report.cut_rows(d, begin, begin + 4)
        got = []
        for name in ('gpu.csv', 'presentmon.csv'):
            with open(os.path.join(d, name), newline='', encoding='utf-8') as f:
                got.append([r[1] for r in csv.reader(f)])
    check(got == [['a, b', '0', '1', '2', '3'], ['TimeInSeconds', '0.25', '1.25', '2.25', '3.25']],
          f'the card\'s and the presents\' rows end with the clean seconds, over midnight ({got})')
    run = {'windows': {'cpu': [0, 10], 'sampled': [0, 13]}}
    check(perf_report.sampled_s(run) == 13 and perf_report.sampled_s({'windows': {'cpu': [0, 10]}}) == 10, 'cpu.txt: over what it was taken')


def gpu() -> None:
    rows = [('pid_7_luid_0x0_0x1_phys_0_eng_0_engtype_3D', 60.0), ('pid_8_luid_0x0_0x1_phys_0_eng_0_engtype_3D', 30.0),
            ('pid_9_luid_0x0_0x1_phys_0_eng_0_engtype_3D', 25.0), ('pid_9_luid_0x0_0x1_phys_0_eng_5_engtype_VideoEncode', 99.0),
            ('pid_8_luid_0x0_0x1_phys_0_eng_1_engtype_Compute_0', 40.0)]
    check(bg.others_share(rows, 7) == 55.0, 'gpu: the busiest 3D / compute engine, without the game and the video encoder')
    card = bg.Load(CALM.others, 9000.0, 95.0)
    w = World(burst(77, 110, card))
    check(balanced(seconds(flip(w)), 77, 110) and w.busy.log[0]['cause'] == 'gpu', 'the card taken by others: paused')
    w = World(burst(77, 110, card), gpu=False)
    flip(w)
    check(w.busy.pauses == 0, 'stop lines about the game thread only: the card does not matter')
    line = [ps.parse_stop(s, True) for s in ('pre>=1', 'render>=0')]
    check(not perfrun.busy_for({'stops': line[:1]}).gpu and perfrun.busy_for({'stops': line}).gpu and perfrun.busy_for({}).gpu
          and perfrun.busy_for({'busy_wait': 5.0}).limit == 5, 'which runs watch the card; --busy-wait')


def cores() -> None:
    before = {0: (0, 0), 7: (6, 100), 8: (8, 100), 9: (4, 100), 10: (8, 100)}
    now = {0: (0, 9 * 10**7), 7: (6, 100 + 3 * 10**7), 8: (8, 100 + 2 * 10**7), 9: (4, 100 + 5 * 10**7), 11: (8, 10**7), 10: (8, 100)}
    check(bg.others_cores(before, now, 1.0, 7) == 2.0, 'cores: not the idle time, not the game, not what gives way to it')


latch()
flutter()
pairs()
limits()
memory()
one_build()
rows_cut()
gpu()
cores()
print(f'{len(failures)} failed' if failures else 'all passed')
sys.exit(1 if failures else 0)
