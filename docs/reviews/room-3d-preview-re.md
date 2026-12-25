# 房间 / HQ 3D 预览：UiHQ_3DModelView 加载链（静态逆向，2026-10-12）

EDF.dll TimeDateStamp 0x678CCB46，地址为 RVA。全部静态分析，**未实测**。置信度 H（反汇编 / 数据直接证实）/ M（推断）/ L（猜测）。

## 0. 结论

- `HUiHQ3DModel` 构造 0x8782C0 按本机玩家数（GS+0x14FF4）各建一个视图（new 0x450，构造 0x938760）；房间与单人 HQ 只有 index 0。H
- 控制全走 UI 广播 `0x119D1B0(System*, id, payload*)`，System = `0x881FE0()`（`[EDF+0x20B2960]-0x88`），调各对象 vtable 槽 3 OnMessage；视图的是 0x93B320。H

## 1. 视图加载什么

OnMessage 0x93B320 跳转表：

| id | payload | 作用 | 置信 |
|---|---|---|---|
| 3 | `{player, class, outfit}` | 整体重建：view+0x318 填 Desc，异步建模 → 0x93F910 | H |
| 4 | `{player, slot, weaponId, ?}` | 换某槽武器 → 0x940100 | H |
| 5 | `{player, class, outfit, ch, float4 rgba}` | 实时改色；仅当 class/outfit == 当前显示（view+0x180/+0x178）；写 view+0x33C+ch*16 与 view+0x158+ch*16 | H |
| 6 | `{u8, player, outfit}` | outfit 变才重建，否则从 GS 重读颜色；view+0x310≠0 时忽略 | H |
| 7 | `{0}` / `{1, player}` | view+0x304（缩放 / 镜头状态） | M |
| 8 / 9 | 无 | view+0x310 加一 / 减一（锁 msg 6） | H |
| 10 | `{0..3}` | view+0x3EC；1 时 Draw 跳过 | M |

- 模型路径 `0xE3420(GS+0x130, class, outfit)` = CONFIG.SGO `SoldierInit[class][5][1][outfit]`，如 `APP:/MENUOBJECT/P505_RANGER.SGO`。H
- 颜色：`GS + player*0x3E60 + (outfit+class*4)*0x188`，下标 +0x7070，第二色 +0xC4；色值表 +0x6FB0 float4。H
- 武器：`GS+0x6E98+class*0x18+i*4`，数量 `0xE3680`（4/4/5/6）。H

Desc（0x70，view+0x318 为玩家本人那份；异步 lambda 中是拷贝）：+0 wstring 路径；+0x20 兵种号（3 = Fencer 双持）；+0x24 / +0x34 color0 / color1 float4；+0x44 outfit；+0x48 武器数；+0x4C class；+0x50 选中槽；+0x54 武器 int[6]。

触发：HQ `0x8BDE80(player, class, outfit)` 发 msg 3（0x8AD970 = 显示玩家本人：class = GS+0x6E90，outfit = `0xD8700(GS, player)`；0x881F40 发 9 → 3 → 8）；改色界面发 msg 5（0x882070 / 0x8820E0 / 0x87D973）；房间 0x8FDFE0 每帧比较 GS outfit 与缓存 +0xAC4，不同才发 msg 6（0x8FE1F5）。H

异步链：`0x7B5660` 投递作业队列 `[0x20B29B0]` → 工作线程 `0x93F910(ModelSlot*, Desc*)`（ModelSlot = Async+0x28，Async 指针在 view+0xD0）→ 按路径 FNV 缓存 `Resource_Charactor`，加载 0x93AA00 → `0x84E80(0x20B28D0, path)`（按需加载，MENUOBJECT 不在资源组预载）→ 颜色抄到槽 +0x78/+0x88，0x940100 挂武器，Async+0x9C=1。每帧 0x93CE30：就绪时槽 → view+0xE0，再 +0xE0 → 显示槽 +0x1A0。H/M

## 2. 颜色

Draw 0x93C370 每帧对 i=0,1 读菜单 SGO `change_color[i]`，`0x6C3160(model, sel, name, &rgb)`，RGB 取 view+0x218+i*16，alpha 固定 1.0。任意 RGB 可行；实时改色发 msg 5 或写 view+0x158/+0x168。H

## 3. 任意 SGO

渲染器只认菜单 SGO（`animation_model` 菜单 CAS、`change_color`、`random_animation`、`soldier_weapon_slot`）。

