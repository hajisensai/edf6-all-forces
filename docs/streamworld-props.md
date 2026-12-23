# 流式世界的场景物件（site props）

物件随地形块流式进出：地形块（`src/streamworld.cpp`，1024 m 一块）发布时把这块的建筑建出来，回收时拆掉；被打坏 / 打塌的建筑回来时仍是坏的。放置路径（假 mapb / mapo 碎片 → Preload → 工厂 → 挂接）沿用建筑探针验证过的那条（`docs/streamworld-objects-re.md` §1–§5），本文只写在它之上加的东西。

纯逻辑在 `src/streamworld_props_logic.h`（离线检查 `tools/streamworld_props_check.cpp`），表格式的 Python 侧在 `pylib/streamworld_props.py`（读 / 写 / 校验，规则与 C++ 一致，`tests/streamworld_props_test.py` 让两边读同一份字节对账），测试生成器 `tools/streamworld_props_gen.py`。

## 1. 物件表 `Mods/MAP/<MAP>.PROPS`（SWPR v6）

安装期生成，运行时整份读入。小端，偏移从文件头算：

| 段 | 内容 |
|---|---|
| 头 32 B | `SWPR`、u32 版本 6（v1..v5 拒收；v5 没有部件旋转；v4 的部件 vec3 / vec4 读错了位置，整栋偏 16 m）、u32 模板数、u32 桶数、u32 物件数、u32 模板段字节数、u32 远景组数、u32 保留 0 |
| 模板段 | 模板首尾相接，每个 16 字节对齐（见下） |
| 桶 16 B/个 | i32 bx、i32 bz（`floor(世界坐标 / 1024)`，与地形块同一网格）、u32 首个物件、u32 个数；按 (bx, bz) 升序、不重复、不空，物件按桶序首尾相接、覆盖全部 |
| 物件 48 B/个 | u64 id（稳定、唯一、非 0、最高位为 0：联机楼标识用 2^63 \| id，§9）、f64 x、f64 dy、f64 z、f32 yaw（弧度，[-π, π]，绕 +y）、f32 scale（只许 1.0：原版尺寸）、u16 模板、u16 flags 0、u32 远景组号 + 1（0＝不属于任何组）；桶内按 id 升序 |
| 远景组 40 B/个 | f64 x、f64 dy、f64 z（低模原点；所在块＝成员所在块）、f32 yaw、u16 模板（远景模板）、u16 flags 0、u32 成员数（指向它的物件数，≥ 1）、u32 保留 0；按块升序。见 §8 |

**模板**＝一个原版地图记录的完整形状，表里自带，运行时只靠表就能拼出碎片，不读包里的 mapb / mapo：

- 头 856 B：u32 大小、u32 部件数（1..64）、u32 SGO 字节数、i32 def 类型（def +0）、f32 耐久（def +0x18）、f32 条目 +0xC、u32 轮廓点数（0 或 3..16）、u32 结构字节数（0＝无，§9）；48 B 名字（ASCII `[A-Za-z0-9_.-]`，表内唯一）；64 个 UTF-16 单元的 def 名；0x48 B 原版记录（def / 位置 / 链表 +0x2C / GUID +0x34 清零，由插件写）；3×64 UTF-16 的 map.mapo 条目名（+0x10 `_gr` 地面模型、+0x14 其碰撞、+0x18）；16×(f32 x, y, z) 轮廓点（模板自身坐标系：物件 yaw 之前、从底面起，|分量| ≤ 1000，未用的槽 0）。
- 每个部件 836 B：i32 kind、f32 +0x1C / +0x24 / +0x2C、u32 向量标志（bit0 +0xC vec3、bit1 +0x10 vec4、bit2 +8 旋转）、vec3（部件在本物件坐标系里的平移，画面和刚体都乘它；生成的楼和远景低模恒 0）、vec4、旋转 4×f32（单位四元数 x, y, z, w，绕部件自己的位置，先转再平移，`0x157DB8`；指针为 0 时原版取不转）、i32 +0x38（`0x157ED5`：2 或 4..9 时这个部件的碰撞改用小物件那一层 `0x106110`＝20）、6×64 UTF-16 名字（+4 碰撞、+0x14 `_hk` 模型、+0x18 `_hk` 碰撞、+0x20 模型、+0x28 / +0x30 LOD）。
- 然后是整份 SGO（`sgo.read` / `sgo.write` 重排过，自带偏移），再是结构（§9，可无），最后补 0 到 16 对齐。

取舍：

- **模板是记录不是 def**：同一个 def 在不同记录里部件表不同（NW_KITAGUNICITY 的 com_ym_bd7040.mosb 8 部件，别处同名 def 部件数不同），所以按记录取。带链接记录（+0x2C）的拒收。
- **dy 相对基础地面** `streamworld::Ground(x, z)`：换高程数据时表不用重出。挖坑（Edits）不抬放物件，建筑立在基础地面上。
- **部件的旋转和 +0x38 照抄不拒收**（2026-12-23）：原版 50 张地图 648,712 个部件里 17.5 万个是转过的，我们抄的 10 栋测试楼有 6 栋带转过的部件（90° / 45° / 180°），拒收就没有样楼了；v5 把它们都摆成不转。+0x38 非零只有 2,604 个（全是 6），我们抄的记录全是 0，同样照抄。生成的楼不带 donor 的这两项。
- **资源与表分离**：模板点名的 .mdb / .hkt（及模型绑定的贴图）在附加包里，包索引按名开（`src/map_packs.h`，名字按 ASCII 大小写折叠比较，见 §5）。一个模板要的名字最好全在同一个包里，生成器校验这一点。
- **类型**：表不单设「可破坏 / 静态」字段，模板的 def 类型和耐久就是原版判据。v1 只收 `.mosb` def（Preload_Structure：工厂 `0x111C50` 走的那条，部件 / `_gr` / 破坏都按它）；`.mdx` 等其它 def 两边都拒收，要用时另起版本。
- **没有 `_gr` / `_hk` 的模板是合法形态**，不是缺资源：条目名可以全空（没有废墟地面），部件可以只有模型 + 碰撞（没有 `_hk` 碎块）。真实建筑生成器 v1 的楼就是这样。运行时照常建；这类模板「已毁」时不留任何东西（整栋消失），被当场打坏时原版没有碎块可落。
- **轮廓**＝AI 的动态障碍（§5 寻路一行）：运行时按物件的 yaw 与位置变换后登记。0 点＝不挡路（合法，比如读不出模型范围的原版模板）。测试生成器取 `_gr` 和各部件模型的可读顶点范围（部件按其偏移）的立方盒，顶至少比最高部件偏移高 3.5 m；真实建筑取模型 `size` 的盒。
- 上限：模板 65535（物件的模板号是 u16）、物件 2^20、桶 65536、SGO 1 MB、|dy| ≤ 1000、|x|, |z| < 1e8。超出、乱序、重复 id、物件不在桶的块里，两边都整份拒收。

真实数据生成器（OSM / PLATEAU → 网格）输出同一张表 + 同样格式的包（`tools/map_pack.py` 的 MAC / RAB / MAD / IDX）。

## 2. 测试生成器 `tools/streamworld_props_gen.py`

- 10 个 NW_KITAGUNICITY 的 `.mosb` 记录作模板（4..35 部件，都有 `_gr`），记录号和 def 名一起写死，原版地图不符就拒绝。轮廓按 §1 从切出的 RAB 算；kg_bd3030 的模型 pylib/mdb 读不出顶点，没有轮廓（也顺带覆盖「不挡路」这一形态）。
- 共用模型（`_gr` 常被多栋共用）的模板并到一组，组按部件数分进 3 个街区；每个街区切一个包 `EDF6SWP_TR_<n>`，实测各 50–65 MB（RAB 占绝大部分）。
- 在跑道和出生点周围 4×4 km（x -2048..2048，z -2648..1448）按 120 m 格子撒点，避开两块整平区及其羽化带加余量；种子洗牌后取前 360 个，抖动 ±20 m，yaw 随机，按扇区选所属街区的模板。最终 360 个物件落在 20 个块里，每块 7–31 个。
- 远景组（§8）：编号不是 4 的倍数的物件按「三分之一块」（341.3 m，先按块再切，格子不跨块）的格子分组，每格一个组，放在成员形心（dy 0、yaw 0）；编号是 4 的倍数的不分组（只在近处出现）。每个街区一个远景模板 `far_<n>`：取该街区第一个模板的根部件，只点名它的模型（有 LOD1 就用 LOD1），无条目名、无轮廓、无碰撞；组用第一个成员所在街区的远景模板。这只是借原版 LOD 跑通「租约 → 造 → 挂 → 交接」整条链，真实的合并低模由 §8.2 的生成器出。360 个物件得 120 个组。
- `check` 在内存里构建并校验：表没问题；每个模板要的名字恰好由一个包的索引应答。
- `install` / `remove` 只用于实机测试，游戏文件不入库。

切包时发现并修了两处：

- `map_pack.build_mad`：只有 `_hk` 碎块的部件也算有碰撞体；纯装饰模型（LOD、号牌、天线）用 `bodiless` 显式放行。
- 包索引大小写：原版记录要 `ktg_yy_tvtower.mdb`，原版 RAB 成员叫 `ktg_yy_TVTower.mdb`，游戏的缓存查找不分大小写。所以 `map_packs.cpp` 的索引表改成 ASCII 折叠后的键，`map_pack_index.fold` / `answers` 同规则。

## 3. 运行时结构（`src/streamworld_props.{h,cpp}`）

按块一条记录：leasing（开包）→ live（租约好了，按分级逐项造、挂、撤）→ tearing（拆）；租约失败的块记 failed，发布期间留着不重试（原因记一行），回收或出预取范围时拆。块里的**项**是一个物件的单栋或一个远景组的低模；**单位**是一个远景组连同成员，或一个不属于组的物件（§8）。项的生命周期：idle → queued（布局好碎片，在工作线程的批里）→ ready（Preload 造好）→ placed（挂上）→ going（已 Delete，等过期）→ idle；failed 在块存活期间不重试，stuck 是 15 s 还没过期的对象（Preload / 碎片 / 槽位转进 `left`，对象一过期就照常退役）。

