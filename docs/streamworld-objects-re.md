# 流式大世界：任务中途增 / 卸地图物件（建筑、道路件、树、桥）

EDF.dll TimeDateStamp `0x678CCB46`，地址都是 RVA。H = 汇编逐条核过；M = 调用链核过、行为没实机看；L = 推测。
上游：`docs/streamworld-re.md` §4（本文接着它往下解）、`docs/building-collapse-re.md`、`docs/terrain-props-re.md`、`docs/destruct-format.md`、`docs/objref-re.md`。

用户取向（2026-12-14「真实建筑只能在安装时按地点生成好 我们直接改掉就是，非得限制于原版干什么」；2026-11-29「支持完全修改游戏，不用怕」）：原版没有「中途加物件」的接口，就由插件自己按原版的两遍摆放流程去调；安装侧可以随意改地图资源。

## 0. 结论

- **主路：自己按原版两遍流程逐件调（三条路里的路 2，复用原版 ctor）**。工作线程调 `0x1169B0` 建 Preload，游戏线程照 `0x11A3F0` 的做法调 objmgr 工厂建 MapObject，再调 Preload slot 0 挂进世界。不进 MapMgr 的对象表和网络组，id 和同步都由插件自管。
- **备路：对象池（路 3）**。只在「换位置」这一点上可行：开图时预放 N 栋同型楼，用 `0x11B1A00`（物理）+ `0x11B30C0`（umbra）搬到需要的位置。换 mdb / 碰撞要重建 Preload 的 Havok shape 和三个渲染对象，等于把路 2 再做一遍，所以不可行。备路只在主路的「中途查资源」探针失败（§6 第 1 项）时启用，代价是全部楼型都得常驻。
- **路 1（重放整张图）不可行**（H）：`0x117F90` 遇到不同名的图会先 `0x119290` 全清（`0x11806E`），是替换不是追加。第二遍 `0x11A3F0` 每跑一次都会重建全部 MapObject（`docs/terrain-props-re.md` §1）。

| 路 | 结论 | 置信度 | 决定性证据 |
|---|---|---|---|
| 1 重放摆放 | 不可行 | H | `0x117F90` → `0x119290` 全清；`0x11A3F0` 整表重建 |
| 2 自己构造（复用原版 ctor） | **主路** | 构造链 H，中途查资源 M/L | `0x1169B0` 签名已解；`0x11A3F0` 的 cinfo 布局与工厂签名已解；slot 0 调用点 `0x11B65F` |
| 2' 从零自建 Havok body + 渲染 | 不选 | — | Preload_Structure 是部件数组（步长 0x120）+ 三个渲染对象，破坏 / 倒塌逻辑都挂在它上面；自建等于重写破坏系统 |
| 3 对象池 | 备路（只换位置） | M | 移动接口 `0x11B1A00` / `0x11B30C0` 已知（`streamworld-re.md` §1.2 / §1.3） |

## 1. 原版摆放流程（H）

### 1.1 第一遍：建 Preload（工作线程）

- `0x118A10`（脚本原生 `Map`）→ `0x117F90` → `0x11E1E0`：先把 `MapMgr+0x120` 向量（16 字节 `shared_ptr` 槽）扩到 mapb 记录数（`mapb+0x24`）；最多 4 条工作线程（`0x114A40` 任务，0x90 字节；`0x3E750` 设优先级 −15；`0x3E5A0` CreateThread），线程函数是 `0x111020`；全部做完才返回（调用方同步阻塞）。
- `0x111020(out, idx, mapb, mapo, MapResource*, MapMgr*)` → `0x1169B0(0, out, idx, mapb, mapo, MapResource*, MapMgr*)`。
- **`0x1169B0` 签名已解（H）**：rcx 不用；rdx = 输出 `shared_ptr<Preload_*>*`；r8d = 记录号；r9 = mapb；栈 `+0x28` = mapo，`+0x30` = `MapResource*`（MapMgr+0x28），`+0x38` = `MapMgr*`。
- 内部：记录 = `mapb + mapb[+0x20] + idx·0x48`；`def = rec + rec[0]`（def+0 = 类型，def+4 → 属性串，def+0xC → 模型名，宽字符，都是相对偏移）；pos 在 rec+4/+8/+C，rot（int）在 +0x10/+0x14/+0x18；mapo 条目 = `mapo + mapo[+8] + idx·0x1C`，交给 `0x150AF0(args, matrix, mapoEntry, idx)`。
- 轻量模式门 `[0x20B2BCC]`：def 类型 2（树）且值 > 5 时跳过；类型 4..9 且值 ≠ 0 时跳过（第二遍 `0x11AA2F` / `0x11AA87` 同样判）。流式件必须过同一道门，否则轻量模式下会出现「有 Preload 无对象」。
- 按模型名扩展名分发：

| 扩展名 | make_shared 大小 / 控制块 vtable | ctor | 类型 |
|---|---|---|---|
| `.mosb` | 0x340 / `0x176A218` | `0x157580` | Preload_Structure（vtable `0x176C168`） |
| `.mdx`（属性无 `HAS_ANIMATION`） | 0x2C0 / `0x176A290` | `0x1555A0` | Preload_Model（vtable `0x176C0A8`） |
| `.mdx`（有 `HAS_ANIMATION`） | 0x2A0 / `0x176A268` | `0x14EC50` | 动画模型 |
| `.fmep` | 0x1360 / `0x176A240` | `0x1527D0` | Preload_Fmex（地形块，见 `streamworld-re.md`，本文不用） |

- 模型资源由 Preload ctor 按名查 MapResource（`0x18DD30`，带哈希缓存，未命中走加载链 `0x18F8F0` / `0x192560` 等；M）。

### 1.2 Preload 的 vtable（H）

