# 安装、更新与卸载

## 安装 / 卸载

**玩家：解压即用，不需要 Python。** 前提是游戏目录已装好 EDFModLoader。

0. **语言**：安装器（菜单、提问、进度、错误提示，以及菜单 7 / 8 的支援配置）跟随 Windows 显示语言，中文系统显示中文，其它语言显示英文；
   命令行加 `--lang zh` / `--lang en` 可指定（例如 `EDF6VehicleCrew安装器.exe --lang en`）。发布包里附中文 `说明.txt` 和英文 `README.txt`。
   日志里给开发者检索的固定关键字（`REFUSED`、`EDF6VC_*` 等）和写进游戏数据的文字（任务简报、ini 标记行）不随语言变化，
   联机房间里各台机器生成的文件因此仍然一致（`docs/feedback/feedback-2026-11-10-installer-en.md`）。
1. 退出游戏，解压发布包 `EDF6VehicleCrew-<版本>.zip`，双击 `EDF6VehicleCrew安装器.exe`，输入 1。
   它自动在 Steam 库里找游戏目录（也可以把 exe 放进游戏目录再运行；都找不到会让你粘贴路径），然后：
   先用你本机的 `Root.cpk`（只读，不修改）在内存里生成战机 / 直升机 / 无人机 / 潜水母舰和呼叫武器，并检查武器表；
   全部成功才开始写：生成的模型（每个文件原子替换）→ 武器表和武器说明（整体写入，见上）→ `EDF6AutoTurret` 的武器 / 载具数据
   （`autoturret/tools/build.py`：防空车、玻尔斯、关卡防空车、NPC 泰坦副炮和它们的说明行，记在 `Mods/.edf6at_data.json`，替换别的 MOD 的文件前先问、同意后备份）
   → 最后才换两个插件的 DLL（`EDF6VehicleCrew.dll`、`EDF6AutoTurret.dll`）。
   已有的 `EDF6VehicleCrew.ini` / `EDF6AutoTurret.ini` 不覆盖：你的设置和注释原样保留，只在原有 `[VehicleCrew]` / `[AutoTurret]` 节末尾补进新版本新增的设置（带默认值和说明）。节名不区分大小写，与游戏内插件一致；例如 `[vehiclecrew]` 也会保留并补齐，`StockVehicleStores` 同样按此读取。
   这些资源不能预先打包：它们由游戏本体文件派生，武器表又是各 MOD 共用的，只能在你机器上现场生成。
   生成的文件由 `Mods/.edf6vc_files.json` 登记归属（安装器、测试场等谁在用），卸载只删没人再用的文件。
2. 卸载：运行安装器输入 2。选 1 连呼叫武器、生成的模型和 `EDF6AutoTurret` 的数据一起删（武器行变成「已卸载」占位行，存档装备着也不会崩溃；
   `EDF6AutoTurret` 替换过的文件和说明行按清单恢复）；选 2 只删两个插件，武器照原版 KM6 轰炸机呼叫、防空车的炮照原版开火，不影响游玩。
   两种都会删掉两个插件的 DLL、ini 和日志（含轮换出的 `.log.1`）。
3. 游戏运行中安装、卸载会拒绝执行（游戏占着插件 DLL），不会替你关游戏。输入 5 检查安装状态：两个插件是不是本安装包的版本、ini 缺不缺新设置、
   `EDF6AutoTurret` 数据、呼叫武器和生成的文件是否完整；它只读，游戏开着也能查。
