// Execute the production gunner-recoil hook (src/gunnerrecoil.cpp) against a stand-in EDF.dll: its vtables, the stock
// weapon message (slot 52) that updates the shot count the way 0x690420 does, a class slot 48 that records the recoil
// strength it reads, and the vehicle NetworkObject's operator query. No game, no network.
#include "../src/gunnerrecoil.cpp"
#include "../src/physical_recoil.h"
#include "../src/fixed_wing.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace crew {
unsigned char* image=nullptr;
Config config{};
bool testOnline=true,testAuthority=true;
const Config& Cfg() noexcept { return config; }
bool InSession() noexcept { return testOnline; }
bool VehicleAuthority(unsigned char*) noexcept { return testAuthority; }
void Log(const char*,...) noexcept {}
}

namespace {
using namespace crew;
using namespace crew::gunner_recoil;
int checks=0;
void Check(bool condition,const char* description) {
    ++checks;
    if(!condition){std::fprintf(stderr,"FAIL: %s\n",description);std::exit(1);}
}

constexpr std::size_t kImageSize=0x1800000;
constexpr int kTitan=2;   // kRecoilClasses[2]: 404_Tank
unsigned char* gVehicle=nullptr;
unsigned char* gWeapon=nullptr;
std::int32_t messageShots=0;   // what the next stock message sets the count to
int fires=0;
float recoilSeen[64]{};
unsigned char operatorNet[16]{};
bool operatorKnown=true;
int stockCalls=0;
bool failFired=false;

void __fastcall StockMessage(unsigned char*,void*) { ++stockCalls; Put<std::int32_t>(gWeapon,kWeaponShots,messageShots); }
void __fastcall ClassFired(unsigned char* v,unsigned char* holder) {
    Check(v==gVehicle && At<unsigned char*>(holder,kHolderWeapon)==gWeapon,"slot 48 gets the gVehicle and the gun's holder");
    if(fires<64)recoilSeen[fires]=At<float>(gWeapon,kWeaponRecoil);
    ++fires;
    if(failFired)RaiseException(0xE0000049,0,0,nullptr);
}
const unsigned char* __fastcall Operator(void*,const void* w) { Check(w==gWeapon,"operator asked for the gun"); return operatorKnown ? operatorNet : nullptr; }

// A 12-byte absolute jump at image+rva to `to` (the hook calls slot 48 by its stock address).
void Jump(unsigned rva,const void* to) {
    unsigned char code[12]={0x48,0xB8};
    std::memcpy(code+2,&to,8);
    code[10]=0xFF;code[11]=0xE0;
    std::memcpy(image+rva,code,sizeof(code));
}

void Message(std::int32_t to) {
    messageShots=to;
    auto vt=*reinterpret_cast<void***>(gVehicle);
    reinterpret_cast<void(__fastcall*)(unsigned char*,void*)>(vt[52])(gVehicle,nullptr);
}

void Reset(std::int32_t shots) { Put<std::int32_t>(gWeapon,kWeaponShots,shots); fires=0; stockCalls=0; }
}  // namespace

