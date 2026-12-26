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
    Library library;
    std::unordered_map<std::uint64_t,Parcel> cache;
    const Profile* Find(const std::wstring& key) {
        if(!models)return nullptr;
        const auto model=models->physical.find(key);
        if(model==models->physical.end() || model->second.empty())return nullptr;
        const auto old=library.find(key);
        if(old!=library.end())return &old->second;
        return &library.try_emplace(key,Inspect(key,model->second)).first->second;
    }
public:
    template<class Aborted>
    std::shared_ptr<const Published> Build(const Job& job,Aborted aborted) {
        if(epoch!=job.epoch || models!=job.models) {
            cache.clear();library.clear();models=job.models;epoch=job.epoch;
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
            else parcel=Assemble(b,[&](const std::wstring& key){return Find(key);},
              [&](const std::wstring& name) -> const geo::PhysicalModel* {
                if(!models || name.empty())return nullptr;
                const auto it=models->physical.find(name);
                return it==models->physical.end() || it->second.empty() ? nullptr : &it->second;
              });
            blocks+=parcel.blocks.size();openings+=parcel.openings.size();probes+=parcel.probes.size();
        }
        cache.swap(next);
        scene->blocks.reserve(blocks);scene->openings.reserve(openings);out->probes.reserve(probes);
        for(const auto& b:job.records) {
            if(aborted())return {};
            if(b && b->id)Append(cache.at(b->id),*scene,out->probes);
        }
        out->scene=std::move(scene);
        return out;
    }
};
}  // namespace crew::buildingair::geometry
