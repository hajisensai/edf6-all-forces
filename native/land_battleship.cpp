// The moving fortress normally assigns all live batteries to team 1 on update.
// Only our marked support ship owns allied batteries. Keep EDF's registration
// decision intact so that parts are not counted as separate mission units.
#pragma warning(push)
#pragma warning(disable:4201)
#include "PluginAPI.h"
#pragma warning(pop)
#include "edf/host.h"
#include "edf/layout.h"
#include "edf/memory.h"
#include "../src/map_floor.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace {
unsigned char* image=nullptr;
constexpr std::size_t kPartAssignment=0x4C75FB;
constexpr std::size_t kSetTeam=0x54EE70;
constexpr std::size_t kPartOwner=0x5C8;
constexpr std::size_t kMovingFortress=0x17C6900;
constexpr std::size_t kFindKey=0x528A0;
constexpr int kFriendly=2;
using SetTeamFn=bool(__fastcall*)(void*,int,bool);
using KeyFn=const void*(__fastcall*)(void*,const wchar_t*);

bool LandShip(unsigned char* owner) noexcept {
    return owner && edf::At<void*>(owner,0)==image+kMovingFortress &&
        reinterpret_cast<KeyFn>(image+kFindKey)(owner+0xA0,L"edf6vc_land_battleship");
}

bool __fastcall AssignBattery(unsigned char* part,int team,bool registered) {
    // EDF has a strong reference to this part and is updating its parent here.
    auto* parent=edf::At<unsigned char*>(part,kPartOwner);
    if(LandShip(parent) && edf::At<int>(parent,edf::kTeam)==kFriendly) {
        team=kFriendly;
    }
    return reinterpret_cast<SetTeamFn>(image+kSetTeam)(part,team,registered);
}

// The same map-layer collector and body flags as MapFixedRay in heli.cpp.
// The fortress itself is keyframed. A hit on it must never raise the next pose.
constexpr std::size_t kPhysics=0x20B2958,kCast=0x11A7EE0,kReset=0xFDF00,kCollector=0x179CBE8;
constexpr std::size_t kAdvanceCall=0x4C6CD9,kAdvance=0x116DFB0,kController=0x910;
struct alignas(16) Ray {
    float from[4],to[4];
    std::uint32_t layer,unused;
    std::uint64_t pad;
};

bool Ground(unsigned char* physics,const unsigned char* world,float x,float y,float z,float& height) noexcept {
    const float top[]={x,y+24.f,z},bottom[]={x,y-60.f,z};
    const auto cast=[&](const float* from,const float* to,float* hit,std::uint32_t* id) {
        const Ray ray{{x,from[1],z,1.f},{x,to[1],z,1.f},0x16,0,0};
        alignas(16) unsigned char result[0xA0]{};
        edf::Put(result,0,image+kCollector);
        reinterpret_cast<void(*)(void*)>(image+kReset)(result);
        reinterpret_cast<void(*)(void*,void*,const Ray*)>(image+kCast)(physics+0x10,result,&ray);
        if(!edf::At<int>(result,0x0C))return -1.f;
        std::memcpy(hit,result+0x30,12);
        *id=edf::At<std::uint32_t>(result,0x78);
        return from[1]-hit[1];
    };
    const auto kind=[&](std::uint32_t id) {
        const auto index=id&0xFFFFFFu;
        const auto bodies=edf::At<const unsigned char*>(world,0x18);
        if(!bodies || index>=edf::At<std::uint32_t>(world,0x20))return mapfloor::Body::moving;
        const auto body=bodies+std::size_t{index}*0xB0;
        return (edf::At<std::uint32_t>(body,0x50)&0xFFFFFFu)==index &&
               mapfloor::BodyOf(edf::At<std::uint32_t>(body,0x54))==mapfloor::Body::fixed
               ? mapfloor::Body::fixed : mapfloor::Body::moving;
    };
    float hit[3]{};
    if(mapfloor::Fixed(top,bottom,cast,kind,hit)<0.f || !std::isfinite(hit[1]))return false;
    height=hit[1];
    return true;
}

