"""Drives EDF6 in the background through the test-only EDF6Autopilot plugin (tests/autopilot/autopilot.cpp): no key goes
to the desktop and the game window stays off screen, below the others (the user, 2026-10-07: "let it run in the
background"). For measurements, e.g. the big map's memory against the stock test range.
Every run is silent (the user, 2026-12-22: "测试的时候不要放出来声音，很吵"): the plugin marks all of the game's and the
plugins' audio silent (audio_mute.h) and reads the process's peak all along; a run whose peak was not 0 throughout, or
that cannot show it, fails. --audible (install, run, and every script that goes through run) plays: ask the user first.

  python tests/autopilot/live.py [CASE.json]        stay in one launch and rerun on save (docs/notes/live-tests.md)
  python tests/autopilot/drive.py install [--audible]  copy build/tools/EDF6Autopilot.dll into <game>/Mods/Plugins
  python tests/autopilot/drive.py launch             start the game (LaunchGame.exe from its folder, never through Steam's
                                                     launch: pylib/gamelaunch.py), its window off screen, at the back
  python tests/autopilot/drive.py key VK[+VK] [ms]   hold the keys (hex virtual-key codes, or names: enter esc up ...;
                                                     pad_a ... pad_rt: the autopilot's virtual pad; stick_*: its
                                                     left stick, look_*: its right stick)
  python tests/autopilot/drive.py shot FILE.png      the game window's picture (PrintWindow, never the screen)
  python tests/autopilot/drive.py mem [N]            the plugin's last N MEM rows
  python tests/autopilot/drive.py cmd TEXT           one command to the plugin: mem, quit, mission ROW|RM015|M001|range|edf41:ROW|edf41mp01:ROW|edf41mp02:ROW|edf5:ROW [0-4],
                                                     cycle N [STAY] [reboot],
                                                     next MISSION [0-4] [reboot] (leave the mission now and enter
                                                     MISSION in the same launch: tools/perfrun.py's legs)
  python tests/autopilot/drive.py run [MISSION] [DIFFICULTY] [SECONDS] [LOG]
        one go: install, ask the mission (default range: the test range's own mission pack, by the content id in the
        installed EDF6VehicleCrew.ini; RM015, M001 or a row: the stock offline list), launch in the background, stay
        SECONDS (default 45) in the mission, quit the game's own way, print the memory (at the start, peak, end), keep
        the plugin's log at LOG, uninstall
        options (after the positional ones):
          --cmd TEXT       one more plugin command handed with the mission's (repeatable), e.g. --cmd "probe airdrop"
                           (the stock air delivery probe: tests/autopilot/airdrop_probe.cpp)
                           or --cmd "probe plain153" (protected offline range:0, --cycle, Debug=1, RangePlace=1:
                           place 52 Rangers, a Siren and AC-130 support via the normal range catalog)
                           or --cmd "probe cruise" (offline range row 0 with --cycle and --ini Debug=1:
                           four native cruise launches 25 s into the first mission)
                           or --cmd "probe airdrop_ranger" (offline range row 0 with --cycle and ranger_blacker.ini:
                           tap the native second backpack input once, 25 s into the first mission)
                           or --cmd "probe airdrop_observe" with explicit --key events (no automatic key trials)
                           or --cmd "probe wdenergy" (the Wing Diver's energy and her weapons' charge every 250 ms:
                           tests/autopilot/wdenergy_probe.cpp)
                           or --cmd "probe hector" (each EDF4.1 Hector's position, facing, walk vector, velocity
                           and main CAS state from its own frame: tests/autopilot/hector_probe.cpp)
                           For a running offline range:8 with --cycle, send "probe mushroom status" for live
                           positions and HP, "probe mushroom hit" for a light native hit on each, or
                           "probe mushroom kill" for one lethal native hit on each mushroom currently present.
                           "probe mushroom protect" raises the local soldier's HP for this mission instance.
                           "probe mushroom aim" turns the local soldier towards the first live mushroom's lock point.
                           or --cmd "probe plasma [MODE|cycle SECONDS]" (every PlasmaBullet01 hit: blast, colour,
                           the PointLight radius / frames EDF.dll makes of them; MODE 0 own colour, 1 EDF4.1's Hector
                           plasma, 2 the old donor's (2, 0.5, 5), 3 black = no light; cycle: 0, 3, 1, 2 each SECONDS
                           from the first plasma; `cmd "probe plasma N"` switches in the run: plasma_probe.cpp)
                           or --cmd "probe players" (each local soldier's pad +0x338 and class key record +0xD40
                           every second: tests/autopilot/players_probe.cpp)
                           or --cmd "probe umbra" (every box EDF.dll hands Umbra checked for values out of reach, with
                           its owner, and every Vehicle601_Tank's aim and gun pose: tests/autopilot/umbra_probe.cpp)
                           or --cmd "probe physics [TICKS]" (every live non-static hknp body's position and
                           velocity by scene tick from the mission's first, default 6000 ticks; a bit-exact hash every
                           10 ticks: tests/autopilot/physics_probe.cpp, compared by tools/physics_probe_compare.py)
                           or --cmd "probe heap N" with --cycle (what was allocated from the Nth cycle's way out on
                           and is still alive at each later one, by call path: tests/autopilot/heap_probe.cpp; every
                           cycle also logs MEMMAP / HEAPS, where the commit sits)
                           or --cmd "probe swshift mode=ABC d=2000 n=6 [wait=10]" (in the test range: EDF6VehicleCrew
                           places a parked tank, then shifts both Havok worlds and the game side +d / -d, one SWSHIFT
                           line a sample: src/streamworld_shift.cpp; the whole run is streamworld_shift_run.py)
                           or --cmd "probe swobj [n=4 d=200 models=ab thread=both]" (in the test range: EDF6VehicleCrew
                           places map buildings mid-mission the map load's way, checks, hits, removes and places them
                           again, one SWOBJ line a step: src/streamworld_objects.cpp; the whole run is
                           streamworld_objects_run.py)
          --loadout FILE   the run's forced loadout: FILE copied as <plugins>/EDF6TestRange.loadout.ini (read by the
                           installed EDF6VehicleCrew at the player's creation; the file must not exist already, and
                           is removed again afterwards), e.g. tests/autopilot/loadouts/airraider_grape.ini
          --shots DIR      the game window's picture into DIR every 15 s of the mission (PrintWindow)
          --every SECONDS  ...every SECONDS instead (e.g. 1.5 to follow an effect)
          --key SPEC@S[:MS] hold SPEC (as `key` takes it) S seconds into the mission for MS ms (default 1000),
                           with a picture just before and after when --shots is given (repeatable)
          --place SRC=DEST  SRC put at <game>/Mods/DEST for the run (e.g. a build's EDF6VehicleCrew.dll over the
                           installed one, or an SGO the build needs); the original bytes are kept and put back
                           byte for byte afterwards (repeatable)
          --installed      test the installed plugins and print each digest. Otherwise a plugin not supplied
                           by --place must match this worktree's build. Laptop runs place each unspecified
                           plugin from this build automatically unless --installed was given.
          --ini KEY=VALUE  KEY set in EDF6VehicleCrew.ini [VehicleCrew] for the run, the ini put back afterwards
          --calls 0|1|2    D3D11 calls: off, counts or sampled timing (default EDF6_D3D_CALLS or 1).
                           --ini D3DCalls=N takes precedence. Recording affects frame times. 0 is written to the
                           run's ini as well, so an installed ini with recording on cannot slow the run.
          --calls-out DIR  collect new records under DIR/<session> after exit (default: repo tmp/d3d-calls)
          --no-calls-upload  keep records local (also EDF6_D3D_CALLS_UPLOAD=0; only developer accounts upload)
          --audible        the run plays its sound (default: silent, checked at the end); ask the user first
          --normal-priority  the game at normal priority, no higher (default: below normal)
          --hq             the mission's pack and row made current, then the HQ (sortie) menu itself instead of the
                           mission: SECONDS there (its pictures with --shots), quit the same way; the HQ as the player
                           has it, 整备 over the whole screen
          --cycle N        leave the mission and enter the same one again N times in this one launch (the plugin's
                           `cycle` command: the pause menu's withdraw on the game thread, the result screen skipped,
                           nothing saved; docs/re/mission-cycle-re.md), then quit as soon as the plugin logs
                           "CYCLE done"; SECONDS is then the deadline for all of it (failed when it passes first,
                           or on "CYCLE failed" / "CYCLE refused")
          --cycle-stay S   seconds in each mission before it is left (default 20)
          --cycle-retry    use the native pause menu retry path on every cycle
          --cycle-reboot   back in through the script's ReBoot (SystemReset) instead of straight into the mission
          --tour M1,M2,...  after the first mission, enter the next of these (round and round) --tour-count times in
                           this one launch (the plugin's `next`: the mission left as it runs, the next one loaded),
                           each after --tour-stay seconds (default 20) in the one before; then the LOADTIME rows of
                           EDF6VehicleCrew.log (src/loadtime.h: each load's time, its stages, the caches) are printed
                           and the run quits. SECONDS bounds the whole tour (e.g. 3600 for 20 loads)
          --tour-count N   the loads after the first (default 20)
          --tour-stay S    seconds in each mission before the next is asked (default 20)
          --tour-loadouts A.ini,B.ini,...  the forced loadout (as --loadout) changed before each load, round and
                           round: the first for the first mission, the next for each load after it
        Every run also watches the desktop (DesktopWatch): the foreground window's process, the cursor clip and the
        cursor every 20 ms, and once in the mission the real cursor moved 40 px to see that nothing pulls it back;
        the counts are printed at the end (all must be 0).
  python tests/autopilot/drive.py hide               the window off screen and at the back again
  python tests/autopilot/drive.py uninstall          remove the plugin, its keys file and its log (game closed)
  python tests/autopilot/drive.py restore            what a run left when the game outlived it (game closed): every
                                                     file it placed (--place, --ini, --loadout) put back byte for byte
                                                     from <plugins>/EDF6Autopilot.placed/manifest.json, then uninstall

The game must not be running for install / launch / uninstall (it is the user's: their running game is never touched).
Every command but mem / shot first waits its turn for the machine's game (pylib/gamelease.py, tools/gamequeue.py):
another session's run is never installed over or driven. Steps meant as one run (install, launch, key ..., uninstall)
go under one `python tools/gamequeue.py hold`, with its EDF6_GAME_LEASE set for each step.
"""
from __future__ import annotations

import contextlib
import ctypes
import hashlib
import io
import json
import math
import ctypes.wintypes as wt
import os
import re
import shutil
import sys
import threading
import time
from collections.abc import Callable

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import _paths_autopilot  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import d3d_calls_collect as records
import gamedir  # noqa: E402
import gamelaunch  # noqa: E402
import gamelease  # noqa: E402
import live_place  # noqa: E402
import modfiles  # noqa: E402
TOOLS = os.path.join(ROOT, 'tools')   # tools/support_config.py (the ini's own editor)

NAME = 'EDF6Autopilot'
DEFAULT_MISSION = 'range'   # the test range's mission pack (no longer laid over RM015)
KEYS = {'enter': 0x0D, 'esc': 0x1B, 'space': 0x20, 'left': 0x25, 'up': 0x26, 'right': 0x27, 'down': 0x28,
        'alt': 0x12, 'f4': 0x73, 'shift': 0x10, 'ctrl': 0x11, 'tab': 0x09,
        # the autopilot's virtual pad (0x100 + XInput button bit; 0x110 / 0x111 the triggers)
        'pad_up': 0x100, 'pad_down': 0x101, 'pad_left': 0x102, 'pad_right': 0x103, 'pad_ls': 0x106, 'pad_rs': 0x107,
        'pad_lb': 0x108, 'pad_rb': 0x109, 'pad_a': 0x10C, 'pad_b': 0x10D, 'pad_x': 0x10E, 'pad_y': 0x10F,
        'pad_lt': 0x110, 'pad_rt': 0x111,
        # its left stick pushed all the way (the autopilot's PadState: up, down, right, left)
        'stick_up': 0x112, 'stick_down': 0x113, 'stick_right': 0x114, 'stick_left': 0x115,
        # its right stick (the look) pushed half way
        'look_up': 0x116, 'look_down': 0x117, 'look_right': 0x118, 'look_left': 0x119}
