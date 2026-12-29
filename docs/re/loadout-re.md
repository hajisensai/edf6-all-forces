# 强制装备（兵种 + 武器 + 支援/载具）逆向笔记

EDF.dll TimeDateStamp `0x678CCB46`，地址均为 RVA（ImageBase `0x180000000`）。全部是静态分析，**未实测**。
置信度标记：**[确认]** = 有指令级证据；**[推断]** = 由多处证据推出但没跑过；**[猜测]** = 只是假设。

武器清单：`docs/data/weapons.csv`（1564 行，从游戏 Root.cpk 的 `WEAPON/WEAPONTABLE.SGO`、`WEAPONTEXT.EN/JA.SGO`、
`DEFAULTPACKAGE/CONFIG.SGO` 生成）。

---

## 0. 结论速览

- 本机（离线 / slot 0）当前装备就在 `GameStatus` 里，GameStatus* 全局在 `EDF+0x20B2890`。
  - 兵种：`GS + 0x6E90 + slot*0x3E60`（int，0 Ranger / 1 WingDiver / 2 AirRaider / 3 Fencer）
  - 武器：`GS + 0x6E98 + slot*0x3E60 + class*0x18 + i*4`（int，WeaponTable 行号；**每个兵种各记一套 6 格**）
- 武器 ID = `WEAPONTABLE.SGO` 的**行号**（0 起）。名字 ↔ ID 由 `0xE1BA0`（按 SGO 名查行号）/ `0xE1CF0`（按行号取行）完成。
- 菜单里确认装备时，UI 直接把选中的行号写进上面那块 GS 内存（`UiWeaponSelect` vfunc1 `0x7DD680`，`UiSoldierSelect` vfunc1 `0x7DB520`）。存档只是 GS 的序列化。
- 离线建人路径 `CreatePlayer` → `0x1DC450` → `0x591410` → `0x595C80`（从 GS 抄装备）→ `0x5A3F90`（造人+造武器），**全程没有“是否拥有”检查**。资源预加载 `PreloadPlayerResource` → `0x59DE50` 也读同一块 GS。
- Air Raider 的载具槽（slot 4）、支援槽（slot 3），Ranger 的“支援/载具”槽（slot 3）都在同一个 int 数组里，和武器同一种 ID。
- 最实用的强制方式：插件在任务脚本 `PreloadPlayerResource()` 之前把 GS 这几个 int 改掉（可在 `0x59DE50` 入口 hook），任务结束 / 存档前还原。
- 存档（`%LOCALAPPDATA%\EarthDefenceForce6\SAVE_DATA\<SteamID64>\saveslotNN\MAIN.GST`）是加密/压缩后的二进制（熵 ≈ 8.0），有校验，且走 Steam Cloud；格式见下文 2026-10-25 补；仍走 Steam Cloud，改档要注意云端冲突。

---

## 1. 内存里的本机装备在哪里、谁写它

### 1.1 GameStatus 布局（与装备相关部分）

`GS = *(uint8_t**)(EDF + 0x20B2890)` [确认：`0x595CA4 mov rax,[rip+...]` 解析到 `0x20B2890`，multislot `mission.h` 同值]。
`slot` = 本机玩家槽（0 = 1P，1 = 分屏 2P；`0xAC650`/`0xAC9E0` 都拒绝 `slot >= 2`）。每个 slot 跨度 `0x3E60`（= `0xF98*4`）。

| 偏移（+slot*0x3E60） | 类型 | 含义 | 证据 |
|---|---|---|---|
| `0x6E68 + class*4` | int | 每兵种一个计数（用途未定，MissionSync 发出去）[猜测：出击次数之类] | `0x78EC31` |
| `0x6E90` | int | 当前兵种 0..3 | `0x595CB5`、`0x7DB6B2`（UI 写）、`0xAC696`（`set_player_soldier`） |
| `0x6E94` | int | 外观/服装编号，-1..3（UI 里 `(n%5)-1`） | `0x7DB7D0`、`0xD8700`（<0 时取默认） |
| `0x6E98 + class*0x18 + i*4` | int[4][6] | 每兵种 6 格装备，值 = WeaponTable 行号，-1 = 空 | `0x595D80..0x595DAD`、`0x7DD8AB`、`0xACA88`、`0x78EB40..` |
| `0x6F88 + (slot*0xF98+class)*4` | int | 护甲拾取数（multislot armor.h 已详述） | `0x595CD9` |

全局（不分 slot）每把武器一条 12 字节记录，按武器 ID 索引：

| 偏移 | 类型 | 含义 | 证据 |
|---|---|---|---|
| `GS + 0xEB50 + id*12` | u32 flags | bit0 = 已拥有，bit1 = 用过（`SetUsedWeapon`），bit2 = 新获得 [推断] | `0xAF28C`/`0xAF2C3`（unlock_weapon）、`0x70FB7F`（SetUsedWeapon） |
| `GS + 0xEB54 + id*12` | u8[8] | 该武器各项属性的星级 | `0xAF2BB`、`0x5A4397`（造武器时传入） |

最多 `0x800` 条（`0xDF720` 的循环上限）。

`GS + 0x14FF4`：本机玩家数（`SetUsedWeapon` 循环上限）。`GS + 0x14C78`：联机 4 条 `0xD4` 字节装备记录（multislot `mission.h`）。

### 1.2 各兵种的槽位（`CONFIG.SGO` → `SoldierInit`）[确认]

槽数由 `0xE3680(GS+0x130, class)` 从 CONFIG.SGO 的 SoldierInit[class][4] 的元素个数取得。

| class | 槽 i | 名称 | 允许的 category | 默认 |
|---|---|---|---|---|
| 0 Ranger | 0 | Weapon_Slot1 | 0–6 | AssultRifle01 |
|  | 1 | Weapon_Slot2 | 0–6 | aGrenadeLauncher01 |
|  | 2 | Weapon_SlotSupport2 | 20,23,21,22 | aHandGrenade01 |
|  | 3 | Weapon_SlotSupport1 | **7（支援装备）, 8,9,10（Ranger 载具）** | aSupportNone |
| 1 WingDiver | 0,1 | Slot1/2 | 100–106 | pRapier01 / pPulse01 |
|  | 2 | PaleSupport2 | 110,111,113,112,116,115,114 | pEnergyShield01 |
|  | 3 | PaleSupport1（核心） | 120 | pSupportNone |
| 2 AirRaider | 0,1,2 | Slot1/2/3 | 310–314, 303, 305 | eLimpetGun01 / eDrone_attacker01 / eDrone_airstrike01 |
|  | 3 | AirRaiderSupport | 302, 330–334, 331 | eDrone_sa01 |
|  | 4 | **SlotVehicle** | **306,307,308,309,320** | eVehicleNone |
| 3 Fencer | 0..3 | Slot1L/1R/2L/2R | 200–205 | hShield01/hGatling01/hShield01/hPileBanker01 |
|  | 4,5 | FencerSupport ×2 | 206–209 | hSupportNone0 / hSupportNone1 |

注意 **category 的百位 ≠ 兵种编号**：2xx 是 Fencer（class 3），3xx 是 Air Raider（class 2）。CSV 的 `class_id` 已按 SoldierInit 换算好。

### 1.3 谁写这块内存

- **装备界面确认武器**：`UiWeaponSelect` vtable `0x17F4528` 第 1 槽 `0x7DD680`，在 `0x7DD8AB`：
  `[GS + 0x6E68 + 4*((slot)*0xF98 + 6*(class+2) + i)] = 选中列表项的 id`，其中 slot = `this+0x10C`、i = `this+0x110`。[确认]
