# 流式大世界：任务中途增 / 卸地图物件（建筑、道路件、树、桥）

EDF.dll TimeDateStamp `0x678CCB46`，地址都是 RVA。H = 汇编逐条核过；M = 调用链核过、行为没实机看；L = 推测。
上游：`docs/re/streamworld-re.md` §4（本文接着它往下解）、`docs/re/building-collapse-re.md`、`docs/re/terrain-props-re.md`、`docs/notes/destruct-format.md`、`docs/re/objref-re.md`。

用户取向（2026-12-14「真实建筑只能在安装时按地点生成好 我们直接改掉就是，非得限制于原版干什么」；2026-11-29「支持完全修改游戏，不用怕」）：原版没有「中途加物件」的接口，就由插件自己按原版的两遍摆放流程去调；安装侧可以随意改地图资源。

## 0. 结论

- **主路：自己按原版两遍流程逐件调（三条路里的路 2，复用原版 ctor）**。工作线程调 `0x1169B0` 建 Preload，游戏线程照 `0x11A3F0` 的做法调 objmgr 工厂建 MapObject，再调 Preload slot 0 挂进世界。不进 MapMgr 的对象表和网络组，id 和同步都由插件自管。
- **备路：对象池（路 3）**。只在「换位置」这一点上可行：开图时预放 N 栋同型楼，用 `0x11B1A00`（物理）+ `0x11B30C0`（umbra）搬到需要的位置。换 mdb / 碰撞要重建 Preload 的 Havok shape 和三个渲染对象，等于把路 2 再做一遍，所以不可行。备路只在主路的「中途查资源」探针失败（§6 第 1 项）时启用，代价是全部楼型都得常驻。
- **路 1（重放整张图）不可行**（H）：`0x117F90` 遇到不同名的图会先 `0x119290` 全清（`0x11806E`），是替换不是追加。第二遍 `0x11A3F0` 每跑一次都会重建全部 MapObject（`docs/re/terrain-props-re.md` §1）。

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
- 内部：记录 = `mapb + mapb[+0x20] + idx·0x48`；`def = rec + rec[0]`（def+0 = 类型，def+4 → 属性串，def+0xC → 模型名，宽字符，都是相对偏移）；pos 在 rec+4/+8/+C，rot 在 +0x10/+0x14/+0x18（三个 float 角度，`movss` 读，各乘 π/180；只有 y 时矩阵行为 (cos,0,−sin)、(0,1,0)、(sin,0,cos)，H）；mapo 条目 = `mapo + mapo[+8] + idx·0x1C`，交给 `0x150AF0(args, matrix, mapoEntry, idx)`。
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
| 删除 | `0x118A1B0`（SceneObject::Delete） | 置 `+0x18 & 4`，经 `0x1195E80` 注销；管理器下一次清理时放掉 shared_ptr，引用归零后 dtor `0x126640` 调 Preload slot 1 摘除（`docs/re/objref-re.md`） | 游戏线程 |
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
3. 块离开范围：游戏线程逐件 Delete（每帧至多 K 件）→ 下一帧起检查 weak_ptr 过期 → 退出剔除 → 两次渲染栅栏之后放 Preload。
   - **剔除登记的次序（H，2026-12-22）**：Preload ctor `0x157580` 把渲染对象（+0xC0 / +0x180 / +0x240）的登记排进 `MapMgr+0x1E8`（`0x10A230`，存裸指针）；下一步开头 `0x705A60` → `0x11D9C0`（自旋锁 +0x198，+0x19C 非 0 时不跑）→ `0x10AAD0` 执行、`0x10AB70` 清空，`0x11B27D0` 建 umbra Object。退出是 `0x11B2880(渲染对象)`（可重复调），原版只经 Preload vtable 槽 1 `0x159370`，而那只在 MapObject 析构时走到。所以没挂过对象的 Preload 不会自己退出剔除，直接释放会让剔除线程的 `OcclusionQueryResultData::setResult` 打到析构后的单元。
   - **登记队列只能由一个线程用（H，2026-12-22）**：队列对象 0x48 字节：+0 CRITICAL_SECTION，+0x28 起是缓冲（+0x30 数据、+0x38 容量、+0x40 已用字节）。七个写入者（`0x10A0F0` / `0x10A230` / `0x10A370` / `0x10A4B0` / `0x10A5F0` / `0x10A710` / `0x10A830`）都经 `0x10AA90(ctx, 缓冲, 锁)` 打开它，占好位置就放锁（`0x10A325` / `0x10A932`），**之后**才写对象指针和矩阵；执行方 `0x11D9C0` 又把执行（`0x10AAD0`）和清空（`0x10AB70`）分在两次加锁里。所以构建线程排队时若有步首冲刷：会读到空对象指针，或者把刚排进来的命令清掉（那栋楼一直不画）。原版不会撞上：它只在载图时于工作线程造 Preload，那段时间 +0x19C=1（`0x117F90` 置，`0x118A10` / `0x11A3F0` 清），步首不冲刷。插件的做法（`src/cull_queue.h`）：只接 `0x10AA90` 一处，构建线程的登记进它自己的一条同布局队列，构建完由游戏线程 `0x10AAD0` + `0x10AB70` 执行；任务中途借用 +0x19C 不行，那会让这段时间里别人的登记也停住。
