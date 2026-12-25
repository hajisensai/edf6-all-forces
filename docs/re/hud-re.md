# 载具状态 HUD 逆向笔记（`src/hud.cpp` 等）

代码分文件（2026-11-27，design-review-1126 第 6 步）：`hud.cpp`（`HudDraw` 总入口、座舱屏 `cockpit_screens.inc`、模块横幅）、`hud_text.cpp`（Line / Text 基础设施：游戏字体量宽与绘制、世界文字、`LineSink`、`FitLine`）、`hud_vehicle.cpp`（NPC 载具读数、母舰面板、沙扎比、原版载具 HUD）、`hud_air.cpp`（战机 / 直升机）、`hud_map.cpp`（M 地图整段，含统计页 `hud_stats.inc`）、`hud_scope.cpp`（瞄准镜），共享声明在 `hud_internal.h`；下文写「`hud.cpp` 某函数」的指这几份里同名函数。

EDF.dll TimeDateStamp `0x678CCB46`，地址均为 RVA。可信度：H = 反汇编逐条确认；M = 由调用方式推断、未进游戏验证；L = 猜测。

## 0. 挂点

不新挂钩。复用 `subcarrier.cpp` 已有的 `GaugeHook`（把 `HudPlayer_FollowerDurability` 绘制 `0x8040E0` 里唯一的
`call 0x804300` 改指过来，见 `docs/re/subcarrier-re.md` §4）。`GaugeHook` 先画原版跟随者血条、再画潜舰替身血条，最后调
`HudDraw(viewProj, ctx=r9, viewport=第5参数, panels, n)`。

| 项 | 内容 | 可信度 |
|---|---|---|
| `0x804300` 的 r9 | 即 `0x8040E0` 的 rdx（HUD 绘制上下文 ctx），原样传给 `0xC2FB0` 的 rdx | H |
| 第 5 参数 | 视口：`+8` 宽、`+0xC` 高（int） | H |
| rdx（viewProj） | 4 行 × vec4；`clip[k] = x*vp[k] + y*vp[4+k] + z*vp[8+k] + vp[12+k]` | H |
| 屏幕坐标 | `sx = W/2 + W/2·ndc.x`，`sy = H/2 − H/2·ndc.y`（左上原点、y 向下）；剔除 `w==0`、`|ndc.x|>1`、`|ndc.y|>1`、`z∉[0,1]` | H |
| 原版血条尺寸 | 半宽 `31·uiW/1920`、半高 `3·uiH/1080`（`ui` = `*(*(0x2137090)+0x10)` 的 `+0x20/+0x24`）；位置在对象 `+0x90` 上方 2 m | H |

### 0.1 缩放基准（`src/hudscale.h`，2026-10-06）

| 项 | 内容 | 可信度 |
|---|---|---|
| 原版 HUD 的基准 | 游戏画面 `ui = *(*(EDF+0x2137090)+0x10)`，`+0x20` 宽、`+0x24` 高（int）；设计分辨率 1920×1080 | H |
| 原版图形 | 跟随者血条 `0x804300`：半宽 `31·uiW/1920`、半高 `3·uiH/1080`（`0x8044B1` 起）；名牌间距 `(…+16)·uiW/1920`（`0x80532A`） | H |
| 原版文字 | 字体缩放同样乘 `(uiW/1920, uiH/1080)`：`0x94E24F` 处 `0.65·(uiW/1920, uiH/1080)`，`0x95CE60` 处 `(uiW/1920, uiH/1080)`，再交给 `0x113A3F0` | H |
| 字形本身不随分辨率 | 字体管理器建字时字高写死 32（`0x963984 mov [rsp+38h],20h`，经 `0x11517F0 → 0x1139BC0 → 0x117C8B0 → 0x1181A50` 进 `CreateFontIndirectW`）；字形按「32 px × 缩放」栅格化，正交投影是渲染目标像素（§2） | H（调用链逐条反汇编） |
| ui 与视口 | `0x8000C0` 拿 `uiH/2` 和视口 y 比较（上下分屏判断），说明 ui 是整块画面、分屏视口是它的一部分；原版分屏时 HUD 仍按整块画面的大小画 | M |

插件以前：图形按 `s = 视口高 / 1080` 缩放，文字的字号却是固定值（`kLineScale` 0.6 等，没乘 s）。实测日志（3840×2160，
`EDF6VehicleCrew.log`）：航向带刻度间距 120 px（= 10°×6 px×2，图形已放大 2 倍），刻度数字「150」量出来只有 23×17 px
（= 1080p 下的大小），所以 4K 下字只有设计比例的一半，和框、圆、行距对不上。分屏的视口若是上下分，`视口高/1080` 还会把
图形也缩成一半，而原版不缩。

现在：`s = 画面高 / 1080 × HudScale`（画面读不到或装不下视口时退回视口高），文字在 `Font()` 统一乘 `s`（`Text::s`），
各模块只写设计值。宽屏（如 21:9）原版文字横向被拉宽（x、y 两个缩放不同），插件保持等比、按高度缩放（圆和字不变形）。
`InstallHud` 核对 `0x94E24F` 与 `0x8044B1` 的读取序列，对不上时 `screen=0`，退回视口高。

2026-10-08 后续反馈：交互地图通过 `hudscale::FitMap` 限制面板最大占用，以保证大 HUD 比例和分屏下小队、图例、挂载、命令均留在当前视口内；输入仍来自上述统一比例，只做上限收缩，字体和图形使用同一结果。常态载具挂载、状态和提示采用共享区域预算，详见 `reviews/2026-10-08-loadout-layout.md`。

## 1. 四边形 `0xC2FB0`（血条的底框和填充都用它）

`0xC2FB0(drawer = *(EDF+0x2139A78), ctx, const float m[16], const float rgba[4], int topology = 5, const float* xyz, int count = 4, void* tex = 0)`

| 项 | 内容 | 可信度 |
|---|---|---|
| m | 行主序 4×4，原版传单位阵 + 第 4 行平移 `(sx, sy, ndc.z, 1)` | H |
| 顶点 | 4 个 float3，顺序 `(-x,-y) (x,-y) (-x,y) (x,y)`，三角带（D3D11 topology 5） | H |
| 颜色 | RGBA float：底框 `0x17F42E0 = (0,0,0,0.5)`；填充按 `hp/max·3` 取 `0x17F6C40` 表（红、黄、浅蓝、浅蓝） | H |
| 第 8 参 | 0 = 用 drawer 自带的白纹理 | M |

插件用同一调用画任意矩形：平移 = 左上角，顶点 = `(0,0)(w,0)(0,h)(w,h)`，z 用 0（文字也用 0）。M：z=0 是否受深度测试影响未验证，原版文字用 0。

`InstallHud` 核对：`0xC2FB0` 函数头、`0x804582 mov rcx,[EDF+0x2139A78]`、`0x8045B3 mov [rsp+20h],5`。

## 2. 文字（救援提示 `HudPlayer_RescueMessage` slot 3 = `0x808410` 的调用序列）

```
mgr = *(EDF+0x20B29C0)                         // 字体管理器
fd  (0x38 字节): +0x00..+0x14 = mgr+0x80..+0x94 的 6 个 float；+0x18 = 1；+0x1C = (0,0,0,1)；
                 +0x2C = 描边? (救援 2.5，多人名牌 1.7)；+0x30/+0x34 = mgr+0xB0/+0xB4
0x113A3F0(&fd, sx, sy)                         // 只写 fd+4 / fd+8：缩放（救援 1.33，名牌 0.666）
0x11517A0(mgr+8, &r)                           // 造渲染器 r（0x38 字节：+0x18/+0x20 是 shared_ptr）
0x113B4A0(&r, ctx, &fd)                        // begin：按 ctx+0x3A0/0x3A4 建正交投影
0x1139790(&r, float out[2], str, -1, false)    // 量尺寸：out = (宽, 高)，救援用 x -= 宽·0.5 居中
0x113C520(&r, ctx, m[16], rgba, str, -1)       // 画：m 第 4 行平移 = 文字左上角 (x, y, 0, 1)
0x113C6F0(&r, ctx)                             // end
0x1138630(&r)                                  // 释放 r（release shared_ptr）
```

| 项 | 可信度 |
|---|---|
| 调用顺序和参数（`0x808611/22/3F/A9/B5/BF`，`InstallHud` 逐个核对 call 目标） | H |
| 多人名牌 `0x804C90` 用同样序列，同一个 r 多次 begin→measure→draw→end | H |
| str 是 `const wchar_t*`，`-1` = 以 0 结尾 | H |
| 文字坐标与 §0 的视口像素同一空间 | M（正交投影取的是 ctx 的渲染目标尺寸，通常等于视口） |
| fd 各字段含义（字号 / 描边） | L，只按原版照抄 |
| 字体含 ASCII 和中日韩字形 | H：字体管理器同时装着原版的四款字体，逐字回退（§11.2），所以插件的中文 / 日文 HUD 能画 |

### 2.1 字形缓存（为什么插件的字号必须取有限几档）

文字渲染器的字形缓存在 `[renderer+0x18]+0x98`，所有调用方（原版菜单、兵种名、存档界面、插件 HUD）共用这一份。

| 项 | 内容 | 可信度 |
|---|---|---|
| 查询 `0x117B340` | 量尺寸 `0x1139767/0x1139901`、画字 `0x113BEB2/0x113C07D/0x113C877` 每次都调用；命中时年龄清零（`0x117B470`） | H |
| 键 `0x117B250` | `字符 \| half(缩放x)<<16 \| half(缩放y)<<32`：缩放转半精度后进键，**每个不同的字号是一整套独立字形** | H |
| 未命中 `0x1174150` | `GetGlyphOutlineW` 栅格化，再由 `0x117B140` 在贴图页里按行高分配格子；所有页都满时返回 null，这个字不画 | H |
| 回收 `0x117AFA0` | 由 End（`0x113C5C0` 尾部）调用，按墙钟每 0.3 s（`0x1765A18`）最多扫一轮：年龄 +1，超过 2 的释放格子（`0x117A8B0`）并删掉；分配器 `0x11795E0` 先删空行再分配 | H |
| 原版字号 | 固定几档（救援 1.33，名牌 0.666），所以缓存稳定 | H |

插件的世界血条文字曾按视距连续缩放（`kLineScale × DepthScale`），几乎每帧都是新字号：每台载具每帧栅格化一整套字，
贴图被反复填满、回收，与玩家报告的菜单缺字、显示成别的字（剑兵 → 水兵）和低配卡顿吻合
（「格子复用 → 错字」的最后一环未在游戏里实测，L）。现在 `Font()` 把所有字号吸附到
`kTextScaleStep`（1/32）的格点，字号最多十几档；血条本身仍连续缩放。

### 2.2 原版的线程问题（`src/glyphs.cpp`）

原版自己就会把字显示成别的字（剑兵 → 水兵）或缺字，不装插件也有。逐层排查：

| 层 | 结论 | 证据 |
|---|---|---|
| 格子分配器 `0x11795E0` / 释放 `0x117A8B0` | 没问题 | `tools/atlas_fuzz.py`：把 EDF.dll 映射进测试进程，直接调游戏自己的分配/释放，120 万次随机操作（连续宽高、灌满再大批释放），活格子零重叠、零重复句柄 |
| 缓存逻辑（命中/未命中/只量尺寸/失败删除/回收） | 单线程下自洽 | 逐条反汇编，§2.1 |
| 锁 | **只锁了 GDI 栅格化**：`0x1180ED0` 在字体对象 `+0x29F0` 上自旋锁（拿不到就 `Sleep`），`0x1180FC0` 解锁 | 反汇编（H）。原作者预期多个线程同时用字体 |
| 锁外的共享状态 | 字形表（`unordered_map`）的插入/删除、格子分配/释放、每 0.3 s 的回收、页脏标记置位（`0x11743B7`）与上传后清零（`0x11740E5`） | 反汇编（H） |

