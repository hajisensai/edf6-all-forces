"""Builds the unzip-and-run release: release/EDF6VehicleCrew-<version>.zip holding
  EDF6VehicleCrew安装器.exe  (tools/installer.py frozen by PyInstaller; inside it every plugin of installer.PLUGINS,
                              EDF6VehicleCrew and EDF6AutoTurret, each its dll + ini, and the data builders,
                              autoturret/tools/build.py among them; and the slim generator EDF6VehicleCrew.generator.exe,
                              tools/loadout_generator.py frozen on its own (build_generator), which install copies into
                              Mods/Plugins for the in-game loadout menu instead of the whole installer)
  说明.txt / README.txt       how to install, in Chinese / in English (README, README_EN)
  models/<name>/...           the user-supplied vehicle models (RELEASE_MODELS) found by pylib/obj_model.py model_dir()
                              ($EDF6VC_MODELS, models/ in the repository, the developer's folder); the installer reads
                              them from models/ next to itself, and skips what a missing one would make
The version is the one CMakeLists.txt project(VERSION) sets, the same the DLL reports (src/version.h.in).
Run build.cmd first: the exe bundles build/Mods/Plugins/<plugin>.dll and .ini (plugin_data()) as they are now.
Needs PyInstaller (python -m pip install pyinstaller).

Usage: python tools/build_release.py [--suffix=TEXT] [--expect VERSION]
  --suffix   appended to the file name's version (CI: --suffix=-build.<commit>; with = since it starts with -)
  --expect   fail unless CMakeLists.txt's version is this one (CI: the pushed tag vX.Y.Z)
  --arsenal-blend PATH   import the Arsenal Bird model before packaging; also accepts EDF6VC_ARSENAL_BLEND
Prints the zip's path last.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
PLUGINS = os.path.join(ROOT, 'build', 'Mods', 'Plugins')
EXE_NAME = 'EDF6VehicleCrew安装器'
OUT = os.path.join(ROOT, 'release')
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import installer  # noqa: E402
import release_index  # noqa: E402
import wt_sound  # noqa: E402  (PLUGINS: what the exe ships and installs)
import xm_units  # noqa: E402
WORK = os.path.join(ROOT, 'build', 'pyinstaller')
GENERATOR_NAME = os.path.splitext(installer.GENERATOR)[0]   # EDF6VehicleCrew.generator(.exe)
# What the slim generator must not pull in: PyInstaller follows every import statement, function-level ones too, and
# vcobjects / mdb import the jets' model builders (numpy, Pillow) in functions the generator never calls (measured: a
# soldier, a tank, every jet body and every pylon store built from Root.cpk import only cpk, crilayla, dsgo, gamedir,
# graft_pure, ledger, mdb, mdb_jet, modfiles, rootcpk, sgo, support_loadout, vcobjects).
GENERATOR_EXCLUDES = ('numpy', 'PIL', 'scipy', 'tkinter', 'matplotlib', 'pandas', 'installer', 'testhub', 'procmesh', 'jet_models',
                      'aircraft_collision', 'gamelease', 'urllib3', 'requests')
RELEASE_MODELS = ('twin_tank', 'drill_tank', 'sazabi', 'dreadnought', 'c130', 'helicarrier', 'real_jets', 'arsenal_bird', 'cockpits', 'wt_m163', 'wt_bmpt', 'wt_tunguska', 'wt_pzh2000', 'wt_sturmtiger', 'emp_phalanx', 'emp_flak88', 'wt_apocalypse', 'emp_gdf005', 'emp_laser', 'emp_railgun', 'wt_tos1', 'emp_patriot', 'wt_hstvl', 'wt_m247', 'wt_mbt70')   # pylib/artillery_model.py MODEL, drill_model / sazabi_model / dreadnought_model / c130_model / helicarrier_model / salvo_model.MODEL_SUBDIR, cockpits.ASSET_DIR, wt_tracked.FOLDERS,
# (wt_hstvl / wt_m247 / wt_mbt70: the Vehicler's V1..V3, tools/prep_wt_tracked.py HSTVL / M247 / MBT70, built by tools/make_zw_vehicles.py)
# and every ported X-Morph unit's folder (pylib/xm_units.py; the model pack's, never the repository's: the share package's
# run_export.py EXTERNAL_MODELS lists the same folders, CLAUDE.md)
RELEASE_MODELS += tuple(xm_units.folder(u.key) for u in xm_units.ported())
RELEASE_MODELS += ('doll_nailong', 'doll_tomori')   # pylib/doll_model.py: the doll drone's GMod dolls and their voices (tools/prep_gmod_doll.py)
RELEASE_MODELS += ('mushroom_district', 'mushroom_giant')   # tools/make_mushroom_district.py: the map, and its enemy's GLB (the model pack's, pylib/mushroom_model.py SOURCE_DIR)
RELEASE_MODELS += ('tide_reef',)   # tools/make_tide_reef.py: the reef's scene and mission picture
RELEASE_MODELS += ('xm_maps',)   # tools/make_xm_maps.py MODEL_DIR: X-Morph's maps, built by the developer
RELEASE_MODELS += ('worldmap_tex',)   # pylib/worldmap.py TEXTURE_DIR: the world map's NASA Blue Marble JPEG tile pyramid (tools/worldmap_basemap.py tiles)
RELEASE_MODELS += ('worldmap_hires', 'worldmap_buildings')   # tools/worldhires_pack.py, worldbuildings_pack.py MODEL_DIR: the real places' terrain, ground cover, woods and buildings

README = """EDF6VehicleCrew {version}（空中支援 / 载具乘员插件）

前提：游戏目录里已经装好 EDFModLoader（winmm.dll + ModLoader.ini + Mods 文件夹）。

