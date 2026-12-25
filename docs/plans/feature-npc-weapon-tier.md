# 援军士兵：与玩家同数值的武器，低一档

> 需求与原话：[feedback-2026-11-08-npc-weapon-tier.md](../feedback/feedback-2026-11-08-npc-weapon-tier.md)；
> 任务乘员 / 救援机组 / X-Morph 步兵（2026-11-10）：[feedback-2026-11-10-crew-player-arms.md](../feedback/feedback-2026-11-10-crew-player-arms.md)。档位表（生成文件）：[npc-weapon-tiers.md](../notes/npc-weapon-tiers.md)。
> EDF.dll TimeDateStamp `0x678CCB46`，地址都是 RVA。H = 指令直接读到（`tools/edfre.py` 只读反汇编，2026-11-09 复核）；
> M = 有代码证据的推断；L = 推测。**没有开游戏实测。**

## 1. 原版机制（逆向复核）

| 地址 | 内容 | 级别 |
|---|---|---|
| `0x54E740` SetLevel | `+0x498` = 传入等级 × `game_object_level_adjust`；`0x54E85F call 0xD7AE0` → `+0x49C`（× 当前难度行 lv 区间按任务进度插值）；`0x54E902 call 0x118A4B0(obj,&8)` 置 `+0x1A` bit3 并调 `vt+0x30`（OnLevel） | H |
| `0x596820` 士兵 OnLevel | `0x59684B..0x596875`：HP = 耐久 × (`+0x49C`/10) 经 `0x59686D call 0xD7810`（友军 HP 系数）；`0x5968AE mov rcx,[GameData]` / `0x5968B5 call 0xD77B0`（xmm1 = `+0x49C`/10，友军攻击系数）/ `0x5968C8 movss [rdi+1CF0h],xmm0`。`0xD77B0` 全程序只有这一个调用点 | H |
| `0x59ABB0` 士兵每帧（`0x59B4A6..0x59B584`） | bit3 置位：xmm1 = `+0x1CF0`（自由小队掩护预算期再 ×常数）；否则 xmm1 = xmm8（1）。再 × `+0x398`，写给 `+0x1950` 表里**每一把**武器的 `weapon+0x788` | H |
| `0x594498..0x5944A9` 士兵构造的 `soldier_load_weapon` 循环 | `lea r8,[rbp+150h]`（8 字节星级）、`lea rdx,[rbp+188h]`（路径 std::wstring）、`mov rcx,r13`（human）、`call 0x58F360`。星级缓冲在 `0x59436A..0x59439B` 清 0 后 `memset(..,5,8)`：AI 模板的每把武器都按 5 星造 | H |
| `0x58F360` | 造武器并追加进 `+0x1950`；另一个调用点 `0x5A4484`（不是构造循环，不动它） | H |

所以一发子弹的伤害 = AmmoDamage × `weapon+0x788`，NPC 的 `weapon+0x788` = 友军攻击系数（难度行第 4 项 [1]）× 有效等级/10 × `+0x398`，
玩家（不在 AI 表）= 1 × `+0x398`。NPC 模板的 AI 武器是标量（`AiSoldierRifle01` AmmoDamage 5），玩家武器按星级插值。

## 2. 新规则

对**本插件造出的士兵**（`support_dispatch.cpp` 的步兵班、载具 / 运输机带来的士兵、X-Morph 步兵、海上救援机组，
以及 `mission_crew_support.cpp` 给任务载具补的乘员；单机与联机同一规则，基准玩家见 §2.4）：

1. **武器**：模板的主武器（`soldier_load_weapon` 第 0 把，14 个原版模板都是主武器；重装的第 1 把是 AI 盾，不动）换成 WEAPONTABLE
   的玩家武器，星级用叫援军玩家那把武器的星级（不是写死的 5）。
2. **攻击系数**：这样的士兵在 OnLevel 里拿玩家的 1，不拿难度的系数；于是 `0x59ABB0` 写出的 `weapon+0x788` = 1 × `+0x398`，
   与玩家同一规则。
3. **血量不改**：`0x59686D call 0xD7810` 不动，援军血量仍按原版随难度 / 进度缩放（维护者只说了伤害）。
4. 不改：原版任务脚本生成的友军；测试场行。这些仍是原版模板、原版规则。
   （2026-11-08 版本还把任务载具乘员、海上救援机组、X-Morph 步兵列为不改项；2026-11-10 维护者改为「拿玩家武器」，见 §2.4。）

### 2.1「低一档」（表驱动，`src/npc_tier.h`）

- 每个士兵种类带它那类武器的若干「系列」（`tools/gen_npc_tiers.py SERIES`：按 `docs/data/weapons.csv` 的类别 + 英文名正则；
  系列内按等级、再按 id 排序），生成 `src/npc_tiers.inc` 与 [npc-weapon-tiers.md](../notes/npc-weapon-tiers.md)。CI 用 `--check` 校验。
- **基准**：叫援军玩家当前兵种装备槽里（按槽顺序）第一把属于该种类系列的武器；没有就取已拥有（武器记录 owned 位）里等级最高的；
  还没有就取该种类等级最低的那把、0 星（新存档）。
