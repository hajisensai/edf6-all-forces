# 导入自制地图（glTF → EDF6）

`tools/map_import.py` 把一个 glTF 2.0 场景（`.glb` / `.gltf`）加一个 `map.json` 生成一张**新的** EDF6 地图（不顶替任何原版地图），装进 `Mods/MAP`。任务脚本按地图名引用它，任务要你自己写。方案背景见 [plan-2026-11-29-map-redesign.md](../plans/plan-2026-11-29-map-redesign.md) 层 C。

## 1. 流程

```
python tools/map_import.py build 场景.glb map.json            # 生成并自检，写进模型包的 imported_maps/
python tools/map_import.py check MI_MYFIELD                    # 单独重跑自检
python tools/map_import.py install "D:\Steam\...\EARTH DEFENSE FORCE 6"   # 安装器也会自动装（imported_maps 里的全部地图）
python tools/map_import.py trial MI_MYFIELD 输出目录           # 生成一个只加载地图、放出玩家的试跑任务（开发用）
python tools/map_import.py remove "<游戏目录>"
```

- `build` 要读原版游戏文件（模板地图、天气、寻路网格），找不到游戏时用 `--game` 指定。默认输出到模型包目录（`$EDF6VC_MODELS` 或仓库的 `models/`），也可以用 `--out` 指定。
- `build` 最后会把生成的文件读回来自检（见第 6 节），自检不过就报错，不写文件。
- 安装器安装时会装 `imported_maps/imported_maps.json` 里登记的每张地图。安装前逐个校验 sha256：文件缺失或被改过的地图跳过并说明原因。Mods 里已有别的 MOD 写的同名文件时不覆盖。

## 2. Blender 导出设置

文件 → 导出 → glTF 2.0：

| 选项 | 设置 |
|---|---|
| 格式 | **glTF Binary (.glb)**（贴图打包进文件）；`.gltf` + 外部贴图也能读 |
| 包含 | 只勾要导出的物体；**自定义属性、相机、灯光不用勾** |
| 变换 | **+Y 向上**（默认勾选） |
| 几何 | 勾「应用修改器」、UV、法线；**不要勾 Draco 压缩**（不读压缩网格） |
| 动画 / 蒙皮 | 不导出（带蒙皮的网格会被拒绝） |
| 贴图 | PNG 或 JPEG（不读 WebP / KTX2） |

坐标和尺寸：

- 1 Blender 单位 = 1 米 = EDF6 游戏里的 1 单位。EDF6 的物体都很大：一栋普通楼房高 20–40 米，步兵约 2 米高。
- glTF 的 +Y 向上、+Z 向前，和游戏的坐标系一致，不做任何转换。地图原点就是游戏坐标原点。
- 物体的旋转、缩放可以保留，导入时会烘进顶点。每个物体以它的世界坐标位置作为模型原点。
- 网格要用三角形或四边形；导出器会自动三角化。

## 3. 命名约定

按**节点（物体）名**分类：

| 节点名 | 用途 |
|---|---|
| `GROUND_*`，或 map.json `ground` 里列出的名字 | **地面**。所有地面网格合在一起，按 `ground_step` 米的间距采成一张高度网格，生成地形块（FMB）。地面碰撞就是这张网格，和画面完全一致。同一位置有多层时取最高的一层；网格没盖到的格点用相邻格点补齐。 |
| `COL_*` | **只有碰撞、不显示**。它的碰撞替换最近一个显示用祖先节点的碰撞，可以用简化的碰撞盒代替复杂模型。没有显示用祖先时（放在最顶层），它算作额外的地面碰撞体。 |
| `NOCOL_*` | **只显示、没有碰撞**，比如草、电线、远景装饰。 |
| `SPAWN_<名字>` | 出生点 / 刷怪点，写进任务 RMPA（见第 5 节）。位置取节点位置，朝向取节点本地 +Z 方向的水平分量。不用带网格，Blender 里用「空物体」即可。 |
| `ROUTE_<路线名>_<序号>` | 路线的一个路点，同一路线按序号排序、依次连接。例如 `ROUTE_patrol_1`、`ROUTE_patrol_2`。 |
| 其他名字 | **显示物体，并且用自己的网格做碰撞**（默认）。 |

