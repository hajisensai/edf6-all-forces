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
team. Every member of the room runs this build (`mod_room.h kAllForcesRoomProtocol`:
an older or newer build neither finds nor joins the room), so nothing is announced
per feature: the `kDetail*` hello/welcome bits and each fallback for a peer without
one were removed on 2026-12-15. The host validates the native reservation before allocating a
transaction, then uses the same prepare, create and activation barriers as root
support. A pending child serializes its own parent/slot without occupying the
ordinary map or rescue request channels.

The support protocol (wire version `support_protocol.h kVersion` 4, transport profile
`af-support/3`) limits are 1024 remote peers, 16 units per deployment, and 128
live transaction storage slots. The 32-bit wire transaction is an epoch-unique,
monotonically increasing identity; `(id - 1) % 128` selects its bounded storage
slot. Allocation skips busy slots, so a long-lived root cannot strand free
capacity. Only a cancelled transaction whose destruction has been acknowledged
by every current peer releases its slot. Peers acknowledge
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
separate, and each fails closed at exhaustion rather than wrapping.

Ordinary player requests remain two seconds apart;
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
at each barrier, old host/guest callbacks and pre-BEGIN cancellation. `support_net_runtime_test` executes the production
dynamic-ABI bridge against a local recording provider, including generation races
and teardown. The main DLL is compiled with MSVC `/W4 /WX`.

The companion transport additionally tests real localhost UDP reliability and
ordering. Its readiness requires every frozen current-world participant to match
authenticated direct peers with the `af-support/3` profile (`EDF6AF_SUPPORT_PROTOCOL_VERSION`). Lobby-only users are
excluded. Virtual rejoin and participants whose identity/profile cannot be
verified remain unavailable rather than spawning local-only support. No game process, game installation writes,
injection, real-game physics, native movement convergence or two-machine gameplay
test was performed for this implementation. Native ID creation/registration and
crew/entry adapters have their own private-image tests; these do not establish a
live multiplayer acceptance result.

## 扩展传输 ABI 3（EDF6Coop 2.11.0）

`support_net.cpp` 只认 EDF6Coop 扩展 ABI 3（`coop_extension_api.h`，抄自 edf-coop-stable `edf-coop-stable:src/extension_api.h`；
对接说明是那边的 `edf-coop-stable:docs/extension-abi-v3.md`，协议是 `edf-coop-stable:docs/extension-transport.md`）。没有 ABI 3 的成员由房间本身
拒绝（`mod_room.cpp CoopDependencyProblem`，房间协议 56、要求 EDF6Coop 2.11.0），不写退回分支。

- **按 peer**：`room()` 给 `rosterVersion`，`peer(rosterVersion, i)` 给每个成员各自的 `generation` 与状态。roster
  变了（成员、房主、世界）才算房间变了：挂起，再按同一批机器恢复（房主换新 epoch）或等下一局。单个 peer 的
  generation 变了（DOWN / 重连）只是那个 peer 的事（`RefreshPeers`）：丢掉给它排队的消息，`Session::LinkDown`
  （房主：只要那个客人重新 hello；客人：房主链路断了就保留 epoch、立刻重新 hello），epoch 不变、其他成员和各
  通道都不受影响；链路重新 READY 时 `Session::LinkUp` 让客人下一帧就 hello。同一次读里 READY(G1) 直接变成
  READY(G2)（Coop 重连快过一帧）按「先断后通」处理，两步都走（`support_net_logic.h RefreshPeer`，生产与测试台共用）。
- **房主的支援门槛是全房的**：房主 `Session::Ready()` 要求每个客人的握手都在（`challenges_` 全非零），客人链路
  断开时 `LinkDown` 还会 `Retain()`：取消全房尚未 spawn 的支援事务（已造出的保留）。所以**任一客人掉线期间，
  全房都不能呼叫支援**，它重新 hello 后恢复。这是有意保留的门槛：支援事务要每台机器都造出同一批对象并回执，
  缺一个成员的事务无法完成；放开它就得给掉线成员补造，属于复制层的后续工作。各插件通道不受这个门槛影响
  （它们按 peer 的会话号 `left` / `joined`）。
