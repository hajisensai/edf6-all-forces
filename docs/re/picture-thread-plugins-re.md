# 画面线程与联机、VR 插件

核查对象为 split-05。原版依据 Steam 17055427 的 `EDF.dll` 静态索引（时间戳 `0x678CCB46`，SHA-256 前 12 位 `0d5092393a1b`）。全军出击基线 `bb1c81af0`，另核对快照提交 `7a4668025` 及测试 `e5520829d`，已在本地整合点 `a852354ed` 复查。EDF6Coop 的核对版本取本机源码主线 `d16ee88`（含 #61）。本地最近发布标签 `v2.11.0` 指向 `c098703`，没有下表中 #61 新增的八处状态同步补丁。另一份旧工作树未作为基准。代码位置以各自的核对提交为准，静态分析以本地原版索引的地址和调用关系为准，不推断玩家当前加载了哪个版本。

**表 B 的 28 处均未与这版 Coop 的补丁相交。雷达在渲染命令消费时仍可能读到联机玩家的活对象。** 拆分前要保证雷达工作在对象有效的窗口内完成。仅等生产者把工作写进队列不足以保证安全。VR 保持与帧门互斥。检查的是静态路径，未启动游戏，也未做双机验收。

## 交接时必须保持的顺序

1. **保留原游戏线程上的推进次数和先后。** 应用槽 `0x17E91B0` 进入 `0x705530`。原版 `Application` 虚表 `0x17E91A8` 的槽 1 指向该入口。其 `0x705633`、`0x705693`、`0x7056AE` 依次是 Steam 回调、网络更新和 EOS 核心更新，均在 `0x705715` 的 System 更新之前。原有 `SteamGuard`、`NetGuard`、`EosGuard` 只在 `Steps()` 允许时调用。它是按一次应用更新放行，追多步不等于重复泵多次，零步画面也不能补发。依据 AF `src/frame_rate.cpp:64,313–317,517–522` 和 `docs/re/unlimited-fps-re.md:84,236`。
2. **保留回调链。** 索引中 `0x788460` 唯一直接调用者是 `0x705693`。常规房间路径从 `0x788650` 到 `0x789D30`，经注册回调到 `0x735D10` 再到 `0x7370D0`，其中 `0x7375C0` 调用 `0x75D2E0`。回调绑定由虚表 `0x17EC410` 槽 2 与注册引用 `0x736D40` 交叉确认。`0x789D30` 还有 `0x787145` 来源，因此不能把房间更新的全部入口缩为一处直调。依据 Coop `docs/net-re/sync-fundamental.md:19–21`、`M/netsync.cpp:386–403` 和原版索引。
3. **EOS 的 Tick 也有另一个调用上下文。** 普通帧从 `0x12ADB30` 在 `0x12ADB4D` 调 `EOS_Platform_Tick`，导入槽为 `0x1755100`。核心更新另有 `0xCD468` 等待回调中的调用，回调地址在 `0xCCA0C` 被取用。保留该等待路径，不能据静态地址断定其线程号。Coop 先装直连，再装房间，再装可选的重加入层。三个 Tick 包装都启用时从 `M/syncmarker.cpp:430–449` 经 `M/lobbystate.cpp:384–391` 到 `D/eos_hooks.cpp:2887–2921`，三者均先调下层再处理本层事务。注册次序见 `M/plugin.cpp:785,813–821,983–990`。保留回调相对于原游戏更新的先后顺序。
4. **菜单更新与设备端执行是两个边界。** `0x7058F7` 进入 `0x119D270`。更新遍历经 `0x119D746`、`0x11A45C0` 分派槽 1，可能调用房间 `0x180AC48` 和菜单 `0x1806D38`。前者更新房间面板，后者读登录身份、按键和会话并刷新菜单。语音提示 `UiVoiceChat_Notify` 槽 1 为 `0x961140`，内部两次取得成员列表。UI 更新留在原调用线程，操作期间不能释放对应成员和面板。依据 `M/roomview.cpp:660–670`、`M/hostmode.cpp:385–424`、`M/fakemembers.cpp:68–96` 及原版三个虚表。**HUiMainFrame 是菜单对象**，与应用对象使用不同的虚表。
5. **雷达会在排队之后再读成员。** UI 遍历的 `0x119D790` 调 `0x11A4610`，后者在 `0x11A462A` 选用 `0x11A43A0` 作为渲染环回调。消费时 `0x11A43EA` 调用 UI 槽 2。`HUiHudRader` 虚表 `0x17FCF10` 槽 2 为 `0x82B4D0`，由 `0x82BCB2` 走到 `0x82A030`，再经 `0x82A205` 调 `0x7FFBD0`。这里的 `0x7FFD95` 可进入 `PlayerTagIndexHandler`，直接读当前成员 `+0x48`，写本次标签输出。即使颜色表本身不可变，成员也有销毁和换槽风险。这个入口随 `Mission.Extend` 安装，**与是否启用扩展配色分开**。依据 `M/plugin.cpp:256–277,585`、`M/patches.cpp:319,354`、`M/mission.cpp:207–215,505–508`、`M/hud.cpp:32–50`、AF `docs/re/enemy-control-radar-re.md:7`。
6. **守卫以真实执行边界为准。** 若让原版 UI 在独占窗口内录制，必须有涵盖设备线程消费完成的凭据，或能证明消费者只用自己的不可变副本。不能证明时，遇到上述 Coop 活对象路径应拒绝启用画面分线程，记录具体入口（例如 `PICTURE refused: coop PlayerTagIndexHandler`）。保持原流程，不修改 Coop。房间或任务切换、加载和退出也适用。发现任何未能归属的帧入口时不能从表 B 的“否”推断它允许并发。快照采样线程只制作测量视图，`AF/snapshot_probe.cpp:107–150,287–334`、`AF/snapshot.h:155` 并没有替 UI 消费者持有联机成员。

## 表 A　联机入口和线程

下文 `D` 代表 Coop 的 `src`，`M` 代表 Coop 的 `multislot/src`，`AF` 代表本项目的 `src`。行号均以开头列出的版本为准。对外部项目的行号，前缀只表示源码目录。地址均为十六进制 RVA，长度为十进制字节。

### 计数和证据边界

在 Coop 的 70 个非测试 `.cpp` 实现文件中，按行统计 `hook` 后接大写字母、`Redirect`、`Detour`、`SetWindowsHook`、`CreateThread`、`std::thread`，依次为 76、35、0、0、5、6，共 **16 个文件的 122 行**。其中有声明、注释和同一函数的注册与定义。另查了表驱动的写入、虚表、导入包装、异常回调和 `std::jthread`。不能把关键词命中数当成补丁数。

| 对应源码 | 命中行数 | 核查范围 |
| --- | ---: | --- |
| `D/eos_hooks.cpp` | 77 | 238、351、644 为上下文，1263 为清理线程。其余覆盖包装定义、复用及 3714–3732、3801–3835 的导入注册，详见 A2 |
| `M/lobbystate.cpp` | 11 | 734、853 和 874–879、881–883 |
| `M/syncmarker.cpp` | 7 | 561、753 和 788–792 |
| `M/plugin.cpp` | 7 | 173、280、369 组织重定向，785、801、813、816 装导入 |
| `M/netlog.cpp` | 7 | 730、758–759 操作导入，765、767、782 是同一退出槽的大小写查找和恢复，845 逐项注册 |
| `M/hostdatanet.cpp`、`M/packetfit.cpp` | 2 + 1 | 634、846 和 882，实际导入见 A2 |
| `M/crashlog.cpp`、`M/hitauthgame.cpp`、`M/hostdataprompt.cpp`、`M/log.cpp`、`M/updatecheck.cpp` | 5 | 各一次创建线程，地址见 A3 |
| `D/direct_net.cpp`、`D/ext_net.cpp`、`D/updater.cpp`、`D/upnp.cpp` | 5 | 分别 1、1、1、2 处，`D/eos_hooks.cpp:1263` 已计入首行 |

**触发者列按静态执行路径归类，未实测线程号。** “网络”指游戏网络或房间调用方，正常帧随原游戏线程。菜单和进入、离开房间可有独立入口。“模拟”指角色、战斗、脚本或任务自身的调用者，包含原有作业调度，不保证与网络入口同一线程。“UI 更新”指 UI 遍历或界面构造者。“UI 消费”指渲染命令的消费端。“调用方”表示没有静态证明其线程唯一。游戏回调没有自动转到 Coop 工作线程。

“验号”指是否把当前线程与游戏线程逐次比较并阻止错误线程进入。“另写”指 Coop 自建线程直接写游戏对象。两列“无”表示相应实现中未见此行为，不证明没有其他调用方。上下文中的线程号记录、所有者进程检查、异常递归保护另行说明。

### A1　原生入口

