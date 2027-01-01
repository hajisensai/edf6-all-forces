# 选关界面换成世界地图：`ui::HUiHQMissionSelect` 静态逆向（2026-11-11）

EDF.dll TimeDateStamp `0x678CCB46`，地址均为 RVA。工具：`tools/edfre.py`（capstone + RTTI），布局用 `pylib/cpk.py` + `pylib/sgo.py` 从 Root.cpk 读。
可信度：H = 反汇编逐条确认；M = 由调用方式 / 数据流推断，未进游戏；L = 猜测。
前置结论（类、构造、显示列表、确认回调）见 `plan-2026-11-10-worldmap.md` §4，本文不重复，只补「照着实现」需要的部分。

## 0. 一页结论

| 问题 | 结论 | 级别 |
|---|---|---|
| 1 绘制时机 | 换 vtable `0x18052E8` **槽 2**（`HUiBase::Draw 0x7FA970`，槽地址 `0x18052F8`）：`Draw(this, xgl::gs::Context* ctx)`，`ctx+8` = `ID3D11DeviceContext*`。钩子里**先画地图、再调原版 Draw** → 地图在 HQ 背景 / 3D 场景之上、本界面保留的面板之下；对话框是另一个界面对象，排在本界面之后画，盖在地图上 | 槽与参数 H；跨界面先后 M |
| 2 布局 | 列表 = `LeftButtonsBaseMSel`（按钮由代码按 `ButtonMission` 模板逐行加）+ `ScrollBarBase/ScrollBarKnob`；保留 `Window02_SoldierSel1`（缩略图 `TextureWindow` + 通关勋章 `MedalPanel`）、`Window02_SoldierSel2`（简介 `DescTextArea/DescText`）。标题 / 按键提示不在本布局，在 `HUiMainFrame`；本布局没有难度 / 兵种元素 | H |
| 3 光标 | `this+0x770` 是 `ui::HuiButtonListUtil`：`+0x778` 下标、`+0x77C` 变化标志、`+0x780` 按钮组件 id 表。上下键 = 原生按钮焦点移动 → 焦点回调 `0x953B70` 写 `+0x778/+0x77C`；OnUpdate 见 `+0x77C` 才刷新简介 / 缩略图 / 背景 `0x840A30` / BGM `0x8406E0`。选中第 i 项：调 `0x953350(this+0x770, i)`（移原生焦点，推荐）或直接写 `+0x778=i; +0x77C=1` | H |
| 3 确认 / 返回 | `0x8A85C0` = `cbRequestMission(const Callback::Result&)` 的成员函数，`rdx` 不读，可 `fn(this, nullptr)` 直调；返回走布局的 `cancel_action` → `ResultCallback(set_exit_code 255)`，插件不用碰 | H |
| 4 任务名 | 行号 → 标题：`[[EDF+0x20B2890]+0x248]` 这个 SGO 表按行取第 0 个子节点（零分配读法见 §4）；原版按钮文字 = 文本键 `MissionSelect_Format` 把 `%NUM%` 换成 **行号+1**（字段 5 = 1 的分支行换成 `???`），`%TITLE%` 换成标题；状态 3 用文本键 `MissionSelect_NotOpenMissionTitle` 当标题。显示列表 `+4` 不参与标题 | H |
| 5 输入 | `UpdateContext {+0 [EDF+0x20B28A0], +8 ui::Input*（被盖住 / 过场时为 null）, +0x10 dt}`。原版**会用鼠标**（全局光标管理器 `[EDF+0x20B28B0]`、按钮悬停 / 点击、列表与简介的滚轮 / 拖动滚动）。要让原版某帧不处理输入：给原版 OnUpdate 传一份 `+8 = null` 的 ctx 副本（只在我们吃掉鼠标事件的那一帧） | 结构 H；效果 M |
| 6 坐标 | 本界面 Draw 的投影 = 1920×1080 设计坐标铺满当前视口（`0x7FAA18` 起）。像素 = `vp.x + X·vp.w/1920`，`vp.y + Y·vp.h/1080`，视口直接读 `ctx+0x398`（`{int x,y,w,h; float minZ,maxZ}`，`0x113E8F0` 写它再 `RSSetViewports`）。UI 阶段的视口应是整块画面（各镜头视口画完会还原，见 §6） | 投影 H；整块画面 M |

---

## 1. 绘制时机与挂点

### 1.1 UI 每帧怎么画（H）

- 主帧函数 `0x705530`（vtable `0x17E91B0` 的槽）依次：游戏 System 更新 `0x1198DA0` → … → 游戏 System 绘制 `0x11977F0`（各镜头视口经 `0x118E500` 把 `0x118D810` 排进渲染命令队列：世界 + HUD）→ **UI 系统更新 `0x119D270`**（`0x7058F7`）→ `0x111B410(EDF+0x2136FF0)` 封队列 → 后续阶段。
- 渲染命令队列 = `EDF+0x2136FF0` 渲染器的 `+0x28A8`（= `EDF+0x2139898`）。写入：`0x51D00` 取槽、填「函数指针 + 参数」、`0x51D60` 提交；执行时函数收到 `(xgl::gs::Context* ctx, reader*)`。世界 / HUD（`0x118E500`）和 UI（`0x11A4610`）进**同一条**队列，按入队顺序执行，所以 UI 一定在本帧 3D 场景与 HUD 之后。
- `0x119D270`（`xgs::ui::SystemCore` 每帧）：
  1. 对象表 `core+0x28`（双向链表）用 `0x119BA80`（链表归并排序）按 `0x11A4470` 的键升序排：键 = 根对象 `+0x24` `<< 16` + 层深（子对象 = 父键 + 1，经 `+0x38/+0x40` 的父 weak_ptr 递归）。
  2. 每个对象 `vt[0]`（`0x11A4550`），再分配输入（`core+0x48` 的 `ui::Input` 列表，`0x119D530..0x119D6E4`），再每个对象 `vt[1]`（`0x11A45C0`，即 OnUpdate；ctx 见 §5）。
  3. 最后按同一顺序：对象 `+0x18` 不带 `0x40`、不带 `1` 的，`0x11A4610(obj)` 入队一条「`0x11A43A0`：`obj->vt[2](obj, ctx)`」（`0x119D781..0x119D79C`，`0x11A43EA: jmp [rax+10h]`）。
- 所以**每个 UI 界面的绘制 = 它自己的 vtable 槽 2**，参数 `rdx` = `xgl::gs::Context*`：
  - `ctx+8` = `ID3D11DeviceContext*`（`0x113E928 mov rcx,[rcx+8]` 后 `call [rax+160h]` = `RSSetViewports`）。
  - `ctx+0x78` 是脏标志、`+0x80..+0x19C` 是缓存的渲染状态（`HUiBase::Draw` 开头 `0x7FA9C7..0x7FA9E8`、`0x112E32B..0x112E3E2`）：插件直接调 D3D 改状态后**必须原样还原**（`scope_pip_gpu.cpp:96 ScopedContextState`），否则 xgl 的缓存与真实状态不一致。
  - `ctx+0x398` = 当前视口（§6）。

### 1.2 挂点：vtable `0x18052E8` 槽 2（H）

| 项 | 内容 |
|---|---|
| 槽地址 | `0x18052E8 + 0x10 = 0x18052F8`，原值 `0x7FA970`（`HUiBase::Draw`，所有 HUi 界面共用这个函数，但**槽是本类自己的**，改槽只影响选关） |
| 原型 | `void __fastcall Draw(HUiHQMissionSelect* self, void* ctx)` |
| 签名 | `0x7FA970: 48 89 5C 24 18 48 89 74 24 20 55 57 41 56 48 8D`；执行器 `0x11A43A0: 48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 48`，`0x11A43EA: 48 FF 60 10`（`jmp [rax+10h]`）；入队条件 `0x119D788: A8 40 75 09 A8 01 75 05 E8`（`test al,40h / test al,1 / call 0x11A4610`）；`0x113E928: 48 8B 49 08`（ctx+8 是 D3D 上下文） |
| 写法 | 同 `room_ui.cpp` `Chain` 的做法换槽（`PatchVtableSlot`，记下原值，原值不是 `0x7FA970` 时说明有别的插件链过，照链） |
| 线程 | 槽 2 在执行渲染命令队列的线程上跑（与槽 1 OnUpdate 不是同一时刻；是否另一个线程 **M**，按渲染线程对待）：OnUpdate 钩子里算好要画的东西发布，Draw 钩子只读快照 |
| 只在可见时调 | 入队前跳过 `+0x18` 带 `0x40` / `1` 的对象，所以界面被隐藏 / 销毁时我们的 Draw 自然不跑 |

钩子顺序：**先画地图，再调原版 `0x7FA970`**。效果：