包里有什么（安装器一次安装全军出击组件）：
  - 插件 EDF6VehicleCrew.dll + EDF6VehicleCrew.ini：NPC 开载具 / 直升机、空中支援、战机、各种新载具；
  - 插件 EDF6AutoTurret.dll + EDF6AutoTurret.ini：防空车 / 玻尔斯 / 自行榴弹炮 / 喀秋莎的自瞄和近炸引信，
    泰坦和炮手座坦克的副炮自瞄，炮塔镜头下的锁定；
  - AutoTurret 的车辆数据：防空车（KG6 克卜勒系）改高射炮、玻尔斯对地、关卡里的 NPC 防空车、NPC 泰坦的副炮，
    以及这几辆车的武器说明行；
  - 呼叫武器、战机 / 直升机 / 无人机、潜水母舰、喀秋莎、自行榴弹炮、钻头战车、边三轮、M163 火神炮车、BMPT、降落伞、EMC 光束、
    大地图和测试场「大混战」关卡（都在你机器上现场生成，见下）。

安装 / 更新：
  1. 先退出游戏。
  2. 双击「EDF6VehicleCrew安装器.exe」，输入 1 回车。
     自动找 Steam 里的游戏目录；找不到会让你粘贴游戏目录（有 EDF6.exe 的那个文件夹）。
     也可以把 exe 放进游戏目录里再运行。
  3. 看到「安装完成」后启动游戏。
     想临时玩原版（不加载任何 MOD）：双击游戏目录里安装器放的「原版启动.cmd」，
     游戏退出后自动恢复，下次照常带 MOD 启动。原版和 MOD 存档分开，两套都跟着 Steam 云同步
     ，互不影响。
  存档备份：每次启动游戏前自动把存档备份到 %LOCALAPPDATA%\\EarthDefenceForce6\\SAVE_DATA.backups，
     越旧留得越少（最近一天每次都留，之后每天 / 每周 / 每月 / 每年各留一份）。

  不需要装 Python。战机、直升机、潜水母舰、呼叫武器和大地图是安装器用你自己游戏里的
  Root.cpk 和 Chunk02.cpk 现场生成的（不修改原始资源包）；全部生成成功后才开始写文件。
  更新时按资源组校验已有文件：生成器、原始资源包和外部模型没有变化，文件也完整时直接复用，
  不再全量重建。缺失或被修改的资源会重新生成；共享武器表仍会检查，以兼容其它 MOD。
  首次使用支持增量更新的安装器仍需生成一次，之后更新可复用。每一步会显示生成或复用及耗时。
  自行榴弹炮的外形来自压缩包里的 models 文件夹（双管坦克模型），请和 exe 放在一起解压；
  没有这个文件夹时自行榴弹炮用 Kepler 原版外形。
  EDF4.1 任务地图、音效、语音和字幕优先从已安装的 EDF4.1 或 exe 旁的 edf41 素材包转换。
  启用战役且本机缺少来源时，安装器自动下载并校验约 3.5 GB 素材，更新时复用。首次下载请在系统盘预留 8 GB。
  中断后重新安装即可续传。离线安装可预先准备好 edf41 文件夹。
  安装器还会写入：
    - 全地图导航网格：按地图最终碰撞数据生成普通与大型单位的寻路数据，首次安装可能耗时较长。
    - 大地图：测试场那张平原拼成 3 x 3 块（无缝），只影响测试场那一关；
    - 测试场关卡：没有敌人，只有靶子（地面和空中各一半，打掉了会重新出现）；地上停着本插件新加 / 改造的
      每种可驾驶载具（战斗机、攻击机、各种可开的飞机和空中航母、喀秋莎、自行榴弹炮、钻头战车、边三轮、
      直升机、坦克、高射炮车、深渊爬行者、EMC、尼克斯、普罗透斯），外加一架 NPC 驾驶的战斗机。

联机一起玩：
  所有玩家还需安装配套新版 EDF Coop；缺少兼容接口时会提示并停止创建/加入联机房间，单机可用。
  全军出击房间对原版公开搜索隐藏，邀请和直连同样检查兼容性，避免原版客户端载入 MOD 对象崩溃。
  载具观察：按住鼠标中键／手柄 L3，再移动鼠标／右摇杆，只转视角，武器保持原操纵方向；松开回正。
  新增空袭兵呼叫「民用轿车」（无武器、单驾驶席），V 切第一人称；手柄 LT 加速、左摇杆转向、LB 倒车。
  本包补齐原版蓝色尼克斯等换色型号的座舱安装，以及加农炮型巴尔加的座舱。
  离线基地 HQ / 联机待机房间选择「载具与 NPC 配装」，也可按 F2 / 手柄 L3+R3。
  M 地图指向敌人后，在右侧「敌方单位操控」卡选择接管；接管后关闭 M 移动和战斗，
  再打开 M 可翻页选择全部实际技能，按住发动，或选择返回原玩家。手柄 L3 聚焦此卡。
  原玩家暂停并保护；普通模式保留敌方阵营，对战模式跟随操作者阵营。建筑式特殊母体可排除。
  多人敌方操控还需所有玩家安装本轮配套 EDF6Coop 2.6.0-feedback1019 更新；
  旧版会提示更新并拒绝接管，普通支援不受此限制。
  座舱仪表随游戏语言／HudLanguage 切换；耐久改为载具轮廓缩略图、百分比与状态色。

  房间里每个人都要装同一个版本（同一个安装包），地图、关卡和载具才一致。
  测试场关卡不限制兵种和武器，各自选自己的。
  武器表只动本插件自己的行（已有的行原地更新，新的追加在末尾），别的 MOD 的行原样保留，
  武器表和武器说明要么全部写入、要么保持原样。
  已有的 Mods/Plugins/EDF6VehicleCrew.ini 和 EDF6AutoTurret.ini 不会被覆盖：你的设置保留，只补进新版本新增的设置。
  AutoTurret 的车辆数据只替换它自己写过的文件；要替换别的 MOD 的文件时会先问你，同意后先备份，卸载时恢复。

