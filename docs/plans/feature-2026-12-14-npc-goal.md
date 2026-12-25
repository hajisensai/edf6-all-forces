# NPC 自带目标（「固定 AI」，2026-12-14）

用户原话见 [feedback-2026-12-14-npc-goal-balance-sim.md](../feedback/feedback-2026-12-14-npc-goal-balance-sim.md)：「我打算给ai做一个"固定ai"」「在ai自己有目标任务（动态的）」「这个目标会在你操作npc的时候优先执行你的操作」。

即：每支友军小队（及插件驾驶的地面载具）有一个**随战况变化**的自身目标；玩家在 M 地图下的指令优先；玩家放手（STOP / 停止 = `Order::none`）后，回到自身目标。

- 纯逻辑：`src/npc_goal_logic.h`（命名空间 `npcgoal`，无游戏、无时钟，调用方传 ms）。
- 离线用例：`tests/npc_goal_logic_test.cpp`（ctest 名 `npc_goal_logic`）。
- 无画面模拟 `sim/` 实现同一套语义。**本文 §2 的规则表就是两边共同的规格**；改常量或规则时两边同改。
- 开关：ini `NpcGoals`（默认 1）。关掉后小队和载具的行为与接入前一致。
- 活动余量：ini `NpcGoalLeash`（默认 120 m，0~1000）。见 §2.1 `kLeashExtra`、§2.3 规则 3。

> **行为变化（`NpcGoals=1`，默认开）**
>
> - **自由小队**（脚本放手后、解除招募后、领导者 = 插件自己）：
>   - 原来：没有指令时拴在 `s.home` 上，`NpcLeash` 内原地打，不主动出击；
>   - 现在：主动搜剿 `kHuntRange`（200 m）内最近的敌群（边打边走），没有敌人时原地守（守点半径、守点阵型）；不在交战时会去支援 200 m 内受压的友军小队（不含跟随玩家的招募小队）；减员过多会重整。
> - **援军步兵到点**：原来是驻守命令；现在是守点目标，会在守点半径加 `NpcGoalLeash` 的范围内支援受压友军，然后回位。
> - **NPC 坦克 / 机甲**：原来只会开回岗位；现在还会在同样的范围内支援受压友军、减员后重整。
> - **招募小队**（跟随玩家）：不变。
> - 恢复原样：ini 设 `NpcGoals=0`（运行中改即生效）。

## 1. 两层目标

| 层 | 谁设 | 内容 |
|---|---|---|
| 基础目标 base | 默认值、援军呼叫、插件其它模块（`NpcSquadSetGoal`） | `follow`（跟随玩家）/ `hold`（守点）/ `advance`（依次推进 ≤8 个点）/ `escort`（护送某单位）/ `hunt`（搜剿）/ none（无基础目标的自由小队） |
| 当前目标 current | `Step` 每 `kThinkMs` 按规则表从 base + 战况选出 | `follow` / `hold` / `advance` / `escort` / `hunt` / `support`（支援受压友军）/ `regroup`（减员后重整） |

默认基础目标：

- 招募的小队（领导者 = 玩家）：`follow`。当前目标是 follow 时执行 `Order::none`，即原来的跟随行为，与接入前完全相同。
- 自由小队（领导者 = 插件自己，比如脚本放手、解除招募后）：none。
- 地面载具（CarBase、机甲）：`hold`（它原来的岗位点）。
- 援军步兵到达目的地：`hold`（目的地，半径 `kHoldRadius`）。`NpcGoals=0` 时仍按原来的驻守命令。

领导者变化（招募、解除、被脚本接管）时，基础目标重置为新领导者的默认值。玩家在地图上下 FOLLOW / RECRUIT 时，基础目标也设回 `follow`。

## 2. 规则表（`npc_goal_logic.h` 为准，sim/ 同步）

### 2.1 常量