- 地图在 HQ 3D 背景（`HUiBG`，另一个界面，槽 2 也是 `0x7FA970`）之上 —— 条件是 HUiBG 的排序键不大于本界面（背景先开、层不高于选关），**M**。
- 本界面保留的元素（缩略图、勋章、简介窗口）由原版 Draw 画在地图**上面**；被我们隐藏的（`+0x1F8 = 0`）不画。
- 对话框（`MissionSelectNotOpen`、`PlayGoDownload_MissionSelect`、首次进入的 `CLEAR_MSG_A`）都经 `0x952280` → `0x119C600` 以 `app:/UI/lyt_HUiMessageBox.sgo` **新建一个根界面**（`0x952363`），它的 Draw 是自己的槽 2，排在选关之后入队 → 盖在地图上，不需要「对话框出现时不画」。**M**：靠新根界面的 `+0x24` 不小于选关的（排序稳定，同键按加入顺序）。
- 标题栏「MissionSelectTitleBar」与按键提示属于 `HUiMainFrame`（布局 `main_frame_setting`，§2），也是另一个界面：若它排在选关之前，全屏不透明的地图会盖住标题与按键提示。**M，实机必看**；盖住时地图避开顶部标题条与底部提示条的矩形，或半透明。
- 过场：本布局 `transition_slide`（0.3 s 从 `(0,1080)` 滑入 / 滑出）由原版 Draw 内的变换实现（`0x7FAA0A call 0x7F9E90` = `HUiBase` 槽 9 取界面变换）。我们自画的地图不会跟着滑，除非同样取 `0x7F9E90(self, &mat4)` 的平移。**M**：可接受（地图直接出现），或读这个矩阵的 y 平移一起偏移。

为什么不选其它候选：

- 「UI 渲染器 draw 列表提交」：UI 没有单独的 draw 列表，就是上面这条命令队列（通用，世界 / HUD / 调试四边形都走它），挂它要自己判断是哪个界面，不如槽 2。
- `HUiBG` 的绘制：同样是 `0x7FA970`（共用函数），只能换 HUiBG 的槽；那样地图在背景之后、但在**所有** HQ 界面之前（离开选关也要自己判断不画），且与选关对象的生命周期脱钩。
- 「UI 全部画完之后」：没必要，也会盖住对话框。

## 2. 布局 `UI/lyt_HUiHQMissionSelect.sgo`（H，Root.cpk 直读）

`xgs_ui_object_class = "HUiHQMissionSelect"`，`focus_start = "ButtonMission"`，`cancel_action = default_cancel_action = [callback ResultCallback [set_exit_code 255]]`，
`unlocked_mission_thumb = app:/UI/UnlockedMissionThumb.dds`，`transition = transition_slide`，
`main_frame_setting`：`CurrentUIMainName.text = MissionSelectTitleBar`、`CurrentUISubName = " "`、`CurrentUIGuideKey.text = Sys_Control_Description_Mission`（→ 标题与按键提示是 `HUiMainFrame` 画的，不在本布局），
`guide_keys = [Sys_Control_Description_Mission, Sys_Control_Description_MissionView, Sys_Control_Keyboard_Description_Mission, Sys_Control_Keyboard_Description_MissionView]`。

元素树（`layout_tree`，坐标为相对父元素的设计坐标 pos / 尺寸）：

```
BaseFrame            Layout  (0,0) 1920x1080
├─ Panel03_MissionSelect  Layout(Model skin Panel03_MissionSelect)  (960,540)  装饰面板模型
├─ ScrollBarBase          (183,167) 11x707      ← 列表滚动条
│  └─ ScrollBarKnob
├─ LeftArea               (0,0) 600x1080
│  └─ LeftButtonsBaseMSel (192,187.5) 624x696  滚动区（scroll_mergin 58，带 stencil）← 任务列表
│       （子按钮由构造 0x8A2575 按模板 ButtonMission 520x58 逐行 AddByName；
│        PlayGo 未下载的行再挂 RotationMark 0x8A25DD；状态 3 的行禁用 0x8A25FE）
├─ Window02_SoldierSel1   (842,223) 540x274
│  ├─ TextureWindow       (56,29) 443x223  skin MissionSelectTexture_skin.sgo = Texture, 默认 UnlockedMissionThumb.dds ← 缩略图
│  └─ MedalPanel          (188,127) 310x130
│     └─ MedalLine (模板，按兵种数 0x8A2B1A AddByName) → MedalText, ClearMedal_base → ClearMedal x5   ← 通关勋章
└─ Window02_SoldierSel2   (842,497) 540x354
   ├─ ScrollBarBaseDesc → ScrollBarKnobDesc
   └─ DescTextArea        (40,12) 465x306  scroll_bar_info guide [Sys_Scroll_RT, Sys_Scroll_RB]
      └─ DescText         TextField 465x1000                                ← 任务简介
```

不在树里的定义：`ButtonMission`（用）、`ButtonMissionSP`（Button00 skin，代码里没有引用它的字符串，**M** 未用）、`Button02Base`、`RotationMark`、`MedalLine/MedalText/ClearMedal*`、`MenuDescWindow/MenuDescText`、`MedalPanelSingle`、`LeftButtonsBase`、`LeftButtonsBaseSlot`、`CenterArea`、`RightArea`、`RightWindow`、`Window`、`HudBase`、`ScrollBar*Tmpl`、`ScrollBarGuide`。没有引用其它 `lyt_*.sgo` 子布局，只引用 skin SGO。

| 处理 | 元素 | 说明 |
|---|---|---|
| 隐藏 | `LeftButtonsBaseMSel`（连同子按钮）、`ScrollBarBase`（连同 `ScrollBarKnob`） | 任务列表本体与它的滚动条。`LeftArea` 只装列表，可一起隐藏 |
| 视需要 | `Panel03_MissionSelect` | 屏幕中央的装饰面板模型（`(960,540)`、flag 256），全屏地图下多半要隐藏；实机看 |
| 保留 | `Window02_SoldierSel1`（`TextureWindow` 缩略图 + `MedalPanel` 勋章）、`Window02_SoldierSel2`（`DescTextArea/DescText` 简介 + 简介滚动条） | 右中部两块窗口，随光标由 OnUpdate 刷新（§3） |
| 不在本布局 | 标题、按键提示（`HUiMainFrame`）；难度、兵种（本界面没有，选中后由 `cbHQRequestMission` 打开后续界面） | — |

缩略图元素名 = **`TextureWindow`**：OnUpdate `0x8A598B..0x8A59BC` 按名取元素 → `0x953D80` 取 `Skin_Texture` → `0x8A4CB0(self, &skin, entry)` 换贴图（构造里 `0x8A290B..0x8A29E0` 同样一遍）；`0x8A4CB0` 内用 `unlocked_mission_thumb`（`0x8A4D04`）作未开放行的图。

隐藏写法同 `room_ui.cpp:466-476`（`kFind 0x839FD0` + `+0x1F8 = 0`）。**风险（M）**：隐藏的按钮是否仍参与原生焦点导航与鼠标悬停命中，未确认（§3、§5 都依赖它）；若仍参与，把 `LeftButtonsBaseMSel` 移出屏幕而不是只清 `+0x1F8`。

## 3. 光标、确认、返回

### 3.1 字段（H）

`this+0x770` 是 `ui::HuiButtonListUtil`（RTTI：`GetDefaultFocusCallback@HuiButtonListUtil@ui`）：

| 偏移（相对 this） | 内容 | 证据 |
|---|---|---|
| `+0x770` | 所属界面指针 | 构造 `0x8A1576 mov [rsi+770h],rsi` |
| `+0x778` | 当前下标（显示列表下标） | 焦点回调 `0x953BD0 mov [rdi+8],ecx` |
| `+0x77C` | 下标变了（byte） | `0x953BD3 mov byte [rdi+0Ch],1` |
| `+0x780/+0x788/+0x790` | `std::vector<int>`：每个显示行对应的按钮组件 id（`Component+0x110`） | 构造 `0x8A2603..0x8A2653`，`0x953690` 存入 |
| `+0x7BC` | OnUpdate 处理过的下标（刷新用） | `0x8A5681` |
| `+0x7C0` | BGM 试听防抖计时（float，秒） | `0x8A5A7E..0x8A5AAC`、`0x8A5BDD..0x8A5C1D` |
| `+0x7C8` | 简介文字（`std::wstring`） | `0x8A56A8..0x8A56D8` |

- 构造 `0x8A264C: 0x953690(this+0x770, &ids)`：对每个按钮 `AddAction(btn, L"focus", GetDefaultFocusCallback())`（`0x9536FF..0x953706`，`0x7EAA40` 即 `room_ui.cpp kAddAction`）。
- 焦点回调 `0x953B70`（`std::_Func_impl` vtable `0x1810B38` 槽 2）：在 ids 里找获得焦点的按钮的 `+0x110`，写 `+0x778 = i`、`+0x77C = 1`。
- 所以**上下键移动光标 = 原生焦点导航**（方向键 / 摇杆 / 鼠标悬停都会让按钮获得焦点），本类代码里除构造外没有别处写 `+0x778`（全库扫 `+0x778` 的写入，选关只有 `0x8A1595`）。
- 构造末 `0x8A27B8: 0x953350(this+0x770, 初始下标)` 设初始焦点：`0x953350(util, int i)` = `ComponentAt(owner, ids[i])`（`0x7D3090`）→ `0x7EE1C0(owner+0x160 焦点管理器, comp)`。