卸载：
  运行安装器输入 2。
  选 1 = 连呼叫武器、生成的模型和 AutoTurret 的车辆数据一起删：武器表里呼叫武器的行变成「已卸载」的占位行
         （效果同原版 KM6 轰炸机呼叫），行号不变，存档里装备着也不会崩溃，以后重新安装会用回这些行；
         AutoTurret 改过的文件按备份恢复。
  选 2 = 只删两个插件：武器和车辆数据留着，会按原版轰炸机呼叫、防空车的炮照原版开火（没有自瞄），不影响游玩。

检查：
  运行安装器输入 5：逐项检查两个插件是不是本安装包的版本、ini 缺不缺新设置、AutoTurret 车辆数据、
  呼叫武器和生成的文件是否完整（只读，游戏开着也能查）。

测试（和开发者一起测）：
  测试站 https://edf6.fushi.moe （账号密码问开发者要）：下载测试版、看要测什么、提交反馈和录屏、看开发者回复。
  安装器输入 3 = 下载最新测试版；输入 4 = 回传日志（插件日志、设置、版本、最近的崩溃转储，游戏开着也能传）。

杀毒软件可能误报 PyInstaller 打包的 exe，这是打包方式本身的常见误报。

许可：GPL-3.0-or-later（全文见 LICENSE.txt），源代码 https://github.com/hajisensai/edf6-all-forces
  真实地点的地形、道路、树林和建筑来自公开地图数据，经加工：Copernicus DEM（© DLR / Airbus Defence and Space，由欧盟与 ESA 的
  COPERNICUS 提供）、NOAA ETOPO 2022、Copernicus Sentinel-2、© ESA WorldCover project、© OpenStreetMap contributors（ODbL 1.0）、
  国土交通省 PLATEAU。完整的出处与许可见 THIRD-PARTY-NOTICES.txt 和 models 里两个 worldmap_ 文件夹的 SOURCE.txt。
  第三方组件的许可见 THIRD-PARTY-NOTICES.txt。非官方 mod，与 D3 PUBLISHER / SANDLOT 无关。
"""

# The same for English players (README.txt in the zip beside 说明.txt; the installer itself follows Windows' display
# language, installer.py --lang zh|en overrides it: pylib/i18n.py).
README_EN = """EDF6VehicleCrew {version} (air support / vehicle crew plugins, "All Forces")

Needs: EDFModLoader installed in the game folder (winmm.dll + ModLoader.ini + the Mods folder).

What the package holds (the installer installs every All Forces part at once):
  - plugin EDF6VehicleCrew.dll + EDF6VehicleCrew.ini: NPCs driving vehicles / helicopters, air support, jets, many new
    vehicles;
  - plugin EDF6AutoTurret.dll + EDF6AutoTurret.ini: aim assist and proximity fuzes for the flak, the Bohr, the
    self-propelled howitzer and the Katyusha, the Titan's and the gunner-seat tanks' side guns, lock-on under the turret
    camera;
  - AutoTurret's vehicle data: the flak (KG6 Kepler family) as anti-aircraft guns, the Bohr against the ground, the NPC
    flak of the missions, the NPC Titan's side guns, and those vehicles' weapon text rows;
  - call weapons, jets / helicopters / drones, the submarine carrier, the Katyusha, the self-propelled howitzer, the drill
    tank, the sidecar, the M163 Vulcan, the BMPT, the parachute, the EMC beam, the big map and the test range missions
    (all generated on your machine, see below).

Install / update:
  1. Close the game first.
  2. Double-click "EDF6VehicleCrew安装器.exe" (the installer), enter 1 and press Enter.
     It speaks English on a non-Chinese Windows (Chinese on a Chinese one); "EDF6VehicleCrew安装器.exe --lang en"
     forces English.
     It finds the game folder in Steam; when it cannot, it asks you to paste it (the folder with EDF6.exe).
     You can also put the exe in the game folder and run it there.
  3. Start the game once it says "Install complete".
     To play vanilla for once (no mod loaded): double-click "原版启动.cmd" (vanilla launch) the installer puts in the
     game folder; everything is back when the game exits, and the next start loads the mods as usual. The vanilla and the
     mod saves are kept apart, both synced by Steam Cloud, neither touching the other.
  Save backups: before every start of the game the saves are backed up to
     %LOCALAPPDATA%\\EarthDefenceForce6\\SAVE_DATA.backups, fewer the older they are (every one of the last day, then one a
     day / week / month / year).

  No Python needed. The jets, helicopters, submarine carrier, call weapons and the big map are generated by the
  installer from your own game's Root.cpk and Chunk02.cpk (the game's archives are not changed); nothing is written
  until all of it was generated.
  An update checks the installed files group by group: when a group's generator, the game's archives and its outside
  models are unchanged and its files are whole, they are reused, not rebuilt. Missing or changed ones are generated
  again; the shared weapon table is always checked, for the other mods' sake. Each step says whether it generated or
  reused and how long it took.
  The self-propelled howitzer's shape comes from the models folder in the zip (the twin tank model): unpack it together
  with the exe.
  Mission maps, sounds, voices and subtitles come from an installed EDF4.1 or the edf41 folder beside the exe.
  With campaigns enabled and no local source, the installer downloads and verifies about 3.5 GB once. Allow 8 GB of
  space on the system drive. Run Install again to resume. For offline installs, supply the edf41 folder in advance.
  The installer also writes:
    - navigation meshes for regular and large units, built from each map's final collision geometry.
      The first install may take a while.
    - the big map: the test range's plain as a seamless 3 x 3, used by the test range only;
    - the test range missions: no enemies, only targets (half on the ground, half in the air; they come back when shot
      down); parked on the ground every drivable vehicle this plugin adds or changes, and one NPC-flown fighter.

Playing online together:
  Every player also needs the matching new EDF Coop; without its interface the plugin says so and stops creating /
  joining online rooms (offline play works).
  All Forces rooms are hidden from the stock public search; invites and direct joins check compatibility the same way,
  so a stock client never loads mod objects and crashes.
  Everyone in a room needs the same version (the same package), so that maps, missions and vehicles agree.
  The test range does not restrict classes or weapons: everyone picks their own.
  The weapon table: only this plugin's rows change (existing rows updated in place, new ones appended), other mods' rows
  stay as they are; the table and its texts are either all written or left as they were.
  An existing Mods/Plugins/EDF6VehicleCrew.ini or EDF6AutoTurret.ini is never overwritten: your settings stay, only the
  settings a new version adds are appended.
  AutoTurret's vehicle data replaces only files it wrote itself; to replace another mod's file it asks you first, backs
  it up when you agree and restores it on uninstall.