- **每 peer 会话号**：`peerSessions[p] = support_net_logic::PeerSession(link, 握手)`（generation、握手、续期次数
  混合），交给通道栈 `plugin_net_logic.h Peers`：会话号变了先对各通道 `left(p)`，握手重新完成后 `joined(p)`。
  需要补发当前状态的通道在 `joined` 里做。现在**没有通道实现 `left`**（接口在，`Peers::Downs` 会调用）：
  断开期间的清理都由 `joined` 时整份重发覆盖；只在一次性事件上依赖 `joined` 的，只有下面三个。
  - 空投（`airdrop.cpp AirdropJoined`）、到场沉没（`support_arrival.cpp ArrivalJoined`）：房主把有持久效果的
    一次性消息存进 `plugin_net::Retained`，新会话的 peer 用 `Retained::ResendTo` 重发一遍；接收端对同一条消息幂等。
    放箱消息按直升机引用（即这次放箱的 id）存一行，存到 `airdrop_net::ToldTtl`：从**房主开始吊运**算起
    `kGuestWaitMs + kAssignSkewMs`，与客人自己放弃等待的计时（`GuestGivesUp`，从客人开始吊运算起）同一起点。
    客人已在本机放下的箱子记进 `airdrop_net::Settled`，之后再收到它的放箱消息（补发或迟到）直接丢弃，不再占
    `pending` 的 8 行。沉没消息只存 `arrival::kSinkMs`（3 秒，船体钻进地下的时长）：链路中断超过这段的客人看不到
    下沉过程，但船体随后由原生复制删除，持久状态仍一致；只是那 3 秒的画面缺了。
  - 航母无人机（`carrier_drone_net.h kRetryMs` = 30 秒，覆盖 Coop 的 TIMEOUT 20 秒断线和之后的重新握手）：
    客人保留最后一个请求，房主会话重建且请求未过期时原样重发（同一 nonce）；房主按 nonce 去重，最多执行一次。
    链路断着时 `Submit` 也返回 true（已排队，界面按 `kCarrierDroneRequestQueued` 显示排队），不再先报失败、
    重连后又生效。同 epoch 内上下文暂时不就绪只是暂停，nonce 两边都保留。
  - 尚未接上测试台的 20 个通道（拍板台 `pr575-abca190a`）不在这个保证之内：其中 barrage、runeblade melee、
    zw ring gun 是一次性事件，目前断线期间的事件就丢了。
- **lane**：每个通道注册时带 lane（`support_net.cpp RegisterPluginChannels`）：输入类 `laneInput`、载具
  `laneVehicle`、支援 `laneSupport`（支援协议自己也在这条）、指挥 `laneCommand`、地形 / 建筑的大流量
  `laneBulk`、其余 `laneOther`。lane 之间互不排队，地形破坏的突发不会压住驾驶输入。
- **WOULD_BLOCK**：`send` 说积压满了不算故障：消息进 `net_outbox.h Outbox`，下一帧开头按（peer, lane）原顺序
  先发；peer 的 generation 结束就丢掉。只要最新值的数据（潜艇快照、战机油门、敌人姿态等）走 `sendState`。
- **outbox 溢出**：outbox 按成员计上限（每个 peer `kPerPeer` = 64 条，总共 `kMost` = 256 条；总量满时积压最多的
  那个 peer 算溢出）。某个 peer 溢出时**不悄悄丢**：清掉它的排队消息，`support_net_logic::Overflowed` 把它的
  会话当作失效（续期次数 +1 让会话号换新值，并走一遍 `Session::LinkDown`：房主要它重新 hello，客人立刻向房主
  hello），各通道随后 `left` / `joined`，持有状态的通道整份重发。触发溢出的那条消息返回 false。链路本身不动，
  对方看不到断开，它收到的是 Coop 已收下的旧消息，然后是补发。