覆盖 **138 个不同回调位置**，含 81 处函数内回调、32 处调用重定向、25 个虚表槽。`0x790887` 有两份同宽声明，实际只装一个处理链。分组、重复点处理和按配置启用见 `M/plugin.cpp:192–200,219–313,369–445,711–721,889`。表中含诊断、离线演练和可选功能的候选位置，不能据此断言这些功能同时开启。

| 声明位置 | RVA / 长度 | 触发者 | 读写对象和处理依据 | 验号 | 另写 |
| --- | --- | --- | --- | --- | --- |
| `M/patches.cpp:110` | `0x73B5CC` / 5 | 网络 | 读房间人数与容量，整理房间信息返回值，`M/rooms.cpp:222` | 无 | 无 |
| `M/patches.cpp:113` | `0x78BDE2` / 5 | 网络 | 读成员数供满员筛选，`M/rooms.cpp:227` | 无 | 无 |
| `M/patches.cpp:141` | `0x9606AE` / 5 | UI 构造 | 按语音 HUD 记录所需大小分配游戏缓冲，`M/plugin.cpp:285–287` | 无 | 无 |
| `M/patches.cpp:196` | `0x8FBABE` / 5 | UI 更新 | 重建房间成员面板，`M/roomview.cpp:660` | 无 | 无 |
| `M/patches.cpp:197` | `0x8FFE45` / 5 | UI 更新 | 刷新房间成员面板，`M/roomview.cpp:660` | 无 | 无 |
| `M/patches.cpp:203` | `0x180AC48` / 8 | UI 更新 | 读房间，更新标签、输入和面板，`M/roomview.cpp:662–670` | 无 | 无 |
| `M/patches.cpp:212` | `0x901170` / 5 | UI 更新 | 读房间列表，限制输出成员数，`M/fakemembers.cpp:68–96` | 无 | 无 |
| `M/patches.cpp:213` | `0x9611F6` / 5 | UI 更新 | 读语音 HUD 成员列表，限制输出人数，`M/fakemembers.cpp:68–96` | 无 | 无 |
| `M/patches.cpp:214` | `0x961373` / 5 | UI 更新 | 读语音 HUD 成员列表，限制输出人数，`M/fakemembers.cpp:68–96` | 无 | 无 |
| `M/patches.cpp:222` | `0x7435F7` / 6 | 网络 | 填 Steam 建房容量，`M/hostmode.cpp:165` | 无 | 无 |
| `M/patches.cpp:224` | `0x742A9D` / 8 | 网络 | 填 EOS 建房容量，`M/hostmode.cpp:174` | 无 | 无 |
| `M/patches.cpp:227` | `0x742AF3` / 7 | 网络 | 设置房间语音参数，`M/hostmode.cpp:191` | 无 | 无 |
| `M/patches.cpp:229` | `0x749C91` / 5 | 网络 | 更新房间容量，`M/hostmode.cpp:209` | 无 | 无 |
| `M/patches.cpp:231` | `0x749CBF` / 5 | 网络 | 调整房型发布值，`M/hostmode.cpp:217` | 无 | 无 |
| `M/patches.cpp:232` | `0x749CC6` / 5 | 网络 | 调整房型发布值，`M/hostmode.cpp:217` | 无 | 无 |
| `M/patches.cpp:233` | `0x749CCD` / 5 | 网络 | 调整房型发布值，`M/hostmode.cpp:217` | 无 | 无 |
| `M/patches.cpp:234` | `0x749CD4` / 5 | 网络 | 调整房型发布值，`M/hostmode.cpp:217` | 无 | 无 |
| `M/patches.cpp:237` | `0x74AC69` / 10 | 网络 | 调整房型搜索范围，`M/hostmode.cpp:225` | 无 | 无 |
| `M/patches.cpp:238` | `0x74AC74` / 10 | 网络 | 调整房型搜索范围，`M/hostmode.cpp:225` | 无 | 无 |
| `M/patches.cpp:239` | `0x74AC7F` / 10 | 网络 | 调整房型搜索范围，`M/hostmode.cpp:225` | 无 | 无 |
| `M/patches.cpp:240` | `0x74AC8A` / 10 | 网络 | 调整房型搜索范围，`M/hostmode.cpp:225` | 无 | 无 |
| `M/patches.cpp:246` | `0x1806D38` / 8 | UI 更新 | 原菜单更新后读身份、按键、房间与装甲设置，`M/hostmode.cpp:385–428` | 无 | 无 |
| `M/patches.cpp:314` | `0x595A03` / 7 | 模拟 | 选取新建在线玩家的装备记录，`M/mission.cpp:77,460–472,501` | 无 | 无 |
| `M/patches.cpp:315` | `0x790887` / 7 | 网络 | 先校验武器，再选任务开始记录。另一声明在 `M/patches.cpp:487`，处理见 `M/weaponguard.cpp:162` 和 `M/mission.cpp:502`，`M/plugin.cpp:192–200,245–263` | 无 | 无 |
| `M/patches.cpp:316` | `0x790927` / 7 | 网络 | 任务同步的武器记录偏移，`M/mission.cpp:77,460–472,503` | 无 | 无 |
| `M/patches.cpp:317` | `0x59DCFA` / 7 | 调用方 | 玩家记录查询偏移，`M/mission.cpp:77,460–472,504` | 无 | 无 |
| `M/patches.cpp:318` | `0x5A4366` / 7 | 模拟 | 玩家对象对应装备偏移，`M/mission.cpp:77,460–472,505` | 无 | 无 |
| `M/patches.cpp:319` | `0x7FFDA3` / 7 | UI 消费或其他调用方 | 兵种 UI 计算装备偏移，扩展槽还读全局状态指针和附表，`M/mission.cpp:77,460–472,506` | 无 | 无 |
| `M/patches.cpp:320` | `0xDFD27` / 7 | 调用方 | 玩家配色的装备偏移，`M/mission.cpp:77,460–472,508` | 无 | 无 |
| `M/patches.cpp:321` | `0x591914` / 7 | 模拟 | 玩家配色索引偏移，`M/mission.cpp:77,460–472,509` | 无 | 无 |
| `M/patches.cpp:325` | `0x1D6EDC` / 9 | 模拟 | 析构任务上下文时调整玩家计数，`M/mission.cpp:236` | 无 | 无 |
| `M/patches.cpp:326` | `0x1D968E` / 8 | 模拟 | 限制出击位置表迭代范围，`M/mission.cpp:83` | 无 | 无 |
| `M/patches.cpp:329` | `0x1D98B6` / 5 | 模拟 | 写远程玩家标记，`M/mission.cpp:120` | 无 | 无 |
| `M/patches.cpp:330` | `0x1D9A3B` / 5 | 模拟 | 重定向远程标记表，`M/mission.cpp:133` | 无 | 无 |
| `M/patches.cpp:331` | `0x1D99F2` / 7 | 模拟 | 清空扩展玩家表，`M/mission.cpp:145` | 无 | 无 |
| `M/patches.cpp:332` | `0x1D9A98` / 9 | 模拟 | 读取并修正出击位置，`M/mission.cpp:93` | 无 | 无 |
| `M/patches.cpp:335` | `0x1A19F3` / 7 | 模拟 | 扩展任务脚本、对话与观察者的玩家循环边界，`M/mission.cpp:167,515–520` | 无 | 无 |
| `M/patches.cpp:336` | `0x1A352B` / 8 | 模拟 | 扩展任务脚本、对话与观察者的玩家循环边界，`M/mission.cpp:167,515–520` | 无 | 无 |
| `M/patches.cpp:337` | `0x1A3ACC` / 5 | 模拟 | 扩展任务脚本、对话与观察者的玩家循环边界，`M/mission.cpp:167,515–520` | 无 | 无 |
| `M/patches.cpp:338` | `0x1BAC0A` / 9 | 模拟 | 扩展任务脚本、对话与观察者的玩家循环边界，`M/mission.cpp:167,515–520` | 无 | 无 |
| `M/patches.cpp:339` | `0x1C243F` / 8 | 模拟 | 扩展任务脚本、对话与观察者的玩家循环边界，`M/mission.cpp:167,515–520` | 无 | 无 |
| `M/patches.cpp:340` | `0x1DBA07` / 7 | 模拟 | 扩展任务脚本、对话与观察者的玩家循环边界，`M/mission.cpp:167,515–520` | 无 | 无 |
| `M/patches.cpp:343` | `0x1A3281` / 5 | 模拟 | 读任务玩家并处理区域条件，`M/mission.cpp:176,521–522` | 无 | 无 |
| `M/patches.cpp:344` | `0x1A3451` / 5 | 模拟 | 读任务玩家并处理区域条件，`M/mission.cpp:176,521–522` | 无 | 无 |
| `M/patches.cpp:346` | `0x78E693` / 7 | 网络 | 清空扩展结算物品栏，`M/mission.cpp:242` | 无 | 无 |
| `M/patches.cpp:347` | `0x2C865F` / 7 | 模拟 | 将扩展栏计入物品总数，`M/mission.cpp:254` | 无 | 无 |
| `M/patches.cpp:348` | `0x2C9402` / 6 | 模拟 | 重算物品总数，`M/mission.cpp:264` | 无 | 无 |
| `M/patches.cpp:354` | `0x7FFD95` / 7 | UI 消费或调用方 | 读成员对象 +0x48，写本次标签索引，`M/mission.cpp:207–215,507` | 无 | 无 |
| `M/patches.cpp:392` | `0x8074E7` / 7 | UI 构造 | 写入状态灯纹理参数，引用常量表，`M/hud.cpp:32` | 无 | 无 |
| `M/patches.cpp:394` | `0x802B9B` / 5 | UI 构造 | 按索引设置聊天气泡纹理参数，`M/hud.cpp:35` | 无 | 无 |
| `M/patches.cpp:397` | `0x82A6CD` / 19 | UI 消费 | 读本次雷达栈索引，返回颜色表或调用方颜色地址，`M/hud.cpp:38–50` | 无 | 无 |
| `M/patches.cpp:398` | `0x82A743` / 19 | UI 消费 | 读本次雷达栈索引，返回颜色表或调用方颜色地址，`M/hud.cpp:38–50` | 无 | 无 |
| `M/patches.cpp:404` | `0x1D6CD5` / 5 | 模拟 | 初始化任务及其快照的扩展玩家表，`M/mission.cpp:339` | 无 | 无 |
| `M/patches.cpp:405` | `0x1DD618` / 5 | 模拟 | 初始化任务及其快照的扩展玩家表，`M/mission.cpp:339` | 无 | 无 |
| `M/patches.cpp:406` | `0xD7770` / 5 | 模拟 | 按人数计算耐久倍率，`M/mission.cpp:352` | 无 | 无 |
| `M/patches.cpp:407` | `0x54F0DF` / 5 | 模拟 | 按人数计算伤害倍率，`M/mission.cpp:360` | 无 | 无 |
| `M/patches.cpp:408` | `0x54F1B1` / 5 | 模拟 | 按人数计算伤害倍率，`M/mission.cpp:360` | 无 | 无 |
| `M/patches.cpp:416` | `0x78D6FA` / 5 | 网络 | 写任务同步装备记录和分段缓存，`M/packetfit.cpp:553` | 无 | 无 |
| `M/patches.cpp:419` | `0x790873` / 5 | 网络 | 接收并写回载入记录，缺件时主动读包，`M/packetfit.cpp:664,751` | 无 | 无 |
| `M/patches.cpp:427` | `0x78D756` / 5 | 网络 | 提交分段装备记录，`M/packetfit.cpp:113,574` | 无 | 无 |
| `M/patches.cpp:436` | `0x78EC3D` / 8 | 网络 | 按玩家状态读取并调整同步中的护甲计数，`M/armor.cpp:249,316` | 无 | 无 |
| `M/patches.cpp:437` | `0x595CD9` / 8 | 模拟 | 离线生成时读取并调整本机护甲计数，`M/armor.cpp:249,317` | 无 | 无 |
| `M/patches.cpp:440` | `0x595A12` / 7 | 模拟 | 从在线装备记录读取护甲，只调整本机记录，`M/armor.cpp:284,318` | 无 | 无 |
| `M/patches.cpp:448` | `0x1D8E5F` / 6 | 模拟 | 调整普通敌群数量，`M/spawn.cpp:124–134` | 无 | 无 |
| `M/patches.cpp:449` | `0x1D7A4B` / 6 | 模拟 | 调整区域敌群数量，`M/spawn.cpp:124–135` | 无 | 无 |
| `M/patches.cpp:451` | `0x1AF968` / 6 | 模拟 | 调整飞行路径的敌人数量，`M/spawn.cpp:139` | 无 | 无 |
| `M/patches.cpp:453` | `0x1C2F97` / 6 | 模拟 | 处理生成器数量，`M/spawn.cpp:155–156` | 无 | 无 |
| `M/patches.cpp:454` | `0x1C3235` / 6 | 模拟 | 处理生成器数量，`M/spawn.cpp:155–156` | 无 | 无 |
| `M/patches.cpp:456` | `0x1CAF52` / 5 | 模拟 | 处理投放舱人数，`M/spawn.cpp:172` | 无 | 无 |
| `M/patches.cpp:458` | `0x1B5434` / 6 | 模拟 | 处理即时生成区域数量，`M/spawn.cpp:196–197` | 无 | 无 |
| `M/patches.cpp:459` | `0x1B59C0` / 6 | 模拟 | 处理即时生成区域数量，`M/spawn.cpp:196–197` | 无 | 无 |
| `M/patches.cpp:465` | `0x8EC476` / 7 | UI 更新 | 读加入按钮和房间条件，`M/joinlog.cpp:52` | 无 | 无 |
| `M/patches.cpp:466` | `0x8EFEC0` / 5 | 网络回调 | 读加入结果，`M/joinlog.cpp:83` | 无 | 无 |
| `M/patches.cpp:467` | `0x8F01D0` / 5 | 网络回调 | 读列表翻页或刷新结果，`M/joinlog.cpp:93` | 无 | 无 |
| `M/patches.cpp:468` | `0x8F02E0` / 5 | 网络回调 | 读列表翻页或刷新结果，`M/joinlog.cpp:93` | 无 | 无 |
| `M/patches.cpp:470` | `0x743496` / 7 | 网络回调 | 读 Steam 房间进入结果，`M/joinlog.cpp:122` | 无 | 无 |
| `M/patches.cpp:473` | `0x12B80CB` / 7 | 网络 | 读占用的用户槽，`M/joinlog.cpp:135` | 无 | 无 |
| `M/patches.cpp:479` | `0x12BEF00` / 5 | 网络回调 | 读成员状态，`M/joinlog.cpp:163` | 无 | 无 |
| `M/patches.cpp:480` | `0x12B8076` / 7 | 网络 | 读用户槽和满员标志，`M/joinlog.cpp:177` | 无 | 无 |
| `M/patches.cpp:481` | `0x12D5C90` / 7 | 网络 | 记录握手超时，`M/joinlog.cpp:211` | 无 | 无 |
| `M/patches.cpp:486` | `0x745636` / 10 | 网络 | 检查并修正房间装备数据，`M/weaponguard.cpp:150` | 无 | 无 |
| `M/patches.cpp:491` | `0x74210` / 7 | 打开文件者 | 查原子共享覆盖表，锁内保存替换路径，更新本次路径参数，`M/hostdataopen.cpp:28–49` | 无 | 无 |
| `M/patches.cpp:496` | `0x12D56CE` / 5 | 网络 | 记录校验成功，继续原调用，`M/joinlog.cpp:237` | 无 | 无 |
| `M/patches.cpp:497` | `0x12D56A4` / 5 | 网络 | 记录校验失败，继续原调用，`M/joinlog.cpp:245` | 无 | 无 |
| `M/patches.cpp:498` | `0x8EC659` / 5 | UI 更新 | 检查加入前的内容拥有状态，`M/joinlog.cpp:68` | 无 | 无 |
| `M/patches.cpp:499` | `0x8EC837` / 5 | UI 更新 | 记录加入请求并传给游戏，`M/joinlog.cpp:77` | 无 | 无 |
| `M/patches.cpp:500` | `0x709A30` / 5 | 网络 | 查询邀请与会话类型，`M/joinlog.cpp:254` | 无 | 无 |
| `M/patches.cpp:505` | `0x12D5B9B` / 5 | 网络 | 读握手状态并转发最后一次问候，`M/netlog.cpp:788` | 无 | 无 |
| `M/patches.cpp:511` | `0x12B806E` / 6 | 网络 | 按房主信息选择加入槽，`M/userslots.cpp:58` | 无 | 无 |
| `M/patches.cpp:513` | `0x12B8A24` / 7 | 网络 | 清除离开者的槽位记录，`M/userslots.cpp:92` | 无 | 无 |
| `M/patches.cpp:519` | `0x12C04C0` / 14 | 网络 | 处理原版断线成员列表，`M/peertimeout.cpp:180` | 无 | 无 |
| `M/patches.cpp:522` | `0x12B80E0` / 7 | 网络 | 记录用户入房时间，`M/peertimeout.cpp:206` | 无 | 无 |
| `M/patches.cpp:528` | `0x788ABF` / 5 | 网络 | 查询握手时限，决定退房条件，`M/peertimeout.cpp:307` | 无 | 无 |
| `M/patches.cpp:534` | `0x17EEF70` / 8 | 网络 | 同步结算物品到额外槽，`M/mission.cpp:279,475–479` | 无 | 无 |
| `M/patches.cpp:535` | `0x1791DF0` / 8 | 模拟 | 任务结束时保存额外物品槽，`M/mission.cpp:279,475–479` | 无 | 无 |
| `M/patches.cpp:536` | `0x179DE90` / 8 | 模拟 | 任务结束时保存额外物品槽，`M/mission.cpp:279,475–479` | 无 | 无 |
| `M/patches.cpp:543` | `0x21F3CF` / 8 | 模拟 | 更新 BVM 的玩家表循环，`M/mission.cpp:228,424` | 无 | 无 |
| `M/patches.cpp:545` | `0x222761` / 7 | 模拟 | 选择 BVM 玩家表项，`M/mission.cpp:220,425–427` | 无 | 无 |
| `M/patches.cpp:546` | `0x228AED` / 7 | 模拟 | 选择 BVM 玩家表项，`M/mission.cpp:220,425–427` | 无 | 无 |
| `M/patches.cpp:547` | `0x22A685` / 7 | 模拟 | 选择 BVM 玩家表项，`M/mission.cpp:220,425–427` | 无 | 无 |
| `M/patches.cpp:554` | `0x790BA6` / 6 | 网络 | 演练时调整同步人数，`M/mission.cpp:369,448–451` | 无 | 无 |
| `M/patches.cpp:555` | `0x78D765` / 7 | 网络 | 演练时调整同步人数，`M/mission.cpp:369,448–451` | 无 | 无 |
| `M/patches.cpp:560` | `0x1DC525` / 5 | 模拟 | 检查在线玩家生成资格和演练映射，`M/mission.cpp:456–465` | 无 | 无 |
| `M/hitauthgame.cpp:484` | `0x54AA50` / 5 | 消息调用方 | 读伤害消息、归属及攻击者，决定转发或保留，`M/hitauthgame.cpp:529–583` | 无 | 无 |
| `M/hitauthgame.cpp:485` | `0x54D770` / 5 | 消息调用方 | 从网络消息恢复命中并交目标对象，`M/hitauthgame.cpp:586` | 无 | 无 |
| `M/networld.cpp:237` | `0x54BF39` / 6 | 模拟 | 根据所有权和既有目标处理重选，`M/networld.cpp:203` | 无 | 无 |
| `M/networld.cpp:239` | `0x54D79E` / 5 | 消息调用方 | 读取敌人同步消息并处理对象随机状态，`M/networld.cpp:133` | 无 | 无 |
| `M/nettraffic.cpp:37` | `0x12CE99A` / 5 | 网络 | 统计控制器当前数据报，继续原发送，`M/nettraffic.cpp:22–30` | 无 | 无 |
| `M/nettraffic.cpp:38` | `0x12CEDBB` / 5 | 网络 | 统计控制器当前数据报，继续原发送，`M/nettraffic.cpp:22–30` | 无 | 无 |
| `M/nettraffic.cpp:39` | `0x12D0020` / 5 | 网络 | 统计控制器当前数据报，继续原发送，`M/nettraffic.cpp:22–30` | 无 | 无 |
| `M/netsync.cpp:388` | `0x12C2E95` / 5 | 网络 | 核对可靠发送长度，`M/netsync.cpp:101` | 无 | 无 |
| `M/netsync.cpp:389` | `0x12C307D` / 5 | 网络 | 核对非可靠发送长度，`M/netsync.cpp:113` | 无 | 无 |
| `M/netsync.cpp:390` | `0x737CC2` / 5 | 网络 | 保存即将被替换的接收记录，`M/netsync.cpp:190` | 无 | 无 |
| `M/netsync.cpp:391` | `0x75D8F4` / 5 | 网络 | 检查接收槽所有者并按序消费记录，`M/netsync.cpp:220` | 无 | 无 |
| `M/netsync.cpp:397` | `0x75D752` / 7 | 网络 | 更新本步发送预算，`M/netsync.cpp:125` | 无 | 无 |
| `M/netsync.cpp:399` | `0x75DA63` / 8 | 网络 | 检查本步同步包计数，`M/netsync.cpp:138` | 无 | 无 |
| `M/netcompress.cpp:178` | `0x12CEBAA` / 5 | 网络 | 发送路径处理本次数据报缓冲，`M/netcompress.cpp:109` | 无 | 无 |
| `M/netcompress.cpp:179` | `0x12CE16B` / 5 | 网络 | 接收路径恢复本次数据报缓冲，`M/netcompress.cpp:121` | 无 | 无 |
| `M/netplayer_game.cpp:79` | `0x17CE208` / 8 | 同步调用方 | AssultSoldier 槽 92，读取同步掩码和本次更新标志，`M/netplayer_game.cpp:151` | 无 | 无 |
| `M/netplayer_game.cpp:79` | `0x17CF3E0` / 8 | 同步调用方 | Engineer 槽 92，读取同步掩码和本次更新标志，`M/netplayer_game.cpp:151` | 无 | 无 |
| `M/netplayer_game.cpp:79` | `0x17CF898` / 8 | 同步调用方 | HeavyArmor 槽 92，读取同步掩码和本次更新标志，`M/netplayer_game.cpp:151` | 无 | 无 |
| `M/netplayer_game.cpp:79` | `0x17D27B8` / 8 | 同步调用方 | SoldierBase 槽 92，读取同步掩码和本次更新标志，`M/netplayer_game.cpp:151` | 无 | 无 |
| `M/netplayer_game.cpp:80` | `0x17D12D8` / 8 | 同步调用方 | PaleWing 槽 92，读取同步掩码和本次更新标志，`M/netplayer_game.cpp:151` | 无 | 无 |
| `M/netplayer_game.cpp:80` | `0x17CE0C8` / 8 | 同步调用方 | AssultSoldier 槽 52，写出玩家同步记录，`M/netplayer_game.cpp:163` | 无 | 无 |
| `M/netplayer_game.cpp:80` | `0x17CF2A0` / 8 | 同步调用方 | Engineer 槽 52，写出玩家同步记录，`M/netplayer_game.cpp:163` | 无 | 无 |
| `M/netplayer_game.cpp:80` | `0x17CF758` / 8 | 同步调用方 | HeavyArmor 槽 52，写出玩家同步记录，`M/netplayer_game.cpp:163` | 无 | 无 |
| `M/netplayer_game.cpp:81` | `0x17D2678` / 8 | 同步调用方 | SoldierBase 槽 52，写出玩家同步记录，`M/netplayer_game.cpp:163` | 无 | 无 |
| `M/netplayer_game.cpp:81` | `0x17D1198` / 8 | 同步调用方 | PaleWing 槽 52，写出玩家同步记录，`M/netplayer_game.cpp:163` | 无 | 无 |
| `M/netplayer_game.cpp:81` | `0x17CE0D0` / 8 | 同步调用方 | AssultSoldier 槽 53，读入远程玩家位置、速度和时刻，`M/netplayer_game.cpp:178` | 无 | 无 |
| `M/netplayer_game.cpp:81` | `0x17CF2A8` / 8 | 同步调用方 | Engineer 槽 53，读入远程玩家位置、速度和时刻，`M/netplayer_game.cpp:178` | 无 | 无 |
| `M/netplayer_game.cpp:82` | `0x17CF760` / 8 | 同步调用方 | HeavyArmor 槽 53，读入远程玩家位置、速度和时刻，`M/netplayer_game.cpp:178` | 无 | 无 |
| `M/netplayer_game.cpp:82` | `0x17D2680` / 8 | 同步调用方 | SoldierBase 槽 53，读入远程玩家位置、速度和时刻，`M/netplayer_game.cpp:178` | 无 | 无 |
| `M/netplayer_game.cpp:82` | `0x17D11A0` / 8 | 同步调用方 | PaleWing 槽 53，读入远程玩家位置、速度和时刻，`M/netplayer_game.cpp:178` | 无 | 无 |
| `M/netplayer_game.cpp:82` | `0x17CE0E0` / 8 | 模拟 | AssultSoldier 槽 55，读同步轨迹，改远端士兵同步状态和物理代理，`M/netplayer_game.cpp:248–292` | 无 | 无 |
| `M/netplayer_game.cpp:83` | `0x17CF2B8` / 8 | 模拟 | Engineer 槽 55，读同步轨迹，改远端士兵同步状态和物理代理，`M/netplayer_game.cpp:248–292` | 无 | 无 |
| `M/netplayer_game.cpp:83` | `0x17CF770` / 8 | 模拟 | HeavyArmor 槽 55，读同步轨迹，改远端士兵同步状态和物理代理，`M/netplayer_game.cpp:248–292` | 无 | 无 |
| `M/netplayer_game.cpp:83` | `0x17D2690` / 8 | 模拟 | SoldierBase 槽 55，读同步轨迹，改远端士兵同步状态和物理代理，`M/netplayer_game.cpp:248–292` | 无 | 无 |
| `M/netplayer_game.cpp:83` | `0x17D11B0` / 8 | 模拟 | PaleWing 槽 55，读同步轨迹，改远端士兵同步状态和物理代理，`M/netplayer_game.cpp:248–292` | 无 | 无 |

