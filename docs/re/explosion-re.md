# 原版爆炸的伤害与推力路径（逆向，EDF.dll 0x678CCB46）

为「统一爆炸物理模型」（球面波前外扩、逐目标按超压结算）准备。只读逆向，以汇编为准。置信度：**H** = 逐条读过汇编；**M** = 读过关键指令或引自已有笔记并抽查；**L** = 推断。

相关旧笔记：`docs/re/decoy-blast-re.md` §1、`docs/re/damage-stats-re.md`、`docs/re/gravity-re.md`（§0 各家族速度入口、§3 击飞、§4 质量、§5 ragdoll）、`docs/re/map-redesign-re-fmbrt.md`、`docs/re/building-collapse-re.md` §1.4、`docs/re/shield-re.md`、`docs/feedback/feedback-2026-11-21-missile-dud.md`。

## 1. 汇合点：0x542860（范围伤害的「逐目标」核心）

三层结构（H）：

| RVA | 作用 | 参数 |
|---|---|---|
| `0x542670` | AmmoExplosion 的范围伤害（半径 = GDI+0x58） | `(GDI* rcx, bool* any rdx, hitSet* r8, SceneObject* ignore r9)`；内部 `0x106070` 取过滤信息（层 13），`0x5426BD` 读 GDI+0x58 作为 AABB 半边长，`0x54279A` 调 `0x11A70B0` 做 Havok 范围查询（中心 GDI+0x30），`0x5427BF` 调 0x542860 |
| `0x542490` | 同上，但半径由调用方传入 xmm3 | `(GDI*, bool*, hitSet*, float R xmm3, u32 filterInfo [rsp+20], SceneObject* ignore [rsp+28])`，`0x5425D6` 调 0x542860 |
| `0x542860` | 拿到查询结果后逐目标判定并入队结算 | `(GDI* rcx, bool* rdx, hitSet* r8, float R xmm3, u32 filterInfo [rsp+20], SceneObject* ignore [rsp+28], {u32* ids; int count}* [rsp+30])`，r9 不用 |

GDI（GameDamageInfo）里和爆炸有关的字段：+0x10/+0x18 攻击者 weak_ptr，+0x24 攻击方队伍，+0x30 爆心 vec4，+0x40 冲击向量（子弹速度 × AmmoHitImpulseAdjust），+0x50 伤害，+0x54 命中尺寸，+0x58 爆炸半径，+0x60 u16 标志（0x02 爆炸弹、0x01 破坏建筑、0x04 强制破坏、0x20 不过滤敌我、0x40 强制伤害、0x1000 不检查护盾遮挡），+0x70 命中记录向量（data 指针 +0x78，count +0x88，每条 0x30 字节：点 +0x0、第二个 vec4 +0x10、bodyId +0x20），+0x90 hitSet。

**0x542860 的直接调用点 5 个**（H）：

- `0x23250E`：子弹 0x2321B0「有尺寸的直击」，xmm3 = core+0xBE0（命中尺寸，不是爆炸）。
- `0x5425D6`：0x542490 内部。
- `0x5427BF`：0x542670 内部。
- `0x429DD7`：0x429B00（GiantDango 附近）。
- `0x543326`：0x5432E0 列表伤害，由 Humanoid_BigGreyBoss_Meteor::vslot_5 在 `0x44BB16` 调用。

**0x542670 的调用者 8 个**（H）：子弹命中 `0x232689`（core+0xAF4 & 0x10，且 core+0xB00 == 0，`0x232616..0x232672`）；子弹到期 / 其它子弹类 `0x234CAB`、`0x236420`、`0x23693B`；DeiroiFootParts_Toe `0x32DBED`；Berserker Bomb `0x34A3D0`；Berserker_Large `0x34DEE6`；SoldierDroneEquipment_Bomb `0x55A64D`。

