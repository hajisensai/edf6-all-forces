// The 506 body the plugin flies its own aircraft in (jet.cpp, subcarrier.cpp, playerjet.cpp).
//
// Which aircraft a 506 is comes from its SGO's mark in the speed gain k (veh+0x162C): the one table of the
// marks is here, so no two owners can claim the same one and no owner compares floats of its own.
// The 506's physics step (slot 57) and its message handler (slot 9) are hooked once, here: after the stock step
// the body goes to the step of the owner its mark names, which gives the velocity and spin to set; a message
// goes to the owner first (body506.h SubMessage / PlayerJetMessage).
// The tools every owner needs the same way (the body part, the attitude, the ground and ceiling, the bones, the
// game's step, the death) are here too (body506.h).
#include "body506.h"
#include "aircraft_class.h"
#include "airframe_shape.h"
#include "fixed_wing.h"
#include "layout.h"
#include "objref.h"
#include "step_fresh.h"
#include <intrin.h>
#include "ifc_model.h"
#include <atomic>
#include "memory.h"
#include "subcarrier.h"
#include "vecmath.h"
#include <cstring>
#include <cwchar>
#if defined(EDF6VehicleCrew_EXPORTS)
#include "scene.h"
#endif
#include "edf_layout.h"
#include "edf/step_objects.h"
#include "config.h"
#include "plugin_log.h"
#include "plugin_body.h"
#include "dreadnought.h"
#include "heli.h"
#include "jet.h"
#include "sazabi.h"

namespace crew {
namespace {
using vec::Cross;using vec::Dot;using vec::Len;
constexpr unsigned kHeli506=0x17DB238,kPhysics506=0x61B710,kCrash506=0x61B6E0;
constexpr std::size_t kSlotPhysics=57,kSlotCrash=61,kSlotMessage=9,kSpeedGain=0x162C,kBody=0x1650;
constexpr unsigned kSetLinearVelocity=0x11B18F0,kSetAngularVelocity=0x11B1760;
// The body's velocity as the solver left it (physics.cpp's probe reads the same): (body) -> m/s, (body, out) -> rad/s.
constexpr unsigned kGetLinearVelocity=0x11B1300,kGetAngularVelocity=0x11B1060;
const unsigned char kGetLinSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x48,0x8B,0xD9};
const unsigned char kGetAngSig[]={0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83,0xEC,0x40};
// The 506's message handler (docs/re/subcarrier-re.md §8.1): it takes the water message itself, the rest goes to the
// vehicle handler 0x62ECB0, which runs the death step 0x6329B0 for 0x1000000F (docs/re/player-jet-re.md §4).
constexpr unsigned kMessage506=0x652E70,kVehicleDie=0x6329B0;
// The heli's "body" part (jet.cpp FixBodyPart): 0x6EA4B0(parts, name) -> index or -1, kept at +0x1530.
constexpr unsigned kFindPart=0x6EA4B0;
constexpr std::size_t kParts=0x1320,kBodyPart=0x1530;
const wchar_t* const kFuselageBones[]={L"bomber501",L"bomber401",L"body"};
constexpr std::size_t kCeiling=0x20B2998,kCeilingY=0x3C;
constexpr float kUnderProbe=600.0f,kGroundProbe=3000.0f;

// The marks (testrange/gen.py JETS, tools/make_jets.py, tools/make_sub.py write them into the SGOs):
// jets 7001-7099 (jet.cpp kKinds and kCarrierMarks name each), the submarine carrier 7101, the player
// jets 7201-7299 (playerjet.cpp kKinds), the Sazabi 7401-7499 (sazabi.cpp), the Dreadnought 7601-7699 (dreadnought.cpp).
// No stock 506 has a speed gain this large.
struct MarkRange { float first,last; PluginBody body; };
constexpr MarkRange kMarks[]={
    {7001.0f,7099.0f,PluginBody::jet},
    {7101.0f,7101.0f,PluginBody::sub},
    {7201.0f,7299.0f,PluginBody::playerJet},
    {7401.0f,7499.0f,PluginBody::sazabi},
    {7601.0f,7699.0f,PluginBody::dreadnought},
};

using PhysicsFn=void(__fastcall*)(void*);
using CrashFn=void(__fastcall*)(void*,int,void*);
using MessageFn=bool(__fastcall*)(void*,std::uint32_t,void*);
using SetVecFn=void(*)(void*,const float*);
using GetVecFn=const float*(*)(void*);
using GetVecOutFn=const float*(*)(void*,float*);
using StepFn=bool(*)(unsigned char*,float*,float*) noexcept;
using OwnerMessageFn=bool(*)(unsigned char*,std::uint32_t,void*,MessageRestore*) noexcept;
using FindPartFn=std::int32_t(__fastcall*)(void*,const wchar_t*);
PhysicsFn nextPhysics=nullptr;
CrashFn nextCrash=nullptr;
MessageFn nextMessage=nullptr;
bool solverWriteOk=false,physicsOk=false,crashOk=false,messageOk=false,dieOk=false,bodyPartOk=false,solverReadOk=false;
bool baseMessageOk=false;
bool airframeOk=false;
// The death message's data: the vehicle handler's 0x1000000F case reads only the vehicle (0x6329B0(vehicle));
// zeros, not garbage, should anything read it.
alignas(16) unsigned char noData[0xA0]{};

const unsigned char kPhysicsSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xE8};   // push rbx; sub rsp,20h; mov rbx,rcx; call
// 0x61B6E0 (slot 61): mov [rsp+8],rbx; push rdi; sub rsp,20h; mov ebx,edx; mov rdi,rcx; call 0x650010 (crash step).
const unsigned char kCrashSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x8B,0xDA,0x48,0x8B,0xF9,0xE8};
// Both jump through the Havok world interface; only the slot differs (0xA8 linear, 0xB0 angular).
const unsigned char kSetLinSig[]={0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x4C,0x8B,0xC2,0x8B,0x91,0xF0,0x00,0x00,0x00,0x45,0x33,0xC9,0x4C,0x8B,0x50,0x58,0x49,0x8B,0x42,0x18,0x49,0x8D,0x4A,0x18,0x48,0xFF,0xA0,0xA8,0x00,0x00};
const unsigned char kSetAngSig[]={0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x4C,0x8B,0xC2,0x8B,0x91,0xF0,0x00,0x00,0x00,0x45,0x33,0xC9,0x4C,0x8B,0x50,0x58,0x49,0x8B,0x42,0x18,0x49,0x8D,0x4A,0x18,0x48,0xFF,0xA0,0xB0,0x00,0x00};
const unsigned char kMessageSig[]={0x48,0x89,0x5C,0x24,0x08,0x55,0x56,0x57};
const unsigned char kWaterCmpSig[]={0x81,0xFA,0x25,0x00,0x00,0x10};   // 0x652E8E cmp edx,10000025h: the rest to 0x62ECB0
// 0x6329B0: mov [rsp+8],rbx; push rdi; sub rsp,20h; imul rax,[rcx+618h],340h (the seat loop)
const unsigned char kDieSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x69,0x81,0x18,0x06,0x00,0x00,0x40,0x03,0x00,0x00};
const unsigned char kFindPartSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x6C,0x24,0x20,0x56,0x48,0x83,0xEC,0x50};

