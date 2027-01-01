// A page is one immutable BLAS, with one or more independent placements.
// The four-frame upload ring owns only the changed pages. The cache owns
// its model-local vertices until that slot is reused in queue order.
#pragma once
#include "gpufx_rays.h"
#include "gpufx_rays_observation.h"
#include <array>
#include <cstring>

namespace crew::gpufx::rays {
constexpr unsigned kPageCount=32,kPageFaces=1024,kPageWrites=4,kPageWriteSlots=4*kPageWrites,kPageInstances=512;
constexpr unsigned kPageTag=16;
constexpr unsigned kScreenMask=1,kWorldMask=2,kBoneMask=4,kPageMask=8;
static_assert(kPageTag+kPageCount*kPageFaces<(1u<<24));
struct LocalFace {float a[3],b[3],c[3];};
static_assert(sizeof(LocalFace)==36);
struct Page {
    std::vector<LocalFace> faces;
    std::vector<Actor> poses;
    // Repeated local geometry can drop one transform. A page of baked
    // world-space geometry must be withdrawn if any contributor leaves.
    std::vector<std::uint16_t> owners;
    OwnerMask contributors;
    bool Admit(std::size_t pose,const OwnerMask& live,OwnerMask& used) const noexcept {
        if(!owners.empty()) {
            if(pose>=owners.size() || owners[pose]>=live.size() || !live[owners[pose]])return false;
            used.set(owners[pose]);return true;
        }
        if((contributors&~live).any())return false;
        used|=contributors;return true;
    }
    std::uint64_t geometryKey=0;
    // Computed before publication on the existing detail worker. An
    // unequal key rejects a candidate cheaply; equality never authorizes
    // reuse without checking the original vertex bytes as well.
    void IndexGeometry() noexcept {
        auto* p=reinterpret_cast<const unsigned char*>(faces.data());
        auto remaining=faces.size()*sizeof(LocalFace);
        std::uint64_t key=14695981039346656037ull;
        while(remaining>=sizeof(std::uint64_t)) {
            std::uint64_t word;
            std::memcpy(&word,p,sizeof(word));
            key=(key^word)*1099511628211ull;p+=sizeof(word);remaining-=sizeof(word);
        }
        if(remaining) {
            std::uint64_t word=0;
            std::memcpy(&word,p,remaining);
            key=(key^word)*1099511628211ull;
        }
        geometryKey=key;
    }
    bool SameGeometry(const Page& other) const noexcept {
        return this==&other || (faces.size()==other.faces.size() &&
            (!geometryKey || !other.geometryKey || geometryKey==other.geometryKey) &&
            !std::memcmp(faces.data(),other.faces.data(),faces.size()*sizeof(LocalFace)));
    }
};
// Optional model pages have a separate address range. Actual residency
// comes from the device budget, never from the CPU staging ceiling.
constexpr unsigned kExtraTag=1u<<20;
constexpr unsigned kMaxPageStagingBytes=16u<<20;
constexpr unsigned kExtraPageLimit=kMaxPageStagingBytes/(kPageFaces*sizeof(LocalFace));
static_assert(kPageTag+kPageCount*kPageFaces<kExtraTag && kExtraTag+kExtraPageLimit*kPageFaces<(1u<<24));
struct ExtraLayer {
    struct Reference {unsigned page;Actor pose;};
    bool residentOnly=false; // a transition may reference existing banks only
    std::vector<Reference> references;
    std::vector<std::shared_ptr<const Page>> pages;
    unsigned instances=0,triangles=0,unique=0;
    bool Full() const noexcept {return pages.size()>=kExtraPageLimit || instances>=kMaxInstances;}
    void Add(std::shared_ptr<Page> page) {
        if(Full() || !page || page->faces.empty() || page->faces.size()>kPageFaces ||
           page->poses.empty() || page->poses.size()>kMaxInstances-instances)return;
        page->IndexGeometry();
        pages.push_back(page);
        const auto count=static_cast<unsigned>(page->faces.size());
        instances+=static_cast<unsigned>(page->poses.size());
        unique+=count;
        triangles+=count*static_cast<unsigned>(page->poses.size());
    }
};
using ExtraSnapshot=std::shared_ptr<const ExtraLayer>;
struct StaticLayer {
    ExtraSnapshot extra,priorExtra;
    std::shared_ptr<const StaticLayer> beforeObservation,observationOnly;
    ObservationGuardRef guard;
    unsigned observedRoots=0,observedParts=0,observedFaces=0,observedAdded=0;
    ExtraSnapshot ExtraAt(std::uint64_t now) const noexcept {
        return !guard || guard->Current(now) ? extra : priorExtra;
    }
    std::vector<std::shared_ptr<const Page>> pages;
    unsigned instances=0,triangles=0,unique=0;
    unsigned reusedPoses=0,reusedFaces=0,sharedPages=0,sharedFaces=0;
    void Add(std::shared_ptr<const Page> page) {
        if(!page || page->faces.empty() || page->poses.empty() ||
           page->faces.size()>kPageFaces || pages.size()>=kPageCount ||
           page->poses.size()>kPageInstances-instances)return;
        pages.push_back(page);
        const auto count=static_cast<unsigned>(page->faces.size());
        instances+=static_cast<unsigned>(page->poses.size());
        unique+=count;
        triangles+=count*static_cast<unsigned>(page->poses.size());
    }
};
using Layer=std::shared_ptr<const StaticLayer>;

// A receipt belongs to the queue slot and weakly references the submitted
// publication, never the currently visible camera or the cache's next map.
struct PageReceipt {
    std::weak_ptr<const Scene> owner;
    std::uint64_t signal=0;
    unsigned triangles=0,extra=0;
    void Submit(const Snapshot& scene,unsigned active,std::uint64_t value,unsigned added=0) noexcept {
        if(signal){owner.reset();signal=0;}
        if(!scene || !scene->layer || !value || (!active && !added) || active>scene->layer->triangles)return;
        if(!scene->layer->extra || added>scene->layer->extra->triangles || active!=scene->layer->triangles)added=0;
        if(active<=scene->confirmed.count.load(std::memory_order_relaxed) &&
           added<=scene->extendedConfirmed.count.load(std::memory_order_relaxed))return;
        owner=scene;triangles=active;extra=added;signal=value;
    }
    void Retire(std::uint64_t done) noexcept {
        if(!signal || done<signal || done==UINT64_MAX)return;
        if(auto scene=owner.lock()) {
            auto previous=scene->confirmed.count.load(std::memory_order_relaxed);
            while(previous<triangles && !scene->confirmed.count.compare_exchange_weak(
                previous,triangles,std::memory_order_relaxed)) {}
            previous=scene->extendedConfirmed.count.load(std::memory_order_relaxed);
            while(previous<extra && !scene->extendedConfirmed.count.compare_exchange_weak(
                previous,extra,std::memory_order_relaxed)) {}
        }
        owner.reset();signal=0;
    }
};

// Reuse exact bytes, independently of camera, instance positions, layer
// identity or page order. A removed page is immediately absent from the
// next TLAS, even if its bytes remain resident for a later return.
struct PageCache {
    static constexpr unsigned missing=kPageCount;
    struct Entry {
        std::shared_ptr<const Page> page;
        std::uint64_t used=0;
    };
    std::array<Entry,kPageCount> entries{};
    std::array<unsigned,kPageCount> mapping{};
    std::array<unsigned,kPageWriteSlots> writes{};
    PageInfo info{};
    Layer layer;
    std::uint64_t serial=0;
    // Both banks consume one slot-private staging range. Reserve core
    // pages first, with the same queue pressure as the optional bank.
    static constexpr unsigned WriteLimit(std::uint64_t behind) noexcept {
        return behind>=2 ? kPageWrites : behind ? kPageWriteSlots/2 : kPageWriteSlots;
    }
    bool Select(const Layer& next,std::uint64_t behind=2) noexcept {
        info.built=0;
        if(next==layer && info.planned==info.active)return true;
        if(next!=layer) {
            unsigned count=0;
            if(next) {
                if(next->pages.size()>kPageCount)return false;
                for(const auto& page:next->pages) {
                    if(!page || page->faces.empty() || page->poses.empty() ||
                       page->faces.size()>kPageFaces || page->poses.size()>kPageInstances-count)return false;
                    count+=static_cast<unsigned>(page->poses.size());
                }
            }
            layer=next;
            info.planned=layer ? static_cast<unsigned>(layer->pages.size()) : 0;
            info.active=info.instances=info.triangles=info.unique=0;
            mapping.fill(missing);
            ++serial;
            for(unsigned i=0;i<info.planned;++i) {
                const auto& page=*layer->pages[i];
                for(unsigned j=0;j<kPageCount;++j) {
                    auto& e=entries[j];
                    if(!e.page || e.used==serial || !e.page->SameGeometry(page))continue;
                    e.used=serial;mapping[i]=j;
                    Bind(page);break;
                }
            }
        }
        for(unsigned i=0;i<info.planned && info.built<WriteLimit(behind);++i) {
            if(mapping[i]!=missing)continue;
            unsigned oldest=0;
            for(unsigned j=1;j<kPageCount;++j)if(entries[j].used<entries[oldest].used)oldest=j;
            auto& entry=entries[oldest];
            if(entry.used==serial)return false;
            entry={layer->pages[i],serial};mapping[i]=oldest;
            writes[info.built++]=oldest;
            Bind(*entry.page);
        }
        return true;
    }
    void Bind(const Page& page) noexcept {
        ++info.active;
        const auto count=static_cast<unsigned>(page.faces.size());
        info.unique+=count;
        info.instances+=static_cast<unsigned>(page.poses.size());
        info.triangles+=count*static_cast<unsigned>(page.poses.size());
    }
};
} // namespace crew::gpufx::rays
