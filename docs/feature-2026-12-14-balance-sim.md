# 平衡模拟器 edf6sim（2026-12-14）

用户原话见 [feedback-2026-12-14-npc-goal-balance-sim.md](feedback-2026-12-14-npc-goal-balance-sim.md)。目的：自制地图上怪物和友军 NPC 的数量、等级、站位要调平衡，实机一局局打太慢；用一个无画面的批量对局模拟器先在离线环境把「友军不带玩家大概多少胜率、带上玩家多少、玩家打了多少伤害」跑出来，实机只做校准和最后验收。

它**不是**游戏的复刻：弹道、动画、物理、AI 细节都被简化成概率和规则。结论只能当「趋势」和「相对比较」用（见末尾「哪些结论不能信」）。

## 一条命令

```bat
cd sim
cargo run --release -- compare examples\lane_houses.json --runs 1000
```

输出基准与变体 `two_houses`（防线前加两栋房子）的对比：每组 1000 局、同一批种子，标出显著变化。本机实测（16 逻辑核、默认 8 线程）：该场景 1000 局约 1.7 s（单线程约 10 ms/局，约 90 个单位、2 分钟对局）；Steel Tide 导出场景（累计约 1100 个单位、同时存活约 350→100、15 分钟上限）单线程约 0.1 s/局（提速前 0.22 s，见「性能」）。

子命令：

| 命令 | 作用 |
| --- | --- |
| `check 场景.json…` | 只校验，打印任务等级、援军界面等级、双方战力 |
| `run 场景.json [--variant 名]` | 跑一个场景（默认基准），打印全部指标 |
| `compare 基准.json [别的.json…]` | 基准对各变体（文件里的 `variants` 自动展开；多个文件时第一个是基准） |
| `sweep 场景或目录… --sweep /路径=v1,v2,…` | 对一批场景扫一个参数，每个取值每关一行，末尾给各取值的意图偏差合计 |
| `suite 目录` | 目录下每个 `*.json` 当一关，出按关卡的总表 |

共用参数：`--runs N`（默认 200）、`--seed S`（默认 1）、`--jobs J`（默认逻辑核的一半）、`--players auto|on|off`、`--set /路径=值`（可多次，跑前改场景）、`--json 输出.json`（完整结果）。

- 场景里有 `players`（玩家替身）时 `auto` 会各跑一组「无玩家」「有玩家」；没有友军 NPC 的关（玩家单干）只跑有玩家。
- 每局种子 = f(总种子, 局号)；同一总种子下基准和变体用同一批种子（共同随机数），对比更灵敏。结果与 `--jobs` 无关（测试覆盖）。
- Git Bash 里写 `--set /knobs/enemy_hp=2` 会被 MSYS 改成 Windows 路径，先 `export MSYS_NO_PATHCONV=1`，或在 cmd / PowerShell 里跑。

## 场景格式（`version: 1`）

JSON，未知字段直接报错（报出字段路径）。完整例子见 `sim/examples/`（数值都是自拟的示例，不是游戏数据）：

- `lane_houses.json`：四个班守防线，蚁群分波压上；变体 `two_houses` 在防线前加两栋房子。
- `hill_hold.json`：守山头，高度区、可破坏掩体、援军坦克的界面等级伤害曲线、脚本改派（`set_base`）、玩家指令（`order` / `cancel_order`）、三个旋钮变体。
- `levels/m01..m03.json`：一组三关（友军优势 / 势均力敌 / 玩家单干），给 `suite` 和 `sweep` 演示。

顶层字段：