1. **预取**（每帧）：`PrefetchBlocks(玩家位置, 速度)` 取「现在或 6 s 后（速度封顶 400 m/s）2048 m 内」的块，离前瞻点近的优先。比地形环 kPlayerRadius 1536 m 多出约 500 m，留给开包 0.5–1 s（20–65 MB 包，约 17 ms/MB）和造 Preload。速度由 `TrackMotion` 给：每步（≥ 50 ms）的 Δpos/dt 按 1 s 时间常数缓入（卡顿帧一步的噪声不会把前瞻甩开）；一步超过 300 m + 400 m/s × dt 算**跳跃**（传送 / 复活 / 脚本挪人），不算速度、速度清零，记 `SWPROP jump d= to= why=`（任务开始第一个采样记 `why=start`）。跳跃在出现的那一采样当场判，不等满 50 ms 采样间隔（swprops6：等的那 1–3 步里人已在新地方，缺栋被算成跑动中的、新块的 ready 记成 jump=0）。跑 2 的 70072 m/s 就是地形跑道起飞前的「前方传送检查」（`streamworld.cpp` JumpStep：把士兵传到 2.5–4.3 km 外未铺的块中心，每 2 s 一次，之后再传回跑道起点）被当成了速度。
   - 对表里有物件的块，取这一块的物件和远景组用到的模板的 `TemplateNeeds`，求它们在哪些包里（取表时按模板算好一次，`mappacks::PackNumber`），调 `mappacks::EnsurePacks`（后台开包），得到一个租约。
   - **开局的包在任务载入时就开**（2026-12-22，`LeaseStart`）：开局没有运动可预测，原来等玩家站到地上才请求，SAKAE 的 (0,0) 发布后等了 5.8 s，其中 5.2 s 是开包，而前面 21 s 的载入时间没用上。现在取表时就对**任务自己的玩家出生点**周围预取范围内的块开包（近的先开），第一个有玩家的 tick 各块拿到自己的租约后放手。出生点在 PreloadMap 之前就能查到（H）：任务对象先同步读 `MISSION.RMPA`（`0x1DEEC0` → `0x6F8540`，进 `*(0x20B28A8)+0x10` 的链表，析构 `0x1DDA00` 时摘掉）再跑脚本，`CreatePlayer` 走的是 `0x1BCC50` → `0x6F8280` → `0x6F7FE0` 按名字找点；插件用同一个函数（`src/mission_point.h`）找地点任务的 `player` 和测试场的 `プレイヤー`，两个都没有就记一行、不提前开。日志 `SWPROP start packs=N asked while the mission loads, round (x, z)`。
   - 游戏线程不遍历进程堆：`map_packs` 的 `heap_mb=` 用 `HeapSummary` 持堆锁走完每个块（离线：1.9 GB / 120 万块 48 ms，2.6 GB / 165 万块 79 ms；实机 110–410 ms），每开、每关一个包各两次，是 2026-12-22 实机所有 200 ms 以上单帧的来源。现在只有泄漏探针 `probe swobj` 运行时才量（`MeasureHeap`），平时记 -1。关包每 tick 最多一个，地点自己的包到任务结束才关（[streamworld-objects-re.md](streamworld-objects-re.md) §5.8）。
2. **分级**（每帧，对每个 live 块）：玩家前瞻线段（现在 → 4 s 后，速度封顶 400 m/s）到每个单位占地盒的距离，`NearNow` 带 150 m 滞回判近处，`UnitShow` 决定这一帧要单栋还是低模（§8.1，交接不留空）；状态表一变（事件或清空，代数 +1）就重算各组的「已标记」（有成员已毁或缺部件）。不再要的 ready 项直接放掉，placed 项撤下（Delete，单栋先放 AI 障碍并 `navchanges::Changed`）。
3. **造**（工作线程，环里最多两批，后一批等前一批造完才开始，所以线程不空等下一 tick；先排「想要」的，再排预建的）：所有 live 块里「想要、还 idle」的项按距离取最近的，每批 32 个，能派的批次（最多两批）同一 tick 都派出去，在游戏线程布局碎片（离线量 1.9 µs 一个，两批约 0.12 ms，不看 tick 预算），工作线程（带 Havok 路由 `RouterUp`）先用 `Missing` 做硬门并持有命中（第一次命中会把模型 / 碰撞载进缓存，原来在游戏线程上，一批 3–5 ms），再逐个跑 `0x111020` 建 Preload。所以低模在块进入预取范围时就造好，单栋在单位进入近处（含前瞻）时才造。
4. **发布 / 回收挂点**：`streamworld.cpp` 的 `Publish` 在块换到新位置时调 `StreamWorldPropsBlockOut(旧 key)` + `StreamWorldPropsBlockIn(新 key, 原点)`（原地重建不调），`Park` 在块在场时调 `StreamWorldPropsBlockOut(key)`。两者只入队（自己的锁），本模块的 tick 排在 StreamWorldTick 之后取。这是唯一改到地形运行时的地方，就是合并点；地图名由 `terrain_destruct.cpp` 的预载钩子在 `StreamWorldMapLoading` 旁边调 `StreamWorldPropsMapLoading` 给（读 `Mods\MAP\<名>.PROPS`）。任务 reset 与地图预载先后不定，表在游戏线程上按「新表到了」取，取前把旧的放掉。
5. **挂接**（游戏线程，只按时间预算）：已发布块里「想要、已 ready」的项全局按距离排序，近的先挂，用到整个 tick 的预算 `StreamWorldPropsTickUs`（默认 1500 µs，从 tick 开头算，前面各步用掉的也计在内）为止；玩家此刻近处半径内的排在前面，至少挂 64 个（`sp::AttachLeast`，线程自己的时间约 10–20 µs 一个），其余至少一个：cinfo `0x125AF0` → 工厂 `0x111C50` → MapMgr+0xD8 登记 → Preload vtable 槽 0 挂接。
   - 低模挂上记 `SWPROP far in group= block=`；单栋按状态重建时记 `SWPROP replay`。
   - 一块想要的项都挂上时记 `SWPROP ready block= singles= fars= ms=`，ms 是从发布到挂齐，就是玩家能看到的弹出延迟；同一行带 `own_bodies`（挂上项自有的碰撞体数；不再记全世界活体数差 `bodies_delta`：它把同时进出的地形块和别的块也算进去，首次实机里出现过负数）。
   - 造好之后若原点变了（地图平移）或该物件的状态变了（别处来的事件），在游戏线程上用新位置 / 新部件集重建这一项再挂。
