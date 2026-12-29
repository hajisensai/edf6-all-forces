# 阶段 0：插件落点盘点（spawns）

范围：`src/`（952 个文件）与 `autoturret/src/`。方法：grep 射线 / 地面辅助函数的调用点 + 逐个读相关函数。静态读代码，没开游戏、没跑测试。
标注：【已证实】= 亲自读到该行代码；【推断】= 没读到直接证据。

## 0. 总览结论

1. 插件里「决定物体落点」的代码没有统一入口。同一件事（给 x,z 找地面高度）至少有 9 种实现（§1），语义不同：有的取竖射线最上面的第一击（会取到屋顶 / 洞顶），有的取「离 y 最近的地面」（洞穴感知），有的跳过活动刚体（MapFixedRay），有的不跳。【已证实】
2. 按物理落点生成对象的只有「支援地面单位 / 开局载具 / 调试生成」三条链（support_dispatch.cpp、zw_vehicle_dispatch.cpp、debug_spawn.cpp）。喷气机 / 无人机（jet_spawn.cpp、primer.cpp、subcarrier.cpp）是「抬到离地至少 N 米」。空中支援入场、空投、导弹弹药不做地面落点。【已证实】
3. Foot() 在 support_dispatch.cpp:339 与 zw_vehicle_dispatch.cpp:274 逐字重复（参数顺序不同）；ClearGround（jet_spawn.cpp:111）与 OverGround（primer.cpp:118）逐字重复。【已证实】
4. 已知反馈：「下车掉地底」已用 exit_ground.h 修（反应式：事后检测 + 抬回）；「地面停着的飞机射导弹在地底生成」已数据层根治（hardpoint 骨骼，commit 7bb148d5）；「地底召唤飞机」按策略层修（support_policy.h，只留步兵 + 钻地车）。其余「穿地」案例（4.1 UFO 机器人尸体、4.1 地图山侧）不是落点问题。
5. exit_ground.h 的 LiftOnto 只是算术判定（「已沉入且 ≤4 m：抬到 floor+0.05」），不能直接当 GroundSnap。可复用的是 Correct「先向下射线确认下面没地板，再取最近地面」的模板，以及 Foot()（找地面 + 水 + 净空）。见 §4。

## 1. 现有「找地面」函数（落点判断的零件）

| # | 位置 | 做法 | 区别 / 风险 |
|---|---|---|---|
| G1 | src/heli.cpp:4140 MapFloorRay(a,b,hit) | 沿射线走，跳过「三角形背面」命中（map_floor.h Walk/Floor；mapNormals 要从玩家脚下学一次 LearnMapNormals，map.cpp:742） | 没学到（Normals::unknown）时等同第一击。洞顶背面可跳过【已证实 map_floor.h:11-20,64-69】 |
| G2 | src/heli.cpp:4143 MapGroundNear(x,z,y,&h,standable) | y±4000 竖射线，取「离 y 最近的」正面命中（map_floor.h Near，最多 24 次命中）；standable=true 时要求地面上方 2.5 m 无碰撞（kStandClear） | 洞穴 / 多层感知。底层 FloorHit（heli.cpp:4113-4115）用 CastRay，不是 MapFixedRay：活动刚体（层 17 的 ragdoll，map_floor.h:96-107 注释）可能被当地面。【读到代码；「实际会取到」是推断】 |
| G3 | src/heli.cpp:4038 MapRay | CastRay 默认层 kMapLayer=0x16，第一击，不分正反面、不分活动刚体 | 大多数 GroundAt 变体建在它上面 |
| G4 | src/heli.cpp:4039 MapFixedRay | 跳过活动刚体（mapfloor::Fixed） | 只有 dreadnought.cpp:187-193、map.cpp:324、runeblade_*、seat_turret.cpp:192 在用；生成链没用 |
| G5 | src/body506.cpp:334 GroundClearance(p) | 先向下 kGroundProbe，没击中则从上方 kUnderProbe 往下找（专门处理「已在地面以下」） | 飞行体用。jet_flight.cpp:97-99：地面以下向下射线看不到东西 |
| G6 | src/support_dispatch.cpp:339 Foot(x,z,level,floor,height=2) | MapGroundNear(standable) + SeaAt（水深 ≤ maxWaterDepth，unknown 拒绝）+ 地面上 0.08..height 的 MapRay 净空 | 生成链真正的「找地面」，返回 bool |
| G7 | src/zw_vehicle_dispatch.cpp:274 Foot(x,z,level,height,floor) | 与 G6 逐字相同 | 重复；另有 Clear()（:282，足迹中心 + 四角，高差 kLevelSpread=1.0，中心与玩家脚 kRise=1.5，:69-70） |
| G8 | 一族 GroundAt（第一击向下，取不到返回原 y） | blackhole.cpp:82（±400）、ultimate.cpp:341（±400）、support_warning.cpp:56（kGroundReach）、barrage.cpp:122 Top()（y+2500→y−1500）、andryusha.cpp:176（y+200→y−300）、map.cpp:307（用 G2）、playarea.cpp:35（只问有没有）、playerjet_board.inc:441（含水判断，跑道用） | 探测范围各不相同，都取第一击（屋顶 / 洞顶）；失败返回原 y = 没地面就保持原高度 |
| G9 | src/debug_spawn.cpp:380 GroundUnder(p) | y+600 → y−1500 第一击，改写 p[1] | 同 G8 |