### 3.2 光标变化时原版做什么（OnUpdate `0x8A4F60`，H）

`0x8A5666: cmp byte [rdi+77Ch],0`，非 0 时（`0x8A5673` 清零）：

1. `+0x7BC = +0x778`；`entry = +0x798 + 0x14·下标`。
2. 简介：`0x8A4140(self, &tmp, entry)` → 存 `+0x7C8` → 按名取 `DescText` → `0x954030` 设文字（`0x8A5743..0x8A57F2`），并重置简介滚动。
3. 缩略图：`TextureWindow` → `0x8A4CB0(self, &skin, entry)`（`0x8A5A5F`）。
4. 背景：`0x840A30(ecx = entry.行号)`（`0x8A5A79`）。
5. BGM：`+0x7C0 <= 0` 时立即 `0x8406E0(ecx = 行号, dl = 1)` 并把 `+0x7C0` 设 1.0；否则等 `+0x7C0` 按 `ctx+0x10`（dt）减到 0 再播（`0x8A5BDD..0x8A5C1D`；`+0x7B4` 位 1 置位时不播）——即光标停留 1 秒后才换曲。
6. `[EDF+0x20B2890]` 某状态允许时 `0xDC0B0(gs, 行号, 1)`（`0x8A5B2F`，含义 **L**，疑似「当前选中任务」）。
7. `0x7F74A0` 渐显。

**插件选中第 i 个显示项**（在我们的 OnUpdate 钩子里、调原版 OnUpdate **之前**做）：

- 推荐：`0x953350(self + 0x770, i)`（签名 `85 D2 0F 88 22 01 00 00 48 89 5C 24 08 48 89 74`）。原生焦点移过去 → 焦点回调写 `+0x778/+0x77C` → 原版 OnUpdate 刷新 2..7。原生焦点与 `+0x778` 一致，之后按方向键从这一项继续。**M**：焦点事件是同步触发还是下一帧，实机看日志里 `+0x77C` 何时置位；按钮被隐藏时 `0x7EE1C0` 是否拒绝聚焦（若拒绝则回退下一条）。
- 直接写：`*(int*)(self+0x778) = i; *(u8*)(self+0x77C) = 1`（签名 `0x8A5666: 80 BF 7C 07 00 00 00`、`0x953BD0: 89 4F 08 C6 47 0C 01`）。原版刷新同样全部发生（H），但原生焦点还停在旧按钮：之后按上下键会从旧按钮算起把 `+0x778` 改回去。只在原生焦点不可用时用。
- 不需要自己调 `0x840A30` / `0x8406E0`：它们只由 `+0x77C` 驱动，自己调会和原版的 1 秒防抖打架。

### 3.3 确认 `0x8A85C0`（H）

- 身份：构造 `0x8A1B8A` 把它作为成员函数指针（`{ptr, adj=0}`）装进 `Callback::Agent_Object<HUiHQMissionSelect>`（vtable `0x1805398`），`0x850810(self, L"cbRequestMission", cb)` 按名注册；布局里 `ButtonMission` 的 `callback = cbRequestMission`。调用经 `Agent_Object::Invoke 0x8A4060`：锁 weak_ptr 得到界面 → `(screen+adj)->*pmf(arg)`，所以 `this` = 界面本身，签名 `void HUiHQMissionSelect::cbRequestMission(const ui::Callback::Result&)`。
- 函数体**不读 `rdx`**（`0x8A85F8 lea rdx,…` 是对 rdx 的第一次使用）。插件直调：`reinterpret_cast<void(__fastcall*)(void*, const void*)>(image+0x8A85C0)(self, nullptr)`，签名 `48 89 5C 24 10 48 89 7C 24 18 55 48 8D 6C 24 A9`。
- 逻辑：读 `+0x778` → `+0x7B0 == 0` 且 `entry+0x10 == 0` → `PlayGoDownload_MissionSelect` 对话框（`+0x7B0` 每次 OnUpdate 开头置 1，`0x8A4FA5`，实际只在首帧前有意义）；`entry+8 > 2` → `MissionSelectNotOpen` 对话框；否则 `0x850450(self, &cb, L"cbHQRequestMission")` 按名取请求方回调（构造 `0x8A195A` 在没人注册时装默认的 `cbHQRequestMission 0x8A8120`，即单机本部流程），用 `0x8A2DD0` 组 `MissionResult{行号, weak 界面, this+0x6B0}` 调它，再改全局光标管理器 `[EDF+0x20B28B0]+0x56/+0x57`。
- 线程：在 UI 更新线程（OnUpdate 钩子里），**调完原版 OnUpdate 之后**再调（不在原版遍历按钮动作的过程中重入，`room_ui.cpp NativeEntryClicked` 同理）。调之前先按 §3.2 把 `+0x778` 设到目标行（同帧直接写 `+0x778` 即可，确认只读它）。

### 3.4 返回（H 布局 / M 处理者）

- 返回键走布局的 `cancel_action = default_cancel_action = [callback ResultCallback [set_exit_code 255]]`，是 HUiLayout 通用的结果回调（不是本类函数，本类 RTTI 里没有返回相关成员）。插件**不拦、不调**，保留原版返回。
- `cbHQRequestMission` 的两个 lambda（`0x8A76C0` / `0x8A77D0 → 0x8A7C00`）是确认之后打开的后续界面的结果处理，与返回无关。

## 4. 任务名文字（H）

原版每行按钮的文字（构造 `0x8A26BA..0x8A2711`，`0x83B880` 设按钮文字）：

- 状态 0..2：`0x958A60(std::wstring* out, int row)`；状态 3：`0x9591A0(out, row)`（标题换成文本表 `[EDF+0x20B29A8]` 里 `MissionSelect_NotOpenMissionTitle` 的串，`0x7A3500(table, key)` 返回 `const wchar_t*`）。参数 `row` = 显示项 `+0`（行号，`0x8A26CB/0x8A26DC mov edx,[rbp-60h]`）。
- 两者都进 `0x958AB0(out, row, const wchar_t* title)`：
  - `%NUM%`：`0xE0CA0(gs+0x130, row)`（字段 5）== 1 → `"???"`；否则 `0x767CF0(row + 1)` 的十进制（`0x958BFA lea edx,[rbx+1]`）。**显示列表 `+4`（字段 4）不在这里用。**
  - `%TITLE%`：title 原样。
  - 模板：文本键 `MissionSelect_Format`（`0x958DAD → 0x957CD0`）。
- 标题本身（`0x958A60` 的取法，零分配，插件可直接照抄）：

```cpp
// mgr = *(u8**)(EDF + 0x20B2890); 表 = MISSIONLIST.OFFLINE.TXT.<LANG>.SGO（每行 [标题, 简介]，mission-list-re.md「TXT 列表」）
const u8* n = *(const u8**)(mgr + 0x248);
const u8* c = n + *(const i32*)(n + 8);          // 子节点数组
const u8* r = c + 12 * row;                       // 第 row 行（节点 12 字节）
const u8* a = r + *(const i32*)(r + 8);           // 该行的子节点数组
const wchar_t* title = (const wchar_t*)(a + *(const i32*)(a + 8));   // 第 0 个子节点 = 标题
```

  原版**不检查边界**（mission-list-re.md 已述），插件先用 `0xE0650(gs+0x130)` 取行数或只对显示列表里的行号取。每帧读同一指针即可，不必缓存成自己的串（换语言时表会重载，**M**）。
- 若要原版格式的整行（「第 N 关 标题」）：调 `0x958A60` / `0x9591A0` 得到游戏 `std::wstring`（MSVC 布局 0x20 字节），用完必须用**游戏的** `0x3D3C0`（wstring 析构，选关里每个临时串都用它，如 `0x8A56B7`）释放，不能用插件自己的 CRT（插件是静态 CRT，堆不同）。签名 `0x958A60: 40 53 48 83 EC 20 48 8B 05 23 9E 75 01 48 8B D9`。只在 UI 线程调。
- 简介：`0x8A4140(self, std::wstring* out, entry)`（同一 TXT 表第 1 个子节点加状态说明，**M** 未逐条读），原版放 `DescText`；地图悬停时直接显示保留的简介窗口即可，不必自己取。

## 5. 输入

### 5.1 原版怎么读（结构 H）

