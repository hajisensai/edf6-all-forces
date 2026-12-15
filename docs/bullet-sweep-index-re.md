# 子弹扫掠宽相（SweepIndex）逆向与设计

> 2026-12-15：部件级网格与 broadphase 跳过实测更慢，已撤掉，现行实现只剩写入者闭集 + 写计数（见第 5 节）。第 2.2–2.4 节保留作设计与逆向记录。

EDF.dll Steam 版（TimeDateStamp `0x678CCB46`）。前置：[bullet-expand-cull-re.md](bullet-expand-cull-re.md)（ExpandCull）、[bullet-pass-re.md](bullet-pass-re.md)。实现：`src/bullet_expand_cull.cpp`、`src/bullet_expand_cull_logic.h`；离线测试 `tests/bullet_expand_cull_test.cpp`。

## 1. 根因：不是扫掠盒、也不是过滤顺序，而是「组」这一层本身

计划 r9 留下的问题是「为什么每发子弹和那么多组重叠」。逆向结论如下。

| 怀疑 | 结论 | 证据 |
|---|---|---|
| 扫掠盒按整段射程算 | **否**，按本步位移算 | 移动类型 1 的投射调用点 0x234334：from = core+0xB80（上一步位置），to = 栈上本步新位置，extent = core+0xBE0（半径）组成的立方体。0x11A70B0 用 0xDA0690 造盒形 shape，origin = from，方向归一化，长度 = \|to − from\|，精度 0x3A83126F（0.001），过滤信息取 collector+0x10，然后调 hknpWorld::castShape（world 读接口 slot 0x1B8 = 0xE4D260）。 |
| 酸弹本该在展开前按阵营剔除 | **否**，原版语义就是要扫敌我所有部件 | 子弹的碰撞层是常量：core+0x810 = calcFilterInfo(层 10)，写入点只有 0x231F36；core+0x894 = 层 11，写入点只有 0x2302D6，与阵营无关。0x232AA0 只对爆炸类弹（core+0xA27 / 0xA28）做阵营判断，且在展开之前。0x230CA0 记录命中时不看阵营，伤害经 0x541FF0 入队，友伤在结算时才处理。非贯通弹在 0x2321B0 里按命中顺序把 b80 设成「命中点 + r·法线」，命中友方部件在原版里就是真实命中（子弹会停下）。在展开前按阵营剔除会改变命中结果，不能做。 |
| 组划分太粗 | **是根因**（结构性） | 组是 xgs::havok InstanceGroup（body 属性 key 1）。broadphase 里撞到的是组的代表 body（group+0x68），它的盒子是全部活动部件盒子的并集，由 0x109B80 每帧更新（唯一调用点 0x6EDC53）。addBody 0x109DA0 在 0x109F6F 处把整组活动部件逐个追加进列表。蚁群密集堆叠时，代表盒几乎总与扫掠盒相交：4000 敌基线里每次投射约 183 组，组盒剔除只占 0.05%，但每组平均只有约 1.5 / 22 个部件真被扫到。 |

因此「每发子弹的候选数随敌人数增长」来自：broadphase 只认识代表 body（并集盒），之后的逐组处理（世界过滤器、插件 AddBodyHook、0x232AA0、0x109DA0 的属性查找、ExpandCull 的拍平副本逐节点核对 Same、逐部件剔除）对每个重叠组都要付一遍，且每组的数据散在内存各处。基线栈（origin/main 9546f751，bench:4000）：Expand 82.78 ms/帧（其中 FlatOf 48.35，主要是 Same 的逐节点核对；Cut 28.61），AddBodyHook 37.21 ms/帧。

## 2. 方案：插件维护的部件级网格，在组交给 addBody 之前判定

两部分，叠在 ExpandCull 上（`SweepIndex=1` 默认开，需 `ExpandCull=1`）：

