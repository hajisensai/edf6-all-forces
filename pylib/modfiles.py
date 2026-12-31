"""Writing into the game's Mods folder safely: shared by the repo's data installers.

Everything here is about files the installers own or share with other mods: refuse while the game runs
(it holds the tables open and would overwrite or crash on half-written files), write each file whole or
not at all, and fingerprint what was written so a later run can tell our file from another mod's.
"""
from __future__ import annotations

import hashlib
import json
import os
import time
from typing import BinaryIO

from processes import pids_of, processes

AF_DIR = 'Mods-AllForces'
PROCESS = 'EDF6.exe'
STEAM_APP = 2291060


def profile(game: str) -> str:
    """The folder our installation is in: beside Mods while it is not mounted (tools/allforces_launch.py), else Mods."""
    resting = os.path.join(game, AF_DIR)
    return resting if os.path.isdir(resting) else os.path.join(game, 'Mods')


def game_running(process: str = PROCESS) -> bool:
    return bool(pids_of(process, processes()))


def steam_running_app() -> int:
    """Steam's own idea of the running game (RunningAppID under HKCU Software/Valve/Steam, 0 when none or no Steam).
    It lags EDF6.exe's exit by a few seconds (cloud sync and the like): a steam://rungameid inside that window only
    gets Steam's 「游戏已在运行」 dialog, so every launcher waits for it (wait_steam_released) after the process is gone."""
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Software\Valve\Steam') as k:
            return int(winreg.QueryValueEx(k, 'RunningAppID')[0])
    except (ImportError, OSError, ValueError):
        return 0


def wait_steam_released(timeout: float = 60.0, app: int = STEAM_APP) -> bool:
    """Wait until Steam no longer counts APP as running; False when it still does after TIMEOUT seconds."""
    end = time.monotonic() + timeout
    while steam_running_app() == app:
        if time.monotonic() >= end:
            return False
        time.sleep(0.5)
    return True


def refuse_while_running(process: str = PROCESS) -> None:
    if game_running(process):
        raise SystemExit(f'{process} is running: close the game first')


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def disk_digest(path: str) -> str:
    """Hash actual on-disk bytes. Bound scratch space even when several large map archives run in parallel."""
    digest = hashlib.sha256()
    with open(path, 'rb') as stream:
        block = memoryview(bytearray(min(1 << 20, max(1, os.fstat(stream.fileno()).st_size))))
        while size := stream.readinto(block):
            digest.update(block[:size])
    return digest.hexdigest()


def sha256_file(path: str) -> str | None:
    """The file's SHA-256, or None when it does not exist. A map archive the map texture pool rewrote
    (pylib/maptexpool.py) answers its original's: what the ledger, the build cache and every writer recorded and
    compare against is the archive as its writer made it (the pool's step restores that byte for byte)."""
    if not os.path.isfile(path):
        return None
    return _map_pool_original(path, disk_digest(path))


# pylib/maptexpool.py's manifest, in Mods: {'archives': {NAME.RAB: {'sha': original, 'pooled': [{'sha': ...}, ...]}}}.
MAP_POOL_MANIFEST = '.edf6vc_mappool.json'
_MAP_POOL: dict[tuple, dict[str, tuple[set[str], str]]] = {}


def _map_pool_original(path: str, sha: str) -> str:
    """`sha` of `path`, or its original's when `path` is a Mods/MAP/*.RAB the pool's manifest lists in that state."""
    folder, name = os.path.split(os.path.abspath(path))
    if not name.upper().endswith('.RAB') or os.path.basename(folder).upper() != 'MAP':
        return sha
    manifest = os.path.join(os.path.dirname(folder), MAP_POOL_MANIFEST)
    try:
        st = os.stat(manifest)
    except OSError:
        return sha
    stamp = (os.path.normcase(manifest), st.st_mtime_ns, st.st_size, st.st_ino)
    archives = _MAP_POOL.get(stamp)
    if archives is None:
        with open(manifest, encoding='utf-8') as f:
            archives = {n.upper(): ({p['sha'] for p in e['pooled']}, e['sha'])
                        for n, e in json.load(f).get('archives', {}).items()}
        _MAP_POOL.clear()
        _MAP_POOL[stamp] = archives
    entry = archives.get(name.upper())
    return entry[1] if entry is not None and sha in entry[0] else sha


def read(path: str) -> bytes | None:
    if not os.path.isfile(path):
        return None
    with open(path, 'rb') as f:
        return f.read()


def open_making_dirs(path: str, mode: str) -> BinaryIO:
    """open(path, mode) for writing; its folder is made only when it is not there (an install writes hundreds of files
    into a few folders: asking for the folder before each one was a failing mkdir every time)."""
    try:
        return open(path, mode)
    except FileNotFoundError:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        return open(path, mode)


class ChangedMeanwhile(OSError):
    """The target no longer holds the bytes on which the write was based."""


def atomic_write(path: str, data: bytes, *, mtime_ns: int | None = None, expect: str | None = None) -> None:
    """Writes `data` to a temporary file next to `path`, then renames it over `path`: a crash or a full disk
    leaves either the old file or the new one, never a truncated one."""
    tmp = path + '.tmp-edf6'
    try:
        with open_making_dirs(tmp, 'wb') as f:
            f.write(data)
            f.flush()
            if mtime_ns is not None:
                os.utime(tmp, ns=(os.stat(tmp).st_atime_ns, mtime_ns))
            os.fsync(f.fileno())
        if expect is not None:
            try:
                actual = disk_digest(path)
            except FileNotFoundError:
                actual = None
            if actual != expect:
                raise ChangedMeanwhile(f'{path} changed before replacement')
        os.replace(tmp, path)
    except BaseException:
        try:
            if os.path.exists(tmp):
                os.remove(tmp)
        except OSError:
            pass
        raise


def load_json(path: str, default: dict) -> dict:
    if not os.path.isfile(path):
        return default
    with open(path, encoding='utf-8') as f:
        return json.load(f)


def save_json(path: str, value: dict) -> None:
    atomic_write(path, json.dumps(value, indent=1, ensure_ascii=False).encode('utf-8'))
