#define _CRT_RAND_S
#include "support_protocol.h"
#include "coop_extension_api.h"
#include "objref.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "netprobe.h"
#include "npcai.h"
#include "transport.h"
#include "online_authority.h"
#include "mission_participants.h"
#include "command_net.h"
#include "command_protocol.h"
#include "debug_spawn_net.h"
#include "pvp.h"
#include "enemy_control_net.h"
#include "sub_support_state.h"
#include "carrier_drone_net.h"
#include "floatgun.h"
#include "gravity_net.h"
#include "support_points.h"
#include "ultimate_net.h"
#include "blackhole_net.h"
#include "barrage_net.h"
#include "foot_fuze_net.h"
#include "player_vehicle.h"
#include "jet_lever_net.h"
#include "aura.h"
#include "vehicler_logistics.h"
#include "runeblade_melee.h"
#include "zw_ringgun.h"
#include "support_submarine.h"
#include "support_soldier.h"
#include "npc_arms.h"
#include "commander_logic.h"
#include "command_identity.h"
#include "net_object_ref.h"
#include "hudtext.h"
#include "plugin_net.h"
#include "auto_snapshot.h"
#include "gpufx/weather_sync.h"
#include "disc.h"
#include "qmark.h"
#include "qmark_protocol.h"
#include "enemy_control_protocol.h"
#include "runeblade.h"
#include "terrain_destruct.h"
#include "building_structure_runtime.h"
#include "airdrop.h"
#include "support_arrival.h"
#include "combined_arms.h"
#include "fortress_aa.h"
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <algorithm>
#include <atomic>
#include "i18n.h"
#include "support_net_notice.h"
#include "net_outbox.h"
#include "support_net_logic.h"

