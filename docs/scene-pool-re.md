# 原版 xgs 作业池的调度替换、Havok worker 数、碰撞图里的 mode-0 等待

针对 Steam 版 `EDF.dll`（TimeDateStamp `0x678CCB46`），地址都是 RVA。结论以汇编为准；没有开游戏，实机数字由主会话测（§7）。
代码：`src/scene_pool.cpp`、`src/scene_pool_logic.h`（调度器），`src/havok_mt.cpp` 的 `ApplyWorkerCount`（Havok worker 数），测试 `tests/scene_pool_test.cpp`。

## 1. 结论

1. xgs 作业池每批的开销来自协议本身：派发 `0x65E90` 对池里**每个** worker 做一次 `ResetEvent` + `SetEvent`，汇合 `0x65F10` 对**每个** worker 做一次 `WaitForSingleObject(INFINITE)`；worker 每次 `lock xadd` 只领一个下标；调用线程只等、不干活。15 个 worker 的池上，哪怕只有 1 个作业，一批也要 30 次内核调用加 15 次等待。
2. 替换：派发 / 汇合两个入口改成跳到插件，作业函数能接受区间（`0x118FC00`、`0x116F610`）的批次交给插件自己的池：一次发布、按块领取、只叫醒需要的线程、worker 先短自旋再 `WaitOnAddress`、调用线程先自己领块（help-first），0 或 1 个作业直接内联。这覆盖了全部 16 对游戏运行期调用点（§2），原来 main 上只改了其中 7 对，动画池那一对（基线报告里 `pre_update (waiting on the xgs pool 0x65F10)` 约 0.92 ms/步，`0x116F671`）没有覆盖。
3. 「Havok 只有 7 个 worker，没用满核」的前提不成立：7 = 物理核数 − 1（`hkHardwareInfo+0x18`），worker 加游戏线程正好占满物理核。原版本来就按物理核配置。这里加了一个可热切换的 `HavokWorkers`，只为 A/B 测「用上超线程」是否有收益；默认 0 = 原版。
4. 碰撞图构建里的 mode-0 等待不是 fork-join 调度开销，而是游戏线程在等单实例任务 PostCollide 这条串行关键路径（§5）。调度器改不动它，本 PR 不改，后续方向写在 §5。
5. 插件自身在游戏线程上的串行工作才是「多核没用上」的主因（基线：插件工作占游戏线程 56.7%，ThinkHook 约 23 ms/步、UpdateObject 约 44 ms/帧、GateHit 约 7.3 ms/帧），不在本 PR 范围内。xgs 池在 main 上的剩余调度开销只有约 0.15 ms/步（System 池）加约 0.92 ms/步（动画池），本 PR 的收益上限就在这个量级。

## 2. 原版协议（已验证）

| 地址 | 作用 |
|---|---|
| `0x65B90` | 池构造（池对象：`+8` worker 表，每项 16 字节、worker 在 `+8`；`+0x18` worker 数；`+0x20` 作业数组；`+0x28` 作业数；`+0x2C` 原子游标；`+0x30` 作业函数） |
| `0x65F80` | worker 构造：`+0x28` 启动事件（自动复位）、`+0x30` 完成事件（手动复位）、`+0x38`=1 运行中、`+0x40` 线程初始化回调 |
| `0x3E630` / `0x3E700` | 线程入口（转 vtable[0]）/ 用异常 `0x406D1388` 给线程命名；线程由 `CreateThread(CREATE_SUSPENDED)` 建 |
| `0x662E0` | worker 循环：先调 `[w+0x40](0, idx)`（非空时），反复 `lock xadd [pool+0x2C]` 领一个下标跑 `fn(arr, i, 1)`，越界就 `SetEvent(done)` 再 `WaitForSingleObject(start)`；退出前调 `[w+0x40](1, idx)` |
| `0x65E90` | 派发：写 `+0x30`/`+0x20`/`+0x28`，`+0x2C`=0，逐个 `ResetEvent(done)` + `SetEvent(start)` |
| `0x65F10` | 汇合：逐个 `WaitForSingleObject(done, INFINITE)`，清 `+0x20`/`+0x28`/`+0x30` |
| `0x1191845` | 建 System 池：worker 数 = `_Thrd_hardware_concurrency() − 1`（16 线程机器上 15 个），初始化回调为 0 |
| `0x116F547` | 建动画池（`0x116F430` 里）：worker 数 = `GetSystemInfo` 的处理器数 − 1，初始化回调为 0 |
| `0x10EBD6` | 在栈上建临时池（FieldRender Initialize `0x10E8B0`，加载线程） |

