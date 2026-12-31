"""The report of a tools/perfrun.py measurement: frame times, threads, GPU, and where the game spends its time.

  python tools/perf_report.py RUN_DIR [--top N]     report.md of one run (written into RUN_DIR and printed)
  python tools/perf_report.py --ab RUN_DIR...       the A/B table of several runs (perfrun --ab writes it itself)
  python tools/perf_report.py --scaling RUN_DIR...  the scaling table of several legs (their metrics.json; perfrun
                                                    appends it to a multi-leg launch's summary.md)
  python tools/perf_report.py --hitches LOG         each HITCH row of a plugin log (any Debug=1 run: perfrun,
                                                    tests/autopilot/drive.py, the test range) and its cause
  python tools/perf_report.py --loadtime LOG...     each mission load's LOADTIME rows (src/loadtime.h; any run, no
                                                    Debug needed) as one table a log, and how each column grows a load

RUN_DIR holds what perfrun left: run.json (scenario, DLL, the windows as wall-clock seconds), cpu.txt (rip_sampler with
interval 0: each thread's CPU over the clean window, nothing suspended), stacks.txt (rip_sampler stacks), gpu.csv
(typeperf GPU engines over the clean window) and vehiclecrew.log (the plugin's Debug=1 PERF rows, one per 5 s).
Addresses are EDF.dll RVAs, as in docs/re/. A report also writes RUN_DIR/metrics.json: the same numbers as data
(frames, the frame split, each phase's ms a step, the plugin's own work, render, Umbra visible / skinned, the object
census, the population a bench leg was to hold).
"""
from __future__ import annotations

import bisect
import collections
import csv
import datetime
import json
import math
import os
import re
import statistics
import struct
import sys
import time
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import perf_standard

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# EDF.dll functions that name a thread (docs/re/frame-pacing-re.md): its frame loop, the window thread's loop.
SYSTEM_UPDATE = 0x1198DA0
WINDOW_LOOP = 0x1184460
APP_FRAME = 0x705530
# System::update's phases: a sample's return address in it past one of these is in that phase (each the load of the
# phase's name, e.g. lea rdx, "xgs_scene_object_ai_update", or the call starting it; checked by disassembly 2026-11-07).
PHASES = ((0x1198F76, 'setup: draw 0x11978D0'), (0x1198FA9, 'setup2'), (0x11990D4, 'ai_update'),
          (0x119920A, 'pre_update'), (0x1199334, 'havok_update'), (0x11993BA, 'object_update'),
          (0x119953B, 'camera_update'))
PLUGIN_MODULES = ('edf6', 'patcher')
# Plugin code caves the sampler cannot unwind through (allocated near EDF.dll, their unwind info registered in the
# game's process only, so an outside walk stops at them): a stack that ends at an unknown frame right above the named
# plugin function is in the phase whose loop calls the cave. target_grid.cpp's slot-5 cave stands in for the System's
# two update calls 0x119940D (System::update's object_update loop) and 0x1199BE3 (its child recursion 0x1199BC0).
CAVE_PHASES = {'crew::UpdateObject': 'object_update'}
# The frame step loop's phases: per step (everything after the draw); the draw and what is outside System::update: per
# frame.
STEP_PHASES = ('setup2', 'ai_update', 'pre_update', 'havok_update', 'object_update', 'camera_update')
# The draw recording's parts (cpu-1): the camera's projection and Umbra, the xgs pool's flush, the rest.
DRAW_PARTS = ((0x118DFF0, 'camera / Umbra 0x118DFF0'), (0x1197090, 'pool flush 0x1197090'))
POOL_WAIT = 0x65F10   # the xgs pool's join: each phase ends waiting on its workers here (docs/reviews cpu-7)
# With ScenePool on, 0x65F10's entry jumps to the plugin's join (src/scene_pool.cpp, docs/re/scene-pool-re.md): no frame
# of 0x65F10 is on the stack then, the plugin's HookJoin is (named from the run's PDB). The time in it (waiting, or with
# ScenePoolHelp running the batch's chunks) is the same phase's wait on the pool, so it keeps the same key.
POOL_JOIN_HOOK = 'crew::HookJoin'
# Thread roles by a function on the stack (docs/re/frame-pacing-re.md, havok-mt-re.md section 12, aiworld-re.md), the
# first that matches. 0x3E630 last: every xgs thread starts there (the game thread too, M001 2026-11-24), so it only
# says "an xgs thread" when nothing more specific is on the stacks.
ROLES = ((0x130FE20, 'Havok worker (processTaskQueue)'), (0x111B8E0, 'render thread'), (0x1118AF0, 'render thread'),
         (0xF3AA0, 'ai::World thread'), (0xF3E60, 'ai::World thread'), (0x3E630, 'xgs thread (pool worker or other)'))
# Application::Update 0x705530's calls by return address, the lowest of each bucket (docs/re/unlimited-fps-re.md 2.2).
APP_BUCKETS = ((0x705530, 'app: start'), (0x705627, 'app: network / Steam / EOS'), (0x7056B4, 'app: MapMgr 0x1230A0'),
               (0x7056C0, 'app: before System::update'), (0x70571B, 'app: after System::update'),
               (0x7058B0, 'app: HUD 0x11977F0'), (0x7058BD, 'app: input wrapper 0x77320'), (0x7058CD, 'app: rest'))
MAIN_LOOP = (0x11A2E90, 0x11A316E)   # the frame loop around Application::Update (its vtable +8 at 0x11A3006)
MAIN_BUCKETS = ((0x11A2E90, 'main loop: top'), (0x11A2F21, 'main loop: tick wait'),
                (0x11A2FF8, 'main loop: input sample 0x1182A10'), (0x11A3009, 'main loop: after the update'),
                (0x11A305F, 'main loop: render fence wait 0x111CC20'), (0x11A3064, 'main loop: after the fence'),
                (0x11A30A0, 'main loop: Present command 0x111D890'), (0x11A30A1, 'main loop: tail'))
# PERF: `frames, steps` since the frame anchor (src/perf_probe.h); an older build's `N frames` were steps.
PERF = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF (\d+) frames(?:, (\d+) steps)?: mean ([\d.]+) ms \(\d+ fps\), '
                  r'worst ([\d.]+) ms(?:, (\d+) over 20 ms)?, (\d+) over 33 ms')
FRAME = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF FRAME (\d+) frames split, (\d+) without a step: a frame input '
                   r'([\d.]+), app ([\d.]+), draw ([\d.]+) \(umbra resolve ([\d.]+)\), steps ([\d.]+) \(([\d.]+) a step\), '
                   r'fence wait ([\d.]+), present command ([\d.]+), tail ([\d.]+) ms \(the tick wait in it\); without the '
                   r'steps and the tail ([\d.]+) ms')
FRAME_PARTS = ('input', 'app', 'draw', 'umbra resolve', 'steps', 'a step', 'fence wait', 'present command', 'tail',
               'without steps')
RENDER = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF RENDER (\d+) presents: the call ([\d.]+) ms \(worst ([\d.]+)\), '
                    r'([\d.]+) ms apart \(worst ([\d.]+)\); input to present ([\d.]+) ms \(the frame\'s own sample\), '
                    r'([\d.]+) ms \(worst ([\d.]+); [^)]*\), (\d+) unpaired; submits a frame by pass ([\d.]+) ([\d.]+) '
                    r'([\d.]+) ([\d.]+) ([\d.]+), other ([\d.]+); mesh draws a frame ([\d.]+)')
GPUROW = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF GPU a frame: occlusion query reads ([\d.]+) \(([\d.]+) not in '
                    r'yet, ([\d.]+) waiting\), ([\d.]+) ms \(waiting ([\d.]+), worst call ([\d.]+)\); skin palettes ([\d.]+), '
                    r'([\d.]+) ms')
NETCH = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF NET CHANNELS out: (.*?); in: (.*?); world walks (\d+) '
                   r'\(([\d.]+) ms, ([\d.]+) a frame\)')
NETROW = re.compile(r'((?:bit|head) 0x[0-9A-Fa-f]+) (\d+)/(\d+) B')
HITCH = re.compile(r'(?:\[(\d+):(\d+):(\d+(?:\.\d+)?)\] )?HITCH (\d+) (\d+) ([\d.]+) ms, (\d+) steps: game thread cpu '
                   r'([\d.]+) ms, game process ([\d.]+) cores, machine ([\d.]+) of (\d+) cores busy')
SLOW = re.compile(r'SLOW FRAME (\d+) (\d+) ([\d.]+) ms, (\d+) steps(?:: app ([\d.]+), draw ([\d.]+), steps ([\d.]+), '
                  r'fence ([\d.]+), tail ([\d.]+))?')
# EDF6Coop's log stamps the date too ([2026-11-24 13:00:15.000], edf-coop-stable src/log.cpp)
COOP = re.compile(r'\[(?:\d{4}-\d\d-\d\d )?(\d+):(\d+):(\d+(?:\.\d+)?)\].*?STATS last (\d+)s: game sends ([\d.]+) kbps avg, busiest second '
                  r'([\d.]+) kbps, to (\d+) players.*?wire up ([\d.]+) kbps down ([\d.]+) kbps')


def vanilla_dirs() -> tuple[str, str]:
    """The two name sources: this machine's vanilla code index (not in any repository) and the edf6-vanilla-re clone.
    $EDF6_VANILLA_CODE / $EDF6_VANILLA_RE, else where they sit on this machine: vanilla-code in the folder that holds
    the main checkout, edf6-vanilla-re next to that folder."""
    import subprocess
    code, re_ = os.environ.get('EDF6_VANILLA_CODE', ''), os.environ.get('EDF6_VANILLA_RE', '')
    if not code or not re_:
        try:
            common = subprocess.run(['git', '-C', ROOT, 'rev-parse', '--path-format=absolute', '--git-common-dir'],
                                    capture_output=True, text=True, timeout=20).stdout.strip()
        except (OSError, subprocess.SubprocessError):
            common = ''
        if common:
            home = os.path.dirname(os.path.dirname(common))   # common is <home>/main/.git
            code = code or os.path.join(home, 'vanilla-code')
            re_ = re_ or os.path.join(os.path.dirname(home), 'edf6-vanilla-re')
    return code, re_


def vanilla_names(sha: str, code: str, re_: str) -> dict[int, str]:
    """EDF.dll's function names by RVA for the build of sha256 `sha`: edf6-vanilla-re's shared/functions (the reviewed
    names) over the vanilla code index's (its functions.tsv but the bare Ghidra address labels). A source missing (CI
    has neither), or made from another build, gives none: the frames are then shown by RVA alone."""
    names: dict[int, str] = {}
    try:
        with open(os.path.join(code, 'function-index', 'summary.json'), encoding='utf-8') as f:
            same = json.load(f).get('images_sha256', {}).get('EDF.dll', '').lower() == sha
        if same:
            with open(os.path.join(code, 'function-index', 'functions.tsv'), encoding='utf-8', newline='') as f:
                for r in csv.DictReader(f, delimiter='\t'):
                    if r['module'] == 'EDF.dll' and r['label_kind'] != 'address_label':
                        names[int(r['rva'], 16)] = r['label']
    except (OSError, ValueError, KeyError):
        pass
    try:
        with open(os.path.join(re_, 'shared', 'builds.tsv'), encoding='utf-8', newline='') as f:
            builds = {r['build'] for r in csv.DictReader(f, delimiter='\t')
                      if r['module'] == 'EDF.dll' and r['sha256'].lower() == sha}
        if builds:
            with open(os.path.join(re_, 'shared', 'functions', 'EDF.dll.tsv'), encoding='utf-8', newline='') as f:
                for r in csv.DictReader(f, delimiter='\t'):
                    if r['build'] in builds:
                        names[int(r['rva'], 16)] = r['name']
    except (OSError, ValueError, KeyError):
        pass
    return names


def vanilla_owners(sha: str, code: str, pdata: list[tuple[int, int]]) -> dict[int, int]:
    """Map split PE unwind ranges to their function only for an exact image and range match."""
    if not code:
        return {}
    path = os.path.join(code, 'function-index')
    try:
        with open(os.path.join(path, 'summary.json'), encoding='utf-8') as f:
            if json.load(f)['images_sha256']['EDF.dll'].lower() != sha:
                return {}
        bounds = dict(pdata)
        owners = {}
        entries = set()
        with open(os.path.join(path, 'unwind-ranges.tsv'), encoding='utf-8', newline='') as f:
            for r in csv.DictReader(f, delimiter='\t'):
                if r['module'] != 'EDF.dll' or r['classification'] not in ('exact_entry', 'owned_range'):
                    continue
                begin, end, owner = (int(r[k], 16) for k in ('begin_rva', 'end_rva', 'owner_rva'))
                if bounds.get(begin) != end or end <= begin:
                    continue
                if r['classification'] == 'exact_entry' and owner == begin:
                    entries.add(begin)
                elif r['classification'] == 'owned_range' and begin != owner:
                    if begin in owners and owners[begin] != owner:
                        return {}
                    owners[begin] = owner
        return {k: v for k, v in owners.items() if v in entries and k not in entries}
    except (OSError, ValueError, TypeError, KeyError, AttributeError, csv.Error):
        return {}


