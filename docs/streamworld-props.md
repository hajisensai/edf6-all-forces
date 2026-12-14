# 流式世界的场景物件（site props）

物件随地形块流式进出：地形块（`src/streamworld.cpp`，1024 m 一块）发布时把这块的建筑建出来，回收时拆掉；被打坏 / 打塌的建筑回来时仍是坏的。放置路径（假 mapb / mapo 碎片 → Preload → 工厂 → 挂接）沿用建筑探针验证过的那条（`docs/streamworld-objects-re.md` §1–§5），本文只写在它之上加的东西。

纯逻辑在 `src/streamworld_props_logic.h`（离线检查 `tools/streamworld_props_check.cpp`），表格式的 Python 侧在 `pylib/streamworld_props.py`（读 / 写 / 校验，规则与 C++ 一致，`tests/streamworld_props_test.py` 让两边读同一份字节对账），测试生成器 `tools/streamworld_props_gen.py`。

## 1. 物件表 `Mods/MAP/<MAP>.PROPS`（SWPR v1）

安装期生成，运行时整份读入。小端，偏移从文件头算：

| 段 | 内容 |
|---|---|
| 头 32 B | `SWPR`、u32 版本 1、u32 模板数、u32 桶数、u32 物件数、u32 模板段字节数、u64 保留 0 |
| 模板段 | 模板首尾相接，每个 16 字节对齐（见下） |
| 桶 16 B/个 | i32 bx、i32 bz（`floor(世界坐标 / 1024)`，与地形块同一网格）、u32 首个物件、u32 个数；按 (bx, bz) 升序、不重复、不空，物件按桶序首尾相接、覆盖全部 |
| 物件 48 B/个 | u64 id（稳定、唯一、非 0）、f64 x、f64 dy、f64 z、f32 yaw（弧度，[-π, π]，绕 +y）、f32 scale（v1 只许 1.0）、u16 模板、u16 flags 0、u32 保留 0；桶内按 id 升序 |

**模板**＝一个原版地图记录的完整形状，表里自带，运行时只靠表就能拼出碎片，不读包里的 mapb / mapo：

- 头 664 B：u32 大小、u32 部件数（1..64）、u32 SGO 字节数、i32 def 类型（def +0）、f32 耐久（def +0x18）、f32 条目 +0xC、2×u32 保留；48 B 名字（ASCII `[A-Za-z0-9_.-]`，表内唯一）；64 个 UTF-16 单元的 def 名；0x48 B 原版记录（def / 位置 / 链表 +0x2C / GUID +0x34 清零，由插件写）；3×64 UTF-16 的 map.mapo 条目名（+0x10 `_gr` 地面模型、+0x14 其碰撞、+0x18）。
- 每个部件 816 B：i32 kind、f32 +0x1C / +0x24 / +0x2C、u32 向量标志（bit0 +0xC vec3、bit1 +0x10 vec4）、vec3、vec4、6×64 UTF-16 名字（+4 碰撞、+0x14 `_hk` 模型、+0x18 `_hk` 碰撞、+0x20 模型、+0x28 / +0x30 LOD）。
- 然后是整份 SGO（`sgo.read` / `sgo.write` 重排过，自带偏移），最后补 0 到 16 对齐。

取舍：

- **模板是记录不是 def**：同一个 def 在不同记录里部件表不同（NW_KITAGUNICITY 的 com_ym_bd7040.mosb 8 部件，别处同名 def 部件数不同），所以按记录取。带链接记录（+0x2C）的拒收。
- **dy 相对基础地面** `streamworld::Ground(x, z)`：换高程数据时表不用重出。挖坑（Edits）不抬放物件，建筑立在基础地面上。
- **资源与表分离**：模板点名的 .mdb / .hkt（及模型绑定的贴图）在附加包里，包索引按名开（`src/map_packs.h`，名字按 ASCII 大小写折叠比较，见 §5）。一个模板要的名字最好全在同一个包里，生成器校验这一点。
- **类型**：表不单设「可破坏 / 静态」字段，模板的 def 类型和耐久就是原版判据。v1 只收 `.mosb` def（Preload_Structure：工厂 `0x111C50` 走的那条，部件 / `_gr` / 破坏都按它）；`.mdx` 等其它 def 两边都拒收，要用时另起版本。
- **没有 `_gr` / `_hk` 的模板是合法形态**，不是缺资源：条目名可以全空（没有废墟地面），部件可以只有模型 + 碰撞（没有 `_hk` 碎块）。真实建筑生成器 v1 的楼就是这样。运行时照常建；这类模板「已毁」时不留任何东西（整栋消失），被当场打坏时原版没有碎块可落。
- 上限：模板 4096、物件 2^20、桶 65536、SGO 1 MB、|dy| ≤ 1000、|x|, |z| < 1e8。超出、乱序、重复 id、物件不在桶的块里，两边都整份拒收。

真实数据生成器（OSM / PLATEAU → 网格）输出同一张表 + 同样格式的包（`tools/map_pack.py` 的 MAC / RAB / MAD / IDX）。