- **低一档**：基准在系列里的前一型号，星级沿用基准的；基准是系列第一把：同型号、每项星级 -1（0 保持 0；全 0 就是它本身）。
- 星级来自 GameStatus 武器记录（`weapon_records.h`：u32 标志、8 字节星级，`docs/re/loadout-re.md`），上限 10。

### 2.2 实现

- `src/support_soldier.cpp`：
  - `RedirectCall(0x5944A9 → LoadWeaponHook)`：只在 `Spawn` 正在造一名带武器的援军时（`arming.on`），把**第一次**武器载入换成
    玩家武器路径 + 星级，并记下是哪个 human；`Spawn` 拿到对象后核对确实是它，否则删掉、不出动（不会退回模板武器）。
  - `RedirectCall(0x5968B5 → stub → CoefHook)`：stub `mov r8,rdi` 把士兵指针交给钩子；钩子只对本模块 `owned[]` 里登记为
    `armed` 的对象返回 1，其余（原版友军、敌人、本插件不带武器的士兵）原样调 `0xD77B0`。判据是插件自己登记的对象，不是地址特例。
  - 两个钩子同进同出；任一点字节不符就记一行日志、`SupportSoldierArmsReady()` 为 false，带武器的计划被 `Validate` 拒绝（不出动）。
- `src/npc_arms.cpp`：`LocalRequesterArms` 读本机玩家（GameStatus 槽 0）的当前兵种装备与武器记录，按 `PickArms` 给每个种类挑一把；
  `PreloadNpcArms` 在任务开始随原版预载排队；`NpcArmsLoaded` 在生成前确认武器已载入（`0x7A3780` 排队，再按文件读资源管理器的
  map / 加载中链表 / WorkThread，见 `docs/re/airdrop-vehicle-re.md` 3.3；不再用全局完成查询 `0x7A3600`），
  没载完返回 pending（事务等它），排不进就 refused。
- 单机：`support_dispatch.cpp` 离线路径规划后给每名士兵填 `arms`，等 `NpcArmsLoaded` ready 再生成。

### 2.3 背包武器的双重缩放

背包武器（`tools/support_loadout.py with_pack`）是 5 星的玩家武器，也在 `+0x1950` 表里，原来同样乘难度系数：炼狱下等于玩家 5 星 ×8–14。
背包只出现在援军步兵班的预设上（`CrewColour` 只有颜色，乘员没有背包），而这些士兵在新规则下都带玩家武器、拿系数 1，
所以背包武器也是 1 × `+0x398`，双重缩放消失。剩下一种情况：本机武器钩子没装上（字节不符，已记日志）时士兵退回原版、背包仍乘系数——
这属于「安装 / 版本坏了」，不另写补偿。

### 2.4 任务载具乘员、海上救援机组、X-Morph 步兵（2026-11-10）

维护者：「任务载具乘员、海上救援机组、X-Morph 步兵目前按原版规则，不拿玩家武器。改成拿玩家武器」。三类都走 §2.2 的同一对钩子
（武器载入换第 0 把、系数钩子对 `armed` 返回 1），只是「基准玩家」和「种类」要各定一条确定、各机一致的规则：

| 对象 | 基准玩家（谁的武器） | 种类 / 系列 | 载入时机 | 代码 |
|---|---|---|---|---|
| 任务载具乘员（`kMissionCrewCatalog`） | **造这份计划的机器的玩家**：单机 = 本机玩家；联机只有房主造（`Request` 要求 `OnlineHostOnly`）= **房主** | 乘员是步枪模板（`kSupportRangerResource` / `kSupportLeaderResource`）→ `rifle` 系列 | 房主 / 单机：本机玩家的武器在任务开始随原版预载（`PreloadNpcArms`）；`Request` 先问 `NpcArmsLoaded`，pending 就不派（`mission_crew.cpp` 下一帧再问）。客户端：`Hooks::prepare` 里 `NpcArmsLoaded` 载完才 READY | `mission_crew_support.cpp Build / Request / Apply / ValidateMissionCrewPlan` |
| 海上救援机组（救援目录项） | **落水求救的玩家**（请求发起者）：单机本机玩家；联机由求救的那台机器 `SubmitSupportRequest` 带上（不再对 `ownChannel` 例外） | 机组种类按 `SupportCfg().aircraftCrew`（默认步枪） | 单机 `RescueHere`：`GiveLocalArms` 后 `NpcArmsLoaded`，pending / refused 就不出动、写救援提示，`heli.cpp` 过重试间隔再叫；联机同援军（房主 BEGIN 前、各机 READY 前） | `support_dispatch.cpp RescueHere`、`support_net.cpp SubmitSupportRequest` |
| X-Morph 步兵（`SupportWeapon::xmInfantry`） | 叫援军的玩家（它本来就是援军调度叫来的） | 它的士兵 SGO 是游骑兵 `N601_COMMON_RANGER_AF` 换模型（`pylib/xm_infantry.py STOCK`，第 0 把是 `AiSoldierRifle01`），原作是机枪步兵 → **游骑兵突击步枪系列**，与 `rifle` 同表（`tools/gen_npc_tiers.py RANGER_RIFLES`） | 同援军 | 只改生成表；`KindArmed(xmInfantry)` 变 true，`LocalRequesterArms` 自动给它挑 |