6. **拆除**（块回收，或从未发布的块离开预取范围 + 512 m 滞回**持续 2 s**，跳跃时立刻：前瞻随速度摆动不再让块放了又租）：所有项分摊到多个 tick 撤下（同一预算，每 tick 所有块合起来至少 16 个，过期后的注销也算在内；以前一 tick 撤完，1448 栋的块要 14–17 ms）→ 等 weak_ptr 过期 → 注销 `0x1243D0` → Preload、碎片、记录槽位进退役队列（退出剔除 → 等栅栏 → 释放）→ 放租约，包由 map_packs 在无人持有时关。记 `SWPROP gone ... own_bodies=`（过期后仍在物理世界里的自有碰撞体，应为 0）。拆的过程中块又要用（再发布，或进了预取范围）：不等拆完，当场转回 live（`BringBack`，`SWPROP back`）。
   - **拆到一半回来**（2026-12-23；以前只置 `again`，拆完才重开，2000 件的块最坏约 2 s 连碰撞一起缺）：还立着的、已造好的原样留用，障碍、注册、租约不动；已 Delete 的过期后按正常预算补建；放弃过的重试；状态表从头再过一遍，离开期间倒的按废墟重造（`RuinAtOnce`，日志 `felled=`），不当着回来的人补播一次倒塌：当场全部退出绘制（`LeaveCulling`，不会露出完好的楼），再由 `UnseenStep` 按每 tick 的份额撤下，近的先撤、排在别的放手之前，对象一过期就造废墟，已拆的不再造。租约本来就留到拆除最后，包没关过。房间原点变了的块回来时，按旧原点立着的件按同一份额换掉。
   - **刚瞬移走的那片先留 3 s**（`kHoldMs`、`HoldNear`）：玩家起跳时在近处的单位这段时间既不拆，也不换低模（`TearWalk` 先跳过它们，块里别的照拆）。全拆再造要约 50 个 tick（第 6 轮：离开 30 s 回来，约 1400 件缺 750 ms，工作线程一批 32 件是瓶颈），所以只加快补建达不到 200 ms，得留着。每次起跳都重新计 3 s（`HoldAnew`）：块在起跳前一刻还是活的，或正是这一 tick 才开始拆的；早就在拆的不算，它的「近处」是那时的。
   - **离开超过 3 s 才回来的**（2026-12-23）：整片补齐仍是那个量级，所以先补要紧的。批次和挂接按每栋自己的占地距离排（以前按所在远景组的距离，同组成员不分先后）。玩家 10 m 内（`kFootReach`）想要的单栋在当个 tick 造好并挂上：等在外的批次，自己的排在后面（仍在工作线程，仍过 `Gate`）。每次落地总共只等 50 ms（`kFeetWaitMs`：至多要等在外的两批加自己的一批，第 7 轮 46 个 tick / 750 ms 造完 1448 件，一批不超过一帧，合三帧）；**预算是墙钟的，不能拿它卡脚边的楼**（2026-12-23，布拉格）：落地那一 tick 等工作线程就花了 4.6 ms，过了 1.5 ms 的预算，于是只布局 4 件、每 tick 只挂 1 件；机器忙、线程被抢走时每一 tick 都这样。第 10 轮 60 m 内 25 栋因此花了 265 ms（其中一帧就有 294 ms），平飞时也因此各有一帧缺 2–3 栋。现在布局不看预算，近处的至少挂 64 件：预算全被占满时 25 栋由 26 个 tick 变成 2 个，957 栋 16 个（`streamworld_props_check` 的 `LandingChecks`，按工作线程每 tick 交得出两批算）。要再快只有两条路，都没做：离开后保留更久（现在 3 s），约 1000 栋的 Preload、碰撞体和障碍要一直占着，还占 16384 个记录槽位，换来的只是 30 s 内瞬移来回这一种情形；多个工作线程同时造，原版构造能否并行没有查过。到点没造好的、记录槽位用完（件停在 idle：不试，也不为它等空在外的批次）的都留给正常批次，工作线程卡死也只多这 50 ms。记 `SWPROP feet n= later= us= waited_ms= of= limit= slots= after_ms=`（`of` 是这次落地还剩的额度）；同落点地面当场铺（`LayStanding`）一个道理，飞在楼顶 10 m 以上的不算。有人站在位置上的楼先不挂，见下一条。
   - **不把人关进补建的楼里**（2026-12-23，`RoomFor`，每栋挂上之前问一次）：楼的碰撞体是网格（`hknpCompressedMeshShape`，只有各个面，里面是空的），角色靠求解器接触移动（`docs/dreadnought-plan.md` 的步行控制器一节），所以碰撞出现时整个人在里面的，离墙面远就没有接触、没有东西推他，也走不出来，除非楼倒。原版的楼任务一开始就在，这种情形不会发生，我们没有找到它替嵌入单位做的任何处理（没有实机试过把单位关进去）。规则：
     - 只管空心的（def 类型 1、11 的楼）；树和树丛（类型 6）只有树干，人本来就走在里面。「在里面」＝在占地凸包之内，且在楼底和楼顶之间（`ShutsIn`）；站在楼顶、桥上、天上的不算。
     - 本机玩家活着、步行：沿来路（到落点的直线，最多 64 m）每 0.25 m 找一点，要有真正能站的地面，并且不在任何楼的占地里（包括这栋、别的楼、盖着落点的楼，`WayOut`）；找到就挪过去、同一 tick 挂楼，记 `SWPROP out`。站立面用 `MapGroundNear`（原版地图射线，第 22 层，只碰 15–20 和 26 层，跳过会动的刚体，头顶 2.5 m 要空），取离走过来的高度最近的一层，所以弹坑、桥面、桥下、平台都对。按层表核过（`tests/layer_check_test.cpp`）：这条射线碰的地图层，士兵步行的身体（层 1，`HumanBase` 构造 `0x56A5C0`）全都碰，所以它给的面一定托得住人；单位的身体都不在这些层上。头顶那一段依赖过滤器（`docs/bigworld-re.md` §5）：没有过滤器时站在那里的人自己就会挡住它。
     - 找不到点、玩家在载具里（`StreamWorldAboard` 看载具本身；`human+0x380` 的 `0x80` 在指挥视角下步行也会置位，不能用），或者里面是 NPC、敌人、载具、别的机器的玩家（`StreamWorldBodies`，不归我们挪）：这栋先不挂，记 `SWPROP waits id= for=`，等位置空了再挂，记 `SWPROP waited ms=`；其它楼照常。它所在的远景组若已有低模在场，低模留到这栋挂上为止。`SWPROP ready` 带 `waits=`，等着的不算缺楼。死了的玩家不管。判断只看位置，不看层：`MonsterBase`、`FlyingDyno`、`ShellFish`、501 的行走体在层 4，本来就穿楼（层 4 不碰 15），关不住，但也会让楼等它走开；只是晚出现，不会出错。
     - 刚刚还立在那里、只是换原点或拆到一半回来而重挂的（`Item::stood`）不问：位置上的人本来就和它共处。
   - **退役而不是当场释放**（2026-12-15，瞬移 4344 m 后渲染线程 purecall 崩溃）：渲染线程画上一帧时游戏线程已在跑下一帧的步进（帧末 `0x111CC20` 录一条置位命令再等它），这次绘制沿 `RenderModelGroup` 的单元链表（`0x175C67` 对每个单元调 vtable 槽 1）走 Preload 的 RenderObject 单元（Preload +0xC0 / +0x180 / +0x240）。原版任务中途从不释放 Preload；插件在对象过期的同一帧 / 下一帧就 `DropStrong`，单元析构把 vptr 打回抽象基类 `MapRenderer::ModelRenderer::RenderUnit`（`0x176B9C0`，槽 1 是 purecall）并释放，正在画的那一帧就 abort。现在 `FreeItem` 把 Preload、碎片（对象和 Preload 都从它读）和记录槽位一起压进 `RetireQueue`（`streamworld_props_logic.h`），盖上渲染栅栏的完成计数（`frame_pacing.cpp` `RenderFencesPassed`，每次栅栏等待成功 +1），计数再前进 `kRetireFences`=2 次后才释放，在 tick 末尾、每 tick 至少 16 个、其余用挂接剩下的预算（以前在 tick 开头一次放完：2026-12-22 第五轮瞬移 6.5 km 后一次放掉约 1900 个，与之同窗的最长 tick 是 12.2 ms，其中 `setup` 11.7 ms）；就绪项因原点平移 / 部件变化重排（`Relay`）也是新分配碎片、旧的一对退役，不再原地覆写。渲染栅栏钩子没装上时物件整体拒绝（`SWPROP refused: the render fence wait is not in`）。队列容量预留 2 × kMostLive（每项至多占一个槽位加一次重排），满了只会留着不放并记一行。任务结束时队列里的和 stuck 一样留给旧地图。summary 带 `retired=`（在队列里）和 `retired_freed=`（本图累计释放）。
   - **先退出剔除再等栅栏**（2026-12-22，实景地点 200 m/s 飞行时剔除线程 purecall 崩溃）：Preload 的构造就把三个渲染对象登记进 Umbra（`0x157580` → `0x10A230` 排队，下一步开头 `0x705A60` → `0x11D9C0` 执行），与挂没挂接无关；原版退出剔除只在 Preload vtable 槽 1（`0x159370`，对三个各调 `0x11B2880`），由 MapObject 的析构调。所以**造好但从未挂接**的（不再要的 ready 项、`Relay` 换下的旧件、挂接失败的）放掉时仍在 Umbra 里，栅栏过后的下一次剔除就把 `setResult` 打到已释放的单元上。契约：登记已执行（构建线程的在批完成时、游戏线程造的在造完当场执行，都不进原版队列）→ `0x11B2880` 摘掉三个 → 摘除之后再过 2 次渲染栅栏 → 才释放。`ReleaseRetired` 按这个次序走（`map_spawn.h` `CullingSettled` / `LeaveCulling`，对已由对象析构摘过的是空操作），`RetireQueue` 从摘除那一刻起数栅栏；summary 带 `retired_culled=`。探针 `streamworld_objects.cpp` 同样多一个 `kUndraw` 阶段。
   - **任务结束时真正释放**（2026-12-22 改；以前搁置不放，Preload 引着包，包永远关不掉，换几张图就用光 32 个包槽）：脚本 `FreeResourceGroup(2)` → `0x70E330` 依次放资源组、清渲染、`0x119290` 清图；那时场景对象已由场景重置析构。插件在它最前面（`mission.cpp` ReleaseGroupHook → `StreamWorldPropsSceneOver`）等构建线程、放名字引用、障碍和租约；对象已过期的件退出剔除，用 `0x111CC20` 同步等两次渲染栅栏后释放；接着 `mappacks::SceneOver` 把没人用的包一次关完。重来（RETRY，图不换）走同一段。重来时对象还活着的留在 `left` 等它过期；任务结束时图马上就没，那时还活着的只能丢下（记 `are lost`，正常不该出现）。日志：`SWPROP scene over: ... waiting for their objects=0 for the draw=0`、`MAPPACK scene over: closed= still_open=0`；没关掉的逐个记 `MAPPACK scene over: <包> still open, users= referencers=`。退场时脚本会放好几次资源组，看下一次开包前的最后一行，`still_open` 不为 0 就判失败（`streamworld_analyze.packs_left`）。
   - 每 10 s 一行 `SWPROP summary`（各阶段块数、在场单栋 / 低模、最坏弹出延迟 / 单帧耗时、事件数、AI 障碍的累计登记 / 撤销 / 在持、泄漏碰撞体、近处缺栋的帧数、楼层结构登记数 `regs` / id 索引数 `reg_ids` / 没有对应近处物件的登记 `reg_orphans` / 探针登记 `probe_regs` / 坍塌状态数 `collapse_states`；分析器要求 `regs == reg_ids`、`reg_orphans == 0`、`collapse_states ≤ regs + probe_regs + 64`）。
7. 位置：游戏坐标 = 世界坐标 − 物理原点；y = Ground + dy − 原点 y。原点平移时 shiftWorld 只搬碰撞体，已挂物件的渲染矩阵不跟着动（`streamworld-objects-re.md`）。所以按旧原点立着的件由 `Settle`（`OtherOrigin`）按每 tick 的份额撤下，再按新原点造；`TakeHooks` 收到新原点时把所有块的 `heldUntil` 清零，滞留只留按当前原点立着的单位，否则正在拆、又被滞留的楼不走 `Settle`，会在旧坐标上留下幽灵楼。

## 4. 破坏状态

### 4.1 原版事实

逆向结论（只写结论，RVA 为 EDF.dll）：

- 置「已毁」标志 +0x188 的只有两处：
  - 槽 15 的 `0x125A4F`：调槽 14 和联动破坏 `0x1278F0`。
  - 掉血路径 `0x1267A0` 的 `0x126951`：同时写 +0x19C = 0，并调 hkai 障碍更新 `0xEC160`。
