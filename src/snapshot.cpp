// The snapshot container (snapshot.h has the contract).
#include "snapshot.h"
#include <algorithm>
#include <malloc.h>
#include <new>

namespace crew::snapshot {
void SnapshotBuffer::DropRows(Slot& s) noexcept {
    for(int i=0;i<kSections;++i) {
        auto& r=s.data.rows_[i];
        // free_ has room for every block ever made (TakeBlock), so this does not allocate.
        if(r.block && --r.block->refs==0)free_[i].push_back(r.block);
        r={};
    }
}

SnapshotBuffer::~SnapshotBuffer() {
    for(auto& s:slots_)DropRows(s);
    for(auto& blocks:free_)for(auto* b:blocks){_aligned_free(b->data);delete b;}
}

Snapshot::Block* SnapshotBuffer::TakeBlock(int section,std::size_t size) noexcept {
    if(size>SIZE_MAX-size/4-4095)return nullptr;   // growth and alignment must not wrap
    auto& blocks=free_[section];
    Snapshot::Block* b=nullptr;
    if(blocks.empty()) {
        // Each slot refers to one block at most: this many exist at the most, all free at once in the worst case.
        try { blocks.reserve(kSlots); } catch(const std::bad_alloc&) { return nullptr; }
        b=new(std::nothrow) Snapshot::Block{};
        if(!b)return nullptr;
    } else {
        b=blocks.back();
        blocks.pop_back();
    }
    if(b->size<size) {
        _aligned_free(b->data);
        const std::size_t room=(size+size/4+4095)&~std::size_t{4095};
        b->data=static_cast<std::uint8_t*>(_aligned_malloc(room,64));
        b->size=b->data ? room : 0;
        if(!b->data){blocks.push_back(b);return nullptr;}
    }
    b->refs=1;
    return b;
}

bool SnapshotBuffer::Begin() noexcept {
    if(writing_>=0)Abandon();
    failed_=false;
    for(;;) {
        int best=-1;
        std::uint64_t oldest=~std::uint64_t{0};
        for(int i=0;i<kSlots;++i) {
            const auto state=slots_[i].state.load();
            if(!state){best=i;oldest=0;break;}
            if((state&kReaders) || i==last_ || state>=oldest)continue;
            best=i;oldest=state;
        }
        if(best<0){++counts_.dropped;return false;}
        // A reader may have come in since. Then another is the oldest unread one, and the reader holds at most two.
        if(oldest && !slots_[best].state.compare_exchange_strong(oldest,0))continue;
        DropRows(slots_[best]);
        writing_=best;
        return true;
    }
}

void* SnapshotBuffer::Reserve(Section s,std::uint32_t rows,std::uint32_t rowBytes) noexcept {
    const int i=static_cast<int>(s);
    if(writing_<0 || i>=kSections || !rowBytes)return nullptr;
    auto& r=slots_[writing_].data.rows_[i];
    if(r.block){failed_=true;return nullptr;}   // written twice: two writers for one section
    const std::size_t size=static_cast<std::size_t>(rows)*rowBytes;
    r.block=TakeBlock(i,size ? size : 1);
    if(!r.block){failed_=true;return nullptr;}
    r.count=rows;r.bytes=rowBytes;
    return r.block->data;
}

void SnapshotBuffer::ReusePrevious(Section s) noexcept {
    const int i=static_cast<int>(s);
    if(writing_<0 || i>=kSections || last_<0)return;
    auto& r=slots_[writing_].data.rows_[i];
    if(r.block){failed_=true;return;}
    // last_ is never taken back while it is the newest, and its rows are only read.
    r=slots_[last_].data.rows_[i];
    if(r.block)++r.block->refs;
}

bool SnapshotBuffer::Publish(const SnapshotHeader& header) noexcept {
    if(writing_<0)return false;
    if(failed_){++counts_.failed;Abandon();return false;}
    auto& s=slots_[writing_];
    s.data.header_=header;
    if(cut_)s.data.header_.cutAll=1;
    cut_=false;
    s.qpc.store(header.qpc);
    s.cut.store(s.data.header_.cutAll!=0);
    s.state.store(++number_<<kNumber);
    last_=writing_;writing_=-1;
    ++counts_.published;
    return true;
}

void SnapshotBuffer::Abandon() noexcept {
    if(writing_<0)return;
    DropRows(slots_[writing_]);
    writing_=-1;
}

void SnapshotBuffer::Clear() noexcept {
    Abandon();
    floor_.store(number_);
    last_=-1;cut_=true;
    ++counts_.cleared;
}

bool SnapshotBuffer::Pin(int slot,std::uint64_t number) noexcept {
    // The one reader's own: nobody else changes the reader count, so the word is either this one or another publication.
    auto state=slots_[slot].state.load();
    while(state>>kNumber==number)
        if(slots_[slot].state.compare_exchange_weak(state,state+kReader))return true;
    return false;
}

void SnapshotBuffer::Release() noexcept {
    for(int& h:held_)if(h>=0){slots_[h].state.fetch_sub(kReader);h=-1;}
}

FrameView SnapshotBuffer::Acquire(std::int64_t moment) noexcept {
    Release();
    struct Seen { int slot; std::uint64_t number; std::int64_t qpc; bool cut; };
    for(;;) {
        Seen seen[kSlots];
        int n=0;
        const auto floor=floor_.load();
        for(int i=0;i<kSlots;++i) {
            const auto state=slots_[i].state.load();
            const auto number=state>>kNumber;
            if(number<=floor)continue;
            const Seen s{i,number,slots_[i].qpc.load(),slots_[i].cut.load()};
            // Read between a taking back and a publication, the two could be another step's.
            if(slots_[i].state.load()>>kNumber!=number)continue;
            int at=n++;
            for(;at>0 && seen[at-1].number>s.number;--at)seen[at]=seen[at-1];
            seen[at]=s;
        }
        if(!n)return {};
        int c=0;
        while(c<n-1 && seen[c].qpc<moment)++c;
        // Pinning fails only when the writer took that slot back: it has published since, look again.
        if(!Pin(seen[c].slot,seen[c].number))continue;
        held_[0]=seen[c].slot;
        FrameView v;
        v.cur=&slots_[seen[c].slot].data;
        v.starved=seen[c].qpc<moment;
        if(c>0 && !seen[c].cut && Pin(seen[c-1].slot,seen[c-1].number)) {
            held_[1]=seen[c-1].slot;
            v.prev=&slots_[seen[c-1].slot].data;
            v.gap=static_cast<std::uint32_t>(v.cur->header_.tick-v.prev->header_.tick);
            const auto span=v.cur->header_.qpc-v.prev->header_.qpc;
            if(span>0 && !v.starved) {
                const auto in=moment-v.prev->header_.qpc;
                v.alpha=in<=0 ? 0.f : static_cast<float>(static_cast<double>(in)/static_cast<double>(span));
            }
        }
        return v;
    }
}

FrameView SnapshotBuffer::AcquireLast(std::uint64_t tick,float alpha) noexcept {
    Release();
    // Order by the publication number only. A slot's header is ordinary
    // memory, and cannot even be inspected before we own a reader count.
    FrameView view;
    std::uint64_t before=UINT64_MAX;
    const auto floor=floor_.load();
    for(;;) {
        std::uint64_t newest=floor;
        int slot=-1;
        for(int i=0;i<kSlots;++i) {
            const auto number=slots_[i].state.load()>>kNumber;
            if(number>newest && number<before){newest=number;slot=i;}
        }
        if(slot<0)break;
        if(!Pin(slot,newest))continue;
        auto& s=slots_[slot];
        before=newest;
        const auto& h=s.data.Header();
        if(!view) {
            if(h.tick!=tick){s.state.fetch_sub(kReader);continue;}
            held_[0]=slot;
            view.cur=&s.data;
            if(h.cutAll)break;
        } else {
            // A non-monotonic step or a large gap is a discontinuity.
            // Never search past such a boundary for a convenient pair.
            if(h.tick<tick && tick-h.tick<=4) {
                held_[1]=slot;
                view.prev=&s.data;
                view.gap=static_cast<std::uint32_t>(tick-h.tick);
                view.alpha=alpha<0.f ? 0.f : alpha<1.f ? alpha : 1.f;
            } else s.state.fetch_sub(kReader);
            break;
        }
    }
    if(floor_.load()!=floor){Release();return {};}
    return view;
}

namespace {
std::atomic<std::int64_t> delay{0};
}
SnapshotBuffer& Main() noexcept {
    static SnapshotBuffer& buffer=*new SnapshotBuffer;   // never destroyed: the picture thread may outlive the statics
    return buffer;
}
void SetDelay(std::int64_t qpc) noexcept { delay.store(qpc,std::memory_order_relaxed); }
FrameView AcquireFrameView(std::int64_t presentQpc) noexcept {
    return Main().Acquire(presentQpc-delay.load(std::memory_order_relaxed));
}

void RowIndex::Build(const Snapshot* prev) {
    rows_=prev ? prev->Data<RootRow>(Section::Roots) : nullptr;
    count_=rows_ ? prev->Rows(Section::Roots) : 0;
    std::fill(first_.begin(),first_.end(),0u);
    for(std::uint32_t i=0;i<count_;++i) {
        if(rows_[i].part)continue;
        const auto slot=rows_[i].id.slot;
        if(slot>=first_.size())first_.resize(static_cast<std::size_t>(slot)+slot/2+64,0u);
        first_[slot]=i+1;
    }
}

void ObjectIds::Let(std::uint32_t slot) noexcept {
    auto& e=entries_[slot];
    index_.Erase(e.object);
    drop_(e.control);
    e.object=nullptr;e.control=nullptr;
    free_.push_back(slot);   // room for every slot: Take reserved it
}

ObjId ObjectIds::Take(const void* object,void* control,bool& fresh) {
    fresh=false;
    const int known=index_.Find(object);
    if(known>=0) {
        auto& e=entries_[static_cast<std::size_t>(known)];
        if(e.control==control){e.pass=pass_;return {static_cast<std::uint32_t>(known),e.generation};}
        Let(static_cast<std::uint32_t>(known));   // another object at the same address
    }
    fresh=true;
    std::uint32_t slot;
    if(free_.empty()) {
        slot=static_cast<std::uint32_t>(entries_.size());
        entries_.push_back({});
        free_.reserve(entries_.capacity());
    } else {
        slot=free_.back();
        free_.pop_back();
    }
    auto& e=entries_[slot];
    if(!++e.generation)e.generation=1;
    e.object=object;e.control=control;e.pass=pass_;
    hold_(control);
    index_.Set(object,static_cast<int>(slot));
    return {slot,e.generation};
}

void ObjectIds::Sweep() noexcept {
    for(std::uint32_t i=0;i<entries_.size();++i)if(entries_[i].object && entries_[i].pass!=pass_)Let(i);
    ++pass_;
}
void ObjectIds::Clear() noexcept {
    for(std::uint32_t i=0;i<entries_.size();++i)if(entries_[i].object)Let(i);
}

std::int64_t StepClock::Step(std::int64_t now,bool& restarted) noexcept {
    const double t=static_cast<double>(now);
    double late=t-(at_+period_);
    // A stall is one long wait between two steps. Lateness that builds up step by step is a simulation slower than the
    // period: restarting on that would put the period back to nominal and never follow it.
    restarted=!started_ || t-came_>5*period_ || late<-5*period_;
    came_=t;
    if(restarted) {
        started_=true;period_=nominal_;at_=t;
        return now;
    }
    // No burst makes a step two periods late: what is over that is taken at once, the period follows from the rest.
    if(late>2*period_){at_+=late-2*period_;late=2*period_;}
    // Never backwards: late is above -5 periods and only a tenth of it is taken.
    at_+=period_+0.1*late;
    period_+=0.005*late;
    if(period_<0.5*nominal_)period_=0.5*nominal_;
    if(period_>4*nominal_)period_=4*nominal_;
    return static_cast<std::int64_t>(at_);
}
}  // namespace crew::snapshot
