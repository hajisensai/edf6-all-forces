// apc_troops.cpp offline (docs/plans/feature-apc-troops.md): the squad an APC lets off belongs to its container's requester.
// The container's requester (+0xB70 / +0xB78, airdrop.cpp ContainerRequester through the stub at 0x5E8FDC) reaches
// ApcTroopsVehicleMade; in a session it is taken as that player's reference while it is alive and put in the squad's plan
// (support_net::Plan requester: PvpRefreshSupportOwner gives the plan its team, tests/pvp_inherit_support_test.cpp), so PvP
// lets the squad off on the requester's side. Forged objects and control blocks; the game, map and deploy stubbed. No game.
#include "../src/apc_troops.cpp"
#include <cstdio>
#include <cstdlib>

namespace crew {
void Log(const char*,...) noexcept {}
ULONGLONG frame=1;
ULONGLONG GameFrame() noexcept { return frame; }
bool OnlineHostOnly() noexcept { return true; }
bool session=false;
bool InSession() noexcept { return session; }
int SupportAirCallCount() noexcept { return 7; }
bool SupportSoldiersReady() noexcept { return true; }
const wchar_t* SupportSoldierFailureText() noexcept { return L""; }
bool MapGroundNear(float,float,float,float* h,bool) noexcept { *h=0.0f;return true; }
Sea SeaAt(float,float,float* surface) noexcept { *surface=-100.0f;return Sea::land; }
float MapRay(const float*,const float*,float*) noexcept { return -1.0f; }
// The players this machine names: a live player object gives its mission slot's reference (here its first byte its tag).
const void* namedPlayer=nullptr;
bool PlayerRequesterOf(const ObjRef& who,unsigned char out[32]) noexcept {
    if(!who.obj || who.obj!=namedPlayer)return false;
    std::memset(out,0,32);out[0]=0x50;out[1]=2;
    return true;
}
int deployed=0;
SupportPlan last{};
bool DeployPreparedSquad(SupportPlan& plan) noexcept { ++deployed;last=plan;return true; }
}  // namespace crew

namespace {
using namespace crew;
int checks=0;
void Check(bool ok,const char* what){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",what);std::exit(1);}}

int deletes=0;
void __fastcall FakeDestroy(void*) {}
void __fastcall FakeDeleteThis(void*) { ++deletes; }
void* const kVtable[2]={reinterpret_cast<void*>(&FakeDestroy),reinterpret_cast<void*>(&FakeDeleteThis)};
struct alignas(16) Ctrl { const void* vt=kVtable; std::int32_t uses=1; std::int32_t weaks=1; };
struct alignas(16) Obj { unsigned char m[0x400]{}; };
void Make(Obj& o,Ctrl& c) {
    std::memset(o.m,0,sizeof(o.m));c=Ctrl{};
    const void* self=&o;const void* block=&c;
    std::memcpy(o.m+edf::kSelf,&self,8);std::memcpy(o.m+edf::kSelfCtrl,&block,8);
    float* const mat=reinterpret_cast<float*>(o.m+edf::kMatrix);
    mat[0]=1;mat[5]=1;mat[10]=1;mat[15]=1;   // facing +z, at the origin
}
constexpr const wchar_t* kApc=L"app:/object/EDF6VC_XM_MEDIUM_APC.SGO";
bool AllZero(const unsigned char* p){for(int i=0;i<32;++i)if(p[i])return false;return true;}
// The container made `apc` with `requester`; the frame after, its squad.
bool Made(Obj& apc,const ObjRef& requester) {
    const int before=deployed;
    ApcTroopsVehicleMade(apc.m,kApc,requester);
    ApcTroopsTick();   // the same frame: still waiting
    if(deployed!=before)return false;
    ++frame;ApcTroopsTick();
    return deployed==before+1;
}
}  // namespace

int main() {
    SetSupportKindInstalled(SupportWeapon::xmInfantry,true);
    Obj apc,mate,other;Ctrl apcCtrl,playerCtrl,otherCtrl;
    Make(apc,apcCtrl);Make(mate,playerCtrl);Make(other,otherCtrl);
    namedPlayer=&mate;
    const ObjRef requester=ObjRef::Of(&mate);

    // In a session: the container's requester, alive and a player here, owns the squad.
    session=true;
    Check(Made(apc,requester),"in a session: the squad let off");
    Check(last.requester[0]==0x50 && last.requester[1]==2,"its plan carries the container's requester's player reference");
    Check(last.count==apc_troops::kSquad && last.catalogId==7,"four soldiers of the infantry catalog");

    // Offline: one side, no owner (team 0 as every offline plan), even with a requester in the container.
    session=false;
    Check(Made(apc,requester) && AllZero(last.requester),"offline: no owner named");

    // In a session with no requester in the container (a script's drop): none, so PvP refuses it, co-op lets it off.
    session=true;
    Check(Made(apc,ObjRef{}) && AllZero(last.requester),"no requester: none");
    // A requester that is gone (its control block's uses 0) or no player here: none either.
    playerCtrl.uses=0;
    Check(Made(apc,requester) && AllZero(last.requester),"the requester gone: none");
    playerCtrl.uses=1;
    Check(Made(apc,ObjRef::Of(&other)) && AllZero(last.requester),"a requester that is no player: none");
    // The requester's reference is taken when the APC is made: a later death of the player does not take it back.
    ApcTroopsVehicleMade(apc.m,kApc,requester);
    playerCtrl.uses=0;
    ++frame;ApcTroopsTick();
    Check(last.requester[0]==0x50,"taken at the APC's making, kept for the frame after");
    playerCtrl.uses=1;
    // Another vehicle from a container: no squad.
    const int before=deployed;
    ApcTroopsVehicleMade(apc.m,L"app:/object/v509_transportbox.sgo",requester);
    ++frame;ApcTroopsTick();
    Check(deployed==before,"not the APC: no squad");
    ResetApcTroops();
    std::printf("apc_troops_owner_test: %d checks passed\n",checks);
    return 0;
}
