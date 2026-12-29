# 不限帧率：60 帧锁、按帧推进的时钟与渲染 / 模拟解耦方案

2026-11-10。对象是 Steam 版 EDF.dll（`0x678CCB46`）。维护者原话与来源见 `docs/feedback/feedback-2026-11-10-unlimited-fps.md`。
相关：`docs/re/frame-pacing-re.md`（tick 时钟 `0x11DAE60`、主循环按帧执行的点）、`docs/re/camera-re.md`、`docs/re/fp-render-re.md`、`docs/re/hud-re.md` §10。

证据级别：**H** = 本次或之前用 `tools/edfre.py` 只读 EDF.dll 反汇编逐条核实；**M** = 静态读到了主要路径、个别环节没逐层核实；
**L** = 只有第三方研究包（不可信数据）的说法或推断，未核实。

## 0. 结论

1. EDF6 的 60 帧锁**不是垂直同步**，是主循环的 tick 门：`0x11DAE60` 按 1/59.94 s 数「距上个边界过了几个整 tick」（n），
   n = 0 就 `Sleep(1)` 再数（本插件已把这个等待换成 `TickWait`，见 `frame-pacing-re.md`）。整个模拟按 tick 步进：
   `System::Update` 先渲染、再把场景步进 n 次（H）。
2. 只拿掉等待（社区流传的两字节补丁，就是把 `0x11A2F65` 的 `Sleep` 与 `0x11A2F74` 的 `je` NOP 掉）后，主循环会跑 n = 0 的帧：
   模拟**不会**变快（步进只按 tick），但这些帧画的是同一个状态（重复帧，看起来仍是 60 帧），并且下面 §2 那些「按帧」而不是
   「按 tick」跑的点会出错：植被风加速、滚轮与按键边沿丢失、鼠标位移丢失、输入抑制倒数加快、网络更新变频繁。
3. 把模拟改成按真实时间变步长（「所有按帧推进的时钟改按时间」）**不可行**：游戏数据本身以帧为单位——武器 SGO 的装填 / 连射 /
   弹速（米/帧，`carrier-laser-re.md`）、AI 与动作的计时、`System+0xCE4` 每 tick 加 1/60、动作重复倒数按 n 减（§2.4），
   Havok 世界按固定步长步进，联机两端按 tick 对齐。要改就得把数千处常量与所有对象的更新函数一起改，且无法证明与原版一致。
4. 正确的根因方案：**模拟留在 59.94 Hz，多出来的帧只做呈现**，在「上一步」与「这一步」两个模拟状态之间按相位插值渲染侧的数据
   （镜头、角色与载具的骨骼、粒子 / 拖尾 / 弹、植被风、着色器时间），并把 §2 那些按帧跑的点改回按 tick 节奏。显示时间比模拟晚一个
   tick（16.7 ms），换来连续的画面。这也是第三方研究包（§3）选的方向；它做了几个月，**只有镜头一项有实机遥测**，整体未验收。
5. 本 PR 是阶段 1：纯逻辑（呈现槽、渲染相位、刚体插值、输入边沿保留）+ 离线检查 + ini `FrameRateCap`（只读取，**未接入游戏**）。
   游戏侧的接入（阶段 2 起）每一步都必须实机验收，见 §5、§7。

## 1. 主循环与 System::Update（H）

```
0x11A2EDA: lea ebp,[rsi+3]                     ; ebp = 3（每帧最多补 3 个 tick）
0x11A2F4F: call 0x11DAE60 ; 0x11A2F54: mov ebx,eax ; test eax,eax ; jne 0x11A2F76
0x11A2F60: mov ecx,1 ; 0x11A2F65: call [Sleep]（插件：TickWait）
0x11A2F6B: call 0x11DAE60 ; 0x11A2F70: mov ebx,eax ; test eax,eax ; 0x11A2F74: je 0x11A2F60
0x11A2F76: cmp ebx,ebp ; cmova ebx,ebp         ; n = min(n, 3)
0x11A2F83: call 0x66D00                         ; dt = 秒表（实际帧间隔），1/dt 存为帧率显示
0x11A2FAC: [rdi+9] 置位时清掉并令 dt = 0、n = 0（原版自己的 0 tick 帧，谁置位未查）
0x11A2FCF: [rsp+0xB8] = {dt, n}
0x11A2FF3: call 0x1182A10                       ; 输入对象 [0x20B2888] 的回调（鼠标位移、滚轮取走在这里，§2.4）
0x11A3006: call [rax+8]                         ; Application::Update(0x705530)({dt, n})
0x11A305A: call 0x111CC20                       ; 等渲染线程栅栏（原版零超时轮询 + Sleep(0) 忙等，插件 FenceWait 改成真等待，frame-pacing-re.md）
0x11A306B..0x11A3079: [rdi+0xC] 每帧减 1（负数夹回 0）；n > 1（追帧）时置 8
0x11A3095: cmp [rdi+0xC],0 ; sete dl ; 0x11A309B: call 0x111D890   ; 把 {渲染器, dl} 录进渲染环
                                                ; 渲染线程 0x1118AF0 取出，0x1118B45 Present(SyncInterval = dl, 0)（交换链 = 渲染器 +0x90，vtbl +0x40）
```

**SyncInterval（H，2026-11-24 更正）**：游戏没有垂直同步设置。`0x111D890` 的唯一调用者是 `0x11A309B`，参数就是上面的
`sete dl`：平时恒为 1（等垂直同步），只有追帧（n > 1）之后的 8 帧为 0。这 8 帧按**渲染帧**数，不按 tick；帧门开着时
144 fps 下只剩约 55 ms。旧版 §4.1 写的「由游戏设置决定、来源未查（M）」不对。

`System::Update`（`0x1198DA0`，`0x705715` 调，`r12d = n`）：

```
0x1198E0A..0x1198E33: 未暂停时 System+0xCE4 += n * (1/60)，再 0x112BAA0 把它发给 XGL 着色器时间
0x1198E3E / 0x1198ED0: 非任务状态（加载等）各自按 n 循环
0x1198FA4: call 0x11978D0                       ; 渲染：0x1197B50 → 0x118DFF0（读镜头 +0x220 建视锥、交 Umbra）→ 绘制
0x1198FB0: test r12d,r12d ; je 0x1199734        ; n = 0：整段跳过
0x1198FD0..0x119972E: 每个 tick 一轮：场景步进计数 +0xCE0 += 1（插件的 GameFrame）、所有对象更新、
                      0x11995A6 call 0x118DF40（视口镜头第 4 槽步进：CharacterGhostCamera 0xF86A0 写 cam+0x220）
```

所以：**一帧的渲染在它的步进之前**，画的是上一帧最后一步之后的状态；镜头只在步进里动（H）。

每帧的输入顺序（H，2026-11-24 核实）：`0x11A2FF3` 先采原始输入（回调 `0x1188270`：鼠标 `0x11831F0`、滚轮 `0x11832D0`、
键盘缓冲 `0x21360E0`、XInput，写进各输入源 `+0x48` / `+0x4C`）→ `0x705715` 进 `System::Update`（渲染 + 步进，步进读的是
**上一帧**写好的动作封装）→ `0x7058C7` 才调 `0x77320`（`add rcx,0x5AE8; jmp 0x7CDC0`，`edx = n`）把输入源写进封装、清边沿再重设。
所以第 j 帧步进读到的是第 j-1 帧采的输入：输入到步进固定多一个 tick（latency-3 要把封装更新挪到 `System::Update` 之前）。第三方实测「主循环与 Present 超过 60，
但不同的镜头矩阵每秒只有约 60 个」（§3）与此一致。

## 2. 耦合点：n = 0 的帧会怎样

### 2.1 按 tick 走、不受影响的（H）

| 子系统 | 位置 | 说明 |
|---|---|---|
| 全部对象更新、物理、AI、武器、弹 | `0x1198FD0..0x119972E` | 按 n 循环 |
| 视口镜头步进 | `0x11995A6 → 0x118DF40` | 在 tick 循环内（暂停时 `0x119953B` 起另走一遍，也只在跑 `System::Update` 的帧） |
| 游戏时间 `System+0xCE4` | `0x1198E0A` | += n/60；n = 0 时不动，着色器时间发同一个值（画面上就是 60 Hz 的阶梯，见 §2.3） |
| 动作重复倒数 | `0x1182C22: sub [rcx+8],r10d`（r10d = n） | 按 tick 减，重复速率不受帧率影响 |
| 本插件的逻辑 | `crew.cpp SharedFrameTick` 等 | 以 `GameFrame()`（场景步进计数 `+0xCE0`，tick 循环内 `0x1198FD0`）去重，由对象更新驱动，不会多跑 |

### 2.2 每帧都跑、n = 0 帧会多跑的（H，`Application::Update` `0x705530`）

| 位置 | 是什么 | n = 0 帧的后果 | 处理（阶段 2） |
|---|---|---|---|
| `0x705633..0x7056AE` | `SteamAPI_RunCallbacks`、前台状态 → `EOS_Platform_SetApplicationStatus`、`0x788460`（全局 `[0x20B2AC8]` 的 Update，第三方称 net::Network::Update，名未核实）、`0x12ADB30`（内调 `EOS_Platform_Tick`） | 调用频率随帧率涨；联机层（含 EDF6Coop 的钩子）的节奏变了 | 只在 n ≥ 1 的帧跑整块（跳到 `0x7056B3`），保持原节奏 |
| `0x7056BA` | `0x1230A0(MapMgr)`：`0x12341F` 处 `MapMgr+0xCC += MapMgr+0xC8`（`0x1233FC` 的 `0x1195E70` 为真时整段跳过；`+0xCC` 超过 `0x176A3BC` 的 ≈1.7e38 时先置为 `0x176A3C0` 的 ≈-1.7e38 再加），`+0xC8` 在 `0x121555` 初始化为 `0x3C4CCCCD`（0.0125）。`0x1230A0` 另一个直接调用者是 `0x9D773`（函数 `0x9D700`，唯一调用者 `0x9D50F`，看上去是场景建立时的一次性调用，未逐层核实，M） | 植被风时间按帧加：帧率翻倍风就快一倍 | 只在 n ≥ 1 的帧调；画面上的风用 `+0xCC + 0xC8 * 相位` 插值（阶段 5） |
| `0x705963` | `Application+0x6C`（输入抑制倒数）`> 0` 时每帧 `dec` | 抑制时间随帧率缩短 | n = 0 帧不减（`[r14+4]` 就是 n） |
| `0x7058C7 → 0x77320 → 0x7CDC0` | 输入管理器每帧更新，逐个动作调 `0x1182BC0`（全 EDF.dll 154 处调用） | 见 §2.4：按键边沿丢失 | 封装更新挪到 `System::Update` 之前、只在 n ≥ 1 帧跑（§2.4 修法） |
| `0x7058F7` `0x119D270`、`0x705946` `0x7B3010`、`0x705957` `0x7AF3E0`（声音）、`0x7059BE` `0x11A1CA0` | 都传 `dt`（`[r14]`） | 按时间推进的，帧率无关（**M**：传参核实了，内部没逐个看；UI 动画是否全按 dt 要实机看） | 无；实机清单 §7 |
| `0x7058B7` `0x11977F0` | HUD / 渲染派发 | 每帧画，正常 | 无 |
| `0x705570` | 全局共享随机数 `[0x1F54128]`（LCG，全 EDF.dll 1191 处引用）每次调用推进一次 | 随机序列随帧率偏移（玩法分布不变，序列与 60 帧不同） | n = 0 帧不推进（34 字节换成调近处叶桩：`cmp [r14+4],0` 为 0 跳过） |
| `0x7B3010` 内 | SoundController `+0x3C` 每次向目标平滑 0.1、`[+0xD8]` 每次 +0.01（同函数里的计时器按 dt） | 音量过渡随帧率变快（只影响声音） | 阶段 2 未处理，实机清单 §7-3 听感对照；要修就把这两处按 dt 缩放 |
| `0x11A1CA0` 内 | xgs::debug 模块计数 `inc [module+0x38]` | 只在调试模块里，正式游戏无影响 | 无 |
| `0x7059CF..0x7059D3` | `Application+0x60 = [r14+4]`（本帧 n） | 无：EDF.dll 内 `Application+0x60` 只此一处写、**没有读者**（H，全 DLL 按 `[reg+0x60]` 扫 Application 别名、ctor `0x7004F0` 与 `Application::Update` 内全部访问；其余 `+0x60` 访问的基址都不是 Application）。是否有别的插件（EDF6Coop 等）读它没查 | 无 |