- OnUpdate 的 `rdx` = `UpdateContext*`（`0x119D270` 栈上 `[rbp-9]`）：`+0 = [EDF+0x20B28A0]`，`+8 = ui::Input*`，仅当对象 `+0x28`（本帧分到输入）为真时非空（`0x119D72B..0x119D73B`），`+0x10 = float dt`（`0x8A5303 movss xmm3,[r13+10h]`）。
- 选关取 `r14 = ctx+8`，另有过场判断（`this+0xD8` 过场对象，`0x8A5001..0x8A5029`），同 `room_ui.cpp kGetInput 0x8DAD00`。对话框打开时本界面分不到输入 → `ctx+8 == null`（**M**：分配规则 `0x119D3D0..0x119D6E4` 按排序键与「独占」位 4 处理，未逐条推演）。
- 原版用鼠标：全局光标管理器 `[EDF+0x20B28B0]`（`+0x10` 光标位置 float2，`0x8A5078..0x8A50E0` 与上一帧 `this+0x8E0` 比较判断鼠标是否在动；`+0x47/+0x50/+0x56/+0x57` 标志）；对 `LeftButtonsBaseMSel` 和 `DescTextArea` 调 `0x96ADD0`（两次）/ `0x96AF10` / `0x968220` / `0x96B0F0`（滚轮 / 拖动 / 摇杆滚动；读 `Input+0x2D0/+0x2D1`），`0x8A7090(self, input, dt)`。按钮本身由原生组件处理悬停 / 点击 / 方向键 / 确认（HUiLayout 更新 `0x84B490(self, ctx)`，`0x8A5661`）。
- `DescTextArea` 的滚动提示是 `Sys_Scroll_RT / Sys_Scroll_RB`（布局），简介区可能吃右摇杆或扳机做滚动 **M**——若是右摇杆，会与地图平移冲突。

### 5.2 让原版不处理我们吃掉的输入（M）

- 不需要在设备层吞：原版只通过 `ctx+8` 的 `ui::Input`（和全局光标管理器）读输入。
- 我们吃掉一次鼠标事件（在地图上点选 / 拖动 / 滚轮）的那一帧：OnUpdate 钩子里复制一份 ctx（0x18 字节，`room_ui.cpp kCtxSize`）把 `+8` 置 null 传给原版 → 原版这一帧当作「被盖住」：不滚动、不响应按钮。`+0x77C` 刷新块（`0x8A5666`）在 `r14` 判空（`0x8A506F`）之外，照常执行，所以同帧 `0x953350` 选中的行仍会刷新简介 / 缩略图 / BGM。代价：同一帧的键盘 / 手柄输入也丢一帧（可忽略）。其余帧原样传，方向键 / 确认 / 返回照旧。
- 世界地图替换列表后，选关窗口更新时跳过 `Behavior_Vertical` 在 `0x83FAE3` 对鼠标列表导航 `0x7F0480` 的调用，原版上下键仍走后面的连发掩码。鼠标移动进入地图图钉的圆内可切换地区，点击图钉可展开聚合点。右侧地区一览的行与原版任务焦点同步（原左侧半透明全关卡栏 2026-11-26 按用户要求去掉，鼠标只在右侧面板点行）。键盘 Q / E 切整备页签（`StepMapTab`，两端不回绕），键盘缩放改为 Z / C。
- 滚轮：原版的滚轮只滚 `LeftButtonsBaseMSel` / `DescTextArea`（按组件区域命中，**M**）；在地图区域滚轮不会滚简介，但会滚隐藏列表（无害）。我们用滚轮缩放地图时按上一条置 null 即可。
- 右摇杆：若实机确认简介区吃右摇杆，地图用右摇杆平移的帧同样置 null，或地图改用别的键。
- 鼠标 / 滚轮 / 手柄的读取用插件现成设施（`src/map.cpp:259` 鼠标增量、`:180-235` 滚轮子类化、`room_ui.cpp:83 kPadTable`）；光标位置可直接读 `[EDF+0x20B28B0]+0x10`（与原版同源，**M**：坐标是 1920×1080 设计坐标还是像素未确认）。

## 6. 屏幕坐标与视口

- 投影（H，`HUiBase::Draw 0x7FAA0F..0x7FAA8B`）：`this+0x7C == 1` 时 `0x4E000` 建正交投影：中心 `(1920/2, −1080/2)`、宽 1920、高 1080、深度 0..−4000（常量 `0x17F5B88 = 1920.0`、`0x17F5B8C = 1080.0`、`0x17F6594 = −4000.0`；签名 `0x7FAA18: F3 0F 10 2D 68 B1 FF 00 F3 0F 10 1D 64 B1 FF 00`）；否则 `0x4DD70` 透视（视角 `this+0x430`，选关布局不用，**M**）。即 1920×1080 设计坐标**拉伸**铺满当前视口（非 16:9 时 x、y 缩放不同，原版 UI 本来就这样）。
- 像素 = `vp.x + X · vp.w / 1920`，`vp.y + Y · vp.h / 1080`（Y 向下）。视口在 Draw 钩子里直接读 `ctx+0x398`：`{int x, y, w, h; float minZ, maxZ}`（`0x113E8F0` 写 `+0x398/+0x3A8` 再 `RSSetViewports`，H）；或 `RSGetViewports`。不要用 `hudscale.h` 的 `*(*(EDF+0x2137090)+0x10)+0x20/+0x24` 推算：它是 `EDF+0x2136FF0` 渲染器 `+0xA0` 下的目标尺寸（**M**：与延迟渲染的 `+0x6A8/+0x6C8` 目标同一类对象，`0x112FC10` 用它们的 `+0x20/+0x24` 设全屏视口），通常等于视口但不保证。
- UI 阶段的视口是否为整块后台缓冲：各镜头视口命令 `0x118D810` 进来时存下 `ctx+0x398`、设镜头视口、画完 `0x118D9CB` 还原（H）；UI 命令在它们之后，所以视口 = 进入镜头前的那个，即 `0x112FC10` 设的全屏 `(0,0,目标宽,目标高)`（**M**，实机日志打印一次 `ctx+0x398` 与后台缓冲尺寸核对）。
- 渲染目标：沿用当前绑定的 RT（原版 UI 画在哪我们就画在哪），不要自己 `OMSetRenderTargets`；深度：原版 UI 用的深度状态在 `ctx` 缓存里，地图用自己的「不测深度」状态并在结束时还原。

### 插件选关页的 16:9 布局

原版使用上面的拉伸投影。插件两次绘制选关页时都按 `src/ui_fit.h` 的 `Fit` 居中，在等比区域外只铺背景和栏底。地图瓦片和图钉限制在等比区域内，瓦片级别按该区域实际宽度选择。3440×1440 的内容宽 2560 像素，左右各留 440 像素。1280×1024 的内容高 720 像素，上下各留 152 像素。

`src/worldmap.h` 的 `Page` 同时保留视口和渲染目标尺寸。鼠标从客户区缩放到渲染目标，扣除视口原点与居中留边，再按绘制比例换回设计坐标。边带不能起始点击或延续拖动。输入法候选窗把搜索框左下角按相反顺序变换回客户区。离线验证见 `tests/worldmap_test.cpp` 与 `tests/menu_render_test.cpp`。

## 7. 需实机确认

1. Draw 槽 2 钩子里先画地图：HQ 背景（HUiBG）在地图下、选关保留的两块窗口在地图上、`MissionSelectNotOpen` / `PlayGoDownload` / `CLEAR_MSG_A` 对话框在地图上。
2. 标题栏（`MissionSelectTitleBar`）与底部按键提示（`HUiMainFrame`）是否被地图盖住。
3. 日志打印一次 `ctx+0x398` 视口与后台缓冲尺寸（含窗口化、非 16:9、4K），确认 UI 阶段是整块画面。
4. 隐藏 `LeftButtonsBaseMSel`（`+0x1F8 = 0`）后：方向键是否还能在隐藏按钮间移动焦点；鼠标划过原列表区域是否改光标；`0x953350` 能否聚焦隐藏按钮。
5. `0x953350` 之后 `+0x77C` 是同帧还是下一帧置位；简介 / 缩略图 / 背景 / BGM（停留 1 秒）是否跟上。
6. 直调 `0x8A85C0(self, nullptr)`：开放行进入后续流程，状态 3 行弹「未开放」，联机房间 / 建房 / 搜房打开时同样交回请求方。
7. 原版 OnUpdate 收到 `+8 = null` 的 ctx 副本那一帧：不滚动、不响应，其余帧方向键 / 确认 / 返回正常。
8. 简介区是否吃右摇杆（`Sys_Scroll_RT/RB`）；`[EDF+0x20B28B0]+0x10` 光标坐标的单位。
9. 打开 / 关闭的 0.3 s 滑动过场里地图不随动是否可接受。

## 8. 阶段 2 补充（2026-11-12：右侧空框、键位、当前任务、焦点时序）

### 8.1 右侧大空框是选关自己窗口皮肤的一部分（H）

阶段 1 实机：本部某些主题下，地图右侧 x≈1360–1885、y≈113–952 有一个大的空边框，盖在地图上。

- 它**不是**别的界面（不是 `HUiMainFrame`、`HUiHQMain`、`lyt_bg.sgo` 的主题层），而是本布局保留的 `Window02_SoldierSel1` / `Window02_SoldierSel2`
  的窗口皮肤模型（`Window02_SoldierSel1/2_skin.sgo`，Window 类型，按 LT/RT/LB/RB 四个角骨骼拉伸）。
  - 皮肤模型 `WINDOW02_SOLDIERSEL1/2_MERGE.RAB` 各有三个网格：无后缀、`.B`、`.c`。无后缀网格 x 只到 5.54 单位（1 单位 = 100 设计像素），就是小窗本身。
  - `.B` / `.c` 网格向右伸到 10.78，贴图（`Window2_SoldierSelect1.b/.c.DDS` 等）右半边画的正是这个大框，内部是深色半透明填充。
  - 右侧顶点绑在 RT/RB 骨骼上：842+540+538 ≈ 1920；Sel1 顶边落在 113，Sel2 底边落在 ≈956，与截图一致。
