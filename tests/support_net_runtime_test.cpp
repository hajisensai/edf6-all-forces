#define _CRT_RAND_S
// Real production bridge with an in-process implementation of the public C ABI.
// No game process, game installation, socket, or DLL entry point is used.
#include "../src/edf_layout.h"
#include "../src/coop_extension_api.h"
#include "../src/support_protocol.h"
#include "../src/fortress_aa_logic.h"
#include <deque>
#include <cstring>
#include <cstdio>
#include <cstdlib>
namespace fixture {
ULONGLONG tick=10000;
bool installed=true,ready=true,host=true,online=true,stale=false;
bool gateReady=false;
bool locationReadable=true;
unsigned location=4;
unsigned actors=0,expectedActors=0;
const char* actorPuids[4]={"host","client","host","lobby-only"};
std::uint64_t generation=1;   // the room's rosterVersion
std::uint64_t link=7;         // the peer's link generation (EDF6Coop ABI 3: per peer)
unsigned flushes=0,otherSends=0;
bool blockChannels=false;      // EDF6Coop's backlog full: a channel's message WOULD_BLOCK
unsigned spawnCount=0,destroyCount=0,sendCount=0,peerCount=0;
unsigned boundedSendCalls=0;std::uint32_t boundedSendResult=EDF6COOP_EXTENSION_SEND_ACCEPTED;
unsigned stateSendCalls=0;std::uint32_t stateSendKey=0;
unsigned commandPackets=0,commandContexts=0;
unsigned enemyControlPackets=0,enemyControlContexts=0,enemyControlResets=0,subPackets=0,subContexts=0,subResets=0;
unsigned carrierPackets=0,carrierContexts=0,carrierResets=0;bool reenterCarrier=false;
char enemyControlSender[65]{},subSender[65]{};bool enemyControlReady=false,subReady=false;
unsigned pvpPackets=0,pvpContexts=0,pvpResets=0;bool pvpReady=false;char pvpSender[65]{};
unsigned rangePlans=0,rangeValidations=0,rangeSpawns=0,rangeDestroys=0,rangeTicks=0,rangeResets=0,rangeNotices=0;
std::uint64_t rangeToken=0;
int pvpTeam=0;bool identityMismatch=false,nativeIdMissing=false;
unsigned lastSupportTeam=0,lastSupportOwner=0;
unsigned gravityPackets=0;
unsigned qmarkPackets=0,qmarkContexts=0,qmarkResets=0;std::uint32_t qmarkPeers=0;bool qmarkReady=false;
EDF6CoopPeer Peer(const char* id) { EDF6CoopPeer p{};strcpy_s(p.id,id);return p; }
// flags/key: as EDF6Coop ABI 3 delivers them (EDF6CoopExtensionMessage: bit 0 a state message, and its key).
struct Packet {
    EDF6CoopPeer sender;
    unsigned char bytes[crew::support_net::kWireSize];
    std::uint32_t flags=0,key=0;
    std::uint64_t receivedOn=0;
};
// Keep the same two identities at the same indices during promotion and demotion.
bool stablePair=false;
const char* LocalName() {return stablePair || host ? "host":"client";}
const char* RemoteName() {return stablePair || host ? "client":"host";}
std::uint64_t helloChallenge=0;
std::deque<Packet> incoming;
HMODULE WINAPI Module(LPCWSTR name) {
    if(!wcscmp(name,L"EOSSDK-Win64-Shipping.dll"))return reinterpret_cast<HMODULE>(2);
    return installed && !wcscmp(name,L"EDF6Coop.dll") ? reinterpret_cast<HMODULE>(1) : nullptr;
}
ULONGLONG WINAPI Clock() { return tick; }
FARPROC WINAPI Proc(HMODULE,LPCSTR);
}
#define GetModuleHandleW fixture::Module
#define GetTickCount64 fixture::Clock
#define GetProcAddress fixture::Proc
#include "../src/support_net.cpp"
#undef GetModuleHandleW
#undef GetTickCount64
#undef GetProcAddress
// The mission start's resets of the support session and of the room's channels, in modules.cpp kResets' order: the
// support dispatch's ResetSupportNet, then the plugin net module's plugin_net::Reset (every Channel.reset).
void MissionReset() noexcept { crew::ResetSupportNet();crew::plugin_net::Reset(); }
namespace crew {
namespace campaign { Orders CurrentOrders() noexcept { return {}; } }
Config config;
const Config& Cfg() noexcept { config.enabled=true;return config; }
bool InSession() noexcept { return fixture::online; }
bool OnlineHostOnly() noexcept { return fixture::host; }
ULONGLONG GameFrame() noexcept { return fixture::tick; }   // a frame per fixture tick: the support tick runs once each
unsigned char* PlayerHuman() noexcept { return nullptr; }   // the rescue requester lookup (no player in this fixture)
void Log(const char*,...) noexcept {}
bool ReadNativeMissionLocation(unsigned* out) noexcept { *out=fixture::location;return fixture::locationReadable; }
void ResetCommandNetwork() noexcept {}
void UpdateCommandNetwork(const CommandNetworkContext&,std::uint64_t) noexcept {++fixture::commandContexts;}
bool ReceiveCommandNetwork(std::uint32_t,const char*,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    if(size<4 || std::memcmp(bytes,"NCMD",4))return false;
    ++fixture::commandPackets;return true;
}
// The Q marks (qmark.cpp): the room's state each tick, their packets before the command and support parsers.
void UpdateQMarkNetwork(bool ready,std::uint32_t roomPeers,bool (*)(std::uint32_t,const void*,std::size_t) noexcept,std::uint64_t) noexcept {
    ++fixture::qmarkContexts;fixture::qmarkReady=ready;fixture::qmarkPeers=roomPeers;
}
bool ReceiveQMarkNetwork(std::uint32_t,const char*,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    if(size<4 || std::memcmp(bytes,"QMRK",4))return false;
    ++fixture::qmarkPackets;return true;
}
void ResetQMarkNetwork() noexcept { ++fixture::qmarkResets; }
void UpdatePvpNetwork(const CommandNetworkContext& context,std::uint64_t) noexcept {
    ++fixture::pvpContexts;fixture::pvpReady=context.ready;
}
bool ReceivePvpNetwork(std::uint32_t,const char* sender,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    if(size<4 || std::memcmp(bytes,"AFPV",4))return false;
    ++fixture::pvpPackets;strcpy_s(fixture::pvpSender,sender);return true;
}
void UpdateEnemyControlNetwork(const CommandNetworkContext& context,std::uint64_t) noexcept {
    ++fixture::enemyControlContexts;fixture::enemyControlReady=context.ready;
}
bool ReceiveEnemyControlNetwork(std::uint32_t,const char* sender,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    if(size<4 || std::memcmp(bytes,"ECTL",4))return false;
    ++fixture::enemyControlPackets;strcpy_s(fixture::enemyControlSender,sender);return true;
}
void ResetEnemyControlNetwork() noexcept {++fixture::enemyControlResets;}
void UpdateSubSupportNetwork(const CommandNetworkContext& context,std::uint64_t) noexcept {
    ++fixture::subContexts;fixture::subReady=context.ready;
}
namespace sub_support { bool Owned(const void* bytes,std::size_t size) noexcept { return size>=4 && !std::memcmp(bytes,"AFSB",4); } }
bool ReceiveSubSupportNetwork(std::uint32_t,const char* sender,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    if(size<4 || std::memcmp(bytes,"AFSB",4))return false;
    ++fixture::subPackets;strcpy_s(fixture::subSender,sender);return true;
}
void ResetSubSupportNetwork() noexcept {++fixture::subResets;}
void UpdateCarrierDroneNetwork(const CommandNetworkContext&,std::uint64_t) noexcept {++fixture::carrierContexts;}
bool ReceiveCarrierDroneNetwork(std::uint32_t,const char*,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    if(size<4 || std::memcmp(bytes,"AFDQ",4))return false;
    ++fixture::carrierPackets;
    if(fixture::reenterCarrier){fixture::tick+=1;SupportNetTick();}
    return true;
}
void ResetCarrierDroneNetwork() noexcept {++fixture::carrierResets;}
void CarrierDroneNetworkJoined(std::uint32_t) noexcept {}
// The gravity operations' and the float guns' (gravity_net.cpp, floatgun.cpp): not under test here.
// Their channels (plugin_net.h) as registered: GRVT and FGUN (the gravity one sized to the fixture's frames).
bool ReceiveGravity(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {++fixture::gravityPackets;return true;}
// Its state kinds: byte 8 is 1 (a hold); any other comes reliably only.
bool GravityTakesState(const void* bytes,std::size_t size) noexcept {return size>8 && static_cast<const unsigned char*>(bytes)[8]==1;}
plugin_net::Channel GravityNetChannel() noexcept {
    plugin_net::Channel c;c.name="gravity";c.magic=0x54565247u;c.version=0;
    c.minSize=c.maxSize=support_net::kWireSize;c.receive=&ReceiveGravity;c.takesState=&GravityTakesState;return c;
}
bool ReceiveFloatGun(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel FloatGunNetChannel() noexcept {
    plugin_net::Channel c;c.name="float guns";c.magic=0x4E554746u;c.version=1;
    c.minSize=c.maxSize=96;c.receive=&ReceiveFloatGun;return c;
}
// The players' own loaded jets (player_vehicle.cpp): PVEH, not under test here.
bool ReceivePlayerVehicle(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel PlayerVehicleNetChannel() noexcept {
    plugin_net::Channel c;c.name="player vehicles";c.magic=0x48455650u;c.version=1;
    c.minSize=16;c.maxSize=920;c.receive=&ReceivePlayerVehicle;return c;
}
// The ultimate strike's (ultimate.cpp): ULTS, not under test here.
bool ReceiveUltimate(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel UltimateNetChannel() noexcept {
    plugin_net::Channel c;c.name="ultimate";c.magic=0x53544C55u;c.version=1;
    c.minSize=c.maxSize=96;c.receive=&ReceiveUltimate;return c;
}
// The black hole call's (blackhole.cpp): BHOL, not under test here.
bool ReceiveBlackhole(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel BlackholeNetChannel() noexcept {
    plugin_net::Channel c;c.name="black hole";c.magic=0x4C4F4842u;c.version=1;
    c.minSize=c.maxSize=96;c.receive=&ReceiveBlackhole;return c;
}
// The combined arms mission's (combined_arms.cpp): AFCA, not under test here.
bool ReceiveCombinedArms(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel CombinedArmsNetChannel() noexcept {
    plugin_net::Channel c;c.name="combined_arms";c.magic=0x41434641u;c.version=1;
    c.minSize=11;c.maxSize=1024;c.receive=&ReceiveCombinedArms;return c;
}
plugin_net::Channel FortressAAChannel() noexcept {
    plugin_net::Channel c{};c.name="fortress AA";c.magic=fortaa::kMagic;c.version=fortaa::kVersion;
    c.minSize=12;c.receive=&ReceiveCombinedArms;
    c.takesState=[](const void*,std::size_t) noexcept {return true;};
    return c;
}
plugin_net::Channel disc::Channel() noexcept {
    plugin_net::Channel c;c.name="shared disc";c.magic=0x44434641u;c.version=2;
    c.minSize=13;c.maxSize=1020;c.receive=&ReceiveCombinedArms;return c;
}
// The barrages' (barrage.cpp): BRGS, not under test here.
bool ReceiveBarrage(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel FootFuzeNetChannel() noexcept {
    plugin_net::Channel c;c.name="infantry fuze";c.magic=0x5A464649u;c.version=1;
    c.minSize=c.maxSize=68;c.receive=&ReceiveBarrage;return c;
}
plugin_net::Channel BarrageNetChannel() noexcept {
    plugin_net::Channel c;c.name="barrage";c.magic=0x53475242u;c.version=1;
    c.minSize=c.maxSize=80;c.receive=&ReceiveBarrage;return c;
}
// The support pt's (support_points.cpp): SPTS for every peer, not under test here.
bool ReceiveSupportPoints(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel SupportPointsNetChannel() noexcept {
    plugin_net::Channel c;c.name="support pt";c.magic=0x53545053u;c.version=1;
    c.minSize=c.maxSize=56;c.receive=&ReceiveSupportPoints;return c;
}
// A registered jet's engine lever (jet_lever_net.cpp): AFJL states, not under test here.
bool ReceiveJetLever(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
bool JetLeverState(const void*,std::size_t) noexcept {return true;}
plugin_net::Channel JetLeverNetChannel() noexcept {
    plugin_net::Channel c;c.name="jet lever";c.magic=0x4C4A4641u;c.version=1;
    c.minSize=c.maxSize=44;c.receive=&ReceiveJetLever;c.takesState=&JetLeverState;return c;
}
// The aura trucks (aura.cpp): AFAU states, not under test here.
bool ReceiveAura(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
bool AuraState(const void*,std::size_t) noexcept {return true;}
plugin_net::Channel AuraNetChannel() noexcept {
    plugin_net::Channel c;c.name="aura vehicles";c.magic=0x55414641u;c.version=1;
    c.minSize=c.maxSize=409;c.receive=&ReceiveAura;c.takesState=&AuraState;return c;
}
// The Vehicler's logistics (vehicler_logistics.cpp): ZWLG messages, not under test here.
bool ReceiveVehiclerLogistics(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel VehiclerLogisticsNetChannel() noexcept {
    plugin_net::Channel c;c.name="vehicler logistics";c.magic=0x474C575Au;c.version=1;
    c.minSize=80;c.maxSize=152;c.receive=&ReceiveVehiclerLogistics;return c;
}
// The RuneBlade's arms (runeblade_melee.cpp): ZWRM messages, not under test here.
bool ReceiveRuneBladeMelee(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel RuneBladeMeleeNetChannel() noexcept {
    plugin_net::Channel c;c.name="runeblade melee";c.magic=0x4D52575Au;c.version=1;
    c.minSize=c.maxSize=96;c.receive=&ReceiveRuneBladeMelee;return c;
}
// The Rune Blade's ether and step state (runeblade.cpp): ZWRB messages, not under test here.
bool ReceiveRuneBlade(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel RuneBladeNetChannel() noexcept {
    plugin_net::Channel c;c.name="runeblade";c.magic=0x4252575Au;c.version=1;
    c.minSize=c.maxSize=48;c.receive=&ReceiveRuneBlade;return c;
}
// The VZ-9's gun ring (zw_ringgun.cpp): ZWRG messages, not under test here.
bool ReceiveZwRingGun(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel ZwRingGunNetChannel() noexcept {
    plugin_net::Channel c;c.name="zw ring gun";c.magic=0x4752575Au;c.version=1;
    c.minSize=c.maxSize=80;c.receive=&ReceiveZwRingGun;return c;
}
// The terrain destruction's craters (terrain_destruct.cpp): TDIG messages, not under test here.
bool ReceiveTerrainDestruct(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel BuildingNetChannel() noexcept {
    plugin_net::Channel c;c.name="building structure";c.magic=0x444c5542;c.version=1;
    c.minSize=32;c.maxSize=1024;c.receive=&ReceiveTerrainDestruct;return c;
}
namespace voxel {
plugin_net::Channel VoxelNetChannel() noexcept {
    plugin_net::Channel c;c.name="voxel";c.magic=0x42584F56u;c.version=1;
    c.minSize=16;c.maxSize=1024;c.receive=&ReceiveTerrainDestruct;return c;
}
}
plugin_net::Channel TerrainDestructNetChannel() noexcept {
    plugin_net::Channel c;c.name="terrain destruct";c.magic=0x47494454u;c.version=2;
    c.minSize=24;c.maxSize=1024;c.receive=&ReceiveTerrainDestruct;return c;
}
// The container airdrop's releases (airdrop.cpp): AFAD messages, not under test here.
bool ReceiveAirdropRelease(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel AirdropNetChannel() noexcept {
    plugin_net::Channel c;c.name="airdrop";c.magic=0x44414641u;c.version=1;
    c.minSize=c.maxSize=64;c.receive=&ReceiveAirdropRelease;return c;
}
// The drill transport's bore down (support_arrival.cpp): ARRV messages, not under test here.
bool ReceiveArrivalSink(std::uint32_t,const char*,const void*,std::size_t,std::uint64_t) noexcept {return true;}
plugin_net::Channel ArrivalNetChannel() noexcept {
    plugin_net::Channel c;c.name="arrival";c.magic=0x56525241u;c.version=1;
    c.minSize=c.maxSize=41;c.receive=&ReceiveArrivalSink;return c;
}
void ResetPvpNetwork() noexcept { ++fixture::pvpResets; }
void ResetPvp() noexcept { ResetPvpNetwork(); }
int PvpSupportTeam(const char*) noexcept {return fixture::pvpTeam;}
bool PvpValidateSupportPlan(const support_net::Plan& plan) noexcept {
    return fixture::pvpTeam>=0 && plan.team==static_cast<unsigned>(fixture::pvpTeam);
}
bool ReadNativeObjectId(const unsigned char* object,unsigned char* id) noexcept {
    if(fixture::nativeIdMissing)return false;
    for(unsigned i=0;i<fixture::actors;++i)if(object==reinterpret_cast<const unsigned char*>(fixture::actorPuids[i])) {
        std::memset(id,0,32);id[0]=static_cast<unsigned char>(0x40+i);return true;
    }
    return false;
}
// A player requester (net_object_ref.h) names its mission slot: the actor of that index here, unless the fixture hides it.
bool ResolveMarkIdentities(const unsigned char* marker,const unsigned char*,MarkIdentities* out) noexcept {
    int slot=-1;
    if(marker && netref::IsPlayer(marker,&slot)) {
        if(!out || fixture::nativeIdMissing || slot>=static_cast<int>(fixture::actors))return false;
    } else if(!marker || !out || marker[0]<0x40 || marker[0]>=0x40+fixture::actors)return false;
    const unsigned i=slot>=0 ? static_cast<unsigned>(slot) : marker[0]-0x40u;
    *out={};out->player={fixture::actorPuids[i],reinterpret_cast<const void*>(static_cast<std::uintptr_t>(i+100))};
    out->slot=static_cast<int>(i);out->puid=const_cast<char*>(fixture::identityMismatch ? "wrong-member" : fixture::actorPuids[i]);
    return true;
}
bool PlayerRequesterOf(const ObjRef&,unsigned char out[32]) noexcept {std::memset(out,0,32);return false;}
// The native spawn functions are isolated below the bridge. Their production descriptor/plan contract still runs,
// so this fixture verifies the real bridge routes only the reserved catalog through all range callbacks.
support_net::PlanResult PlanRangeEnemy(std::uint32_t catalog,const float* at,std::uint64_t descriptor,support_net::Plan* out) noexcept {
    ++fixture::rangePlans;
    const int row=debugspawn::NetworkRow(descriptor);
    float matrix[16]{};matrix[0]=matrix[5]=matrix[10]=matrix[15]=1;
    for(unsigned i=0;i<3;++i)matrix[12+i]=at[i];
    return catalog==debugspawn::kNetworkCatalog && debugspawn::BuildNetworkPlan(row,matrix,out) ?
        support_net::PlanResult::ready : support_net::PlanResult::refused;
}
// npc_arms.h: this player's soldier weapons (none here) and their loads (all here).
void LocalRequesterArms(support_net::RequesterArms* out) noexcept {*out=support_net::RequesterArms{};}
void CommanderRequesterArms(const unsigned char*,int,support_net::RequesterArms* out) noexcept {*out=support_net::RequesterArms{};}
support_net::PlanResult NpcArmsLoaded(const support_net::Plan&) noexcept {return support_net::PlanResult::ready;}
support_net::PlanResult PrepareRangeEnemy(const support_net::Plan& plan) noexcept {
    return debugspawn::NetworkPlanRow(plan)>=0 ? support_net::PlanResult::ready : support_net::PlanResult::refused;
}
bool ValidateRangeEnemy(const support_net::Plan& plan) noexcept {
    ++fixture::rangeValidations;return debugspawn::NetworkPlanRow(plan)>=0;
}
bool SpawnRangeEnemy(std::uint64_t token,const support_net::Plan&,bool) noexcept {
    fixture::rangeToken=token;++fixture::rangeSpawns;return true;
}
void DestroyRangeEnemy(std::uint64_t token) noexcept {
    if(token && token==fixture::rangeToken){++fixture::rangeDestroys;fixture::rangeToken=0;}
}
void RangeEnemyNetworkTick() noexcept { ++fixture::rangeTicks; }
void ResetRangeEnemyNetwork() noexcept { ++fixture::rangeResets;fixture::rangeToken=0; }
bool RangeEnemyRequestNotice(std::uint32_t,support_net::RequestStatus) noexcept { ++fixture::rangeNotices;return false; }
// A PvP member's unit (kPvpUnitCatalog) is planned by debug_spawn.cpp only for a committed member: refused here.
support_net::PlanResult PlanPvpUnit(const char*,const float*,std::uint64_t,support_net::Plan*) noexcept {
    return support_net::PlanResult::refused;
}
}
namespace fixture {
using namespace crew::support_net;
static_assert(sizeof(Packet::bytes)==kWireSize,"a test packet holds one support message");
int checks=0;
void Check(bool ok,const char* why) { ++checks;if(!ok){std::fprintf(stderr,"FAIL: %s\n",why);std::exit(1);} }
std::uint32_t EDF6COOP_CALL Room(EDF6CoopRoomStatus* out) {
    Check(out && out->size==sizeof(*out),"room() gets its size");
    out->ready=ready;out->isHost=host;out->rosterVersion=generation;out->worldEpoch=1;out->peerCount=peerCount;
    out->local=Peer(LocalName());out->host=Peer(host ? LocalName():RemoteName());return 1;
}
std::uint32_t EDF6COOP_CALL PeerAt(std::uint64_t roster,std::uint32_t index,EDF6CoopPeerStatus* out) {
    if(roster!=generation || index>=peerCount || stale)return 0;
    out->state=EDF6COOP_PEER_READY;out->generation=link;out->id=Peer(RemoteName());return 1;
}
// Every reliable message: the support protocol's (counted in sendCount), enemy control's bounded one (its limits), a
// channel's.
std::uint32_t EDF6COOP_CALL Send(std::uint64_t expected,const EDF6CoopPeer* target,std::uint32_t lane,const void* bytes,
                                 std::uint32_t size,std::uint32_t byteLimit,std::uint32_t packetLimit) {
    Check(expected==link && target && !std::strcmp(target->id,RemoteName()),"send binds the peer and its link generation");
    Check(lane<EDF6COOP_EXTENSION_LANES,"send names a lane");
    if(byteLimit || packetLimit) {
        Check(bytes && size==4 && byteLimit==768*1024 && packetLimit==768,"bounded send forwards the caller's real SDK ceilings exactly");
        ++boundedSendCalls;return boundedSendResult;
    }
    Message m;
    if(Decode(bytes,size,m)) {
        Check(lane==crew::plugin_net::laneSupport,"the support protocol on its lane");++sendCount;
        if(m.kind==Kind::hello)helloChallenge=m.challenge;
    }
    else if(blockChannels)return EDF6COOP_EXTENSION_SEND_WOULD_BLOCK;
    else ++otherSends;
    return EDF6COOP_EXTENSION_SEND_ACCEPTED;
}
std::uint32_t EDF6COOP_CALL Broadcast(std::uint64_t,std::uint32_t,const void*,std::uint32_t,std::uint32_t,std::uint32_t) {
    Check(false,"the plugin sends per peer (its sessions are per peer), never EDF6Coop's broadcast");return 0;
}
std::uint32_t EDF6COOP_CALL SendState(std::uint64_t expected,const EDF6CoopPeer* target,std::uint32_t key,const void* bytes,std::uint32_t size) {
    Check(expected==link && target && !std::strcmp(target->id,"client"),"a state message binds the peer and its link generation");
    Check(bytes && size && size<=EDF6COOP_EXTENSION_MAX_PAYLOAD && key,"a state message carries its key and payload");
    ++stateSendCalls;stateSendKey=key;return EDF6COOP_EXTENSION_STATE_SENT;
}
unsigned batchPolls=0;
std::uint32_t EDF6COOP_CALL Poll(std::uint64_t roster,EDF6CoopExtensionMessage* items,std::uint32_t most,void* buffer,
                                 std::uint32_t bytes,std::uint32_t* out) {
    Check(roster==generation,"poll bound to the observed rosterVersion");
    ++batchPolls;*out=0;
    while(*out<most && !incoming.empty() && (*out+1)*kWireSize<=bytes) {
        // Coop names a sender only by its roster index: one outside the roster never reaches the plugin.
        if(std::strcmp(incoming.front().sender.id,RemoteName()) || peerCount!=1){incoming.pop_front();continue;}
        const auto& packet=incoming.front();
        items[*out]={0,*out*kWireSize,kWireSize,packet.flags,packet.key,0,packet.receivedOn ? packet.receivedOn : link};
        std::memcpy(static_cast<unsigned char*>(buffer)+*out*kWireSize,incoming.front().bytes,kWireSize);
        incoming.pop_front();++*out;
    }
    return 1;
}
std::uint32_t EDF6COOP_CALL Events(EDF6CoopPeerEvent*,std::uint32_t,std::uint32_t* count) { *count=0;return 1; }
std::uint32_t EDF6COOP_CALL Flush() { ++flushes;return 1; }
std::uint32_t EDF6COOP_CALL Api(std::uint32_t version,std::uint32_t size,EDF6CoopExtensionApi* out) {
    if(version!=EDF6COOP_EXTENSION_VERSION || size!=sizeof(*out))return 0;
    *out={sizeof(*out),EDF6COOP_EXTENSION_VERSION,&Room,&PeerAt,&Send,&Broadcast,&SendState,&Poll,&Events,&Flush};return 1;
}
int __cdecl PuidToString(void* id,char* out,std::int32_t* length) {
    const char* text=static_cast<const char*>(id);const auto needed=static_cast<std::int32_t>(std::strlen(text)+1);
    if(*length<needed)return 1;std::memcpy(out,text,needed);*length=needed;return 0;
}
std::uint32_t __cdecl ResolvePlayer(std::int32_t index,EDF6CoopPeer* out) {
    if(index<0 || index>2)return 0;*out=Peer(index==0 ? "host" : index==1 ? "client" : "lobby-only");return 1;
}
std::uint32_t __cdecl TransportGateReady() { return 1; }
FARPROC WINAPI Proc(HMODULE,LPCSTR name) {
    if(!std::strcmp(name,"EDF6CoopGetExtensionApi"))return reinterpret_cast<FARPROC>(&Api);
    if(!std::strcmp(name,"EOS_ProductUserId_ToString"))return reinterpret_cast<FARPROC>(&PuidToString);
    if(!std::strcmp(name,"EDF6Coop_ResolveMissionPlayerPuid"))return reinterpret_cast<FARPROC>(&ResolvePlayer);
    if(!std::strcmp(name,"EDF6Coop_MissionAdmissionReady"))return reinterpret_cast<FARPROC>(&TransportGateReady);
    return nullptr;
}
bool Participants(void** out,std::uint32_t capacity,std::uint32_t* count,std::uint32_t* expected) noexcept {
    if(actors>capacity)return false;
    for(unsigned i=0;i<actors;++i)out[i]=const_cast<char*>(actorPuids[i]);
    *count=actors;*expected=expectedActors;return true;
}
bool AdmissionReady() noexcept { return gateReady; }
bool CreationsMatch(const crew::ObjRef* created,std::uint32_t count) noexcept {
    for(std::uint32_t i=0;i<count;++i)if(created[i].obj!=actorPuids[i] ||
        created[i].ctrl!=reinterpret_cast<const void*>(static_cast<std::uintptr_t>(i+100)))return false;
    return count==actors;
}
void NoteCreations() {
    for(unsigned i=0;i<actors;++i)EDF6AF_MissionPlayerCreated(static_cast<int>(i),actorPuids[i],
        reinterpret_cast<const void*>(static_cast<std::uintptr_t>(i+100)));
}
PlanResult PlanCall(std::uint32_t id,const float* target,std::uint64_t,Plan* plan) noexcept {
    *plan={};plan->catalogId=id;plan->count=1;std::memcpy(plan->target,target,12);
    auto& u=plan->units[0];u.resourceId=1;u.matrix[0]=u.matrix[5]=u.matrix[10]=u.matrix[15]=1;return PlanResult::ready;
}
bool Validate(const Plan& p) noexcept { return p.count==1 && (p.units[0].resourceId==1 ||
    (p.catalogId==kPreparedDroneCatalog && (p.units[0].resourceId==crew::kSupportSubDroneResource || crew::IsCarrierDroneResource(p.units[0].resourceId)))); }
bool Spawn(std::uint64_t,const Plan& plan,bool remote) noexcept {
    Check(!remote,"host native spawn callback authority");++spawnCount;
    // A player requester's slot as 0x40+slot (the actor's NativeNetId stand-in), a prepared child's owner byte as it came.
    int slot=-1;
    lastSupportTeam=plan.team;lastSupportOwner=crew::netref::IsPlayer(plan.requester,&slot) ? 0x40+slot : plan.requester[0];return true;
}
void Destroy(std::uint64_t) noexcept { ++destroyCount; }
bool Derive(std::uint32_t ordinal,unsigned char* bytes) noexcept { std::memset(bytes,0,32);bytes[12]=5;std::memcpy(bytes+4,&ordinal,4);return true; }
void Step() { tick+=100;crew::SupportNetTick(); }
// The player's notice of a channel that does not come up (support_net_notice.h): which machine lacks what, after the
// transport's own blips (kAfterMs), never while it is up or offline.
void Notices() {
    using crew::net_notice::kAfterMs;
    wchar_t text[200]{};
    MissionReset();
    installed=true;online=true;gateReady=true;host=true;ready=false;
    for(std::uint64_t t=0;t<kAfterMs/2;t+=100)Step();
    Check(!crew::SupportNetNotice(text,200),"a room not ready a moment (a blip) says nothing");
    for(std::uint64_t t=0;t<kAfterMs;t+=100)Step();
    // Compared through EDF_TR: the fixture runs in the machine's UI language.
    Check(crew::SupportNetNotice(text,200) && !std::wcscmp(text,EDF_TR(L"联机通道未就绪：正在等所有成员载入本局任务")),
          "the host's room not ready: the host is told it waits for the members");
    MissionReset();host=false;
    for(std::uint64_t t=0;t<2*kAfterMs;t+=100)Step();
    Check(crew::SupportNetNotice(text,200) && !std::wcscmp(text,EDF_TR(L"联机通道未就绪：正在等房主与全员载入本局任务")),"a guest: told it waits for the host and the others");
    ready=true;host=true;Step();
    Check(!crew::SupportNetNotice(text,200),"the room up: no notice");
    crew::SupportMissionReturnedToLobby();   // the mission ended: blocked until the next one, nobody left the room
    for(std::uint64_t t=0;t<2*kAfterMs;t+=100)Step();
    Check(!crew::SupportNetNotice(text,200),"back in the lobby: no \"a member left or joined\" notice");
    MissionReset();installed=false;
    for(std::uint64_t t=0;t<2*kAfterMs;t+=100)Step();
    Check(crew::SupportNetNotice(text,200) && !std::wcscmp(text,EDF_TR(L"联机功能不可用：本机没有加载 EDF6Coop（每位成员都要安装 EDF6Coop 2.11.0 或更新版本）")),"no EDF6Coop here: this machine's lack said");
    online=false;Step();
    Check(!crew::SupportNetNotice(text,200),"offline: no notice");
    installed=true;online=true;MissionReset();
}
// A sealed mission cannot reinterpret a transaction's peer indexes or
// swap its authority. A transport blip may only resume the same roles.
void HostChange() {
    stablePair=true;installed=online=ready=host=gateReady=true;peerCount=1;
    ++generation;++link;tick+=1000;
    crew::ConfigureSupportNet({&PlanCall,&Validate,&Spawn,&Destroy,&Derive});
    const auto inject=[](const Message& msg,std::uint64_t receivedOn=0) {
        Packet p{};p.sender=Peer(RemoteName());p.receivedOn=receivedOn;
        Check(Encode(msg,p.bytes,sizeof p.bytes),"host-change fixture encodes actual support message");
        incoming.push_back(p);
    };
    Message hello;hello.kind=Kind::hello;hello.request=1;hello.challenge=123;
    inject(hello);Step();
    Check(crew::session.RoomReady() && crew::plugin_net::Host(),"initial host handshake");
    blockChannels=true;
    Check(crew::SendCommand(1,"NCMDxxxx",8) && crew::outbox.Count()==1,"old host has a blocked outbound message");
    blockChannels=false;
    const auto sent=otherSends;
    host=false;++generation;++link;Step();
    Check(!crew::running && crew::blockedUntilMission && !crew::plugin_net::Ready() &&
          !crew::outbox.Count() && otherSends==sent,"demotion closes the old authority without flushing into the new room");
    const auto polls=batchPolls;
    Step();Check(batchPolls==polls,"the sealed mission no longer drains the old room");

    MissionReset();++generation;tick+=1000;helloChallenge=0;Step();
    Check(helloChallenge && !crew::plugin_net::Ready(),"new mission guest waits for this handshake");
    Message welcome;welcome.kind=Kind::welcome;welcome.challenge=helloChallenge;welcome.epoch=200;
    welcome.request=1;welcome.ok=1;
    inject(welcome,link-1);Step();
    Check(!crew::session.Up() && !crew::plugin_net::Ready(),"welcome on a retired link is not a guest handshake");
    inject(welcome);Step();
    Check(crew::session.RoomReady() && !crew::plugin_net::Host() && crew::plugin_net::HostPeer()==1,
          "a fresh mission activates the new host's guest");
    const auto previousWelcome=welcome;
    ready=false;Step();ready=true;tick+=1000;Step();
    Check(helloChallenge!=previousWelcome.challenge && !crew::blockedUntilMission,
          "a same-role transport interruption can resume with a fresh challenge");
    inject(previousWelcome);Step();
    Check(!crew::session.Up(),"late welcome from before suspension does not select a room");
    welcome.challenge=helloChallenge;inject(welcome);Step();
    Check(crew::session.RoomReady() && crew::session.Epoch()==welcome.epoch,"the guest can rejoin its original epoch");
    host=true;++generation;++link;Step();
    Check(!crew::running && crew::blockedUntilMission && !crew::plugin_net::Ready(),
          "guest promotion cannot reuse its old host's transaction ledger");

    MissionReset();++generation;tick+=1000;inject(welcome);Step();
    const auto newEpoch=crew::session.Epoch();
    Check(crew::plugin_net::Host() && newEpoch && newEpoch!=welcome.epoch && !crew::session.RoomReady(),
          "late former-host welcome cannot activate a new host's peer");
    inject(hello);Step();
    Check(crew::session.RoomReady() && crew::session.Epoch()==newEpoch,"fresh peer handshake releases the promoted host");
    MissionReset();stablePair=false;peerCount=0;
    Check(!crew::running && !crew::session.Epoch() && !crew::plugin_net::Ready() && !crew::outbox.Count(),
          "the room's handshake and outbound queue vanish together");

    // In contrast to a transport pause, the explicit mission reset owns
    // the native transaction teardown. Reusing its first plan must not
    // let a late local failure for the old token cancel the new child.
    ++generation;Step();
    Plan child{};child.catalogId=kPreparedDroneCatalog;child.count=1;crew::netref::MakePlayer(0,child.requester);
    auto& unit=child.units[0];unit.resourceId=crew::kSupportSubDroneResource;unit.variant=99;
    unit.matrix[0]=unit.matrix[5]=unit.matrix[10]=unit.matrix[15]=1;
    const auto old=crew::SubmitPreparedSupportPlan(child);Step();
    Check(old && crew::SupportTransactionActive(old),"fixture has an activated native child before leaving");
    const auto destroyed=destroyCount;
    crew::SupportMissionReturnedToLobby();Step();
    Check(crew::SupportNetShut() && !crew::SupportRequestsOpen() && !crew::SubmitPreparedSupportPlan(child),
          "the lobby is not a resumed support mission");
    MissionReset();++generation;Step();
    Check(destroyCount==destroyed+1 && !crew::SupportTransactionActive(old),"next mission retired the old child exactly once");
    const auto next=crew::SubmitPreparedSupportPlan(child);Step();
    crew::ReportSupportFailure(old);
    Check(next && next!=old && crew::SupportTransactionActive(next) && destroyCount==destroyed+1,
          "an old-world rollback cannot cancel a new child with the same plan");
    MissionReset();
}
void WorldParticipants() {
    installed=true;online=true;ready=false;actors=2;expectedActors=3;gateReady=false;
    crew::ConfigureSupportNet({&PlanCall,&Validate,&Spawn,&Destroy,&Derive,&Participants,&AdmissionReady,&CreationsMatch});
    EDF6AFMissionParticipants state{};
    gateReady=true;actors=3;Step();EDF6AF_GetMissionParticipants(1,sizeof(state),&state);
    Check(!state.ready,"preload cannot seal leftover actors before player creation begins");
    gateReady=false;actors=2;
    Check(crew::SupportMissionPlayerAllowed(2),"initial mission creation remains allowed before roster seal");
    Step();Check(EDF6AF_GetMissionParticipants(1,sizeof(state),&state) && !state.ready,"unverified native admission gate cannot publish ready world");
    gateReady=true;tick+=300;Step();EDF6AF_GetMissionParticipants(1,sizeof(state),&state);
    Check(!state.ready,"partial player construction cannot become ACK quorum");
    actors=3;tick+=300;Step();EDF6AF_GetMissionParticipants(1,sizeof(state),&state);
    Check(!state.ready,"creation attempt alone cannot seal old world actors");
    NoteCreations();tick+=300;Step();EDF6AF_GetMissionParticipants(1,sizeof(state),&state);
    Check(state.ready && state.participantCount==2 && !std::strcmp(state.participants[0].id,"client"),"complete native world deduplicates split-screen PUIDs");
    Check(crew::SupportCommandRequesterMatches(const_cast<char*>(actorPuids[1]),"client"),"command authentication accepts native PUID of an admitted world player");
    Check(!crew::SupportCommandRequesterMatches(const_cast<char*>(actorPuids[1]),"host"),"command authentication cannot borrow another transport identity");
    Check(!crew::SupportCommandRequesterMatches(const_cast<char*>(actorPuids[3]),"lobby-only"),"lobby-only identity cannot issue world commands");
    const auto epoch=state.worldEpoch;
    Check(crew::SupportMissionPlayerAllowed(0) && crew::SupportMissionPlayerAllowed(1),"existing mission players may respawn");
    Check(!crew::SupportMissionPlayerAllowed(2),"lobby-only player cannot enter sealed current world");
    Check(!crew::SupportMissionPlayerAllowed(99),"failed pre-create identity read fails closed");
    actors=0;tick+=300;Step();EDF6AF_GetMissionParticipants(1,sizeof(state),&state);
    Check(state.ready && state.participantCount==2 && state.worldEpoch==epoch,"death/removal observations cannot redefine frozen quorum");
    EDF6AFMissionAdmissionState policy{};
    Check(EDF6AF_GetMissionAdmissionState(1,sizeof(policy),&policy) && policy.phase==3 && policy.participantCount==2,
        "host admission policy exposes sealed world independently of transport readiness");
    location=5;EDF6AF_GetMissionAdmissionState(1,sizeof(policy),&policy);
    Check(policy.phase==2 && !policy.participantCount,"native loading cannot leak previous sealed roster");
    location=3;EDF6AF_GetMissionAdmissionState(1,sizeof(policy),&policy);
    Check(policy.phase==1 && !policy.participantCount,"verified native MENU_ROOM yields lobby before another preload");
    EDF6AF_GetMissionParticipants(1,sizeof(state),&state);Check(!state.ready,"room menu is not an active mission quorum");
    locationReadable=false;EDF6AF_GetMissionAdmissionState(1,sizeof(policy),&policy);
    Check(policy.phase==0,"native phase read failure is unknown, never lobby");
    locationReadable=true;location=4;
    Check(!EDF6AF_GetMissionParticipants(2,sizeof(state),&state),"world snapshot ABI rejects unsupported version");
    MissionReset();actors=4;expectedActors=4;crew::SupportMissionPlayerAllowed(0);
    NoteCreations();
    tick+=300;Step();EDF6AF_GetMissionParticipants(1,sizeof(state),&state);
    Check(state.ready && state.participantCount==3 && state.worldEpoch!=epoch && crew::SupportMissionPlayerAllowed(2),
        "next explicit mission admits prior lobby-only player into new frozen world");
    crew::SupportMissionReturnedToLobby();location=3;EDF6AF_GetMissionAdmissionState(1,sizeof(policy),&policy);
    Check(policy.phase==1 && !policy.participantCount && policy.worldEpoch!=state.worldEpoch,
        "only explicit verified lobby notification clears sealed admission policy");
    MissionReset();
}
}
int main() {
    using namespace fixture;
    EDF6AFMissionAdmissionState initial{};location=3;
    Check(EDF6AF_GetMissionAdmissionState(1,sizeof(initial),&initial) && initial.phase==1 && initial.worldEpoch,
        "initial native lobby is visible before dispatcher preload configuration");location=4;
    actors=expectedActors=1;gateReady=true;
    crew::ConfigureSupportNet({&PlanCall,&Validate,&Spawn,&Destroy,&Derive,&Participants,&AdmissionReady,&CreationsMatch});
    NoteCreations();Step(); // a real sealed native actor/PUID, independent of lobby order
    wchar_t note[256]{};const float at[3]={0,1,2};
    Check(crew::SubmitSupportRequest(1,at,note,256),"production dynamic ABI accepts host request");Step();
    Check(spawnCount==1,"production frame runs planner and native callback");
    Check(lastSupportOwner==0x40 && lastSupportTeam==0,"mode-off support caches the authenticated native requester with stock team zero");
    pvpTeam=1;tick+=2100;
    Check(crew::SubmitSupportRequest(1,at,note,256),"committed PVP owner can request support");Step();
    Check(spawnCount==2 && lastSupportTeam==1 && lastSupportOwner==0x40,"PVP support carries the real requester's committed team to the plan");
    Plan probed{};pvpTeam=-1;
    Check(crew::PlanForRequester(0,1,at,0,&probed)==PlanResult::refused,"pending PVP transition refuses support instead of choosing team two");
    pvpTeam=1;identityMismatch=true;
    Check(crew::PlanForRequester(0,1,at,0,&probed)==PlanResult::refused,"native requester PUID must match authenticated local sender and sealed world");
    identityMismatch=false;nativeIdMissing=true;
    Check(crew::PlanForRequester(0,1,at,0,&probed)==PlanResult::refused,"a requester whose mission slot finds no player never drops back to stock-team PVP support");
    nativeIdMissing=false;pvpTeam=0;
    const unsigned before=destroyCount;
    ready=false;Step();Check(destroyCount==before && crew::SupportTransactionActive(1),"not-ready snapshot preserves delivered actors and activation");
    ready=true;generation++;Step();Check(!crew::SubmitSupportRequest(1,at,note,256),"restored link does not silently reopen a changed participant epoch");
    MissionReset();Check(destroyCount>before,"explicit mission reset owns actor teardown");
    generation++;peerCount=1;stale=true;Step();
    Check(!crew::SubmitSupportRequest(1,at,note,256),"peer roster changed during snapshot fails closed");
    stale=false;generation++;Step();
    Message hello;hello.kind=Kind::hello;hello.challenge=9;hello.request=1;
    Packet packet{};packet.sender=Peer("intruder");Check(Encode(hello,packet.bytes,sizeof(packet.bytes)),"encode handshake");
    incoming.push_back(packet);Step();Check(sendCount==0,"unknown authenticated sender absent from roster cannot handshake");
    packet.sender=Peer("client");incoming.push_back(packet);Step();Check(sendCount==1,"roster peer receives welcome");
    static_assert(sizeof(EDF6CoopExtensionApi)==72,"EDF6Coop extension ABI 3: room, peer, send, broadcast, sendState, poll, pollEvents, flush");
    static_assert(sizeof(EDF6CoopExtensionMessage)==32,"EDF6Coop extension ABI 3: peer, offset, bytes, flags, key, lane, generation");
    const unsigned char flowPayload[4]={'E','C','T','L'};
    for(auto status:{EDF6COOP_EXTENSION_SEND_ACCEPTED,EDF6COOP_EXTENSION_SEND_WOULD_BLOCK,EDF6COOP_EXTENSION_SEND_UNAVAILABLE}) {
        boundedSendResult=status;Check(crew::TrySendCommand(1,flowPayload,sizeof(flowPayload),768*1024,768)==status,"production wrapper retains all three SDK outcomes");
    }
    Check(boundedSendCalls==3 && crew::running && crew::roomStatus.rosterVersion==generation,"wouldBlock never changes the room or consumes the ordinary support sender");
    Check(crew::TrySendCommand(2,flowPayload,sizeof(flowPayload),768*1024,768)==EDF6COOP_EXTENSION_SEND_UNAVAILABLE && boundedSendCalls==3,
          "a peer outside the roster: unavailable, never sent");
    // A WOULD_BLOCK of an ordinary channel message: kept, sent again at the next frame's start, in order (net_outbox.h).
    {const unsigned others=otherSends,flushesBefore=flushes;
     Check(crew::SendCommand(1,"NCMDxxxx",8) && otherSends==others+1,"a channel message goes out through send");
     blockChannels=true;
     Check(crew::SendCommand(1,"NCMDyyyy",8) && otherSends==others+1 && crew::outbox.Count()==1,"WOULD_BLOCK: taken, kept");
     Check(crew::SendCommand(1,"NCMDzzzz",8) && crew::outbox.Count()==2,"one after it waits behind it");
     blockChannels=false;
     Step();Check(otherSends==others+3 && !crew::outbox.Count() && crew::running,"sent at the next frame, no fault");
     Check(flushes==flushesBefore+1,"one flush a frame, at its end");}

    auto commandPacket=packet;std::memcpy(commandPacket.bytes,"NCMD",4);incoming.push_back(commandPacket);Step();
    Check(commandPackets==1 && commandContexts>0 && sendCount==1,"shared extension poll routes command packets once without consuming a support message");
    auto markPacket=packet;std::memcpy(markPacket.bytes,"QMRK",4);incoming.push_back(markPacket);Step();
    Check(qmarkPackets==1 && commandPackets==1 && sendCount==1,"a Q mark packet goes to qmark.cpp alone");
    Check(qmarkContexts>0 && qmarkReady && qmarkPeers==1,"the Q marks get the room (ready, its peers) each tick");
    auto pvpPacket=packet;std::memcpy(pvpPacket.bytes,"AFPV",4);incoming.push_back(pvpPacket);Step();
    Check(pvpPackets==1 && commandPackets==1 && qmarkPackets==1 && !std::strcmp(pvpSender,"client"),
        "PVP receives the shared poll's authenticated sender exactly once without reaching other parsers");
    Check(pvpContexts>0 && pvpReady,"PVP receives the ready sealed-world context");
    auto enemyControlPacket=packet;std::memcpy(enemyControlPacket.bytes,"ECTL",4);incoming.push_back(enemyControlPacket);Step();
    Check(enemyControlPackets==1 && !std::strcmp(enemyControlSender,"client") && commandPackets==1 && pvpPackets==1,
        "enemy control receives the sole poll's authenticated sender exactly once");
    Check(enemyControlContexts>0 && enemyControlReady,"enemy control receives the ready support epoch context");
    auto subPacket=packet;std::memcpy(subPacket.bytes,"AFSB",4);incoming.push_back(subPacket);Step();
    Check(subPackets==1 && !std::strcmp(subSender,"client") && enemyControlPackets==1 && pvpPackets==1,
        "submarine subsystem state receives only its own shared-poll datagram");
    Check(subContexts>0 && subReady,"submarine state receives the ready support epoch context");
    auto carrierPacket=packet;std::memcpy(carrierPacket.bytes,"AFDQ",4);incoming.push_back(carrierPacket);
    reenterCarrier=true;const auto carrierContextsBefore=carrierContexts;Step();reenterCarrier=false;
    Check(carrierPackets==1 && enemyControlPackets==1 && subPackets==1,"carrier drone request is consumed once by its own shared-poll handler");
    Check(carrierContexts-carrierContextsBefore==1,"nested prepared-plan enqueue cannot recursively poll/advance native support (unmoved room: only the closing update)");
    // The channels (plugin_net.h): every peer's message is its channel's (net-6: no per-feature bits, the room protocol
    // keeps other builds out), never fed to the support parser; a channel this build does not have is dropped.
    auto gravityPacket=packet;std::memset(gravityPacket.bytes,0,sizeof(gravityPacket.bytes));std::memcpy(gravityPacket.bytes,"GRVT",5);
    const unsigned sendsBefore=sendCount;incoming.push_back(gravityPacket);Step();
    Check(gravityPackets==1 && sendCount==sendsBefore && carrierPackets==1,"a gravity message: its channel's, from any peer of the room");
    auto unknownPacket=packet;std::memcpy(unknownPacket.bytes,"ZZZZ",4);incoming.push_back(unknownPacket);Step();
    Check(sendCount==sendsBefore && commandPackets==1 && qmarkPackets==1 && crew::running,"a channel this build does not have: dropped quietly");
    // State messages (net-5, EDF6Coop ABI 2): a channel's kind it takes as state is delivered like a reliable one; one it
    // does not, one of no channel's (the support protocol's own included) and one whose flags / key are not ABI 2's are
    // dropped, never handed to the support parser.
    {auto holdState=gravityPacket;holdState.bytes[8]=1;holdState.flags=EDF6COOP_EXTENSION_MESSAGE_STATE;holdState.key=2*1024;
     incoming.push_back(holdState);Step();
     Check(gravityPackets==2 && sendCount==sendsBefore,"a state message of a kind its channel takes: delivered");
     auto endState=holdState;endState.bytes[8]=3;incoming.push_back(endState);Step();
     Check(gravityPackets==2,"a kind its channel sends reliably only, come as state: dropped");
     auto helloState=packet;helloState.flags=EDF6COOP_EXTENSION_MESSAGE_STATE;helloState.key=7;incoming.push_back(helloState);Step();
     Check(sendCount==sendsBefore && crew::running,"a support message come as state: never the support parser's");
     auto unknownState=unknownPacket;unknownState.flags=EDF6COOP_EXTENSION_MESSAGE_STATE;unknownState.key=9;incoming.push_back(unknownState);Step();
     Check(sendCount==sendsBefore && crew::running,"a state message of no channel: dropped");
     auto noKey=holdState;noKey.key=0;incoming.push_back(noKey);
     auto keyed=gravityPacket;keyed.key=5;incoming.push_back(keyed);
     auto otherFlag=holdState;otherFlag.flags|=4;incoming.push_back(otherFlag);Step();
     Check(gravityPackets==2,"a state message without its key, a reliable one with a key, an unknown flag: not ABI 3's, dropped");
     incoming.push_back(gravityPacket);Step();
     Check(gravityPackets==3,"a reliable message after them: delivered as before");
     const unsigned char state[4]={'G','R','V','T'};
     Check(crew::SendStateCommand(1,2*1024,state,sizeof(state)) && stateSendCalls==1 && stateSendKey==2*1024,
         "a channel's state goes out through EDF6Coop sendState with its key");
     Check(!crew::SendStateCommand(1,0,state,sizeof(state)) && !crew::SendStateCommand(2,1,state,sizeof(state)) && stateSendCalls==1,
         "key 0 or a peer outside the roster: not sent");}
    // 2026-10-30 (the user: 「联机时候巨卡无比」): the channels' frame ran once a received message (2 + n a tick); it runs
    // before and after the poll only (and when the session's readiness or epoch changes), however many came in.
    // 2026-11-24 (net-7/net-8): the frames come in 64 at a time under one EDF6Coop lock, and the update before the poll
    // runs only when the room moved since the last one (the closing update already told the channels this room).
    {const auto framesBefore=carrierContexts,qmarksBefore=qmarkPackets;const auto batchesBefore=batchPolls;
     for(int i=0;i<64;++i)incoming.push_back(markPacket);
     Step();
     Check(qmarkPackets-qmarksBefore==64 && carrierContexts-framesBefore==1 && batchPolls-batchesBefore==2,
         "64 messages in one tick: every one routed by one full batch (an empty one ends the loop), the channels' frame once");
     const auto batchesNow=batchPolls;for(int i=0;i<5;++i)incoming.push_back(markPacket);Step();
     Check(qmarkPackets-qmarksBefore==69 && batchPolls-batchesNow==1,"a short batch is the whole queue: one EDF6Coop lock a frame");}
    Check(crew::SubmitSupportRequest(1,at,note,256),"full handshake queues request");
    // One peer's waiting messages past their bound (net_outbox.h kPerPeer): dropped, that peer's session renewed
    // (support_net_logic.h Overflowed: its hello wanted again, every channel's state sent again), never a silent refusal.
    {const std::uint64_t session=crew::peerSessions[1];const std::uint32_t renewals=crew::links[1].renewals;
     Check(session!=0,"the client's channel session is up");
     blockChannels=true;
     bool taken=true;
     for(std::uint32_t i=0;i<crew::net_outbox::kPerPeer;++i)taken=crew::SendCommand(1,"NCMDwwww",8) && taken;
     Check(taken && crew::outbox.Count()==crew::net_outbox::kPerPeer,"kept up to the peer's bound");
     Check(!crew::SendCommand(1,"NCMDvvvv",8) && !crew::outbox.Count() && crew::links[1].renewals==renewals+1 &&
           crew::links[1].ready,"one more: that peer overflowed, its messages dropped, its session renewed, its link held");
     blockChannels=false;
     Step();Check(crew::running && crew::peerSessions[1]!=session,"its channel session is not the old one (left, then joined anew)");}
    installed=false;Step();Check(!crew::SubmitSupportRequest(1,at,note,256),"unloaded bridge disables queued work");
    installed=true;peerCount=0;generation++;tick+=1000;Step();
    online=false;Step();Check(!crew::SubmitSupportRequest(1,at,note,256),"offline never sends multiplayer requests");
    const unsigned resetsBefore=qmarkResets,pvpResetsBefore=pvpResets,enemyResetsBefore=enemyControlResets,subResetsBefore=subResets,carrierResetsBefore=carrierResets;MissionReset();
    Check(qmarkResets>resetsBefore,"the session reset drops the teammates' marks");
    Check(pvpResets>pvpResetsBefore,"the session reset cancels PVP's network epoch");
    Check(enemyControlResets>enemyResetsBefore && subResets>subResetsBefore && carrierResets>carrierResetsBefore,"session reset invalidates enemy-control, submarine state and carrier request epochs");
    // Same production session, reserved range catalog, with no remote peer: every wrapper must select the range
    // callbacks rather than the ordinary support dispatcher. The multi-peer transaction is tested independently.
    online=true;host=true;ready=true;installed=true;peerCount=0;generation++;tick+=1000;
    crew::ConfigureSupportNet({&PlanCall,&Validate,&Spawn,&Destroy,&Derive});
    const auto ordinarySpawns=spawnCount;
    int row=-1;for(int i=0;i<crew::debugspawn::kEntryCount;++i)
        if(crew::debugspawn::kEntries[i].how==crew::debugspawn::How::enemy){row=i;break;}
    Check(row>=0,"range bridge has a generated enemy descriptor");
    Check(crew::SubmitSupportRequest(static_cast<int>(crew::debugspawn::kNetworkCatalog),at,note,256,
        crew::debugspawn::Descriptor(crew::debugspawn::kEntries[row])),"range request reaches the production bridge");
    Step();
    Check(rangePlans==1 && rangeValidations==1 && rangeSpawns==1 && rangeToken && spawnCount==ordinarySpawns,
        "range catalog traverses its plan, validate and native spawn wrappers alone");
    Check(rangeTicks>0 && rangeNotices>0,"range activation/status ticks are supplied by the production bridge");
    const auto rangeResetBefore=rangeResets;MissionReset();
    Check(rangeDestroys==1 && rangeResets>rangeResetBefore && !rangeToken,"mission reset rolls back range ownership and request identity");
    // Real production wrapper -> actual Session::SubmitPrepared: ordinary mission default must not silently reject child plans.
    online=true;host=true;ready=true;installed=true;peerCount=0;generation++;tick+=1000;pvpTeam=0;
    crew::ConfigureSupportNet({&PlanCall,&Validate,&Spawn,&Destroy,&Derive});Step();
    for(unsigned kind=0;kind<4;++kind) {
        Plan child{};child.catalogId=kPreparedDroneCatalog;child.count=1;crew::netref::MakePlayer(0,child.requester);
        auto& unit=child.units[0];unit.resourceId=kind==0 ? crew::kSupportSubDroneResource : crew::CarrierDroneResource(kind-1,kind,true);
        unit.variant=0x1122334400ull+kind;unit.matrix[0]=unit.matrix[5]=unit.matrix[10]=unit.matrix[15]=1;
        const auto beforeSpawn=spawnCount;const auto token=crew::SubmitPreparedSupportPlan(child);
        Check(token!=0 && spawnCount==beforeSpawn,"real wrapper admits only explicitly classified dynamic prepared child without early spawn");
        Step();Check(crew::SupportTransactionActive(token) && spawnCount==beforeSpawn+1 && lastSupportOwner==0x40,
            "actual production wrapper and Session derive native ID commit and activate each exact dynamic child");
        const auto beforeDestroy=destroyCount;crew::ReportSupportFailure(token);
        Check(destroyCount==beforeDestroy+1 && !crew::SupportTransactionActive(token),"real dynamic wrapper token follows Session Destroy cancellation");
    }
    Plan rejected{};rejected.catalogId=kPreparedDroneCatalog;rejected.count=1;crew::netref::MakePlayer(0,rejected.requester);
    rejected.units[0].resourceId=crew::kSupportSubDroneResource;rejected.units[0].variant=99;
    rejected.units[0].matrix[0]=rejected.units[0].matrix[5]=rejected.units[0].matrix[10]=rejected.units[0].matrix[15]=1;
    rejected.units[0].netId[0]=1;Check(!crew::SubmitPreparedSupportPlan(rejected),"prepared wrapper cannot smuggle an existing native child ID");
    rejected.units[0].netId[0]=0;std::memset(rejected.requester,0,32);
    Check(!crew::SubmitPreparedSupportPlan(rejected),"dynamic wrapper refuses missing canonical owner");
    MissionReset();
    WorldParticipants();
    Notices();
    HostChange();
    std::printf("support runtime bridge: %d checks passed\n",checks);
}
