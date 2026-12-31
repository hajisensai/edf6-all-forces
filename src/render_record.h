// The frame's render recording (System::Update's call 0x1198FA4 -> 0x11978D0, rcx the system, edx System+0xCE9, r8b 1):
// one owner of the call site, the features that act right before the render recording and at its projections chained in
// a fixed order
// (render_record.cpp, docs/re/unlimited-fps-re.md §4.3.2). edf::RedirectCall takes a call site only while it still calls
// the stock function, so two modules redirecting it would leave the second out; they register here instead.
#pragma once
#include <cstdint>

namespace crew {
namespace renderrecord {
// Game thread, right before the render recording of every frame (frames with ticks too); runs under nothing: each
// callback keeps its own __try.
using Before=void(*)() noexcept;
// The order they run in (see render_record.cpp): the snapshot's measurement (snapshot_probe.cpp, off by default: the
// poses as the recording's loop left them, before anyone writes them), then the unlimited frame rate (frame_rate_view.cpp: at the first
// projection the samples and, on frames without ticks, the poses; each projection's camera blend), then the guns' shake of that camera (gun_shake.cpp),
// then the gun-punch bench reading it as drawn (gunpunch_bench.cpp, only while it logs), then the first person
// (firstperson.cpp: its session before the recording, its Umbra boxes around the eye this frame draws at the first
// projection).
enum class Slot { kSnapshot,kFrameRate,kViewDistance,kGunShake,kGunPunchBench,kFirstPerson,kCount };
// At load, by each feature that registers: the call site checked and redirected once (later calls: whether it is in).
// False (logged here once): the site is not as read or could not be redirected; nothing registers.
bool Install() noexcept;
// `before` runs in `slot`'s turn from now on (nullptr: no longer). Call after Install returned true.
void Set(Slot slot,Before before) noexcept;
// Game thread, as the recording returns, before the frame's steps (the tick loop) read anything: what a turn wrote for
// the picture alone is put back here. Later slots first (the last written, the first undone).
void SetAfter(Slot slot,Before after) noexcept;
// Game thread, at every projection 0x1197B50 (scope_lens.cpp's hook, shared with the lens view: this frame's viewports
// and the projections of EDF.dll's four other callers of 0x11978D0), in Slot order, before the native projection.
// `first`: the first projection inside the recording this module hooked, once a recording: after the recording's loop
// 0x1197950 made the skeletons' poses and re-placed the models' Umbra boxes (model+0x110), before any draw. A recording
// that never projects leaves no first for a later projection (it is closed when it returns).
using Project=void(*)(void* camera,const int* rect,bool first) noexcept;
// `project` runs in `slot`'s turn at each projection from now on (nullptr: no longer). Call after Install returned true.
void SetProject(Slot slot,Project project) noexcept;
// A split is registered only once both call boundaries and the original
// site have been checked. The native entry still handles all other callers.
using Draw=void*(*)(void* system,std::uint64_t a,std::uint64_t b);
struct Halves {
    Draw front,back;
    bool (*enabled)() noexcept;
    void* (*window)(void* system) noexcept;
    void (*complete)() noexcept;
    const void* (*identity)(const void*) noexcept;
    void (*syncInputs)(void*) noexcept;
    bool (*privateProjection)() noexcept=nullptr; // all projection turns use the same writable camera
};
bool InstallSplit(Halves parts) noexcept;
bool FrontHalf() noexcept;
bool DrawingCopy() noexcept;
}  // namespace renderrecord
}  // namespace crew