- 前缀不分大小写。Blender 重名时加的 `.001` 后缀会自动去掉。
- `GROUND_` / `COL_` / `NOCOL_` 会传给没有自己前缀的子节点。`SPAWN_` / `ROUTE_` 节点下面的网格不显示。

材质按 glTF 材质名分类：

- `MAT_<材质>`：在 map.json 的 `materials` 里查 `<材质>` 的硬度和贴图平铺尺寸。查不到会报错。
- 其他材质名：用 `default_hardness`，平铺尺寸取默认的 10 米。
- 颜色取 Base Color 贴图乘以 Base Color 系数。没有贴图时用系数的纯色。
- Alpha 模式：
  - Opaque：BC7 压缩。
  - Alpha Clip：DXT5，按 Alpha Clip 阈值处理。
  - Alpha Blend：DXT5，半透明。
- 贴图会缩放到 2 的幂（最大 2048）。
- 法线贴图、金属度和粗糙度贴图暂不导入，统一用平整法线和固定粗糙度。

地面的每种材质对应一个地形层（最多 15 层）。层的颜色就是该材质的贴图（缩放成 512×512），按 `tile` 米平铺。一个格点只取一层，不做层间混合。

## 4. map.json

```json
{
  "name": "MI_MYFIELD",
  "label": "我的测试场",
  "donor": "IG_HEIGEN601",
  "weathers": ["FINE", "RAIN"],
  "ground": ["Terrain"],
  "ground_step": 2.0,
  "materials": {
    "grass":    {"hardness": 0, "tile": 8},
    "concrete": {"hardness": 2},
    "steel":    {"hardness": 3, "tile": 4}
  },
  "default_hardness": 1,
  "player_spawn": "player"
}
```

| 字段 | 必填 | 含义 |
|---|---|---|
| `name` | 是 | 地图名。3–31 个大写字母、数字或下划线，以字母开头。不能和原版地图重名。生成 `<name>.MAC` 等文件，任务脚本按 `app:/Map/<name>.mac` 引用。 |
| `label` | 否 | 显示名，只用于日志。 |
| `donor` | 是 | 这张原版地图提供天气文件和两种 Havok 导航模板。导入器根据新地图的地形与障碍生成实际导航数据。 |
| `weathers` | 是 | 要提供的天气，donor 必须有这些天气。任务脚本里写小写，例如 `"fine"`。 |
| `ground` | 否 | 额外当作地面的节点名（不用加 `GROUND_` 前缀）。 |
| `ground_step` | 否 | 地面高度网格的间距（米），0.25–16，默认 2。越小越贴近原网格，文件越大。 |
| `materials` | 否 | `{材质: {"hardness": 0-3, "tile": 米}}`。hardness 0 软（土、草）到 3 最硬（钢），记录在 `<name>.MAPINFO.JSON`，供地形破坏等功能读取。 |
| `default_hardness` | 否 | 不是 `MAT_` 开头的材质用的硬度，默认 1。 |
| `player_spawn` | 否 | 试跑任务里玩家用的出生点（`SPAWN_` 后面的名字），默认第一个 SPAWN。 |

## 5. 在任务脚本里用这张地图

`build` 会在 `imported_maps/` 里多写一个 `<name>.MISSION.RMPA`，里面是全部 SPAWN 点（每个点单独成一组，组名和点名都等于 `SPAWN_` 后面的名字）和 ROUTE 路线（路点名为 `<路线名><序号>`，从 1 开始）。把它当作任务目录里的 `MISSION.RMPA` 使用。任务脚本（`MISSION.AC` 的源码）这样写：

