"""What the machine is doing besides the game: free memory and commit, and the processes that took the most processor time between two
moments. Read only, Windows only, standard library only (NtQuerySystemInformation: every process, those of other users too).

  a = look(); ...; b = look(); between(a, b) -> {'secs', 'cpu', 'ram_free_gb', 'ram_gb', 'commit_free_gb', 'commit_gb', 'top': [...]}
  text(between(a, b)) -> one line
"""
from __future__ import annotations

import ctypes
import os
import struct
import time

GB = 1024 ** 3
MOST = 6                    # processes named
PROCESSES = 5               # SystemProcessInformation
TOO_SMALL = 0xC0000004      # STATUS_INFO_LENGTH_MISMATCH


class _Memory(ctypes.Structure):
    _fields_ = [('length', ctypes.c_ulong), ('load', ctypes.c_ulong)] + [
        (n, ctypes.c_ulonglong) for n in ('total', 'free', 'commit', 'commit_free', 'virtual', 'virtual_free', 'extended')]


def _processes() -> dict[tuple[int, int], tuple[str, float]]:
    """(pid, when it was made) -> (name, processor seconds so far); pid 0 is the idle time."""
    query = ctypes.WinDLL('ntdll').NtQuerySystemInformation
    query.restype = ctypes.c_ulong
    size, need = 1 << 20, ctypes.c_ulong()
    while True:
        buffer = ctypes.create_string_buffer(size)
        status = query(PROCESSES, buffer, size, ctypes.byref(need))
        if status != TOO_SMALL:
            break
        size = max(size * 2, need.value + 65536)
    if status:
        raise OSError(f'NtQuerySystemInformation: 0x{status:08X}')
    base, at, out = ctypes.addressof(buffer), 0, {}
    while True:
        after = struct.unpack_from('<I', buffer, at)[0]
        made, user, kernel = struct.unpack_from('<qqq', buffer, at + 0x20)
        length = struct.unpack_from('<H', buffer, at + 0x38)[0]
        name, _, pid = struct.unpack_from('<QqQ', buffer, at + 0x40)
        said = buffer.raw[name - base:name - base + length].decode('utf-16-le', 'replace') if name else 'idle'
        out[pid, made] = said, (user + kernel) * 1e-7
        if not after:
            return out
        at += after


def look() -> dict:
    """Now: the memory, and each process's processor time so far."""
    m = _Memory()
    m.length = ctypes.sizeof(m)
    if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)):
        raise ctypes.WinError()
    return {'at': time.monotonic(), 'ram': (m.free, m.total), 'commit': (m.commit_free, m.commit), 'processes': _processes()}


def between(a: dict, b: dict, cores: int | None = None) -> dict:
    """What took the processor from `a` to `b` (percent of the whole machine's), and the memory at `b`. A process begun and gone in
    between is not seen."""
    secs = max(b['at'] - a['at'], 1e-3)
    whole = secs * (cores or os.cpu_count() or 1) / 100.0
    took: dict[str, list[float]] = {}
    for key, (name, spent) in b['processes'].items():
        if key[0]:
            one = took.setdefault(name, [0.0, 0])
            one[0] += spent - a['processes'].get(key, (name, 0.0))[1]
            one[1] += 1
    top = sorted(took.items(), key=lambda x: -x[1][0])[:MOST]
    return {'secs': round(secs, 1), 'cpu': round(sum(v[0] for v in took.values()) / whole, 1),
            'ram_free_gb': round(b['ram'][0] / GB, 1), 'ram_gb': round(b['ram'][1] / GB, 1),
            'commit_free_gb': round(b['commit'][0] / GB, 1), 'commit_gb': round(b['commit'][1] / GB, 1),
            'top': [[name, n, round(spent / whole, 1)] for name, (spent, n) in top if spent > 0.0]}


def text(m: dict) -> str:
    return (f'over {m["secs"]} s the processor {m["cpu"]}% busy ('
            + ', '.join(f'{name}{f" x{n}" if n > 1 else ""} {share}%' for name, n, share in m['top'])
            + f'), free memory {m["ram_free_gb"]} of {m["ram_gb"]} GB, commit left {m["commit_free_gb"]} of {m["commit_gb"]} GB')