- 槽 14 `0x143530` 对每个部件跑 `0x1432E0`，请求一个 CrashModel（`0x118CD0` → `0x12C2C0`，倒塌动画 / 碎片 / 音效）。下一帧槽 3 `0x143680` 用 `0x171E30` 把部件藏起来。
- 两条置 +0x188 的路都是**先置位、紧接着调槽 14（vtable +0x70）**（`0x125A4F` → `0x125A56`；`0x126951` → `0x126957`）；快照恢复 `0x127960` 也调槽 14 但不置 +0x188。所以「槽 14 被调用时 +0x188 已置」就是「这一刻被毁」（H）。
- **被毁后原版会放掉这个对象**（实机 2026-12-14 跑 2：探针强制破坏的 6 栋，下一次 500 ms 巡检时 weak_ptr 全已过期，没经插件 Delete）。静态没找到显式 Delete：槽 15 / 槽 14 / `0x1432E0` / 槽 3 `0x143680` 都不调 `0x118A1B0`；`0x1432E0` 用 `0x118A4B0` 置、槽 3 用 `0x118A3E0` 清对象 +0x1A 的场景登记位，插件件只有场景一份强引用（工厂 `0x1195A20`，插件持 weak），推测是登记位清空后场景放掉了引用（M，未证）。对象析构时 Preload 槽 1 摘除，`_gr` 地面随之消失。插件不再靠轮询抢在释放之前读 +0x188（见 §4.3）。
- hp：构造时把 def +0x18 抄到 +0x198（上限 / 无敌标志）和 +0x19C（`0x125E0F` / `0x125E19`）。槽 13 `0x142E70` 按命中把部件一个个打掉，不掉血，所以「打坏但没塌」体现在部件上。
- **原版没有「以已毁形态构造」的入口。** 快照恢复 `0x11C960`（`is_destroy` → `0x127960`）也是伪造 GDI 标志后走槽 14：会出 CrashModel 和音效，不写 +0x188 / hp，不调 `0xEC160`。脚本 native `MapObjectDestroy*` 走全套特效。

### 4.2 选的路：重建时直接以终态构造

状态表 `States`（`streamworld_props_logic.h`）按物件 id 存三样，事件与顺序无关：

- destroyed：一旦为真就不再变回。
- hp：取最小值。
- 打掉的部件：位掩码按位或。

重建时按 `BuildFor` 的结果构造：

- **已毁**：用同一模板，但部件全部去掉，只剩条目的 `_gr` 地面模型和它的碰撞，也就是原版倒塌后留下的样子。工厂之后直接写 obj +0x188 = 1、+0x19C = 0，不调槽 14，所以不出 CrashModel、音效和碎片。模板没有 `_gr` 时整个不建。
- **部分损坏**：去掉已打掉的部件再建（全被打掉但没塌时保留第一个部件），工厂之后写 +0x19C = 剩余 hp。

**只在重放时用终态**：上面两种只用于「块回收后再回来」和「后进房的客人」——物件是按状态表新建的。物件在场时被炸，走的是原版破坏流程（倒塌动画、碎片、音效），本模块不插手，只在之后读到 +0x188 / hp 变化时把终态记进状态表。

不选「建完再跑原版破坏流程的无特效分支」：这样的分支不存在，槽 14 必出 CrashModel，快照恢复路径也一样。也不选「自放瓦砾模型」：`_gr` 就是原版的废墟地面，不必另做。

实机待核：`_gr` 是否经条目 +0x10 绘制。若不是，已毁物件退化为不建。

### 4.3 状态采集与联机

- **被毁当场记**：插件把 `MapObject_Structure` vtable `0x176B818` 的槽 14 链上 `CollapseHook`（`edf::ChainVtableSlot`，换前核对是 `0x143530`）。调用时 +0x188 已置、且记录号 +0x1A8 是插件的（`0x40000000 | slot`）就记下（任意线程，256 项环形表加锁），游戏线程的 tick 取出：该项标 fell、放 AI 障碍、记 `SWPROP fell id=`，房主（或离线）发 destroyed 事件。fell 的项被原版放掉后记 `SWPROP let go ... fell=1`，按终态（已毁＝`_gr` 废墟）当场重建：每个 tick 在算 want 之前查 fell 且对象已失效的项（`FallStep`），旧的 Preload / 碎片 / 槽位进退役队列，在游戏线程上铺新碎片、建 Preload、挂上（`Succeed`），和原版放掉在同一 tick，这一帧的绘制里废墟已在原处（以前走 TakeDown → 下一 tick 过期 → 构建线程批构建 → 挂接，中间约 2 帧这栋楼什么都没有）；客人房主事件到达前也按本机 fell 重建。没 fell 却被放掉的记 `fell=0`，分析器判 FAIL。
- 在场物件每 500 ms 读一次 +0x188 / +0x19C，与状态表比较（`NewEvents`）：hp 与被打掉的部件靠它（destroyed 也会兜到，但已由槽 14 先记）；hp 比表里低出耐久的 5% 以上一条 hp 事件。事件数据 22 B（`EncodeEventData`：版本、kind、id、hp、部件位）。部件被打掉：读 Preload 每个部件的渲染项可见位（下条），隐藏的按 `TemplatePart`（第 j 个保留部件 → 模板部件号）映射成模板部件位，表里没有的发一条 broken 事件（带已知位的并集）。
- 部件可见位（H）：槽 13 `0x142E70` 对命中的部件调 `0x1432E0`（请求 CrashModel，部件入 obj+0x1E0 队列），下一帧槽 3 `0x143680` 对队列里每个部件调 `0x171E30(渲染对象, 部件+0x118, 0)` 清可见位；`0x171E30` 全 DLL 只有 `0x14371F` 这一处调用，所以「位清了」就是「被打掉了」。渲染对象由 `0x1594E0` 按 `[部件+0x110]` 的字节选（空 / 其它 +0xC0，3 → +0x180，1 → +0x240），项在 `[渲染对象+0x78] + 项号×0x50`，标志 u16 在项 +0x24，bit0 = 绘制（`0x170B50` 读它）。项号 −1 的部件没有渲染项，不判。
- 掉血和掉部件只由房主（或离线）发。**倒塌由看见它的机器报**：流式件不在原版网络组里，原版不发它的击杀消息，别的机器又会丢掉远端攻击者的伤害，所以只有开枪那台倒（docs/streamworld-objects-re.md §6 第 5 条）。客人倒的走 `report` 给房主编号，其它机器上还站着的由 `FollowStep` 用槽 15 跟着倒一次，日志 `SWPROP follows the room's fall`。带结构的楼仍由房主判定、BULD 回放。
- 房主给事件编号（`StateEvent.seq`），与地形挖坑走同一条房间通道：块状态事件（`streamworld.h` `StreamWorldRegisterState` / `StreamWorldPostState`，channel objects = 1）。首次读地图时登记 `(1, StreamWorldPropsState, StreamWorldPropsStatesClear)`；房主（离线也是）发事件时由房间编号、本机应用并广播。新一局（新 run）由房间调 clear 清表，任务 reset 不另清。
- 客人只应用房主的事件。状态表用于重建，也让还站着的同一件跟着倒（上条）。被毁后什么都不剩的件（没有 `_gr` 也没有楼层：树、单层屋）也一样：还在这里的先跟着倒，等它没了才记「此处无物」（`sp::NothingOf` / `sp::FallOf`）；先记的话 `FollowStep` 会跳过它，别的机器打倒的树在本机一直站着。血量不合并（原版也只同步击杀）。
- 晚进房的客人随房间的表收到全部事件（逐条回调 apply），哈希轮次一并覆盖；`States::Serialize` / `Hash`（`SWPS`）留给离线检查对账。

## 5. 与原版系统的关系

静态逆向结论（H = 汇编直读，M = 含推断；未实机验证）。

| 系统 | 原版怎么取建筑 | 插件物件 | 处理 |
|---|---|---|---|
| 寻路 / navmesh 障碍 | 地图加载时读离线烘好的导航资源（`0xEF180`：`World+0x28` = 资源 +0x50，头 `DMVN` 版本 0x130，+0x14 障碍数，开关字节初值 1）；`0xEC160` 只排一条命令（`0xEB8B0`），执行时对两个 ai::World 调 `0xF39A0` 按记录号翻 `World+0x38[idx]` 的开关。运行时只能开关已有障碍（H） | 不在烘好的表里 | **已实现，两件事分开**。**寻路**：真实地点的建筑和树在安装时就切进导航网格，每个物件一组、记录号＝它在 `.PROPS` 里的序号（`docs/streamworld-data.md` §11）；站着什么都不用做，被毁时插件对该序号调 `0xEC160` 打开它的组（`aiobstacle::Open`），summary 记 `ground_opened=`。士兵 AI 由房主跑，楼却可能倒在远处客人身边，所以按房间状态表的 id 开，不管那块在本机加载没有（`GroundStep`；载图后、状态清空后把全表重放一次，清空后不再被毁的关回去：`0xF39A0` 第三个参数写 0 就是关）；两张网格各查各的，只有一张有这个组也照开（`aiground::BakedIn`）；没有这张表的地图（测试场）照旧通知栅格寻路。**局部避让**（`src/ai_obstacle.h` 的障碍，进 `World+0x20D0` 的 `hkaiCollisionAvoidance::System`，只把走近的人推开几米，不改变路径——2026-12-22 实机路径穿楼就是把它当成了寻路障碍）：挂上时对 world 0 / 1 各调 `0xEBCE0(aiMgr [0x20B2AB8], &shared_ptr, world, cinfo)` 登记模板轮廓（模板坐标系的点 + 物件矩阵，cinfo +8 vec4 点、+0x18 点数、+0x20 行矩阵、+0x60 过滤器空＝全层）。构造 `0xEA500` 当场把点抄进点云轮廓生成器 `0xD57EC0`，命令 `0xEB780` → `0xF27C0` 把第二份引用放进 `World+0x2110`；`0xF3AA0` 每步摘掉 use_count 为 1 的（H）。所以撤销＝放掉自己那份：被毁（每台机器各自看 +0x188）、块开始拆除时放。任务结束时也放：障碍对象（`0xEA500`，析构 `0xEA740`）只持有自己的轮廓生成器，不指回 World，World 先没了也能放（H）。点的 w 原版从 SGO 记录取，生成器不读（M），填 0。原点平移：导航网格不随平移（`streamworld_shift.cpp` 跳过 navmesh），障碍按挂上时的游戏坐标登记，块按新原点重挂时重新登记。真实地点的中央 ±2048 m 有自己的导航网格（`docs/streamworld-data.md` §11），障碍就登记在它上面；测试场和中央以外的流式块没有，那里的地面单位走插件自己的栅格寻路（`ground_navigation.cpp`，按地图射线取地面与净空）：挂上、被毁、拆除时都调 `navchanges::Changed(占地盒)`，让经过这片的路线重搜，射线自然碰到新楼的碰撞体。日志：`SWPROP ready ... obstacles=`（本块登记数）、`teardown ... obstacles_released=`、`obstacle gone id= (destroyed)`、summary 的 `obstacles_live / obstacles_in / obstacles_out` |
| 雷达 / 小地图 | `0x82B4D0`（HUiHudRader 槽 2）只画阵营单位、道具箱、标记和地图边界，不引用 MapMgr（H） | 原版建筑也不画 | 无需处理 |
| AI 视线 / 射击遮挡 | 物理射线（`0x62DE60` → `0x11A7EE0`），命中 body 经 `0x108260` 找回对象（H） | 刚体由原版槽 0 `0x159310` 建，层同原版建筑，会挡（M）；前提是登记了 MapMgr+0xD8（探针已做） | 无需处理 |
| 支援空投 / 炮击 | 落点即标记弹的物理命中点（层 22 射线 `0x233BD0`），集装箱刚体直落（`0x5E8C00`），无避让搜索（M） | 会被打中 / 压到，与原版建筑相同 | 无需处理 |
| 建筑统计 / 任务结算 | MapMgr `[0x20B2990]` 的引用只在建图脚本命令和 MapObject 自身；遍历 MapMgr+0x140 的只有加载、快照 `0x11C960`、联动 `0x11E880`；破坏链不写全局计数（M） | 原版不统计建筑损失；物件不进 +0x140，只影响快照与联动破坏 | 无需处理（快照不覆盖物件：它们的状态由 §4 的状态表管） |