| 字段 | 内容 |
| --- | --- |
| `sim` | `dt`（步长，默认 0.1 s）、`grid_cell`（寻路格，默认 4 m）、`heat_cell`（阵亡热点格，50 m）、`retarget`、`path_refresh` |
| `level` | 难度、进度或任务等级、各系数，见「等级」 |
| `knobs` | 全局旋钮，见「旋钮」 |
| `intent` | 设计意图，见「设计意图」 |
| `map` | `bounds [x0,z0,x1,z1]`；`obstacles`（`center`、`size`、`angle_deg`、`height`、可选 `hp`：可被爆炸打掉）；`heights`（高度区，只影响视线）；`points`（命名点）；`routes`（点名或坐标的折线） |
| `unit_types` | 每个类型：`hp`、`speed`、`radius`、`flying` / `altitude`、`sight`、`scaling`（缩放类别）、`vehicle`、`weapons`、`melee`、`down`（倒地 / 救援）、`revives`（会去救人）、`behavior`（auto / melee / ranged）、`keep_range`、`fire_while_moving`、`regen` |
| `weapons[]` | `damage`、`pellets`、`magazine`、`interval`、`reload`、`range`、`min_range`、`speed`（不写 = 即中）、`spread_deg`、`blast_radius`、`friendly_fire`、`targets`（any / ground / air） |
| `squads` | 小队的自带目标（基础目标）`goal` |
| `placements[]` | `name`、`side`（friend / enemy）、`unit`、`count`、`at`（点名或坐标）、`spread`、`squad`（默认 = name）、`groups`、`level`（脚本等级倍率，原版 CreateEnemy 第 3 个参数）、`trigger`（`time`，`group_below: {group, count}`）、`repeat`（`interval`、`times`） |
| `players[]` | 玩家替身：`unit`、`at`、`policy`（follow_main / focus_threat / hold）、`retreat_hp` |
| `commands[]` | 时间轴上的指令：`set_base`（脚本改派基础目标）、`order`（玩家指令 `{kind: move / guard / attack_move, at}`）、`cancel_order` |
| `victory` | `time_limit`、`on_timeout`（friend / enemy / draw）、`friend` / `enemy` 条件（annihilate / hold{point, radius, seconds} / players_dead），任一满足即胜 |
| `variants[]` | `{name, patch: [...]}`，patch 是 JSON Patch 的 `add` / `replace` / `remove` 加 `scale`（数值乘一个倍数） |

基础目标 `goal.kind`：`none`（自由小队，友军不写时的默认）、`follow`（招募小队：跟玩家替身）、`hold{point, radius=30}`、`advance{route / points（合计 ≤ 8）, radius=30}`（到点且点上没敌群算到达，全部到过守最后一个）、`escort{squad, radius=30}`、`hunt`。support / regroup 不是基础目标，由规则自选。敌军小队默认 `hunt`。

### 变体

```json
"variants": [
  { "name": "two_houses", "patch": [
    { "op": "add", "path": "/map/obstacles", "value": [] },
    { "op": "add", "path": "/map/obstacles/-", "value": { "center": [-25, -55], "size": [34, 14], "height": 12 } } ] },
  { "name": "more_ants", "patch": [ { "op": "scale", "path": "/placements/4/count", "value": 1.5 } ] },
  { "name": "hp_x1.5", "patch": [ { "op": "add", "path": "/knobs", "value": { "enemy_hp": 1.5 } } ] }
]
```

路径不存在、数组越界都报错并指出是哪条 patch。

## 友军「自带目标」规则

**`sim/src/goal.rs` 与 `src/npc_goal_logic.h` 对应，改一边必须改另一边**（规则表见 [feature-2026-12-14-npc-goal.md](feature-2026-12-14-npc-goal.md)）。常量、Pick / Step 的顺序、滞回、拴绳逐条照搬；`goal.rs` 的单元测试照搬 `tests/npc_goal_logic_test.cpp` 的全部情形（玩家指令优先、放手取最新目标、推进顺序、支援 / 收拢滞回、搜剿、护送、敌群汇总、拴绳：连续 40 次重算不越界、两队互援不来回跑、出拴绳立即回位、招募小队），输入输出一致。

每个友军小队有**基础目标**和**当前目标**（每 1 s 一次 `step`，带滞回）。从高到低：

