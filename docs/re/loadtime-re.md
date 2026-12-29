# 任务加载越来越慢、单次加载慢、加载卡顿：逆向与修复

2026-12-01。只支持 Steam 版 `EDF.dll`（TimeDateStamp `0x678CCB46`），以下 RVA 都相对 `EDF.dll`。
来源：玩家反馈「同一次启动里，每进一次任务加载都更慢」，只当线索。用户的意思是三件事都要管：
(a) 越来越慢；(b) 单次加载慢；(c) 加载中和任务开头几秒卡顿。
代码：`src/loadtime.cpp` / `src/loadtime.h` / `src/loadtime_logic.h`。
离线证据：`tests/loadtime_native_audit.py`，对 DLL 做 33 项检查；`tests/loadtime_test.cpp`。

进场后角色、武器、住宅墙面和道路由低清变清晰的时间，另见[高清贴图队列与实际读取对照](hd-stream.md)。

## 1. 根因（a）：着色器缓存的键带栈垃圾，缓存只增不减，查找是线性的

渲染器是静态对象 `0x2136FF0`。`+0x80` 是 D3D11 device，在应用初始化前为空。
它为顶点着色器、像素着色器和输入布局各维护一个缓存（`std::vector`）：

| 缓存 | 查找函数 | 条目 vector（begin / size） | 条目大小 | 键在条目内 | 比较方式 |
|---|---|---|---|---|---|
| VS | `0x1162010` | `+0x2A20` / `+0x2A30` | 0x18 | +8 | 4 个 dword |
| PS | `0x1161CD0` | `+0x2A40` / `+0x2A50` | 0x18 | +8 | 4 个 dword |
| IL | `0x115ED70`（另一入口 `0x115F3D0`） | `+0x2A60` / `+0x2A70` | 0x28 | +8 | 8 个 dword |

- 三个缓存共用 `+0x29F4` 的自旋锁：`lock cmpxchg 0→-1`，每 1024 次调一次 `Sleep(1)`，用 `xchg 0` 释放。
- 查找从头到尾逐条比较，没命中就创建新 D3D 对象并追加。这些 vector 从不删除条目，任务切换时也不清。
- `+0x2A10` 是采样器缓存的条数，它的键是完整写入的，没有这个问题。

键在调用方的栈上构造：

- `0x1117AA0(key, code, size)`：只写 `+0`（字节码哈希 dword，哈希函数 `0x111EDC0`）和 `+8`（size qword），**`+4` 不写**。
  - 调用点只有 `0x1161D13`（PS）和 `0x1162053`（VS），前面都是 `lea rcx,[rbp-0x39]`。
- `0x1117AD0(key, code, size, elems, count)`：写 `+0` / `+8` / `+0x10`（元素数组 `count<<5` 字节的哈希）/ `+0x18`（count），**`+4` 和 `+0x14` 不写**。
  - 调用点只有 `0x115EE5C`（`lea rcx,[rsp+0x68]`）和 `0x115F42E`（`lea rcx,[rsp+0x48]`）。

查找按整把键比较，没写的 dword 也算在内。所以同一份字节码只要栈上残留不同，就会被当成新着色器再建一次。

**输入布局还有第二个问题**：`0x115ED70` 会把每个元素的 SemanticName **指针**复制进 desc（`0x115EDD0`），再对整个 desc 数组做哈希。

- 这些名字指针来自 `0x1105DF0`。它把名字驻留到每个网格自己的表里：`0x1106050` 新分配的 0x140 字节对象的 `+0xE0`，由 `0x1106435` 调用。
- 因此每个网格的名字指针都不同。即使没有栈垃圾，两个顶点格式相同的网格也会得到两个布局。

后果：每进一次任务，同样的着色器和布局大多要重新创建一遍，缓存 vector 只增不减，每次查找要线性扫过本次启动里所有历史副本，D3D 对象也一直占着内存。
这样加载就一次比一次慢，和反馈的现象一致。

**修复**（`ShaderCacheKeyFix=1`，默认开启）：
- 在 `IP::kBeforeAppInit` 改写 4 个调用点，指向插件自己的键构造函数。
  - VS / PS：先把 0x10 字节键清零，再调原函数。
  - IL：先把 0x20 字节键清零，再把 desc 复制一份，把名字指针换成名字文本的 FNV-1a64（`NameHash`），用这份副本求哈希。超过 32 个元素（超出 D3D11 上限）时用原数组。
