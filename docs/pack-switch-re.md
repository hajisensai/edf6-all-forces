# HQ 主界面 Q / E 切换任务包（`src/pack_switch.cpp`）

2026-11-26，静态逆向（`EDF.dll` TimeDateStamp `0x678CCB46`，地址为 RVA）。地址与契约由 `tests/pack_switch_native_audit.py` 对真文件核对，纯逻辑由 `tests/pack_switch_test.cpp` 覆盖。实机见 §5。

## 1. 需求与做法

原版换任务包要「回到标题 → 选存档 → 任务包」。插件在离线 HQ 主菜单（`ui::HUiHQMain`）按 `Q` / `E`（手柄 `LB` / `RB`）切到上一个 / 下一个任务包，回到同一个 HQ。

做法不碰存档格式，全程借脚本自己的路径：

1. HQ 的 OnUpdate（vtable `0x1804DD8` 槽 1，原版 `0x89F740`）里读按键沿；HQ 被盖住（`GetInput 0x8DAD00` 返回空）、整备开着、世界地图占着按键时不响应。
2. 选目标模式（§3），记下来，调 `0x7E3180(10)` 关 HQ：这就是原版「回到标题」确认框 Yes 的 `set_close_exit 10`（`LYT_HUIHQMAIN.SGO` 的 `ButtonGotoTitle`）。脚本 `HQMain()` 看到 `Hui_HQMain_Return_GotoTitle`（`UI_COMMON_CONST.H` = 10）就 `SaveAllData_ReturnTitle(true)` 存档，然后 `return "StartToTitle"`。
3. `main()` 用 `"string " + routine + "()"` 调 `createCoRoutine`（`0x12946F0`）。插件钩它：有待切换的模式、且请求的是 `string StartToTitle()` 时，换成 `string AF_PackSwitchN()`。
4. 这个例程第一次用时编进 MAINSCRIPT 的模块（`asCModule::CompileFunction`，`asCOMP_ADD_TO_MODULE`）：
   `string AF_PackSwitchN() { if( ApplyModeNo(N) ) return "HQMain"; return "StartToTitle"; }`
   `ApplyModeNo(int)`（MAINSCRIPT.AS）是大厅里切模式用的脚本函数：`ModeChangeFixup` 保住主块，`SetMode`、`EntryModeImage`、`LoadSaveData_ModeSelect`、`UpdateAchievementCounter`、`UnlockDownloadContents`（插件的任务包存档迁移挂在这里，`airstrike.cpp` `0x70FF87`）。失败时它自己弹框，例程回标题，与原版「回到标题」相同。

任务列表、进度都由 `HQMain` 重新进入时按新模式的存档重建，插件不另外刷新。

## 2. 地址

| RVA | 作用 |
|---|---|
| `0x1804DD8` | `ui::HUiHQMain` vtable（RTTI `.?AVHUiHQMain@ui@@`），槽 1 `0x89F740` OnUpdate |
| `0x8DAD00` | `HUiBase::GetInput(this, ctx)`，被盖住 / 过渡中返回空 |
| `0x7E3180` | `(int code)`：写 UI 退出码 `0x20B39D8`（`GetUiExitCode` `0x70EA90` 读它）并发关闭请求 2；`ResultCallback` 的 `set_close_exit`（`0x84FA62`）调它 |
| `0x12946F0` | `createCoRoutine(out, const std::wstring* decl)`：`asGetActiveContext`（`0x11E5290`）→ `ctx->GetFunction(0)`（vtable `+0x148`）→ `->GetModule()`（`+0x30`）→ 声明经 `0x40890` 转窄串 → `GetFunctionByDecl`（`+0x68`） |
| `0x1AEE1F8` | `asCModule` vtable（AngelScript 2.28.2）：槽 6 `CompileFunction` `0x1233650`，槽 13 `GetFunctionByDecl` `0x1233B90` |
| `0x20B2890` | GameStatus：模式数组 `+0x20`、个数 `+0x30`、当前下标 `+0x38`；模式的 ModeList 项 8（在线）`+0x68`、9（内容）`+0x74`、10（类型）`+0x80` |

`tests/autopilot` 也钩 `createCoRoutine`（5 字节 jmp）。插件看到函数头已是 `E9` 时接在它后面（原目标当作下一跳），所以两者装载顺序无关。

## 3. 轮转规则

- 只在**离线剧情模式**之间转（项 8 = 0、项 10 = 0，即任务包对话框列出的那些），按 ModeList 顺序，首尾相接；在线模式永远不选。
- 未拥有的任务包跳过：判定与任务包对话框同一个（`0xD92B0`，插件给自己的任务包加的归属钩子 `edf5campaign.cpp` `OwnedHook<0>`）。
- 没有别的可选任务包时不动，只记一行日志 `PACKSWITCH ...: no other mission pack`。

## 4. 没做的部分

- **联机**：联机走待机房间，不经过 HQ 主菜单，房间的任务包在建房时定。房主在房间里切任务包并同步给客人，要走房间自己的换模式消息并更新房间属性（DLC / MISSION_NO / AF_PACK），另做。
- **世界地图**：HQ 默认自动打开出击准备（`AutoSortiePrep=1`，2026-11-29 起不再自动开选关地图；地图从出击准备的「出击」打开），地图上 `Q` / `E`、`LB` / `RB` 已用来切整备页签，所以只有回到 HQ 主菜单时才能切任务包。
- **DLC 默认解锁**：没做。原版 DLC 任务包是付费内容，插件把未购买的 DLC 视作已拥有就是绕过购买，不做。本功能照原版归属判定跳过未拥有的包。

