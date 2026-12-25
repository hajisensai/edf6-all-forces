# 2026-11-29 反馈：新兵种进任务闪退

## 用户原话

> 新角色进任务闪退了

（同一轮的其它原话分属地图 / 整备 / 战机等线，记在各自的 feedback 文件里。）

## 证据（本机日志与崩溃转储，只读）

- `EDF6VehicleCrew.log`，build `32ddbf6843`（origin/main 的 `32ddbf68`）：
  `ZWSOLDIER create #1: ZwRuneBlade ... (type 5)`，同一帧建出三把武器（`SCOPESPREAD` 行：row 2122 cat 500、row 2113 cat 501、row 2125 cat 502），
  约 0.1 s 后 `CRASH ... C0000005 at EDF.dll+0x68FD28, reading 0xB0`。
- 转储 `EDF6.exe.114520.plugin.dmp`：`movaps xmm0,[rax+0B0h]`，`rax = 0`，`rbx = ...91b00`（就是日志里 row 2122 那把武器）；
  栈 `0x68FD28 ← 0x59B49D（SoldierBase slot 5 里 0x59B498 call 0x68FD00）← 0x550C41（AssultSoldier slot 5）← 插件 slot 5`。
- 同一会话里载具手（type 4）进任务没崩（武器只有 `arms_r` 的手枪和无模型的载具行）。

## 根因（静态逆向，已核汇编）

- `WeaponBase` 构造 `0x68AF70..0x68AFA7`：取武器 SGO `ModelConstraint[0]`，若 InitParam `+0x58` 非空就拼上这个后缀，
  再 `0x11001F0(拥有者骨架, 名字)` 找骨骼，结果存 `weapon+0xE88`；找不到只打一行 `root node not found` 继续。
- InitParam `+0x58` 来自士兵武器组 `+0x30`（`0x58F50B..0x58F510`），即 `soldier_weapon_slot` 第 [3] 项；
  剑兵的武器组是 `_r` / `_l`，游击兵（两个新兵种的身体都是它）是 0 = 无后缀。
- 每帧挂枪 `0x68FD00` 无条件读 `[weapon+0xE88]+0xB0`。
- 刻印剑士的 5 把近战行（`ZW_RuneSaber01` / `Lance01` / `Ring01` / `Hammer01` / `Iai01`）用剑兵模板，`ModelConstraint` 是 `['arms']`；
  `p505_ranger.mdb` 与 NPC 用的 `n601_common_ranger.mdb` 只有 `arms_r` / `arms_l`，没有 `arms` → `+0xE88 = null` → 进任务第一帧崩。
  支援 NPC 刻印剑士（`EDF6VC_ZW_RUNEBLADE*.SGO` 的 `soldier_load_weapon` 带 `ZW_RuneSaber01`）同样会崩。

## 修复

- `tools/zw_weapons.py` `hold_on_body`：建武器 SGO 时把 `ModelConstraint[0]` 写成游击兵身体上的完整骨骼名（`arms` → `arms_r`，
  近战状态本来就是剑兵右手组的，见 `tools/make_runeblade_look.py` `MELEE_R`）；没有规则的名字直接拒绝建包，不生成会崩的 SGO。
- `tests/runeblade_weapons_test.py`：纯逻辑部分测改名与拒绝；有游戏时对玩家身体和 NPC 身体的 MDB 逐行核对 class 4/5 每把武器的挂点骨骼存在。

需要重新安装（安装器从 Root.cpk 重建 `Mods/WEAPON/ZW_*.SGO`）后实机确认。
