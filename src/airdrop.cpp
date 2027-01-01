// A support vehicle delivered by the plugin's transport helicopter in the game's own container (airdrop.h; the stock chain
// and its parameters: airdrop_logic.h, docs/re/airdrop-vehicle-re.md). The helicopter is the carrier the stock
// Transporter508 is:
//  - made under it at once: CreateObject of the container's SGO with ContainerInitParam (offline the derived id is the
//    empty one, the counter unset; in a session the identity derived from the registered helicopter's, kBoxOrdinal, and
//    the counter kVehicleCounter, the container registered by that identity at once as Transporter508 registers its own,
//    0x5E5406: airdrop_protocol.h), then the container's configure (0x5E8B40): no requester (its delivery event is
//    skipped, 0x5E911C), the vehicle's SGO, an empty VehicleSetup, level 1;
//  - held: its world matrix written under the helicopter each frame (airdrop::CarryMatrix), as the transporter's update
//    writes it from its locator (0x5E592F); the helicopter flies to the point and hovers over it (heli.cpp HeliFerry);
//  - let go over the point (airdrop::ReleaseNow): 0x5E84D0, the stock release; the helicopter leaves (HeliStartLeaving:
//    support_dispatch.cpp Retire deletes it out of sight with its pilot). Where it is flown (offline, the host) only; the
//    host tells its guests where (AFAD), and a guest lets its own container go there;
//  - the container falls by its own physics and makes the vehicle (0x5E8FDC): that call is watched here (a rel32
//    redirect to a stub that hands the container itself, rdi there, in rcx: VehicleStep), so a vehicle made for one of these containers gets its own mission setup at once (the stock request's
//    setup is its weapon's SGO value, which the plugin's call does not have; support_spawn.cpp ApplySupportVehicleSetup
//    is the ground support's own step), before the container sets its team (5) and deletes itself. In a session the
//    container registers its vehicle by the identity derived from its own (0x5E92B8), the same on every machine.
// Game thread only: AirdropTick from map.cpp's frame, the watched call from the container's own update.
#include "airdrop.h"
#include "apc_troops.h"
#include "preload_set.h"
#include "airdrop_logic.h"
#include "objref.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "boarding.h"
#include "netprobe.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "heli.h"
#include "player_vehicle.h"
#include "memory.h"
#include "scene_object.h"
#include "support_soldier.h"
#include "net_object_resolve.h"
#include "plugin_net.h"
#include "airdrop_protocol.h"
#include "origin_shift.h"
#include <cstring>
#include <cwchar>

namespace crew {
bool ApplySupportVehicleSetup(unsigned char* vehicle,SupportVehicleKind kind) noexcept;   // support_spawn.cpp
namespace {
constexpr unsigned kCreateObject=scene::kCreateObject,kConfigure=0x5E8B40,kRelease=0x5E84D0,kVehicleCall=0x5E8FDC,kPreload=0x7A3780;
constexpr unsigned kContainerParamVtable=0x17D7818,kContainerVtable=0x17D7CB8;
constexpr std::size_t kObjectMgr=0x20B2958,kPreloadMgr=0x20B29A8;
constexpr std::size_t kContainerVehicleSgo=0xB80;   // the configured SGO path (a std::wstring; 0x5E8BC7)
// The configured requester: a weak_ptr (object, control block) the vehicle step locks for its delivery event (0x5E90E5 /
// 0x5E9239), the configure's shared_ptr argument (0x5E8B40; stock: Transporter508's requester, 0x5E5687).
constexpr std::size_t kContainerRequester=0xB70,kContainerRequesterCtrl=0xB78;
const wchar_t kContainerSgo[]=L"app:/object/v509_transportbox.sgo";   // the stock request's (probe: init arg 5)
// In a session: the container's identity derived from its helicopter's with this ordinal (the helicopter has no other
// child), and the counter its vehicle's identity is derived with (container +0xC30, 0x5E926E). Constants: the same on
// every machine.
constexpr unsigned kBoxOrdinal=1;
constexpr std::uint32_t kVehicleCounter=1;
const unsigned char kCreateSig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0xD9};
// mov [rsp+8],rbx; mov [rsp+10h],rbp; mov [rsp+18h],rsi; push rdi; sub rsp,20h; mov rax,[rdx+8]; mov rsi,rcx
const unsigned char kConfigureSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,
                                     0x83,0xEC,0x20,0x48,0x8B,0x42,0x08,0x48,0x8B,0xF1};
