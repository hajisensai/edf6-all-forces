"""Install and uninstall All Forces once in the real game folder and prove that nothing else changed.

    python tools/install_acceptance.py dry [--game DIR]           what it would do, how long, how much disk: writes nothing, queues for nothing
    python tools/install_acceptance.py run [--game DIR] [--warm] [--wait-max-min N] [--keep DIR] [--profile DIR]
    python tools/install_acceptance.py restore [--game DIR]       after a run that was cut off (killed, power): everything back

What `run` does, holding the game queue's lease (pylib/gamelease.py; the game running: it ends at once):
  1. lists every file of the game folder with its hash (packed archives of BIG bytes and more beside EDF6.exe: size and time);
  2. sets the machine's own Mods-AllForces aside by RENAMING it (KEPT; nothing in it is opened for writing, nothing of it
     copied) and puts a new profile in its place that holds only files of "another mod" (others());
  3. runs the installer as the player's window does (tools/installer.py install, EDF6_ISOLATED_PROFILE=1), checks the places
     (verify) and `installer.py check`, runs `uninstall` (1: everything), and checks that the profile holds the other mod's
     files byte for byte and besides them only what an uninstall leaves by design (residue);
  4. always, also after Ctrl+C or a failure: deletes that profile (a --profile is never deleted, see below), renames KEPT back, puts back the files beside EDF6.exe the
     installer writes (ROOT_FILES, the only ones copied first) and compares the whole folder with the list of step 1.
The player's own Mods is swapped by the installer itself (tools/allforces_launch.py mount), by renames too.

--keep DIR: the installed and checked profile is copied to DIR before it is uninstalled. --profile DIR (on the game's drive;
used up: MOVED into the game folder; back where it was if the run ends before the uninstall, else what is left of it at
DIR.left-<run>) starts from an installed profile instead of an empty one:
  - one a run kept: the same build installs over it and finds nearly everything made, so the game folder is taken for the time
    of a reinstall, not of a first install. The first install itself was then tested where the profile was made (a stand-in
    game folder of links to the same archives, EDF6_INSTALL_CACHE naming its map memo);
  - a copy of an older version's profile, a player's own files in it: the update is tested. After the uninstall every file the
    old version's records do not name must be as it was (theirs) and none of those they name may be left.

Only STATE in the game folder and the run's folder under %LOCALAPPDATA% (list, logs, copies, the map memo: --warm uses the
machine's instead) are written besides. STATE exists from before the first rename until everything is back.
"""
from __future__ import annotations

import contextlib
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import uuid
import zlib
from concurrent.futures import ThreadPoolExecutor
from typing import Any, Callable, Iterator

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import allforces_launch  # noqa: E402
import checklock  # noqa: E402
import gamedir  # noqa: E402
import gamelease  # noqa: E402
import modfiles  # noqa: E402
import vanilla_launch  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
STATE = '.edf6-install-acceptance.json'
KEPT = 'Mods-AllForces.acceptance-kept'      # the machine's own profile while the run is on
STAGED = 'Mods-AllForces.acceptance-new'     # the run's profile before it is whole
TRASH = 'Mods-AllForces.acceptance-trash'    # the run's profile being deleted
LEFT = 'Mods-AllForces.acceptance-left-'     # a profile in its place that is not the run's: never deleted
MARKER = 'edf6-install-acceptance.txt'       # in the run's profile: the run's id
THEIRS = 'edf6-install-acceptance.json'      # in a profile --keep copied: what in it is not All Forces' (Theirs)
ROOT_FILES = (vanilla_launch.LAUNCHER, allforces_launch.INI_FILE)
BIG = 256 << 20
THREADS = 4
FREE_NEEDED = 45 * 10 ** 9                   # bytes on the game's drive: a profile (21 GB) and its --keep (docs/notes/streamworld-buildings.md 4.3)
MINUTES = '用热 profile（--warm --profile）约 15–30 分钟；从旧版升级、缓存大半没有时约 2 小时；空 profile 冷装 4 核低优先级 7.5 小时'


class Stop(Exception):
    """Ends the run: said, nothing of it half done."""


def run_root() -> str:
    return os.path.join(os.environ.get('LOCALAPPDATA') or os.path.expanduser('~'), 'edf6-all-forces', 'install-acceptance')


# ------------------------------------------------------------------------------------------- the list
Entry = list      # [size, mtime_ns, sha256 or None]


