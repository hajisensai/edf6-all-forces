# 一次启动，反复测试

在仓库根目录执行 `python tests/autopilot/live.py`。第一次会生成 `tmp/live.json`。
保持终端开启，改这个文件并保存即可。脚本只驱动自己启动的后台离线游戏。Ctrl+C 收尾，默认最长 1800 秒。
新工作树先在开发者命令提示符构建一次，已有这三个目标时可以跳过。

```bat
call tools\msvc-x64-env.cmd
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --target EDF6VehicleCrew EDF6Autopilot rip_sampler
```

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