// mov [rsp+8],rbx; mov [rsp+10h],rsi; push rdi; sub rsp,30h; lea rdi,[rcx+0B40h] (its state machine)
const unsigned char kReleaseSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x30,0x48,0x8D,0xB9,
                                   0x40,0x0B,0x00,0x00};
const unsigned char kPreloadSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48};

using CreateFn=scene::CreateFn;
using ConfigureFn=void(*)(unsigned char*,const airdrop::SharedRef*,const wchar_t*,const airdrop::VehicleSetup*,float);
using ReleaseFn=void(*)(unsigned char*);

enum class Phase : std::uint8_t { free, carried, falling };
struct Drop {
    Phase phase=Phase::free;
    WeakRef carrier,box;   // held (objref.h): the box is a scene object (Exists), the carrier a GameObject (Alive)
    SupportVehicleKind kind{};
    float target[3]{};
    float closest=1e30f;
    ULONGLONG since=0,closerAt=0;   // closerAt: when the carrier last came airdrop::kCloser nearer the point
    const wchar_t* vehicleSgo=nullptr;   // the container's configured path, as its vehicle step hands it to CreateObject
    bool flown=false;                    // this machine flies the carrier and decides the release (offline, the host)
    unsigned char carrierRef[32]{};      // in a session: the carrier's reference (net_object_ref.h), the release's key
};
constexpr int kDrops=8;
static_assert(kDrops==airdrop_net::kPending,"a kept release a drop");
Drop drops[kDrops]{};
airdrop_net::Pending pending[airdrop_net::kPending]{};   // a guest's releases heard before their drop was made
airdrop_net::Told told;   // the host's releases, sent again to a peer whose session is new (airdrop_protocol.h Told)
airdrop_net::Settled settled;   // a guest's drops let go: a release for one of them dropped (airdrop_protocol.h Settled)
// The room's origin moved: the drops' points, the releases heard before their drop, and the releases kept for a new peer
// (their bytes hold a place; Retained::ResendTo would send them labelled with the new origin).
OriginShiftHook originShift([](const float* off) noexcept {
    for(Drop& d:drops)if(d.phase!=Phase::free)AddOffset(d.target,off);
    for(auto& p:pending)if(p.used)AddOffset(p.msg.pos,off);
    const ULONGLONG now=GameMs();
    airdrop_net::Msg kept[airdrop_net::kPending]{};
    int n=0;
    told.Each(now,[&](const void* bytes,std::size_t size) noexcept {
        if(n<airdrop_net::kPending && airdrop_net::Decode(bytes,size,kept[n]))++n;
    });
    told.Reset();
    for(int i=0;i<n;++i) {
        AddOffset(kept[i].pos,off);
        unsigned char bytes[airdrop_net::kWire]{};
        // Its time counts again from here (a row does not tell its own): a resend to a guest that let go is dropped (Settled).
        if(airdrop_net::Encode(kept[i],bytes,sizeof(bytes)))
            told.Keep(kept[i].carrier,bytes,sizeof(bytes),now,airdrop_net::kToldMs);
    }
});
unsigned netLogs=0;
// AirdropTest (tests only): the vehicle delivered last, the player put into it kTestBoardMs after (BoardingRequest, the
// boarding gun's path: the stock board button), once.
constexpr ULONGLONG kTestBoardMs=4000;
WeakRef testVehicle{};ULONGLONG testVehicleAt=0;
bool profile=false,watching=false,boxPreloaded=false;

unsigned char* Raw(const ObjRef& ref) noexcept {return static_cast<unsigned char*>(const_cast<void*>(ref.obj));}
// A drop slot emptied (its weak counts given back); outside the __try functions (a temporary Drop needs unwinding).
void Clear(Drop& d) noexcept { d=Drop{}; }

