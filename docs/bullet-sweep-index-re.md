# 子弹扫掠宽相（SweepIndex）逆向与设计

> 现行实现（第三版，2026-12-15）：拍平副本在同一代内按「组写计数」信任，写计数由组链表的写入函数和布娃娃直接改部件开关的 8 处写入共同推进；每次信任使用以 1/64 的概率抽查（第四版：每线程 xorshift，替代固定周期）。第一版的部件级网格与 broadphase 跳过实测更慢，已撤掉（第 5 节，附录 A 留设计记录）。

EDF.dll Steam 版（TimeDateStamp `0x678CCB46`）。前置：[bullet-expand-cull-re.md](bullet-expand-cull-re.md)（ExpandCull）、[bullet-pass-re.md](bullet-pass-re.md)。实现：`src/bullet_expand_cull.cpp`、`src/bullet_expand_cull_logic.h`；离线测试 `tests/bullet_expand_cull_test.cpp`。

## 1. 根因：不是扫掠盒、也不是过滤顺序，而是「组」这一层本身

计划 r9 留下的问题是「为什么每发子弹和那么多组重叠」。逆向结论如下。

| 怀疑 | 结论 | 证据 |
|---|---|---|
| 扫掠盒按整段射程算 | **否**，按本步位移算 | 移动类型 1 的投射调用点 0x234334：from = core+0xB80（上一步位置），to = 栈上本步新位置，extent = core+0xBE0（半径）组成的立方体。0x11A70B0 用 0xDA0690 造盒形 shape，origin = from，方向归一化，长度 = \|to − from\|，精度 0x3A83126F（0.001），过滤信息取 collector+0x10，然后调 hknpWorld::castShape（world 读接口 slot 0x1B8 = 0xE4D260）。 |
| 酸弹本该在展开前按阵营剔除 | **否**，原版语义就是要扫敌我所有部件 | 子弹的碰撞层是常量：core+0x810 = calcFilterInfo(层 10)，写入点只有 0x231F36；core+0x894 = 层 11，写入点只有 0x2302D6，与阵营无关。0x232AA0 只对爆炸类弹（core+0xA27 / 0xA28）做阵营判断，且在展开之前。0x230CA0 记录命中时不看阵营，伤害经 0x541FF0 入队，友伤在结算时才处理。非贯通弹在 0x2321B0 里按命中顺序把 b80 设成「命中点 + r·法线」，命中友方部件在原版里就是真实命中（子弹会停下）。在展开前按阵营剔除会改变命中结果，不能做。 |
| 组划分太粗 | **是根因**（结构性） | 组是 xgs::havok InstanceGroup（body 属性 key 1）。broadphase 里撞到的是组的代表 body（group+0x68），它的盒子是全部活动部件盒子的并集，由 0x109B80 每帧更新（唯一调用点 0x6EDC53）。addBody 0x109DA0 在 0x109F6F 处把整组活动部件逐个追加进列表。蚁群密集堆叠时，代表盒几乎总与扫掠盒相交：4000 敌基线里每次投射约 183 组，组盒剔除只占 0.05%，但每组平均只有约 1.5 / 22 个部件真被扫到。 |

因此「每发子弹的候选数随敌人数增长」来自：broadphase 只认识代表 body（并集盒），之后的逐组处理（世界过滤器、插件 AddBodyHook、0x232AA0、0x109DA0 的属性查找、ExpandCull 的拍平副本逐节点核对 Same、逐部件剔除）对每个重叠组都要付一遍，且每组的数据散在内存各处。基线栈（origin/main 9546f751，bench:4000）：Expand 82.78 ms/帧（其中 FlatOf 48.35，主要是 Same 的逐节点核对；Cut 28.61），AddBodyHook 37.21 ms/帧。

## 2. 现行方案：拍平副本按「代 + 组写计数」信任

叠在 ExpandCull 上（`SweepIndex=1` 默认开，需 `ExpandCull=1`）。ExpandCull 的逐组 Cut 不变；只把「每次使用前把拍平副本与活链表逐节点核对（Same）」换成「代 + 写计数 + 抽查」。

副本有效的论证分三层：