两个线程同时进入时，例如 B 刚把新字画进页并置脏、A 随即上传后清零，B 的字就再也传不上 GPU，格子里留着上一个占它的字的旧图；
表、分配器被并发改写也会把格子交给第二个字。表现正是整字替换、字数不变、此后一直错（L：并发的实际发生未在游戏里抓到，
插件日志 `GLYPH thread … enters the glyph cache` 记录每个进入缓存的线程，2 个及以上即为实证）。

修法：缓存的 4 个入口 —— 查询 `0x117B340`、取字宽 `0x117B5E0`（未命中也插入）、回收 `0x117AFA0`、页上传 `0x11740B0` ——
的全部 10 处 rel32 调用改指到插件，在同一把临界区里调用原函数。GDI 自旋锁只在前两者内部拿，外面没有先拿它再调进来的路径，
锁顺序恒为「插件锁 → GDI 锁」，不会死锁。任一签名或调用点对不上就一处都不改（只锁一部分等于没锁）。

插件每次绘制：造一个 r，每行字 begin→measure→end 一次（排版）、begin→draw→end 一次，最后释放；先画全部四边形再画全部文字。
文字路径在 SEH 里，出异常就关掉文字（只剩血条），日志 `HUD the game's text path faulted`。

## 3. 数据来源（只在游戏线程读载具）

`HudSee`（`crew.cpp` 每台载具的输入钩子，游戏线程）只处理：驾驶座是 NPC（dummy rider）、队伍 = 玩家队 / 友军 2 / 无主 5、
离玩家 `VehicleHudRange` 内、不是潜舰。拷贝到 48 项定长表（每项一个 seqlock），绘制端只读表，不碰载具、不分配内存、不调 VirtualQuery。

| 字段 | 来源 | 可信度 |
|---|---|---|
| HP / 最大 HP | `+0x2F8` / `+0x2F4`（跟随者血条读的同一对字段） | H |
| 机炮 / 导弹余数 | 驾驶座武器（座位 `+0xC8` 列表、`+0xD8` 个数，持有者 `+0x10` → 武器）：`+0x6B0 == 1`（追踪）记导弹，其余记机炮，余数 `+0xBE8` | H（同 jet.cpp `ReadArms`） |
| 喷气机机种 / 燃料 / 无人机出击 / 撤离 | `jet.cpp JetHud`：`fuelMs − (now − bornAt)`；母舰的无人机无燃料；`sorties`；`mode == withdraw` | H |
| 呼叫直升机燃料 | `heli.cpp HeliFuel`：`leaveAt − now`，`leaving` 时 0 → 显示 RTB | H |
| 潜舰面板 | `subcarrier.cpp` 替身对象（船体、4 子系统的 HP）+ 每帧算好的修复剩余秒数 | H |

## 4. 未验证（需进游戏看）

- 文字大小（缩放 0.6 / 标题 0.75）是否合适、是否随分辨率缩放（M/L）。
- 面板位置：屏幕右侧、从 28% 高度往下；是否与原版 HUD（雷达、武器栏）重叠（L）。
- 每帧 ≤ 40 行字 + ≤ 60 个四边形的开销（原版名牌同量级，M）。

## 5. 战斗机 HUD（2026-10-05，`hud.cpp` `FighterHud`，数学在 `src/sight.h`）

对玩家正在驾驶的那架插件飞机（`playerjet.cpp` 的 `PJet` 记录，不按机型标记区分，以后玩家能开的任何插件飞机都一样），
游戏线程每帧在 `Fly` 里算好 `PlayerJetSymbols`（`Sight`、`Threats`），随 `PlayerJetReadout.sym` 进快照，绘制线程只读快照。

| 部件 | 做法 | 可信度 |
|---|---|---|
| 斜线、三角形 | 同一个 `0xC2FB0` 四边形：单位变换、4 个顶点直接给屏幕坐标，顶点顺序与 `Rect` 相同（同一绕向）；三角形是第 4 个顶点与第 2 个重合 | 调用 H；任意朝向的四边形 / 退化三角形能否正常画（剔除、绕向）**L，需实机看** |
| 方向投影 | `sight::ToScreen(vp, d, w=0)`：方向的齐次坐标 w=0，得到它的消失点；地平线、俯仰梯、速度矢量、机头十字都用方向画，和镜头站在哪无关（第三人称镜头在机后 24 m，4.8 km 外的点与同方向的消失点只差约 2 px，离线验证） | 公式 H（§0 的投影）；不做深度裁剪 |
| 俯仰梯 | 以航迹（悬停时用机头）的水平航向为中心，每 10° 一级，只画航迹俯仰 ±25° 内的；俯冲的级用虚线，外端有指向地平线的短钩，端头标度数；地平线左右各约 60° | 设计 |
| 航向带 | 屏幕顶部 11% 高处，±30°，每 5° 一刻、每 10° 标三位数；航向 = 罗盘式，0 = 世界 +Z，向右转增大（+Z 的右边是 -X，`docs/re/player-jet-re.md` §2） | 方向约定 M-H；与原版雷达的「北」是否一致 **L** |
| 速度 / 高度框 | 屏幕中线左右各 280 px（1080 线），速度 km/h + G、离地高度（无地面 ALT*）+ 爬升率；起落架指示留给 `feat/jet-gear` 分支：速度框下第二行 `(W/2 − 280s, H/2 + 60s)` | 设计 |
| 机炮瞄准具 | 机头方向十字（炮线）；弹着圈 = 现在打出的炮弹在目标距离处的位置 `pos + nose·v·t − ½·g_f·g·t²`；v、寿命、重力系数读机炮武器自身（`+0x894` m/帧 ×60、`+0x898` 帧、`+0x8E0`，座位 0 的第 0/1 个持有者，跳过追踪弹）；喷气机机炮 v = 960 m/s、寿命 1 s、重力系数 0；`AmmoOwnerMove` = 0（原版机炮 SGO），所以炮弹**不**继承飞机速度，提前量里不加本机速度 | 字段 H（与 jet_combat / heli 同一读法）；炮弹沿机身 nose 方向射出 **M**（NPC 喷气机的开火逻辑按此，未对玩家座位单独核实） |
| 提前量 | 有挂载锁定（`j.lock`）时，目标速度 = 锁定点逐帧差分，0.25 s 一阶平滑，单帧超 600 m/s 视为换目标；命中时间 t 解 `|d + v_t·t| = v·t` 的最小正根（`sight::Intercept`）；提前量标记 = 目标点 + v_t·t，弹着圈放在同一时间 t：把弹着圈压在标记上就能命中（离线模拟 5 种交叉 / 迎头 / 远离情形，最近距离 0）；超出炮弹射程（t > 寿命）时标记和距离弧变暗。没有锁定时弹着圈放在 600 m（或射程，取近者） | 设计；锁定点就是目标位置 **M** |
| 威胁方向 | 来袭导弹 = `MissileHoming` 同一批弹（锁定点在本机 20 m 内），取导弹自己的位置；锁定本机的敌机 = `jet::LockingOn` 同一批，取它的位置；屏幕中心半径 0.30·H 的圆环上画箭头：方向 = 裁剪空间 x、y 不除 w（`sight::Toward`），身后的威胁也指向正确的左右上下；导弹红色闪烁并标距离，锁定黄色；在画面内的另加标记 | `Toward` 假定投影矩阵对称（x、y 不含 z 项）**M** |

开关：ini `PlayerJetGunSight`（并隐藏原版红线，`docs/re/aim-line-re.md` 第 5 条）、`PlayerJetFlightHud`、`PlayerJetThreatHud`，默认都开。
文字行上限从 64 提到 96（HUD 最多再加约 30 行：俯仰梯标签 ≤ 10、航向带 ≤ 8、框 6、导弹距离 ≤ 6）。

**离线验证**（`tmp/sight_test.cpp`，不入库：用 cl 编译后直接跑 `src/sight.h`）：静止目标 600 m → t = 0.625 s；
5 组交叉 / 斜向 / 迎头 / 远离的目标，`|d + v·t| = v_b·t` 成立，弹着圈与提前量标记是同一点，按提前量方向射出的直线弹道与目标最近距离 0；
目标比炮弹快 → 无解；重力系数 1、1 s 下坠 7.35 m；D3D 左手透视下正前方方向落在屏幕中心，方向与沿它 1e6 m 的点重合，
水平方向都在中线上，上仰 10° 落在 `H/2·(1 − tan10°/tan30°)`；`Toward` 对右前、左后、正后上方、正后方分别给出右、左、上、下；
航向 +Z = 0、-X = 90、+X = 270。

**需实机确认**：斜四边形 / 三角形是否画得出来（若剔除了，就把顶点 2、3 对调）；弹着圈和炮弹实际轨迹是否重合（炮口偏左右、
炮弹是否沿机身方向射出）；俯仰梯在第三人称镜头下是否好读；航向 0 是否对应原版雷达的北；各元素与原版 HUD（雷达、武器栏）是否重叠。

## 6. 原版直升机的机炮瞄准具（2026-10-05，`src/helisight.cpp` 算，`hud.cpp` `HeliGunSight` 画）

玩家驾驶或坐炮位的原版直升机（`PlayerHeliOwnSight`，ini `PlayerHeliGunSight`），红线隐藏后（`docs/re/aim-line-re.md` 第 6 条）
每帧在输入钩子里（`AimLines` 之后）算 `HeliSightReadout`，存最近一次（游戏毫秒 200 内有效：下机后就消失），`HudPublish` 放进
快照（与 `LauncherReadout` 同一个三缓冲），绘制线程只读快照。画法复用 §5 的 `Boresight` / `Pipper`（从 `GunSight` 拆出来，两边共用）。