| 类型 | slot 0 挂进世界 | slot 1 摘除 | slot 2 dtor |
|---|---|---|---|
| Structure | `0x159310`：对 +0x310 部件数组（步长 0x120，个数 +0x320）逐个 `0x17DD40` | `0x159370`：逐个 `0x17DF70`；+0xC0 / +0x180 / +0x240 三个渲染对象各 `0x170020`（→ umbra 注销 `0x11B2880`） | `0x159290` |
| Model | `0x156B20`：+0x180 → `0x17DD40` | `0x156B30`：`0x170020(+0xC0)` + `0x17DF70(+0x180)` | `0x156A70` |
| Fmex | `0x153EB0` | `0x153EC0` | `0x153E50` |

**slot 0 的调用点在第二遍 `0x11B65F`（`call [rax]`）**，补上 `streamworld-re.md` §4「slot 0 由谁调用没解」（H）。

### 1.3 第二遍：建 MapObject（游戏线程，`0x121470` → `0x11A3F0`）

对每条记录：

1. 用 rec 的旋转、位置建矩阵；从 `MapMgr+0x120[idx]` 取 Preload。
2. cinfo：`0x125AF0(cinfo, mapoEntry, idx)`（vtable `0x176A640`，+0x50 = mapoEntry，+0x58 = 记录号）；再填 +0x30 = MapMgr、+0x38 = 属性、+0x40 = rec、+0x48 = def、+0x60 = Preload 裸指针。
3. 工厂 `F(objmgr=[0x20B2958], &outSp, &matrix, &cinfo)`：`.mosb` → `0x111C50`（0x200，ctor `0x141A40`，MapObject_Structure vtable `0x176B818`）；`.mdx` → `0x111A70` / 动画 `0x111110`；其他 → `0x111890` / `0x1114D0`。工厂内部已调 `0x1195A20` + `0x1197050` 注册进场景。
4. 登记：`0x112ED0(MapMgr+0xD8, &out, &preload)`（`unordered_map<Preload*, MapObject*>` 的 try_emplace，`0x11B5D8` 把节点 +0x18 写成对象裸指针；**slot 0 挂 body 时要读它**，见 §5.2，H）；`0x119750(MapMgr, …, &sp)` 往 `MapMgr+0x140` 追加 `weak_ptr`（按记录号下标）。
5. `0x11B65F` 调 Preload slot 0。
6. 只对 Structure / Model：`0x75F920(group, &sp, …)` 加进网络组；全部做完后 `0x7832F0([0x20B2AC8], &group, 0)` 注册网络组。

**原版建筑的网络标识 = 这个组里按载入顺序的位置**（结构 H，语义 M）。

### 1.4 MapObject_Base（ctor `0x125C80`，H）

- `+0x190` = Preload；有 Preload 时 MapMgr / 属性 / def / 记录取自 Preload，否则取自 cinfo。
- `+0x198` / `+0x19C` = 耐久（def+0x18）；**`+0x1A8` = cinfo+0x58（记录号）**；`+0x188` = 已毁标志。
- 每条 Preload[0xA] 子条目建一个 0x120 子对象（存 +0x168）；Preload[0xF] ≠ 0 时 `0x15A360` 注册进 `[0x20B2990]+0x288`。
- 析构（基类 slot 1 `0x126640`）：调 Preload slot 1（摘除）→ `+0x190 = 0` → 释放 +0x168 / +0x158 / +0x130。Structure dtor `0x142760` 先释放 +0x1E0 链表。
- 破坏：slot 15 `0x125A30`（防重入 `+0x188`）→ slot 14（Structure `0x143530`）→ `0x1278F0`。另一路 `0x126940`：在 slot 14 之后 `+0x19C = 0`，并调 `0xEC160([0x20B2AB8], +0x1A8, 1)`。

## 2. 两个按记录号的耦合点（流式件必须避开）

1. **联动破坏 `0x1278F0` → `0x11E880`**（H）：读 **mapb 记录** `+0x2C` 的联动表（更正：此前写成「mapo 条目 +0x2C」。`0x1278F0` 读的是 `[obj+0x1C0]+0x2C`，`+0x1C0` 取自 Preload+0x20 = mapb 记录；mapo 条目只有 0x1C 字节。`+0x2C` 相对记录指向 `{+0 相对偏移 → 记录号数组, +4 个数}`；例：NW_KOUSOUBLD601 记录 3638 的 `+0x2C` 为 −262416，同一记录 `+0x20` = 3，含义未核），按记录号直接下标 `MapMgr+0x140[idx]`（`idx·0x10 + base`，**不查边界**），取出对象后调它的 slot 15。流式件的 mapb 记录 **`+0x2C` 必须写 0**（无联动；探针把记录 +0..+0x33 全部重写，`+0x20` 也一并为 0），否则会打到原版对象或越界。
2. **AI 世界「已毁」广播 `0xEC160`**（H）：把 `(+0x1A8, 1)` 排进 `[0x20B2AB8]+0x70` 队列；`0xEB8B0` → `0xF39A0` 用记录号查 hkai 障碍表（`+0x28`，个数 `+8`，查边界，`0xFFFF` 表示无），命中就把导航障碍标成已毁。流式件的 **cinfo+0x58 必须给一个 ≥ 原版记录数的值**，例如 `0x40000000 | slot`，让 `0xF39A0` 落空；不能直接用传给 `0x1169B0` 的局部下标（会和原版的导航障碍撞号）。

cinfo 是插件自己填的，所以 `0x1169B0` 的 idx（对插件 mapb 片段的局部下标）和 cinfo+0x58（对外记录号）可以不同。

## 3. 实现清单（主路）

### 3.1 新文件

`src/streamworld_objects.{h,cpp}`。不新增 hook：全是插件主动调用。只复用 `src/building_structure_runtime.h` / `src/building_sync.h` 的破坏回放，把它们的 `record` 换成下文的稳定 id。

