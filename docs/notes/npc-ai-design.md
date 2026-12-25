# NPC 自制 AI：设计与分阶段计划

> EDF.dll TimeDateStamp 0x678CCB46，地址都是 RVA。H = 指令直接读到；M = 有代码证据的推断；L = 推测，要实机确认。
> 状态：`implemented_unverified` = 编译、离线检查通过，未进游戏；`e2e_verified` = 用户实机验收过。
> 本文是这项工作的设计真相源；README 只写玩家看得到的行为与 ini。
> 逆向全部是静态分析（`tools/edfre.py` + capstone，2026-10-06），没有启动游戏、没有两机实测。

## 0. 需求清单（用户原话归纳，逐条对应到下文章节）

| 编号 | 需求 | 章节 | 阶段 |
|---|---|---|---|
| A1 | 脚本 NPC 也进入插件系统：指挥面板列表、标记、状态 | §4、§6 | P1（判据）/ P7 |
| A2 | 脚本控制期间遵守脚本或交还原版（二选一，写明理由），不破坏任务流程 | §4.3 | P1 |
| A3 | 脚本结束后转成普通自制 AI 单位，可招募可指挥；逆向「脚本控制结束」判据 | §4.2、§4.4 | P7 |
| B1 | 不进玩家枪线，开火前查友军火线 | §3.4 | P1 |
| B2 | 多武器，按距离和目标类型换 | §3.5 | P1 |
| B3 | 用武器真实射程交战 | §3.5 | P1 |
| B4 | 被围时后撤、翻滚、拉开距离 | §3.6 | P1 |
| B5 | 翻滚、侧移、找掩体、转移位置 | §3.6 | P1 |
| B6 | 上下友方载具（多人乘坐） | §7 | P6 |
| B7 | 整体更聪明、对玩家有用，不坑玩家 | §3.7 | P1 |
| B8 | 队长阵亡后选新队长或并入别的小队 | §5.3 | P3 |
| C1 | 指挥面板：已招募小队列表，跟随 / 驻守 / 前往标记点 / 自由交战 / 集中火力 | §6 | P4 |
| C2 | 随时解除招募，冷却 X 秒（ini）后才能再招募 | §5.4 | P4 |
| C3 | 命令上车、下车 | §7 | P6 |
| C4 | Q 标记敌人，NPC 优先打（目标在攻击范围 + 移动范围内） | §6.3 | P5 |
| D | NPC 泰坦 / 坦克被后坐力推开后自己开回驻守点或出生点（后坐力本身归 fix/npc-tank-recoil） | §8 | P2 |
| 硬约束 | 每项写清在哪端算、怎么同步；ini 总开关 `CustomNpcAi` 关掉即原版；各功能各自开关 | §2、§9 | 全部 |

## 1. 现有结构与复用

- 车辆侧的每帧层是 `crew.cpp` 的 slot 55 输入钩（`InputHook`），原版输入之前有「前置步骤」（`DrillInput` / `EmcInput`），之后有 `HeliStep` / `GroundStep` 等。D 的回位驾驶放在前置步骤里（§8）。
- 飞机、直升机、深渊爬行者的自制 AI（`heli.cpp`、`jet*.cpp`、`ground.cpp`）各自持表、各自接地图指令。地图指挥（`mapcmd.cpp` / `mapcmd_logic.h`，分支 feat/map-command-npcs，已合进本分支）是唯一的指挥入口：选择、框选、指令分发都在那里。**指挥面板（C）是给它加一类单位（步兵小队）和几条指令，不另写第二套**（§6）。
- 可复用的工具：`VisitEnemiesOf`（敌人锁定点遍历）、`MapRay`（地图射线）、`NearLine` / `FriendInLine`（火线）、`CameraRay`（玩家视线）、`InSession`、`PlayerHuman`、`SeeFrame`。
- 纯决策都放进 `src/npc_logic.h`（无游戏、无 Windows），由 `tools/npc_ai_check.cpp` 离线检查（CTest），与 `mapcmd_logic.h` / `map_cmd_check` 同一模式。游戏侧是新文件 `src/npcai.cpp`。

## 2. 联机原则（每个功能的「在哪端算、怎么同步」汇总在 §9）

1. **步兵 AI 在原版 AI 跑的那一端算。**原版第 7 槽 Think 对远端副本（`h+0x128 & 1`）不写意图块，远端由第 54 槽 `0x595F50` 把复制来的 `+0x1E00/+0x1E10` 写进 `d50/d60`（M）。插件只改「本机拥有」的士兵的意图块，等于替换原版 AI 的输出；它沿原版士兵的复制通道走到其他机器，不需要新协议。
2. **小队关系的写入走原版带同步的路径。**`SetFollow 0x54EC50` 之后调士兵 vslot 39 `0x59C3D0`：客机发消息 13 请求、房主执行并广播消息 12（H）。插件只在**房主**做小队重组（§5.3），避免客机和房主各自重组。
3. **插件自有的指令状态（驻守点、冷却、标记、上车命令）没有跨机通道**：原版没有给插件留消息，插件之间也没有同步协议。所以这类功能和现有地图指挥一样**只在单机启用**，联机时面板显示 `OFFLINE ONLY`。`+0x540`（可招募）不复制（H），解除招募若只在一台机器清，会被另一台的玩家招回去——这是联机不开放解除招募的直接原因。
4. **车辆回位只在房主算**（`0x784210`）：RideAi 的 `DummyVehicleRider` 没有网络身份，每台机器都自认是 0 号座权威（docs/re/online-re.md §3.4），插件不再增加分叉，只在房主写摇杆。

## 3. 步兵自制 AI（B）

### 3.1 原版 AI 的结构（RE，H 除注明）

- 没有独立 AI 类。AI 是嵌在人物里的状态机 `StateMachine::Agent<SoldierBase>`（`h+0x1BF0`，vtable `0x17D2480`），三个状态都是 SoldierBase 虚函数：89 `0x590710` 守点、90 `0x590280` 跟随、91 `0x58FF70` 交战（HeavyArmor 91 是 `0x566290`）。
- 每帧入口是 vtable **第 7 槽 Think**：AssultSoldier（`0x17CDF28`）、Engineer（`0x17CF100`）= `0x596B50`；HeavyArmor（`0x17CF5B8`）= `0x567080`（先调 `0x596B50`）；PaleWing（`0x17D0FF8`）= `0x580460`（`jmp 0x596B50`）。签名 `void Think(Human* h, const float* dt)`。
- Think 开头 `0x596BAE` 调 `0x56D300(h+0xD50)` **清空意图块**，再跑状态机写意图块。玩家也写同一块（`0x570650`）。随后第 4 槽 `0x572DF0` 消费移动与视角（`0x573B72` → `0x56D350`），第 5 槽 `0x59ABB0` 消费按键。第 4 槽对 `h+0x1A & 8`（在 AI 列表里）的非玩家**不再清块**（M：原版 AI 能工作就说明它们都有这一位）。

意图块（`h+0xD50..+0xD84`）：

| 偏移 | 含义 |
|---|---|
| +0xD50 vec4 | 移动，局部 (x, 0, z, 1)。世界方向 = x·(cosψ,0,−sinψ) + z·(sinψ,0,cosψ)，ψ = `h+0x1244` |
| +0xD60 vec4 | 视角增量 (Δpitch, Δyaw, 0, 1)，rad。`h+0x1230 += d60`，`h+0x1240`（pitch，负 = 向上）/`h+0x1244`（yaw）平滑跟上 |
| +0xD70 / +0xD71 | 第 0 / 1 个 WeaponSet 扳机（按住） |
| +0xD74 / +0xD81 | 下一把 / 上一把武器 |
| +0xD75 | 换弹 |
| +0xD72 / +0xD73 | 第 0 / 1 个 WeaponSet 的副功能键（按下）：做什么由那只手武器的 `SecondaryFire_Type` 定（剑兵 5 = 冲刺、4 = 推进跳、6 = 盾，换算见 [npc-mobility-re.md](../re/npc-mobility-re.md) §4）；掩码 `+0x158C` bit 8 / 9 |
| +0xD76 / +0xD77 | 跳 / 回避：按下 / 按住 |
| +0xD7B / +0xD7C | 冲刺 / 推进键：按下 / 按住（飞翼冲刺只读按下，`0x580B06`；原版 AI 从不写；掩码 bit 10）（[npc-mobility-re.md](../re/npc-mobility-re.md) §3） |
| +0xD82..+0xD84 | 直接选第 0..2 把（M：对应 `h+0x1950` 武器数组的前三项） |

- 原版看向目标的写法（`0x5A2B50` MoveAndLook，`0x5A2FFB`）：`0x4E100(out, dir)` 给出 out[0] = −atan2(dy, 水平距离)（pitch）、out[1] = atan2(dx, dz)（yaw），`d60 = wrap(out[0] − h+0x1240) × 增益`、`d64 = wrap(out[1] − h+0x1244) × 增益`。插件按同一公式写（`npc_logic.h` `AimDelta`），符号不用学习。
- 目标：每 60–119 帧（`h+0x1CE0`）`EnumConflictObject` 选最近的已交战敌人，**不限距离、不看视线**；存 weak `h+0x1CD0/+0x1CD8`，赋值 `0x58EB40(&h+0x1CD0, &{obj, ctrl})`。
- **原版交战距离 = max(25, 0.5 × 真实射程)**（`0x590201..0x59024C`，常量 `0x1C36990`=0.5、`0x17A099C`=25），朝向点积 > 0.8 才开火。真实射程 `weapon+0x224` = AmmoAlive × AmmoSpeed（`0x68DB1B`）。这就是「射程太短」（B3）的根因。
- **原版不换武器**（Ranger / Fencer / Air Raider 的 AI 从不写 d74/d81/d82；PaleWing 自己的状态机会，M）——「全程一把枪」（B2）的根因。
- **原版没有友军火线检查**：唯一的门是 `h+0x1CEC` 地图视线（layer 22，只打地图）——「挡枪线、打玩家」（B1）的根因。
- 翻滚：第 65/66 槽收到 d76 且 |d50.x| > 0.35（常量 `0x1790138`）、`h+0x158C & 0x800` 时进侧翻（Ranger `0x552B10`）。Wing Diver / Fencer 的第 68 槽是跳跃 / 推进（M）。原版 AI 只在寻路要求跳时置 d76——「不会翻滚」（B5）的根因。飞翼冲刺（d7B）和剑兵冲刺 / 推进跳（d72+k）见 [npc-mobility-re.md](../re/npc-mobility-re.md)。

### 3.2 接管点

- **包裹第 7 槽**（四个士兵 vtable）。`EnsureInputs` 时安装（所有插件都已加载，链在别人之后），槽里不是预期函数就链上去并记日志。
- **原版之前**（pre）：队长阵亡时的继任 / 并队（§5.3），必须赶在原版那段解散代码之前。目标（含标记、集中火力）不改写原版的 `h+0x1CD0`，由 post 的瞄准 / 扳机 / 移动直接体现（§6.3）。
- **原版之后**（post）：改写意图块。移动、视角、扳机、换枪、翻滚。原版刚写完、第 4/5 槽还没消费，所以插件的值与原版 AI 自己的输出寿命完全一样。
- 条件：`CustomNpcAi=1`、非玩家（`+0x340 == 0`）、活着（`+0x2E8 == 0`）、本机拥有（`!(+0x128 & 1)`）、`h+0x1A & 8`（否则第 4 槽会清块，插件不写并记一次日志）、不在载具上（`+0x1550` 空）、队伍与本机玩家友好。
- 关掉 `CustomNpcAi`：钩子只转发原版，不读不写。

### 3.3 每帧决策（`npcai.cpp` Decide，纯函数在 `npc_logic.h`）

```
anchor  = 命令点（驻守 / 前往）| 招募它的那位玩家（已招募；联机时可能是另一台机器的玩家，见 §9）| 原版队长（脚本或 NPC 队长）| 自身原地（自由）
threats = 每帧快照：本机玩家队伍的敌人锁定点（VisitEnemiesOf）
friends = 每帧快照：玩家 + 友军士兵 + 友军载具（队伍遍历 0x5E11D0）
1. 脚本控制（§4.2 判据）→ 只做 §3.4 的火线否决与 §3.5 的换枪，移动 / 目标全交原版
2. 低血（HP < NpcRetreatHp）→ 退到玩家身后（玩家视线反方向 NpcFollowBack 米），不前压
3. 被围（CrowdResponse）→ 后撤 / 侧移 / 翻滚，优先于其他移动
4. 在玩家枪线里（LaneEscape）→ 横移出线
5. 有目标 → 换枪（PickArm）、看向目标（AimDelta）、在战位上打（CombatSpot，离 anchor 不超过 NpcLeash）
6. 其余 → 保留原版移动（跟随队形）
扳机：武器就绪、在真实射程内、瞄准误差小于锥角、地图视线通、ShotClear（友军与玩家不在弹道和爆炸半径里）
```

