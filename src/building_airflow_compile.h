// Receives immutable, copied model coordinates and game-thread records.
// No game, render, or native collision calls on the compiler thread.
#pragma once
#include "building_airflow_state.h"
#include <unordered_map>

namespace crew::buildingair::geometry {
struct Job {
    std::uint64_t epoch=0,stamp=0,revision=0;
    Vec3 shift{};
    std::shared_ptr<const geo::Shapes> models;
    using Records=std::vector<std::shared_ptr<const Observation>>;
    std::shared_ptr<const Records> records;
};
class Compiler {
    std::uint64_t epoch=0;
    std::shared_ptr<const geo::Shapes> models;
    // The CPU archive is immutable from Warm until the pack and every
    // published observation have let it go. Cache analysis only for meshes
    // actually requested, scoped by that identity rather than by name.
    using Source=std::weak_ptr<const geo::Shapes>;
    std::map<Source,Library,std::owner_less<>> libraries;
    std::unordered_map<std::uint64_t,Parcel> cache;
    std::weak_ptr<const Job::Records> priorRecords;
    std::weak_ptr<const Published> prior;
    static const Profile* Find(const geo::Shapes& src,Library& lib,const std::wstring& key) {
        if(key.empty())return nullptr;
        const auto old=lib.find(key);
        if(old!=lib.end())return &old->second;
        const auto model=src.physical.find(key);
        if(model==src.physical.end() || model->second.empty())return nullptr;
        return &lib.try_emplace(key,Inspect(key,model->second)).first->second;
    }
    // A rotated neighbour can overlap the box of a corner triangle
    // without crossing the passage. In the prism frame the separating
    // axes are its three axes, the triangle normal and nine edge pairs.
    static bool Intrudes(const Gap& g,const Part& part,const geo::PhysicalModel& mesh,float depth) {
        const Vec3 half{g.width*.5f-.015f,g.height*.5f-.015f,depth}; // same jamb clearance as Intersects
        const auto project=[&](Vec3 p) {
            const auto d=part.frame.Place(p)-g.center;
            return Vec3{Dot(d,Across(g.normal)),d.y,Dot(d,g.normal)};
        };
        bool clear=true;
        const auto visit=[&](Vec3 u,Vec3 v,Vec3 w) {
            const auto a=project(u),b=project(v),c=project(w);
            const auto outside=[&](Vec3 n) {
                const auto h=Dot({std::abs(n.x),std::abs(n.y),std::abs(n.z)},half);
                if(!h)return false;
                const auto x=Dot(n,a),y=Dot(n,b),z=Dot(n,c);
                return (std::min)({x,y,z})>=h || (std::max)({x,y,z})<=-h;
            };
            if(outside({1,0,0}) || outside({0,1,0}) || outside({0,0,1}) || outside(Cross(b-a,c-a)))return true;
            for(const auto d:{b-a,c-b,a-c})
                if(outside({0,d.z,-d.y}) || outside({-d.z,0,d.x}) || outside({d.y,-d.x,0}))return true;
            clear=false;return false;
        };
        for(const auto& p:mesh)
            if(!geo::WalkFaces(p.vertices,p.indices.data(),p.indices.size(),p.strip,visit) || !clear)return true;
        return false;
    }
    // Probe rays cover only the immediate throat. A different object
    // (including a streamed neighbour) can stand between two clear
    // throats. Invalidate only the through path, never either aperture.
    // This pass applies to the publication, not the cached host parcel:
    // removing the obstruction must restore the original association.
    template<class Aborted>
    bool CheckRoutes(Scene& scene,const Job::Records& records,Aborted aborted) {
        if(records.size()<2)return true;
        struct Route {Gap volume;float depth;std::size_t first;};
        std::vector<Route> paths;
        const auto origin=Point(scene.origin);
        float reach=0;
        for(std::size_t i=0;i<scene.openings.size();++i) {
            const auto& a=scene.openings[i];
            if(a.opposite<=i+1)continue;
            const auto& b=scene.openings[a.opposite-1];
            const auto start=Point(a.center)-origin,end=Point(b.center)-origin;
            const auto n=Point(a.normal);
            const Gap g{(start+end)*.5f,n,(std::max)(a.width,b.width),(std::max)(a.height,b.height)};
            const float depth=.5f*std::abs(Dot(n,end-start));
            reach=(std::max)(reach,std::abs(n.x)*depth+.5f*std::abs(n.z)*g.width);
            paths.push_back({g,depth,i});
        }
        if(paths.empty())return true;
        std::sort(paths.begin(),paths.end(),[](const Route& a,const Route& b) {
            return a.volume.center.x<b.volume.center.x;
        });
        // Test placement bounds first. Only potentially overlapping
        // buildings need a walk of parts, and only an intersecting part
        // needs its own original indexed faces.
        for(const auto& p:records) {
            if(aborted())return false;
            if(!p || !p->id || !p->parts || p->parts->size()!=p->present.size())continue;
            const auto& b=*p;
            const auto& axes=b.world.axes;
            const auto& parts=*b.parts;
            geo::Bounds hull;
            for(std::size_t i=0;i<parts.size();++i)if(b.present[i]) {
                hull.Add(Point(parts[i].bounds.lo));hull.Add(Point(parts[i].bounds.hi));
            }
            if(!hull.set)continue;
            const auto c=b.world.World((hull.low+hull.high)*.5f),half=(hull.high-hull.low)*.5f;
            // DSTR endpoints are quantized. Admit a conservative broad
            // phase, then apply the usual measured prism in model space.
            const auto hx=std::abs(axes.x.x)*half.x+std::abs(axes.z.x)*half.z+reach+2*geo::kTolerance;
            const auto inverse=[&](Vec3 v){return Vec3{Dot(v,axes.x),Dot(v,axes.y),Dot(v,axes.z)};};
            auto it=std::lower_bound(paths.begin(),paths.end(),c.x-hx,
                [](const Route& r,float x){return r.volume.center.x<x;});
            for(;it!=paths.end() && it->volume.center.x<=c.x+hx;++it) {
                auto& a=scene.openings[it->first];
                if(!a.opposite || a.building==b.id)continue;
                const auto& v=it->volume;
                const auto n=inverse(v.normal);
                const Gap g{inverse(v.center-b.world.offset),n,v.width,v.height};
                const float depth=it->depth;
                const Vec3 span{std::abs(n.x)*depth+.5f*std::abs(n.z)*g.width,.5f*g.height,
                                std::abs(n.z)*depth+.5f*std::abs(n.x)*g.width};
                const auto overlaps=[&](Vec3 lo,Vec3 hi) {
                    const auto low=g.center-span,high=g.center+span;
                    return lo.x<=high.x+geo::kTolerance && hi.x>=low.x-geo::kTolerance &&
                           lo.z<=high.z+geo::kTolerance && hi.z>=low.z-geo::kTolerance &&
                           lo.y<=high.y+geo::kTolerance && hi.y>=low.y-geo::kTolerance;
                };
                if(!overlaps(hull.low,hull.high))continue;
                for(std::size_t j=0;j<parts.size();++j) {
                    if(!b.present[j])continue;
                    const auto& part=parts[j];
                    const auto lo=Point(part.bounds.lo),hi=Point(part.bounds.hi);
                    if(!overlaps(lo,hi))continue;
                    const auto d=(lo+hi)*.5f-g.center,h=(hi-lo)*.5f;
                    const auto outside=[&](Vec3 axis,float radius) {
                        return std::abs(Dot(d,axis))>radius+std::abs(axis.x)*(h.x+geo::kTolerance)+
                                                           std::abs(axis.z)*(h.z+geo::kTolerance);
                    };
                    if(outside(n,depth) || outside(Across(n),g.width*.5f))continue;
                    const auto& src=b.streamed ? b.shapes : models;
                    const auto* fit=src ? Find(*src,libraries[src],part.name) : nullptr;
                    if(fit && geo::Fits(fit->bounds,part.frame,geo::MeshEnvelope(*src,part.name.c_str(),part.frame,part.bounds)) &&
                       !Intrudes(g,part,src->physical.at(part.name),depth))continue;
                    scene.openings[a.opposite-1].opposite=0;
                    a.opposite=0;
                    break;
                }
            }
        }
        return true;
    }
public:
    template<class Aborted>
    std::shared_ptr<const Published> Build(const Job& job,Aborted aborted) {
        if(epoch!=job.epoch || models!=job.models) {
            cache.clear();libraries.clear();models=job.models;epoch=job.epoch;
            prior.reset();priorRecords.reset();
        }
        if(aborted())return {};
        // The game thread freezes record order, model identity and every
        // transform. A probe refresh can reuse this exact geometry and
        // survey index while publishing a fresh immutable opening array.
        if(job.records && priorRecords.lock()==job.records) {
            const auto old=prior.lock();
            if(old && old->scene && old->scene->stamp==job.stamp &&
               old->requestedShift.x==job.shift.x && old->requestedShift.y==job.shift.y &&
               old->requestedShift.z==job.shift.z) {
                auto refreshed=std::make_shared<Published>(*old);
                auto next=std::make_shared<Scene>(*old->scene);
                next->revision=job.revision;
                for(const auto& r:refreshed->probes)
                    next->openings[r.index].open=r.check->clear.load(std::memory_order_relaxed);
                refreshed->scene=std::move(next);prior=refreshed;
                return refreshed;
            }
        }
        const Job::Records empty;
        const auto& records=job.records ? *job.records : empty;
        auto out=std::make_shared<Published>();
        out->epoch=job.epoch;out->requestedShift=job.shift;
        auto scene=std::make_shared<Scene>();
        scene->stamp=job.stamp;scene->revision=job.revision;Store(scene->origin,job.shift);
        scene->geometryRevision=job.records ? job.revision : 0;
        std::unordered_map<std::uint64_t,Parcel> next;
        next.reserve(records.size());
        std::size_t blocks=0,openings=0,probes=0;
        for(const auto& b:records) {
            if(aborted())return {};
            if(!b || !b->id)continue;
            auto& parcel=next[b->id];
            const auto it=cache.find(b->id);
            if(it!=cache.end() && it->second.source==b)parcel=std::move(it->second);
            else {
                const auto& src=b->streamed ? b->shapes : models;
                auto* lib=src ? &libraries[src] : nullptr;
                parcel=Assemble(b,[&](const std::wstring& key){return lib ? Find(*src,*lib,key) : nullptr;},
                  [&](const std::wstring& name) -> const geo::PhysicalModel* {
                    if(!src || name.empty())return nullptr;
                    const auto it=src->physical.find(name);
                    return it==src->physical.end() || it->second.empty() ? nullptr : &it->second;
                  });
            }
            if(b->streamed) {
                ++out->streams;
                if(b->parts)out->parts+=b->parts->size();
                out->measured+=parcel.measured;
            }
            if(scene->origin[0] || scene->origin[1] || scene->origin[2])PreserveCentres(scene->origin,parcel);
            blocks+=parcel.blocks.size();openings+=parcel.openings.size();probes+=parcel.probes.size();
        }
        cache.swap(next);
        next.clear();
        for(auto it=libraries.begin();it!=libraries.end();) {
            if(it->first.expired())it=libraries.erase(it);
            else ++it;
        }
        scene->blocks.reserve(blocks);scene->openings.reserve(openings);out->probes.reserve(probes);
        for(const auto& b:records) {
            if(aborted())return {};
            if(b && b->id)Append(cache.at(b->id),*scene,out->probes);
        }
        if(!CheckRoutes(*scene,records,aborted))return {};
        // A separate placement can intrude even when the original model
        // is empty inside. A conservative foreign body overlap invalidates
        // the enclosure; it never invalidates a window probe.
        auto& rooms=scene->enclosures;
        rooms.erase(std::remove_if(rooms.begin(),rooms.end(),[&](const Enclosure& r) {
            for(const auto& p:scene->blocks) {
                if(p.building==r.building)continue;
                const auto c=Point(p.center)-Point(scene->origin);
                if(c.y+p.half[1]<=r.bottom || c.y-p.half[1]>=r.top)continue;
                const float u=r.ax*c.x+r.az*c.z,v=r.ax*c.z-r.az*c.x;
                const float a=std::abs(r.ax*p.axisX[0]+r.az*p.axisX[2]);
                const float b=std::abs(r.ax*p.axisX[2]-r.az*p.axisX[0]);
                const float x=a*p.half[0]+b*p.half[2],z=b*p.half[0]+a*p.half[2];
                if(u+x>r.x0 && u-x<r.x1 && v+z>r.z0 && v-z<r.z1)return true;
            }
            return false;
        }),rooms.end());
        // Index only verified candidates. The simulation thread retains
        // ownership of all new ray results and sees immutable geometry.
        out->bins.Build(out->probes.size(),[&](std::size_t i) {
            return scene->openings[out->probes[i].index].center;
        });
        out->scene=std::move(scene);
        prior=out;priorRecords=job.records;
        return out;
    }
};
}  // namespace crew::buildingair::geometry
