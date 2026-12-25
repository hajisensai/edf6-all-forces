# 载具武器瞄准线（红线）逆向

2026-10-03。目标：NPC 驾驶的直升机 / 喷气机不显示从炮口向前的红色瞄准线，玩家自己坐上去时照旧显示。

## 谁创建它（H）

- `Weapon_VehicleShoot` 构造函数 `0x6B3250`。
  - 工厂 `0x79D370` → `0x79D393` 会走到这里。
  - `Weapon_VehicleMaser`（`0x6B08A0`）、`Weapon_VehicleRailGun`（`0x6B31C0`）、`Weapon_VehicleSwingShoot`（`0x6B3AA0`）也都经过它。
- 构造函数读 `custom_parameter`（`weapon+0x1A0` 的 variant 数组）：
  - **第 0 项**取整（`0x6B3398`–`0x6B33E4`），大于 0 才 `new` 一个 0x140 字节的 `WeaponAimLine`：
    - 构造函数 `0x687550(line, 段数)`；
    - vtable `0x17E2418`；
    - 段数上限 256，存在 `line+0x130`。
  - 第 1 项是 float，存 `weapon+0x1640`。
  - 第 2 项非零时置 `weapon+0x1644`。
- 例如 V_506HELI_GATLING01_L 的 `custom_parameter = [60.0, 1.0, 1.0]`，就是 60 段。
- 存放位置：
  - `weapon+0x1630` 是共享引用控制块 `{strong, weak, obj}`；
  - `weapon+0x1638` 是裸指针。

## 谁画它（H）

- 武器每帧函数 `0x6B3660`：`weapon+0x1638` 为空就跳过（`0x6B3675`），否则在 `0x6B3822` 调 `0x6899F0(line, …)`。
- `0x6899F0` 先把 `line+0x88` 清 0（本帧顶点数）。如果 `line+0x130`（段数）为 0，就直接跳到结尾（`0x689A54` → `0x689BFA`），**不生成任何线段**。
- `0x6B0F60` 是 `Weapon_VehicleShoot` 的析构函数体（先释放瞄准线，再析构基类），**不能**拿来单独释放瞄准线。

## 做法（src/crew.cpp `AimLines`）

1. 每辆载具每帧（输入钩子里），遍历每个座位的武器（`seat+0xC8` 是 holder 数组、`+0xD8` 是数量，`holder+0x10` 是武器）。
2. 取 `weapon+0x1638`，确认它的 vtable 是 `0x17E2418`。
3. 按座位上的乘员处理：
   - NPC（RideAi 的 dummy），或者驾驶座是 NPC 时的空座位（410 的两门舱门炮没人坐，由插件瞄准）：记下段数，然后把 `line+0x130` 写成 0；
   - 玩家：把记下的段数写回。
4. 不改任何 SGO，也不改共享文件，玩家自己的瞄准线不受影响。
5. 例外（2026-10-05 用户要求「飞机的原版机炮的两条红线显示删掉，改成我们自己做的」）：玩家坐在由玩家战机飞控驾驶的插件飞机里
   （`playerjet.cpp` 的 `PlayerJetOwnSight`：`IsPlayerJet`，即这套飞控认作自己的机体，不按具体机型标记判断），并且 ini
   `PlayerJetGunSight=1` 时，玩家座位也按 NPC 处理：段数记下并写 0，HUD 改画插件自己的机炮瞄准具（`hud.cpp` `GunSight`，见
   `docs/re/hud-re.md` §5）。`PlayerJetGunSight=0` 时下一帧把段数写回（同样先 `EnsurePoints`）。NPC 的处理不变。
   - 没有改喷气机机炮的 SGO（`custom_parameter[0]` 写 0 可以让瞄准线根本不建出来，但那样 `PlayerJetGunSight=0` 也没法
     恢复，而且只管得了 `EDF6VC_JET_GUN_*`，管不了玩家以后开的其它插件飞机的武器）。运行时这条对任何武器的瞄准线都有效，
     已装的旧武器文件也不用重装。