1. 玩家指令（`order`：move / guard / attack_move）：压过当前目标（C++ `Effective`）。指令期间 `step` 照常跑，推进点被走过也算完成；`cancel_order` 后取最新的当前目标，不走回头路。
2. follow 基础目标：一直跟玩家，不支援、不收拢。
3. 收拢（regroup）：自由基础目标（不是 follow / escort）的兵力（存活血量和 / 历史最高）< 0.35 进入；回到 0.6，或在收拢点 20 m 内不交火待满 15 s（此时以当前兵力为新基准）退出。收拢点：400 m 内最近的平静友军（压力 < 0.4）> 守点 / 推进的上一点 / 护送对象 > 自己的待命点。
4. 支援（support）：自由基础目标、兵力 ≥ 0.6、没出拴绳时：正在支援的友军压力仍 ≥ 0.4 且在 250 m 内就继续；否则自己没交火（60 m 内无敌）时，去 200 m 内压力 ≥ 1 的友军里压力最大的。
   - **锚点**：守点 = 那个点；推进 = 正在去的点（全部到过取最后一个）；follow / escort / hunt / none 没有锚点。
   - **活动半径** = 基础半径 + 拴绳（`sim.leash`，默认 kLeashExtra = 120 m，对应插件 ini `NpcGoalLeash`）。有锚点的小队只支援锚点活动半径内的友军；人在活动半径外时立即回位（不等 5 s 驻留）。
   - **招募小队**（基础目标 follow，`Friend.follows`）：没有锚点的自由小队不去支援；有锚点的只在活动半径内才支援。
5. 基础目标：hold 守点；advance 推进到下一点；escort 守着护送对象（它全灭后改守它最后的位置）。
6. hunt / 没有基础目标：搜剿 200 m 内最近的敌群（按最近成员距离；正在搜剿的那群在最近距离 × 1.3 内就保持）；没有就原地待命（待命点 = 闲下来那一刻的位置）。

驻留：进出 hunt / support 的切换要当前目标保持满 5 s（进出 regroup 和出拴绳除外）；同类同参数、目标点移动 < 20 m 不重下。

接入模拟（`sim.rs`）：位置用带队的（第一个站着的成员，对应 C++ 的 top）；敌群 = 200 m 内最近的 64 个敌人按 40 m 聚类（C++ 取网格里先遇到的 64 个）；压力 = 60 m 内敌人权重 / 存活人数 + 5 s 内挨过打 0.5，大型敌人权重 3（C++ 按分值，这里用碰撞半径 ≥ 4 m 近似）；兵力 = 存活成员血量和。目标换成成员的走法：hold / escort / guard → 守点（敌进半径 + 30 m 或进射程迎击），advance / support / hunt / attack_move → 边打边走，regroup / move → 只走。

敌人不用这套：按基础目标搜剿（全图最近的友方单位）/ 守点 / 沿点推进 / 护送；近战冲最近的目标，远程保持射程的 `keep_range` 倍，飞行单位无视障碍。

## 等级（按原版公式）

公式来自本仓库的逆向笔记（[feature-npc-weapon-tier.md](feature-npc-weapon-tier.md)、[feedback-2026-10-17-eartheater.md](feedback-2026-10-17-eartheater.md) §3、`tools/call_weapons.py`），**没有在实机上逐项验证**。

- 任务等级 `lv = lerp(lvMin, lvMax, progress)`，`progress = 关卡序号 / (关卡数 − 1)`；也可直接写 `level.mission_level`。默认区间：easy [5,15]、normal [10,24]、hard [20,60]、hardest [70,150]、inferno [160,280]（`level.level_range` 可改）。
- 单位有效等级系数 `s = placement.level × level_adjust × lv / 10`（SetLevel 0x54E740，+0x49C）；`level_adjust` 是类型的 SGO `game_object_level_adjust`（原始等级 × 它，0x54E79C；金蚁 5、银蛛 1.5、精英 5），默认 1。
- 按 `scaling`：
  - `enemy`：血量 × s × `enemy_durability_factor`（难度耐久系数，默认 1）× `online_factor`（联机人数系数，默认 1）。攻击默认**随等级**（`enemy_damage_scales_with_level`，默认 true）：敌人武器的伤害 / 发数 / 间隔是 s 的曲线（类型里的 `by_level`，见下），没有曲线的按 × s。难度本身不乘敌人伤害（0xD7700 是恒等映射），难度只通过任务等级区间进 s。
  - `mission_ally`（原版脚本里的友军及其载具）：血量 × s × `ally_durability_factor`；攻击 × `ally_attack_factor`（难度行系数，默认 1）× s。
  - `support_infantry`（插件呼叫的步兵，武器 = 玩家同系列前一型号）：血量 × s；攻击系数固定 1。
  - `support_vehicle`（插件呼叫的载具 / 飞机）：血量 × s；伤害按「界面等级」查 `level.support_damage_curve`（[界面等级, 伤害倍率] 折线，用 `tools/sim_export.py types` 从游戏导出）。界面等级按 0xE2710 的算法：CONFIG.SGO 的区间（easy/normal [0.1,1.1]、hard [0.2,2.1]、hardest [1.4,3.1]、inferno [2.4,3.2]）× 25 取整，首关→末关 easy/normal 2→27、hard 5→52、hardest 35→77、inferno 60→99。
  - `player` / `fixed`：不缩放（玩家替身的数值自己写成「比 NPC 高一档」）。