派发 / 汇合的全部 17 对调用点（`refs` 已穷举），每对之间只重新装入池指针：

| 派发 | 作业函数 | 池 | 线程 |
|---|---|---|---|
| `0x10EBF3` | `0x110F00` | 临时池 | 加载线程（fieldshare） |
| `0x116F67E` | `0x116F610`（16 字节记录，逐项 `0x1165B40`） | 动画池 | 游戏线程（Application vslot_7 `0x704EFB` → `0x116F650`） |
| `0x1193689`、`0x1193769`、`0x1193849`、`0x1193926`、`0x1193A06`、`0x1193B29`、`0x1193C09`、`0x1193CE9`、`0x1193DC9` | `0x118FC00`（128 字节记录，逐项 vt 槽 1） | System 池 `[+0x378]` | 游戏线程 |
| `0x11970CD`（`0x1197A0B` 经 `0x1197090` 进入） | `0x118FC00` | System 池 | 游戏线程 |
| `0x1199174`、`0x119929D`、`0x1199499`、`0x1199633`、`0x11996D3` | `0x118FC00` | System 池 | 游戏线程（System::update） |

`0x118FC00(records, first, count)` 与 `0x116F610(records, first, count)` 都按区间逐项调用；`0x110F00` 不归插件池接管。
作业记录由对象经 `0x13C410` 压进 System+0x358（例如 `0x25DFC6`、`0x2CC876`）。

## 3. 新调度器

钩子：`0x65E90` / `0x65F10` 的第一条指令（都是 5 字节 `mov [rsp+8],rbx`）换成 `E9` 跳到近处的 12 字节绝对跳桩，再到 `HookDispatch` / `HookJoin`。原版路径走蹦床（那 5 字节 + `FF 25` 跳回 `+5`），逐字节执行原版。安装前核对派发、汇合和两个区间循环的指纹；先装汇合、再装派发，两个都装上之后才建 worker，最后置 `ready`（release）。装到一半失败时：只装上汇合则每批都走原版（没有批次被标成插件的），且没有建任何线程。离线审计 `tests/scene_pool_sig_audit.py` 核对这些指纹、`kHead`，以及「17 处派发调用后都紧跟一条重新取同一个池的 `lea rcx` 和汇合调用、此外没有别的调用或跳转到这两个入口」这一 `HookJoin` 按线程归属分流所依赖的前提。

`HookDispatch(pool, fn, arr, n)`：
- 开关关着、作业函数不是两个区间循环之一、`arr` 为空，或当前线程已经有一批没汇合（嵌套）：走原版。
- `n < 2`：调用线程直接跑（`n == 0` 什么都不做），记下「这一批是插件的」。
- 否则 `Acquire` 占用插件池（原子 `exchange`）；占不到（另一个线程正在派发）走原版。占到就发布。

`HookJoin(pool)`：当前线程记着的批次正是这个池、且是插件的，就走插件汇合，否则走原版。

插件池（`scene_pool_logic.h`）：
- 票据 64 位 = 代号 24 位 | 块数 20 位 | 已领 20 位。派发写好描述（函数、数组、作业数、块宽），`pending` = 块数，再用一次 `seq_cst` store 发布票据。
- 领块：`compare_exchange` 把「已领」加 1。CAS 成功才读描述、跑这一块，跑完 `pending` 减 1。
- 块宽 = clamp(作业数 / (4 × 参与线程数), 1, 64)，参与线程数 = worker 数 + 1。
- 唤醒：只为「块数 − 1」（不帮忙时为块数）叫人，睡着的 worker 不比这个多时一次 `WakeByAddressAll`，否则逐个 `WakeByAddressSingle`。
- worker 闲下来先自旋 20 µs 看票据变没变（同一阶段的批次常常挨着），再登记 `sleepers` 后 `WaitOnAddress(ticket)`。
- 汇合：调用线程先领块跑（期间 MXCSR 换成 worker 的值），领空后等 `pending` 归零：自旋 50 µs，再登记 `joinWaiting` 后 `WaitOnAddress(pending)`。把 `pending` 减到 0 的线程看到 `joinWaiting` 就叫醒它。
- worker 数 = 逻辑核数 − 1（与原版 System 池相同），线程在两个入口装好之后建，进程级生命周期。