| 部件 | 做法 | 可信度 |
|---|---|---|
| 炮 | 玩家座位里线被隐藏的前 2 门炮（`HiddenAimGuns`）；第 2 门只在弹速 / 寿命 / 重力系数与第 1 门相同时参与（506 的左右机炮：取两门炮口的平均） | 座位武器遍历 H（与 `AimLines` 同一套） |
| 炮口与方向 | `edf::MeanMuzzle`：开火 `0x6969A0` 构造射击矩阵的同一读法（位置 = 局部矩阵 × 骨骼的第 3 行，方向 = 第 2 行）；门炮跟着炮塔骨骼转 | H（与喀秋莎落点同一读法） |
| 弹道 | 速度 = 方向 × AmmoSpeed（`+0x894`，m/帧）+ 载机速度 × AmmoOwnerMove / 60；每帧加 重力系数（`+0x8E0`）× 世界重力 / 3600；最多 AmmoAlive（`+0x898`）帧 | 生成 / 步进 H（`autoturret/docs/re-notes.md` "Rounds in flight"） |
| AmmoOwnerMove | `weapon+0x24C`：武器 SGO 读取函数在 `0x68C59A` 把 `AmmoOwnerMove` 字符串（`0x17E2998`）的值写到这里；`0x691FA0` 用 `weapon+0x190 × weapon+0x24C ÷ 60`（除数常量 `0x1768E20` = 60）算继承速度；`weapon+0x190` 由持有者每帧更新 `0x633DD0`（`0x633E50`）从载具传入的速度向量写入。原版直升机炮的 AmmoOwnerMove 都是 0（Root.cpk：V_506/602HELI_GATLING01_L/R、V_410HELI_GATLING01–03、V_409HELI_GATLING01），照样读 | 偏移 H（静态）；+0x190 是 m/s 的载机速度 **M**（由 ÷60 和 `docs/re/missile-re.md` 的继承速度推断） |
| 弹着圈 | `RoundImpact`（15 帧一段的地图射线：地形和建筑，不含水面和载具）第一次命中处；寿命内没命中：`sight::RoundAfter` 闭式求寿命结束处（`pos + n·v + drop·n(n+1)/2`），变暗；旁边标炮口到它的直线距离 | 设计 |
| 提前量 | 不做：原版直升机炮不锁定（`LockonType 0`），座位上没有可读的锁定目标 | — |
| 没有红线的炮（2026-10-05 追加） | 座位里没有被隐藏红线的炮时（409 的炮塔机炮 `V_409HELI_GATLING01`，`custom_parameter` 为空），取座位武器里弹速最快、不锁定、射程超过 10 m 的那门（10 m 排除 506 的油箱 `v_fuel01`：1 m/帧 × 1 帧） | 设计；武器字段 H |
| 选中的武器 | 原版直升机**没有**选武器：506 第 55 槽把主扳机（`seat+0x2E4`）写成 `veh+0x2020`（holder 0、1 的机炮），按键位 `0x20` 写成 `veh+0x2021`（holder 2 的导弹）（`docs/re/heli-input-re.md` §2b，H；409 同样，静态）。座位里也没有可读的「当前武器」下标。所以瞄准具把机炮和副武器同时画出来 | H（506）/ M（409） |
| 导弹 | 座位里第一件 `LockonType`（`+0x6B0`）= 1 的武器（506 / 602 的 `V_*HELI_MISSILE01`，`MissileBullet01`，LockonRange 500）。锁定读武器自己的锁定列表（`+0xC60` 链表首节点的条目 `+0x10`）和正在锁定的条目（`+0xC70`，进度 `+0xC80` / LockonTime `+0x6D4`），即 `stores.cpp` 的 `StoreLock`，与玩家战机挂载的锁定框同一读法；画法同挂载（`hud.cpp` `LockAt`），下方 `MSL 距离`。没有锁定：导弹炮口方向画暗色圆环，标 LockonRange（`+0x6D0`） | 锁定列表 H（`docs/re/stores-re.md` §7）；原版直升机导弹的锁定由它自己的锁定 tick 维护 **M** |
| 火箭 | 不锁定且弹速低于 2 m/帧（120 m/s，`heli.cpp` `Arms` 判火箭的同一条）的第一件武器（409 的 `V_409HELI_MISSILE01`：`MissileBullet01`，LockonType 0）。2026-10-06 起按游戏真实的飞法算（§7.3：点火前滑行下坠、点火后加速到极速），第一次碰到地图处画空心菱形，标「标签 距离」（RKT；炸弹 GREN、凝固汽油弹 NAPALM 按各自的弧线）。之前是沿炮口方向的直线（不下坠），409 的火箭因此落点偏远（5° 俯射 50 m 高：直线 572 m，实际 429 m） | 弹道 H（§7.3）；落点与实弹是否重合需实机看 |
| 飞行瞄准点 | 鼠标瞄准飞行的青色方框旁标 `FLY`（`hud.cpp` `FlightAim`），和武器的绿色弹着圈 / 黄色红色锁定框 / 菱形区分开；战斗机的方框不标（它同时是机头机炮的方向） | 设计 |

**离线验证**（`tmp/heli_sight_check.cpp`，不入库，用 cl 编译后跑 `src/sight.h`）：`RoundAfter` 与逐帧步进在 410 / 506 / 410-02 三种炮、
4 个方向、带继承速度时，寿命内每帧最大差 < 1 mm；平地（y=0）射线模拟：410 炮 50 m 高平射落在 659.6 m（逐帧折线与地面交点 660.9 m，
15 帧一段的弦在弧线下方，掠射时略近，差 0.2%），8 m/帧的 410-02 落在 879.5 m（881.3 m）；506 机炮平射寿命内落不了地，止于 160 m
（4 m/帧 × 40 帧，重力系数 0）；从 100 m 下俯 20° 时 410 落地、506 够不着（斜距 292 m > 160 m），结果都符合。

**需实机确认**：弹着圈是否落在炮弹实际打到的地方（炮口偏移、门炮炮塔转动时 `MeanMuzzle` 的方向是否就是射出方向、散布）；
红线隐藏 / 恢复（ini 改 0 再改 1）在风神驾驶座、布鲁特左右门炮、602 上都正常；距离文字的位置和可读性；与原版准星 / 雷达是否重叠；
409 的炮塔机炮弹着圈跟着炮塔转、火箭菱形落点与实际弹着的差（加速段的下坠）、506 导弹的锁定框与原版锁定标记是否重合。602 的 SGO 类是 `Vehicle506_Helicopter`（Root.cpk 静态核对），与 506 同一个 vtable，在 `heli.cpp` 的直升机表里。

## 7. 原版载具 HUD 与弹着点（2026-10-06，`src/vhud.cpp` 收集、`src/rounds.cpp` / `src/rounds.h` 算弹道、`hud.cpp` `StockVehicleHud` 画）

用户要求：「把所有原版载具都改成咱们的显示，做独立 hud，弹着点也加上」「火箭落点按直线算，会和实际有偏差，改一下」。ini `StockVehicleHud`（默认 1；0 = 原版红线、不画这套 HUD）。

### 7.1 覆盖哪些载具

`crew.cpp` `kClasses` 挂了输入钩子的全部类（玩家坐任一座位时）：402_Rocket（Naegling / 喀秋莎 / 榴弹炮底盘）、403_Tank、404_Tank（Titan）、502_GroundRobo（Depth Crawler，第 4 槽）、503 / 511 Bike、504_begaruta / Begaruta（机甲）、505_Tank、510_Maser、601_Tank、603_Flak、612_nix、Car（Grape、卡车）以及直升机类。排除：插件机体（`BodyOf != none`：喷气机、潜舰、玩家战机）。原版直升机只用这里的「挂载」一行（`HeliStrip` 底行），瞄准具仍是 §6、仪表仍是 `HeliHud`。

**501_FortressRobo（巴尔加）**：`kClasses` 已挂它的每帧输入 0x60AEC0（NPC 驾驶时加的），`StockHudFrame` 也会对它跑；它的武器（V605 加农 Weapon_VehicleSwingShoot）在这套 HUD 里画成什么样，还没有实机看过（L）。拳脚和加农扫射的落点由 `barga_aim.cpp` 单独画，见 [feature-barga-aim.md](../plans/feature-barga-aim.md)。

### 7.2 数据（游戏线程，`StockHudFrame`，`AimLines` 之后）

| 项 | 来源 | 可信度 |
|---|---|---|
| 种类 | `crew.cpp` 的类名（`VehicleClassName`，`_` 换空格、大写） | H |
| 车头 / 炮口方向 | 车体矩阵第 2 行（`+0x60+0x20`）/ 座位第一件能读炮口的武器的 `edf::MeanMuzzle` 方向（开火 `0x6969A0` 的同一读法） | H |
| 镜头方向 | `CameraRay`（上一帧的 view-projection 求逆） | H（同 `launcher.cpp`） |
| 速度 | 载具位置按游戏时钟的差分（水平），0.25 s 一阶平滑 | 设计 |
| HP | `+0x2F8` / `+0x2F4` | H |
| 武器 | 座位 `+0xC8` holder 列表（最多 6 件），弹数 `+0xBE8`、弹匣 AmmoCount `+0x248`（`0x68C567`，四舍五入成整数） | H |
| 装填 | 照原版武器状态 `0x692100`（武器栏读的那个）：弹数 ≤ 0、射击间隔 `+0xE0C` 已走完、`+0xF18` 为空时，`+0x22C > 0` 用 `1 − +0xE7C / +0x22C`，否则 `1 − +0xE68 / +0x20C`（ReloadTime，`0x68C9DD`；`ReloadInit` 在 `0x68EAA5` 从 `+0xE68` 扣掉一段，所以 `+0xE68` 是剩余帧数）。剩余秒 = `+0xE68 / 60`。`+0x20C < 0` = 不装填（打空就 EMPTY）。`rounds.cpp` 核对 `0x692100` 读这些字段的 7 条指令和 AmmoCount 的写入 `0x68C55C`，不符（`status=0`）就只显示弹数 | 公式 H；`+0xE68` 是剩余帧 **M**；`+0x22C` 那种的单位没查（不显示秒） |
| 选中的挂载 | `SetStockSelectedStore(vehicle, seat, index)`：给 `feat/ov-payload` 的切换挂载每帧调用（index = 座位 holder 列表的下标），2 帧内没调用 = 不显示选中 | 接口 |
| 威胁 | `MissilesHomingAt`（锁定点在载具 30 m 内的导弹）、`jet::LockersOf`（锁定它的敌机），与战斗机威胁圆环同源 | H（同 §5） |

### 7.3 弹种与弹道（`rounds.cpp`）

**弹种**：武器 `+0x7F8` 是 AmmoClass 的工厂对象（`0x68D4D0` / `0x68D53A`），它的 vtable 决定子弹类。插件对 15 个工厂 vtable 在加载时逐个核对 RTTI 名（`.?AVFactory@<类>@@`，vtable−8 的 COL → TypeDescriptor+0x10），对不上的那一类当作未知（标 `WPN`，按弧线）。

| 工厂 vtable | 类 | HUD 标签 | 画法 |
|---|---|---|---|
| `0x17A3E90` / `0x17A3ED0` | SolidBullet01 / SolidBullet01Rail | GUN / CANNON | 弹着圈 |
| `0x17A3878` / `0x17A4440` | RocketBullet01 / SolidExpBullet01 | CANNON | 弹着圈 |
| `0x17A1688` / `0x17A16C8` | GrenadeBullet01（/ MapNoDamage） | GREN | 黄色十字（喀秋莎同款）+ 距离 + 飞行秒 |
| `0x17A1BD0` | MissileBullet01 | CP[0]=0：RKT（火箭弹道）；否则 MSL（锁定框） | 菱形 / 锁定框 |
| `0x17A1DA8` / `0x179F9D8` | MissileBullet02 / HomingLaserBullet01 | MSL / HLASER | 锁定框 |
| `0x179FC60` / `0x179E2D0` / `0x179ECA8` | LaserBullet01 / EfsBullet / EfsExposureBullet | LASER / BEAM | 弹着圈 |
| `0x17A12F0` / `0x17A20A0` / `0x17A14A0` | FlameBullet02 / AcidBullet01 / NapalmBullet01 | FLAME / ACID / NAPALM | 弹着圈（NAPALM 十字） |

飞行超过 2.5 s 的弧线弹也画十字（迫击 / 榴弹的高弧）。`LockonType`（`+0x6B0`）= 1 的武器一律按锁定框（与 §6 导弹同读法）。

**弧线弹**（除 MissileBullet01/02 外，各类第 5 槽更新都不写速度：RocketBullet01 `0x287E40`、SolidBullet01 `0x28BD30`、GrenadeBullet01 `0x264AB0`、Laser `0x2535C0`、Flame `0x2622A0`、Acid `0x2735B0` 只调核心 `0x235D50` 和特效，H）：子弹核心的 BulletControl（`0x233CB0` / `0x2349D0`）每帧 `v += g/60`、`p += v/60`（`0x233DC4`、`0x234AA7`，H），即 §6 的同一模型：速度 = 炮口方向 × AmmoSpeed + 载具速度 × AmmoOwnerMove / 60，每帧加 AmmoGravityFactor × 世界重力 / 3600。榴弹 / 滚动弹接地后的弹跳、滚动不模拟（只要第一次着地点）。

**火箭（MissileBullet01，CP[0] = 0）——之前按直线算的那个**。逆向结论（H，除注明外）：