### 随等级的武器曲线（`by_level`）

武器可写 `by_level: {damage, pellets, interval, reload}`、近战可写 `{damage, interval}`，每项是 `{k: [k0,k1,k2,k3], min, max}`，值 = k0 + k1·s + k2·s² + k3/s，再夹到 [min, max]。`tools/sim_export.py` 按 `tools/sim_enemy_attacks.py` 从游戏数据解出（蚂蚁酸液、蜘蛛丝、蜂针、人形武器 SGO 的 `curve(s) = min((s−1)a+1, b)` 等），只对敌人生效。

类型字段：`placeholder: true`（攻击没从游戏解出、是占位值），`passive: true`（不攻击：蛋、巢、运兵船、医疗直升机等），`level_adjust`。`run` 打印「占位单位占比」，超过 20% 打警告；`suite` 总表有「占位%」列（> 20% 带 `!`）。

## 旋钮（`knobs`，都乘在等级结果上）

| 旋钮 | 作用于 |
| --- | --- |
| `enemy_hp`、`enemy_damage` | 所有敌人 |
| `npc_damage`、`npc_reload` | 友军非载具 NPC（武器档位封顶的近似：伤害 × 、装填 / 射击间隔 ×） |
| `vehicle_hp`、`vehicle_damage` | 友军载具（`vehicle: true`） |
| `player_hp`、`player_damage` | 玩家替身 |
| `enemy_hp_by_ally_power` | 「按友军兵力缩放」模式：敌血再 × f(P)，P = 场上友军 NPC 战力（Σ 血量 × 持续 DPS，含后续援军波），`f = clamp(base + coef × (P / ref_power)^exponent, min, max)`；默认 `base = 1`、`exponent = 1`、`min = 1`、`max` 不限。`check` 会打印 P，用它定 `ref_power` |

扫参就是对旋钮的 JSON 路径扫值，例如比较「全局倍率」和「按友军兵力」两种做法：

```bat
edf6sim sweep examples\levels --runs 300 --sweep /knobs/enemy_hp=1,1.25,1.5,2
edf6sim sweep examples\levels --runs 300 --set "/knobs/enemy_hp_by_ally_power={\"ref_power\":2e5}" --sweep /knobs/enemy_hp_by_ally_power/coef=0.5,1,2
```

`--sweep` / `--set` 能改任何路径（障碍位置、数量、等级），不限旋钮。

## 设计意图（`intent`）

```json
"intent": { "stance": "even", "win_rate_no_player": [0.4, 0.6], "win_rate_with_player": [0.7, 0.85],
            "duration": [120, 300], "player_damage_share": [0.1, 0.5] }
```

`stance`：`ally_advantage`（友军优势）/ `even`（势均力敌）/ `ally_disadvantage`（友军劣势）/ `solo`（没有友军，玩家单干）。区间不写时按 stance 的默认值：

| stance | 无玩家胜率 | 有玩家胜率 | 玩家伤害占比 |
| --- | --- | --- | --- |
| ally_advantage | 0.65–0.90 | 0.85–1.00 | 0–0.35 |
| even | 0.40–0.60 | 0.70–0.85 | 0.10–0.50 |
| ally_disadvantage | 0.10–0.35 | 0.55–0.75 | 0.25–0.65 |
| solo | — | 0.60–0.85 | 0.80–1.00 |

`run` / `compare` / `sweep` / `suite` 都会标出每项在不在区间内、差多少；偏差合计 = 各项超出区间的量之和（时长不计入合计，只标出）。

## 指标

每局记录，批量给均值、p10/p50/p90、95% 置信区间：

