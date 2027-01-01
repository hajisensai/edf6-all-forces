#pragma once
#include "support_net.h"
#include <array>

namespace crew::support_net {
// v3 (2026-11-21, docs/plans/feature-npc-weapon-tier.md 2.5): kWireSize 176 -> 200, the tail carrying a Fencer's second hand
// (support_net.h Unit::offhand, RequesterArms::offhand). Older builds are kept out by the room protocol (mod_room.h 11).
constexpr std::uint32_t kMagic=0x54525053,kVersion=4;
// A hello's `index` is 0. Until room protocol 55 (2026-12-15) it carried four capability bits (kCapSoldierVariants,
// kCapAirborneAir, kCapTransports, kCapLoadout) and a host fell back to rifles / the call's own load / a refusal for a
// peer without one: every member of a room runs this build (mod_room.h kAllForcesRoomProtocol keeps every other out),
// so nothing is asked of a peer per build feature and every peer's Validate takes every plan this build makes.
// The hello's unit carries the runtime extension, which neither side ever read for a hello (ValidMessage checks a unit
// only in a unit message):
// unit.resourceId = the extension bits, unit.netId = the Bloom filter (support_loadout.h, 256 bits) of the variant files
// the peer has preloaded this mission. An older build sends zeros there and ignores ours.
// kExtVariants: it applies plan unit variants (support_net.h Unit::variant: support_loadout.h looks and vehicle pylons,
// sent in the unit message's `challenge`) and writes the ones it lacks to its pending list. A host plans a variant
// applied only when every peer announced this and has its file by the filter; otherwise stock, said. The variants hook
// (support_net.h Hooks::variants) announces it.
// kExtVariants is the one extension bit: runtime state (the variants hook runs this mission), not a build's. The bits
// that said which features a build had (the sea rescue and its own channel, the EDF4.1 outfit, players 5+, backpack
// weapons, the host's roster, the plugin's channels) and the welcome's features word were removed by net-6 (2026-11-24):
// every machine of a room runs this build (mod_room.h kAllForcesRoomProtocol: an older or newer build neither finds
// nor joins the room), so nothing is asked of a peer per feature.
constexpr std::uint32_t kExtVariants=1u;
constexpr std::uint64_t kRescueCooldownMs=30000;   // the default; the host's ini SeaRescueCooldownSec sets it
// The host's welcome: `ok` = 1 once it heard every peer's hello of this handshake (Session::RoomReady: plugin_net.h's
// channels tell their peers `joined` only then); `catalog` 0. A requester-bearing BEGIN, a prepared drone child and a
// transaction identity past kMaxTransactions need nothing announced: every member of the room runs this build (the
// detail bits kDetailPvpSupport / kDetailDynamicDrones / kDetailTransactionGenerations in hello / welcome unit.role, and
// each fallback for a peer without one, removed 2026-12-15; room protocol 56). A cancelled slot is reused only once
// every peer acknowledged its cancellation with kCancelAckIndex (ordinary failure is not an ACK).
// The existing submarine catalog also carries host-prepared children of a
// registered submarine / gun / blast / doll carrier. This is a separate narrow
// admission contract, never permission to submit an arbitrary prepared plan.
constexpr std::uint32_t kPreparedDroneCatalog=16;
enum class PreparedKind : std::uint8_t { missionCrew,dynamicDrone,troops,campaign };
bool ValidPreparedDronePlan(const Plan&) noexcept;
// A host-prepared foot squad (an X-Morph APC's troops, apc_troops.cpp): independent soldiers only, of an ordinary call
// catalog, no requester or a canonical one. It goes through the map's channel like a request (queued while another is in
// flight) but skips the planner: every peer validates and spawns it as it does that catalog's own squad.
bool ValidPreparedTroopPlan(const Plan&) noexcept;
constexpr std::uint32_t kBeginRequesterMetadata=0x52565050u;
// Request statuses kept per requester (host) and for this machine's own requests (any machine): the map's call and the
// sea rescue are separate requests, each told its own outcome even when the other came later. This machine never has
// more than this many requests waiting at once (Session::Submit refuses another): each is told its outcome.
constexpr std::uint32_t kRecentRequests=4;
enum class Kind : std::uint32_t { hello=1,welcome,request,begin,unit,prepare,ready,commit,result,cancel,activate,activated,requestStatus,needHello,variants };
// RESULT !ok with this reserved index acknowledges processing the host's CANCEL. A guest-local
// failure uses RequestStatus instead, and must keep reporting failure until it actually hears CANCEL.
// The unchanged old v2 decoder accepts this index; new generation-capable hosts require the marker
// to recycle a slot. Unmarked legacy responses can only settle an unrecyclable legacy tombstone.
constexpr std::uint32_t kCancelAckIndex=kMaxUnits-1;
static_assert(kCancelAckIndex>static_cast<std::uint32_t>(RequestStatus::interrupted),"cancel ACK cannot be an ordinary failure status");
struct Message {
    Kind kind=Kind::hello;
    std::uint64_t epoch=0,challenge=0;
    std::uint32_t transaction=0,request=0,catalog=0,count=0,index=0,ok=0;
    float target[3]{};
    Unit unit{};
    // A request's: the requester's soldier weapons (support_net.h RequesterArms), on the wire in the unit fields a request
    // never used (support_protocol.cpp: 6 bytes a kind), the Fencer kinds' second hands in the tail. A unit message
    // carries its own in unit.arms / unit.offhand.
    RequesterArms arms{};
    sortie::RunSpec run;
};
// The v2 fields (176 bytes) and a 24-byte tail: a request's four Fencer second hands (6 bytes each), a unit message's
// offhand (8 bytes, the rest zero), zero in every other message.
constexpr std::size_t kWireSize=212;   // v4 adds the requested / authorized attack line to REQUEST and BEGIN
// A message's (a plan's) positions moved by (x, z) in this machine's origin (plugin_net_logic.h OriginTag): a request's and a
// BEGIN's target, a unit's place. A mission vehicle's own row (kExistingVehicle) names it, not where it is: untouched.
void MovePositions(Message&,float x,float z) noexcept;
inline void MovePositions(Plan& p,float x,float z) noexcept {
    p.target[0]+=x;p.target[2]+=z;
    for(std::uint32_t i=0;i<p.count && i<kMaxUnits;++i)
        if(p.units[i].resourceId!=kExistingVehicle){p.units[i].matrix[12]+=x;p.units[i].matrix[14]+=z;}
}
bool Encode(const Message&,void* bytes,std::size_t size) noexcept;
bool Decode(const void* bytes,std::size_t size,Message&) noexcept;

// No game or networking calls in this state machine. The production bridge and
// offline peers exercise this exact implementation. Peer 0 is this machine.
struct Backend {
    void* context=nullptr;
    bool (*send)(void*,std::uint32_t,const Message&) noexcept=nullptr;
    std::uint64_t (*nonce)(void*) noexcept=nullptr;
    Hooks hooks{};
};
class Session {
public:
    void Configure(const Backend& backend) noexcept { backend_=backend; }
    // Suspended (a transport generation lost, 2026-10-30): a Start with the same room shape resumes, a new handshake and
    // epoch with the made transactions kept (their ids, tokens and actors), instead of staying shut until the mission
    // reset. Running: a Start suspends.
    void Start(bool host,std::uint32_t peers,std::uint32_t hostPeer,std::uint64_t now) noexcept;
    void Stop() noexcept;
    void Suspend() noexcept;
    bool Suspended() const noexcept { return suspended_; }
    // Request challenge: composed troops, or the jet's selected pylons (protocol 50, JetRequestLoad).
    // The host decides whether the variant can be applied. The arms field holds the
    // requester's soldier weapons (null: none, the stock templates), sent in the request's unit fields.
    bool Submit(std::uint32_t catalog,const float* target,std::uint64_t now,std::uint64_t loadout=0,
                const RequesterArms* arms=nullptr,const sortie::RunSpec& run={}) noexcept;
    // The default preserves existing-vehicle migration. An explicit dynamic
    // intent additionally requires all-peer details and preflight native Validate.
    std::uint64_t SubmitPrepared(const Plan&,std::uint64_t now,PreparedKind kind=PreparedKind::missionCrew) noexcept;
    void Receive(std::uint32_t peer,const Message&,std::uint64_t now) noexcept;
    void Tick(std::uint64_t now) noexcept;
    void Failed(std::uint64_t token,RequestStatus reason=RequestStatus::cancelled) noexcept;
    bool IsActive(std::uint64_t token) const noexcept;
    bool Ready() const noexcept;
    // The session holds the room's epoch (a guest: its host's welcome heard): the plugin channels' context is up
    // (support_net.cpp CommandContext). Unlike Ready, a host's guest whose link is down does not take it down.
    bool Up() const noexcept { return running_ && epoch_; }
    // The link to `peer` ended (EDF6Coop ABI 3 per-peer generation, support_net.cpp): what was in flight with it is gone.
    // Host: that guest's hello is wanted again (the transactions handled as a re-handshake's: Retain), the other peers
    // and the epoch untouched. Guest, its host's link: Retain, the epoch kept, its hello again at once. Another guest's:
    // nothing (the host's transactions speak for it).
    void LinkDown(std::uint32_t peer) noexcept;
    // The link to `peer` READY (a new generation, the first or after LinkDown). Guest, its host's: its hello goes at the
    // next Tick, not up to a second later (the one sent while the link was down went nowhere).
    void LinkUp(std::uint32_t peer) noexcept { if(running_ && !host_ && peer==hostPeer_){lastHello_=0;needHello_=true;} }
    // The handshake with `peer` as this machine knows it, non-zero while done; a new value for each new one (the plugin
    // channels' per-peer session, plugin_net_logic.h Peers). Host: that guest's hello challenge. Guest: its host's epoch,
    // and for another guest the room's handshake (every hello heard: RoomReady) under the same epoch.
    std::uint64_t PeerHandshake(std::uint32_t peer) const noexcept {
        if(!running_ || !epoch_ || !peer || peer>peers_)return 0;
        if(host_)return challenges_[peer];
        return peer==hostPeer_ || hostRoomReady_ ? epoch_ : 0;
    }
    std::uint32_t PendingHandshakes() const noexcept {
        if(!running_)return peers_+1;
        if(!host_)return epoch_ ? 0u : 1u;
        std::uint32_t missing=0;for(std::uint32_t i=1;i<=peers_;++i)if(!challenges_[i])++missing;
        return missing;
    }
    std::uint64_t Epoch() const noexcept { return epoch_; }
    std::uint32_t ActiveCount() const noexcept;
    // Whether a call is on its way (asked for, planned, being made): the host moves the room's origin only between calls.
    bool Busy() const noexcept;
    // This machine's game moved to another origin: the plans it holds with it.
    void MoveOrigin(float x,float z) noexcept;
    // Current authenticated handshake only. Host: all peers; client: its host. Unknown/not ready: false.
    // Host: whether every peer announced all of `ext` (kExtVariants) and, `hash` non-zero, has that variant file by its
    // hello's filter (no peer: true). A client is never asked: true.
    bool PeersHaveVariant(std::uint32_t ext,std::uint64_t hash) const noexcept;
    // The room's handshake done: Ready, and the host heard every peer's hello (a guest: its host's current welcome
    // said so, support_protocol.h welcome `ok`). plugin_net.h's channels tell their peers `joined` only then.
    bool RoomReady() const noexcept { return Ready() && (host_ || hostRoomReady_); }
    // Host: the peer whose request made transaction `token` (0: this machine's own). False: no such requested one.
    bool RequesterOf(std::uint64_t token,std::uint32_t* peer) const noexcept;
    // Host: how long one requester's rescues stand apart (from its last rescue made); the host's setting decides.
    void SetRescueCooldown(std::uint64_t ms) noexcept { rescueCooldown_=ms; }
private:
    // queued (host): a map request waiting for the one map plan in flight to end (2026-10-30: it was refused, "开房者拒绝了
    // 本机支援请求" whenever another player's call was being routed); not in flight, nothing sent for it yet.
    enum class Phase { empty,planning,assembling,prepared,spawning,active,cancelled,queued };
    struct Transaction {
        Phase phase=Phase::empty;
        bool external=false,campaign=false;
        bool dynamicDrone=false; // independent prepared-child channel; same parent/slot serialized only while pending
        bool cancelConfirmed=false;
        bool spawned=false;
        bool rescue=false;   // on the rescue channel (Hooks::ownChannel)
        bool readyPending=false;   // a peer: PREPARE heard, its READY waiting on Hooks::prepare (a load going on)
        bool planned=false;        // host: planned, its soldiers armed; its BEGIN waiting on Hooks::prepare here (a load)
        bool identified=false;     // host: its units' NetIds derived (once, before the BEGIN that may wait on a load)
        RequestStatus failure=RequestStatus::cancelled;
        std::uint64_t token=0,loadout=0;
        Plan plan{};
        RequesterArms arms{};      // host: the request's (Submit / HostRequest), given to the plan's soldiers once planned
        std::uint32_t id=0,requester=0,request=0,received=0; // id is wire identity; array position is bounded storage only
        std::uint64_t since=0;
        std::array<unsigned char,kMaxPeers+1> ready{},result{},activated{}; // cancelled result: 1 legacy response, 2 explicit CANCEL ACK
    };
    Backend backend_{};
    bool running_=false,host_=false,suspended_=false;
    std::uint64_t nextToken_=0;
    std::uint32_t peers_=0,hostPeer_=0,nextTransaction_=0,nextRequest_=0;
    std::uint32_t epochSerial_=0,seenEpochSerial_=0;
    std::uint32_t missionSerial_=0;
    // Never reset when mission/roster changes: a still-live anchor must never
    // reuse an ordinal. Exhaustion fails closed instead of wrapping.
    std::uint32_t ordinal_=0x40000000u;
    bool needHello_=true;
    std::uint32_t advertisedExt_=0;
    std::array<unsigned char,32> advertisedBloom_{};
    std::uint64_t epoch_=0,challenge_=0,lastHello_=0;
    std::array<std::uint64_t,kMaxPeers+1> challenges_{},lastRequestAt_{};
    std::array<std::uint32_t,kMaxPeers+1> requests_{};
    std::array<std::uint32_t,kMaxPeers+1> peerMissions_{};
    std::array<std::uint32_t,kMaxPeers+1> peerExt_{};
    std::array<std::array<unsigned char,32>,kMaxPeers+1> peerBloom_{};
    bool hostRoomReady_=false;   // client: the host's current welcome
    std::array<std::uint64_t,kMaxPeers+1> rescueAt_{};   // host: when each requester's last rescue was made (0: none)
    std::uint64_t rescueCooldown_=kRescueCooldownMs;
    bool InFlight(const Transaction& t) const noexcept;
    bool MapBusy() const noexcept;   // a map transaction in flight (one plan at a time: the planner's state is one)
    void Retain() noexcept;          // keep the made transactions, cancel the rest: a suspension or a re-handshake
    void Refuse(std::uint32_t peer,const Message&,const char* why) noexcept;
    Transaction* AllocateTransaction() noexcept;
    struct Reply { std::uint32_t request=0;RequestStatus status=RequestStatus::accepted;bool dirty=false; };
    using Replies=std::array<Reply,kRecentRequests>;
    std::array<Replies,kMaxPeers+1> replies_{};
    Replies localReplies_{};
    std::array<Transaction,kMaxTransactions> transactions_{};
    bool Send(std::uint32_t peer,Message message) noexcept;
    bool Broadcast(Message message) noexcept;
    void Cancel(std::uint32_t id,bool broadcast,RequestStatus reason=RequestStatus::cancelled) noexcept;
    void ClearTransactions() noexcept;
    void InterruptLocalRequests() noexcept;   // this machine's requests still waiting: told interrupted
    std::uint32_t LocalWaiting() const noexcept;
    void Welcome(std::uint32_t peer) noexcept;
    void HostRequest(std::uint32_t peer,const Message&,std::uint64_t now) noexcept;
    void Advance(std::uint32_t id,std::uint64_t now) noexcept;
    void Publish(std::uint32_t peer,std::uint32_t request,RequestStatus status) noexcept;
    void Notice(std::uint32_t request,RequestStatus status) noexcept;
    void ReplyTo(std::uint32_t peer) noexcept;
    static Reply* Record(Replies& replies,std::uint32_t request,RequestStatus status) noexcept;
};
} // namespace crew::support_net
