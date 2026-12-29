# EDF4.1 外观（新增外观，不顶替原版）

## 本机装备动画版

默认生成器仍用于比对原有发行包。带装备动作的版本使用两代游戏的本地资源，需要 NumPy、SciPy。输出只留在本机。不要把本机生成的 CAS、SGO、MRAB 上传到公开仓库。

```
python -B tools/make_edf41_outfits.py --equipment --out build/equipment
python -B tools/check_outfit_equipment.py build/equipment
```

每个职业独立使用一份 CAS。保留 EDF6 的状态图、原始通道和动作时长，把 4.1 同名片段中的装备轨道按归一化时间采样。旋转插值使用单位四元数短弧。推进器开合、紧急充能和带 _add 的动作按叠加层处理。EDF6 独有片段没有 4.1 同名轨道。回读检查覆盖骨骼、三档模型、通道长度、挂点和事件表。

装备版保留所有职业的原始 otherFinger 链，飞翼增加全部 34 根装备骨骼和两个能量发射点，共 141 骨。原版样本最大骨架 126 只用于旧发行包。装备版核对了角色顶点着色器的实际调色板步长、字节索引范围和实机骨架。若动作名称已被 EDF6 的公共 CAS 使用，例如 breast_l，新增的装备骨骼和轨道一起改名，避免同名冲突。

### 4.1 飞翼能量带