### 3.2 要调的原版函数

| 用途 | 地址 | 签名 / 前提 | 线程 |
|---|---|---|---|
| 建 Preload | `0x1169B0` | `(void*, shared_ptr<Preload>* out, u32 idx, const u8* mapb, const u8* mapo, MapResource*, MapMgr*)`；mapb / mapo 是插件自己的片段，格式同原版（mapb 记录 0x48、mapo 条目 0x1C） | 工作线程（原版就在 `0x111020` 线程上调） |
| cinfo 初始化 | `0x125AF0` | `(cinfo*, mapoEntry*, u32 recordForObject)`；之后补 +0x30/+0x38/+0x40/+0x48/+0x60 | 游戏线程 |
| 工厂 | `0x111C50`（mosb）/ `0x111A70`（mdx）/ `0x111110`（动画 mdx） | `(objmgr=[0x20B2958], shared_ptr* out, const Matrix4* m, cinfo*)`，内部已注册进场景 | 游戏线程 |
| 挂进世界 | Preload vtable slot 0 | `(Preload*)` | 游戏线程 |
| 删除 | `0x118A1B0`（SceneObject::Delete） | 置 `+0x18 & 4`，经 `0x1195E80` 注销；管理器下一次清理时放掉 shared_ptr，引用归零后 dtor `0x126640` 调 Preload slot 1 摘除（`docs/objref-re.md`） | 游戏线程 |
| 强制破坏（回放） | 沿用插件已有路径：GDI flags `|4` → slot 15 → `+0x19C = 0`；**不调 `0xEC160`** | — | 游戏线程 |

不调 `0x119750`（不进 `MapMgr+0x140`）、不调 `0x112ED0`、不进网络组 `0x75F920`。

### 3.3 数据结构

```
struct StreamObj {
  u64 id;                 // 稳定 id，见 3.6
  u32 localIdx;           // 插件 mapb 片段里的下标
  shared_ptr<Preload> pre;  // 工作线程产出
  weak_ptr<MapObject> obj;  // 游戏线程产出
  enum { Idle, Preloading, Ready, Live, Deleting } st;
};
```

- 表按块（`streamworld-re.md` §7 的块）分组；每块一个 mapb / mapo 片段（安装期生成，见 3.7）。
- Preload 的 shared_ptr 由插件持有到对象析构之后再放（MapObject 只存它的裸指针 +0x190）。**释放顺序：Delete → 等 weak_ptr 过期（对象 dtor 已调 slot 1）→ 放 Preload shared_ptr（slot 2 dtor）**。反过来会让 dtor 访问已释放的 Preload。

### 3.4 生命周期

1. 块进入范围：工作线程逐件 `0x1169B0`，每件结果写回槽，`st = Ready`。
2. 游戏线程每帧（物理步之外，`streamworld-re.md` §9.7 的位置）取至多 K 件 Ready：cinfo → 工厂 → slot 0 → 按改动表回放破坏（3.5）→ `st = Live`。
3. 块离开范围：游戏线程逐件 Delete（每帧至多 K 件）→ 下一帧起检查 weak_ptr 过期 → 放 Preload。
4. 退关 / 换图（`0x119290` 之前，接 `streamworld-re.md` §9.8 的退关钩子）：先同步删完自己的全部对象并放掉 Preload，再让原版清 MapResource。MapResource 被清后还持有 Preload 会悬垂。
5. 工作线程上的 Preload 任务在退关时必须先 join，不能被丢弃。

### 3.5 破坏状态的衔接

- 改动表（按稳定 id 记）：`{ destroyed : bool, brokenParts : bitset（Structure 部件，对应 Preload +0x310 数组下标）, collapseDone : bool }`。写入点就是插件现有的破坏回调（`building_structure_runtime` 的 Break / Group 事件）。
- 回收前不用额外抓取：改动表在破坏发生时就已更新。
- 重新生成：`destroyed` 的整栋**不生成**（原版倒塌后也只剩临时 CrashModel 碎块，不留常驻残骸，见 `building-collapse-re.md`）；部分损坏的生成后立即静默回放部件破坏（不出特效、不计碎块预算，复用 `Replay::waiting` 的「对象还没到」语义）。
- 原版地图件（非流式）照旧按 mapb 记录号；两套 id 不混用，流式 id 的高位置标志位。

### 3.6 联机标识

- `id = FNV-1a64(数据版本, 块坐标 cx, cz, 块内序号)`；数据版本 = 流式数据文件头的哈希，并入 `destruct-format.md` 的房间指纹 `g=`。指纹不一致由房主拒绝进房，不做兼容分支。
- 破坏消息沿用 `building_sync` 的 Group / Break / Fx，把 `record` 字段扩成 64 位 id（协议变更，所需版本号一起抬）。
- 原版的网络组同步不覆盖流式件（不在组里）；所有状态都由插件通道（`src/plugin_net.h`）同步。房主权威：客人生成某块时向房主要该块改动表的快照。

### 3.7 安装侧产出

- `Mods\MAP\<图名>.STREAM.OBJ`（新格式，版本号写进头）：每块一段 mapb 片段 + mapo 片段（mapo `+0x2C` 恒为 0），外加块索引表 `{cx, cz, 偏移, 件数}`。
- 流式件用到的 `.mosb` / `.mdx` / 贴图写进**该图自己的 MAD / RAB**（按地点生成真实建筑时一起写）。这样中途查资源走的是 MapResource 原生的查找链（§6 第 1 项要实机证实）。
- 每个流式 Structure 的 DSTR 部件数据进 `.DESTRUCT`（键用稳定 id），让插件的部件级破坏能对上。
- 资源或数据文件缺失：记一行日志，流式件功能不出动，不回退。

### 3.8 每帧预算（M，要实测定）