user32 = ctypes.WinDLL('user32', use_last_error=True)
gdi32 = ctypes.WinDLL('gdi32')
# ctypes otherwise defaults to C int, truncating Win64 HWND/HDC/HGDIOBJ values.
ENUMPROC = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
for lib, name, result, args in (
    (user32, 'GetForegroundWindow', wt.HWND, []),
    (user32, 'GetWindow', wt.HWND, [wt.HWND, wt.UINT]),
    (user32, 'GetDC', wt.HDC, [wt.HWND]),
    (user32, 'ReleaseDC', ctypes.c_int, [wt.HWND, wt.HDC]),
    (user32, 'GetWindowThreadProcessId', wt.DWORD, [wt.HWND, ctypes.POINTER(wt.DWORD)]),
    (user32, 'GetClientRect', wt.BOOL, [wt.HWND, ctypes.POINTER(wt.RECT)]),
    (user32, 'IsWindowVisible', wt.BOOL, [wt.HWND]),
    (user32, 'EnumWindows', wt.BOOL, [ENUMPROC, wt.LPARAM]),
    (user32, 'SetWindowPos', wt.BOOL, [wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int,
                                    ctypes.c_int, ctypes.c_int, wt.UINT]),
    (user32, 'SetForegroundWindow', wt.BOOL, [wt.HWND]),
    (user32, 'PrintWindow', wt.BOOL, [wt.HWND, wt.HDC, wt.UINT]),
    (user32, 'GetCursorPos', wt.BOOL, [ctypes.POINTER(wt.POINT)]),
    (user32, 'SetCursorPos', wt.BOOL, [ctypes.c_int, ctypes.c_int]),
    (user32, 'GetClipCursor', wt.BOOL, [ctypes.POINTER(wt.RECT)]),
    (gdi32, 'CreateCompatibleDC', wt.HDC, [wt.HDC]),
    (gdi32, 'CreateCompatibleBitmap', wt.HBITMAP, [wt.HDC, ctypes.c_int, ctypes.c_int]),
    (gdi32, 'SelectObject', wt.HGDIOBJ, [wt.HDC, wt.HGDIOBJ]),
    (gdi32, 'GetDIBits', ctypes.c_int, [wt.HDC, wt.HBITMAP, wt.UINT, wt.UINT,
                                     ctypes.c_void_p, ctypes.c_void_p, wt.UINT]),
    (gdi32, 'DeleteObject', wt.BOOL, [wt.HGDIOBJ]),
    (gdi32, 'DeleteDC', wt.BOOL, [wt.HDC]),
):
    fn = getattr(lib, name)
    fn.restype, fn.argtypes = result, args
user32.SetProcessDPIAware()


def plugins(game: str) -> str:
    return os.path.join(game, 'Mods', 'Plugins')


def game_pids() -> list[int]:
    # The system's own process snapshot: tasklist asks WMI, which can hang for minutes (2026-12-25)
    return gamelaunch.pids_of(gamelaunch.PROCESS, gamelaunch.processes())


def game_window() -> int | None:
    pids = set(game_pids())
    found: list[int] = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def each(hwnd: int, _: int) -> bool:
        pid = wt.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        rect = wt.RECT()
        user32.GetClientRect(hwnd, ctypes.byref(rect))
        if pid.value in pids and user32.IsWindowVisible(hwnd) and not user32.GetWindow(hwnd, 4) and rect.right >= 320:
            found.append(hwnd)
        return True
    user32.EnumWindows(each, 0)
    return found[0] if found else None


def hide(hwnd: int) -> None:
    """Off screen past the right of the desktop, at the bottom of the z-order, without activating it.
    With EDF6_LIVE_VISIBLE (a laptop whose owner wants to watch) on screen and above the others instead."""
    if os.environ.get('EDF6_LIVE_VISIBLE'):
        # HWND_TOPMOST as a whole pointer: a plain -1 is passed as 32 bits, which is no window (it then stays covered).
        if not user32.SetWindowPos(wt.HWND(hwnd), wt.HWND(-1), 0, 0, 0, 0, 0x0001 | 0x0010):
            print(f'the game window could not be put in front: error {ctypes.get_last_error()}')
        return
    left = user32.GetSystemMetrics(76) + user32.GetSystemMetrics(78) + 200   # SM_XVIRTUALSCREEN + SM_CXVIRTUALSCREEN
    user32.SetWindowPos(hwnd, 1, left, 0, 0, 0, 0x0001 | 0x0010)   # HWND_BOTTOM, SWP_NOSIZE | SWP_NOACTIVATE


