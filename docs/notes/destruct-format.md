# `<NAME>.DESTRUCT`：每张地图的地形破坏离线数据

### 可破坏建筑的运行时路径

同一栋楼的安装数据和原生实例通过 MAPB 记录号对应。运行时再把每个 MAPO 部件描述符与该实例的碰撞记录逐一匹配，因此两个使用同一 MDB 的楼层仍能分别受击。楼体根碰撞、脚本关联对象和最终摧毁事件继续走原版流程。

原版常把多个显示部件的碰撞拼进一个根记录。安装器核对每件完好模型和 MAD 碰撞，并在 DSTR 中保存原始分组；启用建筑破坏时，运行时在原生预载器分配记录前，按实际部件切换为独立碰撞模式。关闭该功能重新进图时选用原始模式。没有 MAD 碰撞的可见部件仅保留其表面接触关系，质量为零，不提供地基、承托、静态障碍或二次撞击。

- `MapObject_Structure` 的槽 13（EDF.dll RVA `0x142E70`）接收武器命中。对根碰撞的命中先经过原版伤害筛选与耐久判定。武器命中的静止部件使用 `0x1432E0` 移交给原生 `MapObject_CrashModel`，同时撤销该件原来的固定碰撞和渲染。DSTR 的质量中心、支承范围与剩余接触边决定哪些相连部件可以继续站住。
- 失托的连通部分使用同一刚体姿态。游戏内向下加速度为 14.7 m/s²，偏心的支承决定倾倒方向。碰撞扫掠使用该组包围盒、地面高度和同楼剩余部件，较重的坠落物碰撞另一处支承时可再次打断它。落块静止前核对重心是否有支承：只以一条棱或一个角着地的块绕这条棱在自重下倒平（重心已越过棱时向外翻倒），平躺但重心悬在支承边缘外的块绕边缘翻落；转动途中被其他部件、地面或碎块挡住时保持倚靠姿态入睡。支承用同一套扫掠查询逐点探测，转动用有向盒的分离轴重叠检测（只贴着支承面不算碰撞）。再一次击断运动中的连接件时，新分组保留分开当时的位置与速度。
- 绘制时通过 `MapRenderer::ModelRenderer::RenderObject::Unit` 的实例输出（`0x1701D0`）应用相同的平移和旋转。Havok 的绝对变换写接口（世界写槽 17，`0xE51570`）同步移动原版每件的固定碰撞体。重开关卡或离场时还原姿态并释放实例引用。
- 联机房主决定部件损坏及各组姿态。房客以本机记录号与部件序号绑定相应的场景对象。网络记录保留当前各组的位置、旋转和休眠状态，供迟到成员恢复。

程序只介入能与实际碰撞、绘制部件对应的建筑。建筑模拟使用游戏部件与包围盒近似；例如城市里四米高的一层如果是单个部件，该层用一次部件状态变化表示。

生成器：`tools/make_destruct_data.py`（安装器步骤，ledger owner `destruct`，可 `remove`）。计划见
[plan-2026-11-29-map-redesign.md](../plans/plan-2026-11-29-map-redesign.md) D 层，运行时背景见 [map-redesign-re-fmbrt.md](../re/map-redesign-re-fmbrt.md)。
每张地图（原版档案 Chunk01/Chunk02 的 MAC，加上 `Mods/MAP` 里安装器写的 MAC，后者优先）写一份
`Mods/MAP/<NAME>.DESTRUCT`。没有地形块的地图（EDFROOM 室内图等）也写，只是块数为 0、挖掘矩形为全 0（运行时视为整张图不可挖）。城市图的地面是 mdx 模型块：v4 起写成 kind 1 的块（见下）。

## 为什么用二进制

运行时只做 `fopen` + 一次 `fread` + 指针定位，不用解析；全部地图加起来的体积见 PR 描述里的试算。多边形列表（每个禁挖区是一个旋转矩形）
在所有地图上都远小于 0.5 m 栅格（2 km 见方的图，栅格按位存也要约 2 MB），所以禁挖区只用矩形列表。

## 布局（小端，各段 4 字节对齐，偏移都相对文件开头）

头部 0x70 字节：