### A2　导入入口

共 **69 个包装层、38 个不同的导入槽**。表内同一 RVA 重复出现表示多层串接。定位列先给注册行，再给回调定义行。装入或回滚同一层按一项算。调用者可以是游戏也可以是已存在的包装层。下表记录最直接的行为，后续调用原 API 或原完成函数仍会回到游戏。导入写入路径见 `D/iat.cpp:28–43` 与 `M/netlog.cpp:730–759`，诊断模式关闭后仍可能单独启用发送恢复，见 `M/netlog.cpp:841–848`。

| 注册 / 定义 | API 和 IAT 槽 | 触发者 | 访问与处理函数 | 验号 | 另写 |
| --- | --- | --- | --- | --- | --- |
| `D/eos_hooks.cpp:3714/3636` | `EOS_LobbyDetails_Release` `0x1755318` | 会话调用方 | 释放房间详情或虚拟句柄，`hookDetailsRelease` | 无 | 无 |
| `D/eos_hooks.cpp:3715/3640` | `EOS_LobbyDetails_Info_Release` `0x1755320` | 会话调用方 | 释放复制的房间信息，`hookInfoRelease` | 无 | 无 |
| `D/eos_hooks.cpp:3716/3644` | `EOS_Lobby_Attribute_Release` `0x1755118` | 会话调用方 | 释放复制的房间属性，`hookAttributeRelease` | 无 | 无 |
| `D/eos_hooks.cpp:3717/3511` | `EOS_LobbyDetails_GetAttributeCount` `0x1755128` | 会话调用方 | 查询详情属性数量，`hookDetailsAttributeCount` | 无 | 无 |
| `D/eos_hooks.cpp:3718/3516` | `EOS_LobbyDetails_CopyAttributeByIndex` `0x1755130` | 会话调用方 | 复制指定的房间属性，`hookDetailsCopyAttribute` | 无 | 无 |
| `D/eos_hooks.cpp:3719/3593` | `EOS_LobbyDetails_GetMemberCount` `0x1755138` | 会话调用方 | 读房间成员数，`hookDetailsMemberCount` | 无 | 无 |
| `D/eos_hooks.cpp:3720/3602` | `EOS_LobbyDetails_GetMemberByIndex` `0x1755140` | 会话调用方 | 取指定成员标识，`hookDetailsMemberByIndex` | 无 | 无 |
| `D/eos_hooks.cpp:3721/3617` | `EOS_LobbyDetails_GetLobbyOwner` `0x1755120` | 会话调用方 | 读虚拟或原房主，`hookDetailsOwner` | 无 | 无 |
| `D/eos_hooks.cpp:3722/3631` | `EOS_LobbyDetails_CopyInfo` `0x1755368` | 会话调用方 | 复制详情到输出结构，`hookDetailsCopyInfo` | 无 | 无 |
| `D/eos_hooks.cpp:3723/3491` | `EOS_Lobby_CopyLobbyDetailsHandle` `0x17551D8` | 会话调用方 | 建立房间详情句柄，`hookCopyDetails` | 无 | 无 |
| `D/eos_hooks.cpp:3724/3481` | `EOS_Lobby_LeaveLobby` `0x17551F0` | 会话调用方 | 完成虚拟退出或转交，`hookVirtualLeave` | 无 | 无 |
| `D/eos_hooks.cpp:3725/3485` | `EOS_Lobby_DestroyLobby` `0x17551E8` | 会话调用方 | 完成虚拟解散或转交，`hookVirtualDestroy` | 无 | 无 |
| `D/eos_hooks.cpp:3726/3431` | `EOS_Lobby_JoinLobby` `0x1755188` | 会话调用方 | 检查虚拟入口并交接回调，`hookVirtualJoin` | 无 | 无 |
| `D/eos_hooks.cpp:3728/3359` | `EOS_LobbySearch_Release` `0x1755150` | 会话调用方 | 释放搜索对象和缓存，`hookSearchRelease` | 无 | 无 |
| `D/eos_hooks.cpp:3729/3351` | `EOS_LobbySearch_SetLobbyId` `0x1755160` | 会话调用方 | 登记搜索目标房间，`hookSearchSetLobbyId` | 无 | 无 |
| `D/eos_hooks.cpp:3730/3335` | `EOS_LobbySearch_GetSearchResultCount` `0x1755170` | 会话调用方 | 查询搜索结果数，`hookSearchResultCount` | 无 | 无 |
| `D/eos_hooks.cpp:3731/3340` | `EOS_LobbySearch_CopySearchResultByIndex` `0x1755178` | 会话调用方 | 复制一项搜索结果，`hookSearchCopyResult` | 无 | 无 |
| `D/eos_hooks.cpp:3732/3319` | `EOS_LobbySearch_Find` `0x1755158` | 会话调用方 | 包装搜索请求和完成回调，`hookSearchFind` | 无 | 无 |
| `D/eos_hooks.cpp:3801/555` | `EOS_P2P_CloseConnection` `0x1755400` | 网络调用方 | 处理单条断开请求，`hookCloseConnection` | 无 | 无 |
| `D/eos_hooks.cpp:3802/565` | `EOS_P2P_CloseConnections` `0x1755408` | 网络调用方 | 处理批量断开请求，`hookCloseConnections` | 无 | 无 |
| `D/eos_hooks.cpp:3803/980` | `EOS_Lobby_AddNotifyLobbyMemberStatusReceived` `0x17551B0` | 会话调用方 | 登记成员状态回调和上下文，`hookAddNotifyMemberStatus` | 无 | 无 |
| `D/eos_hooks.cpp:3805/2887` | `EOS_Platform_Tick` `0x1755100` | 模拟或等待回调 | 推进平台，更新会话和投递队列，`hookPlatformTick` | 仅记录 | 无 |
| `D/eos_hooks.cpp:3809/1245` | `EOS_Lobby_CreateLobby` `0x1755180` | 会话调用方 | 暂存建房参数和回调，`hookCreateLobby` | 无 | 无 |
| `D/eos_hooks.cpp:3810/1252` | `EOS_Lobby_JoinLobby` `0x1755188` | 会话调用方 | 暂存入房参数和回调，`hookJoinLobby` | 无 | 无 |
| `D/eos_hooks.cpp:3811/1029` | `EOS_Lobby_AddNotifyLobbyMemberUpdateReceived` `0x17551A0` | 会话调用方 | 包装成员属性通知，`hookAddNotifyMemberUpdate` | 无 | 无 |
| `D/eos_hooks.cpp:3812/1477` | `EOS_Lobby_LeaveLobby` `0x17551F0` | 会话调用方 | 清理本地房间并转交退出，`hookLeaveLobby` | 无 | 无 |
| `D/eos_hooks.cpp:3813/1482` | `EOS_Lobby_DestroyLobby` `0x17551E8` | 会话调用方 | 清理本地房间并转交解散，`hookDestroyLobby` | 无 | 无 |
| `D/eos_hooks.cpp:3814/1427` | `EOS_Lobby_KickMember` `0x1755210` | 会话调用方 | 处理移除成员与会话状态，`hookKickMember` | 无 | 无 |
| `D/eos_hooks.cpp:3815/991` | `EOS_Lobby_RemoveNotifyLobbyMemberStatusReceived` `0x17551B8` | 会话调用方 | 取消成员状态通知，`hookRemoveNotifyMemberStatus` | 无 | 无 |
| `D/eos_hooks.cpp:3817/1458` | `EOS_Lobby_UpdateLobby` `0x1755200` | 会话调用方 | 包装房间更新回调，`hookUpdateLobby` | 无 | 无 |
| `D/eos_hooks.cpp:3818/1466` | `EOS_LobbyDetails_GetLobbyOwner` `0x1755120` | 会话调用方 | 查询房主并记录身份，`hookGetLobbyOwner` | 无 | 无 |
| `D/eos_hooks.cpp:3826/546` | `EOS_P2P_RemoveNotifyPeerConnectionClosed` `0x17553F0` | 网络调用方 | 注销连接关闭通知，`hookRemoveNotifyClosed` | 无 | 无 |
| `D/eos_hooks.cpp:3828/535` | `EOS_P2P_AddNotifyPeerConnectionClosed` `0x17553E8` | 网络调用方 | 注册连接关闭通知及上下文，`hookAddNotifyClosed` | 无 | 无 |
| `D/eos_hooks.cpp:3833/2923` | `EOS_Platform_GetP2PInterface` `0x1755048` | 会话调用方 | 记录 P2P 句柄和配置，`hookGetP2PInterface` | 无 | 无 |
| `D/eos_hooks.cpp:3834/3043` | `EOS_P2P_SendPacket` `0x1755050` | 网络调用方 | 读取发送参数，转交载荷或排队，`hookSendPacket` | 无 | 无 |
| `D/eos_hooks.cpp:3835/3192` | `EOS_P2P_ReceivePacket` `0x1755058` | 网络调用方 | 写接收结果和缓冲，区分扩展数据，`hookReceivePacket` | 无 | 无 |
| `M/lobbystate.cpp:874/525` | `EOS_Lobby_LeaveLobby` `0x17551F0` | 会话调用方 | 登记离开，`LeaveLobbyHook` | 无 | 无 |
| `M/lobbystate.cpp:875/534` | `EOS_Lobby_DestroyLobby` `0x17551E8` | 会话调用方 | 登记解散，`DestroyLobbyHook` | 无 | 无 |
| `M/lobbystate.cpp:876/615` | `EOS_Lobby_UpdateLobby` `0x1755200` | 会话调用方 | 跟踪房间更新，`UpdateLobbyHook` | 无 | 无 |
| `M/lobbystate.cpp:877/384` | `EOS_Platform_Tick` `0x1755100` | 模拟或等待回调 | 下层运行后刷新当前大厅，`TickHook` | 无 | 无 |
| `M/lobbystate.cpp:878/624` | `EOS_Lobby_CreateLobby` `0x1755180` | 会话调用方 | 记录建房回调和大厅，`CreateLobbyHook` | 无 | 无 |
| `M/lobbystate.cpp:879/633` | `EOS_Lobby_JoinLobby` `0x1755188` | 会话调用方 | 记录加入回调和大厅，`JoinLobbyHook` | 无 | 无 |
| `M/lobbystate.cpp:881/683` | `EOS_LobbySearch_Find` `0x1755158` | 会话调用方 | 包装搜索完成通知，`FindHook` | 无 | 无 |
| `M/lobbystate.cpp:882/691` | `EOS_LobbySearch_GetSearchResultCount` `0x1755170` | 会话调用方 | 过滤后的结果计数，`ResultCountHook` | 无 | 无 |
| `M/lobbystate.cpp:883/714` | `EOS_LobbySearch_CopySearchResultByIndex` `0x1755178` | 会话调用方 | 返回列表中的对应条目，`CopyResultHook` | 无 | 无 |
| `M/syncmarker.cpp:788/543` | `EOS_Lobby_LeaveLobby` `0x17551F0` | 会话调用方 | 清除离房标记，`LeaveLobbyHook` | 无 | 无 |
| `M/syncmarker.cpp:789/548` | `EOS_Lobby_DestroyLobby` `0x17551E8` | 会话调用方 | 清除解散标记，`DestroyLobbyHook` | 无 | 无 |
| `M/syncmarker.cpp:790/430` | `EOS_Platform_Tick` `0x1755100` | 模拟或等待回调 | 下层运行后刷新能力并分发监听，`TickHook` | 无 | 无 |
| `M/syncmarker.cpp:791/505` | `EOS_Lobby_CreateLobby` `0x1755180` | 会话调用方 | 记录建房后的分段能力，`CreateLobbyHook` | 无 | 无 |
| `M/syncmarker.cpp:792/510` | `EOS_Lobby_JoinLobby` `0x1755188` | 会话调用方 | 记录入房后的分段能力，`JoinLobbyHook` | 无 | 无 |
| `M/hostdatanet.cpp:864/631` | `EOS_P2P_ReceivePacket` `0x1755058` | 网络调用方 | 读取房主资料消息，写回未认领的包，`HostDataReceive` | 无 | 无 |
| `M/packetfit.cpp:887/860` | `EOS_P2P_ReceivePacket` `0x1755058` | 网络调用方 | 重组成游戏接收缓冲，`PacketFitReceive` | 无 | 无 |
| `M/packetfit.cpp:889/855` | `EOS_P2P_SendPacket` `0x1755050` | 网络调用方 | 处理超长装备记录和发送参数，`PacketFitSend` | 无 | 无 |
| `M/netlog.cpp:825/546` | `EOS_Lobby_CreateLobby` `0x1755180` | 会话调用方 | 记录建房参数，`HookCreateLobby` | 无 | 无 |
| `M/netlog.cpp:826/576` | `EOS_Lobby_JoinLobby` `0x1755188` | 会话调用方 | 跟踪加入完成，`HookJoinLobby` | 无 | 无 |
| `M/netlog.cpp:827/430` | `EOS_Lobby_LeaveLobby` `0x17551F0` | 会话调用方 | 记录退出参数，`HookLeaveLobby` | 仅记录 | 无 |
| `M/netlog.cpp:828/610` | `EOS_LobbyModification_SetMaxMembers` `0x1755228` | 会话调用方 | 记录房间人数设置，`HookSetMaxMembers` | 无 | 无 |
| `M/netlog.cpp:829/616` | `EOS_LobbyModification_AddAttribute` `0x1755238` | 会话调用方 | 记录新增房间属性，`HookAddAttribute` | 无 | 无 |
| `M/netlog.cpp:830/622` | `EOS_LobbySearch_SetParameter` `0x1755168` | 会话调用方 | 记录搜索条件，`HookSetParameter` | 无 | 无 |
| `M/netlog.cpp:831/633` | `EOS_LobbySearch_GetSearchResultCount` `0x1755170` | 会话调用方 | 记录搜索结果数，`HookSearchResultCount` | 无 | 无 |
| `M/netlog.cpp:832/639` | `EOS_LobbyDetails_GetMemberCount` `0x1755138` | 会话调用方 | 记录房间人数，`HookMemberCount` | 无 | 无 |
| `M/netlog.cpp:833/646` | `EOS_P2P_AcceptConnection` `0x17553F8` | 网络调用方 | 记录接受连接，`HookAcceptConnection` | 无 | 无 |
| `M/netlog.cpp:834/378` | `EOS_P2P_CloseConnection` `0x1755400` | 网络调用方 | 记录关闭连接，`HookCloseConnection` | 仅记录 | 无 |
| `M/netlog.cpp:835/352` | `EOS_P2P_SendPacket` `0x1755050` | 网络调用方 | 统计发包并可执行握手恢复，`HookSendPacket` | 仅记录 | 无 |
| `M/netlog.cpp:836/356` | `EOS_P2P_ReceivePacket` `0x1755058` | 网络调用方 | 记录收包输出和来源，`HookReceivePacket` | 仅记录 | 无 |
| `M/netlog.cpp:837/700` | `EOS_Logging_SetCallback` `0x1755108` | 注册调用方 | 保存日志回调并转交，`HookSetLogCallback` | 无 | 无 |
| `M/netlog.cpp:838/581` | `EOS_LobbySearch_SetLobbyId` `0x1755160` | 会话调用方 | 记录搜索目标，`HookSetLobbyId` | 无 | 无 |
| `M/netlog.cpp:839/603` | `EOS_LobbySearch_Find` `0x1755158` | 会话调用方 | 记录搜索完成，`HookFind` | 无 | 无 |
| `M/netlog.cpp:765/723` | `TerminateProcess` `0x1755918` | 退出调用方 | 记录本进程退出，再交原退出函数，`TerminateProcessHook` | 无 | 无 |