- 「另一主题没有」：那个主题用的是无后缀网格（主题 → 网格变体的对应没逆向，**M**；网格范围本身 **H**）。
- 原版不按名字碰这两个元素（DLL 里没有 `Window02_SoldierSel1` 等宽字符串），布局 flag 为空；联机房间打开的是同一布局，同样有这个框。
- 所以用 `+0x1F8` 隐藏不可行：缩略图、勋章、简介会一起消失。也没有别的界面对象可隐藏 / 恢复。
- **做法**：选关 Draw 钩子在调完原版 Draw 之后，再画一遍。
  - 用 scissor 把地图（瓦片、航线、图钉）画在三个矩形里：x 1384–1920 × y 96–984，以及大框左竖条在小窗上下露出的两段 x 1336–1384 × y 96–212 / 856–984。
  - 然后在上面画地点面板（x 1396–1860，y 196–884，避开主框四角的装饰件）。
  - `HUiMainFrame`（标题、按键提示、四角装饰）和对话框排在选关之后画，仍在最上层。
  - 地图不画时什么都不用恢复，回本部后原样（实机：本部右侧士兵预览与属性正常）。
  - 风险：0.3 s 滑入过场中窗口随变换移动、补画矩形不动，可能短暂露边（**M**）。

### 8.2 原版选关读哪些键（H，`0x8A4F60` / `0x84B490` / `0x8A7090` / 简介滚动 `0x860410 → 0x8602B0`）

- `ui::Input`：每个手柄一条记录，基址 `Input + pad·0xDD0`，pad = `[Input+0x4518+slot·4]`，slot = 选关 `+0x7B8`。
  - 每个键是一个 0x18 字节对象：`+0x10` 按住，`+0x11` 按下，`+0x12` 松开，`+0x13` 连发，`+0x0C` 模拟量。
  - 对象偏移：Up 8、Down 0x20、Left 0x38、Right 0x50、A 0x98、B 0xB0、X 0xF8、Y 0x110、LB 0x1E8、RB 0x200、LT 0x218、RT 0x230、L3 0x248、R3 0x260、鼠标左键 0x2C0。
  - 合并掩码 `+0x4520/+0x4524/+0x4528/+0x452C` = 按住 / 按下 / 连发 / 松开：1/2/4/8 = 上/下/左/右（方向键 | 左摇杆 | WASD | 键盘方向键），0x40 确定，0x80 返回。
  - 选关 OnUpdate `0x8A5371 lea r8,[r14+4528h]` 读的就是合并连发掩码。
- 上下：列表焦点（`Behavior_Vertical 0x83FA70`，只看位 1/2）。**左右：选关路径上没有读取者**（列表布局没设横向位）。
- 简介滚动 = **RB / RT**（模拟量 `+0x20C` / `+0x23C`）+ 键盘 PageUp/PageDown + 滚轮 / 拖动；不是右摇杆。注意文本表里 `Sys_Scroll_RT` 的字是「RB」、`Sys_Scroll_RB` 是「RT」。
- Y / 键盘 Y = 变换勋章（`0x84ABF0`，切换 `+0x854`）。确定 / 返回走掩码 0x40 / 0x80。
- LB、LT、X、右摇杆、L3、R3、Back、Start、Q/E/R/Home：选关与基类更新里都没读到（**M+**：同时存活的其它界面没逐个看）。
- 底栏提示（`HUiMainFrame`，构造时按 `+0x7B4` 第 0 位选一次）：`<A>决定 <B>返回 <Y>变换勋章`；`+0x7B4 & 1 == 0`（房间客人的只看模式）用 `MissionView` 版 `<B>返回 <Y>变换勋章`，按钮不可确定。

### 8.3 当前任务与焦点时序（H）

- `0xDC0B0(gs, row, b)`：`GS+0x48 = row`，`b` 为 1 时再写 `GS+0x57A4`（ModeSave+0）。选关的光标刷新块（`0x8A5B2F`）每次光标变化都调它，所以**选关打开期间 GS+0x48 随光标变**。
  - 构造 `0x8A20FA` 读一次 GS+0x48 定初始光标。
  - 插件在 OnUpdate 钩子**第一次见到新选关对象、调原版之前**快照 GS+0x48 作为「当前任务」（此时第一次刷新还没跑）。
- 出击：难度框回调 `0x8A76C0` 写 GS+0x48 / +0x57A4 = 行号，GS+0x4C = 难度；任务开始 `0x70F0F9` 把 GS+0x15000 = GS+0x48 再取路径。
- `0x953350(this+0x770, i)` **不同步写 +0x778**：只把待聚焦对象存到 window+0xE8/+0xF0，原版 OnUpdate 里 `0x84B490 → 0x7FAE70 → 0x7EE590 → 0x7EB360` 才生效，再由焦点回调写 +0x778/+0x77C。
  - 所以「选行」在钩子里调原版之前请求焦点，「确认」在之后、核对 `+0x778` 已到位再调 `0x8A85C0(self, nullptr)`。
  - 实机：←→ 请求焦点后同帧原版 OnUpdate 即生效（日志无「focus did not reach」），之后按 A 进入的就是所选行（`EDF6/M013_5`）。
- `0x8A85C0` 不检查 `+0x7B4`：插件的鼠标确认先判 `+0x7B4 & 1`（客人只看模式不确认）。
- 房间：`0x8FC2C0` 用同名 `cbHQRequestMission` 注册仿函数（vtable `0x180B890` → `0x904A10`：`0xDC0B0` → 关闭选关 → `room+0x7A8 |= 2`），插件直调确认与按 A 同一路径。
- `this+0x6B0` 只是动作路径串（`0x8A2DD0` 的参数），不是回调（更正 §3.3 / 计划 §4 的说法）。

## 10. 阶段 6 补充（2026-11-24：整备页签、本关出动、战役进度；仅静态逆向）

> 2026-11-28 重做后地图上没有页签条了（[plan-2026-11-28-armory-redesign.md](../plans/plan-2026-11-28-armory-redesign.md)）：下面 10.2「点页签合成返回」与 10.3「任务页签请求地图」是历史记录。现状：地图 B / Esc 走原版返回并 `armoryui::AskOpen(tabs::kMission)`（回到裸枢纽）；`TakeMapRequest` 仍在，由枢纽的「出击」触发。

### 10.1 确认回调仿函数 `Agent_Object<HUiHQMissionSelect>::Invoke 0x8A4060`（H）

- vtable `0x1805398`，槽 1（槽地址 `0x18053A0`）= `0x8A4060`，签名 `48 89 6C 24 18 48 89 74 24 20 41 56 48 83 EC 30`。
- 仿函数布局：`+8` weak_ptr（界面指针 `+8`、控制块 `+0x10`），`+0x18` 成员函数指针 `pmf`，`+0x20` `adj`（int）。`0x8A40E9`：`movsxd rcx,[rbp+20h]; mov rdx,r14; add rcx,rsi; call [rbp+18h]`（字节 `48 63 4D 20 49 8B D6 48 03 CE FF 55 18`）——即 `pmf(screen+adj, result)`。
- 同一个 vtable 给本类所有 `Agent_Object` 回调共用，所以插件钩子只在 `pmf == EDF+0x8A85C0`（cbRequestMission）且 `*(仿函数+8) ==` 当前选关时动作：先把「本关出动」记住的方案切进来（`armory_presets` `Apply switchTo`），再调原版。房间里 `cbHQRequestMission` 在 `0x8A85C0` 之内、之后才调（§3.3），所以本部和房间同一处覆盖。
- 插件自己的鼠标确认直调 `0x8A85C0`（§3.3），不经 Invoke，所以在直调前单独切方案（`AfterStock`）。
- 只在行可进（`Enterable`）且 `+0x7B4 & 1`（可确认）时切；`entry+8 > 2`（未开放对话框）不切。确认后再弹的难度 / 下载对话框若被取消，方案**已经切了**（M：未做回滚，按「切方案 = 玩家已选的出动方案」处理）。

- 出击等生成器（2026-11-24）：`Launch` 在切方案后读 `VariantGenerationStatus`：`running` 时**不调原版确认**——`InvokeHook` 直接返回 0（`0x8A4060` 在界面已析构时同样跳过 `call [rbp+18h]`，`0x8A40E4 test rsi,rsi; je 0x8A40F6`，返回值即 `cbRequestMission` 的 void，没人读，H），记下待出击的行；`AfterStock` 之后每 500 ms 查一次，生成结束直调 `0x8A85C0` 出击，光标离开该行或不可确认则取消；`failed` / `missing` 不出击，「本关出动」行显示红色错误，同一行再次确认则按现有文件出击（玩家明确选择，记日志）。等待 / 错误文本在「本关出动」行（琥珀 / 红底）。M（未实机）

