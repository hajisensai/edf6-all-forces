// EDF4.1's four-legged fortress (Alien4LegTank301) on EDF6's MovingFortress: what the class cannot be told through its
// SGO (tools/make_edf41_objects.py FORTRESS_*, jobs/4bf89026/tmp/fortress41/NOTES.md). Only an object whose SGO carries
// the key `edf41_fortress` is touched; EDF6's own fortresses (E510) go through unchanged.
//
//  - It stands from the start. The class spawns lying down (mode 0: the state `ground`, no AI) and stands up only on a
//    script command (0x1000000D sub 0 / 2) or a controller (EDF.dll 0x4C6293..0x4C634D, update 0x4C67E0); 4.1's fortress
//    has no such phase and 4.1's mission scripts send no such command. Each frame, before the class's update, the target
//    mode [+0x1A88] is set to 1 (what sub-command 0 does): the class then plays wakeup (4.1's stand) and runs its AI.
//  - The mission's drop goes to the core generator. 4.1's fortress has one ObjectGenerator, at the belly hatch over its
//    core (4.1 +0x1040). MovingFortress has two and picks one by a field of the message: 0x20100 (a drop setting) by the
//    int at +0x48 of its body (0x4C64AA, unchecked), 0x20103 (get the generator) by the int at +0 (0x4C6352, < 2). Only
//    generators[1] opens the core hatch (0x4CAA20 -> 0x4CA980 sets the core-open flag [+0xE68] the hit filter 0x4C6650
//    asks), so a drop on generators[0] would leave the core shut and the fortress unkillable. For a 4.1 fortress the index
//    is 1 while the class handles the message, then the body is put back as it was (the sender owns it).
//  - It turns back inside the outer map margin. In MovingFortress's AI tick (0x4C2FF0, slot 7), when the edge check
//    0x4CBC00 returns 1 or 2 (inside ai_move_limit[0], the outer curve-turn margin), 0x4C2FF0 writes (±1.0f, 0.0f, +1.0f)
//    into the move vector [+0x5C0] WITHOUT normalizing it; slot 4's movement state machine then calls 0x4C4700, which tests
//    raw z = 1.0f >= 0.8f without normalizing and picks 0 (straight walk_f) instead of walk_fwd_l / walk_fwd_r (±30 deg).
//    Normalizing [+0x5C0] whenever its squared length exceeds 1.1f before nextUpdate gives z = 0.707 < 0.8 so the outer
//    curve-turn margin actually works (required contract even with Edf41Ai=0).
//  - It paces and wanders as 4.1's does (when Edf41Ai is on). 4.1's first walk cycle is 3600 + rand(3600) frames (60..120 s,
//    EDF41.exe 0x1CC62F), but every subsequent walk cycle is 900 + rand(1800) frames (15..45 s, 1..3 steps; 0x1CC749..0x1CC759),
//    followed by a 20..115 s pause. MovingFortress reuses ai_battle_config[0] ([+0x1960] base, [+0x1964] rand) for every
//    cycle; once the first cycle has drawn walk_timer ([+0x1958] > 0), switching [+0x1960]/[+0x1964] from 3600/3600 to
//    900/1800 makes every subsequent walk use 4.1's duration natively on the game's synced RNG. Likewise, 0x4CBFA0
//    overwrites [+0x1970] with rand([+0x1950]) at the end of every step (0/1 left, 3/4 right, rest straight); setting
//    [+0x1950] from the SGO default 12 to 10 yields exact 4.1 probabilities (2/10 left, 2/10 right, 6/10 straight, matching
//    EDF41.exe 0x1CC845 rand(5)) natively and 100% online-synced.
//  - The script's ObjectAction (0x1000000D) means what it means to 4.1 (src/edf41fortress_action.h): 0..5 switch one part
//    group on / off through the class's own 0x4CA7E0, 6 destroys it through the class's own death (0x4CB6D0: HP 0, the
//    dead flags, the destroy state; what ApplyDamage + slot 18 0x4C60E0 do when the HP runs out). None of it reaches the
//    class's table, whose 1 spawns rubble at a locator 4.1's model has not: M117 sends ObjectAction(1) about two minutes
//    after the Ufo301 wave the fortress drops is cleared, and EDF.dll crashed at 0x4C3A30 every time
//    (docs/feedback/feedback-2026-10-18-edf41-m16-crash.md).
//
// The key is read the way the class reads its own (classic SGO): 0x528A0(&object+0xA0, name) gives the node or null.
// Hooks: MovingFortress's vtable 0x17C6900, slot 4 (update 0x4C67E0) and slot 9 (messages 0x4C6240), EDF.dll
// TimeDateStamp 0x678CCB46.
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "edf41.h"
#include "edf41fortress_action.h"
#include "memory.h"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace crew {
namespace {
constexpr std::size_t kVtable=0x17C6900;
constexpr std::size_t kSlotUpdate=4;
constexpr std::size_t kSlotMessage=9;
constexpr std::size_t kUpdate=0x4C67E0;
constexpr std::size_t kMessage=0x4C6240;
constexpr std::size_t kKeyNode=0x528A0;     // (sgo handle*, key) -> node* or null
constexpr std::size_t kSgoAt=0xA0;
constexpr std::size_t kMoveDirAt=0x5C0;     // float[3]: desired walk direction written by 0x4C2FF0, read by 0x4C4700
constexpr std::size_t kRandomRouteAt=0x1950;// int: modulus for 0x4CBFA0 rand() into [+0x1970] (default 12 -> 10 for 4.1's 1:1:3)
constexpr std::size_t kWalkTimerAt=0x1958;  // int: remaining frames in current walk phase (0x4C2FF0)
constexpr std::size_t kWalkBaseAt=0x1960;   // int: ai_battle_config[0][1] base walk frames (3600 first -> 900 subsequent)
constexpr std::size_t kWalkRandAt=0x1964;   // int: ai_battle_config[0][0] random walk frames (3600 first -> 1800 subsequent)
constexpr std::size_t kTargetModeAt=0x1A88;
constexpr std::size_t kModeAt=0x1A8C;
constexpr std::uint32_t kMsgAction=0x1000000D;  // ObjectAction (native 3200); data: the int action
constexpr std::size_t kPartsSwitch=0x4CA7E0;     // (this, group mask, on): every part whose mask matches (the class's 3 / 4)
constexpr std::size_t kDie=0x4CB6D0;             // (this): once (guard [+0xE69]) HP 0, [+0x2E8] dead, destroy state 0x4CAE70
constexpr std::uint32_t kMsgDrop=0x20100;
constexpr std::uint32_t kMsgGenerator=0x20103;
constexpr std::size_t kDropIndexAt=0x48;
constexpr int kCoreGenerator=1;
constexpr int kFirstWalkBase=3600,kFirstWalkRand=3600;
constexpr int kNextWalkBase=900,kNextWalkRand=1800;
constexpr int kStockRandomRoute=12,kEdf41RandomRoute=10;

using UpdateFn=std::uint64_t(__fastcall*)(void* self,void* dt);
using MessageFn=bool(__fastcall*)(void* self,std::uint32_t msg,void* data);
using KeyNodeFn=void*(__fastcall*)(void* sgo,const wchar_t* key);
using PartsSwitchFn=void(__fastcall*)(void* self,unsigned mask,int on);
using DieFn=void(__fastcall*)(void* self);

UpdateFn nextUpdate=nullptr;
MessageFn nextMessage=nullptr;
void* lastStood=nullptr;

void FixEdgeMoveVector(char* self) noexcept {
    float* dir=reinterpret_cast<float*>(self+kMoveDirAt);
    const float lenSq=dir[0]*dir[0]+dir[1]*dir[1]+dir[2]*dir[2];
    if(lenSq>1.1f && std::isfinite(lenSq)) {
        const float inv=1.0f/std::sqrt(lenSq);
        dir[0]*=inv;
        dir[1]*=inv;
        dir[2]*=inv;
    }
}

void ApplyEdf41Pacing(char* self) noexcept {
    int& route=*reinterpret_cast<int*>(self+kRandomRouteAt);
    if(route==kStockRandomRoute)route=kEdf41RandomRoute;
    const int timer=*reinterpret_cast<int*>(self+kWalkTimerAt);
    int& base=*reinterpret_cast<int*>(self+kWalkBaseAt);
    int& rnd=*reinterpret_cast<int*>(self+kWalkRandAt);
    if(timer>0 && base==kFirstWalkBase && rnd==kFirstWalkRand) {
        base=kNextWalkBase;
        rnd=kNextWalkRand;
    }
}

bool Marked(void* self) noexcept {
    return reinterpret_cast<KeyNodeFn>(image+kKeyNode)(static_cast<char*>(self)+kSgoAt,L"edf41_fortress")!=nullptr;
}

std::uint64_t __fastcall UpdateHook(void* self,void* dt) {
    if(Marked(self)) {
        char* const me=static_cast<char*>(self);
        int* target=reinterpret_cast<int*>(me+kTargetModeAt);
        if(*target==0) {
            *target=1;
            if(self!=lastStood) {
                lastStood=self;
                Log("EDF41FORTRESS %p stands up (mode %d -> 1)",self,*reinterpret_cast<int*>(me+kModeAt));
            }
        }
        FixEdgeMoveVector(me);
        if(Cfg().edf41Ai)ApplyEdf41Pacing(me);
    }
    return nextUpdate(self,dt);
}

// 4.1's ObjectAction on a 4.1 fortress (edf41fortress_action.h); 4.1 answers every action as handled (slot 6 returns 1).
bool Edf41Action(void* self,int action) noexcept {
    const fortress41::Action a=fortress41::FromEdf41(action);
    Log("EDF41FORTRESS %p ObjectAction %d (%s)",self,action,fortress41::Name(action));
    switch(a.kind) {
        case fortress41::Kind::Parts: reinterpret_cast<PartsSwitchFn>(image+kPartsSwitch)(self,a.groupMask,a.on ? 1 : 0); break;
        case fortress41::Kind::Destroy: reinterpret_cast<DieFn>(image+kDie)(self); break;
        case fortress41::Kind::Nothing: break;
    }
    return true;
}

bool __fastcall MessageHook(void* self,std::uint32_t msg,void* data) {
    if(msg==kMsgAction && data && Marked(self))return Edf41Action(self,*static_cast<const int*>(data));
    int* index=nullptr;
    if(data && (msg==kMsgDrop || msg==kMsgGenerator) && Marked(self))
        index=reinterpret_cast<int*>(static_cast<char*>(data)+(msg==kMsgDrop ? kDropIndexAt : 0));
    if(!index)return nextMessage(self,msg,data);
    const int was=*index;
    Log("EDF41FORTRESS %p message %X generator %d -> %d",self,msg,was,kCoreGenerator);
    *index=kCoreGenerator;
    const bool handled=nextMessage(self,msg,data);
    *index=was;
    return handled;
}
}  // namespace

