# 阶段 0 逆向：Havok（hknp）单双面 / body quality / 插件加静态体

对象：Steam 版 EDF.dll（TimeDateStamp 0x678CCB46，image base 0x180000000，Havok 2020.1 hknp）。下文 RVA 都相对 image base。
标记：**[证实]** = 有汇编、反射表或数据证据；**[推断]** = 推理得出，没有直接代码证据。
工具：`D:\APP\edf6-all-forces\vanilla-code\vanilla.py show|c|refs`，以及 scratchpad 里自写的 PE 字符串 / 指针 / 反射枚举解码脚本。

---

## 0. 反射枚举（EDF.dll 内嵌，[证实]）

反射枚举的布局：一个 names 指针数组 + 一个 values 数组（元素是指向 int32 的指针），描述符紧挨着这两个数组。

### hknpBodyQuality::Flags
| 值 | 名字 | 值 | 名字 |
|---|---|---|---|
| 0x2 | FORCE_GSK_EXECUTION | 0x800 | REQUEST_LINEAR_ONLY_COLLISION_LOOK_AHEAD |
| 0x4 | FORCE_GSK_SINGLE_POINT_MANIFOLD | 0x1000 | FORCE_LINEAR_ONLY_COLLISION_LOOK_AHEAD |
| 0x8 | ALLOW_INTERIOR_TRIANGLE_COLLISIONS | 0x2000 | ENABLE_FRICTION_ESTIMATION |
| 0x40 | USE_HIGHER_QUALITY_CONTACT_SOLVING | 0x4000 | MERGE_FRICTION_JACOBIANS |
| 0x80 | ENABLE_NEIGHBOR_WELDING | 0x8000 | DO_ONE_INACTIVE_COLLIDE_STEP |
| 0x100 | ENABLE_MOTION_WELDING | 0x10000 | CLIP_ANGULAR_VELOCITY（与 FIRST_NON_CACHABLE_FLAG 同值） |
| 0x200 | ENABLE_TRIANGLE_WELDING | 0x20000 | USE_DISCRETE_AABB_EXPANSION |
| 0x400 | ENABLE_CONTACT_CACHING | 0x80000 | POST_SOLVE_LINEAR_CAST |

另有组合值：ANY_PAIR_WELDING = 0x300，ANY_WELDING = 0x380。

### 预设 hknpBodyQualityId
| 值 | 预设 | 值 | 预设 |
|---|---|---|---|
| 0 | STATIC | 8 | CRITICAL |
| 1 | DEBRIS | 9 | VEHICLE |
| 2 | DEBRIS_TRIANGLE_WELDED | 10 (0xA) | CHARACTER |
| 3 | DYNAMIC | 11 | GRENADE |
| 4 | NEIGHBOR_WELDED | 12 | PROJECTILE |
| 5 | MOTION_WELDED | 13 | FULL_CAST |
| 6 | TRIANGLE_WELDED | 14 | NUM_PRESETS |
| 7 | WELDED | | |

其余：FIRST_USER_ID = 16，MAX = 32，INVALID = 0xFF。

### hknpBody / 材质 flags
- 运动类型位：IS_STATIC 1、IS_DYNAMIC 2、IS_KEYFRAMED 4、IS_ACTIVE 8。
- 事件位：RAISE_TRIGGER_EVENTS 0x10、IS_PARTICLES_COLLIDER 0x20、RAISE_MANIFOLD_EVENTS 0x40、RAISE_CONTACT_IMPULSE_EVENTS 0x80。
- 碰撞控制：DONT_COLLIDE 0x100、DONT_BUILD_CONTACT_JACOBIANS 0x200。
- **FLIP_BACKFACE_COLLISIONS 0x2000**、IS_NON_RUNTIME 0x4000、IS_BREAKABLE 0x8000。
- 用户位：USER_FLAG_0..3 = 0x10000..0x80000，USER_FLAG_4 0x20000000，USER_FLAG_5 0x40000000。
- 材质位：
  - ENABLE_RESTITUTION 0x100000、TRIGGER_MODIFIER 0x200000、IMPULSE_CLIPPING 0x400000、MASS_CHANGER 0x800000
  - SOFT_CONTACTS 0x1000000、SURFACE_VELOCITY 0x2000000、TIME_FACTOR 0x4000000、ANIMATED_SHAPE_VELOCITY 0x8000000
  - DISABLE_PENETRATION_RECOVERY 0x10000000