class Image:
    """EDF.dll's .pdata (function ranges), its vtables' slots by class (RTTI) and the functions' names where the vanilla
    indexes know them (vanilla_names), for naming stack frames."""

    owners: dict[int, int] | None = None

    def __init__(self, dll: str, classes: bool = True, names: bool = True) -> None:
        import pefile
        pe = pefile.PE(dll, fast_load=True)
        pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']])
        self.pdata = sorted((e.struct.BeginAddress, e.struct.EndAddress) for e in pe.DIRECTORY_ENTRY_EXCEPTION)
        self.starts = [b for b, _ in self.pdata]
        self.slot_class: dict[int, str] = {}
        self.names: dict[int, str] = {}
        if names:
            sha = file_sha256(dll)
            code, shared = vanilla_dirs()
            self.names = vanilla_names(sha, code, shared)
            self.owners = vanilla_owners(sha, code, self.pdata)
        if classes:
            self._classes(pe)

    def _classes(self, pe) -> None:
        base = pe.OPTIONAL_HEADER.ImageBase
        img = pe.get_memory_mapped_image()
        secs = {s.Name.rstrip(b'\0').decode(): (s.VirtualAddress, s.VirtualAddress + s.Misc_VirtualSize)
                for s in pe.sections}
        rd, tx = secs['.rdata'], secs['.text']
        rdata = img[rd[0]:rd[1]]
        # a vtable is preceded by its CompleteObjectLocator pointer (signature 1, then the TypeDescriptor's RVA)
        for off in range(0, len(rdata) - 16, 8):
            col = struct.unpack_from('<Q', rdata, off)[0] - base
            if not rd[0] <= col < rd[1] - 24 or struct.unpack_from('<I', img, col)[0] != 1:
                continue
            td = struct.unpack_from('<I', img, col + 12)[0]
            if not 0 < td < len(img) - 120:
                continue
            name = img[td + 16:td + 120].split(b'\0')[0]
            if not name.startswith(b'.?AV'):
                continue
            label = name[4:].removesuffix(b'@@').decode(errors='replace')
            p, k = off + 8, 0
            while p < len(rdata) - 8:
                f = struct.unpack_from('<Q', rdata, p)[0] - base
                if not tx[0] <= f < tx[1]:
                    break
                self.slot_class.setdefault(f, f'{label}#{k}')
                p += 8
                k += 1

    def start(self, rva: int) -> int | None:
        i = bisect.bisect_right(self.starts, rva) - 1
        if i < 0 or not self.pdata[i][0] <= rva < self.pdata[i][1]:
            return None
        begin = self.pdata[i][0]
        return self.owners.get(begin, begin) if self.owners else begin

    def name(self, rva: int | None) -> str:
        if rva is None:
            return '?'
        label = self.names.get(rva) or self.slot_class.get(rva)
        return f'{rva:#x}' + (f' {label}' if label else '')


def frame_rva(frame: str) -> int | None:
    mod, _, off = frame.rpartition('+')
    return int(off, 16) if mod.lower() == 'edf.dll' else None


def module(frame: str) -> str:
    return frame.rpartition('+')[0]


def is_plugin(frame: str) -> bool:
    # .dll: EDF6.exe, the game's own launcher at the stack's root, shares the prefix
    m = module(frame).lower()
    return m.startswith(PLUGIN_MODULES) and m.endswith('.dll')


class _Dbghelp:
    """dbghelp in this process, one session for every plugin module (each loaded at its own fake base)."""

    def __init__(self) -> None:
        import ctypes
        import ctypes.wintypes as wt
        self.ctypes = ctypes
        self.dbg = ctypes.WinDLL('dbghelp.dll')
        self.proc = wt.HANDLE(0x45444636)   # any value: no real process, modules are loaded by hand
        # UNDNAME (names as in the source), FAIL_CRITICAL_ERRORS, EXACT_SYMBOLS (a PDB of another build is refused)
        self.dbg.SymSetOptions(0x2 | 0x200 | 0x400)
        self.dbg.SymInitializeW.argtypes = [wt.HANDLE, wt.LPCWSTR, wt.BOOL]
        self.dbg.SymSetSearchPathW.argtypes = [wt.HANDLE, wt.LPCWSTR]
        self.dbg.SymLoadModuleExW.restype = ctypes.c_uint64
        self.dbg.SymLoadModuleExW.argtypes = [wt.HANDLE, wt.HANDLE, wt.LPCWSTR, wt.LPCWSTR, ctypes.c_uint64, wt.DWORD,
                                              ctypes.c_void_p, wt.DWORD]
        self.dbg.SymFromAddr.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_void_p]
        if not self.dbg.SymInitializeW(self.proc, None, False):
            raise OSError('SymInitialize failed')
        self.next_base = 0x10000000

        class SymbolInfo(ctypes.Structure):
            _fields_ = [('SizeOfStruct', wt.ULONG), ('TypeIndex', wt.ULONG), ('Reserved', ctypes.c_uint64 * 2),
                        ('Index', wt.ULONG), ('Size', wt.ULONG), ('ModBase', ctypes.c_uint64), ('Flags', wt.ULONG),
                        ('Value', ctypes.c_uint64), ('Address', ctypes.c_uint64), ('Register', wt.ULONG),
                        ('Scope', wt.ULONG), ('Tag', wt.ULONG), ('NameLen', wt.ULONG), ('MaxNameLen', wt.ULONG),
                        ('Name', ctypes.c_char * 1024)]
        self.SymbolInfo = SymbolInfo

    def load(self, dll: str) -> int | None:
        self.dbg.SymSetSearchPathW(self.proc, os.path.dirname(os.path.abspath(dll)))
        base = self.dbg.SymLoadModuleExW(self.proc, None, dll, None, self.next_base, 0x8000000, None, 0)
        if not base:
            return None
        self.next_base += 0x10000000
        return base

    def symbol(self, base: int, rva: int) -> tuple[int, str] | None:
        """(function start RVA, name) from the PDB; None without one (no symbol, or only the nearest export)."""
        s = self.SymbolInfo()
        s.SizeOfStruct = 88   # the fixed part, without the name
        s.MaxNameLen = 1023
        disp = self.ctypes.c_uint64()
        if not self.dbg.SymFromAddr(self.proc, base + rva, self.ctypes.byref(disp), self.ctypes.byref(s)):
            return None
        if s.Flags & 0x200:   # SYMFLAG_EXPORT: the nearest export, not the function
            return None
        return s.Address - base, s.Name.decode(errors='replace')


def file_sha256(path: str) -> str:
    import hashlib
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def short_name(name: str) -> str:
    """A PDB name made readable: anonymous namespaces dropped, and a long template's arguments (lambdas) elided."""
    name = re.sub(r"`anonymous namespace'::|A0x[0-9a-f]+::", '', name)
    if len(name) > 80:
        # an operator's own < > (operator<, operator->, operator>>=) are not template brackets: mask them,
        # same length, so the indices still fit the name
        masked = re.sub(r'operator\s*(?:<=>|<<=|>>=|->\*|<<|>>|<=|>=|->|<|>)',
                        lambda m: '_' * len(m.group(0)), name)
        i, j = masked.find('<'), masked.rfind('>')
        if 0 <= i < j:
            name = name[:i] + '<...>' + name[j + 1:]
    return name


INSTALLED_DLL = 'EDF6VehicleCrew.dll'   # perfrun's install name for the run's DLL (tools/perfrun.py)


class Plugins:
    """Names plugin frames by function. Only the run's own DLL (perfrun placed it; its sha256 is in run.json) is
    resolved: by the PDB next to it (dbghelp), else by its .pdata. The other plugin modules in the game folder are
    whatever was installed, so a file of the same name elsewhere may be another build (wrong names, as seen with
    EDF6AutoTurret 2026-11-07); their frames keep their own RVA, as does every frame without the DLL at hand."""

    _dbghelp: _Dbghelp | None = None

    def __init__(self, dll: str | None, sha: str | None = None) -> None:
        self.dll = dll if dll and os.path.isfile(dll) and (not sha or sha == file_sha256(dll)) else None
        self.mods: dict[str, tuple[int | None, Image | None]] = {}
        self.cache: dict[tuple[str, int], tuple[str, str]] = {}

    def _module(self, mod: str) -> tuple[int | None, Image | None]:
        if mod not in self.mods:
            base, img = None, None
            # perfrun installs whatever --dll names as Plugins/EDF6VehicleCrew.dll, so the stacks carry that name,
            # not the source file's
            dll = self.dll if mod.lower() == INSTALLED_DLL.lower() else None
            if dll:
                try:
                    img = Image(dll, classes=False, names=False)
                except Exception:   # pefile missing or not a PE: RVAs as they are
                    img = None
                if os.path.isfile(os.path.splitext(dll)[0] + '.pdb'):
                    try:
                        if Plugins._dbghelp is None:
                            Plugins._dbghelp = _Dbghelp()
                        base = Plugins._dbghelp.load(dll)
                    except (OSError, AttributeError):   # not Windows, or dbghelp refused
                        base = None
            self.mods[mod] = (base, img)
        return self.mods[mod]

    def func(self, frame: str, leaf: bool) -> tuple[str, str]:
        """(key, name) of the function a plugin frame is in. Return addresses (every frame but the leaf) are looked up
        one byte back: a call that ends its function returns to the next one."""
        mod, _, off = frame.rpartition('+')
        rva = int(off, 16) - (0 if leaf else 1)
        k = (mod, rva)
        if k not in self.cache:
            base, img = self._module(mod)
            sym = Plugins._dbghelp.symbol(base, rva) if base and Plugins._dbghelp else None
            if sym:
                self.cache[k] = (f'{mod}+{sym[0]:x}', short_name(sym[1]))
            else:
                start = img.start(rva) if img else None
                key = f'{mod}+{start if start is not None else int(off, 16):x}'
                self.cache[k] = (key, key)
        return self.cache[k]


def read_timed_samples(path: str) -> dict[str, list[tuple[int | None, list[str]]]]:
    """rip_sampler's T lines by thread: (QPC when it was taken, None from an older sampler; the stack, leaf first)."""
    out: dict[str, list[tuple[int | None, list[str]]]] = collections.defaultdict(list)
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            p = line.split()
            if len(p) >= 4 and p[0] == 'T':
                if p[3].startswith('@'):
                    if len(p) >= 5:
                        out[p[1]].append((int(p[3][1:]), p[4:]))
                else:
                    out[p[1]].append((None, p[3:]))
    return out


def read_samples(path: str) -> dict[str, list[list[str]]]:
    """rip_sampler's T lines by thread: each a stack, leaf first."""
    return {t: [st for _, st in v] for t, v in read_timed_samples(path).items()}


def _tod(t: float) -> float:
    lt = time.localtime(t)
    return lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec + (t % 1)


def in_window(t: float, window: tuple[float, float]) -> bool:
    """Whether a row stamped `t` (a time of day, seconds) is inside `window` (wall-clock seconds; a row covers the 5 s
    before it, so one must end 5 s in). The stamp is placed on the wall clock from the window's start, as
    tools/perfrun.py split_log does: a window over midnight (23:59:50 to 00:00:30) keeps its rows past midnight, and a
    stamp up to an hour before the start is before it (not a day later)."""
    d = (t - _tod(window[0])) % 86400
    at = window[0] + (d - 86400 if d > 86400 - 3600 else d)
    return window[0] + 5 <= at <= window[1] + 0.5


def _rows(log: str, pattern: re.Pattern, window: tuple[float, float] | None) -> list[re.Match]:
    """The log's rows matching `pattern` (its first three groups the time of day) inside `window` (in_window), all of
    them without one."""
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            lines = f.read().splitlines()
    except OSError:
        return []
    out = []
    for line in lines:
        m = pattern.search(line)
        if not m:
            continue
        if window is None or in_window(int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]), window):
            out.append(m)
    return out


def sampled_s(run: dict) -> float:
    """The seconds cpu.txt's totals (and run.json's `machine`) are of: longer than the clean window when a load cut it short (perfrun._sample)."""
    begin, end = run['windows'].get('sampled') or run['windows']['cpu']
    return end - begin


def cut_rows(folder: str, begin: float, end: float) -> None:
    """The gpu.csv and presentmon.csv of `folder`, both begun at `begin` (wall-clock seconds), without what is later than `end`."""
    def kept(name: str, late) -> None:
        path = os.path.join(folder, name)
        try:
            with open(path, newline='', encoding='utf-8', errors='replace') as f:
                rows = list(csv.reader(f))
        except OSError:
            return
        if rows:
            rows = [rows[0], *(r for r in rows[1:] if not late(rows[0], r))]
            with open(path, 'w', newline='', encoding='utf-8') as f:
                csv.writer(f, quoting=csv.QUOTE_ALL).writerows(rows)

    def gpu_late(_: list[str], row: list[str]) -> bool:
        try:   # typeperf stamps local time, always month first
            return datetime.datetime.strptime(row[0], '%m/%d/%Y %H:%M:%S.%f').timestamp() > end
        except (ValueError, IndexError):
            return True   # a line the kill cut, or one without a time: not known to be clean

    def present_late(head: list[str], row: list[str]) -> bool:
        try:
            return float(row[head.index('TimeInSeconds')]) > end - begin
        except (ValueError, IndexError):
            return True
    kept('gpu.csv', gpu_late)
    kept('presentmon.csv', present_late)