- 游戏线程：每帧至多 K = 4 件「工厂 + slot 0」，加至多 8 件 Delete；单帧上限 2 ms，超了就留到下一帧。
- 工作线程：1 条，优先级同原版（−15），一次只跑一块。
- 碎块预算：流式件被炸时，碎块走原版的 `0x134210` 判定（`0x20B2BD0` 计数），不另开。

### 3.9 原点搬移（`streamworld-re.md` §3）

- 活着的流式对象随世界一起被 shiftWorld 平移：Havok body 由 Havok 平移，渲染与 umbra 由 §3.2 的游戏侧清单平移（同原版件，不另做）。
- 插件自己的数据（mapb 片段里的 pos、块坐标、改动表）一律存**绝对世界坐标**；生成时用「绝对坐标 − 当前原点偏移」算矩阵。搬移发生时正在工作线程上建的 Preload：结果作废、重建（Preload 构造时已经把位置烘进部件 body 的初值，M）。
- 稳定 id 只用块坐标 + 序号，与原点无关。

## 4. 全自动实机验证（一次运行）

`tests/autopilot/drive.py` 进空测试场，插件调试命令驱动，同一局跑完：

1. `swobj spawn 50 200`：在玩家前方 200 m 处排一个 5×10 网格（间距 30 m）的流式 Structure（安装期为测试场生成的那份流式数据）。日志写每件 id、生成帧号、`工厂 + slot 0` 耗时。
2. 存在判定：对每件在楼顶上方发向下射线 `0x11A7EE0`，命中距离应落在「楼高 ± 0.5 m」；加 objmgr 遍历计数 +50；固定机位截一帧，脚本按楼体区域像素差判定可见。
3. 炸 5 栋：插件发强制破坏（GDI `|4` → slot 15），其中 3 栋整栋倒塌，2 栋只打掉指定部件。等 10 秒，改动表应记下 3 个 `destroyed`、2 个部件位图。
4. 回收：命令卸载这一块 → 等所有 weak_ptr 过期 → 放 Preload。判定：射线不再命中；objmgr 计数回到原值；umbra 注册查询 `0x11B2870` 对这些渲染对象为否。
5. 再生成：同一命令。判定：47 栋存在、3 栋不存在（射线落空），2 栋的被毁部件射线落空、其余部件命中；同机位截图与第 3 步结束时的帧逐区域比对。
6. 在 `[0x20B2BCC]` 置 1 / 置 0 各跑一轮 2–5，确认轻量模式门两遍一致。
7. 全程记帧时间：生成 / 回收那几帧的峰值不超过基线 + 2 ms；回收后进程工作集回到生成前 ± 5%（查泄漏）。
8. 退关：在有 50 件存活时直接退任务，确认不崩（验证 3.4 第 4 步的顺序）。

## 5. 每帧与线程的约束（M）

- `0x1169B0` 原版只在开图阶段的工作线程上跑，当时游戏线程阻塞在 `0x11E1E0`。任务中途在工作线程上跑时，和游戏线程并发访问 MapResource 的资源缓存（`0x18DD30` 的哈希表）。**查表本身带锁（H）**：`0x18DD30` 在 `0x18DDD2` 经 `0x50BC0`（EnterCriticalSection，IAT `0x1755870`）锁住缓存对象（rcx = MapResource+0x60 本身），查完由 `0x50BE0` / `0x50C60`（LeaveCriticalSection，IAT `0x17555D0`）放开。ctor 其余部分（Havok 形状、渲染对象）与游戏线程是否冲突仍待实机（探针 u2）。
- 原版工作线程（`WorkThread_MapPreLoad`，vtable `0x1769EF0`，run = `0x11D820`）在循环前给自己建 Havok 内存路由：`0x979C10(router)` ctor → `[0x20B73C8]`（`0x983CB0` 取）的 slot 3 `(sys, router, 3)` threadInit → `0x97E510(router)` 装进 TLS；退出时 `0x97E3E0()` → slot 4 `(sys, router, 3)` threadQuit → `0x979C40` dtor。路由在栈上占 0x80 字节。插件自己的工作线程照做（`src/streamworld_objects.cpp` RouterUp / RouterDown）。
- 第二遍的一切（工厂、slot 0、Delete）只在游戏线程、物理步之外调用（`docs/havok-mt-re.md`：body 增删只在游戏线程）。

## 5.1 探针 `probe swobj`（`src/streamworld_objects.cpp`，H 为静态核对，实机结论待跑）

已核对、探针照此调用：