3a. **原版启动**：安装时在游戏目录（`EDF6.exe` 旁边）放一个 `原版启动.cmd`，双击就以原版启动一次：它把 `ModLoader.ini` 的 `LoadPlugins` / `LoadASI` / `Redirect` 临时改成 `False`（不加载任何插件，也不读 `Mods` 文件夹），经 Steam 启动游戏，等游戏退出再把 `ModLoader.ini` 原样写回（`tools/vanilla_launch.py`，由 `Mods/Plugins` 里的生成器 exe 执行，窗口在游戏运行期间保持打开）。**存档不共用、两套都云同步**（MOD 存档里装备着 MOD 新增的武器时原版会在主菜单闪退）：Steam 云同步 `%LOCALAPPDATA%\EarthDefenceForce6\SAVE_DATA\<SteamID>\saveslotNN\` 里的所有文件（任意文件名，插件的 `MAIN.GST.edf6vc` 也在同步；游戏自己的 `BACKUP` 不同步），所以两套存档都放在各存档槽里：槽里的正常文件是当前在玩的那套，另一套以 `<文件名>.edf6mod` / `<文件名>.edf6vanilla` 放在旁边，`EDF6AF.mode` 记当前是哪套。切换只复制、不改名：先把在玩的那套存进它的后缀副本，再把另一套复制回来，每一步都记在 `EDF6AF.mode` 里，中途断电下次接着做，不会把两套混在一起。**每次启动前自动备份存档**（MOD 启动时插件一加载就在后台用生成器 exe 跑 `backup-saves`，原版启动时由 `原版启动.cmd` 做；`tools/save_backup.py`）：整个 `SAVE_DATA` 复制到本机 `%LOCALAPPDATA%\EarthDefenceForce6\SAVE_DATA.backups\<时间>`（不上云）；和最新一份完全相同就不再复制。越旧留得越少：最近 24 小时每次都留（最多 30 份），之后一周内每天留最新一份，一个月内每周一份，一年内每月一份，更早的每年一份。第一次原版启动会问原版用全新存档（默认）还是复制一份 MOD 存档。游戏还开着时绝不切换存档。MOD 启动时存档还在原版那套（游戏运行中关掉了原版启动的窗口：ini 当场写回，存档等游戏退出；或另一台机器从云端同步来「原版那套在玩」的存档槽），插件一加载就先同步运行生成器 exe 的 `restore-saves` 换回 MOD 存档，在游戏读存档之前完成；换不回（原版启动还开着、存档文件被占用、生成器 exe 缺失等）就在日志写 `REFUSED`、弹窗说明原因并直接结束这次游戏（在游戏读存档之前；只拒绝加载本插件不够，其它插件和 `Mods` 重定向照样生效），不会出现「MOD 游戏 + 原版存档」：关掉原版启动的窗口或运行安装器选 1 换回后再启动。原版启动在启动游戏前（第一次的提问之后、切换存档时、经 Steam 启动前）都会再查一次游戏是否已被正常启动，是就不切换 / 不启动、写回 ini，只认自己启动之后才出现的 `EDF6.exe`。切换中途断电 / 进程被杀时，`EDF6AF.mode` 记着哪一套的副本已完整，恢复时总是用目标那套的副本整套重新载入，所以中断在任何一步都不会把两套混进副本；切换前先整份备份存档。同一时间只允许一个原版启动（按存档目录的命名互斥量，持有者死掉自动释放）：第二次双击直接提示已在运行，原版启动运行时安装器和插件的换回也拒绝执行，不会交错改 ini 和存档。窗口被强行关掉或断电没能写回时，下次原版启动或运行安装器安装 / 卸载会先写回 ini、换回存档；写回前 ini 被别的东西改过就保留现在的内容。卸载时删掉 `原版启动.cmd`（两套存档都留着）。**待实机确认**：游戏在存档槽里多出 `.edf6mod` / `.edf6vanilla` / `EDF6AF.mode` 文件时照常读写；Steam 是否真的同步这些新文件名（依据是 `MAIN.GST.edf6vc` 已在同步列表里）。
4. EDF5 战役（见「EDF5 战役」）：**默认安装**，把 EDF5 本篇、DLC1、DLC2 做成 3 个独立任务包（离线模式的「任务包」里选）。输入 6 可停用或重新启用战役（停用只撤 EDF5 的 3 个包，测试场任务包保留）；后续更新保留手动停用选择。卸载时还原任务列表；输入 5 检查时一并核对。测试场任务包总是安装（见「测试场」）。
   EDF5 / EDF4.1 武器（见「EDF5 / EDF4.1 武器」）：随武器表一起安装，EDF6 缺的 64 把 EDF5 武器（含 DLC 武器、载具呼叫和 3 辆换皮载具）和 368 把 4.1 武器（含 65 把载具呼叫、19 把攻击机 / 轰炸机呼叫）进武器表，按等级随任务掉落。两种都不需要装原作：武器数据和转换好的车模随工具一起发布。
5. 原版载具的挂载（`StockVehicleStores`，见功能 13）默认开，安装时生成；在 ini 里改成 0 再运行安装器选「安装」就删掉。卸载插件时（两种卸载方式都是）安装器自动把它们删掉，装了 EDF6AutoTurret 的，防空车请求也会改回不带挂载的版本。
6. 2026-10-07 起 `HeliLandMs`（5000）、`RescueAutoBoard`、`SeatSwitchOnline`、`StockVehicleStores` 默认开启。以前装过的 ini 里这几项如果还是旧默认值 0，安装器会改成开启一次，并在 `[VehicleCrew]` 下留一行 `; edf6vc-defaults-2026-10-07` 标记；之后你再改回 0，安装器不会再动。
7. 升级：退出游戏后直接运行新版安装器选「安装」即可，旧版装的武器行原位更新、新行追加在表尾；新版本新增的模型（例如炮舰机 `EDF6VC_JET_GUNSHIP.SGO` 及其炮手座、撞击装药 `EDF6VC_IMPACT_*.SGO`（2 / 4 / 12 米三个是载具撞击伤害一起加的）、炮舰机的机炮炮弹 `EDF6VC_GUNSHIP_CANNON.SGO` 和加特林炮弹 `EDF6VC_GUNSHIP_GATLING.SGO`、EMC 蓄力光束的 `EDF6VC_EMC_*.SGO`）要这样重新安装后才有。

更新会按资源组校验并复用已有模型和地图，不再每次全量生成和重写。首次使用支持增量更新的安装器仍需生成一次；
之后只有生成器及其依赖、游戏原始资源包、外部模型发生变化，或已装资源缺失 / 内容被修改时，才重建对应组。
单独更新 DLL 不会让资源缓存失效。武器表、可选的原版直升机挂载和测试场关卡仍走原有检查 / 安装流程，以保留与其它 MOD 的兼容处理。
每组显示「生成」或「复用」及耗时，大地图另显示碰撞、远景、解压和地形处理阶段。地图来源是只读的 `Chunk02.cpk`。
缓存清单是 `Mods/.edf6vc_builds.json`，只记录生成依据与输出摘要，不额外复制模型或地图；删除清单可强制下次重建。
资源成功写入后即保存缓存；后续关卡安装失败时，重试仍能复用已完成的资源。资源生成或写入失败则不记录为成功。
生成依据使用构建时打包的 Python 源码依赖指纹、CPK 路径 / 大小 / 修改与创建时间，以及外部模型、材质和贴图的内容摘要；
输出每次按 SHA-256 与归属清单校验。CPK 不做全盘哈希，手工修改资源包并刻意保留全部时间戳后需删除缓存清单。
需要生成的资源组同时生成（`installer.build_assets`）：每组一个独立进程（`buildcache.build_group`），同时最多
`model_workers.group_workers()` 组（每 4 个逻辑核一组、每组按 3 GiB 可用内存算、最多 4 组；内存或核数不够时退回在安装器进程里逐组生成），
每组内部的模型任务照旧最多再开 2 个进程。生成阶段只读游戏和模型，全部生成完才开始写，所以并行不改变写入顺序和失败时「什么都不写」的行为；
任一组失败，还没开始的组不再生成，错误原样报出。外部模型和座舱部件的内容摘要每次安装只算一遍（按路径、大小、修改时间记住），
不再每组各算一遍。测试场关卡只登记安装器缓存里已是最新的履带载具文件，不再重建；它自己的载具 SGO（要用碰撞绑定）
同样并行生成。实测耗时见 `docs/feedback/feedback-2026-11-10-installer-en.md`（16 核：首次安装约 39 分钟 → 11 分钟，更新约 13 分钟 → 3.5 分钟）。

**开发者**：`build.cmd` 构建到 `build/Mods/Plugins/`（DLL 和 ini 都在那里，ini 由 CMake 自动复制）。
安装器将旧作模型、地图数据和炮声音效作为只读 ZIP 嵌入 EXE，按需解压。启动界面和生成进程时无需将这些文件全部写入临时目录。
完整构建还需 Rust stable（x64 MSVC，`rustc` 和 `cargo` 在 PATH 中）。源码守卫（`guards/`，ctest 里的 `*_guard`）也用 Rust 编写，可用 `build/guards/release/edf6guards.exe <守卫名>` 单独运行。地图碰撞网格由 `native/install_tiles.rs` 切分，安装器内置 `edf_tiles.dll`，玩家无需安装 Rust。
构建后可运行 `python tests/test_install_tiles.py`，对照 Python 实现逐字节检查顶点、图元和材质。
`native/install_files.rs` 负责批量比对、暂存和原子替换。每批最多 16 项、4 个写入线程，按输入顺序逐个提交和登记。运行 `python tests/test_install_files.py` 可验证中断恢复、共享文件卸载和未改文件跳过。
`python tools/build_release.py` 用 PyInstaller 打出 `release/EDF6VehicleCrew-<版本>.zip`（安装器 exe 内含 `tools/installer.py` `PLUGINS` 列出的每个插件的 DLL 与 ini，
即 `EDF6VehicleCrew` 和 `EDF6AutoTurret`；`tools/selftest.py` 的 `pack_ships_every_plugin` 检查 CMake 构建的每个插件都在这个清单里）；
版本号只有一处：`CMakeLists.txt` 的 `project(VERSION)`（DLL 自报的版本也来自它）。CI 每次推送都打同样的安装器包，
推 `vX.Y.Z` 标签时要求它与 `project(VERSION)` 一致。不打包时也可直接 `python tools/installer.py install`（从 `build/` 取 DLL，没构建会提示先运行 `build.cmd`）。
`python tools/selftest.py` 是安装链的自测（CI 里跑）；改了 `tools/calls.py` 后运行 `python tools/gen_calls.py` 重新生成 `src/calls.inc` 并一起提交；ini 的键改在 `tools/config_keys.py`，再运行 `python tools/gen_config.py` 生成 `src/config.inc` 与 `EDF6VehicleCrew.ini`。
发布构建和生成资源缓存共用本地模块唯一性检查，拒绝工具与库同名。SHKT 的全游戏检查入口为 `python tools/check_shkt.py`（原版校准加 `--stock`）；冻结包自检会执行合成碰撞数据的实际重绑定和凸包编辑。

制作分享包时，先用当前版本的 `python tools/export_edf41_assets.py <素材目录>` 增量导出 EDF4.1 素材，
再运行 `python tools/export_edf41_assets.py --check <素材目录> --full`。检查会核对当前安装器所需的地图、声音和
`MENU/MENU_BG01.SGO` / `.RAB` / `.CAS` 本部背景素材及全部清单文件的 SHA-256；旧清单漏掉新增必需素材也会失败。
字幕插件文本仍可选。没装 EDF4.1 的玩家下载的是单独的素材包：必需素材变了就运行
`python tools/export_edf41_assets.py <素材目录> --zip <素材包.zip>`，它写出分片索引 `data/edf41-asset-pack.json`，并打印要填进
`tools/installer_edf41.py` 的两个哈希和上传命令；素材包传到测试站之后才能发安装器。启用战役时，发布安装器会校验本地素材包，缺失或损坏时会保留原包并自动获取完整副本。源码工具仍按资源组跳过缺失项。

世界地图的卫星底图（NASA Blue Marble 全球 500 m，`docs/plans/plan-2026-11-10-worldmap.md` §2）随模型包发：模型包文件夹 `worldmap_tex`
（`tools/build_release.py` `RELEASE_MODELS`）只放 `EDF6VehicleCrew.worldmap.bin`（全球 JPEG 瓦片金字塔，7 级、每块 1350 px、
最深一级 86400 × 43200 即每度 240 px，约 344 MB，一个文件）、`worldmap_tex.json`（版本与 SHA-256 / 大小）和署名 `SOURCE.txt`。
开发者先 `python -B tools/worldmap_basemap.py fetch`（8 块原图约 438 MB，留在外部素材目录 `worldmap`，不进包），再
`python -B tools/worldmap_basemap.py tiles` 生成这个文件夹（约 1 分钟）。安装器只校验哈希后复制到 `Mods/Plugins/`（台账归属 `worldmap`，
卸载选 1 时删除；以前装的两张 DXT1 贴图随之释放），不做任何转换；模型包里没有这个文件夹或内容不对时说一行、不装底图
。装了它，任务选择（本部、联机房间、房间搜索、建房）就换成全屏卫星世界地图：每个有任务的地点一枚图钉（数字为该地任务数，黄 = 可进入、橙 = 分支、灰 = 已通关、暗红 = 未开放），右侧面板列出该地任务，虚线是从当前任务到下一关的航线；↑↓ 按剧情顺序选关（地图跟随），←→ 跳到相邻地点，A 确认，R3 / R 回到当前任务，LB / LT（键盘 Z / C）缩放，键盘 Q / E 切整备页签（Q 去载具页，与整备里一样两端不回绕），右摇杆或鼠标拖动平移，滚轮缩放，鼠标点图钉 / 面板行选择、再点一次确认（计划 §5）。瓦片布局与文件格式只在 `pylib/worldmap.py`（`TILE*` / `tile_table`），
插件侧经 `src/worldmap.inc` 的 `kTile*` 取得，由插件自己解码（WIC）绘制（D3D11），不经游戏的贴图加载。

安装器在原任务地表和寻路生成完毕后追加[流式世界](streaming-world.md)，按图登记回退信息。保留 Mods 目录内的 .EDF6FRINGE 文件夹，重装和卸载用它恢复原地图。

真实地点（流式大世界）的数据随模型包发，两个文件夹都在 `RELEASE_MODELS`：`worldmap_hires`（高度、影像、地表、树）和 `worldmap_buildings`
（各地点建筑的轮廓、位置和高度，`AF_PLACE_<ID>.BLDG`）。安装器先装地形，再在本机按地点生成建筑模型包和物件表，装进 `Mods/MAP`（台账归属
`worldhires`、`worldbuildings`；首次几分钟，没变的地点重装时跳过；卸载选 1 时全部删除）。做法、各地点清单和体积见
`docs/notes/streamworld-buildings.md`。进入方式见「大世界任务」。新版实测另包括御殿场和新宿进关。

数据来源（都经过加工；完整的声明和许可链接见 `data/worldmap-sources.txt`，它也随发布包和两个文件夹的 `SOURCE.txt` 分发）：

- produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH 2014-2018 provided under COPERNICUS by the
  European Union and ESA; all rights reserved. The organisations in charge of the Copernicus programme by law or by delegation do not incur any
  liability for any use of the Copernicus WorldDEM-30.
- NOAA National Centers for Environmental Information. 2022: ETOPO 2022 15 Arc-Second Global Relief Model. https://doi.org/10.25921/fd45-gt74
- Contains modified Copernicus Sentinel data (Sentinel-2 L2A).
- © ESA WorldCover project 2021 / Contains modified Copernicus Sentinel data (2021) processed by ESA WorldCover consortium（CC BY 4.0）
- © OpenStreetMap contributors（https://www.openstreetmap.org/copyright）。随包发的道路、水面和 OSM 建筑数据是它的派生数据库，按
  [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/) 提供。
- 出典：国土交通省 PLATEAUウェブサイト（https://www.mlit.go.jp/plateau/）「3D都市モデル」を加工して作成

- 与 `EDF6AutoTurret` 共存：两边都 hook 了坦克的第 55 槽，本插件会串在它后面，也就是先执行它、再执行本插件，所以加载顺序无所谓。
- 炮塔的锁定框和自动瞄准提示（ini `TurretAimHud=1`）：坐在 EDF6AutoTurret 瞄准的炮位上（克卜勒、玻尔斯、自行榴弹炮的炮塔，泰坦和游骑兵坦克的炮手座 / 驾驶座）时，本插件画出它的锁定（黄色收缩方框、红色菱形，和战斗机一样），屏幕下方一行 `自动瞄准：开   [J] 关闭   [Q] 锁定（长按：清除）`（锁定后写「下一个」、变红；泰坦 / 游骑兵坦克驾驶座把锁定交给炮手时写「炮手：自动瞄准」）。**自动瞄准默认关闭**（2026-10-25 用户：「怎么自动开启自动瞄准了，而且也没啥提示欸……自动瞄准不要开启，开启以后应该有被瞄准敌人的高亮圈之类的？」，`docs/feedback/feedback-2026-10-25-autoaim.md`）：关闭时这一行写 `自动瞄准：关   [J] 开启`，炮完全归你；按 J（EDF6AutoTurret 的 `AutoAimKey`，不用 V：V 是本插件的第一人称键，炮塔座位上会同时切换）切换时屏幕中间大字显示新状态（瞄具放大、高视角、第一人称里也显示）；每个任务开始回到 ini 默认（关）；开启后没锁定时，炮正转向的敌人（炮塔镜头下是此刻按 Q 会锁定的那个）画绿色高亮圈。炮塔座位上本插件的 Q 标记一律按锁定的规则拾取（视线 20° 内、看得见的第一个），不再另用 8°、不判遮挡的拾取，也不再对已框住的敌人提示「对准敌人才能标记」：自动瞄准关时 Q 标记 / 取消这个敌人，视线内没有敌人照旧标地面点派小队；自动瞄准开且用键鼠时 Q 是锁定，锁到谁就标记谁；用手柄时锁定是 X，键盘 Q 仍是标记。**只有一种自动瞄准**（2026-10-25 用户：「这个自动瞄准是不是多余了一个版本，删掉一个」）：原来 EDF6AutoTurret 还有按 V 切换的「预瞄圈」模式，屏幕下方同时写「自动瞄准 开」和「[Z] 自动瞄准 关」、切到预瞄圈又是另一套圈和十字；它的「往哪打」和本插件载具 HUD 自己的提前量标记（`docs/re/hud-re.md` §7.3）重复，炮塔镜头下「炮塔归你」也和不锁定时炮塔跟镜头走一样，所以连同 `AimMode` / `AimModeKey` / `AimModeButton`、开 / 关两行、切换横幅、瞄具 Z 与模式键的冲突提示一起删掉。坐在 EDF6AutoTurret 管的炮位上、或驾驶任何由炮塔镜头接管的地面载具时有这一行（2026-10-09 起所有地面载具驾驶座同一套自瞄：`common/edf/aimlink.h` V4，见 `docs/feedback/feedback-2026-10-09-aim.md`）（用法见 [autoturret/README.zh-CN.md](../../autoturret/README.zh-CN.md)「玩家的炮塔」）。反过来，本插件把镜头视线和地图射线提供给它，它的「锁定离屏幕中心最近、看得见的敌人」靠这两样。两个插件互相按导出函数名查找（`common/edf/aimlink.h`），缺哪个都不影响另一个。

## Windows 无法切换 Mods 目录

如果「安装 / 更新」提示无法把 `Mods` 改名为 `Mods-AllForces`，先退出游戏，等后台战前配置生成器和其他安装器结束。关闭仍在使用这些目录的程序，确认游戏目录可写，再从这两个目录以外的位置启动安装器。正常恢复后，原来的其他 MOD 和 `ModLoader.ini` 会放回原处。

请保留 `Mods-VanillaBackup` 和 `.edf6-allforces-active.json`。若提示目录被移走或替换，先检查是否手动改过目录名，避免拿空目录覆盖原件。

## EDF4.1 首次安装

发布安装器启用战役时会检查本地 EDF4.1 和素材包。两者都没有时自动补齐地图、语音和字幕，下载约 3.5 GB，建议系统盘预留 8 GB。中断后再安装可复用校验通过的分片。模型和任务资源更新需要运行完整安装器。

## 仓库里的两个插件

| 插件 | 目录 | 做什么 |
|---|---|---|
| `EDF6VehicleCrew` | `src/` | NPC 开载具 / 开直升机，玩家随时顶替（本文下面全部内容） |
| `EDF6AutoTurret` | `autoturret/` | 防空车（KG6 克卜勒系）改高射炮并自瞄、玻尔斯对地自瞄；泰坦和带炮手座坦克的副炮由席位上的真实 NPC 操作，无人席不自动开火；关卡里 NPC 开的防空车换成 mod 版防空车，NPC 泰坦补上副炮，关卡里的坦克开炮时有和玩家版一样的车体后坐力。说明见 [autoturret/README.zh-CN.md](../../autoturret/README.zh-CN.md) |

**发布包（安装器）两个插件都装**：`EDF6VehicleCrew安装器.exe` 里打包了 `EDF6VehicleCrew.dll` / `.ini` 和 `EDF6AutoTurret.dll` / `.ini`，
选 1 时连同 `EDF6AutoTurret` 的武器 / 载具数据一起装好，选 2 卸载时一起去掉，选 5 检查（见「安装 / 卸载」）。
空袭兵呼叫的地面载具、自行榴弹炮、喀秋莎、关卡里的防空车、测试场停放的防空车和坦克副炮都要 `EDF6AutoTurret` 才会自瞄，
所以它算在全军出击里，不需要另外安装。0.8.0 及以前的安装器只装 `EDF6VehicleCrew`，`EDF6AutoTurret` 停留在玩家自己装过的旧版本；用新安装器选 1 即可换成同版本。

两个插件在代码上各自独立（缺哪个都不影响另一个加载），开发时也可以只装一个。根目录 `build.cmd` 一次构建两个，DLL 和 ini 都输出到 `build/Mods/Plugins/`（构建产物，不进仓库）。
单独使用 `EDF6AutoTurret` 时，它的武器 / 载具数据用下面的命令由你自己的游戏数据生成（安装器调用的是同一份 `build.py`，同一份清单）：

```
python autoturret\tools\build.py install      （游戏关闭时；--mods DIR 指定 Mods 目录）
python autoturret\tools\build.py uninstall    （按安装清单恢复，别的 MOD 的文件不动）
```

它写 `Mods/WEAPON/`（防空车、玻尔斯的呼叫和炮）、`Mods/OBJECT/`（关卡防空车 `V603_FLAK_*`、NPC 泰坦 `VEHICLE404_BIGTANK_AI` 和其它关卡坦克，见 `autoturret/tools/npc_recoil.py`）以及 `WEAPONTEXT` 里这几辆车的说明行，只改自己的行；
做了什么记在 `Mods/.edf6at_data.json`（含备份），卸载照它恢复。这些数据不依赖插件也能用：插件被停用或删掉时，这些炮照原版方式开火，只是没有自瞄和近炸引信。
