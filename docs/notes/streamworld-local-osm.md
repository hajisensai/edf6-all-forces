# 自由地理起点的本地道路、水面与可破坏建筑

在离线基础试验场 AF_STREAM_RANGE，安装好的测区之外也可以挂载一处本地 OpenStreetMap 街区。生成器使用本机保存的真实 Overpass 数据和 EDWG 高程，不会发出网络请求。范围外继续使用已有地形、影像和地表分类。生成器和检查器都不修改游戏目录。

## 准备数据

为同一经纬度准备以下文件，目录在示例中是 build/urban-raw/krumlov。北纬与东经为正。

| 文件 | 内容 |
|---|---|
| buildings.json | Overpass 的建筑 way 与 relation，包含完整坐标、外环和中庭 |
| roads.json | 带 highway 标签和折线的道路 way |
| water.json | natural=water 的面和多边形关系，以及河岸、河流与运河 |
| buildings.query.txt、roads.query.txt、water.query.txt | 各自来源、包含目标坐标的南西北东范围、out geom 查询、采集时间和 ODbL 署名。建议同时记原始 JSON 的 SHA-256，工具会核对 |
| EDF6VehicleCrew.worlddem.bin | 同一自由坐标、覆盖拟放置区域及过渡带的 EDWG 高程包 |
| EDF6VehicleCrew.worldcover.bin | 可另行挂载的 ESA 地表包，可省略 |

仅有中心点、被服务器截断、有 remark 或损坏的回答不接受。建筑会按完整轮廓筛选，超过半宽的轮廓不裁成半栋。样例的建筑数据框半宽约 512 米，水和路约 1.8 公里，EDWG 预取半径 6 公里。生成命令中的 --half 只选建筑范围，单位是米，默认 256。所选地点必须在已安装的精细测区之外，也不得替换已安装的建筑群。