- 为什么任务乘员用「造计划的机器」而不是「全体玩家里某规则」：乘员计划只有一个造它的人（房主），武器字随计划下发，
  各机只照做、不各自重算，不需要再约定玩家排序；房主没装武器钩子 / 预载不符（`LocalRequesterArms` 全 0）时乘员是原版模板，
  这时计划里本来就没有武器字，各机仍一致。客户端没有钩子而计划带武器：`ValidateMissionCrewPlan` 拒绝（不退回原版）。
- `LocalRequesterArms` 现在也要求资源预载（`0x7A3780`，字节同 `debug_spawn.cpp`，H；资源管理器布局字节见 `npc_arms.cpp kResSigs`）对得上：对不上就给不出武器、
  全 0（任务开始记一行日志），否则任务乘员会每帧被 `NpcArmsLoaded` 拒绝、一直刷日志。
- 共用的「把本机玩家的武器填进计划」收成 `npc_arms.h GiveLocalArms`（离线援军、离线救援、任务乘员三处）。

### 2.5 剑兵的两只手（2026-11-21）

玩家原话见 [feedback-2026-11-21-npc-mobility.md](../feedback/feedback-2026-11-21-npc-mobility.md)：「NPC剑兵(如果配装合适)增加冲跳(冲刺快速接喷射)」。
冲刺 / 推进跳是两只手武器的副功能（`SecondaryFire_Type` 5 / 4，[npc-mobility-re.md](../re/npc-mobility-re.md) §4），而在这之前**没有任何入口**
能让 NPC 剑兵一手冲刺、一手推进跳：§2 只换第 0 把（主手，WeaponSet 0），第 1 把（AI 盾，WeaponSet 1，type 6）一直是模板的；
调试召唤（`debug_spawn.cpp`）用原版模板；装备编辑器只能在 14 个 AI 兵种里选；换算参数 306 / 307 没有 NPC 入口。
10 轮实机 `hands:` 日志全是「中炮 / 霰弹 boost=set 0、打桩 dash=set 0」，从没有一名剑兵同时有两种。

**NPC 剑兵两只手从哪来（盘点）**

| 来源 | 主手（WeaponSet 0，`soldier_load_weapon` 第 0 把） | 副手（WeaponSet 1，第 1 把） |
|---|---|---|
| 原版模板（`N607_AIHEAVYARMOR_SC/SMC/SP/SSG`，`support_soldier.cpp kBodies`） | AI 武器（`AiHeavyCannon01` 等） | `AiHeavyShield01*`（盾，type 6）；SP 另有第 3 把 `AiHeavyDash01`（副武器槽的配件，冲刺 4 次，不在任何 WeaponSet） |
| 构造时的载入点 `0x5944A9`（`soldier_load_weapon` 循环，每把一次 `0x58F360`） | 插件 `LoadWeaponHook` 换成玩家武器 | 2026-11-21 起同一个钩子换第二次载入 |
| 本插件援军 / 乘员 / 救援（`support_net.h Unit::arms` / `Unit::offhand`） | 叫援军玩家的系列武器低一档（§2.1） | 见下 |
| 调试召唤、原版任务友军、测试场 | 模板 | 模板（不改） |

**规则**（`src/npc_tier.h PickHands`，纯逻辑）：

1. 叫援军玩家的**剑兵配装**（GameStatus 兵种 3 的 6 格的前 4 格 Slot1L / 1R / 2L / 2R，`docs/re/loadout-re.md` 1.2；**不论他当前玩什么兵种**，
   GameStatus 每个兵种各存一套）里，按 1L、1R、2L、2R 的顺序找第一把属于该剑兵种类系列的武器（§2.1 的基准，剑兵种类只看这 4 格）。
2. 找到了：取**它所在的那组**（1L+1R 或 2L+2R）。主手 = 它的低一档（§2.1）；副手 = 同组另一格的武器，**同型号**、星级各 -1
   （与系列第一把的低一档同规则；副手型号是玩家自己选的，不按系列降型号）。那一格空着或不是剑兵手持武器：没有副手（模板的 AI 盾保留）。
3. 没找到（基准来自「已拥有最高」或「最低 0 星」）：只有主手，副手不给，AI 盾保留。
4. 玩家能控制的方式就是摆配装：**想要冲跳的援军，就在剑兵的同一组里放一把冲刺武器（如爆破长枪）和一把推进跳武器（如德克斯特霰弹、
   加农重炮系列），然后叫那把系列武器对应的剑兵种类**。例：1L 德克斯特自动霰弹枪（773）、1R 爆破长枪（715）→ 叫「重装·打桩」，
   援军主手长枪（冲刺）、副手霰弹（推进跳）；叫「重装·霰弹」则主手霰弹、副手长枪。
   为什么不按「哪组有冲刺 + 推进跳」自动挑：武器的 `SecondaryFire_Type` 在武器 SGO 里，只有造出来的武器对象上才读得到（`+0x690`），
   离线表（`docs/data/weapons.csv`）没有这一列；按槽顺序的规则确定、各机一致，玩家看配装就知道援军拿什么。
5. NPC 的哪只手冲刺 / 推进跳仍由 `FencerMove` 每帧从两只手的武器读出（`npc_mobility.h Effective`），不是这里决定。