### A3　自建线程、例外回调及线程检查

下表核对 **12 个创建点**，包括关键词之外的 `std::jthread`。窗口线程、网络载体、崩溃记录和游戏自己的渲染线程分别看待。未发现这 12 处中有工作线程主动进入 `0x788460` 或调用房间更新链。此结论不涵盖外部 SDK 如何调度其回调。

| 创建点 | 执行者和触发 | 读写数据及稳定性依据 | 线程号用途 | 直接改游戏对象 |
| --- | --- | --- | --- | --- |
| `D/direct_net.cpp:331` | 直连收发，`DirectNet::run` | 自有数据报、队列和端点。扩展载荷进 `onDatagram`，见 `D/direct_net.cpp:2030`、`D/eos_hooks.cpp:3680–3693` | 无 | 未见 |
| `D/ext_net.cpp:128` | 扩展会话工作线程 | 维护受锁保护的会话和传输队列，EOS 载体经队列在 Tick 取出。见 `D/ext_net.h:12–18,59–62`、`D/ext_net.cpp:99–115,1399` | 无 | 未见 |
| `D/eos_hooks.cpp:1263` | 替换直连实例后异步收尾 | 持有移出的实例并停止该实例，见 `D/direct_net.cpp:339–347` | 无 | 未见 |
| `D/upnp.cpp:251` | 映射端口 | 读路由结果，发布本插件的地址副本，见 `D/upnp.cpp:197–198`、`D/dn_part.cpp:102–106` | 无 | 未见 |
| `D/upnp.cpp:256` | 清除已记录的端口映射 | 操作本插件映射记录，见 `D/dn_part.cpp:136` | 无 | 未见 |
| `D/updater.cpp:687` | 版本健康观察 | 等运行事件后确认试用版本，见 `D/updater.cpp:678–698` | 无 | 未见 |
| `D/updater.cpp:726` | 自动更新线程 | 检查版本、下载状态和文件，见 `D/updater.cpp:718–737` | 无 | 未见 |
| `M/hitauthgame.cpp:644` | 受击规则采样 | 查询本机能力、原子掩码，持独占锁更新规则。游戏对象读写发生在 A1 的消息入口。见 `M/netfeature.cpp:211,269–279`、`M/hitauthgame.cpp:205–229,529,586` | 无 | 未见 |
| `M/hostdataprompt.cpp:181` | 独立询问窗口 | 仅提交选项，菜单帧再处理。问答队列有互斥锁。见 `M/hostdataprompt.cpp:128–134`、`M/hostdatanet.cpp:780–794` | 无 | 未见 |
| `M/log.cpp:466` | 日志写线程 | 排空日志队列，见 `M/log.cpp:196–220,414` | 识别排空线程，防重入 | 未见 |
| `M/updatecheck.cpp:287` | 检查更新 | 处理版本信息和提示，见 `M/updatecheck.cpp:153,278–292` | 无 | 未见 |
| `M/crashlog.cpp:294` | 转储线程 | 在故障下读进程状态和异常上下文。`M/crashlog.cpp:195–224,303` 的异常回调另在故障线程触发 | 记录故障线程，防递归 | 未见正常帧写入 |

