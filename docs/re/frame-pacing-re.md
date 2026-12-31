# 游戏本体的三处等待（窗口线程空转、帧步进 Sleep(1)、渲染栅栏空转）与 DXGI 排队帧数

2026-11-07。对象是 Steam 版 EDF.dll（`0x678CCB46`），实现在 `src/frame_pacing.cpp`，签名审计在 `tests/frame_pacing_sig_audit.py`。

## 怎么找到的

`tools/rip_sampler.cpp` 是进程外的采样器，不需要管理员权限，也不用 ETW。每个 tick 只采本 tick 用过 CPU 的线程：挂起线程，用 dbghelp `StackWalk64` 按目标进程的 .pdata 回溯栈，再恢复。`tools/rip_analyze.py` 用 EDF.dll 的 .pdata 把地址归到函数。之后的性能实测用 `tools/perfrun.py`（README「性能实测」）一条命令完成：场景、采样、报告、还原。

在 M001 里用 `tests/autopilot/drive.py` 后台挂机，采样 90 s（装着本插件与 EDF6Coop）：

| 线程 | CPU（90 s 内） | 在做什么 |
|---|---|---|
| 窗口线程 | 82 s | `0x1184460` 循环：72% 的样本在 `Sleep(0)`，其余在 `PeekMessage` 与 EOS 覆盖层的钩子里 |
| 游戏线程 | 16 s | 帧步进：`Sleep(1)` 与等渲染线程的栅栏（`0x111CC20`） |
| 渲染线程 | 11 s | 大部分时间等游戏线程的命令（`0x51EC2`）与驱动 |

插件自身（EDF6VehicleCrew）只占全部样本的 0.8%。

## 窗口线程：`Sleep(0)` 空转

```
0x1184480: switch([rdi+0x18]) { 0: 0x1183470  1: 0x1183880（游戏中）  2: 初始化 }
0x11844E8: xor ecx,ecx; call [Sleep]          ; Sleep(0)
0x11844F0: cmp byte [rdi+0x29],0; je 0x1184480 ; 没退出就继续
```

`0x1183880` 做的事：`PeekMessage` / `Translate` / `Dispatch` 抽干消息队列；`GetKeyboardState` 存到 `0x21360E0`（游戏线程的 `0x1188270` 读，见 `keyconfig-re.md`）；前台与窗口检查；锁鼠标时用 `GetCursorPos` 取光标偏离窗口中心的量累加进 `0x1FEEE20`，再 `SetCursorPos` 拉回中心（游戏线程的 `0x11831F0` 取走后清零，见 `camera-re.md`）。

`Sleep(0)` 只把 CPU 让给同优先级的就绪线程，没有就立即返回，所以这个线程从开游戏到关游戏一直占满一个核。

改法：`0x11844EA` 的 `call [Sleep]` 改为调 `PumpWait`，用 `MsgWaitForMultipleObjectsEx(高精度定时器 1 ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE)`。来了输入或消息立即醒，否则最多睡 1 ms。鼠标偏移是累加量，键盘状态游戏线程每帧读一次，所以游戏读到的值不会变晚，也不会丢。

## 游戏线程：帧步进 `Sleep(1)` 被系统时钟取整

```
0x11A2F4F: call 0x11DAE60 ; n = 距上一个 tick 边界过了几个整 tick（QueryPerformanceCounter；period = freq*100/5994）
0x11A2F58: jne 0x11A2F76
0x11A2F60: mov ecx,1; call [Sleep]   ; Sleep(1)
0x11A2F6B: call 0x11DAE60; test eax,eax; je 0x11A2F60
0x11A2F76: n = min(n, 3) ...         ; 这一帧推进 n 个 tick
```

EDF.dll 没有导入 `timeBeginPeriod`，也没有导入 `NtSetTimerResolution`。从 Windows 10 2004 起，计时器分辨率按进程生效，所以这里的 `Sleep(1)` 要睡到下一个系统时钟 tick（默认 15.6 ms）。帧的等待因此被取整到 15.6 ms 的网格上：平均仍是 16.7 ms，但约每 5 帧就有一帧要两个 tick（约 32 ms），这就是 60 fps 下的顿挫。

改法：`0x11A2F65` 的 `call [Sleep]` 改为调 `TickWait`，在高精度定时器（`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`）上等，不改整个进程的计时器分辨率。最初（PR #320）每次等 1 ms，一帧约要醒 16 次、每次回 `0x11DAE60` 重查；2026-11-08 起按下面的 tick 时钟算出下一个边界，一次等到边界（`src/frame_pacing_logic.h`）。

### tick 时钟 `0x11DAE60`

2026-11-08 用 `tools/edfre.py` 只读 `EDF.dll` 静态核实（字节由 `tests/frame_pacing_sig_audit.py` 逐条审计）：

```
0x11DAE66: lea rcx,[0x2139D10]; call 0x66CD0   ; elapsed = QPC - [0x2139D10]（0x66CD0: QueryPerformanceCounter 后 sub rax,[rcx]）
0x11DAE75: call 0x66D60                         ; freq = QueryPerformanceFrequency
0x11DAE7A: mov r8,[0x2139D18]                   ; last
0x11DAE81: imul rcx,rax,0x64                    ; freq*100
0x11DAE88: mov rax,0xAEF006D5604455C3; mul rcx; shr rdx,12   ; period = freq*100/5994（编译器的乘法代替除法）
0x11DAE85/9B/A1: n = (elapsed - last) / period  ; 无符号 64 位
0x11DAEA4: if (n >= 1) [0x2139D18] = last + n*period
return n                                        ; eax
```

