// EDF6VC_FixedWing is a scene factory in its own right. Base construction
// sets up the game's air body, parts, weak references and seat storage. No
// Vehicle506 factory/constructor or live rotor dispatch table participates.
// Native layout and slot contracts: tests/aircraft_class_native_audit.py.
#include "aircraft_class.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "layout.h"
#include "memory.h"
#include "physical_recoil.h"
#include "plugin_body.h"
#include "plugin_log.h"
#include <atomic>
#include <cstring>

namespace crew::aircraft {
namespace {
constexpr unsigned kNew=0x12D85B0,kDelete=0x12D85EC,kInit=0x64E3D0,kRelease=0x64F750;
constexpr unsigned kAuxTable=0x17DF988,kInitHolders=0x61B770,kState=0x650010;
constexpr std::size_t kBytes=0x2030,kAux=0x120,kTrigger=0x2020,kGroups=0x16D0;
constexpr int kBaseSlots=62,kMainSlots=64,kAuxSlots=22;
struct Dispatch {
    // Keep the two genuine common-base locators for native casts. Each vptr
    // points at slot zero, immediately after the complete-object locator.
    void* main[kMainSlots+1]{};
    void* aux[kAuxSlots+1]{};
};
Dispatch tables;
std::atomic<bool> ready{false};
using Alloc=void*(__fastcall*)(std::size_t);
using Free=void(__fastcall*)(void*,std::size_t);
using BaseCtor=void(__fastcall*)(void*,void*,float*);
using BaseDtor=void(__fastcall*)(void*);

void* __fastcall Destroy(void* v,unsigned flags) noexcept {
    reinterpret_cast<BaseDtor>(image+kRelease)(v);
    if(flags&1)reinterpret_cast<Free>(image+kDelete)(v,kBytes);
    return v;
}
void* __fastcall DestroyAux(unsigned char* self,unsigned flags) noexcept {
    return Destroy(self-kAux,flags);
}
void __fastcall ChangeState(unsigned char* v,int state) noexcept {
    reinterpret_cast<void(__fastcall*)(void*,int)>(image+kState)(v,state);
    if(!state)v[kTrigger]=v[kTrigger+1]=0;
}
bool __fastcall SupportsHolders(void*) noexcept {return true;}
void __fastcall EmptyEvent(void*) noexcept {}

struct Fingerprint { unsigned rva; unsigned char bytes[8]; };
constexpr Fingerprint kExpected[]={
    {kNew,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B}},
    {kDelete,{0xE9,0xB7,0x0B,0x00,0x00,0xCC,0xCC,0xCC}},
    {kInit,{0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57}},
    {kRelease,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C}},
    {kState,{0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83}},
    {kInitHolders,{0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57}},
    {0x61B8F0,{0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x6C}},
    {0x62C000,{0x48,0x8B,0x41,0x08,0x48,0x85,0xC0,0x74}},
    {0x62EA10,{0x48,0x8B,0x42,0x10,0x0F,0x57,0xDB,0x48}},
    {kFindSeat,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C}},
    {kRideAi,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74}},
    {0x652E70,{0x48,0x89,0x5C,0x24,0x08,0x55,0x56,0x57}},
};
bool Prepare() noexcept {
    for(const auto& p:kExpected)if(!Matches(p.rva,p.bytes,sizeof p.bytes)) {
        Log("FIXEDWING profile mismatch at EDF+%X",p.rva);return false;
    }
    auto** base=reinterpret_cast<void**>(image+kVtHeliBase);
    auto** second=reinterpret_cast<void**>(image+kAuxTable);
    if(!Readable(base-1,(kBaseSlots+1)*sizeof(void*)) || !Readable(second-1,sizeof tables.aux) ||
       base[-1]!=image+0x1C89EB8 || second[-1]!=image+0x1C89EE0 ||
       base[1]!=image+0x64FAE0 || second[0]!=image+0x64F978 || base[5]!=image+0x653680 ||
       base[46]!=image+0x6530E0 || base[61]!=image+kState)return false;
    std::memcpy(tables.main,base-1,(kBaseSlots+1)*sizeof(void*));
    std::memcpy(tables.aux,second-1,sizeof tables.aux);
    auto** vp=tables.main+1;
    vp[1]=reinterpret_cast<void*>(&Destroy);
    vp[9]=reinterpret_cast<void*>(&Message);
    vp[46]=image+kInitHolders;  // common setup and per-holder list (stores.cpp)
    vp[48]=reinterpret_cast<void*>(&kick::FixedWingFire);
    vp[kSlotFindSeat]=reinterpret_cast<void*>(&FixedWingSeat);
    vp[kSlotRideAi]=reinterpret_cast<void*>(&FixedWingRide);
    vp[kSlotInput]=reinterpret_cast<void*>(&FixedWingInput);
    vp[57]=reinterpret_cast<void*>(&Physics);
    vp[61]=reinterpret_cast<void*>(&ChangeState);
    vp[62]=reinterpret_cast<void*>(&SupportsHolders);
    vp[63]=reinterpret_cast<void*>(&EmptyEvent);
    tables.aux[1]=reinterpret_cast<void*>(&DestroyAux);
    return true;
}
void Complete(unsigned char* v) noexcept {
    // The base ctor has registered its object. Never release a live seat or
    // leave the base deleting destructor (0x2020 bytes) on this allocation.
    Put<int>(v,kGroups,3);
    v[kTrigger]=v[kTrigger+1]=0;
    Put<void**>(v,kAux,tables.aux+1);
    Put<void**>(v,0,tables.main+1);
}
void Create(void* info) noexcept {
    auto* v=static_cast<unsigned char*>(reinterpret_cast<Alloc>(image+kNew)(kBytes));
    if(!v){Log("FIXEDWING allocation failed");return;}
    float baseParameter=0.09f;
    reinterpret_cast<BaseCtor>(image+kInit)(v,info,&baseParameter);
    Complete(v);
    Log("FIXEDWING create object=%p table=%p interface=%p mark=%.0f",v,tables.main+1,tables.aux+1,BodyMark(v));
}
} // namespace

bool Installed() noexcept {return ready.load();}
bool OwnTable(const void* table) noexcept {return table==tables.main+1;}
bool Install() noexcept {
    if(ready.load())return true;
    const bool ok=Prepare() && edf41c::AddFactory(kName,&Create);
    ready.store(ok);
    Log("HOOK %s factory=%d primary=%p aux=%p",kVehicleClass,ok ? 1 : 0,tables.main+1,tables.aux+1);
    return ok;
}
} // namespace crew::aircraft
