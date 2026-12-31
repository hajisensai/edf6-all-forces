#pragma once
#include "../native_material.h"
#include "../render_coverage.h"
#include <d3d11.h>
#include <intrin.h>

namespace crew::scenedraw::terrain {
using Byte=unsigned char;
using Index=std::uint64_t;
using edf::At;
using edf::Put;
using DrawFn=void(__fastcall*)(Byte*,Byte*,unsigned,void*);
constexpr unsigned kDraw=0x10EE90;
constexpr Index kMissing=~Index{0};

inline bool Matches(const Byte* base) noexcept {
    const auto signature=[base](unsigned start,unsigned end,unsigned expected) {
        unsigned h=2166136261u;
        for(unsigned i=start;i<end;++i)h=(h^base[i])*16777619u;
        return h==expected;
    };
    return signature(kDraw,0x10F991,0xA9E3EA26) && signature(0x11462E0,0x1146380,0x81C4BF1F) &&
           signature(0x113F4B0,0x113F4F0,0xBCA8B0F6) && material::Matches(base);
}

struct Parameter {unsigned rva,length;};
constexpr Parameter kNames[]={{0x1769788,14},{0x1769798,22},{0x17697B0,13},{0x17697C0,28},
                              {0x17697E0,14},{0x17697F0,6},{0x17697F8,18}};
struct Lookup {
    Index operator()(Byte* base,Byte* slot,unsigned i) const {
        // The native lookup only borrows its MSVC string. Force pointer storage even for short names.
        struct Name {const Byte* data;Index unused,length,capacity;};
        const Name name{base+kNames[i].rva,0,kNames[i].length,31};
        using Find=Index(*)(Byte*,const Name*);
        return reinterpret_cast<Find>(base+(i<5 ? 0x11462E0 : 0x11460F0))(slot,&name);
    }
};

inline void Constant(Byte* mat,Byte* definition,Index n,const Byte* src,unsigned limit) noexcept {
    if(n==kMissing)return;
    const auto* entry=At<Byte*>(definition,0x138)+n*0x18;
    auto* group=At<Byte*>(At<Byte*>(mat,0x38),At<Index>(entry,0)*8);
    auto* dest=At<Byte*>(group,0x30)+At<unsigned>(entry,8);
    const unsigned size=At<unsigned>(entry,0x10);
    const unsigned bytes=size<limit ? size : limit;
    // The uploader clears the flag. Equal bytes may already be waiting for that upload.
    if(std::memcmp(dest,src,bytes)==0)return;
    std::memcpy(dest,src,bytes);
    group[0x48]=1;
}

inline void Resource(Byte* base,Byte* mat,Index n,const Byte* src) {
    if(n==kMissing)return;
    auto* dest=At<Byte*>(At<Byte*>(At<Byte*>(mat,0xF8),n*8),0x10);
    if(std::memcmp(dest+8,src+8,0x20)==0)return;
    using Release=void(*)(Byte*);
    reinterpret_cast<Release>(base+0x113F4B0)(dest);
    Put(dest,0x18,At<Byte*>(src,0x18));
    auto* control=At<Byte*>(src,0x10);
    if(control)_InterlockedIncrement(reinterpret_cast<long*>(control+8));
    Put(dest,8,At<Byte*>(src,8));
    auto* old=At<Byte*>(dest,0x10);
    Put(dest,0x10,control);
    if(old)reinterpret_cast<Release>(base+0x52AF0)(old);
    Put(dest,0x20,At<Byte*>(src,0x20));
}

inline void State(Byte* ctx,unsigned offset,unsigned value,unsigned dirty) noexcept {
    if(At<unsigned>(ctx,offset)==value)return;
    Put(ctx,offset,value);
    Put(ctx,0x78,At<unsigned>(ctx,0x78)|dirty);
}

inline void WorldMatrix(Byte* base,Byte* ctx,ID3D11DeviceContext* d3d,const Byte* matrix) {
    auto* renderer=At<Byte*>(base,0x2139A98);
    alignas(16) unsigned transpose[4][4];
    for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)transpose[j][i]=At<unsigned>(matrix,16*i+4*j);
    using Upload=void(*)(Byte*,Byte*,const void*);
    reinterpret_cast<Upload>(base+0x113F860)(renderer+0x548,ctx,transpose);
    auto* holder=At<Byte*>(renderer,0x568);
    auto* buffer=holder ? At<ID3D11Buffer*>(holder,0) : nullptr;
    if(At<ID3D11Buffer*>(ctx,0xCD0)!=buffer) {
        Put(ctx,0xCD0,buffer);
        d3d->VSSetConstantBuffers(1,1,&buffer);
    }
}

