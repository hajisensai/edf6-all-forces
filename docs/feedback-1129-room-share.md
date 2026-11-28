# 2026-11-29 反馈：房间一键分享 / 一键加入

## 维护者原话

> 方案支持一键分享 / 房间支持一键分享加入

（同一条消息里还贴了一段 QQ 群关于 NPC 载具选目标的讨论，那部分归别的任务；本文件只记房间分享 / 加入。）

## 设计决定

- 房间画面按 **Ctrl+Shift+C**：把本房间的邀请写进剪贴板，任何成员都能复制。邀请包括房间码 `AF<房间协议>-XXXX-XXXX`、`steam://joinlobby/2291060/<lobby>/<分享者>` 链接、加入方法和所需版本。
- 总部 / 房间画面按 **Ctrl+Shift+V**：读剪贴板里的房间码、链接或裸 lobby 号，弹游戏原生对话框，确认后加入。
- Steam 好友列表「加入游戏」：
  - 游戏开着时，Steam 发 GameLobbyJoinRequested，原版已处理。
  - 游戏没开时，Steam 带 `+connect_lobby <lobby>` 启动，原版不认（EDF.dll 没有这个字符串）。插件在第一次进总部画面时接上。
- 所有入口都交给原版的邀请处理（0x7C5DD0），和在 Steam 里接受邀请走同一条路。所以 `mod_room.cpp` JoinRoom 对协议、任务包和 EDF6Coop 的拒绝照常生效。房间码里带房间协议，协议不同时在本机就拒绝，并提示房主的版本。
- EDF6Coop 不需要改：它没有处理 Steam 邀请、`+connect_lobby` 或剪贴板。
- 细节见 `docs/room-share.md`。
