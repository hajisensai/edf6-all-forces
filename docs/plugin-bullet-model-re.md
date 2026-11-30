# 插件无模型子弹与每帧模型列表（静态逆向）

EDF.dll TimeDateStamp `0x678CCB46`，地址全是 RVA。H = 反汇编里直接读到；M = 由代码结构推出；L = 推测。全部是静态分析（`vanilla-code` 索引 + capstone），没有实机核对。实现在 `src/edf41classes.cpp` 的 `FireMade` / `LeaveModelList`，判定表在 `src/edf41_bullet_model_logic.h`，离线核对见 `tests/edf41_bullet_model_native_audit.py`。

## 1. 问题

- 场景对象 `+0x1A` bit 0 置位后挂在场景管理器的列表 `+0x420` 上，`0x11978D0` 每帧对其调 vtable 槽 3（H）。`0x118A4B0` 置位，`0x118A3E0` 清位（参数是要清的位）（H）。
- 子弹类的构造函数会自己请求进这个列表（各类构造里 `0x118A4B0` 的调用点见第 3 节）（H）。
- 有些类的槽 3 每帧用 `0x1100B90` 给模型写姿态（写 `[model+0xB0]`），不判空（H）。模型取自 InitParam `+0x190`（shared_ptr，控制块 `[+8]` 是模型）（H）。
- `FireMade` 用 `0x1001D0` 构造自己的 InitParam，不填 `+0x190`（H，本仓库代码）。所以这类子弹由插件发出时模型为空，管理器一轮列表遍历走到它就会 C0000005，故障点在 `0x1100B90`，写 `0xB0`。2026-11-29 的崩溃转储就是这样：对象是 GrenadeBullet01，`+0x1168` / `+0x1170` 都是 0。

## 2. 槽 3 不判空就给模型写姿态的类（H）

| 类 | 槽 3 | 模型字段 | 备注 |
| --- | --- | --- | --- |
| GrenadeBullet01（含 `_MapNoDamage`，vtable `0x17A17E0` / `0x17A16E8` 共用槽 3） | `0x2648F0` | `+0x1170` | 写姿态在 `0x2649A9` |
| NapalmBullet01 | `0x264020` | `+0x1170` | |
| MissileBullet02 | `0x26E260` | `+0x1348` | |
| Volcanicrock01 | `0x2716A0` | `+0xF20` | |
| BombBullet01 | `0x296020` | `+0x1088` | |
| SmokeCandleBullet01 | `0x2A80D0` | `+0x1410` | |
| SupportUnitBullet01 | `0x2ADB60` | `+0x1440` | `0x2ADC50` 这条分支不判空 |

MissileBullet01（vtable `0x17A1C10`，槽 3 `0x26A810`，排队的 lambda `0x17A1D00` → `0x2695F0`）会判空：`0x269661 cmp qword [rcx+0x1340],0`，不在表里。

## 3. 插件实际发射、不读模型的类（H）

FireMade 的调用方会发这些类：DevShoot、刻印剑 FireBolt、zw_ringgun 发 LaserBullet02；母舰 401 发 LaserBullet02 / RocketBullet01_LowLight / LightningBullet01 / BeamBullet01 / PlasmaBullet01；edf41mother / edf41robo 的类名从 SGO 读。它们的槽 3，以及槽 3 排进 OnSyncRender 的 lambda（Holder 槽 1 是 invoke），都只读写内嵌成员，不读模型指针；构造函数也不读 InitParam `+0x190`：

| 类 | vtable | 槽 3 | 渲染 lambda / invoke | 构造中 `0x118A4B0` |
| --- | --- | --- | --- | --- |
| RocketBullet01 | `0x17A38E8` | `0x287DD0` | `0x17A3AF8` / `0x288210` | `0x286D59` |
| RocketBullet01_LowLight | `0x17A39A8` | `0x287DD0` | 同上 | 同上 |
| BeamBullet01 | `0x179F818` | `0x24D430` | — | `0x24C2FA` |
| LightningBullet01 | `0x17A0A28` | `0x25ACF0`（直接 `jmp 0x2F5F40`，作用于 `+0xE90`） | — | `0x259F0C` |
| PlasmaBullet01 | `0x17A0BC0` | `0x25CC10` | `0x17A0DB0` / `0x25D110` | `0x25B74B` |
| LaserBullet02 | `0x17A00B0` | `0x254D10` | `0x17A0170` / `0x255340` | `0x253F56` |
| FlameBullet02（edf41dragon，自己调 `0x1194280`） | `0x17A1348` | `0x262080` | — | `0x260B6D` |

LightningBullet01 的 `+0x1168` / `+0x1170` 是 dword / float 字段，不是模型指针，和 GrenadeBullet01 同偏移只是巧合（H）。

## 4. 修法

- `FireMade` 生成对象之后统一调 `LeaveModelList`：读对象 vtable 槽 3 的 RVA，查第 2 节的表；命中了、且对象的模型字段为空，就调 `0x118A3E0` 清 bit 0。之前只有 `Blast` / `QuietBlast`（GrenadeBullet01）单独做这一步（PR #451），现在挪进 FireMade，所有调用方都覆盖到，包括 edf41mother / edf41robo 从 SGO 读出的任意类名。
- 判定按「槽 3 + 模型字段为空」来做，不按类名写特例：同一个槽 3 的子类（GrenadeBullet01_MapNoDamage）自然一并覆盖；游戏自己发的、带模型的同类子弹不会经过 FireMade，也不受影响。
- 代价（M）：表里的类整个槽 3 都不跑了。GrenadeBullet01 的伤害、移动和爆炸在槽 5（`0x264AB0`）和子弹核心里，不受影响；1 帧寿命的 Blast 子弹本来就看不到槽 3 的效果。如果将来插件用 FireMade 发表里的类、而且子弹寿命不止 1 帧，它在槽 3 里的姿态和随帧特效会缺失。这类子弹本来就没有模型，正确做法是给它补上模型（填 InitParam `+0x190`），不是让它留在列表上。
- 多帧寿命的补法：`Bullet::model`（模型引用块，计数在 `+0` / `+4`，模型在 `+8`，和 `0x265906` 复制 `+0x190` 的方式一致：先 `+4` 后 `+0`，各自非 0 才加）。`FireMade` 在 `life>1` 且调用方给了模型时写进 InitParam `+0x190`（InitParam 析构 `0x100C90` 会放它，所以 FireMade 先加一份引用）；对象拿到模型后 `MustLeaveModelList` 自然为假，槽 3 照常跑。`life<=1`（Blast）不给。多帧寿命却没有模型的表内类仍会离开列表，并记一行日志（每进程最多 8 行）。判定在 `edf41_bullet_model_logic.h` 的 `GivesModel` / `LosesSlot3` / `Retain`，`tests/edf41_bullet_model_test.cpp` 覆盖。目前没有调用方给出模型：游戏里模型实例要靠武器 SGO 的 `animation_model` 加载，插件还没有按名取模型的入口（待有第一个多帧表内类的调用方时接）。
- 联机：清位只改本机这个子弹对象的列表标志，不改变子弹在各端怎么生成、由谁生成，不涉及联机消息，也不用升协议。
