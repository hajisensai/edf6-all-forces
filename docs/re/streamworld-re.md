# 流式超大世界：逆向结论与第一步实现方案

EDF.dll TimeDateStamp 0x678CCB46，地址都是 RVA。只做了静态分析（`vanilla-code` 的汇编和伪代码），没有开游戏。
置信度：**H** = 读汇编确认；**M** = 由代码结构推出；**L** = 推测。「子代理核」表示由并行的逆向子代理读汇编得出，主笔只抽查了其中一部分，抽查过的另外注明「已抽查」。

## 0. 结论速览

1. **选 (a)**：安装期预放 K 个流式块，运行时只做三件事：改高度、移块、换材质。决定性证据有三条：
   - 静态 body 可以直接改位置，broadphase 当场更新（§1.2）；
   - 渲染块挪位置只需要改 `L+0x100`，再调 `0x11B30C0` → `Umbra::Object::setObjectToCellMatrix`（§1.3）；
   - 改高度的机制 terraindig 已经实机用过（`updateRegion 0xE3C530`、叶块重建和发布）。

   (b) 要从零构造 FieldRender 和 MapResource 侧的 body。这依赖地图工作线程、MapMgr 单例和 MAD 容器（§4），未知项多得多。
2. **原点搬移**：Havok 自带的 `hknpWorld::shiftWorld` 编进了 EDF.dll，游戏从来没调用过它（H）。但它会把**世界边界一起平移**，玩家相对边界的位置不变；`world+0x540` 不是量化工具（§3.1 更正）；§9.1 第一轮实机：搬完把边界写回即回中（模式 B，测试场静止坦克，离地高 / 位置误差 0、p99 ≤ 0.14 ms，M）。游戏侧没有现成接口，需要自己平移的对象清单见 §3。**第一件要做的事是 §9.1 的原地搬移探针。**
3. **岛不能在运行中追加**：`Map()` 原生调用是替换整张图，不是追加（H）。见 §4。
4. **原来的最大阻断已解**：BigWorld=±10000 时停着的载具掉穿地面（2026-10-04 实机），静态查清不是边界造成的（§14.1）。物理窗口因此放宽到流式地图 ±65636 m、真实地点 ±20580 m，原点搬移只在更远时才需要（§14）。
5. **块不只跟玩家**（§7）：地形 = 基础数据 + 世界坐标键的稀疏改动表；块跟「关注点」走，关注点包括飞行中弹体的预测落点。弹体可以用插件已有的子弹链表遍历（`*(0x20B32F0)`，`src/blastsound.cpp`）枚举（H）。原版没有逐对象的「休眠 / 停更」开关（M），远处单位休眠要自己做。

## 1. 地形块从哪来：选 (a)

### 1.1 两条路对比

| | (a) 预放 K 块，运行时移动和改写 | (b) 运行时从零构造 |
|---|---|---|
| 碰撞 | 安装期写进 MAD，按名字由原版流程建 body（`0x17D2A0` → `0x11B0780` / `0x11AC750`，H）；运行时只调 setBodyPosition | 要自己拼 `hknpBodyCinfo`、compound、高度场，并挂到 Preload_Fmex 的 havok_Body 上；MAD 容器属于单个 MapResource（§4） |
| 渲染 | FieldRender、chunk、umbra 注册全由原版完成；运行时只改矩阵、OBB 和几何 | `FieldRender::Initialize 0x10E8B0` 需要 FMB 字节和 D3D 设备，原版在地图工作线程上跑（§4）；umbra 注册要走 `0x10A230` 队列 |
| 已有实证 | terraindig 实机改高度场和叶块几何；fieldshare 写 chunk 和 OBB | 无 |
| 结论 | **采用** | 不采用 |

### 1.2 物理侧：移动一个已放好的静态件（子代理核，部分已抽查）

- **调用**：`0x11B1A00 SetPosition(Body*, const float4*)` → world 写槽 18 `0xE51040(world+0x18, bodyId, const double4*, 0)`（H，docs/re/gravity-re.md §2.1）。要带旋转时用写槽 17 `0xE51570` setBodyTransform。两者都走 `0xDE96C0`（写变换）→ `0xDB0660`（H）。
- **静态体允许移动，broadphase 当场更新**：`0xDB0660` 在 motionId（`body+0x80`）为 0 时走静态分支（H，已抽查）：
  - `0xDB0F18` 调 `0xDE9790`，`0xDB0F3C` 经形状函数表重算 AABB；
  - 把 body 记进脏表 `world+0x128` / `+0x138`；
  - `0xDB1080` 调 broadphase `[world+0x4E0]` 的 vtbl+0x38 更新树；
  - `0xDB1124` 查新旧范围内重叠的物体，`0xE60E50` / `0xE70B80` 把其中的动态体唤醒。

  所以不需要额外调 rebuild。旧接触缓存可能残留，搬完顺手调一次 terraindig 用过的 `0xE4F1D0`（RebuildBody）（M）。
- **body 从哪拿**：Preload_Fmex `+0x1240` havok_Body。第一个 info 内嵌在 `+0x18`，body 在 `+0x98`；额外的 info 在 `+0xA8` 链表，节点 `+0x10` 是条目，条目 `+0x80` 是 body 句柄（H，11.4 更正）。
- **世界**：地图 body 只进 `[0x20B2958]+0x10` 这一个世界（`0x17D2A0`，H），射线也查它。`g+0x130` 是第二个世界，用途不明（L）。
- **托底高度场**：它是游戏合成的 compound 里的一个 instance（`0xDC3CF0` 建的普通 hknpCompoundShape）。整块搬家时**移动 compound body 即可**（H）。没找到 setInstanceTransform（L）；改 instance 变换还要重建 compound 的树，不走这条路。
- **其他缓存的位置**：
  - 射线 `0x11A7EE0`（层 22）和地面查询 `0x208860` 都是实时查 hknp，没有缓存（H）；
  - 没找到离线或栅格化的地面高度表（M）；
  - `Fmex+0x1200` 只在构造时写一次（`0x152E32..56`），`0x152EAF` 把它交给 `0x13F400` 建 body，之后没人读（H），所以不会把块拉回原位；
  - 雷达 `0x82B4D0` 只读单位的 `+0x90`（H）；
  - **导航网格**：hkai 世界每张图一份，不会跟着块走（H，见 §8）。流式地形上没有原版寻路。第一步只有喷气机，不受影响。

### 1.3 渲染侧：移动一个渲染块（子代理核，已抽查 `0x11B30C0` → umbra 导入、`0x1542B0`、`0x153EC0`）

- **draw 用的矩阵就是 `L+0x100`**：`0x10EE90` 的 this 是 `L+0x30`，矩阵指针是 this+0xD0，在 `0x10F605` 拷进 `g_world_matrix`；含阴影在内的各 pass 共用这一份（H）。
- **贴图不会滑**：shader `MAP_FIELD_RENDER1_1_14_0` 的 splat 下标 = (模型空间 xz − `g_mass_origin`) / `g_mass_size_xz`，贴图 UV 也由模型空间位置算出。mesh 常量 `+0x30` 是 `g_mass_size_xz`，`+0x38` 是 `g_mass_divide_count_xz`，`+0x40` 是 `g_mass_origin`（H）。
  - 对流式块有两点含义：贴图跟着块走；相邻块的贴图要在接缝处连续，块边长就得是贴图平铺尺寸的整数倍。
  - **更正**：docs/re/map-redesign-re-fmbrt.md:54「贴图按世界 xz 算」不对，已在原处就地更正。
- **Umbra**：没有 setBounds，包围盒编码在 objectToCell 矩阵里。
  - **移动**：`0x11B30C0(L+0x30, const obb*)` → `Umbra::Object::setObjectToCellMatrix`（IAT `0x17567D0`，已抽查），同时写 `+0x50` / `+0x64` 缓存（H）。
  - **OBB 怎么算**：用模型盒 `L+0x10` / `L+0x20`、常量 `0x1765B90` 和新矩阵按 fieldshare `CopyChunk` 的公式重算；不能直接传 `L+0x100`。
  - `0x11B30C0` **不判空、不拦 NaN**：只能对 `0x11B2870` 为真（已注册）的对象调用，中心和 NaN 先由插件自己检查。越界的盒子会像 greymap 事故那样毁掉 Umbra 空间库（docs/feedback/feedback-2026-10-25-greymap.md）。
  - 注册 / 注销：注册 `0x11B27D0(obj, [0x20B2958]+0x260, &obb)`，掩码会被置成 0x12000000；注销 `0x11B2880`；`0x1104E0` 对 type 1/2 的 chunk 同步注销（H）。
  - 游戏自己的注册是入队：Preload_Fmex lambda `0x1542B0` 依次调 `0x10A230` 和 `0x10A5F0(flags=0x14)`，队列在 `[0x20B2990]+0x1E8`；远景件用 flags `0x1C`（`0x14EC50` / `0x14F358`）。`0x11D9C0` 在游戏线程逐帧 flush（H）。
- **时机**：在游戏线程、绘制录制（`0x1198FA4` 调 `0x11978D0`）之前，按顺序写：`L+0x100` → 重算 `L+0xB0` → 已注册的才调 `0x11B30C0`（M）。
- **草**：`grass_init 0x119E20` → `0x13FF70` 在载入时一次性生成，大概率烘成世界坐标（M）。流式块的 FMB 不放草。

### 1.4 块的组织：每块一个独立名字（主笔的设计判断）

- 安装期生成 **K 个名字不同、内容相同** 的平地 FMB（`EDF6SW_BLK_00..K-1.FMB`），MAD 里各有一个同名碰撞系统（只含 compound{高度场}，不含网格碰撞），每个各一条摆放记录。理由：
  - TerrainShare 按 FMB 共享几何（`L+0xF8` 指向 donor），同一个 FMB 放 K 次会被共享，改一块等于改全部。名字各不相同，就天然各有一份几何；
  - terraindig 只处理「放一次的件」，独立名字的块也能直接挖坑。
- 高度场 body 命名沿用 `<model>.<node>_edf6underlay0` 的规则（pylib/map_underlay.py），filter 0x11（层 17），dispatch COMPOSITE（M，沿用托底的实证）。
- 块的初始位置放在测试场地图外的「停车位」（例如 y −5000 的一排），所有块都待在物理世界范围内。任务开始时由插件摆成环。

## 2. 块的规格（M，按已有数据推算）

**约束**
- 高度场采样是 u16：`height = storage[z·resX+x]·heightScale + heightOffset`；shape key 位数 = numBitsX + numBitsZ + 2（pylib/hkheightfield.py，H）。
- FMB 叶块索引是 u16，单叶最多 65535 个顶点；顶点 stride 0x18（H，fmbrt §1.3）。
- 近景相机只画到 1000 m，远景相机只画 bit26 件，范围 500–20000 m（H 读法，docs/re/view-distance-re.md）。
- 原版平原地面每个实例解码后约 699 MB（fieldshare.cpp 头注释）；TerrainShare 之前 3×3 大地图实测 16.7 GB。

**建议（第一步）**

| 项 | 值 | 理由 |
|---|---|---|
| 块边长 | 1024 m | 5×5 环里，玩家到环外缘至少 1536 m，大于近景的 1000 m；按 500 m/s 算，跨一块约 2 s |
| 采样 / 顶点间距 | 4 m（每块 257×257） | 渲染和碰撞**同一网格、同一折向**（高度场 Fold 和 IB 的对角线一致），所以射线高度 = 分段线性的 `SurfaceY`，没有渲染和碰撞的差 |
| 叶块 | 128 m（33×33 = 1089 顶点），每块 64 叶 | 远低于 65535；搬一块要更新 64 个 umbra 对象 |
| 环 | 5×5（K = 25），外加备用块（见 §7.3 的预算） | 跨过块边界时整列 5 块回收；备用块给关注点（§7）和「先建好再换上」 |
| 高度量化 | 全局固定 `heightOffset = −500`、`heightScale = 4000/65535`（约 6.1 cm） | 不用改树的 offset / multiplier，直接复用 terraindig 的「写 storage + updateRegion」。改成每块自己的 offset 留到之后（需要先核树字段的运行时偏移） |
| 高度场初始 AABB | 安装期就预留全局 y 范围 [−500, 3500] | 不然 compound 缓存的 AABB 盖不住新高度（与托底「预留可挖地板」同理，hkheightfield.py） |

**内存估算（每块）**
- VB：66049 × 24 B ≈ 1.6 MB；
- IB：64 × 32 × 32 × 6 × 2 B ≈ 0.8 MB；
- splat：按 4 m 一格 256² × 0x50 ≈ 5.2 MB（改成 16 m 一格就降到 0.3 MB）；
- 高度场：257² × 2 B ≈ 0.13 MB，加上树不到 0.05 MB；
- 插件为重建保留的 CPU 顶点镜像约 1.6 MB。

合计每块约 9 MB，40 块约 360 MB，比一份原版平原地面（约 0.7 GB）还少。

**远处（环外到 20 km）**
- 用一个 far-only 件（mapb +0x44 远景标志，bit26）：40 km 见方，129×129 顶点（约 312 m 一格），16 叶。
- 它跟着玩家按 1024 m 对齐挪动；每次挪动按「基础 + 改动」（§7.1）粗采样重建几何（游戏线程外做），然后整体下沉几米，避免在 500–1000 m 的重叠带里顶穿近景地面。
- 近景和远景两个 pass 的合成顺序、深度是否分开，没有核实（L），需要实机看一次。原版远景地面 `ig_far_heigen507_2` 就是这样摆的，照它的做法。

## 3. 原点搬移

### 3.1 Havok 接口：有，游戏从没调过（已抽查）

- **入口**：hknpWorld 次 vtable `0x18BC740`（subobject +0x18）slot 76 = `0xDAF740`。它先往 `world+0x868` 的记录器写一条命令 0x380200，再 `jmp 0xE84BD0`（H，已抽查）。
- **`0xE84BD0` = shiftWorld(const hkVector4& offset)**：字符串 `TtShiftWorld 0x18C32C8`；`0xE83B40` 构造 ShiftWorldTask（RTTI `0x18C3120`），同步执行 `0xE84620`（H）。
  - motion（`world+0x178`）、全部 body（`world+0x38`，static 和 dynamic 都算）的位置和浮点 AABB、`world+0x80` 的 AABB 数组都加 offset；速度不动，没有量化要求（子代理核，H）；
  - broadphase（`world+0x4E0`，hknpSimdTreeBroadPhase）vfunc+0x20 = `0x16075A0`，平移树（子代理核）；
  - FinalizeShiftWorldTask（`0xE84210`）：约束枢轴（`world+0x4A8`）平移；**`world+0x4F0` / `+0x500`（世界边界，构造时在 `0xDA2A63` 由 cinfo+0x90 / +0xA0 写入）也加 offset**（`0xE84529..41`，已抽查）；然后调 `world+0x4D0` vfunc+0x10、`0xE4C7C0(world+0x4B8)`，最后发 `world+0x738` 信号（`0xE83E20`）。
- **游戏从不调用**（`0xDAF740`、`0xE84BD0`、`0xE83ED0` 都没有调用者，H）。
- **关键后果**：边界跟着一起移，玩家相对边界的位置不变。要真正回中，平移后还得把边界写回 ±B。
- **更正（2026-12-14，探针实现时逐条核汇编，H）**：`world+0x540` **不是** int-space 量化工具，是 solverInfo 类结构：构造 `0xE48C70` 填常量，`0xE49070` 由 cinfo+0xE4 / +0xE8（求解器 tau / damp）设值，`0xE48E40` 设步长信息（构造路径 `0xDA2376..0xDA23B4`）。`0xE53330`（唯一调用者 `0xE51FB8`）的参数是 (`world+0x540`, ?, **`world+0x4F0` 边界——每次现读**, body, motion)：它重算 body 的扩展 AABB：新紧 AABB 仍在旧扩展 AABB 内且在边界内就什么都不写（`0xE53A1D..0xE53A2C` → `0xE53ADB`）；否则加余量后**在边界内**才在 `0xE53ABD` 置 `body+0x58 |= 0x10`，然后无论在不在都在 `0xE53AD3` / `0xE53AD7` 写回 AABB（**2026-12-14 再核更正：0x10 不是越界位，方向反了**，见下条）。`body+0x5A/5C/5E` 是夹到 u16 的求解器量（像 TIM），不是整数 AABB。其它现读边界的地方：`0xE65480`（每步上下文复制 +0x4F0 / +0x500）、`0xDAB573`（getCinfo）、`0xE52207`。broadphase 平移 `0x16075A0` 是对树节点的纯浮点加法，没有相对边界的量化。**结论：shiftWorld 之后没有任何按旧边界量化的状态，把 +0x4F0 / +0x500 写回即回中**（待 §9.1 实机确认）。
- **补充（H）**：`0xE84BD0` 开头把 offset.w 清零，再调写接口 slot 15 = `0xDA72A0` 冲掉待加入 / 待提交列表，然后才跑 ShiftWorldTask。入口 `0xDAF740` 用 `movaps` 读 offset，**offset 必须 16 字节对齐**。finalize 里 `world+0x4D0` 是 hknpDynamicSpaceSplitter（vtable `0x18C19B0`），平移它的是 slot 2 = `0xE7C620`（格子中心）。
- **时机**：System::update 在 `0x1199359` 步进 `g+0x10`（holder = `*(g+0x68)`），随后 `0x11993DB..0x1199451` 跑对象循环（`g+0x448` 根数组，每个 vfunc +0x28；前后的 `0xDAC5B0` / `0xDB04B0` 是空操作），再在 `0x1199479` 步进 `g+0x130`（holder = `*(g+0x188)`）（H）。插件的 SharedFrameTick 在对象循环里，即第一个世界步进之后、物理步之外。搬移放在 `TP::kAfterHudPublish`（terrain_destruct 写 Havok 的同一处），搬前先 `FlushObjectUpdates()`（ObjectUpdateMT 推迟的骨骼→代理写入）。两个世界都要移（M）。
- **更正**：docs/re/bigworld-re.md 说 cinfo+0x86 是「越界处理方式」，这是错的。它在 `0xDA2AC6` 被当成 broadphase 工厂表的下标（H，已抽查）。
- **更正（2026-12-14，探针第一轮实机后再核汇编，H）**：`body+0x58` 的 0x10 是「扩展 AABB 已改写、待 broadphase 取走」的脏标记，不是越界位。证据：`0xE53330` 只在新 AABB **落在**边界内时置它（`0xE53A97..0xE53ABD`）；另一置位点 `0xDB1066` 紧接着就调 broadphase（holder+0x4E0 的 vfunc +0x38，`0xDB1080`）；`0xDA7B09` / `0xE54462` / `0xE54965` 也置它。实机里搬移前就有 381–484 个 body 带它（日志 `w0oob`，静止的测试场），坦克 bflags 在 pre 就是 0x0410。清除点未找到（L）。
  - body 的扩展 AABB 布局（`0xE53A54..0xE53AD7`，H）：+0x60 / +0x64 / +0x68 是 max x / y / z，+0x6C 是 min z，+0x70 / +0x74 是 min x / y；+0x78 是形状指针（第一版探针把它的低半当浮点打出，10000 那次的 99094.88 即此，不是异常）。
  - **真正的出界**是「扩展 AABB 不在 +0x4F0 / +0x500 内」：`0xE53330` 对这种 body 照写 AABB 但**不**置 0x10，即 broadphase 不更新它的条目。之后的碰撞会怎样仍未知（L），所以**任何 body 都不能出界**的规则不变，探针改按 AABB 与边界比较计数（`w0out`）。
  - 坦克 bflags 在 0x0410 / 0x0638 间变、aabbi 在 (1,1,1) / (1,0,0) 间变，同时位置、离地高、vy 都不变：是 +0x58 其它位和 +0x5A..+0x5E 求解器量随休眠 / 激活变化（推测，L），不是异常。C 模式 RebuildBody 后 post0 的 0x0411、post1 时 `w0oob` 升到约 630、`w0or` 去掉 0x8000，是重建把 AABB 全标脏的结果（M）。
- **shiftWorld 会多搬一份的刚体（2026-12-22，汇编 + 实机日志，H）**：载具等 InstanceGroup（ragdoll+0x110）的代表刚体，本体停在原点，游戏每帧经 `0x109B80 → 0xDA08E0` 把各部件的**世界坐标**盒写进它的形状。shiftWorld 照样给本体加 offset，下一次写盒又带上新的世界坐标，于是每搬一次多算一份。
  - 证据：run2 的 1183 号刚体，坦克在 x = −4608 时它的盒在 −4608 − 2×36864 = −78336（`w0firstout`），出了盒子。
  - 影响（按代码推断，未实测）：搬移后子弹粗筛会漏掉这些部件。
  - 做法（`FindWorldBoxes` / `MoveWorldBoxes`，`src/streamworld_shift.cpp`）：shiftWorld 之后把本体放回原位，改为平移它的盒；从没写过的盒不动。日志 `boxes=` 是这类刚体的个数。
  - 离线：`tools/streamworld_shift_check.cpp`「a world-coordinate box moves by each shift once」；把用例里的搬移换成只有 shiftWorld 时它会红。

### 3.2 游戏侧要一起平移的（只在「高空航行」时搬）

| 对象 | 位置字段 | 置信度 |
|---|---|---|
| 场景对象树 | `g+0x448` 根对象数组（个数 `+0x458`），子对象在 `+0x48` / `+0x58`（递归 `0x1199BC0`）；矩阵 `+0x60..+0x9F`，位置 `+0x90`。由物理驱动的对象从 Havok 回读，其余要直接加 offset | H 结构 / M 字段 |
| 飞行中的弹体 | 子弹链表 `*(0x20B32F0)`（§7.2）：core `+0xB80` 位置（以及扫掠起点等同坐标系字段） | H 链表 / M 字段全集 |
| 相机 ×4 | `0x1195BE0(g,i)`；矩阵 `+0x220..+0x25F`（眼睛 `+0x250`），缓动目标 `+0x630` / `+0x640`，插值块 `+0x3B0` | M |
| 声音 | 监听者每帧由相机重算；正在播的单次声 `inst+0x40` | M |
| MoveAreaManager | `*(0x20B2998)−8`：`+0x10` / `+0x20` | H |
| 任务点 | `*(0x20B28A8)+0x10` | M |
| 地图件 | Preload_Fmex 的 chunk `L+0x100` 和 OBB（走 §1.3 的流程）；body 由 shiftWorld 带走 | H |
| 流式块 / 远景件 | 插件自己管，直接按新原点重摆 | H |
| 插件自己存的世界坐标 | 各模块的目标点、航线、标记（§8 的清单）：统一存 double 世界坐标，换局部时减原点 | 设计 |
| 特效、粒子、雾 / 阴影中心 | 没找到字段 | L |
| 导航网格 | 不能移 | H |

**可行性（M−）**
- 最小集合：两个世界 + 边界回中 + 对象树 + 弹体 + 4 台相机 + 地图件画面 + MoveArea + 任务点。
- 特效在搬移那一帧会错位，可以接受；或者在没有特效的那一帧再搬。
- 原版任务地图的件留在原坐标会离玩家越来越远，所以开始航行（飞出岛）时把它们休眠（§4.3），到达时再处理。

## 4. 运行中增 / 卸原版地图件（岛）（子代理核，已抽查 Map 原生和 `0x117F90` 的替换分支）

> 逐件增 / 卸物件（建筑、道路件、树、桥）的选路、slot 0 调用点 `0x11B65F`、两个按记录号的耦合点和实现清单见 [streamworld-objects-re.md](streamworld-objects-re.md)。