| 偏移 | 类型 | 含义 |
|---|---|---|
| 0x00 | char[4] | `DSTR` |
| 0x04 | u32 | 版本 13。v13 城市模型块按 meshes 顺序逐网格存材质硬度。v12 加入 props / prop keys 两段：坑挖到岩石道具和 FMB 长出的模型脚下的托底场样点时，运行时移除它们，这些样点不再在 covers 里钉成不可挖。v11 在每条离地距离表的 n 个 gap 之后加入每个实例在块模型空间的 XZ 包围盒，运行时按盒子只关与弹坑格相交的实例。v10 给建筑接触边加入类型（承压 / 侧向 / 依附）与接触面积，生成 visual 件之间的接触边与 visual 件的依附边，只把实际贴地的部件标为接地，并要求完好楼体的每个实体件都能沿承压边到达接地件。v9 在每个部件的标志中保存 MAPO 原始类型和子类型；v8 加入建筑部件接触图。v7 按可挖深度重新计算上层地形覆盖并记录固定装饰的支撑点。v6 给 piece 加入托底场，记录从 0x38 增至 0x50。v5 加入 covers 段，v4 加入模型块和 meshes 段，v3 扩展哈希范围，v2 加入 gaps 段。安装器重建旧版数据。 |
| 0x08 | u32 | 来源：0 原版，1 MOD 地图（Mods/MAP 的 MAC），2 导入地图（有 MAPINFO.JSON） |
| 0x0C | u32 | 建筑接触图在文件中的字节偏移。0 表示本图没有可解析的多部件建筑。 |
| 0x10 | u64 | FNV-1a 64，算 [0x00, 0x10) 接 [0x18, 文件尾)：除本字段 8 字节外的全部字节（magic、版本、来源、flags、挖掘矩形、段表、正文）；联机时成员间比对用 |
| 0x18 | f32×4 | 挖掘矩形 min_x, min_z, max_x, max_z（所有地形块世界 xz AABB 的并集向内缩 10 m = 边界环） |
| 0x28 | u32×2 | pieces：个数, 偏移 |
| 0x30 | u32×2 | instances：个数, 偏移 |
| 0x38 | u32×2 | leaves：个数, 偏移 |
| 0x40 | u32×2 | boxes：个数, 偏移 |
| 0x48 | u32×2 | hardness：个数, 偏移 |
| 0x50 | u32×2 | strings：字节数, 偏移 |
| 0x58 | u32×2 | gaps：u32 个数, 偏移 |
| 0x60 | u32×2 | meshes：个数, 偏移（v4 新增） |
| 0x68 | u32×2 | covers：u32 个数, 偏移（v5 新增） |
| 0x70 | u32×2 | props：个数, 偏移（v12 新增） |
| 0x78 | u32×2 | prop keys：u32 个数, 偏移（v12 新增；各段偏移都 >= 0x80） |

piece（0x50，每个不同的地形块一条，按名字排序）：`u32 name_off`（strings 内，NUL 结尾 ASCII，小写，不带扩展名；kind 0 的文件名为 `NAME.upper() + ".FMB"`，kind 1 的模型为地图 RAB 里的 `<name>.mdb`），
`u32 first_leaf, leaf_count, hard_first, hard_count, first_gap`（gaps 段内的 u32 下标；`0xFFFFFFFF` = 无离地距离表），`f32 min[3], max[3]`（模型空间 AABB，由全部顶点算出），
`u32 kind`（0 = FMB 地块，1 = mdx 模型块），`u32 flags`（0），`f32 field_x0, field_z0, field_sx, field_sz`、`u32 field_res_x, field_res_z`（v6 新增：安装器给该块写的托底场，模型空间第一个样点、步长、样点数；res 为 0 = 该块没有托底场，运行时不挖）。**kind 1 时 `first_leaf` / `leaf_count` 指 meshes 段**（不是 leaves 段）；min / max 是全部入选 mesh 的顶点经各自矩阵 m 后的模型空间 AABB。

instance（0x40，每条放置地形块的 mapb 记录一条）：`u32 piece, record`（mapb 记录序号），`f32 pos[3], rot_deg[3]`（mapb +0x04 / +0x10），
`f32 world_min[3], world_max[3]`，`u32 flags`（bit0 = 有 x/z 倾斜，此时 world AABB 是包围球），`u32 cover`（covers 段内的 u32 下标；`0xFFFFFFFF` = 无覆盖）。
未倾斜时世界变换 = 绕 y 的 `R = [[c,0,s],[0,1,0],[-s,0,c]]`（`x' = c·x + s·z`，`z' = −s·x + c·z`）再平移 pos，同 `tools/terrain_check.place`。