// 0x656E90's only shape creation call. rdi is vehicle+0x1580 (its movement
// object). Only heli_movement has been loaded here: ctor 0x64E501 zeros
// movement+0xAC (vehicle+0x162C), and 0x6574F0 writes only +0x90..+0xA8 before
// 0x64E9B6 calls 0x656E90. The mission_setup mark arrives AFTER construction.
// Consequently this hook must identify the generated shape by its unique tag,
// never by BodyMark / kSpeedGain. The ragdoll was already
// constructed by VehicleBase; its part records are the ones the crash step
// 0x650119 reads (+0x1398, stride 0xC0, body wrapper +0x50).
constexpr std::size_t kShapeCall=0x65713C,kMakeBox=0x11A63F0,kGetShape=0x11B15E0;
constexpr std::size_t kAddRef=0x978F20,kRelease=0x978FB0,kCompoundVtable=0x18A9860;
constexpr std::size_t kHelicopterBase=0x17DF790; // constructor 0x64E420, before 506's final vtable
constexpr std::uint64_t kAirframeMagic=0x4544463641495231ULL; // pylib/aircraft_collision.py
// The vehicle's SGO member that says its body is its ragdoll's compound (pylib/vcobjects.py AIRFRAME_MEMBER): the shape's
// userData tag above never survives the game's compact SHKT load (it read 0 at +0x28 in every vehicle, range
// 2026-10-21), so the SGO, which does, carries it. The SGO's root: vehicle +0x100 (a variant, ifc_model.h; edf41bike.cpp).
constexpr wchar_t kAirframeMember[]=L"edf6vc_airframe";
constexpr std::size_t kVehicleSgo=0x100;
const unsigned char kShapeCallCode[]={0xE8,0xAF,0xF2,0xB4,0x00};
const unsigned char kGetShapeCode[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x81,0x00,0x01,0x00,0x00};
using MakeBoxFn=bool(*)(void**,const float*);
using GetShapeFn=void*(*)(void*);
using RefFn=void(*)(void*);

// The first kAirframeSaid vehicles' reasons, logged: the compound had never been taken once in a 175k-line log
// (range 2026-10-21: the Dreadnought flew as its whole box, its deck 12 m over its hull).
constexpr int kAirframeSaid=12;
std::atomic<int> airframeSaid{0};
void AirframeWhy(const unsigned char* v,const char* why,long long a=0,long long b=0) noexcept {
    if(airframeSaid.fetch_add(1)<kAirframeSaid)Log("BODY506 airframe v=%p: no compound: %s (%llX, %llX)",v,why,a,b);
}

// Whether the vehicle's SGO carries kAirframeMember.
bool SgoSaysAirframe(const unsigned char* v) noexcept {
    if(!Readable(v,kVehicleSgo+0x18))return false;
    const unsigned char* root=v+kVehicleSgo;
    const std::uint16_t alt=ifcmodel::AlternativeOf(root);
    if(alt>=ifcmodel::kVariantAlternatives)return false;
    ifcmodel::Find found{kAirframeMember,-1};
    ifcmodel::Visitor(image,ifcmodel::kVariantFind,alt)(root,&found);
    return found.index>=0;
}

