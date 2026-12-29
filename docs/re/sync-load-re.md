# 资源缓存 0x84E80 的未命中同步加载（hitch-2）

2026-11-24，静态逆向（`vanilla-code` 汇编，结论以汇编为准）。地址均为 EDF.dll（TimeDateStamp `0x678CCB46`）的 RVA。
探测：`src/sync_load_probe.cpp`；离线核对：`tests/sync_load_probe_native_audit.py`（ctest `sync_load_probe_native`，需
`EDF6_NATIVE_DLL`）。审查条目：`docs/reviews/2026-11-24-optimization-audit.md` hitch-2。

## 结论

- `0x84E80(cache, out, key)` 是资源缓存的「取或读」：`cache` 是全局 `0x20B28D0`（CreateObject `0x11945E0` 在 `0x11946DF`
  调它，全 DLL 共 39 处调用），`key` 是 `{ std::wstring 路径 (+0..+0x1F)；uint 哈希 (+0x20) }`，`out` 是 16 字节句柄
  （条目指针 + 缓存指针；条目 +0x70 是引用数）。H
- **未命中时在调用线程里同步读文件**，审查里推测的「经 `0x89360`」不准确：`0x89360` 只是把新条目插进已完成表（`std::map`
  find-or-insert，节点 0x78 字节），真正读文件的是条目 +0x68 的读取器。H
  - `0x85012 call [0x2005540]`：读取器工厂（启动时按 CPK / 散文件写入 `0x73970` → `CpkContentFileReader`，或
    `0x42C90` → `FileReader`），对象存条目 +0x68。
  - `0x8502A call [vtbl+8]`（`0x74970` / `0x42D80`）Open(条目 +0x48 缓冲, 路径)：`0x3E5A0` **新建一个线程**
    （`CreateThread` 挂起再 `ResumeThread`）去读文件，`0x3E700` 只是给它起线程名（`0x406D1388`）。
  - `0x85052 call [vtbl+0x10]`（`0x74BB0` / `0x42D10`）Wait(0)：参数 0 时走 `0x3E690`，
    **`WaitForSingleObject(线程, INFINITE)`** 后关句柄。所以每次未命中 = 起一个线程读完整个文件，调用线程阻塞到读完。
  - 读完只是字节进了条目缓冲；SGO / MDB 的解析在调用方（例如 CreateObject）之后做，不在 `0x84E80` 里。M
- 第二种阻塞：**等在读条目**。查找 `0x9C950` 先查「在读表」（`cache+0x10`，锁 `cache+0x50`），命中在读条目时在 `0x9C9F4`
  锁该条目的互斥量（条目 +0x50，读的线程从 `0x84FB3` 起一直持有到读完 `0x85118`），即等别的线程（例如加载线程的预载）把它读完。H
- 未命中分支结构（`0x84E80`）：
  - `0x84ECF call 0x9C950` 第一次查找（r8 = key，来自 r15）；`0x84ED9 test r14,r14; je 0x84F33`：命中走 `0x84EDE`，
    加引用后 `0x84F2E jmp 0x85159`。
  - 未命中 `0x84F33`：新建条目互斥量（`0x50C90`，0x28 字节）并锁住，`0x84F65 call 0x891C0` 插进在读表，解锁
    `cache+0x50`；锁 `cache+0x28`，`0x84FDA call 0x89360` 插进已完成表，解锁；然后上面的工厂 / Open / Wait。
  - 读失败（文件不存在）：`0x850CD call 0xBAF80` 删掉已完成表里的条目、`0x850EF call 0xBAD10` 删在读条目，`out` 置空，
    `0x8510F jmp 0x85159`。这就是 `0x11947EC` 故意崩溃前看到的空句柄（`docs/re/mission-airstrike-re.md` §3a）。
  - 读成功：条目引用数清零（`0x85111`），删在读条目（`0x85131 call 0xBAD10`），`0x8513F call 0x9C950` 再查一次填 `out`。
  - 三条路都在 `0x85159` 汇合，`0x8515D call 0x50BE0` 是最后一次解锁（`cache+0x50` 的锁守卫）。函数序言之后 rsp 不再变，
    所以同一次调用里各个调用点的返回地址槽地址相同，探测按它配对（嵌套调用也能分开）。H
- 锁：`0x50BC0` 构造锁守卫并加锁，`0x50BE0` 析构（持有则解锁），`0x50C60` 解锁，`0x50C10` 重新加锁；`cache+0x50` 可重入
  （`0x84EBF` 已持有，`0x9C979` 再锁）。M

## 探测（`src/sync_load_probe.cpp`）

- Debug=1 且 `SyncLoadProbe=1`（默认 1）或开发测试预装时，在 perf_probe 之后安装。已安装的探针在最外层缓存调用开始时读取开关，嵌套调用一起收尾。
  - 随包 ini 保持 `SyncLoadProbe=1`（2026-11-29 定，#376 遗留）：它只在 Debug=1 下装，每次读文件约 0.22–0.25 µs、一次进关
    约 0.15 ms，玩家回传的日志正是查进关卡顿（含 #385 的偶发长阶段）的证据；测量性能时 perfrun 自己不依赖它。
  - 帧锚点没装上（`HOOK perf frame=0`）就没有游戏线程可认，直接写一行
    `HOOK sync load probe NOT installed: no frame anchor` 并不装。
  - 先逐字节核对 14 段签名（序言、缓存锁、key 来源、命中判断、两条 jmp、工厂 / Open / Wait、读失败、出口），任何一段不符就写
    一行 `HOOK sync load probe NOT installed: the bytes at 0x...` 并不装。