def listing(top: str, skip: Callable[[str], bool] = lambda rel: False) -> dict[str, Entry]:
    """{path under `top` ('/' ended: a folder): [size, time, sha256]}; the bytes themselves, not the texture pool's answer."""
    found: dict[str, Entry] = {}
    todo = []
    for folder, dirs, names in os.walk(top):
        rel = os.path.relpath(folder, top).replace(os.sep, '/')
        at = '' if rel == '.' else rel + '/'
        dirs[:] = [d for d in dirs if not skip(at + d)]
        found.update({f'{at}{d}/': [0, 0, None] for d in dirs})
        for name in names:
            if skip(at + name):
                continue
            path = os.path.join(folder, name)
            st = os.stat(path)
            found[at + name] = [st.st_size, st.st_mtime_ns, None]
            if at or st.st_size < BIG:
                todo.append((at + name, path))
    with ThreadPoolExecutor(THREADS) as pool:
        for (rel, _), sha in zip(todo, pool.map(lambda job: modfiles.disk_digest(job[1]), todo)):
            found[rel][2] = sha
    return found


def differences(before: dict[str, Entry], after: dict[str, Entry]) -> list[str]:
    """Contents, not times, wherever there is a hash."""
    out = [f'gone: {k}' for k in sorted(before.keys() - after.keys())] + [f'new: {k}' for k in sorted(after.keys() - before.keys())]
    for k in sorted(before.keys() & after.keys()):
        a, b = before[k], after[k]
        if (a[0], a[2]) != (b[0], b[2]) or (a[2] is None and a[1] != b[1]):
            out.append(f'changed: {k}')
    return out


def game_listing(game: str) -> dict[str, Entry]:
    return listing(game, lambda rel: rel == STATE)


# ------------------------------------------------------------------------------------------- the state and the way back
def _state_path(game: str) -> str:
    return os.path.join(game, STATE)


def _at(game: str, name: str) -> str:
    return os.path.join(game, name)


def _marked(profile: str, run: str) -> bool:
    return modfiles.read(os.path.join(profile, MARKER)) == run.encode('ascii')


def _alive(pid: int | None) -> bool:
    if not pid:
        return False
    out = subprocess.run(['tasklist', '/FI', f'PID eq {pid}', '/NH', '/FO', 'CSV'], capture_output=True, text=True, errors='replace').stdout
    return f'"{pid}"' in out


def _running() -> bool:
    return modfiles.game_running()


def given_back(at: str, state: dict, say: Callable[[str], None]) -> bool:
    """The --profile, now at `at`, back where it came from with what is not ours in it (THEIRS): an install that failed or was cut off is
    run again over what it has made. Once its uninstall has begun, or with something else at that path by now, beside it under a name of
    its own instead: whether it was a copy nobody knows here, so it is never deleted. False: the run made the profile itself."""
    if not state.get('profile'):
        return False
    to, used = state['profile'], state.get('uninstalling')
    if used or os.path.exists(to):
        to = beside = f'{to}.left-{state["run"][:8]}'
        n = 1
        while os.path.exists(to):
            n += 1
            to = f'{beside}-{n}'
    if not used:
        shutil.copyfile(os.path.join(state['folder'], 'theirs.json'), os.path.join(at, THEIRS))
    os.rename(at, to)
    say(f'没有用完的 profile 已放回 {to}' if to == state['profile'] else
        f'--profile 的目录{"已经卸载过" if used else "没有用完，而原路径上又有了别的东西"}：没有删除，改名留在 {to}，不要了可以自己删')
    return True


def restore(game: str, say: Callable[[str], None] = print) -> list[str]:
    """Everything as before the run STATE tells of; may be cut off and run again. Returns what is not as it was."""
    state = modfiles.load_json(_state_path(game), None)
    if state is None:
        return []
    if _running():
        raise Stop('游戏正在运行：退出游戏后再运行 restore')
    if _alive(state.get('child')):
        raise Stop(f'这次验收启动的安装器还在运行（进程 {state["child"]}）：等它结束后再运行 restore')
    allforces_launch.recover(game)
    if allforces_launch.is_mounted(game):
        raise Stop('Mods 目录还处于切换状态，没有还原：关掉全军出击启动器后再运行 restore')
    profile, kept, run = _at(game, allforces_launch.AF_DIR), _at(game, KEPT), state['run']
    if os.path.isdir(profile) and (os.path.isdir(kept) or not state['had_profile']):
        if _marked(profile, run) and given_back(profile, state, say):
            pass
        elif _marked(profile, run):                        # the run's own, made empty by swap
            shutil.rmtree(_at(game, TRASH), ignore_errors=True)
            os.rename(profile, _at(game, TRASH))
        elif os.path.isdir(kept):
            os.rename(profile, _at(game, LEFT + run[:8]))
            say(f'{allforces_launch.AF_DIR} 里不是这次验收放的内容，没有删除，改名为 {LEFT + run[:8]}')
    if os.path.isdir(kept):
        os.rename(kept, profile)
    if os.path.isdir(_at(game, STAGED)):
        given_back(_at(game, STAGED), state, say)
    for name in (TRASH, STAGED):
        shutil.rmtree(_at(game, name), ignore_errors=True)
    for name in ROOT_FILES:
        path, copy = _at(game, name), os.path.join(state['folder'], 'root', name)
        if name in state['root']:
            if modfiles.read(path) != modfiles.read(copy):
                shutil.copy2(copy, path + '.tmp-edf6')
                os.replace(path + '.tmp-edf6', path)
        elif os.path.isfile(path):
            os.remove(path)
    say('按装前清单逐文件核对整个游戏目录……')
    with open(os.path.join(state['folder'], 'before.json'), encoding='utf-8') as f:
        left = differences(json.load(f), game_listing(game))
    if not left:
        os.remove(_state_path(game))
    return left