def read_cpu(path: str) -> dict[str, int]:
    """rip_sampler's C lines (interval 0): CPU ms by thread, 'total' the process."""
    out = {}
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            p = line.split()
            if len(p) == 3 and p[0] == 'C':
                out[p[1]] = int(p[2])
    return out


def read_perf(log: str, window: tuple[float, float]) -> list[tuple]:
    """The plugin's PERF rows (each the 5 s before its time) that lie inside `window` (wall-clock seconds): (time of
    day, frames, mean ms, worst ms, over 20 ms or None on an older build, over 33 ms, steps or None on a build that
    counted steps as frames)."""
    return [(int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]), int(m[4]), float(m[6]), float(m[7]),
             int(m[8]) if m[8] else None, int(m[9]), int(m[5]) if m[5] else None) for m in _rows(log, PERF, window)]


def read_frame_split(log: str, window: tuple[float, float]) -> dict[str, float]:
    """The PERF FRAME rows (PerfProbe=1) in `window`: each part's ms a frame, weighted by the frames split; 'frames'
    and 'no step' their counts. {} without such rows."""
    rows = _rows(log, FRAME, window)
    n = sum(int(m[4]) for m in rows)
    if not n:
        return {}
    out = {name: sum(int(m[4]) * float(m[6 + i]) for m in rows) / n for i, name in enumerate(FRAME_PARTS)}
    steps = sum(int(m[4]) * float(m[10]) for m in rows)
    stepped = sum(int(m[4]) * float(m[10]) / float(m[11]) for m in rows if float(m[11]) > 0)
    out['a step'] = steps / stepped if stepped else 0.0   # the steps' time over their count, not a mean of means
    out['frames'] = n
    out['no step'] = sum(int(m[5]) for m in rows)
    return out


PLUGIN_WORK = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF PLUGIN (tick|vehicle|walk|hook) (\S+): '
                         r'(\d+) calls ([\d.]+) ms total, (\d+) frames (\d+) steps')


def read_plugin_work(log: str, window: tuple[float, float]) -> dict:
    """Each entry's inclusive time over all its frames/steps, including periods with no calls."""
    totals = {}
    for row in _rows(log, PLUGIN_WORK, window):
        key = (row[4], row[5])
        calls, elapsed, frames, steps = totals.get(key, (0, 0., 0, 0))
        totals[key] = calls + int(row[6]), elapsed + float(row[7]), frames + int(row[8]), steps + int(row[9])
    return totals


HAVOK_TIME = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF HAVOK (?:(before|after) )?'
                        r'build (\d+) calls ([\d.]+) ms total max ([\d.]+) ms, '
                        r'finish (\d+) calls ([\d.]+) ms total max ([\d.]+) ms')


def read_havok(log: str, window: tuple[float, float]) -> dict[str, tuple[int, float, float]]:
    """Direct task graph timings: per phase (calls, mean ms, max ms), including the caller's waits."""
    rows = _rows(log, HAVOK_TIME, window)
    out = {}
    for phase in (None, 'before', 'after'):
        samples = [m for m in rows if m[4] == phase]
        for graph, i in (('build', 5), ('finish', 8)):
            calls = sum(int(m[i]) for m in samples)
            if calls:
                name = f'{phase} objects {graph}' if phase else graph
                out[name] = (calls, sum(float(m[i + 1]) for m in samples) / calls,
                             max(float(m[i + 2]) for m in samples))
    return out


COLLIDE_TIME = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF COLLIDE construct (\d+) calls ([\d.]+) ms, '
                          r'dispatch (\d+) calls ([\d.]+) ms, mode0 (\d+), sleep (\d+) calls ([\d.]+) ms')


NPC_PARALLEL = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF NPCMT (on|off), (\d+) threads: ([\d.]+) soldiers decided '
                          r'a step, (\d+) faults; a step: gather ([\d.]+) ms, decide ([\d.]+) ms, stock think ([\d.]+) ms, '
                          r'apply ([\d.]+) ms \(asks made at apply ([\d.]+) ms\); kept answers (\d+), asked at apply (\d+), '
                          r'no intent (\d+), stale (\d+), shadow differs (\d+) of (\d+); '
                          r'asked at apply: pick (\d+), hold (\d+), close (\d+), ray (\d+), clear (\d+); '
                          r'why: no answer (\d+), other object (\d+), weapon (\d+), held (\d+), drift (\d+), plan (\d+), '
                          r'line (\d+); kept unused: pick (\d+), hold (\d+), close (\d+), ray (\d+), clear (\d+)')
# The route floors' counts (2026-12-15, after the row above; older logs have none: 0).
NPC_PARALLEL_FLOOR = re.compile(r'; route floors: asked at apply (\d+), kept unused (\d+)')
NPC_PARALLEL_TIMES = ('gather', 'decide', 'stock think', 'apply', 'asks at apply')
NPC_PARALLEL_COUNTS = ('faults', 'kept', 'asked at apply', 'no intent', 'stale', 'differs', 'shadowed')
NPC_PARALLEL_ASKS = ('pick', 'hold', 'close', 'ray', 'clear')
NPC_PARALLEL_CAUSES = ('no answer', 'other object', 'weapon', 'held', 'drift', 'plan', 'line')


def read_npc_parallel(log: str, window: tuple[float, float]) -> dict:
    """The soldiers' Think split (src/npcai.cpp NpcParallelReport, PerfProbe=1): each part's ms a step (the rows' mean:
    each row one PerfTick period), the soldiers decided a step, the counters summed (the shadow's under Debug=1); the
    asks made again at apply by kind ('by ask') and by why ('by cause'; stale apart), and the kept answers Drive did not
    use by kind ('unused'); the switch and the threads as the last row has them."""
    rows = _rows(log, NPC_PARALLEL, window)
    if not rows:
        return {}
    n = len(rows)
    out: dict = {'rows': n, 'mode': rows[-1][4], 'threads': int(rows[-1][5]),
                 'decided': sum(float(m[6]) for m in rows) / n}
    out.update({key: sum(float(m[i]) for m in rows) / n for i, key in enumerate(NPC_PARALLEL_TIMES, 8)})
    out.update({key: sum(int(m[i]) for m in rows) for i, key in zip((7, 13, 14, 15, 16, 17, 18), NPC_PARALLEL_COUNTS)})
    out['by ask'] = {key: sum(int(m[i]) for m in rows) for i, key in enumerate(NPC_PARALLEL_ASKS, 19)}
    out['by cause'] = {key: sum(int(m[i]) for m in rows) for i, key in enumerate(NPC_PARALLEL_CAUSES, 24)}
    out['unused'] = {key: sum(int(m[i]) for m in rows) for i, key in enumerate(NPC_PARALLEL_ASKS, 31)}
    floors = [f for f in (NPC_PARALLEL_FLOOR.search(m.string) for m in rows) if f]
    out['by ask']['floor'] = sum(int(f[1]) for f in floors)
    out['unused']['floor'] = sum(int(f[2]) for f in floors)
    return out


def read_collide(log: str, window: tuple[float, float]) -> dict:
    """Totals from the first Havok build; mode-0 sleep is included in dispatch."""
    rows = _rows(log, COLLIDE_TIME, window)
    if not rows:
        return {}
    out = {name: (sum(int(m[i]) for m in rows), sum(float(m[i + 1]) for m in rows))
           for name, i in (('construct', 4), ('dispatch', 6), ('sleep', 9))}
    out['mode0'] = sum(int(m[8]) for m in rows)
    return out


COLLIDE_GRAPH = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF COLLIDE GRAPH (\d+) nodes (\d+)/(\d+) '
                           r'dropped (\d+) tail (-?\d+) wait ([\d.]+) ms')
COLLIDE_NODE = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF COLLIDE NODE (\d+) index (\d+) (\w+) '
                          r'calls (\d+) workers (\d+) work ([\d.]+) ms withwait ([\d.]+) ms '
                          r'first ([\d.]+) ms last ([\d.]+) ms predecessor (-?\d+)')


def read_collide_tasks(log: str, window: tuple[float, float]) -> dict:
    """Sampled task graphs, by complete observed tail chains and aggregate timed callback spans."""
    graphs = {int(m[4]): m for m in _rows(log, COLLIDE_GRAPH, window)}
    if not graphs:
        return {}
    nodes = {graph: {} for graph in graphs}
    for m in _rows(log, COLLIDE_NODE, None):
        graph = int(m[4])
        if graph in nodes:
            nodes[graph][int(m[5])] = m

    totals = {}
    chains = collections.Counter()
    complete = 0
    for graph, row in graphs.items():
        found = nodes[graph]
        for m in found.values():
            kind = totals.setdefault(m[6], [0, 0, 0.0, 0.0])
            kind[0] += int(m[7])
            kind[1] += int(m[8])
            kind[2] += float(m[9])
            kind[3] += float(m[10])
        if int(row[5]) != int(row[6]) or int(row[7]) or len(found) != int(row[5]):
            continue
        complete += 1
        cursor = int(row[8])
        chain, seen = [], set()
        while cursor in found and cursor not in seen:
            seen.add(cursor)
            chain.append(found[cursor][6])
            cursor = int(found[cursor][13])
        if chain:
            chains[tuple(reversed(chain))] += 1
    return {'graphs': len(graphs), 'complete': complete, 'chains': chains, 'tasks': totals,
            'wait_ms': sum(float(m[9]) for m in graphs.values())}


CONTACT_TIME = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF COLLIDE CONTACT (\d+) dispatches (\d+) '
                          r'work ([\d.]+) ms signal ([\d.]+) ms dropped (\d+)')
CONTACT_COMMAND = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF COLLIDE COMMAND (\d+) kind (\d+) calls (\d+)')
CONTACT_LISTENER = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF COLLIDE LISTENER (\d+) event (\d+) '
                              r'callback (0x[0-9A-Fa-f]+) calls (\d+) work ([\d.]+) ms')


def read_post_collide(log: str, window: tuple[float, float]) -> dict:
    rows = {int(m[4]): m for m in _rows(log, CONTACT_TIME, window)}
    if not rows:
        return {}
    commands = collections.Counter()
    listeners = {}
    for m in _rows(log, CONTACT_COMMAND, None):
        if int(m[4]) in rows:
            commands[int(m[5])] += int(m[6])
    for m in _rows(log, CONTACT_LISTENER, None):
        if int(m[4]) in rows:
            item = listeners.setdefault((int(m[5]), int(m[6], 16)), [0, 0.])
            item[0] += int(m[7])
            item[1] += float(m[8])
    return {'graphs': len(rows), 'dispatches': sum(int(m[5]) for m in rows.values()),
            'dispatch_ms': sum(float(m[6]) for m in rows.values()),
            'signal_ms': sum(float(m[7]) for m in rows.values()),
            'dropped': sum(int(m[8]) for m in rows.values()), 'commands': commands, 'listeners': listeners}


def read_render(log: str, window: tuple[float, float]) -> dict[str, float]:
    """The PERF RENDER rows in `window`: means weighted by presents, worsts the max. {} without them."""
    rows = _rows(log, RENDER, window)
    n = sum(int(m[4]) for m in rows)
    if not n:
        return {}

    def mean(i: int) -> float:
        return sum(int(m[4]) * float(m[i]) for m in rows) / n
    return {'presents': n, 'call_ms': mean(5), 'call_worst': max(float(m[6]) for m in rows), 'apart_ms': mean(7),
            'apart_worst': max(float(m[8]) for m in rows), 'own_ms': mean(9), 'stepped_ms': mean(10),
            'stepped_worst': max(float(m[11]) for m in rows), 'unpaired': sum(int(m[12]) for m in rows),
            'submits': [mean(i) for i in range(13, 19)], 'meshes': mean(19)}


def read_gpu(log: str, window: tuple[float, float]) -> dict[str, float]:
    """The PERF GPU rows in `window` (render thread, gpu-5 / gpu-6): each a frame, the rows' plain mean (each row is a
    5 s period); the worst call the max. {} without them."""
    rows = _rows(log, GPUROW, window)
    if not rows:
        return {}

    def mean(i: int) -> float:
        return sum(float(m[i]) for m in rows) / len(rows)
    return {'rows': len(rows), 'queries': mean(4), 'pending': mean(5), 'waits': mean(6), 'query_ms': mean(7),
            'wait_ms': mean(8), 'query_worst': max(float(m[9]) for m in rows), 'palettes': mean(10),
            'palette_ms': mean(11)}


# The object census (src/perf_census.cpp, PerfProbe>=1): a period's head row, then its kinds by team and the scene's
# classes, each a mean over the period's samples.
CENSUS = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF CENSUS (\d+) samples, (\d+) skipped: ([\d.]+) ms a sample '
                    r'\(worst ([\d.]+)\); team objects ([\d.]+) in (\d+) kinds, scene objects ([\d.]+) in (\d+) classes')
