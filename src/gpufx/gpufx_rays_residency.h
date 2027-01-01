// CPU policy for optional resident building geometry. Keep the original
// BLAS pool independent of every budget, allocation and upload decision.
#pragma once
#include "gpufx_rays_pages.h"
#include <algorithm>

namespace crew::gpufx::rays {
constexpr std::uint64_t kHeapGranularity=65536;
constexpr std::uint64_t kMaxExtraLocal=48ull<<20;
constexpr std::uint64_t kMinLocalReserve=128ull<<20;
constexpr std::uint64_t HeapSize(std::uint64_t size) noexcept {
    return (size+kHeapGranularity-1)&~(kHeapGranularity-1);
}
constexpr std::uint64_t LayerBytes(unsigned slots,std::uint64_t blasStride) noexcept {
    return HeapSize(slots*blasStride)+HeapSize(std::uint64_t(slots)*kPageFaces*sizeof(LocalFace));
}
struct Allowance {
    unsigned slots=0;
    std::uint64_t bytes=0;
    bool pressure=false;
};
constexpr std::uint64_t AvailableLocal(std::uint64_t budget,std::uint64_t usage) noexcept {
    const auto reserve=(std::max)(kMinLocalReserve,budget/32);
    if(usage>=budget || budget-usage<=reserve)return 0;
    return (std::min)(kMaxExtraLocal,(budget-usage-reserve)/8);
}
inline Allowance PageAllowance(unsigned demand,std::uint64_t budget,std::uint64_t usage,
                               std::uint64_t blasStride,std::uint64_t reserved=0) noexcept {
    if(!demand || !blasStride || blasStride>kMaxExtraLocal)return {};
    const auto reserve=(std::max)(kMinLocalReserve,budget/32);
    if(usage>=budget || budget-usage<=reserve)return {0,0,true};
    // Leave most spare space for the game, the other view and transient
    // resources. Round each committed buffer separately.
    const auto available=AvailableLocal(budget,usage);
    const auto limit=available>reserved ? available-reserved : 0;
    unsigned low=0,high=(std::min)(demand,kExtraPageLimit);
    while(low<high) {
        const auto n=(low+high+1)/2;
        if(LayerBytes(n,blasStride)<=limit)low=n;
        else high=n-1;
    }
    return {low,LayerBytes(low,blasStride),false};
}

// Grow by missing pages only. Each bank owns an independent committed
// vertex/BLAS pair; existing GPU addresses and page numbers stay fixed.
constexpr unsigned kExtraBanks=16,kBankShift=19;
static_assert(kExtraPageLimit*kPageFaces<=(1u<<kBankShift));
static_assert(kExtraTag+(kExtraBanks<<kBankShift)<=(1u<<24));
struct BankLayout {
    struct Address {
        unsigned bank=0,local=0;
        unsigned Instance() const noexcept {return kExtraTag+(bank<<kBankShift)+local*kPageFaces;}
    };
    std::array<Address,kExtraPageLimit> locations{};
    std::array<unsigned,kExtraBanks> lengths{};
    unsigned count=0,slots=0;
    bool Append(unsigned size) noexcept {
        if(!size || count>=kExtraBanks || size>kExtraPageLimit-slots)return false;
        for(unsigned i=0;i<size;++i)locations[slots+i]={count,i};
        lengths[count++]=size;slots+=size;
        return true;
    }
    unsigned PrefixForGrowth() const noexcept {
        return count==kExtraBanks ? slots-lengths[count-1] : slots;
    }
};
// Short gaps while the simulation is replacing observations must not
// tear down a populated pool. Real pressure still takes precedence.
struct ResidencyWindow {
    std::uint64_t underSince=0;
    bool Shrink(unsigned demand,unsigned resident,std::uint64_t now) noexcept {
        if(!demand || demand>resident/2){underSince=0;return false;}
        if(!underSince || now<underSince){underSince=now;return false;}
        return now-underSince>=6000;
    }
};

// The number of affordable poses can change immediately with the crowd.
// Never request pages whose first placement cannot enter this frame.
inline unsigned DemandPages(const ExtraSnapshot& layer,unsigned spare) noexcept {
    if(!layer || spare<=layer->references.size())return 0;
    if(spare>=layer->instances)return static_cast<unsigned>(layer->pages.size());
    spare-=static_cast<unsigned>(layer->references.size());
    unsigned needed=0;
    for(const auto& page:layer->pages) {
        ++needed;
        if(spare<=page->poses.size())break;
        spare-=static_cast<unsigned>(page->poses.size());
    }
    return needed;
}

// A small initial block can finish loading before the rest of a city.
// Permit an earlier review only after a successful, fully funded request
// followed by a material increase. Budget denial keeps the full backoff.
// A funded growth should also cover the small fluctuations which the
// review threshold deliberately ignores. This is only a request, still
// limited by local pressure, bank count and the shared residency account.
constexpr unsigned GrowthTarget(unsigned demand) noexcept {
    if(!demand || demand>=kExtraPageLimit)return (std::min)(demand,kExtraPageLimit);
    return (std::min)(kExtraPageLimit,demand+(std::max)(kPageWrites,demand/8)-1);
}
struct ResidencyReview {
    std::uint64_t periodic=0,earliest=0;
    unsigned lastRequest=0;
    std::uint64_t overflowAt=0;
    bool overflowing=false;
    void Arm(std::uint64_t now,unsigned demand,bool funded) noexcept {
        periodic=now+2000;
        earliest=funded ? now+250 : periodic;
        lastRequest=demand;overflowing=false;
    }
    bool Due(std::uint64_t now,unsigned demand,unsigned resident) noexcept {
        if(now>=periodic)return true;
        const auto high=(std::max)(lastRequest,resident);
        // A fully funded bank may miss the next view by a few pages.
        // Ignore momentary overflow, but do not strand it for two seconds.
        // Backoff after budget denial still takes precedence.
        if(demand<=resident){overflowing=false;return false;}
        if(!overflowing){overflowing=true;overflowAt=now;}
        return now>=earliest && ((demand>high && demand-high>=(std::max)(kPageWrites,high/8)) ||
                                 now-overflowAt>=100);
    }
};

// A pending replacement and already submitted older generations share
// one account. A lease is destroyed after the two D3D12 resources, not
// when a CPU publication is superseded.
struct ResidencyAccount {
    std::atomic<std::uint64_t> bytes{0};
    static inline std::atomic<std::uint64_t> total{0};
    static bool Try(std::atomic<std::uint64_t>& counter,std::uint64_t request,std::uint64_t limit) noexcept {
        auto used=counter.load(std::memory_order_relaxed);
        while(used<=limit && request<=limit-used) {
            if(counter.compare_exchange_weak(used,used+request,std::memory_order_relaxed))return true;
        }
        return false;
    }
};
struct ResidencyLease {
    std::shared_ptr<ResidencyAccount> account;
    std::uint64_t bytes=0;
    ResidencyLease()=default;
    ResidencyLease(const ResidencyLease&)=delete;
    ResidencyLease& operator=(const ResidencyLease&)=delete;
    bool Acquire(const std::shared_ptr<ResidencyAccount>& owner,std::uint64_t request) noexcept {
        if(!owner || !request || account || !ResidencyAccount::Try(owner->bytes,request,kMaxExtraLocal))return false;
        if(!ResidencyAccount::Try(ResidencyAccount::total,request,2*kMaxExtraLocal)) {
            owner->bytes.fetch_sub(request,std::memory_order_relaxed);return false;
        }
        account=owner;bytes=request;return true;
    }
    ~ResidencyLease(){
        if(!account)return;
        ResidencyAccount::total.fetch_sub(bytes,std::memory_order_relaxed);
        account->bytes.fetch_sub(bytes,std::memory_order_relaxed);
    }
};

// Keep the same mapped byte range. On an idle queue the unused part
// of a small page can stage additional work. A minimum charge also
// bounds the number of BLAS builds even for one-triangle pages.
struct PageQuota {
    static constexpr unsigned faces=kPageWrites*kPageFaces;
    static constexpr unsigned minimum=kPageFaces/4;
    static constexpr unsigned maxWrites=kPageWriteSlots;
    static_assert(maxWrites==faces/minimum);
    unsigned remaining=0,charge=kPageFaces;
    static constexpr unsigned Aligned(unsigned n) noexcept {return (n+3u)&~3u;}
    static constexpr PageQuota Legacy(unsigned writes) noexcept {
        return {(std::min)(kPageWrites,writes)*kPageFaces,kPageFaces};
    }
    bool Consume(unsigned n) noexcept {
        if(!n || n>kPageFaces)return false;
        const auto amount=(std::max)(charge,Aligned(n));
        if(amount>remaining)return false;
        remaining-=amount;return true;
    }
    // Mapped storage and BLAS scratch are slot-private. Use the existing
    // sixteen-build ceiling for full pages too, with backpressure when the
    // GPU is behind. Core work is always charged first.
    static constexpr unsigned burstFaces=maxWrites*kPageFaces;
    static PageQuota Streaming(const PageCache& core,std::uint64_t behind) noexcept {
        const auto limit=PageCache::WriteLimit(behind);
        if(core.info.active!=core.info.planned || core.info.built>=limit)return {};
        return {(limit-core.info.built)*kPageFaces,kPageFaces};
    }
    static PageQuota After(const PageCache& core,bool idle) noexcept {
        if(!idle && core.info.built>=kPageWrites)return {};
        if(!idle)return Legacy(core.info.active==core.info.planned ? kPageWrites-core.info.built : 0);
        PageQuota quota{faces,minimum};
        for(unsigned i=0;i<core.info.built;++i) {
            const auto& page=core.entries[core.writes[i]].page;
            if(!page || !quota.Consume(static_cast<unsigned>(page->faces.size())))return {};
        }
        return quota;
    }
};
struct PageStaging {
    std::array<unsigned,PageQuota::maxWrites> primary{};
    std::array<unsigned,PageQuota::maxWrites> extra{};
    unsigned used=0;
    bool Add(unsigned count,unsigned& offset) noexcept {
        if(!count || count>kPageFaces || PageQuota::Aligned(count)>PageQuota::burstFaces-used)return false;
        offset=static_cast<unsigned>(used*sizeof(LocalFace));used+=PageQuota::Aligned(count);return true;
    }
    std::size_t Size() const noexcept {return used*sizeof(LocalFace);}
};
// Cache the secondary BLAS independently. Reuse is conditional on exact
// vertex bytes. No driver resource or heap allocation in this scheduler.
struct ExtraCache {
    static constexpr unsigned missing=kExtraPageLimit;
    using Entry=PageCache::Entry;
    std::array<Entry,kExtraPageLimit> entries{};
    std::array<unsigned,kExtraPageLimit> mapping{};
    std::array<unsigned,PageQuota::maxWrites> writes{};
    ExtraSnapshot layer;
    unsigned planned=0,active=0,built=0,instances=0;
    std::uint64_t serial=0;
    void Clear() noexcept {
        for(auto& e:entries)e={};
        layer.reset();planned=active=built=instances=0;
    }
    void Inherit(const ExtraCache& prior,unsigned slots) noexcept {
        // Preserve only banks which the new allocation actually shares.
        // The next Select remaps by exact bytes before any reuse.
        Clear();serial=prior.serial;
        for(unsigned j=0;j<slots && j<kExtraPageLimit;++j)entries[j]=prior.entries[j];
    }
    static bool Valid(const StaticLayer& base) noexcept {
        if(!base.extra)return true;
        if(base.guard && base.guard->identities.size()>kTrackedOwners)return false;
        const auto& added=*base.extra;
        if(added.pages.size()>kExtraPageLimit || added.references.size()>kMaxInstances)return false;
        if(added.residentOnly && (!base.guard || !added.references.empty() || !base.pages.empty()))return false;
        for(const auto& ref:added.references)if(ref.page>=base.pages.size())return false;
        auto poses=added.references.size();
        for(const auto& p:added.pages) {
            if(!p || p->faces.empty() || p->faces.size()>kPageFaces ||
               p->poses.empty() || p->poses.size()>kMaxInstances-poses)return false;
            if(added.residentOnly && p->owners.empty() && p->contributors.none())return false;
            if(!p->owners.empty()) {
                if(!base.guard || p->owners.size()!=p->poses.size() || p->contributors.any())return false;
                for(const auto id:p->owners)if(id>=base.guard->identities.size())return false;
            } else if(p->contributors.any() && (!base.guard ||
                    (p->contributors>>base.guard->identities.size()).any()))return false;
            poses+=p->poses.size();
        }
        return poses==added.instances;
    }
    void Select(const ExtraSnapshot& next,unsigned capacity,unsigned remainingWrites) noexcept {
        Select(next,capacity,PageQuota::Legacy(remainingWrites));
    }
    void Select(const ExtraSnapshot& next,unsigned capacity,PageQuota quota) noexcept {
        built=0;
        const auto needed=next ? (std::min)({capacity,kExtraPageLimit,static_cast<unsigned>(next->pages.size())}) : 0u;
        if(next==layer && planned==needed && active==planned)return;
        if(next!=layer || planned!=needed) {
            ++serial;layer=next;planned=needed;active=instances=0;
            mapping.fill(missing);
            for(unsigned i=0;i<planned;++i) {
                const auto& source=*layer->pages[i];
                for(unsigned j=0;j<capacity && j<kExtraPageLimit;++j) {
                    auto& e=entries[j];
                    if(!e.page || e.used==serial || !e.page->SameGeometry(source))continue;
                    e={layer->pages[i],serial};mapping[i]=j;
                    ++active;instances+=static_cast<unsigned>(source.poses.size());break;
                }
            }
            // A turn can remove a page from the TLAS for just one view.
            // Keep the byte identity of small unowned pages in real slots
            // until LRU replacement. No mapping is published for them.
            // Never retain an owner or a large roster for an inactive page.
            if(!layer || !layer->residentOnly)for(unsigned j=0;j<entries.size();++j) {
                auto& e=entries[j];
                if(e.used!=serial && e.page &&
                   (!layer || j>=capacity || e.page->poses.capacity()>16 ||
                    !e.page->owners.empty() || e.page->contributors.any()))e.page.reset();
            }
        }
        // A partial handoff is read-only. Preserve unrelated old page
        // addresses for the completed survey, but never bind them here.
        if(layer && layer->residentOnly)return;
        for(unsigned i=0;i<planned && built<writes.size();++i) {
            if(mapping[i]!=missing)continue;
            if(quota.remaining<quota.charge)break;
            if(!quota.Consume(static_cast<unsigned>(layer->pages[i]->faces.size())))continue;
            unsigned oldest=0;
            for(unsigned j=1;j<capacity && j<kExtraPageLimit;++j)
                if(entries[j].used<entries[oldest].used)oldest=j;
            auto& e=entries[oldest];
            if(e.used==serial)break;
            e={layer->pages[i],serial};mapping[i]=oldest;
            writes[built++]=oldest;++active;
            instances+=static_cast<unsigned>(e.page->poses.size());
        }
    }
};
} // namespace crew::gpufx::rays
