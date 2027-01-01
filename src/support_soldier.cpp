#include "support_soldier.h"
#include "support_net.h"
#include "mission_crew_radar.h"
#include "preload_set.h"
#include "support_call.h"
#include "memory.h"
#include "scene_object.h"
#include "mod_file.h"
#include "online_authority.h"
#include "hudtext.h"
#include "npc_tier.h"
#include <cmath>
#include <iterator>
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "netprobe.h"
#include "i18n.h"

namespace crew {
namespace support_native {
constexpr unsigned kCreate=0x11945E0,kDelete=0x118A1B0,kPreload=0x7A3780,kTeamCall=0x54EE70,kLevel=0x54E740,kFollow=0x54EC50;
constexpr unsigned kInitVtable=0x1762068;
constexpr unsigned kRegister=0x781950,kDeriveId=0x776790;
// A support soldier's weapon (npc_tier.h; docs/plans/feature-npc-weapon-tier.md). EDF.dll 0x678CCB46 RVAs:
//  - soldier_load_weapon (the human's constructor, 0x594498..0x5944A9): lea r8,[rbp+150h] (the 8 star bytes, memset 5
//    at 0x59436A); lea rdx,[rbp+188h] (the weapon path, an MSVC std::wstring); mov rcx,r13 (the human); call 0x58F360,
//    its result unused. The template's first weapon (index 0) is its main one in every kind (Root.cpk: the 14 templates;
//    a Fencer's index 1 its AI shield). 0x58F360 reads the path's c_str only (a long string: its pointer) for
//    CreateObject and the stars as a qword.
//  - the soldier's OnLevel (0x596820, SetLevel's vcall [vt+30h]): 0x5968AE mov rcx,[GameData]; 0x5968B5 call 0xD77B0
//    (rcx GameData, xmm1 the level/10): the difficulty's attack coefficient, stored by 0x5968C8 movss [rdi+1CF0h],xmm0
//    (the soldier in rdi; the only write of +0x1CF0 for a soldier). Its HP (0x59686D call 0xD7810) is untouched.
constexpr unsigned kLoadWeaponCtx=0x594498,kLoadWeaponSite=0x5944A9,kLoadWeapon=0x58F360;
constexpr unsigned kCoefCtx=0x5968AE,kCoefSite=0x5968B5,kCoef=0xD77B0,kCoefStore=0x5968C8;
const unsigned char kLoadWeaponCode[]={0x4C,0x8D,0x85,0x50,0x01,0x00,0x00,0x48,0x8D,0x95,0x88,0x01,0x00,0x00,0x49,0x8B,0xCD,0xE8};
const unsigned char kCoefCode[]={0x48,0x8B,0x0D,0xDB,0xBF,0xB1,0x01,0xE8};
const unsigned char kCoefStoreCode[]={0xF3,0x0F,0x11,0x87,0xF0,0x1C,0x00,0x00};
// An MSVC x64 std::wstring: a long one (capacity >= 8) holds its pointer first.
struct MsvcWide { const wchar_t* ptr; std::uint64_t unused; std::uint64_t size; std::uint64_t capacity; };
static_assert(sizeof(MsvcWide)==0x20);
using LoadWeaponFn=void*(__fastcall*)(void*,const MsvcWide*,const void*);
using CoefFn=float(__fastcall*)(void*,float);
LoadWeaponFn loadWeaponNext=nullptr;CoefFn coefNext=nullptr;
bool arms=false;   // both hooks in (InstallSupportSoldiers)
// The soldier Spawn is creating with a player weapon: its path and stars, given to the first weapon load (index 0) of
// the first human whose constructor loads one while it is set, which Spawn then checks is the soldier it got. A Fencer
// given a second hand (support_net.h Unit::offhand): that one to the same human's second load (index 1, the template's
// AI shield; WeaponSet 1), checked the same way.
struct ArmingLoad {
    wchar_t path[96]{};
    std::size_t length=0;
    alignas(8) std::uint8_t stars[npctier::kStarCount]{};
};
struct Arming {
    bool on=false,second=false;   // `second`: a second hand is given too
    int applied=0;                // the loads of `human` replaced so far (0, 1, 2)
    void* human=nullptr;
    ArmingLoad load[2]{};
};
Arming arming;
constexpr std::size_t kNetworkManager=0x20B2AC8;
constexpr std::size_t kObjectManager=0x20B2958,kPreloadManager=0x20B29A8;
// The stock Ranger templates, [weapon][leader] in SupportWeapon order (support_call.h): one class, model and CAS, each
// its own stock AI weapon (tests/support_soldier_native_audit.py reads them all from Root.cpk).
constexpr const wchar_t* kBodies[kSupportWeaponCount][2]={
    {L"app:/object/N601_COMMON_RANGER_AF.sgo",L"app:/object/N601_COMMON_RANGER_AF_LEADER.sgo"},
    {L"app:/object/N601_COMMON_RANGER_FL.sgo",L"app:/object/N601_COMMON_RANGER_FL_LEADER.sgo"},
    {L"app:/object/N601_COMMON_RANGER_RL.sgo",L"app:/object/N601_COMMON_RANGER_RL_LEADER.sgo"},
    {L"app:/object/N601_COMMON_RANGER_SG.sgo",L"app:/object/N601_COMMON_RANGER_SG_LEADER.sgo"},
    {L"app:/object/N601_COMMON_RANGER_SN.sgo",L"app:/object/N601_COMMON_RANGER_SN_LEADER.sgo"},
    // The Wing Divers and Fencers a composed load may hold (support_call.h; read from Root.cpk: PaleWing / HeavyArmor).
    {L"app:/object/N606_AIPALEWING_LANCE.sgo",L"app:/object/N606_AIPALEWING_LANCE_LEADER.sgo"},
    {L"app:/object/N606_AIPALEWING_LR.sgo",L"app:/object/N606_AIPALEWING_LR_LEADER.sgo"},
    {L"app:/object/N606_AIPALEWING_MS.sgo",L"app:/object/N606_AIPALEWING_MS_LEADER.sgo"},
    {L"app:/object/N606_AIPALEWING_IZN.sgo",L"app:/object/N606_AIPALEWING_IZN_LEADER.sgo"},
    {L"app:/object/N606_AIPALEWING_TB.sgo",L"app:/object/N606_AIPALEWING_TB_LEADER.sgo"},
    {L"app:/object/N607_AIHEAVYARMOR_SC.sgo",L"app:/object/N607_AIHEAVYARMOR_SC_LEADER.sgo"},
    {L"app:/object/N607_AIHEAVYARMOR_SMC.sgo",L"app:/object/N607_AIHEAVYARMOR_SMC_LEADER.sgo"},
    {L"app:/object/N607_AIHEAVYARMOR_SP.sgo",L"app:/object/N607_AIHEAVYARMOR_SP_LEADER.sgo"},
    {L"app:/object/N607_AIHEAVYARMOR_SSG.sgo",L"app:/object/N607_AIHEAVYARMOR_SSG_LEADER.sgo"},
    // The X-Morph infantry: our own bodies, written by the installer (an AssultSoldier on the plugin's model).
    {L"app:/object/EDF6VC_XM_SMALL_INFANTRY.sgo",L"app:/object/EDF6VC_XM_SMALL_INFANTRY_LEADER.sgo"},
    // The new classes (support_call.h zwVehicler / zwRuneBlade): our own bodies, written by tools/make_zw_classes.py from
    // the rifle Ranger with xgs_scene_object_class = ZwVehicler / ZwRuneBlade (soldier_factory.h: their clone-vtable
    // AssultSoldier), each with its class's own weapon (the Gyrojet pistol / the rune carbine).
    {L"app:/object/EDF6VC_ZW_VEHICLER.sgo",L"app:/object/EDF6VC_ZW_VEHICLER_LEADER.sgo"},
    {L"app:/object/EDF6VC_ZW_RUNEBLADE.sgo",L"app:/object/EDF6VC_ZW_RUNEBLADE_LEADER.sgo"},
    // The Air Raider (support_call.h airRaider): our own bodies, written by tools/make_air_raider_npc.py from the stock
    // player Air Raider (class Engineer: its model, CAS) with the N601 AI keys, Limpet Detector and gunship marker.
    {L"app:/object/EDF6VC_AIRRAIDER.sgo",L"app:/object/EDF6VC_AIRRAIDER_LEADER.sgo"},
};
const wchar_t* Body(std::uint32_t resource) noexcept {
    return IsSupportSoldierResource(resource) ?
        kBodies[static_cast<int>(SupportSoldierWeapon(resource))][IsSupportLeaderResource(resource) ? 1 : 0] : nullptr;
}
// The file name of a body that is one of ours (app:/object/EDF6VC_*), nullptr for a stock template in Root.cpk.
const wchar_t* OurFile(const wchar_t* body) noexcept {
    constexpr wchar_t kDir[]=L"app:/object/",kOurs[]=L"EDF6VC_";
    if(!body || _wcsnicmp(body,kDir,std::size(kDir)-1))return nullptr;
    const wchar_t* file=body+std::size(kDir)-1;
    return _wcsnicmp(file,kOurs,std::size(kOurs)-1) ? nullptr : file;
}
// Whether the installer wrote one of our bodies (Mods/OBJECT); tests replace it. A missing one is a broken install: the
// soldier is not preloaded and not spawned, no stand-in.
bool InstalledHere(const wchar_t* file) noexcept { return ModFileIn(L"OBJECT",file); }
bool (*installed)(const wchar_t* file) noexcept=&InstalledHere;
bool BodyInstalled(const wchar_t* body) noexcept {
    const wchar_t* file=OurFile(body);
    return !file || installed(file);
}
struct alignas(16) InitParam { const void* vtable; unsigned char rest[0x28]; };
static_assert(sizeof(InitParam)==0x30);
using CreateFn=unsigned char*(__fastcall*)(void*,const float*,const wchar_t*,InitParam*);
using DeleteFn=void(__fastcall*)(void*);
using TeamFn=void(__fastcall*)(void*,int,bool);
using LevelFn=void(__fastcall*)(void*,float);
using FollowFn=void(__fastcall*)(void*,void*,bool);
using PreloadFn=void(__fastcall*)(void*,const wchar_t*,int,int);
using RegisterFn=const unsigned char*(__fastcall*)(void*,ObjRef*,const unsigned char*);
CreateFn create=nullptr;DeleteFn destroy=nullptr;TeamFn team=nullptr;LevelFn level=nullptr;
FollowFn follow=nullptr;PreloadFn preloadFile=nullptr;
RegisterFn registerObject=nullptr;
using DeriveFn=void*(__fastcall*)(void*,const void*,unsigned);
DeriveFn deriveId=nullptr;
bool profile=false,preloaded=false,faulted=false;
void* missionManager=nullptr;
SupportSpawnFailure failure=SupportSpawnFailure::none;
SupportSpawnFailure firstFault=SupportSpawnFailure::none;
void RecordFault(SupportSpawnFailure cause) noexcept {
    if(!faulted)firstFault=cause;
    faulted=true;failure=firstFault;
}
// `armed`: it carries a player weapon (npc_tier.h): the player's attack coefficient (CoefHook), not the difficulty's.
struct Owned { ObjRef ref; unsigned epoch=0; bool held=false; bool armed=false; bool missionCrew=false; };
// Mission seats are accounted by the deployment registry. A large formation
// must never consume the player's separate allotment of support soldiers.
// Every active deployment must be able to own its entire wire plan.
constexpr unsigned kSupportLimit=support_net::kDeploymentRows*support_net::kMaxUnits;
constexpr unsigned kOwnedLimit=kSupportLimit+crewradar::kMost;
struct OwnedTable {
    Owned slots[kOwnedLimit]{};
    unsigned used=0;
    Owned* begin() noexcept {return slots;}
    Owned* end() noexcept {return slots+used;}
} owned;
unsigned epoch=0;

void ReleaseWeak(Owned& entry) noexcept {
    objref::Release(entry.ref.ctrl);
    entry=Owned{};
}
// The retained weak block remains readable after the object has died; never dereference the object first.
bool Live(const Owned& entry) noexcept {
    return objref::Exists(entry.ref);   // dead or not: a fallen soldier stays its entry's until it leaves the scene
}
Owned* FreeEntry(bool missionCrew) noexcept {
    unsigned count=0;
    Owned* free=nullptr;
    for(auto& entry:owned) {
        if(entry.ref && !Live(entry))ReleaseWeak(entry);
        if(!entry.ref) {
            if(!free)free=&entry;
        } else if(entry.missionCrew==missionCrew)++count;
    }
    if(count>=(missionCrew ? crewradar::kMost : kSupportLimit))return nullptr;
    if(free)return free;
    return owned.used<kOwnedLimit ? &owned.slots[owned.used++] : nullptr;
}
void* __fastcall LoadWeaponHook(void* human,const MsvcWide* path,const void* stars) noexcept {
    if(!arming.on || (arming.applied && human!=arming.human) || arming.applied>=(arming.second ? 2 : 1))
        return loadWeaponNext(human,path,stars);
    const ArmingLoad& l=arming.load[arming.applied];
    arming.human=human;++arming.applied;
    const MsvcWide mine{l.path,0,l.length,l.length};
    return loadWeaponNext(human,&mine,l.stars);
}
// A soldier this module made with a player weapon: the attack coefficient a player has (1, the weapon's own damage, as
// the requester's), not the difficulty's (docs/plans/feature-npc-weapon-tier.md). Every other soldier: the stock one.
// Only this mission's live entry for this very object: a dead armed soldier's entry stays until FreeEntry reaches it
// or the mission resets, and a new object at its address (another control block, objref.h ObjRef) is not it.
float __fastcall CoefHook(void* gameData,float scale,const void* soldier) noexcept {
    bool mine=false;
    if(soldier) {
        __try {
            for(const auto& entry:owned)if(entry.armed && entry.epoch==epoch && entry.ref.Is(soldier) && Live(entry)){mine=true;break;}
        } __except(EXCEPTION_EXECUTE_HANDLER){mine=false;}
    }
    return mine ? 1.0f : coefNext(gameData,scale);
}
bool Matrix(const float* m) noexcept {
    if(!m || !Readable(m,64))return false;
    for(unsigned i=0;i<16;++i)if(!std::isfinite(m[i]))return false;
    if(std::fabs(m[3])>0.001f || std::fabs(m[7])>0.001f || std::fabs(m[11])>0.001f || std::fabs(m[15]-1)>0.001f)return false;
    for(unsigned a=0;a<3;++a)for(unsigned b=a;b<3;++b) {
        float dot=0;for(unsigned i=0;i<3;++i)dot+=m[a*4+i]*m[b*4+i];
        if(std::fabs(dot-(a==b ? 1.0f : 0.0f))>0.01f)return false;
    }
    const float determinant=m[0]*(m[5]*m[10]-m[6]*m[9])-m[1]*(m[4]*m[10]-m[6]*m[8])+m[2]*(m[4]*m[9]-m[5]*m[8]);
    return determinant>0.99f;
}
// `local`: an unregistered soldier this machine may own alone: offline, or the host of a world with no other
// participant (support_dispatch.cpp LocalAuthority). Clients never create a local damaging copy.
bool Gate(bool replicated=false,bool local=false) noexcept {
    if(faulted){failure=firstFault;return false;}
    failure=SupportSpawnFailure::none;
    if(!Cfg().enabled){failure=SupportSpawnFailure::disabled;return false;}
    if(!profile){failure=SupportSpawnFailure::profile;return false;}
    if(!preloaded || !missionManager || At<void*>(image,kObjectManager)!=missionManager){failure=SupportSpawnFailure::mission;return false;}
    // CreateObject does not replicate creation. Until a reliable, ID-bound spawn event is installed,
    // registering just a host object would create an invisible client NPC and is deliberately rejected.
    if(!replicated && ((InSession() && !local) || !OnlineHostOnly())){failure=SupportSpawnFailure::onlineReplication;return false;}
    return true;
}
int SpawnFault(const char* stage,const EXCEPTION_POINTERS* error,const float* requested,const float* nativeMatrix,const void* soldier) noexcept {
    const auto record=error->ExceptionRecord;
    const auto address=reinterpret_cast<std::uintptr_t>(record->ExceptionAddress);
    const auto base=reinterpret_cast<std::uintptr_t>(image);
    const auto rva=address>=base ? address-base : 0;
    const auto access=record->NumberParameters>=2 ? record->ExceptionInformation[1] : 0;
    Log("SUPPORT soldier fault stage=%s code=%08lX at=%p EDF+%llX access=%p requestedMatrix=%p mod16=%u nativeMatrix=%p mod16=%u object=%p; spawning disabled for this process",
        stage,record->ExceptionCode,record->ExceptionAddress,static_cast<unsigned long long>(rva),reinterpret_cast<const void*>(access),requested,
        static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(requested)&15u),nativeMatrix,
        static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(nativeMatrix)&15u),soldier);
    return EXCEPTION_EXECUTE_HANDLER;
}
// `look`: a coloured copy of the resource's template (support_loadout.h SupportLookFile, app:/object/ spelling) the caller
// found preloaded (support_variants.h); nullptr: the stock template. Same class, AI weapon and setup either way.
// `weapon`: a player weapon it carries (npctier::PackArms, its kind's; support_net.h Unit::arms), 0: the template's.
// `offhand`: a Fencer's second hand (Unit::offhand, npctier::UnpackHand) in place of its AI shield, 0: the shield.
bool Spawn(const float* matrix,std::uint32_t resource,ObjRef* out,const unsigned char* netId=nullptr,bool local=false,
           bool registerNow=true,const wchar_t* look=nullptr,std::uint64_t weapon=0,std::uint64_t offhand=0,
           bool missionCrew=false) noexcept {
    *out=ObjRef{};
    if(!Gate(netId!=nullptr,local))return false;
    const wchar_t* const body=Body(resource) && look ? look : Body(resource);
    if(!body){failure=SupportSpawnFailure::transform;return false;}
    npctier::Arms carried,second;
    ArmingLoad loads[2]{};
    if(weapon || offhand) {
        // The weapon hooks not in, or arms not its kind's: never the template instead (it would not be the soldier every
        // machine builds). Validate refuses such a plan first; this is the last word.
        const SupportWeapon kind=SupportSoldierWeapon(resource);
        if(!arms || !weapon || !npctier::UnpackArms(weapon,kind,&carried) ||
           !npctier::ArmsPath(kind,carried,loads[0].path,std::size(loads[0].path)) ||
           !npctier::UnpackHand(offhand,kind,&second) ||
           (second.on && !npctier::HandPath(second,loads[1].path,std::size(loads[1].path)))) {
            Log("SUPPORT soldier weapon %016llX / %016llX not buildable here (hooks %d): not spawned",static_cast<unsigned long long>(weapon),
                static_cast<unsigned long long>(offhand),arms ? 1 : 0);
            failure=SupportSpawnFailure::setup;return false;
        }
        std::memcpy(loads[0].stars,carried.stars,sizeof(loads[0].stars));
        std::memcpy(loads[1].stars,second.stars,sizeof(loads[1].stars));
        for(auto& l:loads)l.length=wcslen(l.path);
    }
    // Its kind is offered, parsed and planned only when installed (support_call.h SupportKindInstalled): a plan of another
    // machine with it reaches here only past this machine's Validate, which refuses it first.
    if(!SupportKindInstalled(SupportSoldierWeapon(resource))) {
        Log("SUPPORT soldier %ls is not installed in Mods/OBJECT (the X-Morph model pack is missing); not spawned",
            OurFile(Body(resource)) ? OurFile(Body(resource)) : Body(resource));
        failure=SupportSpawnFailure::notInstalled;return false;
    }
    if(netId && (!InSession() || !Readable(netId,32) || At<unsigned>(netId,0xC)!=5 || !registerObject || !At<void*>(image,kNetworkManager))) {
        failure=SupportSpawnFailure::onlineReplication;return false;
    }
    if(!Matrix(matrix)){failure=SupportSpawnFailure::transform;return false;}
    Owned* entry=FreeEntry(missionCrew);
    if(!entry){failure=SupportSpawnFailure::capacity;return false;}
    unsigned char* soldier=nullptr;
    const char* volatile stage="create";
    const float* volatile nativeInput=nullptr;
    __try {
        // CreateObject stores this pointer verbatim at InitParam+8. SceneObject's constructor
        // 1189CB0..1189CCE uses MOVAPS for all four rows. Wire/Plan Unit.matrix is only float-aligned.
        alignas(16) float nativeMatrix[16];
        std::memcpy(nativeMatrix,matrix,sizeof(nativeMatrix));
        nativeInput=nativeMatrix;
        InitParam init{image+kInitVtable,{}};
        if(carried.on) {
            arming=Arming{};arming.on=true;arming.second=second.on;
            arming.load[0]=loads[0];arming.load[1]=loads[1];
        }
        soldier=create(missionManager,nativeMatrix,body,&init);
        const bool given=arming.on && arming.applied==(arming.second ? 2 : 1) && soldier && arming.human==soldier;
        const bool wanted=arming.on;
        arming=Arming{};
        if(!soldier){failure=SupportSpawnFailure::create;return false;}
        if(wanted && !given) {
            Log("SUPPORT soldier %ls: its weapon loads did not take %016llX / %016llX: deleted",body,static_cast<unsigned long long>(weapon),
                static_cast<unsigned long long>(offhand));
            failure=SupportSpawnFailure::setup;destroy(soldier);return false;
        }
        if(second.on)Log("SUPPORT soldier %ls: hands %u (set 0) / %u (set 1)",body,static_cast<unsigned>(carried.id),
                         static_cast<unsigned>(second.id));
        stage="identity";
        const auto ctrl=At<unsigned char*>(soldier,kSelfCtrl);
        if(!IsSoldierClass(soldier) || IsAnyPlayer(soldier) || !Readable(ctrl,16) || At<LONG>(ctrl,8)<=0) {
            failure=SupportSpawnFailure::wrongClass;destroy(soldier);return false;
        }
        // Retain only the weak count. The scene manager owns the actual soldier, exactly as CreateFriend.
        objref::Retain(ctrl);
        *entry=Owned{ObjRef::Of(soldier),epoch,true,carried.on,missionCrew};
        stage="team";
        team(soldier,2,true);
        stage="level";
        level(soldier,1.0f); // native difficulty scaling, not direct HP/weapon manipulation
        stage="recruit";
        Put<unsigned char>(soldier,0x540,1); // stock CreateFriend's recruitable flag
        if(At<int>(soldier,edf::kTeam)!=2){failure=SupportSpawnFailure::setup;destroy(soldier);ReleaseWeak(*entry);return false;}
        if(netId && registerNow) {
            stage="network";
            if(!RegisterSupportObject(soldier,netId)) {
                failure=SupportSpawnFailure::setup;destroy(soldier);ReleaseWeak(*entry);return false;
            }
        }
        *out=entry->ref;
        return true;
    } __except(SpawnFault(stage,GetExceptionInformation(),matrix,nativeInput,soldier)) {
        // A constructor fault may leave a partial object in the engine. Never retry that profile this process.
        RecordFault(soldier ? SupportSpawnFailure::setup : SupportSpawnFailure::create);
    }
    arming=Arming{};
    if(soldier) {
        __try { destroy(soldier); } __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
    if(entry->ref)ReleaseWeak(*entry);
    return false;
}
}

