// Camera pairs from an exclusive window. The keys and the shadow buffers
// are independent objects so a write to either side is visible to the test.
#include "picture_camera_logic.h"
#include "fp_view.h"
#include <cstdio>
#include <limits>

namespace {
using namespace crew;
using namespace crew::picture;
using namespace crew::picture::camera;
unsigned passed=0,failed=0;
void Check(bool condition,const char* label) {
    if(condition){++passed;return;}
    ++failed;std::printf("FAIL: %s\n",label);
}
bool Almost(float l,float r,float epsilon=.00001f) {return std::fabs(l-r)<epsilon;}
struct alignas(16) Camera {
    Byte image[0xC20]{};
    void Set(const float* matrix,float fov) {
        std::memcpy(image+worldAt,matrix,64);
        std::memcpy(image+fieldAt,&fov,sizeof fov);
        std::memcpy(image+marksAt,matrix,64);
    }
    float Yaw() const {
        Input read;
        read.Read(image,false);
        return std::atan2(read.world[8],read.world[10]);
    }
};
constexpr float radians=.01745329252f;
Pair Sample(float metres=1.f,float angle=10.f*radians) {
    Pair p;
    auto a=fpview::Identity(),b=a;
    b.m[0]=b.m[10]=std::cos(angle);b.m[8]=std::sin(angle);b.m[2]=-b.m[8];
    b.m[12]=metres;
    std::memcpy(p.prev,a.m,sizeof p.prev);
    std::memcpy(p.cur,b.m,sizeof p.cur);
    p.prevFov=.8f;p.curFov=1.f;p.havePrev=true;
    return p;
}

void Ordinary() {
    Pair p=Sample();
    Camera real;real.Set(p.cur,p.curFov);
    const auto saved=real;
    auto shadow=real;
    Frame frame;
    const int owner=1;
    frame.Open(1,.5f);
    Check(frame.Bind(&real,&owner,shadow.image,true,&p),"camera admitted");
    Check(!frame.Find(1,&real),"not yet projected");
    float previous[3]={},current[3]={};
    Check(frame.EyePair(1,&real,previous,current) && previous[0]==0.f && current[0]==1.f,
          "two camera samples already available at the window");
    p.prev[12]=88.f; // no alias to the next step's simulation inputs
    Check(frame.Draw(1) && !frame.Draw(1),"one projection per window");
    const auto* shot=frame.Find(1,&real);
    Check(shot && shot->blended && !shot->foreign && !shot->cut,"normal blend");
    Check(shot && Almost(shot->world[12],.5f) && Almost(shadow.Yaw()/radians,5.f,.01f),"half rotation and translation");
    Check(shot && Almost(shot->fov,.9f) && !std::memcmp(shot->world,shadow.image+marksAt,64),"matching ghost marks");
    Check(frame.bindings[0].initial.Matches(real.image) && !std::memcmp(real.image,saved.image,sizeof real.image),"simulation untouched");
    float eye[3]={};
    Check(frame.Eye(1,shadow.image,eye) && Almost(eye[0],.5f),"shadow key");
    const float shaken=.67f;
    std::memcpy(shadow.image+worldAt+48,&shaken,sizeof shaken);
    Check(frame.Eye(1,&real,eye) && eye[0]==shaken,"drawn eye follows last projection adjustment");
    Check(frame.EyePair(1,shadow.image,previous,current) && previous[0]==0.f && current[0]==1.f,
          "step eyes independent of late weapon adjustment");
    Check(!frame.EyePair(2,&real,previous,current) && !frame.Eye(2,&real,eye) && !frame.Find(0,&real),"invalidated epoch");
    frame.Open(2,.25f);p=Sample();shadow=real;shadow.image[marksAt]^=1;
    const auto manual=shadow;
    Check(frame.Bind(&real,&owner,shadow.image,true,&p) && frame.Draw(2),"changed marks frame");
    Check(Almost(frame.views[0].fov,.85f,.000001f) && !std::memcmp(shadow.image+marksAt,manual.image+marksAt,64),
          "field interpolation preserves foreign marks");
    frame.Open(3,.25f);shadow=real;
    Check(frame.Bind(&real,&owner,shadow.image,false,&p) && frame.Draw(3) &&
          !std::memcmp(shadow.image+marksAt,p.cur,64),"non-ghost has no marker writer");
    frame.Open(4,.5f);p.prev[12]+=32000.f;p.cur[12]+=32000.f;shadow.Set(p.cur,p.curFov);
    Check(frame.Bind(&real,&owner,shadow.image,true,&p) && frame.Draw(4) &&
          frame.views[0].blended && frame.views[0].world[12]==32000.5f,"origin moved before sample");
}

void Refusals() {
    Camera real;
    int owner=1;
    Frame frame;
    for(unsigned test=0;test<13;++test) {
        Pair p=Sample();
        float phase=.5f;
        switch(test) {
        case 0:p.cut=true;break;
        case 1:p.age=1;break;
        case 2:p.havePrev=false;break;
        case 3:p=Sample(11.f);break;
        case 4:p=Sample(.5f,1.1f);break;
        case 5:phase=1.f;break;
        case 6:p.prevFov=std::numeric_limits<float>::quiet_NaN();break;
        case 7:p.prev[1]=1.f;break;
        case 8:phase=-.5f;break;
        case 9:phase=std::numeric_limits<float>::infinity();break;
        default:break;
        }
        real.Set(p.cur,p.curFov);
        Camera shadow=real;
        frame.Open(1,phase);
        if(test==10)shadow.image[fieldAt]^=1;
        const auto* src=test==11 ? nullptr : &p;
        Check(frame.Bind(&real,&owner,shadow.image,true,src),"refusal frame binding");
        float previous[3]={},current[3]={};
        Check(frame.EyePair(1,&real,previous,current),"valid window eye");
        if(test<5 || test==6 || test==7 || test==10 || test==11)
            Check(!std::memcmp(previous,current,sizeof current),"invalid prior eye collapses to current");
        if(test==12)shadow.image[worldAt+48]^=1;
        const Camera image=shadow;
        Check(frame.Draw(1) && !frame.views[0].blended &&
              !std::memcmp(shadow.image,image.image,sizeof shadow.image),"rejected input retains current image");
        Check(frame.views[0].foreign==(test==10 || test==12),"only external overrides are foreign");
    }
}

void Split() {
    Pair p=Sample();
    Frame frame;
    Camera real[2],shadow[4];
    int owners[]={0,1};
    frame.Open(0,.5f);
    Check(!frame.Bind(real,owners,shadow[0].image,true,&p),"no active window");
    frame.Open(8,.5f);
    Check(!frame.Bind(real,owners,real[0].image,true,&p),"reject live output");
    for(unsigned i=0;i<2;++i) {
        p.prev[14]=p.cur[14]=10.f*i;
        real[i].Set(p.cur,p.curFov);shadow[i]=real[i];
        Check(frame.Bind(real+i,owners+i,shadow[i].image,true,&p),"independent player");
    }
    shadow[2]=real[1];shadow[3]=real[1];
    Check(!frame.Bind(real+1,owners,shadow[2].image,true,&p),"address reused by a different owner");
    Check(!frame.Bind(real+1,owners+1,shadow[1].image,true,&p),"reject private image alias");
    Check(frame.Bind(real+1,owners+1,shadow[2].image,true,&p),"same owner distinct viewport");
    Check(frame.Bind(real+1,owners+1,shadow[3].image,true,nullptr),"manual viewport");
    Check(!frame.Bind(real,owners,shadow[3].image,true,&p),"four viewport bound");
    Check(frame.Draw(8) && frame.count==4,"all viewports drawn");
    for(unsigned i=0;i<4;++i) {
        const auto* shot=frame.Find(8,shadow[i].image);
        Check(shot && shot->camera==real+(i?1:0) && shot->world[14]==(i?10.f:0.f) &&
              shot->blended==(i!=3),"viewport isolation");
    }
    frame.Open(9,.1f);
    Check(!frame.Find(9,real) && !frame.Draw(8),"old window discarded");
    const float bad=std::numeric_limits<float>::infinity();
    std::memcpy(shadow[0].image+worldAt+48,&bad,sizeof bad);
    float previous[3]={},current[3]={};
    Check(frame.Bind(real,owners,shadow[0].image,true,&p) && !frame.EyePair(9,real,previous,current),
          "non-finite current eye cannot be used");
}


template<class T> T Get(const Byte* b,unsigned pos) {
    T v{};
    std::memcpy(&v,b+pos,sizeof v);
    return v;
}
template<class T> void Put(Byte* b,unsigned pos,T v) {
    std::memcpy(b+pos,&v,sizeof v);
}
void MarkerCommands() {
    std::unique_ptr<Marks> marks(new Marks);
    Frame frame;
    const Pair p=Sample();
    int pin=1,other=2;
    Camera real;
    real.Set(p.cur,p.curFov);
    Put(real.image,0x208,&pin);
    Put(real.image,0x190,751u);
    Put(real.image,0x358,&pin);
    Put(real.image,0x360,&other);
    Put(real.image,0xB40,.33f);
    // A different format of 0x30-byte rows in each of the three lists.
    MarkRows::Row input[3][2]{};
    constexpr unsigned rows[]={0x5E8,0x8F8,0xAE8};
    for(unsigned i=0;i<3;++i) {
        input[i][1].data[47]=static_cast<Byte>(i+1);
        Put(real.image,rows[i],input[i]);
        Put(real.image,rows[i]+8,std::size_t{2});
        Put(real.image,rows[i]+16,std::size_t{2});
    }
    const auto untouched=real;
    Camera shadow=real;
    std::memset(shadow.image+0x208,0,8);
    frame.Open(3,.5f);
    auto valid=[](const void* ptr,std::size_t) noexcept {return ptr!=nullptr;};
    Check(frame.Bind(real.image,&pin,shadow.image,true,&p,2) && marks->Stage(frame,valid) && frame.Draw(3),
          "marker projection");
    Byte system[Marks::first+4*Marks::stride]{};
    constexpr unsigned slot=Marks::first+Marks::stride*2;
    Put(system,slot,real.image);
    Put(system,slot+8,&pin);
    Put(system,Marks::first,real.image);
    Put(system,Marks::first+8,&pin);
    for(auto& list:input)std::memset(list,0,sizeof list);
    Check(!marks->Build(system,frame,2),"no old marker frame");
    Put(system,slot+8,&other);
    Check(!marks->Build(system,frame,3),"replaced owner prevents publication");
    Put(system,slot+8,&pin);
    Check(marks->Build(system,frame,3),"marker table valid");
    auto* alias=Get<Byte*>(marks->slots,slot);
    Check(alias==marks->copies[2].image && alias!=real.image && alias!=shadow.image,"marker uses private storage");
    Check(Get<Byte*>(system,slot)==real.image && Get<int*>(marks->slots,slot+8)==&pin,"marker aliases the owning control");
    Check(Get<Byte*>(marks->slots,Marks::first)==real.image,"same camera in another slot is independent");
    Check(Get<int*>(alias,0x208)==&pin && Get<unsigned>(alias,0x190)==751u &&
          Get<int*>(alias,0x360)==&other && Get<int*>(alias,0x358)==&pin,"real child list and identities");
    Check(Get<float>(alias,0xB40)==.33f && Almost(Get<float>(alias,fieldAt),.9f) &&
          !std::memcmp(alias+worldAt,shadow.image+worldAt,64) &&
          !std::memcmp(alias+marksAt,shadow.image+marksAt,64),"two marker transforms and scale");
    for(unsigned i=0;i<3;++i) {
        const auto* own=Get<const MarkRows::Row*>(alias,rows[i]);
        Check(own && own!=input[i] && own[1].data[47]==i+1 &&
              Get<std::size_t>(alias,rows[i]+16)==2,"stable marker rows");
    }
    std::memset(alias+0x460,0xE3,0xB0);
    Check(!std::memcmp(&real,&untouched,sizeof real),"private projection scratch left owner intact");
    Check(!marks->Build(system,frame,3),"duplicate publication cannot touch in-flight UI data");
    Check(!marks->Stage(frame,valid),"do not refresh marker data on a submitted window");
    frame.Open(4,.5f);shadow=real;
    Check(frame.Bind(real.image,&pin,shadow.image,true,&p,2),"new marker window");
    auto bad=[](const void*,std::size_t size) noexcept {return size!=2*sizeof(MarkRows::Row);};
    Check(!marks->Stage(frame,bad),"unreadable marker list is not a partial binding");
    Put(real.image,0x8F8+16,std::size_t{3});
    Check(!marks->Stage(frame,valid),"no partial over-capacity marker list");
    Put(real.image,0x8F8+16,std::size_t{0});
    Check(marks->Stage(frame,valid) && !Get<void*>(alias,0x8F8),"empty list releases prior identity");
    real.image[worldAt]^=1;
    Check(!marks->Stage(frame,valid),"simulation already stepped");
    real.image[worldAt]^=1;
    Put(real.image,0x208,static_cast<void*>(nullptr));
    Check(!marks->Stage(frame,valid),"never offer a missing child sentinel to native UI");
}

void Clock() {
    Check(Time(4.f,8.f,.375f,true,false)==5.5f,"shader phase");
    Check(Time(4.f,8.f,.375f,true,true)==8.f,"paused");
    Check(Time(4.f,8.f,.375f,false,false)==8.f,"missing previous");
    Check(Time(8.f,4.f,.5f,true,false)==4.f,"clock reset");
    Check(Time(4.f,8.f,1.1f,true,false)==8.f,"no extrapolation");
    Check(Time(std::numeric_limits<float>::quiet_NaN(),8.f,.5f,true,false)==8.f,"invalid old clock");
}
}
int main() {
    Ordinary();Refusals();Split();Clock();MarkerCommands();
    std::printf("picture_camera: %u checks, %u failures\n",passed+failed,failed);
    return failed?1:0;
}