| 项 | 位置 | 内容 |
|---|---|---|
| Ammo_CustomParameter 在武器里 | `weapon+0x8E8` | SGO 读取 `0x68D9DB`（`lea rcx,[rsi+0x8E8]`）；开火把 `weapon+0x830` 起的参数块交给每发子弹（`0x69712F`），导弹构造读的是自己的副本 `+0xB98`（`0x267AB6`）：`0x8E8 − 0x830 = 0xB98 − (0x140 + 0x9A0)` 对得上 |
| 读取方式 | 变体：16 字节 + `+0x10` 的 tag（0xFFFF 空，2 = SGO 文档节点 `{doc, 节点号}`） | 构造函数经三张按 tag 索引的表读：`0x179EAF0` 取子项（tag 2 = `0x2390D0`）、`0x179EAA8` 取数（`0x2390B0` → `0x52F50`）、`0x179EEF0` 取个数（`0x240AF0`）。`0x52DE0` 取子项**不检查下标**，所以插件先取个数再取子项。整数是四舍五入（`0x239130`） |
| 状态 | 导弹对象 | 自身速度 `+0x13D0`（构造：核心初速 − 继承速度，即炮口方向 × AmmoSpeed）、继承速度 `+0x13E0`（构造 `0x268F07`：发射参数 `+0x50`）、每帧重力 `+0x13F0`（`0x268F5E` ← `0x231C10`：核心重力 `+0xBA0` × (1/60)²）、年龄 `+0x1400`（从 0，`0x26AB8C` 每帧 +1） |
| 点火前（年龄 < CP[7][0]） | `0x26A92E`–`0x26A9D0` | 继承 ×= CP[7][1]；自身 ×= CP[7][2]（没给 = 1，`0x2680D5`）；继承 += 每帧重力 |
| 点火后 | `0x26AA17`–`0x26AB25` | 继承 ×= 0.9（`0x17A1D80`）；CP[0]=0：自身速度长度 += CP[4]（`0x4D940`：不小于 0，零向量不变）、再限制到 CP[6]（`0x23F4E0`），方向不变（只按它转模型矩阵）；CP[0]=1/2 走导引 `0x269AF0` / `0x269EE0` |
| 位移 | `0x26AB2C` → `0x235540`、核心 BulletControl | 交给核心的速度 = (自身 + 继承) × 60；BulletControl 再加一次重力后移动：**每帧位移 = 自身 + 继承 + 每帧重力**。下一帧速度又由自身 + 继承重写，所以点火后下坠**不累积**（每帧固定一个重力量）；点火前的下坠在继承速度里累积并按 CP[7][1] 衰减 |
| 随机极速 | `0x2687E1` | 只对 CP[0] = 1/2 且有 CP[10] 时把 CP[6] 乘一个随机系数；火箭（CP[0]=0）不受影响 |

`src/rounds.h` `Motor` 就是上表的逐帧步进；`rounds.cpp` 核对上表的每处指令字节、三张表的 tag-2 项确是这三个函数，不符就整块关掉（日志 `HOOK rounds custom=0`），此时 MissileBullet01 全部按「锁定框」处理，不再画直线。

原版数值（Root.cpk，`tools/rounds_check.cpp` 用的就是这些）：

| 武器 | AmmoSpeed | 重力系数 | CP[4] 加速 | CP[6] 极速 | CP[7] | 寿命 |
|---|---|---|---|---|---|---|
| `V_409HELI_MISSILE01`（Nereid 火箭） | 0.5 | 1.0 | 0.03 | 10 | [90, 0.98] | 2400 |
| `V_502_GROUNDROBO_MISSILE01_L/R`（Depth Crawler，LockonType 0） | 0.1 | 0.75 | 0.08 | 1.5 | [0, 0.98] | 480 |
| `V_504BEGARUTA_ROCKET01_L/R` | 0.1 | 0.75 | 0.01 | 10 | [0, 0.98] | 1200 |

409 的火箭先以 0.5 m/帧滑行 90 帧（1.5 s）、一路下坠，才点火：点火时已在发射线下方 10.4 m，1000 m 处约低 12.9 m；从 50 m 高俯 5° 发射，直线说落在 572 m，按真实弹道落在 429 m——这就是用户看到的偏差。另外两种一出膛就点火，1000 m（或寿命尽头）只低 1.3–1.5 m。

**落点**：`rounds::FirstHit`——按上面的步进每 15 帧一段打一条地图射线（`MapRay`：地形和建筑，不含水面和载具），第一处命中即落点；最远找 3000 m（近景镜头的远裁剪）。

**对着敌人 / 对空（2026-10-06，`src/roundaim.h` `GunSight`，`vhud.cpp` `RangeTarget` / `GunMarkOf`）**：用户开 E551（`V_505TANK_DLC_CANNON04L`：11 m/帧、重力系数 0.25、寿命 600 帧、AmmoOwnerMove 0）对着天上的飞碟，HUD 显示「CANNON 3132 m」，反馈「这个好像一直不动也对不上」。日志（`Debug=1`）同期每 2 秒一行都是 `CANNON 24/32 ... hit 0 3132m 4.8s`。

- 根因：没打到地面时弹着圈画的是 `FirstHit` 在 3000 m 处截断的弹道终点（15 帧一段才判一次距离，所以是 3132 m 而不是 3000 m）。这一点只取决于炮口方向；对空时炮塔镜头把炮膛线对准视线 800 m 外的点（`turretcam.cpp` `AimPoint` 的 `kAimFar`），所以这一点永远在屏幕中心附近（离线：视线仰角 5°–60° 时离中心 0.08°–0.47°）——「一直不动」；它表示的是 3 km 处的下坠，和飞碟的距离、移动都无关——「对不上」：静止的飞碟误差不大（这门炮下坠小、视差和下坠互相抵掉一部分：600–2500 m 时把旧弹着圈压在飞碟上只偏 1.8–5.6 m），但飞碟一动就差得远（横穿 40 m/s：600 m 偏 36 m、1200 m 偏 72 m、2000 m 偏 121 m、2500 m 偏 151 m），因为它完全没有提前量。
- 原版怎么做：原版没有弹着点，只有炮口的红色瞄准线（`docs/re/aim-line-re.md`）：`0x6B3660` 每帧以炮口为起点，每段走「炮口方向 × AmmoSpeed × custom_parameter[1]」、再加「世界重力 × AmmoGravityFactor / 3600」（`0x6899F0` 的循环：`v += g`、`p += v`），画 custom_parameter[0] 段（如 60 段 = 1 秒的飞行）。即只画炮弹头一段的弧线，不算目标、不算提前量；这条线在这套 HUD 开着时被隐藏。
- 改法：取屏幕中心 5°（`kPickCone`）内最近的敌人锁定点（`VisitEnemies`，`proteus.cpp` 标记的同一取法），选中后偏到 15°（`kKeepCone`）内仍跟着它（把弹着圈压到提前量标记上时视线会离开目标一个下坠 + 提前量的角度），速度按锁定点逐帧位移、0.3 s 平滑（超过 300 m/s 视为重生、清零）。对弧线弹（不含榴弹类高弧和火箭）按游戏同一逐帧步进求炮弹对这个敌人的最近经过（`roundaim::Nearest`，算上敌人速度和本车速度 × AmmoOwnerMove）：弹着圈画在那一刻炮弹的位置、提前量标记（十字圆圈，`hud.cpp` `LeadMark`，战斗机机炮瞄准具同一画法）画在那一刻敌人的位置，旁标到敌人的距离；最近经过在寿命结束处（够不着）时两者变暗。炮弹在经过敌人之前先打到地图：照旧画落地点。都没有：只画炮膛十字和武器名（暗色），不再画 3000 m 那一点。
- 离线（`tools/rounds_check.cpp` `SkySight`，E551 的炮和镜头位置）：玩家把新的弹着圈压到提前量标记上时，上面 8 种情形炮弹都在 0.5 m 内经过飞碟（实测 0.00 m）；把 `GunSight` 的测距分支去掉（变异），这 8 条全部变红。

### 7.4 画法

- 弹着点：弧线 = 直升机同款瞄准十字 + 弹着圈（旁标「标签 距离」）；准星附近有敌人时弹着圈测距到它、加提前量标记（十字圆圈，§7.3「对着敌人 / 对空」）；既没打到地图又没有敌人时只画瞄准十字和标签（暗）；高弧 / 榴弹 = 黄色十字（`ImpactCross`，与喀秋莎同一画法）+「标签 距离 飞行秒」；火箭 = 空心菱形；导弹 = 锁定框 / 未锁定时炮口方向的暗圆环 + LockonRange。同标签、落点相距 2 m 内的（左右成对的炮）只画一个。选中的挂载标签加方括号。喀秋莎的发射架（`edf::Lofted`：`kMarkLofted` / `kMarkKatyusha`）由 `launcher.cpp` 照旧画十字和散布圈，这里只在列表里列出（ROCKETS），不重复画。
- 顶部航向带：以炮口方向为中心，车头方向用琥珀色小三角 + HULL 标在带下。
- 屏幕下方中线左侧：车体 / 炮塔指示（圆环的上方 = 镜头朝向；车体轮廓按车头相对镜头转，青色线 = 炮口方向）、种类与座位、速度、HP 与血条、每件武器一行（弹数 / 弹匣，装填中 RELOAD 百分比与秒，琥珀色；不装填打空 EMPTY 红色），上方告警（MISSILE! / LOCKED / HULL CRITICAL / NO AMMO）。
- 威胁：战斗机的雷达告警圆盘（`RwrScope`，受 `PlayerJetThreatHud` 控制）镜像到中线右侧（`RwrCentre` 的 `side` = +1）：在左侧时它的框
  （中心 W/2−486s、0.80H−96s，半径 86s）正好压在车体 / 炮塔块上（圆环中心 W/2−460s）。离线核对：`tools/hud_view` 的
  `StockLayoutApart` 在 1920×1080 与 2520×1080 下分别画圆盘和整块（含钻头那行），两者外框不相交（旧位置时两种宽度都相交）。
- 一门炮的标记只留一组：`TurretMark`（炮塔镜头）的白方框在这套 HUD 开着时不画。（EDF6AutoTurret 的预瞄圈 2026-10-25 删除：
  它和这里的提前量标记是同一件事的两份，见下「自瞄开关提示」。）
- 钻头战车：`DrillPanel` 只在这套 HUD 不画时出现；HUD 开着时转速 / 热量是块里的一行，过热进告警行。
- Nix：`PlayerNixTorso`（`nix.cpp`）的腿朝向 / 躯干方向代替车头 / 炮口画进圆环，扭腰极限画成环外两个刻度，信息行加 TWIST。
- 红线：`StockVehicleHud=1` 且 HUD 能画（`HudReady`）时，玩家座位的原版瞄准线按 `docs/re/aim-line-re.md` 第 7 条隐藏；原版准星（屏幕中心的图标）没有动——例外：插件画出车载瞄具视场（放大，或第一人称 1 倍的炮手瞄准镜）时，看瞄具那名士兵的原版准星不画（2026-10-21，`src/scope_hold.h`，见 `docs/feedback/feedback-2026-10-21-bmpt-vulcan-fp.md`）。

### 7.5 需实机确认

- 对空 / 对敌测距：选中的是不是玩家想打的那个（屏幕中心 5° 内最近的）、提前量在飞碟变向时的跟随（0.3 s 平滑）、FireAccuracy 大的炮（E551 的炮是 0.025 rad，1000 m 处散布可达 25 m）弹着圈压上后的命中率。
- 每种载具的弹着圈 / 十字 / 菱形是否落在实际弹着处（尤其 409 火箭点火前的下坠、Depth Crawler 火箭、Titan 主炮、Grape、榴弹炮）；子弹核心每帧「先类更新、后 BulletControl」的顺序（差一帧，M）。
- `+0xE68` 剩余帧、`+0x22C` 那种装填的显示；弹匣 AmmoCount 与原版武器栏是否一致。
- 下方信息块的位置是否与原版 HUD（武器栏、载具血条）重叠；车体 / 炮塔指示的方向（转炮塔时青线是否跟着转）。
- 502 Depth Crawler 的输入槽是第 4 槽（每帧都来）；Car 类只有带武器的才有弹着点。

## 8. 座舱告警（2026-10-06，`src/warn.cpp` 决定，`hud.cpp` `Annunciator` / `GroundCue` / `StallCue` / `RwrScope` 画）