def where(hwnd: int) -> str:
    """Where the game's window is, measured: off screen, or what the screen shows at the middle of it."""
    box = wt.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(box))
    if box.left >= user32.GetSystemMetrics(76) + user32.GetSystemMetrics(78):
        return 'off screen'
    at = wt.POINT((box.left + box.right) // 2, (box.top + box.bottom) // 2)
    user32.WindowFromPoint.restype, user32.WindowFromPoint.argtypes = wt.HWND, [wt.POINT]
    user32.GetAncestor.restype, user32.GetAncestor.argtypes = wt.HWND, [wt.HWND, wt.UINT]
    top = user32.GetAncestor(user32.WindowFromPoint(at), 2)   # GA_ROOT
    return (f'on screen ({box.left}, {box.top}, {box.right}, {box.bottom}), '
            + ('in front' if top == hwnd else f'covered at its middle by window {top or 0:#x}'))


class DesktopWatch:
    """What a background run does to the user's desktop, sampled every 20 ms from outside the game: the foreground
    window's process, the cursor clip and the cursor. `nudge()` moves the real cursor 40 px and back and tells whether
    something pulled it meanwhile (2026-10-10: the game recentred the user's mouse every frame)."""

    def __init__(self) -> None:
        self.samples = 0
        self.game_foreground = 0      # samples with an EDF6.exe window in the foreground
        self.clipped = 0              # samples with the cursor clipped to less than the whole desktop
        self.at_right_edge = 0        # samples with the cursor on the desktop's right edge (where an off-screen centre clamps)
        self.nudges: list[str] = []
        self.clips: list[str] = []    # each distinct clip rectangle seen: when, the rectangle, the foreground process
        self._stop = threading.Event()
        self._thread = threading.Thread(target=self._loop, daemon=True)

    def start(self) -> 'DesktopWatch':
        self._thread.start()
        return self

    def stop(self) -> None:
        self._stop.set()
        self._thread.join(5)

    def _loop(self) -> None:
        left, top = user32.GetSystemMetrics(76), user32.GetSystemMetrics(77)
        right, bottom = left + user32.GetSystemMetrics(78), top + user32.GetSystemMetrics(79)
        while not self._stop.is_set():
            pids = set(game_pids()) if self.samples % 50 == 0 else getattr(self, '_pids', set())
            self._pids = pids
            pid = wt.DWORD()
            user32.GetWindowThreadProcessId(user32.GetForegroundWindow(), ctypes.byref(pid))
            clip, pos = wt.RECT(), wt.POINT()
            user32.GetClipCursor(ctypes.byref(clip))
            user32.GetCursorPos(ctypes.byref(pos))
            self.samples += 1
            self.game_foreground += pid.value in pids
            rect = (clip.left, clip.top, clip.right, clip.bottom)
            if rect != (left, top, right, bottom):
                self.clipped += 1
                if len(self.clips) < 8 and not any(str(rect) in c for c in self.clips):
                    self.clips.append(f'{time.strftime("%H:%M:%S")} clip {rect} with {process_name(pid.value)} '
                                      'in the foreground')
            self.at_right_edge += pos.x >= right - 1
            time.sleep(0.02)

    def nudge(self) -> str:
        start = wt.POINT()
        user32.GetCursorPos(ctypes.byref(start))
        # 40 px towards the desktop's middle (a target past the edge would be clamped by Windows, not by a pull)
        middle = (user32.GetSystemMetrics(76) + user32.GetSystemMetrics(78) // 2,
                  user32.GetSystemMetrics(77) + user32.GetSystemMetrics(79) // 2)
        target = (start.x + (40 if start.x < middle[0] else -40), start.y + (40 if start.y < middle[1] else -40))
        user32.SetCursorPos(*target)
        # The game's window is off screen past the desktop's right edge: a pull to its centre lands on that edge.
        edge = user32.GetSystemMetrics(76) + user32.GetSystemMetrics(78) - 1
        moved, pulled = [], []
        for _ in range(100):   # 2 s
            time.sleep(0.02)
            now = wt.POINT()
            user32.GetCursorPos(ctypes.byref(now))
            if (now.x, now.y) != target:
                (pulled if now.x >= edge else moved).append((now.x, now.y))
        user32.SetCursorPos(start.x, start.y)
        if pulled:
            verdict = f'cursor set to {target}, PULLED to the edge in {len(pulled)}/100 samples (first {pulled[0]})'
        elif moved:
            verdict = (f'cursor set to {target}, moved elsewhere in {len(moved)}/100 samples (first {moved[0]}): '
                       'the user moving it, not pulled to the game')
        else:
            verdict = f'cursor set to {target}, stayed there for 2 s'
        self.nudges.append(verdict)
        return verdict

    def report(self) -> str:
        return (f'desktop over {self.samples} samples: game in the foreground {self.game_foreground}, cursor clipped '
                f'{self.clipped}, cursor on the right edge {self.at_right_edge}; nudges: {self.nudges or "none"}'
                + (f'; clips: {self.clips}' if self.clips else ''))


def process_name(pid: int) -> str:
    """The executable's file name of a process (or its id when it cannot be read)."""
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    handle = kernel.OpenProcess(0x1000, False, pid)   # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return f'pid {pid}'
    try:
        size = wt.DWORD(512)
        buf = ctypes.create_unicode_buffer(512)
        if kernel.QueryFullProcessImageNameW(handle, 0, buf, ctypes.byref(size)):
            return os.path.basename(buf.value)
        return f'pid {pid}'
    finally:
        kernel.CloseHandle(handle)


SESSION_EXTS = ('.dll', '.keys', '.log', '.cmd', '.keys.tmp', '.cmd.tmp', '.audible', '.run', '.run.tmp-edf6')
AUDIBLE = '.audible'   # beside the DLL: the plugin does not mute (its default, without the file, is silence)
MUTED = 'AUDIO muted peak='   # the plugin's row (audio_mute.cpp Watch)
LOADOUT = 'EDF6TestRange.loadout.ini'   # EDF6VehicleCrew's forced loadout (src/loadout.cpp), next to the plugins


def require_closed() -> None:
    if game_pids():
        raise RuntimeError('EDF6 is running: never touched')


@contextlib.contextmanager
def test_mount(game: str):
    """Inside the game lease. Only unmount our own isolated install, after the process exits."""
    import allforces_launch
    require_closed()
    if allforces_launch.is_mounted(game) or not os.path.isdir(os.path.join(game, modfiles.AF_DIR)):
        yield
        return
    if not allforces_launch.is_installed(game):
        raise RuntimeError('incomplete Mods-AllForces installation')
    allforces_launch.mount(game, for_game=True)
    try:
        yield
    finally:
        if game_pids():
            print('!!! game still running; All Forces stays mounted')
        else:
            allforces_launch.unmount(game)


def silence_fault(game: str) -> str | None:
    """Why the installed session is not known to have been silent all along, by the plugin's log; None when it was, or
    when it was asked to play (--audible)."""
    if os.path.lexists(os.path.join(plugins(game), NAME + AUDIBLE)):
        return None
    return muted_log_fault(rows(game))


def muted_log_fault(log: list[str]) -> str | None:
    """Require measured silence both during capture and on offline replay."""
    for row in log:
        if 'AUDIO LEAK' in row or 'AUDIO mute FAILED' in row:
            return row.strip()
    muted = [row for row in log if MUTED in row]
    if not muted:
        return 'the plugin never said it was muted'
    for row in muted:
        if not row.split(MUTED)[1].startswith('0.000 '):   # what the plugin writes for exactly 0
            return row.strip()
    seen = dict(re.findall(r'(sessions|reads|packets)=(\d+)', muted[-1]))
    if any(int(seen.get(k, 0)) == 0 for k in ('sessions', 'reads', 'packets')):
        return 'nothing was measured, so silence is not shown: ' + muted[-1].strip()
    return None


def install(game: str, binary: str | None = None, *, audible: bool = False) -> None:
    require_closed()
    directory = plugins(game)
    src = binary or os.path.join(ROOT, 'build', 'tools', NAME + '.dll')
    with open(src, 'rb') as f:
        payload = f.read()
    if MUTED.encode() not in payload:
        raise RuntimeError(f'{src} was built before the test runs were muted: '
                           'cmake --build build --target EDF6Autopilot')
    if b'EDF6_AUTOPILOT_RUN' not in payload:
        raise RuntimeError(f'{src} lacks the run token check: rebuild EDF6Autopilot')
    marker = os.path.join(directory, NAME + '.session.json')
    # No files from a previous/manual installation may be adopted or overwritten.
    if os.path.lexists(placed_dir(game)):
        raise RuntimeError(f'an earlier run\'s placed files are not put back ({placed_dir(game)}): '
                           'python tests/autopilot/drive.py restore (or python tools/perfrun.py --restore)')
    for ext in SESSION_EXTS:
        if os.path.lexists(os.path.join(directory, NAME + ext)):
            raise RuntimeError('Existing autopilot files must be preserved: ' + NAME + ext +
                               ' (a run that left it: python tests/autopilot/drive.py restore)')
    token = os.urandom(16).hex()
    with open(marker, 'x', encoding='utf-8') as f:
        json.dump({'sha256': hashlib.sha256(payload).hexdigest(), 'run': token}, f)
    created = False
    published = False
    run_path = os.path.join(directory, NAME + '.run')
    dll = os.path.join(directory, NAME + '.dll')
    try:
        with open(dll, 'xb') as f:
            created = True
            f.write(payload)
        modfiles.atomic_write(run_path, token.encode('ascii'))
        published = True
        if audible:
            open(os.path.join(directory, NAME + AUDIBLE), 'x').close()
    except BaseException:
        if published:
            os.remove(run_path)
        if created:
            os.remove(dll)
        os.remove(marker)
        raise
    print('installed', os.path.join(directory, NAME + '.dll'))


def run_token(game: str) -> str:
    with open(os.path.join(plugins(game), NAME + '.session.json'), encoding='utf-8') as f:
        token = json.load(f).get('run')
    if not isinstance(token, str) or not re.fullmatch('[0-9a-fA-F]{32}', token):
        raise RuntimeError('missing or invalid autopilot run token')
    return token


def uninstall(game: str) -> None:
    require_closed()
    directory = plugins(game)
    marker = os.path.join(directory, NAME + '.session.json')
    if not os.path.isfile(marker):
        raise RuntimeError('No owned autopilot session: existing files left untouched')
    with open(marker, encoding='utf-8') as f:
        expected = json.load(f)['sha256']
    dll = os.path.join(directory, NAME + '.dll')
    if os.path.exists(dll):
        with open(dll, 'rb') as f:
            if hashlib.sha256(f.read()).hexdigest() != expected:
                raise RuntimeError('Autopilot DLL changed: files left untouched')
    for ext in SESSION_EXTS:
        path = os.path.join(directory, NAME + ext)
        if os.path.exists(path):
            os.remove(path)
            print('removed', path)
    os.remove(marker)


def placed_dir(game: str) -> str:
    """Where a run's placements are recorded until put back: the originals and manifest.json (place)."""
    return os.path.join(plugins(game), NAME + '.placed')


def _manifest(game: str) -> list[dict]:
    try:
        with open(os.path.join(placed_dir(game), 'manifest.json'), encoding='utf-8') as f:
            return json.load(f)
    except FileNotFoundError:
        return []


def _write_manifest(game: str, entries: list[dict]) -> None:
    path = os.path.join(placed_dir(game), 'manifest.json')
    if not entries:
        if os.path.exists(path):
            os.remove(path)
        return
    modfiles.atomic_write(path, json.dumps(entries, indent=1).encode('utf-8'))


def _remove_empty_placement_dirs(game: str) -> None:
    folder = placed_dir(game)
    for path in (os.path.join(folder, 'originals'), folder):
        if os.path.isdir(path) and not os.listdir(path):
            os.rmdir(path)


def _backup(game: str, path: str, original: str) -> tuple[str, int]:
    kept = os.path.join('originals', f'{NAME}.{os.urandom(16).hex()}.bak')
    backup = os.path.join(placed_dir(game), kept)
    part = os.path.splitext(backup)[0] + '.part'
    os.makedirs(os.path.dirname(backup), exist_ok=True)
    created = False
    try:
        with open(path, 'rb') as src, open(part, 'xb') as dst:
            created = True
            stamp = os.fstat(src.fileno()).st_mtime_ns
            shutil.copyfileobj(src, dst)
            dst.flush()
            os.fsync(dst.fileno())
        if _sha(part) != original:
            raise OSError(f'{path}: backup digest mismatch')
        os.rename(part, backup)
        return kept, stamp
    except BaseException:
        if created and os.path.lexists(part):
            os.remove(part)
        _remove_empty_placement_dirs(game)
        raise


def _sha(path: str) -> str | None:
    try:
        with open(path, 'rb') as f:
            return hashlib.sha256(f.read()).hexdigest()
    except FileNotFoundError:
        return None


CREW_INI = 'plugins/edf6vehiclecrew.ini'


def _is_crew_ini(dest: str) -> bool:
    return dest.replace('\\', '/').lower() == CREW_INI


def plugin_written(dest: str, payload: bytes) -> str | None:
    """Digest of the one automatic edit to a temporary crew ini (npcai.cpp WriteHintShown)."""
    if not _is_crew_ini(dest):
        return None
    written = rewrite_key(payload, b'CommandHintShown', b'1')
    return None if written is None else hashlib.sha256(written).hexdigest()


def _trim(data: bytes) -> bytes:
    return data.lstrip(b' \t').rstrip(b' \t\r\n')


def rewrite_key(payload: bytes, name: bytes, value: bytes) -> bytes | None:
    """`name` set in [VehicleCrew] the way the plugin writes its ini (an empty `value` removes it; None: it would not).

    Mirror src/ini_text.h Rewrite on raw bytes. Editing from parsed settings instead could
    discard comments, normalize newlines or silently accept someone else's changes.
    """
    if len(payload) >= 2 and payload[0] in (0xfe, 0xff):
        return None  # The plugin refuses UTF-16.
    bom = b'\xef\xbb\xbf' if payload.startswith(b'\xef\xbb\xbf') else b''
    nl = b'\r\n' if b'\r\n' in payload or b'\n' not in payload else b'\n'
    written = name + b'=' + value
    lines = []
    insert = None
    crew = found = False
    for raw in io.BytesIO(payload[len(bom):]):  # LF is the only separator, even in binary comments.
        line = _trim(raw)
        if line.startswith(b'['):
            header, close, _ = line[1:].partition(b']')
            if close and _trim(header):
                crew = _trim(header).lower() == b'vehiclecrew'
        elif crew and not line.startswith((b'#', b';')):
            key, eq, _ = line.partition(b'=')
            if eq and _trim(key).lower() == name.lower():
                if found or not value:
                    continue
                raw = written + (nl if raw.endswith(b'\n') else b'')
                found = True
        lines.append(raw)
        if crew and line:
            insert = len(lines)
    if value and not found:
        if insert is None:
            if lines and not lines[-1].endswith(b'\n'):
                lines[-1] += nl
            lines.append(b'[VehicleCrew]' + nl)
            insert = len(lines)
        elif not lines[insert-1].endswith(b'\n'):
            lines[insert-1] += nl
        lines.insert(insert, written + nl)
    return bom + b''.join(lines)


def _crew_keys(raw: bytes) -> tuple[dict[bytes, tuple[bytes, bytes]], str] | None:
    """The [VehicleCrew] settings of an ini, {lower name: (name, value)} (the first of duplicates, as Windows reads
    them), and the digest of everything else in it, line ends apart. None for UTF-16."""
    if len(raw) >= 2 and raw[0] in (0xfe, 0xff):
        return None
    keys: dict[bytes, tuple[bytes, bytes]] = {}
    rest = []
    crew = False
    for line in map(_trim, io.BytesIO(raw.removeprefix(b'\xef\xbb\xbf'))):
        if line.startswith(b'['):
            header, close, _ = line[1:].partition(b']')
            if close and _trim(header):
                crew = _trim(header).lower() == b'vehiclecrew'
        elif crew and not line.startswith((b'#', b';')):
            name, eq, value = line.partition(b'=')
            if eq:
                keys.setdefault(_trim(name).lower(), (_trim(name), _trim(value)))
                continue
        rest.append(line)
    return keys, hashlib.sha256(b'\n'.join(rest)).hexdigest()


def _test_settings(dest: str, original: bytes | None, payload: bytes, entry: dict) -> dict:
    """What tells this run's settings from the player's in a crew ini both wrote (merged_ini): the settings the run
    changed and the values it gave them, over all the payloads it placed, and what the file holds besides settings."""
    was = _crew_keys(original) if original is not None and _is_crew_ini(dest) else None
    now = _crew_keys(payload)
    if was is None or now is None:
        return {}
    placed = {k: list(v) for k, v in entry.get('test_settings', {}).items()}
    for key in was[0].keys() | now[0].keys():
        value = now[0].get(key, (b'', b''))[1]
        if value != was[0].get(key, (b'', b''))[1]:
            values = placed.setdefault(key.decode('latin-1'), [])
            if value.decode('latin-1') not in values:
                values.append(value.decode('latin-1'))
    return {'test_settings': placed, 'ini_rest': sorted({now[1], *entry.get('ini_rest', [])})}


def merged_ini(original: bytes, now: bytes, entry: dict) -> bytes | None:
    """The player's ini after a run during which the game saved settings into the run's temporary one (整备's presets,
    the weapon favourites, ...: any save there): the original with those settings, without the run's own. Before, such a
    file was "changed by someone else" and stayed: the test's settings became the player's (2026-12-30, AutoSortiePrep=0
    and the stock HQ menu back). None: more than settings changed, or it is not known what the run set."""
    was, is_ = _crew_keys(original), _crew_keys(now)
    if was is None or is_ is None or is_[1] not in entry.get('ini_rest', []):
        return None
    ours = entry['test_settings']
    self_written = {s.partition('=')[0].lower().encode() for s in SELF_WRITTEN}
    for key in [*was[0], *(k for k in is_[0] if k not in was[0])]:
        name, value = is_[0].get(key, (key, b''))
        if key not in self_written and value.decode('latin-1') not in ours.get(key.decode('latin-1'), []) and value != was[0].get(key, (b'', b''))[1]:
            original = rewrite_key(original, name, value)
    return original


def _placement_hashes(dest: str, payload: bytes) -> dict[str, str]:
    hashes = {'payload_sha256': hashlib.sha256(payload).hexdigest()}
    plugin = plugin_written(dest, payload)
    if plugin:
        hashes['plugin_sha256'] = plugin
    return hashes


def _ours(entry: dict) -> set[str]:
    """Only recorded whole-file digests. A missing destination never matches a missing field."""
    names = ('payload_sha256', 'previous_sha256', 'plugin_sha256', 'previous_plugin_sha256')
    return {entry[name] for name in names if entry.get(name)}


def place_file(game: str, dest: str, payload: bytes, *, new: bool = False) -> None:
    """`payload` put at <game>/Mods/`dest` for one run (`--place`, `--ini`, `--loadout`; `new`: only where no file is,
    FileExistsError otherwise). A transaction on disk: the original (when there is one) is copied into placed_dir and
    the placement recorded in its manifest.json (dest, the original's and the payload's sha256) before the file is
    written, so whoever puts things back (restore_placed: the run's own end, or `drive.py restore` / `perfrun
    --restore` after a game that outlived the run) works from the disk, not from a driver that may be gone."""
    path = os.path.join(game, 'Mods', dest)
    folder = placed_dir(game)
    recovery = os.path.normcase(os.path.realpath(folder))
    if os.path.commonpath([recovery, os.path.realpath(path)]) == recovery:
        raise ValueError(f'{dest} is reserved for placement recovery')
    entries = _manifest(game)
    if any(os.path.normcase(e['dest']) == os.path.normcase(dest) for e in entries):
        raise RuntimeError(f'{dest} is already placed for this run')
    if new and os.path.lexists(path):
        raise FileExistsError(path)
    original = None if new else _sha(path)
    # The folders this placement makes (none there yet), outermost first, under Mods: taken back with it (_unmake).
    made, up = [], os.path.dirname(dest.replace('\\', '/'))
    while up and not os.path.isdir(os.path.join(game, 'Mods', up)):
        made.insert(0, up)
        up = os.path.dirname(up)
    # Record the unique sibling before creating it: restore can remove even a half-written file after a kill.
    temp = f'{NAME}.{os.urandom(16).hex()}.tmp'
    staged = os.path.join(os.path.dirname(path), temp)
    hashes = _placement_hashes(dest, payload)
    kept, stamp = _backup(game, path, original) if original is not None else (None, None)
    settings = _test_settings(dest, modfiles.read(os.path.join(folder, kept)) if kept else None, payload, {})
    entries.append({'dest': dest, 'kept': kept, 'original_sha256': original, 'mtime_ns': stamp,
                    'made_dirs': made, 'temp': temp, **hashes, **settings})
    created = False
    try:
        _write_manifest(game, entries)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(staged, 'xb') as f:
            created = True
            f.write(payload)
            f.flush()
            os.fsync(f.fileno())
        if _sha(staged) != hashes['payload_sha256']:
            raise OSError(f'{dest}: staged payload digest mismatch')
        if original is not None:
            if _sha(path) != original:
                raise RuntimeError(f'{dest} changed during placement; left untouched')
            # A writer outside the lease can still slip between this check and replace.
            os.replace(staged, path)
        else:
            os.rename(staged, path)   # Windows: fails atomically if another file arrived meanwhile
    except BaseException:
        # An exclusive create that failed never owned the sibling. Never remove the destination here.
        if created:
            if os.path.lexists(staged):
                os.remove(staged)
            elif _sha(path) != original:
                # Interrupted just after the rename: restore still needs the entry and the backup.
                raise
        _unmake(game, entries.pop())
        if _manifest(game) != entries:  # publication may itself have been interrupted
            _write_manifest(game, entries)
        if kept:
            os.remove(os.path.join(folder, kept))
        _remove_empty_placement_dirs(game)
        raise
    print('placed', dest, 'over the original' if original is not None else '(new)')


def replace_placed(game: str, dest: str, payload: bytes) -> None:
    """A file this run already placed (place_file) rewritten in place mid-run, e.g. the ini for a hot-reloaded switch
    (tools/perfrun.py's stay legs): its manifest entry takes the new payload's sha256 first, so restore_placed still
    puts the original back (it keeps only a file still holding the payload it recorded)."""
    entries = _manifest(game)
    entry = next((e for e in entries if os.path.normcase(e['dest']) == os.path.normcase(dest)), None)
    if entry is None:
        raise RuntimeError(f'{dest} was not placed for this run')
    path = os.path.join(game, 'Mods', dest)
    now = _sha(path)
    if now not in _ours(entry):
        raise RuntimeError(f'{dest} changed outside the test; left untouched')
    # Journal both sides of the swap, including a possible hint write on either side.
    # If the last swap was interrupted before publication, retain the pair actually on disk.
    pending = entry.copy()
    previous = pending.pop('previous_sha256', None)
    previous_plugin = pending.pop('previous_plugin_sha256', None)
    if now in _ours(pending):
        previous = pending['payload_sha256']
        previous_plugin = pending.get('plugin_sha256')
    pending.pop('plugin_sha256', None)
    pending.update(_placement_hashes(dest, payload))
    if entry.get('kept'):
        pending.update(_test_settings(dest, modfiles.read(os.path.join(placed_dir(game), entry['kept'])), payload, entry))
    pending['previous_sha256'] = previous
    if previous_plugin:
        pending['previous_plugin_sha256'] = previous_plugin
    _write_manifest(game, [pending if e is entry else e for e in entries])
    try:
        modfiles.atomic_write(path, payload, expect=now)
    except modfiles.ChangedMeanwhile:
        _write_manifest(game, entries)
        raise
    pending.pop('previous_sha256')
    pending.pop('previous_plugin_sha256', None)
    entries[entries.index(entry)] = pending
    _write_manifest(game, entries)


def _unmake(game: str, entry: dict) -> None:
    """The folders `entry`'s placement made (place_file's made_dirs) removed, innermost first, each only while empty
    (something else put in it since: it and those over it stay)."""
    for rel in reversed(entry.get('made_dirs', [])):
        path = os.path.join(game, 'Mods', rel)
        if not os.path.exists(path):
            continue  # an earlier restore may already have removed the inner folder
        if not os.path.isdir(path) or os.listdir(path):
            return
        os.rmdir(path)
        print('removed the folder', path)


def place_loadout(game: str, source: str) -> None:
    """The run's forced loadout written as EDF6VehicleCrew's ini; never over an existing one (the test range's)."""
    with open(source, 'rb') as f:
        payload = f.read()
    place_file(game, os.path.join('Plugins', LOADOUT), payload, new=True)
    print('loadout', source, '->', os.path.join(plugins(game), LOADOUT))


def _merge(path: str, kept: str | None, entry: dict) -> tuple[bytes, bytes] | None:
    """(the kept original, merged_ini over it) for a file that is neither ours nor the original; None: not mergeable."""
    original, now = modfiles.read(kept) if kept else None, modfiles.read(path)
    if original is None or now is None or hashlib.sha256(original).hexdigest() != entry['original_sha256']:
        return None
    merged = merged_ini(original, now, entry)
    return None if merged is None else (original, merged)


def restore_placed(game: str) -> bool:
    """Everything a run placed put back, from the manifest on disk (place_file), last placed first, then the autopilot
    uninstalled (when its session is there): a file still holding the payload gets its original back byte for byte
    (mtime too) or is removed when there was none; one already holding the original needs nothing; the plugin's ini the
    game saved settings into meanwhile gets its original with those settings (merged_ini); one otherwise changed by
    someone else is left as it is, with its original and its manifest entry kept (said so). The game must be closed.
    True when nothing is left. Digest checks cannot cover a write between the final check and replacement (R4)
    or distinguish a later byte-identical install (R5). Losing the manifest of additions only leaves no backups
    from which to identify those additions (R8)."""
    require_closed()
    try:
        entries = _manifest(game)
    except json.JSONDecodeError as exc:
        print('invalid placement manifest, left untouched:', placed_dir(game), exc)
        for name in unrecorded_placed(game, []):
            print('unverified file kept at', os.path.join(placed_dir(game), name))
        return False
    for e in reversed(entries):
        if e.get('restored') is True:
            continue  # already committed, only the backup may still need removing
        path = os.path.join(game, 'Mods', e['dest'])
        if 'temp' in e:
            if not re.fullmatch(rf'{re.escape(NAME)}\.[0-9a-f]{{32}}\.tmp', e['temp']):
                raise ValueError(f"invalid placement temporary name: {e['temp']!r}")
            staged = os.path.join(os.path.dirname(path), e['temp'])
            if os.path.lexists(staged):
                os.remove(staged)
        kept = os.path.join(placed_dir(game), e['kept']) if e['kept'] else None
        now = _sha(path)
        if now in _ours(e) and now != e['original_sha256']:
            if kept is None:
                os.remove(path)
                print('removed', path)
            else:
                data = modfiles.read(kept)
                if data is None or hashlib.sha256(data).hexdigest() != e['original_sha256']:
                    print('the kept original is missing or changed: left as it is:', path)
                    continue
                stamp = e.get('mtime_ns', os.stat(kept).st_mtime_ns)
                try:
                    modfiles.atomic_write(path, data, mtime_ns=stamp, expect=now)
                except modfiles.ChangedMeanwhile:
                    print('changed by someone else during restore: left as it is:', path, 'original kept at', kept)
                    continue
                if _sha(path) != e['original_sha256']:
                    raise OSError(f'{path}: restored digest mismatch')
                print('restored', path, 'byte for byte')
            if now != e['payload_sha256'] and now in (e.get('plugin_sha256'), e.get('previous_plugin_sha256')):
                print('recognized the plugin write to CommandHintShown')
        elif now is not None and now == e.get('merged_sha256'):
            pass   # a restore cut off after it wrote the merged ini
        elif now != e['original_sha256'] and (merged := _merge(path, kept, e)) is not None:
            e['merged_sha256'] = hashlib.sha256(merged[1]).hexdigest()
            _write_manifest(game, entries)   # before the write: a replay knows the file as done
            try:
                modfiles.atomic_write(path, merged[1], expect=now,
                                      **({'mtime_ns': e['mtime_ns']} if merged[1] == merged[0] and e.get('mtime_ns') else {}))
            except modfiles.ChangedMeanwhile:
                print('changed by someone else during restore: left as it is:', path, 'original kept at', kept)
                continue
            print('restored', path, 'with the settings the game saved during the run, without the test\'s')
        elif now != e['original_sha256']:
            print('changed by someone else during the run: left as it is:', path,
                  f'(its original kept at {kept})' if kept else '')
            continue
        elif kept:
            # The payload may have been byte-identical to the original.
            stamp = e.get('mtime_ns')
            if stamp is None and _sha(kept) == e['original_sha256']:
                stamp = os.stat(kept).st_mtime_ns
            if stamp is not None:
                stat = os.stat(path)
                if stat.st_mtime_ns != stamp:
                    os.utime(path, ns=(stat.st_atime_ns, stamp))
        _unmake(game, e)
        e['restored'] = True
    # Commit before deleting originals. A replay must still verify the destination at deletion time.
    if any(e.get('restored') is True for e in entries):
        _write_manifest(game, entries)
    left = []
    for e in entries:
        if e.get('restored') is not True:
            left.append(e)
        elif e['kept']:
            kept = os.path.join(placed_dir(game), e['kept'])
            if os.path.exists(kept):
                path = os.path.join(game, 'Mods', e['dest'])
                if _sha(kept) != e['original_sha256'] or _sha(path) not in (e['original_sha256'], e.get('merged_sha256', e['original_sha256'])):
                    print('backup or destination differs from the original:', path, 'backup kept at', kept)
                    left.append(e)
                    continue
                os.remove(kept)
    _write_manifest(game, left)
    for name in ('manifest.json.tmp', 'manifest.json.tmp-edf6'):
        tmp = os.path.join(placed_dir(game), name)
        if os.path.exists(tmp):
            os.remove(tmp)
    stray = []
    for name in unrecorded_placed(game, left):
        # Only a .part precedes the target swap for certain: it must become a .bak before
        # publication. An unlisted .bak may be the only original after a lost manifest.
        parent, leaf = os.path.split(name)
        if parent == 'originals' and re.fullmatch(rf'{re.escape(NAME)}\.[0-9a-fA-F]{{32}}\.part', leaf):
            os.remove(os.path.join(placed_dir(game), name))
        else:
            stray.append(name)
    _remove_empty_placement_dirs(game)
    for name in stray:
        hint = f'possible original: Mods/{name.replace("__", "/")}' if not os.path.dirname(name) else 'unknown destination'
        print('!!! not in the manifest, left as it is:', os.path.join(placed_dir(game), name),
              f'({hint}, check by hand before restoring again)')
    if os.path.isfile(os.path.join(plugins(game), NAME + '.session.json')):
        uninstall(game)
    return not left and not stray


def anything_left(game: str, profile: str = 'Mods') -> bool:
    """A placement directory or owned autopilot session, even in an unmounted profile."""
    directory = os.path.join(game, profile, 'Plugins')
    return (os.path.lexists(os.path.join(directory, NAME + '.placed')) or
            os.path.isfile(os.path.join(directory, NAME + '.session.json')))


def restore(game: str) -> bool:
    require_closed()
    current, other = anything_left(game), anything_left(game, modfiles.AF_DIR)
    if current and other:
        print('both profiles have unfinished tests, neither touched:', plugins(game),
              os.path.join(game, modfiles.AF_DIR, 'Plugins'))
        return False
    if other:
        with test_mount(game):
            return anything_left(game) and restore_placed(game)
    if not restore_placed(game):
        return False
    import allforces_launch
    if allforces_launch.abandoned(game):    # the owner's own Mods comes back too
        allforces_launch.unmount(game)
        print('unmounted what a test cut off had left mounted')
    return True


def unrecorded_placed(game: str, entries: list[dict]) -> list[str]:
    """The files in placed_dir that `entries` (its manifest) do not account for: manifest.json and the kept originals
    are; anything else (an older drive.py's backups had no manifest) is an original nobody knows where to put back."""
    try:
        names = os.listdir(placed_dir(game))
    except FileNotFoundError:
        return []
    known = {'manifest.json'} | {e['kept'] for e in entries if e['kept']}
    originals = os.path.join(placed_dir(game), 'originals')
    if os.path.isdir(originals):
        names.remove('originals')
        names.extend(os.path.join('originals', name) for name in os.listdir(originals))
    return sorted(n for n in names if n not in known)


def ini_with(game: str, settings: tuple[str, ...]) -> bytes:
    """EDF6VehicleCrew.ini with `KEY=VALUE` settings set in [VehicleCrew] (tools/support_config.put), its encoding kept."""
    with open(os.path.join(plugins(game), 'EDF6VehicleCrew.ini'), 'rb') as f:
        return edit_ini(f.read(), settings)


def ini_text_with(raw: bytes, settings: tuple[str, ...]) -> bytes:
    """Preview an overlay on raw bytes, including the default mode for live and coverage runs."""
    # These drivers compare the predicted launch bytes with the file on disk before accepting a sample or edit.
    coverage = os.environ.get('EDF6_RENDER_COVERAGE', '') not in ('', '0')
    if 'LivePerf=1' in settings or (coverage and 'StreamWorldProps=1' in settings):
        settings = records.with_mode(settings, records.mode_of(None, settings))
    return edit_ini(raw, settings)


# What the plugin writes into its ini by itself once (npcai.cpp, the first mission of a new installation): written before,
# or the file a run placed no longer holds what it placed and is taken for somebody else's.
SELF_WRITTEN = ('CommandHintShown=1',)


def edit_ini(raw: bytes, settings: tuple[str, ...]) -> bytes:
    """The given settings applied to an ini's bytes, over SELF_WRITTEN's."""
    import support_config
    bom = raw.startswith(b'\xef\xbb\xbf')
    text = raw[3 if bom else 0:].decode('utf-8')
    for setting in (*SELF_WRITTEN, *settings):
        key, _, value = setting.partition('=')
        text = support_config.put(text, key.strip(), value.strip())
    return (b'\xef\xbb\xbf' if bom else b'') + text.encode('utf-8')


# The game below normal priority (the user, 2026-11-28: 「测试 ... 还会把我的电脑弄得很卡」): a bench of thousands of
# enemies keeps every core busy, the desktop and the editor take them back whenever they want them. On an idle machine
# the game's throughput is the same; a run's A/B halves alternate in one launch (perfrun's stay legs), so both see the
# same machine. --normal-priority (perfrun.py, bigworld_run.py, drive.py) has the game normal. This holds only with this machine's offline work
# (check.py, selftest, build.cmd) really idle and off the game's cores (pylib/checklock.py gentle): a check that only
# claimed idle priority ran normal beside it and starved it (2026-12-01, live run 4); and the driver's
# THREAD_PRIORITY_IDLE workers in the game are at priority 1 whatever this class is, so raising it would not feed them.
BELOW_NORMAL = True


CLASSES = {0x4000: 'below normal', 0x20: 'normal', 0x40: 'idle', 0x8000: 'above normal', 0x80: 'high', 0x100: 'realtime'}
priority = ''   # what the game last started was found at, read back from it (a run's result says it)


def wanted_class() -> int:
    """The game's priority class: below normal, or by --normal-priority (EDF6_NORMAL_PRIORITY: a laptop nobody uses,
    tools/remote_live_agent.py) normal, never above it."""
    return 0x4000 if BELOW_NORMAL and not os.environ.get('EDF6_NORMAL_PRIORITY') else 0x20


def set_priority(started: gamelaunch.Game) -> str:
    """Set priority on the pinned process only."""
    k = ctypes.WinDLL('kernel32', use_last_error=True)
    k.SetPriorityClass.argtypes = [wt.HANDLE, wt.DWORD]
    k.GetPriorityClass.argtypes = [wt.HANDLE]
    set_ = k.SetPriorityClass(started.handle, wanted_class())
    why = '' if set_ else f' (setting {CLASSES[wanted_class()]} refused, error {ctypes.get_last_error()})'
    return CLASSES.get(k.GetPriorityClass(started.handle), 'unknown') + why


def launch(game: str) -> gamelaunch.Game:
    """The game started straight from its folder (pylib/gamelaunch.py: LaunchGame.exe as Steam starts it, never
    steam://, so no Steam dialog can hold it), its window off screen as soon as it shows and the foreground given
    back. gamelaunch.LaunchFailed, said at once, when it cannot start; what it started is closed again."""
    require_closed()
    before = user32.GetForegroundWindow()

    def off_screen(hwnd: int) -> None:
        hide(hwnd)
        user32.SetForegroundWindow(before)
    token = run_token(game)
    if modfiles.read(os.path.join(plugins(game), NAME + '.run')) != token.encode('ascii'):
        raise RuntimeError('autopilot run token does not match the installed session')
    why = live_place.refusal()
    if why:
        raise gamelaunch.LaunchFailed(why)
    started = gamelaunch.launch(game, on_window=off_screen, env_extra={'EDF6_AUTOPILOT_RUN': token})
    global priority
    priority = set_priority(started)
    print(f'EDF6.exe {started.pid} at {priority} priority')
    print('window', hex(started.hwnd), f'{where(started.hwnd)} (EDF6.exe {started.pid}, started by {gamelaunch.LAUNCHER})')
    return started


class RunEnded(RuntimeError):
    """A write into the game folder refused: the run's end began (Gate)."""


class Gate:
    """The game folder's writes by run's `during` thread (tools/perfrun.py's legs: the `next` commands, the keys, the
    range's files) against the run's own end, one lock for both. The run's end goes OPEN -> QUITTING (its `quit`
    written under the lock: no command, key press or file after it, so nothing overwrites the quit) -> CLOSED (before
    anything is put back: no write at all, a key's release included, so nothing is left behind once restore_placed /
    uninstall ran). A writer checks and writes under the lock (writing), so a write is either wholly before the end
    began or never happens."""
    OPEN, QUITTING, CLOSED = 0, 1, 2

    def __init__(self) -> None:
        self.lock = threading.Lock()
        self.state = Gate.OPEN
        self.quit_sent = False
        self.started: gamelaunch.Game | None = None

    def end(self, state: int, then: Callable[[], bool | None] | None = None) -> None:
        """Block writers even when quit fails. Only a successful callback consumes the command."""
        with self.lock:
            self.state = max(self.state, state)
            if self.state == state == Gate.QUITTING and not self.quit_sent and then is not None:
                self.quit_sent = then() is not False

    @contextlib.contextmanager
    def writing(self, release: bool = False):  # noqa: ANN201 - a context manager holding the lock
        """The lock held for one write: RunEnded once the end began (a key's release: once CLOSED only)."""
        with self.lock:
            if (self.state >= (Gate.CLOSED if release else Gate.QUITTING)
                    or (self.started is not None and not self.started.alive())):
                raise RunEnded('the run ended first: nothing written into the game folder')
            yield


def replace_open(src: str, dst: str) -> None:
    """`src` renamed over `dst` atomically while the autopilot may hold `dst` open: its keys poll reads it with
    FILE_SHARE_DELETE, which os.replace (MoveFileEx) still refuses (WinError 5, 2026-11-26), but a POSIX-semantics
    rename (FileRenameInfoEx) takes: the reader keeps the old file until it closes it."""
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateFileW.restype = wt.HANDLE
    kernel.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE]
    kernel.SetFileInformationByHandle.argtypes = [wt.HANDLE, ctypes.c_int, wt.LPVOID, wt.DWORD]
    kernel.CloseHandle.argtypes = [wt.HANDLE]
    target = os.path.normpath(os.path.abspath(dst))
    # DELETE access, every share mode, OPEN_EXISTING
    handle = kernel.CreateFileW(os.path.abspath(src), 0x00010000, 7, None, 3, 0, None)
    if handle in (None, wt.HANDLE(-1).value):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        # FILE_RENAME_INFO with the name as WCHARs (a c_char array would stop at the UTF-16's first zero byte)
        class RenameInfo(ctypes.Structure):
            _fields_ = [('flags', wt.DWORD), ('root', wt.HANDLE), ('length', wt.DWORD),
                        ('name', ctypes.c_wchar * (len(target) + 1))]
        info = RenameInfo(0x1 | 0x2, None, 2 * len(target), target)   # REPLACE_IF_EXISTS | POSIX_SEMANTICS
        if not kernel.SetFileInformationByHandle(handle, 22, ctypes.byref(info), ctypes.sizeof(info)):   # FileRenameInfoEx
            raise ctypes.WinError(ctypes.get_last_error())
    finally:
        kernel.CloseHandle(handle)


def move_pointer(game: str, dx: int, dy: int, gate: Gate | None = None) -> None:
    """Move only the background game's virtual cursor once, without a desktop input event."""
    if not (-2048 <= dx < 2048 and -2048 <= dy < 2048):
        raise ValueError('virtual cursor delta exceeds signed 12-bit range')
    key(game, f'{0x2800 + dx:x}+{0x3800 + dy:x}', 200, gate)


def key(game: str, spec: str, ms: int, gate: Gate | None = None) -> None:
    """Holds `spec` `ms` ms (the autopilot's keys file). With `gate` (a run's `during`): pressed only before the run's
    end began, released unless everything is already being put back (then uninstall removes the keys file)."""
    codes = [KEYS[k.lower()] if k.lower() in KEYS else int(k, 16) for k in spec.split('+')]
    if not os.path.isfile(os.path.join(plugins(game), NAME + '.session.json')) or not game_pids():
        # A keys file written with no session would be left behind and block the next install.
        raise RuntimeError('no autopilot session with the game running: no keys written')
    token = run_token(game)
    path = os.path.join(plugins(game), NAME + '.keys')
    def write(text: str) -> None:
        with open(path + '.tmp', 'w') as f:
            f.write(token + ' ' + text if text else token)
        replace_open(path + '.tmp', path)
    def release() -> None:
        if gate is None:
            write('')
            return
        try:
            with gate.writing(release=True):
                write('')
        except RunEnded:
            return   # CLOSED: the files are being put back (uninstall removes the keys file); nothing written now
    if gate is None:
        write(' '.join(f'{c:02x}' for c in codes))
    else:
        with gate.writing():
            write(' '.join(f'{c:02x}' for c in codes))
    try:
        time.sleep(ms / 1000)
    finally:
        release()
    time.sleep(0.15)


def shot(out: str, hwnd: int | None = None, *, native: bool = False) -> None:
    hwnd = hwnd or game_window()
    assert hwnd, 'no game window'
    img = capture(hwnd)
    size = img.size
    if not native:
        img.thumbnail((1280, 720))
    img.save(out)
    print('saved', out, f'{img.size[0]}x{img.size[1]}', 'from', f'{size[0]}x{size[1]}')


def capture(hwnd: int):  # noqa: ANN201 - PIL.Image
    """The window's client as PrintWindow renders it (never the screen: covered or off screen is fine)."""
    from PIL import Image
    rect = wt.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rect))
    w, h = rect.right, rect.bottom
    if not w or not h:
        raise RuntimeError('window has no client area')
    hdc = user32.GetDC(hwnd)
    mem = bmp = previous = None
    try:
        if not hdc:
            raise ctypes.WinError(ctypes.get_last_error())
        mem = gdi32.CreateCompatibleDC(hdc)
        bmp = gdi32.CreateCompatibleBitmap(hdc, w, h)
        if not mem or not bmp:
            raise RuntimeError('could not allocate window capture bitmap')
        previous = gdi32.SelectObject(mem, bmp)
        if not previous or previous == ctypes.c_void_p(-1).value:
            previous = None
            raise RuntimeError('could not select window capture bitmap')
        if not user32.PrintWindow(hwnd, mem, 3):
            raise RuntimeError('PrintWindow failed')
        # GetDIBits requires a bitmap that is not currently selected into a DC.
        gdi32.SelectObject(mem, previous)
        previous = None
        buf = ctypes.create_string_buffer(w * h * 4)

        class Header(ctypes.Structure):
            _fields_ = [('size', wt.DWORD), ('w', wt.LONG), ('h', wt.LONG), ('planes', wt.WORD), ('bits', wt.WORD),
                        ('comp', wt.DWORD), ('img', wt.DWORD), ('x', wt.LONG), ('y', wt.LONG), ('used', wt.DWORD),
                        ('imp', wt.DWORD)]
        hdr = Header(ctypes.sizeof(Header), w, -h, 1, 32, 0, 0, 0, 0, 0, 0)
        if gdi32.GetDIBits(mem, bmp, 0, h, buf, ctypes.byref(hdr), 0) != h:
            raise RuntimeError('GetDIBits did not return the complete image')
        return Image.frombuffer('RGBA', (w, h), buf, 'raw', 'BGRA', 0, 1).convert('RGB')
    finally:
        if previous:
            gdi32.SelectObject(mem, previous)
        if bmp:
            gdi32.DeleteObject(bmp)
        if mem:
            gdi32.DeleteDC(mem)
        if hdc:
            user32.ReleaseDC(hwnd, hdc)