CENSUS_TEAM = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF CENSUS TEAM (-?\d+) (.+?): mean ([\d.]+), max (\d+)$')
CENSUS_SCENE = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF CENSUS SCENE (.+?): mean ([\d.]+), max (\d+)$')
TEAM_NAMES = {0: 'player team', 1: 'enemies', 2: 'friends', -1: 'table full'}
# Umbra's found objects by view and the distinct skinned poses, a frame (src/perf_probe.cpp DataCountHook / PaletteHook).
VISIBLE = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF VISIBLE a frame: umbra collects ([\d.]+), visible ([\d.]+) '
                     r'\(view 0 ([\d.]+), view 1 ([\d.]+), other ([\d.]+)\), skinned instances ([\d.]+)')


def read_census(log: str, window: tuple[float, float]) -> dict:
    """The PERF CENSUS periods in `window`: each kind's mean weighted by its period's samples (a kind absent from a
    period counts 0 there) and its max; the samples, the skipped ones, a sample's own time (mean, worst). {} without."""
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            lines = f.read().splitlines()
    except OSError:
        return {}
    weight = None   # the current period's samples (None: its head is outside the window)
    total = skipped = 0
    ms = worst = team_all = scene_all = 0.0
    teams: dict[tuple[int, str], list[float]] = {}
    scene: dict[str, list[float]] = {}
    for line in lines:
        m = CENSUS.search(line)
        if m:
            inside = in_window(int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]), window)
            weight = int(m[4]) if inside else None
            if inside:
                total += weight
                skipped += int(m[5])
                ms += weight * float(m[6])
                worst = max(worst, float(m[7]))
                team_all += weight * float(m[8])
                scene_all += weight * float(m[10])
            continue
        if not weight:
            continue
        m = CENSUS_TEAM.search(line)
        if m:
            row = teams.setdefault((int(m[4]), m[5]), [0.0, 0])
            row[0] += weight * float(m[6])
            row[1] = max(row[1], int(m[7]))
            continue
        m = CENSUS_SCENE.search(line)
        if m:
            row = scene.setdefault(m[4], [0.0, 0])
            row[0] += weight * float(m[5])
            row[1] = max(row[1], int(m[6]))
    if not total:
        return {}
    by_team: dict[int, dict[str, tuple[float, int]]] = {}
    for (team, name), (s, x) in sorted(teams.items(), key=lambda kv: -kv[1][0]):
        by_team.setdefault(team, {})[name] = (s / total, x)
    return {'samples': total, 'skipped': skipped, 'sample_ms': ms / total, 'sample_worst': worst,
            'team_objects': team_all / total, 'scene_objects': scene_all / total, 'teams': by_team,
            'scene': {k: (s / total, x) for k, (s, x) in sorted(scene.items(), key=lambda kv: -kv[1][0])}}


def census_text(census: dict, top: int = 12) -> list[str]:
    """report.md's census section: the head, each team's kinds, the scene's classes."""
    out = [f"{census['samples']} samples ({census['skipped']} skipped: a lock held, the sample dropped), "
           f"{census['sample_ms']:.3f} ms a sample (worst {census['sample_worst']:.3f}, on the game thread, in the "
           f"measured frames); team objects {census['team_objects']:.1f}, scene objects {census['scene_objects']:.1f}",
           '', '| team | kind | mean | max |', '|---|---|---:|---:|']
    for team in sorted(census['teams'], key=lambda t: (t < 0, t)):
        for name, (m, x) in list(census['teams'][team].items())[:top]:
            out.append(f'| {team} {TEAM_NAMES.get(team, "")} | {name} | {m:.1f} | {x} |')
    out += ['', '| scene class | mean | max |', '|---|---:|---:|']
    out += [f'| {name} | {m:.1f} | {x} |' for name, (m, x) in list(census['scene'].items())[:top * 2]]
    return out


def read_visible(log: str, window: tuple[float, float]) -> dict[str, float]:
    """The PERF VISIBLE rows in `window`: each a frame, the rows' plain mean. {} without them."""
    rows = _rows(log, VISIBLE, window)
    if not rows:
        return {}

    def mean(i: int) -> float:
        return sum(float(m[i]) for m in rows) / len(rows)
    return {'rows': len(rows), 'collects': mean(4), 'visible': mean(5), 'view0': mean(6), 'view1': mean(7),
            'other': mean(8), 'skinned': mean(9)}


def read_net(log: str, window: tuple[float, float], secs: float) -> dict:
    """The PERF NET CHANNELS rows in `window`: each channel's messages and bytes a second, out and in, and the NetId
    resolver's world walks (a frame, ms in all). {} without them."""
    rows = _rows(log, NETCH, window)
    if not rows:
        return {}
    chans: dict[tuple[str, str], list[int]] = collections.defaultdict(lambda: [0, 0])
    for m in rows:
        for way, text in (('out', m[4]), ('in', m[5])):
            for r in NETROW.finditer(text):
                chans[(way, r[1])][0] += int(r[2])
                chans[(way, r[1])][1] += int(r[3])
    return {'channels': {k: (v[0] / secs, v[1] / secs) for k, v in chans.items()},
            'walks': sum(int(m[6]) for m in rows), 'walk_ms': sum(float(m[7]) for m in rows),
            'walks_a_frame': statistics.mean(float(m[8]) for m in rows)}


def read_coop(log: str, window: tuple[float, float]) -> list[tuple[float, float, int, float, float]]:
    """EDF6Coop's STATS rows in `window`: (game kbps, busiest second kbps, players, wire up kbps, wire down kbps)."""
    return [(float(m[5]), float(m[6]), int(m[7]), float(m[8]), float(m[9])) for m in _rows(log, COOP, window)]


def read_slow(log: str) -> list[tuple[int, int, float, int, tuple | None]]:
    """The SLOW FRAME rows: (QPC begin, QPC end, ms, steps, (app, draw, steps, fence, tail) ms or None)."""
    out = []
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = SLOW.search(line)
                if m:
                    out.append((int(m[1]), int(m[2]), float(m[3]), int(m[4]),
                                tuple(float(m[i]) for i in range(5, 10)) if m[5] else None))
    except OSError:
        pass
    return out


# The machine this busy (a share of all cores) with other processes on more than CONTENDED_OTHERS cores: the game
# (below normal under the harnesses) may not have had the cores it wanted (2026-11-28 r2: a check.py's ctest beside a
# bench, the game at 5% of a core and 921 ms frames). perfrun flags a leg's clean window with it, --hitches a frame.
CONTENDED_BUSY = 0.9
CONTENDED_OTHERS = 1.0
HITCH_COMPUTING = 0.5   # the game thread on the CPU this share of a hitch's wall time: it was computing


PACING = re.compile(r'FRAMERATE (?:display (\d+) Hz, cap (-?\d+)|FrameRateCap=0: nothing installed[^:]*): sync interval (\d)')


def read_pacing(log: str) -> dict | None:
    """The run's frame pacing as the plugin logged it (src/frame_rate.cpp InstallFrameRate / InstallSync), the last
    such line: 'sync' (the Present's sync interval, 1: it waits for the display), 'cap' (0: the game's own pacing,
    FrameRateCap=0), 'hz' (the display's, None at cap 0). None: no line (an older build)."""
    out = None
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = PACING.search(line)
                if m:
                    out = {'sync': int(m[3]), 'cap': int(m[2]) if m[2] else 0, 'hz': int(m[1]) if m[1] else None}
    except OSError:
        pass
    return out


def pacing_note(p: dict | None) -> str | None:
    """A Frames note when the Present waited for the display (sync interval 1): the frame rate is then the display's
    pacing of the harness's window, not the game's work. tests/autopilot/drive.py runs the game in a window off screen
    and out of the foreground; there a sync interval 1 run can pace far below the display (2026-12-01, live run 4: at
    FrameRateCap=0 16 fps on an idle machine, three ~265 ms frames of 3 steps each, then the game's 8 catch-up frames
    at sync interval 0; at cap 170, sync interval 0, 170 fps in the same window). The game has no background throttle
    of its own (its WndProc handles no WM_ACTIVATEAPP, its loop sleeps 1 ms at most; docs/re/frame-pacing-re.md)."""
    if not p or p['sync'] != 1:
        return None
    how = "FrameRateCap=0, the game's own pacing" if p['cap'] == 0 else f'cap {p["cap"]} at a {p["hz"]} Hz display'
    return (f"Pacing: sync interval 1 ({how}): each Present waited for the display. Under the harness's window (off "
            "screen, not in the foreground) that can be far below the display's rate: these frame numbers are not "
            'what a player sees. Compare runs at a cap above the refresh rate (sync interval 0).')


def read_hitches(log: str) -> list[dict]:
    """The HITCH rows (src/perf_probe.cpp, a frame of 1 s and more): the stamp, QPC begin / end, ms, steps, the game
    thread's CPU ms, the game process's and the machine's busy cores, the machine's cores, and `cause`
    (hitch_cause)."""
    out = []
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = HITCH.search(line)
                if m:
                    h = {'at': f'{int(m[1]):02d}:{int(m[2]):02d}:{float(m[3]):06.3f}' if m[1] else None,
                         'begin': int(m[4]), 'end': int(m[5]), 'ms': float(m[6]), 'steps': int(m[7]),
                         'thread_ms': float(m[8]), 'process': float(m[9]), 'machine': float(m[10]), 'cores': int(m[11])}
                    h['cause'] = hitch_cause(h)
                    out.append(h)
    except OSError:
        pass
    return out


def hitch_cause(h: dict) -> str:
    """What a HITCH row says held the frame: 'computing' (the game thread on the CPU most of it: its own work, the
    plugin's or the game's, stacks inside it show which), 'starved' (the machine's cores busy, other processes on more
    than CONTENDED_OTHERS of them: the game did not get the CPU), else 'waiting' (the game thread off the CPU with the
    machine free: the render thread, the driver, a lock, IO)."""
    if h['thread_ms'] >= HITCH_COMPUTING * h['ms']:
        return 'computing'
    if h['machine'] >= CONTENDED_BUSY * h['cores'] and h['machine'] - h['process'] > CONTENDED_OTHERS:
        return 'starved'
    return 'waiting'


def hitch_lines(hitches: list[dict]) -> list[str]:
    """One line a HITCH row and a count by cause."""
    out = [f"{h['at'] or '-'} {h['ms']:.0f} ms, {h['steps']} steps: {h['cause']} (game thread cpu {h['thread_ms']:.0f} "
           f"ms, game {h['process']:.2f} cores, machine {h['machine']:.2f} of {h['cores']})" for h in hitches]
    by = collections.Counter(h['cause'] for h in hitches)
    out.append(', '.join(f'{c} {by[c]}' for c in ('computing', 'starved', 'waiting') if by[c]) or 'no HITCH rows')
    return out


def in_slow(samples: list[tuple[int | None, list[str]]], slow: list[tuple]) -> list[list[str]]:
    """The stacks taken inside a slow frame's [begin, end] (QPC)."""
    spans = sorted((s[0], s[1]) for s in slow)
    begins = [b for b, _ in spans]
    out = []
    for q, st in samples:
        if q is None:
            continue
        i = bisect.bisect_right(begins, q) - 1
        if i >= 0 and q <= spans[i][1]:
            out.append(st)
    return out


LOAD_PHASE = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] MISSION phase (.+?) \((.+?) (\d+) ms\)$')
LOAD_DONE = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] MISSION phases done \((.+?) (\d+) ms\)')
LOAD_MEM = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] MEMORY (.+?): the game (\d+) MB committed \(peak (\d+)\), (\d+) MB in RAM')


def read_loads(log: str) -> list[dict]:
    """The mission entries in a run's log (hitch-5), in order: from the game's player preload (MISSION phase "the
    game's player preload") through the plugin's phases (each with its ms) to MISSION phases done and MEMORY the map in.
    Each: 'phases' [(name, ms)], 'preload_s' (player preload to phases done), 'map_s' (phases done to the map in),
    'memory' {point: (committed, peak, in RAM) MB}, 'entry' (1 = the launch's first: its caches cold)."""
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            lines = f.read().splitlines()
    except OSError:
        return []
    out: list[dict] = []
    cur: dict | None = None
    for line in lines:
        m = LOAD_PHASE.search(line)
        t = (int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3])) if m else None
        if m and m[4] == "the game's player preload":
            cur = {'start': t, 'phases': [], 'memory': {}, 'entry': len(out) + 1}
            out.append(cur)
            continue
        if cur is None:
            continue
        if m:
            cur['phases'].append((m[5], int(m[6])))
            continue
        d = LOAD_DONE.search(line)
        if d:
            cur['phases'].append((d[4], int(d[5])))
            cur['done'] = int(d[1]) * 3600 + int(d[2]) * 60 + float(d[3])
            continue
        mm = LOAD_MEM.search(line)
        if mm:
            cur['memory'][mm[4]] = (int(mm[5]), int(mm[6]), int(mm[7]))
            if mm[4] == 'the map in':
                cur['map'] = int(mm[1]) * 3600 + int(mm[2]) * 60 + float(mm[3])
    for e in out:
        def span(a: float | None, b: float | None) -> float | None:
            return None if a is None or b is None else (b - a) % 86400   # past midnight
        e['preload_s'] = span(e['start'], e.get('done'))
        e['map_s'] = span(e.get('done'), e.get('map'))
    return out