- **兵种选择**：`UiSoldierSelect` vtable `0x17F43D0` 第 1 槽 `0x7DB520`：`0x7DB6B2` 写 class，`0x7DB7D0` 写外观。改兵种后调 `0x7DA480` 把该兵种的 6 格读回 UI，**负值会被改写成 0**。[确认]
- **读档**：GS 由 `0xD62C0` 一带序列化/反序列化（`0xD6461 lea rcx,[r14+0x6E68]`）[推断]。
- **开发者命令**（零售版里仍注册着，`0xA1F90` 注册表，名字是 UTF-16）：
  `set_player_soldier 0xAC650`、`set_weapon 0xAC9E0`（**按 SGO 名**查行号再写进当前兵种的槽，查不到打印「武器が見つからない (%ls)」）、
  `set_armor_count 0xAB2C0`、`unlock_weapon 0xAF150`、`unlock_weapon_one 0xAF330`、`unlock_weapon_index 0xAF120`、`weapon_status 0xAFC60`。
  这几个处理函数是本笔记布局的旁证；调用它们需要命令参数结构（`[ctx+8]` 指向参数，+0 slot，+0x10 槽号，+0x28 名字），本轮没把参数结构完全还原，**插件直接写内存更简单**。[确认/参数布局为推断]

---

## 2. 武器 ID 格式与名称映射

- **ID = WeaponTable 行号（0 起）** [确认]：
  - `0x5A3F90` 循环里 `esi = weapon[i]` → `0xE1CF0(GS+0x130, &row, esi)` 取该行，再拿行里的路径 (`app:/weapon/xxx.sgo`) 交给 `0x58F360` 造武器。
  - `0xE1CF0` 用 `rsi*4` 直接索引行数组；`0xE1BA0` 逐行比较名字、返回行号（默认装备、`set_weapon` 都靠它把 SGO 名换成 ID）。
  - edf6-jaeger 的 `build.py` 也写明「Saves refer to weapons by row index」，删行后存档装着它会进主菜单崩溃。
- WeaponTable 来自 CONFIG.SGO `WeaponTable = 'app:/Weapon/WeaponTable.sgo'`，经 EDFModLoader 时 `Mods\WEAPON\WEAPONTABLE.SGO` 会覆盖它。**当前游戏目录 Mods\WEAPON 里没有 WEAPONTABLE.SGO**（只有 WEAPONTEXT.*，与表逐行对齐），所以现在 ID 就是原版 1564 行。装了加行的 mod（如 jaeger，追加在末尾）后，原有 ID 不变，新行在后面。
- 行格式（`table` 数组每行 9 列）：`[0] SGO 名, [1] 路径, [2] category, [3] 1/3（3 = MPACK 系列）, [4] 等级（0..1.x 的小数）, [5] 获取方式（0 普通 / 1 初始装备 / 3 DLC，见 jaeger build.py）, [6] 6 个难度的掉落参数, [7], [8]`。
- 名字：`WEAPONTEXT.<LANG>.SGO` 的 `text_table[id][0]`，与 WeaponTable 逐行对齐。
- **CSV**：`D:\APP\edf6-heli-npc\docs\weapons.csv`（UTF-8 BOM），列：
  `id, class_id, class, category, category_name, slot_indices, sgo_name, name_en, name_ja, level_raw, acquire, col3, col7, col8`。
  `slot_indices` = 这把武器能放进该兵种的哪些槽（`|` 分隔）。
  “空槽”请用各兵种的 None 行，不要写 -1：Ranger `aSupportNone`(305)、WingDiver 核心无空值（120 类必选）、Fencer `hSupportNone0`(866)/`hSupportNone1`(867)、AirRaider `eVehicleNone`(1262)。
  生成脚本见本文末尾。

---

## 3. 插件强制装备的做法

### 3.1 离线建人数据流 [确认]

```
任务脚本 MISSION.AC:
  Main():            PreloadPlayerResource();      // 0x1B8CC0 → 0x59DE50(slot)
  Main_usercode():   CreatePlayer("プレイヤー");     // 0x1B21E0 → 0x1BCC50(mode=0)
                     (CreatePlayer_NoWeapon = 0x1B2200 mode=1, CreatePlayer_InitWeapon = 0x1B21F0 mode=2)
→ 0x1DC450  每个玩家：联机 → 0x591130(index,...) 读装备记录；离线 → 0x591410(slot, transform, mode)
→ 0x595C80  建 PlayerSpec：+0 slot, +8 class(=GS+0x6E90), +0xC 外观, +0x10 护甲数, +0x18 vector<int> 武器（从 GS+0x6E98.. 抄）
→ 0x5A3F90  造人；mode 0 用 spec 里的武器，星级取 GS+0xEB54+id*12；
            mode 2 无视存档，用 SoldierInit 默认武器 + 4 星（0x0404040404040404 与表上限取小）
```

主流程 `MAINSCRIPT.AS::PlayMission_Common()`：`MissionSync("Sync")`（联机装备记录由 `0x78E9A0` 从 GS 打包）→ `SetUsedWeapon()`（`0x70FAF0`，给已装备武器置 flags bit1）→ `Mission()`（跑任务脚本）。重试（`MISSION_RESULT_RETRY`）会再跑一遍 `Mission()`，即再走一次 Preload + CreatePlayer。

### 3.2 推荐 hook 点

1. **`0x59DE50`（PreloadPlayerResource 的每玩家函数，`ecx = slot`）入口**：把目标兵种写进 `GS+0x6E90`，把目标武器写进 `GS+0x6E98+class*0x18+i*4`（只写该兵种的槽数 4/4/5/6）。这样**预加载的模型/武器资源**和之后 `CreatePlayer` 拿到的装备是一致的。[推断：0x59DE50 只被 PreloadPlayerResource 与 `0x225E30` 调用]
   - 不在预加载前改、只在 CreatePlayer 前改也“能跑”，但新武器的 SGO/模型没被预加载，会走运行时同步加载或出问题——**未验证，避免**。
2. 备选：在 `0x591410` 入口再写一次（保险），`mode != 0` 时不处理（脚本要求 NoWeapon / InitWeapon 时尊重脚本）。
3. **还原**：GS 会被结算后的自动存档写回存档（`Result_Offline` 存档），所以测试结束要还原。建议在 `0x591410` 返回后还原（玩家对象已建好，离线任务内没发现再读 GS 装备的路径 [推断]）；重试时 0x59DE50 会再次触发、再写一次。如果只是测试机、不在乎存档，也可以不还原。

最简伪代码（MinHook）：

```cpp
constexpr uint32_t kGameStatus = 0x20B2890, kPreloadPlayer = 0x59DE50;
struct Loadout { int cls; int weapons[6]; int count; };   // count = 4/4/5/6
void Apply(uint8_t* gs, int slot, const Loadout& l) {
    uint8_t* p = gs + slot * 0x3E60;
    *(int*)(p + 0x6E90) = l.cls;
    for (int i = 0; i < l.count; ++i) *(int*)(p + 0x6E98 + l.cls * 0x18 + i * 4) = l.weapons[i];
}
void __fastcall PreloadPlayerHook(int slot) { Apply(*(uint8_t**)(base + kGameStatus), slot, wanted); orig(slot); }
```