**预设 / ini 指定两只手**（`src/support_loadout.h ParseSupportPreset`）：`SupportPreset_<KEY>=兵种[@主色[:副色]][#右手:左手][+背包][*人数]`，
`#右手:左手` 是两个武器表行号（`docs/data/weapons.csv` 的 id），必须都是剑兵手持武器（类别 200–205，`src/npc_tiers.inc kFencerHands`，216 把，
由 `tools/gen_npc_tiers.py` 生成）、只用于剑兵种类、两只都要写。右手进 WeaponSet 0（模板主武器位），左手进 WeaponSet 1（替换 AI 盾）。
例：`SupportPreset_SQUAD=pilebanker#715:773*4`。

- 预设来源：和颜色 / 背包同一个（`support_dispatch.cpp PlanCfg`，`SoldierVariant` 与 `PresetHands` 共用），不会出现颜色来自一份配置、两只手来自另一份。本分支里它是规划机本机的配置（单机 = 本机；联机 = 房主 ini）。**与 `claude/worldmap-room-loadout` 的合并点**：那边的 `PlanCfg` 在房主规划某成员的呼叫时返回该成员公布的配置，合并时保留那边的定义、删掉这边的，两只手随之改为呼叫者的预设。
- 星级：**造计划那台机器的玩家**（单机 = 本机；联机 = 房主）该武器记录的星级，各 -1（`npc_arms.h PresetHandArms`）；没有记录 = 0 星。合并 worldmap-room-loadout 后预设来自呼叫者、星级仍是房主的记录（`RequesterArms` 只带每种类一把挑选武器，不带预设手的星级）。
- 写了 `#` 的座位不再按第 1–3 条挑；构成面板把那个座位改成别的兵种时，`#` 随之失效（`PresetHandsFor`，同颜色规则）。
- 不是外观：不生成文件、不进 64 位 variant，走单位的武器字（下面「联机」）；`#` 与颜色可以同写（只有颜色要生成文件）。
- 本机武器钩子 / 预载不在（`PresetHandArms` false，记一行日志）：这名士兵退回叫援军玩家的挑选，不会半装备。
- 安装器菜单 8 的编辑器（`tools/support_loadout.py parse_preset / format_preset`）同语法同结论（`tests/support_loadout_ini_test.py` 对照 C++）。
- 房间内配置菜单（`src/room_menu.h`）目前**不显示**这个字段，但读入、增删座位、换兵种（仍是剑兵时保留，改成非剑兵时清掉）、保存时都原样保留，
  不会把 ini 里的 `#` 丢掉。

**给房间 / 编辑器界面的接口**（另一个会话在做房间内 NPC / 挂载界面，这里只提供数据层）：

- 数据：`SupportPreset::hands[i]`（`FencerHands{right,left}`，武器表行号，`-1` = 没指定；`On()` 两只都有）。合法性 `HandsFit(hands, kind)`；
  可选武器全集 `npctier::kFencerHands`（`{id, WEAPONTABLE 名}`，按 id 排）；显示名可按 id 查 `docs/data/weapons.csv` 同源的武器文本。
- 读写：`ParseSupportPreset` / `SerialisePreset`（`#R:L` 放在颜色之后、背包之前）/ `SamePreset`（比较含两只手）；保存走既有的
  `loadout_store.h SaveSupportLoadout(s)`（`LoadoutField::preset`），不需要新键。
- 界面要加的只是「每名剑兵一栏：左右手各选一把 `kFencerHands` 或『按玩家配装』（-1）」；改成非剑兵时清空（`ChangeSoldier` 已做）。

**实现**：

- `support_soldier.cpp LoadWeaponHook`：`Arming` 记两份载入；同一个 human 的第 1 次载入换主手、第 2 次换副手（有副手时）。`Spawn` 核对
  「替换次数 = 应替换次数且是同一个 human」，否则删掉、不出动（模板只有一次载入时也是这样，绝不退回 AI 盾）。成功时记一行
  `SUPPORT soldier <模板>: hands <主手 id> (set 0) / <副手 id> (set 1)`。系数钩子不变（整名士兵 armed → 1）。
- `npc_arms.cpp`：`LocalRequesterArms` 额外读兵种 3 的 4 格，按 `PickHands` 填 `RequesterArms::offhand[k]`（`Debug=1` 下日志
  `SUPPORT arms: kind <k> gets weapon <id> stars <hex>, second hand <id|65535> stars <hex>`）；`PreloadNpcArms` 与 `NpcArmsLoaded` 两只手都预载 / 按需载入。
- `support_dispatch.cpp PresetHands`：离线 / 房主规划时给写了 `#` 的座位填两只手；`GiveLocalArms`（离线、救援、任务乘员）与
  `Session::Advance`（联机）对「主手、副手都已填」的士兵保留规划器给的，其他士兵照旧填请求者的（现在含副手）。
- 校验：主手对剑兵种类放宽为「任意剑兵手持武器」（`UnpackArms` / `MainSgo`，预设的右手不一定在该种类系列里）；副手只许剑兵种类、
  只许剑兵手持武器、必须有主手（`UnpackHand`、`support_protocol.cpp UnitArms / ValidArms`）。