### 10.2 合成返回键（M，未实机）

- HUiLayout 更新 `0x84B490` 在 `0x84B544` 判返回：`[rbx+34h] == -1` 读合并的按下掩码 `Input+0x4524`，否则读该界面手柄的记录 `pad = [Input+0x4518+slot*4]`、掩码在 `pad*0xDD0+0xDBC`；`test byte [rax],80h`。签名（44 字节）`8B 43 34 83 F8 FF 75 09 48 8D 87 24 45 00 00 EB 18 48 63 8C 87 18 45 00 00 48 69 C1 D0 0D 00 00 48 05 BC 0D 00 00 48 03 C7 F6 00 80`。命中后放取消音 `0x84B950`，调取消回调 `[self+0x5F8]->vt[1](cb, &Result{vtable 0x17FE090, self+0x608})`，`+0x6B0` 临时追加 `"/CANCEL"`。
- 地图上点「小队 / 载具 / 武器」页签：插件把这一帧传给原版 OnUpdate 的 `ctx+8` 换成一份 `ui::Input` 拷贝（`0x4530` 字节），在合并掩码和两个手柄记录里置 `0x80`，原版按自己的返回路径关闭选关（`set_exit_code 255`），同时 `armoryui::AskOpen(tab)`，回到本部 / 房间后 `room_ui` 在该界面拿到输入的第一帧打开整备并切到该页签。
- 置信度 M：0x84B490 是否就在选关 OnUpdate 的同一帧里读这份 Input（而不是另存一份）只从调用链静态推断；`0x84B544` 签名不符时此功能单独关闭（`backOk`），不影响地图。

### 10.3 整备 → 地图（H 布局 / M 时序）

- 整备「任务」页签（或任务页第 0 行「世界地图」）在本部请求地图：`armoryui::TakeMapRequest()`，`room_ui` 在原版更新之后按名找 `ButtonGotoSelectMission`（房间是 `Button_Mission`），`+0x70` 启用才用原版 `ButtonApply` 按下（与自动选关同一套签名 `kAutoMissionSigs`）。房间里任务页签照旧（房间的任务页由房主操作，未改）。

### 10.4 需实机确认

- 合成返回是否在所有 HQ 主题 / 房间里都能关掉选关、整备是否在回到的那一帧打开。
- 主框架标题（原版 HQ 标题条）是否盖住插件画在 `y 24..92` 的整备标题栏（插件画在选关的 Draw 之后，标题属于更上层的主框架时会被它盖住）。
- 右栏第二行键位把缩放键和「本关出动」键位合成一行，宽度到面板宽：部分 HQ 主题右下角的装饰可能盖住末尾。
- 难度对话框取消后方案已切（10.1）。

## 11. 交接时谁占画面（2026-11-28，「房间新ui进去的时候还是会弹一下旧ui的动作」）

### 11.1 露出的是什么（H 静态 + 20:08 日志）

- 绘制顺序（§1.1）：选关是独立的根对象，排在本部 / 房间之后画。整备在本部 / 房间的 Draw 钩里画，所以**在选关之下**；地图在选关的 Draw 钩里画：`DrawMap` 在原版绘制之前（全屏不透明海面 + 瓦片），`DrawOver` 在之后（§8.1 的空框覆盖 + 面板 + 标题 + 指针）。
- 原版选关按布局 `transition = transition_slide` 滑入 / 滑出约 0.3 s，读的是变换 `0x7F9E90` 的平移（入场从 (0,-10.2) 到 (0,0)）。`HUiBase::Draw` 照常画（`+0x15d = +0x15c`），移动中的缩略图、勋章、简介、空框都画在地图之上。改前只在平移连续 2 帧不变（静止）时才画覆盖层，所以这 0.3 s 是原版窗口在动，即用户说的「旧 ui 的动作」。
- 三个方向改前露出的内容：
  1. 进本部 / 房间时自动开地图：选关滑入的 0.3 s。
  2. 地图 → 整备：选关滑出的 0.3 s。随后整备等到本部的第一帧输入才打开，日志里选关消失约一帧后才出现「整备 opened」，中间露出原版本部菜单。
  3. 整备 → 地图：92c27678 让整备一直画到地图出现，但整备画在选关之下，选关一开始画，它滑入的窗口就盖在被保留的整备上。

### 11.2 现在的状态机（`worldmap_logic.h` MotionStep / CoverFor / MapInPlace，`armory_logic.h` Arrival）

- 选关的运动状态每帧在原版绘制前读一次：`entering`（第一帧起，平移在变）、`rest`（连续 2 帧不变）、`leaving`（静止过以后又动了）。读不到变换按 `rest` 处理。
- 谁画在选关上（`CoverFor`）：
  - 整备在等（`armoryui::WaitingOverSelect`），且选关没静止：`armory`。整备在选关原版绘制之后、不透明底上整屏重画（`PaintOverSelect`；3D 预览的洞里不会透出选关窗口）。
  - 地图开着、在动：`whole`。地图 + 面板 + 标题整屏盖在原版绘制之后。
  - 地图开着、静止：`frames`。保持 §8.1 的做法，只盖空框，留下原版的缩略图和简介窗口。
  - 其他情况：`none`。
- 整备的保留什么时候结束（`MapShown`）：本帧地图确实盖住了原版绘制（`DrawOver` 画成功），或选关已静止。
- 地图 → 整备：`room_ui` 拿到地图 B / Esc 的打开请求（`AskOpen(tabs::kMission)` → `TakeOpenAsk`）时立刻 `Open(..., waitInput = !hasInput)`。等待期间整备照常画，不读输入、不吃滚轮 / 文字、不走「没有输入就 CommitEdits / 关闭」。画面拿回输入的第一帧变为可操作，并 `Latch` 当前按住的键，回到本部那一下的 B / A 不会被当成新按下。
- 这是「插件画面拥有屏幕」的一般规则：插件画面开着时整屏归插件。原版画面只在静止时、并且是当前地图设计有意保留的窗口才露出（`frames`）。地图重写后不再保留原版窗口，`CoverFor` 对地图恒为 `whole`，运动状态只剩「整备还等不等」这一个用处。

### 11.3 原版外框 `HUiMainFrame`（2026-11-28 阶段 1：插件画面占屏时不画）

- MAINSCRIPT `HQMain`：`g_main_frame.Play("app:/ui/lyt_MainFrame.sgo"); g_main_frame.GetObject().SetDrawOrder(g_fade.GetObject());`。`lyt_MainFrame.sgo` 是 `xgs_ui_object_class = HUiMainFrame`、`ui_type = 4`、`render_mode = 2`，另有 `frame_fade_time 0.2` 和 `frame_slide_x 40`（它自己的淡入与滑动）。
- 绘制层（H，静态）：
  - `0x7E3220(obj, ui_type, b)` 写 `+0x78/+0x7C`，并经 `0x11A45B0` 把层号写到 `+0x30`，再在 `+0x1C` 登记到层表（`0x11C0FB0 → 0x11823B0`，按层号插入有序表）。映射：type 1→5、2→3、3→4、4/7→2、5→7、6→6、8→8。
  - 排序键 `0x11A4470`：无父对象时取 `+0x24 << 16`，有父对象时取父对象的键 + 1。
  - `SetDrawOrder`（脚本方法，实现 `0x7151E0 → 0x11A4560`）把对方存进 `+0x38/+0x40` 当作排序的父对象，所以外框排在 `g_fade` 之后紧挨着画。
  - `g_fade` 是 `ui::UiFadeScreen`（工厂 `0x94EE00`，`ui_type 3`；Draw `0x94F010` 按 `+0x80` 状态画全屏黑：0 全黑，1 不画，2 / 3 按 `+0x8C / +0x88` 渐变）。
- ~~能否隐藏（M）：两条线索，阶段 1 再定。~~ 已定，见下。
- 外框自己的 vtable 与绘制入口（H，静态）：
  - RTTI `.?AVHUiMainFrame@ui@@` 的 vtable 在 `0x1806D30`，**只有构造函数 `0x8C0910` 在 `0x8C0958` 写它**（`lea rax,[rip+0F463D1h]; mov [rdi],rax`，refs 只有这一处）。所以改它的槽只影响外框，不影响别的界面。
  - 槽 2（`0x1806D40`）= `0x7FA970`，即 `HUiBase::Draw`（与 HQ `0x1804DE8`、房间 `0x180AC50` 槽 2 是同一个函数，armory.cpp 已按这份契约挂钩）。槽 1 = `0x8C12B0`（更新：里面调 `HUiLayout` 更新 `0x84B490`），槽 5 = `0x8C11D0`（析构，`free(this,0x950)`）。
  - `HUiBase::Draw` 第一步 `0x7FA9AA mov [rcx+15Dh],al`（`al = [rcx+15Ch]`）：把「本帧显示」标志抄到「上次画过」。其余是 xgl 状态（`ctx+0x78 |= 2` 等脏位、`0x10ffc40 / 0x10fffa0` 成对压入弹出）和布局树绘制 `0x7EC790`，返回值是上一次调用剩下的 rax，调用方不读（同 armory / worldmap 的钩子）。
  - `+0x15D` 的读者只有 `HUiBase` 更新 `0x7FB13D`：`+0x460` 或 `+0x18 & 0x40` 时沿用上次的可见性，再据此推进淡入淡出 `+0x46C`、写 `+0x15C`。