// The container's configured vehicle path as its vehicle step reads it (0x5E8FB9: the buffer, or the pointer when the
// capacity is 8 or more): the key that tells its CreateObject from any other container's.
const wchar_t* ConfiguredPath(const unsigned char* box) noexcept {
    const unsigned char* s=box+kContainerVehicleSgo;
    return At<std::uint64_t>(s,0x18)>=8 ? At<const wchar_t*>(s,0) : reinterpret_cast<const wchar_t*>(s);
}

float Level(const float* a,const float* b) noexcept {
    const float dx=a[0]-b[0],dz=a[2]-b[2];
    return std::sqrt(dx*dx+dz*dz);
}

void Hold(Drop& d) noexcept {
    alignas(16) float m[16];
    airdrop::CarryMatrix(reinterpret_cast<const float*>(Raw(d.carrier)+kMatrix),m);
    std::memcpy(Raw(d.box)+kMatrix,m,sizeof(m));
}

// The host's release told to its guests: where the container is let go (its matrix just held under the helicopter);
// kept for a peer whose session is new until no guest of it can be waiting any more (ToldTtl, from the carry's start).
void TellRelease(const Drop& d,ULONGLONG carriedSince) noexcept {
    if(!netref::IsNative(d.carrierRef) || !plugin_net::Host())return;
    const float* box=reinterpret_cast<const float*>(Raw(d.box)+kMatrix);
    unsigned char bytes[airdrop_net::kWire];
    if(!airdrop_net::EncodeRelease(d.carrierRef,box,bytes,sizeof(bytes))) {
        Log("AIRDROP container %p: its release not told (no message)",d.box.obj);return;
    }
    told.Keep(d.carrierRef,bytes,sizeof(bytes),GameMs(),airdrop_net::ToldTtl(carriedSince,GameMs()));
    const std::uint32_t sent=plugin_net::Broadcast(bytes,sizeof(bytes));
    Log("AIRDROP container %p: its release told to %u peer(s)",d.box.obj,sent);
}

void LetGo(Drop& d,const char* why) noexcept {
    __try {
        reinterpret_cast<ReleaseFn>(image+kRelease)(Raw(d.box));
        const ULONGLONG carriedSince=d.since;
        d.phase=Phase::falling;d.since=GameMs();
        const float* at=reinterpret_cast<const float*>(Raw(d.box)+kPosition);
        Log("AIRDROP container %p let go %s at (%.0f,%.0f,%.0f), %.0f m from its point",d.box.obj,why,at[0],at[1],at[2],
            Level(at,d.target));
        if(d.flown)TellRelease(d,carriedSince);
        else if(netref::IsNative(d.carrierRef))settled.Mark(d.carrierRef,GameMs());   // a guest's: a later release dropped
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("AIRDROP container %p: release fault",d.box.obj);Clear(d);return;}
    if(d.flown && objref::Alive(d.carrier))HeliStartLeaving(d.carrier.obj);
}

// A guest's container let go where its host's was (airdrop_protocol.h).
void LetGoAt(Drop& d,const airdrop_net::Msg& m) noexcept {
    __try {
        alignas(16) float matrix[16];
        airdrop_net::ReleaseMatrix(m.pos,m.heading,matrix);
        std::memcpy(Raw(d.box)+kMatrix,matrix,sizeof(matrix));
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("AIRDROP container %p: release place fault",d.box.obj);Clear(d);return;}
    LetGo(d,"where the host let it go");
}

void Frame(Drop& d,ULONGLONG ms) noexcept {
    if(!objref::Exists(d.box)) {
        Log("AIRDROP container %p gone %s",d.box.obj,d.phase==Phase::carried ? "while carried" : "before its vehicle was made");
        if(d.phase==Phase::carried && d.flown && objref::Alive(d.carrier))HeliStartLeaving(d.carrier.obj);
        Clear(d);return;
    }
    if(d.phase==Phase::falling) {
        if(ms-d.since>airdrop::kFallMs){Log("AIRDROP container %p made no vehicle in %llu s",d.box.obj,airdrop::kFallMs/1000);Clear(d);}
        return;
    }
    if(!objref::Alive(d.carrier)){LetGo(d,"(its helicopter lost)");return;}
    Hold(d);
    if(!d.flown) {   // a guest: where the host says (ReceiveRelease); this machine's own place only if that never comes
        if(airdrop_net::GuestGivesUp(d.since,ms))LetGo(d,"(no release from the host)");
        return;
    }
    const float dist=Level(reinterpret_cast<const float*>(Raw(d.carrier)+kPosition),d.target);
    if(dist<d.closest-airdrop::kCloser || !d.closerAt){d.closest=dist;d.closerAt=ms;}
    if(airdrop::ReleaseNow(dist,d.closest,ms-d.closerAt))LetGo(d,dist<=airdrop::kOverPoint ? "over its point" : "where it hovers");
    else if(ms-d.since>airdrop::kCarryMs)LetGo(d,"(its helicopter never reached the point)");
}

