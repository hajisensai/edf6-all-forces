# 流式世界的场景物件（site props）

物件随地形块流式进出：地形块（`src/streamworld.cpp`，1024 m 一块）发布时把这块的建筑建出来，回收时拆掉；被打坏 / 打塌的建筑回来时仍是坏的。放置路径（假 mapb / mapo 碎片 → Preload → 工厂 → 挂接）沿用建筑探针验证过的那条（`docs/streamworld-objects-re.md` §1–§5），本文只写在它之上加的东西。

纯逻辑在 `src/streamworld_props_logic.h`（离线检查 `tools/streamworld_props_check.cpp`），表格式的 Python 侧在 `pylib/streamworld_props.py`（读 / 写 / 校验，规则与 C++ 一致，`tests/streamworld_props_test.py` 让两边读同一份字节对账），测试生成器 `tools/streamworld_props_gen.py`。

## 1. 物件表 `Mods/MAP/<MAP>.PROPS`（SWPR v2）

安装期生成，运行时整份读入。小端，偏移从文件头算：

| 段 | 内容 |
|---|---|
| 头 32 B | `SWPR`、u32 版本 2（v1 拒收：没有轮廓）、u32 模板数、u32 桶数、u32 物件数、u32 模板段字节数、u64 保留 0 |
| 模板段 | 模板首尾相接，每个 16 字节对齐（见下） |
| 桶 16 B/个 | i32 bx、i32 bz（`floor(世界坐标 / 1024)`，与地形块同一网格）、u32 首个物件、u32 个数；按 (bx, bz) 升序、不重复、不空，物件按桶序首尾相接、覆盖全部 |
| 物件 48 B/个 | u64 id（稳定、唯一、非 0）、f64 x、f64 dy、f64 z、f32 yaw（弧度，[-π, π]，绕 +y）、f32 scale（只许 1.0：原版尺寸）、u16 模板、u16 flags 0、u32 保留 0；桶内按 id 升序 |

**模板**＝一个原版地图记录的完整形状，表里自带，运行时只靠表就能拼出碎片，不读包里的 mapb / mapo：

- 头 856 B：u32 大小、u32 部件数（1..64）、u32 SGO 字节数、i32 def 类型（def +0）、f32 耐久（def +0x18）、f32 条目 +0xC、u32 轮廓点数（0 或 3..16）、u32 保留 0；48 B 名字（ASCII `[A-Za-z0-9_.-]`，表内唯一）；64 个 UTF-16 单元的 def 名；0x48 B 原版记录（def / 位置 / 链表 +0x2C / GUID +0x34 清零，由插件写）；3×64 UTF-16 的 map.mapo 条目名（+0x10 `_gr` 地面模型、+0x14 其碰撞、+0x18）；16×(f32 x, y, z) 轮廓点（模板自身坐标系：物件 yaw 之前、从底面起，|分量| ≤ 1000，未用的槽 0）。
- 每个部件 816 B：i32 kind、f32 +0x1C / +0x24 / +0x2C、u32 向量标志（bit0 +0xC vec3、bit1 +0x10 vec4）、vec3、vec4、6×64 UTF-16 名字（+4 碰撞、+0x14 `_hk` 模型、+0x18 `_hk` 碰撞、+0x20 模型、+0x28 / +0x30 LOD）。
- 然后是整份 SGO（`sgo.read` / `sgo.write` 重排过，自带偏移），最后补 0 到 16 对齐。

取舍：

- **模板是记录不是 def**：同一个 def 在不同记录里部件表不同（NW_KITAGUNICITY 的 com_ym_bd7040.mosb 8 部件，别处同名 def 部件数不同），所以按记录取。带链接记录（+0x2C）的拒收。
- **dy 相对基础地面** `streamworld::Ground(x, z)`：换高程数据时表不用重出。挖坑（Edits）不抬放物件，建筑立在基础地面上。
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

- 在场物件每 500 ms 读一次 +0x188 / +0x19C，与状态表比较（`NewEvents`）：新毁一条 destroyed 事件；hp 比表里低出耐久的 5% 以上一条 hp 事件。事件数据 22 B（`EncodeEventData`：版本、kind、id、hp、部件位）。部件被打掉：读 Preload 每个部件的渲染项可见位（下条），隐藏的按 `TemplatePart`（第 j 个保留部件 → 模板部件号）映射成模板部件位，表里没有的发一条 broken 事件（带已知位的并集）。
- 部件可见位（H）：槽 13 `0x142E70` 对命中的部件调 `0x1432E0`（请求 CrashModel，部件入 obj+0x1E0 队列），下一帧槽 3 `0x143680` 对队列里每个部件调 `0x171E30(渲染对象, 部件+0x118, 0)` 清可见位；`0x171E30` 全 DLL 只有 `0x14371F` 这一处调用，所以「位清了」就是「被打掉了」。渲染对象由 `0x1594E0` 按 `[部件+0x110]` 的字节选（空 / 其它 +0xC0，3 → +0x180，1 → +0x240），项在 `[渲染对象+0x78] + 项号×0x50`，标志 u16 在项 +0x24，bit0 = 绘制（`0x170B50` 读它）。项号 −1 的部件没有渲染项，不判。
- 只有房主（或离线）发事件：客人那边的伤害由原版转给房主，房主那栋同样会塌，客人再报一次只是重复。
- 房主给事件编号（`StateEvent.seq`），与地形挖坑走同一条房间通道：块状态事件（`streamworld.h` `StreamWorldRegisterState` / `StreamWorldPostState`，channel objects = 1）。首次读地图时登记 `(1, StreamWorldPropsState, StreamWorldPropsStatesClear)`；房主（离线也是）发事件时由房间编号、本机应用并广播。新一局（新 run）由房间调 clear 清表，任务 reset 不另清。
- 客人只应用房主的事件。在场物件的伤害由原版联机同步（`0x774260` 转发伤害），状态表只在重建时用。
- 晚进房的客人随房间的表收到全部事件（逐条回调 apply），哈希轮次一并覆盖；`States::Serialize` / `Hash`（`SWPS`）留给离线检查对账。

