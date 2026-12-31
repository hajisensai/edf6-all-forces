#pragma once
#include <cstddef>
#include <cstdint>
#include "methods.h"

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace crew::d3dcalls {
enum class Mode : int { off=0, count=1, time=2 };
struct Options {
    Mode mode=Mode::off;
    const unsigned char* wrappersBegin=nullptr;
    const unsigned char* wrappersEnd=nullptr;
};
enum class AttachResult : int { ok, off, nullArgument, badOptions, alreadyAttached, otherPointer, noCodePage, noMemory };

// Both objects must be idle during installation. The caller retains ownership.
AttachResult Attach(ID3D11Device* device, ID3D11DeviceContext* context, const Options& options) noexcept;
bool FramePresented() noexcept;

// thread is the table number. Threads that never overlap can share one, so counts only ever grow.
struct Sample {
    unsigned thread,iface,slot;
    const void* site;
    const void* caller;
    std::uint64_t count,samples,ticks,maxTicks;
};
// The return value includes rows beyond capacity, so a reader can size its next snapshot.
std::size_t Snapshot(Sample* out, std::size_t capacity) noexcept;
struct Health {
    int deviceVersion,contextVersion,presentThread;
    std::uint64_t frames,vptrLost,lostThreads,lostRows,unresolvedFrames;
};
Health ReadHealth() noexcept;
std::uint64_t LostCalls(unsigned iface, unsigned slot) noexcept;
std::uint64_t EmptyTicks() noexcept;
const char* MethodName(unsigned iface, unsigned slot) noexcept;
// Tests must quiesce all callers and keep both objects alive until detach.
void DetachForTest() noexcept;
}  // namespace crew::d3dcalls
