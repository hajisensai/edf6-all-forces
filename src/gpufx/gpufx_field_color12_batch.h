#pragma once
#include "gpufx_field_color12_native.h"

namespace crew::fieldcolor {
constexpr UINT kMaxMeshes=8;

struct BatchStats {
    Stats gpu{};
    const char* reason=nullptr;
    UINT expected=0,recorded=0,held=0,replayed=0,programs=0,adapter=0,device=0,width=0,height=0;
    bool proof=false,approved=false,submitted=false,complete=false,cancelled=false;
};

// One complete field mesh loop, on the immediate render thread. The
// caller retains its normal draw when Take returns false. A held draw
// is either submitted once through DX12 or replayed before returning.
class Batch final {
    struct Impl;
    retire12::ThreadOwner<Impl,4> state_{"terrain-batch"};
public:
    Batch() noexcept;
    ~Batch() noexcept;
    Batch(const Batch&)=delete;
    Batch& operator=(const Batch&)=delete;
    bool Open(ID3D11DeviceContext*,const void* owner,UINT meshes) noexcept;
    bool Take(ID3D11DeviceContext*,UINT count) noexcept;
    void Finish(bool abort=false) noexcept;
    void CancelSession() noexcept;
    bool Active() const noexcept;
    bool Approved() const noexcept;
    bool Stopped() const noexcept;
    bool Retire() noexcept;
    static void Collect(ID3D11DeviceContext* context) noexcept;
    const BatchStats& Report() const noexcept;
};

bool InstallBatch(bool release=false) noexcept;
void RequestReset() noexcept;
void CancelSession() noexcept;
void BeginView() noexcept;
bool TakeDraw(ID3D11DeviceContext* dc,UINT indices,const unsigned char* owner) noexcept;
}