## 2. 落点清单

### 2.1 支援（地面单位 / 载具）— 主生成链

| 位置 | 内容 | 地面判断 |
|---|---|---|
| support_dispatch.cpp:816-834（入口候选 support::GroundEntryCandidates，support_entry.h:141） | 地面支援从场地边缘 / 100-500 m 候选入口入场；入口 y 先设为 target[1]，再 Foot(entry[0],entry[2],target[1],entry[1]) | 有：G6（最近地面 + 干地 + 站得住 + 净空）；失败 nextEdge("no dry standable ground") 换下一入口，全部失败则拒绝 |
| support_dispatch.cpp:352-363 AddCrew | 载具旁真实乘员站位；逐个 Foot 且与入口高差 ≤ rise | 有（G6 + 高差限制） |
| support_dispatch.cpp:886-890 | 步兵小队 4×N 排；Foot + 与入口高差 ≤ 0.55 m | 有（G6），不平则整入口作废 |
| support_dispatch.cpp:1385-1430 SpawnDeployment（SpawnSupportVehicle:1428、SpawnSupportDrillTransport:1425、SpawnSupportSoldier） | 按计划里已定矩阵创建，不再判地面 | 无（执行层信任规划层）；联机各端用主机发的同一矩阵 |
| support_spawn.cpp、support_soldier.cpp、soldier_factory.cpp | 只创建 / 回滚 / 预载 | 无（grep 无 MapRay / Ground 命中） |
| 钻地运兵车（DrillPlan support_dispatch.cpp:208，1020，1425） | 地下步兵呼叫改由钻地车运兵；入口同样走候选 + Foot；无可驾驶入口时士兵步行进场（:812） | 同 G6；地下依赖 MapGroundNear 多层逻辑【推断】 |
| zw_vehicle_dispatch.cpp:605-616 | 开局载具并排：玩家侧向错开，Foot(side…,entry[1],1.8f,floor) 且 abs(floor-entry[1])≤kRise | 有（G7） |
| zw_vehicle_dispatch.cpp:1030-1040，Clear :282-293 | 找空地：中心 + 四角各 Foot，四角高差 ≤ 1.0 m | 有（G7，含足迹） |
| vehicler_logistics.cpp:240-255 RequestZwDeliver | 叫车目标点取玩家矩阵位置（human+kMatrix+48），之后走 BuildStart | 间接有（G7） |

### 2.2 支援（空中）与其它飞行体