用户要求把一行告警文字换成「更现实」的：告警灯板、近地 V 形 + 大叉 + 拉起箭头、失速升力条 + STALL 框、雷达告警圆盘。全部由游戏线程每帧一次的 `WarnTick` 决定（`PlayerJetHud` / `PlayerHeliHud` / `GearHudLatest`），整份发布，`HudPublish` 拷进快照，绘制线程只读快照；声音同一处决定（`jetaudio.cpp` `Warn`），屏幕和耳朵不会各说各的。

| 项 | 做法 | 可信度 |
|---|---|---|
| 近地 | `ClosureIn`：下降率 × 6 s 内触地（快于着陆允许的下沉：机翼 `kLandSink` 10 m/s，旋翼机按机种 `landMax`，原版直升机下降键 6 m/s + 1）或沿速度 6 s 的地图射线撞上比脚下地面高 5 m 以上的东西；≤3 s PULL UP，否则 TERRAIN（撞高处）/ SINK RATE（往下撞地）。原来的 `PullUpNeeded`（3 s）是它的 3 s 部分，结果不变 | 设计；`tools/warn_check.cpp` 离线验证 10 种情况 |
| 拉起箭头 | 从速度矢量（悬停时机头）指向「航迹朝世界上方转」的屏幕方向：投影对方向的导数 `(u·w_b − b·w_u)`（裁剪坐标），速度矢量在屏幕外也对。最初用两点相减，陡降时一个点在屏外、另一个在屏内，箭头朝下（`tools/hud_view.cpp` 离线画出来发现） | 公式 H |
| 失速 | 本飞行模型没有迎角，失速按「航迹需要的升力 / 机翼此刻能给的最大升力」（`playerjet.cpp` Air 的 `across·kStallWarn / most`，≥1 即 STALL），升力条显示这个比例 | H（与 `j.stall` 同一式） |
| 雷达告警圆盘 | 机头朝上；方位 = 威胁相对本机水平机头的方位角（与镜头无关）；半径按 √(距离/5 km)；发射 = 追来的导弹数比 1.5 s 内记得的最多数还多（锁定点在追踪半径边上进出不算新发射） | 设计 |
| 灯板位置 | 航向带下方 44 px（1080 线）固定一排；俯仰梯升到那里时被灯板的底色压住 | 离线排版 |

离线：`hud_view` 把 `hud.cpp` 整个编进来，用一块假的「EDF.dll」内存（四边形和文字函数的 RVA 处写跳转到记录函数），画出喷气机 PULL UP / TERRAIN、旋翼机 PULL UP、原版直升机 SINK RATE 四个场景的 PNG；字体是替代品（每单位字号 40 px），只看排版。

**需实机确认**：灯板、圆盘、升力条与原版 HUD（雷达、血条、武器栏）是否重叠；V 形和箭头在追尾镜头下的方向感；TERRAIN 在城市低飞时是否太吵（楼顶 5 m 的门槛）。

## 9. 原版武器栏与油箱（2026-10-06，`src/stockgauge.cpp`，ini `HideStockGauges`）

用户要求：「删掉原版挂载和油料显示。选择挂载等改成我们自己的hud显示」。

### 9.1 原版载具武器栏怎么画（H，反汇编）

| 项 | 内容 | 可信度 |
|---|---|---|
| 类 | `HUiHudWeapon`（vtable `0x17FD150`），载具用的是单独一个实例：布局 `app:/ui/lyt_HudWeaponGuageVehicle.sgo`，构造函数在 `0x82DBEF` 写 `+0xC60 = 1`（步行的左右武器栏是同类的另外几个实例，`+0xC60 = 0`） | H |
| 布局树 | `Guage_Root → WeaponGuageBase → 5 × WeaponGuage(TextName, TextRemain, TextLoaded)`（Root.cpk `UI/LYT_HUDWEAPONGUAGEVEHICLE.SGO` 的 `layout_tree`）：最多 5 块 | H |
| 更新（slot 1，`0x832B30`，每帧） | 把 `+0x778` 的拥有者（SceneObject）`__RTDynamicCast`（`0x12DA7AA`，类型描述符 SceneObject `0x2006450` → SoldierBase `0x2006428`）成 SoldierBase；`+0xC60` 时：士兵 `+0x1550`（所乘载具的控制块）活着、`+0xC61 == 0` → 置 `+0xC61 = 1`，把座位（士兵 `+0x1540`）`+0xC8` 里有武器的 holder 下标逐个 push 进 `+0xC68` 缓冲（数据 `+0xC70`，个数 `+0xC80`，8 字节）；下车 → `+0xC61 = 0`、`+0xC80 = 0`（`0x832D00`）。**一次上车只列一次** | H |
| 布局（slot 2，`0x831A40`） | 只在 `+0x770`（脏标记）置位时运行并清掉它；载具实例：`+0xC61` 为 0 直接返回；否则按 `+0xC80` 个下标（倒序）逐块填名字 / 余弹 / 弹匣并 `panel+0x1F8 = 1`，池里剩下的块 `panel+0x1F8 = 0`（`0x832348`） | H |
| 谁读这张表 | 位移扫描：`+0xC68..+0xC80` 只出现在构造函数和上面两个函数里；开火走载具自己的 holder（`docs/re/aim-line-re.md`），不经过 HUD | H |
| `+0x1F8` | 布局节点的显示标记（布局函数自己用它显示 / 隐藏面板） | H（用法）；渲染每帧读它 M |

### 9.2 插件怎么去掉它

不跳过绘制、不碰布局节点：只在更新（vtable slot 1 改指 `UpdateHook`，其余原样调用）前后改这张表。

- 本帧要隐藏（玩家所乘载具 = `SetStockGaugeCover` 发布的那台，`HideStockGauges=1`、`Enabled=1`）且表非空 → `+0xC80 = 0`、`+0x770 = 1`：布局函数自己把 5 块全藏起来。
- 不再隐藏（插件 HUD 不再列这台的武器、改了 ini）→ 更新前 `+0xC61 = 0`、`+0xC80 = 0`：原版更新按座位重新列表，再置脏让布局显示。
- 换座位（`seatswitch.cpp`，人还在车上，`+0xC61` 不会复位）：原版会拿旧座位的下标读新座位的 holder 数组（`0x831EC0`：`[seat+0xC8 + idx*8]`，不检查个数），新座位武器少时越界读。插件记下列表对应的座位，座位变了就照上一条重新列表（原版缺陷，顺带修，M：未实机复现越界）。
- 每个实例一条记录（本地分屏最多两个）；表的主人不是插件 HUD 所讲的那台载具（另一个本地玩家）就不动。

`SetStockGaugeCover`（`hud.cpp HudPublish`，游戏线程，每帧）：与 `HudDraw` 同一组条件——插件战机 / 旋翼机的座舱（`CockpitStrip` / 旧 `Cockpit` / `HeliStrip` 都列挂载）、`StockBlock`（`StockVehicleHud` 覆盖的原版载具）、开 `HeliFlightHud` 的原版直升机（`HeliStrip` 列 `StockStores`），且文字能画（`textOk`：列表是文字）。所乘载具取 `PlayerHuman()` 的 `+0x1548` / `+0x1550`。

签名（`InstallStockGauges`，任一不符就不挂钩、原版不变）：`0x832B30` 函数头、`0x832BAE` 的 cast 调用（两个类型描述符）、`0x832C48` 载具分支、`0x832C85` 座位读取、`0x832CB2` 列表缓冲、`0x832D00` 下车清表、`0x831A96` 脏标记、`0x831BB4` 按个数显示、`0x832348` 隐藏剩余面板。

### 9.3 护甲 / 载具耐久条（2026-10-09 起坐车时隐藏）

`HUiHudPowerGuage`（`lyt_HudPowerGuage01.sgo`）：`layout_tree` 是 `Guage_Root → PowerGuage(PowText, DefText) / PowerGuage_Secondary / PowerGuage01_Vehicle(TextVehicle)`，同一块仪表里既有玩家自己的护甲也有载具耐久。载具的条不是一个布局节点：布局函数 `0x8277B0` 把 `载具 HP / 最大 HP` 作为参数 `bar_vehicle`、`V_Base`、`V_scale` 写到 `+0x950` 节点上（H）；`+0x950` 是构造时从 `PowerGuage01_Vehicle`（`+0x940`）的 `+0x98` 取来的，按布局树应是它的父节点 `Guage_Root`（M）；数字在 `TextVehicle`（`+0x960`，H）。只隐藏 `PowerGuage01_Vehicle` 去不掉那条（L），动 `Guage_Root` 会连玩家护甲一起藏掉。插件 HUD 只有 `StockBlock`（和 `PlayerJetFlightHud=0` 的旧座舱面板）显示载具 HP，玩家护甲则没有替代，所以这块仪表一律保留。（以上是 2026-10-06 保留它的理由。）

2026-10-09 用户：「上了载具以后，可以把原版的左上角的血条hud隐藏吧，我们已经有自制的hud了」。改为坐车且插件 HUD 覆盖所乘载具时整块隐藏（玩家护甲一起，下车即恢复）：

| 项 | 内容 | 可信度 |
|---|---|---|
| 类 | `HUiHudPowerGuage` vtable `0x17FCC98`（构造 `0x825250`，`0x825290` 写 vtable）；第 1 槽更新 `0x827010`，第 2 槽布局 `0x826250`；拥有者 `+0x778` / `+0x780` 与武器栏同一基类字段（`0x827082`） | H |
| 根节点 | HUiHud 基类 `0x816080` 按名字 `Guage_Root` 找节点存到对象 `+0x788`（弱引用，控制块 `+0x790`，`0x816101`）；构造在 `0x825438` 调它。基类更新尾 `0x816AE0` 把对象 `+0x7A0..+0x7D0` 的矩阵写到这个节点 `+0x170`（根节点的变换） | H |
| 显示标记 | 布局节点 `+0x1F8`：节点构造 `0x7E999C` 置 1；武器栏布局用它藏面板（`0x832348` 写 0）。全 .text 扫 `+0x1F8` 写入：护甲仪表自己的代码（`0x823260..0x827B40`）和 HUiHud 基类更新都不写 | 写入者 H；根节点为 0 时整个子树不画 M（由武器栏面板的子文字随面板消失类推，未实机） |
| 插件 | `stockgauge.cpp ArmorHook` 串在第 1 槽后：与武器栏同一覆盖判据（`SetStockGaugeCover` + 仪表拥有者所乘载具），按住时根节点 `+0x1F8 = 0`；记录用 `map_stock_hud.h` 的 `maphud::Record`（每块仪表一条，`src/stock_armor_hud.h` 选槽），放开时写回按住前的值；换关 `ResetStockGauges` 推进代数，旧记录不再盲写 | 设计 |

签名（`InstallStockGauges` 内的 `InstallArmorGauge`，任一不符只关这一项）：`0x827010` 函数头、`0x825290`、`0x825438`、`0x8160C7`（`Guage_Root` 字符串）、`0x816101`、`0x827082`、`0x7E999C`。离线 `tools/armor_hud_check.cpp`（上车 / 换座 / 下车 / 被毁 / 开关 / 换关同地址 / 双人 / 旧记录让位）。

插件 HUD 代显（2026-10-09 追加，用户：「让护甲显示在咱们的hud不就行了」）：仪表自己的数据源是拥有者士兵 `+0x2F8` / `+0x2F4`（更新 `0x827126` 求比值写 `+0xAEC`；布局 `0x826A83` / `0x826A9C` 取整显示），载具耐久是载具 `+0x2F8` / `+0x2F4`（布局 `0x8277B0`），低护甲：`0x827723` 比值 ≤ `0x1765A14` 处的 0.25 时置 `+0xB01`（H）。`ArmorHook` 只在按住隐藏时把这几个数发布给 `hud.cpp`（`armorhud::Publish`，`PlayerStockArmor`）：`StockBlock` 车体条下一行 ARMOR；没有车体耐久行的飞行 HUD / 沙扎比在左上画 `ArmorPanel`（HULL + ARMOR）。只对插件 HUD 的玩家（`PlayerHuman`）隐藏与代显。