void* AirframeShape(unsigned char* v) noexcept {
    __try {
        if(!Readable(v,0x13B0))return nullptr;
        // Construction still has HelicopterBase's vtable: the derived 506
        // vtable is only assigned by 0x61B5B2 AFTER this constructor returns.
        // BodyOf/BodyMark intentionally reject that intermediate identity.
        const auto vt=At<const unsigned char*>(v,0);
        if(vt!=image+kHelicopterBase && vt!=image+kHeli506 && !aircraft::OwnTable(vt)){AirframeWhy(v,"vtable",vt-image);return nullptr;}
        // The airframe is the ragdoll's one compound (pylib/aircraft_collision.py: its other parts' stand-ins are
        // convex). Not by a fuselage bone's name (FixBodyPart506's): a model without the 506's bones binds every part to
        // its root, and the name found a stand-in (range 2026-10-21: the Dreadnought flew as a 1 cm box, through the
        // ground). The SGO member (or the userData tag) guards old packs / Primer creatures: never substitute an
        // unconverted stock helicopter ragdoll for the box.
        const auto count=At<std::size_t>(v,0x13A8); // parts+0x88, 0x6E82F3
        const auto base=At<unsigned char*>(v,0x1398);
        if(count>64 || !base || !Readable(base,count*0xC0)){AirframeWhy(v,"parts",static_cast<long long>(count),reinterpret_cast<long long>(base));return nullptr;}
        for(std::size_t part=0;part<count;++part) {
            void* proxy=At<void*>(base+part*0xC0,0x50);
            if(!proxy)continue;
            auto* shape=static_cast<unsigned char*>(reinterpret_cast<GetShapeFn>(image+kGetShape)(proxy));
            // hknpShape native header: ctor 0xD89410 / copy 0xD89340: type
            // +0x18, convexRadius +0x20, userData +0x28 (compact SHKT: +12).
            if(!Readable(shape,0x30) || At<const unsigned char*>(shape,0)!=image+kCompoundVtable)continue;
            if(At<std::uint64_t>(shape,0x28)!=kAirframeMagic && !SgoSaysAirframe(v)) {
                if(airframeSaid.load()<kAirframeSaid && Readable(shape,0x100)) {   // where its tag is, if anywhere
                    for(std::size_t at=0;at+8<=0x100;at+=4)
                        if(At<std::uint64_t>(shape,at)==kAirframeMagic)Log("BODY506 airframe v=%p: the tag at shape+0x%zX",v,at);
                    const auto* q=reinterpret_cast<const std::uint32_t*>(shape);
                    Log("BODY506 airframe shape %p: %08X %08X %08X %08X %08X %08X %08X %08X | %08X %08X %08X %08X %08X %08X %08X %08X",shape,
                        q[0],q[1],q[2],q[3],q[4],q[5],q[6],q[7],q[8],q[9],q[10],q[11],q[12],q[13],q[14],q[15]);
                }
                AirframeWhy(v,"compound untagged (no SGO member, userData)",static_cast<long long>(part),
                            static_cast<long long>(At<std::uint64_t>(shape,0x28)));
                return nullptr;
            }
            return shape;
        }
        AirframeWhy(v,"no compound part");
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return nullptr;
}

bool __fastcall MakeAirframe(void** out,const float* extents,unsigned char* v) {
    if(void* shape=AirframeShape(v)) {
        // Match MakeBox's ownership contract: out owns one reference. The stock
        // body creator separately retains it in both cinfo shape references.
        void* const coarse=airframe::CoarseFor(shape);
        if(!coarse)reinterpret_cast<RefFn>(image+kAddRef)(shape);
        void* old=*out;*out=coarse?coarse:shape;
        if(old)reinterpret_cast<RefFn>(image+kRelease)(old);
        Log("BODY506 airframe compound: vehicle=%p mark=%.0f shape=%p coarse=%p",v,At<float>(v,kSpeedGain),shape,coarse);
        return true;
    }
    // One diagnostic per legacy/unsupported aircraft (not stock helicopters).
    const float mark=At<float>(v,kSpeedGain);
    if((mark>=7001.0f && mark<=7099.0f) || (mark>=7201.0f && mark<=7299.0f))
        Log("BODY506 airframe fallback: vehicle=%p mark=%.0f (no tagged compound; stock box retained)",v,mark);
    return reinterpret_cast<MakeBoxFn>(image+kMakeBox)(out,extents);
}

bool InstallAirframeShape() noexcept {
    if(!airframe::Install())Log("BODY506 coarse unavailable: using full airframes");
    if(!bodyPartOk || !Matches(kShapeCall,kShapeCallCode,sizeof(kShapeCallCode)) ||
       !Matches(kGetShape,kGetShapeCode,sizeof(kGetShapeCode)))return false;
    // Called with rcx=shape handle, rdx=box extents. Tail-jump preserves the
    // caller's shadow space and return address; rdi is a preserved register.
    unsigned char stub[]={0x4C,0x8D,0x87,0x80,0xEA,0xFF,0xFF, // lea r8,[rdi-1580h]
                          0xFF,0x25,0,0,0,0,0,0,0,0,0,0,0,0};
    const auto target=reinterpret_cast<std::uintptr_t>(&MakeAirframe);
    std::memcpy(stub+13,&target,8);
    void* page=AllocateNearCode(image+kShapeCall,stub,sizeof(stub));
    if(!page)return false;
    const auto rel=static_cast<std::int32_t>(static_cast<unsigned char*>(page)-(image+kShapeCall+5));
    unsigned char call[]={0xE8,0,0,0,0};std::memcpy(call+1,&rel,4);
    if(edf::PatchCode(image+kShapeCall,kShapeCallCode,call,sizeof(call)))return true;
    VirtualFree(page,0,MEM_RELEASE);return false;
}

// A jet is the player's while they fly it (or it comes down for them, playerjet.cpp): its step first, which says no
// for every jet it does not fly. Dead bodies are handled by CrashHook (slot 61) using the active ragdoll body.
bool JetOrPlayerStep(unsigned char* v,float* lin,float* ang) noexcept {
    if(v[kDead])return false;
    return JetHeldStep(v,lin,ang) || PlayerJetBodyStep(v,lin,ang) || JetBodyStep(v,lin,ang);
}

StepFn StepOf(PluginBody body) noexcept {
    switch(body) {
        case PluginBody::jet: return &JetOrPlayerStep;
        case PluginBody::sub: return &SubBodyStep;
        case PluginBody::playerJet: return &PlayerJetBodyStep;
        case PluginBody::sazabi: return &SazabiBodyStep;
        case PluginBody::dreadnought: return &DreadnoughtBodyStep;
        default: return nullptr;
    }
}
// Enemy creature damage and a player-flown jet's water handling share the 506 body.
bool JetOrPlayerMessage(unsigned char* v,std::uint32_t msg,void* data,MessageRestore* restore) noexcept {
    return PrimerMessage(v,msg,data,restore) || PlayerJetMessage(v,msg,data,restore);
}

OwnerMessageFn MessageOwner(PluginBody body) noexcept {
    switch(body) {
        case PluginBody::sub: return &SubMessage;
        case PluginBody::playerJet: return &PlayerJetMessage;
        case PluginBody::sazabi: return &SazabiMessage;
        case PluginBody::dreadnought: return &DreadnoughtMessage;
        case PluginBody::jet: return &JetOrPlayerMessage;
        default: return nullptr;
    }
}

// The step's `lin` / `ang` come in as the solver left the body (read before the stock step writes its own): a step
// that keeps some of it (a player jet on the ground: pjet_handling.h GroundContact) has it; the others write it whole.
void ReadBodyPtr(void* body,float* lin,float* ang) noexcept {
    if(!body)return;
    const float* const l=reinterpret_cast<GetVecFn>(image+kGetLinearVelocity)(body);
    alignas(16) float a[4]{};
    const float* const w=reinterpret_cast<GetVecOutFn>(image+kGetAngularVelocity)(body,a);
    for(int i=0;i<3;++i){lin[i]=l ? l[i] : 0.0f;ang[i]=w ? w[i] : 0.0f;}
}
void ReadBody(const unsigned char* v,float* lin,float* ang) noexcept {
    ReadBodyPtr(At<void*>(v,kBody),lin,ang);
}

// Vehicle506_Helicopter::slot 61 (0x61B6E0 -> 0x650010): once killed, 0x652700 leaves the flight state machine and
// stops calling slot 57, while 0x650010(0) removes +0x1650 via 0x11B1710 and switches the wreck onto the ragdoll part
// at +0x1530. Running Primer corpse physics and bone posing on step == 1 operates on the real crash body right before
// slot 45 (0x652700 -> 0x62E7D0 -> 0x1100B90) rebuilds bone worlds for the same frame.
void* CrashBody(const unsigned char* v) noexcept {
    if(!Readable(v,0x1534))return nullptr;
    const auto part=At<std::int32_t>(v,kBodyPart);
    const auto count=At<std::size_t>(v,0x13A8);
    const auto base=At<unsigned char*>(v,0x1398);
    if(part<0 || static_cast<std::size_t>(part)>=count || count>64 || !base || !Readable(base,count*0xC0))return nullptr;
    return At<void*>(base+static_cast<std::size_t>(part)*0xC0,0x50);
}
void __fastcall CrashHook(void* vehicle,int step,void* dt) {
    if(step==1) {
        __try {
            auto* v=static_cast<unsigned char*>(vehicle);
            if(v && v[kDead] && BodyOf(v)==PluginBody::jet) {
                void* const body=CrashBody(v);
                alignas(16) float lin[4]{},ang[4]{};
                if(solverReadOk && body)ReadBodyPtr(body,lin,ang);
                if(JetBodyStep(v,lin,ang) && body && physicsOk) {
                    reinterpret_cast<SetVecFn>(image+kSetLinearVelocity)(body,lin);
                    reinterpret_cast<SetVecFn>(image+kSetAngularVelocity)(body,ang);
                }
            }
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            static ULONGLONG at=0;
            const ULONGLONG now=GetTickCount64();
            if(now-at>5000){at=now;Log("BODY506 crash: fault in corpse step (vehicle %p)",vehicle);}
        }
    }
    nextCrash(vehicle,step,dt);
}

#if defined(EDF6VehicleCrew_EXPORTS) || defined(EDF6_TEST_AIRCRAFT_CLASS)
// Stock slot 57 is rotor dynamics followed by three holder triggers. A live
// fixed wing owns the dynamics; keep the game's holder/seat/network pipeline.
#if defined(EDF6VehicleCrew_EXPORTS)
bool wingDispatch=false;
#endif
void WingWeapons(unsigned char* v) noexcept {
    auto* holders=At<unsigned char*>(v,0x638);
    const auto count=At<std::uint64_t>(v,0x648);
    if(!holders || count>256)return;
    const auto pull=reinterpret_cast<void(__fastcall*)(void*)>(image+0x62C000);
    if(v[0x2020] && count>=2){pull(holders);pull(holders+0x48);}
    if(v[0x2021] && count>=3)pull(holders+0x90);
}
#endif
void __fastcall PhysicsHook(void* vehicle) {
    alignas(16) float lin[4]{},ang[4]{};
    __try {
        const auto v=static_cast<const unsigned char*>(vehicle);
        if(solverReadOk && StepOf(BodyOf(v)))ReadBody(v,lin,ang);
    } __except(EXCEPTION_EXECUTE_HANDLER) {std::memset(lin,0,sizeof(lin));std::memset(ang,0,sizeof(ang));}
#if defined(EDF6VehicleCrew_EXPORTS)
    bool wing=false;
    __try {
        auto* v=static_cast<unsigned char*>(vehicle);
        wing=wingDispatch && fixedwing::Ready() && Cfg().enabled && !v[kDead] && fixedwing::Wing(v);
    } __except(EXCEPTION_EXECUTE_HANDLER){wing=false;}
    if(!wing)nextPhysics(vehicle);
#else
    nextPhysics(vehicle);
#endif
    __try {
        auto v=static_cast<unsigned char*>(vehicle);
        // Every plugin body has its body part, however it came into the world: a jet a mission script placed (the
        // test range's NPC and enemy jets, src/jet.cpp CrewPlaced) never went through the spawn's fix, and shot down
        // its 506 crash state (0x650010, state 1) read part -1: EDF+0x650137, 2026-10-04 (FixBodyPart506).
        if(At<std::int32_t>(v,kBodyPart)==-1 && BodyOf(v)!=PluginBody::none)FixBodyPart506(v,"BODY506");
        const StepFn step=StepOf(BodyOf(v));
        if(!step)return;
        if(!step(v,lin,ang)) {
#if defined(EDF6VehicleCrew_EXPORTS)
            if(wing)nextPhysics(vehicle); // not under flight control (parked, etc.)
#endif
            return;
        }
        const auto body=At<void*>(v,kBody);
        if(!body)return;
        reinterpret_cast<SetVecFn>(image+kSetLinearVelocity)(body,lin);
        reinterpret_cast<SetVecFn>(image+kSetAngularVelocity)(body,ang);
#if defined(EDF6VehicleCrew_EXPORTS)
        if(wing)WingWeapons(v);
#endif
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        static ULONGLONG at=0;
        const ULONGLONG now=GetTickCount64();
        if(now-at>5000){at=now;Log("BODY506 physics: fault in a body's step (vehicle %p)",vehicle);}
    }
}

// The owner's say on a message (see body506.h): true to take it whole. A fault in the owner leaves the message as
// it came.
bool Dispatch(void* obj,std::uint32_t msg,void* data,MessageRestore* restore) noexcept {
    __try {
        auto v=static_cast<unsigned char*>(obj);
        const OwnerMessageFn owner=MessageOwner(BodyOf(v));
        return owner && owner(v,msg,data,restore);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        restore->at=nullptr;
        static ULONGLONG at=0;
        const ULONGLONG now=GetTickCount64();
        if(now-at>5000){at=now;Log("BODY506 message %08X: fault in a body's handler (vehicle %p)",msg,obj);}
        return false;
    }
}

// Both SpiderStringBase and SpiderStringBullet03 deliver damage through
// slot 9 synchronously. The two return PCs distinguish silk from ordinary hits.
struct Web { WeakRef craft; stepfresh::Step until=0; };
Web webs[32];
SRWLOCK webLock=SRWLOCK_INIT;
void WebHit(void* obj,std::uint32_t msg,const void* caller) noexcept {
    if(msg!=kMsgDamage || (caller!=image+0x27D675 && caller!=image+0x285F0A) ||
       !Cfg().spiderHeliWeb || BodyOf(obj)!=PluginBody::none)return;
    const auto now=stepfresh::Now();
    AcquireSRWLockExclusive(&webLock);
    Web* best=webs;
    for(auto& w:webs) {
        if(w.craft.Is(obj)){best=&w;break;}
        if(w.until<best->until)best=&w;
    }
    best->craft=ObjRef::Of(obj);
    best->until=now+90;
    ReleaseSRWLockExclusive(&webLock);
}
bool __fastcall HeliMessage(void* obj,std::uint32_t msg,void* data) {
    WebHit(obj,msg,_ReturnAddress());
    return reinterpret_cast<MessageFn>(image+kMessage506)(obj,msg,data);
}
bool __fastcall MessageHook(void* obj,std::uint32_t msg,void* data) {
    WebHit(obj,msg,_ReturnAddress());
    MessageRestore restore{nullptr,0.0f};
    if(Dispatch(obj,msg,data,&restore))return true;
    const bool handled=nextMessage(obj,msg,data);
    if(restore.at) {
        __try { *restore.at=restore.was; } __except(EXCEPTION_EXECUTE_HANDLER){}
    }
    return handled;
}

bool InstallMessages() noexcept {
    if(!baseMessageOk) {
        Log("BODY506 message handler: unexpected EDF.dll code: no water / damage handling, no death message");
        return false;
    }
    const unsigned char deliver[]={0xFF,0x50,0x48};
    if(Matches(0x27D672,deliver,sizeof(deliver)) && Matches(0x285F07,deliver,sizeof(deliver))) {
        const unsigned tables[]={kVt409,kVt410,kVtHeliBase};
        for(unsigned table:tables) {
            auto** message=reinterpret_cast<void**>(image+table)+kSlotMessage;
            if(*message!=image+kMessage506 || !PatchVtableSlot(message,image+kMessage506,reinterpret_cast<void*>(&HeliMessage)))
                Log("HELI WEB unrecognised message handler for %X",table);
        }
    }
    const auto slot=reinterpret_cast<void**>(image+kHeli506)+kSlotMessage;
    void* const current=*slot;
    if(current!=image+kMessage506)Log("BODY506 messages: slot 9 is %p, not EDF+%X: chained onto it",current,kMessage506);
    nextMessage=reinterpret_cast<MessageFn>(current);
    return PatchVtableSlot(slot,current,reinterpret_cast<void*>(&MessageHook));
}
}  // namespace