| 名 | 值 | 含义 |
|---|---|---|
| `kThinkMs` | 1000 ms | 两次 `Step` 的最小间隔 |
| `kDwellMs` | 5000 ms | 切入或切出 hunt / support 前，当前目标至少保持这么久 |
| `kHoldRadius` | 30 m | hold / advance 点的默认半径；support 目标的半径 |
| `kHuntRange` | 200 m | 看这个范围内的敌群（从小队队长 / 载具位置算） |
| `kEngageRange` | 60 m | 有敌群的最近成员在此范围内 = 交战中（engaged） |
| `kGroupRadius` | 40 m | 敌人离某群中心这么近就并入该群；也是 hunt 目标的半径 |
| `kHuntKeep` | 1.3 | 正在追的群，只要最近距离 ≤ 最近群距离 × 1.3 就继续追 |
| `kPressureRange` | 60 m | 计算友军压力时统计的敌人范围 |
| `kSupportEnter` | 1.0 | 友军压力 ≥ 此值才会被选为支援对象 |
| `kSupportLeave` | 0.4 | 被支援的友军压力降到此值以下就不再支援 |
| `kSupportRange` | 200 m | 只支援这个距离内的友军 |
| `kSupportKeepRange` | 250 m | 正在支援的友军，在这个距离内就继续支援 |
| `kSupportStrength` | 0.6 | 自身战力比 ≥ 此值才去支援别人 |
| `kRegroupEnter` | 0.35 | 战力比低于此值时进入重整 |
| `kRegroupLeave` | 0.6 | 战力比恢复到此值时退出重整 |
| `kRegroupRange` | 400 m | 重整时向这个距离内的平静友军靠拢 |
| `kRegroupArrive` | 20 m | 到达重整点的判定距离 |
| `kRegroupRestMs` | 15000 ms | 在重整点平静地待这么久就算重整完毕：战力基准改为当前战力 |
| `kLeashExtra` | 120 m | 有锚点的 base（hold、advance、载具岗位）的活动余量：活动半径 = base 半径 + 此值（运行时取 ini `NpcGoalLeash`，即 `Context::leash`） |
| `kRetargetM` | 20 m | 同一种目标、参数相同，目标点移动不足 20 m 不算变化（不重发） |
| `kRouteMost` | 8 | advance 最多 8 个点 |
| `kGroupsMost` | 8 | 敌群最多统计 8 个 |

### 2.2 输入（Context）

- **战力** `power`：小队存活成员血量之和（`Squad::hp`）；载具用车体血量（`+0x2F8`）。
- **战力比** `Strength` = power / ref。ref 取历史最大战力：第一次取当时战力，以后战力更高（比如合并）就上调；重整完毕时改为当前战力。
- **敌群** `Groups`：在 `kHuntRange` 内取威胁（`ThreatsNear`，大型敌人权重 3，其它 1；按网格顺序最多 64 个）。按顺序处理每个威胁：
  - 若离某个已有群的中心 ≤ `kGroupRadius`，并入第一个满足条件的群；
  - 否则新建一个群；
  - 已满 8 个群时，并入最近的群。
  - 群中心按权重加权；每群记录最近成员到自己的距离 `nearest`。
- **交战** `engaged`：任一群的 `nearest` ≤ `kEngageRange`，或最近的敌人（`NearestEnemy`）在 `kEngageRange` 内。
- **友军** `friends`：其它在场友军小队（不含自己），全局表最多每 500 ms 重建一次，最多 64 支。
  - `follows`：该友军是跟随玩家的招募小队。
  - 每支的压力 `Pressure` = 其队长 `kPressureRange` 内的敌人权重和 ÷ max(存活人数, 1)，若 5 s 内有人受伤再 +0.5。

### 2.3 Pick（按顺序，先命中的生效）

**锚点** `Anchor`：hold 取其点；advance 取当前要去的点（全部走完取最后一个）。活动半径 reach = base 半径 + leash。follow、escort、hunt、none 没有锚点。