## 6. 真实建筑 → 物件表（`tools/streamworld_props_buildings.py`）

`tools/worldmap_buildings.py` 产出包（`EDF6BLD_<站点>_<bx>_<bz>`）和自己的物件表 JSON（`<站点>.buildings.json`，格式见 [streamworld-buildings.md](streamworld-buildings.md)）。转换器把 JSON 变成本表，包原样装（运行时按名问所有附加包的索引，`map_packs`）：

```
python tools/streamworld_props_buildings.py --json DIR/prague.buildings.json --map <地图名> --out DIR2
```

- **模板**：每个（模型, 耐久）一个（生成器的耐久按形状和面积算，同模型同值；不同时分开，名字加 `.d<n>`）。def 名 `<stem>.mosb`，一个部件：模型 `<stem>.mdb`、碰撞键 `<stem>.hkt`、LOD `<stem>_lod.mdb`；`_hk` 与条目名全空（生成器不出碎块和废墟地面，被毁整栋消失，§1）。def 类型、SGO、记录和部件其余字段借供体：楼借 NW_KITAGUNICITY 第一条类型 1 的楼记录（只留一个外壳部件），树等小物件借第一条类型 2 / 4 / 5 / 6 的（类型定碰撞层：1 → 15，后者 → 20；2026-12-23 以前楼也借了小物件「公交车」的，落在层 20）；早先统一取第一个「`.mosb`、单部件、无链接」的记录（与 `streamworld_objects.cpp` `ReadStockModel` 同规则）。轮廓是 `size` 的盒（原点在占地矩形中心、地面上：x ±w/2，z ±d/2，y 0..h）。
- **物件**：id 取 JSON 的 16 进制 id；x / z 原样；yaw = `radians(yaw_deg)` 折回 [-π, π]（JSON 的 R_y 右手系与运行时 `YawMatrix` 同向）；dy 取 JSON 的 `dy`（v4）：楼立在占地内最高的地面上，运行时把物件放在中心点的基础地面（水面处是水底）上再加 dy，生成器用同一份高程算出两者之差（docs/streamworld-buildings.md「坡地」）。
- 转换时核对每个模板要的名字恰好由 JSON 同目录的一个包索引应答。

### 6.1 容量（布拉格 / 名古屋荣样例实测）

| 站点 | 楼 | 模板 | 块 | 最密的块 | 表大小 |
|---|---|---|---|---|---|
| 布拉格 | 2730 | 2726 | 4 | 884 栋 / 884 模板 | 9.9 MB |
| 名古屋荣 | 4777 | 4773 | 4 | 1678 栋 / 1676 模板 | 17.3 MB |

- **模板号 u16**：v1 的上限 4096 撑不住荣（4773），v2 放到 65535。模型几乎不复用（每栋一个），所以模板数≈楼数；单站点 65535 够，更大的区域要按块分表或者让生成器复用形状。
- **表大小**：每个模板约 3.6 KB（头 856 + 部件 816 + SGO），荣 17 MB 常驻。能用，但浪费在 UTF-16 定长名字上；量再大时把名字改成字符串池（格式升版本）。
- **挂接**：每帧 4 栋时，最密的块 1678 栋要 420 帧（60 fps 约 7 s），布拉格 884 栋 221 帧（约 3.7 s）；Preload 是每栋一个（模型不复用，没有共享），工作线程造 1678 个 Preload 也在同一量级。玩家以 100 m/s 以上移动时，预取多出的约 500 m 只够 5 s，会看到整块楼晚几秒冒出。
- **在场上限**：`kMostLive` 16384；3×3 块环都像荣最密的块时约 1.5 万栋，贴着上限。
- **要改的方向**（未做，下一段）：按距离分级——只在玩家周围约 500 m 内挂单栋（带碰撞、可破坏、带轮廓），更远的块用生成器预先合并的每块一个低模（无碰撞、不可破坏、一个 Preload），近处挂齐后再撤该块的低模；挂接预算改为只按时间（µs）不按个数，单栋按到玩家距离排序先挂近的。这样每帧挂的只是一圈近处的几百栋，在场数和 Preload 数都降一个量级。

## 7. 实机探针（`tests/autopilot/streamworld_props_run.py`）

一条命令（父会话排队跑，子代理不排）：

```
python tests/autopilot/streamworld_props_run.py [--dist 100000] [--speed 200] [--destroy 6] [--break 4] [--settle 60] [--walk 3] [--place PLACE]
```

`--place sakae` 在那个真实地点上跑同一套（`tests/autopilot/streamworld_place.py` 现场生成它的楼和树，跑完还原），不用测试生成器的物件；另外判地点自己的那些行。

- 装：测试场（`testrange/gen.py`，地图 `AF_STREAM_RANGE`）须先装好；测试生成器的 `AF_STREAM_RANGE.PROPS` 和 `EDF6SWP_TR_0..2` 包（运行时现切，测前备份同名文件、测后逐字节还原或删除）；ini `StreamWorldProps=1`（物理世界由地图自动定）（近处半径用默认 500 m）。
- 驱动：`probe streamworld racetrack ... digs=0 tow=1`（拖着玩家绕跑道，物件预取跟着玩家走，每圈回收块）+ `probe swprops destroy= break= settle=`（插件导出 `EDF6VehicleCrew_StreamWorldPropsV1`，autopilot 转交）。探针在 settle 秒后：只挑**跑道回收过的块**里的单栋（一直在场的中心块不会再回收，被毁的楼就没有重放可看；不够 N + M 个单位时每秒再试，最多等 180 s，`SWPTEST armed ... waited_ms= candidates=`），对 N 个不同单位里已挂上的站立单栋（离玩家远的先挑）走原版强制破坏（槽 15 `0x125A30`，GDI flags 4，先核槽位与函数头），对 M 个物件清最后一个部件的绘制位（模拟被打掉）；每 10 s 记 `SWPTEST frames n= p50= p99= max= tick_p99_us= tick_max_us= slow= slow_tick= slow_worker= worker_frames=`（ms，每帧 tick 间隔；插件 tick 按阶段 setup / prefetch / batch / leases / attach / blocks / summary 计时，slow＝> 50 ms 的帧，slow_tick＝其中本插件 tick 超 4 ms 的，slow_worker＝其中构建线程在跑的；tick 超 4 ms 时另记 `SWPTEST tick worst` 各阶段 µs；> 200 ms 的帧逐帧记 `SWPTEST stall ms= tick_us= worker= top=`）、`SWPTEST obstacles held= in_world=`（控制块 use_count ≥ 2＝AI world 已收下自己那份引用）与 `SWPTEST near r= speed_max= frames= missing_frames= missing_max= jump_frames=`（这一窗里有多少帧在玩家近处半径内有能建的单栋没挂上，以及最高速度；在这一 tick 的挂接之后数，和这一帧的绘制一致——发布当 tick 就挂齐的预取块不算缺；跳跃后 10 s 内的帧不算在内，另记）、`SWPTEST watch id= st= ... fell= want= dist=`（探针打过的每个 id：所在项的状态、本帧是否想挂、物件自己的占地盒到前瞻线段的距离——按表里的物件量，块记录不在（st=-1）也量；只有没有玩家时 dist=-1）；每次跳跃 10 s 后（或下一次跳跃时）记 `SWPTEST jump d= missing_frames= missing_ms= cut=`（missing_ms：跳跃到最后一帧缺栋的时间；cut＝下一跳时仍缺）。
- 只保留本次启动的日志段（`build/streamworld_props_run.log`），崩溃报 CRASH 行。

判据（`tests/autopilot/streamworld_props_analyze.py`，离线测试 `tests/streamworld_props_analyze_test.py` 用造的日志逐条破坏）：

