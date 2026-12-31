# 特效、拖尾、天气的更新入口与绘制入口

对象是 Steam 版 `EDF.dll`（TimeDateStamp `0x678CCB46`），地址全部是 RVA。标记：H = 汇编核实；M = 由伪代码或邻近代码推断；未核实 = 只有线索。

## 1. 结论

- 三类更新都在模拟步内。步数为 0 的帧不进步循环，这些更新一次也不跑（H）。录制和绘制照跑，画的是上一步末的状态。
- 推进量几乎都是「每调用一次走一格」，不乘 dt。例外是天气的总时长（读 `UpdateContext` 的 dt）。改步长或改调用频率都会改变特效速度。
- 原版普通粒子、efs、子弹条带已经是两段式：步内改活数据，录制时把要画的部分拷成副本，渲染线程画副本。天气不是，渲染线程直接读活粒子数组。
- 渲染线程也写对象：efs 清空自己的临时槽号表，天气把顶点或实例写进管理器里的缓冲。脱钩时这两处要改成每帧独立的缓冲。
- 本文列出的录制函数都没有直接写渲染环（M）。环由通用录制 `0x1197A0B`、`0x118DFF0` 写。

## 2. 帧内位置

| 阶段 | 位置 | 线程 |
|---|---|---|
| 录制 | `System_Update 0x1198DA0` 开头调 `0x11978D0`，遍历 `System+0x428` 调虚表槽 3，再在 `0x1197A0B` 跑作业 | 槽函数在游戏线程，闭包在作业池（H） |
| 对象更新 | 步循环内 `0x119940D` 遍历 `System+0x448` 调槽 5，`0x1199499` 跑作业并等完 | 同上（H） |
| 绘制 | 世界回调 `0x11E2120` → `0x11E1630` → 渲染子对象虚表槽 1 | 渲染线程（H） |

- 先录制后步进，所以录制看到的是上一帧末的状态（H）。没有发现特效走步后界面派发 `0x11977F0`（M）。
- 作业闭包都压进 `System+0x358`（`0x13C410`），每批在原地汇合。步循环返回后没有未完成的特效更新作业（H）。
- `Application` 虚表槽 1 `0x705530` 每个应用帧推进一次共享随机数，发生在 `System_Update` 之前，与步数无关（H）。`0x705570` 是该函数内部的一条指令，不是函数入口。随机数状态在 `0x1F54128`，各处内联读写、不加锁，粒子发射从作业池里也会写它（M）。随机序列因此既取决于帧数，也取决于线程次序。

## 3. 入口总表

「录制」列是槽 3，「更新」列是槽 5，「绘制」列是渲染子对象槽 1。括号里是作业闭包的实际函数体。

| 类（虚表） | 更新 | 录制 | 绘制 | 置信度 |
|---|---|---|---|---|
| ParticleObject `0x17A8F88` | `0x302660`（`0x303580`） | `0x3025F0`（`0x3033A0`） | `0x302420` | H |
| LineParticleObject `0x17A8840` | `0x2F33B0`（`0x2F43A0`） | `0x2F3340`（`0x2F41C0`） | `0x2F31C0` | H |
| LineStripObject `0x17A8930` | `0x2F58C0`（`0x2F64F0`） | `0x2F5850` | 未取 | 更新 H |
| effect::EfsObject `0x17A8478` | `0x2EDEA0`（`0x2EE330`） | `0x2EDE30`（`0x2EE1E0`） | `0x2EDE20` → `0x10B6400` | H |
| MapObject_Efs `0x176B0A8` | `0x13DCC0`，不走作业 | `0x13DBD0`，不走作业 | `0x13DBC0` → `0x10B6400` | H |
| EffectTestObject `0x17F1D10` | `0x7C8CD0`，不走作业 | `0x7C8BD0`，不走作业 | `0x7C8BB0` → `0x10B6400` | H |
| FullScreen_Fog `0x17A7B10` | `0x2D7200` | `0x2D7180` | `0x2D7150` → `0x2D7390` | 地址 H，内容 M |
| FullScreen_FugitiveDust `0x17A7C10` | `0x2D8B70` | `0x2D8AB0` | `0x2D8A80` → `0x2D8D00` | 同上 |
| FullScreen_Rain `0x17A7D78` | `0x2DB270` → `0x2DC650` | `0x2DB1A0` | `0x2DB170` → `0x2DB490` | 同上 |
| FullScreen_Snow `0x17A8048` | `0x2DE280` → `0x2DE890` | `0x2DE200` | `0x2DE1C0` → `0x2DE340` | 同上 |
| LeafFallEffect `0x17A8788` | `0x2F1430` | `0x2F1030` | `0x2F0EF0` | 同上 |
| PointLight `0x17A90B8` | `0x3046A0` | `0x304670` | `0x304270` | 地址 H |
| SpotEffect `0x17A91C8` | `0x3056F0` | `0x305640` | `0x304FA0` | 地址 H |

