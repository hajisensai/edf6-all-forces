// Render-thread lifetime for scene-specific queues, cached bindings and
// shared objects. Thread exit can run inside the loader lock. Never call
// the driver, allocate, wait for a fence or run a payload destructor there.
#pragma once
#include "../render_transfer11.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>

struct ID3D11DeviceContext;

namespace crew::retire12 {
using Callback=void (*)(ID3D11DeviceContext*) noexcept;
namespace detail {
inline std::atomic<Callback> callbacks[32]{};
enum Status:unsigned {Free,Owned,Pending,Checking};
struct Meter;
inline std::atomic<Meter*> registered[64]{};
inline std::atomic<bool> changed{};
inline std::atomic<std::uint64_t> nextReport{};
struct Meter {
    std::atomic<std::uint64_t> created{0},released{0},deferred{0},collected{0},full{0},failed{0};
    std::atomic<const char*> channel{nullptr};
    std::atomic<bool> dirty{};
    std::size_t capacity=0;
    void Register(const char* name,std::size_t slots) noexcept {
        const char* expected=nullptr;
        if(!channel.compare_exchange_strong(expected,name,std::memory_order_acq_rel))return;
        capacity=slots;
        for(auto& entry:registered) {
            Meter* empty=nullptr;
            if(entry.compare_exchange_strong(empty,this,std::memory_order_release))return;
        }
    }
    void Change() noexcept {
        dirty.store(true,std::memory_order_release);
        changed.store(true,std::memory_order_release);
    }
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free && std::atomic<bool>::is_always_lock_free);
}

// Cumulative counts of ownership changes, not command submissions,
// resource counts, or estimates of driver allocation size.
struct Summary {
    const char* channel;
    unsigned id;
    std::size_t capacity;
    std::uint64_t created,released,deferred,collected,full,failed;
};
inline bool Changed() noexcept {return detail::changed.load(std::memory_order_acquire);}
inline void Report(std::uint64_t now,void (*emit)(const Summary&) noexcept) noexcept {
    if(!emit || !Changed())return;
    auto next=detail::nextReport.load(std::memory_order_relaxed);
    if(now<next || !detail::nextReport.compare_exchange_strong(next,now+2000,std::memory_order_relaxed))return;
    if(!detail::changed.exchange(false,std::memory_order_acq_rel))return;
    unsigned id=0;
    for(auto& entry:detail::registered) {
        ++id;
        auto* m=entry.load(std::memory_order_acquire);
        if(!m || !m->dirty.exchange(false,std::memory_order_acq_rel))continue;
        // A completed owner counts only after its destructor returned.
        const auto collected=m->collected.load(std::memory_order_acquire);
        const auto released=m->released.load(std::memory_order_acquire);
        const auto deferred=m->deferred.load(std::memory_order_acquire);
        emit({m->channel.load(std::memory_order_acquire),id,m->capacity,
              m->created.load(std::memory_order_acquire),released,deferred,collected,
              m->full.load(std::memory_order_relaxed),m->failed.load(std::memory_order_relaxed)});
    }
}

// Register once at install, before enabling the hook. No callback is
// invoked at process or thread detach. A missing final view is legal.
inline bool Listen(Callback fn) noexcept {
    if(!fn)return false;
    for(auto& slot:detail::callbacks) {
        auto old=slot.load(std::memory_order_acquire);
        if(old==fn || (!old && (slot.compare_exchange_strong(old,fn,std::memory_order_acq_rel) || old==fn)))return true;
    }
    return false;
}
inline void Sweep(ID3D11DeviceContext* context) noexcept {
    if(!context)return;
    static thread_local bool running=false;
    if(running)return;
    running=true;
    for(auto& slot:detail::callbacks) {
        const auto fn=slot.load(std::memory_order_acquire);
        if(!fn)break;
        fn(context);
    }
    running=false;
}

// A DX12 "done" marker precedes the host's wait and final DX11 copies.
// On permanent retirement only, reuse the producer fence to mark the end
// of those copies. A failed signal or an unconfirmed submission is never
// treated as idle. No handler waits on an event or flushes under TLS exit.
struct ReturnFence {
    // Handoff is only for a final, single-producer queue. The owner
    // can post its last host marker before the DX12 completion arrives.
    // A later device may inspect both fences but cannot signal or flush
    // the old immediate context. Neither completion alone frees anything.
    enum class Mode {SameContext,Handoff};
    std::uint64_t tail=0;
    bool touched=false,unconfirmed=false;