- 异常回调 `M/crashlog.cpp:303`、SDK 日志转交 `M/netlog.cpp:686–705` 和完成通知都不靠呈现驱动。创建、加入和成员通知的回调参数由包装层保留，仍可调用游戏传入的函数，见 `D/eos_hooks.cpp:482–508,598–600,747,792–796,1023–1032`、`M/lobbystate.cpp:397–417`、`M/syncmarker.cpp:499–512`。不能把发起 API 的线程号当成回调线程号。
- 平台 Tick 在 `D/eos_hooks.cpp:2891–2896` 仅首次记录线程号，`D/eos_hooks.cpp:1674`、`M/netlog.cpp:339,370,399,437` 和 `M/joinlog.cpp:193` 为诊断输出。`M/hostmode.cpp:122` 与 `M/roomview.cpp:163` 检查前台窗口所属进程，不能用来确认调用线程。
- `multislot/tests/gamenet/fake_eos_net.cpp:359–367,678–679,756,796,821,877,885,894` 以第一次 Tick 为参照，只检查后续 Tick 和六种 P2P 调用（发送、接收、查询下包大小、接受连接、关闭单连接、批量关闭）。首次 Tick 之前不会报偏离。`machine.cpp:138–141` 收集异常，`gamenet_test.cpp:263–266` 判定。这个测试桩不能证明所有插件回调同线程。