- 每帧末 `api.flush()`，本帧的发送立刻成包。
- `worldEpoch` 只在本机有意义，插件不跨机比较它；跨机一致的是房主选的支援 epoch。

## 离线多端测试总线

`tests/netbus_fixture.h` 把 N 台机器（1 房主 + N-1 客人）放进一个进程。每台跑的生产代码：通道栈
`plugin_net_logic.h Stack`（Registry / 按 peer 的 Peers / RoomWatch）、支援会话 `support_protocol.cpp Session`
（真实的 hello / welcome 握手、`LinkDown` / `LinkUp` / `PeerHandshake`）、`net_outbox.h Outbox`；夹具自己写的只有
`support_net.cpp RunSupportNetTick` 围着它们的那段顺序（`Bus::Run`，逐行对应）和传输；每个 peer 的链路刷新、
溢出续期和会话号用的是和生产同一份 `support_net_logic.h`。传输按 EDF6Coop ABI 3 建模
（edf-coop-stable `edf-coop-stable:docs/extension-transport.md`、`edf-coop-stable:docs/extension-abi-v3.md`）：

- 按 peer：每个客人有一条到房主的链路、各自的 generation；客人 → 客人由房主中继（两跳，计入房主上行），
  这一对的 generation 由两条链路共同决定（任一条断了就断：Coop 的 HOST_LOST）。一条链路的故障只属于它。
- 可靠消息（`send`）按发送者有序到达，除非这一对的 generation 结束（丢掉，不再交付）。发送者对一个 peer 的
  积压超过 `Config::pendingCap` 返回 WOULD_BLOCK（什么都不排队：背压）。
- 状态消息（`sendState`）按（发送者，key）带序号：比已排队或已取的旧就丢，新的原地覆盖未读的那条；
  可配置丢包（`Config::stateLoss`，每跳）和抖动乱序（`Config::stateJitterMs`）。
- 收件箱上限 `inboxCap`：超了线上的消息原地等（背压，不是故障）；每帧最多取 `perFrameCap`
  （`support_net.cpp kMostMessages`）。
- 故障：`FaultLink(id)` 按 `Config::scope`：`link` 只断那个客人的链路，`room` 断全部链路（房主卡顿）；
  `transportFrames` 帧后以新 generation 恢复。`Reroster()`：同一批机器换新 roster（Coop 换世界）：全员挂起再恢复，
  房主换新 epoch。`Leave` / `Join`：房间的机器变了，在跑的机器拒绝恢复、等下一局。
- `Endpoint::lateMs`：链路很晚才第一次通的成员（载入慢），房间不等它先玩起来。
- `Endpoint::jammedFrom` / `jammedUntil`：这段时间里发给这台机器的可靠消息一律 WOULD_BLOCK（它的积压不消化，
  链路仍 READY），发送方的 outbox（`Config::outboxPerPeer`）因此溢出。

`tests/netbus_test.cpp` 在总线上跑生产通道：注册行、编解码和接收逻辑都是生产代码（`sub_support::Protocol`、
`carrier_drone_net::Protocol`、`qmark_net::Link`、`airdrop_net` Hear / Take / GuestGivesUp / Told、
`arrival_net` EncodeSink / DecodeSink / Told、`jetlever::Book`）；测试只写 .cpp 里夹在它们和游戏对象之间的几行胶水
（标了 glue：找哪个对象、谁在跑它）。空投、沉没的 `joined` 走生产的 `Retained::ResendTo`，胶水只剩把发送接到
总线那一行。

### 一条命令

```
cmake --build build --target netbus_test
ctest --test-dir build -R ^netbus_ --output-on-failure
```