1. **代**：副本只在建立它的那一代里用（代 = ExpandCull 的盒子缓存代：每个批次步一次、每次有条目的伤害结算一次）。换代后第一次使用必定从活链表重建。这一层不依赖任何钩子。
2. **组写计数**：同一代之内，组链表或部件开关的每一处写入都给该组的哈希槽计数加一（`groupStamps`，4096 槽，碰撞只会多重建）。副本记下建立时的计数，计数变了就重建（`rewritten`）。写入点见 2.1。
3. **抽查**：写入点的闭集只对已扫描的写入形式成立（2.1 末尾），所以每次信任使用都以 1/64 的概率用 Same 核对一次（每线程一个 xorshift32，跨副本、跨代不重置；不用固定周期，免得使用周期与 64 有公因数时某些副本总被查或永不被查），Debug=1 也一样。核对失败记 `SWEEPINDEX CHANGED`，本进程永久退回每次 Same（等同只开 ExpandCull）。

v2 实机里 `group list writes` 为 0：战斗中改组的是布娃娃的直接写（2.1 的第二张表），当时没被计数，正确性实际靠第 1 层（代）和第 3 层兜底。第三版把这条路径纳入计数。

### 2.1 写入点

InstanceGroup 的链表头在 group+0xA0（std::list 的哨兵指针，+0xA8 size），节点 0xB0 字节：+0 next、+8 prev、+0x10 xgs Body*、+0x18 shared_ptr 控制块、+0x60..+0x9F 部件变换（0x109B50 写）、+0xA0 on 字节。xgs Body+0xF0 = hknp body id（只在 Body 构造 0x11B0580 里写，调用点 0x11ACA98 / 0x11AEF68；节点持有 shared_ptr，Body 不会被换掉）。原版遍历（0x109F6F）只读 next、+0x10、+0xA0 和 Body+0xF0。

**链表的写入函数**（每个都只有表中的调用点，所有调用点 rcx 都是组本身；插件把 6 个调用点改成调包装函数，调用前后各给组计数加一）：

| RVA | 作用 | 调用点（唯一） |
|---|---|---|
| 0x109220 | InstanceGroup 构造（新表头） | 0x6E3C0A |
| 0x1093E0 | 析构 | 0x6E3EBA |
| 0x109750 | Init / 重置 | 0x6E8C21（在 0x6E8BE0 内，0x6E8BE0 由 0x6EB933 调） |
| 0x109900 | Clear | 0x6E3E40（在 0x6E3CF0 内）、0x6EC7A6（在 0x6EC650 内） |
| 0x109470 | AddInstance：建节点，0x1095B7 写 on 字节，返回节点迭代器 | 0x6E8DCD |
| 0x109960 | erase | 无引用（死代码） |
| 0x108D10 | 释放节点区间 | 只被 0x1093E0 / 0x109750 / 0x109900 调 |

**布娃娃直接写部件开关**：布娃娃（ragdoll）的部件记录数组在 ragdoll+0x78（步长 0xC0，个数 +0x88）。0x6E8BE0 里对每个记录调 AddInstance（0x6E8DCD，组 = ragdoll+0x110，0x6E8DC6 先把组存进记录+0xB8），0x6E8DD5 把返回的节点存进记录+0xB0。这是节点指针在 AddInstance 之外唯一的存放处。之后各模式切换不经写入函数，直接 `mov rax,[记录+0B0h]; mov byte [rax+0A0h],x` 改 on 字节，前面都有 `cmp [记录+0B8h],0`：

| 写入指令 | 所在函数 | 写入值 | 说明 |
|---|---|---|---|
| 0x6E4A00 | 0x6E49D0 | 1 | 之后尾跳 0x6EC230 |
| 0x6E4A3A | 0x6E4A20 | 0 | 模式 4（0x6ED480 经 0x6ED5C1 调） |
| 0x6EC833 | 0x6EC810 | 0 | |
| 0x6ED4EC | 0x6ED480 | 1 | 模式切换，模式 1 |
| 0x6ED537 | 0x6ED480 | 0 | 模式 2 / 3 |
| 0x6ED5E2 | 0x6ED480 | 0 | 模式 0 |
| 0x6E3E01 | 0x6E3CF0 | 0 | 拆除循环（rdi+r14 = 记录），紧跟 0x6E3E40 Clear |
| 0x6EC770 | 0x6EC650 | r15b（0） | 拆除循环，紧跟 0x6EC7A6 Clear |