1. **`0x1169B0` 签名**（H）：
   - 参数：rcx 不用；rdx = 输出 `shared_ptr<Preload_*>*`；r8d = 记录号；r9 = mapb。三个栈参数依次是 mapo、`MapResource*`（MapMgr+0x28）、`MapMgr*`（依据 `0x111020` 转参、`0x11E50E`）。
   - `MapMgr+0x120[idx]` 是 make_shared 的 `shared_ptr<Preload_*>`，控制块 vtable `0x176A240` / `0x176A218`。
   - 第二遍 `0x11A3F0`：经 `0x111C50` / `0x111A70` / `0x111E30` 建 MapObject_*，再由 `0x1195A20` / `0x1197050` 注册；preload 的裸指针存在 MapObject+0x190（基类 ctor `0x125C80`）。
2. **loader**（H）：
   - MapMgr 单例在 `[0x20B2990]`。`0x118A10` 就是脚本原生 `void Map(const string&, const string&)`（`0x1B62A0`，已抽查它读 `[0x20B2990]`）。
   - `0x117F90`：同名图只交换 `+0x1A0` / `+0x1E8`；**不同名图先 `0x119290` 全清，再建新的 MapResource（0x6B8 字节）**（已抽查 `0x11806E`）。所以是**替换**，不是追加。
   - MAD 属于单个 MapResource；MapObject_Base 的 ctor 直接读全局 MapMgr+0x288，所以**不能另建第二个 loader**。
   - `0x114A40` 的每个任务是一条真线程 `MapMgr::WorkThread_MapPreLoad`（`0x3E5A0` CreateThread，优先级 −15），FieldRender 的 VB / IB 在这条线程上建（M）。
3. **卸载 / 休眠**（H，已抽查 `0x153EC0`）：
   - Preload_Fmex slot 1 `0x153EC0` = `0x1104E0`（umbra 注销）+ `jmp 0x17DF70`（havok_Body 移出世界）；slot 0 `0x153EB0` 重挂 body；
   - 渲染重新激活走 `0x10A230` + `0x10A5F0`，flags 近景 0x14 / 远景 0x1C；
   - MapObject_Base 的 dtor `0x126640` 调 slot 1 并把 `+0x190` 清零；退关时由 `0x119290` 全清；
   - 只卸一部分在原理上可行，但销毁 MapObject 的正规路径没核，还要防止和第二遍、工作线程竞争（M）。
   - slot 0 由谁调用没解（L）。
4. **结论**：「运行中追加一张图」不可行。可行的两条路：
   - **(I) 安装期合图 + 休眠**：所有岛的记录合进一张大 MAC，远处的岛用 slot 1 休眠、近了再用 slot 0 + 入队唤醒。代价是全部常驻内存，不同的岛各有自己的 FMB，TerrainShare 帮不上；粗估每个岛 1–3 GB（L）；
   - **(II) 到站切图**：飞到另一个任务点时由房主触发切任务或切图（带载入画面），离开岛时休眠当前岛的件。

   **建议第二步走 (II)，(I) 只做原型。** 「无缝」还是「到站有载入画面」是产品取向，要上拍板台。

## 5. 高度上限

- broadphase 是立方体：`0x17BE0E0` 四个分量都是 3000，插件补丁也写四个同值，所以 **Y 方向同样是 ±BigWorld**（H，子代理核）。
- MoveAreaManager `+0x40`（Y 硬上限）：构造时写 −1，之后在 `0x5A991D`、`0x5A9FE0`、`0x5AA0C0`、`0x5AA59A` 写成 10000（子代理核）。运行时直接改 `+0x40` 就行，夹紧时取 `min(+0x40, max.y+r)`。天花板 `+0x44`（默认 300）只有直升机族 slot 55 检查，喷气机已经绕开（docs/re/map-edge-re.md，H）。
- 物理里没找到高空击杀；唯一的硬限制是出界（§3.1）。所以：
  - **「到太空」= 竖直方向也要原点搬移**（offset 带 y），要和水平搬移共用同一套机制；
  - 100 km 高空还要把远景相机的远裁面从 20000 m 往外推（docs/re/view-distance-re.md §1），否则地面整个不画；
  - 高于某个高度（例如 12 km）时，所有流式块的 body 先休眠，避免它们被搬到界外。

## 6. 联机

- 地形 = f(种子, 数据版本, 世界坐标, 改动表)，各机各自生成，不传几何。`Height()` 必须逐位确定：只用整数哈希和 double 的加减乘，不用 transcendental，不用 FMA；同一份二进制同样输入，结果逐位相同。纯逻辑头里写一条离线自检，对比固定点上的哈希值。
- 块的分配规则见 §7.5（房主：并集；客人：自己看得到的 + 房主下发的关注点）。
- **必须房主发令的**（新通道注册进 `src/plugin_net.h` 的注册表，magic `SWLD`，按 plugin_net 的规则提升房间协议版本；不带此功能的成员由房主拒绝进房）：
  1. **原点搬移**：`Shift{epoch, dx, dy, dz (double), hostTick}`，可靠消息。各机在收到后的下一个安全点执行。之后所有带世界坐标的插件消息都附带 epoch，epoch 不一致的丢弃。EDF6Coop 自己同步的位姿不带 epoch，搬移那一帧会跳一下（M），要和 Coop 协议一起改。
  2. **地形改动**：走 TDIG（§7.1）。
  3. **岛的载入 / 切图**：本来就由房主驱动（`Map()` / 切任务）。
  4. **加入时的状态**：`joined` 里发 `{seed, dataVersion, epoch, origin}`，再由 TDIG 发整份改动表。
- **硬约束**：所有玩家共用一个物理窗口，玩家之间的距离不能超过窗口宽度减去余量。房主要强制拴绳（超出就不搬移，并在 HUD 提示）。这属于产品取舍，要上拍板台。

> 2026-12-22 实际做法见 §14：消息头带 `{run, epoch, 原点}`，旧 epoch 的支援消息换算、不丢；全房一个原点，盒子 ±65 km，拴绳上限约 127 km，不需要用户取舍。

## 7. 块不只跟玩家

用户 2026-12-14：「地形只保留玩家周围一圈 这个不会导致什么问题吧，比如我往远处轰炸不改变地形，这种问题要解决」。下面的规则已经定了，这一节把它写成可以实现的设计，并逐条核可行性。

### 7.1 地形 = 基础数据 + 改动记录

- **基础**：`Height(wx, wz)`（确定性程序噪声，§9.2）。
- **改动表**：稀疏表，键是世界块坐标 `(bx, bz)`（i32，1024 m 一格），值是这一格的有序事件列表。每个事件存 double 世界坐标的中心、半径、深度和形态位（沿用 `terraindig::Event` 的字段：opening / ridge / paving）。一个坑跨越块边界时，同一个事件登记进它覆盖到的每一格（最多 4 格），事件号全局唯一，不会重复挖。
- **模型沿用 terrain_destruct**：「坑 = f(地图数据, 事件序列)，房主给事件编号」（`src/terrain_destruct_net.h` 头注释，H）。差别只在键：TDIG v8 的事件按「放置件」（DESTRUCT instance）编号；流式世界改成按世界块坐标编号，坐标改成世界 double。这要求 **TDIG 升版本**（v9），room protocol 同步升。
- **块回收**：块离开时改动**留在表里**，不随块丢失；块在新位置生成时，先算基础高度，再按序重放这一格的事件，然后才发布。
- **远景件**：同样从「基础 + 改动」生成，按它的粗网格采样。坑比远景网格小（例如 20 m 坑，远景 312 m 一格）时，用格内的最低改动高度做保守下沉，不然远处轰炸看不出来。精确程度到实机看一次再调。
- **重放成本**：一格的事件列表要设上限（例如 4096 个）。超出就把这一格「压实」成一张高度差栅格（u16 增量，257²），同时保存「已压实到第几个事件」。压实结果由事件确定性得出，两端算出来逐位相同，所以联机不需要传栅格。
- **地图块内的体素**：terraindig 对原版地图件有体素柱和「移走的层」，流式块是纯高度场，没有体素，事件只改高度。洞穴、隧道这类开口（opening）在流式块上不支持；遇到时按普通凹坑处理，并在日志里写一行。

### 7.2 块跟「关注点」走

关注点就是「这里接下来可能要有碰撞地面」的世界坐标。每帧收集一次，每个点带一个半径和优先级：

| 关注点 | 来源 | 可行性 |
|---|---|---|
| 每个玩家 | 玩家对象位置 | H |
| 存活的敌人 / NPC | 敌人用 `VisitEnemiesOf(team, …)`（`src/heli.h:82`，H）；NPC 和载具用插件各模块自己的单位表（mapcmd.h 里列了能下令的单位） | H 敌人 / M 其余 |
| 载具 | 同上 | M |
| 飞行中的炮弹 / 炸弹 / 导弹的预测落点 | 子弹系统链表（见下） | H 枚举 / M 预测 |
| 支援呼叫目标点 | 插件自己的呼叫模块（airstrike、barrage、support_dispatch）里本来就存着目标坐标 | H（插件自己的数据） |
| 轰炸镜头 / M 地图镜头看的位置 | 镜头视线与 `Height` 的交点（插件自己算，不用地图射线） | M |

**弹体枚举（H，已有现成遍历）**
- 所有飞行中的弹体都挂在子弹系统链表上：`*(EDF+0x20B32F0)`，哨兵节点 `*(sys+8)`，节点是 `{next, prev, core@+0x10}`。批处理 `0x237CF0` 由 `0x704EB0` 在游戏线程上调用，读的就是这张表（本人核 `0x704ECA..0x704ED4`：`rcx = [0x20B32F0]`）。
- core 字段：位置 `+0xB80`、速度 `+0xB90`、加速度 `+0xBA0`、已存活帧数 `+0xAF8`；弹对象 = core − 0x140，vtable 用来区分弹种：SolidBullet01 `0x17A3F78`、SolidExp `0x17A4498`、Grenade `0x17A17E0` / `0x17A16E8`、Rocket `0x17A38E8` / `0x17A39A8`、Bomb `0x17A47D0`、Missile `0x17A1C10`。
- **现成代码**：`src/blastsound.cpp:207-235`（`kBulletSystem`、`kSystemSentinel`、`kCorePos/Vel/Acc/Age`、`KindOf`，每帧最多 4096 个）和 `src/gpufx/gpufx.cpp:1968`。blastsound 已经在做「下落弹预计落在耳朵附近」的预测。流式世界把这段遍历抽成共享的 `bullet_list.h`，不再拷第三份。

**落点预测**
- 非制导弹（实弹 / 榴弹 / 炸弹 / 火箭）：用 `p + v·t + ½·a·t²` 往前推，每步和 `SurfaceY(x, z)`（基础 + 改动）比较，找第一次落到地面以下的 t，二分细化。步长 0.1 s，最多推 30 s。这是纯函数，放进 `streamworld_logic.h`。
- 制导导弹（MissileBullet01）：轨迹不是抛物线。用「当前位置」和「速度方向往前推 `speed × 剩余寿命` 的线段与地面的交点」两点都作为关注点（M）。目标字段在 core 里的偏移没有核（L）。
- **`0x542860` 之前拿不到落点**：范围伤害 `0x542860` 的 rcx 是 `core+0x730` 的 GDI，`+0x30` 是爆炸中心（`src/terrain_destruct.cpp:2`、docs/re/damage-stats-re.md §20，H）。但它被调用时已经在爆炸，落点只能在这里**确认**，不能**预测**。所以预测完全靠上面的链表外推。`0x542860` 继续作为挖坑入口（terrain_destruct 已经钩着它），流式世界在它后面把事件记进 §7.1 的表。
- **约束：落点下方在爆炸前要有碰撞块。** 子弹对地面的检测是批处理第 1 步里的地图射线（`0x233BD0` 内部，层 22，`0x11A7EE0`，docs/re/bullet-pass-re.md §2，H）。落点下方没有块，弹就会穿过去，一直掉到寿命结束。调度规则：
  - 按「预计命中时刻 − 现在」从小到大排进发布队列；
  - 生成 + 发布一块的耗时（后台生成 + 每帧 2 ms 预算）记为 `Tpub`，按实测定，初值 0.5 s。
  - 不变量：`ETA ≥ Tpub` 的弹体，命中前它的落点块一定是 Live。离线检查用随机弹道验证。
  - `ETA < Tpub` 而落点又不在现有块里，意味着弹以超过 2 km/s 的速度在 0.5 s 内飞出了 1.5 km 的环。原版武器做不到这一点。万一出现，就记一行 `STREAMWORLD late round` 并计数，不加特殊分支。E0 测试判这个计数为 0。

### 7.3 回收与休眠

> 休眠一条已被 §14.4 取代：盒子放宽后没有单位会到窗口外，不删、不重建。

- **有活物的块不回收**：块内有玩家、存活单位，或某个关注点落在块内，就钉住。
- **预算**：块池 K_total（初值 40）。每帧的需求 = 所有关注点半径覆盖到的块。超出预算时：
  1. 先收「无人块」：没有被钉住、离所有关注点最远的块；
  2. 还不够：把**离玩家最远的一群单位**（按块聚成一组）整体休眠，释放它们钉住的块。
- **原版有没有逐对象的休眠 / 停更开关：没有（M）。** 核过的：
  - 对象树更新 `0x1199BC0` 跳过 `+0x18` 的 bit 4 置位的节点（连同子树，H）。但写这个位的只有 `0x118A273`，它在删除函数 `0x118A1B0` 里，插件已经把它当 Delete 用（`src/airstrike.cpp:74`）。也没有任何地方清这个位（另一处 `0xDE629E` 属于 Havok 侧的另一种结构），所以它是**「已删除」位，不是停更位**（H 读法）。
  - `0x1196FC0(system, 位, 开/关)` 是全局暂停（`system+0xCD8`，docs/re/hud-re.md §10.1），停的是整个场景，不能挑对象。
  - Havok 有 FROZEN 运动类型（docs/re/gravity-re.md:231），只冻结物理，不停 AI 和对象更新。
- **所以休眠要自己做**，建议「存档 + 删除 + 重建」，不做「停更」：
  - 存：类型（SGO 名）、double 世界位置、朝向、血量、阵营、AI 状态里能读出来的那几项（目标、路线进度），以及插件自己对这个单位的附加状态；
  - 删：`0x118A1B0`，和原版删除同一条路；
  - 重建：块回到关注范围时，用插件已有的生成路径（`debug_spawn.cpp` / `support_spawn.cpp` 用的那条），然后写回血量和位置。
  - 理由：停更要钩每一类单位的 update 槽（vtable slot 5，`+0x28`），而且 Havok body 还挂在世界里（会出界），代价比存档 + 重建大。
  - 缺点：任务脚本持有的句柄会失效。所以**脚本单位不休眠**，只休眠插件自己生成的单位和流式世界自己的单位。原版任务岛上的敌人留在岛的物理窗口里，不参与流式。
  - 联机：休眠和唤醒只由房主做，客人只收结果（单位消失 / 出现走原有的同步）。

### 7.4 物理窗口之外的爆炸

物理窗口小（阻断 1），远处轰炸的落点可能在窗口外。规则：

1. **窗口外不允许存在活的物理对象**：单位在越出窗口前休眠（§7.3），流式块的 body 在越界前回停车位。理由：出界 body 的 AABB 照写但 broadphase 不更新（`0xE53330` 不置 `body+0x58|0x10`），之后的碰撞会怎样未知（§3.1）。
2. **窗口外不建碰撞块**。
3. **弹体飞出窗口**：在它越出窗口之前（链表遍历里判断），由插件接管：
   - 按 §7.2 的外推，用 `SurfaceY`（基础 + 改动）算出落点和落地时刻；
   - 删掉这发弹（和 airstrike 删弹同一条路 `0x118A1B0`），记一条待爆炸 `{世界落点, 落地时刻, 弹种半径 / 爆炸半径（core 里 blastsound 读的那两项）}`；
   - 到时刻由房主把它变成地形改动事件（TDIG），所有机器记进改动表。窗口外没有活物，所以不结算伤害。
   - 远景件按改动表重建，玩家能看到远处地形变了。爆炸的视觉（远处的火光和烟）用插件自己的 gpufx 发一次即可，第一步可以不做。
   - 已实现（远景件重建和火光除外），见 §11.14；深度取弹的伤害和破坏标志（GDI），与窗口内爆炸同一个 `CentreDepth`。
4. **单人和联机一致**：单人时自己就是房主。
5. 窗口内的爆炸照旧走原版 `0x542860`，terrain_destruct 记事件。

### 7.5 联机的块分配

- **房主**：保留所有玩家块圈的并集，加上它模拟的单位脚下的块和全部关注点（房主有全部弹体）。
- **客人**：保留自己的块圈，加上房主通过 `SWLD` 下发的关注点（主要是自己看得到的远处落点）。客人看得到的弹体自己也会外推（链表里有远端玩家弹体的副本，blastsound.cpp:207 注释），但只用来提前建块，不判断落点、不记事件。
- 改动事件只由房主产生，走 TDIG v10；后进房的客人在 `joined` 时收整份改动表（每格「事件或压实栅格，取字节少的」，和 TDIG v8 的 Joined 规则相同）。
- 超预算时的休眠只由房主做。

## 8. 依赖全图的功能核对表

| 功能 | 现在怎么取地面 / 位置 | 流式地形下要怎么改 |
|---|---|---|
| 寻路（原版） | hkai 导航网格每张图一份，安装期烘好；hkai 对象挂在 `[0x20B2AB8]`（子代理核 M；插件 `src/terrain_props.cpp:46` 也用这个全局和 `0xEC160` 登记被毁物件，说明这是 AI 世界的一部分）；士兵用 `h+0x850` 的 ai::Character，`0xE7C80` 每帧步进（`src/npc_navmesh.cpp`）；没路时直线走 `0xE5B50` | （2026-12-22：真实地点的中央 ±2048 m 已有导航网格，见 §12.5；以下是当时的判断）流式块上没有导航网格。第一步只有飞行器，不受影响。地面单位以后要用插件自己的栅格寻路（`src/ground_navigation.cpp` + `src/nav_changes.h` 已经有稀疏 XZ 覆盖层），在 `SurfaceY` 上算可走性 |
| 雷达 | `0x82B4D0` 只读单位 `+0x90`（H） | 读的是局部坐标，原点搬移后自然一致；不用改。量程外的休眠单位不会显示，这和原版「看不到就不画」一致 |
| 炮兵 / 空袭落点的地面高度 | 插件模块用地图射线（见下方清单），落点取射线命中 | 改成先查 `SurfaceY`（基础 + 改动），只有在需要碰到建筑 / 物件时再打地图射线。窗口外的目标只能用 `SurfaceY` |
| `src/playarea.cpp` 边界测量 | 任务开始 5 s 后从 MoveArea 中心向四个方向打竖直地图射线（±3000），测出「有地面的范围」 | 流式世界没有边界，这个模块在流式任务里不运行（流式任务的 MoveArea 由流式世界按窗口设置） |
| 支援空投落点 | `support_dispatch.cpp` / `support_arrival.cpp`：地图射线找落地高度；空投时逐帧写车体速度 | 落点改成 `SurfaceY`；落点作为关注点（§7.2）登记，保证落地前那块是 Live |
| 敌人出生点 | 原版任务脚本按 MAC 里的点 / 路线生成，高度写在数据里 | 只在原版岛上有。流式世界生成的单位由插件按 `SurfaceY` 放 |
| 小地图 / M 地图 | 原版雷达同上；插件 `map.cpp` / `mapcmd.cpp` 的指针拾取和地图镜头用地图射线；`worldmap.cpp` 是任务选择界面，不涉及实时地形 | 指针拾取改成先与 `SurfaceY` 求交，再在窗口内补一次地图射线；地图镜头看的位置登记为关注点 |

**插件里「向地图射线取地面高度」的调用清单**（`grep` 自 `MapFixedRay / MapGroundNear / MapGroundRay / MapRay / SeaAt` 和直接地址 `0x11A7EE0` / `0x208860`；没有逐个读）：

- 经 `heli.h` 的封装（60 个文件）：airstrike、andryusha、ant_burrow、aura、barga_aim、bigworld、body506、combined_arms、command_net、continuous_laser、crew、debug_spawn、dreadnought(+turrets.inc)、drill、emc、enemy_control、enemy_control_target、firstperson、floatgun、gpufx/gpufx、gpufx/gpufx_air、gravity、ground、ground_navigation、heli、impact、jet、jet_bay、jet_combat、jet_flight、jet_sortie、launcher、map、mapcmd、mushroom_spores、npcai、playarea、playerjet(+board.inc、crew.inc)、plume_heat、proteus(+visual.inc)、rounds、runeblade_melee、runeblade_proj、sazabi_arms.inc、sazabi_camera.inc、seat_turret、sight_contacts、subcarrier、support_arrival、support_dispatch、terrain_destruct、turretaim、turretcam、viewdiag、warn、zw_hover、zw_ringgun。
- 直接用地址的：edf41_hitlayer.h、edf41classes.cpp/.h、edf41deiroi.cpp、havok_mt.cpp、heli.cpp、object_update_mt_logic.h、splitmissile.cpp。

**规则**：窗口内的块和原版地图一样有碰撞，这些调用在窗口内**不用改**（射线 = `SurfaceY` 是 §9.6 的判定之一）。需要改的只有两类：(1) 目标点可能在窗口外的（炮兵、空袭、支援、地图拾取、远程瞄准）；(2) 在流式任务里没有意义的（playarea）。第一步统一给 `heli.h` 加一个 `GroundAt(double wx, double wz)`：流式任务里返回 `SurfaceY`，其他任务照旧打射线。第 (1) 类的调用点逐个换成它，在第二步做。

## 9. 第一步实现清单（按顺序）

### 9.1 第 0 步：原地反复 shiftWorld 探针（先于一切）

目的：在写块的生成和回收之前，先确定 §0.2 / §3.1 的两个未知（搬移后能不能回中、int-space 有没有跟着更新），以及它和 §0.4 掉穿地面的关系。

**已实现（2026-12-14，以此为准，下面的原计划只作背景）**：
- 代码 `src/streamworld_shift.cpp`（纯逻辑 `src/streamworld_shift_logic.h`，离线 `tools/streamworld_shift_check.cpp`）。无 ini、无热键：只有 autopilot 的 `--cmd "probe swshift mode=ABC d=2000 n=6 [wait=10]"` 经导出 `EDF6VehicleCrew_StreamWorldShiftV1` 排队，模块 tick（`TP::kAfterHudPublish`）平时只读一个原子量。单人 + 测试场（`RangePlaceOn`）才跑。
- 模式：A = pingpong（边界随 shiftWorld 走）；B = recentre（搬完把两个世界的 +0x4F0 / +0x500 写回搬前值）；C = B + 对两个世界全部非静态 body 调写接口 slot 47 `0xE4F1D0` 清碰撞缓存。原计划的 `recentre-isu` 取消：§3.1 已核明 +0x540 是 solverInfo，没有量化工具可重建，碰撞缓存是唯一按旧坐标生成的状态。**三种模式都带游戏侧一起平移**（委托方要求，覆盖下面「游戏侧对象不动」）。
- 游戏侧实际平移：update 列表（`g+0x448`）里能 RTTI 转成 GameObject 的对象 +0x90；4 台相机眼睛 +0x250，CharacterGhostCamera 另加 +0x630 / +0x640；MoveArea 用 `0x5AA5C0` 平移中心。**跳过并在日志记 `SWSHIFT skip`**：任务点、地图件渲染 chunk / umbra 盒、飞行中弹体、声音 / 粒子 / 雾、导航网格、相机 +0x3B0、列表对象的子对象。
- 签名：`0xDAF740` / `0xE84BD0` / `0xE4F1D0` / `0x5AA5C0` 开头字节，以及 vtable `0x18BC740` 的 slot 76 / 47 指向；holder 的 +0x18 / +0x20 vtable。不符就记一行，不运行。
- 日志：每次搬移记一行 `SWSHIFT tag=shift`（off、us / us_havok / us_game / us_rebuild、各世界 before / after / final 边界、平移计数），以及 `pre` / `post0` / `post1` / `post60`（1 s）/ `post600`（wait 结束）各一行 `SWSHIFT tag=...`（tank / player / cam 坐标和 `_h` 离地高、坦克 body 的 vy / bflags / aabbi / `aabb=(min..max)`、各世界边界、`w%dlive` 活 body 数、`w%dout` 出界数（扩展 AABB 不在边界内）与第一个出界的 `w%dfirstout`、`w%df10` 带 0x10 脏标记的个数（只记不判）、+0x58 按位或、+0x540 起 0x40 字节）。第一版（实机第一轮用的）记的是 `w0oob`（0x10 计数，误当越界）和 `aabbf`（原始浮点 0/1/2/4/5/6，末项是形状指针）。
- 一条命令实测：`python tests/autopilot/streamworld_shift_run.py`（当时 BigWorld 3000、10000 各开一次；测试场改成流式后固定 ±65636，别的尺寸要用 `--mission` 换非流式地图；因为 BigWorld 只在插件加载时读），只把本次启动追加的日志行存进 `build/streamworld_shift_<world>.log` 并分析这份；分析 `tests/autopilot/streamworld_shift_analyze.py`，单测 `tests/streamworld_shift_analyze_test.py`（夹具是第一轮两份实机日志的 SWSHIFT 行，`tests/data/streamworld_shift/`）。
  - 第一轮脚本报「no SWSHIFT run」的原因：它在 `allforces_launch.unmount` **之后**用 `drive.crew_rows` 读 `<game>/Mods/Plugins/EDF6VehicleCrew.log`，那时 `Mods` 已换回玩家自己的目录，日志不是这次的；`until_ended` 也读整份日志，上一次启动留下的 `SWSHIFT done` 会让它提前结束。现在挂载期间记下日志起始字节，只读之后追加的行。