- `0x1169B0` 的 mapb / mapo 头只读 `mapb+0x20`（记录偏移）和 `mapo+8`（条目偏移）两个字段（`0x116A57`、`0x116DA0`），所以插件可以给一个只有一条记录的假 mapb / mapo：`mapb+0x20 = 记录偏移 − idx·0x48`、`mapo+8 = 条目偏移 − idx·0x1C`，idx 取 ≥ 原版记录数（`swobj::BuildFragment`）。`.mosb` 分支只用第 7 个参数（MapMgr），第 6 个（MapResource）在其他分支用。
- 相对偏移的基准：def+4 / def+0xC 相对**字段本身**；记录 +0 相对记录；mapo 条目 +4 相对条目；部件指针数组每项相对自身；部件里的名字和 vec3 / vec4 相对**部件起点**。def+4 的 SGO 属性串留在原版 mapb 里，所以插件片段要分配在它 ±2 GB 内（`NearAlloc`）。
- 部件名是宽字符；ctor 在 `0x157D88` 给部件名接 `.hkt`（`0x176A8C0`）后用类型串 `L"hkt"`（`0x176AB48`）调 `0x18DD30(cache, &out, name, type, 0)`，返回 `shared_ptr`（16 字节）；空就跳过碰撞（`0x157E8C`）。
- cinfo 实测布局：`0x125AF0(cinfo, mapoEntry, 记录号)`；第二遍在 `0x11AB07..0x11AB2F` 填 +0x30 MapMgr、+0x38 属性（`0x52720`）、+0x40 记录、+0x48 def、+0x60 Preload。栈上 cinfo 后面紧接别的变量，大小 ≥ 0x68。
- 工厂 `0x111C50(objmgr, out, matrix, cinfo)` 的输出是 **weak_ptr**（场景持有对象；第二遍在 `0x11AB58` 起用 `lock cmpxchg` 把它升成强引用）。cinfo+0x20 被工厂指向自己栈上的局部，只在工厂内有效。
- Preload_Structure 字段：+8 MapMgr、+0x10 属性、+0x18 mapo 条目、+0x20 记录、+0x28 def、+0x3C 记录号（`building_structure_runtime` 按它查 `buildings.Find`；探针给 ≥ 原版记录数，查不到，楼走原版破坏）、+0xC0 / +0x180 / +0x240 渲染对象（umbra 句柄在各自 +0x10，`0x11B2870` 判非零即已注册）、+0x310 部件数组、+0x320 部件数。
- (b) 模型选 `ksm_ym_parkbridge01`（NW_KOUSOUBLD601 的 `ksm_nw_pbridge01.mosb`，记录 3638；类型 1 建筑、耐久 50、单部件，带 `_lod.mdb` 无 lod2）：测试场地图 ig_Heigen601 的 MAD / RAB 里都没有这个名字（离线扫过），能真正考到「开图后按名查一个本图没引用的模型」；单部件，可以沿用 (a) 的部件结构只换名字。SGO 属性串借用 (a) 的那条（地图属性，非模型专属）。
- 探针序列（2026-12-14 第二轮实机后更正：slot 0 之前要先登记 `MapMgr+0xD8`，§5.2）：先等场景就绪——测试场任务（RangePlace）、玩家、地图射线、MapMgr 四件、相机（`edf41c::CameraNow` 有画面且水平朝向长度 ≥ 0.1）全部满足并连续保持 3 s，最多等 60 s，超时 `SWOBJ stop: waited N s for <缺的那项>`；就绪写 `SWOBJ tag=ready waited_ms=`。第一轮实机在开始后 86 ms 因相机还没有画面就停了（2026-12-14），所以这些都是等待而非停止；只有签名核对失败、地图没有单部件 `.mosb`、会话中这类永久条件立即停。随后游戏线程按 Preload ctor 的顺序用 `0x18DD30` 预查它要的全部资源（`swobj::PreloadNeeds`：`.mdb` 主模型、`_lod.mdb` / lod2 用类型 `L"mb"`，`.hkt` 用 `L"hkt"`；命中即载入并持有到本轮 Preload 建完，任何一项落空就不进工作线程，写 `SWOBJ tag=skip reason=not_in_pack missing=<名字>`，该模型判 u1=`not_in_pack`，§5.3）→ 工作线程（或游戏线程，`thread=both` 时第二轮）`0x111020` 建 Preload → 游戏线程 `0x125AF0` + cinfo + `0x111C50` + `MapMgr+0xD8` 登记（`0x112ED0`，再用 `0x11E790` 读回核对）+ Preload slot 0 → 射线（向下射线止于地面点上方 0.5 m，§5.4）/ umbra / 本轮自己的 body 计数（§5.5）→ 对 0 号楼 `edf41c::Blast` → `0x118A1B0` Delete → 等 weak_ptr 过期 → 删掉自己的 `MapMgr+0xD8` 节点（`0x1243D0`）→ 释放 Preload → 同一位置再来一轮。每次原版调用前写一行 `SWOBJ tag=enter what=...` 并立即落盘：游戏死了看日志最后一行。

### 5.2 `MapMgr+0xD8`：slot 0 挂 body 时读它（第二轮实机的访问违例）

第二轮实机（2026-12-14）：工作线程建 Preload 成功，第一个对象 attach（Preload slot 0）在 `EDF+0x17D87A` 访问违例，连续三帧（探针当时每帧重试同一调用，靠模块隔离兜住）。汇编：