mesh（0x60，v4 新增，只有 kind 1 块有；块内按 MDB object 序号、object 内 mesh 序号升序）：`u32 object, mesh`（MDB object 序号、该 object 内 mesh 序号），
`u32 verts`、`u32 indices`（u16 索引数）、`u32 stride`（顶点步长）、`u32 topology`（4 三角形列表 / 5 strip；mesh 头 flags[0] 非 0 为 strip，同引擎 `(flags[0]!=0)+4`），
`f32 lo[3], hi[3]`（mesh 局部 position 解码后的包围盒；half4 按 half 精确解码成 float，w 忽略），
`f32 m[12]`（局部到模型：`model = lx*m[0..2] + ly*m[3..5] + lz*m[6..8] + m[9..11]`，即 object 所挂骨骼的 bind 世界矩阵，`pylib/mdb.bind_world` 去掉第四列；骨骼序号无效时为单位阵）。

leaf（0x20）：`u32 chunk`（FMB chunk 表序号，即 `fmb.parse().leaves` 的键），`u32 vert_count`，`f32 min[3], max[3]`（模型空间，按顶点算）。

hardness（4 字节，每个 kind 0 地形块的每条 FMB 层记录一条，顺序同 FMB 尾部层表；kind 1 块每个网格一条，`hard_count` = `leaf_count`）：`u16 colour_slice`（层记录第 7 个 int；负数存 0xFFFF；kind 1 恒 0xFFFF），
`u8 hardness`（0..3，3 = 岩石 / 混凝土最硬；kind 1 按 MDB 材质与贴图名称区分草土 1、未分类 2、铺装路面 3），`u8 source`（0 颜色自动分类，1 `data/terrain_hardness.json` 覆盖，2 MAPINFO，3 模型网格材质）。
城市模型块在最低层采样处保留沥青、步道和混凝土路面，仍可产生接触焦痕。洞口、铺装边、地下室落差和场外边缘的相邻一圈作为坡度约束，防止一边下沉撕开地表。
运行时取某点的硬度：FMB 叶子网格的 layer map 把槽位映射到全局层号 = 本段下标（相对 `hard_first`），再按 splat 权重取最大或加权。

gaps（u32 数组）：每个地形块在 `first_gap` 处一组：`u32 lists`，再 `lists` 条表，每条 `u32 n` + `n` 个 f32 gap + `4n` 个 f32 盒子（均按位存，一条表共 `1 + 5n` 个 u32）。
一条表对应该块 collision 里实例数为 `n` 的地面复合形状（按 n 升序；同 n 的多个复合体按下标合并：gap 取最差值，盒子取并集；运行时只按实例数认复合体），
第 i 个 gap = 第 i 个实例的离地距离（m）：实例任一顶点或三角形中心高出其下 underlay 高度场（四边形两种对角切法取低者）的最大值；
部分在高度场外为 +inf。盒子段第 `4i..4i+3` 个 f32 = 第 i 个实例的 XZ 包围盒 `min x, min z, max x, max z`，块模型空间（实例变换与 body 变换之后，与算 gap 的是同一组三角形），
向外取整到 f32，包住实例的全部顶点；空实例为 `(+inf, +inf, -inf, -inf)`。只有安装时做过 underlay 的 MAD 才有高度场，否则全图没有 gaps（运行时也就不挖）。
运行时关掉一个实例等于把它整个区域交给高度场（渲染同时把这些三角形压到高度场），所以只关离地距离 ≤ 2.0 m（`kGapMost` / `GAP_MOST`）、且盒子与挖到的网格点周围格子相交的实例：
地面上的凸起、石头随弹坑一起去掉；更高的（大岩石、悬崖、桥面、城市块里 `CITY_CLEAR` = 3 m 的地下室顶）不关。
渲染（`terraindig::Carve` / `CarvedY`）在已关实例的盒子内和挖到的点周围把离地 ≤ 2.0 m 的地面三角形压到「托底场 − 挖深」（与碰撞同一组对角线三角形），
其上的非最低层随实例去掉，盒子外一格内线性过渡回原网格；挖掘本身也从托底场高度量爆心距离（`Apply`），所以看到的、站上去的、挖掉的是同一个面。
对于只放置一次的 FMB 地块和城市块的地面格，安装器把同一实例里既有离地 ≤ `GAP_MOST − 2·SPLIT_MARGIN`（1.96 m）又有 > `GAP_MOST` 的三角形拆成两个实例（≤ `SPLIT_AT` = 1.98 m 的归贴地那一半），各自计算最大间距。拆分不移动顶点：原版渲染面与新碰撞面的高度差小于 0.1 mm。（旧阈值 0.15 m 时 CRATER601 原实例 51 最大间距 1.998 m 被拆开；2.0 m 阈值下它整体可关，不再拆。）