| 位置 | 内容 | 地面判断 |
|---|---|---|
| support_entry.h:58-102（airstrike.cpp:654 PlanAirSupport；support_dispatch.cpp:671,725） | 空中入场点在场地边缘，y=target[1]+altitude，沿走廊取最高地形 top=max(y+altitude) | 航线净空而非落点：airstrike.cpp:168 OpenSky、:172 EntryHeight（竖射线第一击，含屋顶 / 洞顶）、:178 EntryClear（7 条射线、45 m 包络） |
| support_dispatch.cpp:696,734,784 | 机群 / 运输机以 route.from（空中）创建 | 无（空中创建） |
| 救援直升机（support_dispatch.cpp:660-668，RescueTakeoffSpots:300；support_entry.h:193 TakeoffRoute） | 优先从潜艇母舰甲板 / 起飞点起飞，否则边缘 | 起飞点要求竖直爬升柱 + 到目标的走廊 clear |
| airdrop.cpp:96-103 LetGo、airdrop_logic.h（kOverPoint=25，kBellyDrop=8） | 吊运机悬在点上空 25 m 内松钩，集装箱靠自身物理下落，触地后原版代码造车（0x5E8FDC 被监视） | 无地面判断（airdrop.cpp grep 无 MapRay）；落点 = 吊运机水平位置，地面由物理决定 |
| transport.cpp:235,511 | 空降 / 绳降 / 伞降落地判断用 GroundClearance | 只判断落没落地，不放置 |
| jet_spawn.cpp:111-116,198 ClearGround(start,clear) → Launch(:176) | 非支援的喷气机 / 无人机发射：竖射线（+600→−1500）第一击，只往上抬到 地面+clear | 有（G8 型）；只抬不压；取屋顶 |
| jet_spawn.cpp:365-390 PrepareDrone | 用主机给的精确矩阵，注释「terrain adjustment belongs to planning alone」 | 无（执行层信任规划层） |
| primer.cpp:118-129 OverGround / OnGround（:571,675 周边的 HoldOffGround） | 抬到 / 贴到离地 clear | 有（G8 型） |
| subcarrier.cpp:464-476 GroundUnder（足迹 5 点取最高）；用于 :759、:1055、:1252 | 潜艇母舰：海里取 afloat / under，浅处抬到 ground+kHullBottom+kClear | 有（5 点最高地面）；海上无地面检查 |
| jet_carrier.cpp:234,476,528 | 替身 doll 吊在母机下方，「脚不低于地面」（:72 注释） | 有（G5） |

### 2.3 下车 / 传送（改写玩家或 NPC 位置）

全仓只有这几处写位置（grep WarpHuman，Warp 在 sidecar.cpp:247）：

| 位置 | 内容 | 地面判断 |
|---|---|---|
| crew.cpp:827-844 ExitGroundTick（kExitWatchMs=1000） | 玩家下车后 1 秒内，若脚在地面下，抬到 floor+0.05 | 有：exitground::Correct(p,&MapFloorRay,&MapGroundNear,&to)。反应式、仅玩家、仅 1 s |
| sidecar.cpp:274-284 StepOff | 从边斗下来：点 = 边斗外 kStepOff、与乘员点同高，Correct 后 Warp | 有（同上） |
| sidecar.cpp:263-268 Take | 乘员入边斗：Warp(human, FramePoint) | 无（座位点，在车上） |
| dreadnought_hangar.inc:727 | 把玩家放到无畏舰桥 bridge.at（重试 kPutTries） | 无地面判断（点在甲板上） |

其余下车（NPC、原版 0x5701B0）是原版逻辑，插件只对玩家做事后修正。exit_ground.h:1-14 注释写了原版根因（向上射线取地板下表面再压低 1 m）。heli.cpp:592 kTeleport=60 只是航迹跳变检测，不是传送。

### 2.4 调试 / 测试场 / PvP 单位

| 位置 | 内容 | 地面判断 |
|---|---|---|
| debug_spawn.cpp:392-415 Where（准星 MapRay 命中点或前方 DebugSpawnDistance；PlaceSpawn） | 位置 = 准星地面点 + e.lift | s.snap && !GroundUnder(s.at) 失败则退回玩家高度 me[1]（:412）。G9 型（取屋顶 / 洞顶） |
| debug_spawn.cpp:594,614 PlanRangeEnemy / PlanPvpUnit（联机） | 目标点减 lift → GroundUnder → 再加 lift | 有，失败 refused（比 :412 严）；G9 型 |
| debug_spawn.cpp:346,368 SpawnVehicle / SpawnEnemy（原版 CreateEnemy 0x1D8900 步骤） | 按矩阵创建 | 无（执行层） |

### 2.5 4.1 / 特殊敌人 / 大型单位