**306 / 307 换算参数**：它们是 `custom_parameter` 键，只由第 82 槽 `0x567690` 从**副武器**（支援装备 / 配件，`h+0x1A00`）读进 `+0x2082` / `+0x2083`
（[npc-mobility-re.md](../re/npc-mobility-re.md) §4.5）。援军剑兵不带玩家的支援装备，模板的配件只有 SP 的 `AiHeavyDash01`（冲刺次数），实机 `hands:` 日志
`convert=0/0`，所以两只手的武器原始类型就是实际效果，按装备本来就正确，不需要另设。玩家自己装了 306 / 307 的支援装备时，援军的手与玩家
本人的冲刺 / 推进跳分配可能不同（援军按武器原始类型）——这是有意的：援军没有那件装备。

### 2.6 武器等级封顶（2026-12-14）

用户：「让npc不拿满级武器用了」「全军出击更注重npc的协同作战，而不是单打独斗」。选出的武器（含剑兵副手、指挥官基准武器）的界面等级不得高于**本关援军等级**（`support_level.h`，同 §4.1 的火力等级：难度 + 任务进度）。

- 界面等级 = 表等级 × 0.25 × 100 取整（`npctier::UiLevel`，等价 `level/40`）。
- 超过时沿系列取**前一型号**，直到不超；系列第一型仍超：按「低一档」的星级规则每项星级 -1（只一次，已被 TierDown 减过的不重复）。星级沿用玩家的。
- 不属任何系列的预设手持武器（玩家自己指定的）不封顶。取不到援军等级（不在任务中）时不封顶。
- 开关 `NpcWeaponLevelCap`（默认开）；`npc_arms.cpp ReadPlayer` 填 `Inventory::levelCap`。单机、联机同一规则：选择在叫援军的那台机器（发起方）上做，随请求发出，不用另外同步。
- 测试：`tests/npc_tier_test.cpp` 的 `Cap()`。

## 3. 联机

- 发起方决定：`SubmitSupportRequest` 调 `LocalRequesterArms`，`RequesterArms`（每种类一个 64 位字：bit63 有、bit0-15 武器 id、
  bit16-47 8 个星级各 4 位）放进请求消息原本全零的 unit 字段（每种类 6 字节：u16 id，0xFFFF 无；u32 星级）。
- 房主规划后由 `Session::Advance` 给每名士兵填它种类的那个字（规划器不填）；每条 unit 消息带上（低 32 位在 request 字，高 32 位在末尾保留字）。
- 每台机器 `Hooks::prepare`（`NpcArmsLoaded`）确认武器已载入才 READY；房主自己也在 BEGIN 前问一次（先派生 NetId，只派生一次）。
- 编解码校验：武器必须是该种类系列里的、星级 ≤10、无关位为 0；载具不带；BEGIN 不带。
- 支援线协议仍是 v2；**房间协议 `kAllForcesRoomProtocol` 7 → 8**（`src/mod_room.h`），旧版本不能进房。
- 2026-11-10（§2.4）：**房间协议 8 → 9**。任务乘员的预备计划（`SubmitPrepared`，`t.external`，`Session::Advance` 不覆盖它的 `arms`）
  每个 unit 消息带房主挑的武器字；8 的客户端会无视它造原版士兵（各机不一致），且会拒绝 X-Morph 种类的武器字，所以升版拒旧。
  救援请求现在也带求救者的 `RequesterArms`。线格式不变（支援线仍 v2）。
- 2026-11-21（§2.5）：**支援线 v2 → v3**（`support_protocol.h kVersion` 3，`kWireSize` 176 → 200）。剑兵副手放在新增的 24 字节尾部：
  请求消息 = 四个剑兵种类（重炮、中炮、打桩、霰弹，`kOffhandKinds`）各 6 字节（u16 id，0xFFFF 无；u32 星级）；单位消息 = 该单位的
  `Unit::offhand`（u64，原来不上线的 `spare` 位，大小不变），其余 16 字节为 0；其他消息尾部全 0，解码逐字节校验。
  请求原有的 104 字节单位区只剩 14 字节，放不下四个副手，所以加长而不是挤进别的字段。
  房间协议仍是 **11**：11 是本分支里开镜散布那一步升的、还没有任何发布版，这次并在同一步（`mod_room.h` 注释已记）；旧版的
  支援消息长度不同，解码直接丢弃，房间协议把旧版挡在门外。预设的两只手由房主规划器填进单位（各机照单位造，不各自读 ini）。

## 4. 载具与战机

