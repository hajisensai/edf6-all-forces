# 地图机制重构 — 设计方案（2026-11-29）

> 状态：已定，全部做（用户 11-29：「全部做完。自己导入的地图随意吧，我到时候会把它变成能打的任务」）。「待核」项在阶段 0 逆向确认后再动手。来由：群聊 11-29 15:12（哈吉千歳 / JOY）。

## 0. 目标

1. 减小地图硬盘占用：mod 地图（Mods/MAP 6.1 GB）和原版地图（Root/Chunk cpk 里）都可以动
2. 根治掉进地底 / 穿模进地面（不靠定时传送兜底掩盖）
3. 支持导入普通 3D 地图模型（glTF → 游戏）
4. 有限地形破坏（按材质分难度，同一点可反复挖深，保留可通行坡度和碰撞底面，楼底座不可破坏）

## 1. 现状（实测 / 已有逆向）

### 1.1 文件组成
| 文件 | 内容 | 读写状态 |
|---|---|---|
| `.MAC` | MARC 容器：`map.mapb` 摆放记录（0x48/条）+ `map.mapo` | 能逐字节重打包（`pylib/bigmap.py`） |
| `.MAD` | 只有 `collision.hkt`：Havok hknp，`hknpCompoundShape` 里一组 `hknpCompressedMeshShape` 静态体 | 能读写（`hkcms.py` / `hkcms_build.py`） |
| `.FMB` | 渲染地形，约 1 m 精度 | 能生成（`fmb_build.py`） |
| `.RAB` | 模型 + 贴图归档（SSA，成员各自 CMPL 压缩） | 能读写（`mdb.rab_read/rab_write`） |
| `.NAVMESH*.HKT` / `.NVMD` | Havok 导航 | 只能借用原版的 |
| `.MAE` / `map.rmpa` | 天气 / 路线点 | 读写（`rmpa_legacy.py`） |

### 1.2 硬盘：`Mods/MAP` 6.1 GB（2026-11-29 实测，本机）
- RAB 5.31 GB，其中 **DDS 4.63 GB（87%）**：HD-TEXTURE 3.61 GB，TEXTURE 1.01 GB；MDB 0.68 GB
- **按内容完全相同的成员 2.68 GB（占 RAB 的 50%）**：每张地图 / 天气变体各带一份同样的贴图
- FMB 0.44 GB，HKT 0.41 GB，MAC 0.03 GB
- 引擎按「本归档内的名字」绑贴图（`mdb.insert_member` 注释，EDF.dll 0x110f640），跨归档不能直接共享 → 去重要么在安装包层（已有 `rabpool` 只管安装包），要么插件让贴图查找可以落到共享池

### 1.3 掉地底 / 穿模：阶段 0 结论（笔记 `docs/map-redesign-re-*.md`）
| 案例 | 根因 | 状态 |
|---|---|---|
| 下车掉进地面 | 下车射线取到地板下表面 | 已修（`src/exit_ground.h`，仅玩家） |
| 地面飞机导弹在地底生成 | 炮口骨在地下 | 已修（7bb148d5） |
| 地底叫空袭 | 策略层 | 已修（`support_policy.h`） |
| 4.1 UFO 机器人尸体穿地 | 布娃娃运动质量低，一帧穿过无厚度网格 | 未修 → A4 |
| 4.1 山侧能进地底 | ~~SK_SANGAKU01 碰撞有 1914 条台阶缝~~：A2 复核为测量伪影（舍入、斜坡探针、岩石埋进地里的边），3 张 SK 图洞 / 台阶 / 非流形全 0 | 地图数据无缺陷；转换已加 `terrain_check` 闸门；实机待核 |
| X-Morph `_o` 块 | 全部没有碰撞 body（FRANCE 46、JAPAN 42） | A2 定为不需要：贴地 5–7.5 cm 的道路贴花和水面（`docs/notes/xmorph-maps.md`） |
| 城市图「陷进地里」 | ~~MDB 装饰面比碰撞高 ≥0.5 m 的顶点 3.5% / 10.7%~~：按面积（三角形重心）≤ 0.01%，高出的是凸边上的顶点（`docs/re/map-redesign-re-colerr.md` §5） | A1 前提不成立，不做 |
| ~~碰撞远粗于渲染~~ | **已证伪**：FMB 地面渲染网格就是碰撞网格（dy p95 ≤ 0.012 m）；「1 m」是贴图混合网格 | — |