## 5. 与原版系统的关系

静态逆向结论（H = 汇编直读，M = 含推断；未实机验证）。

| 系统 | 原版怎么取建筑 | 插件物件 | 处理 |
|---|---|---|---|
| 寻路 / navmesh 障碍 | 地图加载时读离线烘好的导航资源（`0xEF180`：`World+0x28` = 资源 +0x50，头 `DMVN` 版本 0x130，+0x14 障碍数，开关字节初值 1）；`0xEC160` 只排一条命令（`0xEB8B0`），执行时对两个 ai::World 调 `0xF39A0` 按记录号翻 `World+0x38[idx]` 的开关。运行时只能开关已有障碍（H） | 不在烘好的表里 | **已实现**（`src/ai_obstacle.h`）：挂上时对 world 0 / 1 各调 `0xEBCE0(aiMgr [0x20B2AB8], &shared_ptr, world, cinfo)` 登记模板轮廓（模板坐标系的点 + 物件矩阵，cinfo +8 vec4 点、+0x18 点数、+0x20 行矩阵、+0x60 过滤器空＝全层）。构造 `0xEA500` 当场把点抄进点云轮廓生成器 `0xD57EC0`，命令 `0xEB780` → `0xF27C0` 把第二份引用放进 `World+0x2110`；`0xF3AA0` 每步摘掉 use_count 为 1 的（H）。所以撤销＝放掉自己那份：被毁（每台机器各自看 +0x188）、块开始拆除时放。任务结束时与物件同规则：属于旧地图的不放（留在 stuck 里）。点的 w 原版从 SGO 记录取，生成器不读（M），填 0。原点平移：导航网格不随平移（`streamworld_shift.cpp` 跳过 navmesh），障碍按挂上时的游戏坐标登记，块按新原点重挂时重新登记。流式块本身没有导航网格（`docs/streamworld-re.md` §8），那里的地面单位走插件自己的栅格寻路（`ground_navigation.cpp`，按地图射线取地面与净空）：挂上、被毁、拆除时都调 `navchanges::Changed(占地盒)`，让经过这片的路线重搜，射线自然碰到新楼的碰撞体。日志：`SWPROP ready ... obstacles=`（本块登记数）、`teardown ... obstacles_released=`、`obstacle gone id= (destroyed)`、summary 的 `obstacles_live / obstacles_in / obstacles_out` |
| 雷达 / 小地图 | `0x82B4D0`（HUiHudRader 槽 2）只画阵营单位、道具箱、标记和地图边界，不引用 MapMgr（H） | 原版建筑也不画 | 无需处理 |
| AI 视线 / 射击遮挡 | 物理射线（`0x62DE60` → `0x11A7EE0`），命中 body 经 `0x108260` 找回对象（H） | 刚体由原版槽 0 `0x159310` 建，层同原版建筑，会挡（M）；前提是登记了 MapMgr+0xD8（探针已做） | 无需处理 |
| 支援空投 / 炮击 | 落点即标记弹的物理命中点（层 22 射线 `0x233BD0`），集装箱刚体直落（`0x5E8C00`），无避让搜索（M） | 会被打中 / 压到，与原版建筑相同 | 无需处理 |
| 建筑统计 / 任务结算 | MapMgr `[0x20B2990]` 的引用只在建图脚本命令和 MapObject 自身；遍历 MapMgr+0x140 的只有加载、快照 `0x11C960`、联动 `0x11E880`；破坏链不写全局计数（M） | 原版不统计建筑损失；物件不进 +0x140，只影响快照与联动破坏 | 无需处理（快照不覆盖物件：它们的状态由 §4 的状态表管） |

## 6. 真实建筑 → 物件表（`tools/streamworld_props_buildings.py`）

`tools/worldmap_buildings.py` 产出包（`EDF6BLD_<站点>_<bx>_<bz>`）和自己的物件表 JSON（`<站点>.buildings.json`，格式见 [streamworld-buildings.md](streamworld-buildings.md)）。转换器把 JSON 变成本表，包原样装（运行时按名问所有附加包的索引，`map_packs`）：