### 2.3 渲染侧的「时钟」（n = 0 帧画同一个值 → 仍是 60 Hz 的动画）

| 数据 | 位置 | 级别 | 插值办法 |
|---|---|---|---|
| 玩家镜头世界矩阵 | `CharacterGhostCamera`（vtable `0x1768C10`）`cam+0x220..+0x25F`，步进写、`0x118DFF0` 渲染读（`0x118E0FF` 交 Umbra） | H | 存上一步与这一步，渲染前按相位刚体插值（`InterpolateRigid`），渲染后还原 |
| 着色器时间 | `System+0xCE4` → `0x112BAA0` → XGL 状态 `+0x158`（第三方说法，`+0x158` 未核实） | M | 发 `时间 + 相位/60`，不写回 `+0xCE4` |
| 植被风 | `MapMgr+0xCC` | H | `+0xCC + +0xC8 * 相位`，在读它的渲染点替换（第三方列了 6 处读点，未核实：L） |
| 角色 / 载具骨骼 | CAS 蒙皮（第三方：`0x11009A0` / `0x1100F10`，3 个调用点）| L | 每个模型存两步的骨骼矩阵，渲染时插值；最大的一块 |
| 粒子、拖尾、带状特效、天气、弹 | 各自的更新 / 提交路径 | L | 逐类找位置历史；第三方做到静态，从未实机跑过 |

只插值镜头、不插值角色时，角色（尤其第三人称下镜头跟着的玩家）相对画面会按 tick 抖：镜头每帧都在动，角色只在 tick 帧动。
第三方的用户实测正是「镜头顺了，但跳跃等动作仍像 60 帧，并且有卡顿」（§3）。所以**镜头插值不能单独发布**，至少要和玩家角色、
载具的根变换一起上。

### 2.4 输入（H）

- **按键边沿**：`0x1182BC0`（动作封装更新）每次调用先清 `+0x11` 按下 / `+0x12` 松开 / `+0x13` 重复脉冲，再按「这一帧看到的变化」重设；
  按下时重复倒数 `+8 = 0x10`，之后每次减 n、到 0 置 2 并给脉冲。它每帧都跑（`0x7058C7`，在 `System::Update` 之后、UI 之前）。
  模拟在下一帧的 `System::Update` 里读这些字节。两帧都是 n = 0 时，第一帧设的边沿在第二帧就被清掉，没有任何一步看见：
  **按得快的键（换弹、换枪、跳）会丢**。帧率是 tick 率的两倍以上时经常发生。修法：n = 0 帧在原函数清之前把未被步进读过的边沿
  记下，下一个 n ≥ 1 帧在 `System::Update` 前 OR 回去（`frame_rate_logic.h` `BeforeUpdate` / `ForStep`）；UI 照常每帧从原生字节
  只看到一次。`frame_rate_check` 用随机按键与随机 n 序列验证：有保留时每个含按键的 tick 恰好看到一次，UI 每个按键恰好一次；
  没有保留时步进漏掉大部分。阶段 2 接入时还要核对两点（未核实）：一是在两个步进之间按下又松开的键，步进会同时看到按下与松开、
  而 `+0x10`（当前是否按着）已是 0，原版 60 帧下不会出现这种组合，读按下边沿时又看 `+0x10` 的动作（蓄力、按住）要逐个看；二是
  OR 回原生字节后到下一次封装更新之间，除步进外还有谁读这些字节（`System::Update` 内的 HUD、`0x7058B7` 的渲染派发），不能让 UI
  第二次看到同一个边沿（第三方 R19 的「按一下走两格」）。
- **鼠标位移**：`0x1188479` 调 `0x11831F0(dl=1)`：取出窗口线程累加的 16 字节 `0x1FEEE20` 并清零；`0x1188738` / `0x1188756` 经
  `0x1182A00` 把 X / Y 写到 MouseMoveX / Y 动作源 `+0x48`（每帧覆盖，不累加）；本帧末 `0x7058C7` 的封装更新再把 `+0x48` 拷进
  封装 `+0xC`，下一帧的步进读封装。n = 0 帧的位移在封装里只待一帧，下一帧的封装更新就覆盖掉，模拟看不到：
  **高帧率下视角转动变少、且随帧率变化**。
- **滚轮**：`0x1188480` 调 `0x11832D0(cl=1)` 取走 `[0x21360C0]` 并清零（窗口过程 `0x1183FE3` 累加），同样经封装进步进。
- **修法（2026-11-24 更正，阶段 2 实际做法）**：旧版写的「在取的那一层累加鼠标」「n = 0 帧不取滚轮」「`Shadow` 把边沿 OR 回」都不对或
  不必要：输入要过一帧（`0x7058C7` 的封装更新）才轮到步进，n = 0 帧的封装更新会覆盖上一帧写好的值。阶段 2 改为**把封装更新挪到
  步进之前、只在有 tick 的帧跑**（这同时就是 latency-3：输入少走一帧）：
  - 钩 `0x705715`（`System::Update`）：n ≥ 1 时先调原封装更新 `0x77320(输入管理器, n)` 再步进；n = 0 时不更新封装，只做
    `ClearForUi`：清每个封装的 `+0x11/+0x12/+0x13` 与每名玩家的按下 / 重复 / 松开掩码（`+0xDBC/+0xDC0/+0xDC4`），把源
    `+0x48` 拷进封装 `+0xC`（源 `+0x4D` 关闭的跳过），UI / HUD 这一帧看不到边沿、但看得到当前摇杆 / 位移值。
  - 钩 `0x7058C7`：本帧已在步进前做过就跳过，否则（帧门没开、或 `[rdi+9]` 那条路径没经过钩子）照原版调。
  - 鼠标取（`0x1188479 → 0x11831F0`）与滚轮取（`0x1188480 → 0x11832D0`）：n = 0 帧不取，窗口线程的累加留到下一个有 tick 的帧，
    返回「没动」（鼠标给 `0x1765B30` 的 `{0,0,0,1.0}`，滚轮给 0）。
  - 封装更新的长按重复倒数是减 n（`0x1182BC0`），只在 n ≥ 1 帧调，重复速度与 60 帧一致；按键状态在 tick 帧采样，与原版 60 帧下
    每帧采样一次等价（两个 tick 之间按下又松开的轻点原版也看不到）。
  - `frame_rate_check` 的 `InputEdges` 用这个顺序建模：20 万帧随机按键 / 随机 n，步进看到的按下 = tick 采样到的按下，UI 看到同样多；
    对照（原版顺序、帧率高于 tick 率）步进漏键。`frame_rate_logic.h` 原来的 `Shadow` / `BeforeUpdate` / `ForStep` 已删。
  - 已知残留：原版 `[rdi+9]` 置位那一帧（主循环跳过 tick 计数）不经帧门，`Steps()` 仍按帧门上次的 tick 数判定，可能少取一帧鼠标位移
    （M，实机清单 §7-4 看）。

## 3. 第三方研究包（`D:\APP\edf6-120fps-kit`，不可信数据，只读，不运行、不拷贝）

一个名为 EDF6 Modernization 的 EDFModLoader 插件（`EML6_Load`）的源码、审计记录与运行日志，2026-09 到 11 月。要点：

- **帧门**：把 `0x11A2F4F` / `0x11A2F6B` 的 `call 0x11DAE60` 换成自己的判定（返回 eax = 本帧是否出帧、edx = tick 数），
  两处 `mov ebx,eax` 改成 `mov ebx,edx`；出帧节奏借游戏里一个现成的可配置帧计时器（`[0x2139B90]+0x18`，设置函数 `0x963DF0`
  写 `+8` = fps、`+0x18` = 1/fps，判定函数 `0x963E10`）。设置函数唯一的调用者在 `0xA0041`（H：反汇编核实了这两个函数的内容与调用者；
  `0x963E10` 没有直接调用者）。
- **节奏守卫**：网络块、滚轮、`+0x6C` 倒数、MapMgr 只在 n ≥ 1 的帧跑（与 §2.2 结论一致，我方已独立核实）。
- **输入**：R19 曾让边沿在 n = 0 帧保留，结果 UI 在两帧各看到一次（菜单「按一下走两格」）；R20 改成 n = 0 帧照常清给 UI、另存一份
  给下一步（与 §2.4 的保留方案同构）。R32 修正鼠标位移的累加与发布顺序。
- **镜头**：R33 在渲染准备 `0x1197B50 → 0x118DFF0` 处，对 `CharacterGhostCamera` 的 `+0x220` 用上一步 / 这一步插值、渲染后还原，
  以 `+0x52C`（第三方称步进代数，**未核实**）判断是否新的一步。注意：本插件的瞄准镜画中画早已把 `0x1197B50` 这个调用点
  改指向 `scope_lens.cpp` 的 `ProjectHook`（`RedirectCall` 会核对原目标，第二次挂必然失败），镜头插值只能并进 `ProjectHook`，
  或先把它重构成共享派发（阶段 3）。实机遥测（RTX 3060 笔记本，离线）：模拟 59.92 Hz、Present 约
  90 Hz、运动中每秒约 90 个不同的镜头矩阵。**用户反馈：镜头顺了，但仍有卡顿，跳跃等动作仍像 60 帧。**
- **其余域**：角色骨骼（A2）、植被（F1）、着色器时间（X1）、粒子 / 拖尾 / 带状 / 天气 / 弹（V1R-D1-U1）都只到「静态检查通过」或
  「链接产物审计通过」，**没有一个跑过实机**。其文档自己写明「完整的 120 帧视觉 / 游戏未建立」。
- **被否决的**：跳过 Umbra `resolveVisibility`（加载卡死）、Umbra 重发缓存（无收益）、辅助可见性降频（黑闪、阴影成块更新）。
- **性能**：n = 0 帧并不便宜。其分析里图形工作线程栅栏约 7 ms、Umbra `processVisibility` 每帧约 3 次、每次约 3 ms；某次测得
  n = 0 帧约 9.1 ms、n ≥ 1 帧约 5.5 ms（L，单机单场景）。也就是说在中端机上，解耦后实际能到的帧率大概在 90 上下，
  「不限帧率」的上限由每帧渲染成本决定。