机制事实：地形三角形双面、无厚度（body flag 0x2000 全部未开），中心越过平面后会被继续往下推；所以挤出网格无用，托底必须是有体积的凸体。

## 2. 方案（阶段 0 后修订）

### 层 A：防穿底 / 防穿模
- ~~A1 **城市 MDB 块碰撞对齐渲染**~~：**取消**（11-29 A2 复核）。「渲染高于碰撞 ≥0.3 m」是逐顶点抽样的伪影：按三角形重心、面积加权，NW_DANTI01 / NW_KOUSOUBLD601 的地面块都 ≤ 0.01%；高出的顶点在凸边上，旁移 2 cm 就有 5 cm 内的碰撞。原版只剩地下房间内部的几块小面积（≤ 14 m²）。证据见 `docs/re/map-redesign-re-colerr.md` §5，`tests/test_terrain_check.py` 守着。
- A2 **`tools/terrain_check.py`**（已做，由原测量脚本 terrain_survey 演化）：洞 / 台阶缝 / 缺碰撞块 / 渲染碰撞高差 / 非流形边，库接口 `check_map()` 返回结构化报告；`tools/edf41_maps.py`（SK 图）和 `tools/make_xm_maps.py build` 不过就抛 `ValueError`、不出包；`tests/test_terrain_check.py` 用合成网格。SK 接缝焊接不需要（台阶缝是伪影），X-Morph `_o` 块不需要碰撞。仍未做：2014 碰撞图（NW_KASENJIKI01）补摆放链；带俯仰 / 横滚的记录（如 SK_CRATER01 的 `sk_rockll02b`）不检查，因为记录 x / z 旋转的顺序未知。
- A3 **托底高度场**（落地版）：凸包方案太慢已弃。安装期按 FMB 地面块各生成一个 hknpHeightFieldShape（type 13，dispatch 3 COMPOSITE；原写 4 DISTANCE_FIELD 会在游戏把它合进模型的 compound 后被当凸叶调到未实现的 0xE30450 断言崩溃，见 docs/re/map-redesign-re-underlay-crash.md），body 名 `<model>.<node>_edf6underlay0`、filterInfo 0x11（layer 17），表面在地表下方贴合，原版建体链照常建出（`pylib/map_underlay.py`、`pylib/hkheightfield.py`、`tools/make_map_underlay.py`）。8 进程安装约 98 s，单图运行时内存 ≤ 4.3 MiB。地形破坏时同步改高度场采样（geom+0x18 u16，updateRegion 0xE3C530）。非 FMB 城市图（地面是 type 3 的 mdx 块，面积 ≥ 2000 m²）已补：同一套高度场，按 MAD 碰撞网格采样，表面在最低碰撞下方 3 m（建筑体不在 mapb 里，地下室看不见），`--check` 全图 0 问题。旧格式 Havok 地图（11 张：EDF5 的 2015 tagfile 2 张、EDF4.1 的 2014 hkp 9 张）仍无托底：它们的碰撞要由游戏 / 插件在载入时迁移，离线写不进（登遗留）。
- A4 **运动质量**：写接口 slot 37 0xE51280 / 包装 0x6ED2D0。布娃娃、尸体、载具、碎片升到带连续投射的质量；ini 开关可热切换，对比实机。可选：动态体开 0x2000（读取点未确认，作为实验开关）。
- A5 **`src/ground_snap.h`**：合并 9 种找地实现（两份逐字相同的 Foot、ClearGround/OverGround 等），只在规划层调用；地面射线跳过活动刚体。
- 托底之下仍有物体：只记日志（地图、坐标、类型）回传测试站，不传送。

### 层 B：硬盘
- B1 **贴图共享池**（落地版）：单一永久池会让显存常驻上涨，改为按地图分组：安装器把重复贴图移进 `Mods/MAP/_SHARED_<KK>.RAB`，成员改名 `_POOL_<KK>_<H16>`，索引 `_SHARED.IDX`（`pylib/maptexpool.py`，ini `MapTexturePool`）。插件把 0x110F640 / 0x110F70F 两处 call 同时换成 thunk（必须两处一起换），名字以 `_POOL_` 开头且本档案查不到时查池；分组按本场景全部地图 RAB 的并集打开持有，场景资源组 2 释放时（0x70E35E→0x7A2EE0 之后）全放。HD 流式请求对分组持强引用（已用汇编守卫证明）。天气 RAB（约 1.3 GB）也入池（B1 v3）：天气贴图按名字查，索引加 `ALIAS` 行（魔数 POOL 2），插件换 `0x191EA1` 打开点与 `0x18DD30` 里的四个查表 call，见 docs/re/map-redesign-re-rabtex.md §6。
- ~~B2 中分辨率贴图选项~~：用户 11-29 否掉（「删掉这个设定，直接全分辨率就行了」）。贴图一律全分辨率，只靠 B1 去重省空间。
- B3 安装包与磁盘分开给前后对比。