> 2026-11-24 起改为**统一模型文件**（`docs/re/unified-model-re.md`）：每个支援兵种 / 机体只有一个文件，战斗键原样、另加菜单键，菜单读 `menu_animation_model`（0x93AD30 的钩子）。下面几条是当时的背景，单独的菜单 SGO 已删除。

- N601_* / EDF6VC_NPC_* 是 DSGO（`soldier_color`），不能直接用。M
- 翼人 / 重装 NPC 身体就是玩家模型 p606/p607：用原版 `MENUOBJECT/P606_WINGDIVER.SGO` / `P607_FENCER.SGO`。H
- 游骑兵 NPC 身体是 `n601_common_ranger`：复制 `MENUOBJECT/P505_RANGER.SGO`，只改 `animation_model[0]` 为 n601 的 mrab/mdb（同 EDF6ArmySoldier 骨架）。M
- 游骑兵队长只给 head（AF 队长 head+body）上色：可再生成按网格名写 `change_color` 的版本。

## 4. 方案 A（采用）：临时换单例显示内容

1. Hook 0x93F910：`slot-0x28 == armedAsync` 时改写 Desc 拷贝（路径、+0x20/+0x4C 兵种、两色、+0x44 哨兵 outfit、武器数、+0x50=0、武器）再调原函数。工作线程执行，override 加锁。
2. Hook OnMessage 0x93B320（或 vtable 槽 0x180FA78）记录 index 0 的 view，`armedAsync = view+0xD0`。
3. 打开 / 切换：设 override，主线程调 `0x8BDE80(0, cls, outfit)`；改色发 msg 5。打开时发 msg 8 锁住房间的 msg 6。
4. 关闭：解除 override，调 `0x8BDE80(0, GS+0x6E90, 0xD8700(GS,0))`，发 msg 9，恢复 view+0x3EC。

存档零写入（msg 3/5/6 只读 GS）。方案 B（第二个视图实例）不采用：构造时读 GS 第 index 槽（单人 slot 1 是脏数据）、两个全屏 3D 空间叠加、生命周期风险。

## 5. 武器

0x940100 经 `0xE1CF0(GS+0x130, id)` 取 WeaponTable 行加载，只认行号；运行时用 `0xE1BA0` 按名字查行号。AI 武器按模型对应：

| AI 武器 | WeaponTable 行 |
|---|---|
| AiSoldierRifle01 | aWeapon003 (3) |
| FlameThrower01 | aWeapon197 (201) |
| RocketLauncher01 | RocketLauncher01 (109) |
| Shotgun01 | aWeapon046 (46) |
| SniperRifle02 | aWeapon077 (77) |
| LaserLance01 | pWeapon001 (385) |
| LAZR01/02 | LAZR01 (430) |
| MNS01 | pWeapon131 (517) |
| IZNR01/02 | pWeapon100 (486) |
| TB01/02 | pWeapon102 (488) |
| HeavyCannon01 | hCannon01 (803) |
| MiddleCannon01、HeavyShotGUN01 | hWeapon077 (772) |
| PileBanker01 | hPileBanker01 (715) |
| Shield01 | hShield01 (747) |
| Shield01Elite | 无对应行，用 hShield01 |

Fencer 挂点 `[[1,3]→weapon_r]`、`[[0,2]→weapon_l]`，推测 weapons[0] 左手（盾）。L

## 6. 镜头

全屏 Ui3DSpace。`MENUMODELSETTING.camera_pos`：单人 [0]=(1.1,−0.9,−3.5)，双人 index 0 用 [1]、index 1 用 [2]（0x93F619）。视点 view+0x2B0 = +0x2C0→+0x2D0 与 +0x2E0→+0x2F0 按 +0x300/+0x308 插值；fov +0x260。菜单打开时把模型挪到右侧：每帧 Update 前给这四个点的 x 加偏移，关闭还原。M/L

## 6.1 载具预览（2026-11-10，测试站 #46，只做了离线验证）

> 2026-11-24：本节的「单独菜单 SGO `EDF6VC_MENU_V_<BODY>.SGO`」已换成统一文件 `OBJECT/EDF6VC_FLY_*.SGO`（战斗键 + 菜单键），战机 CAS 的小写 `main` 副本改名为 `MENUOBJECT/EDF6VC_MENU_V506_HELI.CAS`；坦克 / 机甲基础文件有别的工具分层写入，暂不统一、不预览。见 `docs/re/unified-model-re.md`。
>
> 2026-11-24 晚：坦克基础由 AutoTurret 安装时写入统一版、机甲基础由 `tools/menu_preview.py` 写入统一版，带配置的载具预览自己的 `EDF6VC_LO_*` 变体（`docs/re/unified-model-re.md` §3.1）；每个机体都预览。