校验（插件侧必须做，游戏不做）：`0 <= id < 表行数`；`category(id)` 在该兵种该槽的允许列表里（CSV 的 `slot_indices`）；不写 -1。`0xE1CF0` 用 id 直接当下标，越界/-1 会读野指针（-1 被零扩展成 0xFFFFFFFF）。

### 3.3 拥有/解锁检查

- **离线建人路径不检查拥有**：`0x595C80`/`0x5A3F90`/`0x58F360` 里没有读 `flags bit0`。[确认（就这条路径而言）]
- 未拥有的武器星级字节多半是 0（从没拾取过），所以按 0 星属性造出来 [推断]；要固定属性可同时写 `GS+0xEB54+id*12` 的 8 个字节（上限见 `unlock_weapon` 里 `min(arg,10)`）。这会进存档，记得还原。
- UI 才是限制拥有的地方（列表只列已拥有）；联机还有额外限制：加入房间时 `0xD92B0` 内容拥有检查（`Lobby_WarnWeaponEquip`），以及按难度的护甲/武器等级上限。联机不在本次范围内。（更正，2026-10-17：上限值来自当前模式 ModeList 成员 7 的数据，`GS+0x6E58` 只是把房间的限制开关锁成开，不是上限本身；见 [weapon-level-cap-re.md](weapon-level-cap-re.md)。）
- `SetUsedWeapon` 会给强制装备的武器置 bit1（“用过”），进存档；无害但会留痕。

### 3.4 载具 / 支援

- Air Raider：slot 3 = 支援（302 生命/330–334 无人机/331 炸弹），slot 4 = **载具**（306–309、320），与武器同一数组、同一 ID 空间。[确认]
- Ranger：slot 3 同时容纳支援装备（7）和 Ranger 载具（8/9/10，例如 `eVehicle_Tank01` = Blacker E1 在 category 8）。
- WingDiver、Fencer 没有载具槽。
- 呼叫载具在任务内还受“呼叫点数”机制约束，本笔记未涉及。

### 3.5 联机（仅备注）

联机时每个玩家从 `GS+0x14C78+index*0xD4` 的记录建人（`0x591130`），记录由 `0x78E9A0` 在 `MissionSync("Sync")` 时从 GS 打包（2026-10-20 核实：唯一调用者是 AngelScript 绑定 `int MissionSync_Begin(int)` 的实现 `0x7920E0`，`0x7920EA call 0x78E9A0(edx)`；绑定登记在 `0x794076..0x79409E`，名字串 `0x17EF1A8`；插件在这里先做 4.1 颜色交换、读房主设置、关房间菜单的对话框，`src/mission.cpp MissionSyncHook`）：记录 `+0 class, +4 外观, +8..+0x1C 武器[6], +0x20 护甲数, +0xA4+i*8 星级`[推断]。要在联机下强制，需在 `0x78E9A0` 之前改 GS，所有人看到的都是改后的装备。

---

## 4. 改存档路线

