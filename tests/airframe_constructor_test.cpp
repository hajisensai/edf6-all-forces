// Production shape selection at the native constructor's pre-mission mark=0.
#define EDF6_TEST_AIRCRAFT_CLASS 1
#include "../src/body506.cpp"
#include "../src/aircraft_class.cpp"
#include <cstdio>
#include <cstdlib>
#include "../src/edf_layout.h"
#include "../src/config.h"
#include "../src/plugin_log.h"
#include "../src/dreadnought.h"
#include "../src/heli.h"
#include "../src/jet.h"
#include "../src/sazabi.h"
namespace crew {
unsigned char* image=nullptr;
void Log(const char*,...) noexcept {}
namespace airframe {
void* received=nullptr;
void* provided=nullptr;
bool Install() noexcept {return true;}
void Reset() noexcept {received=provided=nullptr;}
void* CoarseFor(void* shape) noexcept {received=shape;return provided;}
}
void Unused() noexcept { void(*volatile fn)()=std::abort; fn(); }
const Config& Cfg() noexcept { Unused(); static Config c; return c; }
bool JetBodyStep(unsigned char*,float*,float*) noexcept { Unused(); return false; }
bool JetHeldStep(unsigned char*,float*,float*) noexcept { Unused(); return false; }
bool SubBodyStep(unsigned char*,float*,float*) noexcept { Unused(); return false; }
int flightCalls=0;
bool PlayerJetBodyStep(unsigned char*,float*,float*) noexcept {++flightCalls;return false;}
namespace aircraft {
void __fastcall FixedWingInput(void*,std::uintptr_t,void*,void*) noexcept {Unused();}
unsigned char* __fastcall FixedWingSeat(void*,void*) noexcept {Unused();return nullptr;}
void __fastcall FixedWingRide(void*,bool) noexcept {Unused();}
}
namespace kick {
void __fastcall FixedWingFire(unsigned char*,unsigned char*) noexcept {Unused();}
}
int factories=0;
bool edf41c::AddFactory(const wchar_t* name,CreateFn fn) noexcept {
    ++factories;
    return !std::wcscmp(name,L"EDF6VC_FixedWing") && fn==&aircraft::Create;
}
bool SazabiBodyStep(unsigned char*,float*,float*) noexcept { Unused(); return false; }
bool DreadnoughtBodyStep(unsigned char*,float*,float*) noexcept { Unused(); return false; }
float MapRay(const float*,const float*,float*) noexcept { Unused(); return false; }
bool SubMessage(unsigned char*,std::uint32_t,void*,MessageRestore*) noexcept { Unused(); return false; }
bool PlayerJetMessage(unsigned char*,std::uint32_t msg,void*,MessageRestore*) noexcept {return msg==kMsgDie;}
bool PrimerMessage(unsigned char*,std::uint32_t,void*,MessageRestore*) noexcept { Unused(); return false; }
bool SazabiMessage(unsigned char*,std::uint32_t,void*,MessageRestore*) noexcept { Unused(); return false; }
bool DreadnoughtMessage(unsigned char*,std::uint32_t,void*,MessageRestore*) noexcept { Unused(); return false; }
namespace {
// Two ragdoll parts: a stand-in (a convex, pylib/aircraft_collision.py) and then the airframe's compound.
unsigned char standIn[0x80]{},shapeFixture[0x80]{};
alignas(16) unsigned char parts[2*0xC0]{};
int shapeCalls=0;
void* added=nullptr;
void* released=nullptr;
int additions=0,releases=0;
void Add(void* shape) {++additions;added=shape;}
void Drop(void* shape) {++releases;released=shape;}
void* ShapeFixture(void* proxy) { ++shapeCalls;return proxy==parts ? standIn : shapeFixture; }
void Jump(std::size_t at,std::uintptr_t fn) {
    const unsigned char prefix[]={0xFF,0x25,0,0,0,0};
    std::memcpy(image+at,prefix,6);std::memcpy(image+at+6,&fn,8);
}
int tests=0;
void Check(bool yes,const char* why) { ++tests;if(!yes){std::printf("FAIL %s\n",why);std::exit(1);} }
}
}
int main() {
    using namespace crew;
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x2000000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    Check(image!=nullptr,"private fixture image");
    Jump(kGetShape,reinterpret_cast<std::uintptr_t>(&ShapeFixture));
    alignas(16) unsigned char vehicle[0x1800]{};
    Put<void*>(vehicle,0,image+kHelicopterBase);
    Put<std::size_t>(vehicle,0x13A8,2);
    Put<void*>(vehicle,0x1398,parts);
    Put<void*>(parts,0x50,parts);Put<void*>(parts+0xC0,0x50,parts+0xC0);
    Put<void*>(standIn,0,image+kCompoundVtable+0x100);   // not a compound
    Put<void*>(shapeFixture,0,image+kCompoundVtable);
    Put<std::uint64_t>(shapeFixture,0x28,kAirframeMagic);
    Check(At<float>(vehicle,kSpeedGain)==0.0f,"mission mark has not arrived");
    // range 2026-10-21: a stand-in part ahead of the airframe (the Dreadnought had flown as a 1 cm box)
    Check(AirframeShape(vehicle)==shapeFixture,"tagged aircraft uses its compound part, past a stand-in, before mission_setup");
    Jump(kAddRef,reinterpret_cast<std::uintptr_t>(&Add));
    Jump(kRelease,reinterpret_cast<std::uintptr_t>(&Drop));
    void* output=standIn;
    Check(MakeAirframe(&output,nullptr,vehicle) && output==shapeFixture && airframe::received==shapeFixture,
          "construction retains the original if no cover is available");
    Check(additions==1 && added==shapeFixture && releases==1 && released==standIn,
          "unmodified flight compound acquired once, old handle released once");
    airframe::provided=vehicle;
    airframe::received=nullptr;
    Check(MakeAirframe(&output,nullptr,vehicle) && output==vehicle && airframe::received==shapeFixture,
          "retained cover becomes the flight shape before the mission mark");
    Check(additions==1 && releases==2 && released==shapeFixture,
          "no extra reference on either shape, previous handle released once");
    Check(AirframeShape(vehicle)==shapeFixture,"the ragdoll retains its detailed shape");
    airframe::Reset();
    Put<float>(vehicle,kSpeedGain,7005.0f);
    Check(AirframeShape(vehicle)==shapeFixture,"same compound after mission_setup");
    Put<float>(vehicle,kSpeedGain,7401.0f);
    Put<std::uint64_t>(shapeFixture,0x28,0);
    Check(AirframeShape(vehicle)==nullptr,"untagged Sazabi retains original shape");
    Put<float>(vehicle,kSpeedGain,1.0f);
    Check(AirframeShape(vehicle)==nullptr,"untagged stock helicopter retains original shape");
    Put<std::uint64_t>(shapeFixture,0x28,kAirframeMagic+1);
    Check(AirframeShape(vehicle)==nullptr,"foreign tag fails closed");
    Put<std::uint64_t>(shapeFixture,0x28,kAirframeMagic);
    Put<void*>(shapeFixture,0,nullptr);
    Check(AirframeShape(vehicle)==nullptr,"no compound part fails closed");
    Put<void*>(shapeFixture,0,image+kCompoundVtable);
    Put<void*>(vehicle,0,nullptr);shapeCalls=0;
    Check(AirframeShape(vehicle)==nullptr && !shapeCalls,"non-helicopter never reads parts");
    Put<void*>(vehicle,0,image+kHelicopterBase);
    Put<std::size_t>(vehicle,0x13A8,65);
    Check(AirframeShape(vehicle)==nullptr,"implausible part count fails closed");
    Put<std::size_t>(vehicle,0x13A8,1);
    Check(AirframeShape(vehicle)==nullptr,"only the stand-in: no airframe");
    // Production factory and vtables. No native game code runs here. In
    // particular the legacy table and rotor functions are deliberately blank.
    for(const auto& p:aircraft::kExpected)std::memcpy(image+p.rva,p.bytes,sizeof p.bytes);
    auto** base=reinterpret_cast<void**>(image+kVtHeliBase);
    auto** aux=reinterpret_cast<void**>(image+aircraft::kAuxTable);
    base[-1]=image+0x1C89EB8;aux[-1]=image+0x1C89EE0;
    base[1]=image+0x64FAE0;aux[0]=image+0x64F978;
    base[5]=image+0x653680;base[46]=image+0x6530E0;base[61]=image+0x650010;
    image[aircraft::kInit]^=1;
    Check(!aircraft::Install() && factories==0,"wrong initializer disables the independent factory");
    image[aircraft::kInit]^=1;
    Check(aircraft::Install() && aircraft::Install() && factories==1,"register exactly once");
    alignas(16) unsigned char jet[aircraft::kBytes+16]{};
    jet[aircraft::kBytes]=0xF5;jet[0x2020]=jet[0x2021]=1;
    aircraft::Complete(jet);
    auto** vp=At<void**>(jet,0);
    auto** iface=At<void**>(jet,0x120);
    Check(vp!=base && vp!=reinterpret_cast<void**>(image+kVt506) && aircraft::OwnTable(vp) &&
          !Heli506Vtable(vp) && iface!=aux && vp[-1]==base[-1] && iface[-1]==aux[-1],"distinct class and both base locators");
    Check(vp[1]==reinterpret_cast<void*>(&aircraft::Destroy) && iface[0]==reinterpret_cast<void*>(&aircraft::DestroyAux),
          "both deleting destructors own the extended allocation");
    Check(vp[9]==reinterpret_cast<void*>(&aircraft::Message) && vp[57]==reinterpret_cast<void*>(&aircraft::Physics) &&
          vp[55]==reinterpret_cast<void*>(&aircraft::FixedWingInput) && vp[49]==reinterpret_cast<void*>(&aircraft::FixedWingSeat) &&
          vp[50]==reinterpret_cast<void*>(&aircraft::FixedWingRide) && vp[48]==reinterpret_cast<void*>(&kick::FixedWingFire),
          "distinct input, boarding, ride, physics, damage and shot entries");
    Check(!At<unsigned short>(jet,0x2020) && At<int>(jet,0x16D0)==3 && jet[aircraft::kBytes]==0xF5,
          "holder groups, triggers and allocation limit");
    Check(aircraft::Dedicated(jet) && BodyOf(jet)==PluginBody::playerJet && BodyMark(jet)==0,"identity before mission_setup");
    for(float mark:{7201.f,7202.f,7001.f,7101.f,7401.f,1.f,7201.5f}) {
        const bool player=mark==7201.f || mark==7202.f;
        Put<float>(jet,kSpeedGain,mark);
        Check(aircraft::Dedicated(jet) && BodyOf(jet)==PluginBody::playerJet && BodyMark(jet)==(player ? mark : 0.f),
              "wrong setup cannot give another module control");
        Put<void*>(vehicle,0,image+kVt506);Put<float>(vehicle,kSpeedGain,mark);
        Check(aircraft::Dedicated(vehicle)==player,"only the two legacy model marks use the player identity");
    }
    Put<float>(jet,kSpeedGain,7202.f);
    Put<void*>(jet,kBody,jet);
    Check(!aircraft::FlightReady(),"no solver means no control");
    solverWriteOk=bodyPartOk=baseMessageOk=dieOk=true;
    Check(!Body506Ok() && !Body506ReadsSolver() && aircraft::FlightReady(),"independent of 506 patch and optional getters");
    reinterpret_cast<PhysicsFn>(vp[57])(jet);
    Check(flightCalls==1,"no rotor fallback on an uncommanded aircraft");
    jet[kDead]=1;
    reinterpret_cast<PhysicsFn>(vp[57])(jet);
    Check(flightCalls==1 && Die506(jet) && !Die506(vehicle),"independent damage dispatch, no update of wrecks");
    VirtualFree(image,0,MEM_RELEASE);
    std::printf("airframe constructor: %d checks passed\n",tests);
}