- 掩码：MASK_INTERNAL 0xF，MASK_MATERIAL 0x3F00000。

### 其他相关字符串
- hknpShape flags：IS_INTERIOR_TRIANGLE、SUPPORTS_COLLISIONS_WITH_INTERIOR_TRIANGLES、IS_TRIANGLE_OR_QUAD_SHAPE、IS_QUAD_SHAPE、USE_NORMAL_TO_FIND_SUPPORT_PLANE 等。names 表在 0x18968F8，值还没解码。
- WELDING_TYPE_NONE / CLOCKWISE / ANTICLOCKWISE / TWO_SIDED。
- hknpTriangleWeldingModifier（RTTI 0x18C2AD0）。

---

## 1. 地图碰撞：单面还是双面，穿到地下往哪推

### 数据：原版 MAD 的 body cinfo（[证实]）
用 `tools/make_bigmap.stock_file` 从 Chunk02.cpk 取出原版 IG_HEIGEN601.MAD，按 tag 布局解出 bodyCinfoWithAttachment（每条 160 字节）。所有 body 的字段都一样：
- flags = 0、collisionFilterInfo = 0、qualityId = 0（STATIC）、motionType = 0
- materialId 是逐体递增的 0..n；motionPropertiesId 是 0xFFFF 或 0

tag 布局里各成员的偏移：
- shape 0、flags 4、collisionCntrl 8、collisionFilterInfo 12
- materialId 16（u16）、qualityId 18（u8）、name 20、userData 24、motionType 32
- position 48、orientation 64、linearVelocity 80、angularVelocity 96
- mass 112、massDistribution 116、dragProperties 120、motionPropertiesId 124
- desiredBodyId 128、motionId 132、collisionLookAheadDistance 136、localFrame 140、activationPriority 144、attachedBody 148

结论：地图 body 不带 FLIP_BACKFACE_COLLISIONS（0x2000），也不带其他特殊位。

### 代码：建体路径不改 flags（[证实]）
地图建体函数 0x17D2A0 只覆盖两样，flags 和 quality 原样照抄 MAD：
- materialId / motionPropertiesId 改成 0xFFFF；
- 换上共享的材质和运动属性句柄。

### 代码：没找到读写 flag 0x2000 的地方（部分证实）
在 hknp 代码段里搜了三种写法：
- `test …,0x2000`、`bt …,0xd`：只有 0xE5CF59 命中（`bt ebx,0xd`，在 0xE5CC20 里）。0xE5CC20 按 flag 组合注册处理器，语义没确认。
- `[+0x55],0x20`：没有落在 hknp 段的有效命中。

游戏代码里也没有往 cinfo flags 写 0x2000 的地方。`or/mov …,0x2000` 的命中 0x23538E、0x265FB7、0x3272D4、0x3FA471 都是写别的对象字段（+0xAF4 / +0x380），不是 cinfo。

### 机制与结论（[推断]，依据 hknp 设计和上面的数据）
- hknpCompressedMeshShape 的三角形在窄相里按「无厚度的凸三角 / 四边形」走 GSK 求最近距离和穿透，**本身不分正反面，碰撞是双面的**。
- 只有 body 带 FLIP_BACKFACE_COLLISIONS 时，才会把背面接触的法线翻成朝正面。按上面的搜索，这个位在全游戏都不开。
- 因此：物体中心一旦穿过三角形平面，穿透恢复会沿「更浅的一侧」推，也就是**继续往下推**，接着穿过整块地面。网格没有「里面」，穿过去之后下面什么都没有。
- 焊接（welding，0x80/0x100/0x200，即 neighbor / motion / triangle）只修内部棱边上的假法线，不能防止穿过平面。

这条与方案 A3 的前提一致：挤出一层网格没用，要靠有体积的凸体托底。

### 待核
- 0xE5CC20 里 `bt ebx,0xd` 的含义。
- 需要的话，用实机做一次「低于地面生成 box」看推出方向（这一步要开游戏，交给父会话合批跑）。

---

## 2. body quality 与插件可控性

### 2.1 quality 库（[证实]）
- 库对象 0xE13BA0 在 hknpWorld 构造 0xDA2720 中创建，指针存在 **world+0x930**。
- 构造参数：[0] = worldCinfo+0xD4，[1] = worldCinfo+0xD5，[2] = worldCinfo+0x84。
- 第 i 个 quality 条目在 lib+0x20+0x30*i（条目 ctor 0xDF84C0）：