1. **组链表写入者闭集 + 写计数**：把「一代之内组链表不变」从推测变成可证明的前提，去掉每次使用的 Same 逐节点核对。
2. **每线程每代的均匀网格**：组的拍平副本第一次建立时，把它的活动部件盒子插进网格；每次投射开始时按扫掠盒查一次网格，得到本次真正碰到的部件；broadphase 每交来一个 body，在 myBroadphaseAABBHitCollector 的回调里判定：如果该组一个部件都没碰到，就不交给 addBody（原版回调本来就返回 false）；碰到的组由 Expand 直接取查询结果，按链表顺序追加。

### 2.1 组链表写入者（闭集）

InstanceGroup 的链表头在 group+0xA0（std::list，+0xA8 size），节点 0xB0 字节：+0 next、+8 prev、+0x10 xgs Body*、+0x18 shared_ptr 控制块、+0xA0 on 字节。xgs Body+0xF0 = hknp body id（只在 Body 构造 0x11B0580 里写，调用点 0x11ACA98 / 0x11AEF68；节点持有 shared_ptr，Body 不会被换掉）。

| RVA | 作用 | 调用点（唯一） |
|---|---|---|
| 0x109220 | InstanceGroup 构造（新表头） | 0x6E3C0A |
| 0x1093E0 | 析构 | 0x6E3EBA |
| 0x109750 | Init / 重置 | 0x6E8C21（在 0x6E8BE0 内，0x6E8BE0 由 0x6EB933 调） |
| 0x109900 | Clear | 0x6E3E40（在 0x6E3CF0 内）、0x6EC7A6（在 0x6EC650 内） |
| 0x109470 | AddInstance：建节点，0x1095B7 写 on 字节 | 0x6E8DCD |
| 0x109960 | erase | 无引用（死代码） |
| 0x108D10 | 释放节点区间 | 只被 0x1093E0 / 0x109750 / 0x109900 调 |

0x100000–0x118000 里写节点 +0xA0 字节的只有 0x1095B7，写 +0xA8 的只在上表函数里；vslot 表和指针补扫里没有这些函数的间接引用。所有调用点的 rcx 都是组本身。

插件把 6 个调用点改成调包装函数：调用前后各给「组地址哈希槽」的写计数 +1（`groupStamps`，4096 槽，碰撞只会多建副本）。副本记下建立时的计数；计数不变就直接用（`trusted`），变了就重建（`rewritten`）。

**剩余风险与自愈**：闭集是在 0x100000–0x118000 和 vslot 范围内查的，全二进制对「+0xA0 字节写」的扫描命中太多无法逐个排除。所以信任期间每个副本每用 64 次仍做一次完整 Same 核对（Debug=1 时每次都核对）；一旦发现「没经写入者却变了」，记 `SWEEPINDEX CHANGED`，本次进程内永久退回每次 Same（等同只开 ExpandCull），结果从此与原版一致。基线 19 帧 423 万次组遍历里 `list changed` 为 0，与闭集结论一致。

### 2.2 网格

- 每线程一个 `SweepGrid`：4 m 立方格（2 的幂，`floor(x/4)` 精确、单调），格坐标钳到 ±2^20；格表 2^17 槽开放寻址（按代打标签，换代不清内存），用到一半就满；条目 40 字节，带盒子副本、副本槽号、副本版本号、部件序号。
- 部件插入它浮点盒覆盖的每个格；跨格超过 27 个或无界（无 shape / calcAabb 失败）的放进 big 列表，每次查询都扫。
- 查询：枚举扫掠浮点盒覆盖的格（超过 4096 个拒绝，回退逐组剔除）；超过 8 个格时先用同一个 Sweep::Touches 判格子本身（格盒放大 1 cm 吸收舍入）跳过扫不到的格。正确性：被 Touches 的部件必有一点在扫掠可达范围内，该点所在格同样被 Touches；钳位时不剪枝。
- 每个条目先核版本号（副本重建过就跳过），再用 Sweep::Touches 精确判定，命中的部件挂到副本的 `hitCast / hitHead` 链上（链存线程的 hits 数组）。
- 换代（每个批次步一次、每次有条目的伤害结算一次，与 ExpandCull 的盒子缓存同一个代）清空网格。

