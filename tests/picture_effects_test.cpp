// Offline verification of recording math and lifetime, including the
// existing ring preparation implementation. No native game is loaded.
#include "picture_effects_logic.h"
#include <cstdio>
#include <limits>

namespace {
using namespace crew::picture::effects;
namespace ring=crew::particle_ring;
constexpr Window w{7,19,0.f};
int checks=0,bad=0;
void Check(bool ok,const char* message) {
    ++checks;if(!ok){++bad;std::printf("FAIL %s\n",message);}
}

void Sequence() {
    ring::Emitter e{};
    std::array<Entry,4> live{};
    std::array<Snapshot,4> output{};
    e.capacity=e.room=4;e.entries=live.data();e.out=output.data();
    e.count=4;e.frames=2;e.drag=.9f;e.acceleration[1]=-.03125f;
    for(auto& p:live) {
        p.remaining=100;p.velocity[0]=1.123f;p.velocity[1]=.77f;
        p.draw.position[2]=-0.f;p.draw.position[3]=1.f;p.draw.size=.4f;
        p.draw.color[0]=.2f;p.draw.phase=.1f;p.deltaAngle=.12f;
    }
    Ordinary captured;
    for(unsigned i=0;i<10;++i) {
        const auto previous=live;
        ring::Update(e);
        ring::Prepare(e);
        const auto original=output;
        Window frame=w;frame.epoch+=i;frame.tick+=i;
        Check(captured.Copy(e,frame,Advance::Single),"completed ring captured");
        const auto* first=captured.Project(frame);
        Check(first && first!=e.out,"private output");
        if(!first)return;
        for(unsigned n=0;n<4;++n)for(unsigned k=0;k<3;++k)
            Check(std::abs(first[n].position[k]-previous[n].draw.position[k])<1.e-3f,"one-step inverse");
        for(float alpha:{.25f,.75f,.1f,.5f,1.f}) {
            frame.alpha=alpha;
            const auto* shown=captured.Project(frame);
            Check(shown==first,"same recording address");
            if(!shown)return;
            const auto x=previous[0].draw.position[0]+alpha*previous[0].velocity[0];
            Check(std::abs(shown[0].position[0]-x)<1.e-3f,"no cumulative motion");
            for(int k=0;k<4;++k)
                Check(!std::memcmp(&shown[k].position[3],&original[k].position[3],sizeof(Snapshot)-12),"other fields untouched");
        }
        Check(!std::memcmp(first,original.data(),sizeof(original)),"bitwise restoration");
        Check(!std::memcmp(output.data(),original.data(),sizeof(original)),"native copy is immutable");
    }
}

void Wrapping() {
    ring::Emitter e{};
    Entry entries[5]{};Snapshot out[5]{};
    e.entries=entries;e.out=out;e.count=e.capacity=e.room=5;e.first=3;e.drag=0.f;
    for(unsigned i=0;i<5;++i) {
        entries[i].draw.position[0]=10.f*float(i);
        entries[i].velocity[0]=float(i+1);entries[i].remaining=8;
    }
    entries[4].remaining=0;entries[1].remaining=UINT32_MAX;
    ring::Prepare(e);
    Ordinary copy;
    Check(e.written==3 && copy.Copy(e,w,Advance::Single) && copy.Live()==5 && copy.Count()==3,"wrapped live subset");
    entries[3].velocity[0]=49.f;  // cannot be observed after recording
    const auto* image=copy.Project(w);
    Check(image && image[0].position[0]==26.f && image[1].position[0]==-1.f && image[2].position[0]==17.f,
          "negative lifetimes removed and zero drag uses the end velocity");
    Check(!copy.Project({8,w.tick,0.f}) && !copy.Project({w.epoch,20,0.f}),"refuse another tick or binding");
    Check(copy.Copy(e,w,Advance::Unknown) && !std::memcmp(copy.Project(w),out,e.written*sizeof(Snapshot)),
          "ambiguous lifetime holds current state");
    e.repeats=1;
    Check(copy.Copy(e,w,Advance::Single) && !std::memcmp(copy.Project(w),out,e.written*sizeof(Snapshot)),"no pre-roll inverse");
    e.repeats=0;
    out[2].position[0]+=1.f;
    Snapshot keep[5];std::memcpy(keep,out,sizeof(keep));
    Check(!copy.Copy(e,w,Advance::Single) && !copy.Project(w) && !copy.Count(),"partial match refuses whole core");
    Check(!std::memcmp(keep,out,sizeof(keep)),"failed observation never writes the native copy");
    ring::Prepare(e);++e.written;
    Check(!copy.Copy(e,w,Advance::Single),"stale length");
    e.written=3;e.count=0;Check(!copy.Copy(e,w,Advance::Single),"empty live ring cannot reuse an old count");
    e.count=5;e.out=reinterpret_cast<Snapshot*>(entries);
    Check(!copy.Copy(e,w,Advance::Single),"overlap rejected");
    e.out=out;e.first=e.capacity;Check(!copy.Copy(e,w,Advance::Single),"invalid first");
}

void LinesAndLimits() {
    Line live[2]{};End ends[4]{};
    live[0].remaining=2;live[1].remaining=0;
    live[0].ends[0].position[0]=6.f;live[0].ends[1].position[0]=4.f;
    live[0].velocity[0]=1.f;
    std::memcpy(ends,live[0].ends,sizeof(End)*2);
    Lines source{live,2,2,1,ends,4,2,.5f,{}};
    LinesPicture picture;
    Check(picture.Copy(source,w,Advance::Single) && picture.Count()==2,"two recorded ends per surviving line");
    const End* line=picture.Project(w);
    Check(line && line[0].position[0]==4.f && line[1].position[0]==4.f,"fixed endpoint has no velocity");
    ends[1].position[1]+=3.f;
    Check(!picture.Copy(source,w,Advance::Single),"endpoint mismatch");
    source.written=1;
    Check(!picture.Copy(source,w,Advance::Single),"incomplete line");
    const float a[3]{},v[]={30,40,0},huge[]={30,40,1},nan[]={0,(std::numeric_limits<float>::quiet_NaN)(),1};
    Check(Displacement(v,a,1.f)[0]==30.f && Displacement(huge,a,1.f)==XYZ{},"norm limit");
    Check(Displacement(nan,a,1.f)==XYZ{} && Displacement(v,nan,1.f)==XYZ{},"non-finite rejected");
    Check(Displacement(v,a,1.e-4f)[1]==40.f && Displacement(v,a,-1.f)[1]==-40.f,"small and signed drag");
}

void Timelines() {
    crew::snapshot::SnapshotHeader a{},b{};a.tick=10;b.tick=11;
    Check(Window::Borrow({},1).epoch==0,"no second snapshot on a miss");
    Check(Window::Select(b,&a,7,.25f).alpha==.25f,"consecutive steps");
    Check(Window::Select(b,nullptr,7,.1f).alpha==1.f,"first frame");
    b.tick=13;Check(Window::Select(b,&a,7,0).alpha==1.f,"gap");
    b.tick=11;b.cutAll=1;Check(Window::Select(b,&a,7,0).alpha==1.f,"camera cut");
    b.cutAll=0;b.origin[2]=50.;Check(Window::Select(b,&a,7,0).alpha==1.f,"origin shift");
}
}

int main() {
    Sequence();Wrapping();LinesAndLimits();Timelines();
    std::printf("picture effects: %d/%d checks passed\n",checks-bad,checks);
    return bad?1:0;
}