### 层 C：现代化导入管线
- glTF 2.0 + `map.json` → `tools/map_import.py` → MAC / FMB（地面）/ MDB（其余）/ MAD（含 A3 托底）/ RAB（池名约定）；节点约定 `COL_*`、`NOCOL_*`、`SPAWN_*`、`ROUTE_*`、`MAT_<材质>`，材质硬度写进 map.json。产出能被任务脚本引用（用户之后自己做任务）。
- 4.1 / X-Morph 转换器之后迁移成「先转 glTF + map.json」。

### 层 D：有限地形破坏
- 事件源：钩 0x542860（ApplyAreaDamage 施加函数）入口，爆心 GDI+0x30、伤害 +0x50、半径 +0x58；标志 +0x60 含义待核。
- 材质：FMB 只有贴图混合权重、没有语义 → map.json / 安装期表「层 slice → 硬度 0–3」；楼底座 footprint 安装期从 mapb + mapo 模型 AABB 生成，标 3 级（硬，可炸开；用户 11-29：「楼底座也能炸开吧，我决定」）。0 级只留地图边界。
- 渲染：被挖的 FMB leaf 写时复制（TerrainShare 共享的几何不能原地改），细分到约 1 m（与 splat 对齐），在渲染线程新建 VB/IB 并把 L+0xF8 指回自己；插件保留 CPU 顶点副本。
- 碰撞：该 leaf 的碰撞用写接口 slot 34 0xE51380 换 shape（或 0x11AC750 新建 + 0x11B1710 移除）。
- 单点累计 ≤ 1 m；托底（A3）在 3 m 下方兜底。
- 联机：由房主产生挖坑事件经 `src/plugin_net.h` 下发（避免各端重复挖），块级 hash 校验。

#### 层 D 补充：所有地图都能挖（11-30）
用户 11-30：「肯定所有图都能挖啊」。#457 只挖 FMB 地块；城市图（地面是 mdx 模型块）、旧格式 Havok 图要补上。离线统计（`tools/dig_coverage.py`）按类：
| 类 | 地图 | 现状 | 本补充 |
|---|---|---|---|
| FMB 地块图 | 约 30 张（IG_*、SK_*、NW_HAIKYO602、NW_TIKAKYOJU01…） | 已能挖 | 不变 |
| 2020 城市图 | 约 27 张（NW_*、XM_*、IG_HAIKYO603…） | 有托底（低 3 m）、0 地块 | PR1：mdx 地面块纳入 |
| 旧格式 Havok 图 | 2014 hkp 9 张、2015 tagfile 2 张 | 无托底、碰撞由运行时迁移 | PR2：离线转 2020 再走托底 |