| 位置 | 内容 | 地面判断 |
|---|---|---|
| edf41robo.cpp:1415-1470 Move | UfoRobo / 4.1 机器人每帧运动；GroundHit 从脚上 2 m→脚下（落地后 1 m）取地面，没有则 fall-=0.008 自由下落；死亡船体 S10 同理 | 有（每帧贴地，是物理替身）。死亡后 ragdoll 接管 → 掉穿（docs/notes/edf41-uforobo.md:117,199-200：y −21→−1451、57→−1199，未修） |
| edf41mother.cpp:1857 | 4.1 母舰「序列 C」下落到 GroundHit 或 60 s | 有 |
| edf41mother.cpp:1020 SpawnOne / 1236 SpawnParts、edf41mother401.cpp:599 SpawnOne | 在母舰本体上造部件 | 无（相对本体） |
| edf41classes.cpp:854 GroundHit | 4.1 类共用地面射线，带「跳过自己的 ragdoll」 | 4.1 类专用 |

### 2.6 地图指令 / 寻路落点（不是生成，但决定 NPC 目的地）

| 位置 | 做法 |
|---|---|
| mapcmd.cpp:1470,1477 | 点指令的编队位置 / 守点：MapGroundNear(…,standable=true)，找不到就跳过该单位 |
| mapcmd.cpp:408、npcai.cpp:473 | MapFloorRay 取指针 / 眼睛射线点 |
| npcai.cpp:4000-4012 | 行军槽位：槽位上 0.55 → 下 2 m 的 MapFloorRay（注释「不搜整条竖直地图，不选屋顶」） |
| npcai.cpp:4208、ground_navigation.cpp:51、command_net.cpp:57 | 拾取 / 导航 / 联机指令地面高度 |

### 2.7 导弹 / 子弹 / 特效落点

| 位置 | 内容 | 地面判断 |
|---|---|---|
| 喷气机武器挂点（pylib/jet_hardpoints.py、pylib/vcobjects.py HARDPOINT_FILES；commit 7bb148d5；docs/re/stores-re.md） | 枪 / 导弹 / 火箭 / 炸弹从机体骨 hp_gun / hp_store 发射；构建期保证每个炮口离停放地面 ≥ 0.2 m，否则构建失败 | 数据层根治「地面停着的飞机射导弹在地底生成」（docs/feedback/feedback-2026-10-19.md:10）。运行期没有射线 |
| jet_bay.cpp:445 | 炮艇机侧炮开火前炮口→瞄准点 MapRay，被挡且离目标 > kGunSightSlack 则不开火 | 有（开火许可，不改位置） |
| launcher.cpp:169,197 | 火箭炮落点 MapRay 取地面点 | 瞄准点贴地，不是发射点【推断：只读了命中行附近】 |
| turretcam.cpp:526,1010、andryusha.cpp:176-194、ultimate.cpp:341、blackhole.cpp:82,387、aura.cpp:292、proteus.cpp:436、barrage.cpp:122、support_warning.cpp:56-60 | 炮击 / 弹幕 / 圈 / 特效中心贴地（+0.5 m 等） | G8 型。视觉或弹着点，不是实体落点；取不到则保持原高度 |
| autoturret/src/plugin.cpp:377-386 SpawnHook | 只给刚生成的炮弹打标记（引信 / 队伍） | 不改位置，无地面判断 |
| autoturret/src/designate.cpp:135-145 | 目标可见性：调 EDF6VehicleCrew 导出的 MapRay（link::kMapRay），没有该导出就认为可见 | 视线判断，不是落点。autoturret 无任何生成 / 传送代码 |

### 2.8 运行期「兜底」型（事后修正；方案 A 层要求「不靠定时传送兜底掩盖」）

| 位置 | 做什么 |
|---|---|
| jet_flight.cpp:97-99,865-890 HoldOffGround | NPC 喷气机：下降速度截到离地 kFloorGap=1.0；在地面以下则以 ≥ kFloorClimb=80 m/s 爬升。历史：2026-10-03/04 飞机穿地 −109 / −460、doll −310 |
| crew.cpp:827-844 ExitGroundTick | 见 §2.3 |
| dreadnought.cpp:187-193 | 无畏舰按 MapFixedRay 托起（docs/plans/dreadnought-plan.md:177,205：1 cm 小盒穿地 270 m） |

## 3. 已知相关反馈（docs 里「地底 / 掉 / 地下 / 穿地」命中）