**需实机确认**：坐车时左上角护甲 + 耐久条整块消失、下车恢复；`HideStockGauges=0` 时保留；地图打开 / 过场（镜头 `+0x200`）与本隐藏叠加后关地图仍按坐车状态。

### 9.3.1 操控敌人时：玩家的护甲条和武器栏换成受控敌人的 HUD（2026-10-19）

用户：「操控怪物的时候玩家hud没有改成怪物的hud，记得改一下」。

| 项 | 内容 | 可信度 |
|---|---|---|
| 武器栏的根节点 | `HUiHudWeapon` 的构造 `0x82D070`：`0x82D0B9` 写虚表 `0x17FD150`，`0x82D372` 调 HUiHud 基类 `0x816080`（按名字 `Guage_Root` 找节点，存到 `+0x788`，控制块 `+0x790`）。Root.cpk 里 `UI/LYT_HUDWEAPONGUAGEL / R / SUBWEAPONGUAGER / ENERGYGUAGE_R / VEHICLE` 这几个武器栏布局都有 `Guage_Root` | H |
| 隐藏方式 | 和护甲条一样：在已经串接的更新槽 1（`UpdateHook` / `ArmorHook`）跑完之后，用 `stock_armor_hud.h` 的记录把根节点 `+0x1F8` 压成 0；租约结束那一帧写回原值（原本隐藏的仍然隐藏）。不跳过任何绘制调用 | H（代码）/ 未实机 |
| 谁算「在操控」 | `EnemyControlReplacesPlayerHud`：这个仪表的 owner（`+0x778`）或它转成的 SoldierBase，在已发布的会话中有 `phase == active` 的租约。会话在等待、恢复期间照常显示玩家自己的 HUD | H（代码） |
| 不隐藏的 | 雷达（已经跟随受控体）、伤害标记、`CenterReloadIcon`（在 `Guage_Root` 之外，只在换弹时出现） | 设计 |
| 准星（2026-10-21 起隐藏） | 用户：「操控怪物的时候没隐藏武器准星」。`HudPlayer_CrossHair` 第 3 槽 `0x8039F0` 已由 `infantryscope.cpp CrossDrawHook` 串接；它的士兵 `+0x580` 满足 `EnemyControlReplacesPlayerHud` 时直接返回（与原函数自己的不画路径一样），租约结束下一帧照常画。守卫 `tests/enemy_control_crosshair_guard.py` | H（代码）/ 未实机 |
| 替代显示 | `hud.cpp EnemyControlHud`：左上角是名字、HP 条和数值、阵营、原角色保护说明；右下角是「键 / 手柄 → 攻击」，每行带原生状态（冷却、不可用、进行中），放不下的进 M 卡 | 设计 |

签名 `kWeaponRootSigs`（任何一项不符都只关掉这一项）：`0x82D0B9`、`0x82D372`、`0x8160C7`、`0x816101`、`0x7E999C`。离线检查：`tools/armor_hud_check.cpp EnemyWeaponGauges`（五个仪表同时压住，再逐个按原值还原），以及 `tests/enemy_hud_layout_test.cpp HudCase`（四种语言、六种视口）。

### 9.4 油箱（FuelTank）

| 项 | 内容 | 可信度 |
|---|---|---|
| 结构 | `+0` 启用（byte）、`+4` 容量、`+8` 剩余、`+0xC` 每单位输入的消耗（float）；`0x5EFA70(tank, 容量, 消耗)` 建立（来自 `vehicle_setup[2] = [999900, 1.666]`），`0x5EF8E0(tank, 输入)`：剩余 −= |输入| × 消耗，耗尽时把输入按比例截掉 | H |
| 位置 | 直升机基类（slot 46 `0x6530E0`，506 / 409 / 410 共用；插件飞机是 506 机体）`+0x1690`（`0x6532B0` 建立、旋翼 `0x651A0E` 消耗）；`Vehicle503_Bike`（vtable `0x17DA508`）`+0x29B0`（`0x617E52` 建立、`0x6179D3` 消耗）；`Vehicle511_Bike`（`0x17DBDF8`）`+0x2B00`（`0x61F689` / `0x61F273`） | H |
| 和 FUEL 武器 | 每个有油箱的载具每个座位都列着 `v_fuel01`（`Weapon_VehicleShoot`，AmmoCount 1），原版武器栏把它当一件武器显示，余弹即燃料（用户截图 FUEL 999571）。谁把燃料写进它的余弹没追（L）；插件直接读油箱 | 显示 H（截图）/ 写入 L |
| 剩余时间 | 剩余的下降量按游戏时钟求速率（2 s 一阶平滑，加油 / 回升时重测），剩余 ÷ 速率；100 分钟以上不显示 | 设计 |
| 插件战机 | 机体的旋翼输入被插件写 0（`playerjet.cpp`），引擎开着时旋翼保持怠速 0.13（`docs/re/heli-input-re.md`），所以油箱按怠速慢慢下降：0.13 × 1.666 每帧 ≈ 13 每秒，满箱约 7.7 万秒（21 小时） | 怠速消耗 M（与截图的 999571 量级吻合） |

显示：战机 `CockpitStrip` 的那行（`THR 80%  FUEL 62%    GUN 1786  挂载…`）、旧座舱面板的油门行、旋翼机和原版直升机 `HeliStrip` 的中间一行、原版载具块的信息行；`FuelLow`（< 15% 或 < 60 s）点亮告警灯板的 **LOW FUEL**（`warn.h` `kWarnFuel`，琥珀色告警），原版载具块是 LOW FUEL 一行，旧座舱面板是提示行。油箱不再算进 `StockBlock` / `StockStores` 的武器（以前是一行「GUN 999571」）；插件战机的挂载行以前不含机炮（`ReadStores` 只读挂载），原版武器栏去掉后机炮余弹没了出处，所以挂载行前加 `GUN n`：座位 0 里既不是挂载（`IsStoreWeapon`）也不是油箱的武器，取余弹最少的那门（左右两门一起打）；`SetStockSelectedStore` 的下标仍按 holder 列表，换算到跳过油箱后的武器行。

离线：`tools/hud_view` 新增 `jet_lowfuel`（8%、5:12、LOW FUEL）；`heli_sinkrate` 显示 `FUEL 41% 30:30`，`rotor_pullup` 显示 `FUEL 62%`。

**需实机确认**：插件战机 / 原版直升机 / 坦克 / 摩托上原版武器栏消失、步行和巴尔加时还在；`HideStockGauges=0` 或关掉 `StockVehicleHud` 后（同一次乘坐中）武器栏回来；换座位后武器栏（`HideStockGauges=0` 时）显示新座位的武器；FUEL 百分比与原版数值一致；开火、切换挂载不受影响。

## 挂载图标条与自瞄开关提示（2026-10-06，`src/hud_cue.h`）

- 用户：「切换挂载应该有图片显示，而非仅文字」。HUD 只能画纯色四边形（§1，`0xC2FB0` 的第 8 参传 0 = drawer 自带白纹理）和文字（§2）；
  要贴游戏自己的武器图标，得先找到游戏 UI 贴图的加载与句柄（没做过、也无法不进游戏验证），所以不硬造：挂载图标是用同一个四边形
  画出来的矢量剪影（`StoreGlyph`：近 / 中 / 远距空空、空地、地狱火、Mk 82、火箭巢、机炮弹），一格一种挂载、下面写名字和余量
  （`LoadoutStrip`，插件战机 / 旋翼机按 `PlayerJetReadout::storeRole`，原版直升机按 `StockArm::kind`）。切换时（`hudcue::Changed`，
  上车 / 重新看到挂载那一下不算切换）选中的那种放大显示 1.5 秒（`LoadoutBanner`）。
- 用户：「怎么切换自动瞄准和关闭，看不出来」。EDF6AutoTurret 的两种模式本来就是「自瞄」和「预瞄圈（炮塔归玩家）」，旧的提示行写
  `AUTO-AIM   [Z] lead circle`：模式名后面紧跟着另一种模式的名字，读不出现在是哪种，也没有「关」这个词，切换时只是这行字变了。
  现在 `TurretAimMarks` 分两行：`AUTO-AIM ON`（绿）/ `AUTO-AIM OFF (LEAD CIRCLE)`（橙），下一行 `[Z] auto-aim off/on` 和锁定键；
  模式一变（读数 `TurretReadoutV1::mode`）屏幕中上方出现 1.5 秒的横幅。手柄默认没绑 `AimModeButton`，这时提示去 ini 设。
- 2026-10-25 用户：「这个自动瞄准是不是多余了一个版本，删掉一个」（截图：底部「自动瞄准 开 / [Z] 自动瞄准 关 [Q] 锁定」，另一张
  「自动瞄准 关（预瞄圈）」）。代码里只有一处画（`TurretAimMarks`，唯一调用点 `HudDraw`）、一处实现（EDF6AutoTurret
  `designate.cpp`），「两个版本」是同一自瞄的两种模式：状态行「开」和按键行「[Z] 自动瞄准 关」同屏，读成两套；切到预瞄圈又是另一套
  圈 + 十字，而它的「往哪打」与本节 §7.3 的提前量标记重复，炮塔镜头下「炮塔归玩家」与不锁定时炮塔跟镜头走相同。删掉预瞄圈模式：
  `AimMode` / `AimModeKey` / `AimModeButton`、开 / 关两行与切换横幅、`EDF6AutoTurret_ModeBindingV1` / `EDF6VehicleCrew_SightBindingV1`
  （旧 Z 与瞄具的冲突迁移）、`StockExtras::leadGun`。现在下方一行 `自动瞄准  [Q] 锁定（长按：清除）`。`TurretReadoutV1` 布局不变（字段
  置空），见 `common/edf/aimlink.h`。
- 离线：`tools/hud_cue_check.cpp`（切换判定、图标归类），`tools/hud_view.cpp` 的 `jet_switch` / `heli_stores` / `stock_turret_auto`
  场景，以及自瞄一行与原版载具块、RWR 不重叠、只有一行写自动瞄准的检查（`TurretLayoutApart`）。

## 10. 暂停菜单（2026-10-06，`src/game_clock.h`、`crew.cpp GamePaused`、`hud.cpp HudDraw`）

用户反馈：「暂停以后hud会飞走」（没有截图，没说是哪块）。

### 10.1 游戏自己的暂停标志（H，静态反汇编）

| 项 | 内容 | 可信度 |
|---|---|---|
| 对象 | `xgs::game::System`，指针在 `EDF+0x20B2958`（vtable `0x1AE2278`） | H |
| 标志 | `+0xCD8` 暂停原因位、`+0xCDC` 生效的位；两者有公共位即「暂停中」。`0x1196FC0(system, 位, 置/清)` 改 `+0xCD8`，`0x1195630` 改 `+0xCDC`，状态翻转时通知 `+0xCC0` 里的监听者（第 11 槽，参数 = 是否暂停） | H |
| 暂停菜单 | `HUiPause` 构造时 `0x934A46`：`0x1196FC0(system, 2, true)`；析构 `0x934ED3`：`0x1196FC0(system, 2, false)` | H |
| 暂停时跳过什么 | System 每帧更新 `0x1198DA0`：`0x1198DFE` 暂停时不累加时间，`0x11990C7`（核对 `0x11990C0` 起的 20 字节）暂停时跳过整个场景更新（各对象更新，载具输入在内）直接到 `0x119953B` | H |
| 暂停时照常跑什么 | `0x119953B` 起：4 个视口槽（`system+0x4D8`，步长 `0x188`）各调 `0x118DF40` = 镜头第 4 槽（`CharacterGhostCamera` 是 `0xF86A0`）+ 该镜头上各 HUD 的 `0x11D4440`；之后照常渲染（HUD 绘制 `0x11D43F0` → 各 HUD 第 3 槽，跟随者血条的 `0x8040E0` 就在这里，插件 HUD 也画在这里） | 跳转结构 H；玩家镜头在视口槽里 M（正常帧也只有这里步进镜头：`0x1199250` 的对象循环跳过 `+0x18` 位 4 的对象） |
| 原版 HUD | 各 HUD 布局（如 `lyt_HudRader01.sgo`）有 `transition_slide`（0.3 s 移到 `(0, 1080)`，滑出屏幕下方），暂停菜单背景 `lyt_PauseBG.sgo` 同样。暂停时原版 HUD 是否就是这样滑走的没核实（L） | 布局 H；触发 L |

