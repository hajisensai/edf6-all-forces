// Included only in the plugin's native_bone_update.cpp. No additional
// native calls or patches: the original draw still submits every palette.
#include "config.h"
#include "firstperson.h"
#include "infantryscope.h"
#include "layout.h"
#include "objref.h"
#include "perf_census.h"
#include "plugin_log.h"
#include "scene.h"
#include "scene_object.h"
#include "stores.h"
#include "thermal.h"
#include <atomic>
#include <new>

namespace crew::distant {
namespace {
constexpr unsigned kRows=512,kWays=4;
constexpr unsigned kTeamLimit=512,kRosterSize=1024,kRosterWays=8;
constexpr unsigned kEnemy=1;
constexpr unsigned kFilterBits=16384,kWords=kFilterBits/64;
constexpr unsigned kRowSets=kRows/kWays,kRosterSets=kRosterSize/kRosterWays;
static_assert((kFilterBits&(kFilterBits-1))==0 && (kRowSets&(kRowSets-1))==0 && (kRosterSets&(kRosterSets-1))==0);
// Every non-candidate (weapons, vehicles, most nearby actors) can pass
// directly to the AVX path. This is a negative filter, never an identity.
std::atomic<std::uint64_t> visible[kWords]{};
unsigned Hash(const void* p) noexcept {
    return static_cast<unsigned>(((reinterpret_cast<std::uintptr_t>(p)>>4)*0x9E3779B97F4A7C15ull)>>50)&(kFilterBits-1);
}
constexpr unsigned kOrdinaryAnt=0x17BB798,kOrdinarySpider=0x17BE120,kOrdinaryBee=0x17BCEE0,kSmallDragon=0x17ABA40;
constexpr std::size_t kInsectModel=0x630,kInsectCommand=0xFF0,kClingRadius=0xEB0,kClingMode=0xE00;
bool SecondaryInsect(const unsigned char* object,const unsigned char* vt) noexcept {
    // The non-EX classes also back queens and large dragons. Allow only
    // small resources confirmed by enemy_control_*_spawn_profiles.inc.
    std::size_t n=0;
    const auto file=WeaponFile(object,&n);
    if(!file || !n)return false;
    if(n>4 && _wcsnicmp(file+n-4,L".sgo",4)==0)n-=4;
    const auto is=[&](const auto& name) noexcept {
        return n==sizeof(name)/sizeof(wchar_t)-1 && _wcsnicmp(file,name,n)==0;
    };
    if(vt==image+kOrdinaryAnt)return is(L"E650_GIANTANT01") || is(L"E650_GIANTANT02B") || is(L"GIANTANT01");
    if(vt==image+kOrdinarySpider)return is(L"E651_SPIDER01") || is(L"E651_SPIDER01_LIGHT") || is(L"GIANTSPIDER01");
    if(vt==image+kOrdinaryBee)return is(L"GIANTBEE01CHARGE") || is(L"GIANTBEE01");
    return vt==image+kSmallDragon && (is(L"DRAGONSMALL401") || is(L"EDF41_REDSMALLDRAGON") || is(L"EDF41_DRAGONSMALL401"));
}
struct ActorState {
    WeakRef owner;
    const unsigned char* vt=nullptr;
    const void* resource=nullptr;
    unsigned seen=0,recover=0;
    float hp=0;
    bool insect=false,eligible=false;
};
constexpr std::size_t kModel=0x860,kInst=0xA0,kBase=0x160,kLods=0x250,kLodCount=0x260,
    kLodStride=0xF0,kLodInst=0x58,kRecords=0x10,kCount=0x20,kPose=0x30;
constexpr std::size_t kLimits=0x5D0,kTrigger=0xD70,kTrack=0x1420,kRagdoll=0x1180,
    kSupport=0x711,kState=0x39C,kLocked=0x1A28;
struct Row {
    const void* skeleton=nullptr;
    Identity id{};
    WeakRef owner;
    Clip clip;
    unsigned generation=0,period=0;
    bool insect=false;
};
struct Counters {
    unsigned frames=0,selected=0,draws=0,samples=0,interpolated=0,reused=0,exact=0,misses=0;
    unsigned matched=0,poseMismatch=0,recordsMismatch=0,definitionMismatch=0,bonesMismatch=0,thermal=0;
    unsigned warm=0,smooth=0,human=0,insect=0,blocked=0,insectEligible=0,unchanged=0,bonesSaved=0;
};
struct Registry {
    // Allocated once; touching row storage only for visible eligible draws
    // avoids initializing megabytes in the first frame. Every read of a
    // sample is preceded by Draw writing it under this same clip identity.
    ActorState roster[kRosterSize];
    unsigned short members[kRosterSize]{};
    unsigned memberCount=0,lastWalk=0;
    ULONGLONG lastReport=0;
    std::uint64_t mask[kWords]{};
    Row rows[kRows];
    unsigned short touched[2][kRows]{};
    Storage data[kRows];
    Staging transfer;
    std::uint64_t frame=0;
    Stamp now{};
    SceneStep step{};
    unsigned generation=0,offered=0;
    Counters stats{};
    void Clear() noexcept {
        for(auto& row:rows){row.owner.Reset();row.generation=0;row.skeleton=nullptr;row.clip.Invalidate();}
        for(auto& actor:roster)actor=ActorState{};
        generation=offered=memberCount=lastWalk=0;step={};
    }
    void Report() noexcept {
        if(!Cfg().debug)return;
        const auto t=GetTickCount64();
        if(!lastReport){lastReport=t;return;}
        if(t-lastReport<5000)return;
        Log("DISTANT POSE frames=%u accepted=%u draws=%u sampled=%u blended=%u passReuse=%u exact=%u full=%u",
            stats.frames,stats.selected,stats.draws,stats.samples,stats.interpolated,stats.reused,stats.exact,stats.misses);
        Log("DISTANT DETAIL matched=%u poseMismatch=%u recordsMismatch=%u definitionMismatch=%u bonesMismatch=%u thermal=%u "
            "warm=%u smooth=%u human=%u insect=%u blocked=%u insectEligible=%u unchanged=%u bonesSaved=%u",
            stats.matched,stats.poseMismatch,stats.recordsMismatch,stats.definitionMismatch,stats.bonesMismatch,stats.thermal,
            stats.warm,stats.smooth,stats.human,stats.insect,stats.blocked,stats.insectEligible,stats.unchanged,stats.bonesSaved);
        stats={};lastReport=t;
    }
    Row* Bucket(const void* skeleton) noexcept {
        return rows+((Hash(skeleton)&(kRowSets-1))*kWays);
    }
    void Accept(const unsigned char* obj,const unsigned char* inst,unsigned period,bool insect) noexcept {
        if(!inst)return;
        const auto n=At<std::uint64_t>(inst,kCount);
        if(n<kMinBones || n>kMaxBones)return;
        const Identity id{obj,At<const void*>(obj,kSelfCtrl),At<const void*>(obj,0),At<const void*>(inst,0),At<const void*>(inst,kRecords),
                          At<const void*>(inst,kPose),static_cast<int>(n),At<int>(obj,insect ? kClingMode : kTrack),At<float>(obj,kHp)};
        if(!id.control || !id.definition || !id.records || !id.pose || !(id.hp>0.f && std::isfinite(id.hp)))return;
        Row* const set=Bucket(inst);
        Row* slot=nullptr;
        for(unsigned i=0;i<kWays;++i) {
            if(set[i].skeleton==inst) {slot=set+i;break;}
            if(set[i].generation!=generation && (!slot || set[i].generation<slot->generation))slot=set+i;
        }
        if(!slot){++stats.misses;return;}
        if(slot->generation==generation) {
            // A model shared between owners is not an animation LOD candidate.
            if(!slot->id.Matches(id))slot->period=0;
            return;
        }
        if(slot->skeleton!=inst || slot->generation+1!=generation || !slot->id.Matches(id) || slot->period!=period)
            slot->clip.Invalidate();
        slot->owner=ObjRef{obj,id.control};
        if(!slot->owner)return;
        slot->id=id;slot->skeleton=inst;slot->generation=generation;slot->period=period;
        slot->insect=insect;
        const unsigned bit=Hash(inst);
        mask[bit>>6]|=1ull<<(bit&63);
        if(insect)++stats.insectEligible;
        touched[generation&1u][offered++]=static_cast<unsigned short>(slot-rows);
    }
    void Enroll(const unsigned char* h,bool insect) noexcept {
        if(!h || h[kDead] || At<const void*>(h,kSelf)!=h)return;
        const auto vt=At<const unsigned char*>(h,0);
        // Player-controlled insects use cloned vtables. Only exact stock
        // foot soldiers or whitelisted stock swarm members are admitted.
        if(insect) {
            if(vt!=image+kOrdinaryAnt && vt!=image+kOrdinarySpider && vt!=image+kOrdinaryBee && vt!=image+kSmallDragon)return;
        } else if(vt!=image+0x17CDF28 && vt!=image+0x17D0FF8 && vt!=image+0x17CF5B8 && vt!=image+0x17CF100)return;
        auto* set=roster+((Hash(h)&(kRosterSets-1))*kRosterWays);
        ActorState* slot=nullptr;
        for(unsigned i=0;i<kRosterWays;++i) {
            if(set[i].owner.obj==h){slot=set+i;break;}
            if(set[i].seen!=generation && (!slot || set[i].seen<slot->seen))slot=set+i;
        }
        if(!slot || slot->seen==generation || memberCount>=kRosterSize)return;
        const auto* resource=At<const void*>(h,8);
        if(slot->owner.obj!=h || slot->owner.ctrl!=At<const void*>(h,kSelfCtrl) || slot->vt!=vt || slot->resource!=resource) {
            slot->owner=ObjRef{h,At<const void*>(h,kSelfCtrl)};
            if(!slot->owner)return;
            slot->vt=vt;slot->resource=resource;slot->insect=insect;
            slot->hp=At<float>(h,kHp);slot->recover=0;
            slot->eligible=!insect || SecondaryInsect(h,vt);
        }
        slot->seen=generation;
        if(slot->eligible)members[memberCount++]=static_cast<unsigned short>(slot-roster);
    }
    void Refresh() noexcept {
        // Re-discover spawned objects at 7.5 Hz. All action, ownership,
        // visibility and distance tests run every simulation tick.
        memberCount=0;
        const unsigned char* objects[kTeamLimit];
        for(const unsigned team:{static_cast<unsigned>(kTeamFriend),kEnemy}) {
            const unsigned n=perfcensus::CollectTeamObjects(team,objects,kTeamLimit);
            for(unsigned i=0;i<n;++i) {
                __try { Enroll(objects[i],team==kEnemy); } __except(EXCEPTION_EXECUTE_HANDLER) {}
            }
        }
        for(auto& a:roster)if(a.seen && a.seen!=generation){a.owner.Reset();a.seen=0;}
        lastWalk=generation;
    }
    void Select(ActorState& actor,const Eyes& eyes) noexcept {
        if(!objref::ExistsHeld(actor.owner))return;
        const auto* h=static_cast<const unsigned char*>(actor.owner.obj);
        const bool insect=actor.insect;
        if(h[kDead] || At<const void*>(h,0)!=actor.vt || At<const void*>(h,kSelf)!=h ||
           At<const void*>(h,8)!=actor.resource || At<unsigned>(h,kTeam)!=(insect ? kEnemy : kTeamFriend))return;
        const float hp=At<float>(h,kHp);
        const bool hurt=hp<actor.hp;
        actor.hp=hp;
        // InsectBase +FF0..3 is the four native attack/action intents
        // (docs/re/enemy-control-native-re.md). Leave the windup and
        // follow-through live even for a one-tick command or hit.
        const bool acting=insect ? At<unsigned>(h,kInsectCommand)!=0 :
            (h[kHumanPlayer] || h[kRagdoll] || h[kSupport]!=2 || At<const void*>(h,kHumanVehicleCtrl) ||
             (At<unsigned>(h,kState)&~2u) || (At<unsigned>(h,kLimits)&6u) ||
             At<const void*>(h,kLocked) || At<unsigned>(h,kTrigger));
        if(hurt || acting)actor.recover=(std::max)(actor.recover,insect || hurt ? 60u : 12u);
        if(actor.recover){--actor.recover;++stats.blocked;return;}
        if(insect) {
            const float radius=At<float>(h,kClingRadius);
            if(!(radius>.05f && radius<=4.f))return;
        }
        const unsigned period=eyes.Period(reinterpret_cast<const float*>(h+kMatrix),insect);
        if(!period)return;
        const auto* model=h+(insect ? kInsectModel : kModel);
        Accept(h,model+kInst,period,insect);
        Accept(h,At<const unsigned char*>(model,kBase+kLodInst),period,insect);
        const auto* lods=At<const unsigned char*>(model,kLods);
        const auto count=At<std::uint64_t>(model,kLodCount);
        if(lods && count<=8)for(std::uint64_t i=0;i<count;++i)
            Accept(h,At<const unsigned char*>(lods+i*kLodStride,kLodInst),period,insect);
    }
    void Prepare(const Eyes& eyes,SceneStep scene,float alpha) noexcept {
        ++frame;
        const bool stepped=!generation || step.count!=scene.count || step.scene!=scene.scene || step.mission!=scene.mission;
        // RenderAlpha returns 1 on the simulation frame (the live pose).
        // Subsequent render-only frames use the fraction of that same
        // tick. Treat its leading frame as time zero, never as its end.
        now={scene.count,stepped ? 0.f : (std::max)(now.alpha,alpha)};
        if(stepped) {
            if(step.scene!=scene.scene || step.mission!=scene.mission || scene.count-step.count>3 ||
               generation==UINT_MAX)Clear();
            step=scene;
            const unsigned previous=offered;
            ++generation;offered=0;
            std::memset(mask,0,sizeof mask);
            if(!lastWalk || generation-lastWalk>=8)Refresh();
            for(unsigned i=0;i<memberCount;++i) {
                __try { Select(roster[members[i]],eyes); } __except(EXCEPTION_EXECUTE_HANDLER) {}
            }
            for(unsigned i=0;i<kWords;++i)visible[i].store(mask[i],std::memory_order_relaxed);
            // Release vanished actors without walking hundreds of cold
            // clip records when only a few objects survived selection.
            for(unsigned i=0;i<previous;++i) {
                auto& row=rows[touched[(generation&1u)^1u][i]];
                if(row.generation!=generation) {
                    row.owner.Reset();row.skeleton=nullptr;row.clip.Invalidate();
                }
            }
        }
        ++stats.frames;stats.selected+=offered;
        Report();
    }
};

SRWLOCK lock=SRWLOCK_INIT;
Registry* registry=nullptr;   // process storage; Reset drops every scene weak count
std::atomic<bool> installed{false},active{false},uploading{false};
bool ViewAllowed(const Eyes& eyes) noexcept {
    if(!eyes.count || !Cfg().enabled || !Cfg().distantPose || GamePaused())return false;
    unsigned char* players[2]{};
    const int n=LocalPlayers(players,2);
    if(n<=0 || eyes.count<static_cast<unsigned>(n))return false;
    InfantryScopeCue scope{};
    if(InfantryScopeNow(&scope))return false;
    for(int i=0;i<n;++i)if(thermal::GetStatus(players[i]).requested!=thermal::Mode::optical)return false;
    return true;
}
}
void Register() noexcept {installed.store(true,std::memory_order_release);}
void End() noexcept {active.store(false,std::memory_order_release);}
void Reset() noexcept {
    End();
    AcquireSRWLockExclusive(&lock);
    if(registry)registry->Clear();
    ReleaseSRWLockExclusive(&lock);
}
void Begin(const Eyes& eyes,float alpha) noexcept {
    End();
    if(!installed.load(std::memory_order_acquire))return;
    const auto scene=SceneStepNow();
    if(!scene.scene || !ViewAllowed(eyes)) {
        if(registry && registry->generation)Reset();
        return;
    }
    if(!TryAcquireSRWLockExclusive(&lock))return;
    if(!registry)registry=new(std::nothrow) Registry;
    if(registry) {
        registry->Prepare(eyes,scene,alpha);
        active.store(registry->offered!=0,std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&lock);
}
bool Submit(unsigned char* skeleton,const unsigned char* records,const float* pose,int count,void* context,Upload upload) noexcept {
    if(!active.load(std::memory_order_acquire))return false;
    const unsigned bit=Hash(skeleton);
    if(!(visible[bit>>6].load(std::memory_order_relaxed)&(1ull<<(bit&63))) ||
       uploading.load(std::memory_order_acquire) ||
       !TryAcquireSRWLockExclusive(&lock))return false;
    const float* shown=nullptr;
    __try {
        auto& cache=*registry;
        if(uploading.load(std::memory_order_acquire) || !active.load(std::memory_order_relaxed))__leave;   // shown stays null: refused below
        Row* const set=cache.Bucket(skeleton);
        ++cache.stats.draws;
        for(unsigned i=0;i<kWays;++i) {
            auto& r=set[i];
            if(r.skeleton!=skeleton || r.generation!=cache.generation || !r.period)continue;
            ++cache.stats.matched;
            if(r.id.records!=records)++cache.stats.recordsMismatch;
            else if(r.id.pose!=pose)++cache.stats.poseMismatch;
            else if(r.id.bones!=count)++cache.stats.bonesMismatch;
            else if(r.id.definition!=At<const void*>(skeleton,0))++cache.stats.definitionMismatch;
            else if(thermal::WantsCapture())++cache.stats.thermal;
            else {
                if(r.insect)++cache.stats.insect;else ++cache.stats.human;
                auto& data=cache.data[&r-cache.rows];
                const auto result=r.clip.Draw(data,pose,count,cache.now,cache.frame,r.period,
                    [&](float* target) {native_bones::PaletteAvx(records,pose,target,count);});
                switch(result){
                case Clip::Result::sample:++cache.stats.samples;if(r.clip.pair)++cache.stats.smooth;break;
                case Clip::Result::warm:++cache.stats.warm;break;
                case Clip::Result::unchanged:++cache.stats.unchanged;break;
                case Clip::Result::interpolate:++cache.stats.interpolated;break;
                case Clip::Result::reuse:++cache.stats.reused;break;
                case Clip::Result::exact:++cache.stats.exact;break;
                }
                if(result!=Clip::Result::exact){
                    if(result!=Clip::Result::sample && result!=Clip::Result::warm)cache.stats.bonesSaved+=count;
                    shown=cache.transfer.Prepare(data,static_cast<unsigned>(count),result==Clip::Result::reuse);
                    if(shown)uploading.store(true,std::memory_order_release);
                }
                break;
            }
            r.clip.Invalidate();
            break;
        }
    } __finally {ReleaseSRWLockExclusive(&lock);}
    if(!shown)return false;
    // Staging is process-lifetime and only Submit writes it. Native upload
    // may re-enter or another worker may draw. Both use their own scratch
    // while this display is borrowed. Never hold the lock into the driver.
    __try {upload(skeleton+0x48,context,shown);}
    __finally {uploading.store(false,std::memory_order_release);}
    return true;
}
} // namespace crew::distant
