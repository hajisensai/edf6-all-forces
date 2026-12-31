// The bullets' candidate hook (src/jet_hooks.cpp AddBodyHook / InstallBulletPass) against a private executable
// buffer standing in for EDF.dll: no game is loaded. It installs on its own signatures (no 506 physics, no heli
// profile, no jets). The online local player's own ride is spared; without that exemption, a jet flown, or a sidecar
// passenger, every round goes to the stock function.
#include "../src/jet_hooks.cpp"
#include <cstdio>
#include <cstdlib>
#include <thread>
#include "../src/config.h"
#include "../src/plugin_log.h"
#include "../src/plugin_body.h"
#include "../src/booster.h"
#include "../src/netprobe.h"
#include "../src/shield.h"
#include "../src/sidecar.h"

namespace {
int failures=0,lookups=0,sidecarAsks=0,stockCalls=0,passengersNow=0;
int sessionReads=0;
bool sidecarPasses=false,sessionOn=false;
bool motionScenario=false,localPilot=true,npcPilot=true;
unsigned char owner[0x2000]{},target[0x100]{},core[0xA00]{},collector[0x100]{};
void Check(bool pass,const char* what) {
    std::printf("%s %s\n",pass ? "PASS" : "FAIL",what);
    if(!pass)++failures;
}
void __fastcall StockAddBody(void*,std::uint32_t) { ++stockCalls; }
const void* __fastcall BodyObjectRec(std::uint32_t) { ++lookups;return target; }
void Jump(unsigned rva,const void* to) {
    unsigned char* p=crew::image+rva;
    p[0]=0x48;p[1]=0xB8;std::memcpy(p+2,&to,8);p[10]=0xFF;p[11]=0xE0;
}
}  // namespace

// What the hook's other parts are, here: the shield never lets a round through; the sidecar's passengers and their
// pass are the test's.
namespace crew {
unsigned char* image=nullptr;
const Config& Cfg() noexcept { static Config c{};return c; }
void Log(const char*,...) noexcept {}
BulletAddBodyFn BulletCollectorFastPath() noexcept { return nullptr; }   // tests/native_body_math_test.cpp has its own
int FaultLog(const char*,const EXCEPTION_POINTERS*) noexcept { return EXCEPTION_EXECUTE_HANDLER; }
ULONGLONG GameMs() noexcept { return 1000; }
ULONGLONG GameFrame() noexcept { return 60; }
bool InSession() noexcept { ++sessionReads;return sessionOn; }
void TakeShieldRules(ShieldRules& rules) noexcept { rules=ShieldRules{};rules.all=false; }
bool ShieldLetsThrough(void*,std::uint32_t) noexcept { return false; }
int SidecarPassengers() noexcept { return passengersNow; }
bool SidecarBulletPass(const void* o,const void* t,const void*) noexcept { ++sidecarAsks;return sidecarPasses && o==owner && t==target; }
// Native setup is never run. The motion scenario exercises both sides
// of the real pilot/physics handoff without a physics world.
void MissingDependency() noexcept { void(*volatile stop)()=std::abort;stop(); }
bool Body506Ok() noexcept { MissingDependency();return false; }
bool InstallJetProps() noexcept { MissingDependency();return false; }
bool InstallBoosters() noexcept { MissingDependency();return false; }
bool InstallShields() noexcept { MissingDependency();return false; }
float ShieldBlock(const unsigned char*,float*) noexcept { if(!motionScenario)MissingDependency();return 0.0f; }
bool JetMotionProps(void*) noexcept { if(!motionScenario)MissingDependency();return true; }
float BodyMark(const void*) noexcept { MissingDependency();return 0.0f; }
namespace jet {
Jet jets[kMaxJets]{};
bool Alive(const ObjRef& ref) noexcept {
    // These fixtures own native-shaped buffers; preserve the production weak identity/liveness contract.
    if(!ref.obj || !ref.ctrl || !Readable(ref.ctrl,0x10) || At<long>(ref.ctrl,8)<=0)return false;
    const auto* object=static_cast<const unsigned char*>(ref.obj);
    return Readable(object,kSeats+8) && At<const void*>(object,kSelfCtrl)==ref.ctrl && !(object[kObjFlags]&kObjDeleted);
}

Jet* FindJet(const unsigned char* v) noexcept {
    if(!motionScenario)MissingDependency();
    return jets[0].ref.Is(v) ? jets : nullptr;
}
Jet* MotherOf(const Jet&) noexcept { MissingDependency();return nullptr; }
bool InstallSpawn() noexcept { MissingDependency();return false; }
bool InstallBay(bool) noexcept { MissingDependency();return false; }
bool InstallDolls() noexcept { MissingDependency();return false; }
bool InstallFarRender() noexcept { MissingDependency();return false; }
bool PrimerCorpseStep(unsigned char*,float*,float*) noexcept { MissingDependency();return false; }
}  // namespace jet
bool AmmoHasTandemSkips() noexcept { return false; }
bool AmmoShouldSkipBody(const void*,std::uint32_t) noexcept { return false; }
bool IsJet(const void* v) noexcept {return motionScenario && v==owner;}
bool JetFliesItself(const void*) noexcept {return false;}
bool NpcDriver(const unsigned char*) noexcept {return npcPilot;}
bool OnlineRunsHere(const void*) noexcept {return localPilot;}
void SupportAircraftFrame(unsigned char*) noexcept {}
void NoteAirTraffic(const unsigned char*,bool) noexcept {}
void JetPropellers(unsigned char*) noexcept {}
void JetFrame(unsigned char* v) noexcept {
    auto* const j=jet::FindJet(v);
    if(!j)MissingDependency();
    j->m.ready=true;j->seen=GameMs();j->flightSolver.valid=true;
    j->m.vel[0]=88.f;j->m.omega[1]=.3f;
}
#include "../src/jet_dispatch.inc"
}  // namespace crew

