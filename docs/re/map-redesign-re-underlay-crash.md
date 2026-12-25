# 托底高度场崩溃逆向（2026-11-30，main 01ee82bb）

现象：装了 A3 托底（`pylib/map_underlay.py`）以后，NW_TRAINCITY（约 3 分钟）和 IG_HAIKYO603（约 6 秒）出现
Havok 断言 `Function 'convertVertexIdsToVertices' is not implemented for %s shape type`，随后
`80000003 EDF.dll+0xE30511` 崩溃；NW_EUROPE01、NW_DANTI01 撑过了 70 秒。
转储：`EDF6.exe.188732.plugin.dmp`（run1，TRAINCITY）、`EDF6.exe.182848.plugin.dmp`（run2）。

下文地址都是 EDF.dll RVA。[证实] 表示有汇编或转储内存作依据，[推断] 表示没有直接证据。

## 1. 结论

托底高度场原来写的是 dispatch type 4（DISTANCE_FIELD），本意是走 SDF 检测器把穿进地下的东西往上推。
实际上游戏载图时会把同一个模型的多个 body 合成一个 hknpCompoundShape，托底成了 compound 的一个子形状。
compound 遍历子形状时只会递归进 dispatch 3（COMPOSITE）的子形状，其余一律当凸体叶子交给凸体流水线。
凸体流水线的面裁剪会调用形状函数表里的 convertVertexIdsToVertices，而高度场的这一格是「未实现」断言，
于是 int3。

修法：高度场改写 dispatch 3（COMPOSITE），和原版的压缩网格 / compound 一样走复合形状路径。
同时 `map_underlay.verify`（也就是 `tools/make_map_underlay.py --check`）拒绝两类形状，不管它在 MAD 的哪个位置：
- 「复合专用类型」（8 / 11 / 13）的 dispatch 不是 3；
- 任何 dispatch 4 的形状。

## 2. 依据

### 2.1 形状函数表 [证实]

- 全局指针 `[0x20F1930]` 指向形状函数表，每个形状类型一行，行长 0x100 字节，由 0xD9E510 填充。
- 调用点的写法是 `call [r10 + rax + X]`（r10 = type << 8），X 对应行内偏移 X − 0x18。
- 用 unicorn 跑一遍 0xD9E510，取出 type 8 / 11 / 13 三行，并扫描全 DLL 里所有经 `[0x20F1930]` 发出的调用偏移。
  结果：被调到的每一格，type 13 要么有自己的实现，要么和 type 8（原版的 dispatch 3 复合形状）共用同一个函数：

| 调用偏移 | type 8 | type 11 | type 13 | 备注 |
|---|---|---|---|---|
| +0x68 | E30450 | E30450 | E30450 | convertVertexIdsToVertices，三者都是未实现断言（int3 在 0xE30511） |
| +0xA8 | 15B29D0 | DCBD30 | E372A0 | ConvexComposite 检测器调用 |
| +0xD0 | E093A0 | DCE260 | E3C160 | CompositeComposite 检测器调用（0xED7A7E） |
| +0xD8 | E09730 | DCE650 | E3C320 | compound 递归子形状（0xDC5D59） |
| +0xE0 | E30B10 | E30B10 | E377E0 | SDF 查询，只有 dispatch 4 才走 |

- type 13 里有两格是空桩：+0xB8 是断言 E30520，+0xF8 是 `ret 0`。全 DLL 没有经这张表调用这两个偏移的地方。

### 2.2 窄相分派 [证实]

- 世界 +0x518 指向 13×13 的分派对表（ctor 0xE549F0），在 0xEBCE6D 用两个形状的 shape+0x19（dispatchType）查表：
  - (2,3) 由 EABEA0 建 cache，cache+8 = 4，对应 ConvexComposite 检测器；
  - (2,4) / (3,4) 由 EACA50 建 cache，cache+8 = 6，对应 SDF 检测器；
  - (4,4) 是默认项 E55010（断言）。
- 检测器数组在 dispatcher+0x12A8，由 0xE83A61..0xE83AAC 注册：
  - idx 4：ConvexComposite，vtable 0x18C2CA8，collide 0xED47B0；
  - idx 5：CompositeComposite，0xED8C00；
  - idx 6：SignedDistanceField，0xEDB470。
- 这张表只看 body 自己顶层形状的 dispatch。

### 2.3 compound 只递归 COMPOSITE 子形状 [证实]

