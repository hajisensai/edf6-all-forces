"""How much of the machine offline work takes beside the user's programs: the cores it leaves to a running game and the
priority class it runs at. pylib/checklock.py's checks and the installer's map pool (tools/make_map_underlay.py) share
these; apart from checklock so the installer does not depend on its locks and game detection."""
from __future__ import annotations

import contextlib
import os


def game_cores(cores: int) -> int:
    """How many of `cores` logical cores checklock.gentle() leaves to the game while it runs: a quarter, at least 2."""
    return max(2, cores // 4) if cores > 2 else 0


GENTLE_CORES = 'EDF6_GENTLE_CORES'   # debugging only: the most cores gentle() work takes (default: half of them)


def gentle_cores(cores: int) -> int:
    """How many of `cores` logical cores checklock.gentle() work may use, game or no game: half, at least 1, so the
    desktop always has the rest (2026-12-01 「不要抢我鼠标和键盘，性能限制一下」: every core busy at idle priority
    still made the desktop stutter). EDF6_GENTLE_CORES overrides."""
    try:
        want = int(os.environ.get(GENTLE_CORES, ''))
    except ValueError:
        want = 0
    return max(1, min(cores, want)) if want > 0 else max(1, cores // 2)


def usable_cores() -> int:
    """The cores this process may run on now (its affinity: the job gentle() puts it in limits it), not the machine's."""
    if hasattr(os, 'sched_getaffinity'):
        return max(1, len(os.sched_getaffinity(0)))
    if os.name == 'nt':
        import ctypes
        from ctypes import wintypes
        k = ctypes.WinDLL('kernel32', use_last_error=True)
        k.GetCurrentProcess.restype = wintypes.HANDLE
        k.GetProcessAffinityMask.argtypes = [wintypes.HANDLE, ctypes.POINTER(ctypes.c_size_t),
                                             ctypes.POINTER(ctypes.c_size_t)]
        proc, system = ctypes.c_size_t(), ctypes.c_size_t()
        if k.GetProcessAffinityMask(k.GetCurrentProcess(), ctypes.byref(proc), ctypes.byref(system)) and proc.value:
            return max(1, bin(proc.value).count('1'))
    return max(1, os.cpu_count() or 1)


def lowest_io_memory() -> None:
    """This process's I/O priority at very low and its memory (page) priority at 1; the processes it starts inherit
    both, so a check's disk and RAM traffic gives way to the desktop's. Windows only; a refusal is not an error."""
    if os.name != 'nt':
        return
    import ctypes
    from ctypes import wintypes
    try:
        nt = ctypes.WinDLL('ntdll')
        k = ctypes.WinDLL('kernel32')
        k.GetCurrentProcess.restype = wintypes.HANDLE
        nt.NtSetInformationProcess.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.ULONG]
        me = k.GetCurrentProcess()
        for info_class, value in ((33, 0), (39, 1)):   # ProcessIoPriority: very low, ProcessPagePriority: 1
            v = ctypes.c_ulong(value)
            nt.NtSetInformationProcess(me, info_class, ctypes.byref(v), ctypes.sizeof(v))
    except (OSError, AttributeError):
        pass


def below_normal() -> None:
    """This process at idle priority (the name kept: what it asks is "below everything the user runs"). The processes
    it starts inherit the class, but one may raise its own (measured): gentle()'s job holds the whole tree. Idle, not
    below normal: a perfrun's game runs below normal, and a check's ctest beside it at the same class took its cores
    (2026-11-28: the game at 5% of a core, 921 ms frames)."""
    if os.name == 'nt':
        import ctypes
        from ctypes import wintypes
        k = ctypes.WinDLL('kernel32', use_last_error=True)
        k.GetCurrentProcess.restype = wintypes.HANDLE
        k.SetPriorityClass.argtypes = [wintypes.HANDLE, wintypes.DWORD]
        k.SetPriorityClass(k.GetCurrentProcess(), 0x40)   # IDLE_PRIORITY_CLASS: below the game's BELOW_NORMAL
    else:
        with contextlib.suppress(OSError):
            os.nice(10)
