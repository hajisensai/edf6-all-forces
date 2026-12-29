// The stock blast mark kept off the voxel buildings (src/voxel_mark.h): where it is kept off and where not, which soots go when one
// comes, and the hook itself over an image with the game's five calls in it.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "voxel_mark.h"
#include "gpufx/gpufx_shapes.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace crew {
unsigned char* image=nullptr;
void Log(const char* format,...) noexcept { va_list a;va_start(a,format);std::vprintf(format,a);va_end(a);std::printf("\n"); }
}
using namespace crew;
using namespace crew::voxel;
namespace {
int failed=0,checks=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failed;std::printf("FAIL %s\n",what);} }

constexpr Origin::Box kBlock{{-10,-1,-4},{10,12,4},-256};               // 20 x 8 m, 0 .. 12 m high on a skirt of 1 m
int made=0;
float madeSize=0,madeDeep=0;
void __fastcall Stock(void*,const float*,const float*,const float*,const float*,float size,float,float deep) { ++made;madeSize=size;madeDeep=deep; }

constexpr std::size_t kSites[]={0x23CAFB,0x25DCE2,0x2E713C,0x2E7A0E,0x2E7C35},kMark=0x2E7290;
void CallTo(std::size_t site,std::size_t to) {
    const std::int32_t way=static_cast<std::int32_t>(to)-static_cast<std::int32_t>(site+5);
    image[site]=0xE8;
    std::memcpy(image+site+1,&way,4);
}
const unsigned char* Target(std::size_t site) { std::int32_t way=0;std::memcpy(&way,image+site+1,4);return image+site+5+way; }

void Logic() {
    Pose pose;pose.position[0]=100;pose.position[1]=5;pose.position[2]=-40;
    pose.rotation[1]=0.70710678f;pose.rotation[3]=0.70710678f;           // a quarter turn: 8 m wide along x now
    const MarkBox b=MarkBoxOf(7,pose,kBlock);
    const auto gap=[&](float x,float y,float z) { const float p[3]={x,y,z};return MarkGap(b,p); };
    Check(b.high[1]==12 && b.low[1]==-1,"the building's box as its origin has it");
    Check(gap(100,8,-40)==0,"inside");
    Check(std::fabs(gap(106,8,-40)-2)<1e-3f,"2 m before the wall that was the front till it was turned");
    Check(std::fabs(gap(100,8,-27)-3)<1e-3f,"3 m off its end");
    Check(std::fabs(gap(100,20,-40)-3)<1e-3f,"3 m over its roof");
    float w[3];
    const float wall[3]={0,0.2f,-2},floor[3]={0.1f,1,0},none[3]{};
    Check(WallOf(wall,w) && std::fabs(w[0]*w[0]+w[1]*w[1]+w[2]*w[2]-1)<1e-5f && w[2]<-0.9f,"a wall's normal, of unit length");
    Check(!WallOf(floor,w) && !WallOf(none,w),"a floor cracks no wall, nor does no way at all");
    std::vector<SootAt> all;
    for(std::uint32_t k=0;k<kMostSoots;++k){SootAt s;s.handle=k+1;s.at[0]=20.0f*k;s.radius=4;all.push_back(s);}
    const float beside[3]={41,0,0},apart[3]={500,0,0};
    auto go=MakeRoom(all,beside,4);
    Check(go.size()==1 && go[0].handle==3 && all.size()==kMostSoots-1,"the one it covers goes, no other");
    all.push_back({9,{41,0,0},4});
    go=MakeRoom(all,apart,4);
    Check(go.size()==1 && go[0].handle==1,"no room: the oldest goes");
    go=MakeRoom(all,beside,1);
    Check(go.empty(),"a small one does not take a big one with it");
}

