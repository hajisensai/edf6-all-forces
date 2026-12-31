// SceneMeasure: how far the stock scene draws would merge, and what they write (measure.cpp). Read only: every hook calls
// the game's own function with its own arguments. The inline parts let frame_pacing.cpp and native_bone_update.cpp report
// without linking measure.cpp, which their offline checks do not build.
#pragma once
#include <atomic>
#include <cstdint>

namespace crew::scenedraw {
struct WriteCount {
    std::uint64_t requests[3]{},same[3]{},bytes[3]{};   // skin, rigid, material constants (native_bone_update.cpp Upload)
};
struct Tally {
    WriteCount writes;
    const void* frameConstants=nullptr;                 // b0 as the last draw left it
    std::uint64_t frameWrites=0;                        // writes to it after a draw of this view had read it
    std::uint32_t segment=0;
};
inline thread_local Tally* tally=nullptr;               // set on the render thread inside a sampled view only

inline void NoteWrite(unsigned kind,std::uint32_t bytes) noexcept {
    if(auto* const t=tally){++t->writes.requests[kind];t->writes.bytes[kind]+=bytes;}
}
inline void NoteSame(unsigned kind) noexcept { if(auto* const t=tally)++t->writes.same[kind]; }
inline void NoteBuffer(const void* buffer) noexcept {
    if(auto* const t=tally)if(buffer && t->frameConstants==buffer)++t->frameWrites;
}
inline void NoteBarrier() noexcept { if(auto* const t=tally)++t->segment; }

using ViewFn=void(*)(bool begin) noexcept;
inline std::atomic<ViewFn> onView{nullptr};
inline void NoteView(bool begin) noexcept { if(const auto fn=onView.load(std::memory_order_acquire))fn(begin); }

void InstallMeasure() noexcept;   // at load, after every other hook
}  // namespace crew::scenedraw
