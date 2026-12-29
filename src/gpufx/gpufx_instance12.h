#pragma once
#include "gpufx_instance12_logic.h"
#include "gpufx_instance12_forward.h"
#include "dx12_device.h"
#include <memory>

namespace crew::instance12 {
// Only the actual bytecode attached during this launch may bind a program.
// No original code or image data is stored in this source tree.
struct Program {
    Signature vs,ps;
    UINT constants[4]; // VS b0,b2 and PS b0,b2
    UINT textures;     // PS t2+ / s0+
    bool colour;
    bool lighting=false;
    unsigned Samplers() const noexcept {return lighting?forward::filters:textures;}
};
// SND_BRDF_MAP_COMMON Forward_Instancing. Its VS sees b0/b2 and
// two structured buffers. Its PS additionally reads b3 and t5..t10.
inline constexpr Program kForward{{7288,0x4D0AB2EEu},{16396,0xEDEA5C30u},{608,48,608,48},5,true,true};
inline constexpr Program supported[]={
#include "gpufx_instance12_programs.inc"
};
inline const Program* Match(Signature vs,Signature ps) noexcept {
    if(kForward.vs==vs && kForward.ps==ps)return &kForward;
    for(const auto& p:supported)if(p.vs==vs && p.ps==ps)return &p;
    return nullptr;
}
void KeepProgram(ID3D11DeviceChild* object,const void* bytes,SIZE_T length) noexcept;
void KeepLayout(ID3D11InputLayout* object,const D3D11_INPUT_ELEMENT_DESC* input,UINT n) noexcept;

struct Evidence {
    const char* failure=nullptr;
    HRESULT hr=S_OK;
    UINT pass=0,draws=0,peak=0,submitted=0,replayed=0;
    UINT width=0,height=0,slice=0,streams=0,textures=0,packedBytes=0,frozenBytes=0,uploads=0;
    UINT differentMask=0,x=0,y=0;
    UINT64 instances=0,indices=0,bytes=0,different=0,changed=0;
    UINT64 originalZ=0,candidateZ=0;
    bool proof=false,published=false,qualified=false;
    ColourDelta delta{};
    UINT lightBytes=0,cubeFaces=0,shadowSlices=0,alphaChanged=0;
    bool Forward() const noexcept {return pass==forward::stage;}
    unsigned Colours() const noexcept {return pass==1?7u:Forward()?1u:0u;}
    unsigned PixelBytes() const noexcept {return pass==1?40u:Forward()?12u:4u;}
    unsigned First() const noexcept {return Colours()?0u:7u;}
    unsigned Next(unsigned i) const noexcept {return Forward() && !i?7u:i+1;}
    bool Accepts(const Program& p) const noexcept {return bool(Colours())==p.colour && Forward()==p.lighting;}
    bool Full() const noexcept {
        if(failure || !proof || !draws || draws!=submitted || !width || !height || delta.visibilityChanges)return false;
        if(bytes!=UINT64(width)*height*PixelBytes() || alphaChanged)return false;
        if(Forward() && (lightBytes!=230912 || !cubeFaces || !shadowSlices))return false;
        return Colours() ? changed!=0 : originalZ && originalZ==candidateZ;
    }
    bool Exact() const noexcept {return Full() && !different && !differentMask;}
    bool Compatible() const noexcept {
        return Exact() || (Colours() && Full() && (!Forward() || differentMask==1) && delta.Safe(different,differentMask));
    }
};
class Renderer final {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    // Each run must end before another instance upload, a new owner,
    // an unsupported draw, or return to an unaudited renderer.
    bool Begin(ID3D11DeviceContext* dc,unsigned pass,bool proof,Evidence& e) noexcept;
    // Nonzero upload IDs require a fresh snapshot for each producer.
    bool Capture(unsigned origin,UINT count,UINT instances,Evidence& e,UINT upload=0) noexcept;
    // A successful Capture is consumed. In proof mode the original is
    // already visible. Held native draws are replayed on any failure.
    void End(Evidence& e,bool cancel=false) noexcept;
    bool Qualified() const noexcept;
    bool Retire() noexcept; // standalone fixtures after their readback
    bool TryRetire(ID3D11DeviceContext* current) noexcept; // only on the owning render callback
private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace crew::instance12