// The container's configured requester (its weak_ptr as it is, the stock step's own lock 0x5E90E5 decides whether it is
// still there); empty for the plugin's own containers (AirdropBegin configures none) or a container not of this class.
ObjRef ContainerRequester(const unsigned char* box) noexcept {
    __try {
        if(!box || At<const void*>(box,0)!=image+kContainerVtable)return ObjRef{};
        return ObjRef{At<const void*>(box,kContainerRequester),At<const void*>(box,kContainerRequesterCtrl)};
    } __except(EXCEPTION_EXECUTE_HANDLER){return ObjRef{};}
}

// The container's vehicle step (0x5E8FDC): the stock CreateObject, then, for a container carried here, its vehicle's own
// mission setup (the stock request hands its weapon's; this call has none). Reached through VehicleStepStub: `box` is the
// container (rdi at the call: its update's this, 0x5E8C61, read at 0x5E8FB9 / 0x5E9048 around it), in place of the
// object manager the call loads into rcx from the same global just before (0x5E8FD5) and that is loaded here again.
unsigned char* VehicleStep(unsigned char* box,const float* m,const wchar_t* sgo,void* param) {
    void* const mgr=At<void*>(image,kObjectMgr);
    // A player's request of a jet they load before the battle: the loaded jet's path, decided alike on every machine
    // (player_vehicle.cpp); any other container's path as it is.
    VehicleLanding step{};
    const auto* path=PlayerVehicleStepPath(box,sgo,step);
    unsigned char* const v=reinterpret_cast<CreateFn>(image+kCreateObject)(mgr,m,path,param);
    if(Cfg().debug)Log("AIRDROP landing box=%p vehicle=%p ownSetup=%d swapped=%d",box,v,step.ownSetup,path!=sgo);
    if(step.ownSetup)PlayerVehicleMade(box,v);   // a custom mech's own setup (before the stock step that would apply the request's)
    // An X-Morph APC's squad, let off at its next frame (apc_troops.cpp), owned by the container's requester (PvP: its team).
    ApcTroopsVehicleMade(v,sgo,ContainerRequester(box));
    __try {
        for(auto& d:drops) {
            if(d.phase!=Phase::falling || d.box.obj!=box || sgo!=d.vehicleSgo || !objref::Exists(d.box))continue;
            const auto spec=SupportVehicleInfo(d.kind);
            const bool same=v && spec && At<const void*>(v,0)==image+spec->vtable;
            const bool setup=same && ApplySupportVehicleSetup(v,d.kind);
            const float* at=v ? reinterpret_cast<const float*>(v+kPosition) : d.target;
            Log("AIRDROP vehicle %p (%ls) made by container %p at (%.0f,%.0f,%.0f), %.0f m from its point: %s",v,
                spec ? spec->sgo : L"?",d.box.obj,at[0],at[1],at[2],Level(at,d.target),
                !v ? "CreateObject failed" : !same ? "not the expected class (setup not applied)" :
                setup ? "its mission setup applied" : "its mission setup FAILED");
            if(v && Cfg().airdropTest){testVehicle=ObjRef::Of(v);testVehicleAt=GameMs();}
            Clear(d);
            break;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("AIRDROP vehicle step fault");}
    return v;
}
}  // namespace

void PreloadAirdrop() noexcept {
    boxPreloaded=false;
    if(!profile || !preload::Want(preload::Item::airdrop))return;
    __try {
        const auto mgr=At<void*>(image,kPreloadMgr);
        if(!mgr)return;
        reinterpret_cast<void(*)(void*,const wchar_t*,std::int32_t,std::int32_t)>(image+kPreload)(mgr,kContainerSgo,2,-1);
        boxPreloaded=true;
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("AIRDROP container preload fault: no airdrops this mission");}
}