两份快照取完后（Gather 的遍历收尾 IndexWorld，写在 `__finally` 里：遍历中途 SEH 出错时网格也按本帧已遍历到的列表建，不会留着上一帧的网格对新列表）各按地面坐标分格（`src/npc_grid.h`，格边 16 米，主体散得太开时自动加大，格数不超过点数约 4 倍）。格子只覆盖主体：两轴各取 1/64 与 63/64 分位数，外扩四分之一跨度加两格；主体之外的少数离群点（以及超过 1e6 米的点）单独放一个列表、每次询问都线性检查，一个远点不再让全部格子变粗，也不让选目标退回扫描。选目标从眼睛所在格起一圈圈往外找、剩下的格不可能更近就停；被围（前 64 个威胁用部分选择取下标最小的 64 个，不整体排序）、友军近目标、弹道友军（含背包武器的抛射弧：弧的地面投影就是眼睛到目标的线段）、最近威胁、目标周围群数都只查附近的格。答案与逐个扫描完全相同（同分取下标小的，与扫描「先到先得」一致；坐标非有限的点每次都查，选目标遇到这种点直接退回扫描），`tools/npc_grid_check.cpp` 用几千个随机点逐项比对网格本身，`tools/npc_core_check.cpp` 在 12 场随机战场上逐项比对 npcai.cpp 实际的包装（持有目标行、frObject≠自己、半径拼法、躲避权重、背包 ArcClear）与原暴力写法。起因：stress:100（2132 名士兵 × 1569 只敌人）这些逐个扫描每帧约 22 ms，随士兵数 × 敌人数增长。

`edf::Readable` 的页缓存仍按 tick（GetTickCount64，约 16 ms）失效，没有改成按游戏帧（2026-11-08 评估）：缓存窗口不能比 tick 更长（一页在窗口内被游戏释放就会按旧答案去读），而「帧与 tick 取较短者」在 stress 下（一帧约 8 个 tick）与现在完全相同、60 fps 下帧边与 tick 边都会结束窗口、反而可能多失效，省不下任何询问；要省只能加长窗口，即降低安全性。`common/memory.cpp` 又是两个插件、任意线程共用的，不宜塞进游戏线程的帧概念。所以改在调用处少问：同批对象先 `PrefetchReadable`，Think 自己的对象（游戏正在调用它的 Think，必然存活）用 `IsAnyPlayerSelf` 直接读、不问 Readable。

调用处少问的第二轮（2026-11-08，stress:100 采样：Readable 8.5 ms/帧，按直接调用者 HideWalkUp→IsAnyPlayer 30 样本、ArmsOf 28、FriendVisit→IsSoldierClass 18、PromptHook→IsJet→BodyMark 14，另有 ArmsOf 的 PrefetchReadable 19；PERF MEM 每帧约 8.7 万次询问、1.05 万次工作集调用 5.7 ms）。原则：游戏亲手交来的活对象不再问，其它指针照问，但能并成一次调用的并起来。
- `HideWalkUp` 的 `h` 是 ThinkHook 正被调用 Think 的对象：改 `IsAnyPlayerSelf`。
- `Gather` 的 `FriendVisit` 拿到的是游戏 TeamManager 队伍遍历（0x5E11D0，遍历自己的成员红黑树）交来的成员，上一行已直接读 `+0x2E8`：类判断用 `IsSoldierClassLive`（直接读 vtable）。乘骑提示 `PromptHook` 的 `object` 同样来自这个遍历、原版访问者刚对它做过 dynamic_cast：vtable 直接读，`ClassOfVtable` 判载具类，`IsJet`（要问 Readable 读 506 的标记）只对 506 vtable 问。
- `ArmsOf`：原来一名士兵 4 次工作集调用（列表、武器批、WeaponSet、set 的 entry 各一次），改为 `edf::PrefetchReadableSpans` 两次（列表 + 两组 set；武器 + entry）。实测单次调用固定开销约 0.23 µs、每页约 0.2 µs。之后各处 Readable 的答案不变，只是都在缓存里找到。
- `MoveTo`：路线预算把本帧排在「上一帧第一个被拒者」之前的调用者直接返回 pending（`GroundNavigate` 的轮转），而它两端的落地射线（`RouteStart`，1.6 ms/帧）此时根本不会被用到。先问 `GroundNavigateDeferred`（与调用共用同一个帧轮转函数、同样推进轮转状态），轮不到就直接 Stand，不再射线。
- 地面 A* 按格坐标对已发现节点做固定容量哈希索引。每条可走边只检查同桶节点，同格多层仍按高度差严格小于 0.25 米、按插入顺序命中。搜下一段时重置索引，已铺好的路线继续走。桶链利用节点末尾已有的对齐空间，士兵和支援的每个搜索状态分别增加 1 KiB 和 2 KiB 桶头。节点优先级、开放边查询和每帧预算保持原有规则。

### 3.4 枪线（B1）

- 玩家枪线 = 从玩家眼睛沿镜头中心（`CameraRay`）到第一处地图命中或 `NpcLaneLength` 米，宽 `NpcLaneWidth` 米（`npc_logic.h` `Lane`）。NPC 在线内就沿垂直方向往自己所在一侧横移出去（`LaneEscape`），战位也取在玩家两侧 `NpcFlankDeg` 度、不取在玩家与目标之间（`CombatSpot`）。
- 开火前 `ShotClear`：弹道线段离任何友军（含玩家）不到「对方半径 + 散布」就不开；爆炸武器的落点离友军不到 1.25 × 爆炸半径（`weapon+0x8B0`，H）也不开。这同时盖住「隔着玩家开火」和「近身用火箭炸到自己人」。
- 脚本单位也做这一步（只会让它少开枪，不会让它多开枪，不影响脚本）。

### 3.5 武器与射程（B2、B3）

- 武器表 `h+0x1950`（指针数组）/ `h+0x1960`（数量）；每把：射程 `+0x224`、伤害 `+0x89C`、爆炸半径 `+0x8B0`、锁定类型 `+0x6B0`（1 = 追踪）、弹数 `+0xBE8`（M：与载具武器同一基类）。
- `PickArm` 按目标距离与类型打分（追踪 / 对空打飞行目标、爆炸打大目标与成群小怪、近距高 DPS），自身爆炸半径内的距离不用爆炸武器，友军靠近目标时不用爆炸武器；现用武器不差于最佳 25% 就不换（防抖）。
- 换枪写 d82+i（M）。下一帧核对当前武器（WeaponSet `h+0x1970` 第 0 组 `+0x40` 解两次指针）是否就是选中的那把；连续 30 帧不一致就**对这名士兵关闭换枪并记日志**（RE 的 M 项被证伪时停用，而不是重试）。
- 交战距离 = `NpcEngageShare` × 最长真实射程（`EngageRange`），代替原版的 max(25, 0.5 × 射程)。
- 背包位武器（2026-10-18，`docs/re/npc-backpack-re.md`）：副武器槽（`h+0x19F8`）里的武器不在任何 WeaponSet，`ArmsOf` 不把它算进
  可选武器；由 `Backpack`（`npc_backpack.h`）在主武器瞄准之后判断投掷 / 挥砍，经原版背包使用（`npc_backpack.cpp`）出手（`NpcBackpack`）。

### 3.6 机动（B4、B5）

- `CrowdResponse`：`NpcDangerRange` 米内的敌人按距离加权施压；压力 ≥ `NpcCrowd` 或有敌人进 `NpcGrabRange` → 后撤（加权反方向）；进抓取距离且翻滚冷却好 → 翻滚（d76 一帧 + |d50.x| ≥ 0.6）；只有一只正面冲来 → 横移让开。翻滚只给 Ranger / Air Raider（第 68 槽是侧翻）。Wing Diver 被逼后撤时按原版冲刺（d7B）冲出去，能量或冷却不够就照常后撤（`NpcWingDash=0` 时才保留旧的 d76 起跳脱离）；Fencer 有冲刺手时朝后撤方向冲一次（冷却 `NpcRollSec`），没有就只后撤。
- 机动（`Mobility`，`src/npc_mobility.h`，[npc-mobility-re.md](../re/npc-mobility-re.md)）：飞翼在能量预算内冲向远处的目标点 / 追上队伍；剑兵按配装判定冲刺 / 推进跳，按距离、高差、前方障碍、卡住、剩余次数选冲跳 / 只冲 / 只跳 / 不动。
- 掩体：低血后撤时在玩家身后半圆上取几个候选点，选从最近威胁看过去被地图挡住（`MapRay` 命中）的那个；都不挡就取正后方。
- 转移位置：战位每 `NpcRepositionSec` 秒（或战位离开视线）重新选。

### 3.7 「对玩家有用」（B7）

- 射程翻倍（真实射程）+ 换枪 + 不挡枪线，是主要收益。
- 跟随时战位在玩家两侧、不跑到玩家前面挡路；低血自己退到玩家身后，不需要玩家去捡血箱「救」它。
- 未做（需要另一块逆向，列为后续）：NPC 自己拾取回血箱；工程兵类支援技能。

## 4. 脚本 NPC（A）

### 4.1 相关字段（RE，H 除注明）

- 路线：`obj+0x4A8/+0x4B0` = `AiRouteExplorerBase` shared_ptr，**士兵、载具、敌人偏移相同**。四种 explorer：Simple `0x17D6A08`（SetAiRoute）、Navigation `0x17D6940`（SetAiRouteNavigate，护送 / 引导：跑太前面会把速度倍率降到 0 等玩家）、Mesh `0x17D68F8`、Escape `0x17D1F58`。基类 AI `0x54A000` 每帧：清 `+0x4D0` → explorer slot 3 写下一点 `+0x4C0` / `+0x4D0` → `explorer+0x2C`（走完）就 `0x5478C0` 清空 `+0x4A8` → `+0x380 & 0x800000` 时删除对象。
- 分支选择看车身 / 人物前向（Simple `0x5CF710`：取与前向点积最大的连接点）。
- 脚本等「走完」：`IsAiMoveEnd 0x1C0B10`、`WaitAiMoveEnd 0x1C41B0`、`Factor_AiMoveEnd`（检查 `0x1FAD90`）、`Factor_AiMoveEndOrDie`（`0x1FAFC0`）——**都只看 `+0x4A8 == 0`**。
- 小队：`+0x548` 队长（裸指针）、`+0x550` 跟随者链表、`+0x540` 可自动入队；`+0x380` bit15 FixAiPosition、bit16 FixAiDirection、bit19 遇敌取消路线、bit23 走完删除、bit26 ChaseLeader；`+0x4E0` 朝向令剩余帧。**所有 SetAiRoute 类函数在 `+0x548 != 0` 时什么都不做**（`0x1C492C` 等）。
- 原版**没有**「释放单位」的脚本函数；结束控制只有：路线走完、`CancelAiRoute`、`Unfollow`（清 `+0x548` 且 `+0x540 = 0`）、`FixAiPosition(false)`、`ClearAiObjectDirection`。
- 原版看门狗（H）：有路线时目标点 60 s 不靠近 2 m（且速度倍率 ≥ 0.5），**士兵被瞬移到当前路点**（`0x597549..`），**坦克自毁**（`0x661220` → `0x6329B0`）。
- 插件在 CarBase AI 的 `0x66155C` 检查座位。有玩家或存活的实体士兵乘坐时，继续把脚本的下一路点写入 `+0x25E0` 供导航使用，跳过路线超时销毁及其联机消息。空车和只有原版虚拟乘员的车沿用原版判定。`real_driver_native_test` 用同一辆车对照执行支持版 DLL 的超时分支，并验证换路点和清空座位后的处理。
- 第 63 关 `RM034A` 将六辆泰坦分别送往六个首路点。对照 2026-12-02 15:51 那局的 5 秒坐标采样和原版 RMPA，五辆车从最后一次有效接近路点到最后一次出现相隔 60.2 秒，另一辆相隔 55.2 秒并在下一次采样前消失。最后记录的车身海拔为 23–26 米。
- 2026-12-03 修后在同关 HARDEST 记录六辆 NPC 泰坦 155 秒。三辆最后一次有效接近路点距样本末尾已达 60–66 秒，六辆均在场，五辆正常受到战斗伤害。观察结束时六辆车全部由 NPC 搭乘。

### 4.2 判据（`npc_logic.h` `ScriptState`）

```
scripted(obj) = obj+0x4A8 != 0                       // 自己有路线（H）
             || 根队长（沿 +0x548 走到顶）不是玩家且有 +0x4A8   // 脚本经由 NPC 队长控制（H）
             || obj+0x380 & 0x8000                     // FixAiPosition（H）
             || obj+0x4E0 > 0                          // 朝向令（H）
recruited(obj) = 根队长是本机玩家（H）
script ended   = 上一帧 scripted、这一帧不是（判据 A 的「路线清空」即原版 WaitAiMoveEnd 的条件，H）
```

载具用同一个 `+0x4A8` 判据；另外「0 号座是 DummyVehicleRider 且不是插件 AutoCrew 放的」= 脚本 RideAi 的车（`crew.cpp` `crewedAt`）。

### 4.3 脚本控制期间：移动交还原版（二选一的选择与理由）

选「**交还原版**」，插件只做两件不改变脚本走向的事：火线否决（只会少开火）和换枪。理由（全部来自 §4.1 的 H 结论）：

1. 路线事件只认 `+0x4A8 == 0`，而 `+0x4A8` 只有「依次到达每个路点的到达半径」才会清。插件只要把单位带离路线，`WaitAiMoveEnd` 就永远不返回，**任务卡死**；开到终点区域也没用。
2. 路线分支按单位前向选，插件转向会改走另一条分支。
3. Navigation 路线（护送）按玩家进度把速度降到 0 等玩家；插件若照搬就是重写原版，若不照搬就破坏护送节奏。
4. 原版看门狗会反过来惩罚插件：偏离 60 s，士兵被瞬移、**坦克被原版打死**。
5. 区域类事件（`EventFactor_ObjectAreaCheck`）按位置判，原版自己走就能触发；带 `+0x380 & 0x800000` 的单位走完会被删除，插件接管会改变它消失的时机。

