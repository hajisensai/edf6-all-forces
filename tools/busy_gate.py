"""Sampling pauses by itself while the machine is too busy and goes on when that is over, in the same launch of the game.

tools/perfrun.py, combined_bench.py and combat_bench.py sample through it. Nothing waits before the launch: the game goes straight in. While it
is sampled, a thread looks once a second at what the ruler (tools/perf_standard.py) cannot make up for:
  cpu     other processes hold so many cores that the game no longer finds its own free
  memory  the system can hand out little more memory (commit); lower still and it could take the game down: the game is quit in the
          ordinary way, what was sampled is kept
  gpu     other processes keep the card's 3D / compute engines busy: the renderer waits (and may spin) for them
Each has a mark to pause at and a lower one to go on at, both to hold for seconds, so a load around one mark does not flutter.

The waiting (and the samples a pause made worthless) has one budget a launch, --busy-wait: spent, the run concludes from what it has.
The game itself runs on while paused; nothing in it is slowed (docs/agent/agent-rules-detail.md says why). No other process is ever touched.
"""
from __future__ import annotations

import ctypes
import dataclasses
import os
import struct
import threading
import time
from ctypes import wintypes as wt
from typing import Callable

BUSY_WAIT = 600.0
CORES = os.cpu_count() or 1
MB = 1 << 20


@dataclasses.dataclass
class Load:
    others: float | None = None      # cores other processes use
    commit_mb: float | None = None   # what the system can still commit
    gpu: float | None = None         # the busiest 3D / compute engine's share taken by other processes, %


class Latch:
    """On once `value` is past `enter` for `hold_in` s, off once it is back past `leave` for `hold_out` s. An unread value (None) changes
    nothing."""

    def __init__(self, enter: float, leave: float, hold_in: float, hold_out: float) -> None:
        self.enter, self.leave, self.hold_in, self.hold_out = enter, leave, hold_in, hold_out
        self.sign = 1 if enter >= leave else -1   # -1: low is bad
        self.on = False
        self.began: float | None = None     # when the value went past `enter`, the time a pause counts from
        self._turn: float | None = None

    def feed(self, t: float, value: float | None) -> bool:
        if value is None:
            return self.on
        turning = (value - self.leave) * self.sign < 0 if self.on else (value - self.enter) * self.sign >= 0
        if not turning:
            self._turn = None
        else:
            if self._turn is None:
                self._turn = t
            if t - self._turn >= (self.hold_out if self.on else self.hold_in):
                if not self.on:
                    self.began = self._turn
                self.on = not self.on
                self._turn = None
        return self.on


def latches(gpu: bool) -> dict[str, Latch]:
    """The marks. cpu: this user's machine is never idle, 8 to 12 of 16 cores by other programs is an ordinary hour and what the ruler
    is for; a pause is for the hours the game's own two threads must queue for a core. memory: a low of 1300 MB was seen on 2026-12-31."""
    out = {'cpu': Latch(0.85 * CORES, 0.75 * CORES, 3, 4), 'memory': Latch(2500, 3500, 2, 5)}
    if gpu:
        out['gpu'] = Latch(70, 50, 4, 4)
    return out


CRITICAL_MB, CRITICAL_HOLD = 1000, 2   # commit left: under it for this long the game is quit