| 对象 | 生成顺序 | 火力是否随难度 | 依据 |
|---|---|---|---|
| 援军地面载具（`support_spawn.cpp`） | CreateObject → `ApplyMissionSetup`（slot 46 → `0x62F800`）→ SetTeam → SetLevel(1) | 否（M） | `0x62F800` 在 bit3 未置时 `+0x678` = setup 伤害倍率 × 1 × `+0x67C`；车辆 OnLevel（`vt+0x30` = `0x6731C0`，经 `0x62E770`）不重算 `+0x678`（H）；之后是否还有别的路径重跑 setup 未逐一核对 |
| 援军飞机 / 直升机（`jet_spawn.cpp PrepareSupportAircraft`）、发射的战机（`SpawnJet`）、潜舰母舰（`subcarrier.cpp`） | CreateJet → SetTeam → `LevelVehicle`（SetLevel 1，置 bit3）→ `PrepareNpcVehicle`（`ApplyMissionSetup`）/ RideAi 的 setup | **是**（H 指令，M 顺序） | bit3 置位时 `0x62F89E..0x62F8CC`：xmm7 = `+0x49C`/10，xmm6 = `0xD7870`（友军攻击系数，全程序唯一调用点 `0x62F8CC`）；`0x62F9AA` `+0x678` = xmm6 × xmm7 × setup 伤害倍率；`0x633842` 建武器存进槽 `+0x40`，每帧 `0x630446` `weapon+0x788 = veh+0x398 × 槽+0x40` |
| 玩家呼叫的载具 | 请求的 setup（`tools/call_weapons.py vehicle_sgo`：`[耐久, 伤害] = request_tier(曲线, 等级)`），不 SetLevel | 否 | `+0x678` = request_tier 伤害倍率 × `+0x67C` |

2026-11-08 的结论（当时没改代码）：援军飞机类的火力受难度 + 进度缩放，地面援军载具（静态看）不受。当时没改的原因：
`+0x678` 的耐久与伤害共用同一个等级项 xmm7，只换 `0xD7870` 的返回值去不掉等级项，要么得返回「目标 / 等级」这种补偿系数（违背根因规则），
要么改生成顺序（setup 在 SetLevel 之前）——那会同时改掉血量缩放（维护者只要求改伤害），且 SetLevel 同时承担 AI 表登记，
飞机的 setup 还会被 RideAi（`0x633063` → slot 46）再跑一次，顺序依赖要实机确认。建议的做法（待维护者确认后另开分支）：
援军飞机的 SGO（`pylib/vcobjects.py JET_TIER`）按对应玩家呼叫的等级取 `request_tier` 倍率，生成顺序改为「setup → SetLevel」，
血量是否随之改为玩家曲线需要维护者决定。2026-11-10 维护者定了等级来源，实现见 §4.1（没有改生成顺序，也没有用补偿系数）。

### 4.1 援军载具与战机的火力按等级（2026-11-10）

维护者原话见 [feedback-2026-11-10-air-support-level.md](../feedback/feedback-2026-11-10-air-support-level.md)：「援军载具和战机的火力 改成根据等级来。
这个等级是类似联机模式的那个，等级会随着难度变化」。只改火力，血量维持原样。

**等级（`src/support_level.h SupportLevel`）**：原版联机剧情（`DEFAULTPACKAGE/CONFIG.SGO` ModeList `GameMode_OnlineScenario`）
成员 7[难度] 的元素 6，也就是联机房间的武器等级上限（[weapon-level-cap-re.md](../re/weapon-level-cap-re.md) §1，H：本机 Root.cpk 读出、
`EDF.dll 0xE2710` 逐条读过）。原始值是「界面等级 / 25」，按任务在列表中的位置（`0xD7B60` = `GS+0x48` / (任务数 − 1)，H）插值，
`0xE2710` 的算法逐步照抄（进度夹到 [0, 1]、`floorf`、最后一格直接取末元素、×0.25×100 截断）：

| 难度（`GS+0x4C`） | 元素 6 | 首关等级 | 末关等级 |
|---|---|---|---|
| 简单 / 普通 | `[0.1, 1.1]` | 2 | 27 |
| 困难 | `[0.2, 2.1]` | 5 | 52 |
| 硬核 | `[1.4, 3.1]` | 35 | 77 |
| 炼狱 | `[2.4, 3.2, 3.999, 3.999]` | 60 | 99 |

不论当前是哪个模式（离线剧情、任务包、EDF5 战役），都用联机剧情这张表（维护者说的「联机模式的那个」）；进度是当前模式自己列表里的位置。
联机：难度与任务序号全房间相同，每台机器自己造的援军副本算出同一个等级，不需要额外同步字段。

**伤害倍率（`LevelDamage`）**：= `tools/call_weapons.py request_tier(曲线, 等级 / 25)` 的伤害列，即玩家呼叫同等级的这种载具时它带的倍率：

| 援军 | 曲线 | 原版请求 |
|---|---|---|
| 援军飞机 / 直升机、出击的战机、发射的战机（`SpawnJet` 友军）、潜舰母舰放出的 | N9 Eros（`EROS_REQUESTS` eWeapon394..399） | 插件所有飞机呼叫都用这条（`request_family`） |
| 布莱克战车（`V505_TANK_MISSION`） | Blacker（`GROUND_VEHICLES['drill'].family`，EWEAPON418/421/425/428/433） | 伤害列（第 1 项是耐久列，不用） |
| 救援装甲运兵车（`V507_RESCUETANK_AI`） | Grape（EWEAPON400/404/408/411/414/415，都带 `v507_rescuetank.sgo`） | |
| 民用轻卡 | 无武器，不处理 | |

三条曲线的点与联机上限表写死在 `support_level.h`，`tools/selftest.py support_level_tables_match_the_game` 有游戏时从本机 Root.cpk 读出逐项比对（无游戏只比族）。

**写法（`src/support_firepower.cpp`）——只改伤害、不碰血量、不用补偿系数**：