- `0x17D87A` 在 `0x17D7D0` 里，这是 `map::havok_Body::internal_UpdateProperty` 的 `lambda_1`（`std::_Func_impl_no_alloc` vtable `0x1790290`，slot 2 = `0x17EEE0`：`add rcx, 8; jmp 0x17D7D0`；RTTI `.?AV?$_Func_impl_no_alloc@V<lambda_1>@?1??internal_UpdateProperty@havok_Body@map@@...`），对每个碰撞条目（Info）调一次。lambda 的第一个捕获是 havok_Body。
- `0x17D859`：`rdx = havok_Body+0xC8`，非空时 `0x17D86E` 取 `[0x20B2990]`（MapMgr），`0x17D875` 调 `0x11E790(MapMgr, key)`：在 `MapMgr+0xD8` 的 unordered_map 里按 8 字节键查（FNV-1a；+0xE0 链表头、+0xF0 桶数组、+0x108 掩码），返回节点 +0x18，**查不到返回 0**；`0x17D87A` 直接 `mov rdx, [rax+0x30]`，不判空 → 读 0x30 访问违例。读到的是 MapObject +0x28 / +0x30 那对指针（ptr、控制块；控制块为空就跳过），升成强引用后经 `[world]+0x168` 写进 Havok body 的属性（命中时由 body 找回对象）。
- `havok_Body+0xC8` 是属主 Preload：ctor `0x17C9F0` 清零，`0x17EAC0(body, owner, …)` 第一条指令写入；Preload_Structure 建部件时在 `0x1585EC` 以 Preload（`r13`，`[r13+0x3C]` 是记录号）调用。部件数组在 Preload+0x310，每个 0x120 字节，开头就是 havok_Body；slot 0 `0x159310` 逐个调 `0x17DD40`，经 `0x17DECD` 进 `internal_UpdateProperty`（`0x17F3C0`）。
- 所以**空的是 `0x11E790` 的返回值**：原版第二遍在 slot 0（`0x11B65F`）之前于 `0x11B5D0` 用 `0x112ED0(MapMgr+0xD8, &out, &preload)` 登记 Preload → 对象，探针原先按 u5 的设想故意不登记。出错指令只解引用 `rax`（查表结果），能走到 `0x17D86E` 说明 havok_Body+0xC8（Preload）已非空；下一轮的 `tag=fault_ptrs` 与 `tag=place ... map=1` 会把这点和其余指针一起实测确认。vtable `0x176C168` 就是 mosb 用的 Preload_Structure（ctor 段 `0x157580`），不是 Fmex 的 `0x176BF88`，它的 slot 0 = `0x159310`，前置状态只缺这一条。
- 原版从不按键删这张表：`0x124D50` 在地图清理时整表清空（`0x119378`），析构 `0x116372`。表不加锁，只在游戏线程读写。按范围删除是 `0x1243D0(map, first, last)`（节点 0x20 字节：+0 next、+8 prev、+0x10 键、+0x18 值，`free(node, 0x20)`）。
- 修法（`src/streamworld_objects.cpp` MapRegister / MapUnregister）：工厂之后、slot 0 之前照原版 try_emplace 并写节点 +0x18，再用 `0x11E790` 读回，必须得到该对象才 attach；释放 Preload 前用 `0x1243D0(map, node, node->next)` 删掉自己的节点（键是 Preload 地址，下一个 Preload 可能复用同一地址）。`0x17D86E` 起的 16 字节也进了签名核对。
- 探针不再重试出错的调用：每个游戏线程上的原版调用前记下 `run.inCall`，tick 正常返回才清；下一 tick 发现它还在，就写一行 `SWOBJ tag=fault_ptrs`（Preload、部件数组、havok_Body+0xC8、条目表头与个数、`0x11E790` 查到的值、对象及其 +0x30，各带是否可读）后停止。

### 5.3 中途按名载入地图模型：原版只从本图资源包取（第三轮实机的崩溃）

第三轮实机（2026-12-14）：模型 a 两轮都跑通，模型 b（`ksm_ym_parkbridge01`）进工作线程后游戏崩溃。插件日志 `CRASH unhandled exception C0000005 at EDF.dll+0x172EDD, reading 0x90`，前一行 `SWOBJ tag=lookup model=b name=ksm_ym_parkbridge01.hkt hit=0`（探针当时查不到也照样建）。dump 栈（工作线程）：`0x111020`（`0x111052`）→ `0x1169B0`（`0x116E28`）→ Preload_Structure ctor（`0x157A11`，给 +0xC0 渲染对象调 `0x16E0B0`）→ `0x16E194` → `0x1729D0`，在 `0x172EDD mov rsi,[rsi+0x90]` 读空指针。

- `rsi` 来自 `[rsp+0x30]`，`0x172C17` 处取 `[[rbx+0x90]]`：网格条目的**模型资源指针**，为空。模型由 `0x158D40`（ctor `0x15797A` 经 `0x156E40` 调）取：`0x18DD30(MapResource+0x60, &out, 部件+0x20 的名字, L"mb" @0x176AB40, 0)`，结果直接交给 `0x1705A0`，**不判空**。LOD（部件 +0x28 / +0x30，`0x158E40..0x158E94`：名字非空且 max(某个渲染设置的浮点, 部件 +0x24 / +0x2C) > 0）同样按 `L"mb"` 取后交 `0x171E10`，也不判空。只有 `.hkt`（`0x157E8C`）和 `<模型>.mab`（`0x15818B`，经 dynamic_cast 判空）查不到能跳过。
- `0x18DD30` 查不到时做什么：加锁、按名字哈希（`0x18F830`）依次查 cache+0x28（在途表：没有就新建一个 0x38 字节的在途记录 vtable `0x17906a8` 挂进去，同名并发请求在它上面等）、+0x70、+0xB0 两张已载表；都没有就按类型分派：`L"mb"` 取 `[cache+0xE8]`（= MapResource 本身，`0x190010` 在 MapResource ctor `0x112732` / `0x1182AC` 里写入）的 `"Model"` 组（`0x18FDD0`），`0x192560` 判组里有没有这个名字，有就从**内存里的包数据**（`0x195D30`）当场同步建模型对象（0x270 / 0x290 字节，ctor `0x185020`）并进已载表；组里没有就返回空。贴图走 `"Texture"` 组同理。**没有从磁盘或别的包按名加载的分支**：地图模型 / 贴图只能来自开图时载入的本图 MAD / RAB。在途记录看来只是同名请求的锁，函数尾部 `0x188D80(cache+0x30)` 像是把它摘掉（M，没逐条核）；它不进 +0x70 / +0xB0 已载表，重复查同一个缺失名字仍会走到分派、仍返回空。
- 所以「请求载入 → 等完成 → 建」在原版里就是这一个同步调用：命中即已载入。探针照做：建 Preload 之前在游戏线程把 ctor 要的每个资源按同样的参数查一遍（`Preflight`），命中的 shared_ptr 持有到本轮 Preload 建完（`DropHeld`），任何一项落空就不进工作线程、不建、写明原因，模型 b 判 u1=`not_in_pack`，u2–u4 只按跑过的模型算。
- 结论（u1，2026-12-14 更正）：原版查找只认本图那一个 MapResource，所以本图包里没有的模型查不到；这是原版查找的范围，不是终点。插件在运行中再开一个附加资源包、让 `0x18DD30` 落空时去问它（§5.6），本图之外的模型就能按名载入；安装时写进本图 MAD / RAB 不再是唯一的路。

### 5.4 向下射线为什么是 0（测量方法错）