### 2.3 判定与等价性

原版每个重叠 body 的路径：0x11AA760（slot 6）→ 世界过滤器（+0x28 的 slot 0x30）→ xgs 收集器 slot 0（插件的 AddBodyHook → 0x232AA0 → 0x109DA0）→ 0x109F6F 的组遍历（ExpandCull 的 Expand）。

- 0x11AA760：先问过滤器，通过才调 addBody，**无论如何返回 false**；它是 addBody 的唯一入口（vtable 0x1AE2B08 的 slot 3/4/5/7 只是返回常量）。
- 世界过滤器：xgs 世界装的是 hknpGroupCollisionFilterBase<Config<5,5,5,16>>（vtable 0x1761BA8，在 0xBBBAE 装上），slot 6 = 0xD93700 纯函数。
- AddBodyHook（src/jet_hooks.cpp）的四个判断只会提前 return，不追加以外的副作用。
- 0x232AA0：0x11AD2E0 取 xgs body、0x108200 取对象、dynamic_cast、属性查找（key 2 / 5 / 9）、0x22E800 阵营表查询、core+0x7C8 贯通命中集合查找，都是只读；core+0x9B0 的 shared_ptr 引用计数先加后减（成对）。最后调 0x109DA0 或直接返回。
- 0x109DA0 在遍历前：collector+0x29 为 0 时走 0x109FC4 直接追加被撞 id 本身（不走组）；其余提前返回都不追加。

所以对一个组 body，「跳过整条回调链」与原版等价的充要条件是：如果走到遍历，遍历也追加不出任何东西。插件在回调里要求同时满足：

1. 当前线程正在一个被剪的子弹投射里（不是影子抽样、不是爆炸弹、ExpandCull=1、已 armed），且回调的收集器 +0x50 就是这次投射的收集器；
2. 收集器 +0x80 没有 functor（有 functor 时原版逐节点调它，它有状态）；
3. 收集器 +0x29 不为 0（会走遍历）；
4. 收集器当前计数 > 0（ExpandCull 的 keep-one 规则不会触发；回调到 Expand 之间没有别的追加）；
5. 用与原版完全相同的方式取到组：System+0x10 世界的读接口 isValid(id)、属性 0x8001 → xgs body，再在 xgs body 的世界里取 xgs+0xF0 的属性 key 1；
6. 该组的副本（本代、写计数未变）在查询之前已建立并完整入网格，且本次查询没有碰到它的任何部件；或者副本是查询之后才建的，它自己按 Sweep::Touches 剔完为空。

Expand 对查询前已入网格的组，直接取查询碰到的部件（按部件序号排序去重 = 链表顺序）追加；其余组照 ExpandCull 的 Cut。两者都只依赖 Sweep::Touches 与同一份盒子缓存，结果与 ExpandCull 的逐组剔除逐个 id 相同；ExpandCull 本身已由影子对照（窄相命中逐字段比较）证明与原版一致。

嵌套投射（投射里再投射）会覆盖副本上的 hitCast，所以内层返回时外层的查询作废，外层剩余的组改走 Cut，不跳过。

### 2.4 特殊路径

| 路径 | 处理 |
|---|---|
| 爆炸弹（core+0xAF4 & 0x1000） | 不剪、不查询、不跳过（它的点查询读 0x8D8 列表），与原版相同 |
| 带 functor 的收集器 | 不跳过；Expand 照原版逐节点调 functor |
| 贯通弹 | 已命中集合在 0x232AA0 里查（core+0x7C8）；只有「一个部件都碰不到」的组才跳过，跳过只是省掉一次不会追加的查询 |
| 护盾层（key 2 body） | 不是组，取不到组，永远不跳过 |
| 非组 body（地形、建筑等） | 取不到组，照原版回调 |
| 列表为空（第一个组） | 不跳过，keep-one 规则照 ExpandCull |
| ExpandCull=0 / SweepIndex=0 | 前者全原版；后者等同只开 ExpandCull（每次使用都 Same 核对） |

