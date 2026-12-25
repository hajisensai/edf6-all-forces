# 真实建筑：安装期按地点生成可破坏建筑包

用户原话：「不一定一定要用卫星图吧，可以部分换成真的那种建模？」「真实建筑只能在安装时按地点生成好 我们直接改掉就是，非得限制于原版干什么」。

实现：`pylib/building_footprints.py`（读轮廓）、`pylib/building_gen.py`（生成模型、切包、物件表、校验）、`pylib/building_preview.py`（预览图），开发者工具是 `tools/worldmap_buildings.py`，安装步骤是 `tools/worldbuildings_pack.py`，测试是 `tests/test_worldmap_buildings.py`、`tests/test_worldbuildings_pack.py`。运行时怎么挂载附加包见 [streamworld-objects-re.md](../re/streamworld-objects-re.md) §5.6–5.8。

标记：（实）已离线验证；（推）推测，未实机验证。

## 1. 路线结论

一座原版可破坏建筑由下列文件组成（实，读 NW_DANTI01、NW_KOUSOUBLD601、IG_HEIGEN601）。下表同时写出每项在本生成器里是从零生成，还是用了原版模板。

| 组成 | 原版 | 本生成器 |
|---|---|---|
| 主模型 `<stem>.mdb`（RAB 的 MODEL 目录） | 根 bone 下每个 object 一根 kind 2 bone；顶点是 half4 坐标，60 字节 | **v3 起每层一个部件、一份 `<stem>_sK.mdb`**（见「部件」），不再有整栋的 `<stem>.mdb`。**从零生成**。写法同 `map_build.model_mdb`（X-Morph 地图已在实机跑通）：单根 kind 2 bone、float3 坐标、64 字节顶点、shader `snd_BRDF_Map_Common` |
| LOD `<stem>_lod.mdb` | 同结构的简化版 | **不出**（v3）：近处挂单栋的部件、远处由远景组（`building_far`，用的是外环 1 m 简化的低模，只在生成远景时现算）接管；给部件挂整栋 LOD 会双画。核实见 docs/notes/streamworld-props.md §8（单栋只在近处挂、近→远时留到远景挂上才撤） |
| 贴图（RAB 的 TEXTURE / HD-TEXTURE 目录） | 按名在**同一档案**内绑定 | **从零生成**：程序化外立面（office / apartment / house / old_eu / industrial 五种风格 × 3 种色调）、3 种屋顶、混凝土裙边，编码为 BC7；法线贴图与 rmo 用平贴 |
| 主体碰撞 `<stem>.<stem>`（MAD collision.hkt） | 主体用 hknpCompressedMeshShape | **从零生成**：`hkcms_build` 写 compressed mesh（超过一个 section 时外面包一层 compound）。只有物理系统和库段借用 donor `IG_HEIGEN601.MAD`，与 `map_build.mad` 相同 |
| MAC | 包里必须有 `map.mapo` | **从零生成**：mapo 只有 +0x58 碎块表（`mapo_hk.write`），其余表为空 |
| 碎块 `_hk.mdb` / `_hk.hkt`，以及 mapo +0x58 表 | 可破坏建筑基本都有 | **v2 从零生成**（`pylib/building_hk.py`），见下节；cinfo 模板借 donor 的第一个 `_hk` body |
| IDX | — | `map_pack_index.entries` 生成，与 `tools/map_pack.py` 同一套 |

所以除碰撞 donor 外全部从零生成，不必拿原版建筑当模板替换几何。donor 只是物理系统的外壳，各个 body 都是新写的。

### 部件：每层一个（v3，逐层连锁坍塌的数据）

- 设计依据 docs/re/building-collapse-re.md §6.6。一栋楼 = 一个模板、`n` 个部件，`n` 就是 `building_hk.pieces` 的层板数（≤ `MOST_PIECES` = 12，层数多于 12 时并层：`storeys_per = ceil(层数 / 12)`；模板上限 64 用不满）。层板 k 覆盖 `ys[k] .. ys[k+1]`（`Debris.ys`）。
- 部件 k 的文件（`part_stem(stem, k)` = `<stem>_sK`）：
  - 模型 `<stem>_sK.mdb`（`building_gen.slab_parts`）：本层的外墙（贴图行与整栋一致）；第 0 层带裙边；非顶层有顶封面、非底层有底封面（朝下），封面用断面贴图 `cut_<屋顶>`（下层 / 上层没了时露出的就是它），封面用精确足迹（含内院）；顶层是屋顶（平顶或坡顶）。顶点仍在整栋的坐标系里；转换器让每个部件照旧整份继承 donor 部件的 +0xC vec3 / +0x10 vec4（donor 是 (0,0,16)，原版 1619 个根部件全是它，单部件楼在实机位置正确；这个字段的语义没核实，不改）。
  - 碰撞 `<stem>_sK.<stem>_sK`（hkt 键 `<stem>_sK.hkt`）：同上几何的 compressed mesh，只含本层。
  - 碎块 `<stem>_sK_hk.mdb` / `<stem>_sK_hk.hkt`（`building_hk.slab_debris`）：只含本层那一片碎块，bone `<stem>_sK_hk000`，body `<stem>_sK_hk.<stem>_sK_hk_col|<stem>_sK_hk000`；mapo +0x58 每个部件一项（`<stem>_sK_hk.hkt`）一个子项。
  - 没有 LOD（上表）。
- 结构数据（物件表模型行的 `structure`，只有 ≥ 2 层的楼带；`building_gen.structure_data`；转换器交给 `swp.storey_structure` 写成 SWPR 的 `structure`）：
  - 每层 `{lo, hi, centre, mass}`：包围盒（模板坐标系：x = a、z = −b、y 向上，原点在楼底，顶层 `hi.y` 含坡顶高）、足迹面积形心（层中点高度）、质量 = 足迹面积 × 层高 × `MASS_PER_M3`（1，只有比值有意义）。部件 0 接地（`anchored` 位，由 `storey_structure` 规定）。
  - 每个接触 `{spot, poly, area}`（层 k 托层 k+1）：上层足迹全部落在下层上，所以接触面 = 足迹，spot 取形心、y = 层界高度，poly = 外环凸包（运行时自己再做凸包），area = 足迹面积（扣内院）。
  - 部件的 kind 取 donor 部件的 kind（须是 type-0 壳，`kind & 0xFF == 0`；转换器检查）。
- 物件 id 最高位必须为 0（联机里 `2^63 | id` 表示流式楼）：`stable_id` 按 63 位掩码，`DATA_VERSION` 因此升到 2（朝向与原点改为地点坐标后为 3）。

### 破坏：v2 预碎裂碎块（方案 B 的数据一半）

