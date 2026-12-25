// Whether the physics works as anywhere at the far corners of the worlds' box (the autopilot's `racetrack ... outer=1`; docs/re/bigworld-re.md
// §5.6): 3000 m up at two opposite corners a fixed slab of the ground's layer, a box of the debris' layer let go over it, which has to land
// and lie on it, and one of a layer that passes it (the contacts ask the layers too, not only the rays). After kTicks a row each
// (`SWPTEST outer`, judged by tests/autopilot/world_fit.py outer), and the bodies are taken out again. No sound, no object: bodies alone.
//
// The bodies are made as the game makes its own box bodies (0x7C75D0, 0x108DB0): a create info (0x11B0780), a box's shape and motion in
// it (0x11B1C60), its filter info (0x11B1880), the body (0x11AC750, a shared_ptr); the info let go of by hand, as its owners do. The last
// reference to a body (0x11ADC60 -> 0x11B0820) takes it out of its world and destroys it there.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "streamworld_outer.h"
#include "streamworld_outer_logic.h"
#include "collision_group_native.h"
#include "edf_layout.h"
#include "heli.h"
#include "layer_sweep.h"
#include "map_spawn.h"
#include "memory.h"
#include "plugin_log.h"
#include "world.h"
#include <cstring>

namespace crew {
namespace {
namespace op=outerprobe;
namespace ms=mapspawn;
constexpr unsigned kInfoCtor=0x11B0780,kInfoBox=0x11B1C60,kInfoFilter=0x11B1880,kMakeBody=0x11AC750;
constexpr unsigned kLetGo=0x978FB0,kStringDtor=0x9840C0,kCinfoDtor=0xDA0A90;
const unsigned char kInfoCtorSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x4C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20};
const unsigned char kInfoBoxSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x81,0xEC,0xB0,0x00,0x00,0x00};
const unsigned char kInfoFilterSig[]={0x89,0x51,0x20,0xC3};
const unsigned char kMakeBodySig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0xB0,0x48,0x81,0xEC,0x50,0x01,0x00,0x00};
const unsigned char kLetGoSig[]={0x48,0x83,0x79,0x08,0x00,0x74,0x1A,0x48,0xC7,0xC0,0xFF,0xFF,0xFF,0xFF,0xF0,0x48};
const unsigned char kStringDtorSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0x01,0xA8,0x01,0x0F,0x84};
const unsigned char kCinfoDtorSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x89,0x98,0x00,0x00,0x00};
// The create info: a body's own (+0x10), its material's name (+0xC0) and object (+0xC8), two shared objects (+0x180, +0x190), the shape.
constexpr std::size_t kInfoSize=0x400,kBodyInfo=0x10,kMaterialName=0xC0,kMaterial=0xC8,kSharedCtrl[2]={0x198,0x188},kShape=0x1A0;
constexpr std::size_t kWorldInSystem=0x10;

struct Corner { float x,z; ms::Shared body[3]; std::uint32_t info; };   // the slab, the box that lands, the one that passes; the second's filter info
Corner corners[op::kCorners]{};
ms::Shared groupBox{};
std::uint32_t groupInfo=0;
int ticks=-1;     // since they were put in; -1: none are