第三轮模型 a：`ray_across=4` 而 `ray_down=0`，两轮都是。`BuildingRay` 用查询层 27（0x1B），原版建筑件（Preload_Structure，`0x157EA7`）和地面件（Preload_Fmex，`0x152EA7`）的碰撞层都由 `0x106120` 给出（0x11），射线过滤对两者一视同仁。探针原先向下射到地面点下方 5 m：放楼之前就打中地面，`rayBefore` 为真，`onlyNew` 把每个位置都排除了，楼顶有没有碰撞根本没被量到。改为向下射线止于地面点上方 0.5 m（`kRoofClear`，放楼前后同一段），横向射线不变。

### 5.5 body 计数回不到零：是场景的，不是泄漏

第三轮模型 a 的全场 live body：第 0 轮 begin 8530 → verify +4 → 爆破后 Delete +39 → 过期 +36 → 释放 +36；第 1 轮（不爆破）begin 8566 → verify +28 → Delete +28 → 过期 +24 → 释放 +24。每轮对象过期那一步都恰好少了本轮还在的楼数（第 0 轮 0 号楼已被炸毁，少 3；第 1 轮少 4）：自己的 body 随对象析构（dtor `0x126640` → Preload slot 1 `0x159370` → 每个部件 `0x17DF70` havok_Body::Detach，lambda `0x17EE50` 在 `0x17E720` 判在世界里时用 `0x11B1710` 移出）离开了世界。其余的增长来自爆破碎片和场景本身（同期 scene objects 341 → 356 → 362，第 1 轮没爆破 verify 前也涨了 24）。全场计数被战斗与碎片带着走，不能用来判 u3。

- 改为只数本轮自己的 body：各 Preload 的部件（+0x310，+0x320 个）→ havok_Body +0xA8 的条目链表（`std::list<Info>`，Info 内嵌在节点 +0x10，`0x17DF70` 传的就是节点 +0x10）→ Info +0x80 的 body 句柄（`0x17CD80` 写入；Detach 只移出不清空），用 `0x17E720` 判是否在世界里。verify 时记 `own_attached`，过期后、释放 Preload 前记 `own_left`，u3 要求 `own_left = 0`、第二轮 `own_attached` 不多于第一轮；释放前后同一 tick 的全场计数差记为 `release_removed`（Preload dtor 放掉句柄时释放的 body），只写日志。

### 5.6 运行中挂附加资源包（`src/map_packs.{h,cpp}`，H 为静态核对，实机待跑）

§5.3 说的是「原版查找只认本图那一个 MapResource」，不是做不到：原版开图就是「新建一个 MapResource → `0x190770` 打开 MAC / RAB / MAD」，同一套可以在任务中途对第二份包再走一遍，再让查找在本图落空时去问它。