「插件严格按路线执行」等于逐条复刻 explorer、Navigation 速度门与看门狗，收益为零、风险是卡关，所以不选。

### 4.4 脚本结束后转成普通单位（A3，P7）

- 每帧按小队顶端士兵读一次「脚本占用」= 自己有路线、或 NPC 根队长有路线、或 FixAiPosition（只有朝向令不算：脚本让单位转个身不等于接管过它）。占用由真变假（路线走完、`CancelAiRoute`、`Unfollow`、Fix 解除）并保持 `ScriptNpcSettleSec` 秒 → 该小队转成普通自制 AI 单位：移动交给插件、出现在面板里可下令（`npc::ScriptWatch`，只释放一次）。
- 可招募：`+0x540` 是脚本的意图（`CreateFriendSquad` 的参数 / `SetAiAutoFollow` / `Unfollow` 会清 0）。脚本结束后，ini `ScriptNpcRecruit=1` 时插件把这支小队的 `+0x540` 置 1，玩家可在面板招募（`VanillaRecruit=1` 时走近即按原版方式入队）；`=0` 时保持脚本给的值。
- 风险（写明）：脚本日后若再对这支小队 `SetAiRoute`，而它已被玩家招募（`+0x548 != 0`），原版函数什么都不做；之后等待「走完」的脚本会立即通过（`+0x4A8 == 0`），但等「到达区域」的脚本会等不到。所以 `ScriptNpcRecruit` 默认 1（用户要求），但只对**判据曾为真、现在为假超过 `ScriptNpcSettleSec` 秒**的单位放开，避免脚本两条指令之间的空档被误判为结束。
- 列表与标记（A1）：脚本单位也进面板，状态列显示 `SCRIPT`（路线中）/ `HOLD`（Fix）/ `ESCORT`（Navigation explorer）/ `FREE` / `SQUAD` / `RECRUITED`；地图上用同一套小队图标，脚本单位灰色、不可选中下令。

## 5. 小队（B8、C2）

### 5.1 数据结构（RE，H）

- 原版没有 Squad 类：小队 = `+0x548` 队长 / `+0x550` 跟随者链表（节点 `[0]next [8]prev [0x10]obj`，`+0x558` size）组成的树。招募 = NPC 队长的 `+0x548` 被写成玩家，由 SoldierBase Think 自动完成：没有队长且 `+0x540 != 0` 时找 10 m 内的本机玩家（`SearchNearPlayer` `0x598D10`）→ `SetFollow(npc, player, false)` + vslot 39 同步。
- 原生函数：`SetFollow 0x54EC50(self, leader, keepOffset)`、`Unfollow 0x54DD40`、`ReleaseAllFollowers 0x54DC60`、`CancelRoute 0x5478C0`、同步 vslot 39 `0x59C3D0(self, leader, keepOffset)`。
- 插件的小队表（`npcai.cpp` `Squad`）不另存成员关系，每帧从原版的树读：小队 id = 根 NPC 队长的对象地址 + 控制块（`ObjRef`），状态 = §4.4 的分类。

### 5.2 招募

面板的「招募」/「跟随」：对选中的自由小队调 `SetFollow(队长, 玩家)` + vslot 39，等价于原版招募。

