// The parts of a frame the GPU timer tells apart (gpu_timeline.h), and the one-line scope for a pass of our own that no
// native call site bounds. Without the timer (ini PerfGpuTime=0) a scope is one load of a null pointer.
#pragma once
#include <atomic>

namespace crew::gputime {
enum class Phase : unsigned char {
    other,      // command list set-up, buffer writes, whatever is not below
    shadow,     // every draw of a shadow view, its culling included
    animated,   // skinned models (AnimationModel)
    map,        // map models, trees, grass, leaves, voxel buildings
    mesh,       // every other mesh
    effects,    // particles, efs, trails, weather, the translucent passes
    rays,       // the ray pass as the D3D11 queue sees it: packing, fences, the wait for the D3D12 queue
    light,      // the scene's full-screen passes between the draw passes (lights, ambient, air)
    post,       // post effects and their explicit resolves
    ui,         // after the last view's flush, up to Present
    present,    // the Present command: the implicit MSAA resolve and the copy to the window
    gap,        // between a submission and the next one's first work: the GPU has nothing of ours, or waits for its turn
    count
};
constexpr unsigned kPhases=static_cast<unsigned>(Phase::count);
constexpr const char* kPhaseNames[kPhases]={"other","shadow","animated","map","mesh","effects","rays","light","post","ui","present","gap"};

// Render thread only. Switches to `phase`, returns the one before.
using MarkFn=Phase(*)(Phase phase) noexcept;
inline std::atomic<MarkFn> markFn{nullptr};
class Scope {
public:
    explicit Scope(Phase phase) noexcept : fn_(markFn.load(std::memory_order_acquire)) {if(fn_)before_=fn_(phase);}
    ~Scope() {if(fn_)fn_(before_);}
    Scope(const Scope&)=delete;
    Scope& operator=(const Scope&)=delete;
private:
    MarkFn fn_;
    Phase before_=Phase::other;
};
}  // namespace crew::gputime