## 4. 正确性论证

**恰好一次。** 一块只能由把票据的「已领」从 k 改成 k+1 的那一次 CAS 领到，CAS 是对整个 64 位票据的，失败就重读。代号随每批递增，旧批次的票据值不会再出现（24 位代号回绕要 1600 多万批，而一次 CAS 失败后立即重读，不会持有过期值跨过那么多批）。

**汇合契约：返回时本批每个作业都已跑完，写入对调用线程可见。** `pending` 初值 = 块数，每块跑完才减 1（`seq_cst` RMW，含 release）；汇合在读到 `pending == 0`（`seq_cst` load，含 acquire）之后才返回，再补一个 acquire fence。所有块的写入 happens-before 汇合返回。描述在 `pending` 归零前不会被改：只有持有 `busy` 的线程能发布下一批，而 `busy` 在汇合返回时才释放。

**不丢唤醒（worker 侧）。** worker：`sleepers++`（seq_cst）→ 读票据（seq_cst）→ 没变才 `WaitOnAddress(ticket, 旧值)`。派发：写票据（seq_cst）→ 读 `sleepers`（seq_cst）。四个操作都在 seq_cst 全序里：要么派发读到了这个 worker 的登记（会叫醒；若 worker 还没进 `WaitOnAddress`，它进去时比较值已不同，立即返回），要么 worker 读到了新票据（不睡）。`WaitOnAddress` 的虚假返回由循环重读处理。

**不丢唤醒（汇合侧）。** 汇合线程：`joinWaiting = 1`（seq_cst）→ 读 `pending`（seq_cst）→ 非 0 才 `WaitOnAddress(pending, 读到的值)`。完成者：`pending` 减 1（seq_cst）→ 减到 0 时读 `joinWaiting`（seq_cst）。同样的 Dekker 配对：要么完成者看到 `joinWaiting` 并叫醒，要么汇合线程读到 0。上一批迟到的唤醒只造成一次虚假返回，循环重读。`pending` / `ticket` 都在静态对象里，迟到的唤醒不会碰到已释放的内存。

**无死锁。**
- 帮忙模式（默认）：调用线程自己能把所有块跑完，不依赖任何 worker 被唤醒。worker 慢或者根本没起来（加载锁下建的线程还没开始跑）只是少了帮手。
- 不帮忙模式（`ScenePoolHelp=0`，只为 A/B）：靠上面的唤醒论证，至少一个 worker 会醒来并跑到没有块可领；worker 数为 0 时强制帮忙。
- 嵌套：作业里再派发（任何池）时当前线程已有未汇合的批次，走原版；worker 线程上的嵌套 `Acquire` 失败，也走原版。原版池与插件池不共享任何状态。原版里在同一个池上嵌套派发本身就会破坏池状态，游戏不会这样做。
- 两个线程同时派发：后来者 `Acquire` 失败走原版，不等待。
- 作业里抛出的 SEH 异常与原版一样不被处理（原版 worker 线程上未处理异常直接崩溃，这里同样崩溃并由崩溃转储记录）。

**创建 / 复位 / 退出顺序。** 原版池的创建（`0x65B90`）、析构与 worker 线程都不改：插件路径不读写原版池的任何字段（`+0x20`/`+0x28`/`+0x2C`/`+0x30` 在批与批之间本来就是 0，插件批次不碰它们），原版 worker 一直睡在自己的启动事件上，析构时照原版的方式退出。插件池是进程级的，不随任何关卡复位：两批之间它不持有游戏对象的指针（描述里的数组指针只在 `busy` 期间有效，`busy` 只在派发到汇合之间成立，而派发与汇合在游戏线程上是同一函数里紧挨着的一对）。进程退出时，游戏线程不在汇合里，就不会有插件批次在跑，worker 都睡在 `WaitOnAddress` 上、不持锁，`ExitProcess` 直接结束它们。运行中切换开关：开关只在派发时读，配对的汇合按派发时记下的归属分流，切换不会让一批派发走一条路、汇合走另一条。

