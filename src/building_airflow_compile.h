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
