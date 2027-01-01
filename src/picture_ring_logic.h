// Render queue recording, isolated from the native hooks. A reserve pointer
// stays valid until Drain. Only an admitted, complete packet may be relayed.
// The real writer is never called by a worker and is never invoked under a
// lock. See docs/re/render-ring-writers-re.md for the two non-render rings.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <vector>

namespace crew::picture::ring {

struct ProbeParts {bool game,render;};
constexpr ProbeParts PartsFor(bool pictureSplit,bool gpuTiming) noexcept {
    return {gpuTiming && !pictureSplit,gpuTiming};
}

// A simple copy needs more than n*16 readable bytes. At 7D8400 the
// callback's destructor distinguishes inline and allocated storage by
// comparing pointers *inside its final slot*. Keep the entire producer on
// the original path. The three visibility packets have the same hazard.
// This is an offline inventory, not a grant to install an interception.
enum class Storage {Unknown,Values,Retained,Member,Stack,Inline};
constexpr Storage Classify(std::uint32_t producer) noexcept {
    switch(producer) {
    case 0x7D8400:case 0x11B6770:case 0x11B6AA0:case 0x11B6F90:return Storage::Inline;
    case 0x111CC20:case 0x16316B0:return Storage::Stack;
    case 0x6DD320:case 0x1104C50:case 0x1104CB0:case 0x1104D10:case 0x1104D70:
    case 0x118E500:case 0x11B2DF0:return Storage::Member;
    case 0x111F910:case 0x11367F0:case 0x113EE60:case 0x1156300:case 0x115DC00:return Storage::Retained;
    case 0x10FFFB0:case 0x111D360:case 0x111D850:case 0x111DD40:return Storage::Values;
    default:return Storage::Unknown;
    }
}
struct Cursor {
    std::uint32_t position=0,limit=0;
    // 51D60 resets to zero when a group ends on or beyond the boundary,
    // using a contiguous spill area for the group. It does not do modulo.
    bool Advanced(Cursor after,std::uint32_t count) const noexcept {
        if(!limit || position>=limit || limit!=after.limit || !count)return false;
        const auto next=std::uint64_t(position)+count;
        return after.position==(next>=limit?0u:std::uint32_t(next));
    }
};
struct alignas(16) Cell {unsigned char bytes[16];};
static_assert(sizeof(Cell)==16 && alignof(Cell)==16);
struct Stats {
    std::uint64_t units=0,groups=0,published=0,markers=0,wrong=0;
};

namespace detail {
template<class T>
bool Space(std::vector<T>& v,std::size_t more) noexcept {
    const auto spare=v.max_size()-v.size();
    if(more>spare)return false;
    if(v.capacity()-v.size()>=more)return true;
    const auto growth=(std::max)(more,(std::min)(spare,(std::max)(std::size_t{16},v.size())));
    try {v.reserve(v.size()+growth);}
    catch(const std::bad_alloc&) {return false;}
    return true;
}
} // namespace detail

// One owner, or externally serialized operations while the scene workers
// append visibility markers. No allocation after a writer receives a span:
// claim the complete packet, including space for split commits, up front.
class Table final {
public:
    static constexpr std::uint32_t kBlock=4096;
    static constexpr unsigned kParts=8;
    struct Packet {
        std::uint32_t count=0;
        std::uint32_t lengths[kParts]{};
    };
    enum class Result {Ready,Original,Invalid};
    explicit Table(std::uint32_t blocks=64) noexcept : maxBlocks_(blocks) {}
    Table(const Table&)=delete;
    Table& operator=(const Table&)=delete;
    bool Broken() const noexcept {return broken_;}
    bool Open() const noexcept {return parts_!=0 || current_!=none;}
    bool Empty() const noexcept {return !Open() && order_.empty();}
    std::size_t Blocks() const noexcept {return blocks_.size();}
    const Stats& Counts() const noexcept {return stats_;}

    Result Start(const Packet& packet) noexcept {
        if(broken_ || draining_ || Open() || !packet.count || packet.count>kParts)return Fail();
        std::uint32_t total=0;
        for(unsigned i=0;i<packet.count;++i) {
            const auto n=packet.lengths[i];
            if(!n)return Fail();
            if(n>kBlock-total)return Result::Original;
            total+=n;
        }
        if(!detail::Space(order_,std::size_t(total)+packet.count))return Result::Original;
        const bool next=total>kBlock-used_;
        const auto page=at_+unsigned(next);
        if(page>=maxBlocks_)return Result::Original;
        if(page==blocks_.size()) {
            if(!detail::Space(blocks_,1))return Result::Original;
            std::unique_ptr<Cell[]> block(new(std::nothrow) Cell[kBlock]);
            if(!block)return Result::Original;
            blocks_.push_back(std::move(block));
        }
        if(next){at_=page;used_=0;}
        packet_=packet;parts_=packet.count;
        remaining_=total+packet.count;
        return Result::Ready;
    }

    Cell* Reserve(std::uint32_t n) noexcept {
        if(broken_ || draining_ || !Open() || !parts_ || n!=packet_.lengths[packet_.count-parts_]) {
            Fail();return nullptr;
        }
        if(current_!=none && order_[current_].size!=claimed_){Fail();return nullptr;}
        auto* block=blocks_[at_].get()+used_;
        current_=order_.size();
        order_.push_back({Kind::Group,block,0});
        --remaining_;--parts_;
        used_+=n;claimed_=n;
        return block;
    }