Uninstall:
  Run the installer and enter 2.
  1 = delete the call weapons, the generated models and AutoTurret's vehicle data too: the call weapons' rows in the
      weapon table become "uninstalled" placeholders (they work like the stock KM6 bomber call), the row numbers stay,
      a save with one equipped does not crash, and a later install uses those rows again; the files AutoTurret changed
      are restored from their backups.
  2 = delete only the two plugins: the weapons and vehicle data stay, calling like the stock bomber and the flak firing as
      stock (no aim assist); play is not affected.

Check:
  Run the installer and enter 5: whether both plugins are this package's version, whether the ini files lack new
  settings, AutoTurret's vehicle data, the call weapons and the generated files (reads only, works with the game open).

Testing (with the developer):
  The test site https://edf6.fushi.moe (ask the developer for an account): download test builds, see what to test, send
  feedback and recordings, read the developer's replies.
  Installer 3 = download the newest test build; 4 = send the logs (plugin logs, settings, version, the latest crash
  dumps; works with the game open).

Antivirus software may flag an exe packed by PyInstaller; that is a common false positive of the packing itself.

Licence: GPL-3.0-or-later (full text in LICENSE.txt); source code: https://github.com/hajisensai/edf6-all-forces
  The real places' terrain, roads, woods and buildings are made from public map data, processed: Copernicus DEM (© DLR / Airbus
  Defence and Space, provided under COPERNICUS by the European Union and ESA), NOAA ETOPO 2022, Copernicus Sentinel-2,
  © ESA WorldCover project, © OpenStreetMap contributors (ODbL 1.0), MLIT Japan's PLATEAU. Sources and licences in full:
  THIRD-PARTY-NOTICES.txt and SOURCE.txt in the two worldmap_ folders of models.
  Third-party components' licences: THIRD-PARTY-NOTICES.txt. An unofficial mod, not affiliated with D3 PUBLISHER / SANDLOT.
