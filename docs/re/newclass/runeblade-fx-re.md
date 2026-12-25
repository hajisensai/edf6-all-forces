# 刻印剑士特效、M5 时停与武器解锁

代码：`src/runeblade_fx_logic.h`（外观，纯函数，`tests/runeblade_fx_test.cpp`）、`src/runeblade_fx.cpp`（运行时：生成形状、移动跟随物）、`src/runeblade_melee.cpp`（调用点、联机 cue、解锁）。全部画面都用 gpufx 形状（`src/gpufx/gpufx_shapes.h`，见 `docs/re/gpufx-re.md` 的「形状」一节），没有新贴图，也没有数量、尺寸或亮度上限。所有地址都是 EDF.dll（TimeDateStamp `0x678CCB46`）的 RVA。

## 1. 特效表

统一配色：以太蓝紫 `kEther (0.55, 0.38, 1.0)`，白色芯和边 `kEdge (0.9, 0.93, 1.0)`。每个形状的寿命都有限，跟随物在所跟对象离开场景时结束。

| 时刻 | 本机来源 | 对端来源 | 形状 |
|---|---|---|---|
| 任意命中 | `Queue::Step` 的命中回调 | `remoteQ` → `ShowGuarded` | 小符文圈（命中半径的一半；冲击波取原半径，爆裂取 0.8 倍）加一团光，`HitRune` / `HitGlow` |
| M1 每一刀 | `Out.slash`（1..3） | cue `slash` | 第 1 刀右→左，第 2 刀左→右且上挑，第 3 刀宽而平，`SlashArc` |
| M1 第三段拖尾 | strike `trail` | strike | 同一道宽弧，持续 `kTrailDelay+kTrailFrames` 帧（不少于 0.5 s），`TrailArc` |
| M2 蓄力 | `Out.lance`（`LanceLevel`：1/2/3） | cue `charge` | 枪尖三层符文环，等级越高转得越快，中间一层反向转，`ChargeRing` |
| M2 冲刺 | strike `thrust` | strike | 跟在玩家身后的长光带 `DashRibbon`；路径上每个点命中时出一个爆裂符文（呈直线连爆） |
| M4 下落 | `Out.fall` | cue `fall` | 蓝紫流星：光核 `MeteorCore` 加光带 `MeteorTrail` |
| M4 落地 | strike `smash` | strike | 巨大符文圈 `SmashRune`；每波命中各出一个与该波同宽的符文圈（冲击波向外扩散）；地裂焦痕 `SmashCrack` 在 `kCrackGlow`=4 s 内冷却后淡出 |
| M5 架势 | `Out.stance` | cue `stance` | 脚下表盘，线条随蓄力扫满，`StanceDial` |
| M5 拔刀 | `Out.markLine` | strike `iaido` | 沿刀路一道白蓝细线 `CleaveLine`，视野前斜切一道 `CleaveView`；本机按住 `kCleaveHold`=9 帧（见 §2） |
| M5 刻印 | 被刀路扫中的每个敌人 | cue `mark`（敌人的 net 引用） | 跟随敌人的表盘 `MarkDial`；`kIaidoDelay` 帧后在敌人**当时**的位置一齐爆裂（离开场景的敌人不爆） |
| R1 射击 | 手中卡宾（`ZW_RuneCarbine01`）的剩余弹数 `+0xBE8` 下降 | cue `shot` | 枪口符文 `MuzzleRune`、到命中点的光束 `ShotBeam`、命中点留 1 s 的符文 `ImpactRune`；命中点取射线上第一个离线不超过 `kShotReach`=2 m 的敌人，没有就取射程 144 m |
| R2 萤火 | `Out.firefly` 发出的光弹 | bolt（firefly） | 沿弹道的萤火光带 `FireflyTrail`，终点散开 5 个光点 `FireflyDot` |
| 符文步 | `runeblade.h` 的 `SetStepCueSink`（本机与 NPC 的起跳 / 空中步） | `runeblade.cpp` 已有的步法消息（sink 的 `local=false`） | 起跳时脚下一个平放的圈，空中步时背后一个竖直的圈，`StepRune` |

联机：特效只是本机画面。`ZWRM` 升到版本 2，新增 `Kind::cue`（`charge`/`fall`/`stance`/`mark`/`shot`/`slash`），伤害仍只在发起方结算。版本 1 的对端不兼容，按项目规则要求全员同版本。

## 2. M5「时停」：逆向结论与取舍

问题：要在拔刀瞬间停住整个世界，引擎里有没有时间缩放？

结论（以汇编为准，经 `vanilla.py`）：

