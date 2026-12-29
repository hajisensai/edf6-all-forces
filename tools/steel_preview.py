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
DEM = 'Plugins/EDF6VehicleCrew.worlddem.bin'
LOCAL_POINTS = 'MISSION/EDF6/EDF6TR_RANGE/MISSION.RMPA'
COVER = PLUGINS[-1]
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
        members = (*PLUGINS, DEM) if DEM in info['files'] else PLUGINS
        if set(info['files']) != set(members):
            raise ValueError('压缩包中含有清单以外的插件。')
        for name in members:
            if z.namelist().count(name) != 1 or z.getinfo(name).file_size > 256*1024*1024:
                raise ValueError('文件清单异常 ' + name)
            raw = z.read(name)
            if not raw or hashlib.sha256(raw).hexdigest() != info['files'][name]:
                raise ValueError('候选包校验失败 ' + name)
            files[name] = raw
    return info, files


def load_street(files: dict, folder: Path, dem: Path, cover: Path, coords, *, expected=None) -> dict:
    """Validate local data before adding any of its original game-derived files to the placement."""
    from earth_local_files import validate
    paths, seen = validate(folder,dem,*coords)
    raw = (folder/'survey.json').read_bytes()
    verified = json.loads(raw)
    if expected is not None:
        if (not expected or hashlib.sha256(raw).hexdigest()!=expected.get('survey') or
                seen['hash']!=expected.get('hash') or seen['buildings']!=expected.get('buildings')
                or seen['groups']!=expected.get('groups')):
            raise ValueError('本地街区与实测版本不一致。')
    staged = {}
    for name,path,limit in ((DEM,dem,256*1024**2),(COVER,cover,256*1024**2)):
        if path.is_symlink() or not 0 < path.stat().st_size <= limit:
            raise ValueError('区域文件不完整。')
        data = path.read_bytes()
        if expected is not None and hashlib.sha256(data).hexdigest() != expected['dem' if name==DEM else 'cover']:
            raise ValueError('地理包与本地街区清单不一致。')
        staged[name] = data
    for dest,path in paths.items():
        data = path.read_bytes()
        if hashlib.sha256(data).hexdigest()!=verified['files'][path.name]['sha256']:
            raise ValueError('读取街区时检测到内容变化。')
        staged[dest] = data
    files.update(staged)
    counts = verified.get('height_basis',{})
    print(f'地物记录 {seen["buildings"]} 栋，其中地图标注高度 {counts.get("height",0)} 栋，按层数估高 {counts.get("levels",0)} 栋。')
    print(f'道路 {seen["source_roads"]} 条，水域节点 {seen["wet"]} 个。已有精细测区保留原始数据。')
    print('© OpenStreetMap contributors · ODbL 1.0 · https://www.openstreetmap.org/copyright')
    return seen


def prepare_town(args, info: dict, files: dict, root: Path, game: Path, work: Path):
    """Return placement sources while the launcher owns the temporary directory."""
    if not args.town:
        geographic_assets(args,info,files,root)
        if not args.krumlov:
            return None
        sample = info['local_sample']
        if not sample.get('spawn_receipt'):
            return None
        receipt = root/'urban-analysis'/('krum-spawn3.json' if sample.get('parked') else 'krum-spawn.json')
        if digest(receipt)!=sample['spawn_receipt']:
            raise ValueError('街区出生点校验记录已变化。')
        return root/'urban-local',root/'urban-raw'/'krumlov'/Path(DEM).name,json.loads(receipt.read_bytes())
    if args.region or args.krumlov or not args.earth or DEM not in info.get('files',{}):
        raise ValueError('街区预取必须单独指定 --earth LAT LON。')
    import earth_survey
    base = work/'original-cover.bin'
    base.write_bytes(files[COVER])
    area = work/'place'
    if args.town=='online':
        print('将请求选定地点的地图范围及地形分块。原始公开资料缓存在本机。',flush=True)
    result = earth_survey.build(root,area,*args.earth,game=game,online=args.town=='online',cover=base)
    # Reuse the same float32 origin for both geometry and the native mission.
    args.earth = (result['latitude'],result['longitude'])
    folder,dem,cover = area/'local',area/Path(DEM).name,area/Path(COVER).name
    if digest(dem)!=result['height']['sha256'] or digest(cover)!=result['cover']['sha256']:
        raise ValueError('地理校验结果与本机数据不符。')
    seen = load_street(files,folder,dem,cover,args.earth)
    if seen!=result['census']:
        raise ValueError('街区清单已改变。')
    return (folder,dem,None) if seen['buildings'] else None


