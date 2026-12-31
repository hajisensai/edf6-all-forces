// Exercise the simulation/projection boundary without a game, renderer
// or resource pointers. Never dereference the camera or player tokens.
#include "picture_draw_inputs.h"
#include "picture_inset_logic.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <thread>

namespace {
using namespace crew;
using namespace picture::draw;
unsigned tests=0;
void Check(bool ok,const char* what) {
    ++tests;
    if(!ok){std::printf("FAIL %s\n",what);std::exit(1);}
}
constexpr float basis[]={1,0,0,0,0,1,0,0,0,0,1,0,1,2,3,1};
void Recoil() {
    int player[4]{};
    Player live[4]{};
    for(unsigned i=0;i<4;++i) {
        live[i].human=&player[i];
        gunshake::Hit(live[i].shake,i%2?125.f:32.f,1.f,1.);
    }
    ShakeFrame frame;
    frame.Capture(1,live,63,1.5f,false);
    const auto previous=frame;
    for(auto& p:live)p={};
    float first[16]{},output[16]{};
    for(unsigned i=0;i<4;++i)for(float alpha:{.2f,.8f,.2f}) {
        Check(frame.Apply(1,&player[i],.57f,alpha,basis,output),"frozen impulse");
        auto sample=previous.actors[i].shake;
        gunshake::Advance(sample,(62.+alpha)/60.);
        float expected[16]{};
        Check(gunshake::Apply(basis,gunshake::Now(sample),1.5f*gunshake::SightGain(.57f),expected),"reference");
        for(unsigned j=0;j<16;++j)
            Check(std::fabs(expected[j]-output[j])<1.e-6f,"same state as the unsplit trajectory");
        if(alpha==.2f)std::memcpy(first,output,sizeof(first));
        else Check(std::memcmp(first,output,sizeof(first))!=0,"fractional projection changes the pose");
        Check(!live[i].human && !live[i].shake.live,"no feedback to the simulation");
    }
    Check(!frame.Apply(0,&player[0],.57f,.1f,basis,output) &&
          !frame.Apply(2,&player[0],.57f,.1f,basis,output),"require current recording");
    Check(!frame.Apply(1,nullptr,.57f,1,basis,output) &&
          !frame.Apply(1,&player[1],.57f,std::numeric_limits<float>::quiet_NaN(),basis,output),"no invalid input");
    frame.Capture(2,live,63,1.5f,false);
    Check(!frame.Apply(2,&player[0],.57f,1,basis,output),"same step still refreshes the window");
    live[0]=previous.actors[0];
    frame.Capture(3,live,63,1.5f,true);
    Check(!frame.Apply(3,&player[0],.57f,1,basis,output),"map owns view");
}

void Eyes() {
    const float old[]{0.f,2.f,3.f},now[]{3.f,2.f,3.f},jump[]{103.f,2.f,3.f};
    const float extent=EyeExtent(old,now,2.f);
    Check(extent==5.f && EyeExtent(now,jump,2.f)==12.f,"model-space half-extent expands then caps on a cut");
    Check(EyeExtent(nullptr,now,2.f)==2.f && EyeExtent(now,now,2.f)==2.f,"one valid sample");
    for(unsigned i=0;i<=100;++i) {
        const float f=float(i)/100.f;
        for(int j=0;j<3;++j)Check(std::fabs(now[j]-(old[j]+f*(now[j]-old[j])))<=extent,"eye inside");
    }
    const float diagonal[]{2.f,4.f,4.f};
    Check(EyeExtent(old,diagonal,2.f)==5.f,"diagonal motion is included");
}
void Camera() {
    int actor=0,owner=0,other=0;
    CameraInput source;
    float matrix[16]{};
    source.Capture(9,7,&owner,&actor,true,matrix);
    matrix[5]=.5f;
    Check(source.Matches(9,&owner) && !source.Matches(9,&other) && !source.Matches(8,&owner),"camera binding lifetime");
    Check(source.SameOwner(7,&owner,&actor) && !source.SameOwner(8,&owner,&actor)
          && !source.SameOwner(7,&owner,&other),"never credit another camera, mission or player");
    source.stats.Observe(source.reference,matrix);
    source.stats.Observe(source.reference,source.reference);
    unsigned total=4,different=2;float worst=.2f;
    source.stats.Drain(total,different,worst);
    Check(total==6 && different==3 && worst==.5f,"window transfers probe results");
    source.stats.Drain(total,different,worst);
    Check(total==6 && different==3 && worst==.5f,"no duplicate probe reports");
}
void Inset() {
    int primary=0,alias=0,control=0,other=0;
    LensBinding owner{},copy{};
    InsetRequest request{};
    request.epoch=12;request.step=700;request.scopeStep=700;
    request.realSlot=&owner;request.shadowSlot=&copy;
    request.width=1920;request.height=1080;request.mainField=scopepip::kBaseFov;
    request.scopeField=scopepip::ScopeFov(8);
    request.mainCamera=request.scopeCamera=&primary;
    request.recorder.stamp=700;
    request.recorder.field=.9f;request.recorder.share={.5f,.25f,.25f,.25f};
    std::memcpy(request.recorder.world,basis,sizeof(basis));
    unsigned creates=0;
    auto acquire=[&](const int*) noexcept {++creates;return LensBinding{&alias,&control};};
    InsetPlan plan{};
    Check(plan.Prepare(request,acquire) && plan.kind==InsetKind::Scope,"one exclusive acquisition, lens takes priority");
    const float radius=scopepip::LensRadius(1920,1080);
    Check(plan.rect[2]==scopepip::LensViewSide(radius) && plan.rect[2]==plan.rect[3] &&
          std::fabs(plan.field-scopepip::LensViewFov(1080,radius,request.scopeField))<1.e-6f,"same optical geometry");
    Check(!plan.Attach(12,&primary,owner),"never arm the true slot");
    for(int i=0;i<3;++i) {
        Check(plan.Attach(12,&primary,copy) && copy.shadow==&alias && copy.control==&control,"bind private slot");
        Check(!plan.Attach(12,&primary,copy),"do not replace a claimed slot");
        Check(!plan.Detach(13,copy) && plan.Detach(12,copy) && !copy.shadow && !copy.control,"only the matching window can clear");
        Check(!owner.shadow && !owner.control && creates==1,"the native owner and factory stay out of projection");
    }
    Check(!plan.Attach(13,&primary,copy) && !plan.Attach(12,&other,copy),"stale or foreign main view");
    copy={&other,&control};
    Check(!plan.Detach(12,copy) && copy.shadow==&other,"never clear another camera");
    request.scopeStep=695;request.x=16;request.y=32;
    Check(plan.Prepare(request,acquire) && plan.kind==InsetKind::Recorder,"fresh recorder, expired lens");
    request.recorder.world[12]=100;request.recorder.share.w=.1f;
    Check(plan.rect[0]==976 && plan.rect[1]==302 && plan.rect[2]==480 && plan.rect[3]==270 &&
          plan.world[12]==1 && plan.share.w==.25f,"inset transform, offsets and share are frozen");
    request.paused=true;
    Check(!plan.Prepare(request,acquire) && plan.kind==InsetKind::None && creates==2,"pause clears old plan");
    request.paused=false;request.split=true;
    Check(!plan.Prepare(request,acquire) && creates==2,"never replace a split player");
    request.split=false;
    request.shadowSlot=request.realSlot;
    Check(!plan.Prepare(request,acquire) && creates==2,"never treat the owning viewport as a copy");
    request.shadowSlot=&copy;
    Check(!plan.Prepare(request,[](const int*) noexcept {return LensBinding{};}) && !plan.binding.shadow,
          "a pending viewport is not a lease");
    request.recorder.share.x=std::numeric_limits<float>::quiet_NaN();
    Check(!plan.Prepare(request,acquire) && creates==2,"no malformed request reaches creation");
}

void Bench() {
    int person=0,other=0;
    BenchFeed samples;
    BenchView result{};
    const auto target=samples.Capture(&person,34,3);
    Check(!samples.Take(&person,3,result),"no initial sample");
    samples.Publish(target,basis);
    Check(samples.Take(&person,3,result) && result.target.frame==34 &&
          std::memcmp(basis,result.matrix,sizeof(basis))==0,"recover projected camera");
    Check(!samples.Take(&person,3,result),"consume once");
    samples.Publish(target,basis);
    Check(!samples.Take(&other,3,result),"wrong player");
    samples.Publish(target,basis);
    Check(!samples.Take(&person,4,result),"wrong experiment");
    samples.Clear();
    samples.Publish(target,basis);
    Check(!samples.Take(&person,3,result),"late submission from a retired burst");
    auto current=samples.Capture(&person,0,3);
    std::atomic<bool> done{false};
    std::thread writer([&](){
        for(unsigned i=1;i<=3000;++i){
            float pose[16]{};
            for(auto& value:pose)value=float(i);
            current.frame=i;
            samples.Publish(current,pose);
        }
        done.store(true,std::memory_order_release);
    });
    std::uint64_t last=0;
    const auto read=[&]() {
        if(!samples.Take(&person,3,result))return;
        Check(result.target.frame>last,"monotone frame handoff");
        last=result.target.frame;
        for(float value:result.matrix)Check(value==float(last),"untorn projection");
    };
    while(!done.load(std::memory_order_acquire))read();
    writer.join();read();
    Check(last==3000,"the final published sample is visible");
}
}
int main() {
    Recoil();Eyes();Camera();Inset();Bench();
    std::printf("picture draw inputs: %u checks passed\n",tests);
}
