// Navigation and terrain extents differ, particularly on the Steel Tide
// apron. Read the installed small-agent graph, not the material or camera
// bounds. The area is a hint for choosing the router, never a walking test.
// Data layout: pylib/nvmd.py and pylib/import_navmesh.py. No game addresses.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace crew::streamnav {
namespace domain {
struct Span {
    const unsigned char* data=nullptr;
    std::size_t length=0;
    bool Holds(std::size_t off,std::size_t n) const noexcept {
        return off<=length && n<=length-off;
    }
    // The caller validated the enclosing record and its stride first.
    template<class T> T Get(std::size_t off) const noexcept {
        T value;std::memcpy(&value,data+off,sizeof value);return value;
    }
    std::uint32_t U(std::size_t off) const noexcept {return Get<std::uint32_t>(off);}
    std::uint32_t ChunkLength(std::size_t off) const noexcept {
        const auto* p=data+off;
        return std::uint32_t(p[0]&63u)<<24 | std::uint32_t(p[1])<<16 | std::uint32_t(p[2])<<8 | p[3];
    }
    Span Chunk(const char* type) const noexcept {
        for(std::size_t off=0;Holds(off,8);) {
            const std::size_t size=ChunkLength(off);
            if(size<8 || !Holds(off,size))return {};
            if(std::memcmp(data+off+4,type,4)==0)return {data+off+8,size-8};
            off+=size;
        }
        return {};
    }
};
constexpr unsigned kMaxSections=1023;
inline unsigned Sections(Span meta) noexcept {
    if(!meta.Holds(0,44) || std::memcmp(meta.data,"DMVN",4)!=0 || meta.U(4)!=0x130)return 0;
    const unsigned n=meta.U(40),off=meta.U(36);
    if(!n || n>kMaxSections || off<44 || !meta.Holds(off,n*4u))return 0;
    bool seen[kMaxSections]{};
    for(unsigned i=0;i<n;++i) {
        const auto id=meta.U(off+4u*i);
        if(id>=kMaxSections || seen[id])return 0;
        seen[id]=true;
    }
    return n;
}
struct Items {
    Span pool,index;
    Span Item(unsigned id,unsigned stride,unsigned upper) const noexcept {
        const std::size_t key=std::size_t(id)*12;
        if(!id || !index.Holds(key,12))return {};
        const unsigned offset=index.U(key+4),count=index.U(key+8);
        const std::size_t length=std::size_t(count)*stride;
        if(!count || count>upper || !pool.Holds(offset,length))return {};
        return {pool.data+offset,length};
    }
};
struct Section {Span faces,edges,vertices;};
} // namespace domain

