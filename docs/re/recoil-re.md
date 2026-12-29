# 载具开炮的车体后坐力：为什么 NPC 坦克没有（静态逆向 + 数据核对）

EDF.dll TimeDateStamp `0x678CCB46`，地址全部是 RVA。纯静态分析（`tools/edfre.py` + capstone、Root.cpk 只读解析），**没有起游戏**。
置信度：**H** = 指令 / 数据直接可见；**M** = 证据一致的强推断；**L** = 需要实机核对。

用户报告（2026-10-06）：「泰坦主炮是有后坐力的，但是 NPC 的版本去掉了。还有部分坦克也被去掉了。」

## 1. 结论

- **原版就这样，不是插件引入的回归。** 后坐力不在武器里、也不在开火的人身上，而在载具设定的每个炮位里；原版 `OBJECT/*_AI.SGO`
  （NPC 驾驶）与部分 `*_MISSION.SGO`（关卡里可上车的）把这一项的「后推」写成 0。插件没有改过这些值，也没有代码把后坐力抵消掉。(H)
- 引擎里开火加后坐力的路径**不区分谁在开**（玩家 / NPC / 炮手座），只看「这一帧这门炮开火了」和炮位里的参数。(H)
- 修法（`autoturret/tools/npc_recoil.py`，由 `autoturret/tools/build.py install` 写进 `Mods/OBJECT/`）：同一条规则用于所有车——
  关卡文件里每个炮位的后坐力取**玩家呼叫版同一门炮**的值。

## 2. 数据：炮位的后坐力参数

载具设定（呼叫 SGO 的 `Ammo_CustomParameter` 里的 `vehicle_setup`、OBJECT SGO 的 `mission_setup`）的每个炮位是
`[武器 SGO, 后坐力, 炮塔参数, ...]`。后坐力有两种写法 (H，Root.cpk)：

- `[推, 摆]`：默认类型 `BodyRecoil`（`0x5FA5FC` 不带名字时取表 `0x1F6CF20` 的第一项 `L"BodyRecoil"`）；
- `['BodyRecoil', [推, 摆]]` / `['AimRecoil', [a, b]]`：带名字（艾普瑟隆移动电磁炮 403 的主炮 / 机枪）。

解析：`SetWeaponObject 0x633330` 在 `0x633577` 调 `0x5FA4B0`，按名字在 `{BodyRecoil, AimRecoil}` 里找类型，
`BodyRecoil` 的参数块（vtable `0x17D8A20`，解析 `0x5FA310`）`+8` = 第一个数（推），`+0xC` = 第二个数（摆）。
结果 `{类型, 参数}` 存进 holder（`veh+0x638` 数组，每个 0x48 字节）的 `+0x20`（`0x633858 → 0x5F9DF0`）。(H)

## 3. 引擎：开火时怎么加

| 步骤 | 地址 | 内容 | 置信 |
|---|---|---|---|
| 读 `FireRecoil` | `0x68CF34` | 武器 SGO 的 `FireRecoil` → `weapon+0x37C` | H |
| 开火 | `0x6982A5` / `0x6982B7` | `weapon+0xBD4 = 1`（本帧开过火），`weapon+0xBD8 = weapon+0x37C`（`0x693A42` 每帧乘 0.9 衰减） | H |
| 逐炮位 | VehicleBase slot 5 `0x630250`，`0x630471` | 遍历 `veh+0x638`（个数 `veh+0x648`）的 holder，武器 `+0xBD4 == 1` 就调本类 slot 48（`vtbl+0x180`）。**没有座位 / 乘员 / 网络判断** | H |
| 各类 slot 48 | 402 `0x5FD9F0`、403 `0x5FED60`、404 `0x5FFEE0`、503 `0x617B80`、505 `0x61AEA0`、601 `0x620960`、603 `0x621700`、Car（格雷普 401）`0x65A740` | 载具死了（`veh+0x2E8`）就跳过；否则取 holder `+0x20` 的 BodyRecoil 参数，调 `0x5F9FB0`（403 下标非 0 的挂点、511、410 取 AimRecoil 走 `0x5F9F10` 抖准星，见 §3.1） | H |
| 加到车体 | `0x5F9FB0(参数, 车体刚体 veh+0x1698, FireRecoil, 炮的矩阵 weapon+0xB0)` | 线速度 += −FireRecoil × 推 × 60 × 0.7 × 矩阵第 3 行（炮管方向）；角速度 += −FireRecoil × 摆 × 0.3 × 矩阵第 1 行。读写函数与 `src/physics.cpp` 的 `kGetLinVel 0x11B1300` / `kSetLinVel 0x11B18F0` / `kGetAngVel 0x11B1060` / `kSetAngVel 0x11B1760` 相同 | 公式 H；「第 3 行 = 炮管方向、第 1 行 = 横轴」M |

