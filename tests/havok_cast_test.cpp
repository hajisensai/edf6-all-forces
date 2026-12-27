// Offline, using the native convex cast on candidates that the filter
// proposes to skip. Do not invoke penetration recovery offline: it uses
// the running world's Havok TLS. Live PerfProbe=2 checks all proposals.
#define NOMINMAX
#include <Windows.h>
#include "../src/havok_cast_bounds.h"
#include "../src/havok_motion_hits.h"
#include <cstdio>
#include <cstddef>
#include <limits>
#include <random>

namespace {
using namespace crew::castbounds;
using Cast=bool(*)(const float*,unsigned,const float*,unsigned,const Query*,Result*,Result*);
static_assert(offsetof(Result,hit)==0x40 && offsetof(Result,rest)+3*sizeof(float)==0x10);
int failures=0;
void Check(bool ok,const char* name) {
    if(!ok && ++failures<8)std::printf("FAIL %s\n",name);
}
struct Pair {
    alignas(16) float a[16]{},b[28]{};
    alignas(16) Query q{};
    unsigned n=3;
    float limit=1;
    bool Rejected(bool secondary=false) const noexcept {
        return Apart(a,n,b,8,q,limit,secondary);
    }
};
void Generate(Pair& sample,float scale,std::mt19937& rng,bool tiny) {
    std::uniform_real_distribution<float> vary(-1,1);
    auto rnd=[&](){return vary(rng);};
    sample.n=3+(rng()&1);
    const float edge=scale*(.55f+rnd()*.45f);
    for(unsigned i=0;i<8;++i)for(unsigned j=0;j<3;++j)sample.b[i*3+j]=(i&(1u<<j)) ? edge : -edge;
    for(unsigned i=0;i<3*sample.n;++i)sample.a[i]=rnd()*scale;
    const float yaw=rnd()*3.14159f,pitch=rnd()*3.14159f;
    const float c=std::cos(yaw),d=std::sin(yaw),u=std::cos(pitch),v=std::sin(pitch);
    Query& q=sample.q;
    q.axis[0][0]=c;q.axis[0][1]=d;
    q.axis[1][0]=-d*u;q.axis[1][1]=c*u;q.axis[1][2]=v;
    q.axis[2][0]=d*v;q.axis[2][1]=-c*v;q.axis[2][2]=u;
    for(int j=0;j<3;++j){q.origin[j]=scale*rnd()*2;q.motion[j]=scale*rnd()*(tiny ? .001f : 2.0f);}
    for(int j=0;j<4;++j){q.tolerance[j]=0.001f;q.radius[j]=tiny ? -0.0125122f : 0.02f;}
    q.flags=256;
}
// The packed triples may end immediately before an inaccessible page.
// Every input byte, including negative zero and the last partial vector,
// participates in the cached face key. No speculative read past the end.
void PackedBoundary() {
    SYSTEM_INFO info{};GetSystemInfo(&info);
    const std::size_t page=info.dwPageSize;
    auto* mem=static_cast<unsigned char*>(VirtualAlloc(nullptr,page*2,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    Check(mem!=nullptr,"private packed vertices");
    if(!mem)return;
    DWORD old=0;
    const BOOL guarded=VirtualProtect(mem+page,page,PAGE_NOACCESS,&old);
    Check(guarded!=FALSE,"tail protection");
    if(guarded) {
        Query q{};
        q.flags=256;
        for(int k=0;k<3;++k)q.axis[k][k]=1.f;
        for(unsigned na:{3u,4u}) {
            auto* a=reinterpret_cast<float*>(mem+page-na*3*sizeof(float));
            float same[12]{};
            LastFace memo{};
            memo.Update(a,na,q);memo.Update(a,na,q);
            Check(memo.reused==1,"repeated packed key");
            auto change=[&](unsigned char* b,unsigned n) {
                for(unsigned i=0;i<n;++i) {
                    const auto hits=memo.reused;
                    b[i]^=0x80;memo.Update(a,na,q);
                    b[i]^=0x80;memo.Update(a,na,q);
                    Check(memo.reused==hits,"one mismatched byte invalidates cache");
                    memo.Update(same,na,q);
                    Check(memo.reused==hits+1,"identical bytes at another address");
                }
            };
            change(reinterpret_cast<unsigned char*>(a),na*3*sizeof(float));
            change(reinterpret_cast<unsigned char*>(&q),offsetof(Query,translation));
        }
        auto* b=reinterpret_cast<float*>(mem+page-24*sizeof(float));
        b[21]=-7.f;b[22]=11.f;b[23]=-9.f;
        const auto bounds=Box<8>(b);
        Check(bounds.lo.m128_f32[0]==-7.f && bounds.hi.m128_f32[1]==11.f && bounds.sum.m128_f32[2]==-9.f,
              "all three coordinates of the final corner");
    }
    VirtualFree(mem,0,MEM_RELEASE);
}
// Exercise every possible position of invalid coordinates. A guard can
// return a native miss only with finite data, regardless of cache reuse.
void ExtremeInputs() {
    Pair x;
    for(int axis=0;axis<3;++axis)x.q.axis[axis][axis]=1.f;
    x.q.flags=256;x.q.origin[2]=12.f;
    LastFace cache{};
    auto classify=[&](){return Apart(x.a,x.n,x.b,8,x.q,1.f,false,0,nullptr,&cache);};
    for(unsigned n:{3u,4u}) {
        x.n=n;
        Check(classify(),"finite reference separates");
        for(float f:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),
                     -std::numeric_limits<float>::infinity()}) {
            for(unsigned i=0;i<24;++i) {
                x.b[i]=f;
                Check(!classify(),"nonfinite B cannot cull");
                x.b[i]=0.f;
            }
            for(unsigned i=0;i<3*n;++i) {
                x.a[i]=f;
                Check(!classify(),"nonfinite A cannot cull");
                x.a[i]=0.f;
            }
            Check(classify(),"finite geometry restored");
        }
    }
}
// Real hkcd AABB collector 0x1605DC0. Stay inside supplied storage:
// heap growth needs the running world's allocator. A collector receives
// the original array of indices, filters and records full generation IDs.
void MotionHits(unsigned char* image) {
    using namespace crew::motionhits;
    constexpr unsigned n=kLocalIds;
    Scratch local;
    Hits out{nullptr,0,kExternal},other{nullptr,0,kExternal};
    Check(!local.Offer(nullptr),"null hit list");
    out.capacity=0;
    Check(!local.Offer(&out),"owned list left alone");
    out.capacity=kExternal;out.size=1;
    Check(!local.Offer(&out),"nonempty list left alone");
    out.size=0;
    Check(local.Offer(&out) && out.data==local.ids && out.size==0 &&
          out.capacity==(kExternal|n),"in-place hit list");
    Check(!local.Offer(&out) && !local.Offer(&other) && !other.data,"no nested scratch aliasing");
    Scratch nested;
    Check(nested.Offer(&other) && other.data!=out.data,"nested motion has independent storage");
    if(!image)return;
    struct QueryHead {void* unused;const void* filter;} query{};
    struct Collector {QueryHead* query;Hits* output;const void* bodies;};
    using Append=void(*)(Collector*,const std::uint32_t*,int);
    const auto append=reinterpret_cast<Append>(image+0x1605DC0);
    unsigned char bodies[0xB0*n]{};
    unsigned order[n];
    for(unsigned i=0;i<n;++i) {
        order[i]=(i*7+9)%n;
        const unsigned id=0x4A000000u|i;
        std::memcpy(bodies+i*0xB0+0x50,&id,4);
    }
    for(unsigned count=0;count<=n;++count) {
        out={nullptr,0,kExternal};
        if(!local.Offer(&out)){Check(false,"reusable list header");return;}
        Collector collector{&query,&out,bodies};
        append(&collector,order,static_cast<int>(count/2));
        append(&collector,order+count/2,static_cast<int>(count-count/2));
        Check(out.size==static_cast<int>(count) && out.capacity==(kExternal|n) && out.data==local.ids,
              "native hit size and capacity");
        for(unsigned i=0;i<count;++i)
            Check(out.data[i]==(0x4A000000u|order[i]),"native hit order and generation");
    }
    const unsigned invalid=0xFFFFFFFFu;
    std::memcpy(bodies+order[2]*0xB0+0x50,&invalid,4);
    out={nullptr,0,kExternal};
    if(!local.Offer(&out)){Check(false,"recycled list");return;}
    Collector collector{&query,&out,bodies};
    append(&collector,order,4);
    append(&collector,order,1);
    Check(out.size==4 && out.data[2]==(0x4A000000u|order[3]) && out.data[3]==out.data[0],
          "native invalid body and duplicate handling");
}
void MovingCorners() {
    // A changing hull does not invalidate a cached face. Every individual
    // corner, including the packed tail, can be its only point of contact.
    Pair x;
    x.q.flags=256;x.a[3]=2;x.a[7]=2;
    for(int i=0;i<3;++i)x.q.axis[i][i]=1;
    LastFace memo{};
    auto reject=[&] {return Apart(x.a,x.n,x.b,8,x.q,1.f,true,.1f,nullptr,&memo);};
    for(int i=0;i<8;++i)x.b[i*3]=3;
    for(int i=0;i<8;++i) {
        Check(reject(),"separated hull with cached sweep");
        x.b[i*3]=1;
        Check(!reject(),"single contacting hull corner on a cache hit");
        x.b[i*3]=3;
    }
    x.q.motion[0]=1.f;
    Check(!reject(),"contact only at the sweep end");
}
void Conditions() {
    // The origin lies inside the axis-aligned box but behind the
    // triangle's diagonal edge. A sweep towards the edge must survive.
    Pair edge;
    for(int i=0;i<3;++i)edge.q.axis[i][i]=1;
    edge.q.flags=256;
    const float triangle[]={2,-1,0, -1,2,0, 2,2,0};
    std::memcpy(edge.a,triangle,sizeof(triangle));
    bool plane=false;
    Check(Apart(edge.a,3,edge.b,8,edge.q,1,false,0,&plane) && plane,"diagonal edge separation");
    LastFace memo{};
    auto classify=[&](const Pair& item,bool second=false,float threshold=0.f) {
        return Apart(item.a,item.n,item.b,8,item.q,item.limit,second,threshold,nullptr,&memo);
    };
    Check(classify(edge) && classify(edge),"cache stable face");
    auto changed=edge;
    changed.q.translation[0]=-1;
    Check(!classify(changed),"translation not frozen on a cache hit");
    changed=edge;changed.b[0]=1;
    Check(!classify(changed),"new B tested on a cache hit");
    Check(!classify(edge,true,.8f),"new threshold tested on a cache hit");
    changed=edge;changed.q.radius[0]=.8f;
    Check(!classify(changed),"new radius tested on a cache hit");
    changed=edge;changed.q.origin[0]=-1;
    Check(!classify(changed),"new origin invalidates cached sweep");
    Check(classify(edge),"restored origin");
    changed=edge;changed.a[6]=0;changed.a[7]=0;
    Check(!classify(changed),"same buffer size, changed triangle");
    changed=edge;changed.b[0]=-1.f;
    Check(classify(changed),"unrotated basis");
    changed.q.axis[0][0]=-1.f;
    changed.q.axis[1][1]=-1.f;
    Check(!classify(changed),"changed basis invalidates cached directions");
    Check(classify(edge),"restored basis");
    edge.q.motion[0]=-2;
    Check(!edge.Rejected() && !classify(edge),"crosses the diagonal during the step");
    edge.q.motion[0]=0;
    Check(!Apart(edge.a,3,edge.b,8,edge.q,1,true,0.8f),"start distance in reach");
    edge.n=4;edge.a[9]=-1;edge.a[10]=-1;
    Check(!edge.Rejected() && !classify(edge),"fourth vertex spans separated edge");
    edge.n=3;edge.a[0]=std::numeric_limits<float>::quiet_NaN();
    Check(!edge.Rejected(),"no culling on invalid input");
    Pair x;
    for(int i=0;i<3;++i)x.q.axis[i][i]=1;
    x.q.flags=256;
    x.q.origin[0]=3;
    Check(x.Rejected(),"separated");
    Check(!x.Rejected(true),"unknown start threshold stays native");
    Check(Apart(x.a,x.n,x.b,8,x.q,1,true,0.1f),"whole sweep separated beyond start threshold");
    Check(!Apart(x.a,x.n,x.b,8,x.q,1,true,std::numeric_limits<float>::quiet_NaN()),"non-finite threshold");
    x.q.origin[0]=0.2f;
    Check(!Apart(x.a,x.n,x.b,8,x.q,1,true,0.15f),"inside start threshold margin");
    x.q.origin[0]=3;
    Result start{};
    start.hit=1;start.rest[3]=0.15f;
    Check(StartAccepted(start,0.15f) && !StartAccepted(start,0.14f),"native threshold equality is accepted");
    start.hit=0;
    Check(!StartAccepted(start,0.15f),"no start hit");
    x.q.motion[0]=-6;
    Check(!x.Rejected(),"both endpoints outside but sweep crosses");
    x.q.motion[0]=0;x.q.origin[0]=0.02f;
    Check(!x.Rejected(),"inside safety margin");
    x.q.origin[0]=3;x.q.flags=0;
    Check(!x.Rejected(),"unsupported mode");
    x.q.flags=256;x.limit=1.25f;
    Check(!x.Rejected(),"fraction");
    x.limit=1;x.q.initial[0]=0.1f;
    Check(!x.Rejected(),"nonzero start");
    x.q.initial[0]=0;x.b[3]=std::numeric_limits<float>::quiet_NaN();
    Check(!x.Rejected(),"non-finite vertex");
    x.b[3]=0;x.q.axis[0][1]=std::numeric_limits<float>::quiet_NaN();
    Check(!x.Rejected(),"non-finite basis");
}
} // namespace

