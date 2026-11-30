# 地面载具自定义与真实速度（2026-12-01）

用户原话（经父会话转达）：

> 地面载具（蜘蛛车，坦克和我们新加的坦克，放空车，排除x系列x系列的不算）全弄成自定义和机甲一样，分成车体，武器/炮塔这样的，按类别来，车辆是车辆的，蜘蛛车是蜘蛛车的。同时把速度改成和飞机一样的实际速度，要根据实际马力，重量，阻力等计算

## 1. 范围

- **两类，互不混用**。`pylib/ground_parts.py` 里的 `FAMILIES` 分为两类：
  - `vehicle`：原版坦克（布莱克 / 霸里亚斯 / 艾普瑟隆 / 泰坦）、尼库林格、EMC、KG6 克卜勒，以及插件新加的履带战斗车（自行榴弹炮、M163、BMPT、GDF-005、四联火神、通古斯卡、突击虎、PzH 2000、TOS-1、爱国者、天启）。
  - `crawler`：深渊爬行战车（蜘蛛车）。
- 每个请求、车体、武器、引擎只属于其中一类。规则见 `GroundCheck` / `ground_parts.check`：别类的零件直接拒绝。
- **不在范围内**：X 系列、卡车 / 轻车 / 摩托 / 拖车头、钻地车、507 救援车。
- **新增，不顶替原版**：
  - 两个新的「我召唤的」单位 `OWN_GROUND` 和 `OWN_CRAWLER`（`kPlayerVehicles`）。
  - 原版请求不改。只有玩家按自己选的「底座请求」呼叫时，才换成自定义车。

## 2. 配置：和机甲同一条管线

```
SupportVehicle_OWN_GROUND=<底座请求>,<车体>,<槽1>,<槽2>,<槽3>,<槽4>,<引擎>
SupportVehicle_OWN_GROUND=MPACK_A_WEAPON072,TITAN,RAILGUN,MG,SUB_SMOOTHBORE,SIDE_MISSILE,MB873
SupportVehicle_OWN_CRAWLER=MPACK_B_WEAPON110,-,SNIPER_CANNON,INCINERATOR,FK210,-,QSB67
```

各字段含义：

| 字段 | 含义 |
|---|---|
| 底座请求 | 要替换的原版请求。护甲（setup[0]）和等级都沿用它。只有这一个请求的呼叫会变 |
| 车体 | 模型、类、武器行、行走块。`-` = 请求自己的车体 |
| 4 个槽 | 能装什么由车体决定：`Hull.slots` 是哪几行，`Hull.accepts` 是哪些挂载类型（主炮 / 双联 / 副武器 / 侧发射器 / 臂 / 机炮） |
| 引擎 | `-` = 车体自己的引擎 |

`-` 的含义：

- 车体是请求自己的：`-` 槽保持请求原样那一行。
- 换了别的车体：`-` 槽用该车体最低请求的那一行。
- 插件车体的武器是固定的（炮口、火控、音效都是为它做的），不接受任何挂载。
- 跨车体换武器时只替换行里的武器路径，行数和形状仍是车体的。

**等级**：车体、武器、引擎的等级都不能高于底座请求。各零件的等级取携带它的原版请求里最低的那一个。

### 代码对应

| 层 | 文件 |
|---|---|
| Python 唯一数据源 | `pylib/ground_parts.py` |
| 生成 C++ 表 | `tools/gen_ground_parts.py` → `src/ground_parts.inc`（CI 跑 `--check`，也在 `tools/check.py` 里） |
| 规则 / 变体位 | `src/ground_loadout.h` |
| 载具体 / ini | `src/support_loadout.h` 的 `VehicleBody::ground`（`GROUND`，基础 `V505_TANK.SGO`）和 `crawler`（`CRAWLER`，`VEHICLE502_GROUNDROBO.SGO`） |
| 召唤替换 | `src/player_vehicle.cpp`：`IsPartsBody` 时走机甲那条 setup 替换路径，请求按 `GroundRequestOf(path, level)` 认 |
| 联机 | `src/player_vehicle_logic.h` PVEH `kVersion = 5`（旧版本拒绝），`kValueMost = 160` 装得下八项 |
| 整备界面 | `src/room_menu.h` 等，7 行：请求 / 车体 / 4 武器位 / 引擎。预览显示车体自己的文件 |
| 安装器 | `tools/support_loadout.py`：生成 `EDF6VC_LO_GROUND_/CRAWLER_<variant>.SGO`，编辑菜单是 `edit_ground` |

**变体位**（`GroundVariantBits`）：

- 请求 0-6，车体 7-11，引擎 12-16，四个武器槽 17-40（每槽 6 位）。
- 取值从 1 开始，0 表示原样。
- 标志位：bit 62 `kVariantVehicle`，bit 60 `kVariantGround`。
- 挂点载具（喷气机 / 坦克）遇到 `(bits>>60)&3` 非 0 的变体一律拒绝。

### 取舍（写给审查）

- **自定义车不带原版 stores 附加行**：
  - 自定义车从 Root.cpk 的原版请求 / 车体生成（`ground_parts.reader`），不读 Mods 里 `tools/make_stock_stores.py` 改写过的请求。
  - 所以 OWN_GROUND 车没有 stores 挂点附加的行。
  - 运行时仍把 `EDF6VC_<stem>_STORES.SGO` 认作同一辆车（`ground_detail::SameVehicle`），所以它照样享有真实速度。
- **生成的变体文件只当作战文件，不做统一菜单模型**：
  - 房间预览直接显示车体自己的文件（`src/room_preview_logic.h`）。
  - 泰坦（`VEHICLE404_BIGTANK`）的模型没有 CAS，本来也带不上菜单键。