- 选哪条（H 推理）：
  - `+0x18 |= 0x40`（不参与绘制）也会改它更新里的可见性分支（`0x7FB136 test byte [r14+18h],40h`），淡入淡出与可见性随之走另一条路，恢复时要还原它的状态。**不用。**
  - 换外框自己的槽 2：只在钩子里不调原版绘制，更新（槽 1）完全不碰；跳过时照原版第一步写 `+0x15D = +0x15C`，它的更新读到的与画过时一样。**用这条**（`src/ui_chrome.cpp`，签名查 `0x8C0958`、`0x7FA970` 开头、`0x7FA9A0` 的 `+0x15D` 写入，不符就 `REFUSED`、外框照画）。
- 何时不画（`ui_chrome_logic.h FrameCover`，L 设计 / H 离线测）：插件画面本帧整屏画成功时标记「外框的下一次绘制不画」——整备 `armory.cpp Paint` 画完、选关 Draw 钩里地图 `DrawOver` 或等待中的整备 `PaintOverSelect` 画成功（`drew`）。外框每帧画一次，不论排在插件画面之前还是之后，最多晚一帧开始隐藏、晚一帧恢复；插件画面不再画，下一次外框就照画，没有要还原的状态。
  - 没用 `armoryui::IsOpen()`：它是 UI 线程的状态，外框在渲染线程画；而且「开着」不等于「本帧画出来了」（GPU 不可用、选关滑动中整备已让出画面等）。用「本帧确实画了」做判断，插件画不出来时外框照旧。
  - 联机房间：房间的整备走同一个 `Paint`、房间里的选关走同一个选关 Draw 钩，外框是同一个对象，同样隐藏（M：房间是否也由 `HQMain` 的 `g_main_frame` 画外框没逐个核，只核了 vtable 唯一）。
- 外框上的功能键（供插件底栏补对应项）：外框只**显示**提示条文字，按键本身由当前界面自己读（§8.2），外框不画后这些键照样生效：
  - 选关（布局 `main_frame_setting` 的 `guide_keys`，构造时按 `+0x7B4 & 1` 选一次，H）：`Sys_Control_Description_Mission` = `<A>决定 <B>返回 <Y>变换勋章`；房间客人只看模式 `Sys_Control_Description_MissionView` = `<B>返回 <Y>变换勋章`；键盘版 `Sys_Control_Keyboard_Description_Mission(View)` = `Enter:决定 Esc:返回 Y:变换勋章`（方案 §2 引用的用户 11-28 原文；键盘版文本表本身没核）。
  - 对应的读取者（H，§8.2）：A / Enter = 合并掩码 `0x40` 确定；B / Esc = `0x80` 返回；Y / 键盘 Y = 变换勋章 `0x84ABF0`（切 `+0x854`）；提示条上没写但选关读的：RB / RT / PageUp / PageDown / 滚轮 = 简介滚动。
  - 本部主菜单、房间、士兵 / 武器选择等其它界面的提示条文字没逐个列（各布局自己的 `guide_keys`，**L**）：插件整备 / 地图占屏时这些界面不接输入（整备拿走输入，§11.2），不需要对应项。
  - 插件底栏补的（已做，`worldmap.cpp DrawKeyBar`）：地图页 `变换勋章`（Y）；客人只看模式（不可确定）只显示查看 / 勋章 / 返回，不显示选择 / 决定 / 难度 / 章节。`简介滚动`（RB / RT）没加：插件地图 RB 是章节、RT 是缩放，插件简介不滚动，原版能滚的简介窗口已被盖住。其余由插件页自己的键位表给出（设计稿 06）。
- 风险（M，实机必看）：
  - 外框布局若有可点的按钮（例如鼠标点提示条），隐藏后它的更新仍在跑，点到原来的位置可能仍触发。没逆向 `lyt_MainFrame.sgo` 里有无按钮。
  - 出击准备（枢纽与抽屉底栏）和地图的顶栏 / 底栏都已改用 `uichrome::DrawTopBar / DrawBottomBar`（2026-11-28 收尾），原版提示条的功能键在插件底栏里有对应项（上一条）。外观抽屉仍是旧页面，自带提示行。

### 11.4 需实机确认

- 进本部 / 整备 → 地图：按下到选关第一次绘制之间的 2–3 帧里，本部的 `hide 1` 之后是否还在画（这几帧仍是原版本部 / 整备）。
- 滑动期间整屏盖住；静止那一帧原版保留的窗口才出现，是否有「跳出来」的感觉。
- 等待中的整备是否盖住滑出的选关，选关消失后在本部上接着画，中间没有原版本部菜单。
- 在原版绘制前调用 `0x7F9E90`（只读变换）是否安全。
- 对话框仍在最上层；整备 / 地图占屏时原版外框（标题条、四角圆环、边框、提示条）不再出现，离开后（回本部原版菜单、关掉整备）立即恢复，外框自己的淡入 / 滑动不受影响（§11.3）。
- 第一次进选关时面板在 Start 之前是空的。

## 12. 选关整屏重做（2026-11-28，Map.dc.html / `docs/plans/plan-2026-11-28-armory-redesign.md` §2）

- 现在选关始终整屏盖住原版（`SelectCover` 只剩 none / whole / armory），不保留原版缩略图、勋章、简报窗口；§11 的交接语义不变（整备等待时在滑动中的选关上画整备）。
- 左侧任务列表：`mission_list_logic.h`（分组 已通关 / 接下来 / 未开放，按 10 条一章，筛选 全部 / 未通关 / 本篇 / EDF5 / EDF4.1，打字搜任务名与地名）。原版光标仍由 Focus `0x953350` 驱动；给原版 OnUpdate 的输入副本去掉上下左右位（held `+0x4520` / pressed `+0x4524` / repeat `+0x4528`，各手柄 `pad*0xDD0+0xDB8/DBC/DC0`），选中那一帧还去掉决定位 `0x40`。
- 难度（H 静态）：GS+0x4C 当前难度，GS+0x300 非 0 时五档，否则三档（难度对话框构造 `0x88623E`：`mov rax,[GS]; mov ecx,[rax+4Ch]; cmp byte [rax+300h],0`）。设置函数 `0xDC0A0(GS, d, true)` 同时写 GS+0x4C 和存档副本 +0x57A8。地图上就地改难度调它；出击时原版难度对话框仍会弹出，已预选这个难度。房间里（`edf41net::Online()`）难度只显示（变暗），不在地图上改。
- 简报：TXT 行（GS+0x248）的第 1 个子节点，SGO 原始 12 字节节点，类型 3 = 字符串。
- B / Esc：`armoryui::AskOpen(tabs::kPlayer)` 并放行原版返回（`0x84B544` 的返回位检查仍在必需签名里）；搜索中按 B 只清搜索、吃掉返回位。
- 房间客人（`+0x7B4` bit 0 为 0）：列表跟随房主光标（原版光标），只能看地图和返回。

### 12.1 需实机确认

- 去掉方向位后原版列表不再自己移动，Focus 每帧跟得上；B 进 出击准备 的时序。
- WM_CHAR 是否送到游戏窗口（搜索），手柄 X / LT / RT 映射。
- 简报子节点 1 的内容是否就是原版简报全文。
- 房间里 GS+0x4C 是否由房主同步；客人看到的难度是否正确。

### 12.2 皮肤：任务外观（2026-11-29，「ui风格换成原版风格吧。并且支持根据任务调整颜色，bgm之类的」）

