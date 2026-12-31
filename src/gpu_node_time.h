// The GPU time this process had, by engine, from the kernel's scheduler (D3DKMTQueryStatistics, what Task Manager reads).
// It covers what D3D11 timestamps cannot: the D3D12 queues' work, and a frame whose stamps include waiting. A total since
// the process began, so two readings and the frames between them give ms a frame.
#pragma once
#include <Windows.h>
#include <cstdint>
struct ID3D11Device;

namespace crew::gputime {
class NodeTime {
public:
    static constexpr unsigned kNodes=16;
    struct Reading {
        std::uint64_t running[kNodes]{};   // 100 ns
        unsigned nodes=0;
        unsigned mhz=0,maxMhz=0;           // engine 0's clock now and at most; 0: the driver does not say
        bool ok=false;
    };
    ~NodeTime();
    Reading Read(ID3D11Device* device) noexcept;
private:
    bool Open(ID3D11Device* device) noexcept;
    ID3D11Device* device_=nullptr;   // compared only
    LUID luid_{};
    unsigned adapter_=0;
};
}  // namespace crew::gputime