我方没有拷贝它的任何代码或二进制；地址都按上面的级别自己核实过才写进本文。

## 4. 方案

### 4.1 帧门（阶段 2）

- 把 `0x11A2F4F` / `0x11A2F6B` 两处 `call 0x11DAE60` 指向一个近处小桩：`sub rsp,28h; call 判定; mov rdx,rax; shr rdx,32; add rsp,28h; ret`，
  两处 `mov ebx,eax`（`8B D8`）改成 `mov ebx,edx`（`8B DA`）。判定返回低 32 位 = 出不出帧、高 32 位 = tick 数。小桩在
  `AllocateNearCode` 的页里，用 `RtlAddFunctionTable` 登记 unwind（`UWOP_ALLOC_SMALL 0x28`），异常回溯能穿过它。
- 判定（`frame_rate_logic.h`）：先看呈现槽（`Ready`），没到就返回「不出帧」——**不调** `0x11DAE60`，因为它一数就把 `last`
  往前推，数了不出帧那几个 tick 就丢了；到了才调原 `0x11DAE60` 拿 n（可以是 0）。所以 tick 照原版边沿对齐，模拟长期保持
  59.94 Hz；步进最多被推迟一个槽（`frame_rate_check` 在 61 / 120 / 144 / 240 / 1000 / 不限下各跑 30 s 假时钟：每个过去的 tick
  恰好步进一次，显示时间单调、不跳）。
- 等待：循环里的 `Sleep(1)` 已是 `TickWait`；开启后改为等到下一个槽（`WaitCounts`），不再等 tick 边界。`FrameRateCap=-1` 不等。
- 垂直同步（H，见 §1）：SyncInterval 由 `0x11A3098` 的 `sete dl` 决定，平时恒为 1、追帧后 8 个渲染帧为 0，游戏里没有设置项。
  帧门开着时由插件接管：钩 `0x11A309B`（目标 `0x111D890`）自己算 dl：`FrameRateCap = 0` 照原版；开着时追帧窗口改按 tick 计
  （8 个 tick），上限高于刷新率或不限时传 0。开着 SyncInterval = 1 时帧率上限是显示器刷新率；60 Hz 显示器开垂直同步就没有意义。
- 排队帧数：开 `FrameRateCap` 时必须同时把 DXGI 最大排队帧数设为 1（`MaxFrameLatency`，`frame-pacing-re.md`），否则产帧率一高于
  刷新率，SyncInterval = 1 加默认 3 帧的队列会让 Present 一直堵在队列满的状态，延迟多 2–3 个刷新周期，正好抵消高帧率想要的低延迟。
  交换链是旧的 blt 模型（DISCARD、BufferCount = 1，`0x111B4C0..0x111B53A`），真正上屏不卡在刷新率还要翻转模型 + ALLOW_TEARING（latency-5）。

#### 4.1.1 加载期间不开帧门

加载画面上多出的 0-tick 帧只是把加载画面重画一遍，没有可插值的东西，还要占 CPU / GPU，拖慢加载。所以加载期间帧门按原版节奏走：
先数 tick，有 tick 才出帧，没有就等到下一个 tick 边界（`pacing::CountsToBoundary`，与 `FrameRateCap = 0` 时 `TickWait` 等的一样），
每个出的帧都步进；槽保持未上膛，加载结束后第一帧从当时重新起槽，不会为加载那段时间补发一串帧（`LoadingRuns`）。

判据：游戏自己的加载计数 `0x2139AB0 + 0x34` 大于 0（H，静态，EDF.dll 0x678CCB46，`frame_rate_sig_audit` 逐条核对）。

- 写：`0x1133FC0(obj, dl)` = `movzx eax,dl; lea eax,[rax*2-1]; lock xadd [rcx+34h],eax; ret`，dl = 1 加 1、dl = 0 减 1。
  15 个调用点全是这个计数：13 个直接传 `lea rcx,[0x2139AB0]`；另 2 个（`0x110B460` 里成对的 `0x110B527` / `0x110B644`）
  传 `mov rcx,[0x2135930]`，而 `[0x2135930]` 唯一的写入点 `0x10FFE3C` 写的是参数 2（`0x10FFC7A` `mov rbx,rdx`），唯一调用方
  `0x700F12` 传 `lea rdx,[0x2139AB0]`——也是 `&0x2139AB0`：
  - +1：AS `BeginLoading`（`0x1ACB10`）的 `0x1ACC03`、BVM native 0x0A `0x21070F`、`0x20FC24`、启动 `0x9E014`、
    `UiHQ_3DModelView` 异步回调 `0x9424C4` / `0x942542` / `0x9425B4`；
  - -1：AS `EndLoading`（`0x1B49D0`）的 `0x1B4A69`、BVM native 0x0B `0x210889`、`0x21FBD6`、上面三个回调里成对的
    `0x9424DF` / `0x94255B` / `0x9425CF`。
- 清零：`0x1133400` = `mov dword [rcx+34h],0; ret`，9 个调用点（7 个 `call`、2 个尾跳转 `jmp`）全是 `0x2139AB0`：`BeginLoading` 自己在 +1 之前（`0x1ACBF5`）、
  场景拆除 `0x70FEBA`、BVM native 8 `0x2105AF`、按名加载脚本 `0xB1A4F`、加载 `MainScript.as` 的 `0xB7C29`、`0xA1AF5`、启动 `0x9DF99`，
  以及尾跳转 `0x1B997D`（前面 `0x1B9971` `lea rcx,[0x2139AB0]`）、`0x226990`（前面 `0x226949`）。
  所以任务加载期间计数正好是 1；`EndLoading` 之后回到 0。
- 游戏自己就把它当「正在加载」：作业线程 `0x1133950` 在 `0x1133993` `lock xadd [rbp+34h],r15d`（读），大于 0 时 `Sleep(16)`
  （`0x1133C02`），不处理 `+0x90` 的作业队列。要是计数平时不回 0，这条队列就永远不跑，所以菜单和任务中它应为 0。
- 549 个任务脚本每个都恰好一次 `BeginLoading`、一次 `EndLoading`（M001：`BeginLoading → Preload… → WaitPreload →
  (Online_WaitStart) → EndLoading`），联机等人进场（`Online_WaitStart`）也算在加载里。
- 判据用 `> 0`，不用 `!= 0`：`BeginLoading` 在 `0x1ACB4E` 的虚调用返回非 0 时跳过清零和 +1，而 `EndLoading` 无条件 -1，
  计数可以短暂为 -1；下一次 `BeginLoading` 会清零。这种情况下那次加载帧门照开（与改动前一样）。
- 没选的：`System+0x68` 场景为空（`0x1198ECA`）的路径根本不渲染，任务加载画面期间场景很可能不为空，盖不住；任务对象
  `+0x2B8`（`BeginLoading` 写 1、`EndLoading` 写 2）没有现成的全局指针；`sync_load_probe` 只在调试版里装。

未经实机确认（静态推断）：启动那次 +1（`0x9E014`）由之后加载 `MainScript.as` 的清零抵消、菜单里计数为 0；`UiHQ_3DModelView`
的成对 +1 / -1 会让菜单里看 3D 模型时短暂关掉帧门。日志每次加载开始写 `FRAMERATE loading (count N)`、结束写
`FRAMERATE loaded after X s, N frames`，每 5 s 的 FRAMERATE 行带 `% of the frames loading`，实机看这几行即可确认。
签名（`0x1133FC0` 的 16 字节、`0x1133993` 的读）不符时帧门整套不装（与其它点位一样全有或全无）。

#### 4.1.2 持续过载不追帧（`OverloadNoCatchUp`，2026-12-29）

原版主循环在 `0x11A2EDA` / `0x11A2F76` 允许单帧最多补跑 `n = min(raw, 3)` 个 tick。当单步模拟本身已超过 16.68 ms（大群敌人或重型炮火，例如单步 20.2 ms + 渲染 2.6 ms）时，连续补跑 3 步需要 `2.6 + 3×20.2 = 63.2 ms`，导致 `0x11DAE60` 在下一帧继续返回 `≥ 3`，主循环永久锁死在「每帧跑 3 步、仅呈现 1 帧」（约 15.8 FPS，而模拟速度仍有 ~79%），画面掉到幻灯片并放大输入延迟。

- **机制**（`frame_rate_logic.h` `OverloadPace`，`frame_rate.cpp` `GateCount` / `SystemUpdateHook`，无需新增 `EDF.dll` 补丁）：
  - `0x11DAE60` 返回 `raw` 时已将原版时钟 `last` 推进 `raw * period`，把 `n` 夹到 1 不会累积时间债。
  - `SystemUpdateHook` 用 QPC 实测每次 `System::Update`（含步进与渲染，不含 VSync/槽等待）的实际耗时 `work`，经 `NoteWork(work, n, period)` 判断是否处于持续过载：
    - 孤立单帧卡顿（例如偶发 35 ms）不进入过载，仍允许下一帧 `n = 2/3` 完整追帧、零丢 tick；
    - 连续 2 帧实测 `work >= n * period` 或连续 2 帧收到 `raw > 1`（或收到 `raw >= 3` 且上一帧超预算）才进入过载，把本帧 `n > 1` 夹到 1（每步模拟立刻呈现一帧，上述 20.2 ms 场景从 ~15.8 FPS 提到 ~43.8 FPS）；
    - 恢复：收到 `0-tick` 帧立即退出；60 Hz 垂直同步等无 0-tick 帧场景下，连续 `kRecoverFastSteps = 8` 个实测耗时 `< n * period * 15 / 16` 的步进后平滑退出。
  - `SystemUpdateHook` 在 `n > 1 || rawStepCount > 1` 时照常刷新 `catchUp = kCatchUpTicks`（使 `SyncInterval = 0`），避免被夹到 `n = 1` 后 60 Hz 垂直同步把 22 ms 帧重新量化到 30/20 FPS。
- **开关**：`EDF6VehicleCrew.ini` 的 `OverloadNoCatchUp`（默认 `1`，仅在 `FrameRateCap != 0` 安装帧门后生效）。
- **离线验证**：`tools/frame_rate_check.cpp` `OverloadPaceTests` 覆盖孤立卡顿不丢 tick、20.2 ms 持续过载稳态对照（原版 15.8 FPS / 3.0 步/帧 vs 优化 43.8 FPS / 1.0 步/帧）、60 Hz VSync 滞回恢复、0-tick 立即恢复。

### 4.2 节奏守卫（阶段 2，§2.2 / §2.4）

网络块（逐个调用：`0x705633` / `0x705693` / `0x7056AE` / `0x7056BA`）、`+0x6C` 倒数（叶桩读 `[r14+4]`）、共享随机数 `0x705570`
只在 n ≥ 1 帧跑；阶段 3 再加两个（#371 审查第 3 条，dt 逐个核对后）：音量平滑 `0x7B3010`（`0x705946` 调用，
`+0x3C` 每次逼近 0.1、`+0xD8` 每次涨 0.01，按调用次数走）只在 tick 帧调，参数传上次调用以来各帧 dt 之和；负载计
`0x2139B84`（`0x11A3033` 写，LOD 裁剪 `0x134210` / `0x136621` 按 200–350 % 阈值读）只在 tick 帧写，0 tick 帧的轻 Update
不把它拉低。共 8 个守卫，缺一个就不装帧门。所有守卫都读最终 n（`0x11A2FD8` 把 ebx 存进 `[rsp+0xBC]` 之后，
即 `[rdi+9]` 置 0 和夹取之后的值），与 `[r14+4]` 一致。