| 条目偏移 | 含义 | 默认值 |
|---|---|---|
| +0x18 | priority | i*10 |
| +0x1C | supportedFlags | 0xFFFFFFFF |
| +0x20 | requestedFlags | 0 |
| +0x24 | float | 0.1 |
| +0x28 | int | 1 |
| +0x2C | int | 1 |

- worldCinfo 默认值（ctor 0xDD2A80）：+0x84 = 1、+0x85 = 1、+0xD4 = 0、+0xD5 = 0、+0x86 = 1。建世界的 0x11AD340 不改这些值。

本版本各预设的有效设置：

| 预设 | requested / supported 变化 | 其他 |
|---|---|---|
| STATIC | supported &= ~0x800 | |
| DEBRIS | requested 0x400\|0x25808；supported &= ~0x10040 | float 0.2（线性前瞻 + 离散 AABB 扩展） |
| DEBRIS_TRIANGLE_WELDED | DEBRIS + 0x200 | |
| DYNAMIC | 0x400\|0x20800\|0x20008 | arg0 = 0，所以不开 neighbor welding |
| NEIGHBOR_WELDED | 0x400\|0x20880 | |
| MOTION_WELDED | 0x20902；supported &= ~0x400 | |
| TRIANGLE_WELDED | 0x400\|0x20A08 | |
| WELDED | MOTION_WELDED 再加 0x80 = 0x20982 | |
| CRITICAL | 0x400\|0x10040（arg1 = 0，所以不加 0x82） | float 0.01，ints 3,3（**唯一带 USE_HIGHER_QUALITY + CLIP_ANGULAR 的预设**） |
| VEHICLE | 0x180；supported &= ~0x400 | ints 4,4 |
| CHARACTER | 0x80；supported &= ~0x400 | ints 4,4 |
| GRENADE | (req & ~0x400)\|0x10180 | ints 3,3 |
| PROJECTILE | GRENADE + 0x2（FORCE_GSK） | ints 3,3 |
| FULL_CAST | \|= 0x2100 | ints 5,5 |

推测接触 / 前瞻：hknp 默认对所有动态体做推测接触（look-ahead），quality 只决定它是否限于线性方向和距离。条目里两个 int（1 / 3 / 4 / 5）**[推断]**是碰撞迭代数 / 子步之类的「质量等级」，FULL_CAST 最高。FULL_CAST / POST_SOLVE_LINEAR_CAST 具体做什么，还没和代码对上。

### 2.2 设置入口（[证实]）
**hknp 写接口 setBodyQuality**
- 位置：写接口 vtable 0x18BC740 第 37 槽（+0x128）= **0xE51280**。
- 调用约定：
  - rcx = world+0x18（写接口）
  - edx = bodyId
  - r8b = qualityId
  - r9d = mode
  - 栈参数为 0 时额外调用 vtbl+0x178
- 做的事：
  - 写 body+0x89，其中 body = [this+0x20] + (id & 0xFFFFFF) * 0xB0；
  - 调 0xE52080（motion 在 [this+0x160] + body+0x80 * 0x80）；
  - 调 0xDAA430（刷新缓存）。

**游戏包装 Body::SetQuality**
- **0x6ED2D0**(BodyWrapper\* rcx, uint8 dl)：经 wrapper+0x100 → +0x58 → +0x18 拿到写接口，再调 +0x128，id 取 wrapper+0xF0。

**hknpBody 布局（stride 0xB0）**
- pos +0x30、id +0x50、flags +0x54、motionId +0x80、**quality +0x89**、material +0x8A
- 与 src/rubble_pass.h、src/physics.cpp 一致。

**游戏 Body 包装对象（0x110 字节，ctor 0x11B0580）**
- +0xF0 = bodyId，+0x100 = 世界包装（g+0x10）。

### 2.3 谁用什么 quality（[证实]：立即数和调用点；类名部分[推断]）

**A. 建体时写进 desc 的固定值**

| 位置 | 所在函数 | 对象 | quality |
|---|---|---|---|
| 0x2FA768 | 0x2F9920 | ModelDebris（碎片） | 1 DEBRIS |
| 0x4CDC93 | 0x4CD930 | keyframed 体 | 1 |
| 0x42B999 | 0x42B810 | | 0xA CHARACTER |
| 0x528C95 | 0x5284F0 | | 0xA CHARACTER |
| 0x534014 | 0x533930 | | 0xA CHARACTER |
| 0x6571AD | 0x656E90 | 直升机 | 0xA；插件 WeldVehicleChassis 已补丁成 9 VEHICLE |
| 0x6DA59D | 0x6DA410 | Cling（虫类附着） | 7 WELDED |

