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
#include <string>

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
// Creation, movement-state initialization and the live pose all supply
// owner + 0x60. The separate bind-pose load uses a shared identity matrix.
constexpr std::size_t kPoseCalls[]={0x4C1265,0x4C4460,0x4C732D};
constexpr std::size_t kPose=0x1100B90,kSkeleton=0x680;
constexpr std::size_t kBoneIndex=0x11002A0,kStride=0x110,kLocal=0x70,kWorld=0xB0;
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

void SetSlope(float* m,float c,float s,float pitch,float roll) noexcept {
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
}

void GroundHull(unsigned char* physics,const unsigned char* world,float* m) noexcept {
    // Local centres of the four long tread pairs and four pairs of side bogies.
    // Paired samples make cross-slope independent of the fore/aft regression.
    struct Pair { float halfWidth,along; };
    constexpr Pair tracks[]={{6.7f,-159.6f},{6.7f,-85.f},{6.7f,28.6f},{6.7f,101.2f},
                             {31.8f,-69.8f},{31.8f,-42.1f},{31.8f,-14.5f},{31.8f,13.2f}};
    const float len=std::hypot(m[8],m[10]);
    if(!(len>.9f))return;
    const float c=m[10]/len,s=m[8]/len;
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
    SetSlope(m,c,s,pitch,roll);
    m[13]=(sumY-pitch*sumZ)/count;
}

// Each axle carries two linked shoes. Fit its own tangent, then raise that
// plane to its upper support point so it cannot cut through a change of grade.
void FitAxle(unsigned char* physics,const unsigned char* world,const float* parent,
             unsigned char* record,float along) noexcept {
    const float len=std::hypot(parent[8],parent[10]);
    if(!(len>.9f))return;
    const float c=parent[10]/len,s=parent[8]/len;
    constexpr float bodyPivot=152.965f;
    float pose[16]{};
    pose[15]=1.f;
    for(int k=0;k<3;++k)pose[12+k]=parent[12+k]-bodyPivot*parent[4+k]+along*parent[8+k];
    struct Contact { float x,z,y; };
    Contact contacts[36];
    int count=0;
    float xx=0.f,zz=0.f,xy=0.f,zy=0.f;
    for(int i=-4;i<=4;++i) {
        const float z=4.375f*i;
        for(float x:{-10.7f,-2.72f,2.72f,10.7f}) {
            float y;
            if(!Ground(physics,world,pose[12]+c*x+s*z,pose[13],pose[14]-s*x+c*z,y))return;
            contacts[count++]={x,z,y};
            xx+=x*x;zz+=z*z;xy+=x*y;zy+=z*y;
        }
    }
    const float pitch=zy/zz,roll=xy/xx;
    if(!std::isfinite(pitch+roll) || std::abs(pitch)>.25f || std::abs(roll)>.25f)return;
    SetSlope(pose,c,s,pitch,roll);
    float support=contacts[0].y-pose[1]*contacts[0].x-pose[9]*contacts[0].z;
    for(const auto& q:contacts)support=(std::max)(support,q.y-pose[1]*q.x-pose[9]*q.z);
    if(std::abs(support-pose[13])>8.f)return;
    // Margin for the gaps between samples and the projected footprint on slopes.
    pose[13]=support+.065f;
    // Write the same pose into both spaces. The next animation evaluation can
    // rebuild the world matrix from this local without losing ground contact.
    float local[16]{};
    local[15]=1.f;
    for(int row=0;row<4;++row)for(int axis=0;axis<3;++axis) {
        for(int k=0;k<3;++k) {
            const float v=pose[4*row+k]-(row==3 ? parent[12+k] : 0.f);
            local[4*row+axis]+=v*parent[4*axis+k];
        }
    }
    std::memcpy(record+kLocal,local,sizeof(local));
    std::memcpy(record+kWorld,pose,sizeof(pose));
    edf::Put<int>(record,8,1);
}

void __fastcall PlaceHull(unsigned char* skeleton,float* m) {
    auto* owner=skeleton-kSkeleton;
    auto* physics=edf::At<unsigned char*>(image,kPhysics);
    const auto holder=edf::Readable(physics,0x70) ? edf::At<const unsigned char*>(physics,0x68) : nullptr;
    const auto* world=holder ? holder+0x20 : nullptr;
    const bool active=LandShip(owner) && !edf::At<unsigned char>(owner,edf::kDead) &&
        edf::Readable(world,0x28) && edf::At<void*>(world,0)==image+0x18BC9C0;
    if(active)GroundHull(physics,world,m);
    reinterpret_cast<void(__fastcall*)(void*,float*)>(image+kPose)(skeleton,m);
    if(!active)return;
    auto* records=edf::At<unsigned char*>(skeleton,0x10);
    const auto count=edf::At<std::size_t>(skeleton,0x20);
    if(!records || count>256 || !edf::Readable(records,count*kStride,true))return;
    using IndexFn=int(__fastcall*)(void*,const std::wstring*);
    const auto index=reinterpret_cast<IndexFn>(image+kBoneIndex);
    static const std::wstring names[]={L"ls_axle_1",L"ls_axle_2",L"ls_axle_3",L"ls_axle_4"};
    constexpr float centres[]={-159.616f,-85.016f,28.624f,101.214f};
    for(int i=0;i<4;++i) {
        const auto axle=static_cast<std::size_t>(index(skeleton,&names[i]));
        if(axle>=count)continue;
        auto* record=records+axle*kStride;
        const auto parent=edf::At<std::uint32_t>(record,0x10);
        if(parent>=axle)continue;
        FitAxle(physics,world,reinterpret_cast<float*>(records+parent*kStride+kWorld),record,centres[i]);
    }
}
} // namespace

extern "C" __declspec(dllexport) bool EDFMLAPI EML6_Load(PluginInfo* info) {
    if(!info)return false;
    info->infoVersion=PluginInfo::MaxInfoVer;
    info->name="EDF6 Land Battleship Support";
    info->version=PLUG_VER(1,2,0,0);
    image=edf::IdentifyImage(GetModuleHandleW(L"EDF.dll"));
    constexpr unsigned char assignment[]={0xBA,0x01,0x00,0x00,0x00,0x48,0x8B,0xCE};
    if(!image || std::memcmp(image+kPartAssignment-sizeof(assignment),assignment,sizeof(assignment)))return false;
    constexpr unsigned char cast[]={0x40,0x53,0x56,0x57,0x48,0x81,0xEC,0xA0};
    constexpr unsigned char lookup[]={0x48,0x8B,0x09,0xE9,0xB8,0x7D,0x00,0x00};
    if(std::memcmp(image+kCast,cast,sizeof(cast)) || std::memcmp(image+kBoneIndex,lookup,sizeof(lookup)) ||
       edf::At<void*>(image+kCollector,0x10)!=image+kReset ||
       edf::At<void*>(image+kCollector,0x20)!=image+0x208850)return false;
    bool changed=false;
    if(!edf::RedirectCall(image+kPartAssignment,image+kSetTeam,reinterpret_cast<void*>(&AssignBattery),changed)
       && !changed)return false;
    // Once the first call is installed the module must remain loaded.
    for(const auto call:kPoseCalls)
        edf::RedirectCall(image+call,image+kPose,reinterpret_cast<void*>(&PlaceHull),changed);
    return true;
}
