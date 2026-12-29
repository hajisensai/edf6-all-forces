// The one fixed-wing mass and contact path for both pilots. The stock 506
// supplies the scene/seat ABI. Only the airframe compound owns inertia.
#include "fixed_wing.h"
#include "edf_layout.h"
#include "memory.h"
#include "plugin_body.h"
#include "plugin_log.h"
#include "config.h"
#include "scene.h"
#include "stores.h"
#include "body506.h"
#include <atomic>
namespace crew::fixedwing {
namespace {
constexpr unsigned massFn=0x11B13D0,motionFn=0x11B14A0;
constexpr unsigned char massHead[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x81,0,1,0,0,0x48,0x8B,0xD9};
constexpr unsigned char massTail[]={0x0F,0x57,0xD2,0xF2,0x0F,0x10,0x40,0x40};
constexpr unsigned char motionHead[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x81,0,1,0,0,0x8B,0x91,0xF0,0,0,0};
bool ready=false;
constexpr unsigned setMass=0x11B1930,inertiaFn=0x11B1270;
constexpr unsigned char setHead[]={0x48,0x8B,0x81,0,1,0,0,0x45,0x33,0xC9,0x8B,0x91,0xF0,0,0,0};
constexpr unsigned char setTail[]={0x48,0xFF,0xA0,0xF8,0,0,0};
constexpr unsigned char inertiaHead[]={0x48,0x89,0x5C,0x24,8,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x81,0,1,0};
float SolverMass(void* body) noexcept {
    return reinterpret_cast<float(__fastcall*)(void*)>(image+massFn)(body);
}
bool Prepare(void* body,float mass,float mark,float& kilograms) noexcept {
    if(!ready || !body || !(mass>=100 && mass<=2000000) ||
       reinterpret_cast<int(__fastcall*)(void*)>(image+motionFn)(body)!=2)return false;
    const float before=SolverMass(body);
    if(!(before>0 && std::isfinite(before)))return false;
    // The native SetMass rebuilds the compound shape's mass properties,
    // including principal axes and moments. Inverse mass is stored as hkHalf.
    if(std::fabs(before-mass)<=mass*0.008f){kilograms=before;return true;}
    reinterpret_cast<void(__fastcall*)(void*,float)>(image+setMass)(body,mass);
    alignas(16) float actual[4]{};
    reinterpret_cast<void(__fastcall*)(void*,float*)>(image+inertiaFn)(body,actual);
    const bool ok=std::fabs(actual[3]-mass)<=mass*0.008f &&
        actual[0]>0 && actual[1]>0 && actual[2]>0 && std::isfinite(actual[0]+actual[1]+actual[2]);
    if(ok)kilograms=actual[3];
    static std::atomic<unsigned> reports{0};
    if(Cfg().debug && reports.fetch_add(1)<32)
        Log("WING MASS mark=%.0f kg=%.2f target=%.2f previous=%.2f inertia=(%.1f,%.1f,%.1f) gravity=%.3f ok=%d",
            mark,actual[3],mass,before,actual[0],actual[1],actual[2],At<float>(static_cast<unsigned char*>(body),0x68),ok ? 1 : 0);
    return ok;
}
}  // namespace
bool Ready() noexcept {return ready;}
void Install() noexcept {
    ready=Matches(massFn,massHead,sizeof massHead) && Matches(massFn+0x4A,massTail,sizeof massTail) &&
          Matches(motionFn,motionHead,sizeof motionHead) && Matches(setMass,setHead,sizeof setHead) &&
          Matches(setMass+0x1F,setTail,sizeof setTail) && Matches(inertiaFn,inertiaHead,sizeof inertiaHead);
    Log("HOOK fixed wing mass and solver=%d",ready ? 1 : 0);
}
Impulse Couple(Solver& state,const unsigned char* v,void* body,float burden,bool flying,
               const float* solved,const float* spin,float* velocity,float* rate,bool nearGround) noexcept {
    const float mark=BodyMark(v);
    const auto* spec=JetMassOf(mark);
    if(!spec || !Wing(v) || !Prepare(body,spec->mass*std::fmax(1.0f,burden),mark,state.kilograms)) {
        state={};return {};
    }
    state.clean=spec->mass;
    if(!flying || !Body506ReadsSolver()){state.valid=false;state.contactAccum=0.0f;return {};}
    const auto frame=GameFrame();
    if(frame-state.frame>1){state.valid=false;state.contactAccum=0.0f;} // reboarding, hold or a hand-off
    state.frame=frame;
    // hknpMotionProperties.gravityFactor at +8 of the wrapper's +0x60 copy.
    // The scene steps at 60 Hz, independent of how often it is rendered.
    const float fall=At<float>(static_cast<unsigned char*>(body),0x68)*(14.7f/60.0f);
    return state.Feedback(body,solved,spin,fall,velocity,rate,nearGround);
}
}  // namespace crew::fixedwing
