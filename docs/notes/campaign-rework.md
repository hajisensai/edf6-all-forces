# EDF6 本篇与 DLC 原入口重制

全军出击配置挂载时从原任务入口进入。使用每位玩家自己的游戏资源生成覆盖文件，原始脚本、地图、模拟场景和结果都留在本机。生成器不修改 CPK、任务表、DLC 权限或存档。共用原入口也意味着实机通关沿用原有进度记录。

## 生成、安装和撤销

在仓库根目录执行。生成需要安装项目的 Python 依赖，包括 numpy、shapely 2.1 及碰撞提取工具所需的包。建议先构建项目生成 build/pylib/edf6cmpl.dll 以加速读档。

```powershell
cargo build --release --manifest-path sim/Cargo.toml
python -B tools/campaign_rework.py --difficulty hard --armor 2000 --dps 600 --range 220 --spread 0.8 --policy sweep
python -B tools/campaign_matrix.py --prepare
python -B tools/campaign_matrix.py --budget 2400 --jobs 6
python -B tools/campaign_overlay.py install
python -B tools/campaign_overlay.py verify
```

退出游戏并等启动器还原配置后，可执行 `python -B tools/campaign_overlay.py remove`。安装和撤销均逐项核对本次构建的摘要，有其他版本的脚本时整批停止。更换生成器版本前先撤销旧覆盖。仅重新生成模拟参数无需撤销，脚本不依赖模拟参数。重新安装全军出击后可重新 verify。

## 关卡改动

- 同时核对线上、离线任务键。本篇 147、DLC1 19、DLC2 40。对照剧情事件、任务判定、玩家创建与路线调用，遇差异停止生成。
- 203 个战斗关保留原脚本的角色句柄、任务分支和关卡目标。普通步兵按 formations.py 的四人组重编，重装和飞翼保留兵种。小规模场景补一组，大规模采用两组步枪加一组重装的班，按减员差额补足。保留剧情人物、载具、特殊兵和脚本专用编队。沿用插件 NpcGoals，玩家接管优先，脚本控制期间不抢路线，放手后按战况搜敌、支援或重整。
- 敌方按原事件增大编组，低兵力关增幅更高。仅有单体敌人的战斗可增加护卫。重复地图调整重点波次、预备队兵种，并在有近邻友军部署点时分兵。属于按规则改编，未逐关重写剧情。
- M000B、M031D、M031E 只提高受限步行速度，保持射击教学、无武器桥段和对话，不用这些关卡估算战斗胜率。

## 独立难度筛查

打开 build/sim/campaign/matrix/independent.html 或同名 CSV。分析只读取重制版出兵，原版胜率不参与评分。只做分析时无需重新安装。更新任务覆盖或修改配置后重新执行 --prepare。

默认 203 个战斗关各测离线 HARD 和一组轮换的联机人数、难度及水平，每五关增加纯 NPC 诊断。纯 NPC 无友军时跳过。每组先跑 2 局，按 2、2、4、8、16 分批追加，累计最多 32 局。预算包含缓存命中。达到模拟上限仍未决的比例达到四成时单列排查。其余至少 6 局后，Wilson 95% 区间整体越过目标带才标偏难或偏易。区间作为自适应筛查提示，不能当作独立验收结论。待定优先补低样本数，同样本数优先偏离更大的组合。相同场景、程序、种子、批量复用缓存。更改意图可以复评已缓存的批次。

普通玩家 HARD 胜率目标暂定轻松 85–100%、常规 55–85%、困难 30–60%、攻坚 10–40%。按任务包顺序安排十关一段的节奏，末两关提高强度，游戏难度和操作水平分别修正目标。此处只改变评估标准，不改游戏关卡。可用 --intents 文件逐关覆盖，按模式/难度/水平、模式/难度、模式、难度、default 的顺序匹配。例子如下。

```json
{"EDF6/M003":{"solo/hard/regular":[0.85,1],"net8/inferno":[0.15,0.4]}}
```

```powershell
python -B tools/campaign_matrix.py --mission EDF6_DLC/M006 --full --budget 480 --output full_demo
python -B tools/campaign_matrix.py --mission EDF6/M003 --mode net4 --mode net8 --difficulty inferno --skill veteran --budget 64 --output review
```

--full 每关 185 组，涵盖 5 档难度、纯 NPC、离线一人和联机 1–8 人，玩家有四档水平。指定 --mode、--difficulty 或 --skill 时按显式组合执行。--roles 以逗号分隔 ranger、wing、raider、fencer、medic，按槽位循环。职业以步枪、飞行、范围火力、重装和救援参数近似。使用任务包等级进度估算装备强度，未复刻实际配装、职业技能、武器限制或真人协作。玩家独立行动并可救援队友。

任务包和联机系数从本机 CONFIG.SGO 读取。按 MultiSlot 源码，5–8 人沿用四人耐久与伤害系数。ExtraEnemies 开启时，生成器及适用移动敌群每多一人增加 20%，按导出的分组取整。敌军攻击统一用对玩家的倍率近似，未区分全部受击类型。未模拟幽灵人数。不同难度的脚本分支只解析了一部分。

RMPA 使用水平投影，区域用中心与散布近似，路线出兵从路点开始。MAC/MAD 读取可破坏建筑的碰撞轮廓，用旋转矩形近似，耐久暂取 5000。地形高度、多层洞穴、开场脚本拆楼、全部移动路线和触发逻辑未完整还原。事件等待和前波敌军存活阈值做近似处理，未知事件使用估算延时，分支可能重复计数，生成器按一波统计。模拟按消灭对方结算，无法验证实机剧情通关。具体估算与未解析项见 report.json 的 missions 和 estimates。