### 2.5 联机

全部计算在投射线程上同步完成，只依赖本步的盒子缓存、组链表和 Sweep 的确定性浮点（double 斜率测试），不依赖线程时序；结果与原版逐 id 相同（顺序保留：broadphase 交来的顺序不变，组内按链表顺序），所以各端判定一致，不引入联机差异。

## 3. 验证手段

- 离线（`tests/bullet_expand_cull_test.cpp`，加载两份 EDF.dll 映射：一份装钩子，一份原版）：
  - `Grid`：随机部件（小盒、大盒、无界、9 km 外）与随机扫掠，网格查询 + Touches 的部件集合与暴力逐个 Touches 完全相同；满表拒绝插入和查询、换代清空。
  - `RandomWorlds`：一半投射经过被钩的 vtable slot 6（真实的 0x11AA760 代码）交给 addBody，与原版 addBody 的列表比较（只少扫不到的部件、空与非空一致）；四分之一世界 SweepIndex=0；含 functor、嵌套投射、ExpandCull=0、爆炸弹、换代。
  - `InStep`：同一代内改链表（经写入者通知，与钩子做的一样），扁平副本与链表遍历逐 id 一致；SweepIndex=0 时靠 Same 发现。
  - `KeepOne`：经 broadphase 时第一个组走 keep-one，后两次被跳过。
  - `Records`：影子样本里用索引的判定，与逐部件 Touches 逐个比较（`idxMismatches` 必须为 0），映射回剪后列表等于剪后投射的列表。
  - `Unannounced`：不经写入者改链表，64 次使用内被发现，信任结束，之后结果回到原版。
- 实机（Debug=1）：影子样本的剪枝决定来自索引，ray / step-3 窄相对整表与剪后表逐字段比较命中（`EXPANDCULL MISMATCH`）；索引决定与逐部件盒测试逐个比较（`SWEEPINDEX MISMATCH`）；信任副本每次使用都 Same 核对（`SWEEPINDEX CHANGED`）。

## 5. 实测：部件级网格比组路径更慢，已撤掉（2026-12-15）

第一版（PR #574 首个 DLL）在 bench 上同局 ABBA 实测，Debug=1，A = SweepIndex=1，B = SweepIndex=0：

- bench:4000：A 帧 519 ms，并且越跑越慢（A1 320 ms，A2 718 ms）；B 为 287 ms。pre_update 每步 A 142.7 ms，B 38.6 ms。
- bench:2000：A 103.5 ms，B 85.5 ms。
- 影子对照：MISMATCH、CHANGED、EXPANDCULL MISMATCH 全部为 0。结果正确，只是慢。

原因（数据来自 A2 的 PERF 行和栈）：

- **扫掠真正碰到的部件本来就多**。每发子弹约 270 个不同部件（B：每次投射 182 组、约 4000 个部件，保留 271 个）。之前「每组约 1.5 个」的估计偏低了。在密集蚁堆里，扫掠盒与大量部件盒真实相交，网格无法把候选数压到 1 附近。
- **网格的单条目成本远高于组路径**。每次查询访问 9000–14000 个条目（一个部件跨约 2 格，4 m 格里堆了几百个部件），每条约 23 ns：条目按插入顺序成链，访问是随机内存。组路径只走 broadphase 交来的约 182 组、约 4000 个部件，用连续的拍平副本，约 7 ns/部件。`SweepGrid::Query` 自身就占 323 ms/帧，是帧时间的 45%。
- **越跑越慢**：蚁群向玩家收拢后格内密度上升，访问条目数从 9000 涨到 14000；网格每代清空，不是泄漏。
- **broadphase 回调跳过不划算**：只跳过 25–27% 的组。判定时还要重做一遍原版的组查找（StockGroupOf，两次属性查找，约 100 ns/次），而省下的 addBody 链平均每组只有约 60 ns。
- **Debug=1 是玩家默认**。第一版在 Debug=1 下每次使用都做 Same，信任副本省下的那部分也没了。