逐个核对过、不需要守卫的（0 tick 帧带真实 dt 也不出错）：`0x705597` 的 `+0x68` 累加（全 EDF.dll 无读者）；
`0x7AF3E0`（按时间，不按次数）；`0x11A1CA0`（只在调试开关下跑）；`0x119D270`（只建 UI 的 UpdateContext，`+0x10` 放 dt，本身不累加；用它的各 UI 类见下面「未核实」）；`+0x6C` 守卫顺带跳过的 `0x70596F` → `0x77200`（停震动、重新枚举输入设备，
`+0x6C` 由 `0x704E60` 置 8，倒数只在 tick 帧走，原版也是 8 tick 后调一次，跳过 0 tick 帧是对的）。
未核实：几个 UI 类 OnUpdate 里按调用次数自增的字段（HUiMissionResult+0x794、HUiLobby+0x9DC、HUiRoom+0x8B4、
HUiRoomFixedPhrase+0x8F4、HUiRoomSetting+0x7EC、HUiOpening+0x10、UiNotice+0x28），读者未查，可能让这些界面的
动画在高帧率下变快，列为 §7 人测项。输入见 §2.4 修法（封装更新挪到步进前，也就是 latency-3）。阶段 2 结束时画面仍是 60 Hz 的重复帧，
但可以实机验收「模拟节奏、输入、联机不受影响」这一层，然后再加插值。

### 4.3 插值（阶段 3 起）

相位 `RenderAlpha`：n ≥ 1 的帧为 1（渲染在步进之前，画的就是这一步），n = 0 的帧为距上个边界的 tick 比例。每个域存「上一步 /
这一步」，在渲染读它的那一刻换成插值值、渲染后还原（不写回模拟状态）。遇到断点（瞬移、切镜头、换地图、载入）不插值：
`InterpolateRigid` 对超过 `maxMove` 米 / `maxTurn` 弧度、非刚体、手性不同、NaN 一律拒绝，调用方照原样渲染。

- 阶段 3：玩家镜头 + 玩家角色 / 所乘载具的根变换（两者必须同时上，见 §2.3）。镜头插值的挂点 `0x1197B50` 已被 `scope_lens.cpp`
  占用（§3），要并进它的 `ProjectHook`。插件自己改 `cam+0x220` 的功能（地图俯视 `map.cpp`、
  第一人称 `firstperson.cpp`、敌控镜头、遥控武器站视角、炮塔镜头）都在步进里写，渲染前插值覆盖的是它们写完的结果，正常；但
  它们切换时是断点，要靠 `InterpolateRigid` 的拒绝或显式「本步是切换」标记，阶段 3 逐个核对。
#### 4.3.1 镜头（fps-5 / fps-6 / fps-8，`src/frame_rate_view.cpp`）

- 快照（fps-5）：tick 循环里每个视口的镜头步进 `0x118DF40` 只在 `0x11995A6` 调用（`rcx` = 镜头，`rdx = lea [rsp+38h]`），它是循环的
  最后一个调用，排在各对象阶段（vtable `+0x38/+0x30/+0x20/+0x40/+0x28/+0x48`）之后。H。插件的镜头功能都挂在镜头 vtable 槽 4 上，
  步进返回时都已写完。钩子按镜头记 `prev / cur`（`cam+0x220` 64 字节世界矩阵 + `cam+0x24` 视野），最多 8 台；追帧（n = 2、3）时
  prev 是倒数第二步。
- 投影（fps-6）：`scope_lens.cpp` 的 `ProjectHook`（`0x1197B50 → 0x118DFF0`）开头调 `SetBeforeProject` 注册的回调（唯一注册者是
  `render_record.cpp`，它再按槽位调各功能的投影回合，帧率的是 `BeforeProject`）。n = 0 帧
  在投影前把 `cam+0x220` 写成 `InterpolateRigid(prev, cur, alpha)`、视野线性插值。字节已不等于 cur（别处在步进后改过）就不动。
  本帧帧末栅栏 `0x11A305A → 0x111CC20`（渲染线程已画完）后仍等于写入值的还原成 cur（`BeginFrame` 开头再兜底一次），所以下一帧的
  `Application::Update`、步进和插件逻辑读到的永远是模拟值。
- 断点（fps-8）：`FrameRateCameraCut(camera)`（`nullptr` = 全部）把这对 prev 设成 cur，下一步不插值。已接入的调用点：地图俯视
  开关失败与异常强退（`map.cpp`）、第一人称开 / 关（`firstperson.cpp`）、敌控镜头接管与交还（`firstperson.cpp` `enemyViewLast`）、
  瞄具缩放按下与复位（`sightzoom.cpp`）、步兵瞄具缩放档变化（`infantryscope.cpp`）、炮塔镜头三处硬复位（`turretcam.cpp`）。
  `InterpolateRigid` 自己拒绝一 tick 内超过 10 m / 1 rad 的跳变。
- 镜头 vslot_3（计划「阶段 3 前核查」第 1 条，已查）：镜头类里只有 `CharacterGhostCamera` 覆写了槽 3（`0xF8210`），其余镜头都是
  `SceneCamera` 的空实现 `0x118DE80`（`ret`）。`0xF8210` 每次调用都是「清空再重填」或整块快照覆盖（`+0xB00..+0xB40` 的视图 / 投影
  快照、`+0x5A4..` 的标记列表），不按调用次数累加，n = 0 帧多调一次无害（H，镜头本身；它遍历的 `0x5E11D0` / `0x5E0D60` /
  `0x22E510` 只核到读，M）。
- **由此带出的阶段 3 缺口（汇编已核，已修；画面效果待实机）**：槽 3 在录制里 `0x11979B4` 调，早于投影回调 `BeforeProject`
  写插值 `cam+0x220`。快照的来源（H）：`0xF8210` 开头 `0xF8248..0xF8286` 把 `cam+0x220..+0x25F`（世界矩阵，与插值写的是同一块）
  逐行抄到 `+0xB00..+0xB3F`，`+0x530` 抄到 `+0xB40`；全 DLL 只有这一处写 `+0xB00..+0xB3F`。读者是**槽 5** `0xF7B80`（不是之前写的
  槽 2 `0xF7650`：`0xF7C7D` / `0xF7C85` 读 `+0xB20` / `+0xB00`，`0xF8156 → 0xF6CF0` 在 `0xF6D8D` 读 `+0xB40`，这几处都在槽 5 函数体里）。
  线程（H）：`Application::Update` 在 `System::Update`（`0x705715`）之后的 `0x7058B7` 调 `0x11977F0`，它对 4 个视口（`sys+0x4D8`，
  步长 0x188，镜头 weak_ptr）调 `0x118E500(cam, renderer)`，往渲染环录一条 `{0x118D810, cam}`；渲染线程按 FIFO 在本帧录制的绘制命令
  之后执行 `0x118D810`：它从环里取出镜头（`0x51E90` / `0x51F00`），设视口后在 `0x118D98F` 调镜头 `[vtable+0x28]`（槽 5），再遍历
  `[cam+0x208]` 的子项（`0x11D43F0`）。所以 `+0xB00` 在渲染线程上、本帧 tick 之后、帧末栅栏之前被读。
  后果：n ≥ 1 帧录制时 `cam+0x220` 就是步进值，快照与场景一致；n = 0 帧场景按插值镜头画，标记按步进镜头投，会相对场景抖动。
  修法（`frame_rate_view.cpp` `BeforeProject` / `RestoreCameras`）：投影回合写插值时，镜头 vtable 是 `CharacterGhostCamera`
  `0x1768C10` 且 `+0xB00..+0xB3F` 仍等于步进矩阵 cur，就把同一插值写进快照；帧末栅栏后（渲染线程已读完）与 `cam+0x220` 一起还原，
  只还原仍等于写入值的。`+0xB40`（来自 `+0x530`）不插值，不动。没有选「插值提前到录制前」：那会让录制前回合里的其它读者
  （`FrameRateDrawnEye` 的调用者、第一人称）提前看到插值，改动面大。`frame_rate_sig_audit.py` 对真 `EDF.dll` 核对上述 vtable 槽、
  抄写指令、读点与 `0x118D98F`。实机清单：`FrameRateCap≠0` 下转镜头看敌人标记 / 准星是否贴合目标。

#### 4.3.2 玩家根变换（fps-7）

- 采样：镜头步进钩子（tick 结果已定）只认身份、数 tick（`StepRoot`）：`h = [cam+0x360]`（vtable 是四个兵种之一才算），徒步取身体
  实例 `[h+0x900]`，骑乘（`HumanOnFoot` 为假）取载具实例 `v+0xEE0`（`v = [h+0x1548]`）；只由第一台跟着这个兵的镜头计数。身份
  （h、v 及其控制块 `+kSelfCtrl`、实例指针）变了就清零重来并切断镜头。pose[0] 在录制的第一次投影时读（`SampleRoot`，与其余对象
  同一时机），读的是录制重抄后要画的值。原因（实机，2026-11-24，swarm 场景 `TestBoardVehicle=403_Tank` 骑坦克）：原来在步进时读，
  骑乘时每 5 秒约 1100 / 1110 个 n = 0 帧被记成「changed since its tick」（rootsLeft），插值几乎全失效；徒步为 0。载具的画面
  姿态在录制里另行重算，和步进时读到的不一致。追帧（一帧 2、3 个 tick）只采最后一个，这一对跨 gap 个 tick 接着用：
  `along = (gap-1+alpha)/gap`，截断阈值乘 gap（与 §4.3.3 其余对象一致）；超过 3 个 tick 重新配对。