    bool Commit(std::uint32_t n) noexcept {
        if(broken_ || draining_ || current_==none || !n || n>claimed_-order_[current_].size) {
            Fail();return false;
        }
        order_[current_].size+=n;
        order_.push_back({Kind::Commit,nullptr,n});
        remaining_-=n;
        return true;
    }

    // Single raw groups may intentionally discard a suffix. With a known
    // multi-part message the whole shape must be supplied including its body.
    bool Finish() noexcept {
        if(broken_ || draining_ || parts_ || current_==none ||
           (packet_.count>1 && order_[current_].size!=claimed_)){Fail();return false;}
        current_=none;remaining_=0;
        return true;
    }
    bool Submit() noexcept {
        if(broken_ || draining_ || Open()){Fail();return false;}
        if(!detail::Space(order_,1))return false;
        order_.push_back({Kind::Publish,nullptr,0});return true;
    }
    // A marker retains its exact position relative to individual commits.
    bool Marker(std::uint32_t id) noexcept {
        if(broken_ || draining_)return false;
        if(!detail::Space(order_,std::size_t(remaining_)+1))return false;
        order_.push_back({Kind::Visibility,nullptr,id});return true;
    }

    // Copies referenced outside the ring have independent lifetime. They
    // survive replay until the owner confirms consumption at a real fence.
    // A drain, a publication and a successful GPU submission are not fences.
    const void* Keep(const void* bytes,std::size_t size) noexcept {
        if(!bytes || !size || broken_ || draining_ || size>kKeptBytes-keptBytes_ ||
           !detail::Space(kept_,1))return nullptr;
        std::unique_ptr<Cell[]> saved(new(std::nothrow) Cell[(size+sizeof(Cell)-1)/sizeof(Cell)]);
        if(!saved)return nullptr;
        std::memcpy(saved.get(),bytes,size);
        keptBytes_+=size;
        kept_.push_back(std::move(saved));
        return kept_.back().get();
    }
    bool RetireAfterFence() noexcept {
        if(!Empty() || broken_ || draining_)return false;
        kept_.clear();keptBytes_=0;return true;
    }
    std::size_t KeptBytes() const noexcept {return keptBytes_;}

    // Caller must own the writer exclusively for the whole replay. A
    // failure after the first committed word can never replay the prefix.
    template<class Writer>
    bool Drain(Writer& out) noexcept {
        if(broken_ || draining_ || Open()){Fail();return false;}
        draining_=true;
        std::uint32_t outstanding=0;
        for(const auto& op:order_) {
            if(broken_)return Stop();
            switch(op.kind) {
            case Kind::Group: {
                if(outstanding)return Stop();
                if(!op.size)break;
                auto* target=out.Reserve(op.size);
                if(!target)return Stop();
                std::memcpy(target,op.source,op.size*sizeof(Cell));
                outstanding=op.size;
                ++stats_.groups;
                break;
            }
            case Kind::Commit: {
                if(op.size>outstanding)return Stop();
                const Cursor before=out.Position();
                out.Commit(op.size);
                stats_.units+=op.size;
                outstanding-=op.size;
                if(!before.Advanced(out.Position(),op.size)){++stats_.wrong;return Stop();}
                break;
            }
            case Kind::Publish:out.Submit();++stats_.published;break;
            case Kind::Visibility:
                if(!out.Apply(op.size))return Stop();
                ++stats_.markers;
                break;
            }
        }
        if(outstanding || broken_)return Stop();
        draining_=false;
        order_.clear();
        const auto used=used_ ? at_+1 : 0;
        if(used>highWater_)highWater_=used;
        used_=0;at_=0;
        return true;
    }

    // Count simulation steps, not intermediate fences or zero-step views.
    void EndStep() noexcept {
        if(!Empty() || broken_ || draining_)return;
        if(highWater_*2<blocks_.size()) {
            quietPeak_=(std::max)(quietPeak_,highWater_);
            if(++quiet_>=600) {
                blocks_.resize((std::max)(std::size_t{1},quietPeak_));
                quiet_=0;
            }
        } else quiet_=0;
        if(!quiet_)quietPeak_=0;
        highWater_=0;
    }
private:
    enum class Kind : std::uint8_t {Group,Commit,Publish,Visibility};
    struct Entry {Kind kind;Cell* source;std::uint32_t size;};
    static constexpr std::size_t none=(std::numeric_limits<std::size_t>::max)();
    static constexpr std::size_t kKeptBytes=16u*1024u*1024u;
    std::vector<Entry> order_;
    std::vector<std::unique_ptr<Cell[]>> blocks_,kept_;
    std::size_t current_=none,at_=0,highWater_=0,quietPeak_=0,keptBytes_=0;
    std::uint32_t maxBlocks_,parts_=0,claimed_=0,used_=0,remaining_=0,quiet_=0;
    Packet packet_{};
    bool draining_=false,broken_=false;
    Stats stats_{};
    Result Fail() noexcept {broken_=true;return Result::Invalid;}
    bool Stop() noexcept {draining_=false;broken_=true;return false;}
};
} // namespace crew::picture::ring