**0x542490 的调用者 16 个**（H）：子弹命中但 core+0xB00 != 0 时 `0x2326D5`（半径 = core+0x788，层 13）、`0x234CF4`、`0x236464`、`0x23697F`；MapObjectDestroy2 `0x1B6E15`、MapObjectDestroy `0x1B7419`（地图物件被毁时的爆炸）；任务脚本 BVM native 102（`0x2240B0` → `0x2242DB`，签名 `'p'`，参数是地图里的一个命名点 / 区域，例如 DM005_2 的「初期破壊1」）和 native 103（`0x2233E0` → `0x223617`）；EfsBullet_HitAreaEffect::DamageEffect `0x24097A`；SpiderStringBullet03 附近 `0x28432B`；TimeShip_Anchor `0x3F8990`；TimeShip_Capsule `0x3FCE69`；DropBoat512 `0x4F5750`；UfoCarrier508 `0x4F9DAA`；`0x6C80B9`、`0x6C8D29`。

各类爆炸怎么进来：

- 子弹 AmmoExplosion（命中或到期）走 0x542670 或 0x542490（H）。
- 空中支援、炮击等由支援武器发射子弹，最后同样走子弹路径（L：没有逐个核对每种支援武器）。
- 敌人死亡爆炸（Berserker、DropBoat、UfoCarrier 等）由各类自己调 0x542670 或 0x542490（H）。
- 任务脚本爆炸走 BVM native 102 / 103（H）。

**所有伤害型爆炸最终都汇入 0x542860**（H，0x542490 / 0x542670 / 0x5432E0 都进它），只有 0x23250E 那一路是直击，要靠标志区分（见 §6）。另外，死亡特效里的 ExplosionAddSelectActivePartFunc（`0x5F89B1` → `0x6E5DB0`）只按质量给 ragdoll 部件施加冲量，不造成伤害，也不经过 0x542860（M）。

## 2. 目标枚举、判定与推力

### 2.1 枚举（H）

- 空间查询在外层：0x542670 / 0x542490 调 `0x11A70B0`（Havok 查询，AABB 半边长 = R，中心 GDI+0x30，过滤信息为层 13 或 12），得到 body id 列表交给 0x542860。不是遍历全部对象。
- 0x542860 的第一轮（`0x542B67`，只在 GDI+0x60 没有 0x1000 时执行）：遍历 id，body 属性 key 2 是护盾（BarrierInfo）、并且 `0x22E800(prop, GDI+0x24)` 判定为敌对的，收进「遮挡护盾」列表（`0x542BCA`）。
- 第二轮：
  - 对每个 id，用 `0x11AD2E0` 取 Body，再用 `0x108200` 取 SceneObject（`0x542D17`）。取不到对象（纯 Havok 碎块）或对象等于 ignore 时跳过（`0x542D22` / `0x542D28`）。
  - `0x542E05` 调 `0x11AA270`，求「球（中心 O，半径 R）」与目标形状的最近点，没有接触就跳过（`0x542E0A`）。所以实际判定是球体，AABB 只是粗筛。
  - 遮挡检查：目标自己是护盾（`0x542E35`），或标志有 0x1000 时不做。否则 `0x542F47` 调 `0x11A77C0`，从最近点向爆心打射线，**只测遮挡护盾列表**（列表为空就不投射）；打中护盾就跳过（`0x542F4D`）。
  - 把最近点、第二个向量（w=1）和 bodyId 写进 GDI 副本的命中记录（`0x542F5A..0x542FA0`），`0x542FD4` 调 `0x541FF0` 入队。所有目标处理完后，`0x54301D` 调 `0x543920` 统一结算。全过程在同一帧内同步完成。

### 2.2 伤害（H）

- **不随距离衰减**：GDI+0x50 原样复制到每个目标。ApplyDamage `0x547C30` 只在 `0x548109` 读 +0x50 扣血，不读爆心和半径。爆炸范围内每个目标吃满额伤害。
- **不做地形或建筑遮挡**：能挡住爆炸的只有敌对护盾。墙后、地下的目标照样受伤。
- 结算链：`0x543920` 依次调目标 vtable 的 slot10 (+0x50)、slot9 (+0x48，消息 0x10000000)、slot11 (+0x58)。slot9 经 `0x54A530` / `0x54A586` 进入 ApplyDamage `0x547C30`。0x547C30 在 `0x5483F9` 读命中记录，交给 `0x54E3F0` 处理部件伤害（条件 obj+0x380 & 0x40）；在 `0x5485F9` 调 **slot 18 (+0x90) OnDamaged(obj, GDI*)**。

