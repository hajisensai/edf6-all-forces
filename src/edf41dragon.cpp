// EDF4.1's giant dragon (DragonBig401) on EDF6's DragonSmall: what the class cannot be told through its SGO
// (tools/make_edf41_objects.py DRAGON_*, jobs/4bf89026/tmp/dragon41/NOTES.md, the bullet API: tmp/bulletapi/NOTES.md).
// Only an object whose SGO carries the key `edf41_dragon` is touched; EDF6's own dragons go through unchanged.
//
//  - The flame. 4.1's DragonBig breathes FlameBullet02, one a frame, from the MAB locator 発射口 (+Z, a random cone of
//    0.2 rad) between the MAB events 火炎開始 and 火炎終了 of its attack clips (EDF41.exe 0x1ee7c0 / 0x1ee7e0 / 0x1ed530);
//    EDF6's class registers no such event and fires FlameBullet01 fireballs (0x33AE30). edf41_dragon lists each attack
//    state with the clip times of the two events; each frame the main CAS player is in one of them inside its window,
//    one FlameBullet02 is spawned the way the game's own guns spawn theirs (0x6D05C0: an InitParam 0x1001D0, its team
//    owner+0x314 at +0x90, the owner's weak_ptr at +0x38, then 0x1194280(mgr, matrix, factory, param)). The bullet's numbers
//    are edf41_flame's ([factory, [0, [kv...], custom]]: speed, life, size, hit stop, colour) and its custom parameter
//    (dragon_flame_bullet_param, copied once into memory of the plugin's own: the bullet keeps a pointer to it); the damage
//    is 4.1's, level x 0.00375 (0x1ed3e3..0x1ed474; level = [+0x49C], as the class's own init 0x334660 reads it).
//  - The glide pass. In a glide, the class fires a fireball volley (0x3359CA -> 0x33AE30); 4.1 chooses at the approach,
//    half the time a pass over the target breathing (fly_glide_attack), half the time a hover breathing (fly_attack:
//    EDF41 0x1f0fc0). The call at 0x3359CA does that instead: a pass plays fly_glide_attack on the main player (and glide
//    again once it ends), a hover enters the class's own fly_attack state (0x33A320, as the call next to it does).
//  - The sounds (docs/feedback/feedback-2026-11-08-edf41-dragon-sound.md). Every sound of 4.1's giant is a 4.1 SEPRESET name EDF6's
//    SEPRESET lacks; the SGO carries 4.1's entries (edf41_se: [name, cue, volume, pitch, three distances]) and the installer
//    ships 4.1's dragon bank (tools/edf41_sounds.py OBJECT_BANKS), which game_sound loads with the object. Three players:
//    (1) the MAB's se / se_stop events (edf41_dragon_se: per CAS state, [time, kind, name, channel, bone, trace]) on the main
//    player's clock, as 4.1's MAB player does them (EDF41.exe 0x321F50 / 0x3220E0: a channel >= 0 stops its old sound first,
//    se_stop stops it, a state change ends the clip's channels; edf41_sound_channels.h) at the bone's world point, a tracing
//    one following it. EDF6 resolves the same events by name at load (0x6B9740) and finds nothing, so nothing plays twice.
//    The bones are the skeleton of the model at +0x630 (the constructor finds the muzzle locator on it, 0x32E795; skeleton =
//    model + 0xA0, as the MAB parser's 0x6B97EB and EventAnimationObject's 0x5C0 / 0x660). (2) the class's own se_table
//    presets (the vector 0x7B3310 builds at +0x1B18: data +0x1B20, count +0x1B30, 0x80 each; read at 0x335038 / 0x332449 /
//    0x339C34) whose 4.1 name EDF6 left empty, filled from edf41_se once. (3) the flame bullet's hit preset (InitParam +0x100,
//    4.1's se_table[4] ドラゴン炎のブレス着弾 into its +0xB0, EDF41.exe 0x1ED62D).
//  - The ranges: 4.1 wanders to points up to 500 from home (0x1f0122) where the class picks within 100 (the calls at
//    0x334A21 / 0x334A57 of 0x33AC10, radius in xmm2), stays on the ground to fight a target within 500 (EDF41 0x1efd83;
//    the class writes 100 to [+0x1C70], 0x3346B0) and recovers from an attack with a factor 1.0 (0x1f000c; the class's
//    [+0x1CA0] = 10 / s + 0.5).
//
// Keys are read the way the class reads its own (classic SGO): 0x528A0(&object+0xA0, name) gives the 12-byte node
// {type (0 array, 1 int, 2 float), count, value or offset of the first child from the node} or null.
// EDF.dll TimeDateStamp 0x678CCB46.
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "edf41.h"
#include "edf41dragon_wake.h"
#include "enemy_control_native.h"
#include "enemy_control_weapon_aim.h"
#include "memory.h"
#include "edf41classes.h"
#include "edf41_sound_channels.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace crew {
namespace {
constexpr std::size_t kVtable=0x17ABA40;
constexpr std::size_t kSlotPostUpdate=5;
constexpr std::size_t kPostUpdate=0x3352D0;     // state machine + 0x4A9800 -> 0x1100B90 (rebuilds skeleton & muzzle locator)
constexpr std::size_t kSlotTick=7;
constexpr std::size_t kTick=0x334930;
// Slot 1, the deleting destructor (0x32FBA0: it writes this vtable back at +0, stops the class's own sound at +0x1B38, flags in r14d).
constexpr std::size_t kSlotDtor=1;
constexpr std::size_t kDtor=0x32FBA0;
constexpr std::size_t kCruise=0x33AC10;
constexpr std::size_t kCruiseSites[]={0x334A21,0x334A57};
constexpr std::size_t kFireball=0x33AE30;
constexpr std::size_t kGlideFireSite=0x3359CA;
constexpr std::size_t kBodySetState=0x3389E0;   // (state machine, {fn, 0}*, 0)
constexpr std::size_t kHoverAttackState=0x33A320;
constexpr std::size_t kBodyMachineAt=0x1CD0;
constexpr std::size_t kKeyNode=0x528A0;
constexpr std::size_t kStateByName=0x11664F0;    // (cas, player, name, 1) -> state or -1
constexpr std::size_t kPlayState=0x116BFC0;      // (cas, player, state, 0)
constexpr std::size_t kCasSetSpeed=0x116DF20;    // (cas, player, speed): sets player +0x100 (locks fly_glide_attack rate to 1.0)
constexpr std::size_t kLocatorMatrix=0x6BB5A0;   // (locator handle*, out 4x4)
constexpr std::size_t kFactoryByName=0x1195C50;
constexpr std::size_t kParamCtor=0x1001D0,kParamDtor=0x100C90,kWeakAssign=0x6CEBB0,kSpawn=0x1194280;
constexpr std::size_t kBulletMgr=0x20B2958;

constexpr std::size_t kSgoAt=0xA0;
constexpr std::size_t kCasAt=0x960,kMainPlayerAt=0x5E4;
// A CAS player: +0xF0 the clip length, +0xE8 its play time (the CAS update 0x1165B40 adds the frame's advance at +0xF4, which
// 0x116DFD0 accumulates as dt x the speed at +0x100, then clears it; 0x116BFC0
// zeroes it on a new clip), +0x104 the state.
constexpr std::size_t kPlayers=0x60,kPlayerSize=0x160,kPlayerLength=0xF0,kPlayerTime=0xE8,kPlayerState=0x104;
constexpr std::size_t kMuzzleAt=0x1798;          // the locator 発射口 (0x32E78B)
constexpr std::size_t kGlideStateAt=0x1514;
constexpr std::size_t kLevelAt=0x49C,kHpAt=0x2F8,kTeamAt=0x314,kWeakAt=0x28;
constexpr std::size_t kGroundRadiusAt=0x1C70,kCooldownFactorAt=0x1CA0;
constexpr std::size_t kPosAt=0x90;               // vec4 (edf41ai.cpp)
// The class's target (0x30C0F0: locks the weak pointer at +0x518 / +0x520, reads it, releases: a raw pointer good for this
// frame, or null) and where it is, as the class reads it before its ground-radius test (0x3318F5..0x331928): +0x90, or,
// when +0x378 is set, [[+0x368]] + 0x10.
constexpr std::size_t kTargetOf=0x30C0F0,kTargetBodyAt=0x378,kTargetBodyPosAt=0x368;
constexpr std::uint32_t kTrackEvery=300,kTrackLines=120;   // the track log: every 5 s, the first 10 minutes
// The knock-down state (edf41dragon_wake.h): the CAS states it plays (fly_damage_large, then down), the state machine's
// clock (a pointer at +0x1CD8 to seconds in the state, read so by 0x339729), the ragdoll (+0xB10) and its rest sum
// (0x6EB150: sum of mass x (|v| + |w|) over its bodies).
constexpr std::size_t kKnockStateAt=0x1540,kDownStateAt=0x1548,kStateClockAt=0x1CD8,kRagdollAt=0xB10;
constexpr std::size_t kRestSum=0x6EB150;
constexpr std::uint32_t kKnockEvery=60,kKnockLines=240;   // the knock-down log: every 1 s while down, 240 lines a dragon
// InitParam (0x1E0 bytes): speed +0x94, life +0x98 (int), damage +0x9C, direct hits pass friends +0xB7, size +0xC0,
// hit stop +0xCC, colour +0xD0, custom variant +0xE8 (tag u16 at +0xF8, 1 = an SGO node), seed +0x1A0.
constexpr std::size_t kParamSize=0x1E0;
constexpr float kCruiseRadius=500.0f,kGroundRadius=500.0f,kCooldownFactor=1.0f,kDamagePerLevel=0.00375f,kCone=0.2f;
constexpr int kMostWindows=4;
// The sounds (top of the file).
constexpr std::size_t kSkeletonAt=0x630+0xA0;
constexpr std::size_t kSeTableData=0x1B20,kSeTableCount=0x1B30,kPresetSize=0x80,kParamHitSe=0x100;
constexpr int kMostSoundClips=64,kMostSoundKeys=64,kStopFade=16;
const wchar_t kFlameHitSe[]=L"ドラゴン炎のブレス着弾";

struct SoundKey { float time=0.0f; int kind=0,channel=-1,bone=-1; std::wstring name; bool trace=true; };
struct SoundClip { int state=-1,clip=0; std::vector<SoundKey> events; };
struct BoneSound { edf41c::SoundHandle handle; int bone=-1; bool trace=false; };

struct Node {
    std::int32_t type;
    std::int32_t count;
    std::int32_t value;
};
// The same 12-byte SGO node as edf41c::SgoNode {type, a, b} (Persist copies the flame's custom parameter).
static_assert(sizeof(Node)==sizeof(edf41c::SgoNode) && offsetof(Node,type)==offsetof(edf41c::SgoNode,type)
              && offsetof(Node,count)==offsetof(edf41c::SgoNode,a) && offsetof(Node,value)==offsetof(edf41c::SgoNode,b));
struct Handle {
    void* sgo;
};
using PostUpdateFn=void(__fastcall*)(void*,void*);
using TickFn=std::uint64_t(__fastcall*)(void*,void*);
using DtorFn=std::uint64_t(__fastcall*)(void*,unsigned);
using TargetOfFn=char*(__fastcall*)(void*);
using RestSumFn=float(__fastcall*)(void*);
using CruiseFn=void(__fastcall*)(void*,void*,float);
using FireballFn=void(__fastcall*)(void*);
using KeyNodeFn=const Node*(__fastcall*)(void*,const wchar_t*);
using StateByNameFn=int(__fastcall*)(void*,int,const wchar_t*,bool);
using PlayStateFn=bool(__fastcall*)(void*,int,int,int);
using CasSetSpeedFn=void(__fastcall*)(void*,int,float);
using SetStateFn=void(__fastcall*)(void*,const void*,int);
using LocatorMatrixFn=void*(__fastcall*)(void*,float*);
using FactoryByNameFn=void*(__fastcall*)(void*,const wchar_t*);
using ParamCtorFn=void*(__fastcall*)(void*);
using ParamDtorFn=void(__fastcall*)(void*);
using WeakAssignFn=void*(__fastcall*)(void*,const void*);
using SpawnFn=void*(__fastcall*)(void*,const float*,void*,void*);

struct Window {
    int state=-1;
    float from=0.0f,to=0.0f;
};
struct Dragon {
    bool marked=false,ok=false;
    Window windows[kMostWindows];
    int windowCount=0;
    int glideAttack=-1;
    bool glidePass=false;
    float speed=2.0f,size=4.0f,hitStop=0.95f,color[4]={10.0f,10.0f,10.0f,1.0f};
    std::int32_t life=360;
    const Node* custom=nullptr;
    std::uint64_t rng=0;
    std::uint64_t shots=0;
    int lastState=-2;
    int logged=0;
    unsigned probe=0;
    std::uint32_t knockTicks=0,knockLogged=0;
    std::uint32_t ticks=0;
    bool sounds=false,flameHitOk=false;
    std::vector<SoundClip> clips;
    edf41sound::Timeline timeline;
    edf41sound::Channels<BoneSound> channels;
    unsigned char flameHit[kPresetSize]{};   // a SePreset (0x7B3200 reads and writes it unaligned, movups)
};

PostUpdateFn nextPostUpdate=nullptr;
TickFn nextTick=nullptr;
DtorFn nextDtor=nullptr;
std::mutex lock;
std::unordered_map<const void*,Dragon> dragons;

const Node* Key(void* self,const wchar_t* name) noexcept {
    return reinterpret_cast<KeyNodeFn>(image+kKeyNode)(static_cast<char*>(self)+kSgoAt,name);
}
const Node* Child(const Node* array,int i) noexcept {
    return reinterpret_cast<const Node*>(reinterpret_cast<const char*>(array)+array->value)+i;
}
float Number(const Node* n) noexcept {
    if(n->type==2) {
        float f;
        std::memcpy(&f,&n->value,4);
        return f;
    }
    return static_cast<float>(n->value);
}
bool IsArray(const Node* n,int count) noexcept { return n && n->type==0 && n->count==count; }

// The flame's custom parameter, persisted (edf41c::Persist: lives as long as the process, as a bullet keeps a pointer
// into it; shared by content, so every dragon of one SGO uses one copy).
const Node* CopyOf(const Node* src) noexcept {
    return reinterpret_cast<const Node*>(edf41c::Persist(reinterpret_cast<const edf41c::SgoNode*>(src)));
}

// The object's configuration: its windows (CAS states resolved), the flame's numbers. false: not a 4.1 dragon (or a
// key is malformed: then it is left as the class makes it).
bool Configure(void* self,Dragon& d) noexcept {
    const Node* windows=Key(self,L"edf41_dragon");
    const Node* flame=Key(self,L"edf41_flame");
    if(!windows || windows->type!=0 || !flame || !IsArray(flame,2))return false;
    char* me=static_cast<char*>(self);
    void* cas=me+kCasAt;
    const int mainPlayer=*reinterpret_cast<int*>(me+kMainPlayerAt);
    const auto byName=reinterpret_cast<StateByNameFn>(image+kStateByName);
    for(int i=0;i<windows->count && d.windowCount<kMostWindows;++i) {
        const Node* w=Child(windows,i);
        const Node* s=IsArray(w,3) ? Child(w,0) : nullptr;
        if(!s || s->type!=3 || s->count<=0 || s->count>=64)return false;
        wchar_t name[64]{};   // a string node: count characters at node + value, not NUL-ended
        std::memcpy(name,reinterpret_cast<const char*>(s)+s->value,static_cast<std::size_t>(s->count)*sizeof(wchar_t));
        Window& out=d.windows[d.windowCount++];
        out.state=byName(cas,mainPlayer,name,true);
        out.from=Number(Child(w,1));
        out.to=Number(Child(w,2));
    }
    d.glideAttack=byName(cas,mainPlayer,L"fly_glide_attack",true);
    const Node* body=Child(flame,1);
    if(!IsArray(body,3))return false;
    const Node* kv=Child(body,1);
    if(!kv || kv->type!=0 || kv->count%2)return false;
    for(int i=0;i+1<kv->count;i+=2) {
        const int id=Child(kv,i)->value;
        const Node* v=Child(kv,i+1);
        if(id==0)d.speed=Number(v);
        else if(id==1)d.life=static_cast<std::int32_t>(Number(v));
        else if(id==8)d.size=Number(v);
        else if(id==11)d.hitStop=Number(v);
        else if(id==12 && IsArray(v,4))
            for(int c=0;c<4;++c)d.color[c]=Number(Child(v,c));
    }
    d.custom=CopyOf(Child(body,2));
    return d.custom!=nullptr;
}

// Whether `name` is one of the object's 4.1 presets (edf41_se).
bool Has41(void* self,const wchar_t* name) noexcept {
    const edf41c::SgoNode* list=edf41c::Key(self,L"edf41_se");
    wchar_t text[96];
    for(int i=0;i<edf41c::Count(list);++i)
        if(edf41c::Text(edf41c::Child(edf41c::Child(list,i),0),text,96) && std::wcscmp(text,name)==0)return true;
    return false;
}

// The sound tables (top of the file): edf41_dragon_se resolved to CAS states and bones, the se_table slots that name a 4.1 preset
// filled, the flame's hit preset. False: the SGO has no table or it is malformed (nothing of the sounds is done then).
bool ConfigureSounds(void* self,Dragon& d) noexcept {
    char* me=static_cast<char*>(self);
    const edf41c::SgoNode* table=edf41c::Key(self,L"edf41_dragon_se");
    const int count=edf41c::Count(table);
    if(count<=0 || count>kMostSoundClips) {
        Log("EDF41DRAGON %p no sound table (edf41_dragon_se %d entries): the giant is silent",self,count);
        return false;
    }
    void* skeleton=me+kSkeletonAt;
    void* cas=me+kCasAt;
    const int mainPlayer=*reinterpret_cast<int*>(me+kMainPlayerAt);
    const auto byName=reinterpret_cast<StateByNameFn>(image+kStateByName);
    int keys=0,unbound=0;
    for(int i=0;i<count;++i) {
        const edf41c::SgoNode* row=edf41c::Child(table,i);
        wchar_t state[64];
        std::int32_t clip=0;
        const edf41c::SgoNode* events=edf41c::Child(row,2);
        const int n=edf41c::Count(events);
        if(!edf41c::Text(edf41c::Child(row,0),state,64) || !edf41c::Int(edf41c::Child(row,1),&clip) || n<0 || n>kMostSoundKeys) {
            d.clips.clear();
            Log("EDF41DRAGON %p sound table entry %d malformed: the giant is silent",self,i);
            return false;
        }
        SoundClip c;
        c.state=byName(cas,mainPlayer,state,true);
        c.clip=clip;
        for(int k=0;k<n;++k) {
            const edf41c::SgoNode* key=edf41c::Child(events,k);
            SoundKey e;
            std::int32_t kind=0,channel=-1,trace=1;
            wchar_t name[96],node[64];
            if(!edf41c::Float(edf41c::Child(key,0),&e.time) || !edf41c::Int(edf41c::Child(key,1),&kind)
               || !edf41c::Text(edf41c::Child(key,2),name,96) || !edf41c::Int(edf41c::Child(key,3),&channel)
               || !edf41c::Text(edf41c::Child(key,4),node,64) || !edf41c::Int(edf41c::Child(key,5),&trace)) {
                d.clips.clear();
                Log("EDF41DRAGON %p sound table entry %d key %d malformed: the giant is silent",self,i,k);
                return false;
            }
            e.kind=kind;
            e.channel=channel;
            e.name=name;
            e.trace=trace!=0;
            e.bone=node[0] ? edf41c::BoneIndex(skeleton,node) : -1;
            if(node[0] && e.bone<0)++unbound;
            c.events.push_back(std::move(e));
            ++keys;
        }
        if(c.state<0)Log("EDF41DRAGON %p sound table: no CAS state %ls",self,state);
        else d.clips.push_back(std::move(c));
    }
    // the class's own presets that name a 4.1 sound (EDF6 left them empty); the vector checked against the key it was built from
    const edf41c::SgoNode* names=edf41c::Key(self,L"se_table");
    const std::size_t slots=*reinterpret_cast<const std::size_t*>(me+kSeTableCount);
    unsigned char* data=*reinterpret_cast<unsigned char**>(me+kSeTableData);
    int filled=0;
    if(!data || edf41c::Count(names)<0 || slots!=static_cast<std::size_t>(edf41c::Count(names))
       || !Readable(data,slots*kPresetSize)) {
        Log("EDF41DRAGON %p se_table presets at +0x1B18: %zu slots, the key has %d: not filled",self,slots,edf41c::Count(names));
    } else {
        wchar_t name[96];
        for(std::size_t i=0;i<slots;++i)
            if(edf41c::Text(edf41c::Child(names,static_cast<int>(i)),name,96) && name[0] && Has41(self,name))
                filled+=edf41c::FillSePreset(data+i*kPresetSize,self,name) ? 1 : 0;
    }
    d.flameHitOk=edf41c::FillSePreset(d.flameHit,self,kFlameHitSe);
    Log("EDF41DRAGON %p sounds: %zu clips, %d keys (%d on a bone the skeleton lacks; tongue bone %d), se_table presets filled %d, "
        "flame hit %d",self,d.clips.size(),keys,unbound,edf41c::BoneIndex(skeleton,L"tongue"),filled,d.flameHitOk ? 1 : 0);
    return true;
}

void StopSounds(Dragon& d,int fade) noexcept {
    d.channels.StopAll(fade,[](BoneSound& sound,int frames) { edf41c::StopSound(sound.handle,frames); });
}

// Where a sound of `bone` is: the bone's world point (the skeleton is fresh after the stock Update), else the object's.
void SoundPoint(char* self,int bone,float* out) noexcept {
    float m[16];
    if(bone>=0 && edf41c::BoneMatrix(self+kSkeletonAt,bone,m))std::memcpy(out,m+12,12);
    else std::memcpy(out,self+kPosAt,12);
}

// The MAB sounds of the clip the main player is in (top of the file).
void StepSounds(char* self,Dragon& d,int state,float time) noexcept {
    const auto stop=[](BoneSound& sound,int frames) { edf41c::StopSound(sound.handle,frames); };
    d.timeline.Step(state,time,d.clips,[&](const SoundKey& e) {
        if(e.kind==1) { d.channels.StopOne(e.channel,kStopFade,stop); return; }
        if(e.kind!=0 || e.name.empty())return;
        float at[3];
        SoundPoint(self,e.bone,at);
        d.channels.Start(e.channel,[&](BoneSound* sound) {
            if(sound) { sound->bone=e.bone; sound->trace=e.trace; }
            return edf41c::PlaySe(self,e.name.c_str(),at,sound ? &sound->handle : nullptr);
        },stop);
    },[&] { d.channels.StopAll(kStopFade,stop); });
    d.channels.MoveAll([&](BoneSound& sound) {
        if(!sound.trace)return;
        float at[3];
        SoundPoint(self,sound.bone,at);
        edf41c::MoveSound(sound.handle,at);
    });
}

float Uniform(std::uint64_t& rng) noexcept {
    rng=rng*6364136223846793005ull+1442695040888963407ull;
    return static_cast<float>((rng>>40)&0xFFFFFF)/16777216.0f;
}

// One FlameBullet02 from the muzzle, along its +Z turned by a random angle up to kCone.
void Breathe(char* self,Dragon& d) noexcept {
    void* mgr=*reinterpret_cast<void**>(image+kBulletMgr);
    void* factory=mgr ? reinterpret_cast<FactoryByNameFn>(image+kFactoryByName)(mgr,L"FlameBullet02") : nullptr;
    if(!factory) {
        if(d.logged<220) { ++d.logged; Log("EDF41DRAGON %p no FlameBullet02 factory (mgr %p)",self,mgr); }
        return;
    }
    alignas(16) float muzzle[16];
    reinterpret_cast<LocatorMatrixFn>(image+kLocatorMatrix)(self+kMuzzleAt,muzzle);
    EnemyControlAimMatrix(self,muzzle); // accepted control point before the original cone RNG; uncontrolled keeps the native locator
    const float* x=muzzle;
    const float* y=muzzle+4;
    const float* z=muzzle+8;
    const float tilt=kCone*Uniform(d.rng),spin=6.2831853f*Uniform(d.rng);
    const float a=std::sin(tilt)*std::cos(spin),b=std::sin(tilt)*std::sin(spin),c=std::cos(tilt);
    float f[3]={z[0]*c+x[0]*a+y[0]*b,z[1]*c+x[1]*a+y[1]*b,z[2]*c+x[2]*a+y[2]*b};
    const float fl=std::sqrt(f[0]*f[0]+f[1]*f[1]+f[2]*f[2]);
    if(fl<1e-6f) {
        if(d.logged<220) { ++d.logged; Log("EDF41DRAGON %p muzzle has no direction",self); }
        return;
    }
    f[0]/=fl; f[1]/=fl; f[2]/=fl;
    float r[3]={f[2],0.0f,-f[0]};
    float rl=std::sqrt(r[0]*r[0]+r[2]*r[2]);
    if(rl<1e-4f) { r[0]=1.0f; r[2]=0.0f; rl=1.0f; }
    r[0]/=rl; r[2]/=rl;
    const float u[3]={f[1]*r[2]-f[2]*r[1],f[2]*r[0]-f[0]*r[2],f[0]*r[1]-f[1]*r[0]};
    alignas(16) const float m[16]={r[0],r[1],r[2],0.0f,u[0],u[1],u[2],0.0f,f[0],f[1],f[2],0.0f,
                                   muzzle[12],muzzle[13],muzzle[14],1.0f};
    alignas(16) unsigned char param[kParamSize];
    reinterpret_cast<ParamCtorFn>(image+kParamCtor)(param);
    // 4.1 (EDF41.exe 0x1ED607..0x1ED62B) attaches the flame hit sound only on every 10th shot.
    if(d.flameHitOk && (d.shots%10)==0)std::memcpy(param+kParamHitSe,d.flameHit,kPresetSize);
    const float damage=*reinterpret_cast<float*>(self+kLevelAt)*kDamagePerLevel;
    std::memcpy(param+0x94,&d.speed,4);
    std::memcpy(param+0x98,&d.life,4);
    std::memcpy(param+0x9C,&damage,4);
    std::memcpy(param+0xC0,&d.size,4);
    std::memcpy(param+0xCC,&d.hitStop,4);
    std::memcpy(param+0xD0,d.color,16);
    param[0xB7]=1;
    std::memcpy(param+0x90,self+kTeamAt,4);
    reinterpret_cast<WeakAssignFn>(image+kWeakAssign)(param+0x38,self+kWeakAt);
    const void* custom=d.custom;
    const std::uint16_t tag=1;
    std::memcpy(param+0xE8,&custom,8);
    std::memcpy(param+0xF8,&tag,2);
    const std::uint32_t seed=static_cast<std::uint32_t>(Uniform(d.rng)*65535.0f);
    std::memcpy(param+0x1A0,&seed,4);
    reinterpret_cast<SpawnFn>(image+kSpawn)(mgr,m,factory,param);
    reinterpret_cast<ParamDtorFn>(image+kParamDtor)(param);
    if(d.shots++==0)Log("EDF41DRAGON %p first flame: speed %.2f life %d damage %.3f size %.1f",self,d.speed,d.life,damage,d.size);
}

// The entry of `self` (a new one configured), or null when it is not a 4.1 dragon. Call with `lock` held.
// An entry lives exactly as long as its object: DtorHook drops it with its sounds stopped (edf41_sound_channels.h: the
// object's lifecycle ends a channel), ShutdownDragons stops what is left before the sound system goes. So an entry is never
// judged by the wall clock (a paused game updates no object: the clip's sounds would be fired again from a new timeline) and a
// new object at an old address never finds the old entry. Only an object of this exact vtable gets one: only its destructor
// is hooked.
Dragon* Find(void* self) noexcept {
    if(*static_cast<void* const*>(self)!=image+kVtable)return nullptr;
    auto it=dragons.find(self);
    if(it==dragons.end()) {
        Dragon d;
        d.marked=Key(self,L"edf41_dragon")!=nullptr;
        if(d.marked) {
            d.ok=Configure(self,d);
            d.sounds=d.ok && ConfigureSounds(self,d);
            d.rng=reinterpret_cast<std::uintptr_t>(self)^(GetTickCount64()*0x9E3779B97F4A7C15ull);
            Log("EDF41DRAGON %p configured=%d windows=%d (%d %.1f..%.1f, %d %.1f..%.1f, %d %.1f..%.1f) glide attack state %d",self,
                d.ok ? 1 : 0,d.windowCount,d.windows[0].state,d.windows[0].from,d.windows[0].to,d.windows[1].state,d.windows[1].from,
                d.windows[1].to,d.windows[2].state,d.windows[2].from,d.windows[2].to,d.glideAttack);
        }
        it=dragons.emplace(self,d).first;
    }
    return it->second.marked && it->second.ok ? &it->second : nullptr;
}

// Slot 1 (kDtor): the entry goes with its object, its held MAB channels (the breath among them) stopped first. From the
// application destructor on (edf41c::ShuttingDown) StopSound calls nothing: ShutdownDragons stopped them already.
std::uint64_t __fastcall DtorHook(void* self,unsigned flags) {
    {
        std::lock_guard<std::mutex> hold(lock);
        const auto it=dragons.find(self);
        if(it!=dragons.end()) {
            StopSounds(it->second,0);
            dragons.erase(it);
        }
    }
    return nextDtor(self,flags);
}

// The game's shutdown (edf41c::AtGameShutdown, before the application destructor deletes the sound system): every dragon still
// alive stops its sounds now; its destructor, if it comes later, only drops the entry.
void ShutdownDragons() noexcept {
    std::lock_guard<std::mutex> hold(lock);
    int n=0;
    for(auto& kv:dragons)
        if(!kv.second.channels.Empty()) { StopSounds(kv.second,0); ++n; }
    if(n)Log("EDF41DRAGON the game is shutting down: %d dragons' sounds stopped first",n);
}

char* MainPlayer(char* self) noexcept {
    const int index=*reinterpret_cast<int*>(self+kMainPlayerAt);
    char* players=*reinterpret_cast<char**>(self+kCasAt+kPlayers);
    return index<0 || !players ? nullptr : players+static_cast<std::size_t>(index)*kPlayerSize;
}

// Post-update work runs in slot 5 right after 0x3352D0 (-> 0x4A9800 -> 0x1100B90), so the skeleton bones and the
// muzzle locator are current-frame (not 1 frame stale from slot 7), 0x33A3D0's per-frame glide-speed overwrite of
// fly_glide_attack is locked back to 1.0f, and both AI-driven and player-controlled dragons share one action lifecycle.
void PostUpdateMaintenance(void* self) {
    std::lock_guard<std::mutex> hold(lock);
    Dragon* d=Find(self);
    if(!d)return;
    char* me=static_cast<char*>(self);
    char* clip=MainPlayer(me);
    if(!clip)return;
    const int state=*reinterpret_cast<int*>(clip+kPlayerState);
    const float time=*reinterpret_cast<float*>(clip+kPlayerTime);
    if(state!=d->lastState && d->logged<200) {   // the first states each dragon plays (the windows' indices above)
        ++d->logged;
        Log("EDF41DRAGON %p state %d -> %d (length %.1f)",self,d->lastState,state,*reinterpret_cast<float*>(clip+kPlayerLength));
    }
    d->lastState=state;
    if(d->glidePass && state==d->glideAttack) {
        const int mainPlayer=*reinterpret_cast<int*>(me+kMainPlayerAt);
        // 0x33A3D0 overwrites main player speed with |vel|/60 every frame in glide; 4.1 (0x1EEF60) locks rate to 1.0f.
        reinterpret_cast<CasSetSpeedFn>(image+kCasSetSpeed)(me+kCasAt,mainPlayer,1.0f);
        if(time>=*reinterpret_cast<float*>(clip+kPlayerLength)) {
            d->glidePass=false;   // 4.1: the pass ends in the glide (0x1eef60)
            reinterpret_cast<PlayStateFn>(image+kPlayState)(me+kCasAt,mainPlayer,*reinterpret_cast<int*>(me+kGlideStateAt),0);
        }
    }
    if(d->sounds)StepSounds(me,*d,state,time);
    const bool alive=*reinterpret_cast<float*>(me+kHpAt)>0.0f;
    for(int i=0;i<d->windowCount;++i) {
        const Window& w=d->windows[i];
        if(w.state>=0 && state==w.state && d->logged<240 && (++d->probe%20)==0) {
            ++d->logged;
            Log("EDF41DRAGON %p attack state %d time %.1f window %.1f..%.1f hp %.0f",self,state,time,w.from,w.to,
                *reinterpret_cast<float*>(me+kHpAt));
        }
        if(alive && w.state>=0 && state==w.state && time>=w.from && time<=w.to) {
            Breathe(me,*d);
            break;
        }
    }
}

void __fastcall PostUpdateHook(void* self,void* arg) {
    nextPostUpdate(self,arg);
    PostUpdateMaintenance(self);
}

// Autonomous AI bookkeeping kept on slot 7 (suppressed by ControlledTick while a player drives the dragon; slot 5
// continues to run sounds, glide-pass completion and flame windows under player control).
std::uint64_t TickMaintenance(void* self,std::uint64_t r) {
    std::lock_guard<std::mutex> hold(lock);
    Dragon* d=Find(self);
    if(!d)return r;
    char* me=static_cast<char*>(self);
    *reinterpret_cast<float*>(me+kGroundRadiusAt)=kGroundRadius;
    *reinterpret_cast<float*>(me+kCooldownFactorAt)=kCooldownFactor;
    char* clip=MainPlayer(me);
    if(!clip)return r;
    const int state=*reinterpret_cast<int*>(clip+kPlayerState);
    const float time=*reinterpret_cast<float*>(clip+kPlayerTime);
    const bool knocked=state>=0 && (state==*reinterpret_cast<int*>(me+kKnockStateAt) || state==*reinterpret_cast<int*>(me+kDownStateAt));
    if(!knocked)d->knockTicks=0;
    else if(d->knockTicks++%kKnockEvery==0 && d->knockLogged<kKnockLines) {   // why it stays down (edf41dragon_wake.h)
        ++d->knockLogged;
        const float* clock=*reinterpret_cast<const float* const*>(me+kStateClockAt);
        const float settle=reinterpret_cast<RestSumFn>(image+kRestSum)(me+kRagdollAt);
        const float seconds=clock ? *clock : -1.0f;
        Log("EDF41DRAGON %p knocked down: state %d clock %.1f s rest sum %.0f (under %.0f gets up) -> %s; 4.1 would %s",self,
            state,seconds,settle,edf41dragon::kSettled,edf41dragon::WakeName(edf41dragon::WakeReason(seconds,settle)),
            edf41dragon::Wakes41(seconds,settle) ? "get up" : "stay down");
    }
    if(++d->ticks%kTrackEvery==0 && d->ticks/kTrackEvery<=kTrackLines) {   // where it flies (does it close on the fight?)
        const float* pos=reinterpret_cast<const float*>(me+kPosAt);
        const char* target=reinterpret_cast<TargetOfFn>(image+kTargetOf)(me);
        float range=-1.0f;   // -1: no target
        if(target) {
            const float* at=*reinterpret_cast<const void* const*>(target+kTargetBodyAt)
                ? reinterpret_cast<const float*>(**reinterpret_cast<char* const* const*>(target+kTargetBodyPosAt)+0x10)
                : reinterpret_cast<const float*>(target+kPosAt);
            const float dx=at[0]-pos[0],dy=at[1]-pos[1],dz=at[2]-pos[2];
            range=std::sqrt(dx*dx+dy*dy+dz*dz);
        }
        Log("EDF41DRAGON %p track: pos %.0f %.0f %.0f state %d time %.0f hp %.0f target %p range %.0f",self,pos[0],pos[1],
            pos[2],state,time,*reinterpret_cast<float*>(me+kHpAt),static_cast<const void*>(target),range);
    }
    return r;
}

std::uint64_t __fastcall TickHook(void* self,void* arg) {
    return TickMaintenance(self,nextTick(self,arg));
}
std::uint64_t __fastcall ControlledTick(void* self,void*) {
    std::lock_guard<std::mutex> hold(lock);
    Find(self);
    return 0;
}
bool OwnsControlledTick(const void* current) noexcept {
    const auto* slot=reinterpret_cast<void* const*>(image+kVtable)+kSlotTick;
    return current==reinterpret_cast<const void*>(&TickHook) && nextTick==reinterpret_cast<TickFn>(image+kTick) &&
        Readable(slot,sizeof(*slot)) && *slot==reinterpret_cast<const void*>(&TickHook);
}

bool ControlledSeed(void* self,std::uint64_t seed) noexcept {
    std::lock_guard<std::mutex> hold(lock);
    if(Dragon* dragon=Find(self))dragon->rng=seed;
    return true; // ordinary unmarked DragonSmall keeps its original RNG path
}

void __fastcall CruiseHook(void* self,void* out,float radius) {
    {
        std::lock_guard<std::mutex> hold(lock);
        if(Find(self))radius=kCruiseRadius;
    }
    reinterpret_cast<CruiseFn>(image+kCruise)(self,out,radius);
}

void __fastcall GlideFireHook(void* self) {
    char* me=static_cast<char*>(self);
    bool pass=false;
    {
        std::lock_guard<std::mutex> hold(lock);
        Dragon* d=Find(self);
        if(!d) {
            reinterpret_cast<FireballFn>(image+kFireball)(self);
            return;
        }
        char* clip=MainPlayer(me);
        if(clip && *reinterpret_cast<int*>(clip+kPlayerState)==d->glideAttack)return;   // a pass under way
        pass=Uniform(d->rng)<0.5f && d->glideAttack>=0;
        Log("EDF41DRAGON %p glide attack: %s",self,pass ? "pass (fly_glide_attack)" : "hover (fly_attack)");
        if(pass) {
            d->glidePass=true;
            const int mainPlayer=*reinterpret_cast<int*>(me+kMainPlayerAt);
            reinterpret_cast<PlayStateFn>(image+kPlayState)(me+kCasAt,mainPlayer,d->glideAttack,0);
            reinterpret_cast<CasSetSpeedFn>(image+kCasSetSpeed)(me+kCasAt,mainPlayer,1.0f);
        }
    }
    if(!pass) {
        struct { void* fn; std::uint64_t adj; } state{image+kHoverAttackState,0};
        reinterpret_cast<SetStateFn>(image+kBodySetState)(me+kBodyMachineAt,&state,0);
    }
}
}  // namespace