### A4　其他写点

另有 **64 处**数据、指令常量或比较范围变更，其中包括 14 处扩大比较范围。它们参与补丁重叠检查，没有独立的游戏回调。各值为 RVA / 字节数，按声明顺序列出。`M/plugin.cpp:221–232,249–266,391–410,441–446` 处理公共路径，昆虫姿态及发送间隔由 `M/networld.cpp:285–315`、`M/netplayer_game.cpp:338–376` 单独处理。

| 位置 | 数量 | 用途 | 范围 |
| --- | ---: | --- | --- |
| `M/patches.cpp:54–101` | 4 | 房型及容量 | `0x749AB1/11`、`0x749AC0/13`、`0x74AC20/48`、`0x73B5D5/8` |
| `M/patches.cpp:124–136` | 7 | 成员、会话和语音缓冲空间 | `0x12B795F/5`、`0x12B796E/5`、`0x12CB96E/5`、`0x9606A9/5`、`0x9606D4/5`、`0x960774/8`、`0x960781/5` |
| `M/patches.cpp:161–173` | 2 | 房间面板布局 | `0x8F805B/42`、`0x8F83FD/48` |
| `M/patches.cpp:262–284` | 16 | 任务上下文和玩家数组布局 | `0x1D6C9C/5`、`0x1DD5DC/5`、`0x1D6ECE/7`、`0x1D9A45/7`、`0x1DA361/7`、`0x1DA402/3`、`0x1DB0E1/7`、`0x1B4F08/4`、`0x1A19C4/7`、`0x1A31B4/7`、`0x1A3384/7`、`0x1A3516/7`、`0x1A3AB3/7`、`0x1BAC03/7`、`0x1C2438/7`、`0x1DBA00/7` |
| `M/patches.cpp:147–152` | 4 | 会话和语音记录上限 | `0x12B78EA/6`、`0x12B7954/6`、`0x96069E/11`、`0x9606C3/6` |
| `M/patches.cpp:293–307` | 10 | 同步、任务及结算上限 | `0x78D24C/9`、`0x7908A0/5`、`0x5959E1/5`、`0x59DCEA/9`、`0xDFD19/6`、`0x1DA3F8/10`、`0x1B8139/9`、`0x1B82B9/9`、`0x78FFAC/5`、`0x78FFDC/6` |
| `M/patches.cpp:364–383` | 15 | 指示灯和气泡记录容量 | `0x8073F5/5`、`0x807400/5`、`0x80741A/4`、`0x807427/5`、`0x8074AC/8`、`0x8074B8/5`、`0x80753D/3`、`0x8074D6/10`、`0x807529/7`、`0x802A8A/5`、`0x802A95/5`、`0x802AAF/4`、`0x802ABC/5`、`0x802B31/8`、`0x802B3D/5` |
| `M/netsync.cpp:379–381` | 2 | 包控制器缓冲分配 | `0x12D0B7B/5`、`0x12D108B/5` |
| `M/networld.cpp:290–291` | 2 | 昆虫姿态同步间隔 | `0x40C558/5`、`0x40C55F/5` |
| `M/smoothing.cpp:10` | 1 | 远端玩家平滑常量 | `0x596386/7` |
| `M/netplayer_game.cpp:338` | 1 | 发送间隔 | `0x12CB66C/8` |