void Hook() {
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x300000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    if(!image){Check(false,"memory for the image");return;}
    for(const std::size_t s:kSites)CallTo(s,kMark);
    const unsigned char jump[6]={0xFF,0x25,0,0,0,0};
    std::memcpy(image+kMark,jump,6);
    void* const to=reinterpret_cast<void*>(&Stock);
    std::memcpy(image+kMark+6,&to,8);
    CallTo(kSites[4],kMark+16);                  // one is another's
    Check(!InstallMarks(),"not what it was written for");
    for(int k=0;k<4;++k)Check(Target(kSites[k])==image+kMark,"and then none is touched");
    CallTo(kSites[4],kMark);
    Check(InstallMarks(),"installed");
    using Fn=void(__fastcall*)(void*,const float*,const float*,const float*,const float*,float,float,float);
    gpufx::shapes::SetEnabled(true);
    const float wall[4]={0,0,1,0},colour[4]{};
    const auto blast=[&](std::size_t site,float x,float y,float z,float size) {
        const float at[4]={x,y,z,1};
        made=0;
        reinterpret_cast<Fn>(const_cast<unsigned char*>(Target(site)))(nullptr,at,wall,colour,colour,size,1,0.5f);
        return made;
    };
    MarksOn(true);
    Check(blast(kSites[0],0,5,6,3)==1 && madeSize==3 && madeDeep==0.5f,"no building: the stock's, with all it was given");
    MarkBoxIn(MarkBoxOf(7,Pose{},kBlock));
    for(const std::size_t s:kSites)Check(Target(s)!=image+kMark && blast(s,0,5,6,3)==0,"each of the five is kept off a building near");
    Check(gpufx::shapes::LiveCount()==1,"one soot for five in one place");
    Check(blast(kSites[2],0,5,30,3)==1,"a blast in the open keeps its mark");
    Check(blast(kSites[2],0,0.1f,7.9f,3)==0,"the ground before the wall is the building's too");
    MarksOn(false);
    Check(blast(kSites[2],0,5,6,3)==1,"buildings that do not break by voxels keep the stock's");
    MarksOn(true);
    const float far_[3]={1000,0,0};
    MarkShift(far_);
    Check(blast(kSites[2],0,5,6,3)==1 && blast(kSites[2],1000,5,6,3)==0,"the origin moved: so did the buildings");
    MarkOut(7);
    Check(blast(kSites[2],1000,5,6,3)==1,"streamed out");
    MarkClear();
    Check(gpufx::shapes::LiveCount()==0,"the mission's end takes the soot");
}
}  // namespace
void Sights() {
    SootSight s;
    Check(!s.Tell(1,1) && !s.Tell(5000,0) && !s.Tell(100,100) && !s.Tell(60,60),"a view without ids here and there is not said");
    Check(s.views==5161 && s.blind==161,"but counted");
    SootSight none;
    int told=0;
    for(int i=0;i<600;++i)told+=none.Tell(1,1);
    Check(told==1,"none anywhere is, once");
    SootSight half;
    told=0;
    for(int i=0;i<600;++i)told+=half.Tell(2,1);
    Check(told==1,"nor is every other");
}
namespace {
// The same place without its soot, for the picture it is held against: no other shape goes with it, and it is there again after.
void Hidden() {
    using namespace crew::gpufx;
    using namespace crew::gpufx::shapes;
    SetEnabled(true);Clear();
    Soot s{};s.env={10.0f,0.0f,0.0f};
    GlowSphere g{};g.env={10.0f,0.0f,0.0f};
    Spawn(s);Spawn(g);
    const auto seen=[](std::size_t* others) { std::vector<ShapePrim> v;Step(0.01f);Take(v);std::size_t n=0;for(const ShapePrim& p:v)n+=p.type==static_cast<std::uint32_t>(ShapeType::soot);*others=v.size()-n;return n; };
    std::size_t with=0,without=0;
    Check(seen(&with)==1 && with>0,"soot and a glow");
    MarkShown(false);
    Check(seen(&without)==0 && without==with,"the soot alone is not drawn");
    MarkShown(true);
    Check(seen(&with)==1,"it is there again");
    MarkShown(false);Clear();Spawn(s);
    Check(seen(&with)==1,"the next mission begins with it drawn");
    Clear();
}
}
int main() {
    Sights();Logic();Hook();Hidden();
    std::printf("voxel_mark: %d checks, %d failed\n",checks,failed);
    return failed ? 1 : 0;
}