**同批作业互不依赖（前提）。** 原版协议本身就要求这一点：worker 用 `lock xadd` 抢下标，作业以任意顺序、任意线程、任意并行度执行，汇合前没有任何作业间的同步点。所以同一批里一个作业不能等另一个作业的结果，也不能假定自己在哪个 worker 上跑。插件池按块领取、块内顺序执行，作业间的可能交错是原版交错集合的子集（原版 15 个 worker 能做到的并行，插件池最多同样多）。只有「作业换到游戏线程上跑」这一点超出原版的交错集合，见下条。

**线程身份。** 帮忙模式（默认）与 `n < 2` 的内联下，作业也会跑在游戏线程上，原版只在 worker 上跑。逐个核对的结果：
- 插件的闸门（`object_update_mt.cpp` 的 `GateHit`、`RegisterContainer`）在 `engine.pending == 0` 或窗口关着时什么都不做。窗口是 `0x11993CE`..`0x119945B`，关窗时会全部 flush。五个 System::update 批次（`0x1199174`、`0x119929D` 在开窗前，`0x1199499`、`0x1199633`、`0x11996D3` 在关窗后）都不在窗口内，所以游戏线程跑作业时不会触发 flush。
- `frame_pacing` 的 `activeView`（只影响材质派发 / flush 归属）和 `plugin_work_probe` 的 `gameThread`（只影响测量归属）：作业算在游戏线程名下只影响计数。
- **设备线程模板（会改变路径，已验证）。** 原版 `GetCurrentThreadId` 的调用里有十来处是同一个模板，例如 `0x1122600`（函数头 `0x11225F0`）、`0x113FC60`、`0x113EE70`、`0x1151930`、`0x115DC10`、`0x1174960`：比对 `GetCurrentThreadId()` 与设备对象的 `[dev+0x28]`。相等时把命令（如 `0x1125090`）连同参数直接推进设备的无锁命令缓冲 `dev+0x28a8`（`0x51D00` 取槽 / `0x51D60` 提交）；不等时走 `dev+0x2950` 的加锁路径。`dev` 是渲染器 `EDF+0x2136FF0`（`scope-pip-re.md` §4.4 的 `cmdctx`），`dev+0x28a8` 就是游戏线程录给渲染线程 `0x111B8E0` 的命令环（单生产者）。`[dev+0x28]` 在 `0x111B46E`（设备初始化 `0x111B420`，唯一调用者 `0x11A33DF`，`frame-pacing-re.md`）写成初始化它的线程，即录制命令的游戏线程。所以同一个作业：在原版 worker 上走加锁路径，在帮忙模式的游戏线程上走无锁缓冲路径。命令环本来就是游戏线程独占写的，游戏线程在汇合里跑作业时不会有另一段游戏线程代码同时写它，所以单生产者前提不破；但两条路径进入渲染命令流的位置不同（直接写环 = 命令落在游戏线程当前的录制位置；加锁队列要等它被转进环的那一刻），这一点没有逐个作业证明等价。M001 进出 20/20 次与 stress 实测未见异常，但不是证明。登记为遗留 `pr571-825ec507`：以 `0x1122600` 为起点逐个核对作业 vt 槽 1 里的线程身份分支，列出全部作业 vt 及结论写回本节。`ScenePoolHelp=0` 时作业只在插件 worker 上跑，与原版同走加锁路径，可用作对照。
- 其余 `GetCurrentThreadId` 调用大多是可重入锁的拥有者判断。作业在游戏线程上能重入游戏线程已持有的锁，而原版在 worker 上会阻塞；但原版那种情况必然死锁（游戏线程在汇合里等这个 worker），所以原版的作业里不会出现。

**MXCSR。** 原版 worker 是新线程，MXCSR 为默认的 `0x1F80`。插件 worker 在开始时设成同一个值；调用线程帮忙或内联时先换成 `0x1F80`，跑完换回。

## 5. Havok worker 数与碰撞图的 mode-0 等待

**7 是怎么来的（已验证）。** `0x118F1A9`：`numThreads = [[0x20B8470]+0x18] − 1`，写进 cinfo `+4`，交给池构造 `0x130F380`（调用在 `0x118F1E7`）。`0x20B8470` 是 hkHardwareInfo 单例（ctor `0xA06030`）：`+0x18` = `GetLogicalProcessorInformation` 里 `RelationProcessorCore` 的条数（物理核数），`+0x1C` = 每核线程数，`+0x20` = CPU 特性位。8 核 16 线程机器上就是 7。