所以「推」= 车体被往后推，「摆」= 车体前后晃。`FireRecoil` 在 NPC 用的 AI 炮和玩家炮里相同（泰坦主炮都是 0.8），不是差异来源。(H)

### 3.1 各类 slot 48 按挂点下标要哪种记录（2026-11-08，测试站 #12）

`0x5FA150(holder+0x20, variant)`：记录的类型等于所要的 variant 才返回参数块（`holder+0x30`），否则返回 null；下列调用方都不判空。
「下标」是挂点在 `veh+0x638` 里的位置（`0x62DB10`），不是座位号。逐个反汇编（H）：

| 类 | slot 48 | 下标 0 | 下标 i ≠ 0（有座位 i） | 下标超出座位数 |
|---|---|---|---|---|
| 402 / 404 / 503 / 505 / 601 / 603 / Car（401、60X 卡车、607） | `0x5FD9F0` / `0x5FFEE0` / `0x617B80` / `0x61AEA0` / `0x620960` / `0x621700` / `0x65A740` | BodyRecoil | BodyRecoil | BodyRecoil（不读下标、不读座位） |
| 403 | `0x5FED60` | BodyRecoil → `0x5F9FB0` 推车体 | AimRecoil（`0x5FEE40 mov edx,1`）→ `0x5F9F10` 加到座位 i 的 `+0xE0` 块（`[veh+0x608] + i*0x340`） | 无安全记录：BodyRecoil 读 `[0+0xC]` 崩溃，AimRecoil 写到座位数组之外 |
| 409、506 / 602 | `0x62EA10`（VehicleBase 部分本身） | 不读 | 不读 | 不读 |
| （511 `0x61F370`、410 `0x64D9C0`，插件不造额外挂点） | | AimRecoil，座位 下标+1；410 限下标 ≤ 1 | | |

403 的 AGM-114（`tools/make_stock_stores.py` 追加的第 4 个挂点，下标 3，座位 0）正落在最后一列：插件 `src/storerecoil.cpp` 串接 403 的 slot 48，
下标超出座位数的挂点改跑 `0x5FFEE0`（只用 VehicleBase 字段，与 403 下标 0 分支同样的步骤），按它自己的 BodyRecoil 推车体。
生成侧的同一张表：`make_stock_stores.SLOT48_RECOIL` / `SLOT48_ROUTED`；真实 DLL 上的执行验证：`tests/stock_store_recoil_native_audit.py`。

## 4. 原版数据对照（Root.cpk）

| 载具 | 玩家呼叫（每种呼叫一致） | 原版关卡文件 | 差别 |
|---|---|---|---|
| 泰坦 404 主炮 | `EWEAPON420`（Ｂ６５１泰坦）等 `[1, 3]` | `VEHICLE404_BIGTANK_AI`（NPC）`[0, 2]` | NPC **没有后推** |
| 泰坦 404 副炮 | `[0.05, 0.5]` | `VEHICLE404_BIGTANK`（关卡可上车版）`[0.5, 1.5]`；NPC 版原版没装副炮，`titan_ai.py` 从前者复制 | 关卡版副炮是玩家版的 10 / 3 倍 |
| 艾普瑟隆移动电磁炮 403 | `AWEAPON347` 等 `BodyRecoil [0.1, 0.05]` | `VEHICLE403_TANK_AI` `[0, 0.05]` | NPC 没有后推；`_MISSION` 与玩家一致 |
| 布莱克战车 505 主炮 | `EWEAPON418` / `EVEHICLE_TANK01` `[0.1, 1]` | `V505_TANK_AI`、`V505_TANK_MISSION` `[0, 2]` | NPC 与关卡可上车版都没有后推（摆是 2 倍） |
| 霸里亚斯 601 主炮 | `AWEAPON351` 等 `[0.25, 0.5]` | `V601_TANK_AI` `[0, 2]` | NPC 没有后推 |
| 尼库林格移动飞弹 402 | `EWEAPON401` 等 `[0.025, 0.1]` | `VEHICLE402_ROCKET_AI` `[0, 0]` | NPC 完全没有 |
| 奔驰装甲机车 503 / 613（含 OMEGA、6 号） | 每种呼叫 `BodyRecoil [0, 0]` | `V503_BIKE`、`_EDF6BENEFITS`、`_OMEGAZ`、`V613_BIKE` 的机枪 `[0.02, 0.02]` | 关卡版反而比玩家版多一点 |
| 克卜勒 603、巴尔加 605、607 / 610 / 611 卡车 | 603：`[0, 0.01]` 两边相同；605 / 607 / 610 / 611 没有玩家呼叫版 | — | 不受影响 / 无可对照 |

