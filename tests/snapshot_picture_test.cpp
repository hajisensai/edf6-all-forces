// src/snapshot_picture.h: the blended bones are the two steps' at the moment asked for (births, cuts and moved origins
// apart), the packets are sorted and complete, and a frame made beside a busy simulation is the same frame.
#include "snapshot_picture.h"
#include "worker_pool.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace {
using namespace crew::snapshot;
int failures=0;
void Expect(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
constexpr std::uint32_t kBones=40;
// Object i at step t stands at x = i*2 + t*0.5 ahead of the camera; bone b is b*0.05 up.
void Step(SnapshotBuffer& buffer,std::uint32_t t,std::uint32_t objects,double origin=0) {
    buffer.Begin();
    SnapshotWriter w(buffer);
    auto* cam=w.Reserve<CameraRow>(Section::Cameras,1);
    *cam={};
    cam->world[0]=cam->world[5]=cam->world[10]=cam->world[15]=1.f;
    cam->world[14]=-static_cast<float>(origin);
    cam->fov=1.f;
    auto* roots=w.Reserve<RootRow>(Section::Roots,objects);
    auto* bones=w.Reserve<BoneRow>(Section::Poses,objects*kBones);
    for(std::uint32_t i=0;i<objects;++i) {
        auto& r=roots[i];
        r={};
        r.id={i,1};r.parts=1;r.meshRow=i%5;
        if(i==3 && t==2)r.id.generation=2;          // another object under the same slot
        if(i==4 && t==2)r.flags=kCut;
        r.poseOffset=i*kBones;r.poseCount=kBones;
        const float x=static_cast<float>(i%50)*2.f-50.f+static_cast<float>(t)*0.5f;
        const float z=100.f+static_cast<float>(i/50)*4.f-static_cast<float>(origin);
        r.centre[0]=x;r.centre[1]=1.f;r.centre[2]=z;r.radius=1.f;
        for(std::uint32_t b=0;b<kBones;++b) {
            const float m[12]={1,0,0,0,1,0,0,0,1,x,static_cast<float>(b)*0.05f,z};
            std::memcpy(bones[i*kBones+b].m,m,sizeof m);
        }
    }
    SnapshotHeader h;
    h.tick=t;h.qpc=t*1000;h.origin[2]=origin;
    buffer.Publish(h);
}
void Blends() {
    SnapshotBuffer b;
    Step(b,1,200);
    Step(b,2,200,64.0);                             // the world's origin moved 64 ahead between them
    const auto v=b.Acquire(1250);
    Picture p;
    Expect(p.Make(v),"no fault");
    const auto& n=p.Counts();
    Expect(n.roots==200 && n.visible>100 && n.blended==n.visible-2,"all pair but the reborn and the cut one");
    bool right=true;
    const auto* rows=v.cur->Data<RootRow>(Section::Roots);
    const auto* cur=v.cur->Data<BoneRow>(Section::Poses);
    std::vector<bool> drawn(200);
    for(const auto& d:p.Packets()) {
        drawn[d.source]=true;
        const bool asIs=d.source==3 || d.source==4;
        for(std::uint32_t k=0;k<kBones;++k) {
            const auto& got=p.Bones()[d.pose+k];
            const auto& at=cur[rows[d.source].poseOffset+k];
            right&=std::fabs(got.m[9]-(at.m[9]-(asIs ? 0.f : 0.375f)))<1e-3f && std::fabs(got.m[11]-at.m[11])<1e-3f &&
                   got.m[0]==1.f && std::fabs(got.m[10]-at.m[10])<1e-5f;
        }
    }
    Expect(right,"a quarter of the way: every bone there, in the new origin");
    Expect(drawn[3] && drawn[4],"the unpaired ones drawn as they are");
    std::uint32_t last=0,total=0;
    bool sorted=true;
    for(const auto& d:p.Packets()){sorted&=d.key>=last;last=d.key;}
    for(const auto& g:p.Groups())total+=g.count;
    Expect(sorted && total==n.packets && n.packets && p.Instances().size()==n.packets,"sorted, every packet in one group");
}

void SceneryMoves() {
    SnapshotBuffer b;
    Picture p(128);
    Step(b,1,20);
    Expect(p.Make(b.Acquire(1000)),"first frame with scenery");
    std::vector<float> locations(128);
    unsigned before=0,after=0;
    for(const auto& i:p.Instances())if(i.source&kScenery) {
        locations[i.source&~kScenery]=i.world[11];++before;
    }
    // Render across a skipped step. Cached scenery is in the previous
    // picture's coordinate system, not necessarily that of view.prev.
    Step(b,2,20,64.0);
    Step(b,3,20,8192.0);
    Expect(p.Make(b.Acquire(3000)),"second picture after two origin changes");
    bool same=true;
    for(const auto& i:p.Instances())if(i.source&kScenery) {
        same&=std::fabs(i.world[11]+8192.f-locations[i.source&~kScenery])<.002f;
        ++after;
    }
    Expect(before && after==before && same,"scenery stays in world space over skipped frames");
    b.Release();b.Clear();
    Expect(p.Make(b.Acquire(3000)) && p.Bones().empty() && p.Instances().empty() &&
           p.Packets().empty() && p.Groups().empty(),"a cleared scene exposes no previous render data");
}

struct Busy { std::atomic<bool> stop{false}; };
void Work(void* ctx,std::uint32_t begin,std::uint32_t end) noexcept {
    volatile float x=1.f;
    for(auto i=begin;i<end && !static_cast<Busy*>(ctx)->stop.load();++i)for(int k=0;k<2000;++k)x=x*1.0001f;
}
DWORD WINAPI Simulation(void* p) {
    while(!static_cast<Busy*>(p)->stop.load())crew::workers::ParallelFor(crew::workers::Lane::Sim,4096,8,&Work,p);
    return 0;
}
double Ms(std::int64_t t) {
    LARGE_INTEGER f;QueryPerformanceFrequency(&f);
    return 1000.0*static_cast<double>(t)/static_cast<double>(f.QuadPart);
}
void Beside() {
    SnapshotBuffer b;
    Step(b,1,1600);Step(b,2,1600);
    const auto v=b.Acquire(1500);
    Picture alone(4700),beside(4700);
    alone.Make(v);
    Busy busy;
    const HANDLE t=CreateThread(nullptr,0,&Simulation,&busy,0,nullptr);
    std::vector<double> own;
    bool same=true;
    for(int i=0;i<300;++i) {
        LARGE_INTEGER t0;QueryPerformanceCounter(&t0);
        same&=beside.Make(v);
        own.push_back(Ms(beside.Times().packed-t0.QuadPart));
        same&=beside.Bones().size()==alone.Bones().size() && beside.Packets().size()==alone.Packets().size() &&
              !std::memcmp(beside.Bones().data(),alone.Bones().data(),alone.Bones().size()*sizeof(BoneRow)) &&
              !std::memcmp(beside.Instances().data(),alone.Instances().data(),alone.Instances().size()*sizeof(Instance));
    }
    busy.stop.store(true);
    WaitForSingleObject(t,INFINITE);
    CloseHandle(t);
    Expect(same,"300 frames beside a busy simulation: bit for bit the same");
    std::sort(own.begin(),own.end());
    // For the record only: how long it takes depends on what else the machine does.
    std::printf("beside a full pool: %u roots, %u visible, %u bones, %u packets, %u groups: p50 %.2f ms, p95 %.2f ms\n",
        beside.Counts().roots,beside.Counts().visible,beside.Counts().bones,beside.Counts().packets,beside.Counts().groups,own[150],own[285]);
}
}  // namespace

int main() {
    Blends();
    SceneryMoves();
    Beside();
    crew::workers::Shutdown();
    if(failures){std::printf("snapshot picture: %d failure(s)\n",failures);return 1;}
    std::printf("snapshot picture: ok\n");
    return 0;
}
