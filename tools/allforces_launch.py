"""Isolated All Forces profile management and launcher (方案 A):

At rest (when All Forces is not running):
  - <game>/Mods/               stays the player's vanilla or other-mod Mods folder (untouched by Steam launches).
  - <game>/ModLoader.ini       stays the player's original ModLoader.ini.
  - <game>/Mods-AllForces/     holds All Forces' complete Mods tree (plugins, models, maps, EDF6Coop.dll, ledgers).

When launching All Forces from the launcher (or running install/uninstall/check from the launcher):
  1. Recover any stale state left by a previous crash / power loss (if EDF6.exe is not running).
  2. Write <game>/.edf6-allforces-active.json BEFORE renaming anything so recovery is always deterministic.
  3. Stash <game>/Mods -> <game>/Mods-VanillaBackup (if it exists) and rename <game>/Mods-AllForces -> <game>/Mods.
  4. When launching the game, ensure ModLoader.ini enables LoadPlugins/LoadASI/Redirect, start Steam
     (steam://rungameid/2291060), wait for EDF6.exe to appear and exit, then restore everything in finally.
"""
from __future__ import annotations

import base64
import contextlib
import json
import os
import re
import time
from typing import Callable, Iterator

import modfiles
from i18n import tr
from loadout_generator import GENERATE_LOCK, wait_generate_lock
from processes import processes

AF_DIR = modfiles.AF_DIR
BACKUP_DIR = 'Mods-VanillaBackup'
STATE_FILE = '.edf6-allforces-active.json'
INI_FILE = 'ModLoader.ini'
PLUGIN_REL = os.path.join('Plugins', 'EDF6VehicleCrew.dll')
STEAM_URL = 'steam://rungameid/2291060'
START_TIMEOUT = 120.0
POLL_INTERVAL = 1.5


def _paths(game: str) -> tuple[str, str, str, str, str]:
    return (
        os.path.join(game, 'Mods'),
        os.path.join(game, AF_DIR),
        os.path.join(game, BACKUP_DIR),
        os.path.join(game, STATE_FILE),
        os.path.join(game, INI_FILE),
    )


def edf6_running() -> bool:
    """True when EDF6.exe is currently running on Windows."""
    if os.name != 'nt':
        return False
    return modfiles.game_running()


def is_mounted(game: str) -> bool:
    return bool(game) and os.path.isfile(os.path.join(game, STATE_FILE))


def _install_root(game: str) -> str:
    # mount() stashes Mods as a whole whenever the isolated directory exists. A missing
    # DLL there cannot be supplied by the other profile. Legacy and mounted installs
    # have no Mods-AllForces directory, so their entire tree is still in Mods.
    mods, af, _, _, _ = _paths(game)
    return af if os.path.exists(af) else mods


def is_installed(game: str) -> bool:
    """True when the tree mount() selects contains the All Forces plugin."""
    return bool(game) and os.path.isfile(os.path.join(_install_root(game), PLUGIN_REL))


def stale_plugins(game: str, shipped: dict[str, bytes]) -> list[str]:
    """DLLs missing from the selected profile or different from this installer's build."""
    if not game:
        return list(shipped)
    plugins = os.path.join(_install_root(game), 'Plugins')
    return [name for name, data in shipped.items() if modfiles.read(os.path.join(plugins, name)) != data]


def plugins_dir(game: str) -> str:
    """Best Plugins directory for reading All Forces logs/configs (even while unmounted)."""
    return os.path.join(_install_root(game), 'Plugins')


def _enable_modloader_ini(text: str) -> str:
    """Ensure [ModLoader] has LoadPlugins=True, LoadASI=True, Redirect=True while preserving other keys."""
    nl = '\r\n' if '\r\n' in text or not text else '\n'
    keys = ('LoadPlugins', 'LoadASI', 'Redirect')
    lines = text.splitlines(keepends=True)
    section = None
    start = end = None
    seen: set[str] = set()
    for i, line in enumerate(lines):
        m = re.match(r'\s*\[([^\]]+)\]', line)
        if m:
            section = m.group(1).strip()
            if section.lower() == 'modloader' and start is None:
                start = i
            continue
        if start is not None and section is not None and section.lower() == 'modloader':
            end = i + 1
            k = re.match(r'\s*([A-Za-z0-9_]+)\s*=', line)
            if k and k.group(1) in keys:
                seen.add(k.group(1))
                eol = line[len(line.rstrip('\r\n')):] or nl
                lines[i] = f'{k.group(1)}=True{eol}'
    missing = [f'{k}=True{nl}' for k in keys if k not in seen]
    if start is None:
        if lines and not lines[-1].endswith(('\n', '\r')):
            lines[-1] += nl
        return ''.join(lines) + f'[ModLoader]{nl}' + ''.join(missing)
    at = end if end is not None else start + 1
    if missing and not lines[at - 1].endswith(('\n', '\r')):
        lines[at - 1] += nl
    lines[at:at] = missing
    return ''.join(lines)


