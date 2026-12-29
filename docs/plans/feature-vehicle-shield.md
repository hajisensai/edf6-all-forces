# 载具护盾

拍板台条目 pr444-62e5dafa。X-Morph 原作里高级铠甲坦克、托尔图加移动护盾战车自带护盾，移植时没做（`docs/notes/xmorph-names.md`）。现在补上：受击先扣护盾，护盾打空后才扣车体耐久；HUD 显示护盾值；联机同步。

## 数据

- 数据表在 `pylib/vehicle_shields.py`：哪辆车有护盾、护盾值、脱战多久开始回复、每秒回多少。
- `python tools/gen_vehicle_shields.py` 生成 `src/vehicle_shields.inc`。`--check` 已加进 `tools/check.py` 和 CI。
- 每行用 X-Morph 单位键（`pylib/xm_units.py`）推出两份车体 SGO：呼叫版 `EDF6VC_<F>.SGO` 和测试场版 `EDF6TR_<F>_MISSION.SGO`。插件读载具 `+0x08` 资源节点的文件名来认车（`docs/re/damage-stats-re.md` 第 4 节），大小写不敏感。

| 载具 | 护盾 | 脱战后开始回复 | 每秒回复 |
| --- | --- | --- | --- |
| 高级铠甲坦克（`xm_medium_tank_advanced`，耐久 5000） | 2500 | 5 s | 250 |
| 托尔图加（`xm_medium_shield_generator`，耐久 4000） | 3000 | 4 s | 300 |

托尔图加原作的「给周围地面部队加护盾罩」见下面「护盾罩」一节；上表是车辆自身的护盾。

## 伤害结算（汇编依据：vanilla-code）

`ApplyDamage 0x547C30` 处理所有 GameObject 的伤害消息 `0x10000000`：

- `0x548109` 读原始伤害，`0x548134..0x548152` 在 `xmm6` 里算出最终的 HP 变化量（受击为负）。
- `0x548156 cmp byte [rdi+0x2E8],0; jne 0x548182`：已死亡就跳过。
- `0x54815F movaps xmm0,xmm6`、`0x548162 addss xmm0,[rdi+0x2F8]`：把变化量加到 HP 上。
- `0x54816A minss [+0x2F4]`、`0x548172 maxss [+0x2F0]`、`0x54817A movss [rdi+0x2F8],xmm0`：夹紧后写回。

补丁把 `0x54815F..0x54816A` 这 11 字节改成 `jmp` 到一段 shim。这段字节里没有跳转目标落入（`vanilla.py refs` 无结果），其他模块也没有补丁或签名校验落在这一段：damagestats 钩在函数头，dmgnum 改的是 `0x54820F` 并校验 `0x548148`，subcarrier 校验的是 `0x548109`。shim 调 `ShieldHit(obj, change)`，护盾按载具查表，先吃掉能吃的部分，剩下的才进 HP，然后照原指令 `addss` 并跳回 `0x54816A` 做夹紧。护盾吃掉的部分根本到不了车体，不是事后回血。

- 进入 shim 时 rsp 是 16 字节对齐（dmgnum 的 stub 也依赖这一点）。补丁点之后，下一次 `call 0x89d90`（`0x5481C9`）之前只读 `xmm0`（shim 已写）、`rdi` 和非易失寄存器，所以调用破坏易失寄存器没有影响。
- 伤害数字（`[rbp+18]` 来自 `xmm6`）不变，显示的仍是整次伤害。
- 修理（变化量为正）原样通过，不算受击。

## 联机

在线时，原版只在对象的伤害权威机上结算扣血：`0x547E1D` 调 `0x7748F0`，不是权威机的副本把伤害转发出去后就返回，走不到 `0x548156`。载具的伤害权威机就是注册 owner，也就是 `+0x128` bit0 为 0 的那台。普罗透斯的护盾 HP（`proteus.cpp DefenseOwner`）也是这么判的。

所以护盾由**伤害权威机**计数和回复，经 object_net（tag 15，类型 `VSHD`，`src/vehicle_shield_logic.h Wire`）发给其他副本：值变化时最快每 100 ms 发一次，否则每 500 ms 发一次心跳。其他机器只采纳收到的值；两次收包之间按同一回复规则本地推算，让 HUD 平滑，收到权威值后覆盖。

这里没有按「房主权威」做。载具的扣血本来就在伤害权威机上结算，如果改由房主计护盾，客机当 owner 时扣血和扣护盾会落在两台机器上，需要再加一次往返才能对上。

房间协议升到 39（`src/mod_room.h`），全员同版本。

## HUD

`StockHudReadout` 新增 `shield / shieldMax`，在 `vhud.cpp StockHudFrame` 里填入。`hud_vehicle.cpp StockBlock` 在车体耐久条下面画一行「护盾 当前 / 上限」和一条青色护盾条，护盾打空后这行字变红。文本是 `hudtext.inc shieldRow`。