## 5. 实机（2026-11-27，`drive.py run M001 --hq`）

- 按键 E×4、ESC×3（总部根菜单）、Q、ESC、E、Q，七次都切了：日志 `PACKSWITCH E: mode 0 -> 2`、`2 -> 4`、`4 -> 6`、`6 -> 8`、`Q: 8 -> 6`、`E: 6 -> 8`、`Q: 8 -> 6`，每次后面都有 `StartToTitle -> string AF_PackSwitchN()` 和 `WEAPONREC save ...MAIN.GST`（照原版「回到标题」存档）。ESC 在根菜单不打开任何东西，不影响下一次切换；待切换模式在脚本下一个例程开始时取走（`Take`），不会残留。
- **新旧两个 HQ 同时更新**：关掉的旧 `HUiHQMain` 在新 HQ 出现后还会再跑约 0.27 s 的 OnUpdate（日志里两个指针每帧交替 `ROOMUI screen A (HQ) replaced by B (HQ)`，每次切换 37 行）。`room_ui.cpp` 原来每次「换屏」都 Forget 并在该屏重新建原生「整备」按钮，交替的结果是新 HQ 的按钮列表里留下十几个孤儿「整备」按钮（截图：切换后「整备」压在「出击」上、列表出现滚动箭头）。修法：`room_ui_logic.h` `ScreenTrack`，被新对象替换的旧对象记为 retired，它的帧直接走原版更新，直到它的析构（`Unretire`）；正在跟随的对象先析构时清空 retired（还活着的旧对象可以重新跟随）。日志改为每次切换一行 `replaced by ...: the old one's frames pass through until it ends`，旧对象析构时一行 `ended after it was replaced (N of its frames passed through)`。
- 原版 HQ 主菜单没有 Q / E（LB / RB）用途：`LYT_HUIHQMAIN.SGO` 只有按钮的 `CallWindow` / `set_close_exit` 等动作，没有翻页 / 肩键动作，底部按键提示只有「决定」；`HUiHQMain::OnUpdate`（`0x89F740`）只调基类更新和描述文本，不读按键。插件自己的世界地图与整备占用 Q / E 时（`MapHoldsKeys` / `armoryui::IsOpen`）不响应。

## 6. 世界地图里切任务包（2026-11-29，`docs/feedback-1129-worldmap-packs.md`）

§4 原来写「只有回到 HQ 主菜单时才能切」，现在选关地图顶栏加了「任务包：<当前> ▾」菜单。它和 Q / E 走同一条路，不另写切换：

1. `MissionPacks`：列出模式表里当前可选的模式和当前模式。判定与 Q / E 相同：当前模式必须是离线战役（`offlineStory`），候选必须 `selectable`，未拥有的 DLC 不列出。当前不是离线战役时返回 0，地图上不显示芯片，联机房间因此也不显示。
2. 地图选中一个包：`AskMissionPack(mode)` 先按现在的表再核一次，然后对 `mapAsk` 做 CAS（-1 → mode）。如果已经有 Q / E 待切（`pending`）或已有地图请求，就不登记。
3. `worldmap.cpp` 置 `ui.leave=1`。到选关下一个拥有输入的帧，它把输入副本清空（`CopyStripped(..., 0xFFFFFFFF)`），只按下原版「返回」位 `0x80`（`PressBack`：合并 pressed 掩码和各手柄记录），交给原版 OnUpdate。原版返回关掉选关，回到裸 HQ。这一下不调 `armoryui::AskOpen`，不进出击准备。之后 `leave=2`，选关拿到空输入，直到它析构。
4. `HqUpdate`：HQ 在更新前后都拥有输入、`mapAsk>=0`、并且没有 Q / E 待切时，调 `SwitchForMap`。它取走请求，按当时的模式表再核一次，再照 Q / E 的做法 `Ask(pending,to)` 并调 `0x7E3180(10)`（回到标题）。脚本下一个例程 `StartToTitle` 被替换成 `AF_PackSwitchN()`，和 §3 / §5 相同。
5. `CoRoutineHook`：HQ 在执行 `SwitchForMap` 之前就开始了别的例程时，丢弃 `mapAsk`，并记一行日志 `the world map's pack N dropped`，避免请求留到以后误切。

### 6.1 需实机确认

- 合成的返回确实关掉选关、落在 HQ 主菜单（而不是出击准备），HQ 下一帧拥有输入并切换。
- 原版选关是否也用手柄 BACK（View）做别的事。地图把 BACK 的上升沿当作打开菜单，并且吃掉了这一帧。
- `leave==2` 之后如果选关没有关（比如原版忽略了这次返回），地图会一直拿到空输入、无法操作。目前没有观察到这种情况，代码也没有为它写退路。
- `CopyStripped` 失败时 `leave` 回到 0，但 `mapAsk` 还挂着：之后回到 HQ 主菜单时会切过去，或在下一个例程开始时被丢弃。