bool HelicopterWebbed(const void* vehicle) noexcept {
    if(!Cfg().spiderHeliWeb)return false;
    bool held=false;
    const auto now=stepfresh::Now();
    AcquireSRWLockShared(&webLock);
    for(const auto& w:webs)if(w.until>now && w.craft.Is(vehicle)){held=true;break;}
    ReleaseSRWLockShared(&webLock);
    return held;
}
void ClearHelicopterWebs() noexcept {
    AcquireSRWLockExclusive(&webLock);
    for(auto& w:webs){w.craft.Reset();w.until=0;}
    ReleaseSRWLockExclusive(&webLock);
}

namespace {
struct BodyInfo { float mark; bool dedicated; };
BodyInfo IdentifyBody(const void* v) noexcept {
    const bool live=stepobj::Trusted(v);
    if(!live && !Readable(v,sizeof(void*)))return {};
    const void* table=At<const void*>(v,0);
    const bool dedicated=aircraft::OwnTable(table);
    if(!dedicated && table!=image+kHeli506)return {};
    if(!live && !Readable(v,kSpeedGain+sizeof(float)))return {};
    const float mark=At<float>(v,kSpeedGain);
    // A bad model selection on an independent airframe must never reclassify
    // the object as a submarine, drone or other plugin vehicle.
    return {dedicated && !aircraft::PlayerMark(mark) ? 0.0f : mark,dedicated};
}
}