int main() {
    using namespace crew;
    using namespace crew::jet;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x17A0000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    if(!image)return 2;
    std::memcpy(image+kAddBody,kAddBodySig,sizeof(kAddBodySig));
    std::memcpy(image+kBodyObject,kBodyObjectSig,sizeof(kBodyObjectSig));
    std::memcpy(image+kBodyObject+11,kBodyObjectSig2,sizeof(kBodyObjectSig2));
    auto slot=reinterpret_cast<void**>(image+kAddBodySlot);
    *slot=reinterpret_cast<void*>(&StockAddBody);
    // Only the hook's own signatures: no 506 physics hook, no heli profile, InstallJets never runs.
    Check(InstallBulletPass() && PassThrough() && !HooksOk() && *slot==reinterpret_cast<void*>(&AddBodyHook),
          "the bullets' hook installs on its own signatures, without the jets");
    Jump(kBodyObject,reinterpret_cast<const void*>(&BodyObjectRec));
    Put<void*>(collector,kCollectorCore,core);Put<void*>(core,kBulletOwner,owner);
    const auto addBody=reinterpret_cast<AddBodyFn>(*slot);

    addBody(collector,7);
    Check(stockCalls==1 && lookups==0 && sidecarAsks==0,"nothing to pass: the stock path, no body lookup, no table read");
    passengersNow=1;sidecarPasses=true;
    addBody(collector,7);
    Check(stockCalls==1 && lookups==1 && sidecarAsks==1,"a riding passenger's round through their own bike is left out");
    sidecarPasses=false;
    addBody(collector,7);
    Check(stockCalls==2 && lookups==2,"a round the passenger may not pass goes to the stock function");
    passengersNow=0;
    addBody(collector,7);
    Check(stockCalls==3 && lookups==2,"the passenger gone: the gate shuts again");
    // A flown plugin jet opens it too (Publish keeps the count with the table).
    jets[0].ref=ObjRef{owner,nullptr};jets[0].seen=GameMs();jets[0].flight=1;
    jets[1].ref=ObjRef{target,nullptr};jets[1].seen=GameMs();jets[1].flight=1;
    Publish(true);
    Check(flights.Find(owner)==flights.jet && flights.Find(target)==flights.jet+1 &&
          !flights.Find(nullptr) && !flights.Find(image),"published snapshot indexes only active identities");
    addBody(collector,7);
    Check(stockCalls==3 && lookups==3,"a jet's round through its wingman is left out");
    jets[0]=Jet{};jets[1]=Jet{};Publish(true);
    Check(!flights.Find(owner) && !flights.Find(target),"republishing removes released slots");
    addBody(collector,7);
    Check(stockCalls==4 && lookups==3,"no jet flown: the gate shuts");

    // Exercise the online exemption through the installed hook and the real player-identity predicate.
    owner[edf::kHumanPlayer]=1;Put<const void*>(owner,edf::kHumanPad,owner);
    Put<const void*>(owner,kHumanVehicle,target);
    addBody(collector,7);
    Check(stockCalls==5 && lookups==3,"offline local player's own ride keeps the stock collision without lookup");
    sessionOn=true;
    addBody(collector,7);
    Check(stockCalls==5,"online local player's own ride is spared");
    owner[edf::kRiderNet+edf::kNetFlags]=1;
    addBody(collector,7);
    Check(stockCalls==6,"another machine's player keeps the stock collision");
    owner[edf::kRiderNet+edf::kNetFlags]=0;owner[edf::kHumanPlayer]=0;
    addBody(collector,7);
    Check(stockCalls==7,"a non-player owner keeps the stock collision");
    owner[edf::kHumanPlayer]=1;Put<const void*>(owner,kHumanVehicle,owner);
    addBody(collector,7);
    Check(stockCalls==8,"a local player's round at another vehicle keeps the stock collision");

    Put<const void*>(owner,kHumanVehicle,target);
    const int beforeOnline=sessionReads;
    {
        bulletcandidates::Scope sweep;
        sessionOn=false;
        addBody(collector,7);
        Check(stockCalls==8 && sessionReads==beforeOnline+1,"online sweep still spares the ride after going offline");
        const int beforeWorker=lookups;
        bool correct=true;
        std::thread worker([&] {
            const auto hook=reinterpret_cast<AddBodyFn>(*slot);
            for(int i=0;i<1000;++i) {
                Put<const void*>(owner,kHumanVehicle,i%2 ? owner : target);
                const int before=stockCalls;
                hook(collector,7);
                if(stockCalls!=before+i%2)correct=false;
            }
        });
        worker.join();
        Check(correct && stockCalls==508 && lookups==beforeWorker+1000,"worker spares only the 500 own-ride hits");
        Check(sessionReads==beforeOnline+1,"worker never probes the session");
    }
    Put<const void*>(owner,kHumanVehicle,target);
    const int beforeOffline=lookups;
    addBody(collector,7);
    Check(stockCalls==509 && lookups==beforeOffline && sessionReads==beforeOnline+2,"after the sweep offline is stock again");
    {
        bulletcandidates::Scope sweep;
        sessionOn=true;
        addBody(collector,7);
        Check(stockCalls==510 && lookups==beforeOffline && sessionReads==beforeOnline+3,
              "offline sweep keeps stock without lookup after going online");
    }
    addBody(collector,7);
    Check(stockCalls==510 && lookups==beforeOffline+1 && sessionReads==beforeOnline+5,
          "after the sweep both gates probe the live session and spare the ride");
    Put<const void*>(owner,kHumanVehicle,owner);

    // No clock advancement. A command valid even a millisecond ago on
    // the former authority must never reach the next physics step.
    motionScenario=true;
    unsigned char ctrl[16]{};
    Put<void*>(owner,kSelfCtrl,ctrl);Put<int>(ctrl,8,1);Put<void*>(owner,kBody,core);
    jets[0].ref=ObjRef::Of(owner);
    float lin[3]{},ang[3]{};
    JetPilotStep(owner);
    Check(JetBodyStep(owner,lin,ang) && lin[0]==88.f && ang[1]==.3f,"local NPC pilot supplies the flight command");
    localPilot=false;lin[0]=3.f;ang[1]=5.f;
    owner[kFireGun]=1;owner[kFireMissile]=1;
    JetPilotStep(owner);
    Check(!JetBodyStep(owner,lin,ang) && lin[0]==3.f && ang[1]==5.f && !jets[0].flightSolver.valid,
          "authority transfer immediately invalidates the old solver and preserves replicated motion");
    Check(owner[kFireGun] && owner[kFireMissile],"replicated trigger bytes belong to the network owner");
    localPilot=true;JetPilotStep(owner);
    Check(JetBodyStep(owner,lin,ang) && lin[0]==88.f,"new local authority supplies a fresh command");
    npcPilot=false;JetPilotStep(owner);
    Check(!JetBodyStep(owner,lin,ang),"a seat change cannot replay the NPC pilot command");
    jets[0]=Jet{};motionScenario=false;
    VirtualFree(image,0,MEM_RELEASE);
    std::printf("bullet_pass_test: %d failures\n",failures);
    return failures ? 1 : 0;
}