bool InstallEdf41Dragon() noexcept {
    if(!Cfg().edf41Ai) {
        Log("EDF41DRAGON off (ini Edf41Ai=0)");
        return false;
    }
    void** vtable=reinterpret_cast<void**>(image+kVtable);
    void* const postUpdate=vtable[kSlotPostUpdate];
    void* const tick=vtable[kSlotTick];
    void* const dtor=vtable[kSlotDtor];
    if(postUpdate!=image+kPostUpdate || tick!=image+kTick || dtor!=image+kDtor) {
        Log("EDF41DRAGON DragonSmall vtable slot 5 is %p (want EDF+%zX), slot 7 is %p (want EDF+%zX), slot 1 is %p (want EDF+%zX): not hooked",
            postUpdate,kPostUpdate,tick,kTick,dtor,kDtor);
        return false;
    }
    nextPostUpdate=reinterpret_cast<PostUpdateFn>(postUpdate);
    nextTick=reinterpret_cast<TickFn>(tick);
    nextDtor=reinterpret_cast<DtorFn>(dtor);
    // the destructor first: an entry is made only once it is there to drop it
    const bool lifetime=PatchVtableSlot(vtable+kSlotDtor,dtor,reinterpret_cast<void*>(&DtorHook));
    if(!lifetime) {
        Log("EDF41DRAGON DragonSmall destructor slot not patched: not hooked");
        return false;
    }
    edf41c::AtGameShutdown(&ShutdownDragons);   // the dragons' sounds stopped while the sound system still exists
    const bool p=PatchVtableSlot(vtable+kSlotPostUpdate,postUpdate,reinterpret_cast<void*>(&PostUpdateHook));
    const bool t=PatchVtableSlot(vtable+kSlotTick,tick,reinterpret_cast<void*>(&TickHook));
    const bool control=t && enemy_native::RegisterControlledAiExtension(static_cast<std::uint32_t>(kVtable),static_cast<std::uint32_t>(kTick),
        &OwnsControlledTick,&ControlledTick,&ControlledSeed);
    bool changed=false;
    int cruise=0;
    for(const std::size_t site:kCruiseSites)
        cruise+=RedirectCall(image+site,image+kCruise,reinterpret_cast<void*>(&CruiseHook),changed) ? 1 : 0;
    const bool glide=RedirectCall(image+kGlideFireSite,image+kFireball,reinterpret_cast<void*>(&GlideFireHook),changed);
    Log("EDF41DRAGON hooked: dtor=1 postUpdate=%d tick=%d cruise=%d/2 glide fire=%d controlled lifecycle=%d",p ? 1 : 0,t ? 1 : 0,cruise,glide ? 1 : 0,control ? 1 : 0);
    return p && t && cruise==2 && glide && control;
}
}  // namespace crew