- **配色从哪来**（H 静态，签名审计 `tests/worldmap_sig_audit.py`）：任务表 MissionList 行的第 7 列（`0xE0950(GS+0x130, row)`）。`0x840A30(ecx=row)`：`mov rcx,[GS]; add rcx,130h; call 0xE0950`，再 `mov edx,14h; call 0x119D1B0`，把它作为 UI 消息 0x14 发给 HUiBG。HUiBG 按它选四张背景层之一（`0x93F750` 不做越界检查）。同一个值也决定原版窗口的配色：0 = 基础（蓝 / 绿），1 = B（橄榄 / 琥珀），2 = C（绿 / 橙），3 = 外星基地，原版用 B 套。超出 0..3 按 0 处理。映射是 `ui_skin_logic.h ThemeOf`。
- **选关跟随光标行**：`Describe` 每帧取光标所在行的 `MissionTheme`，把配色和背景层交给整屏（`ChromeCanvas` 的 `c.set`、海面底色 `uiskin::ScreenBase(bg)`），原版窗口 / 按钮 / 光标 / 格子贴图都按这个配色换套。原版 HUiBG 的层由原版自己换：选关刷新在 `0x8A5A79` 调 `0x840A30(row)`、在 `0x8A5AA7` 调 `0x8406E0(row, dl=1)`。插件只换自己画的部分，不额外调这两个函数（H 静态；实机切换时机 M）。
- **贴图**：安装器 `tools/ui_skin.py` 从玩家的 Root.cpk `UI/` 里取原版 DDS（`WINDOW09_COMMON` / `BUTTON02_MAIN` / `CURSOR01` / `WEAPONSEL_CELLBASE`，各有基础 / .B / .C 三套），写成 `Mods/Plugins/EDF6VehicleCrew.uiskin.bin`。插件 `src/ui_skin.cpp` 读一次这个文件，按 `ui_skin_logic.h Slices` 切片绘制：窗口和格子用 9 宫格，按钮和光标用 3 段。文件缺失或尺寸不符时记一行日志，这些部件不画，不画手绘替代（安装坏了，「不做兼容层」）。
- **字体**：原版菜单字体（游戏启动时用 AddFontMemResourceEx 从自带字体文件加载）。简中 `AR UDJingXiHeiG30 BD`，繁中 `AR UDJingXiHeiB5 BD`，其它语言 `FTT-NewCezanne DB`（`src/ui_text.cpp FaceFor`）。这几款本身是粗体，粗体标签也用 FW_NORMAL，否则 GDI 会再加粗一次。
- **缺字检查**　`menu_text_fonts` 用本机 `Root.cpk` 的三种菜单字体，在独立进程中注册字体并用 WARP 离线绘制。英、简中、繁中、日文各选一个原字体缺字、另一种字体全段都能显示的例子。逐像素核对整行、自动换行及整备界面已分行的段落。对照图由指定字体的字形编号直接绘制，避免系统逐字补全。没有游戏字体或 WARP 时报告跳过。
- **推断（未实机）**：
  - 按钮、光标的 3 段切法是插件的近似：原版用网格包住这些贴图来拼按钮。
  - `Geometry` 里各部件的边距是按贴图 alpha 的外接框量出来的。
  - 窗口半透明的程度是否和原版一致，未核对。

### 12.3 音效与 BGM

- 原版 UI 音效：`0x7B2860(SeManager=[0x20B2950], name, nullptr)`。原版调用点 `0x83FA09` 的写法是 `xor r8d,r8d; lea rdx,[L"カーソル移動"]; mov rcx,[0x20B2950]; call 0x7B2860`。插件按 SE 名播放这三个音效：`カーソル移動`（光标移动）、`決定`（确认）、`キャンセル`（取消）。三个名字都以 UTF-16 存在 EDF.dll 里，由审计核对。
- 选关里谁放音效：
  - 插件自己做的动作由插件放：光标所在任务或难度改了、任务包菜单、叠点列表、清空搜索、点击确认。
  - 键盘 / 手柄的确认和返回交给原版，原版自己放音效，插件不重复。这条是推断（M）：点击确认时原版按钮没有被按下，没有声音，所以插件补一声 `決定`（`AfterStock`）。
- BGM：选关不切（原版刷新时已按光标行调 `0x8406E0`，见 §12.2）。整备的做法见 `docs/re/armory-re.md` §7。

### 12.4 叠点任务列表（「重叠的任务点的列表可以留吧，就是做的不好砍，重做一下」）

- 缩放聚合（§13）保留：拉远时合成的标记照旧，放大照旧会分开。合成的标记还能打开它的任务列表。
- **打开 / 关闭**：
  - 点合成的标记打开它的列表；再点同一个标记关闭列表，并 `ZoomInto` 放大到它分开。
  - Space（搜索时除外）或手柄 L3：开关光标所在组的列表。
  - B / Esc：关闭列表（这一帧吃掉返回位，不会退出选关）。
  - 点地图空白处：关闭列表，并开始拖动地图。
  - 切任务包：关闭列表。
- **内容**（`worldmap_logic.h StackEntries`）：组里的任务按 `BetterLead` 排序（接下来 > 分支 > 已通关 > 未开放）。每行画状态标记、当前任务圆环、任务名，地名靠右。最多显示 `kStackRows`（7）行，`StackFirst` 滚动，让光标所在行保持可见；有更多行时画上下箭头。标题是「地名：n 个任务」（`hudtext mapStackHead`）。
- **位置**（`StackPlace`）：
  - 依次试标记的右、左、下、上，每个方向都先平移进地图区 `kMapArea`。
  - 取第一个既不盖住这个标记、也不盖住选中任务标记（半径 + 12）的位置。四个方向都不满足时，取盖得最少的那个。
  - 列表和标记之间画一条引线。
  - ctest 在整张地图的网格上验证：列表总在地图区内，从不盖住自己的标记。
- **操作**：
  - 上 / 下（键盘、手柄、滚轮在列表上）：`StackStep` 移动一行，不循环；光标不在组里时，下键到第一行、上键到最后一行。
  - 点某行：选中这个任务；点光标所在的那行：确认。
  - 选中的任务就是左侧列表的光标和右栏的简报，三处是同一个光标（`ChooseEntry`），所以始终联动。
- **跟随与收起**（`LayStack` / `StackGroup`）：列表锚在一个任务上，即光标所在的任务（打开时若光标在组里），否则锚在第一行。
  - 每帧按锚点重新找它所在的合成组，列表跟着组移动；组拆开时跟随锚点所在的那一半，行重新读取。
  - 放大到展开（`ExpandZoom`）、组移出地图区、或光标离开这组任务时，列表收起。
- **按键栏**：列表可用时，「同点任务 L3 / Space」代替缩放视图那一项（`uichrome kMostKeys=8` 放不下第 9 项）。
- 测试：`tests/worldmap_test.cpp Stacked()`（排序、四方向放置、贴边、避让选中任务、全图网格、行命中、步进、跟随、展开、拆分）。

### 12.5 需实机确认（§12.2–12.4）

- 每种配色（第 7 列 0 / 1 / 2 / 3）的贴图和字体，看起来是否像原版；切光标行时配色是否立刻跟上。
- 原版音效是否重复（键盘确认 / 返回时只响一声），点击确认是否有声音。
- 叠点列表：点击 / Space / L3 / 滚轮 / B 都能用；缩放时列表跟随或收起；不盖住选中的任务；拖地图时不会误开列表。

## 13. 标记按缩放聚合、任务包菜单（2026-11-29，`docs/feedback/feedback-1129-worldmap-packs.md`）

- **筛选**只剩 全部 / 未通关。选关列表只装当前模式这一个任务包的任务，本篇 / EDF5 / EDF4.1 三个筛选要么与「全部」相同，要么为空，所以删掉了。`ml::Item` 也去掉了 pack 字段。
- **标记**（`worldmap_logic.h` `Gather`）：每帧按屏幕坐标把任务分组。
  - 拉远（缩放 < `ExpandZoom`）：同一地点的任务，以及屏上中心距离 < `kGatherGap`（44 px）的地点，合成一个圆盘，中间写任务数，按组里最该去的任务命名（排序：接下来 > 分支 > 已通关 > 未开放）。圆盘中心按任务数加权。
  - 缩放 ≥ `ExpandZoom`：每个任务各占一个位置，同一地点的任务按黄金角螺旋排开（第 k 个位于 `kSpreadStep*sqrt(k+0.5)` 处）。展开半径 `SpreadReach` 互相重叠的组仍然合并。
  - 点合成的标记：`ZoomInto`，用 `SplitZoom` 放大到它刚好分开。至少放大一档，最多放大到 `ExpandZoom`，并以组中心居中、平滑过渡。点单个任务：选中它；再点已选中的任务：确认。旧的叠点弹出列表（`PinEntry` / `EntriesAtPlace` / `PopupBox`）已删除，按 §12.4 重做。
  - 航线从当前任务的标记画到后续任务的标记。标记不在地点本身的位置时（聚合或展开），把两端的偏移沿折线线性分摊。
- **任务包菜单**：顶栏筛选左侧的「任务包：<当前> ▾」芯片（`ml::kPackChip`），菜单在芯片下方右对齐（`PackMenuBox`，最多 `kPackRows` 行，`PackFirst` 负责滚动）。
  - 打开方式：点芯片、按 Tab 或手柄 BACK。菜单打开时，上 / 下 / 滚轮移动光标，确认 / 点击切换，B / Esc / 再按一次 Tab 关闭。菜单占住输入，地图不响应。
  - 当前包在菜单里标绿点，选它不做任何事。
  - 房间客人（不可确认）以及没有可列的包时（`MissionPacks` 返回 0）不显示芯片和按键提示。
  - 切换流程见 `docs/re/pack-switch-re.md` §6：合成一次原版「返回」回到 HQ，由 HQ 执行切换。

### 13.1 需实机确认

- 滚轮和 LT / RT 缩放的手感，`kGatherGap` / `kSpreadStep` 的密度，以及名字的避让是否够用。
- 航线端点贴到聚合 / 展开后的标记上，弯折是否自然（只对 copy 0 那一份做了偏移）。
- 合成返回之后的落点（见 pack-switch §6.1），以及房间里芯片确实不出现。