- 生成时（setup 之前）`MarkSupportFirepower(载具, 曲线)` 登记（ObjRef，按控制块判活，任务开始清空），**登记时就取好等级与倍率**：
  一个任务内难度与任务位置不变，之后每次 setup 写同一个值；取不到等级的载具在登记这一步就被拒绝，不会出现「setup 已按原版写完、再写等级失败」而留在原版缩放上的情况。
- 每次 mission setup（`real_driver_native.cpp` / `support_spawn.cpp` 的 `ApplyMissionSetup`，slot 46 → `0x62F800`）之后，
  `ApplySupportFirepower` 对登记过的载具直接写 `+0x678 = 登记时的 LevelDamage × +0x67C`（`+0x67C` 构造时 1.0，`0x6295FA`，H；即未置 bit3 分支的规则，
  玩家呼叫载具走的就是这条），并把每个武器槽 `+0x638[i]`（数量 `+0x648`，步长 0x48）的 `+0x40` 改成同值——setup 建武器时把
  `+0x678` 抄进槽 `+0x40`（`0x633842` 读、`0x633936` 写，H），每帧 `0x6303C4..0x63044E` `weapon+0x788 = veh+0x398 × 槽+0x40`（H），所以两处都要写。
- 飞机仍先 SetLevel(1)（bit3），setup 照原版算血量（`耐久 × setup 耐久 × 0xD78D0 友军 HP 系数 × 等级项`）；setup 写的 `+0x678` 随即被覆盖。
  生成顺序不变，血量与原版一致；不需要「目标 / 等级」这种补偿系数，也不 hook `0xD7870`（它仍服务原版任务友军）。
- 插件把原版 RideAi 槽换成自己的 `RideHook → PrepareNpcVehicle → ApplyMissionSetup`（`mission_crew.cpp`），所以援军飞机没有绕过这一步的 setup 路径（M：
  `0x633063` 的原版 RideAi 不再被调用；`0x633280` 一类别的 setup 入口只用于调试生成）。
- 登记失败（`0xD7B60` 特征码不符、取不到等级、登记表 256 满、对象已死）：生成路径删除该载具，日志一行，不退回原版缩放。
  地面援军（`SpawnSupportVehicle`）只拒绝这一台，不把这种载具标成坏资源（表满是暂时的）；`0xD7B60` 特征码不符时
  `SupportVehicleReady` 对布莱克 / 运兵车直接答「不可用」（轻卡没有武器，照常）。
  空投（`airdrop.cpp VehicleStep`）的车是原版集装箱造的：登记失败时不跑 setup（与原有的 setup 失败同一处理：日志「its mission setup FAILED」，
  车留在原地、没有建武器），插件不在集装箱的流程中途删除它。
  写入失败只剩武器槽不可读 / 访问异常（对象已坏），此时 setup 报失败。
- `SpawnJet` 的 `team` 不是友军时不登记，仍按原版（目前所有调用者都用默认的友军）。
- 之后不会再有绕过 `ApplySupportFirepower` 的 setup（H，2026-11-10 复核）：空投集装箱在 `VehicleStep` 之后写 `+0x67C = 等级`（`0x5E904E`，插件传 1.0），
  设定文字为空（`+0xC48`）且设定值类型为 0xFFFF（`+0xC68`，插件传空设定）时跳过它自己的 slot 46（`0x5E9054..0x5E906A`）；
  快照 `0x62FBF0` 只在 `+0xE30 == 2`（`0x633280` / 快照自身写入）时重跑 slot 46（`0x630153..0x63017A`），`+0xE30 == 1` 走 RideAi 槽（已换成 `RideHook`），
  援军载具不写 `+0xE30 = 2`。布莱克 / 运兵车 / 506 / 409 / 410 / 直升机基类的 slot 46（`0x61B060` / `0x61C430` / `0x61B770` / `0x64B3C0` / `0x64DA60` / `0x6530E0`）
  都是先基类 setup 再 `0x633330` 建武器（H）。全程序读 `[reg+0x678]` 的指令里，除 `0x633842` 外只有 `0x6054D5`（函数 `0x605150`，
  由 `0x607DB0` 当回调登记、`0x601DBF` 调用），它不在上述 slot 46 的直接调用里（M：没逐层展开间接调用）。

**房间协议 `kAllForcesRoomProtocol` 8 → 9**：每台机器各自造援军副本，旧版副本按旧规则打伤害，结果不一致，所以旧版不能进房。

**待实机确认**：`DamageStats=1` 下援军飞机 / 直升机 / 布莱克 / 救援装甲车每发伤害 = 武器 SGO 伤害 × 日志 `SUPPORT firepower ... damage x` 值；
各难度首关 / 末关日志里的 `level=` 与上表一致；血量与改动前相同。

## 5. 测试

- `tests/npc_tier_test.cpp`：档位表形状（每系列唯一首型号、前一型号同系列不高于本型号）、低一档规则、基准选择（装备 > 已拥有最高 > 最低 0 星）、
  64 位打包与校验、CreateObject 路径。
- `tests/support_soldier_test.cpp`：带武器的士兵只换第 0 把武器、星级是请求的；第二把（重装 AI 盾）不动；不带武器的照旧；
  系数钩子只对插件登记为带武器的士兵返回 1，原版 / 其他士兵走原函数；别种类武器、载入没生效、钩子没装上都不出动。
