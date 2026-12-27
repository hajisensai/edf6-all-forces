# 符文剑士（ZwRuneBlade，type 5）近战与特殊武装：实现与缺口

代码：`src/runeblade_melee_logic.h`（纯逻辑）、`src/runeblade_melee.cpp`（运行时）、`src/runeblade_melee_net.h`（ZWRM 编解码）、
`src/runeblade_ether.h`（以太槽最小版，RB-CORE 的正式版落地后由父会话对齐）、`tests/runeblade_melee_test.cpp`。

## 1. 武器行名（唯一出处 `runeblade_melee_logic.h` kArmRows）

| 行 | 武装 | 类别 |
|---|---|---|
| `ZW_RuneSaber01` | M1 三段连斩、空中下劈、第三段剑痕留 0.5 s 持续伤害 | 500 |
| `ZW_RuneLance01` | M2 蓄力后沿视线冲刺，直线贯穿 | 500 |
| `ZW_RuneRing01` | M3 双刃乱舞；按住 ≥20 帧松开 = 掷环绕身一周飞回，路过的敌人记印，回手后依次爆 | 500 |
| `ZW_RuneHammer01` | M4 地面横扫击退；空中蓄力竖劈，伤害随落差增长（每米 +0.1×，上限 5×），清空以太 | 500 |
| `ZW_RuneIai01` | M5 架势蓄力（8 格表盘），满蓄一线横斩，被斩中者约 1 s（60 帧）后爆 | 500 |
| `ZW_RuneRevolver01` | R2 连斩间隙副扳机射击，不打断连段（6 发 / 冷却 6 帧 / 装填 90 帧） | 501 |
| `ZW_RuneStars01` | R3 按住升起至多 7 个法阵（北斗形，每 10 帧一个，每个 8 以太），松开齐射 | 501 |

行本身由 RB-WEAPONS 写进 `tools/zw_weapons.py` 的 WEAPONS 末尾；本模块不写行。行没装上 = 该槽 Arm::none，武装不出动。

## 2. 运行时

- 链 AssultSoldier vtable 0x17CDF28 槽 5（原版 0x550C30，先核字节头），在 vehicler_foot 之后；克隆 vtable 复制活槽，所以符文剑士也走这里。
- 只驱动本机玩家（`PlayerHuman`）且 vptr 为 `soldier::zwVtables[1]` 的对象，在原版帧之后运行；SEH 包住，异常只记一行。
- 读：位置 +0x90、视角 +0x1240/+0x1244、扳机 +0xD70、离地帧 +0x1264、手中武器（+0x1950 列表中 +0x13E 置位者）、
  副扳机 +0x13C、AmmoDamage +0x89C；槽位武装每 30 帧从游戏状态读（`wequip::ReadEquipped(0,5)` + `ReadRow`）。
- 写：速度 +0x6B0（冲刺 / 下劈 / 竖劈），以太 +0x308（扣量 / 清空）。
- 命中：每个 Strike 按点 / 波 / 延迟展开（`Queue`），每点一个 `edf41c::QuietBlast`（静止 GrenadeBullet01，玩家所有，击杀归玩家，不画原版爆炸）；
  R2 弹与 R3 弹为 LaserBullet02（`edf41c::Fire`，带 custom 节点）。

## 3. 原版近战的关系

原版近战靠 CAS 事件（Weapon_Swing / ImpactHammer 及其子弹）出伤害。本模块只追加原版武器做不到的部分（剑痕、贯穿、环、印记爆、
落差竖劈、居合线、法阵齐射）。M2 / M5 / R3 和空中 M4 由 HideScriptedTrigger 在原版帧期间暂时屏蔽扳机，随后还原输入。地面的战锤仍使用原版横扫。武器识别优先看当前对象的 WeaponFile，缺少文件标识时才回退到装备表。

## 4. 联机（plugin_net 通道 "runeblade melee"，magic `ZWRM`，版本 3，定长 96 字节）

- 规则同 online_authority ShotCounts：玩家自己的弹只在本机算伤害。本机出伤害，并广播 strike / ring / bolt 三种消息。
- 对端：`SenderIsPlayer` 核发送者与玩家引用一致，strike 只画符文（不生成子弹）；ring 在对端按 `RingAt` 绕该玩家副本飞一遍
  （只显示）；bolt 以伤害 0 开一发。玩家位移由 EDF6Coop 的玩家同步带过去。
- 版本 2 加 `cue`（只显示：M2 蓄力、M4 下落、M5 架势 / 刻印（带敌人 net 引用）、M1 每刀、R1 射击），见 `runeblade-fx-re.md` §1。
- 版本 3 加 `seek`（R3 一发光矢：阵位下标、发射点、yaw / pitch、目标敌人 net 引用，可空）与 cue `arrays` / `twin` / `ringReady` / `ringMark`（带敌人引用与到爆裂的帧数）。版本 2 的对端整条拒收（全员同版本）。
- 布局见 `runeblade_melee_net.h` 头注释；越界字段整条丢弃。