def clear_vehicles(mods: Path, files: dict, town) -> None:
    if town is None:
        return
    import earth_local_spawn as spawn
    folder,dem,receipt = town
    if digest(dem)!=hashlib.sha256(files[DEM]).hexdigest():
        raise ValueError('检查车位前高程资料已改变。')
    if receipt is None:
        receipt = spawn.prepare(mods,folder,dem,parked=True)
    mission = (mods/spawn.RANGE/'MISSION.AC').read_bytes()
    source = (mods/LOCAL_POINTS).read_bytes()
    updated = spawn.apply(source,receipt,mission=mission,folder=folder,dem=dem,mods=mods)
    if receipt['moves']:
        files[LOCAL_POINTS] = updated
    print(f'检查车位 {receipt["examined"]}/{receipt["vehicles"]}，临时平移 {len(receipt["moves"])} 处。')
    for move in receipt['moves']:
        print(f'  车位 {move["slot"]} 在本地 X、Z 轴分别移动 {move["dx"]}、{move["dz"]} 米。')
    if receipt['unresolved']:
        print('以下车位缺少可靠的几何或方向，保留原位',receipt['unresolved'])


def geographic_assets(args, info: dict, files: dict, root: Path) -> None:
    """All preprocessing is done before acquiring the game. Networking is opt-in."""
    if args.krumlov:
        if args.region or args.earth is not None:
            raise ValueError('街区示例已有固定的经纬度和地理包。')
        args.earth = (48.8107,14.3150)
        raw, built = root/'urban-raw'/'krumlov',root/'urban-local'
        dem, cover = raw/Path(DEM).name, raw/Path(COVER).name
        load_street(files,built,dem,cover,args.earth,expected=info.get('local_sample',{}))
        return
    if not args.region:
        return
    if not args.earth or DEM not in info.get('files',{}):
        raise ValueError('地表预取需要有增量高程功能的版本和 --earth LAT LON。')
    import worlddem_fetch as dem
    import worldcover_fetch as esa
    a,b = args.earth
    if not (-90 < a < 90 and -180 <= b <= 180):
        raise ValueError('请选择两极以外的有效经纬度。')
    online = args.region == 'online'
    if online:
        print('将向公开数据服务请求该地区的图幅和字节范围，可据此推测约略位置。')
    with tempfile.TemporaryDirectory(prefix='edf6-earth-') as temp:
        out = Path(temp)
        # The base land cover includes all earlier packaged sites. Keep
        # it intact if any required file or centre fails validation.
        base = out/'base.bin'
        base.write_bytes(files[COVER])
        heights = dem.build(root/'earth-cog',out,a,b,online=online)
        grid = dem.read_center(out/dem.PACK,a,b)
        cover = esa.build(root/'esa-any'/'cache',out,a,b,online=online,base=base)
        staged = {}
        for name,receipt in ((DEM,heights),(COVER,cover)):
            payload = (out/Path(name).name).read_bytes()
            if len(payload)>256*1024**2 or hashlib.sha256(payload).hexdigest()!=receipt['sha256']:
                raise ValueError('区域数据未通过完整性核对。')
            staged[name] = payload
        files.update(staged)
    print(f'本次地形中心约 {grid["raw_m"]:.2f} 米，30 米图块 {heights["glo30"]} 个，90 米图块 {heights["glo90"]} 个。')
    print(f'地表分类命中 {cover["matched"]}/{cover["requested"]} 块，优先使用已安装测区内的原始地形。')
    if heights['missing']:
        print(f'周边缺少 {heights["missing"]} 块高程，缺失处保留原有地形。')


