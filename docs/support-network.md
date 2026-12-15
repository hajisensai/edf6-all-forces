# Map support replication

`support_net.cpp` loads the versioned `EDF6CoopGetExtensionApi` export from an
already loaded `EDF6Coop.dll`. There is no second UDP socket and no game identity
fabrication. The transport's authenticated peer identity, room owner, roster and
generation are separate from the support message payload. Native create, register
and delete callbacks run only from the game-thread `SupportNetTick`.

The integration owner registers `support_net::Hooks` once through
`ConfigureSupportNet`; calls `ResetSupportNet` at mission reset; and calls
`SupportNetTick` every game frame, including while the map is closed. The entry
planner supplies the fixed catalog resource IDs, target, and every aircraft,
ground vehicle and real human's matrix. It may return pending while incremental
navigation runs. `deriveId` wraps `DeriveSupportSoldierNetId` with a live registered
host player anchor; it must not generate an ID from a player slot or raw address.
The same hooks provide `ReadMissionParticipants` and
`MissionParticipantGateReady`. The latter must be true only after the native
upper creation gate has installed; Coop independently requires its safe creation
call-site gate before exposing a usable support transport.

Online UI requests contain only a catalog ID and finite target. The host checks
the current room, requester membership, request watermark, rate and outstanding
deployment, then runs the environment/resource planner. All peers receive the
host's full plan as a begin message, at most 16 unit messages and prepare. Every
unit message is 176 explicitly serialized little-endian bytes. Peers validate the
whole plan before acknowledging; only the host can commit it. Each peer then calls
the same native create/register adapter with exactly the same canonical 32-byte
IDs. Host-only AI, steering, native seating and damage authority remain the native
adapter's responsibility. The plan's `role` names the parent vehicle unit by index
plus one; it never carries a pointer or resource path.

Request outcomes have their own authenticated request-number channel, independent
of actor transaction IDs. Accepted, active, refused, timeout, cancelled and
interrupted are bounded enum values; there are no peer-supplied UI strings. A
host refusal before any begin/spawn still returns a terminal outcome. The notice
hook updates only this machine's latest request, so remote work does not replace
the host's own request status. Duplicate replies, non-host replies, old epochs and
an older transaction's cancellation cannot finish a newer request. Host planning
and confirmation deadlines produce timeout replies; a real transport suspension
produces interrupted rather than leaving the UI waiting indefinitely.

Native side effects remain held until `SupportTransactionActive(token)` is true.
The host sets this only after every peer's successful spawn/register result; it
then sends a separate reliable activate message, retried until acknowledged.
Clients become active only on that authenticated message, never merely because
their own creation succeeded. This closes the cross-channel race where native
ride/follow events arrived before another peer knew their object IDs.

Any validation, send, create or later deployment failure cancels the entire
transaction. `ReportSupportFailure` also covers a real crew's boarding/ingress
failure after creation. Cancellation retries until all peers acknowledge; a
temporary full reliable queue cannot leave one peer's objects alive. Native object
deletion must run on every peer: registration itself does not replicate creation
or arbitrary plugin deletion. The adapter must retain ObjRef identities for
rollback and must not delete a newly allocated object at an old address.

Mission challenges are process-random and echoed by the authenticated host.
Monotonic per-process mission/host-era counters reject older handshakes. A change
in transport generation/readiness suspends new work and retains already created
actors and their ledger. It must not delete an occupied or delivered vehicle.
Only an explicit mission reset owns whole-ledger teardown. A changed peer mission
challenge also suspends an established actor set instead of silently replacing
it. Periodic challenge handshakes recover a temporarily failed welcome
enqueue. Old-epoch packets and committed/cancelled replays cannot recreate units.
Host terrain planning has a 120-second deadline; network prepare/commit phases
time out after 20 seconds. IDs use the native derivation with
monotonic ordinals in `[0x40000000,0x80000000)`; ordinals are never reset across
mission/roster changes and fail closed at exhaustion. Native hash space remains
the game's own finite identity space, not a mathematical collision guarantee.
Callback tokens are separate process-monotonic 64-bit identities and never reset
with the wire epoch; a late failure callback cannot cancel a new transaction that
reuses the same storage slot. Both dispatchers retain tokens as keys, not array indexes.