class Busy:
    """The pauses of one launch. `probe` reads the machine's Load; tests feed() a made-up one with their own clock."""

    def __init__(self, limit: float = BUSY_WAIT, *, gpu: bool = True, probe: Callable[[], Load] | None = None,
                 clock: Callable[[], float] = time.monotonic, sleep: Callable[[float], None] = time.sleep) -> None:
        self.limit, self.clock, self.sleep = limit, clock, sleep
        self.probe = probe
        self.gpu = gpu
        self.latches = latches(gpu)
        self.critical = Latch(CRITICAL_MB, CRITICAL_MB * 1.5, CRITICAL_HOLD, 1e9)
        self.cause: str | None = None    # what it is paused for now
        self.since = 0.0                 # when that began (clock), before it was held long enough to count
        self.pauses = 0
        self.over: str | None = None     # no more sampling: why
        self.waited = self.voided = 0.0
        self.log: list[dict] = []
        self.quit: Callable[[], None] | None = None
        self._lock = threading.Lock()
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None

    def feed(self, load: Load) -> None:
        t = self.clock()
        values = {'cpu': load.others, 'memory': load.commit_mb, 'gpu': load.gpu}
        with self._lock:
            on = [k for k, latch in self.latches.items() if latch.feed(t, values[k])]
            if on and not self.cause:
                self.cause = on[0]
                self.since = min(self.latches[k].began for k in on)
                self.pauses += 1
                self.log.append({'cause': ' '.join(on), 'at': round(time.time() - (t - self.since), 1), 'load': dataclasses.asdict(load)})
                print(f'sampling paused: {self.text(load)}', flush=True)
            elif not on and self.cause:
                self.cause = None
                self.log[-1]['seconds'] = round(t - self.since, 1)
                print(f'sampling goes on after {t - self.since:.0f} s', flush=True)
            dying = self.critical.feed(t, load.commit_mb) and not (self.over or '').startswith('memory')
            if dying:
                self.over = f'memory: {load.commit_mb:.0f} MB of commit left on the machine, the game quit before it could be taken down'
                print(self.over, flush=True)
        if dying and self.quit:
            self.quit()

    @staticmethod
    def text(load: Load) -> str:
        parts = []
        if load.others is not None:
            parts.append(f'others on {load.others:.1f} of {CORES} cores')
        if load.commit_mb is not None:
            parts.append(f'{load.commit_mb:.0f} MB of commit left')
        if load.gpu is not None:
            parts.append(f'others on {load.gpu:.0f}% of the GPU')
        return ', '.join(parts)

    def _spent(self) -> None:
        if not self.over and self.waited + self.voided >= self.limit:
            self.over = (f'busy: {self.waited:.0f} s paused and {self.voided:.0f} s of samples thrown away, the {self.limit:.0f} s of '
                         '--busy-wait are used up')
            print(self.over, flush=True)

    def wait(self) -> bool:
        """Until the machine is free enough (True), at once when it is; False: no more sampling (over)."""
        while self.cause and not self.over:
            if self._stop.is_set():   # the game is gone
                return False
            t = self.clock()
            self.sleep(0.5)
            self.waited += self.clock() - t
            self._spent()
        return not self.over

    def void(self, seconds: float) -> None:
        """Samples a pause cut into, to be taken again: they count as waiting, so a load that comes and goes ends too."""
        self.voided += max(0.0, seconds)
        self._spent()

    def summary(self) -> dict:
        return {'limit': self.limit, 'waited': round(self.waited, 1), 'voided': round(self.voided, 1), 'pauses': self.log, 'over': self.over}

    def start(self, pid: Callable[[], int | None], quit_game: Callable[[], None]) -> None:
        """The watching thread; `quit_game` once, on it, when the commit is nearly gone."""
        self.quit = quit_game
        probe = self.probe or probe_of(pid, self.gpu)

        def watch() -> None:
            while not self._stop.wait(1.0):
                try:
                    self.feed(probe())
                except Exception as e:   # noqa: BLE001 - a sample lost, not the run
                    self.log.append({'error': f'{type(e).__name__}: {e}'}) if len(self.log) < 50 else None
        self._thread = threading.Thread(target=watch, daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread and self._thread is not threading.current_thread():
            self._thread.join(5)


# --- Reading the machine ---

class _Memory(ctypes.Structure):
    _fields_ = [('length', wt.DWORD), ('load', wt.DWORD), *((n, ctypes.c_ulonglong) for n in (
        'phys', 'phys_free', 'commit', 'commit_free', 'virt', 'virt_free', 'ext'))]


def commit_free_mb() -> float | None:
    if os.name != 'nt':
        return None
    m = _Memory(length=ctypes.sizeof(_Memory))
    return m.commit_free / MB if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)) else None


def machine_times() -> tuple[int, int] | None:
    """The machine's (busy, all) CPU time so far in 100 ns units, every core (GetSystemTimes: kernel includes idle);
    None off Windows."""
    if os.name != 'nt':
        return None
    idle, kernel, user = (ctypes.c_ulonglong(), ctypes.c_ulonglong(), ctypes.c_ulonglong())
    if not ctypes.windll.kernel32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
        return None
    return kernel.value + user.value - idle.value, kernel.value + user.value


class Processes:
    """Every process's CPU time from one NtQuerySystemInformation call (20 ms with a thousand of them)."""
    IDLE_PRIORITY = 4

    def __init__(self) -> None:
        self.ntdll = ctypes.WinDLL('ntdll')
        self.size = 1 << 20

    def times(self) -> dict[int, tuple[int, int]]:
        """pid -> (base priority, CPU time in 100 ns units)."""
        need = wt.ULONG(self.size)
        while True:
            raw = ctypes.create_string_buffer(self.size)
            status = self.ntdll.NtQuerySystemInformation(5, raw, self.size, ctypes.byref(need)) & 0xffffffff
            if status != 0xC0000004:   # STATUS_INFO_LENGTH_MISMATCH
                break
            self.size = need.value + (1 << 17)
        if status:
            return {}
        out, at = {}, 0
        while True:   # SYSTEM_PROCESS_INFORMATION, x64
            step, = struct.unpack_from('<I', raw, at)
            user, kernel = struct.unpack_from('<qq', raw, at + 40)
            priority, = struct.unpack_from('<i', raw, at + 72)
            pid, = struct.unpack_from('<Q', raw, at + 80)
            out[pid] = priority, user + kernel
            if not step:
                return out
            at += step