class View {
    struct Parameters {Byte* definition;Index indices[7];};
    Parameters cache[8]{};
    unsigned depth=0,used=0;

    template<class Find>
    const Parameters& Resolve(Byte* base,Byte* slot,Byte* definition,Parameters& scratch,Find find) {
        for(unsigned i=0;i<used;++i)if(cache[i].definition==definition)return cache[i];
        auto& params=used<8 ? cache[used++] : scratch;
        params.definition=definition;
        for(unsigned i=0;i<7;++i)params.indices[i]=find(base,slot,i);
        return params;
    }
public:
    void Edge(bool begin) noexcept {
        // A map change can reuse definition addresses between outer views.
        if(begin) {
            if(depth++==0)used=0;
        } else if(depth)--depth;
    }

    template<class Find=Lookup>
    void Draw(Byte* base,int enabled,Byte* object,Byte* ctx,unsigned pass,void* camera,Find find={}) {
        if(!enabled || !depth)return reinterpret_cast<DrawFn>(base+kDraw)(object,ctx,pass,camera);
        if(pass!=0 && pass!=1 && pass!=3)return;

        // Streaming can replace the leaf and transform during a draw, so reuse the entry values for every chunk.
        auto* const leaf=At<Byte*>(object,0xC8);
        alignas(16) Byte world[64];
        std::memcpy(world,object+0xD0,sizeof world);

        using Toggle=void(*)(Byte*,Byte*,unsigned);
        using Vertices=void(*)(Byte*,unsigned,Byte*);
        using Bind=void(*)(Byte*,Byte*);
        using Flush=void(*)(Byte*,ID3D11DeviceContext*);
        const auto toggle=reinterpret_cast<Toggle>(base+0x112D0F0);
        toggle(base+0x2139A90,ctx,1);
        State(ctx,0x198,1,2);
        State(ctx,0x19C,1,2);
        State(ctx,0x1D4,3,4);
        reinterpret_cast<void(*)(Byte*)>(base+0x112CF50)(ctx);
        reinterpret_cast<Vertices>(base+0x113E840)(ctx,0,At<Byte*>(leaf,0x160));
        State(ctx,0x1F8,4,8);
        auto* d3d=At<ID3D11DeviceContext*>(ctx,8);
        WorldMatrix(base,ctx,d3d,world);

        const unsigned offset=pass==1 ? 0x48 : 0x28;
        for(Index i=0;i<At<Index>(leaf,0x180);++i) {
            auto* chunk=At<Byte*>(leaf,0x170)+i*0xA0;
            auto* set=At<Byte*>(object,0x78);
            const Index k=At<unsigned>(chunk,0x4C)+At<unsigned>(base,0x20B2BC8)*(At<Index>(set,0x78)/3);
            auto* h=At<Byte*>(At<Byte*>(set,0x68),k*0x10);
            const auto technique=At<Index>(h,offset);
            auto* holder=At<Byte*>(h,offset+8);
            auto* layout=holder ? At<ID3D11InputLayout*>(holder,0) : nullptr;
            if(At<ID3D11InputLayout*>(ctx,0x9C0)!=layout) {
                Put(ctx,0x9C0,layout);
                d3d->IASetInputLayout(layout);
            }
            auto* slot=h+0x10;
            auto* mat=At<Byte*>(slot,0);
            auto* definition=At<Byte*>(mat,0);
            Parameters scratch;
            const auto& n=Resolve(base,slot,definition,scratch,find).indices;
            Constant(mat,definition,n[0],chunk+0x30,8);
            Constant(mat,definition,n[1],chunk+0x38,8);
            Constant(mat,definition,n[2],chunk+0x40,8);
            Constant(mat,definition,n[3],base+0x1769780,8);
            Constant(mat,definition,n[4],world,sizeof world);
            Resource(base,mat,n[5],chunk+0x50);
            Resource(base,mat,n[6],chunk+0x78);
            material::Apply(base,ctx,mat,technique,0);
            auto* ib=At<Byte*>(chunk,0x28);
            reinterpret_cast<Bind>(base+0x113E680)(ctx,ib);
            const auto count=At<unsigned>(ib,0x28);
            if(At<unsigned>(ctx,0x78))reinterpret_cast<Flush>(base+0x11597E0)(ctx+0x20,d3d);
            d3d->DrawIndexed(count,0,0);
            coverage::TerrainDraw(d3d);
        }
        toggle(base+0x2139A90,ctx,0);
        if(At<int>(ctx,0x18)!=-1)Put(ctx,0x18,-1);
        reinterpret_cast<Flush>(base+0x1159190)(ctx+0x20,d3d);
    }
};
}  // namespace crew::scenedraw::terrain