## 2. 测试生成器 `tools/streamworld_props_gen.py`

- 10 个 NW_KITAGUNICITY 的 `.mosb` 记录作模板（4..35 部件，都有 `_gr`），记录号和 def 名一起写死，原版地图不符就拒绝。
- 共用模型（`_gr` 常被多栋共用）的模板并到一组，组按部件数分进 3 个街区；每个街区切一个包 `EDF6SWP_TR_<n>`，实测各 50–65 MB（RAB 占绝大部分）。
- 在跑道和出生点周围 4×4 km（x -2048..2048，z -2648..1448）按 120 m 格子撒点，避开两块整平区及其羽化带加余量；种子洗牌后取前 360 个，抖动 ±20 m，yaw 随机，按扇区选所属街区的模板。最终 360 个物件落在 20 个块里，每块 7–31 个。
- `check` 在内存里构建并校验：表没问题；每个模板要的名字恰好由一个包的索引应答。
- `install` / `remove` 只用于实机测试，游戏文件不入库。

切包时发现并修了两处：

- `map_pack.build_mad`：只有 `_hk` 碎块的部件也算有碰撞体；纯装饰模型（LOD、号牌、天线）用 `bodiless` 显式放行。
- 包索引大小写：原版记录要 `ktg_yy_tvtower.mdb`，原版 RAB 成员叫 `ktg_yy_TVTower.mdb`，游戏的缓存查找不分大小写。所以 `map_packs.cpp` 的索引表改成 ASCII 折叠后的键，`map_pack_index.fold` / `answers` 同规则。

## 3. 运行时结构（`src/streamworld_props.{h,cpp}`）

按块管理，每块一条记录，阶段依次为 leasing（开包）→ building（工作线程造 Preload，同时只一块）→ built（等发布）→ attach（逐帧挂）→ live（盯状态）→ tearing（拆）；failed 的块在发布期间留着不重试（原因记一行），回收或出预取范围时拆。

1. **预取**（每帧）：`PrefetchBlocks(玩家位置, 速度)` 取「现在或 6 s 后（速度封顶 400 m/s）2048 m 内」的块，离前瞻点近的优先。比地形环 kPlayerRadius 1536 m 多出约 500 m，留给开包 0.5–1 s（20–65 MB 包，约 17 ms/MB）和造 Preload。
   - 对表里有物件的块，取这一桶用到的模板的 `TemplateNeeds`，调 `mappacks::Ensure`（按名后台开包），得到一个租约。
   - 租约 Ready 后，在工作线程（带 Havok 路由 `RouterUp`）为每个物件建碎片，跑 `0x111020` 建 Preload。建之前用 `Missing` 做硬门。
2. **发布 / 回收挂点**：`streamworld.cpp` 的 `Publish` 在块换到新位置时调 `StreamWorldPropsBlockOut(旧 key)` + `StreamWorldPropsBlockIn(新 key, 原点)`（原地重建不调），`Park` 在块在场时调 `StreamWorldPropsBlockOut(key)`。两者只入队（自己的锁），本模块的 tick 排在 StreamWorldTick 之后取。这是唯一改到地形运行时的地方，就是合并点；地图名由 `terrain_destruct.cpp` 的预载钩子在 `StreamWorldMapLoading` 旁边调 `StreamWorldPropsMapLoading` 给（读 `Mods\MAP\<名>.PROPS`）。任务 reset 与地图预载先后不定，表在游戏线程上按「新表到了」取，取前把旧的放掉。
3. **挂接**（游戏线程，限额）：块已发布且 Preload 都好了，就逐帧最多挂 N 个（ini 可调，同时有 µs 时间预算）：cinfo `0x125AF0` → 工厂 `0x111C50` → MapMgr+0xD8 登记 → Preload vtable 槽 0 挂接。
   - 每帧记一行耗时 `SWPROP attach n= us=`。
   - 一块挂齐时记 `SWPROP ready block= ms=`，从发布到挂齐的毫秒数，就是玩家能看到的弹出延迟；同一行带 `bodies_delta`（挂前挂后 Havok 活体数差）。
   - 工作线程造好之后若原点变了（地图平移）或该物件的状态变了（别处来的事件），在游戏线程上用新位置 / 新部件集重建这一栋再挂。
4. **拆除**（块回收，或从未发布的块离开预取范围 + 512 m 滞回）：场景 Delete `0x118A1B0` → 等 weak_ptr 过期 → 注销 `0x1243D0` → 放 Preload 和碎片 → 放租约，包由 map_packs 在无人持有时关。记 `SWPROP gone ... bodies_freed= bodies_vs_before_attach=`（后者应为 0）。15 s 还没过期的对象连同其 Preload / 碎片留着不放（记一行），不冒险释放还被引用的内存。拆的过程中块又发布回来：拆完立即重开一条记录。
   - 任务结束（reset）时场景对象属于旧地图，和探针一样不去释放，只放租约；每 10 s 一行 `SWPROP summary`（各阶段块数、在场物件、最坏弹出延迟 / 单帧耗时、事件数）。