covers（u32 数组，v5 新增）：每个有覆盖的放置在 `cover` 处一组：`u32 res_x, res_z, runs`，再 `runs` 段，每段 `u32 at, n` + `n` 个 f32（按位存）。
网格就是该放置的托底场（`map_underlay`，模型空间 `x = x0 + i·sx`，`z = z0 + j·sz`），`at = j·res_x + i0`，同一段在同一行 j 内、按 at 升序；
第 k 个 f32 = 样点 (i0 + k, j) 的天花板（模型 y）：地图其他地形记录（def 类型 3、非 far-only，FMB 块和全部 .mdx 块，挖不挖都算；放置变换到本块模型空间）的地面碰撞
高出本块自身地面碰撞（该样点处最高者）且始终位于其上的最低一层。有托底场的可挖块需要高出该场最高样点到底面的距离，固定的上层地形沿用 1 m 的重叠容差。不算托底场 body、楼和道具（楼塌的时刻各机不同）。
由 `pylib/dig_cover.py` 从安装后的 MAD 算出，`make_destruct_data.ground_covers` 写入；只算挖得到的放置（模型只放置一次的）。
地下室占地之外，covers 不再为别的东西钉住样点（v7 至 v11 把树根和装饰石脚下的样点钉成 float32 最小值。2026-12-10 用户反馈「悬空了」：IG_HEIGEN507 六组 sk_rock 道具连同脚下那块地面整块立在 8 m 深的坑上，旁边是灰色缺口。下面 props 段取代了这个做法）。

props（0x28，v12 新增，按实例、类型、记录号、序号排序）：`u32 instance`（instances 下标，即它脚下托底场所属的放置），`u32 kind`（0 = 地图放置的装饰石：mapb def 类型 1 的 .mdx，名字匹配 `map_underlay.ROCK_PROP`；1 = 该 FMB 放置的 GrowObjects 0x140230 长出的 kind-1 模型：树、灌木、小物），
`u32 record`（kind 0：石头自己的 mapb 记录号；kind 1：长出它的 FMB 放置的 mapb 记录号），`u32 ordinal`（kind 1：该放置长出的 kind-1 模型的序号，按 `make_destruct_data.plant_roots` 的枚举顺序，即 FMB table2 各组、各组内按行优先；kind 0 恒为 0），
`f32 anchor[3]`（世界坐标：石头的 mapb 位置，模型的根部落点），`u32 first_key, key_count`（prop keys 段的下标与个数，个数 ≥ 1），`u32 flags`（0）。
prop keys（u32 数组）：`j << 16 | i`，即该实例托底场上承托它的样点（`terraindig::Key`）。安装器（`pylib/dig_cover.py prop_contacts`）从 FMB 和 mapo 读出模型的实际落点，从装饰石的模型网格取接地位置（网格顶点和穿过可见地面的边），取距托底场 0.5 m（`kFieldMismatch`）以内的接触点，按挖后渲染和碰撞共用的三角折法记下其插值顶点。位于楼层或桥面上的模型在这里没有接触点。
运行时（`terraindig::Taken`）：只要有一个承托样点挖深大于 0，这个 prop 就被坑带走，同时移除它，它脚下的地面照常挖。各机按同样的事件顺序得到同样的挖深，所以联机各机移除的 prop 相同、时机也相同，不需要另发网络消息。
托底场在可挖块里不再垫到装饰石埋入地下的底座以下（`map_underlay.Scene.around` 对挖得到的块排除 ROCK_PROP 碰撞）。这块地面的渲染、碰撞和挖掘三条路径都以托底场为准，场垫低了就会整块保留原样。草片由渲染端按实际下陷位置清除。重新生成 DESTRUCT 后，联机房间按新数据的哈希核对成员。
运行时（`terraindig::Covered`）：爆炸球顶（模型 y = 球心 y + 半径）高于某样点的天花板，即「从爆炸上方竖直向下的射线先打到别的地面」，该样点不挖；
桥面这类比球顶还高的天花板下照挖。覆盖表与房间里爆炸的先后顺序无关。托底场自有效地面最低样点向下预留至少 20 m。大块按短边长度和可通行坡度扩展预留空间，运行时按局部样点到碰撞底面的距离以及固定边缘计算允许移除的层数。

