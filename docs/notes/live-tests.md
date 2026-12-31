# 一次启动，反复测试

要自动进测试场、开火、采样并生成报告，见[混合战斗快测](combat-bench.md)。也能把编译和分析放在 PVE，只在有 Steam 的电脑上静音运行一局。

在仓库根目录执行 `python tests/autopilot/live.py`。第一次会生成 `tmp/live.json`。
保持终端开启，改这个文件并保存即可。脚本只驱动自己启动的后台离线游戏。Ctrl+C 收尾，默认最长 1800 秒。
新工作树先在开发者命令提示符构建一次，已有这三个目标时可以跳过。

```bat
call tools\msvc-x64-env.cmd
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --target EDF6VehicleCrew EDF6Autopilot rip_sampler
```

## 声音

默认静音，加 `--audible` 才出声，出声前先问用户。`drive.py run`、`live.py`、`smokecap_run.py`、`tools/perfrun.py`、`tools/combined_bench.py` 都是同一个开关；分步跑用 `drive.py install --audible`。

- 做法（`tests/autopilot/audio_mute.cpp`）：Autopilot 加载时接管本进程的 `IAudioRenderClient::ReleaseBuffer`，给每个音频包加 `AUDCLNT_BUFFERFLAGS_SILENT`。游戏和插件的播放时序不变；不碰会话音量、系统音量和存档里的音量设置，所以不会影响之后正常玩。
- 自证：每 50 毫秒读一次本进程音频会话的峰值，每 10 秒写一行 `AUDIO muted peak=0.000 sessions=… reads=… packets=…`。
- 判定：装不上（`AUDIO mute FAILED`）或峰值不为 0（`AUDIO LEAK`）时插件立刻结束游戏；结束时日志里没有静音行、峰值不为 0、或三个计数有 0（没量到东西），打印 `AUDIO FAIL` 并返回非 0。
- 旧的 `EDF6Autopilot.dll`（没有静音）会被拒绝安装，重新编译即可。
- 管不到别的进程（Steam 界面的提示音）。`testrange/run_test.py` 和 `tools/steel_support_launch.py` 不装 Autopilot，会正常出声。

## 钢铁洪流分段对照的固定机位

`tools/combined_bench.py <输出目录> --step …` 默认从固定高处拍战场（`src/bench_view.h`，命令 `probe benchview`），
主角不吃伤害、不会被炸飞、不会被蚂蚁叼走或被机械蠕虫吞下（仍是敌人的目标），站在三艘陆战舰航道之间的空地上，被船体推开就放回去。任务脚本不改，玩家装的插件不会启用它。

- 机位 (-420, 80, -760) 看向 (-180, 0, 60)，主角 (-450, -420)。换机位用 `--bench-view "eye=X,Y,Z look=X,Y,Z stand=X,Z"`，关掉用 `--no-bench-view`。
- 插件每秒记一行 `BENCHVIEW`。某段里主角阵亡、离开站位超过 10 米、镜头偏离超过 1 米或 1 度、任务已结束（含段后 10 秒内结束）、或超过 3 秒没有记录，该段判无效，`steps.md` 写明原因，整局不给判定，退出码非 0。
- 关掉固定机位时仍看 `PERF OBJECTS` 的主角方人数，为 0 同样判无效。
- `SimLod` 按单位到镜头和到主角的较近距离、以及是否在画面内降低骨骼、动画和碰撞体的更新频率，所以换机位会改变这部分耗时。只比较同一机位的结果，不和跟随主角的旧局比。

## 保存后重跑

例如在已安装的测试场看帧率，改 `FrameRateCap` 或 `ObjectUpdateMT` 后保存。控制台输出每轮的内存和帧率。
用例中的 `ini` 覆盖启动前配置。删掉某项会恢复到启动前的值。使用生成表中的键名，开关填 0 或 1。

```json
{
  "mission": "range",
  "difficulty": 1,
  "ini": {"PerfHud": 1, "FrameRateCap": 120, "ObjectUpdateMT": 1},
  "steps": ["mem", "expect MEM cmd commit", "fps", "shot"]
}
```