**第一轮实机结果（2026-12-14，测试场、坦克停在出生点旁、d=2000、n=6、wait=10 s；按改正后的判据重判，日志只有坦克 AABB 可判出界）**：

| BigWorld | 模式 | 离地高变化 | 往返误差 | post600 vy | 坦克 AABB 出界 | p99 |
|---|---|---|---|---|---|---|
| 3000 | A / B / C | 0.000 m | 0.000 m（A） | 0 | 否 | 125 / 112 / 247 µs |
| 10000 | A / B / C | 0.000 m | 0.000 m（A） | 0 | 否 | 140 / 126 / 322 µs |

- 六组全 PASS；B / C 搬完后 w0 边界回到以原点为中心。
- **坦克判据更正（2026-12-22，第四轮实机，数据见 §14.9）**：空坦克在原版里就会原地打转，「往返误差 ≤ 1 cm」「|vy| ≤ 0.05 m/s」量到的是它自己的打转，不是搬移。现在（`tests/autopilot/streamworld_shift_analyze.py`）：
  - 三种模式的每次搬移：post0 / post1 减去 pre 必须等于搬移量，差 ≤ 1 cm（实测最大 2.2 mm）。搬错 2 cm 就红。
  - A 的往返：比坦克包围盒中心（不随打转走），差 ≤ min(0.4, 0.1 + 0.002 × 秒) m（实测 60 s 后 0.067–0.083 m）。搬错 0.5 m 仍红。
  - |vy| ≤ 0.2 m/s（实测原版晃动最大 0.143，我们的功能全关时 0.136）。
- 验收只跑 A、B（`mode=AB`）：B 就是正式做法；C 多做的清缓存正式代码里没有，只有 B 变红时才手动跑 C 对比。
- **正式做法定 B（recentre，M）**：B 与 C 的物理结果一样，C 多出 RebuildBody 的耗时（p99 约 2–2.5 倍）并把约 200 个额外 body 标脏。没有证据表明碰撞缓存需要重建；只有下一轮在「搬移瞬间有接触 / 在运动」的场景里 B 出现穿透或弹跳、C 没有，才改用 C。
- **与 2026-10-04「±10000 停着的载具掉穿」的对比（不下结论）**：这次在 BigWorld=10000 下坦克停 3.5 分钟没有下沉，但坦克在原点附近（约 (−232, 1.4, 225)，搬移后最远到 +2000），body 坐标从没接近 ±10000；当年掉的其实是测试场出生点旁那架空的玩家喷气机（提交 79bcaca9：y 1 → −188 → −749），不在外缘；本段原先写的「停在 z ≈ −9390」不对，见 §14.1。其它差别：空测试场 vs 任务地图、无驾驶员 / AI、只停 3.5 分钟、车型不同、插件和游戏版本已变。所以这次只说明「BigWorld=10000 本身」不会让原点附近的静止载具下沉，**没有**排除「坐标大 → 精度 / 边界附近」这个解释，§10 第 1 条仍开。
- **探针跳过项在正式运行时怎么补**：
  - 渲染块 / umbra：只有流式块与原版地图件需要。正式运行时搬移时按 §1.3 逐块写 `L+0x100`、重算 OBB、调 `0x11B30C0`，费用随块数线性。需要下一轮探针：测一帧内重写全部块的耗时，以及搬移帧是否有一帧错位 / 剔除闪烁（截图量化）。
  - 飞行中弹体：遍历 `0x20B32F0` 链表平移 core 的位置（以及上一帧位置 / 起点，字段待核，M）。需要下一轮探针：搬移时场上有连射中的子弹 / 导弹，比较搬移前后轨迹是否连续、命中是否正常。
  - 粒子与音源：字段未找到（L）。正式做法优先「搬移只在高空航行时做」（§3.2），把影响降到可接受的一帧错位；下一轮探针截图看粒子是否跳位，必要时再逆向发射器位置字段。
  - 任务点 `*(0x20B28A8)+0x10`（M）：下一轮在有任务点的地图（不是空测试场）搬移，看 HUD 标记和到达判定是否跟上。
  - 相机 +0x3B0 插值块（M）：这次只移了眼睛 +0x250 和 ghost 相机 +0x630 / +0x640，第一轮没有发现镜头跳（未截图）。下一轮截搬移前后各两帧量化镜头位置，不跳就不补。
- **下一轮探针要测**（攒进下一次开游戏的同一批）：新字段 `w0out` 全程为 0（全部 body，不只坦克）；坦克放到 ±9000 附近停 5 分钟，不搬与搬回中各一次（直接对应 §10 第 1 条）；搬移瞬间坦克在开动 / 有接触时 B 与 C 的对比；上一条列的弹体、渲染块、任务点、相机项。

- **触发**：`tests/autopilot/drive.py --cmd "probe shiftworld <mode> <D> <N>"`，同时支持 ini `StreamWorldShiftProbe=<mode>,<D>,<N>`。探针只在测试场任务、单人时启用，代码放在 `src/streamworld_shift.cpp`（插件内，ini 开关），autopilot 只负责发命令。
- **场景**：测试场 `range:N`。插件在出生点旁 20 m 处生成一辆坦克（停着，不加油门），玩家站在原地。等 5 s 让物体落稳。
- **mode**：
  - `pingpong`：每 2 s 搬一次，+D 和 −D 交替，共 N 次（净位移 0）。游戏侧对象不动，只看 Havok 能否来回。
  - `recentre`：搬 +D 后立即把 `+0x4F0` / `+0x500` 写回原来的 ±B，再等 10 s；然后搬 −D，同样写回。重复 N 次。
  - `recentre-isu`：同 recentre；如果 recentre 失败，就额外按构造路径（`0xDA2095` 附近的初始化调用）重建 `world+0x540`。这一模式要等 recentre 的结果出来才实现。
  - 每种 mode 在 BigWorld = 默认值（3000）和 10000 下各跑一次，同一局里用 `--cycle` 切换。
- **每次搬移前后各记一行，之后 1 帧、60 帧、600 帧再各记一行**：
  ```
  SWSHIFT <tag> k=<i> world=<0|1> bmin=(x,y,z) bmax=(x,y,z) isu=<world+0x540 起 0x40 字节 hex>
          tank=(x,y,z) vy=<f> aabbf=(minx..maxz) aabbi=(<body+0x5A..0x5F 六个 u16>) bflags=0x<body+0x58>
          ground=<坦克正下方地图射线命中 y 或 none> mapbody_flags_or=0x<所有地图 body +0x58 的按位或>
  ```
  `<tag>` 取 `pre` / `post0` / `post1` / `post60` / `post600`。另外每次记一行 `SWSHIFT cost us=<两个世界 shiftWorld 的耗时>`。
- **判定**（`tests/autopilot/streamworld_analyze.py shift`，退出码给结果）：
  1. 没有 body 出界（原计划写的 `bflags & 0x10 == 0` 是错的，见 §3.1 更正；现在是 `w0out` / `w1out` 为 0、坦克 AABB 在边界内）。
  2. `pingpong`：N 次之后，坦克位置与第一次 `pre` 的差 ≤ 1 cm；每次 `post600` 的 `vy` 绝对值 ≤ 0.05 m/s；`tank.y − ground` 与 `pre` 的差 ≤ 5 cm。
  3. `recentre`：每次 `post600` 满足 `tank.y − ground` 与 `pre` 的差 ≤ 5 cm（没有掉穿、没有浮起来）；`ground` 不为 none（在搬移后的坐标上射线还能打到地面）。
  4. `isu`：记录它在 `post0` 是否变化。如果边界写回后 `isu` 不变、而 `aabbi` 与「按新边界量化 `aabbf`」不一致，就判 int-space 没跟上，`recentre` 判红，进 `recentre-isu`。量化公式要从 `0xE53330` 读出来，写进分析脚本（这是第 0 步自己的逆向任务）。
  5. `cost`：p99 ≤ 4 ms。
  6. 两个 BigWorld 值都要跑：如果 10000 下 `pingpong` 也掉穿，说明 §0.4 和搬移无关，阻断 1 就要独立根因。
- **产物**：一份结论写回本文件 §3.1，决定原点搬移走 `recentre` 还是 `recentre-isu`，或者放弃 shiftWorld、改成插件自己逐个 body SetPosition（最后这条代价最大，只在前两者都红时考虑）。

### 9.2 第 1 步：纯逻辑 + 离线检查

| 文件 | 内容 |
|---|---|
| `src/streamworld_logic.h` | 无 Windows 依赖：`double Height(double wx,double wz)`（种子化的值噪声 / fBm，整数哈希）；`SurfaceY`（与渲染、高度场同折向的分段线性，含改动表重放）；改动表（键 = 块坐标，事件序列，压实）；关注点收集后的块需求和钉住；回收和预算（§7.3 的顺序）；弹道外推求落点（§7.2）；原点搬移判定和 epoch / offset 的累计（double） |
| bullet_list.h（设计，未建） | 从 blastsound / gpufx 抽出的子弹链表遍历（只读），三处共用 |
| `tools/streamworld_check.cpp` | ctest 离线检查：`Height` 确定性哈希、`SurfaceY` 与高度场量化一致（误差 ≤ heightScale/2）、事件重放的顺序无关性（同一组事件在不同块回收顺序下结果逐位相同）、压实前后一致、预算和钉住规则、外推落点和逐步积分一致、`ETA ≥ Tpub` 不变量、OBB 不越界 / 无 NaN |

### 9.3 第 2 步：安装侧数据

| 文件 | 内容 |
|---|---|
| streamworld_data.py（设计名，实际是 `pylib/streamworld.py`） | 块和远景件的生成函数（纯函数，工具和测试共用） |
| make_streamworld.py（已删） | 生成 K 个块的 FMB（复用 `fmb_build`）、MAD（复用 `hkheightfield` + `map_underlay` 的写法，只有高度场）、远景件；用 `pylib/bigmap.py` 往测试场 MAC 追加 K+1 条摆放记录；写 ini 开关。接入 `installer.py` 的地图安装步骤 |
| streamworld_data_test.py（设计名） | 安装数据往返：叶块顶点数、MAD 高度场 `verify` 无问题、摆放记录数 |

### 9.4 第 3 步：运行时（块生成 / 回收，不搬移）

- `src/streamworld.h/.cpp`：
  - 找块：按名字认 Preload_Fmex，钩 `0x153EB0` attach 和 slot 2 dtor，和 bigworld、fieldshare、terraindig 用同一个链；
  - 每帧流程（§9.7）；Havok 写入；几何发布；
  - 地址：`0x11B1A00`（或 `0xE51040(world+0x18, id, const double4*, 0)`）、`0xE4F1D0`、`0xE3C530`；高度场字段照 terraindig（storage `+0x18`、resX `+0x3C`、resZ `+0x40`、scale `+0x44`、offset `+0x48`，vtable `0x18BBB00`）；chunk 数组 FieldRender+8（个数 +0x18）；`L+0x100` / `L+0xB0`（`CopyChunk` 公式，常量 `0x1765B90`）；`0x11B2870` / `0x11B30C0`；VB `0x115F970`、IB `0x115FDC0`；MoveArea `0x5AA5C0`、`+0x40`。
- `src/module_table.h`：安装排在 terraindig 之后；`RP::kMissionState` → Reset；`TP::kAfterHudPublish` → Tick；场景结束加进 `src/mission.cpp` 的 `ReleaseGroupHook`，排在 `TerrainDestructSceneOver` 之前。
- 数据结构：
  ```
  struct Block { Fmex* piece; u32 bodyId; HfShape* field; Chunk* leaves[64]; i32 bx, bz; u32 gen; u32 editsApplied; State st; };
  // State: Parked / Building（后台在算几何）/ Ready（待发布）/ Live
  struct World { double ox, oy, oz; u32 epoch; Block blocks[K_total]; FarPiece far; EditTable edits; FocusSet focus; };
  ```
- 验证：§9.6 的 E0。

### 9.5 第 4–7 步

4. **改动表接线**：terrain_destruct 的事件改成世界块坐标键（TDIG v9）；块再生成时重放；远景件按「基础 + 改动」重建。
5. **关注点**：弹体链表外推、单位、呼叫、镜头；预算和钉住；§7.4 的窗口外弹体接管。
6. **原点搬移运行时**（依据 §9.1 的结论）+ §3.2 的游戏侧清单 + `SWLD` 通道。验证：E1。
7. **单位休眠**（§7.3）：不做了，理由见 §14.4。联机（§7.5）已做。

第 6 步已实现，见 §14（未实机）。

### 9.6 全自动实机验证

- **E0（不搬移）**：BigWorld 保持在已知安全的值。`drive.py` 进测试场 `range:N`，加 `--cmd "probe streamworld racetrack 50000"`：插件生成玩家喷气机，用固定高度 150 m、400 m/s 的航线绕一个 8 km × 2 km 的跑道连飞 50 km（不需要原点搬移）。航线中段对 3 km 外的地面投 10 枚炸弹（插件生成，ETA 10 s 左右），检验关注点和改动表。
- **E1（搬移）**：`--cmd "probe streamworld straight 50000"`，朝 +x 直飞 50 km，每 4 km 搬移一次。只有 E1 能满足「朝一个方向连飞 50 km」的要求。E1 依赖 §9.1 的结论。
- **采样**：探针每 100 ms 记一行 `SWPROBE t x y z(double世界) ray_y height_y surf_y vy blocks_live pinned late_rounds epoch frame_ms`。
  - `ray_y`：用地图射线 `0x11A7EE0`（MapFixedRay）从玩家正上方 +500 m 打到 −1000 m；
  - `height_y = Height(x, z)`，`surf_y = SurfaceY(x, z)`（含改动）。
  - 炸弹落地时额外记一行 `SWBOMB t x z ray_y_before ray_y_after event_id`；飞回同一位置（跑道下一圈）时记 `SWREVISIT x z ray_y surf_y`。
- **判定**（`streamworld_analyze.py`，退出码给结果）：
  1. 脚下一直有地面：每个样点 `ray_y` 都有命中（0 个缺失）。
  2. 射线高度 = 函数值：`|ray_y − surf_y| ≤ heightScale/2 + 1 cm`；`|surf_y − height_y|` 在没有改动的地方落在网格插值误差界内（逻辑头给出界）。
  3. 无穿地：最后加一段 30 s 低空掠地（离地 5 m），再落地停 10 s：`y − surf_y ≥ −0.1 m` 全程成立；停机的 10 s 里 y 抖动不超过 5 cm。
  4. 块环始终完整：玩家所在块和周围 5×5 都是 Live；日志里没有 `STREAMWORLD refused` 或 umbra 越界（同时开 `--cmd "probe umbra"`）。
  5. 远处轰炸：每枚炸弹都有 `SWBOMB`，`ray_y_after < ray_y_before`；`SWREVISIT` 处 `|ray_y − surf_y|` 满足第 2 条，并且 `surf_y` 低于 `Height`（坑在块回收、重建之后还在）；`late_rounds == 0`。
  6. 帧时间：发布帧的 p99 ≤ 平时 + 4 ms。
- 一次启动用多条 `--cmd` 跑完 §9.1 的探针、E0（之后的 E1）。实机由父会话排进 `gamequeue` 统一跑。

### 9.7 每帧（游戏线程，物理步之外）

1. 读玩家的局部位置，加原点得到 double 世界坐标；收集关注点（§7.2）。
2. 由关注点和预算求目标块集合，和当前块比较：要回收的块标成 Building，交给后台线程按新块坐标算「基础 + 改动」→ 顶点 / 法线 / 高度场 u16。
3. 发布 Ready 的块，每帧有预算（照 terraindig 的 2 ms），按 ETA 排序。顺序：
   - 写 u16 storage → `updateRegion` 全块 → `SetPosition` 新位置 → `0xE4F1D0`；
   - 物理结果在模拟步生效。地块的模型盒、世界矩阵、遮挡盒和几何先存在每片叶子自己的记录里，同一帧多次变化只保留最后的状态。
   - 主循环在 `0x11A305A` 等待渲染队列完成，随后在 `0x11A3066` 调用 `0x119FB40`。`src/frame_seam.cpp` 在后一个调用点沿用已有钩子链。游戏线程先写回这组字段，再用新的遮挡盒更新 Umbra。接不上调用链时，仅在有变化的情况下退出地块锁，单独等待渲染栅栏后再发布。
   只把下一帧近景看不到的块拿来发布（关注点块例外：它们按 ETA 发布，与可见性无关）。
4. 远景件按 1024 m 对齐，或改动表有新事件时，同样发布。
5. 判断要不要搬移（只在航行模式；联机时只有房主判断并发令）。

### 9.8 生命周期

- **载入**：块随测试场地图建好，停在停车位，什么都不做。
- **`RP::kMissionState`（任务开始）**：确认是流式世界任务（测试场 + ini 开关）；原点归零；改动表清空（每局重开，和 terraindig 的 run 一致）；按玩家出生点摆环（载入画面期间同步算完）。
- **Tick**：§9.7。
- **场景结束**（`ReleaseGroupHook` 里，在 group 2 的形状释放前）：
  - 等后台线程空闲；
  - 每块的高度场 storage 写回平地、body 回停车位（retry 会复用同一份 shape，和 terraindig 同理）；
  - 有待恢复的地形时，游戏线程先在锁外等待渲染栅栏，再把叶块的 `L+0xF8` 指回原来那份几何。重开任务也先等栅栏，确保重新解析时看到完整的停车状态。
- **块被析构**（slot 2）时，加载线程必须在原版记录失效前撤下插件指针并取消排队的写入。即使这一帧已经请求恢复原状，原记录仍可能指向旧几何，不能只删掉待处理的记录。Havok 的收尾仍由游戏线程执行。

**几何回收**由 `src/render_landing.h` 管理。同一帧可能运行零至三个模拟步。旧几何在换下前单独保留，不能按请求变更的步号回收。完成帧末发布后才开始计算 `kRetireFrames` 的三个逻辑步。退出或重开任务时，流式块只有在栅栏已完成且原指针已恢复后才会立即清空回收队列。非流式地面沿用每步清理。物件 Preload 另有退出剔除的过程，见 `docs/re/streamworld-objects-re.md` §3.4。

**非流式地面炸坑**复用同一发布时机。楼板记录的索引数量和几何成对切换，多次重绘同一叶子会合并顶点范围，在发布时用当时的世界矩阵扩大剔除盒。碰撞更新和联机事件仍在模拟步处理。调试日志 `TERRAINDIG frame seam` 区分提交请求、实际切换的叶子与楼板以及恢复原状的记录。

### 9.9 第 3 步的实现（`src/streamworld.cpp`，2026-12-14，未实机）

实现时补的结论（地址都是 EDF.dll RVA，汇编核过的标「核」）：

- **Preload_Fmex 的 body**：`Fmex+0x1240` 是内嵌的 havok_Body 对象。第一个 info 内嵌在 `+0x18`，它的 body 在 `+0x98`（11.4 更正）；额外的 info 放在 `+0xA8`，那是 MSVC `std::list` 的哨兵指针，`+0xB0` 是个数；节点 `+0` next、`+8` prev、`+0x10` 起是条目，条目 `+0x80` 是 `Body*`（shared_ptr 的对象指针）。游戏 Body `+0xF0` 是 Havok id，`+0x100` 的 `+0x58` 是它所在 world 的 holder（`0x11B1A00` 自己就这么读）。
- **`0x11B2870`（umbra 已注册）**＝ `*(L+0x30+0x10) != 0`（核）。未注册时只写 `L+0xB0`，注册时会读它；已注册才调 `0x11B30C0`。
- **`body+0x60` 不是可靠的 float AABB**：它和 `+0x78` 的 shape 指针重叠，不能拿来判 body 的范围。
- **只平移时 OBB 的增量**：`ObbOf` 的第 4 行是「中心经矩阵 + w × 平移」，平移 `d` 时 `obb[12+i] += k[i] * d[i]`（`k = *(EDF+0x1765B90)`）。
- **弹体链表节点 `+0x10` 存的是 core 指针**（不是内嵌 core）；`core+0xB90` 速度单位 m/s、`+0xBA0` 加速度 m/s²：飞行步 `0x234AA7` / `0x233DC4` 先 `v += a × c`，再 `p += v × c`，`c` 是同一个常量（核）。

运行时的做法（与 §9.4 的差别）：

- **认块**：不按名字，按 `Fmex+0x1200` 的平移与 STREAM 的停车位相差 < 5 cm。装了块池的图没有原版地面（安装侧去掉测试场的 `ig_heigen507_2`、四块 enkei、`sk_rock601a` 和远景件），运行时不处理别的 Preload_Fmex。
- **首铺**：进关第一帧只在游戏线程同步建、发布玩家脚下那一块（不掉落），其余由后台线程算、每帧发布一块补满；日志记首块耗时和 `the ring filled ... ms after the player's block`。
- **块的 y**：活块的 body 和渲染件都放在 `(bx×1024 − ox, −1500, bz×1024 − oz)`；storage 存 `QuantizeNear(局部高 + 1500)`（就近取整，误差 ≤ 半级）。原点 `origin.y = Sample(出生点) − 玩家脚下 y`，所以出生处地面正好在玩家脚下。
- **渲染**：每叶复制一份 chunk（G），只换 VB（`0x115F970`，用 FieldRender 建 chunk 时的 device），IB 共用 L 的 mesh 数组（网格三角不变）；`InterlockedExchangePointer(L+0xF8, G)`，旧 G 3 帧后放。叶的模型盒 `L+0x10/+0x20` 的 y 按该叶顶点高度改写。
- **每帧**（`TP::kAfterHudPublish`，排在 terrain destruct 之前）：关注点 → `Plan`（每帧最多 2 个换位，带物理窗口）→ 后台线程按「基础 + 改动表」算 u16 + 顶点 + 法线 → 每帧最多发布 1 块，被钉住的块优先。发布前自检所有叶的 OBB（NaN / 超 1e6 拒绝整块）、块在物理窗口内。
- **挖坑**：`TakesBlasts()` 为真时，terrain destruct 的 tick 把这一帧的爆炸 / 尾焰熔化全交给流式块，原版那套不挖（两套不会同时处理一块）。爆心高出地面不超过半径才挖；深度照 `terraindig::CentreDepth`。事件 `{seq, x, z, radius, depth}` 走 `ApplyEvent`（复制改动表，覆盖到的活块重建），这就是联机将来要走的同一条路；联机中不挖（没有通道），记一行。
- **探针**：autopilot `probe streamworld status | dig X Z [R] [D] | racetrack key=value...`（导出 `EDF6VehicleCrew_StreamWorldV1`），日志 `STREAMWORLD` / `SWRUN` / `SWPROBE` / `SWDIG` / `SWDIGPUB` / `SWREVISIT` / `SWPUB` / `SWTANK`。racetrack 用虚拟关注点按 `TrackAt` 跑道移动（没有真飞机），9 个槽，挖坑在关注点半圈外，结束时在第一个坑旁放坦克静置。
- **E0 与 §9.6 的差别**：没有插件生成的喷气机和炸弹；「无穿地」改由玩家（原地站着）和坑旁坦克判。实机：`python tests/autopilot/streamworld_run.py`，判定 `tests/autopilot/streamworld_analyze.py`。

