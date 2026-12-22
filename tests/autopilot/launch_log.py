"""One launch's rows of a plugin log that rotates (common/log.cpp: past 64 MB the log is renamed to .log.1, the old .log.1
to .log.2, and a new one begun). A launch marks the log before the game starts (its file identity and size); its rows
are then read from that file at that size on, wherever the rotation moved it (.log, .log.1 or .log.2: a rename keeps
the file's identity), followed by every newer file. When the marked file is gone (rotated more than twice since) the
rows are not all there: `lost` says so, and the run is to be failed, not judged on a tail.

  m = mark(path)                       before the launch
  rows, lost = read(path, m)           lost: None, or why the rows are incomplete
  rows_since(path, m)                  rows only (a watcher's poll)
  launch_rows(path, m)                 what a run keeps: the rows, after a `LAUNCHLOG lost: ...` row when lost (the run
                                       script fails on that row: no verdict on a part of the run)
"""
from __future__ import annotations

import os
from typing import NamedTuple


LOST = 'LAUNCHLOG lost:'


class Mark(NamedTuple):
    ino: int      # 0: there was no log
    size: int


def _chain(path: str) -> list[str]:
    """The log's files, the oldest first."""
    return [path + '.2', path + '.1', path]


def mark(path: str) -> Mark:
    try:
        s = os.stat(path)
    except OSError:
        return Mark(0, 0)
    return Mark(s.st_ino, s.st_size)


def _read(path: str, start: int) -> list[str]:
    try:
        with open(path, 'rb') as f:
            f.seek(start)
            data = f.read()
    except OSError:
        return []
    return data.decode('utf-8', errors='replace').splitlines()


def read(path: str, m: Mark) -> tuple[list[str], str | None]:
    files = []
    for p in _chain(path):
        try:
            files.append((p, os.stat(p).st_ino))
        except OSError:
            continue
    if not m.ino:
        # No log at the mark: every file there now was begun by this launch (or a rotation of it).
        rows = [r for p, _ in files for r in _read(p, 0)]
        return rows, None
    at = next((i for i, (_, ino) in enumerate(files) if ino == m.ino), None)
    if at is None:
        return [r for p, _ in files for r in _read(p, 0)], (
            f'the log rotated past {os.path.basename(path)}.2 since the launch began: its first rows are gone')
    rows = _read(files[at][0], m.size)
    for p, _ in files[at + 1:]:
        rows += _read(p, 0)
    return rows, None


def rows_since(path: str, m: Mark) -> list[str]:
    return read(path, m)[0]


def launch_rows(path: str, m: Mark) -> list[str]:
    rows, lost = read(path, m)
    return ([f'{LOST} {lost}'] if lost else []) + rows