def _remove_if_empty(folder: str) -> bool:
    """Remove only an empty tree left by an uninstall. Never discard unreadable files."""
    def failed(exc: OSError) -> None:
        raise exc

    empty = []
    for path, _, files in os.walk(folder, onerror=failed):
        if files:
            return False
        empty.append(path)
    # A new file arriving since the scan makes rmdir fail, preserving the journal.
    for path in reversed(empty):
        os.rmdir(path)
    return True


def _read_state(state_path: str) -> dict | None:
    try:
        with open(state_path, encoding='utf-8') as f:
            data = json.load(f)
        return data if isinstance(data, dict) else None
    except (OSError, ValueError):
        return None


def _restore_ini(ini_path: str, state: dict) -> None:
    expected = state.get('ini_written_sha256')
    raw = base64.b64decode(state['ini_raw_b64']) if state.get('ini_existed') else None
    current = modfiles.read(ini_path)
    if current == raw:   # The mount stopped before writing, or recovery already restored the ini.
        return
    if expected is None or (current is not None and modfiles.sha256(current) == expected):
        if raw is None:
            if current is not None:
                os.remove(ini_path)
            return
        try:
            modfiles.atomic_write(ini_path, raw, expect=expected)
            return
        except modfiles.ChangedMeanwhile:
            pass  # The editor saved during staging. Preserve both versions below.

    saved = None
    if raw is not None:
        base = ini_path + '.before-allforces'
        saved = base
        number = 0
        while True:
            try:
                stream = open(saved, 'xb')
                break
            except FileExistsError:
                number += 1
                saved = f'{base}.{number}'
        with stream:
            stream.write(raw)
    print(f'{ini_path} changed during mount, left untouched' + (f', original saved at {saved}' if saved else ''))


class ProfileBusy(PermissionError):
    """An installer cannot safely switch folders. Leave the journal for recovery."""


def _directory_id(path: str) -> list[int] | None:
    info = os.stat(path, follow_symlinks=False)
    return [info.st_dev, info.st_ino] if info.st_ino else None


def _check_folder(path: str, expected: list[int] | None) -> None:
    # A later installer may resume a failed switch, long after the first
    # rename observed a replacement. Do not adopt the new folder on retry.
    if expected and (not os.path.isdir(path) or _directory_id(path) != expected):
        raise ProfileBusy(tr('目录 {name} 已被移走或替换，已保留备份和恢复记录。请检查游戏目录。',
                             'Folder {name} was moved or replaced. Kept the backup and recovery record. '
                             'Check the game folder.').format(name=os.path.basename(path)))


def _rename_profile(source: str, target: str) -> None:
    """Retry short Windows sharing conflicts only while this is the same directory."""
    initial = os.stat(source, follow_symlinks=False)
    for delay in (0.05, 0.1, 0.2, 0.4, 0.8, 0.0):
        try:
            os.rename(source, target)
            return
        except OSError as exc:
            code = getattr(exc, 'winerror', None)
            if code not in (5, 32, 33) or os.path.lexists(target):
                raise
            if not delay or not initial.st_ino:
                raise ProfileBusy(tr(
                    'Windows 无法将 {src} 改名为 {dst}（WinError {code}）。请关闭占用这些目录的程序，确认游戏目录可写，'
                    '再从这些目录以外的位置运行安装器。请勿删除 {backup} 或 {journal}。',
                    'Windows could not rename {src} to {dst} (WinError {code}). Close programs using these folders, '
                    'check write access to the game folder and run the installer from outside these folders. '
                    'Do not delete {backup} or {journal}.').format(
                        src=os.path.basename(source), dst=os.path.basename(target), code=code,
                        backup=BACKUP_DIR, journal=STATE_FILE)) from exc
            time.sleep(delay)
            # A replaced source, vanished source or new destination belongs to
            # another operation. Never substitute a copy or change permissions.
            if os.path.lexists(target) or not os.path.samestat(initial, os.stat(source, follow_symlinks=False)):
                raise