- 2026-12-08 定的是预碎裂方案 B：逐层连锁坍塌加粉尘。v2 生成原版破坏路径要的全部碎块数据；楼被毁时由原版 CrashModel 按这些块散开（docs/re/building-collapse-re.md §1、§6.5）。v1（没有 `_hk`）在实机上是整栋消失、不留碎块（2026-12-14 拍照局 `runtime_parts=0`）。
- 切法（`building_hk.pieces`）：
  - 一块 = 一层（`CELL_M` 无穷大：横向不切）：竖向按楼层切成层板，足迹（内院保留）先按 `DEBRIS_TOL` 0.5 m 简化，再拉伸成层板。2026-12-15 前横向还按 5 m 网格切，包体积成了 v1 的 2.5 倍（见下「体积」），且逐层坍塌落下的单位本来就是层（building-collapse-re §6.6）。网格裁剪的代码（`_cells` / `cell_polys`）留着，`CELL_M` 改回有限值即可恢复。
  - 每栋最多 12 块（`MOST_PIECES`；包体积，以及原版 CrashModel 每档 260–300 的负载预算，building-collapse-re §2.2），层数多于 12 时合并相邻楼层。
  - 足迹先耳切成三角形，再逐个三角形对网格线做 Sutherland–Hodgman 裁剪；交点按端点排序后计算，共享边两侧得到逐位相同的点，块内部的边因此成对抵消，只剩外墙和切面。
  - 材质沿用这栋楼自己的贴图：外墙贴它的立面，最顶一板的顶面贴它的屋顶；断面用同一张贴图暗化（`building_gen.cut_tex`，`cut_<贴图>` = 原图 × 0.55）：切开的墙用立面的（排布同立面），层板的上下面用屋顶的。坡屋顶不进碎块（碎块到檐口为止），未做。
- 文件（形态照 NW_KOUSOUBLD601 `ksm_ym_parkbridge01_hk` 实读）：
  - `<stem>_hk.mdb`：根 bone `<stem>_hk`（kind 0、不 bounded），每块一根 kind 2 bounded bone `<stem>_hkNNN`（local 平移 = 该块 body 的位置，inv_bind = 其逆；CrashModel 只按骨骼摆刚体，见 docs/re/building-collapse-re.md §6.10）；只有 1 个 object，挂在第 1 块的 bone 上并以它命名，每种材质一个 mesh；顶点在模型空间，用 BLENDINDICES 第 0 列蒙皮到所属块。块 bone 的 half / centre 是该块顶点的包围盒，第 1 块的是整个网格的（原版同样如此）。
  - `<stem>_hk.hkt`：每块一个 body `<stem>_hk.<stem>_hk_col|<stem>_hkNNN`，位置是该块包围盒中心，无旋转；形状是包围盒 8 角点的 hknpConvexShape（凸半径 0.01 m，`hkshape.write_convex`，带质量属性）。cinfo 从 donor IG_HEIGEN601 的第一个 `_hk` body 复制（motionType 0、mass 0、dragProperties、速度 w 等），没有 palette 命名变体（原版 `_hk` body 也没有）。
  - mapo +0x58：每个 `<stem>_hk.hkt` 一项，每块一个子项（名字是 `|` 之后的部分小写），点和 float 用 `mapo_hk.support_points` 算，即运行时自己会算出的值；这张表只是缓存。
- bone 按名字绑到 body：bone 名与 body 名 `|` 之后的部分逐字相同。
- 物件表 v2 的模型行加 `hk_mdb` / `hk_hkt`；v3 起这些名字在每个部件上（上节），`tools/streamworld_props_buildings.py` 把它们写进 props 模板各部件（`P_HK_MDB` / `P_HK_HKT`），旧表（v1、v2）拒收。碎块本身的切法不变，只是 v3 把整栋的 `_hk` 按层拆成每部件一份（`slab_debris`）。
- 体积（2026-12-15 实跑，`--far`，地面取自 hires 包）：
  - 样例 3 栋（47 块）：0.41 → 0.44 MB（MAD +17 KB、RAB +10 KB、MAC +6 KB）。
  - 5 m 网格时（无归并）：布拉格 35.8 → 85.5 MB，荣 37.6 → 101.3 MB。大头是 `_hk.mdb`：每块都有自己的顶 / 底面和墙面，切面墙还要额外出。
  - 一块一层、简化 0.5 m、每栋 ≤ 12 块（现在，无归并）：**布拉格 35.8 → 52.5 MB（1.47 倍）**，**荣 37.6 → 69.5 MB（1.85 倍）**。最大的包 15.1 / 21.7 MB。
  - 荣到不了 1.5 倍：PLATEAU 的楼高、层多，v1 每栋只有 7.9 KB（布拉格 13 KB），而一块的代价基本固定——自己的顶 / 底面和一圈墙（压缩后约 0.6 KB）、一个 body（cinfo + 名字约 0.3 KB）。实测下限：每栋 ≤ 8 块 64.9 MB（1.73 倍），≤ 6 块 62.8 MB（1.67 倍）；再降块数就是好几层一起掉，逐层坍塌失去意义，所以取 12。
  - 分项（200 栋抽样，压缩后）：荣主模型 1.8 KB / LOD 1.2 KB / 碎块 mdb 3.8 KB / 碎块碰撞 1.8 KB；布拉格主模型 3.1 / LOD 1.6 / 碎块 mdb 4.2 / 碎块碰撞 0.9 KB。
- 还没做（实机才能定）：
  - 「逐层连锁坍塌」的运行时：v3 起一栋生成楼是每层一个部件加结构数据（上节「部件」），数据已齐；插件的部件 → 连通组 → 逐层倒塌管线（`building_structure_runtime`）接管的实机表现未验证。
  - 碎块的材质号沿用 donor 岩石碎块的值，落地音效 / 火花是否合适未验证。

## 2. 数据

