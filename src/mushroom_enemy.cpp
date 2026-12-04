// AF_MushroomEnemy owns its pose player and attack sequence. GiantAnt keeps the
// native surface movement, target selection, hit messages, death and replication.
#include "mushroom_enemy.h"
#include "mushroom_spores.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "memory.h"
#include "online_authority.h"
#include "plugin_log.h"
#include "scene.h"
#include "vecmath.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>

namespace crew::mushroom {
namespace {
// GiantAnt factory 0x405480 allocates 0x2140 and calls 0x4057C0.
// The primary table ends at +0x1F0 (the COL for its next interface).
constexpr std::size_t kCtor=0x4057C0,kStockSize=0x2140,kVtable=0x17BB798;
constexpr std::uint32_t kSlots[]={
    0x54B010,0x406F00,0x54BE10,0x4A97F0,0x4A8FD0,0x40AE80,0x409F40,0x40A5C0,0x54A290,0x40AE10,
    0x54AA50,0x54A970,0x266BE0,0x54ABE0,0x54C4B0,0x54A330,0x54AA40,0x54AA30,0x40A6C0,0x54A510,
    0x54A4B0,0x54AAC0,0x54ABD0,0x266BB0,0x266BC0,0x266970,0x40AD00,0x266BF0,0x54A240,0x54A260,
    0x54A250,0x54A2E0,0x266BD0,0x266960,0x54F8D0,0x54F8E0,0x54C800,0x54CAA0,0x54C900,0x267180,
    0x54CBE0,0x54CBC0,0x54CBD0,0x54CB60,0x54C6E0,0x332CD0,0x40AE70,0x40AA60,0x40ACC0,0x40ADF0,
    0x40A9A0,0x4AA9D0,0x40F8E0,0x4AA560,0x4AA610,0x4AA6C0,0x409860,0x409740,0x40BAC0,0x40EA60,
    0x40ADE0,0x40C3F0};
static_assert(sizeof(kSlots)/sizeof(kSlots[0])==62);
edf41c::Clone actor{"AF_MushroomEnemy",kVtable,62,kSlots,{},{},{}};

// 0x40EA60 plays the ant's main state at +0x5E4 on the CAS at +0x960.
// 0x406122 uses model +0x630; its skeleton is model+0xA0.
constexpr int kMain=0x5E4,kCas=0x960,kSkeleton=0x6D0,kAlert=0x4A0;
constexpr int kPlayerSize=0x160,kTime=0xE8,kLength=0xF0,kState=0x104;
constexpr std::size_t kFindPlayer=0x1166FB0,kFindState=0x11664F0,kPlay=0x116BFC0;
using FindPlayer=int(__fastcall*)(void*,const wchar_t*);
using FindState=int(__fastcall*)(void*,int,const wchar_t*,bool);
using Play=bool(__fastcall*)(void*,int,int,int);

enum Pose { sleep,wake,awake,slam,toss,poseCount };
constexpr const wchar_t* kNames[]={L"sleep",L"wake",L"awake",L"slam",L"throw"};
struct State {
    int posePlayer=-1,poses[poseCount]{},nativeAttack=-1,nativeCapture=-1,cap[2]{-1,-1};
    bool bound=false,disabled=false,alert=false,attackPending=false,nextToss=false;
    int lastNative=-1,current=-1,attemptedSides=0;
    float aim[3]{};
};
// No handles or allocations to release. Every GiantAnt destructor path frees
// the original allocation (0x406FA9 -> 0x12D85EC -> CRT free(void*)).
static_assert(std::is_trivially_destructible_v<State>);

char* Player(char* cas,int index) noexcept {
    const auto count=edf::At<std::uint64_t>(cas,0x70);
    auto* entries=edf::At<char*>(cas,0x60);
    if(index<0 || count>1024 || static_cast<std::uint64_t>(index)>=count || !entries)return nullptr;
    auto* entry=entries+static_cast<std::size_t>(index)*kPlayerSize;
    return Readable(entry,kPlayerSize) ? entry : nullptr;
}

bool Bind(char* self,State& s) noexcept {
    char* cas=self+kCas;
    const int main=edf::At<int>(self,kMain);
    if(!Player(cas,main))return false; // model streaming has not completed
    s.posePlayer=reinterpret_cast<FindPlayer>(image+kFindPlayer)(cas,L"ms_pose");
    if(!Player(cas,s.posePlayer)) {
        Log("MUSHROOM %p missing CAS player ms_pose",self);
        s.disabled=true;
        return false;
    }
    const auto find=reinterpret_cast<FindState>(image+kFindState);
    s.nativeAttack=find(cas,main,L"attack",true);
    s.nativeCapture=find(cas,main,L"capture",true);
    for(int i=0;i<poseCount;++i)s.poses[i]=find(cas,s.posePlayer,kNames[i],true);
    s.cap[0]=edf41c::BoneIndex(self+kSkeleton,L"ms_cap_l");
    s.cap[1]=edf41c::BoneIndex(self+kSkeleton,L"ms_cap_r");
    s.bound=s.nativeAttack>=0 && s.nativeCapture>=0 && s.cap[0]>=0 && s.cap[1]>=0;
    for(int id:s.poses)s.bound=s.bound && id>=0;
    s.disabled=!s.bound;
    Log("MUSHROOM bind owner=%p ready=%d main=%d attack=%d capture=%d ms_pose=%d poses=%d,%d,%d,%d,%d cap=%d,%d",
        self,s.bound,main,s.nativeAttack,s.nativeCapture,s.posePlayer,s.poses[sleep],s.poses[wake],s.poses[awake],
        s.poses[slam],s.poses[toss],s.cap[0],s.cap[1]);
    return s.bound;
}

bool SetPose(char* self,State& s,Pose pose) noexcept {
    if(s.current==pose)return true;
    if(!reinterpret_cast<Play>(image+kPlay)(self+kCas,s.posePlayer,s.poses[pose],0))return false;
    s.current=pose;
    s.attemptedSides=0;
    Log("MUSHROOM pose frame=%llu owner=%p state=%ls",GameFrame(),self,kNames[pose]);
    return true;
}

void Release(char* self,State& s,int side,float time,void* target) noexcept {
    alignas(16) float bone[16];
    if(!edf41c::BoneMatrix(self+kSkeleton,s.cap[side],bone))return;
    float right[3];
    std::memcpy(right,self+edf41c::kMatrixAt,sizeof(right));
    if(!vec::Normalize(right))return;
    const bool authority=IsOnlineAuthority(self);
    s.attemptedSides|=1<<side;
    if(!ThrowSporeFan(self,bone+12,s.aim,right,side==0,authority,target))return;
    Log("MUSHROOM release frame=%llu owner=%p pose=%ls tick=%.2f side=%s spores=4 authority=%d",
        GameFrame(),self,kNames[s.current],time,side==0 ? "left" : "right",authority);
}

void Step(char* self,State& s) noexcept {
    if(s.disabled || edf::At<unsigned char>(self,edf41c::kDestroyedAt) || (!s.bound && !Bind(self,s)))return;
    char* cas=self+kCas;
    char* main=Player(cas,edf::At<int>(self,kMain));
    char* pose=Player(cas,s.posePlayer);
    if(!main || !pose)return;
    const int native=edf::At<int>(main,kState);
    const bool attacking=native==s.nativeAttack || native==s.nativeCapture;
    if(native!=s.lastNative) {
        s.lastNative=native;
        s.attackPending=attacking;
    }
    s.alert=s.alert || attacking || edf::At<unsigned char>(self,kAlert)!=0 ||
        edf::At<float>(self,edf41c::kDurabilityAt)<edf::At<float>(self,edf41c::kMaxDurabilityAt);
    void* target=s.alert ? edf41c::Target(self) : nullptr;
    if(s.attackPending && s.current==awake && target && edf41c::AimPoint(target,s.aim) &&
       SetPose(self,s,s.nextToss ? toss : slam)) {
        s.attackPending=false;
        s.nextToss=!s.nextToss;
    }
    if(s.current<slam) {
        if(!s.alert)SetPose(self,s,sleep);
        else if(s.current<0 || s.current==sleep)SetPose(self,s,wake);
        else if(s.current==wake) {
            const float length=edf::At<float>(pose,kLength);
            if(length>0.0f && edf::At<float>(pose,kTime)+1.0f>=length)SetPose(self,s,awake);
        }
        return;
    }
    if(edf::At<int>(pose,kState)!=s.poses[s.current]) {
        SetPose(self,s,awake);
        return;
    }
    if(target)edf41c::AimPoint(target,s.aim);
    const float time=edf::At<float>(pose,kTime),length=edf::At<float>(pose,kLength);
    if(!std::isfinite(time) || !std::isfinite(length))return;
    // A game step can cross a release tick. The two bits belong to this actor
    // and this play; a held frame or a second update can never double-release.
    for(int side=0;side<2;++side) {
        const float tick=s.current==slam ? 37.0f : (side==0 ? 31.0f : 47.0f);
        if(time>=tick && !(s.attemptedSides&(1<<side)))Release(self,s,side,time,target);
    }
    if(length>0.0f && time+1.0f>=length)SetPose(self,s,awake);
}

std::uint64_t __fastcall Update(void* object,void* frame) noexcept {
    auto* self=static_cast<char*>(object);
    const auto result=reinterpret_cast<edf41c::UpdateFn>(actor.orig[edf41c::kSlotUpdate])(self,frame);
    Step(self,*reinterpret_cast<State*>(self+kStockSize));
    return result;
}
void Create(void* info) noexcept {
    auto* self=static_cast<char*>(edf41c::CloneObject(actor,kCtor,kStockSize+sizeof(State),info));
    if(!self)return;
    new(self+kStockSize) State{};
    Log("MUSHROOM create owner=%p native=GiantAnt",self);
}
}

bool InstallEnemy() noexcept {
    struct Print {std::size_t rva; unsigned char bytes[8];};
    constexpr Print prints[]={
        {kCtor,{0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57}},
        {kSlots[5],{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74}},
        {kFindPlayer,{0x48,0x89,0x5C,0x24,0x08,0x48,0x83,0x79}},
        {kFindState,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x7C}},
        {kPlay,{0x40,0x53,0x41,0x54,0x41,0x56,0x41,0x57}}};
    for(const auto& p:prints)if(!Matches(p.rva,p.bytes,sizeof(p.bytes))) {
        Log("MUSHROOM native fingerprint differs at EDF.dll+%zX",p.rva);
        return false;
    }
    if(!edf41c::InstallQuietBlasts() || !edf41c::BuildClone(actor,nullptr,&Update,nullptr))return false;
    const bool registered=edf41c::AddFactory(L"AF_MushroomEnemy",&Create);
    Log("MUSHROOM factory AF_MushroomEnemy queued=%d",registered);
    return registered;
}
}