# ------------------------------------------------------------------------------------------- the profile
def others(game: str, run: str) -> dict[str, bytes]:
    """What another mod has in the run's profile: files of its own in every folder the installer writes to, and the game's own
    mode and text tables, which the installer adds rows to and an uninstall must put back."""
    import make_edf5_campaign
    import rootcpk
    own = f'another mod, {run}'.encode('ascii')
    out = {MARKER: run.encode('ascii'), 'Plugins/OTHERMOD.dll': b'MZ' + own, 'Plugins/OTHERMOD.ini': own,
           'MISSION/OTHERMOD/MISSION.BVM': own, 'Patches/othermod.txt': own, 'MAP/OTHERMOD.TXT': own}
    out.update({f'{folder}/OTHERMOD.SGO': own for folder in ('WEAPON', 'OBJECT', 'MENUOBJECT', 'ETC', 'UI')})
    stock = rootcpk.Game(game)
    for rel in (make_edf5_campaign.CONFIG, *make_edf5_campaign.TEXTS.values()):
        folder, _, name = rel.rpartition('/')
        out[rel] = stock.read(folder, name)
    return out


def separate(rel, who):
    # Legacy tool-only outputs outside the current fleet remain independent.
    import install_landship
    return who == {'land-battleship'} and rel not in {p.upper() for p in install_landship.PATHS}


POOL_RECORDS = ('.edf6vc_mappool.json', '.edf6vc_mappool_memo.json')   # of every map in the profile, whoever's


def owners(profile: str) -> dict[str, tuple[set[str], str]]:
    """{file (upper case): (its owners, the sha256 last written)} by the ledger of a profile that need not be mounted: it is read as <root>/Mods."""
    import ledger
    with tempfile.TemporaryDirectory(prefix='edf6-acceptance-') as root:
        os.mkdir(os.path.join(root, 'Mods'))
        for name in os.listdir(profile):
            if name.startswith(ledger.JOURNAL_PREFIX) and os.path.isfile(os.path.join(profile, name)):
                shutil.copyfile(os.path.join(profile, name), os.path.join(root, 'Mods', name))
        led = ledger.Ledger(root)
        return {rel.upper(): (set(led.owners(rel)), led.files[rel].get('sha', '')) for rel in led.files}


def recorded(profile: str, files: dict[str, Entry]) -> set[str]:
    """Those of `files` (the profile's listing) that are the installed version's by its own records, whatever each looks like:
    the ledger's but for a SEPARATE tool's, every path a record beside it names, the plugins with what they write beside
    themselves, the test range's missions, the records. Not the recordings the player put beside the plugin (tools/sound_pack.py)
    and not what they chose in the game (installer.KEPT_CHOICES)."""
    import gen
    import installer
    named: set[str] = set()

    def names(value: Any) -> None:
        if isinstance(value, str):
            named.add(value.replace('\\', '/').upper())
        elif isinstance(value, dict):
            for k, v in value.items():
                named.add(str(k).replace('\\', '/').upper())
                names(v)
        elif isinstance(value, list):
            for v in value:
                names(v)
    records = [f for f in files if '/' not in f and f.startswith('.')]
    owned = owners(profile)
    named |= owned.keys()
    for name in records:
        if name.lower().endswith('.json') and name not in POOL_RECORDS:
            names(modfiles.load_json(os.path.join(profile, name), None))
    plugins = tuple(f'PLUGINS/{name}{end}'.upper() for name, _ in installer.PLUGINS for end in ('.', '_'))
    theirs = {rel for rel, (who, _) in owned.items() if separate(rel, who)} | {rel.upper() for rel in installer.KEPT_CHOICES} | {
        f.upper() for f in files if re.fullmatch(rf'Plugins/{installer.PLUGIN}_(ult|veh)_\w+\.wav', f, re.I)}
    ranges = tuple(f.upper().rpartition('/')[0] + '/' for f in files if f.endswith('/' + gen.MARKER))
    return {f for f in files if not f.endswith('/') and f.upper() not in theirs and (f in records or f.upper() in named or f.upper().startswith(
        (*plugins, *ranges)) or f.startswith(('.edf6vc_files_backup/', '.edf6vc_backup/')))}