| 源 | 地点 | 原始数据（仓库外） | 许可与署名 |
|---|---|---|---|
| OpenStreetMap（Overpass `out geom`，建筑 way 加 relation，±2560 m） | 45 处全部取到，没有失败的 | `D:\APP\edf6-models\worldmap\surface\osm\<地点>\buildings.json`（`tools/worldmap_surface.py fetch`），旁边的 `.query.txt` 记录查询语句 | ODbL 1.0，见 `docs/notes/streamworld-data.md` §1、§9.1 |
| PLATEAU 3D Tiles（公开 S3 桶的 notexture，LOD1） | 桶里有的城市，见 §5 | `D:\APP\edf6-models\worldmap\buildings\plateau\<地点>\<市_区>\`（b3dm 加 `source.txt`） | 公共データ利用規約（第 1.0 版），与 CC BY 4.0 兼容；要写出典并注明经加工 |

- 用哪个源：方框（±1000 m）里 PLATEAU 的楼数不少于 OSM 的一半就用 PLATEAU（高度是实测的，OSM 大多只能按类型猜），否则用 OSM（市界穿过方框、或这个城市没有公开瓦片）。
- 取多大：一个地点至多 `MOST` = 2000 栋。±1000 m 里更多时方框每次收 50 m，直到不超过。所以密集城区的真实建筑只到几百米，外面是地面颜色和道路；各地点的半径见 §5。
- 乡村、山区在这个范围里没有建筑轮廓的，就没有楼：数据文件照样有，里面写明原因（`why`），安装时只有树。
- 下载只带通用 User-Agent（`worldmap-fetch/1 (python-urllib)`），不带任何个人或项目信息。
- 下载物按不可信数据处理：
  - 只按 JSON / b3dm 解析；每个字段都做类型和范围检查，不合格就丢弃并计数（`Stats`）。
  - 读取时用 `python -I` 运行。
- 坐标换算到站点帧（`geoproj.geo_to_site`），与 `tools/worldmap_hires.py` 用同一套站点划分。

## 3. 生成规则（`building_gen.py`）

### 轮廓

- 清理：去掉闭合点，去掉 2 cm 内的重复点和共线点，再用 Douglas-Peucker 按 0.25 m 简化。外环统一为逆时针，洞统一为顺时针。
- 丢弃：面积 < 12 m² 或 > 4 万 m²、自交、顶点数 > 400、高度不在 2–400 m 之间。
- OSM 的标签处理：
  - 跳过 `building=roof|carport|ruins…`，也跳过带 `min_height` 的（悬空部分）。
  - 高度优先取 `height`（它是屋顶顶点高），其次 `building:levels` × 3 m，都没有时按类型取 2 或 3 层。
  - 屋顶形状取 `roof:shape`。
- PLATEAU：用朝下三角面的边界环作为轮廓，高度用「計測高さ」。

### 规范化

- 以最小面积外接矩形定朝向（角度落在 ±45° 内），局部坐标量化到 0.25 m。
- 正矩形的边长量化到 0.5 m。
- 环从字典序最小的顶点起算；再在四个直角转向里取环最小的那个（yaw 相应加 90° 的倍数）。这样，平移、旋转后的同一轮廓得到同一个 Shape（测试里核对过）。
- 模型键 = (环, 墙高 0.5 m, 屋顶, 屋顶高, 风格, 色调, 裙边)。在包内相同 Shape 共用一个模型。

### 归并量化（`--merge M`，默认关）

- 环顶点与矩形边长按 M m 量化，矩形边最少 2 m。
- 无洞、≤ 8 角、与其外接矩形双向 Hausdorff ≤ 1 m 的轮廓直接装成矩形。
- 墙高取整层（3.2 m），屋顶高按 1 m，裙边取 4 / 12 / 24 m 三档（裙边在地下，加深不多出三角形）。
- 色调改由环决定，使相同轮廓只出一个模型。
- 视觉误差由 `placement_error` 逐栋统计：外轮廓 Hausdorff（每 0.5 m 采样）、面积相对差、墙高差。build 会打印这三项。

### 网格

- 墙：每条边出一个 quad。u 方向按开间计（4 m 一格，取整），v 方向按层计（层高 ≈ 3.2 m，取整）。
- 裙边：从 −skirt 到 0，用混凝土材质。见下面「坡地」。
- 屋顶：
  - 平顶用耳切三角化，洞先桥接进外环。
  - 矩形做双坡（gabled）或四坡（hipped）：日本的小楼默认四坡；欧洲 ≤ 16 m、边长 ≤ 40 m 的 old_eu / house 默认双坡；OSM 写明形状的按标签。
  - 其他轮廓（无洞、≤ 16 角）该有坡顶时做四坡：直骨架（`pylib/building_roof.py`，波前收缩，处理边消失和凹角劈开），坡度同矩形的。算出的各面投影面积要正好盖住轮廓（误差 1/1000），否则这栋用平顶；随机星形多边形 2360 个里有 1 个这样。
- 绕序与原版建筑一致：cross(b − a, c − a) 沿法线方向（实，读 ksm_ym_parkbridge01 统计 2740 / 0，测试逐三角形核对）。

### 坡地

- 地面用运行时同一份：地面滤波后的高度按 4 m 格三角形插值（`GroundGrid`），水面处再减去水深（`bed`，物件立在水底上）。
- 楼的原点放在足迹下**最高**的地面上；采样点是轮廓每 1 m 一点加足迹内全部 4 m 格点，格内是平面，最高点不会漏。
- 裙边从足迹下最低的地面（水底）算：ceil(高差 + 0.5)，最少 1 m，最多 40 m。
- `.PROPS` 的 `dy` = 楼的原点高 − 运行时在楼中心处的地面高。原来恒为 0，坡地上的楼会陷进去一截。
- 远景组：y 取成员里最低的楼底，`dy` 按组中心处的地面算；每个成员的底边至少下移 2 m，且不少于它自己的裙边。

### 每台机器同一份字节

模型在玩家机器上生成，房间要求各机的文件逐字节相同，所以安装时跑的代码只用 IEEE 754 规定了结果的运算（加减乘除、开方、比较）：numpy 的 sin / cos / hypot / linalg.norm / 矩阵乘走各机 CPU 的实现，末位会不同，改用 `pylib/detmath.py`。朝向、位置、高度这些在开发机上算好，以三位小数写进数据。测试 `test_same_bytes_without_the_machines_own_arithmetic` 把这些函数换成一调用就报错的桩，再换一套 CPU 指令集设置重跑，比对字节。

### 风格、耐久与命名

- 风格：
  - 日本：≥ 25 m 为 office，≥ 9.5 m 为 apartment，其余为 house。
  - 欧洲：按 OSM 类型和高度分到 office / old_eu / house / industrial。
  - 色调由源 key 的哈希决定。
- 耐久：clamp(3.5·√面积·层数, 20, 5000)。按原版两个例子粗校：`nw_map_apartments1020_01` 为 70，`com_nw_bd4030_01low` 为 1200（推，手感待实机调）。
- 分包：
  - 按 1024 m 流式块切，包名 `EDF6BLD_<地点>_<cx>_<cz>`（负数写成 m）。超过 50 MB 时按中位数四分，后缀 a–d。
  - 每个包带齐自己用到的贴图（贴图只在同一个 RAB 内绑定），模型名与贴图名都加包前缀（`bd_<地点>_<cx>_<cz>_NNNN`）。原因是同一个名字若出现在两个包的索引里，会归先读到的那个。
  - stem 长度 < 40，满足探针的 kStemMax − 8。

### 物件表 `<site>.buildings.json`（v3）

- 字段：`format`、`version`（4，物件和远景组加了 `dy`）、`data_version`（4）、`site`、`frame`、`block_m` = 1024、`packs`、`models`。建筑的模型行：`pack`、`lod`（恒为 `''`）、`parts[{mdb, hkt, hk_mdb, hk_hkt, y0, y1}]`（每层一个，y 范围首尾相接、从 0 起）、`structure`（`{storeys[{lo, hi, centre, mass}], contacts[{spot, poly, area}]}`，1 层的楼为 `null`）、尺寸 / 顶点数 / 屋顶 / 风格。远景低模的行不变（`pack / mdb / lod / hkt`，无 `parts`）。v2 加了 `hk_mdb` / `hk_hkt`；v3 把整栋的一套文件改成每部件一套。
- 物件按块存：`blocks[{cx, cz, objects[{id, model, pack, pos, yaw_deg, durability, source}]}]`。
- `id` 按 §3.6 计算：FNV-1a64(数据版本, cx, cz, 块内序号)。
- 坐标约定集中在 `Placed.pos()` / `yaw_deg()` 两处：EDF x = −东，y = 上，z = 北，原点是地点原点（`docs/notes/streamworld-data.md` §3，与地面同一条；`frame` 里记 e0 / n0）；yaw = 轮廓角 + 180°，从上方看逆时针，对应右手 R_y。
  - 与原版记录一致（实，静态）：mapb 记录 +0x10 / +0x14 / +0x18 是三个 float 角度（不是 int），`0x1169B0`（0x116B63..0x116C4D）各乘 π/180 后合成矩阵；x、z 为 0 时行向量为 (cos, 0, −sin)、(0, 1, 0)、(sin, 0, cos)，即 yaw 把 +x 转向 −z。所以 `yaw_deg` 直接写进记录 +0x14，工厂矩阵用同一式子（`streamworld_objects_logic.h` `PlaceMatrix`）。
  - 渲染与碰撞是否真按这个落地，由 §4.1 的定向截图在实机判定。
- 正式的站点物件表是 SWPR（`docs/notes/streamworld-props.md`），由 `tools/streamworld_props_buildings.py` 从本 JSON 转换。

### 远景组（`--far`，SWPR v3 `far`，`pylib/building_far.py`）

- 分组：
  - 每个 1024 m 流式块内按 160 m 网格分组，组不跨块。
  - 成员 > 64 或成员足迹包围盒对角线 > 300 m 时，沿较长方向在中位数处对半切，直到满足为止。单栋楼自成一组，不论多大。
  - 每栋楼正好属于一组。
- 组位置：x、z 取成员位置的形心；y 取成员最低的楼底，`dy` 见「坡地」。`yaw_deg` 为 0。
- 合并低模：每组一个 `.mdb`，坐标系就是组的坐标系。
  - 每栋取 LOD 网格（外环简化、无洞、无裙边），按自己的 yaw 转过去，平移到「楼位置 − 组位置」处，底边顶点下移（见「坡地」）。
  - 网格按贴图合成一个部件；单个 bone、单个 object。
  - 不出碰撞，不出 `_lod`。
- 命名与共用：
  - 每个块单独一个包 `EDF6BLD_<地点>_far_<cx>_<cz>`，低模名为 `<包前缀>_fNNN`，不会与楼的模型重名。
  - 同块内成员形状、相对位置与 yaw 都相同（1 cm / 0.01°）的组共用一个低模。
- JSON：
  - `models` 里每个低模一条：`{pack, mdb, lod: "", hkt: ""}`。
  - 顶层 `far[{id, model, pos, yaw_deg, members[对象 id]}]`。组 id = `stable_id(cx, cz, 0x40000000 + 块内组序号)`，与物件 id 不重。
- `validate` 另外检查：
  - 每个成员都是物件，所有成员在同一块内，一个物件最多属于一组；
  - 组的模型不是任何楼的模型，它的 mdb 在自己的包里，且没有 lod / hkt。

## 4. 离线验证（`validate`，测试与 build 都会跑）

- 为每个部件造一条 `.mosb` 记录（`check_mac`）。部件名：mdb、hkt、`_hk` 对（v3 无 lod）。另查：行的 `parts` 数 1..12、有无 `structure` 与是否多层一致、各层的数量对得上、y 范围首尾相接、行里没有 LOD。
- SWOBJ 探针按部件名工作：一栋楼是 N 个 `<stem>_sK` 部件（`SlabNames`，无 LOD；`StemNames` 仍给不带部件的原版模型用）。`--pack-dir` 时 `streamworld_objects_run.py` 读包旁的 `*.buildings.json` 取每栋的部件数，`--row` 的每个槽带 `#N`（`stem@yaw#N`，探针请求里的 `row=`），`--b` 带 `bparts=N`；`BuildFragment` 一次写出 N 个部件（mapo 条目 part count = N），预检和 `AskPack` 逐部件查 `.mdb` / `.hkt` 与 `_hk` 对。离线检查 `streamworld_objects_check`。
- 用 `map_resources.unresolved_resources(MAC, 各包 RAB 名并集, 各包碰撞组并集)` 检查，必须为空。
- v3 无 LOD（`needs` 不管 +0x28 字段而 Preload 会查它：以后有 LOD 时要另查）。
- 每个名字只能出现在一个包的 IDX 里，并且正好是物件表里那个物件所属的包。
- 回读：每个 mdb 读回（1 bone、1 object），贴图都在本包的 RAB 里；每个 MAD body 读回，形状是 compressed mesh 或其 compound，`_hk` body 是凸包。
- 碎块（`building_hk.problems`）：`_hk.mdb` 是 kind 0 根加 kind 2 块、一个 object 挂第 1 块、每块都有顶点；`_hk.hkt` 的 body 与 bone 一一同名同序；mapo +0x58 项的子项就是这些块（小写）。
- 测试额外覆盖：
  - 把包删掉一个，必须报 unresolved。
  - 耳切面积守恒；内院墙的法线朝向院内。
  - mdb 写出后读回，再写一次，字节一致。