- 位置：`C:\Users\<user>\AppData\Local\EarthDefenceForce6\SAVE_DATA\<SteamID64>\saveslot00..03\`：`MAIN.GST`（56 KB，即 GameStatus）、`COMMON.CFG`、`DEFP_*.MST`（各模式任务进度）、`TROPHY.DAT`；`SYSTEM\` 下是系统设置；`BACKUP\saveslotNN_<时间戳>` 是游戏自动备份；每个目录都有 `steam_autocloud.vdf`（Steam Cloud 同步）。
- 格式：`MAIN.GST` 头 48 字节无 magic，整文件熵 7.997 bit/byte → **加密（或压缩+加密）**。EDF.dll 里有 AES S-box（`0x18DA810`），导入 `CryptAcquireContextW/CryptGenRandom`；存档任务 `JobSaveData`（vtable `0x17F1098`，run `0x7C1670` / `0x7C1CB0`），校验函数 `0x7C1270`（hasher 对象，返回 `~crc` 形式的 32 位值）。密钥/算法本轮**没追到**。
- **2026-10-25 补：格式已追到**（静态反汇编确认，按此写回的存档离线解析与校验通过，未进游戏验证）。存档目录里的 MAIN.GST / COMMON.CFG / DEFP_*.MST / TROPHY.DAT 是同一套：
  - AES-256-CTR（Crypto++，RTTI `CTR_ModePolicy<Rijndael>`、`MD5`；派生代码 `0x7B9291`、`0xD3580`、`0xD31A0`），整文件加密、不压缩。key = `MD5(UTF-16LE("edf6"+文件名+".sav"))` ‖ 16 字节常量 `"Edf5.*_Steam_Ver"`；IV = `MD5(UTF-16LE("edf6"+文件名+".stm"))`。key/IV 固定，所以各备份密文大量字节相同。
  - 明文：`+0` `'MDB0'`，`+4` 版本 3，`+8` 正文长度，`+0xC` `~CRC32C(正文)`（加载时 `0x7C19B3..0x7C1A8A` 检查），`+0x10` 标签（MAIN.GST 为 0x69），`+0x14` 起正文 = GameStatus `+0x6E68..+0x14B50`。
  - 护甲存的是道具数（总数 `0x6E68`、1P 使用数 `0x6F88`、2P 使用数 `0xADE8`，三处同写），护甲 = base + step × n（`0xDE250`，base/step 来自 CONFIG.SGO）。武器每把 12 字节：4 字节标志（bit0 已拥有，bit2 新获得）+ 8 个星级字节（上限 = 武器表行第 7 列，`0xD7930` 钳制）。
- 结论：可行性低、风险高（校验、Steam Cloud 覆盖、版本差异），而且存档本身就是 GS 的镜像，内存路线能做的它都能做。**不推荐**。若一定要做：先用插件在内存里设好装备，再让游戏自己存档，相当于“用游戏当存档编辑器”。

---

## 5. 关键地址表

| RVA | 是什么 |
|---|---|
| `0x20B2890` | `GameStatus*` 全局 |
| `0x1B8CC0` | 脚本 `PreloadPlayerResource()` |
| `0x59DE50` | 每玩家预加载（读 GS 兵种+武器，提交资源请求 `0x7A3780`） |
| `0x1B21E0/0x1B2200/0x1B21F0` | 脚本 `CreatePlayer` / `_NoWeapon` / `_InitWeapon`（mode 0/1/2 → `0x1BCC50`） |
| `0x1DC450` | 单个玩家创建（离线/联机分流） |
| `0x591410` | 离线本机建人 `(slot, transform, mode)` |
| `0x591130` | 联机按记录建人 `(index, transform, mode)` |
| `0x595C80` | 从 GS 构造 PlayerSpec |
| `0x5A3F90` | 造人+造武器 |
| `0xE3680` | `(GS+0x130, class)` → 槽数 |
| `0xE34D0` | 兵种数 |
| `0xE2450` | `(GS+0x130, &out, class, i)` → 默认武器名 |
| `0xE1BA0` | `(GS+0x130, name)` → 行号 |
| `0xE1CF0` | `(GS+0x130, &row, id)` → 行 |
| `0x70FAF0` | 脚本 `SetUsedWeapon()` |
| `0x78E9A0` | MissionSync 打包本机装备记录 |
| `0x7DD680` | `UiWeaponSelect` 写入选中武器 |
| `0x7DB520` | `UiSoldierSelect` 写兵种/外观 |
| `0x7DA480` | UI 读回装备（负值改 0） |
| `0xAC650 / 0xAC9E0 / 0xAB2C0` | 开发者命令 set_player_soldier / set_weapon / set_armor_count |
| `0xAF150 / 0xAF330 / 0xAF120` | 开发者命令 unlock_weapon / _one / _index |

---

## 6. weapons.csv 生成方式

（一次性脚本，未落盘、未提交到任何仓库；按下面的逻辑可复现。）


逻辑：`rootcpk.default().read('DEFAULTPACKAGE','CONFIG.SGO')`（`pylib/rootcpk.py`）用 `pylib/sgo.py`（大端 SGO 也能读）解析 `SoldierInit` / `SoldierWeaponCategory`；
`WEAPONTABLE.SGO`、`WEAPONTEXT.{EN,JA}.SGO` 用 `pylib/dsgo.py` 解析；category → (class, 槽) 由 SoldierInit 反查。
如果装了改 WeaponTable 的 mod，应改读 `Mods\WEAPON\WEAPONTABLE.SGO` / `WEAPONTEXT.*` 重新生成（行号会变）。

## 7. 未验证 / 待实测

1. 只在 CreatePlayer 前改、不经预加载时会发生什么（同步加载还是失败）。
2. 未拥有、0 星的武器实际属性是否正常。
3. `0x591410` 返回后立即还原 GS，任务内是否还有路径读 GS 装备（HUD、结算画面的“使用武器”等）。
4. 外观 `+0x6E94` 跨兵种的取值是否需要一并调整（UI 换兵种时会同时写）。

---

## 8. 默认拥有呼叫武器（EDF6VC_CALL_*）

目标：12 把呼叫武器（`EDF6VC_CALL_INTERCEPTOR` … `EDF6VC_CALL_HELI_F`，以及以后同前缀新增的行）对玩家默认已拥有，
装备界面直接可选，不必在任务里捡箱子。下面全部是静态分析（capstone，`tools/edfre.py` + 临时脚本），**未实测**。
`MAINSCRIPT.AS` 指 Root.cpk 的 `MAINSCRIPT/MAINSCRIPT.AS`（明文 AngelScript 源码，`pylib/rootcpk.py` 的 `rootcpk.default().read('MAINSCRIPT','MAINSCRIPT.AS')` 可取出），行号按该文件。

### 8.1 武器表访问函数 [确认]

`cfg = GS + 0x130`（模式包 CONFIG 的访问器）。`[cfg+0x188]` = `{SGO 节点指针, 变量下标}`，指向 CONFIG.SGO 的 `WeaponTable` → `table` 数组，
由 `0xE2AD0`（读模式 CONFIG：依次取 `WeaponTable`/`table`、`ModeList`、`SoldierInit`、`SoldierWeaponCategory`）在 `0xE2BE4` 写入；
`0xE2AD0` 只被 `SetMode`（`0xDC460`，脚本 `SetMode(int)`）和 `0xD92F0` 调用。GS 子对象构造（`0xD6760`，`0xD6953`）把 `+0x188` 清 0。

| RVA | 原型（MS x64） | 说明 |
|---|---|---|
| `0xE23F0` | `uint32_t RowCount(void* cfg)` | 表行数。`unlock_weapon`/`0xD7930`/`0xDC170`/`0xDC550` 都用它当循环上限。插件拿行数就调它。 |
| `0xE1BA0` | `int32_t FindRow(void* cfg, const wchar_t* name)` | 从 0 起逐行比 `row[0]`（SGO 名），**UTF-16、逐 16 位比较、区分大小写**（`0xE1CB0..0xE1CC2` 是 `movzx word` 循环）。命中返回行号，**找不到返回 -1**（`0xE1CD3 mov eax,0xFFFFFFFF`）。 |
| `0xE1CF0` | `Row* GetRow(void* cfg, Row* out, uint32_t id)` | 返回 `out`（`0xD8BB4` 直接用返回值）。**不检查上界**（`id*4` 直接索引），调用前必须 `id < RowCount`。 |

`Row`（`0xE1D48..0xE22C7` 逐列填，`table[id][col]`）：`+0x00 wchar_t* name`(col0)、`+0x08 wchar_t* path`(col1)、`+0x10 int category`(col2)、
`+0x14 float`(col3)、`+0x18 float level`(col4)、`+0x1C int acquire`(col5)、`+0x20 int` 等级显示值、`+0x24 bool`(col7≠0)、
`+0x28 int content`(col8，内容包号)、`+0x2C int8 n`、`+0x2D int8[n]`(col6 各难度掉落参数)。两个字符串指针指进 SGO 数据本身，
**不分配内存、没有析构**（游戏在 `0xDC170`/`0xAF150` 里把 Row 放栈上反复覆盖，不清理）。游戏的栈上 Row 留 0x38 字节，插件用 0x100 字节缓冲更稳：col6 的元素数由表决定、GetRow 不截断（`0xE22C7` 把它存成 int8，`0xE2382` 按有符号字节比较循环，最多 127 个；不足 8 个时 `0xE23AA` 用 0 补到 8），所以 Row 最长 `0x2D+0x7F = 0xAC` 字节。（`tests/armory_native_audit.py` 核对 Row+0 / +0x10 与这个上界。）

**表加载前调用**：`[cfg+0x188]` 为 0，三个函数都会读 `[0+0x18]` → 访问违例。插件必须先判 `*(void**)(cfg+0x188) != nullptr`，
最可靠的是只在 8.3 的 hook 点里调（那时游戏自己刚用过这些函数）。WeaponTable 跟着模式走（每次 `SetMode` 重读 CONFIG），
行号不要跨 `SetMode` 缓存，每次在 hook 里重新查。

GS 的武器记录只有 `0x800` 条（`0xDF130`/`0xDF720`/`0xDF600` 的循环上限；GS 块 `+0x6E68` 长 `0xDCE8`，正好止于 `GS+0x14B50`），
`RowCount > 0x800` 时超出部分不能写。插件装上 8.8 的搬家后，记录在 `GS+0x150A8`、共 `0x2000` 条，插件代码一律经 `WeaponRecord(gs,id)` 取地址。

### 8.2 游戏自己是怎么“给”武器的 [确认]

flags（`GS+0xEB50+id*12`）的位：bit0 已拥有；bit1 用过；bit2 新获得（NEW）；bit3 星级提升（UP）。

| 位置 | 场景 | 未拥有的武器 | 已拥有的 |
|---|---|---|---|
| `0xDC170`（`Reset` 带 `RESET_FLAG_GAME_STATUS` 时，`0xDB580`→`0xDB920`） | 新档初始装备：`row+0x1C == 1`（acquire=1） | `flags \|= 4`，再 `flags \|= 1`、星级 = 4×8 | `flags \|= 1`、星级 = 4×8 |
| `0xDC550`（`0xDC170` 末尾调用；也是脚本 `UnlockDownloadContents()` 的实现） | 已安装 DLC 的武器（`GS+0xF8` 包列表） | `flags \|= 4`、星级 = 0、`flags \|= 1` | `flags \|= 1`（星级不动） |
| `0x2C76D0`（脚本 `ApplyResult(bool)`） | 任务里捡到的武器 | `flags \|= 4`、星级 = 0、`flags \|= 1`，再按箱子升星 `0x2CA580` | `flags \|= 1`，升星 |
| `0xAF150` `unlock_weapon [lv] [star]` | 开发者命令：先 `0xDF130` **清空全部 flags**，再把 `level <= lv` 的行 `flags \|= 4\|1`，星级 = `min(star,10)`（缺省 5）×8，最后 `0xD7930` | | |
| `0xAF330` `unlock_weapon_one [n]` | 调 n 次 `0xDF720(GS+0x6E68)`：找**行号最小的未拥有记录**（不看表行数，到 0x800 为止），`flags \|= 3`、星级 = 5×8 | | |
| `0xAF120` `unlock_weapon_index [id]`（缺省 0x50） | `0xDF6C0`：`id < 0x800` 且未拥有 → `flags \|= 3`、星级 = 5×8 | | |

结论：
- **置拥有就是 `flags |= 1`**。游戏的正常授予路径另外只做两件事：新拿到时 `flags |= 4`（NEW），并写 8 个星级字节。没有通知、没有别的表、没有计数器要同步。
  插件直接写 flags 与 `0xDC550`（DLC 授予）**逐位等价**。`unlock_weapon_one` 不能拿来用：它解锁行号最小的空位，跟我们的行无关，还会置 bit1。
- 唯一的下游影响：`UpdateAchievementCounter`（`0xDC9E0`）把已拥有数 `WeaponCount` 和比例 `WeaponGetRatio`（`0xD89A0`：已拥有且 acquire≠3 ÷ (行数 − DLC 行数)）
  报给成就系统。12 行本来就在分母里，置拥有让分子 +12，武器收集类成就可能略早解锁。
- **星级**：未拥有记录的星级就是 0（`0xDF130`/新档模板不写星级，DLC 与拾取授予显式写 0）。**0 星是游戏认可的正常状态**：
  DLC 武器授予时就是 0 星；`0xD8A90`（按星级算武器属性，UI 与造武器都用）对 0 没有特判；装备界面的调试 ± 星（`0x7DD95A..0x7DDA60`）把每项夹在 `[0, 上限]`；
  装备界面没有读星级做过滤（列表只看 bit0，见 8.4）。上限因武器而异（`0xD7930` 用 `0xE2820` 逐项夹）。推荐**新授予时写 0**（与 DLC 一致，捡箱子仍能升星）；
  若想给高星，写完调 `0xD7930(GS)`（`void __fastcall(GS*)`）让游戏按上限夹一遍。**已拥有的不要覆盖星级**，保留玩家捡箱子升上来的值。

### 8.3 写入时机与 hook 点 [确认/推断]

`MAINSCRIPT.AS` 里每条进入本部/联机的路径都是：

```
SetMode(mode_no);                 // 0xDC460 → 0xDB580(0x1C) 重置 + 0xE2AD0 读 CONFIG（WeaponTable 就绪）
LoadSaveData_ModeSelect();        // WaitSaveLoad(); ModeSelectLoadSaveData(); WaitSaveLoad();  读档在作业线程完成并已等完
UnlockDownloadContents();         // 0x70FF80: mov rcx,[GS]; jmp 0xDC550
UpdateAchievementCounter(...);    // 0xDC9E0
```

（ModeSelect 第 852 行、邀请加入 363、Epic 再确认 1691、ApplyModeNo 1913、Debug_* 1801/1851/1889 都一样。）
`0xD62C0` 一带的反序列化在存档作业线程里跑（调用者都在 `0x7C0xxx` 的 `JobSaveData` 代码里），**不要在那里 hook**；脚本调 `UnlockDownloadContents` 前已经 `WaitSaveLoad()`，
此刻没有存/读作业在跑，GS 只归脚本线程。

**推荐 hook `0xDC550`（`void __fastcall(uint8_t* gs)`），在调用原函数之前授予**：
- 它就是游戏“读档后补发内容拥有权”的点，读档完成后必经，在本部菜单 / 装备界面建立之前。
- 装备界面 `HUiHQWeaponSelect`（工厂 vtable `0x18060B0`，列表构建 `0x8B4280`）打开时把整块 `GS+0x6E68`（`0xDCE8` 字节）**拷一份快照**（`0x8B499A`），之后只读快照。
  所以必须在界面打开前写；界面开着时改 GS 不会显示。
- 新档路径也经过：`Reset(RESET_FLAG_GAME_STATUS)` → `0xDB920` → `0xDC170` → `call 0xDC550`（`0xDC348`）。hook 内联在调用者自己的写序列里（不管它在哪个线程），不存在竞争。
- **必须在原函数之前写**：`0xDC550` 最后一段（`0xDC7DC..0xDC8C5`）会把“装备着但未拥有”的槽改回 SoldierInit 默认武器；先置拥有，
  存档里已装备的呼叫武器就不会被换掉。`0xDC550` 只清 `acquire==3`（DLC）行的 bit0（`0xDC77F cmp [row+0x1C],3`），我们的行 acquire=0，不受影响。

只有两个入口（`E8`/`E9`/绝对指针全扫过，没有别的引用），都要改：

| 位置 | 指令 | 改法 |
|---|---|---|
| `0xDC348` | `E8 03 02 00 00`（`call 0xDC550`，在 `0xDC170` 内） | 现有 `RedirectCall` 即可 |
| `0x70FF87` | `E9 C4 C5 9C FF`（`jmp 0xDC550`；`0x70FF80: 48 8B 0D 09 29 9A 01` 取 `GS=[0x20B2890]`） | 尾跳转，rel32 改写与 call 完全相同，hook 返回即回到脚本 VM；`src/memory.cpp` 的 `RedirectCall` 目前只认 `0xE8`，需放宽为也认 `0xE9`（或另写 `RedirectJump`） |

`0xDC550` 入口特征：`48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 55 41 54 41 55 41 56 41 57`。

`src/loadout.cpp` 现有的 hook 点（`0x59DE50` 预加载、`0x591410` 建人、`0x59DC90` 联机预加载）都在**任务内**，主菜单/装备界面之前不会跑，不能借用。

**能不能借 acquire=1？** 把表里 col5 改成 1，`0xDC170` 会在新档 `Reset` 时授予（4 星、带 NEW）；但**已有存档读档时 flags 被存档覆盖**，
`0xDC170` 不会再跑，老存档拿不到。改 acquire 只覆盖新档，仍然要上面的 hook；用 hook 方案时 acquire 保持 0 即可。

### 8.4 NEW 标记（bit2）[确认]

装备界面每个条目的状态（`0x8B519A..0x8B51D5`，读快照 flags）：
`(flags & 6) == 4`（bit2=1 且 bit1=0）→ 状态 1，`0x8B84DB` 显示 `WeaponNew` 并播 `flash`；bit1=1 → 状态 2+bit3（bit3 时显示 `WeaponUp`）；否则 bit3 ? 4 : 0。
列表本身只按 bit0 过滤（`0x8B4F6A..0x8B4F7C`）。

bit2 不会一直挂着：脚本 `SetUsedWeapon()`（`0x70FAF0`，每次出击由 `MAINSCRIPT.AS` 第 1038 行调用）先给已装备武器置 bit1，然后
`0xDF600` **清掉全部 0x800 条记录的 bit2**、`0xDF620` 清掉全部 bit3。所以 NEW 只持续到下一次出击。

建议：**只在“本次才首次置拥有”时 `flags |= 4`**，与 `0xDC550`/`0xDC170` 一致——第一次进本部时装备界面里这 12 把带 NEW，出击一次后消失；
之后每次读档 hook 看到 bit0 已置就不再加，不会反复出现 NEW。不想要提示就不写 bit2，没有别的逻辑依赖它
（`ApplyResult` 只用它决定是否给“已拥有又捡到”的武器置 UP 位）。不要写 bit1/bit3。

### 8.5 联机加入房间的检查 [确认]

`0xD92B0` 是 `bool HasContent(GS*, int content)`：在 `GS+0xE0` 的 `std::set<int>`（已拥有内容包号，红黑树节点 `+0x1C` 是键）里查找。
它查的是**内容包号**，既不是武器 id 也不读武器 flags：
- `Lobby_WarnWeaponEquip`（`0x8EC659`）/`ContentSelect_Warning`（`0x91A655` 等）传的是房间/模式的内容号（`[r14+8]`、`[mode+0x74]`）。
- 装备界面（`0x8B5188`）传的是行的 col8（`row+0x28`），不在集合里就给条目置“内容未拥有”位。

12 行由 `tools/call_weapons.py` 从 `eWeapon051` 深拷贝，col8 = 0（与 1328 把本体武器相同）、acquire = 0，
所以置拥有对这条检查**没有影响**，不会被判成 DLC 或报警。联机真正的风险与拥有位无关：
房间里别人没装同样的 WeaponTable 行时，`MissionSync` 发过去的武器行号对他们无效（加行本身的问题）；
按难度的武器等级上限照常生效，等级高于上限的呼叫武器在低难度房间里仍不可选（上限的来源见 [weapon-level-cap-re.md](weapon-level-cap-re.md)；测试场任务包的联机模式没有武器等级上限）。

### 8.6 推荐实现（伪代码）

```cpp
// 只在 0xDC550 的两个入口里调用：表已就绪、没有存/读作业在跑。
constexpr unsigned kUnlockDlc=0xDC550,kUnlockDlcCall=0xDC348,kUnlockDlcJump=0x70FF87;
constexpr unsigned kRowCount=0xE23F0,kGetRow=0xE1CF0;
constexpr std::size_t kCfg=0x130,kTableRef=0x188,kFlags=0xEB50,kStars=0xEB54,kRecord=12;
constexpr std::uint32_t kMaxRecords=0x800;

