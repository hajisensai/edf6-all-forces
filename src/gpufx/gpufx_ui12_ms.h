// One verified four-vertex colour composition, before the engine's
// multisample UI overlays. No ownership is transferred until proof passes.
#pragma once
#include "gpufx_ui12.h"

namespace crew::ui12 {
// Captured at the stock strip producer. A different transform or texture
// mapping must earn its own proof before a translated viewport is allowed.
struct SampleGeometry {
    FullVertex points[4]{};
    float world[16]{};
    bool Rectangle() const noexcept;
};
struct SampleEvidence {
    const char* failure=nullptr;
    HRESULT hr=S_OK;
    UINT width=0,height=0,rows=0,tiles=0,issued=0,returned=0,packed=0,comparisons=0;
    UINT lists=0,imports=0,exceptions=0,maximum=0,overflow=0;
    UINT sourceWidth=0,sourceHeight=0,proofStorage=0,validated=0,mixed=0;
    UINT64 proofBytes=0;
    UINT64 transferBytes=0,sourceBytes=0;
    bool batch=false,directSource=false;
    UINT samples=0,pixels=0,changed=0,different=0,resolvedDifferent=0;
    bool proof=false,known=false,consumed=false,committed=false,reused=false;
    bool Exact() const noexcept {
        return proof && consumed && !failure && hr==S_OK && changed && !different &&
               !resolvedDifferent && width && height && pixels==width*height && samples==8*pixels &&
               issued==tiles && returned==tiles && lists==(batch?1u:tiles) && imports==lists &&
               !overflow && exceptions<=maximum && proofStorage<=2 && comparisons==(proofStorage?3u:2u) &&
               proofBytes==UINT64(pixels)*(proofStorage==2?72u:40u) &&
               validated==(proofStorage?samples:0u) && mixed<=validated && (mixed!=0)==(proofStorage==2);
    }
};
class SampleCompositor {
    struct State;
    std::unique_ptr<State> state_;
public:
    SampleCompositor() noexcept;
    ~SampleCompositor() noexcept;
    SampleCompositor(const SampleCompositor&)=delete;
    SampleCompositor& operator=(const SampleCompositor&)=delete;
    bool CanRetire(ID3D11DeviceContext*) const noexcept;
    // Permanent retirement only. Poll the host's final use after the DX12 fence.
    bool TryRetire(ID3D11DeviceContext*) noexcept;
    bool Reset() noexcept;
    // The owner verifies both shader byte strings and the layout producer.
    // A false return leaves the complete, opaque stock Draw with the caller.
    bool Take(ID3D11DeviceContext* context,const Pair& code,const SampleGeometry& geometry,
              bool allowCommit,SampleEvidence& e,Permit permit={},bool batch=false) noexcept;
};
} // namespace crew::ui12