bool InstallEdf41Fortress() noexcept {
    // Edf41Ai can turn off the extra wandering AI, not the converted object's required message / standing contract.
    // Otherwise ObjectAction(1) reaches MovingFortress's rubble spawn again and M117 still crashes with Edf41Ai=0.
    void** vtable=reinterpret_cast<void**>(image+kVtable);
    void* const update=vtable[kSlotUpdate];
    void* const message=vtable[kSlotMessage];
    if(update!=image+kUpdate || message!=image+kMessage) {
        Log("EDF41FORTRESS MovingFortress vtable is not EDF.dll's (update %p, messages %p): not hooked",update,message);
        return false;
    }
    // The two class functions 4.1's actions run on (edf41fortress_action.h): their first bytes in EDF.dll 0x678CCB46.
    static constexpr unsigned char kPartsSwitchHead[8]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C};
    static constexpr unsigned char kDieHead[8]={0x40,0x53,0x48,0x83,0xEC,0x30,0x80,0xB9};
    if(!Readable(image+kPartsSwitch,8) || std::memcmp(image+kPartsSwitch,kPartsSwitchHead,8)!=0 ||
       !Readable(image+kDie,8) || std::memcmp(image+kDie,kDieHead,8)!=0) {
        Log("EDF41FORTRESS the class's parts switch / death are not EDF.dll's: not hooked");
        return false;
    }
    nextUpdate=reinterpret_cast<UpdateFn>(update);
    nextMessage=reinterpret_cast<MessageFn>(message);
    const bool u=PatchVtableSlot(vtable+kSlotUpdate,update,reinterpret_cast<void*>(&UpdateHook));
    const bool m=PatchVtableSlot(vtable+kSlotMessage,message,reinterpret_cast<void*>(&MessageHook));
    Log("EDF41FORTRESS hooked: update=%d messages=%d wander=%d",u ? 1 : 0,m ? 1 : 0,Cfg().edf41Ai ? 1 : 0);
    return u && m;
}
}  // namespace crew