1. base = `follow` → `follow`。
2. 处于重整状态 → `regroup`。重整点 `RegroupPoint` 依次取：
   - `kRegroupRange` 内最近的平静友军（压力 < `kSupportLeave`）；
   - 否则 base 的锚点：hold 取其点，advance 取最后到达的点（还没到达过就取第一个），escort 取被护送单位；
   - 否则 home；
   - 否则原地。
   - 半径 `kRegroupArrive`。
3. base 是 **Free**（不是 follow 也不是 escort），战力比 ≥ `kSupportStrength`，且**没有出拴绳**（有锚点时，自身离锚点 ≤ reach），按以下顺序找支援对象，找到就 `support`（目标点 = 友军位置，半径 `kHoldRadius`，param = 友军 key）：
   - 当前正在支援的那支友军，只要压力仍 ≥ `kSupportLeave` 且距离 ≤ `kSupportKeepRange`，就继续支援它；
   - 否则在**未交战**时，选 `kSupportRange` 内压力 ≥ `kSupportEnter` 的友军中压力最大的；压力相同取更近的。
   - 两种候选都还要满足：
     - 有锚点时，友军离**锚点** ≤ reach；
     - 没有锚点（自由小队）时，不选 `follows` 的友军（跟随玩家的小队由玩家照看）。有锚点时，`follows` 的友军只要在 reach 内也可以支援。
4. 按 base：
   - hold → `hold` 其点；
   - advance → `advance` 到下一个点，全部走完后 `hold` 最后一个点；
   - escort 且单位存活 → `escort` 跟着单位位置。
5. base 为 hunt / none（或 escort 已失效）时：
   - 选 `nearest` 最小且 ≤ `kHuntRange` 的群；若当前正在 hunt，且原来那群（中心离当前目标点 ≤ `kGroupRadius`）的 nearest 仍 ≤ 最近群距离 × `kHuntKeep`，就继续追原来那群 → `hunt` 该群中心，半径 `kGroupRadius`；
   - 没有敌群 → `hold` home（param = `kHome`，半径 `kHoldRadius`）。

### 2.4 Step（每 `kThinkMs` 最多一次）

1. 更新 ref（见 §2.2）。
2. 重整进出：
   - 进入：base 是 Free 且战力比 < `kRegroupEnter`；
   - 退出：战力比 ≥ `kRegroupLeave`，或在重整点 `kRegroupArrive` 内、未交战、连续 `kRegroupRestMs`。后一种情况 ref 改为当前战力（「人少了但重整好了」）。退出后当帧重新 Pick。
   - base 不是 Free 时永远不进重整。
3. `Progress`：
   - advance：当前点「到达」（距离 ≤ 半径，且该点半径内没有敌群中心）或「已越过」（离下一个点比当前点离下一个点更近），就前进到下一个点。可以一次跳过多个点，从不回头。
   - escort：被护送单位消失 → base 变成 hold 在它最后的位置。
4. Pick（§2.3）。
5. 驻留：新目标与当前种类不同、两者都不是 regroup、且其中一个是 hunt / support 时，若当前目标保持不足 `kDwellMs`，本次不切换。例外：有锚点且自身离锚点 > reach（出了拴绳）时不等驻留，立即回位。
6. 闲置：新目标是 hold home 且之前不在 home 闲置 → home = 当前位置。
7. 种类不同才重新计时 `since`。种类和 param 都相同、且点移动 < `kRetargetM` 时视为没变（返回 false，不重发命令）。

### 2.5 目标 → 命令（`CommandOf`）

| 当前目标 | 执行为 |
|---|---|
| follow / none | `Order::none`（招募小队 = 跟随玩家） |
| hold / escort | `Order::guard` 该点（守点半径 `NpcGuardRadius`，阵型 `NpcGuardFormation`） |
| advance / hunt / support | `Order::attackMove` 到该点（边打边走，到达后变为守点） |
| regroup | `Order::move`（`MoveRushes`：按受伤情况决定是否冲） |