- 同一条路（方案 A）：Desc 路径换成安装器生成的 `app:/MENUOBJECT/EDF6VC_MENU_V_<BODY>.SGO`（`tools/menu_preview.py build_vehicles`）：原版 `P505_RANGER.SGO` 其余键不动，`animation_model` 整个换成该机体基础 SGO（`support_loadout.BODIES`，Mods 里别的工具写的那份优先，否则 Root.cpk）的 `[模型, CAS, MAB]`。兵种号写游骑兵（只决定武器握持，载具没有武器），武器数 0。机体没装（基础 SGO 不在）就不生成，也不预览（日志一行）。
- 挂载不上模型（2026-11-24 已改：带配置的机甲 / 喷气机预览合并模型，武器和外挂嫁接在机体骨骼上，见 `docs/re/unified-model-re.md` §3.1 与下文 §6.4）：游戏里战机的挂载武器本来就没有挂架模型（`docs/re/stores-re.md` §1、§10：挂点上的武器是独立场景对象，只有发射出去的弹体有模型），菜单渲染器也只按 WeaponTable 行号挂玩家武器（§5）。所以挂载改动由菜单的行（挂点、重量、弹数）实时显示，模型不变。H（静态）。
- 镜头：载具比士兵大，四个机位点在加右移之后整体乘一个倍数（`VehicleScale`：坦克 3、战机 6，按尺寸估的 L，待实机调）；离开菜单逐字节还原。模型在原地每帧转 0.01 rad（`kVehicleTurn`），菜单键不再转它；转台开始时记下原来的朝向（`Turntable`），光标回到士兵或菜单关闭时还原，士兵和关菜单后玩家自己的模型仍朝原来的方向（菜单本来从不转模型）。
- **已确认的崩溃（2026-11-26，整备 → 载具页闪退，静态逆向 H）**：`soldier_weapon_slot` 的每项 `[[武器号], 组名, …]` 里，组名是**菜单 CAS 的 anmgroup**（不是 MAB 骨骼）。原来载具照抄游骑兵菜单的 `[[[0,1],"weapon",0,0]]`，而载具菜单 CAS（战机的 `MENUOBJECT/EDF6VC_MENU_*.CAS` 是 `Roter` / `main`，坦克 / 机甲用自己的 CAS）都没有 `weapon` 组。三处：
  - `0x93F910`（异步构建）：`0x93FBC4` 起逐项取 `soldier_weapon_slot[i][1]`，`0x93FD3D` 用 `0x1166FB0` 在 `model+0x88 → +0x330`（与 `0x93FB8C` 查 `main` 同一张 anmgroup 表）里查，`0x93FD8A` 得 -1 就**跳过**，否则把下标 push 进 `model+0xE8` 的 vector（`+0xF0` 是数据指针）。所以一个都查不到时 vector 为空、数据指针为 0。
  - `0x93FEF5`：不看 vector 多大，无条件写 `slot+0x70 = 1`（`0x93FF00` Desc+0x20 == 3 即 Fencer 时 `0x93FF07` 写 2），`slot+0x75` 同理 0 / 1。这就是视图里的 `view+0x150`（槽在 view+0xE0）。
  - `0x93D640`（视图更新）：`0x93EBBE` 起 `for i < view+0x150`：从第 i 个武器模型（`view+0x130 + i*16`）的 SGO 取 `AimAnimation` 作状态名，`0x93ED2E` 读 `vector[i]`（`[[view+0x120]+0xF0] + i*4`）当组下标，调 `0x93D2F0(model, 状态名, 组)`。vector 为空时读地址 0 → 崩溃。
  - `0x93D2F0`：`0x11664F0` 在该组里找状态名，找不到在 `0x93D31E` 返回；找到就 `0x116BFC0` 切状态、`0x116DF20` 设速度。
  - 修法（`pylib/menu_model.py` `vehicle_menu_keys`）：载具那项的组名改成 `main`（`MENU_ANMGROUP`，每个载具菜单 CAS 都有，`menu_problems` 本来就强制），其余照抄游骑兵的，项数还是 1，正好是游骑兵兵种（载具 `VehicleOverride` cls = 0）要读的个数。这样 vector[0] = `main` 的下标。代价：渲染器会拿武器模型的 `AimAnimation` 名在载具 `main` 组里找状态，载具 CAS 里没有士兵持枪动画名，所以在 `0x93D31E` 跳过。没有给菜单 CAS 补 `weapon` 组：那要往 CAS 里插结构（坦克 / 机甲还得另做一份副本），而指向一个已有的组就满足渲染器的契约。M：`AimAnimation` 名与载具状态名重名时会切掉 `main` 的待机动画，只影响画面，不会崩溃。
  - 2026-12-03 核对载具预览红线时发现，`0x93FF28` 在武器数为 0 时跳过行号复制，`0x93FF5A` 仍调用 `0x940100` 加载手持模型。`0x93D640` 的动画初始化还会读取第一只手的文档。载具现在给它一条有效的原版步枪行。载具专用 outfit 标记随异步模型一起交付，在 `0x93D1A1` 识别已经加载的机体并将 `view+0x150` 置零。`0x941940` 和 `0x93D1D1` 的握持、挂点计算随之跳过，绘制副本里的手数同样为零（`0x93CCBE`）。下一次士兵构建重新提供自己的手数。
  - 守卫：`menu_problems` 要求 `soldier_weapon_slot` 的每个组名都在菜单 CAS 的 anmgroup 里，并且至少有 `slots` 项（`weapon_slots`：N607 Fencer 2，其余 1），不满足就拒绝写出；`tests/menu_preview_test.py` 有正例和反例。
  - 装过旧版的游戏目录里还留着带 `weapon` 的统一文件（`OBJECT/EDF6VC_FLY_*.SGO`、`V505_TANK_MISSION.SGO`、`V504_BEGARUTA.SGO`、`EDF6VC_LO_*`），要重新安装才会换掉。