def loads_text(loads: list[dict]) -> list[str]:
    if not loads:
        return ['no mission entry in the log (MISSION phase rows)']
    out = ['| entry | cache | player preload to phases done (s) | to the map in (s) | slowest phases (ms) | committed at '
           'the map in (MB) |', '|---|---|---|---|---|---|']
    for e in loads:
        slow = ', '.join(f'{n} {ms}' for n, ms in sorted(e['phases'], key=lambda p: -p[1])[:4] if ms)
        mem = e['memory'].get('the map in')

        def f(v: float | None) -> str:
            return 'n/a' if v is None else f'{v:.2f}'
        out.append(f'| {e["entry"]} | {"cold (the launch first)" if e["entry"] == 1 else "warm (again)"} | '
                   f'{f(e["preload_s"])} | {f(e["map_s"])} | {slow or "-"} | {mem[0] if mem else "n/a"} |')
    return out


def presentmon_summary(path: str) -> dict:
    """PresentMon's CSV (perfrun --presentmon; v1 columns, or v2 with --v1_metrics): the display side (latency-2):
    ms between display changes (mean, 95th, 99th percentile), presents not displayed, ms until displayed, present modes."""
    try:
        with open(path, newline='', encoding='utf-8', errors='replace') as f:
            rows = list(csv.DictReader(f))
    except OSError:
        return {}
    if not rows:
        return {}

    def col(*names: str) -> list[float]:
        for n in names:
            if n in rows[0]:
                vals = []
                for r in rows:
                    try:
                        vals.append(float(r[n]))
                    except (TypeError, ValueError):
                        pass
                return vals
        return []

    def pct(v: list[float], q: float) -> float:
        v = sorted(v)
        return v[max(0, math.ceil(len(v)*q)-1)] if v else 0.0
    change = [v for v in col('MsBetweenDisplayChange', 'DisplayedTime') if math.isfinite(v) and v > 0]
    issued = [v for v in col('MsBetweenPresents', 'CPUFrameTime') if math.isfinite(v) and v > 0]
    until = [v for v in col('MsUntilDisplayed', 'DisplayLatency') if math.isfinite(v) and v > 0]
    dropped = sum(1 for r in rows if str(r.get('Dropped', r.get('FrameType', ''))).strip() in ('1', 'NotDisplayed'))
    return {'presents': len(rows), 'change_mean': statistics.mean(change) if change else 0.0,
            'change_p95': pct(change, 0.95), 'change_p99': pct(change, 0.99), 'dropped': dropped,
            'until_mean': statistics.mean(until) if until else 0.0,
            'change_count': len(change), 'until_count': len(until),
            'until_p95': pct(until, .95) if until else None, 'until_p99': pct(until, .99) if until else None,
            'issued_count': len(issued), 'issued_p95': pct(issued, .95) if issued else None,
            'issued_p99': pct(issued, .99) if issued else None,
            'modes': dict(collections.Counter(r.get('PresentMode', '?') for r in rows))}


OBJECTS = re.compile(r'\[(\d+):(\d+):(\d+(?:\.\d+)?)\] PERF OBJECTS enemies (-?\d+), player team (-?\d+), friends (-?\d+)')


PLAYER_FALL = re.compile(r'^\[(\d+):(\d+):([\d.]+)\] (UNDERGROUND player \S+ went under the ground at .*)')


def player_fall(log: str, end: float) -> str | None:
    """The first row of the local player going under the ground stamped no later than `end` (wall-clock seconds), None
    without one. Stamps are placed around `end` within half a day, so a run over midnight keeps its order."""
    with open(log, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = PLAYER_FALL.match(line)
            if m:
                late = (int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]) - _tod(end) + 43200) % 86400 - 43200
                if late <= 0:
                    return f'{m[1]}:{m[2]}:{m[3]} {m[4].strip()}'
    return None


def read_objects(log: str, window: tuple[float, float]) -> dict:
    """The plugin's PERF OBJECTS rows (what the game held: its own team counts, the living only) in `window`: each
    team's mean and max, {} on a build without them."""
    rows = []
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            for line in f:
                m = OBJECTS.search(line)
                if m and in_window(int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]), window):
                    rows.append((int(m[4]), int(m[5]), int(m[6])))
    except OSError:
        return {}
    if not rows:
        return {}
    return {name: (sum(r[i] for r in rows) / len(rows), max(r[i] for r in rows))
            for i, name in enumerate(('enemies', 'player team', 'friends'))}


def objects_text(objs: dict) -> str:
    return ', '.join(f'{k} {m:.0f} (max {x})' for k, (m, x) in objs.items())


def frame_summary(rows) -> dict:
    """The PERF rows summed. 'steps_per_frame' None on an older build, whose rows counted steps ('unit' says which)."""
    rows = [r for r in rows if r[1]]
    if not rows:
        return {}
    frames = sum(r[1] for r in rows)
    mean = sum(r[1] * r[2] for r in rows) / frames
    over20 = None if any(r[4] is None for r in rows) else sum(r[4] for r in rows)
    steps = None if any(len(r) < 7 or r[6] is None for r in rows) else sum(r[6] for r in rows)
    return {'rows': len(rows), 'frames': frames, 'mean_ms': mean, 'fps': 1000 / mean,
            'over20_pct': None if over20 is None else over20 / frames * 100, 'over33': sum(r[5] for r in rows),
            'worst_median_ms': statistics.median(r[3] for r in rows), 'worst_max_ms': max(r[3] for r in rows),
            'steps': steps, 'steps_per_frame': None if steps is None else steps / frames,
            'unit': 'frame' if steps is not None else 'step (an older build: its PERF counted steps as frames)'}


def gpu_summary(path: str) -> dict[str, tuple[float, float]]:
    """typeperf's GPU engine utilization by engine type, as Task Manager counts it: the busiest engine of the type in
    each sample (the counter's instances for one engine summed first), then its mean and 95th percentile in %."""
    try:
        with open(path, newline='', encoding='utf-8', errors='replace') as f:
            rows = list(csv.reader(f))
    except OSError:
        return {}
    if len(rows) < 2:
        return {}

    def engine(h: str) -> tuple[str, str] | None:
        m = re.search(r'(luid_\w+?_phys_\d+_eng_\d+)_engtype_([^)]+)\)', h)
        return (m[2], m[1]) if m else None
    keys = [engine(h) for h in rows[0]]
    per: dict[str, list[float]] = collections.defaultdict(list)
    for row in rows[1:]:
        eng: dict[tuple[str, str], float] = collections.Counter()
        for k, v in zip(keys, row):
            if k:
                try:
                    eng[k] += float(v)
                except ValueError:
                    pass
        busiest: dict[str, float] = {}
        for (kind, _), v in eng.items():
            busiest[kind] = max(busiest.get(kind, 0.0), v)
        for kind, v in busiest.items():
            per[kind].append(v)
    out = {}
    for k, vals in per.items():
        if vals and max(vals) > 0.5:
            vals.sort()
            out[k] = (statistics.mean(vals), vals[min(len(vals) - 1, int(len(vals) * 0.95))])
    return out


def thread_role(img: Image, stacks: list[list[str]]) -> str:
    starts = collections.Counter()
    for st in stacks:
        for s in {img.start(r) for r in map(frame_rva, st) if r is not None}:
            starts[s] += 1
    if starts[SYSTEM_UPDATE] > len(stacks) * 0.2:
        return 'game thread (System::update)'
    if starts[WINDOW_LOOP] > len(stacks) * 0.2:
        return 'window thread'
    # the main loop (at full speed mostly in its tick wait and the render fence, rarely in System::update); before the
    # roles: every xgs thread, this one too, starts in 0x3E630
    loop = sum(1 for st in stacks if any(r is not None and MAIN_LOOP[0] <= r < MAIN_LOOP[1] for r in map(frame_rva, st)))
    if loop > len(stacks) * 0.2:
        return 'game thread (main loop)'
    for fn, role in ROLES:
        if starts[fn] > len(stacks) * 0.2:
            return role
    leaf = collections.Counter(module(st[0]) for st in stacks).most_common(2)
    return 'leaf ' + ', '.join(f'{m} {c * 100 // len(stacks)}%' for m, c in leaf)


def bucket(table: tuple, ret: int) -> str:
    """The label of the last (lowest address, label) entry at or below `ret`."""
    label = table[0][1]
    for a, n in table:
        if ret >= a:
            label = n
    return label


def in_pool_join(plug: Plugins | None, frames: list[str]) -> bool:
    """A plugin frame of these is in the plugin's xgs pool join (POOL_JOIN_HOOK)."""
    return plug is not None and any(is_plugin(f) and plug.func(f, j == 0)[1] == POOL_JOIN_HOOK
                                    for j, f in enumerate(frames))


def phase_of(img: Image, st: list[str],
             plug: Plugins | None = None) -> tuple[str, int, list[int | None], list[int | None]]:
    """(phase, the index of the frame that names it, the stack's RVAs, their functions' starts) of a game thread stack:
    a System::update phase (the draw split into its parts, a phase's wait on the xgs pool apart: in 0x65F10, or in the
    plugin's join that replaces it when `plug` names the run's DLL), else the Application::Update call or the main
    loop's part it is in. With `plug` (names the plugin's frames): a stack the sampler's walk ended at one of
    CAVE_PHASES's caves is in that cave's phase."""
    rvas = [frame_rva(f) for f in st]
    starts = [img.start(r) if r is not None else None for r in rvas]
    if SYSTEM_UPDATE in starts:
        i = starts.index(SYSTEM_UPDATE)
        key = 'setup'
        for a, n in PHASES:
            if rvas[i] > a:
                key = n
        below = set(starts[:i])
        if key.startswith('setup: draw'):
            key = 'draw: ' + next((n for fn, n in DRAW_PARTS if fn in below), 'the rest')
        elif POOL_WAIT in below or in_pool_join(plug, st[:i]):
            key += ' (waiting on the xgs pool 0x65F10)'
        return key, i, rvas, starts
    if APP_FRAME in starts:
        i = starts.index(APP_FRAME)
        return bucket(APP_BUCKETS, rvas[i]), i, rvas, starts
    for i, r in enumerate(rvas):
        if r is not None and MAIN_LOOP[0] <= r < MAIN_LOOP[1]:
            return bucket(MAIN_BUCKETS, r), i, rvas, starts
    if plug is not None and len(st) >= 2 and st[-1].startswith('?') and is_plugin(st[-2]):
        cave = CAVE_PHASES.get(plug.func(st[-2], len(st) == 2)[1])
        if cave:
            return cave, len(st) - 1, rvas, starts
    return 'outside the frame loop', len(st), rvas, starts


def phase_ms(key: str, share: float, frame_ms: float | None, spf: float | None) -> str:
    """` x ms/frame` (and ` y ms/step` for a step phase) of a phase with `share` of the game thread's samples."""
    if not frame_ms:
        return ''
    out = f' {share * frame_ms:6.2f} ms/frame'
    if spf and key.split(' (')[0] in STEP_PHASES:
        out += f' {share * frame_ms / spf:6.2f} ms/step'
    return out