## 3. 优先级（玩家优先）

- **小队**：`Exec(q)` 决定执行哪条命令。满足以下全部条件时执行目标的命令 `goalCmd`，否则执行玩家 / 插件的命令 `q.cmd`：
  - `q.cmd` 为 `Order::none`；
  - 不在援军路线上（`routeActive`）；
  - 目标是在当前领导者下建立的。
  - 所有行为读点都已改为读 `Exec`：`OrdersOf`、`Pursue`（到达时把 move / attackMove 改成 guard，作用在实际执行的那条上）、`MoveJudged`、`Drive` 的 `PursuitOf`、`FormationMove`、`MarchRoster`、`NpcRideAlongTick`、编队菜单、`GuardingSquad`。
- 玩家下令期间 `Step` 照常运行：base 进度（advance 越过的点）和战况选择都会更新，只是不驱动小队。
- 玩家放手（STOP）后的下一帧，`GoalFrame` 发现 `goalDriving` 由假变真，按**最新**的当前目标重新下发 `goalCmd`。不会回到玩家下令前那个已经过时的点，advance 也不会走回已越过的点。
- **脚本控制**（`npc::Scripted`：script / hold / escort）、援军路线中、非本机权威、或 `NpcGoals=0` 时：目标层不驱动，`goalCmd` 和 current 清空，恢复后重新选。
- **载具**：同一条规则。
  - `p->cmd.order == none` 且不在 `commanded` / `routeArrival` 时，目标驱动；
  - 地图指令（guard / 倒车 / follow / focus）优先；
  - 释放（X / STOP → `NpcPostCommand(nullptr)`）后下一帧取最新目标；
  - `TankReturnToPost=0` 时，hold 类目标不开回岗位，support / regroup 仍然会开过去。

## 4. 数据流

- **步兵**：
  - `Think` → `SeeSquad` 每帧块里先处理领导者变化，再调 `GoalFrame`。时机在游戏线程、本帧 Fork 之后，与 §12 的并行 Decide 不交叠：Decide 通过 `mt::Remember` 存下的锚点指针读到的是 `goalCmd.at`，这个值只在 Fork 之外才写。
  - `GoalFrame` → 到期时 `GoalThink`（`ThreatsNear` / `NearestEnemy` / 友军表）→ `Step` → 目标变化时：
    - `goalCmd = CommandOf(current)`；
    - 正在驱动时调 `GoalArm`：重置攻击 / 移动的判定状态，guard 阵型取 ini，朝向从队长指向目标点。
- **援军**：`support_dispatch.cpp` 的两处到点 guard，以及 `NpcFinishSquadRoute`，在 `NpcGoals=1` 时改为 `HoldBase(目的地)`。`NpcSquadSetGoal` 被拒时（脚本小队、近期没见到、非本机权威等）记一行 `SUPPORT squad … its hold goal not set (原因)`。
- **插件接口**（`npcai.h`）：
  - `NpcSquadSetGoal(top, base, escort)`：限本机权威、非脚本小队；
  - `NpcSquadGoalOf`；
  - 供载具用的 `NpcGoalFriends` / `NpcGoalGroups`。
- **载具**：`NpcPostInput` → `PostGoal` → 目标变化时 `ArmGoal`：
  - `p->at` = 目标点；
  - 非 hold，或 hold 点在 `kGoalRouteM`（60 m）以外时，分配 `RouteState` 走路线；
  - 到达半径：hold 用 `TankPostHold`，其它用目标半径。

## 5. 地图显示

- `CommandUnit` / `CmdMark` / `SquadRow` 新增 `goal`（npcgoal::Kind）、`goalDrives`、`goalAt`。follow 不显示，它原来的跟随线照旧。
- 没有玩家指令且目标在驱动时：
  - 单位到目标点画暗色虚线箭头和虚线圈（单位已在圈内时不画）；
  - 单位标记下方写「自主：守点 / 推进 / 护送 / 搜剿 / 支援 / 重整」（EN `AUTO: …`，日 `自律：…`）；
  - 选中卡片的状态签和名册行显示同样的字。
