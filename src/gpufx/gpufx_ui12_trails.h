// Verified CPU strip streams. Stock calls still manage their dynamic IA
// uploads and all state. Only their terminal Draw[Indexed] can be replaced.
#pragma once
#include "gpufx_ui12.h"
#include "gpufx_ui12_trails_inputs.h"
#include "gpufx_lit12.h"
#include "gpufx_lighting12_shadow.h"
#include "gpufx_ui12_trails_upload.h"
#include "gpufx_retire12.h"
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace crew::ui12 {
// The billboard producer writes colour before the particle parameters.
// Shader register order differs from the actual stream order.
struct BillboardVertex {
    float centre[3],colour[4],frame,angle,radius;
};
static_assert(sizeof(BillboardVertex)==40 && offsetof(BillboardVertex,colour)==12 &&
              offsetof(BillboardVertex,frame)==28 && offsetof(BillboardVertex,angle)==32 &&
              offsetof(BillboardVertex,radius)==36);
inline constexpr D3D12_INPUT_ELEMENT_DESC billboardElements[]={
    {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,offsetof(BillboardVertex,centre),D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
    {"PARTICLE_PARAM",0,DXGI_FORMAT_R32G32B32_FLOAT,0,offsetof(BillboardVertex,frame),D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0},
    {"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,offsetof(BillboardVertex,colour),D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0}};
// Independent metadata in the installed renderer. Its records have
// engine format IDs (not DXGI_FORMAT) and use the native stream order.
inline constexpr UINT billboardTable=0x1A9F118;
inline constexpr UINT billboardTableBytes=3*40;
inline bool MatchBillboardLayout(const void* records,std::uintptr_t base) noexcept {
    if(!records || !base)return false;
    constexpr UINT names[]={0x1769638,0x178BB20,0x178BB28};
    constexpr UINT formats[]={4,1,4};
    constexpr UINT offsets[]={0,12,28};
    const auto* p=static_cast<const BYTE*>(records);
    for(UINT i=0;i<3;++i) {
        UINT64 name=0;UINT fields[8]{};
        std::memcpy(&name,p+i*40,sizeof(name));
        std::memcpy(fields,p+i*40+8,sizeof(fields));
        if(name!=base+names[i] || fields[0] || fields[1]!=formats[i] || fields[2]!=offsets[i])return false;
        for(UINT n=3;n<8;++n)if(fields[n])return false;
    }
    return true;
}
struct Trail {
    const void* vertices=nullptr;
    const UINT16* indices=nullptr;
    UINT count=0,stride=0,elements=0;
    TrailLighting lighting=TrailLighting::None;
    lighting12::ShadowAccess shadowAccess=nullptr;
    bool Lit() const noexcept {return lighting!=TrailLighting::None;}
    bool Indexed() const noexcept {return indices!=nullptr;}
    bool Particle() const noexcept {return stride==40;}
    UINT Size() const noexcept {return count*stride+elements*2;}
    bool Valid() const noexcept;
};
struct TrailEvidence {
    const char* failure=nullptr;
    HRESULT hr=S_OK;
    UINT width=0,height=0,texture=0,mips=0,depth=0,src=0,dst=0,variant=0;
    UINT changed=0,drawn=0,different=0,pixels=0,checks=0,unpacked=0,decodeDispatches=0;
    UINT pageDraws=0,uploadOffset=0,uploadBytes=0,copies11=0,packedBytes=0;
    UINT lightMask=0,shadowCopies=0;
    bool borrowedShadow=false,bypassed=false;
    UINT missing=0,extra=0,alpha=0,nonfinite=0,leaks=0,noticeable=0,cluster=0,power=0,overflow=0;
    float peakAbs=0,peakRel=0,peakDisplay=0;
    bool cached=false,proof=false,submitted=false,packed=false,direct=false,consumed=false,published=false,waiting=false;
    const char* Reject() const noexcept {
        if(!proof || !submitted || !consumed || checks!=1 || !width || !height ||
           !pixels || pixels!=UINT64(width)*height || changed>pixels || drawn>pixels || different>pixels)
            return "incomplete-coverage";
        if(missing || extra || changed!=drawn || different>changed)return "write-mask";
        if(nonfinite || overflow || !std::isfinite(peakAbs) || !std::isfinite(peakRel) ||
           !std::isfinite(peakDisplay))return "invalid-HDR";
        if(alpha)return "alpha";
        if(leaks)return "dark-leak";
        // Use the actual blended footprint, not the mostly untouched screen.
        if(peakAbs<0 || peakAbs>.25f || peakRel<0 || peakRel>.025f ||
           peakDisplay<0 || peakDisplay>.5f)return "peak";
        if(different>(std::max)(1u,changed/16) || noticeable>(std::max)(1u,changed/400) ||
           noticeable>different || cluster>noticeable || cluster>4)return "area";
        if(double(power)/4096.>.0625+.0004*changed)return "energy";
        return nullptr;
    }
    bool Accepted() const noexcept {return !failure && hr==S_OK && changed && !Reject();}
    bool Exact() const noexcept {return Accepted() && !different;}
    const char* Verdict() const noexcept {
        if(Accepted())return different?"bounded":"exact";
        return !failure && hr==S_OK && !changed && !Reject()?"empty":"rejected";
    }
};
namespace trails {
// A command allocator can hold several closed recordings, but must not be
// reset until the last one has finished. Leave pending geometry in place.
// Limit both bytes and recordings per page to bound allocator high water.
inline constexpr UINT materialSlots=24;
struct UploadPage {
    static constexpr UINT capacity=4096*52+8192*2,limit=16;
    UINT used=0,draws=0;
    bool Fits(UINT size) const noexcept {
        return size && size<=capacity && draws<limit && used<=capacity-size;
    }
    bool Reserve(UINT size,UINT64 last,UINT64 finished,UINT& offset) noexcept {
        if(!size || size>capacity || finished==UINT64_MAX)return false;
        if(last<=finished){used=0;draws=0;}
        if(!Fits(size))return false;
        offset=used;used=(used+size+15u)&~15u;++draws;
        return true;
    }
};
// A sparse strip may touch only a few pixels. Comparing just the totals
// cannot distinguish missed pixels from extra pixels elsewhere. Observe
// the immutable pre-draw colour, the stock result and the private trial
// together, with one vote per pixel. Colour errors are measured in HDR
// and approximate 8-bit sRGB levels after a Reinhard curve.
inline constexpr char compare[]=R"(
Texture2D<float4> prior:register(t0);
Texture2D<float4> stock:register(t1);
Texture2D<float4> trial:register(t2);
RWBuffer<uint> counts:register(u0);
groupshared uint bins[16];
float peak(float3 v) {return max(v.x,max(v.y,v.z));}
float3 display(float3 v) {
 float3 x=abs(v)/(1+abs(v));
 float3 s=x<=.0031308?12.92*x:1.055*pow(abs(x),1./2.4)-.055;
 return sign(v)*(255*s);
}
[numthreads(8,8,1)] void main(uint2 p:SV_DispatchThreadID,uint tid:SV_GroupIndex) {
 if(tid<16)bins[tid]=0;
 GroupMemoryBarrierWithGroupSync();
 uint w,h;stock.GetDimensions(w,h);
 if(all(p<uint2(w,h))) {
  float4 a=prior.Load(int3(p,0)),b=stock.Load(int3(p,0)),c=trial.Load(int3(p,0));
  bool original=any(asuint(a)!=asuint(b));
  bool nativeWrite=any(asuint(a)!=asuint(c));
  bool delta=any(asuint(b)!=asuint(c));
  bool finite=all(isfinite(a))&&all(isfinite(b))&&all(isfinite(c));
  InterlockedAdd(bins[0],1);
  if(original)InterlockedAdd(bins[1],1);
  if(nativeWrite)InterlockedAdd(bins[2],1);
  if(delta)InterlockedAdd(bins[3],1);
  if(original&&!nativeWrite)InterlockedAdd(bins[4],1);
  if(!original&&nativeWrite)InterlockedAdd(bins[5],1);
  if(asuint(b.w)!=asuint(c.w))InterlockedAdd(bins[6],1);
  if(!finite)InterlockedAdd(bins[7],1);
  if(delta&&finite) {
   float3 d=abs(b.xyz-c.xyz);
   float level=peak(abs(display(b.xyz)-display(c.xyz)));
   InterlockedMax(bins[8],asuint(peak(d)));
   InterlockedMax(bins[9],asuint(peak(d/max(abs(b.xyz),1./256))));
   InterlockedMax(bins[10],asuint(level));
   if(level>.125)InterlockedAdd(bins[11],1);
   if(any((b.xyz<=1./1024)&&(c.xyz>b.xyz+1./16384)))InterlockedAdd(bins[12],1);
   InterlockedAdd(bins[13],(uint)ceil(saturate(level*level)*4096));
  }
 }
 GroupMemoryBarrierWithGroupSync();
 if(tid<8 || tid==11 || tid==12)InterlockedAdd(counts[tid],bins[tid]);
 if(tid>=8 && tid<=10)InterlockedMax(counts[tid],bins[tid]);
 if(tid==0) {
  uint old;InterlockedAdd(counts[13],bins[13],old);
  if(old>0xffffffffu-bins[13])InterlockedOr(counts[15],1);
  InterlockedMax(counts[14],bins[11]);
 }
})";
}
class Trails {
    struct State;
    std::unique_ptr<State> state_;
    bool Consume(ID3D11DeviceContext*,const Pair&,const Trail&,bool,TrailEvidence&,Permit,bool) noexcept;
public:
    Trails() noexcept;
    ~Trails() noexcept;
    Trails(const Trails&)=delete;
    Trails& operator=(const Trails&)=delete;
    bool CanRetire(ID3D11DeviceContext*) noexcept;
    bool Reset() noexcept;
    bool Take(ID3D11DeviceContext*,const Pair&,const Trail&,bool allowCommit,TrailEvidence&,Permit permit={}) noexcept;
    // Called only after the source ABI and both ring capacities have been
    // checked. Proof and indirect publication always need the original tail.
    bool BeforeUpload(ID3D11DeviceContext*,const Pair&,const Trail&,TrailEvidence&,Permit) noexcept;
};
}