- `random_animation` 播的 `_menu1/2/3` 在载具 CAS 里没有：同样走 `0x93D2F0` 找不到状态名，在 `0x93D31E` 返回（M：`0x93EBB6` 用 `main` 下标调 `0x93D2F0`，状态名是 `0x93EB3B` 拼出的待机名，按此推断来自 `random_animation`）。
- **已确认的崩溃（2026-11-21，测试站 #50，dump 核对）**：菜单渲染器播放 CAS 里**名字正好是 `main`** 的 anmgroup，查找时区分大小写。异步构建 `0x93F910` 在 `0x93FB85` 查 `L"main"`，在 `0x93FB95` 把下标存进 `model+0xE0`；视图更新 `0x93D640` 在 `0x93EBAC` 直接拿它去调 `0x93D2F0` → `0x11664F0`，不检查 -1。战机的 `v506_heli.cas` 只有 `Roter` / `Main`，所以下标是 -1，在 `EDF.dll+0x116650D` 读野指针（打开 F2 菜单约 20 ms 后崩溃，edx=0xFFFFFFFF）。修法：`build_vehicles` 给 CAS 里没有 `main` 的机体另生成 `MENUOBJECT/EDF6VC_MENU_V_<BODY>.CAS`（把那个 anmgroup 的名字原位改成小写，长度不变，并核对该名字字符串没被别的字段共用），菜单 SGO 的 `animation_model[1]` 指向它。机体自己的 CAS 不动，因为直升机 / 战机代码照原样查 `Main`。`tests/menu_preview_test.py` 断言每个菜单 SGO 引用的 CAS 都有 `main`。坦克的 `v505_tank.cas` 本来就有 `main`，照用原 CAS。如果状态名不存在，`0x93D2F0` 在 `0x93D31E` 会安全返回；改名之后 `_menu1/2/3` 的行为未实机验证。

## 6.2 摆放与机位（2026-11-24，静态逆向）

