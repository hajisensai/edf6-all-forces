// npc_arms.cpp offline (docs/plans/feature-npc-weapon-tier.md): the weapon load bookkeeping of a plan's soldiers across the
// mission boundary and a queue that did not take, with the preload recorded and the resource manager's state (its
// map, in-progress list and WorkThreads, as npc_arms.cpp reads them) built here. No game.
#include "../src/npc_arms.cpp"
#include "../src/commander_logic.h"
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <initializer_list>
#include "../src/edf_layout.h"
#include "../src/config.h"
#include "../src/plugin_log.h"

namespace crew {
unsigned char* image=nullptr;
Config cfg{};
const Config& Cfg() noexcept { return cfg; }
void Log(const char*,...) noexcept {}
// The inventory fixture has no active mission or level cap.
bool SupportMissionLevel(std::int32_t&,float&,int&) noexcept { return false; }
bool armsReady=false;
bool SupportSoldierArmsReady() noexcept { return armsReady; }
unsigned char* WeaponRecord(unsigned char*,std::uint32_t) noexcept { return nullptr; }
// The live player soldier (npc_arms.cpp ReadLive): its vtable's slot 83 answers `liveClass`, each weapon of its list
// [+0x1950] (count +0x1960) is a pointer to its SGO file name, as stores.h WeaponFile hands it (upper case, ".SGO").
unsigned char* liveSoldier=nullptr;
int liveClass=0;
unsigned char* PlayerHuman() noexcept { return liveSoldier; }
bool IsSoldierClass(const void* human) noexcept { return human && human==liveSoldier; }
const wchar_t* WeaponFile(const unsigned char* w,std::size_t* length) noexcept {
    *length=0;
    if(!w)return nullptr;
    const wchar_t* name=*reinterpret_cast<const wchar_t* const*>(w);
    *length=std::wcslen(name);
    return name;
}
}
namespace {
using namespace crew;
int checks=0;
void Check(bool ok,const char* what){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",what);std::exit(1);}}
int queued=0;bool queueFaults=false;
// The resource manager: its lock (+0xC0), map head (+0x110) and size, WorkThreads (+0x148, 0x90 each); the in-progress
// list head at EDF+0x20B3888. Keys built here from the path independently: a-z upper, '/' as '\', the unit sum.
alignas(16) unsigned char preloadMgr[0x400]{},objectMgr[64]{};
constexpr int kNodes=64;
alignas(16) unsigned char nodes[kNodes][0x60]{};
wchar_t texts[kNodes][96]{};
int used=0;
alignas(16) unsigned char mapHead[0x60]{},listHead[0x60]{};
wchar_t queuedPaths[32][96]{};int queuedCount=0;
void Norm(const wchar_t* path,wchar_t* out) {
    int i=0;
    for(;path[i];++i)out[i]=(path[i]>=L'a' && path[i]<=L'z') ? static_cast<wchar_t>(path[i]-32) : path[i]==L'/' ? L'\\' : path[i];
    out[i]=0;
}
// A key (+0 pointer / inline units, +0x10 size, +0x18 capacity, +0x20 sum, +0x28 / +0x2C the load's flags) for `path`.
void SetKey(unsigned char* k,wchar_t* text,const wchar_t* path,std::int32_t kind,std::int32_t all) {
    Norm(path,text);
    const std::size_t n=wcslen(text);
    std::uint32_t sum=0;for(std::size_t i=0;i<n;++i)sum+=text[i];
    if(n<8){std::memcpy(k,text,(n+1)*sizeof(wchar_t));Put<std::size_t>(k,0x18,7);}
    else{Put<const wchar_t*>(k,0,text);Put<std::size_t>(k,0x18,n|7);}
    Put<std::size_t>(k,0x10,n);Put<std::uint32_t>(k,0x20,sum);Put<std::int32_t>(k,0x28,kind);Put<std::int32_t>(k,0x2C,all);
}
bool KeyLess(const unsigned char* a,const unsigned char* b) {   // 0x7A1F18's order: the flags, the sum, the units, the size
    for(std::size_t at:{std::size_t{0x28},std::size_t{0x2C}})
        if(At<std::int32_t>(a,at)!=At<std::int32_t>(b,at))return At<std::int32_t>(a,at)<At<std::int32_t>(b,at);
    if(At<std::uint32_t>(a,0x20)!=At<std::uint32_t>(b,0x20))return At<std::uint32_t>(a,0x20)<At<std::uint32_t>(b,0x20);
    const auto* ta=At<std::size_t>(a,0x18)>=8 ? At<const wchar_t*>(a,0) : reinterpret_cast<const wchar_t*>(a);
    const auto* tb=At<std::size_t>(b,0x18)>=8 ? At<const wchar_t*>(b,0) : reinterpret_cast<const wchar_t*>(b);
    const std::size_t na=At<std::size_t>(a,0x10),nb=At<std::size_t>(b,0x10);
    for(std::size_t i=0;i<na && i<nb;++i)if(ta[i]!=tb[i])return ta[i]<tb[i];
    return na<nb;
}
void ClearMap() {
    Put<unsigned char*>(mapHead,0,mapHead);Put<unsigned char*>(mapHead,8,mapHead);Put<unsigned char*>(mapHead,0x10,mapHead);
    Put<std::uint8_t>(mapHead,0x19,1);Put<std::size_t>(preloadMgr,0x118,0);
}
// A map node for `path` with the load's flags, put by the order the game's map keeps.
void MapFile(const wchar_t* path,std::int32_t kind=2,std::int32_t all=-1) {
    Check(used<kNodes,"test nodes");
    unsigned char* const n=nodes[used];SetKey(n+0x20,texts[used],path,kind,all);++used;
    Put<unsigned char*>(n,0,mapHead);Put<unsigned char*>(n,0x10,mapHead);Put<std::uint8_t>(n,0x19,0);
    unsigned char* parent=mapHead;unsigned char* at=At<unsigned char*>(mapHead,8);bool left=false;
    while(!At<std::uint8_t>(at,0x19)){parent=at;left=KeyLess(n+0x20,at+0x20);at=At<unsigned char*>(at,left ? 0 : 0x10);}
    Put<unsigned char*>(n,8,parent);
    if(parent==mapHead)Put<unsigned char*>(mapHead,8,n);
    else Put<unsigned char*>(parent,left ? 0 : 0x10,n);
    Put<std::size_t>(preloadMgr,0x118,At<std::size_t>(preloadMgr,0x118)+1);
}
// Every load queued so far completes: its file enters the map.
void Finish() { for(int i=0;i<queuedCount;++i)MapFile(queuedPaths[i]);queuedCount=0; }
// WorkThread `t` busy (or not) loading `path`.
void Busy(int t,const wchar_t* path) {
    unsigned char* const w=preloadMgr+0x148+t*0x90;
    Put<std::uint8_t>(w,0x5C,path ? 1 : 0);
    if(path){Check(used<kNodes,"test nodes");SetKey(w+0x60,texts[used++],path,0,0);}
}
// The in-progress list holds `path` alone (nullptr: empty).
alignas(16) unsigned char listNode[0x60]{};
void Loading(const wchar_t* path) {
    Put<std::size_t>(image,kLoadingList+8,path ? 1 : 0);
    if(!path){Put<unsigned char*>(listHead,0,listHead);Put<unsigned char*>(listHead,8,listHead);return;}
    Check(used<kNodes,"test nodes");SetKey(listNode+0x10,texts[used++],path,2,-1);
    Put<unsigned char*>(listHead,0,listNode);Put<unsigned char*>(listHead,8,listNode);
    Put<unsigned char*>(listNode,0,listHead);Put<unsigned char*>(listNode,8,listHead);
}
void FakePreload(void*,const wchar_t* path,std::int32_t kind,std::int32_t all) {
    Check(kind==2 && all==-1,"stock resource preload flags");
    if(queueFaults)RaiseException(0xE0420010,0,0,nullptr);
    ++queued;
    Check(queuedCount<32,"test queue");wcscpy_s(queuedPaths[queuedCount++],path);
}
bool LockFree() {
    const auto& cs=*reinterpret_cast<const CRITICAL_SECTION*>(preloadMgr+0xC0);
    return cs.OwningThread==nullptr && cs.RecursionCount==0;
}
support_net::Plan RiflePlan(int id) {
    support_net::Plan plan{};
    plan.count=1;
    plan.units[0].resourceId=SupportSoldierResource(SupportWeapon::rifle,false);
    npctier::Arms a;a.on=true;a.id=static_cast<std::uint16_t>(id);
    plan.units[0].arms=npctier::PackArms(a);
    return plan;
}
}
int main() {
    using support_net::PlanResult;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x20C0000,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    Check(image!=nullptr,"private image");
    Put<void*>(image,kPreloadMgr,preloadMgr);Put<void*>(image,kObjectMgr,objectMgr);
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(preloadMgr+0xC0));
    Put<unsigned char*>(preloadMgr,0x110,mapHead);ClearMap();
    Put<unsigned char*>(image,kLoadingList,listHead);Loading(nullptr);
    profileState=1;preloadFn=&FakePreload;weaponload::allSites=true;
    const auto plan=RiflePlan(26);
    Check(NpcArmsLoaded(plan)==PlanResult::pending && queued==1,"a weapon not loaded this mission: its load queued, pending");
    Check(NpcArmsLoaded(plan)==PlanResult::pending && queued==1,"still loading: not queued again");
    Finish();
    Check(NpcArmsLoaded(plan)==PlanResult::ready && queued==1,"its load complete: ready");
    Check(NpcArmsLoaded(plan)==PlanResult::ready && queued==1,"loaded this mission: ready at once");
    // 2026-11-09 review F2: the next mission, the same object manager (a startup singleton, or the same heap block).
    // The mission start begins the sets empty: the last mission's loads are not taken for this one's.
    ClearMap();
    PreloadNpcArms();
    Check(NpcArmsLoaded(plan)==PlanResult::pending && queued==2,"the next mission, same object manager: queued again, pending");
    Finish();
    Check(NpcArmsLoaded(plan)==PlanResult::ready,"the next mission's load complete: ready");
    // A pending load at the mission boundary is not carried over either.
    const auto other=RiflePlan(3);
    ClearMap();
    Check(NpcArmsLoaded(other)==PlanResult::pending && queued==3,"another weapon: queued");
    PreloadNpcArms();
    Check(NpcArmsLoaded(other)==PlanResult::pending && queued==4,"the last mission's pending load: asked for again");
    // Another object manager between mission starts still clears the sets (Follow).
    Finish();
    Check(NpcArmsLoaded(other)==PlanResult::ready,"loaded");
    alignas(16) static unsigned char nextMgr[64]{};
    Put<void*>(image,kObjectMgr,nextMgr);ClearMap();
    Check(NpcArmsLoaded(other)==PlanResult::pending && queued==5,"another object manager: queued again");
    // 2026-11-09 review F3: a queue that faulted (0x7A3780's SEH) leaves nothing asked for, so a later completion
    // (the queue empty) never marks that never-queued weapon loaded.
    PreloadNpcArms();
    const auto third=RiflePlan(6);
    queueFaults=true;
    Check(NpcArmsLoaded(third)==PlanResult::refused && queued==5,"the queue faulted: refused");
    queueFaults=false;
    Check(NpcArmsLoaded(third)==PlanResult::pending && queued==6,
          "the next plan with the weapon whose queue faulted: queued now, never taken for loaded");
    Finish();
    Check(NpcArmsLoaded(third)==PlanResult::ready,"then loaded on completion");
    // No preload manager: refused, nothing asked for.
    PreloadNpcArms();
    Put<void*>(image,kPreloadMgr,nullptr);
    Check(NpcArmsLoaded(third)==PlanResult::refused && queued==6,"no preload manager: refused");
    Put<void*>(image,kPreloadMgr,preloadMgr);
    Check(NpcArmsLoaded(third)==PlanResult::ready && queued==7,"the manager back: queued, then (done) ready");
    // 2026-11-21 (docs/plans/feature-npc-weapon-tier.md 2.5): a Fencer's second hand is loaded as its main one; a second hand
    // alone, or one that is no Fencer hand weapon, refused.
    {PreloadNpcArms();ClearMap();
     support_net::Plan fencer{};fencer.count=1;fencer.units[0].resourceId=SupportSoldierResource(SupportWeapon::fencerPileBanker,false);
     npctier::Arms spear;spear.on=true;spear.id=715;npctier::Arms dexter;dexter.on=true;dexter.id=773;
     fencer.units[0].arms=npctier::PackArms(spear);fencer.units[0].offhand=npctier::PackArms(dexter);
     const int before=queued;
     Check(NpcArmsLoaded(fencer)==PlanResult::pending && queued==before+2,"both hands queued");
     Finish();Check(NpcArmsLoaded(fencer)==PlanResult::ready && queued==before+2,"both loaded: ready");
     auto alone=fencer;alone.units[0].arms=0;
     Check(NpcArmsLoaded(alone)==PlanResult::refused,"a second hand alone refused");
     auto rifle=fencer;npctier::Arms r;r.on=true;r.id=26;rifle.units[0].offhand=npctier::PackArms(r);
     Check(NpcArmsLoaded(rifle)==PlanResult::refused,"a rifle as a second hand refused");}
    // 2026-11-30 (pr453-340db0d1): each file this asked for is looked up on its own. Another load still going on
    // (another file in the in-progress list, a WorkThread busy with it, more queued) holds none of this plan's weapons.
    {PreloadNpcArms();ClearMap();
     const auto plan5=RiflePlan(26);
     const int before=queued;
     Check(NpcArmsLoaded(plan5)==PlanResult::pending && queued==before+1,"queued");
     wchar_t mine[96];wcscpy_s(mine,queuedPaths[queuedCount-1]);queuedCount=0;
     MapFile(L"app:/object/unrelated_mission_big_map.sgo",0,0);
     Loading(L"app:/object/another_load_going_on.sgo");Busy(1,L"app:/object/another_load_going_on.sgo");
     FakePreload(nullptr,L"app:/object/queued_after.sgo",2,-1);queuedCount=0;
     Check(NpcArmsLoaded(plan5)==PlanResult::pending && LockFree(),"its own file not yet in the map: pending, the lock left");
     MapFile(mine);Busy(2,mine);
     Check(NpcArmsLoaded(plan5)==PlanResult::pending,"in the map, its WorkThread still busy (its dependencies): pending");
     Busy(2,nullptr);Loading(mine);
     Check(NpcArmsLoaded(plan5)==PlanResult::pending,"in the in-progress list: pending");
     Loading(L"app:/object/another_load_going_on.sgo");
     {weaponload::Active nested(mine,std::wcslen(mine));
      Check(NpcArmsLoaded(plan5)==PlanResult::pending,"mapped only as a nested load: wait until its dependencies finish");}
     Check(NpcArmsLoaded(plan5)==PlanResult::ready && LockFree(),
           "this file loaded while another load is still going on: ready (the global query would have waited)");
     Busy(1,nullptr);Loading(nullptr);
     // Loaded by another load with other flags (the worker's in-progress test is by path): the same file.
     PreloadNpcArms();ClearMap();
     Check(NpcArmsLoaded(plan5)==PlanResult::pending,"the next mission: queued again");
     queuedCount=0;MapFile(mine,0,0);
     Check(NpcArmsLoaded(plan5)==PlanResult::ready,"the file mapped under other load flags: ready");
     PreloadNpcArms();ClearMap();Loading(mine);
     {weaponload::Active nested(mine,std::wcslen(mine));
      Check(NpcArmsLoaded(plan5)==PlanResult::pending,"a listed non-mapped file can still be in its loader");}
     Check(NpcArmsLoaded(plan5)==PlanResult::refused && LockFree(),"null loader result left an unmapped orphan: refuse immediately");
     const auto valid=RiflePlan(3);
     Check(NpcArmsLoaded(valid)==PlanResult::pending,"another plan is independent of the failed path");
     MapFile(queuedPaths[queuedCount-1]);queuedCount=0;
     Check(NpcArmsLoaded(valid)==PlanResult::ready,"the unrelated valid plan can spawn");
     Loading(nullptr);
     // The key as the manager makes it: a-z upper, '/' as '\', the units' sum; a short key's units inline.
     ResKey k;Check(MakeResKey(L"a/b",k) && k.size==3 && !wcscmp(k.text,L"A\\B") && k.sum==L'A'+L'\\'+L'B',"the key text and sum");
     alignas(16) unsigned char inl[0x30]{};wchar_t t[96];SetKey(inl,t,L"a/b",2,-1);
     Check(KeyIs(inl,k),"a short key inline");
     Check(MakeResKey(L"app:/Weapon/\u00e9X",k) && !wcscmp(k.text,L"APP:\\WEAPON\\\u00e9X"),"only a-z upper-cased");
     ClearMap();}
    // The live soldier (PlayerHuman) the requests read, not the save: GameStatus says a Ranger, the soldier plays what
    // `liveClass` and its weapon list say (the test range's loadout puts the save back after the build).
    using TypeFn=int(__fastcall*)(void*);
    static TypeFn vtable[84]{};
    vtable[soldier_type::kSlotType]=[](void*) -> int { return liveClass; };
    alignas(16) static unsigned char soldier[0x2000]{};
    Put<void*>(soldier,0,vtable);
    static const wchar_t* files[6]{};
    static const wchar_t* const* weaponObjs[6]{};
    for(int i=0;i<6;++i)weaponObjs[i]=&files[i];
    Put<const void*>(soldier,0x1950,weaponObjs);
    const auto wear=[&](int cls,std::initializer_list<const wchar_t*> names) {
        liveClass=cls;int n=0;
        for(const wchar_t* f:names)files[n++]=f;
        Put<std::uint64_t>(soldier,0x1960,static_cast<std::uint64_t>(n));
    };
    // The requester's two hands from its Fencer loadout (whatever class it plays now): GameStatus class 3's slots 1L..2R.
    {alignas(16) static unsigned char gs[0x7000]{};
     Put<void*>(image,kGameStatus,gs);Put<std::int32_t>(gs,kClass,0);   // playing a Ranger
     const std::int32_t fencerSlots[4]={773,715,690,803};
     for(int i=0;i<4;++i)Put<std::int32_t>(gs,kWeapons+3*kClassStride+i*4,fencerSlots[i]);
     support_net::RequesterArms arms;
     armsReady=true;liveSoldier=nullptr;LocalRequesterArms(&arms);
     Check(!arms.kind[0],"no live player soldier: no player weapons (not the save's)");
     liveSoldier=soldier;wear(0,{});
     armsReady=false;LocalRequesterArms(&arms);
     Check(!arms.kind[0] && !arms.offhand[static_cast<int>(SupportWeapon::fencerPileBanker)],"the weapon hooks not in: none");
     armsReady=true;LocalRequesterArms(&arms);
     const int pile=static_cast<int>(SupportWeapon::fencerPileBanker),cannon=static_cast<int>(SupportWeapon::fencerCannon);
     Check((arms.kind[pile]&0xFFFFu)==715 && (arms.offhand[pile]&0xFFFFu)==773 && (arms.offhand[pile]&npctier::kArmsOn),
           "the pile banker: the spear and the Dexter beside it (group 1)");
     Check((arms.kind[cannon]&0xFFFFu)==803 && (arms.offhand[cannon]&0xFFFFu)==690,"the cannon: group 2's NC101 and hammer");
     Check(arms.kind[0] && !arms.offhand[0],"a Ranger kind: no second hand");
     const int before=queued;
     ClearMap();PreloadNpcArms();
     const auto eager=RiflePlan(static_cast<int>(arms.kind[0]&0xFFFFu));
     Check(queued==before+1 && NpcArmsLoaded(eager)==PlanResult::pending,"the eager rifle is verified without queueing it again");
     Finish();Check(NpcArmsLoaded(eager)==PlanResult::ready,"the mission preload published the eager rifle");
     support_net::Plan call{};
     call.count=1;call.units[0].resourceId=SupportSoldierResource(SupportWeapon::fencerPileBanker,false);
     call.units[0].arms=arms.kind[pile];call.units[0].offhand=arms.offhand[pile];
     Check(NpcArmsLoaded(call)==PlanResult::pending && queued==before+3,"the Fencer request queues both weapons on demand");
     Finish();
     Check(NpcArmsLoaded(call)==PlanResult::ready,"the Fencer request can start after its weapons load");
     std::uint64_t a=0,b=0;
     Check(PresetHandArms(772,715,&a,&b) && (a&0xFFFFu)==772 && (b&0xFFFFu)==715,"a preset's two hands as unit words");
     Check(!PresetHandArms(26,715,&a,&b) && !a && !b,"a preset hand that is no Fencer weapon: none");
     armsReady=false;Check(!PresetHandArms(772,715,&a,&b),"the hooks not in: no preset hands");
     // The test range's Air Raider over a Ranger save (live3 segA 01:48:45: "LOADOUT create class=2", then the commander
     // read class 0): the class and weapons are the live soldier's.
     armsReady=true;
     int cls=-1,equipped[npctier::kWeaponSlots];
     wear(2,{});
     Check(PlayerLoadout(soldier,&cls,equipped,npctier::kWeaponSlots) && cls==2,"the live class, not GameStatus's 0");
     for(int i=0;i<npctier::kWeaponSlots;++i)Check(equipped[i]==-1,"no weapon in the list: every slot empty");
     Check(commander::KindFor(cls,equipped,npctier::kWeaponSlots)==static_cast<int>(SupportWeapon::airRaider),
           "the commander's NPC for a live Air Raider: the Air Raider kind");
     wear(3,{L"HWEAPON001.SGO",L"WEAPON_NOT_IN_ANY_SERIES.SGO",L"HIMPACTHAMMER01.SGO",L"HIMPACTHAMMER01.SGO"});
     Check(PlayerLoadout(soldier,&cls,equipped,npctier::kWeaponSlots) && cls==3 && equipped[0]==691 && equipped[1]==-1 &&
           equipped[2]==690 && equipped[3]==690 && equipped[4]==-1,"a Fencer's list by file name, slot order");
     // A live Fencer's hands are its list's first four, not the save's Fencer slots (773, 715 | 690, 803 above).
     wear(3,{L"HCANNON01.SGO",L"hWeapon078.sgo",L"HPILEBANKER01.SGO",L"HIMPACTHAMMER01.SGO"});
     LocalRequesterArms(&arms);
     Check((arms.kind[cannon]&0xFFFFu)==803 && (arms.offhand[cannon]&0xFFFFu)==773,"a live Fencer: the cannon's group 1L+1R");
     Check((arms.kind[pile]&0xFFFFu)==715 && (arms.offhand[pile]&0xFFFFu)==690,"a live Fencer: the spear's group 2L+2R");
     Check(PlayerLoadout(soldier,&cls,equipped,npctier::kWeaponSlots) &&
           commander::KindFor(cls,equipped,npctier::kWeaponSlots)==cannon,"the commander's Fencer: its first hand's series");
     Check(!PlayerLoadout(nullptr,&cls,equipped,npctier::kWeaponSlots),"no soldier: no loadout");
     wear(4,{L"HWEAPON001.SGO"});
     Check(PlayerLoadout(soldier,&cls,equipped,npctier::kWeaponSlots) && cls==4 && equipped[0]==-1,
           "a plugin class: its class, none of the stock classes' slots");
     Put<std::uint64_t>(soldier,0x1960,65);
     Check(!PlayerLoadout(soldier,&cls,equipped,npctier::kWeaponSlots),"an unreadable list size: refused");
     liveSoldier=nullptr;
     Put<void*>(image,kGameStatus,nullptr);}
    DeleteCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(preloadMgr+0xC0));
    VirtualFree(image,0,MEM_RELEASE);
    std::printf("npc_arms_test: %d checks passed\n",checks);
}