| 项 | 判据 |
|---|---|
| 跑完 | `SWRUN done`、无 CRASH、读到表、探针打满要求的破坏数 |
| 弹出延迟 | 每个 `SWPROP ready` 的 ms ≤ 1500（发布 → 块想要的项挂齐；`jump=1`＝跳跃后 10 s 内发布的，≤ 2500；任务开始随地形同步铺下的首批在第一个玩家采样之前发布，记 jump=0，按 1500 判，靠载入时开包满足），或者没超过 60 fps 下这段时间该有的 tick 数（`ticks=`：卡顿时插件 tick 很少，ms 是游戏的，记 NOTE）；failed = 0。跑 2 的 1618 ms 是任务开始首批发布（包刚开、未预取），2010 ms 是一串 350–837 ms 卡顿帧里只拿到个位数 tick |
| 近处挂齐 | 第一个窗口之后每个 `SWPTEST near` 的 missing_frames = 0：人到之前近处已挂齐（前瞻线段随速度放大）；报告最高速度 |
| 跳跃后挂齐 | 每个 `SWPTEST jump` 的 missing_ms ≤ 2500（预取看不到传送，从开包算起：开包 0.5–1 s + 造 + 挂；这是暂定上限，以下一次实测的最大值校准） |
| 远景 | 表里有远景组时至少一条 `SWPROP far in`；某组成员的 destroyed 事件之后，该组的低模不再挂上（§8.3） |
| 帧耗时 | 第一个窗口之后每个 10 s 窗口 p99 ≤ 50 ms，超了一律不通过：是本插件的（tick 超 4 ms 的过半；扣掉可能归本插件工作线程的时间后 p99 不再超限；或归它们的慢帧过半，见 §7.2）、慢帧时间一成以上没看见、或机器没被别的进程压过载，判 FAIL；不是本插件的而机器在**同一个窗口**里过载，判「INVALID（无效，需重测）」。插件 tick p99（墙钟）> 2 ms 同样一律不通过：本线程自己的处理器时间也超、没量到，机器没过载，或窗口里有 tick 站在可能归本插件工作线程的等待里（`tick_held_ms` 扣掉落地故意等的 `feet_ms`），判 FAIL；其余在过载窗口里判 INVALID。单帧 `SWPTEST stall` 的 `tick_held`（同样扣 `feet_ms`）> 4 ms 判 FAIL，机器忙不忙都一样 |
| 走了马上回来 | 真实地点作战段（`probe streamworld away`）：离开 30 s 回来之后再瞬移出去 1 s 就回。`SWPROP return near= missing= missing_ms= bodies_ms= whole=` 量近处半径内缺楼 / 缺碰撞到哪一刻为止（不看块在哪个阶段，没有记录的块里的件也算缺）；要求 whole=1，两个时长都 ≤ 200 ms（60 帧下 12 个 tick，工作线程最多补 380 件：允许补一小片，不允许整片重造）。返回的计时只在 `Debug=1` 或探针开着时跑 |
| 内存 | 跑道每圈末一行 `SWMEM phase=lap`，带物件探针时另有 `heap=`（进程堆里在用的）、`heap_commit=`（堆占着的）、`walk_ms=`，以及 `SWMEM props`（按种类的在场数：块、单栋、远景、就绪、障碍、注册、槽位、退役、状态）。判「在用的」＝提交 − 堆里的空位：第 2 圈起两圈差的一半，中位数 ≤ 1 MB / 圈。空位的增长只在它趋平时放过：后半程的两圈差之半取中位数也 ≤ 1 MB（末尾一个低值不算趋平；第 10、11、12 轮按这条分别是 1.5、1.3、1.5，都不过），一直涨照样不过；没有 `heap=` 就按提交判。由来见 §7.1 |
| 离开 30 s 回来 | 同一段探针的第一次返回：`SWPROP return` 的 `close=`（玩家 60 m 内应有的单栋数，要求 > 0）和 `close_ms=`（其中缺楼或缺碰撞的最长时长，≤ 200 ms），whole=1；`SWBATTLE nudge moved= ms= walked=`：回来后 2 秒内用移动摇杆朝四个方向各走 500 ms（streamworld-re「离开战区再返回」），至少挪动 0.5 m，否则判被卡；`walked=0` 判探针没推到人。`held=` / `held_ms=` 是因为位置上站着别人、有意先不放的楼（`RoomFor`，`SWPROP waits`）及最后一栋放下的时刻，不算进 `missing_ms`，仍算进 `bodies_ms`、`close_ms`、`whole`；走了马上回来那一次 `held_ms` 同样要 ≤ 200 ms。第 8 轮的 3140 ms 只有 1 栋（里面站着单位，扣了 3125 ms），60 m 内 8 栋 15 ms 就齐了 |
| 拆除 | 每个 `SWPROP gone` 的 own_bodies = 0（碰撞体全部离开物理世界） |
| 寻路障碍 | 每条 summary：`obstacles_in − obstacles_out = obstacles_live`（每个登记的恰好撤一次）；最后一条 obstacles_in > 0；`in_world` ≥ 90% `held` |
| 破坏重放 | 被毁 id 有 `SWPROP fell`（槽 14 当场记到）和 destroyed 事件；它的块在破坏之后有 `SWPROP gone`（探针只挑飞行中整块放掉过的块：记录走完 `SWPROP gone`、当时有件立着、且不是跳跃留下的，`sp::FlownFrom`；只退出地形窗口、仍在预取范围里的块会被 `SWPROP back` 接回，永远不回收，第 8 轮挑中了两个这样的块），且之后的 replay 为 destroyed=1、flag=1（槽 15 拒绝，不再播倒塌）——没有远景组的物件只在近处出现（§8.1），回收后只有 watch 行显示它又进了近处（want=1 或 dist ≤ 近处半径）才要求重放，没再进近处的记一条 note 不判；有组的回收后一律要重放；watch 行没有 want= 或 dist 为负（没量到，旧日志里块记录不在时就是 -1）的不当作「没再进近处」，判失败；有 `_gr` 时 render ≠ 0（地面模型已登记绘制；游戏线程当 tick 重建的废墟（Succeed / Relay）其 replay 行在下一 tick 记：Preload 构造只把 umbra 注册入队，`0x11D9C0` 在下一步 `OnWorldStepBegin 0x705A60` 才冲刷，当 tick 读必为 0），无 `_gr` 时 none=1；没有 `SWPROP let go ... fell=0`（没倒的对象被原版放掉） |
| 地面开关 | 不判，只供定位：地图的导航图到位或换了一张时记一行 `SWPROP ground graphs= opened= standing= not_in_every_graph=`，此时按状态表整张重放。导航图没到位时站着的楼不标「地面变了」（那个标记整个任务不撤，会让士兵一直走栅格）；开地成功了才记账，AI 管理器不在时下次再开。换图按元数据指针加一个局序号（取新表、任务重置各加一）认，同一地址上的新图也认得出；开过的记录不忘，同一张图留到下一局时会关回去。`0xEC160` 特征不符时只记一行 `AIGROUND refused`，开地从此关闭，不再逐 tick 重试 |
| 部件 | 被打掉的部件在之后的 replay 的 omit 里 |
| 内存 | racetrack 的 `SWMEM phase=lap` commit：第 2 圈起逐圈差的中位数 ≤ 1 MB，至少 6 个差；最大单步只报告不判（测试场自己有一次性约 62 MB 台阶） |
| 逐层坍塌 | `storeys=1`（带 `--place` 时默认）：玩家附近一栋至少 3 层的楼被打掉最下层，`BUILDING` 日志按裂开、从低到高分批放下、粉尘、原版碎块判，终态记进 `SWPROP state`。炸之前先把镜头固定在楼外高处对准它（`SWPTEST storeys view`），等它画出来再炸：原版不给超过 1 s 没画过的楼造碎块，命中行和 `BUILDING DEBRIS request` 都带 `drawn_ms=`，超过 1000 时失败原因会写明不在画面里（仍判失败）。爆心用地图射线找到一面墙、放在墙外 1 m（`src/streamworld_fall_logic.h`；楼的碰撞只有外壳，轮廓中心下方可能离每面墙都超出 3.2 m）。3 s 内没有新的塌落状态时，在另一面墙外再打一发并记 `SWPTEST storeys again`；判据仍按第一发判，只多说明第二发塌没塌。打之前记这栋楼每个刚体一行 `SWPTEST body part= body= added= kind= layer= at= off=`，每面墙一行 `SWPTEST side`（`fixed` / `map` / `building` 三种射线的米数，`wall=` 是墙的层，`layers=` 是 0–31 层逐层再打一次，记「层:米数:命中刚体的层」，`wrong=` 是与 EDF.dll 层表不符的层）；再一行 `SWPTEST groups`：对一个带碰撞组的刚体打异组、同组不碰、同组相碰三条射线。先试游戏自己的（只试已进世界的，`out=` 是没进的个数；没打中的前 24 个各记一行 `SWPTEST group passed`，写明那条射线先碰到什么），一个都打不中时用镜头固定时在头顶 3000 m 放好的自建箱子（`box=1`）。逐层与层表不符或组规则不符都不通过（`tests/autopilot/world_fit.py`） |
| 站位 | `storeys=1` 时：走位开始前看一遍已挂的每栋多层楼，`SWPTEST stand buildings= parts= bodies= lacking= not_added= not_fixed= away= most_off= worst=`。每栋现有的部件个个都有刚体（`lacking` 是不够的栋数，逐栋另记一行 `SWPTEST stand lacks`；只比总数时多的会盖住少的）；每个刚体都已进物理世界（不算还在排队的）、是固定体、位置就是楼在表里的位置（差 ≤ 0.05 m）；任一不满足不通过 |
| 走位 | `SWPTEST path` 的 walkers > 0、arrived = walkers、inside = 0（下文） |
| 卡住 | 最后一条 summary 的 stuck = 0 |