bool AirdropReady(SupportVehicleKind kind) noexcept {
    return profile && watching && boxPreloaded && SupportVehicleReady(kind,SupportCrewMode::unmanned);
}

bool AirdropBegin(const void* carrier,SupportVehicleKind kind,const float* target,bool flown) noexcept {
    const auto spec=SupportVehicleInfo(kind);
    if(!carrier || !target || !spec || !AirdropReady(kind))return false;
    Drop* d=nullptr;
    for(auto& row:drops)if(row.phase==Phase::free){d=&row;break;}
    if(!d){Log("AIRDROP no free drop slot");return false;}   // before the ferry: a false return leaves the helicopter's call alone
    // In a session: the helicopter registered on every machine (its transaction), the container's identity derived from it.
    const bool online=InSession();
    unsigned char ref[32]{};
    airdrop::NetId derived{};
    if(online) {
        if(!EncodeNetRef(carrier,ref) || !netref::IsNative(ref)) {
            Log("AIRDROP helicopter %p: not registered on the room's network: no container",carrier);return false;
        }
        if(!DeriveChildNetId(carrier,kBoxOrdinal,reinterpret_cast<unsigned char*>(&derived))) {
            Log("AIRDROP helicopter %p: no identity derived for its container",carrier);return false;
        }
    }
    // The helicopter on its way to hover over the point first: no container is made for one that cannot go there.
    if(flown && !HeliFerry(carrier,target,false)){Log("AIRDROP helicopter %p: no ferry",carrier);return false;}
    unsigned char* box=nullptr;
    bool made=false;
    __try {
        alignas(16) float m[16];
        airdrop::CarryMatrix(reinterpret_cast<const float*>(static_cast<const unsigned char*>(carrier)+kMatrix),m);
        airdrop::ContainerInitParam param{};
        param.vtable=image+kContainerParamVtable;
        param.derived=derived;   // offline the empty one, as an offline stock carrier's
        param.counter=online ? kVehicleCounter : airdrop::kNoCounter;
        if(scene::ObjectManager())box=scene::CreateWith(m,kContainerSgo,&param);
        if(!box || At<const void*>(box,0)!=image+kContainerVtable) {
            Log("AIRDROP container not made (%p)",box);
            box=nullptr;
        } else if(online && !RegisterSupportObject(box,reinterpret_cast<const unsigned char*>(&derived))) {
            Log("AIRDROP container %p: not registered by its derived identity: deleted",box);
            scene::DeleteSceneObject(box);box=nullptr;
        } else {
            const airdrop::SharedRef none{};   // no requester: the container's delivery event goes to nobody (0x5E911C)
            const auto setup=airdrop::EmptySetup();
            reinterpret_cast<ConfigureFn>(image+kConfigure)(box,&none,spec->sgo,&setup,1.0f);
            Clear(*d);
            d->phase=Phase::carried;d->carrier=ObjRef::Of(carrier);d->box=ObjRef::Of(box);d->kind=kind;
            std::memcpy(d->target,target,12);d->since=GameMs();d->vehicleSgo=ConfiguredPath(box);
            d->flown=flown;std::memcpy(d->carrierRef,ref,32);
            made=true;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("AIRDROP container making fault (%p)",box);
        Clear(*d);made=false;
    }
    if(!made) {
        if(flown)HeliFerry(carrier,nullptr,false);
        return false;
    }
    Log("AIRDROP helicopter %p carries container %p for %ls to (%.0f,%.0f,%.0f)%s",carrier,box,spec->sgo,target[0],target[1],
        target[2],!online ? "" : flown ? " (registered; its release told to the guests)" : " (registered; let go where the host says)");
    // A guest that heard the host's release before its drop was made: let go there now.
    if(airdrop_net::Msg heard{};!flown && online && airdrop_net::Take(pending,ref,GameMs(),&heard))LetGoAt(*d,heard);
    return true;
}

void AirdropAbandon(const void* carrier) noexcept {
    if(!carrier)return;
    for(auto& d:drops) {
        if(d.phase!=Phase::carried || d.carrier.obj!=carrier)continue;
        __try {
            if(objref::Exists(d.box)) {
                Log("AIRDROP container %p deleted with its helicopter %p (rolled back)",d.box.obj,carrier);
                scene::DeleteSceneObject(Raw(d.box));
            }
        } __except(EXCEPTION_EXECUTE_HANDLER){Log("AIRDROP container %p: delete fault",d.box.obj);}
        Clear(d);
    }
}

void AirdropTick() noexcept {
    static ULONGLONG frame=~0ull;
    if(frame==GameFrame())return;
    frame=GameFrame();
    __try {
        const ULONGLONG ms=GameMs();
        for(auto& d:drops)if(d.phase!=Phase::free)Frame(d,ms);
        ApcTroopsTick();
        if(testVehicle && ms-testVehicleAt>=kTestBoardMs) {
            if(objref::Alive(testVehicle)) {
                Log("AIRDROP AirdropTest: the player put into vehicle %p (team %d)",testVehicle.obj,At<std::int32_t>(testVehicle.obj,kTeam));
                BoardingRequest(Raw(testVehicle));
            }
            testVehicle.Reset();
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("AIRDROP frame fault");}
}

void ResetAirdrops() noexcept {
    for(auto& d:drops)Clear(d);
    for(auto& p:pending)p=airdrop_net::Pending{};
    testVehicle.Reset();testVehicleAt=0;
    ResetApcTroops();
}

bool AirdropWatching() noexcept { return watching; }

namespace {
// AFAD (airdrop_protocol.h): the host's release of a container, on a guest. From the host alone; this machine's drop of
// that helicopter let go there, or the release kept for the drop to come.
bool ReceiveRelease(std::uint32_t peer,const char*,const void* bytes,std::size_t size,std::uint64_t) noexcept {
    const auto heard=airdrop_net::Hear(peer,plugin_net::Host(),plugin_net::HostPeer(),bytes,size,pending,settled,GameMs(),
        [](const airdrop_net::Msg& m) noexcept {
            for(auto& d:drops)
                if(d.phase==Phase::carried && !d.flown && std::memcmp(d.carrierRef,m.carrier,32)==0){LetGoAt(d,m);return true;}
            return false;
        });
    if(heard==airdrop_net::Heard::unreadable && netLogs++<16)
        Log("AIRDROP NET peer %u: a message that does not read (%zu bytes): dropped",peer,size);
    else if(heard==airdrop_net::Heard::notHost && netLogs++<16)
        Log("AIRDROP NET peer %u: a release not from this machine's host: dropped",peer);
    else if(heard==airdrop_net::Heard::kept)Log("AIRDROP NET a release for a helicopter whose container is not made here yet: kept");
    return true;
}
void ResetAirdropNet() noexcept {
    for(auto& p:pending)p=airdrop_net::Pending{};
    told.Reset();settled.Reset();
    netLogs=0;
}
// A peer's session anew (it lost what was in flight, or came late): the host's releases still kept, sent again to it.
void AirdropJoined(std::uint32_t peer) noexcept {
    if(!plugin_net::Host())return;
    told.ResendTo(peer,GameMs(),&plugin_net::Send);
}
// ---- Transporter_Formation (vtable 0x17D8080, 0x890 B) uninitialized m_hang_object (+0x7F0) fix (#157 / #163) ----
// Factory 0x5E9540 allocates 0x890 via operator new 0x12D85B0 (unzeroed) and calls ctor 0x5E9850, which clears
// +0x7F8..+0x817 but forgets +0x7F0 (m_hang_object). When spawned without vslot 50 immediately attaching a cargo
// (e.g. test range TRANSPORTER401_FORMATION), first Update 0x5EB210 dereferences heap garbage at +0x7F0 (0x5EB447).
// Zeroing the allocation at 0x5E954E prevents the crash (and any other uninitialized field). Additionally, vslot 9
// (0x5EAB60, msg 0x10000017) reads [this+0x7F0] without a null check at 0x5EAB75; we guard it via vtable slot 9.
constexpr unsigned kFormationAllocCall=0x5E954E,kOperatorNew=0x12D85B0;
constexpr unsigned kFormationVtable=0x17D8080,kFormationMsg=0x5EAB60;
constexpr std::size_t kFormationMsgSlot=9,kFormationHangObject=0x7F0;
const unsigned char kFormationAllocSig[]={0xB9,0x90,0x08,0x00,0x00,0xE8,0x5D,0xF0,0xCE,0x00};
const unsigned char kFormationMsgSig[]={0x48,0x83,0xEC,0x28,0x81,0xFA,0x17,0x00,0x00,0x10,0x74,0x09,0x48,0x83,0xC4,0x28};
using OpNewFn=void*(__fastcall*)(std::size_t);
using FormationMsgFn=bool(__fastcall*)(unsigned char*,std::uint32_t,unsigned char*);
FormationMsgFn nextFormationMsg=nullptr;

void* __fastcall FormationAllocZero(std::size_t size) noexcept {
    void* const p=reinterpret_cast<OpNewFn>(image+kOperatorNew)(size);
    if(p && size)std::memset(p,0,size);
    return p;
}

bool __fastcall FormationMsgHook(unsigned char* self,std::uint32_t msg,unsigned char* out) noexcept {
    if(msg==0x10000017u && self && !At<const void*>(self,kFormationHangObject))return false;
    return nextFormationMsg ? nextFormationMsg(self,msg,out) : false;
}

void InstallFormationFix() noexcept {
    bool allocOk=false,msgOk=false;
    if(Matches(kFormationAllocCall-5,kFormationAllocSig,sizeof(kFormationAllocSig))) {
        bool changed=false;
        allocOk=RedirectCall(image+kFormationAllocCall,image+kOperatorNew,reinterpret_cast<void*>(&FormationAllocZero),changed);
    }
    if(Matches(kFormationMsg,kFormationMsgSig,sizeof(kFormationMsgSig))) {
        void** const slot=reinterpret_cast<void**>(image+kFormationVtable)+kFormationMsgSlot;
        void* const cur=*slot;
        if(cur==image+kFormationMsg) {
            nextFormationMsg=reinterpret_cast<FormationMsgFn>(cur);
            msgOk=PatchVtableSlot(slot,cur,reinterpret_cast<void*>(&FormationMsgHook));
        }
    }
    Log("HOOK transporter formation fix: zero-alloc=%d msg-guard=%d",allocOk,msgOk);
}
}  // namespace

plugin_net::Channel AirdropNetChannel() noexcept {
    plugin_net::Channel c{};
    c.local=true;c.name="airdrop";c.magic=airdrop_net::kMagic;c.version=airdrop_net::kVersion;
    c.minSize=c.maxSize=airdrop_net::kWire;
    c.receive=&ReceiveRelease;c.reset=&ResetAirdropNet;c.joined=&AirdropJoined;
    return c;
}

bool InstallAirdrop() noexcept {
    InstallFormationFix();
    profile=Matches(kCreateObject,kCreateSig,sizeof(kCreateSig)) && Matches(kConfigure,kConfigureSig,sizeof(kConfigureSig)) &&
            Matches(kRelease,kReleaseSig,sizeof(kReleaseSig)) && Matches(kPreload,kPreloadSig,sizeof(kPreloadSig)) &&
            Readable(image+kContainerParamVtable,8) && Readable(image+kContainerVtable,8);
    if(!profile){Log("AIRDROP profile mismatch: no container airdrops");return false;}
    // The stub the call goes to: mov rcx,rdi (the container in place of the object manager); jmp [rip] VehicleStep. A tail
    // jump: the caller's shadow space and return address as the stock call left them, no frame of its own to unwind.
    unsigned char stub[]={0x48,0x8B,0xCF,0xFF,0x25,0,0,0,0,0,0,0,0,0,0,0,0};
    const auto step=reinterpret_cast<std::uintptr_t>(&VehicleStep);
    std::memcpy(stub+9,&step,sizeof(step));
    void* const at=AllocateNearCode(image+kVehicleCall,stub,sizeof(stub));
    bool changed=false;
    watching=at && RedirectCall(image+kVehicleCall,image+kCreateObject,at,changed);
    if(at && !changed)VirtualFree(at,0,MEM_RELEASE);
    if(!watching)Log("AIRDROP the container's vehicle step not watched%s: no container airdrops",changed ? " (half patched)" : "");
    return watching;
}
}  // namespace crew
