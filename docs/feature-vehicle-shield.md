# 载具护盾

拍板台条目 pr444-62e5dafa。X-Morph 原作里高级铠甲坦克、托尔图加移动护盾战车自带护盾，移植时没做（`docs/xmorph-names.md`）。现在补上：受击先扣护盾，护盾打空后才扣车体耐久；HUD 显示护盾值；联机同步。

## 数据

- 数据表在 `pylib/vehicle_shields.py`：哪辆车有护盾、护盾值、脱战多久开始回复、每秒回多少。
- `python tools/gen_vehicle_shields.py` 生成 `src/vehicle_shields.inc`。`--check` 已加进 `tools/check.py` 和 CI。
- 每行用 X-Morph 单位键（`pylib/xm_units.py`）推出两份车体 SGO：呼叫版 `EDF6VC_<F>.SGO` 和测试场版 `EDF6TR_<F>_MISSION.SGO`。插件读载具 `+0x08` 资源节点的文件名来认车（`docs/damage-stats-re.md` 第 4 节），大小写不敏感。

| 载具 | 护盾 | 脱战后开始回复 | 每秒回复 |
| --- | --- | --- | --- |
| 高级铠甲坦克（`xm_medium_tank_advanced`，耐久 5000） | 2500 | 5 s | 250 |
| 托尔图加（`xm_medium_shield_generator`，耐久 4000） | 3000 | 4 s | 300 |

托尔图加原作的「给周围地面部队加护盾罩」没有做，这里只有车辆自身的护盾。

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

## 实机待验

- 受击先扣护盾，打空后才扣耐久；修理不受影响。
- HUD 护盾行和护盾条的数值、位置。
- 脱战 5 s / 4 s 后开始回复，回复速度符合数据表。
- 联机：房主和客机看到的护盾值一致；客机驾驶（owner 交接）后护盾值连续，不会重置。
