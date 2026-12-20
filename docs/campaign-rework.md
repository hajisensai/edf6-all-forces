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

默认 203 个战斗关各测离线 HARD 和一组轮换的联机人数、难度及水平，每五关增加纯 NPC 诊断。纯 NPC 无友军时跳过。每组先跑 2 局，按 2、2、4、8、16 分批追加，累计最多 32 局。预算包含缓存命中。平局达到四成单列排查。其余至少 6 局后，Wilson 95% 区间整体越过目标带才标偏难或偏易。区间作为自适应筛查提示，不能当作独立验收结论。待定优先补低样本数，同样本数优先偏离更大的组合。相同场景、程序、种子、批量复用缓存。更改意图可以复评已缓存的批次。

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

900 秒截止时间不变。EDF6SIM_TRACE=1 时直接调用 Rust run 可在标准错误查看未触发的摆放数和前 60 个存活单位的位置、目标、视线及下一步路点。纯 NPC 守点和远处静止目标可能长期对峙。仍有交火的长战斗也可能超时，不能据此认定脚本卡死。

战役矩阵在建筑投影上允许初始地面出生点调整至 20 米内的主连通区，默认通用场景不开启。运输船按出场点相对玩家起点的高度近似；M013_5、M070 采用指定航线距玩家起点最近处，未模拟完整飞行。仅供演出的无敌且不遇敌的轻型时间船不参与清场。部分大型目标缺少碰撞半径时按 2 米或 5 米估算可命中部位。以上均为离线分析规则。

本地脚本的 TUNING 仅收录通过独立种子复测的任务。reinforce 补一个飞翼组，relief 补一个步兵班，不更改胜负判定。入选代表这批样本表现改善，仍需实机验证。