### 4.0 贴图亮度

贴图 = 调色板 × 增益，落在原版楼的反照率范围内（NW_DANTI01 楼体网格：屋顶 70–87，墙 53–147）。游戏的太阳把朝上的面提亮约 2.2 倍（IG_HEIGEN601 地形色图均值 (32, 30, 19)，同机位照片里是 (70, 67, 43)），第一次实跑平屋顶 127 拍成一整块 255、墙 183 拍到 250 且一半像素饱和。墙和裙边乘 `ALBEDO_GAIN`（0.62）：最亮的墙 138。

屋顶单独乘 `ROOF_GAIN`（0.40，2026-12-15）：0.62 是按「朝上 ×2.2」定的，但乘 0.62 后的实机照片里屋顶均值 (254, 254, 246)、20.9 % 像素削顶（墙 (173, 165, 137)、地 (79, 74, 47)），即朝上的屋顶实际被提亮约 3.35 倍（墙约 1.5 倍）。0.40 使平屋顶均值约 50（亮约 169），三种屋顶的最大值 × 3.35 都 < 240。离线断言在 `tests/test_worldmap_buildings.py` `test_albedo_in_the_stock_range`；实机判图加了屋顶过曝检查（`building_shots.roof_clipped`：built 图里屋顶三角形的投影内、最大通道 ≥ 250 的像素占比 > 2 % 判红）。

### 4.1 实机定向截图（`--row` / `--shots`）

- 探针请求 `row=stem@yaw,... shot=1`：模型 b 换成一排包内模型，各转自己的 yaw，沿世界 +x 间隔 70 m 摆在玩家前方 d 米处；记录 +0x14 与工厂矩阵同为该 yaw。
- 模型 b 第一轮、三个时刻各做一批：建 Preload 之前（empty；建好的 Preload 已经在槽位上画出模型，放置只是加碰撞，2026-12-14 第一次实跑在 Preload 建好后拍 empty，empty 和 built 两张都有楼）、放置并校验后（built）、0 号楼被炸后（damaged，只拍 0 号）。每个槽位：
  - 测绘：以放置点为中心 55 m × 55 m、1 m 一格向下打射线，每格记一个字符（命中高度取整，`.` 为未命中），每行一条 `SWOBJ tag=survey` 日志。
  - 拍照：摄像机（`CamcorderScript`，不论 ini 的 Camera）放在放置点南 50 m、上 70 m，看向放置点上方 6 m；屏幕右方即世界 +x。停 1.5 s 后整屏拍一张（camcorder 的 Present 截帧），`SWOBJ tag=shot` 记下 yaw、位置、eye / look 和这一帧实际画出的 view-projection（`LastShownViewProj`：摄像机接管视角时 `LastViewProj` 仍是游戏自己的相机，第一次实跑记成了玩家相机的、四槽相同的过期矩阵），紧随其后的 `CAMERA photo <路径>` 是这张图。
