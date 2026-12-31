// Exercise the recording/painting interface with the native offsets, no game or GPU.
#include "picture_rounds_logic.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <thread>
#include <vector>

namespace {
using namespace crew::picture::rounds;
unsigned checks=0,failures=0;
#define CHECK(test) do {++checks;if(!(test)){++failures;std::printf("%u: %s\n",unsigned(__LINE__),#test);}} while(false)
template<class T> void Put(Byte* at,const T& value) {
    std::memcpy(at,&value,sizeof(T));
}
template<class T> T Get(const Byte* at) {
    T value;
    std::memcpy(&value,at,sizeof(T));return value;
}
const Kind& Type(unsigned vt) {
    for(const auto& k:kinds)if(k.type==vt)return k;
    std::abort();
}
bool OK(const void* p,std::size_t n) noexcept {return p && n;}
bool Close(float a,float b) noexcept {return std::fabs(a-b)<1.e-4f;}
constexpr unsigned rocket=0x17A39A8,beam=0x179F5C8;
struct Shot {
    const Kind& k;
    std::vector<Byte> object,trail[2];
    int control=0;
    explicit Shot(unsigned type) : k(Type(type)),object(k.extent,0) {
        const auto f=Fields(k.route);
        for(unsigned i=0;i<2 && f.strips[i];++i)SetStrip(i,8);
    }
    Byte* Receiver() {return object.data()+k.receiver;}
    Byte* Shadow(Frame& frame,unsigned epoch) {return frame.Shadow(epoch,Receiver(),k.draw);}
    Byte* Header(unsigned i) {return object.data()+Fields(k.route).strips[i];}
    void SetStrip(unsigned i,unsigned n) {
        // Unrelated canaries in w, colour and UV records. Using the
        // live 0x70 stride would leave the private packet immediately.
        trail[i].assign(n*kPointBytes,0xAD);
        for(unsigned j=0;j<n;++j) {
            const float xyz[]={float(10*i+j),float(j*2),float(-int(j))};
            Put(trail[i].data()+j*kPointBytes,xyz);
        }
        auto* b=Header(i);
        Put(b+0x140,std::uint64_t(n));Put(b+0x158,trail[i].data());
        Put(b+0x160,std::uint64_t(n));Put(b+0x168,std::uint64_t(n));
    }
    Input Make(float x,float y=0.f,float z=0.f,float end=10.f) {
        const auto f=Fields(k.route);
        if(f.position) {
            const float p[]={x,y,z,1.f};
            Put(object.data()+f.position,p);
            if(f.endpoint) {
                const float t[]={end,10.f,4.f,1.f};
                Put(object.data()+f.endpoint,t);
            }
        }
        return {&k,object.data(),&control,object.size()};
    }
    Byte* At(Byte* receiver,unsigned offset) const {
        return receiver+(std::ptrdiff_t(offset)-k.receiver);
    }
    float X(Byte* receiver) const {return Get<float>(At(receiver,Fields(k.route).position));}
    Byte* Points(Byte* receiver,unsigned strip) const {
        return Get<Byte*>(At(receiver,Fields(k.route).strips[strip]+0x158));
    }
};
Clock Time(unsigned epoch,unsigned step,bool fresh=true,double origin=0,bool cut=false) {
    return {epoch,step,{origin,0.,0.},fresh,cut};
}
int held=0;
void Hold(const void*) noexcept {++held;}
void Drop(const void*) noexcept {--held;}
void NewAndInterpolation() {
    Shot s(rocket);Frame frame(Hold,Drop);
    Input shot=s.Make(10.f);
    CHECK(frame.Bind(Time(1,1),&shot,1,OK,true));
    CHECK(frame.Stats().moved==0 && !s.Shadow(frame,1));
    CHECK(frame.Draw(1,0.f));
    CHECK(s.X(s.Shadow(frame,1))==10.f && !s.Shadow(frame,2));
    CHECK(!frame.Shadow(1,s.Receiver(),0x123));
    frame.Restore(1);CHECK(!s.Shadow(frame,1));
    shot=s.Make(20.f);
    const auto unchanged=s.object;
    CHECK(frame.Bind(Time(2,2),&shot,1,OK,true));
    CHECK(frame.Stats().moved==1 && held==2);
    for(float a:{0.f,.5f,.2f,.75f,1.f}) {
        CHECK(frame.Draw(2,a));
        auto* o=s.Shadow(frame,2);
        CHECK(o && o!=s.Receiver());
        CHECK(Close(s.X(o),10.f+10.f*a));
        CHECK(Get<float>(s.At(o,0x134C))==1.f);
        for(unsigned n=0;n<2;++n) {
            const auto* data=s.Points(o,n);
            CHECK(data && data!=s.trail[n].data());
            for(unsigned j=0;j<8;++j) {
                const auto* q=data+j*kPointBytes;
                const auto* sample=s.trail[n].data()+j*kPointBytes;
                const float w=j==7 ? 1.f:j==6 ? .5f:0.f;
                CHECK(Close(Get<float>(q),float(10*n+j)+(a-1.f)*10.f*w));
                CHECK(!std::memcmp(q+4,sample+4,kPointBytes-4));
                if(j<=5 || a==1.f)CHECK(!std::memcmp(q,sample,kPointBytes));
            }
        }
    }
    // The stock fade of the first and last colour belongs to the copy.
    auto* q=s.Points(s.Shadow(frame,2),0);
    std::memset(q+0x10,0,16);std::memset(q+7*kPointBytes+0x10,0,16);
    CHECK(s.trail[0][0x10]==0xAD && s.trail[0][7*kPointBytes+0x10]==0xAD);
    frame.Restore(2);CHECK(!frame.Stats().wrong && frame.Stats().sampled==2 && unchanged==s.object);
    frame.Reset();CHECK(held==0);
}
void Ends() {
    const Point shift={{-2.f,8.f,4.f}};
    for(const bool head:{false,true}) {
        Byte bytes[8*kPointBytes]{};
        for(unsigned i=0;i<2;++i) {
            const auto chosen=MovingEnd(8,head,i);
            CHECK(chosen==(head ? i:7-i));
            PlaceEnd(bytes+chosen*kPointBytes,Point{},shift,i?.5f:1.f);
        }
        for(unsigned i=0;i<8;++i) {
            const unsigned age=head?i:7-i;
            CHECK(Get<float>(bytes+i*kPointBytes)==(age==0?-2.f:age==1?-1.f:0.f));
        }
    }
    CHECK(MovingEnd(0,false,0)==0 && MovingEnd(1,false,1)==1);
    static_assert(kPointBytes==0x30 && kPointBytes!=0x70);
}
void Steps() {
    Shot s(rocket);Frame frame;
    auto draw=[&](Clock t,float x,float alpha,float expected,unsigned moved,unsigned jumped) {
        auto m=s.Make(x);
        CHECK(frame.Bind(t,&m,1,OK,true));CHECK(frame.Draw(t.epoch,alpha));
        CHECK(Close(s.X(s.Shadow(frame,t.epoch)),expected));
        CHECK(frame.Stats().moved==moved && frame.Stats().jumped==jumped);
        frame.Restore(t.epoch);
    };
    draw(Time(1,0),0.f,0.f,0.f,0,0);
    draw(Time(2,1),10.f,.2f,2.f,1,0);
    const auto* old=s.trail[0].data();
    s.trail[0].reserve(3000);s.SetStrip(0,6);
    CHECK(s.trail[0].data()!=old);
    draw(Time(3,1,false),10.f,.5f,5.f,1,0);
    draw(Time(4,1,false),10.f,.8f,8.f,1,0);
    draw(Time(5,4),40.f,0.f,30.f,1,0);
    draw(Time(6,8),80.f,.5f,75.f,1,0);
    draw(Time(7,13),130.f,0.f,130.f,0,0);
    draw(Time(8,14),630.f,.5f,630.f,0,1);
    draw(Time(9,15),640.f,.5f,635.f,1,0);
    draw(Time(10,16,true,0,true),650.f,0.f,650.f,0,0);
    draw(Time(11,17,true,1000.),-340.f,.5f,-345.f,1,0);
    int control=0;
    auto m=s.Make(-330.f);m.control=&control;
    CHECK(frame.Bind(Time(12,18,true,1000.),&m,1,OK,true));CHECK(frame.Draw(12,0.f));
    CHECK(!frame.Stats().moved && s.X(s.Shadow(frame,12))==-330.f);
    frame.Restore(12);
    draw(Time(13,0),0.f,.5f,0.f,0,0);
    // The jump allowance uses the previous *single-step* displacement.
    draw(Time(14,1),45.f,.5f,22.5f,1,0);
    draw(Time(15,2),145.f,.5f,95.f,1,0);
    draw(Time(16,3),446.f,.5f,446.f,0,1);
}
void BeamAndMatrix() {
    Shot s(beam),m(0x17A2710);Frame frame;
    Input a[]={s.Make(1,2,3,17),m.Make(40)};
    CHECK(frame.Bind(Time(1,1),a,2,OK,false));frame.Restore(1);
    a[0]=s.Make(11,8,1,4);a[1]=m.Make(45);
    CHECK(frame.Bind(Time(2,2),a,2,OK,false));CHECK(frame.Draw(2,.5f));
    auto* copy=s.Shadow(frame,2);
    CHECK(s.X(copy)==6.f && Get<float>(s.At(copy,0xFC4))==5.f && Get<float>(s.At(copy,0xFD0))==10.5f);
    CHECK(m.X(m.Shadow(frame,2))==42.5f);
    CHECK(Get<float>(s.At(copy,0xFDC))==1.f);
    CHECK(!frame.Draw(3,.5f) && !frame.Draw(2,1.1f) && !frame.Draw(2,-1.f));
    CHECK(!frame.Draw(2,std::numeric_limits<float>::quiet_NaN()));
    frame.Restore(2);
}
void Invalid() {
    Frame frame;
    Shot s(rocket);auto m=s.Make(1);
    CHECK(!frame.Bind(Time(0,1),&m,1,OK,true));
    CHECK(!frame.Bind(Time(1,1),nullptr,1,OK,true));
    CHECK(!frame.Bind(Time(1,1),&m,kObjects+1,OK,true));
    CHECK(!frame.Bind(Time(1,1),&m,1,[](const void*,std::size_t) noexcept {return false;},true));
    m.bytes--;CHECK(!frame.Bind(Time(1,1),&m,1,OK,true));m.bytes++;
    Put(s.Header(1)+0x158,static_cast<const void*>(nullptr));
    CHECK(frame.Bind(Time(1,1),&m,1,OK,true) && frame.Stats().skipped==2);
    CHECK(!frame.HasReceivers() && frame.Draw(1,.5f) && !s.Shadow(frame,1));
    CHECK(frame.Stats().sampled==0);frame.Restore(1);
    Shot other(beam);
    s.SetStrip(1,4097);
    Input mixed[]={m,other.Make(12)};
    CHECK(frame.Bind(Time(2,2),mixed,2,OK,true) && frame.HasReceivers());
    CHECK(frame.Draw(2,.5f) && !s.Shadow(frame,2) && other.Shadow(frame,2));
    CHECK(frame.Stats().skipped==2 && frame.Stats().strips==2 && !frame.Stats().sampled);
    frame.Restore(2);frame.Reset();
    s.SetStrip(1,4096);CHECK(frame.Bind(Time(1,1),&m,1,OK,true));frame.Restore(1);
    s.SetStrip(0,1);s.SetStrip(1,0);
    CHECK(frame.Bind(Time(2,2),&m,1,OK,true));frame.Restore(2);
    m=s.Make(std::numeric_limits<float>::infinity());CHECK(!frame.Bind(Time(3,3),&m,1,OK,true));
    m=s.Make(0);Input pair[]={m,m};
    CHECK(!frame.Bind(Time(3,3),pair,2,OK,true) && !frame.Draw(3,.5f));
    s.SetStrip(0,8);
    CHECK(frame.Bind(Time(4,4),&m,1,OK,true));CHECK(frame.Draw(4,1.f));
    // A damaged historical point must actually trip the restore oracle.
    s.Points(s.Shadow(frame,4),0)[0]^=1;
    frame.Restore(4);CHECK(frame.Stats().wrong==1);
}
void Layouts() {
    unsigned over=0,valid=0;
    for(const Kind& k:kinds) {
        Shot s(k.type);auto input=s.Make(6.f);
        Frame frame;
        CHECK(frame.Bind(Time(1,1),&input,1,OK,true));CHECK(frame.Draw(1,1.f));
        if(!k.Supported()) {
            CHECK(frame.Stats().excluded==1 && frame.Shadow(1,input.object,k.draw)==nullptr);
            if(k.extent>kInline){++over;CHECK(k.route==Route::Oversize);}
        } else {
            ++valid;CHECK(!frame.Stats().excluded && s.Shadow(frame,1));
            if(Fields(k.route).visibleHead)CHECK(s.X(s.Shadow(frame,1))==6.f);
        }
        frame.Restore(1);
    }
    CHECK(over==9 && valid==13 && std::size(kinds)==51);
    CHECK(!Type(0x17A1C10).Supported() && Type(0x17A1C10).extent==0x1410);
    CHECK(!Type(0x17A1E28).Supported() && !Type(0x17A17E0).Supported());
}
void Independent() {
    Shot s(rocket);
    auto m=s.Make(4.f);Frame frame;
    CHECK(frame.Bind(Time(1,1),&m,1,OK,true));frame.Restore(1);
    m=s.Make(14.f);
    Put(s.object.data()+0xB80,17.f);
    CHECK(frame.Bind(Time(2,2),&m,1,OK,true));
    std::atomic<bool> running{false},finish{false};
    std::thread simulation([&] {
        do {
            std::fill(s.object.begin(),s.object.end(),Byte(0xAF));
            std::fill(s.trail[0].begin(),s.trail[0].end(),Byte(0x76));
            running.store(true,std::memory_order_release);
        } while(!finish.load(std::memory_order_acquire));
    });
    while(!running.load(std::memory_order_acquire))std::this_thread::yield();
    for(unsigned i=0;i<64;++i) {
        CHECK(frame.Draw(2,.25f));
        Byte* copy=s.Shadow(frame,2);
        CHECK(s.X(copy)==6.5f && Get<float>(s.At(copy,0xB80))==17.f);
        CHECK(Get<float>(s.Points(copy,0)+7*kPointBytes)==-.5f);
    }
    frame.Restore(2);finish.store(true,std::memory_order_release);simulation.join();
    CHECK(frame.Stats().wrong==0);
    CHECK(std::all_of(s.object.begin(),s.object.end(),[](Byte b){return b==0xAF;}));
    CHECK(std::all_of(s.trail[0].begin(),s.trail[0].end(),[](Byte b){return b==0x76;}));
}
void Scale() {
    constexpr unsigned n=3000;
    const auto& k=Type(beam);
    std::vector<Byte> image(std::size_t(k.extent)*n);
    std::vector<Input> input;input.reserve(n);
    Frame frame;
    for(unsigned i=0;i<n;++i) {
        auto* record=image.data()+std::size_t(i)*k.extent;
        input.push_back({&k,record,record+0x28,k.extent});
    }
    for(unsigned step=1;step<=2;++step) {
        CHECK(frame.Bind(Time(step,step),input.data(),n,OK,false));
        frame.Restore(step);
    }
    for(auto& v:input)Put(const_cast<Byte*>(v.object)+0xFC0,10.f);
    const auto t=std::chrono::steady_clock::now();
    CHECK(frame.Bind(Time(3,3),input.data(),n,OK,false));
    CHECK(frame.Draw(3,.5f));
    const auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-t).count();
    CHECK(frame.Stats().probes<=n*3 && frame.Stats().moved==n);
    std::printf("offline %u cannon bodies, %u index queries, %.1f us (no timing gate)\n",n,frame.Stats().probes,us);
    frame.Restore(3);
}
}
int main() {
    NewAndInterpolation();Ends();Steps();BeamAndMatrix();Invalid();Layouts();Independent();Scale();
    std::printf("picture_rounds: %u checks, %u failures\n",checks,failures);
    return failures ? 1 : 0;
}