## 10. 仍未解（按严重度）

1. ~~±10000 时停着的载具掉穿地面~~：已静态查清（§14.1）：边界不参与量化，当时掉的是出生点旁的空喷气机，不是边界造成的（M）。宽盒子仍要实机过一遍（`bigworld_run.py`）。
2. ~~shiftWorld 之后怎么回中~~：把边界写回 ±B 即可（`src/streamworld_shift.cpp`）；`world+0x540` 是求解器信息，不用重设（H，§3.1、§14.1）。
3. **出界 body（扩展 AABB 不在边界内，`0xE53330` 照写 AABB 但不置 0x10、broadphase 不更新）的后果**（L）；§7.4 的规则就是为了不让它发生。
4. 制导导弹在 core 里的目标字段（L），影响 §7.2 导弹落点的精度。
5. ~~单位休眠的「存档 + 重建」能保存多少 AI 状态~~：不做休眠（§14.4）。
6. 游戏侧特效 / 粒子 / 雾的世界坐标字段（L）；`g+0x130` 世界的用途（L）。
7. 高度场单独作为主地面时的手感：焊接、角色站立（M），E0 掠地段会验证。
8. 近景和远景两个 pass 在 500–1000 m 重叠带的合成方式（L）；远景件怎么表现小坑。
9. 岛的方案选 (I) 还是 (II)，以及联机拴绳：要上拍板台。

## 11. 安装数据格式（安装侧，`pylib/streamworld.py`、make_streamworld.py（已删））

安装把 `ig_Heigen601`（测试场地图）改成「一个 30 块的块池」，只改 `Mods\MAP` 下的文件，owner 登记为 `streamworld`。与大地图（`bigmap`）互斥：已装大地图时 `make_streamworld` 拒绝并提示先 `make_bigmap --remove`；安装器在测试场模式（环境变量 `EDF6_STREAMWORLD=1`，正式包永不设）下不装大地图、改装块池，卸载时一并移除。`make_streamworld.py --check` 只在内存里建并校验，不写游戏目录。