- 判定（`pylib/building_shots.py`）：把模型局部系的 8 种转 / 翻（正方形二面体群）各配上 ±yaw，按 hkt 三角形算出每种假设在测绘网格上覆盖的格子、在照片上投影出的轮廓：
  - 碰撞：覆盖格（> 1.5 m）与射线命中格的 IoU。命中高度减去同槽 empty 测绘的高度（地面起伏不算楼：第一次实跑 0 号槽西侧坡地高 3 m，被算进楼里，IoU 0.679，炸后也被当成「残留 122 格、3 m」）；假设的墙面恰好落在射线上的格子（±5 cm 内占用不一致）不计，那里命中与否只取决于凸半径。
  - 渲染：投影轮廓与「built 相对 empty 变了的像素」的 IoU（只在各假设轮廓的并集内比，天空和 HUD 不算）。先核对日志里的 view-projection 就是这次拍照的视角（反算出的 eye 与记录的 eye 差 ≤ 0.5 m、中心视线与 eye→look 夹角 ≤ 1°），不符判 `bad_view`，不拿错的视角去比。「变了」的门槛是整张图的变化中位数（楼让曝光变了多少）加 8 级（`BUILT_LEVEL`）：2026-12-22 四张照片里同一块地两次拍差 4..6 级，灰楼对沙地 95 % 的像素差 ≥ 16 级、中位数 39，原来固定 40 级漏掉一半，楼摆对了也只有 IoU 0.44..0.49、领先 0.03..0.04，判成 `unclear`；新门槛下同四张 IoU 0.84..0.97、领先 0.10..0.24。IoU 低于 0.6 不判 `ok`。
  - **影子不算**（2026-12-24）：三个通道按差不多同一比例变暗的像素（`SHADE`、`SHADE_TINT`）从轮廓和变化像素两边都剔掉，对 8 种假设一视同仁。第 20 轮是这一排第一次真的站在太阳底下（以前的开局在地下 600 m 的停靠块上，没有太阳），影子落进别的朝向的轮廓，3 号槽楼摆对了、IoU 0.95，却只领先 0.034，判成 `unclear`、整段误报 FAIL。剔掉后领先 0.073，其余 7 张（第 16、20 轮）判定不变；0.05 和 0.6 没动。
  - **照片分不出时记「无结论」**：碰撞已判 `ok`，照片里期望假设得分最高且 IoU ≥ 0.6，只是领先不到 0.05，记入 `invalid`，整轮 INVALID，不是 PASS 也不是 FAIL。期望不是最高、IoU 不够、碰撞不对，仍是 FAIL。
  - 期望假设（恒等 / +yaw）得分最高且领先 ≥ 0.05 判 `ok`；对称模型自己的转 / 翻在 0.01 内算并列。否则报出胜出的假设。
  - 样例排法里 L 形楼不对称，yaw 0 时 24 m 长边沿 +x、缺口在东北；第 4 座是同一 L 形转 90°，长边应沿 −z（北）。双坡顶 30° 区分 yaw 的正负号。
- 炸后判定（2026-12-15 起参与 `ok`）：0 号楼炸后的 damaged 图里，楼足迹轮廓内与 empty 图不同的像素占比（去掉红色焦痕：R > 200 且 G < 80）要 > 10 %，且 survey 的 `cells_after_hit` > 0，否则 `ok = False`、`missing` 写「楼毁后无碎块/瓦砾」（以前只剩焦痕也 PASS）。`kDamageMs` 由 3000 改 1000，damaged 拍照落在打爆后约 0.5–2 s，碎块还没散远。`_sK` / `_sK_hk` 的碰撞组读回时并回整栋的 stem（`building_shots.SLAB_PART`）。
- 逐层坍塌（2026-12-15）：跑局把 `swobj_pack.storeys_file` 出的 `<包>.STOREYS`（每栋多层生成楼的楼层结构，格式见 `streamworld_objects_logic.h` `FindStoreys`）随包装进 `Mods/MAP`，插件按它把模型 b 的楼登记进坍塌管线（`streamworld_props.h` `StreamPropProbeAdd`，日志 `SWOBJ tag=storeys slot= record=`）。0 号楼是多层生成楼时，爆炸只打最底层（探针 `sy=-0.5 sr=3.2`，只用于登记了楼层的 0 号楼，模型 a 等仍用 `r` 默认 8 m；半径不足 3 m 的爆炸不带「破坏建筑」标志，普通建筑（类别 1）不扣耐久，2026-12-15 shots8 用 1.5 m 打出 HOLD flags=0x2、hp 50/50），先把镜头定在 0 号楼上、等 1.5 s 再炸（`tag=burst_hit`），炸后 0.5 / 1 / 2 s 各拍一张（`hit05` / `hit10` / `hit20`，`t_ms=` 是实际时刻；前一张存好才拍下一张）。`building_shots.collapse` 判：登记了；炸后 4 s 内本楼有 `BUILDING CRACK`；3 层以上要分 ≥ 2 批；同一组的各批 `due` 与层底高 `y` 一起递增（自下而上）；有 `BUILDING RELEASE` 且不早于第一条 CRACK；有 `BUILDING FX`（粉尘）；有 `BUILDING DEBRIS spawn ... pieces>0`（原版碎块真的造出来了）；三张图都在，2 s 那张楼足迹内与 built 图不同的像素 > 10 %。任一条不满足 `ok = False`，`missing` 写「逐层坍塌: …」。整局插件日志复制成 `--shots` 目录下的 `plugin.log`。
- 逐层坍塌（2026-12-22）：探针从开炸到本轮删除一直开着 `TraceBuildingCollapse`，`BUILDING CRACK / RELEASE / DEBRIS / FX` 不依赖 ini `Debug`；`runtime_parts` 改按 `BuildingId` 查（以前传本地号，恒为 0）。判定加一条「楼体被抛起」：炸后最高点高出炸前 1.5 m 以上就 `ok = False`（根因见 docs/re/building-collapse-re.md §6.8）。
- 被炸后：`tag=damaged` 行加上 0 号楼的射线（`ray_down0` / `ray_across0`）与本轮自有碰撞体数；判定报告给出炸前 / 炸后的占用格数、最高点和变化像素数。
- 2026-12-14 第一次实跑的另外两处现象（实，读该轮日志与照片）：
  - 0 号楼炸后原地「红色发亮的团」：探针的爆炸 `edf41c::Blast`（GrenadeBullet01 的火球、震屏、焦痕贴花和光）留下的原版焦痕贴花，刚炸时发红，冷却后变黑（同图别处有黑色旧痕）。不是占位物。楼整栋消失、没有碎块，是因为 v1 的包没有 `_hk`（`runtime_parts=0`），v2 已补（§1）。
  - 最差帧 1716 ms 出现在 `tag=begin round=0` 行：那一行统计的是任务载入后的头几帧（start → ready 之间，waited 3157 ms），在开包和截图之前。开包那段 `open_us=288950`，帧最差 ≤ 172 ms；截图 / 放置阶段最差 223 ms（verify 行）。现在 `tag=ready` 行单列 `load_frame_ms_max` 并清零，载入期不再算进探针各段的 cost。
- 输出：照片从游戏的 `Captures` 移到 `--shots` 目录，`judged-<槽>-<stem>.png` 叠画期望轮廓（绿）与最佳其他假设（红），`report.json`，`swobj.log`。

### 4.2 安装

开发机出数据，玩家的安装器出模型：

