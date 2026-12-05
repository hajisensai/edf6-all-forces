#include "ground_scorch.h"
#include "ground_scorch_runtime.h"
#include "terrain_destruct.h"
#include "heli.h"
#include <cstdio>
#include <cstdlib>

static unsigned raySamples=0;
bool crew::ScorchGroundAt(float,float top,float,float bottom,float* y) noexcept {
    ++raySamples;
    *y=0.f;return top>=0.f && bottom<=0.f;
}

namespace {
using crew::scorch::Field;
using crew::scorch::TileKey;
using Patch=crew::scars::Patch;
using Scene=std::map<TileKey,std::shared_ptr<const Patch>>;
void Check(bool condition,const char* why) {
    if(!condition){std::fprintf(stderr,"ground_scorch: %s\n",why);std::exit(1);}
}
unsigned Publish(Field& field,Scene& scene) {
    TileKey key{};
    std::shared_ptr<const Patch> patch;
    unsigned changed=0;
    while(field.PopDirty(key,patch)) {
        ++changed;
        if(!patch){scene.erase(key);continue;}
        Check(!patch->vertices.empty() && patch->vertices.size()<=64*5,"tile vertex budget");
        Check(!patch->indices.empty() && patch->indices.size()<=64*12,"tile face budget");
        for(const auto i:patch->indices)Check(i<patch->vertices.size(),"indices in bounds");
        for(const auto& v:patch->vertices)Check(std::signbit(v.depth),"signed sampled-surface depth, including zero");
        scene[key]=patch;
        Check(scene.size()<=Field::kMaxTiles,"consumer never has more than the tile budget");
    }
    return changed;
}
bool Hits(const Scene& scene,float x,float z) {
    for(const auto& tile:scene) {
        const auto& p=*tile.second;
        for(std::size_t start=0;start<p.vertices.size();start+=5) {
            const auto& a=p.vertices[start];const auto& b=p.vertices[start+3];
            if(x>=a.xyz[0] && x<=b.xyz[0] && z>=a.xyz[2] && z<=b.xyz[2])return true;
        }
    }
    return false;
}
}

int main() {
    Field field;Scene view;
    const float c[3]={-0.25f,1.0f,0.25f};
    auto plane=[](float x,float z,float* y){*y=1.f+0.1f*x+0.2f*z;return true;};
    for(float radius:{0.125f,1.f,3.5f,4.25f,41.5f,12288.f}) {
        std::vector<std::pair<float,float>> expected,actual;
        Field::SamplePoints(c,radius,[&](float x,float z){expected.emplace_back(x,z);});
        field.Stamp(c,radius,[&](float x,float z,float*){actual.emplace_back(x,z);return false;});
        Check(expected==actual && !actual.empty() && actual.size()<=81,"stable bounded probes");
    }
    Check(field.TileCount()==0 && field.Level()==0 && Publish(field,view)==0,"all-miss read pass is inert");
    field.Stamp(c,2.f,plane);
    Check(Publish(field,view)>0 && Hits(view,c[0],c[2]),"negative coordinates, mark reaches impact");
    for(const auto& tile:view)for(const auto& v:tile.second->vertices) {
        float y;plane(v.xyz[0],v.xyz[2],&y);Check(std::abs(v.xyz[1]-y)<0.0001f,"matches sampled slope");
    }
    const float bridge[3]={c[0],12.f,c[2]};
    field.Stamp(bridge,2.f,[](float,float,float* y){*y=12.f;return true;});
    Publish(field,view);
    bool low=false,high=false;
    for(const auto& tile:view) {
        low|=tile.second->hi[1]<3.f;
        high|=tile.second->lo[1]==12.f;
    }
    Check(low && high,"burning the bridge also keeps the burn on the ground beneath");
    const auto size=field.TileCount();
    for(int shot=0;shot<1000;++shot)field.Stamp(c,2.f,plane);
    Check(field.TileCount()==size && Publish(field,view)==0,"identical bombardment has no extra work for renderer");
    const float air[3]={9000,200,9000};
    field.Stamp(air,10.f,[](float,float,float* y){*y=0;return true;});
    Check(Publish(field,view)==0,"air burst out of reach adds nothing");
    auto flat=[](float,float,float* y){*y=0.f;return true;};
    for(int n=0;n<500;++n){
        const float centre[3]={100.f+n*4.5f,0,0.25f};
        field.Stamp(centre,0.5f,flat);
        Check(field.TileCount()<=Field::kMaxTiles,"CPU tile budget");
        if(n%5==0)Publish(field,view);
    }
    Publish(field,view);
    Check(field.Level()>0,"storage pressure coarsened bins");
    Check(Hits(view,c[0],c[2]) && Hits(view,100.f,0.25f),"oldest areas still represented");
    Check(Hits(view,100.f+499.f*4.5f,0.25f),"newest mark still represented");
    field.Clear();Publish(field,view);
    Check(view.empty() && !field.TileCount() && field.Level()==0,"mission reset removes all published marks");
    // The actual native FX callback -> game tick -> renderer registry, without a dig file or any dig event.
    float identity[16]{};identity[0]=identity[5]=identity[10]=identity[15]=1.f;
    const crew::scars::Frustum frustum(identity,identity);
    auto drawn=[&](){crew::scars::Visible out;crew::scorch::AppendVisible(frustum,out);return out;};
    const float contact[3]={0.f,0.1f,0.1f},airburst[3]={0.f,3.f,0.1f};
    crew::scorch::Scene(true);
    crew::QueueGroundScorch(airburst,20.f);crew::scorch::Tick();
    Check(drawn().empty(),"a large airburst does not stamp the map below");
    for(int i=0;i<1000;++i)crew::QueueGroundScorch(contact,3.f);
    for(int i=0;i<50;++i){
        const auto before=raySamples;crew::scorch::Tick();
        Check(raySamples-before<=24,"contact and sampling stay within the per-frame query count");
    }
    const auto painted=drawn();Check(!painted.empty(),"contact blast paints without excavation");
    crew::scorch::Tick();Check(drawn()==painted,"ordinary ticks retain the same immutable patches");
    crew::scorch::Scene(false);crew::QueueGroundScorch(contact,3.f);crew::scorch::Tick();
    Check(drawn().empty(),"leaving clears the mission and ignores late FX");
    std::puts("ground_scorch: ok");
}