## 护盾罩（托尔图加）

拍板台条目 pr453-76f7b2d4。原作（X-Morph Defense `packs/00_win32_data.zip`）：

- `entities/units/ground/medium_shield_generator.ent` 的 `ChildDescComp` 把 `shield/medium_shield_generator_shield` 挂在 `att_shield_generator` 骨骼上，是一个跟车走的罩子实体。
- 罩子 `HealthComp`：`max_health 2000`、`is_shield 1`。罩内单位受到的弹丸被罩子挡下，伤害扣罩子的耐久，所有人共用这一份。
- 罩子耐久打空后触发 `OnShieldDestroyed`（`lua/units/ground/medium_shield_generator.lua`）：发生器冒烟，罩子淡出移除，**不会再回来**。
- 罩子网格（`meshes/shield/medium_shield_generator_shield.mesh` 的 Ogre 包围盒）：x、y 方向 ±32.3 m，z 0 ~ 23.1 m，半径取 **32 m**。

移植：

- **罩子跟随托尔图加**：`aura.cpp` 在载具帧里按车体 SGO 名认出托尔图加（查 `vehicle_shields.inc` 里 `domeRadius > 0` 的行，呼叫版和测试场版都认），位置、有人驾驶或停着（同光环车的 `Active`）沿用光环的 `Truck` 记录。罩子立着的条件：车没毁、有人驾驶或停着、罩子耐久还有。总开关是 `AuraVehicles`。
- **谁受益**：同玩家阵营的士兵和已知载具（`Soldier` / `KnownVehicle`），在车半径 32 m 内；托尔图加自己也算。
- **怎么扣**：`ShieldHit`（载具护盾之后）调 `AuraDomeHit`：这次受击在载具自身护盾吃完后剩下的伤害，再从罩子的耐久里扣；剩下的才进 HP。修理不受影响。罩子盖住不止一个（两辆托尔图加）时依次扣。
- **数值**：耐久 8000，不用原作的 2000：X-Morph 的单位耐久 100~250，EDF 的伤害大一个数量级，2000 一两下就没了。打穿不再恢复（同原作），托尔图加自己的车体护盾（3000，会回复）不受影响。数据在 `pylib/vehicle_shields.py` 的 `dome_radius / dome_pool`。
- **联机**：每台机器只在**友军的伤害权威机**上结算友军的受击，所以耐久池是每台机器各扣各的：每台机器把「自己的受击从罩子里扣走的累计」用 object_net（tag 15，类型 `DOME`，`vshield::DomeWire`）发给托尔图加的其他副本，余量 = 池 − 本机累计 − 各对端最新累计。累计只增不减，收到旧的或重复的无影响，丢包由心跳（500 ms）补；一台机器没有扣过就不发。两台机器同时扣最多多扣各自那一次的伤害，之后两边都归零，不会出现一边还有罩子一边没有。罩子立不立由各机器按托尔图加副本的位置、驾驶状态自己算（和光环列表无关，不走 AFAU）。
- **HUD**：附近（400 m 内）立着的罩子在地面画一圈 32 m 的蓝色虚线（和光环圈同一套，`aura.cpp Publish` → `hud.cpp AuraHud`）；玩家站在罩内时，光环那一行末尾显示「护盾罩 N%」（余量百分比，`vshield::DomePercent`，剩一点显示 1%）。
- **球罩**随车移动。开启 `GpuFx` 时，各端按本地收到的护盾状态绘制半透明蓝色球面。罩外可以透过正面看到车辆，边缘较亮；罩内向外看也能看到罩壁。耐久耗尽后保护立即结束，罩体用 0.7 秒淡出。
- 房间协议升到 41（`src/mod_room.h`）：旧版没有 `DOME`，收不到别人的扣除，罩子耐久在两台机器上各算各的。

## 实机待验

- 受击先扣护盾，打空后才扣耐久；修理不受影响。
- HUD 护盾行和护盾条的数值、位置。
- 脱战 5 s / 4 s 后开始回复，回复速度符合数据表。
- 联机：房主和客机看到的护盾值一致；客机驾驶（owner 交接）后护盾值连续，不会重置。
- 护盾罩（和托尔图加同一局里测，看日志 `DOME`）：托尔图加停着或有人驾驶时日志出现 `DOME ... up`；32 m 内的士兵、NPC、载具受击先扣罩子，日志里池子在减；走出 32 m 外受击照常扣 HP；罩子打空时日志 `DOME ... broken`，之后不再回来；车被毁或无人驾驶且在移动时 `down`。
- 护盾罩 HUD：托尔图加周围地面出现 32 m 蓝色虚线圈；走进圈内光环行显示「护盾罩 100%」，受击后百分比下降，打空后圈和读数都消失。
- 联机：客机的士兵在罩内受击，房主那边托尔图加的 `DOME` 余量同步下降；两边同时打到空时都是 `broken`。
