# 导入自制地图（glTF → EDF6）

`tools/map_import.py` 把一个 glTF 2.0 场景（`.glb` / `.gltf`）加一个 `map.json` 生成一张**新的** EDF6 地图（不顶替任何原版地图），装进 `Mods/MAP`。任务脚本按地图名引用它，任务要你自己写。方案背景见 [plan-2026-11-29-map-redesign.md](plan-2026-11-29-map-redesign.md) 层 C。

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
| `donor` | 是 | 借用哪张原版地图的**天气**（`<donor>_<天气>.MAE/.RAB`）和**寻路网格**（`<donor>.NAVMESH*`）。 |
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
| `<name>.MAC` | 地图结构：地形块 `<name小写>_ground.fmep` 放在原点，每个显示物体一个 `.mdx` 摆件；`map.rmpa` 的移动边界（move_limit）覆盖整个地面网格；`externals.sgo` 指向地形 FMB |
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

- 每个显示物体单独生成一个模型，不做实例化。重复的楼要复制网格，文件会变大。
- 寻路网格借用 donor 的，和你的地形对不上，NPC 寻路可能不正常。需要寻路的地图要选地形相近的 donor。
- 硬度只写进 MAPINFO.JSON，目前还没有运行时功能读取它（预留给地形破坏）。
- 地形每个格点只取一层材质，层与层之间是硬边。