4. 退关 / 换图（`0x119290` 之前，接 `streamworld-re.md` §9.8 的退关钩子）：先同步删完自己的全部对象并放掉 Preload，再让原版清 MapResource。MapResource 被清后还持有 Preload 会悬垂。已实现（`docs/notes/streamworld-props.md` §3）：钩在 `0x70E35E`，早于 `0x7A2EE0` 和 `0x119290`；场景对象在那之前已由场景重置（`0x1B9900` → `0x11956C0` / `0x1193400`）析构，所以只剩 Preload 要放。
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

- 活着的流式对象只有 Havok body 随 shiftWorld 平移，渲染矩阵不跟着动：原点变了的块里，按旧原点立着的件撤下，按新原点重造（`streamworld_props.cpp` `OtherOrigin` / `Settle`），滞留也随之取消（`TakeHooks`）。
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
- 第二遍的一切（工厂、slot 0、Delete）只在游戏线程、物理步之外调用（`docs/re/havok-mt-re.md`：body 增删只在游戏线程）。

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

### 5.6 运行中挂附加资源包（`src/map_packs.{h,cpp}`，H 为静态核对；第四轮实机开 / 建 / 关跑通）

§5.3 说的是「原版查找只认本图那一个 MapResource」，不是做不到：原版开图就是「新建一个 MapResource → `0x190770` 打开 MAC / RAB / MAD」，同一套可以在任务中途对第二份包再走一遍，再让查找在本图落空时去问它。