def residue(profile: str, other: dict[str, str], stock_ids: list[str], ours: set[str] | None = None,
            folders_before: set[str] | None = None) -> tuple[list[str], list[str]]:
    """(what an uninstall leaves by design, everything else that is wrong) of the uninstalled profile. By design: the weapon table
    and its texts with our rows as placeholders in their places (a save may have one equipped) with their record and the first
    backup, and the mission packs' list of rows for a later install. `other`: {file: sha256} of what is not ours. Of an updated
    profile also `ours` (recorded) and `folders_before`: a file left that the old version's records name is said to be its."""
    import call_weapons
    import calls
    import ledger
    import make_edf5_campaign
    kept, wrong = [], []
    now = listing(profile)
    by_name = {rel.upper(): entry for rel, entry in now.items()}
    owned = owners(profile)
    for rel, sha in other.items():
        there = by_name.get(rel.upper())
        if there is None or (there[2] != sha if sha else there[2] != owned.get(rel.upper(), (set(), ''))[1]):
            wrong.append(f'{"gone" if there is None else "changed"}, another mod\'s: {rel}')
    design = {*call_weapons.SHARED, call_weapons.MANIFEST, make_edf5_campaign.LEGACY_FILE}
    mine = {rel.upper() for rel in other}
    folders = {rel.upper().rpartition('/')[0] for rel in (*other, *call_weapons.SHARED)}
    folders |= {'/'.join(f.split('/')[:n]) for f in folders for n in range(1, f.count('/') + 1)}
    if folders_before is not None and ours is not None:      # a folder nothing of the old version's was in is not ours to clear
        held = {'/'.join(f.upper().split('/')[:n]) for f in ours for n in range(1, f.count('/') + 1)}
        folders |= {f.rstrip('/').upper() for f in folders_before} - held
    old = {rel.upper() for rel in ours or ()}
    if owned and all(separate(rel, who) for rel, (who, _) in owned.items()):
        design |= {f for f in now if f.startswith(ledger.JOURNAL_PREFIX) and '/' not in f}
    for rel in sorted(now):
        if rel.endswith('/'):
            if rel[:-1].upper() not in folders and not rel.startswith(call_weapons.BACKUP + '/'):
                wrong.append(f'left: {rel}')
        elif rel.upper() not in mine:
            if rel in design or rel.startswith(call_weapons.BACKUP + '/'):
                kept.append(rel)
            else:
                wrong.append(f'left{", the old version\'s" if rel.upper() in old else ""}: {rel}')
    table = modfiles.read(os.path.join(profile, *call_weapons.TABLE.split('/')))
    if table is not None:
        ids = call_weapons.row_ids(table)
        if ids[:len(stock_ids)] != stock_ids:
            wrong.append('the weapon table\'s own rows moved')
        live = [i for i in ids[len(stock_ids):] if not i.startswith(calls.RETIRED_PREFIX)]
        if live:
            wrong.append(f'{len(live)} weapon rows of ours are not placeholders: {", ".join(live[:3])}')
    return kept, wrong


def pool_problems(root: str) -> list[str]:
    """What is wrong with the block pool every place streams its ground through: its STREAM of this version, and the MAC, MAD and FMBs
    those of the same install (each block parked in all of them where the STREAM says: streamworld.problems, of what is in Mods now)."""
    import streamworld
    name = streamworld.MAP_FILE.removesuffix('.MAC')
    files = {}
    for ours in (streamworld.STREAM_FILE, streamworld.MAP_FILE, streamworld.COLLISION_FILE, *map(streamworld.file_name, range(streamworld.POOL))):
        there = ours.replace(name, streamworld.RANGE_MAP)
        data = modfiles.read(os.path.join(root, 'Mods', 'MAP', there))
        if data is None:
            return [f'the block pool: no {there}']
        files[ours] = data
    return [f'the block pool: {line}' for line in streamworld.problems(files)]


