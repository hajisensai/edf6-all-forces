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
    std::vector<std::shared_ptr<const Observation>> records;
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
        }
        auto out=std::make_shared<Published>();
        out->epoch=job.epoch;
        auto scene=std::make_shared<Scene>();
        scene->stamp=job.stamp;scene->revision=job.revision;Store(scene->origin,job.shift);
        std::unordered_map<std::uint64_t,Parcel> next;
        next.reserve(job.records.size());
        std::size_t blocks=0,openings=0,probes=0;
        for(const auto& b:job.records) {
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
            blocks+=parcel.blocks.size();openings+=parcel.openings.size();probes+=parcel.probes.size();
        }
        cache.swap(next);
        next.clear();
        for(auto it=libraries.begin();it!=libraries.end();) {
            if(it->first.expired())it=libraries.erase(it);
            else ++it;
        }
        scene->blocks.reserve(blocks);scene->openings.reserve(openings);out->probes.reserve(probes);
        for(const auto& b:job.records) {
            if(aborted())return {};
            if(b && b->id)Append(cache.at(b->id),*scene,out->probes);
        }
        // Index only verified candidates. The simulation thread retains
        // ownership of all new ray results and sees immutable geometry.
        out->bins.Build(out->probes.size(),[&](std::size_t i) {
            return scene->openings[out->probes[i].index].center;
        });
        out->scene=std::move(scene);
        return out;
    }
};
}  // namespace crew::buildingair::geometry