- 写点：n = 0 帧在 `System::Update` 里的渲染录制 `0x1198FA4 → 0x11978D0`（`System_RecordDraw`）**里面**、第一次投影
  `0x1197B50`（0 号视口）时写（`frame_rate_view.cpp` `ProjectStart`，经 `BeforeProject` 的 `first`）。「录制里的第一次投影」由
  `render_record.cpp` 判定：录制调用期间打开，第一次投影或录制返回时关闭。所以一次没有投影的录制（载入中）不会让同帧
  `0x11978D0` 其它调用点的投影顶替成采样点。原因见下一条；`BeginFrame`（`System::Update` 之前）只设 alpha / ticks / age，不写。依据（H，汇编核对）：
  - `System::Update` `0x1198DA0` 进录制前依次调 `0x1195A80`、`0x1195F20`（整理对象表，会删对象、摘掉更新表里的裸指针）、
    `0x1197680`，再过 `0x1198F84 / 0x1198F8D` 两道门才到 `0x1198FA4`。在 `BeginFrame` 写，`0x1195F20` 删掉的对象就带着写过的
    pose 进了还原表；在录制调用处写，对象表已是本帧最终状态。
  - 录制在投影、绘制之前先重抄骨骼姿态（H，汇编；实机核对）：`0x1197950` 循环对 System `+0x428` 表（指针，`+0x438` 个数；
    M001 约 70 项，所有士兵都在）每项调 vtable slot 3。士兵的 slot 3 = `0x59A780` → `0x5750D0`（`add rcx,0x860; jmp 0x6C06A0`）
    → `0x6C06A0(h+0x860)`：`[+0x31C] & 1` 时调 `0x1100F10(h+0x900)`，把每根骨的骨骼记录 world（`rec+0xB0`，`rec = [inst+0x10]`，
    步长 0x110）整块抄进画面姿态数组 `inst+0x30`。之后是 `+0x358` 作业（`0x1197A0B`），再进视口循环、投影、绘制。
    所以在录制调用之前写的 pose 会被这次复制盖掉。#404 时实测（M001、FrameRateCap=1，临时诊断）：每帧写的 12 个 pose 全是士兵，
    帧末还原时 3600 / 3600 都已等于 `rec+0xB0`，不是我们写的值；玩家根（fps-7）也一样。也就是计数算作插值成功，画出来却是 tick 原样。
    挪到第一次投影之后：帧末 3600 / 3600 仍是我们写的值。
  - 调用点字节（`0x1198F96` 起）：`41 B0 01`（`mov r8b,1`）、`41 0F B6 96 E9 0C 00 00`（`movzx edx,byte [r14+0xCE9]`）、
    `49 8B CE`（`mov rcx,r14`）、`E8 27 E9 FF FF`（`call 0x11978D0`）；安装前整段比对（`kRecordSig`），`0x1198FA9` 不用 `rax`。
    `0x11978D0` 另有 4 个调用点 `0x93C3F / 0x9D8BA / 0x9DE91 / 0xBB48B`（载入 / 菜单画面），不挂。`frame_rate_sig_audit.py`
    对真 `EDF.dll` 核对签名、恰好这 5 个直接调用者、`0x1195F20` 在录制之前。
  - n = 0 时 `0x1198FB3 je 0x1199734` 跳过整个 tick 循环（`0x1198FA9..0x1198FB3` 只存 `[rsp+0x30]`、判 n）；循环后的 `0x1199753 → 0x11BE100`（清队列）、
    `0x1199764 → 0x118EFD0`（Havok 内存）不读绘制 pose。渲染线程在执行绘制命令时（`0x11009CB`）才读 `[inst+0x30]`，
    所以还原仍要放在帧末栅栏之后，不能放在录制返回后。
  - 一帧只写一次（`poseDue` 在写后清零，栅栏也清零：录制没来的帧不会拖到下一帧写）。
  - **调用点只有一个所有者**（`src/render_record.cpp`）。`edf::RedirectCall` 只接管仍指向原版函数的调用点，所以两个模块各自
    重定向同一点时，后装的那个会被拒、功能静默缺失。#395 复审发现过：帧率（`FrameRateCap≠0`）先装，第一人称的 Umbra 放置
    （`firstperson.cpp`，原来也挂 `0x1198FA4`）就装不上，日志 `FP installed: ... culling=0 pass=0`。现在由 `render_record.cpp`
    独占这个调用点（核对 `kRecordSig` 后只重定向一次，`Install` 幂等），也独占投影 `0x1197B50` 的回调
    （`scopelens::SetBeforeProject`，与镜中镜共用这个调用点）。各功能用 `renderrecord::Set`（录制前）和
    `renderrecord::SetProject`（每次投影，带 `first`）登记回合，按槽位固定顺序调用：
    1. **帧率**（`Slot::kFrameRate`）：第一次投影时采样并在 n = 0 帧写玩家根与其余对象的插值 pose（§4.3.3）；每次投影写镜头插值。
    2. **第一人称**（`Slot::kFirstPerson`）：录制前同步会话（`RenderStart`）；第一次投影时把视图模型交给 Umbra 的包围盒放到
       眼睛处（`FirstProjection` → `PlaceAll`）。
    - 包围盒为什么不能在录制前放（H，汇编 + 实机）：`0x6C06A0` 在 `[+0x31C] & 1` 时重抄骨骼后还调
      `0x11B30C0(model, model+0x110)`，按模型自己的包围盒重放 Umbra 对象，和第一人称 `Place` 用的是同一个函数、同一个模型。
      2026-11-24 M001 第一人称、FrameRateCap=1 临时诊断（Umbra 导入 `0x17567D0` 上数第一人称放过的对象在栅栏前被再放的次数）：
      18000 / 18000 帧身体和武器两个盒都在 `0x6C06F7`（调用者 `0x1197959`，即 `0x1197950` 循环）被重放，第一人称的盒从未
      留到绘制。以前看起来没事，是靠 `PassEndSelected` 把第一遍没画的视图模型补交（firstperson.cpp 开头 Wing Diver 的枪
      「五帧有四帧不在可见集里……关掉放置也一样」就是这个）。挪到第一次投影（循环之后、第一次绘制之前）。
    顺序理由：
    - 第一人称排在帧率之后。帧率的回合在第一次投影时已把这台镜头写成插值值，第一人称用的眼位就是本帧**实际绘制**的眼位：
      n = 0 帧取帧率插值后的镜头（`FrameRateDrawnEye`），否则取镜头本身。Umbra 按投影时交上去的镜头剔除；盒子若放在步进
      眼位，镜头在一个 tick 里移动的距离可能让盒子偏离镜头、被剔掉。插值只改骨骼 pose（`[inst+0x30]`）和镜头，不碰模型
      `+0x110` 的包围盒。
    - 两边各自 `renderrecord::Install()`，谁先装都一样。`FrameRateCap=0` 时只有第一人称的回合；第一人称关时只有帧率的回合；
      各自独立工作。离线 `render_record_test` 覆盖只重定向一次、投影只共享一次、按槽位排序、`first` 每次录制只给一次
      （录制外、未投影的录制之后都不给）、各自单独、签名或重定向失败不重试。
      改写点所有权在运行期登记（`common/code_owner.cpp`）：`RedirectCall` / `PatchCode` / `RedirectImportCall` /
      `PatchVtableSlot` 在读写字节之前，把这几个字节登记给调用它的源文件（默认参数 `__builtin_FILE()`，在调用处展开）；
      插件自己 `VirtualProtect` 写代码的地方先调 `edf::ClaimCode`。两个文件登记到同一字节就在日志写
      `PATCH conflict: A and B both patch EDF.dll+0x…`，不管第二个改写成功还是被拒；装载完写 `PATCH owners: N claims, M conflicts`。
      `perf_probe.cpp` 的 `Chain` 按设计叠在别人的 thunk 上，登记为 `Claim::kLayered`，不和任何人冲突。登记时同时存下这几个
      字节当时的值；`PatchCode` / `PatchVtableSlot` 每次写成功后调 `ReleaseRestored`，字节回到登记时原样的登记就撤销（回滚、
      任务结束卸补丁的模块不再让后来改同一处的模块误报冲突），同一文件重登不再重复报冲突；装载汇总多一项 `let go (put back)`。离线
      `code_owner_test` 覆盖冲突、链式、同文件重登、部分重叠、默认所有者；`redirect_owner_guard` 只守「所有写入都经过登记」。
      #395 时的静态扫描只认首参里的 `k*` 常量，漏了字面地址、循环变量、`PatchCode` 写 E8 和手写 `VirtualProtect`。
  `D = cur⁻¹ · InterpolateRigid(prev, cur, alpha)`，
  右乘到下列模型**每个实例**（`model+0xA0`、基础 LOD `[model+0x1B8]`、LOD 表 `[model+0x250]` 各项 `+0x58`）**每根骨**的 pose
  （`[inst+0x30]`，个数 `[inst+0x20]`，每骨 0x40 字节世界矩阵）：身体 `h+0x860`、`[h+0x1950]` 全部武器的 `+0xF30`、骑乘时的载具
  `v+0xE40`。骑乘时身体和武器也乘载具的 D（刚性乘客）。蒙皮按每根骨自己的矩阵算，只改根骨会把皮撕开，所以全部骨骼都要乘。
- 还原：本帧帧末栅栏后（`BeginFrame` 开头兜底），实例 / pose 指针 / 个数没变的，**逐骨**比对：仍等于写入值的骨还原成写入前，
  别人写过的骨归别人。记录和前后两份拷贝在第一次写之前就入表，写到一半出异常也能还原。
- 第一人称视图模型的锚点取自绘制时的 pose，D 在 `anchor⁻¹` 里抵消，徒步不会乘两次。骑乘第一人称不是缺口（H，源码核对）：
  `firstperson.cpp` 骑乘时把两手 `view` 设成单位阵、`shown=false`（身体骨不改），`DrawOwnedModel` 骑乘一律走 stepT，
  即乘单位阵，载具 pose 上本模块写的 D 原样保留。徒步时 `DrawTransforms` 失败（罕见）才退回镜头步进时的 stepT，那一帧视图
  模型跟 tick 镜头而不是插值镜头，需实机确认是否可见。同车其他士兵经 #395 的乘员路径乘载具 D。