## 表 B　28 个位置的交叠

逐个比较半开区间 `[RVA, RVA + 长度)`，两边只要有一字节相交就记“是”。A1 + A4 给出 202 个不同的代码或虚表写点。按 203 份声明分别对照原版索引，82 项函数内回调、50 项一般补丁、14 项比较范围的预期内容吻合，32 个调用目标和 25 个虚表槽目标也吻合。A2 的 38 个导入名均在索引找到槽位，每个槽 8 字节，故 Coop 一栏总计与 **240 个不同区间** 比较。未在游戏内读取已改写的内存。

VR 证据来自 Coop `multislot/tests/tests.cpp:94–146` 的 `kVrSites`，其中 `102–134` 为 2026-09-19 记录的 129 处，`135–140` 为旧版额外保留的 14 处。后者每处一律按 16 字节防冲突，实际改动可以更短。没有拿这份表替代未知版本的运行时检查。

“原版位置”可在 `vanilla.sqlite` 的 `instruction`、`reference` 中以表内 RVA 定位。27 段代码的起止都在整指令边界。数据槽通过 `vtable`、`vslot` 反查。定位列的 `→` 仅用于索引证实的调用或虚表目标。表内“否”只针对这一段字节，不包含它以后调用的代码、访问的数据，以及本项目自身的既有钩子。