def command(game: str, text: str, gate: Gate | None = None) -> None:
    """Hands the plugin one command (<dll>.cmd, cleared by it once run). With `gate` (a run's `during`): only before
    the run's end began (RunEnded otherwise), checked and written under its lock."""
    if gate is not None:
        with gate.writing():
            command(game, text)
        return
    token = run_token(game)
    path = os.path.join(plugins(game), NAME + '.cmd')
    with open(path + '.tmp', 'w') as f:
        f.write('\n'.join(f'{token} {line}' for line in text.splitlines() if line))
    # The plugin's poll holds the command file open (FILE_SHARE_DELETE) as the keys file's: os.replace refuses it
    # then (WinError 5, PR #364), the POSIX rename takes and the poll reads the new file the next time.
    replace_open(path + '.tmp', path)


def quit_game(game: str, started: gamelaunch.Game | None) -> bool:
    active = game_pids()
    pid = started.pid if started else None
    if not started or not started.alive() or active != [pid]:
        print(f'quit not sent: launched pid={pid}, running={active}')
        return False
    command(game, 'quit')
    return True


def mem(game: str, n: int) -> None:
    with open(os.path.join(plugins(game), NAME + '.log'), encoding='utf-8', errors='replace') as f:
        rows = f.read().splitlines()
    for row in rows[-n:]:
        print(row)