**线程数与模拟结果。**
- 碰撞 / 求解图的构建（`0xE7E570`、`0xE82390`、`0xE7D0C0`）只读 hkHardwareInfo `+0x20` 的 SIMD 特性位，不读线程数。
- parallel-for `0x9EB0B0` 的块大小 = max(1, n / (2 × 物理核数))，只取决于机器的物理核数，与 worker 数无关。
- 所以任务图的形状与 worker 数无关，worker 数只改变「哪个任务由哪个线程、按什么时序执行」。
- 父会话的前提「联机下各端核数本就不同，原版必然已容忍」不成立：原版从不让 Havok 池处理队列（`havok-mt-re.md`），原版各端都是单线程跑完整张图。多线程下逐位确定性没有静态证明，阶段 A 实测在无接触场景下单线程与多线程没有差异。改 worker 数不改变这个结论的性质：图相同，只是参与的线程多了。

**上限。** Havok 的每线程静态表 `0x20BEA00`（步长 `0x180`）和 `0x20C43C0`（步长 `0xFF0`）各 32 项（到下一个被引用的地址分别是 `0x3000` / `0x1FE00` 字节），按线程序号取（`0x983010` 写 TLS 槽 `0x213AC78`；游戏线程为 0，worker 为 1..N），所以 N ≤ 31。32 物理核的机器上原版自己就会建 31 个 worker，这是同一二进制本来支持的配置。`HavokWorkers` 再封顶到逻辑核数 − 1。

**改线程数的顺序。** 用原版自己的 setNumThreads `0x130FF70`（pool vt 槽 10，调用前核对槽内确实是它）：队列子对象 vt+0x68 close → pool vt+0x40 waitForCompletion（等每个 worker 退出 process）→ 增（`0x130F850`）/ 删（置退出标志、唤醒、删线程对象）→ 队列 vt+0x70 reopen → pool vt+0x20 processTaskQueue。只在 `BeforeStep`（游戏线程、步进前、pool 正处理本队列）调用：此刻上一步的图已跑完，地面采样批次（`terrainbatch`）是同步图、已完成，队列里没有任务。复位路径（`Detach`，`havok-mt-re.md` §9）不受影响：setNumThreads 之后 `[pool+0x140]` 仍是这个队列，复位前照样 close + wait。

**两池同时活跃 / 超订。** xgs 批次与 Havok 的 `processGraph 0x9EDDB0` 都由游戏线程同步执行、同步汇合，时间上不重叠：System::update 里的批次在步进 `0x119932F` 前后，各自汇合后才往下走。Havok worker 空闲时睡在队列信号量上（`0x9EAE60`），不占核；插件池 worker 批后只自旋 20 µs 就睡。两边同时占核的窗口只有一批结束后的这 20 µs。

**mode-0 等待是什么（已验证 + 已有实测）。** `0xA0F4F0` 是 `hkDefaultTaskQueue` 的取任务循环：一个 CRITICAL_SECTION 保护一个优先级堆；任务完成后递减后继的依赖计数，就绪的入堆，再对空闲线程的信号量（`+0x150`）放行；没有就绪任务时置等待位 → LeaveCS → `WaitForSingleObject(自己的信号量)`（`0x9EAE60`）→ EnterCS。已有实测：25/25 张图里 PostCollide 都是最后完成、都在 worker 上跑，它的回调占游戏线程等待的 88%。所以 mode-0 等待 = 游戏线程在等单实例的 PostCollide（`0xDAC840` → `0xE781D0` 接触事件派发，监听器 Cling `0x6DAC10`、Walk `0x11B94F0`）这条串行关键路径跑完，不是唤醒 / 汇合开销。换调度器省不掉它。后续方向：把 PostCollide 里的接触事件按刚体分区并行派发（Cling / Walk 只写各自对象），或减少进入派发的接触数；这需要单独证明监听器之间互不写共享状态，不在本 PR。

## 6. 逆向结论清单