float BodyMark(const void* vehicle) noexcept {return IdentifyBody(vehicle).mark;}
bool Heli506Vtable(const void* vtable) noexcept { return vtable==image+kHeli506; }
PluginBody BodyOf(const void* vehicle) noexcept {
    const auto info=IdentifyBody(vehicle);
    return info.dedicated ? PluginBody::playerJet : BodyFromMark(info.mark);
}

#if defined(EDF6VehicleCrew_EXPORTS) || defined(EDF6_TEST_AIRCRAFT_CLASS)
bool aircraft::FlightReady() noexcept {
    return Installed() && solverWriteOk && bodyPartOk && baseMessageOk && dieOk;
}
bool aircraft::Dedicated(const void* vehicle) noexcept {
    const auto info=IdentifyBody(vehicle);
    return info.dedicated || PlayerMark(info.mark);
}
void __fastcall aircraft::Physics(void* vehicle) noexcept {
    // An undriven, remote or destroyed airframe stays with gravity, ground
    // contacts and its owner. It must never fall back to the rotor step.
    __try {
        auto* v=static_cast<unsigned char*>(vehicle);
        if(At<std::int32_t>(v,kBodyPart)==-1)FixBodyPart506(v,"FIXEDWING");
        if(v[kDead] || !At<void*>(v,kBody))return;
        if(FlightReady()) {
            alignas(16) float lin[4]{},ang[4]{};
            if(solverReadOk)ReadBody(v,lin,ang); // otherwise use the existing ground-contact fallback
            if(PlayerJetBodyStep(v,lin,ang)) {
                const auto body=At<void*>(v,kBody);
                if(!body || v[kDead])return;
                reinterpret_cast<SetVecFn>(image+kSetLinearVelocity)(body,lin);
                reinterpret_cast<SetVecFn>(image+kSetAngularVelocity)(body,ang);
                static std::atomic<bool> first{true};
                if(Cfg().debug && first.exchange(false))
                    Log("FIXEDWING own dynamics mark=%.0f object=%p",BodyMark(v),v);
            }
        }
        WingWeapons(v);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        static std::atomic<bool> warned{false};
        if(!warned.exchange(true))Log("FIXEDWING physics fault on %p",vehicle);
    }
}