- compound 的 AABB 查询收集器 0xDC5760（vtable 0x18BDC48 槽 1，孪生函数 0xDC66A0 在 0xDC68DC）对每个子形状做判断：
  `0xDC59FB cmp byte ptr [r14+0x19], 3 ; je 0xDC5AAE`。
  - dispatch 等于 3：在 0xDC5D59 经子形状的 +0xD8 递归；
  - 否则：把子形状当叶子交出去。
- ConvexComposite 检测器拿到叶子后，从 [[rbx+0x40]+0x12B8]+0x10 的 29×29 矩阵里按 [typeA*29+typeB] 选流形生成器
  （0xED6D07..0xED6D29），在 0xED6DE6 调用。这里选中的是 FaceClip 15DF7D0 → 15DA320，
  它在 0x15DA40F 对 shapeB 调 +0x68，也就是高度场的 E30450。

### 2.4 转储 [证实]

- run1（188732）：
  - 崩溃时 narrowphase cache 0x17105192ca0 的 cache+8 = 4（ConvexComposite），body id 是 0x01000001 和 0x15001C3E；
  - body 1 的形状是 hknpCompoundShape（type 11，dispatch 3），有 2 个 instance，instance 1 的相对指针解出来是
    hknpHeightFieldShape（头部字节 `0d 04 0c`：type 13、dispatch 4、flags 0xC）；
  - body 0x1C3E 是 hknpSphereShape。
- run2（182848）：cache 类型 5（CompositeComposite），shapeA 是凸多面体，shapeB 是高度场。
- 安装器写进 MAD 的托底是**独立 body**（`<model>.<node>_edf6underlay0`，filter 0x11），文件里没有包住它的 compound。
  所以这个 compound 是游戏载入时建的。

### 2.5 游戏建 compound

- [证实] 0x181420 拿一组形状建 hknpCompoundShape（ctor 0xDC3CF0，vtable 0x18A9860，0x110 字节）。
  组里多于 1 个形状时才建 compound，只有 1 个时直接用那个形状。
  调用方有两个：0x142C40（由 0x13F600 调用，组里 ≥ 2 个时经 0x1812D0 建表，否则走 0x180C80）和 0x157580
  （在 0x15858A 调用）。
- [推断] 分组的键是「同一放置对象 / 模型的 body」：托底 body 名的模型部分和该模型地面体相同，而转储里的
  compound 正好是 2 个 instance，其中一个是托底。没有逐条核对 0x13F600 的分组条件，也没有在转储里核对另一个
  instance 是不是地面体。不管键是什么，§2.3 的门槛对任何非 3 的子形状都成立，所以修法不依赖这个推断。

## 3. 为什么 EUROPE01 / DANTI01 没崩 [推断]

崩溃需要满足两个条件：托底被合进 compound，并且有凸体 / 复合动态体进入这个 compound 的 AABB。
托底的 AABB 从地表下 DIG 20 m 到地表上 RAISE 2 m，覆盖整个地块，所以触发与否取决于哪些动态体落进这个范围、
什么时候落进来。70 秒没崩不代表这两张图安全。修复前所有装了托底的 Havok 2020 地图都有同样的风险。

## 4. 改成 dispatch 3 之后的行为

- 托底按其四边形 / 三角形表面碰撞，原版压缩网格也是这么碰的。不再有 SDF「多深都往上推」的效果：
  穿到托底表面以下的东西不会被推回来。托底仍然在地表下 CLEAR 处多兜一层面，只是没有厚度。
- 托底在 compound 里和顶层时都走 (2,3) / (3,3)，经 +0xA8 / +0xD0 / +0xD8，这几格 type 13 都有实现（§2.1）。
- 地形破坏（`src/terrain_destruct.cpp`）改高度场靠 updateRegion 0xE3C530，和 dispatch 无关。

## 5. 地形破坏找不到托底（2026-11-30 实机，build fb935362）

现象：IG_CRATER601 按 F10 有爆点，紧接 `TERRAINDIG instance 0: no height field underlay found: not dug`。

- [证实] 插件的 `FindField` 原来只看世界里每个 body 的**顶层形状**是不是高度场（shape+0x48 的 geometry vtable
  = 0x18BBB00）。但托底在世界里不是独立 body：§2.4 转储里它是游戏合成的 compound 的 instance 1，compound 的
  +0x48 是 instance 数组的相对偏移，不是 geometry 指针，所以永远匹配不上。和 dispatch 3 / 4 无关，#456 之前也一样找不到。
