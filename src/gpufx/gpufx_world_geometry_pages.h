// The primary mesh always wins. Only indexed faces beyond its verified
// prefix are paged. Repeated models use one local BLAS and independent
// TLAS transforms. Singletons share spatially ordered world-space pages.
#pragma once
#include "gpufx_world_mesh.h"
#include "gpufx_rays_pages.h"
#include <map>

namespace crew::gpufx::worldgeo {
inline rays::Actor ModelPose(const Placement& placement,const PartFrame& frame) noexcept {
    rays::Actor pose{};
    Store(pose.centre,placement.World(frame.local));
    const Vec3 units[]={{1,0,0},{0,1,0},{0,0,1}};
    for(unsigned i=0;i<3;++i) {
        const auto v=buildingmotion::Turn(frame.attitude,units[i]);
        Store(pose.axis[i],placement.axes.x*v.x+placement.axes.y*v.y+placement.axes.z*v.z);
    }
    return pose;
}
inline rays::LocalFace LocalTriangle(Vec3 a,Vec3 b,Vec3 c) noexcept {
    rays::LocalFace face;
    Store(face.a,a);Store(face.b,b);Store(face.c,c);
    return face;
}
// A model used at several distance tiers has the same source triangles
// but different primary prefixes. Track exact indexed intervals until
// the layer is sealed. A new placement can reuse an existing BLAS only
// when its whole interval is absent from that placement's other geometry.
struct StaticIntervals {
    static_assert(rays::kPageCount<=32);
    struct Range {
        const Surface* surface=nullptr;
        std::shared_ptr<rays::Page> page;
        unsigned begin=0,end=0;
    };
    std::array<Range,rays::kPageCount> ranges{};
    unsigned count=0;
    std::vector<unsigned> covered;
    explicit StaticIntervals(const std::vector<unsigned>& skipped) noexcept {
        try {covered=skipped;} catch(...) {}
    }
    void Record(const Surface* surface,const std::shared_ptr<rays::Page>& page,std::size_t begin,std::size_t end) noexcept {
        if(covered.empty() || count==ranges.size())return;
        ranges[count++]={surface,page,static_cast<unsigned>(begin),static_cast<unsigned>(end)};
    }
    void Mark(unsigned row,std::size_t end) noexcept {
        if(!covered.empty())covered[row]=static_cast<unsigned>(end);
    }
    // The builder has not published the layer yet. Preserve all poses and
    // logical triangles, merging only equal local bytes of the same source.
    void Coalesce(rays::StaticLayer& layer) {
        if(count<2 || count!=layer.pages.size())return;
        for(unsigned i=0;i<count;++i) {
            auto& dst=ranges[i];
            for(unsigned j=i+1;j<count;) {
                const auto& src=ranges[j];
                if(dst.surface!=src.surface || dst.begin!=src.begin || dst.end!=src.end ||
                   !dst.page->SameGeometry(*src.page)) {++j;continue;}
                auto& poses=dst.page->poses;
                poses.insert(poses.end(),src.page->poses.begin(),src.page->poses.end());
                ++layer.sharedPages;
                layer.sharedFaces+=src.end-src.begin;
                layer.unique-=src.end-src.begin;
                layer.pages.erase(layer.pages.begin()+j);
                for(unsigned k=j+1;k<count;++k)ranges[k-1]=std::move(ranges[k]);
                ranges[--count]={};
            }
        }
    }
    template<class Parts>
    void Reuse(const Parts& parts,rays::StaticLayer& layer) {
        if(!count || covered.empty() || layer.instances>=rays::kPageInstances)return;
        std::array<unsigned,rays::kPageCount> order{},overlap{};
        for(unsigned i=0;i<count;++i) {
            order[i]=i;
            const auto& a=ranges[i];
            for(unsigned j=0;j<count;++j) {
                const auto& b=ranges[j];
                if(a.surface==b.surface && a.begin<b.end && b.begin<a.end)overlap[i]|=1u<<j;
            }
        }
        std::sort(order.begin(),order.begin()+count,[&](unsigned a,unsigned b) {
            const auto n=ranges[a].page->faces.size(),m=ranges[b].page->faces.size();
            return n!=m ? n>m : a<b;
        });
        // Largest disjoint contribution first. Never remove a placement
        // or a page. The original near-to-far ordering breaks ties.
        std::vector<unsigned> assigned(parts.size());
        for(unsigned k=0;k<count;++k) {
            const auto i=order[k];
            const auto& r=ranges[i];
            for(unsigned row=0;row<parts.size();++row) {
                if(layer.instances==rays::kPageInstances)return;
                const auto& p=parts[row];
                if(p.surface.get()!=r.surface || covered[row]>r.begin ||
                   (assigned[row]&overlap[i]) || r.end>p.surface->sourceFaces)continue;
                r.page->poses.push_back(ModelPose(p.placement,p.frame));
                assigned[row]|=1u<<i;
                ++layer.instances;
                ++layer.reusedPoses;
                layer.triangles+=r.end-r.begin;
                layer.reusedFaces+=r.end-r.begin;
            }
        }
    }
};

template<class Parts>
rays::Layer BuildStaticLayer(const Parts& parts,const std::vector<unsigned>& skipped) {
    using namespace rays;
    if(parts.size()!=skipped.size())return {};
    struct Group {
        std::vector<unsigned> rows;
        unsigned count;
    };
    std::vector<Group> groups;
    std::map<std::pair<const Surface*,unsigned>,std::size_t> ids;
    std::size_t loose=0;
    for(unsigned i=0;i<parts.size();++i) {
        const auto& part=parts[i];
        const auto count=(std::min)(part.surface->sourceFaces,kMaxExtra);
        if(skipped[i]>=count)continue;
        const auto key=std::make_pair(part.surface.get(),skipped[i]);
        const auto entry=ids.emplace(key,groups.size());
        if(entry.second)groups.push_back({{},count-skipped[i]});
        groups[entry.first->second].rows.push_back(i);
        loose+=count-skipped[i];
    }
    if(groups.empty())return {};
    // Fit high-reuse model suffixes first. Do not waste a whole BLAS
    // page on an isolated small mesh when that would cost other coverage.
    std::stable_sort(groups.begin(),groups.end(),[](const Group& a,const Group& b) {
        return (a.rows.size()-1)*a.count>(b.rows.size()-1)*b.count;
    });
    auto layer=std::make_shared<StaticLayer>();
    const auto demand=loose;
    StaticIntervals intervals(skipped);
    std::vector<unsigned> residual;
    Mesh scratch;
    std::size_t steps=std::size_t(kPageFaces)*kPageCount*32;
    const auto unpack=[&](unsigned i) {
        scratch.clear();
        auto local=parts[i];
        local.emitted=0;
        local.frame={};
        local.placement={{},buildingmotion::Orientation({})};
        local.Fill(scratch,(std::min)(local.surface->sourceFaces,kMaxExtra),steps);
    };
    const auto pages=[](std::size_t n){return (n+kPageFaces-1)/kPageFaces;};
    for(const auto& g:groups) {
        const auto n=g.rows.size(),used=pages(g.count);
        const auto after=loose-n*g.count;
        const auto available=kPageCount-layer->pages.size();
        const auto packed=pages(after);
        if(n==1 || used>available ||
           (used+packed>available && used*kPageFaces>=n*g.count) ||
           layer->instances+n*used+(std::min)(available-used,packed)>kPageInstances) {
            residual.insert(residual.end(),g.rows.begin(),g.rows.end());continue;
        }
        const auto first=g.rows.front();
        unpack(first);
        // Anchor full pages to the model end, not the changing LOD
        // prefix. A camera crossing a tier now changes only the first
        // partial page. Identical tails can share a BLAS in both tiers.
        for(std::size_t j=skipped[first];j<scratch.size();) {
            auto page=std::make_shared<Page>();
            const auto end=j+1+(scratch.size()-j-1)%kPageFaces;
            page->faces.reserve(end-j);
            for(auto k=j;k<end;++k) {
                const auto& t=scratch[k];
                page->faces.push_back(LocalTriangle(Point(t.a),Point(t.b),Point(t.c)));
            }
            page->poses.reserve(n);
            for(auto row:g.rows) {
                page->poses.push_back(ModelPose(parts[row].placement,parts[row].frame));
                intervals.Mark(row,end);
            }
            intervals.Record(parts[first].surface.get(),page,j,end);
            layer->Add(std::move(page));j=end;
        }
        loose=after;
    }
    try {intervals.Coalesce(*layer);}
    catch(...) {} // a failed optional pose merge retains both original pages
    // Keep page contents stable when the order of equally near records
    // changes. A camera turn does not change the BLAS coordinates.
    std::stable_sort(residual.begin(),residual.end(),[&](unsigned a,unsigned b) {
        const auto x=parts[a].placement.offset,y=parts[b].placement.offset;
        const float cellX=std::floor(x.x/64.f),cellY=std::floor(y.x/64.f);
        if(cellX!=cellY)return cellX<cellY;
        if(x.z!=y.z)return x.z<y.z;
        if(x.x!=y.x)return x.x<y.x;
        return x.y<y.y;
    });
    const auto identity=ModelPose({{},buildingmotion::Orientation({})},{});
    std::shared_ptr<Page> page;
    for(auto i:residual) {
        if(layer->pages.size()==kPageCount || layer->instances==kPageInstances)break;
        unpack(i);
        const auto& p=parts[i];
        const auto world=[&](const float* v) {return p.placement.World(p.frame.Place(Point(v)));};
        for(std::size_t k=skipped[i];k<scratch.size();++k) {
            if(!page) {
                if(layer->pages.size()==kPageCount || layer->instances==kPageInstances)break;
                page=std::make_shared<Page>();
                page->faces.reserve(kPageFaces);page->poses.push_back(identity);
            }
            const auto& t=scratch[k];
            page->faces.push_back(LocalTriangle(world(t.a),world(t.b),world(t.c)));
            intervals.Mark(i,k+1);
            if(page->faces.size()==kPageFaces)layer->Add(std::move(page));
        }
    }
    if(page)layer->Add(std::move(page));
    if(layer->pages.empty())return {};
    if(layer->triangles<demand) {
        try {intervals.Reuse(parts,*layer);}
        catch(...) {} // retain the already complete primary and page set
    }
    return layer;
}
} // namespace crew::gpufx::worldgeo