- `win.friend`（胜率，Wilson 区间）、`duration`、`first_contact`（首次交火时刻）、`firefight` / `firefight_share`（有交火的总时长 / 占比）。
- `survivors.<side>`、`lost.<side>.total` 和按类型的 `lost.<side>.<type>`、`downs` / `revives`（倒地 / 被救起）、`friendly_fire`（误伤量）、`obstacles_destroyed`。
- `dmg_dealt.<type>` / `dmg_taken.<type>`。
- `player_damage_share`：玩家替身打出的伤害占友方总伤害的比例（有玩家时）。
- `squad.<名>.moving / engaged / idle`（时间占比）、`supports` / `regroups`（触发次数）、`arrive`（推进到终点的时刻）。
- `objective.<条件>`：每个胜负条件第一次满足的时刻。
- 阵亡热点：每局平均阵亡数最多的 8 个格子（绞肉机位置）。

对比的「显著」：胜率用两比例 z 检验，其他用 Welch t；|z| ≥ 3 且相对变化 ≥ 10% 标 `!`，翻倍或减半标 `!!×r`。

## 从游戏和生成器导出（`tools/sim_export.py`）

输出都在 `build/sim/`（不入库：里面是游戏数据）。只读游戏目录。

```bat
python tools\sim_export.py types e650_giantant01 n601_common_ranger_af v505_tank_ai
python tools\sim_export.py steel-tide --difficulty hard --progress 0.6
python tools\sim_export.py plan %APPDATA%\...\plan.json
python tools\sim_export.py missions --scenarios --difficulty hard
```

- `types`：从 Root.cpk 的对象 SGO 读耐久、士兵武器（`soldier_load_weapon`）、载具武器（`mission_setup` / `vehicle_setup`），武器 SGO 读 `AmmoDamage`、`AmmoCount`、`FireInterval`、`ReloadTime`、`AmmoSpeed × AmmoAlive`（射程）、`AmmoExplosion`、`FireCount`；顺带导出援军伤害曲线。
- `steel-tide`：编译 `tools/steel_tide.py` 的脚本（平地），按 `Run()` 时间轴还原每条 CreateFriend / CreateEnemy / CreateEnemyGroup / CreateFriendSquad、`Survivors(组) < N` 补员、`SetAiRoute` / `Advance` 改派、`SetEnemyGenerator`。插件自带模型和移植模型不在 Root.cpk，按安装器的生成方式在内存里取：EDF4.1 移植取仓库 `edf41port/objects/OBJECT/*.SGO`；战机取 `pylib/vcobjects.py` 的 `JETS`（耐久、挂载）和 `jet_guns`（机炮 / 导弹 / 炸弹武器 SGO）；直升机沿用 `tools/make_jets.py` `HELIS` 对应的原版；医疗直升机当靶子（回血不模拟）；陆上战舰按 `pylib/land_battleship.py` 船体耐久 6500、主炮按原版 V_403TANK_CANNON02、VLS 按 SALVO 近似。4.1 怪物（四足 / 迪罗伊 / 机器人 / 赫克托）的攻击还是占位。
- `plan`：测试场配置（`testrange/gen.py` 的 Plan）：小队、带驾驶员的友军载具、地面波次（`max_alive` → `group_below`）、开局敌人。用来和实机同配置对照校准。
- `missions`：读 MISSIONLIST 的 147 关 EDF6 原版 AC 脚本，统计每关友军 / 敌军的类型、数量、脚本等级倍率；`--scenarios` 再为每关写一个骨架场景（友军全在南点、敌军全在北点、全部 t=0），可以直接 `suite build\sim\missions\scenarios` 出总表。

每次导出旁边有 `*.report.json`，列出每个类型的估计字段。**估计的部分**：