- n ≥ 1 帧（有 tick）不写。原版是否有「渲染线程读到 tick 正在写的 pose」的竞争（计划里的 R1）：**成立（受击反应，已修）**，见下面逐个调用点的
  结论；原先「60 帧下每帧都同样落后所以看不出」的说法没有证据。已核对（H，汇编 refs）：画面姿态 `inst+0x30` 由 `0x1100F10` 从骨骼记录 `rec+0xB0` 整块复制，
  士兵这次复制在录制的 slot 3 循环里（`0x1197950`，渲染线程此时空闲，见上），tick 只写 `rec+0xB0`；若 `0x1100F10` 只在录制
  里被调，原版就是双缓冲、没有 R1。`0x1100F10` 共 26 个直接调用点：子弹 / 弹壳 / `LODModelObject` / `efs::RenderInfo_Model`
  等 `vslot_3`（与 `+0x428` 表同一槽，推测同样由录制循环调）、UI `Skin_*::vslot_3`、`HudPlayer_CrossHair::vslot_3`、
  `UiHQ_3DModelView::vslot_2`（菜单）、`DropItemManager::Unit::vslot_1`，以及未命名的 `0x14EC50`（经 `0x1127B0` / `0x117495`）、
  `0x176200`（`0x17A5B4`）、`0x22F9A0`（`0x23F58C`）、`0x2695F0`（`0x26AD94`）、`0x6BA950`、`0x6BB890`、`0x7F5560`。
  逐个追线程（2026-11-30）：

  先定槽位语义（H）：SceneObject 槽 3 = `OnSyncRender`（`OnSyncRender@LaserBullet02/MissileBullet01/…` 的 lambda 都落在槽 3），
  由录制 `0x11978D0` 在 `0x1197956` 按 `+0x428` 表调；槽 5 = `OnUpdate`（`SoldierBase::OnUpdate` 的 lambda 在槽 5 `0x59ABB0` 里），
  tick 里 `0x119940D` 按 `+0x448` 表调；槽 9 = `OnMessage(id, payload)`（`GameObjectBase` 槽 9 `0x54A530` 按 `id-0x10000000` 分派）。
  入表由 `0x1195F20` 按 `[obj+0x1A]` 位决定：bit0 → `+0x428`、bit1 → `+0x468`（tick 槽 4）、bit2 → `+0x448`、bit3 → `+0x488`（槽 7）。
  录制在 `System::Update` `0x1198FA4` 发出，之后才进 tick 循环；渲染线程在 tick 期间画的是上一份录制。

  | 调用点 | 谁调 | 线程 | 竞争 |
  |---|---|---|---|
  | 子弹 / 弹壳 / `LODModelObject` / `efs::RenderInfo_Model` / UI `Skin_*` / `HudPlayer_CrossHair` 的 `vslot_3` | 录制槽 3 | 录制（渲染线程空闲） | 无（H） |
  | `0x22F9A0` | `0x23F58C`，`EfsBullet::vslot_3`（叶 `0x23F570`） | 录制 | 无（H） |
  | `0x2695F0` | `0x26AD94`，`MissileBullet01::OnSyncRender` 内 lambda_1 的 Holder 槽 1（vtable `0x17A1D00`，lambda 在槽 3 `0x26A810` 里建） | 录制 | 无（M-H，假定 lambda 同步调用） |
  | `0x14EC50` | `0x1127B0` 是无人引用的 jmp 桩（无 rel32、无绝对指针，H）；另一路 `0x117495`（`0x1169B0`）← `0x111020`，它作为任务入口在 `0x11E51E` 交给 `0x114A40`，`0x11E1E0` 等任务完成才返回；再上是 `0x117F90` ← `MapMgr::vslot_0` / `0x118A10`（任务脚本原生函数） | 地图加载任务 | 无：动的是还没进录制的对象（M） |
  | `0x6BB890` | 只有各 `Factory@X::vslot_2`（Create）链：`EntityMissileBody`、`BarrierBullet01`、`DecoyBullet01`、`SentryGunBullet_Open01`、`SupportUnitBullet01`，及 `0x29AC60` / `0x314AD0` | tick（生成） | 无：新建对象，尚不在任何录制里（M） |
  | `0x7F5560` | 无直接 / rel32 / 绝对指针引用 | 静态不可达 | 无（H） |
  | `UiHQ_3DModelView::vslot_2` | 菜单 | 菜单 | 不涉及任务内插值 |
  | `0x6BA950`（`0x1100B90` 写模型矩阵 → `0x11005E0` → `0x1100F10`） | ①`Factory@EDF6_GiantDangoLarge::vslot_2`（生成，无竞争）；②`EventHelicopter` / `FarEventObject::vslot_9` 经 `0x5C50C0`（消息）；③`HumanBase::vslot_18` `0x5717D0` 在 `0x571E40`，参数是身体模型 `h+0x860`、`[h+0x1420]`、矩阵 `h+0x60`。③有条件：`h+0x1181/0x1182/0x1183 == 0`、`[h+0x39C] == 0`、槽 `0x108` 检查、`0x56FAD0(h+0x1150, 0x56C9B4)` 为假、`[h+0x1590]+8 != 0`。`vslot_18` 由 `GameObjectBase::vslot_9` 的消息 `0x10000000`（伤害类）→ `0x547C30` → `0x5485F9` 调 | tick：已找到的 `0x10000000` 发送者都在 `OnUpdate` 或消息处理里（`SpiderStringBase` 槽 5 `0x27CC00`、`SpiderStringBullet03` 槽 5 `0x285700`、载具槽 9 `0x612AB0` / `0x644130` / `0x652E70` / `0x673850`、`0x543920`、`0x5EE8E0`、`0x5F30E0`、`0x6CA920`） | **有，③已修**（`frame_rate_tick_pose.cpp`）：受击反应那一 tick 在主线程改写已进本帧录制的士兵身体 `inst+0x30`，渲染线程可能同时在读。投递路径（H）：发送者在自己的函数里同步先调目标槽 10（`+0x50`，`0x54AA50` → `0x774260` 联机预处理 / 改写消息 id），紧接着调槽 9（`+0x48`），例如 `SpiderStringBase` 槽 5 `0x27D646..0x27D672`，所以槽 9 的受击处理跑在发送方所在的 tick 主线程。②（`0x5C51B6`，远景事件物体）也已推迟至栅栏 |
  | `DropItemManager::Unit::vslot_1` `0x2C8670`（把 `this+0x70` 矩阵经 `0x1100B90` 写进 `[this+0xD0] + [this+0xC0]*0x370 + 0x20`，再 `0x1100F10`） | Unit 由 `0x2CA610` 构造（另两个构造点 `0x2C6D40` / `0x2C7110` 无调用者），`0x2CA610` ← `0x2C7950` ← `0x548AE0` ← {`0x547C30`（消息 `0x10000000`，`0x54849E`）、`Humanoid/Martian/SoftBodyHumanoidBase::vslot_17` `0x4704B0`、`0x2C88E0`、`0x2C8C80`（`Event_ItemDrop::OnEvent` lambda）}，以及任务原生 `0x98450` | `Unit::vslot_1` 静态无调用者（M-H）：无直接 / rel32 引用；vtable `0x17A6C18` 只被构造 / 析构引用（`0x2C6D4E`、`0x2C7122`、`0x2C74B9`、`0x2CA713`、`0x2CAD52`）；遍历 `+0xDE0` 链表的函数里没有对 Unit 的 `[rax+8]` 调用（`0x2C8C12` 是 Collect `0x2C8AC0` 里拾取回调 functor 的槽 1，其余 `[rax+8]` 是控制块释放，`0x2C8EE2 call r9` 是别的对象的 `+0x18`）。另外它写的是管理器共用的模型槽 `mgr+0x20+type*0x370`，不是每个箱子自己的模型；箱子平时由每帧的 `0x2CA350` → `0x11B30C0(model, unit+0x70)` 放置 | 无（M-H），不钩 |
  | `0x176200` | `TreeSkinningModel::vslot_4` 在 `0x17A5B4` 调它，复制骨骼后向 `0x1104100` 提交绘制。 | 树群受击的槽 13→14 和槽 15 查询单棵树的碰撞条目，见下文。 | 这条消息分派路径不复制绘制姿态。 |

  **R1 结论：成立（受击反应，H 链 + M 时机）。** 录制的绘制命令边录边流给渲染线程（H）：渲染环（renderer `0x2136FF0` `+0x28A8`）
  `0x51D00` 预留、`0x51D60` 提交、`0x51DB0` 发布，`0x51D60` 每满 0x100 项自动发布一次（`lock xadd [rcx+0x44]` 后唤醒 `[rcx+8]`），
  渲染线程在 `0x51E90` / `0x51EC2` 取命令；所以渲染线程可以和本帧 tick 同时执行本帧已录的绘制（某只士兵是否正好此刻被画是 M）。
  画面姿态 `inst+0x30` 只在渲染线程执行绘制时读（蒙皮调色板 `0x11009A0`，读点 `0x11009CB`）。`0x6BA950` 拆开（H）：
  `[model+0x340]` 非空时 `0x116DFB0(model+0x330, [0x1C36994])`、`0x1165A90(model+0x330, animId)`；`0x1100B90(model+0xA0, mat)`
  （置 `inst+0xB0=1`、写根记录 `rec+0xB0..+0xE0`、`jmp 0x1100010` 更新层级）；`0x11005E0`（`inst+0xB0` 置位时重算包围盒
  `inst+0x70..+0xA8`）；末尾 `jmp 0x1100F10` 把 `rec+0xB0`（`rec=[inst+0x10]`，步长 0x110）逐骨抄进 `[inst+0x30]`（每骨 0x40）。
  士兵调用点在 `0x5717D0`（HumanBase vtable `0x17CFD20` 槽 18；士兵类槽 18 `0x5985C0` 在 `0x59860C` 直接调它，另一个直接调用点
  `0x586388`）里的 `0x571E40`，前置门 `0x571E26 call 0x5A6CF0([rbx+0x1590])`；返回后 `0x571E45` 不读 `rax`。
  士兵的录制槽 3 `0x6C06A0(model)` 在 `[model+0x31C] & 1` 时依次 `0x11005E0` → `0x1100F10` → `0x11005E0` → `0x11B30C0`，所以下一份录制
  本来就会重抄；士兵都在 `+0x428` 表里（#404 实测）。60 帧原版同样有这个竞争；不限帧率的 n = 0 帧没有 tick，不新增。

  修复（已实施，`src/frame_rate_tick_pose.cpp`，随插值层安装）：
  1. 不全局挂 `0x1100F10`（26 处里大多数在录制里）。
  2. `0x571E40` 的 `call 0x6BA950` 改到 `Reposition`：照做 `0x6BA950` 的前四步（同样的参数、同一个混合常量 `[0x1C36994]`），
     不做尾部的 `0x1100F10`，把模型及其所属对象的弱引用记下（去重，最多 64 个，满了就当场照原版复制）。安装前整段比对调用点和 `0x6BA950` 全部
     131 字节（`frame_rate_sig_audit.py` 另核每个 call 目标和常量地址）。
  3. 补复制放在帧末栅栏之后（`FrameEndHook`，`RestoreFrame` 之后调 `tickpose::Flush`），不放在下一次录制前：栅栏返回时渲染线程
     已画完本帧，而下一帧的对象删除 `0x1195F20` 还没跑，tick 里记下的模型都还在；放到录制前回合则要跨过 `0x1195F20`。补复制前
     检查弱引用仍指向同一场景对象且对象仍存在。士兵自己的录制槽 3 之后照常再抄一次。
  4. 插值层契约不变：本模块写 D 的模型若被别人改写过，「字节已不等于写入值就不动」照旧放弃这一帧的插值。
  5. 远景事件直升机及远景物体也在动画切换时调用同一函数（`0x5C51B6`）。`0x5C5125` 取物体 `+0x5C0` 的模型，士兵取 `+0x860`，各自用对应的物体保留弱引用。日志中的 `event objects deferred` 单独记录事件物体。
  6. 树群消息 `0x14AF7A` 调槽 13，`0x149843` 尾调槽 14。槽 14 / 15 在 `0x14AC58` / `0x14CEFB` 调碰撞条目的槽 4，紧接着测试 AL。`0x1404A0/140509` 建 `MapObject_AnyObject/Tree`，`0x140557 → 0x1481F0` 按物理 body ID 将对象写入树群 `+0x1E0` 的表。单棵树的槽 4（`0x14AA00`）返回 true，AnyObject 的（`0x14A9F0`）读自身 `+0x51`。受击后的树记录进入 `+0x270` 队列，由树群的绘制同步槽 3（`0x14B04A/14B0AA`）消费并创建倒树的绘制对象。此前推测的槽 13 → 骨骼拷贝竞争在这条路径上不成立。
  7. `FrameRateCap=0` 保留原版时序作为 A/B 基准。给这个模式单独安装帧末栅栏及两个重定位钩子会改变基准的绘制行为。
  8. 实机验收：受击帧不再出现半新半旧的身体姿态；`FRAMERATE R1 hit poses deferred / copied / gone` 日志行看到推迟与补复制计数。
- 日志：每 5 s 的 `FRAMERATE` 行带 `0-tick projections blended / as stepped` 和 `player root blended / as stepped`。

#### 4.3.3 其余对象的根变换（阶段 4 PR-e，`src/frame_rate_objects.cpp`）

逆向（H，汇编核对）：

- `System = [image+0x20B2958]`（`scene::ObjectManager`）。`+0x448` / `+0x458` 是每 tick 要更新的对象表（裸指针数组 / 个数）。
  `0x1198DA0` 的对象阶段逐个调用它们；有父对象（`[obj+0x38]≠0`）的也在表里，只是跳过。`+0xCE0` 是 tick 计数，每 tick 在
  `0x1198FD0` 加 1（`[sys+0x68]==0` 时走 `0x1198EE0`）。