- 改写前核对：签名、每个调用点前的参数指令、全 `.text` 里没有其他调用者（audit）、device 尚未创建。
  - 这样缓存里的每一把键都出自插件。中途改写会和原版键混在一起，所以 device 已存在时直接不修。
  - HOOK 行写成 `fix=4/4`。
- 只影响本机渲染，不发任何网络数据，联机不受影响，也不需要双方都装。

排除过的方向：文件系统、AngelScript、声音集、HD 地图、resmgr 的资源 map、in-flight 列表、`.rmpa`。
诊断 `caches` 行里仍保留它们的大小，实测时可以复核。

## 2. 单次加载慢（b）：阶段拆分

资源工作线程的加载入口是 `0x7A1DE0(WorkThread*, wstring* path, int kind, int group)`。

- 只有 3 个调用点：`0x7A3E26`、`0x7A255B`、`0x7A284B`。
- wstring 容量 ≤ 7 时内联存储，size 在 `+0x10`，capacity 在 `+0x18`。

插件把这 3 个调用点改成计时包装（`LoadTimeProbe=1`，默认开启）：
- 用 `thread_local` 记录子加载的时间，以便算出自身耗时。
- 按扩展名分桶，并记下最慢的 5 个文件。

预载队列的 reserve `0x51D00` 满了会阻塞调用方。所以插件的预载阶段大部分时间是在等队列（背压），不是在干活。
哪类文件真正占时间，要看实机的 `stage worker ext=` 行。

## 3. 卡顿（c）

加载结束后的前 10 秒统计帧时间，写一行 `first10s`：帧数、最差帧、超过 50 ms 和超过 100 ms 的帧数。
现有的 HITCH 行（`perf_report --hitches`）照旧可用。

## 4. LOADTIME 行

每次加载一组，时间跨度从场景组释放（`ReleaseGroupHook`，group 2）到玩家士兵第一次走帧。
如果中间没有释放（第一次进任务、RETRY），就从玩家预载开始算。

```
LOADTIME mission=<行号> n=<本次启动第几次加载> ms=<总时长> from=release|preload
LOADTIME stage release-to-preload ms=
LOADTIME stage preload ms=          游戏自己的玩家预载 + 插件的 MissionStart
LOADTIME stage to-first-frame ms=
LOADTIME stage worker ext=<EXT> n= ms=     工作线程按文件类型的自身耗时
LOADTIME stage worker-total n= ms= wall=
LOADTIME slow <ms> <path>                  最慢 5 个
LOADTIME process cpu_ms= io_read_mb= private_mb= handles=
LOADTIME caches vs= vs_dup= ps= ps_dup= il= il_dup= sampler= resmap= inflight= banks= bankcache= loaders= rmpa= keyfix=
LOADTIME first10s frames= worst= over50= over100=
```

- `caches` 行是在游戏自己的自旋锁下复制键再统计的。
- `*_dup` 是「键字段（哈希、size、元素哈希、count）完全相同的多余条目」：
  - 修复生效时应为 0；
  - 不修时会随加载次数增长。
- `python tools/perf_report.py --loadtime LOG [LOG_B]`：把每个日志整理成一张表，并从第二次加载起用最小二乘算出每一列「每次加载增加多少」。

## 5. 实机验证（父会话排批）

```
python tests/autopilot/drive.py run 1 1 3600 --tour 2,3,5,8 --tour-count 20 --tour-stay 20 \
  --tour-loadouts tests/autopilot/loadouts/ranger_rifle.ini,tests/autopilot/loadouts/fencer_fp.ini,tests/autopilot/loadouts/wingdiver_fp.ini,tests/autopilot/loadouts/airraider_fp.ini
```

对照组在上面命令后加 `--ini ShaderCacheKeyFix=0`。两份 `EDF6VehicleCrew.log` 用 `perf_report.py --loadtime A.log B.log` 对比。

预期：
- 开启修复：`vs` / `ps` / `il` 在前几次加载后不再增长，`*_dup` = 0，`ms` 的斜率接近 0。
- 关闭修复：`vs` / `ps` / `il` 和 `*_dup` 每次加载都在增长，`ms` 的斜率为正。

如果开启修复后 `ms` 仍然在涨，就看 `private` / `handles` / `resmap` / `banks` 哪一列的斜率不为 0，按那一项继续查。
