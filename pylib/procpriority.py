"""How much of the machine offline work takes beside the user's programs: the cores it leaves to a running game and the
priority class it runs at. pylib/checklock.py's checks and the installer's map pool (tools/make_map_underlay.py) share
these; apart from checklock so the installer does not depend on its locks and game detection."""
from __future__ import annotations

import contextlib
import os


def game_cores(cores: int) -> int:
    """How many of `cores` logical cores checklock.gentle() leaves to the game while it runs: a quarter, at least 2."""
    return max(2, cores // 4) if cores > 2 else 0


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