### 2.3 推力：没有统一实现，由各家族在 slot 18 里自己做（H/M）

0x542860 自己不写速度、不施加冲量（H）。击飞全部在各类的 OnDamaged（slot 18，个别是 slot 47）里实现，并且只在结算机执行：

- **HumanBase slot18 `0x5717D0`**（H）。条件：GDI+0x58 > 1e-6（`0x571D51`），且不处于某些状态。
  - 整体倒地：以 ragdoll 包围盒中心 c（`0x6E9B50`）为准，d = c − O，t = (R − |d|)/R × 0.5，方向 = n + t·(上 − n)（n 为 d 的单位向量），速度大小 = **8·ln(R)**（`0x57202C` logf），用 `0x4D940` SetLength 设长度后经 `0x6ECF20` SetLinearVelocityAll 写入（`0x572058`）。**与伤害、质量无关**；距离只影响方向，越近越往上。
  - 逐部件冲量：对每条命中记录，`0x6EA430` 按 id 找到 ragdoll 刚体，J = normalize(P − O) × max(8·ln(max(R − |P − O|, 0)), 0)，再由 `0x5722AF` 调 **`0x11B0CB0` ApplyPointImpulse(Body*, &J, &P)**。这是冲量，效果与刚体质量相关。
  - 已经是 ragdoll（+0x1180）时：用 GDI+0x40 冲击向量，模长取对数后乘系数，经 `0x6E6110` AddLinearVelocityAll 叠加（`0x572398`，M）。
- **GiantAnt 等昆虫 slot47 `0x40AA60`**（gravity-re §3.1.5，M）：|v| ≈ 2R，只取决于半径和方向，不看伤害、质量和 GDI+0x40；用 `0x6DAA10` Cling Launch(ctrl, &v, frames)。
- 其它家族（ShellFish、SpinnerUfo、GiantSpider、Nephila、UfoSmall507/515、ShootingTarget、GiantDango 等）的 slot 18 同样各自调用 `0x11B0CB0` / `0x6E5DB0` / `0x6ECF20` / `0x6E6110` / `0x6DAA10`（M：调用点已列出，公式没有逐个读）。
- **载具 VehicleBase slot18 `0x62E830`**：只在 +0x2E8（已死亡）时遍历座位，用 `0x62E1A0` 弹出乘员，**没有爆炸推力**（H）。载具被炸后在别处是否有位移，没有查（L）。
- **地图物件 / 建筑**：slot9 `0x127160` → slot13 `0x1267A0` / `0x142E70`，按标志 0x01 / 0x04 扣耐久；碎块飞散速度在 CrashModel `0x12C2C0` 里（building-collapse-re §1.4），与爆心没有物理耦合（M）。
- **BlowHit01**（vtable `0x17A3B98`，由 SolidExpBullet `0x28E950` 经 `0x274A30` 生成，Update `0x2888F0` → `0x2F2750`）是命中特效发生器，不是物理（M）。火球特效 `0x2E5ED0` 的尺寸取 core+0xA20/5，与伤害判定无关。

## 3. 质量字段

- Havok 刚体：**`0x11B13D0` GetMass(Body*)**，只对 motionType == 2 的动态体有意义（`0x11B14A0` GetMotionType 判断）。Body 的取法：`0x11AD2E0(world+0x10, id)` 或对象自己的刚体指针。插件可以直接调用，dreadnought-plan 和 vehicle-ram 都实机读过（506 飞行体读出 1 kg，说明原版质量不一定有物理意义）。
- 载具：物理初始化 `0x664380` 把各部件刚体质量之和写进 **veh+0x1710**（vehicle-ram-re.md:44，M），插件可以直接读。
- 角色（gravity-re §4）：
  - HumanoidBase、MonsterBase 硬编码 100。
  - HumanBase 来自 SGO `human_character_control_mass`（cinfo+0x34）。
  - InsectBase **没有质量**。
  - GiantDangoLarge 来自 SGO `body_mass`。
  - Berserker 另有 BlowAdjust / ExplosionBlowAdjust。
  - ragdoll 部件的刚体可以经 `0x6EA430`（记录步长 0xC0，+0x50 为 Body*）逐个读取 GetMass。