def phases(img: Image, stacks: list[list[str]], top: int, plug: Plugins | None = None,
           frame_ms: float | None = None, spf: float | None = None) -> list[str]:
    """The game thread by System::update phase, and below each the class whose virtual the phase loop called, or the
    plugin function it called (a hook on a vtable slot, e.g. the soldiers' Think on slot 7 in ai_update). With the
    mean frame and the steps a frame: each phase's ms a frame, and a step phase's ms a step."""
    plug = plug or Plugins(None)
    ph = collections.Counter()
    below: dict[str, collections.Counter] = collections.defaultdict(collections.Counter)
    for st in stacks:
        key, i, rvas, starts = phase_of(img, st, plug)
        ph[key] += 1
        # the outermost plugin frame when the phase reached the plugin before any EDF.dll function: the plugin's
        # time, not the phase's own (the measurement probes, perf_probe.cpp, only time and call through)
        hook = None
        below_end = i
        for j in range(i - 1, -1, -1):
            if rvas[j] is not None:
                break
            if is_plugin(st[j]):
                name = plug.func(st[j], j == 0)[1]
                if 'perfprobe' in name:
                    continue
                # The slot-5 wrapper calls the object's original virtual before maintaining
                # its grid entry. Keep the native class visible for that part of the call.
                if name == 'crew::UpdateObject' and j > 0 and rvas[j - 1] is not None:
                    below_end = j
                    break
                hook = '[plugin] ' + name
                break
        chain = [img.name(s) for s in reversed(starts[:i]) if s is not None][:2]
        if hook:
            label = hook
        elif chain:
            label = ' > '.join(chain) + (' [plugin below]' if any(is_plugin(f) for f in st[:below_end]) else '')
        else:
            label = '(in the phase itself / system code)'
        below[key][label] += 1
    n = len(stacks)
    out = []
    for k, v in ph.most_common():
        out.append(f'- {v / n * 100:5.1f}%{phase_ms(k, v / n, frame_ms, spf)} {k}')
        for c, m in below[k].most_common(top // 2):
            out.append(f'  - {m / n * 100:5.1f}%{phase_ms(k, m / n, frame_ms, spf)} {c}')
    return out


def plugin_owns(plug: 'Plugins', st: list[str]) -> bool:
    """Whether a sample is the plugin's own work: its deepest plugin frame (the measurement probes not counted) is not a
    hook that only calls through to the game (a *Hook whose callee, the next frame leafward, is EDF.dll: the stock Think
    under ThinkHook, the stock render under RenderHook). What the plugin's own code calls in the game counts: the
    deepest plugin frame is then that code, not the hook."""
    for j, f in enumerate(st):
        if not is_plugin(f):
            continue
        name = plug.func(f, j == 0)[1]
        if 'perfprobe' in name:
            continue
        forwards = 'Hook' in name or name == 'crew::UpdateObject'
        return not (forwards and j > 0 and frame_rva(st[j - 1]) is not None)
    return False


def plugin_functions(plug: Plugins, stacks: list[list[str]], top: int, frame_ms: float | None) -> list[str]:
    """The plugin's functions on a thread: inclusive (on the stack at all) and self (the deepest frame outside the
    system DLLs, so the system calls below it count but EDF.dll work it called does not), as a share of the thread's
    samples and ms of each frame (share x mean frame time; meaningful for the game thread)."""
    n = len(stacks)
    incl: collections.Counter = collections.Counter()
    selfc: collections.Counter = collections.Counter()
    names: dict[str, str] = {}
    for st in stacks:
        seen = set()
        own: str | bool | None = None
        for j, f in enumerate(st):
            if not is_plugin(f):
                if own is None and frame_rva(f) is not None:
                    own = False   # EDF.dll is deepest: the sample is the game's
                continue
            key, name = plug.func(f, j == 0)
            if 'perfprobe' in name:
                continue   # the measurement probes only time and call through: what is below them is not theirs
            names[key] = name
            seen.add(key)
            if own is None:
                own = key
        if own:
            selfc[own] += 1
        for k in seen:
            incl[k] += 1
    if not incl:
        return ['no plugin frames']
    anyp = sum(1 for st in stacks if any(is_plugin(f) and 'perfprobe' not in plug.func(f, j == 0)[1]
                                         for j, f in enumerate(st)))
    ownp = sum(1 for st in stacks if plugin_owns(plug, st))

    def row(k: str, c: int) -> str:
        ms = f' {c / n * frame_ms:6.2f} ms/frame' if frame_ms else ''
        label = names[k] if names[k] == k else f'{names[k]} ({k})'
        return f'- {c / n * 100:5.1f}%{ms} {label}'
    ms = f', {anyp / n * frame_ms:.2f} ms/frame' if frame_ms else ''
    own_ms = f', {ownp / n * frame_ms:.2f} ms/frame' if frame_ms else ''
    out = [f'the plugin on the stack (the measurement probes not counted): {anyp / n * 100:.1f}%{ms}',
           f"the plugin's own work (not the game's own under a hook that only calls through): {ownp / n * 100:.1f}%{own_ms}",
           '', 'inclusive:', '']
    out += [row(k, c) + f' (self {selfc[k] / n * 100:.1f}%)' for k, c in incl.most_common(top)]
    out += ['', 'self (system calls below included):', '']
    out += [row(k, c) for k, c in selfc.most_common(top)]
    return out


def phase_metrics(img: Image, stacks: list[list[str]], plug: Plugins, frame_ms: float, spf: float | None) -> dict:
    """The game thread's phases as numbers (metrics.json, the scaling table): a step phase's ms a step (the share of
    the samples times the mean frame over the steps a frame; ms a frame without the steps a frame), the draw's ms a
    frame (its parts together), the plugin's own work a frame (plugin_owns) and the plugin's Think hooks a step (a
    sample with a plugin function named *Think* on it, the measurement probes not counted)."""
    n = len(stacks)
    if not n or not frame_ms:
        return {}
    per = frame_ms / spf if spf else frame_ms
    ph: collections.Counter = collections.Counter()
    own = think = 0
    for st in stacks:
        key = phase_of(img, st, plug)[0]
        ph['draw' if key.startswith('draw: ') else key.split(' (')[0]] += 1
        own += plugin_owns(plug, st)
        think += any(is_plugin(f) and 'Think' in (nm := plug.func(f, j == 0)[1]) and 'perfprobe' not in nm
                     for j, f in enumerate(st))
    out = {f'{k} ms/step': ph[k] / n * per for k in STEP_PHASES}
    out['draw ms/frame'] = ph['draw'] / n * frame_ms
    out['plugin own ms/frame'] = own / n * frame_ms
    out['plugin Think ms/step'] = think / n * per
    return out


def thread_detail(img: Image, stacks: list[list[str]], top: int) -> list[str]:
    n = len(stacks)
    selfc = collections.Counter()
    callers: dict[int, collections.Counter] = collections.defaultdict(collections.Counter)
    incl = collections.Counter()
    leaf_via: dict[str, collections.Counter] = collections.defaultdict(collections.Counter)
    plugin = 0
    for st in stacks:
        starts = [img.start(r) if (r := frame_rva(f)) is not None else None for f in st]
        edf = [s for s in starts if s is not None]
        if edf:
            selfc[edf[0]] += 1
            callers[edf[0]][img.name(edf[1]) if len(edf) > 1 else '-'] += 1
        for s in set(edf):
            incl[s] += 1
        if frame_rva(st[0]) is None:
            leaf_via[module(st[0])][' < '.join(img.name(s) for s in edf[:2]) or '(no EDF frame)'] += 1
        plugin += any(is_plugin(f) for f in st)
    out = [f'plugin frames on the stack (the measurement probes included): {plugin / n * 100:.1f}%', '', 'self (deepest EDF.dll function, system calls '
           'below it included):', '']
    out += [f'- {c / n * 100:5.1f}% {img.name(f)} <- ' + ', '.join(f'{k} {v}' for k, v in callers[f].most_common(3))
            for f, c in selfc.most_common(top)]
    out += ['', 'inclusive:', '']
    out += [f'- {c / n * 100:5.1f}% {img.name(f)}' for f, c in incl.most_common(top)]
    out += ['', 'leaves outside EDF.dll, by the EDF functions that called them:', '']
    for mod, via in sorted(leaf_via.items(), key=lambda kv: -sum(kv[1].values()))[:6]:
        out.append(f'- {sum(via.values()) / n * 100:5.1f}% {mod}: ' +
                   '; '.join(f'{k} {v}' for k, v in via.most_common(3)))
    return out


def edf_dll() -> str:
    import gamedir
    return os.path.join(gamedir.find_or_dev(), 'EDF.dll')


def calls_warning(modes: set[int]) -> str:
    recorded = '、'.join(str(m) for m in sorted(modes) if m)
    return f'D3D11 调用记录开着（模式 {recorded}）：帧时偏慢，不能和没开的局比'


def report(run_dir: str, top: int = 20, img: Image | None = None) -> str:
    with open(os.path.join(run_dir, 'run.json'), encoding='utf-8') as f:
        run = json.load(f)
    cw = tuple(run['windows']['cpu'])
    secs = cw[1] - cw[0]
    out = [f'# {run["scenario"]}' + (f' ({run["variant"]})' if run.get('variant') else ''), '',
           f'DLL {run.get("dll") or "(installed)"} sha256 {run.get("sha256", "?")[:16]}; clean window {secs:.0f} s, '
           f'{run["warm"]:.0f} s into the mission, Debug=1 (the shipped default)' + (f'; stacks {run["windows"]["stacks"][1] - run["windows"]["stacks"][0]:.0f} s'
                                                       if run['windows'].get('stacks') else ''), '']
    if run.get('d3dCalls', 0):
        out.extend([calls_warning({run['d3dCalls']}), ''])
    log = os.path.join(run_dir, 'vehiclecrew.log')
    fs = frame_summary(read_perf(log, cw))
    out.append('## Frames (clean window)')
    out.append('')
    if fs:
        out.append(f'{fs["frames"]} {fs["unit"]}s: mean {fs["mean_ms"]:.2f} ms ({fs["fps"]:.1f} a second), over 20 ms '
                   + (f'{fs["over20_pct"]:.2f}%' if fs['over20_pct'] is not None else 'n/a (older build)')
                   + f', over 33 ms {fs["over33"]}, worst of each 5 s: median {fs["worst_median_ms"]:.1f} ms, '
                   f'max {fs["worst_max_ms"]:.1f} ms')
        if fs['steps_per_frame'] is not None:
            out.append(f'{fs["steps"]} steps: {fs["steps_per_frame"]:.2f} a frame, {fs["steps"] / (fs["frames"] * fs["mean_ms"] / 1000):.1f} a second '
                       '(59.94 a second is the game\'s full speed; a frame steps at most 3 times)')
    else:
        out.append('no PERF rows in the window (Debug=1 not on, or the window too short)')
    note = pacing_note(read_pacing(log))
    if note:
        out += ['', note]
    objs = read_objects(log, cw)
    if objs:
        out += ['', 'Living objects (the game\'s team counts, mean over the window): ' + objects_text(objs)]
    split = read_frame_split(log, cw)
    if split:
        n = split['frames']
        out += ['', f'## Frame split (PerfProbe=1; {n} frames, {split["no step"]} without a step)', '',
                '| part | ms a frame |', '|---|---|']
        out += [f'| {k} | {split[k]:.2f} |' for k in FRAME_PARTS if k not in ('a step', 'without steps')]
        out += ['', f'A step: {split["a step"]:.2f} ms. A frame without its steps and its tail (tick wait included '
                f'there): {split["without steps"]:.2f} ms: the floor of a frame that steps nothing, n = 0 (cpu-11), '
                f'at most {1000 / split["without steps"]:.0f} frames a second on this thread alone.'
                if split['without steps'] else '']
    work = read_plugin_work(log, cw)
    if work:
        out += ['', '## Plugin entry timings (inclusive)', '',
                'Enemy walks include visitor work and may overlap registry entries. Worker time sums across threads.',
                'DamageObservers measures the game thread before and after native damage processing. '
                'DamageNumbers includes the additional HUD notifications for allies.',
                '', '| pass | function | calls | ms/frame | ms/step |', '|---|---|---:|---:|---:|']
        for (kind, name), (calls, ms, frames, steps) in sorted(work.items(), key=lambda item: -item[1][1]):
            per_frame = f'{ms / frames:.4f}' if frames else '—'
            per_step = f'{ms / steps:.4f}' if steps else '—'
            out.append(f'| {kind} | {name} | {calls} | {per_frame} | {per_step} |')
    havok = read_havok(log, cw)
    if havok:
        out += ['', '## Havok task graphs (direct timing, including waits)', '']
        out += [f'- {phase}: {count} calls, {mean:.2f} ms/call (worst {worst:.2f})'
                for phase, (count, mean, worst) in havok.items()]
    mt = read_npc_parallel(log, cw)
    if mt:
        out += ['', f"## Soldiers' Think (NpcParallelThink {mt['mode']}, {mt['threads']} threads)", '',
                '| part | ms a step |', '|---|---|']
        out += [f'| {k} | {mt[k]:.3f} |' for k in NPC_PARALLEL_TIMES]
        out += ['', f"{mt['decided']:.1f} soldiers decided a step; kept answers {mt['kept']:,}, asked at apply "
                f"{mt['asked at apply']:,} (stale {mt['stale']:,}, no intent {mt['no intent']:,}); "
                f"faults {mt['faults']}; shadow differs {mt['differs']:,} of {mt['shadowed']:,}.",
                '', 'Asked again at apply by ask: ' + ', '.join(f'{k} {v:,}' for k, v in mt['by ask'].items()) +
                '; by cause: ' + ', '.join(f'{k} {v:,}' for k, v in mt['by cause'].items()) +
                '; kept answers unused: ' + ', '.join(f'{k} {v:,}' for k, v in mt['unused'].items()) + '.']
    collide = read_collide(log, cw)
    if collide:
        n, construct_ms = collide['construct']
        dispatches, dispatch_ms = collide['dispatch']
        sleeps, sleep_ms = collide['sleep']
        if n:
            out += ['', '## Havok first build (collision graph)', '',
                    f'- Construction and pre-collision callbacks: {construct_ms / n:.3f} ms/build ({n} calls)',
                    f'- Queue dispatch and execution: {dispatch_ms / n:.3f} ms/build ({dispatches} dispatches)',
                    f'- Main-thread mode-0 event wait within dispatch: {sleep_ms / n:.3f} ms/build '
                    f"({sleeps} waits, {collide['mode0']}/{dispatches} dispatches used mode 0)"]
    tasks = read_collide_tasks(log, cw)
    if tasks:
        out += ['', '## Sampled Havok collision tasks (PerfProbe=2)', '',
                f"{tasks['complete']}/{tasks['graphs']} graphs timed every concrete node. "
                f"Main thread event wait across sampled graphs: {tasks['wait_ms']:.2f} ms.", '',
                '| Task | Calls | Worker calls | Callback time (ms) | Worker callbacks overlapping main wait (ms) |',
                '|---|---:|---:|---:|---:|']
        for name, (calls, workers, work, overlap) in sorted(tasks['tasks'].items(), key=lambda item: -item[1][3]):
            out.append(f'| {name} | {calls} | {workers} | {work:.2f} | {overlap:.2f} |')
        if tasks['chains']:
            out += ['', 'Last-finishing observed dependency chains:', '']
            out += [f"- {' → '.join(chain)}: {count} graphs" for chain, count in tasks['chains'].most_common(4)]
    post_collide = read_post_collide(log, cw)
    if post_collide:
        out += ['', '## Sampled PostCollide event dispatch (PerfProbe=2)', '',
                f"{post_collide['graphs']} graphs: {post_collide['dispatches']} dispatches, "
                f"{post_collide['dispatch_ms']:.2f} ms in command dispatch, "
                f"{post_collide['signal_ms']:.2f} ms in the PostCollide signal, "
                f"{post_collide['dropped']} listener calls omitted by the bucket limit."]
        if post_collide['commands']:
            out += ['', 'Command kinds: ' + ', '.join(f'{kind} × {count}'
                    for kind, count in post_collide['commands'].most_common()), '']
        if post_collide['listeners']:
            out += ['', '| Event type | Listener RVA | Calls | Inclusive callback time (ms) |',
                    '|---|---|---:|---:|']
            for (kind, callback), (calls, elapsed) in sorted(post_collide['listeners'].items(),
                                                             key=lambda item: -item[1][1]):
                name = f'0x{callback:x}' if callback else 'Outside EDF.dll'
                out.append(f'| {kind} | {name} | {calls} | {elapsed:.2f} |')
    render = read_render(log, cw)
    if render:
        sub = ' / '.join(f'{v:.0f}' for v in render['submits'])
        out += ['', f'## Render thread (PerfProbe=1; {render["presents"]} presents)', '',
                f'- Present call {render["call_ms"]:.2f} ms (worst {render["call_worst"]:.2f}), '
                f'{render["apart_ms"]:.2f} ms apart (worst {render["apart_worst"]:.2f})',
                f'- input sample to Present: {render["own_ms"]:.1f} ms from the frame\'s own sample, '
                f'{render["stepped_ms"]:.1f} ms (worst {render["stepped_worst"]:.1f}) from the sample its scene was '
                f'stepped with, two frames back; {render["unpaired"]} presents unpaired',
                f'- draw submits a frame by pass 0 / 1 / 2 / 3 / 4 / other: {sub}; mesh draws a frame '
                f'{render["meshes"]:.0f}']
    gpu = read_gpu(log, cw)
    if gpu:
        out += [f'- occlusion query reads a frame {gpu["queries"]:.1f} ({gpu["pending"]:.1f} not in yet, '
                f'{gpu["waits"]:.1f} waiting), {gpu["query_ms"]:.3f} ms (waiting {gpu["wait_ms"]:.3f}, worst call '
                f'{gpu["query_worst"]:.2f}); skin palettes a frame {gpu["palettes"]:.1f}, {gpu["palette_ms"]:.3f} ms '
                f'(gpu-5, gpu-6)']
    visible = read_visible(log, cw)
    if visible:
        out += [f'- Umbra a frame: {visible["collects"]:.1f} collects, {visible["visible"]:.0f} objects found (view 0 '
                f'{visible["view0"]:.0f}, view 1 {visible["view1"]:.0f}, other {visible["other"]:.0f}); skinned '
                f'instances a frame {visible["skinned"]:.0f} (distinct poses given a palette)']
    census = read_census(log, cw)
    if census:
        out += ['', '## Object census (PerfProbe=1, sampled every 0.5 s)', ''] + census_text(census)
    pm = presentmon_summary(os.path.join(run_dir, 'presentmon.csv'))
    if pm:
        out += ['', f'## Display (PresentMon, {pm["presents"]} presents)', '',
                (f'- between display changes {pm["change_mean"]:.2f} ms (95th {pm["change_p95"]:.2f}, 99th '
                 f'{pm["change_p99"]:.2f}, n={pm["change_count"]})' if pm["change_count"] else '- display changes N/A'),
                (f'- until displayed {pm["until_mean"]:.2f} ms (95th {pm["until_p95"]:.2f}, 99th '
                 f'{pm["until_p99"]:.2f}, n={pm["until_count"]})' if pm["until_count"] else '- until displayed N/A'),
                f'- not displayed {pm["dropped"]}',
                '- present modes: ' + ', '.join(f'{k} {v}' for k, v in pm['modes'].items())]
    net = read_net(log, cw, secs)
    coop = read_coop(os.path.join(run_dir, 'coop.log'), cw)
    if net or coop:
        out += ['', '## Online (the clean window)', '']
        if net:
            for (way, key), (m, b) in sorted(net['channels'].items(), key=lambda kv: -kv[1][1]):
                out.append(f'- {way} {key}: {m:.1f} messages, {b / 1024:.2f} KB a second')
            out.append(f'- NetId world walks: {net["walks"]} ({net["walk_ms"]:.1f} ms in all, '
                       f'{net["walks_a_frame"]:.2f} a frame)')
        if coop:
            out.append(f'- EDF6Coop: game sends {statistics.mean(r[0] for r in coop):.0f} kbps (busiest second '
                       f'{max(r[1] for r in coop):.0f}), wire up {statistics.mean(r[3] for r in coop):.0f} / down '
                       f'{statistics.mean(r[4] for r in coop):.0f} kbps, {max(r[2] for r in coop)} players')
    loads = read_loads(log)
    if loads:
        out += ['', '## Mission load (hitch-5)', ''] + loads_text(loads)
    metrics = {'scenario': run['scenario'], 'population': run.get('population'), 'frames': fs, 'objects': objs,
               'frame_split': split, 'render': render, 'gpu': gpu, 'visible': visible, 'census': census, 'phases': {}}
    cpu = read_cpu(os.path.join(run_dir, 'cpu.txt')) if os.path.exists(os.path.join(run_dir, 'cpu.txt')) else {}
    stacks_path = os.path.join(run_dir, 'stacks.txt')
    timed = read_timed_samples(stacks_path) if os.path.exists(stacks_path) else {}
    samples = {t: [st for _, st in v] for t, v in timed.items()}
    if samples and img is None:
        img = Image(run.get('edf_dll') or edf_dll())
    # the run's own build, if the file is still the one measured: its PDB names the plugin's frames
    plug = Plugins(run.get('dll'), run.get('sha256'))
    roles = {t: thread_role(img, s) for t, s in samples.items() if len(s) >= 20} if samples else {}
    out += ['', '## Threads (clean window: CPU, % of one core)', '']
    if cpu:
        total = cpu.pop('total', sum(cpu.values()))
        secs = sampled_s(run)
        out.append(f'process {total / 1000:.1f} s CPU in {secs:.0f} s ({total / 10 / secs:.0f}% of one core)')
        out.append('')
        for t, ms in sorted(cpu.items(), key=lambda kv: -kv[1])[:10]:
            if ms < secs * 10:   # under 1% of a core
                break
            out.append(f'- {t}: {ms / 10 / secs:5.1f}%  {roles.get(t, "")}')
    gpu = gpu_summary(os.path.join(run_dir, 'gpu.csv'))
    if gpu:
        out += ['', '## GPU engines (utilization: mean, 95th percentile)', '']
        out += [f'- {k}: {m:.0f}% / {p:.0f}%' for k, (m, p) in sorted(gpu.items(), key=lambda kv: -kv[1][0])]
    if cpu:
        busiest = max(cpu.items(), key=lambda kv: kv[1])
        hint = (f'thread {busiest[0]} ({roles.get(busiest[0], "?")}) runs {busiest[1] / 10 / secs:.0f}% of a core: '
                'CPU-bound on it' if busiest[1] / 10 / secs > 85 else
                'no thread is near a full core: the frames wait (GPU, the pacing, or locks); see GPU and the stacks')
        out += ['', f'**Bottleneck hint:** {hint}']
    if samples:
        total_n = sum(len(s) for s in samples.values())
        out += ['', f'## Stacks ({total_n} samples)', '']
        # The profiler attaches after the clean FPS run. A new wave may have arrived
        # in between, and sampling itself can also change the number of steps per frame.
        stack_window = run['windows'].get('stacks')
        stack_fs = frame_summary(read_perf(log, tuple(stack_window))) if stack_window else {}
        metrics['stack_frames'] = stack_fs
        stack_ms = stack_fs.get('mean_ms') if stack_fs.get('unit') == 'frame' else None
        spf = stack_fs.get('steps_per_frame')
        if stack_ms:
            out += [f"Stack estimates use the {stack_fs['frames']} {stack_fs['unit']}s in the sampling window "
                    f"({stack_ms:.2f} ms per {stack_fs['unit']}).", '']
        else:
            out += ['Frame timing is unavailable for the stack window. Only sample shares are available.', '']
        for t in sorted(samples, key=lambda t: -len(samples[t]))[:4]:
            s = samples[t]
            out += [f'### thread {t}: {len(s)} samples ({len(s) / total_n * 100:.0f}%), {roles.get(t, "")}', '']
            if roles.get(t, '').startswith('game thread'):
                out += ['Phase estimates', ''] + phases(img, s, top, plug, stack_ms, spf) + ['']
                if stack_ms and not metrics['phases']:
                    metrics['phases'] = phase_metrics(img, s, plug, stack_ms, spf)
                out += ['#### Plugin functions (game thread)', ''] + plugin_functions(
                    plug, s, top, stack_ms) + ['']
                slow = read_slow(log)
                hitches = read_hitches(log)
                if hitches:
                    out += [f'#### Hitches ({len(hitches)} frames of 1 s and more)', ''] + [
                        f'- {x}' for x in hitch_lines(hitches)] + ['']
                inside = in_slow(timed[t], slow)
                if inside:
                    out += [f'#### Inside the slow frames ({len(slow)} SLOW FRAME rows in the run, {len(inside)} of '
                            'the thread\'s samples in one)', '', 'by phase:', ''] + phases(img, inside, top, plug)
                    out += [''] + thread_detail(img, inside, top) + ['']
            out += thread_detail(img, s, top) + ['']
    text = '\n'.join(out) + '\n'
    with open(os.path.join(run_dir, 'report.md'), 'w', encoding='utf-8') as f:
        f.write(text)
    with open(os.path.join(run_dir, 'metrics.json'), 'w', encoding='utf-8') as f:
        json.dump(metrics, f, indent=1, default=str)
    return text


def _table_data(directory: str, filename: str) -> dict | None:
    """An interrupted launch may have left a missing or partially written file."""
    try:
        with open(os.path.join(directory, filename), encoding='utf-8') as f:
            data = json.load(f)
    except (OSError, ValueError):
        return None
    return data if isinstance(data, dict) else None


def ab_table(run_dirs: list[str]) -> str:
    rows = []
    modes = set()
    unusable = []
    for d in run_dirs:
        run = _table_data(d, 'run.json') or {}
        modes.add(run.get('d3dCalls', 0))
        turret = run.get('turret_sha256')
        turret = f'{turret[:8]} ({run.get("turret_source", "?")})' if turret else run.get('turret_source', '?')
        name = os.path.basename(os.path.normpath(d))
        if 'cpu' not in run.get('windows', {}):
            rows.append((run.get('variant', '?'), name, {}, None, {}, turret))
            continue
        if why := perf_standard.unfit(run):
            unusable.append(f'- unusable: {name}: {why}')
            name += ' (unusable)'
        cw = tuple(run['windows']['cpu'])
        fs = frame_summary(read_perf(os.path.join(d, 'vehiclecrew.log'), cw))
        cpu = read_cpu(os.path.join(d, 'cpu.txt')) if os.path.exists(os.path.join(d, 'cpu.txt')) else {}
        secs = sampled_s(run)
        objs = read_objects(os.path.join(d, 'vehiclecrew.log'), cw)
        rows.append((run.get('variant', '?'), name, fs, cpu.get('total', 0) / 10 / secs if cpu else None,
                     objs, turret))
    out = ['| variant | run | mean ms | steps a frame | over 20 ms | over 33 ms | worst of 5 s (median) | process CPU '
           '(% of a core) | living objects | AutoTurret |', '|---|---|---|---|---|---|---|---|---|---|']
    if any(modes):
        out[:0] = [calls_warning(modes), '']
    for v, name, fs, c, objs, turret in sorted(rows, key=lambda r: (r[0], r[1])):
        if not fs:
            out.append(f'| {v} | {name} | ' + ('no PERF rows' if c is not None else 'not sampled') +
                       f' | | | | | {"" if c is None else f"{c:.0f}"} | | {turret} |')
            continue
        o20 = f'{fs["over20_pct"]:.2f}%' if fs['over20_pct'] is not None else 'n/a'
        spf = f'{fs["steps_per_frame"]:.2f}' if fs['steps_per_frame'] is not None else 'n/a (counted steps)'
        out.append(f'| {v} | {name} | {fs["mean_ms"]:.2f} | {spf} | {o20} | {fs["over33"]} | {fs["worst_median_ms"]:.1f} | '
                   f'{c or 0:.0f} | {objects_text(objs)} | {turret} |')
    if unusable:
        out.extend(['', *unusable])
    return '\n'.join(out) + '\n'


# The scaling table's columns: (heading, a leg's metrics.json -> the value or None).
SCALING_COLUMNS = (
    ('frame ms', lambda m: (m.get('frames') or {}).get('mean_ms')),
    ('step ms', lambda m: (m.get('frame_split') or {}).get('a step')),
    *((f'{p} ms/step', lambda m, p=p: (m.get('phases') or {}).get(f'{p} ms/step'))
      for p in ('ai_update', 'pre_update', 'object_update', 'havok_update')),
    ('draw ms/frame', lambda m: (m.get('frame_split') or {}).get('draw', (m.get('phases') or {}).get('draw ms/frame'))),
    ('plugin Think ms/step', lambda m: (m.get('phases') or {}).get('plugin Think ms/step')),
    ('plugin own ms/frame', lambda m: (m.get('phases') or {}).get('plugin own ms/frame')),
    ('mesh draws', lambda m: (m.get('render') or {}).get('meshes')),
    ('umbra visible', lambda m: (m.get('visible') or {}).get('visible')),
    ('skinned', lambda m: (m.get('visible') or {}).get('skinned')),
    ('scene objects', lambda m: (m.get('census') or {}).get('scene_objects')),
)


def _fit(xs: list[float], ys: list[float]) -> float | None:
    """The least-squares slope of ys over xs; None under two distinct xs."""
    if len(xs) < 2 or len(set(xs)) < 2:
        return None
    mx, my = statistics.mean(xs), statistics.mean(ys)
    return sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sum((x - mx) ** 2 for x in xs)


def scaling_table(run_dirs: list[str]) -> str:
    """summary.md's scaling table (bench legs, or any legs with enemies): a row a leg by its live enemies (the
    window's mean of PERF OBJECTS), each column from the leg's metrics.json (perf_report.report writes it); then the
    least-squares slope in ms (or count) per 1000 enemies and the log-log exponent (1: linear, 2: quadratic). A leg
    whose population was not held (run.json population.held false) is marked and left out of the fits; '' without two
    legs to fit."""
    legs = []
    for d in run_dirs:
        try:
            with open(os.path.join(d, 'metrics.json'), encoding='utf-8') as f:
                m = json.load(f)
        except (OSError, ValueError):
            continue
        objs = m.get('objects') or {}
        if not objs.get('enemies'):
            continue
        pop = m.get('population') or {}
        legs.append((objs['enemies'][0], os.path.basename(d), pop, m))
    if not legs:
        return ''
    legs.sort(key=lambda r: r[0])
    head = '| leg | enemies | held | ' + ' | '.join(c for c, _ in SCALING_COLUMNS) + ' |'
    out = ['## Scaling (by live enemies; slope: per 1000 enemies)', '', head,
           '|' + '---|' * (3 + len(SCALING_COLUMNS))]
    for enemies, name, pop, m in legs:
        held = ('yes' if pop.get('held') else f'**no** (want {pop.get("want")})') if pop else ''
        cells = []
        for _, get in SCALING_COLUMNS:
            v = get(m)
            cells.append('' if v is None else f'{v:.2f}')
        out.append(f'| {name} | {enemies:.0f} | {held} | ' + ' | '.join(cells) + ' |')
    fit = [(e, m) for e, _, pop, m in legs if not pop or pop.get('held', True)]
    slopes, exps = [], []
    for _, get in SCALING_COLUMNS:
        pts = [(e, get(m)) for e, m in fit if get(m) is not None and e > 0]
        s = _fit([e for e, _ in pts], [v for _, v in pts])
        slopes.append('' if s is None else f'{s * 1000:+.2f}')
        logs = [(math.log(e), math.log(v)) for e, v in pts if v > 0]
        b = _fit([x for x, _ in logs], [y for _, y in logs])
        exps.append('' if b is None else f'{b:.2f}')
    if len(fit) >= 2:
        out.append('| slope per 1000 | | | ' + ' | '.join(slopes) + ' |')
        out.append('| log-log exponent | | | ' + ' | '.join(exps) + ' |')
    return '\n'.join(out) + '\n'


def flip_table(run_dirs: list[str], flip: list[str]) -> str:
    """summary.md's A/B of perfrun --flip (one launch, the variants' windows by turns): a row a scenario and column,
    A's and B's means over their windows (metrics.json) and B as a share of A. Windows of one launch, the same
    population, the halves interleaved: a change of the machine or the fight over the run falls on both."""
    # Keep the round from the folder name even when a leg is missing.
    # Pairing by position after filtering would shift every later pair.
    groups = {}
    occurrences = collections.Counter()
    missing, left = [], []

    def add(key, number, variant, metrics, why):
        pair = groups.setdefault(key, {}).setdefault(number, {})
        if variant in pair:
            why = f'duplicate {variant} run folder'
        pair[variant] = metrics, why

    for d in run_dirs:
        name = os.path.basename(os.path.normpath(d))
        label = re.fullmatch(r'(.+)-([AB])(\d+)(?:-(\d+))?', name)
        run = _table_data(d, 'run.json')
        if not run:
            missing.append((name, label))
            continue
        variant = run.get('variant')
        if variant not in ('A', 'B'):
            continue
        key = run.get('scenario', '?'), run.get('group') or 0
        occurrences[key, variant] += 1
        number = int(label[3]) if label else occurrences[key, variant]
        metrics = _table_data(d, 'metrics.json')
        problems = [perf_standard.unfit(run)]
        if not metrics:
            problems.append('no metrics')
        if label and label[2] != variant:
            problems.append('variant does not match the run folder')
        add(key, number, variant, metrics, '; '.join(filter(None, problems)))

    # A missing run.json has no group. leg_names appends -2, -3, ... for
    # repeated occurrences of the same scenario, independently of the round.
    for name, label in missing:
        if label:
            keys = sorted(key for key in groups if key[0].replace(':', '_') == label[1])
            index = int(label[4] or 1) - 1
            if 0 <= index < len(keys):
                add(keys[index], int(label[3]), label[2], None, 'no run.json')
                continue
        left.append(f'- left out: 未知 {name}: no run.json')
    out = [f'## A/B in one launch (B: {"; ".join(flip)})', '',
           '| scenario | windows A / B | enemies A / B | ' + ' | '.join(c for c, _ in SCALING_COLUMNS) + ' |',
           '|' + '---|' * (3 + len(SCALING_COLUMNS))]
    for (scenario, group), rounds in groups.items():
        scenario = perf_standard.group_name(scenario, group)
        included = []
        for number, pair in sorted(rounds.items()):
            reasons = [pair[v][1] if v in pair else f'no {v} run folder' for v in 'AB']
            if any(reasons):
                left.append(f"- left out: {scenario} pair {number}: " + '; '.join(filter(None, reasons)))
                continue
            included.append((pair['A'][0], pair['B'][0]))

        def means(get):
            # Optional counters must also come from the same rounds.
            values = [(get(a), get(b)) for a, b in included]
            both = [(x, y) for x, y in values if x is not None and y is not None]
            if not both:
                return None, None
            return tuple(statistics.mean(side) for side in zip(*both))

        enemies = means(lambda m: ((m.get('objects') or {}).get('enemies') or [None])[0])
        cells = []
        for _, get in SCALING_COLUMNS:
            va, vb = means(get)
            if va is None or vb is None:
                cells.append('')
            else:
                cells.append(f'{va:.2f} / {vb:.2f}' + (f' ({vb / va * 100:.0f}%)' if va else ''))
        pop = ' / '.join('' if e is None else f'{e:.0f}' for e in enemies) if included else ''
        out.append(f'| {scenario} | {len(included)} / {len(included)} | {pop} | ' + ' | '.join(cells) + ' |')
    if left:
        out.extend(['', *left])
    return '\n'.join(out) + '\n'


LOADTIME_HEAD = re.compile(r' LOADTIME mission=(-?\d+) n=(\d+) ms=(\d+) from=(\w+)')
LOADTIME_KV = re.compile(r'(\w+)=(-?\d+(?:\.\d+)?)')


def read_loadtime(log: str) -> list[dict]:
    """The LOADTIME rows of a plugin log, one dict a load: mission, n, ms, from, the stages (stage_<name> ms; the
    workers' by kind under 'kinds'), worker_n / worker_ms / wall, the five slowest ('slow': [(ms, path)]), the process
    (cpu_ms, io_read_mb, private_mb, handles), the caches (vs, vs_dup, ps, ...) and the first 10 s (first_frames,
    first_worst, first_over50, first_over100)."""
    loads: list[dict] = []
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            lines = f.read().splitlines()
    except OSError:
        return loads
    for line in lines:
        if ' LOADTIME ' not in line:
            continue
        m = LOADTIME_HEAD.search(line)
        if m:
            loads.append({'mission': int(m[1]), 'n': int(m[2]), 'ms': float(m[3]), 'from': m[4], 'kinds': {},
                          'slow': []})
            continue
        if not loads:
            continue
        load = loads[-1]
        rest = line.split(' LOADTIME ', 1)[1]
        kv = {k: float(v) for k, v in LOADTIME_KV.findall(rest)}
        if rest.startswith('stage worker ext='):
            ext = rest.split('ext=', 1)[1].split()[0]
            load['kinds'][ext] = (int(kv.get('n', 0)), kv.get('ms', 0.0))
        elif rest.startswith('stage worker-total'):
            load['worker_n'], load['worker_ms'], load['wall'] = int(kv.get('n', 0)), kv.get('ms', 0.0), kv.get('wall', 0.0)
        elif rest.startswith('stage '):
            load['stage_' + rest.split()[1]] = kv.get('ms', 0.0)
        elif rest.startswith('slow '):
            parts = rest.split(' ', 2)
            if len(parts) == 3:
                load['slow'].append((float(parts[1]), parts[2]))
        elif rest.startswith('process '):
            load.update(kv)
        elif rest.startswith('caches '):
            load.update(kv)
        elif rest.startswith('first10s '):
            load.update({'first_' + k: v for k, v in kv.items()})
    return loads


def slope(xs: list[float], ys: list[float]) -> float | None:
    """The least-squares growth of ys a step of xs; None under 3 points."""
    if len(xs) < 3:
        return None
    mx, my = statistics.fmean(xs), statistics.fmean(ys)
    den = sum((x - mx) ** 2 for x in xs)
    return sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / den if den else None


LOADTIME_COLUMNS = (('n', 'n', '{:.0f}'), ('mission', 'row', '{:.0f}'), ('ms', 'ms', '{:.0f}'),
                    ('stage_preload', 'preload', '{:.0f}'), ('stage_to-first-frame', 'to frame', '{:.0f}'),
                    ('worker_ms', 'workers', '{:.0f}'), ('cpu_ms', 'cpu', '{:.0f}'), ('io_read_mb', 'io MB', '{:.0f}'),
                    ('private_mb', 'private', '{:.0f}'), ('handles', 'handles', '{:.0f}'), ('vs', 'vs', '{:.0f}'),
                    ('ps', 'ps', '{:.0f}'), ('il', 'il', '{:.0f}'), ('vs_dup', 'vs dup', '{:.0f}'),
                    ('ps_dup', 'ps dup', '{:.0f}'), ('il_dup', 'il dup', '{:.0f}'), ('resmap', 'resmap', '{:.0f}'),
                    ('first_worst', 'worst 10s', '{:.0f}'), ('first_over100', '>100ms', '{:.0f}'))


def loadtime_table(log: str) -> str:
    """One log's loads as a markdown table, then each column's growth a load (least squares over the loads from the
    second on: the first one is the launch's, from the title)."""
    loads = read_loadtime(log)
    if not loads:
        return f'{log}: no LOADTIME rows'
    cols = [c for c in LOADTIME_COLUMNS if any(c[0] in load for load in loads)]
    out = [f'### {log}', '', '| ' + ' | '.join(c[1] for c in cols) + ' |', '|' + '---|' * len(cols)]
    for load in loads:
        out.append('| ' + ' | '.join(c[2].format(load[c[0]]) if c[0] in load else '-' for c in cols) + ' |')
    later = loads[1:]
    growth = []
    for key, name, _ in cols:
        if key in ('n', 'mission'):
            continue
        pts = [(float(load['n']), float(load[key])) for load in later if key in load]
        k = slope([p[0] for p in pts], [p[1] for p in pts])
        if k is not None:
            growth.append(f'{name} {k:+.1f}')
    out += ['', 'a load adds (from the second load on): ' + (', '.join(growth) or 'too few loads')]
    kinds: dict[str, list[float]] = collections.defaultdict(list)
    for load in later:
        for ext, (_, ms) in load['kinds'].items():
            kinds[ext].append(ms)
    if kinds:
        top = sorted(kinds.items(), key=lambda kv: -statistics.fmean(kv[1]))[:8]
        out.append('the workers by kind (mean ms a load): ' + ', '.join(f'{e} {statistics.fmean(v):.0f}' for e, v in top))
    return '\n'.join(out)


def main(argv: list[str]) -> int:
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__)
        return 1
    if argv[0] == '--ab':
        print(ab_table(argv[1:]))
        return 0
    if argv[0] == '--hitches':
        if len(argv) != 2:
            print(__doc__)
            return 1
        print('\n'.join(hitch_lines(read_hitches(argv[1]))))
        return 0
    if argv[0] == '--loadtime':
        if len(argv) < 2:
            print(__doc__)
            return 1
        print('\n\n'.join(loadtime_table(log) for log in argv[1:]))
        return 0
    if argv[0] == '--scaling':
        print(scaling_table(argv[1:]) or 'no legs with metrics.json and enemies')
        return 0
    top = int(argv[argv.index('--top') + 1]) if '--top' in argv else 20
    print(report(argv[0], top))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
