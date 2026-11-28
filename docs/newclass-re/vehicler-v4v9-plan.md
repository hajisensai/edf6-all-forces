# 载具手阶段 4：V4–V9 计划与缺口

承接 [vehicler-plan.md](vehicler-plan.md)。V1–V3 的管线不变：`pylib/zw_vehicles.py` 登记 → `tools/make_zw_vehicles.py` 由原版 SGO 派生 → `tools/gen_zw_vehicles.py` 生成 `src/zw_vehicles.inc` → `tools/zw_weapons.py` 在 WEAPONS 末尾追加载具行（RELEASED `vehicler stage 4`，14 行冻结）。运行时在新模块 `vehicler gear`（`src/zw_vehicle_gear.*`，纯逻辑在 `src/zw_unlock_logic.h`、`src/zw_heat_logic.h`，单测 `tests/zw_v4v9_test.cpp`）。

| 行 | 载具 | 原版车体（类） | 耐久 | 速度 / 推力 | 后勤点 | 解锁 | 特殊 |
|---|---|---|---|---|---|---|---|
| ZW_V4_OBJ279 | 279 工程 | V505 坦克 | 2600 | 9 / 0.0125 | 40 | 中期，或缴获 | capture |
| ZW_V5_OBJ760 | 760 工程气垫 | V505 坦克 | 650 | 26 / 0.025 | 25 | 中期 | skim |
| ZW_V6_AH56 | AH-56 夏延 | V506 直升机 | 900 | 原版飞行参数 | 35 | 中期 | 首个飞行器 |
| ZW_V7_1K17 | 1K17 激光 | V510 Maser | 1100 | 8 / 0.025 | 30 | 后期 | heat |
| ZW_V8_TV8 | TV-8 核动力 | V505 坦克 | 3200 | 11 / 0.0125 | 40 | 后期 | fallout |
| ZW_V9_VZ9 | VZ-9 飞碟 | V506 直升机 | 1500 | 飞碟参数（插件改） | 40 | 最终 | saucer |

飞行车体（`FLYING`）保留原版 setup 的 params 与 flight 两段，只换炮；原版燃料武器 `v_fuel01`（`KEPT_WEAPONS`）留在炮后面。

## 解锁

- 记在武器行的 owned 位（GS+0xEB50 + row*12 的 bit0，`ported::Own`），和玩家其他武器一样跟存档走。V4–V9 的行 `acquire=False`，新存档不带；V1–V3 开局就有。
- 进度：`GrantZwProgress` 在 0xDC550 两个入口（`airstrike.cpp` Grant：读档、新游戏）和每关快照（`SnapshotZwVehicles`）各跑一次。只认 EDF6 战役（`GameContentId()==0`），读 ModeSave 通关表 clear[10 职业][512 行] 的前 147 行，任一职业 / 任一难度算通关：
  - 通关数 ×3 ≥ 147 → V4/V5/V6；×3 ≥ 2×147 → V7/V8；最后一行（146）通关 → V9。
- 通关当关：`zw_vehicle_gear.cpp` 每帧看 MissionMgr（`*(EDF+0x20B28A8)`）的 `IsRunning` `0x1F68B0` 下降沿，那一帧用 `0x1F6820`（脚本 `Mission()` 的返回值来源）读结果，CLEAR（1）就 `GrantZwProgress(gs, 本关行)`：本关那一行算作已通关（`ProgressOf` 的 `also`），新解锁的行立即 `NoteZwUnlocked`。之后 `Result_Common` 的 `ApplyResult` → `Save` 把 owned 位一起存下。
- 缴获（`zw_unlock_logic.h` `Captures` → `CaptureWay`）：废墟关 M008（EDF6 战役第 9 行，地图 `nw_Haikyo601`）开场几秒后，房主（离线本机，且本机载具手还没有 279）在出生点前方 120 / 90 / 60 m、8 个方向里找一块平整空地，放一辆**无主**的 279（目录 1017，`kZwCaptureCatalog`，各机按同一计划建，车头朝回出生点；出生点就是撤离点 = 计划的 target）。本机载具手登上过它，然后：
  - 开回撤离点 20 m 内（`kExtractRadius`）→ 立即缴获；
  - 或者它完好地撑到本关 CLEAR → 缴获。
  缴获 = 拥有该行 + `NoteZwUnlocked`。每台机器只算自己的载具手、写自己的存档。279 进本关预载集（`preload_set.cpp` `LocalNeeds` → `ZwRuinKindNow`；联机用房主的集合）。