bool __fastcall aircraft::Message(void* vehicle,std::uint32_t msg,void* data) noexcept {
    MessageRestore restore{};
    __try {
        if(PlayerJetMessage(static_cast<unsigned char*>(vehicle),msg,data,&restore))return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){restore.at=nullptr;}
    const bool handled=reinterpret_cast<MessageFn>(image+kMessage506)(vehicle,msg,data);
    if(restore.at) {
        __try {*restore.at=restore.was;} __except(EXCEPTION_EXECUTE_HANDLER){}
    }
    return handled;
}
#endif

PluginBody BodyFromMark(float k) noexcept {
    for(const auto& m:kMarks)if(k>=m.first && k<=m.last)return m.body;
    return PluginBody::none;
}

bool Body506Ok() noexcept { return physicsOk; }
bool Body506ReadsSolver() noexcept { return solverWriteOk && solverReadOk; }
bool Body506MessageOk() noexcept { return messageOk; }
bool Die506Ok() noexcept { return messageOk && dieOk; }
bool BodyPartOk() noexcept { return bodyPartOk; }

#if defined(EDF6VehicleCrew_EXPORTS)
namespace {
struct ClearEntry { float p[3]; float clear; };
struct ClearCache {
    std::uint64_t period=0;
    SceneStep step{};
    unsigned count=0,next=0;
    ClearEntry entries[16]{};
} clearCache{};
}  // namespace
#endif