走位判据（`probe swprops walk=N`，跑法默认 3；`src/streamworld_walk.cpp`，纯逻辑 `src/streamworld_walk_logic.h`）：跑道开始前，等近处物件挂齐，在离玩家最近的 N 栋独立物件（轮廓短边 ≥ 6 m、长边 ≤ 60 m，四周 5 m 内没有别的物件）两侧各造一名支援兵（离轮廓 = 移动命令的到达半径 `NpcOrderReach`（6 m + NpcGuardRadius / 2，默认约 13 m）+ 3 m，两端也不落在别的物件里；2026-12-22 之前只有 4 m，人还没过楼命令就算完成、在楼前站岗，6 人里 5 个这样停下被判成没到；到达判据同一个半径 + 1 m），用地图面板的移动命令让他走到对面。直线必然穿过轮廓。每帧判他跟着的路径（原版导航网格的拐点，或插件栅格寻路的路点，取当时在用的那个）每一段和他的站位；深入轮廓超过 1 m、且该点头顶有楼（地图射线从楼顶往下打，停在脚下高度 + 1.5 m 以上）算 inside。轮廓是可见部件的外盒：屋檐和招牌会伸到人行道上方，L 形楼的凹口也在盒里而那里是空地，所以盒内还要问头顶（2026-12-23 前只看盒子）。最多 90 s，走完撤掉士兵，跑道才开始。日志是每人一行 `SWPTEST walker id= arrived= left= points= inside= deepest= navmesh= grid= body= at= goal= path= changed= searches=`（navmesh / grid 是各走法的帧数；body 是人自己站得最深的一次，与路径线段分开；path 是原版寻路最后的答复，searches 是搜路失败后插件让它重搜的次数），第一次进轮廓时另记 `SWPTEST leg inside`（人在哪、是哪一段、当时走的哪套）和汇总 `SWPTEST path asked= walkers= arrived= lost= points= inside=`。没走到的（或 inside > 0 的）另记 `SWPTEST stuck`：站位、`cut`（每张导航图里都有这栋楼自己的地面），再各一行 `ray=under / over / next / goal`：脚下、头顶、朝下一个拐点、朝目标的第一个命中，带刚体号、层、动静和它是哪个物件的（`owner`，0 = 地形或单位）。这条只判士兵；敌人没有单独造来走：它们用同一套原版寻路代理和同两个 ai::World，障碍是否进了 world 由上表 `in_world` 判。

### 7.1 布拉格第 10 轮每圈 +2.05 MB（2026-12-23）

圈末提交 9974.0 / 9964.7 / 9967.4 / 9970.1 / 9972.4 / 9974.2 / 9975.4 / 9975.0 MB；圈内 24 次发布时的提交中位数，第 2 圈起 9970.8 / 9972.5 / 9976.4 / 9979.8 / 9980.3 / 9981.3 / 9981.4。增量是 1.7 / 3.9 / 3.4 / 0.5 / 1.0 / 0.1。

每圈的工作量是一样的：远景低模进场 758–766 次，块租 28 次、放 28 次，发布 24 次，障碍登记约 2700–3300 次、释放一样多，退役的 Preload 约 4400–4900 个全部释放，常驻注册恒为 8，开过的地面恒为 7。按次泄漏的话每圈应涨一样多，实际从 3.9 降到 0.1，所以不是「每造一个漏一点」。荣同样 8 圈，中位数在 10570.5–10572.8 之间没有走向。

剩下的两种可能是堆里的空位（释放的块不还给系统，大小不一的块错开后要的空间变多，直到够用）和只进不出、有上限的缓存。那一轮只记了提交，分不开，所以没有下结论，只加了上表的记账，由下一轮的 `heap=` 判。

### 7.2 慢帧是不是构建线程造成的（2026-12-23，第 11 轮）

第 11 轮布拉格 16:32:37 那个窗口 p99 1913 ms，33 个慢帧里 27 个 `worker=1`，旧判据就判是构建线程。`worker=1` 的意思是「tick 开始时有一批在外面」，不是「这一帧在等它」，而且它跟帧长是反着来的：帧越长，玩家一帧飞得越远（平时 3 m，那段 20 m），每个 tick 都要新派一批，下一帧自然又是 1。

那一轮日志已经能排除的：整轮（到 16:38 为止）造的 46245 个 Preload 总墙钟 3.15 s，光那 25 秒里 21 个 `worker=1` 的长帧就有 21.0 s，全轮 60 个有 45.3 s。Preload 的构造再怎么算也填不满。没量到的是查名字（`Gate`，第一次命中会当场建模型）和「线程被挤走时手里还拿着锁」这两样，所以改成直接问两条线程。

**`src/thread_watch.h`**：探针开着时，一条最高优先级的线程每 4 ms 用 `NtQueryInformationThread`（类 40，单条线程的 `SYSTEM_THREAD_INFORMATION`）问一次游戏线程和**本插件在这个子系统里的全部工作线程**：物件构建（props）、地形块构建（ground，常驻，有活时才算）、真实地点的高度读取（place）、开包（pack）、物件探针的构建（objects）。状态分在处理器上 / 就绪但没有处理器 / 等页 / 等锁（临界区、SRW 是 `WrAlertByThreadId`，内核的 push lock、资源、互斥体也算）/ 别的等待 / 未知。工作线程先挂起着建好、登记完再放行，到线程真正退出才算完，所以「还没轮到处理器」和「正在退出」也看得见。

一帧里可能归它们的时间 `held` ＝ 至少一条在做活，**并且**游戏线程在任何一种等待里，或者就绪而某条工作线程占着处理器或状态未知。两次询问隔 25 ms 以上的那段算没看见（`unseen`），有线程在做活时也算进 `held`、记进 `worker_unknown`。这是从严的：等的是别的东西也先算它们的。`worker_at` ＝ `worker_run`＋`ready`＋`page`＋`lock`＋`wait`＋`unknown`；`at_*` 是各条自己的，会重叠。

判据：见上表「帧耗时」。50 ms 没动。没有新字段的日志超限一律 FAIL。探针自己每圈在游戏线程里走一遍进程堆（340–787 ms），那一帧单独记 `SWPTEST walked ms= walk_ms=`，不进窗口也不进 stall。

日志：`SWPTEST frames … slow_ms= slow_held= p99_free= slow_unseen_ms= tick_held_ms= feet_ms=`；`SWPTEST slow frames= ms= game_run= game_ready= game_page= game_lock= game_wait= worker_at= worker_run= … worker_unknown= at_props= at_ground= at_place= at_pack= at_objects= held= window_worker_ms= window_worker_cpu_ms= game_priority= worker_priority=`；`SWPTEST stall` 后面带同一组数，`tick_*` 是其中在物件 tick 里的部分。场景结束时探针和这条问状态的线程一起停（`SWPTEST over`）。

**`game_wait` 未归因**：第 12 轮慢帧里有 55.7 s 是这一类。它把事件、定时器、队列、同步读盘合在一起，日志里没有等待原因号，也没有被等的对象或调用栈，所以说不出等的是渲染线程、任务线程还是驱动。能说的只有：和开包没有重叠，等页是 0。

**物件 tick 自己等过构建线程（第 12 轮，已修）**：`bigworld_run.log` 第 9044 行那一帧 201 ms，`top=batch:149416 tick_wait=139 held=139 worker_run=0 worker_ready=0`。旧代码由构建线程置 `done`，之后它还要析构、记账、退出线程；游戏线程看见 `done` 就无限等线程句柄，构建线程这时被挤走，游戏线程就一直站着。正式游玩也走这条路。改法（`src/worker_end.h`）：不再有 `done`，**线程退出才算完**，游戏线程只零超时地问，没退出就下一 tick 再问；`FeetStep` 走同一处，只在落地自己那 50 ms 里等。开包（`map_packs.cpp` `Finish`）和物件探针有同样的写法，一起改了。仍会一直等的只有地图要走的地方，因为线程读的东西马上就没了：`LetGoAll`（场景结束、新地图开始）、`map_packs` 的 `SceneOver`、物件探针的 `Stop` / `ResetStreamWorldObjects`。

主线程的 `leases` 段会不会等构建线程（按代码）：不会直接等。`PollLease` 只零超时地问开包线程；`TakeDown` / `Expire` / `FreeItem` / `Wants` 只碰游戏线程自己的表。和构建线程共用的只有进程堆的锁、`regLock`（一次查表）和日志缓冲的锁（一次拷贝，写文件在另一条线程、另一把锁）。`leases` 里当场造废墟的 `Succeed` 会查资源缓存：`0x18DD30` 建模型时不拿整个缓存的锁，只拿那个名字的在途锁，所以只有同名才会等。

## 8. 分级：近处单栋 + 远景合并低模

### 8.1 规则

- **单位**＝一个远景组连同它的成员，或一个不属于任何组的物件。
- **近处**：单位的占地盒（成员轮廓按 yaw 转后的外包盒之并；无轮廓取位置点）到玩家「前瞻线段」的距离 ≤ `StreamWorldPropsNear`（ini，默认 500 m）。前瞻线段从玩家现在的位置到 4 s 后的位置，速度封顶 400 m/s，所以载具 / 飞机越快，挂得越早。离开要超过 near + 150 m，边缘不来回闪。
- **显示**：
  - 近处的单位挂单栋（带碰撞、可破坏、带 AI 障碍轮廓）。
  - 不在近处、但有成员已毁或缺部件的组，也挂单栋，且按各自终态挂（见 8.3）。
  - 其余有组的单位只挂组的低模（无碰撞、不可破坏）。
  - 没有组的物件只在近处出现。
- **预建**：单位离玩家现在的位置（不是前瞻线段）≤ near + 150 m 时，单栋先造好（就绪、不挂），过 near + 300 m 才放；离开近处的那一刻不保留（单栋刚撤，留着就会当场再造）。前瞻跟的是缓动后的速度，急转弯（跑道的直角弯、载具甩尾）后还指着旧方向，新方向上的单位要到进了近处那一步才开造，缺一帧（swprops6：每圈同一个弯后各缺 1 帧、1 栋）。
- **交接不留空**：近 → 远时，单栋留到低模挂上才撤；远 → 近时，低模留到该组所有能建的单栋都挂上才撤。
- **挂接只按时间预算**（`StreamWorldPropsTickUs`，整个 tick 共用，每 tick 至少一个），全局按到玩家的距离近者先挂。工作线程每批也按距离挑：先造近处的 Preload，远景低模在块进入预取范围时就造好。原「每帧个数」项删除。
- 地形块的进出（发布 / 回收）仍是外层边界：块回收时它的单栋和低模全部撤掉，再来时按状态重建。

### 8.2 远景组的格式要求（给生成器）

