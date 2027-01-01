# 整备画面（armory）逆向笔记

EDF.dll TimeDateStamp `0x678CCB46`，地址均为 RVA。证据等级：**H** = 反汇编 / 已有实测直接支持；**M** = 由调用关系推断、未实机看；**L** = 推测，需要实机确认。

本文件对应 `docs/plans/plan-2026-11-24-ui-rewrite.md` 阶段 2（界面框架）与阶段 1 的运行时部分（整备方案的读写与切换）。代码：`src/armory.cpp`（游戏侧）、`src/armory_logic.h`（状态机）、`src/armory_skin.h`（几何）、`src/armory_draw.cpp`（绘制）、`src/armory_presets.cpp`（方案）、`src/player_slots.h`（玩家槽位规则）。

## 1. 画在哪里：两个画面的 Draw 槽

| 画面 | vtable | slot 2（Draw）槽地址 | 原版函数 | 等级 |
|---|---|---|---|---|
| `ui::HUiHQMain`（离线 HQ） | `0x1804DD8` | `0x1804DE8` | `HUiBase::Draw 0x7FA970` | H |
| `ui::HUiRoom`（联机房间） | `0x180AC40` | `0x180AC50` | `HUiBase::Draw 0x7FA970` | H |
| `ui::HUiHQCurrentStatus`（原版兵种 / 装备面板） | `0x1801168` | `0x1801178` | `HUiBase::Draw 0x7FA970` | H |

- vtable 由 RTTI 确认（`vtable[-1]` 的 CompleteObjectLocator → `.?AVHUiHQMain@ui@@` / `.?AVHUiRoom@ui@@`），离线审计 `tests/armory_native_audit.py`（ctest `armory_native`，`EDF6_NATIVE_DLL`）逐项核对本节与 §2、§4 的地址。H
- 两个画面都没有重写 Draw，槽里都是基类的 `0x7FA970`（入口字节 `48 89 5C 24 18 48 89 74 24 20 55 57 41 56 48 8D` 作为签名检查）。插件读槽里**当前**的值并链在它后面（别的插件可能先挂了）。整备画出来的那一帧**不调**原函数，只做它的第一步 `0x7FA9A0`：`movzx eax,byte [rcx+15Ch]; mov rbx,rdx; mov [rcx+15Dh],al`（把「显示」标志抄到「已画」，它的更新会读；签名 `kDrawnSig`），其余（`0x7EC790` 画本画面的布局树：HQ 主菜单按钮「选择任务 / 确认战历 / 游戏设置、操作说明书 / 系统设置 / 返回标题」与说明行「选择任务，开始游戏。」都在这棵树里）不画；整备没画出东西的帧（无视图 / 设备）照常调原函数。原先是先调原函数再画整备，整备给 3D 预览留的洞里就透出原版菜单（2026-11-29 反馈「原版的东西还是在后面」）。与 `ui_chrome.cpp` 不画 `HUiMainFrame` 同一做法。H（代码 / 汇编）；实机 L
- **兵种面板是独立的顶层窗口**：脚本的本部和房间流程都先建 `lyt_HUiHQ3DModel.sgo`，它的构造函数 `0x8782C0` 再为每个本地玩家建一个 `lyt_HUiHQCurrentStatus.sgo`（`0x87861E`，全 DLL 唯一一处；设计坐标 (1389, 620)，370x289）。它画在本部 / 房间之前，所以只不画 `HUiHQMain` 时，它仍会从整备的半透明底下透出来（2027-01-01 实机截图）。现在接它的 Draw 槽：整备是本部 / 房间的画面时不画，只抄「已画」标志；原版子画面（战历、设置）盖着时、`Enabled=0` 或显卡画不出整备时照原版画。在线大厅的流程不建它。H（汇编）；实机 L
- OnUpdate 槽（`0x1804DE0` / `0x180AC48`）与析构槽沿用 `docs/re/room-ui-re.md`，由 `room_ui.cpp` 挂；整备的生命周期跟随它们（§3）。H

## 2. 绘制上下文（与世界地图共用的约定）