- **资源名清单怎么来的**（`swobj::PreloadNeeds`，按 Preload_Structure ctor `0x157580` 的调用顺序）：部件 +0x20 主模型（`L"mb"`，`0x158D40` → `0x1705A0`，不判空）、+0x28 / +0x30 两级 LOD（`L"mb"`，`0x158E94` → `0x171E10`，名字非空就查，不判空）、+4 碰撞（`L"hkt"`，`0x157E7C`，判空）；`<模型>.mab`（`0x15818B`）判空、可缺，不算。贴图不按名查：`0x192870` 开 RAB 时同一档案里的 TEXTURE 成员按名绑进模型（`map-redesign-re-rabtex.md` §2），所以「模型所在的包带齐它引用的贴图」就够（`tools/map_pack.py` 逐个 mdb 收贴图，缺一个就报错）。`_hk.mdb` / `_hk.hkt`（部件 names[1] / names[2]）ctor 不查，包里照带（破坏碎块用）。
- **包的格式**：与原版地图同一套三件，放 `Mods\MAP\<名字>.MAC / .RAB / .MAD`。MAC 只含 `map.mapo`（`0x190770` 按名找它、找不到直接解空指针，所以必须有），mapo 只填 +0x58 / +0x5C 碰撞组表（`0x18C5E0` 读：每项 0xC 字节 {名字, 子项数, 子项表}，子项 0x14 字节，+0 名字、+8 指向 6×8 字节记录）与字符串池，其余表个数 0；RAB 是模型的 mdb 与它们引用的全部贴图；MAD 只有 `collision.hkt`，bodyCinfos 只留 `<模型>.*` 与 `<模型>_hk.*`。工具从 Root.cpk 原版地图现切（不入库任何游戏内容）。
- **请求入口**（`mappacks::Request(name)`，游戏线程）：核对三个文件都在（缺就记一行、返回 -1、不开），照 `0x117F90 0x1181C1..0x1182B1` 的 make_shared 原样造一个 MapResource（`0x12D85B0` 分配 0x6B8、控制块 vtable `0x176A178`、`0x113E60` 缓存、`0x114340` 碰撞表、`0x1140A0` 哈希器、`0x190010` 把缓存 +0xE8 指回 MapResource），起一条工作线程：先按 `WorkThread_MapPreLoad 0x11D820` 的做法挂 Havok 内存路由，再调 `0x190770(MapResource, L"app:/Map/<名字>.mac", L"app:/Map/<名字>.rab", 1)`（RAB 进 +0x18、MAC 进 +0x10、MAD 的 `collision.hkt` 进碰撞表 +0x238；它随后按地图名找的三份 navmesh 包里没有，`0xDA7C0` / `0x11A57D0` 只返回 false），然后 `0x18F170`（原版开图的 `map::async::CreateStaticResource`）把包里每个模型先查一遍建好。游戏线程不阻塞。
- **完成入口**（`mappacks::Poll(id)`，游戏线程每帧）：工作线程的 done 标志一亮就 join，按 `MacData(+0x10)≠0 且 RAB ok(+0x28)≠0` 判开成没开成，开成就在 SRW 锁里把包的缓存（MapResource+0x60）挂进查找表。探针用 `Phase::kPack` 等它（60 s 超时）。
- **查找回退**：`0x18DD30` 在 EDF.dll 里的全部 40 个调用点（`vanilla.py refs 18DD30` 的完整清单，覆盖所有 Preload 类型，不只建筑）用 `edf::RedirectCall` 改到 `mappacks::Find`：先原样查调用方的缓存，返回空且有开着的包时，逐个对包的缓存再调一次原函数（包自己的查找不回退）。选改调用点而不是钩函数入口：入口要搬序言做蹦床，仓库里没有现成的、40 个点每个都能核对 E8 目标；任何一个点不对就全部还原、记一行、不挂包。查找分派、在途锁、已载表、模型对象（ctor `0x185020` 拿的是包自己的 MapResource+0x18）都是原版代码，包只是又一个 MapResource。
- **硬门**（`mappacks::Missing`）：建 Preload 之前把清单逐项查一遍——模型 / 碰撞用同一个 `Find`（命中即载入，持有到 Preload 建完），地形成员走 §5.7 的同一条回退——任何一项在本图与所有开着的包里都查不到就不建。探针的 `Preflight` 逐个名字调它，落空写 `SWOBJ tag=skip reason=not_in_pack`（期望的包没被索引选中或没开成时 u1=`pack_not_open`）；流式地形块建 Preload 前同样调它（§5.7）。
- **释放路径**：见 §5.8（引用计数硬规则，取代原来的「探针等 20 s 再关」约定）。
- **探针流程（模型 b）**：`pack=EDF6SWPK_PARKBRIDGE`（期望的包，探针不点名给 map_packs）→ 用 b 的名字（PreloadNeeds 加 `_hk.mdb` / `_hk.hkt`）调 `Ensure` → `tag=pack chosen=<索引选中的包> packs=1 state=opening` → `tag=pack state=open open_us= warm_us= wait_ms= base= ws/priv/heap 前后` → 预查（命中）→ 建 → 挂 → 炸 → Delete → 释放 → 第二轮 → 放租约 → 等关 → `tag=pack_close closed= dtor= drain_ms= referencers= archive_refs= ws/priv/heap 前后` → 空闲基线 30 s → `cycles=N` 次「开 → 一轮 → 关」（§5.8）。`tests/autopilot/streamworld_objects_run.py` 跑前用 `tools/swobj_pack.py`（`tools/map_pack.py` 的探针预设）从 `NW_KOUSOUBLD601` 切出包与索引装进 `Mods\MAP`，结束（游戏已退）后删掉；`--no-pack` 复现原来的 not_in_pack，`--cycles N`（默认 20）。
- **第四轮实机（2026-12-14）**：`MAPPACK open name=EDF6SWPK_PARKBRIDGE ok=1 open_us=344110 warm_us=536 priv_mb=7352.4->7361.1`；b 两轮都 built 4/4（工作线程 us_max=106、游戏线程 76），verify `ray_down=4 ray_across=0 umbra=4`；`MAPPACK close us=747 priv_mb=7614.7->7614.7`。u1–u5 全 PASS。关包前后私有内存不降，原因见 §5.8；`ray_across=0` 见 §5.9。