- 引擎**没有时间缩放**，只有暂停位。System 对象 `*(EDF+0x20B2958)` 有两组位：原因位在 `+0xCD8`（由 `0x1196FC0` 设），计数位在 `+0xCDC`（由 `0x1195630` 设）。`0x1195630` 只有一个调用者 `0xDC460`（尾跳在 `0xDC512`），传的是 `edx=0xE`（计数位 2|4|8）。
- 状态一翻转，就会通知 `+0xCC0` 上挂的监听者（vtable slot 11）。
- 写这些位会停掉本机的整个模拟，并且触发暂停监听者（菜单、音频、联机同步）。联机时主机暂停会让各端的模拟错开，不安全。

取舍：**只做本机画面上的暂停**。本机刻印剑士的水平速度清零 `kCleaveHold`=9 帧（`runeblade_melee.cpp` 的 `me.hold`），同时画出明亮的刀路线和视野斜线。敌人和对端照常运动。真正的「世界停住」没做（见 §4）。

## 3. 解锁与交付路径

- **新存档**：`tools/zw_weapons.py` 中 M1–M4（`ZW_RuneSaber01` / `ZW_RuneLance01` / `ZW_RuneRing01` / `ZW_RuneHammer01`）和 R3（`ZW_RuneStars01`）的 acquire 改为 1，与 R1 一样。WEAPONTABLE 第 5 列为 1 的行由新档初始化（`0xDC170`）直接持有。`src/weapon_series.inc` 的初始位由 `tools/gen_weapon_series.py` 按 acquire 生成。
- **旧存档**（这些行出现之前建的档）：`GrantRuneBladeArms`（`src/runeblade_melee.cpp`，声明在 `runeblade_melee.h`）在本机刻印剑士的第一帧执行一次。它按行号找到 `WeaponRecord`（`weapon_records.h`），再调用 `ported::Own` 把上面 5 行设为持有。重复调用没有副作用。
- **M5（`ZW_RuneIai01`）**：acquire 保持 0。同一函数在当前内容为 EDF6 主线（`GameContentId()==0`）时检查当前模式存档：`gs+0x57A4`、`kClear`=8、10 个兵种 × 512 行，看最后一关（第 `kStoryMissions-1` 行，即 146）是否被任一兵种以任意难度通关过（与 `zw_unlock_logic.h` 的口径一致）。通关过就持有 M5。
- R4（`ZW_EtherBeacon01`）不在本次范围内，仍为 LOCKED。

## 4. 缺口

1. 真正的世界时停没做（见 §2），只有本机画面上的暂停。
2. ~~区域命中仍出 GrenadeBullet01 的原版爆炸外观~~：已压掉（`edf41c::QuietBlast`，2026-11-28，按汇编）。
   - GrenadeBullet01 vtable `0x17A17E0` 槽 5 的 update `0x264AB0`：核心（子弹 +0x140）死亡（核心 +0xAF4 bit 0x1）且 `(flags & 0x22) == 0x22`
     （0x20 = custom #0=1「寿命到即爆」）时，`0x264BD9` 调 `EffectGenUtil::Explosion 0x2E5ED0`（rcx = `[0x20B2980]`，rdx = 子弹 +0xCC0 位置，
     r8 = +0xCD0 方向，xmm3 = +0xB60 / 5.0，栈参数：震屏、颜色指针、光），随后 `0x264BEF` 放爆炸音（blastsound.cpp 已接管，默认预设无音）。
   - 范围伤害在核心自己的 update 里（`0x236427..0x236464`，半径用核心 +0x788，初始化时从 +0xA20 拷来），与上面这次调用无关；
     +0xA20（= 子弹 +0xB60）初始化后只用来算火球大小。所以只改这个调用点，伤害不变，只少了火球、震屏、焦痕和点光。
   - 做法：`RedirectCall(0x264BD9)` 指向插件函数，按 rdx − 0xCC0 还原子弹指针；`QuietBlast` 生成子弹时记下 `0x1194280` 返回的对象指针
     （64 格原子环，1 s 过期，命中即取走），在表里就不画，否则照调原版（gpufx 对 0x2E5ED0 的头钩照常生效）。其它 Blast 用户（黑洞、载具装备）不受影响。
   - 对端不再生成 0 伤害的 Blast（它现在什么也不显示），只画符文。
3. 解锁只在本机刻印剑士的第一帧执行：读档后没上过刻印剑士的存档，整备界面暂时看不到这些行。可以在读档后的统一授予点（`airstrike.cpp` 的 `Grant` 一类）加一次调用。该文件不属于本任务，没有改。
4. 以下都没有实机验证：各特效的观感，对端显示，R1 弹数检测（`+0xBE8`），M5 跟随与爆裂，解锁授予。