- Draw 的第二个参数（ctx）`+8` 是 `ID3D11DeviceContext*`（`0x113E928: mov rcx,[rcx+8]`），`+0x398` 是当前视口 `int[4]` `{x, y, w, h}`（`0x113E90B: movups [rcx+398h],xmm0`，后面 `+0x3A8` 是 `float minZ, maxZ`）。两处在同一个视口设置函数 `0x113E8F0` 里：存好视口后 `0x113E984 call [rax+160h]` 即 `ID3D11DeviceContext::RSSetViewports`（vtable 第 44 项）。两处都在安装时按字节核对，不符则整备不安装（日志 `REFUSED`，房间 / HQ 不再能打开整备，不退回旧对话框）。H（`worldmap.cpp` 已在实机用同一约定画选关地图）
- 整备在视口里按设计分辨率（`ui_gpu` 的 Painter，1920×1080 等比）铺满整个视口；鼠标坐标经 `::worldmap::ClientToDesign` 换算到设计坐标。H（同世界地图）
- **整备画在画面自己的 Draw 之后**；在它之后绘制的东西（EDF6Coop 的叠加文字、游戏的弹窗）仍会画在整备上面。`HUiMainFrame` 的顶栏 / 底栏由 `uichrome::CoverStockFrame` 在本部 / 房间显示的每一帧盖掉，整备没画出来的帧也一样。H（代码）
- 绘制线程：Draw 在渲染时调用，与 UI 线程（OnUpdate）不一定是同一线程。UI 线程每帧把 `View` 发布到 `published`（`viewLock`），Draw 侧拷贝成 `painting` 后在 `gpuLock` 下画。M

## 3. 输入所有权与生命周期

- 打开：`room_ui.cpp KeepArmory`，没有玩家可见的入口或开关。F2（`RoomLoadoutKey`）/ L3+R3（`RoomLoadoutButton`，经游戏的手柄表读取）等同首层返回：开 / 关系统菜单。2026-10-19 到 2027-01-01 之间画面菜单里有过一个原生「整备」按钮，已删（见 `docs/re/room-native-menu-re.md`）。H
- 打开期间，以及关闭后关闭键仍按住时，`room_ui.cpp` 用把 `ctx+8`（有效的 `UiInput*`）置空的 ctx 副本调用画面的 OnUpdate：游戏自己的「不是输入所有者」状态，网络、成员、聊天照常运行。H（与旧菜单相同的机制，已实机用过）
- 整备自己读输入：键盘（`edf::AsyncKey`，游戏在前台且地图没占用按键时）、鼠标（窗口子类化拿滚轮和字符，只在需要输入文字时）、第一个 XInput 手柄。M（未实机）
- 关闭时机：
  - 自己的键（Esc / B / 关闭键）；
  - 画面失去输入（`GetInput 0x8DAD00` 用真实 ctx 返回空：游戏弹窗、子画面、过场）——此时各页 `Commit` 后关闭；M
  - 画面对象换了或其析构函数跑了（`RoomGoneHook` / `HqGoneHook` 调 `armoryui::ScreenGone`，Draw 侧立刻不再画在它上面，并释放 GPU 资源）；H（析构钩子本身见 `docs/re/room-ui-re.md`）
  - 任务开始（`ResetRoomUi` → 下一帧 `ForgetMenu` → `armoryui::Forget`，不提交；同一个画面对象跨任务保留时算没开过，那一帧就重新打开，不等输入）；`Enabled` 运行中改成 0（`Off`）；显卡画不出整备（`gpuBroken`，原版画面和它的输入一起还回去）。H（代码路径）