- `0x2139D10`（`.data`，base）：开机时的 QPC 读数。CRT 初始化 `0x316B0`（初始化表项 `0x175D440`）经 `0x66CA0` 写一次，游戏初始化 `0x11A3796` 调 `0x11DAED0`（经 `0x66CC0` 即 `jmp [QueryPerformanceCounter]`）再写一次。
- `0x2139D18`（`.data`，last）：上一次走到的 tick 边界相对 base 的 QPC 偏移，只有 `0x11DAE60` 写，只按整 period 前进。所以**下一个边界 = base + last + period**。
- 周期是 `freq*100/5994`，即 1/59.94 s（约 16.683 ms），不是 1/60 s。魔数 `0xAEF006D5604455C3 = ceil(2^76/5994)`，误差 1982 < 2^12，对所有 64 位被除数都是精确除法，所以插件直接写 `freq*100/5994` 与游戏逐位相同（`tools/frame_pacing_check.cpp` 也对照魔数乘法验证）。另一侧，`System::Update`（`0x1198E13`）按 `ticks * 1/60` 累加游戏时间，两者差 0.1%。
- 读写都在游戏线程（`0x11DAE60` 只被 `0x11A2F4F` / `0x11A2F6B` 调），`TickWait` 也在游戏线程、只在 `0x11DAE60` 刚返回 0 后被调，读这两个字不需要同步。

`TickWait`：自己读一次 QPC，`since = now - base - last`（无符号，QPC 回绕时仍精确）；`since >= period` 说明边界已到（游戏数完到我们读之间跨过了），直接返回，循环里的 `0x11DAE60` 会数到它；否则等 `period - since` 个计数，换成 100 ns 向上取整（128 位乘除，不会提前醒），在高精度定时器上等一次。醒后照旧由循环的 `0x11A2F6B` 重新数，计时器偶尔早醒也只是再算一次剩余量，不靠固定的 1 ms 轮询。安装时整段比对 `0x11DAE60` 的 97 字节，不一致（别的 MOD 改了时钟或 hook 了它）就只不改帧步进这一处（记一行日志）；`PumpWait` 不读 tick 时钟，只看 `0x11844EA` 自己的签名，照常安装。两处各按各的签名判断，`tests/frame_pacing_install_guard.py` 守着这一点。

离线测试 `tools/frame_pacing_check.cpp`：周期与魔数除法一致；刚过边界、恰在边界、已过一个 / 多个 tick；随机状态下等待结束前一计数游戏数 0、恰好结束时数 1；QPC 回绕前后（base 在 2^64 附近、边界在回绕之后）；100 ns 换算向上取整且最小；在假时钟上跑游戏循环，每帧工作在一个 tick 内时恰好等一次、走一个 tick。

## 游戏线程：等渲染栅栏 `0x111CC20` 空转（2026-11-24 更正）

本文旧版在「没有改的」一节写的「采样里它主要是 `WaitForSingleObject` 真等待，不空转」是错的。2026-11-24 用 `tools/edfre.py`
只读反汇编核实（字节由 `tests/frame_pacing_sig_audit.py` 审计）：

```
0x111CC4D: call 0x50D10(&ev, 0, 0)       ; CreateEventW(NULL, 自动复位, 未置位)，事件在 [rsp+80h]，每次调用新建
0x111CC52..0x111CCB2: 往渲染环 +0x28A8 录一条「置位这个事件」的命令并发布
0x111CCC4: call 0x50E00(&ev)             ; 先查一次
0x111CCE0: 秒表 0x66D00 > 1.0 s 时 PeekMessageW / TranslateMessage / DispatchMessageW
0x111CD39: xor ecx,ecx ; call [Sleep]    ; Sleep(0)
0x111CD49: call 0x50E00(&ev) ; test al,al ; je 0x111CCE0
0x50E00:   WaitForSingleObject([rcx], 0) ; sete al
```

零超时轮询加 `Sleep(0)`：游戏线程等渲染线程的整段时间占满一个核，还和渲染线程、Umbra、Havok 的线程抢核。采样落在
`WaitForSingleObject` 里，是因为它每圈都进一次内核，不是在睡。主循环每帧在 `0x11A305A` 调它，载入路径还有约 40 处调用。紧接着的 `0x11A3066`（调 `0x119FB40`）是体素楼换绘制表的接缝（[voxel-render-re.md](voxel-render-re.md)）。

改法（`src/frame_pacing.cpp` `FenceWait`）：`0x111CD49` 的 `call 0x50E00` 改指向 `FenceWait`，对同一个事件
`WaitForSingleObject(ev, 10 ms)`，返回值语义与 `0x50E00` 相同（等到 = 1）。渲染线程一置位就醒；超过 1 s 时原版每圈抽一次消息，
现在每 10 ms 抽一次（等不到的那 10 ms 才回到循环头）。`0x111CCC4` 的第一次查询、`Sleep(0)` 与消息泵不动。只在
`0x111CD39..0x111CD52` 与 `0x50E00` 整个函数的签名都符合时才改，否则记一行 `PACING the render fence loop ... left as it is`。

## DXGI 最大排队帧数（2026-11-24）

EDF.dll 只在设备初始化 `0x111B420`（唯一调用者 `0x11A33DF`，`rcx` = 渲染器 `0x2136FF0`）的 `0x111B646` 对设备
（渲染器 `+0x80`）QI 一次 `IDXGIDevice1`（IID 在 `0x1A3B768`），只为调 `GetAdapter`，随即 Release；全 DLL 不调
`SetMaximumFrameLatency`，所以排队上限是 DXGI 默认的 3 帧。`D3D11CreateDevice` 只经 `0x12DAED0` 在 `0x111B595` 调一次，
设备只建一次；`0x111B220` 重建的是交换链，设备属性保留。