| RVA | 名字 / 作用 | 置信度 |
|---|---|---|
| `0x65B90` | xgs::ThreadPool 构造（worker 表、数量、作业槽） | 已验证 |
| `0x65E90` | xgs::ThreadPool::Dispatch(pool, fn, arr, n)：逐 worker ResetEvent(done) + SetEvent(start) | 已验证 |
| `0x65F10` | xgs::ThreadPool::Join(pool)：逐 worker WaitForSingleObject(done, INFINITE)，清作业槽 | 已验证 |
| `0x65F80` | xgs 池 worker 构造：start 自动复位、done 手动复位、+0x38 运行、+0x40 init 回调 | 已验证 |
| `0x662E0` | xgs 池 worker 循环：lock xadd 领一个下标，fn(arr, i, 1) | 已验证 |
| `0x3E630` / `0x3E700` | 线程入口 → vtable[0] / 用 0x406D1388 异常命名线程 | 已验证 |
| `0x1191845` | System 池：hardware_concurrency − 1 个 worker，无 init 回调 | 已验证 |
| `0x116F430` / `0x116F547` | 动画调度器构造 / 其中建动画池（GetSystemInfo 处理器数 − 1） | 已验证 |
| `0x116F650` | 动画批次：派发 `0x116F610` 后汇合，再逐项 `0x116C770` | 已验证 |
| `0x116F610` | 动画区间循环（16 字节记录 → `0x1165B40(rec[0], rec[1])`） | 已验证 |
| `0x118FC00` | System 场景区间循环（128 字节记录 → vt 槽 1） | 已验证 |
| `0x10EBD6` / `0x110F00` | FieldRender 初始化里的临时池 / 它的作业循环（加载线程） | 已验证 |
| `0x118F1A9` | Havok 池线程数 = hkHardwareInfo.+0x18 − 1 | 已验证 |
| `0x20B8470` | hkHardwareInfo 单例（+0x18 物理核数，+0x1C 每核线程，+0x20 CPU 特性） | 已验证 |
| `0xA06030` | hkHardwareInfo 构造 | 已验证 |
| `0x130FF70` | hkCpuThreadPool::setNumThreads（vt 槽 10） | 已验证 |
| `0x130F850` | hkCpuThreadPool 增加一个 worker | 已验证 |
| `0x1310060` | hkCpuThreadPool 按 cinfo 建全部 worker（亲和提示 i % 物理核数） | 已验证 |
| `0x13102B0` | Havok worker 线程开头：设线程序号 TLS（`0x983010(0x213AC78, i)`） | 已验证 |
| `0x213AC78` | Havok 线程序号的 TLS 槽 | 已验证 |
| `0x20BEA00` / `0x20C43C0` | 按线程序号取的每线程静态表（32 × 0x180 / 32 × 0xFF0） | 推测（容量按到下一被引用地址的距离算） |
| `0x9EB0B0` | Havok parallel-for：块大小 max(1, n / (2 × 物理核数)) | 已验证 |
| `0xA0F4F0` | hkDefaultTaskQueue 取任务循环（CS + 优先级堆 + 每线程信号量） | 已验证 |
| `0x9EAE60` | 信号量等待 | 已验证 |

## 7. A/B 测量（主会话跑）

ini 键（都在一局内热重载、下一批 / 下一步生效；`ScenePool` 例外：启动时为 0 且 `LivePerf=0` 就不装钩子，运行中改成 1 不生效）：
- `ScenePool`（默认 1）：0 = 原版池。
- `ScenePoolHelp`（默认 1）：0 = 调用线程只等不帮。
- `HavokWorkers`（默认 0 = 原版的物理核数 − 1）：例如 15 测用上超线程。

`PerfProbe=1` 时每个报告周期一行：

```
PERF SCENEPOOL frames= batches= inline= jobs= chunks= caller= wakes= join_sleeps= ms= wait_ms= stock_batches= stock_jobs= stock_ms= busy= ms_per_frame= stock_ms_per_frame=
```

`ms_per_frame` 是插件池上每帧从派发到汇合的总时间（含作业本身），`stock_ms_per_frame` 是走原版的批次同样计的时间。`ScenePool=1` 时前者有值、后者接近 0；`ScenePool=0` 时反过来。比较两者就是这一层的收益。`HavokWorkers` 改动时记一行 `HAVOKMT worker threads A -> B`，收益看 `havok_update` 和帧时间。