bool CodeOk() noexcept {
    static const bool ok=Matches(kInfoCtor,kInfoCtorSig,sizeof kInfoCtorSig) && Matches(kInfoBox,kInfoBoxSig,sizeof kInfoBoxSig) &&
        Matches(kInfoFilter,kInfoFilterSig,sizeof kInfoFilterSig) && Matches(kMakeBody,kMakeBodySig,sizeof kMakeBodySig) &&
        Matches(kLetGo,kLetGoSig,sizeof kLetGoSig) && Matches(kStringDtor,kStringDtorSig,sizeof kStringDtorSig) &&
        Matches(kCinfoDtor,kCinfoDtorSig,sizeof kCinfoDtorSig) && collisiongroup::NativeMatches();
    return ok;
}
ms::Shared MakeBox(unsigned char* world,const op::Half& half,float x,float y,float z,std::uint32_t info,bool fixed) noexcept {
    alignas(16) unsigned char desc[kInfoSize]{};
    alignas(16) const float at[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, x,y,z,1};
    alignas(16) const float size[4]={half.x,half.y,half.z,0.0f};
    reinterpret_cast<void*(__fastcall*)(void*)>(image+kInfoCtor)(desc);
    reinterpret_cast<void(__fastcall*)(void*,void*,int,const float*,const float*,bool)>(image+kInfoBox)(desc,world,0,at,size,fixed);
    reinterpret_cast<void(__fastcall*)(void*,std::uint32_t)>(image+kInfoFilter)(desc,info);
    ms::Shared body{};
    reinterpret_cast<ms::Shared*(__fastcall*)(void*,ms::Shared*,void*)>(image+kMakeBody)(world,&body,desc);
    const auto letGo=[](void* object) noexcept { if(object)reinterpret_cast<void(__fastcall*)(void*)>(image+kLetGo)(object); };
    letGo(At<void*>(desc,kShape));
    for(const std::size_t ctrl:kSharedCtrl)ms::DropStrong(At<unsigned char*>(desc,ctrl));
    letGo(At<void*>(desc,kMaterial));
    reinterpret_cast<void(__fastcall*)(void*)>(image+kStringDtor)(desc+kMaterialName);
    reinterpret_cast<void(__fastcall*)(void*)>(image+kCinfoDtor)(desc+kBodyInfo);
    return body;
}
// The group's rays (other, own, forced) at a body with filter info `info`: false when it is not there or not of that info.
bool GroupRays(const ms::Shared& body,std::uint32_t info,bool (&met)[3]) noexcept {
    constexpr float reach=2.0f;
    layercheck::Rays rays;
    HavokBody box;
    if(!body.ptr || !HavokBodyAt(ms::BodyId(body.ptr),&box) || box.filter!=info || !layercheck::RaysAt(edf41layer::kEdf6Table.row,info,rays))return false;
    const float a[3]={box.at[0],box.at[1],box.at[2]-reach},b[3]={box.at[0],box.at[1],box.at[2]+reach};
    const std::uint32_t of[3]={rays.other,rays.own,rays.forced};
    for(int i=0;i<3;++i)met[i]=layercheck::RayMeets(a,b,of[i],info);
    return true;
}
bool Ready() noexcept {
    auto* const system=At<unsigned char*>(image,ms::kHavokGlobal);
    return CodeOk() && system && At<const void*>(system,ms::kHolders[0]) && collisiongroup::Filter();
}
// How high over the slab a body's middle is; -1e6: it is not there.
float Over(const ms::Shared& body) noexcept {
    HavokBody b;
    return body.ptr && HavokBodyAt(ms::BodyId(body.ptr),&b) ? b.at[1]-(op::kY+op::kSlab.y) : -1.0e6f;
}
void Say(int k) noexcept {
    const Corner& c=corners[k];
    constexpr float top=op::kY+op::kSlab.y,down=10.0f,beside=3.0f;
    const float from[3]={c.x,top+down,c.z},to[3]={c.x,top-down,c.z};
    float hit[3];
    const float ray=MapFixedRay(from,to,hit)<0.0f ? -1.0f : from[1]-hit[1];
    const float side[3]={c.x,op::kY,c.z-op::kSlab.z-beside},through[3]={c.x,op::kY,c.z+op::kSlab.z+beside};
    const layercheck::Sweep s=layercheck::SweepLayers(side,through);
    const float rest=Over(c.body[1]),passed=-Over(c.body[2]);
    int met[3]={-1,-1,-1},made=0;
    for(const auto& b:c.body)made+=b.ptr ? 1 : 0;
    bool rays[3]{};
    if(GroupRays(c.body[1],c.info,rays))for(int i=0;i<3;++i)met[i]=rays[i] ? 1 : 0;
    Log("SWPTEST outer spot=%d x=%.0f z=%.0f made=%d ray=%.2f want_ray=%.2f rest=%.3f want_rest=%.3f passed=%.1f other=%d own=%d forced=%d "
        "fixed=%.2f wall=%d wrong=%s layers=%s",k,c.x,c.z,made,ray,down,rest,op::kBox.y,passed,met[0],met[1],met[2],s.fixed,s.wall,s.wrong,s.layers);
}
}  // namespace

void StreamWorldOuterOver() noexcept {
    ms::DropStrong(groupBox.ctrl);
    groupBox=ms::Shared{};
    if(ticks<0)return;
    for(Corner& c:corners) {
        for(ms::Shared& b:c.body)ms::DropStrong(b.ctrl);
        c=Corner{};
    }
    ticks=-1;
}

bool StreamWorldGroupBoxPut(float x,float z) noexcept {
    if(groupBox.ptr)return true;
    if(!Ready())return false;
    groupInfo=op::LandingInfo(collisiongroup::NewGroup());
    groupBox=MakeBox(At<unsigned char*>(image,ms::kHavokGlobal)+kWorldInSystem,op::kBox,x,op::kY,z,groupInfo,true);
    return groupBox.ptr!=nullptr;
}
bool StreamWorldGroupBoxMeets(bool (&met)[3],std::uint32_t& info) noexcept {
    info=groupInfo;
    return GroupRays(groupBox,groupInfo,met);
}

bool StreamWorldOuterStep() noexcept {
    if(ticks<0) {
        auto* const system=At<unsigned char*>(image,ms::kHavokGlobal);
        if(!Ready()) {
            Log("SWPTEST outer refused: %s",CodeOk() ? "no physics world with a filter" : "EDF.dll's body code is not what this was written for");
            return true;
        }
        const float at=op::At(HavokHalf()),top=op::kY+op::kSlab.y,y=top+op::kDrop+op::kBox.y;
        for(int k=0;k<op::kCorners;++k) {
            Corner& c=corners[k];
            c.x=c.z=k ? -at : at;
            c.info=op::LandingInfo(collisiongroup::NewGroup());
            c.body[0]=MakeBox(system+kWorldInSystem,op::kSlab,c.x,op::kY,c.z,op::SlabInfo(),true);
            c.body[1]=MakeBox(system+kWorldInSystem,op::kBox,c.x-op::kAside,y,c.z,c.info,false);
            c.body[2]=MakeBox(system+kWorldInSystem,op::kBox,c.x+op::kAside,y,c.z,op::PassingInfo(),false);
        }
        ticks=0;
        return false;
    }
    if(++ticks<op::kTicks)return false;
    for(int k=0;k<op::kCorners;++k)Say(k);
    StreamWorldOuterOver();
    return true;
}
}  // namespace crew