using UnlockFn=void(__fastcall*)(unsigned char*);
using CountFn=std::uint32_t(__fastcall*)(void*);
using RowFn=void*(__fastcall*)(void*,void*,std::uint32_t);
UnlockFn unlockOrig=nullptr; CountFn rowCount=nullptr; RowFn getRow=nullptr;

void GrantCalls(unsigned char* gs) noexcept {
    if(!Readable(gs,kStars+kMaxRecords*kRecord,true))return;
    void* cfg=gs+kCfg;
    if(!At<void*>(cfg,kTableRef))return;                  // WeaponTable 还没读：什么也不做
    std::uint32_t n=rowCount(cfg);
    if(n>kMaxRecords)n=kMaxRecords;                       // GS 只有 0x800 条记录
    alignas(8) unsigned char row[0x100];
    int granted=0;
    for(std::uint32_t id=0;id<n;++id) {
        getRow(cfg,row,id);
        auto name=At<const wchar_t*>(row,0);
        if(!name || std::wcsncmp(name,L"EDF6VC_CALL_",12)!=0)continue;   // 区分大小写，与 0xE1BA0 一致
        auto& flags=*reinterpret_cast<std::uint32_t*>(gs+kFlags+id*kRecord);
        if(!(flags&1)) {                                  // 首次：与 0xDC550 授予 DLC 武器相同
            flags|=4;                                     // NEW，下次出击 SetUsedWeapon 会清掉
            std::memset(gs+kStars+id*kRecord,0,8);        // 0 星；已拥有的不动星级
            ++granted;
        }
        flags|=1;
    }
    if(cfg.debug)Log("CALLS rows=%u granted=%d",n,granted);
}