- 整备是本部和房间自己的画面（2026-12-22 取代「每个画面对象自动打开一次」）：玩家反馈「这个页面还是会出现。」，原因是旧做法只开一次，地图按普通返回、关掉整备之后就露出原版本部。现在 `room_ui.cpp KeepArmory` 从画面第一帧起保持打开，原版布局不画（`armory.cpp` 的 Draw 链）也收不到输入；首层返回开系统菜单，由插件替玩家按下原版按钮；弹窗和子画面盖上来时整备在下面等。H（代码路径，`tests/room_ui_wiring_guard.py`）；实机 L
- 2027-01-01 又有「我又回到原版的房间页面了」：ini 里留下了 `AutoSortiePrep=0`（很可能是测试放的临时 ini 没有还原；那个漏洞已补，具体哪一刻写进去的没有查到）。两个开关 `AutoSortiePrep` / `RoomLoadout` 退役，原版菜单只剩两种情况会出现，且都是整个画面原样：本版地址核对不上（日志 `REFUSED`），或显卡画不出整备。接管按画面分别判断（`armoryui::SetHome(hq,room)`）：某个画面的 OnUpdate 没接上（旧版 EDF6Coop 还没加载时的房间）就只有它保持原版，不会出现既不画原版也没有整备的空画面。安装结束就先设一次，第一次 Draw 早于第一次 OnUpdate 也不露原版布局。H（`tests/room_home_runtime_test.cpp`）；实机 L
- 切任务包的那一帧，本部的 OnUpdate 要读到自己的输入（`pack_switch.cpp HqUpdate`），被替换的旧本部收尾时则完全没有输入；给当前本部的是按键全部去掉的输入副本（`worldmapui::CopyStripped`），看不见的焦点按钮不会被还按着的键触发。H（代码路径）
- 原版整备页（`lyt_HUiHQSoldierSelect.sgo`）的创建处只有三类：本部布局 `LYT_HUIHQMAIN` 的 `ButtonGotoSelectArmy` 与分屏的 `ButtonGotoSelectArmy2P_1/_2`；`HUiRoom::OnRequest_Equipment` `0x8FC020`（注册处 lea `0x8F2F9B`）；`HUiLobby::OnRequest_Equip` `0x8EC020`（lea `0x8E3C9A`）。`lyt_HUiHQWeaponSelect.sgo` 只从兵种页里面进。本部的按钮不画不响应，房间和大厅的两处 lea 改指整备。任务失败、重试、暂停的布局里没有整备入口。H（静态）

## 4. 整备方案：写玩家装备与支援配置

- 方案文件：`EDF6VehicleCrew.presets.ini`（与插件 ini 同目录），每次修改整份原子替换（`ReplaceFileAtomic`）。文件读不出或格式坏：整本视为空且拒绝一切修改，不覆盖原文件。H（代码）
- 切换方案：
  1. 支援键：`loadout_preset.h SwitchEdits` 算出要改的 `SupportPreset_*` / `SupportVehicle_*` 等键，一次 `SaveSupportLoadouts`（全成或全不成，逐值用插件自己的解析器校验，然后重载配置），再启动变体生成器。H（代码，与旧菜单保存同一路径）
  2. 联机：`room_sync.cpp` 每次 tick 编码 `SupportCfg()` 发布本机成员配置，重载后下一次 tick 自然带上新配置，不需要额外调用。**M**（代码路径，未实机看房间里其他成员收到）
  3. 玩家兵种与武器：`player_slots.h PlanWrites` 先按名字筛（武器表里**按名字找得到**：`FindRow 0xE1BA0`，表 = `GS+0x130`，`+0x188` 非零表示已载入；**已拥有**：武器记录 flags bit 0；**该槽接受该类别**），再逐兵种交给 `wequip::SetClassSlots`（`weapon_equip.cpp`，GS+0x6E98 的唯一写入者，按原版规则再判等级上限与重复，重复按写完以后判）写 `GS+0x6E98 + 兵种*0x18 + 槽*4`，最后 `wequip::SetClass` 写 `GS(0x20B2890)+0x6E90`；被拒的槽保持原值并记日志。然后对新兵种的槽 0..3 调 `roompreview::ShowPlayerWeapon`（消息 4 的唯一发送者）。行号写入位置与原版武器选择 `0x7DD8AB` 写的是同一处。H（地址 / 代码）；写入后 HQ / 房间里的玩家模型是否立即反映：**M**（消息 4 只在视图正显示该兵种时发；兵种变了视图是否重建未知，L）；存档脏标记：原版确认路径上没有（`weapon-select-re.md` §3.6），装备随游戏自己的下一次存档写盘。M
- 全部在 UI 线程（OnUpdate 帧内）执行，与原版武器选择写这些字段的线程相同。M