八个用例：`netbus_bus`（总线模型自检：中继、顺序、latest-wins、收件箱背压、WOULD_BLOCK 进 outbox、每帧上限、
成员离开、换 roster、单链路故障只断那一对且 epoch 不变、`RefreshPeer` 同帧 G1→G2 先断后通、单个成员 outbox 溢出后
只续期它的会话）、`netbus_fault`（a：全部链路在各通道消息在途时断开）、
`netbus_late`（b：一个成员的链路在事件之后 1.5 秒才第一次通）、`netbus_loss`（c：一半状态消息丢失、其余乱序；最后 10 秒停止丢包后判定：收敛指故障结束后一致，丢包期间战机油门这类心跳通道按设计会短暂「听不到」）、
`netbus_link`（单个客人的链路断开，ABI 3 的常态）、`netbus_overflow`（事件前后客人 1 的积压卡住 2.5 秒、
链路一直 READY：房主给它的 outbox 溢出，会话续期后各通道补发）、`netbus_baseline`（4 人房带宽基线，打印）、`netbus_list`
（打印已知不收敛名单和尚未接上总线的通道）。

### 已知不收敛

`netbus_test.cpp kKnownRed` 是复制层改造的工作清单：名单里的（通道，场景）必须仍然不收敛（修好了测试会红，
提醒从名单删掉），名单外的必须收敛。2026-12-15（ABI 3 迁移）起名单为空：

| 通道 | fault (a) | late (b) | loss (c) | link | overflow | 修法 |
|---|---|---|---|---|---|---|
| submarine drones | 绿 | 绿 | 绿 | 绿 | 绿 | 单链路断开不再让上下文失效，epoch 不退役 |
| carrier drones | 绿 | 绿 | 绿 | 绿 | 绿 | 房主会话重建时原样重发最后一个请求（同一 nonce，房主去重） |
| airdrop | 绿 | 绿 | 绿 | 绿 | 绿 | 房主保留放箱消息，`joined` 时补发 |
| arrival | 绿 | 绿 | 绿 | 绿 | 绿 | 房主保留沉没消息，`joined` 时补发 |
| qmark | 绿 | 绿 | 绿 | 绿 | 绿 | |
| jet lever | 绿 | 绿 | 绿 | 绿 | 绿 | |
| fortress AA | 绿 | 绿 | 绿 | 绿 | 绿 | 防空目标更新、旧目标消失和近炸判定 |
| infantry fuze | 绿 | 绿 | 绿 | 绿 | 绿 | 按玩家和槽位刷新引信状态 |
| support pt | 绿 | 绿 | 绿 | 绿 | 绿 | 双发同一笔扣款，丢确认后重发，检查只扣一次及另一队不受影响 |

（变异核对：把 `Retained::Each` 和航母重发改成空操作后，fault / late / link 里这三个通道照旧变红。overflow：
`netbus_test overflow ignore-overflow` 让夹具在溢出时只丢消息、不续期会话（即修复前的语义），空投和沉没变红；
不设则全绿。随机种子 1 / 2 / 7 / 13 下各判定用例都绿。）

`netbus_test loss ignore-dedup` 是支援点数负控。故意让主机重复记账后，测试应报余额不一致并以非零退出。

尚未接上总线的 18 个通道（`kNotOnBus`，各自的游戏接缝还没抽）：command（mapcmd）、pvp、enemy control、
gravity、floatgun、ultimate、blackhole、barrage（一次性事件，`barrage.cpp:808` 发送失败只记日志）、
player vehicle、aura、vehicler logistics、runeblade、runeblade melee（事件）、
zw ring gun（事件，`zw_ringgun.cpp:176`）、terrain destruct（另有 `terrain_destruct_net_test`）、building、
combined arms、disc。

### 4 人房带宽基线

`netbus_test baseline`：1 房主 + 3 客人，帧 16 ms，单程延迟 40 ms，总线上的全部通道持续活动 60 秒
（潜艇 2 艘、每人一个 Q 标记、房主的 NPC 战机油门持续变化），每台机器每秒包数 / 字节数。
只覆盖已接上总线的通道；合包改造前后用同一条命令对比。2026-12-15 ABI 3 后重测：通道数字不变，新增的
「support session」一行是支援会话的 hello / welcome 保活（客人每秒 1 条 hello，房主回 welcome）；之前的总线
没跑真实的 `Session`，所以没有这一行。