**B. 照抄资源 cinfo 的建体函数**（quality 来自模型 / 地图数据）
- 0x17D2A0：地图，STATIC 0
- 0x131050、0x2C6C10、0x3BDDB0、0x3D02D0、0x553120
- 0x5E78F0：container
- 0x7C75D0 / 0x7C7C20：Building / BoxObject
- 0x7C8D50、0x7C9860
- 0x11B2170、0x11B88D0（water）、0x11B9FD0

车 / 坦克底盘也走这一类，由模型物理数据决定（physics.cpp 注释：车身 7，瓦砾 1）。

**C. 运行时改 quality（调 +0x128）**

| 调用点 | 所在函数 | 对象 | quality |
|---|---|---|---|
| 0x2C58C7 | 0x2C5560 | 子弹代码，body 在 [rdi+0x3D0]；由 0x2C5413 调用，同处 0x2C5898 用 0x11B1840 设层 | 1 DEBRIS |
| 0x3C2B45 | 0x3C2380 | 通过 vtable 0x3BCD7C 引用 | 7 |
| 0x3F962C | 0x3F9460 | 由 0x3F9423 调用 | 8 CRITICAL（全游戏唯一用 CRITICAL 的地方） |
| 0x6DB151 | 0x6DB100 | Cling | 参数 |
| 0x6DBBFC | 0x6DB200 | Cling update | [rbx+0x110]，先和 body+0x89 比较 |
| 0x6ED452 | 0x6ED3F0 | **布娃娃** | 见下 |
| 0x6EDFCB | 0x6EDF90 | 布娃娃 | 部件数据 |
| 0x6EE9DF | 0x6EE980 | 布娃娃 | 部件数据 |
| 0x6ED521 / 0x6ED585 | 0x6ED480 | 布娃娃模式切换 | 见下 |
| 0x1351F7 | 0x1351C0 | 通用 | |
| 0x6925B1 | | 未识别 | |

布娃娃的 quality 来源：
- 0x6ED3F0(ragdoll, u16 q)：先把 q 写到 ragdoll+0xCC，再遍历 ragdoll+0x78 的部件数组（每项 0xC0）。对每个部件，用 [part+0x50]（BodyWrapper）调 +0x128，quality 取 **[part+0x40]+0xCC**（部件数据字节），不是参数 q。调用方：0x4A7E4F、0x53BD0C、0x56B863、0x663ACD、0x6667FD、0x6B5116 等。
- 0x6ED480（布娃娃模式切换）：
  - 状态 2/3：0x11B1960(…,1) 后调 SetQuality(…,**3 DYNAMIC**)，即 0x6ED51C `mov edx,3`。
  - 状态 4：0x11B1960(…,2)，SetQuality 取 [ragdoll+0x40]+0xCC（0x6ED57E），再调 0x11B1930 和写接口 +0x148。

**结论**
- 布娃娃 / 尸体在主动模式下是 DYNAMIC（3）或部件数据里的值；
- 子弹物理体（0x2C5560）是 DEBRIS（1）；
- 碎片是 DEBRIS；
- 车身是 7 / WELDED，直升机被插件补成 VEHICLE；
- 角色类是 CHARACTER；
- **没有对象用 FULL_CAST**，CRITICAL 只在 0x3F9460 一处。
- 「尸体穿地」（4.1 UFO 机器人）的对象跑的是 DYNAMIC / DEBRIS 级，没有更强的前瞻或子步。**[推断]**

### 2.4 插件能否逐体修改（[证实]：入口存在）
三种办法：
1. 运行时调 0x6ED2D0(BodyWrapper\*, q)，或直接调写接口 +0x128：
   `iface = *(*(g+0x10+0x58))+0x18`，也就是 `world+0x18`，参数 (iface, bodyId, q, 0, 0)。
2. 改各 desc 构建点的立即数（同 physics.cpp 的 0x6571AD 做法），desc+0x10+0x16 = cinfo.qualityId（desc+0x26）。
3. 直接写 body+0x89：**不推荐**，绕过了 0xE52080 / 0xDAA430 的缓存刷新。

注意：quality 库在 world+0x930，条目可写。插件可以在世界创建后改某个预设的 requested / supported flags，也可以注册 FIRST_USER_ID（16）以上的自定义 quality，不必套现成预设。**[推断]**：入口偏移已经证实，修改后的效果没有实测。