// The two weapon hooks (above): both or neither. Neither: soldiers come as the stock templates under the stock rule,
// and a plan giving one a weapon is refused (logged once here).
static void InstallSupportSoldierArms() noexcept {
    using namespace support_native;
    arms=false;
    bool load=false,coef=false;
    __try {
        load=Matches(kLoadWeaponCtx,kLoadWeaponCode,sizeof(kLoadWeaponCode));
        coef=Matches(kCoefCtx,kCoefCode,sizeof(kCoefCode)) && Matches(kCoefStore,kCoefStoreCode,sizeof(kCoefStoreCode));
    } __except(EXCEPTION_EXECUTE_HANDLER){load=coef=false;}
    if(!load || !coef){Log("SUPPORT arms: the weapon load / attack coefficient sites are not as read (load %d coef %d): soldiers keep their stock weapons",load,coef);return;}
    loadWeaponNext=reinterpret_cast<LoadWeaponFn>(image+kLoadWeapon);
    coefNext=reinterpret_cast<CoefFn>(image+kCoef);
    // mov r8,rdi (the soldier); mov rax,CoefHook; jmp rax: the call keeps its return address and shadow space.
    unsigned char stub[]={0x49,0x89,0xF8,0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto target=reinterpret_cast<std::uintptr_t>(&CoefHook);
    std::memcpy(stub+5,&target,8);
    void* const page=AllocateNearCode(image+kCoefSite,stub,sizeof(stub));
    if(!page){Log("SUPPORT arms: no code page near the attack coefficient call: soldiers keep their stock weapons");return;}
    bool changed=false;
    if(!RedirectCall(image+kCoefSite,image+kCoef,page,changed)) {
        Log("SUPPORT arms: the attack coefficient call not redirected%s: soldiers keep their stock weapons",changed ? " (half patched)" : "");
        if(!changed)VirtualFree(page,0,MEM_RELEASE);
        return;
    }
    changed=false;
    if(!RedirectCall(image+kLoadWeaponSite,image+kLoadWeapon,reinterpret_cast<void*>(&LoadWeaponHook),changed)) {
        // The coefficient hook alone changes nothing: no soldier is armed without the load hook.
        Log("SUPPORT arms: the weapon load call not redirected%s: soldiers keep their stock weapons",changed ? " (half patched)" : "");
        return;
    }
    arms=true;
    Log("SUPPORT arms: weapon load (EDF+%X) and attack coefficient (EDF+%X) hooked",kLoadWeaponSite,kCoefSite);
}
void NoteSupportKindsInstalled() noexcept {
    using namespace support_native;
    for(int k=0;k<kSupportWeaponCount;++k) {
        const bool here=BodyInstalled(kBodies[k][0]) && BodyInstalled(kBodies[k][1]);
        SetSupportKindInstalled(static_cast<SupportWeapon>(k),here);
        if(!here)Log("SUPPORT soldier kind %d not installed (%ls / %ls missing in Mods/OBJECT: the X-Morph model pack / make_zw_classes / make_air_raider_npc): not offered, never planned",
                     k,OurFile(kBodies[k][0]),OurFile(kBodies[k][1]));
    }
}
bool InstallSupportSoldiers() noexcept {
    using namespace support_native;
    struct Signature { unsigned rva; unsigned char bytes[16]; };
    const Signature signatures[]={
        {kCreate,{0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0xD9}},
        {kPreload,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48}},
        {kTeamCall,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x41}},
        {kLevel,{0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x8D}},
        {kFollow,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48}}
    };
    profile=false;
    __try {
        for(const auto& s:signatures)if(!Matches(s.rva,s.bytes,sizeof(s.bytes)))return false;
        if(!Matches(kDelete,scene::kDeleteObjectEntry,sizeof(scene::kDeleteObjectEntry)))return false;   // scene_object.h
        create=reinterpret_cast<CreateFn>(image+kCreate);destroy=reinterpret_cast<DeleteFn>(image+kDelete);
        preloadFile=reinterpret_cast<PreloadFn>(image+kPreload);team=reinterpret_cast<TeamFn>(image+kTeamCall);
        level=reinterpret_cast<LevelFn>(image+kLevel);follow=reinterpret_cast<FollowFn>(image+kFollow);
        const unsigned char registerSig[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24};
        if(!Matches(kRegister,registerSig,sizeof(registerSig)))return false;
        const unsigned char deriveSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x33,0xC0,0x0F,0x57,0xC0,0x48};
        if(!Matches(kDeriveId,deriveSig,sizeof(deriveSig)))return false;
        registerObject=reinterpret_cast<RegisterFn>(image+kRegister);
        deriveId=reinterpret_cast<DeriveFn>(image+kDeriveId);
        profile=true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    if(profile)InstallSupportSoldierArms();
    return profile;
}
bool SupportSoldierArmsReady() noexcept { return support_native::profile && support_native::arms; }
void ResetSupportSoldiers() noexcept {
    using namespace support_native;
    preloaded=false;missionManager=nullptr;++epoch;
    // Mission teardown owns deletion. Release retained weak blocks only; no call into a previous scene.
    for(auto& entry:owned)ReleaseWeak(entry);
    owned.used=0;
}
void PreloadSupportSoldiers() noexcept {
    using namespace support_native;
    ResetSupportSoldiers();
    if(!profile || faulted || !Cfg().enabled)return;
    __try {
        void* mgr=At<void*>(image,kPreloadManager);
        missionManager=At<void*>(image,kObjectManager);
        if(!mgr || !missionManager)return;
        bool any=false;
        for(int k=0;k<kSupportWeaponCount;++k)
            if(preload::Want(preload::Soldier(k)) && SupportKindInstalled(static_cast<SupportWeapon>(k))) {
                for(const wchar_t* path:kBodies[k])preloadFile(mgr,path,2,-1);
                any=true;
            }
        preloaded=any;   // none in this mission's set (PreloadMode=2): no soldier is made
    } __except(SpawnFault("preload",GetExceptionInformation(),nullptr,nullptr,nullptr)) {
        preloaded=false;RecordFault(SupportSpawnFailure::mission);
    }
}
bool SupportSoldiersReady() noexcept { return support_native::Gate(true); }
bool SupportSoldierRoom(unsigned count) noexcept {
    using namespace support_native;
    if(!count)return true;
    unsigned occupied=0;
    for(auto& entry:owned) {
        if(entry.ref && !Live(entry))ReleaseWeak(entry);
        if(entry.ref && !entry.missionCrew)++occupied;
    }
    if(count<=kSupportLimit-occupied)return true;
    failure=SupportSpawnFailure::capacity;
    Log("SUPPORT no room for whole group: owned=%u requested=%u limit=%u",occupied,count,kSupportLimit);
    return false;
}
bool HoldSupportSoldier(const ObjRef& soldier,bool held) noexcept {
    using namespace support_native;
    if(!soldier || !missionManager || At<void*>(image,kObjectManager)!=missionManager)return false;
    __try {
        for(auto& entry:owned)if(entry.epoch==epoch && entry.ref.obj==soldier.obj && entry.ref.ctrl==soldier.ctrl &&
                                Live(entry) && !At<unsigned char>(entry.ref.obj,kDead)) {
            entry.held=held;return true;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
bool SupportSoldierHeld(const void* soldier) noexcept {
    using namespace support_native;
    if(!soldier || !missionManager || At<void*>(image,kObjectManager)!=missionManager)return false;
    __try {
        for(const auto& entry:owned)if(entry.epoch==epoch && entry.ref.obj==soldier && entry.held && Live(entry) &&
                                      !At<unsigned char>(entry.ref.obj,kDead))return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
SupportSpawnFailure SupportSoldierLastFailure() noexcept { return support_native::faulted ? support_native::firstFault : support_native::failure; }
const wchar_t* SupportSoldierFailureText() noexcept {
    if(support_native::faulted) {
        switch(support_native::firstFault) {
        case SupportSpawnFailure::create:return EDF_TR(L"本进程因支援士兵构造异常已停止生成，请重启游戏");
        case SupportSpawnFailure::setup:return EDF_TR(L"本进程因支援士兵配置异常已停止生成，请重启游戏");
        case SupportSpawnFailure::mission:return EDF_TR(L"本进程因支援资源预载异常已停止生成，请重启游戏");
        default:return EDF_TR(L"本进程因支援异常已停止生成，请重启游戏");
        }
    }
    switch(support_native::failure) {
    case SupportSpawnFailure::none:return L"";
    case SupportSpawnFailure::disabled:return EDF_TR(L"支援已关闭");
    case SupportSpawnFailure::profile:return EDF_TR(L"士兵创建接口不可用");
    case SupportSpawnFailure::mission:return EDF_TR(L"本关尚未预载支援士兵");
    case SupportSpawnFailure::onlineReplication:return EDF_TR(L"联机支援需要已验证的兵员生成同步");
    case SupportSpawnFailure::transform:return EDF_TR(L"支援入口坐标无效");
    case SupportSpawnFailure::capacity:return EDF_TR(L"支援兵员已达上限");
    case SupportSpawnFailure::create:return EDF_TR(L"创建支援士兵失败");
    case SupportSpawnFailure::wrongClass:return EDF_TR(L"支援资源未生成真实士兵");
    case SupportSpawnFailure::setup:return EDF_TR(L"支援士兵配置失败");
    case SupportSpawnFailure::notInstalled:return hudtext::Tr(hudtext::Tx::supportKindNotInstalled);
    }
    return EDF_TR(L"支援不可用");
}
bool SpawnSupportSoldier(const float* matrix,ObjRef* out) noexcept {
    if(!out)return false;
    return support_native::Spawn(matrix,kSupportRangerResource,out);
}
bool ApplySupportSoldierSpawn(const float* matrix,bool leader,const unsigned char* id,ObjRef* out) noexcept {
    if(!out)return false;
    return support_native::Spawn(matrix,leader ? kSupportLeaderResource : kSupportRangerResource,out,id);
}
bool ApplySupportSoldierResource(const float* matrix,std::uint32_t resource,const unsigned char* id,bool local,ObjRef* out,
                                 const wchar_t* look,std::uint64_t weapon,std::uint64_t offhand) noexcept {
    if(!out)return false;
    return support_native::Spawn(matrix,resource,out,id,local && !id,true,look,weapon,offhand);
}
bool ApplyMissionCrewSoldier(const float* matrix,std::uint32_t resource,const unsigned char* id,ObjRef* out,
                             const wchar_t* look,std::uint64_t weapon,std::uint64_t offhand) noexcept {
    if(!out)return false;
    return support_native::Spawn(matrix,resource,out,id,false,true,look,weapon,offhand,true);
}
bool CreateSupportSoldierUnregistered(const float* matrix,std::uint32_t resource,const unsigned char* id,bool local,ObjRef* out,
                                      const wchar_t* look,std::uint64_t weapon,std::uint64_t offhand) noexcept {
    if(!out)return false;
    return support_native::Spawn(matrix,resource,out,id,local && !id,false,look,weapon,offhand);
}
bool RegisterSupportObject(const void* object,const unsigned char* id) noexcept {
    using namespace support_native;
    if(!profile || !registerObject || !InSession() || !Readable(object,0x138) || !Readable(id,32))return false;
    __try {
        if(At<unsigned>(object,0x128)&3u || At<unsigned>(id,0xC)!=5)return false;
        void* mgr=At<void*>(image,kNetworkManager);
        auto* ctrl=At<unsigned char*>(object,kSelfCtrl);
        if(!mgr || !Readable(ctrl,16) || At<LONG>(ctrl,8)<=0)return false;
        ObjRef consumed=ObjRef::Of(object);
        objref::Retain(ctrl);   // the weak handed to the registration (it is the game's to let go)
        const auto registered=registerObject(mgr,&consumed,id);
        const unsigned expected=OnlineHostOnly() ? 2u : 1u;
        return registered && Readable(registered,32) && std::memcmp(registered,id,20)==0 && std::memcmp(registered+24,id+24,8)==0 &&
            (At<unsigned>(object,0x128)&3u)==expected && At<void*>(object,0x130);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool DeriveSupportSoldierNetId(const void* anchor,unsigned ordinal,unsigned char* out) noexcept {
    return OnlineHostOnly() && DeriveChildNetId(anchor,ordinal,out);
}
bool DeriveChildNetId(const void* anchor,unsigned ordinal,unsigned char* out) noexcept {
    using namespace support_native;
    if(!out || !profile || !deriveId || !InSession() || !Readable(anchor,0x138))return false;
    __try {
        if(!(At<unsigned>(anchor,0x128)&3u))return false;
        const auto ctrl=At<const unsigned char*>(anchor,0x130);
        if(!Readable(ctrl,16) || At<LONG>(ctrl,0)<=0)return false;
        const auto entry=At<const void*>(ctrl,8);
        if(!Readable(entry,0x28))return false;
        std::memset(out,0,32); // Native constructor leaves the four padding bytes at +14h unwritten.
        deriveId(out,entry,ordinal);
        return At<unsigned>(out,0xC)==5 && At<unsigned>(out,4)==ordinal;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool ReadNativeObjectId(const unsigned char* object,unsigned char* out) noexcept {
    if(!out || !Readable(object,0x138))return false;
    __try {
        if(!(At<unsigned>(object,0x128)&3u))return false;
        const auto ctrl=At<const unsigned char*>(object,0x130);
        if(!Readable(ctrl,16) || At<LONG>(ctrl,0)<=0)return false;
        const auto entry=At<const unsigned char*>(ctrl,8);
        if(!Readable(entry,0x28))return false;
        std::memset(out,0,32);
        std::memcpy(out,entry+8,20);std::memcpy(out+24,entry+32,8);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool FollowSupportSoldier(const ObjRef& soldier,const ObjRef& leader) noexcept {
    using namespace support_native;
    Owned *s=nullptr,*l=nullptr;
    for(auto& entry:owned)if(entry.epoch==epoch && Live(entry)) {
        if(entry.ref.obj==soldier.obj && entry.ref.ctrl==soldier.ctrl)s=&entry;
        if(entry.ref.obj==leader.obj && entry.ref.ctrl==leader.ctrl)l=&entry;
    }
    if(!s || s==l)return false;
    __try {
        const auto top=static_cast<const unsigned char*>(leader.obj);
        if(!l && (!Readable(top,0x550) || !IsAnyPlayer(top) || !leader.Is(top) ||
                  !Readable(leader.ctrl,16) || At<LONG>(leader.ctrl,8)<=0 || (At<unsigned char>(top,0x18)&4)))return false;
        const void* ancestor=leader.obj;
        for(unsigned i=0;ancestor;++i) {
            if(i>=kOwnedLimit || ancestor==s->ref.obj || !Readable(ancestor,0x550))return false;
            ancestor=At<const void*>(ancestor,0x548);
        }
        follow(const_cast<void*>(s->ref.obj),const_cast<void*>(leader.obj),false);
        return At<const void*>(s->ref.obj,0x548)==leader.obj;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool DeleteSupportSoldier(const ObjRef& soldier) noexcept {
    using namespace support_native;
    for(auto& entry:owned)if(entry.epoch==epoch && entry.ref.obj==soldier.obj && entry.ref.ctrl==soldier.ctrl && entry.ref) {
        if(Live(entry))destroy(const_cast<void*>(entry.ref.obj));
        ReleaseWeak(entry);return true;
    }
    return false;
}
bool SpawnSupportSquad(SupportSquadKind kind,const float* matrices,unsigned count,SupportSquad* out) noexcept {
    using namespace support_native;
    if(!out)return false;
    *out=SupportSquad{};
    const unsigned expected=kind==SupportSquadKind::rangerSquad ? 4u : kind==SupportSquadKind::rangerPlatoon ? 12u : 0u;
    if(!Gate())return false;
    if(!expected || count!=expected || !matrices || !Readable(matrices,count*64)) {failure=SupportSpawnFailure::transform;return false;}
    if(!SupportSoldierRoom(count))return false;
    for(unsigned i=0;i<count;++i)if(!Matrix(matrices+16*i)){failure=SupportSpawnFailure::transform;return false;}
    for(unsigned i=0;i<count;++i) {
        const bool leader=i%4==0;
        if(!Spawn(matrices+16*i,leader ? kSupportLeaderResource : kSupportRangerResource,&out->members[i]))break;
        ++out->count;
        if(leader)out->leaders[out->leaderCount++]=out->members[i];
        else {
            bool followed=false;
            __try {
                void* object=const_cast<void*>(out->members[i].obj);
                void* top=const_cast<void*>(out->leaders[out->leaderCount-1].obj);
                follow(object,top,false);
                followed=At<void*>(object,0x548)==top;
            } __except(EXCEPTION_EXECUTE_HANDLER) {}
            if(!followed){failure=SupportSpawnFailure::setup;break;}
        }
        if(i+1==count)return true;
    }
    const SupportSpawnFailure why=failure;
    for(unsigned i=out->count;i>0;--i)DeleteSupportSoldier(out->members[i-1]);
    *out=SupportSquad{};failure=why;
    return false;
}
}