Present 是游戏线程经 `0x111D890` 录进渲染环的命令，渲染线程在 `0x1118B45` 执行。GPU 跟不上（n ≥ 2，追帧后 8 帧
SyncInterval = 0）或显示器刷新率不高于 59.94 Hz 时，3 帧队列会填满，输入到画面多 1–2 帧。

改法（`InstallFrameLatency`）：`0x11A33DF` 的调用改指向 `DeviceInitHook`，原函数返回真后对设备调
`IDXGIDevice1::SetMaximumFrameLatency(ini MaxFrameLatency)`，`0` 不设（默认，2026-11-24 起；blast 重场景 A/B 里设 1 的三局有两局整局降速，见计划 B 线）。游戏代码只改这一处调用，日志一行
`LATENCY max frame latency 1 (was 3)`。

## 交换链：翻转模型、撕裂、可等待对象（2026-11-24，阶段 3，只在开发开关 `FrameRateFlip=1`）

**玩家默认不启用**（#386 审查）：`FrameRateCap≠0` 时只装 Present 统计（下面的叶子小桩，flags 照原版 0，交换链仍是游戏的 blt；跟刷新率靠 SyncInterval 1）。翻转模型、撕裂、可等待对象整套只在 ini `FrameRateFlip=1`（发布的 ini 里没有）下装，原因：
- 改模式除了重建，还有**原地切全屏**：`0x111CAC3`（`[rax+0x50]` = `IDXGISwapChain::SetFullscreenState`）与 `0x111BF4D`，不重建链。允许撕裂的窗口链切成独占全屏后，带 `DXGI_PRESENT_ALLOW_TEARING` 的 Present 返回 `DXGI_ERROR_INVALID_CALL`，原版 `0x1118B48` 只处理 `0x887A0005..7`，这一帧被静默丢掉（上限高于刷新率时画面冻结，跟刷新率时每次追帧后丢 8 帧）。要做就得在切全屏后清掉 tearing 标志。
- `0x111B220` 先 Release 并清零渲染器 `+0x90` 再 CreateSwapChain，中间没有 ClearState / Flush；两次建链都失败时 `+0x90` 为空，Present 小桩 `0x1118B2F` 取空指针会崩。
- 最小化时可等待对象不触发，帧门每帧等满 100 ms。
- 初版在 MSAA 下回退 blt。2026-12-13 增加了窗口模式下的多采样解析，见下方复测记录。
切全屏、改分辨率、最小化等场景仍需单独实测。

交换链在 `0x111B220` 建（调用者 `0x111B77B` 设备初始化、`0x111C8EC` 切 AA 开关时重建；改分辨率走 `ResizeBuffers` `0x111BE39` / `0x111EF0F`，切全屏走原地 `SetFullscreenState`，见上）。渲染器
`+0xA8..+0xEF` 的描述拷到栈 `rsp+0x30`，`0x111B33D` `mov rax,[rcx]; call [rax+50h]` 调 `IDXGIFactory::CreateSwapChain`
（`rcx` 工厂 = 渲染器 `+0xF8`，`rdx` 设备，`r8` 描述，`r9` 输出）。原版描述是 blt 模型：`SwapEffect DISCARD`、1 个缓冲、
`ALLOW_MODE_SWITCH`。窗口 / 无边框下每帧经 DWM 复制（多一个刷新的延迟），可变刷新率跟不上帧，高于刷新率的帧上不了屏。
MSAA 在 `0x111B28D` 用 `CheckMultisampleQualityLevels` 选，翻转模型不许多重采样后缓冲。

`src/swap_flip.cpp`：
- `0x111B33D` 的 6 字节改成 `call` 近处小桩 → 插件的 CreateSwapChain：`FLIP_DISCARD`、2 个缓冲；窗口模式且
  `IDXGIFactory5::CheckFeatureSupport(PRESENT_ALLOW_TEARING)` 为真时加 `ALLOW_TEARING`；帧门开着且 `MaxFrameLatency > 0` 时加
  `FRAME_LATENCY_WAITABLE_OBJECT` 并对 `IDXGISwapChain2` 设排队帧数（设备上的设置对这种交换链不再起作用）。
  采样数 > 1 或系统拒绝时按游戏原描述建，记一行日志。
- Present（渲染线程，`0x1118B36` `mov rax,[rcx]; xor r8d,r8d`，SyncInterval 在 `xmm0` 第 3 个 dword，随后进 `edx`，`0x1118B45`
  调 vtbl `+0x40`）：6 字节改成 `call` 叶子小桩，SyncInterval 为 0 的帧 flags 传 `DXGI_PRESENT_ALLOW_TEARING`。
- 可等待对象：帧门（`frame_rate.cpp GateCount`）决定这一帧要跑之后、数 tick 之前等它（最多 100 ms），这一帧的输入和 tick
  在 GPU 能接帧时才取。改模式重建交换链会换新对象，旧句柄不关（游戏线程可能正在等它），每次改模式漏一个句柄。

## 主循环里按帧而不是按 tick 执行的点

主循环（`0x11A2ECA` 起）每帧：`n = min(0x11DAE60(), 3)`，`dt` = 实际帧间隔（秒表 `0x66D00`），再调 `Application::Update`（`0x705530`，`Application` vtable `0x17E91A8` 槽 1，从 `0x11A3006 call [rax+8]` 进入），参数是 `{dt, n}`（`[r14]` / `[r14+4]`）。原版的等待保证 `n >= 1`，所以「按帧」与「按 tick」只在追帧（`n` 为 2、3）和下面那一种 0 tick 帧上不同；若有 MOD 让游戏在 0 tick 时也出帧（如第三方 120 fps 研究包），下面这些点就会多跑（怎样让多出的帧有意义而不出错，见 `docs/re/unlimited-fps-re.md`）。2026-11-08 静态核实：