- 有玩家指令时显示玩家指令（原有画法），目标保留在后台。
- 取消指令 / 恢复自主：已有的 STOP（停止）按钮，即 `Id::release` → `Order::none`。

## 6. 联机

- **主机权威**：目标只在单位的权威机（`IsOnlineAuthority`）上计算和驱动。客户端的小队 / 载具不跑 `GoalFrame` / `PostGoal`。
- **显示同步**：指令协议 v13 新增 `Kind::goal`，与 ways 同一套机制：
  - 字段：`units[0]` = 单位 NetId，`sequence` = 主机修订号（新的覆盖旧的），`command.param` = kind | `kGoalDrives`(0x100)，`command.at` = 目标点；
  - 其余字段为零；清除时 param 和点都为零。
  - 主机每 500 ms 从 `MapCommandQueueTick` 调 `ShareGoals` → `SyncMapCommandGoals`：变化的发出，消失的清除；成员 hello 时全部重发；客户端收到 capability 时清空。
  - 客户端：`ReadMapCommandGoal` 读取，填进 `CmdMark` / 远端 `SquadRow`。
  - 容量：主机表 `kGoalUnits`（96）≥ 地图能列出的单位数 `kMaxFormationUnits`（static_assert），而且先清除已消失的再发布新的，所以在场的单位总有位置。`PublishGoal` 不接收时返回 false，`SyncMapCommandGoals` 记日志（每 10 s 至多一行），不会静默丢弃。
- **版本**：`command_net::kVersion` 12 → 13，`kAllForcesRoomProtocol` 53 → 54。旧版本解不开新消息，房主侧拒绝它进房，不写兼容分支。

## 7. 没做 / 不能离线验证

- **直升机、战机**（`HeliCommand` / `JetCommand`）：未接入。它们自己有盘旋 / 护航 / 出击逻辑，目标层要另做「空中目标」语义（盘旋点、支援半径与高度）。
- **巴尔加（Barga）**：未接入。它的走路由原版 AI 负责，插件只做拴绳；任务脚本自带 AI 的巴尔加更不能动。
- **钢铁洪流（`tools/steel_tide.py`）的友军推进**：仍然走任务脚本的 `SetAiRoute` / `Advance()`。路线进行中算 Scripted，目标层不驱动；脚本放手后成为自由小队，由目标层接管（有敌搜剿，无敌原地守）。要让脚本直接设置推进点序列，需要新增一个脚本到插件的接口（目前插件没有脚本可调用的入口），属于脚本侧改动，未连。
- 指挥官模式下，已有存活化身的指挥官对步行小队下达守点或原地驻守时，权威端通过 `NpcSquadSetGoal` 保存驻守点。移动、集火等临时指令优先，STOP 后恢复驻守目标。关闭 NpcGoals 时沿用原指令。
- 实机效果（推进、支援、重整的时机与手感，地图虚线和文字的位置，联机客户端是否看到主机的目标）需实机验收，见下。

## 8. 实机验收清单

1. 招募小队跟随：行为与接入前一致；地图上没有「自主」字样。
2. 援军步兵到点后，地图显示「自主：守点」。附近友军小队被围（压力大）时，5 s 后显示「自主：支援」并前往；解围后 5 s 回到守点。
3. 给该小队下 G（驻守）：显示玩家指令。按 STOP：回到当前最新的自主目标，不回到下令前的点。
4. 小队减员过半后显示「自主：重整」，向平静友军靠拢；在那里平静 15 s 后恢复。
5. NPC 坦克：附近步兵小队被围时开过去支援，之后回岗位；地图下令时听玩家的，STOP 后恢复。
6. 联机：客户端地图能看到主机小队 / 坦克的「自主：…」和虚线；旧版本客户端进不了房。
7. `NpcGoals=0`：以上行为全部回到接入前。