```
BeginLoading();
PreloadMap("app:/Map/MI_MYFIELD.mac", "fine", -1);
PreloadPlayerResource();
WaitPreload();
EndLoading();

Map("app:/Map/MI_MYFIELD.mac", "fine");
CreatePlayer("player");                 // SPAWN_player
// 刷敌、NPC 沿路线移动等，按点名 / 路线名引用 MISSION.RMPA 里的点
```

`python tools/map_import.py trial MI_MYFIELD 目录` 会生成一个最小的可运行任务（`MISSION.AC` + `MISSION.RMPA`），可以当作模板。

## 6. 生成的文件与自检

| 文件 | 内容 |
|---|---|
| `<name>.MAC` | 地图结构：地形块 `<name小写>_ground.fmep` 放在原点，每个显示节点一条摆件记录（相同形状的共用一个 `.mdx`，见第 8 节）；`map.rmpa` 的移动边界（move_limit）覆盖整个地面网格；`externals.sgo` 指向地形 FMB |
| `<name>_GROUND.FMB` | 地形块：高度网格、层权重、层贴图引用 |
| `<name>.RAB` | 贴图（TEXTURE / MODEL / HD-TEXTURE 的顺序）、每个物体的 MDB、地形颜色数组 `<name小写>_color.dds` 和法线 |
| `<name>.MAD` | 碰撞：地面网格体 `<piece>.<piece>`、顶层 COL_ 体 `<piece>.<节点名>`、每个有碰撞的物体一个 `<模型>.<模型>` |
| `<name>.MAPINFO.JSON` | 每个地形层的材质和硬度、每个物体的硬度（取面积最大的材质） |

自检（`build` 和 `check` 都会跑）：

- **报错**的情况：
  - MAC 成员、地形块、externals 不对，或 mapo 和 mapb 的条目数不符。
  - RAB 缺 MDB 或它引用的贴图，颜色数组格式不对，成员顺序不对。
  - MAD 缺地面体，或有碰撞体不属于任何模型。
  - 地面碰撞内部有开口边（不闭合）。
  - 地形渲染顶点和地面碰撞的高差超过 0.05 米。
  - 用自身网格做碰撞的物体，朝上的渲染顶点和碰撞的高差超过 0.05 米。
- **只提示**的情况：
  - 物体网格有开口边（不闭合的网格照原样做碰撞）。
  - 用了 COL_ 碰撞的物体有开口边。
  - 原地面网格和高度网格的高差超过一格（起伏比格距细，建议减小 `ground_step`）。
  - 没被地面盖到、靠邻点补齐的格点数。

## 7. 限制

- 完整安装器会在地图和碰撞写入后统一重建小型与大型单位的导航。旧地图包带的借用网格会在这个阶段替换。单独运行导入工具时，请先重新构建缺少自有导航的地图包。
- MAPINFO.JSON 的硬度用于生成地形破坏数据。碰撞发生改变后，模组地面寻路会对受影响的路线重新采样。
- 地形每个格点只取一层材质，层与层之间是硬边。

## 8. 重复物体与寻路

**网格实例化**：形状相同、只是位置和绕 Y 轴转角不同的显示节点共用一个模型。导入时把每个节点按它世界矩阵的转角（取自本地 +X）转回 0 度，再按「贴图、顶点（位置 1 毫米、法线 0.01、UV 0.1 毫米）、三角形、碰撞、碰撞类型、硬度」算指纹，指纹相同的合并成一个模型（一个 `.mdb`、一个碰撞体 `<模型>.<模型>`），每个节点各写一条 mapb 记录（位置 + rot y，旋转约定同 `docs/notes/xmorph-maps.md`），mapo 每条记录一份物件结构。所以带 100 栋相同的楼，RAB 和 MAD 里只有 1 份网格，mapb / mapo 每栋只多一条记录（约百字节）。