def rows(game: str) -> list[str]:
    try:
        with open(os.path.join(plugins(game), NAME + '.log'), encoding='utf-8', errors='replace') as f:
            return f.read().splitlines()
    except OSError:
        return []


def wait_for(game: str, text: str, seconds: float, started: gamelaunch.Game) -> bool:
    """TEXT in the autopilot's log within SECONDS; False at once when the game exits or shows a message box (its
    text printed: an error the run would otherwise only time out on)."""
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        for row in rows(game):
            if any(reason in row for reason in ENTRY_FAILED):
                print('mission entry failed:', row.strip())
                return False
            if text in row:
                return True
        if not started.alive():
            return False
        boxes = [w for w in gamelaunch.windows({started.pid}) if w[2] == gamelaunch.DIALOG_CLASS]
        if boxes:
            print('the game shows a message box:', ' | '.join(gamelaunch.dialog_text(w[0]) for w in boxes))
            return False
        time.sleep(1)
    return False


def _finish_late_exit(started: gamelaunch.Game, allowance: int = 90) -> bool:
    """Keep our lease during a slow, already requested exit. Never send another input.

    This only protects cleanup. The observation still fails its original deadline.
    A different or additional process can't be assumed to belong to this run.
    """
    for second in range(allowance + 1):
        active = game_pids()
        if not active:
            print(f'late shutdown completed after {second} more seconds, keeping timeout verdict')
            return True
        if not started.alive() or active != [started.pid] or second == allowance:
            return False
        time.sleep(1)
    return False