### 5.7 资源名 → 包的索引与地形查找（`Ensure` / `Missing`，H 为静态核对，实机待跑）

调用方只给资源名，不点名包。

- **索引格式**（`pylib/map_pack_index.py` 写、`src/map_packs.cpp` `ReadIndex` 读）：`Mods\MAP\<包>.IDX`，与 `.MAC / .RAB / .MAD` 同名同目录。UTF-8、LF 换行；第一行固定 `EDF6 map pack index 1`；其后每行 `<类>\t<名字>`，去重，按类再按名字排序；名字原样（查找按 UTF-16 原文比较 / 取 CRC，大小写算数）。类：
  - `mb`：RAB 的 MODEL 成员（`<x>.mdb`），`0x18DD30` 类型 `L"mb"`；
  - `hkt`：MAD `collision.hkt` 的碰撞键（`map_resources.collision_key`：body 名到第一个 `.` 再加 `.hkt`，`0x18C5E0` 的建表规则），`0x18DD30` 类型 `L"hkt"`；
  - `tex`：RAB 的 TEXTURE 成员（开 RAB 时在同一档案里按名绑定，Preload 不按名查，列出备查）；
  - `mac`：MAC 里除 `map.mapo` / `map.mapb` 外的成员（地形块的 `<stem>.fmb`），`0x1198D0` 在包的 MAC 上查。
  插件在 `IP::kMission` 装钩时读一次全部 `Mods\MAP\*.IDX`；**先认魔数**：不以 `EDF6 map pack index 1` 开头的是同目录别的格式（贴图池的 `_SHARED.IDX`，魔数 `EDF6 MAP TEXTURE POOL`，`src/texture_pool.cpp` 读），只计入 `MAPPACK indexes=N other_idx=M`，不当包、不记跳过（第六轮那行 `index _SHARED skipped: _SHARED.MAC is not there` 就是把池索引误当成了包索引，已改）；是包索引而对应的三件缺一个就跳过该索引并记一行；同一名字出现在两个索引里归先读到的那个（记一行）；格式不对整份跳过。
- **安装侧**：`tools/map_pack.py` 是通用切包器：`cut(game, donor, models, name, members)` 从原版图切出若干模型（RAB 的 mdb 与贴图、MAD 的 body、mapo +0x58 组）和指定 MAC 成员，并写索引；`cut_needs(game, donor, needs, name)` 吃 `pylib/map_resources.py` 的 `Need`（`unresolved_resources` 的结果：记录要、图里没有的东西），part 的 `.mdb` / `_hk.mdb` → 模型，`.fmb` / `.trb` → MAC 成员，part 的 `.hkt` 键在切出的 MAD 里核对。这是与地形块那边自动推导清单的接口。
- **运行时**：`mappacks::Ensure(names)`（游戏线程）按索引把名字映射到包，逐包 `Request`（引用计数），返回租约；不在任何索引里的名字视为本图自己的，留给 `Missing` 核。`PollLease` 全开为 ready；`ReleaseLease` 逐包放手（§5.8 决定何时真关）。
- **地形查找接进同一套**：`0x1169B0` 在 `0x117084` 调 `0x18F720(MapResource, &wstring)`（externals 预载表，命中的 +8 是数据）；落空时 `0x1170B2` 调 `0x1198D0([MapResource+0x10] MAC, 名字)`，`0x1170B7` 不判空读 +4（数据相对 MAC 基址的偏移）。现把 `0x117084` 这一处调用改到 `TerrainLookup`（与 40 个 `0x18DD30` 调用点一起装、一起全或无）：先原样查；落空且本图 MAC 有这个成员就返回空让原版路径接着查；都没有时在 SRW 锁里逐个开着的包的 MAC 上调 `0x1198D0`，命中就返回一个线程局部的假条目，其 +8 = 包 MAC 基址 + 偏移，`0x11708E` 当场读走。全落空时先写 `MAPPACK terrain miss name=` 并落盘再返回空（随后 `0x1170B7` 照旧崩），所以地形块建 Preload 前必须先过 `Missing`（类 `Kind::kMember`）。地形 Preload 拿到的 FMB 是包 MAC 里的**裸指针**，不加任何引用，所以地形块要把租约一直持有到它的 Preload 释放。