1. `tools/worldmap_buildings.py pack` 给每个地点写一份 `AF_PLACE_<ID>.BLDG`（`pylib/building_plan.py`：形状、位置、裙边、`dy`、远景分组），放在模型包目录 `worldmap_buildings`，索引带每个文件的 SHA-256。
2. 安装器在地形（`tools/worldhires_pack.py`）之后跑 `tools/worldbuildings_pack.py`，对每个地形已装上的地点生成：
   - `EDF6BLD_<ID>_*` 建筑包和远景包；碰撞外壳和物件记录取自玩家自己的 `Root.cpk`，不进模型包；
   - `AF_PLACE_<ID>.PROPS`：楼和树合成一份表；
   - `AF_PLACE_<ID>.NAVMESH*`：该地点地面的导航网格（`docs/notes/streamworld-data.md` §11），只有房主用，不进清单；
   - `AF_PLACE_<ID>.PACKS`：以上建筑和物件文件和这个地点用到的树包的名字、大小、CRC-32（`src/streamworld_packs.h`）。
3. 台账归属 `worldbuildings`。同名文件是别的 MOD 的，或装后被改过时，这个地点整个不装，说明是哪个文件，不覆盖。卸载选 1 时全部删除。
4. 重装：输入（数据、树表、donor、生成器代码）和已装文件都没变的地点跳过；缺了或坏了的地点重新生成，只写变了的文件；数据里不再有的地点删掉。中途关掉安装器，下次从没做完的地点继续。
5. 数据缺失或哈希不符时一个地点都不装，说一行原因，没有替代内容。任务列表只认装上的地点：地形、建筑在生成任务包之前装，`make_edf5_campaign.place_rows` 问 `worldbuildings_pack.installed`（按台账核对磁盘上的文件，不看模型包）。没装上的那一行锁定并标「未安装」，行不删（房间按行号认任务），安装日志写一行。
6. 地点装完之后，安装器还有四步要扫整个 `Mods/MAP`：托底、地形破坏数据、导航网格、贴图池。物件包（旁边有 `EDF6 map pack index` 开头的 `.IDX`，`pylib/map_pack_index.py` `packs`）不是地图，这四步都跳过它：包的 MAC 没有 `map.mapb`，前两步读它会让整个安装报错退出；贴图池会把包里共用的贴图挪走，RAB 就和 `.PACKS` 里的 CRC 对不上，进地点时一栋楼都不挂。2026-12-23 之前就是这样，实机没发现是因为 `bigworld_run.py` 自己放文件，不走安装器。

联机：`.PACKS` 和里面各文件的大小进房间指纹（`StreamWorldDataFingerprint`），不一致进不了房。载入地点时按清单逐个核对大小和 CRC-32（写在日志 `SWPROP place ...`），有一个不对就不挂任何物件，并把本机的地形数据哈希取反，房主据此拒收这台机器的挖地和状态报告。

