# X-Morph 运兵车放兵

拍板台条目 `pr444-b5a9889a`：运兵车到达后放出一支 NPC 步兵小队，这支小队能在 M 地图指挥，联机时客机看到的小队与房主一致。

## 做法

- **触发**：游戏原版的空投箱造出载具时会调用 0x5E8FDC 处的 CreateObject，插件把这次调用改到了 `airdrop.cpp` 的 `VehicleStep`（见 [airdrop-vehicle-re.md](../re/airdrop-vehicle-re.md)）。
  - 原版呼叫武器和插件自己的运输机空投都走这条路。
  - 造出来的 SGO 文件名为 `EDF6VC_XM_MEDIUM_APC.SGO` 时，`apc_troops.cpp` 记下这辆车。判断由 `apc_troops_logic.h` 的 `IsApcSgo` 完成：只比文件名，不分大小写。
  - 只有房间的权威机记录：单机是本机，联机是房主。
- **放兵时机**：造车之后的下一帧放兵。同一帧里空投箱还要接着设置队伍、发请求者事件，联机时还要登记网络 ID。
  - 每辆车只放一次，放完或被拒绝都从等待表里去掉。
  - 开新任务时清空等待表（`ResetAirdrops` → `ResetApcTroops`）。
- **小队内容**：4 名 X-Morph 步兵（`SupportWeapon::xmInfantry`），第 1 名是队长。
  - 用的是支援呼叫「步兵小队」的 catalog（`SupportAirCallCount()`），计划结构与玩家呼叫的小队相同：全部是独立步兵，每 4 人里第 1 人是队长。
  - 走同一套 `Validate` / `SpawnDeployment` / `SupportDispatchTick` 步兵分支：先走到 target，然后原地警戒。
  - 因为它就是普通的支援小队，`npcai.cpp SquadCommandUnits` 会把它列进 M 地图的小队列表。客机下的指令经 command_net 交给房主执行，和玩家呼叫的小队一样。
- **站位**（`apc_troops::ExitAt`）：
  - 首选车尾后方 7.45 m 处（车身半长 5.45 m 加 2 m），4 人横排，间距 1.5 m，面朝车尾外侧，向外走 6 m。
  - 每个人的落脚点用 `groundsnap::Find` 贴地，且与车体原点的高差不超过 2 m。
  - 车尾没有可站的地面时依次试左侧、右侧。三处都不行就记一行日志，这辆车不放兵。
- **资源缺失**：X-Morph 模型包没装（`SupportKindInstalled(xmInfantry)` 为假）或支援士兵没就绪时，记一行 `APCTROOPS` 日志，不放兵，也不改用别的兵种。
- **归属**：箱子的请求者（2026-11-30 起）。
  - 原版集装箱更新函数 `0x5E8C00` 开头 `mov rdi,rcx`，到 `0x5E8FDC` 调 `CreateObject` 时 rdi 仍是箱子。改道的 stub 是
    `mov rcx,rdi; jmp VehicleStep`（尾跳，无栈帧），`VehicleStep(box, matrix, sgo, param)` 自己从 `EDF+0x20B2958` 取对象管理器。
  - 箱子 `+0xB70 / +0xB78` 是请求者的 weak_ptr（原版在 `0x5E90E5` / `0x5E9239` lock 它），`ContainerRequester` 核对箱子虚表后读出。
  - 联机时 `ApcTroopsVehicleMade` 当场把它换成玩家的规范引用（`PlayerRequesterOf`，要求引用此刻存在）写进等待项，
    下一帧 `Release` 填进计划的 `requester`；`PvpRefreshSupportOwner` 据此给小队请求者的阵营（`tests/pvp_inherit_support_test.cpp`）。
  - 单机不填（单机只有一方，与其它离线计划一样 team 0）。联机时箱子没有请求者（脚本投放）、请求者已不在或不是玩家：
    记一行 `APCTROOPS` 日志，请求者为空，PvP 下 `PvpRefreshSupportOwner` 拒绝、不放兵，合作模式照常放。
  - 插件自己的 `AirdropBegin` 配置箱子时本来就不带请求者（`docs/re/airdrop-vehicle-re.md`），它投的不是这辆 X-Morph 运兵车。

## 联机

- 房主建好计划后经 `SubmitPreparedSupportPlan` 提交（`support_protocol.cpp`）。
  - 新增 `PreparedKind::troops`。
  - 准入条件（`ValidPreparedTroopPlan`）：只含独立的支援步兵；catalog 是普通呼叫的（不是 mission crew，也不是 drone）；请求者为空或是规范 ID；本机 `validate` 钩子通过。
  - 地图通道上已有一单在进行时，它排在 `Phase::queued` 里等，不丢弃。
- 跳过规划器，直接走 BEGIN / UNIT / PREPARE。每个客机用同样的 validate / spawn 钩子造出同一个小队，网络 ID 由房主派生。
- 客机只看房主同步过来的小队，自己的运兵车副本不触发放兵。
- **协议**：线上消息和客机侧的处理都没变，客机收到的是一份普通的步兵小队计划，旧客机也会同样校验并生成。新增的只有房主侧的准入，所以不升 `kAllForcesRoomProtocol`。

## 测试

- `tests/apc_troops_logic_test.cpp`：文件名匹配，三个下车位置的站位、朝向、目标点。
- `tests/apc_troops_owner_test.cpp`（带桩编入 `src/apc_troops.cpp`）：联机时箱子请求者是活着的玩家 → 计划带上他的引用；
  单机、无请求者、请求者已不在、请求者不是玩家 → 空；引用在造车当帧取下，下一帧玩家死了也不变；不是运兵车不放兵。
- `tests/support_protocol_test.cpp` 的 `PreparedTroops`：
  - 房主提交后每台机器都生成同一个小队；客机不能提交。
  - 骑乘单位、已有载具、保留 catalog、空小队、本机 validate 拒绝的计划，都提交不了。
  - 前一单还在规划时，小队排在它后面，之后照常生成。

## 实机待验

- 单机呼叫运兵车：箱子落地造车后，车尾出现 4 名 X-Morph 步兵，走出几米后警戒，M 地图里能看到并指挥他们。
- 联机：房主或客机呼叫运兵车，各台机器上都有这支小队，位置和动作一致，客机能在 M 地图指挥。
- 客机自己呼叫的原版空投箱，在房主机上是否也会经过 `VehicleStep` 造车（决定客机呼叫的运兵车能不能放兵），需要看 `APCTROOPS` 日志确认。
- PvP：双方各呼叫一辆运兵车，下车的小队在各自请求者一方（房主机 `APCTROOPS ... let off`，没有「no live player here」）；
  客机呼叫时房主机上箱子的 `+0xB70` 是否就是客机玩家的对象（`PlayerRequesterOf` 能认出），看同一行日志确认。