def commit_of(row: str) -> float:
    return float(row.split('commit ')[1].split(' MB')[0])


def _collect_calls(directory: str, before: set[str], out: str) -> list[str]:
    try:
        if game_pids():
            print('D3D11 calls: game still running, records left in the game directory')
            return []
        files = records.collect(directory, before, out)
        if files:
            print(records.summary(files, out))
            return files
        else:
            print('D3D11 calls: no record (the DLL under test has no D3DCalls, or the attach failed: see the log)')
    except Exception as e:
        print(f'D3D11 calls: collection failed: {e!r}')
    return []


def run(game: str, mission: str, difficulty: int, seconds: int, keep: str | None, *,
        extra: tuple[str, ...] = (), loadout: str | None = None, shots: str | None = None,
        keys: tuple[tuple[str, float, int], ...] = (), place: tuple[str, ...] = (), ini: tuple[str, ...] = (),
        calls: int | None = None, calls_out: str | None = None, calls_upload: bool | None = None,
        hq: bool = False, every: float = 15.0, during: Callable[[], None] | None = None,
        quit_wait: int = 90, cycle: tuple[int, float, bool] | tuple[int, float, bool, bool] | None = None, gate: Gate | None = None,
        probe_dll: str | None = None, nudge: bool = True, audible: bool = False, native_shots: bool = False) -> int:
    """`during`: called on a thread of its own once the mission has started (tools/perfrun.py samples the game there);
    the run quits as soon as it returns, SECONDS then only the longest stay. `gate`: what `during` writes into the game
    folder goes through it (command / key with gate=, the range's files under gate.writing()): the run's `quit` ends it
    (QUITTING), and before anything is put back it is CLOSED, so `during` (a daemon thread, never joined: it may be
    waiting on a sampler) cannot overwrite the quit nor leave a file behind after the restore.
    `cycle` (N, STAY, REBOOT): the plugin's `cycle` command handed with the mission; the run quits once it logs
    CYCLE done, and fails when SECONDS pass first or the cycle failed.
    `audible`: the game plays its sound; otherwise it is muted and the run fails unless it was silent throughout.
    Everything placed is put back at the end (restore_placed); non-zero too when anything is left (the game still
    running, or restore_placed left a file), which placed_dir on disk then records for `drive.py restore`."""
    try:
        row, _ = mission_target(game, mission)
    except ValueError:
        print(f'Unknown mission or invalid row: {mission}')
        return 1
    if row < 0:
        print(f'Invalid negative mission row: {mission}')
        return 1
    put_back, silent = [False], [False]
    mode = records.mode_of(calls, ini)
    directory = plugins(game)
    # A run that places its own ini decides everything in it: a second placement of the same file is refused.
    own_ini = any(item.partition('=')[2].replace('\\', '/').lower() == 'plugins/edf6vehiclecrew.ini' for item in place)
    if own_ini or not os.path.isfile(os.path.join(directory, 'EDF6VehicleCrew.ini')):
        if mode:
            print(f'D3D11 calls: {"the run places its own" if own_ini else "no"} EDF6VehicleCrew.ini, not recorded')
            mode = 0
            ini = tuple(s for s in ini if records.ini_value((s,)) is None)
    else:
        if mode:
            try:
                before = records.existing(directory)
            except OSError as e:
                # Without the pre-launch snapshot we cannot safely identify this run's files.
                print(f'D3D11 calls: snapshot failed: {e!r}')
                mode = 0
                ini = tuple(s for s in ini if records.ini_value((s,)) is None)
        ini = records.with_mode(ini, mode)
    try:
        rc = _session(game, mission, difficulty, seconds, keep, put_back, silent, extra=extra, loadout=loadout, shots=shots,
                      keys=keys, place=place, ini=ini, hq=hq, every=every, during=during, quit_wait=quit_wait, cycle=cycle,
                      gate=gate or Gate(), probe_dll=probe_dll, nudge=nudge, audible=audible, native_shots=native_shots)
    finally:
        if mode:
            files = _collect_calls(directory, before, calls_out or os.path.join(ROOT, 'tmp', 'd3d-calls'))
            if calls_upload is None:
                calls_upload = os.environ.get('EDF6_D3D_CALLS_UPLOAD') != '0'
            if files and put_back[0] and calls_upload:
                import testhub
                testhub.submit_calls(files)
    return rc if put_back[0] and silent[0] else rc or 1


def _session(game: str, mission: str, difficulty: int, seconds: int, keep: str | None, put_back: list[bool],
             silent: list[bool], *, extra: tuple[str, ...], loadout: str | None, shots: str | None, keys: tuple[tuple[str, float, int], ...],
             place: tuple[str, ...], ini: tuple[str, ...], hq: bool, every: float,
             during: Callable[[], None] | None, quit_wait: int, cycle: tuple[int, float, bool] | tuple[int, float, bool, bool] | None,
             gate: Gate, probe_dll: str | None = None, nudge: bool = True, audible: bool = False, native_shots: bool = False) -> int:
    """run's launch and stay; put_back[0] set once everything placed is put back, silent[0] when the run was silent (or
    asked to be audible), both in its finally."""
    install(game, probe_dll, audible=audible)
    watch = DesktopWatch().start()
    try:
        if loadout:
            place_loadout(game, loadout)
        for item in place:
            source, _, dest = item.partition('=')
            with open(source, 'rb') as f:
                place_file(game, dest, f.read())
        if ini:
            place_file(game, 'Plugins/EDF6VehicleCrew.ini', ini_with(game, ini))
        campaign_check = any(x in extra for x in ('probe campaign', 'probe campaignair', 'probe campaignloss', 'probe campaignbay')) and hq
        campaign_reload = 'probe campaignreload' in extra and hq
        if campaign_check or campaign_reload:
            before_campaign = len(crew_rows(game))
        commands = [cmd for cmd in extra if cmd != 'probe campaignlosscheck']
        command(game, '\n'.join([f'mission {mission} {difficulty}' + (' hq' if hq else ''), *commands,
                                 *([cycle_command(*cycle)] if cycle else [])]))
        try:
            started = launch(game)
            gate.started = started
        except gamelaunch.LaunchFailed as e:
            print('the game did not start:', e)
            return 1
        if not wait_for(game, ' SCRIPT HQMain stays:' if hq else ' SCRIPT HQMain -> PlayMission_Offline:', 240, started):
            print('the HQ menu never came (see the log)' if hq else 'the mission never started (see the log)')
            # The game this run started (a message box up, e.g. 7_0 "a file is missing", or stuck loading): closed
            # again, so what was placed is put back below instead of staying behind a game nobody plays.
            if isinstance(started, gamelaunch.Game):
                gamelaunch.abandon(game, started, None)
            return 1
        if not started or not started.alive():
            print('the launched game is no longer running')
            return 1
        print('the HQ menu shown' if hq else 'mission started', '; staying', seconds, 's')
        start = time.time()
        end = start + seconds
        next_shot = start + every
        # Remote measurements must leave the laptop owner's real pointer alone.
        nudge_at = start + min(20, seconds / 2) if nudge and not os.environ.get('EDF6_LIVE_HERE') else 0
        pending = sorted(keys, key=lambda k: k[1])
        worker = threading.Thread(target=during, daemon=True) if during else None
        if worker:
            worker.start()
        cycled: str | None = None   # with `cycle`: how it ended (done / failed), None while it runs
        next_look = start
        while (now := time.time()) < end and not (worker and not worker.is_alive()):
            if cycle and now >= next_look:
                cycled = cycle_outcome(rows(game))
                if cycled:
                    break
                next_look = now + 2
            if not started.alive():
                print('the game exited before the observation period ended')
                return 1
            if nudge_at and now >= nudge_at:
                print('real mouse check:', watch.nudge())
                nudge_at = 0
            if shots and now >= next_shot:
                os.makedirs(shots, exist_ok=True)
                try:
                    shot(os.path.join(shots, f'{now - start:06.1f}s.png'), started.hwnd, native=native_shots)
                except (RuntimeError, AssertionError) as e:
                    print('no picture:', e)
                next_shot += every
            while pending and now >= start + pending[0][1]:
                spec, at, ms = pending.pop(0)
                hold_keys(game, spec, ms, shots, f'{int(at):04d}s-{spec.replace("+", "_")}', gate)
            time.sleep(min(1.0, every / 2))
        if not started.alive():
            print('the game exited before quit was requested')
            return 1
        if cycle:
            log = rows(game)
            cycled = cycled or cycle_outcome(log)
            print(cycle_report(log, cycle[0], cycled))
        # under the gate's lock: no `next` / key / range file of `during` after it (nothing overwrites the quit)
        quit_started = time.monotonic()
        gate.end(Gate.QUITTING, lambda: quit_game(game, started))
        for _ in range(quit_wait):   # (a game at a few fps takes minutes to leave a mission)
            if not started.alive():
                break
            time.sleep(1)
        print(f'quit observation {time.monotonic() - quit_started:.2f} s, process alive={started.alive()}', flush=True)
        log = rows(game)
        mem_rows = [r for r in log if ' MEM ' in r]
        start = next((r for r in log if 'MEM mission start' in r), None)
        peak = max((commit_of(r) for r in mem_rows), default=0.0)
        peak_rows = [r for r in mem_rows if '(peak ' in r]
        reported_peak = max((float(r.split('(peak ')[1].split(')')[0]) for r in peak_rows), default=0.0)
        print('at the mission start:', start)
        print(f'commit peak sampled {peak:.0f} MB, process peak commit {reported_peak:.0f} MB')
        print('last:', mem_rows[-1] if mem_rows else None)
        if started.alive():
            print(f'the game did not exit in {quit_wait} s', flush=True)
            if not _finish_late_exit(started):
                print('game left running, no further commands or file changes')
            return 1
        if campaign_check or campaign_reload:
            events = [line for line in crew_rows(game)[before_campaign:] if ' CAMPAIGN ' in line or 'campaign sortie' in line]
            for line in events:
                print(line)
            expected = ('CAMPAIGN restart PASS',) if campaign_reload else (
                'probe PASS', 'map mission=2 ', 'map mission=4 ', 'map mission=6 ', 'CAMPAIGN battle 6 ', 'CAMPAIGN settled 6 win=0')
            if 'probe campaignbay' in extra:
                expected = ('probe PASS', 'map mission=2 ', 'CAMPAIGN battle 2 ', 'CAMPAIGN Odaiba drone group ',
                            'CAMPAIGN settled 2 win=0')
            if campaign_reload and 'probe campaignlosscheck' in extra:
                expected += ('CAMPAIGN wipeout persisted SOS=2',)
            if 'probe campaignloss' in extra:
                expected += ('field final unit=0 alive=0 ',)
            if campaign_check:
                ids = range(3, 6) if any(c in extra for c in ('probe campaignair', 'probe campaignbay')) else range(3)
                expected += tuple(f'field bound unit={unit} slot={slot} ' for unit in ids
                                  for slot in range((6, 4, 5, 4, 4, 5)[unit]))
                expected += tuple(f'crew seated unit={unit} slot={slot}' for unit in ids
                                  for slot in range((0, 4, 4, 4, 4, 5)[unit]))
            if not all(any(marker in line for line in events) for marker in expected):
                print('CAMPAIGN missing HQ, save, map or battle evidence')
                return 1
        return 0 if not cycle or cycled == 'done' else 1
    finally:
        # before anything is copied or put back: `during` writes nothing more (a write under way finishes first)
        gate.end(Gate.CLOSED)
        watch.stop()
        print(watch.report())
        fault = silence_fault(game)   # before the log is removed below
        silent[0] = fault is None
        print(f'AUDIO FAIL: {fault}' if fault else 'audio: audible, as asked' if audible else 'audio: silent throughout')
        try:
            if keep and os.path.exists(os.path.join(plugins(game), NAME + '.log')):
                shutil.copyfile(os.path.join(plugins(game), NAME + '.log'), keep)
                print('log kept at', keep)
        finally:
            if game_pids():
                print('!!! the game is still running: the autopilot and the placed files stay '
                      f'({placed_dir(game)}); python tests/autopilot/drive.py restore once the game is closed')
            elif restore_placed(game):
                put_back[0] = True
            else:
                print('!!! not everything placed is put back (said above): it stays recorded in '
                      f'{placed_dir(game)}; python tests/autopilot/drive.py restore once it is dealt with')


