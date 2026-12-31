#pragma once

#include <Windows.h>
#include <xmmintrin.h>
#include <intrin.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace crew::bulletstep {

using ClearFn = void(__fastcall*)(void*, std::uint64_t, const void*);
using SplitFn = void(__fastcall*)(unsigned char*, const float*, const float*, bool);
using StepFn = void(__fastcall*)(unsigned char*, const unsigned char*);

constexpr std::size_t kCollector = 0x800;
constexpr unsigned kChunk = 8, kMinParallel = 16;

struct Query {
    unsigned char* core;
    const float* from;
    const float* to;
    const float* extent;
};

// Havok must run first because its cast empties the collector. Later sources
// append through addBody in array order, without touching settlement state.
struct Source {
    void* self;
    void (*prepare)(void*);
    void (*collect)(void*, const Query&);
    void (*finish)(void*) noexcept;
};
struct Native {
    const Source* sources;
    unsigned sourceCount;
    ClearFn clear;
    SplitFn split;
    StepFn step;
};
enum class Kind : unsigned char { cast, done, barrier };
struct alignas(16) Job {
    float to[4];
    float extent[4];
    unsigned char* core;
    std::uint64_t padding = 0;  // Keep each job's SSE operands aligned in arrays.
};
struct Batch {
    const Native* native;
    Job* jobs;
    unsigned count;
    std::atomic<unsigned> next;
};

namespace detail {
template<class T> inline T Read(const void* p, std::size_t offset) noexcept {
    T value;
    std::memcpy(&value, static_cast<const unsigned char*>(p) + offset, sizeof value);
    return value;
}
template<class T> inline void Write(void* p, std::size_t offset, T value) noexcept {
    std::memcpy(static_cast<unsigned char*>(p) + offset, &value, sizeof value);
}

inline void CountOwner(unsigned char* core) {
    auto* ctrl = Read<unsigned char*>(core, 0x9D8);
    if (!ctrl) return;
    auto* count = reinterpret_cast<long*>(ctrl + 8);
    long value = *static_cast<volatile long*>(count);
    for (;;) {
        if (!value) return;
        const long next = static_cast<long>(static_cast<unsigned>(value) + 1u);
        const long was = _InterlockedCompareExchange(count, next, value);
        if (was == value) break;
        value = was;
    }

    // The native weak lock re-reads both pointers after acquiring a reference.
    auto* obj = Read<unsigned char*>(core, 0x9D0);
    ctrl = Read<unsigned char*>(core, 0x9D8);
    if (obj) Write(obj, 0x2C, Read<unsigned>(obj, 0x2C) + 1u);
    using Destroy = void(__fastcall*)(void*);
    if (ctrl && _InterlockedExchangeAdd(reinterpret_cast<long*>(ctrl + 8), -1) == 1) {
        Read<Destroy*>(ctrl, 0)[0](ctrl);
        if (_InterlockedExchangeAdd(reinterpret_cast<long*>(ctrl + 12), -1) == 1)
            Read<Destroy*>(ctrl, 0)[1](ctrl);
    }
}
}  // namespace detail

inline Kind Classify(const unsigned char* core) noexcept {
    if (detail::Read<unsigned>(core, 0xAF4) & 0x8000) return Kind::done;
    const unsigned type = detail::Read<unsigned>(core, 0xAF0);
    return type == 0 ? Kind::cast : type <= 2 ? Kind::barrier : Kind::done;
}

inline void Begin(const Native& native, unsigned char* core) {
    alignas(16) const unsigned char empty[0x50]{};
    detail::Write(core, 0x820, 0u);
    native.clear(core + 0x6C0, 0, empty);
    core[0x8C1] = 0;
    detail::Write(core, 0xAF4, detail::Read<unsigned>(core, 0xAF4) & ~4u);
}

// Keep both single-precision rounding points even in builds that enable FMA.
#pragma float_control(precise, on, push)
#pragma fp_contract(off)
inline bool Prelude(unsigned char* core, const unsigned char* dt, Job& job) {
    const bool timed = detail::Read<unsigned>(core, 0xBC0) == 1;
    core[0xBC4] = !timed || detail::Read<unsigned>(dt, 4) == 0;
    detail::Write(core, 0xAFC, timed ? detail::Read<unsigned>(dt, 8) : 1u);
    if ((core[0xAF4] & 1) || core[0xC00]) return false;
    detail::CountOwner(core);

    const __m128 k = _mm_set1_ps(1.0f / 60.0f);
    auto* vel = reinterpret_cast<float*>(core + 0xB90);
    const __m128 acc = _mm_loadu_ps(reinterpret_cast<const float*>(core + 0xBA0));
    const __m128 pos = _mm_loadu_ps(reinterpret_cast<const float*>(core + 0xB80));
    const __m128 v = _mm_add_ps(_mm_mul_ps(acc, k), _mm_loadu_ps(vel));
    _mm_store_ps(job.to, _mm_add_ps(_mm_mul_ps(v, k), pos));
    job.to[3] = 1.0f;
    std::memcpy(vel, &v, 3 * sizeof(float));
    if (!core[0xBC4]) {
        std::memcpy(core + 0xB80, job.to, sizeof job.to);
        return false;
    }
    job.core = core;
    job.extent[0] = job.extent[1] = job.extent[2] = detail::Read<float>(core, 0xBE0);
    job.extent[3] = 1.0f;
    return true;
}
#pragma float_control(pop)