**文件**（`Mods\MAP\`）：`IG_HEIGEN601.MAC`（原图记录，原版地面一族沉到地下，+ 30 条放置记录）、`IG_HEIGEN601.MAD`（原图碰撞去掉原版地面的 5 个 body，+ 30 个高度场 body）、`EDF6SW_BLK_00..29.FMB`（30 个相同的平地渲染件，各约 1.6 MB）、`IG_HEIGEN601.STREAM`（运行时登记表，3400 字节）。

**块**：1024 m 见方，4 m 格，257 x 257 采样（与 `streamworld_logic.h` 的 kBlock / kCell / kCells / kSamples / kPoolSlots 一致，`tests/streamworld_guard.py` 守卫）。渲染件 = 64 个 33 x 33 顶点的叶，模型空间 [0,1024]，单一材质层（取自测试平原 `IG_HEIGEN507_2` 第 0 层，7 m / 100 m 平铺）；碰撞 = 一个 hkpHeightField 形状 + 一个 body，`filter info` 同 underlay（0x11），cinfo 抄原图地面 body。body 名 `edf6sw_blk_NN.edf6sw_blk_NN_edf6underlay0`。高度量化：offset -500、scale 4000/65535（float32）、aabb y 补成 [-500, 3500]（`hkheightfield.write` 只留了地板）。

**STREAM**（小端）：头 40 字节 `<4sIIIffIffHH`：`b'EDSW'`、版本 1、块数 30、环内块数 25、block f32 1024、cell f32 4、samples u32 257、offset f32 -500、scale f32、平地量化值 u16 8191、保留 u16 0；其后每槽 112 字节 `<32s64s3fI`：模型名（NUL 补齐 ASCII）、完整 body 名、停靠位置 x y z（f32，块原点在碰撞世界的位置）、保留 u32 0。总长 40 + 30 x 112 = 3400。槽 0..24 是 5 x 5 环（`a, b = divmod(k, 5)`），25..29 是备用。

**自己定的值**（要改请连同本节与测试一起改）：
- 停靠位置：x = -2560 + 1024a、z = -2560 + 1024b；环块 y = -2400，备用块三层 y = -2000 / -1600 / -1200（2026-12-23 起；原来是 -1800 / -1200 / -600，见下条）。块盒 y 范围是位置 + [-500, 3500]，全部落在默认物理世界 ±3000 内（BigWorld 0 时世界半宽 3000；安装在 ini 存在时把 BigWorld 设为 0），环块盒顶 y = 1100，备用顶 1700，低于游戏玩法区、不会和地面或载具相交。
- **停靠位置必须全部低于 y −1000**（2026-12-23，H）。脚本造人时（`0x1DC4D7`，另有 `0x1B3997`、`0x1D8D80` 两处）原版用 `0x1DC870` 从点位上方 1 m（成组造人从 y = 1000，见下下条）竖直往下打射线，终点固定是 y = −1000（常量 `0x1792EE4`），打到什么就站在什么上，打不到就留在点位高度（成组造人例外，见下一条）。这发生在铺块之前，所以停在 y −600 的那 25 块（槽 75..99）成了「地面」：玩家在每张流式地图上都从地下约 600 m 处开局。实机旁证：每轮的 `VIEWDIAG` 眼点 y −598.2；第 16、19 轮 battle 里载具到玩家的 `dist=599..602`，直到探针把人传走。各探针开头都会传送玩家，所以一直没有判据变红。现在改了停靠层，`ParseStream` 拒收更高的停靠位，`Lay` 铺好第一块后把陷在地面下的玩家放到地面上（`StandPlayer`），开局 1 秒后记 `STREAMWORLD start:`（玩家高度、地面高度、在地下 50 m 以下的单位数），`bigworld_analyze.starts` 对每张图核对。
- **脚本造人的落点由我们回答**（2026-12-24，H，待实机）。停车层挪到 y −1000 以下后，铺块之前的贴地射线什么都打不到。三个调用点的后果不同：单个造人（`0x1DC4D7`）留在点位高度；成组造人（`0x1D8B40` 里的 `0x1D8D80`，`CreateEnemyGroup_Area`、`CreateFriendSquad`）**没命中就整组不造**——第 20 轮 battle 两次都是 5 友军、0 敌人；第 16–19 轮的 30 个敌人其实造在地下约 600 m 的停靠块上。真实游玩的空地联合作战用同一组脚本函数，所以在旧版是「敌人在地下」、在停靠层挪走后是「不刷怪」。现在三个调用点都经 `SpawnGround`：射线没命中、或命中的东西比流式地面低 1 m 以上（`kSpawnUnder`），就用流式地面的高度（`sw::SpawnOn`）；打到楼顶、桥面照原版。开局时块还没铺也答得出，因为高度来自数据；真实地点的高度由后台线程从 `PreloadMap` 起读，脚本先到就等它读完（条件变量，不是轮询）。日志：`STREAMWORLD spawn:`（每图前 4 条）、`STREAMWORLD start:` 行尾 `put=`。
- **联机时成组造人：每台机器各造一份，落点原来会不同，已改**（2026-12-24，汇编 H，双机未实机）。没有「生成」包：每台机器跑同一份脚本，各自执行 `0x1D8B40`，网络 ID 是脚本线程的创建计数（`docs/re/pvp-unit-spawn-re.md`），所以少造一个，后面全部错号。成员的 XZ 和朝向不会不同：随机数由点位坐标之和播种（`0x1791E8C`），各机同一串；没命中的成员会少抽一次，把后面的也带偏，流式地图上「总有地面」之后不再发生。**会不同的是高度**：成组的射线从 y = 1000 往下（`0x1765A80`；单个造人从点位上方 1 m，不会先碰到屋顶），第一个碰到的是屋顶还是地面，取决于这台机器此刻有没有把那栋楼立着，而楼只立在各自玩家和单位附近。离线核对 45 个真实地点：地面波次点 10 m 内碰到楼的有布拉格 `a1`、`a2`，碰到树的 9 个地点；友军小队 7 m 内碰到楼的 7 个；空中波次点 40 m 内碰到楼的 6 个。之后单位归房主，位置同步会把客人的那份拉过去，但开头几帧是错的，还可能被关进客人这边的楼。现在真实地点上的成员只按大家都有的数据定位（`SpawnMember`）：高度取流式地面，XZ 落在楼的占地或树干里就移到最近的空地（`sp::OpenGround`，倒没倒都算占地，与谁把楼立着无关；树干由 .PROPS v7 带。地点里没有路障类物件。桥在地点地形里是堤坝，每个 XZ 只有一个地面，流式地面的高度就含桥面，所以不会落到桥下）；日志 `STREAMWORLD spawn: … is a group's, by the place's data`。单个造人照旧：射线从点位上方 1 m 起，随包任务的单个点都不在楼里（大宫的开局点在一片大楼的外包矩形内，由 `RoomFor` 处理）。
- **块池的 STREAM 升到版本 3**（2026-12-24）：布局没变，只为让旧安装被明确拒绝。版本 2 的块池停在 y −600，插件记 `STREAMWORLD map <图>: <文件> unusable (version is not the runtime's: an old install, install again): not streamed`；地点图用同一个底图块池，也因此整张不流式。地点自己的 STREAM（`kPlace`）随已发布的包发出，内容没变，版本号独立，仍是 2，包不用重做。MAC / MAD 里块的位置与块池 STREAM 必须出自同一次安装。
- 平地高度：量化取 floor，所以 0 m 对应 FLAT_Q = 8191，实际高度 -0.0610 m（比 0 低不到一格 scale）；渲染件和碰撞用同一个值，不会各差一点。
- 渲染分割线：高度场的折叠 0 在每格沿 B-C 对角线切，原 `fmb_build` 沿 A-D 切；给 `fmb_build.build / leaf_blob` 加了 `fold_bc` 参数（默认 False，SK 地图不变），块池用 True，三角形索引 `[a,b,c,d,c,b]`。运行时改高度后渲染和碰撞才是同一张面。
- 叶 32 格（33 x 33 顶点），不用 64：与现有 fmb_build 的叶大小一致。
- 材质只一层、tint 为 1.0（`fmb_build.layer_table` 的写法），原版地块的 0.502 染色不复刻。块移动时贴图坐标是模型空间，所以贴图不会跟着地形静止（见第 2 节关于 fmbrt 贴图坐标的更正）。
- 远景件（500–1000 m 之外的低精度 pass）不在安装里，由运行时按第 1 节另建。

**与 underlay / 破坏数据的相处**：`map_underlay.strip()` 原本删除所有带 `_edf6underlay` 的 body，会把块池 body 一起删掉。新增常量 `STREAM_PREFIX = 'edf6sw_blk_'`，`strip` 保留名字以它开头的 body（块池的所有权归 `streamworld`）。underlay 对块池模型找不到地面网格，只记一行「no ground mesh」提示，不影响；`make_destruct_data` 把块池按可挖块算进去（35 块，约 235 KB，与第 1.4 节一致）。

### 11.1 原版地面一族的去处（安装侧）

装了块池的地图里不再有原版地面（2026-12-14，运行时只能下沉有 body 的 Fmex，石头和没有 body 的远景件它处理不了，会和流式地面叠在一起）。安装侧在 `streamworld.add_bodies / add_records` 里做：

- **MAD 去掉 5 个 body**：`ig_heigen507_2.*`（平原）和 `ig_heigen601_enkei{up,bottom,left,right}.*`（四块边缘地块），即原版地面的碰撞。原版地面的「托底」（underlay）也随之没有：underlay 找不到地面网格，对这张图什么也不加，只记一行 note。其余 54 个 body（石头、树桩、倒木的原型）原样保留。
- **MAC 不删记录，改成下沉**：记录的下标就是 MAPO 里的名字（十进制下标）和 +2C 子表的内容，删记录要整体重排，原版任务脚本也可能按下标引用，所以不删；`make_bigmap` 对远山环也是下沉（`SINK = -40000`）。`--remove` 时整个 MAC 换回 Chunk02.cpk 里的原版，记录自然完整还原。
  - **下沉 -40000 m**（`SINK_FAR`，出了远景相机的 20 km）：`ig_heigen507_2.fmep`、四块 enkei、`ig_far_heigen507_2.mdx`（原版地面的远景件，没有 body）、`ig_farmt_heigen507_2_out.mdx`（远山环：留着会在丘陵之上立出一圈山，所以处理，方式同 bigmap）。这些记录的 body 已从 MAD 去掉，成了「有记录没 body」，和 bigmap 的远山环、远景件一样。地面记录没 body 是原版支持的形态（汇编核过，H）：Preload_Fmex 在 `0x152E91` 按 `<模型>` 在 MAD 的 collision.hkt 里找碰撞（`0x18DD30`），找不到时 `0x152E9E` 直接跳过建 body，只留渲染。
  - **下沉 -2800 m**（`SINK_NEAR`）：其余全部原版记录（100 个 `sk_rock601a_m`、74 个 `sk_randomrock604a`、15 个 `sk_randomrock605a`、13 个 `sk_toboku1`，共 202 条；任务清单只写了 rock601a，另外几种同样贴原版地面，处理一致）。它们的 body 是按记录实例化的原型（MAD 里位置在原点附近），所以必须留在物理世界 ±3000 内，不能用 -40000；-2800 低于环块的平地（y -2400）也低于备用块，静态体之间不碰撞。运行时若还要石头，自己按 `Height()` 重摆。
  - 块池的 30 条记录不下沉（下标 ≥ 原记录数）。
- `map_underlay.strip` 修了一处：块池 body 保留时不再调用 `hkheightfield.remove_types`（那会把块池高度场用到的类型一并删掉）。
- `problems()` / `--check` 新增：MAD 里不得再有原版地面 body；原图每条记录必须已沉（地面一族 < -39000 m，其余 < -2600 m）；每个 `.fmep` def 的 FMB 都能解析（见 11.3）。

### 11.3 首次实机载图崩溃（2026-12-14，已修）

- **现象**：`STREAMWORLD map IG_HEIGEN601 ... 30 blocks` 之后、`TEXPOOL ... IG_HEIGEN601.rab` 之后，原版工作线程 `CRASH ... C0000005 at EDF.dll+0x1170B7, reading 0x4`。
- **解引用的是什么（H，汇编 + dump 寄存器）**：`0x1169B0`（逐条记录建 Preload）的 `.fmep` 分支把 def 名去掉扩展名、接 `.fmb`（字符串 `0x1769F48`），先在 MapResource 已载的资源里找（`0x117084` 调 `0x18F720`），找不到再到 MAC 自己的成员表里找（`0x1170B2` 调 `0x1198D0`，表 = `*(MapResource+0x10)`），对返回值**不判空**读 `+4`（条目的数据偏移）。dump 里 `rax = 0`：两处都没有这个 FMB。名字所在的堆串不在 dump 里，但只有块池的 def 不满足条件，见下。
- **哪条记录、根因**：块池的 30 条记录（下标 ≥ 原记录数，def `edf6sw_blk_NN.fmep`）。地图要预载的 FMB 由 MAC 成员 `externals.sgo` 的 `resource` 列表决定（原版测试场列了 `ig_heigen507_2.fmb` 与四块 enkei 的 FMB；`sk_map` / `map_import` 新建的地图也是靠它）；安装侧把 30 个 `EDF6SW_BLK_NN.FMB` 写进了 `Mods\MAP`，却没登记进 `externals.sgo`，所以游戏从不加载它们，第一条块池记录就崩。与原版地面去掉 body 无关（那条路径在 Preload_Fmex 里有判空，见 11.1），原版 5 个 `.fmep` 的 FMB 仍在列表里、照常加载。
- **修法**：`edf6sw_blk_00..29.fmb` 追加到 `externals.sgo` 的 `resource`（原有条目与顺序不变，SGO 版本 258，往返逐字节一致）。最初是 `streamworld.add_records` 手写的 `with_resources`，现已改为所有 MAC 统一从记录推导、写出时自动补（11.6）。不删也不改任何记录，所以不涉及 MAPO 按下标命名的条目，也无需核对任务脚本是否按下标引用。
- **离线守卫**（现为 11.6 的 `map_resources.unresolved_resources`）：原 `streamworld.unresolved_fmeps(mac)` 列出 FMB 既不在 `externals.sgo` 也不在 MAC 成员里的 `.fmep` def；`problems()`（即 `make_streamworld.py --check`）对每条报错；`tests/test_streamworld.py::Stock::test_every_fmep_finds_its_fmb` 断言生成的 MAC 为空、换回原版 `externals.sgo` 时正好报出块池的 30 个 def。
- `tests/autopilot/streamworld_run.py` 同时改为只保存本次启动追加的日志行，崩溃时汇总写出 CRASH 行和崩溃前最后一条 STREAMWORLD / SWRUN 行。

### 11.4 第二次实机：认块拒绝「not exactly one body」（2026-12-14，已修，待实机）

- **现象**：载图不崩了，`STREAMWORLD refused: pool block 0 (edf6sw_blk_00 at -2560 -2400 -2560): not exactly one body`；`SWRUN refused: the streamed ground is not live (phase 1)` 比它早 110 ms。
- **数量是 0**：`BodiesOf` 读到 0 个条目。但这不说明 body 没建：它读错了容器。
- **根因（H，汇编）**：havok_Body（ctor `0x17C9F0`，在 Fmex `+0x1240`）的**第一个** body info 是内嵌的，在 `+0x18`（0x90 字节）。`0x13F400` 无论走 1 个 cinfo（`0x142810→0x142830`）还是多个合成 compound（`0x142C40`），都只调一次 `0x17E6D0(hb, …)`，由 `0x17D180` 填进 `hb+0x18`。`+0xA8` 的 `std::list`（节点 0xA0 字节，info 在节点 `+0x10`）只放额外的 info。挂接 `0x17DD40` 先对 `hb+0x18` 调 `0x17D2A0`（`call [0x17901F8]`，rdx = `r15+0x18`），再遍历 `+0xA8` 链表。info 的 body 在 info `+0x80`，所以内嵌那个是 `hb+0x98`（`0x17F3C0` 就判 `hb+0x98 != 0`）。旧代码只读 `+0xA8` 链表，对**任何**地图件都得 0：历次日志里 `BIGWORLD map piece … 0 body infos` 在有碰撞的原版件上也一律是 0（大地图 3399 行全是 0）。9.9 和 docs/re/bigworld-re.md §2 的「`+0xA8` 是 cinfo 链表」据此更正。`BIGWORLD` 行的「bodies made」（`+0xB8` 链表个数，`0x17DD40` 开头清空）也不是 body 数：原版件是 128 / 129 / 469，不能用来判断块池件建没建 body。
- **另外三个候选已排除（离线核对，H）**：
  - (a) body 没建：`0x1527D0` 拿 def 名（`0x1169B0` 把 def `+0x0C` 拷进 cinfo `+0x48`），用 `0x444D0` 在最后一个 `.` 处截断，接 `.hkt`（`0x152A14`），交给 `0x18DD30` 查。MAD 载入时 `0x190770` → `0x18C5E0` 遍历每个系统的每个 cinfo：名字截到第一个 `.`（没有 `.` 就取整个名字），接 `.hkt`，按 UTF-16 的 CRC 归组（`container+0x238`），区分大小写。块池 def `edf6sw_blk_NN.fmep` 得到的键是 `edf6sw_blk_NN.hkt`，body `edf6sw_blk_NN.edf6sw_blk_NN_edf6underlay0` 归到同一组，组里只有 1 个。原版 5 个 `.fmep` 的 def 按同一规则各自找到 1 个 body。
  - (b) 位置或包围盒越界：body 的 cinfo 位置是 0，实例偏移是 0，世界位置就等于记录位置，也就是停靠位。块盒 y 范围是 停靠位 + [-500, 3500]，在 ±3000 以内。
  - (d) 一块对应多个 body：每组只有 1 个；即使有多个 cinfo，也会合成一个 compound body。
- **修法**：`BodiesOf` 先取内嵌 info（`hb+0x18` 首 qword 非空，body 在 `+0x98`），再取链表里的。`Resolve` 要求恰好 1 个 info 且有 1 个 body，拒绝行写上两者的个数。拒绝前，`ExplainRefusal` 多记几行 `STREAMWORLD refused block N …`：
  - Fmex 的位置、info 数、body 数；
  - 每个 body 的 Havok id、位置、离停靠位的距离、shape 和它的 vtable RVA、broadphase 盒（`hkAabb16`，`+0x40`，网格单位）；
  - world 0 里离停靠位最近的 3 个 body。
- **时序**：tick 在 phase 还是 Waiting 时不取探针请求，留到下一帧。拿到结论后：
  - Live：照常开跑；
  - Refused：`SWRUN refused: the streamed ground refused: <STREAMWORLD 的原因>`（`Refuse()` 记下原因）；
  - Off：`SWRUN refused: the streamed ground is off on this map`。
- **离线断言**：`streamworld.collision_key` / `fmex_key` / `collision_groups` 按上面的规则解析，`problems()`（即 `make_streamworld.py --check`）对每个块池 def 断言：
  - 按 `fmex_key` 恰好找到 1 个 body；
  - 它是只含一个高度场的 compound，intToFloat 为 (4, 1, 4)；
  - 实例偏移为 0，记录位置加 body 位置等于停靠位。
- **测试**：`tests/test_streamworld.py::Stock::test_every_fmep_finds_one_body_by_the_games_key` 覆盖三种情况：原版 5 个 def 各找到 1 个 body；块池 30 个 def 各找到自己的 body；把一个块池 body 的名字改成大写后，`problems()` 报「finds 0 bodies」。

### 11.5 第三次实机：启用、飞完 50 km，三处不过（2026-12-14，已修，待实机）

通过的部分：玩家块 13.8 ms 铺好，射线对存储面 0.0002 m，p99 2.4 ms，3 个坑都重访到了。

- **坦克穿地（根因：移动区域把它拉回了地图边上，H，日志）**
  - 坦克放在第一个坑旁 (1580, -24.8, -1000)。`SWTANK found 0.0 m` 量的是生成那一刻。12 ms 后第一个样本已经在 (995.25, -24.28, -995.25)：x、z 都被夹到了约 ±995。
  - 原因：本局 `BIGWORLD off`，移动区域还是测试场原版的 ±999 m。`0x5A9E50` 每帧把车辆、NPC 按「移动区域减去各自 inset」夹回来，只夹水平、不改高度。
  - 结果：车被平移到 (995, -995)，高度仍是坑底的 -24.3，比那里的地面（11.16）低 35 m。高度场只从上方挡，于是它一直往下掉。掉到约 -1000 后被游戏放回到 +39973，分析器才报出「39942 m over the surface」，这个数本身不是符号错误。
  - 结论：射线和刚体碰撞都没有问题，块的碰撞这次没有被测到。
  - 修法：`Lay` 铺好玩家块后，用新增的 `CoverMoveArea`（bigworld.cpp，调 `0x5AA5C0`，只扩不缩）把移动区域扩到整个物理窗口。y 方向覆盖 `kHeightMin..kHeightMax` 减去 origin.y，再各留 100 m。扩不了就拒绝启用。live 行会记下扩前和扩后的区域。
  - 探针 `Begin` 先核对跑道在移动区域内，不在就 `SWRUN refused`。
  - `SWTANK found` 行带上放置点（`px pz py psurf`）。第一个样本如果水平偏离超过 2 m，记一行 `SWTANK moved`。
  - 分析器新增两条判据：第一个样本水平偏离放置点 ≤ 2 m；全程任何样本都不得低于地面 0.5 m 以上（原来只看最后一个样本）。
  - 每块发布后丢刚体做下落测试：没做，原因见回报。
- **内存涨 2.9 GB（没有证据是流式块引起的，M）**
  - 同一测试场、完全没有流式块的 SWSHIFT 两局（17:30 / 17:34，日志里没有任何 `STREAMWORLD` / `SWPUB` 行）：`the map in` 是 6.8 GB，220 s 内峰值到 9.07 / 9.13 GB。本局是 6.6 → 8.95 GB，两者同一个量级。
  - 每次发布实际分配的：64 个 0x190 字节的 chunk 副本，加上 64 个 VB（每个 33² × 24 B，约 26 KB），每块合计约 1.7 MB。旧的在 3 帧后经 `ReleaseWrapper`（与 terrain_destruct 同一条路径）释放。
  - 构建结果用 `unique_ptr`，发布后就释放；改动表只在挖坑时复制。
  - 每次发布 42 MB 这个数，在这些分配里找不到来源。
  - 改动：探针加了对照测量。开飞前先等关注点的环铺满（`SWMEM phase=filled`），再静止 `hold` 秒（默认 10 s，不动块），记下 `SWMEM phase=hold`，即游戏自身的增长速率。之后每圈记一行 `SWMEM phase=lap`，飞完记 `phase=flown`，带本段的增长量和发布次数。
  - 分析器判据：飞行期间的增长减去「hold 速率 × 飞行时长」≤ 256 MB，并逐圈列出数字。如果确实是发布泄漏，下次实机会按圈和发布次数暴露出来。
- **样本脚下没块（根因：开跑早于铺满）**
  - live 之后 9 ms 就开跑了，那时环要再过 1240 ms 才铺满。现在先 `kFill`（20 s 内铺不满就停），再 `kHold`，然后才开飞。
  - 规则：关注点脚下的块（`pinned`）一旦被规划，它的构建任务插到队首（`Enqueue(..., urgent)`）。发布本来就先发 pinned 的块。
  - 从「关注点要它而它不在」到它发布的延迟，逐块记一行 `SWLATE key ms phase`。关注点离开时块还没铺好，记 `ms=-1 left=1`。
  - 分析器判据：飞行和坦克阶段的延迟 ≤ 500 ms，且没有 `left`。
- **「the ring filled: 7 blocks」符合预期**：这行是在探针开跑后才满足的，那时关注点是虚拟的，半径 600 m，加上 3 s 前视点（半径 512 m）。玩家半径设成了 0，只钉住玩家所在的块，所以想要的块就是这 7 个，不是玩家默认半径 1536 m 时的 5×5 = 25 个。这行现在注明是「the foci want」的块。

### 11.6 地图资源清单从记录推导（2026-12-14，`pylib/map_resources.py`）

用户原话：「地图的资源清单弄成自动加载呢，或者全自动写入，不然到时候跨世界不是得崩溃」。所以不再有任何生成器手写「这张图要哪些文件」：按载图代码的规则从 MAC 的记录读出来，核对 MAC / RAB / MAD，`externals.sgo` 能补的自动补。

规则（H = 汇编读出；S = Chunk02.cpk 全部原版图成立，代码没逐个跟完）。只算有记录用到的 def（`0x1169B0` 按记录逐条走）：

| 记录的 def | 要的资源 | 在哪 | 必需 | 依据 |
|---|---|---|---|---|
| `.fmep` | `<stem>.fmb` | `externals.sgo` 的 `resource` 或 MAC 成员 | 是 | H：`0x18F720` → `0x1198D0`，`0x1170B7` 不判空，缺了崩（11.3） |
| `.fmep` | `<stem>.hkt` 碰撞组 | MAD | 否 | H：Preload_Fmex `0x152E9E` 判空 |
| `.trb` | `<stem>.trb` | MAC 成员 | 是 | S：原版 212/212 |
| `.mdx` / `.mosb` | 记录每个 mapo part 的 `+0x20` 模型 `.mdb` | RAB | 是 | S：62.7 万个全在 |
| 同上 | part `+0x04` 碰撞键 `.hkt` | MAD 碰撞组（`collision_key`） | 是 | S：57.6 万个全在 |
| 同上 | part `+0x14` `_hk.mdb`、`+0x18` `_hk.hkt` | RAB / MAD | 否 | S：原版缺 3.4 万 / 9.2 万 |
| `.efs` | 无 | | | |

def 自己的 `<stem>.mdb`（`.mdx` / `.mosb`）不需要：原版 480 个 def 在 RAB 里没有。

- **接口**：`needs(mac)`（全部 Need：名字、在哪、是否必需、规则、所属 def）、`unresolved_resources(mac, rab=None, mad=None)`（缺的必需项；RAB / MAD 给了才核）、`completed(marc)` / `with_required(mac)`、`collision_key` / `collision_groups`（从 streamworld 移来，streamworld 保留别名）。只依赖 `bigmap` / `sgo`（RAB 用 `mdb`、MAD 用 `hkfile`，按需 import），`tools/swobj_pack.py` 可直接 import。
- **自动写入**：`bigmap.Marc.build()` 写任何含 `map.mapb` 的 MAC 前先跑 `completed`：`.fmep` 要的 FMB 既不在 `externals.sgo` 也不是成员的，追加到 `resource` 末尾；没有 `externals.sgo` 就在 `map.mapb` 前新建一个。原有条目和顺序不动，什么都不缺就原样写出。所以写 MAC 的生成器（make_bigmap、map_import、sk_map、map_clone、map_build、city_overlay、map_legacy、edf41_maps、make_edf5_dlc、steel_airfield、streamworld 等）全部经这一处接上，不用逐个改。只有 `build(complete=False)`（测试造坏 MAC 用）跳过。只有 externals 能补的才自动写；`.trb` 成员、RAB 模型、MAD 碰撞缺了是生成器自己的错，`unresolved_resources` 报出来。
- **核对**：`tests/test_map_resources.py`（ctest `map_resources`）逐条规则、自动补写；有游戏时对 Chunk02.cpk 的全部原版图断言 `unresolved_resources(mac, rab, mad) == []`，且 `Marc.parse(mac).build()` 逐字节等于原文件。`streamworld.problems()`（`make_streamworld.py --check`）对块池 MAC 跑 `unresolved_resources(mac, mad=...)`。
- **运行时**：MAD 碰撞或块池 Fmex 缺了，`Resolve` 已经会拒绝启用并记一行（不崩）。FMB 缺了则在原版载图线程 `0x1170B7` 崩，插件在这之前唯一能插手的点是 `StreamWorldMapLoading`（载图前，有地图名）。这里能做的通用检查（读 MAC 推导 → 查已装文件）由建筑探针那边的资源服务提供，挂在这个入口上；流式块自身的资源已由安装侧保证。

### 11.7 第四次实机：PASS，内存判据改为按圈（2026-12-14）

- 50 km、1101 样本，ray-surf 0.0002，p99 3.12 ms，关注点脚下块最晚 19.1 ms。坦克放在坑底，py 与地面差 0.0001 m。移动区域已扩到 x/z ±2048、y -1000..3600。
- **旧内存判据是空的**：静止 10 s 量到 65 MB/s，这是开局还在载入的瞬态（`MEMORY the map in` 在探针开始后 7 s 才打出）。拿它外推，飞行 125 s 得 -6313 MB，什么泄漏都会被吃掉。
- **第 1 圈的 +1870 MB 不是块池槽的一次性成本（M，本局日志）**：
  - 增长速率：静止段 653 MB / 10 s = 65 MB/s（0 次发布），第 1 圈 1870 MB / 27 s = 69 MB/s（13 次发布），第 2–5 圈约 0（每圈 11–15 次发布，键与槽和第 1 圈相同）。速率与发布次数无关，是按时间走的。
  - 第 1 圈里槽的首次发布只有 2 次（槽 7、8，19:35:36），其余 11 次是旧槽复用。若是首次发布的成本，每槽要约 900 MB，而填环时的 6 次首次发布连同游戏自身载入总共才 367 MB。
  - 关注点是虚拟的，镜头留在玩家处，所以也不是视角相关的首次绘制。
  - 结论：是测试场开局后游戏自身的延迟载入，约在开局后 60 s 内结束（任务开始 4.5 GB → 平台 8.9 GB）。无流式的 SWSHIFT 两局（11.5）同样涨到 9.1 GB。
  - 块的常驻成本按 11.5 的分配算约 1.7 MB 一块。下一局有直接读数：`SWPUB first=1 grew=` 就是槽首次发布本身提交的内存。
- **改动**：
  - 开飞前先 `hold` 秒，再等内存平稳：5 s 内变化 < 16 MB，最多 180 s。`SWMEM phase=hold` 带上 `settled` / `window_mb` / `window_secs`，`secs` 即平稳用时。
  - `SWPROBE` 带 `commit`，可看出圈内的曲线。`SWPUB` 带 `first`（该槽本次载图后的首次发布）、`commit`、`grew`（发布调用本身提交的内存）。
  - 分析器判据：hold 须 `settled=1`；第 2 圈起每圈 |增长| ≤ 32 MB；须至少有一圈过了第一圈。第 1 圈和首次发布的成本只报告、不判。不再扣基线速率。
  - `streamworld_run.py` 总时长加 180 s。

### 11.8 块刚体下落抽查与牵引模式（2026-12-14，未实机）

- **刚体下落**：坦克那次的根因不在碰撞，块的刚体碰撞至今没有实机数据证实。现在探针在内存平稳后、开飞前（`kDrop`），对本轮槽里最近发布的 3 块各做一次；飞行中每圈开始时，再对最新发布的 1 块做一次。
  - 做法：在块中心的射线落点上方 3 m 放一辆坦克（`PlaceRow`，与收尾坦克同一行）。抽查期间把该块加进 foci，并钉住（`pinned`），不让它被回收。
  - 判定：坦克出现 3 s 后，离 `SurfaceY` 不到 0.1 m；最后 1 s 的 y 起伏不到 0.02 m；脚下射线打到的是池块；位置仍在这一块里。
  - 记录：一行 `SWDROP key lap slot moved_ms ... gap still pool ok`。`moved_ms` 是从该块上次发布到抽查的时间。判完删掉坦克。
  - 失败：放不了、30 s 内找不到车、块不 live 等，记 `SWDROP fail`。
  - 分析器：`ok=0` 或有 `fail` 即判不过；开飞前少于 3 次、或有一圈没有抽查，也判不过。
- **牵引模式 `tow=1`**（`streamworld_run.py --tow`）：用玩家士兵代替虚拟关注点。
  - 方法：开飞前士兵先起跳（游戏自己的 jump 请求 `+0x1294` / `+0x1290`），之后每帧写它的走路控制器速度（`+0x6B0`，就是降落伞那条已经实机用过的路径），沿跑道飞，并清掉推力和受击位移。
  - 先飞到起点（30 m 内，最多 60 s），然后开始计圈。
  - 关注点不再由探针给，而是 LiveTick 自己按玩家位置加 3 s 前瞻算出来（`AddMover`，`playerRadius = r`）。样本取士兵的真实位置。
  - `SWPROBE` 增加两个字段：`tow_lag`（落后跑道点的距离）和 `cam`（`CameraRay` 镜头眼点离士兵的水平距离）。
  - 传送到起点之后、第二张新视图画出之前没有可比的镜头，`cam=nan`；此后记一行 `SWTOW view after_ms= samples=`。分析器只许开头至多 5 个样本没有镜头，之后缺一个都不过。第 8 轮第一个样本读到的是传送前画的视图（6314 m），其余 1057 个都在 37.8 m 以内：镜头一直跟着人。
  - 移动区域的夹回如果起作用，会表现为 `tow_lag` 变大。
  - 飞完后以 30 m/s 垂直下降落地，再走原来的坦克收尾。
  - 分析器：必须到过起点；`tow_lag` 的 p99 ≤ 100 m；`cam` 每个样本都有，且 ≤ 100 m。（已由 §11.13 改为按 lead / tick 判。）
  - 没覆盖到的部分：牵引的是士兵，所以验证的是 `AddMover` 的「玩家 + 3 s 前瞻」，没走到 `PlayerVehicle` 那一支（载具半径 max(r, 512)）。两支用的是同一个 `AddMover`。
  - 风险：角色控制器在空中能否跑到 400 m/s 没有实测，`tow_lag` 会直接显示出来；跑不到就用 `--speed` 降速。
- **为什么不用真喷气机全自动**：
  - 测试场的玩家喷气机要靠原版登机键上机（`crew.cpp` FindSeatHook / PromptHook），还要先在玩家旁边造一架能登的机体。
  - 飞行由 `playerjet.cpp` 读摇杆。插件转向只有盘旋射击用的 `j.steered` / aim 一个口子，没有对外的「飞向某点」接口。
  - 要做的话需要三样：一个 `PlayerJetSteerTo(point)` 接口；一个在玩家旁边放可登机机体的探针步骤；autopilot 按登机键（`drive.py key`）。三者都没有实机验证过，所以先用牵引模式。

### 11.9 第五次实机：内存达标，下落判据与牵引改法（2026-12-14，改后未实机）

- **内存（达标）**：飞行 125 s 内 +5 MB（等平稳 36.6 s），第 2 圈起每圈 ≤ 1 MB。槽首次发布均值 0.94 MB（15 槽）/ 1.33 MB（牵引局 10 槽），再发布 0.39–0.45 MB。分析器汇总新增一行 `the streamed blocks' own resident memory: N slots x M MB`：N 取 `STREAMWORLD map … N blocks` 的池槽数，M 取首次发布的实测均值。IG_HEIGEN601 是 30 槽 × 0.94–1.33 MB ≈ 28–40 MB。开局到 `the map in` 那段 6.0 → 9.0 GB 是游戏载入，与流式无关。
- **下落 8/8 判 FAIL，但坦克是停住的**：
  - 数据：gap 0.07–0.21 m，同一块几次之间稳定到 3 mm 以内，例如 (-1,-2) 三次都是 0.139–0.142。确定性的偏差说明不是没停稳。
  - 0.14 m 是坦克的离地高度（原点到地面），不是缝：
    - `VEHICLE403_TANK_MISSION` 停在原版平地上，`SWSHIFT tank_h=0.144`（射线量的）。
    - 收尾坦克的 12 s 轨迹在约 5 s 后完全不动（y 到 0.1 mm 不变），只是悬挂有约 1.1 s 一周期的晃动。
  - 旧判据的两处错：
    - 把离地高度当成了缝（阈值 0.1 m）；
    - 「最后 1 s 起伏 < 0.02 m」在出现后 3 s 判，正好落在悬挂还在晃的时候。
  - 新判据：
    - **参考车**：开飞前先在后方机场的整平区（`kLevelAreas[0]`，y 12，世界坐标 (200, -1280)）放同一行坦克。它的 gap 就是本局的离地高度 `ride`，必须与原版平地的 0.144 m 相差不到 0.03 m。超了说明流式块的碰撞与高度场之间有缝。
    - **其余抽查**：放在该块最接近平面的点上（64 m 网格；5×5、4 m 间距的 `SurfaceY` 做最小二乘平面拟合，取残差最小的点），期望 gap = `ride / cos(坡度)`，允许误差 0.03 m 加平面残差。
    - **静止**：最近 0.5 s 内的位移 < 5 mm，最多等 10 s。
  - `SWDROP` 新增字段：`ref`、`expect`、`cos`、`resid`、`ray_off`、`ray_gap`、`still`、`settle_ms`、`moved`。
    - `ray_off`：放车时 `MapFixedRay` 打到的碰撞地面减去 `SurfaceY`。
    - `ray_gap`：停住后车下碰撞地面的离地高度。
    - `gap − ray_gap` 就是碰撞与高度场之差，汇总里报出最大值。区分姿态、渲染与碰撞之差、碰撞缝三种情况，就靠这一项加上参考车。
- **牵引没跟上（根因已查清）**：
  - 写入的速度最高给到 600 m/s，但士兵实际只走了 212 m/s：1118 个样本相邻位移的 p50 是 212.06、p90 是 212.17，非常整齐。这是刚体的限速。
  - 载具共用的 Havok 预设同样封顶 200 m/s（`jetprops.cpp`），所以「牵引载具」也会撞上同一个上限。
  - 改法：每帧用原版 warp（`WarpHuman` → 0x11B9870）把士兵放到跑道点上，速度字段同时写成沿跑道方向的值，让游戏自己的状态一致。
    - 关注点规则不受影响：`AddMover` 的前瞻速度是按位置差分算的，会是真实的 400 m/s；镜头也照常跟随。
    - 不再起跳，起点一次 warp 到位。
  - 新增每秒一行 `SWTOW state`：位置、读到的速度、`drift`（上次 warp 之后游戏自己移动了多少）、`lag`。
  - 仍没覆盖载具那一支（`PlayerVehicle`、半径 max(r, 512)）。要覆盖得先把载具刚体换成自己的运动属性（同 `JetMotionProps`）并找到载具刚体的 warp，留作后续。
- **顺带**：合入的 `map_packs.cpp` 里 `Referencers` 的 24 KB 函数内静态数组把 .data 顶到 16.01 MB（上限 16 MB），改为首次使用时在堆上分配。

### 11.10 第六次实机与瞬移规则（2026-12-14，改后未实机）

- 虚拟关注点局完整 PASS（ray-surf 0.0002、p99 2.15 ms、下落 8 次：机场离地 0.1429 m，其余与 ride/cos 最多差 0.0124 m，碰撞面与高度场差 0）。牵引局只有 1 个样本不过：士兵 warp 到跑道起点后的第一个采样，脚下的块没铺。
- **规则（不是探针问题）**：玩家会被瞬移（重生、上下载具、任务脚本传送、将来的原点搬移）。玩家（步行或所在载具）所站的块不 live 时，**当帧**同步铺好（`LayStanding`，和开局铺玩家块同一做法），不受每帧发布上限限制。
  - 用 worker 已建好的结果，没有就在游戏线程上建（约 15 ms）。块用计划分给它的槽；所有槽都被钉住、分不出槽时记日志。
  - 插件自己的 warp（牵引、探针）在 warp 前调用 `Arrive`，把目的块加进 foci / pinned / standing，同一 tick 在物理步之前铺好。
  - 游戏自己的瞬移在下一个 tick 由 `AddMover` 发现（站在不 live 的块上），当 tick 就铺。tick 在物理步之外，最坏情况是漏掉一个物理步（1/60 s 自由落体约 1.4 mm）。
  - 一 tick 位移超过 `kJumpM` = 100 m 判为跳变：这一下不计速度，否则前瞻点会偏出几千米。
- **探针 `kJump`**：下落抽查之后、开飞之前，士兵依次 warp 4 次，每次落到窗口里离它最远、没铺也没被计划的块的中心（地表上方 0.05 m），观察 2 s。
  - 判定（`SWJUMP ok=1`）：warp 后的下一个 tick 块已 live；最低点不比放下的位置低 0.1 m 以上；结束时着地、脚下是池块、离流式地面 0.1 m 内。
  - 非牵引局做完后 warp 回原处。分析器要求 4 次都 ok。
- **牵引局再发布 1.10 MB（虚拟局 0.48 MB）**：单次发布的提交差是双峰的——0 或约 1.5–2 MB。拿到之前退役的顶点缓冲留下的空页时是 0，要新提交页时是那一块的大小。牵引局有真实士兵和镜头，游戏线程同时也在分配，把退役缓冲释放出来的页先用掉，所以落在 1.5 MB 那一峰的次数多。两局每圈净增都约为 0（第 2–5 圈 -2.2…+2.8 MB），说明这不是常驻增长。

### 11.11 改动表联机（2026-12-14，`src/streamworld_net.h`，未双机实测）

- 当前房间协议为 66，TDIG v10。形状位 8 标记可复用的蚁洞，重叠时取最大挖深。机械巨虫按剩余深度累加。协议 65 算出的碰撞地面不同，不能同房。楼的破坏走体素通道，楼标识是房间共用的 u64（原版记录 + 1，或 2^63 | 流式物件 id）。流式地面用 kind 6..13（12、13 是 §11.12 的块状态事件），`terrain_destruct.cpp` 的 Receive 按 `IsStreamKind` 分流到 `StreamWorldNetReceive`；房间检查（`RoomRefuses`）拦下时，两边都不收也不挖。
  - Head.data：STREAM 文件的 FNV-1a。
  - Head.run：房主每次任务开始取的随机 run（`ResetStreamWorld` → `Room::Start(NewOrigin())`）。
  - 事件按世界坐标（x、z、半径、深度、形状），所在块由坐标推导。
- **六种消息**：
  - event：房主 → 全体，带房主编号。
  - dig：客人 → 房主，客人自己发起的挖坑（探针、工具），房主编号后回播。
  - table：房主 → 单人，整份表，每包 26 个事件。
  - hash：房主 → 全体，内容是 count、head、hash；任务开始后发一次，之后每 `TerrainDestructHashSeconds` 一次。客人把自己 seq ≤ head 的部分对不上时，发 ask。
  - hello：客人任务开始时发，附带它离开的 run。
  - ask：客人请求重发整份表，每轮每人只答一次。
- **爆炸只由房主挖**（与 TDIG 同理）：爆炸每台机器都会听到，客人自己挖会让同一个坑挖两次；客人等房主的事件。熔化同样只由房主挖。
- **进房**：后进房的客人在 `joined` / hello 时收整份表。客人比房主先开下一局时，它离开的那个 run 被拒收，等房主开新 run 后再收（与 TDIG 账本相同）。
- **客人收到整份表时**，保留表头之后已到达的事件。因为 `Edits` 的挖深是按事件取整后再求和，到达顺序不影响结果。
- **离线测试 `streamworld_net`**（`tests/streamworld_net_test.cpp`）：一个房主两个客人走队列，每台机器的游戏表只由 `Apply` / `Replace` 改，比较哈希和采样值。覆盖的场景：
  - 房主挖、客人请求挖；
  - 晚进房（46 个事件，分多包）；
  - 丢一条事件后由 hash 轮修复；
  - 新 run 清空；
  - 客人先开局时拒收旧 run；
  - 角色错误的消息与线格式的拒收；
  - 另一张图的 hash 不参与比较。

### 11.12 关注点补齐、物理步前铺块、块状态事件（2026-12-14，未实机）

**关注点**（每帧 `LiveTick`，§7.2 表格的各项都接上了）：

| 关注点 | 实现 | 半径 / 优先级 |
|---|---|---|
| 玩家、玩家载具 | `AddMover`（不变） | 1536 m / kPlayer，前瞻 kLive |
| 存活的敌人 / NPC / 载具 | `AddUnits`：`VisitLockPoints`（heli.cpp）遍历所有阵营未死对象的锁定点，按块去重，只取物理窗口内的块 | 0（脚下那块）/ kLive |
| 爆炸弹落点 | `AddShells`：不再按类名单判断，改用 blastsound 的规则——命中带范围伤害（core+0xAF4 & 0x10）或爆炸 / 冲击半径 > 0（+0x788 / +0xA20）。制导导弹每帧按切线重新外推，越近越准 | 48 m / kShell |
| 被替换的镜头（M 地图、Tempest 电视、摄像机自由飞行） | `AddCamera`：map.cpp `MapShownView` 给出这一步实际显示的眼点和注视点，视线与最终地面求交（最远 8 km），不相交就取注视点 | 512 m / kCamera |
| 支援呼叫目标点 | `StreamWorldHoldLocal`：support_dispatch 的 Plan（房主）、提交请求与离线规划（呼叫方）保持 180 s；BarrageStart / UltimateStart / BlackholeStart 保持 60 s。同一点再登记就续期，最多 64 个 | 256 m / kShell |

- **非爆炸弹不算**：步枪弹、激光、火焰只命中、不挖坑。给空中每发子弹都建块，会把士兵脚下的块从池里挤走；子弹穿过一块没铺的地面也不改变任何东西。
- **活物的块不回收**：单位所在的块，以及玩家 / 探针钉住的块，一起作为 `Plan` 的 pinned。单位的块不进 `SWLATE` 延迟统计，这一项只统计探针驱动的关注点。
- **预算不足**：`Plan` 先回收没有人站、也没有关注点要的块。仍有块分不到槽（`unmet`）时，每 10 s 记一行 `STREAMWORLD over budget`，内容是缺几块、钉住多少块（其中玩家的、单位的各多少）、关注点数和累计帧数。不做休眠（§7.3 第 2 步留待以后）。实际物理窗口最多 4×4 = 16 块，池有 30 槽，正常游戏不会触发；探针把槽数限到 9 时可能触发。

**物理步前铺块**（`BeforeStep`）：

- 原版瞬移的入口很多，统一处理的点选在物理步前，而不是逐个瞬移入口。
  - `0x11B9870`（角色控制器 setTransform 的转跳）有 10 个调用点：`0x47A91A`、`0x5705A0`（`0x5701B0` 把人放下车 / 换座）、`0x574EB5`、`0x57522F`、`0x578E63`、`0x579F5F`、`0x57B187`（乘坐状态的下车）、`0x57BABA`、`0x5835EC`、`0x60AD8E`。
  - 载具的重生和脚本搬移改的是刚体，走的是 Havok 的 setPosition，不经过这里。插件自己也会 warp。
  - 所以没有单一的「写位置」入口，钩各个入口总会漏掉一些。
- 但这些写入都发生在物理步之前。System::update（`0x1198DA0`）每个 tick 步进两次，都调用 `0x11AD780`：
  - `0x1199359`：对象更新（slot 5，`0x119940D`）之前；
  - `0x1199479`：对象更新之后。
- 插件把这两个调用改到 `StepHook`，`perf_probe.cpp` 在 kLast 照常叠在上面。每次步进前：
  - 读玩家和玩家载具的当前位置。脚下的块已经 live 时，代价是两次读。
  - 不 live 时，用上一 tick 的全部关注点加上这两个站立点做一次只含站立块的 `Plan`，再走 `LayStanding`，当场同步建块并发布。
- 结果：无论谁、在什么时候移动了玩家（对象更新里的下车 / 重生 / 脚本 warp，或者插件 tick 里的 `WarpHuman`、探针），物理步都踩在已经铺好的地面上。
  - 插件 warp 前的 `Arrive` 保留，它只是让同一件事在本 tick 更早发生，走的仍是 `LayStanding` 同一条路。
  - 计数记在 `status` 和每分钟汇总里：`N laid at once (M before a physics step)`。
- 两个调用点要么都钩上，要么都不钩：任一处改不了，流式地面整体不安装，记一行日志。

**块状态事件**（给「物件随块流式」用，`streamworld_net.h`）：

- **线格式**：TDIG v9 新增两种 kind。
  - kind 12 `state`：房主 → 全体。
  - kind 13 `report`：客人 → 房主。
  - 事件格式：`{u32 seq, u16 channel, f64 x, f64 z, u16 size, data ≤ 256 B}`，所在块由 x、z 推出。
- **编号**：和挖坑用**同一个房主序号**（`NextSeq = max(挖坑 head, 状态 head) + 1`），所以全房间对挖坑和状态事件的先后顺序一致。
- **同步**：
  - 后进房 / hello / ask 时，房主在整表之后逐条补发状态事件。客人按 seq 去重，只收自己缺的。
  - hash 消息扩到 32 字节，带上状态事件的 count、head、hash，对不上就 ask。
  - 新 run 时清空，并调用各 channel 的 `clear`。
- **游戏侧接口**（`streamworld.h`，游戏线程）：
  - `StreamWorldRegisterState(channel, apply, clear)`：安装时调一次。channel 取 `StateChannel`，物件已预留 `objects = 1`，新模块往枚举里加，号码不复用。
  - `StreamWorldPostState(channel, x, z, data, size)`：房主（含离线）编号、应用并广播，返回 seq；客人上报给房主，返回 0，等房主编号后的事件回来再应用。规则和挖坑一样，客人不先行应用。
  - `StreamWorldStatesIn(channel, bx, bz, visit)`：按房间顺序列出某块的事件，块重新铺上时用它重放。
  - `apply` / `clear` 在流式锁之外调用，回调里可以再 Post。
  - 每局最多 2^18 条，超出的新事件拒收并记日志。
- **离线测试**：`streamworld_net` 覆盖以下场景：
  - 线格式与各种拒收；
  - 和挖坑共用序号；
  - 客人上报后由房主编号；
  - 按块按序列出；
  - 丢包后由 hash 轮修复；
  - 后进房；
  - 新 run 清空。

### 11.13 第七次实机（牵引局）：两条判据不稳，改判法（2026-12-14，改后未实机）

第七次实机的牵引局里，瞬移 4/4 都过了，但有两条判据报 FAIL。两条都不是流式地面本身的问题，是判据本身不稳。

**内存：一圈 +64.4 MB**

- 各圈增长依次是 -0 / 64 / -0 / 0 / 5 MB。
- 逐行看 `commit` 字段，这 64 MB 是在 `[21:02:05.282]` 一次涨上去的（+63 MB）：
  - 同一刻有一帧 159 ms 的 SLOW FRAME；
  - 前后 1 s 内没有任何 `SWPUB`（这期间 pubs=0）；
  - 同一秒里写日志的是 JET、TARGETGRID、PERFHUD、SOUND。
- 这一圈 15 次发布：按实测单次重发布 0.84 MB 算是 12.6 MB，`SWPUB grew` 实际合计 11.2 MB；第 3、4 圈同样发布 15、14 次，净增长约为 0。
- 结论：是游戏其他部分一次性占了约 64 MB 的块，不是流式发布涨的。大小像是某个分配器一次扩一整段。建筑探针那次一次性 +62 MB 也是同一量级。

**参考坦克：离地 0.1542 m，期望 0.144 m**

- 坦克等满 10 s 时仍在晃，0.5 s 内移动了 6.2 cm（still=0）。拿一个还没停稳的读数去比，结果不可信。
- 期望值 0.144 写死成原版平地上的值，也不对：前几局流式参考车量到的是 0.139–0.164。

**落后 62.8 m / 镜头偏 74.3 m：kJump 没有计入统计**

- 采样从 `SWTOW at the start` 起，t 也从这里重新计时；4 次 warp 都发生在这之前。
- 最大值出在 t = 38–84 s，都正好落在长帧上：
  - 镜头偏 74.3 m 那个样本前一帧是 289.5 ms（PERFHUD 0.5 s 内只有 5 帧）；
  - 落后 80 m 的样本前后都是 40–160 ms 的帧。
- 原因：牵引每 tick 把士兵 warp 到旧的 s，然后 s 往前推 speed × min(0.1 s, 帧长)；读到的位置可能还是上一次 warp 后物理步跑出来的结果。所以「落后」最多约等于两个 tick 的行程，镜头平滑也按帧追。在 400 m/s 下，一帧 0.2 s 就是 80 m。
- 这局 24 个敌人加一架战斗机在 1 km 内交战，帧比前一局抖得多。

**改法**

`src/streamworld.cpp` 探针：

- 平稳判定收紧：8 MB / 15 s，并且 hold 至少 30 s（`kLeastHoldMs`）。
- 下落等待从 10 s 延长到 20 s。仍没停稳就记 `SWDROP retry`，删掉坦克重放，最多 3 次，之后记 `SWDROP fail`。没停稳的读数一律不拿来比。
- 参考车不再和 0.144 比，只断言落在 [0.12, 0.17]（行里加 `ride_lo` / `ride_hi`）。其余各块照旧按本局实测 ride / cos(坡度) 比。
- `SWPROBE` 增加两个字段：
  - `lead`：跑道点领先「上上次 warp」的距离；
  - `tick_ms`：采样前后三个采样间隔里最长的 tick。

`tests/autopilot/streamworld_analyze.py` 分析器：

- **内存**：
  - 第 2 圈起，各圈 |增长| 的中位数 ≤ 8 MB；
  - 除去最大一圈后的总和 ≤ 32 MB；
  - 最大那一圈里各次发布自身的增长（`SWPUB grew` 之和）≤ 32 MB。
- 报告里单列：
  - 最大一圈，以及「发布次数 × 单次重发布增量」作对照；
  - 飞行中最大的一次内存台阶：时刻、1 s 内有没有发布、那一秒有哪些模块写了日志。
- 第 2 圈起每圈都涨的泄漏照样判红；一次性台阶只报告，不判。
- **牵引**：p99(`tow_lag − lead`) ≤ 10 m；镜头偏移 − speed × `tick_ms` ≤ 30 m。原始的 p99 落后和最大镜头偏移照报。
- **hold**：不足 30 s 判红。

拿第七局日志重跑分析器：内存判据通过，最大台阶定位在 +63 MB @21:02:05.282、无发布；参考坦克判 FAIL（still=0，改后的探针会重放）；hold 10.7 s < 30 s，判 FAIL；牵引这一项因为旧日志里没有 `lead` / `tick_ms`，判 FAIL（字段缺失也算红）。

### 11.14 物理窗口外的弹体接管（2026-12-14，§7.4 第 3 条的实现，未实机）

**问题**：窗口外没有地面，也没有碰撞，流式块只铺在 `WindowRect` 里。落点在窗口外的爆炸弹会一直往下飞，穿过「本该有地面」的位置，直到寿命耗尽，既不爆也不留坑。

**判定**：纯逻辑 `sw::FarShellCall`（`streamworld_logic.h`）。每帧 `AddShells` 对每发会爆的弹体（判据同 §11.12）都用 `PredictImpact` 算一次落点：

- 没算出落点，或落点在窗口地面上 → `kLeave`：交给游戏照常处理（原版爆炸、伤害，以及 terrain_destruct 的 blast 挖坑），落点作为关注点。
- 落点在窗口外，而且「本步内落地」或「下一步位置越出 Havok 世界的边（|x| 或 |z| > half）」→ `kTake`。
- 落点在窗口外，但还要飞一阵 → `kWait`：它仍在窗口里飞，途中撞上什么照原版处理。窗口外的落点不作关注点，那里也铺不了块。

**接管**（`TakeShell`）：

- 删弹走 `0x118A1B0`，即 `edf41c::DeleteObject`，只置 `+0x18` 的 bit 4。已置位的弹不再处理，它的链表节点稍后才摘掉。
- 弹坑参数取弹的 GDI（core+0x730）：
  - 半径 +0x58，即 core+0x788；
  - 伤害 +0x50，即 core+0x780；
  - 破坏标志 +0x60，即 core+0x790。
  - 与它在窗口内爆炸时 `0x542860` 拿到的一样，深度同样走 `terraindig::CentreDepth`（ini scale / damageRef，硬度 0）。
- 只有房主（含单人）把 `{落点, 半径, 深度, 落地时刻}` 放进 `sw::FarShells`（最多 1024 条，满了计数并拒收）。
- 客人只删自己机器上的那份副本。同一发弹在房主那份上算出坑，房主的事件再挖到客人这里，与 §11.11 中爆炸 / 熔化只由房主挖的规则一致。

**到时刻**：

- terrain_destruct 的 tick 在处理 blast 的同一处调用 `StreamWorldFarShells(!refused)`，取出已到时的项，由房主 `DigAt` 写成改动事件（TDIG kind 6，带房主编号，广播给全房间）。
- 房间检查拦下时（`RoomRefuses`），到时的项一律丢掉，不挖。
- 改动表就是地面的真相：块以后铺到那里（窗口随原点搬移过去，或者窗口本身更大时），`BuildBlock` 从改动表读出的地面就带着这个坑。

**伤害规则**：

- 不结算伤害，只针对窗口外没有被模拟的对象。§7.4 第 1 条要求窗口外不存在活的物理对象，爆炸在那里也找不到任何人。
- 落点在某个玩家的窗口内时，弹不接管，由拥有该窗口的机器照常结算（原版爆炸）。
- 现在还没有原点搬移，所有机器的窗口都是同一个（原点相同），「别人的窗口」和本机窗口重合，所以只判本机窗口就足够。
- 原点搬移做出来后，全房共用一个原点，各机窗口相同；搬移途中新旧两个原点的窗口都算数，「落点在任一成员窗口内」因此成立（§14.3，离线用例 `tests/streamworld_origin_test.cpp`、`tools/streamworld_check.cpp`）。

**探针**：`probe streamworld far [DIST]`，默认 5000 m；racetrack 在 4 次 warp 之后、开飞之前也自动跑一次。

- 从玩家头顶 300 m 向 +x 方向 DIST m 处吊射一发自己的「弹」，10 s 落地。这发弹在 `AddShells` 里和游戏弹走同一套 `FarShellCall` / `TakeShell`，只是不删游戏对象。
- 接管时记 `SWFAR take`，记下落点、改前的地面，以及改前该块 build 在落点的样本。
- 落地 1 s 后判 `SWFAR done ok=1`，要求同时满足：
  - 改动表在落点有一条房主事件（seq）；
  - 地面至少降低了一半深度；
  - 该块重新 build 后落点样本变低，相当于「飞过去后坑还在」（离线等价物：块铺上时用的就是这份 build）；
  - 该块在窗口外。
- 40 s 内没有完成就记 `SWFAR fail`：TerrainDestruction 关着时远处的坑没人挖，也会走到这里。
- 分析器把 `SWFAR done ok=1` 列为必需项。
- 「真的飞过去看坑」要等原点搬移：现在窗口 ±2048 m 固定，5 km 外的块铺不上。

**离线**：`tools/streamworld_check.cpp` 的 `FarShellTests`：

- 5 km 吊射以 60 Hz 步进，在越出 Havok 边之前的最后一步接管，落点仍是 5 km；
- 落点在窗口地面上的不接管；
- 落在边缘 100 m 空带的，落地那一步接管；
- 没有落点的不接管；
- 原点移过去后同一落点不再接管；
- 队列按落地顺序取出、每条只取一次、有容量上限、不挖坑的弹不入队；
- 事件挖到远处地面后，该块的 build 带上了这个坑。
**实机探针的射法（2026-12-22 改）**：窗口从 25 块扩到 100 块后，原来「从玩家处 10 s 平射到窗口外 1.5 km」变成 71.7 km，途中撞上窗口内的山，落点仍在窗口地面上（`SWFAR fail: the shot lands on the window's ground`）。产品判定没有错。现在用 `sw::LobPast`：从窗口边内 3.5 km 起射，落到边外至少 1.5 km，先用 `PredictImpact` 确认落点在窗外。要证明的事不变：窗外的爆炸弹被接管并挖坑。改后未实机。

### 11.15 第八次实机（虚拟关注点 / 牵引各一局）：dig 2 未覆盖、远射「晚 1 s」、镜头判据（2026-12-14）

**dig 2「从没在块被回收后再经过」**：

- 不是回收或重放出了问题，是测法没覆盖到。
- 两局 dig 2 都在 (260, 1000)，块 (0,0)。挖时块已经 live（`SWDIG ... live=1`），5 次经过都是 `recycled=0`。
- 同一局 over budget 行写着「the living units' 5–6」：9 个槽里有 5–6 个被存活单位脚下的块占着（§11.12 起单位的块 held，不回收）。块 (0,0) 一直有单位，整局没被回收，这条判据无从满足。dig 3 / dig 4 所在的块都回收过。
- 改法：探针到挖坑时刻，如果坑所在块是 live 或在上一 tick 的 held 集合里（单位、玩家、hold），就把这个坑沿赛道往前挪 512 m 再判，最多 16 次，每次记 `SWDIG moved N`。保证坑落在没有常驻关注点的块里。
- 分析器仍然要求每个坑至少有一次 `recycled=1` 的经过。没有的照旧 FAIL，并注明「not covered：块挖时 live / laid 且之后从未回收」。

**远射「落地后 1004 ms 才挖」**：

- 是报数的问题，不是挖得晚。按日志：take 于 12.104，t=0.93，应在 13.034 落地；`SWDIG far=1` 在 13.054 就挖了，晚 20 ms，即一帧。
- 1004 ms 是 FarStep 的判定时刻：原先固定在落地后 kFarDugMs = 1 s 才判，`late_ms` 记的是判定时刻减落地时刻。
- 现在 `StreamWorldFarShells`（terrain_destruct 每 tick 调一次）在挖到探针这一坑时记下挖的时刻，以及这一 tick 的帧长（距上次调用）。FarStep 挖完即判，记 `late_ms`（挖的时刻减落地时刻）、`frame_ms`、`same_frame`（late ≤ 该帧帧长）。`ok` 要求 `same_frame=1`。
- `TakeDue` 在第一个时刻 ≥ 落地时刻的 tick 就取出，所以本来就是「该弹在游戏里会爆的那一帧」挖坑，不会更早也不会多等一帧。落地后 1 s 仍没挖到才判 fail。

**牵引时镜头「超出一 tick 行程 20.2 m」，按现判据算通过**：

- 判据是 `cam − speed × tick_ms ≤ 30 m`，其中 tick_ms 取样本前后 tick 中最长的。
- 依据是第八次牵引局的实测：
  - tick < 40 ms 的 1008 个样本，镜头离士兵的水平距离中位数 3.5 m，最大 5.8 m（第三人称镜头的水平臂长）；
  - 超出的样本都挨着长 tick：40–80 ms 那档最多 51.4 m，80–200 ms 那档 64.1 m，>200 ms 那档 66.9 m；
  - 换算下来都不超过两个 tick 的行程加臂长。镜头取的是士兵上一帧的位置，插件又在本帧把士兵沿赛道瞬移一次，所以镜头最多落后约两 tick。
- 30 m 的余量 = 臂长约 6 m，加上不到一个额外 tick 的行程。
- 这个「两 tick」是从数据推出来的，没有逆向确认镜头更新与牵引瞬移在帧内的先后顺序。若要收紧，应先逆向确认，再把判据改为 `cam − 2 × speed × tick_ms ≤ 10 m`。

### 11.2 依赖原版地面坐标的测试场物件（供运行时决定怎么贴地）

原版地面是 y 约 0 的平地（M045 任务点位的 y 在 -6..16 之间）；流式地面的高度是 `streamworld_logic.h` 的 `Height(x, z)`（下表用同一算法的 Python 移植，与 `streamworld_check` 的金标值逐位一致）。安装侧不改任务脚本坐标：点位来自原版 `MISSION/EDF6/M045/MISSION.RMPA`，由 `testrange/gen.py` 安装时按 `layout()` 选点（选点条件含「y 与出生点相差 < 4 m」，是按原版平地选的），只有运行时知道铺了哪些块，由它逐点贴地。

受影响的物件：
- 玩家出生点（RMPA `プレイヤー`，x -252 z 225）：原 y 0.7，`Height` 10.1（+9.4 m）。
- `RangePlace` 的载具、靶位：全部取自下表的 RMPA 点位（载具位 30–450 m 内、敌位 180–450 m、远位 > 450 m，最远离出生点 1014 m）；靶位在原 y 上被 `rmpa.raised(TARGET_AIR / PRIMER 高度)` 抬高，贴地后要按「地面 + 抬高量」。
- 后方机场（`src/combined_arms_logic.h`）：跑道中心 (0, -1240) `Height` 15.1，两端 (±400, -1240) 为 17.4 / -2.8（东西差 20 m，不是平地）；CSAR 降落点 (280, -1320) `Height` 7.2（代码写死 y = 12，高出地面 4.8 m）；返回点 (-80, -1345) 11.3；(0, -1340) 15.5；范围 x -440..440、z -1400..-1160。机场上原版地面带的物件随原版地面沉走，运行时如要机场需自己铺。
- 前进 FARP (180, -390) `Height` 2.0，前进集结 (-50, -395) 2.8，(0, 0) 1.1。
- 前进机场 / 远程机场（`kForwardZ = -3000`、`kFieldPad (120, -3260)`、`kStrip (320, -2380)`，`kRearShift = -6000`）在地图边缘之外，本表未算，运行时用同一函数取。

**平整区（已实现）**：`streamworld_logic.h` 的 `kLevelAreas`（世界坐标矩形 + 羽化宽度 + 目标高度，羽化按两轴里较远一轴的距离做 smoothstep），`Ground(x, z)` = `Height` 叠上平整区，`Edits::Sample` / `FinalGrid` / 落点外推都读它；权重截成 2^-16 后整数混合，跨机器逐位一致（`streamworld_check` 的 Levels 段有金标点）。测试场两块：后方机场 x -440..440、z -1400..-1160 平整到 12 m（CSAR 降落点写死的 y），羽化 200 m；出生区 x -340..-160、z 110..315 平整到 0.7 m（出生点原 y，origin.y 因此约为 0，游戏 y 与世界 y 基本一致），羽化 120 m。下表的 `Height` 是未平整的基础高度，平整区外的点位仍差几米。

M045 的 48 个点位（x、z 取整；原 y、`Height`、差，单位 m）：

| 点位 | x | z | 原 y | Height | 差 |
|---|---|---|---|---|---|
| プレイヤー | -252 | 225 | 0.7 | 10.1 | +9.4 |
| プレイヤー2 | -255 | 228 | 0.8 | 10.2 | +9.4 |
| ヘビータンク1 | -376 | -99 | 0.8 | 1.2 | +0.4 |
| ヘビータンク2 | -250 | -116 | -0.0 | 4.5 | +4.5 |
| ヘビータンク3 | -126 | -113 | 0.2 | -1.5 | -1.8 |
| ヘビータンク4 | -524 | -2 | 3.1 | -0.3 | -3.4 |
| タンク1-1 | -329 | -55 | 0.8 | 2.8 | +2.1 |
| タンク1-2 | -411 | -52 | 1.0 | 0.3 | -0.7 |
| タンク2-1 | -180 | -93 | 0.2 | 4.0 | +3.8 |
| タンク2-2 | -264 | -79 | 0.3 | 5.2 | +4.9 |
| タンク3-1 | -58 | -98 | 0.2 | -1.8 | -2.0 |
| タンク3-2 | -160 | -121 | 0.2 | 0.5 | +0.3 |
| タンク4-1 | -557 | 19 | 3.7 | -1.3 | -5.0 |
| タンク4-2 | -477 | 21 | 4.7 | -1.2 | -5.9 |
| 撤退部隊1 | -281 | 156 | 1.2 | 7.5 | +6.3 |
| 撤退部隊2 | -281 | 186 | 1.2 | 8.6 | +7.4 |
| 撤退部隊3 | -277 | 167 | 1.2 | 7.9 | +6.7 |
| 撤退部隊4 | -313 | 123 | 1.2 | 5.8 | +4.6 |
| 撤退部隊5 | -334 | 180 | 1.2 | 7.0 | +5.8 |
| 撤退部隊6 | -331 | 153 | 1.2 | 5.9 | +4.7 |
| 逃げる部隊の視線 | 224 | 471 | -1.6 | 6.3 | +7.9 |
| 撤退戦車1 | -244 | 139 | 0.8 | 6.5 | +5.7 |
| 撤退戦車2 | -301 | 155 | 2.0 | 7.7 | +5.7 |
| 撤退戦車3 | -366 | 131 | 1.6 | 4.2 | +2.6 |
| 撤退部隊7 | -382 | 155 | 1.6 | 2.5 | +0.9 |
| 撤退部隊8 | -355 | 121 | 3.6 | 5.3 | +1.7 |
| 軍曹 | -272 | 184 | 0.6 | 8.6 | +7.9 |
| グリムリーパー | -287 | 191 | 0.8 | 8.6 | +7.8 |
| レールガン1_01 | -273 | 131 | 0.7 | 6.6 | +5.9 |
| スプリガン | -684 | 579 | 0.8 | -3.7 | -4.4 |
| 歩兵1 | -309 | -50 | 0.4 | 3.2 | +2.8 |
| 歩兵2 | -257 | -49 | 0.0 | 4.4 | +4.3 |
| 歩兵3 | -168 | -70 | 0.9 | 4.0 | +3.1 |
| 歩兵4 | -216 | -88 | 0.2 | 4.9 | +4.6 |
| 歩兵5 | -107 | -89 | 0.7 | -0.6 | -1.3 |
| 歩兵6 | -379 | -42 | 0.8 | 0.8 | -0.1 |
| 歩兵7 | -424 | -14 | 1.1 | -1.2 | -2.3 |
| 歩兵8 | -86 | -94 | 0.2 | -0.9 | -1.1 |
| 遠景カエル郡 | 0 | 0 | 0.0 | 1.1 | +1.1 |
| 歩行要塞 | -648 | -554 | -1.0 | -4.2 | -3.2 |
| 敵1_07 | -373 | 77 | 0.2 | 3.0 | +2.8 |
| 敵2_02 | 68 | -688 | -6.0 | 3.6 | +9.6 |
| 敵2_03 | 350 | -592 | -0.8 | -5.5 | -4.7 |
| プレイヤー用レールガン01 | -228 | 8 | 0.8 | 3.5 | +2.8 |
| プレイヤー用レールガン02 | -296 | 13 | 0.5 | 4.7 | +4.2 |
| プレイヤー用レールガン03 | -586 | 101 | 6.1 | -3.1 | -9.2 |
| 降下ポッド3_01 | -1028 | -70 | 16.0 | 13.0 | -3.0 |
| 降下ポッド3_02 | -1028 | 137 | 14.0 | 2.2 | -11.9 |

## 12. 现状：试炼场的流式地形（2026-12-21）

第 9–11 节里的 30 块、`IG_HEIGEN601`、make_streamworld.py、`EDF6_STREAMWORLD=1` 和 ini `StreamWorld` 是当时的做法，已由本节取代。

### 12.1 地图与安装

普通测试场选择 M045 平原时，以及新品测试场，使用独立的 `AF_STREAM_RANGE`。普通战役和对战预设保留原地图。运行时从 `Mods/MAP/AF_STREAM_RANGE.STREAM` 识别地块池，地图文件由 `pylib/streamworld.py` 从玩家的游戏归档生成，安装和卸载由 `testrange/gen.py` 通过独立的 streamworld 归属记录管理。

每块边长 1024 米，网格间距 4 米。新安装有 100 个槽位，其中 95 个铺地、5 个画远景（`docs/notes/streamworld-data.md` 第 10.6 节），共用地形采样规则，绘制与碰撞使用同一份高度数据。出生点先铺，随后根据人物、载具、视野和移动方向加载周边地块。普通测试场的原版摆放点重定位到平整区域，保留朝向。试炼地图的碰撞体和改动由地块池维护，不参与静态地图二次烘焙。

### 12.2 运行范围

地形按坐标生成，地块离开后可以回收再用。流式地图载入时插件自动把物理世界建成 ±65636 米（真实地点 ±20580 米，即它自己的数据范围），高 32768 米，与 ini BigWorld 无关（`src/bigworld_logic.h`），其它地图仍是 ±3000 米。真实地点见 `docs/notes/streamworld-data.md` §4.10。程序地形上玩家离原点超过约 32.8 公里时，房主让全房一起换原点（§14），所以没有固定边界；真实地点不换原点。地面改动按块回放，网络协议为 TDIG v10，房间协议 66（见 §11.11 和 `src/mod_room.h`）。

### 12.3 多人分散与留守战斗

在联机试炼场选 M045 平原。各端使用同版插件、同一份试炼场地图。重新生成试炼场后有 95 个铺地槽位；同一时刻有人、有单位的地块超过 95 个时，按离关注点的远近取舍，并记一行 `STREAMWORLD over budget`。STREAM 文件不同的机器进不了同一个房间。

各端从任务阵营表读取角色脚下的位置，额外收集玩家所乘的载具和大型单位的锁定点。已占用地块优先于视野与预加载。同一块上的多个角色共用一个槽位。远端玩家换乘或传送后，在物理步前补铺地面。所有机器以试炼场固定出生高度计算地形原点，避免晚加入或出生点已被炸出坑时出现垂直偏移。

只要任务仍在运行，玩家都离开某个战区后，活着的怪物、NPC 与载具仍保留原对象，继续执行游戏的 AI、射击和伤害同步。回到战区不会按离开前的清单重新生成单位。任务脚本原有的撤退、刷兵和休眠规则仍然有效。没有实现关房后的离线推演，也没有物理窗口之外的战斗（窗口放宽到 ±65 公里后，一局里的单位都在窗口内）。

### 12.4 验证

- `tests/autopilot/bigworld_run.py`：全部实机验收一条命令（§14.7）。
- `tests/test_bigworld_mission.py`：45 关的脚本、点位、任务行和图钉（见 §12.5）。
- `tests/autopilot/streamworld_run.py --battle <地点>`：进该地点自己的任务，离开战区再回来，自动判定。

- `tools/streamworld_check.cpp` 验证高度、接缝、地块调度、地形改动和重复生成。
- `tests/streamworld_net_test.cpp` 验证房间内的同步、重传和中途加入。
- `tests/autopilot/drive.py` 在新品测试场运行 `probe streamworld racetrack dist=21500 speed=375 slots=16 digs=2 tow=1`，检查日志中的 STREAMWORLD、SWDROP、SWJUMP、SWTOW 和 SWRUN。跑道里程是累计路程。
- 日志中的物理窗口、地块加载延迟和现场落地检查需结合具体机器判读。

### 12.5 真实地点的任务（2026-12-22，离线验证，未实机）

**进入**：任务包「EDF6VehicleCrew 测试场」最后 45 行，键 `EDF6/AF_PLACE_<ID>`，脚本地图名 `app:/Map/AF_PLACE_<ID>.mac`。世界地图按这个键把图钉放在真实地点（`pylib/worldmap.py` `place_key`、`src/worldmap.cpp`）；其它 `EDF6TR_` 键仍在东富士。行只往后追加：`edf5campaign/pack_layouts.json` 记着上一版的行，数据缺失的地点保留一行锁定的占位，后面地点的行号不会因此移动。

**内容**：点位和敌人类型由 `tools/bigworld_plan.py plan` 在真实地面、楼的轮廓和树上选定，写进 `edf5campaign/places.json`；各机安装时由 `tools/bigworld_mission.py` 生成同样的脚本和 RMPA。点离水面、墙和树的净空见该文件的 `START` / `GROUP_CLEAR`，空中点在周围最高地面以上 110 m。四处阵地在 ±2048 m 以内。胜：敌人全灭；负：全员阵亡（AsCommon 的事件）。

**常驻的中央**：真实地点载入时，中央 16 块（±2048 m，`kCoreLo..kCoreHi`）在活动开始的头几帧同步铺完（玩家脚下的先铺），之后一直占着槽位，所以脚本刷出的敌人和载具脚下总有地面。其余槽位照旧按关注点分配。中央以外新出现的单位，由物理步前的铺块负责（`standing`）。

**寻路**：每个地点有自己的 `AF_PLACE_<ID>.NAVMESH.HKT` / `NAVMESH_H.HKT`（`docs/notes/streamworld-data.md` §11）。插件在原版取导航文件名的函数（EDF.dll+0x18F9A0 的四个调用点）把基础地图的名字换成地点的，日志 `STREAMWORLD navigation (small|big agents)`。楼和树不挖进网格，而是运行时障碍，倒了就让开。只有房主跑 AI，所以它不进房间指纹。走位判据 `SWPTEST path inside=0` 见 `docs/notes/streamworld-props.md` §7。

**联机**：房主按脚本刷怪，单位走原版同步；地形改动和塌楼走 TDIG。客人发出的挖地和状态报告带自己那份地面的数据哈希，与房主不同就被拒收；正常情况下这种机器在进房时就被指纹和任务包摘要拦下了。

**数据出处**：`docs/notes/streamworld-data.md` §1、§6、§9.1，声明全文 `data/worldmap-sources.txt`；每关简介末尾也写了来源。

#### 离开战区再返回

仅限离线、Debug=1。测试插件命令 `probe streamworld away` 在地图加载后等待 14 秒，使用游戏传送把步行角色送往窗口另一角，30 秒后送回；再过 20 秒又送出去，1 秒后送回（量走了马上回来时近处的楼和碰撞缺多久，`SWPROP return`，`docs/notes/streamworld-props.md` §7）。第一次送回后 2 秒内朝四个方向各走 500 毫秒，看人是否被楼卡住（`SWBATTLE nudge moved= ms= walked= ticks= ground= flags= at=`；`walked=` 是真正被走路链取走的 tick 数，0 表示探针没推到人，另行报错）。四段都走完、`SWPROP return` 已写、战场又清点过一次后记 `SWBATTLE over`，脚本以它为结束；只等到 `SWBATTLE return` 就收会漏掉后两段（第 8 轮）。

走法是写移动摇杆 `human+0xD50`（在 `0x573B72` 调 `0x56D350` 处取走，`src/sidecar.cpp ProbeWalk`），与手柄输入同一条链。不能写走路控制器速度 `+0x6B0`：它是「携带速度」，`0x11B9890` 着地那一支每步把它清零，站在地上写 5 m/s 只有一个 tick 生效，正好 5 ÷ 60 = 0.08 m（第 7、8 轮的 `moved=0.08`，人并没有被卡住）。空中牵引（`tow=1`）不受影响。

`probe streamworld stop` 结束正在跑的探针（`SWRUN stop: asked`，没有在跑的记 `SWRUN idle`）。`bigworld_run.py` 在一段没有正常结束时，于同一任务的下一段开始前发它。

每两秒的 `SWBATTLE` 记录列出实际位置、友军与敌军数量和血量。联机时拒绝这个传送命令。

2026-12-21 的单波测试以 stress:1 为基础，巨蚁 180 只，等级倍率 1，首次延迟 3 秒，间隔 300 秒，关闭空中增援。测试窗口内没有第二波。角色从约 (−252, 225) 移至 (4720, 4720)，距离约 6.70 公里。

| 时刻 | 角色位置 | 巨蚁存活 | 友军存活 | 友军总 HP |
|---|---|---:|---:|---:|
| 离开后首次采样 | 远端 | 162 | 53 | 15775 |
| 约 28 秒后 | 远端 | 48 | 53 | 15630 |
| 约 30 秒后 | 返回 | 43 | 53 | 15620 |

离线房间测试覆盖一主两客，检查分散玩家与无人留守战区的地块优先级、晚加入、地形高度、事件丢失修复和重开。真实双机仍需在同一任务内分别远离、返回并比对同一批单位的战果。

## 13. 渲染块换自己的网格和材质格（2026-12-22，静态逆向 + 离线验证，未实机）

`chunk` 的网格表：数据指针 +0x170，个数 +0x180，每个网格 0xA0 字节。运行时给每片（128 m）换上自己的网格表：地面、水、路面、标线，共用这一片的顶点缓冲，各有索引缓冲。

| 网格偏移 | 含义 |
|---|---|
| +0x08 | 索引缓冲 wrapper |
| +0x30 | 材质格边长（2 个 f32） |
| +0x38 | 每边格数（2 个 u32） |
| +0x40 | 材质格角点（模型 x、z，2 个 f32） |
| +0x48 | 标志：0x404（4 层）/ 0x808（8 层） |
| +0x4C | 着色器序号：3（4 层）/ 4（8 层） |
| +0x50 | 材质格 wrapper（结构化缓冲） |
| +0x78 | 层表 wrapper |

- wrapper 0x28 字节，内部指针在 +0x20。结构化缓冲用 `0x1116820` 建（先 `0x1116740` 初始化），设备取 `EDF+0x2136FF0`；最终走 ID3D11Device 的 CreateBuffer / CreateSRV（`0x113F520`）。
- 材质格一条记录 0x50 字节：u32 层表序号、12 字节不用、四个角各 16 个权重。
- 释放（`0x113F4B0` → `0x113EE60`）按线程分两路：游戏线程进延迟队列，渲染线程立即放。所以缓冲只在游戏线程放。
- 地面三角形的绕向是 A(0,0) B(1,0) C(0,1)，叉积朝下；模型的绕向相反。
- FMB 渲染块只由近相机画（远相机那一遍不画）。`ViewDistance` 默认 −1 时近相机的远裁剪面不小于 20000 m，所以远景块不用改相机。
- umbra 接受的坐标和半轴都不超过 1e5，32768 m 的远景块在范围内。

## 14. 走出物理窗口：宽盒子与原点搬移（2026-12-22，离线验证，未实机）

代码：`src/streamworld_origin.h`（纯逻辑）、`src/streamworld.cpp`（`DecideShift` / `ShiftOrigin`）、`src/streamworld_shift.cpp`（动两个 Havok 世界和游戏对象）、`src/origin_shift.h`（插件各模块自己存的局部坐标）、`src/plugin_net_logic.h`（`OriginTag`）、`src/bigworld_logic.h`（盒子尺寸）。

### 14.1 ±10000 掉穿的根因（静态）

- **边界不参与量化（H）**。`world+0x4F0 / +0x500` 的全部用处：构造 `0xDA2A63`、getCinfo `0xDAB573`、`0xE51FA7` → `0xE53330`（扩展 AABB 是否在界内）、`0xE52207`、步进上下文拷贝 `0xE654A6`、shiftWorld 的收尾。没有一处按边界算 16 位格子；`world+0x540` 是求解器信息。所以 §0.4、§10 原来猜的 int-space 量化不成立，`docs/re/bigworld-re.md` 的「步长约 0.3 m」也作废。
- **当时掉的是什么（H，提交 79bcaca9 的说明）**：测试场出生点旁那架空的玩家喷气机，y 1 → −188 → −749，离边界很远。
- **能解释它的机制（M）**：飞机刚体是 1 cm 的盒子，一步能穿过零厚度的网格地面（后来由 `HoldOffGround` 挡住，提交 0fe0c984），再加上移动范围夹紧（`0x5A9E50`，§11.5）。12-14 的探针在同样的 ±10000 下停坦克 3.5 分钟不下沉，与此一致。
- **结论**：放大边界本身不会让载具掉穿（M；缺当年同一版插件的复跑）。没有加延迟、重试或特例。
- **精度**：float 间隔在 8–16 km 为 1 mm，到 32 km 为 2 mm，到 65 km 为 4 mm。

### 14.2 规则

| 地图 | 盒子半宽 | 高 | 原点 |
|---|---|---|---|
| 流式地图（程序地形） | 65636 m | 32768 m | 会搬 |
| 真实地点 | 20580 m（数据 ±20480 m 加余量） | 32768 m | 不搬 |
| 其它地图 | 3000 m 或 ini BigWorld | 同半宽 | 不搬 |

- 盒子要不要改，看两个世界自己的边界（`world+0x4F0` / `+0x500`，§3.1），不看插件上次写了什么。尺寸不同就地改写这两个字段，世界不重建（`docs/re/bigworld-re.md` §5）；同尺寸的地图接着载入时不动。流式地图每次载入都把世界的实际尺寸读回来记一行 `BIGWORLD standing half= top= want= resized=`，实机判据（`streamworld_analyze.place_problems`）只认这一行（2026-12-23 改：以前认 `built again`，同一进程里第二次进真实地点不重建，就误判失败）。
- 任一玩家离原点（任一轴）超过 32768 m，且场上除玩家外没有活物、没有飞行中的弹、没有还在路上的爆炸冲击波（`BlastWavesTravelling`）、没有进行中的呼叫时才搬；超过 1.5 倍（49152 m）时不等安静，活物一起搬；在途的冲击波也不等，由它自己的钩子平移（见「模块自己留着的位置」）。
- 新原点是玩家包围盒的中心，取整到 1024 m；场上所有东西搬完都要离盒边 2048 m 以上，否则不搬并记 `SWORIGIN stays`（`Shift::kNoRoom`）。搬了也赚不够距离时是 `Shift::kStay`：不搬，也不记这一行（2026-12-22 改，以前两种情况都报成「会留东西在盒外」）。取整到整块，所以平移量在 float 里精确，离线连续搬 50 km 以上世界坐标误差为 0。
- 玩家搬完会落在盒外时（迟到的成员、一步 65 km 以上的传送），`ShiftOrigin` 把他放到新原点。他自己的位置字段要到下一个物理步才更新，所以同一 tick 里读到的还是旧位置，不能据它决定下一次搬移（`sw::Decide` 的 `Reading::put`）。2026-12-22 实机（run3，epoch 9 起到结束）就是缺了这一条：旧读数让原点搬回 (50176, …)，玩家又落在盒外、又被放回，每约 80 ms 来回一次。起因是 creep 探针把相对位移当成绝对原点去请求（−27648，离玩家约 78 km），但来回不停是产品逻辑自己的反馈。现在探针按相对位移请求，且 `StreamWorldProbeOrigin` 拒绝会把玩家留在盒外的原点。离线用例 `streamworld_origin_test` 的 `PutBack`。
- 飞行器上限 `FlyerTop` = 盒高 − 600，约 32.2 km；空气按 `src/atmosphere.h` 的分层大气变稀，发动机推力和升力先到各自的升限。

**模块自己留着的位置**（2026-12-23）：正式游玩就会搬，不只是探针。任何模块跨帧留着的局部坐标都要跟着平移：

- 在命名空间作用域登记 `OriginShiftHook`（`common/edf/origin_shift.h`）。登记是链表，没有数量上限；以前的定长表装 32 个，多出来的静默丢弃。
- 每个 DLL 各有一份链表。`EDF6AutoTurret` 的由 `EDF6VehicleCrew` 经导出 `EDF6AutoTurret_OriginShiftedV1` 通知（`src/turretaim.cpp`）。
- 清单是 `tests/origin_shift_state.tsv`：`tests/origin_state_scan.py` 扫出的每个坐标样声明（结构成员、命名空间变量、函数 static）一行，写明判定和理由。`tests/origin_shift_guard.py`（ctest `origin_shift_guard`）要求：新声明必须进表；表里不许有过期行；判为 moved 的，持有文件必须登记钩子且钩子碰到该字段。加了成员先跑 `python tests/origin_shift_guard.py --missing`。守卫只按名字对照，移得对不对仍要看代码。
- 在途冲击波：爆心、每组命中点、被推物体的上次位置、随伤害交出的 GDI 里的爆心和命中点一起平移（`src/blast_shift.h`）；它的传播追踪是用旧原点的地面算的，整批丢弃，未采样的目标在新位置重新追踪；方向和推力不变。

### 14.3 联机

- 只有房主（单机时是自己）决定；`Shift{run, epoch, x, z}` 可靠下发，两端都在下一帧开头、物理步之外执行。
- 带局部坐标的插件消息头写明 `{run, epoch, 原点}`：
  - 同一 epoch：直接用；
  - 对方落后：支援类消息按两个原点之差换算，不丢；换算不了的通道丢弃；
  - 对方领先：留着，等自己也搬完再交（最多 512 条）；
  - 别的 run：丢弃。
- 全房一个原点，所以每个成员的窗口相同。搬移途中 `FarShellCall` 对新旧两个原点的窗口都判：落点在任一成员的窗口里就交给游戏处理。
- 中途加入：先收原点再收表；任务自己的出生点已在盒子外时，人放到房间原点的地面上。
- 房间协议号见 `src/mod_room.h`；旧版本进不了房。

**EDF6Coop 位姿的处理方案（未做，要改 Coop 仓库）**：Coop 同步的人物、敌人位姿不带原点编号，搬移后到对方也搬完之前（单程网络延迟），远端单位会偏一个搬移量，仍在盒子内，不会出界。做法二选一：

1. 本插件导出当前 `{run, epoch, 原点}`，Coop 在位姿包里带 epoch，收方按差值换算（推荐，与插件消息同一规则）；
2. 收方发现位姿跳了正好一个已知的搬移量时减掉它。

原版敌人位姿最多 40 / 90 帧重发一次，不带速度。常规搬移只在场上安静时发生，受影响的主要是远端玩家自己。双机未测。

### 14.4 窗口外单位：不休眠、不重建

§7.3 的「存档 + 删除 + 重建」不做。盒子 ±65 km，搬移时又保证所有东西都留在新盒子里，所以没有单位会到窗口外，任务脚本的句柄也不会失效。上限是两个活物相距约 127 km：再远就不搬（`SWORIGIN stays`）。这与用户 2026-12-14「往远处轰炸不改变地形，这种问题要解决」不冲突：远处落点仍由改动表记下（§11.14）。

### 14.5 已知限制

- 插件自己的粒子、烟、水波、光源会一起搬（`gpufx.cpp`，已上 GPU 的由 `CsShift` 移）；原版特效、雾没有找到坐标字段，搬移那一帧会错位（L）。
- 弹体除位置外的字段、相机插值块 `+0x3B0`、任务点 `*(0x20B28A8)+0x10` 是 M；任务点没有搬，流式测试场的任务不靠它。
- 导航网格不能搬，搬移后地面单位走插件自己的栅格寻路。
- 流式物件在搬移后几帧内重新挂上。
- 原版对象里除位置外的世界坐标没有搬（字段来自插件自己的读写，搬移后原版是否当帧重写未核实）：母船航点 `+0x4C0`、Deiroi 目标点 `+0x1A70`、时空船目标 `+0x1420` 与曲线矩阵 `+0x1460`、乘员舱链接对象的目标 `+0x60`、步行炮枪的瞄准点 `+0x50/+0x60/+0x70`、母舰已射出的那束激光 `+0x20/+0x300`、原版碎块请求队列（MapMgr `+0x188`）。
- 骨骼世界矩阵不搬，下一次更新才到新位置；搬移当帧用骨骼取炮口的，最坏有一发从旧位置出去。
- 没有标 `local` 的通道（敌人控制、联合作战、EDF4.1 机器人、`object_net`）消息不带原点编号，两端搬移的时间差内，在途的那条会按错的原点用一次；下一条就对了。
- 受控敌人的一批多管射击正好跨过搬移时判为失败、丢弃；姿态故障回滚跨过搬移时写回旧坐标。两处都要搬移恰好落在同一两帧内。

### 14.6 探针

`probe streamworld straight [dist=50000] [speed=] [alt=30] [shiftat=8192]`：出发点停一辆坦克，玩家沿 +x 直飞，落地后读坦克。日志 `SWLINE`（每 250 ms）、`SWORIGIN`（每次搬移：世界坐标前后、脚下地面前后、出界数、耗时）。真实地点上同一条命令不搬原点，只能飞在盒子内。跑道探针限制槽位时，真实地点的中央常驻块暂停常驻，否则跑道测不到回收；探针结束后重新铺上。

`SWOVER`（2026-12-22）：`SWPROBE` 的射线先碰到的不是流式块时，紧跟一行，写明碰到的刚体（编号、标志、`fixed=` 是不是固定刚体、包围盒、离这个盒子最近的对象及其虚表、`object_box=` 它离盒子几米）和它下面那块地面的高度。`streamworld_analyze.py` 把它单列，地面仍按下面那块流式块判；没有这一行、下面没有块、或碰到的其实是流式块（`slot`≥0），算不过。空地上（不是真实地点的屋顶、树）碰到固定刚体，或盒子 1 m 内没有对象的刚体，也算不过：那是没撤掉的墙或地面。探针的射线（`MapFixedRayBody`）本来就穿过会动的刚体，所以空地上出现这一行，几乎都会判失败。来由是 run3 的 22:13:21.786（x=1212.4 z=−1000，射线 16.39 m、地面 0.21 m），那次碰到了什么日志里没有，查不出来（2026-12-23 查清，见下）。

`grown=` / `root_x/y/z=`（2026-12-23）：按游戏自己的 `MapObject_Trees` 刚体表（`terrain-props-re.md` 第 3 节）查这个刚体是不是底图长出来的，是树（`tree`）还是小物件（`small_object`），根在哪（世界坐标）。

- 来由：第 16 轮 `track` 在 x=1212.4 和 1094.0 两处碰到 0.55 m 宽、16.5 m 高的固定刚体。它们是测试场底图自带的树干：原版 `IG_HEIGEN507_2.FMB` 植株表「樹木」组 `sk_pTree011_20m_Hinoki.tree`，按 `AF_STREAM_RANGE.MAC` 算出的根在 (1212.44, 0.247, −999.986) 和 (1094.20, 6.659, −1000.038)，离航线 z=−1000 不到 0.04 m。run3 的 22:13:21 是同一棵。采样 40–50 m 一点，所以多数轮次碰不到。
- 判法（`streamworld_analyze.py` `may_stand`）：空地上只放行 `grown=tree`、根离下面那块地面不超过 0.5 m、且离射线不超过 2 m 的；不看坐标和刚体编号。真实地点上出现 `grown` 不是 `none` 的一律算不过。
- 盒子：引擎把 AABB 压成 24 字节（`+0x60` 起依次是 max x、y、z，min z，min x、y；`+0x78` 已是形状指针）。旧的 `SWOVER` 按 min x、y、z 读，z 的下限其实是形状指针的低 32 位，所以打出 `0.00..-999.71` 这种不存在的「长墙」。现在用 `swshift::AabbOf`。

### 14.7 一条命令实机验收

```
python tests/autopilot/bigworld_run.py [--place sakae] [--stages objects,track,...] [--dry]
```

脚本自己排队、备份、放文件、后台启动一次游戏、依次跑完、逐字节还原，打印 PASS / FAIL；退出码 0 才算通过。第 23 轮（2026-12-24）实测：樱丘 track 245 s、swap 20 s、place 805 s、landing 45 s、room 100 s、battle 91 s、win 100 s，七段共 1406 s（23.4 分钟）；布拉格 track 252 s、room 99 s、battle 90 s，共 440 s。room 之后改过：aboard 从 45 s 没等到改成固定坐满 45 s 再离开，时长应相近。objects、straight、shift、creep 那一轮没跑。`--dry` 只生成和检查文件，不碰游戏。

| 段 | 场景 | 判什么 |
|---|---|---|
| objects | 空的流式平原 | 生成楼的放置、命中、回收，拍照整栋倒塌，20 次开关包内存不涨 |
| track | 同上 | 牵引 50 km 跑道：地面、坑、远射、参考坦克、内存（§11.13、§11.15 改后的判据） |
| straight | 同上 | 直飞 50 km、原点搬移（§9.6 E1） |
| shift | 同上 | 两个物理世界两种搬法（A、B），每次搬移坦克分毫不差（§9.1 判据更正） |
| creep | 同上，再到原版平原 | 只在 `--stages creep` 点名时跑：空坦克为什么不休眠（§14.9，已有结论，平时不用跑） |
| swap | 原版平原（只进一次） | 流式测试图 → 普通图 → 流式地点：两个物理世界的 half / top 按 ini 和地图类型核对，装的东西一件不少（bigworld-re §5.4） |
| place | 真实地点 | 士兵绕楼、一栋楼墙面的逐层碰撞、8 圈回收与重放、帧时间、内存、载入各项 |
| landing | 同上 | 直飞 3 km 后落到地面 |
| room | 同上，重新进一次 | 楼位上有单位或玩家时楼立起来：士兵、空坦克、步行玩家、坐在坦克里的玩家、巨蚁各一栋（streamworld-props §7.4） |
| battle | 该地点的任务 | 人离开再回来，仗还在打 |
| voxelshift | 空的流式平原，体素样本楼 | 十栋楼的块还在空中时原点搬移，块、破洞、碰撞、画面都跟着走；飞远再回来仍是破的 |
| voxel | 真实地点 | 生成楼打洞（画面、碰撞、命中三方一致）、炸塌、飞远看合并低模、回来仍是破的样子；处理器时间、慢帧、内存 |
| voxelroom | 同上，重新进一次 | 体素打破过的楼位上有士兵、坦克、巨蚁（streamworld-props §7.4） |
| win | 同上 | 每波敌人站 20 秒后结算，直到任务自己判胜；b/c、运输船、首领三波依次出现，数量与脚本算出的一致；结束后地图包全部关掉 |

四个任务临时放在测试场任务包的前四行里，地图是空的流式地图、真实地点和（swap 和 creep 段用的）原版平原 `ig_Heigen601`，任务里没有原版内容。所以从选关图钉进入 `AF_PLACE_*` 那一行，这条命令没有覆盖，仍由 `streamworld_run.py --battle` 判。真实地点上，射线落在屋顶、坦克落在树上不算错，低于地面才算（`streamworld_analyze.analyze(place=True)`）。

后三段 voxelshift、voxel、voxelroom 只在点名时跑，不能和别的段混在一次启动里（它们不限帧率）：`python tests/autopilot/bigworld_run.py --place sakae --stages voxelshift,voxel,voxelroom`，布拉格把地点换成 `prague`。带体素配方的物件表（`.PROPS` 8）和建筑包由脚本按模型包现做、现放，不依赖游戏里装的是哪一版；放进去的每个文件先备份，游戏关掉后逐字节还原，中途被杀就跑 `python tests/autopilot/drive.py restore`。真实地点的原点从不搬（`DecideShift`），所以“途中有掉落块换原点”在空的流式平原上判，用的是同一套运行时。判据在 `pylib/voxel_judge.py` 的 `world`、`world_shift`；每段一结束就把自己的插件行、autopilot 行、`stage.json`、判定 `verdict.txt` 和照片存进 `build/bigworld_<地点>_<段>/`，只有同一地点同一段重跑才覆盖；`python tests/autopilot/bigworld_analyze.py <该目录>/plugin.log <该目录>/stage.json` 可以单独重判。`voxel` 段离开分两程：先到 900 m 外看合并低模（有楼被破坏的组按设计保持单栋，只等没碰过的那栋换成低模），再到 3.6 km 外等三栋所在块都撤掉，回来才算「离场再接回」。

**提前结束**（`tests/autopilot/bigworld_watch.py`）。一段已经不可能完成时立刻记下原因结束，不等到上限：

| 情况 | 期限 | 之后 |
|---|---|---|
| 进了任务，没有本图的 `STREAMWORLD map 名字` | 30 s | 同一任务的其余段记「未跑」 |
| 有本图但没有 `STREAMWORLD live on 名字` | 180 s | 同上 |
| `STREAMWORLD refused` | 立刻 | 同上 |
| 插件没有收到探针请求 | 30 s | 只算这一段 |
| 探针自己的日志不再增加（`SWPROP`、帧时间窗不算） | 240 s，win 120 s | 只算这一段 |
| 插件日志整个不再增加 | 120 s | 后面全部记「未跑」 |

期限都大于正常运行里出现过的最长间隔（地面就绪 41 s，探针沉默 55 s、它自己等内存稳定最长 180 s，日志沉默 11.4 s）。把 12-22 三轮的真实日志按秒重放：正常的 16 段没有一段被提前结束，第四轮的 battle 和 win 都在 31 s 结束（当时白等 410 s 和 1200 s，原因是任务脚本编译不过，没走到 PreloadMap）。「未跑」照样算整轮不通过。

**win 段数波次**（2026-12-23 改，`sw::WinWaves`）：第五轮记成 2 波（38、27 只），其实四波都来了，被结算的依次是 38、32、22、27 只，与脚本按单人算出的 b/c 32、运输船 22、首领 27 完全相同（38 是 a 波加它的飞行敌人，此前已被打掉 4 只）。脚本在上一波倒下后 1 秒内就造下一波，探针每秒看一次，从没看到过「一个都没有」，就把后来的都算进第一波，而且一出现就结算，没有站满 20 秒。第七轮（同日）又记成 39、24、22、27：第二波其实是 32 只，其中 8 只正好造在刚死的 8 只腾出的内存上，探针只比地址，把它们当成没死透的旧敌人先结算了（日志 `hit wave=1 foes=8 of 32`；那 8 只的耐久合计 3951.8，等于满血整波 15274.1 减去剩下的 11322.3）。第三波 22 只是对的，后来多出的 4 只是两艘运输船投下的：刷出后约 1–3 s 两艘各一只，13–16 s 后各再一只，每只耐久都是 627.3，和脚本里两个 `SetEnemyGenerator` 的间隔（12–18 s、14–20 s）吻合。 投下的总数也封顶：`SetEnemyGenerator(舱门, SGO, 数量, 系数, 间隔秒, 下一轮等待秒, 标志)` 是常驻生成器（H：原生 `0x1C2F70` 写消息 `0x20100`，`UfoCarrier508` 的组件 `0x6E1630` 存规格，`0x6E1D60` 每帧推进：每「间隔」试一次，那个名额的上一只还活着就跳过，一轮试完等「下一轮等待」再来，直到运输船没了），所以上限只能按时间算：从第二波被结算（`SWWIN hit wave=2`）起，`bigworld_mission.most_dropped(秒)`＝两艘各「来就一只，此后每 12 / 14 s 一只，一轮 6 只」。第七轮 22 s 投下 4 只，正好是上限；a 波的飞行敌人只许落一次。

现在探针每 tick 看一次，用弱引用（`WeakRef`）认敌人，地址相同的新对象不会认错。连着出现、之后 500 ms 不再增加的一批算一次到场：场上没有别的活敌人时是新的一波（`SWWIN wave= foes=` 是这一波实际刷出的总数），否则记成落到这一波上的（`SWWIN landed wave= foes=`）。分析器按 `tools/bigworld_mission.py` `wave_sizes` 逐波核对，数量必须分别相等；`landed` 只准出现在运输船那一波（或它们坠落之后），一次最多两只，另外 a 波允许整批的飞行敌人。

**机器负载**（`tests/autopilot/machine_load.py`）：每段开始前 1 s 和整段期间，各记一次空闲内存、剩余 commit 和占 CPU 最多的 6 个进程，写进 `build/bigworld_run.json` 和该段的 `stage.json`。某段因时延类判据变红或被提前结束时一并打印，用来分清是不是别的重活抢了机器。

**各段用时**（第四轮，2026-12-22；脚本每次结尾会打印）：

| 段 | 实际 | 现在 |
|---|---|---|
| 启动和载入 | 55 s | 不变 |
| objects | 251 s（其中 20 次开关包 171 s） | 不变：内存判据要 20 次 |
| track | 243 s | 不变：50 km、4 圈，是空地面上 400 m/s 的唯一测量 |
| straight | 143 s | 不变 |
| shift | 190 s | 约 127 s：不跑 C |
| creep | 226 s | 0：只在点名时跑 |
| place | 838 s | 约 778 s：100 km 改 88 km，当时内存判据要 8 圈。2026-12-23 起要 12 圈，航程 131 km，约 993 s |
| landing | 47 s | 不变 |
| room | 未跑过 | 估 180 s：载入约 60 s，五例各 5–30 s；上限 390 s（`limits`） |
| battle | 414 s，全是空等 | 正常约 100 s（载入 45 s、离开 44 s、之后 10 s） |
| win | 1200 s，全是空等 | 估 110 s：四波各站 20 s，加结算 |

**INVALID（无效，需重测）**：`place` 段只剩「墙钟超时、处理器时间没超、机器过载」这一种问题时，该段和整轮给这个结论，退出码仍为 1；同时有别的失败就是 FAIL。规则见 `docs/notes/streamworld-props.md` §7。

**第 19 轮 `straight` 的 23 个出界物**（2026-12-23）：是留在起点的那辆坦克自己，与搬原点的钩子无关。

1. 这一段第一个跑，请求在铺好第一块的同一 tick 就开始。新铺的刚体要到下一个物理步才被射线打到，于是竖直射线穿过它，打在停靠层上（`the map's point (-252.0,-600.1,245.0)`），坦克放到了 y −600。前面有别的段时玩家和坦克都已在真正的地面上，所以第 16 轮没有这一项。
2. 它脚下是槽 87（x −512..512、z −512..512）。23:25:33.832 `SWPUB slot=87` 把这块调去铺 (20,−1)，坦克从 t = 44.4 s 起下落，落过移动区域的底（−2100 m）后被原版 `0x5A9E50` 放到区域顶（40000 m）。盒顶是 32768 m，所以第 3、4 次搬移时算在盒外，第 5 次之前已落回盒内；结束时在 y 25964.8 m，正是日志里的 +26564.8 m。
3. 现在探针等到射线打到的就是流式地面才放坦克；`_tank_left` 对一开始就放在地面下的坦克直接判失败。照新判据，第 16 轮布拉格和樱丘的 `landing` 也不算数（坦克在地下 598.7 / 600.1 m）。

同时查出每次搬移后多铺一块离人 8 km 的地（`laid now: block (24,0)`，人在 (16,0)，每次 14–20 ms）：锁定点的瞄准位置要等该对象本 tick 更新才重算，`AddUnits` 先读到了旧坐标。搬移时一并平移（`MoveGameSide`），`straight` 对这一条也有判据。

### 14.8 双机联机验收（未做，逐条）

两台机器装同一版本和同一份数据，EDF6Coop 建房。A 是房主，B 是客人。每条都看两台的 `EDF6VehicleCrew.log`。

1. 平原（M045）：A、B 站在一起，A 往 5 km 外打一发会爆的弹。两台都有同一个 `seq` 的坑，走过去深度一致。
2. A 飞到离原点 33 km 以上，B 同行，场上没有敌人。两台各出现一行 `SWORIGIN`，epoch、`to` 相同，`out=0`；搬后互相看到的位置正确，之后双方开火能命中。
3. A 飞远、B 留在出发点，相距 40 km。原点搬到两人中间，两人脚下都有地面，都没有掉落。
4. 搬过一次后让 C（或 B 退出重进）中途加入。加入者的原点、坑与房主相同，出生在地面上。
5. 搬移的同时 B 呼叫空袭。落点在 B 指的位置，两台一致。
6. sakae 任务：B 打倒一棵树和一栋楼，A 的机器上同一件也倒（A 日志 `SWPROP follows the room's fall`）；再由 A 打倒另一件，B 上也倒。
7. sakae 任务：B 打掉一栋高楼的底层，两台的残缺和掉落块相同；两人离开 1 km 再回来，仍是倒的。
8. sakae 任务：A 往东、B 往西各走 1.5 km，两处同时交战，敌人数量和血量在两台一致，任务能打到胜利。
9. B 的 `Mods/MAP/AF_PLACE_SAKAE.PACKS` 改掉一个字节（先备份）。B 进不了房，并有说明；还原后能进。
10. B 使用房间协议比房主低一号的测试版。核对房间列表和直接邀请均不能让 B 入房，拒绝提示与日志显示双方的实际协议号。

### 14.9 空坦克蠕动：现象、休眠条件、creep 探针（2026-12-22，结论：原版行为）

**结论（第四轮实机，run4）**：两种地面、平地和斜坡共四个场景，第二版 creep 全部判 `STOCK`：我们已知会碰空坦克的功能全关，它照样动。运动的样子：

- 空坦克**原地打转**，不是往一个方向滑。车体原点绕着它前方约 1.05 m 的一点画弧（四辆坦克的逐 tick 轨迹拟合半径 1.04–1.17 m；另一辆实测 0.95 m，残差 ≤ 1 cm）。所以车体原点的位移是弦长，最多约 2.1 m，不随时间线性增加。creep 表里的 mm/s 是 6 s 窗口的净位移，`path` 是逐 tick 抖动的总和，两个都不能外推成 1 分钟的漂移。
- 它绕着的那一点走得很慢：101 s 只移 0.12–0.16 m，shift 段 190 s 移 0.22 m。
- straight 的 1.4441 m 对应转约 87°，landing 的 1.5910 m 对应约 99°。landing 全程一次搬移都没有，位移反而更大。
- 搬移本身是准的：shift 段 18 次搬移，post0 差 ≤ 1.0 mm，post1 ≤ 2.2 mm。A 段的 0.516 m 是等待期里打转的弦长，包围盒中心只差 0.076 m。

判据因此改成看它绕着转的那一点（`streamworld_shift_analyze.TANK_ARM`）：每次搬移前后 ≤ 0.05 m，整段 ≤ min(0.4, 0.1 + 0.002 × 秒) m，离地高变化 ≤ 0.1 m。搬错 0.5 m 仍判红（两个用例都有）。

还没核实的：第四轮的 straight / landing 没有记车头朝向，所以那两段「原点不动、只是打转」只是与数字相符，下一轮的 `SWLINE left` / `tank` 行才能直接证明。另外，全部功能关掉的条件里测到的是慢速打转（0.2–0.6°/s），较快的几次（3–8°/s）都发生在没有搬移的时候，但当时我们的功能开着。

下面是定案前的分析和逆向，仍然有效。

**现象**：shift 段的空坦克 60 s 挪 0.559 m，straight 段留在起点的坦克挪 1.4161 m。shift 段的 pre → post0 → post1 只差几毫米，偏差是等待期里累积的，不是搬移那一下造成的。

**第一版 creep 实机（run3，原版平原）**：原处、六个开关（履带档位、逐车步骤、HEAVY 材质、碰撞质量、物理线程、插帧摆位）全关也照样动：平地 4.4 mm/s、0.24°/s，斜坡 21 mm/s、1.2°/s；9 km、27 km 处不更大。每个条件都全程醒着、slot 0x210 全程为真，6 s 路径约 350 mm。所以「离原点远、float32 变粗」的假设不成立，那六项也都不是原因。流式地面那一半没跑完，原因见 14.2 的原点来回搬。

**休眠条件（`0x673A40`，H）**：车每 tick 算完要写给车体的速度后判一次：线速度 ≤ 0.01 m/s、角速度 ≤ 0.0075 rad/s、三个输入（`+0x1BE0..E8`）为零、slot 0x210 为假，四条都满足才停用刚体；否则把速度写回。写完的线速度留在 `+0x1BC0`、角速度在 `+0x1BD0`。

**slot 0x210 读什么（`0x5FEB80` → `0x669AB0`，H）**：座位的某个瞄准轴有非零转速，或任一炮塔铰链的标志 `C+0x30` 非 0。标志由 `0x5EC9C0` 每 tick 写一次：|目标角 − 实测角| > 1e-4 rad（`0x1C36988`）。

- 铰链数组在车的 `+0x1880`，个数 `+0x1890`，每项 0x70，约束 C 在 `+0x20`；每座两个，先偏航后俯仰。C 的 `+0x10`、`+0x20` 各是一个受限轴的共享指针，轴的 `+4` 是马达类型、`+8` 马达、`+0x10` 实测角。
- 偏航是速度马达（类型 1）：每 tick 先把瞄准角读回成实测角，再写 误差 × 60 作目标速度（马达 `+0x30`）。没有输入时误差接近 0。
- 俯仰是位置马达（类型 2）：目标角写进约束数据（C[0]=2 时 `+0xE0`，=1 时 `+0xD0`）。炮管下垂或随车体晃动时误差一直大于 1e-4，标志就一直为真。

**谁在写空坦克的炮塔（读代码，H）**：我们没有。EDF6AutoTurret 的 `Gunners` 在没有乘员时直接返回；`stab.cpp` 的 `Wanted` 对空座返回假；原版没有输入时转速归零；网络瞄准只在联机时走。所以 0x210 一直为真的含义是铰链误差超过 1e-4 rad，不是有谁在转炮塔。它是车体晃动的结果，还是反过来拖着车体不让睡，静态分不出。

**「双稳态」（run3 的 SWDROP）**：至少有一部分是判据造成的错觉。`SWDROP` 的「静止」只看 500 ms 内位移 < 5 mm：平地蠕动约 2 mm，能过；斜坡约 10 mm，过不了。它没有读刚体是否休眠，所以「重放后停了」不等于睡着了。

**第五轮的 SWDROP（块 (-6,5) 三次重放都不停）**：量级与原地打转相同，但那几行没记位置和朝向，不能证明就是它。

- 同一轮 `landing` 留下的空坦克有完整轨迹（`SWLINE left_*`）：转了约 130°，原点走了一段弧，车体上有一点始终不动，拟合为右 0、前 1.05 m，各点离它不到 1 mm。转速 4–7°/s 时，原点 500 ms 正好走 4–6 cm，与重放行的 0.047–0.063 m 相符。
- 现在 20 s 仍不「静止」时，用最近 10 s 的位姿（50 ms 一个）求车体上位移最小的那一点（`src/streamworld_turn_logic.h`）。净转角 ≥ 0.17 rad、该点离「前方 1.05 m」≤ 0.15 m、各时刻偏离 ≤ 5 mm（斜坡另加 1.05 ×（1 − cos））才算原地打转，按原来的悬挂高度判据判，行里记 `still=0 turning=1`。
- 其余一律照旧重放、三次后判红：不转只滑、边转边滑（1 cm/s 就够）、绕别的点被推着转。`SWDROP retry` 行现在带起止位置、`turned`、`pivot_*` 和 `cos`，下一轮能直接看出是哪一种。

**与 12-14 对比**：那次的坦克（`tests/data/streamworld_shift/run3000.txt`）放在完全水平的原版地面上，竖直速度一直是 0，睡着了；run3 的平地有 0.42° 的坡。但 12-14 第 7 次运行里参考坦克落地 10 s 后仍在 0.5 s 里晃 6.2 cm（§11.13），所以晃动在 12-14 就有，不能说成其后的改动引入的。

**第二版探针**：命令不变，`python tests/autopilot/bigworld_run.py --stages creep`。两种地面各 11 个条件，每个先给 0.3 m/s 的上抛唤醒，稳定 2 s、测 6 s：

| 条件 | 关掉什么 |
|---|---|
| `home`（共 4 次，穿插） | 什么都不关 |
| `stab` | `stab.cpp` / `turretcam.cpp` 的瞄准步与铰链读回 |
| `autoturret` | EDF6AutoTurret 对 403 / 404 的逐帧接管（`aimlink.h` `kGunnersOff`） |
| `all` | 上面两项加第一版的六项 |
| `rest` / `all_rest` | 让停放判据里炮塔那一条恒为「停」（只对探针自己的坦克）；我们的开着 / 全关 |
| `away` / `further` | 搬到 9216 m / 27648 m 外 |

日志：`SWCREEP motor`（每个铰链的马达原始数值，开头一次）、`SWCREEP trace`（第一个条件头 120 tick 逐 tick）、`SWCREEP n=`（新增 `fast` / `spinning` / `blocked`：因线速度、角速度、只因炮塔而不能停的 tick 数）、`SWCREEP hinge`（误差均值与最大、标志为真的 tick 数、轴转速最大值；空坦克的转速不为 0 就是有人在写炮塔）。马达出力读不到：Havok 的求解冲量没有找到出处，只记马达里的上限和目标。

判读（`=>` 行）：`STOPPED BY switching off …` 是我们的那一项；`all of ours together` 是我们几项合起来；`STOCK: …` 是已知的我们的写入全关仍动，后半句说明是炮塔铰链误差挡着，还是车体速度自己超门槛；`comes and goes` 是对照不稳，不能判。

**判据**：四个场景都给出 `STOCK`，已按上面改。

限制：`awake` 读的是 `body+0x54` 的 bit3，含义由 `0x663840` 推断（M）；`all` 覆盖的是已知会碰空坦克的模块，不等于没装插件。
