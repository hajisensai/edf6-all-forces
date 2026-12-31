// Offline transaction shared by the ring owner and visibility jobs.
// All recording uses a single sequence. The owner joins participating jobs
// before replay. The previous per-lane prototype reordered different writers
// at overflow and immediately forwarded Release, which is not safe here.
#pragma once
#include "picture_ring_logic.h"
#include <array>
#include <mutex>
#include <thread>

namespace crew::picture::umbra {

struct Handle {
    void* pointer=nullptr;
    std::uint64_t incarnation=0;
    explicit operator bool() const noexcept {return pointer && incarnation;}
};
enum class Op : std::uint32_t {Matrix,Property,Bitmask,Cell,CullDistance,RenderCost,Release};
struct alignas(16) Change {
    Handle object,cell;
    Op op=Op::Matrix;
    std::int32_t argument=0;
    std::uint32_t mask=0;
    std::uint32_t enabled=0;
    alignas(16) std::array<float,16> values{};
    // The original validators still own the finite/shape checks. Capture
    // all 16 numbers, including values irrelevant to one camera's format.
    static Change Matrix(Handle object,const float (&m)[16]) noexcept {
        Change c{};c.object=object;
        std::memcpy(c.values.data(),m,sizeof(m));
        return c;
    }
};

// No cross-thread permission follows from TLS. A nested recording on this
// thread restores the preceding scope; a worker gets its own empty scope.
class Recording final {
    inline static thread_local const Recording* current_=nullptr;
    const Recording* previous_=current_;
public:
    Recording() noexcept {current_=this;}
    Recording(const Recording&)=delete;
    Recording& operator=(const Recording&)=delete;
    ~Recording() {current_=previous_;}
    static bool Here() noexcept {return current_!=nullptr;}
};

enum class Route {Original,Buffered,NeedBoundary,Refused};
enum class Boundary {Read,Fence,Original,End};
struct Token {
    std::uint64_t window=0;
    std::uint32_t epoch=0;
    explicit operator bool() const noexcept {return epoch!=0 && window!=0;}
};
struct Counts {
    ring::Stats ordered;
    std::uint64_t fenced=0,spilled=0;
    bool refused=false;
};

class Window final {
    enum class State {Idle,Holding,Direct,Replaying,Waiting,Refused};
    mutable std::mutex lock_;
    State state_=State::Idle;
    Token token_{};
    std::thread::id owner_{};
    const void* ring_=nullptr;
    ring::Table table_;
    std::vector<Change> changes_;
    std::vector<void*> releasing_;
    const std::uint32_t changeLimit_;
    unsigned consecutive_=0;
    bool spill_=false,boundary_=false;
    std::uint64_t fenced_=0,spilled_=0;
    ring::Stats report_{};