### 4.1 护甲（出击时用多少点）

- 原版界面 `HUiHQArmorLimit`（vtable `0x18005C8`）的入口在原版选兵种界面里，那个界面的入口去掉后就没有地方能调护甲。「护甲与外观」抽屉最后一行补上：最大 / 80 / 60 / 40 / 20% / 最低。
- 与原版写同样两格：`GS+0x6E44 + 玩家*10 + 兵种`（1 = 固定点数，0 = 用最大）和 `GS+0x6F88 + (玩家*0xF98 + 兵种)*4`（点数），对照 `0x87AF40` / `0x87B050`。拥有的点数在 `GS+0x6E68 + 兵种*4`，血量由 `0xDE250(GS, 兵种, 点数)` 算。H（汇编）；实机 L
- 联机时点数随出击装备记录 `0x78EC3D` 发出，房间的护甲上限照旧再截一次。M

## 5. 未验证 / 待办

- 以上运行时行为**全部未实机测试**（本阶段只做了离线构建与离线测试）。
- 没有页签了（2026-11-28 重做，[plan-2026-11-28-armory-redesign.md](../plans/plan-2026-11-28-armory-redesign.md)）：出击准备是一个枢纽（`armory_nav.h`），武器 / 小队 / 载具 / 外观是从卡片打开的抽屉（顺序见 `armory_tabs.h`）；出击（≡ / Space）在本部打开选关地图，房间里房主出击、客人准备。顶栏 / 底栏走 `ui_chrome`（与地图同一套），顶栏右侧写下一关（任务名 · 地名 / 难度，房间里是房主选的关）。
- 武器页（阶段 5，`weapon_page_logic.h`，离线测试 `weapon_page_logic_test`）：列表列 = 兵种分页（Z / C、LT / RT）下每槽一行；中间列头两行是类别标签（A / D、右摇杆左右，或点）与来源开关 EDF6 / EDF5 / EDF4.1 + 搜索框；下面是系列折叠的武器列表（「▸ 系列 持有 n/m Lv a–b」，超上限 / 未持有 / 重复的灰显）；详情列上方 7 行（设计坐标 {1328,130,1792,530}）留洞给 3D 预览（`Page::Hole` → 背景菱形与面板绕开它画，`roompreview::SetViewPlacement` 把玩家模型放进去，镜头「正面」），下面是装备 / 展开、收藏、来源、显示未持有、只看收藏与属性对比（目前只有等级，▲▼）。确认即写 GS（同原版，无「保存」步骤）。光标所指的武器经 `ShowPlayerWeapon` 让玩家试拿，换槽 / 离开本页时换回已装备的。收藏存 ini `[VehicleCrew] WeaponFavourites`（逗号分隔的武器 id）。
- 搜索**没有屏幕键盘**：键盘按 Tab（或点搜索框）直接打字（窗口子类化拿 WM_CHAR，与方案改名同一路径），Enter 保留、Esc 清空、Backspace 删字；手柄用首字跳转（PgUp / PgDn，右摇杆上下）在列表里按名字首字循环跳。匹配不分大小写与全半角，片假名 = 平假名。
- 新增按键（`armory_logic.h Key`）：`kAltPrev / kAltNext`（A / D，右摇杆左右）、`kJumpPrev / kJumpNext`（PgUp / PgDn，右摇杆上下，阈值 16000）、`kSearch`（Tab）。这些只给页面（`Page::Key`）用，框架本身不处理；页面拿走的键当帧不再给框架。
- 3D 预览留洞未实机：HQ 画面自己的布局树已不画（§1），但它之外在整备之后画的东西（弹窗等别的 UI 对象）仍可能盖住洞；洞只在看**当前兵种**时留（视图只能显示当前兵种的玩家模型）。L
- 离线 HQ 按 GS+0x14FF4 判断本机双人，切换编辑目标后按玩家索引读写个人装备和外观。两套撤销历史和当前方案号（Current / Current2）独立，共用的支援配置被另一位改动时重建历史。预览按视图 +0x2AC 选择玩家，旧视图在自己的更新中恢复。联机房间和世界地图的任务方案仍指向 GS 玩家 0。
- 3D 预览：武器页（玩家本人模型拿着光标所指的武器，放在详情列的洞里）与支援编成 / 载具页（中栏视口，§6）。三页共用原版那一个视图，放置只由 `room_ui.cpp DrivePreview` 按 `armoryui::PreviewWanted` 设 / 清（`own` = 玩家本人模型、不挂 override；此时 `TickPreview(false)`，与武器页原先的行为一致），各页不再自己调 `SetViewPlacement` / `ClearViewPlacement`，避免切页那一帧互相清掉。H（代码）；实机效果 L（未实机）。
- 武器页的洞在预览钩子没装上（`InstallPreviewHooks` 失败）时仍然留着，洞里没有模型、露出 HQ 画面。L（代码推断，未处理）
- 旧菜单单位页标题里的状态行（保存结果、生成器进度、房间同步、房主设置、PvP 等待）整备里还没有显示位置。