| 反馈 | 出处 | 状态 |
|---|---|---|
| 「下车后甚至可以掉到地底，可能是车停在不平的地面上斜着」（2026-10-07） | 调研时 exit_ground.h:1-2 引用、根因 :4-12（该头现已并入 src/ground_snap.h 的 Correct，注释随迁）；docs/re/boarding-re.md | 已修（反应式）。docs/reviews/2026-10-07-pr74-pr75.md:62-70 曾指出「最近表面 ≠ 穿地」P2（桥下合法下车被抬到桥面）；现 Correct() 先向下射线（exit_ground.h:38-45）回避 |
| 「在地面停着的飞机射导弹，会在地底生成」 | docs/feedback/feedback-2026-10-19.md:10 | 已修，commit 7bb148d5（数据层 hardpoint），docs/re/stores-re.md |
| 「地底也能召唤飞机支援……应该只能召唤地底的钻地战车」，拍板「只留步兵+钻地车」 | docs/feedback/feedback-2026-10-14-air.md:7,15 | 已修（support_policy.h Allowed；tools/calls.py underground）。策略层，非落点；:22 写明飞机在地下能否叫出来要实机核对 |
| 「4.1 地图 …有的山侧面不是实体可以直接进到地底，有的地方有黑块，有的地图缺少边界」 | docs/feedback/feedback-2026-10-17-edf41-maps.md:5,46,59、feedback-2026-10-17-edf41-map-hector.md:15 | 未复现，需玩家补地图 / 坐标（:59）。碰撞网格问题，非落点 |
| 4.1 UFO 机器人死亡后整只掉穿地图 | docs/notes/edf41-uforobo.md:117,199-200 | 未修（尸体 ragdoll 在层 17，地面挡不住） |
| 4.1 载具召唤后悬在半空 | docs/feedback/feedback-2026-10-19.md:9（item 5）；合并 cbe87c4d（fix/1019-edf41-vehicle-spawn） | 空中而非地下；修法我没展开读【未确认】 |
| 无畏舰略陷入地面 → 穿地形掉 270 m；飞行刚体是 1 cm 小盒 | docs/plans/dreadnought-plan.md:177,205 | 已修（射线托住） |
| 空母机腹下 3.49 m、直升机代理埋入地 1.7 m；SeatPoint 旧 y=−8.032 | docs/re/player-jet-re.md:278,358、docs/feedback/feedback-2026-10-08.md:15、docs/reviews/2026-10-08-carrier-walkup.md:37 | 已修门坐标 / 抬高 1.637 m |
| 飞机穿地 y→−109 / −460 | src/jet_flight.cpp:97-99,865-868 | 已修（HoldOffGround） |
| NPC 地下关多层找错楼层，交战位置落到下层 | docs/feedback/feedback-2026-11-21-npc-ground-nav.md:14,144 | 未解决（取离 y 最近的地面 → 多层模糊） |

docs/feedback-* 里没有更多「掉出地图」原话；以上是 grep「地底|地下|掉下|掉出|掉进|穿地|陷|under|fall」的命中。

## 4. exit_ground.h 的 LiftOnto 能否当统一 GroundSnap 的基础

### 4.1 它是什么【已证实，调研时的 exit_ground.h；现已并入 src/ground_snap.h，下列行号指旧文件】

- LiftOnto(y,floor,&to)（:29-33）：constexpr 纯算术，条件 floor!=kNoFloor && y<floor-kSunk(0.15) && floor-y<=kMostLift(4.0)；成立则 to=floor+kLift(0.05)。无状态、无游戏依赖，三条 static_assert。
- Correct(at,ray,findNear,&to)（:38-45）：先 ray(at, at−4000 m)，命中就返回 false（脚下仍有地板 = 没沉入）；没命中才 findNear(x,z,y,&floor,standable=false) 取最近地面，再 LiftOnto。调用方传 MapFloorRay / MapGroundNear（crew.cpp:840、sidecar.cpp:278）。
- 单测 / 检查：tests/crew_first_use_test.cpp、tools/sidecar_board_check.cpp（grep exitground）。

### 4.2 能作为基础的部分