发版：两个数据文件夹进 `RELEASE_MODELS`，由 `python tools/pack_release_overlays.py` 打成 4 个私有包，记在 `data/release-model-inputs.json` 的 `overlays`，本机在 `D:\APP\edf6-models\release-models\`：

- `world-terrain`：地形高度（1 个文件），236,460,409 字节，`da1a08f6…`
- `world-surface`：地表（1 个文件），90,965,578 字节，`48cceba6…`
- `world-woods`：树包和树表，152,479,246 字节，`6c733ce5…`
- `world-places`：建筑、地点参数、索引和出处，2,849,311 字节，`a72504d8…`

改了数据重跑一次，只有变了的包换名字。**合并前要逐个上传到测试站 R2**（命令和规则见 [testhub/README.md](../../testhub/README.md)「公开下载页」），否则 main 的 CI 拉模型失败。`world-terrain` 只有一个文件，离单包上限 2.5 亿字节还剩约 1350 万（平均约 2.6 个地点）：再加地点前先让 `tools/worldmap_hires.py` 把它按地点拆成多个文件。

同时挂载的包上限由 8 提到 32（`src/map_packs.cpp` `kSlots`），开局索引不再扫所有地点的包，进哪个地点才读哪个地点的（`PlacePacks`）。

### 4.3 装卸验收（`tools/install_acceptance.py`）

在游戏目录里真装、真卸一次，证明别的文件没动、我们的文件不留。装前给整个游戏目录列清单（`EDF6.exe` 旁 256 MB 以上的归档只看大小和时间），本机的 `Mods-AllForces` 只改名放到一边，结束或中断都改回来再逐文件核对。自己排 `gamequeue`，游戏开着就退出。

```
python tools/install_acceptance.py dry                                         # 只读：会做什么、能不能开始
EDF6_GENTLE_CORES=4 python tools/gentle.py python tools/install_acceptance.py run --warm --profile DIR [--keep DIR2]
python tools/install_acceptance.py restore                                     # 被强行中断后还原
```

- `--profile DIR`：从一份装好的 `Mods` 开始，**改名放进去并用掉**，要和游戏同盘；卸载开始前失败或中断就放回原处，可以再用；卸载已经开始、或原处又有了别的文件夹，就改名成 `DIR.left-<本次编号>` 留下并打印在哪。脚本从不删它。旧版的 = 测升级：旧版登记过的文件卸载后一个都不许剩；没登记的按玩家自己的核对，逐字节不变。上次 `--keep` 留下的 = 热装。
- 装完还核对块池（`pool_problems`）：`AF_STREAM_RANGE` 的 STREAM 是当前版本，MAC、MAD 里每一块的位置与它一致，即三者出自同一次安装。旧块池（STREAM 版本 2）的插件日志是 `unusable (version is not the runtime's …)`。
- 卸载最后清空文件夹时，被别的程序占着的空文件夹逐个跳过、各打印一行（`installer.remove_empty`），卸载照样算完成。
- 冷装不占游戏目录：先在替身目录（大归档用符号链接指向真实文件，`--game` 指过去，`LOCALAPPDATA`、`EDF6_QUEUE_DIR` 另设）跑，用 `--keep` 留下 profile，再拿它在真目录热跑。`EDF6_INSTALL_CACHE` 指向替身那份每图缓存。
- 卸载按设计留下：武器表和五份武器文本（占位行，防止装备着的存档闪退）、首次备份、`.edf6vc_calls.json`、`.edf5campaign-legacy.json`；玩家在游戏里选的外观和预设（`.outfit41.ini`、`.presets.ini`）、自己放的录音、单独安装的陆舰包（`land-battleship`）和还记着它的台账。陆舰包的地图不要求等于装前字节：装卸会给所有地图加减托底层，只要求仍在、仍归它、与台账一致。
- 实测（2026-12-23 / 24，替身目录，4 核低优先级，机器同时有别的重活）：

| 跑法 | 安装 | 整次 | CPU |
|---|---|---|---|
| 空 profile 冷装（提速前） | 26978 s | 约 7.6 h | 约 13000 s |
| 12-21 版升级，托底大半命中每图缓存 | 7129 s | 7309 s | 8615 s |
| 热 profile 重装 | 182–448 s | 392–858 s | 199–254 s |

装完 21.2 GB。真目录另加前后两次全目录哈希。脚本跳过 EDF6Coop 联网同步。

## 5. 统计

### 5.0 45 处（2026-12-22，正式数据）

45 处都打包并安装成功（其中 1 处没有建筑），共 47977 栋，建筑包 1441 MB、`.PROPS` 401 MB，合计 1843 MB。3 个进程用了 1055 s（约 50 分钟 CPU；安装器最多开 8 个进程，时间没有实测）；未变时重装的核对 32 s（含地形）。数据本身 `worldmap_buildings` 约 3 MB，`worldmap_hires` 约 459 MB。

- PLATEAU 22 处，OSM 22 处；Overpass 没有失败的地点。
- **没有建筑**：higashifuji（±1000 m 内两个数据源都没有轮廓），只有树。几乎没有的：aso 1、hoshitoge 1、minamialps 4、hakone 8、ryusendo 31、aokigahara 39、nasu 43。
- 舍弃 12 栋：带天井的轮廓三角化不了（洞的边和外墙贴在一起，或洞里还套着洞），原样跳过，那里是空地。
- 模板最多的是 tama 2830，离 u16 上限 65535 很远。
- 树（丛）数是表里物件数减楼数。生成时间是单进程的，三个进程同时跑，机器上还有别的任务。

| 地点 | 建筑数据 | 半径 m | 楼 | 舍弃 | 树（丛） | 模板 | 远景组 | 建筑包 MB | PROPS MB | 生成 s |
|---|---|---|---|---|---|---|---|---|---|---|
| akiyoshi | OSM | 1000 | 235 | 0 | 11774 | 1269 | 1018 | 7.2 | 5.59 | 6 |
| aokigahara | OSM | 1000 | 39 | 0 | 15919 | 1112 | 1055 | 1.6 | 4.85 | 2 |
| aso | OSM | 1000 | 1 | 0 | 8864 | 756 | 737 | 0.4 | 3.15 | 1 |
| chiyoda | PLATEAU | 900 | 1951 | 2 | 1645 | 2453 | 490 | 92.2 | 18.91 | 134 |
| denenchofu | PLATEAU | 400 | 1826 | 0 | 678 | 2183 | 349 | 41.3 | 10.89 | 41 |
| ergchebbi | OSM | 1000 | 82 | 0 | 101 | 127 | 39 | 2.9 | 0.61 | 3 |
| fukuoka | OSM | 550 | 1705 | 0 | 755 | 1927 | 261 | 41.2 | 10.54 | 51 |
| futako | PLATEAU | 600 | 1808 | 0 | 1369 | 2325 | 516 | 48.1 | 11.92 | 60 |
| gotemba | OSM | 550 | 1769 | 0 | 2549 | 2170 | 683 | 31.4 | 10.8 | 35 |
| hachioji | OSM | 650 | 1832 | 0 | 2339 | 2283 | 613 | 37.0 | 11.45 | 42 |
| hakone | PLATEAU | 1000 | 8 | 0 | 13688 | 1054 | 1028 | 1.7 | 4.48 | 6 |
| higashifuji | 无轮廓 | 1000 | 0 | 0 | 11873 | 928 | 912 | 0.0 | 3.92 | 1 |
| honmoku | PLATEAU | 400 | 1890 | 0 | 1090 | 2225 | 328 | 36.1 | 10.28 | 39 |
| hoshitoge | OSM | 1000 | 1 | 0 | 14415 | 1095 | 1076 | 0.4 | 4.64 | 3 |
| ichihara | OSM | 1000 | 189 | 0 | 1273 | 652 | 457 | 5.9 | 2.76 | 12 |
| ikebukuro | PLATEAU | 450 | 1713 | 0 | 587 | 2005 | 285 | 73.0 | 14.66 | 101 |
| kamikochi | PLATEAU | 1000 | 107 | 0 | 15799 | 1234 | 1109 | 6.8 | 5.68 | 12 |
| kanamachi | PLATEAU | 350 | 1678 | 0 | 900 | 2015 | 337 | 39.6 | 10.49 | 75 |
| kasai | PLATEAU | 1000 | 553 | 0 | 1098 | 947 | 398 | 18.4 | 4.64 | 33 |
| kawasaki | PLATEAU | 450 | 1697 | 0 | 395 | 1971 | 270 | 56.8 | 12.86 | 86 |
| kirigamine | PLATEAU | 1000 | 132 | 0 | 9372 | 1018 | 868 | 7.2 | 4.44 | 19 |
| kujukuri | OSM | 1000 | 168 | 0 | 1508 | 629 | 453 | 6.1 | 2.66 | 28 |
| kurobe | OSM | 1000 | 260 | 0 | 16016 | 1385 | 1107 | 7.6 | 6.28 | 11 |
| kyoto | OSM | 350 | 1733 | 0 | 2569 | 1953 | 421 | 35.5 | 10.34 | 45 |
| makuhari | OSM | 1000 | 403 | 0 | 1487 | 1017 | 603 | 19.7 | 4.79 | 24 |
| minamialps | OSM | 1000 | 4 | 0 | 14317 | 1058 | 1036 | 1.0 | 4.51 | 3 |
| namba | PLATEAU | 400 | 1723 | 0 | 339 | 1927 | 193 | 58.0 | 13.44 | 80 |
| nasu | OSM | 1000 | 43 | 0 | 5171 | 841 | 784 | 1.8 | 3.37 | 4 |
| niigata | PLATEAU | 800 | 1846 | 0 | 342 | 2027 | 228 | 30.9 | 8.75 | 40 |
| odaiba | PLATEAU | 1000 | 362 | 5 | 537 | 684 | 320 | 22.0 | 3.27 | 34 |
| omiya | PLATEAU | 450 | 1708 | 0 | 1051 | 2145 | 430 | 49.7 | 12.23 | 50 |
| oya | PLATEAU | 1000 | 1787 | 0 | 6686 | 2774 | 990 | 32.2 | 12.33 | 35 |
| prague | OSM | 800 | 1964 | 0 | 3529 | 2763 | 782 | 78.0 | 14.53 | 105 |
| ryusendo | OSM | 1000 | 31 | 0 | 15987 | 1136 | 1087 | 1.2 | 4.92 | 4 |
| sakae | PLATEAU | 550 | 1724 | 0 | 741 | 2017 | 282 | 76.0 | 15.97 | 106 |
| sapporo | PLATEAU | 700 | 1908 | 4 | 993 | 2293 | 384 | 93.1 | 17.35 | 138 |
| sendai | OSM | 550 | 1686 | 0 | 2493 | 2209 | 532 | 52.3 | 13.2 | 73 |
| shinagawa | PLATEAU | 450 | 1812 | 1 | 866 | 2182 | 383 | 49.1 | 11.83 | 98 |
| shinjuku | PLATEAU | 550 | 1465 | 0 | 1569 | 1867 | 392 | 61.1 | 11.93 | 60 |
| shirakawago | OSM | 1000 | 442 | 0 | 14743 | 1538 | 1090 | 10.0 | 7.05 | 12 |
| takashimadaira | PLATEAU | 650 | 1804 | 0 | 998 | 2264 | 478 | 47.9 | 11.74 | 49 |
| tama | OSM | 950 | 1758 | 0 | 5830 | 2830 | 1088 | 42.1 | 13.86 | 40 |
| tojinbo | OSM | 1000 | 232 | 0 | 3145 | 602 | 353 | 5.1 | 2.61 | 7 |
| tokachi | OSM | 700 | 1962 | 0 | 1425 | 2247 | 425 | 40.3 | 11.73 | 38 |
| umeda | PLATEAU | 650 | 1936 | 0 | 338 | 2215 | 269 | 71.5 | 15.24 | 76 |

PLATEAU 的一个楼体常由几块叠成。只有与外轮廓反向的边界才是天井；同向的是上面体块的底面。早先把后者也当天井，既挖出假天井，也让三角化失败（odaiba 21 栋、sapporo 44 栋被舍弃），已改。

以下是 v3 时期的两处样例（2 km × 2 km，不限栋数），留作归并量化的依据。


| 站点 | 建筑 | 不同形状 | 模型（各包之和） | 包 | 磁盘 | 常驻（解压后的 mdb + HD 贴图 + MAD） | 三角形 |
|---|---|---|---|---|---|---|---|
| prague（OSM） | 2730 | 2725 | 2726 | 4 | 30.5 MB（最大 9.7 MB） | 77 MB（最大包 25 MB） | 17.0 万 |
| sakae（PLATEAU） | 4777（另有 2 个被拒） | 4768 | 4773 | 4 | 32.6 MB（最大 11.1 MB） | 80 MB（最大包 27 MB） | 13.5 万 |

- 真实轮廓几乎不重复，实例复用只有约 0.2%。把 400 m² 以下的近矩形也装成盒子试过，也只省了约 0.4%，因此没有采用：不为复用牺牲轮廓。

### 5.1 远景组与归并量化（`--far`，地面同上；2026-12-14 实跑）

| 站点 / 量化 | 模型（各包之和） | 包合计 | 常驻 | 外轮廓误差 p50 / p95 / max | 面积差 p95 | 墙高差 p95 / max | 远景组 / 低模 / 远景包 |
|---|---|---|---|---|---|---|---|
| prague 默认 | 2726 | 35.8 MB | 94 MB | 0.13 / 0.17 / 0.85 m | 2.9 % | 0 / 0 m | 172 / 172 / 5.4 MB |
| prague `--merge 0.5` | 2692（−1.2 %） | 34.9 MB | 92 MB | 0.27 / 0.64 / 1.34 m | 7.0 % | 1.2 / 1.6 m | 172 / 172 / 5.3 MB |
| prague `--merge 1` | 2645（−3.0 %） | 33.2 MB | 88 MB | 0.53 / 0.72 / 4.24 m | 11.2 % | 1.2 / 1.6 m | 173 / 173 / 5.3 MB |
| sakae 默认 | 4771 | 37.6 MB | 98 MB | 0.12 / 0.17 / 2.67 m | 5.3 % | 0.2 / 0.25 m | 164 / 164 / 5.1 MB |
| sakae `--merge 0.5` | 4546（−4.7 %） | 36.1 MB | 94 MB | 0.16 / 0.52 / 1.64 m | 7.1 % | 1.5 / 1.6 m | 164 / 164 / 5.0 MB |
| sakae `--merge 1` | 4167（−12.7 %） | 33.6 MB | 88 MB | 0.28 / 0.66 / 3.30 m | 13.5 % | 1.5 / 1.6 m | 164 / 164 / 5.0 MB |

- 「包合计」含远景包。远景组：最多 61 / 64 栋，对角线最大 299.9 / 274.1 m，没有超过 300 m 的组。
- 归并的收益小。1 m 档下，按 Shape 字段逐个去掉再数不同模型数：
  - 布拉格（2730 栋，2624 种）：去掉环只剩 314 种；去掉高度、裙边、色调、屋顶中的任何一项，只少 0–45 种。环单独就有 2469 种（90 %）。复用的瓶颈是轮廓本身。
  - 荣（4777 栋，4081 种）：去掉环只剩 592 种；去掉高度少 739 种，去掉裙边少 496 种。环单独有 2239 种（47 %，日本小楼多为矩形）。
  - 所以裙边改成三档（4 / 12 / 24 m）：荣 1 m 档从 4431 降到 4167。高度已经按整层，再粗就会差出一层。
- 再往上走只能「把轮廓换成原型」，误差会到米级，所以默认不开 `--merge`。远景开销由 far 组解决：每块约 40–50 个低模、约 1.3 MB。
- 量化后的模型数只在同一个包内共用。按块分包，跨块的相同模型各存一份（荣 1 m 档：不同形状 3649，各包之和 4167）。
- 转换器（`tools/streamworld_props_buildings.py`，SWPR v3）跑通四份输出，capacity 无超宽组，也没有不属于任何组的楼：
  - 布拉格默认：2898 个模板（2726 栋楼的 + 172 个远景），2730 个 prop，4 块，172 组，`.PROPS` 10.5 MB；
  - 荣默认：4935 个模板，4777 个 prop，4 块，164 组，17.8 MB；
  - `--merge 1`：布拉格 2818 个模板 / 173 组，荣 4331 个模板 / 164 组。
- 每个流式块（1 km²）约 10 MB、约 25 MB 常驻，按 17 ms/MB 估算开包 ≈ 0.2 s（推）。
- 常驻量里没有算引擎为每个物件建的 Havok body 和 render 实例（推：每个物件还会再多出一些）。

## 6. 命令

```
python -B tools/worldmap_surface.py fetch all                   # OSM（道路、水、建筑轮廓）
python -I tools/worldmap_buildings.py fetch all                 # PLATEAU，可中断续跑；最后一行列出没有瓦片的地点
python -I tools/worldmap_buildings.py pack all                  # 各地点的 BLDG（要先有 worldmap_surface.py pack 的地表包）
python -B tools/worldmap_surface.py woods all                   # 树要避开这些楼，所以在后面
python -B tools/worldbuildings_pack.py install GAME [地点...]    # 单独跑安装这一步；remove GAME 卸载
python -I tools/worldmap_buildings.py build prague --out DIR --preview DIR   # 一个地点的成品包、校验和预览图
python -I tools/worldmap_buildings.py sample --out DIR          # 内置 3 座楼的单包 EDF6BLDPK_SAMPLE
python tools/streamworld_props_buildings.py --json DIR/sakae.buildings.json --map BLD_SAKAE --out PROPS_DIR   # 转 SWPR 并打印 capacity
python tests/autopilot/streamworld_objects_run.py --b edf6bldpk_sample_0002 --pack-dir DIR --n 3   # 实机：探针放 3 栋生成楼
python tests/autopilot/streamworld_objects_run.py --pack-dir DIR --row sample --shots OUT --cycles 0   # 实机：定向截图（§4.1）
```

## 7. 未解决项

1. 实机已跑通挂载、查名、建出、炸毁、拆除、关包（样例包第一次实机）。首轮 `ray_down=0` 是探针只在放置原点打竖直射线，而 L 形与内院楼的原点落在缺口 / 内院里（离线读回 MAD：屋顶三角形在、朝上、绕序同原版），已改探针。轴向与 yaw 的渲染 / 碰撞落地待 §4.1 的定向截图跑一次。
2. 碎块（v2）和每层一个部件 + 结构数据（v3，§1「部件」）已生成；逐层连锁坍塌的运行时在插件侧（docs/re/building-collapse-re.md §6.6）。SWOBJ 探针已按部件名工作，见 §4。
3. 带内院的和超过 16 角的轮廓仍是平顶（直骨架没做带洞的）；非矩形的双坡顶按四坡做。
4. 密集城区真实建筑只到几百米（§2 的栋数上限）。模板号是 u16，上限 65535；45 处里最多的见 §5.0，超出时 `streamworld_props.write` 拒绝，安装报错，不截断。
5. 贴图只有一个开间 × 一层的平铺，底层没有店面，屋顶没有设备。
6. 「耐久」和「风格」的阈值是粗估，要在实机调手感。
7. 联机：数据与文件的一致性见 §4.2；被毁状态的同步在运行时那一侧（docs/notes/streamworld-props.md §9）。都还没有双机实测。