- [证实] 安装的 IG_CRATER601.MAD 里，地块模型 `ig_wrecktowncrater` 正好两个 body：`ig_WreckTownCrater`
  （hknpCompoundShape，302 个 instance）和 `ig_WreckTownCrater_edf6underlay0`（hknpHeightFieldShape，位置 -1000, 0, -1000），
  与转储里「2 个 instance、其一是高度场」的合成形态一致。
- [证实] instance 布局（compound 子形状遍历 0xDC5760）：+0x00 旋转四元数（0xDC5B3D），+0x10 平移（0xDC5B2A），
  +0x20 缩放（0xDC5D6A），+0x1E 标志（0x40 启用 0xDC5816、0x08 有缩放 0xDC5AED），+0x30 子形状 i64 相对指针（0xDC59B3..0xDC59CA）。
- 修法：`terraindig::hk::FindLeaves` 沿每个 body 的形状树向下找高度场，位姿 = body 位姿 ∘ instance 位姿；挖坑关地面网格时
  `KeyToInstance` 按射线 shape key 逐层下钻到最内层 compound 的网格 instance，不会关掉合成 compound 的 instance 0
  （整块地面）或托底本身。离线测试：`tests/terrain_destruct_test.cpp` TestShapeTree。
- [证实，2026-12-01 补] shape key 的分层约定：子形状遍历 0xDC5760 给第 idx 个 instance 的 key 是
  `((idx+1) << (32 - bits - 父层已用位)) - 1` 再或上父 key 的高位，即外层 instance 占最高 numShapeKeyBits 位、
  低位全 1，子层接在下面。插件 `index = key >> (32 - bits)` 与之一致。

### 5.1 实机第 3 轮仍 fieldsSeen=0（2026-12-01，build d6b92e0ef4）

现象：5 张测试图 `FindField` 全部 `no height field underlay found (0 height fields in the world...)`。

- [证实] 根因：`hk::kShapeKeyBits` 写成 +0x14。numShapeKeyBits 实际在 **+0x1C**（u8）：子形状遍历 0xDC5877
  `movzx byte [r13+0x1c]`，compound 构造 0xDC3CF0 在 0xDC3D92..0xDC3DC7 把 instance 数的位长写到 +0x1C；
  hknpShape 基类构造 0xDFBDE0（0xDFBDF1）在 +0x10 写 qword 1，所以 +0x14 恒为 0。`Instances()` 读到 bits=0
  就判定「不是 compound」，每个 compound 都当叶子，形状树从不下钻，高度场一个也找不到；`KeyToInstance` 用同一个常量，
  关地面网格同样失效。
- [证实] 转储 EDF6.exe.188732.plugin.dmp 的真实字节：compound（vtable EDF+0x18A9860）+0x14 全为 0，+0x1C 分别为
  1 / 2 / 3，对应 +0x50 的 instance 数 1 / 3 / 5；+0x48 相对偏移 0xD8 / 0xE8；instance +0x1C..+0x1F = `ff ff 40 00`
  （+0x1E 标志 0x40 启用），+0x30 子形状 i64 相对指针。IG_CRATER601 托底高度场（vtable EDF+0x18AE6E8）+0x18 = 0x0D、
  +0x1C = 19，+0x48 geometry 的 vtable = EDF+0x18BBB00、+0x3C / +0x40 = 376 / 249。世界 / body 遍历、
  instance 各偏移、kFieldGeomVtbl 与 geometry +0x48 都是对的，只有 key bits 偏移错。
- 为什么离线测试没抓到：TestShapeTree 的假内存用 `hk::` 常量自己写自己读，偏移错了两边一起错。修法：新增
  `TestRealLayout`，按字面偏移铺转储里的真实字节（compound 头、instance、高度场头），不经 `hk::` 常量；
  把常量改回 0x14 时该用例 3 处失败（已做变异验证）。

城市图（NW_TRAINCITY / IG_HAIKYO603 / NW_EUROPE01 / NW_DANTI01）`0 pieces`：地面是 mdx 模型块，没有 FMB 地块，
层 D 只挖 FMB 地块，DESTRUCT 只有 96 字节的空头；空头里不含图名，所以哈希都是 25d49342fd7a9219。这是范围限制，不是数据没装。

### 5.2 只挖「从上方竖直向下的射线先打到的那一块」（2026-12-01，拍板台 pr467-d9ebc9cd）