## 超时复查

同一批场景复测使用以下命令。保留旧 CSV、原来的 --seed、--pilot 和 --roles，并给足旧报告的总局数。重放按旧表里的每组局数分配预算，使用当前版本的重制场景和模拟器，不根据中途结果重新分配。

```powershell
python -B tools/campaign_matrix.py --replay build/sim/campaign/before_timeout/independent.csv --output replay --budget 2400
```

战役矩阵保留 900 秒观察点，未结算的对局延续同一世界状态和随机数流，最多续跑 2700 秒。报告中 over_window 为越过观察点的比例，unresolved 为 3600 秒仍未决的比例。平局还包括双方在同一步满足条件的情况。普通模拟默认不续跑。使用旧种子复查时应同时比较 900 秒和最终结果。

campaign_clearance 只在战役分析启用。纯 NPC 场景中，自由小队在战场连续 30 秒没有敌我伤害后主动搜寻远处的剩余目标，保留脚本指定的基础目标和玩家指令。无法从战场外触发的清敌援军不再阻止已全灭的友军结算，独立计时援军仍然有效。模型投影压入建筑的静止空中目标在出生时也检查阻挡。以上规则不改动游戏插件。

EDF6SIM_TRACE=1 时直接调用 Rust run 可在标准错误查看未触发的摆放数和前 60 个存活单位的位置、目标、视线及下一步路点。纯 NPC 守点和远处静止目标可能长期对峙。仍有交火的长战斗也可能超时，不能据此认定脚本卡死。

战役矩阵在建筑投影上允许初始地面出生点调整至 20 米内的主连通区，默认通用场景不开启。运输船按出场点相对玩家起点的高度近似；M013_5、M070 采用指定航线距玩家起点最近处，未模拟完整飞行。仅供演出的无敌且不遇敌的轻型时间船不参与清场。部分大型目标缺少碰撞半径时按 2 米或 5 米估算可命中部位。以上均为离线分析规则。

本地脚本的 TUNING 仅收录通过独立种子复测的任务。reinforce 补一个飞翼组，relief 补一个步兵班，不更改胜负判定。入选代表这批样本表现改善，仍需实机验证。

## 按关卡与房间调参

`tools/campaign_levels.json` 保存任务键、模式、难度和出生配置。按游戏模式和难度精确匹配，未列出的分支保持扩编基线。net1 和单机分别处理。游戏里没有模拟器的技能标签，脚本不判断或记录玩家水平。适配只涉及敌方创建等级、预备队和增援，不替换任务表、保存进度或切换剧情结算。

数字为敌军创建等级乘数，生成的预备队乘其倒数，最高 4 倍。两项数组的第二项为额外编制。-1 增加小型敌群的数量；1、2 将首批最多三个预备组分别重复一、两次；3 让增派的两批跟随首位玩家；4、5、7 提供常速十二人、快速十二人、快速三十六人的随队支援；6、8、9 分别部署十六架拦截机、十八个重装敌人、四个重装敌人。模拟时按 MultiSlot 设置计算增兵。补给运输机和货箱不作为消灭目标，玩家替身仍按徒步战斗估算，没有模拟玩家登机、特殊武器操作或完整职业技能。部分强度差异可能来自这些简化。

`tools/campaign_fit.py` 以矩阵的 extended.csv 为输入，调用 `cargo build --manifest-path sim/Cargo.toml --release --example calibrate` 生成的程序。每次修改出生等级后复用已编译地图，以固定种子对照、分段追加和最多六轮搜索减少模拟开销。使用 `tools/campaign_validate.py` 换种子复查候选，--refine 模式属于 campaign_fit.py。搜索结果只写入本机 build，发布表还包含逐关筛选的增援分支。候选评分和独立复测分开报告。区间跨界的待定样本不能当成达标。

更新之前备份上一版 build/sim/campaign 里的 Mods 和 report.json 到同一个目录。生成后用 `python -B tools/campaign_overlay.py install --previous 备份目录` 更新，逐个核对已安装脚本和备份的摘要，若任何文件不一致则拒绝覆盖。更新失败会尝试还原本次写入的文件。使用 `verify` 核对。游戏、启动器挂载期间不执行。

使用安装表调试某个房间时，先运行 campaign_rework.py 和 campaign_matrix.py --prepare，再按上面的 --mission、--mode、--difficulty 参数复测。只使用 campaign_rework.py 的基础 JSON 不会应用运行时房间配置。

## 如何复核两组样本

先准备重制场景，再使用两个不同起始种子，保持难度、角色和人数计划一致。每组 12 局，默认计划中 41 组纯 NPC 在第一批后即停止。若要完全复现本次 9908 局，把纯 NPC 每批改为两局，使用 --replay 传入相应种子和局数的 CSV。campaign_pool.py 要求行顺序和关卡条件一致，汇总同一版本、同一配置的胜负计数并重新计算区间。两批数据均用于配置选择时，只能据此报告复测表现。

```powershell
python -B tools/campaign_matrix.py --seed 51021 --pilot 12 --max-runs 12 --budget 5364 --output run_a
python -B tools/campaign_matrix.py --seed 73183 --pilot 12 --max-runs 12 --budget 5364 --output run_b
python -B tools/campaign_pool.py build/sim/campaign/matrix/run_a.csv build/sim/campaign/matrix/run_b.csv build/sim/campaign/matrix/combined.csv
```

本次覆盖每个战斗关的离线 HARD 和一个联机抽样分支，另含 41 组纯 NPC 诊断。不是所有难度和玩家人数的笛卡尔积。规则表只记录有调整的分支。判定维持原有标准，胜率点估计落在目标内并不保证整个区间落在目标内。