| 地址 | 是什么 | 怎么按帧跑 |
|---|---|---|
| `0x705633` | `call [SteamAPI_RunCallbacks]`；接着 `0x705639` 前台检查 `0x1183D60`，变了才 `EOS_Platform_SetApplicationStatus`（`0x705686`）；`0x705693` 调 `0x788460`（全局对象 `[0x20B2AC8]` 的 Update，第三方分析称 net::Network::Update，我未从 RTTI 核实名字）；`0x7056AE` 调 `0x12ADB30`（内调 `EOS_Platform_Tick`，已核实导入） | 每次 `Application::Update` 跑一遍，不看 n |
| `0x1188480` | 输入回调 `0x1188270` 里 `0x11832D0(cl=1)`：取滚轮累加量 `[0x21360C0]` 并清零（窗口过程 `0x1183E20` 在 `0x1183FE3` 累加） | 回调由初始化 `0x1185C30`（`0x11A378A`）经 `0x11827B0` 挂到输入对象 `[0x20B2888]`，主循环 `0x11A2FF3` 每帧以同一对象调 `0x1182A10`（未逐层核实它就是派发该回调的那一步）。0 tick 帧会把滚轮取走 |
| `0x705963` | `Application+0x6C` 计数：`> 0` 时每帧 `dec`，并调 `0x77200` | 按帧减，不乘 n；同函数 `0x705592` 的 `+0x68` 按 `dt` 累加（与帧率无关） |
| `0x7056BA` | `call 0x1230A0`，参数只有 `rcx = [0x20B2990]`（第三方称 MapMgr::Update） | 每帧一次，不传 n。第三方说它每次给叶子 / 风动时间 +0.0125：2026-11-10 核实，`0x12341F` 处 `MapMgr+0xCC += MapMgr+0xC8`，`+0xC8` 是 `0x121555` 写入的立即数 `0x3C4CCCCD`（0.0125），不是常量表（所以之前按常量地址没找到） |
| `0x1198E33` | `System::Update`（`0x1198DA0`，`0x705715` 调，`r12d = n`）：未暂停时 `[System+0xCE4] += n * (1/60)`，再 `0x112BAA0(&0x2139A90, …, 时间)` 把时间发给 XGL 着色器 | 每帧发一次；时间按 n 推进，0 tick 帧发的是同一个值 |
| `0x1198FB0` | `test r12d,r12d; je 0x1199734` | n = 0 时跳过整段固定步模拟（`0x1198FB9..0x1199734`） |

原版自己的 0 tick 帧：`0x11A2FAC` 若 `[rdi+9]` 置位（谁置它未查），清掉它并令 `dt = 0`、`n = 0`、`[rdi+0xC] = 0`，这一帧走上表的按帧路径、跳过 `0x1198FB0` 之后的模拟。

## 实测（2026-11-07，M001，难度 1，后台挂机，A/B 交替各 2 次）

A 与 B 是同一份源码；A 不调用 `InstallFramePacing`。PERF 来自插件的 `Debug=1`，统计进入任务 10 s 之后、每 5 s 一行，共 26 行，约 7800 帧。

| | 超过 20 ms 的帧 | 每 5 s 最差帧（中位数） | 进程 CPU（75 s 内） |
|---|---|---|---|
| A 原版等待 | 19.0% / 18.0% | 31.8 / 31.9 ms | 110.8 / 108.7 s |
| B 改后 | 0.03% / 0.05% | 18.3 / 18.3 ms | 36.0 / 36.6 s |

内存不变：两者任务中提交约 4.1 GB（峰值 4.5 GB），工作集约 0.5 GB。

## 没有改的

- 提交内存约 4 GB，其中常驻 RAM 只有 0.5–0.9 GB，其余是游戏预先提交、没有碰过的堆，只占提交额度、不占内存，不值得动。

## 秒级长帧：外部负载饿死，不是插件（2026-12-01，实机第 3 轮，拍板台 pr470-a28da7a6）

现象：IG_CRATER601 刷 45 只敌人后单帧 17.6 / 12.8 / 16.3 s；M119 段 SLOW FRAME 8–38 s、jets 预加载 101 s（平时 0.9–3.9 s）并写了 hang dump。

- 时间对得上外部负载：按各 worktree `build/.ninja_log` 还原，长帧窗口与别的会话编译窗口逐段重合（01:52:20–01:53:40 编译 ↔ 01:52:35–01:53:18 长帧；01:54:40–01:55:40 编译 ↔ 01:54:42–01:55:40 的三个 12–17 s 帧；M119 加载 01:41–01:47 ↔ 另一会话 ctest/selftest 01:39–01:49:46）。编译一停（01:55:41），同一局 traincity 91 只敌人约 30 fps、最差 743 ms，cave01 / m203 也平稳：敌人数量不是原因。
- 长帧里跑了的步都很快（约 5.7 ms 一步，一帧只 3 步），PRESENT 0/s，SYNC LOAD 63 s 里 +0 次（游戏线程没有读文件），时间不在插件每步的工作里。
- dump（jets 阶段）：游戏线程在 `crew::PreloadPlayerJets` ← `crew::MissionStart` ← 预载钩子 ← `EDF+0x1B8F57`，栈顶 `EDF+0x7A3780`（往渲染命令环投预载命令）→ `0x51D00` 环满时 `WaitForSingleObject(ring+0x10, INFINITE)`（`0x51D2F`）。即预载由渲染线程执行，游戏线程只在环满时等；平时这只是加载画面的 1–4 s，不是游戏中的卡顿。写这个 6 MB 的 dump 本身花了 67 s，整个进程都在挨饿。
- dump 里的优先级：进程 BELOW_NORMAL（autopilot 的 `below_normal`），NVIDIA 驱动 `nvwgf2umx` 的约 80 个工作线程是 THREAD_PRIORITY_IDLE（绝对优先级 1），低于 idle 类进程的普通线程（4）。插件不改任何线程 / 进程优先级。
- 推测（未实机证实）：别的会话的编译（普通优先级）/ 测试把核占满时，被压到 below normal 的游戏、尤其是绝对优先级 1 的驱动工作线程拿不到 CPU，渲染线程等驱动、游戏线程等渲染命令环。