### 10.2 插件的问题（根因）

1. **游戏时钟没停**（`crew.cpp GameMs`，旧规则：两次读取间隔超过 250 ms 才当暂停）。暂停时载具输入不跑，但镜头第 4 槽照跑，
   炮塔镜头（`turretcam.cpp Camera`，在骑乘镜头 state 2 里）每帧都读 `GameMs`，读数间隔 16 ms，时钟于是整段暂停照走。
   暂停 150 ms 后 `aimed`（`kAimFreshMs`）失效 → 炮塔镜头把镜头交还原版座位视角（`Leave`，15 帧缓出），200 ms 后 `live`
   （`kFreshMs`）失效 → 直接放手，原版镜头自己缓到座位定位点。也就是暂停菜单底下画面转开；恢复时炮塔镜头再从原版视角缓入，画面转回来。
   插件 HUD 在暂停的前 0.5 s 里还在画（快照的墙钟年龄 `kFreshMs` = 500 ms），落在世界上或按方向投影的标记（弹着圈、锁定框、单位血条、
   地平线、俯仰梯）跟着转开的镜头一起移出去，然后消失；恢复时又跟着镜头转回来。同一个时钟还让燃料、冷却等所有按游戏时间的计时在暂停中照走。
2. **HUD 只靠快照年龄判断暂停**：墙钟 0.5 s 才藏，潜舰血条和面板按自己的 1 s（`subcarrier.cpp kGaugeMs`），这段时间里镜头一动就跟着飞。

逐帧的 dt 平滑（`GameStep`、`vhud.cpp Speed`、`stockgauge.cpp FuelGauge`、`hud.cpp TrailOf`）都已经对 dt = 0 和大 dt 做了限幅或判零，
离线看不出发散；问题在时钟本身。

### 10.3 修法

- `GamePaused()`：读上表的 System 暂停位（加载时 `CheckPauseFlag` 核对 `0x934A46` / `0x934ED3` / `0x1196FC0` / `0x11990C0` 的字节，
  对不上就恒为 false，退回旧规则；运行时再核对 System 的 vtable）。
- `GameMs` 改走 `src/game_clock.h`：暂停中读取不推进时钟（读数仍记下墙钟，恢复后第一次读取只走一帧）；没有暂停标志时的长间隔（读盘）仍按一帧 16 ms。
- `HudDraw`：`GamePaused()` 时一笔不画（包括潜舰血条和地图标记）。暂停期间镜头不再被插件交还，画面本来就不动，这一条是让 HUD 与暂停菜单同时消失，不再等 0.5 s。

离线：`tools/pause_clock_check.cpp`（CMake 目标 `pause_clock_check`）按游戏的帧顺序（每帧先载具输入读时钟、再镜头步进读时钟；
暂停 3 s 只有镜头步进）比较新旧规则：旧规则暂停 2880 ms 时钟走了 2880 ms，炮塔镜头在暂停第 160 ms 交还镜头、第 208 ms 放手，恢复后第一帧一步 2896 ms；新规则暂停中时钟走 0 ms、镜头不交还、恢复后第一帧 16 ms；2 s 读盘两者都是 16 ms。`tools/hud_view` 的 `PausedDrawsNothing`：原版坦克场景运行中画出 (465,87)-(1649,861)，暂停时一笔不画。

**需实机确认**：暂停后画面和 HUD 不再移动（炮塔镜头 / 高视角下尤其）；暂停期间插件 HUD 立即消失、恢复后立即出现；
地图打开时按 Esc（暂停菜单同时打开）的表现（地图镜头按墙钟 300 ms 判关闭、15 帧缓回，未改）；用户说的「飞走」若是原版 HUD 的滑出动画（10.1 最后一行），那是原版行为。


## 11. HUD 文字的语言（2026-10-06，`src/hudtext.h`、`src/hudtext.inc`、`hud.cpp GameTextLanguage`，ini `Language`；2026-12-11 起全插件统一语言，见 `docs/notes/i18n.md`）

用户要求：「hud 增加翻译版本」。插件自己画的 HUD 文字原来全是英文（THR / FUEL / GUN、AUTO-AIM ON、HIGH CAM、NPC 指挥、地图图例和按键说明、直升机按键提示、LOW FUEL……）。

### 11.1 游戏的语言设置（H，静态反汇编）

| 项 | 内容 | 可信度 |
|---|---|---|
| 当前文字语言 | 一个 int，`EDF+0x20B2B30`。读取函数 `0xE4000`（`mov eax,[rip+X]; ret`，X 解出来正是 0x20B2B30），写入函数 `0xE4030`（`mov [rip+X],ecx; ret`）；语音语言是旁边另一对（`0xE4070`） | H |
| 取值 | 0 ja、1 en、2 kr、3 cn（繁体，字体 B5）、4 sc（简体，字体 G30）：与选项字符串 `Option_Language_ja/en/kr/cn/sc`（`0x1802638` 起，`0x88F6E0` 按这个顺序列出）一致；启动时 `0x706EF0` 把 Steam 的语言名 english / japanese / koreana / tchinese / schinese 映射成 1 / 0 / 2 / 3 / 4 | H |
| 谁写 | 启动时按 Steam 语言（`0xD62C0` / `0xD90D0`：与 english / japanese / koreana / tchinese / schinese 比较后调 `0xE4030`）；选项改动（`0x9457DE`：选项数据 `+0x310` → `0xE4030`，紧接着按新语言重排字体 `0x94580D call 0x963830`）；另有 `0xABFCF` 一处（同样随后重排字体，调用方未细查） | H（调用者用途 M） |
| 谁读 | 字体加载 `0x963830` 的调用方（`0x963724 call 0xE4000` → `0x96372E call 0x963830`）以及另外约 20 处（文本表等） | H |

插件：`InstallHud` 核对 `0xE4000` / `0xE4030` 的 7 字节和上面两处 call，全部对上才读（`HOOK hud ... language=1`），否则当作读不到（`auto` 显示英文）。
每帧绘制前按 ini `Language`（auto 或 `i18n/languages.json` 的语言代码）和这个值决定语言（`i18n::Resolve`，`hud.cpp UseTextLanguage`）：auto 时 ja → 日文、sc → 简体、cn → 繁体、en 和 kr → 英文（韩文没有译本）。选项里改语言，下一帧 HUD 就换。

### 11.2 字形：原版字体链（H）

| 项 | 内容 | 可信度 |
|---|---|---|
| 四款字体 | `0x963830` 用 `AddFontMemResourceEx` 装入 `app:/UI/TT_NewCezanne-DB.ttf`（日文，FOT-ニューセザンヌ DB）、`arudjingxiheikr_bd.ttf`（韩文）、`arudjingxiheib5_bd.ttf`（繁体，Big5）、`arudjingxiheig30_bd.ttf`（简体，GB18030），全部进同一个字体管理器 `*(EDF+0x20B29C0)`（插件 HUD 用的就是它，§2） | H |
| 顺序 | 按语言（edx）选一个 4 元顺序（`0x963935` 起的分支）：ja / en `(日, 韩, 繁, 简)`、kr `(韩, 日, 繁, 简)`、cn `(繁, 简, 日, 韩)`、sc `(简, 繁, 日, 韩)`，依次建成链表；字高 32（`0x963984`，§0.1） | H |
| 逐字回退 | 未命中时栅格化 `0x1174150` 先调 `0x1173E20(链表, 字)`：沿链表对每款字体 `GetGlyphIndicesW(..., GGI_MARK_NONEXISTING_GLYPHS)`，第一款结果不是 0xFFFF 的就用它；都没有时用第一款 | H |
| 宽度 | 量尺寸 `0x1139790` 与画字走同一个缓存条目（§2.1），宽度是该字形自己的步进。四款字体实测（Root.cpk 解出，fontTools 读 hmtx）：中日韩字、假名、全角标点都是 1.0 em；拉丁字母在日文字体里是等宽 0.5 em，在中文两款里是比例宽度（A 0.68、m 0.95、空格 0.28） | 字体数据 H |

所以无论游戏是什么语言，中文和日文都能画：日文模式下简体字 JIS 里没有的（如「导」）会从后面的繁 / 简字体取。插件不建自己的字体，也不改顺序。
离线核对：`tools/selftest.py hud_text_localized` 在本机有游戏时从 Root.cpk 读出四款字体，表里四种语言的每个字都至少在其中一款里（现在全部都在）。

### 11.3 字形缓存压力

缓存键是「字 + 字号」（§2.1），插件字号仍是 1/32 格点上的那几档，没有增加。增加的只是字的种类：`tools/hud_view` 统计每个画面用到的（字, 字号）对，
最多的画面英文 131（map_mid）、简体 147、繁体 146、日文 165（都是 map_low：图例、按键说明、标题）。四页 1024×1024（字体描述的默认值 `0x1137B70`：+0x20/+0x24 = 0x400、+0x28 = 4，M：未追到缓存构造里），
1080p 下 HUD 字号 14–24 px，中日文一格约一个字号见方：165 个字最多约 0.13 MB 像素，占一页的 12%；4K（×2）约一页的一半，四页的八分之一；
不再显示的字约 0.9 s 后被回收（§2.1）。所以中文 / 日文 HUD 不会把缓存挤满（L：与原版菜单同时大量出字的情况未进游戏测）。

### 11.4 文字表与翻译原则

- `src/hudtext.inc`：每条 `HUDTEXT(key, 英, 简, 繁, 日)`，是一个 printf 格式；代码只按 key 取（`Tr(Tx::key)`），`hud.cpp` / `mapcmd.cpp` 里不再有英文或中日文字面量（`selftest hud_text_localized` 扫源码：去掉 printf 转换后剩下的两个字母以上的词只允许 LB / RB / LT / RT / km）。
- 运行时作为标识符传进来的词（弹种标签 GUN / CANNON / MSL / RKT…、插件单位的 role、潜水母舰部件名）在日志里仍是英文，画的时候经 `hudtext::Word` 换成当前语言；表里没有的（武器型号）原样显示。
- 翻译：状态、告警、提示、面板与图例翻译；用词跟原版文本（Root.cpk `ETC/TEXTTABLE_STEAM.{SC,CN,JA}.TXT_SGO`）：飞弹 / 飛彈 / ミサイル、机炮 / 機砲 / 機関砲、加农炮 / 加農砲 / キャノン、装填 / 裝填 / リロード、载具 / 載具 / ビークル、坐席、驾驶席、准星、加速、替换武器、鼠标左键……；插件自己的单位按 README 的叫法（炮舰机、潜水母舰、钻头战车、深渊爬行者、人偶无人机）。
- 保留原文：武器 / 弹药型号（AIM-9X、Mk 82、Hydra 70）、原版载具类名（403 TANK 等）、按键名（Windows 给的键名）和手柄键（LB、RT、A…）、单位（m、km、km/h、s、%）、过载 G、雷达告警圆盘上的 J / M 符号。
- 各语言格式的参数必须与英文一致（同样的 `%d` / `%ls` 顺序）：`tools/hudtext_check.cpp` 逐条核对、并检查没有漏译（与英文相同的只允许 NPC），`selftest` 核对简体字都在 GB2312、繁体在 Big5、日文在 Shift JIS 里（简繁混用会被抓到）。

### 11.5 布局