- 「已沉入」的判据是向下射线是否还看得到地板（地面以下向下射线看不到东西，与 GroundClearance 注释同一事实：jet_flight.cpp:97-99、body506.cpp:334-340）。这是判断「在不在地面里」的最小可靠信号，可原样当 GroundSnap 的「是否需要修」。
- 模板化（Ray、Near 可注入），可离线测，沿用「纯函数 + 注入射线」写法可进 tools/*_check.cpp。
- 阈值（0.15 / 0.05 / 4.0）有实机依据（脚几 cm 陷入斜坡算站着；桥下 / 屋顶视为另一层，不抬）。

### 4.3 不能直接当 GroundSnap 的地方

1. 只会向上抬，不向下放：!(y<floor-kSunk) 直接 false。悬空不处理；jet_spawn、debug_spawn 的 s.at[1]=me[1] 回退、空投需要双向。
2. 对象是「已站在那里的人」：入口是脚的 y；生成点要从「提示高度 + x,z」找出地面，并判水、站得住、净空、足迹高差 —— 这些在 Foot()（G6/G7）与 Clear()，不在 exit_ground。
3. 单点：生成链需要足迹（中心 + 四角，zw_vehicle_dispatch.cpp:282）；LiftOnto 没有足迹概念。
4. kMostLift=4 m 与托底体不匹配：方案 A3 在地表下 2–5 m 放托底；托底之下仍有物体时规定只记日志；4 m 上限会让 4–5 m 的情形被吞（返回 false）。需重定上限，且不得「悄悄传送」。
5. findNear（MapGroundNear）底层是 CastRay，不跳过活动刚体（G2 / G4 差别）：层 17 的 ragdoll 可能被当地面抬上去【推断：map_floor.h:96-107 + heli.cpp:4113-4115；未复现】。
6. 多层不明确就放弃：Correct 注释「ambiguous multi-level penetration 交给原生移动代码」（exit_ground.h:35-37）；生成链不能放弃，必须选一层（目前靠 y 最近 + rise 限制）。
7. 一致性：生成链是主机规划、各端按同一矩阵创建（support_dispatch.cpp:1385 起；jet_spawn.cpp:365 注释），GroundSnap 只应在规划层调用，执行层不再二次判断，否则各端高度不一致。exit_ground 现只服务玩家和 sidecar，无此约束。

### 4.4 建议的结构（设计推断，非已证事实）

- 抽共用头 ground_snap.h（纯算术 + 注入射线，沿用 exit_ground.h 风格）：
  - Find(x,z,hintY,opts) ≈ 现 Foot()（G6/G7 合并，删一份重复），opts 含 standable / 水 / 净空高度 / 足迹；
  - Correct(at,…) ≈ 现 exitground::Correct，重定上限与「托底后仍在下」的日志策略；
  - Over(p,clear) 统一 ClearGround（jet_spawn）、OverGround/OnGround（primer）、debug_spawn 的 GroundUnder 与各 GroundAt。
- 先统一的低风险对象：Foot 重复 2 份、ClearGround/OverGround 2 份、GroundAt 6 份。
- 不应并入：GroundClearance（飞行体，要处理「在地面以下」）、edf41robo.Move（每帧运动）、HoldOffGround（运动控制）。

## 5. 未确认 / 需后续核对

- airdrop.cpp：目标点 d.target 的 y 怎么来的（规划里是否过 Foot）。只读了 LetGo 和头部注释，没追到目标构造。
- support_dispatch.cpp:831：入口 entry[1] 先赋 target[1] 作 Foot 的 level 提示。目标在高处（楼顶 / 桥）时，入口取「离 target y 最近」的地面，可能落到另一层；没有用例核。
- launcher.cpp:169,197、rounds.cpp:150、turretcam.cpp 的用途只读了命中行附近，没通读。
- 4.1 载具「召唤后悬在半空」（feedback-2026-10-19 item 5）的修法没读。
- 没逐一扫描 src/edf41*.cpp（除 mother / robo / classes）与 enemy_control_*.cpp：grep 到 CreateObject 调用只在 airdrop.cpp、jet_spawn.cpp、jet_carrier.cpp、subcarrier.cpp；4.1 / PvP 敌人走 CreateEnemy / edf41c:: 等别的名字，不保证全部列出。
- MapGroundNear 实际会不会把层 17 活动刚体当地面：代码层面成立，未复现。

## 6. 注意到但没问的异常

- src/heli.cpp（4310 行）放着全仓库通用的射线层（docs/reviews/2026-11-24-optimization-audit.md:193 已记）；GroundSnap 要用的 MapGroundNear / MapFloorRay 在里面，mapNormals 在匿名命名空间，新头文件需要把它的学习状态暴露。
- ExitGroundTick 只改玩家；NPC 下车（原版逻辑）没有对应修正，是否同样陷入未核。