为此 Debug=1 时每个 ≥1 s 的帧多记一行 `HITCH`（`src/perf_probe.cpp`）：这一帧里游戏线程自己的 CPU、游戏进程用了几个核、整机忙几个核。`python tools/perf_report.py --hitches <log>` 按它判 computing（游戏线程一直在算）/ starved（整机 ≥90% 忙且别的进程占 >1 核）/ waiting（机器空闲但游戏线程不在 CPU 上：渲染线程、驱动、锁、IO）。下一轮实机在同一局里分别在安静和有编译时刷 45+ 敌人，看两组 HITCH 的判定即可证实或推翻上面的推测。

## 第 4 轮：饿死的两层根因、后台帧率、Heigen02 白屏（2026-12-01，离线复现，拍板台 pr474-cdb95d36）

### 1. 外部负载饿死游戏（已离线证实，已修）

- **check.py / selftest 从来没真的降到 idle。** 旧写法 `ctypes.windll.kernel32.SetPriorityClass(k.GetCurrentProcess(), 0x40)` 没设 restype / argtypes：`GetCurrentProcess()` 的伪句柄 -1 被当 int 截断后传回去，调用返回 0 且没人看。对运行中的 `check.py --full` 逐秒采样：python.exe 与各测试 exe 全是 base 8、NORMAL（0x20）。第 4 轮 check 05:45:31 开跑，05:45:40（build 阶段）游戏只拿到 0.02–0.11 核、15 帧 1.3–7.5 s：普通优先级的 check 对 BELOW_NORMAL 的游戏，正是上一节的推测。
- **就算真降到 idle 也不够。** 游戏里 NVIDIA 驱动的约 80 个工作线程是 THREAD_PRIORITY_IDLE，在任何优先级类里绝对优先级都是 1，低于 idle 类普通线程的 4；它们只能等平衡集管理器隔秒级的临时提升。离线测：16 核全被 idle 类负载占满时，一个 THREAD_PRIORITY_IDLE 工作线程中位等待 47–62 ms、最长约 0.6 s；负载被限制在 12 核、留 4 核时最长 3–7 ms。普通类负载下，普通类进程里的 THREAD_PRIORITY_IDLE 线程最长等 2.8 s、THREAD_PRIORITY_NORMAL 线程最长 15 ms：游戏自己的优先级类对驱动线程无关紧要，进程优先级也压不到 1 以下，只有让出核这一条路。
- **修法**（`pylib/checklock.py` `gentle()`）：check.py、selftest、build.cmd（经 `tools/gentle.py`）把自己和所有子孙放进一个作业对象，由内核用 `JOB_OBJECT_LIMIT_PRIORITY_CLASS` 钉在 IDLE（子进程自己提优先级也会被拉回；不需要特权），并在游戏运行期间（每秒查一次 EDF6.exe）用 `JOB_OBJECT_LIMIT_AFFINITY` 让出最高的 `max(2, 核数/4)` 个逻辑核；游戏退出后掩码恢复全核（标志保留、掩码写回全核：清掉标志的话进程会留在受限核上，实测 Windows 11 26200）。嵌套在别的 gentle 作业里时（环境变量 `EDF6_GENTLE`）什么都不做，由外层作业管。限制必须走 ExtendedLimitInformation（类 9），走 Basic（类 2）配 KILL_ON_JOB_CLOSE 会报错 87。
- **代价**：游戏开着时离线检查 / 编译少 1/4 的核（16 核机上 12 核），会慢一些；游戏不开时没有区别。`check.py --normal-priority` 仍可关掉 idle（让核照旧）。drive.py 继续把游戏设为 BELOW_NORMAL（用户 11-28 要求不卡电脑，且它不是根因）。
- 待实机：同一局在有 check 运行时刷 45+ 敌人，HITCH 不应再判 starved。

### 2. 后台帧率：原版没有后台降速（已静态证伪）

- WndProc `0x1183E20` 不处理 WM_ACTIVATEAPP，WM_ACTIVATE 只改窗口样式；前台标志 `[[0x21361F0]+0x30]` 只有输入 / UI / EOS 读；主循环 `0x11A2ECA–0x11A3116` 里只有 `Sleep(1)`，全模块没有 `Sleep(250)` 一类；Present（`0x1118B45`）不看 OCCLUDED。
- 第 4 轮 A（cap 170，sync interval 0）与 B（FrameRateCap=0，原版节奏）都在离屏、非前台窗口里（前台采样 0 次），A 跑满 170 fps，B 只有约 16 fps：三帧约 265 ms（每帧 3 步）后接约 10 个快帧，正是原版追帧后 8 帧 SyncInterval 0（`0x11A306B` / `0x11A308C` → `0x111D890`）再回到 1 的周期。差别在 sync interval 1 的 Present，不在游戏逻辑。
- 推测（未证实）：drive 的隐藏 / 离屏窗口上 SyncInterval 1 的 Present 会被 DWM 拖慢。反例：11-28 有一次 cap 0 后台跑稳 60 fps，所以不是每次都发生。
- 处理：FrameRateCap=0 是设计上「不装任何东西」，插件不接管节奏；改为在 cap 0 时也记一行 `FRAMERATE FrameRateCap=0: nothing installed ... sync interval 1`，`tools/perf_report.py` 读到 sync interval 1 就在 Frames 下注明「Present 等显示器，后台窗口下的帧率不是玩家看到的，请用高于刷新率的 cap 对比」。
- 待实机：cap 0 + PerfProbe=1 看 fence 列；把窗口挪到屏幕内 / 前台再跑；强制 sync 0 对比。

