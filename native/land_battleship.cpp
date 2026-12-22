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
#include "landship_flight.h"
#include "landship_ground.h"
#include "landship_deck.h"
#include "edf/aimlink.h"
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>

namespace {
unsigned char* image=nullptr;
constexpr std::size_t kPartAssignment=0x4C75FB;
constexpr std::size_t kSetTeam=0x54EE70;
constexpr std::size_t kPartOwner=0x5C8;
constexpr std::size_t kMovingFortress=0x17C6900;
constexpr std::size_t kCoreOpen=0xE68;
constexpr std::size_t kFindKey=0x528A0;
constexpr int kFriendly=2;
using SetTeamFn=bool(__fastcall*)(void*,int,bool);
using KeyFn=const void*(__fastcall*)(void*,const wchar_t*);

bool LandShip(unsigned char* owner) noexcept {
    return owner && edf::At<void*>(owner,0)==image+kMovingFortress &&
        reinterpret_cast<KeyFn>(image+kFindKey)(owner+0xA0,L"edf6vc_land_battleship");
}

void RegisterPort(unsigned char* owner,unsigned char* part);
bool __fastcall AssignBattery(unsigned char* part,int team,bool registered) {
    // EDF has a strong reference to this part and is updating its parent here.
    auto* parent=edf::At<unsigned char*>(part,kPartOwner);
    if(LandShip(parent) && edf::At<int>(parent,edf::kTeam)==kFriendly) {
        team=kFriendly;
        RegisterPort(parent,part);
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
inline bool Ground(unsigned char* physics,const unsigned char* world,float x,float y,float z,float& height) noexcept {
    return landship::terrain::Ground(image,physics,world,x,y,z,height);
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

// Cache only successful fixed-terrain queries. Keep the fitted transforms
// live during braking and suspension movement. Each contact has its own
// world-space key so a pivot turn invalidates the outer samples first.
struct FloorSample {
    float x{},z{},y{};
    bool valid{};
    bool Read(unsigned char* physics,const unsigned char* world,float wx,float top,float wz,float& h) noexcept {
        if(valid && std::abs(wx-x)<.12f && std::abs(wz-z)<.12f && std::abs(top-y)<8.f) {
            h=y;
            return true;
        }
        valid=Ground(physics,world,wx,top,wz,h);
        if(valid){x=wx;z=wz;y=h;}
        return valid;
    }
};

// Each axle carries two linked shoes. Fit its own tangent, then raise that
// plane to its upper support point so it cannot cut through a change of grade.
bool AxleOrigin(const float* parent,float along,float* pose,float& c,float& s) noexcept {
    const float len=std::hypot(parent[8],parent[10]);
    if(!(len>.9f))return false;
    c=parent[10]/len;s=parent[8]/len;
    constexpr float bodyPivot=152.965f;
    pose[15]=1.f;
    for(int k=0;k<3;++k)pose[12+k]=parent[12+k]-bodyPivot*parent[4+k]+along*parent[8+k];
    return true;
}

void FitAxle(unsigned char* physics,const unsigned char* world,const float* parent,
             unsigned char* record,float along,const landship::terrain::Sample* samples,FloorSample* cache) noexcept {
    float pose[16]{},c,s;
    if(!AxleOrigin(parent,along,pose,c,s))return;
    struct Contact { float x,z,y; };
    Contact contacts[36];
    int count=0;
    float xx=0.f,zz=0.f,xy=0.f,zy=0.f;
    for(int i=-4;i<=4;++i) {
        const float z=4.375f*i;
        for(float x:{-10.7f,-2.72f,2.72f,10.7f}) {
            float y;
            const float wx=pose[12]+c*x+s*z,wz=pose[14]-s*x+c*z;
            if(samples) {
                if(!samples[count].hit)return;
                y=samples[count].height;
            } else if(cache ? !cache[count].Read(physics,world,wx,pose[13],wz,y)
                            : !Ground(physics,world,wx,pose[13],wz,y))return;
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
    // Both forward pairs cross convex crests. Tips between the ray samples
    // reached 3-8 mm below the terrain with the common 65 mm allowance.
    pose[13]=support+(along>0.f?.085f:.065f);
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

struct Drop {
    unsigned char* owner{};
    unsigned first{};
    unsigned last{};
    float base[16]{};
    int bones[47]{};
    int lids[12]{},cells[32]{},pads[4][8]{},axles[4]{};
    landship::Deck rack{};
    unsigned char* dispatch[8]{};
    float deckWorld[16]{};
    bool open{};
    FloorSample terrain[4][36]{};
    float travel{},previousX{},previousZ{};
    bool rolling{};
    int lifts[6]{};
    float deck[6][16]{};
    bool released[6]{};
    unsigned deckTick{};
    bool ready{};
    unsigned char* records{};
};

// One animation clock and one set of cached bone indices per live hull. Never
// follow an old owner pointer: tick and owner are only identity information.
Drop fleet[3]{};
std::atomic<unsigned> dispatchCount{},launchCount{},blockedCount{};
void RegisterPort(unsigned char* owner,unsigned char* part) {
    for(auto& d:fleet)if(d.owner==owner) {
        for(auto* slot:d.dispatch)if(slot==part)return;
        if(!reinterpret_cast<KeyFn>(image+kFindKey)(part+0xA0,L"edf6vc_deck_dispatch"))return;
        for(auto& slot:d.dispatch)if(!slot) {
            slot=part;
            ++dispatchCount;
            return;
        }
    }
}

// A native dispatcher still owns targeting and all projectile creation.
// Only adjust the copy of this shot's world transform. The eight native
// controllers share no ammo timers: the actual 247 deck cells own them.
// The native update at 0x6CFC60 also runs while charging. Hook its
// actual emission only, after both the delay and native multiplayer gate.
constexpr std::size_t kEmit=0x6D05C0,kEmitCalls[]={0x6CFE2A};
using EmitFn=void(__fastcall*)(unsigned char*,const float*,std::uint64_t*);
void __fastcall Emit(unsigned char* source,const float* pose,std::uint64_t* seed) {
    const auto original=reinterpret_cast<EmitFn>(image+kEmit);
    for(auto& d:fleet)if(d.owner)for(auto* slot:d.dispatch) {
        if(!slot || source!=slot+0xF70 || edf::At<const void*>(source,0x10)!=slot)continue;
        if(edf::At<unsigned char*>(slot,kPartOwner)!=d.owner || !edf::Readable(d.owner,0xA8) ||
           !LandShip(d.owner))continue;
        const auto physics=edf::At<unsigned char*>(image,kPhysics);
        const bool ready=physics && d.open && edf::At<unsigned>(physics,0xCE0)-d.last<=2u;
        const int id=ready ? d.rack.Take(d.last) : -1;
        if(id<0) {
            // A refused dispatch must still end the one-shot action. The
            // native completion test compares sent (+34) and wanted (+3c).
            // Otherwise it resubmits a dry battery on every simulation tick.
            edf::Put<int>(source,0x34,edf::At<int>(source,0x3C));
            ++blockedCount;
            return;
        }
        const auto& cell=landship::ports[id];
        alignas(16) float m[16];
        std::memcpy(m,pose,sizeof(m));
        for(int a=0;a<3;++a)
            m[12+a]=d.deckWorld[12+a]+d.deckWorld[a]*cell.x+
                    d.deckWorld[4+a]*(landship::deckY(cell.row)+.12f)+d.deckWorld[8+a]*landship::deckZ(cell.row);
        ++launchCount;
        original(source,m,seed);
        return;
    }
    original(source,pose,seed);
}

Drop& HullDrop(unsigned char* owner,unsigned tick) noexcept {
    Drop* oldest=&fleet[0];
    for(auto& state:fleet) {
        if(state.owner==owner)return state;
        if(!state.owner || (oldest->owner && tick-state.last>tick-oldest->last))oldest=&state;
    }
    *oldest={};
    return *oldest;
}

// Only CreateFriend's map-point lookup. The script still owns object creation,
// team, network registration and pilot assignment, as for ordinary aircraft.
constexpr std::size_t kFriendPoint=0x1B03AE,kPointMatrix=0x6F83B0;
using PointFn=bool(__fastcall*)(void*,float*,const std::wstring*);
bool __fastcall DeckPoint(void* map,float* pose,const std::wstring* name) {
    const auto lookup=reinterpret_cast<PointFn>(image+kPointMatrix);
    if(!lookup(map,pose,name))return false;
    if(name->size()!=6 || name->compare(0,4,L"LS_U")!=0)return true;
    const int lane=(*name)[4]-L'0';
    const int slot=(*name)[5]-L'0';
    if(lane<0 || lane>2 || slot<0 || slot>=6)return true;
    const auto physics=edf::At<unsigned char*>(image,kPhysics);
    if(!physics)return true;
    const unsigned tick=edf::At<unsigned>(physics,0xCE0);
    // Match the mission point to the actual drop site, independent of the
    // order of network creation. The solo LS_U0x points use the same rule.
    Drop* best=nullptr;
    float distance=150.f;
    for(auto& state:fleet) {
        if(!state.ready || tick-state.deckTick>2u || state.released[slot] || state.lifts[slot]<0)continue;
        const float d=std::hypot(pose[12]-state.base[12],pose[14]-state.base[14]);
        if(d<distance){best=&state;distance=d;}
    }
    if(!best)return true;
    std::memcpy(pose,best->deck[slot],sizeof(best->deck[slot]));
    best->released[slot]=true;
    return true;
}

void TransformBone(unsigned char* records,int index,const float* base,const float* local) {
    if(index<0)return;
    auto* rec=records+index*kStride;
    const auto parent=edf::At<std::uint32_t>(rec,0x10);
    if(parent>=static_cast<unsigned>(index))return;
    const auto* p=reinterpret_cast<float*>(records+parent*kStride+kWorld);
    float world[16]{},relative[16]{};
    world[15]=relative[15]=1.f;
    for(int i=0;i<4;++i)for(int j=0;j<3;++j) {
        world[4*i+j]=i==3 ? base[12+j] : 0.f;
        for(int k=0;k<3;++k)world[4*i+j]+=local[4*i+k]*base[4*k+j];
    }
    for(int i=0;i<4;++i)for(int j=0;j<3;++j)
        for(int k=0;k<3;++k)
            relative[4*i+j]+=(world[4*i+k]-(i==3?p[12+k]:0.f))*p[4*j+k];
    std::memcpy(rec+kLocal,relative,sizeof(relative));
    std::memcpy(rec+kWorld,world,sizeof(world));
    edf::Put<int>(rec,8,1);
}

void Hangar(Drop& drop,unsigned char* records,float t) {
    drop.ready=false;
    if(drop.lifts[0]<0)return;
    const auto parent=edf::At<std::uint32_t>(records+drop.lifts[0]*kStride,0x10);
    if(parent>=static_cast<unsigned>(drop.lifts[0]))return;
    const auto* hull=reinterpret_cast<const float*>(records+parent*kStride+kWorld);
    std::memcpy(drop.deckWorld,hull,sizeof(drop.deckWorld));
    drop.open=t>=landship::touchdown;
    for(int i=0;i<32;++i) {
        if(drop.cells[i]<0){drop.open=false;continue;}
        const float sign=i%2==0?1.f:-1.f;
        const float fraction=landship::cellOpen(t,i%8);
        if(fraction<.999f)drop.open=false;
        const float angle=sign*fraction*1.5707963f;
        const float c=std::cos(angle),s=std::sin(angle);
        const float hinge[]={1,0,0,0,0,c,s,0,0,-s,c,0,0,landship::deckY(i),landship::deckZ(i)+sign*.358f,1};
        TransformBone(records,drop.cells[i],hull,hinge);
    }
    constexpr float centres[]={3.67f,-2.49f,-8.64f};
    constexpr float lidZ[]={5.203f,2.123f,-.947f,-4.027f,-7.107f,-10.167f};
    constexpr float bodyPivot=152.965f;
    for(int slot=0;slot<6;++slot) {
        const int pair=slot/2;
        const float side=slot%2?1.f:-1.f;
        const auto bay=landship::bay(t,pair);
        const float angle=side*bay.open*1.5707963f;
        const float c=std::cos(angle),s=std::sin(angle);
        for(int j=pair*2;j<pair*2+2;++j) {
            const float hinge[]={c,s,0,0,-s,c,0,0,0,0,1,0,side*14.41f,34.948f-bodyPivot,lidZ[j],1};
            TransformBone(records,drop.lids[(slot%2)*6+j],hull,hinge);
        }
        const int index=drop.lifts[slot];
        if(index<0)continue;
        // Local +Z points outboard. Keep the visual on its animated parent
        // until the script takes over at this exact world-space pose.
        const float facing=drop.released[slot] || t>=landship::stowed ? 0.f:side;
        const float mount[]={0,0,-facing,0,0,std::abs(facing),0,0,facing,0,0,0,
                             side*bay.outward,bay.height-bodyPivot,centres[pair],1};
        TransformBone(records,index,hull,mount);
        if(facing!=0.f)std::memcpy(drop.deck[slot],records+index*kStride+kWorld,sizeof(drop.deck[slot]));
    }
    if(t>=landship::touchdown && t<landship::stowed) {
        drop.deckTick=edf::At<unsigned>(edf::At<unsigned char*>(image,kPhysics),0xCE0);
        drop.ready=true;
    }
}

void Visuals(Drop& drop,void* skeleton,unsigned char* records,std::size_t count,const float* m,
             float t,const landship::Flight& f) {
    using Index=int(__fastcall*)(void*,const std::wstring*);
    if(records!=drop.records) {
        static const std::wstring names[]={L"ls_flight",L"ls_sling",L"ls_flame",
            L"ls_L1_01",L"ls_L1_02",L"ls_L1_03",L"ls_L1_Cover",L"ls_L1_Unit",
            L"ls_L2_01",L"ls_L2_02",L"ls_L2_03",L"ls_L2_Cover",L"ls_L2_Unit",
            L"ls_R1_01",L"ls_R1_02",L"ls_R1_03",L"ls_R1_Cover",L"ls_R1_Unit",
            L"ls_R2_01",L"ls_R2_02",L"ls_R2_03",L"ls_R2_Cover",L"ls_R2_Unit",
            L"ls_prop_0_1",L"ls_prop_0_2",L"ls_prop_0_3",L"ls_prop_0_4",
            L"ls_prop_1_1",L"ls_prop_1_2",L"ls_prop_1_3",L"ls_prop_1_4",
            L"ls_prop_2_1",L"ls_prop_2_2",L"ls_prop_2_3",L"ls_prop_2_4",
            L"ls_prop_3_1",L"ls_prop_3_2",L"ls_prop_3_3",L"ls_prop_3_4",
            L"ls_prop_4_1",L"ls_prop_4_2",L"ls_prop_4_3",L"ls_prop_4_4",
            L"ls_prop_5_1",L"ls_prop_5_2",L"ls_prop_5_3",L"ls_prop_5_4"};
        static_assert(std::size(names)==std::extent_v<decltype(Drop::bones)>);
        for(int i=0;i<47;++i) {
            const int n=reinterpret_cast<Index>(image+kBoneIndex)(skeleton,&names[i]);
            drop.bones[i]=(n>=0 && static_cast<std::size_t>(n)<count)?n:-1;
        }
        for(int j=0;j<12;++j) {
            const std::wstring lid=std::wstring(j<6?L"BN_uav_hatch_L_0":L"BN_uav_hatch_R_0")
                +std::to_wstring(j%6+1);
            const int n=reinterpret_cast<Index>(image+kBoneIndex)(skeleton,&lid);
            drop.lids[j]=(n>=0 && static_cast<std::size_t>(n)<count)?n:-1;
        }
        for(int j=0;j<6;++j) {
            const auto name=L"ls_lift_"+std::to_wstring(j);
            const int n=reinterpret_cast<Index>(image+kBoneIndex)(skeleton,&name);
            drop.lifts[j]=(n>=0 && static_cast<std::size_t>(n)<count)?n:-1;
        }
        const auto lookup=[&](const std::wstring& name) {
            const int n=reinterpret_cast<Index>(image+kBoneIndex)(skeleton,&name);
            return n>=0 && static_cast<std::size_t>(n)<count ? n : -1;
        };
        for(int i=0;i<32;++i)drop.cells[i]=lookup(L"ls_row_"+std::to_wstring(i));
        for(int i=0;i<4;++i) {
            const auto axle=L"ls_axle_"+std::to_wstring(i+1);
            drop.axles[i]=lookup(axle);
            for(int j=0;j<8;++j)drop.pads[i][j]=lookup(axle+L"_pad"+std::to_wstring(j));
        }
        drop.records=records;
    }
    Hangar(drop,records,t);
    if(t<landship::touchdown-.15f) {
        for(int i=0;i<4;++i)if(drop.axles[i]>=0)for(int j=0;j<8;++j) {
            const auto p=landship::pad(0.f,j);
            const float local[]={1,0,0,0,0,p.c,p.s,0,0,-p.s,p.c,0,0,p.y,p.z,1};
            TransformBone(records,drop.pads[i][j],reinterpret_cast<float*>(records+drop.axles[i]*kStride+kWorld),local);
        }
    }
    for(int i=0;i<47;++i) {
        float local[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
        const float* base=m;
        if(i<2 || i>=23) {
            base=drop.base;
            local[13]=96.f+landship::altitude;
            local[14]=f.plane;
            if(i>=23) {
                constexpr float hubs[]={9.82105f,4.92605f,-4.92595f,-9.82095f};
                const int p=i-23;
                const float angle=33.f*t+.67f*static_cast<float>(p);
                local[0]=local[5]=std::cos(angle);
                local[1]=std::sin(angle);local[4]=-local[1];
                local[12]=hubs[p%4]+((p/4)%2?38.f:-38.f);
                local[13]+=4.095f;
                local[14]+=5.64318f+146.f*static_cast<float>(p/8-1);
            }
            if(i==1)local[5]=f.cable;
            if(t>100.f || (i==1 && f.cable==0.f)) {
                local[0]=local[1]=local[4]=local[5]=local[10]=0.f;
                local[14]=0.f;
            }
        } else if(i==2) {
            local[13]=15.55f;
            const float reach=(std::min)(1.f,(f.height+15.4f)/28.f);
            local[5]=reach*f.flame*(.95f+.045f*std::sin(28.f*t)+.035f*std::sin(51.f*t));
            if(f.flame==0.f)local[0]=local[10]=0.f;
        } else {
            const int group=(i-3)/5, part=(i-3)%5;
            const float side=group<2?1.f:-1.f,dir=group%2?-1.f:1.f;
            constexpr float x[]={17.5f,17.5f,22.f,14.5f,19.5f};
            constexpr float z[]={57.5f,66.5f,61.5f,63.f,62.5f};
            local[12]=side*(x[part]+(part==3?0.f:11.f*f.swing));
            local[13]=(part==3?17.5f:part==4?24.f:22.f)+.048125f;
            local[14]=dir*z[part]+(dir<0?.5f:0.f)-28.287f;
            if(part==3) {
                const float a=-side*1.45f*f.covers;
                local[0]=local[5]=std::cos(a);
                local[1]=std::sin(a);local[4]=-local[1];
            } else if(part<3) {
                const float a=dir*1.5707963f*f.swing;
                local[5]=local[10]=std::cos(a);
                local[6]=std::sin(a);local[9]=-local[6];
            }
            {
                // Follow the sprung hull during rollout, including retraction.
                auto* rec=drop.bones[i]<0?nullptr:records+drop.bones[i]*kStride;
                if(!rec)continue;
                const auto parent=edf::At<std::uint32_t>(rec,0x10);
                if(parent>=static_cast<unsigned>(drop.bones[i]))continue;
                base=reinterpret_cast<const float*>(records+parent*kStride+kWorld);
                local[13]-=152.965f;
            }
        }
        TransformBone(records,drop.bones[i],base,local);
    }
}

void PlaceHullImpl(unsigned char* skeleton,float* m,bool live) {
    auto* owner=skeleton-kSkeleton;
    auto* physics=edf::At<unsigned char*>(image,kPhysics);
    const auto holder=edf::Readable(physics,0x70) ? edf::At<const unsigned char*>(physics,0x68) : nullptr;
    const auto* world=holder ? holder+0x20 : nullptr;
    const bool active=LandShip(owner) && !edf::At<unsigned char>(owner,edf::kDead) &&
        edf::Readable(world,0x28) && edf::At<void*>(world,0)==image+0x18BC9C0;
    const bool flying=active && reinterpret_cast<KeyFn>(image+kFindKey)(owner+0xA0,L"edf6vc_airlift");
    float t=0.f;
    landship::Flight flight{};
    Drop* current=nullptr;
    if(flying) {
        const auto tick=edf::At<unsigned>(physics,0xCE0);
        auto& drop=HullDrop(owner,tick);
        current=&drop;
        if(drop.owner!=owner || tick<drop.last) {
            drop={};
            drop.owner=owner;drop.first=tick;
            std::memcpy(drop.base,m,sizeof(drop.base));
            const float norm=std::hypot(m[8],m[10]);
            if(norm>.001f)SetSlope(drop.base,m[10]/norm,m[8]/norm,0.f,0.f);
        }
        drop.last=tick;
        t=static_cast<float>(tick-drop.first)/60.f-landship::approach;
        flight=landship::sample(t);
        if(t<=landship::touchdown+.05f) {
            std::memcpy(m,drop.base,sizeof(drop.base));
            m[12]+=m[8]*flight.ship;m[14]+=m[10]*flight.ship;
            // Fade the actual ground pose in over the last metres of descent.
            const float blend=1.f-landship::ease(flight.height/12.f);
            if(blend>0.f) {
                float ground[16];
                std::memcpy(ground,m,sizeof(ground));GroundHull(physics,world,ground);
                for(int j=0;j<15;++j)m[j]+=(ground[j]-m[j])*blend;
            }
            m[13]+=flight.height;
        } else {
            GroundHull(physics,world,m);
            // The shoes retain their own contact planes. Only the sprung hull
            // settles and rebounds, and only immediately after touchdown.
            const float since=t-landship::touchdown;
            if(since<2.f)m[13]-=.8f*std::exp(-3.1f*since)*std::sin(7.f*since);
        }
    } else if(active)GroundHull(physics,world,m);
    reinterpret_cast<void(__fastcall*)(void*,float*)>(image+kPose)(skeleton,m);
    if(!active)return;
    // Native MovingFortress only accepts hits on the core while the enemy
    // drop hatch is open. The marked friendly ship has an exposed bridge
    // instead, and never owns an enemy generator. Keep the game's own team,
    // hit-part, HP and death checks, including for the first ship to land.
    if(edf::At<int>(owner,edf::kTeam)==kFriendly && (!flying || t>=landship::touchdown))
        edf::Put<unsigned char>(owner,kCoreOpen,1);
    auto* records=edf::At<unsigned char*>(skeleton,0x10);
    const auto count=edf::At<std::size_t>(skeleton,0x20);
    if(!records || count>256 || !edf::Readable(records,count*kStride,true))return;
    if(flying) {
        Visuals(*current,skeleton,records,count,m,t,flight);
        if(t<landship::touchdown-.15f)return;
    }
    using IndexFn=int(__fastcall*)(void*,const std::wstring*);
    const auto index=reinterpret_cast<IndexFn>(image+kBoneIndex);
    static const std::wstring names[]={L"ls_axle_1",L"ls_axle_2",L"ls_axle_3",L"ls_axle_4"};
    constexpr float centres[]={-159.616f,-85.016f,28.624f,101.214f};
    if(current) {
        if(current->rolling) {
            const float ds=(m[12]-current->previousX)*m[8]+(m[14]-current->previousZ)*m[10];
            current->travel=std::fmod(current->travel+ds,landship::beltLength);
        }
        current->rolling=true;
        current->previousX=m[12];current->previousZ=m[14];
    }
    namespace terrain=landship::terrain;
    unsigned axles[terrain::kAxles]{},parents[terrain::kAxles]{};
    for(unsigned i=0;i<terrain::kAxles;++i) {
        axles[i]=static_cast<unsigned>(current ? current->axles[i] : index(skeleton,&names[i]));
        if(axles[i]<count)parents[i]=edf::At<unsigned>(records+axles[i]*kStride,0x10);
    }
    const auto parentOf=[&](unsigned i) {return reinterpret_cast<const float*>(records+parents[i]*kStride+kWorld);};
    terrain::Sample samples[terrain::kPoints];
    const bool batched=[&]() noexcept {
        if(!live || !terrain::Independent(axles,parents,count))return false;
        static terrain::BatchFn cache=nullptr;
        static ULONGLONG tried=0;
        const auto batch=edf::aimlink::Resolve(edf::aimlink::kCrewDll,terrain::kBatchName,cache,tried);
        if(!batch)return false;
        for(unsigned i=0;i<terrain::kAxles;++i) {
            float pose[16]{},c,s;
            if(!AxleOrigin(parentOf(i),centres[i],pose,c,s))return false;
            terrain::Footprint(samples+i*terrain::kPerAxle,pose,c,s);
        }
        return batch(physics,samples,terrain::kPoints);
    }();
    for(unsigned i=0;i<terrain::kAxles;++i) {
        if(axles[i]>=count || parents[i]>=axles[i])continue;
        FitAxle(physics,world,parentOf(i),records+axles[i]*kStride,centres[i],
                batched ? samples+i*terrain::kPerAxle : nullptr,current ? current->terrain[i] : nullptr);
        if(current)for(int j=0;j<8;++j) {
            const auto p=landship::pad(current->travel,j);
            const float local[]={1,0,0,0,0,p.c,p.s,0,0,-p.s,p.c,0,0,p.y,p.z,1};
            TransformBone(records,current->pads[i][j],
                          reinterpret_cast<const float*>(records+axles[i]*kStride+kWorld),local);
        }
    }
}
void __fastcall PlaceHull(unsigned char* skeleton,float* m) {PlaceHullImpl(skeleton,m,false);}
void __fastcall UpdateHull(unsigned char* skeleton,float* m) {PlaceHullImpl(skeleton,m,true);}
void __fastcall BeginHull(unsigned char* skeleton,float* m) {
    for(auto& drop:fleet)if(drop.owner==skeleton-kSkeleton)drop={};
    PlaceHull(skeleton,m);
}
} // namespace

// Called from the same simulation thread as the hull updates. Only copy
// fresh transforms, indexed by landing lane even when a hull was destroyed.
extern "C" __declspec(dllexport) void EDF6LandedFleetV1(float* out) {
    const auto physics=edf::At<unsigned char*>(image,kPhysics);
    if(!physics)return;
    const unsigned tick=edf::At<unsigned>(physics,0xCE0);
    for(const auto& d:fleet) {
        if(!d.owner || !d.rolling || tick-d.last>2u)continue;
        const float* m=d.deckWorld;
        const float length=std::hypot(m[8],m[10]);
        if(!(length>.01f) || !std::isfinite(m[12]+m[14]+length))continue;
        const int lane=d.base[12]<-470.f ? 1 : d.base[12]>470.f ? 2 : 0;
        float* p=out+4*lane;
        p[0]=m[12];p[1]=m[14];p[2]=m[8]/length;p[3]=m[10]/length;
    }
}

extern "C" __declspec(dllexport) void EDF6DeckCounts(unsigned* registered,unsigned* fired,unsigned* denied) {
    *registered=dispatchCount.load();*fired=launchCount.load();*denied=blockedCount.load();
}

extern "C" __declspec(dllexport) bool EDFMLAPI EML6_Load(PluginInfo* info) {
    if(!info)return false;
    info->infoVersion=PluginInfo::MaxInfoVer;
    info->name="EDF6 Land Battleship Support";
    info->version=PLUG_VER(1,7,0,0);
    image=edf::IdentifyImage(GetModuleHandleW(L"EDF.dll"));
    constexpr unsigned char assignment[]={0xBA,0x01,0x00,0x00,0x00,0x48,0x8B,0xCE};
    if(!image || std::memcmp(image+kPartAssignment-sizeof(assignment),assignment,sizeof(assignment)))return false;
    constexpr unsigned char cast[]={0x40,0x53,0x56,0x57,0x48,0x81,0xEC,0xA0};
    constexpr unsigned char lookup[]={0x48,0x8B,0x09,0xE9,0xB8,0x7D,0x00,0x00};
    if(std::memcmp(image+kCast,cast,sizeof(cast)) || std::memcmp(image+kBoneIndex,lookup,sizeof(lookup)) ||
       edf::At<void*>(image+kCollector,0x10)!=image+kReset ||
       edf::At<void*>(image+kCollector,0x20)!=image+0x208850)return false;
    for(auto call:kEmitCalls) {
        std::int32_t delta=0;
        std::memcpy(&delta,image+call+1,4);
        if(image[call]!=0xE8 || image+call+5+delta!=image+kEmit)return false;
    }
    bool changed=false;
    if(!edf::RedirectCall(image+kPartAssignment,image+kSetTeam,reinterpret_cast<void*>(&AssignBattery),changed)
       && !changed)return false;
    // Once the first call is installed the module must remain loaded.
    edf::RedirectCall(image+kFriendPoint,image+kPointMatrix,reinterpret_cast<void*>(&DeckPoint),changed);
    for(auto call:kEmitCalls)edf::RedirectCall(image+call,image+kEmit,reinterpret_cast<void*>(&Emit),changed);
    for(const auto call:kPoseCalls)
        edf::RedirectCall(image+call,image+kPose,call==kPoseCalls[0]?reinterpret_cast<void*>(&BeginHull):
                          call==kPoseCalls[2]?reinterpret_cast<void*>(&UpdateHull):reinterpret_cast<void*>(&PlaceHull),changed);
    return true;
}