- 结论：没有一个对所有家族统一、又有物理意义的质量字段。统一模型需要插件自己维护一张「家族 → 质量」表，有字段的家族（载具 +0x1710、Human cinfo、ragdoll 刚体）读真实值。

## 4. 联机：在哪台机器结算（M）

- 0x542860 本身不判断是否联机：每台机器各自模拟重放的子弹，都会执行枚举和入队。
- 拒收发生在 ApplyDamage `0x547C30`：`0x547E1D` 用 `0x7748F0` 判断是否在会话中 → `0x547E38` 询问 slot35 (+0x118) → `0x547E95` 询问 slot34 (+0x110)。两者都拒绝时，只在 `0x547ED6` 发 0x10000007 命中通知，然后在 `0x548625` 返回，**不扣血，也不调 slot 18**。所以击飞只在接受结算的那台机器发生。
- 规则：
  - 敌人、NPC、物件由攻击者本机结算（slot34 `0x54F8D0`：攻击者在远端、消息又不是网络来的就拒收）。
  - 玩家（`0x5A3600`）和载具（`0x6347C0`）由被打方本机结算。
- 插件侧相关约定见 `src/host_settings_logic.h:8`。

## 5. 仓库里已有的挂钩与直接调用

- **`src/terrain_destruct.cpp:83, 2226-2250, 2411`**：在 **0x542860 函数头**挂了 jmp thunk（偷前 15 字节，签名 29 字节）。thunk 保存 rcx/rdx/r8/r9 和 xmm0-3 后调 `OnArea(GDI*)`，再跳回原函数，用于地形挖坑（只读参数，不改伤害）。
- **`src/damagestats.cpp:45-46, 396, 496-498, 555`**：用 RedirectCall 改写 0x542860 的调用点 0x23250E / 0x5425D6 / 0x5427BF，`AreaHook` 透传给 `areaNext`；没有覆盖 0x429DD7 / 0x543326。同一文件还在 0x547C30 函数头挂钩，并 RedirectCall 了 0x543920 的调用点 0x232702 / 0x23426F（:46、:554）。
- `src/dmgnum.cpp:3`：0x547C30 内 0x54820F 的跳转。
- `src/commander.cpp:385`：常量 0x547C30 / 0x54A530。
- `src/boarding.cpp:46`：RedirectCall 0x230EA6 → 0x541FF0。
- `src/bullet_expand_cull_logic.h:51, 76-77`：0x543920 / 0x23426F。
- `src/edf41robo.cpp:132-133, 143, 258`：直接调用 0x542670 造成范围伤害，并直接用 0x11B0CB0。
- `src/gravity.cpp:36`：使用 0x6DAA10 / 0x6ECF20 等速度入口。
- `src/object_update_mt_logic.h:73, 95`：0x11A77C0 的多线程门控。
- 只在注释里引用：`src/edf41classes.cpp:575`、`src/edf41_hitlayer.h:4`、`src/fuze.h:2, 12`、`src/plume_logic.h:256`。
- `autoturret/`、`common/` 里没有引用。

注意：两处挂钩已经叠在一起。damagestats 的调用点重定向先跳进 AreaHook，再调 areaNext（0x542860 函数头），然后进入 terrain_destruct 的 thunk。新挂钩要接进同一条链，不能再覆盖 0x542860 的函数头（已经被 jmp 改写，签名匹配会失败）。

## 6. 改成「波前外扩、逐目标按超压结算」的接入建议

### 6.1 接入点

