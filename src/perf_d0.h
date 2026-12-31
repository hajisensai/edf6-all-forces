// Where the frame's GPU time goes, and what the recording and the steps cost, for the 160 fps plan (ini PerfGpuTime with
// Debug=1; 0, the default, installs nothing: no hook, no query, no thread). Reads only.
//
//   PerfGpuTime=1  measures. 2: the hooks are in but idle, 1 <-> 2 while the game runs is the A/B of what measuring costs.
//
// Lines, every 2 s:
//   PERF GPU        the GPU's busy time a frame and its phases (gpu_mark.h), mean/median/p95 in ms
//   PERF GPU CHECK  the kernel's own figure for the process (D3D12 included), the render thread's flushes and what they
//                   waited for, what the stamps cost
//   PERF D0         the recording's two halves, the render ring's writes by part of the frame, bones, particles
//   PERF RING       the most frequent writers of the render ring from inside the steps and after them; PERF RING NEW once
//                   for each writer, as the chain of return addresses
//   PERF GPU CLASS  once a class: the phase its draws are counted in
#pragma once

namespace crew::perfd0 {
// After perfprobe::Install: it chains the same call sites.
void Install() noexcept;
}  // namespace crew::perfd0