0x6ED480（14 个调用点，0x6ECCD4 / 0x6ECCDF 是尾跳）的入口和 0x6ED48A 已被 ObjectUpdateMT 的闸门占用（`src/object_update_mt_logic.h` kGateSites），所以不钩函数，钩写入指令本身：8 条都是 7 字节、无 rip 相对寻址，改成 `jmp rel32` + 2 个 nop 跳到 cave（`BuildOnByteCave`）。cave 依次做：计数、原样写入、再计数，然后跳回下一条。每次计数是 `pushfq; push rax; push rcx`，用该处同一基址读 `[记录+0B8h]`（组），按 `StampSlot` 同一哈希 `lock inc` 组计数和总写数，再恢复全部寄存器和标志位。cave 里没有 call，读组用的是原版紧邻的 `cmp` 刚读过的地址。cave 页**没有登记 unwind 信息**：写入若出错（原版在同一处也会出错，即本来就要崩），或别的线程在 cave 内做栈回溯，回溯会停在 cave（按叶函数处理），崩溃报告里看不到宿主函数以上的调用栈。要登记就得为 8 个宿主函数各复制一份 unwind 信息（链式、各不相同），收益只是崩溃栈更完整，所以没做。拆除循环两处也钩上，就不必再论证「紧跟 Clear 所以无妨」。

**全二进制扫描**（原版汇编全文 `assembly/EDF.dll.asm`）：

- `mov byte ptr [reg + 0xa0], imm8/reg8` 共 129 处。基址来自 `[x+0B0h]` 的只有上表 8 处，加上 AddInstance 内的 0x1095B7；其余基址来自别的对象（构造函数里的 `lea`、`rcx` 参数等）。
- 记录+0xB0 的读取（ragdoll 模块 0x6D0000–0x6F0000 内全部 `qword [*+0B0h]` 读）：除上表外，0x6E4926（按 body id 查记录，只读）、0x6E85B6（只读），0x6EC3A6 / 0x6ECA2F / 0x6ED64B / 0x6EDBF9 / 0x6EDF29 把节点交给 0x109B50。0x109B50 只写节点 +0x60..+0x9F 的变换，原版遍历不读这些字段。
- 节点 next / prev 只在 0x109470 / 0x108D10 / 0x109900 / 0x109750（和死代码 0x109960）里写。组+0xA0 哨兵指针只在构造里写；它被换掉时，`FlatOf` 每次使用都比较的 head 会发现。

**没排除的**：带索引寻址（`[r+r+0A0h]`）、更宽的写入覆盖到 +0xA0、memset / memcpy，以及节点指针经 ragdoll 模块之外的拷贝被写。所以第 3 层的抽查保留。

### 2.2 特殊路径

逐组 Cut 与 ExpandCull 相同，特殊路径的处理也相同：

| 路径 | 处理 |
|---|---|
| 爆炸弹（core+0xAF4 & 0x1000） | 不剪（它的点查询读 0x8D8 列表），与原版相同 |
| 带 functor 的收集器 | 不剪，照原版逐节点调 functor |
| 贯通弹 | 已命中集合在 0x232AA0 里查（core+0x7C8），在展开之前；展开只少追加扫不到的部件 |
| 护盾层（key 2 body）、非组 body | 不走组遍历，照原版 |
| 列表为空（第一个组） | keep-one 规则照 ExpandCull |
| ExpandCull=0 / SweepIndex=0 | 前者全原版；后者等同只开 ExpandCull（每次使用都 Same） |

### 2.3 联机

副本只是活链表的拷贝，信任与否只决定要不要核对，不改变追加的内容；Cut 只依赖本步的盒子缓存和 Sweep 的确定性浮点。结果与原版逐 id 相同、顺序相同，不依赖线程时序。计数器用 `lock inc` 和 acquire 读。写入函数和 cave 都在写入前后各计数一次：
- 写后计数：读者先读计数再读链表，所以拷到旧字节的副本必定拿到旧计数，之后会被判为过期。
- 写前计数：抽查看到新字节时，写前那次计数（x86 上先于写入可见）也已可见；`FlatOf` 在 Same 失败后重读计数，变了就按过期重建（`rewritten`），不会因为并发写入误判 `SWEEPINDEX CHANGED`、让全进程失去信任。