- `tests/support_protocol_test.cpp Arms()`：请求 / unit / BEGIN 的编解码与非法值拒绝、支援线仍 v2、三机房间里每台造出同样武器、
  房主 BEGIN 等武器载入、载入失败则拒绝并通知请求方。
- `guards/src/player_identity_guard.rs`：房间协议号 9（§2.4 与 §4.1 同一次升版）。
- 2026-11-10（§2.4）：`tests/mission_crew_support_test.cpp`（乘员每席带造计划机器的步枪武器、载具不带；单机载入中不派 / 载不了不派且不退回原版；
  房主载完才提交事务；客户端照房主的武器造、没钩子拒绝；没挑出武器则原版）；`tests/support_dispatch_test.cpp`（单机救援的驾驶员与炮手各带本机玩家
  该种类的武器、载入中 / 载不了都不出动）；`tests/support_protocol_test.cpp ExistingArms()`（房主的乘员预备计划在三机房间里各机武器一致、
  各机都问过载入、别种类武器拒绝）与 `Arms()`（X-Morph 步兵的步枪武器字往返、长矛拒绝）；`tests/npc_tier_test.cpp`（每个种类都带武器；
  X-Morph 行与步枪行逐行一致、同一玩家挑出同一把）。
- `tests/support_level_test.cpp`：等级表（各难度首末关、单调、`0xE2710` 的夹取 / 插值 / 无上限）、三条请求曲线插值与两端保持。
- `tests/support_spawn_test.cpp`：地面援军在 setup 前登记、setup 后写火力；坦克 Blacker、运兵车 Grape、轻卡不登记；登记 / 写入失败即拒绝（含空投路径）。
  登记失败的坦克在 setup 前删除、不影响下一台；`0xD7B60` 不符时有武器的地面援军不可用、轻卡可用。
- `tests/support_firepower_test.cpp`：`support_firepower.cpp` 本身（私有映像、`0xD7B60` 用带原版序言的桩）：登记时取等级、之后改难度不影响；
  `+0x678` 与每个武器槽 `+0x40` 写成同值、槽数之外不动；未登记的不动；无等级拒绝；同地址重登记替换；槽数异常报失败；表满拒绝、死对象槽复用、任务开始清空。
- `tests/real_driver_native_test.cpp`：spawned setup 之后恰好调一次火力步骤。
- `tools/selftest.py support_level_tables_match_the_game`：表与本机游戏数据一致。
- 2026-11-21（§2.5）：`tests/npc_tier_test.cpp Hands()`（216 把剑兵手持武器表、主手放宽 / 副手只许剑兵、`PickHands` 取系列武器所在组的另一格为副手、
  旁边空 / 非手持武器 / 只在别的兵种槽 / 只是已拥有时不给副手、预设手的星级）；`tests/support_loadout_test.cpp` 与 `tests/support_loadout_ini_test.py`
  （`#R:L` 语法与拒绝项两边同结论、Python 行号表 = `kFencerHands`、只写两只手不生成文件）；`tests/room_menu_test.cpp`（房间菜单拼写保留 `#R:L`）；
  `tests/support_soldier_test.cpp`（第 0、1 次载入换成主手、副手；没副手 AI 盾保留；模板只载一次时删掉）；`tests/npc_arms_test.cpp`（两只手都排载入、
  副手单独 / 非剑兵武器拒绝、从剑兵配装读出两组、`PresetHandArms`）；`tests/support_protocol_test.cpp FencerHands()`（v3 尾部编解码与拒绝项、
  三机房间各机两只手一致、规划器给的预设手保留、只给主手时仍按请求者）；`tests/support_dispatch_test.cpp`（离线预设座位用预设手、其他剑兵用玩家两手、
  步枪只主手、预设手给不了时退回玩家挑选）；`tests/support_soldier_native_audit.py`（有游戏时：四个剑兵模板第 1 把是盾、WeaponSet 1 = 下标 1）。

## 6. 需实机确认

- 换上的玩家武器在 AI 士兵手里能正常开火（AI 用的射程 / 弹道参数来自武器本身；翼人能量、重装双手武器等）。
- `DamageStats=1` 下同一把武器在玩家手上与援军手上每发伤害一致（简单 / 炼狱 × 首关 / 末关）。
- 任务中途叫援军时武器按需载入（`NpcArmsLoaded` pending → ready）不卡顿；联机三机各自载入后同时出现。
- §2.4：任务载具乘员换了武器后仍能正常登车、在车上开火 / 下车后用玩家武器；联机客户端载入房主的武器后乘员同时出现。
- §2.4：救援直升机的驾驶员 / 炮手拿玩家武器后炮手座（门炮）照常开火；X-Morph 步兵的动力装甲模型拿玩家步枪时握持姿势正常。
- §2.5：两只手都是玩家武器的剑兵能正常持握、开火（WeaponSet 1 原来是盾）；`Debug=1` 下 `FENCERMOVE <h> hands: dash=set 0 … boost=set 1 … convert=0/0`，
  远距离移动时出现 `FENCERMOVE <h> dashjump why=way …`；联机三机的援军两手一致。