- 只合并「同一网格 + 只差平移和绕 Y 转角」的节点；有倾斜或缩放不同的副本各自成模型（倾斜、缩放烘进顶点）。镜像（负缩放）同理。
- `COL_` 子节点的碰撞跟着所属节点一起算指纹：副本的碰撞形状一样才合并。
- `<name>.MAPINFO.JSON` 的 `models` 每项多一个 `instances`（摆件数）。

普通和大体型原版敌人通过各自的导航文件选路。构建地图时（`map_import.py`、`make_xm_maps.py`、`mushroom_map.py`、`make_bigmap.py`）会自动调用内置的 3D Recast 分块烘焙器（`native/navbake.cpp` → `edf6cmpl.dll`），直接从世界空间完整碰撞三角网格生成多区块 Havok NavMesh：

- 自动支持**多层室内、楼梯、可通行桥面、桥下通行**以及**整体放大 / 超大尺寸地图**。
- 按角色真实世界尺寸分别预留 0.5 米 / 2.5 米半径、2 米 / 5 米净空、0.6 米 / 1.0 米最大爬阶高度与最大 45° 坡度。
- HKT 按 Tile 输出多组 `NavMeshK/GraphK` 凸多边形区块，自动劈分跨块 T-junction 并写入共享 `hkaiStreamingSet`（`meshConnections` + `a/bConnectionAabbs` + `graphConnections`），彻底解除单区 32,768 面限制；NVMD 同步写入对应的多区 `section_ids`（`0..N-1`）。
- 每个区块的闭环边、互逆内边、聚类图、6 字节压缩 BVH 与跨区连接在构建后都会经 `import_navmesh.verify()` 和 `nvmd.validate()` 读回校验。
- 需要独立重烘焙已有 `.MAC/.MAD` 或任意 `.OBJ`（含缩放参数 `--scale` 和 `--export-obj` 预览）时，可直接运行 `python tools/bake_navmesh.py`。
- 未编译 `edf6cmpl.dll` 的纯 Python 环境下，`map_import.py` 回退到旧版单区高度场生成器。


## 9. 最终导航与建筑破坏

完整安装的最后一道几何处理由 tools/rebuild_navigation.py 完成。以同名的 MAC、MAD 和 Stock 模板生成四个文件，每个地图独立记录输入指纹、配方和输出摘要。上游地图包继续拥有自己写入的文件，原版地图覆盖文件归 navigation 所有。安装中断后可复用已经完成的地图。安装器遇到其他模组改写的同名导航文件会保留文件并提示冲突。

pylib/nav_buildings.py 按 MAPB 的实际记录号关联 MAPO 主体和 MAD 碰撞。地面附近分开的桥墩保留各自的凸包，远景、挂件和悬空部分不参与楼底阻挡。pylib/nav_obstacles.py 在分区拼接前切出楼下地面，邻面按相同顶点编号分割。写出的 `NAVMESH_H` 对应世界 0（人类和引导线），`NAVMESH` 对应世界 1（大型单位）。两套文件按各自半径计算占地，HKT 和 NVMD 必须成对生成。每个楼体在 NVMD 中保留独立组，同一模型的两次摆放可以分别解除阻挡。

HKT 的 faceData 保存状态索引。普通地面使用 1，受阻的地面按 MAPB 记录号关联阻挡组。nvmd.verify_pair 核对每个面引用的状态、组、记录号及分区数量。一个状态只能引用一个阻挡组，交叠的轮廓按先命中的记录归属。整栋建筑拆除后原生事件可以解除该组，拆下一块墙不会清除整栋的状态。局部破坏、重叠处的实际可通行性由模组地面寻路重新检查碰撞。

运行时的 4 米标记格用于确定哪些路线需要复查。行走边仍按半米间距在当前高度附近检查地面、净空和水深。路径与变更区相交才放弃之前的预搜、已失败路线或缓存的下一步。详细行为见 [NPC 导航](../re/npc-navmesh-re.md)。
