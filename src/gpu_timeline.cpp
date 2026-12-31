#include "gpu_timeline.h"
#include <intrin.h>
#include <new>

namespace crew::gputime {
namespace {
struct Clock {
    std::uint64_t& sum;
    const std::uint64_t start=__rdtsc();
    explicit Clock(std::uint64_t& s) noexcept : sum(s) {}
    ~Clock() {sum+=__rdtsc()-start;}
};
constexpr UINT kNoFlush=D3D11_ASYNC_GETDATA_DONOTFLUSH;
}  // namespace

void Timeline::Release() noexcept {
    for(auto& slot:slots_)slot=Slot{};
    open_=nullptr;next_=pending_=0;
    submitted_.Reset();device_.Reset();context_.Reset();
    dead_=false;
}

// The context stays: until it is another one there is nothing to try again with.
void Timeline::Fail() noexcept {
    ++counters_.failures;
    const auto held=context_;
    Release();
    context_=held;
    dead_=true;
}

bool Timeline::Begin(ID3D11DeviceContext* context,bool coarse) noexcept {
    const Clock clock(counters_.cycles);
    if(open_ || !context)return false;
    if(context!=context_.Get()) {
        if(context_)++counters_.rebuilds;
        Release();
        context_=context;
        context->GetDevice(&device_);
    }
    if(dead_)return false;
    Slot& slot=slots_[next_];
    if(slot.pending) {++counters_.skipped;return false;}
    if(!slot.disjoint) {
        D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
        if(FAILED(device_->CreateQuery(&desc,&slot.disjoint))) {Fail();return false;}
        ++counters_.created;
        try {
            slot.stamps.reserve(kStamps);
            slot.phases.resize(kStamps);
        } catch(const std::bad_alloc&) {Fail();return false;}
    }
    slot.used=0;slot.coarse=coarse;slot.truncated=false;slot.id=++id_;
    context->Begin(slot.disjoint.Get());
    open_=&slot;
    phase_=Phase::gap;
    if(!Stamp(phase_)) {context->End(slot.disjoint.Get());Fail();return false;}
    return true;
}

// The last place is the frame's end's.
bool Timeline::Stamp(Phase phase,bool last) noexcept {
    Slot& slot=*open_;
    if(slot.used>=kStamps-(last ? 0u : 1u)) {slot.truncated=true;return false;}
    if(slot.used==slot.stamps.size()) {
        D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP,0};
        Microsoft::WRL::ComPtr<ID3D11Query> query;
        if(FAILED(device_->CreateQuery(&desc,&query))) {slot.truncated=true;return false;}
        slot.stamps.push_back(std::move(query));   // reserved
        ++counters_.created;
    }
    context_->End(slot.stamps[slot.used].Get());
    slot.phases[slot.used++]=phase;
    ++counters_.stamps;
    return true;
}

Phase Timeline::Enter(Phase phase) noexcept {
    const Phase before=phase_;
    if(phase==before)return before;
    phase_=phase;
    if(!open_)return before;
    if(!open_->coarse || before==Phase::gap || phase==Phase::present || before==Phase::present) {
        const Clock clock(counters_.cycles);
        Stamp(phase);
    }
    return before;
}

void Timeline::BeforeFlush() noexcept {
    if(!open_)return;
    const Clock clock(counters_.cycles);
    if(Stamp(Phase::gap))submitted_=open_->stamps[open_->used-1];
}

void Timeline::AfterFlush() noexcept {
    if(!open_)return;
    const Clock clock(counters_.cycles);
    Stamp(phase_);
}

void Timeline::End() noexcept {
    if(!open_)return;
    const Clock clock(counters_.cycles);
    Slot& slot=*open_;
    const bool closed=Stamp(Phase::other,true);
    context_->End(slot.disjoint.Get());
    open_=nullptr;
    phase_=Phase::other;
    if(slot.truncated)++counters_.truncated;
    if(!closed)return;   // no end: the slot is free again
    slot.pending=true;++pending_;
    next_=(next_+1)%kSlots;
}

bool Timeline::Drained() noexcept {
    if(!submitted_)return false;
    const Clock clock(counters_.cycles);
    std::uint64_t at=0;
    return context_->GetData(submitted_.Get(),&at,sizeof(at),kNoFlush)==S_OK;
}

unsigned Timeline::Collect(Frame* out,unsigned room) noexcept {
    if(!pending_)return 0;
    const Clock clock(counters_.cycles);
    unsigned n=0;
    while(pending_ && n<room) {
        Slot& slot=slots_[(next_+kSlots-pending_)%kSlots];
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT rate{};
        std::uint64_t at=0,last=0;
        // The clock's query ends after the last stamp, so this first read is the only one that is refused in practice.
        HRESULT hr=context_->GetData(slot.disjoint.Get(),&rate,sizeof(rate),kNoFlush);
        Frame frame{};
        bool ordered=true;
        for(unsigned i=0;hr==S_OK && i<slot.used;++i) {
            hr=context_->GetData(slot.stamps[i].Get(),&at,sizeof(at),kNoFlush);
            if(hr!=S_OK)break;
            if(i) {
                if(at<last)ordered=false;
                else if(rate.Frequency) {
                    const double ms=static_cast<double>(at-last)*1000.0/static_cast<double>(rate.Frequency);
                    frame.ms[static_cast<unsigned>(slot.phases[i-1])]+=ms;
                    frame.whole+=ms;
                }
            }
            last=at;
        }
        if(FAILED(hr)) {Fail();return n;}
        if(hr!=S_OK) {++counters_.notReady;break;}
        slot.pending=false;--pending_;
        if(rate.Disjoint || !rate.Frequency) {++counters_.disjoint;continue;}
        if(!ordered) {++counters_.backwards;continue;}
        frame.id=slot.id;frame.stamps=slot.used;frame.coarse=slot.coarse;frame.truncated=slot.truncated;
        out[n++]=frame;
    }
    return n;
}
}  // namespace crew::gputime