TDIG v8 的事件为 33 字节，最后一字节的低两位表示普通挖掘、开洞或拱土，第三位允许硬地蚁在可编辑铺面破土。快照每列仍为 8 字节，依次存位置键、已挖层数、下一层受损比例和地表状态（4、2、1、1 字节）。最后一字节在有挖深时记录可回填层数，未挖时以 0x80 加拱起层数表示土垄（最多四层）。房间协议为 53。TDIG v9（房间协议 55）新增 kind 6..13，用于流式地面的改动表和块状态事件（`src/streamworld_net.h`，docs/re/streamworld-re.md §11.11–11.12），原有各 kind 的格式不变。同一洞口重复开挖会复用已有松土，带地形破坏的爆炸能回填命中的松土列，原有坑深保留。塌边仍受相邻列的坡度约束。

当前房间协议为 66。TDIG v10 在事件的形状字节中增加 `reuse`（位值 8），只允许与 `opening`（1）同用，不能与 `ridge`（2）同用。放置地形的 33 字节事件保留此位，`DigGrid` 仍按原有松土规则处理。

流式地面的改动表使用 SWED v2，拒读 v1。近景碰撞和远景在每个采样点只对带 `reuse` 的蚁洞取最大挖深（流式路径不记铺面位，只会是形状 9）。机械巨虫传的是剩余挖深（形状 1），与普通爆炸一样累加，再加上该点最深的蚁洞。

安装器只按该块自己的托底场（piece 的 field）量覆盖，`res_x / res_z` 必须等于 field 的 res（生成时不等就报错不写，运行时 Parse 不等整份拒读）。
运行时按 field 在 Havok 世界里精确找这块的托底场（`FindField` / `terraindig::FieldIs`：方向同放置、第一个样点和步长对上、样点数相等；不再取找到的第一个高度场。2026-12-01 实机第 4 轮 CRATER601 / KOUSOU 取到别的模型的场，覆盖表尺寸对不上而整块不挖）。对上的场不是恰好一个（零个或多个）就记一行原因、该块不挖。
托底场写成单 instance 的 hknpCompoundShape（instance 平移 = (x0, 0, z0)，body position 为 0）：游戏合并一个模型的 body 时丢掉 body 自己的 position，只留 instance 的变换（`pylib/map_underlay.py` 的 `wrap` / `field_of`）。
非零平移的 instance 写入 `flags=0x42`。原版角色接触窄相在 `EDF.dll+0xDCBF89` 检查其中的 `0x02`，未置位会跳过平移。旧文件在平原地图上能把地面射线打进坑里，角色脚下却没有相应的接触三角。高度场和外层 compound 的初始包围盒也须覆盖预留的挖掘深度，保证最低处被挖后仍进入碰撞查询。

box（0x20，楼底座硬矩形）：`f32 cx, cz, hx, hz, cos, sin`，`u32 record`（mapb 记录序号），`u16 category`（def 类型），`u16 kind`（0 绕 y 旋转，1 倾斜记录的保守正方形）。
点 (x, z) 在内：`dx = x − cx; dz = z − cz; u = dx·cos − dz·sin; v = dx·sin + dz·cos; |u| ≤ hx && |v| ≤ hz`。

### 建筑接触图

文件尾先存实例数、模板数（两个 u32），再存按 MAPB record 升序排列的实例。每个实例含 record、template 两个 u32 和六个 f32，分别为原版世界位置与 XYZ 欧拉角（度）。多个实例可以共用一个模板。游戏分别记录各实例的受损部件。