- 联机：每人用自己的存档，叫车请求已带 `ZwUnlockedKinds`，不加新消息、不加 Receive* 链。

## V7 激光热量（驾驶员机器）

- 每帧检测玩家所乘 heat 车体：第一挂点武器的 +0xBE8 弹数下降视为在射。
- 连续射 360 帧（6 s）过热；伤害倍率 = 1 + 2×热量（挂点 +0x40 乘原值，最热 ×3）；过热时把武器 +0xE0C 冷却压在 ≥2，强制冷却约 300 帧（5 s）到 0 再可射；不射时每 240 帧冷 1。
- **未实机确认**：Weapon_VehicleMaser 与 Weapon_VehicleShoot 的 +0xBE8 / +0xE0C 偏移是否一致、Maser 是否按弹数递减（持续光束可能走别的计数）。不一致时热量永远不涨，需逆向 Maser 武器类后改读点。

## V8 核辐射区（房主 / 离线本机）

- fallout 车体 kDead 后在残骸处开一个区：半径 15 m、每 60 帧一次 `edf41c::Blast` 60 伤害、持续 1800 帧（30 s），残骸离场即止；同时最多 8 个区。
- 伤害只在房主（离线本机）判：Blast 的 owner 是残骸，残骸是登记过的载具、0 号座空着，按 EDF6Coop `docs/net-re/damage.md` §9.2 归房主判中，命中再作为事件发到各客人机器上扣血。归属不改。
- 画面（`ZonePicture`，每台机器各自生成，客人看不到插件子弹 / 插件特效，所以不靠同步）：8 个绿色 gpufx `GlowSphere`（中心一大、周围一圈六个、顶上一个，全在 15 m 半径内，`zw_heat_logic.h` `HazeAt`）叠一个 `GroundCrack` 地裂焦痕（半径 15 m、7 格、焦痕 0.5），寿命与区相同 30 s，淡入淡出；每次脉冲再闪一个 0.6 s 的亮球（`ZoneFlash`）。gpufx 没开时记一行日志，区照常判伤，只是没有画面。
- **待实机**：客人能否看到绿雾并被扣血；地裂贴在残骸下的地形上是否合适。

## 缺口（本阶段没做）

- **真模型**：六辆全是原版车体占位（为提速跳过了 Sketchfab），说明文字已标「占位模型」。之后按 `sketchfab-models.md` 找模型走统一管线换上。
- **V9 环形炮的声音**：插件发的子弹没有开火音（原版两挺机枪被压住冷却，不再开火），只剩命中音效。要补就得播原版机枪的 SE。
- **V5 离地与掠水**：只做了转弯漂移（见下节）；车体仍是坦克底盘，离地高度、过水面 / 碎石的「浮」都没做。要么换车体类，要么逆向 CarBase 的悬挂 / 水面判定再改。
- **V6 / V9 直升机交车**：已写（`zw_vehicle_dispatch.cpp` `FlyIn`）：计划不要地面路线，只要入口能落脚；送车兵坐上后 heli.cpp 自动接管飞行（HeliFrame 给 NPC 驾驶的直升机上机），`HeliFerry(hull, 停车点, land)` + `HeliKeep` 飞过来降落，落地且离停车点 15 m 内就下人、结束 ferry、交车。kBoardMs 内没飞起来（HeliPilot 关 / 直升机表满）或 kOutMs 内没落地，就等它落在地上再原地交车，不会在空中放人。旧直升机由送车兵 `HeliFerry` 飞回入口（30 m 内或玩家看不见后删除）。尚未实机验证。
- **147 行**：已核对（`tests/zw_vehicles_test.py`，有游戏时检查 Root.cpk 的离线 / 联机任务表）：两张表都是 147 行，第 146 行是 M152（终章），第 9 行是 M008（废墟关）。
- **279 缴获与当关授予**：已做（M008 废墟摆放完好 279、开回出生点或保完好到 CLEAR 即解锁；通关当帧授予进度），见 `zw_vehicle_gear.cpp`。尚未实机验证。
- **房间协议**：协议号没有加；V4–V9 的行和联机请求格式沿用现有字段，但全员必须同版本（同一张武器表），发版前要确认是否需要升协议号让旧版本拒进。
- **预载**：Vehicler 车体预载项从 58 挪到 80（原位置只留 6 格，放不下 10 格预留，挪到士兵段之后），九辆占 80–88，实机要确认 preload 集合没有越界、各车 SGO 都能 load。