`EDF6AF_GetMissionParticipants` publishes an atomic frozen current-world PUID
set and local world epoch. It is sealed only after the native all-team visitor
finds every expected player Soldier (including dead players); split-screen PUIDs
are deduplicated only after that completeness check. The lifetime must also have
observed player creation begin, so preload cannot seal the previous world actors.
Every index must additionally match the exact `(object, weak-control)` identity
reported by the successful native creation wrappers in this epoch. An attempted
creation or a leftover object at an old address is insufficient. The Coop wrapper
notifies `EDF6AF_MissionPlayerCreated`; AF's upper wrapper uses
`NoteSupportMissionPlayerCreated`. `MissionParticipantCreationsMatch` checks the
final complete all-team enumeration against these records.
A new lobby user is not a
world player. Coop validates and routes only this frozen subset, so a lobby-only
join or leave does not change the support generation or ACK quorum. A genuine
participant link/identity/host failure still suspends new requests and retains
existing actors until explicit mission reset; it does not erase occupied hulls.

Admission is checked before native player allocation. Coop guards the verified
null-safe call at `1DC525`; AF guards the `22B626` call to the upper weak-result
constructor. Both call the same `SupportMissionPlayerAllowed` policy: before
sealing, ordinary initial player creation proceeds; after sealing, the dynamic
User roster resolves only the requested mission index's PUID, which must be in
the frozen actual-world set. On a sealed machine, a new lobby member's actor is
refused for this mission, while existing players may respawn. Neither `591130` nor `5A3F90` is
globally made to return null, since another original caller dereferences that
result. A fresh joiner's own first world is not sealed yet; these local guards
alone do not prove that the joiner cannot load the host's already running world.
That requires a verified upper mission-entry rule or trusted host world policy
before entry. No mid-world actor/seat catchup is claimed or substituted with
invisible local-only actors.

`EDF6AF_GetMissionAdmissionState` exposes lifecycle independently of extension
readiness. It directly reads the verified `Network_SetLocation` state, available
in menus before dispatcher preload: MENU_LOBBY(2)/MENU_ROOM(3) mean Lobby,
GAME_LOADING(5) means Loading, GAME_PLAYING(4) becomes Sealed only after matching
created actors. Unreadable/boot state is Unknown. Actual Root `MAINSCRIPT.AS`
sets MENU_ROOM only after Mission returns, FreeGroup(Scene) and Network_Session_End.
The helper checks both native setter signatures and reads the aligned state only
while its lock is clear, without modifying the game. Missing actors or a false
readiness bit are never interpreted as a lobby. Consumers keep fresh joiners
waiting when this lifecycle state is unknown or unverified.

The host-internal `SubmitPreparedSupportPlan` handles existing mission vehicles
through the same protocol. It accepts reserved catalog 1023 and exactly one
`kExistingVehicle` unit carrying an already registered canonical ID. Adapters
resolve this identity locally and never create or destroy that existing vehicle;
only the attached new human units are spawned/rolled back. Clients cannot request
this reserved catalog. An active migration for the same vehicle is deduplicated.
To replace a dead/failed crew, report failure for its previous transaction first;
the cancelled record permits a fresh transaction with new derived human IDs.

Host-prepared dynamic drone children use a separate explicit admission intent,
reserved catalog 16, and exactly one canonical submarine/carrier drone resource.
Their plan retains the registered parent identity, carrier slot, requester and
team. All peers must announce `kDetailPvpSupport` (1), `kDetailDynamicDrones` (2)
and `kDetailTransactionGenerations` (4) in the authenticated hello/welcome detail
word before admission. A PvP-only or dynamic-only older build cannot receive
these children. The host validates the native reservation before allocating a
transaction, then uses the same prepare, create and activation barriers as root
support. A pending child serializes its own parent/slot without occupying the
ordinary map or rescue request channels.

The protocol v2 limits are 1024 remote peers, 16 units per deployment, and 128
live transaction storage slots. In a room where every peer announces
`kDetailTransactionGenerations`, the 32-bit wire transaction is an epoch-unique,
monotonically increasing identity; `(id - 1) % 128` selects its bounded storage
slot. Allocation skips busy slots, so a long-lived root cannot strand free
capacity. Only a cancelled transaction whose destruction has been acknowledged
by every current peer releases its slot. Generation-capable peers acknowledge
processing the host's CANCEL with `RESULT !ok` carrying the reserved
`kCancelAckIndex` (15). A guest-local failure RESULT, including its periodic
retries, carries an ordinary RequestStatus and cannot satisfy that barrier. A
missing cancellation or explicit ACK retains that reservation while reliable
cancellation retries continue, even if enqueue fails without changing the session
generation. Ordinary support,
rescue, mission crew and dynamic children share this live capacity; repeated
cancelled drones no longer exhaust a whole mission's support budget.

