#pragma once
#include "gpufx_ui12.h"

namespace crew::ui12::hud {
constexpr UINT limit=384;
struct BatchEvidence {
    const char* error=nullptr;
    HRESULT hr=S_OK;
    UINT width=0,height=0,pending=0,tiles=0,lists=0,returned=0;
    UINT captured=0,native=0,reference=0,bridge11=0,bridge12=0,compared=0;
    UINT samples=0,pixels=0,changed=0,affected=0,sampleErrors=0,pixelErrors=0;
    bool proof=false,approved=false,published=false,replayed=false,readOnlyStencil=false,failedInit=false;
};
class Collector {
    struct State;
    std::unique_ptr<State> state_;
public:
    Collector() noexcept;
    ~Collector() noexcept;
    Collector(const Collector&)=delete;
    Collector& operator=(const Collector&)=delete;
    // False means this draw was not retained. Its caller must flush any
    // earlier draws before executing the stock draw or any other consumer.
    bool Capture(ID3D11DeviceContext*,const Pair&,Permit,BatchEvidence&) noexcept;
    void Flush(bool publish,BatchEvidence&) noexcept;
    bool CanRetire(ID3D11DeviceContext*) const noexcept;
    // Permanent retirement only. Poll the host's final use after the DX12 fence.
    bool TryRetire(ID3D11DeviceContext*) noexcept;
    bool Reset() noexcept;
    UINT Pending() const noexcept;
};
} // namespace crew::ui12::hud