def crew_rows(game: str) -> list[str]:
    """EDF6VehicleCrew.log beside the plugins (the plugin under test's own log), [] when there is none."""
    try:
        with open(os.path.join(plugins(game), 'EDF6VehicleCrew.log'), encoding='utf-8', errors='replace') as f:
            return f.read().splitlines()
    except OSError:
        return []


def tour_during(game: str, missions: list[str], difficulty: int, count: int, stay: float, loadouts: list[bytes],
                gate: Gate, result: dict) -> Callable[[], None]:
    """run's `during` for --tour: the first mission runs when it starts; `count` times, after `stay` s, the loadout
    file rewritten to the next of `loadouts` (none: left as it is) and the next of `missions` asked with `next`, then
    waited for until it runs (at most 10 min a load). result['entered'] counts them, result['error'] says why it
    stopped early. The LOADTIME rows are printed once it ends (the last load's first 10 s logged first)."""
    def go() -> None:
        try:
            for k in range(1, count + 1):
                time.sleep(stay)
                if loadouts:
                    with gate.writing():
                        replace_placed(game, os.path.join('Plugins', LOADOUT), loadouts[k % len(loadouts)])
                mission = missions[(k - 1) % len(missions)]
                seen = len(rows(game))
                command(game, next_command(mission, difficulty), gate)
                end = time.time() + 600
                how = None
                while time.time() < end and not (how := entry_outcome(rows(game)[seen:], k)):
                    if gate.state != Gate.OPEN or not gate.started or not gate.started.alive():
                        result['error'] = f'the game or the run ended before load {k} ({mission}) ran'
                        return
                    time.sleep(1)
                if not how or how[0] == 'failed':
                    result['error'] = f'load {k} ({mission}): ' + (str(how[1]) if how else 'not running after 600 s')
                    return
                result['entered'] = k
                print(f'tour: load {k}/{count} ({mission}) runs', flush=True)
            time.sleep(min(stay, 12.0))   # the last load's first 10 s
        except RunEnded as e:
            result['error'] = str(e)
        finally:
            print('\n'.join(r for r in crew_rows(game) if ' LOADTIME ' in r), flush=True)
    return go


def cycle_command(count: int, stay: float, reboot: bool, retry: bool = False) -> str:
    """The plugin's `cycle` command (tests/autopilot/autopilot.cpp AskCycle)."""
    return f'cycle {count} {stay:g}' + (' reboot' if reboot else ' retry' if retry else '')


def next_command(mission: str, difficulty: int, reboot: bool = False) -> str:
    """The plugin's `next` command (tests/autopilot/autopilot.cpp AskNext): leave the mission running now and enter
    MISSION (a `mission` command's name: ROW, RM015, M001, range, ...) in the same launch."""
    return f'next {mission} {difficulty}' + (' reboot' if reboot else '')


def next_outcome(log: list[str], k: int) -> str | None:
    """How the launch's k-th `next` ended, from the autopilot log rows since it was handed: 'entered' (the plugin's
    "NEXT k entered" row: the new mission runs), 'failed' (refused, the pack's mode not entered, or the script went
    back to the title), None while it is on its way."""
    how = entry_outcome(log, k)
    return how and how[0]


# The plugin's rows once a mission runs (MissionMgr says so): "NEXT k entered" for the k-th `next`, "RUNNING" for the
# launch's first (the `running` command) -- what the game state holds then.
ENTERED = re.compile(r' (?:NEXT (\d+) entered|RUNNING): the mission runs '
                     r'\(row (-?\d+), difficulty (-?\d+), mode (-?\d+), content id (-?\d+)\)')
# The pack's mode made current (or already) on the way in (autopilot.cpp EnterRangeMode).
RANGE_MODE = re.compile(r' RANGE mode (-?\d+) \(content id (-?\d+)\) (?:made|already) current')
# The way in failed: refused, the pack's mode not entered (RANGE ... rows, then this; the menu stays, no mission
# comes), no game state, the script back at the title.
ENTRY_FAILED = (' MISSION refused', ' NEXT refused', ' RUNNING refused', ' CYCLE refused', ' CYCLE failed',
                " SCRIPT HQMain: the pack's mode not entered",
                ' SCRIPT HQMain: no game state')


def entry_outcome(log: list[str], k: int) -> tuple[str, dict | str] | None:
    """How the launch's k-th mission entry went (k 0: the first, its RUNNING row; k 1...: the k-th `next`), from the
    autopilot log rows since it was asked: ('entered', what the mission runs with: row, difficulty, mode, content and
    the mode the RANGE row before it made current, None without one), ('failed', the row saying so), None while it is
    on its way."""
    mode = None
    for row in log:
        m = RANGE_MODE.search(row)
        if m:
            mode = int(m[1])
            continue
        m = ENTERED.search(row)
        if m and (m[1] is None if k == 0 else m[1] == str(k)):
            return 'entered', {'row': int(m[2]), 'difficulty': int(m[3]), 'mode': int(m[4]), 'content': int(m[5]),
                               'range_mode': mode}
        if any(f in row for f in ENTRY_FAILED):
            return 'failed', row.strip()
    return None


def pack_content(game: str, key: str) -> int:
    """[VehicleCrew] `key` of the EDF6VehicleCrew.ini beside the plugins (the installer's TestRangeContent,
    EDF41Content, EDF5CampaignContent), as the autopilot reads it (ReadPackContent: GetPrivateProfileInt, 0 when absent
    or past 65535)."""
    try:
        with open(os.path.join(plugins(game), 'EDF6VehicleCrew.ini'), encoding='utf-8-sig', errors='replace') as f:
            lines = f.read().splitlines()
    except OSError:
        return 0
    section = ''
    for line in lines:
        s = line.strip()
        if s.startswith('[') and s.endswith(']'):
            section = s[1:-1].strip().lower()
        elif section == 'vehiclecrew' and '=' in s:
            name, _, value = s.partition('=')
            if name.strip().lower() == key.lower():
                m = re.match(r'\s*(\d+)', value)
                n = int(m[1]) if m else 0
                return n if n <= 65535 else 0
    return 0


def mission_target(game: str, mission: str) -> tuple[int, int]:
    """The row and the mode's content id a `mission` / `next` name enters (autopilot.cpp AskMission / AskNext):
    range row 0 (range:ROW row ROW: the PvP presets) of TestRangeContent's mode, edf41:ROW / edf41mp01:ROW / edf41mp02:ROW of EDF41Content (+1, +2),
    edf5:ROW of EDF5CampaignContent, a stock row (RM015 13, M001 1, a number) of the stock list (content id 0)."""
    low = mission.lower()
    if low == 'range' or low.startswith('range:'):
        return (int(mission[6:]) if low.startswith('range:') else 0), pack_content(game, 'TestRangeContent')
    for prefix, extra in (('edf41:', 0), ('edf41mp01:', 1), ('edf41mp02:', 2)):
        if low.startswith(prefix):
            first = pack_content(game, 'EDF41Content')
            return int(mission[len(prefix):]), first + extra if first > 0 else first
    if low.startswith('edf5:'):
        return int(mission[5:]), pack_content(game, 'EDF5CampaignContent')
    aliases = {'rm015': 13, 'm001': 1, 'rm034a': 62}
    return (aliases[low] if low in aliases else int(mission)), 0


def entry_mismatch(got: dict, row: int, difficulty: int, content: int) -> str | None:
    """Why the mission running is not the one asked (row, difficulty, the mode's content id, the mode the way in made
    current), None when it is."""
    bad = []
    if got['row'] != row:
        bad.append(f'row {got["row"]}, not {row}')
    if got['difficulty'] != difficulty:
        bad.append(f'difficulty {got["difficulty"]}, not {difficulty}')
    if got['content'] != content:
        bad.append(f'content id {got["content"]}, not {content}')
    if got['range_mode'] is not None and got['mode'] != got['range_mode']:
        bad.append(f'mode {got["mode"]}, not the {got["range_mode"]} made current on the way in')
    return '; '.join(bad) or None


def cycle_outcome(log: list[str]) -> str | None:
    """How the plugin's cycle ended, from its log: 'done', 'failed' (the script went back to the title, or the command
    was refused), None while it runs."""
    for row in log:
        if ' CYCLE done' in row:
            return 'done'
        if ' CYCLE failed' in row or ' CYCLE refused' in row:
            return 'failed'
    return None