- `steps` 顺序执行。可用 `wait 2` 等待两秒、`key pad_a 200` 按住虚拟按键 200 毫秒、`probe players` 发送探针命令。命令回执只代表 Autopilot 收到命令。验证效果要加断言。
- `expect 文本` 查本轮 Autopilot 日志，`crew 文本` 查本轮 VehicleCrew 日志。每次最长等 20 秒。超时显示 FAILED，保存后可重试。探针装入后仍驻留，重新进入任务也不会卸载原生钩子。
- `fps` 等两个不含加载画面的统计窗口，输出后一个。首次窗口可能横跨设置切换。帧率指游戏出帧，受负载影响，上限不保证达到。启动时帧率控制器必须已安装。
- `shot` 截取游戏窗口，按轮次和步骤存到 `tmp/live-日期-时间/`，同目录保存 Autopilot 日志。
- `--loadout 文件.ini` 同时监视配装内容。关卡、难度、配装、物理多核或加载选项改变时自动退关再进。设 `"reenter": true` 可要求每次保存都从关卡开头重跑。
- `--seconds 600 --rounds 3` 限制为 600 秒内完成 3 轮，首轮自动执行，后两轮由保存触发。编辑过程中不会打断正在执行的步骤，会在该轮结束后读最新版本。无效 JSON 不会写入游戏。
- 脚本持有游戏队列，临时挂载独立安装目录，使用本工作树的 DLL，退出后恢复原文件。不要同时手改游戏目录里的 INI。游戏意外留在运行中时，等它关闭后用 `python tests/autopilot/drive.py restore` 检查和还原。

## 性能设置何时生效

| 设置 | 生效时点 |
| --- | --- |
| FrameRateCap | 保存后约一秒重读，下一次帧调度生效。启动时填 0 不装帧率控制，需重启才能启用。运行中切到 0 则保留钩子，按原版节奏出帧 |
| ObjectUpdateMT、NpcParallelThink、ExpandCull、粒子上限、PerfHud | 下一轮对象更新、AI 计算、投射或显示时生效 |
| SyncLoadProbe | 下一次最外层缓存调用。已在计时的嵌套调用先收尾 |
| HavokMultithread | 游戏释放场景并重建物理队列时生效。暂停菜单直接重试可能复用原队列，驱动使用撤退再进入 |
| LoadTimeProbe、PreloadMode | 下次加载任务 |
| MaxFrameLatency、FrameRateFlip、ShaderCacheKeyFix、PerfProbe、重新编译的 DLL | 重启进程 |

`live.py` 与多段 `perfrun.py` 启动时设置 `Debug=1` 和开发键 `LivePerf=1`，即使最初关闭对象多核、物理多核、同步加载探针，也会预装对应钩子。普通启动保留关闭时不安装的行为。其他参数是否可热改以各自读取点为准，`CONFIG reloaded` 只说明插件重读了文件。

## 自动对比

```powershell
python tools/perfrun.py bench:2000 --ini ObjectUpdateMT=1 --flip "ObjectUpdateMT=0"
python tools/perfrun.py bench:2000 --ini HavokMultithread=1 --flip "HavokMultithread=0"
```

每条命令各启动一次。第一条在同一场景里按 ABBA 采样。第二条每段重新进关，并检查物理队列复位和启用时的工作线程回执。加载阶段不能用 `RUNNING` 或 `NEXT entered` 单独判断就绪，任务管理器会在加载画面中提前报告运行。当前构建还要等预载后的首个世界帧 `LIVEPERF ready`。

## 开炮打击感对比

```powershell
python tests/autopilot/gunpunch_run.py
```

一次启动进空测试场：剑士高卢炮在地面开火，再依次上 GDF-005、BMPT、布莱克、霸里亚斯。每辆车先从侧面拍炮口（开火前 2 帧、开火后 1～90 帧共 13 帧），再用虚拟手柄连射并逐帧记录画面相机、瞄准角和炮口骨骼位置。`GunPunchFx`、`GunBarrelRecoil`、`GunShake` 全 0 与全 1 各一套，中途热重载 ini 切换。图、日志和对比拼图在 `build/gunpunch/<时间>/`，`gunpunch_analyze.py <目录>` 可单独重算判定。只判三辆样板，高卢炮与霸里亚斯是参照。插件侧（`src/gunpunch_bench.cpp`）只由 EDF6Autopilot 的 `probe gunpunch` 唤起，平时不运行。

## 双机验收记录（2027-01-01）

本次完成了[双机战斗对账工具](../manual/testing.md#双机战斗对账)的离线验证。抽查 46 份既有运行日志，解析出 2,383 行完整的战斗采样，以及 102 行子弹步进和 102 行受伤通知统计。没有双人战斗采样，也没有同场景、同构建的两端准备记录。这里只核对了日志格式。

两端 1,500 敌人同房战斗尚未实测。跨区、晚加入、建筑破坏和准入等[联机验收清单第 14.8 节](../re/streamworld-re.md)的十项也都未实测。双机结果需要实际房主和客人各自的采集记录，不能把同一份日志复制两次交给对账工具。