原版的「走近 10 m 自动入队」（率领）**默认关闭**（`VanillaRecruit=0`；2026-10-11 用户：「删了原版的率领npc机制。和指挥跟随重复了感觉」）：
- 原版只有一道门：士兵 Think `0x596B50` 里 `0x596BD8` 取 `dl = (+0x548 == 0) ? +0x540 : 0`，`0x596E5F` `test dl,dl; je 0x59717D` 跳过整段（遍历队伍 → `0x598D10` 10 m 内本机玩家 → `0x596FF7` `SetFollow` → `0x597009` vslot 39）。
- 插件在 `ThinkHook` 里、调原版 Think **之前**把没有队长的非玩家士兵的 `+0x540` 清 0，原版 Think 返回后立即放回原值（`HideWalkUp`）。不改代码字节、不改距离常量（`0x1765A44` 被 913 处共用），`+0x540` 在 Think 之外保持脚本给的值，所以解除招募 / 冷却 / `ScriptNpcRecruit` / 关掉 AI 时的归还逻辑都不用改；`0x59B4CF`（vslot 5）读到的也仍是原值。
- 只在 `CustomNpcAi=1` 且 `SetFollow` 签名核对通过时生效：否则面板不能招募，原版率领是唯一入口，保留。
- 任务里等玩家去率领的小队（例如 `FixAiPosition` 待命 = HOLD）原版能走近带走，面板却因「脚本控制」拒绝一切指令。为不让这类任务卡住：`NativeJoinable`（没有队长且 `+0x540 != 0`，即原版会放行的条件）的脚本小队在面板上不置灰，只接受「招募」/「跟随」（`CommandUnit::joinOnly`，执行入口同样只放行这两个指令），其余指令仍回 `scripted`。入队后它的脚本状态和原版走近入队后一样。
- 联机：走近入队发生在运行该士兵 Think 的机器上。2026-10-20 起 `VanillaRecruit` 以**房主**为准（`src/host_settings.h`：每个成员经 EDF6Coop 成员属性 `EDF6X_AF_ROOM` 发布自己的值与版本摘要，客机用房主的值；房主是旧版、没发布时客机用本机 ini 并在房间菜单里说明）。顺带消除了 §2.3 的「`+0x540` 不复制，一台机器解除、另一台走近又招回」。
- `VanillaRecruit=1` 恢复原版行为（脚本小队重新置灰，靠走近入队）。
- **头顶的「合流」标记**（2026-10-19 用户：「删除npc顶上的未招募红标（因为已经改成m里面招募了）」）：原版 HUD 对象（构造 `0xF5200` / 内联于 `0xF4C59`，vtable `0x1768BC8`，贴图 `合流マーク.dds`，见 `0xF52E2` 的字符串）逐个士兵调它的第 1 槽 `0xF7280`：`+0x540 != 0` 且 `+0x548 == 0` 时把 `+0x90` 位置（y + 2.25 m，常量 `0x1768DC4`）推进位置表（`+0x10` 数据 / `+0x18` 容量 / `+0x20` 数量），再在这些位置画标记。(H：分支与写入；「画的就是用户说的红标」M，贴图名吻合、未实机截图对照）。它是原版走近入队的邀请，所以跟着走近入队一起：`WalkUpOff` 时插件换掉的槽（`JoinMarkHook`）直接返回，`VanillaRecruit=1` / 关 AI 时照原版。早先 `feedback-2026-10-09-map.md` 只在 HUD 区 `0x7C0000..0x900000` 找读 `+0x540` 的代码，漏了这一处。
- **自由小队的掩护**（2026-10-19 用户：「删除玩家招募npc以后npc的减伤消失问题」）：士兵 vslot 5 `0x59ABB0` 每帧沿 `+0x548` 走到链尾（`0x59B4B4..0x59B4CD`），链尾 `+0x540 != 0` 且在 AI 表（`+0x1A` bit 3）时：
  - `+0x478 = 3.0`（`0x59B4DE`，否则 `1.0`，`0x59B524`）。基类 slot 15 `0x54A330`（观察者 `+0x470` 视距 ÷ 目标 `+0x478`，比平方距离）读它：被发现的距离只剩三分之一。(H：读写点；「敌人的索敌走这一槽」M：EAO / 运兵船等敌人 vtable 的 slot 15 也是 `0x54A330`)
  - 预算 `+0x1D40`（出生 `0x596ADD` 写 1800 帧；换队长 `0x596D91` / `0x59D42D` 截到 ≤ 600）大于 0 时每帧减 1，并且受到伤害倍率 `+0x384 ×= 0.01`（`0x59B51A`，常量 `0x1765A00`；伤害函数 `0x548134` 乘的 `+0x394` 由它每帧结算而来，`0x54BED5`）、本人武器伤害系数 `+0x788 = +0x1CF0 × 0.1 × +0x398`（`0x59B502`，常量 `0x1765A0C`）。
  - 招募后链尾是玩家（`+0x540 = 0`）：原版走近入队与地图招募（同一个 `SetFollow`）都让掩护当场消失——这就是用户看到的「招募后减伤消失」，是原版规则，不是插件写坏了什么。
  - 修法：开着自制 AI 时把这 27 字节的链尾查找换成 `mov rcx,rbx; call CoverRoot; mov rcx,rax`（`InstallFreeSquadCover`），之后原版照常读返回对象的 `+0x540` / `+0x1A`。`CoverRoot` 按 ini `NpcFreeSquadCover`（热加载）：
    - `0`（默认；2026-10-19 用户：「暂时取消这个掩护设定吧」）：返回一个全零的替身 `kNoCover`（`+0x540` = 0），原版跳到 `0x59B524` 写 `+0x478 = 1`，预算不消耗、伤害倍率不动——所有小队都没有掩护，招募前后一致；
    - `1`：走到玩家之下就停（小队自己的队长 NPC），招募前后都按队长判定、都有掩护。
    
    关掉 AI 时结果与原版逐字相同；`1` 下没有玩家的链也与原版相同。补丁之后 `0x59ABB0` 余下代码读到的寄存器要么非易失、要么先写后读（`rax` `0x59B4E8`、`rdx` `0x59B53E`、`xmm1` `0x59B4FA` / `0x59B52E`），补丁处 `rsp` 16 字节对齐（7 次 push + `sub rsp,260h`）。离线：`npc_core_check` 在镜像替身上装补丁并实际执行这段代码。
  - 影响面：默认 `0` 比原版更「硬核」：原版里未招募小队（以及任务开头等你率领的小队）出生后的 30 秒近乎无敌、长期只在三分之一距离被发现，现在都没有了。`1` 时判定只看小队队长 NPC 的 `+0x540`：开局就跟着玩家、队长带 `+0x540` 的小队与支援士兵（出生时插件写 `+0x540 = 1`，`support_soldier.cpp`）也有掩护（原版没有）；预算仍是原版那一份，招募不重置也不延长。
  - 联机：每台机器按自己的对象算，与原版同一处；队长由 vslot 39 同步，`+0x540` 不同步（§2.3）。2026-10-20 起 `NpcFreeSquadCover` 与 `VanillaRecruit` 一样以**房主**为准（`host_settings.h`，同上），各机按同一个值算，`0` 时各机都没有掩护，`1` 时都按小队队长判定。
  - 伤害结算端（2026-10-20 核实，H：静态反汇编）：ApplyDamage `0x547C30` 在会话中（`0x7748F0` 为真，`0x547E1D`）先问对象的 slot 35（`+0x118`，`0x547E38`，结果存 `+0x59C`），否则（攻击者还在时，`0x547E5A`）问对象的 slot 34（`+0x110`，`0x547E95`，参数含攻击者的标志与 GDI `+0x60` 的强制位）；两者都说「不是本机的」时（`0x547ED6` `test r14b,r14b`），只给攻击者发命中通知 `0x10000007`（`0x547F97..0x547FD0`）后在 `0x548625` 返回，**HP 不变**。`0x548134` 起的扣血（`hp − dmg × [+0x394] × …`，`+0x394` 由掩护写的 `+0x384` 每帧结算而来）只在对象的权威端执行。所以掩护的减伤只在一台机器上生效；这台机器对友军 NPC 是谁（推测：注册拥有者，一般是房主，见 `docs/re/online-re.md` §3）未单独核实。被看见距离 `+0x478` 在每台运行该敌人 AI 的机器上读。正因为结算只在一台机器上、而那台机器读它自己的 ini，客机改 ini 原先不起作用、房主的才算数——现在客机也按房主的值，两边一致。

### 5.3 队长阵亡（B8，P3）

- 原版（H，`0x596C1B..0x596D91`）：队长死且无自动复活 → 每个队员 `SetFollow(self, nullptr)`，各自成为自由单位；`+0x540 == 1` 的会**单个**跑去跟玩家。不选新队长，不并队。
- 插件：在任一队员的 Think **之前**（pre），发现其队长已死且无自动复活（`+0x380` bit17）→ 按 `PickLeader` 选新队长（实现里等级都取 0：当前 HP 最高者接任，同 HP 取先列出者；兵种次序没有可靠依据，未采用）；新队长 `SetFollow(新队长, 旧队长的队长)`（已招募的仍挂玩家），其余队员 `SetFollow(队员, 新队长)`，每次都调 vslot 39。之后原版那段代码看到的队长是活的，不再解散。
- 人数少于 `NpcSquadMin` 时，`JoinSquad` 选 `NpcSquadJoinRange` 米内、合并后不超过 `NpcSquadMax` 的同侧小队，整队挂到那支的队长下。
- 只在房主做（§2.2）。

### 5.4 解除招募与冷却（C2，P4）

- 解除：队长 `+0x540 = 0` → `SetFollow(队长, nullptr)` + vslot 39（取原版队长阵亡分支的写法，H）。小队停在原地（招募时原版已清掉路线），插件给它一个驻守点 = 解除时的位置，这个驻守点属于「插件自己领导」：冷却结束后玩家再招募它（面板，或 `VanillaRecruit=1` 时走近）时自动作废，小队跟随玩家（见 §6.2 指令的领导归属）。
- 冷却：`Cooldowns` 记 `NpcRecruitCooldownSec`；到时把 `+0x540` 置回原值，面板重新可招募（`VanillaRecruit=1` 时原版走近招募也重新生效）。冷却期间面板显示剩余秒数。
- 单机限定（§2.3）。

## 6. 指挥面板（C，P4/P5）

### 6.1 与地图指挥整合

- 面板就是地图视图（`M`）里的指挥层：`mapcmd.cpp` 的 `Owner` 增加 `squad`，`mapcmd_logic.h` 的 `Order` 增加 `engage`（自由交战）、`focus`（集中火力）、`board`、`dismount`、`dismiss`、`recruit`。选择、框选、Tab 轮换、编队、发令的代码全部沿用。
- 左上角新增小队列表（`hud.cpp` `MapSquadPanel`；右上角是指南针）：每行 = 小队名（兵种 + 序号）、人数 / 存活、状态（§4.4）、当前指令、冷却剩余。数字键 1–9 选中对应行（Shift 加选）。
- 键（地图打开时）：G 驻守指针处（已有）/ V 跟随（已有；对未招募的小队 = 招募）/ X 释放（已有）/ **J 自由交战** / **H 集中火力（打标记目标）** / **B 上车** / **N 下车** / **K 解除招募** / **U 招募**（地图自己的镜头用了 WASD、QE、RF，所以没用 F / C / R）。手柄沿用 X/Y/RB/LB，其余只有键鼠。
- 坦克（§8）也作为地图单位：G 移动驻守点、X 回出生点；不接受跟随。
- 「前往标记点」= G：地图上指针处就是标记点（已有编队落点）。

### 6.2 指令语义（步兵）

| 指令 | 实现 |
|---|---|
| 跟随 | anchor = 玩家，战斗半径 `NpcLeash` |
| 驻守 / 前往 | anchor = 命令点（编队槽），到了在 `NpcGuardRadius` 内打 |
| 自由交战 | anchor = 当前位置，追击半径放大到 `NpcFreeRange`，打完回原地 |
| 集中火力 | 全队目标 = 标记目标（§6.3），不限 MarkInReach，移动半径 = 自由交战的 |
| 释放 | 回到原版行为（anchor 由原版决定） |

### 6.2.1 自身目标（「固定 AI」，2026-12-14，`NpcGoals`）

`q.cmd` 为 `Order::none` 时，小队不再只有「跟随 / 原地」两种状态，而是执行自己的动态目标：守点、推进、护送、搜剿、支援受压友军、减员重整。规则在 `src/npc_goal_logic.h`，每秒选一次，带驻留防抖动。行为读点统一经 `Exec(q)`：玩家 / 插件的命令优先，没有命令时用目标的命令。玩家下令期间目标继续更新；按 STOP 放手后，取最新的目标。招募小队的默认目标是 follow，执行起来与原来相同；地面载具也接入了。规则表、数据流、联机（指令协议 v13 `Kind::goal`）、地图显示和未做项见 [feature-2026-12-14-npc-goal.md](../plans/feature-2026-12-14-npc-goal.md)。

指令的领导归属：面板指令只在下达时的领导者之下有效。领导者分三类（`npc::LeadOf`）：插件自己（free / 任意人数的 NPC 小队）、招募它的玩家、任务脚本。原版会自己换领导者（玩家走近自动招募、脚本接管），换了之后旧指令（驻守点、交战区）就作废，否则面板显示「已招募」而小队却被钉在一个新领导者从没要求过的点上。队员增减（free ↔ squad）不算换领导者。

### 6.3 Q 标记（C4，P5）

> 2026-10-10 起它就是取代原版 Spot 的「自制 Q」（`src/qmark.cpp`，用户：「给原版的q删掉吧，改成我们自制的q。同时这个q会在队友那边显示，还有这个q应该在鼠标位置」「声音也要有吧」）：
> - 原版 Spot：`VanillaSpot=0`（默认）时本机玩家的 Spot 在唯一的投射调用 `0x59B75C` 处直接返回（`turretaim.cpp SpotHook`）。spot 标志 `soldier+0xD7A` 全 .text 只有 `0x59B689` 一处读、只由输入映射 `0x570847/0x57093C/0x570A72/0x570B35` 写；该分支除两次定位点读取外只调用 `0x5A1120`（SpotEffect `0x59F630`、联机消息都在里面），不走分支的目标就是调用的返回地址 `0x59B761`——所以不投射等价于分支未进入（`tests/spot_ray_native_audit.py` 钉住）。原版 Spot 路径（`0x5A1120` 往下三层直接调用、SpotEffect 构造 `0x3047C0` 与虚表函数）里没有音效播放（`0x7B4510` / `0x7B2A80`）也没有音效名字符串，原版 Spot 没有可复用的提示音，关掉后也不会残留声音。
> - 不再限步行、不再依赖 `CustomNpcAi`（`npcmark::MarkOn` = 插件开 + 键非 0；NPC 优先打标记仍是 `npcmark::Enabled` = AI 的事）。
> - 射线 `QMarkRay`：镜头眼点（`CameraRayOf(human)`）穿过鼠标瞄准点——直升机鼠标瞄准飞行 `PlayerHeliHud().f.aim`（`f.aiming`）、旋翼机 `PlayerJetHud().heli.aim`、战斗机 `PlayerJetHud().aim`（`aiming`），这些是 HUD 方框所画的世界点（机体前方 800 m）；其余（步行、炮手、炮塔镜头：鼠标直接转镜头）屏幕中心（`src/qmark_ray.h`）。
> - 地点标记 `QMarkSetPoint`，保留 `QMarkPointSec`；HUD `QMarkHud` 画自己的（琥珀）和队友的（按玩家槽位上色、`玩家N`）敌人菱形 / 地点圈，地图视图同一函数。
> - 联机：`src/qmark_protocol.h`（`QMRK` v1，128 字节，能力位 `kCapEnemy|kCapPoint`）经 support_net 的 EDF6Coop 扩展通道点对点广播「状态」（变化即发，平时 1 s、有敌人标记时 250 毫秒一次保活）；收方按发送序号去重、3.5 s 静默即清除；敌人按原生网络 ID（`ReadNativeObjectId`）用一次全队伍遍历（`ResolveMarkIdentities`）找到本机对象并取其锁定点，找不到时画在对方发来的位置；标记者槽位只在其原生 PUID 等于认证发送者时才显示。旧版插件收到 `QMRK` 时支援解析器因魔数不符直接丢弃。
> - 提示音：`jetaudio` 的 one-shot 片段 `mark_own` / `mark_team` / `mark_off`（`vsynth.h` 合成，可用 DLL 旁 WAV 替换），音量 `QMarkVolume`。主动取消（`QMarkPlay(off)`）累加 `letGo` 计数随状态发出（能力位 `kCapLetGo`），收方计数变化才响 `mark_off`；目标死亡 / 消失导致的清除计数不变，不响。
> - NPC：队友的敌人标记（`QMarkTeamEnemies`，本机已找到且存活的）与本机标记同权；`NearestMark(from)` 取离该 NPC（炮手：载具）最近的被标记敌人，平局本机优先，再按原 `MarkInReach` 判定。只在运行这些 NPC 的机器上起作用（AI 本来只跑权威机器的 NPC）。
> - 标记者名字：`src/player_name.cpp` 调用原版名字标签的来源 `0x784830`（与 `0x7FFBD0` 完全相同的调用方式：士兵 `+0x1ED0` user / `+0x1ED8` 控制块，先加一个强引用交给被调方释放，空 `std::wstring` 收结果，`0x3D3C0` 释放），`tests/player_name_native_audit.py` 钉住；只在标记者 PUID 与认证发送者一致时才读名字，读不到回退「玩家N」。

- 地图关着、游戏在前台时按 `NpcMarkKey`（默认 Q，0x51）：取瞄准点（`QMarkRay`）`NpcMarkCone` 度内最近的敌人锁定点（与普罗透斯 `Mark` 同法），再按一次同一目标取消，对着别的敌人按则换目标。HUD 画标记框。
- 按键在玩家自己的每帧（`map.cpp MapHumanFrame` → `NpcMarkFrame`）读，不在士兵 Think 里，所以任务里没有友军士兵时也有效；地图打开期间也照常记录「按住」，地图里的一次按下关地图后不会再触发。
- 镜头中心 `NpcMarkCone` 的 3 倍内有敌人但不在锥内：既不标记也不派兵（提示对准敌人）。再远处才算没有敌人：不动标记，改为把准星对着的地面点（`MapFloorRay`，2000 m 内）交给 `MapCommandGuardAt`：地图里当前选中的单位驻守该点（同地图 G，队形散开）。HUD 画落点圈和结果约 3 秒（`NpcPingReadout`）。
- 地图打开时同一个键由 `mapcmd.cpp` 处理：指针（手柄：屏幕中心）22 px 内有敌人锁定点（锁定点本身或其上图钉高度处）就标记它（`NpcMarkEnemy`，同目标切换），这一下地图不转向（`MapCommandEats`）；H 在指针指着敌人时先标记它再下「集中火力」。
- 标记的生命周期：保留到被标记的对象死亡（`kDead`）、被删除（`+0x18` 的 deleted 位，脚本移除）、控制块强引用归零或已不是同一个对象（`ObjRef` 的 weak 控制块变了）为止（同 `jet.cpp Alive`）。它不在本帧敌人表里（敌人表只收「可锁定」的锁定点）时位置取锁定注册表里仍有效的锁定点，取不到就停在最后的位置；这期间士兵和炮手按普通目标选择交战。旧实现只要一帧不在敌人表里就清掉标记，敌人被挡住或离开锁定距离就丢失（2026-10-07 用户报「标记还很快消失」）。
- 所有本机自由 / 已招募单位：标记目标满足 `MarkInReach(位置, 标记, 最长武器真实射程, 指令的移动半径)` 时取它为目标；接到「集中火力」的小队无论远近都取它。实现上不改写原版目标 `h+0x1CD0`：插件的瞄准、扳机、移动已经覆盖原版输出，改写原版目标还要经过它的 weak 引用赋值函数，收益为零。
- 标记只在本机（插件状态，§2.3）；单位的开火结果按原版复制走。

### 6.4 战术编队（2026-10-08 用户：「支持战术编队，支持各种现代编队行进/战术/防御方案」）

- 纯逻辑 `src/formation.h`（离线 `tools/formation_check.cpp`）：形状（`Shape`）、每人槽位（`Offset`：编队锚点右 x、前 z 米）、世界坐标（`World`，右 = 游戏相机的水平右 (-f.z, f.x)）、行进朝向（`Track`：锚点走过 2 米才更新）、交替掩护（`Step`：两半轮流，到位或 `kBoundMost` 8 秒交换）；旧 `GiveUp` 工具保留兼容测试，运行时已由下面的地面路径规划替代。
- 接入 `npcai.cpp` `Drive`：在躲避、上车、后撤、躲枪线之后，**没有目标时**走 `FormationMove`；有目标时照旧去交战位置。
- **默认跟随**（2026-11-27 用户：「新的跟随逻辑设为默认」）：`Shape::follow`（追加在枚举末尾，值 11，原有 ini 数值不变）是 `NpcFormation` 的默认值，也是 `kMarch` 循环的第一个；后面紧跟 `stock`（HUD「原版跟随」，`Drive` 返回 `"stock"`、插件不写移动）。槽位是身后松散的一团：每排 1、2、3、2、3… 人（三人排中、左、右，两人排左、右），每排后退 0.8×间距，按名单位置固定微偏 ≤0.06×间距；走下面「跟上玩家」的全部逻辑。ini 写了非行进值（10 环形防御）按默认处理（`MarchFromInt`）；联机时房主为每名客人保存的行军阵形初值同样取房主 ini。守点的 `stock` 仍叫「默认」（`FormationText(shape,guard)`）。
- **行进**（`NpcFormation`，步行键 `NpcFormationCycleKey` U（2026-10-26 前是 `NpcFormationKey` T） / 地图 T）：本机玩家招募的、没有地图指令的小队合成一份名单（`MarchRoster`：按小队表顺序、每队 `Members` 广度优先，只要步行的），玩家是锚点；名单每帧重建，阵亡后后面的人补位；士兵间距 `NpcFormationSpacing`（2~30 米，默认 5）。
- **跟上玩家**（2026-11-26，`formation.h` Keep）：行进编队的锚点每 50ms 采一次水平速度（混合 0.3，超过 60m/s 或间隔超过 1 秒视为瞬移、清零），槽位按速度前移 0.6 秒（≤6 米，≤4m/s 时只取四分之一）；槽位以 6m/s + 1.5×玩家速度追向新位置（超过 30 米直接跳），寻路目标移动 ≥1.5 米且距上次 ≥500ms（或 ≥6 米）才重发；`MoveTo` 的最小步速 = 0.3 + 玩家速度/6 + 超出 3 米部分/6（上限 1）。玩家 5 秒内不出 2 米半径时按环形散开到身后（正前方 ±60° 留空）。
- **防御**（地图命令卡「编队」菜单的防御一组）：每个小队自己一份（`Squad::guardShape`），小队初次出现时取 `NpcGuardFormation`（`SeeSquad`），之后以玩家选的为准。任何可指挥的步行小队都能先选，不必已在守点；下一次守点沿用，改阵形不动当前命令、排队的路径和行军节奏（`Order::formation`）。锚点 = 警戒点，朝向 = 下令时玩家→ 警戒点（`GuardOrder` 记在 `Squad::guardFwd`）。
- 地图「编队」菜单（`mapcmd.cpp` `PickFormation`）：选中防御一项设给所有选中的可指挥步行小队，选中行进一项设给跟随玩家的招募小队（只设一次行进编队），离线 `map_command_runtime_check` `FormationKey`。
- 地面寻路：`src/ground_navigation.h` 的增量 A* + `ground_navigation.cpp` 的实际 `MapFloorRay` / `MapRay` 查询，统一接入 `MoveTo`（编队、驻守、交战位置、拾箱、登车）。只改输入方向，不瞬移，不写位置。脚底每 0.5 米沿连接地面采样，左右身体宽度和中心检查支撑、竖直净空及足/腰/头轨迹；单步落差不超过 0.55 米，不能通过同 XZ 的上下层切换楼层。
- 载具当障碍（2026-11-21 反馈「npc 寻路好像不会绕开载具」）：`MapRay` 是 layer 22，只与地图 / 建筑层碰撞，**看不见载具与角色**（`docs/re/raycast-re.md` §3），原先只有上车路线对要上的那辆车加了 `crew::Hull`，其余路线（编队、驻守、交战位置、拾箱、跟随队长、移动令）径直穿过停着的 / 行驶中的 / 空的载具，士兵贴着车身站住。现在 `MoveTo` 的每条路线都带 `RouteHull`：每段中心线的竖直净空与足/腰/头三条扫掠再沿子弹的物体层 layer 11（`ObjectRay`）各打一条，跳过士兵等非载具刚体（最多 `kHullHits` 个），碰到 `0x108260` 映射出的对象是载具类（`VehicleClassOf`）就算挡住；上车时只在座位的上车圆（`BoardRoom`）内放行。预算按最坏量预留、按实际打的射线计入（没打的退回），离线 `ground_navigation_runtime_test` `VehicleRoute` 覆盖：无上车目标的移动令绕开两辆并排停放的车、沿路行走不进车体、32 人口同样被预算轮到。原版跟随状态（SoldierBase 90 `0x590280`，插件选「原版」行进队形时）不经过本寻路，插件不改它。
- 水深使用真实 `SeaAt` 查询：`Profile.maxWaterDepth` 默认 0.35 米，只允许干地/浅水，拒绝把深水海底当陆地。有效水区列表返回 `land` 的干燥地下正常可达；`unknown` 表示探针不可用，返回 `pending` 而不是猜成地下/干地。当前位置已在终点半径内也必须通过脚底与水深检查。`SeaAt` 是 XZ 最高水面探针，上层水池与下层干洞重叠时仍可能保守拒绝，未声称实现水体 3D 包含测试。
- `Profile.waypointRadius` 默认 0.45 米；车辆调用者显式用 1.5 米中途路点半径、驾驶停止 1.0 米、网格 4 米。终点仍由调用者的最终停止半径决定。跳过中途点后必须从实际当前位置重新检查到新路点的完整路段，不能直接切墙角。`ground_navigation_runtime_test` 链接真正 `ground_navigation.cpp`，仅替换 EDF 的地图/水/帧入口，核对深浅水、地下、未知探针恢复、抵达验证、路点抄角和 32 调用者预算公平性；不是原生水体或游戏地图实测。
- 每次最多 4 条边，所有调用共享每帧 4096 次逻辑碰撞查询预算，预算耗尽的首个调用者下一帧优先，避免 NPC 更新顺序使队尾永久饥饿。1536 节点、512 路径点和空间范围均有上限；复杂/过长路线超出上限会明确等待，不声称求解任意全图路线。状态跟 Soldier 的 ObjRef 生命周期重置；小幅移动目标先完成已验证路线，目标移动超过 16 米或改变楼层立即重算。
- 缓存路径每 100ms 复查下一段；1.5 秒没有移动 0.3 米时重规划；找不到路径等待 1 秒后重试。`pending/blocked` 只站立，不回退原版跟随。打仗仍先散开交战，目标消失再归队。离线 `ground_navigation_test` 执行同一规划器/净空采样，覆盖墙、L 拐角、缺口、低顶、上下层、动态阻挡与预算恢复。没有做游戏内验收；射线采样不是完整 Havok 胶囊扫掠，不宣称对任意小障碍完全精确。
- 2026-11-21（测试站 #41 / #47，`docs/feedback/feedback-2026-11-21-npc-ground-nav.md`）：**部分修复**，只修了插件寻路自身的站等和减速；台阶 / 窄道 / 不会跑 / 多层地下仍未解决，下一步先只读实测原版导航代理（`[human+0x850]`）。
  - 士兵路线 `Profile::ahead`：下一段路、以及移动后目标的路，从当前路径终点边走边搜，接在剩余路径后面（保留正在走的边的核对），不再在每段末尾、目标每移动 16 m 时站着等搜索。
  - 只对开了 `ahead` 的士兵路线：共用预算轮空、或复查被推迟时，500 ms 内核对过的边继续走（`Coast` / `kCheckedFresh`）；`Coast` 只在 hull、stop、目标与上次导航相同时滑行。支援、运输路线行为不变。
  - 摇杆路上满，只在完整路线最后一条边按剩下的长度减速（`FinalLeft`），不按到下一个 2 m 路点的距离（以前全程只有 37–77% 速度，`0x56D350` 线性、不封顶），也不按到终点的直线距离（墙后的目标）。
- 联机：只驱动本机权威的 NPC（同 §9）；地图指令联机不可用，步行键的行进编队只影响本机玩家招募的小队。

### 6.4.1 编组（2026-10-08 用户：「支持编组」）

- ~~火力组（`SplitSquad` / `MergeSquads`，地图键 P / L）~~：2026-10-19 删除，改为地图的 RTS 控制组（`mapcmd_logic.h` `GroupKey`，Ctrl+1~9 存、1~9 选，只是选择的快捷方式，不改原版跟随树）。删除理由见 `docs/feedback/feedback-2026-10-19-rts-groups.md`：跟随玩家的小队本来就共用一个行军队形（`MarchRoster`），拆 / 并对它们没有可见效果；合并目标是内存地址最小的选中小队，可能是自由小队，并入后不再跟玩家；拆出的半队不继承原命令。
- 队长阵亡的交接（§5.3 `Succeed`）记在 `handovers`（`NpcSquadSuccessor`）：地图的选择和控制组按队长身份记小队，队长死后转到接任的新队长 / 并入的那支小队。

### 6.4.2 地图按钮（2026-10-08 用户：「这个要在m里面设置。还有事m里面进行操作要支持。最好能直接点击hud那种」）

- `src/map_buttons.h`（离线 `tools/map_buttons_check.cpp`）：按钮 `Id`（指令 + 阵形、拾取、回复箱开关；2026-10-19 删分组 / 合并，加原地坚守）、`Flow` 按标签宽度排成居中的行（放不下换行，向上叠）、`Hit` 点中哪个。
- `hud.cpp` `MapButtons` 按实际画出的标签量宽度排版、画出，把矩形交给 `mapcmd.cpp` `MapCommandButtons`；`Pointer` 在松开左键时先测按钮（点中按钮不算点单位），警戒按钮先「上膛」（`guardArmed`），下一次点地面就是警戒点。按钮与键共用同一套动作（`Press`、`Formation`、`Teams`、`Sweep`、`Health`）。离线 `map_command_runtime_check` `ButtonClicks` 用真实的 `MapCommandFrame` 走一遍点击。
- 回复箱开关是运行时状态（`npcai.cpp` `healthPick`：-1 = 用 ini 的 `NpcPickupHealth`），地图里切换后整局有效；地图里拾取可以只派选中的小队（`Sweep::top`）。

### 6.5 分散拾取道具箱（2026-10-08 用户：「一键分散拾取箱子。支持开启和禁止拾取医疗箱（因为玩家也需要这个回血，满血的时候也不会拾取）」）

- 逆向见 `docs/re/itembox-re.md`：箱子不是游戏对象，是 `DropItemManager`（`*(EDF+0x20B2988)`）里的链表（`+0xDE0`），类型 `+0xC0`（0 武器 1 护甲 2 小回复 3 大回复）、已拾取 `+0xC4`；原版只有带手柄对象（`+0x340`）的玩家能捡，NPC 走上去不会捡。
- 纯逻辑 `src/pickup.h`（离线 `tools/pickup_check.cpp`）：`Assign` 每次在剩下的人和箱子里取最近的一对，一人一箱、一箱一人；`Takes`：离玩家 `NpcPickupRange` 以内，武器 / 护甲谁都行，回复箱要 `NpcPickupHealth`、不联机、这名士兵没满血。
- 游戏侧 `npcai.cpp`：`NpcPickupKey`（步行）开 / 召回；`SweepFrame`（每帧一次，`Gather` 里）读箱子、拿跟随玩家的名单（同 §6.4 的 `MarchRoster`）分配；`Drive` 里在躲枪线之后、交战位置之前跑向箱子（开火照常）；`PickUp` 到当前箱子位置的三维距离 1.5 米内时：武器 / 护甲执行原版 Collect 的单箱处理顺序 `Notify 0x2C7D50(mgr,id,kind,本机玩家)` → `Apply 0x2C7540(mgr,本机玩家,kind,0)` → 标记该箱子已拾取（不调用半径遍历，以免误吃重叠的回复箱），回复箱置 `+0xC4` 后对这名士兵调原版加耐久 `0x547870`（比例 × 最大耐久）。离线 `npc_core_check` 用假的管理器和记录器核对生产路径；`item_pickup_native_audit.py` 在 EDF.dll 私有映射中执行真实拾取、音效请求、序列化和回血函数，仍不等于游戏或双机实测。
- 结束：没有可捡的箱子、`NpcPickupSec` 到、再按一次键、玩家没了、换任务。
- 联机：武器 / 护甲走原版路径（客机由房主仲裁，同玩家自己捡）；回复箱不捡。
- 安全：`Notify`、`Apply`、加耐久、模型位置四个函数入口按字节核对（`InstallBoxes`），不符整项关闭；箱子的 vtable 必须是 `0x17A6C18`。

## 7. 上下车（B6、C3，P6）

- 原版没有让士兵上车的路径（脚本 `RideVehicle` 放的是 dummy，H）。插件用人物侧 `RideVehicle 0x5765E0(Human*, shared_ptr<Vehicle>* byValue, int seat)`：它自己做下旧车、写 `+0x1540/+0x1548/+0x1550`、`SeatRide(force=0)`、切乘车状态；**结束时释放一个强引用**，调用前先把 ctrl+8 加 1（H）。前置：活着、`+0x39C == 0`、座位空；不查队伍 / 掩码 / 距离，所以插件自己查。
- 座位：人物掩码 `+0x31C`（Ranger 1、Wing Diver 2、Fencer 4、Air Raider 8，H）、座位 `+0x30 & +0x34`（M）。只选空的、掩码相容的座位。士兵**不占 0 号座**：真士兵当驾驶员时它每帧会清自己座位的输入（`0x573A7C`），原版车辆 AI 的输出可能被抹掉（H/M），而插件没有给每种车写驾驶器。0 号座空着就交给 AutoCrew 的 dummy。
- 炮手：士兵坐的炮位由插件在 slot 55 前置步骤里调原版 `0x65F6F0(veh, seatIdx, target)`（瞄准写右摇杆、按射程和视线开火，H），目标取该车附近最近的敌人或标记。原版只对 0 号座调它，所以这一步是让 NPC 炮手真的会打（B6「多人乘坐」）。
- 上车流程：B → 选最近的、有空位的友方载具（玩家坐着的优先）→ 每个队员被分一个座位 → 插件把它的移动改成走向上车点（`SeatPoint`）→ 进入原版上车距离后调 `RideVehicle`。下车 N：对每个乘车队员调 `SeatKick 0x62E1A0(veh, seat)`（消息 0x10000015，真士兵会正常落地并恢复步行，M）。
- 已核实 crew.cpp 的顶替（Bump）只处理 dummy（`Rider::dummy`），真士兵坐着的座位玩家顶不了（原版行为），要坐先下令下车；AutoCrew 只看 0 号座，士兵坐炮手座时照常给 0 号座派 dummy 司机。插件只对真士兵调 `SeatKick`（下车，不是死亡）。
- 单机限定。

## 8. 地面载具回位（D，P2）

### 8.1 原版（RE）

- CarBase 第 7 槽 `0x673300`：先 `0x62C120` 清所有座位 `+0x2C0..+0x2E9`，再跑 ActionTable 当前 action `0x661440`（H）。第 4 槽 → `0x673A40` → `0x673B4F` 调第 55 槽，第 55 槽当场读 0 号座摇杆（坦克 `0x67F0A9`/`0x67F14A`，Car `0x65A49F`，H）。
- 所以**在第 55 槽钩子里、原版之前写 0 号座摇杆**，原版读到的就是插件的值；每帧都要写（下一次第 7 槽会清零）（H）。dl=0（`+0x1AD0 & 1 == 0`）时坦克不读摇杆。
- `0x660490` 是走路线时的驾驶（跟随导航代理 `+0xE10`），`0x661220` 是看门狗（§4.1）。`0x661020` 的写法：`seat+0x2C0 = −clamp(偏角 × 10/…, ±1)`（转向），`seat+0x2C4 = −油门 × …`；偏角 > 126° 时加 π、油门 −1 倒车；> 18° 原地转（H，见 §8.3 旧笔记）。
- 没有路线时，`0x6616EB` 用座位 `+0xF0/+0xF4` 调 `0x5FC6E0` 检查炮塔转动范围，**不是武器射程**；不满足时 `0x66172E` 调 `0x661020(r8b=1)` 转动车身瞄敌。`r8b=1` 跳过倒车与油门赋值，油门保持 0（`0x661132..0x6611A8`，H）。原版没有回驻守点的驾驶——被后坐力推开后不会回去。
- 出生点：第 6 槽 `0x6731C0` 把出生位置拷到 `+0x25E0`，没有路线时一直保持（M）。

### 8.2 插件

- 对象：0 号座是 dummy（插件 AutoCrew 或脚本 RideAi 都算）、vtable 第 72 槽是 `0x661440` 的车（坦克、泰坦、格雷普斯），`+0x4A8 == 0`（有路线的交还原版，§4.3）。
- 驻守点：地图指令的驻守点（`TankCommand`）> 第一次看到它时附近的 `+0x25E0`（出生点）> 第一次看到它时的位置。玩家接手、座位空置或任意时长的脚本路线都会撤销旧指令；同一对象恢复 NPC 驾驶时从当前位置重新驻守，不重新采用旧出生点。
- 偏离 > `TankPostHold` 米、且原版本帧写入的 `seat0+0x2C0/+0x2C4` 都为 0 → `ReturnToPost`：近且在身后（> 126°）倒车，否则掉头开；按原版符号写座位摇杆。原版转向 / 油门非零时完整保留，避免用目标距离猜测驾驶所有权。地图列表与下令都重新检查对象身份、死亡、座位、路线、开关、离线状态和记录新鲜度。
- 只在房主（§2.4）。开关 `TankReturnToPost`。

### 8.2.1 NPC 接管机甲的瞄准坐标准备（2026-10-19）

呼叫版机甲不经过加入原生 AI 列表时的完整 slot 6。NPC 接管之前，除了攻击表与备用骨骼，还必须按本车 `begaruta_aiming_shape` 声明准备每座的 MAB 定位器表。Nix 与旧型机器人的声明是单个字符串，普罗透斯 MK2 是按座位排列的数组；504 贝加鲁塔与 407 普罗透斯原版没有此声明，保持原生骨骼回退。

实际 Nix 的骨骼坐标没有以车辆正前为前向。MAB「照準」定位器自带旋转校正；漏建时，原生瞄准将世界正前转换成局部正下方，持续写入向下俯仰。此准备读取真实 SGO 与当前模型，不用型号专用旋转值替代。

构造先在本地完成全部借用的 `{MAB 定义, 当前骨骼记录}` 对，确认成功后通过原生向量分配器一次提交。已有匹配表不改写；模型更换重新解析；声明损坏、元数据不可读或旧表来源不明时拒绝本次 AI 准备，不发布半张表。玩家与非拥有端不执行准备。保留原生逐武器弹道、锁定、分组触发与移动决策。准备失败时，按原生中立输入布局清除本端真实 NPC 席位遗留的扳机和瞄准输入，避免上一帧动作持续；玩家、远端和空座不改，导航仍可继续。

玩家版 V607 三轴卡车另缺少 `v607_aim_info`。安装时由现有 optics stock SGO writer 对照四个官方 AI 变体，核对完整 MAB、控制骨、武器挂点及实际 MDB 后补缺失表。武器本身不属于这份坐标合同，保留玩家改枪；已有自定义表不覆盖。无外置座舱素材也执行此步骤。字段写集随安装事务保存，模型或挂点失效时撤回仍未被用户改动的自加表，卸载同样只按值撤回。详见 [反馈与覆盖记录](../feedback/feedback-2026-10-19-npc-mech-aim.md)。

### 8.3 原版坦克 AI action 0x661440 的逐条笔记（上一阶段留下，部分已由 §8.1 更正）

1. `0x609650(veh+0x608)`：0 号座**有任何活乘员**才执行（不是「AI 乘员」，H，更正）。
2. `+0x25D4` 卡住标志：`+0x1970==0` 且 |`+0x182C`| ≤ 1.19e-7 视为不动；再结合速度 < 1.0 与 `+0x74` < min(`+0x1B20`, 0.42)。
3. 有路线（`+0x4A8` 且 `+0x4D0`）→ `0x661220`：把 `+0x25E0` 设成下一点 `+0x4C0`，`0xE65A0` **把 `+0x25E0` 写进导航代理的目标**（更正：之前写反了）；60 s 看门狗（§4.1）。
4. `0x660490(veh, dl)`：dl = 有路线 + 有下一点 + 导航代理 `+0xE10` 非空（更正）。
5. 0 号座有武器：`+0x518/+0x520` 目标；开火门 `0x6616AA..0x661791`（TacticsMode `+0xE08`、交战 `+0x4A0`、攻击许可 `+0xE09`）；无路线且炮塔转动范围检查失败 → `0x661020(veh, 目标, r8b=1)` 只转车身；slot 70 `0x65F6F0(veh, 0, 目标)` 瞄准开火。
6. 驾驶输出写 0 号座摇杆块（见 §8.1）。

## 标记与地图输入生命周期审查（2026-10-08）

- 地图跨帧 hover、按键锁存和长期标记保存对象地址及原始 weak-this 控制块身份，并按 `jet.cpp` 相同契约持有控制块弱引用（`+0xC` 增减、最后一次释放走 vtable slot 1），防止对象与控制块地址同时复用；不延长敌人实体寿命。使用前重新验证强引用、删除/死亡状态和身份，页保护改变时局部拒绝该目标，不中断整帧地图输入。
- `Enabled` / `CustomNpcAi` 关闭时，地图不显示或接受敌人标记，不吞标记键；已有活目标暂时不发布，重新开启后可继续使用。死亡目标在玩家下一次刷新前也不能被集火指令接受；任务重置立即清除发布状态。
- 关闭地图立即撤销 hover、按键锁存和旧渲染视图，保留已选单位供地图外守点指令使用；在 300 ms 内重新打开也不复用旧目标。地图、关闭按键排空和 TV 输入占用时只更新 Q 的按住状态，不向步行标记逻辑再发一次按下事件。
- 验证使用 `map_command_runtime_check` / `npc_core_check` 直接执行生产实现；窗口输入由夹具提供，没有运行游戏或改变用户安装。

## 9. 联机与开关汇总

| 功能 | 在哪端算 | 怎么同步 | 联机 |
|---|---|---|---|
| 步兵移动 / 瞄准 / 换枪 / 开火（§3） | 士兵的拥有端（`!(+0x128&1)`），即原版 AI 跑的那端 | 原版士兵意图复制（`+0x1E00/+0x1E10`，M） | 开 |
| 脚本判据、移动交还（§4.2/4.3） | 同上 | 不写东西 | 开 |
| 脚本结束 → 可招募（§4.4） | 每台机器各自判（`+0x540` 不复制） | 判据只读原版状态，各机结论相同（M） | 开 |
| 队长继任 / 并队（§5.3） | 房主 | SetFollow + vslot 39（原版消息 12/13） | 开 |
| 招募 / 解除 / 冷却（§5.2/5.4） | 本机 | 无通道 | 单机 |
| 面板指令（§6） | 本机 | 无通道 | 单机（同地图指挥） |
| Q 标记（§6.3） | 本机 | 无（影响本机拥有的单位） | 开，只影响本机拥有的单位 |
| 上下车 / 炮手（§7） | 本机 | 原版乘车状态复制未核实 | 单机 |
| 坦克回位（§8） | 房主 | 原版位姿复制（dummy 驾驶员的权威问题见 online-re §3.4） | 开（房主） |

已招募小队的「玩家」是**招募它的那位玩家**（小队根队长，`IsPlayer` 对远端玩家同样成立），不是本机玩家：锚点、找目标范围、
站位的侧翼参考、低血撤退都以那位玩家为准（`ServedBy`）。客人招募的小队由房主机器上的插件驱动（士兵归房主），所以这一点在
联机里直接决定客人的小队会不会被拉向房主。远端玩家的镜头读不到：撤退的「身后」改为那位玩家背对最近威胁的一侧；
枪线回避（§3.4）只对本机玩家有，远端玩家本人仍在友军射线检查里。

ini（`[VehicleCrew]`，热加载）：`CustomNpcAi`（总开关）、`NpcFireLane`、`NpcLaneWidth`、`NpcLaneLength`、`NpcFlankDeg`、`NpcWeaponSwitch`、`NpcBackpack`、`NpcEngageShare`、`NpcEvade`、`NpcDangerRange`、`NpcGrabRange`、`NpcCrowd`、`NpcRollSec`、`NpcWingDash`、`NpcWingDashFar`、`NpcWingDashSec`、`NpcWingDashReserve`、`NpcFencerMobility`、`NpcFencerDashJumpRange`、`NpcFencerDashRange`、`NpcFencerDashReserve`、`NpcRetreatHp`、`NpcLeash`、`NpcSquadSuccession`、`NpcSquadMin`、`NpcSquadMax`、`NpcSquadJoinRange`、`NpcRecruitCooldownSec`、`VanillaRecruit`、`NpcMarkKey`、`NpcMarkCone`、`NpcFreeRange`、`NpcGuardRadius`、`NpcBoarding`、`ScriptNpcRecruit`、`ScriptNpcSettleSec`、`TankReturnToPost`、`TankPostHold`、`TankReverseMax`。每项范围检查同其他 ini 项。

## 10. 分阶段计划与顺序

| 阶段 | 内容 | 依赖 | 能否独立成 PR |
|---|---|---|---|
| P0 | 本文 + `npc_logic.h` / `npc_ai_check`（纯决策与离线检查） | — | 随 P1 |
| P1 | 步兵 AI（§3）+ 脚本判据与「移动交还原版」门（§4.2/4.3） | P0 | 是 |
| P2 | 坦克回位（§8） | P0 | 是 |
| P3 | 队长继任 / 并队（§5.3） | P1 的单位表 | 是 |
| P4 | 小队表、指挥面板、解除招募与冷却（§5.4、§6.1/6.2） | P1、P3 | 是 |
| P5 | Q 标记、集中火力（§6.3） | P4 | 是 |
| P6 | 上下车、NPC 炮手（§7） | P4 | 是 |
| P7 | 脚本 NPC 进面板、结束判据转换、可招募（§4.4） | P1、P4 | 是 |

顺序与用户建议的差别及理由：

- **脚本判据提前到 P1。**P1 一上线就会改所有友军士兵的移动；如果先不识别脚本单位，护送 / 路线单位会被带离路线，`WaitAiMoveEnd` 卡关、60 s 看门狗瞬移士兵（§4.1）。所以「脚本控制期间移动交还原版」必须和步兵 AI 同时上，A 剩下的部分（面板展示、结束后转换、可招募）留在 P7。
- **坦克回位（P2）紧跟 P1**：独立、小、只碰车辆前置步骤，和小队无关。
- 其余与建议一致：继任 → 面板 → 标记 → 上下车 → 脚本接管与交还。

## 10.1 代码审查后的修正（2026-10-06）

独立审查（子代理）指出的问题与处理：

| 问题 | 处理 |
|---|---|
| 当前武器解不出（§3.5 的 M 项不成立）时，插件一直「切枪中」、扳机恒关，全体友军停火 | 当前武器未知 = 不换枪、不接管瞄准与扳机；原版扳机只做火线否决（用其武器里最大的爆炸半径）；武器表上限 6 → 16 |
| 坦克驻守点过期（玩家开走后 NPC 再接手，拉回旧点） | 0 号座不是 dummy 就作废记录；超过 2 s 没驾驶的记录从当前位置重建 |
| 已招募小队队长死后剩 1 人被并进陌生 NPC 小队 | 已招募小队只并入同样跟着玩家的小队，否则留在玩家身边 |
| 友军快照只取前 128 个，玩家可能不在里面 | 本机玩家固定放第一位；友军 512、敌人 1024 |
| Fencer 第二只手（d71）不受火线否决 | 每只手按自己 WeaponSet 拿的武器判（`h+0x1970` 数组步长 0x150，第 k 组扳机 d70+k，`0x59ACE2` / `0x59B15E`，H）；只有武器不明的那只手才按身上最大爆炸半径判。不能两手一起按最大半径清：那样手持步枪也会因为背着火箭筒而不开火 |
| 对 500 ms 前计数的小队下令（队长可能已死） | 下令要求 100 ms 内计数过，并重核对象、死亡、士兵类 |
| 队长不是士兵类时小队状态错误 | 链顶只走到士兵类；小队状态每帧从顶端士兵的字段读，不依赖顶端自己的 Think |
| 冷却期内队长阵亡 / 关掉 AI | 继任时小队表项（指令、冷却、脚本观察）迁到新队长，冷却期内新队长 `+0x540` 也清；关掉 `CustomNpcAi` 后顶端士兵下一帧恢复 `+0x540`；60 s 没计数的冷却表项可复用 |
| 驻守在半径内仍被原版跟随拉走 | 驻守时半径内站住 |
| 低血后撤每帧最多 5 次射线 | 后撤点每秒重算一次 |
| 炮手无目标时传空指针；标记可能是上一帧的 | 无目标不调用；标记只用本帧列表 |
| `NpcBoarding=0` 时 B 仍有效 | 上 / 下车指令检查开关 |
| 关掉 `NpcFireLane` 后后撤方向错 | 玩家视线与枪线开关分开取 |
| `Wrap` 遇到 inf / 大数会死循环 | 改用 `std::remainder`，非有限值取 0 |
| 只被转过身的小队被当成「脚本放手」 | 脚本观察只看路线与 FixAiPosition |
| mapcmd `Publish` 持锁读游戏内存 | 先在锁外拷位置与小队行 |
| 炮手与回位共用故障计数 | 分开（`npc gunners`） |
| 换枪 30 帧不成就永久关闭 | 放宽到 90 帧 |

## 11. 验证状态

所有阶段在实机验收前都是 `implemented_unverified`。

| 阶段 | 状态 | 离线证据 | 未验证 |
|---|---|---|---|
| P0 | 完成 | `npc_ai_check`（CTest）全部决策函数；`tools/npc_ai_mutate.py` 变异检查 | — |
| P1 | implemented_unverified | 编译（/W4 /WX）；`npc_ai_check`；selftest `npc_ai_wired`（钩子先跑原版、脚本分支不写移动、只驱动本机士兵、ini 读 / 范围 / 发布 / 文档） | §3.1 的 M 项：`+0x1A & 8` 与 AI 列表的对应、d82..d84 对应武器数组前三项、`+0xBE8` 弹数、翻滚输入；全部行为 |
| P2 | implemented_unverified | 编译；`npc_ai_check` 回位决策（原版方位角与摇杆符号、倒车、原地转向、坦克模型从各方向回到驻守点）；`tools/npc_ai_mutate.py` 21/21 变异被抓；selftest（写在原版输入之前、有路线不碰、联机仅房主） | 实机方向是否与原版 0x661020 一致（日志 `NPCPOST`）；`+0x25E0` 作为出生点（M） |
| P3 | implemented_unverified | 编译；`npc_ai_check`（PickLeader / JoinSquad / 冷却）；selftest（在原版 Think 之前、仅房主、经原版 SetFollow 与 vslot 39 同步、ini） | 跟随链表遍历（`+0x550` 节点布局，H 但未实测）、vslot 39 单机调用无副作用（M）、整体行为 |
| P4 | implemented_unverified | 编译；`map_cmd_check`（新指令的按键判定、车辆只收三种指令、无标记时拒绝集中火力）；hud_view 地图场景渲染（面板与按键行不重叠）；selftest（脚本小队不受令、解除招募清 `+0x540` 并开始冷却、冷却结束恢复、车辆指令过滤、ini） | 小队表的计数与状态、解除 / 招募的原版行为（SetFollow + 第 39 槽）、面板实际显示 |
| P5 | implemented_unverified | 编译；`npc_ai_check`（MarkInReach）；`map_cmd_check`（无标记拒绝集中火力）；hud_view 新场景 `npc_mark`（菱形与距离）；selftest（只在步行时读键、键读取让给地图、HUD 画、ini） | 屏幕中心取敌是否与玩家感受一致、NPC 转火 |
| P6 | implemented_unverified | 编译；selftest（不占 0 号座、RideVehicle 前先加一个强引用、只对真士兵 SeatKick、炮手只在 slot 70 为原版函数的车上、写在原版输入之前、ini） | 座位掩码 `+0x30/+0x34`（M）、RideVehicle 的乘车状态、士兵下车后恢复步行（M）、炮手座的输入在士兵自己清座位块之后是否仍被读到（M）；全部行为 |
| P7 | implemented_unverified | 编译；`npc_ai_check`（`ScriptWatch`：只释放一次、空档短于等待时间不算结束、从未受控不释放）；selftest（释放时机、不动解除招募中的小队、ini） | 判据在真实任务里的时序（路线走完 → `+0x4A8` 清零，H；任务后续是否还会对已招募小队下路线：§4.4 的风险） |

### 实机验收清单（用户）

见 README「NPC 自制 AI」一节末尾，随阶段补充。

### 2026-10-08 PR #83 审查修正

- 扫箱名单每帧重新检查脚本、NPC 权威和当前队长身份，联机不改变其他玩家招募的小队；召回立即使当帧已分配拾箱失效。
- 拆组在修改原生跟随链前取消双方登车请求；合并立即注销旧队长条目，禁止反向合并形成跟随环。任一受影响成员由任务脚本控制时，整次重编组拒绝。
- 原版半径拾取即便半径只有 0.05 米，也会消费同坐标的回复箱。精确单箱路径保留原版房主仲裁和计数，邻箱不变；三维到达判据避免隔楼层收箱。


### NPC gunner seats online (2026-10-07)

`NpcGunners` runs on the actual NPC's machine, independently of the driver's machine. A registered vehicle's
DummyVehicleRider is host-only; an unregistered copy follows its recorded copy owner. Real NPC soldiers retain
`IsOnlineAuthority(rider)`, `CustomNpcAi` and `NpcBoarding`; all human seats, local or remote, stay untouched.
The map's boarding and squad-command operations keep their separate offline gate.

Ground seats continue to use native `0x65F6F0`. Only this module's prior inputs are reclaimed on target loss,
disable or ownership change, without clearing a new rider or an input subsequently changed elsewhere. Brute door
NPC checks run before the local-pilot/replica split, so a remote pilot does not suppress host NPC gunners. No new
shot protocol or duplicated projectile spawn is added: native weapon events already reach all vehicle copies.

The 410's native aim-mode call at `0x6525E5` used mode 1, which overwrote received aim on an empty client seat.
`npc_gunner_aim.cpp` selects the native CarBase mode 0 only for online 410s with NpcGunners enabled, before those
fields can be overwritten. Its signature/profile guard leaves the enhanced online door-gunner path off on failure.
The native audit checks local/remote/Dummy/empty seat ownership, fire-start gating and both aim modes on a private
EDF.dll mapping; no live game or installation is modified. Actual two-machine gameplay remains an E2E boundary.

## 12. 并行决策与串行提交（NpcParallelThink，2026-11-27）

开关 `NpcParallelThink`（int 0/1，默认 1）。0 = 所有询问都在游戏线程上、在 Drive 里当场做（对照用）。代码在 `src/npcai.cpp` 的 `mt` 命名空间（「The parallel Decide」两段），线程池在 `src/worker_pool.h/.cpp`。

### 12.1 切分

士兵 Think 在原版 AI pass（ai_update，列表 +0x488 的 slot 7）里一个接一个跑，夹在原版 nextThink 之间，所以整个 Think 不能挪出游戏线程：要写士兵块（摇杆、扳机、d82+i 换枪），GroundNavigate 的预算是全帧共享的，小队表、原生调用（上车、拾取、背包、Mobility）都只能在游戏线程做。stress:100（2026-11-24）的 17.8 ms/步里，ShotOk 占 12–13 ms，主要花在只读询问上。所以这次只把这些只读询问拿出去：

- **Decide（池线程 + 游戏线程一起跑，`mt::Decide`）**：本帧第一次 Think、Gather 刚结束时 fork 一次（`mt::Fork`）。对每个最近被 Drive 过、对象没变的士兵，按它上次 Drive 用的输入（`mt::Guess`：锚点指针、scope、reach、Arms）和它现在站的位置，算出下面这些答案，每个答案连同它的输入原样存进 `mt::Intent`（按 fork 索引排）：
  - 选目标（`PickRow`，用的是 WastedFirePeek）；
  - 持有目标、新目标的 hold / wasted（WastedFirePeek）；
  - ChooseArm 的「目标旁有友军」（FriendNearNow）；
  - 主手 ShotOk 的视线射线（MapRay，只在缓存的射线到期时算）和挡枪胶囊（ShotClearNow）；
  - Veto 副手的挡枪胶囊。
  - 网格路线两端的落地点（`RouteStart` 的地图层射线，2026-12-15）：上一帧走过网格路线的士兵（`Soldier::routeAsked`，且 `routeFrame` 正是上一帧；骑乘、上车或 Think 没走到 Drive 的帧不再预算），按它此刻站的位置和上次的目标 `routeTo` 各算一次。答案是 **Fork 时的世界，可能晚半帧**：同一 slot5 循环里建筑塌落、层 17 body 移动、地形破坏可能已改了碰撞，Apply 时当场问可能落在不同的地面上。Apply 端 `RouteStartKept` 只在问的点**逐位相同**时使用（不用 kNear：路线起点不容偏差），否则当场问；navmesh 的 floor 回调也走它。base-1214 stress:100 的 RouteStart→MapFloorRay 约 2.3 ms/帧，都在 apply。
- **Apply（游戏线程，原顺序）**：Think、Drive 照旧跑。Drive 里每次询问都走一个包装（`PickTarget`、`ShotClearOf`、`FriendNear`、`MapRayQ`、`WastedFireQ`、`HoldFireQ`）。包装按「问的是什么」认答案：同一个目标对象、同一把武器（blast / 半径逐位相同；选目标还要求 scope / reach / 持有目标相同），起点和终点与 Decide 问时相差不超过 `mt::kNear`（0.5 m），就用存的答案；否则当场在游戏线程上问（记一次 miss），并按问题种类和原因计数（见下）。所有写入（扳机、看向、换枪、移动、导航预算、wastedfire 簿、上车、拾取）仍然只在 Apply 里，顺序和以前一样。

**行为等价，不逐位一致（2026-11-27 起）**：用户明确允许根本性优化改变现有行为，只要求与 NpcParallelThink=0 行为等价。所以存的答案可以晚一步、输入可以有小偏差：

- 计划类目标（运输船、锚、生成器、要塞部件这类 HoldFire 要走 PlanFor 的）：Decide 用 `WastedFirePeekFor` 读这一对（射手、目标、弹速、重力）上一次在游戏线程上做出的计划（150 ms 内的那份，最多晚一步），包括弱点 aim。计划还没做过才当场问（原因 plan）。
- 主手 ShotOk 的射线和挡枪胶囊按 HoldFire 给出的锁定点（弱点 aim）来问，不再按 t.aim，和 Drive 实际问的点一致。
- 只有语义变化才重问：目标对象变了（死了、换阵营后 Gather 不再列它、原版 Think 换了目标）、武器变了（换手）、持有目标变了、偏离超过 kNear，或 wastedfire 簿版本变了（stale：命中结算后存的 pick 和 hold 作废）。

**重问的原因计数**（`mt::Cause`，进 PERF NPCMT 行的 `why:` 段）：

- no answer：Decide 根本没算这种答案（没猜到的问题：射线没到期、那只手没扣扳机、Decide 判断瞄不上）；
- other object：存了同类答案，但对象不同（原版 Think 换了目标、mark、原版目标）；
- weapon：同一对象，换了武器（blast / 弹速 / 重力；选目标的 scope / reach）；
- held：选目标时持有的目标不同；
- drift：同一对象同一武器，起点或终点偏离超过 kNear；
- plan：计划类目标的计划还没做过（peek 返回 −1）；
- line：不关于任何对象的问题（原版扳机沿视线的挡枪测试），Decide 不猜；
- stale 单独计（版本变了）。

另外计「存了但 Drive 没用」的答案（`kept unused`，按问题种类），这些是 Decide 白做的功。

**减少 Decide 白做的功**：

- 选目标的结果已知时，只给 Drive 会打的那一行（选中的目标，否则持有的目标）算 hold / close / 射线 / 胶囊，不再给持有目标和新目标各算一套；
- 射线和胶囊只在主手 ShotOk 的瞄准判断能通过时才算：视线（kViewPitch / kViewYaw，游戏自己缓动的，Drive 只写瞄准不写视线，所以 fork 到 Drive 之间不变）与目标的夹角不超过命中锥，加上 kNear 在目标处对应的角度；
- Veto 只给上一次 Drive 真扣过扳机的手（`Guess::hands`，由 Veto 记下的 `mt::vetoed` 加上 fork 时的扳机字节）算胶囊；
- held[0] < 0（不知道手里拿什么）或没有目标时，Veto 问的是原版目标：按 fork 时原版目标的行（`Intent::stockRow`）算。

**一定在游戏线程当场问的情况**（触发条件）：

- 新士兵，或 Guess 还没设（第一次被 Drive）；
- 上面列的语义变化（对象 / 武器 / 持有目标 / 偏离 / 版本）；
- 计划类目标的计划还没做过；
- 它自己的 Decide 出了故障（`done=false`）；
- 超过 kStaleMs 没见到它，或对象换了（ref 的 ctrl 不同）；
- fork 时它的锚点读不到；
- Scripted 控制（不调用 Begin）；
- 上车中（Think 在 Begin 之前就 return）。

中途死亡、换阵营的士兵在 Think 一开头就 return，它的 Intent 不会被用到。

### 12.2 不变量（Decide 不读可变全局）

Decide 只读下面这些，fork 期间（`workers::Run` 返回之前）没有任何东西会写它们：

- **`world`**：只有 Gather、IndexWorld、PlayerLane 写，Gather 每帧一次，在 fork 之前。
- **`soldiers[slot]`、`guesses[slot]`**：只有该士兵自己的 Think / Drive 写，Run 期间不会有 Think 在跑。
- **士兵和目标的内存**：AI pass 里没有东西移动它们，物理在 pass 之后才 step。
- **wastedfire 备忘**：fork 前 `WastedFirePrime` 先算好本帧每个敌人的答案，Peek 只读不写。`FeedbackMs` 按 GameFrame 缓存。
- **Havok 世界**：MapRay 只是查询，pass 里没有人 step 它。

Decide 只写它自己那份 `intents[index]`。它不读时钟（GameMs / GameFrame / QPC）、不读 Cfg、不写日志、不用 rand / LCG（0x705570）、不调用原版对象的虚函数（MapRay 除外，见 12.4）。`tests/npc_parallel_guard.py` 沿调用图静态检查这些规则：它从 `mt::Decide` 出发，把 npcai.cpp 里调到的函数逐个跟进去，再把 npc_grid.h / npc_logic.h 整个文件、objref.h 的 `Is` 和 hash_index.h 的 `Find` 一起查，禁止出现 WastedFire / HoldFire / WastedFireHit / WatchTarget / WastedFirePrime / Cfg / Log / GameMs / GameFrame / GetTickCount64 / rand / Put / Look / ChooseArm / PlanFor / Readable、kPickWeapon / kTrigger、函数指针强转、vtable。另外还检查：Drive、ShotOk、Veto、ChooseArm、Backpack 不绕过包装直接问。

池里每个线程都继承调用者的 MXCSR，一个任务只写自己索引的结果，所以无论池里有几个线程，每个答案都逐位相同。

### 12.3 行为等价对照（离线）

`npc_core_check`（`tools/npc_core_check.cpp`）的设置：24 个士兵、6 个敌人、26 个友军，连跑 8 帧。每帧依次出现：

- 开火和 hold；
- 第 5 号士兵从第 2 帧起换手（Arms 变了）；
- 走向 combat spot；
- 3 号敌人是计划类目标（桩里 HoldFire 为它做计划，`WastedFirePeekFor` 读上一步的计划）；
- 第 3 帧 pass 进行到一半时 wastedfire 簿被写（版本 +1）；
- 第 4 帧起 7 号士兵中途死亡、9 号换阵营；
- 4 号敌人第 5 帧起被打死、5 号第 6 帧起换阵营（从本帧列表里消失）；
- fork 之后所有目标再挪 0.2 m（kNear 以内，答案照用），第 6 帧 0 号目标挪 1 m（超出，重问，原因 drift）；
- 射线墙每隔一帧出现一次，第 6 帧在 fork 之后才立起来（存的射线答案是错的）。

分四种模式跑：NpcParallelThink=0、=1 且池 1 线程、=1 且池 9 线程（本机）、=1 且 Debug=1 影子模式。检查：

- 1 线程、池、影子三种的 Intent 逐位相同（73,920 字节），每帧所有士兵块、条目、Plan 也逐位相同（影子只计数，不改用答案，行为不依赖 Debug）；
- on 与 off 的统计在容差 max(3, 10%) 以内：开火 2/2、换手 128/128、换枪写入 86/86、插件计划 142/142、移动 11/11、改选目标 2/2（这套帧里实际全部相等）；
- 不变量：不向本帧列表里已经没有的目标（死了、换阵营）开火；fork 之后立起来的墙，每个士兵最多比 off 多射穿一步；
- 命中率：kept 370 / 409（90%，两种池大小一样），当场问 39：pick 12、hold 10、close 17、ray 0、clear 0；原因 drift 17、stale 22，其余 0；没用上的存答案：射线 3、胶囊 7（改瞄准判断之前是 52 和 58）；
- 影子模式：11 次抽查 0 次不一致（只计数，不再当 MISMATCH 错误）；故意改错一个存的 pick，影子计数 +1；
- 计划类目标：第一帧计划还没做，pick 重问（原因 plan）；下一帧读到上一步的计划，pick 直接用存的。

Debug=1 时，每 32 个存的答案抽 1 个在游戏线程上重问一遍做比较。用的仍是存的答案，不一致只计数（`shadow differs`），并打 `NPCMT SHADOW <what>`（最多 2 s 一行）：这是「晚一步的答案和现在的答案不同」的比例，是统计量，不是错误。Decide 里出故障会打 `NPCMT fault`（最多 10 s 一行），进程里第一次故障会写 minidump `<exe>.<pid>.npcmt.dmp`。

### 12.4 计时与剩余风险

PerfProbe=1 且 Debug=1 时，每个 PerfTick 周期打一行 `PERF NPCMT on|off, N threads: …`，内容有：每步 gather、decide（fork 总时间）、stock think、apply（Think 的其余部分）、apply 里当场询问花的时间，以及 kept / 当场问 / 无 intent / stale / 影子不一致（differs of shadowed）的计数；当场问再按问题种类（pick / hold / close / ray / clear）和原因（no answer / other object / weapon / held / drift / plan / line）分开计，另计存了没用的答案（kept unused，按种类）。`tools/perf_report.py read_npc_parallel` 读这一行，生成「Soldiers' Think」一节。

**实机对照（2026-11-27，`perfrun.py stress:30 stress:100`，Debug=1 PerfProbe=1）**：`python tools/perfrun.py stress:30 --ini NpcParallelThink=0` 和 `--ini NpcParallelThink=1` 各跑一次，stress:100 同样各跑一次。基线是单线程 stress:30 约 11 ms/步、stress:100 约 17.8 ms/步（2026-11-24）。结果填进下表。

| 场景 | NpcParallelThink | 每步 Think 合计 | decide | apply | kept / 当场问 |
|---|---|---|---|---|---|
| stress:30（2541 敌） | 0 | 3.65 ms | — | 2.17 ms | — |
| stress:30（3332 敌） | 1 | 5.37 ms | 0.68 ms | 2.18 ms | 730,531 / 367,637 |
| stress:100（3551 敌） | 0 | 13.85 ms | — | 7.30 ms | — |
| stress:100（3707 敌） | 1 | 13.18 ms | 1.55 ms | 5.53 ms | 1,178,140 / 756,929 |

每步 Think 合计 = gather + decide + stock think + apply（PERF NPCMT 的每步均值）。stress 场景每次刷出的敌人数不同，两档的敌人数已写在表里，同档前后不能逐毫秒对比。stress:100 的 apply 从 7.30 降到 5.53 ms，但 decide 多花 1.55 ms，合计只省约 0.7 ms/步（约 5%）。影子核对 0 次不一致，0 次 fault，没有崩溃。收益小的原因是命中率：约 39% 的询问只能在 apply 时当场再问一次，decide 为这部分做的计算就白费了。

**命中率低的原因（按代码推断，2026-11-27；实机分布等新的 PERF NPCMT 行）**：AI pass 里士兵和目标都不动（物理在 pass 之后），所以「fork 之后移动」不是主因。旧版要求输入逐位相同，按代码看主要漏在：

- 计划类目标：WastedFirePeek 返回 −1，pick、hold 全部作废；HoldFire 还会把 aim 换成锁定点，于是射线和胶囊的终点也和 Decide 用的 t.aim 对不上。stress 场景里运输船、锚、生成器很多，这一项应该最大；
- Veto 在没有目标（或 held[0] < 0）时问的是原版目标，Decide 从来没给它算过答案；
- Backpack 的射线 / 胶囊、mark 的 WastedFire 也没算过；
- Decide 用的是上一次 Drive 的 Arms，换手当帧对不上。

旧离线对照里这些情况都没出现（没有计划类目标），所以离线命中率高、实机低。

**这次的修法**（12.1）：按语义认答案（同对象、同武器、kNear 以内）；计划类目标读上一步的计划；射线 / 胶囊按锁定点问；Veto 的原版目标按 fork 时的行算。同时砍掉 Decide 白做的功（只给会打的那一行算、瞄不上就不算射线和胶囊、只给扣过扳机的手算 Veto）。

**预期实机命中率**：上面几项都修到了，计划类目标从第二步起就能命中，预期当场问降到 10–15%（离线 90% kept，剩下的是 stale 和 drift），decide 的时间也会随白做的功减少而下降。实际数字以下一次 `perfrun.py stress:100` 的 `why:` 段为准；如果 other object / no answer 仍然大，说明还有 Drive 的问题 Decide 没猜到（看 `asked at apply` 的种类分布）。

**剩余风险**：

- **MapRay 在池线程上调用 Havok**：调用链是 0x11A7EE0 → hknpWorld vtable slot 54 → 0xE4D160，读 TLS `gs:[0x58]`，由 0x97E1D0 按线程懒建上下文（docs/re/havok-mt-re.md §7.3、§8）。Havok 堆在这些线程上是否线程安全，目前只是推断，没有实证。实机要看的是 `NPCMT fault` 和崩溃。
- **落地射线挪到池线程**：每士兵每帧最多多 2×8 次池线程 CastRay（`mt::FloorQ` 两端各一次 `MapFloorRay`，`map_floor.h` 每次最多看 `kMaxHits`=8 个命中），与 MapRay 同一条 Havok 路径，风险同上。
- **fork 的额外开销**：Prime 要把本帧所有敌人过一遍。锚点不再按指针保存、fork 时也不再问 Readable（2026-12-15，base-1214 stress:100 这一处 QueryPages 约 3.4 ms/帧）：Remember 时锚点若是某个 System 持有对象的位置（地址减 kPosition 在 stepobj 表里），存 {对象, 控制块}，fork 时 System 仍按同一控制块持有它才读位置（本周期保活，不问页），否则不猜；其余锚点（小队点、世界点、局部变量）在 Remember 时按值复制。猜错只影响命中率（PickTarget 按 kNear 认答案，不符就当场问），不影响行为。

### 12.5 原版士兵自己的索敌（2026-12-15）

npc-step3 的 stress:100 里，原版 Think 约 7 ms/步，其中约一半是 `AssultSoldier` slot 7 在 `0x59777B` 调敌队遍历 `0x5E0F20`。触发条件是倒计时 `+0x1CE0` 到期（每 60–119 次 Think 一次），每次把所有敌对队伍的红黑树走一遍，每个成员经两次间接调用（遍历器的适配器，再到 SearchAttackTarget `0x17D24C0` 的 slot 1 `0x598C50`，中间还串着 Proteus 的 `SearchHook`）。

slot 1 对每个被访问的成员（成员不带 `+0x2E8`，也不带 `+0x380` bit 7）做这几件事：
- `++count`（functor `+0x20`，士兵存进 `+0x1D3C`，用来判断敌人是否成群出现）；
- 若 `+0x4A0` 置位，算 `s = sqrtss((dx² + dy²) + dz²)`，严格小于 best 才替换 best（`+0x10`）和结果（`+0x18`）。

count 要求每个成员都读一遍，空间格子帮不上，所以这里只换掉遍历方式：`target_grid::Members` 按集合顺序给每队缓存一份对象指针数组，然后扁平扫描，并按 8 个提前量预取对象的四条缓存行。
- 数组在以下情况重建：插入 / 删除钩子（`0x5E0C52` / `0x5E1CD8`，与 target_grid 同一对钩子，集合仅有的两个写入口）标脏，或集合头、大小变化；集合没变就跨步保留。rows 搬家、队伍数变化或换场景（FrameKey 高半）时全部标脏，保留容量。
- 对象的字段扫描时现读。
- d² 大于当前 best 的 d² 时跳过开方：sqrt 单调，跳过不会改变结果。
- Proteus 优先区开着、slot 被别的模块串接、或 functor 不是原版时，一律走原版遍历。

等价性由 `target_grid_test` 验证：在私有映射的 EDF.dll 上用真 walk 和真 slot 1 对照，57,445 次 result、best 位、count 全部相同；把加法顺序改成 `(dx²+dz²)+dy²` 会出 79 次不一致，测试变红。冷缓存计时（2600 敌，对象 0x3000 字节，打散）为 40 us 对 21 us 每次，快约 1.9–2.3 倍；**热缓存下扁平扫描反而慢 10–25%**（660×1500 全在缓存里：原版 5.0–6.0 对扁平 6.3–6.9 ms/步，扁平每成员多四条预取）。游戏里对象大且分散、两次索敌之间缓存已被其他工作冲掉，按冷缓存估算；实际收益以 perfrun 为准。Debug=1 时每 64 次抽 1 次跑原版对照（`TARGETGRID SEARCH MISMATCH`）。

**同次启动实测（2026-12-15，step9，`perfrun --flip`，ABBA 各两窗，ms/步）**：

| 开关 | 场景 | ai_update A / B | 插件 Think A / B |
|---|---|---|---|
| SoldierSearchFlat 1 / 0 | stress:100 | 23.88 / 23.30（扁平 +2.5%） | 22.60 / 21.66 |
| SoldierSearchFlat 1 / 0 | bench:2000 | 1.89 / 2.41（扁平 −22%） | 1.55 / 1.97 |
| TargetGridCell 8 / 32 | stress:100 | 25.10 / 25.42（持平） | 23.56 / 23.30 |
| TargetGridCell 8 / 32 | bench:2000 | 2.43 / 2.55 | 1.84 / 1.51（8 m 慢 22%） |

- 扁平扫描在 bench:2000 明显更快，在 stress:100 有 **+2.5% 的小幅回退**（与热缓存离线计时一致：stress 的人群密集、两次索敌间对象行仍在缓存里）。默认保持 `SoldierSearchFlat=1`，可热改为 0 走原版遍历。
- 取目标网格的 8 m 格子离线计时虽快，实战没有收益、bench 还更慢，默认格子改回 32 m（`TargetGridCell=32`，4~64 可热改，下一步建网格生效；任何格子大小答案都与原版一致）。
- 这两局 Debug=1 的影子对照：stress:100 862 次、bench:2000 1068 次士兵索敌，不一致 0；取目标影子对照不一致 0。