### 2.5 A4 补充（[证实]，src/body_quality_logic.h，tests/body_quality_test.cpp 对 EDF.dll 校验）
- 条目 +0x24 是 contactCachingRelativeMovementThreshold，+0x28 / +0x2C 是 motionRangeBreachPolicy / motionWeldBreachPolicy（hknpMotionRangeBreachPolicy 反射 0x18A17E0：NONE 0、CLIP_SPHERE 1、CLIP_AABB 2、LINEAR_CAST 3、DEFLECTED_LINEAR_CAST 4、FULL_CAST 5），不是「迭代数 / 子步」。上文 2.1 的「ints」按此读。
- 按 0xE13BA0 解出的 requested：DEBRIS 0x25C08、DEBRIS_TRIANGLE_WELDED 0x25E08、DYNAMIC 0x20C08、NEIGHBOR_WELDED 0x20C80、MOTION_WELDED 0x20902、TRIANGLE_WELDED 0x20E08、WELDED 0x20982 都带 0x20000（USE_DISCRETE_AABB_EXPANSION）且策略是 CLIP_SPHERE：这就是快速体穿地的原因。CRITICAL / GRENADE / PROJECTILE 是线性投射（3），VEHICLE / CHARACTER 偏转线性投射（4），FULL_CAST 全投射（5）。
- 布娃娃部件质量字节 [part+0x40]+0xCC 的读点只有四处：0x6ED44A、0x6EDFC3、0x6EE9D7（`movzx r8d, byte`，紧接 call [vtbl+0x128]）和 0x6ED57E（`movzx edx, word`，紧接 call 0x6ED2D0，后者只用 dl）。插件把这四处换成查表（BodyQualityUpgrade）。
- 0x2C5560（0x2C58C7 设 DEBRIS）建的是 ShellCase_RB（vtable 0x17A6B28，0x2C559D 的 lea），即抛壳的弹壳，不是子弹，不升级。
- 写接口 slot 43 0xE4ED90 = 给 body+0x54 加 flags（`or`），slot 44 0xE4EC90 = 清 flags（`not`+`and`），参数同 slot 37（iface, id, flags, mode, 0），低 4 位被掩掉。
- 0xE5CC20 是按 feature mask（0x101、0x201、0x2100、0x4200 …）注册碰撞分派函数，`bt ebx,0xd` 判的是这个 mask，不是 body flag 0x2000 的读点；0x2000 的读点仍未找到（BodyFlipBackface 只作实验开关，默认关）。

---

## 3. MAD 地图体怎么建、怎么拿 hknpWorld、插件能否加静态体

### 3.1 世界指针（[证实]，同 docs/re/raycast-re.md §1）
- `g = *(image + 0x20B2958)`。
- 游戏世界包装 = g+0x10。另一个世界在 g+0x130，两者都由 0x1193400 调建世界函数 0x11AD340 创建。
- hknpWorld = *(g+0x68)+0x20，vtable 0x18BC9C0。
- 写接口 = *(wrapper+0x58)+0x18，即 world+0x18（vtable 0x18BC740）。
- quality 库 = world+0x930，运动属性库 = world+0x928（src/jetprops.cpp）。

src 里已有的取法：
- src/gravity.cpp：`World()` 返回 g+0x10。
- src/heli.cpp ≈365：`BodyKind`，用 *(g+0x68)+0x20，并校验 vtable 0x18BC9C0 和 getter 0xDAB170。
- src/jetprops.cpp：写接口 0x18BC740。
- src/physics.cpp：常量 kWrapperWorld 0x100、kWorldOf 0x58、kWorldIface 0x18、kIfaceBodies 0x20、kBodyQuality 0x89、kBodyFlags 0x54。
- src/map_floor.h ≈96、src/edf41robo.cpp:328、src/bullet_expand_cull_logic.h:94。

### 3.2 MAD 建体链（[证实]）
1. **MAD 读取**：0x190770，由 0x117F90 调用（bigworld-re）。Preload_Fmex（ctor 0x1527D0，vtable 0x176BF88）在 0x152E91 经 0x18DD30 按 `<model>.hkt` 找碰撞。对象矩阵存在 +0x1200，map::havok_Body 在 +0x1240。
2. **havok_Body**：
   - 条目表是 std::list，挂在 +0xA8；node+0x10 是条目：+0 是 0xA8 字节 cinfo，+0x80 是 body 句柄。
   - Preload_Fmex 的 vtable 槽 0 是 0x153EB0（`add rcx,0x1240; jmp 0x17DD40`）。
   - 0x17DD40 先用 0x134030 取共享资源，再对 +0xA8 链表里每个条目调回调（[DAT_1817901f8]），回调里调 0x17D2A0，最后调 0x17F3C0。