def tested_graphics(info: dict) -> tuple[str, ...]:
    """Pick only measured, known renderer switches. Never apply probe or timing flags."""
    allowed = (*DX12, 'NativePostShared12=1', 'NativeField12=1', 'NativeFieldShadow12=1',
               'NativeScars12=1', 'NativeRayPack12=1', 'NativeFieldMulti12=1')
    tested = set(info.get('tested_config', ()))
    # The historical timing run and the functional build may differ.
    # Preserve the existing baseline but require an exact per-pass receipt
    # bound to the delivered pair for any newer native stages.
    check = info.get('graphics_test', {})
    files = info.get('files', {})
    passes = check.get('passes', {})
    if (files.get(PLUGINS[0]) and files.get(PLUGINS[2])
            and check.get('sha256') == files[PLUGINS[0]]
            and check.get('land_sha256') == files[PLUGINS[2]]
            and passes.get('verified') is True and passes.get('problems') == []):
        def published(name):
            branch = passes.get('paths', {}).get(name, {})
            proofs = passes.get('proofs', {}).get(name, [])
            return (branch.get('native', 0) > 0 and branch.get('fallback') == 0 and proofs and
                    branch.get('approved') == branch.get('proof') == len(proofs) and
                    branch.get('generation') == proofs[-1].get('generation') and
                    all(p.get('bytes', 0) > 0 and p.get('changed', 0) > 0 for p in proofs))

        if published('alpha') and published('history'):
            allowed += ('NativeLayer12=1',)
        if published('fxaa'):
            allowed += ('NativeFXAA12=1',)
        if published('filter'):
            allowed += ('NativeAO12=1',)
        if published('shadow'):
            allowed += ('NativeLighting12=1',)
        if published('sky'):
            allowed += ('NativeSky12=1',)
        if published('decal'):
            allowed += ('NativeDecal12=1',)

        def accepted(stage):
            return stage.get('verified') is True and stage.get('problems') == []

        # Keep activation scoped to full on-device receipts. A shader that only
        # compiled, or an offscreen comparison without submission, is not enough.
        clusters = check.get('clusters', {})
        if accepted(clusters) and clusters.get('complete') is True and not clusters.get('fallback', 1):
            allowed += ('NativeCluster12=1',)
        compute = check.get('compute', {})
        if (accepted(compute) and not compute.get('fallback', 1) and not compute.get('mismatches', 1)
                and {'slots', 'air', 'advance', 'view'} <= set(compute.get('native_stages', ()))):
            allowed += ('NativeCompute12=1',)
        leaves = check.get('foliage', {})
        if (accepted(leaves) and any(r.get('native', 0) > 0 and not r.get('fallback', 1)
                                     for r in leaves.get('paths', {}).values())):
            allowed += ('NativeLeaf12=1',)
        geometry = check.get('geometry', {})
        if (info.get('verified_shared_depth') is True and
                all(x in tested for x in ('NativeField12=1', 'NativeFieldShadow12=1', 'NativePostShared12=1',
                                          'NativeFieldMulti12=1', 'NativeFieldColor12=1', 'NativeMesh12=1')) and
                all(accepted(geometry.get(k, {})) for k in ('field', 'models', 'colour')) and
                geometry['field'].get('last', {}).get('draws', 0) > 0 and
                geometry['colour'].get('merged_reports', 0) > 0):
            allowed += ('NativeFieldColor12=1', 'NativeMesh12=1')
        # A proof-only or single-sample-only run cannot qualify the interface.
        ui = check.get('interface', {})
        masks = ui.get('masks', {})
        ms = ui.get('samples', {})
        if (masks.get('verified') is True and masks.get('fallback') == 0 and masks.get('submitted', 0) > 0
                and ms.get('verified') is True and ms.get('submitted', 0) > 0 and ms.get('fallback') == 0
                and ms.get('different') == ms.get('resolvedDifferent') == 0
                and ms.get('samples', 0) > 0 and ms['samples'] == ms.get('pixels', 0)*8):
            allowed += ('NativeInterface12=1',)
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
        values.extend(('EarthRange=1', f'EarthLatitude={lat:.12f}', f'EarthLongitude={lon:.12f}'))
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
    from earth_local_files import allowed
    additional = set(files).difference((*PLUGINS, DEM, MAP, INI, *stage_steel_primer.FRAME_FILES))
    local = 'MAP/AF_PLACE_EARTHLOCAL.PROPS' in files and DEM in files and INI in files
    if (drive.anything_left(game) or (mods/'Plugins/EDF6Autopilot.dll').exists()
            or any(not allowed(k) and not (k==LOCAL_POINTS and local) for k in additional)):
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
    parser.add_argument('--town',choices=('offline','online'),help='generate one local street layer with public data and the installed assets')
    parser.add_argument('--region',choices=('offline','online'),help='cache-only or opt-in regional elevation and land-cover fetch')
    parser.add_argument('--krumlov',action='store_true',help='load the verified local town and its matching terrain')
    parser.add_argument('--menu', action='store_true')
    parser.add_argument('--earth', nargs=2, type=float, metavar=('LAT', 'LON'))
    args = parser.parse_args()
    if args.menu:
        if args.play or args.test_restore or args.earth or args.region or args.town or args.krumlov or args.tested_graphics or args.dx12 or args.shared or args.field or args.shadow:
            parser.error('--menu cannot be mixed with a preset')
        print('EDF6 全军出击 · 本地试用')
        print('1  日常设置    2  DX12 分段试用    3  本地地理起点    4  仅检查挂载和还原')
        print('5  克鲁姆洛夫街区    6  在线预取附近地形    7  使用缓存地形')
        print('8  在线预取并生成附近街区    9  使用缓存生成街区    0  退出')
        print('6 和 8 将向公开数据服务请求分块，地形和地表下载上限 72 MiB。')
        print('8 还会向 Overpass API 发送选定地点的精确查询范围，另下载最多 36 MiB。')
        print('其余地理选项只用本机资料。已有街区以原测区为准。')
        choice = input('选择 0–9  ').strip()
        if choice == '0':
            return
        if choice not in ('1','2','3','4','5','6','7','8','9'):
            parser.error('请选择 0–9。')
        args.play = choice != '4'
        args.test_restore = choice == '4'
        args.tested_graphics = choice == '2'
        args.krumlov = choice == '5'
        args.region = {'6':'online','7':'offline'}.get(choice)
        args.town = {'8':'online','9':'offline'}.get(choice)
        if choice in ('3','6','7','8','9'):
            try:
                args.earth = (float(input('纬度（北正南负）  ')),float(input('经度（东正西负）  ')))
            except ValueError:
                parser.error('请输入十进制度数。')
        if args.earth or args.krumlov:
            print('进入离线基础试验场 AF_STREAM_RANGE 即可使用所选地理起点。')
    if args.tested_graphics and (args.dx12 or args.shared or args.field or args.shadow):
        parser.error('--tested-graphics selects its own graphics switches')
    game = gamedir.find_or_dev()
    info, files = archive_parts(args.archive, Path(game))
    with tempfile.TemporaryDirectory(prefix='edf6-survey-') as work:
        town = prepare_town(args,info,files,Path(__file__).resolve().parents[1]/'build',Path(game),Path(work))
        launch_prepared(args,game,info,files,town)


