"""The processes of this machine, from the system's own snapshot (Windows). Not tasklist: it asks WMI, which can hang for
minutes, and a failed question must never read as "not running"."""
from __future__ import annotations


def processes() -> list[tuple[int, int, str]]:
    """Every process as (pid, parent pid, exe file name): a Toolhelp snapshot."""
    import ctypes
    import ctypes.wintypes as wt

    class Entry(ctypes.Structure):
        _fields_ = [('dwSize', wt.DWORD), ('cntUsage', wt.DWORD), ('th32ProcessID', wt.DWORD),
                    ('th32DefaultHeapID', ctypes.c_void_p), ('th32ModuleID', wt.DWORD), ('cntThreads', wt.DWORD),
                    ('th32ParentProcessID', wt.DWORD), ('pcPriClassBase', ctypes.c_long), ('dwFlags', wt.DWORD),
                    ('szExeFile', ctypes.c_wchar * 260)]
    k32 = ctypes.WinDLL('kernel32', use_last_error=True)
    k32.CreateToolhelp32Snapshot.restype = wt.HANDLE
    k32.CreateToolhelp32Snapshot.argtypes = [wt.DWORD, wt.DWORD]
    k32.Process32FirstW.argtypes = k32.Process32NextW.argtypes = [wt.HANDLE, ctypes.POINTER(Entry)]
    k32.CloseHandle.argtypes = [wt.HANDLE]
    snap = k32.CreateToolhelp32Snapshot(0x2, 0)   # TH32CS_SNAPPROCESS
    if snap in (None, wt.HANDLE(-1).value):
        raise OSError(ctypes.get_last_error(), 'CreateToolhelp32Snapshot')
    out = []
    try:
        e = Entry()
        e.dwSize = ctypes.sizeof(Entry)
        ok = k32.Process32FirstW(snap, ctypes.byref(e))
        while ok:
            out.append((e.th32ProcessID, e.th32ParentProcessID, e.szExeFile))
            ok = k32.Process32NextW(snap, ctypes.byref(e))
        why = ctypes.get_last_error()
        if why != 18:   # ERROR_NO_MORE_FILES: the list's end; anything else cut it short
            raise OSError(why, 'Process32Next')
    finally:
        k32.CloseHandle(snap)
    return out


def pids_of(exe: str, procs: list[tuple[int, int, str]]) -> list[int]:
    return [pid for pid, _, name in procs if name.lower() == exe.lower()]