void GroundHull(float* m) noexcept {
    auto* physics=edf::At<unsigned char*>(image,kPhysics);
    if(!edf::Readable(physics,0x70))return;
    const auto holder=edf::At<const unsigned char*>(physics,0x68);
    if(!holder || !edf::Readable(holder+0x20,0x28))return;
    const auto* world=holder+0x20;
    if(edf::At<void*>(world,0)!=image+0x18BC9C0)return;

    // Local centres of the four long tread pairs and four pairs of side bogies.
    // Paired samples make cross-slope independent of the fore/aft regression.
    struct Pair { float halfWidth,along; };
    constexpr Pair tracks[]={{6.7f,-159.6f},{6.7f,-85.f},{6.7f,28.6f},{6.7f,101.2f},
                             {31.8f,-69.8f},{31.8f,-42.1f},{31.8f,-14.5f},{31.8f,13.2f}};
    const float c=m[0],s=m[8];
    float count=0.f,sumZ=0.f,sumY=0.f,sumZZ=0.f,sumZY=0.f,sumXX=0.f,sumXY=0.f;
    for(const auto& track:tracks) {
        const float z=track.along,x=track.halfWidth;
        const float wx=m[12]+s*z,wz=m[14]+c*z;
        float l,r;
        if(!Ground(physics,world,wx-c*x,m[13],wz+s*x,l) ||
           !Ground(physics,world,wx+c*x,m[13],wz-s*x,r))continue;
        const float y=(l+r)*.5f;
        count+=1.f;
        sumY+=y;sumZ+=z;sumZY+=z*y;sumZZ+=z*z;
        sumXX+=x*x;sumXY+=x*(r-l)*.5f;
    }
    if(count<4.f)return;
    const float pitch=(count*sumZY-sumZ*sumY)/(count*sumZZ-sumZ*sumZ);
    const float roll=sumXY/sumXX;
    if(!std::isfinite(pitch+roll) || std::abs(pitch)>.25f || std::abs(roll)>.25f)return;
    // Rebuild the orthonormal axes from the current heading. Never integrate
    // height or tilt, so neither error accumulates during a turn or a stop.
    const float invUp=1.f/std::sqrt(1.f+roll*roll+pitch*pitch);
    const float invForward=1.f/std::sqrt(1.f+pitch*pitch);
    m[4]=(-c*roll-s*pitch)*invUp;
    m[5]=invUp;
    m[6]=(s*roll-c*pitch)*invUp;
    m[8]=s*invForward;
    m[9]=pitch*invForward;
    m[10]=c*invForward;
    m[0]=m[5]*m[10]-m[6]*m[9];
    m[1]=m[6]*m[8]-m[4]*m[10];
    m[2]=m[4]*m[9]-m[5]*m[8];
    m[13]=(sumY-pitch*sumZ)/count-.22f;
}

void __fastcall Advance(void* controller,float dt) {
    auto* owner=static_cast<unsigned char*>(controller)-kController;
    if(LandShip(owner) && !edf::At<unsigned char>(owner,edf::kDead))
        GroundHull(reinterpret_cast<float*>(owner+edf::kMatrix));
    reinterpret_cast<void(__fastcall*)(void*,float)>(image+kAdvance)(controller,dt);
}
} // namespace

extern "C" __declspec(dllexport) bool EDFMLAPI EML6_Load(PluginInfo* info) {
    if(!info)return false;
    info->infoVersion=PluginInfo::MaxInfoVer;
    info->name="EDF6 Land Battleship Support";
    info->version=PLUG_VER(1,1,0,0);
    image=edf::IdentifyImage(GetModuleHandleW(L"EDF.dll"));
    constexpr unsigned char assignment[]={0xBA,0x01,0x00,0x00,0x00,0x48,0x8B,0xCE};
    if(!image || std::memcmp(image+kPartAssignment-sizeof(assignment),assignment,sizeof(assignment)))return false;
    constexpr unsigned char cast[]={0x40,0x53,0x56,0x57,0x48,0x81,0xEC,0xA0};
    if(std::memcmp(image+kCast,cast,sizeof(cast)) ||
       edf::At<void*>(image+kCollector,0x10)!=image+kReset ||
       edf::At<void*>(image+kCollector,0x20)!=image+0x208850)return false;
    bool changed=false;
    if(!edf::RedirectCall(image+kPartAssignment,image+kSetTeam,reinterpret_cast<void*>(&AssignBattery),changed)
       && !changed)return false;
    // Once the first call is installed the module must remain loaded.
    edf::RedirectCall(image+kAdvanceCall,image+kAdvance,reinterpret_cast<void*>(&Advance),changed);
    return true;
}