"""


def cmake_version() -> str:
    """CMakeLists.txt project(... VERSION x.y.z ...): the one version (src/version.h.in)."""
    with open(os.path.join(ROOT, 'CMakeLists.txt'), encoding='utf-8') as f:
        m = re.search(r'project\(\s*EDF6VehicleCrew\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)', f.read())
    if not m:
        raise SystemExit('CMakeLists.txt: no project(EDF6VehicleCrew VERSION x.y.z)')
    return m.group(1)


def notices() -> str:
    """THIRD-PARTY-NOTICES.txt of the release zip: the licences of the third-party code the installer carries
    (pylib/LICENSE.*: edf6-cpk; EDF6 SHKT Editor, ported to pylib/hkfile.py, hkshape.py, model_pieces.py and the
    rules of shkt_check.py / vehicle_check.py)."""
    folder = os.path.join(ROOT, 'pylib')
    parts = []
    for name in sorted(f for f in os.listdir(folder) if f.startswith('LICENSE.')):
        with open(os.path.join(folder, name), encoding='utf-8') as h:
            parts.append(f'{"=" * 78}\n{name[len("LICENSE."):]}\n{"=" * 78}\n\n{h.read().strip()}\n')
    recast = (Path(ROOT) / 'third_party/recastnavigation/License.txt').read_text(encoding='utf-8')
    parts.append(f'{"=" * 78}\nRecast Navigation\n{"=" * 78}\n\n{recast.strip()}\n')
    miniz = (Path(ROOT) / 'third_party/miniz/LICENSE').read_text(encoding='utf-8')
    parts.append(f'{"=" * 78}\nminiz\n{"=" * 78}\n\n{miniz.strip()}\n')
    maps = (Path(ROOT) / 'data/worldmap-sources.txt').read_text(encoding='utf-8')
    parts.append(f'{"=" * 78}\nMap data (models/worldmap_hires, models/worldmap_buildings)\n{"=" * 78}\n\n{maps.strip()}\n')
    for dist, text in bundled_licences():
        parts.append(f'{"=" * 78}\n{dist}\n{"=" * 78}\n\n{text.strip()}\n')
    return 'EDF6VehicleCrew - third-party notices\n\n' + '\n'.join(parts)


def bundled_dists() -> list[str]:
    """BUNDLED's distributions and every distribution they require on Windows (importlib.metadata), sorted: what
    PyInstaller puts in the exe besides the standard library."""
    import importlib.metadata as md
    from packaging.requirements import Requirement   # PyInstaller's own dependency
    seen: set[str] = set()
    todo = [dist for _mod, dist in BUNDLED]
    while todo:
        name = re.sub(r'[-_.]+', '-', todo.pop()).lower()
        if name in seen:
            continue
        seen.add(name)
        for text in md.requires(name) or ():
            req = Requirement(text)
            if req.marker is None or req.marker.evaluate({'extra': ''}):   # this Python, no extras
                todo.append(req.name)
    return sorted(seen)


THIRD_PARTY_LICENCES = os.path.join(ROOT, 'tools', 'third_party_licences')


def bundled_licences() -> list[tuple[str, str]]:
    """(distribution and version, its licence files' text) for bundled_dists(): the licence files its wheel ships in
    its dist-info. A bundled package without one stops the build: the zip carries every licence."""
    import importlib.metadata as md
    out = []
    for name in bundled_dists():
        d = md.distribution(name)
        files = [f for f in (d.files or ()) if '.dist-info' in str(f)
                 and any(k in f.name.upper() for k in ('LICEN', 'COPYING', 'NOTICE', 'AUTHORS'))]
        texts = [f.locate().read_text(encoding='utf-8', errors='replace').strip() for f in files]
        own = os.path.join(THIRD_PARTY_LICENCES, f'{name}.txt')   # a wheel that ships none: its declared licence, kept here
        if os.path.isfile(own):
            with open(own, encoding='utf-8') as h:
                texts.append(h.read().strip())
        if not texts:
            raise SystemExit(f'{name}: no licence file in its dist-info or {own} (THIRD-PARTY-NOTICES needs it)')
        text = '\n\n'.join(texts)
        out.append((f'{d.metadata["Name"]} {d.version}', text))
    return out


def plugin_data() -> list[str]:
    """The build/Mods/Plugins files the exe bundles: each plugin installer.PLUGINS installs, its dll and its ini."""
    return [name + ext for name, _ in installer.PLUGINS for ext in installer.PLUGIN_FILES]


# Third-party packages the installer imports at run time: PyInstaller bundles what this Python has, and a missing
# one is not an error to it. Without Pillow the frozen installer died generating the jets (procmesh.albedos,
# ModuleNotFoundError: PIL) on every release built by CI from 2026-10-05 on.
# shapely (GEOS): the fighters' cockpit tub cut to the gaps between its hardware (cockpit_tub.gap_liner).
# pywebview with pythonnet (clr, clr_loader): the installer window (tools/installer_ui.py, on Windows' WebView2 runtime).
BUNDLED = (('numpy', 'numpy'), ('PIL', 'pillow'), ('shapely', 'shapely'), ('webview', 'pywebview'), ('pythonnet', 'pythonnet'),
           ('clr_loader', 'clr_loader'))
# The installer window in the exe (tools/installer_ui.py: a hidden import below, like every module installer.py
# imports in a function): pywebview's engine modules (loaded by name at run time: webview/guilib.py), pythonnet's clr,
# the page (tools/installer_page, inlined
# into one string at run time: installer_ui.page_html) and pywebview's / pythonnet's data and DLLs (the WebView2
# assemblies and interop DLL, webview/js, Python.Runtime.dll, clr_loader's ffi DLLs). installer.py --check-package
# loads them in the frozen exe (installer_ui.check_package). tests/test_installer_ui.py keeps build_exe passing them.
WINDOW_IMPORTS = ('webview', 'webview.platforms.winforms', 'webview.platforms.edgechromium',
                  'clr', 'clr_loader', 'pythonnet')
WINDOW_COLLECT = (('--collect-data', 'webview'), ('--collect-binaries', 'webview'), ('--collect-data', 'pythonnet'),
                  ('--collect-binaries', 'pythonnet'), ('--collect-binaries', 'clr_loader'))
WINDOW_PAGE = os.path.join(ROOT, 'tools', 'installer_page')


def window_args() -> list[str]:
    """PyInstaller's arguments for the installer window (WINDOW_IMPORTS, WINDOW_COLLECT, WINDOW_PAGE)."""
    import installer_ui
    out: list[str] = []
    for mod in WINDOW_IMPORTS:
        out += ['--hidden-import', mod]
    for flag, pkg in WINDOW_COLLECT:
        out += [flag, pkg]
    for name in installer_ui.PAGE_FILES:
        out += ['--add-data', f'{os.path.join(WINDOW_PAGE, name)}{os.pathsep}{installer_ui.PAGE_DIR}']
    return out


def check_bundled() -> None:
    """Fails the build when a package of BUNDLED is not installed in this Python."""
    import importlib.util
    missing = [pip for mod, pip in BUNDLED if importlib.util.find_spec(mod) is None]
    if missing:
        raise SystemExit(f'build_release: {", ".join(missing)} not installed in {sys.executable}; the installer needs '
                         f'it at run time (python -m pip install {" ".join(missing)})')


# native/cmpl.cpp built by build.cmd: mdb.cmpl_compress's encoder, 70 times the pure Python one (which spent most of an
# install's model generation: 35 of a 40-second cockpit model, measured 2026-10-14), and the other native helpers of
# pylib/edf6native.py (CRILAYLA, the SK maps' LZSS and collision trees). Both exes load it from _MEIPASS.
CMPL_DLL = os.path.join(ROOT, 'build', 'pylib', 'edf6cmpl.dll')


def cmpl_binary() -> list[str]:
    """PyInstaller's --add-binary for CMPL_DLL; fails the build when build.cmd has not made it (the frozen exes would
    fall back to the pure Python encoder and every install would take minutes longer)."""
    if not os.path.isfile(CMPL_DLL):
        raise SystemExit(f'build_release: {CMPL_DLL} missing; run build.cmd first')
    return ['--add-binary', f'{CMPL_DLL}{os.pathsep}.']


def i18n_data() -> list[str]:
    """PyInstaller's --add-data for i18n/ (languages.json and every language's pack): pylib/i18n.py reads them from
    _MEIPASS/i18n in both exes (the languages a --lang / EDF6_LANG may name, the texts of the languages besides Chinese
    and English)."""
    return ['--add-data', f'{os.path.join(ROOT, "i18n")}{os.pathsep}i18n']


def project_paths() -> list[str]:
    """One unambiguous module namespace for both freezers and cached recipes."""
    import buildcache
    buildcache.source_modules(ROOT)
    return [os.path.normpath(os.path.join(ROOT, p)) for p in buildcache.MODULE_FOLDERS]


def generator_cmd(work: str | None = None) -> list[str]:
    """The PyInstaller command of the slim generator (tools/loadout_generator.py alone, onefile, console: the plugin starts
    it with CREATE_NO_WINDOW)."""
    work = work or WORK
    cmd = [sys.executable, '-m', 'PyInstaller', '--noconfirm', '--clean', '--onefile', '--console',
           '--name', GENERATOR_NAME, '--distpath', os.path.join(work, 'gen-dist'),
           '--workpath', os.path.join(work, 'gen-work'), '--specpath', work]
    for p in project_paths()[:2]:
        cmd += ['--paths', p]
    for mod in GENERATOR_EXCLUDES:
        cmd += ['--exclude-module', mod]
    cmd += cmpl_binary()
    cmd += i18n_data()
    cmd.append(os.path.join(ROOT, 'tools', 'loadout_generator.py'))
    return cmd


def build_generator(work: str | None = None) -> str:
    """The slim generator exe (installer.GENERATOR); its path."""
    os.makedirs(work or WORK, exist_ok=True)
    env = {**os.environ, 'PYINSTALLER_CONFIG_DIR': os.path.join(work, 'config')} if work else os.environ
    subprocess.run(generator_cmd(work), check=True, env=env)
    return os.path.join(work or WORK, 'gen-dist', installer.GENERATOR)


def pack_assets() -> None:
    """Deterministic per-member compression. Keep registries loose for discovery."""
    root = Path(ROOT)
    groups = ('edf41port/objects', 'edf41port/outfits', 'edf5port/dlc')
    files = [(file.relative_to(root).as_posix(), file) for folder in groups
             for file in (root / folder).rglob('*') if file.is_file()]
    files.extend(('sounds/' + name, Path(PLUGINS) / installer.WT_DIR / name) for name in wt_sound.out_names())
    with zipfile.ZipFile(Path(WORK) / 'installer-assets.zip', 'w') as z:
        vehicles = os.environ.get('EDF6VC_VEHICLES')
        if vehicles:
            import vehicle_pack
            # Check the same-build DLL and the asset inventory before embedding.
            vehicle_pack.read(Path(vehicles), release=True)
            z.write(vehicles, 'vehicles/landship.zip', compress_type=zipfile.ZIP_STORED)
        elif os.environ.get('EDF6VC_MODELS'):
            raise ValueError('Release models require EDF6VC_VEHICLES')
        for name, path in sorted(files):
            if name != 'edf5port/dlc/registry.json':
                z.writestr(zipfile.ZipInfo(name), path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED)


def build_exe(name: str, generator: str | None = None) -> str:
    """name: the zip's name without .zip, bundled as plugin/build_info.json (the installer shows it, and its
    menu 3 compares it with the test site's newest build)."""
    paths = project_paths()
    check_bundled()
    seps = os.pathsep
    os.makedirs(WORK, exist_ok=True)
    info = os.path.join(WORK, 'build_info.json')
    with open(info, 'w', encoding='utf-8') as f:
        json.dump({'name': name}, f)
    # Bundle only the public multipart index, never the CI overlay or the game files.
    import installer_edf41
    asset_index = Path(WORK) / installer_edf41.INDEX
    asset_index.write_bytes((Path(ROOT) / 'data/edf41-asset-pack.json').read_bytes())
    installer_edf41.source(WORK)
    import buildcache
    recipes = os.path.join(WORK, buildcache.RECIPES)
    with open(recipes, 'w', encoding='utf-8') as f:
        json.dump(buildcache.source_recipes(ROOT), f, sort_keys=True)
    cmd = [sys.executable, '-m', 'PyInstaller', '--noconfirm', '--clean', '--onefile', '--console',
           '--name', EXE_NAME, '--distpath', os.path.join(WORK, 'dist'), '--workpath', os.path.join(WORK, 'work'),
           '--specpath', WORK]
    for p in paths:
        cmd += ['--paths', p]
    for mod in ('call_weapons', 'prebuilt', 'zw_weapons', 'make_zw_classes', 'make_zw_vehicles', 'make_air_raider_npc', 'fortress_aa', 'zw_vehicles', 'edf41_objects', 'edf41_outfits', 'edf41_maps', 'make_xm_maps', 'make_mushroom_district', 'make_tide_reef', 'map_import', 'make_destruct_data', 'rebuild_navigation', 'nav_geometry', 'import_navmesh', 'nvmd', 'worldmap_pack', 'worldhires_pack', 'worldbuildings_pack', 'placenav', 'placeground', 'hires_format', 'bigworld_mission', 'building_plan', 'building_gen', 'building_far', 'building_hk', 'building_roof', 'building_footprints', 'detmath', 'worldsurface', 'worldsurface_trees', 'streamworld_props', 'streamworld_props_buildings', 'map_pack_index', 'worldmap', 'edf41_menu_bg', 'ui_skin', 'edf41_sounds', 'edf5_dlc', 'awe', 'map_legacy', 'rmpa_legacy', 'legacy_sgo', 'make_jets', 'make_sub', 'make_katyusha', 'katyusha_model', 'make_artillery', 'artillery_model', 'ragdoll_fit', 'make_chute', 'chute_model', 'obj_model', 'texfile', 'make_drill', 'drill_model', 'make_stock_stores', 'make_stock_holds', 'ranger_hold', 'graft_pure', 'primer_fighter_model', 'calls', 'make_sidecar', 'sidecar_model', 'make_sedan', 'make_aura_vehicles',
                'make_bigmap', 'bigmap', 'seams', 'terrain_check', 'fmb', 'fmb_build', 'hkcms', 'hkcms_build', 'hktag', 'hkfile', 'hkshape', 'hk2014', 'shkt_check', 'vehicle_check', 'model_pieces', 'sk_map', 'sk_terrain', 'gen', 'catalog', 'rmpa', 'jet_models', 'jet_gear', 'weapons',
                'testhub', 'installer_ui', 'installer_edf41', 'allforces_launch', 'compact_cpk', 'make_emc', 'make_ultimate', 'make_voxel_fracture', 'voxel_fracture', 'make_voxel_stock', 'voxel_stock', 'voxel_bake', 'voxel_recipe', 'voxel_unfit', 'make_barrage', 'magic_circle', 'make_vulcan', 'make_bmpt', 'make_quadvulcan', 'make_emp', 'make_tunguska', 'make_pzh2000', 'make_sturmtiger', 'make_ciws_phalanx', 'make_flak88', 'make_apocalypse', 'make_gdf005', 'make_laser', 'make_railgun', 'make_tos1', 'make_patriot', 'make_xmorph', 'xm_units', 'xm_heli', 'xm_jet', 'xm_air_model', 'car_model', 'xm_walker', 'xm_infantry', 'xm_rig', 'emplacement_model', 'quadvulcan_model', 'make_tracked_combat', 'tracked_combat_model', 'tracked_collision', 'frozen_collision_probe', 'vulcan_model', 'bmpt_model',
                'edf41_materials', 'edf41materials', 'goldcoat', 'centipede_model', 'dragonfly_model', 'insect_skin', 'moth_model', 'hawkmoth_model', 'emperor_model', 'butterfly_model', 'buildcache', 'derivedcache', 'mapcache', 'rootcpk', 'ledger', 'maptexpool', 'make_map_underlay', 'map_underlay', 'map_clone', 'block_visibility',
                'cas_pose', 'aircraft_collision', 'support_config', 'support_loadout', 'room_layout', 'menu_preview',
                'make_sazabi', 'sazabi_model', 'sazabi_arms', 'make_dreadnought', 'dreadnought_model', 'make_c130', 'c130_model', 'make_helicarrier', 'helicarrier_model', 'make_real_jets', 'real_jet_model', 'outside_views', 'make_dolls', 'doll_model','procmesh', 'make_edf5_campaign', 'ported_weapons', 'edf5port', 'mab_legacy', 'acb', 'legacy_assets', 'rabpool', 'mdb_legacy', 'cas_legacy', 'make_proteus', 'proteus_describe', 'make_optics', 'vehicle_optics', 'cockpit_instruments', 'cockpit_label_glyphs', 'cockpit_retrofit', 'cockpit_shell', 'cockpit_shapes', 'cockpit_tub', 'texfile_accel', 'bc7', 'model_workers', 'model_lod', 'mesh_simplify', 'mdb', 'edf6native', 'crilayla', 'wt_sound',
                'install_assets', 'install_files', 'install_tiles', 'install_landship',
                'install_streamworld', 'streamworld_atlas', 'streamworld_extend', 'streamworld_profiles',
                'streamworld_manifest', 'streamworld_fringe_props',
                'gamelease', 'build'):   # every module installer.py imports in a function (selftest release_imports); build is
        # autoturret/tools/build.py (--paths above comes before site-packages, where pip's own `build` may be)
        cmd += ['--hidden-import', mod]
    # Pillow builds procedural textures; numpy builds map seams; scipy is only the model prep tools' (tools/prep_*.py)
    for mod in ('matplotlib', 'pandas', 'tkinter', 'scipy'):
        cmd += ['--exclude-module', mod]
    for name in plugin_data():
        cmd += ['--add-data', f'{os.path.join(PLUGINS, name)}{seps}plugin']
    cmd += ['--resource', f'{os.path.join(WORK, "installer-assets.zip")},10,601,0']
    cmd += ['--add-data', f'{info}{seps}plugin']
    cmd += ['--add-data', f'{asset_index}{seps}plugin']
    cmd += cmpl_binary()
    tiles = Path(CMPL_DLL).with_name('edf_tiles.dll')
    cmd += ['--add-binary', f'{tiles}{seps}.']
    cmd += i18n_data()
    cmd += ['--add-data', f'{recipes}{seps}plugin']
    if generator:   # beside the plugin files: installer.generator_source finds it there
        cmd += ['--add-data', f'{generator}{seps}plugin']
    # the EDF5 campaign's titles and briefings (make_edf5_campaign.TEXT reads them from the bundle when frozen)
    cmd += ['--add-data', f'{os.path.join(ROOT, "edf5campaign", "missions.json")}{seps}edf5campaign']
    cmd += ['--add-data', f'{os.path.join(ROOT, "data", "terrain_hardness.json")}{seps}data']   # make_destruct_data
    # and EDF5's own thumbnails of those missions (make_edf5_campaign.THUMBS, next to the text)
    cmd += ['--add-data', f'{os.path.join(ROOT, "edf5campaign", "thumbnails.rab")}{seps}edf5campaign']
    # and every save layout the mission packs had (make_edf5_campaign.LAYOUTS: the saves' row maps)
    cmd += ['--add-data', f'{os.path.join(ROOT, "edf5campaign", "pack_layouts.json")}{seps}edf5campaign']
    # and the real places' battles (bigworld_mission.PLANS, THUMBS)
    for name in ('places.json', 'places.rab'):
        cmd += ['--add-data', f'{os.path.join(ROOT, "edf5campaign", name)}{seps}edf5campaign']
    # the earlier games' weapon registries (ported_weapons.DATA is the bundle when frozen)
    # the converted models the EDF5 weapons need (ported_weapons.bundled), so the frozen installer needs no EDF5
    cmd += ['--add-data', f'{os.path.join(ROOT, "edf5port", "assets")}{seps}edf5port/assets']
    # EDF5 Mission Pack 1's maps and fortress pre-generated (tools/edf5_dlc.py), so the installer needs no EDF5
    cmd += ['--add-data', f'{os.path.join(ROOT, "edf5port", "dlc", "registry.json")}{seps}edf5port/dlc']
    # EDF4.1's objects converted ahead of time (tools/edf41_objects.py), so the installer needs no EDF4.1
    cmd += ['--add-data', f'{os.path.join(ROOT, "edf41port", "objects.json")}{seps}edf41port']
    # EDF4.1's player soldiers as extra outfits, converted ahead of time (tools/edf41_outfits.py)
    cmd += ['--add-data', f'{os.path.join(ROOT, "edf41port", "outfits.json")}{seps}edf41port']
    # EDF4.1's story pack (tools/make_edf5_campaign.py PACK41): its scripts, titles and pictures
    cmd += ['--add-data', f'{os.path.join(ROOT, "edf41port", "missions")}{seps}edf41port/missions']
    for name in ('missions.json', 'missions_thumbnails.rab'):
        cmd += ['--add-data', f'{os.path.join(ROOT, "edf41port", name)}{seps}edf41port']
    # ...and its two DLC mission packs' (PACKS41: edf41port/mp01, edf41port/mp02), the same three parts each
    for pack in ('mp01', 'mp02'):
        cmd += ['--add-data', f'{os.path.join(ROOT, "edf41port", pack, "missions")}{seps}edf41port/{pack}/missions']
        for name in ('missions.json', 'missions_thumbnails.rab'):
            cmd += ['--add-data', f'{os.path.join(ROOT, "edf41port", pack, name)}{seps}edf41port/{pack}']
    for registry in ('edf5port/weapons.json', 'edf41port/weapons.json', 'edf5port/models.json',
                     'edf41port/calls.json'):   # REGISTRIES
        folder = registry.split('/')[0]
        cmd += ['--add-data', f'{os.path.join(ROOT, *registry.split("/"))}{seps}{folder}']
    cmd += window_args()
    cmd.append(os.path.join(ROOT, 'tools', 'installer.py'))
    subprocess.run(cmd, check=True)
    exe = os.path.join(WORK, 'dist', EXE_NAME + '.exe')
    # A successful PyInstaller build does not prove that lazy runtime imports are
    # present. Run the actual executable without a checkout or game in its cwd.
    env = dict(os.environ)
    env.pop('PYTHONPATH', None)
    with tempfile.TemporaryDirectory(prefix='edf6vc-package-smoke-') as folder:
        subprocess.run([exe, '--check-package'], cwd=folder, env=env, check=True, timeout=120)
        subprocess.run([exe, '--check-workers'], cwd=folder, env=env, check=True, timeout=120)
    return exe


def release_models(arsenal_folder: Path | None = None) -> list[tuple[str, str]]:
    """(file on disk, path in the zip) of every RELEASE_MODELS folder found (each one missing is reported)."""
    import obj_model
    out = []
    for name in RELEASE_MODELS:
        if name == 'arsenal_bird' and arsenal_folder is not None:
            import salvo_model
            out.extend((file, f'models/{name}/{Path(file).name}')
                       for file in salvo_model.model_files(str(arsenal_folder)))
            continue
        folder = obj_model.model_dir(name)
        if folder is None:
            print(f'note: model {name} not found ({", ".join(obj_model.model_roots())}): the release goes without it')
            continue
        # Every file under it, its subfolders too: the cockpits' cut interiors are models/cockpits/parts/<vehicle>/ and
        # textures/ (a first install without them fails); the other models are flat.
        for dirpath, dirnames, files in os.walk(folder):
            dirnames.sort()
            for f in sorted(files):
                rel = os.path.relpath(os.path.join(dirpath, f), folder).replace(os.sep, '/')
                out.append((os.path.join(dirpath, f), f'models/{name}/{rel}'))
    return out


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--suffix', default='')
    ap.add_argument('--expect', default='')
    ap.add_argument('--arsenal-blend', type=Path, default=os.environ.get('EDF6VC_ARSENAL_BLEND'),
                    help='compile this Blender project into the release model pack')
    ap.add_argument('--generator-to', default='', help='only freeze the slim generator and copy it to this file '
                    '(tools/installer.py fresh_source_generator, run from source)')
    a = ap.parse_args(argv)
    if a.generator_to:
        parent = os.path.dirname(os.path.abspath(a.generator_to))
        os.makedirs(parent, exist_ok=True)
        # Source installs and release packaging may run at the same time. Build and clean
        # private PyInstaller files, then replace the destination only once the EXE is complete.
        with tempfile.TemporaryDirectory(prefix='.edf6-generator-', dir=parent) as scratch:
            os.replace(build_generator(scratch), a.generator_to)
        return 0
    version = cmake_version()
    if a.expect and a.expect.lstrip('v') != version:
        raise SystemExit(f'CMakeLists.txt says {version}, expected {a.expect}: bump project(VERSION) first')
    for name in plugin_data():
        if not os.path.isfile(os.path.join(PLUGINS, name)):
            raise SystemExit(f'missing {name} in build/Mods/Plugins: run build.cmd first')
    for name in wt_sound.out_names():
        if not os.path.isfile(os.path.join(PLUGINS, installer.WT_DIR, name)):
            raise SystemExit(f'missing {installer.WT_DIR}/{name} in build/Mods/Plugins: run build.cmd first')
    generator = build_generator()
    pack_assets()
    print(f'generator {installer.GENERATOR}: {os.path.getsize(generator)} bytes')
    exe = build_exe(f'EDF6VehicleCrew-{version}{a.suffix}', generator)
    os.makedirs(OUT, exist_ok=True)
    zpath = os.path.join(OUT, f'EDF6VehicleCrew-{version}{a.suffix}.zip')
    with tempfile.TemporaryDirectory(prefix='edf6-release-models-') as temp:
        arsenal_folder = None
        if a.arsenal_blend is not None:
            import arsenal_blend
            arsenal_folder = Path(temp)
            arsenal_blend.prepare(a.arsenal_blend, arsenal_folder)
        # Stored, not deflated: each file's bytes lie contiguously in the ZIP, so the launchers download only the changed
        # chunks of an update as byte ranges (pylib/release_index.py; the EXE and models are compressed already).
        with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_STORED) as z:
            z.write(exe, EXE_NAME + '.exe')
            z.writestr('说明.txt', README.format(version=version).replace('\n', '\r\n').encode('utf-8-sig'))
            z.writestr('README.txt', README_EN.format(version=version).replace('\n', '\r\n').encode('utf-8-sig'))
            z.writestr('THIRD-PARTY-NOTICES.txt', notices().replace('\n', '\r\n').encode('utf-8'))
            with open(os.path.join(ROOT, 'LICENSE'), encoding='utf-8') as h:   # GPL: the binaries ship with its text
                z.writestr('LICENSE.txt', h.read().replace('\n', '\r\n').encode('utf-8'))
            import model_bundle
            model_bundle.write(z, release_models(arsenal_folder))
    release_index.append(Path(zpath))
    shutil.copy2(exe, os.path.join(OUT, EXE_NAME + '.exe'))
    print(f'wrote {os.path.getsize(zpath)} bytes')
    print(zpath)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