def others_cores(before: dict[int, tuple[int, int]], now: dict[int, tuple[int, int]], seconds: float, game: int | None) -> float:
    """The cores held by processes other than `game` that do not give way to it: idle-priority ones (tools/gentle.py's builds) do, the
    ruler has what they still cost. Pid 0 is the idle time itself."""
    return sum(max(0, t - before[pid][1]) for pid, (priority, t) in now.items()
               if pid and pid != game and pid in before and priority > Processes.IDLE_PRIORITY) / 1e7 / seconds


class Gpu:
    r"""The performance counter \GPU Engine(*)\Utilization Percentage, read in this process (no typeperf a second)."""
    PATH = r'\GPU Engine(*)\Utilization Percentage'

    class _Item(ctypes.Structure):
        _fields_ = [('name', wt.LPWSTR), ('status', wt.DWORD), ('value', ctypes.c_double)]

    def __init__(self) -> None:
        self.pdh = ctypes.WinDLL('pdh')
        self.pdh.PdhAddEnglishCounterW.argtypes = [wt.HANDLE, wt.LPCWSTR, ctypes.c_size_t, ctypes.POINTER(wt.HANDLE)]
        self.pdh.PdhCollectQueryData.argtypes = [wt.HANDLE]
        self.pdh.PdhGetFormattedCounterArrayW.argtypes = [wt.HANDLE, wt.DWORD, ctypes.POINTER(wt.DWORD), ctypes.POINTER(wt.DWORD),
                                                          ctypes.c_void_p]
        self.query, self.counter = wt.HANDLE(), wt.HANDLE()
        if self.pdh.PdhOpenQueryW(None, 0, ctypes.byref(self.query)) or \
                self.pdh.PdhAddEnglishCounterW(self.query, self.PATH, 0, ctypes.byref(self.counter)):
            raise OSError('no GPU Engine counters')
        self.pdh.PdhCollectQueryData(self.query)

    def others(self, game: int | None) -> float | None:
        if self.pdh.PdhCollectQueryData(self.query):
            return None
        size, count = wt.DWORD(), wt.DWORD()
        double = 0x200
        self.pdh.PdhGetFormattedCounterArrayW(self.counter, double, ctypes.byref(size), ctypes.byref(count), None)
        if not size.value:
            return None
        raw = ctypes.create_string_buffer(size.value)
        if self.pdh.PdhGetFormattedCounterArrayW(self.counter, double, ctypes.byref(size), ctypes.byref(count), raw):
            return None
        items = ctypes.cast(raw, ctypes.POINTER(self._Item))
        return others_share([(items[i].name, items[i].value) for i in range(count.value) if items[i].status in (0, 1)], game)


def others_share(rows: list[tuple[str, float]], game: int | None) -> float:
    """The busiest engine's share by processes other than `game`: 3D, compute and CUDA engines (video encode and copy ones run beside
    the 3D engine and are not what the renderer waits for). Names: pid_1_luid_0x0_0x1_phys_0_eng_0_engtype_3D."""
    engines: dict[str, float] = {}
    for name, value in rows:
        pid, _, rest = name.removeprefix('pid_').partition('_')
        kind = rest.partition('engtype_')[2].lower()
        if pid == str(game) or not kind.startswith(('3d', 'compute', 'cuda')):
            continue
        engines[rest] = engines.get(rest, 0.0) + value
    return min(100.0, max(engines.values(), default=0.0))


def probe_of(pid: Callable[[], int | None], gpu: bool) -> Callable[[], Load]:
    """The machine since the call before."""
    if os.name != 'nt':
        return Load
    try:
        card = Gpu() if gpu else None
    except OSError:
        card = None
    processes = Processes()
    last: list = [time.monotonic(), processes.times()]

    def read() -> Load:
        t, now, game = time.monotonic(), processes.times(), pid()
        before, last[:] = tuple(last), [t, now]
        return Load(others=others_cores(before[1], now, t - before[0], game) if now and before[1] else None, commit_mb=commit_free_mb(),
                    gpu=card.others(game) if card else None)
    return read


if __name__ == '__main__':   # what it sees of this machine now
    look = probe_of(lambda: None, True)
    for _ in range(4):
        time.sleep(1)
        began = time.perf_counter()
        load = look()
        took = (time.perf_counter() - began) * 1000
        print(Busy.text(load), f'({took:.1f} ms)')
