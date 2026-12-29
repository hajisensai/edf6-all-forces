// 128 frustum cells on each axis. The renderer leaves mask words
// beyond the active light count untouched, even on empty submissions.
#pragma once
#include "gpufx_shared12.h"
#include <memory>
namespace crew::cluster12 {
struct Program {UINT rva,size,hash;};
inline constexpr Program shader{0x1FC9CE0,0x1BB0,0x37DE0B8C};
inline constexpr UINT site=0x112DEA5;
inline constexpr UINT cells=128,maxLights=2048,lightBytes=64,cellBytes=260;
inline constexpr UINT cameraBytes=608,lightingBytes=400,countOffset=308;
inline constexpr UINT planeBytes=cells*cellBytes,outputBytes=3*planeBytes;
inline constexpr UINT inputBytes=cameraBytes+lightingBytes+maxLights*lightBytes+outputBytes;
static_assert(cellBytes==(maxLights/32+1)*4 && outputBytes==99840 && inputBytes==231920);
bool Matches(const void* data,Program code) noexcept;
struct Command {
    const void* code=nullptr;
    ID3D11ComputeShader* cs=nullptr;
    ID3D11Buffer* cb[2]{};  // b0 and b2
    ID3D11ShaderResourceView* lights=nullptr;
    ID3D11UnorderedAccessView* out[3]{};
    UINT x=0,y=0,z=0,count=0;
    UINT64 session=0;
    bool (*allowed)(UINT64) noexcept=nullptr;
    bool Current() const noexcept {return !allowed || allowed(session);}
    constexpr bool Valid() const noexcept {return x==1 && y==cells && z==1 && count<=maxLights;}
};
struct Comparison {
    UINT hostCount=0,nativeCount=0,inputCompared=0,inputDifferent=0,returnedDifferent=0;
    UINT compared=0,different=0,changed[3]{},first=0,reference=0,candidate=0;
    UINT flagErrors=0,maskErrors=0;
    bool Same(UINT count) const noexcept {
        return compared==outputBytes && !different && inputCompared==inputBytes &&
               !inputDifferent && !returnedDifferent && hostCount==count && nativeCount==count &&
               !flagErrors && !maskErrors;
    }
};
struct Stats : Comparison {
    bool executed=false,original=false,committed=false,approved=false,reused=false;
    bool controlExecuted=false,controlOriginal=false;
    Comparison control;
    UINT inputSeedErrors=0;
    UINT copies11=0,copies12=0;
    HRESULT hr=S_OK;
    const char* failure=nullptr;
    bool Exact(UINT count) const noexcept {
        if(!executed || !original || failure || !Same(count))return false;
        if(count)return !controlExecuted && !controlOriginal && (changed[0] || changed[1] || changed[2]);
        return controlExecuted && controlOriginal && !inputSeedErrors && control.Same(0) &&
               control.changed[0]==cells*4 && control.changed[1]==cells*4 && control.changed[2]==cells*4;
    }
};
class Renderer {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool TryRetire(ID3D11DeviceContext* context) noexcept;
    void Reset() noexcept;
    bool Run(ID3D11DeviceContext* context,const Command& cmd,Stats& stats) noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
}
namespace crew {
bool InstallNativeCluster12(bool enabled) noexcept;
void SetNativeCluster12Offline(bool offline) noexcept;
void ResetNativeCluster12() noexcept;
}
