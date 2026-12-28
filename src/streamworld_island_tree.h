// A per-publication broadphase index. Every island has the seven
// original layer rows. The stock SIMD AABB reader (0x15FB510) walks
// these nodes, then 0x1605CC0 returns the ID at +0x50 in the caller's
// verified holder. Nodes store slots, never body/shape pointers.
#pragma once
#include "streamworld_island_cast.h"
#include <array>
#include <cstddef>
#include <limits>

namespace crew::streamworld::islands::tree {
using Plane=std::array<float,6>;
using Axes=std::array<std::array<float,4>,6>;
struct alignas(16) Node {
    Axes bounds{};
    Id child[4]{};
    unsigned char leaf=0,visible=1,tail[14]{};
};
static_assert(sizeof(Node)==128 && offsetof(Node,child)==0x60 && offsetof(Node,leaf)==0x70);
struct Member {Plane range;Id slot;};
inline Plane Project(const Area& area,const Extent& extent,double padding) noexcept {
    // Narrow queries use full body IDs and geometry. The projected
    // slabs are conservative and can never remove an edge by rounding.
    const auto down=[](double x) {return std::nextafter(static_cast<float>(x),-INFINITY);};
    const auto up=[](double x) {return std::nextafter(static_cast<float>(x),INFINITY);};
    return {down(extent.lo[0]-area.x-padding),up(extent.hi[0]-area.x+padding),
            -1.e9f,1.e9f,down(extent.lo[1]-area.z-padding),up(extent.hi[1]-area.z+padding)};
}
inline void Copy(Axes& output,unsigned column,const Plane& values) noexcept {
    for(unsigned i=0;i<6;++i)output[i][column]=values[i];
}
struct Page {
    std::vector<Node> nodes;
    unsigned parts=0;
    unsigned Branch(Member* input,unsigned n,Plane& span) {
        const auto here=static_cast<unsigned>(nodes.size());
        nodes.emplace_back();
        Node out;
        // An empty lane has an inverted range, disjoint from any
        // admissible request. Slot zero remains a valid body.
        constexpr Plane vacant{1.e30f,-1.e30f,1.e30f,-1.e30f,1.e30f,-1.e30f};
        for(unsigned i=0;i<4;++i)Copy(out.bounds,i,vacant);
        span=vacant;
        for(unsigned i=0;i<n;++i)for(unsigned a=0;a<6;a+=2) {
            span[a]=(std::min)(span[a],input[i].range[a]);
            span[a+1]=(std::max)(span[a+1],input[i].range[a+1]);
        }
        if(n<=4) {
            out.leaf=1;
            for(unsigned i=0;i<n;++i) {
                Copy(out.bounds,i,input[i].range);out.child[i]=input[i].slot;
            }
        } else {
            const unsigned a=span[1]-span[0]>=span[5]-span[4] ? 0 : 4;
            std::sort(input,input+n,[a](const Member& l,const Member& r){
                const double u=double(l.range[a])+l.range[a+1],v=double(r.range[a])+r.range[a+1];
                return u==v ? l.slot<r.slot : u<v;
            });
            for(unsigned i=0;i<4;++i) {
                const auto first=i*n/4,last=(i+1)*n/4;
                Plane child;
                out.child[i]=Branch(input+first,last-first,child);
                Copy(out.bounds,i,child);
            }
        }
        nodes[here]=out;
        return here;
    }
    void Build(std::vector<Member>& rows) {
        nodes.clear();
        parts=static_cast<unsigned>(rows.size());
        if(!parts)return;
        nodes.reserve(parts+2);
        nodes.emplace_back(); // node 0 sentinel, node 1 root
        Plane bounds;
        Branch(rows.data(),parts,bounds);
    }
};
struct Collector {
    const void* methods=nullptr;
    unsigned char flags=1,stop=0;
    Id* ids=nullptr;
    unsigned used=0,capacity=0;
    static void Push(Collector* sink,Id id,float) noexcept {
        if(sink->used==sink->capacity){sink->stop=1;return;}
        sink->ids[sink->used++]=id;
    }
};
struct Context {const void* query;const void* bodies;Collector* receiver;};
static_assert(offsetof(Collector,stop)==9 && sizeof(Context)==24 && offsetof(Context,receiver)==16);
struct Index {
    std::array<Page,kLimit*kLayers> pages;
    Frame frame{};
    unsigned roots=0,nodes=0;
    bool Build(const Directory& directory,const Body* bodies,std::size_t n) {
        frame={};roots=nodes=0;
        if(!bodies || !n || n!=directory.entries.size() || n>0x100000u || !directory.count || !directory.frame.scene)return false;
        std::array<std::vector<Member>,kLimit*kLayers> source;
        for(unsigned i=0;i<n;++i) {
            const auto& row=directory.entries[i];
            const auto& body=bodies[i];
            if(body.id!=row.id || body.layer!=row.layer || row.layer>=kLayers || row.island>=kLimit ||
               !detail::Valid(body.bounds))return false;
            const auto& area=directory.areas[row.island];
            if(!area.size || !(body.bounds.Reach(area.x,area.z)<=kReach))return false;
            source[row.island*kLayers+row.layer].push_back({Project(area,body.bounds,0.),row.id&0xFFFFFFu});
        }
        for(unsigned i=0;i<source.size();++i) {
            auto& page=pages[i];
            page.Build(source[i]);
            roots+=page.parts!=0;nodes+=static_cast<unsigned>(page.nodes.size());
        }
        frame=directory.frame;
        return true;
    }
    // Only the call receives the current body array. Nothing in the
    // index keeps the reader, scene, callbacks, or that array alive.
    template<class Native>
    bool Visit(const Directory& dir,Frame current,const Body* roster,const void* base,std::size_t capacity,
               unsigned group,const cast::Path& ray,std::vector<Id>& out,Native native) const {
        out.clear();
        if(!roster || !base || !frame.scene || !(dir.frame==frame) || !(current==frame) ||
           group>=kLimit || !dir.areas[group].size || !(ray.radius>=0. && ray.radius+1.<=kShiftRoom) ||
           dir.entries.empty() || (dir.entries.back().id&0xFFFFFFu)>=capacity)return false;
        Extent request;
        for(const double* p:{ray.start,ray.finish}) {
            if(!(std::abs(p[0])<1.e9 && std::abs(p[1])<1.e9 && std::abs(p[2])<1.e9))return false;
            request.Add(p[0],p[2]);
        }
        alignas(16) Axes volume;
        const auto values=Project(dir.areas[group],request,1.+ray.radius);
        for(unsigned i=0;i<4;++i)Copy(volume,i,values);
        const void* methods[]={nullptr,nullptr,nullptr,reinterpret_cast<const void*>(&Collector::Push)};
        out.resize(dir.areas[group].size);
        Collector sink{methods,1,0,out.data(),0,static_cast<unsigned>(out.size())};
        alignas(16) const unsigned char filter[0x50]{};
        const Context scope{filter,base,&sink};
        for(unsigned layer=0;layer<kLayers;++layer) {
            const auto& page=pages[group*kLayers+layer];
            if(!page.parts)continue;
            std::uintptr_t relative=0;
            relative=reinterpret_cast<std::uintptr_t>(page.nodes.data())-reinterpret_cast<std::uintptr_t>(&relative);
            const auto first=sink.used;
            if(!native(&relative,&volume,&scope,1u) || sink.stop || sink.used-first>page.parts)return false;
            for(unsigned i=first;i<sink.used;++i) {
                const auto* row=dir.Find(current,out[i]);
                if(!row || row->layer!=layer || row->island!=group)return false;
            }
        }
        out.resize(sink.used);
        std::sort(out.begin(),out.end(),[](Id a,Id b){return (a&0xFFFFFFu)<(b&0xFFFFFFu);});
        if(std::adjacent_find(out.begin(),out.end())!=out.end())return false;
        // The AABB of an oblique segment can cover a lot of empty
        // terrain. Refine by its exact double segment before dispatch.
        unsigned keep=0;
        for(Id id:out) {
            const auto* row=dir.Find(current,id);
            if(!row)return false;
            const auto& body=roster[row-dir.entries.data()];
            if(body.id!=id)return false;
            cast::Interval span;
            if(cast::Clip(ray,body.bounds,span))out[keep++]=id;
        }
        out.resize(keep);
        return true;
    }
};
} // namespace crew::streamworld::islands::tree