## 5. 缺口（未做 / 未核实）

1. ~~没有新特效~~：已用 gpufx 形状做了全部 Effect 的特效（`runeblade-fx-re.md` §1）。GrenadeBullet01 的原版爆炸外观已由 `edf41c::QuietBlast` 压掉（同文 §4 第 2 条），命中只剩符文圈。
2. ~~R3 弹不追踪~~：已改为插件驱动的追踪光矢（§6）。
3. **未实机核实**：+0x6B0 速度单位（按 m/s 推断）、+0x1264 「>0 即在空中」（npc-mobility-re 与 firstperson 笔记说法冲突）、
   +0x13C 为副扳机按住、武器列表下标 = 槽位、`wequip` 只保证 UI 线程（这里在游戏帧线程读）。
4. ~~印记在记印时的位置爆~~：M5 的印记现在跟随敌人，`kIaidoDelay` 帧后在敌人当时的位置爆裂；对端按 cue `mark` 中的敌人引用挂表盘。M3 的环印记现在也跟随敌人，回旋环收回时依次在敌人当时的位置爆（敌人已消失则在切中处爆）。
5. 只处理本机玩家 0；分屏 2P 不驱动。
6. 依赖 RB-WEAPONS 的行（§1）与 RB-CORE 的以太槽；`runeblade_ether.h` 的偏移（+0x304/+0x308/+0x2FC）需与 RB-CORE 对齐。
7. 未开游戏验证（本轮只做离线：纯逻辑单测 + 单独编译）。
8. ~~R3 光阵盘面不随 yaw 转~~：`StepArrays` 每帧经 `gpufx::shapes::SetNormal` 把盘面法线设为玩家当帧的 `Flat(yaw)`。
9. ~~M3 回旋环伤害按当帧武器、穿墙~~：环的飞行是 `RingFlight`（`Throw` 记下投掷时的位置、朝向与武器基础伤害 `base`，切割与印记爆裂都用 `Out::ringBase`）；外飞时每帧沿本帧路径测 `MapFixedRay`，撞到地形即 `RingStopped`，停在命中点，`kRingReturn` 帧内折返手中。对端重放同样测地形。双刃舞的弧光仍只是外观，伤害仍来自原版挥砍。
10. ~~R3 原版开火与光矢叠加~~：本机刻印剑士手持 R3（`septenary`）时，`FrameHook` 在调用原版帧之前清掉扳机字节（原版武器组循环 0x59ABB0 在 0x59ADE9 读 +0xD70+组号，0x59ADFB 才写武器 +0x139=1），原版帧返回后再写回，插件自己的按住 / 松开判定不受影响。武器行数据没改。未实机核实原版锁定准星是否仍会显示。

## 6. 插件驱动的弹道（`src/runeblade_proj*.h/.cpp`，单测 `tests/runeblade_proj_test.cpp`）

- R3「七星」：按住依次升起至多 7 个光阵（北斗七星排布，`ArrayOffset`），松开每阵一发光矢。光矢先沿 `LaunchDir`（自斗勺中点向外、向上，
  加按下标的固定扰动）射出，转向率随年龄二次上升（`TurnRate`），每帧朝目标当帧的锁定点转，形成弧线；目标消失就改追离光矢最近的敌人
  （`kSeekReach` 内）。每帧沿本帧路径对所有敌人锁定点和地图（`MapFixedRay`）测碰撞：撞地图就地 `edf41c::QuietBlast` 爆裂；
  撞敌人则在敌人身上留一个跟随的印记盘（`BoltMark`，记下相对敌人的偏移），`kBoltMarkDelay` 帧后在敌人当时的位置爆裂，敌人已消失则不爆。
  对端同样留印记、按同样帧数爆（伤害 0，只画符文）。
- M3「群星」：按下是左右交替的双刃舞（cue `twin`），按满 `kRingHold` 帧成环（cue `ringReady`），松开掷出。环由插件驱动绕一圈后回到手中，
  沿途每个敌人只切一次（一次 Strike + 一个跟随敌人的小印记），环收回时印记按切中顺序依次爆裂。环身是平放高速旋转的符文盘 + 光晕 + 圆形光带。
- 联机：投掷者本机驱动并结算伤害；对端按 `seek` 消息用同样的数字重放光矢（伤害 0），按 `ring` 消息绕该玩家副本重放环（不出伤害），
  印记按 cue `ringMark` 挂在对应敌人上。
