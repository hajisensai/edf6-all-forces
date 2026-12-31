// SceneMeasure: how far the stock scene draws would merge, and what they write (measure.cpp). Read only: every hook calls
// the game's own function with its own arguments. The inline parts let frame_pacing.cpp and native_bone_update.cpp report
// without linking measure.cpp, which their offline checks do not build.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace crew::scenedraw {
struct WriteCount {
    std::uint64_t requests[3]{},same[3]{},bytes[3]{};   // skin, rigid, material constants (native_bone_update.cpp Upload)
};
struct Tally {
    WriteCount writes;
    const void* frameConstants=nullptr;
    std::uint64_t pending=0;
    unsigned lastPass=~0u;
    std::uint32_t segment=0,order=0;
    void Submitted(std::size_t before,std::size_t after) noexcept {
        if(before==after)++order;
    }
    // Only a second model draw can close an interval. Discard the tail at a pass or query boundary.
    std::uint64_t Draw(unsigned pass,bool model,const void* b0) noexcept {
        if(pass!=lastPass){pending=0;frameConstants=nullptr;}
        lastPass=pass;
        if(!model)return 0;
        const auto count=pending;
        pending=0;frameConstants=b0;
        return count;
    }
};
inline thread_local Tally* tally=nullptr;               // set on the render thread inside a sampled view only

inline void NoteWrite(unsigned kind,std::uint32_t bytes) noexcept {
    if(auto* const t=tally){++t->writes.requests[kind];t->writes.bytes[kind]+=bytes;}
}
inline void NoteSame(unsigned kind) noexcept { if(auto* const t=tally)++t->writes.same[kind]; }
inline void NoteBuffer(const void* buffer) noexcept {
    if(auto* const t=tally)if(buffer && t->frameConstants==buffer)++t->pending;
}
inline void NoteBarrier(unsigned command) noexcept {
    if(command==5 && tally){++tally->segment;tally->pending=0;tally->frameConstants=nullptr;}
}
bool ViewsInstalled() noexcept;

using ViewFn=void(*)(bool begin) noexcept;
inline std::atomic<ViewFn> onView{nullptr};
inline void NoteView(bool begin) noexcept { if(const auto fn=onView.load(std::memory_order_acquire))fn(begin); }

void InstallMeasure() noexcept;   // at load, after every other hook
}  // namespace crew::scenedraw