def verified_hud(info: dict) -> bool:
    """Reject stale or incomplete evidence for either independently captured layout."""
    files = info.get('files', {})
    layouts = info.get('hud_layouts', {})
    if not isinstance(layouts, dict) or set(layouts) != {'tank', 'infantry'}:
        return False
    identities = set()
    for label, hud in layouts.items():
        if (not isinstance(hud, dict) or hud.get('layout') != label
                or not files.get(PLUGINS[0]) or not files.get(PLUGINS[2])
                or hud.get('sha256') != files[PLUGINS[0]] or hud.get('land_sha256') != files[PLUGINS[2]]
                or hud.get('verified') is not True or hud.get('direct') is not True
                or hud.get('problems') != [] or not hud.get('log_sha256')):
            return False
        identities.add(hud['log_sha256'])
        frames = hud.get('frames', [])
        if not frames or frames[-1].get('visible') is not True:
            return False
        qualified = {row.get('sha256') for row in frames if row.get('visible') is True
                     and row.get('radar', 0) >= 250 and row.get('armour', 0) >= 100
                     and row.get('weapon', 0) >= 50
                     and row.get('reticle', 0) >= (85 if label == 'infantry' else 13)}
        if len(qualified - {None, ''}) < 3:
            return False
    return len(identities) == 2


def launch_prepared(args,game,info,files,town):
    requested = settings(args)
    if args.tested_graphics:
        graphics = tested_graphics(info)
        # A pass-by-pass comparison cannot prove that the final backbuffer
        # also contains every HUD element. Require an independent full HUD
        # observation for this exact build before enabling its presenter.
        if not verified_hud(info):
            graphics = tuple('NativePresent12=0' if key=='NativePresent12=1' else key for key in graphics)
            print('本版尚未通过最终雷达及准星核对，保留日常交换链。')
        print('本局临时图形选项', ' '.join(graphics))
        requested = (*graphics, *requested)
    with gamelease.lease(game, 'All Forces local preview'):
        if not (Path(game)/allforces_launch.AF_DIR).is_dir() or allforces_launch.is_mounted(game):
            raise RuntimeError('请先结束现有挂载，日常安装保持原样。')
        if not (args.play or args.test_restore):
            clear_vehicles(Path(game)/allforces_launch.AF_DIR,files,town)
            prepare(Path(game)/allforces_launch.AF_DIR, info, files, requested)
            print('只读校验通过，未启动或更改游戏。')
            return
        with drive.test_mount(game):
            clear_vehicles(Path(game)/'Mods',files,town)
            prepare(Path(game)/'Mods', info, files, requested)
            with session(game, files):
                if args.play:
                    print('正在启动离线试用。请保留此窗口，退出游戏后将自动还原。', flush=True)
                    gamelaunch.launch(game)
                    while drive.game_pids():
                        time.sleep(1)


if __name__ == '__main__':
    main()
