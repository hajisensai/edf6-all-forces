#pragma once
#include "gpufx_ui12.h"

namespace crew::ui12::hud {
constexpr UINT limit=384;
enum class Part : UINT { Panel, Icon, Line, Outline, Text };
constexpr bool IsText(Part p) noexcept {return p==Part::Outline || p==Part::Text;}
constexpr bool IsRadar(Part p) noexcept {return p==Part::Icon || p==Part::Line;}
constexpr UINT Family(Part p) noexcept {return IsRadar(p)?1u:IsText(p)?UINT(p)-1u:0u;}
constexpr UINT families=4;
struct BatchEvidence {
    const char* error=nullptr;
    HRESULT hr=S_OK;
    UINT width=0,height=0,pending=0,tiles=0,lists=0,returned=0;
    UINT proofDraws=0,proofCells=0,proofFull=0;
    UINT countedBatches=0,countedInputs=0,countedDraws=0,dirty=0,full=0,uncertain=0;
    UINT captured=0,indirect=0,reference=0,bridge11=0,bridge12=0,compared=0;
    UINT plans=0,streamTiles=0;
    UINT samples=0,pixels=0,changed=0,affected=0,sampleErrors=0,pixelErrors=0;
    UINT family=0,letters=0,copies=0;
    UINT roundedSamples=0,roundedPixels=0,outside=0,alpha=0,peakRGB=0;
    // One RGB code is admissible only inside the verified active footprint.
    // Reject a systematic bias even when it stays within that single code.
    bool Matches() const noexcept {
        return !sampleErrors && !pixelErrors && !outside && !alpha && peakRGB<=1 &&
               roundedSamples<=changed/16 && roundedPixels<=affected/16;
    }
    bool radar=false,proof=false,approved=false,published=false,replayed=false,readOnlyStencil=false,failedInit=false;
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
    bool Capture(ID3D11DeviceContext*,const Pair&,Permit,BatchEvidence&,Part part=Part::Panel,
                 UINT textVertices=0,UINT64 atlasVersion=0) noexcept;
    void Flush(bool publish,BatchEvidence&,bool audit=false) noexcept;
    bool CanRetire(ID3D11DeviceContext*) const noexcept;
    // Permanent retirement only. Poll the host's final use after the DX12 fence.
    bool TryRetire(ID3D11DeviceContext*) noexcept;
    bool Reset() noexcept;
    UINT Pending() const noexcept;
};
} // namespace crew::ui12::hud