## 6. 支援编成 / 载具抽屉（阶段 3；数据与编辑 `src/support_edit_logic.h`，抽屉 `squad_view_logic.h` / `hardpoint_view_logic.h`）

- 数据：打开整备时拷一份 `room_ui` 刚从 ini 读的 `roommenu::Menu`，两页共用（`sp::Model`）；编辑一律走 `room_menu.h`（`detail::Change`、`AddSoldier`、`Materialise`、挂载增删），与旧菜单同一套解析 / 校验。H（代码）
- 保存：每页 `Commit` 只写**自己那页**改过的单位（`CollectSave` → `roomui::SaveItems` → 按页过滤），一次 `SaveSupportLoadouts`（全成或全不成），成功后 `StartVariantGeneration`，与预设切换同一路径（`armory.cpp SaveSupport`）。没有保存对话框：抽屉关闭（或切方案 / 存方案 / 撤销 / 出击之前，`armory_nav.h CommitView`）时提交，写不进就留在抽屉里并写明原因。方案是快照：当前与方案不同标「已修改」，由玩家「更新」或「另存」，可撤销。预设切换后两页从 ini 重读（`sp::Reload`）。H（代码；离线测试 `support_edit_logic`）
- 开火键列：喷气机 / 直升机等的挂载显示「随主武器循环」，坦克的显示「随主炮」，依据 `docs/notes/multi-weapon-keys.md` 的默认 `key=0`（挂载跟主武器循环）。**M**：那份表里把部分挂载映射到额外键 3～6 / 副扳机的车型（派生种类 `<KIND>_K<key>`）在本页**没有区分**，仍显示默认文字。
- 3D 视口：`room_ui.cpp DrivePreview` 每帧问 `armoryui::PreviewWanted`，变了才 `ShowPreview` / `SetViewPlacement`（相机为页面当前视角预设），否则 `HidePreview` + `ClearViewPlacement`。页面在视口处给 `Build` 留洞（`Hole`），模型在 3D 阶段画在所有 UI 之下。H（代码）；模型是否确实出现在洞里、位置 / 大小是否对：**L**（未实机）
- 视口的限制（代码事实，H）：
  - 原版视图一次只显示**一个模型**：小队页显示选中的那名士兵，不能 4 人同框；视口左上写明「只显示选中的士兵」。
  - 每个支援载具机体都有统一模型文件（`docs/re/unified-model-re.md` §3.1）：预览战斗会刷出的那个文件（有配置用 `EDF6VC_LO_*` 变体，否则基础文件）。配置刚改、还没生成文件时视口显示「这套配置的模型还没生成」。乘员行显示乘员士兵。
  - 挂载**不画在模型上**（菜单渲染器只挂 WeaponTable 行），视口里用文字列出挂载。
  - 地面橙环与机甲 6 个槽位标注是 2D 叠加，位置由 `rp::Place` 投影原点算出：与模型是否对齐 **L**（未实机）。
