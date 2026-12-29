// Static MDB refinement uses the original, validated index stream.
// The simulation thread records immutable owners and placements only.
// No native object, effect, physics body or render device enters the job.
#pragma once
#include "gpufx_world_mesh.h"
#include "gpufx_world_geometry_pages.h"
#include "../building_airflow_state.h"
#include <cstring>

namespace crew::gpufx::worldgeo {
struct DetailPlan {
    struct Part {
        std::shared_ptr<const Surface> surface;
        const PhysicalModel* physical; // same immutable Shapes owner as surface
        PartFrame frame;
        Placement placement;
        unsigned emitted;
        std::uint16_t ownerIndex=rays::kTrackedOwners;
        unsigned Missing() const noexcept {return surface->sourceFaces-emitted;}
        bool Same(const Part& other) const noexcept {
            return surface==other.surface && physical==other.physical && emitted==other.emitted &&
                   !std::memcmp(&frame,&other.frame,sizeof(frame)) &&
                   !std::memcmp(&placement,&other.placement,sizeof(placement));
        }
        void Fill(Mesh& out,std::size_t quota,std::size_t& steps) const {
            const auto& faces=surface->faces;
            const std::size_t start=out.size(),end=start+quota;
            constexpr Vec3 colour{.29f,.286f,.27f};
            const auto place=[&](Vec3 p){return placement.World(frame.Place(p));};
            // First lift the distance-dependent LOD to the preselected
            // faces. Only then spend the rest on the smaller details.
            for(std::size_t i=emitted;i<faces.size() && out.size()<end;++i) {
                const auto& f=faces[i];
                Triangle(out,place(f.a),place(f.b),place(f.c),colour);
            }
            if(out.size()>=end || !steps || surface->sourceFaces<=faces.size())return;
            // Identify the ranked faces by their original three positions.
            // Scratch storage is local to the worker. No source indices
            // inflate the stream pack or compete with aperture geometry.
            static_assert(offsetof(Facet,weight)==9*sizeof(float));
            struct Entry {const Facet* face;unsigned copies;};
            const auto less=[](const Entry& a,const Entry& b) {
                return std::memcmp(a.face,b.face,offsetof(Facet,weight))<0;
            };
            std::array<Entry,kMeshFaces> ranked;
            for(std::size_t i=0;i<faces.size();++i)ranked[i]={&faces[i],1};
            std::sort(ranked.begin(),ranked.begin()+faces.size(),less);
            std::size_t distinct=0;
            for(std::size_t i=0;i<faces.size();++i) {
                if(distinct && !less(ranked[distinct-1],ranked[i]))++ranked[distinct-1].copies;
                else ranked[distinct++]=ranked[i];
            }
            for(const auto& piece:*physical) {
                const bool valid=WalkFaces(piece.vertices,piece.indices.data(),piece.indices.size(),piece.strip,
                    [&](Vec3 a,Vec3 b,Vec3 c) {
                        const auto normal=Cross(b-a,c-a);
                        const auto weight=Dot(normal,normal);
                        if(!(weight>1.e-6f) || !std::isfinite(weight))return true;
                        if(weight>=kMinWeight || surface->FineOnly()) {
                            const Facet f{a,b,c,weight};
                            const Entry query{&f,1};
                            const auto last=ranked.begin()+distinct;
                            const auto hit=std::lower_bound(ranked.begin(),last,query,less);
                            if(hit!=last && hit->copies && !less(query,*hit)) {
                                --hit->copies;return true;
                            }
                        }
                        Triangle(out,place(a),place(b),place(c),colour);
                        return out.size()<end;
                    },&steps);
                if(!valid) {out.resize(start);return;}
                if(out.size()>=end || !steps)return;
            }
        }
    };
    std::vector<Part> parts,deferred;
    std::size_t wanted=0,deferredFaces=0;
    std::size_t Requested() const noexcept {return wanted+deferredFaces;}
    // Static roots already observed by the existing physical inspection.
    // Only immutable descriptors and copied draw/body flags leave the
    // simulation thread. The native owner binding is never published.
    struct Observed {
        std::shared_ptr<const buildingair::geometry::Observation> data;
        rays::ObservedIdentity identity;
        Placement placement;
    };
    std::shared_ptr<const Shapes> observedModels;
    std::vector<Observed> observed;
    Vec3 observer{};
    std::uint64_t observedAt=0;
    bool recovered=false; // frozen at survey start, including the naming cache
    bool Pending() const noexcept {return Requested() || !observed.empty();}
    bool SameObserved(const DetailPlan& other) const noexcept {
        if(observed.size()!=other.observed.size())return false;
        if(observed.empty())return true;
        if(recovered!=other.recovered || observedModels!=other.observedModels || !(Distance2(observer,other.observer)<=16.f))return false;
        for(std::size_t i=0;i<observed.size();++i) {
            const auto& a=observed[i];
            const auto& b=other.observed[i];
            if(a.data!=b.data || a.identity!=b.identity || !a.identity || !a.identity->Current(other.observedAt) ||
               std::memcmp(&a.placement,&b.placement,sizeof(Placement)))return false;
        }
        return true;
    }
    // Called only after ExactPart validated the current live pose, the
    // DSTR envelope and the source identity. Never reuse a moving island.
    bool Include(const std::shared_ptr<const Shapes>& owner,const wchar_t* key,const Surface& model,
                 const PartFrame& frame,const Placement& placement,std::size_t emitted,bool afterLimit=false) noexcept {
        if((!afterLimit && !emitted) || emitted>model.faces.size() || model.faces.size()>kMeshFaces ||
           model.sourceFaces<=emitted || model.invalid || !owner || !key)return false;
        try {
            const auto it=owner->physical.find(key);
            if(it==owner->physical.end() || it->second.empty())return false;
            if(owner->Resolve(key)!=&model)return false;
            auto& destination=afterLimit ? deferred : parts;
            destination.push_back({std::shared_ptr<const Surface>(owner,&model),&it->second,frame,placement,
                                   static_cast<unsigned>(emitted)});
            (afterLimit ? deferredFaces : wanted)+=model.sourceFaces-emitted;
            return true;
        } catch(...) {return false;}
    }
    bool Defer(const std::shared_ptr<const Shapes>& owner,const wchar_t* key,const Surface& model,
               const PartFrame& frame,const buildingdata::Part& expected,const Placement& placement,Vec3 eye) noexcept {
        if(!Matches(model,frame,expected) ||
           !(Distance2(eye,placement.World(Point(expected.centre)))<=kReach*kReach))return false;
        return Include(owner,key,model,frame,placement,0,true);
    }
    enum class FineResult { rejected,primary,deferred };
    FineResult FinePart(const std::shared_ptr<const Shapes>& owner,const wchar_t* key,const Surface& surface,
                        const PartFrame& frame,const buildingdata::Part& expected,const buildingdata::Part& proxy,
                        const Placement& placement,const RigidMove* move,Vec3 eye,Mesh& out,std::size_t limit) {
        if(!owner || !key || !Matches(surface,frame,expected) || owner->Resolve(key)!=&surface ||
           (!surface.FineOnly() && owner->names.count(key)))return FineResult::rejected;
        const auto physical=owner->physical.find(key);
        if(physical==owner->physical.end() || physical->second.empty())return FineResult::rejected;
        const auto begin=out.size();
        // A fine model can spend only the primary slots previously
        // occupied by its own DSTR proxy. A hollow or interior panel
        // uses a fully deferred exact mesh, never a sealed box.
        if(!AppendPart(proxy,placement,move,eye,out,limit)) {
            if(!move && Defer(owner,key,surface,frame,expected,placement,eye))return FineResult::deferred;
            return FineResult::rejected;
        }
        out.resize(begin);
        if(!ExactPart(surface,frame,expected,placement,move,eye,out,begin+kBoxTriangles) ||
           out.size()==begin)return FineResult::rejected;
        if(!move && surface.sourceFaces>out.size()-begin)
            Include(owner,key,surface,frame,placement,out.size()-begin,true);
        return FineResult::primary;
    }
    void AppendObserved(Mesh& result,std::size_t& remaining) const {
        if(!observedModels || observed.empty() || !remaining ||
           (result.layer && result.layer->extra && result.layer->extra->Full()))return;
        auto guard=std::make_shared<rays::ObservationGuard>();
        DetailPlan additional;
        unsigned examined=0;
        for(const auto& r:observed) {
            if(guard->identities.size()==rays::kTrackedOwners)break;
            if(!r.identity || !r.identity->Current(observedAt) || !r.data || r.data->streamed ||
               r.data->id!=std::uint64_t(r.identity->stamp.record)+1 || !r.data->parts ||
               r.data->present.size()!=r.data->parts->size())continue;
            const auto before=additional.deferred.size();
            for(std::size_t k=0;k<r.data->present.size() && examined<rays::kMaxInstances;++k) {
                ++examined;
                if(r.data->present[k]!=(buildingair::geometry::drawn|buildingair::geometry::body))continue;
                const auto& part=r.data->parts->at(k);
                if(part.name.empty())continue;
                const auto* shape=observedModels->Resolve(part.name.c_str(),recovered);
                if(!shape)continue;
                if(additional.Defer(observedModels,part.name.c_str(),*shape,part.frame,part.bounds,r.placement,observer))
                    additional.deferred.back().ownerIndex=static_cast<std::uint16_t>(guard->identities.size());
            }
            if(additional.deferred.size()!=before)guard->identities.push_back(r.identity);
            if(examined>=rays::kMaxInstances)break;
        }
        if(!additional.deferredFaces || guard->Live(observedAt).none())return;
        auto layer=result.layer ? std::make_shared<rays::StaticLayer>(*result.layer) :
                                  std::make_shared<rays::StaticLayer>();
        const auto previous=layer->extra ? layer->extra->triangles : 0u;
        StaticIntervals empty(std::vector<unsigned>(additional.deferred.size(),0u));
        auto next=BuildExtraLayer(additional.deferred,empty,layer->extra,&remaining);
        if(!next || next->triangles<=previous || next->triangles-previous>additional.deferredFaces ||
           guard->Live(observedAt).none())return;
        layer->beforeObservation=result.layer;
        layer->priorExtra=layer->extra;
        layer->extra=std::move(next);
        layer->observedRoots=static_cast<unsigned>(guard->identities.size());
        layer->observedParts=static_cast<unsigned>(additional.deferred.size());
        layer->observedFaces=static_cast<unsigned>(additional.deferredFaces);
        layer->observedAdded=layer->extra->triangles-previous;
        layer->guard=std::move(guard);
        // This view contains no primary world triangles or references
        // to the prior building layer. It shares only guarded model
        // pages, for use while an unrelated near building is changing.
        try {
            auto rolling=std::make_shared<rays::ExtraLayer>();
            rolling->residentOnly=true;
            const auto begin=layer->priorExtra ? layer->priorExtra->pages.size() : 0u;
            for(auto i=begin;i<layer->extra->pages.size();++i) {
                const auto& page=layer->extra->pages[i];
                if(page->owners.empty() && page->contributors.none())continue;
                rolling->pages.push_back(page);
                rolling->instances+=static_cast<unsigned>(page->poses.size());
                rolling->unique+=static_cast<unsigned>(page->faces.size());
                rolling->triangles+=static_cast<unsigned>(page->poses.size()*page->faces.size());
            }
            if(!rolling->pages.empty()) {
                auto preview=std::make_shared<rays::StaticLayer>();
                preview->extra=std::move(rolling);
                preview->guard=layer->guard;
                layer->observationOnly=std::move(preview);
            }
        } catch(...) {} // keep the finished scene even without a preview
        result.layer=std::move(layer);
    }
    // An observation may disappear while the worker is refreshing other
    // roots. Carry only the intersection with the new immutable owners.
    rays::OwnerMask MissingOwners(const rays::ObservationGuard& guard,const DetailPlan& old) const noexcept {
        using Table=std::array<const Observed*,rays::kTrackedOwners>;
        Table before{},present{};
        const auto less=std::less<const rays::ObservedOwner*>{};
        const auto prepare=[&](Table& table,const auto& items) {
            std::size_t n=0;
            for(const auto& r:items)if(r.identity && n<table.size())table[n++]=&r;
            std::sort(table.begin(),table.begin()+n,[&](const Observed* a,const Observed* b){
                return less(a->identity.get(),b->identity.get());
            });
            return n;
        };
        const auto a=prepare(before,old.observed),b=prepare(present,observed);
        const auto locate=[&](const Table& table,std::size_t count,const rays::ObservedIdentity& key)->const Observed* {
            const auto end=table.begin()+count;
            const auto it=std::lower_bound(table.begin(),end,key.get(),
                [&](const Observed* item,const rays::ObservedOwner* owner){return less(item->identity.get(),owner);});
            return it!=end && (*it)->identity==key ? *it : nullptr;
        };
        rays::OwnerMask removed;
        for(std::size_t i=0;i<guard.identities.size() && i<removed.size();++i) {
            const auto& owner=guard.identities[i];
            const auto* prior=locate(before,a,owner);
            const auto* current=locate(present,b,owner);
            if(!prior || !current || !owner->Current(observedAt) || prior->data!=current->data ||
               std::memcmp(&prior->placement,&current->placement,sizeof(Placement)))removed.set(i);
        }
        return removed;
    }
    bool Same(const DetailPlan& other) const noexcept {
        if(parts.size()!=other.parts.size() || wanted!=other.wanted ||
           deferred.size()!=other.deferred.size() || deferredFaces!=other.deferredFaces)return false;
        for(std::size_t i=0;i<parts.size();++i)if(!parts[i].Same(other.parts[i]))return false;
        for(std::size_t i=0;i<deferred.size();++i)if(!deferred[i].Same(other.deferred[i]))return false;
        return true;
    }
    std::shared_ptr<const Mesh> Build(const Mesh& base,std::size_t primaryCount) const {
        // A provisional publication may already carry verified geometry
        // after the fresh terrain. Never feed that suffix back as primary.
        if(!Pending() || primaryCount>base.size() || primaryCount>rays::kMaxExtra)return {};
        std::size_t remaining=kMaxIndices;
        auto room=ExtraRoom(primaryCount);
        auto out=std::make_shared<Mesh>();
        out->reserve(primaryCount+(std::min<std::size_t>)(room,wanted));
        out->insert(out->end(),base.begin(),base.begin()+primaryCount);
        // A single very detailed model must not starve the other verified
        // buildings. Use a common fill level, then break ties in the
        // already stable near-to-far order of the source observations.
        unsigned level=room;
        if(wanted>room) {
            unsigned low=0,high=room;
            while(low<high) {
                const unsigned mid=(low+high+1)/2;
                std::size_t sum=0;
                for(const auto& part:parts)sum+=(std::min)(mid,part.Missing());
                if(sum<=room)low=mid;else high=mid-1;
            }
            level=low;
            for(const auto& part:parts)room-=(std::min)(level,part.Missing());
        } else room=0;
        // Repeated degenerate strips cannot consume unlimited CPU work.
        std::size_t steps=std::size_t(rays::kMaxExtra)*32;
        std::vector<unsigned> skipped;
        bool overflow=wanted>ExtraRoom(primaryCount);
        if(overflow) {
            try {skipped.reserve(parts.size());}
            catch(...) {overflow=false;}
        }
        for(const auto& part:parts) {
            unsigned quota=(std::min)(level,part.Missing());
            if(room && quota<part.Missing()){++quota;--room;}
            const auto before=out->size();
            if(quota)part.Fill(*out,quota,steps);
            if(overflow)skipped.push_back(part.emitted+static_cast<unsigned>(out->size()-before));
        }
        if(overflow) {
            try {out->layer=BuildStaticLayer(parts,skipped,&remaining);}
            catch(...) {} // all already selected faces stay available
        }
        if(deferredFaces) {
            try {
                // Never reorder earlier optional geometry when admitting
                // a suffix. The original page limit remains the fallback.
                auto layer=out->layer ? std::make_shared<rays::StaticLayer>(*out->layer) :
                                        std::make_shared<rays::StaticLayer>();
                std::vector<unsigned> emitted;
                emitted.reserve(deferred.size());
                for(const auto& item:deferred)emitted.push_back(item.emitted);
                StaticIntervals empty(emitted);
                const auto prior=layer->extra ? layer->extra->triangles : 0u;
                std::size_t suffixBudget=kMaxIndices;
                const auto more=BuildExtraLayer(deferred,empty,layer->extra,&suffixBudget);
                remaining=(std::min)(remaining,suffixBudget);
                if(more && more->triangles>prior && more->triangles-prior<=deferredFaces) {
                    layer->extra=more;out->layer=std::move(layer);
                }
            } catch(...) {} // preserve the already constructed layer
        }
        if(!observed.empty()) {
            try {AppendObserved(*out,remaining);}
            catch(...) {} // inspection extensions can never replace the guaranteed scene
        }
        if(out->size()==primaryCount && !out->layer)return {};
        return out;
    }
    std::shared_ptr<const Mesh> Build(const Mesh& base) const {return Build(base,base.size());}
};

// The two sides of a ticket never access a mutable mesh concurrently.
// A published result has a release/acquire edge. The worker never
// references a camera, its ticket slot or a previous publication.
inline void CompleteDetail(const Details& ticket,const std::shared_ptr<const Mesh>& base) noexcept {
    try {ticket->resolved=ticket->plan->Build(*base,ticket->baseCount);}
    catch(...) {ticket->resolved.reset();}
    ticket->ready.store(true,std::memory_order_release);
}
template<class Start>
inline void Refine(const std::shared_ptr<Mesh>& base,DetailPlan&& plan,Details& ticket,Start start) noexcept {
    if(!base || !plan.Pending() || base->size()>rays::kMaxExtra){ticket.reset();return;}
    try {
        const auto primaryCount=base->size();
        if(ticket && !ticket->ready.load(std::memory_order_acquire) && ticket->baseCount==primaryCount &&
           ticket->plan->Same(plan) && ticket->plan->SameObserved(plan)) {
            // A busy worker can span more than one 200 ms survey. Reuse
            // its ticket only for the identical immutable source prefix.
            auto original=ticket->input.lock();
            if(original && original->size()>=primaryCount && (!primaryCount ||
               !std::memcmp(original->data(),base->data(),primaryCount*sizeof(rays::Triangle)))) {
                if(original.get()!=base.get()) {
                    base->insert(base->end(),original->begin()+primaryCount,original->end());
                    base->layer=original->layer;
                    base->suppressed=original->suppressed;
                }
                return;
            }
        }
        if(ticket && ticket->ready.load(std::memory_order_acquire) && ticket->resolved &&
           ticket->baseCount<=ticket->resolved->size() && ticket->plan->Same(plan)) {
            const auto& previous=*ticket->resolved;
            const bool sameObserved=ticket->plan->SameObserved(plan);
            // An unchanged survey can publish the exact prior allocation.
            // No tail copy, new upload, or second comparison in the renderer.
            if(sameObserved && ticket->baseCount==primaryCount && (!primaryCount ||
               !std::memcmp(previous.data(),base->data(),primaryCount*sizeof(rays::Triangle)))) {
                ticket->applied=false;
                return;
            }
            // A different count changes the remaining LOD budget. Keep
            // the old, disjoint static suffix while the worker recomputes
            // that budget. No old terrain or dynamic pose is copied.
            const auto keep=(std::min<std::size_t>)(ExtraRoom(primaryCount),previous.size()-ticket->baseCount);
            const auto tail=previous.begin()+ticket->baseCount;
            base->insert(base->end(),tail,tail+keep);
            base->layer=previous.layer;
            if(!sameObserved && previous.layer && previous.layer->guard) {
                if(plan.observed.empty() || plan.observedModels!=ticket->plan->observedModels)
                    base->layer=previous.layer->beforeObservation;
                else base->suppressed=plan.MissingOwners(*previous.layer->guard,*ticket->plan);
            }
            if(sameObserved && ticket->baseCount==primaryCount) {
                ticket->resolved=base;
                ticket->applied=true;
                return;
            }
        } else if(ticket && ticket->ready.load(std::memory_order_acquire) && ticket->resolved &&
                  !plan.observed.empty() && ticket->plan->observedModels==plan.observedModels) {
            const auto& prior=ticket->resolved->layer;
            if(prior && prior->observationOnly && prior->guard) {
                const auto removed=plan.MissingOwners(*prior->guard,*ticket->plan);
                if(removed.count()<prior->guard->identities.size()) {
                    base->layer=prior->observationOnly;
                    base->suppressed=removed;
                }
            }
        }
        ticket.reset();
        auto next=std::make_shared<DetailTicket>();
        next->plan=std::make_shared<const DetailPlan>(std::move(plan));
        next->baseCount=primaryCount;next->input=base;
        if(start(next,base))ticket=std::move(next);
    } catch(...) {ticket.reset();}
}
} // namespace crew::gpufx::worldgeo