- **相机不动**（H）：Draw `0x93C370` 在 `+0x214 == 0`、`+0x3EC == 1` 或 `+0x30C == 0` 时跳过；否则每帧把视图自身 `+0xC0` 写成 fov（view `+0x260`，`MENUMODELSETTING.camera_fov` 0.6，竖直），`+0x80..+0xB0` 写成单位矩阵（`0x93C3DB..0x93C418`，常量 `0x1FFF3D0..0x1FFF400`）。Ui3DSpace 全屏、没有视口矩形。所以「把视图放进某个矩形」只能靠模型的世界矩阵。
- **更新 `0x93CE30`**（H，vtable 槽 1；yaw / 缩放在 `0x93CEC3..0x93CF1C`）：yaw `+0x2A4 += 输入 × 0.025`；缩放 `+0x308 += 输入 × 0.01`，夹 [0,1]；`+0x304` 是 msg 7 的选中态：0 时 `+0x300 -= 4·dt`，1 时 `+= 4·dt`，2 时 `+0x30C = 0`（`0x93CF1F` 每帧先写 1 再判断，所以 `+0x30C` 只由 `+0x304` 决定）。`+0x2B0 = lerp(lerp(+0x2C0,+0x2D0,+0x300), lerp(+0x2E0,+0x2F0,+0x300), +0x308)`；然后 `+0x3EC` 2→0、3→1。
- **msg 7**（`0x93C1C7`，H）：`{0}` → `+0x304 = 0`；`{1, player}` → 是本视图的玩家（`+0x2AC`）则 1，否则 2（隐藏）。
- **模型矩阵**（H）：`0x93D073` 用 `cosf`（IAT `0x12DA8B2`）/ `sinf`（`0x12DA8B8`）按 `+0x2A4` 造行向量矩阵 row0 (c,0,−s,0)、row1 (0,1,0,0)、row2 (s,0,c,0)、row3 = `+0x2B0`，在 **`0x93D1A1` `call 0x1100B90`** 交给 SetWorldMatrix（rcx = `[[view+0x120]+0x88]+0xA0`，rdx = 矩阵）。`0x1100B90` 用 `movaps` 拷四行（矩阵须 16 字节对齐）、置 `+0xB0` 脏标记，再跳 `0x1100010`。
- **相机初始化 `0x93F4F0`**（M）：`+0x2B0 / +0x2C0 = camera_pos`（单人 [0]；双人按 `+0x2AC` 取 [1] / [2]），`+0x2E0 = pos + normalize(pos.xz) × camera_move_length(2.0)`。投影核对：(1.1, −0.9, −3.5) 在 16:9、fov 0.6 下 NDC x ≈ 0.57，与 HQ 里士兵在右侧一致（`tests/preview_camera_test.cpp` 断言）。
- **实现**（`src/preview_camera.h` 纯计算 + `room_preview.cpp`）：`SetViewPlacement(rect, camera)` 后，`0x93D1A1` 的调用被改到 `WorldMatrix`：对象是本视图的才换成 `Place()` 的矩阵（模型绕中心先 yaw 后 pitch，中心投影到矩形中心，距离使模型尺寸填满矩形高度 / `distance`），否则原样转发。预设：自由（跟随原版转台 yaw，玩家输入照常转）/ 正面 / 侧面 / 俯视（pitch 1.2）/ 特写（距离 0.5，瞄准点抬高 0.3 倍身高）。屏幕宽高比取本进程可见顶层窗口的客户区（M：假定交换链填满客户区）。
- **绘制顺序**（M）：模型在 3D 场景里画，UI 总在本帧 3D 之后（`docs/re/worldmap-select-re.md`，H）。整备界面盖在 HQ 上时，皮肤要给矩形**留洞**；视图要继续画，需 `+0x304 ≠ 2` 且 `+0x3EC ≠ 1`：摆放期间每帧把 2 改 0、1 改 0，清除摆放时还原进入时的值（锁住期间 `+0x3EC` 由 msg 8/9 那套负责）。
- **正面朝向**（L）：yaw 0 时模型朝 +Z（朝相机）是按原版默认画面推的，未实机核对；不对就改 `kCameraPresets` 的 yaw。
- **msg 4**（`0x93B895`，H）：`{player, slot, row, 0}`，player 须等于 `+0x2AC`；`+0x368 = slot`、`+0x36C + slot*4 = row`，再按 `+0x318` 的 Desc 重建。`ShowPlayerWeapon(cls, slot, row)` 只在视图显示的是玩家自己的模型、且显示兵种（`+0x180`）等于 `cls` 时，于下一次视图更新里发送；slot 限 0..3（M：数组到 `+0x3EC` 前最多 32 项，实际槽数未逐兵种核对）。

## 6.3 四人小队同屏（2026-11-24，静态逆向；已实现，只做了离线验证）

视图构造 `0x938760`（vanilla-code 伪代码，H）：

- `view+0x2A8 = param_2+0x28`（玩家数），`view+0x2AC = param_2+0x2C`（下标）。按 `GameStatus + 下标*0x3E60 + 0x6E90` 读该玩家的兵种 / 外观。
- `camera_pos` 取法：玩家数 < 2 → `[0]`；否则下标 0 → `[1]`，其他 → `[2]`。`FUN_1811a43f0(view, 1, 下标, 2)` 把 `view+0x34` 设成下标，并按下标选 `+0x1C` 子对象的玩家视口。
- 构造末尾 `FUN_18093b320(view, 3, {下标, 兵种, 外观})` 直接发一次 msg 3 构建。
- GameStatus 里每玩家块最多约 3 个（`0x6E90 + n*0x3E60` 在 n = 3 时与 `0x14FF4` 的玩家数重叠），下标 3 读到的是别的字段。
- `HUiHQ3DModel` 构造 `0x8782C0` 用 `FUN_18119c600` 注册每个视图（会加载布局资源）。

