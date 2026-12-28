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
struct ResidencyReview {
    std::uint64_t periodic=0,earliest=0;
    unsigned lastRequest=0;
    void Arm(std::uint64_t now,unsigned demand,bool funded) noexcept {
        periodic=now+2000;
        earliest=funded ? now+250 : periodic;
        lastRequest=demand;
    }
    bool Due(std::uint64_t now,unsigned demand,unsigned resident) const noexcept {
        if(now>=periodic)return true;
        const auto high=(std::max)(lastRequest,resident);
        return now>=earliest && demand>high && demand-high>=(std::max)(kPageWrites,high/8);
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

// Cache the secondary BLAS independently. Reuse is conditional on exact
// vertex bytes. No driver resource or heap allocation in this scheduler.
struct ExtraCache {
    static constexpr unsigned missing=kExtraPageLimit;
    using Entry=PageCache::Entry;
    std::array<Entry,kExtraPageLimit> entries{};
    std::array<unsigned,kExtraPageLimit> mapping{};
    std::array<unsigned,kPageWrites> writes{};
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
        for(const auto& ref:added.references)if(ref.page>=base.pages.size())return false;
        auto poses=added.references.size();
        for(const auto& p:added.pages) {
            if(!p || p->faces.empty() || p->faces.size()>kPageFaces ||
               p->poses.empty() || p->poses.size()>kMaxInstances-poses)return false;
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
            // A slot can retain reusable GPU memory, not stale CPU pose
            // arrays from arbitrarily many previous views.
            for(auto& e:entries)if(e.used!=serial)e.page.reset();
        }
        for(unsigned i=0;i<planned && built<(std::min)(remainingWrites,kPageWrites);++i) {
            if(mapping[i]!=missing)continue;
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