void __fastcall UnlockDlcHook(unsigned char* gs) {
    GrantCalls(gs);       // 必须在原函数之前：原函数会把“装备着但未拥有”的槽换回默认武器
    unlockOrig(gs);
}
// 安装：校验 0xDC550 入口特征与 0x70FF80 的 48 8B 0D .. .. .. .. E9；
// RedirectCall(image+0xDC348,image+0xDC550,hook)；0x70FF87 的 E9 同样改 rel32（RedirectCall 需接受 0xE9）。
```

只处理固定 12 个名字也可以逐个调 `0xE1BA0(cfg,L"EDF6VC_CALL_...")`，返回 -1 就跳过；前缀扫描的好处是以后加行不用改插件。
扫 1.6k 行只在每次选模式/读档时跑一次，开销可忽略。

注意（Never break userspace）：
- 拥有位会随下一次自动存档写进存档。插件卸载后这些武器仍是已拥有（与捡到的一样），无害；但**删掉这 12 行**时，
  存档里仍装备着它们会在主菜单崩溃（行号越界，见 `tools/call_weapons.py` 头注释），而 `0xDC550` 的“未拥有就换默认”保护**只看 bit0、不看行号是否越界**，
  拥有位反而让它跳过替换——卸载流程必须先确认没装备（`uninstall --unequipped`）。以后别的 mod 若在同一行号追加新行，会继承这些记录的拥有位。
- 成就计数 `WeaponCount`/`WeaponGetRatio` 会把这 12 把算进去（8.2）。

### 8.6.1 移植武器全给（ini `PortedWeaponsUnlocked`，2026-10-17）

同一个钩子（`src/airstrike.cpp` `UnlockDlcHook`，`0xDC550` 的两个入口）里，ini 开着时把名字以 `EDF6VC_E5_` / `EDF6VC_E41_` 开头的行（`tools/ported_weapons.py` 的 4 个登记表，装全 432 行；占位行是 `EDF6VC_RETIRED_*`，不算）按 8.2 的 DLC 授予方式置拥有：首次 `flags |= 4`、星级 0，之后只 `flags |= 1`。只置位不清位，EDF6 原有的行不碰。
武器记录在 main 块（`MAIN.GST`），所有模式共用，所以拥有位是全局的：在 EDF6 本篇的装备界面也能选这些武器；关掉 ini 不收回（收回会让存档里装备着它们的兵种在主菜单闪退）。读档时生效（主菜单进入模式），不是热改即时生效。

### 8.7 本节地址表

| RVA | 是什么 |
|---|---|
| `0xE23F0` | `RowCount(cfg)` |
| `0xE1BA0` | `FindRow(cfg, const wchar_t*)`，找不到 -1，区分大小写 |
| `0xE1CF0` | `GetRow(cfg, Row*, id)`，不查上界，返回 out |
| `0xE2AD0` | 读模式 CONFIG，写 `cfg+0x188`（WeaponTable 就绪点） |
| `0xDB580` | `GameStatus::Reset(flags)`（脚本 `Reset(int)`），bit 8 → `0xDB920` |
| `0xDB920` | 新档：模板 `0xDEDA0` + `0xDC170` + `0xDF1B0` |
| `0xDC170` | 初始装备 + acquire=1 授予，末尾调 `0xDC550` |
| `0xDC550` | `UnlockDownloadContents()` 实现：授予已装 DLC 武器、收回未装 DLC 的、未拥有的已装备武器换默认 |
| `0x70FF80` | 脚本 thunk `UnlockDownloadContents` → `jmp 0xDC550`（`0x70FF87`） |
| `0x70FAF0` | `SetUsedWeapon()`：置 bit1，再 `0xDF600` 清全部 bit2、`0xDF620` 清全部 bit3 |
| `0x2C76D0` | `ApplyResult` 的拾取结算（授予 + 升星 + UP 位） |
| `0xD7930` | 把全部星级夹到各武器上限 |
| `0xD8A90` | 按星级算武器属性（UI/造武器共用） |
| `0xD87F0 / 0xD89A0` | 已拥有数 / 已拥有比例（不计 DLC） |
| `0xDC9E0` | `UpdateAchievementCounter`：上报 `WeaponCount`、`WeaponGetRatio` |
| `0xD92B0` | `HasContent(GS, content)`：查 `GS+0xE0` 内容包集合 |
| `0x8B4280` | `HUiHQWeaponSelect` 列表构建：拷 GS 快照、只列 bit0、算 NEW/UP 状态 |
| `0xDF130 / 0xDF720 / 0xDF6C0` | 清全部 flags / unlock_weapon_one 单步 / unlock_weapon_index |

### 8.8 武器记录超过 2048（`src/weapon_records*`，2026-10-24，静态 H / **未实机**）

问题：记录只有 `0x800` 条（8.1），而 `0xDC170`/`0xDC550`/`0xD7930`/`0xDC9E0`/`unlock_weapon` 等按 `RowCount` 循环，`ApplyResult`/`SetUsedWeapon`/造武器/MissionSync 按行号直接索引，全都不查上界：表超过 `0x800` 行就写进 `GS+0x14B50` 之后的成员。安装器因此一直拒绝超过 `0x800` 行的表。

做法（移植并改写 MIT 插件 EDF6 WeaponLimit v1.0 的“整表搬家”，许可见 `third_party/EDF6WeaponLimit/LICENSE`）：

- **搬家**：记录整体搬到 `GS+0x150A8`（对象原长 `0x150A0` 之后第一个 12 的倍数；折叠形式 `(id+K)*12` 要求偏移能被 12 整除），容量 `wrec::kSlots = 0x2000`。`src/weapon_records_sites.inc` 是 100 条**整条指令**（逐条带全部字节，安装前全部核对、全部写或全部回滚）：GS 基址 `0xEB50/0xEB54/0xEB44`、块基址 `0x7CE8/0x7CEC/0x7CF4`、折叠常量 `0x139C`(7)/`0xA69`(10)、辅助函数的条数 `0x800/0x7FF`(9)、GS 单例的 12 处 `mov ecx,0x150A0`（分配）。`tests/weapon_records_native_audit.py` 对整个 `.text` 线性反汇编，确认除清单与 11 条已知无关 / 另行处理的指令外没有别的指令用这些偏移。比参考插件多出：`0xAECFB`（`[rcx+rax+0xEB44]`，循环指针落后一条）、`0x8DAD92`（无 .pdata 的叶函数）。
- **不改 `0xDEDA0`**（块初始化）：它也初始化栈上模板（`0xDB920`）、状态记录与选武器界面的快照。GS 构造里那一次调用（`0xD6468`）改调到 `BlockInitHook`：原函数后把搬家后的整表清零。
- **两份表的同步**：存档块 `GS+0x6E68`（MAIN.GST）里的旧表保留为 0..0x7FF 行的存档副本。
  - 块被拷出之前（旧表 ← 新表 0..0x7FF）：四个状态记录构造的 memcpy `0x70AF25/0x70B079/0x70B61C/0x70B79C`（并按记录数据指针记下 0x800 以后的行）、MAIN.GST 存档请求 `0x7C2F66 → 0x7BCD40`（第 6 个参数是块；按旧表的 FNV-1a 哈希记下 0x800 以后的行，`0x7BCE7C` 的 outfit41 钩子只改颜色块，不影响哈希）。
  - 块被拷入之后（新表 0..0x7FF ← 旧表）：三个记录恢复 `0x70B23A/0x70B421/0x70B956`（0x800 以后的行取该记录当时记下的；找不到就不动并记日志）、新档模板 `0xDB96D`（0x800 以后清零）、读档请求完成时的拷贝 `0x7BE970`（尾跳 `0x7BE99D jmp memcpy([req+0x90], [[req+0xB0]+8], [req+0x98])`；目标是 GS 块且长度 `0xDCE8` 时，0x800 以后的行读 sidecar）。读档作业 `0x7C1670` 自己的 `0x7C1AD1` 只把解码结果拷进**作业自己的结果缓冲**（`[[job+0xB0]+8]`，刚 resize 过），不是 GS 块；插件在这里按缓冲指针记下读的文件路径（存档线程，`ReadOpenHook` 记的路径），完成拷贝时按源指针取回（`weapon_records_logic.h PickLoad`）。
  - 选武器界面（`0x8B4280`，构造函数）：快照拷贝 `0x8B49B1` 改调到 `UiSnapHook`，把新表（来源不是 GS 块时取来源旧表、其余清零）拷进插件的 `uiTable`；快照里读表的只有 `0x8B4F70`（只列 bit0）与 `0x8B51A0`（NEW/UP 状态）两条，各改成 `jmp` 到读 `uiTable` 的小段代码。CFG 核过：两处只能经过 `0x8B49B1` 到达。写回 `0x8BD7FE` 是 `memcpy(目标 ?: GS+0x6E68, 界面+0x800, 0xDCE8)`：整个存档块（含旧表）从快照写回（2026-10-24 反汇编核对，此前这里误写成「只写回旧表」）。它不碰新表；快照里的表只有上面两条读、没有写，块里的旧表此后在每次往外拷块前都会由 `MirrorToBlock` 从新表重写，所以不需要钩。参考插件的“扩大拷贝 + 平移 265 处成员”因此不需要。
- **sidecar** `MAIN.GST.edf6vc`（与 MAIN.GST 同目录，路径就是游戏自己的：`0x7B90CD`（读）/`0x7B9C28`（写）两处 `call [CreateFileW]` 改为直呼插件包装、按线程记下路径）：
  - 写：存档作业 `0x7C228B → 0x7B9990`，路径是 `…\MAIN.GST`。`0x7B9990` 把 desc 的各段依次拼接写盘（循环 `0x7B9CB0..0x7B9E0E`：`desc+8` 指向 `{data, size}` 各 16 字节的段数组，`desc+0x18` 是段数，2026-10-24 反汇编核对）；取唯一一段长 `0xDCE8` 的作为存档块，找不到或不唯一就记日志、不写 sidecar（不再静默）。按块里旧表的哈希找存档请求时记下的行，取**最新**一条（`weapon_records_logic.h PickSave`），同哈希更早的几条删掉，最新这条留给它自己的写盘。2026-10-25 审查改：原来取最早一条，但存档作业在写盘前出错会直接跳到 `0x7C2318`（`0x7C212F jne`，不调 `0x7B9990`），那条请求永远不被消掉；之后表的 0..0x7FF 行不变（只在 0x800 以后拿到新武器）时，每次存档都拿到上一次请求的行，一直落后一次。哈希相同即 0..0x7FF 行相同，取最新只会让排在前面的那次写盘带上更新的 0x800 以后的行，最后一次写盘总是自己的。desc 的存档块段就是作业的 `+0x90/+0x98`（`0x7C225F..0x7C227B`），以后若要按作业精确配对可从这里入手（需与 outfit41 在 `0x7BCE7C` 的钩子协调）。原子写（`.tmp` + `MoveFileExW`）；0x800 以后全空就删掉 sidecar。
  - 读：见上 `0x7BE970`（路径来自 `0x7C1AD1` 时记下的那次读），整个文件读入；没有文件 = 没有 0x800 以后的行。文件坏了、读不全、或来自保留更多行的版本：改名为 `MAIN.GST.edf6vc.unread` 留底（后者本版能放下的行照常拥有），再按常规存档；改名也失败、或文件在但打不开（被扫描器占着等）：本会话 **hold**——之后的存档既不删也不覆盖它（否则这些行就永久丢了），直到下一次读档或新游戏。读档来源不是 `…\MAIN.GST`（同长度的其他文件）时 0x800 以后的行清空，同样 hold：不能拿它去删 MAIN.GST 的 sidecar。
  - 删：`0x7B69F1`/`0x7B7FEB` 两处 `call [DeleteFileW]`：删的是 `…\MAIN.GST` 时一并删 sidecar。
  - 格式：`"EDF6VCWR"`、版本 1、首行 `0x800`、行数、FNV-1a-32、行×12 字节（`weapon_records_logic.h`）。
- **插件自己的写入**：`airstrike.cpp GrantCalls`、`loadout.cpp` 改走 `WeaponRecord(gs,id)` / `WeaponRecordCapacity()`；`GrantCalls` 发现 `RowCount` 超过容量时日志 + 提示一次（`WeaponRecordsCheckRows`）。
- **安装条件**（任一不满足就 `WEAPONREC REFUSED`，什么都不改，记录仍是原生 0x800 条）：`edf6_weaponlimit.dll` 未加载；GS 尚未分配（`[EDF+0x20B2890]` 为空，EML6_Load 时）；100 条指令、两处界面读取、四处导入调用字节全部吻合；14 处被改调的 call / 尾跳（`0x7BE99D` 是 E9）仍指向原函数。包装函数在 `active` 置位前都是原样直通。
- **2026-10-25 实机：#246 的搬家从未装上（启动即崩）**。分享包 main `471bfc5` 第一次在本机启动：`WEAPONREC REFUSED: writing the code failed at the weapon select screen; everything put back` → `WEAPONREC the weapon table has 2060 rows, the game status holds 2048 records` → 标题阶段 `CRASH ... C0000005 at EDF.dll+0xCDAE6`（`mov r10,[rax+8]`，`rcx = GS+0x14B50`：正是第 0x800 条记录的位置 `0xEB50+0x800*12`，原生紧跟记录表的成员，被游戏写第 0x800 行以后的记录写坏）。根因：`0x8B4F70`（武器选择界面读快照表 `movzx eax,[rbx+rcx*4+0x7CE8]`）同时在常量清单里和界面跳转里；常量循环先把它改成 `0xE240`，界面跳转的 `PatchCode` 再核对原字节就失败，于是整份搬家回滚，而安装器已按 0x2000 的容量写了 2060 行。这条读的是界面自己 `0xDCE8` 字节的快照，本来就不该改常量（改了会读出快照外），由界面跳转处理。修：清单删掉这一行（100 条），`weapon_records_logic.h` 汇总所有被改写的调用 / 读取（`kOtherPatches`），`static_assert(PatchesApart())` 与 `weapon_records_test`、`weapon_records_native_audit.py` 都核对任何两处补丁不共用字节。
- **2026-10-26 玩家反馈「装了以后除了模组武器，原版武器全没了」（`docs/feedback/feedback-2026-10-26-weapon-loss.md`）：读档从来没有同步到搬家后的表**。原实现以为 `0x7C1AD1` 是读档拷进 GS 块的那一次，实际它拷进作业自己的堆缓冲（`0x7C1670` 开头新建 0x30 字节的缓冲对象放在 `job+0xB0`，`0x578C0` 是它的 resize），真正拷进 GS 块的是请求完成函数 `0x7BE970` 的尾跳 memcpy，长度取自请求（`0x7BD7A6/0x7BD7AD` 存目标块与 `0xDCE8`，`0x7C05F6` 发起 MAIN.GST 请求时目标是 `GS+0x6E68`），所以「所有长度为立即数 `0xDCE8` 的 memcpy」的清单漏了它。后果：`LoadCopyHook` 的 `LiveBlock` 判断永远不成立（作者本机日志 10-25 起所有装上搬家的会话里一行 `WEAPONREC load` 都没有，只有 `WEAPONREC save`），读档只写进块里的旧表，游戏继续用搬家后的表——构造时清零，于是 EDF6 自己的武器全部显示为未拥有，只剩插件补给的呼叫武器 / 移植武器（`GrantCalls`）和游戏补给的 DLC 武器；接下来的存档 `MirrorToBlock` 把这张残表写回 MAIN.GST，原版武器的拥有记录与星级就永久丢了（作者本机开着 `AllWeaponsUnlocked`，每次读档都把 2080 行重新给满，掩盖了这个问题：日志里每次都是「2080 records changed」）。修：`0x7BE99D` 的尾跳改到 `ResultCopyHook`（`RedirectCall` 支持 E9），拷完后 `ReadFromBlock` 并按来源缓冲找回路径读 sidecar；找不到对应的读档就清空 0x800 以后的行、本会话 hold（不写 sidecar）并记日志。`tests/weapon_records_native_audit.py` 核对完成函数整段字节、尾跳目标与请求构造的两处字段，`weapon_records_test` 核对尾跳在改写清单里与 `PickLoad`。已经被这个版本存过档的存档无法由插件恢复（MAIN.GST 里的旧表已被覆盖），只能用游戏 `SAVE_DATA\<id>\BACKUP\saveslotNN_<时间>` 里装这个版本之前的备份。
- **联机**：房间检查查的是内容号（8.5），成员记录的武器是 int32 行号、星级随记录按值发送（`0x78E9A0` 读的是新表，已在清单里），远端玩家建人用记录里的星级（`0x5A4374`），不读本机表。所以搬家不改协议；房间里各人武器表一致这个老要求不变。
- 安装器：`tools/call_weapons.py SAVE_WEAPONS = 0x2000`（与 `kSlots` 一致，selftest `weapon_table_fits_the_save` 校验两者相等）。
  只有插件的搬家装得上时才用这个上限（`record_room`：游戏目录的 EDF.dll 是 `0x678CCB46`、`Mods/Plugins` 里没有 `edf6_weaponlimit.dll`），否则上限是原生的 `0x800`，超过就拒绝安装、一个字节都不写：搬家不生效时，每多一行游戏就越界写一条记录（GS+0x14B50 起是击杀计数的 map）。
  卸载插件时表也必须回到 `0x800` 以内（`past_room`）：0x800 以后的行（都是我们的，在表尾）一律删除，删前要求玩家在每个存档里卸下这些武器；0x800 以后有别的 mod 的行就拒绝卸载；「只删插件」和「跳过武器表」在表超过 `0x800` 时都拒绝。
  仍然防不住的：装好以后 Steam 更新换了 EDF.dll（插件整个拒绝运行），或之后再装上 `edf6_weaponlimit.dll`。这两种情况下游戏照样越界写，插件只能在它还在运行时记日志并提示一次。

未实机 / 未解决：读档、存档、删档、新档、状态记录恢复、选武器界面都只做了静态核对与离线测试；`0x7B77C0`（另一个 CreateFileW+WriteFile，推测是 BACKUP 目录的备份）不带 sidecar，从游戏备份恢复的存档 0x800 以后的行会是 sidecar 里较新的状态或没有；`0x7C3080`/`0x7C36B0` 两个按参数算长度的存档调用是否也写 GS 主块未核（若是，它们的 0x800 以后的行不会进 sidecar：WriteHook 找不到对应请求时只记日志、不改 sidecar）；`0x70AF00`/`0x70B1C0`/`0x70B3A0`/`0x70B8F0` 这组状态记录的脚本名字没查（语义按拷贝方向处理）。
