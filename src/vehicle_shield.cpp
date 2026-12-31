// Vehicle shields (docs/plans/feature-vehicle-shield.md; the rules src/vehicle_shield_logic.h; the table
// pylib/vehicle_shields.py -> src/vehicle_shields.inc).
//
// Where a hit is settled (docs/plans/feature-vehicle-shield.md, "the damage sum"): ApplyDamage 0x547C30 (the damage message
// 0x10000000 of every GameObject) sums the hit into xmm6 (the change, negative a hit: -damage x the defence factors,
// 0x548134..0x548152) and, the object alive (0x548156), adds it to the HP (0x54815F movaps xmm0,xmm6; 0x548162 addss
// xmm0,[rdi+0x2F8]), clamps it to [+0x2F0, +0x2F4] and stores it (0x54817A). Those two instructions (11 bytes, no branch
// lands inside) jump to a shim that hands the object and the change to ShieldHit, which takes what the shield can off a
// hit of a shielded vehicle and returns the rest; the shim adds that to the HP as the stock code did and jumps back to the
// clamp. The hull is never healed after the fact: what the shield took never reaches it. The damage number (xmm6, kept)
// still shows the whole hit.
//
// Online the stock path settles a vehicle's hits only on its damage owner (0x547E1D: a copy that is not the owner's
// forwards the hit instead), so the shield is that machine's count: it regenerates it and sends it (VSHD, object_net.h
// tag 15), the other copies take it (the room is one version: kAllForcesRoomProtocol 39).
#include "vehicle_shield.h"
#include "vehicle_shield_logic.h"
#include "aura.h"
#include "objref.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "netprobe.h"
#include "memory.h"
#include "stores.h"
#include "object_net_transport.h"
#include "edf/patch.h"
#include "edf/hash_index.h"
#include <cstring>

