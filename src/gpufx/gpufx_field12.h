// Native depth-only terrain. The shader pair is supplied by the game
// at run time, never embedded. CPU constants follow the native row layout.
#pragma once
#include "gpufx_retire12.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <wrl/client.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace crew::field12 {
constexpr UINT kVertexSize=3348,kPixelSize=452,kStride=24;
constexpr UINT kVertexSignature=0x7C5F360F,kPixelSignature=0x99EA4772;
enum class Submission { terrain,queued,barrier };
struct Range {
    std::size_t first=0,end=0,terrain=0,runs=0;
};
constexpr bool PreferDense(bool enabled,bool multi,bool legacy,bool comparing,bool explicitProbe) noexcept {
    // Legacy span reproduction must never change its original placement.
    return enabled && multi && !legacy && (!comparing || explicitProbe);
}
constexpr bool ProbeDraw(bool laterOnly,bool matched,bool native,unsigned ordinal) noexcept {
    return !laterOnly || (matched && native && ordinal>1);
}
// Choose one contiguous depth run without looking past this block.
// Later short blocks keep their original DX11 dispatch. Train only from
// a complete view, never from a prefix ending at a successful handoff.
struct SpanPreference {
    unsigned target=1,deadline=1;
    bool observed=false;
    void Observe(unsigned active,unsigned peak) noexcept {
        observed=true;
        if(active<2 || peak<2){target=deadline=1;return;}
        target=peak-peak/4; // accept at least three quarters of the last peak
        deadline=active;
    }
    bool Accept(unsigned ordinal,unsigned count) const noexcept {
        return ordinal && count && (count>=target || ordinal>=deadline);
    }
};
// The context, camera and viewport rectangle all participate in the
// identity. These hints own no camera or GPU resource and are never
// dereferenced. Eviction simply returns the view to its first batch.
template<class View,class Preference=SpanPreference>
struct SpanHistory {
    struct Entry {View key{};Preference choice{};};
    static constexpr unsigned kHistory=16;
    Entry entries[kHistory]{};
    unsigned next=0;
    Preference* ForView(const View& key) noexcept {
        if(!key.context || !key.camera || !(key.w>0.f && key.h>0.f))return nullptr;
        for(auto& entry:entries)if(entry.key.SameView(key))return &entry.choice;
        auto& fresh=entries[next++%kHistory];
        fresh=Entry{key,{}};
        return &fresh.choice;
    }
};
// Count actual terrain objects, not the span of the list. A native
// queue append never draws until the commander's batch flush. Every
// other direct callback is a hard ordering boundary.
template<class Classify>
Range Select(std::size_t count,Classify classify) noexcept {
    Range best{},span{};
    for(std::size_t i=0;i<count;++i) {
        const auto action=classify(i);
        if(action==Submission::barrier){span=Range{};continue;}
        if(action==Submission::queued)continue;
        if(!span.terrain)span.first=i;
        if(!span.terrain || span.end!=i)++span.runs;
        ++span.terrain;
        span.end=i+1;
        if(span.terrain>best.terrain)best=span;
    }
    return best;
}
inline bool MatchesShader(const void* code,std::size_t bytes,bool vertex) noexcept {
    if(!code || bytes!=(vertex ? kVertexSize : kPixelSize))return false;
    const auto* p=static_cast<const unsigned char*>(code);
    unsigned h=2166136261u;
    for(std::size_t i=0;i<bytes;++i)h=(h^p[i])*16777619u;
    return h==(vertex ? kVertexSignature : kPixelSignature);
}
struct Programs {
    unsigned char vertex[kVertexSize]{},pixel[kPixelSize]{};
    bool Valid() const noexcept {
        return MatchesShader(vertex,sizeof(vertex),true) && MatchesShader(pixel,sizeof(pixel),false);
    }
};
struct Draw {
    Microsoft::WRL::ComPtr<ID3D11Buffer> vb,ib;
    UINT count=0;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    float world[16]{};
    void Transform(const float* rowMajor) noexcept {
        // b1 is the exact transpose that 0x10EE90 uploads to the VS.
        for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row)
            world[col*4+row]=rowMajor[row*4+col];
    }
};
struct Frame {
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> depth;
    Microsoft::WRL::ComPtr<ID3D11Buffer> system;
    D3D11_VIEWPORT viewport{};
    D3D11_RASTERIZER_DESC raster{};
    D3D11_DEPTH_STENCIL_DESC test{};
    std::vector<Draw> draws;
    bool compare=false; // explicit offline or one-shot diagnostic only
    bool additional=false; // never perform another full depth transfer in this view
    bool allowPaired=true; // the fixture also exercises the non-importable D32 fallback
};
struct Stats {
    const char* failure=nullptr;
    HRESULT error=S_OK;
    unsigned issued=0,indices=0,bytes=0,slice=0;
    bool directDepth=false; // a genuine external write to the host DSV only
    bool pairedDepth=false; // DX12 renders to a separate DX11/DX12 depth allocation
    bool reusedCommands=false;
    UINT depthCopies=0;
    UINT64 depthBytes=0;
    UINT64 samples=0;
};
struct Comparison {
    Stats result;
    UINT64 samples11=0;
    UINT changed11=0,changed12=0,different=0,maxUlp=0;
    UINT firstX=0,firstY=0;
    float reference=0,candidate=0;
    bool sameWorld=false;
    bool Exact() const noexcept {
        return !result.failure && sameWorld && samples11 && samples11==result.samples &&
               changed11 && changed12 && !different;
    }
};
// Re-evaluate the selected live geometry on two independent private
// depth views copied from the exact same host subresource.
bool CompareDepth(ID3D11DeviceContext* context,const Programs& code,UINT count,
                  const float* rowMajorWorld,Comparison& comparison) noexcept;
class Renderer final {
public:
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    bool Run(ID3D11DeviceContext* context,const Programs& code,const Frame& frame,Stats& stats) noexcept;
    void Reset() noexcept;
    static void Collect(ID3D11DeviceContext* context) noexcept;
private:
    struct Impl;
    retire12::ThreadOwner<Impl,6> state_{"terrain-depth"};
};
}