int main() {
    {
        using namespace crew::kick;
        const float dir[]={0,0,2},left[]={-1,0,2},right[]={1,0,2},centre[]={0,0,0};
        Impulse a,b;
        Check(kick::Shot(1,1000,dir,left,centre,a) && kick::Shot(1,1000,dir,right,centre,b),"valid muzzle impulse");
        Check(a.j[2]==-1000 && b.j[2]==-1000 && b.torque[1]==1000 && a.torque[1]+b.torque[1]==0,
              "opposed arms cancel yaw but add linear impulse");
        Check(!kick::Shot(1,1000,centre,right,centre,b) && !kick::Shot(NAN,1000,dir,left,centre,a),"invalid shot rejected");
        Check(Projectile(L"edf6vc_jet_gun_l.sgo",7073)==0.395f && Projectile(L"EDF6VC_JET_GUN_R.SGO",7202)==0.395f,
              "the player and support A-10 have the same projectile");
        Check(Projectile(L"EDF6VC_BMPT_ATGM_4.SGO",0)==0 && Projectile(L"EDF6VC_MK82_2.SGO",0)==0,
              "missiles and released bombs excluded");
        Check(Projectile(L"V_505_TANK_AI_CANNON01.SGO",0)==Projectile(L"V_505TANK_CANNON01.SGO",0),
              "player and AI tanks use the same load");
        fixedwing::Solver state;
        Check(state.Load(1.2f)==1.2f,"before body creation use planned load");
        state.kilograms=26886.56f;state.clean=21600;
        Check(std::fabs(state.Load(1.0f)-26886.56f/21600)<1e-5f,"controller uses solver readback");
        float v[]={0,0,100},w[]={0,0,0},solved[]={0,0,0},angular[]={0,0,0};
        state.Feedback(&state,solved,angular,0.245f,v,w);
        for(int i=0;i<3;++i) {
            solved[1]=-0.245f;solved[2]=v[2]+a.j[2]/10000.0f;
            angular[1]=w[1]+0.05f;
            state.Feedback(&state,solved,angular,0.245f,v,w);
        }
        Check(std::fabs(v[2]-99.7f)<0.0001f && v[1]==0 && std::fabs(w[1]-0.15f)<0.0001f,
              "three shots preserved and solver gravity counted once");
        state.Feedback(&state,solved,angular,0.245f,v,w);
        Check(std::fabs(v[2]-99.7f)<0.0001f,"steady solver velocity is not another kick");
        solved[2]=1;
        state.Feedback(&a,solved,angular,0.245f,v,w);
        Check(std::fabs(v[2]-99.7f)<0.0001f,"a replaced body inherits no old residual");

        // Rigid hull contact detection & non-sliding rebound (EDF 4.1 carrier shell collision):
        // Single-frame oblique impact at 150 m/s where Havok zeroes normal velocity into tangential slide.
        fixedwing::Solver hullSolver;
        float hv[]={0,0,150},hw[]={0,0,0},hSolved[]={0,0,150},hAng[]={0,0,0};
        auto imp0=hullSolver.Feedback(&hullSolver,hSolved,hAng,0.245f,hv,hw);
        Check(!imp0.contact,"first step seeds solver state with no contact");
        // Angled hull normal N = (0.5, 0, -0.866): Havok kills inward normal component (130 m/s) leaving tangential (65, 0, 37.5).
        hSolved[0]=65.0f;hSolved[1]=-0.245f;hSolved[2]=37.5f;hAng[1]=1.2f;
        auto imp1=hullSolver.Feedback(&hullSolver,hSolved,hAng,0.245f,hv,hw);
        const float outProj=hv[0]*imp1.normal[0]+hv[1]*imp1.normal[1]+hv[2]*imp1.normal[2];
        Check(imp1.contact && imp1.closing>120.0f && imp1.normal[0]>0.45f && imp1.normal[2]<-0.8f,
              "hard hull collision detected immediately with outward surface normal");
        Check(outProj>=12.0f,"rigid contact rebounds outward instead of sliding tangentially along shell");
        Check(std::fabs(hw[1]-1.2f)<0.001f,"rotational impact kick preserved");

        // Sustained shallow graze across consecutive frames triggers contact without false-positiving gun recoil.
        fixedwing::Solver grazeSolver;
        float gv[]={0,0,150},gw[]={0,0,0},gSolved[]={0,0,150},gAng[]={0,0,0};
        grazeSolver.Feedback(&grazeSolver,gSolved,gAng,0.245f,gv,gw);
        bool grazeTripped=false;
        for(int step=0;step<4;++step) {
            gSolved[0]=gv[0]+3.5f;gSolved[1]=gv[1]-0.245f;gSolved[2]=gv[2]-2.5f;
            auto gimp=grazeSolver.Feedback(&grazeSolver,gSolved,gAng,0.245f,gv,gw);
            if(gimp.contact){grazeTripped=true;break;}
        }
        Check(grazeTripped,"sustained multi-frame surface scrape triggers contact and breaks smooth sliding");

        // Gentle runway touchdown near ground must NOT trigger a hull rebound.
        fixedwing::Solver landSolver;
        float lv[]={0,-4.0f,70.0f},lw[]={0,0,0},lSolved[]={0,-4.0f,70.0f},lAng[]={0,0,0};
        landSolver.Feedback(&landSolver,lSolved,lAng,0.245f,lv,lw,true);
        lSolved[0]=0.0f;lSolved[1]=-0.245f;lSolved[2]=70.0f;
        auto limp=landSolver.Feedback(&landSolver,lSolved,lAng,0.245f,lv,lw,true);
        Check(!limp.contact && std::fabs(lv[1])<0.01f,"normal runway touchdown is not mistaken for hull bounce");

        // Rotor/cruising craft rigid contact detector breaks sliding too.
        float rv[]={0,0,45.0f};
        const float rSent[]={0,0,45.0f},rSolved[]={15.0f,-0.245f,5.0f};
        auto rimp=fixedwing::DetectRotorImpact(rSent,rSolved,0.245f,false,rv);
        const float rOut=rv[0]*rimp.normal[0]+rv[1]*rimp.normal[1]+rv[2]*rimp.normal[2];
        Check(rimp.contact && rimp.closing>30.0f && rOut>=5.0f,"rotor solver impact detects hull contact and separates outward");
    }
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,kImageSize,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
    Check(image!=nullptr,"stand-in image");
    std::memcpy(image+kWeaponMessage,kWeaponMessageSig,sizeof(kWeaponMessageSig));
    std::memcpy(image+kOperator,kOperatorSig,sizeof(kOperatorSig));
    std::memcpy(image+0x690540,kStoreShotsSig,sizeof(kStoreShotsSig));
    std::memcpy(image+0x69056D,kOperatorTestSig,sizeof(kOperatorTestSig));
    // Every class: slot 48 its stock address (a jump to the recorder), slot 52 the stock message (after the signature,
    // which stays readable: the jump to the stand-in lives at +0x40).
    Jump(kWeaponMessage+0x40,reinterpret_cast<const void*>(&StockMessage));
    for(const auto& c:kRecoilClasses) {
        auto vt=reinterpret_cast<void**>(image+c.vtable);
        vt[kSlotFired]=image+c.fired;
        vt[kSlotWeaponMessage]=image+kWeaponMessage+0x40;
        Jump(c.fired,reinterpret_cast<const void*>(&ClassFired));
    }
    // The stock message is not at its own address here; the hook chains whatever the slot holds.
    Check(InstallGunnerRecoil(),"installs on the stand-in");
    for(const auto& c:kRecoilClasses)Check(reinterpret_cast<void**>(image+c.vtable)[kSlotWeaponMessage]!=image+kWeaponMessage+0x40,"every class chained");

    alignas(16) static unsigned char veh[0x1800]{},holders[0x48*3]{},gun[0x1600]{},other[0x1600]{};
    static void* netVtable[16]{};
    gVehicle=veh;gWeapon=gun;
    Put<void*>(veh,0,image+kRecoilClasses[kTitan].vtable);
    netVtable[kNetOperatorSlot]=reinterpret_cast<void*>(&Operator);
    Put<void*>(veh,kVehicleNet,netVtable);
    Put<unsigned char*>(veh,kHolders,holders);
    Put<std::uint64_t>(veh,kHolderCount,3);
    Put<unsigned char*>(holders+1*kHolderStride,kHolderWeapon,gun);        // the side cannon: holder 1
    Put<std::int32_t>(holders+1*kHolderStride,kHolderRecoilType,kBodyRecoil);
    Put<unsigned char*>(holders+2*kHolderStride,kHolderWeapon,other);      // another gun, never messaged
    Put<float>(gun,kWeaponFireRecoil,0.6f);
    Put<float>(gun,kWeaponRecoil,0.125f);   // the copy's own decaying value, which must come back as it was
    operatorNet[kNetFlags]=1;               // a remote player in the gunner seat

    Reset(5);Message(6);
    Check(stockCalls==1,"the stock message always runs");
    Check(fires==1 && recoilSeen[0]==0.6f,"authority: one shot of the remote gunner, at the gun's FireRecoil");
    Check(At<float>(gun,kWeaponRecoil)==0.125f,"the copy's own recoil value is put back");

    failFired=true;Reset(5);Message(6);failFired=false;
    Check(fires==1 && stockCalls==1,"native recoil failure is contained after one stock message");
    Check(At<float>(gun,kWeaponRecoil)==0.125f,"temporary strength is restored after a native fault");

    Reset(5);Message(8);
    Check(fires==3,"one push per shot the message carried");

    Reset(5);Message(5000);
    Check(fires==kMostShots,"a broken count is capped");

    Reset(5);Message(5);
    Check(fires==0,"no new shot, no push");

    Reset(5);Message(4);
    Check(fires==0,"an older count (0x690420 ignores it) adds nothing");

    testAuthority=false;Reset(5);Message(6);testAuthority=true;
    Check(fires==0,"not the authority: its pose follows the authority's, which has the push");

    operatorNet[kNetFlags]=0;Reset(5);Message(6);operatorNet[kNetFlags]=1;
    Check(fires==0,"local operator: the stock receive fires the copy (its own recoil), nothing added");

    operatorKnown=false;Reset(5);Message(6);operatorKnown=true;
    Check(fires==0,"no operator (an NPC gun: the host fires it): nothing added");

    Put<std::int32_t>(holders+1*kHolderStride,kHolderRecoilType,1);Reset(5);Message(6);
    Put<std::int32_t>(holders+1*kHolderStride,kHolderRecoilType,kBodyRecoil);
    Check(fires==0,"AimRecoil mount (a machine gun's aim jitter): left alone");

    testOnline=false;Reset(5);Message(6);testOnline=true;
    Check(fires==0 && stockCalls==1,"offline: the stock message only");

    Put<std::uint64_t>(veh,kHolderCount,kMostHolders+1);Reset(5);Message(6);Put<std::uint64_t>(veh,kHolderCount,3);
    Check(fires==0 && stockCalls==1,"an implausible holder count: the stock message only");

    Check(Decide(1,2,true,true,0).count==1 && Decide(1,2,false,true,0).count==0 && Decide(1,2,true,false,0).count==0,
          "Decide: remote operator and authority both needed");
    std::printf("gunner_recoil: %d checks passed\n",checks);
    return 0;
}