def verify(root: str) -> list[str]:
    """What is wrong with the real places in <root>/Mods: every place of the model pack whole and offered."""
    import bigworld_mission
    import make_edf5_campaign as campaign
    import map_pack_index
    import obj_model
    import streamworld
    import worldbuildings_pack as wb
    import worldmap
    wrong: list[str] = []
    maps = os.path.join(root, 'Mods', 'MAP')
    plans = bigworld_mission.plans()
    data, why = wb._checked(obj_model.model_dir(wb.MODEL_DIR))
    if why or set(data) != {p.upper() for p in plans}:
        wrong.append(f'the model pack: {why or "its places are not the missions\' places"}')
    here = wb.installed(root)
    wrong += [f'{p}: not installed' for p in sorted({p.upper() for p in plans} - set(here))]
    listed: set[str] = set()
    checked: dict[str, tuple[int, int]] = {}
    for place in sorted(here):
        text = (modfiles.read(os.path.join(maps, f'{streamworld.place_map(place)}.PACKS')) or b'').decode('ascii').splitlines()
        if not text or text[0] != wb.LIST_MAGIC:
            wrong.append(f'{place}: its PACKS is not a list')
            continue
        for line in text[1:]:
            name, size, crc = line.split('\t')
            listed.add(name.upper())
            if name not in checked:
                raw = modfiles.read(os.path.join(maps, name)) or b''
                checked[name] = (len(raw), zlib.crc32(raw))
            if checked[name] != (int(size), int(crc, 16)):
                wrong.append(f'{place}: {name} is not what its PACKS lists')
    packs = {f'{n}.{kind}' for n in map_pack_index.packs(maps) for kind in ('MAC', 'RAB', 'MAD', 'IDX')}
    wrong += pool_problems(root)
    wrong += [f'in no PACKS: {n}' for n in sorted(packs - listed)]
    for place, plan in plans.items():
        for rel, script in bigworld_mission.files(place, plan).items():
            if modfiles.read(os.path.join(root, 'Mods', *rel.split('/'))) != script:
                wrong.append(f'missing or other bytes: {rel}')
    import configparser
    ini = configparser.ConfigParser()
    ini.read_string((modfiles.read(os.path.join(root, 'Mods', *campaign.PACKS_FILE.split('/'))) or b'').decode('ascii'))
    section = f'Pack{campaign.CONTENT[campaign.RANGE.tag]}'
    keys = campaign.definition_keys(campaign.RANGE)
    if not ini.has_section(section) or ini.getint(section, 'Rows') != len(keys):
        wrong.append(f'{campaign.PACKS_FILE}: no [{section}] of {len(keys)} rows')
    else:
        mask = ini.get(section, 'Missing')
        wrong += [f'locked in the mission list: {p}' for p in plans
                  if int(mask[keys.index(worldmap.place_key(p)) // 4], 16) >> keys.index(worldmap.place_key(p)) % 4 & 1]
    print(f'  {len(here)} 个地点，{len(packs)} 个物件包文件，按 PACKS 核对了 {len(checked)} 个文件')
    return wrong


# ------------------------------------------------------------------------------------------- the run
def problems(game: str, profile: str | None = None, keep: str | None = None) -> list[str]:
    """Why a run cannot start."""
    out = []
    inside = os.path.normcase(os.path.realpath(game)) + os.sep
    for path in (profile, keep):
        if path and os.path.normcase(os.path.realpath(path) + os.sep).startswith(inside):
            out.append(f'{path} 在游戏目录里：--profile 会被移走用掉，--keep 是新目录，都不能放在这里')
    if profile and not os.path.isfile(os.path.join(profile, '.edf6vc_files.json')):
        out.append(f'{profile} 不是装好的全军出击 Mods（没有归属登记 .edf6vc_files.json）')
    elif profile and os.stat(profile).st_dev != os.stat(game).st_dev:
        out.append(f'{profile} 和游戏不在同一个盘上：只改名放进去，不复制')
    if keep and os.path.exists(keep):
        out.append(f'{keep} 已存在')
    if _running():
        out.append('游戏正在运行（本脚本不会关它）')
    if os.path.exists(_state_path(game)):
        out.append(f'上一次验收没有收尾：先运行 python tools/install_acceptance.py restore --game "{game}"')
    if gamedir.edf_stamp(game) != gamedir.EDF_STAMP:
        out.append('EDF.dll 不是支持的版本')
    if allforces_launch.is_mounted(game) or os.path.exists(_at(game, allforces_launch.BACKUP_DIR)):
        out.append('Mods 目录正处于切换状态（全军出击启动器开着，或上次没还原）')
    if os.path.isfile(vanilla_launch._paths(game)[1]) or os.path.exists(vanilla_launch._p(vanilla_launch.ON)) or os.path.isfile(
            os.path.join(game, allforces_launch.AF_DIR, 'Plugins', vanilla_launch.STATE)):
        out.append('上一次「原版启动」还没恢复 ModLoader.ini / 存档：安装器会先恢复它们，验收就对不上装前清单')
    out += [f'{name} 已存在' for name in (KEPT, STAGED, TRASH) if os.path.exists(_at(game, name))]
    free = shutil.disk_usage(game).free
    if free < FREE_NEEDED:
        out.append(f'游戏所在的盘只剩 {free / 1e9:.0f} GB，需要 {FREE_NEEDED / 1e9:.0f} GB')
    return out


def _child(mode: str, game: str, state: dict, answers: str, warm: bool) -> tuple[int, float]:
    """tools/installer.py MODE as the player's window runs it; its output in the run's folder, its stages here."""
    env = {**os.environ, 'EDF6_ISOLATED_PROFILE': '1', 'EDF6_DIR': game, 'EDF6_SKIP_COOP_SYNC': '1',
           'PYTHONIOENCODING': 'utf-8', 'PYTHONUNBUFFERED': '1'}
    if not warm:
        env['EDF6_INSTALL_CACHE'] = os.path.join(state['folder'], 'cache')
    log = os.path.join(state['folder'], f'{mode}.log')
    began = time.monotonic()
    print(f'installer.py {mode}（日志 {log}）', flush=True)
    child = subprocess.Popen([sys.executable, os.path.join(HERE, 'installer.py'), mode], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                             stderr=subprocess.STDOUT, env=env)
    assert child.stdin is not None and child.stdout is not None
    try:
        state['child'] = child.pid
        modfiles.save_json(_state_path(game), state)
        with contextlib.suppress(OSError):
            child.stdin.write(answers.encode('ascii'))
            child.stdin.close()
        with open(log, 'wb', buffering=0) as f:   # read while it runs
            for line in child.stdout:
                f.write(line)
                if b'[time ' in line:
                    print(line.decode('utf-8', 'replace').rstrip(), flush=True)
        rc = child.wait()
    except BaseException:
        subprocess.run(['taskkill', '/PID', str(child.pid), '/T', '/F'], capture_output=True)   # the run's own installer
        child.wait()
        raise
    finally:
        state['child'] = None
        modfiles.save_json(_state_path(game), state)
    return rc, time.monotonic() - began


@contextlib.contextmanager
def _interruptible() -> Iterator[None]:
    """Closing the console's Ctrl+Break and a polite kill end the run as Ctrl+C does: through the way back."""
    def stop(*_: Any) -> None:
        raise KeyboardInterrupt
    before = {s: signal.signal(s, stop) for s in (signal.SIGTERM, getattr(signal, 'SIGBREAK', signal.SIGTERM))}
    try:
        yield
    finally:
        for s, handler in before.items():
            signal.signal(s, handler)


def begin(game: str) -> dict:
    """The list, the copies, STATE; then the machine's profile aside and the run's in its place."""
    run = uuid.uuid4().hex
    folder = os.path.join(run_root(), time.strftime('%Y%m%d-%H%M%S-') + run[:8])
    os.makedirs(os.path.join(folder, 'root'))
    began = time.monotonic()
    print('列出游戏目录的每个文件并计算哈希……', flush=True)
    before = game_listing(game)
    print(f'  {sum(not k.endswith("/") for k in before)} 个文件，{time.monotonic() - began:.0f} 秒')
    modfiles.save_json(os.path.join(folder, 'before.json'), before)
    there = [name for name in ROOT_FILES if os.path.isfile(_at(game, name))]
    for name in there:
        shutil.copy2(_at(game, name), os.path.join(folder, 'root', name))
    state = {'run': run, 'folder': folder, 'root': there, 'child': None,
             'had_profile': os.path.isdir(_at(game, allforces_launch.AF_DIR))}
    modfiles.save_json(_state_path(game), state)
    return state


class Theirs:
    """What of the run's profile is not All Forces' ({file: sha256}) and, of an older version's, what was its. `separate`: those of
    a SEPARATE tool ("": no hash): an install lays its underlay and texture pool into every map and an uninstall takes them out
    of every map (make_map_underlay.remove), those the tool had shipped in it too, each under that tool's name in the ledger. So
    they must be there and be what the ledger says of them: then that tool can still replace and remove them."""
    def __init__(self, files: dict[str, str], ours: Iterable[str] | None = None, folders: Iterable[str] | None = None,
                 separate: Iterable[str] = ()) -> None:
        self.files, self.separate = files, set(separate)
        self.ours, self.folders = None if ours is None else set(ours), None if folders is None else set(folders)

    def save(self, path: str) -> None:
        modfiles.save_json(path, {'files': self.files, 'separate': sorted(self.separate), **{
            k: sorted(v) for k, v in (('ours', self.ours), ('folders', self.folders)) if v is not None}})


def adopt(game: str, run: str, profile: str | None) -> tuple[dict[str, bytes], Theirs]:
    """(what is to be written into the run's profile, what must be in it as it is to the end). `profile`: one a run kept tells (THEIRS); an
    older version's gets this run's other mod, but not over a file it has (the mode and text tables: both have layers in them),
    and what its records do not name is the player's."""
    def shas(files: dict[str, bytes]) -> dict[str, str]:
        return {rel: modfiles.sha256(data) for rel, data in files.items()}
    if profile is None:
        other = others(game, run)
        return other, Theirs(shas(other))
    told = modfiles.load_json(os.path.join(profile, THEIRS), None)
    if told is not None:
        mark = {MARKER: run.encode('ascii')}
        return mark, Theirs(**{**told, 'files': {**told['files'], **shas(mark)}})
    files = listing(profile)
    ours, there = recorded(profile, files), {f.upper() for f in files}
    new = {rel: data for rel, data in others(game, run).items() if rel.upper() not in there}
    players = {f: e[2] for f, e in files.items() if not f.endswith('/') and f not in ours}
    owned = owners(profile)
    separate = dict.fromkeys((f for f in players if f.upper() in owned), '')
    print(f'  旧版的登记里有 {len(ours)} 个文件；没有登记的 {len(players)} 个按玩家自己的核对：')
    print('\n'.join('    ' + f for f in sorted(players)))
    return new, Theirs({**players, **separate, **shas(new)}, ours, {f for f in files if f.endswith('/')}, separate)


def swap(game: str, state: dict, profile: str | None = None) -> Theirs:
    write, theirs = adopt(game, state['run'], profile)
    if profile:
        theirs.save(os.path.join(state['folder'], 'theirs.json'))
        state['profile'] = profile
        modfiles.save_json(_state_path(game), state)
        os.rename(profile, _at(game, STAGED))
        if os.path.isfile(os.path.join(_at(game, STAGED), THEIRS)):
            os.remove(os.path.join(_at(game, STAGED), THEIRS))
    for rel, data in write.items():
        modfiles.atomic_write(os.path.join(_at(game, STAGED), *rel.split('/')), data)
    if state['had_profile']:
        os.rename(_at(game, allforces_launch.AF_DIR), _at(game, KEPT))
    os.rename(_at(game, STAGED), _at(game, allforces_launch.AF_DIR))
    return theirs


def stages(game: str, state: dict, theirs: Theirs, warm: bool, keep: str | None = None) -> list[str]:
    """Installs, checks, uninstalls, checks. Returns what is wrong."""
    import call_weapons
    profile = _at(game, allforces_launch.AF_DIR)
    bad: list[str] = []

    def idle() -> None:
        if _running():
            raise Stop('验收途中游戏被启动了：不再继续')
    stock_ids = call_weapons.row_ids(call_weapons.stock(game, call_weapons.TABLE))
    idle()
    rc, seconds = _child('install', game, state, '', warm)
    size = sum(e[0] for e in _sizes(profile))
    print(f'  安装：退出码 {rc}，{seconds:.0f} 秒，{size / 1e9:.1f} GB')
    if rc or not allforces_launch.is_installed(game):
        return [f'the install: exit code {rc}, see install.log']
    idle()
    with allforces_launch.mounted(game):
        bad += verify(game)
    rc, _ = _child('check', game, state, '', warm)
    if rc:
        bad.append(f'installer.py check: exit code {rc}, see check.log')
    bad += [f'changed or gone while installed, another mod\'s: {rel}' for rel, sha in theirs.files.items()
            if rel not in _layered() and rel not in theirs.separate and modfiles.sha256(modfiles.read(os.path.join(profile, *rel.split('/'))) or b'') != sha]
    if keep:
        began = time.monotonic()
        shutil.copytree(profile, keep)
        theirs.save(os.path.join(keep, THEIRS))
        print(f'  装好的 profile 已复制到 {keep}，{time.monotonic() - began:.0f} 秒')
    idle()
    state['uninstalling'] = True
    modfiles.save_json(_state_path(game), state)
    rc, seconds = _child('uninstall', game, state, '1\ny\n', warm)
    print(f'  卸载：退出码 {rc}，{seconds:.0f} 秒')
    if rc:
        bad.append(f'the uninstall: exit code {rc}, see uninstall.log')
    kept, wrong = residue(profile, theirs.files, stock_ids, theirs.ours, theirs.folders)
    if kept:
        print('  卸载按设计留下：' + '、'.join(kept))
    return bad + wrong


def _sizes(top: str) -> Iterator[tuple[int]]:
    for folder, _, names in os.walk(top):
        for name in names:
            yield (os.path.getsize(os.path.join(folder, name)),)


def _layered() -> set[str]:
    import make_edf5_campaign
    return {make_edf5_campaign.CONFIG, *make_edf5_campaign.TEXTS.values()}


def run(game: str, warm: bool = False, wait_max: float | None = None, profile: str | None = None, keep: str | None = None) -> int:
    if _running():
        print('游戏正在运行：没有做任何事')
        return 1
    with gamelease.lease(game, 'install_acceptance.py', wait_max=wait_max), _interruptible():
        why = problems(game, profile, keep)
        if why:
            print('\n'.join(['没有开始：', *('  ' + w for w in why)]))
            return 1
        state: dict = {}
        bad: list[str] = []
        try:
            state = begin(game)
            bad = stages(game, state, swap(game, state, profile), warm, keep)
        except Stop as e:
            bad.append(str(e))
        except BaseException as e:
            bad.append(f'{type(e).__name__}: {e}')
            if not isinstance(e, (Exception, KeyboardInterrupt)):
                raise
        finally:
            back = ['?']
            try:
                back = restore(game)
            except (Stop, OSError) as e:
                back = [f'{e}']
            if back:
                print('\n'.join(['!!! 游戏目录没有完全还原：', *('  ' + b for b in back[:40]),
                                 f'  处理后运行 python tools/install_acceptance.py restore --game "{game}"（一致之前 {STATE} 一直保留）']))
            elif state:
                print('游戏目录与装前清单逐文件一致')
                shutil.rmtree(os.path.join(state['folder'], 'cache'), ignore_errors=True)
        if state:
            with open(os.path.join(state['folder'], 'result.txt'), 'w', encoding='utf-8') as f:
                f.write('\n'.join(bad) or 'nothing wrong')
        print('\n'.join([*('FAIL ' + line for line in bad[:60]), *([f'（共 {len(bad)} 条，全部在 result.txt）'] if len(bad) > 60 else [])]))
        print(f'日志：{state.get("folder", "-")}')
        print('FAIL' if bad or back else 'PASS')
        return 1 if bad or back else 0


def dry(game: str) -> int:
    """Reads only."""
    def size(name: str) -> str:
        top = _at(game, name)
        return f'{sum(s for s, in _sizes(top)) / 1e9:.1f} GB' if os.path.isdir(top) else '没有'
    swapped = allforces_launch.is_mounted(game)
    own, ours = (allforces_launch.BACKUP_DIR, 'Mods') if swapped else ('Mods', allforces_launch.AF_DIR)
    print(f'游戏目录：{game}\n玩家自己的 Mods（现名 {own}）：{size(own)}；全军出击的（现名 {ours}）：{size(ours)}')
    print(f'会改名：{allforces_launch.AF_DIR} → {KEPT}（不复制、不写入其中任何文件），结束时改回；安装器自己把 Mods 换到 '
          f'{allforces_launch.BACKUP_DIR} 再换回')
    print('会备份并还原：' + '、'.join(n for n in ROOT_FILES if os.path.isfile(_at(game, n))))
    print(f'估计：{MINUTES}；游戏盘临时多占约 21 GB，加 --keep 再多 21 GB，盘剩 {shutil.disk_usage(game).free / 1e9:.0f} GB（要求 {FREE_NEEDED / 1e9:.0f} GB）；'
          f'记录写在 {run_root()}')
    why = problems(game)
    print('\n'.join(['现在不能开始：', *('  ' + w for w in why)]) if why else '现在可以开始')
    return 1 if why else 0


def main(argv: list[str]) -> int:
    mode = 'dry' if '--dry' in argv else argv[0] if argv else ''
    rest = [a for a in argv if a not in ('--dry', mode)]
    game, warm, wait, profile, keep = None, False, None, None, None
    while rest:
        a = rest.pop(0)
        if a == '--game' and rest:
            game = rest.pop(0)
        elif a == '--wait-max-min' and rest:
            wait = float(rest.pop(0)) * 60
        elif a in ('--profile', '--keep') and rest:
            path = os.path.abspath(rest.pop(0))
            profile, keep = (path, keep) if a == '--profile' else (profile, path)
        elif a == '--warm':
            warm = True
        elif a != 'run':
            mode = ''
    game = game or gamedir.find()
    if mode not in ('dry', 'run', 'restore') or not game or not gamedir.is_game(game):
        print(__doc__ if game else '没有找到游戏目录：--game DIR')
        return 2
    game = os.path.normpath(game)
    checklock.children_die_with_me()   # killed, it leaves no installer writing behind it
    try:
        if mode == 'dry':
            return dry(game)
        if mode == 'run':
            return run(game, warm, wait, profile, keep)
        if not os.path.exists(_state_path(game)):
            print('没有需要还原的验收')
            return 0
        with gamelease.lease(game, 'install_acceptance.py restore', wait_max=wait):
            left = restore(game)
        print('\n'.join(['!!! 与装前清单不一致：', *left[:60]]) if left else '已还原，与装前清单逐文件一致')
        return 1 if left else 0
    except gamelease.WaitExpired as e:
        print(f'{e}：没有做任何事')
        return gamelease.WAIT_EXPIRED
    except Stop as e:
        print(e)
        return 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
