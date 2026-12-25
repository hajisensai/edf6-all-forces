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
- 细节见 `docs/notes/room-share.md`。

## 2026-11-29 追加：要支持直连

### 维护者原话

> 房间一键分享加入 要支持直连啊

### 设计决定

- EDF6Coop 的直连（DirectNet）挂在 Epic 大厅下面：房主只放行签名与大厅里公布的身份承诺相符的成员，加入者也只认房间所有者公布的身份。所以单凭 IP 进不了房，邀请仍以房间（Steam lobby → 原版邀请 → EOS 房间）为入口，直连地址是进房后 AutoJoin **先拨**的地址。
- 地址取 Coop 已知的：大厅公布的直连地址（`PublicAddress` 或公网 IPv6 + UPnP WAN IPv4）；房主本人复制时再加局域网 IPv4 和监听端口（大厅里从不写）。不查外部服务。新导出 `EDF6Coop_DirectShareAddresses`。
- 邀请多两行：直连码 `AFD<房间协议>-...`（lobby + 至多 4 个地址 + 10 位校验，抄错 99% 以上能发现）和明文地址。
- 粘贴时依次识别：直连码 → 房间码 → Steam 链接 → lobby 号；后三者同时收集文本里的裸 `IPv4:端口` / `[IPv6]:端口`。只有地址没有房间时提示「直连也要先进房间」，不加入。协议不同的直连码同样在本机拒绝；进房仍走 JoinRoom 的检查。
- 确认加入、原版邀请处理接手后，把地址交给 `EDF6Coop_DirectJoinAddresses`：只绑定之后进入的第一个房间，离开即忘，3 分钟没进房作废；`AutoJoin=0` / `Mode=join` 时 Coop 不收。
- Coop 改动在 `hajisensai/edf-coop-stable` 分支 `claude/fb1129-direct-share`。