inline void PrepareSources(const Native& native) {
    for (unsigned i = 0; i < native.sourceCount; ++i) {
        const Source& source = native.sources[i];
        if (source.prepare) source.prepare(source.self);
    }
}
inline void FinishSources(const Native& native) noexcept {
    for (unsigned i = 0; i < native.sourceCount; ++i) {
        const Source& source = native.sources[i];
        if (source.finish) source.finish(source.self);
    }
}
inline void Sweep(const Native& native, const Job& job) {
    const Query q{job.core, reinterpret_cast<const float*>(job.core + 0xBB0), job.to, job.extent};
    for (unsigned i = 0; i < native.sourceCount; ++i)
        native.sources[i].collect(native.sources[i].self, q);
    native.split(q.core, q.from, q.to, true);
}
inline void Work(Batch& batch) {
    for (;;) {
        const unsigned first = batch.next.fetch_add(kChunk, std::memory_order_relaxed);
        if (first >= batch.count) break;
        const unsigned end = (std::min)(first + kChunk, batch.count);
        for (unsigned i = first; i < end; ++i) Sweep(*batch.native, batch.jobs[i]);
    }
    FinishSources(*batch.native);
}

// Only the game thread advances the list and runs preludes. A last weak
// release can now precede earlier bullets' casts, but destructor order stays
// intact. run must join all workers before returning, with the world unchanged.
class Walk {
public:
    void Start(unsigned char* container) {
        container_ = container;
        cursor_ = Head();
        Drop();
        const auto count = detail::Read<std::size_t>(container, 0x10);
        pending_.reserve(count);
        jobs_.reserve(count);
    }
    void Finish() noexcept {
        container_ = cursor_ = nullptr;
        Drop();
    }

    template<class Run>
    void Advance(const Native& native, unsigned char* core, const unsigned char* dt, Run&& run) {
        if (!container_) {
            native.step(core, dt);
            return;
        }
        const bool expected = at_ < pending_.size();
        if (expected && pending_[at_].core == core) {
            Take(at_++);
            return;
        }
        if (left_) {
            for (std::size_t j = 0; j < pending_.size(); ++j) {
                if (pending_[j].core != core) continue;
                ++resyncs;
                Take(j);
                if (j >= at_) at_ = j + 1;
                return;
            }
        }

        auto* const head = Head();
        auto* node = Next(cursor_);
        if (expected || node == head || Core(node) != core) {
            ++resyncs;
            for (node = Next(head); node != head && Core(node) != core; node = Next(node)) {}
            if (node == head) {
                native.step(core, dt);
                return;
            }
        }
        cursor_ = node;
        if (Classify(core) == Kind::barrier) {
            // Settlement may free any pending bullet or splice its node out.
            Drop();
            ++barriers;
            native.step(core, dt);
            return;
        }

        pending_.erase(std::remove_if(pending_.begin(), pending_.end(),
            [](const Ahead& item) { return !item.core; }), pending_.end());
        at_ = pending_.size();
        jobs_.clear();
        for (auto* p = node; p != head; p = Next(p)) {
            auto* const c = Core(p);
            if (p != node && Classify(c) == Kind::barrier) break;
            if (RequeueSkipped(p, c)) continue;
            Begin(native, c);
            Job job;
            if (Classify(c) == Kind::cast && Prelude(c, dt, job)) jobs_.push_back(job);
            if (p != node) {
                pending_.push_back({p, c});
                ++left_;
            }
        }
        ++segments;
        swept += static_cast<unsigned>(jobs_.size());
        if (!jobs_.empty()) {
            PrepareSources(native);
            Batch batch{&native, jobs_.data(), static_cast<unsigned>(jobs_.size()), {0}};
            run(batch);
        }
    }
    unsigned segments = 0, barriers = 0, swept = 0, resyncs = 0;

private:
    struct Ahead { unsigned char* node; unsigned char* core; };
    static unsigned char* Next(unsigned char* p) { return detail::Read<unsigned char*>(p, 0); }
    static unsigned char* Core(unsigned char* p) { return detail::Read<unsigned char*>(p, 0x10); }
    unsigned char* Head() const { return detail::Read<unsigned char*>(container_, 8); }
    void Drop() noexcept {
        pending_.clear();
        jobs_.clear();
        at_ = left_ = 0;
    }
    void Take(std::size_t i) noexcept {
        pending_[i].core = nullptr;
        --left_;
        cursor_ = pending_[i].node;
    }
    bool RequeueSkipped(unsigned char* node, unsigned char* core) {
        // Only the old prefix can contain bullets already swept on a previous pass.
        for (std::size_t k = 0; k < at_; ++k) {
            if (pending_[k].core != core) continue;
            pending_[k].core = nullptr;
            pending_.push_back({node, core});
            return true;
        }
        return false;
    }
    unsigned char* container_ = nullptr;
    unsigned char* cursor_ = nullptr;
    std::vector<Ahead> pending_;
    std::size_t at_ = 0, left_ = 0;
    std::vector<Job> jobs_;
};

}  // namespace crew::bulletstep
