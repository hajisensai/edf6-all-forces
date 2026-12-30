#pragma once
#include "gpufx_instance12_logic.h"
#include "gpufx_extra_instances12_logic.h"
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
    bool lighting=false,debris=false,auxiliary=false,cubeArray=false;
    constexpr unsigned Samplers() const noexcept {return lighting ? textures-1 : textures;}
    constexpr unsigned Materials() const noexcept {return lighting ? textures-2 : textures;}
};
// SND_BRDF_MAP_COMMON Forward_Instancing. Its VS sees b0/b2 and
// two structured buffers. Its PS additionally reads b3 and t5..t10.
inline constexpr Program kForward{{7288,0x4D0AB2EEu},{16396,0xEDEA5C30u},{576,16,608,48},5,true,true,false,false,false};
inline constexpr Program forwardPrograms[]={
#include "gpufx_instance12_forward_programs.inc"
};
inline constexpr Program supported[]={
#include "gpufx_instance12_programs.inc"
};
// The common, item and debris rigid programmes all read the original IA
// quaternion, translation and scale; the VS consumes b0 and no bone SRVs.
// PS material slots start at t0. Forward uses t3/t4 and t5..t8.
inline constexpr Program rigidPrograms[]={
    {{3844,0x30F54C59u},{452,0x99EA4772u},{192,0,0,0},0,false,false,true},
    {{4976,0x256275BEu},{5212,0x0B391C92u},{192,0,336,48},3,true,false,true},
    {{4976,0x256275BEu},{5416,0x942732B2u},{192,0,336,64},3,true,false,true},
    {{4976,0x256275BEu},{5608,0xB2803E22u},{192,0,336,64},2,true,false,true},
    {{5068,0x7773442Bu},{5348,0xAD93128Fu},{192,0,336,48},4,true,false,true},
    {{5252,0x2DBA2F59u},{16416,0xB04CFDD2u},{576,0,608,48},5,true,true,true},
    {{5252,0x2DBA2F59u},{16592,0x312D5645u},{576,0,608,64},5,true,true,true},
    {{4976,0x256275BEu},{5968,0xE76FD372u},{192,0,336,80},3,true,false,true},
    {{4976,0x256275BEu},{5992,0x55EE0B48u},{192,0,336,80},3,true,false,true},
    {{5252,0x2DBA2F59u},{17020,0xAF26A8FFu},{576,0,608,80},5,true,true,true}
};
inline constexpr UINT maxPixelBytes=19252;
static_assert(kForward.ps.bytes<=maxPixelBytes && forward::stage==extra_instances12::forwardStage);
inline const Program* Match(Signature vs,Signature ps,bool debris=false) noexcept {
    if(debris) {
        for(const auto& p:rigidPrograms)if(p.vs==vs && p.ps==ps)return &p;
        return nullptr;
    }
    if(kForward.vs==vs && kForward.ps==ps)return &kForward;
    for(const auto& p:forwardPrograms)if(p.vs==vs && p.ps==ps)return &p;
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
    UINT64 originalZ=0,candidateZ=0,unusedPoseBytes=0;
    bool proof=false,published=false,qualified=false;
    ColourDelta delta{};
    UINT lightBytes=0,cubeFaces=0,shadowSlices=0,alphaChanged=0,vsId=0,psId=0;
    bool debris=false;
    // The first proof and the D32 attachment always use private storage.
    // A direct run becomes irreversible when the native list is submitted.
    bool direct=false,aliasReady=false;
    UINT seedCopies=0,returnCopies=0,samplerSets=0,samplerWrites=0;
    bool MayReplay() const noexcept {return !proof && !published && !(direct && submitted);}
    unsigned rigidTargets=7;
    bool Forward() const noexcept {return pass==forward::stage;}
    unsigned Colours() const noexcept {return pass==1?(debris?rigidTargets:7u):Forward()?1u:0u;}
    unsigned PixelBytes() const noexcept {return pass==1?(Colours()==5?32u:40u):Forward()?12u:4u;}
    unsigned First() const noexcept {return Colours()?0u:7u;}
    unsigned Next(unsigned i) const noexcept {return i+1==Colours()?7u:i+1;}
    bool Accepts(const Program& p) const noexcept {return debris==p.debris && bool(Colours())==p.colour && Forward()==p.lighting;}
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
    bool Begin(ID3D11DeviceContext* dc,unsigned pass,bool proof,Evidence& e,bool debris=false) noexcept;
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