**城市图 mdx 地面块怎么纳入（PR1）**
- 哪些块：mapb def 类型 3、`.mdx`、非 far-only、XZ 面积 ≥ AREA_MIN（与托底同一判据）。只放置一次的块才挖（共享 ModelResource：同名多放的块改一处等于改全部，见 `docs/re/map-redesign-re-mdxground.md` §4）；多次放置的块（IG_HAIKYO603 的 50 m 地砖等）这版不挖、统计里单列。
- 数据：DESTRUCT 升 v4（`docs/notes/destruct-format.md`）。piece 加 `kind`（0 FMB、1 模型块）；模型块的 leaf 落在新段 meshes：每个刚体 mesh 一条（object / mesh 序号、顶点数、索引数、步长、拓扑、mesh 局部包围盒、mesh 局部→模型矩阵）。硬度：模型块没有贴图层，整块一条默认硬度 2；楼底座矩形照旧按 3。
- 托底：城市块的高度场原先在最低碰撞下 3 m（运行时 `|渲染面 − 采样| ≤ 0.5` 的判据会让它一点都挖不动）。改为：四角都被本块地面碰撞覆盖、且该处地面就是最低碰撞的格，贴地面 CLEAR（0.05 m）；其余格（洞、地下入口、本块外）和「模型 AABB 伸到地面下 > 0.5 m 的楼」（地下室）的占地仍按 CITY_CLEAR 3 m。
- 碰撞：城市地面碰撞是整块 hknpCompressedMeshShape，挖坑时没法只关一部分。安装期把该块地面 body 重切成 compound（XZ 方格切三角形、逐三角形保留原材质），名字 / cinfo 不变；运行时沿用 FMB 那套「关掉坑上方的地面 instance、交给托底」（DisableGroundOver + 离地距离表）。
- 渲染：钩 mesh 构建 `0x1106050`（唯一调用点 `0x1106435`）在文件字节有效时复制匹配的 mesh（顶点数 + 索引数 + 步长 + 局部包围盒）。挖坑时在 CPU 副本上重切：只在挖到的格框内按网格细分并下沉，框外剩余部分切成 ≤ 4 个凸块原样保留；新顶点按重心坐标插值全部属性（格式 1/4/7/12 解码插值，21 取最近角），法线按下沉后三角形重算、切线正交化；strip 拓扑不切（运行时拒挖该块并记一行；安装数据里入选的块没有 strip mesh）。发布：复制 0x140 几何对象、只重建 VB / IB 包装（layout 槽借用不 AddRef），`InterlockedExchange` mesh+0x58；索引补到不少于原数，索引数变大时先换几何再写 mesh+0x18、变小时先写 mesh+0x18 再换几何，渲染线程任何时刻读到的组合都不越界。块没有游戏对象对应：每帧 tick 发现新 DESTRUCT 时按 instance 的 pos 与 yaw（同 `terrain_check.place`）放置，首次挖时按 mesh 副本（须恰好匹配一份、记录 +0x58 仍是构建时的几何）和托底场解析。旧几何延迟 kRetireFrames 帧释放；ModelResource 析构（vtable `0x1A3AEB8` 槽 0 `0x1107D20`）和场景结束前还原原指针 / 原索引数。
- 不做：多次放置块的私有拷贝；D3D11 层拦截（实例化路径分不清放置）。

**旧格式 Havok 图（PR2）**：2014 / 2015 MAD 离线转成 2020 tagfile（凸体三角化 + MOPP / 扩展网格 / 压缩网格合成 compressed mesh，材质按捐赠者调色板映射），再走同一套托底与 DESTRUCT；转换后不再需要运行时迁移（插件的 legacymap 运行时迁移钩子 2026-12-01 已删）。转不出的图记一行、该图不挖。

**仍不挖**：地图边界环（设计如此）；多次放置的模型块；无地面碰撞的室内图（EDFROOM 类）。

**风险（实机验收登遗留）**：几何对象复制换指针是盲写，需要实机看坑的渲染与闪退；大网格重传的耗时；u16 索引的顶点上限（超了拒挖该事件）；联机两端挖出的几何一致（事件相同、算法确定）。

## 3. 落地顺序（修订）
| 批次 | 内容 |
|---|---|
| 1 | A1、A2、A3、A4、A5、B1（安装器 + 插件）、C、vanilla-re PR，并行 |
| 2 | D：离线数据 → 单机运行时 → 联机 |
| 3 | 合并、`tools/check.py`、实机一批验收（A4 对比、B1 绑定、D 挖坑、联机） |

## 4. 风险
- A3 凸体数量过多影响宽相：以最大地图实测，超标就加大块尺寸容差。
- B1 thunk 只换一处会把 head 当节点读（必崩），两处必须同时换；离线检查每个材质槽都能解析。
- D 写时复制和渲染线程写缓冲出错会闪退；先单机、ini 开关。

## 5. 用户决定（11-29）
- 四层全部做，含地形破坏（单机 + 联机）。
- 自己导入的地图不限用途；用户之后自己把它做成任务，导入管线要能产出可被任务脚本引用的地图。
- 11-29 补充：「支持完全修改游戏，不用怕」——原版地图、原版格式、引擎行为都可以改：原版地图同样走碰撞重建（A1）和贴图去重（B1），原版 cpk 里的地图资源也可由安装器重打包或改由 Mods/ 覆盖。仍遵守「新内容新增选项、不顶替原版槽位」。
- 11-29：「楼底座也能炸开吧，我决定」——楼底座不再不可破坏，按最硬（3 级）处理；不可破坏只剩地图边界外圈。