结论：

- **方案 (a) 生成「四人一体」文件不可行**（H）：四人各自兵种不同、每人主 / 副色共 8 个颜色通道，菜单只有 `change_color0/1` 两个；小队组成是运行时的，CAS 轨道按骨骼名驱动，四个同名骨架无法在一个模型里各播各的。
- **方案 (b) 用下标 2 / 3 再建视图不安全**（H）：下标 3 越界读 GameStatus，下标 ≥ 1 还会换成分屏视口与 `camera_pos[1/2]`。
- 采用 (b) 变体：多建 3 个视图，**全部用下标 0、玩家数 1**（`camera_pos[0]`、GameStatus 槽 0 有效、视口与单视图相同）。下面是建 / 毁视图的逆向与实现。

### 6.3.1 视图怎么建、谁持有（H，`tools/room_preview_sigs.py` 每处都有字节签名）

- **HUiHQ3DModel 建视图**（`0x8783B1..0x878404`）：在 `rbp-0x80` 填 createInfo：`+0` = image+`0x1800508`（createInfo 类型，`lea`），`+8` = HQ+0x48（UI 系统），`+0x10 / +0x18` = 0，`+0x20` = 输出的强引用（16 字节 `{obj, ctrl}`），`+0x28` = 玩家数（GameStatus+0x14FF4），`+0x2C` = 下标，`+0x30` 字节 = 1；`mov ecx, 0x450` + `call 0x12D85B0`（operator new），再 `call 0x938760(mem, &createInfo)`。
- **基类构造**（`0x11A3F04`）：`node+0x48 = createInfo+8`（UI 系统）；注册 `0x119CDA0` 在系统锁 `sys+0x60` 下把节点追加进待处理表 `sys+0x18`（`0x119B640`），`flags(+0x18) |= 0x20`。系统自己持有一份强引用。
- **游戏怎么放手**（`0x87841B..0x87846E`）：HQ 把自己那份转成弱引用（`ctrl+0xC` 加一），再丢强引用：`lock xadd ctrl+8, -1`，原值为 1 调 `ctrl` 虚表槽 0，再减 `ctrl+0xC`，原值为 1 调槽 1。控制块虚表 `0x1AE29F8` 槽 0 = `0x11A45F0`（调对象槽 5，`edx = 1`，即删除析构 `0x93A2C0`，按 0x450 释放）。
- **系统帧**（`0x119D270`）：在 `0x119D2A4 / 0x119D2AC` 拿锁、`0x119D308` 放锁，**放锁发生在遍历更新之前**。所以在某个视图的更新里新建视图是安全的：新节点进待处理表，下一帧才开始更新 / 绘制。
- **结束**（`0x11A4450`）：`flags(+0x18) |= 1`，然后跳槽 4（`0x180FA60` 槽 4 = `0x7CAF80`，`ret`）。系统下一帧把带 1 的节点移出并放掉它的强引用，析构经本插件的 Delete 钩子。
- **构造末尾的 msg 3**（`0x9393B0..0x9393D8`，`call 0x93B320`）：异步对象 `+0xD0` 在它之前刚建好，插件来不及先挂 override，所以第一次构建一定是玩家 0 自己的兵种 / 外观；`+0x3EC = 0`（`0x9392D6`），即新视图默认会画。

### 6.3.2 实现（`src/room_preview.cpp`、`src/room_preview_logic.h`、`src/preview_camera.h`）