float GroundClearance(const float* p) noexcept {
#if defined(EDF6VehicleCrew_EXPORTS)
    // Reuse identical per-step queries (e.g. JetFrame + Avoid + Flight on the same aircraft position).
    const std::uint64_t period=stepobj::Period();
    const SceneStep step=period ? SceneStepNow() : SceneStep{};
    const bool cacheable=period!=0 && step.scene!=nullptr;
    if(cacheable) {
        if(clearCache.period!=period || clearCache.step.scene!=step.scene ||
           clearCache.step.count!=step.count || clearCache.step.mission!=step.mission) {
            clearCache.period=period;clearCache.step=step;clearCache.count=0;clearCache.next=0;
        } else {
            for(unsigned i=0;i<clearCache.count;++i)
                if(std::memcmp(clearCache.entries[i].p,p,12)==0)return clearCache.entries[i].clear;
        }
    }
#endif
    // Down to kGroundProbe: a body over a deep valley still sees its floor, so kNoGround means none at all.
    // Under the ground a ray down sees nothing: one from kUnderProbe over it finds the surface then.
    const float down[3]={p[0],p[1]-kGroundProbe,p[2]};
    float hit[3];
    float res=kNoGround;
    if(MapRay(p,down,hit)>=0.0f)res=p[1]-hit[1];
    else {
        const float top[3]={p[0],p[1]+kUnderProbe,p[2]};
        if(MapRay(top,p,hit)>=0.0f)res=p[1]-hit[1];
    }
#if defined(EDF6VehicleCrew_EXPORTS)
    if(cacheable) {
        ClearEntry& dst=clearCache.entries[clearCache.next];
        std::memcpy(dst.p,p,12);dst.clear=res;
        clearCache.next=(clearCache.next+1u)&15u;
        if(clearCache.count<16u)++clearCache.count;
    }
#endif
    return res;
}

// No ceiling (the user, 2026-10-05: "who put in this 300 m limit? just delete the stock function that holds the
// height down"). The heli input (slot 55, 0x6543A0) sets every helicopter-class body over the map's ceiling
// (*(*(image+0x20B2998)+0x3C), 300 m on this map) back down to it every frame: at 0x654463 it compares the body's
// height with the ceiling and `jbe` (0x65446C) skips the clamp only when under it. That jump made unconditional
// (EB), the clamp never runs: the player's jets, the stock and called helis climb as high as they like. The map's
// X/Z area clamp right after it is left as it is (the plugin's jets widen it themselves: jet.cpp kAreaInset).
// CeilingY() still reads the value: the NPC jets keep under it on their own (jet_flight.cpp Guard).
constexpr unsigned kCeilingClamp=0x654463;
const unsigned char kCeilingClampCode[]={0xF3,0x0F,0x10,0x44,0x24,0x24,0x0F,0x2F,0xC6,0x76,0x0A,0xF3,0x0F,0x11,0x74,0x24,0x24,
                                         0xB3,0x01,0xEB,0xEB};
constexpr std::size_t kCeilingJump=9;   // the jbe's opcode within it
bool ceilingOff=false;

float CeilingY() noexcept {
    const auto p=At<const unsigned char*>(image,kCeiling);
    if(!p || !Readable(p+kCeilingY,4))return 1e9f;
    const float y=At<float>(p,kCeilingY);
    return std::isfinite(y) ? y : 1e9f;
}

float GameStep(ULONGLONG since) noexcept {
    constexpr float kFrame=1.0f/60.0f;
    if(!since)return kFrame;
    const float s=static_cast<float>(since)*0.001f;
    return s<kFrame ? (s>0.001f ? s : 0.001f) : kFrame;
}

bool FixBodyPart506(unsigned char* v,const char* tag) noexcept {
    if(At<std::int32_t>(v,kBodyPart)!=-1)return true;
    if(!bodyPartOk){Log("%s v=%p has no body part and the lookup is off (going down it would crash)",tag,v);return false;}
    for(const auto name:kFuselageBones) {
        const auto i=reinterpret_cast<FindPartFn>(image+kFindPart)(v+kParts,name);
        if(i<0)continue;
        Put<std::int32_t>(v,kBodyPart,i);
        if(Cfg().debug)Log("%s v=%p body part: %ls (%d)",tag,v,name,i);
        return true;
    }
    // None of its bones is a fuselage: its root (bone 0), which every model has, so its crash state reads a bone, not
    // part -1 (EDF+0x650137).
    Put<std::int32_t>(v,kBodyPart,0);
    Log("%s v=%p has no fuselage bone: body part 0 (its root)",tag,v);
    return true;
}

void BodyAttitude(const unsigned char* v,const float* nose,const float* up,float gain,float maxRate,float* omega) noexcept {
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const float* r=m;const float* u=m+4;const float* f=m+8;
    float rx[3];Cross(u,f,rx);
    const float hand=Dot(rx,r)>=0.0f ? 1.0f : -1.0f;   // right = hand * up x forward
    float right[3];Cross(up,nose,right);
    for(int i=0;i<3;++i)right[i]*=hand;
    float w[3]={0,0,0},c[3];
    Cross(r,right,c);for(int i=0;i<3;++i)w[i]+=c[i];
    Cross(u,up,c);for(int i=0;i<3;++i)w[i]+=c[i];
    Cross(f,nose,c);for(int i=0;i<3;++i)w[i]+=c[i];
    for(int i=0;i<3;++i)w[i]*=0.5f*gain;
    const float l=Len(w);
    if(l>maxRate)for(int i=0;i<3;++i)w[i]*=maxRate/l;
    std::memcpy(omega,w,12);
}

unsigned char* BoneRecord506(const unsigned char* inst,const wchar_t* name) noexcept {
    if(!Readable(inst,kInstBoneCount+4))return nullptr;
    const auto count=At<std::int32_t>(inst,kInstBoneCount);
    const auto bones=At<unsigned char*>(inst,kInstBones506);
    if(count<=0 || count>256 || !Readable(bones,static_cast<std::size_t>(count)*kBoneStride))return nullptr;
    // Bone strings share pages. Keep a validated page only for this walk,
    // never a record or name across a model swap. Check split names in full.
    std::uintptr_t known=0;
    for(std::int32_t i=0;i<count;++i) {
        unsigned char* rec=bones+static_cast<std::size_t>(i)*kBoneStride;
        const auto n=At<const wchar_t*>(rec,0);
        if(!n)continue;
        const auto at=reinterpret_cast<std::uintptr_t>(n);
        const auto page=at>>12;
        if(!known || page!=known || (at&4095u)>4096u-32u) {
            if(!Readable(n,32))continue;
            known=page;
        }
        if(*n==*name && std::wcsncmp(n,name,16)==0)return rec;
    }
    return nullptr;
}