    bool Matches(Token t) const noexcept {
        return t && t.window==token_.window && t.epoch==token_.epoch;
    }
    bool Owner() const noexcept {return std::this_thread::get_id()==owner_;}
    bool Writing(Token t) const noexcept {
        return state_==State::Holding && Owner() && Matches(t) && !Recording::Here();
    }
    bool Retiring(void* ptr) const noexcept {
        return ptr && std::find(releasing_.begin(),releasing_.end(),ptr)!=releasing_.end();
    }
    Route StopBeforeNext(bool spill) noexcept {
        boundary_=true;spill_=spill_ || spill;return Route::NeedBoundary;
    }
    // Admit a whole known sequence, never just the header. The caller
    // must separately prove lifetime through actual consumption. Unknown
    // callers, interior pointers, stack returns and self-relative callbacks
    // must all stay at the original address once prior work is drained.
    bool Poison(bool ok) noexcept {
        if(!ok && table_.Broken())state_=State::Refused;
        return ok;
    }
    static bool CanStage(std::uint32_t producer,const ring::Table::Packet& plan,bool retained) noexcept {
        const auto type=ring::Classify(producer);
        if(type!=ring::Storage::Values && !(type==ring::Storage::Retained && retained))return false;
        return producer==0x111D850 ? plan.count==1 && plan.lengths[0]==1 :
            plan.count==2 && plan.lengths[0]==1 && plan.lengths[1]==1;
    }
    template<class Writer> struct Replay {
        Writer& out;
        const std::vector<Change>& changes;
        ring::Cursor Position() const noexcept {return out.Position();}
        void* Reserve(std::uint32_t n) noexcept {return out.Reserve(n);}
        void Commit(std::uint32_t n) noexcept {out.Commit(n);}
        void Submit() noexcept {out.Submit();}
        bool Apply(std::uint32_t id) noexcept {
            if(id>=changes.size())return false;
            const auto& c=changes[id];
            if(!out.Live(c.object) || (c.cell.pointer && !out.Live(c.cell)))return false;
            out.Apply(c);
            return true;
        }
    };
public:
    explicit Window(std::uint32_t blocks=64,std::uint32_t changes=65536) noexcept :
        table_(blocks),changeLimit_(changes) {}
    // Enter only after the ordinary same-thread front/back recording has
    // completed successfully. An aborted recording grants no authority.
    Token Begin(const void* target,std::uint32_t epoch,bool admitted) noexcept {
        std::lock_guard<std::mutex> guard(lock_);
        if(!admitted || !target || !epoch || Recording::Here() || state_!=State::Idle ||
           token_.window==UINT64_MAX)return {};
        token_={token_.window+1,epoch};
        owner_=std::this_thread::get_id();ring_=target;
        state_=State::Holding;
        return token_;
    }
    Route Start(Token t,const void* target,std::uint32_t producer,const ring::Table::Packet& plan,
                bool lifetimeProved=false) noexcept {
        std::lock_guard<std::mutex> guard(lock_);
        if(state_==State::Idle)return t ? Route::Refused : Route::Original;
        if(target!=ring_)return Route::Original;
        if(!Owner() || !Matches(t))return Route::Refused;
        if(state_==State::Direct || state_==State::Waiting)return Route::Original;
        if(!Writing(t) || table_.Open())return Route::Refused;
        if(boundary_ || !CanStage(producer,plan,lifetimeProved))return StopBeforeNext(false);
        const auto result=table_.Start(plan);
        if(result==ring::Table::Result::Ready)return Route::Buffered;
        if(result==ring::Table::Result::Original)return StopBeforeNext(true);
        state_=State::Refused;
        return Route::Refused;
    }
    ring::Cell* Reserve(Token t,std::uint32_t n) noexcept {
        std::lock_guard<std::mutex> guard(lock_);
        if(!Writing(t))return nullptr;
        auto* output=table_.Reserve(n);
        Poison(output!=nullptr);
        return output;
    }
    bool Commit(Token t,std::uint32_t n) noexcept {
        std::lock_guard<std::mutex> guard(lock_);
        return Writing(t) && Poison(table_.Commit(n));
    }
    bool FinishPacket(Token t) noexcept {
        std::lock_guard<std::mutex> guard(lock_);
        return Writing(t) && Poison(table_.Finish());
    }
    Route Publish(Token t) noexcept {
        std::lock_guard<std::mutex> guard(lock_);
        if(!Matches(t) || !Owner())return Route::Refused;
        if(state_==State::Direct || state_==State::Waiting)return Route::Original;
        if(!Writing(t) || table_.Open())return Route::Refused;
        if(boundary_)return Route::NeedBoundary;
        if(!table_.Submit())return StopBeforeNext(true);
        return Route::Buffered;
    }
    // Each worker uses the token obtained from its owning joined batch.
    // NeedBoundary leaves the current change untouched. Workers must hand
    // control to the owner; they may not call the original out of sequence.
    Route Write(Token t,const Change& change) noexcept {
        std::lock_guard<std::mutex> guard(lock_);
        if(state_==State::Idle)return t ? Route::Refused : Route::Original;
        if(!Matches(t))return Route::Refused;
        if(state_==State::Direct)return Route::Original;
        if(state_==State::Waiting)return Owner()?Route::Original:Route::Refused;
        if(state_!=State::Holding || Recording::Here())return Route::Refused;
        if(!change.object || change.op>Op::Release || (change.op==Op::Property && change.enabled>1) ||
           (change.cell.pointer && (!change.cell || change.op!=Op::Cell)) ||
           Retiring(change.object.pointer) || Retiring(change.cell.pointer))return Route::Refused;
        if(boundary_)return Route::NeedBoundary;
        if(changes_.size()>=changeLimit_ || !ring::detail::Space(changes_,1) ||
           (change.op==Op::Release && !ring::detail::Space(releasing_,1)) ||
           !table_.Marker(static_cast<std::uint32_t>(changes_.size())))return StopBeforeNext(true);
        changes_.push_back(change);
        if(change.op==Op::Release)releasing_.push_back(change.object.pointer);
        return Route::Buffered;
    }
    // No application callback under lock. During replay even the owner
    // must not enter again. During an actual fence the owner can pump host
    // messages, but cannot start another session or use a stale token.
    template<class Writer>
    bool Flush(Token t,Boundary why,Writer& out) noexcept {
        bool wait=false;
        {
            std::lock_guard<std::mutex> guard(lock_);
            if(!Matches(t) || !Owner() || Recording::Here() ||
               (state_!=State::Holding && state_!=State::Direct) || table_.Open())return false;
            if(state_==State::Direct && why!=Boundary::End)return false;
            state_=State::Replaying;
            wait=why==Boundary::Fence || why==Boundary::Read || why==Boundary::Original || boundary_;
        }
        Replay<Writer> replay{out,changes_};
        bool ok=table_.Drain(replay);
        if(ok && wait) {
            {
                std::lock_guard<std::mutex> guard(lock_);
                state_=State::Waiting;
            }
            ok=out.Fence();
            if(ok)ok=table_.RetireAfterFence();
        }
        std::lock_guard<std::mutex> guard(lock_);
        report_=table_.Counts();
        if(!ok){state_=State::Refused;return false;}
        changes_.clear();releasing_.clear();
        if(wait)++fenced_;
        if(spill_ && boundary_)++spilled_;
        if(why==Boundary::End) {
            table_.EndStep();
            consecutive_=spill_ ? consecutive_+1 : 0;
            state_=consecutive_>=3?State::Refused:State::Idle;
            spill_=false;
        } else state_=boundary_ || why==Boundary::Original ? State::Direct:State::Holding;
        boundary_=false;
        return true;
    }
    Counts Stats() const noexcept {
        std::lock_guard<std::mutex> guard(lock_);
        return {report_,fenced_,spilled_,state_==State::Refused};
    }
};

} // namespace crew::picture::umbra
