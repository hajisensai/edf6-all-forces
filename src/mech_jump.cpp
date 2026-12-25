// The walking mechs' jump (docs/re/mech-jump-re.md, the board item pr444-c2b5c4b6: 步行机甲可以跳跃，玩家和 NPC 都能用，
// 联机同步). The stock already has the jump (state 0x639280, its speed and angle from vehicle_setup[2]); what it lacks
// is a press that is the player's own key, an NPC driver that uses it, and a copy on another machine that follows it.
//
// The press: the stock sets bit 0 of the body input history (veh+0x153C) from seat 0's buttons & (A|B|L3) in the
// controller's slot 2 (0x6472C0), only while the controller is enabled (+0x1540) and seat 0 has a living rider. That
// mask is patched to nothing (and slot 2 keeps bit 0 instead of clearing it), and the history's shift (slot 1, 0x63C4C0,
// which runs every frame with or without a rider) is chained: after the stock shift, bit 0 is this frame's press
// (mech_jump_logic.h Source): the local player's combat jump action / MechJumpButton, the NPC driver's NpcStep, or a press the
// running machine sent. The idle / walk states see its rising edge as the stock's (0x639E6A, 0x63A50C, 0x63A845).
#include "mech_jump.h"
#include "mech_jump_logic.h"
#include "edf/input_source.h"
#include "edf/patch.h"
#include "objref.h"
#include "ride_native.h"    // kSeatKeyRow
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "map.h"             // MapHoldsKeys
#include "memory.h"
#include "netprobe.h"        // InSession
#include "npcai.h"           // NpcDriver
#include "online_authority.h"
#include "plugin_net.h"      // RoomGeneration
#include "object_net_transport.h"
#include "origin_shift.h"
#include <cmath>
#include <cstring>