    template<class Context,class Fence,class Alias>
    bool Poll(ID3D11DeviceContext* current,ID3D11DeviceContext* owner,Context* dc,
              Fence* ready,Alias* ready11,Fence* done,std::uint64_t serial,
              Mode mode=Mode::SameContext) noexcept {
        const bool handoff=mode==Mode::Handoff;
        if(!current || (current!=owner && (!handoff || !tail)))return false;
        if(!touched && !serial && !unconfirmed)return true;
        if(!ready || !done || !dc || !ready11)return false;
        const auto completed=done->GetCompletedValue();
        if(completed==UINT64_MAX || ready->GetCompletedValue()==UINT64_MAX)return true; // device removed
        if(unconfirmed || (!handoff && completed<serial) || serial>UINT64_MAX-4)return false;
        if(!tail) {
            // Values serial+1 and serial+2 can have been queued by a
            // failed attempt and its recovery marker. Never reuse either.
            const auto value=serial+3;
            if(crew::coverage::Host11(crew::coverage::HostStage::retirement,dc).Signal(ready11,value)<0)return false;
            tail=value;
            crew::coverage::Host11(crew::coverage::HostStage::retirement,dc).Flush();
        }
        return completed>=serial && ready->GetCompletedValue()>=tail;
    }
};

// Each live owner reserves its own retirement slot *before* any GPU work.
// At capacity, Acquire fails and the caller keeps the native path. No
// unbounded queue, eviction of in-flight work, or loader-lock allocation.
// T::TryRetire(context) must reject an unsuitable context, any outstanding
// publication and any GPU work that cannot yet be proved complete.
template<class T,std::size_t Capacity=2>
class ThreadOwner {
    static_assert(Capacity && std::atomic<unsigned>::is_always_lock_free);
    struct Slot {
        std::atomic<unsigned> status{detail::Free};
        T* value=nullptr;
    };
    inline static Slot slots_[Capacity]{};
    inline static detail::Meter meter_{};
    // A stable render-pass name for the counters. It has no connection
    // to code ownership or file names and need not be looked up per draw.
    const char* const channel_;
    Slot* local_=nullptr;
    bool busy_=false;

    void Transfer() noexcept {
        if(!local_)return;
        auto* const old=local_;
        local_=nullptr;
        meter_.deferred.fetch_add(1,std::memory_order_release);
        old->status.store(detail::Pending,std::memory_order_release);
        meter_.Change();
    }
    static void Destroy(Slot& slot,bool collected=false) noexcept {
        T* const dead=slot.value;
        slot.value=nullptr;
        delete dead;
        meter_.released.fetch_add(1,std::memory_order_release);
        if(collected)meter_.collected.fetch_add(1,std::memory_order_release);
        slot.status.store(detail::Free,std::memory_order_release);
        meter_.Change();
    }
public:
    template<std::size_t N>
    explicit constexpr ThreadOwner(const char (&channel)[N]) noexcept : channel_(channel) {
        static_assert(N>1,"a retirement channel must be named");
    }
    ThreadOwner(const ThreadOwner&)=delete;
    ThreadOwner& operator=(const ThreadOwner&)=delete;
    ~ThreadOwner() noexcept {Transfer();}
    // A retiring queue must never accept new submissions, even when the
    // callback needs to start a different view before the tail is ready.
    void Defer() noexcept {if(!busy_)Transfer();}
    T* Get() const noexcept {return local_ && !busy_ ? local_->value : nullptr;}
    T* operator->() const noexcept {return Get();}
    explicit operator bool() const noexcept {return Get()!=nullptr;}