Each client retains the latest identity of every slot after cancellation. An
older BEGIN, unit, prepare, commit, activate, result or ACK cannot reopen that
identity or affect its replacement. A client accepts a newer identity only on an
authenticated host BEGIN/cancel after processing its previous cancellation. Wire
identities, process-monotonic callback tokens and native object ordinals remain
separate, and each fails closed at exhaustion rather than wrapping. Generation
capability is rechecked before prepare/create, including ordinary and rescue
transactions whose wire identity exceeds 128.

An older peer's v2 decoder bounds transaction IDs to 128. With any such peer,
ordinary support keeps the original 128-per-epoch tombstone budget and never
emits a higher ID; dynamic children are refused at admission. An old peer's
unmarked cancellation response can settle the legacy retry loop but never permits
slot reuse, even after a capability refresh. The wire layout/version remains v2, and this detail
bit negotiates transaction storage only; it does not advertise an independent
PvP command/state protocol. Ordinary player requests remain two seconds apart;
one ordinary deployment plans/commits at a time, alongside supported per-requester
rescue and per-parent/slot child channels. Existing live support may remain active
while another request deploys.

## Validation and limits

`support_protocol_test` uses the production serializer/state machine for three
independent peers and tests matching IDs, 16-unit requests, unauthorized senders,
replay, stale mission handshakes, incomplete plans, missing resources, incremental
planning, native partial failure, queue failures, cancellation retransmission and
existing-vehicle migration. Its production three-peer codec fixture also covers
384 sequential child cancellations, 128 concurrent live transactions, cancellation
and ACK loss, local failure retransmission while host CANCEL enqueue fails in the
same session generation, repeated same-slot reuse with 127 other roots alive, stale messages
at each barrier, old host/guest callbacks, pre-BEGIN cancellation, generation
capability withdrawal and legacy decoder limits. `support_net_runtime_test` executes the production
dynamic-ABI bridge against a local recording provider, including generation races
and teardown. The main DLL is compiled with MSVC `/W4 /WX`.

The companion transport additionally tests real localhost UDP reliability and
ordering. Its readiness requires every frozen current-world participant to match
authenticated direct peers with the `af-support/2` profile. Lobby-only users are
excluded. Virtual rejoin and participants whose identity/profile cannot be
verified remain unavailable rather than spawning local-only support. No game process, game installation writes,
injection, real-game physics, native movement convergence or two-machine gameplay
test was performed for this implementation. Native ID creation/registration and
crew/entry adapters have their own private-image tests; these do not establish a
live multiplayer acceptance result.

## 离线多端测试总线

`tests/netbus_fixture.h` 把 N 台机器（1 房主 + N-1 客人）放进一个进程：每台跑生产的通道栈
`plugin_net_logic.h Stack`（Registry / Peers / RoomWatch，`plugin_net.cpp` 现在只是它的单例外壳），
下面是一个按 EDF6Coop 扩展传输语义建模的进程内总线（依据 `D:/APP/edf6_directnet` 的
`docs/extension-transport.md`、`coop_extension_api.h`，以及本仓库 `support_net.cpp RunSupportNetTick`）：

- 扩展消息只走房主链路：房主 ↔ 客人直达，客人 → 客人由房主中继（两跳，计入发送者和房主两份上行）。
- 可靠消息（`send`）按发送者有序到达，除非发出时的 generation 已结束。
- 状态消息（`sendState`）按（发送者，key）带序号：比已排队或已取的旧就丢，新的原地覆盖未读的那条；
  可配置丢包（`Config::stateLoss`）和抖动乱序（`Config::stateJitterMs`）。
- generation：房间任何变化（成员、就绪）结束当前 generation，清空所有排队和在途消息，
  `transportFrames` 帧后传输再就绪。`Config::scope` 决定故障范围：`room`（现在的 EDF6Coop：一个会话一个
  generation）或 `link`（EDF6Coop 正在做的按成员就绪：只断一个客人的链路，epoch 保留）。
- 收件箱上限 `inboxCap`（EDF6Coop 4096，超了会话失效 = 一次 generation 故障），每帧最多取
  `perFrameCap`（`support_net.cpp kMostMessages`）。
- 每台机器的一帧照 `RunSupportNetTick`：没就绪 → 挂起（通道收到房间消失）；generation 变了 → 本帧挂起；
  否则（重新）开始、告知上下文、收消息、跑本机世界、再告知上下文。支援握手只取其结果（`Session` 自己由
  `support_protocol_test` 覆盖）：开始后 `handshakeFrames` 帧 Ready，epoch 是房主本次开始新选的，全员 Ready
  后 `peersReady`（各通道的 `joined`）。