OpenStreetMap 数据由 [OpenStreetMap 贡献者](https://www.openstreetmap.org/copyright) 提供，依据 [ODbL 1.0](https://opendatacommons.org/licenses/odbl/1-0/)。本工具做位置转换、取舍、量化和分块，派生数据库保留相同署名和许可。原始高程与地表的来源见[数据说明](../../data/worldmap-sources.txt)。模型、材质和细节由本机生成，无法用作测绘数据。

## 本机生成

在仓库根目录执行。每轮写到未使用的目录。

```powershell
python -B tools/earth_local_osm.py build/urban-raw/krumlov build/osm-plan 48.8107 14.3150 --half 256
python -B tools/earth_local_osm.py build/urban-raw/krumlov build/osm-native 48.8107 14.3150 --half 256 --game "$env:EDF6_DIR"
```

第一条仅生成地表、建筑计划及统计。第二条需要 EDF6_DIR 指向已安装的游戏目录，并需要本仓库同版本的 build/pylib/edf6cmpl.dll 以编码 BC7 贴图。它从玩家已有的 Root.cpk 读取本机碰撞和对象记录的外壳，生成分层模型、碰撞和破坏用碎块。只有本机临时挂载可以使用这些原生包，不随源码或数据说明发布。相同区域、相同输入和选项可离线重建。

- 不给无高度依据的楼设定默认层数。优先采用 height，只有 building:levels 时按每层 3 米换算，并在 height_basis 分开记账。楼层、外观材质和未实测屋顶都是近似。可用 --region jp 选择日式外观，默认 eu。
- 可选 --outlines 把缺少高度的完整轮廓写入 8 米网格的地表用地分类。受路、水、已有地类和网格间距影响，只有部分轮廓能占到新的网格节点。统计在 outlines_only，按完整轮廓、写入轮廓及写入节点分别记录。此类用地不创建三维物件、碰撞或可摧毁身份。
- 仅载入项目现有的道路类别，排除地下和隧道路段。没有标示宽度时按车道或道路类型估算。地面只有一层，跨水桥面用连续的道路地面表示，不能从桥下通过。水域有浅水河床和随地形贴合的水面，深度按离岸网格距离在 0.4、0.8、1.2 米中选取，均非实测水深。
- 轮廓直接使用自由起点旋转球面米制坐标，+X 向西，+Z 向北。地图配置按单精度写入。建筑地面按 EDWG 的 16.16 网格和 4 米三角形插值求得。地表类和河床在相邻块边缘共享，原生路面沿原地表裁切。

## 离线验收

```powershell
python -B tests/test_earth_local_osm.py build/streamworld_surface_check.exe
build/streamworld_surface_check.exe earthlocal build/urban-raw/krumlov/EDF6VehicleCrew.worlddem.bin build/osm-native/MAP/AF_PLACE_EARTHLOCAL.EDWS 48.8107 14.3150 --catalogue
build/streamworld_surface_check.exe earthlocal build/urban-raw/krumlov/EDF6VehicleCrew.worlddem.bin build/osm-native/MAP/AF_PLACE_EARTHLOCAL.EDWS 48.8107 14.3150 "$env:EDF6_WORLDHIRES/EDF6VehicleCrew.worldhires.bin" 0 0
```

最后一条要求 EDF6_WORLDHIRES 指向已构建的地理包目录，末两项为地块编号。检查会构建地面和水路网格，并拒绝索引溢出、错误目录、损坏地块和错位的坐标。--catalogue 读取本机临时目录的完整列表，给内存中的一个身份施加一次测试损毁，再释放地物表、两次加载和重投影，核对各对象身份、位置、远景组及唯一的损毁状态。这个试验不会写入存档，也不代表玩家已实射。

逐文件校验用 pylib/earth_local_files.py 的 validate(folder, dem, lat, lon)。它只允许 MAP 目录中这处街区的固定文件名和分块前缀，核对地址、EDWG 目录键、每件 SHA-256、包清单与文件 CRC、地表及对象表。原生运行时另查地物表、坐标及分块绑定。自由起点关卡的对象数、派发批次、真实战斗和返回结果需另看实机记录。

## 2026-12-28 本机样例

在捷克 Český Krumlov 一带，以北纬 48.8107、东经 14.3150 为起点，主测区以外的 43 块地物网格完成离线构建。其余 101 个近景格没有地表附加几何。144 格全部核对接缝。

| 项目 | 离线结果 |
|---|---|
| 中心高程 | 494.852890 米 |
| 道路和水系 | 898 条道路切成 1,085 条块内道路段，38 个水面、12 条河段，12,638 个湿节点 |
| 几何索引 | 水面 105,906，沥青 476,973，土路 231,273，标线 34,614。未见叶网格溢出 |
| 楼体 | 268 栋，1 栋有直接高度，267 栋按层数计算。157 栋为多层，总计 515 个层板与对应碎块，21 个远景组 |
| 原生临时包 | 35 件，共 10,306,208 字节，全部 SHA-256 通过，模型与碰撞引用无缺失 |
| 返回 | 内存中的一个楼体损毁事件，在两次重新解析后均保持，其余 267 栋仍为原状态 |
| 可选地表轮廓 | 缺少垂直资料的 557 条原记录中，104 个轮廓完整落入所选范围，68 个写入 153 个地表节点。与关闭此选项的建筑计划逐字节一致 |

### 离线游戏现场核对

同日首次挂载该街区包时，游戏在基础试验场读到 8 个 EDWG 块的索引，实际解码 4 块，拒绝数为零。起点原始粗高程 537.125351 米，局地区域地面为 494.852890 米。地表指纹为 `B8A784C724B488E8`，道路段数和湿节点数均与表格一致。地物目录含 268 栋楼、21 个远景组。四份就绪日志合计 262 个近景单体、3 个活动远景组和 505 个有归属的原生刚体，未见创建失败。就绪数和目录内总数分别计量。

实际出生位置有任务脚本偏移。初始 37 个单位中没有落入地下的记录。玩家脚底为 490.9782 米，地表为 490.9805 米，地面射线命中 490.9800 米。这里的差值反映游戏内部读数的一致程度。该局验证了位置、地表、原生挂载和退出后的还原，未执行破坏指令。

上述结果只对应本地缓存、给定半径与指定任务。任意地点仍需要对应的真实数据。当前一次挂载一处自选街区，未覆盖整座城市或全球逐栋建筑。