天气、落叶、PointLight、SpotEffect 的槽 5 直接在游戏线程里算，没有压作业（M）。

## 4. 普通粒子（ParticleObject 及内嵌核心）

- 核心结构在 ParticleObject 的 `obj+0x1A0`，渲染子对象在 `obj+0x130`（H）。
- 核心字段（H）：发射开关 `+0x50`，间隔 `+0x80`，粒子环基址 `+0x178`，容量 `+0x188`，活数 `+0x190`，环首 `+0x198`，录制副本 `+0x1A8`，副本条数 `+0x1B8`，发射倒计时 `+0x230`。每粒子 0x80 字节，剩余寿命在 `+0x78`。
- 更新 `0x302EE0` 不读 dt。每次调用推进 `core+0x10` + 1 格，读完把 `core+0x10` 清零；这个字段用来预跑。发射走 `0x301600`（H）。
- 活数为 0 且发射开关为 0 时，更新体调 `0x118A1B0` 自删（H）。
- 录制读 `obj+0x60` 起的世界矩阵，写 `render+0x2B0`，`0x302960` 把寿命大于 0 的粒子拷进副本，再更新包围盒和可见标志（H）。绘制只在 pass 2 和 5 读副本（H）。
- 线粒子布局不同：核心同在 `obj+0x1A0`，更新 `0x2F3B60`，录制副本由 `0x2F3680` 生成。核心环基址 `+0x128`，容量 `+0x138`，活数 `+0x140`，每粒子 0xA0 字节，副本 `+0x158`，副本条数 `+0x168`（活数和自删条件 H，其余 M）。
- 爆炸没有独立的更新器。`EffectGenUtil`（单例 `*(EDF+0x20B2980)`）的 `Explosion 0x2E5ED0`、`Explosion_Big 0x2E7A30` 在步内由调用者触发，一次性生成对象，之后各对象自己推进（H 到创建为止）。点光 `0x2E50C0` 和震屏 `0x2E9B30` 是同类的一次性入口（M）。

## 5. efs

- 三个持有类共用一套实例函数，`0x10B69F0`（推进）、`0x10B6690`（录制）、`0x10B6400`（绘制）各自只有这三个类的调用点（H）。
- 实例指针：EfsObject `obj+0x1B0`，EffectTestObject `obj+0x1B0`，MapObject_Efs `obj+0x270`（H）。
- 时间：每步把目标时刻 `inst+0x14` 设为 `max(inst+0xAC, 0) + 1.0`，即固定加 1 帧，不乘 dt（H）。MapObject_Efs 先推进再设目标，比另外两个晚一步（H）。
- EfsObject 更新读对象矩阵 `obj+0x60` 和缩放 `obj+0x1C0`，写根变换 `obj+0x1A0`（H）。骨骼跟随由持有者先写对象矩阵，具体写入者没有逐一查。
- 实例链表：活组 `inst+0x30`（个数 `+0x38`），录制时重建的可绘组 `inst+0x40`（个数 `+0x48`），待加组 `inst+0x50`（个数 `+0x58`）（H）。
- 录制逐组跑 `0x10B7440`，重建可绘槽号表，并把粒子渲染数据从 RenderInfo `+0x10` 拷到 `+0x80`（M）。快照 `0x10D5E80` 只复制指针数组，仍指向同一个发射器状态和 RenderInfo（数组起止字段 H，共用对象 M）。只复制快照对象不能隔离两个线程，要连槽号表和 RenderInfo 数据一起复制。
- 绘制读发射器的槽号表，写 RenderInfo 的临时槽号表 `+0xB8/+0xC0`，画完清空（M）。它不推进粒子。

## 6. 拖尾

| 种类 | 历史推进（步内） | 绘制（渲染线程） |
|---|---|---|
| efs ExtLine、Line | `0x10F2AE0`（RenderInfo 槽 8） | ExtLine `0x10F0FE0` |
| efs LocusLine、LocusExtendLine | `0x10F2D00` | `0x10F1A60`、`0x10F1690` |
| efs EmittingExtendLine | 无历史，直接连接活粒子 | `0x10F0FB0` → `0x10EEAA0` |
| 子弹条带、LineStripObject | `0x2F6110` | `0x2F5940` |