结论：Havok 的 broadphase 已经是组级 BVH，只交来约 4.5% 的组；其后按组拍平、连续内存逐部件判定，已经比任何插件维护的部件级索引便宜。剩下可省的只有每组的固定开销，因此第二版改为：

- **撤掉网格、查询，以及 broadphase 回调钩子**（vtable 0x1AE2B08 slot 6 不再改，0x11AA760 / 0x232AA0 / 0x11AD2E0 的指纹也一并删去）。第 2.2–2.3 节的设计只作逆向记录保留。
- **保留写入者闭集 + 写计数**：信任副本时每 64 次使用抽查一次 Same。Debug=1 也是抽查，不再每次全量。基线里 Same 约占 19–40 ms/帧。
- 等价性：与 ExpandCull 相同，逐组 Cut 不变；只把「每次 Same」换成「写计数 + 抽查」。没经写入者的改动会在 64 次使用内被发现，之后永久退回每次 Same。

## 4. 新逆向结论（供 edf6-vanilla-re）

| RVA | 名字 | 作用 | 置信度 |
|---|---|---|---|
| 0x11AA760 | `xgs::havok::internal::myBroadphaseAABBHitCollector::addBroadphaseHit`（vtable 0x1AE2B08 slot 6） | castShape broadphase 每个候选 body 的回调：问 +0x28 世界过滤器 slot 0x30，通过则调 +0x50 收集器 slot 0（addBody(id = body+0x50)），恒返回 false | H |
| 0x1AE2B08 | vtable `myBroadphaseAABBHitCollector` | 字段 +0x20 hknpWorld、+0x28 filter、+0x30 from、+0x38 &dir、+0x40 length、+0x48 extent、+0x50 xgs 收集器 | H |
| 0x11A70B0 | `xgs::World::CastShape` | 盒形 shape 沿 from→to 扫掠，长度 = 本步位移，精度 0.001，过滤信息 collector+0x10 | H |
| 0x11AD2E0 | `xgs::World::bodyFromId` | isValid(id) 后取属性 0x8001 → xgs Body* | H |
| 0x109220 | `InstanceGroup::InstanceGroup` | 构造，新链表头 | M-H |
| 0x1093E0 | `InstanceGroup::~InstanceGroup` | 析构 | M-H |
| 0x109750 | `InstanceGroup::Init` | 重置链表 | M |
| 0x109900 | `InstanceGroup::Clear` | 清空链表 | M-H |
| 0x109470 | `InstanceGroup::AddInstance` | 建 0xB0 节点，0x1095B7 写 on 字节 | M-H |
| 0x109960 | `InstanceGroup::erase` | 无引用 | M |
| 0x108D10 | `InstanceGroup` 节点区间释放 | 只被上面三者调用 | M |
| 0x109B80 | `InstanceGroup::UpdateRepresentativeAabb` | 把活动部件盒子并起来更新代表 body（group+0x68），唯一调用点 0x6EDC53 | M |
| 0x232AA0 | `BulletCollector::addBody` | 子弹的派生 addBody：只读判断（贯通集合 core+0x7C8、爆炸弹阵营、属性 key 2/5/9、0x22E800）后调 0x109DA0 | H |
| 0x22E800 | 阵营关系表查询（关系 == 2 或任一方 -1 → true） | 纯函数 | M |
| 0xD93700 | `hknpGroupCollisionFilterBase<Config<5,5,5,16>>::isCollisionEnabled`（slot 6） | 纯函数 | M-H |
| 0xDAB360 | `hknpWorld` 读接口 slot 0xE8 `getBodyProperty(id, key, size)` | 0xE3E770 开放寻址按 key 找属性表，再按位图取 id 的值 | H |
| 0xE3E770 | 属性 key → 表的开放寻址查找 | 纯函数 | H |
| core+0x810 / +0x894 | 子弹的 broadphase / 拆表过滤信息 | 常量层 10 / 11，写入点 0x231F36 / 0x2302D6，与阵营无关 | H |