3. **0x17D2A0（条目 → body）**：
   1. 用 0x11B0780 构造 desc，把条目 cinfo 拷进去，然后把 materialId 和 motionPropertiesId 都改成 0xFFFF；
   2. 共享材质 / 运动属性句柄取 (*param_1)+0x40/+0x48/+0x50/+0x58；param_2[4] ≠ 0 时改用 0x11ACF60；
   3. 调 `0x11AC750(*(image+0x20B2958)+0x10, &handle, desc)`；
   4. 调 0x17CD80，把句柄写到条目 +0x80。
4. **desc 布局（ctor 0x11B0780）**：

| 偏移 | 内容 |
|---|---|
| desc+0 | byte，1 = 立即 addBody。0x108E60、0x11B2170、0x11B88D0 会清成 0 |
| desc+0x10 | hknpBodyCinfo（ctor 0xDA0A10），见下表 |
| desc+0xC0 | 内嵌 hknpMaterial（ctor 0xDD0270） |
| desc+0x110 | 运动属性（0xDCFA10） |
| desc+0x180 / +0x188 | 共享材质句柄 |
| desc+0x190 / +0x198 | 共享运动属性句柄 |

desc+0x10 里 cinfo 各字段（偏移相对 desc）：
- shape +0x10、flags +0x18、collisionCntrl +0x1C、filterInfo +0x20
- materialId +0x24、**qualityId +0x26**、name +0x28、userData +0x30
- motionType +0x38、position +0x40、orientation +0x50、motionPropertiesId +0x98

5. **0x11AC750（建 body，签名 (worldWrapper\*, out handle\*, desc\*)）**：
   1. 拷一份 cinfo；
   2. desc+0x180 为空时，用 0x11ACCD0 注册材质；desc+0x190 为空时，用 0x11ACF60 注册运动属性；
   3. 把 handle+0x18 的 id 填进 cinfo.materialId 和 cinfo+0x98；
   4. 取写接口 `iface = *(wrapper+0x58)+0x18`，调 vtbl+0x58 `createBody(&id, cinfo)`；desc[0] 非 0 时再调 vtbl+0x68 `addBodies(id, 1)`；
   5. new 一个 0x110 字节的 Body 包装（ctor 0x11B0580），+0xF0 = id，+0x100 = wrapper；
   6. 调 vtbl+0x168(id, 0x8001, …) 订阅事件。

6. **合成 compound**：载入时游戏会把一组 body 形状合成一个 hknpCompoundShape（0x181420，由 0x142C40 / 0x157580 调用，组里多于 1 个形状时才合）。compound 遍历子形状时只递归 dispatch 3（0xDC59FB），其余当凸叶。所以往 MAD 里加的形状要么是凸体，要么是 dispatch 3 的复合形状，见 docs/re/map-redesign-re-underlay-crash.md。

### 3.3 插件加静态体（[推断]，所有入口都已证实）
可以复用上面的链路：
1. 在栈上或堆上调 0x11B0780 构造 desc；
2. 填 shape（自建的 hknpConvexShape 或 hknpHeightFieldShape）、position、orientation，motionType 0 / quality 0；
3. desc[0] = 1；
4. 调 0x11AC750(g+0x10, &h, desc)。

时机放在地图 body 建完之后。可以挂 0x17DD40 的尾部或者 0x17F3C0，在同一线程里加。

释放：
- 需要找到 Body 包装的析构 / 移除（destroyBodies 在写接口的某个槽，还没定位）；
- 换地图时世界会整体重建，**[推断]**插件加的体会随世界一起释放，但插件持有的句柄必须同时作废。

shape 怎么来：
- 要么调 Havok 的 shape 构造函数（凸包 / box 的 ctor RVA 还没定位）；
- 要么在安装期把托底体直接写进 MAD 的 hknpPhysicsSystemData，成为额外的静态 body。这是零 hook 的办法：**MAD 本来就能写**（hkcms_build.py），托底凸体当成普通地图 body 由原版 0x17D2A0 建出来。**推荐这条。**
