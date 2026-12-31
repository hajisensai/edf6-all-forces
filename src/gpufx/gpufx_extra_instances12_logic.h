// ModelDebrisManager supplies real rigid transforms through vertex stream 1.
// Map instances use a different input ABI and must never share its receipt.
#pragma once
#include <cstdint>
#include <limits>
#include <array>

namespace crew::extra_instances12 {
inline constexpr unsigned manager=0x2FC8A0,table=0x17A8BC0;
inline constexpr unsigned producer=0x2FCB4F,drawList=0x1104020;
inline constexpr unsigned drawMaterial=0x10FF980,materialCall=0x11040D4;
inline constexpr unsigned cached=0x10FF9EC,uncached=0x10FFA6C;
inline constexpr unsigned stride=32,forwardStage=5;
inline constexpr unsigned invalid=(std::numeric_limits<unsigned>::max)();
// 0x2FCA53..0x2FCA8D keeps stage 3 on the manager for shadow
// ownership, but passes zero to the shared Z material selector.
constexpr unsigned MaterialPass(unsigned pass) noexcept {return pass==3?0:pass;}
constexpr bool Terminal(unsigned site) noexcept {return site==cached || site==uncached;}
constexpr unsigned Stage(unsigned pass) noexcept {
    // 0x1110490 resolves 3 to a Z technique and 2 to the forward list.
    return pass==2 ? forwardStage : pass<=3 ? pass : invalid;
}
constexpr bool Copies(unsigned n,unsigned step,unsigned bytes) noexcept {
    return n && step==stride && std::uint64_t(n)*step==bytes;
}
// A variable number of fragments does not change the verified geometry.
// The manager supplies a new IA stream every upload. A changing copy
// count is legal only within that same stream and a complete frozen span.
constexpr bool Reusable(unsigned site,unsigned upload,bool sameSource,unsigned oldCount,unsigned oldBytes,
                        unsigned newCount,unsigned newBytes,unsigned step,unsigned offset) noexcept {
    return Terminal(site) && upload && sameSource && !offset &&
           Copies(oldCount,step,oldBytes) && Copies(newCount,step,newBytes);
}
constexpr bool Shape(unsigned count,unsigned copies,unsigned first,int base,unsigned start,
                     unsigned expected) noexcept {
    return count && !(count%3) && copies && copies==expected && !first && !base && !start;
}
constexpr bool Targets(unsigned mask) noexcept {return mask==0x1F || mask==0x7F;}

// One manager call can cross many DISCARD/NO_OVERWRITE boundaries. The
// serial is per upload, not per mesh. Only adjacent draws in the same
// producer call may reuse the frozen byte range.
struct Range {
    const void* context=nullptr;
    unsigned pass=invalid,copies=0,upload=0;
    bool inside=false;
    bool Start(const void* dc,unsigned stage) noexcept {
        if(context || !dc || Stage(stage)==invalid)return false;
        context=dc;pass=stage;return true;
    }
    bool Enter(const void* dc,unsigned stage,unsigned n) noexcept {
        if(!context || context!=dc || MaterialPass(pass)!=stage || !n || n>invalid/stride || inside || upload==invalid)return false;
        inside=true;copies=n;++upload;
        return true;
    }
    bool Allows(const void* dc,unsigned site,unsigned count,unsigned n,unsigned first,int base,unsigned start) const noexcept {
        return context && context==dc && inside && Terminal(site) && Shape(count,n,first,base,start,copies);
    }
    void Leave() noexcept {inside=false;copies=0;}
};
// The key is a scheduling hint only. The core renderer independently
// re-checks the actual VB, IB, byte counts, shaders, depth, raster,
// samplers and texture views, with a fresh immutable upload each time.
struct Hint {
    std::uintptr_t surface=0;
    unsigned technique=0,site=0,count=0;
    bool operator==(const Hint& b) const noexcept {
        return surface && surface==b.surface && technique==b.technique && site==b.site && count==b.count;
    }
};
struct Plan {
    static constexpr unsigned capacity=256;
    using List=std::array<Hint,capacity>;
    List previous{},current{},selected{};
    unsigned prior=0,used=0,size=0,next=0,peak=0;
    bool attempted=false,aborted=false;
    enum class Action { Stock,Begin,Continue,Cancel };
    void Open() noexcept {used=next=0;attempted=aborted=false;}
    Action Observe(Hint value) noexcept {
        if(used<capacity)current[used++]=value;
        if(aborted || !size || next>=size)return Action::Stock;
        if(!(value==selected[next])) {
            if(!next)return Action::Stock;
            aborted=true;return Action::Cancel;
        }
        ++next;
        if(next>1)return Action::Continue;
        attempted=true;
        return Action::Begin;
    }
    bool Complete() const noexcept {return size && next==size && !aborted;}
    void Stop() noexcept {aborted=true;}
    // Managers with different lists can be invoked interleaved in a
    // single view. A nonmatching invocation cannot invalidate a receipt
    // belonging to a different, still-visible manager.
    bool Preserve(bool keep,bool failed,unsigned sceneView,unsigned selectedAt) const noexcept {
        return !failed && size && (keep || (!attempted && sceneView-selectedAt<=60));
    }
    // A missing element never permits processing the tail out of order.
    // Path selection is bounded even for scenes with thousands of pieces.
    void Learn(bool keep) noexcept {
        if(!keep) {
            size=0;
            unsigned end=0;
            std::array<unsigned,capacity+1> lengths{};
            for(unsigned i=0;i<used;++i) {
                for(unsigned j=prior;j>0;--j) {
                    lengths[j]=current[i]==previous[j-1]?lengths[j-1]+1:0;
                    if(lengths[j]>size){size=lengths[j];end=i+1;}
                }
            }
            for(unsigned i=0;i<size;++i)selected[i]=current[end-size+i];
            if(size>peak)peak=size;
        }
        for(unsigned i=0;i<used;++i)previous[i]=current[i];
        prior=used;
    }
};
// Only scheduling data is retained here. A manager address is an
// opaque comparison value, never dereferenced after its own invocation.
struct History {
    static constexpr unsigned slots=12;
    struct Previous {
        std::uintptr_t owner=0;
        unsigned view=0,used=0;
        Plan::List items{};
    };
    std::array<Previous,slots> recent{};
    unsigned index=0;
    void Begin(Plan& plan,std::uintptr_t owner,unsigned now) noexcept {
        unsigned gap=0;
        for(unsigned i=0;i<slots;++i) {
            auto& item=recent[i];
            if(owner && item.owner==owner && item.view!=now) {index=i;break;}
            const auto age=now-item.view;
            if((!item.owner && gap!=invalid) || age>gap) {index=i;gap=item.owner?age:invalid;}
        }
        auto& item=recent[index];
        plan.prior=item.owner==owner && now-item.view<=60 ? item.used:0;
        for(unsigned i=0;i<plan.prior;++i)plan.previous[i]=item.items[i];
        item.owner=owner;item.view=now;plan.Open();
    }
    void End(const Plan& plan) noexcept {
        auto& item=recent[index];item.used=plan.used;
        for(unsigned i=0;i<item.used;++i)item.items[i]=plan.current[i];
    }
};
struct Region {unsigned start,bytes,identity;};
inline constexpr Region regions[]={
    {manager,0x2E6,0x27EF330Cu},
    {drawList,0xD1,0x28B4B3E8u},{0x11040F1,0xF,0xE7276B2Du},
    {drawMaterial,0xBD,0x00ED3809u},{0x10FFA42,0x73,0xE55736A6u},
    {0x10FFAC0,0x168,0xE4130D2Du},{0x1110490,0x38,0xC5006F96u},
    {0x10FF300,0xA0,0xE3FA9B8Eu},{0x113D250,0x129,0xA20D8608u},
    {0x113EE40,0x1F,0x9C59FD2Eu},{0x1151330,0x7D,0x30D1530Eu}
};
inline constexpr Region dispatch{0x10FFA3D,5,0x2FD5E7FCu};
inline constexpr std::uint64_t imageBudget=std::uint64_t(192)*1024*1024;
enum class BudgetFit {fits,evict,never};
constexpr BudgetFit FitImage(std::uint64_t used,std::uint64_t bytes) noexcept {
    if(bytes>imageBudget)return BudgetFit::never;
    return used<=imageBudget && bytes<=imageBudget-used?BudgetFit::fits:BudgetFit::evict;
}
enum class Prepared {ready,failed,full};
// Eviction cannot help a draw that exceeds the budget on its own.
// It would only discard other draws' approvals.
template<class Prepare,class Fits,class Evict>
bool PrepareAll(unsigned count,Prepare&& prepare,Fits&& fits,Evict&& evict) {
    for(bool evicted=false;;) {
        bool restart=false;
        for(unsigned i=0;i<count;++i) {
            const Prepared state=prepare(i);
            if(state==Prepared::ready)continue;
            if(state==Prepared::failed || evicted || !fits())return false;
            evict();evicted=restart=true;break;
        }
        if(!restart)return true;
    }
}
} // namespace crew::extra_instances12