每个模板以部件数、接触边数、二维支撑点数、地基采样点数（4 个 u32）开头，随后依次存四张表。部件按 MAPO 列表序排列，每项含局部 AABB、质心、几何权重（10 个 f32）和接地标志（u32）。接触边（36 字节）含两个部件编号 a < b（2 个 u32）、局部接触中心（3 个 f32）、该接触面在支撑点表里的起点和数量（2 个 u32）、类型（u32）和接触面积（f32，m²）。支撑点以两个 f32 保存水平坐标，描出两个部件共用的体素接触面的凸包。每个地基采样点记录所属部件（u32）和其模型实际底面上的一点（3 个 f32）。整个文件的指纹覆盖这四张表。

接触边类型（`src/building_structure_data.h` 的 `ContactKind`，`pylib/building_geometry.py` 同名常量）：

| 值 | 含义 |
|---|---|
| 0 | 侧向：两件只是贴着，不传竖向载荷 |
| 1 | 承压，a 托着 b |
| 2 | 承压，b 托着 a |
| 3 | 依附：没有任何实体接触的 visual 件挂在一个实体件上；起点、数量、面积都为 0，两端恰好一个是 visual 件 |

承压按体素（边长 = 楼体最大跨度 / 96 向上取 2 的幂，至少 1 m）判定。两件最低面相差至少半格时，最低面低的一件托着另一件，只要两件有竖向接触：高的一件的「柱底」（该格正下方不属于它自己的体素，即朝下的水平表面）落在低的一件所占的同一格、下一格或上一格上（上一格：表面刚好跨过格界，例如阳台门沉进 1F 顶板 13 cm、底面落到顶板所在格的下一格），或者低的一件的柱底落在高的一件上（高的一件吊在低的一件朝下的表面下，例如电车线绝缘子吊在架线柱横臂下）；都没有为侧向。两件最低面相差不到半格时体素分不清上下，改用两件的实际表面样点逐列（同一格宽的竖列，只看两件最低面以上两格内的样点）比较，被托件在该列的最低样点满足下面任一条就算这一列落在另一件上：与另一件在该列的最高样点相差不超过 0.125 m（屋面上的水箱）；或另一件在该列起得比它低 0.125 m 以上、且在它最低样点上下 0.125 m 内有样点（架在主梁下翼缘上、夹在两道腹板之间的高架桥底板）。这样的共有列多的一方在上；一样多为侧向。悬在上方、没贴上的表面不算。嵌进墙里、墙又伸得更低的楼板按承压算。

不和任何部件接触的实体件（例如民房阁楼里看不见的 `nw_sat_dummyroof1`），若被另一个实体件包住（AABB 包含它，且它的每一列里外壳都有在它下面和上面的样点），由包住它的最内层实体件承压托着；该承压边的支撑点取它柱底格的凸包，中心取它的底面中心。

承压边的面积 = 被托件落在对方上的柱底数 × 格面积；吊着的件没有柱底落在托者上，取托者落在它上面的柱底数；被包住的件取它自己的柱底数。侧向边的面积 = 接触格沿其最薄方向投影后的格数 × 格面积。

visual 件之间、visual 件与实体件之间都写接触边（类型照上面判定，运行时只按实体件归属）。安装器给没有任何实体接触的 visual 件补一条依附边：挂到最低面不高于它最低面一格的实体件里 AABB 间距最近的一个（同距取竖向间隙小的、再取编号小的），接触中心取该 visual 件的底面中心。没有这样的实体件的楼不写。

接地标志只给实际最低表面离地 0.25 m 以内的实体件；地面取放置的 0 高度，楼体基底整体抬高时取基底最低面。安装器检验完好楼体：从接地件沿承压边（托者到被托者）向上能到达每一个实体件。有到不了的实体件（例如只侧贴在楼体上的构件：NW_DANTI01 工地楼 `nw_hct_kensetu4030_01` 挂在楼板边外侧的外墙板 `nw_hct_koujibldchip1`）的楼不写进 DSTR，由原版处理整栋楼，生成器为它记一行（`make_destruct_data` 的 `Report.native_buildings`，安装时打印）；运行时不再兜底。部件模型不在地图 RAB 里的远景楼照旧不写也不记。