现象：IG_CRATER601 的 FMB `ig_wrecktowncrater` 在城区路面下约 5.7 m，炸路面时 `ground()` 也收下 FMB 的样点，挖出一个看不见的坑，
还把那片碰撞交给路面下的高度场、白占一条房间事件和叶子的顶点预算。

- 规则：一次爆炸只挖「从爆炸上方（球顶）竖直向下的射线先打到」的地形块。
- 做法（安装时算，运行时查表）：`pylib/dig_cover.py` 按托底场的网格（即挖掘网格），对每个挖得到的放置算每个样点的「天花板」：
  地图其他地形记录（FMB 块和全部 .mdx 块，放置变换到本块模型空间）的地面碰撞里，高出本块地面 `COVER_MIN` = `kMaxDepth` = 1 m
  以上的最低一层；写进 DESTRUCT v5 的 covers 段（`docs/notes/destruct-format.md`）。运行时 `terraindig::Covered`：球顶高于天花板就不挖该样点。
- 取舍：运行时直接问 Havok（每个样点一条竖直射线）更「所见即所得」，但射线会打到车、敌人和塌落时刻各机不同的楼，房间里各机结果不同，
  坑就不再是「地图 + 事件」的确定函数；每个样点一条射线，大爆炸一次几百条，开销也高。查表每样点一次二分，且各机字节相同（指纹已覆盖）。
  `COVER_MIN` 取全部爆炸叠加的最大下陷，所以覆盖与挖的先后无关；比 1 m 还近的上层地面（坑 FMB 高出路面几分米）照旧两边都挖。
- 离线试算（安装后的城市图 MAD，`fld_nw_unit50_*` 各 .mdx 块，19×19 托底网格）：每块被覆盖的样点从 17 到 324 / 324 不等，取决于上方叠了多少别的块。IG_CRATER601 路面下 FMB 的覆盖要靠实机验收（遗留项）。

### 5.3 实机第 3 轮 IG_CRATER601 按 F10 一行 TERRAINDIG 都没有（2026-12-01，build d6b92e0e）

现象：01:54:45–01:55:13 四次 F10，日志里没有任何 `TERRAINDIG debug key` 行，连「no ground」都没有；其他图 F10 正常。

- [证实] 根因：那段时间游戏几乎停住了，F10 一次都没被读到。插件日志 `SLOW FRAME` 连续三帧 17611 ms（01:54:44.9→01:55:02.5）、
  12835 ms（→01:55:15.4）、16280 ms（→01:55:32.3），起点是 01:54:43 刷出 45 个敌人；autopilot 日志里游戏的手柄读取
  （`PAD XInputGetState read`）在 10.2 s 内只增加了 3 次（21133→21136），之后 12.4 s 内增加 8 次。驱动脚本每次按 F10 只按墙钟 300 ms
  （`drive.py key`），四次都完整落在同一帧里面：插件每帧（`TerrainDestructTick`）用 `GetAsyncKeyState` 读一次按下沿，按下、松开都发生在两次读之间，
  读不到。截图 dig2 / dig4 完全相同、`look_down` 也没生效，是同一个原因。不是 `CameraRay` 失败。
- 修法：
  1. autopilot（`tests/autopilot/key_hold.h`）：驱动松开的键，要等游戏的键盘读取（EDF.dll 每帧两次 `GetKeyboardState`）从按下起满 4 次、
     即完整跨过一帧后才抬起；日志写 `KEYS 0x.. let go after N ... held until ...` / `KEYS 0x.. up`。离线测试 `tests/key_hold_test.cpp`。
  2. 插件：F10 / 桌面同步键的每个早退分支都记一行原因（另一个窗口在前台、地图占着键、钩子没装、客人、ini 关了、没有相机射线、本帧爆炸已满、
     准星和眼下都没有地面）。`TerrainDestructTick` 在钩子没装时也读这两个键，只为说明为什么不挖。纯逻辑 `terraindig::ReadKey` / `DebugAim`，
     离线测试 TestDebugKeys。
  3. 平视（或抬头）时准星 500 m 内打不到地面：改为挖眼睛正下方 2000 m 内的地面（玩家所站之处），日志注明落点来源；两者都没有（地图虚空上方）才记「nothing dug」。
     理由：调试键是让测试者在指定处挖坑，平视在开阔地上无论多远都打不到地，往前延长射线没有意义；脚下总有地，且仍优先用准星的落点。
- 另记 [未查]：45 个敌人进场后单帧 12–17 s 的卡顿本身不在本修复范围内，需另查（不是地形破坏引起：这期间没有任何挖掘发生）。
