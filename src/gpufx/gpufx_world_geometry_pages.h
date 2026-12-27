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
        for(std::size_t j=skipped[first];j<scratch.size();j+=kPageFaces) {
            auto page=std::make_shared<Page>();
            const auto end=(std::min)(j+kPageFaces,scratch.size());
            page->faces.reserve(end-j);
            for(auto k=j;k<end;++k) {
                const auto& t=scratch[k];
                page->faces.push_back(LocalTriangle(Point(t.a),Point(t.b),Point(t.c)));
            }
            page->poses.reserve(n);
            for(auto row:g.rows)page->poses.push_back(ModelPose(parts[row].placement,parts[row].frame));
            layer->Add(std::move(page));
        }
        loose=after;
    }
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
            if(page->faces.size()==kPageFaces)layer->Add(std::move(page));
        }
    }
    if(page)layer->Add(std::move(page));
    if(layer->pages.empty())return {};
    return layer;
}
} // namespace crew::gpufx::worldgeo