**插件自身的写入**：`src/enemy_control_native_pose.cpp` 的回滚日志以前也记录节点 +0xA0，`Rollback` 用 memcpy 写回，不推进计数。施加姿态时从不改这个字节（0x6ED630 → 0x109B50 只写 +0x60..+0x9F），所以现在不再记录它，插件里没有别的写入点；对应离线测试里两个 mock 原本会写 +0xA0，原版并不写，已去掉。

## 3. 验证手段

离线（`tests/bullet_expand_cull_test.cpp`，加载两份 EDF.dll 映射：一份装钩子，一份原版）：

- `RandomWorlds`：随机世界投射与原版 addBody 的列表比较（只少扫不到的部件、空与非空一致）；四分之一世界 SweepIndex=0；含 functor、嵌套投射、ExpandCull=0、爆炸弹、换代。
- `InStep`：同一代内改链表（经写入者通知），拍平副本与链表遍历逐 id 一致；SweepIndex=0 时靠 Same 发现。
- `Records`：影子样本映射回剪后列表，等于剪后投射的列表。
- `Unannounced`：不经写入者改链表，被随机抽查发现（实测 29 次使用），信任结束，之后结果回到原版；Debug=1 时信任副本只抽查。
- `FewUsesPerGeneration`：每代只用 10 次（每代重建），代中不经写入者翻转一个部件开关，跨代后必须被发现。改成按副本计数（随重建清零）时，512 代都没发现（先红）；按线程固定周期累计时 36 代内发现；现行每线程 xorshift 随机抽查，6 代内发现。
- `OnByteWrites`：
  - 被钩映像里 8 处写入都已改成跳转，跳到的 cave 与 `BuildOnByteCave` 逐字节相同；
  - 每个 cave 按原站点的寄存器约定运行（记录在 rbx / rcx / rdi+r14，节点在 rax，r15b=0）：on 字节按原版写入，组计数和总写数在写入前后各加一；返回后 rax、rcx 和标志位（进入时 CF、ZF 置位）与进入前相同；
  - 在被钩映像里直接运行 0x6EC810 的尾部（0x6EC82C 起），计数加二；
  - 经 0x6EC7A6 被钩的调用点对空组调 Clear，计数前后各加一。