### 3. Heigen02 白屏 / 品红屏（根因：Hector 等离子子弹 size 借了 Berserker 的变量表达式，飞行尾迹粒子 15–100 宽；2026-12-02 已修）

- SK_HEIGEN02 是地图（移植的 4.1 地图），不是武器。只在任务 301（`edf41:28`，heigen02-301）出现，第 3 轮 heigen02-m119-020 / -079 截图里也有；同图任务 401 正常。
- 白屏早于玩家开火（约 05:58:19 的 hector0–4 截图已白，玩家首次开火 05:58:57），随敌人死亡恢复，不需要重载。排除 GPU 饿死 / 设备丢失（140–170 fps，PRESENT failed 0）与贴图池（TEXPOOL 正常加载无错）。
- 最可能的触发：插件的 4.1 Hector 301 等离子炮（`tools/make_edf41_objects.py`，子弹借 E602_BERSERKER_MIDDLE_SPREAD，颜色最高 (2, 0.5, 5)；HECTOR_WEAPONS ('301','C') 半径 (8, 17)、速度 0.8、1800 帧，`hector_bullet()` 重力 0），该任务 9 门。可能的放大因素：被点光源照亮的 gpufx 烟、炮口 StencilLight ×3。这些都是 4.1 原值，未证实前不改。
- 待实机：固定机位单刷 HECTOR301CC 与 HECTOR301LL 对比；热重载 GpuFx=0 / GpuFxNative=0 / GpuFxLayers=0；等离子半径 3–6、颜色降低的一版；每秒记等离子子弹 / 光源数、sceneLuma 与 `*(EDF+0x20B2958)+0xB00` 处的浮点。
- 2026-12-02 复查（拍板台 pr478-e705337b，M119 03:35:58 正常、03:36:11 74% 白 / 品红，首发 Hector 炮约早 1.6 s）：
  - 上一条「这些都是 4.1 原值」不对。颜色是借来的 Berserker 子弹的（`lerp(1,2)`, `lerp(0.25,0.5)`, `lerp(0.25,5)`，到顶 (2, 0.5, 5)），4.1 Hector 301 炮自己的是 (0.8, 0.2, 3.0, 1.0)：EDF41.exe 炮的发射设置 `0x225690..0x2258B2` 在 `0x2257EC..0x225822` 写子弹 +0x760..+0x76C；同处速度 0.8 + 0.0225·(s+0.1−0.8)、1800 帧、伤害 40·s、半径 8 + 0.45·s（上限 17）、size 3.15。
  - 等离子命中（EDF `0x25C8B0`，由帧 `0x25CCD0` 在 +0xF06 为 0 且（+0x818 && +0xF05）或（+0xC34 bit1 && +0xF04）时调用）生成特效（大小 R/5·scale）和 PointLight（`0x2E50C0`，vtable `0x17A1080`）：半径 10·R·scale、持续 (int)(42·R/5·scale) 帧，颜色取子弹 +0xB80。R 在 +0xB60，scale 在 +0xF28（explosion_effect_scale）。4.1 的命中 `0x18CB50` 是同一段算法（光 `0x1B15F0`，颜色 +0x340，R +0x320），所以半径 80–170、67–143 帧是 4.1 原样，错的是颜色。
  - 截图里的偏色是 R>G 的品红，与子弹颜色一致，不是插件炮口 / 蓄力球的蓝（G>R）；401 炮走同一条插件 Effects（kind 1、同一蓝闪、kBright×3、StencilLight 半径 30）却正常，而 401 炮发的是 RocketBullet01，没有这盏光。天空变暗是自动曝光被拉低，不像 NaN。插件 `src/edf41ai.cpp` 的 StencilLight 输入是有限常数。故不支持「kBright×3 / 粒子 + StencilLight 同帧 / 蓄力球 NaN」的假设（推测，未实机排除）。
  - 修：`tools/make_edf41_objects.py` `HECTOR_PLASMA_COLOR`，等离子子弹颜色改为 4.1 的；`tools/selftest.py` `edf41_hector_alias` 断言两门炮的子弹颜色。没有加限幅。
  - 未证实：4.1 颜色总亮度约为旧值的一半（和 4.0 对 7.5），只换颜色是否足以消除 9 门炮叠加的白屏，要实机。诊断：`tests/autopilot/plasma_probe.cpp`（`probe plasma [0-3|cycle S]`），每次命中记 R、原色、光半径 / 帧数，并可在同一局里把命中颜色切成 4.1 / 旧借色 / 黑（无光）对比。