- 一个 tick 里的调用顺序：
  1. `0x11993D6` 调 `0x1195F20` 整理对象表。
  2. 对象阶段。
  3. `0x119950B` 调各管理器的 slot 0x48。
  4. `0x11995A6` 镜头步进（#395 时的采样点，现已挪走，见下）。
  5. `0x11996B3` 调 `0x1193D50`，即各管理器的 slot 0x28。
- `0x1195F20` 整理对象表的过程：
  1. 先走 `+0x4A8`，删掉 `+0x18` 带 4 位的对象（`0x118A1B0`）。
  2. 再走 `+0x3E0` 链表。节点 `[2]` 是对象，`[3]/[4]` 是 weak_ptr。
  3. weak_ptr 已失效的，从 `+0x420/+0x440/+0x460/+0x480` 各表摘掉裸指针。
  4. 其余的按 `+0x19` 对 `+0x1A` 同步各表成员（bit4 → `+0x448`）。
- 所以**表里的裸指针在两次整理之间可能已经悬空**，不能在 0-tick 帧凭表判断对象还在不在。
- 对象自身的弱引用：`+0x28` 存 self，`+0x30` 存控制块。控制块 `+8` 是 use 计数、`+0xC` 是 weak 计数，vtable 为 {destroy, delete}。

做法：

- **采样**：在渲染录制的第一次投影（`ProjectStart`，fps-7 写玩家根之前），每帧都调；`+0xCE0` 比上次变了才采，
  所以每 tick 最多一次。录制在本帧 tick 循环之前，tick 之后的第一次录制看到的就是那个 tick 跑完所有作业后的根；投影时
  录制已经把骨骼记录抄进画面姿态（§4.3.2 写点），所以采到的就是要画的根。
  一帧跑两个 tick（掉帧追帧）时只采到第二个：两次采样相隔 `gap` 个 tick（1–`kMostGap` = 3）仍算一对，接着插值，
  画在 prev→cur 连线上「cur 前一个 tick」往后 alpha 处（`(gap − 1 + alpha) / gap`），剪切阈值乘 gap；相隔更多（采样空闲、卡顿）计数重来。
  - 遍历更新表，只取 `thermal_models.cpp` 认得的家族：人形 / 士兵 / NPC / 他机玩家（HumanBase）、载具（含空车，VehicleBase）、
    虫、巨人、怪兽、UFO 等。`+0x18` 带 4 位（待删）的不采。
  - 采每个对象主模型实例 `model+0xA0` 的 pose[0]。
  - 新对象在它的控制块上加一个 weak 计数，以后判活只看 use 计数，不读已释放内存。某 tick 不在表里了，就归还 weak 并删记录；
    任务场景释放时（`mission.cpp` 的 `ReleaseGroupHook`，组 2，与 `crew::SceneOver` 同处）`frameobjects::SceneOver`
    先还原、再归还全部 weak、清空记录。
  - 身份（控制块、vtable、实例）变了，或上一 tick 没采到，就重新计数。
  - 表只在 tick 帧扩容（初始 1024 对象、4096 个 pose、1M float），扩容在 `noexcept` 里 `try/catch(std::bad_alloc)`：
    失败则本 tick 不采样（之后的帧照 tick 画），不抛出。`Install` 的初始预留同样，失败就不启用本层，记一行日志。
- **为什么不在镜头步进采样**（#395 原做法）：镜头步进之后 tick 里还有 `0x11BEBE0`（Havok 查询回调）、`+0x358` 作业表（各元素
  vtbl[1]，经 `0x118FC00`）、不暂停时 `0x1193D50`（`[sys+0xCC0]` 各项 slot 0x28，再 `+0x370` 作业）、再一次 `+0x358`，都是运行时
  按 vtable 选的调用。实机 M001、FrameRateCap=1 时，每 5 秒照 tick 画的约 4500–5700 个对象全部是 `pose` 原因（采样后根又被
  改过），比插值成功的约 1800 个还多。挪到下一帧的录制之后，这些写入都在采样之前。
- **为什么不在录制调用之前采样**（#404 做法）：录制自己先重抄士兵的骨骼姿态（§4.3.2 写点）。在那里采到的是上一次录制抄的、
  tick 之前的值，写的也被盖掉。实测（M001、FrameRateCap=1）：每 5 秒约 5400–6300 个 `pose`，全是 Ranger（vtable
  `EDF+0x17CDF28`，`AssultSoldier`），都出现在采样之后的 0-tick 帧。挪到第一次投影后：`pose` 0，每 5 秒插值成功
  8300–9200 个（之前约 1780），帧末写入全部还在。之后若再有 `pose`，就是投影之前有人写根，照 tick 画、不用过期的一对插值。
- **读法（性能）**：采样和写入读的都是游戏此刻持有的活对象（采样时在更新表里的；自己控制块 use 计数 > 0 的；座位 /
  武器架 weak_ptr 活着的），不再逐个问 `Readable`，整段在 `__try` 里。`thermal_models` 为此加了 `EnemyModelsLive` /
  `EnemyModelLive` / `EnemyFamilyLive`：同样的 RTTI 规则和缓存，只有第一次见到的 vtable 才经 `Readable` 解析 RTTI，模型 vtable 的
  判定也按 vtable 缓存。`Readable` 只问 System 和它的更新表：离线测试 `frame_rate_objects_test` 中 20 个和 2000 个对象的采样都只问
  2 次、一帧写入也只问 2 次（审查时 stress:30 采样每步 4.74 ms 全在 `Readable`）。例外：载具扳机武器的登记检查
  `IsAnimationModel` 走带检查的读法，每把武器每帧问一次（只有载具才有，数量少）。
- **只在有 0-tick 帧时采样**：最近一次 n = 0 帧之后的 `kIdleTicks` = 60 个 tick（60 Hz 下 1 s）内照常每 tick 采样。超过这个窗口、
  从没出现过 n = 0 帧、或帧门没装上（`frame_rate.cpp` 视图装上但 `InstallGate` 失败，alpha 恒为 1，从没有帧说自己是 0-tick），
  就跳过采样，计入日志 `ticks not sampled (idle)`。stress:30 每帧都有 tick 时，这一步每步省 0.6–1.3 ms。tick 数按 `+0xCE0`
  的变化计，不按调用次数：一个 tick 调多少次（多视口、一帧多次录制）都只算一个，一次录制前跑了两个 tick 就算两个（#395 时
  在镜头步进里按调用计数，分屏时窗口只剩一半）。窗口外的第一个 n = 0 帧在自己的录制里立刻采样（窗口从它重新开始），但上一个
  tick 没采到，这一帧已知对象全部计入 `samples`，再过一个 tick 恢复插值。空闲期间保留已知对象及其 weak 计数（上限是最后一次
  采样的对象数），恢复采样时不在表里的再归还；场景释放后重新从空闲开始。离线用例：`frame_rate_objects_test` 的 `Idle`
  （含每 tick 两次调用、一次录制前两个 tick）。
- **写**：n = 0 帧，在采样和 fps-7 之后，同在渲染录制的第一次投影（见 §4.3.2 写点与调用点所有者）。
  - 对象必须还在、vtable 不变、当前绘制的 pose[0] 仍等于 cur（tick 后没人改过）。
  - `D = cur⁻¹ · InterpolateScaled(prev, cur, alpha)`：均匀缩放按比例插值；挤压 / 镜像 / 一 tick 超过 `kCutMove` 10 m 或
    `kCutTurn` 1 rad（57°）的不插值。这两个阈值不是游戏里读出来的：是 fps-8 给玩家根定的「瞬移 / 复活 / 镜头切换」判据
    （`frame_rate_view.cpp`），这里沿用，让对象和玩家根判法一致。真实运动若超过它们，会照 tick 画并计入 refused 的
    move / turn，实机看这两个计数决定要不要按家族调整。
  - 右乘到对象 `EnemyModels` 给出的每个模型、每个实例、每根骨上。四个兵种类（含 NPC）连带 `[h+0x1950]` 的武器一起乘。
  - **载具扳机武器**：载具 `+0x638` 武器架（`+0x648` 个数，步长 0x48，`+8` 控制块、`+0x10` 武器），控制块 use > 0 且武器
    `+0xF30` 是已登记的 AnimationModel（`thermal::IsAnimationModel`：vtable 是 EDF.dll 的或 RTTI 是 AnimationModel，且 `+0x10`
    Umbra 对象已设）时，乘这辆车的 D；不是的不碰。注意：载具武器 `+0xF30` 是否真的作为独立模型绘制，静态没有确认；
    登记检查只保证不写非模型内存。
  - **乘员随车**：先走每辆载具（`+0x608` 座位，按座位 weak_ptr 判活）。座位上的人形（同车 NPC、EDF6AutoTurret 副炮射手、
    他机玩家）及其武器一律乘这辆车的 D，不用自己的。玩家载具的其他乘员乘 fps-7 的 D。车停着，乘员算「静止」；车不插值，乘员也
    照 tick 画，原因随车。
  - **子对象**（`[obj+0x38]` 有父对象）：在更新表里的，和其它对象一样用**自己的** D，不跟父对象的 D；不在表里的照 tick 画。
    刚性连着的父子各自插值，结果近似一致，但不保证严格贴合。
  - 玩家本人和玩家载具留给 fps-7，不重复乘。fps-7 只乘载具自己的模型 `v+0xE40`，所以玩家载具的扳机武器（`+0x638`）在这里乘
    fps-7 的 D，与车身同步；fps-7 没写车身（被拒或照 tick 画）时，这些武器也照 tick 画。离线用例：`frame_rate_objects_test`
    的 `RidersAndWeapons`。
  - 每个 pose 一帧只写一次（按 pose 指针去重）。先把记录、写前副本和写后副本存好，再写 pose：中途出错也能还原。0-tick 帧不分配；
    表不够时其余对象照 tick 画（`full`），下个 tick 扩容。
- **还原**：与 fps-7 一起放在 `RestoreFrame`（本帧帧末栅栏后），先还原本模块，再还原 fps-7。前提全部满足才还原：
  - 记录仍是同一个对象且对象还在（use 计数、weak-this 控制块不变、未带待删位）。
  - 乘员仍坐在原座位，控制块不变。
  - 模型仍属于这个对象：自己的模型重新取 `EnemyModelsLive`；士兵武器按槽位仍是同一把；载具武器按架位仍是同一把且控制块不变。
  - 实例仍是这个模型的，pose 指针和骨数不变。
  - 然后**逐根骨**比较：仍等于写入值的骨还原，写入后被别人改过的骨保留别人的。
- **联机**：只改画面上的 pose，n ≥ 1 帧不碰，不发包（`frame_rate_net_guard` 把本文件列入每帧文件）。
- **谁会看到插值后的 pose**（#395 复审核对，H）：从 `0x70571A`（`System::Update` 返回）到帧末栅栏 `0x11A305A` 之间，HUD
  `0x11977F0`、声音 `0x7B3010` / `0x7AF3E0`，以及 `0x1630BA0` / `0x1134A10`，都可能读到写入的插值 pose。这些路径里没找到回写
  逻辑状态的代码：联机同步 `0x788460` 在 `System::Update` 之前，而且只在 n ≥ 1 帧跑。所以插值只影响这一帧的画面和这些读者
  （例如声音位置偏到 tick 之间），不进入模拟。