```
python tools/streamworld_props_buildings.py --json DIR/prague.buildings.json --map <地图名> --out DIR2
```

- **模板**：每个（模型, 耐久）一个（生成器的耐久按形状和面积算，同模型同值；不同时分开，名字加 `.d<n>`）。def 名 `<stem>.mosb`，一个部件：模型 `<stem>.mdb`、碰撞键 `<stem>.hkt`、LOD `<stem>_lod.mdb`；`_hk` 与条目名全空（生成器不出碎块和废墟地面，被毁整栋消失，§1）。def 类型、SGO、记录和部件其余字段借供体：NW_KITAGUNICITY 第一个「`.mosb`、单部件、无链接」的记录（与 `streamworld_objects.cpp` `ReadStockModel` 同规则）。轮廓是 `size` 的盒（原点在占地矩形中心、地面上：x ±w/2，z ±d/2，y 0..h）。
- **物件**：id 取 JSON 的 16 进制 id；x / z 原样；yaw = `radians(yaw_deg)` 折回 [-π, π]（JSON 的 R_y 右手系与运行时 `YawMatrix` 同向）；**dy = 0**：JSON 的 y 是站点地形在占地下的最高点，运行时把物件放在该位置的流式基础地面上，基础地面就是同一份地形。坡地上两者差的是「占地内最高点 − 中心点」，最多几米；要精确时生成器另出 dy（用同一份高程按中心点采样），表格式不用改。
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
python tests/autopilot/streamworld_props_run.py [--dist 80000] [--speed 200] [--destroy 6] [--break 4] [--settle 60]
```

- 装：地形块池（同 `streamworld_run.py`，大地图先摘）、测试生成器的 `IG_HEIGEN601.PROPS` 和 `EDF6SWP_TR_0..2` 包（运行时现切，测前备份同名文件、测后逐字节还原或删除）；ini `StreamWorld=1 StreamWorldProps=1`。
- 驱动：`probe streamworld racetrack ... digs=0 tow=1`（拖着玩家绕跑道，物件预取跟着玩家走，每圈回收块）+ `probe swprops destroy= break= settle=`（插件导出 `EDF6VehicleCrew_StreamWorldPropsV1`，autopilot 转交）。探针在 settle 秒后：对 N 个不同已发布块（不含玩家所在块）里的站立物件走原版强制破坏（槽 15 `0x125A30`，GDI flags 4，先核槽位与函数头），对 M 个物件清最后一个部件的绘制位（模拟被打掉）；每 10 s 记 `SWPTEST frames n= p50= p99= max=`（ms，每帧 tick 间隔）与 `SWPTEST obstacles held= in_world=`（控制块 use_count ≥ 2＝AI world 已收下自己那份引用）。
- 只保留本次启动的日志段（`build/streamworld_props_run.log`），崩溃报 CRASH 行。

判据（`tests/autopilot/streamworld_props_analyze.py`，离线测试 `tests/streamworld_props_analyze_test.py` 用造的日志逐条破坏）：

| 项 | 判据 |
|---|---|
| 跑完 | `SWRUN done`、无 CRASH、读到表、探针打满要求的破坏数 |
| 弹出延迟 | 每个 `SWPROP ready` 的 ms ≤ 1500（发布 → 挂齐），failed = 0，placed + skipped = props |
| 帧耗时 | 第一个窗口之后每个 10 s 窗口 p99 ≤ 50 ms |
| 拆除 | 每个 `SWPROP gone` 的 own_bodies = 0（碰撞体全部离开物理世界） |
| 寻路障碍 | 登记总数 > 0；每个从 live 拆的块：`obstacles_released` + 其间被毁放掉的 = 它 ready 时登记的；`in_world` ≥ 90% `held` |
| 破坏重放 | 被毁 id 有 destroyed 事件；块回收再来后 replay 为 destroyed=1、flag=1（槽 15 拒绝，不再播倒塌）；有 `_gr` 时 render ≠ 0（地面模型已登记绘制），无 `_gr` 时 none=1 |
| 部件 | 被打掉的部件在之后的 replay 的 omit 里 |
| 内存 | racetrack 的 `SWMEM phase=lap` commit：第 2 圈起逐圈差的中位数 ≤ 1 MB，至少 6 个差；最大单步只报告不判（测试场自己有一次性约 62 MB 台阶） |
| 卡住 | 最后一条 summary 的 stuck = 0 |

「敌人 / NPC 寻路不穿楼」：全自动的走位判据没做。能量化的是上表的登记 / 撤销 / 被 world 收下三组计数，加上离线可核：原版 AI 只认导航网格与动态障碍，障碍登记且被 world 收下（`in_world`）就进了它的剪切；插件自己的地面寻路按地图射线判净空，挂上 / 拆除时 `navchanges::Changed` 让经过的路线重搜。要做走位判据，下一步是让探针在一栋带轮廓的物件两侧各放一个地面单位、命令它走向另一侧，判它的路径点不进入轮廓（`SWPTEST path inside=0`）。