| 原版位置 | 字节 | Coop | VR 记录版 | VR 旧版补充 | 所在入口或复核点 |
| --- | ---: | --- | --- | --- | --- |
| `0x51D00` | 15 | 否 | 否 | 否 | 命令环预留入口，还用于 AI 等非绘制环。`AF/ai_obstacle.h:103–105` |
| `0x51D60` | 15 | 否 | 否 | 否 | 命令环入队入口。`AF/scope_lens.cpp:50` |
| `0x51DB0` | 17 | 否 | 否 | 否 | 命令环发布入口。`AF/debug_spawn.cpp:68` |
| `0x111CC20` | 15 | 否 | 否 | 否 | 渲染同步函数入口，其内部等待另有补丁 |
| `0x70555C` | 8 | 否 | 否 | 否 | 应用更新 `0x705530`，更新前的状态准备 |
| `0x705592` | 5 | 否 | 否 | 否 | 应用更新，读取计时字段 +`0x68` |
| `0x7056DC` | 8 | 否 | 否 | 否 | 应用更新，网络处理后准备本步常量 |
| `0x705715` | 5 | 否 | 否 | 否 | → `0x1198DA0`，System 更新 |
| `0x70571A` | 7 | 否 | 否 | 否 | 应用更新，System 返回后的状态处理 |
| `0x7058B7` | 5 | 否 | 否 | 否 | → `0x11977F0`，提交画面相关命令 |
| `0x7058BC` | 11 | 否 | 否 | 否 | 应用更新，取步数和输入管理器 |
| `0x7058F7` | 5 | 否 | 否 | 否 | → `0x119D270`，处理 UI 并排队 |
| `0x7058FC` | 9 | 否 | 否 | 否 | 应用更新，引用 `0x2136FF0` |
| `0x705933` | 7 | 否 | 否 | 否 | 应用更新，状态字节写入点 |
| `0x1197914` | 7 | 否 | 否 | 否 | 场景录制 `0x11978D0` 内，引用 `0x1AE23C0` |
| `0x1197A3A` | 5 | 否 | 否 | 是 | 场景录制内的参数准备，旧记录始于此处 |
| `0x1198E33` | 5 | 否 | 否 | 否 | → `0x112BAA0`，发布着色器时间 |
| `0x1198FA4` | 5 | 否 | 否 | 否 | → `0x11978D0`，进入场景录制 |
| `0x11996B3` | 5 | 否 | 否 | 否 | → `0x1193D50`，模拟步末。快照探针可占用 |
| `0x11A3053` | 7 | 否 | 否 | 否 | 主循环，`0x11A305A` 等待前引用 `0x2136FF0` |
| `0x111CD7C` | 5 | 否 | 否 | 否 | → `0x111BBB0`，渲染同步函数的内部调用 |
| `0x17E91B0` | 8 | 否 | 否 | 否 | → `0x705530`，Application 虚表 `0x17E91A8` 的槽 1 |
| `0x11A3066` | 5 | 否 | 否 | 否 | → `0x119FB40`，栅栏后现有链。拆分只读取当时目标 |
| `0x11A3087` | 5 | 否 | 否 | 否 | → `0x1194130`，帧末工作 |
| `0x11A311D` | 5 | 否 | 否 | 否 | → `0x111CC20`，退出路径中的渲染同步 |
| `0x11A4610` | 14 | 否 | 否 | 否 | UI 入队入口，唯一直接调用点是 `0x119D790` |
| `0x302960` | 16 | 否 | 否 | 否 | 粒子绘制复制入口。`AF/particle_throttle.cpp:32,109–129` |
| `0x119FB40` | 15 | 否 | 否 | 否 | 栅栏后函数入口，和 `0x11A3066` 调用点分开核对 |

### 安装与拒绝条件

- **旧版 VR 预留区只有一处交叠。** `0x1197A3A` 处拟用 5 字节，全部落在旧记录 `[0x1197A3A, 0x1197A4A)` 内。相邻的 `0x1197A55` 在记录版表内，两段不相交。旧表中的 `0x2136FF0` 被表 B 两处代码引用，但引用者的代码区间与数据本身分开。
- **VR 与帧门的互斥来自表外的等待代码。** 记录版覆盖帧等待 `0x11A2F65` / 6 和 `0x11A2F74` / 2，还覆盖 `0x70573B`、`0x6C06F2`、`0x1197F31`、`0x1197FBD`、`0x119889B`、五个尺寸查询入口、三个镜头槽和可见性回调槽 `0x1AE5290`。见 Coop `multislot/tests/tests.cpp:108–118,134` 和 AF `src/frame_pacing_logic.h:147–161`。
- `EdfVrInstalled` 检查已加载的同名模块和插件旁的 `EDF6VR.dll`。`ForeignTickWait` 还核对两段等待代码。命中后不装 TickWait，窗口消息等待可以独立安装。`FramePacingTickWaitInstalled` 为假会拒绝安装帧门。拆分只应在帧门**确实安装成功**后启用。仅有非零配置或窗口等待不够。见 AF `src/frame_pacing.cpp:102–113,399,442–472`、`src/frame_rate.cpp:430–437,578–614`。
- 改名或延后加载的外部插件可能绕过名称检查。凡拟接管的原版入口或当前已知链无法完整核实，整组不启用。若第三方在检查后才改写，静态结果不提供互斥保证。对已识别的自有链保留现有顺序。
- `0x705715` 可安装输入更新重定向，`0x1198FA4` 由场景录制统一管理，探针还可能串接，见 AF `src/frame_rate.cpp:562–566`、`src/render_record.cpp:42,75–90`、`src/perf_d0.cpp:46–47,690–700`、`src/perf_probe.cpp:52–57`。快照探针开启时使用 `0x11996B3`，见 `AF/snapshot_probe.cpp:312–334`。不要把这些占用误判为 Coop。
- 读取 `0x11A3066` 时需要保留当时的整条调用链。AF `src/voxel_render.cpp:29–30,965–973`、`src/scene_draw/measure.cpp:313` 和整合版本 `a852354ed` 的 `AF/frame_seam.cpp:14–24,37–46` 都涉及这个调用点。后续只能读取经过验证的当前目标，保证每次按原序正好调用一次。外层等待 `0x11A305A` 与 `0x111CC20` 内部轮询也要分清，见 AF `src/frame_rate_view.cpp:73`、`src/frame_pacing.cpp:77,419–429`。

## 表 C　组合包和加载器

清点范围是本机推荐包的构建说明、游戏目录的安装说明、加载器的说明及项目源码。没有读取游戏目录中的插件二进制。旧安装说明只证明该包曾列出这些插件。实际安装版本、其他 ASI 和用户自行添加的补丁不在这份清单的证明范围内。

| 组件 | 主循环 / 应用更新 | 呈现 | 依据与处理 |
| --- | --- | --- | --- |
| EDF6VehicleCrew | 是 | 是 | 推荐包 `make_share.py:754–763`。AF `src/frame_rate.cpp:517–522,578–614` 和 `src/swap_flip.cpp:2–30,48–53,351–378` 处理帧门、输入和呈现。真实呈现保留在设备线程 |
| EDF6Coop | 未见直接改写，有菜单和任务入口 | 未见 | 推荐包 `make_share.py:731–733`。前两表覆盖已查源码，若有活对象读取按上文处理 |
| EDF6AutoTurret | 未见 | 未见 | 推荐包 `make_share.py:754–763`、`autoturret/src/plugin.cpp:94–98,702,716,782–795`、`autoturret/src/gunner.cpp:635`。车辆输入和炮手槽使用逻辑步时钟 |
| EDF6LandBattleship | 未见 | 未见 | 本项目可选战舰模块，`CMakeLists.txt:2653–2657`、`native/land_battleship.cpp:902–918`。挂点用于部件、位置、发射、炮塔与舰体姿态 |
| EDF6Autopilot | 可用应用的世界步槽 | 本次未证明接管 | 供自动测试使用，`tests/autopilot/autopilot.cpp:797–803` 的 `0x17E91E0` 和表 B 的 `0x17E91B0` 为不同槽 |
| EDF6VR | 已记录帧等待等位置 | 未能凭清单确定完整呈现链 | 依据表 B 所用的插件记录与 AF `src/frame_pacing_logic.h:147–161`，不与拆分同时启用 |
| EDFModLoader | 未能确认 | 未能确认 | 组合包 `make_share.py:568–569`、加载器 `ModLoader.ini:1–5`、Coop `multislot/packaging/LOADER_FIX_JA.md:1–9` 说明插件加载与 winmm 转发修正，未给完整运行时挂点 |
| 旧 EDF6DirectNet、EDF6MultiSlot | 旧版本未单独确认 | 旧版本未单独确认 | 旧包 `安装说明_README.txt:1–7`、`README_EDF6Coop_zh.txt:6–18`、`M/coop.cpp:31–58`。当前合并插件有旧插件冲突检测，不假定旧件和新件同时有效 |
| EDF6ClearLoot | 说明为士兵更新入口 | 未能确认 | `README_ClearLoot.txt:4–18` 描述普通士兵更新时拾取并读取 F1，缺少该版本的完整补丁清单 |
| Patcher 和外部限帧补丁 | 取决于实际补丁，可影响等待 | 未能确认 | `安装说明_README.txt:1–7` 列有 Patcher，AF `src/frame_pacing_logic.h:147–161` 核对等待与分支。仅有加载器名称不能推断已应用哪些补丁 |

## 验证边界

表 B 的结果允许保留原有 Coop 入口，**不能据此开启分线程默认值**。必须先核对 UI 命令消费时的对象寿命。原线程上的网络、EOS、菜单和设备线程上的实际呈现各自保持原顺序。没有证据支持把所有入口都归到一个 Tick。若将来版本或同时加载的插件集合改变，要按新的补丁集合复核。双机同步、运行时实际线程号、未知版本的晚加载补丁和外部插件的完整呈现链均未获实机证实。