### 5.8 关包：引用计数硬规则与关包后的内存

- **原版谁持有包的资源（H）**：dtor `0x116460` 依次释放碰撞表（`0x18F3B0` / `0x114F70` 作用于 +0x238）、导航表、缓存表，`DeleteCriticalSection(+0x60)`，再 `0x101100(+0x40)`、`0x101100(+0x18)`（与 `0x192D50` 相同：在档案节点 +0x80 减一，到 0 才从全局档案表摘下并析构成员树、释放 0x88 字节节点），最后放 MAC 文件缓存句柄。缓存建模型时（`0x18DD30` 分派 → 模型 ctor `0x185020` → `0x11031E0`）把档案 holder 拷进模型对象并给节点 +0x80 加一，所以**每个活着的模型对象各持一份档案引用**；缓存表里的条目是 `shared_ptr`（节点 +0x40 / +0x48），查找返回给调用方的也是加了引用的 `shared_ptr`。Preload、对象、碎块拿着模型就拿着档案，因此档案和贴图在最后一个模型对象死之前不会拆——关包时私有内存不降可以只是因为东西还被持有，也可以是堆释放了没还给系统，所以 close 行现在一起记 `archive_refs`（放手前的档案引用数，1 = 只有 MapResource 自己）、`dtor`（use 计数在这里到 0、dtor 确实跑了）和进程堆的 `heap`（`HeapSummary(GetProcessHeap()).cbAllocated`：游戏的 `0x12D85B0` 走 CRT malloc，即进程堆；已分配量与私有提交分开看）。TEXPOOL 不接管包：它的钩子 `OpenMapRab`（`0x1907AC`）按路径查池索引，包的 RAB 名不在索引里，照原样打开，包的贴图在包自己的档案里。
- **地形 FMB 是例外**：§5.7 的裸指针不加引用；这类只能靠租约覆盖 Preload 的寿命。
- **硬规则**（`map_packs.cpp` `TryClose`，`mappacks::Tick` 每帧、`Poll` 也会推进）：最后一个用户 / 租约放手后包进入 `kClosing`，**仍然能被查到**（碎块在破坏时还会按名查 `_hk.mdb`）。每 250 ms 数一次「包外持有者」：在缓存 CRITICAL_SECTION（缓存 +0，`TryEnter`，忙就下次）下遍历两张已载表（链表头 +0x70 / +0xB0），按不同控制块统计 `use 计数 − 表里指向它的条目数` 之和；开包完成时记一次作基数（`base`）。数到 ≤ 基数时先在 SRW 锁里撤出查找表（此后没有查找能进入这个包），再数一次，仍 ≤ 基数才放 MapResource，否则挂回去继续等；每 10 s 记一行 `MAPPACK closing ... referencers=`。不设超时：有东西拿着就不关。关之前又有人 `Request` 同名包就直接收回（不重开）。**条目数不设上限**（2026-12-23 改，`map_packs_logic.h` `OutsideRefs`，先排序再逐段数）：以前最多记 2048 个控制块，超了返回 -1、被当成「忙」，而真实地点一块的楼有 7000–15000 个，四个近景包一次也没关成（实机 `referencers=-1`、`still_open=4`），换地点会越积越多直到 32 个槽用完。每 tick 只数、只关一个包（`NextToClose`）。**地点自己的包（`PlacePacks` 的清单，45 个地点最多 14 个）在局内不关**：放掉一万多个资源是主线程的活，回头再开又要等几秒；它们在任务结束时由 `SceneOver` 一次关完，槽不够时也会让出来。探针中途停或任务结束时把租约放掉（`tag=pack_left`），由这条规则决定何时真关，不再留开着的包。
- **反复开关**（探针 `cycles=N`，分析器 u6）：主流程关包后**先等内存平稳**：每秒采一次 private / 进程堆，最近 11 个采样（10 s）两者的极差都 < 4 MB 才算平稳，记 `tag=settle stable=1 waited_ms= samples= span_priv= span_heap=`；180 s 内不平稳记 `stable=0`、不跑循环，u6 判 `unstable`（INVALID，不是 PASS）。然后 N 次「`Ensure` 开同一个包 → b 一轮（建、挂、炸、Delete、过期、释放）→ 放租约 → 等关」，每次关完记 `tag=cycle i= t_ms= closed= dtor= close_us= drain_ms= referencers= archive_refs= ws/priv/heap 前后`。分析器直接用原始值：对后半段（第 ⌈N/2⌉..N 次）关后的 private 与 heap 各做最小二乘斜率，两者绝对值都 ≤ 1 MB/次为 `no_growth`（整包漏掉约 9 MB），并报前后相邻两次最大的 private 跳变及所在次数；任何一次没关上或 dtor 没跑为 `not_closed`，没有等待记录或次数不够为 `incomplete`。
  - 第六轮之前的判法（固定 30 s 基线、把基线增长率当背景扣掉）是空的：那 30 s 正好落在测试场自己的载入上（private +1750 MB、heap −412 MB），扣掉这个速率后任何结果都能过（报出 −394.72 MB/次）。
  - **第六轮数据按新判法**：第 10..20 次 private 9398.9–9401.4、heap 1699.0–1699.2，斜率约 0，`no_growth`。第 3→10 次那 +63 MB 发生在**第 6 次之内**：开包后 9347.4，关包前已是 9399.6，期间 heap 平（1700.4），之后 14 次持平——是一次性的非 CRT 堆提交（驱动 / Havok 自有分配器 / 测试场的后续分配之一，本探针分不开），不随次数增长；包自己每次开 +4–10 MB private、+7 MB heap，关后回到原值。
  - **`archive_refs=4` 是谁（H）**：包 RAB 里 3 个模型（`ksm_ym_parkbridge01.mdb` / `_hk.mdb` / `_lod.mdb`），开包后的 `0x18F170` 预热把每个都建成缓存里的模型对象，各持 +1，加 MapResource 自己 +0x18 的 holder = 4；开包刚完成时就是 4，`referencers=0`，即都是包内部的。dtor 先放缓存表（3 个模型对象析构，降到 1），再 `0x101100(+0x18)` 降到 0、节点从全局档案表摘下并释放——这之后节点已不存在，没法再读计数；佐证是 20 次里 heap 始终 1699.0–1699.9、private 后半段平：若每次漏一份档案（含 17 MB RAB 的成员树与贴图），20 次会多出 80 份引用、数百 MB。
  - **`close_us`**：20 次里 16 次 295–660 µs，偶发 2792（第 12 次）、1130（14）、1209（17）、3082（20），中间又回到 400–600，不随次数单调增长；关包时查找表撤出用的是固定数组、索引表不动、租约槽复用，没有随次数累积的结构。尖峰与释放 3 个模型对象 / 贴图（D3D 资源释放）和主线程调度抢占同时发生，是偶发。
  - **开包 ~300 ms 在哪（M）**：`open_us` 量的是整个 `0x190770`（读 MAC / RAB / MAD、解出成员树、为 34 张贴图建 D3D 纹理、MAD 碰撞），`warm_us`（`0x18F170` 建 3 个模型）只有 0.4–0.7 ms，所以基本全在 `0x190770`；本包 RAB 17.4 MB / 34 张贴图，约 17 ms/MB，大头应是贴图（读 + 解压 + 建纹理），未再细分计时。在工作线程上做，不卡帧。按字节线性外推：几百个建筑模型、几百 MB 贴图的真实城区若做成一个包，开一次约 5 s 量级、常驻约等于贴图字节数。
  - **日志**（2026-12-23）：这个场景请求过包，`MAPPACK scene over: closed= still_open=` 就一定记（以前没有可关的包时不记，分不清「都关了」和「没走到」）；游戏在场景里退出时记 `MAPPACK game over: asked_in_scene= open=`。分析器（`packs_unsaid`）对整次启动逐场景核：请求过却没有这两行之一就不通过。地点自己的包另记 `MAPPACK place packs open|closed n= ws_mb=前->后 ws_diff= priv_mb=…`：`open` 从第一个请求到最后一个开完，地图同时在载入，是上限；`closed` 只夹着关包那一段，是这批包自己的常驻。
  - **包的粒度建议**：按街区 / 视距格子切（每包 20–50 MB，开 0.3–1 s，进视距前预取），不按单模型切（每包都要带全自己的贴图：RAB 的材质绑定只在本档案里找贴图，多个包用同一贴图会重复读、重复常驻）。跨街区共用的贴图应进共享贴图包：现成机制是贴图池（成员改名 `_POOL_<KK>_<H16>`，材质绑定落空时按 `_POOL_` 前缀到池组 `_SHARED_<KK>.RAB` 找），但池组现在只随地图 RAB 打开（`0x1907AC` 按池索引），附加包要用它得让 `Ensure` 同时持有包所需的池组——未做，列入 §6。