- **推荐：在 0x542860 内部截获 `0x542FD4` 的入队调用（`0x541FF0`）**，或等价地截获 `0x54301D` 的结算。理由：
  - 5 个入口全部经过这里，原版已经完成了查询、球体最近点、护盾遮挡和命中记录，每个目标的 GDI 副本已经填好。
  - 对每个目标只需要做一件事：不立即入队，而是按 t = |P − O| / c（P = 命中记录里的最近点）登记一个延迟事件。
  - 这里拿到的 GDI 是 0x542860 栈上的副本（`0x5429B9` 用 `0x114210` 复制到 rbp+0x50），返回后就失效，所以必须**深拷贝**：weak_ptr 要增加引用计数，命中记录向量也要复制。
- 备选：不碰 0x542860 内部，而是在 damagestats 的 AreaHook / terrain 的 thunk 这一层拦下参数（GDI、R、filterInfo、ignore、ids），自己复制一份查询结果，延迟后再调用原函数。缺点是延迟时刻的目标位置已经变了，而原版会按新位置重新求最近点，自然就变成了「到达时按当时位置判定」。这个语义其实也可以接受，并且不需要自己维护命中记录。
- 只拦范围伤害：用 GDI+0x60 & 0x02（爆炸弹）或 GDI+0x58 > 0 过滤，把 0x23250E 的有尺寸直击排除掉。

### 6.2 到达时结算要调用的原版函数

| 用途 | RVA | 参数 |
|---|---|---|
| 入队 | `0x541FF0` | `(queue, weak{obj+0x28, obj+0x30}, GDI*)`，条目 0xA0 字节 |
| 结算 | `0x543920` | `(queue, bool* flag, hitSet*)` → slot10/9/11 → 0x547C30 → slot18（自动带上原版击飞和联机拒收） |
| 直接走消息（替代上面两项） | 目标 vtable slot9 (+0x48)，消息 0x10000000 → `0x54A530` | 同 0x543920 内部用法 |
| ApplyDamage 本体 | `0x547C30` | `(obj, GDI*)`，读 +0x50 伤害、+0x78 命中记录 |
| 刚体点冲量 | `0x11B0CB0` | `(Body*, const vec4* J, const vec4* P)` |
| ragdoll 整体设 / 加速度 | `0x6ECF20` / `0x6E6110` | `(ragdoll, const vec4* v)` |
| 昆虫 / 攀附体击飞 | `0x6DAA10` | `(ctrl, const vec4* v, int frames)` |
| 质量 | `0x11B13D0` / `0x11B14A0` | `(Body*)` |

### 6.3 超压结算的做法

- 伤害：到达时把 GDI 副本的 +0x50 改成超压函数 f(|P − O|, R, W) × 原伤害，再入队结算。原版是满额伤害，这里是行为改变。
- 推力：最简单的做法是保留原版 slot 18 的击飞（它只看 R 和方向）。若要按质量统一，可以把 GDI+0x58 临时置 0，让 HumanBase 跳过原版击飞（`0x571D51` 的门槛），再由插件按 J = 超压冲量 × 受力面积，调用 `0x11B0CB0` 或速度入口。昆虫走 slot47，需另行确认 R=0 时是否同样跳过（L）。

### 6.4 注意事项

1. **生命周期**：延迟期间目标可能死亡或被回收，要持有 weak_ptr（obj+0x28 / +0x30），到达时再 lock。攻击者 weak_ptr 同理。
2. **hitSet / flag**：原版用 hitSet 去重同一子弹多次命中。延迟结算时要给每次爆炸配一份自己的 hitSet，或者传 nullptr（edf41robo.cpp:258 就是这么用的）。
3. **联机**：伤害和 slot 18 只在接受方生效（§4）。插件延迟逻辑在每台机器上都会跑，但不需要另外同步，结算端规则由 0x547C30 保证。只有插件自己施加的推力（不经过 slot 18 的那部分）要遵守同一结算端规则，否则会在每台机器上各推一次。
4. **护盾遮挡**：原版只在爆炸那一帧检查遮挡。波前模型若要在到达时再检查，需要自己用 `0x11A77C0` 重新投射，或者走 6.1 的备选方案，让原版在延迟时刻重新完整运行一遍。
5. **地形破坏**：terrain_destruct 的 OnArea 在函数头运行。如果走备选方案（延迟调用整个 0x542860），地形坑也会跟着延迟并重复触发，要给 OnArea 加一个「已处理」标记，或者把延迟调用改成直接跳到 0x542860+15 之后的原始代码。
6. 0x429DD7 / 0x543326 两个入口没有被 damagestats 覆盖，只在函数头或函数内部挂钩时才能拦到。