- 敌人的攻击：`tools/sim_enemy_attacks.py` 按类解（蚂蚁 / 蜘蛛 / 蜂 / 狂战士 / 贝 / 乌贼 / 青蛙等人形 / 火星人 / UFO / 小龙等），每个字段在报告里标来源（RVA / SGO 字段）和置信度 H / M / L。伤害解出但部分时序是估的记为 estimated（不算占位）；解不出的（团子、帝王 UFO、女王、大型狂战士、怪兽等）保留占位值并标 `placeholder`。147 关的占位单位占比：中位 1%、平均 7.5%，18 关超过 20%。
- 移动速度：只有虫类有 `insectbase_MoveSpeed`（换算系数未核）；其余按兵种默认值。
- `FireAccuracy` 当弧度近似散布角；耐久是数组时取第 1 个；飞行单位按类名猜。
- 原版脚本里的数量是**静态出现次数**：循环、条件分支、生成器（按 1 波计）都没展开。固定角色（大佐、军曹小队、教授、伍长等）按公共头 `MISSION/ASCOMMON.H` 的函数体展开成真实 SGO（如 CreateSergentSquad → `AiArmySoldier_S_AF_Leader` + 三个 `S_Follower`），多模型组 `"a.sgo;b.sgo;c.sgo"` 轮流分配数量；它们原版都开了自动复活（`SetAutoResurrection(true)`），模拟器没模拟。脚本自己定义的 Create* 函数按每次调用代入参数展开；参数里的算术和 int 强转会算，运行时倍率（`count_adjust` 等）按 1。

## 简化和哪些结论不能信

- 命中是概率模型：散布锥对目标半径的命中率、抛射物对横移目标打折，不模拟真实弹道、下坠、穿透。精确的「这把枪能不能打中」不可信。
- 地图是白模：轴对齐 / 旋转的盒子和高度区；高度只影响视线，不影响移动和射程。地形起伏、建筑内部、桥都没有。
- 寻路是 4 m 格 A*，大量单位挤在窄口时会比游戏更整齐（没有碰撞推挤）。
- 敌人 AI 很粗：最近目标 / 仇恨、近战冲锋、远程保持距离。特殊行为（钻地、投兵船、巨兽技能、护盾）都没有。
- 倒地的人不会被打（游戏里也基本如此，但未核实）。
- 玩家替身是「高一档的 NPC + 简单策略」，不是真人：「有玩家胜率」是乐观估计的趋势值。
- 敌人攻击力和大多数速度是占位 / 估计值（导出的场景）：绝对胜率不可信，变体之间的**相对**变化更可信。

可信的用法：同一场景不同变体的相对比较（加障碍、改数量、改等级、改旋钮），找「哪一档明显偏离意图」，找阵亡热点。

## 性能

`sim.rs` 的逐帧循环只走未阵亡单位（`live`）；空间哈希按阵营分开、按行存（每行按 x 排序，查询用二分）；小队汇总并进建哈希的同一遍；倒地救援只在小队有倒地成员时扫；无障碍地图的视线 / 通行直接成立；友军压力表（`GOAL_FRIENDS`）和 C++ `GoalFriends`（src/npcai.cpp）一样每 500 ms 重做、最多 64 队。除压力表的重做周期外，以上改动和提速前逐局结果完全一致（导出 JSON 逐字段比对）。Steel Tide 单线程 0.22 s/局 → 约 0.1 s/局；剩下的大头是建哈希（约 30%）、单位移动（约 17%）和索敌（约 11%）。

## 和实机校准

1. 选一个测试场配置（`testrange` 的 Plan，比如 2 个小队 + 蚂蚁波次），实机按「一次启动采齐」的规矩跑几局（`tests/autopilot/drive.py`），记对局时长、友军阵亡、击杀数。
2. `python tools\sim_export.py plan 同一份plan.json`，`edf6sim run build\sim\plan_xxx.json --runs 500`。
3. 对比时长和损失；差得多就先调导出场景里的占位攻击值 / 速度（写回自己的场景或导出脚本的默认值），再对比下一组配置。只有几组配置都对得上，模拟器的绝对数字才有参考意义。

## 代码

- `sim/src/scenario.rs` 格式与校验；`level.rs` 等级公式；`map.rs` 白模网格、视线、A*；`goal.rs` 小队目标规则；`sim.rs` 编译与单局；`metrics.rs` 统计与文本；`batch.rs` 批量；`main.rs` 命令行。
- 测试：`cargo test --manifest-path sim/Cargo.toml`（单元 + `sim/tests/sim_tests.rs`：确定性、线程数无关、字段路径报错、变体补丁、每帧不变量、视线、绕墙、等级与旋钮、指令）。CI 在 `.github/workflows/build.yml` 跑同一条命令（`--locked`）。
- 依赖：serde、serde_json、serde_path_to_error、rayon；随机数自写（SplitMix64 + xoshiro256**），保证跨版本序列不变。