- **何时建**：index 0 视图（游戏自己的）每帧更新末尾的 `Squad()`：`ExtraViewsWanted(小队开着 && 菜单开着, 人数, 已摆放, 主视图显示的是士兵)` = `min(人数,4) − 1`，不足的用 HUiHQ3DModel 同样的 createInfo（下标 0、玩家数 1）+ `0x12D85B0` + `0x938760` 建，建完立刻把 `+0x3EC` 设 1（不画），再按 `0x87843E` 的方式丢掉自己的强引用（只有系统持有）。任一步出 SEH 异常就停用本次会话的小队（只显示第一名），不重试。
- **何时毁**（`0x11A4450`）：小队页签人数变少 / `HideSquad`（换页、换行、光标离开士兵）/ `HidePreview` / 摆放结束 / `TickPreview` 停了 30 帧（整备菜单关了或画面没了）/ index 0 视图析构或出错（`Forget`）。视图不在 HUiHQ3DModel 的列表 `+0x770` 里，HQ 关闭不会替我们结束它们，所以都由 index 0 视图的析构带走。Delete 钩子认出我们的视图被系统先析构时只清指针。
- **override 按视图**：`shared.slot[0..3]` 各存一个异步对象 `+0xD0` 与各自的 Desc override；工作线程按异步对象找槽。游戏广播给所有视图的 msg 3 / 6 在我们的视图上也会按各自 override 重建成该士兵。
- **与构造末尾 msg 3 的竞争**：`SquadStep`（纯逻辑，`tests/room_preview_test.cpp`）——要显示的士兵变了就发 msg 3 `{0, 兵种, 0}` 并计数；只有「没有未完成的构建、显示兵种 = 该士兵菜单兵种、外观 = 哨兵外观」时才把 `+0x3EC` 改 0 显示，并只对不一致的颜色通道发 msg 5；若 30 帧内既没有未完成构建、显示的又不是我们的（作业队列先后顺序未定，旧构建后完成），就重发一次。所以无论作业队列是不是 FIFO，画面上不会出现玩家自己的模型。玩家的 msg 5 广播只在兵种 / 外观匹配时生效，我们的视图带哨兵外观，不会被改色。
- **摆放**：更新钩子在调用原更新前后设置 `ui.updating`，`WorldMatrix` 按它判断是哪个视图：小队时第 k 个视图用 `SquadRectOf(矩形, 人数, k)`（等宽分列），相机同一预设。我们的视图每帧把 yaw / 缩放还原成建视图时的值（它们也会读同一套转台输入）；`+0x304 == 2`（msg 7 的「别人被选中」）改回 0。
- **地面光圈**：`FeetOf(SquadRectOf(...), 相机, 宽高比)` 与摆放用同一套 `Place / ScreenOf`，与 yaw 无关；小队抽屉（`squad_view_logic.h SquadView::Build`）在每名士兵脚下画一圈，光标所在的橙色（`kRing`），其余暗色（`kRingOther`），脚落在视口外（特写）不画。点击视口内某一列（`SquadSlotAt`）选中那名士兵；小队页签与视角按钮优先。
- **数据流**：`SquadEdit::SquadOf`（`support_edit_logic.h`）给出光标所在页签（每 4 人一签）的士兵，不足 4 人按实际人数，第一名是队长；`armory PreviewWanted` 带出 `SquadSpec`（≥ 2 人时主视图 spec = 第一名）；`room_ui DrivePreview` 在 `ShowPreview` 之后、内容变化时 `ShowSquad` / `HideSquad`。

## 6.4 标注框贴着模型（2026-11-24，离线实现，待实机）

- 机甲的 6 个槽位标注（4 个武器槽、机体、核心）和喷气机每个挂架的标注，原来是旧三列页里写死的矩形；现在按模型的真实骨骼位置排布：
  - 生成器写 `OBJECT/<变体>_CALLOUTS.TXT`（`docs/re/unified-model-re.md` §3.1）。
  - 插件 `src/menu_callouts.h` 严格解析（首行、CRLF、标签不重复、三个有限数，任何不符整份拒绝）。
  - 插件用本帧画模型的那个矩阵（`PreviewPlacement`：`WorldMatrix` 钩子画本视图模型时记下的 `Place()` 矩阵，含转台 yaw，最多晚一帧）和同一宽高比，经 `preview_camera.h ScreenOf` 投影到屏幕。
- 排布（`support_edit_logic.h CalloutSpots`）：点在视口左半的框放左列，右半的放右列。每列按点的高度用 `menucallouts::Stack` 排开：保持顺序、间隔 6、不出视口；右列止于视图按钮上方。从框的内侧边画引线到点，点上画一个小方块。点在相机背后时不投影，点不在视口内时不画引线。
- 拿不到矩阵（模型本帧没画、不在显示）或标注文件缺失 / 解析失败（安装坏了，`PreviewCallouts` 每个文件只记一行日志）时：机甲退回原来的示意位置（`SchematicCallout`）；喷气机不画标注，挂架改为列表显示。坦克没有标注：弹药从主炮发射，模型上没有挂载物。点击标注选中对应行：机甲是该槽的行，喷气机是挂架 `1+i`。
- **需实机核对（L）**：
  - 标注点是绑定姿势。菜单播放 CAS（`main`）时手臂 / 机身若明显偏离绑定姿势，引线会指偏；偏差大的话，要改成读运行时骨骼矩阵。
  - `PreviewPlacement` 用的是上一次 `WorldMatrix` 记下的矩阵。UI 在 3D 之后画，所以通常是同一帧；如果某些帧引线抖动，查记录时机。
  - 宽高比与 `SetViewPlacement` 用的是同一个值；窗口改尺寸时，要看引线是否仍落在模型上。