NW_DANTI01 与 NW_KOUSOUBLD601 实测（`tests/test_destruct_data.py` 的 `StockMaps`）：前者只有 `nw_hct_kensetu4030_01`（`nw_hct_koujibldchip1` 只侧贴在楼体上）不写，后者全部写入（高架桥段的底板 `nw_sat_highwayptcr` 比桥面最低面只高 15 cm，架在主梁下翼缘上，按上面「起得更低的一件在它最低样点处有样点」一条算承压）。NW_DANTI01 里的民房（`nw_map_minka1313_01`、`nw_map_minka2020_02`：2F 阳台门沉进 1F 顶板、阁楼里的 `nw_sat_dummyroof1`）、商店街（`dan_nw_kkoukatenpoold`、`nw_sat_kansenkoukast`：架线柱横臂下的绝缘子 `nw_sat_traingaisi1`）都写入。

安装器按实际 MDB 三角面、MAPO 的局部位置和旋转重建占据格。对原版单件仓库、车站等有独立刚体与对应蒙皮的建筑，安装器根据原生碎块的范围切分完整主模型和完好静态碰撞。切分保留原材质、纹理坐标与表面，生成的每个原生部件各自携带骨骼对应的碎裂模型和动态碰撞。生成只应用于原版来源且 MAC、RAB、MAD 可一起恢复的地图。

## 规则

- 地形块 kind 0：mapb 中 def 类型 3、扩展名 `.fmep`、非 far-only（记录 +0x44）的记录；FMB 缺失 = 安装坏了，该地图跳过并记一行。
- 模型块 kind 1（城市图的 mdx 地面）：mapb 中 def 类型 3、扩展名 `.mdx`、非 far-only，且 (1) 模型 AABB 的 XZ 面积 >= 2000 m²（`map_underlay.AREA_MIN`，托底同一判据）；
  (2) 只放置一次（`MapLookup.diggable`；多次放置的共享 ModelResource，运行时只挖放置一次的，所以不写）；
  (3) 按**安装后的 MAD**（托底之后）判：该模型的地面 body（`map_underlay.TAG` 以外、body 名第一个 `.` 之前等于块名）全是已重切成格的 compound（`map_retile` 的 `BodyStat.tiled`：每个实例落在一个 `TILE_CITY` 格内），
  且存在 `_edf6underlay0` 托底场 body。判定在 `make_destruct_data.mad_dig_models`。
  不写的块按原因计数（`Report.mdx_why`，`dig_coverage` 分列）：`placed several times` / `not retiled`（有 mesh 型 body 或 compound 没切成格）/ `no field`（无托底场）/ `no collision body`（MAD 里没有该名 body，如 `*_enkei_plane`、`*_enkei_bldggroup*` 远景）。
  旧 Havok（2014 packfile、2015 classic hkp）的 MAD：一律不写模型块。模型 = 地图 RAB 里的 `<stem>.mdb`，缺失 = 安装坏了，记一行、该块不写。
  入选 mesh：每个 object 的每个 mesh，position 元素（channel 0）格式 4（float3）或 7（half4），顶点数 1..65535。**不看 mesh 的 skin 标志（flags[1]）**：
  原版地面块的 mesh 全是 flags = `00 01 01 00`（单骨骼 skin，带 blend indices，骨骼 bind 为单位阵），按其 object 的骨骼 bind 矩阵即模型空间。
  不符合的（position 格式不是 4 / 7、空 mesh、超 65535 顶点）不写，试算里按原因计数。
- 模型块的 gaps：同 FMB 块，对象是该模型的地面 compound（`ground_gaps`，body 名第一个 `.` 之前等于块名，形状为 `hknpCompoundShape`，由安装器把城市块地面 CMS 重切而来）。
- 挖掘矩形：模型块的世界 AABB 并入全部地形块的并集，再向内缩 10 m。模型块不再产生楼底座 box。
- 硬度：地图 RAB 里 `<map>_color.dds`（DX10 BC1 数组；没有同名时取唯一一个 `_color.dds`，否则该地图跳过）对应 slice 取不大于 64 像素边长的 mip 求平均色，
  HSV：S < 0.15 且 V > 0.55 → 3；S < 0.15 其余 → 2；色相 20–60°（棕 / 黄）→ 1；色相 60–170° 且 S ≥ 0.12（绿）→ 1；其余 2。
  `data/terrain_hardness.json` 的 `"MAPNAME.slice": 0..3` 覆盖。导入地图直接用 MAPINFO 的 `layers[].hardness`（没列的 slice 用 `default_hardness`）。
