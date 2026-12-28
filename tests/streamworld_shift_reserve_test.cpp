// Windows-only read-only private EDF.dll mapping. The stock shift
// task, full 18-part dispatch, state machine, transform calculation,
// pending-add check and instance refresh all execute unchanged. Only
// the receiving Havok interface is represented by an isolated recorder.
#define NOMINMAX
#include <Windows.h>
#include "streamworld_shift_reserve.h"
#include "object_update_pose_gate.h"
#include <array>
#include <cstdio>
#include <cmath>
#include <cstring>

namespace {
namespace rs=swshift::reserve;
using Byte=unsigned char;
using U=std::uint32_t;
constexpr U kFirst=303,kSlots=kFirst+rs::count,kMotions=rs::count+2;
constexpr U Id(unsigned i) {return 0x1000000u+kFirst+i;}
unsigned checks=0,failed=0;
#define CHECK(c) do {++checks;if(!(c)){if(++failed<=20)std::printf("FAIL %d %s\n",__LINE__,#c);}}while(0)
Byte* image=nullptr;
template<class T> T& At(Byte* p,std::size_t offset) {return *reinterpret_cast<T*>(p+offset);}
void Identity(float* m,float x,float y,float z) {
    std::memset(m,0,64);
    m[0]=m[5]=m[10]=m[15]=1.f;m[12]=x;m[13]=y;m[14]=z;
}
#pragma warning(push)
#pragma warning(disable:4324) // standalone test arrays retain native SIMD alignment
struct World {
    alignas(64) Byte table[0x1000]{},bodies[kSlots][0xB0]{},moves[kMotions][0x80]{};
    alignas(16) float boxes[kSlots][6]{};
    int pending[kSlots]{},entry[3]{};
    void* write[80]{},*read[64]{};
    alignas(16) Byte wrapper[0x80]{},handles[rs::count][0x110]{};
    alignas(16) Byte rag[0x120]{},parts[rs::count][0xC0]{},joint[rs::count][0x50]{};
    alignas(16) Byte skeleton[0x110]{},config[0x100]{},group[rs::count][0xB0]{};
    Byte* bone=skeleton;
    unsigned transform[rs::count]{},joined[rs::count]{},removed[rs::count]{};
    float target[3]{};
    void Reset();
    void Shift(const float* by);
    void Place(float x,float y,float z) {
        Identity(reinterpret_cast<float*>(skeleton+0xB0),x,y,z);
        target[0]=x;target[1]=y;target[2]=z;
    }
    void Fall() {reinterpret_cast<void(__fastcall*)(void*)>(image+0x6E40B0)(rag);}
    void Recover() {reinterpret_cast<void(__fastcall*)(void*)>(image+0x6E93B0)(rag);}
    rs::Pose Get(unsigned i) {
        rs::Pose p;
        p.Read(bodies[kFirst+i],moves[i+2],boxes[kFirst+i]);
        return p;
    }
};
#pragma warning(pop)
World scene;

unsigned Index(U id) {
    if(id<Id(0) || id>=Id(rs::count)){CHECK(false);return 0;}
    return id-Id(0);
}
Byte* __fastcall Lookup(void*,U id) {return scene.bodies[kFirst+Index(id)];}
void __fastcall Quality(void*,U id,U,U,U) {CHECK(Index(id)<rs::count);}
void __fastcall Mass(void*,U id,float,U) {CHECK(Index(id)<rs::count);}
void __fastcall ResetMotion(void*,U id,U) {CHECK(Index(id)<rs::count);}
void __fastcall Transform(void*,U id,const void*,const double* p,U) {
    const auto i=Index(id);
    CHECK(scene.bodies[kFirst+i][0x88]==0);
    CHECK(scene.joined[i]==scene.transform[i]);
    for(unsigned d=0;d<3;++d) {
        const auto expected=double(scene.target[d])+(d==0 ? (i+1)*.125 : d==1 ? .5 : -.25);
        CHECK(p[d]==expected);
    }
    ++scene.transform[i];
}
void __fastcall Add(void*,U id,U mode,U) {
    const auto i=Index(id);
    CHECK(mode==1 && scene.transform[i]==scene.joined[i]+1 && !scene.bodies[kFirst+i][0x88]);
    ++scene.joined[i];
    scene.bodies[kFirst+i][0x88]=1;
}
void __fastcall Remove(void*,const U* ids,U n,U) {
    CHECK(n==1);
    const auto i=Index(*ids);
    CHECK(scene.bodies[kFirst+i][0x88] && scene.joined[i]==scene.removed[i]+1);
    scene.bodies[kFirst+i][0x88]=0;
    ++scene.removed[i];
}
void World::Reset() {
    write[13]=reinterpret_cast<void*>(&Add);
    write[16]=reinterpret_cast<void*>(&Remove);
    write[17]=reinterpret_cast<void*>(&Transform);
    write[31]=reinterpret_cast<void*>(&Mass);
    write[37]=reinterpret_cast<void*>(&Quality);
    write[41]=reinterpret_cast<void*>(&ResetMotion);
    read[14]=image+0xDAC150;read[16]=reinterpret_cast<void*>(&Lookup);
    At<void*>(table,0x18)=write;At<void*>(table,0x20)=read;
    At<void*>(table,0x38)=bodies;At<U>(table,0x40)=kSlots;
    At<void*>(table,0x80)=boxes;
    At<void*>(table,0x128)=entry;At<void*>(table,0x138)=pending;
    At<void*>(table,0x178)=moves;At<U>(table,0x180)=kMotions;
    At<void*>(wrapper,0x58)=table;
    At<void*>(rag,0xC0)=wrapper;At<void*>(rag,0x78)=parts;
    At<std::size_t>(rag,0x88)=rs::count;At<int>(rag,0xC8)=1;
    std::memset(pending,0xff,sizeof pending);
    Place(32.f,8.f,-48.f);
    for(unsigned i=0;i<rs::count;++i) {
        auto* part=parts[i];auto* h=handles[i];
        auto* b=bodies[i+kFirst];auto* m=moves[i+2];
        At<void*>(part,8)=joint[i];At<void*>(part,0x40)=config;
        At<void*>(part,0x50)=h;At<float>(part,0x68)=1.f;
        At<U>(part,0x9C)=1;part[0xA4]=1;
        At<void*>(part,0xB0)=group[i];At<void*>(part,0xB8)=this;
        group[i][0xA0]=1;
        At<U>(h,0xF0)=Id(i);At<void*>(h,0x100)=wrapper;
        Identity(reinterpret_cast<float*>(joint[i]),static_cast<float>((i+1)*.125),.5f,-.25f);
        At<void*>(joint[i],0x40)=&bone;
        At<U>(b,0x50)=Id(i);At<U>(b,0x54)=rs::flags;
        At<U>(b,0x80)=i+2;At<U>(b,0x84)=Id(i);b[0x88]=0;
        const float x=static_cast<float>(i)*.10253f,z=-.01424f;
        Identity(reinterpret_cast<float*>(b),x,.88790f,z);
        At<float>(b,0x40)=1.e-9f;
        const float box[6]={x+.22f,1.03f,z+.11f,z-.18f,x-.22f,.74f};
        std::memcpy(b+0x60,box,sizeof box);
        std::memcpy(boxes[i+kFirst],box,sizeof box);
        At<double>(m,0x10)=x+.025234;At<double>(m,0x18)=.8917;At<double>(m,0x20)=z-.03673;
        m[0x5F]=1;
    }
}
void World::Shift(const float* by) {
    // One worker with three native task streams. Range cursor, pose
    // split and both AABB paths are executed by EDF.dll itself.
    alignas(64) Byte task[0x1B10]{},context[64]{},keys[128]{};
    alignas(64) U work[3][16]{};
    At<void*>(task,0x1AB0)=table;
    std::memcpy(task+0x1AC0,by,16);
    const unsigned offset[3]={0x10,0x8F0,0x11D0};
    for(int i=0;i<3;++i) {
        auto* q=task+offset[i];
        At<int>(q,4)=1;At<int>(q,8)=128;At<int>(q,12)=1;
        At<void*>(q,0x40)=keys;At<int>(q,0x48)=2;
        At<void*>(q,0x490)=work[i];At<int>(q,0x498)=1;
        work[i][1]=i==0 ? kMotions : kSlots;
    }
    reinterpret_cast<void(__fastcall*)(void*,void*)>(image+0xE84620)(task,context);
}
void InstalledGate() {
    namespace mt=crew::objmt;
    static_assert(mt::kPoseGate==rs::kPoseSite && mt::kPoseFunction==rs::kPoseEntry);
    const auto* site=mt::StandingPoseSite();
    CHECK(site && site->size==9);
    if(!site)return;
    // Inert data arrays, never executed or written to the image. Match
    // the actual installer template, not a shorter substitute.
    unsigned char memory[mt::kCaveMax+32]{};
    unsigned char original[9]{};
    auto* page=memory+32;
    std::uint32_t pending=0,other=0;
    const auto* flush=image+0x6E40B0;
    const auto n=mt::BuildGateCave(page,mt::kCaveMax,&pending,site->src,static_cast<std::uint32_t>(site->gate),
                                   flush,site->bytes,site->size,memory+site->size);
    CHECK(n>0 && n<mt::kCaveMax);
    memory[0]=0xE9;
    const std::int32_t relative=27;
    std::memcpy(memory+1,&relative,4);std::memset(memory+5,0x90,4);
    const auto good=[&] {return mt::VerifyPoseGateBytes(memory,page,&pending,flush,original);};
    CHECK(good());
    CHECK(!std::memcmp(image+rs::kPoseSite,original,sizeof original));
    CHECK(!rs::Mismatch(image,&original));
    CHECK(!mt::VerifyPoseGateBytes(memory,page,&other,flush,original));
    CHECK(!mt::VerifyPoseGateBytes(memory,page,&pending,flush+1,original));
    CHECK(!mt::VerifyPoseGateBytes(memory,page+1,&pending,flush,original));
    for(std::size_t i=0;i<n;++i) {
        page[i]^=0x01;CHECK(!good());page[i]^=0x01;
    }
    for(std::size_t i=0;i<sizeof original;++i) {
        memory[i]^=0x01;CHECK(!good());memory[i]^=0x01;
        original[i]^=0x01;CHECK(rs::Mismatch(image,&original)==rs::kPoseEntry);original[i]^=0x01;
    }
    CHECK(good());
    std::printf("object pose gate: verified %u site and %zu template bytes, every one-byte change refused\n",
                site->size,n);
}

void Eligibility() {
    const rs::Identity good{Id(0),2,Id(0),rs::flags,0,1,1,1,6,true,false,false,true,true,true,true};
    CHECK(good.Same(good));
    for(int i=0;i<18;++i) {
        auto bad=good;
        switch(i) {
        case 0:bad.id^=1u<<24;bad.next=bad.id;break;
        case 1:bad.next=Id(1);break;
        case 2:bad.motion=0;break;
        case 3:bad.state|=8;break;
        case 4:bad.part=-1;break;
        case 5:bad.part=18;break;
        case 6:bad.mode=4;break;
        case 7:bad.status=0;break;
        case 8:bad.users=2;break;
        case 9:bad.layer=17;break;
        case 10:bad.enabled=false;break;
        case 11:bad.added=true;break;
        case 12:bad.pending=true;break;
        case 13:bad.human=false;break;
        case 14:bad.wrapper=false;break;
        case 15:bad.standing=false;break;
        case 16:bad.group=false;break;
        default:bad.motion=3;break;
        }
        CHECK(!good.Same(bad));
    }
}
void OfflineOnly() {
    Byte m[0x80]{};
    CHECK(!rs::Resting(nullptr) && !rs::Resting(m));
    m[0x5F]=1;
    CHECK(rs::Resting(m));
    for(unsigned i=0;i<3;++i) {
        auto& value=At<float>(m,0x60+4*i);
        for(float residual:{1.49486f,-0.0000001f,INFINITY,NAN}) {
            value=residual;
            CHECK(!rs::Resting(m));
        }
        value=0.f;
        CHECK(rs::Resting(m));
    }
    using P=rs::Placement;
    for(unsigned i=0;i<rs::count;++i) {
        rs::Envelope safe,edge,missing,unknown;
        for(unsigned j=0;j<rs::count;++j) {
            safe.Include(P::Carry);
            edge.Include(i==j ? P::Hold : P::Carry);
            unknown.Include(i==j ? P::Reject : P::Hold);
            if(i!=j)missing.Include(P::Hold);
        }
        CHECK(!safe.Needed(false,false) && safe.Needed(true,false));
        CHECK(edge.Needed(false,false) && edge.Needed(true,false) && edge.exposed==1);
        CHECK(!edge.Needed(false,true) && !edge.Needed(true,true) && !safe.Needed(true,true));
        CHECK(!missing.Needed(false,false) && !missing.Needed(true,false));
        CHECK(!unknown.Needed(false,false) && !unknown.Needed(true,false));
    }
}
void UniqueMotions() {
    rs::MotionUsers list;
    CHECK(!list.Add(rs::count,2));
    CHECK(!list.Add(0,0));
    for(unsigned i=0;i<rs::count;++i) {
        const auto id=2+i*rs::MotionUsers::buckets;
        CHECK(list.Add(i,id));
        CHECK(!list.Add(i,id+1));
        CHECK(!list.Add(i+1,id)); // same motion cannot belong to two rows
        list.Visit(id);
        list.Visit(0);
        list.Visit(id+1);
    }
    for(unsigned i=0;i<rs::count;++i)CHECK(list.uses[i]==1);
    list.Visit(2+(rs::count-2)*rs::MotionUsers::buckets);
    for(unsigned i=0;i<rs::count;++i)CHECK(list.uses[i]==(i==rs::count-2 ? 2u : 1u));
}
void Placement() {
    using P=rs::Placement;
    constexpr float lower[]={-65636.f,-32768.f,-65636.f},upper[]={65636.f,32768.f,65636.f};
    float by[]={63587.f,0.f,-63587.f};
    rs::Pose p{};
    const auto check=[&] {return p.Plan(by,lower,upper,2048.);};
    CHECK(check()==P::Carry);
    p.box[0]=1.f;CHECK(check()==P::Carry);
    p.box[0]=1.25f;CHECK(check()==P::Hold);
    p.box[0]=1.f;p.box[3]=-1.25f;CHECK(check()==P::Hold);
    p.box[3]=0.f;p.previous[0]=2.f;CHECK(check()==P::Hold);
    p.previous[0]=0.f;p.centre[2]=-1.0000001;CHECK(check()==P::Hold);
    p.centre[2]=0.;p.high[0]=1.f;p.low[0]=.00001f;CHECK(check()==P::Hold);
    p.low[0]=0.f;p.high[0]=63589.f;CHECK(check()==P::Reject);
    p.high[0]=0.f;by[1]=.5f;CHECK(check()==P::Reject);
    by[1]=0.f;p.previous[3]=NAN;CHECK(check()==P::Reject);
    p.previous[3]=0.f;p.box[4]=2.f;CHECK(check()==P::Reject);
    p.box[4]=0.f;p.centre[1]=33000.;CHECK(check()==P::Reject);
    p.centre[1]=0.;by[2]=NAN;CHECK(check()==P::Reject);
}
void Boundary() {
    // Exercise the native task again, this time retaining its translation
    // for all safe steps. Hold the whole set together only at the edge.
    using P=rs::Placement;
    for(float half:{61540.f,65636.f,261220.f}) {
        scene.Reset();
        unsigned holds=0,carried=0;
        const float lo[]={-half,-32768.f,-half},hi[]={half,32768.f,half};
        for(int step=0;step<512;++step) {
            const int leg=step/64;
            const float d=leg%2 ? 24576.f : -24576.f;
            alignas(16) const float by[4]={leg<2 ? 0.f : d,0.f,(leg==2 || leg==3) ? 0.f : leg<6 ? d : -d,0.f};
            std::array<rs::Pose,rs::count> old{};
            rs::Envelope measured;
            for(unsigned i=0;i<rs::count;++i) {
                old[i]=scene.Get(i);
                const auto action=old[i].Plan(by,lo,hi,2048.);
                CHECK(action!=P::Reject);
                measured.Include(action);
            }
            const bool hold=measured.Needed(false,false);
            CHECK(!measured.Needed(false,true));
            scene.Shift(by);
            if(hold)++holds;
            else ++carried;
            for(unsigned i=0;i<rs::count;++i) {
                const auto moved=scene.Get(i);
                CHECK(old[i].NativeTranslation(moved,by));
                if(hold)old[i].Horizontal(scene.bodies[kFirst+i],scene.moves[i+2],scene.boxes[i+kFirst]);
                const auto now=scene.Get(i);
                CHECK(std::memcmp(&now,hold ? &old[i] : &moved,sizeof now)==0);
                constexpr float zero[3]={};
                CHECK(now.Plan(zero,lo,hi,2048.)==P::Carry);
            }
        }
        CHECK(holds>0 && carried>0);
        std::printf("half %.0f: %u complete holds, %u ordinary native translations\n",half,holds,carried);
    }
}
void Pending() {
    const auto test=reinterpret_cast<bool(__fastcall*)(void*)>(image+0x17E720);
    auto* h=scene.handles[0];
    CHECK(!test(h));
    scene.pending[kFirst]=0;scene.entry[1]=int(kFirst);CHECK(test(h));
    scene.entry[1]=-1;CHECK(!test(h));scene.pending[kFirst]=-1;
    scene.bodies[kFirst][0x88]=1;CHECK(test(h));
    At<U>(h,0xF0)^=1u<<24;CHECK(!test(h));At<U>(h,0xF0)=Id(0);
    scene.bodies[kFirst][0x88]=0;
}
void Timeline() {
    alignas(16) float delta[4]={-24576.f,0.f,0.f,0.f};
    // Original unmodified behaviour, 3 consecutive epochs. Exactly
    // the 18 unregistered parts would be outside a 65636 m window.
    for(int step=1;step<=3;++step) {
        scene.Shift(delta);
        unsigned beyond=0;
        for(unsigned i=0;i<rs::count;++i) {
            const auto after=scene.Get(i);
            beyond+=after.box[0]<-65636.f;
            CHECK(after.high[0]<-24570.f);
        }
        CHECK(beyond==(step==3 ? rs::count : 0u));
    }
    scene.Reset();
    std::printf("native shift negative control 0/0/18 outside\n");
    for(int step=0;step<80;++step) {
        delta[0]=step<40 ? -24576.f : 24576.f;
        delta[2]=step%2 ? 1024.f : -1024.f;
        std::array<rs::Pose,rs::count> old{};
        for(unsigned i=0;i<rs::count;++i)old[i]=scene.Get(i);
        scene.Shift(delta);
        for(unsigned i=0;i<rs::count;++i) {
            const auto now=scene.Get(i);
            CHECK(old[i].NativeTranslation(now,delta));
            auto conflict=now;
            conflict.centre[0]+=1.;CHECK(!old[i].NativeTranslation(conflict,delta));
            conflict=now;conflict.low[2]+=.01f;CHECK(!old[i].NativeTranslation(conflict,delta));
            conflict=now;conflict.box[5]+=1.f;CHECK(!old[i].NativeTranslation(conflict,delta));
            conflict=now;conflict.previous[0]+=1.f;CHECK(!old[i].NativeTranslation(conflict,delta));
            old[i].Horizontal(scene.bodies[i+kFirst],scene.moves[i+2],scene.boxes[i+kFirst]);
            const auto result=scene.Get(i);
            CHECK(std::memcmp(&result,&old[i],sizeof result)==0);
            CHECK(At<U>(scene.bodies[i+kFirst],0x50)==Id(i));
            CHECK(!scene.bodies[i+kFirst][0x88] && scene.group[i][0xA0]);
        }
        if(step==3 || step==39 || step==79) {
            const auto x=step==39 ? -24321.125f : step==3 ? 3664.f : -251.25f;
            scene.Place(x,427.75f,-12127.5f);
            scene.Fall();
            for(unsigned i=0;i<rs::count;++i) {
                CHECK(At<U>(scene.parts[i],0x9C)==4 && scene.bodies[kFirst+i][0x88]);
                CHECK(!scene.group[i][0xA0]);
                CHECK(scene.joined[i]==scene.removed[i]+1);
                CHECK(scene.joined[i]==scene.transform[i]);
            }
            scene.Fall(); // same state, no second add
            scene.Recover();
            for(unsigned i=0;i<rs::count;++i) {
                CHECK(At<U>(scene.parts[i],0x9C)==1 && !scene.bodies[kFirst+i][0x88]);
                CHECK(scene.group[i][0xA0] && scene.joined[i]==scene.removed[i]);
                CHECK(At<float>(scene.group[i],0x90)==x+(i+1)*.125);
            }
        }
    }
    for(unsigned i=0;i<rs::count;++i)CHECK(scene.joined[i]==3);
}
} // namespace
int main(int argc,char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    Eligibility();OfflineOnly();UniqueMotions();Placement();
    if(argc<2 || !argv[1][0] || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES)
        return failed ? 1 : 77;
    const auto module=LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    if(!module)return 1;
    image=reinterpret_cast<Byte*>(module);
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* hdr=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    if(hdr->FileHeader.TimeDateStamp!=0x678CCB46 || hdr->OptionalHeader.SizeOfImage<0x20B2958 || !rs::Version(image) || rs::Mismatch(image)) {
        std::puts("FAIL: reserved ragdoll native path differs");return 1;
    }
    InstalledGate();
    scene.Reset();Pending();
    std::puts("pending and generation controls checked");
    Timeline();Boundary();
    std::printf("streamworld_shift_reserve: %u checks, %u failures, %u parts, %u transforms and joins, %u removals\n",
                checks,failed,rs::count,scene.transform[0]*rs::count,scene.removed[0]*rs::count);
    FreeLibrary(module);
    return failed ? 1 : 0;
}