- 2026-12-02 第二次复查（同一局内 A/B，`tests/autopilot/plasma_probe.cpp` 的 `probe plasma N` 与 ini 热重载开发键 `Edf41HectorFxDev` 分段切换，每秒截图、按亮像素占比打分；下表为各段画面亮像素占比均值）：上面两条结论都要更正——不是命中光的颜色，也不是 gpufx / 炮口光。
  - 只换颜色不够：装 4.1 颜色后仍白屏（ab3 基线段 39.5%）。
  - 排除 gpufx：GpuFx=0 段仍 13.9%（最高 43%，品红）。排除命中特效与命中 PointLight：probe 3（命中颜色与光置黑）段仍 37.3%，10 张里 8 张白。排除插件炮口蓄力球 / 闪光 / 光（Edf41HectorFxDev 位 1/2/4）：位 1 段仍 23.4%。排除火箭、机枪与空袭：等离子炮 Hector 约 200 s 全灭后，火箭、机枪、空袭都在，白屏为 0。
  - 锁定飞行尾迹：probe 4（每帧把 PlasmaBullet01 两组尾迹发射器 +0xF50 / +0x1190 的颜色置黑，命中也置黑）的段降到 3.2% / 6.4%，同局相邻的原样段 26.1% / 21.2%。截图里是几百米宽的品红白云，Hector 离镜头 600–900 m。
  - 尾迹为什么这么大：子弹 size 不是常数。借来的 E602_BERSERKER_MIDDLE_SPREAD 子弹 size 是表达式 `lerp(0.5, 1.0, V278)`（push 0.5、push 1.0、变量 0x116、call 0x80000006，t 不夹到 0..1）。实机读子弹 +0xB70（SGO 的 size）为 150.5 和 1000.5，即这时 V278 是 300 / 2000（这个变量是什么未查明，推测是发射者语境下的变量，在 Berserker 身上落在 0..1）；ctor `0x25B650` 把 +0xB70 抄到 +0xF20 作尾迹粒子尺寸基数，同一局读到的尾迹尺寸是 15.05 / 100.05（size/10）。4.1 Hector 301 炮的 size 是常数 3.15（EDF41.exe `0x2257CE` 写 +0x74C），等离子速度 0.8、寿命 1800 帧都是 4.1 原值。
  - 同一缺陷还在机枪上：借来的 E602_BERSERKER_MIDDLE_MG 子弹 size 是 `lerp(0.75, 1.5, V278)`。4.1 的 301 机枪 size 0.6（`0x22638E`），401 机枪 1.6（`0x228B42`，该类子弹参数整体后移 0x20，速度在 +0x754）。4.1 的 6 个 Hector 武器类在 vtable 槽 `0xA98930` 起依次是 301 炮 / 机枪 / 发射器、401 炮 / 机枪 / 发射器，盾没有发射类，所以盾的空发射项 size 写 0。
  - 修：`tools/make_edf41_objects.py` `HECTOR_BULLET_SIZE`，等离子和机枪子弹 size 改为 4.1 的常数，盾写 0；火箭在同一 PR 里改为 4.1 的 size / hit_size_adjust / 颜色（`HECTOR_ROCKET_LOOK`：401 炮 50 / 0.1 / (2, 1, 4, 1)，发射器 5.2 / 原值 / (1, 0.25, 0.25, 1)×1.03。之前把爆炸半径 30 写成了 size，颜色是 Grand Mother 的绿）。`tools/selftest.py` `edf41_hector_alias` 断言这些值。
  - 第 2 次实机的白屏里混有外部负载饿死的长帧（本文「秒级长帧」一节），所以那一轮的亮度不能直接和这次比。
  - 修后实机（同图同任务一局，装修正后的 23 个 HECTOR*.SGO，测后逐字节还原）：每发等离子命中时读到的 size 都是 3.15、尾迹尺寸 0.32；原样段亮像素占比 2.6% / 6.4% / 6.6%（最高 9.9%），和同局尾迹置黑段（1.9%）同一量级，修前同位置原样段是 21–39%。地平线上剩下的亮团是空袭和火箭爆炸，局部的，不再整屏品红。

## 2026-12-26 · 仅测试进程的 4× 与 8× MSAA 对照