def _wait_for_writer(game: str, mods: str, state: dict, wait: bool) -> None:
    # A background loadout build can outlive EDF6. The installer's ordinary
    # writer lock is taken *after* this recovery. Close our own handle before
    # the Windows directory rename and do not touch a replacement profile.
    lock = os.path.join(mods, 'Plugins', GENERATE_LOCK)
    if not os.path.isfile(lock):
        return
    before = os.stat(mods, follow_symlinks=False)
    _, af, _, state_path, _ = _paths(game)
    try:
        with wait_generate_lock(game, timeout=None if wait else 0, say=print if wait else lambda _: None,
                                create=False) as free:
            if not free:
                raise ProfileBusy(tr('后台生成器仍在使用 Mods，已保留恢复记录。请等生成器退出后再试。',
                                     'The background generator still uses Mods. The recovery record is intact. '
                                     'Try again when the generator finishes.'))
        if (not edf6_running() and not os.path.lexists(af) and _read_state(state_path) == state and
                os.path.samestat(before, os.stat(mods, follow_symlinks=False))):
            return
    except FileNotFoundError:
        pass  # Either the lock or the profile has gone away.
    raise ProfileBusy(tr('等待期间游戏或挂载目录的状态已改变，已停止切换。请检查游戏目录。',
                         'The game or profile changed while waiting. Switch stopped. Check the game folder.'))


def unmount(game: str, *, wait: bool = True) -> bool:
    """Restore Mods-AllForces and the player's original Mods + ModLoader.ini. Returns True if unmounted."""
    if not game or not os.path.isdir(game):
        return False
    mods, af, backup, state_path, ini_path = _paths(game)
    state = _read_state(state_path)
    if state is None:
        return False
    # A second launcher can open before EDF6 starts or during an install.
    # A live owner still needs this tree. Older journals lack a PID.
    owner = state.get('pid')
    if owner and owner != os.getpid() and any(pid == owner for pid, _, _ in processes()):
        return False
    # The journal precedes the first rename and outlives the last. Without
    # the recorded backup, Mods is still (or already) the original profile.
    vanilla_in_place = state.get('had_vanilla_mods') and not os.path.lexists(backup)
    _check_folder(mods if vanilla_in_place else backup, state.get('vanilla_id'))
    if not vanilla_in_place and os.path.isdir(mods) and not os.path.lexists(af):
        _check_folder(mods, state.get('profile_id'))
        _wait_for_writer(game, mods, state, wait)
        _check_folder(backup, state.get('vanilla_id'))
        if not _remove_if_empty(mods):
            _rename_profile(mods, af)
    if os.path.exists(backup):
        if os.path.lexists(mods):
            raise RuntimeError(tr('切换目录时 Mods 已被其他进程重建，保留备份和恢复记录。',
                                  'Mods reappeared during the profile switch. Kept the backup and recovery record.'))
        _rename_profile(backup, mods)
    if state.get('ini_touched'):
        _restore_ini(ini_path, state)
    os.remove(state_path)
    return True


def recover(game: str, *, wait: bool = True) -> bool:
    """Recover a stale mount if a previous run died unexpectedly and EDF6.exe is no longer running."""
    if not is_mounted(game) or edf6_running():
        return False
    return unmount(game, wait=wait)


def abandoned(game: str) -> bool:
    """Mounted by a process that is gone (cut off, a restart): nobody else will unmount it."""
    state = _read_state(_paths(game)[3])
    return state is not None and state.get('pid') not in {pid for pid, _, _ in processes()}