### 5.9 桥的 `ray_across=0`：横向射线从桥洞下穿过（渲染网格逐三角形求交 H；碰撞体未单独求交，M）

横向射线在楼位处离地 2 m（`kRayAcrossHeight`），沿 x 从 −40 m 射到 +40 m（`kRayAcross`）。`ksm_ym_parkbridge01.mdb` 的包围盒 x −20..20、y −1..10.5、z −4.5..4.5（桥沿 x 跨），按三角形逐一求交：y = 0.5 / 1 / 2 / 3 / 8 / 9.5 m 沿 x、沿 z 两个方向的射线都一个三角形不交（所以与摆放朝向无关），y = 6 m 只在 z 方向交到两侧护栏；`_hk.mdb` 的 y 下界 1.3 m。即桥面以下、桥墩之间是空的，2 m 高的横向射线正好从桥洞下穿过，`ray_across=0` 是测量位置的结果，不是碰撞没挂上（向下 4 个全中、umbra 4 已证明碰撞与渲染都在）。模型 a（实心岩石）`ray_across=4` 与此一致。

### 5.10 边画边建：地图模型渲染器的三张共用表（2026-12-24，根因 H 为转储坐实，修法待实机）

- **现象**：第 20 轮 sakae 开局 `EDF.dll+0x175EFA` 读 0xFFFFFFFFFFFFFFFF，在渲染线程。
- **结构**：渲染器（`MapRenderer+0x68`，`0x16DD90` 建）里有三张所有地图模型共用、按下标引用的可增长数组：组（+0xB0，每个模型部件一个，0x30 字节）、染色缩放（+0x68）、旋转（+0x88，后两张 0x10 字节）。组节点：+0x08 代数、+0x0C 实例数、+0x10 实例链、+0x18 下一组、+0x20 模型部件。
- **根因**：建渲染件时持渲染器 +0x108 的锁往表尾追加，满了就按 2n+2 搬到新块并**立刻释放旧块**。渲染线程不拿这把锁：每个视图先把可见组串成链（`0x171C70`），再沿链画（`0x170CE0`），链表指针直指数组内部。转储里容量 16382（= 2×8190+2），count 8438，刚扩过一次；链表头落在新数组之外，next 已是别人的数据。原版的地图模型都在开画之前建完，碰不上；流式件边玩边建，每次越过 1022 / 2046 / 4094 / 8190 / 16382 都有约一帧的窗口。所以这是**偶发竞态，旧缺陷**，与「开局把玩家放到地面」无关，只是同在开局。
- **修法**（`src/render_arrays.cpp`）：三张表的 6 个追加调用点，加上 `0x1729D0` 里内联的染色表扩容 `0x172E8B`（各函数的全部调用点，`tests/render_arrays_sig_audit.py` 对真 DLL 核对）先经我们：持同一把锁，满了就先建好整块新表再换指针，原版因此永远不会自己扩容；旧块留到帧尾栅栏再过 `kRetireFences` 次才用原版的析构释放。一局里最后一次扩容的旧块由场景结束时（`ReleaseGroupHook`，流式件都放完之后）等栅栏放掉，不带进下一局，记 `RENDERARRAY scene over: N outgrown blocks freed, 0 kept`。组搬过去时清掉只属于某个视图的字段（代数、实例数、链），正在串链的那一帧把后续实例挂到新节点，旧节点仍在链上，每个实例仍只画一次。离线用例 `render_arrays_check` 两种做法都演一遍：原版做法链表落进已释放的块。日志 `RENDERARRAY groups 8190 -> 16382`。
- **没改的同类表**：`MapRenderer+0x78`（`0x16B9F0`、`0x16BF40`）和 `+0x88`（`0x1688A0`）那两个渲染器也有会搬家的数组，前者按不同的缩放值 / 材质号去重，后者由地图件和 FMB 载入时建，都不随流式件的件数增长；它们的读者没有逐一核过（M）。