- 任务中途有成员离开 / 加入 = 房间形状变了：所有在跑的机器拒绝恢复，等下一局（`Start` 的
  "the room's machines changed"）。

`tests/netbus_test.cpp` 在总线上跑生产通道：注册行、编解码和接收逻辑都是生产代码（`sub_support::Protocol`、
`carrier_drone_net::Protocol`、`qmark_net::Link`、`airdrop_net` Hear / Take / GuestGivesUp、
`arrival_net` EncodeSink / DecodeSink、`jetlever::Book`）；测试只写 .cpp 里夹在它们和游戏对象之间的几行胶水
（标了 glue：找哪个对象、谁在跑它）。为此抽出的生产接缝：`airdrop_protocol.h` 的 `EncodeRelease` / `Hear` /
`GuestGivesUp`、`support_arrival_logic.h` 的 `arrival_net`、`qmark_protocol.h` 的 `Link`（房间、发送节奏、
收件校验）、`jet_lever_protocol.h` 的 `Book`（槽位、节奏、就绪、加入时重发），`airdrop.cpp` /
`support_arrival.cpp` / `qmark.cpp` / `jet_lever_net.cpp` 改为调它们。总线每台机器每帧的通道更新次数与
`RunSupportNetTick` 一致：房间变了才在收包前更新一次，帧末必更新一次（`netbus_bus` 校验稳定房间每帧一次）。

### 一条命令

```
ctest --test-dir build -R ^netbus_ --output-on-failure
```

（先 `cmake --build build --target netbus_test`。）五个用例：`netbus_bus`（总线模型自检：中继、顺序、
latest-wins、收件箱溢出、成员离开、单链路故障）、`netbus_fault`（a：房间 generation 在各通道消息在途时
结束）、`netbus_late`（b：一个成员的支援握手比别人晚 6 秒，房间已经在玩）、`netbus_loss`（c：一半状态
消息丢失、其余乱序）、`netbus_baseline`（4 人房带宽基线，打印）、`netbus_list`（打印已知不收敛名单和
尚未接上总线的通道）。`netbus_test link` 跑单链路故障（`Scope::link`）并打印结果，不判红绿：那种传输还没做。

### 已知不收敛

`netbus_test.cpp kKnownRed` 是复制层改造的工作清单：名单里的（通道，场景）必须仍然不收敛（修好了测试会红，
提醒从名单删掉），名单外的必须收敛。当前名单与尚未接上总线的通道见下表（`netbus_test list` 打印同一份）。

已接上总线的 6 个通道（`fault` / `late` / `loss` 三个场景；`link` 只打印）：

| 通道 | fault (a) | late (b) | loss (c) | link（打印） | 不收敛原因 |
|---|---|---|---|---|---|
| submarine drones | 绿 | 绿 | 绿 | 红 | link：协议在上下文丢失时退役 epoch，保留 epoch 的单链路恢复对不上（对接按成员就绪时要处理） |
| carrier drones | **红** | 绿 | 绿 | 红 | 客人的出击请求随 generation 丢失后不重发（设计上不重试：结果不明的请求不能执行两次），玩家按键无效 |
| airdrop | **红** | **红** | 绿 | 红 | 房主唯一一条放箱消息丢失 / 发在晚加入者握手之前且无 `joined` 补发：客人 270 秒后在自己位置放箱 |
| arrival | **红** | **红** | 绿 | 红 | 房主唯一一条沉没消息丢失 / 发在晚加入者握手之前且无 `joined` 补发：客人永远看不到下沉 |
| qmark | 绿 | 绿 | 绿 | 绿 | |
| jet lever | 绿 | 绿 | 绿 | 绿 | |

尚未接上总线的 20 个通道（`kNotOnBus`，各自的游戏接缝还没抽）：command（mapcmd）、pvp、enemy control、
gravity、floatgun、ultimate、blackhole、barrage（一次性事件，`barrage.cpp:808` 发送失败只记日志）、
player vehicle、support points、aura、vehicler logistics、runeblade、runeblade melee（事件）、
zw ring gun（事件，`zw_ringgun.cpp:176`）、terrain destruct（另有 `terrain_destruct_net_test`）、building、
combined arms、disc、fortress AA。

### 4 人房带宽基线