## 3. 速度：按功率、质量、阻力算

所有常数和来源都在 `pylib/ground_parts.py`（生成进 `src/ground_parts.inc`）。算法只在一处：`src/ground_drive_logic.h`。

### 履带车（TankBase：402 / 403 / 404 / 505 / 510 / 601 / 603）

```
F(v) = min(μ m g, η P / max(|v|, 1 m/s))
a(v) = (F(v) − Crr m g cosθ − ½ ρ Cd A v²) / (γ m) − g sinθ
```

| 常数 | 值 | 来源 |
|---|---|---|
| Crr | 0.04 | Wong, *Theory of Ground Vehicles* 表 3.4（硬路面履带） |
| η | 0.75 | Wong：履带传动 0.7–0.8 |
| μ | 0.75 | Wong：橡胶垫履带 / 干燥路面 0.6–0.9 |
| γ | 1.2 | Wong：旋转质量系数 |
| Cd | 1.0 | Hucho, *Aerodynamics of Road Vehicles*（钝体） |
| ρ | 1.225 | ISA 海平面 |
| A | 宽 × 高 | 各车体原型车的资料 |

**极速**：平地上 a = 0 的点（二分法求），再受调速器限制。

- 原装引擎：调速器上限 = 原型车公布的极速（即该动力包自己的限速）。
- 换了别的引擎：上限 = max(公布极速, `TRACK_GEAR_TOP_KMH` = 72 km/h)。72 km/h 是 Leopard 2A7 公布值，作为履带行走机构的上限。

**运行时**（`src/ground_drive.cpp`，逆向见 `docs/vehicle-top-speed-re.md` §6）：

- 齿轮表（前进行 `[+0x1760]`、倒挡行 `+0x1788`）只缩放一次，缩放到物理极速。倒挡保持原版的比例。
- 每帧把当前挡位行的 k（`+0xC`）写成「这一帧刚好加速 a(v)·dt」的插值系数：`k = a·dt / |目标 − v|`。
- 坡度取车头的俯仰，所以上坡变慢。刹车按 μg 算。
- 速度来源：Havok 刚体线速度，点乘车头方向。

### 蜘蛛车（`502_GroundRobo`）

```
v_top = min(P / (COT m g), √(Fr g L))
a(v)  = min(μ g, P / (m max(v, 1))) − COT g
```

| 常数 | 值 | 来源 |
|---|---|---|
| COT | 0.2 | Gabrielli & von Kármán 1950；Tucker 1975（大型步行机的比阻） |
| Fr | 2.5 | Alexander & Jayes 1983（小跑转快跑的 Froude 数） |
| L | 4 m | 腿长（髋高）。**估计值**，按模型目测，不是资料 |

运行时：

- 原版每帧让速度 `+0x1AD0` 以固定 0.1 的比例插值到「`+0x17E8` × 摇杆」。
- 插件每帧把 `+0x17E8` 写成 `min(top, |v| + a·dt / 0.1)`，加速度因此按功率走。

### 结果（`ground_loadout_test --table`，原装引擎，平地）

| 车体 | 引擎 | 质量 | 功率 | 极速 | 起步加速度 |
|---|---|---|---|---|---|
| BLACKER（10 式） | 8VA34 | 44.0 t | 883 kW | 70 km/h | 5.80 m/s²（附着力限制） |
| VARIUS（Leopard 2A6） | MB873 | 62.3 t | 1103 kW | 68 | 5.80 |
| EPSILON（90 式） | 10ZG32 | 50.2 t | 1100 kW | 70 | 5.80 |
| TITAN（Maus） | MB509 | 188 t | 794 kW | 20 | 2.31 |
| NAEGLING（M270） | VTA903 | 25.0 t | 373 kW | 64 | 5.80 |
| EMC（2S7） | V46_1 | 46.5 t | 618 kW | 50 | 5.80 |
| KEPLER（Gepard） | MB838 | 47.5 t | 610 kW | 65 | 5.80 |
| ARTILLERY（AS-90） | VTA903T | 45 t | 492 kW | 55 | 5.80 |
| VULCAN（M163） | 6V53 | 12.3 t | 158 kW | 66.2 | 5.80 |
| STURMTIGER | HL230 | 65 t | 515 kW | 40 | 4.62 |
| CRAWLER | QSB45 | 10 t | 119 kW | 21.8 | 5.40 |

换引擎的例子（同一公式）：

| 车体 + 引擎 | 极速 |
|---|---|
| TITAN + MB873（1103 kW） | 39.8 km/h（原装 20） |
| BLACKER + VTA903（373 kW） | 54.9 km/h（原装 70） |
| NAEGLING / STURMTIGER / VULCAN + MB873 | 72 km/h（行走机构上限） |

**对比原版**：原版 505 坦克对象的 setup 是 10 m/s（36 km/h，见 `docs/vehicle-top-speed-re.md` §4）。现在按原型车资料跑 70 km/h，这正是用户要的「实际速度」。

**同样适用于 NPC 和摆放的车**：`IdentityOfFile` 认所有车体文件（含任务 / AI 副本和 stores 副本），不只玩家召唤的车。

### 估计与风险

- 腿长 4 m 是估计值。
- 没有计入液力变矩器和换挡损失，所以加速可能比真车快约 1.5 倍。表里起步加速度多数被附着力 μg 封顶在 5.8 m/s²。
- 各机计算结果相同，不需要联机同步：每台机器都从对象文件推出同样的车体和引擎。
- **尚未实机测过**。实机验收项已登记到拍板台（见 PR）。
