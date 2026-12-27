"""Launch a local, verified All Forces bundle for one offline session.

Uses the repository game queue and the recoverable file transaction shared
by the offline drivers. No autopilot, scripted input or persistent upgrade.
"""
from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import tempfile
import time
import zipfile

import _paths  # noqa: F401
import allforces_launch
import drive
import gamedir
import gamelaunch
import gamelease
import land_battleship_mission
import stage_steel_terrain
import stage_steel_primer

PLUGINS = ('Plugins/EDF6VehicleCrew.dll', 'Plugins/EDF6AutoTurret.dll',
           'Plugins/EDF6LandBattleship.dll', 'Plugins/EDF6VehicleCrew.worldcover.bin')
MAP = 'MAP/AF_STEELTIDE.MAC'
INI = 'Plugins/EDF6VehicleCrew.ini'
DX12 = ('NativePresent12=1', 'NativeCloud12=1', 'NativePost12=1', 'FrameD3D12=0')


def digest(path: Path):
    if not path.exists():
        return None
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def archive_parts(archive: Path, game: Path):
    with zipfile.ZipFile(archive) as z:
        info = json.loads(z.read('candidate.json'))
        if info.get('version') != 1 or not info.get('engine') or digest(game/'EDF.dll') != info['engine']:
            raise ValueError('原版 EDF.dll 与实测版本不一致。')
        files = {}
        for name in PLUGINS:
            if z.namelist().count(name) != 1 or z.getinfo(name).file_size > 256*1024*1024:
                raise ValueError('文件清单异常 ' + name)
            raw = z.read(name)
            if not raw or hashlib.sha256(raw).hexdigest() != info['files'][name]:
                raise ValueError('候选包校验失败 ' + name)
            files[name] = raw
    return info, files


def tested_graphics(info: dict) -> tuple[str, ...]:
    """Pick only measured, known renderer switches. Never apply probe or timing flags."""
    allowed = (*DX12, 'NativePostShared12=1', 'NativeField12=1', 'NativeFieldShadow12=1',
               'NativeScars12=1', 'NativeRayPack12=1', 'NativeFieldMulti12=1')
    tested = set(info.get('tested_config', ()))
    values = tuple(item for item in allowed if item in tested)
    if not set(DX12).issubset(values):
        raise ValueError('这版候选包没有完整的分段渲染实测记录。')
    if ('NativePostShared12=1' in values and 'NativeField12=1' in values and
            info.get('verified_shared_depth') is not True):
        # A successful performance run alone cannot establish visibility equivalence.
        # The early shared depth prototype can pass the offscreen checks and still
        # differ on live opaque pixels. Leave depth to the normal game on those builds.
        print('这个包尚未通过实机共享深度一致性检查，本次保留原版地形深度和阴影。')
        values = tuple(item for item in values if not item.startswith(('NativeField','NativeScars12=')))
        return (*values, 'NativeField12=0', 'NativeFieldShadow12=0', 'NativeFieldMulti12=0', 'NativeScars12=0')
    return values


def settings(args):
    values = list(DX12 if args.dx12 else ())
    if args.shared:
        if not args.dx12:
            raise ValueError('--shared 需要 --dx12。')
        values.append('NativePostShared12=1')
    if args.field:
        values.append('NativeField12=1')
    if args.shadow:
        values.append('NativeFieldShadow12=1')
    if args.earth is not None:
        lat, lon = args.earth
        if not (-90 <= lat <= 90 and -180 <= lon <= 180):
            raise ValueError('纬度须在 ±90 度内，经度须在 ±180 度内。')
        values.extend(('EarthRange=1', f'EarthLatitude={lat:.7f}', f'EarthLongitude={lon:.7f}'))
    return tuple(values)


def prepare(mods: Path, info, files: dict, overrides: tuple):
    """Validate the installed mission without copying any game content into the archive."""
    land_battleship_mission.require_current(str(mods))
    if not (mods/PLUGINS[0]).is_file() or not (mods/INI).is_file():
        raise FileNotFoundError('未找到完整全军出击安装。')
    archive = mods/MAP
    observed = digest(archive)
    if observed and observed == info.get('source_map'):
        with tempfile.TemporaryDirectory(prefix='edf6-steel-') as folder:
            candidate = Path(folder)/archive.name
            evidence = stage_steel_terrain.stage(archive.parent, candidate)
            if (evidence['source_sha256'] != observed or evidence['candidate_sha256'] != info['tested_map']
                    or evidence['slots'] != 144 or not evidence['identical'] or digest(candidate) != info['tested_map']):
                raise ValueError('临时地图与实测版本不一致。')
            files[MAP] = candidate.read_bytes()
            print('已核对 144 个活动地块和', len(evidence['identical']), '份完全相同的旧模型。')
    elif not observed or observed != info.get('tested_map'):
        raise ValueError('钢铁洪流地图与已验证的源文件及优化版均不匹配。')
    frame = info.get('primer_frame', False)
    lookahead = info.get('primer_lookahead', False)
    distance = info.get('primer_distance',.5 if lookahead else 0.)
    if (type(frame) is not bool or type(lookahead) is not bool or (lookahead and not frame)
            or type(distance) not in (int,float) or distance not in ((.5,1.) if lookahead else (0.,))
            or (frame and not info.get('primer_pose'))):
        raise ValueError('候选包的关节试验模式与校验清单不一致。')
    if meta := info.get('primer_pose'):
        stage = stage_steel_primer.stage_frame if frame else stage_steel_primer.stage
        hashes = stage_steel_primer.frame_hashes if frame else stage_steel_primer.hashes
        trial = stage_steel_primer.stage_lookahead(mods,distance=distance) if lookahead else stage(mods)
        if hashes(mods,trial) != meta:
            raise ValueError('昆虫载具关节文件与实测版本不一致。')
        files.update(trial)
    if overrides:
        files[INI] = drive.ini_text_with((mods/INI).read_bytes(), overrides)
    return files