文字宽度一律实测（§2 的量尺寸），原来按测量排版的都不用改；按固定宽度画的两处改成随文字撑开：挂载切换横幅（原来固定 300 px，日文「ロケット 19/19」会超出面板）
和起落架面板（原来固定 132 px，英文 `GEAR TRANSIT  [L3]`、`WEIGHT ON WHEELS` 本来就超出）。横幅盖住的、之前画的 HUD 文字（俯仰梯刻度）不再透出来。

离线：`tools/hud_view` 把全部画面按英 / 简 / 繁 / 日各画一遍（`DIR`、`DIR\zh-CN`、`DIR\zh-TW`、`DIR\ja`），替代字体的宽度按上面实测的步进（中日韩 1 em，英日文模式拉丁 0.5 em，中文模式拉丁用中文字体的步进表）；
每种语言检查：文字都在屏幕内、面板里的文字不出面板、没有英文里没有的文字重叠，原来的 RWR / 原版载具块 / 自瞄行互不重叠检查在每种语言下也跑。`python tools/hud_view.py DIR` 有游戏时用游戏自己的四款字体按同样的回退顺序出图。

限宽与丢字（2026-11-27）：
- 一帧的行（`kMaxLines`）和一行的字（`kLineChars`=128）满了不再静默丢：面板先 `LineSink::Room(n,__func__)` 要位，单行用 `Push`；满了这块不画、记一次日志（哪块、要几行、已占几行）。`_vsnwprintf_s` 截断由 `TextWritten` 记一次（带开头 48 字）。`hud_view` 把这两种日志算失败（英文 `npcMouseKeys` 就是这样查出超 127 字，已拆成 `npcMouseKeys` / `npcMouseKeys2` 两行）。
- 有槽宽的文字走 `FitLine(text,row,left,right,shrink)`：按游戏自己的量宽缩到 `text_fit.h kMinScale`（原来最小缩到 1%，等于看不见），还放不下就二分截断补 `...`。HUD 一行只有一排，要换行的由调用方画两行。插件 UI（`ui_text`、`worldmap` 的 `Text()`）走 `textfit::Fit` / `Labels::Draw`，策略 `Policy{shrink,ellipsis,wrap}`（GDI 实测字宽）。
- 离线 `tests/hudtext_fit.py`：`hudtext.inc` 全部文本四种语言按 `hud_view` 的字宽表量：带参数后不超一行 127 字；登记了槽的（组成面板的兵种按钮 / 兵种列、统计页签、M 图底栏，槽宽和字号从画它的代码里读）缩到 `kMinScale` 仍放不下的必须登记 `CUT` 并写原因，登记了却放得下也算失败。`hud_view` 末尾列出这一轮被 `FitLine` 截断的文字（`fit:`）。

**需实机确认**：选项里切语言后 HUD 是否下一帧就换；繁体 / 日文模式下字形是否与原版菜单同一风格；中文模式下拉丁字母变成比例字体后各行长度（已按测量排版）。

## 12. 地图打开时隐藏原版 HUD（2026-10-06，`src/map_stock_hud.h`、`map.cpp StockHud / HudShowHook`、`subcarrier.cpp GaugeHook`、`hud.cpp HudDraw`）

用户：「按下m应该吧原本的地图和武器之类的隐藏」——地图打开时右上角雷达、武器栏和弹药、护甲 / 血条、跟随者血条、准星等原版 HUD
都要藏起来，插件自己画在世界里的 HUD 也只留地图层，关地图后恢复。

### 12.1 原版自己的整体开关（H，静态反汇编）

| 项 | 内容 | 可信度 |
|---|---|---|
| 开关 | xgs 镜头对象 `+0x200`（byte，1 = 画玩家 HUD）。基类构造 `0x118AFC0` 在 `0x118B03A` 写 1；`CharacterGhostCamera` 构造 `0xF4860 → 0x103740 → 0x118AFC0` | H |
| 谁写它 | 只有 `0x118DF30`（`mov [rcx+200h],dl; ret`），唯一调用者是任务脚本函数 `void SetPlayerHudShow(bool)`（实现 `0x1BA790`，注册在 `0x1E959A`）：对 System 视口表（`0x1195BE0`，`system+0x4D8` 步长 `0x188`，4 个槽，`0x1BA7C0` 起的循环）里每个槽的镜头调一次，调用点 `0x1BA811`（`0x1BA80D movzx edx,sil; call`）。过场演出就是用它藏 HUD 的 | H（全 .text 扫 `+0x200` 的写：其余都是别的类） |
| 谁读它 | 各 HUD 的绘制（第 3 槽）经 Hud `+0x18`（所属镜头）读：`HUiHudBaseObject` / `HuiHudWeaponObject` / `HUiHudDamageObject` 共用的 `0x8168B0`（`0x8168D3`；雷达、武器栏、护甲 / 耐久、伤害方向都是这几个包装类），准星 `HudPlayer_CrossHair 0x8039F0`（`0x803AC9`），救援提示 `HudPlayer_RescueMessage 0x808410`（`0x80843F`）。为 0 时直接跳过绘制 | H |
| 不读它的 | 跟随者血条 `HudPlayer_FollowerDurability 0x8040E0`（插件 HUD 就挂在它的 `0x804300` 调用上，见 §0）、联机状态 `0x8077B0`、聊天 `0x802F10`。原版过场时这几块也不藏 | H |
| 镜头与 HUD 表是同一个对象 | 视口每帧 `0x118DF40`：`call [rax+20h]`（第 4 槽：`CharacterGhostCamera` 的 `0xF86A0`，地图串接的那个）后在同一对象的 `+0x208` 上逐个更新 HUD（`0x118DF4F`）；绘制 `0x118D810` 也走 `+0x208` | H |

结论：用原版的整体开关，不逐个元素去关。跟随者血条不受开关管，由插件自己的 `GaugeHook` 在开关被插件按住时不调原版 `0x804300`。
联机状态和聊天与过场一样保留。原版的「任务文字」（字幕 / 无线电）不是这组 HUD，过场里也照常显示，这里不动。

### 12.2 插件怎么做（`map_stock_hud.h`，离线 `tools/map_hud_check.cpp`）

- 记录 `Record{cam, generation, hidden, want}` 是按住期间这个字节的唯一所有者，在 `hudLock` 下改：
  - 镜头第 4 槽钩子（`CamStepHook`，原函数和地图镜头逻辑以及它的 `__except` 之后）调 `StockHud`：地图视角在这台镜头上
    （`camSide.shown`：缓入、打开、缓回 15 帧）→ 第一次记下当前值为 `want`、写 0，之后每帧保持 0；不在 → 写回 `want`、清记录。
    关地图、镜头钩子出异常（`camSide` 被清）、按 Esc / B、`Map=0`、插件关掉、暂停 300 ms 后地图自动关，全走这一条。
  - `SetPlayerHudShow` 的调用 `0x1BA811` 被 `RedirectCall` 改指到 `HudShowHook`：按住的那台镜头上只改 `want`（关地图时生效），
    其余镜头照原样调 `0x118DF30`。所以地图开着时任务开始过场藏 HUD、或结束过场显示 HUD，关地图后得到的是任务最后要的值。
  - 只写正在步进的那台镜头（它此刻一定活着）；第二个本地玩家的镜头不碰。
  - 换关（`ResetMap` 推进 `generation`）：上一关的记录作废。同一地址的镜头再步进时，记录的是「显示」就写 1（构造值本来就是 1，
    无害），记录的是「隐藏」就什么都不写（可能是新镜头）；新关里脚本先写的值直接写进字节，不被旧记录吞掉。
- 签名（`InstallHudSwitch`，任一不符或改指失败就整个不隐藏原版 HUD，写日志 `MAP the stock HUD's switch: ...`）：
  `0x118DF30` 整个函数、`0x1BA80D` 调用、`0x1BA7C0` 视口循环、`0x8168CF` / `0x80843B` / `0x803AC9` 三处读、`0x118DF4F` 视口步进。
- 插件 HUD（`HudDraw`）：地图开着（`PlayerMap` 有读数）只画地图层（标记、网格、指挥 UI、图例和按键说明，原有逻辑）；地图镜头缓回
  的那 15 帧（`MapOwnsView()` 但没有读数）一笔不画——这时的视图矩阵还是地图机位的，弹着圈、炮塔白框、载具 HUD 会画错位置。
  潜舰血条也在这之后，同样不画。

离线：`map_hud_check` 24 条（打开 / 缓回 / 关闭、镜头钩子出错、地图开着时过场藏 / 显、其它写入、第二台镜头、换关的三种情况、
再次打开）；`hud_view` 的 `MapDrawsMapAlone`：坦克场景上开地图画出的东西与只有地图时完全相同（927 个四边形和文字行），缓回时 0，
关上后坦克 HUD 199 个。

**需实机确认**：开地图时雷达、武器栏、护甲条、准星、跟随者血条都消失，关地图（M / Esc / B）后恢复；地图开着时进过场、过场中开地图
的表现；双人分屏时只藏开地图那位玩家的 HUD（原版 `SetPlayerHudShow` 本身是四个视口一起改）；原版 HUD 布局的滑出动画（§10.1）
在这个开关下是否出现（静态看开关只跳过绘制，不触发动画）。
### 12.3 伤害层在载具第一人称里照画（2026-10-25，`map_stock_hud.h LendsDamage`、`map.cpp DamageDrawHook`）

用户：「第一人称的伤害显示没了」。载具第一人称有座舱屏时（`FirstPersonHidesStockHud`）同一个开关把原版 HUD 整体关掉，伤害数字跟着没了。

| 项 | 内容 | 可信度 |
|---|---|---|
| 伤害数字 | `ui::DamageNumberDraw`（vtable `0x17FC8A0`）/ `ui::DamageNumberDrawTexture`（`0x17FC908`），在 `ui::HUiHudDamage`（`0x17FC970`，构造 `0x81DCF0`，`0x81DEB1` 调 `0x81DC30` 建数字层）里建 | 类名 H（RTTI）；归属 M（构造附近的 vtable 写，静态，未实机） |
| 外层 | `ui::HUiHudDamageObject`（vtable `0x17FCA28`，构造 `0x81E1A0`）第 3 槽 = 共用绘制 `0x8168B0`：`[rcx+18h]` 取镜头，`+0x200` 为 0 直接返回，否则 `call [cam+48h]` 后逐个画 `+0x70..+0x78` 里的子层 | H |
| 参数 | `0x8168B0` 只读 `rcx`（`rdx` / `r8` / `r9` 在写之前不读，无栈参数） | H |

做法：只把 `HUiHudDamageObject` 自己 vtable 的第 3 槽串上 `DamageDrawHook`（雷达、武器栏等别的包装类 vtable 不动）。记录多一位
`damage`：这次按住开关的只是载具第一人称（不是地图视角）。`LendsDamage`（按住的是这台镜头、本关、`damage`、且游戏想要显示 HUD——过场
藏了就不借）为真时：在 `hudLock` 下 `Lend`（写 1，记录 `lent`）→ 解锁 → 调原函数 → `__finally` 里再加锁 `Return`（这次按住仍在这台
镜头上才写回 0；按住在中途结束则保留 `Step` 写回的游戏值）。原函数不持锁调用：SRW 锁不可重入，原版绘制间接调到任何拿 `hudLock` 的
代码（`HudShowHook` 只在 `SetPlayerHudShow` 的唯一调用点 `0x1BA811`，任务脚本里，不在绘制路径上）都不会自锁。`Step` 看到 `lent` 时不把
那个 1 当成游戏的写入（`want` 不被误改）。原版绘制的异常不吞（`__try/__finally` 只复原开关）。槽位不是 `0x8168B0`（别的模组改过）或串不上：写日志，第一人称里没有伤害数字（与以前相同）。

离线：`map_hud_check` 加 13 条（第一人称借出、别的镜头 / 新一关不借、过场藏了不借、地图视角不借、关地图后再借、退出第一人称后开关复原；
借出不嵌套、借出期间镜头步进不改 `want`、归还后可再借、过场藏了不借、借出期间按住结束则归还不覆盖游戏值）。