- **组的粒度**：一个街区（或街区的一段）一个组。
  - 成员必须在同一个 1024 m 块里：跨块的街区按块切开。
  - 建议每组 ≤ 64 栋、外包对角线 ≤ 300 m（`streamworld_props_buildings.py` 的 capacity 会列出超宽的组）。组越大，交接越晚，近处半径实际被放大到组的尺寸；有一栋被毁的组，整组都要以单栋常驻。
- **低模**＝一个 `.mdb`：
  - 合并网格，坐标系与单栋模型相同：原点在组的 `pos`、地面高 y = 0、yaw 之前。
  - 每栋楼按它相对组原点的位置放进网格，y 取 `楼的 pos.y − 组的 pos.y`（两者都是站点地形高）。底边建议向下多延 2 m，盖住地形起伏。
  - 无碰撞：不出 `.hkt`，`map_pack` 用 `bodiless` 放行。可带一个 `<stem>_lod.mdb`。贴图可共享图集。
  - 低模要和单栋分开命名，一个模型不能既是楼又是低模。可以复用：几个组形状相同就指向同一个低模名。
- **JSON**（`worldmap_buildings` 的对象表）加两处：
  - `models` 里给每个低模一条：`{"pack": "<包>", "mdb": "<stem>.mdb", "lod": "" 或 "<stem>_lod.mdb", "hkt": ""}`。
  - 顶层加 `"far": [{"id": "<组 id>", "model": "<stem>", "pos": [x, y, z], "yaw_deg": 0.0, "members": ["<对象 id hex>", ...]}]`。
  - 每个对象最多属于一个组，可以不属于任何组（只在近处出现）。
  - `pos` 用成员的形心（必在块内），y 取该点的站点地形高。
- **表**：`tools/streamworld_props_buildings.py` 每个低模出一个远景模板：
  - 供体的单部件 def / SGO / 记录，部件只点名低模，无轮廓，无 `_gr`。
  - 每个组一条远景组记录（dy 取 JSON 的），成员物件的组号指向它。
  - 两边都校验：远景模板无轮廓、无条目名、部件无碰撞 / `_hk` 名，且不被物件用；成员数相符；成员与组同块；组按块排序。

### 8.3 远景低模如何反映破坏

选的是「已毁的组不挂低模，改挂单栋终态」，不在低模里按栋分子网格：

- 低模不能单独隐藏某一栋：一个 `.mdb` 只有整体。
- 把每栋做成低模模板的一个部件（部件可隐藏，§4 的 omit 就是这么做的）能按栋隐藏，但模板上限 64 个部件，而且一栋一个绘制项，合并就省不下绘制调用了。
- 改成整组切换：
  - 组里任何成员有「已毁」或「缺部件」状态（`Marked`：只掉血不算，外观没变），这个组在远处也挂单栋，按各自终态挂：已毁的留 `_gr` 废墟或不留，缺部件的不带那些部件，其余照常。
  - 状态从房间来（§4.3），各机一致；状态清空（新一局）后组恢复挂低模。
- 代价：每有一个被毁的组，它所在块在场期间要多常驻一组单栋。破坏通常集中在玩家打过的地方，在场上限 `kMostLive` 16384 兜底，超出时记一行、不再挂新的。
- 格式上不用留额外字段：状态按物件 id 记，组的成员关系已在表里。以后真要按栋隐藏，可以出「每栋一部件」的远景模板（部件上限内的小组），不用改表结构。

**跑 2（2026-12-14）的帧时间**：11 个窗口 p99 > 50 ms（74.6–585.9 ms），但 µs 预算没失守：summary 的 `worst_frame_us`（AttachStep 一帧的挂接耗时）全程最高 808 µs；各窗 p99 与 obstacles_in / attached / far_in 都不相关（0 挂接的窗 p99 347 / 173 ms，165 次障碍登记的窗 21 ms）；未分级的跑 1（7068f5a2，无障碍）同样有 7 窗 > 50 ms（61–280 ms）、37 帧 > 200 ms（跑 2 78 帧），游戏当时在后台低优先级运行。预算只管挂接，tick 其余阶段与构建线程当时没计时，所以无从判定；现在逐阶段计时、逐帧记 stall，由分析器按上表判归属。

**第五轮（2026-12-22）的 tick 峰值与处理器时间**：一个窗口 p99 8793 µs、最长 16619 µs（`batch` 11727、`leases` 4562），当时提交内存只剩约 0.4–1.1 GB。

- 能归给机器的（推断）：同一段里 `prefetch` 单独用了 5.6 ms，平时 20–40 µs、只有算术；超时每次落在不同阶段。那轮没记处理器时间，不能逐个窗口证实。
- 能归给我们的（推断）：`setup` 的 11.7 ms（04:02:12）和 57.5 ms（04:12:04）所在窗口里都有一次 6.5 km 级瞬移，约 1900 / 1700 个退役件在栅栏过后一次放完；那两个窗口里没有导航图重放，排除 `GroundStep`。另两次 `setup` 峰值（04:09:26 的 12.1 ms、04:10:48 的 5.4 ms）之前只拆了几十件，更像被抢占，分不清。`leases` / `blocks` 里过期件的注销同样不设上限。都已改成分摊。
- 单件挂接在那轮最高 2.2 ms，以前的 10–26 ms 没有重现。以后超过 2 ms 会记 `SWPTEST attach worst us= cpu_us= far= template=`。
- 现在探针开着时逐阶段另记本线程的处理器时间（`src/thread_cpu.h`，`QueryThreadCycleTime`，每个窗口开始时对墙钟标定，直到成功：Windows 用时间戳计数器给线程计周期，所以一次 0.2 ms 的自旋里两者相差不到 1% 就说明它没被抢占，一次就够；原先要 8 次里两次一致，第 8 轮机器 92% 忙，一次都没标定成。标定结果记 `SWPTEST clock`；`GetThreadTimes` 只有 15.6 ms 的粒度）。`SWPTEST frames` 新增 `tick_cpu_p99_us` / `tick_cpu_max_us`（-1：没标定成）、`machine_cpu` / `machine_cpu_peak`（全机忙碌 %，整窗 / 最忙的一秒）、`commit_free_mb`（窗内最低）、`commit_grew_mb`（页面文件变长）、`faults`。`SWPTEST tick worst`（墙钟最长）和 `tick dearest`（处理器时间最多，> 2 ms 才记）各带两套分阶段数。
- 「过载」只算别的进程造成的：全机忙碌扣掉游戏自己的处理器时间（`GetProcessTimes`，`others_cpu` / `others_cpu_peak`）后整窗 ≥ 80% 或最忙一秒 ≥ 90%；或提交内存最低 < 2 GB，或页面文件在窗内变长，这两项都先扣掉游戏自己在窗内涨的提交（`game_grew_mb`）。日志没有 `others_cpu` 时不算过载，判 FAIL。

## 9. 生成楼的逐层坍塌（2026-12-15）

实机判据已自动化：`probe swprops storeys=1` 和 `probe swobj row=sample shot=1`，都在 `tests/autopilot/bigworld_run.py` 里（`docs/streamworld-re.md` §14.7），还没跑过。跑 2 有 11 个窗口 p99 74.6–585.9 ms，当时插件自己最慢一帧 0.8 ms，没有分阶段计时所以归因不了；之后加了计时和归因规则，同一条命令复验。

生成的真实建筑每层（slab，≤ 12 个，层多时并层）一个部件，模板带一份**结构**：一个 DSTR 模型（`building_structure_data.h` `ParseModel` 的布局：u32 部件 / 接触 / 支撑点 / 锚点数，再四个数组），插件已有的逐层坍塌（`building_structure_runtime`：支撑检查 → 裂 → 按高度分批放下 → 粉尘 / 震屏 / 联机）就跑在它上面。

- **格式规则**（`streamworld_props_logic.h` `detail::StoreyStructure`，`pylib/streamworld_props.py` `structure_problems` 同一套）：模型部件 k = 模板部件 k，部件数相等（≥ 2）；只有部件 0 接地；接触恰好 n − 1 条，第 k 条是「k 托 k + 1」（`kACarriesB`），各 ≥ 3 个支撑点；没有视觉部件、没有锚点；每个部件的 MAPO 模式 = 模板部件 kind 的低 16 位且是 type 0 壳（插件拆成独立记录 0x0102）。远景模板不许带结构。上限 64 KB。生成：`swp.storey_structure(storeys, contacts, kinds)`。
- **楼标识**：Preload 的记录号（+0x3C）是本机的 `map.records + 槽位`，各机不同。插件内按它查：`streamworld_props.h` `StreamPropBuildingOf(记录)` 给 {模型, 已建层数, 物件 id}（任意线程：Preload ctor 在工作线程上），`StreamPropRecordOf(id)` 反查，`StreamPropObject(记录)` 取对象强引用（游戏线程，给 `LockBuilding`；流式物件不在 MapMgr+0x140）。登记从 LayOut / Relay（造 Preload 之前）到 FreeItem；对象换了（PlaceOne 造了新的）或放掉时调 `BuildingRecordGone` 清掉该记录的 collapses / pending / holds。
- **联机**：BULD v3 的楼标识是 u64：原版记录 + 1，流式楼 2^63 | 物件 id（`BuildingId` / `BuildingRecord`）。房主发、客人收到后映射回本机记录；客人那栋没铺（块不在）时日志行等着，推送的效果 / 碎裂丢掉（日志行随后会到）。房间协议 64，旧版本由房间协议拒之门外。
- **终态**（`BuildFor`）：带结构的模板从最低一个断掉的层往上全部不建（坍塌的终态，块回收时还在下落的层也算倒了）；断的是第 0 层＝整栋 destroyed。所以重建的 omit 总是顶上几层，Preload 的部件 j 就是模板部件 j；运行时用「已建层数」把上面几层当作不在（无记录、不 present），房主更早发的这些层的日志行在客人那里直接算已完成，不会把楼判成「对不上」而整栋放给原版。断层由已有的 WatchStep（部件绘制位 → 状态事件，房主判定）记下，各机按同一状态重建。