- efs 拖尾每步记一个点。每条带有环写位、点数和上次时间，时间没变就不推进，所以同一步重复调用无效（M）。
- efs 拖尾绘制只读录制时拷出的 `+0x80` 副本，写自己的临时槽号表，不推进历史（M）。
- EmittingExtendLine 在绘制时才算颜色和宽度，还读快照的随机参数表和矩阵（M）。快照要带上这两样。
- 子弹条带核心：发射开关 `+0x40`，环基址 `+0x128`，容量 `+0x138`，点数 `+0x140`，环首 `+0x148`，每点 0x70 字节，倒计时 `+0x1E0`（M；点数和发射开关由 LineStripObject 自删条件核实，H）。按调用次数推进，不读 dt（M）。
- 条带副本由 `0x2F5AC0` 在录制时重建，条数 `+0x168`；绘制读副本 `+0x158`（条数 H，其余 M）。
- 条带核心偏移：MissileBullet01 在 `obj+0xF50` 和 `obj+0x1140`（H）。MissileBullet02 同偏移，RocketBullet01 在 `+0xF60` 和 `+0x1150`，GrenadeBullet01 在 `+0xF50`（M）。LineStripObject 在 `obj+0x190`（H）。
- 导弹、火箭的绘制除条带外，还直接读子弹对象里的位置、颜色和亮度字段画弹头光（M）。只复制条带不够。

## 7. 天气与环境粒子

- 四类天气由脚本创建，雪 `0x1B9D10`、雨 `0x1B9BD0`（雪的创建 M，雨未细看）。它们是普通场景对象，不是全局系统。
- 共用计时 `0x2D4C20`：`obj+0x1B0 += dt`，时长 `obj+0x1B4`，进度 `obj+0x1B8`（累加字段 H，其余 M）。录制用它算不透明度，写 `obj+0x27C`（M）。
- 雾、扬尘：管理器在 `obj+0x380`，粒子数组 `obj+0x460`，数量 `obj+0x470`，每粒子 0x30 字节（数量 H，其余 M）。每次调用加一次速度，年龄加 1，到期用共享随机数重生。速度不乘 dt。
- 雨、雪：管理器在 `obj+0x390`，粒子数组 `obj+0x470`，数量 `obj+0x480`（数量 H，其余 M）。雨滴和雪花每次调用走一格，雪另用随机数抖动横向速度。
- 雨另有溅水数组：基址 `obj+0x558`，槽数 `obj+0x568`，正在播的条数 `obj+0x548`（槽数和条数 H）。
- 雨雪更新会取走一批登记的镜头位置（管理器 `+0x100`，自旋锁 `+0x118`），在周围做射线检测，写高度图（雨管理器 `+0x120`，雪 `+0x140`）（M）。推断登记者是绘制侧，还没有找到写入点。若成立，出帧次数会反过来影响步内的射线位置和随机数次序。
- 绘制只在 pass 2 工作，从视图矩阵求镜头位置，把粒子按格子平铺到镜头周围（M）。粒子数组是活的，没有录制副本。绘制还写管理器内的输出缓冲：雾和扬尘 `+0x100`、雪 `+0x128`、雨 `+0x178`（雾、雪、雨 M；扬尘未核实）。
- 所以天气要单独处理：步末复制粒子数组、高度图和 `obj+0x27C`，输出缓冲按帧和视口分开。每视口都会写同一输出缓冲，靠渲染线程串行才安全（M）。
- 落叶：数量 `obj+0x2A0`，叶片数组 `obj+0x198`，每片 0x140 字节（H）。每次调用推进，读对象上的固定加速度 `obj+0x220` 和阻力 `obj+0x230`（M）。录制写顶点缓冲 `obj+0x1B8`（M）。
- 没有找到原版的全局风场。落叶用对象自带的参数。`WindPressureBullet` 是武器。本仓库的风是插件加的，见 [foliage-wind-re.md](foliage-wind-re.md)。

## 8. 活粒子总数的读法

时机：游戏线程，`0x1198DA0` 返回之后、下一次调用之前，例如 `0x705715` 的调用刚返回时。此时更新作业已汇合；释放函数 `0x1197680` 在下一次 `System_Update` 开头才跑，链表节点和对象都还在（H）。例外是拆除函数 `0x11956C0`，任务切换时它会清表，不要跨切换缓存指针。渲染线程此时可能还在读录制副本，下面的路径不碰副本，只读不写。

遍历：

1. `sys = *(EDF+0x20B2958)`，为空则返回 0。
2. `head = *(sys+0x3D0)`，从 `node = *head` 走到 `node == head`。对象在 `node+0x10`，下一个在 `node+0`。节点总数在 `sys+0x3D8`，用作循环上限。
3. 本帧新建、还没并入的对象在 `sys+0x3B0`（个数 `+0x3B8`），结构相同。要含本帧新建的就再走一遍。
4. 跳过已标删除的对象：`obj+0x18` 的位 2（值 4）。
5. 用 `*(obj) - EDF` 与虚表 RVA 比较认类。