`python autoturret/tools/npc_recoil.py audit` 重新扫一遍：所有带 `mission_setup` 的原版 OBJECT 文件逐炮位对照所有呼叫，列出不一致的，
并核对 `PLAYER_CALL` 表覆盖了它们、表里的呼叫对每门炮给的是唯一值。

## 5. 修法

`npc_recoil.py`：`PLAYER_CALL` 把每个不一致的关卡文件对到该车第一档的玩家呼叫；`build()` 逐炮位把后坐力换成呼叫里同一槽的值，
文件格式（旧 SGO / DSGO）和其余内容不动。「同一门炮」是核出来的：炮位的武器本身、去掉 `_ai` 的名字（原版 AI 炮的命名）、
或这个文件自己的 `vehicle_setup` 在同一槽放的玩家炮，必须有一个等于呼叫在该槽的炮，否则拒绝生成。NPC 泰坦先由 `titan_ai.py` 装副炮，
再走同一条规则（所以它的副炮也是玩家值 `[0.05, 0.5]`，而不是关卡版的 `[0.5, 1.5]`）。

### 5.1 测试场生成的载具（`testrange/gen.py`）

测试场把呼叫型载具 SGO 的 `vehicle_setup` 改名成 `mission_setup`（`pylib/vcobjects.py` `as_mission_sgo`）来放置，后坐力因此来自 OBJECT 文件
自己的 `vehicle_setup`，而玩家拿到的是呼叫里的那一份，两者并不相同。`gen.vehicle_sgo` 现在对生成的地面载具 / 直升机走同一条规则
（通用代码在 `pylib/recoil.py`）：原版派生的按 `gen.PLAYER_CALLS` 找呼叫，我们自己的车（喀秋莎、自行榴弹炮、钻头战车、边三轮）
按 `tools/call_weapons.py` 生成的那份呼叫。改动（`audit` 的测试场部分逐炮位核对，现在全部一致）：

| 测试场载具 | 原来 | 现在（玩家呼叫） |
|---|---|---|
| 武装装甲车格雷普 401（`edf6tr_vehicle401_striker_mission`） | `[0.3, 5.5]`（OBJECT `VEHICLE401_STRIKER` 的 `vehicle_setup`） | `[0.01, 0.1]`（`EVEHICLE_STRIKER01`） |
| 喀秋莎 | `[0, 0]` | `[0.025, 0.1]`（它的呼叫取自尼库林格的请求） |
| 钻头战车 | `[0, 2]` | `[0.1, 1]`（取自布莱克战车的请求） |
| 边三轮的两挺机枪 | `BodyRecoil [0.02, 0.02]` | `[0, 0]` |
| 风神 506、风神 6 号、赫隆 602 | `[0.0001, 0.1]` / 导弹 `[0.01, 0.1]` | `[0, 0]`（506 / 602 类没有 slot 48 后坐力，实际无感） |
| 狂暴直升机 410 | `AimRecoil [0.000436, 0.001047]` | `[0, 0]`（410 走 `0x5F9F10` 抖准星，现在与玩家版一样不抖） |

自行榴弹炮、409 Nereid、502 Depth Crawler 原本就一致（502 的炮位没有后坐力项）。

## 6. 联机

- 后坐力是**开火那台机器**在本地加到车体刚体速度上的（§3，slot 5 / slot 48 都不看网络）。(H)
- 载具位姿由**座位 0 乘员所在的机器**（权威）发出（位置 + 四元数，不发速度），其他机器每帧把刚体软拉向收到的位姿
  （`docs/re/online-re.md` §3、§4）。所以后坐力造成的位移在权威机器上由物理算出来，再随位姿复制到各端；非权威端即使本地也加了后坐力，
  也会被拉回权威的位姿。(H 结构 / M 端到端)
- 这次只改数据，不改这条链路；前提是各台机器装同一版本的 mod（`Mods/OBJECT` 里这几个文件相同），和插件其它关卡文件的要求一样。
- 原版行为（另见 PR #61 `fix/gunner-recoil-sync`、`docs/re/online-re.md` §10，已逆向确认）：远端玩家坐炮手座开副炮时，后坐力只在他自己的机器上加，权威机器收到射击计数但不重放开火（`0x690420` 在操作者是别的机器时跳过），车体没有这一下（玩家泰坦也一样）；
  NPC 驾驶员（RideAi 的 `DummyVehicleRider`）不注册网络身份，见 `docs/re/online-re.md` §3.4 的隐患。(M)

## 7. 待实机核对

- NPC 泰坦 / 艾普瑟隆 / 布莱克战车 / 霸里亚斯 / 尼库林格开火时车体后推、前后晃的幅度与玩家开同一辆车一致（L）。
- 关卡里可上车的泰坦（`VEHICLE404_BIGTANK`）副炮的晃动比以前小（玩家呼叫版的值），布莱克战车 `_MISSION` 版主炮有了后推（L）。