- 联机规则面板（右上「我的呼叫 / 房主规则」）：**规则取自房主**（2026-11-24 起，`feat/ui3-hostrules`）。H（代码）
  - 为什么是房主的：能不能叫由房主裁决（`support_dispatch.cpp` `Plan` 用房主自己的 `SupportCfg().Enabled` 拒绝，客人的请求都经房主规划）；价格是 pt × 房主的 `SupportPtScale`（`support_points.cpp`：pt 池由房主保管，客人的 `SupportPointsPrice` 用房主经 SPTS 发来的 scale，但那是任务内的通道，房间画面里没有）。
  - 怎么传：房间字 `EDF6X_AF_ROOM`（`host_settings_logic.h`）升到 **v4**，在 v3 后追加 `d=<SupportConfig::disabled 的 64 位掩码，1..16 位大写 hex>` 与 `p=<SupportPtScale 的 float 位模式，8 位大写 hex>`（按位传，客人算出的价格与房主扣的完全一致）。新特性位 `kFeatHostRules=0x800`。解析严格：v3 字、缺字段、scale 不在 0..100 / NaN 一律整字作废。
  - 预算：最长字 `kWordLongest`=113 字节（含 NUL）≤ `kWordMost`=128；`room_sync_logic.h` 的 `static_assert` 把它和 `kConfigBudget`(3800)+`kHaveMost`(40)+`playerveh::kValueMost`(128) 一起算进 Coop 的 4096 字节总预算（正好 4096）。`room_sync_test` Budget 用最长配置行 + 最长房间字实测不被拒。
  - 取值（`DecideSupportRules`）：离线 / 房主 → 本机 ini；客人且已收到房主的字 → 房主的；客人未收到 → `known=false`，面板显示「正在等待房主的规则」、不灰掉任何单位，**不拿本机 ini 顶替**。`armory.cpp` `FillRules` 每帧从 `SupportRulesInEffect()` 刷新（房间帧先跑 `HostSettingsRoomTick`），价格用 `support_points::Price(pt, scale)`。
  - 房间协议 15 → **16**（`mod_room.h`）：v3 读者会整字拒收 v4，旧版客人的招募 / 掩护 / 开镜散布会退回本机 ini，所以旧版不能进房（全员同版本，AF_PROFILE 公告所需协议）。
  - 仍只是**显示**：客人本机的提前拒绝（`support_dispatch.cpp` `Request` 里 `SupportCfg().Enabled(index)`）和打击（strike）的停用检查仍读本机 ini；真正的裁决在房主。要把客人本机的提前拒绝也改成房主规则，需另改 `support_dispatch.cpp` 并补 `support_dispatch_test`。
  - 需实机确认：客人进房后 1–2 秒内面板从「等待」变为房主规则；房主改 ini 保存后客人面板跟着变；房主 `SupportPtScale=0` 时客人显示价格 0。
- 小队页签（第 1/2/3 小队）：鼠标点击，或按 A/D、右摇杆左右（`kAltPrev/kAltNext`，`squad_view_logic.h SquadView`）切到上 / 下一小队的第一名士兵（循环）。底栏键由抽屉的 `Hints` 给（`ui_chrome`）。视角预设由抽屉的视角按钮切换（`sp::Viewport::Cycle`）。H（代码）
- 载具页「开火键」列（`sp::PylonFireKey`）：挂载码 1..10 对应的武器文件 `EDF6VC_<NAME>_<发数>.SGO` 按 `StoreSpecOfPrefix` 取 `StoreSpec::fireKey`；支援坦克上 3..6 显示「开火键 n：键盘键 / 手柄键」（本机 `VehicleFire<n>Key/Button`），其余显示「随主炮（切换键 切换弹种）」；战机（`jet_combat.cpp` 不看 fireKey）总是「随主武器（切换键）」，切换键 = `PlayerJetSwitchKey` / LB。目前 stores.inc 里挂载用的文件 fireKey 全是 0，所以实际都显示切换键。H（代码）
- 游戏强制收走整备画面（失去输入 / 换画面 / 选关对象析构）时**写入**抽屉里的修改（`CommitEdits`，与关闭抽屉同一条提交路径，记日志）；写不进时修改留在页上不丢，下次打开在提示栏说明原因（`armoryEditsUnwritten`）。H（代码）
- 状态条（`ar::StatusLines`，提示栏下最多 4 行，警告为红）：房间开始被挂起（`RoomSyncStartHeldLine`）、PvP 等待、上次保存结果、生成器状态（500 ms 读一次状态文件）、房间同步行、房主设置行。H（代码）
- 房间里开始任务的闸门（`room_pvp.cpp StartGate`）：先 `RoomSyncAllowsStart`（`room_sync_logic.h HoldOf`：成员配置在路上 / 本机或成员生成中 / 成员核对清单 → 等待；本机或成员生成失败 / 无生成器 / 成员无预同步 / 房间清单读不出 → 失败，同样挂起，由同步行说明原因；仅超出房间上限的文件「按原版出动」与成员配置读不出「按默认」不挂起），再 PvP 锁。整备或地图切方案后 `RoomSyncNudge` 让下一次 Tick 立即重算。M（未实机：StartGate 与 room_ui 的 TickRoomSync 被假定在同一线程）