## 7. 审查补充（2026-12-16）：flag 的读法、线程归属、插件自造 GDI

### 7.1 `0x543920` 写的 flag 没有调用方读（H）

- `0x543920` 先 `mov byte [rdx],0`，再对每个结算的条目 `or byte [r13], byte [entry+0x13]`（GDI+3，`0x543AF1` / `0x543AF5`）。
- `0x542860`：flag 存在 `[rbp-0x80]`（`0x5428AB`），只在 `0x543012` / `0x54301D` 传给 `0x543920`，之后不再读。
- `0x542670` / `0x542490`：调用方的 rdx 原样透传（rbx）。两者共 24 个调用点逐个看过，调用后都没有读自己的 flag 局部变量。
  - 唯一的再用是 `0x2321B0`：它在 `0x232702` 把 `[rbp+0x6f]` 再传给 `0x543920`，而 `0x543920` 会先把它清零。
- `0x5432E0`：传的是 home slot `[rsp+0x50]`，调用后丢弃。`0x429DD7` 用局部 `[rsp+0x40]`，从不读。`0x32DBED` 是尾调用。
  `0x23250E` 是直击，模型不截获。
- 结论：没有调用方依赖「命中了任何目标」，所以被波前模型延迟的目标不必提前置 flag。blast_wave 结算时用自己的局部 flag。

### 7.2 线程（结构路径 H；虚调用没有闭合，所以整体 M）

- `0x543920` 的调用方都是对象的 slot4 / slot5 更新，都在游戏线程：
  - `0x6F15B0`（多个 slot5 共用）
  - `0x4A8FD0`（InsectBase slot4）
  - `0x3A5A80`（Merman slot5）
  - `0x368490`（GiantDangoLarge slot5）
  - `0x543340`（BigGreyBoss_Meteor slot5）
- Havok 工作线程的接触回调（docs/re/havok-mt-re.md §3）只在锁内经 `0x541FF0` 入队。
  从这些回调前向搜到深度 8，都到不了 `0x542860` / `0x542670` / `0x542490` / `0x5432E0`，也到不了 `0x2E5ED0` / `0x2E7A30`
  （唯一的命中是 `0x6EC450 → 0x104C00` 直接调用，不是我们挂的点）。
- 原版爆炸特效到震屏的两个点 `0x2E6262` / `0x2E7AB1`（`0x2E5ED0` / `0x2E7A30`）的调用方：
  - 子弹 slot5
  - slot18 / 48 OnDamaged（来自上面的结算）
  - MissionScriptBVMImplement slot0
  - 动画事件函数指针
- building_structure_runtime 的 RootDecision：`0x126922` 在 `0x1267A0`（slot13）里，后者从 slot9 `0x127160` 到达，
  而 slot9 又由 `0x543920` 调用，所以在游戏线程。
- 插件侧仍按「可能被别的线程调用」加固：
  - blast_present 的 Keep 不再投射线，地面探测挪到 tick。
  - blast_effects 的 probes 加 SRW 锁，并改为拷出。
  - blocks / thermals 只有 tick 读写。

### 7.3 blast_effects 自造的落块 GDI（H）

- 落块 GDI：flags 0，半径 0.45，经 `0x542670` 进 `0x542860`，函数头的 terrain OnArea 先跑。
- 原版挖坑由 `terraindig::DemolitionStrength(flags)` 决定，flags 为 0 时强度 0，直接返回，不挖。
- 插件给它显式打标记，不靠「0.45 < 0.5 最小半径」这个隐含条件：BlockHit 期间 `ownHit` 与 `BlastWaveNotBlastBegin/End` 都置位。
  于是冲击波模型不截获它，`BlastEffectsArea` 不收它，`BlastModelOwnsCrater` 返回 false。
- `static_assert(kBlockRadius<kLeastRadius)` 作为第二道保险。