当前 EDF.dll 的启动路径在 `0x7006BE` 写入采样上限 8、质量值 `0xFFFFFFFF`。构造器在 `0x11A33C7` 将这对参数装入初始化记录，`0x111B527` 从记录的 +0x10 取出并填入交换链描述。原生开关 `0x1183CD0` 关闭时实际选择单采样。开启时由 `0x111B28D` 检查设备能力。保留原来的标准采样图案，质量值含义见 [Microsoft DXGI_SAMPLE_DESC](https://learn.microsoft.com/en-us/windows/win32/api/dxgicommon/ns-dxgicommon-dxgi_sample_desc)。

两组都经过原来的 `DeviceInitHook`，各用一份 48 字节的栈上副本，只有 Count 不同。初始化入口、参数布局、标准采样图案、原版上限与交换链存放位置均须匹配。原生 AA 开关和游戏配置不改写。测试程序用现有安装清单临时写入插件 INI，退出后按哈希核对还原。

测试专用的 `PerfMsaa` 默认 0。4 和 8 只在自动驾驶会话标志存在、`Debug=1` 且 `PerfProbe>0` 或 `PerfCombat=1` 之一启用时生效。另要求 `FrameRateFlip=0` 且没有 EDF6VR。只测 MSAA 时不改变 DXGI 排队深度。

独立的 4K 测量画布（`EDF6_MEASURE_SURFACE=3840x2160x8`）改用 `FrameRateFlip=1`。D3D11 将 8× MSAA 场景颜色解析到单采样翻转链。双缓冲链只检查可访问的 0 号缓冲，`RVIEW output` 应报告 `buffers=1/2`。

```powershell
python tools/combined_bench.py build/steel8 --msaa 8
python tools/combined_bench.py build/steel4 --msaa 4
python tools/combined_bench.py build/steel8 --compare-msaa build/steel4
```

初始化结束后用主交换链 `GetDesc` 和 `GetBuffer(0)` 取得的实际颜色纹理交叉确认尺寸、格式、采样数与质量，再写入 `PERF MSAA`。呈现阶段另查 `PERF RENDER swap chain`。原生选成单采样或设备降档、缺失证明、两组质量不同，都不能当作有效 4× / 8× 对照。此处的数字针对呈现缓冲，不代表游戏中每张中间纹理也采用同一采样数。

## 2026-12-13 · 窗口模式 8× MSAA 与翻转呈现

开关仍为开发用 FrameRateFlip，默认关闭。最初在 3840×2160 实测旧版开关，日志明确要求 8 个样本并退回 blt。

- 0x1120EE0 通过 0x1120F17 处的 GetBuffer(0) 取 ID3D11Texture2D。0x1120F3C 用这张纹理创建默认 RTV，随后把纹理及视图交给原版渲染器。只拦截这一处取缓冲调用，核对指令、接口标识和建视图调用。截图和录像继续取交换链上的实际结果。
- 设备支持该颜色格式的多重采样解析，且窗口、尺寸和描述符合要求时，创建同分辨率、格式、采样数和质量等级的独立渲染目标，保留深度缓冲路径。交换链改为双缓冲、单采样。通过交换链私有接口持有目标，重建时跟随原链释放。条件不符或创建失败时沿用 blt。
- Present 前用渲染线程的即时上下文解析到当前第零缓冲，然后再运行捕获回调。独占全屏或状态未知时不传撕裂标志。没有跨线程调用即时上下文。
- 离线测试场的 4K 窗口模式下看到 FLIP resolved 3840x2160 MSAA 8，截图中可见飞行器、地面和特效。首次短测带截图，不作为会战成绩。双机、切换窗口模式、录制、分辨率与设备重建未覆盖。因此没有更改玩家默认设置。

## 2026-12-14 · 世界绘制的 D3D11 提交

世界命令的生产与消费已并行。生产端 0x51D60 每 256 个条目自动发布，安全更新后 0x1197A17 和录制返回前 0x119889B 均主动调用 0x111B410 → 0x51DB0。模拟开始时没有一批完整世界命令被扣在队列尾部等帧末。保持原生发布位置和资源寿命。

### 定位

在 0x111B963 只测渲染线程主循环取函数指针的调用。PerfProbe=1 的 PERF REPLAY 按帧显示命令执行与等待读取队列的墙钟时间，PERF COMMAND 按渲染回调列出用时最多的八项。主循环首次进入时单独取的第一条命令不计。active 从读到函数指针后量到下一次读命令前，包括命令内部的参数读取、驱动阻塞和回调，不能当成 GPU 时间。read 含等待游戏线程生产命令，可能与模拟完全重叠。命令表只保存函数地址和计数，不持有模型或队列槽位。关闭详细探针时不安装这处计时。

在 steel-replay-profile 的附加采样段，186 个经 0x11B5A70 的渲染线程栈中，至少 64 个落在相同形式的调用里。0x11E2120 的 Umbra Commander 在九个位置调用立即上下文的槽 111。该调用把累积的命令提交给驱动，频繁调用有额外成本。参考 [Microsoft 的 ID3D11DeviceContext::Flush 说明](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-flush)。

### 边界

- 仅作用于 0x11B5AF9 → Camera::processVisibility 期间同一线程、同一个 Commander 发出的指定命令。用 0x1AE5290 的虚表入口记录当前命令号，嵌套退出恢复上层作用域。逐项核对入口、跳转表与九个调用点，最后激活。安装不完整时已接管的 Flush 仍转发。检测到 EDF6VR 或帧等待未安装时不启用，插件或 FrameRateCap 关闭时原样转发。
- 命令 0、1 的中间提交合并。命令 4 保留每个视图的首次提交和之后每八批一次的提交。0x11E4101 既是命令 4 的出口，又是命令 5 结束遮挡查询后的出口，因此不能直接删掉。命令 5、未识别命令、作用域外的调用始终转发。没有修改任何 Draw、查询结果、可见集合、绘制顺序、帧末 0x1118AC0、Present 或同步栅栏。没有改写 D3D11 设备或上下文的虚表。
- frame_pacing_sigs 核对原生程序指令、查询和帧末路径。frame_pacing_check 检查不同命令、视图重置及连续批次。frame_pacing_install_guard 检查安装顺序与兼容条件。实机计时与覆盖范围见[钢铁洪流复测](../notes/steel-tide-solve.md)。

## 材质遍历 · 2026-12-14

0x1151330 取得技术、通道对应的指令数组，依序调用每个对象的第二个虚函数。渲染线程在原生 0x1145000 中把单个采样器值与上下文 +0x9C8 的缓存比较，在 0x1145180 中把资源视图交给 0x111F3E0，与上下文 +0xF68 的缓存比较。单槽值相同时，两者均直接返回，不再写入上下文或调用驱动。每次比较都用当前上下文中的值。

src/native_material.h 在遍历时内联这两个可直接返回的判断。遇到其他虚表入口、状态变化、多槽、UAV、非常规阶段或越界槽号时原样调用原处理器，仍在该位置处理。没有另建状态副本，不改变着色器或重排绘制。仅在已验证的世界视图中使用，保留视图外的原生遍历。安装前核对遍历、采样器、资源视图和原生单槽处理的函数指纹。九个调用点分别检查目标，未接管的继续走原生。

frame_pacing_sigs 核对当前 EDF.dll，frame_pacing_install_guard 检查安装及回退。native_bone_update 在本机私有映射内直接执行原生材质遍历函数，再运行优化版本。末端 D3D 上下文由测试替身记录。4,096 组随机序列覆盖六个着色器阶段、数组、空绑定、UAV 和插入的其他处理器，逐项比较完整上下文和提交顺序。实测见[钢铁洪流记录](../notes/steel-tide-solve.md)。