namespace crew {
namespace {
constexpr unsigned kSite=0x54815F,kBack=0x54816A;
constexpr std::size_t kNetFlags=0x128;
const unsigned char kSiteBytes[]={0x0F,0x28,0xC6,0xF3,0x0F,0x58,0x87,0xF8,0x02,0x00,0x00};   // movaps xmm0,xmm6; addss xmm0,[rdi+2F8h]
struct Sig { unsigned rva; unsigned char bytes[8]; };
// Around the site: the dead check before it, the clamp and the store after it (the shim's return lands on the clamp).
const Sig kSigs[]={
    {0x548156,{0x80,0xBF,0xE8,0x02,0x00,0x00,0x00,0x75}},   // cmp byte [rdi+2E8h],0; jne
    {0x54816A,{0xF3,0x0F,0x5D,0x87,0xF4,0x02,0x00,0x00}},   // minss xmm0,[rdi+2F4h]
    {0x548172,{0xF3,0x0F,0x5F,0x87,0xF0,0x02,0x00,0x00}},   // maxss xmm0,[rdi+2F0h]
    {0x54817A,{0xF3,0x0F,0x11,0x87,0xF8,0x02,0x00,0x00}},   // movss [rdi+2F8h],xmm0
};
// The shim, entered by a jmp with rsp 16-aligned (the function body's): ShieldHit(object, change) -> the rest in xmm0.
// After the site only xmm0 (written here), rdi and the non-volatile registers are read before the next call (0x5481C9),
// so the call's volatile registers are free.
constexpr std::size_t kStubHook=12,kStubBack=40;
const unsigned char kStub[]={
    0x48,0x83,0xEC,0x20,                          // sub rsp,20h
    0x48,0x8B,0xCF,                               // mov rcx,rdi
    0x0F,0x28,0xCE,                               // movaps xmm1,xmm6
    0x48,0xB8,0,0,0,0,0,0,0,0,                    // mov rax,ShieldHit
    0xFF,0xD0,                                    // call rax
    0x48,0x83,0xC4,0x20,                          // add rsp,20h
    0xF3,0x0F,0x58,0x87,0xF8,0x02,0x00,0x00,      // addss xmm0,[rdi+2F8h]
    0xFF,0x25,0x00,0x00,0x00,0x00,                // jmp [rip]
    0,0,0,0,0,0,0,0,                              // EDF.dll+0x54816A
};
static_assert(sizeof(kStub)==kStubBack+8,"the shim's slots");

// Full battles have more than 64 vehicles. Only shielded vehicles
// need persistent state. A full table used to check 64 live references
// on every frame of every vehicle that did not get a slot.
vshield::NoShieldBucket noShield[256];
constexpr int kMostSeen=64;
struct Seen {
    ObjRef ref;
    int spec=-1;
    vshield::State st;
    ULONGLONG stepAt=0;          // the last regeneration step's game ms (0 none yet)
    ULONGLONG sentAt=0;
    float sent=0.0f;
    bool everSent=false;
};
Seen seen[kMostSeen];
SRWLOCK lock=SRWLOCK_INIT;
volatile LONG shielded=0;        // seen vehicles with a shield: ShieldHit's fast way out for every other object's hit
bool installed=false,netReady=false;
object_net::StreamGates<kMostSeen,64> gates;

bool Live(const void* obj,const void* ctrl) noexcept { return Readable(obj,kSelfCtrl+8) && ObjRef{obj,ctrl}.Is(obj); }
void Recount() noexcept {
    LONG n=0;
    for(const auto& s:seen)n+=s.ref && s.spec>=0 ? 1 : 0;
    InterlockedExchange(&shielded,n);
}
// The row of `v` (lock held), made when new: a slot of a gone object taken when none is free. Null: all live.
Seen* Take(unsigned char* v) noexcept {
    auto& bucket=noShield[edf::HashOf(v)%_countof(noShield)];
    const auto ref=ObjRef::Of(v);
    if(bucket.Has(v,ref.ctrl))return nullptr;
    Seen* free=nullptr;
    for(auto& s:seen) {
        if(s.ref.obj==v) {
            if(s.ref.Is(v))return &s;
            gates.Forget(s.ref.obj);s=Seen{};Recount();   // another object at a freed one's address
        }
        if(!free && !s.ref)free=&s;
    }
    std::size_t n=0;
    const wchar_t* file=WeaponFile(v,&n);
    if(!file || !n)return nullptr;   // retry an unavailable resource key
    const int spec=vshield::SpecOf(file,n);
    if(spec<0) {
        bucket.Remember(v,ref.ctrl);
        return nullptr;
    }
    if(!free)for(auto& s:seen)if(!objref::Exists(s.ref)){gates.Forget(s.ref.obj);s=Seen{};free=&s;break;}
    if(!free)return nullptr;
    free->ref=ref;
    free->spec=spec;
    free->st=vshield::Full(vshield::kSpecs[spec]);
    Log("VSHIELD v=%p %.*ls: shield %.0f",static_cast<void*>(v),static_cast<int>(n),file,vshield::kSpecs[spec].shield);
    Recount();
    return free;
}
Seen* Find(const void* v) noexcept {
    for(auto& s:seen)if(s.ref.obj==v && s.spec>=0 && s.ref.Is(v))return &s;
    return nullptr;
}
bool Replicated(const void* v) noexcept { return object_net::Replicated(InSession(),At<std::uint16_t>(v,kNetFlags)); }
// This machine settles `v`'s hits: offline, an unregistered copy, or its registered owner (+0x128 bit 0 clear).
bool DamageOwner(const void* v) noexcept { return !Replicated(v) || (At<std::uint16_t>(v,kNetFlags)&1)==0; }

// The shim's call, on the damage function's thread inside its frame: the change the hull gets.
float ShieldHit(unsigned char* obj,float change) noexcept {
    if(!(change<0.0f))return change;
    float rest=change;
    if(!shielded)return AuraDomeHit(obj,rest);
    __try {
        AcquireSRWLockExclusive(&lock);
        __try {
            if(Seen* const s=Find(obj))rest=vshield::Absorb(s->st,change,GameMs());
        } __finally { ReleaseSRWLockExclusive(&lock); }
    } __except(EXCEPTION_EXECUTE_HANDLER){rest=change;}
    return AuraDomeHit(obj,rest);   // what the vehicle's own shield left: the Tortuga's dome over it, if any
}

// The damage owner's count from another machine (game thread).
void Received(unsigned char* v,const void* block,std::size_t size) noexcept {
    vshield::Wire w;
    if(!installed || !netReady || !Cfg().enabled || !InSession() || !vshield::Decode(block,size,w))return;
    __try {
        if(!Readable(v,kNetFlags+2) || v[kDead] || !Replicated(v) || DamageOwner(v))return;
        AcquireSRWLockExclusive(&lock);
        __try {
            Seen* const s=Take(v);
            if(!s || s->spec!=w.spec)__leave;
            auto* const gate=gates.For({s->ref.obj,s->ref.ctrl,0},&Live);
            if(!gate || !gate->Admit(w.head,true,false,-1))__leave;
            const ULONGLONG now=GameMs();
            s->st=vshield::FromWire(w.shield,w.quietMs,now);
            s->stepAt=now;
        } __finally { ReleaseSRWLockExclusive(&lock); }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
}  // namespace

void VehicleShieldFrame(unsigned char* v) noexcept {
    if(!installed || !Cfg().enabled)return;
    __try {
        if(!Readable(v,kNetFlags+2) || v[kDead])return;
        vshield::Wire out;
        bool send=false,shieldedHere=false;
        const bool replicated=Replicated(v),owner=DamageOwner(v);
        AcquireSRWLockExclusive(&lock);
        __try {
            Seen* const s=Take(v);
            if(s && s->spec>=0) {
                shieldedHere=true;
                const vshield::Spec& spec=vshield::kSpecs[s->spec];
                const ULONGLONG now=GameMs();
                // Every copy runs the same comeback between the owner's counts (the HUD's bar moves smoothly); the
                // owner's count overrides it when it comes.
                vshield::Regen(s->st,spec,now,s->stepAt && now>s->stepAt ? now-s->stepAt : 0);
                s->stepAt=now;
                if(replicated && owner && netReady && vshield::SendDue(s->st.shield,s->sent,s->everSent,now,s->sentAt)) {
                    out.spec=s->spec;out.shield=s->st.shield;out.quietMs=vshield::QuietMs(s->st,now);
                    s->sentAt=now;s->sent=s->st.shield;s->everSent=true;
                    send=true;
                }
            }
        } __finally { ReleaseSRWLockExclusive(&lock); }
        if(!shieldedHere || !replicated || !netReady)return;
        object_net::ChainVehicle(v);   // this class hears its copies' counts
        if(send && object_net::Stamp(&out,sizeof(out)) && vshield::Valid(out))object_net::Send(v,&out,sizeof(out));
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

bool VehicleShieldOf(const void* v,float* now,float* full) noexcept {
    if(!installed || !shielded || !v)return false;
    bool ok=false;
    AcquireSRWLockShared(&lock);
    if(const Seen* const s=Find(v)) {
        if(now)*now=s->st.shield;
        if(full)*full=vshield::kSpecs[s->spec].shield;
        ok=true;
    }
    ReleaseSRWLockShared(&lock);
    return ok;
}

void ResetVehicleShield() noexcept {
    AcquireSRWLockExclusive(&lock);
    for(auto& s:seen)s=Seen{};
    for(auto& b:noShield)b={};
    gates.Reset();
    InterlockedExchange(&shielded,0);
    ReleaseSRWLockExclusive(&lock);
}

bool InstallVehicleShield() noexcept {
    __try {
        if(!Matches(kSite,kSiteBytes,sizeof(kSiteBytes))) {
            Log("HOOK vehicleShield: EDF.dll+0x%X is not the stock damage sum: no vehicle shields",kSite);
            return false;
        }
        for(const Sig& s:kSigs)
            if(!Matches(s.rva,s.bytes,sizeof(s.bytes))) {
                Log("HOOK vehicleShield: EDF.dll+0x%X is not the stock bytes: no vehicle shields",s.rva);
                return false;
            }
        unsigned char stub[sizeof(kStub)];
        std::memcpy(stub,kStub,sizeof(stub));
        const auto hit=reinterpret_cast<std::uintptr_t>(&ShieldHit);
        const auto back=reinterpret_cast<std::uintptr_t>(image+kBack);
        std::memcpy(stub+kStubHook,&hit,8);
        std::memcpy(stub+kStubBack,&back,8);
        if(!edf::RedirectToCode(image+kSite,kSiteBytes,sizeof(kSiteBytes),stub,sizeof(stub),edf::Branch::kJump)) {
            Log("HOOK vehicleShield: EDF.dll+0x%X could not be patched: no vehicle shields",kSite);
            return false;
        }
        installed=true;
        netReady=object_net::Install() && object_net::Register(vshield::kMagic,&Received);
        Log("HOOK vehicleShield at EDF.dll+0x%X: %d shielded bodies, online=%d (tag 15 'VSHD')",kSite,vshield::kSpecCount,netReady);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}  // namespace crew
