// Native D32 rendering for opaque rigid and skinned model subsets.
// The game still selects the LOD, material, pose and exact draw order.
// No shader bytecode, meshes or game-owned CPU pointers are embedded.
#pragma once
#include "gpufx_retire12.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <cstdint>
#include <memory>

namespace crew::mesh12 {
enum class Kind : unsigned { rigid,skin1,skin2,skin3,skin4,count };
constexpr unsigned kKinds=unsigned(Kind::count);
constexpr unsigned kPaletteBytes=3072*16; // Full dynamic CB1 range addressed by the four skinning techniques.
constexpr UINT kAlignment=256;
constexpr std::uint64_t kPageBytes=4096ull*D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
constexpr bool PageFits(std::uint64_t bytes) noexcept {return bytes && bytes<=kPageBytes;}
constexpr UINT PaletteSpan(UINT size) noexcept {
    return !size || size>kPaletteBytes || (size&15u) ? 0u : (size+kAlignment-1)&~(kAlignment-1);
}
// Full temporary proof surfaces, plus the largest staging stripe:
// four RT0 copies or two eight-byte targets. Native frames have none.
constexpr std::uint64_t ColourProofBytes(UINT width,UINT height,bool checkpoint) noexcept {
    return std::uint64_t(width)*height*(checkpoint ? 64u : 60u)+
           std::uint64_t(width)*(height<512u ? height : 512u)*16;
}
constexpr bool ColourProofFits(UINT width,UINT height,bool checkpoint,bool known,std::uint64_t available) noexcept {
    return known && width && height && width<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
           height<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION && available>=ColourProofBytes(width,height,checkpoint);
}
constexpr unsigned kVertexBytes[kKinds]={3348,3548,3796,3936,4076};
constexpr unsigned kVertexId[kKinds]={0x7C5F360F,0xAC13AF85,0xE73456CD,0xACDC7CBB,0x9E6FAAB5};
constexpr unsigned kPixelBytes=452,kPixelId=0x99EA4772;
inline unsigned Stamp(const void* data,std::size_t length) noexcept {
    auto bytes=static_cast<const unsigned char*>(data);
    unsigned h=2166136261u;
    for(std::size_t i=0;i<length;++i)h=(h^bytes[i])*16777619u;
    return h;
}
inline Kind VertexKind(const void* data,std::size_t length) noexcept {
    if(data)for(unsigned i=0;i<kKinds;++i)
        if(length==kVertexBytes[i] && Stamp(data,length)==kVertexId[i])return Kind(i);
    return Kind::count;
}
inline bool PixelSupported(const void* data,std::size_t length) noexcept {
    return data && length==kPixelBytes && Stamp(data,length)==kPixelId;
}
struct Element {
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    UINT offset=0;
    UINT bytes=0;
};
struct Layout {
    Element position,weights,indices,normal,binormal,tangent,uv,uv2;
    bool Valid(Kind kind,UINT stride) const noexcept;
    static Layout Read(const D3D11_INPUT_ELEMENT_DESC* elements,UINT count) noexcept;
};
void TagVertex(ID3D11VertexShader* vs,const void* data,SIZE_T length) noexcept;
void TagPixel(ID3D11PixelShader* ps,const void* data,SIZE_T length) noexcept;
void TagLayout(ID3D11InputLayout* ia,const D3D11_INPUT_ELEMENT_DESC* elements,UINT count) noexcept;
bool FieldLayout(ID3D11InputLayout* ia,UINT stride) noexcept;
bool CutoutBound(ID3D11DeviceContext* dc) noexcept;

// Only verified AnimationModel and terrain submissions can open
// or extend a run. Pure queue appends have no depth writes. A ticket
// is consumed by exactly one LOD and must not leak to nested draws.
enum class DispatchKind { actor,terrain,queue,other };
struct Sequence {
    const void* list=nullptr;
    int stage=-1;
    bool next=false;
    bool Advance(const void* commander,int pass,DispatchKind action) noexcept {
        const bool eligible=commander && (pass==0 || pass==3) && action!=DispatchKind::other;
        const bool continues=eligible && list==commander && stage==pass;
        list=eligible ? commander : nullptr;stage=eligible ? pass : -1;
        next=eligible && action==DispatchKind::actor;
        return continues;
    }
    bool Consume(int pass) noexcept {
        const bool active=next && pass==stage;
        next=false;return active;
    }
};
// Live depth passes may have many disjoint segments. Slots protect GPU
// references, not just allocator memory. Keep the final free slot for a
// known larger segment when processing earlier, optional segments.
struct DepthAdmission {
    static constexpr unsigned slots=4;
    bool admit=false;
    bool reserve=false;
    static constexpr DepthAdmission Select(bool stream,bool ordered,bool scheduled,
                                           bool valid,bool preferred,bool selected) noexcept {
        if(!scheduled)return {true,false};
        if(!ordered || !valid)return {};
        if(preferred)return {true,false};
        return stream ? DepthAdmission{true,!selected} : DepthAdmission{};
    }
    static constexpr bool Available(unsigned free,unsigned keep) noexcept {
        return free>keep;
    }
};
struct Stats {
    const char* failure=nullptr;
    // A previously approved material has a new live identity. It may
    // only return through a fresh, complete colour proof.
    const char* rebind=nullptr;
    UINT changedSlot=UINT_MAX,oldWidth=0,oldHeight=0,oldMips=0,newWidth=0,newHeight=0,newMips=0;
    HRESULT error=S_OK;
    UINT draws=0,indices=0,kinds=0,bytes=0,width=0,height=0,slice=0,changed11=0,changed12=0,different=0;
    UINT x=0,y=0,reference=0,candidate=0;
    std::uint64_t savedGeometry=0,savedPalette=0,savedTransfer=0;
    // bytes is the 4-KiB packed payload. tiledBytes also includes the
    // last hardware tile's padding for each independently reused span.
    std::uint64_t tiledBytes=0,tiledPages=0;
    UINT clipped=0,textures=0,pages=0;
    std::uint64_t requiredBytes=0;
    UINT failedFormat=0,failedView=0,failedWidth=0,failedHeight=0,failedMips=0;
    std::uint64_t colourBytes=0,colourChanges=0,colourDifferent=0;
    UINT colourMask=0,colourX=0,colourY=0,colourSlot=0;
    UINT split=0,prefixPixels=0,suffixPixels=0;
    bool checkpoint=false;
    bool painting=false,qualified=false,interrupted=false;
    bool reusedCommands=false;
    bool executed=false,replayed=false,compared=false,copiedDepth=false,reusedDepth=false;
    void PrimaryPixel(UINT before,UINT middle,UINT after) noexcept {
        if(before==after)return;
        ++colourChanges;
        if(!checkpoint)return;
        // Never count the same pixel for both halves. Pixels changed
        // twice have ambiguous final ownership and do not prove either.
        prefixPixels+=middle==after;
        suffixPixels+=middle==before;
    }
    bool BothVisible() const noexcept {
        return checkpoint && split && split<draws && prefixPixels && suffixPixels &&
               std::uint64_t(prefixPixels)+suffixPixels<=colourChanges;
    }
    bool Exact() const noexcept {
        if(failure || !executed || !compared || different)return false;
        return painting ? (colourBytes && colourChanges && !colourDifferent && (!split || BothVisible())) :
                          (changed11 && changed12);
    }
};
class Renderer final {
    struct Approved;
public:
    // Contains binding seals, never a pose, output, draw order, or a
    // command list. An empty certificate cannot authorize a draw.
    class Certificate {
        friend class Renderer;
        // A thread-local planner can release these tokens during DLL
        // teardown. Only the fence-retired renderer owns any COM objects.
        std::weak_ptr<const Approved> packet_;
        std::shared_ptr<const UINT> lease_;
    public:
        explicit operator bool() const noexcept {return lease_ && !packet_.expired();}
    };
    Renderer() noexcept;
    ~Renderer() noexcept;
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;
    // Only one contiguous run of audited native LODs. Begin never
    // waits for a busy allocator. A false Capture leaves this draw to
    // the caller, who must End any earlier run before proceeding.
    bool Begin(ID3D11DeviceContext* dc,bool proof,Stats& stats,bool clip=false,unsigned reserve=0) noexcept;
    // A colour submission requires a previously covered, identical
    // seven-target proof. The live DSV stays on the host device.
    bool BeginColour(ID3D11DeviceContext* dc,bool proof,Stats& stats,UINT split=0) noexcept;
    bool ColourQualified() const noexcept;
    bool SaveColour(Certificate& packet) noexcept;
    bool BeginVerified(ID3D11DeviceContext* dc,const Certificate& packet,Stats& stats) noexcept;
    bool AppendVerified(const Certificate& packet) noexcept;
    // Render-thread only. A false result leaves the in-flight resources
    // owned by their original queue. No CPU fence wait is introduced.
    bool Retire() noexcept;
    static void Collect(ID3D11DeviceContext* context) noexcept;
    void RetireColour(bool release=false) noexcept;
    bool Capture(UINT count,Stats& stats,unsigned origin=0) noexcept;
    // A successful proof Capture was drawn once by D3D11 on the real
    // surface. Native captures are consumed by this queue or reproduced
    // by the frozen D3D11 bindings if the submission is cancelled.
    void End(Stats& stats,bool cancel=false) noexcept;
private:
    bool Start(ID3D11DeviceContext* dc,bool proof,Stats& stats,bool clip,bool colour,unsigned reserve=0,
               const Approved* approved=nullptr) noexcept;
    struct Impl;
    // Z, two independent colour groups and an isolated replacement,
    // plus one bounded generation awaiting its host return fence.
    retire12::ThreadOwner<Impl,8> state_{"mesh"};
};
} // namespace crew::mesh12