`netbus_test baseline`：1 房主 + 3 客人，帧 16 ms，单程延迟 40 ms，总线上的全部通道持续活动 60 秒
（潜艇 2 艘、每人一个 Q 标记、房主的 NPC 战机油门持续变化），每台机器每秒包数 / 字节数。
只覆盖已接上总线的通道；合包改造前后用同一条命令对比。（2026-12-15 总线改为每帧一次通道更新后重测，数字不变：
各通道按时间节奏发送，不随更新次数变。）

| machine | channel | sent pkt/s | sent B/s | relayed pkt/s | relayed B/s | received pkt/s | received B/s |
|---|---|---:|---:|---:|---:|---:|---:|
| host 0 | submarine drones | 26.8 | 7504 | 0.0 | 0 | 0.0 | 0 |
| host 0 | qmark | 3.0 | 384 | 6.0 | 768 | 3.0 | 384 |
| host 0 | jet lever | 21.9 | 961 | 0.0 | 0 | 0.0 | 0 |
| host 0 | **total** | 51.6 | 8849 | 6.0 | 768 | 3.0 | 384 |
| guest 1 | submarine drones | 0.0 | 0 | 0.0 | 0 | 8.9 | 2497 |
| guest 1 | qmark | 3.0 | 384 | 0.0 | 0 | 3.0 | 384 |
| guest 1 | jet lever | 0.0 | 0 | 0.0 | 0 | 7.3 | 321 |
| guest 1 | **total** | 3.0 | 384 | 0.0 | 0 | 19.2 | 3202 |
| guest 2 | submarine drones | 0.0 | 0 | 0.0 | 0 | 8.9 | 2497 |
| guest 2 | qmark | 3.0 | 384 | 0.0 | 0 | 3.0 | 384 |
| guest 2 | jet lever | 0.0 | 0 | 0.0 | 0 | 7.3 | 321 |
| guest 2 | **total** | 3.0 | 384 | 0.0 | 0 | 19.2 | 3202 |
| guest 3 | submarine drones | 0.0 | 0 | 0.0 | 0 | 8.9 | 2497 |
| guest 3 | qmark | 3.0 | 384 | 0.0 | 0 | 3.0 | 384 |
| guest 3 | jet lever | 0.0 | 0 | 0.0 | 0 | 7.3 | 321 |
| guest 3 | **total** | 3.0 | 384 | 0.0 | 0 | 19.2 | 3202 |

读法：qmark 每台每秒给每个对端发 1 条（客人的 3 条里 2 条经房主中继，房主的 relayed 列即中继量）；sent 按收件人计（房主广播给 3 个客人记 3 条）：潜艇和战机油门是房主的 state，房主发的 26.8 / 21.9 条平分到 3 个客人。房主上行 = sent + relayed（约 9.6 KB/s）。2026-12-15 记录。

## 玩家提示

扩展通道起不来时，HUD 在模块提示下方显示原因和缺的是哪一边（`support_net_notice.h`，`hud.cpp NetBanner`）。
同一原因持续 4 秒后显示（EDF6Coop 自己的抖动在 2–3 秒内：房间租约 2 秒、链路 3 秒），显示 10 秒，原因不变则每
60 秒再显示一次；通道就绪、离线或插件关闭时不显示。

| 原因 | 触发 | 文案 |
|---|---|---|
| noCoop | 本机没加载 `EDF6Coop.dll` | 联机功能不可用：本机没有加载 EDF6Coop（每位成员都要安装 EDF6Coop 2.10.0 或更新版本） |
| oldCoop | EDF6Coop 没有可用的 af-support 扩展（旧版或准入关闭） | 联机功能不可用：本机的 EDF6Coop 过旧或扩展通道未开启（需要 EDF6Coop 2.10.0 或更新版本） |
| gate | EDF6Coop 本局准入未就绪 | 联机通道等待中：本机的 EDF6Coop 尚未准入本局任务 |
| room（房主） | 扩展房间未就绪（直连、成员标记或世界封存） | 联机通道未就绪：请房主开启 EDF6Coop 直连，并等所有成员加载完成 |
| room（客人） | 同上 | 联机通道未就绪：正在等房主的 EDF6Coop 直连与全员同步（房主需开启直连） |
| rejected | 快照读不通（成员列表 / 房主身份） | 联机通道异常：成员列表或房主身份对不上，本局联机功能不可用 |
| reshaped | 任务中途有成员离开或加入 | 有成员中途离开或加入：本局联机功能已停用，下一局自动恢复 |