飞翼头盔的 hair_l 和 hair_r 通过 4.1 的 kubi 坐标系转换到头部，生成 e41_arc_l、e41_arc_r。以 [D3P 的 4.1 飞翼兵种页](https://www.d3p.co.jp/edf4.1/#soldier2) 对照外观。颜色取本机 4.1 数据。生成器读取 OBJECT/PALEWING.SGO 的 pale_wing_hair_setting 并解析其指向的物理配置，优先使用本机 4.1 Mods 中的同名文件。单通道明暗来自 EFFECT/BASIC.RAB 的 ペイル髪01.dds。只在本机生成贴图和参数，重跑保留已编辑的 INI。

在本机 EDF41.exe 核实的调用位置如下，均为 RVA。

- 0x2A507F 查找能量带设置，0x2A51D0 至 0x2A532A 逐个读取两套参数。0x2A528F 取颜色向量，0x2A5353 创建发射器，0x1BFAD4 引用纹理名。
- 0x2A7057 取得锚点变换，0x2A70D6 把推进状态传给发射器。0x1C0726 按状态选择参数。0x1C07E0 起根据前后位置差、阻尼、重力和发射方向更新，0x1C0CA7 至 0x1C0F61 约束相邻位置。
- 0x1C049A 选绘制参数，0x1C04DC 读取宽度，0x1C05E5 至 0x1C063F 将 RGBA 和亮度变化写进顶点。0x2AE6F7 的 soldier_color 走角色材质设置。本次没有找到原始装备色盘直接改写能量带颜色的证据。
- 插件将模拟结果对齐到实际显示的头盔骨骼，纹理和颜色在 GPU 组合。与 4.1 的差异包括随机扰动、根部转向限制、EDF6 的位移时间基准及色调映射。主喷射和拖迹挂点仍由原版模型定位器驱动。

装备版需要把生成目录 Plugins 中的 EDF6VehicleCrew.wing41.ini、EDF6VehicleCrew.wing41.r8 与 DLL 放在同一文件夹。[Ground] 和 [Flight] 各有 ColorSource。0 使用对应 RGBA，1 跟随本机该玩家的 4.1 飞翼主色，2 跟随副色。1 和 2 是插件增加的选项。改完重新进关。RGBA 是线性数值，可超过 1，透明度为最后一个数。RootWidth 和 TipWidth 控制两端宽度，LinkLength 控制节长。替换纹理要重新启动。

能量轨迹依赖 GpuFx 和任务中的人物模型更新。总部预览没有任务渲染通道。EDF6 独有片段、脸部口型和两代骨架尺寸差异不能通过装备轨道补齐。

下文描述原有发行包的生成路径。


用户原话（2026-10-17）：「外观能选4.1的角色外观」；随后纠正方向：「能不能想更好的办法统一弄之类的」「顶替原版外观 1 谁让你顶替的，加一个外观啊」。

所以本功能 = **每个兵种多一个「EDF4.1」外观**（原版 4 个外观 + 任务默认之外的第 6 个选项），原版文件一个不替换；转换是**一套通用管线**，四个兵种只各给一张例外表。

2026-10-18 用户：「在选择兵种武器界面的变更士兵角色模组选项中新增第五个选项"绝望阴影再袭" 使用后角色模型变更为EDF4.1主角的模型 并且在游玩4.1任务包中默认使用该模型（前提玩家勾选士兵模型选项为 配合任务 若未解锁变更模型功能则默认使用）」「所有东西联机应该都能正常使用，可以假定没有原版用户，不同版本可以直接说版本不同，或者直接给他自动更新」。于是：选项文字本地化为 4.1 副标题；选择改为**按玩家**（与原版外观同：一个玩家一个值，所有兵种共用；1P / 分屏 2P 各一）；4.1 任务包的默认规则（§1.1）；联机经 EDF6Coop 成员属性同步（§6）。

EDF.dll TimeDateStamp `0x678CCB46`，地址为 RVA。置信度：H = 反汇编 / 数据直接证实，M = 推断，L = 猜测。**全部静态分析与离线渲染，未实机。**

## 0. 结论与落地

| 部分 | 文件 | 状态 |
|---|---|---|
| 通用重定向管线 | `pylib/outfit41.py` | 四个兵种都跑通，离线渲染无明显扭曲（见 §4） |
| 生成器（开发机，需 4.1 + EDF6） | `tools/make_edf41_outfits.py` → `edf41port/outfits.json` + `edf41port/outfits/` | 已生成并提交，19.2 MB（贴图按 4.1 原样，rabpool 去重） |
| 安装（玩家不需要 4.1） | `tools/edf41_outfits.py`，`tools/installer.py` 默认安装，归属账本 owner `edf41outfit` | 只写新文件名，卸载一并删除 |
| 插件：选择与模型路径 | `src/outfit41.cpp`、`src/outfit41_logic.h`、`src/outfit41_signatures.inc`（`tools/outfit41_sigs.py` 生成） | 编译通过、签名审计通过，**未实机** |
| 测试 | `tests/outfit41_test.cpp`（ctest `outfit41`）、`tests/outfit41_native_audit.py`（ctest `outfit41_native`）、`tools/selftest.py` 的 `edf41_outfits_*` 四项 | 全绿 |

新文件（每兵种三个）：`OBJECT/EDF41_P_<RANGER|WINGDIVER|AIRRAIDER|FENCER>.SGO`、同名 `.MRAB`、`MENUOBJECT/EDF41_P_<…>.SGO`。

## 1. 为什么不能加第 5 个原版外观槽，以及插件怎么绕开

- 外观编号是存档字段 `GS + 0x6E94 + player*0x3E60`，取值 -1..3（-1 = 任务默认）。H（`docs/re/loadout-re.md`）
- `0xE34E0(GS+0x130, class, outfit)` = `CONFIG.SGO SoldierInit[class][2][outfit]`，`0xE3420` = `SoldierInit[class][5][1][outfit]`：**两者都不查边界**（只是 SGO 表的偏移运算，§5 反汇编）。H
- 颜色表按 `(outfit + class*4)` 取槽，每兵种 4 槽（`docs/re/room-3d-preview-re.md` §1）。H
- 所以存档里写 4 = 越界：卸载插件后读档、或联机发给没装 MOD 的人，都会读到 SoldierInit 之外的内存。**存档始终只存原版 -1..3。**

做法：
1. 选择由插件自己保存：`Mods/Plugins/EDF6VehicleCrew.outfit41.ini`，`[Outfit41] Player1= Player2=`（1 = 开），**按本机玩家**——原版外观也是一个玩家一个值（`GS+0x6E94+player*0x3E60`，不分兵种）。原子替换写入（`loadout_file.cpp ReplaceFileAtomic`）。（10-17 版按兵种存，从未发布，旧键读时忽略。）
2. 插件在游戏取某名玩家的模型路径时，按 §1.1 的规则决定是否换成我们的新 SGO（§2）。
3. HQ 的外观弹出菜单多一项（§3）。选它：这名玩家开，存档外观值**不变**（保持你之前选的原版外观）。选任一原版项：关。
4. **颜色**：沿用当前存档里所选原版外观的颜色槽（`GS (outfit+class*4)` 那一组）。4.1 的材质（`snd_Chara_2ColorChange` / `_Alpha`）带 `change_color0/1` 参数，EDF6 的 `soldier_color` / 菜单 `change_color` 按参数名上色，所以 HQ 改色对 4.1 外观有效；4.1 贴图的 cco 遮罩决定哪些部位变色，效果与原版外观不同。M（参数一致 H；实际观感未实机）

### 1.1 谁穿（`outfit41_logic.h Wears`）

`Wears = 选了 4.1 项 || (当前模式是 4.1 任务包 && (外观 == -1「配合任务」 || 外观更改未解锁))`，并且该兵种三个文件都在 Mods。

- 4.1 任务包 = 当前模式的 content id 在 `EDF41Content .. +2`（本篇、MP01、MP02；`edf5campaign.cpp CurrentContent`，与选关读法相同，`GameContentId()` 导出）。在线与离线模式共用 content id。
- **外观更改何时解锁**（H，反汇编）：
  - 兵种界面初始化 `0x8A8CE0` 在 `0x8A9B15..0x8A9B23` 把 `byte [GS+0x300]` 抄到界面 `+0x7A4`；`0x8A9B31` 为 0 时走另一套操作说明（没有外观按钮）。
  - 外观弹窗只在 `+0x7A4 != 0` 时构造：`0x8AB59C cmp byte [rdi+0x7A4],0; je 0x8ABD44`。
  - `GS+0x300` 位于 SYSTEM 块（`mgr+0x2E8..0x310`，`SYSTEM.CFG`，所有模式共用）。写 1 的地方：任务结算 `0x70D879` 在 `0x70D933`——此前为 0 且 `0xDF990(GS+0x57A4)` 为真；`0xDF990` = 当前任务列表**最后一行**在任一兵种的通关字节之和非 0，即「通关当前列表最后一关（任意难度、任意兵种）」。另两处 `0x92ECF`、`0xAEF02` 是开发命令的「全部通关」。
  - 新存档外观 = -1：主块初始化 `0xDEDA0` 在 `0xDEDD8` 写 `[GS+0x6E94] = -1`。所以未解锁时存档外观实际总是 -1，规则里「未解锁」一项与「配合任务」通常重合，仍按用户原话单独判断（`GS+0x300 == 0`）。
  - 原版建模本身不看 `GS+0x300`：`0xD8700 / 0xD8730` 只在外观 < 0 时取任务表第 6 列（`0xE10F0`）。
- 远端玩家：发送方按自己的存档算出「选了」与「配合任务或未解锁」两个标志（§6），接收方用本机的「是否 4.1 任务包」（同房间同任务）合成。

### 1.2 未解锁时也能选（2026-10-19）

用户：「我怎么没办法把我的皮肤换成4.1的，因为我没通关4.1吗」。原因是上面的原版门槛：弹窗只在 `+0x7A4`（`GS+0x300` 的拷贝）非 0 时构造，4.1 项挂在弹窗里，一起被挡。这不是 4.1 外观的设计。现在未解锁、该兵种文件齐全时，插件链接士兵画面 OnUpdate（vtable `0x1805788` 槽 1 = `0x8AB310`），在它构造弹窗之前置 `+0x7A4 = 1`，并像解锁后的初始化一样换上带外观键的操作说明（`0x7A3500` 查 `Sys_Control_Keyboard_Description_SoldierSelect` / `Sys_Control_Description_SoldierSelect`，赋给 `+0x738`，置 `+0x6F2`）。弹窗里只保留第 0 项「配合任务」与 4.1 项，其余 4 个原版外观用原版条目析构 `0x8E170` 去掉（`outfit41_logic.h OfferLocked / LockedCursor`）。日志：`OUTFIT41 ... popup=1 locked=1 (unlocked N)`、`OUTFIT41 player 1: the outfit change is locked ...`。

### 1.3 4.1 外观有自己的颜色（2026-10-19）

用户：「4.1等各个种类的皮肤颜色可单独保留自定义，不受其他皮肤颜色影响」。

现状（静态反汇编，已核）：存档按「本机玩家 × 兵种 × 原版外观」各存一块颜色：`GS + 0x6FB0 + player*0x3E60 + (outfit + class*4)*0x188`，块内主色 12 个色块 float4（+0x00..+0xBF）与选中下标（+0xC0），副色同样在 +0xC4 / +0x184。读取方：战斗 `0x591965..0x5919C2`（`((0xD8700 外观 + class*4)*2 + 通道)*0xC4`）、HQ / 房间 3D 视图 `0x93B320`、调色画面 `0x881060` / `0x87D790` 等、房间成员记录 `0x78E9A0`。所以**原版各外观的颜色本来就互相独立**；4.1 外观没有自己的块（存档外观值仍是原版 -1..3），于是穿的、改的都是它底下那个原版外观的块：改 4.1 的颜色等于改那个原版外观的颜色，反之亦然。

修复（`outfit41_logic.h Reconcile`，`outfit41.cpp Recolour`）：插件给 4.1 外观每名本机玩家、每个兵种存一块自己的颜色（`EDF6VehicleCrew.outfit41.ini` 的 `Colours<P>_<兵种>`）。玩家穿着 4.1 时，它底下那个原版外观的块（当前兵种、`0xD8700` 解析出的外观，配合任务按当前任务解析）换成 4.1 的颜色，原版颜色存为备份（`Swap<P>` / `Backup<P>`）；脱下、换兵种、底下的外观变了时，4.1 颜色收回、备份写回。游戏所有读取方原样读 GS，因此战斗、预览、调色画面以及发给联机房间的成员记录（别人看到的颜色）都是 4.1 自己的颜色，没有钩任何读取方。

- 首次穿上：4.1 的颜色从当时那个原版外观的颜色初始化（画面不变，之后各改各的）。
- 换上时在调色画面里改的颜色归 4.1；每 0.5 秒（HQ / 房间帧、3D 视图消息）与每次士兵画面帧对照并同步进插件文件。
- 读档：交换时记下该玩家其余 15 块的散列；之后其余块变了（读了别的存档）或该块正好是备份（存档里没有这次交换），就放弃这次交换、不写 GS，再按新存档重新交换。
- 调用点：士兵画面每帧、弹窗选择前后、HQ / 房间帧、3D 视图消息、离线预载 `0x59DE91`、联机会话预载（本机成员），以及联机打包成员记录之前（下）。多线程用 SRWLOCK 串行。
- 插件文件 `EDF6VehicleCrew.outfit41.ini` 经 `src/ini_text.h`（与房间菜单写 `EDF6VehicleCrew.ini` 同一套）逐键读写：只改自己的键（`initext::Key` 生成的 `Player<P>` / `Colours<P>_<兵种>` / `Swap<P>` / `Backup<P>`），文件里其它行、注释原样保留。

#### 联机：成员记录（2026-10-20，#226 审查，H）

别人看到的颜色来自本机的成员记录：脚本 `MissionSync_Begin`（AngelScript 绑定 `0x7920E0`，`"int MissionSync_Begin(int)"`，字符串 `0x17EF1A8`）在 `0x7920EA` 调 `0x78E9A0`，后者从 GS 打包记录，其中 `0x78EC70..0x78ECB4` 取本机兵种 4 个原版外观各自选中的主色（`+0x6EEC` 起）/ 副色（`+0x6FB0` 起）。原先只靠房间帧每 0.5 s 一次的 `Recolour`；而联机会话预载里的 `Recolour(0)` 发生在打包之后，赶不上。现在 `src/mission.cpp` 改调 `0x7920EA`：先 `Outfit41MissionSync`（`RecolourAll`，同一把锁），再打包，不再依赖计时。

#### 存档（2026-10-20，#226 审查，H：静态反汇编；**未实机**）

存档不是直接读 GS：`MAIN.GST`（`GS+0x6E68`，`0xDCE8` 字节）由 `0x7C2E30` → `0x7BCD40` 交给存档作业构造 `0x7BD910`（调用点 `0x7BCE7C`），构造里 `memcpy` 到作业自己的向量（`+0xC0`），再置 `+0x90` = 数据、`+0x98` = 长度（`0x7BD9F4..0x7BDA1B`）；作业运行 `0x7C1CB0` 对这份拷贝算校验（`0x7C2228..0x7C2245`：`0x7C1270(+0x90, +0x98)`）并写盘。`0x7BD910` 的 7 个调用者里只有 `0x7BCE7C` 传 `0xDCE8`（其余：`0x3E8`、`0x548C`、模式存档 `0x16C4`、`0x98`，以及 `0x7C3080` / `0x7C36B0` 按参数算的长度；后两者不是 GS 主块是推测）；钩子另外核对源地址正是 `GS+0x6E68`、长度与拷贝长度都是 `0xDCE8`，否则不动。

修法（`outfit41.cpp SaveJobHook` → `outfit41_logic.h RestoreSavedCopy`）：改调 `0x7BCE7C`，构造返回后、作业入队之前，在**作业的拷贝**里把仍处于交换状态的块（`SwappedHere`：与 `Reconcile` 同一判据，含尚未同步进插件文件的调色修改；读档后的新存档块不动）写回原版颜色（交换的备份）。GS 本身不动，游戏画面与房间看到的仍是 4.1 颜色；校验在运行时对拷贝计算，所以与改后的内容一致。于是存档文件里永远是原版外观自己的颜色：卸载插件后不会出现 4.1 的颜色。装着插件读这个存档时，那块正好等于备份 → `Reconcile` 放弃旧交换、再按当前外观重新交换（4.1 颜色来自插件文件），画面不变。钩不上（签名或调用点不符）时日志说明，退回旧行为（存档里那块是 4.1 颜色）。签名：`tools/outfit41_sigs.py` 新增 6 段（`0x7920E0`、`0x78EC70`、`0x7C2F0C`、`0x7BCE6D`、`0x7BD9F4`、`0x7C2228`）与 3 个调用点。离线：`tests/outfit41_test.cpp SaveCopy`。

## 2. 模型路径钩子（逆向）

| 调用点 | 调用 | 上下文 | 置信 |
|---|---|---|---|
| `0x5A3FFC` | `0xE34E0(tables, desc+8 class, desc+0xC outfit)` | 建人 `0x5A3F90(desc, …)` 里唯一一次取战斗模型路径；`desc+0 == -1` 的人被标成远端（`0x5A4087..0x5A40B5`：对象 `+0x128` 位 0 远端 / 位 1 本机） | H |
| `0x591234` | `0x5A3F90` | 联机建人 `0x591130`；desc 由 `0x595960` 填：`desc+0 = 成员远端位 ? -1 : 0`（`0x595AE2`，远端位 = 成员 `+0x10` 位 1，`0x12AC420`） | H |
| `0x59145B` | `0x5A3F90` | 离线建人 `0x591410`；desc 由 `0x595C80` 填：`desc+0 = 本机槽位`（`0x595CBD`，单人 0，分屏 0/1） | H |
| `0x59DE91` | `0xD8730(GS, player, class)` | 离线预载 `0x59DE50`（每个本机槽位），`0xD8730` 尾跳 `0xE34E0` | H |
| `0x59DD27` | `0xE34E0` | 联机预载 `0x59DC90(member)`，每个会话成员一次；成员指针只在函数入口（`rcx`）可得 | H |
| `0x93B130 / 0x93B24C / 0x93B426 / 0x93BD03` | `0xE3420` | HQ / 房间 3D 视图（`UiHQ_3DModelView`）的 msg 3 / 6 与外观变化；视图只为本机玩家建（`GS+0x14FF4` 个） | H |

补充（H）：会话成员对象 `+0x48` = 任务内玩家编号，`0x59DCD9` / `0x5959DD` 用它取记录 `GS+0x14C78+index*0xD4`；EDF6Coop 的 `EDF6Coop_ResolveMissionPlayerPuid(index)` 也按同一字段把编号映射到 EOS id。联机建人 `0x591130` 在 `0x591219` 调 `0x595960(desc, &member, …)`，紧接着 `0x591234` 建人。`0xE3420` 的 4 个调用点中 `0x93B130`（`0x93B0A0`）、`0x93B24C`（`0x93B210`）所在函数在整个模块里没有任何 call / jmp / 指针引用（只有 .pdata 项），是死代码；活的两个 `0x93B426`、`0x93BD03` 都在视图 OnMessage `0x93B320`（vtable `0x180FA60` 槽 3）里，视图的玩家在 `+0x2AC`。

插件（`src/outfit41.cpp`）：
- **预载决定，建人照抄**：离线预载 `0x59DE91`（每个本机槽位 0 / 1）与联机会话预载 `0x59DD27`（每个会话成员）按 §1.1 决定，结果记在「本机槽位」/「任务内编号」表里（-1 或已按 4.1 预载的兵种）；建人 `0x5A3FFC` 只在表里记的正是这个兵种时返回新路径。预载与建人永远一致，资源一定已预载（只换建人不换预载可能建人失败，M）。
- 离线建人 `0x59145B` 改调：读 `desc+0`（本机槽位 0 / 1）。联机建人：`0x591219` 改调记下成员 `+0x48`，`0x591234` 改调把它交给路径钩子。
- 联机预载：`0x1B8E98 / 0x225FAC → 0x59DC90` 已被 `src/mission.cpp` 改调，由其 `SessionPreloadHook` 把调用交给 `Outfit41SessionPreload`：读成员 `+0x48` 与远端位（`+0x10` 位 1）。本机成员按本机 1P 判断；远端成员按它在房间里发布的值（§6）。
- 菜单：链接视图 OnMessage（槽 3）记下视图玩家 `+0x2AC`；视图构造 `0x938760` 的第一次建模在 `0x9393D3` 直接 `call 0x93B320`（不经 vtable），这一处也改调到同样的包装；改调 `0x93B426 / 0x93BD03`：该玩家 §1.1 成立 → 新菜单 SGO。选关界面切换任务时对「配合任务」的玩家发 msg 3（`0x8A6246..0x8A6272`），所以在 4.1 任务包选关、HQ 预览也是 4.1 外观。房间支援兵预览（`room_preview.cpp`）在工作线程里事后改写 Desc 路径，不受影响。
- 与 EDF6Coop 共存：Coop 的 `[Mission] Extend`（默认开）把 `0x5959E1`、`0x59DCEA` 的 `cmp 4; jcc` 改成跳到它自己的代码，且先于本插件加载，所以这两处签名只取 `+0x48` 的读取（4 字节）；10-18 第一次实机正是因为签名覆盖了这两处而 `OUTFIT41 REFUSED: code at EDF+0x5959DD`。
- 签名：`tools/outfit41_sigs.py` 的 52 段字节（2026-10-20：外加 MissionSync 与存档作业，见 §1.3）（含每个改调点前后的指令、成员编号字段、解锁标志的读写、新存档默认值、远端位函数、弹出菜单构造与 lambda），版本不符整个功能 `OUTFIT41 REFUSED`、不打任何补丁。`RedirectCall` 另外核对每个调用点仍指向原被调者（别的钩子先占了就不改，日志说明）。

## 3. HQ 外观弹出菜单（逆向）

真正改外观的是兵种界面 `0x8AB310`（`docs/re/loadout-re.md` 里 `UiSoldierSelect 0x7DB7D0` 也写外观，但它是逐行文本菜单，推测为调试界面，M；真正的外观弹窗写 `GS+0x6E94` 的只有下面五个 lambda，另有一个 setter `0x8AC6E0` 在全模块找不到任何调用、函数指针或 RIP 引用；按字节扫描 `0x6E94` 的全部 13 处访问得到，H）：

- `0x8AB5A9..0x8ABB36`：构造一个请求对象（栈上 `rbp+0xE0`，vtable `0x17621F8`），5 个选项各为 0x90 字节 `{wstring 文本, std::function<void(ctx*)>, …}`，文本键 `ModelIndexMission / Trainee / Soldier / EDF5Trainee / EDF5Soldier`（`0x957EC0` 查本地化文本），回调 lambda 的 vtable 依次 `0x1805CF0 / D28 / D60 / D98 / DD0`，分别把外观设为 -1 / 2 / 3 / 1 / 0（`0x8AD560` 等：写屏幕 `+0x7A0`、`GS+0x6E94`，清 `+0x818`，再尾跳 `0x7E2EB0` 关闭弹窗）。H
- 选项向量在请求 `+0x150`：`+0x158` data、`+0x160` capacity、`+0x168` size；满了按 `reserve(cap*2+2)`（`0xB91D0`），逐个用 `0x89950(vec, dst, src)` 拷贝构造。H
- `+0x128 = 6`（对话类型），`+0x148` = 光标（按 `+0x7A0` 映射），`+0x12C = 1`；`0x8ABC10` 调 `0x119C600(system, out, type, request)` 显示。H
- lambda 实现 = `{vtable, 屏幕指针}`；屏幕 `+0x798` 玩家槽、`+0x7A0` 外观。MSVC `_Func_impl` vtable 6 槽：`_Copy / _Move / _Do_call / _Target_type / _Delete_this / _Get`，`_Copy` / `_Move` 写回自己的 vtable（`0x8AD410` / `0x8AD780`）。H

插件：
- 改调 `0x8ABC10`：请求类型为 6、正好 5 项、第 0 项的 vtable 是 `0x1805CF0`、屏幕玩家槽为 0 或 1、该玩家当前兵种三个文件都在 Mods → 用游戏自己的 `0x89950` 把第 0 项拷贝一份追加为第 6 项，文本换成 4.1 副标题（`hudtext outfit41Item`，按游戏语言 / ini `Language`：简中「绝望阴影再袭」、繁中「絕望陰影再襲」、英 `The Shadow of New Despair`、日 `THE SHADOW OF NEW DESPAIR`；`0x3D450` wstring::assign），其 `std::function` 的 vtable 换成插件的一份拷贝（`_Copy` / `_Move` 调原函数后再写回我们的 vtable，`_Do_call` 是我们的）。开着时光标落在第 6 项。
- 我们的 `_Do_call`：这名玩家开、写状态文件、关闭弹窗（`0x7E2EB0`，与原版 lambda 同）、调 `0x8BDE80(0, class, 0xD8700(GS,0))` 重建 3D 预览（原版选择会改存档值从而触发预览重建，我们不改存档值，所以自己发 msg 3）。
- 五个原版项的 `_Do_call` 用 `ChainVtableSlot` 串钩：这名玩家原来开着则关掉、存文件、调原函数、再重建预览。五个都串上才加我们的项（否则选了关不掉）。1P 选择后立即把新值发布给房间（§6）。
- 未覆盖：界面上若别处显示「当前外观名」，显示的是存档里的原版外观。

## 4. 通用重定向管线（`pylib/outfit41.py`）

每个兵种一份 `Spec`：4.1 的玩家 SGO（`ARMYSOLDIER / PALEWING / ENGINEER / HEAVYARMOR.SGO`）、作为底的 EDF6 SGO（外观 0：`P505_RANGER / P506_WINGDIVER / P508_AIRRADER / P507_FENCER`，EDF5 系身体，与 4.1 骨架最接近）、新文件名、例外表。流程完全相同：

1. **摆姿势**：用 4.1 自己的骨骼对网格做 LBS，摆到 EDF6 的绑定姿势。父骨骼优先遍历；一根骨骼继承父骨骼的转动；配对骨骼若有配对子骨骼离 EDF6 关节超过 `POSE_REACH = 3 cm`，再按子骨骼偏移方向做 Kabsch（单子或共线：最短转动），小于 `MIN_TURN = 3°` 不转。位置按 4.1 自己的骨长正向运动学（不把网格拉伸到 EDF6 关节）。游骑兵 / 空降兵两套绑定姿势几乎一致（只有外侧三指的根转了 10°），飞翼的手臂（EDF6 的低 10–18 cm）被同一段代码转下来。
2. **改挂**：4.1 每根有权重的骨骼按名字（不分大小写）配 EDF6 骨骼，或按例外表；BLENDINDICES 改成 EDF6 骨骼号、用 EDF6 的 inverse bind。同一顶点落到同一根 EDF6 骨骼的权重合并，按权重排序，`flags[2]`（最大影响数）重算。
3. **4.1 独有骨骼**（装甲、裙甲、腰包、雷达、推进器…）：`mdb.insert_bone` 挂到对应父骨骼下，局部矩阵 = 摆好后的世界矩阵相对父骨骼，inverse bind = 其逆。没有任何 EDF6 动画驱动它们 → 刚性跟随父骨骼。骨骼总数超过 `MAX_BONES = 126`（原版 738 个模型里最大的骨架：e601_martian / e661_martian_leader）时改为**并入父骨骼**（画面完全相同，因为不动的子骨骼与父骨骼等价）：飞翼 99 + 34 = 133 → 并入。
4. 本体与 LOD1 / LOD2 同一骨架、同一流程；材质、贴图、顶点格式沿用 `mdb_legacy.mdb_from_legacy` 的 4.1→EDF6 转换；骨骼包围盒按原版规则重算（该骨骼所带顶点在其绑定坐标系里的 AABB；按此重算 p501 / p505 的 74 根、p506 的 90 根蒙皮骨骼，与原版差 < 0.5 mm，bounded 标志一致）。
5. 打包：4.1 的 TEXTURE / HD-TEXTURE 成员按原存储字节放在模型之前（`insert_member` 的加载顺序约定），模型 CMPL 压缩；战斗 SGO = 底 SGO 只换 `animation_model[0] = [新 MRAB, 本体, [[lod1,15],[lod2,30]]]`；菜单 SGO = 底菜单 SGO 只换 `animation_model[0]`。CAS、布娃娃 SHKT、MAB 挂点等全用 EDF6 原版（它们只认 EDF6 骨骼名，全部保留）。

### 骨骼对照（例外之外全部按名字自动配对）

共同例外（`COMMON`）：`otherFinger0..2_l/r → middle0..2_l/r`（4.1 外侧三指是一条链）、`kubi → head`（4.1 的 kubi 带着整个头，EDF6 拆成 kubi / head）。

| 兵种 | 底 | 自动配对 | 插入的 4.1 独有骨骼（→ 父） | 并入 | 摆姿势转动（°） | 摆完最大关节误差 |
|---|---|---|---|---|---|---|
| 游骑兵 | P505 | 39 | armArmor0/1_l/r→jowan0，footArmor_l/r→sune，waistPorch_l/r→koshi（91 骨） | — | otherFinger0 10.3、otherFinger1 3.3 | 3.2 cm（外侧三指） |
| 空降兵 | P508 | 39 | armArmor0/1_l/r→jowan0，radar0→mune→radar1→radar2→radarTop，backslide→mune，neckCover→mune（85 骨） | — | 同游骑兵 | 3.2 cm |
| 飞翼 | P506 | 45 | — | 34 根：booster_*、breast、skirt_f/b/l/r→mune/koshi，shoulderArmor、aux_arm→jowan0，armArmor→kawan2，footPanel / footJoint→ashi（99 骨） | jowan0 20.5、te 22.0、otherFinger0 26.3、kawan0 3.7 | 6.0 cm（肘：4.1 前臂更长） |
| 剑兵 | P507 | 33 | frontArmor_over / bCoverT / bCoverU / booster→mune，frontArmor_under→hara0，armArmor0_l/r→jowan2，skirt_l/r→koshi（110 骨） | — | te 12.5、thumb0 14.8、jowan0 4.2、kawan0 4.0 | 5.1 cm（拇指） |

剑兵例外表另有 `backWeapon(Joint)_l ↔ _r`（两套骨架左右互换，`0.726 m` 的「同名」差距就是它）；这几根没有顶点权重，目前不影响网格，留着给以后。

完整报告（每根配对、插入、并入、转动、误差）在 `edf41port/outfits.json` 的 `classes[].report`。

### 离线验收

- `outfit41.check_archive`：重新序列化逐字节一致、贴图在模型前、kind 3 骨骼 inverse bind = 绑定逆、权重和为 1、索引不越界、depth_delta 规则——四个兵种全过（selftest `edf41_outfits_shipped`）。
- 骨骼名对账：`tests/outfit41_native_audit.py`（有游戏时）核对新 SGO 与底 SGO 除 `animation_model[0]` 外完全相同，所以 CAS / SHKT / MAB 引用的骨骼名都在。
- 可复现：`edf41_outfits_reproducible`（本机有 4.1 与 EDF6 时）重新生成与提交的字节一致。
- 渲染（`model_view` + `outfit41.clip_locals`，EDF6 CAS 的局部变换；先用原版 p505 验证了四元数约定）：`C:\Users\wrds\.claude\jobs\f71bcf0d\tmp\outfit_out\`
  - `edf41_ranger_poses.png`（绑定 / stand_assault / run_f_assault / stand_sniper）、`edf41_ranger_hand_r.png` 对照 `stock_ranger_hand_r.png`、`edf41_ranger_head.png`、`edf41_ranger_legs.png`、`edf41_ranger_lods.png`
  - `edf41_airraider_poses.png`、`edf41_wingdiver_poses.png`、`edf41_wingdiver_arm_r.png` 对照 `stock_wingdiver_arm_r.png`、`edf41_fencer_poses.png`
  - 自查结论：网格连贯，头 / 手 / 腿随动作正确，握枪手型与原版相近；飞翼手臂在 EDF6 绑定姿势下与原版同角度。

## 5. 已知还原度损失

- 4.1 的装甲片、裙甲、腰包、雷达、推进器、翅膀：刚性跟随父骨骼（EDF6 动画不驱动它们；4.1 里它们本来就多半只是挂件）。飞翼的推进器不会像 EDF6 原版的 booster5b 那样随飞行摆动；飞翼裙甲不摆。
- 无口型 / 表情：4.1 脸没有 mouth / joe 骨骼权重。
- 颈部枢轴：4.1 的 kubi（带头）改挂 EDF6 的 head，转头的枢轴比 4.1 高约 1.6–2 cm、靠前约 2 cm；EDF6 的 kubi 只带动 head，不直接带顶点。
- 外侧三指（中 / 无名 / 小指）同一条链，跟 EDF6 的中指走。
- 飞翼肘部与剑兵拇指的关节在摆姿势后仍差 5–6 cm（两作骨长不同，管线不拉伸网格），大幅弯曲时可能轻微变形（离线渲染看不出明显问题）。
- LOD：原版 P505 / P508 的 SGO 不带 LOD 表，新 SGO 按 4.1 / EDF6 飞翼与剑兵的写法加了 `[[lod1,15],[lod2,30]]`。AssultSoldier 读 LOD 表已被移植的 4.1 友军证实（`edf41port/objects` 的 `AIARMYSOLDIER_*`），Engineer 类未证实（实机清单）。
- `MAX_BONES = 126` 是「原版最大骨架」的保守上限，不是游戏的已知硬限制。

## 6. 联机（已实现）

- 发给游戏网络的始终是存档里的原版外观值（记录 `+4`），任何一端都不会越界。
- 4.1 外观经 EDF6Coop 成员属性同步（`src/coop_member_attribute_api.h`，v1）：每个本版成员在房间里发布 `EDF6X_OUTFIT41 = "1;<选了><配合任务或未解锁>"`（各 `0`/`1`），值变化时发布：1P 在弹窗里选择后立即发布；另外每 0.5 秒最多一次，从房间界面的帧（`room_ui.cpp` 的 HUiRoom / HQ OnUpdate 包装，不受房间菜单开关影响）与 HQ / 房间 3D 视图的消息（`RoomLoadout=0` 时 room_ui 什么都不装，这条路仍在）检查一次，读档、通关解锁后进 HQ 就会更新。EDF6Coop 保留已接受的值，之后进入的房间都会发布。同一时机也读一次这个键，让 EDF6Coop 从此开始关注它（Coop 从第一次读起才收这个键的值）。
- 接收方在会话预载 `0x59DD27` 遇到远端成员：成员 `+0x48` → `EDF6Coop_ResolveMissionPlayerPuid` → EOS id → 成员属性快照里找这名成员的值 → `Wears(选了, 配合任务或未解锁, 本机的 4.1 任务包判断)`；建人照抄预载的决定（§2）。只传标志不传路径：接收方自己检查 Mods 里有没有这个兵种的文件，没有就原版。
- **版本不同**：没有这个值（旧版全军出击、没有成员属性的旧 EDF6Coop）或值不是本版格式 → 该成员在本机显示原版外观，日志写明原因，不会错乱或崩溃。另外 `support_protocol.h` 新增扩展位 `kExtOutfit41`（本版每个 hello 都声明），房间版本提示（`version_notice.h`）在有人缺它时写「本房间不可用：4.1外观（其他人看到原版外观）」。全军出击联机本来就要求匹配版本的 EDF6Coop（`mod_room.cpp RequireCoop`），本版再加一条：EDF6Coop 必须导出 `EDF6CoopGetMemberAttributeApi`，否则建房 / 进房被拒并弹窗说明「EDF6Coop 缺少成员属性接口…版本过旧」。EDF6Coop 不需要改（成员属性 v1 与 `EDF6Coop_ResolveMissionPlayerPuid` 已有）。
- 时序：EDF6Coop 发布扩展值最多每 2 秒一次，其它成员每秒读一次；在 HQ / 房间里改了选择后 3 秒内就出击，别人可能还按旧值建你的模型（各端仍自洽、不崩，下一次任务就对）。

## 7. 实机验证清单

已做（2026-10-18，后台 autopilot `drive.py run edf41:0 0 60`，DLL sha256 `0fa01f78…af85`，4.1 外观文件与 `Player1=1` 的状态文件 `--place`，测后逐字节还原）：日志 `OUTFIT41 battle=6/6 menu=3/3 stock items=5/5 popup=1`、`OUTFIT41 preload: player 1 class 0: EDF4.1 outfit (chosen 1, mission outfit or locked 1, EDF4.1 pack 1, files 1)`；4.1 本篇第 1 关里游骑兵是 4.1 外观（截图：头盔面罩、臂甲、腰包），跑动正常，60 秒无崩溃（PERF 60 fps）。该存档本身「配合任务或未解锁」也为真，所以 4.1 包默认规则在这次也成立，但没有单独验证 `Player1=0` 的情形。下面其余各项未做：


1. 安装后 HQ 兵种界面 → 外观：出现第 6 项，文字随游戏语言（简中「绝望阴影再袭」…）；选中后 3D 预览立刻换成 4.1 外观；再开弹窗光标在这一项。换兵种后仍是 4.1 外观（按玩家）。
2. 选任一原版项：预览回到原版，`EDF6VehicleCrew.outfit41.ini` 的 `Player1` 变 0；存档外观值不变（卸载插件后读档是原版外观）。
3. 四个兵种各进一次离线任务：玩家是 4.1 外观、动作正常（站立、跑、跳、射击、换弹、投掷、飞翼飞行、剑兵冲刺、空降兵背包）、布娃娃倒地、LOD 远近切换（尤其空降兵 Engineer 类）、改色有效。
4. 4.1 任务包：外观选「配合任务」时 HQ 预览与任务里都是 4.1 外观；选 EDF6 士兵时是 EDF6 士兵；EDF6 本篇里「配合任务」照原版。
5. 分屏双人：2P 的弹窗也有这一项，2P 选了只 2P 穿。
6. 日志：`OUTFIT41 battle=6/6 menu=3/3 stock items=5/5 popup=1 files … chosen=…`，任务开始时每名玩家一行 `OUTFIT41 preload: …` / `OUTFIT41 online preload: mission player N …`；建人后无崩溃；删文件后自动回到原版（文件缺失时不提供选项）。
7. 联机（两台，都装本版）：A 选 4.1，B 看到 A 是 4.1 外观；4.1 任务包里两人都「配合任务」时互相都是 4.1。B 装旧版：B 看到 A 是原版、A 看到 B 是原版，A 的日志写 `tells the room nothing of the EDF4.1 outfit`，房间出现版本提示。
8. 与 EDF6Coop 同装：`OUTFIT41` 的调用点没有被其它钩子占用（日志无 `not redirected`）。
