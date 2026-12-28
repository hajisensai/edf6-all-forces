#pragma once
#include "gpufx_instance12_logic.h"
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
};
inline constexpr Program supported[]={
#include "gpufx_instance12_programs.inc"
};
inline const Program* Match(Signature vs,Signature ps) noexcept {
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
    bool Full() const noexcept {
        if(failure || !proof || !draws || draws!=submitted || !width || !height || delta.visibilityChanges)return false;
        if(bytes!=UINT64(width)*height*(pass==1 ? 40 : 4))return false;
        return pass==1 ? changed!=0 : originalZ && originalZ==candidateZ;
    }
    bool Exact() const noexcept {return Full() && !different && !differentMask;}
    bool Compatible() const noexcept {
        return Exact() || (pass==1 && Full() && delta.Safe(different,differentMask));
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
    bool Retire() noexcept;
private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace crew::instance12