    // Only on an ordinary render callback. A failed poll leaves the full
    // object alive for a later sweep. Concurrent sweeps claim at most once.
    static unsigned Collect(ID3D11DeviceContext* context) noexcept {
        if(!context)return 0;
        unsigned released=0;
        for(auto& slot:slots_) {
            unsigned old=detail::Pending;
            if(slot.status.load(std::memory_order_acquire)!=old ||
               !slot.status.compare_exchange_strong(old,detail::Checking,std::memory_order_acq_rel))continue;
            if(slot.value->TryRetire(context)){Destroy(slot,true);++released;}
            else slot.status.store(detail::Pending,std::memory_order_release);
        }
        return released;
    }
    T* Acquire(ID3D11DeviceContext* context) noexcept {
        if(!context || busy_)return nullptr;
        if(local_)return local_->value;
        busy_=true;
        if(!meter_.channel.load(std::memory_order_acquire))meter_.Register(channel_,Capacity);
        Collect(context);
        bool attempted=false;
        for(auto& slot:slots_) {
            unsigned old=detail::Free;
            if(!slot.status.compare_exchange_strong(old,detail::Owned,std::memory_order_acq_rel))continue;
            attempted=true;
            try {slot.value=new(std::nothrow) T{};}
            catch(...) {slot.value=nullptr;}
            if(slot.value) {
                local_=&slot;
                meter_.created.fetch_add(1,std::memory_order_release);
                meter_.Change();
            } else {
                slot.status.store(detail::Free,std::memory_order_release);
                if(!meter_.failed.fetch_add(1,std::memory_order_relaxed))meter_.Change();
            }
            break;
        }
        if(!attempted && !meter_.full.fetch_add(1,std::memory_order_relaxed))meter_.Change();
        busy_=false;
        return Get();
    }
    bool Retire(ID3D11DeviceContext* context) noexcept {
        if(busy_)return false;
        if(!local_)return true;
        if(!context)return false;
        busy_=true;
        if(local_->value->TryRetire(context)) {
            auto* const old=local_;
            local_=nullptr;
            Destroy(*old);
        }
        busy_=false;
        return !local_;
    }
};
// Sessions use the existing (generation << 1 | enabled) token. Once a
// return fence is armed, no more work may be submitted through that
// owner's queue. New work can acquire another slot while the old one drains.
template<class T,std::size_t Capacity=2>
class SessionOwner {
    using Owner=ThreadOwner<T,Capacity>;
    Owner owner_;
    std::uint64_t token_=0;
    bool busy_=false;
    struct Scope {
        bool& busy;
        explicit Scope(bool& flag) noexcept : busy(flag) {busy=true;}
        ~Scope(){busy=false;}
    };
    void Switch(ID3D11DeviceContext* context,std::uint64_t token) noexcept {
        if(!context || token==token_)return;
        if(!owner_.Retire(context))owner_.Defer();
        token_=token;
    }
public:
    template<std::size_t N>
    explicit constexpr SessionOwner(const char (&channel)[N]) noexcept : owner_(channel) {}
    T* Get() const noexcept {return busy_?nullptr:owner_.Get();}
    void Collect(ID3D11DeviceContext* context,std::uint64_t token) noexcept {
        if(busy_ || !context)return;
        Scope scope(busy_);
        Owner::Collect(context);
        Switch(context,token);
    }
    template<class F>
    bool Use(ID3D11DeviceContext* context,std::uint64_t token,F&& invoke) {
        if(busy_ || !context)return false;
        Scope scope(busy_);
        Switch(context,token);
        if(!(token&1))return false;
        auto* p=owner_.Acquire(context);
        return p && invoke(*p);
    }
};
} // namespace crew::retire12
