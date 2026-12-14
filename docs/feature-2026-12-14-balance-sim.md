# 平衡模拟器 edf6sim（2026-12-14）

用户原话见 [feedback-2026-12-14-npc-goal-balance-sim.md](feedback-2026-12-14-npc-goal-balance-sim.md)。目的：自制地图上怪物和友军 NPC 的数量、等级、站位要调平衡，实机一局局打太慢；用一个无画面的批量对局模拟器先在离线环境把「友军不带玩家大概多少胜率、带上玩家多少、玩家打了多少伤害」跑出来，实机只做校准和最后验收。

它**不是**游戏的复刻：弹道、动画、物理、AI 细节都被简化成概率和规则。结论只能当「趋势」和「相对比较」用（见末尾「哪些结论不能信」）。

## 一条命令

```bat
cd sim
cargo run --release -- compare examples\lane_houses.json --runs 1000
```

输出基准与变体 `two_houses`（防线前加两栋房子）的对比：每组 1000 局、同一批种子，标出显著变化。本机实测（16 逻辑核、默认 8 线程）：该场景 1000 局约 1.7 s（单线程约 10 ms/局，约 90 个单位、2 分钟对局）；Steel Tide 导出场景（约 1000 个单位、15 分钟上限）单线程约 0.26 s/局。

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
| `squads` | 小队的自带目标 `goal`、`allow_support`、`allow_regroup`、`rally`（收拢点） |
| `placements[]` | `name`、`side`（friend / enemy）、`unit`、`count`、`at`（点名或坐标）、`spread`、`squad`（默认 = name）、`groups`、`level`（脚本等级倍率，原版 CreateEnemy 第 3 个参数）、`trigger`（`time`，`group_below: {group, count}`）、`repeat`（`interval`、`times`） |
| `players[]` | 玩家替身：`unit`、`at`、`policy`（follow_main / focus_threat / hold）、`retreat_hp` |
| `commands[]` | 时间轴上的指令：`set_base`（脚本改派基础目标）、`order`（玩家指令）、`cancel_order` |
| `victory` | `time_limit`、`on_timeout`（friend / enemy / draw）、`friend` / `enemy` 条件（annihilate / hold{point, radius, seconds} / players_dead），任一满足即胜 |
| `variants[]` | `{name, patch: [...]}`，patch 是 JSON Patch 的 `add` / `replace` / `remove` 加 `scale`（数值乘一个倍数） |

小队目标 `goal.kind`：`follow`（跟小队或玩家）、`hold`、`advance`（沿 route 或 points 推进，到终点后守住）、`escort`、`hunt`、`support`、`regroup`。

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

集中在 `sim/src/goal.rs`，和插件里的 `src/npc_goal_logic.h`（另一条线，[feature-2026-12-14-npc-goal.md](feature-2026-12-14-npc-goal.md)）对照。每个友军小队有**基础目标**（场景 / 脚本给）和**当前目标**（约每 1 s 重新评估一次，带滞回）。优先级从高到低：

1. 玩家指令（`order`）：覆盖一切；`cancel_order` 回到**最新的**基础目标（中途被 `set_base` 改过就回新的）。
2. 收拢（regroup）：兵力 < 35% 且低于上次退出时 − 15% 才进入；在收拢点附近 15 s 无敌或兵力回到 70% 才退出。
3. 支援（support）：自己压力低（附近敌我比 < 1），250 m 内同阵营小队压力 ≥ 2 时去支援压力最大的；至少待 5 s，对方压力降到 1 以下、对方全灭或自己压力 ≥ 2 时回去。
4. 基础目标。推进（advance）的进度属于基础目标，被支援 / 收拢打断后接着走。

敌人不用这套：近战冲最近的目标，远程保持射程的 `keep_range` 倍，飞行单位无视障碍。

## 等级（按原版公式）

公式来自本仓库的逆向笔记（[feature-npc-weapon-tier.md](feature-npc-weapon-tier.md)、[feedback-2026-10-17-eartheater.md](feedback-2026-10-17-eartheater.md) §3、`tools/call_weapons.py`），**没有在实机上逐项验证**。

