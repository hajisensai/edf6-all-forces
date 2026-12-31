// What the world view's owner (frame_pacing.cpp) tells the rewritten scene draws. Render thread only, except the stores.
#pragma once
#include <atomic>
#include <cstdint>

struct ID3D11Device;
struct ID3D11DeviceContext;
namespace crew::scenedraw {
// SyncHook runs once after the render fence, even on frames with no world view.
// Zero means the producer was not installed and is also the empty readback tag.
inline std::atomic<std::uint64_t> sceneFrame{0};
inline std::atomic<bool> opaqueInstalled{false};
inline void NoteFrameEnd() noexcept { sceneFrame.fetch_add(1,std::memory_order_release); }
ID3D11Device* ViewDevice() noexcept;

// A verified world view begins and ends. Nested views report too.
using ViewEdgeFn=void(*)(void* camera,unsigned char* commander,bool begin) noexcept;
// Commander command 3 returned: the visible nodes of this collection are in the commander's lists.
using CollectedFn=void(*)(void* camera,unsigned char* commander) noexcept;
// Before a command runs: true leaves it out.
using SkipFn=bool(*)(unsigned char* commander,unsigned command) noexcept;
// The opaque pass is over and its targets are still bound. `view` is commander+0xE0.
using OpaqueFn=void(*)(ID3D11DeviceContext* context,const unsigned char* view) noexcept;

constexpr unsigned kMostViewEdges=4;
inline std::atomic<ViewEdgeFn> viewEdges[kMostViewEdges]{};
inline std::atomic<CollectedFn> onCollected{nullptr};
inline std::atomic<SkipFn> onSkip{nullptr};
inline std::atomic<OpaqueFn> onOpaque{nullptr};

// At load only, one thread. False: no room.
inline bool AddViewEdge(ViewEdgeFn fn) noexcept {
    for(auto& slot:viewEdges)if(!slot.load(std::memory_order_relaxed)){slot.store(fn,std::memory_order_release);return true;}
    return false;
}
inline void NoteViewEdge(void* camera,unsigned char* commander,bool begin) noexcept {
    for(auto& slot:viewEdges)if(const auto fn=slot.load(std::memory_order_acquire))fn(camera,commander,begin);
}
inline void NoteCollected(void* camera,unsigned char* commander) noexcept {
    if(const auto fn=onCollected.load(std::memory_order_acquire))fn(camera,commander);
}
inline bool SkipCommand(unsigned char* commander,unsigned command) noexcept {
    const auto fn=onSkip.load(std::memory_order_acquire);
    return fn && fn(commander,command);
}
inline void NoteOpaque(ID3D11DeviceContext* context,const unsigned char* view) noexcept {
    if(const auto fn=onOpaque.load(std::memory_order_acquire))fn(context,view);
}
}  // namespace crew::scenedraw
