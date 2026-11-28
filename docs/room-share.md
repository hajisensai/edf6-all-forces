# 房间一键分享 / 一键加入

- 代码：`src/room_share.cpp` 是游戏侧，`src/room_share_logic.h` 是纯逻辑（测试 `tests/room_share_test.cpp`）。
- 入口只有两处，都在 `src/room_ui.cpp`：Frame 里的一行 `roomshare::RoomShareTick`，InstallRoomUi 里的 `InstallRoomShare`。所以只在 `RoomLoadout=1` 时可用。
- 用户原话见 `docs/feedback-1129-room-share.md`。

## 按键

- **Ctrl+Shift+C**（房间画面）：复制邀请。
  - 邀请包括房间码、Steam 链接、加入方法和所需房间协议，按 HUD 语言写。
  - 不在联机房间（Steam 会话里没有 lobby）时只弹提示，不复制。
- **Ctrl+Shift+V**（总部 / 房间画面）：从剪贴板加入。
  - 依次识别房间码、`steam://joinlobby/2291060/...` 链接、18 位 lobby 号。
  - 房间码的协议和本机不同就拒绝，并说明房间需要的协议。
  - 确认后交给游戏。
- 生效条件：画面可输入、整备 / 对战菜单都没开、游戏在前台。按住不放只算一次。

## 原版结构（EDF.dll 0x678CCB46）

- Steam 会话 `*(EDF+0x20B2AC8)`：
  - `+0x1580` 是当前 Steam lobby 的 CSteamID，原版用 0x784D60 读取，房主建房时 0x742D24 处也这样读。
  - 游戏在 EOS 房间旁边另开一个 Steam lobby：房主建 EOS 房间前先建 Steam lobby（0x7435C0）；客人先进 Steam lobby（0x743740 → 0x785EF0 JoinLobby）。
- `steam_Invitation` 单例 `*(EDF+0x20B3758)`：
  - 构造函数 0x7C5640 注册 GameLobbyJoinRequested_t（回调 333），处理函数是 0x7C5DD0（来自 0x7C56B9 的 `lea rax,[rip+0x710]`）。
  - 0x7C5DD0 只用 rdx 指向的 `{lobby, friend}`，两个 ID 的格式都必须有效。
  - 已有邀请在处理时（`+8` 非 0），第二个会被丢掉。
  - 之后由 Invitation::Search（0x709420）按这个 lobby 搜 EOS 房间并加入。
- EDF.dll 里没有 `connect_lobby` 字符串，原版不处理 Steam 的这个启动参数。

## 加入怎么走

- 插件把 `{lobby, 本机 SteamID}` 交给 0x7C5DD0，和 Steam 在游戏内交来的邀请一样。
- 之后的 EOS 搜索和加入都是原版的。`mod_room.cpp` JoinRoom 仍会检查房间协议、任务包和 EDF6Coop，旧版本或没装插件的成员照样进不来。
- 本机 SteamID 通过 steam_api64 的 flat API（`SteamUser023`）读取，和 EDF6Coop 的 identity.cpp 相同。

## 安装检查

`InstallRoomShare` 核对 0x784D60、0x742D24、0x7C5DD0 开头和 0x7C56B9 的字节。任何一处不符就记一行 `HOOK roomshare REFUSED`，两个按键和 `+connect_lobby` 都不起作用。

## 尚待实机确认

- 0x7C5DD0 从 UI 线程调用（Steam 平时在 RunCallbacks 里调它）以及在总部 / 离线 / 已在房间时的效果。
- Private / FriendsOnly 的 Steam lobby 能否凭 ID 加入。
- Steam「加入游戏」启动游戏时，`+connect_lobby` 是否出现在 EDF6.exe 的命令行里。