| machine | channel | sent pkt/s | sent B/s | relayed pkt/s | relayed B/s | received pkt/s | received B/s |
|---|---|---:|---:|---:|---:|---:|---:|
| host 0 | submarine drones | 26.8 | 7504 | 0.0 | 0 | 0.0 | 0 |
| host 0 | qmark | 3.0 | 384 | 6.0 | 768 | 3.0 | 384 |
| host 0 | jet lever | 21.9 | 961 | 0.0 | 0 | 0.0 | 0 |
| host 0 | support session | 3.0 | 636 | 0.0 | 0 | 3.0 | 636 |
| host 0 | **total** | 54.6 | 9485 | 6.0 | 768 | 6.0 | 1020 |
| guest 1 | submarine drones | 0.0 | 0 | 0.0 | 0 | 8.9 | 2497 |
| guest 1 | qmark | 3.0 | 384 | 0.0 | 0 | 3.0 | 384 |
| guest 1 | jet lever | 0.0 | 0 | 0.0 | 0 | 7.3 | 321 |
| guest 1 | support session | 1.0 | 212 | 0.0 | 0 | 1.0 | 212 |
| guest 1 | **total** | 4.0 | 596 | 0.0 | 0 | 20.2 | 3414 |

（guest 2、guest 3 与 guest 1 相同。）读法：qmark 每台每秒给每个对端发 1 条（客人的 3 条里 2 条经房主中继，房主的
relayed 列即中继量）；sent 按收件人计（房主广播给 3 个客人记 3 条）：潜艇和战机油门是房主的 state，房主发的
26.8 / 21.9 条平分到 3 个客人。房主上行 = sent + relayed（约 10.3 KB/s）。

## 玩家提示

扩展通道起不来时，HUD 在模块提示下方显示原因和缺的是哪一边（`support_net_notice.h`，`hud.cpp NetBanner`）。
同一原因持续 4 秒后显示（EDF6Coop 自己的抖动在 2–3 秒内），显示 10 秒，原因不变则每 60 秒再显示一次；
通道就绪、离线或插件关闭时不显示。ABI 3 不需要直连，文案里不再让房主开直连。

| 原因 | 触发 | 文案 |
|---|---|---|
| noCoop | 本机没加载 `EDF6Coop.dll` | 联机功能不可用：本机没有加载 EDF6Coop（每位成员都要安装 EDF6Coop 2.11.0 或更新版本） |
| oldCoop | EDF6Coop 没有扩展 ABI 3（旧版或准入关闭） | 联机功能不可用：本机的 EDF6Coop 过旧或扩展通道未开启（需要 EDF6Coop 2.11.0 或更新版本） |
| gate | EDF6Coop 本局准入未就绪 | 联机通道等待中：本机的 EDF6Coop 尚未准入本局任务 |
| room（房主） | `room()` 未就绪（成员还在载入、世界未封存） | 联机通道未就绪：正在等所有成员载入本局任务 |
| room（客人） | 同上 | 联机通道未就绪：正在等房主与全员载入本局任务 |
| link（房主） | 某个客人的链路不是 READY（EDF6Coop 在重连它） | 与部分成员的联机通道中断，EDF6Coop 正在重连（其他成员不受影响） |
| link（客人） | 到房主的链路不是 READY | 与房主的联机通道中断，EDF6Coop 正在重连 |
| rejected | 快照读不通（成员列表 / 房主身份） | 联机通道异常：成员列表或房主身份对不上，本局联机功能不可用 |
| reshaped | 任务中途有成员离开或加入 | 有成员中途离开或加入：本局联机功能已停用，下一局自动恢复 |