def mount(game: str, *, for_game: bool = False) -> None:
    """Mount Mods-AllForces into <game>/Mods while safely stashing any existing vanilla/other-mod Mods folder."""
    if not game or not os.path.isdir(game):
        raise RuntimeError(tr('游戏目录不存在', 'Game directory does not exist'))
    recover(game)
    mods, af, backup, state_path, ini_path = _paths(game)
    if os.path.exists(state_path):
        raise ProfileBusy(tr('全军出击正在运行或正在切换目录，请先关闭游戏或等待其他安装器完成。',
                             'All Forces is active. Close EDF6 or wait for the other installer to finish.'))
    if os.path.exists(backup):
        raise RuntimeError(tr('发现未恢复的备份目录 {BACKUP_DIR}，请检查游戏目录后再试。',
                              'Found unrecovered {BACKUP_DIR} in game folder. Please inspect '
                              'before retrying.').format(BACKUP_DIR=BACKUP_DIR))

    # Legacy migration: if Mods-AllForces does not exist yet but Mods/ already holds All Forces,
    # treat current Mods/ as All Forces directly so unmount will move it into Mods-AllForces/.
    legacy_af = (not os.path.exists(af)) and os.path.isfile(os.path.join(mods, PLUGIN_REL))
    had_vanilla_mods = (not legacy_af) and os.path.exists(mods)
    ini_existed = os.path.isfile(ini_path)
    ini_raw = b''
    if ini_existed:
        with open(ini_path, 'rb') as f:
            ini_raw = f.read()

    state = {
        'had_vanilla_mods': had_vanilla_mods,
        'vanilla_id': _directory_id(mods) if had_vanilla_mods else None,
        'profile_id': _directory_id(mods) if legacy_af else _directory_id(af) if os.path.isdir(af) else None,
        'legacy_af': legacy_af,
        'ini_touched': bool(for_game),
        'ini_existed': ini_existed,
        'ini_raw_b64': base64.b64encode(ini_raw).decode('ascii') if ini_existed else '',
        'pid': os.getpid(),
    }
    if for_game:
        enabled = _enable_modloader_ini(ini_raw.decode('utf-8', 'replace')).encode('utf-8')
        state['ini_written_sha256'] = modfiles.sha256(enabled)
    modfiles.atomic_write(state_path, json.dumps(state, ensure_ascii=False).encode('utf-8'))

    try:
        if not legacy_af:
            if had_vanilla_mods:
                _rename_profile(mods, backup)
            if os.path.exists(af):
                _rename_profile(af, mods)
            else:
                os.makedirs(mods, exist_ok=True)
        if for_game:
            modfiles.atomic_write(ini_path, enabled)
    except Exception:
        unmount(game)
        raise


@contextlib.contextmanager
def mounted(game: str, *, for_game: bool = False) -> Iterator[None]:
    mount(game, for_game=for_game)
    try:
        yield
    finally:
        unmount(game)


def launch_and_wait(
    game: str,
    on_state: Callable[[str], None] | None = None,
    *,
    start_fn: Callable[[], None] | None = None,
    running_fn: Callable[[], bool] = edf6_running,
    start_timeout: float = START_TIMEOUT,
    poll_interval: float = POLL_INTERVAL,
    shipped: dict[str, bytes],
) -> None:
    """Mount All Forces, launch EDF6 through Steam, wait until EDF6.exe exits, and restore vanilla Mods.
    Refused when the installed plugins are not `shipped` (this installer's): the player updated the installer but
    never installed it, and would play the old build thinking it is the new one."""
    def report(state: str) -> None:
        if on_state is not None:
            on_state(state)

    if running_fn():
        raise RuntimeError(tr('EDF6 已经在运行，请先关闭游戏再从启动器启动全军出击。',
                              'EDF6 is already running. Close the game before launching All Forces.'))
    if not is_installed(game):
        raise RuntimeError(tr('尚未安装全军出击，请先点击「安装 / 更新」。',
                              'All Forces is not installed yet. Click Install / Update first.'))
    stale = stale_plugins(game, shipped)
    if stale:
        raise RuntimeError(tr('游戏里装的全军出击不是本安装器这一版（{join_stale} 不同）：先点「更新 / 修复安装」。',
                              "The installed All Forces is not this installer's build ({join_stale} "
                              'differ): click Update / Repair first.').format(join_stale=', '.join(stale)))

    # The land battleship pack is installed apart from the plugins, so an update of theirs leaves an old one behind.
    import land_battleship_mission
    try:
        land_battleship_mission.require_current(_install_root(game))
    except ValueError as e:
        raise RuntimeError(tr('陆地战舰资源包是旧版本，拒绝启动。重新生成并安装，或用 make_land_battleship.py uninstall 卸载后再启动。\n{detail}',
                              'The land battleship pack is an old build, not launching. Rebuild and install it, or remove it '
                              'with make_land_battleship.py uninstall first.\n{detail}').format(detail=e)) from None

    report('mounting')
    with mounted(game, for_game=True):
        report('starting')
        if start_fn is not None:
            start_fn()
        else:
            os.startfile(STEAM_URL)  # type: ignore[attr-defined]
        # Vanilla's files go back only on a clear "not running": a question that failed (None) is asked again.
        def running() -> bool | None:
            try:
                return running_fn()
            except OSError:
                return None

        deadline = time.monotonic() + start_timeout
        while not (now := running()):
            if now is False and time.monotonic() >= deadline:
                return
            time.sleep(poll_interval)
        report('running')
        while running() is not False:
            time.sleep(poll_interval)
        report('restoring')