## 7. 皮肤（UI look，2026-11-29，「ui风格换成原版风格吧。并且支持根据任务调整颜色，bgm之类的」）

- **一张皮肤表**：整备、共用的顶栏 / 底栏（`ui_chrome_logic.h`）和选关（`worldmap.cpp`）共用 `src/ui_skin_logic.h`，纯逻辑，离线测试 `ui_skin_logic_test`。
  - 表的下标是配色 0 / 1 / 2 和背景层 0..3，都来自任务行的第 7 列（`ThemeOf`，映射见 `docs/re/worldmap-select-re.md` §12.2）。
  - `PaletteOf(set)` 给出面板、行、强调色、按钮、顶栏 / 底栏的颜色。
  - `kTextures` 是原版贴图表：窗口 `WINDOW09_COMMON`、按钮 `BUTTON02_MAIN`、光标 `CURSOR01`、格子 `WEAPONSEL_CELLBASE`，各有基础 / .B / .C 三套。
  - `Slices` 负责切片：窗口和格子用 9 宫格，按钮和光标用 3 段。
  - 整备按这张表映射成 `armory_skin.h`，离线测试 `armory_skin_test`。
- **贴图来源**：安装器 `tools/ui_skin.py` 从 Root.cpk 取出原版贴图，写成 `Mods/Plugins/EDF6VehicleCrew.uiskin.bin`，归属登记 owner `ui_skin`；卸载时删除，发布包里带着这个工具。两边一致由 `tests/ui_skin_guard.py` 守卫。文件缺失时记一行日志，部件不画，不做替代。
- **跟哪一行**：
  - 整备跟当前任务行（`worldmapui::CurrentMission`，即 GS+0x48）。`FillLook` 每次发布时把这一行的配色写进 `uiskin::Current()`；整屏底色是 `ScreenBase(bg)`，窗口半透明，能透出 HUiBG 那一层。
  - 行变了（进整备时，或房间里房主换了关），插件调一次原版 `worldmapui::ShowMissionLook(row)`：先 `0x840A30(row)`（HUiBG 层 + UI 消息 0x14），再 `0x8406E0(row, 1)`（BGM 淡入）。这和 HQ 主菜单打开时在 `0x89F2DF` / `0x89F2E8` 的调用一样（H 静态，审计核对调用点和参数）。
- **音效**：`armory_logic.h` 把每帧输入归成 `Cue`：取消、确认（含鼠标左键、出击键）、移动（方向键、滚轮），再由 `worldmapui::Sound` 播放原版 `カーソル移動` / `決定` / `キャンセル`（`0x7B2860`，见 `docs/re/worldmap-select-re.md` §12.3）。整备完全接管输入，原版不会再放一次。
- **字体**：原版菜单字体（`src/ui_text.cpp FaceFor`，同 `docs/re/worldmap-select-re.md` §12.2）。
- **推断 / 未实机**：
  - 按钮和光标的 3 段切法、各部件边距（按贴图 alpha 外接框量的）是近似，没和原版逐像素比对。
  - 进整备时 BGM 是否重新起头：原版 HQ 打开时已切过同一行，`0x8406E0` 对同一首是否是空操作，未知（M）。
  - 房间客人这边，房主换关后是否也切了 HUiBG / BGM，未知（M）。