int main(int argc,char** argv) {
    Conditions();PackedBoundary();ExtremeInputs();MovingCorners();MotionHits(nullptr);
    if(failures)return 1;
    if(argc!=2 || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES)return 77;
    auto* image=reinterpret_cast<unsigned char*>(LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES));
    if(!image)return 2;
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46 || nt->OptionalHeader.SizeOfImage!=0x22CE000)return 77;
    MotionHits(image);
    auto test=reinterpret_cast<Cast>(image+0x1484c40);
    std::mt19937 rng(34321);
    unsigned rejected=0,starts=0,discarded=0,planes=0;
    std::mt19937 translated(8219);
    LastFace cache;
    for(unsigned i=0;i<800000;++i) {
        Pair s;
        const float scales[]={.125f,1.f,10.f,100.f};
        Generate(s,scales[i%4],rng,i%3!=0);
        if(i>=400000) {
            // Irregular eight-vertex inputs, translated near the origin
            // and far from it. Preserve the same relative coordinates.
            std::uniform_real_distribution<float> shift(-3000.f,3000.f),relative(-1.f,1.f);
            for(int j=0;j<3;++j) {
                s.q.translation[j]=shift(translated);
                for(int k=0;k<8;++k)s.b[3*k+j]=s.q.translation[j]+relative(translated)*scales[i%4];
            }
            s.limit=static_cast<float>(i%257)/256.f;
        }
        const auto tree=Box<8>(s.b);
        auto serial=Box<4>(s.b);
        for(unsigned j=4;j<8;++j) {
            const auto v=j==7 ? Last(s.b+3*j) : _mm_loadu_ps(s.b+3*j);
            serial.lo=_mm_min_ps(serial.lo,v);serial.hi=_mm_max_ps(serial.hi,v);serial.sum=_mm_add_ps(serial.sum,v);
        }
        for(int k=0;k<3;++k) {
            Check(tree.lo.m128_f32[k]==serial.lo.m128_f32[k] && tree.hi.m128_f32[k]==serial.hi.m128_f32[k] &&
                  tree.sum.m128_f32[k]==serial.sum.m128_f32[k],"tree and serial bounds");
        }
        bool plane=false;
        const bool reject=Apart(s.a,s.n,s.b,8,s.q,s.limit,false,0,&plane);
        Check(Apart(s.a,s.n,s.b,8,s.q,s.limit,false,0,nullptr,&cache)==reject,"changed geometry or basis");
        auto other=s;
        other.q.translation[0]+=.75f;
        other.b[1]*=.25f;
        Check(Apart(other.a,other.n,other.b,8,other.q,other.limit,true,.25f,nullptr,&cache)==
              Apart(other.a,other.n,other.b,8,other.q,other.limit,true,.25f),"new B and start threshold");
        other.q.motion[0]+=4.f;
        Check(Apart(other.a,other.n,other.b,8,other.q,other.limit,false,0,nullptr,&cache)==other.Rejected(),"changed sweep");
        if(!reject)continue;
        if(plane)++planes;
        ++rejected;
        alignas(16) Result hit{};
        hit.fraction=s.limit;hit.hit=1;
        const bool native=test(s.a,s.n,s.b,8,&s.q,&hit,nullptr);
        Check(!native && !hit.hit,"a rejected pair must be a native miss");
        const float threshold=(i%97)*0.01f;
        if(!Apart(s.a,s.n,s.b,8,s.q,s.limit,true,threshold))continue;
        ++starts;
        alignas(16) Result sweep{},start{};
        sweep.fraction=s.limit;
        const bool contact=test(s.a,s.n,s.b,8,&s.q,&sweep,&start);
        if(start.hit) {
            ++discarded;
            const float nativeDistance=start.rest[3];
            Check(!Apart(s.a,s.n,s.b,8,s.q,s.limit,true,nativeDistance),
                  "equality at the native start distance must not be rejected");
        }
        Check(!contact && !sweep.hit && !StartAccepted(start,threshold),"neither collector may accept a separated pair");
    }
    std::printf("face/edge rejections %u\n",planes);
    Check(planes>10000,"extra geometric coverage");
    Check(rejected>100000 && starts>50000 && discarded>50000,"coverage");
    std::printf("start collector: %u native comparisons, %u out-of-range secondary results\n",starts,discarded);
    std::printf("havok cast: 800000 cases, %u native comparisons, %d failures\n",rejected,failures);
    return failures ? 1 : 0;
}