| 虚表 | 读什么 | 置信度 |
|---|---|---|
| `0x17A8F88` ParticleObject | qword `obj+0x330` | H |
| `0x17A8840` LineParticleObject | qword `obj+0x2E0` | H |
| `0x17A8930` LineStripObject | qword `obj+0x2D0`（点数，建议单列） | H |
| `0x17A8478` EfsObject | `inst = *(obj+0x1B0)`，见下 | H |
| `0x176B0A8` MapObject_Efs | `inst = *(obj+0x270)`，见下 | H |
| `0x17F1D10` EffectTestObject | `inst = *(obj+0x1B0)`，见下 | H |
| `0x17A7B10`、`0x17A7C10` 雾、扬尘 | qword `obj+0x470`（固定池大小，建议单列） | H |
| `0x17A7D78`、`0x17A8048` 雨、雪 | qword `obj+0x480`；雨溅水 qword `obj+0x548` | H |
| `0x17A8788` 落叶 | dword `obj+0x2A0` | H |

efs 实例内部（每级指针都要判空）：

1. `h = *(inst+0x30)`，从 `n = *h` 走到 `n == h`，个数在 `inst+0x38`。`group = *(n+0x10)`，`G = *(group+0x70)`（H）。
2. `S` 从 `*(G+0x48)` 到 `*(G+0x50)`，步长 0xB8（H）。
3. `p` 从 `*(S+0x48)` 到 `*(S+0x50)`，步长 0x10。`E = *p`，可为空（H）。
4. 累加 qword `E+0x90`（H，原版判断发射器是否还活着读的就是它）。没有核实不同的 S 会不会共用同一个 E；计数代码可对 E 去重。

口径：

- 普通粒子的活数含环中间已到寿但还没出队的条目，会略高于实际画出的条数（M）。要画出的条数读 `obj+0x358`（core `+0x1B8`），但那是上次录制的值，步后读会晚一步。
- 没有找到全局的粒子总计数字段，只能遍历。
- efs 的 Singleton 节点每个是一个图元，不在 `E+0x90` 里。待加组 `inst+0x50` 还没有粒子。

已知不覆盖：下列类把粒子核心直接内嵌在自己对象里。普通核心的活数在「核心偏移 + 0x190」，偏移取自更新调用点，M；补计前先核一次对象基址。

| 类 | 普通核心偏移 |
|---|---|
| BeamBulletHit01、LaserMuzzleFlash03、MuzzleSmoke01 | `0x1A0` |
| LaserBullet02 | `0x1300` |
| PlasmaBullet01；PlasmaBulletHit01 | `0xF50`、`0x1190`；`0x1B0`、`0x3F0`、`0x630` |
| FlameBullet01、SmokeCandleBullet01 | `0xF90` |
| ShockWaveBullet01；ShieldBashBullet01 | `0x10A0`、`0x12E0`；`0x1080` |
| PileBunkerBulletHit01、ClaySplashEffect | `0x190`、`0x3D0` |
| LaserMuzzleFlash01；PileBunkerMuzzleFlash01 | `0x310`；`0x390` |
| EnemySpawnEffect；GlassClashEffect | `0x190`；`0x1A0`、`0x3E0`、`0x620` |
| PaleWingCharge；MaserBullet | `0x1A0`、`0x4A0`；`0x850`、`0xB50` |
| BarugaCannonBullet；DeiroiFallEffect；BigGreyBoss_EffectFire | `0x1310`；`0x680`；`0xBF0` |

- 偏移没有取到或只确认了调用者：MechDamageEffect、WheelEffect2、VehicleEffectManager、ChargeEffect_StdParticle、HumanoidPartsBreakEffect_Blood、HumanoidPartsReviveEffect_Splash、TimeShip 和 GeneratorPoll 的生成特效、MapDestoryEffect_Test、Monster504、UfoMother511、UfoSmall507、SoldierBase。其中一部分不在 System 对象表里，要从持有者进去。
- 也不覆盖：内嵌线粒子核心的类、所有子弹条带、MuzzleFlash01/02、弹壳、碎片、贴花、TreeModel_Particle，以及插件自己的 GPU 粒子。
- 作为负载指标，先计 ParticleObject、LineParticleObject 和三个 efs 类；天气和条带点数单列，不要加进同一个数。

## 9. 没查清的

- 上表内嵌核心的对象基址没有逐类核对。`0x29A21D`、`0x50F554`、`0x50F91D`、`0x52ADFB` 等更新调用点没有归到类。
- 天气管理器 `+0x100` 镜头位置列表的写入者和线程。
- 渲染线程读天气粒子数组时与下一步更新是否有同步。若没有，原版就存在读写竞争。
- 录制重建 `inst+0x40` 和 efs 渲染副本时，靠什么保证渲染线程已画完上一帧。
- efs 拖尾、RenderInfo 双份缓冲和天气绘制以伪代码为主，动手改之前要用汇编复核字段。
- LineStripObject 的绘制入口、贴花管理器和枪口焰的字段。TreeModel_Particle 的更新归属。
- 全部结论来自静态分析，没有实机核对计数。