@contextmanager
def session(game: str, files: dict):
    """Mount only a fixed allow-list. Keep changed user data under the normal recovery policy."""
    mods = Path(game)/'Mods'
    drive.require_closed()
    if (drive.anything_left(game) or (mods/'Plugins/EDF6Autopilot.dll').exists()
            or set(files).difference((*PLUGINS, MAP, INI, *stage_steel_primer.FRAME_FILES))):
        raise RuntimeError('存在未还原的测试或未知文件，未写入候选版。')
    for name in files:
        if (mods/name).resolve() != mods.resolve()/name:
            raise RuntimeError('候选目标不应是链接 ' + name)
    before = {name:digest(mods/name) for name in files}
    try:
        for name, data in files.items():
            expected = hashlib.sha256(data).hexdigest()
            if expected != before[name]:
                drive.place_file(game, name, data)
            if digest(mods/name) != expected:
                raise RuntimeError('挂载校验失败 ' + name)
        yield
    finally:
        # Never touch live files, even on a console interruption.
        while drive.game_pids():
            time.sleep(1)
        if not drive.restore_placed(game):
            raise RuntimeError('有文件被外部修改，保留其内容和备份，请检查原版还原清单。')
        changed = [name for name, old in before.items() if digest(mods/name) != old]
        if changed:
            raise RuntimeError('以下文件与进入前不同 ' + ', '.join(changed))
        print('候选文件已全部还原，原文件逐项校验通过。')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    action = parser.add_mutually_exclusive_group()
    action.add_argument('--play', action='store_true', help='launch the normal game and wait for it to close')
    action.add_argument('--test-restore', action='store_true', help='verify temporary placement without launching the game')
    parser.add_argument('--tested-graphics', action='store_true', help='use the graphics paths measured for this bundle')
    parser.add_argument('--dx12', action='store_true')
    parser.add_argument('--shared', action='store_true')
    parser.add_argument('--field', action='store_true')
    parser.add_argument('--shadow', action='store_true')
    parser.add_argument('--menu', action='store_true')
    parser.add_argument('--earth', nargs=2, type=float, metavar=('LAT', 'LON'))
    args = parser.parse_args()
    if args.menu:
        if args.play or args.test_restore or args.earth or args.tested_graphics or args.dx12 or args.shared or args.field or args.shadow:
            parser.error('--menu cannot be mixed with a preset')
        print('EDF6 全军出击 · 本地试用')
        print('1  沿用日常显示与帧率设置    2  DX12 分段试用    3  地理起点    4  只检查挂载和还原    0  退出')
        choice = input('选择 0–4  ').strip()
        if choice == '0':
            return
        if choice not in ('1','2','3','4'):
            parser.error('请选择 0–4。')
        args.play = choice != '4'
        args.test_restore = choice == '4'
        args.tested_graphics = choice == '2'
        if choice == '3':
            try:
                args.earth = (float(input('纬度（北正南负）  ')),float(input('经度（东正西负）  ')))
            except ValueError:
                parser.error('请输入十进制度数。')
            print('进入基础试验场 AF_STREAM_RANGE 即可使用所选地理起点。')
    if args.tested_graphics and (args.dx12 or args.shared or args.field or args.shadow):
        parser.error('--tested-graphics selects its own graphics switches')
    requested = settings(args)
    game = gamedir.find_or_dev()
    info, files = archive_parts(args.archive, Path(game))
    if args.tested_graphics:
        graphics = tested_graphics(info)
        print('本局临时图形选项', ' '.join(graphics))
        requested = (*graphics, *requested)
    if not (args.play or args.test_restore):
        prepare(Path(game)/allforces_launch.AF_DIR, info, files, requested)
        print('只读校验通过，未启动或更改游戏。')
        return
    with gamelease.lease(game, 'All Forces local preview'):
        if not (Path(game)/allforces_launch.AF_DIR).is_dir() or allforces_launch.is_mounted(game):
            raise RuntimeError('请先结束现有挂载，日常安装保持原样。')
        with drive.test_mount(game):
            prepare(Path(game)/'Mods', info, files, requested)
            with session(game, files):
                if args.play:
                    print('正在启动离线试用。请保留此窗口，退出游戏后将自动还原。', flush=True)
                    gamelaunch.launch(game)
                    while drive.game_pids():
                        time.sleep(1)


if __name__ == '__main__':
    main()
