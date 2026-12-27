# 流式地形的实测地表分类

地表取样使用与高程相同的地理坐标。原版地图和没有地理数据的试验场保留各自的地表规则。自由坐标和已配置全球地理的地点可以读取可选文件 `EDF6VehicleCrew.worldcover.bin`，该文件与 `worldhires.bin`、`worldmap.bin`、`worldsurface.bin` 放在同一插件目录。

## 数据来源与覆盖

原始分类来自 [ESA WorldCover 10 m 2021 v200](https://doi.org/10.5281/zenodo.7254221)。© ESA WorldCover project 2021 / Contains modified Copernicus Sentinel data (2021) processed by ESA WorldCover consortium. [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)。本项目选取缓存的原始分块，重排文件索引，运行时映射到游戏材质。每个输出包附有来源网址、各图幅头部 SHA-256、分类瓦片数及许可声明。

本地验证样本来自 `worldmap/surface/raw/` 下 11 份 GeoTIFF 的稀疏字节缓存，包括日本部分地区、布拉格附近和摩洛哥沙漠部分地区。2026-12-27 的样本共 1,312 块、50,101,289 字节，SHA-256 为 `b231a2f7879e62203e599ac1aced9d797cfe672ebaff9ba986955c67795a22c4`。球面覆盖约 91,648.697 平方公里。按每度 12,000 格、球半径 6,371.0088 公里计算各瓦片经纬范围，在每个 3° 图幅边缘裁去填充行列。这个数字包括可能的无数据格和与预设测区重叠的地方。没有全球 10 米覆盖。

## 取样规则

1. 预设地点附近优先采用 EDWS 八米节点的分类，保留道路、水域和建筑用地信息。EDWS 的道路和水域还使用 [OpenStreetMap 贡献者的数据](https://www.openstreetmap.org/copyright)，依据 ODbL 1.0。
2. 未命中 EDWS 的分类时查可选 EDWC。按照原始栅格最近像元读取类别，避免在两个类别编号之间插值。命名地点远景保留原有水域掩码。
3. 缺包、图幅缺失、数据校验失败、类别未定义或无数据时，沿用已有地表规则。光学颜色在测区内取自 Sentinel-2，外部取自 NASA Blue Marble。陆地与海面辅助判断使用 ETOPO 2022。年度地类可能与不同日期的卫星影像不同，例如富士山顶可见白雪，2021 分类仍为裸地。
4. EDWC 只影响材质与相应地表反馈。它不改写 DEM、海拔基准、碰撞、地物位置或道路几何。读取缓存的风场查询不等待磁盘解码。

## 仅从本地缓存构建

输入目录包含 `manifest.jsonl` 以及 `raw/` 目录，来源为项目 `tools/worldmap_surface.py` 已缓存的 ESA WorldCover 数据。下例生成独立资产，不改安装目录。

```powershell
python -B tools/worldcover_cache.py D:/APP/edf6-models/worldmap/surface build/geo-local
```

工具检查 TIFF 头、WGS84 经纬格、2021 v200 图幅名称和每一段已存在原始数据的清单 SHA-256。它直接复制压缩字节，无需联网、全图解码或重新采样。输出采用 EDWC v1 小端序头部、按行列排序的稀疏索引、UTF-8 来源声明及原始 Deflate 分块。目录、署名与每块压缩数据均检查 CRC-32，解压后还检查 zlib 校验值。运行时最多缓存 8 个解压分类瓦片，像元缓冲总计 8 MiB，另有索引与线程局部的小区域缓存。

## 离线验证和临时挂载

设置 `EDF6_WORLDCOVER` 为该文件路径即可让 `tests/test_streamworld_surface.py` 增加对本地归档的读取和对照。没有实测包的环境仍可运行合成边界和损坏数据测试。

对现有离线测试命令追加 `--worldcover build/geo-local/EDF6VehicleCrew.worldcover.bin` 会使用同一次 `drive.place_file` 事务暂存。测试报告记录运行前、请求、实际及还原后的文件 SHA-256。运行前不存在的文件在结束时应恢复为不存在。地球试验场首条 `STREAMWORLD WorldCover` 日志给出 `ready`、`class`、`resolved` 以及原始取样 `rgb`。`class` 是 ESA 数据映射至游戏后的材质编号，-1 代表该点没有可用的原始分类。`resolved` 是综合 EDWS 与回退规则的最终材质编号。颜色属于地表采样，屏幕最终色彩还受游戏着色器、光照及后处理影响。

## 自动发现与安装包

`python -B tools/worldcover_cache.py --list` 只读本地清单、文件名和 TIFF 头，列出可用的图幅数、瓦片数及球面范围。生成时省去来源路径即可自动查找缓存，例如 `python -B tools/worldcover_cache.py build/geo-local`。显式配置 `EDF6_WORLDCOVER_CACHE` 时只查指定目录。否则先查 `EDF6_WORLDHIRES` 旁的 `worldmap/surface`，再按 `obj_model.model_roots()` 的顺序查各模型根目录中的同名子目录。没有匹配缓存时报告缺失并退出。

已有完整的开发者地形包暂存目录时，`python -B tools/worldcover_cache.py --refresh-index STAGED_WORLDMAP_HIRES_DIRECTORY` 先验证原有 v3 清单，生成可选 EDWC 文件，再调用 `tools/worldhires_pack.py` 的标准清单写入流程。旧包不需要 EDWC。只要清单列出该文件，检查大小和 SHA-256 的规则与其余地形文件相同，目标位置为 `Mods/Plugins/EDF6VehicleCrew.worldcover.bin`。这条命令不会修改游戏目录。

## 道路与建筑的来源和生命周期

自由经纬度模式下，EDWS 的 OpenStreetMap 矢量道路按原始分块边界裁切、反投影到当前世界，再贴合可破坏的四米三角地面。道路与标线是绘制层。人物、车辆的碰撞依然采用下方的流式地表。原始分块保留相邻路段供转角使用，裁切后同一段不会因跨边界在两个源块重复绘制。

已有地点建筑使用安装器从 [国土交通省 PLATEAU 三维都市模型](https://www.mlit.go.jp/plateau/) 或 [OpenStreetMap](https://www.openstreetmap.org/copyright) 轮廓生成的模型及碰撞。形状、外观的处理及来源条款见 `data/worldmap-sources.txt`、`pylib/building_plan.py`、`docs/notes/streamworld-buildings.md`。建筑数为各地点实际安装的模型数。游戏内的立面、层数与简化轮廓受现有建筑生成流程限制。

`tools/worldmap_buildings.py` 处理本机已经缓存的 PLATEAU、OSM 建筑数据，`tools/worldmap_surface.py` 处理道路、水域和覆盖，`tools/worldmap_hires.py` 处理 Sentinel-2、Copernicus DEM 及 ETOPO。运行时仅使用现有本地地理包。每个测区只在对应 `.STREAM` 的地点、测区和投影原点相符，且 `.PACKS` 列出的模型、碰撞与 `.PROPS` 大小和 CRC 均通过后启用。找不到数据时不生成假楼。现有数据没有覆盖全球建筑。

同一时间仅激活一份地点建筑目录。以当前位置为中心在 4096 米范围内寻找可用的最近测区。留在原中心 3072 米内时维持该测区，两区接近时需相距至少 512 米的优势才切换，离开至 6144 米且没有接续测区时释放。建筑和树林的实际分布取决于文档里的源范围。不能将上述切换距离当成建筑覆盖半径。

新测区准备期间，后台检查清单、重投影、解析私有索引和关联模型资源。原地物按既有原生卸载流程退出，等待实体、工作任务和渲染栅栏退完后在游戏线程交换表。快速折返的过期请求可丢弃。每个地物的状态编号由测区序号和原表内行号构成，保留返回时的损坏，不把不同城市的同一局部编号视为同一栋建筑。

## 两地离线复核

`tests/autopilot/streamworld_fringe_run.py` 使用 `--rows range:0 --earth-excursion` 时会设置千代田附近的起点，移动到池袋，回到千代田后快速往返一次。报告包含每段实机射线、脚底净空、近远模型、旧块释放，以及索引后台准备和游戏线程激活的耗时。`--earth-damage` 需搭配临时 `--crew`，仅在明确指定时要求原生探针在首次出发前对一栋建筑实施摧毁，再检查同一编号的事件、释放和回放。默认往返不调用摧毁探针。两种检查均仅用于离线临时任务。