namespace crew {
namespace {
support_net::Session session;
support_net::Hooks hooks;
EDF6CoopExtensionApi api{};
// The room the session runs in (EDF6Coop ABI 3 room(): its rosterVersion names the peer indexes below).
EDF6CoopRoomStatus roomStatus{};
EDF6CoopPeer peers[support_net::kMaxPeers+1]{};   // [0] this machine, [1..roomStatus.peerCount] EDF6Coop's peer index + 1
// Each peer's EDF6Coop link (support_net_logic.h Link, RefreshPeers): its generation while it has one (CONNECTING or
// READY; messages of another are dropped), READY (sends reach it: a CONNECTING peer's messages may arrive, a send to it
// waits) and its sessions renewed here (an outbox overflow, SendOn).
support_net_logic::Link links[support_net::kMaxPeers+1]{};
// Each peer's session for the plugin channels (plugin_net_logic.h Room::peerSessions): its generation with the support
// handshake with it, 0 while either is not up.
std::uint64_t peerSessions[support_net::kMaxPeers+1]{};
HMODULE module=nullptr;
using AdmissionReadyFn=std::uint32_t(__cdecl*)();
AdmissionReadyFn transportAdmissionReady=nullptr;
bool running=false,blockedUntilMission=false;
// Why blockedUntilMission (the player's notice while it holds): the room's machines changed (reshaped), the session
// refused the room it would resume into (rejected: another host or peer layout), or the mission ended (none: the lobby).
net_notice::Down blockedCause=net_notice::Down::none;
std::uint32_t commandHostPeer=0;
ULONGLONG nextResolve=0,lastFrame=~0ULL;   // lastFrame: the GameFrame the tick last ran in
SRWLOCK worldLock=SRWLOCK_INIT;
EDF6AFMissionParticipants world{sizeof(EDF6AFMissionParticipants),0,0,0,1,{}};
bool worldFrozen=false,worldCreationSeen=false;
// The sender check's log lines (SupportCommandRequesterMatches): at most 16 a mission, counted again from ResetSupportNet
// (a mission's start), not 16 for the whole process (a later mission's drops would go unlogged).
std::atomic<int> senderCheckLogs{0};
std::uint64_t worldSerial=1;
std::uint32_t worldPhase=0;
ObjRef worldCreated[support_net::kMaxPeers]{};
ULONGLONG nextWorldRead=0;
// Why the transport is (not) usable, logged once a change: an online request refused as "not ready" has its cause in
// the log (the 2026-10-09 report had none).
const char* transportState="";
// The same cause for the player (support_net_notice.h; SupportNetNotice reads it on the draw thread).
SRWLOCK downLock=SRWLOCK_INIT;
net_notice::Notice downNotice;
bool downHost=false;
void NoteDown(net_notice::Down cause) noexcept {
    const bool host=OnlineHostOnly();
    AcquireSRWLockExclusive(&downLock);
    downNotice.See(cause,GetTickCount64());downHost=host;
    ReleaseSRWLockExclusive(&downLock);
}
void NoteTransport(const char* state,net_notice::Down cause) noexcept {
    NoteDown(cause);
    if(std::strcmp(state,transportState)==0)return;
    transportState=state;
    Log("SUPPORT NET transport: %s",state);
}

bool PuidText(void* puid,EDF6CoopPeer& out) noexcept {
    out={};
    const HMODULE eos=GetModuleHandleW(L"EOSSDK-Win64-Shipping.dll");
    if(!puid || !eos)return false;
    using Convert=int(__cdecl*)(void*,char*,std::int32_t*);
    const auto convert=reinterpret_cast<Convert>(GetProcAddress(eos,"EOS_ProductUserId_ToString"));
    if(!convert)return false;
    std::int32_t length=sizeof(out.id);
    __try {return convert(puid,out.id,&length)==0 && length>1 && length<=sizeof(out.id) &&
        out.id[0] && std::memchr(out.id,0,sizeof(out.id));}
    __except(EXCEPTION_EXECUTE_HANDLER){out={};return false;}
}
void ResetWorld() noexcept {
    AcquireSRWLockExclusive(&worldLock);
    world={};world.size=sizeof(world);worldFrozen=false;worldCreationSeen=false;worldPhase=2;
    for(auto& actor:worldCreated)actor={};
    if(worldSerial!=UINT64_MAX)world.worldEpoch=++worldSerial;
    ReleaseSRWLockExclusive(&worldLock);nextWorldRead=0;
}
void WorldTick(ULONGLONG now) noexcept {
    if(!hooks.participants || !hooks.createdMatches || !hooks.admissionReady || !hooks.admissionReady() ||
       !world.worldEpoch || !worldCreationSeen || now<nextWorldRead)return;
    nextWorldRead=now+250;
    // Only the game thread writes worldFrozen. Once sealed, deaths, respawns,
    // team changes and lobby churn do not redefine current-world membership.
    if(worldFrozen)return;
    void* puids[support_net::kMaxPeers]{};
    std::uint32_t count=0,expected=0;
    if(!hooks.participants(puids,support_net::kMaxPeers,&count,&expected) ||
       !expected || expected>support_net::kMaxPeers || count!=expected)return;
    if(!hooks.createdMatches(worldCreated,expected))return;
    EDF6AFMissionParticipants next{};next.size=sizeof(next);next.worldEpoch=world.worldEpoch;
    for(std::uint32_t i=0;i<count;++i)if(!PuidText(puids[i],next.participants[i]))return;
    auto less=[](const EDF6CoopPeer& a,const EDF6CoopPeer& b){return std::strcmp(a.id,b.id)<0;};
    auto equal=[](const EDF6CoopPeer& a,const EDF6CoopPeer& b){return std::strcmp(a.id,b.id)==0;};
    std::sort(next.participants,next.participants+count,less);
    const auto end=std::unique(next.participants,next.participants+count,equal);
    next.participantCount=static_cast<std::uint32_t>(end-next.participants);
    // Split-screen humans share a PUID, but all expected native player actors
    // must have existed before deduplicating them into a network ACK quorum.
    for(std::uint32_t i=next.participantCount;i<count;++i)next.participants[i]={};
    next.ready=1;
    AcquireSRWLockExclusive(&worldLock);world=next;worldFrozen=true;worldPhase=3;ReleaseSRWLockExclusive(&worldLock);
    Log("SUPPORT world participants sealed: actors=%u peers=%u epoch=%llu",count,next.participantCount,
        static_cast<unsigned long long>(next.worldEpoch));
}

std::uint64_t Nonce(void*) noexcept {
    unsigned lo=0,hi=0;if(rand_s(&lo) || rand_s(&hi))return 0;
    return (static_cast<std::uint64_t>(hi)<<32 | lo) | 1;
}
// What EDF6Coop's backlog holds back (net_outbox.h): sent again at the start of the next frames, in order.
net_outbox::Outbox outbox;
std::uint32_t Post(std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t count,std::uint32_t byteLimit,
                   std::uint32_t packetLimit) noexcept {
    if(!peer || peer>roomStatus.peerCount || !links[peer].ready)return EDF6COOP_EXTENSION_SEND_UNAVAILABLE;
    return api.send(links[peer].generation,&peers[peer],lane,bytes,static_cast<std::uint32_t>(count),byteLimit,packetLimit);
}
std::uint32_t PostDefault(std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t count) noexcept {
    return Post(peer,lane,bytes,count,0,0);
}
void DropPending(std::uint32_t peer) noexcept { outbox.Drop(peer); }
void FlushPending() noexcept {
    outbox.Flush(&PostDefault,[](std::uint32_t peer,std::uint32_t result) noexcept {
        Log("SUPPORT NET peer %u: a waiting message not sent (result %u): its link ended",peer,result);
    });
}
// A reliable message to `peer` on `lane`: taken (sent now, or kept for the next frame behind EDF6Coop's backlog). A peer
// whose waiting messages overflowed (net_outbox.h) has its session ended here (support_net_logic.h Overflowed): every
// channel resends what it keeps once its handshake is done again; false when this message is one of those dropped.
bool SendOn(std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t count) noexcept {
    if(!running || !peer || peer>roomStatus.peerCount || !links[peer].ready)return false;
    const net_outbox::Sent sent=outbox.Send(peer,lane,bytes,count,&PostDefault);
    if(const std::uint32_t over=sent.overflowed; over && over<=roomStatus.peerCount) {
        Log("SUPPORT NET peer %u: its messages waiting for EDF6Coop's backlog overflowed (%u in all): its session renewed, "
            "every channel's state sent again",over,outbox.Count());
        support_net_logic::Overflowed(links[over],over,[](std::uint32_t p) noexcept {session.LinkDown(p);});
    }
    return sent.taken;
}
// ...with this machine's origin in front when the room's was moved (plugin_net_logic.h OriginTag). One too long for it is not
// sent (none is: the longest positions' message is far shorter): said, never sent as another origin's.
bool SendFramed(std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t count) noexcept {
    unsigned char framed[plugin_net::kMaxPayload];
    bool fits=true;
    if(const std::size_t n=plugin_net::Frame(bytes,count,framed,&fits))return SendOn(peer,lane,framed,n);
    if(!fits){Log("SUPPORT NET a message of %zu bytes too long for its origin: not sent",count);return false;}
    return SendOn(peer,lane,bytes,count);
}
bool Send(void*,std::uint32_t peer,const support_net::Message& message) noexcept {
    if(!running || !peer || peer>roomStatus.peerCount)return false;
    unsigned char bytes[support_net::kWireSize]{};
    const bool encoded=support_net::Encode(message,bytes,sizeof(bytes));
    const bool sent=encoded && SendFramed(peer,plugin_net::laneSupport,bytes,sizeof(bytes));
    // A peer whose link is down (no generation) is not logged: its hello / welcome goes again once it is back.
    if(!sent && links[peer].ready)Log("SUPPORT NET send failed: kind=%u peer=%u encoded=%d generation=%llu",
        static_cast<unsigned>(message.kind),peer,encoded,static_cast<unsigned long long>(links[peer].generation));
    return sent;
}
// A plugin channel's message (plugin_net.h Send): on its channel's lane.
bool SendCommand(std::uint32_t peer,const void* bytes,std::size_t count) noexcept {
    return SendFramed(peer,plugin_net::LaneOf(bytes,count),bytes,count);
}
// A plugin channel's state message (plugin_net.h SendState): EDF6Coop sendState, never the support protocol's own. False
// when EDF6Coop dropped it (its route's state budget: the next one goes) or the peer's link is down.
bool SendStateCommand(std::uint32_t peer,std::uint32_t key,const void* bytes,std::size_t count) noexcept {
    unsigned char framed[plugin_net::kMaxPayload];
    bool fits=true;
    if(const std::size_t n=plugin_net::Frame(bytes,count,framed,&fits)){bytes=framed;count=n;}
    if(!fits)return false;
    return running && key && peer && peer<=roomStatus.peerCount && bytes && count && count<=EDF6COOP_EXTENSION_MAX_PAYLOAD &&
        links[peer].ready && api.sendState(links[peer].generation,&peers[peer],key,bytes,static_cast<std::uint32_t>(count))==
        EDF6COOP_EXTENSION_STATE_SENT;
}
// Enemy control's bounded send (enemy_control_net.cpp): EDF6Coop's own result, WOULD_BLOCK its to handle (it paces).
std::uint32_t TrySendCommand(std::uint32_t peer,const void* bytes,std::size_t count,std::uint32_t byteLimit,std::uint32_t packetLimit) noexcept {
    if(!running || !peer || peer>roomStatus.peerCount || !bytes || !count || count>EDF6COOP_EXTENSION_MAX_PAYLOAD)
        return EDF6COOP_EXTENSION_SEND_UNAVAILABLE;
    return Post(peer,plugin_net::LaneOf(bytes,count),bytes,count,byteLimit,packetLimit);
}
const char* PeerPuid(std::uint32_t peer) noexcept {
    return peer<=roomStatus.peerCount && peer<=support_net::kMaxPeers ? peers[peer].id : nullptr;
}
// Every plugin channel's frame (plugin_net.h: the registry and the joins). The Q marks go peer to peer with no
// host step: the context's `linked` (the transport alone) is theirs.
// What the online frame costs this machine (debug, every kNetPerfMs, beside crew.cpp's PERF; the user, 2026-10-30:
// "联机时候巨卡无比"): the support tick's time, the messages taken in, and the channels' frames they cost.
constexpr ULONGLONG kNetPerfMs=5000;
struct NetPerf { double sum,worst; unsigned ticks,messages,contexts; ULONGLONG at; } netPerf{};
// The room as the channels were last told it (CommandContext): the frame's first channel update runs only when it moved
// since (net-8, 2026-11-24: every frame ran every channel's update twice, before and after the poll).
struct ContextKey {
    bool ready=false,host=false,linked=false,peersReady=false;std::uint64_t epoch=0;std::uint32_t hostPeer=0,peerCount=0;
    std::uint64_t sessions=0;   // the peers' sessions (a peer up, down or anew moves it)
    bool operator==(const ContextKey& o) const noexcept {
        return ready==o.ready && host==o.host && linked==o.linked && peersReady==o.peersReady && epoch==o.epoch &&
            hostPeer==o.hostPeer && peerCount==o.peerCount && sessions==o.sessions;
    }
};
ContextKey toldContext{};bool contextTold=false;
// Each peer's channel session now (peerSessions): its link READY and the support handshake with it done.
void UpdatePeerSessions() noexcept {
    for(std::uint32_t p=1;p<=roomStatus.peerCount && p<=support_net::kMaxPeers;++p) {
        const std::uint64_t handshake=running ? session.PeerHandshake(p) : 0;
        peerSessions[p]=support_net_logic::PeerSession(links[p],handshake);
    }
}
ContextKey CurrentContext() noexcept {
    UpdatePeerSessions();
    std::uint64_t sessions=0;
    for(std::uint32_t p=1;p<=roomStatus.peerCount && p<=support_net::kMaxPeers;++p)sessions=sessions*1099511628211ull^peerSessions[p];
    return {running && session.Up(),roomStatus.isHost!=0,running,running && session.RoomReady(),session.Epoch(),commandHostPeer,
        roomStatus.peerCount,sessions};
}
bool ContextMoved() noexcept { return !contextTold || !(CurrentContext()==toldContext); }
void CommandContext(ULONGLONG now) noexcept {
    ++netPerf.contexts;
    toldContext=CurrentContext();contextTold=true;
    plugin_net::Room room;
    // ready: the session holds the room's epoch (Session::Up), not every peer's handshake (Ready): a guest whose link is
    // down is that peer's session ending for the channels (left), not the room's (ABI 3, 2026-12-15).
    room.context=CommandNetworkContext{running && session.Up(),roomStatus.isHost!=0,session.Epoch(),commandHostPeer,
        roomStatus.peerCount,roomStatus.local.id,&SendCommand,&TrySendCommand,running,&SendStateCommand};
    room.peerSessions=peerSessions;
    room.peersReady=running && session.RoomReady();
    plugin_net::Update(room,now);
}
void QMarkUpdate(const CommandNetworkContext& c,std::uint64_t now) noexcept { UpdateQMarkNetwork(c.linked,c.peerCount,c.send,now); }
// The channels, in the old chain's order (qmark, command, PvP, enemy control, the submarine's and the carrier's drones,
// then the gravity operations, the float guns and the ultimate strike). Every machine of the room runs this build
// (mod_room.h kAllForcesRoomProtocol): each channel is sent to and read from every peer.
void RegisterPluginChannels() noexcept {
    static bool registered=false;
    if(registered)return;
    registered=true;
    using plugin_net::Channel;
    // Each on its EDF6Coop lane (plugin_net_logic.h Lane): a lane's messages are ordered among themselves only, so a
    // terrain burst never holds a pilot's input or a support call back behind it.
    const auto put=[](Channel c,std::uint8_t lane) noexcept {c.lane=lane;plugin_net::RegisterChannel(c);};
    Channel c;
    c=Channel{};c.local=true;c.name="qmark";c.magic=qmark_net::kMagic;c.receive=&ReceiveQMarkNetwork;c.update=&QMarkUpdate;c.reset=&ResetQMarkNetwork;
    put(c,plugin_net::laneCommand);
    c=Channel{};c.local=true;c.name="command";c.magic=command_net::kMagic;c.receive=&ReceiveCommandNetwork;c.update=&UpdateCommandNetwork;
    c.reset=&ResetCommandNetwork;put(c,plugin_net::laneCommand);
    c=Channel{};c.name="pvp";c.magic=pvp_protocol::kMagic;c.minSize=32;c.maxSize=pvp_protocol::kMaxWireBytes;c.receive=&ReceivePvpNetwork;c.update=&UpdatePvpNetwork;c.reset=&ResetPvpNetwork;
    put(c,plugin_net::laneSupport);
    c=Channel{};c.name="enemy control";c.magic=enemy_control_protocol::kMagic;c.receive=&ReceiveEnemyControlNetwork;
    c.takesState=&enemy_control_protocol::PoseState;
    c.update=&UpdateEnemyControlNetwork;c.reset=&ResetEnemyControlNetwork;put(c,plugin_net::laneInput);
    c=Channel{};c.local=true;c.name="submarine drones";c.magic=sub_support::kMagic;c.receive=&ReceiveSubSupportNetwork;
    c.takesState=&sub_support::Owned;   // the host's table comes as state (sub_support_net.cpp Publish)
    c.update=&UpdateSubSupportNetwork;c.reset=&ResetSubSupportNetwork;put(c,plugin_net::laneSupport);
    c=Channel{};c.local=true;c.name="carrier drones";c.magic=carrier_drone_net::kMagic;c.receive=&ReceiveCarrierDroneNetwork;
    c.update=&UpdateCarrierDroneNetwork;c.reset=&ResetCarrierDroneNetwork;c.joined=&CarrierDroneNetworkJoined;
    put(c,plugin_net::laneSupport);
    put(plugin_net::AutoSnapshot<gpufx::WeatherSync>::Describe(),plugin_net::laneOther);
    put(GravityNetChannel(),plugin_net::laneInput);
    put(FloatGunNetChannel(),plugin_net::laneOther);
    put(UltimateNetChannel(),plugin_net::laneOther);
    put(BlackholeNetChannel(),plugin_net::laneOther);
    put(BarrageNetChannel(),plugin_net::laneSupport);
    put(PlayerVehicleNetChannel(),plugin_net::laneVehicle);
    put(SupportPointsNetChannel(),plugin_net::laneSupport);
    put(JetLeverNetChannel(),plugin_net::laneVehicle);
    put(AuraNetChannel(),plugin_net::laneOther);
    put(VehiclerLogisticsNetChannel(),plugin_net::laneVehicle);
    put(RuneBladeNetChannel(),plugin_net::laneOther);
    put(RuneBladeMeleeNetChannel(),plugin_net::laneInput);
    put(ZwRingGunNetChannel(),plugin_net::laneOther);
    put(TerrainDestructNetChannel(),plugin_net::laneBulk);
    put(BuildingNetChannel(),plugin_net::laneBulk);
    put(AirdropNetChannel(),plugin_net::laneSupport);
    put(ArrivalNetChannel(),plugin_net::laneSupport);
    put(CombinedArmsNetChannel(),plugin_net::laneVehicle);
    put(disc::Channel(),plugin_net::laneOther);
    put(FortressAAChannel(),plugin_net::laneVehicle);
    put(FootFuzeNetChannel(),plugin_net::laneInput);
}
// A message no channel and not the support protocol owns (a newer build's channel this one does not have): dropped,
// said once a magic (a few magics), never once a message.
void NoteUnknown(std::uint32_t peer,const unsigned char* bytes,std::uint32_t count) noexcept {
    static std::uint32_t seen[8]{};static unsigned seenCount=0;
    std::uint32_t magic=0;if(count>=4)std::memcpy(&magic,bytes,4);
    for(unsigned i=0;i<seenCount;++i)if(seen[i]==magic)return;
    if(seenCount>=_countof(seen))return;
    seen[seenCount++]=magic;
    Log("SUPPORT NET peer %u sends messages of a channel this build does not have (magic 0x%08X, %u bytes): ignored",peer,magic,count);
}
bool PeerValid(const EDF6CoopPeer& peer) noexcept {
    return peer.id[0] && std::memchr(peer.id,0,sizeof(peer.id));
}
bool Resolve(ULONGLONG now) noexcept {
    const HMODULE current=GetModuleHandleW(L"EDF6Coop.dll");
    if(current && current==module && api.room) {
        const bool gate=transportAdmissionReady && transportAdmissionReady()!=0;
        if(!gate)NoteTransport("EDF6Coop mission admission gate not ready",net_notice::Down::gate);
        return gate;
    }
    api={};module=nullptr;transportAdmissionReady=nullptr;
    if(now<nextResolve)return false;nextResolve=now+1000;
    if(!current){NoteTransport("no EDF6Coop.dll loaded (map support online needs the companion EDF6Coop on every player)",net_notice::Down::noCoop);return false;}
    const auto get=reinterpret_cast<EDF6CoopGetExtensionApiFn>(GetProcAddress(current,"EDF6CoopGetExtensionApi"));
    transportAdmissionReady=reinterpret_cast<AdmissionReadyFn>(GetProcAddress(current,"EDF6Coop_MissionAdmissionReady"));
    if(!get || !get(EDF6COOP_EXTENSION_VERSION,sizeof(api),&api) || api.size!=sizeof(api) ||
       api.version!=EDF6COOP_EXTENSION_VERSION || !api.room || !api.peer || !api.send || !api.broadcast || !api.sendState ||
       !api.poll || !api.pollEvents || !api.flush ||
       !transportAdmissionReady || !transportAdmissionReady() || !GetProcAddress(current,"EDF6Coop_ResolveMissionPlayerPuid")) {
        NoteTransport("EDF6Coop present but without extension ABI 3 (EDF6Coop older than 2.11.0, or its admission gate is off)",
                      net_notice::Down::oldCoop);
        api={};return false;
    }
    module=current;return true;
}
bool Start(const EDF6CoopRoomStatus& next,ULONGLONG now) noexcept {
    running=false;
    if(!PeerValid(next.local) || !PeerValid(next.host) || next.peerCount>support_net::kMaxPeers ||
       !next.rosterVersion || next.isHost>1 || (next.isHost!=0)!=OnlineHostOnly())return false;
    static EDF6CoopPeer staged[support_net::kMaxPeers+1];   // game thread only
    staged[0]=next.local;
    std::uint32_t hostPeer=0;
    for(std::uint32_t i=1;i<=next.peerCount;++i) {
        EDF6CoopPeerStatus peer{};peer.size=sizeof(peer);
        if(!api.peer(next.rosterVersion,i-1,&peer) || !PeerValid(peer.id))return false;
        staged[i]=peer.id;
        for(std::uint32_t j=0;j<i;++j)if(!std::strcmp(staged[i].id,staged[j].id))return false;
        if(!std::strcmp(staged[i].id,next.host.id))hostPeer=i;
    }
    if((next.isHost && std::strcmp(next.local.id,next.host.id)) || (!next.isHost && !hostPeer))return false;
    // A suspended session resumes only into the same room: the same machines at the same peer indexes (the mission's
    // sealed participants, EDF6Coop sorts them), which its kept transactions' per-peer marks and requesters refer to.
    const bool resume=session.Suspended();
    bool same=resume && next.isHost==roomStatus.isHost && next.peerCount==roomStatus.peerCount;
    for(std::uint32_t i=0;same && i<=next.peerCount;++i)same=!std::strcmp(staged[i].id,peers[i].id);
    if(resume && !same) {
        blockedUntilMission=true;blockedCause=net_notice::Down::reshaped;
        Log("SUPPORT NET not resumed: the room's machines changed (host=%u peers=%u, were host=%u peers=%u); the next mission starts it again",
            next.isHost,next.peerCount,roomStatus.isHost,roomStatus.peerCount);
        return false;
    }
    for(std::uint32_t i=0;i<=next.peerCount;++i){peers[i]=staged[i];links[i]=support_net_logic::Link{};peerSessions[i]=0;}
    DropPending(0);
    roomStatus=next;running=true;
    commandHostPeer=hostPeer;
    session.Start(next.isHost!=0,next.peerCount,hostPeer,now);
    if(session.Suspended()){running=false;blockedUntilMission=true;blockedCause=net_notice::Down::rejected;Log("SUPPORT NET not resumed: the session refused the room");return false;}
    Log("SUPPORT NET application %s: host=%u peers=%u roster=%llu",resume ? "resumed" : "started",next.isHost,next.peerCount,
        static_cast<unsigned long long>(next.rosterVersion));
    return true;
}
// Each peer's link (EDF6Coop ABI 3: its own generation, READY or not): one that ended is that peer's alone. Its waiting
// messages dropped; the host wants its hello again (Session::PeerDown), a guest whose host link ended keeps the room's
// epoch and its channels (the host keeps them too) and says hello again; the channels hear the peer `left` and, once its
// new session's handshake is done, `joined` (CommandContext). False: the roster moved under us (the caller re-reads).
const char* const kReasons[]={"none","left","timeout","restarted","stalled","overflow","host lost","room"};
bool RefreshPeers() noexcept {
    EDF6CoopPeerEvent events[32];std::uint32_t count=0;   // their reasons, for the log; the status read below decides
    for(int round=0;round<8;++round) {
        const std::uint32_t r=api.pollEvents(events,32,&count);
        // 2 (once, no events): EDF6Coop dropped events past its 4096: their reasons are gone from the log, the status
        // read below decides every peer's link all the same.
        if(r==2){Log("SUPPORT NET peer events lost (EDF6Coop's queue overflowed): every peer's link read again");continue;}
        if(r!=1 || !count)break;
        for(std::uint32_t i=0;i<count && i<32;++i)
            if(events[i].kind==EDF6COOP_PEER_EVENT_DOWN)Log("SUPPORT NET link to %.12s down (%s, generation %llu)",events[i].id.id,
                events[i].reason<8 ? kReasons[events[i].reason] : "?",static_cast<unsigned long long>(events[i].generation));
        if(count<32)break;
    }
    for(std::uint32_t p=1;p<=roomStatus.peerCount;++p) {
        EDF6CoopPeerStatus peer{};peer.size=sizeof(peer);
        if(!api.peer(roomStatus.rosterVersion,p-1,&peer) || std::strcmp(peer.id.id,peers[p].id))return false;
        const std::uint64_t generation=peer.state!=EDF6COOP_PEER_UNAVAILABLE ? peer.generation : 0;
        support_net_logic::RefreshPeer(links[p],p,generation,peer.state==EDF6COOP_PEER_READY,
            [generation](std::uint32_t q,std::uint64_t ended) noexcept {
                DropPending(q);
                session.LinkDown(q);
                Log("SUPPORT NET peer %u link ended (generation %llu)%s",q,static_cast<unsigned long long>(ended),
                    generation ? ", a new one up" : "");
            },
            [](std::uint32_t q) noexcept {session.LinkUp(q);});
    }
    return true;
}
// A link this machine needs is down: a guest's to its host, the host's to any guest (the notice's `link`).
bool LinkDown() noexcept {
    if(!roomStatus.isHost)return commandHostPeer && !links[commandHostPeer].ready;
    for(std::uint32_t p=1;p<=roomStatus.peerCount;++p)if(!links[p].ready)return true;
    return false;
}
void Note(wchar_t* note,std::size_t size,const wchar_t* text) noexcept {
    if(note && size)_snwprintf_s(note,size,_TRUNCATE,L"%ls",text);
}
}
namespace {
bool PlanRequester(std::uint32_t peer,unsigned char* out,ObjRef* outActor=nullptr) noexcept {
    if(!out || !running || peer>roomStatus.peerCount)return false;
    const char* authenticated=peers[peer].id;
    AcquireSRWLockShared(&worldLock);const bool sealed=worldFrozen && world.ready;ReleaseSRWLockShared(&worldLock);
    if(!sealed)return false;
    const HMODULE coop=GetModuleHandleW(L"EDF6Coop.dll");
    const auto resolve=coop ? reinterpret_cast<EDF6CoopResolveMissionPlayerPuidFn>(GetProcAddress(coop,"EDF6Coop_ResolveMissionPlayerPuid")) : nullptr;
    if(!resolve)return false;
    for(std::uint32_t i=0;i<support_net::kMaxPeers;++i) {
        AcquireSRWLockShared(&worldLock);const ObjRef actor=worldCreated[i];ReleaseSRWLockShared(&worldLock);
        if(!actor.obj)continue;
        EDF6CoopPeer who{};
        if(!resolve(static_cast<std::int32_t>(i),&who) || !PeerValid(who) || std::strcmp(who.id,authenticated))continue;
        // Named by its mission slot (net_object_ref.h), the same on every machine; its NetId is not (a stock mission's
        // are the script thread's count on each machine).
        __try {
            unsigned char candidate[32]{};MarkIdentities identities{};
            if(netref::MakePlayer(static_cast<int>(i),candidate) &&
               ResolveMarkIdentities(candidate,nullptr,&identities) && identities.player.obj==actor.obj &&
               identities.player.ctrl==actor.ctrl && SupportCommandRequesterMatches(identities.puid,authenticated)) {
                std::memcpy(out,candidate,32);if(outActor)*outActor=actor;return true;
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
    return false;
}
support_net::PlanResult PlanForRequester(std::uint32_t peer,std::uint32_t catalog,const float* target,
                                         std::uint64_t loadout,support_net::Plan* out) noexcept {
    if(catalog==debugspawn::kNetworkCatalog)return PlanRangeEnemy(catalog,target,loadout,out);
    if(!out || !running || peer>roomStatus.peerCount)return support_net::PlanResult::refused;
    const int team=PvpSupportTeam(peers[peer].id);
    if(team<0)return support_net::PlanResult::refused; // an unconfirmed transition must not silently create stock-team support
    // A PvP member's own unit: only in a committed match, owned by that member, on their faction's team.
    const bool unit=catalog==debugspawn::kPvpUnitCatalog;
    if(unit && !team)return support_net::PlanResult::refused;
    const auto result=unit ? PlanPvpUnit(peers[peer].id,target,loadout,out) :
        hooks.planForRequester ? hooks.planForRequester(peer,catalog,target,loadout,out) :
        hooks.plan ? hooks.plan(catalog,target,loadout,out) : support_net::PlanResult::refused;
    if(result!=support_net::PlanResult::ready)return result;
    if(!PlanRequester(peer,out->requester))return support_net::PlanResult::refused;
    out->team=static_cast<std::uint32_t>(team);
    return PvpValidateSupportPlan(*out) ? result : support_net::PlanResult::refused;
}
}
bool SupportPlanRequesterIsLocal(const support_net::Plan& plan) noexcept {
    unsigned char local[32]{};
    __try {
        unsigned char* human=PlayerHuman();
        if(!human || !PlayerRequesterOf(ObjRef::Of(human),local))return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    return std::memcmp(local,plan.requester,sizeof(local))==0;
}
const char* SupportPeerPuid(std::uint32_t peer) noexcept { return running ? PeerPuid(peer) : nullptr; }
bool SupportAuthenticatedRequester(std::uint32_t peer,ObjRef* out) noexcept {
    if(!out)return false;
    *out={};unsigned char identity[32]{};
    return PlanRequester(peer,identity,out);
}
void ConfigureSupportNet(const support_net::Hooks& configured) noexcept {
    ResetSupportNet();hooks=configured;
    auto combined=hooks;
    combined.plan=[](std::uint32_t catalog,const float* target,std::uint64_t loadout,support_net::Plan* out) noexcept {
        if(catalog==debugspawn::kNetworkCatalog)return PlanRangeEnemy(catalog,target,loadout,out);
        if(catalog==debugspawn::kPvpUnitCatalog)return support_net::PlanResult::refused;   // a member's own: PlanForRequester
        return hooks.plan ? hooks.plan(catalog,target,loadout,out) : support_net::PlanResult::refused;
    };
    combined.planForRequester=&PlanForRequester;
    combined.prepare=[](const support_net::Plan& plan) noexcept {   // the range's rows load before READY (debug_spawn.cpp)
        if(debugspawn::NetworkCatalog(plan.catalogId))return PrepareRangeEnemy(plan);
        // The soldiers' player weapons (npc_arms.h) load here before READY, as the range's rows.
        const auto arms=NpcArmsLoaded(plan);
        if(arms!=support_net::PlanResult::ready)return arms;
        return hooks.prepare ? hooks.prepare(plan) : support_net::PlanResult::ready;
    };
    combined.validate=[](const support_net::Plan& plan) noexcept {
        if(plan.catalogId==debugspawn::kPvpUnitCatalog)return PvpValidateSupportPlan(plan) && ValidateRangeEnemy(plan);
        return plan.catalogId==debugspawn::kNetworkCatalog ? ValidateRangeEnemy(plan) :
            PvpValidateSupportPlan(plan) && hooks.validate && hooks.validate(plan);
    };
    combined.spawn=[](std::uint64_t token,const support_net::Plan& plan,bool remote) noexcept {
        return debugspawn::NetworkCatalog(plan.catalogId) ? SpawnRangeEnemy(token,plan,remote) : hooks.spawn && hooks.spawn(token,plan,remote);
    };
    combined.destroy=[](std::uint64_t token) noexcept {
        DestroyRangeEnemy(token);
        if(hooks.destroy)hooks.destroy(token);
    };
    combined.notice=[](std::uint32_t request,support_net::RequestStatus outcome) noexcept {
        if(!RangeEnemyRequestNotice(request,outcome) && hooks.notice)hooks.notice(request,outcome);
    };
    combined.refused=[](std::uint32_t peer,std::uint32_t catalog,const char* why) noexcept {
        Log("SUPPORT NET host refused request: peer=%u catalog=%u (%s)",peer,catalog,why ? why : "?");
    };
    session.Configure({nullptr,&Send,&Nonce,combined});
}
bool SupportNetNotice(wchar_t* out,std::size_t capacity) noexcept {
    if(!out || !capacity)return false;
    AcquireSRWLockShared(&downLock);
    const net_notice::Down cause=downNotice.Showing(GetTickCount64());
    const bool host=downHost;
    ReleaseSRWLockShared(&downLock);
    const wchar_t* text=nullptr;
    switch(cause) {
    case net_notice::Down::none: return false;
    case net_notice::Down::noCoop:
        text=EDF_TR(L"联机功能不可用：本机没有加载 EDF6Coop（每位成员都要安装 EDF6Coop 2.11.0 或更新版本）");break;
    case net_notice::Down::oldCoop:
        text=EDF_TR(L"联机功能不可用：本机的 EDF6Coop 过旧或扩展通道未开启（需要 EDF6Coop 2.11.0 或更新版本）");break;
    case net_notice::Down::gate:
        text=EDF_TR(L"联机通道等待中：本机的 EDF6Coop 尚未准入本局任务");break;
    case net_notice::Down::room:
        text=host ? EDF_TR(L"联机通道未就绪：正在等所有成员载入本局任务") :
                    EDF_TR(L"联机通道未就绪：正在等房主与全员载入本局任务");break;
    case net_notice::Down::link:
        text=host ? EDF_TR(L"与部分成员的联机通道中断，EDF6Coop 正在重连（其他成员不受影响）") :
                    EDF_TR(L"与房主的联机通道中断，EDF6Coop 正在重连");break;
    case net_notice::Down::rejected:
        text=EDF_TR(L"联机通道异常：成员列表或房主身份对不上，本局联机功能不可用");break;
    case net_notice::Down::reshaped:
        text=EDF_TR(L"有成员中途离开或加入：本局联机功能已停用，下一局自动恢复");break;
    }
    if(!text)return false;
    _snwprintf_s(out,capacity,_TRUNCATE,L"%ls",text);
    return true;
}
void ResetSupportNet() noexcept {
    session.Stop();ResetRangeEnemyNetwork();running=false;blockedUntilMission=false;blockedCause=net_notice::Down::none;roomStatus={};lastFrame=~0ULL;contextTold=false;ResetWorld();
    DropPending(0);for(auto& l:links)l=support_net_logic::Link{};std::memset(peerSessions,0,sizeof(peerSessions));
    senderCheckLogs.store(0);
    AcquireSRWLockExclusive(&downLock);downNotice.Reset();ReleaseSRWLockExclusive(&downLock);
    commandHostPeer=0;RegisterPluginChannels();   // their resets: the mission start's plugin net module (modules.cpp)
}
// The transport lost (its generation changed, or the room not ready a moment: EDF6Coop's room lease is 2 s and a link
// 3 s quiet, so a long frame or a hitch on either side does it): suspended until the room is ready again, then the same
// room resumes (Start, session.Start). Until 2026-10-30 every such blip shut the map's support for the rest of the
// mission ("有时候还没办法召唤支援"). Only the return to the lobby, or another room shape, waits for the next mission.
void SuspendSupportNet(bool untilMission) noexcept {
    session.Suspend();running=false;blockedUntilMission=blockedUntilMission || untilMission;DropPending(0);
    CommandContext(GetTickCount64());
    Log("SUPPORT NET suspended: existing actors retained; %s",untilMission ? "the next mission starts it again" :
        "resumes once the room is ready again");
}
// The frame's messages: at most kMostMessages, taken kBatchMessages at a time under one EDF6Coop lock (every one fits: a
// payload is at most EDF6COOP_EXTENSION_MAX_PAYLOAD). Game thread only.
constexpr std::uint32_t kMostMessages=512,kBatchMessages=64;
EDF6CoopExtensionMessage batch[kBatchMessages];
unsigned char batchBytes[kBatchMessages*EDF6COOP_EXTENSION_MAX_PAYLOAD];
void RunSupportNetTick() noexcept {
    // Once a logic frame (GameFrame; net-4, 2026-11-24): GetTickCount64's 15.6 ms steps decided this before, which skips
    // or repeats frames once the frame rate is not ~60. `now` stays the ms the channels' timeouts are kept in.
    const ULONGLONG frame=GameFrame();
    if(lastFrame==frame)return;lastFrame=frame;
    const ULONGLONG now=GetTickCount64();
    if(InSession())WorldTick(now);
    if(blockedUntilMission){NoteDown(blockedCause);return;}
    if(!Cfg().enabled || !InSession() || !Resolve(now)) {
        if(!InSession())NoteTransport("offline",net_notice::Down::none);
        else if(!Cfg().enabled)NoteDown(net_notice::Down::none);
        if(running)SuspendSupportNet(false);
        return;
    }
    EDF6CoopRoomStatus next{};next.size=sizeof(next);
    if(!api.room(&next) || !next.ready || next.size!=sizeof(next)) {
        NoteTransport("EDF6Coop room has no participant list yet (the members loading, or the sealed world)",net_notice::Down::room);
        if(running)SuspendSupportNet(false);
        return;
    }
    // Another roster (the participants, the host, the room or this machine's world): the peer indexes mean other machines
    // now. Suspended, then Start resumes the same machines at the same indexes or waits for the next mission.
    if(running && roomStatus.rosterVersion!=next.rosterVersion)SuspendSupportNet(false);
    if(!running && !Start(next,now)){if(!blockedUntilMission)NoteTransport("EDF6Coop room rejected (peer list / host identity)",net_notice::Down::rejected);return;}
    if(!RefreshPeers()){SuspendSupportNet(false);return;}   // the roster moved between room() and peer(): next frame
    NoteTransport(LinkDown() ? "a member's link down (EDF6Coop reconnecting it)" : next.isHost ? "ready (host)" : "ready (client)",
                  LinkDown() ? net_notice::Down::link : net_notice::Down::none);
    FlushPending();   // what waited for EDF6Coop's backlog goes before anything new
    if(ContextMoved())CommandContext(now);   // the channels see a moved room before its messages; else last frame's stands
    // Never spawn on the DirectNet worker. The map/crew game-thread frame owns
    // both deserialization and the native create/register/destroy callbacks.
    for(std::uint32_t received=0;received<kMostMessages;) {
        std::uint32_t taken=0;
        const std::uint32_t most=kMostMessages-received<kBatchMessages ? kMostMessages-received : kBatchMessages;
        // 0: the roster moved since room() (nothing lost: the next frame re-reads it).
        if(!api.poll(roomStatus.rosterVersion,batch,most,batchBytes,sizeof(batchBytes),&taken) || !taken || taken>most)break;
        received+=taken;
        for(std::uint32_t k=0;k<taken;++k) {
            const EDF6CoopExtensionMessage& item=batch[k];
            ++netPerf.messages;
            // The sender is EDF6Coop's index of its peer for this rosterVersion (the order Start read them in): peers[index+1],
            // in the generation this machine holds for it (one that ended, or one not read yet, is dropped: ABI 3).
            const bool state=(item.flags&EDF6COOP_EXTENSION_MESSAGE_STATE)!=0;
            if(item.peer>=roomStatus.peerCount || !item.bytes || item.bytes>EDF6COOP_EXTENSION_MAX_PAYLOAD ||
               item.offset>sizeof(batchBytes)-item.bytes ||
               (item.flags&~(EDF6COOP_EXTENSION_MESSAGE_STATE|EDF6COOP_EXTENSION_MESSAGE_BROADCAST)) ||
               state!=(item.key!=0) || !item.generation || item.generation!=links[item.peer+1].generation)continue;
            const std::uint32_t peer=item.peer+1,count=item.bytes;
            const unsigned char* bytes=batchBytes+item.offset;
            // The support protocol's own under another origin (plugin_net_logic.h OriginTag): read whole, its positions moved
            // to this machine's. A channel's is the stack's to judge (Receive).
            const void* inner=bytes;
            std::size_t innerSize=count;
            plugin_net::OriginTag from{plugin_net::CurrentOrigin().run,0,0,0};
            const bool framed=plugin_net::Unframe(inner,innerSize,&from);
            // A channel's (plugin_net.h), before the support parser. A state message is a channel's or nothing: the support
            // protocol sends none (plugin_net::Receive drops one no channel takes).
            if(plugin_net::Receive(peer,peers[peer].id,bytes,count,now,state) || state)continue;
            support_net::Message message;
            if(framed && support_net::Decode(inner,innerSize,message)) {
                const plugin_net::OriginTag& mine=plugin_net::CurrentOrigin();
                support_net::MovePositions(message,static_cast<float>((from.x-mine.x)*1024),static_cast<float>((from.z-mine.z)*1024));
                const auto pending=session.PendingHandshakes();
                const bool wasReady=session.Ready(),wasRoomReady=session.RoomReady();const auto epoch=session.Epoch();
                session.Receive(peer,message,now);
                if(session.PendingHandshakes()!=pending)Log("SUPPORT NET handshake: kind=%u peer=%u pending=%u ready=%d",
                    static_cast<unsigned>(message.kind),peer,session.PendingHandshakes(),session.Ready());
                // The channels' context changes only with the session's readiness (its room's too) or epoch: told before
                // the next message. (It ran before every message until 2026-10-30: every channel's whole frame, once a
                // received message.)
                if(session.Ready()!=wasReady || session.RoomReady()!=wasRoomReady || session.Epoch()!=epoch)CommandContext(now);
            } else if(!framed || wire::HeadWord(inner,innerSize,0)==support_net::kMagic) {
                Log("SUPPORT NET malformed application packet: peer=%u bytes=%u",peer,count);
            } else NoteUnknown(peer,static_cast<const unsigned char*>(inner),static_cast<std::uint32_t>(innerSize));
        }
        if(taken<most)break;   // drained: every queued message fits the buffer, so a short batch is the whole queue
    }
    session.SetRescueCooldown(static_cast<std::uint64_t>(Cfg().seaRescueCooldownSec)*1000);   // the host's own setting decides
    session.Tick(now);
    RangeEnemyNetworkTick();
    CommandContext(now);
    api.flush();   // the frame's sends leave now, coalesced (ABI 3), not within EDF6COOP_EXTENSION_COALESCE_US
    if(session.Suspended())SuspendSupportNet(false);
}
bool SupportNetBusy() noexcept { return running && session.Busy(); }
void SupportNetMoveOrigin(float x,float z) noexcept { session.MoveOrigin(x,z); }
void SupportNetTick() noexcept {
    // An authenticated carrier request may enqueue a prepared Session plan from inside this sole poll.
    // Do not recursively poll/advance the Session when SubmitPreparedSupportPlan asks for a current context.
    static bool ticking=false; // game thread only, just like the native spawn/owner callbacks
    if(ticking)return;
    ticking=true;
    LARGE_INTEGER from,to,hz;QueryPerformanceCounter(&from);
    __try {RunSupportNetTick();}
    __finally {ticking=false;}
    QueryPerformanceCounter(&to);QueryPerformanceFrequency(&hz);
    const double ms=1000.0*static_cast<double>(to.QuadPart-from.QuadPart)/static_cast<double>(hz.QuadPart);
    netPerf.sum+=ms;++netPerf.ticks;if(ms>netPerf.worst)netPerf.worst=ms;
    const ULONGLONG now=GetTickCount64();
    if(now-netPerf.at<kNetPerfMs)return;
    if(Cfg().debug && running)Log("PERF NET %u support ticks: %.2f ms in all, worst %.2f ms; %u messages in, %u channel frames",
        netPerf.ticks,netPerf.sum,netPerf.worst,netPerf.messages,netPerf.contexts);
    netPerf={};netPerf.at=now;
}
namespace {
// `commanderSoldier`: a commander request's live player soldier (SubmitCommanderRequest), null for every other catalog.
bool SubmitRequest(int catalogId,const float* target,wchar_t* note,std::size_t size,std::uint64_t loadout,
                   const sortie::RunSpec& run,const unsigned char* commanderSoldier) noexcept {
    SupportNetTick();
    if(blockedUntilMission) {
        Note(note,size,EDF_TR(L"联机参与者同步已暂停，现有支援保留；重新开始关卡后可再呼叫"));return false;
    }
    if(catalogId<0 || !running || !session.Ready()) {
        Log("SUPPORT NET request refused: catalog=%d transport=%d pending=%u ready=%d state=%s",catalogId,running,
            session.PendingHandshakes(),session.Ready(),transportState);
        Note(note,size,running ? EDF_TR(L"支援自动握手尚未完成：联机通道已连接，但部署协议未就绪") :
            EDF_TR(L"支援联机通道未就绪：当前参与者或认证直连尚未同步"));return false;
    }
    // This player's soldier weapons (docs/feature-npc-weapon-tier.md), decided here and carried by the request: the sea
    // rescue's crew too (2026-11-10, offline as online: support_dispatch.cpp RescueHere); none for the test range's rows.
    support_net::RequesterArms arms{};
    const auto catalog=static_cast<std::uint32_t>(catalogId);
    // A commander's NPC (commander.cpp): the kind in `loadout` carries the player's own weapon, not one below it.
    if(catalog==commander::kCatalog)CommanderRequesterArms(commanderSoldier,static_cast<int>(loadout),&arms);
    else if(!debugspawn::NetworkCatalog(catalog))LocalRequesterArms(&arms);
    if(!session.Submit(catalog,target,GetTickCount64(),loadout,&arms,run)) {
        Log("SUPPORT NET request not admitted: catalog=%d pending=%u",catalogId,session.PendingHandshakes());
        Note(note,size,EDF_TR(L"支援请求未受理：已有部署、调用过快或本关支援额度已满"));return false;
    }
    Log("SUPPORT NET request accepted: catalog=%d host=%u",catalogId,roomStatus.isHost);
    Note(note,size,EDF_TR(L"支援调度中：规划入场路线并同步部署"));return true;
}
}  // namespace
bool SubmitSupportRequest(int catalogId,const float* target,wchar_t* note,std::size_t size,std::uint64_t loadout,
                          const sortie::RunSpec& run) noexcept {
    return SubmitRequest(catalogId,target,note,size,loadout,run,nullptr);
}
bool SubmitCommanderRequest(const unsigned char* soldier,int kind,const float* target,wchar_t* note,std::size_t size) noexcept {
    return SubmitRequest(static_cast<int>(commander::kCatalog),target,note,size,static_cast<std::uint64_t>(kind),{},soldier);
}
void ReportSupportFailure(std::uint64_t transaction) noexcept {
    if(transaction) {
        Log("SUPPORT NET rollback transaction=%llu",static_cast<unsigned long long>(transaction));
        session.Failed(transaction);
    }
}
bool SupportTransactionActive(std::uint64_t transaction) noexcept { return session.IsActive(transaction); }
bool SupportRequestsOpen() noexcept { return !blockedUntilMission && running && session.Ready(); }
bool SupportPeersHaveVariantFile(std::uint64_t hash) noexcept {
    return !running || session.PeersHaveVariant(support_net::kExtVariants,hash);
}
bool SupportPeersApplyVariants() noexcept { return !running || session.PeersHaveVariant(support_net::kExtVariants,0); }
bool SupportTransactionRequester(std::uint64_t token,ObjRef* out) noexcept {
    std::uint32_t peer=0;
    if(!out || !session.RequesterOf(token,&peer))return false;
    *out=ObjRef{};
    if(!peer) {   // the host's own request
        if(unsigned char* own=PlayerHuman())*out=ObjRef::Of(own);
        return static_cast<bool>(*out);
    }
    if(peer>roomStatus.peerCount)return false;
    // The requester's stable identity is the transport's authenticated PUID; its player actor is the mission player whose
    // index EDF6Coop resolves to that PUID (the same resolution the admission gate uses).
    const HMODULE coop=GetModuleHandleW(L"EDF6Coop.dll");
    using ResolvePlayer=std::uint32_t(__cdecl*)(std::int32_t,EDF6CoopPeer*);
    const auto resolve=coop ? reinterpret_cast<ResolvePlayer>(GetProcAddress(coop,"EDF6Coop_ResolveMissionPlayerPuid")) : nullptr;
    if(!resolve)return false;
    for(std::uint32_t i=0;i<support_net::kMaxPeers && !*out;++i) {
        AcquireSRWLockShared(&worldLock);const ObjRef actor=worldCreated[i];ReleaseSRWLockShared(&worldLock);
        EDF6CoopPeer who{};
        if(actor.obj && resolve(static_cast<std::int32_t>(i),&who) && PeerValid(who) && !std::strcmp(who.id,peers[peer].id))*out=actor;
    }
    return static_cast<bool>(*out);
}
bool SupportCommandRequesterMatches(void* puid,const char* authenticatedPuid) noexcept {
    if(!authenticatedPuid || !std::memchr(authenticatedPuid,0,65))return false;
    // Which part failed, for the drops each channel logs as "not its sender's player" (2026-10-30 report #27: in one
    // session every channel dropped the other machine's player, both ways, from the client's log alone undecidable).
    std::atomic<int>& said=senderCheckLogs;
    EDF6CoopPeer peer;
    if(!PuidText(puid,peer)) {
        if(said.fetch_add(1)<16)Log("SUPPORT sender check: the player's native PUID has no text (sender %.12s)",authenticatedPuid);
        return false;
    }
    if(std::strcmp(peer.id,authenticatedPuid)) {
        if(said.fetch_add(1)<16)Log("SUPPORT sender check: the player is %.12s, the sender %.12s",peer.id,authenticatedPuid);
        return false;
    }
    AcquireSRWLockShared(&worldLock);
    bool accepted=false;
    const bool sealed=worldFrozen && world.ready;
    const std::uint32_t count=world.participantCount;
    if(sealed)for(std::uint32_t i=0;i<count;++i)
        accepted=accepted || !std::strcmp(peer.id,world.participants[i].id);
    ReleaseSRWLockShared(&worldLock);
    if(!accepted && said.fetch_add(1)<16)
        Log("SUPPORT sender check: %.12s is not a participant of the current world (sealed %d, %u participants)",peer.id,sealed ? 1 : 0,count);
    return accepted;
}
bool SupportParticipantAllowed(void* puid) noexcept {
    AcquireSRWLockShared(&worldLock);
    const bool frozen=worldFrozen;ReleaseSRWLockShared(&worldLock);
    if(!frozen)return true;
    EDF6CoopPeer peer;if(!PuidText(puid,peer))return false;
    AcquireSRWLockShared(&worldLock);
    bool allowed=!worldFrozen;
    for(std::uint32_t i=0;worldFrozen && i<world.participantCount;++i)
        allowed=allowed || !std::strcmp(peer.id,world.participants[i].id);
    ReleaseSRWLockShared(&worldLock);return allowed;
}
std::uint32_t GetMissionParticipants(std::uint32_t version,std::uint32_t size,EDF6AFMissionParticipants* out) noexcept {
    if(!out || version!=EDF6AF_MISSION_PARTICIPANTS_VERSION || size!=sizeof(*out))return 0;
    AcquireSRWLockShared(&worldLock);*out=world;ReleaseSRWLockShared(&worldLock);
    unsigned location=0;
    if(!ReadNativeMissionLocation(&location) || location!=4)out->ready=0;
    return 1;
}
std::uint32_t AllowMissionPlayer(std::int32_t index) noexcept {
    AcquireSRWLockShared(&worldLock);const bool frozen=worldFrozen;ReleaseSRWLockShared(&worldLock);
    if(!frozen) {
        // MissionStart runs during preload. Do not seal a leftover old-world
        // actor table before this lifetime actually starts creating players.
        if(index>=0) {AcquireSRWLockExclusive(&worldLock);worldCreationSeen=true;ReleaseSRWLockExclusive(&worldLock);}
        return 1;
    }
    EDF6CoopPeer peer{};
    const HMODULE coop=GetModuleHandleW(L"EDF6Coop.dll");
    using ResolvePlayer=std::uint32_t(__cdecl*)(std::int32_t,EDF6CoopPeer*);
    const auto resolve=coop ? reinterpret_cast<ResolvePlayer>(GetProcAddress(coop,"EDF6Coop_ResolveMissionPlayerPuid")) : nullptr;
    bool allowed=false;
    if(index>=0 && resolve && resolve(index,&peer) && PeerValid(peer)) {
        AcquireSRWLockShared(&worldLock);
        for(std::uint32_t i=0;i<world.participantCount;++i)allowed=allowed || !std::strcmp(peer.id,world.participants[i].id);
        ReleaseSRWLockShared(&worldLock);
    }
    if(!allowed)Log("SUPPORT admission: mission player %d waits until the next mission (not in sealed world)",index);
    return allowed ? 1u : 0u;
}
bool SupportMissionPlayerAllowed(int index) noexcept { return AllowMissionPlayer(index)!=0; }
bool SupportSoloHostWorld() noexcept {
    if(!InSession() || !OnlineHostOnly())return false;
    AcquireSRWLockShared(&worldLock);
    const bool solo=worldFrozen && world.ready && world.participantCount==1;
    ReleaseSRWLockShared(&worldLock);
    return solo;
}
void NoteSupportMissionPlayerCreated(int index,const ObjRef& object) noexcept {
    if(index<0 || static_cast<unsigned>(index)>=support_net::kMaxPeers || !object.obj || !object.ctrl)return;
    AcquireSRWLockExclusive(&worldLock);
    worldCreated[index]=object;worldCreationSeen=true;
    ReleaseSRWLockExclusive(&worldLock);
}
void SupportMissionReturnedToLobby() noexcept {
    blockedCause=net_notice::Down::none;   // the mission ended: nothing for the player to fix
    SuspendSupportNet(true);
    ResetPvp(); // verified native scene release, unlike a transient transport readiness loss
    AcquireSRWLockExclusive(&worldLock);
    world={};world.size=sizeof(world);worldPhase=1;worldFrozen=false;worldCreationSeen=false;
    if(worldSerial!=UINT64_MAX)world.worldEpoch=++worldSerial;
    for(auto& actor:worldCreated)actor={};
    ReleaseSRWLockExclusive(&worldLock);
}
std::uint32_t GetMissionAdmissionState(std::uint32_t version,std::uint32_t size,EDF6AFMissionAdmissionState* out) noexcept {
    if(!out || version!=EDF6AF_MISSION_ADMISSION_VERSION || size!=sizeof(*out))return 0;
    AcquireSRWLockShared(&worldLock);
    *out={};out->size=sizeof(*out);out->phase=worldPhase;out->worldEpoch=world.worldEpoch;
    const bool sealed=worldFrozen;
    out->participantCount=world.participantCount;
    std::memcpy(out->participants,world.participants,sizeof(world.participants));
    ReleaseSRWLockShared(&worldLock);
    // This verified script-owned location is available in menus before any
    // preload/configuration callback. Never infer Lobby from !ready or deaths.
    unsigned location=0;
    if(!ReadNativeMissionLocation(&location))out->phase=0;
    else if(location==2 || location==3)out->phase=1;
    else if(location==5)out->phase=2;
    else if(location==4)out->phase=sealed ? 3u : 2u;
    else out->phase=0;
    if(out->phase!=3) {out->participantCount=0;std::memset(out->participants,0,sizeof(out->participants));}
    return 1;
}
std::uint64_t SubmitPreparedSupportPlan(const SupportPlan& plan) noexcept {
    SupportNetTick();
    if(!running || !OnlineHostOnly())return 0;
    const bool dynamicDrone=plan.catalogId==support_net::kPreparedDroneCatalog && plan.count==1 &&
        (plan.units[0].resourceId==kSupportSubDroneResource || IsCarrierDroneResource(plan.units[0].resourceId));
    return session.SubmitPrepared(plan,GetTickCount64(),dynamicDrone ? support_net::PreparedKind::dynamicDrone :
        support_net::ValidPreparedTroopPlan(plan) ? support_net::PreparedKind::troops : support_net::PreparedKind::missionCrew);
}
} // namespace crew

// The transport advertises af-support/3 (EDF6AF_SUPPORT_PROTOCOL_VERSION, coop_extension_api.h) only when this production
// protocol is loaded, not merely when the room-isolation marker exists.
extern "C" __declspec(dllexport) std::uint32_t __cdecl EDF6AF_SupportProtocolVersion() noexcept { return EDF6AF_SUPPORT_PROTOCOL_VERSION; }
extern "C" __declspec(dllexport) std::uint32_t __cdecl EDF6AF_GetMissionParticipants(
    std::uint32_t version,std::uint32_t size,EDF6AFMissionParticipants* out) noexcept {
    return crew::GetMissionParticipants(version,size,out);
}
extern "C" __declspec(dllexport) std::uint32_t __cdecl EDF6AF_AllowMissionPlayer(std::int32_t index) noexcept {
    return crew::AllowMissionPlayer(index);
}
extern "C" __declspec(dllexport) void __cdecl EDF6AF_MissionPlayerCreated(std::int32_t index,const void* object,const void* ctrl) noexcept {
    crew::NoteSupportMissionPlayerCreated(index,crew::ObjRef{object,ctrl});
}
extern "C" __declspec(dllexport) std::uint32_t __cdecl EDF6AF_GetMissionAdmissionState(
    std::uint32_t version,std::uint32_t size,EDF6AFMissionAdmissionState* out) noexcept {
    return crew::GetMissionAdmissionState(version,size,out);
}