class Domain {
    // A bit means some projected navigation face intersects this 8 m
    // square. Keep gaps in an irregular graph and its exact outer bounds.
    // The actual route, layer, clearance and height still come from the
    // existing agent or from physical floor queries.
    static constexpr float kCell=8.f;
    static constexpr unsigned kMaxSide=4096;
    std::vector<std::uint64_t> cells_;
    float lo_[2]{1.e7f,1.e7f},hi_[2]{-1.e7f,-1.e7f};
    unsigned nx_=0,nz_=0;
    unsigned Index(float coordinate,unsigned axis) const noexcept {
        return static_cast<unsigned>(std::clamp((coordinate-lo_[axis])/kCell,0.f,
                                              static_cast<float>((axis ? nz_ : nx_)-1u)));
    }
    bool AddVertices(domain::Span vertices) noexcept {
        for(std::size_t i=0;i<vertices.length;i+=16) {
            for(unsigned a=0;a<2;++a) {
                const float v=vertices.Get<float>(i+8*a);
                if(!(std::fabs(v)<1.e7f))return false;
                lo_[a]=(std::min)(lo_[a],v);hi_[a]=(std::max)(hi_[a],v);
            }
        }
        return true;
    }
    void Mark(unsigned row,unsigned first,unsigned last) noexcept {
        const auto a=row*nx_+first,b=row*nx_+last;
        const auto left=~std::uint64_t{0}<<(a%64),right=~std::uint64_t{0}>>(63-b%64);
        if(a/64==b/64){cells_[a/64]|=left&right;return;}
        cells_[a/64]|=left;cells_[b/64]|=right;
        for(auto i=a/64+1;i<b/64;++i)cells_[i]=~std::uint64_t{0};
    }
    bool AddFaces(const domain::Section& s,std::size_t& work) noexcept {
        // Project each convex face as horizontal row spans. Rasterise only
        // the actual polygon, even for a very long, diagonal bridge.
        constexpr unsigned kMostEdges=512; // NW_SEIYU_NIGHT contains a 329-edge plaza
        float px[kMostEdges],pz[kMostEdges];
        for(std::size_t i=0;i<s.faces.length;i+=16) {
            const std::size_t start=s.faces.U(i);
            const unsigned count=s.faces.Get<std::uint16_t>(i+8);
            if(count<3 || count>kMostEdges || !s.edges.Holds(start*20,count*20) || work<count)return false;
            work-=count;
            float low=hi_[1],high=lo_[1];
            for(unsigned k=0;k<count;++k) {
                const std::size_t vertex=s.edges.U((start+k)*20);
                if(!s.vertices.Holds(vertex*16,16))return false;
                px[k]=s.vertices.Get<float>(vertex*16);
                pz[k]=s.vertices.Get<float>(vertex*16+8);
                low=(std::min)(low,pz[k]);high=(std::max)(high,pz[k]);
            }
            const unsigned bottom=Index(low,1),top=Index(high,1);
            for(unsigned row=bottom;row<=top;++row) {
                const float a=lo_[1]+row*kCell,b=a+kCell;
                float left=hi_[0],right=lo_[0];
                if(work<count)return false;
                work-=count;
                const auto visit=[&](float v) {left=(std::min)(left,v);right=(std::max)(right,v);};
                for(unsigned k=0,j=count-1;k<count;j=k++) {
                    if(pz[k]>=a && pz[k]<=b)visit(px[k]);
                    if(pz[k]==pz[j])continue;
                    for(const float level:{a,b})if((pz[j]<level)!=(pz[k]<level))
                        visit(px[j]+(px[k]-px[j])*((level-pz[j])/(pz[k]-pz[j])));
                }
                if(left<=right)Mark(row,Index(left,0),Index(right,0));
            }
        }
        return true;
    }
public:
    bool Initialize(domain::Span hkt,unsigned sections) {
        if(!sections || sections>domain::kMaxSections || !hkt.Holds(0,8) || hkt.ChunkLength(0)!=hkt.length)return false;
        const auto tag=hkt.Chunk("TAG0");
        const domain::Items items{tag.Chunk("DATA"),tag.Chunk("INDX").Chunk("ITEM")};
        const auto root=items.Item(1,4,1);
        if(!root.data || items.index.length%12)return false;
        const auto variants=items.Item(root.U(0),12,sections*3);
        if(variants.length!=sections*36u)return false;
        std::vector<domain::Section> nav;
        nav.reserve(sections);
        std::size_t bytes=0;
        for(unsigned i=0;i<sections;++i) {
            const auto title=items.Item(variants.U(i*36),1,64);
            const std::string expected="NavMesh"+std::to_string(i);
            if(title.length!=expected.size()+1 || std::memcmp(title.data,expected.c_str(),title.length))return false;
            const auto m=items.Item(variants.U(i*36+8),112,1);
            if(!m.data)return false;
            const domain::Section s{items.Item(m.U(0),16,1u<<22),items.Item(m.U(4),20,1u<<23),
                                    items.Item(m.U(8),16,1u<<22)};
            bytes+=s.faces.length+s.edges.length+s.vertices.length;
            if(!s.faces.data || !s.edges.data || !s.vertices.data || bytes>hkt.length || !AddVertices(s.vertices))return false;
            nav.push_back(s);
        }
        if(!(hi_[0]>lo_[0] && hi_[1]>lo_[1]))return false;
        nx_=1u+static_cast<unsigned>((hi_[0]-lo_[0])/kCell);
        nz_=1u+static_cast<unsigned>((hi_[1]-lo_[1])/kCell);
        if(nx_>kMaxSide || nz_>kMaxSide)return false;
        cells_.assign((nx_*nz_+63)/64,0);
        std::size_t work=64u*1024*1024;
        for(const auto& s:nav)if(!AddFaces(s,work))return false;
        return true;
    }
    bool Contains(double x,double z) const noexcept {
        if(cells_.empty() || !(x>=lo_[0] && x<=hi_[0] && z>=lo_[1] && z<=hi_[1]))return false;
        const auto n=Index(static_cast<float>(z),1)*nx_+Index(static_cast<float>(x),0);
        return (cells_[n/64]&(std::uint64_t{1}<<(n%64)))!=0;
    }
    float Min(unsigned a) const noexcept {return lo_[a];}
    float Max(unsigned a) const noexcept {return hi_[a];}
};

// Accessed only under the streamed world's existing reader/writer lock.
inline std::unique_ptr<const Domain> activeDomain;
inline bool BakedAt(double x,double z) noexcept {return activeDomain && activeDomain->Contains(x,z);}
inline void SetDomain(std::unique_ptr<const Domain> value) noexcept {activeDomain=std::move(value);}
template<class Read>
std::unique_ptr<const Domain> LoadDomain(const wchar_t* dir,const wchar_t* name,Read read) noexcept {
    try {
        const auto path=std::wstring(dir)+L"\\Mods\\MAP\\"+name+L".NAVMESH";
        const auto meta=read(path+L".NVMD",32u<<20);
        const auto n=domain::Sections({meta.data(),meta.size()});
        if(!n)return {};
        const auto hkt=read(path+L".HKT",96u<<20);
        auto result=std::make_unique<Domain>();
        if(result->Initialize({hkt.data(),hkt.size()},n))return result;
    } catch(...) {} // The physical grid can walk without a graph.
    return {};
}
} // namespace crew::streamnav
