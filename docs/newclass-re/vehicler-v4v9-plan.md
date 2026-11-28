# 载具手阶段 4：V4–V9 计划与缺口

承接 [vehicler-plan.md](vehicler-plan.md)。V1–V3 的管线不变：`pylib/zw_vehicles.py` 登记 → `tools/make_zw_vehicles.py` 由原版 SGO 派生 → `tools/gen_zw_vehicles.py` 生成 `src/zw_vehicles.inc` → `tools/zw_weapons.py` 在 WEAPONS 末尾追加载具行（RELEASED `vehicler stage 4`，14 行冻结）。运行时在新模块 `vehicler gear`（`src/zw_vehicle_gear.*`，纯逻辑在 `src/zw_unlock_logic.h`、`src/zw_heat_logic.h`，单测 `tests/zw_v4v9_test.cpp`）。

| 行 | 载具 | 原版车体（类） | 耐久 | 速度 / 推力 | 后勤点 | 解锁 | 特殊 |
|---|---|---|---|---|---|---|---|
| ZW_V4_OBJ279 | 279 工程 | V505 坦克 | 2600 | 9 / 0.0125 | 40 | 中期，或缴获 | capture |
| ZW_V5_OBJ760 | 760 工程气垫 | V505 坦克 | 650 | 26 / 0.025 | 25 | 中期 | — |
| ZW_V6_AH56 | AH-56 夏延 | V506 直升机 | 900 | 原版飞行参数 | 35 | 中期 | 首个飞行器 |
| ZW_V7_1K17 | 1K17 激光 | V510 Maser | 1100 | 8 / 0.025 | 30 | 后期 | heat |
| ZW_V8_TV8 | TV-8 核动力 | V505 坦克 | 3200 | 11 / 0.0125 | 40 | 后期 | fallout |
| ZW_V9_VZ9 | VZ-9 飞碟 | V506 直升机 | 1500 | 原版飞行参数 | 40 | 最终 | — |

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
- **待实机**：客人能否看到伤害结果（Blast 的同步走原版爆炸路径，应可见）；没有专门的辐射视觉效果，只有爆炸本身——缺口，需要后续补特效 / 地面贴花。

## 缺口（本阶段没做）

- **真模型**：六辆全是原版车体占位（为提速跳过了 Sketchfab），说明文字已标「占位模型」。之后按 `sketchfab-models.md` 找模型走统一管线换上。
- **V9 360° 环形炮**：现在是直升机车体加两挂机枪 + 脉冲炮，炮塔不能全向旋转；要么找带全向炮塔的车体类，要么插件侧接管瞄准。
- **V9 爬升悬停**：沿用直升机原版飞行参数，没有专门的「爬升后定高」手感调整。
- **V5 气垫漂移**：只是轻装高速的坦克车体，没有气垫的侧滑 / 涉水；需要找合适车体类或改物理参数。
- **V6 / V9 直升机交车**：已写（`zw_vehicle_dispatch.cpp` `FlyIn`）：计划不要地面路线，只要入口能落脚；送车兵坐上后 heli.cpp 自动接管飞行（HeliFrame 给 NPC 驾驶的直升机上机），`HeliFerry(hull, 停车点, land)` + `HeliKeep` 飞过来降落，落地且离停车点 15 m 内就下人、结束 ferry、交车。kBoardMs 内没飞起来（HeliPilot 关 / 直升机表满）或 kOutMs 内没落地，就等它落在地上再原地交车，不会在空中放人。旧直升机由送车兵 `HeliFerry` 飞回入口（30 m 内或玩家看不见后删除）。尚未实机验证。
- **147 行**：已核对（`tests/zw_vehicles_test.py`，有游戏时检查 Root.cpk 的离线 / 联机任务表）：两张表都是 147 行，第 146 行是 M152（终章），第 9 行是 M008（废墟关）。
- **房间协议**：协议号没有加；V4–V9 的行和联机请求格式沿用现有字段，但全员必须同版本（同一张武器表），发版前要确认是否需要升协议号让旧版本拒进。
- **预载**：Vehicler 车体预载项从 58 挪到 80（原位置只留 6 格，放不下 10 格预留，挪到士兵段之后），九辆占 80–88，实机要确认 preload 集合没有越界、各车 SGO 都能 load。