## 6.5 手持武器摆放与构建的竞态（2026-12-15，测试站 #150，静态逆向 + 崩溃转储）

- 构建作业在工作线程上持 Async +0 的 CRITICAL_SECTION 执行：msg 3 / 6 的 `0x9424A0` / `0x942590`，msg 4 的 lambda_2（vtable `0x180FDE8` 槽 2 = `0x942500`），都用 `0x50BC0` 加锁、`0x50BE0` 解锁，完成时置 Async +0x9C = 1。H。
- UI 线程的交接（`0x93D0DB`）只用 `0x50C20`（`TryEnterCriticalSection`）尝试加锁，拿到锁且 +0x9C 为 1 时，才经 `0x939FE0` 把槽拷进 view +0xE0。拷贝的是 shared_ptr，所以槽 +0x50 与 view +0x130 指向**同一批**手持武器对象。H。
- `0x940100` 只给满足条件的手新建武器对象（operator new 0x170），但结尾的握持循环会重写槽里**每一只**手：先写 +0x150（握持骨骼）= 0，再写 +0x110..+0x14F 握持矩阵，最后写回 +0x150。没有新建对象的手（例如游骑兵换槽 2），就是视图正在显示的那个对象。H。
- `0x93D1AC` 调用的 `0x941940`（摆放手持武器）不加锁：它在 `0x941B98` 判断 +0x150 非 0，到 `0x941D0A` 再读一次，然后读 `[+0x150]+0xC0`。如果构建恰好落在两次读之间，就会读空指针。#150 的转储正是这个签名（`EDF+0x941D1C` 读 0xC0，栈为 `0x93D1B1` ← 插件更新钩子）。插件在视图自己的更新里、原更新之前发 msg 4，构建与同一帧的摆放紧挨着，所以更容易撞上；原版也有这个窗口。
- 修法：`room_preview.cpp PoseHands` 重定向 `0x93D1AC`，与交接一样只尝试加 Async 锁。拿到锁才调 `0x941940`；构建进行中的那一帧跳过摆放，沿用上一帧的姿势。`0x93D1D1` 的循环只读 +0xE0 / +0x88，不读构建会改写的字段。
- 待实机核对（L）：构建期间跳过摆放的那几帧，手持武器是否看得出与手脱开。

## 7. 需实机验证

- OnUpdate 中调 0x8BDE80 / 广播是否安全；
- n601 模型配菜单 CAS 动画；
- 哨兵 outfit 对 msg 5/6 判定的影响；
- `change_color` 网格选择 0 是否覆盖所有网格；
- Fencer 选中槽 0 时左右手实际武器；
- 镜头偏移方向；msg 10 的取值含义；
- 6.2 的摆放：矩阵钩子画面、正面朝向、宽高比、整备界面盖住时视图是否继续画、msg 4 换武器；
- 关闭画面时工作线程 0x93F910 与析构竞争（关闭前解除 override 并等 Async+0x9C）；
- 离线双人分屏只改 index 0。
- 6.3 小队并排（全部只做了静态逆向 + 离线测试，下列各项需实机确认）：
  - 插件自建的 3 个视图能否在 HQ 3D 空间里同时画出（多个 Ui3DSpace 节点同帧绘制、深度 / 灯光是否互相干扰）；
  - 不经 `FUN_18119c600`（`0x119C600`，HUiHQ3DModel 注册视图时加载布局资源）建的视图是否缺资源（不画、画错或崩溃）；
  - 作业队列先后：构造末尾的 msg 3 与我们第一次 msg 3 谁先完成，`SquadStep` 的 30 帧重建是否会出现可见闪烁；
  - 在 index 0 视图的更新里新建视图是否真的安全（`0x119D308` 放锁在更新之前，静态看是安全的）；
  - `0x11A4450` 结束后系统下一帧是否确实放掉节点并经删除析构 `0x93A2C0` 释放（日志「squad view … destroyed unkilled」不应出现）；
  - 关闭整备菜单 / 退出 HQ / 进任务时三个视图都被结束，没有残留模型或泄漏；
  - 各列模型位置与支援编成页的地面光圈是否对齐（16:9 以外的窗口比例）、四人并排时模型是否互相遮挡；
  - 我们的视图是否被游戏的 msg 7 选中态 / 转台输入干扰（每帧还原 yaw / 缩放与 `+0x304` 的效果）。
