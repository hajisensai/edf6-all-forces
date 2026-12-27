// A fired holder (VehicleBase slot 48), not the trigger or a rendered frame.
// The remote gunner bridge also calls this slot on the chassis authority.
#include "physical_recoil.h"
#include "fixed_wing.h"
#include "edf_layout.h"
#include "edf/weapon.h"
#include "edf/patch.h"
#include "gunnerrecoil.h"
#include "memory.h"
#include "layout.h"
#include "config.h"
#include "plugin_log.h"
#include "plugin_body.h"
#include "stores.h"
#include <atomic>
#include <cstring>

namespace crew::kick {
namespace {
bool ready=false;
using Fired=void(__fastcall*)(unsigned char*,unsigned char*);
constexpr unsigned massFn=0x11B13D0,motionFn=0x11B14A0,pointFn=0x11B0CB0;
constexpr unsigned char massHead[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x81,0,1,0,0,0x48,0x8B,0xD9};
constexpr unsigned char massTail[]={0x0F,0x57,0xD2,0xF2,0x0F,0x10,0x40,0x40};
constexpr unsigned char motionHead[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x81,0,1,0,0,0x8B,0x91,0xF0,0,0,0};
constexpr unsigned char pointHead[]={0x48,0x83,0xEC,0x38,0x48,0x8B,0x81,0,1,0,0,0x4D,0x8B,0xC8};
constexpr unsigned tables[]={0x17DB238,0x17D8FA0,0x17D9458,0x17DADB0,0x17DC250,0x17DC620,0x17E01B0};
void* next[sizeof(tables)/sizeof(*tables)]{};
std::atomic<unsigned> logged[sizeof(tables)/sizeof(*tables)]{};

float SolverMass(void* body) noexcept {
    return reinterpret_cast<float(__fastcall*)(void*)>(image+massFn)(body);
}
bool Push(const unsigned char* v,bool air,const Impulse& shot,const float* pos,float& kg) noexcept {
    // Same CarBase / TankBase handle stock BodyRecoil uses. Havok applies
    // J at the actual muzzle, using its current centre of mass and inverse
    // inertia; contacts, suspension, drag and brakes remain entirely native.
    auto* body=At<void*>(v,air ? 0x1650 : 0x1698);
    if(!body || reinterpret_cast<int(__fastcall*)(void*)>(image+motionFn)(body)!=2)return false;
    kg=SolverMass(body);
    if(!(kg>=100 && std::isfinite(kg)))return false;
    alignas(16) const float j[]={shot.j[0],shot.j[1],shot.j[2],0.0f};
    alignas(16) const float p[]={pos[0],pos[1],pos[2],1.0f};
    const auto readVelocity=reinterpret_cast<const float*(__fastcall*)(void*)>(image+0x11B1300);
    static std::atomic<unsigned> samples[2]{};
    const bool sample=Cfg().debug && samples[air ? 1 : 0].fetch_add(1)<10;
    float initial[3]{};
    if(sample)std::memcpy(initial,readVelocity(body),sizeof initial);
    reinterpret_cast<void(__fastcall*)(void*,const float*,const float*)>(image+pointFn)(body,j,p);
    if(sample) {
        const float* after=readVelocity(body);
        Log("RECOIL SOLVER air=%d kg=%.2f dv=(%.6f,%.6f,%.6f) expected=(%.6f,%.6f,%.6f)",
            air ? 1 : 0,kg,after[0]-initial[0],after[1]-initial[1],after[2]-initial[2],j[0]/kg,j[1]/kg,j[2]/kg);
    }
    return true;
}
bool Apply(unsigned index,unsigned char* v,unsigned char* w) noexcept {
    if(!Cfg().enabled || !v || v[kDead] || !w)return false;
    const float mark=index==0 ? BodyMark(v) : 0;
    if(index==0 && (!JetMassOf(mark) || !fixedwing::Wing(v)))return false;
    std::size_t length=0;
    const auto* file=WeaponFile(w,&length);
    if(!file)return false;
    const float mass=Projectile({file,length},mark);
    if(!mass) {
        static std::atomic<unsigned> unprofiled[7]{};
        if(Cfg().debug && unprofiled[index].fetch_add(1)<3)
            Log("RECOIL stock class=%u file=%.*ls",index,static_cast<int>(length),file);
        return false;
    }
    if(!VehicleAuthority(v))return true;  // the remote hull follows its authority
    const float speed=At<float>(w,kWeaponSpeed)*60.0f;
    float pos[3]{},dir[3]{};
    Impulse shot;
    if(!edf::MeanMuzzle(w,64,pos,dir) || !Shot(mass,speed,dir,pos,reinterpret_cast<const float*>(v+kPosition),shot))return false;
    float kg=0;
    if(!Push(v,index==0,shot,pos,kg))return false;
    if(Cfg().debug && logged[index].fetch_add(1)<12)
        Log("PHYSICAL RECOIL %.*ls mark=%.0f kg=%.1f shot=%.3f speed=%.1f J=(%.2f,%.2f,%.2f) rXJ=(%.2f,%.2f,%.2f)",
            static_cast<int>(length),file,mark,kg,mass,speed,shot.j[0],shot.j[1],shot.j[2],shot.torque[0],shot.torque[1],shot.torque[2]);
    return true;
}
template<unsigned I> void __fastcall OnFire(unsigned char* v,unsigned char* holder) {
    const auto original=reinterpret_cast<Fired>(next[I]);
    unsigned char* weapon=nullptr;
    float strength=0;
    bool replace=false;
    __try {
        if(holder && (I==0 || At<int>(holder,0x20)==0)) {
            weapon=At<unsigned char*>(holder,0x10);
            if(weapon) {
                strength=At<float>(weapon,0xBD8);
                replace=Apply(I,v,weapon) && I!=0;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){replace=false;}
    if(!replace){original(v,holder);return;}
    // Keep the native shot notification, animation and any other chained
    // observers, but not a second fixed velocity kick. Restore even on SEH.
    __try {
        Put<float>(weapon,0xBD8,0.0f);
        original(v,holder);
    } __finally {Put<float>(weapon,0xBD8,strength);}
}
constexpr Fired callbacks[]={OnFire<0>,OnFire<1>,OnFire<2>,OnFire<3>,OnFire<4>,OnFire<5>,OnFire<6>};
static_assert(sizeof(callbacks)/sizeof(*callbacks)==sizeof(tables)/sizeof(*tables));
}
// New player aircraft dispatch this directly. Native holder notification
// remains independent of the legacy vtable and its installed hook chain.
void __fastcall FixedWingFire(unsigned char* v,unsigned char* holder) noexcept {
    __try {
        if(ready && holder)Apply(0,v,At<unsigned char*>(holder,0x10));
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    reinterpret_cast<Fired>(image+0x62EA10)(v,holder);
}
void SideGun(const unsigned char* v,const float* muzzle,const float* target,float kg,float speed) noexcept {
    if(!ready || !Cfg().enabled || !v || v[kDead] || !fixedwing::Wing(v) || !VehicleAuthority(const_cast<unsigned char*>(v)))return;
    const float dir[]={target[0]-muzzle[0],target[1]-muzzle[1],target[2]-muzzle[2]};
    Impulse shot;
    float mass=0;
    if(Shot(kg,speed,dir,muzzle,reinterpret_cast<const float*>(v+kPosition),shot))
        Push(v,true,shot,muzzle,mass);
}
void Install() noexcept {
    if(!Matches(massFn,massHead,sizeof massHead) || !Matches(massFn+0x4A,massTail,sizeof massTail) ||
       !Matches(motionFn,motionHead,sizeof motionHead) || !Matches(pointFn,pointHead,sizeof pointHead)) {
        Log("PHYSICAL RECOIL native body signatures differ");return;
    }
    ready=true;
    unsigned hooked=0;
    for(unsigned i=0;i<sizeof(tables)/sizeof(*tables);++i) {
        auto** slot=reinterpret_cast<void**>(image+tables[i])+48;
        if(edf::ChainVtableSlot(slot,reinterpret_cast<void*>(callbacks[i]),&next[i]))++hooked;
    }
    Log("HOOK physical recoil=%u/7",hooked);
}
}  // namespace crew::kick