实机（Debug=1）：影子样本 ray / step-3 窄相对整表与剪后表逐字段比较命中（`EXPANDCULL MISMATCH`）；抽查发现副本变了而没有写入（`SWEEPINDEX CHANGED`）；`PERF SWEEPINDEX` 行的 checked / trusted 约 1/64，`group list writes` 应大于 0（布娃娃写入计入）。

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
| 0x109470 | `InstanceGroup::AddInstance` | 建 0xB0 节点，0x1095B7 写 on 字节，返回节点迭代器 | M-H |
| 0x109B50 | `InstanceGroup` 节点设置变换 | 把 r8 的 4×4 矩阵写进节点 +0x60..+0x9F；调用点 0x6EC3B8 / 0x6ECA41 / 0x6ED659 / 0x6EDC0C / 0x6EDF3C | M-H |
| 0x6E8BE0 | ragdoll 建组 | 对 ragdoll+0x78 的每个部件记录调 AddInstance（组 = ragdoll+0x110），0x6E8DC6 存组到记录+0xB8，0x6E8DD5 存节点到记录+0xB0 | M-H |
| 0x6ED480 | ragdoll 模式切换 | 按模式直接写记录节点的 on 字节：0x6ED4EC = 1（模式 1）、0x6ED537 = 0（模式 2/3）、0x6ED5E2 = 0（模式 0）；模式 4 调 0x6E4A20；14 个调用点 | M-H |
| 0x6E4A20 | ragdoll 模式 4 进入 | 0x6E4A3A 把记录节点 on 字节写 0，再调 0x17E720 / 0x6EC230 | M |
| 0x6E49D0 | ragdoll 部件重新启用 | 0x6E4A00 把记录节点 on 字节写 1，尾跳 0x6EC230 | M |
| 0x6EC810 | ragdoll 部件停用 | 0x6EC833 把记录节点 on 字节写 0 | M |
| 0x6E3CF0 / 0x6EC650 | ragdoll 拆除 | 逐记录把 on 字节写 0（0x6E3E01 / 0x6EC770），再 Clear 组（0x6E3E40 / 0x6EC7A6） | M |
| ragdoll 部件记录 | 结构（步长 0xC0，数组 ragdoll+0x78，个数 +0x88） | +0x50 xgs Body*，+0xB0 组链表节点（AddInstance 返回），+0xB8 组（= ragdoll+0x110，非空才有节点） | M-H |
| 0x109960 | `InstanceGroup::erase` | 无引用 | M |
| 0x108D10 | `InstanceGroup` 节点区间释放 | 只被上面三者调用 | M |
| 0x109B80 | `InstanceGroup::UpdateRepresentativeAabb` | 把活动部件盒子并起来更新代表 body（group+0x68），唯一调用点 0x6EDC53 | M |
| 0x232AA0 | `BulletCollector::addBody` | 子弹的派生 addBody：只读判断（贯通集合 core+0x7C8、爆炸弹阵营、属性 key 2/5/9、0x22E800）后调 0x109DA0 | H |
| 0x22E800 | 阵营关系表查询（关系 == 2 或任一方 -1 → true） | 纯函数 | M |
| 0xD93700 | `hknpGroupCollisionFilterBase<Config<5,5,5,16>>::isCollisionEnabled`（slot 6） | 纯函数 | M-H |
| 0xDAB360 | `hknpWorld` 读接口 slot 0xE8 `getBodyProperty(id, key, size)` | 0xE3E770 开放寻址按 key 找属性表，再按位图取 id 的值 | H |
| 0xE3E770 | 属性 key → 表的开放寻址查找 | 纯函数 | H |
| core+0x810 / +0x894 | 子弹的 broadphase / 拆表过滤信息 | 常量层 10 / 11，写入点 0x231F36 / 0x2302D6，与阵营无关 | H |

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

- **撤掉网格、查询，以及 broadphase 回调钩子**（vtable 0x1AE2B08 slot 6 不再改，0x11AA760 / 0x232AA0 / 0x11AD2E0 的指纹也一并删去）。设计记录见附录 A。
- **保留写入者闭集 + 写计数**：信任副本时每 64 次使用抽查一次 Same。Debug=1 也是抽查，不再每次全量。基线里 Same 约占 19–40 ms/帧。v2 实测：bench:4000 帧 230.4 vs 270.2 ms（−15%），bench:2000 83.9 vs 88.4 ms（−5%），0 CHANGED / 0 MISMATCH。
- **第三版（审查后）**：v2 的 `group list writes` 为 0，说明战斗中改组的是布娃娃直接写 on 字节，不经写入函数；抽查计数按副本、随重建清零，一代内用不满 64 次的副本从不核对（实测 148:1）。改为钩住 8 处 on 字节写入、抽查按线程累计（第 2 节）。
- 等价性：与 ExpandCull 相同，逐组 Cut 不变；只把「每次 Same」换成「写计数 + 抽查」。没经写入者的改动会在 64 次使用内被发现，之后永久退回每次 Same。

## 附录 A：第一版（已撤）的部件级网格与 broadphase 跳过

只作设计记录。每线程每代一个 4 m 均匀格（开放寻址、按代打标签），组的拍平副本建立时把活动部件盒子插进去；每次投射按扫掠盒查一次，broadphase 回调（vtable 0x1AE2B08 slot 6 = 0x11AA760，原版恒返回 false，是 addBody 的唯一入口）里对「一个部件都没碰到」的组跳过 addBody。跳过的等价条件：在被剪的子弹投射内、收集器无 functor、+0x29 非 0、列表非空、按原版方式（0x11AD2E0、属性 key 1）取到组、组副本在查询前已入网格且没碰到。0x232AA0 与 AddBodyHook 在这条路径上都是只读。实测见第 5 节：查询访问 9000–14000 条、约 23 ns/条，比组路径的连续副本贵。