def cycle_report(log: list[str], count: int, outcome: str | None) -> str:
    """One line on the cycle: how many times the mission was left and entered, and how it ended."""
    # Native RETRY jumps straight to a new mission and has no "left" callback.
    left = len({m[1] for r in log if (m := re.search(r' CYCLE (\d+)/\d+ (?:left|MissionMgr::End\(RETRY\))', r))})
    entered = sum(1 for r in log if re.search(r' CYCLE \d+/\d+ entered', r))
    how = {'done': 'done', 'failed': 'FAILED (see the CYCLE rows)'}.get(outcome or '', 'NOT finished in time')
    return f'cycle {how}: left {left} of {count}, entered {entered} (the first mission included)'


def hold_keys(game: str, spec: str, ms: int, shots: str | None, name: str, gate: Gate) -> None:
    """A scheduled key hold of `run`, with the window's picture just before, halfway through the hold (what the held
    input moves, while it is still held) and just after when pictures are kept."""
    def picture(when: str) -> None:
        if not shots or not gate.started or not gate.started.alive():
            return
        os.makedirs(shots, exist_ok=True)
        try:
            shot(os.path.join(shots, f'{name}-{when}.png'), gate.started.hwnd)
        except (RuntimeError, AssertionError) as e:
            print('no picture:', e)
    picture('before')
    print('holding', spec, 'for', ms, 'ms')
    during = threading.Timer(ms / 2000, picture, ('during',)) if shots else None
    if during:
        during.start()
    try:
        key(game, spec, ms, gate)
    finally:
        if during:
            during.join()
    picture('after')


def key_option(text: str) -> tuple[str, float, int]:
    """--key SPEC@SECONDS[:MS]: hold SPEC (as `key` takes it) SECONDS into the mission, for MS (default 1000)."""
    try:
        spec, when = text.split('@', 1)
        at, _, ms = when.partition(':')
        seconds, hold = float(at), int(ms) if ms else 1000
        # float() takes nan, inf and -5 too: a hold at no time (or never) is refused, not slept on
        if not spec or not math.isfinite(seconds) or seconds < 0 or hold <= 0:
            raise ValueError(text)
        return spec, seconds, hold
    except ValueError:
        raise SystemExit('--key wants SPEC@SECONDS[:MS], e.g. 57@25:5000') from None


def run_options(argv: list[str]) -> tuple[list[str], dict]:
    """`run`'s positional arguments and its options (--cmd TEXT and --key SPEC@SECONDS[:MS] repeatable,
    --loadout FILE, --shots DIR)."""
    args: list[str] = []
    extra: list[str] = []
    keys: list[tuple[str, float, int]] = []
    place: list[str] = []
    ini: list[str] = []
    options: dict = {'extra': (), 'loadout': None, 'shots': None, 'keys': (), 'place': (), 'ini': (), 'hq': False, 'every': 15.0,
                     'audible': False}
    cycle_count, cycle_stay, cycle_reboot = 0, 20.0, False
    cycle_retry = False
    tour: dict = {'missions': [], 'count': 20, 'stay': 20.0, 'loadouts': []}
    i = 0
    while i < len(argv):
        if argv[i] == '--no-calls-upload':
            options['calls_upload'] = False
            i += 1
            continue
        if argv[i] == '--cycle-retry':
            cycle_retry = True
            i += 1
            continue
        if argv[i] in ('--hq', '--audible', '--normal-priority', '--cycle-reboot', '--installed'):
            if argv[i] != '--cycle-reboot':
                options[argv[i][2:].replace('-', '_')] = True
            else:
                cycle_reboot = True
            i += 1
            continue
        if argv[i] in live_place.DRIVE_VALUE_OPTIONS:
            if i + 1 >= len(argv):
                raise SystemExit(argv[i] + ' needs a value')
            if argv[i] == '--cmd':
                extra.append(argv[i + 1])
            elif argv[i] == '--calls':
                options['calls'] = records.parse_mode(argv[i + 1])
            elif argv[i] == '--calls-out':
                options['calls_out'] = argv[i + 1]
            elif argv[i] == '--key':
                keys.append(key_option(argv[i + 1]))
            elif argv[i] == '--place':
                if '=' not in argv[i + 1]:
                    raise SystemExit('--place wants SOURCE=DEST (DEST under Mods, e.g. Plugins/EDF6VehicleCrew.dll)')
                place.append(argv[i + 1])
            elif argv[i] == '--every':
                options['every'] = float(argv[i + 1])
                if not options['every'] > 0:
                    raise SystemExit('--every wants a number of seconds over 0')
            elif argv[i] == '--ini':
                if '=' not in argv[i + 1]:
                    raise SystemExit('--ini wants KEY=VALUE')
                ini.append(argv[i + 1])
            elif argv[i] == '--cycle':
                try:
                    cycle_count = int(argv[i + 1])
                except ValueError:
                    cycle_count = 0
                if not 1 <= cycle_count <= 10000:
                    raise SystemExit('--cycle wants a count from 1 to 10000')
            elif argv[i] == '--tour':
                tour['missions'] = [m for m in argv[i + 1].split(',') if m]
            elif argv[i] == '--tour-count':
                try:
                    tour['count'] = int(argv[i + 1])
                except ValueError:
                    tour['count'] = 0
                if not 1 <= tour['count'] <= 1000:
                    raise SystemExit('--tour-count wants a count from 1 to 1000')
            elif argv[i] == '--tour-stay':
                try:
                    tour['stay'] = float(argv[i + 1])
                except ValueError:
                    tour['stay'] = 0.0
                if not 1 <= tour['stay'] <= 3600:
                    raise SystemExit('--tour-stay wants seconds from 1 to 3600')
            elif argv[i] == '--tour-loadouts':
                tour['loadouts'] = [f for f in argv[i + 1].split(',') if f]
                for f in tour['loadouts']:
                    if not os.path.isfile(f):
                        raise SystemExit(f'--tour-loadouts: no file {f}')
            elif argv[i] == '--cycle-stay':
                try:
                    cycle_stay = float(argv[i + 1])
                except ValueError:
                    cycle_stay = 0.0
                if not 1 <= cycle_stay <= 3600:
                    raise SystemExit('--cycle-stay wants seconds from 1 to 3600')
            else:
                options[argv[i][2:]] = argv[i + 1]
            i += 2
        else:
            args.append(argv[i])
            i += 1
    options['extra'] = tuple(extra)
    options['keys'] = tuple(keys)
    options['place'] = tuple(place)
    options['ini'] = tuple(ini)
    if cycle_retry and (cycle_reboot or not cycle_count):
        raise SystemExit('--cycle-retry requires --cycle N without --cycle-reboot')
    if (cycle_stay != 20.0 or cycle_reboot) and not cycle_count:
        raise SystemExit('--cycle-stay / --cycle-reboot go with --cycle N')
    if cycle_count and options['hq']:
        raise SystemExit('--cycle leaves a mission: not with --hq')
    if cycle_count:
        options['cycle'] = (cycle_count, cycle_stay, cycle_reboot) + ((True,) if cycle_retry else ())
    if (tour['loadouts'] or tour['count'] != 20 or tour['stay'] != 20.0) and not tour['missions']:
        raise SystemExit('--tour-count / --tour-stay / --tour-loadouts go with --tour M1,M2,...')
    if tour['missions']:
        if cycle_count or options['hq']:
            raise SystemExit('--tour enters other missions: not with --cycle or --hq')
        if tour['loadouts'] and options['loadout']:
            raise SystemExit('--tour-loadouts sets the loadout: not with --loadout')
        if tour['loadouts']:
            options['loadout'] = tour['loadouts'][0]
        options['tour'] = tour
    return args, options


# What touches the game folder or the running game: done holding the machine's game lease (pylib/gamelease.py), so
# two sessions never install over / drive each other's run. `mem` and `shot` only read.
LEASED = ('install', 'uninstall', 'restore', 'launch', 'hide', 'key', 'cmd', 'run')


def wants_help(argv: list[str]) -> bool:
    """-h / --help anywhere (`run --help` too): the usage only, nothing installed or launched."""
    return any(a in ('-h', '--help', 'help') for a in argv[:1]) or any(a in ('-h', '--help') for a in argv[1:])


def main(argv: list[str]) -> int:
    if wants_help(argv):
        print(__doc__)
        return 0
    cmd = argv[0] if argv else ''
    if cmd not in LEASED:
        return command_main(argv)
    with gamelease.lease(gamedir.find_or_dev(), 'drive.py ' + ' '.join(argv)):
        return command_main(argv)


def require_this_build(game: str, place: tuple[str, ...], installed: bool) -> None:
    """Check the profile that will actually be loaded, before installing the autopilot or changing its files."""
    issues = []
    for name in live_place.unplaced_plugins(place, installed):
        current = _sha(os.path.join(plugins(game), name))
        on_disk = current[:12] if current else 'missing'
        if installed:
            print(f'testing the installed {name} {on_disk}')
            continue
        source = 'build/Mods/Plugins/' + name
        expected = _sha(os.path.join(ROOT, source))
        if expected is None:
            issues.append(f'{name} build missing, installed {on_disk}. Run build.cmd to build first.')
        elif current != expected:
            issues.append(f'{name} built {expected[:12]}, installed {on_disk}. Add --place {source}=Plugins/{name}')
    if issues:
        raise SystemExit('\n'.join(['Worktree plugin check failed before launch.', *issues,
                                   'Use --installed without plugin placements to test the installed versions.']))


def command_main(argv: list[str]) -> int:
    game = gamedir.find_or_dev()
    cmd = argv[0] if argv else ''
    if cmd == 'install':
        if argv[1:] not in ([], ['--audible']):
            raise SystemExit('install takes only --audible')
        install(game, audible=len(argv) > 1)
    elif cmd == 'uninstall':
        fault = silence_fault(game) if rows(game) else None   # no log: never launched
        uninstall(game)
        if fault:
            print('AUDIO FAIL:', fault)
            return 1
    elif cmd == 'restore':
        return 0 if restore(game) else 1
    elif cmd == 'launch':
        launch(game)
    elif cmd == 'hide':
        hwnd = game_window()
        assert hwnd, 'no game window'
        hide(hwnd)
    elif cmd == 'key':
        key(game, argv[1], int(argv[2]) if len(argv) > 2 else 150)
    elif cmd == 'shot':
        shot(argv[1])
    elif cmd == 'cmd':
        command(game, ' '.join(argv[1:]))
    elif cmd == 'run':
        args, options = run_options(argv[1:])
        global BELOW_NORMAL
        BELOW_NORMAL = not options.pop('normal_priority', False)
        installed = options.pop('installed', False)
        difficulty = int(args[1]) if len(args) > 1 else 1
        tour = options.pop('tour', None)
        result: dict = {'entered': 0, 'error': None}
        if tour:
            loadouts = []
            for f in tour['loadouts']:
                with open(f, 'rb') as src:
                    loadouts.append(src.read())
            options['gate'] = Gate()
            options['during'] = tour_during(game, tour['missions'], difficulty, tour['count'], tour['stay'], loadouts,
                                            options['gate'], result)
        with test_mount(game):
            require_this_build(game, options['place'], installed)
            rc = run(game, args[0] if args else DEFAULT_MISSION, difficulty,
                     int(args[2]) if len(args) > 2 else 45, args[3] if len(args) > 3 else None, **options)
            if rc == 0 and options.get('hq') and any(x in options['extra'] for x in ('probe campaign', 'probe campaignair', 'probe campaignloss', 'probe campaignbay')):
                rc = run(game, args[0] if args else DEFAULT_MISSION, difficulty, 9, None,
                         extra=('probe campaignreload', 'probe campaignlosscheck') if 'probe campaignloss' in options['extra']
                         else ('probe campaignreload',), place=options['place'], hq=True, calls=0)
        if tour:
            print(f'tour: {result["entered"]} of {tour["count"]} loads ran' +
                  (f'; stopped: {result["error"]}' if result['error'] else ''))
            return rc or (0 if result['entered'] == tour['count'] else 1)
        return rc
    elif cmd == 'mem':
        mem(game, int(argv[1]) if len(argv) > 1 else 10)
    else:
        print(__doc__)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__, lambda a: a[:1] == ['run']))
