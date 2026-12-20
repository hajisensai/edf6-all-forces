# EDF6 本篇与 DLC 原入口重制

全军出击配置挂载时从原任务入口进入。使用每位玩家自己的游戏资源生成覆盖文件，原始脚本、地图、模拟场景和结果都留在本机。生成器不修改 CPK、任务表、DLC 权限或存档。共用原入口也意味着实机通关沿用原有进度记录。

## 生成、安装和撤销

在仓库根目录执行。生成需要安装项目的 Python 依赖，包括 numpy、shapely 2.1 及碰撞提取工具所需的包。建议先构建项目生成 build/pylib/edf6cmpl.dll 以加速读档。

```powershell
cargo build --release --manifest-path sim/Cargo.toml
python -B tools/campaign_rework.py --difficulty hard --armor 2000 --dps 600 --range 220 --spread 0.8 --policy sweep
python -B tools/campaign_balance.py --runs 3 --jobs 6 --seed 1
python -B tools/campaign_overlay.py install
python -B tools/campaign_overlay.py verify
```

退出游戏并等启动器还原配置后，可执行 `python -B tools/campaign_overlay.py remove`。安装和撤销均逐项核对本次构建的摘要，有其他版本的脚本时整批停止。更换生成器版本前先撤销旧覆盖。仅重新生成模拟参数无需撤销，脚本不依赖模拟参数。重新安装全军出击后可重新 verify。

## 关卡改动

- 同时核对线上、离线任务键。本篇 147、DLC1 19、DLC2 40。对照剧情事件、任务判定、玩家创建与路线调用，遇差异停止生成。
- 203 个战斗关保留原脚本的角色句柄、任务分支和关卡目标。普通步兵按 formations.py 的四人组重编，重装和飞翼保留兵种。小规模场景补一组，大规模采用两组步枪加一组重装的班，按减员差额补足。保留剧情人物、载具、特殊兵和脚本专用编队。沿用插件 NpcGoals，玩家接管优先，脚本控制期间不抢路线，放手后按战况搜敌、支援或重整。
- 敌方按原事件增大编组，低兵力关增幅更高。仅有单体敌人的战斗可增加护卫。重复地图调整重点波次、预备队兵种，并在有近邻友军部署点时分兵。属于按规则改编，未逐关重写剧情。
- M000B、M031D、M031E 只提高受限步行速度，保持射击教学、无武器桥段和对话，不用这些关卡估算战斗胜率。

## 如何看平衡结果

`build/sim/campaign/balance.csv` 按任务列出原版 stock 和重制 rework。with_player 是含玩家的结果，no_player 是友军单打，原本无友军时该栏留空。draw 包含 900 秒未分胜负的场次。先用三局排查异常，再对重点关卡用相同种子增加样本。

```powershell
sim/target/release/edf6sim.exe sweep build/sim/campaign/rework/EDF6_M003.json --sweep /knobs/player_damage=0.5,1,2 --players on --runs 12
sim/target/release/edf6sim.exe compare build/sim/campaign/stock/EDF6_M003.json build/sim/campaign/rework/EDF6_M003.json --runs 100 --seed 1
```

玩家使用步枪替身。armor 为耐久，dps 为连续射击秒伤，60 发弹匣每秒 10 发，换弹 2 秒。range 为米，spread 为散布角度。sweep 根据雷达向最近敌群推进，接敌后优先高威胁目标。也可选 follow_main、hold、focus_threat。替身未模拟具体职业装备和人类操作。

RMPA 使用水平投影，区域用中心与散布近似，路线出兵从路点开始。MAC/MAD 读取可破坏建筑的碰撞轮廓，用旋转矩形近似，耐久暂取 5000。地形高度、多层洞穴、开场脚本拆楼、全部移动路线和触发逻辑未完整还原。事件等待和前波敌军存活阈值做近似处理，未知事件使用估算延时，分支可能重复计数，生成器按一波统计。模拟按消灭对方结算，无法验证实机剧情通关。具体估算与未解析项见 report.json 的 missions 和 estimates。
