#pragma once
#include "sortie_plan.h"
#include <cstddef>
#include <cstdint>

namespace crew {
struct ObjRef;
namespace support_net {
constexpr std::uint32_t kMaxUnits=16,kMaxPeers=1024,kMaxTransactions=128;
constexpr std::uint32_t kExistingVehicle=0xFFFF0001u,kMissionCrewCatalog=1023;
struct Unit {
    std::uint32_t resourceId=0,role=0; // role: parent vehicle index + 1, zero for independent infantry/vehicle
    float matrix[16]{};
    unsigned char netId[32]{};
    // support_loadout.h: a soldier's look or a vehicle's pylons (kVariantApplied: made from that file). On the wire in the
    // unit message's `challenge`, which a unit message never used (an older peer reads it and ignores it; a host plans
    // one only when every peer announced kExtVariants, support_protocol.h).
    std::uint64_t variant=0;
    // A soldier's weapon (npc_tier.h PackArms: the requesting player's pick, one tier below its own; 0: the stock template
    // under the stock rule). Filled by the host's Session from the request's RequesterArms (Session::Advance), never by a
    // planner; on the wire in the unit message's `request` (low word) and its last reserved word (high word).
    std::uint64_t arms=0;
    // A Fencer kind's second hand (WeaponSet 1, in place of the template's AI shield; npc_tier.h PackArms of a Fencer hand
    // weapon, UnpackHand; 0: the shield stays; never without `arms`): the requester's (RequesterArms::offhand, given with
    // `arms` by the host's Session) or a preset's (the planner gave both: Session::Advance keeps them). On the wire in the
    // unit message's tail (support_protocol.cpp, v3). Also keeps a Unit a multiple of 16 bytes so every unit's matrix has
    // the alignment of the first (tests/support_soldier_create_native_test.cpp places a Plan so that none is 16-aligned,
    // the case the native CreateObject copy in support_soldier.cpp exists for).
    std::uint64_t offhand=0;
};
static_assert(sizeof(Unit)%16==0,"every Unit.matrix shares one alignment");
// The requesting player's weapon for each soldier kind (SupportWeapon order; npc_tier.h PackArms, 0: none): decided by
// the requester (npc_arms.h LocalRequesterArms) and carried in its request (support_protocol.cpp: the request message's
// unit fields), so every machine builds the same soldiers (docs/feature-npc-weapon-tier.md).
constexpr std::uint32_t kArmsKinds=15;
struct RequesterArms {
    std::uint64_t kind[kArmsKinds]{};
    // A Fencer kind's second hand (npc_tier.h PickHands: the other slot of the requester's group), 0 for every other kind
    // and when none; on the wire for the four Fencer kinds only (support_protocol.cpp kOffhandKinds).
    std::uint64_t offhand[kArmsKinds]{};
};
struct Plan {
    std::uint32_t catalogId=0,count=0;
    float target[3]{};
    Unit units[kMaxUnits]{};
    // The requesting player (net_object_ref.h: its mission slot, the same on every machine); team 0 preserves stock
    // behaviour while retaining ownership.
    unsigned char requester[32]{};
    std::uint32_t team=0; // 0 stock, else the host-authorized PvP faction team (pvp_match.h PvpTeam)
    sortie::RunSpec run;
};
enum class PlanResult { pending,ready,refused };
enum class RequestStatus : std::uint32_t { accepted,active,refused,timeout,cancelled,interrupted };
struct Hooks {
    PlanResult (*plan)(std::uint32_t,const float*,std::uint64_t loadout,Plan*) noexcept=nullptr;   // loadout: PackSupportLoadout
    bool (*validate)(const Plan&) noexcept=nullptr;
    // Tokens are process-monotonic and local, not wire indexes. Retain them
    // verbatim; never use a token as a bounded array index.
    bool (*spawn)(std::uint64_t,const Plan&,bool remote) noexcept=nullptr;
    void (*destroy)(std::uint64_t) noexcept=nullptr;
    bool (*deriveId)(std::uint32_t,unsigned char*) noexcept=nullptr;
    bool (*participants)(void**,std::uint32_t,std::uint32_t*,std::uint32_t*) noexcept=nullptr;
    bool (*admissionReady)() noexcept=nullptr;
    bool (*createdMatches)(const ObjRef*,std::uint32_t) noexcept=nullptr;
    void (*notice)(std::uint32_t,RequestStatus) noexcept=nullptr;
    // This machine's hello extension (support_protocol.h kExtVariants) and the Bloom filter of the variant files it has
    // preloaded this mission (support_loadout.h BloomAdd); nullptr: none (an older build's hello: 0 and empty).
    void (*variants)(std::uint32_t* ext,unsigned char* bloom32) noexcept=nullptr;
    // Whether `catalog` is the sea rescue (support_dispatch.cpp IsRescue): its own channel and cooldown on the host.
    bool (*ownChannel)(std::uint32_t) noexcept=nullptr;
    // Host only: requesterPeer comes from the authenticated transport, 0 for this machine.
    PlanResult (*planForRequester)(std::uint32_t requesterPeer,std::uint32_t catalog,const float* target,
                                  std::uint64_t loadout,Plan*) noexcept=nullptr;
    // Optional, a peer's PREPARE (support_protocol.cpp): what `plan` needs is loaded here (ready), being loaded (pending:
    // its READY waits, the transaction's own deadline still running), or cannot be (refused). Null: ready. The test
    // range's rows not preloaded this mission (debug_spawn.cpp PrepareRangeEnemy) load on every peer before any is made.
    PlanResult (*prepare)(const Plan&) noexcept=nullptr;
    // Optional, host only: why a request was refused before any plan (the requester is only told "refused"), for the log.
    void (*refused)(std::uint32_t requesterPeer,std::uint32_t catalog,const char* why) noexcept=nullptr;
};
bool ValidPlan(const Plan& plan,bool requireIds=true) noexcept;
} // namespace support_net
using SupportPlan=support_net::Plan;
void ConfigureSupportNet(const support_net::Hooks& hooks) noexcept;
// The request carries this machine's player's soldier weapons (npc_arms.h LocalRequesterArms).
bool SubmitSupportRequest(int catalogId,const float* target,wchar_t* note,std::size_t noteSize,std::uint64_t loadout=0,
                          const sortie::RunSpec& run={}) noexcept;
// A commander's NPC request (commander.cpp, catalog commander::kCatalog, soldier kind `kind`): its arms read from the live
// player soldier `soldier` the commander frame runs on (npc_arms.h CommanderRequesterArms), not the camera's PlayerHuman.
bool SubmitCommanderRequest(const unsigned char* soldier,int kind,const float* target,wchar_t* note,std::size_t noteSize) noexcept;
void SupportNetTick() noexcept;
void ResetSupportNet() noexcept;
void ReportSupportFailure(std::uint64_t transaction) noexcept;
bool SupportTransactionActive(std::uint64_t transaction) noexcept;
// Whether SubmitSupportRequest would take a request now: the session running, its handshake done, not paused for the
// mission (the same gate it refuses by). A request made at a mission's start waits on this (vehicler_start.cpp).
bool SupportRequestsOpen() noexcept;
// Whether every peer of the running support session accepts configured soldier weapons and aircraft counts
// (support_protocol.h kCapSoldierVariants); true offline / with no session. The host's planner falls back to the
// protocol v2 plan (rifles, each call's own number of aircraft) otherwise, and says so.
bool SupportPeersAcceptVariants() noexcept;
// Whether every peer applies air support created in the air (kCapAirborneAir); true offline / with no session. Without
// it the host refuses air support with a reason: no peer may have its hull on the ground while another's flies.
bool SupportPeersAcceptAirborne() noexcept;
// Whether every peer knows the transport entries (kCapTransports); true offline / with no session.
bool SupportPeersAcceptTransports() noexcept;
// Host: whether every peer takes a composed load (support_protocol.h kCapLoadout); offline / no peer: true.
bool SupportPeersAcceptLoadout() noexcept;
// Host: whether every peer applies plan unit variants (support_protocol.h kExtVariants) and has the variant file of
// hash `hash` (support_loadout.h VariantHash) preloaded, by its last hello; offline / no peer: true.
bool SupportPeersHaveVariantFile(std::uint64_t hash) noexcept;
// Host: whether every peer applies unit variants at all (an older build's do not); offline / no peer: true.
bool SupportPeersApplyVariants() noexcept;
// Host: every participant supports the independent detail bits (support_protocol.h kDetailPvpSupport).
bool SupportPeersHaveDetails(std::uint32_t details) noexcept;
// Host: the player whose request made committed transaction `token`, by its stable identity (the requester's
// authenticated PUID resolved to its mission player actor; this machine's player for its own). False when unknown.
bool SupportTransactionRequester(std::uint64_t token,ObjRef* out) noexcept;
// Requester ownership: native EOS PUID must equal the authenticated transport
// sender and belong to the sealed current-world participant set.
bool SupportCommandRequesterMatches(void* puid,const char* authenticatedPuid) noexcept;
// Host planner: resolve a transport-authenticated peer to its sealed current-world native player.
bool SupportAuthenticatedRequester(std::uint32_t peer,ObjRef* out) noexcept;
// Peer `peer`'s EOS ProductUserId text (the transport's authenticated id; 0 is this machine), nullptr when there is none.
const char* SupportPeerPuid(std::uint32_t peer) noexcept;
// The plan's requester is this machine's own player (its native network ID). Game thread.
bool SupportPlanRequesterIsLocal(const support_net::Plan& plan) noexcept;
// Called before native player construction once this world has sealed its
// actual participant PUIDs. A newly joined lobby member waits for the next world.
bool SupportParticipantAllowed(void* puid) noexcept;
bool SupportMissionPlayerAllowed(int missionIndex) noexcept;
// This machine hosts a session whose sealed current world has exactly one participant (split-screen players share
// it): this host. No peer exists to replicate to, and a lobby member joining later waits for the next world
// (SupportMissionPlayerAllowed), so the host may deploy support locally without the EDF6Coop transport.
bool SupportSoloHostWorld() noexcept;
void NoteSupportMissionPlayerCreated(int missionIndex,const ObjRef& object) noexcept;
// Only a verified native return-to-lobby transition may call this; readiness
// loss, a disappeared actor, and InSession() are not evidence of a lobby.
void SupportMissionReturnedToLobby() noexcept;
// Host-internal mission vehicle migration. Existing-vehicle units carry their
// canonical registered ID and are resolved, never created or destroyed.
std::uint64_t SubmitPreparedSupportPlan(const SupportPlan& plan) noexcept;
} // namespace crew
