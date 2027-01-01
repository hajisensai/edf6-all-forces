// Production spawn transaction with recording native services; no game required.
#include "../src/support_soldier.cpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
#include "../src/support_net.h"
#include "../src/edf_layout.h"
#include "../src/config.h"
#include "../src/plugin_log.h"
#include "../src/netprobe.h"

namespace crew {
unsigned char* image=nullptr;
Config cfg{};bool session=false,host=true;
const Config& Cfg() noexcept { return cfg; }
bool InSession() noexcept { return session; }
bool OnlineHostOnly() noexcept { return host; }
bool IsSoldierClass(const void* o) noexcept { return At<unsigned>(o,0)==0x534F4C44; }
int logLines=0;
void Log(const char*,...) noexcept { ++logLines; }
}
namespace {
using namespace crew;
alignas(16) unsigned char objects[272][0x2100]{},controls[272][16]{};
int made=0,deleted=0,preloads=0,failAt=-1,checks=0;
const wchar_t* lastPath=nullptr;
bool wrong=false,initGood=true,registerGood=true;
// Whether the installer wrote our own bodies (EDF6VC_*) into Mods/OBJECT: the test says so explicitly each time.
bool ourFilesThere=true;
int asked=0;
bool FakeInstalled(const wchar_t* file) noexcept { ++asked;return ourFilesThere && !wcsncmp(file,L"EDF6VC_",7); }
unsigned char registeredId[32]{};
void Check(bool ok,const char* what){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",what);std::exit(1);}}
// The human's constructor's soldier_load_weapon loop (support_soldier.cpp kLoadWeaponSite): its main weapon (index 0)
// and a second one (a Fencer's AI shield), each through the hooked call when simulateLoad.
bool simulateLoad=false;int templateLoads=2;int loads=0;wchar_t loadPaths[8][96]{};std::uint8_t loadStars[8][8]{};void* loadHuman[8]{};
void* __fastcall FakeLoad(void* human,const support_native::MsvcWide* path,const void* stars) {
    if(loads<8){wcscpy_s(loadPaths[loads],path->ptr);std::memcpy(loadStars[loads],stars,8);loadHuman[loads]=human;}
    ++loads;return nullptr;
}
float __fastcall FakeCoef(void*,float) {return 0.5f;}
void LoadTemplateWeapons(void* human) {
    alignas(8) std::uint8_t five[8];std::memset(five,5,sizeof five);
    const wchar_t* main=L"app:/weapon/aisoldierrifle01.sgo";const wchar_t* second=L"app:/weapon/aiheavyshield01.sgo";
    const support_native::MsvcWide a{main,0,wcslen(main),wcslen(main)},b{second,0,wcslen(second),wcslen(second)};
    support_native::LoadWeaponHook(human,&a,five);
    if(templateLoads>1)support_native::LoadWeaponHook(human,&b,five);
}
unsigned char* __fastcall Create(void*,const float* m,const wchar_t* path,support_native::InitParam* init) {
    if(made==failAt)return nullptr;
    const int i=made++;
    initGood=initGood && init->vtable==image+support_native::kInitVtable;
    initGood=initGood && (reinterpret_cast<std::uintptr_t>(m)&15u)==0;
    for(unsigned char c:init->rest)initGood=initGood && c==0;
    bool stock=false;
    for(const auto& pair:support_native::kBodies)for(const wchar_t* body:pair)stock=stock || wcscmp(path,body)==0;
    initGood=initGood && stock;lastPath=path;
    auto* o=objects[i];auto* c=controls[i];std::memset(o,0,sizeof objects[i]);std::memset(c,0,16);
    Put<unsigned>(o,0,wrong ? 0 : 0x534F4C44);Put<void*>(o,0x28,o);Put<void*>(o,0x30,c);
    Put<LONG>(c,8,1);Put<LONG>(c,12,1);std::memcpy(o+0x90,m+12,12);
    if(simulateLoad)LoadTemplateWeapons(o);
    return o;
}
void __fastcall Delete(void* o){++deleted;Put<unsigned char>(o,0x18,4);}
void __fastcall Team(void* o,int t,bool children){Check(t==2 && children,"native friend team");Put<int>(o,kTeam,t);}
void __fastcall Level(void*,float n){Check(n==1,"native difficulty multiplier");}
void __fastcall Follow(void* o,void* leader,bool keep){Check(!keep,"native follow keepOffset=false");Put<void*>(o,0x548,leader);}
void __fastcall Preload(void*,const wchar_t*,int kind,int all){Check(kind==2 && all==-1,"stock resource preload flags");++preloads;}
unsigned char* __fastcall FaultCreate(void*,const float*,const wchar_t*,support_native::InitParam*) {
    RaiseException(0xE0420001,0,0,nullptr);return nullptr;
}
void __fastcall FaultTeam(void*,int,bool) { RaiseException(0xE0420002,0,0,nullptr); }
void __fastcall FaultPreload(void*,const wchar_t*,int,int) { RaiseException(0xE0420003,0,0,nullptr); }
const unsigned char* __fastcall Register(void*,ObjRef* weak,const unsigned char* id) {
    // Native 781950 consumes the caller's weak argument once.
    InterlockedDecrement(reinterpret_cast<volatile LONG*>(const_cast<unsigned char*>(static_cast<const unsigned char*>(weak->ctrl))+12));
    auto* o=const_cast<void*>(weak->obj);
    Put<unsigned>(o,0x128,host ? 2u : 1u);Put<void*>(o,0x130,registeredId);
    std::memcpy(registeredId,id,32);
    return registerGood ? registeredId : nullptr;
}
void Setup() {
    using namespace support_native;
    ResetSupportSoldiers();made=deleted=preloads=0;failAt=-1;wrong=false;session=false;host=true;
    profile=true;faulted=false;firstFault=SupportSpawnFailure::none;failure=SupportSpawnFailure::none;
    create=&Create;destroy=&Delete;team=&Team;level=&Level;follow=&Follow;preloadFile=&Preload;registerObject=&Register;installed=&FakeInstalled;
    Put<void*>(image,kObjectManager,objects);Put<void*>(image,kPreloadManager,controls);Put<void*>(image,kNetworkManager,registeredId);
    NoteSupportKindsInstalled();   // the plugin's load: what Mods/OBJECT holds (the test's ourFilesThere)
    PreloadSupportSoldiers();
}
}
int main() {
    using namespace crew;
    i18n::Use(i18n::kSource);   // the checks read the Chinese source texts
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x20C0000,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    Check(image!=nullptr,"private image");
    float poses[12][16]{};
    for(int i=0;i<12;++i){poses[i][0]=poses[i][5]=poses[i][10]=poses[i][15]=1;poses[i][12]=float(i*2);}
    Setup();alignas(16) support_net::Plan wirePlan{};
    for(unsigned i=0;i<support_net::kMaxUnits;++i) {
        std::memcpy(wirePlan.units[i].matrix,poses[i%12],sizeof poses[0]);
        ObjRef spawned;
        Check(ApplySupportSoldierSpawn(wirePlan.units[i].matrix,i%4==0,nullptr,&spawned) && initGood,
              "normal and leader wire matrices reach native CreateObject 16-aligned");
        Check(std::memcmp(static_cast<const unsigned char*>(spawned.obj)+kPosition,wirePlan.units[i].matrix+12,12)==0,
              "aligned native copy preserves requested position exactly");
    }
    asked=0;Setup();Check(preloads==2*kSupportWeaponCount && SupportSoldiersReady(),
          "every stock template a load may hold (member and leader) queued: five Rangers, five Wing Divers, four Fencers");
    Check(asked==8,"only our own body files (the X-Morph infantry's, the Vehicler's, the Rune Blade's, the Air Raider's member and leader) are asked for, never a stock template");
    // Our own bodies are preloaded and spawned only when the installer wrote them; no stand-in, one log line, nothing made.
    Check(SupportKindInstalled(SupportWeapon::xmInfantry) && SupportKindInstalled(SupportWeapon::rifle),"both bodies there: the kind is installed");
    ourFilesThere=false;Setup();
    Check(!SupportKindInstalled(SupportWeapon::xmInfantry) && SupportKindInstalled(SupportWeapon::rifle) &&
          SupportKindInstalled(SupportWeapon::fencerShotgun),"its bodies missing: the X-Morph infantry is not installed, every stock kind is");
    Check(preloads==2*(kSupportWeaponCount-4) && SupportSoldiersReady() && !SupportKindInstalled(SupportWeapon::zwVehicler) &&
          !SupportKindInstalled(SupportWeapon::zwRuneBlade) && !SupportKindInstalled(SupportWeapon::airRaider),"our own missing bodies (X-Morph infantry, the new classes) are not preloaded, the stock ones are");
    {ObjRef xm;const int madeBefore=made,logsBefore=logLines;
     Check(!ApplySupportSoldierResource(poses[0],SupportSoldierResource(SupportWeapon::xmInfantry,false),nullptr,true,&xm) && made==madeBefore &&
           logLines==logsBefore+1 && SupportSoldierLastFailure()==SupportSpawnFailure::notInstalled && !xm &&
           !wcscmp(SupportSoldierFailureText(),hudtext::Tr(hudtext::Tx::supportKindNotInstalled)),
           "an X-Morph infantry whose file is missing is refused and logged once, not spawned, its own failure and text (not mission)");
     Check(!ApplySupportSoldierResource(poses[0],SupportSoldierResource(SupportWeapon::xmInfantry,true),nullptr,true,&xm) && made==madeBefore &&
           logLines==logsBefore+2,"its leader the same");
     Check(ApplySupportSoldierResource(poses[0],SupportSoldierResource(SupportWeapon::rifle,false),nullptr,true,&xm) && made==madeBefore+1 &&
           logLines==logsBefore+2 && wcscmp(lastPath,L"app:/object/N601_COMMON_RANGER_AF.sgo")==0,"a stock soldier still spawns, nothing logged");}
    ourFilesThere=true;Setup();
    {ObjRef xm;
     Check(ApplySupportSoldierResource(poses[0],SupportSoldierResource(SupportWeapon::xmInfantry,false),nullptr,true,&xm) &&
           wcscmp(lastPath,L"app:/object/EDF6VC_XM_SMALL_INFANTRY.sgo")==0,"installed: the X-Morph infantry member is its own body");
     Check(ApplySupportSoldierResource(poses[1],SupportSoldierResource(SupportWeapon::xmInfantry,true),nullptr,true,&xm) &&
           wcscmp(lastPath,L"app:/object/EDF6VC_XM_SMALL_INFANTRY_LEADER.sgo")==0,"and its leader");}
    Setup();
    ObjRef one;Check(SpawnSupportSoldier(poses[0],&one) && initGood,"native InitParam and fixed real resource");
    Check(At<LONG>(one.ctrl,8)==1 && At<LONG>(one.ctrl,12)==2,"retain weak only, scene owns strong");
    Check(SupportSoldierHeld(one.obj),"new soldiers start held before network Active");
    Check(HoldSupportSoldier(one,false) && !SupportSoldierHeld(one.obj),"Active can release its exact soldier identity");
    Check(HoldSupportSoldier(one,true) && SupportSoldierHeld(one.obj),"same owned soldier can be held again");
    Check(!HoldSupportSoldier(ObjRef{objects[1],controls[1]},true) && !SupportSoldierHeld(objects[1]),"arbitrary mission NPC cannot be held");
    Put<unsigned char>(objects[0],kDead,1);
    Check(!HoldSupportSoldier(one,true) && !SupportSoldierHeld(one.obj),"dead soldier does not keep an AI hold");Put<unsigned char>(objects[0],kDead,0);
    Put<LONG>(controls[0],8,0);
    Check(!HoldSupportSoldier(one,false) && !SupportSoldierHeld(one.obj),"expired weak identity rejected before object access");Put<LONG>(controls[0],8,1);
    Put<void*>(objects[0],kSelfCtrl,controls[1]);Put<LONG>(controls[1],8,1);
    Check(!SupportSoldierHeld(objects[0]) && !HoldSupportSoldier(one,false) && !HoldSupportSoldier(ObjRef::Of(objects[0]),true),
          "reused address with another control block does not inherit ownership or hold");
    Put<void*>(objects[0],kSelfCtrl,controls[0]);
    Check(!DeleteSupportSoldier(ObjRef{objects[1],controls[1]}),"cannot delete arbitrary NPC");
    Check(DeleteSupportSoldier(one) && deleted==1 && At<LONG>(one.ctrl,12)==1,"owned rollback returns weak count");
    Check(!SupportSoldierHeld(one.obj) && !HoldSupportSoldier(one,true),"deleted entry cannot be held");
    Check(!DeleteSupportSoldier(one),"rollback idempotent");
    Setup();SupportSquad squad;
    Check(SpawnSupportSquad(SupportSquadKind::rangerPlatoon,poses[0],12,&squad),"platoon transaction succeeds");
    Check(squad.count==12 && squad.leaderCount==3,"three real four-person squads");
    for(unsigned i=0;i<12;++i)Check(At<const void*>(squad.members[i].obj,0x548)==(i%4 ? squad.leaders[i/4].obj : nullptr),"actual follow tree");
    Check(!FollowSupportSoldier(squad.leaders[0],squad.members[1]),"follow cycle is rejected");
    unsigned char playerSample[0x2100]{},playerCtrl[16]{};
    Put<void*>(playerSample,kSelfCtrl,playerCtrl);Put<LONG>(playerCtrl,8,1);
    Put<unsigned char>(playerSample,edf::kHumanPlayer,1);Put<void*>(playerSample,edf::kHumanPad,playerSample);
    Check(FollowSupportSoldier(squad.leaders[0],ObjRef::Of(playerSample)),"delivered crew can follow a live actual playerSample");
    ResetSupportSoldiers();Check(deleted==0,"new mission never calls delete into previous scene");
    for(int i=0;i<12;++i)Check(At<LONG>(controls[i],12)==1,"mission reset releases each retained weak once");
    Check(!DeleteSupportSoldier(squad.members[0]),"stale mission handle rejected");
    Check(!SupportSoldierHeld(squad.members[0].obj) && !HoldSupportSoldier(squad.members[0],true),"mission reset clears holds and ownership");
    Setup();
    for(unsigned i=0;i<86;++i)Check(SpawnSupportSoldier(poses[0],&one),"live support before the old capacity cliff");
    Check(SpawnSupportSquad(SupportSquadKind::rangerPlatoon,poses[0],12,&squad) && made==98 && !deleted,
          "report 173: the eleventh member can cross the former 96-person boundary");
    for(unsigned i=98;i<support_native::kSupportLimit-2;++i)Check(SpawnSupportSoldier(poses[0],&one),"fill ownership pool");
    const int beforeFull=made;
    Check(!SpawnSupportSquad(SupportSquadKind::rangerSquad,poses[0],4,&squad) && made==beforeFull && !deleted &&
          SupportSoldierLastFailure()==SupportSpawnFailure::capacity,"short capacity refuses a group before any constructor");
    Setup();failAt=2;Check(!SpawnSupportSquad(SupportSquadKind::rangerSquad,poses[0],4,&squad),"partial batch fails");
    Check(deleted==2 && squad.count==0 && SupportSoldierLastFailure()==SupportSpawnFailure::create,"partial batch rolls back all members");
    Setup();wrong=true;Check(!SpawnSupportSoldier(poses[0],&one) && deleted==1,"wrong class is deleted");
    Setup();poses[0][0]=std::numeric_limits<float>::quiet_NaN();
    Check(!SpawnSupportSquad(SupportSquadKind::rangerSquad,poses[0],4,&squad) && made==0,"all transforms checked before any spawn");poses[0][0]=1;
    Setup();Put<void*>(image,support_native::kObjectManager,objects[1]);
    Check(!SpawnSupportSoldier(poses[0],&one) && made==0,"changed scene manager requires new preload");
    Setup();session=true;Check(SupportSoldiersReady(),"online resources ready for authenticated Apply");
    Check(!SpawnSupportSoldier(poses[0],&one) && made==0,"online direct creation blocked without replication");
    // The host of a one-participant world deploys its own, unregistered soldiers (support_dispatch.cpp LocalAuthority).
    Check(ApplySupportSoldierResource(poses[0],SupportSoldierResource(SupportWeapon::rocket,true),nullptr,true,&one) &&
          lastPath && wcscmp(lastPath,L"app:/object/N601_COMMON_RANGER_RL_LEADER.sgo")==0 && At<unsigned>(one.obj,0x128)==0,
          "host-local soldier: the configured stock rocket leader, never registered");
    Check(ApplySupportSoldierResource(poses[1],SupportSoldierResource(SupportWeapon::sniper,false),nullptr,true,&one) &&
          wcscmp(lastPath,L"app:/object/N601_COMMON_RANGER_SN.sgo")==0,"each weapon variant creates its own stock template");
    {const int was=made;
     Check(!ApplySupportSoldierResource(poses[1],(static_cast<std::uint32_t>(kSupportWeaponCount)<<8)|2u,nullptr,true,&one) && made==was,
          "a soldier resource past the templates creates nothing");}
    host=false;{const int was=made;
    Check(!ApplySupportSoldierResource(poses[2],SupportSoldierResource(SupportWeapon::rifle,false),nullptr,true,&one) && made==was,
          "a client never creates a local damaging soldier, whatever it asks");}host=true;
    unsigned char id[32]{};Put<unsigned>(id,0xC,5);Put<unsigned>(id,4,0xE0000001);
    // An airborne aircraft's crew (support_dispatch.cpp BoardAirborne): made with its ID but unregistered, seated, then
    // registered by the dispatcher.
    {ObjRef crew;
     Check(CreateSupportSoldierUnregistered(poses[3],SupportSoldierResource(SupportWeapon::rifle,false),id,false,&crew) &&
           At<unsigned>(crew.obj,0x128)==0,"crew made with its ID is not registered before it is seated");
     Check(RegisterSupportObject(crew.obj,id) && At<unsigned>(crew.obj,0x128)==2,"the dispatcher registers it afterwards");}
    Check(ApplySupportSoldierSpawn(poses[0],false,id,&one),"host applies authenticated event and native registration");
    Check(At<unsigned>(one.obj,0x128)==2 && At<LONG>(one.ctrl,12)==2,"host native owner and weak consumption");
    Check(!RegisterSupportObject(one.obj,id),"registered object cannot be registered twice");
    host=false;Check(ApplySupportSoldierSpawn(poses[1],false,id,&one),"client applies same canonical soldier event");
    Check(At<unsigned>(one.obj,0x128)==1 && At<LONG>(one.ctrl,12)==2,"client native remote owner and balanced weak");
    Check(SupportSoldierHeld(one.obj),"client replica also held pending all-peer Active");
    Put<unsigned>(id,0xC,0);const int before=made;
    Check(!ApplySupportSoldierSpawn(poses[2],false,id,&one) && made==before,"playerSample identity type rejected before allocation");Put<unsigned>(id,0xC,5);
    registerGood=false;Check(!ApplySupportSoldierSpawn(poses[2],false,id,&one) && deleted==1,"failed registration rolls back");
    unsigned char netCtrl[16]{},netEntry[0x48]{},readId[32]{};
    Put<LONG>(netCtrl,0,1);Put<void*>(netCtrl,8,netEntry);Put<void*>(playerSample,0x130,netCtrl);Put<unsigned>(playerSample,0x128,2);
    std::memcpy(netEntry+8,id,32);std::memset(netEntry+28,0xA5,4);
    Check(ReadNativeObjectId(playerSample,readId) && std::memcmp(readId,id,32)==0,"native ID read canonicalizes unspecified padding");
    Setup();failAt=0;
    Check(!SpawnSupportSoldier(poses[0],&one) && !support_native::faulted && !wcsstr(SupportSoldierFailureText(),L"重启"),
          "ordinary null creation is not mislabeled as a process-wide native exception");
    Setup();support_native::create=&FaultCreate;
    Check(!SpawnSupportSoldier(poses[0],&one) && SupportSoldierLastFailure()==SupportSpawnFailure::create,
          "first constructor SEH cause is captured");
    Check(!SupportSoldiersReady() && SupportSoldierLastFailure()==SupportSpawnFailure::create &&
          wcsstr(SupportSoldierFailureText(),L"构造异常") && wcsstr(SupportSoldierFailureText(),L"重启游戏"),
          "readiness preserves constructor cause and explains process stop/restart");
    ResetSupportSoldiers();PreloadSupportSoldiers();
    Check(!SupportSoldiersReady() && support_native::faulted && SupportSoldierLastFailure()==SupportSpawnFailure::create,
          "mission reset and preload cannot erase constructor fault or resume native spawning");
    support_native::RecordFault(SupportSpawnFailure::setup);
    Check(SupportSoldierLastFailure()==SupportSpawnFailure::create,"later fault reporting cannot replace first cause");
    Setup();support_native::team=&FaultTeam;
    Check(!SpawnSupportSoldier(poses[0],&one) && deleted==1 && SupportSoldierLastFailure()==SupportSpawnFailure::setup,
          "post-construction SEH rolls back and records setup cause");
    Check(!SupportSoldiersReady() && SupportSoldierLastFailure()==SupportSpawnFailure::setup &&
          wcsstr(SupportSoldierFailureText(),L"配置异常") && wcsstr(SupportSoldierFailureText(),L"重启游戏"),
          "readiness preserves setup cause and restart diagnosis");
    Setup();support_native::preloadFile=&FaultPreload;PreloadSupportSoldiers();
    Check(!SupportSoldiersReady() && SupportSoldierLastFailure()==SupportSpawnFailure::mission &&
          wcsstr(SupportSoldierFailureText(),L"预载异常") && wcsstr(SupportSoldierFailureText(),L"重启游戏"),
          "preload SEH is a persistent mission-resource fault, not unsupported native profile");
    const int oldMade=made;Check(!SpawnSupportSoldier(poses[0],&one) && made==oldMade,"preload fault does not retry construction");
    // 2026-11-08 (docs/plans/feature-npc-weapon-tier.md): a soldier given a player weapon gets it in place of its template's
    // main one (its stars too), a player's attack coefficient (1) at its SetLevel; every other soldier the stock ones.
    Setup();support_native::arms=true;support_native::loadWeaponNext=&FakeLoad;support_native::coefNext=&FakeCoef;simulateLoad=true;loads=0;
    Check(SupportSoldierArmsReady(),"the weapon hooks in: soldiers can be armed");
    {npctier::Arms w;w.on=true;w.id=26;for(int i=0;i<8;++i)w.stars[i]=static_cast<std::uint8_t>(i);
     const auto packed=npctier::PackArms(w);
     ObjRef armed,plain;
     Check(ApplySupportSoldierResource(poses[0],SupportSoldierResource(SupportWeapon::rifle,false),nullptr,true,&armed,nullptr,packed),
           "a rifle soldier with Minion Buster MK3 spawns");
     Check(loads==2 && !wcscmp(loadPaths[0],L"app:/weapon/aweapon026.sgo") && loadStars[0][0]==0 && loadStars[0][7]==7 &&
           loadHuman[0]==armed.obj,"its main weapon (index 0): the player weapon with the requester's stars");
     Check(!wcscmp(loadPaths[1],L"app:/weapon/aiheavyshield01.sgo") && loadStars[1][0]==5,"its second weapon untouched (a Fencer's shield)");
     Check(ApplySupportSoldierResource(poses[1],SupportSoldierResource(SupportWeapon::rifle,false),nullptr,true,&plain),"a stock soldier spawns");
     Check(loads==4 && !wcscmp(loadPaths[2],L"app:/weapon/aisoldierrifle01.sgo") && loadStars[2][0]==5,"a soldier without arms: its template's weapon");
     Check(support_native::CoefHook(nullptr,0.3f,armed.obj)==1.0f,"the armed soldier: a player's attack coefficient");
     Check(support_native::CoefHook(nullptr,0.3f,plain.obj)==0.5f,"a stock support soldier: the difficulty's");
     Check(support_native::CoefHook(nullptr,0.3f,objects[30])==0.5f,"any other soldier (a mission's, the enemy's): the difficulty's");
     // The armed soldier dies; its entry stays (FreeEntry has not reached it). A new object at its address, another
     // control block: the difficulty's coefficient, not the dead soldier's.
     {auto* o=static_cast<unsigned char*>(const_cast<void*>(armed.obj));
      Put<LONG>(controls[31],8,1);Put<LONG>(controls[31],12,1);
      Put<unsigned char>(o,0x18,4);
      Check(support_native::CoefHook(nullptr,0.3f,armed.obj)==0.5f,"a dead armed soldier: no longer a player's coefficient");
      Put<unsigned char>(o,0x18,0);Put<void*>(o,0x30,controls[31]);
      Check(support_native::CoefHook(nullptr,0.3f,armed.obj)==0.5f,"a new soldier at a dead armed one's address: the difficulty's");
      Put<void*>(o,0x30,const_cast<void*>(armed.ctrl));
      Check(support_native::CoefHook(nullptr,0.3f,armed.obj)==1.0f,"the armed soldier itself again: a player's");
      ++support_native::epoch;
      Check(support_native::CoefHook(nullptr,0.3f,armed.obj)==0.5f,"another mission's entry: the difficulty's");
      --support_native::epoch;}
     const int madeBefore=made;
     npctier::Arms lance;lance.on=true;lance.id=385;
     Check(!ApplySupportSoldierResource(poses[2],SupportSoldierResource(SupportWeapon::rifle,false),nullptr,true,&plain,nullptr,npctier::PackArms(lance)) &&
           made==madeBefore && SupportSoldierLastFailure()==SupportSpawnFailure::setup,"another kind's weapon: not spawned, nothing made");
     simulateLoad=false;const int del=deleted;
     Check(!ApplySupportSoldierResource(poses[3],SupportSoldierResource(SupportWeapon::rifle,false),nullptr,true,&plain,nullptr,packed) &&
           made==madeBefore+1 && deleted==del+1,"its weapon load never taken: deleted, never the template's weapon instead");
     simulateLoad=true;support_native::arms=false;
     Check(!SupportSoldierArmsReady(),"the hooks not in: not ready");
     Check(!ApplySupportSoldierResource(poses[4],SupportSoldierResource(SupportWeapon::rifle,false),nullptr,true,&plain,nullptr,packed) &&
           made==madeBefore+1,"the hooks not in: an armed soldier is refused before anything is made");
     Check(!support_native::arming.on,"no arming left behind");}
    // 2026-11-21 (docs/plans/feature-npc-weapon-tier.md 2.5): a Fencer given a second hand gets it in place of its template's
    // second weapon (the AI shield, WeaponSet 1), its stars too; anything it cannot build: not spawned.
    support_native::arms=true;simulateLoad=true;loads=0;
    {npctier::Arms spear;spear.on=true;spear.id=715;spear.stars[0]=3;
     npctier::Arms dexter;dexter.on=true;dexter.id=773;dexter.stars[1]=4;
     const std::uint32_t pile=SupportSoldierResource(SupportWeapon::fencerPileBanker,false);
     ObjRef fencer;
     Check(ApplySupportSoldierResource(poses[0],pile,nullptr,true,&fencer,nullptr,npctier::PackArms(spear),npctier::PackArms(dexter)),
           "a pile banker with a spear and a shotgun spawns");
     Check(loads==2 && !wcscmp(loadPaths[0],L"app:/weapon/hpilebanker01.sgo") && loadStars[0][0]==3 &&
           !wcscmp(loadPaths[1],L"app:/weapon/hweapon078.sgo") && loadStars[1][1]==4 && loadStars[1][0]==0 &&
           loadHuman[0]==fencer.obj && loadHuman[1]==fencer.obj,"both loads replaced: the main hand, then the second (not the AI shield)");
     Check(support_native::CoefHook(nullptr,0.3f,fencer.obj)==1.0f,"the two-handed Fencer: a player's attack coefficient");
     loads=0;
     npctier::Arms galleon;galleon.on=true;galleon.id=772;
     Check(ApplySupportSoldierResource(poses[1],pile,nullptr,true,&fencer,nullptr,npctier::PackArms(galleon)) && loads==2 &&
           !wcscmp(loadPaths[0],L"app:/weapon/hweapon077.sgo") && !wcscmp(loadPaths[1],L"app:/weapon/aiheavyshield01.sgo"),
           "a Fencer kind's main hand any Fencer weapon; no second hand: the AI shield stays");
     const int madeBefore=made;
     Check(!ApplySupportSoldierResource(poses[2],pile,nullptr,true,&fencer,nullptr,0,npctier::PackArms(dexter)) && made==madeBefore,
           "a second hand without a main one: not spawned");
     Check(!ApplySupportSoldierResource(poses[2],SupportSoldierResource(SupportWeapon::rifle,false),nullptr,true,&fencer,nullptr,
                                        npctier::PackArms(npctier::Arms{true,26,{}}),npctier::PackArms(dexter)) && made==madeBefore,
           "a Ranger with a second hand: not spawned");
     npctier::Arms rifle;rifle.on=true;rifle.id=26;
     Check(!ApplySupportSoldierResource(poses[2],pile,nullptr,true,&fencer,nullptr,npctier::PackArms(spear),npctier::PackArms(rifle)) &&
           made==madeBefore,"a rifle in a Fencer's second hand: not spawned");
     templateLoads=1;const int del=deleted;
     Check(!ApplySupportSoldierResource(poses[3],pile,nullptr,true,&fencer,nullptr,npctier::PackArms(spear),npctier::PackArms(dexter)) &&
           made==madeBefore+1 && deleted==del+1,"a template whose second load never comes: deleted, never half armed");
     templateLoads=2;
     Check(!support_native::arming.on,"no arming left behind");}
    simulateLoad=false;support_native::arms=false;
    ResetSupportSoldiers();VirtualFree(image,0,MEM_RELEASE);
    std::printf("support_soldier_test: %d checks passed\n",checks);
}