- **资源名清单怎么来的**（`swobj::PreloadNeeds`，按 Preload_Structure ctor `0x157580` 的调用顺序）：部件 +0x20 主模型（`L"mb"`，`0x158D40` → `0x1705A0`，不判空）、+0x28 / +0x30 两级 LOD（`L"mb"`，`0x158E94` → `0x171E10`，名字非空就查，不判空）、+4 碰撞（`L"hkt"`，`0x157E7C`，判空）；`<模型>.mab`（`0x15818B`）判空、可缺，不算。贴图不按名查：`0x192870` 开 RAB 时同一档案里的 TEXTURE 成员按名绑进模型（`map-redesign-re-rabtex.md` §2），所以「模型所在的包带齐它引用的贴图」就够（`tools/swobj_pack.py` 逐个 mdb 收贴图，缺一个就报错）。`_hk.mdb` / `_hk.hkt`（部件 names[1] / names[2]）ctor 不查，包里照带（破坏碎块用）。
- **包的格式**：与原版地图同一套三件，放 `Mods\MAP\<名字>.MAC / .RAB / .MAD`。MAC 只含 `map.mapo`（`0x190770` 按名找它、找不到直接解空指针，所以必须有），mapo 只填 +0x58 / +0x5C 碰撞组表（`0x18C5E0` 读：每项 0xC 字节 {名字, 子项数, 子项表}，子项 0x14 字节，+0 名字、+8 指向 6×8 字节记录）与字符串池，其余表个数 0；RAB 是模型的 mdb 与它们引用的全部贴图；MAD 只有 `collision.hkt`，bodyCinfos 只留 `<模型>.*` 与 `<模型>_hk.*`。工具从 Root.cpk 原版地图现切（不入库任何游戏内容）。
- **请求入口**（`mappacks::Request(name)`，游戏线程）：核对三个文件都在（缺就记一行、返回 -1、不开），照 `0x117F90 0x1181C1..0x1182B1` 的 make_shared 原样造一个 MapResource（`0x12D85B0` 分配 0x6B8、控制块 vtable `0x176A178`、`0x113E60` 缓存、`0x114340` 碰撞表、`0x1140A0` 哈希器、`0x190010` 把缓存 +0xE8 指回 MapResource），起一条工作线程：先按 `WorkThread_MapPreLoad 0x11D820` 的做法挂 Havok 内存路由，再调 `0x190770(MapResource, L"app:/Map/<名字>.mac", L"app:/Map/<名字>.rab", 1)`（RAB 进 +0x18、MAC 进 +0x10、MAD 的 `collision.hkt` 进碰撞表 +0x238；它随后按地图名找的三份 navmesh 包里没有，`0xDA7C0` / `0x11A57D0` 只返回 false），然后 `0x18F170`（原版开图的 `map::async::CreateStaticResource`）把包里每个模型先查一遍建好。游戏线程不阻塞。
- **完成入口**（`mappacks::Poll(id)`，游戏线程每帧）：工作线程的 done 标志一亮就 join，按 `MacData(+0x10)≠0 且 RAB ok(+0x28)≠0` 判开成没开成，开成就在 SRW 锁里把包的缓存（MapResource+0x60）挂进查找表。探针用 `Phase::kPack` 等它（60 s 超时）。
- **查找回退**：`0x18DD30` 在 EDF.dll 里的全部 40 个调用点（`vanilla.py refs 18DD30` 的完整清单，覆盖所有 Preload 类型，不只建筑）用 `edf::RedirectCall` 改到 `mappacks::Find`：先原样查调用方的缓存，返回空且有开着的包时，逐个对包的缓存再调一次原函数（包自己的查找不回退）。选改调用点而不是钩函数入口：入口要搬序言做蹦床，仓库里没有现成的、40 个点每个都能核对 E8 目标；任何一个点不对就全部还原、记一行、不挂包。查找分派、在途锁、已载表、模型对象（ctor `0x185020` 拿的是包自己的 MapResource+0x18）都是原版代码，包只是又一个 MapResource。
- **硬门**：建 Preload 之前，探针的 `Preflight` 用同一个 `Find` 把清单逐项查一遍，任何一项在本图与所有包里都查不到就不进工作线程、不建，写 `SWOBJ tag=skip reason=not_in_pack`（包没开成时 u1=`pack_not_open`）。插件里 `0x1169B0` 只有这一个调用者，都要先过这道门。
- **释放路径**（`mappacks::Release(id)`，游戏线程，最后一个用户放手时立即关）：先在 SRW 锁里把包从查找表撤下（等所有正在查的线程退出），锁外放掉 MapResource 的 shared_ptr：`0x123F30` → dtor `0x116460`（`0x192D50` 放 RAB 档案的引用，档案节点 +0x80 计数到 0 才拆，拆时析构贴图；碰撞表、已载模型随之释放）→ `0x123D40` 释放 0x6B8 块。前后各记工作集 / 私有内存。约定：关包前用它建的东西都已释放（探针在 b 的两轮都 Delete → 过期 → 释放 Preload、离第 0 轮爆炸已过 20 s 以上之后才关）。模型对象是否另外持有档案引用（从而碎块晚于关包也安全）没核（M）。探针中途停或任务结束时还持有的包不关，记 `SWOBJ tag=pack_left`（与留给地图拆除的 Preload 一致）。
- **探针流程（模型 b）**：`pack=EDF6SWPK_PARKBRIDGE` → `tag=pack state=opening` → `tag=pack state=open open_us= warm_us= wait_ms= ws/priv 前后` → 预查（命中）→ 建 → 挂 → 炸 → Delete → 释放 → 第二轮 → `tag=pack_close close_us= ws/priv 前后`。`tests/autopilot/streamworld_objects_run.py` 跑前用 `tools/swobj_pack.py` 从 `NW_KOUSOUBLD601` 切出包装进 `Mods\MAP`，结束（游戏已退）后删掉；`--no-pack` 复现原来的 not_in_pack。
- **地形 FMB 那条路没接**：`0x1169B0` 的地形记录分支（ctor `0x150AF0`，约 `0x117084`）先查预载表 `0x18F720`、再查 MAC 成员 `0x1198D0`，都落空就在 `0x1170B7` 不判空读 +4。它不走 `0x18DD30`，附加包的回退管不到；要让岛 / 区块的地形也能从附加包来，需对这两个调用点做同样的回退（包的 MapResource 已有自己的 MAC 与预载表）。现在的约束是地形记录只引用本图 MAC 里有的 FMB（安装侧已写进 `externals.sgo`）。

## 6. 仍未解（按严重度）

1. **中途查资源（已有实现，待实机，§5.3、§5.6）**：`0x18DD30` 原版只从本图 MAD / RAB 取，本图包里没有的名字为空（Preload ctor 对模型不判空，直接崩）。现在由 `src/map_packs` 在运行中开附加包（`0x190770` 开进独立 MapResource）并把 40 个查找调用点接上回退，探针前置硬门保证查不到就不建。第四轮实机跑 b 的「开包 → 查到 → 建 → 炸 → 拆 → 关包」与每步耗时 / 内存。地形 FMB 查找（`0x18F720` / `0x1198D0`）还没接回退。
2. **`0x1169B0` 在工作线程上与游戏线程并发（高，L）**：见 §5。探针同时要压测：生成中不停开火、爆炸。
3. **Delete 之后 Preload slot 1 的调用时机（中，M）**：对象析构由管理器的清理时机决定；在这之前 body 仍在世界里。第三轮实机：Delete 后约 16 ms（一帧）对象就过期，过期时自己的 body 已离开世界（§5.5）。生成和回收同一位置交替时，最多重叠这一帧。
4. ~~`MapMgr+0xD8` 映射的读者没找到~~（已解，§5.2）：读者是 havok_Body 挂进世界 / 改属性时的 `0x17D7D0`，不登记必崩。流式件必须登记，并在释放 Preload 前删掉。
5. **原版 NetworkObject 不进网络组时是否安全（中，L）**：MapObject_Structure 的 `0x75F550` 会把它转换成 `net::NetworkObject`；不在组里时，它在破坏时会不会发原版同步消息、会不会因为没注册而空指针，没核。联机双机验收要专门覆盖。
6. Preload[0xF] → `0x15A360` 注册进 `[0x20B2990]+0x288` 的那个管理器：析构时是否自己注销没核（低，M）。

## 7. 工作量

1. PR 1：探针（`0x1169B0` 中途调 + 工厂 + slot 0 + Delete，单件），回答 §6 第 1、2、3 项。
2. PR 2：安装侧 `STREAM.OBJ` 格式 + MAD / RAB 写入 + DESTRUCT 稳定 id 键 + 离线检查。
3. PR 3：运行时 `streamworld_objects`（块调度、预算、改动表、回放）+ §4 全自动验证。
4. PR 4：联机（id 扩 64 位、改动表快照、指纹），双机验收登记 leftover。
