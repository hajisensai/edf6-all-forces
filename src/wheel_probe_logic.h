#pragma once
#include <cmath>
#include <initializer_list>
#include <cstdint>
#include <cstring>
#include <xmmintrin.h>

namespace crew::wheelprobe {
using Byte=unsigned char;
using Id=std::uint32_t;
constexpr unsigned kMaxVehicles=64,kMaxWheels=24,kMaxBodies=48;
constexpr float kMostShift=0.05f;
using BoxFn=void(__fastcall*)(void*,void*,const float*,const float*,const float*);
using CastFn=void(__fastcall*)(void*,void*,const void*,const Id*,int);
struct Native { Byte* image; BoxFn box; CastFn shape; CastFn ray; Byte* physics; };
struct Answer {
    Id kind;
    float from[3];
    const void* at;
    const void* shape;
    alignas(16) Byte hit[0xA0];
};
struct Prepared {
    const Byte* vehicle; const void* ctrl;
    unsigned answers,taken; bool ok;
    Answer answer[kMaxWheels];
};
template<class T> inline T Load(const void* p,std::size_t offset) noexcept {
    T x;
    std::memcpy(&x,static_cast<const Byte*>(p)+offset,sizeof x);
    return x;
}
template<class T> inline void Store(void* p,std::size_t offset,T x) noexcept {
    std::memcpy(static_cast<Byte*>(p)+offset,&x,sizeof x);
}
inline bool Eligible(const Byte* v,int remaining,bool player) noexcept {
    return !remaining && !player && !v[0x2E8] && !v[0x19C0] && Load<const void*>(v,0x1698);
}
template<class T> bool Remember(T (&seen)[kMaxVehicles],unsigned& size,const T& next) noexcept {
    if(size>=kMaxVehicles)return false;
    seen[size++]=next;
    return true;
}
inline const void* Body(const Native& n,Id id) noexcept {
    return reinterpret_cast<const void*(*)(void*,Id)>(n.image+0x11AD2E0)(n.physics+0x10,id);
}
inline const void* BodyEntry(const Byte* world,Id id) noexcept {
    const auto* reader=Load<const Byte*>(world,0x58)+0x20;
    const auto get=Load<const void*(*)(const void*,Id)>(Load<const Byte*>(reader,0),0x80);
    return get(reader,id);
}
inline const void* BodyShape(const Native& n,Id id) noexcept {
    // 0x11A9B60 resolves the saved key against the entry, not the wrapper returned by Body.
    const auto* entry=BodyEntry(n.physics+0x10,id);
    return entry ? Load<const void*>(entry,0x78) : nullptr;
}
struct Collector {
    alignas(16) Byte data[0x30];
    const Native* native;
    Id ids[kMaxBodies];
    bool overflow;
};
inline void __fastcall Collect(Collector* c,Id id) noexcept {
    const auto& n=*c->native;
    const auto* obj=reinterpret_cast<const void*(*)(Id)>(n.image+0x108260)(id);
    if(obj==Load<const void*>(c->data,0x28))return;
    const auto* w=Body(n,id);
    if(w && (reinterpret_cast<Id(*)(const void*)>(n.image+0x11B1240)(w)&31)==0x19)return;
    const auto count=Load<Id>(c->data,0x20);
    if(count>=kMaxBodies){c->overflow=true;return;}
    c->ids[count]=id;
    Store(c->data,0x20,count+1);
}
inline void Matrix(const Native& n,const void* transform,void* out) noexcept {
    reinterpret_cast<void(*)(const void*,void*)>(n.image+0x97D870)(transform,out);
}
inline bool Pose(const Native& n,const Byte* w,void* out,bool part) noexcept {
    if(!w || !reinterpret_cast<bool(*)(const void*)>(n.image+0x17E720)(w))return false;
    if(part && reinterpret_cast<int(*)(const void*)>(n.image+0x11B14A0)(w)==1)return false;
    const auto* transform=BodyEntry(Load<const Byte*>(w,0x100),Load<Id>(w,0xF0));
    if(!transform)return false;
    Matrix(n,transform,out);
    return true;
}
inline __m128 Transform(const Byte* m,const Byte* point) noexcept {
    const auto x=_mm_mul_ps(Load<__m128>(m,0),_mm_set1_ps(Load<float>(point,0)));
    const auto y=_mm_mul_ps(Load<__m128>(m,16),_mm_set1_ps(Load<float>(point,4)));
    const auto z=_mm_mul_ps(Load<__m128>(m,32),_mm_set1_ps(Load<float>(point,8)));
    return _mm_add_ps(_mm_add_ps(y,x),z);
}
inline void InitHit(const Native& n,Byte* hit) noexcept {
    std::memset(hit,0,0xA0);
    Store(hit,0,n.image+0x17E1370);
    std::memcpy(hit+0x10,n.image+0x1F82A30,16);
    Store(hit,0x50,0x7F7FFFEEu);
    for(unsigned offset=0x58;offset<=0x78;offset+=0x20) {
        Store(hit,offset,0xFFFFFFu);
        Store(hit,offset+4,0xFFFFFFFFu);
        hit[offset+8]=15;
        Store(hit,offset+16,std::uint16_t{0xFFFF});
    }
}
inline void Prepare(const Native& n,Prepared& dst) noexcept {
    dst.ok=false;dst.answers=dst.taken=0;
    const auto* v=dst.vehicle;
    const auto count=Load<std::uint64_t>(v,0x1730);
    const auto* wheels=Load<const Byte*>(v,0x1720);
    if(!count || count>kMaxWheels || !wheels || !n.physics)return;
    alignas(16) Byte shade[0x1B00]{},bones[32][0x50]{};
    bool filled[32]{};
    const auto boneCount=Load<std::uint64_t>(v,0x1708);
    Store(shade,0x1720,wheels);Store(shade,0x1730,count);
    Store(shade,0x16F8,bones);Store(shade,0x1708,boneCount);
    if(!Pose(n,Load<const Byte*>(v,0x1698),shade+0x16B0,false))return;
    alignas(16) Byte matrices[kMaxWheels][64];
    __m128 directions[kMaxWheels],points[kMaxWheels];
    __m128 lo=_mm_setzero_ps(),hi=lo;
    for(unsigned i=0;i<count;++i) {
        const Byte* wheel=wheels+i*0xE0;
        const int bone=Load<int>(wheel,0x14);
        const Byte* m=shade+0x16B0;
        if(bone>=0) {
            if(bone>=32 || static_cast<unsigned>(bone)>=boneCount)return;
            if(!filled[bone]) {
                const auto* table=Load<const Byte*>(v,0x16F8);
                const auto* parts=Load<const Byte*>(v,0x1398);
                if(!table || !parts)return;
                std::memcpy(bones[bone],table+bone*0x50,0x50);
                const int part=Load<int>(bones[bone],4);
                if(part<0)return;
                const auto* wrap=Load<const Byte*>(parts+std::size_t(part)*0xC0,0x50);
                if(!Pose(n,wrap,bones[bone]+16,true))return;
                filled[bone]=true;
            }
            m=bones[bone]+16;
        }
        const auto d=Transform(m,wheel+0x30);
        directions[i]=d;
        points[i]=_mm_add_ps(Transform(m,wheel+0x20),_mm_mul_ps(Load<__m128>(m,48),_mm_set1_ps(Load<float>(wheel,0x2C))));
        reinterpret_cast<void(*)(const Byte*,Byte*,unsigned)>(n.image+0x678480)(shade,matrices[i],i);
        const auto* shape=Load<const Byte*>(wheel,8);
        __m128 bounds[2];
        if(shape) {
            const auto* table=Load<const Byte*>(n.image,0x20F1930);
            Load<void(*)(const Byte*,const Byte*,__m128*)>(table,shape[0x18]*0x100+0x18)(shape,matrices[i],bounds);
        } else bounds[0]=bounds[1]=Load<__m128>(matrices[i],48);
        const auto low=_mm_min_ps(bounds[0],_mm_add_ps(bounds[0],d));
        const auto high=_mm_max_ps(bounds[1],_mm_add_ps(bounds[1],d));
        lo=i ? _mm_min_ps(lo,low) : low;
        hi=i ? _mm_max_ps(hi,high) : high;
    }
    alignas(16) float center[4],half[4];
    _mm_store_ps(center,_mm_mul_ps(_mm_add_ps(hi,lo),_mm_set1_ps(0.5f)));
    _mm_store_ps(half,_mm_mul_ps(_mm_sub_ps(hi,lo),_mm_set1_ps(0.5f)));
    center[3]=half[3]=1;
    center[1]+=Load<float>(n.image,0x179F8D4);
    half[1]+=Load<float>(n.image,0x1C36990);
    Collector c{};
    c.native=&n;
    const auto slot=&Collect;
    std::memcpy(c.data,v+0x19C8,sizeof c.data);
    Store(c.data,0,&slot);Store(c.data,0x18,c.ids);Store(c.data,0x20,0u);
    Store(c.data,0x24,0x80000000u|kMaxBodies);Store(c.data,0x28,v);
    n.box(&c,n.physics+16,center,center,half);
    if(c.overflow)return;
    for(unsigned i=0;i<count;++i) {
        const auto* wheel=wheels+i*0xE0;
        const auto type=Load<Id>(wheel,0);
        if(type>1 || (type==1 && !wheel[0x10]))continue;
        auto& a=dst.answer[dst.answers++];
        alignas(16) Byte request[0x70]{};
        auto end=_mm_add_ps(points[i],_mm_mul_ps(directions[i],_mm_set1_ps(Load<float>(wheel,0x40))));
        Id filter=Load<Id>(wheel,4);
        const float w=_mm_cvtss_f32(_mm_shuffle_ps(points[i],points[i],255));
        if(type==1) {
            a.kind=1;
            Store(request,0,Load<const Byte*>(wheel,8));
            Matrix(n,matrices[i],request+16);
            Store(request,0x50,end);Store(request,0x5C,w);
            if(Load<Id>(v,0x1520)==1)
                filter=reinterpret_cast<Id(*)(void*)>(n.image+0x106100)(Load<void*>(n.image,0x20B2970));
            Store(request,0x60,filter);Store(request,0x64,10u);
        } else {
            a.kind=2;
            const auto radius=_mm_mul_ps(directions[i],_mm_set1_ps(Load<float>(wheel,0x5C)));
            Store(request,0,_mm_sub_ps(points[i],radius));Store(request,12,w);
            Store(request,16,_mm_add_ps(end,radius));Store(request,28,w);
            Store(request,32,filter);
        }
        std::memcpy(a.from,request+(type ? 0x40 : 0),12);
        InitHit(n,a.hit);
        (type ? n.shape : n.ray)(n.physics+16,a.hit,request,c.ids,Load<int>(c.data,0x20));
        const bool hit=Load<Id>(a.hit,12)!=0;
        const Id body=Load<Id>(a.hit,0x78);
        a.at=hit ? Body(n,body) : nullptr;
        a.shape=a.at ? BodyShape(n,body) : nullptr;
        // These can refer to the worker's temporary Havok stack.
        for(unsigned offset:{0x70u,0x90u,0x98u})Store(a.hit,offset,std::uintptr_t{0});
    }
    dst.ok=true;
}
inline const Answer* Take(const Native& n,Prepared& p,Id kind,const void* request) noexcept {
    if(!p.ok || p.taken>=p.answers)return nullptr;
    const auto& a=p.answer[p.taken++];
    if(a.kind!=kind)return nullptr;
    float dist2=0;
    for(unsigned j=0;j<3;++j) {
        const float d=Load<float>(request,(kind==1 ? 0x40 : 0)+4*j)-a.from[j];
        if(!std::isfinite(d))return nullptr;
        dist2+=d*d;
    }
    if(dist2>kMostShift*kMostShift)return nullptr;
    if(Load<Id>(a.hit,12)) {
        const Id body=Load<Id>(a.hit,0x78);
        if(!a.at || Body(n,body)!=a.at || !a.shape || BodyShape(n,body)!=a.shape)return nullptr;
    }
    return &a;
}
struct Fingerprint { unsigned first,end; std::uint64_t digest; };
constexpr Fingerprint signatures[]={
    {0x67B560,0x67CBA1,0x15C0A2EC33F3115Bull}, {0x678480,0x678634,0xA3F6AE962110617Aull},
    {0x11A8750,0x11A8A86,0x0E6E4D4418708F02ull}, {0x11A7480,0x11A77B6,0x8857472A41F96BE5ull},
    {0x11A70B0,0x11A7480,0xF308DCA280547F25ull}, {0x6735A0,0x6735F7,0x14BAC470F3C8D16Full},
    {0x668320,0x668556,0x091A9C22B2FE123Full}, {0x11B1240,0x11B1260,0x051B28730B59A0ABull},
    {0x67DAF0,0x67DC2C,0xE2038CF7E8603864ull}, {0x127130,0x127149,0x78ED6EAF2DCC1E55ull},
    {0xD93980,0xD939E4,0x94343A9EA1D2D57Full}
};
struct Call { unsigned site,target; };
constexpr Call calls[]={{0x67B931,0x11A70B0},{0x67BE74,0x11A8750},{0x67C264,0x11A7480},{0x673C86,0x67B560}};
template<class Verify,class Apply>
unsigned InstallChecked(Byte* base,Verify verify,Apply apply) noexcept {
    for(const auto& s:signatures) {
        unsigned site=0,count=0;
        Byte original[10]{};
        const auto digest=[&]() {
            std::uint64_t h=0xCBF29CE484222325ull;
            for(unsigned i=s.first;i<s.end;++i)
                h=(h^(i>=site && i-site<count ? original[i-site] : base[i]))*1099511628211ull;
            return h;
        };
        if(digest()!=s.digest && (!verify(s.first,site,count,original) || site<s.first || site>=s.end ||
           !count || count>sizeof original || count>s.end-site || digest()!=s.digest))return s.first;
    }
    for(auto c:calls)if(base[c.site]!=0xE8 || Load<Id>(base,c.site+1)!=c.target-c.site-5)return c.site;
    return apply();
}
} // namespace crew::wheelprobe