- 任务等级 `lv = lerp(lvMin, lvMax, progress)`，`progress = 关卡序号 / (关卡数 − 1)`；也可直接写 `level.mission_level`。默认区间：easy [5,15]、normal [10,24]、hard [20,60]、hardest [70,150]、inferno [160,280]（`level.level_range` 可改）。
- 单位有效等级系数 `s = placement.level × lv / 10`（SetLevel 0x54E740，+0x49C）。
- 按 `scaling`：
  - `enemy`：血量 × s × `enemy_durability_factor`（难度耐久系数，默认 1）× `online_factor`（联机人数系数，默认 1）。攻击默认**不**随等级（`enemy_damage_scales_with_level` 打开后 × s；这一项没核实）。
  - `mission_ally`（原版脚本里的友军及其载具）：血量 × s × `ally_durability_factor`；攻击 × `ally_attack_factor`（难度行系数，默认 1）× s。
  - `support_infantry`（插件呼叫的步兵，武器 = 玩家同系列前一型号）：血量 × s；攻击系数固定 1。
  - `support_vehicle`（插件呼叫的载具 / 飞机）：血量 × s；伤害按「界面等级」查 `level.support_damage_curve`（[界面等级, 伤害倍率] 折线，用 `tools/sim_export.py types` 从游戏导出）。界面等级按 0xE2710 的算法：CONFIG.SGO 的区间（easy/normal [0.1,1.1]、hard [0.2,2.1]、hardest [1.4,3.1]、inferno [2.4,3.2]）× 25 取整，首关→末关 easy/normal 2→27、hard 5→52、hardest 35→77、inferno 60→99。
  - `player` / `fixed`：不缩放（玩家替身的数值自己写成「比 NPC 高一档」）。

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
- `steel-tide`：编译 `tools/steel_tide.py` 的脚本（平地），按 `Run()` 时间轴还原每条 CreateFriend / CreateEnemy / CreateEnemyGroup / CreateFriendSquad、`Survivors(组) < N` 补员、`SetAiRoute` / `Advance` 改派、`SetEnemyGenerator`。插件自带模型（`edf6vc_*`）和移植模型（EDF4.1 / 5）不在 Root.cpk，跳过并列在报告里。
- `plan`：测试场配置（`testrange/gen.py` 的 Plan）：小队、带驾驶员的友军载具、地面波次（`max_alive` → `group_below`）、开局敌人。用来和实机同配置对照校准。
- `missions`：读 MISSIONLIST 的 147 关 EDF6 原版 AC 脚本，统计每关友军 / 敌军的类型、数量、脚本等级倍率；`--scenarios` 再为每关写一个骨架场景（友军全在南点、敌军全在北点、全部 t=0），可以直接 `suite build\sim\missions\scenarios` 出总表。

每次导出旁边有 `*.report.json`，列出每个类型的估计字段。**估计的部分**：

- 敌人的攻击（蚂蚁酸液、青蛙枪、UFO 光束都在各类自己的字段里，还没解）：一律是占位值，必须手填或实机校准。
- 移动速度：只有虫类有 `insectbase_MoveSpeed`（换算系数未核）；其余按兵种默认值。
- `FireAccuracy` 当弧度近似散布角；耐久是数组时取第 1 个；飞行单位按类名猜。
- 原版脚本里的数量是**静态出现次数**：循环、条件分支、生成器（按 1 波计）都没展开；固定角色（大佐、军曹小队等，SGO 写死在引擎里）只按名字记、不出现在骨架场景里。

## 简化和哪些结论不能信

- 命中是概率模型：散布锥对目标半径的命中率、抛射物对横移目标打折，不模拟真实弹道、下坠、穿透。精确的「这把枪能不能打中」不可信。
- 地图是白模：轴对齐 / 旋转的盒子和高度区；高度只影响视线，不影响移动和射程。地形起伏、建筑内部、桥都没有。
- 寻路是 4 m 格 A*，大量单位挤在窄口时会比游戏更整齐（没有碰撞推挤）。
- 敌人 AI 很粗：最近目标 / 仇恨、近战冲锋、远程保持距离。特殊行为（钻地、投兵船、巨兽技能、护盾）都没有。
- 倒地的人不会被打（游戏里也基本如此，但未核实）。
- 玩家替身是「高一档的 NPC + 简单策略」，不是真人：「有玩家胜率」是乐观估计的趋势值。
- 敌人攻击力和大多数速度是占位 / 估计值（导出的场景）：绝对胜率不可信，变体之间的**相对**变化更可信。

可信的用法：同一场景不同变体的相对比较（加障碍、改数量、改等级、改旋钮），找「哪一档明显偏离意图」，找阵亡热点。

## 和实机校准

1. 选一个测试场配置（`testrange` 的 Plan，比如 2 个小队 + 蚂蚁波次），实机按「一次启动采齐」的规矩跑几局（`tests/autopilot/drive.py`），记对局时长、友军阵亡、击杀数。
2. `python tools\sim_export.py plan 同一份plan.json`，`edf6sim run build\sim\plan_xxx.json --runs 500`。
3. 对比时长和损失；差得多就先调导出场景里的占位攻击值 / 速度（写回自己的场景或导出脚本的默认值），再对比下一组配置。只有几组配置都对得上，模拟器的绝对数字才有参考意义。

## 代码

- `sim/src/scenario.rs` 格式与校验；`level.rs` 等级公式；`map.rs` 白模网格、视线、A*；`goal.rs` 小队目标规则；`sim.rs` 编译与单局；`metrics.rs` 统计与文本；`batch.rs` 批量；`main.rs` 命令行。
- 测试：`cargo test --manifest-path sim/Cargo.toml`（单元 + `sim/tests/sim_tests.rs`：确定性、线程数无关、字段路径报错、变体补丁、每帧不变量、视线、绕墙、等级与旋钮、指令）。CI 在 `.github/workflows/build.yml` 跑同一条命令（`--locked`）。
- 依赖：serde、serde_json、serde_path_to_error、rayon；随机数自写（SplitMix64 + xoshiro256**），保证跨版本序列不变。