6. 原版直升机（2026-10-05 用户要求「直升机瞄具也换成我们的」）：玩家驾驶或坐炮位的原版直升机（`heli.cpp` `IsHelicopter`，且
   `BodyOf == none`，即不是插件的机体：`helisight.cpp` `PlayerHeliOwnSight`），ini `PlayerHeliGunSight=1`（默认）时，玩家座位的
   瞄准线同样记下段数并写 0，HUD 改画插件的瞄准具（`docs/re/hud-re.md` §6）。座位的处理整理成三种（`crew.cpp` `Want`）：
   - 隐藏：NPC 坐的座位；NPC 驾驶时的空座位；玩家坐、且这架有自己的瞄准具（插件飞机 `PlayerJetOwnSight` 或原版直升机
     `PlayerHeliOwnSight`）。
   - 恢复（先 `EnsurePoints` 再写回段数）：玩家坐、且没有自己的瞄准具——包括 ini 改成 0 后的下一帧。
   - 不动：远程玩家（`Rider::other`）。（2026-10-14 前「没人驾驶的载具上的空座位」也在这里，见文末同日一节：
     空座位现在一律隐藏。）
   - 瞄准具只认「线现在被隐藏」的炮（`crew.cpp` `HiddenAimGuns`：座位武器里有 `WeaponAimLine` 且段数为 0），所以输入钩子里
     `HeliSightFrame` 排在 `AimLines` 之后（`tools/selftest.py` `heli_sight_after_aim_lines` 检查顺序）。原版就没有红线的炮
     （`V_409HELI_GATLING01` 的 `custom_parameter` 为空）没有可替换的东西，不画瞄准具。
7. 其余原版载具（2026-10-06 用户要求「把所有原版载具都改成咱们的显示……弹着点也加上」）：玩家坐的不是插件机体、也不是直升机的原版载具（`vhud.cpp` `PlayerStockOwnSight`），ini `StockVehicleHud=1`（默认）且 HUD 能画（`hud.cpp` `HudReady`）时，玩家座位的瞄准线同样按「隐藏」处理，HUD 改画该座位每件武器的弹着点（`docs/re/hud-re.md` §7）；`StockVehicleHud=0` 时下一帧按「恢复」写回。原版屏幕中心的准星没有改动。

## 2026-10-10：真实机组的红线没被隐藏

用户：「npc载具红线会显示出来」。

- 根因：#88 起支援载具的乘员是当场入座的**真实士兵**，座位读出来是 `Rider::other`（`common/seat.cpp` `SeatRider` 只把 RideAi 的替身认作 `Rider::dummy`）。原来的 `Want` 只对 `Rider::dummy` 隐藏、对 `other` 一律「不动」，`npcDriven` 也只认驾驶座上的替身，所以真实 NPC 坐的炮位、以及真实 NPC 驾驶的载具上没人坐的炮位，红线都留着。
- 修法：座位持有者改按 `npcai.cpp` `NpcInSeat` 判断——替身，或活着且不是任何一台机器玩家的士兵（与 `NpcDriver` 同一判据，`NpcDriver` 改为 `NpcInSeat` 取 0 号座位）。纯决策移到 `src/aim_line_want.h`（`Holder` → `LineWant`），`crew.cpp` `LineHolder` 做座位到持有者的映射，`npcDriven` 用 `NpcDriver`。
- 没用 `NpcCanYieldSeat`：它还要求本机有联机权限、且不是任务脚本的小队，是「能不能挪动这个 NPC」的判据；画不画线是本机显示问题，联机客户端看到的房主 NPC、任务脚本里的真人乘员也要隐藏。
- 远程玩家（`Rider::other` 且是某台机器的玩家）仍「不动」，与原来一致。
- 测试：`tools/aim_line_want_check.cpp`（9 项，含「旧判据会把真实机组的线留着」以复现报告）；selftest `aim_lines_hide_real_crews` 钉住接线（变异：`npcDriven` 退回只认替身、`LineHolder` 退回只认替身，两处都变红）。
- 未实测：没有进游戏看。

## 2026-10-14：没人坐的飞机仍有红线

用户：「飞机在外面会有红色预瞄线」。

- 根因：`aim_line_want.h` `Want` 对空座位只在「驾驶座是 NPC」（`NpcDriver`）时隐藏，其余「不动」；`Weapon_VehicleShoot`
  构造时段数就大于 0，从没被隐藏过的空座位原版照常画线。于是请求来的空机、插件自己飞的无人机（座位全空，`JetFliesItself`）、
  机组还在走去登机的支援机，红线都一直画着。
- 修复：空座位一律隐藏（谁驾驶都一样，空座位上没有人需要这条线）；`npcDriven` 参数随之删除。玩家坐上来时仍按「隐藏 / 恢复」
  两条处理（`SetLine` 记着段数，`EnsurePoints` 后写回）。离线：`tools/aim_line_want_check.cpp` 新增空座位与旧规则复现两条。
- 已知限制：每辆载具最多记 32 条被隐藏的线（`crew.cpp` `kLinesPerVehicle`，空座位一律隐藏后由 12 提到 32）。`AimLines`
  最多走 16 个座位 × 每座 16 件武器，理论上能超过 32：超出的线不清零、保持原样（照常画），只在 `State.lines` 固定数组里找空位，
  不越界；每辆载具第一次没有空位时记一行 `AIMLINE v=…: 32 lines already hidden …`（`State.linesFullLogged`，换任务 / 换载具槽清零）。
  被隐藏的线段数总记在表里，不会有「清了零却没记」的线。