- 禁挖：只有边界环（挖掘矩形外）。
- 运行时认块（kind 0）：一个 Fmex 挂上时，候选是位置与它的矩阵平移相差 ≤ 0.05 m、只放置一次、未倾斜的 FMB instance；**位置不足以认块**
  （IG_HEIGEN507 的地面和四块远景 FMB 都放在 0 0 0，2026-12-02 实机五个 Fmex 全认成 instance 0），再按内容认：该 piece 的每个 leaf 的 chunk 在这个 Fmex 的
  FieldRender 里有 CPU 副本、顶点数相同、顶点包围盒差 ≤ 1 cm（`terraindig::FmbIsPiece`）。恰好一个候选对上才挂，否则记一行、不挖。
- 运行时的地面：样点上方的渲染三角形取**最低**一层（`SurfaceIndex::At` / `SurfaceOn`），与托底场「CLEAR 在最低碰撞面之下」一致；洞穴的上层台地、
  洞顶都不是这块场的地面（IG_CAVE01 2026-12-02 实机：曾取最高层，比场高 15 m 以上，全不挖）。重建网格只沉「地面层」三角形（形心处没有更低的三角形，
  `terraindig::IsGround`），洞顶等上层不动。一块场只能挖最低层：在上层炸的样点落在半径外，日志计入「past the blast's radius」。
  有 FMB 底层的城市里，连续的薄路面可单独承载一个矩形托底场。安装器用原碰撞三角形在 XZ 平面的并集检验整个矩形，并将边缘留在路面以内。
  场紧贴街面，下方的坡地仍有自己的碰撞。地下室占地内各格的四个顶点在 covers 段中永久固定，路面有通行孔或块内有多层时继续使用最低碰撞场。
  `tests/test_destruct_fields.py` 在真实地图上守着：每块场都不高于其最低渲染面（> 1 cm 即红），FIT 列出的块 ≥ 60% 样点在 0.5 m 内。
- 楼底座（box 段）：落在其中的点按硬度 3 挖（最硬，能炸开但慢）。取自非地形块、非 `.efs`、非 far-only，def 类型不在可破坏道具集 {2 树, 4 电线杆, 5 护栏, 6 小物件, 8 大屏}；模型（mapo 每记录 0x3C 部件结构的 +0x20 主 mdb，否则 +0x14；
  加 mapo +0x10 mdb；都没有则 def 同名 `.mdb`）在地图 RAB 里，合并 AABB；高 ≥ 1 m，且不是「占地 < 25 m² 且高 < 3 m」的小物件（车、箱子）；
  占地 > 1e6 m² 的丢弃（计数）；xz 投影外扩 1 m；只保留与挖掘矩形相交的。模型解析不到的记录计数为 unresolved（试算输出里列出）。
- 联机：数据只由安装后的地图文件决定，同版本安装的成员字节相同。运行时把全部 `Mods\MAP\*.DESTRUCT` 的（大写文件名, 头部哈希）
  排序后算 FNV-1a 64 ，再混入全部 `Mods\MAP\*.STREAM` 和真实地点高度包的各表（`StreamWorldDataFingerprint`），作为指纹（`TerrainDestructFingerprint`），写进房间设置字 v7 的 `g=`；客人的指纹与房主不同就退出房间并弹窗说明（`src/room_pack.cpp`）。

## 建议的 C++ 读取接口

```cpp
struct DestructHeader { char magic[4]; uint32_t version, kind, flags; uint64_t hash; float dig[4];
                        struct { uint32_t count, offset; } piece, inst, leaf, box, hard, str, gap, mesh, cover; };   // 0x70
// 整个文件读进 std::vector<uint8_t>；校验 magic / version / 各段 offset + count*size <= size / FNV-1a（FileHash：除 0x10..0x18 外全部字节）；失败记一行日志，本图不开挖。
bool  DestructLoad(const char* mapName, DestructMap& out);         // Mods/MAP/<mapName>.DESTRUCT
bool  DestructNoDig(const DestructMap&, float x, float z);         // 挖掘矩形外（边界环）
bool  DestructHardFootprint(const DestructMap&, float x, float z); // 任一 box 内：按硬度 3 挖
float DestructGroundGap(const DestructMap&, uint32_t piece, uint32_t count, uint32_t index);   // 无表 / 越界 +inf
int   DestructHardness(const DestructMap&, uint32_t piece, uint32_t layer);   // 0..3，越界返回 3
```