## V9 飞碟飞行（每台机器，`src/zw_hover.cpp`，纯逻辑 `src/zw_hover_logic.h`）

- V9 是 506 直升机车体，飞行块由 slot 57 `0x6519A0` 每帧读（`docs/aircraft-re.md` 第 2 节）。每辆车体只改一次，在每台有这辆车的机器上都按车体自己的原值算，所以各机结果一样，不用发消息（原版直升机本来就在每台机器上回放驾驶员的摇杆）。
- 改的字段：+0x1640 最大倾角 → 3°（几乎平着飞，横移靠平移不靠侧倾）；+0x1618 垂直阻尼 → min(0.9, 原值)；+0x1610 升力和 +0x161C 质量都 ×2.5（悬停转速 gM/(60L) 不变，最大爬升 (L−gM/60)/(1−d) 变快）；+0x163C 离地旋翼倍率 → ≥3；+0x1BCC / +0x1BD0 旋翼升 / 降速率 → ≥0.004。`heli.cpp` 不写 0x1640 / 0x1618 / 0x161C / 0x163C；旋翼速率它取两者较大值；0x1610 它只在当帧按现值缩放，所以这里写的值能留住。
- 车体 setup 可能晚于派送登记：飞行块还不像直升机的值（`Sane` 不过）时每帧再看，每关只记一行「waiting」。
- **待实机**：写入时机是否被原版 setup 覆盖；爬升、悬停、横移的手感。

## V9 360° 环形炮（驾驶员机器判伤，`src/zw_ringgun.cpp`，纯逻辑与线格式 `src/zw_ringgun_logic.h`）

- 玩家驾驶时，每台机器都把原版两挺机头机枪（挂点 0 / 1）的冷却 +0xE0C 压在 ≥2，原版不再朝正前方开火；导弹（挂点 2）保持原版。NPC 驾驶时完全不管。
- 驾驶员机器：0 号座扳机 +0x2E4 ≥ 0.8 时，第一帧开火、之后每 3 帧一发；用游戏相机的视线（`CameraNow`）打地图射线（`MapRay`，没打到取 600 m 外）作目标点；炮口是机身边缘（半径 3.5 m、高 0.8 m）上目标方位角 ±12° 的两个点，所以任何方向都能打、车头不用转。子弹是 LaserBullet02（带 custom `kPlainLaser`），伤害 = 机枪武器 +0x89C × +0x788，爆炸半径取 +0x8B0，每发扣对应武器 +0xBE8 一发弹药。
- 伤害归属：`jet::PassThrough()` 时归 `OnlineAttacker(车体, localPlayer)`，否则归车体；`OnlineShotCounts` 不过时伤害为 0。
- 联机：plugin_net 频道 `zw ring gun`（magic `ZWRG`，版本 1，80 字节）：玩家引用 @8、炮口 A @40、炮口 B @52、目标 @64、爆炸半径 @76。收方核 `SenderIsPlayer`，在发送者所乘的 V9 副本上（不是 V9 就用发送者本人）重放两发，伤害 0。
- **待实机**：鼠标扳机是否也写 +0x2E4；各方向开火；联机伤害只算一次、客人看得到子弹。

## V5 气垫转弯漂移（跑这辆车体的机器，`src/zw_hover.cpp`）

- 505 坦克车体的 car step（CarBase `0x6746B5`）每帧按履带抓地写底盘刚体 [veh+0x1698] 的速度，侧向速度几乎每帧清掉。本机玩家驾驶、且这台机器跑这辆车体（`OnlineRunsHere`）时，每帧读刚体速度（Havok GetLinearVelocity `0x11B1300`），把沿车体水平右向的分量改回自己带的漂移量（保留上帧 0.95，其余取底盘给的值，限 ±40 m/s，水平速度 < 2 m/s 时不管），再 SetLinearVelocity `0x11B18F0` 写回。前后、竖直速度都是底盘自己的。姿态靠载具本身的同步传给其他机器。
- **待实机**：漂移手感，以及是否会在墙边、斜坡上把车甩飞。