namespace crew {
namespace {
using namespace mech_jump;

// The Begaruta family's BodyInputController (veh+0x1530; constructed by 0x6355C0 for all four classes, H).
constexpr unsigned kCtrlVtable=0x17DE020,kStockShift=0x63C4C0;
constexpr std::size_t kCtrl=0x1530,kCtrlHistory=0xC,kCtrlEnabled=0x10;   // +0x1540: input taken (0x641800, 0x638FF0)
constexpr std::size_t kGroundCount=0x19A0;   // int: >= 10 standing (0x645895)
constexpr std::size_t kJumpSpeed=0x19B0;     // float: vehicle_setup[2][0] (0x6476D0); the Proteus rework writes 0 deployed
constexpr unsigned kFamily[]={0x17DA960,0x17DD440,0x17DE0A8,0x17DEC40};   // 504, 612 Nix, Begaruta, BigBegaruta / Proteus
// Slot 2's press: `test byte [rdx+0x28],0x43 / mov eax,[r8+0xC] / setne cl / and eax,-2`, then `or ecx,eax`. Patched:
// the mask 0 (no button presses) and the `and` keeping bit 0 (the press slot 1 set).
constexpr unsigned kPressSite=0x647324;
constexpr unsigned char kPressStock[]={0xF6,0x42,0x28,0x43,0x41,0x8B,0x40,0x0C,0x0F,0x95,0xC1,0x83,0xE0,0xFE};
constexpr unsigned char kPressOurs[]={0xF6,0x42,0x28,0x00,0x41,0x8B,0x40,0x0C,0x0F,0x95,0xC1,0x83,0xE0,0xFF};
static_assert(sizeof(kPressStock)==sizeof(kPressOurs),"one site");
constexpr std::uint16_t kStockButtons=0x43;  // A|B|L3: the stock's press, kept with the plugin off
constexpr ULONGLONG kPressMs=250;            // a press not taken within this is dropped (no late jump)
constexpr ULONGLONG kStaleMs=2000;
constexpr int kMost=64;
// The stock AI's drive (Begaruta family think 0x63C1C0 -> 0x63BDA0): its stick lands in seat 0 (+0x2C4 forward), and with a
// route (the explorer +0x4A8, as the base class holds it) its next point is +0x4C0, valid while byte +0x4D0 (0x63C1C0 asks
// the same before 0x63BFA0(v,v+0x4C0); docs/re/mech-jump-re.md §4).
constexpr std::size_t kSeatThrottle=0x2C4,kRouteExplorer=0x4A8,kRoutePoint=0x4C0,kRoutePointSet=0x4D0;

struct Mech {
    ObjRef ref;
    ULONGLONG seen=0,npcAt=0,netAt=0,driveAt=0;
    NpcState npc;
    Edge edge;
    Source source=Source::none;
    std::uint32_t reason=0,sendReason=0;
    bool npcPress=false,netPress=false,send=false;
};
Mech mechs[kMost];
// The room's origin moved: where a drive's mech was last with it (origin_shift.h), or its next step reads as a leap.
OriginShiftHook originShift([](const float* off) noexcept {
    for(auto& m:mechs)if(m.ref && m.npc.have)AddOffset(m.npc.last,off);
});
object_net::StreamGates<kMost,64> gates;
std::uint32_t gatesRoom=0;
using ShiftFn=void(__fastcall*)(unsigned char*);
void* nextShift=nullptr;
bool hooked=false,netReady=false;
int said=0;

bool IsMech(const unsigned char* v) noexcept {
    const auto vt=At<const unsigned char*>(v,0);
    for(unsigned rva:kFamily)if(vt==image+rva)return true;
    return false;
}
// v's record (made when new; null when the table is full of live ones).
Mech* MechOf(const unsigned char* v,ULONGLONG ms,bool make) noexcept {
    Mech* free=nullptr;
    for(auto& m:mechs) {
        if(m.ref.Is(v)){m.seen=ms;return &m;}
        if(!free && (!m.ref || ms-m.seen>kStaleMs))free=&m;
    }
    if(!make || !free)return nullptr;
    *free=Mech{};free->ref=ObjRef::Of(v);free->seen=ms;
    return free;
}

// Whether the virtual key `vk` is down while the game has the foreground (drill.cpp's).
bool KeyHeld(int vk) noexcept {
    if(vk<=0 || MapHoldsKeys())return false;   // the map view holds the player's keys (map.cpp)
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId() && (edf::AsyncKey(vk)&0x8000)!=0;
}

// One frame of the NPC jump decision for a drive that gives its stick and where it is walking to (null: no goal).
void DriveStep(unsigned char* v,Mech* m,ULONGLONG ms,const float* goal,float throttle) noexcept {
    NpcSample s;
    std::memcpy(s.pos,v+kPosition,sizeof(s.pos));
    if(goal){std::memcpy(s.goal,goal,sizeof(s.goal));s.hasGoal=true;}
    s.throttle=throttle;
    s.grounded=At<std::int32_t>(v,kGroundCount)>=10;
    s.ms=ms;
    const Why why=NpcStep(m->npc,s,NpcParams{});
    if(why==Why::none)return;
    m->npcPress=true;m->npcAt=ms;m->reason=static_cast<std::uint32_t>(why);
    if(Cfg().debug)Log("MECHJUMP v=%p NPC driver jumps: %s (goal %.1f m up)",v,
                       why==Why::stalled ? "held up" : why==Why::rise ? "a ledge up" : "a drop",goal ? goal[1]-s.pos[1] : 0.0f);
}
// The stock AI's drive of v: its stick is the seat's, its goal the route's point when it follows one.
void StockDrive(unsigned char* v,Mech* m,ULONGLONG ms) noexcept {
    const unsigned char* const seat=SeatAt(v,0);
    const float throttle=At<float>(seat,kSeatThrottle);
    const float* goal=nullptr;
    if(Readable(v,kRoutePointSet+1) && At<const void*>(v,kRouteExplorer) && v[kRoutePointSet] &&
       std::isfinite(At<float>(v,kRoutePoint)+At<float>(v,kRoutePoint+4)+At<float>(v,kRoutePoint+8)))
        goal=reinterpret_cast<const float*>(v+kRoutePoint);
    DriveStep(v,m,ms,goal,std::fabs(throttle));
}

// This frame's press for v (its controller enabled).
bool PressNow(unsigned char* v,ULONGLONG ms) noexcept {
    unsigned char* const seat=SeatAt(v,0);
    const Rider rider=SeatRider(seat);
    const auto& c=Cfg();
    if(!c.enabled)return rider!=Rider::none && (At<std::uint16_t>(seat,edf::kSeatButtons)&kStockButtons)!=0;
    Mech* const m=MechOf(v,ms,true);
    if(!m)return false;
    const bool session=InSession();
    m->source=SourceOf(rider==Rider::player,rider!=Rider::none && NpcDriver(v),!session || IsOnlineAuthority(v),session);
    bool press=false;
    switch(m->source) {
    case Source::player:
        // 0x641842 shifts the controller history, leaving the seat input intact for
        // 0x641871. Read it here, before the later seat-switch phase can transfer it.
        press=!MapHoldsKeys() && PlayerPress(At<unsigned char>(seat,edf::kSeatPad)!=0,
            At<std::int32_t>(seat,ride_native::kSeatKeyRow),At<std::uint16_t>(seat,edf::kSeatButtons),
            static_cast<std::uint16_t>(c.mechJumpButton),[&c]() noexcept {return KeyHeld(c.mechJumpKey);});
        m->reason=0;
        break;
    case Source::npc:
        // Nobody of the plugin drove it lately: the stock AI does (an original mission mech, an enemy's, a squad's with no
        // post): the same decision from the stick the stock wrote and the route point it follows.
        if(Cfg().npcMechJump && ms-m->driveAt>kPressMs)StockDrive(v,m,ms);
        press=m->npcPress && ms-m->npcAt<=kPressMs;m->npcPress=false;
        break;
    case Source::remote:
        press=m->netPress && ms-m->netAt<=kPressMs;m->netPress=false;
        break;
    case Source::none:break;
    }
    // A mech whose jump speed is 0 does not jump (the Proteus rework deployed): no press, no message.
    if(!(At<float>(v,kJumpSpeed)>0.0f))press=false;
    if(m->edge.Rise(press) && Sends(m->source)){m->send=true;m->sendReason=m->reason;}
    return press;
}

void __fastcall ShiftHook(unsigned char* ctrl) noexcept {
    reinterpret_cast<ShiftFn>(nextShift)(ctrl);
    __try {
        unsigned char* const v=ctrl-kCtrl;
        if(!ctrl[kCtrlEnabled] || v[kDead])return;   // the stock reads no press while the input is off
        auto* const history=reinterpret_cast<std::uint32_t*>(ctrl+kCtrlHistory);
        *history=WithPress(*history,PressNow(v,GameMs()));
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

void Received(unsigned char* v,const void* block,std::size_t size) noexcept {
    Press msg;
    if(!netReady || !Cfg().enabled || !InSession() || !Decode(block,size,msg))return;
    __try {
        if(!Readable(v,kSelfCtrl+8) || v[kDead] || !IsMech(v))return;
        const std::uint32_t room=plugin_net::RoomGeneration();
        if(room!=gatesRoom){gates.Reset();gatesRoom=room;}   // other members: their watermarks with them
        const ObjRef ref=ObjRef::Of(v);
        auto* const gate=gates.For({ref.obj,ref.ctrl,0},[](const void* obj,const void* ctrl) noexcept {
            return Readable(obj,kSelfCtrl+8) && ObjRef{obj,ctrl}.Is(obj);
        });
        const ULONGLONG ms=GameMs();
        Mech* const m=MechOf(v,ms,true);
        // The running machine's own presses never come back to it; a press from a driver this machine no longer sees
        // (the controller epoch) is not this mech's.
        const bool runsHere=m && Sends(m->source);
        if(!m || !gate || !gate->Admit(msg.head,true,runsHere,object_net::SeatController(v,0)))return;
        m->netPress=true;m->netAt=ms;
        if(said<16){++said;Log("MECHJUMP v=%p a press from its driver's machine (reason %u)",v,msg.reason);}
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
}  // namespace

void MechJumpNpcDrive(unsigned char* v,const float* goal,float throttle) noexcept {
    if(!hooked || !Cfg().enabled || !Cfg().npcMechJump || !v || v[kDead] || !IsMech(v))return;
    const ULONGLONG ms=GameMs();
    Mech* const m=MechOf(v,ms,true);
    if(!m)return;
    m->driveAt=ms;
    DriveStep(v,m,ms,goal,throttle);
}

void MechJumpFrame(unsigned char* v) noexcept {
    if(!hooked || !IsMech(v))return;
    const ULONGLONG ms=GameMs();
    Mech* const m=MechOf(v,ms,false);
    if(m && ms-m->npcAt>kPressMs)m->npcPress=false;
    if(!netReady || !Cfg().enabled || v[kDead] || !InSession() || !object_net::Replicated(true,At<std::uint16_t>(v,0x128)))return;
    object_net::ChainVehicle(v);   // its class hears its copies' presses too
    if(!m || !m->send)return;
    m->send=false;
    Press msg;
    msg.reason=m->sendReason;msg.head.controller=object_net::SeatController(v,0);
    if(!object_net::Stamp(&msg,sizeof(msg)) || !Valid(msg))return;
    const bool sent=object_net::Send(v,&msg,sizeof(msg));
    if(said<16){++said;Log("MECHJUMP v=%p press sent to its copies: %d (reason %u)",v,sent,msg.reason);}
}

void ResetMechJump() noexcept {
    for(auto& m:mechs)m=Mech{};
    gates.Reset();gatesRoom=0;said=0;
}

bool InstallMechJump() noexcept {
    __try {
        auto* const slot=reinterpret_cast<void**>(image+kCtrlVtable)+1;
        if(!Matches(kPressSite,kPressStock,sizeof(kPressStock))) {
            Log("HOOK mechjump=0 (the walkers' press at EDF+%X is not as known: they jump as stock)",kPressSite);
            return false;
        }
        if(*slot!=image+kStockShift)Log("MECHJUMP history shift: chaining onto %p",*slot);
        hooked=edf::ChainVtableSlot(slot,reinterpret_cast<void*>(&ShiftHook),&nextShift);
        // The chain first: the stock press goes only once the plugin's is there to take its place.
        if(hooked && !edf::PatchCode(image+kPressSite,kPressStock,kPressOurs,sizeof(kPressStock))) {
            Log("HOOK mechjump: the stock press could not be patched out (A|B|L3 still jump too)");
        }
        netReady=hooked && object_net::Install() && object_net::Register(kMagic,&Received);
        Log("HOOK mechjump=%d online=%d (the walkers' jump on combat action / MechJumpButton, NPC drivers too; tag 15 'MCJP')",
            hooked,netReady);
        return hooked;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}  // namespace crew
