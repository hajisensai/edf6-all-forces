# 流式世界高清数据（任务地点周围的卫星图 + 高度）

用户 2026-12-14：「如果地图用更高清的地图会更好吗」「自动给任务地点周围做高清」「不一定一定要用卫星图吧，可以部分换成真的那种建模？」。
本文是数据管线的结论：数据源与许可、文件格式、体量、已知问题，以及「真实建模数据源」的调研（第 9 节起）。
工具 `tools/worldmap_hires.py`，库 `pylib/hires_format.py`（格式）/ `pylib/geoproj.py`（投影）/ `pylib/cogread.py`（COG 读取），
测试 `tests/test_worldmap_hires.py`。运行时（C++）还没接，本文只定数据。

## 1. 数据源与许可

原则：全自动下载、不要账号和密钥、许可允许在免费 mod 里再分发。查不到原文的写「未核实」，**未核实的不当作可用的根据**。

| 用途 | 数据源 | 取用方式 | 分辨率 / 投影 | 许可结论 |
|---|---|---|---|---|
| 影像 | Sentinel-2 L2A（AWS Open Data `sentinel-cogs`，us-west-2） | STAC `https://earth-search.aws.element84.com/v1/search`，取 `visual`（TCI，8 位 RGB COG）和 `scl`（场景分类，20 m），HTTP Range 只读用到的 1024 px 瓦片 | 10 m，UTM | Copernicus Sentinel 数据法律声明：免费、完整、开放，允许复制、分发、改编（读自声明 PDF）。署名 "Contains modified Copernicus Sentinel data [年份]"。AWS 登记页写 "free, full and open" |
| 高度（细） | Copernicus DEM GLO-30（AWS `copernicus-dem-30m`） | `https://copernicus-dem-30m.s3.amazonaws.com/Copernicus_DSM_COG_10_N35_00_E139_00_DEM/Copernicus_DSM_COG_10_N35_00_E139_00_DEM.tif`，1° 一块约 37 MB（3600×3600 float32，COG） | 1 角秒（约 30 m），WGS84 经纬度，EGM2008 高程 | 原文已读（2026-12-22）：[License-COPDEM-30.pdf](https://docs.sentinel-hub.com/api/latest/static/files/data/dem/resources/license/License-COPDEM-30.pdf)（"Licence for Copernicus DEM instance COP-DEM-GLO-30-F Global 30m Full, Free & Open"）。第 4 条允许复制、分发、公开传播、改编，第 5 条免费；第 6 条要求改编品带规定的声明和免责句、不得暗示获得认可，再分发者同样受约束。**可以进正式包**，声明全文见第 6 节 |
| 高度（粗） | ETOPO 2022 60 角秒（NOAA NCEI） | `https://www.ngdc.noaa.gov/mgg/global/relief/ETOPO2022/data/60s/60s_surface_elev_gtif/ETOPO_2022_v1_60s_N90W180_surface.tif`，465,969,062 字节，21600×10800 float32 | 1 角秒的 60 倍（约 1.85 km），含海底 | 原文已读（2026-12-22）：[NCEI 元数据](https://www.ncei.noaa.gov/access/metadata/landing-page/bin/iso?id=gov.noaa.ngdc.mgg.dem:etopo_2022)：美国境内不受版权保护，全球按 CC0-1.0 放弃权利；注明 "Not to be used for navigation"；要求引用条目。**可以进正式包** |

下载文件的 sha256 逐个写进 `manifest.jsonl`；ETOPO 整文件 sha256 `9d27d4b8ea8e76977e2988bca667d7c8fa68b927355feffcddd6b4875a7fd08e`。

不用的：

- **EOX Sentinel-2 cloudless**（拼好的无云图，本来最省事）：许可是 CC BY-NC-SA 4.0，商用另需 EOX 许可（RestrictedUse），且不允许再授权；逐年条款没找到。免费 mod 里再分发「改编后的数据」与 NC/SA 的关系说不清，不用。我们自己对 Sentinel-2 L2A 做云过滤合成，来源是 Copernicus 本身。
- NASA GIBS / Landsat：分辨率 30 m 以下或服务端渲染的瓦片，没有深入研究，未选。SRTM / GEBCO：Copernicus DEM 更新更准且已有 COG；GEBCO 与 ETOPO 同类，未选。均「未核实」，不依赖。

许可方面总的判断：三个数据源的许可原文都读过，允许在免费 mod 里再分发加工后的数据，条件是带上规定的声明。声明全文只有一份：`data/worldmap-sources.txt`（中英文），打包工具把它复制成两个数据文件夹里的 `SOURCE.txt`，`tools/build_release.py` 把它放进发布包的 `THIRD-PARTY-NOTICES.txt`，README 和发布包说明各有一段摘要。

## 2. 规格与取舍

- 每处约 40.96 km 方形（8×8 块，每块 5120 m，与游戏单位 1:1）。影像 10 m/px（一块 512×512 px），高度 32 m 节点（运行时 8 倍升到 4 m）。
- 与方案书的差异：高度原定 30 m 取 32 m（5120/32 = 160 整除；32 = 8×4 m，和 `streamworld_logic.h` 的 4 m 网格整倍）。
- 相邻 / 重叠的地点合并，不重复存：贪心合并，地点的 40.96 km 方形互相重叠、且合并后外接矩形不超过 20 块一边就并入一个站点（site）。站点矩形取整块。
  45 处 → **23 个站点，2428 块（63,649 km2）**（`python -B tools/worldmap_hires.py plan`）：
  合并的有 aokigahara 16×14（aokigahara、gotemba、hakone、higashifuji）、chiyoda 19×20（chiyoda、denenchofu、futako、hachioji、honmoku、ikebukuro、kanamachi、kasai、kawasaki、odaiba、omiya、shinagawa、shinjuku、takashimadaira、tama）、ichihara 16×12（ichihara、kujukuri、makuhari）、kyoto 14×16（kyoto、namba、umeda）、nasu 12×16（nasu、oya）；单独的 8×8 或 8×9：akiyoshi、aso、ergchebbi、fukuoka、hoshitoge、kamikochi、kirigamine、kurobe、minamialps、niigata、prague、ryusendo、sakae、sapporo、sendai、shirakawago、tojinbo、tokachi。
- 全球粗高度层：ETOPO 2022 60 角秒，供地点之间的区域和羽化带使用（见 5 节）。

## 3. 本地坐标

每个站点一个本地横轴墨卡托（WGS84，k0 = 1，中央经线 = 站点中心经度，Krüger n^6 级数），东 / 北向米。
`pylib/geoproj.py`：`tm_forward / tm_inverse`（经纬度 ↔ 本地米）、`utm_zone / utm_forward`（读 Sentinel UTM 瓦片用）、`site_to_geo / geo_to_site`。
站点内距离与游戏单位 1:1（比例尺因子 1，离中央经线 50 km 处与真实距离差约 0.01 %，可忽略）。
数据里只有「东、北、行 0 = 最北」。游戏世界的朝向定死为 **x = −(东 − e0)、z = 北 − n0、y = 海拔 − origin_y**（(e0, n0) 是地点位置取整到 4 m 的点，origin_y 是地点的整米海拔）：
依据是插件里已有的方位约定（`src/hud_map.cpp`、`src/combined_arms_logic.h`：+z 为北、−x 为东；世界是 y 向上的右手系，面朝 +z 时右手边正是 −x）。地面（`SiteGround`、`src/streamworld_site.h`）、真实建筑（`Placed.pos()`）都按这一条；`tests/test_streamworld_site.py` 的 Frame 用例拿 `pylib/worldmap.py` 的投影核对东西南北。

### 3.4 从 DSM 到地面

Copernicus DEM 是 DSM（含树和楼顶）。安装侧数据生成时（`tools/worldmap_hires.py ground`）用 `pylib/dsm_filter.py` 的渐进形态学滤波得到地面高度再打包；坡地按周围坡度放宽，山脊不被削平。

实测滤波前后的局部起伏（标准差，米）：sakae 3.11 → 1.49，新宿 12.3 → 4.5，千代田 13.8 → 8.6，品川 12.3 → 4.8，台场 11.1 → 2.2，池袋 10.2 → 5.0；山地 kamikochi 平均只削 0.04 m（p99 0.9 m）。
剩余误差：密集城区 30 m 像元里几乎没有露出的街面，整片仍约高 4 m（均匀偏高，不影响楼与地面的相对高度）。

## 4. 文件格式 EDWH v1（`EF6VehicleCrew.worldhires.bin`，小端）

随机访问：先读头和各表，再按 `(站点, bx, by)` 取一块。

### 4.1 头（64 字节，`<4s5I4Q2I`）

| 字段 | 类型 | 说明 |
|---|---|---|
| magic | 4s | `EDWH` |
| version | u32 | 1 |
| site_count | u32 | 站点数 |
| place_count | u32 | 地点数 |
| flags | u32 | bit0 = 有粗高度层 |
| reserved | u32 | 0 |
| site_off | u64 | 站点表偏移 |
| place_off | u64 | 地点表偏移 |
| coarse_off | u64 | 粗层记录偏移（无则 0） |
| credit_off | u64 | 署名文本偏移 |
| credit_len | u32 | 署名文本长度（UTF-8） |
| pad | u32 | 0 |

### 4.2 站点记录（104 字节，`<32s2d2i2I4IiI2Q`）

`id`（32 字节，NUL 填充）、`lat0`、`lon0`（double，本地投影原点）、`e_min`、`n_min`（i32，矩形西南角，本地米）、
`nx`、`ny`（u32，块数）、`img_m = 10`、`cell_m = 32`、`block_m = 5120`、`feather_m = 2560`（u32）、
`rim_bias_q`（i32）、`reserved`（u32）、`img_index_off`、`hgt_index_off`（u64，两张块索引表的偏移）。
矩形：东 `[e_min, e_min + nx*5120)`，北 `[n_min, n_min + ny*5120)`。

### 4.3 地点记录（`<32s2dIIdd`，64 字节）

`id`、`lat`、`lon`、所属站点序号（u32）、reserved、地点在站点本地坐标里的 `east`、`north`（double）。

### 4.4 块索引

每个站点两张表（影像、高度），`nx*ny` 项，行优先、`by = 0` 是最北一行：每项 `<QI`（绝对偏移 u64，字节数 u32）；大小 0 = 该块无数据（运行时显示全球底图 / 粗高度）。

### 4.5 影像块

512×512 像素、10 m、JPEG q85（4:2:0）。像素 `(i, j)` 的中心在：东 = `e_min + (bx*512 + i + 0.5)*10`，北 = `n_min + ny*5120 - (by*512 + j + 0.5)*10`。

### 4.6 高度块

163×163 个 u16 节点，32 m 间距、角点配准，覆盖「块前 1 个节点到块后 2 个节点」（这样双三次升采样不用读邻块）。
节点 `(c, r)` 在东 = `e_min + (bx*160 + c - 1)*32`，北 = `n_min + ny*5120 - (by*160 + r - 1)*32`。
值 `q`：高度 = `q/4 - 500` m（0.25 m 步长，范围 -500 … 15883 m）。
编码：每行做差分（模 65536），小端，zlib 9。

### 4.7 升采样（运行时必须逐位一致）

32 m 节点 → 4 m 样本，每格 8×8。Catmull-Rom 整数权重（×1024），`k` 为格内 4 m 步序号 0…7、半格数 `k/8`：

```
w(-1) = -k^3 + 16k^2 - 64k
w( 0) = 3k^3 - 40k^2 + 1024
w( 1) = -3k^3 + 32k^2 + 64k
w( 2) = k^3 - 8k^2                 (四个权重之和 = 1024；k = 4 → [-64, 576, 576, -64])
```

可分离：先横向再纵向，中间不取整；结果 `clamp((t + 2^19) >> 20, 0, 65535)`。`tests/test_worldmap_hires.py` 钉了一份结果的 sha256（`1fcbb3eb…739fa`），改权重就会红。
参考实现 `hires_format.upsample(q, p0x, p0y, nx, ny)`；运行时用 `int32` 完全够（最大值 65535×1024×1024 < 2^36 要用 int64，C++ 里用 `int64_t`）。

### 4.8 粗高度层与羽化约定

- 粗层记录 `<8I`：列数、行数、块边长 256、角秒 60、4 个保留；后接 `ceil(cols/256)*ceil(rows/256)` 项 `<QI` 索引。块行 0 = 最北，列 0 = 西经 180°。
  块内容为 int16 米，行内差分，zlib 9。采样：经纬度 → 60 角秒格 → 双线性（运行时定，不在数据里固定）。
  存的是 `coarse_transform` 的结果：海平面以下压到 -100 m（游戏里海是平的，深海噪声占文件大头），向下取整到 4 m 的倍数。
- **羽化带**：站点矩形内侧 `feather_m = 2560` m（半块）为过渡带。`feather_weight_q16(d_m)` = 距矩形边 `d` 米处高清的权重（smoothstep，0…65536，`d ≥ feather_m` 为 65536，`d ≤ 0` 为 0）。
  运行时高度 = `(coarse*(65536 - w) + hires*w) >> 16`；影像把高清块以同一 `w` 作透明度叠在全球底图上。
  `rim_bias_q`（i32，q 单位）= 矩形边缘一圈 `高清 - 粗层` 的平均偏差：高清层是 DSM（含楼和树）、粗层是地面，运行时可把粗层加上这个偏差后再混，免得边缘出台阶。
  （样本，q 单位：sakae 26 即 +6.5 m、prague 22 即 +5.5 m、sendai 66 即 +16.5 m——仙台一边是海，粗层在海岸附近偏离大。）

海底：粗层保留海底深度，游戏的地面取海面，负值按 0。

### 4.9 署名文本

头部 `credit_off/credit_len` 指向一段 UTF-8 文本（`worldmap_hires.CREDIT`），打包时写入；内容见第 6 节。

### 4.10 地图与地点绑定：`AF_PLACE_<ID>.STREAM`

STREAM v2 在 v1 头后加 `kind`：0 = 地块池（`AF_STREAM_RANGE`），1 = 真实地点（400 字节，`pylib/streamworld.py` `Place`）：基础地图名、站点 id、地点 id、e0、n0、origin_y、数据哈希、粗层坐标的两条 4 次多项式。

- **共用一份池**：一份池的 100 个 FMB 是 159.8 MB，连同地图共 289.0 MB；每个地点各装一份要约 5.8 GB。所以全部地点共用 `AF_STREAM_RANGE`，每个地点只装 400 字节。
- **底图的植株不长**（2026-12-23）：测试场底图的 FMB 植株表里有树 479 棵、低木 782、小物件 465、草花 157715 株，都在 ±1250 m 内、按测试场的高度长。共用底图时它们也长到了每个真实地点上：第 14、15 轮布拉格日志里，两棵树一棵埋进地面约 6.5 m，一棵悬空约 2.9 m，玩家和车会撞上。`src/streamworld.cpp` `GrowPlants` 接管两处对 `0x140570` 的调用（`0x13FF5A` 树和小物件、`0x13FFF1` 草），真实地点直接不长，其他图照原版。地点自己的树在 PROPS 里，不受影响。
- 任务脚本照常写 `PreloadMap("app:/Map/AF_PLACE_PRAGUE.mac", ...)` / `Map(...)`；插件在这两个原生函数入口把名字换成基础地图（`src/streamworld.cpp` `StreamWorldRedirect`）。
- 高度由后台线程按块从包里读（单地点约 0.85–1.2 MB、25 ms），不整份载入；读完才铺地。数据哈希覆盖该站点的全部高度块和用到的粗块，对不上就拒绝，不出地面，日志写原因。
- 粗层经纬度换算在安装侧拟合成多项式（最大误差 2.3e-7 格，约 0.4 mm），运行时只用加乘，各机结果相同。
- 联机：TDIG 的房间数据哈希 = 地点 STREAM + 基础 STREAM；房间指纹 `AF_TERRAIN` 覆盖全部 `*.STREAM` 和包的各表，不同就进不了房（当前协议号见 `src/mod_room.h`）。
- 物理世界：流式地图载入时自动按 ±65636 m、真实地点按 ±20580 m（数据范围加余量）重建（`src/bigworld.cpp` `BigWorldForMap`），其它地图回到原版 ±3000 m。
- 安装：`tools/worldhires_pack.py`，数据来自模型包的 `worldmap_hires` 目录（不在仓库里）。索引第 2 版起还列出地表包和各地点的植被（第 10 节）；缺任何一个地点的 PROPS 就不写索引。

## 5. 体量与时间

实测三处（`build`，4 路并发、每请求间隔 ≥0.05 s、断点续传，缓存的 Range 不重复下载）：

| 站点 | 块数 | 耗时 | 下载（请求数） | 影像产物 | 高度产物 | 备注 |
|---|---|---|---|---|---|---|
| sakae（名古屋，日本城市） | 8×8 | 334 s | 171.1 MB（462） | 5.5 MB | 1.30 MB | 4 个 DEM 瓦片约 148 MB；合成选 4 景，≥2 次有效观测占 99.4 % |
| prague（国外） | 8×8 | 334 s | 139.8 MB（686） | 3.7 MB | 1.35 MB | 2 个 DEM 瓦片 |
| sendai（沿海） | 8×8 | 228 s | 81.7 MB（388） | 3.3 MB | 1.40 MB | 2 个 DEM 瓦片，东侧是海 |

粗层（全球一份，3655 块 256×256）：**48.0 MB**（实测；第一版不压海底是 207.9 MB，超预算，改为海底压到 -100 m、4 m 步长）。三站点 + 粗层打包成 64.7 MB（`pack` 实测，`Pack` 读回高度块、影像块、粗块均正确）。

外推到 45 处（23 站点 / 2428 块）：

- 影像约 86 KB/块 → 约 **209 MB**（城市多的块偏大，沙漠、海偏小）；高度约 20 KB/块 → 约 **49 MB**。
- 粗层：**48.0 MB**（实测，全球）。
- 合计约 **306 MB**（209 + 49 + 48），在 500 MB 预算内；还剩约 190 MB 余量，可用于 JPEG 质量提高或第 9 节的建筑 / 土地覆盖数据。
- 时间：每块 3.6–5.2 s → 2428 块约 **2.5–3.5 小时**；下载约 **3–6 GB**（DEM 瓦片多站点共用，只下一次）。主要耗时是影像 COG 的 Range 请求，不是 CPU。
- 全部 45 处**没有下载**，等确认方案再跑（8 节）。

## 6. 署名文本（README / 关于页）

全文在 `data/worldmap-sources.txt`。各许可要求的原句：

```
produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH 2014-2018 provided under COPERNICUS by the European Union and ESA; all rights reserved
The organisations in charge of the Copernicus programme by law or by delegation do not incur any liability for any use of the Copernicus WorldDEM-30.
Contains modified Copernicus Sentinel data (Sentinel-2 L2A).
NOAA National Centers for Environmental Information. 2022: ETOPO 2022 15 Arc-Second Global Relief Model. https://doi.org/10.25921/fd45-gt74
© OpenStreetMap contributors（ODbL 1.0，https://www.openstreetmap.org/copyright）
出典：国土交通省 PLATEAUウェブサイト（https://www.mlit.go.jp/plateau/）「3D都市モデル」を加工して作成
```

ESA WorldCover 的署名（第 10 节的地表一律用到它）2026-12-22 对过官方页 `https://esa-worldcover.org/en/data-access`：许可 CC BY 4.0，页面要求的原文是

```
© ESA WorldCover project 2021 / Contains modified Copernicus Sentinel data (2021) processed by ESA WorldCover consortium
```

引用条目：ESA WorldCover 10 m 2021 v200，DOI `https://doi.org/10.5281/zenodo.7254221`。它和 OSM 的署名写在地表包自己的署名段（`tools/worldmap_surface.py` `CREDIT`），安装器安装时也打印（`tools/worldhires_pack.py`、`tools/worldbuildings_pack.py`）。

## 7. 运行命令

```
python -B tools/worldmap_hires.py plan                        # 站点与块数
python -B tools/worldmap_hires.py coarse                      # 下载 ETOPO 并切出粗层（465 MB，一次）
python -B tools/worldmap_hires.py build sakae prague sendai   # 站点或地点 id，按站点下载并生成
python -B tools/worldmap_hires.py rim sakae                   # 粗层重做后重算 rim_bias_q
python -B tools/worldmap_hires.py ground all                  # DSM 滤成地面高度（3.4 节）
python -B tools/worldmap_hires.py pack [OUT]                  # 所有已建站点 + 粗层 -> 包、各地点的 STREAM 和索引
python -B tools/worldmap_hires.py preview sakae [DIR]         # 影像 + 等高线 PNG
python -B tools/worldmap_bldg_sample.py plateau sakae         # 9 节的真实建筑小样（PLATEAU）
python -B tools/worldmap_bldg_sample.py osm prague            # 同上（OSM, Overpass）
```

`--dir` 默认 `D:\APP\edf6-models\worldmap\hires`（原始下载、站点产物、粗层，都在仓库外）。下载来的数据一律当不可信数据：只按图像 / 栅格解析，读它们的临时脚本用 `python -I`（仓库自己的工具不能加 `-I`，它依赖脚本目录导入 `_paths`）。
离线测试：`python -B -m unittest tests/test_worldmap_hires.py`（经纬度投影、格式往返、定点升采样确定性、重叠合并、合成 COG 读取，22 项）。

合成算法（每站点）：STAC 搜约 20 个月、云量 < 40 % 的景；SCL 有效类 {2, 4, 5, 6, 11}（暗区、植被、裸地、水、雪）；贪心至多 5 景直到 ≥99 % 像素被有效观测 ≥2 次；逐像素取中值；再重投影到站点本地 10 m 格。

## 8. 已知问题与待办

1. **10 m/px 近地面是糊的**（道路、建筑只有几个像素），所以影像只作底色和远景；近处的细节层、道路、水面、树见第 10 节。
2. **云和阴影**：中值合成压掉大部分云，仍可能残留薄云和云影（sendai 预览里可见零星白斑）；合成时 SCL 把云阴影类（3）排除了，薄雾（卷云，10）也排除，仍有漏判。选景偏冬季时太阳低、阴影长（sakae 选了 11 月一景）；没有加季节约束。
3. **影像与高度对不齐**：影像是 UTM 10 m 配准，DEM 是经纬度；两者的配准误差各自约 10 m 量级，大建筑 / 山脊处肉眼会有错位。DEM 是 DSM，安装侧已滤成地面（3.4 节），密集城区仍约高 4 m。
4. **海**：DEM 在开阔海面缺块，按 0 m。海岸接缝已修：rim_bias 只加在陆地上（16 m 以上加足，往下按高度减到 0），海面不再抬高；原来 sendai 沿岸会立起约 16.5 m 的墙。
5. **极地 / 高纬**：投影、UTM 区在 ±84° 以外失效；45 处里没有。高纬 DEM 的东西向分辨率下降，同样不涉及。
6. **瓦片接缝**：Sentinel 景之间不同日期的色差、UTM 区交界处两景拼接会留下细缝；DEM 1° 瓦片边界各复制 1 像素，边缘节点会有 ≤1 个 30 m 像元的平移。
7. **ETOPO 的海岸**：粗层 1.85 km 一格，海岸线、狭长湾和岛会被抹掉，只用于远处和过渡带，不用于近景。
8. 粗层与 Copernicus DEM 的许可原文：已读（第 1 节），数据进正式包（`RELEASE_MODELS` 的 `worldmap_hires`、`worldmap_buildings`）。
9. z 轴朝向：已定死并有测试，见第 3 节。
10. 站点合并导致的巨站（chiyoda 19×20 = 380 块）一次 `build` 时间长；`build` 对已存在的块可续跑，但没做并发多站点。

## 9. 真实建模数据源（用户 2026-12-14：不一定要卫星图，可以部分换成真的建模）

### 9.1 数据源与许可

**PLATEAU（日本国土交通省 3D 都市模型）**

- 许可：站点政策 `https://www.mlit.go.jp/plateau/site-policy/`：内容适用公共データ利用規約（第 1.0 版，PDL 1.0；2026-12-22 重读），「与 CC BY 4.0 兼容」（原文：「クリエイティブ・コモンズ・ライセンスの表示4.0 国際ライセンス…と互換性があります」）。必须注明出处，示例「出典：国土交通省 PLATEAUウェブサイト（当該ページのURL）」；**加工后必须写明是加工物、不得说成国交省作成**；G 空间信息中心上的 3D 都市模型，著作权归各自治体；有的数据可能适用测量法。我读到的是政策页本体，条文细节（测量法对再分发的影响）**未逐条核实**。
- 获取：匿名 S3 `https://gic-plateau-op.s3.ap-northeast-1.amazonaws.com/main/data/3d-tiles/bldg/<市code>/<区code>/{notexture,texture,low_resolution}/tileset.json` + `data/dataN.b3dm`；目录 API（无需 key）`https://api.plateauview.mlit.go.jp/datacatalog/citygml/m:<6 位 3 次メッシュ>` 列出该网格里的城市、年度、CityGML zip 和每个 3 次メッシュ的建物文件（`maxLod`、`features`、`lod0…4`、`fileSize`；字段可能缺）。
- 内容：建物 LOD1（拉伸体）/ LOD2（带屋顶形状，部分有壁面），有的城市有贴图；属性里有计测高度、地上层数、用途、建物 ID。
- 体量（名古屋市中区实测，含 sakae）：无贴图 3D Tiles 47.9 MB（约 13 km2，约 3.6 MB/km2），带贴图 161.1 MB，低精度 64.7 MB。其他城市的贴图有无**未核实**。
- 范围：日本主要城市（扩展中，年度不同）。覆盖到区 / 市边界为止。

**OpenStreetMap（全球）**

- 建筑轮廓 `building=*`，高度 `height` / `building:levels`，另有道路、水体、林地、草地。Overpass API 匿名可取（要克制频率）。
- 许可 ODbL 1.0，署名 "© OpenStreetMap contributors"。**对 mod 里发行的生成模型的真实含义**（非法律意见）：osmfoundation 的 Produced Work 指引：成品「以提取原始数据为目的」的是数据库，否则是 Produced Work；Produced Work 可用任意许可，但「底层数据库也必须公开」（ODbL 4.6）；基于 OSM 改造出的派生数据库要在 ODbL 下提供，改动要公开（share-alike）。3D 模型是否算 Produced Work 指引里没提。实际做法按两种解释都满足（2026-12-22 对过 [ODbL 原文](https://opendatacommons.org/licenses/odbl/1-0/) 4.2–4.6 条）：随包发的不是模型，而是加工后的派生数据库本身（`AF_PLACE_*.BLDG` 和地表包里的道路、水面），文件和 `SOURCE.txt` 都写明按 ODbL 1.0 提供；格式和生成脚本在公开仓库；模型由玩家的安装器在本机生成。大体积数据不进公开仓库，派生数据库的公开位置就是发布包 / 模型包本身。
- 要注意：打进 mod 安装包的建筑**不要再声明成自家独占许可**。

**ESA WorldCover 10 m（v200，2021）**

- 全球 10 m 土地覆盖（树、灌木、草地、农田、建成区、裸地、雪冰、水、湿地、苔原、红树林）。许可 CC BY 4.0（AWS 登记页和 ESA 下载页）。
- 匿名 S3 `https://esa-worldcover.s3.eu-central-1.amazonaws.com/v200/2021/map/ESA_WorldCover_10m_2021_v200_N33E135_Map.tif`（3°×3° COG，EPSG:4326，实测 HEAD 200，36.7 MB）。
- 署名原文已核实（见 6 节）。

**明确不用：商业倾斜摄影 3D Tiles（Google Photorealistic 3D Tiles 等）**

- Google Map Platform 政策页原文：「you must not pre-fetch, index, store, or cache any Content except under the limited conditions…」；离线使用被禁止（"Offline uses"）；「Don't create content based on Google Maps Content」，其举例就含「build 3D or terrain models」；也禁止在服务之外再分发（「redistribute Google Maps Content outside the Services」）。所以既不能预抓取成包，也不能把它转成模型随 mod 发。
- 其他商业摄影测量瓦片（Cesium ion 托管的商用图层、Bing 等）没有逐一调查，**未核实**，同样不用。

### 9.2 45 处能用到哪一档

分档依据：PLATEAU 目录 API，以地点为中心 3×3 个 3 次メッシュ（约 3.4 km 见方）里的建物文件：一半以上要素是 LOD2 → LOD2；有的网格是 LOD2、其余 LOD1 → LOD1+（混合）；只有 LOD1 / 未标 LOD2 → LOD1；日本之外或没有覆盖 → 仅 OSM。「几乎没有」指连 OSM 在乡村也基本没建筑（如沙漠 ergchebbi、山区 kamikochi、kurobe 等）。
（`features` 字段缺的网格按 LOD1 记，所以 LOD1 档是下限。）

| 档 | 数量 | 地点 |
|---|---|---|
| PLATEAU LOD2 为主 | 3 | chiyoda（9/9 网格，7384/9821 要素 LOD2）、kyoto（7/9，20997/32019）、odaiba（8/9，1228/1494） |
| PLATEAU LOD1 + 部分 LOD2（混合） | 14 | denenchofu、fukuoka、futako、hachioji、ikebukuro、kanamachi、kasai、namba、omiya、shinagawa、shinjuku、takashimadaira、tama、umeda |
| PLATEAU 仅 LOD1（或未标） | 10 | gotemba、hakone、honmoku、kawasaki、kirigamine、niigata、oya、sakae、sapporo、sendai |
| 仅 OSM / 几乎没有（PLATEAU 无覆盖） | 18 | akiyoshi、aokigahara、aso、ergchebbi、higashifuji、hoshitoge、ichihara、kamikochi、kujukuri、kurobe、makuhari、minamialps、nasu、prague、ryusendo、shirakawago、tojinbo、tokachi |

（sakae 的实采显示：目录标 LOD1 的格子里，下载到的 b3dm 实际 LOD1、LOD2 混有，见 9.3，所以 LOD1 档的实际质量可能高于标注。）
这 18 处的 OSM 建筑数只拿到零星几处（Overpass 公共服务当时频繁 502 / 超时，批量统计没跑完，不再硬等）：2 km 见方内 akiyoshi 236 栋（way 数）、aso 1 栋、prague 2596 栋（9.3 节，城区）。结论只能是：乡村和山区地点的 OSM 建筑量级是个位数到几百，远低于城区，「仅 OSM」档的负担不是问题，问题是数据太少；要精确数，需用 Geofabrik 的日本 / 欧洲 PBF 提取本地统计（未做）。

### 9.3 实采小样

**日本城市样本：sakae（名古屋市中区，中心 35.170N 136.908E，2 km × 2 km）— PLATEAU 无贴图 3D Tiles**

- 下载 81 个 b3dm（26.7 MB，是中区无贴图集的一部分）。
- **4876 栋建筑（1219 栋/km2）**，**178,308 个三角形（44,577 个/km2，平均每栋 36.6 个）**。
- 有「计测高度」4824 栋，有层数 3948 栋；高度中位数 17.0 m，p90 38.0 m，最高 178.8 m。LOD1 / LOD2 混有（30 瓦片抽样：LOD1 1948，LOD2 728）。
- 无贴图（只有白模）。样本框东北角在东区，不在中区文件里，所以那一片没有建筑。
- 脚印和 Sentinel 影像对得很好。预览：`C:\Users\wrds\AppData\Local\Temp\claude\s\523709478845\scratchpad\hires-preview\bldg_plateau_sakae.png`（按高度着色的脚印叠在影像上）。
- 解析要点：b3dm 头 `<4s6I`（version、总长、feature table JSON / bin、batch table JSON / bin）；其后是 glb；RTC 中心在 glTF 扩展 `CESIUM_RTC`（feature table 里没有）；顶点是相对 RTC 的 ECEF 偏移；batch table 里有二进制属性（`byteOffset`、`componentType: DOUBLE`，如计测高度）和 JSON 数组（建物 ID、地上階数、用途、_lod）。

**国外样本：prague（2 km × 2 km）— OSM（Overpass，只取 way）**

- **2596 栋（649 栋/km2）**，估算三角形约 **108,910 个（27,228 个/km2，平均每栋 42）**（每边 2 个墙三角形 + 屋顶扇形三角化的估算）。
- 高度来源：`height` 标签 77，`building:levels` 1906，都没有只能取默认值（7 m）613。
- 另有道路 5651 条 243.3 km，水体 43 条，林地 / 草地 252 条。Overpass JSON 6.65 MB。
- **只取了 way，没取 relation（多边形建筑）**，布拉格老城里有很多 relation，所以建筑数偏少。
- 预览：`C:\Users\wrds\AppData\Local\Temp\claude\s\523709478845\scratchpad\hires-preview\bldg_osm_prague.png`。

### 9.4 对游戏负担的判断

读了 `docs/notes/map-import.md` 和 `docs/plans/plan-2026-11-29-map-redesign.md` / `docs/feedback/feedback-2026-12-08-building-collapse.md`：

- 导入端：glTF / glb，1 单位 = 1 m，Y 向上；`GROUND_*` / `COL_*` / `NOCOL_*` 命名，材质 `MAT_<name>`（map.json）；地面按 `ground_step` 采样成高度网格再烘成 FMB 地形块，**地形层最多 15 种、每个网格点一层、不混合**；贴图缩到 2 的幂、最大 2048；相同网格按指纹实例化（100 栋相同的楼共用一个网格，每个实例约 100 字节）；开口边会被标记；导航网格 Recast 用完整碰撞三角形烘。
- 破坏：选了方案 B（安装期预碎裂）：原版的 `_hk.mdb` 预碎片 + 插件的运动层。生成的楼没有碎片数据；LOD1 盒子也没有碎片。
- **负担**：城区约 1200 栋/km2、约 4.5 万三角形/km2。一座 40 km 见方的站点的城区部分若全量转换，是几十万栋、上千万三角形，碰撞与导航烘焙不可能全量做。实例化对「每栋形状都不同」的真实楼基本没用。所以真实建筑不能铺满，只能**一圈**（任务地点周围若干 km）。
- 与现有流程的缺口：
  1. 脚印 → 网格的生成器（拉伸、屋顶；OSM 没有屋顶数据只能平顶 / 简单坡顶）还没有。
  2. 生成楼的预碎裂数据没有；LOD1 盒子要么不可破坏，要么用统一的碎裂模板（需要设计）。
  3. 逐楼碰撞 / 导航烘焙成本（约 1200 栋/km2）没有评估；需要按块流式加载、卸载 mdb / 碰撞。
  4. 白模没有贴图：需要按用途 / 层数 / 地表类别的材质方案（材质层最多 15 种）。
  5. 道路、水体、林地没有现成的导入通道（道路可以作为地面材质层或贴花；水体要接水面实体；林地要接植被刷）。
  6. 数据的下载、发行：PLATEAU / OSM 的体量和许可（OSM 的 ODbL）要决定是在安装器里现取还是随包。

### 9.5 建议的分层

1. **正中**：原版任务地图（原样，不改）。
2. **外一圈**：真实建筑圈（半径约 1–2 km，LOD1/LOD2 白模或简单贴图，可破坏性按预碎裂模板）。优先 chiyoda / kyoto / odaiba（LOD2）和 PLATEAU 覆盖的城市；国外和无覆盖的地点用 OSM 脚印（平顶，高度取标签或默认）。
3. **再外**：地形，地面材质按 WorldCover 土地覆盖选（草 / 林 / 农田 / 裸地 / 建成区 / 水 / 雪），高度用本文的 4 m 升采样高度；树用 WorldCover 的树类做植被刷。
4. **最外**：卫星影像作底色（10 m/px），在远处和羽化带里和粗高度一起提供。

近地面的清晰度由第 2、3 层负责，卫星图只管远景和底色（见 8 节第 1 条）。

## 10. 地表外观：材质、水、道路、植被、远景（2026-12-22，离线验证，未实机）

生成 `tools/worldmap_surface.py`（纯计算在 `pylib/worldsurface.py`），运行时纯逻辑 `src/streamworld_surface.h`，画法 `src/streamworld.cpp`，渲染块结构见 `docs/re/streamworld-re.md` 第 13 节。

### 10.1 地表包 EDWS（`EDF6VehicleCrew.worldsurface.bin`）

每个地点两部分，块压缩、带 CRC，布局写在 `pylib/worldsurface.py` 开头：

| 部分 | 范围 | 内容 |
|---|---|---|
| 近块 | 12 × 12 块（±6144 m） | 8 m 一格的类别和水深、32 m 一格的影像颜色、经过该块的道路折线 |
| 远景格 | ±24576 m | 64 m 一格的水 / 陆和影像颜色 |

同样的输入两次生成逐字节相同。地点哈希进流式联机的数据哈希，包的各表进房间指纹；数据不同的机器进不了房。

### 10.2 材质

- 12 个类别：树下、灌木、草、农田、建成区、裸地、雪、水、湿地、苔原、沥青、标线。WorldCover 的每个代码都有对应类别；产品没有瓦片的地方（代码 0）是开阔海。没定义的代码直接报错。
- 每个类别一张程序生成的细节纹理，乘以四种色调（黑、白、橙、绿；水用蓝）。格角的四个权重混出影像颜色，所以**每个地点不带自己的贴图**，任何颜色都用同一套约 14.9 MB 的纹理。
- 一格最多混两个类别；三类相交时第三类的格角保留颜色、换成前两类的细节。
- 挖深超过 0.3 m 或坡度超过 0.75 的地方显示成裸土。
- 测试场没有地点数据，按程序噪声分草地和裸地。

### 10.3 水

- 水域 = OSM 水面、河道，加 WorldCover 中宽过一两格的水（单格的多半是楼影）。
- 水底离岸 8 / 16 / 24 m 处深 0.4 / 0.8 / 1.2 m，步兵都能蹚过。水底就是碰撞用的地面，各机整数相同。
- 水面 = 原地面高度减 0.15 m；岸上的格点取相邻水格的最低值，水面因此水平伸进岸里，不会露边。
- 地面是单层高度场，**桥做成堤坝**：桥下不通水，也不能从桥下穿过。隧道和地下水道不画。
- 水只有外观和水底，没有浮力、减速或水花。

### 10.4 道路

- OSM 矢量按等级取宽度（有 `width` 标签时用标签），铺装和土路分开，主次干道有虚线中线。
- 路面沿地面的每个三角形切开再抬高 0.06 m（标线 0.09 m），任何点到地面的距离就是这个数。弹坑把路一起带下去。
- 道路没有自己的碰撞，也不削平地形：陡坡上的路会跟着地形横向倾斜。

### 10.5 植被

- WorldCover 树类里每 36 m 一处，范围是地点周围 ±2400 m。能放下时是 4–5 棵的树丛，放不下时是单棵；阔叶、针叶各三种单棵和两种树丛。
- 树丛按坡度分三档模型，树脚离地面不超过 2.5 m（树干向下多留了一截）。坡度超过约 41° 只有单棵。
- 每根树干都不在水里，离路边和楼墙至少 3 m。
- 逐个外环判断一个点在不在楼里（地图上的楼和计划里的楼常叠在一起；以前合起来数奇偶，进了两个等于没进）。2026-12-23 重做了全部 45 处：219158 个对象、812109 根树干，在楼里的 0 根，离楼墙不到 3 m 的 0 根（用 shapely 另行核对；旧数据是 41 个对象、连丛里的共 91 根）。
- 任务点位避开的是每一根树干（`worldsurface_trees.trunks`），不是树丛的中心：丛里的树离中心有好几米，旧点位因此有 2 处坦克离树干比自身半径还近。
- 模型包里是每个地点一份对象表 `AF_PLACE_<ID>.WOODS`；安装器把它和建筑合成一份 `.PROPS`（docs/notes/streamworld-buildings.md「安装」）。
- 走 `.PROPS` 的单栋 / 远景合并管线（`docs/notes/streamworld-props.md` 第 8 节），树干有碰撞，轮廓登记成 AI 障碍。一个树丛是一个对象，打倒时整丛一起倒。
- 近处的树模型所有地点共用一个包 `EDF6WOOD_TREES`；远景合并包每个地点一份 `EDF6WOOD_<地点>_<nn>`。

| 地点 | 对象 | 500 m 内最多 | 最密的块 | 远景组 | PROPS |
|---|---:|---:|---:|---:|---:|
| prague | 3533 | 408 | 437 | 670 | 2.65 MB |
| sakae | 741 | 241 | 247 | 204 | 0.81 MB |
| sendai | 2492 | 548 | 648 | 456 | 1.83 MB |
| kurobe（45 处中最多） | 16020 | 607 | 821 | 1079 | 4.73 MB |

实测最密的块 829 个对象（shirakawago），低于 `docs/notes/streamworld-props.md` 第 6.1 节荣的楼（1678 栋一块）。楼和树装在同一份表里，两者相加：各地点合计见 docs/notes/streamworld-buildings.md §5。

### 10.6 远景

- 地块池最后 5 块不参与铺地，改画远景：玩家周围 4 块 8192 m（32 m 一格）和 1 块 32768 m（128 m 一格）。中心按 4096 m 一步移动，离中心超过 3072 m 才重建，每帧最多建一块。
- 被近块（或更细的远景块）盖住的部分隐藏；每片四周有裙边，相邻精度之间没有缝。
- 高度取自粗高度加**改动表**：大坑在远处也看得见；直径不到半格的坑略去。远景没有碰撞。
- 地面改动覆盖到远景块时，该块重建。

### 10.7 占用估算（离线算出，未在游戏里量过）

| 项 | 显存 | 常驻内存 |
|---|---:|---:|
| 细节纹理 | 14.9 MB | 0 |
| 95 块近地面的材质格、水、路（sakae，满员） | 约 263 MB | 0（建完即放） |
| 95 块近地面的顶点 | 约 159 MB | 0（建完即放） |
| 5 块远景 | 约 37 MB | 0（建完即放） |
| 池 FMB（100 个，各 0.93 MB） | – | 约 93 MB |
| 地表包中当前地点的数据 | 0 | 1.1–2.6 MB |
| 树的共用模型（解压后） | 1.5 MB 以内 | 1.5 MB |
| 树的远景合并包（解压后） | prague 6.9 MB，sakae 1.4 MB，最多 36.8 MB（aokigahara） | 同左 |
| 植被的 PROPS | 0 | 至多 4.7 MB |

地面这一块换材质前，池 FMB 自带的材质格约 520 MB、文件 159.8 MB，所以总量比原来低。树的远景低模是全地点同时在场的上限，实际随铺着的块增减。

离线实测的单块生成时间（后台线程，本机满载时会更长）：prague 平均 10.6 / 最大 19.4 ms，sakae 14.8 / 36.1，sendai 10.2 / 16.7，远景块 7–9 ms。游戏线程的上传耗时没有数据，要看实机的 tick p99。

磁盘（45 处全部）：地表包 91.0 MB、植被模型包约 137 MB、WOODS 约 10 MB，连同高度影像包 236.5 MB 共约 459 MB（2026-12-22 重打：树避开建筑，`.PROPS` 改在安装时生成）。都在仓库外的模型包目录。

### 10.8 命令

```
python -B tools/worldmap_surface.py fetch all                  # 下载 WorldCover 和 OSM，可中断续跑
python -B tools/worldmap_surface.py pack all                   # 地表包，写进模型包目录
python -I tools/worldmap_buildings.py pack all                 # 各地点的建筑数据（docs/notes/streamworld-buildings.md §2）
python -B tools/worldmap_surface.py woods all                  # 植被（避开上一步的楼）、远景合并包和索引
python -B tools/worldmap_surface.py preview prague sakae sendai --out DIR   # 每处四张图
```

只重做树（改了植被规则，或 `pylib/building_gen.py` 的 `VERSION` 变了：`.WOODS` 里记着版本，不同就报 `the tables differ in version`；地表包和建筑数据不用动）：

```
python -B tools/worldmap_surface.py woods all                  # 全部地点的 .WOODS、EDF6WOOD_* 远景包和索引
python tools/bigworld_plan.py plan                             # 任务点位避开新的树，写 edf5campaign/places.json
python tools/bigworld_plan.py thumb                            # 地点图片，写 edf5campaign/places.rab（要 build/streamworld_surface_check.exe）
python tools/pack_release_overlays.py                          # 只有 world-woods 和装索引的 world-places 会变；新 zip 上传后再合并清单
```

然后重新安装地点：`.PROPS`、导航网格和任务脚本都是安装时按 `.WOODS` 生成的。

预览用插件同一份网格代码（`build/streamworld_surface_check.exe`）生成几何，再离线光栅化：全图、斜视、地面视角、远处大坑。颜色取每格平均色，不含细节纹理和游戏光照；楼只是示意的方盒。

### 10.9 已知限制

- 远景在 32 m 一格处能看出格子；影像偏黄的裸地、建成区会显得橙褐。
- WorldCover 是 10 m 分辨率，树种不可知：阔叶 / 针叶由程序按位置分配。
- `±2400 m` 以外没有树的模型，只有树林的地面颜色。

## 11. 导航网格（2026-12-22，离线验证，未实机）

`pylib/placenav.py`，在玩家机器上由 `tools/worldbuildings_pack.py` 随建筑一起生成：`AF_PLACE_<ID>.NAVMESH_H.HKT`（士兵大小，世界 0）、`.NAVMESH.HKT`（大型单位，世界 1）和各自的 `.NVMD`。文件外壳取自玩家自己的 `Root.cpk`，不进模型包。

- 范围是地点中心 ±2048 m，分成 256 m 见方的小节。地面是 4 m 高度场，所以直接做直角三角剖分（RTIN），不体素化：相邻三角形天然共边，没有裂缝。单条边中点的误差上限为士兵 1.25 m、大型 2.0 m，累计不超过两倍。
- 坡度超过 45° 的格不可走；大型单位再向外让一格；与外界不通且小于 384 平方米的孤岛去掉。水面可走（水底最深 1.2 m）。
- **楼和树切进网格**（2026-12-22）：每个物件的占地（外扩单位半径）沿轮廓切开面，面标成它自己的组，记录号＝它在 `.PROPS` 里的序号。取舍看外扩后的轮廓碰没碰到 ±2048 m 方块，不看中心：中心在界外、墙伸进来的楼也切（底高取界内最近一格）。楼按计划里自己的外环切（`building_plan.outlines`，按站位对上物件；拆成凸块），树等没有外环的才用占地外盒。2026-12-23 前楼也用外盒：L 形楼的凹口、退进去的墙角被算成楼的地面，而代价只在**进入**组的面时收（`0xF1440` 看的是将进的面，不看来的面），站在凹口里的人出组不付钱，得到的路径直接穿墙，人就顶在墙上走不动（SAKAE 5065581222773163322：从凹口出发的 3 条路径穿墙 5～10 m，改后 0）。外扩的 0.3 m 边仍属于组，与原版一样；实机卡住的人离墙线 0.37～0.46 m，在边外。把边和墙内分成两圈试过：面数乘起来，网格涨到 27 MB、烘焙 1 分多钟，没采用。`building_plan.outline` 在 2026-12-23 前把楼转了 180°（`Placed.yaw` 是模型的朝向，已含 `_p3` 的半圈），L 形楼因此全错位，任务落点（`tools/bigworld_plan.py`）有 11 个地点贴着或落进真楼，都已重算。原版寻路对进入一个关着的组的边加收「组高度 × 单位系数」的代价（`docs/re/aiworld-re.md`），所以高度字段就是过路费。原版填的约等于楼高；这里取 max(楼高, 所在一排的凸包周长 / 2)，间隙小于单位直径的物件算一排——否则绕一长排矮楼比穿过去贵，路径会穿楼。物件被毁时运行时打开它的组（`0xEC160`）。
- 实测 SAKAE：2465 个物件，士兵网格 2374 组、大型 2368 组，整份烘焙约 21 s，HKT 11.0 / 11.3 MB（按外盒切时 9 s、6.5 / 6.8 MB；那时抽样 10 条过楼路线 0 条穿楼，起点都在街上，没抽到凹口）。已安装的地点要重新安装才有新网格。
- 2026-12-24：地面标材质 1（路面，每米价格 1；原来是 0，每米 4，寻路几乎铺满全图），面切到不超过 8 条边。SAKAE 13.4 / 14.2 MB，烘焙 14 → 28 s；45 处合计约 890 → 1310 s（单进程处理器时间量级，三个进程并行时约 7–8 分钟）。来由和 45 处的实测见 `npc-navmesh-re.md` §8。
- 弹坑不改网格，与原版地图上的弹坑相同。
- 只有房主跑 AI，所以这几个文件不在 `.PACKS` 清单和房间指纹里。
- 离线用例 `tests/test_placenav.py`。
