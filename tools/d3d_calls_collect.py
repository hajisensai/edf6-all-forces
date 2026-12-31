"""Local D3D11 call records produced by one autopilot launch."""
from __future__ import annotations

import json
import os
from pathlib import Path
import re
import shutil
import tempfile


KEY = 'D3DCalls'
FOLDER = 'EDF6VehicleCrew_calls'
NAME = re.compile(r'^calls-[0-9a-f]{16}-\d{2,3}\.json$')


def ini_value(ini: tuple[str, ...]) -> str | None:
    for setting in reversed(ini):
        key, sep, value = setting.partition('=')
        if sep and key.strip().lower() == KEY.lower():
            return value.strip()
    return None


def parse_mode(value: str, source: str = '--calls') -> int:
    if value not in ('0', '1', '2'):
        raise SystemExit(f'{source} must be 0, 1 or 2, got {value!r}')
    return int(value)


def mode_of(asked: int | None, ini: tuple[str, ...]) -> int:
    value = ini_value(ini)
    if value is not None:
        return parse_mode(value, KEY)
    if asked is not None:
        return parse_mode(str(asked))
    return parse_mode(os.environ.get('EDF6_D3D_CALLS', '1'), 'EDF6_D3D_CALLS')


def with_mode(ini: tuple[str, ...], mode: int) -> tuple[str, ...]:
    # Off is written too: the installed ini may have recording on, which would slow a run reported as mode 0.
    if ini_value(ini) is None:
        return (*ini, f'{KEY}={mode}')
    return ini


def existing(plugins: str) -> set[str]:
    try:
        return set(os.listdir(os.path.join(plugins, FOLDER)))
    except FileNotFoundError:
        return set()


def collect(plugins: str, before: set[str], out: str) -> list[str]:
    folder = Path(plugins) / FOLDER
    files = []
    for name in sorted(existing(plugins) - before):
        src = folder / name
        if src.is_symlink() or not src.is_file():
            continue
        if name.endswith('.tmp') and NAME.fullmatch(name[:-4]):
            src.unlink()
        elif NAME.fullmatch(name):
            dest = Path(out) / name.split('-')[1] / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            if dest.exists():
                raise FileExistsError(dest)
            # A failed or short copy must not look like a complete record to the offline report.
            with tempfile.TemporaryDirectory(dir=dest.parent, prefix=f'copy-{os.getpid()}-') as staging:
                copy = Path(staging) / name
                shutil.copyfile(src, copy)
                if copy.stat().st_size != src.stat().st_size:
                    raise OSError(f'incomplete copy of {name}')
                copy.rename(dest)
            src.unlink()
            files.append(str(dest))
    if folder.is_dir() and not any(folder.iterdir()):
        folder.rmdir()
    return files


def summary(files: list[str], out: str) -> str:
    segments = set()
    totals = {}
    dropped = 0
    for path in files:
        with open(path, encoding='utf-8') as stream:
            record = json.load(stream)
        session = record['session']
        segments.add((session, record['segment']))
        health = record['health']
        # The DLL snapshots process counters but truncates the output rows separately for each segment.
        vptr, lost = totals.get(session, (0, 0))
        totals[session] = (max(vptr, health['vptrLost']), max(lost, sum(row[2] for row in health['lost'])))
        dropped += health['droppedCalls']
    return (f'D3D11 calls: {len(files)} files, {len(segments)} segments, {out}, '
            f'vptrLost={sum(v for v, _ in totals.values())}, overflow={sum(n for _, n in totals.values()) + dropped}')