- 五个调用点链式接入（`perfprobe::ChainCall`：只接受原函数或别的钩子的 near thunk）：`0x84EBF`（缓存锁 `0x50BC0`，
  `cache+0x50`：计时起点，锁等待也算进 SYNC WAIT）、`0x84ECF`（查找，记 key 与等待）、`0x84FDA`（标记未命中）、
  `0x850CD`（标记文件不存在）、`0x8515D`（出口：解锁之后结算）。中途某处接不上时写
  `HOOK sync load probe NOT active: the call at 0x...`（带调用点 RVA 和已接数），已接的只透传。
- 只在游戏线程（perf_probe 帧锚点 `0x11A2FF3` 每帧记下的线程）上记账；别的线程（加载线程的预载、菜单的模型作业线程）直接透传。
- 配对（`src/sync_load_logic.h`，单测 `sync_load_logic`）：按返回地址槽的地址（同一次调用各调用点相同，栈向下长）。
  新调用开始时先弹掉帧地址 ≤ 它的条目：那些是异常展开掉、出口没跑的调用，不弹的话同一栈深度再进来会叠在残条目上，
  深度回不到 0，日志就停了。出口时弹掉帧地址 < 它的条目（展开掉的内层）。
- 最外层 `0x84E80` 返回后（此时不持有缓存锁）才写日志：
  - `SYNC LOAD <路径> <ms> ms`：游戏线程上的一次未命中（从拿缓存锁 0x84EBF 到最后一次解锁 0x8515D，不含 0x84E80 的序言和尾声）；文件不存在时末尾加 `not found`。
  - `SYNC WAIT <路径> <ms> ms`：拿缓存锁加第一次查找共 ≥ 0.5 ms（锁被别的线程占着，或别的线程正在读这个条目）。
  - `SYNC LOAD STATS since load, game thread: ...`：累计调用数、读次数与总毫秒、等待次数，上一行以来（约 10 s）的增量
    `the last N s: +calls, +loads (ms), +waits (ms)`（第一行没有上一行，这段写作 `since load: ...`），钩子自身每次调用的耗时
    （含它自己的 QPC 读数），最多每 10 s 一行。

## 实测

2026-11-24 测试场一次（`drive.py run range`，`DebugSpawn=1`，build `8f5f855f`，DLL sha256 `43d889f6…`，日志 loading 14:04:59
与本次启动吻合）。离线部分（安装、13 段签名、4 处链式接入）由 ctest `sync_load_probe_native` 证明，实机只用来收清单。

- 安装：`HOOK sync load probe=1`。钩子自身开销（`SYNC LOAD STATS`，QPC 计在钩子代码内、只算游戏线程）：**0.22–0.25 µs 一次**，
  从启动到进关共 605 次缓存调用 ≈ 0.15 ms，相对进关 7.1 s 的同步读可以忽略，所以不再做装 / 不装的实机 A/B。
  非游戏线程的透传只多一次原子读和 `GetCurrentThreadId`，没单独测。
- 游戏线程上 72 次未命中、共 7101 ms（最长 510 ms），0 次 SYNC WAIT、0 次文件不存在：

  | 功能 | 次数 | 合计 ms | 最长 ms | 时机 |
  |---|---|---|---|---|
  | 任务列表 `MISSIONLIST*.SGO`（原版 3 次重读 + 测试场包 2） | 5 | 1236 | 475 | 主菜单 / 选关 |
  | 菜单 UI（鼠标指针、小 loading） | 7 | 379 | 141 | 主菜单 |
  | 读取画面 UI + `MISSION.RMPA` | 14 | 706 | 164 | 进关读取画面 |
  | 地图 `.MAE` / `ADDITIONAL_MAP_PARAM.DSGO` | 2 | 262 | 158 | 任务第一帧 |
  | HUD（副武器槽、受伤显示） | 3 | 396 | 216 | 任务第一帧 |
  | 原版载具武器 `WEAPON\V_*.SGO` | 27 | 3020 | 510 | 任务第一帧（测试场摆放的载具） |
  | 插件载具武器 `WEAPON\EDF6VC_*.SGO` | 14 | 1102 | 272 | 任务第一帧（同上） |

- 后 4 组都落在插件预载阶段（`MISSION phases done` 14:05:50）之后那个 6.5 s 的帧里（`SLOW FRAME ... 6519.9 ms`，
  14:06:08.9–14:06:15.3）：载具对象创建时现场读它的武器 SGO。插件的 `player vehicles` / `support vehicles` 阶段都是 0 ms、
  `DEBUGSPAWN ... 0 vehicles preloaded`，即载具本体之外的武器 SGO 没有预载。这一帧是否在淡入之前（玩家是否看得到）没确认。
- 没测到的：M001 / RM015 两次都是 Steam 150 s 内没起游戏（没有 EDF6.exe，文件已逐字节还原）；测试场里的空中支援呼叫
  按键落在上面那段读取里，菜单没打开（无 `DEBUGSPAWN menu open`），所以「任务中途呼叫」的同步读没有数据。