## 6. 仍未解（按严重度）

1. **中途查资源（第四轮实机跑通，§5.3、§5.6–§5.8）**：`0x18DD30` 原版只从本图 MAD / RAB 取。现在由 `src/map_packs` 在运行中开附加包并把 40 个查找调用点与地形查找 `0x117084` 接上回退；调用方按资源名 `Ensure`、按 `Missing` 过硬门；关包按包外引用计数。第六轮实机 20 次反复开关后半段 private / heap 持平（§5.8，旧判法已换成「先等平稳、原始值后半段斜率」，待按新判法复跑一次）。待做：地形块经包的 FMB 建 Preload；附加包按 `_POOL_` 名用贴图池组（`Ensure` 同时持有包需要的池组，免得按街区切包时共用贴图重复常驻）。
2. **`0x1169B0` 在工作线程上与游戏线程并发（高，L）**：见 §5。探针同时要压测：生成中不停开火、爆炸。
3. **Delete 之后 Preload slot 1 的调用时机（中，M）**：对象析构由管理器的清理时机决定；在这之前 body 仍在世界里。第三轮实机：Delete 后约 16 ms（一帧）对象就过期，过期时自己的 body 已离开世界（§5.5）。生成和回收同一位置交替时，最多重叠这一帧。
4. ~~`MapMgr+0xD8` 映射的读者没找到~~（已解，§5.2）：读者是 havok_Body 挂进世界 / 改属性时的 `0x17D7D0`，不登记必崩。流式件必须登记，并在释放 Preload 前删掉。
5. ~~原版 NetworkObject 不进网络组时是否安全~~（已静态解，H；修了一个联机缺口，双机未实机）：
   - **不会崩**：网络子对象在 obj+0x120（vtable `0x176B8B8`）。描述符 weak 在它的 +0x10、裸指针在 +0x18，只有注册（`0x7832F0`）才写。没有描述符时，槽 14 `0x773B50` 只进本地队列，槽 4 `0x774920` 返回「不是远端」，槽 16 `0x773DA0` 不发，`0x774260`（收消息）和 `0x7746C0`（发击杀消息）都先判 +0x18 为空再走。
   - **但也不同步**：原版只用击杀消息把「谁打掉的」告诉别人（槽 11 `0x127260` → `0x7746C0`，要 +0x18 非空），流式件不在组里就不发；而 `0x1267A0` 在会话中丢掉攻击者属于别的机器、又没有标志 0x40 的伤害（`0x1267E6..0x126803`）。所以一棵树、一栋无结构的楼只在开枪那台倒。以前写的「客人的伤害由原版转给房主」是错的。
   - **修法**：看见它倒的那台机器报 destroyed（客人走已有的 `report`，房主编号后广播），其它机器上还站着的同一件用原版强制破坏（槽 15）跟着倒一次（`FollowStep`）。逐部件的 `0x142E70` 循环没有这个门，各机自己都会跑。带结构的楼由房主判定、BULD 回放，不走这条。
6. Preload[0xF] → `0x15A360` 注册进 `[0x20B2990]+0x288` 的那个管理器：析构时是否自己注销没核（低，M）。

## 7. 工作量

1. PR 1：探针（`0x1169B0` 中途调 + 工厂 + slot 0 + Delete，单件），回答 §6 第 1、2、3 项。
2. PR 2：安装侧 `STREAM.OBJ` 格式 + MAD / RAB 写入 + DESTRUCT 稳定 id 键 + 离线检查。
3. PR 3：运行时 `streamworld_objects`（块调度、预算、改动表、回放）+ §4 全自动验证。
4. PR 4：联机（id 扩 64 位、改动表快照、指纹），双机验收登记 leftover。