bool BoneBind506(const unsigned char* inst,const unsigned char* record,float* bind) noexcept {
    const auto* skeleton=At<const unsigned char*>(inst,0);
    if(!Readable(skeleton,0x6C) || !Readable(record,0x10))return false;
    const auto* definitions=At<const unsigned char*>(skeleton,0x58);
    const int index=At<std::int32_t>(record,0x0C),last=At<std::int32_t>(skeleton,0x68);
    if(index<0 || index>last || last>255 || !definitions)return false;
    const auto* local=definitions+static_cast<std::size_t>(index)*0xD0+0x20;
    if(!Readable(local,64))return false;
    std::memcpy(bind,local,64);
    for(int i=0;i<16;++i)if(!std::isfinite(bind[i]))return false;
    return true;
}

void HingePose(const float* bind,float angle,float* out) noexcept {
    const float co=std::cos(angle),si=std::sin(angle);
    for(int x=0;x<4;++x) {
        out[x]=bind[x];
        out[4+x]=co*bind[4+x]+si*bind[8+x];
        out[8+x]=-si*bind[4+x]+co*bind[8+x];
        out[12+x]=bind[12+x];
    }
}

bool Die506(unsigned char* v) noexcept {
    if(!dieOk)return false;
    const auto slots=At<MessageFn*>(v,0);
    if(!messageOk && !aircraft::OwnTable(slots))return false;
    slots[kSlotMessage](v,kMsgDie,noData);
    return true;
}

bool InstallBody506() noexcept {
    __try {
        solverWriteOk=Matches(kSetLinearVelocity,kSetLinSig,sizeof(kSetLinSig)) &&
                      Matches(kSetAngularVelocity,kSetAngSig,sizeof(kSetAngSig));
        solverReadOk=Matches(kGetLinearVelocity,kGetLinSig,sizeof(kGetLinSig)) && Matches(kGetAngularVelocity,kGetAngSig,sizeof(kGetAngSig));
        if(!solverReadOk)Log("BODY506 velocity getters: unexpected EDF.dll code: a player jet on the ground is driven whole, not on its contacts");
        baseMessageOk=Matches(kMessage506,kMessageSig,sizeof(kMessageSig)) &&
                      Matches(0x652E8E,kWaterCmpSig,sizeof(kWaterCmpSig));
        dieOk=baseMessageOk && Matches(kVehicleDie,kDieSig,sizeof(kDieSig));
        bodyPartOk=Matches(kFindPart,kFindPartSig,sizeof(kFindPartSig));
        airframeOk=InstallAirframeShape();
        unsigned char noClamp[sizeof(kCeilingClampCode)];
        std::memcpy(noClamp,kCeilingClampCode,sizeof(noClamp));
        noClamp[kCeilingJump]=0xEB;
        ceilingOff=edf::PatchCode(image+kCeilingClamp,kCeilingClampCode,noClamp,sizeof(noClamp));
        // The checks above belong to the shared air body, including the
        // independent factory. Only legacy bodies need the rotor slot.
        if(!solverWriteOk || !Matches(kPhysics506,kPhysicsSig,sizeof(kPhysicsSig))) {
            Log("BODY506 rotor profile mismatch: legacy physics off, dedicated flight=%d",aircraft::FlightReady());
            return false;
        }
        const auto slot=reinterpret_cast<void**>(image+kHeli506)+kSlotPhysics;
        void* const current=*slot;
        if(current!=image+kPhysics506)Log("BODY506 physics: chaining onto %p (another plugin)",current);
        nextPhysics=reinterpret_cast<PhysicsFn>(current);
#if defined(EDF6VehicleCrew_EXPORTS)
        constexpr unsigned char dispatch[]={0xE8,0x82,0x62,0x03,0,0x80,0xBB,0x20,0x20,0,0,0};
        wingDispatch=current==image+kPhysics506 && Matches(kPhysics506+9,dispatch,sizeof dispatch);
        Log("HOOK fixed wing own flight=%d",wingDispatch ? 1 : 0);
#endif
        physicsOk=PatchVtableSlot(slot,current,reinterpret_cast<void*>(&PhysicsHook));
        if(physicsOk && Matches(kCrash506,kCrashSig,sizeof(kCrashSig))) {
            const auto crashSlot=reinterpret_cast<void**>(image+kHeli506)+kSlotCrash;
            void* const crashCurrent=*crashSlot;
            if(crashCurrent!=image+kCrash506)Log("BODY506 crash: slot 61 is %p, not EDF+%X: chained onto it",crashCurrent,kCrash506);
            nextCrash=reinterpret_cast<CrashFn>(crashCurrent);
            crashOk=PatchVtableSlot(crashSlot,crashCurrent,reinterpret_cast<void*>(&CrashHook));
        }
        messageOk=physicsOk && InstallMessages();
        Log("HOOK body506 physics=%d crash=%d messages=%d die=%d bodyPart=%d ceilingOff=%d airframe=%d",physicsOk,crashOk,messageOk,dieOk,bodyPartOk,ceilingOff,airframeOk);
        return physicsOk;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
}  // namespace crew
