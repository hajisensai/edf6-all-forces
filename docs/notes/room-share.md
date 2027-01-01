# 房间一键分享 / 一键加入

- 代码：`src/room_share.cpp` 是游戏侧，`src/room_share_logic.h` 是纯逻辑（测试 `tests/room_share_test.cpp`）。
- 入口只有两处，都在 `src/room_ui.cpp`：Frame 里的一行 `roomshare::RoomShareTick`，InstallRoomUi 里的 `InstallRoomShare`。复制和粘贴由整备调用 `CopyInviteDirect` / `PasteInviteDirect`（`src/armory.cpp`，按钮和快捷键同一条路），结果写在整备的提示条里。
- 用户原话见 `docs/feedback/feedback-1129-room-share.md`。

## 按键

- **Ctrl+Shift+C**（整备的房间页，同「复制邀请」按钮）：复制邀请。
  - 邀请包括房间码、Steam 链接、加入方法和所需房间协议，按 HUD 语言写。
  - 不在联机房间（Steam 会话里没有 lobby）时只提示，不复制。
- **Ctrl+Shift+V**（总部 / 房间画面）：从剪贴板加入。
  - 依次识别房间码、`steam://joinlobby/2291060/...` 链接、18 位 lobby 号。
  - 房间码的协议和本机不同就拒绝，并说明房间需要的协议。
  - 认出房间就交给游戏，不再另问。
- `+connect_lobby`（好友列表里点「加入游戏」启动游戏时 Steam 给的命令行）：本部画面第一次有输入、游戏在前台时加入，每次运行只看一次。

## 直连（EDF6Coop DirectNet）

- 直连挂在 Epic 大厅下面，单凭地址进不了房：房主只放行签名与大厅里公布的身份承诺相符的成员，加入者也只认房间所有者公布的身份（Coop `direct_net.cpp` / `eos_hooks.cpp`）。所以邀请仍以房间为入口，地址是进房后 Coop 的 AutoJoin **先拨**的地址。
- 复制：`EDF6Coop_DirectShareAddresses(char* out, uint32_t size)` 给出当前房间该分享的地址（空格分隔）。
  - 房主：大厅公布的地址（`PublicAddress`，或公网 IPv6 + UPnP WAN IPv4），加上局域网 IPv4 和监听端口（大厅里从不写局域网地址）。
  - 成员：房主在大厅公布的地址。
  - 房间没开直连、或 Coop 没有这个导出（旧版）时，邀请里就没有直连部分（日志一行）。
- 邀请多两行：直连码和明文地址。
  - 直连码 `AFD<房间协议>-XXXX-...`：Crockford base32。载荷是 lobby 账号（4 字节）加至多 4 个地址；每个地址是类型（1 IPv4 / 2 IPv6 / 3 主机名）、4 / 16 字节或长度加名字、2 字节端口。末尾 2 位是 10 bit 校验（协议 + 载荷）。
  - 单字符抄错能查出 99% 以上（测试逐位逐值验证）。
- 粘贴：`ParseInvite` 依次认直连码 → 房间码 → Steam 链接 → lobby 号。
  - 后三者同时收集文本里的裸 `IPv4:端口` / `[IPv6]:端口`（主机名只从直连码里取，不从自由文本猜）。
  - 只有地址、没有房间：`addressOnly`，提示粘贴完整邀请，不加入。
  - 其他协议的直连码：`otherProtocol`，本机拒绝。
- 加入：原版邀请处理（0x7C5DD0）接手后，把地址交给 `EDF6Coop_DirectJoinAddresses(const char*)`。
  - Coop 把它绑定到之后进入的第一个房间：先拨邀请的地址，再拨大厅公布的（合计最多 4 个），离开房间即忘，3 分钟没进房作废。
  - 接电话的是谁照样按房间所有者公布的身份验证；地址错了只是连不上，回落 EOS。
  - `AutoJoin=0` / `Mode=join` / 没开直连时 Coop 不收（日志写明）。Coop 没有这个导出时只记日志，照常经 Epic 加入。
- Coop 改动：`hajisensai/edf-coop-stable` 分支 `claude/fb1129-direct-share`。

## 原版结构（EDF.dll 0x678CCB46）

- Steam 会话 `*(EDF+0x20B2AC8)`：
  - `+0x1580` 是当前 Steam lobby 的 CSteamID，原版用 0x784D60 读取，房主建房时 0x742D24 处也这样读。
  - 游戏在 EOS 房间旁边另开一个 Steam lobby：房主建 EOS 房间前先建 Steam lobby（0x7435C0）；客人先进 Steam lobby（0x743740 → 0x785EF0 JoinLobby）。
- `steam_Invitation` 单例 `*(EDF+0x20B3758)`：
  - 构造函数 0x7C5640 注册 GameLobbyJoinRequested_t（回调 333），处理函数是 0x7C5DD0（来自 0x7C56B9 的 `lea rax,[rip+0x710]`）。
  - 0x7C5DD0 只用 rdx 指向的 `{lobby, friend}`，两个 ID 的格式都必须有效。
  - 已有邀请在处理时（`+8` 非 0），第二个会被丢掉。查到后 0x7C5F10 写 `+8=0`、`+9=1`、`+0x28=16`；脚本用 0x7C5D80 看到后关掉当前画面，0x7C5AA0 取走（`+0x28=0`），失败时 0x7C5B40 取消。
  - 之后由 Invitation::Search（0x709420）按这个 lobby 搜 EOS 房间并加入。
- EDF.dll 里没有 `connect_lobby` 字符串，原版不处理 Steam 的这个启动参数。

## 加入怎么走

- 插件把 `{lobby, 本机 SteamID}` 交给 0x7C5DD0，和 Steam 在游戏内交来的邀请一样。
- 没有确认框：按下就加入，提示是「正在加入房间 X…」。上一个邀请还在查（`+8`），或查到了脚本还没取走（`+9` 且 `+0x28` 非 0）时，不再发起，提示「正在处理上一个房间邀请，请稍候」；取走或取消后可以再粘贴。
- 之后的 EOS 搜索和加入都是原版的。`mod_room.cpp` JoinRoom 仍会检查房间协议、任务包和 EDF6Coop，旧版本或没装插件的成员照样进不来。
- 本机 SteamID 通过 steam_api64 的 flat API（`SteamUser023`）读取，和 EDF6Coop 的 identity.cpp 相同。

## 安装检查

`InstallRoomShare` 核对 0x784D60、0x742D24、0x7C5DD0 开头和 0x7C56B9 的字节。任何一处不符就记一行 `HOOK roomshare REFUSED`，两个按键和 `+connect_lobby` 都不起作用。

## 尚待实机确认

- 0x7C5DD0 从 UI 线程调用（Steam 平时在 RunCallbacks 里调它）以及在总部 / 离线 / 已在房间时的效果。
- Private / FriendsOnly 的 Steam lobby 能否凭 ID 加入。
- Steam「加入游戏」启动游戏时，`+connect_lobby` 是否出现在 EDF6.exe 的命令行里。
- 直连：房主复制的邀请里有局域网地址；成员粘贴后 Coop 日志出现「the invite's host addresses ... are dialled first」，并先连上邀请里的地址（同一局域网、房主没公布地址两种情况）。