- **日志**：每 5 s 在 `FRAMERATE` 行后另起一行，有数才打：
  - `objects N: blended / (riders) / still / as stepped (gone/vtable/pose/samples/unsampled/refused/full/fault) / most poses a frame`。
    原因：`gone` 对象已释放或待删；`vtable` 地址上换了类；`pose` 采样后根被别处写过；`samples` 只见过一个 tick；`unsampled` 有
    tick 没经过镜头步进采样；`refused` 插值被拒（下面的拒绝计数分原因）；`full` 表不够；`fault` 读出错。乘员随车计原因。
  - 玩家根和对象的拒绝原因计数，分 alpha / not rigid（含 RigidSign 容差）/ mirrored / move / turn。

仍按 60 Hz 画的：

- 挂在载具 / 角色上的特效、粒子、拖尾、光源、弹（不是带骨骼模型的对象，阶段 5）。
- `+0xF30` 不是已登记 AnimationModel 的载具扳机武器。
- 采样空闲（最近 60 个 tick 没有 n = 0 帧）之后的头两个 tick，计入 `samples`。
- `thermal_models.cpp` 规则外的对象类；不在 `+0x448` 更新表里的对象（含不在表里的子对象）。
- 一 tick 内被镜头步进之后的作业改过根的对象（见上「为什么采样留在镜头步进」），计入 `pose`。
- 根有非均匀缩放的。
- 超过 256 种 vtable 后，没进缓存的类每次都现查（只影响性能，不影响结果）。
- n ≥ 1 帧的原版竞争（同 fps-7）。

- 阶段 4：所有角色 / 载具 / 敌人的骨骼。
- 阶段 5：植被风、着色器时间、粒子 / 拖尾 / 弹。

### 4.4 联机

只改呈现，模拟与网络节奏不变（§4.2 让网络块保持原节奏），所以**不需要升房间协议**：同一房间里有人开、有人不开，模拟结果一样。
阶段 2 实机要验证这一点（EDF6Coop 自己的每帧钩子在不在 n = 0 帧多跑，见 Coop 仓库）。

插件自己的联机通道（2026-11-24 审查，`guards/src/frame_rate_net_guard.rs`）：n = 0 帧不跑泵、不发包。泵 `RunSupportNetTick`
（`support_net.cpp`）按 `GameFrame()` 去重，`GameFrame()` 只在 `SeeFrame` 读到 System+0xCE0 变了才推进；+0xCE0 只在
`0x1198EEA` / `0x1198FDA` 写，后者在 tick 循环里，n = 0 时 `0x1198FB3` 跳过整个循环。`SeeFrame` 只在 tick 内调用（载具输入、
NPC Think、空母激光、支援分派、PvP）。直接发包的点都在 tick 路径上或是一次性事件，周期重发按时间或逻辑帧限频。每个渲染帧都跑的
文件（HUD、Present、UI、窗口消息、fps-9 的几处、`map.cpp` 每帧钩子）不发包。低风险：`room_ui.cpp` 每帧调 `RoomPvpTick` 写
EDF6Coop 大厅属性，值不变就跳过，被拒时按调用次数重试（高帧率下重试更频，不分歧）。EDF6Coop 自己的每帧工作挂在
`0x7056AE`，由守卫限在 tick 帧；双机实测留给维护者（§7-5）。

## 5. 阶段与现状

| 阶段 | 内容 | 现状 |
|---|---|---|
| 1 | 呈现槽、tick 只在出帧时数、渲染相位、刚体插值的纯逻辑；离线检查 `tools/frame_rate_check.cpp`；ini `FrameRateCap` 读取与日志 | 完成（只离线） |
| 2 | 帧门小桩 + 两处 `mov ebx,edx`、等待到槽、6 个节奏守卫（Steam / 网络 / EOS / MapMgr / `+0x6C` / 随机数）、封装更新挪到步进前 + 鼠标滚轮只在 tick 帧取、插件接管 SyncInterval；签名审计 `tests/frame_rate_sig_audit.py` | 完成：`FrameRateCap≠0` 时生效 |
| 3 | 玩家镜头 + 玩家 / 载具根变换插值（§4.3.1–4.3.2）；插件镜头功能的断点 API；交换链翻转模型 + 撕裂 + 可等待对象（`docs/re/frame-pacing-re.md`） | 完成：`FrameRateCap≠0` 时生效；MSAA 开着时交换链保留 blt |
| 4 | 其余对象根变换插值（PR-e，§4.3.3）：敌人、NPC、载具（含空车）、他机玩家；乘员随车 D；骨骼相对姿态仍 60 Hz | 离线检查通过，未实机；`FrameRateCap≠0` 时生效 |
| 5 | 植被风、着色器时间、特效 | 未做 |
| 6 | 联机实测、性能（n = 0 帧的 Umbra / 栅栏成本） | 未做 |

开关只有 ini `FrameRateCap`（2026-11-24 起面向玩家；原先的开发开关 `FrameRateDev` 已删，守卫 `guards/src/frame_rate_off_guard.rs`）：
- `FrameRateCap=0`（发布默认）：什么都不装，游戏照原版运行。`1`（跟刷新率）改成默认要等 §7 清单做完、其他物体插值（PR-e）合入后单独开 PR。
- `FrameRateCap≠0`：先核对所有改写点（tick 计数两处、n 的存储、tick 等待是本插件的 TickWait、没有 EDF6VR），有一处不符就整个不装；
  都符合时装输入挪位（latency-3）、8 个守卫、鼠标 / 滚轮取、SyncInterval 钩子、Present 统计（翻转模型只在开发开关 `FrameRateFlip` 后），全部装上才装帧门；
  日志每 5 s 一行 `FRAMERATE`（ticks/s、frames/s、1% low）与一行 `PRESENT`（Present 调用数、`GetFrameStatistics` 的实际上屏帧数与刷新数）。

已知限制：只插值玩家镜头和玩家自己（及所乘载具）；其他角色、敌人、特效、植被仍按 tick 走（阶段 4、5），
高帧率下它们相对镜头是 60 Hz 的阶梯运动；§7 的人工项还没测。

## 6. 离线检查（阶段 1）

`cmake --build build --target frame_rate_check && build\frame_rate_check.exe`（已加入 `offline_checks` 与 ctest）：

- `FixCap`：0 关、-1 不限、1..60 当关、< -1 当关、> 1000 夹到 1000；`PresentPeriod` 向上取整，帧率永不超上限。
- 呈现槽：随机帧耗时下从不在槽前出帧、20 s 平均不超上限；廉价帧恰好在上限；长帧之后下一帧立即出、再下一帧隔一整个周期
  （不补发）；略晚的帧保持相位不漂移；QPC 64 位回绕。
- 整个循环在假时钟上 30 s：tick 只在出帧时数，实际步进数（经 `min(n, 3)` 之后）= 过去的 tick 数，模拟 59.94 Hz；对照：先数 tick
  再看槽、不出帧就丢掉的顺序会少步进（`LoopCountFirst`）；显示时间（步数 - 1 + 相位）单调不退，
  且一次前进不超过一个 tick 加一个槽。
- 渲染相位：步进帧为 1、边界上为 0、过了 tick 未数时夹到 1、QPC 回绕。
- 刚体插值：2000 个随机旋转（含镜像）的四元数往返；端点精确；1/4 处的偏航与位移；镜像保持镜像；跨 ±π 走短弧；瞬移、大转角、
  手性不同、缩放、NaN、相位越界一律拒绝；第 4 列取当前。
- 加载（§4.1.1，`LoadingLoop`）：61 / 144 / 1000 / 不限下 25 s 假时钟、5–15 s 为加载：加载期间没有 0-tick 帧、每帧都步进、
  10 s 出 595–601 帧（约一 tick 一帧）、没 tick 时等到边界；整段每个 tick 恰好步进一次；加载后 0-tick 帧恢复，头 100 ms 不超过
  上限的 1/10 + 2 帧（不补发）；计数 ≤ 0 不算加载。
- 输入顺序：20 万帧随机按键 / 随机 n：封装更新挪到步进前、只在 tick 帧跑时，步进看到 tick 采样到的每个按下恰好一次、UI 同样多；
  原版顺序在帧率高于 tick 率时步进漏键（对照）。

## 7. 实机验证清单（阶段 2 起，逐项 A/B，`FrameRateCap=0` 对照）

1. `FrameRateCap=0`：与原版逐项一致（日志无 FRAMERATE 行以外的变化）。
2. 帧门：日志统计每 5 s 的 tick 率（应 59.9 左右）与出帧率（应接近上限或显示器刷新率）；垂直同步开 / 关各一次；菜单、载入、
   任务、暂停、过场动画、结算页都要跑到。
3. 无加速：植被随风摆动的速度、UI / HUD 动画（选单展开、伤害数字、雷达扫描）、声音、菜单按住方向键的重复速度，与 60 帧对照一致；
   特别看 §4.2 列为「未核实」的界面：任务结算、大厅、房间（含定型句、房间设置）、开场、通知条，动画是否变快。
4. 输入：快按换弹 / 换枪 / 跳 / 翻滚 100 次不丢；鼠标同样移动量转过的角度与 60 帧一致（固定 DPI 下来回甩）；滚轮切换武器每格一次。
5. 联机：一人开、一人不开同房间打一关，敌人位置、伤害、任务进度一致；EDF6Coop 日志无异常。
6. 镜头插值（阶段 3）：快速转视角、奔跑、载具高速、地图开关、第一人称开关、敌控 / 炮塔镜头切换时无跳变、无黑闪；
   第三人称玩家角色（含手上和背上的武器）相对画面不抖；骑乘载具时载具、驾驶员、武器一起平滑；瞄具缩放进出无拖影；
   日志 `player root blended` 远多于 `as stepped`。
   - 驾驶有扳机武器模型的载具（`+0x638`，炮塔 / 机枪是独立模型的）高速移动时，武器与车身一起平滑，不落后一个 tick
     （§4.3.3 玩家载具）。
   - `FrameRateCap≠0` 时第一人称：日志 `FP installed: ... culling=1 pass=1` 与 `FRAMERATE ... camera interpolation=1` 同时出现；
     快速转身、平移时手臂和武器不被剔除闪掉（§4.3.2 调用点所有者）。
6a. 上屏（阶段 3）：日志 `FLIP swap chain ... flip discard, 2 buffers ... tearing 1, waitable 1`；窗口 / 无边框下上限高于刷新率时
   出帧率能超过刷新率（撕裂），上限不高于刷新率时无撕裂；全屏切换、改分辨率（重建交换链）后仍正常；开 MSAA 时日志说明保留
   blt 模型。
7. 性能：同场景帧时间分布（perfrun），n = 0 帧的成本；出帧率在中端机上实际能到多少。
8. 退出任务、返回主菜单、重开 20 次无卡死、无闪退。
9. 加载（§4.1.1）：开任务、联机等人进场时日志有 `FRAMERATE loading (count 1)` 和 `loaded after ...`，两行之间的 FRAMERATE 行
   0-tick 帧约 0%、`frames/s` 约 60；菜单、任务中 `% of the frames loading` 为 0（菜单里看 3D 模型时可以短暂非 0）；
   同一任务的加载时间与改动前对照不变长（期望变短）。