5. 位置：游戏坐标 = 世界坐标 − 物理原点；y = Ground + dy − 原点 y。原点平移由地形运行时处理，挂着的物件随地图对象一起平移。

## 4. 破坏状态

### 4.1 原版事实

逆向结论（只写结论，RVA 为 EDF.dll）：

- 置「已毁」标志 +0x188 的只有两处：
  - 槽 15 的 `0x125A4F`：调槽 14 和联动破坏 `0x1278F0`。
  - 掉血路径 `0x1267A0` 的 `0x126951`：同时写 +0x19C = 0，并调 hkai 障碍更新 `0xEC160`。
- 槽 14 `0x143530` 对每个部件跑 `0x1432E0`，请求一个 CrashModel（`0x118CD0` → `0x12C2C0`，倒塌动画 / 碎片 / 音效）。下一帧槽 3 `0x143680` 用 `0x171E30` 把部件藏起来。MapObject 和 Preload 不删，地面 `_gr` 留着。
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

- 在场物件每 500 ms 读一次 +0x188 / +0x19C，与状态表比较（`NewEvents`）：新毁一条 destroyed 事件；hp 比表里低出耐久的 5% 以上一条 hp 事件。事件数据 22 B（`EncodeEventData`：版本、kind、id、hp、部件位）。部件被打掉的检测（槽 13 隐藏部件）留到下一段。
- 只有房主（或离线）发事件：客人那边的伤害由原版转给房主，房主那栋同样会塌，客人再报一次只是重复。
- 房主给事件编号（`StateEvent.seq`），与地形挖坑走同一条房间通道：TDIG v9 的块状态事件（`streamworld_net.h` `StreamWorldRegisterState` / `PostState` / `StatesIn`，channel objects = 1，地形侧提交 37919571）。该接口进主分支前，`streamworld_props.cpp` 的 `PostState` 是本机自编号的替身（标了合并点）：接上后改为安装时 `Register(objects, StreamWorldPropsState, StreamWorldPropsStatesClear)`、发事件走 `StreamWorldPostState`，其余不变。
- 客人只应用房主的事件。在场物件的伤害由原版联机同步（`0x774260` 转发伤害），状态表只在重建时用。
- 晚进房的客人收到 `Serialize` 的整表（`SWPS` 魔数，seq 序），用 `Hash` 对账。

## 5. 与原版系统的关系

静态逆向结论（H = 汇编直读，M = 含推断；未实机验证）。

| 系统 | 原版怎么取建筑 | 插件物件 | 处理 |
|---|---|---|---|
| 寻路 / navmesh 障碍 | 地图加载时读离线烘好的导航资源（`0xEF180`：`World+0x28` = 资源 +0x50，头 `DMVN` 版本 0x130，+0x14 障碍数，开关字节初值 1）；`0xEC160` 只排一条命令（`0xEB8B0`），执行时对两个 ai::World 调 `0xF39A0` 按记录号翻 `World+0x38[idx]` 的开关。运行时只能开关已有障碍（H） | 不在表里，**敌人寻路会穿过物件** | 动态障碍接口 `0xEBCE0(aiMgr [0x20B2AB8], &shared_ptr<ai::Obstacle>, worldId, cinfo)`（cinfo +8 vec4 点数组、+0x18 点数、+0x20..+0x5F 变换；原版载具 `ai_obstacle` 用它，`0x62C990`），挂进 `World+0x2110`；物件挂接后对 world 0 / 1 各登记一个占地轮廓，持有 shared_ptr，拆除 / 被毁时放掉（`0xF3AA0` 在 use_count 回到 1 时摘除）。运行时一段实现 |
| 雷达 / 小地图 | `0x82B4D0`（HUiHudRader 槽 2）只画阵营单位、道具箱、标记和地图边界，不引用 MapMgr（H） | 原版建筑也不画 | 无需处理 |
| AI 视线 / 射击遮挡 | 物理射线（`0x62DE60` → `0x11A7EE0`），命中 body 经 `0x108260` 找回对象（H） | 刚体由原版槽 0 `0x159310` 建，层同原版建筑，会挡（M）；前提是登记了 MapMgr+0xD8（探针已做） | 无需处理 |
| 支援空投 / 炮击 | 落点即标记弹的物理命中点（层 22 射线 `0x233BD0`），集装箱刚体直落（`0x5E8C00`），无避让搜索（M） | 会被打中 / 压到，与原版建筑相同 | 无需处理 |
| 建筑统计 / 任务结算 | MapMgr `[0x20B2990]` 的引用只在建图脚本命令和 MapObject 自身；遍历 MapMgr+0x140 的只有加载、快照 `0x11C960`、联动 `0x11E880`；破坏链不写全局计数（M） | 原版不统计建筑损失；物件不进 +0x140，只影响快照与联动破坏 | 无需处理（快照不覆盖物件：它们的状态由 §4 的状态表管） |
