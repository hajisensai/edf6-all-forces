// Execute the game's original light programs on a native D3D12 list.
// D3D11 supplies the already-bound inputs and receives one verified image.
// Anonymous shared textures stay read/copy-only. The sole UAV is private.
#include "../render_transfer11.h"
#include "gpufx_lighting12.h"
#include "gpufx_retire12.h"
#include <dxgi1_4.h>
#include <cmath>
#include <algorithm>
#include <atomic>
#include <iterator>
#include <cstring>
#include <new>
#include <numeric>

namespace crew::lighting12 {
bool Code::Matches(const void* bytes) const noexcept {
    if(!bytes || !size)return false;
    const auto* p=static_cast<const unsigned char*>(bytes);
    unsigned h=2166136261u;
    for(unsigned i=0;i<size;++i)h=(h^p[i])*16777619u;
    return h==hash;
}

// Proof-only coverage marker. The stock programs overwrite all four
// components. This alternating, finite half pattern includes an invalid
// lighting alpha and cannot be mistaken for an ordinary dark texel.
namespace {
constexpr float marker[4]={-65504.f,65504.f,-65504.f,-65504.f};
constexpr UInt64 markerBits=0xFBFFFBFF7BFFFBFFull;
constexpr double noticeableLevel=0.125;
double Linear(unsigned bits) noexcept {
    // Only finite binary16 values enter this conversion.
    const unsigned exponent=(bits>>10)&31u;
    const auto significand=double((bits&1023u)+(exponent?1024u:0u));
    const auto v=std::ldexp(significand,exponent?int(exponent)-25:-24);
    return bits&0x8000u?-v:v;
}
double Display(double linear) noexcept {
    const auto magnitude=std::abs(linear);
    const double x=magnitude/(1.+magnitude);
    const auto srgb=x<=.0031308?12.92*x:1.055*std::pow(x,1./2.4)-.055;
    return std::copysign(255.*srgb,linear);
}
}

// Scanline runs with 8-connected components. Previous labels live in
// the lower half, current roots in the upper half. Compact only after
// all possible joins on a row, including those across readback bands.
struct Comparison::Impl {
    struct Run {unsigned left,right,label;};
    struct Region {unsigned parent,next,area,noticeable;double power;};
    std::unique_ptr<Run[]> runs;
    std::unique_ptr<Region[]> regions;
    Run *previous=nullptr,*current=nullptr;
    unsigned w=0,h=0,limit=0,y=0,oldCount=0,count=0,scan=0;
    bool valid=true;
    UInt64 changed=0,different=0;
    double linearPower=0,displayPower=0,signedError[3]{};
    Quality q{};
    unsigned Root(unsigned i) noexcept {
        while(regions[i].parent!=i) {
            regions[i].parent=regions[regions[i].parent].parent;
            i=regions[i].parent;
        }
        return i;
    }
    unsigned Join(unsigned fresh,unsigned other) noexcept {
        auto a=Root(fresh),b=Root(other);
        if(a==b)return a;
        if(b>=limit && regions[a].area<regions[b].area)std::swap(a,b);
        auto& to=regions[a];auto& from=regions[b];
        from.parent=a;to.area+=from.area;to.noticeable+=from.noticeable;to.power+=from.power;
        return a;
    }
    void CloseRun(unsigned left,unsigned right,unsigned noticeable,double power) noexcept {
        unsigned label=limit+count;
        regions[label]={label,UINT_MAX,right-left+1,noticeable,power};
        while(scan<oldCount && previous[scan].right+1<left)++scan;
        for(auto i=scan;i<oldCount && previous[i].left<=right+1;++i)label=Join(label,previous[i].label);
        current[count++]={left,right,label};
        const auto& part=regions[label];
        q.largest=(std::max)(q.largest,part.area);
        q.cluster=(std::max)(q.cluster,part.noticeable);
        q.clusterPower=(std::max)(q.clusterPower,part.power);
    }
    void Advance() noexcept {
        unsigned next=0;
        for(unsigned i=0;i<count;++i){
            auto& root=regions[Root(current[i].label)];
            if(root.next==UINT_MAX) {
                root.next=next;
                regions[next]={next,UINT_MAX,root.area,root.noticeable,root.power};
                ++next;
            }
            current[i].label=root.next;
        }
        oldCount=count;count=scan=0;
        std::swap(previous,current);
        ++y;q.checked+=w;
    }
    double Pixel(UInt64 a,UInt64 b) noexcept {
        double strongest=0;
        for(unsigned lane=0;lane<3;++lane) {
            const unsigned x=(a>>(16*lane))&0xffffu,z=(b>>(16*lane))&0xffffu;
            if(x==z)continue;
            const auto reference=Linear(x),candidate=Linear(z);
            const auto absolute=std::abs(candidate-reference);
            const auto relative=absolute/(std::max)(1./256,std::abs(reference));
            const auto delta=Display(candidate)-Display(reference);
            q.peakAbs=(std::max)(q.peakAbs,absolute);q.peakRel=(std::max)(q.peakRel,relative);
            strongest=(std::max)(strongest,std::abs(delta));
            linearPower+=absolute*absolute;displayPower+=delta*delta;signedError[lane]+=delta;
            if(reference<=1./1024 && candidate>reference+1./16384)++q.leaks;
        }
        q.peakDisplay=(std::max)(q.peakDisplay,strongest);
        return strongest;
    }
    void Read(const BYTE* before,const BYTE* original,const BYTE* candidate) noexcept {
        unsigned left=w,noticeable=0;double power=0;
        for(unsigned x=0;x<w;++x) {
            UInt64 a,b,prior;
            std::memcpy(&a,original+x*8,8);std::memcpy(&b,candidate+x*8,8);
            std::memcpy(&prior,before+x*8,8);
            changed+=a!=prior;
            q.missing+=b==markerBits;
            q.alpha+=(a>>48)!=(b>>48);
            bool finite=true;
            for(unsigned shift=0;shift<64;shift+=16)
                if(((a>>shift)&0x7c00)==0x7c00 || ((b>>shift)&0x7c00)==0x7c00)finite=false;
            q.nonfinite+=!finite;
            if(a!=b){
                const auto delta=a^b;
                for(unsigned shift=0;shift<64;shift+=8)different+=((delta>>shift)&0xffu)!=0;
            }
            if(finite && ((a^b)&0x0000ffffffffffffull)) {
                const auto level=Pixel(a,b);
                // Opposite signed zeros are reported as different bytes,
                // but do not contribute to a region of changed radiance.
                if(level>0){
                    if(left==w)left=x;
                    ++q.pixels;power+=level*level;
                    if(level>noticeableLevel){++noticeable;++q.noticeable;}
                    continue;
                }
            }
            if(left<w){CloseRun(left,x-1,noticeable,power);left=w;noticeable=0;power=0;}
        }
        if(left<w)CloseRun(left,w-1,noticeable,power);
        Advance();
    }
};

Comparison::Comparison() noexcept=default;
Comparison::~Comparison() noexcept=default;
bool Comparison::Begin(unsigned width,unsigned height) noexcept {
    state_.reset();
    if(!width || width>16384 || !height || height>16384)return false;
    std::unique_ptr<Impl> p(new(std::nothrow) Impl);
    if(!p)return false;
    p->w=width;p->h=height;
    p->limit=(width+1)/2;
    p->runs.reset(new(std::nothrow) Impl::Run[p->limit*2]);
    p->regions.reset(new(std::nothrow) Impl::Region[p->limit*2]);
    if(!p->runs || !p->regions)return false;
    p->previous=p->runs.get();p->current=p->previous+p->limit;
    state_=std::move(p);
    return true;
}
bool Comparison::Row(unsigned y,const void* before,const void* reference,const void* candidate) noexcept {
    if(!state_)return false;
    auto& p=*state_;
    if(!p.valid || y!=p.y || y>=p.h || !before || !reference || !candidate){
        p.valid=false;return false;
    }
    p.Read(static_cast<const BYTE*>(before),static_cast<const BYTE*>(reference),static_cast<const BYTE*>(candidate));
    return true;
}
bool Comparison::Finish(Stats& s) const noexcept {
    s.verdict=Verdict::rejected;
    const auto refuse=[&](const char* reason){
        s.failure=reason;s.hr=E_FAIL;return false;
    };
    if(!state_)return refuse("no-comparison");
    const auto& p=*state_;auto& q=s.quality;
    q=p.q;s.changed=p.changed;s.different=p.different;s.compared=q.checked*8;
    const auto n=UInt64(s.w)*s.h;
    if(!p.valid || !s.original || !s.issued || s.w!=p.w || s.h!=p.h || p.y!=p.h ||
       !n || q.checked!=n || s.failure || s.hr!=S_OK)return refuse("incomplete");
    const double total=double(n);
    q.rms=std::sqrt(p.linearPower/(3*total));q.displayRms=std::sqrt(p.displayPower/(3*total));
    for(const double sum:p.signedError)q.bias=(std::max)(q.bias,std::abs(sum)/total);
    if(q.missing)return refuse("missing-output");
    if(q.nonfinite)return refuse("nonfinite");
    if(q.alpha)return refuse("alpha");
    if(!s.changed)return refuse("unchanged");
    if(!s.different){s.verdict=Verdict::exact;return true;}
    // Reject isolated visible outliers before looking at averages. Allow
    // sparse, sub-code-value colour noise, with a separate dark-region
    // leak check and no special treatment for any particular GPU.
    if(q.leaks)return refuse("dark-leak");
    if(q.peakAbs>.25 || q.peakRel>.025 || q.peakDisplay>2.)return refuse("peak");
    if(q.pixels>(std::max)(UInt64(1),n/400) ||
       q.noticeable>(std::max)(UInt64(1),n/4000))return refuse("fraction");
    if(q.largest>128 || q.cluster>16 || q.clusterPower>4.)return refuse("connected");
    if(q.rms>.001 || q.displayRms>.02)return refuse("rms");
    if(q.bias>.0002+2./total)return refuse("colour-bias");
    s.verdict=Verdict::bounded;
    return true;
}

bool Plan::AddConstant(unsigned index,unsigned length,unsigned first,unsigned visible,unsigned wanted) noexcept {
    if(index>=3 || cb[index].bytes || !length || length%16 || first%16 || !wanted || wanted>4096 ||
       first>=length/16 || length/16-first<wanted || visible<wanted || visible>4096)return false;
    const unsigned at=(used+255u)&~255u;
    if(at>=maxBytes || wanted*16>maxBytes-at)return false;
    const auto bytes=(wanted*16+255u)&~255u;
    // Use a private copy starting at the selected D3D11.1 range.
    cb[index]={first*16,wanted*16,at,bytes};
    used=at+bytes;
    return true;
}
bool Plan::AddStructured(unsigned index,unsigned length,unsigned first,unsigned count,unsigned stride) noexcept {
    if(index>=5 || srv[index].bytes || strides[index]!=stride || !count || !length || length%stride ||
       first>=length/stride || count>length/stride-first)return false;
    const unsigned multiple=std::lcm(stride,16u);
    const unsigned at=((used+multiple-1)/multiple)*multiple;
    if(at>=maxBytes || count>(maxBytes-at)/stride)return false;
    srv[index]={first*stride,count*stride,at,stride};
    used=at+count*stride;
    return true;
}

namespace {
using Microsoft::WRL::ComPtr;
constexpr auto hdr=DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr auto twoD=D3D11_SRV_DIMENSION_TEXTURE2D;
constexpr auto array2D=D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
constexpr auto cubeArray=D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
constexpr auto common=D3D12_RESOURCE_STATE_COMMON;
constexpr auto read=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto dest=D3D12_RESOURCE_STATE_COPY_DEST;
constexpr auto src=D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr auto uav=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr unsigned stripe=64;
constexpr unsigned slots[]={0,1,2,3,4,5,6,8,9,15};
constexpr unsigned cbRows[]={38,25,4};
constexpr unsigned numDescriptors=20;
constexpr unsigned uavSlot=16,cbStart=17;
constexpr UInt64 reserve=128ull<<20;
bool Fail(Stats& s,const char* reason,HRESULT hr=E_INVALIDARG) noexcept {
    s.failure=reason;s.hr=hr;return false;
}
#define LIGHT_HR(call,why) do {const HRESULT _hr=(call);if(FAILED(_hr))return Fail(s,why,_hr);} while(0)


UInt64 Token(ID3D11DeviceChild* item) noexcept {
    static constexpr GUID tag={0xf70159d2,0xe6e7,0x4a4f,{0xb1,0xa6,0x2f,0x06,0xd6,0xb3,0x8e,0x44}};
    static std::atomic<UInt64> cursor{1};
    UInt64 id=0;UINT bytes=sizeof(id);
    if(SUCCEEDED(item->GetPrivateData(tag,&bytes,&id)))return bytes==sizeof(id)?id:0;
    id=cursor.fetch_add(1,std::memory_order_relaxed);
    return SUCCEEDED(item->SetPrivateData(tag,sizeof(id),&id))?id:0;
}
struct Key {
    UInt64 target=0,shader=0,texture[16]{},buffers[5]{},constant[3]{},sampler[2]{};
    unsigned mask=0;
    Program kind{};
    bool operator==(const Key& k)const noexcept {
        return target==k.target && shader==k.shader && mask==k.mask && kind==k.kind &&
            !std::memcmp(texture,k.texture,sizeof texture) && !std::memcmp(buffers,k.buffers,sizeof buffers) &&
            !std::memcmp(constant,k.constant,sizeof constant) && !std::memcmp(sampler,k.sampler,sizeof sampler);
    }
};
struct Approval {
    Key key{};
    Verdict verdict=Verdict::none;
};
struct Image {
    ComPtr<ID3D11Texture2D> texture;
    D3D11_TEXTURE2D_DESC shape{};
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
};
bool Colour(DXGI_FORMAT f) noexcept {
    switch(f) {
    case DXGI_FORMAT_R11G11B10_FLOAT:case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:case DXGI_FORMAT_R16G16B16A16_UNORM:case DXGI_FORMAT_R16G16B16A16_SNORM:
    case DXGI_FORMAT_R16G16_FLOAT:case DXGI_FORMAT_R16G16_UNORM:case DXGI_FORMAT_R16G16_SNORM:
    case DXGI_FORMAT_R32_FLOAT:case DXGI_FORMAT_R32G32_FLOAT:case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_R16_UNORM:case DXGI_FORMAT_R16_SNORM:case DXGI_FORMAT_R8_UNORM:case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM:case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM:case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:case DXGI_FORMAT_BC1_UNORM:
    case DXGI_FORMAT_BC1_UNORM_SRGB:case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:case DXGI_FORMAT_BC4_UNORM:
    case DXGI_FORMAT_BC5_UNORM:case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:
    case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:return true;
    default:return false;
    }
}
D3D12_RESOURCE_DESC Description(unsigned width,unsigned height,DXGI_FORMAT format,
                               UINT array=1,UINT mips=1) noexcept {
    D3D12_RESOURCE_DESC d{};
    d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Format=format;
    d.Width=width;d.Height=height;d.DepthOrArraySize=static_cast<UINT16>(array);
    d.MipLevels=static_cast<UINT16>(mips);d.SampleDesc.Count=1;
    d.Flags=D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    return d;
}
bool Shape(const D3D12_RESOURCE_DESC& a,const D3D12_RESOURCE_DESC& b) noexcept {
    return a.Dimension==b.Dimension && a.Width==b.Width && a.Height==b.Height &&
           a.DepthOrArraySize==b.DepthOrArraySize && a.MipLevels==b.MipLevels &&
           a.SampleDesc.Count==1 && !a.SampleDesc.Quality && a.Format==b.Format;
}
struct Bound {
    Key key{};
    Plan plan{};
    ComPtr<ID3D11Texture2D> target;
    Image images[16];
    ComPtr<ID3D11Buffer> constants11[3],lights[5];
    D3D12_SAMPLER_DESC samplers[2]{};
    bool Texture(ID3D11DeviceContext4* dc,unsigned slot,const Command& cmd,Stats& s) noexcept {
        s.slot=int(slot);s.format=s.type=0;
        auto& item=images[slot];
        auto& v=item.view;
        v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if(slot==15 && cmd.kind!=Program::shadow)return true;
        ComPtr<ID3D11ShaderResourceView> input;
        dc->CSGetShaderResources(slot,1,&input);
        if(!input) {
            if(slot<7)return Fail(s,"missing gbuffer");
            // The original compute program reads zero from an unbound
            // optional slot. Mirror that with an explicit null descriptor.
            v.Format=hdr;
            if(slot==8) {v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;v.TextureCubeArray={0,1,0,1,0};}
            else if(slot==15) {v.Format=DXGI_FORMAT_R32_FLOAT;v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                               v.Texture2DArray={0,1,0,1,0,0};}
            else {v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;v.Texture2D={0,1,0,0};}
            return true;
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC d{};input->GetDesc(&d);
        s.format=d.Format;s.type=d.ViewDimension;
        if(!Colour(d.Format))return Fail(s,"image format");
        ComPtr<ID3D11Resource> resource;input->GetResource(&resource);
        if(!resource || FAILED(resource.As(&item.texture)) || item.texture.Get()==target.Get())return Fail(s,"image resource");
        auto& shape=item.shape;item.texture->GetDesc(&shape);
        if(!shape.Width || !shape.Height || shape.Width>16384 || shape.Height>16384 ||
           !shape.ArraySize || shape.ArraySize>2048 || !shape.MipLevels || shape.MipLevels>15 ||
           shape.SampleDesc.Count!=1 || shape.SampleDesc.Quality ||
           !(shape.BindFlags&D3D11_BIND_SHADER_RESOURCE) || shape.CPUAccessFlags ||
           (shape.Usage!=D3D11_USAGE_DEFAULT && shape.Usage!=D3D11_USAGE_IMMUTABLE) ||
           (shape.MiscFlags&~(post12::kSharedFlags|D3D11_RESOURCE_MISC_TEXTURECUBE|D3D11_RESOURCE_MISC_GENERATE_MIPS)))
            return Fail(s,"image shape");
        v.Format=d.Format;
        if(slot==8) {
            if((d.ViewDimension!=cubeArray && d.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURECUBE) ||
               shape.Width!=shape.Height || shape.ArraySize%6 || !(shape.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE))
                return Fail(s,"cube");
            const auto first=d.ViewDimension==cubeArray?d.TextureCubeArray.First2DArrayFace:0;
            const auto count=d.ViewDimension==cubeArray?d.TextureCubeArray.NumCubes:1;
            const auto mip=d.ViewDimension==cubeArray?d.TextureCubeArray.MostDetailedMip:d.TextureCube.MostDetailedMip;
            const auto levels=d.ViewDimension==cubeArray?d.TextureCubeArray.MipLevels:d.TextureCube.MipLevels;
            if(first%6 || first>=shape.ArraySize || !count || count>(shape.ArraySize-first)/6 ||
               mip>=shape.MipLevels || !levels || levels>shape.MipLevels-mip)return Fail(s,"cube range");
            v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
            v.TextureCubeArray={mip,levels,first,count,0};
            s.cube=d.Format;
        } else if(slot==15) {
            if(d.ViewDimension!=array2D)return Fail(s,"shadow type");
            const auto& a=d.Texture2DArray;
            if(a.FirstArraySlice>=shape.ArraySize || !a.ArraySize || a.ArraySize>shape.ArraySize-a.FirstArraySlice ||
               a.MostDetailedMip>=shape.MipLevels || !a.MipLevels || a.MipLevels>shape.MipLevels-a.MostDetailedMip)
                return Fail(s,"shadow range");
            v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            v.Texture2DArray={a.MostDetailedMip,a.MipLevels,a.FirstArraySlice,a.ArraySize,0,0};
            s.shadows=d.Format;
        } else {
            if(d.ViewDimension!=twoD || shape.ArraySize!=1 || d.Texture2D.MostDetailedMip ||
               !d.Texture2D.MipLevels || d.Texture2D.MipLevels>shape.MipLevels)return Fail(s,"surface type");
            if(slot<7 && (shape.Width!=s.w || shape.Height!=s.h))return Fail(s,"gbuffer extent");
            v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;v.Texture2D={0,d.Texture2D.MipLevels,0,0};
            if(slot==9)s.ambient=d.Format;
        }
        s.texMask|=1u<<slot;
        key.texture[slot]=Token(input.Get());
        return key.texture[slot] || Fail(s,"image identity");
    }
    bool Capture(ID3D11DeviceContext4* dc,const Command& c,Stats& s) noexcept {
        if(!dc || !c.target || !c.shader || unsigned(c.kind)>=3 || !programs[unsigned(c.kind)].Matches(c.program))
            return Fail(s,"lighting program");
        if(dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return Fail(s,"context type");
        ComPtr<ID3D11Predicate> predicate;
        BOOL expected=FALSE;dc->GetPredication(&predicate,&expected);
        if(predicate)return Fail(s,"predicated");
        ComPtr<ID3D11ComputeShader> actual;
        ComPtr<ID3D11UnorderedAccessView> out;
        dc->CSGetShader(&actual,nullptr,nullptr);dc->CSGetUnorderedAccessViews(0,1,&out);
        if(actual.Get()!=c.shader || out.Get()!=c.target)return Fail(s,"bindings");
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};out->GetDesc(&u);
        s.format=u.Format;s.type=u.ViewDimension;
        if(u.ViewDimension!=D3D11_UAV_DIMENSION_TEXTURE2D || u.Format!=hdr || u.Texture2D.MipSlice)
            return Fail(s,"output format");
        ComPtr<ID3D11Resource> r;out->GetResource(&r);
        if(!r || FAILED(r.As(&target)))return Fail(s,"output object");
        D3D11_TEXTURE2D_DESC t{};target->GetDesc(&t);
        s.w=t.Width;s.h=t.Height;
        if(!c.Covers(s.w,s.h) || t.ArraySize!=1 || t.MipLevels!=1 || t.Format!=hdr || t.SampleDesc.Count!=1 ||
           t.SampleDesc.Quality || t.Usage!=D3D11_USAGE_DEFAULT || t.CPUAccessFlags || !(t.BindFlags&D3D11_BIND_UNORDERED_ACCESS))
            return Fail(s,"output shape");
        key.target=Token(c.target);key.shader=Token(c.shader);key.kind=c.kind;
        if(!key.target || !key.shader)return Fail(s,"output identity");
        for(const auto slot:slots)if(!Texture(dc,slot,c,s))return false;
        for(unsigned i=0;i<3;++i) {
            s.slot=int(constants[i]);
            UINT first=0,visible=0;
            dc->CSGetConstantBuffers1(constants[i],1,&constants11[i],&first,&visible);
            if(!constants11[i]) {
                if(i==2)continue;
                return Fail(s,"absent constants");
            }
            auto& cb=constants11[i];
            key.constant[i]=Token(cb.Get());
            D3D11_BUFFER_DESC desc{};cb->GetDesc(&desc);s.stride=desc.ByteWidth;
            const unsigned wanted=!i && c.kind==Program::alternate?37:cbRows[i];
            if(!key.constant[i] || !(desc.BindFlags&D3D11_BIND_CONSTANT_BUFFER) ||
               !plan.AddConstant(i,desc.ByteWidth,first,visible,wanted))return Fail(s,"constant range");
            s.cbMask|=1u<<constants[i];
        }
        for(unsigned i=0;i<5;++i) {
            s.slot=int(i+10);
            ComPtr<ID3D11ShaderResourceView> input;
            dc->CSGetShaderResources(i+10,1,&input);
            if(!input)continue;
            key.buffers[i]=Token(input.Get());
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};input->GetDesc(&d);
            s.format=d.Format;s.type=d.ViewDimension;
            // 0x113F520 requests BUFFEREX, UNKNOWN, Flags=0 for the
            // structured SRVs. Some drivers report them back as BUFFER.
            const bool extended=d.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX;
            if(!key.buffers[i] || d.Format!=DXGI_FORMAT_UNKNOWN ||
               (extended?d.BufferEx.Flags!=0:d.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER))
                return Fail(s,"light binding");
            const UINT first=extended?d.BufferEx.FirstElement:d.Buffer.FirstElement;
            const UINT count=extended?d.BufferEx.NumElements:d.Buffer.NumElements;
            ComPtr<ID3D11Resource> data;input->GetResource(&data);
            if(!data || FAILED(data.As(&lights[i])))return Fail(s,"light resource");
            D3D11_BUFFER_DESC desc{};lights[i]->GetDesc(&desc);s.stride=desc.StructureByteStride;
            if(!(desc.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) ||
               !plan.AddStructured(i,desc.ByteWidth,first,count,desc.StructureByteStride))
                return Fail(s,"light range");
            s.bufMask|=1u<<(10+i);
        }
        for(unsigned i=0;i<2;++i) {
            s.slot=int(i+10);
            ComPtr<ID3D11SamplerState> sampler;dc->CSGetSamplers(10+i,1,&sampler);
            if(!sampler || !(key.sampler[i]=Token(sampler.Get())))return Fail(s,"absent sampler");
            D3D11_SAMPLER_DESC old{};sampler->GetDesc(&old);
            auto& d=samplers[i];
            d.Filter=static_cast<D3D12_FILTER>(old.Filter);
            d.AddressU=static_cast<D3D12_TEXTURE_ADDRESS_MODE>(old.AddressU);
            d.AddressV=static_cast<D3D12_TEXTURE_ADDRESS_MODE>(old.AddressV);
            d.AddressW=static_cast<D3D12_TEXTURE_ADDRESS_MODE>(old.AddressW);
            d.MipLODBias=old.MipLODBias;d.MaxAnisotropy=(std::max)(1u,old.MaxAnisotropy);
            d.ComparisonFunc=static_cast<D3D12_COMPARISON_FUNC>(old.ComparisonFunc);
            std::memcpy(d.BorderColor,old.BorderColor,sizeof d.BorderColor);
            d.MinLOD=old.MinLOD;d.MaxLOD=old.MaxLOD;
        }
        s.packedBytes=plan.used;s.tiles=plan.Tiles();s.slot=-1;s.stride=s.type=s.format=0;
        return true;
    }
};

struct Isolation {
    ID3D11DeviceContext4* dc;
    ComPtr<ID3DDeviceContextState> previous;
    Isolation(ID3D11DeviceContext4* ctx,ID3DDeviceContextState* blank) noexcept:dc(ctx) {
        dc->SwapDeviceContextState(blank,&previous);dc->ClearState();
    }
    ~Isolation() noexcept {dc->ClearState();dc->SwapDeviceContextState(previous.Get(),nullptr);}
};
struct Proof {
    Comparison compare;
    ComPtr<ID3D11Texture2D> before,published,rows[3];
    bool Prepare(ID3D11Device* graphics,Stats& s) noexcept {
        if(!compare.Begin(s.w,s.h))return Fail(s,"comparison-storage",E_OUTOFMEMORY);
        D3D11_TEXTURE2D_DESC d{};
        d.Width=s.w;d.Height=s.h;d.Format=hdr;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        LIGHT_HR(graphics->CreateTexture2D(&d,nullptr,&before),"proof input");
        LIGHT_HR(graphics->CreateTexture2D(&d,nullptr,&published),"proof result");
        d.Height=(std::min)(s.h,stripe);d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(auto& row:rows)LIGHT_HR(graphics->CreateTexture2D(&d,nullptr,&row),"proof row");
        return true;
    }
    bool Compare(ID3D11DeviceContext* dc,ID3D11Texture2D* output,const Command& c,Stats& s) noexcept {
        ID3D11Texture2D* sources[]={before.Get(),output,published.Get()};
        s.verdict=Verdict::rejected;
        for(UINT y=0;y<s.h;y+=stripe) {
            if(!c.Current())return Fail(s,"world-changed",E_ABORT);
            const D3D11_BOX band{0,y,0,s.w,(std::min)(s.h,y+stripe),1};
            for(UINT i=0;i<3;++i)crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopySubresourceRegion(rows[i].Get(),0,0,0,0,sources[i],0,&band);
            D3D11_MAPPED_SUBRESOURCE data[3]{};
            for(UINT i=0;i<3;++i) {
                const auto hr=dc->Map(rows[i].Get(),0,D3D11_MAP_READ,0,&data[i]);
                if(FAILED(hr)){
                    while(i)dc->Unmap(rows[--i].Get(),0);
                    return Fail(s,"proof-readback",hr);
                }
            }
            bool valid=true;
            for(UINT j=0;j<band.bottom-y;++j){
                const auto row=[&](UINT i){return static_cast<const BYTE*>(data[i].pData)+j*data[i].RowPitch;};
                if(!compare.Row(y+j,row(0),row(1),row(2))){valid=false;break;}
            }
            for(const auto& mapped:rows)dc->Unmap(mapped.Get(),0);
            if(!valid)return Fail(s,"incomplete");
        }
        return compare.Finish(s);
    }
};
struct Pair {
    ComPtr<ID3D12Resource> gpu;
    ComPtr<ID3D11Texture2D> host;
};

// D3D11 cannot import an arbitrary shared D3D12 mip chain / array.
// Preserve every subresource in a single ordinary 2D transfer image and
// reconstruct the complete private texture on the same native list.
// For BC inputs one integer texel is exactly one encoded 4x4 block.
struct Transport {
    UINT width=0,height=0,columns=0,slice=0,unit=1;
    DXGI_FORMAT format=DXGI_FORMAT_UNKNOWN;
    static UINT Dim(UINT n,UINT m,UINT block) noexcept {return (std::max)(1u,((n>>m)+block-1)/block);}
    bool Init(const D3D12_RESOURCE_DESC& d) noexcept {
        if(!d.Width || d.Width>16384 || !d.Height || d.Height>16384 || !d.MipLevels || !d.DepthOrArraySize)return false;
        unit=1;format=d.Format;slice=0;
        switch(d.Format) {
        case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:case DXGI_FORMAT_BC4_UNORM:
            format=DXGI_FORMAT_R16G16B16A16_UINT;unit=4;break;
        case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:
        case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:case DXGI_FORMAT_BC5_UNORM:
        case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:
            format=DXGI_FORMAT_R32G32B32A32_UINT;unit=4;break;
        default:break;
        }
        if(unit==4 && (d.Width%4 || d.Height%4))return false;
        for(UINT m=0;m<d.MipLevels;++m)slice+=Dim(d.Height,m,unit);
        const auto rows=16384u/slice;
        if(!rows)return false;
        columns=(d.DepthOrArraySize+rows-1)/rows;
        width=Dim(UINT(d.Width),0,unit)*columns;
        height=slice*((d.DepthOrArraySize+columns-1)/columns);
        return width && width<=16384 && height && height<=16384;
    }
    template<class F> void Each(const D3D12_RESOURCE_DESC& d,F visit) const noexcept {
        for(UINT n=0;n<d.DepthOrArraySize;++n) {
            const auto x=(width/columns)*(n%columns);auto y=(n/columns)*slice;
            for(UINT m=0;m<d.MipLevels;++m) {
                const auto cols=Dim(UINT(d.Width),m,unit),rows=Dim(d.Height,m,unit);
                visit(n*d.MipLevels+m,x,y,cols,rows);
                y+=rows;
            }
        }
    }
};
struct Mirror {
    Pair shared;
    ComPtr<ID3D12Resource> texture,raw;
    ComPtr<ID3D11Texture2D> depthSlice,cachedImmutable;
    Transport plan;
    ID3D12Resource* Image() const noexcept {return texture?texture.Get():shared.gpu.Get();}
    void Copy(ID3D11DeviceContext4* dc,ID3D11Texture2D* input,Stats& s) const noexcept {
        if(!texture){crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopyResource(shared.host.Get(),input);++s.copies11;return;}
        const auto shape=texture->GetDesc();
        plan.Each(shape,[&](UINT id,UINT x,UINT y,UINT,UINT){
            // A depth-bound source must be copied as a whole subresource
            // into an equal-size image before it can enter the atlas.
            if(depthSlice) {
                const auto level=id%shape.MipLevels;
                crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopySubresourceRegion(depthSlice.Get(),level,0,0,0,input,id,nullptr);
                crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopySubresourceRegion(shared.host.Get(),0,x,y,0,depthSlice.Get(),level,nullptr);
                ++s.copies11;
            } else crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopySubresourceRegion(shared.host.Get(),0,x,y,0,input,id,nullptr);
            ++s.copies11;
        });
    }
    template<class F> void Record(ID3D12Device* d,ID3D12GraphicsCommandList* list,F barrier) const noexcept {
        if(!texture)return;
        const auto shape=texture->GetDesc();
        const auto desc=shared.gpu->GetDesc();
        D3D12_TEXTURE_COPY_LOCATION from{},to{};
        from.pResource=shared.gpu.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        barrier(from.pResource,common,src);
        if(!raw) {
            to.pResource=texture.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            barrier(to.pResource,common,dest);
            plan.Each(shape,[&](UINT id,UINT x,UINT y,UINT cols,UINT rows){
                const D3D12_BOX region{x,y,0,x+cols,y+rows,1};
                to.SubresourceIndex=id;list->CopyTextureRegion(&to,0,0,0,&from,&region);
            });
        } else {
            to.pResource=raw.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            barrier(to.pResource,common,dest);
            UINT64 cursor=0;
            plan.Each(shape,[&](UINT id,UINT x,UINT y,UINT cols,UINT rows){
                const D3D12_BOX region{x,y,0,x+cols,y+rows,1};
                UINT64 length=0;
                d->GetCopyableFootprints(&shape,id,1,0,&to.PlacedFootprint,nullptr,nullptr,&length);
                to.PlacedFootprint.Offset=cursor;
                cursor=(cursor+length+511u)&~UINT64{511};
                auto& fp=to.PlacedFootprint.Footprint;
                fp.Format=desc.Format;fp.Width=cols;fp.Height=rows;
                list->CopyTextureRegion(&to,0,0,0,&from,&region);
            });
            barrier(to.pResource,dest,src);barrier(texture.Get(),common,dest);
            D3D12_TEXTURE_COPY_LOCATION block{},output{};
            block.pResource=raw.Get();block.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            output.pResource=texture.Get();output.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            cursor=0;
            plan.Each(shape,[&](UINT id,UINT,UINT,UINT,UINT){
                UINT64 length=0;
                d->GetCopyableFootprints(&shape,id,1,0,&block.PlacedFootprint,nullptr,nullptr,&length);
                block.PlacedFootprint.Offset=cursor;
                cursor=(cursor+length+511u)&~UINT64{511};
                output.SubresourceIndex=id;list->CopyTextureRegion(&output,0,0,0,&block,nullptr);
            });
            barrier(raw.Get(),src,common);
        }
        barrier(from.pResource,src,common);barrier(texture.Get(),dest,common);
    }
};
// The game creates structured and constant buffers without share flags.
// D3D11 CopyTiles defines a linear representation for an R32_UINT tile.
// Pack adjacent ranges once, copy the shared atlas into one D3D12 buffer,
// and bind exact per-shader byte windows. No buffer readback or D3D11 CS.
struct Transfer {
    ComPtr<ID3D11Buffer> pool,linear;
    ComPtr<ID3D11Texture2D> tile;
    Pair atlas;
    ComPtr<ID3D12Resource> packed;
    unsigned count=0;
    bool Init11(ID3D11Device5* d,ID3D11DeviceContext4* dc,Stats& s) noexcept {
        D3D11_FEATURE_DATA_D3D11_OPTIONS1 opts{};
        D3D11_FEATURE_DATA_FORMAT_SUPPORT2 fmt{DXGI_FORMAT_R32_UINT,0};
        LIGHT_HR(d->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS1,&opts,sizeof opts),"tile options");
        LIGHT_HR(d->CheckFeatureSupport(D3D11_FEATURE_FORMAT_SUPPORT2,&fmt,sizeof fmt),"tile format");
        if(opts.TiledResourcesTier<D3D11_TILED_RESOURCES_TIER_1 || !(fmt.OutFormatSupport2&D3D11_FORMAT_SUPPORT2_TILED))
            return Fail(s,"tile unsupported",DXGI_ERROR_UNSUPPORTED);
        D3D11_BUFFER_DESC b{};b.ByteWidth=count*tileBytes;b.MiscFlags=D3D11_RESOURCE_MISC_TILE_POOL;
        LIGHT_HR(d->CreateBuffer(&b,nullptr,&pool),"pool");
        b.MiscFlags=0;
        LIGHT_HR(d->CreateBuffer(&b,nullptr,&linear),"linear");
        D3D11_TEXTURE2D_DESC t{};
        t.Format=DXGI_FORMAT_R32_UINT;t.Width=side;t.Height=side*count;t.SampleDesc.Count=t.MipLevels=t.ArraySize=1;
        t.MiscFlags=D3D11_RESOURCE_MISC_TILED;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        LIGHT_HR(d->CreateTexture2D(&t,nullptr,&tile),"tiled image");
        D3D11_PACKED_MIP_DESC packedMips{};
        D3D11_TILE_SHAPE shape{};
        D3D11_SUBRESOURCE_TILING sub{};
        UINT tiles=0,n=1;
        d->GetResourceTiling(tile.Get(),&tiles,&packedMips,&shape,&n,0,&sub);
        if(tiles!=count || n!=1 || packedMips.NumPackedMips || shape.WidthInTexels!=side || shape.HeightInTexels!=side ||
           shape.DepthInTexels!=1 || sub.WidthInTiles!=1 || sub.HeightInTiles!=count || sub.DepthInTiles!=1 ||
           sub.StartTileIndexInOverallResource)return Fail(s,"unexpected swizzle");
        const UINT offset=0;
        D3D11_TILED_RESOURCE_COORDINATE zero{};
        D3D11_TILE_REGION_SIZE area{count,FALSE,0,0,0};
        LIGHT_HR(dc->UpdateTileMappings(tile.Get(),1,&zero,&area,pool.Get(),1,nullptr,&offset,&count,0),"tile map");
        return true;
    }
    void Upload(ID3D11DeviceContext4* dc,const Bound& b,Stats& s) const noexcept {
        auto region=[&](const Span& a,ID3D11Buffer* from){
            if(!a.bytes)return;
            const D3D11_BOX box{a.src,0,0,a.src+a.bytes,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopySubresourceRegion(linear.Get(),0,a.dst,0,0,from,0,&box);++s.copies11;
        };
        for(UINT i=0;i<3;++i)region(b.plan.cb[i],b.constants11[i].Get());
        for(UINT i=0;i<5;++i)region(b.plan.srv[i],b.lights[i].Get());
        const D3D11_TILED_RESOURCE_COORDINATE zero{};
        const D3D11_TILE_REGION_SIZE area{count,FALSE,0,0,0};
        crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopyTiles(tile.Get(),&zero,&area,linear.Get(),0,D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
        crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopyResource(atlas.host.Get(),tile.Get());
        s.copies11+=2;
    }
};
struct Packet {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list,prime;
    ComPtr<ID3D12DescriptorHeap> clearDescriptor;
    ComPtr<ID3D12DescriptorHeap> views,samplers;
    ComPtr<ID3D12Resource> reads[16],uploads[16],encoded[16];
    unsigned copies12=2;
    Key key{};
    Plan plan{};
    UINT64 serial=0;
    bool Same(const Bound& b,ID3D12Resource* const* images) const noexcept {
        if(!list || !(key==b.key))return false;
        for(auto i:slots)if(reads[i].Get()!=images[i])return false;
        for(unsigned i=0;i<3;++i)if(!(plan.cb[i]==b.plan.cb[i]))return false;
        for(unsigned i=0;i<5;++i)if(!(plan.srv[i]==b.plan.srv[i]))return false;
        return true;
    }
};
}

struct Renderer::Impl {
    retire12::ReturnFence retirement;
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipelines[3];
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    Transfer bridge;
    Pair returned;
    Mirror mirrors[16];
    // Keep both original objects alive while comparing their identities.
    // The borrowed GPU image is private to this submission, in COMMON,
    // on the same DIRECT queue as the consumer, not the live DSV.
    struct ReadOnly {
        ShadowRequest request{};
        ComPtr<ID3D11Texture2D> destination,source;
        ComPtr<ID3D12Resource> gpu;
        UINT64 token=0;
    } shadow;
    void PublishShadow(const Bound& b,const Command& c,const Stats& s) noexcept {
        if(c.kind!=Program::shadow || !s.committed || !s.issued || !c.Current() || s.failure ||
           (s.sharedMask&(1u<<15)) || !mirrors[15].texture)return;
        const auto& input=b.images[15];
        const auto& v=input.view.Texture2DArray;
        if(!input.texture || input.view.ViewDimension!=D3D12_SRV_DIMENSION_TEXTURE2DARRAY ||
           v.MostDetailedMip || v.MipLevels!=1 || input.shape.MipLevels!=1 ||
           !(input.shape.BindFlags&D3D11_BIND_DEPTH_STENCIL))return;
        ShadowRequest key{owner.Get(),b.target.Get(),input.texture.Get(),device.Get(),queue.Get(),input.view.Format,
                          input.shape.Width,input.shape.Height,v.FirstArraySlice,v.ArraySize};
        if(!key.Same(key) || !key.Covers(mirrors[15].texture->GetDesc()))return;
        shadow.request=key;shadow.token=c.session;
        shadow.source=input.texture;shadow.destination=b.target;shadow.gpu=mirrors[15].texture;
    }
    ComPtr<ID3D12Resource> work;
    Packet packets[6];
    Approval approvals[32]{};
    UINT w=0,h=0;
    UInt64 serial=0,produced=0;
    bool software=false,closed=false;
    ~Impl() noexcept {
        // The tiled-resource pool must outlive all commands on its
        // producer, even if the consumer was never submitted.
        if(!dc || !device)return;
        if(produced && ready && ready->GetCompletedValue()<produced && SUCCEEDED(graphics->GetDeviceRemovedReason())) {
            crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).Flush();ready->SetEventOnCompletion(produced,nullptr);
        }
        if(serial && done && done->GetCompletedValue()<serial && SUCCEEDED(graphics->GetDeviceRemovedReason()) &&
           SUCCEEDED(device->GetDeviceRemovedReason())) {
            crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).Flush();done->SetEventOnCompletion(serial,nullptr);
        }
    }
    bool Budget(UInt64 bytes,Stats& s) const noexcept {
        MEMORYSTATUSEX mem{};mem.dwLength=sizeof mem;
        if(!GlobalMemoryStatusEx(&mem) || bytes>mem.ullAvailPageFile || mem.ullAvailPageFile-bytes<reserve)
            return Fail(s,"commit reserve",E_OUTOFMEMORY);
        if(!software){
            DXGI_QUERY_VIDEO_MEMORY_INFO info{};
            LIGHT_HR(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&info),"local budget");
            if(info.Budget<info.CurrentUsage || info.Budget-info.CurrentUsage<bytes+(32ull<<20))
                return Fail(s,"local reserve",E_OUTOFMEMORY);
        }
        return true;
    }
    bool Allocate(const D3D12_RESOURCE_DESC& d,bool share,ID3D12Resource** out,Stats& s) const noexcept {
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        const auto bytes=device->GetResourceAllocationInfo(0,1,&d).SizeInBytes;
        if(!bytes || bytes==UINT64_MAX)return Fail(s,"allocation shape");
        if(!Budget(bytes,s))return false;
        LIGHT_HR(device->CreateCommittedResource(&heap,share?D3D12_HEAP_FLAG_SHARED:D3D12_HEAP_FLAG_NONE,
                 &d,common,nullptr,IID_PPV_ARGS(out)),"texture or buffer");
        return true;
    }
    bool Share(Pair& pair,D3D12_RESOURCE_DESC d,Stats& s) const noexcept {
        Pair fresh;
        if(!Allocate(d,true,&fresh.gpu,s))return false;
        HANDLE handle=nullptr;
        LIGHT_HR(device->CreateSharedHandle(fresh.gpu.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"image handle");
        const auto hr=graphics->OpenSharedResource1(handle,IID_PPV_ARGS(&fresh.host));
        CloseHandle(handle);
        if(FAILED(hr))return Fail(s,"image import",hr);
        D3D11_TEXTURE2D_DESC a{};fresh.host->GetDesc(&a);
        if(!Shape(fresh.gpu->GetDesc(),Description(a.Width,a.Height,a.Format,a.ArraySize,a.MipLevels)) ||
           a.SampleDesc.Count!=1 || a.SampleDesc.Quality)return Fail(s,"imported shape");
        pair=std::move(fresh);
        return true;
    }
    bool ShareBlocks(Pair& pair,const D3D12_RESOURCE_DESC& d,Stats& s) const noexcept {
        // OpenSharedResource1 cannot import some 128-bit integer images.
        // Export the uncompressed transport from the producer instead.
        const auto bytes=device->GetResourceAllocationInfo(0,1,&d).SizeInBytes;
        if(!bytes || bytes==UINT64_MAX)return Fail(s,"block transport shape");
        if(!Budget(bytes,s))return false;
        D3D11_TEXTURE2D_DESC t{};
        t.Width=UINT(d.Width);t.Height=d.Height;t.Format=d.Format;
        t.SampleDesc.Count=t.MipLevels=t.ArraySize=1;
        t.BindFlags=D3D11_BIND_SHADER_RESOURCE;t.MiscFlags=post12::kSharedFlags;
        LIGHT_HR(graphics->CreateTexture2D(&t,nullptr,&pair.host),"block transport");
        return (post12::AttachShared(pair.host.Get()) &&
                post12::BorrowShared(pair.host.Get(),device.Get(),&pair.gpu)) || Fail(s,"block transport import");
    }
    bool Fence(ComPtr<ID3D12Fence>& gpu,ComPtr<ID3D11Fence>& host,Stats& s) noexcept {
        HANDLE handle=nullptr;
        LIGHT_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&gpu)),"shared fence");
        LIGHT_HR(device->CreateSharedHandle(gpu.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"fence handle");
        const auto hr=graphics->OpenSharedFence(handle,IID_PPV_ARGS(&host));CloseHandle(handle);
        return SUCCEEDED(hr) || Fail(s,"fence import",hr);
    }
    bool Init(ID3D11DeviceContext* context,ID3D11DeviceContext4* host,Stats& s) noexcept {
        owner=context;dc=host;w=s.w;h=s.h;
        const auto runtime=post12::Runtime12();
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!serialize)return Fail(s,"runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> parent;
        LIGHT_HR(base.As(&graphics),"device5");
        LIGHT_HR(base.As(&dxgi),"dxgi");
        LIGHT_HR(dxgi->GetAdapter(&parent),"adapter");
        LIGHT_HR(parent.As(&adapter),"adapter3");
        DXGI_ADAPTER_DESC1 shape{};
        LIGHT_HR(adapter->GetDesc1(&shape),"adapter type");
        software=(shape.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=(graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED)?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        LIGHT_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                 nullptr,&isolated),"isolated context");
        LIGHT_HR(dx12::Hub::Acquire(base.Get(),device,queue),"shared direct queue");
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{hdr,D3D12_FORMAT_SUPPORT1_NONE,D3D12_FORMAT_SUPPORT2_NONE};
        LIGHT_HR(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof support),"typed UAV");
        if(!(support.Support2&D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE))return Fail(s,"no typed UAV",DXGI_ERROR_UNSUPPORTED);
        const D3D12_DESCRIPTOR_RANGE tables[]={
            {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,16,0,0,0},
            {D3D12_DESCRIPTOR_RANGE_TYPE_UAV,1,0,0,uavSlot},
            {D3D12_DESCRIPTOR_RANGE_TYPE_CBV,1,0,0,cbStart},
            {D3D12_DESCRIPTOR_RANGE_TYPE_CBV,1,2,0,cbStart+1},
            {D3D12_DESCRIPTOR_RANGE_TYPE_CBV,1,10,0,cbStart+2}};
        const D3D12_DESCRIPTOR_RANGE sampler{D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,2,10,0,0};
        D3D12_ROOT_PARAMETER params[2]{};
        for(auto& p:params)p.ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable={5,tables};params[1].DescriptorTable={1,&sampler};
        D3D12_ROOT_SIGNATURE_DESC definition{};definition.NumParameters=2;definition.pParameters=params;
        ComPtr<ID3DBlob> blob;
        LIGHT_HR(serialize(&definition,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr),"root serialization");
        LIGHT_HR(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&root)),"root");
        if(!Fence(ready,ready11,s) || !Fence(done,done11,s))return false;
        auto d=Description(w,h,hdr);d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if(!Allocate(d,false,&work,s))return false;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET|D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        if(!Share(returned,d,s))return false;
        bridge.count=s.tiles;
        if(!bridge.count || bridge.count>maxBytes/tileBytes)return Fail(s,"transfer size");
        auto a=Description(side,side*bridge.count,DXGI_FORMAT_R32_UINT);
        a.Flags|=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if(!Share(bridge.atlas,a,s))return false;
        D3D12_RESOURCE_DESC b{};b.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        b.Width=bridge.count*tileBytes;b.Height=b.SampleDesc.Count=1;b.DepthOrArraySize=b.MipLevels=1;
        b.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        // The producer owns a tile pool and one linear buffer in addition
        // to the shared transfer image and the consumer's packed buffer.
        return Allocate(b,false,&bridge.packed,s) && Budget(2*b.Width,s) &&
               bridge.Init11(graphics.Get(),dc.Get(),s);
    }
    bool Resolve(const Image& item,unsigned slot,ComPtr<ID3D12Resource>& resource,Stats& s) noexcept {
        if(!item.texture)return true;
        s.slot=int(slot);s.format=item.view.Format;s.type=item.view.ViewDimension;
        const auto& t=item.shape;
        auto d=Description(t.Width,t.Height,t.Format,t.ArraySize,t.MipLevels);
        // A shared depth attachment cannot use simultaneous-access
        // semantics. Preserve it via the same depth-safe mirror path.
        if(!(t.BindFlags&D3D11_BIND_DEPTH_STENCIL) &&
           post12::BorrowShared(item.texture.Get(),device.Get(),&resource)) {
            auto a=resource->GetDesc();
            if(!Shape(a,d) || !(a.Flags&D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS) ||
               (a.Flags&D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))return Fail(s,"shared shader input");
            s.sharedMask|=1u<<slot;
        } else {
            auto& pair=mirrors[slot];
            // A typeless depth surface is copied to a typed colour mirror.
            // The D3D11 texture's own SRV already certifies compatibility.
            d.Format=item.view.Format;
            D3D12_FEATURE_DATA_FORMAT_SUPPORT fmt{d.Format,D3D12_FORMAT_SUPPORT1_NONE,D3D12_FORMAT_SUPPORT2_NONE};
            LIGHT_HR(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&fmt,sizeof fmt),"input format");
            if(!(fmt.Support1&D3D12_FORMAT_SUPPORT1_TEXTURE2D))return Fail(s,"unsupported mirror");
            if(fmt.Support1&D3D12_FORMAT_SUPPORT1_RENDER_TARGET)d.Flags|=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
            const bool depth=(t.BindFlags&D3D11_BIND_DEPTH_STENCIL) && (d.DepthOrArraySize>1 || d.MipLevels>1);
            if(!pair.Image() || !Shape(pair.Image()->GetDesc(),d) || bool(pair.depthSlice)!=depth) {
                Mirror next;
                if(!next.plan.Init(d))return Fail(s,"transport shape");
                if(d.DepthOrArraySize>1 || d.MipLevels>1 || next.plan.unit>1) {
                    auto transfer=Description(next.plan.width,next.plan.height,next.plan.format);
                    if(next.plan.unit==4) {
                        if(!ShareBlocks(next.shared,transfer,s))return false;
                    } else {
                        if(fmt.Support1&D3D12_FORMAT_SUPPORT1_RENDER_TARGET)
                            transfer.Flags|=D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                        if(!Share(next.shared,transfer,s))return false;
                    }
                    d.Flags=D3D12_RESOURCE_FLAG_NONE;
                    if(!Allocate(d,false,&next.texture,s))return false;
                    if(depth) {
                        auto slice=d;slice.DepthOrArraySize=1;
                        const auto bytes=device->GetResourceAllocationInfo(0,1,&slice).SizeInBytes;
                        if(!bytes || bytes==UINT64_MAX || !Budget(bytes,s))return Fail(s,"depth slice size",E_OUTOFMEMORY);
                        D3D11_TEXTURE2D_DESC temp{};
                        temp.Width=t.Width;temp.Height=t.Height;temp.Format=d.Format;
                        temp.ArraySize=temp.SampleDesc.Count=1;temp.MipLevels=t.MipLevels;
                        LIGHT_HR(graphics->CreateTexture2D(&temp,nullptr,&next.depthSlice),"depth slice");
                    }
                    if(next.plan.unit==4) {
                        UINT64 total=0;
                        for(UINT id=0;id<UINT(d.DepthOrArraySize)*d.MipLevels;++id) {
                            UINT64 bytes=0;
                            device->GetCopyableFootprints(&d,id,1,0,nullptr,nullptr,nullptr,&bytes);
                            if(!bytes || bytes>UINT_MAX || total>UINT_MAX-bytes)return Fail(s,"block footprints");
                            total=(total+bytes+511u)&~UINT64{511};
                        }
                        D3D12_RESOURCE_DESC linear{};linear.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
                        linear.Width=total;linear.Height=linear.SampleDesc.Count=1;
                        linear.DepthOrArraySize=linear.MipLevels=1;linear.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                        if(!Allocate(linear,false,&next.raw,s))return false;
                    }
                } else if(!Share(next.shared,d,s))return false;
                pair=std::move(next);
            }
            resource=pair.Image();
        }
        s.slot=-1;s.format=s.type=0;
        return true;
    }
    bool Record(Packet& p,const Bound& b,const Command& c,ID3D12Resource* const* images,Stats& s) noexcept {
        p=Packet{};p.key=b.key;p.plan=b.plan;
        auto& shader=pipelines[unsigned(c.kind)];
        if(!shader) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=root.Get();pd.CS={c.program,programs[unsigned(c.kind)].size};
            LIGHT_HR(device->CreateComputePipelineState(&pd,IID_PPV_ARGS(&shader)),"native lighting pipeline");
        }
        D3D12_DESCRIPTOR_HEAP_DESC d{};
        d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;d.NumDescriptors=numDescriptors;d.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        LIGHT_HR(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&p.views)),"resource descriptors");
        auto cpu=p.views->GetCPUDescriptorHandleForHeapStart();
        const auto stride=device->GetDescriptorHandleIncrementSize(d.Type);
        const auto handle=[&](UINT i){return D3D12_CPU_DESCRIPTOR_HANDLE{cpu.ptr+SIZE_T(i)*stride};};
        D3D12_SHADER_RESOURCE_VIEW_DESC blank{};
        blank.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        blank.Format=hdr;blank.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;blank.Texture2D={0,1,0,0};
        device->CreateShaderResourceView(nullptr,&blank,handle(7));
        for(auto i:slots) {
            p.reads[i]=images[i];
            const auto& view=(i==15 && c.kind!=Program::shadow)?blank:b.images[i].view;
            device->CreateShaderResourceView(images[i],&view,handle(i));
        }
        for(UINT i=0;i<5;++i) {
            const auto& span=b.plan.srv[i];
            D3D12_SHADER_RESOURCE_VIEW_DESC v{};
            v.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            v.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
            v.Buffer.StructureByteStride=strides[i];
            v.Buffer.FirstElement=span.dst/strides[i];
            v.Buffer.NumElements=span.bytes?span.bytes/strides[i]:1;
            device->CreateShaderResourceView(span.bytes?bridge.packed.Get():nullptr,&v,handle(10+i));
        }
        device->CreateUnorderedAccessView(work.Get(),nullptr,nullptr,handle(uavSlot));
        for(UINT i=0;i<3;++i) {
            const auto& span=b.plan.cb[i];
            D3D12_CONSTANT_BUFFER_VIEW_DESC v{bridge.packed->GetGPUVirtualAddress()+span.dst,span.stride};
            device->CreateConstantBufferView(span.bytes?&v:nullptr,handle(cbStart+i));
        }
        d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;d.NumDescriptors=2;
        LIGHT_HR(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&p.samplers)),"sampler descriptors");
        auto address=p.samplers->GetCPUDescriptorHandleForHeapStart();
        for(UINT i=0;i<2;++i) {
            device->CreateSampler(&b.samplers[i],address);
            address.ptr+=device->GetDescriptorHandleIncrementSize(d.Type);
        }
        constexpr auto type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        LIGHT_HR(device->CreateCommandAllocator(type,IID_PPV_ARGS(&p.allocator)),"allocator");
        LIGHT_HR(device->CreateCommandList(0,type,p.allocator.Get(),shader.Get(),IID_PPV_ARGS(&p.list)),"list");
        auto* list=p.list.Get();
        const auto barrier=[&](ID3D12Resource* item,D3D12_RESOURCE_STATES a,D3D12_RESOURCE_STATES z) {
            D3D12_RESOURCE_BARRIER block{};block.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            block.Transition={item,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,a,z};
            list->ResourceBarrier(1,&block);
        };
        const auto inputs=[&](bool bind){
            for(unsigned i=0;i<16;++i)if(images[i]) {
                bool first=true;
                for(unsigned j=0;j<i;++j)if(images[j]==images[i]){first=false;break;}
                if(first)barrier(images[i],bind?common:read,bind?read:common);
            }
        };
        barrier(bridge.atlas.gpu.Get(),common,src);barrier(bridge.packed.Get(),common,dest);
        D3D12_TEXTURE_COPY_LOCATION to{},from{};
        to.pResource=bridge.packed.Get();to.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,side,side*bridge.count,1,side*4};
        from.pResource=bridge.atlas.gpu.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        list->CopyTextureRegion(&to,0,0,0,&from,nullptr);
        barrier(bridge.atlas.gpu.Get(),src,common);
        const auto packedRead=read|D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
        barrier(bridge.packed.Get(),dest,packedRead);
        for(auto i:slots)if(images[i] && !(s.sharedMask&(1u<<i)) && mirrors[i].texture) {
            p.uploads[i]=mirrors[i].shared.gpu;p.encoded[i]=mirrors[i].raw;
            mirrors[i].Record(device.Get(),list,barrier);
            const auto a=images[i]->GetDesc();
            p.copies12+=a.DepthOrArraySize*a.MipLevels*(mirrors[i].raw?2u:1u);
        }
        inputs(true);barrier(work.Get(),common,uav);
        ID3D12DescriptorHeap* heaps[]={p.views.Get(),p.samplers.Get()};
        list->SetDescriptorHeaps(2,heaps);list->SetComputeRootSignature(root.Get());
        list->SetComputeRootDescriptorTable(0,p.views->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRootDescriptorTable(1,p.samplers->GetGPUDescriptorHandleForHeapStart());
        list->Dispatch(c.x,c.y,c.z);
        inputs(false);barrier(bridge.packed.Get(),packedRead,common);barrier(work.Get(),uav,src);
        barrier(returned.gpu.Get(),common,dest);list->CopyResource(returned.gpu.Get(),work.Get());
        barrier(returned.gpu.Get(),dest,common);barrier(work.Get(),src,common);
        LIGHT_HR(list->Close(),"close");
        return true;
    }
    // Prefix only the first submission. Keep the reusable compute list
    // identical for the proof and every approved invocation afterwards.
    bool Prime(Packet& p,Stats& s) noexcept {
        D3D12_DESCRIPTOR_HEAP_DESC d{};
        d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;d.NumDescriptors=1;
        LIGHT_HR(device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&p.clearDescriptor)),"proof descriptor");
        const auto handle=p.clearDescriptor->GetCPUDescriptorHandleForHeapStart();
        device->CreateUnorderedAccessView(work.Get(),nullptr,nullptr,handle);
        auto gpu=p.views->GetGPUDescriptorHandleForHeapStart();
        gpu.ptr+=UINT64(uavSlot)*device->GetDescriptorHandleIncrementSize(d.Type);
        LIGHT_HR(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,p.allocator.Get(),nullptr,
                 IID_PPV_ARGS(&p.prime)),"proof clear");
        ID3D12DescriptorHeap* bound=p.views.Get();
        p.prime->SetDescriptorHeaps(1,&bound);
        D3D12_RESOURCE_BARRIER step{};step.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        step.Transition={work.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,common,uav};
        p.prime->ResourceBarrier(1,&step);
        p.prime->ClearUnorderedAccessViewFloat(gpu,handle,work.Get(),marker,0,nullptr);
        step.Transition={work.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,uav,common};
        p.prime->ResourceBarrier(1,&step);
        LIGHT_HR(p.prime->Close(),"proof clear close");
        return true;
    }
    bool Kick(Packet& p,bool proof,Stats& s) noexcept {
        const auto next=serial+1;
        LIGHT_HR(crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).Signal(ready11.Get(),next),"producer signal");
        produced=next;
        crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).Flush();
        LIGHT_HR(queue->Wait(ready.Get(),next),"producer wait");
        ID3D12CommandList* batch[]={p.prime.Get(),p.list.Get()};
        queue->ExecuteCommandLists(proof?2u:1u,batch+(proof?0:1));
        retirement.unconfirmed=true;
        s.issued=true;s.copies12=p.copies12;
        const auto signal=queue->Signal(done.Get(),next);
        if(FAILED(signal)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(ready.Get(),next+1))) {
                ready->SetEventOnCompletion(next+1,nullptr);
                retirement.unconfirmed=ready->GetCompletedValue()<next+1;
            }
            return Fail(s,"consumer signal",signal);
        }
        p.serial=serial=next;
        retirement.unconfirmed=false;
        const auto wait=crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).Wait(done11.Get(),next);
        if(FAILED(wait)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return Fail(s,"consumer wait",wait);
        }
        return true;
    }
    bool Submit(Packet& p,const Bound& b,const Command& c,Proof* proof,Stats& s) noexcept {
        retirement.touched=true;
        Isolation isolatedScope(dc.Get(),isolated.Get());
        if(proof)crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopyResource(proof->before.Get(),b.target.Get());
        for(auto slot:slots)if(b.images[slot].texture && !(s.sharedMask&(1u<<slot))) {
            const bool immutable=b.images[slot].shape.Usage==D3D11_USAGE_IMMUTABLE &&
                                 !(b.images[slot].shape.BindFlags&D3D11_BIND_DEPTH_STENCIL);
            if(immutable && mirrors[slot].cachedImmutable.Get()==b.images[slot].texture.Get())continue;
            mirrors[slot].Copy(dc.Get(),b.images[slot].texture.Get(),s);
            if(immutable)mirrors[slot].cachedImmutable=b.images[slot].texture;
            else mirrors[slot].cachedImmutable.Reset();
        }
        bridge.Upload(dc.Get(),b,s);
        if(!Kick(p,proof!=nullptr,s))return false;
        if(!c.Current())return Fail(s,"world changed",E_ABORT);
        // Full coverage is guaranteed by the verified thread-group
        // layout and t0 dimensions. Only this copy publishes to the host.
        crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopyResource(b.target.Get(),returned.host.Get());++s.copies11;
        if(proof) {
            crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopyResource(proof->published.Get(),b.target.Get());
            crew::coverage::Host11(crew::coverage::HostStage::lighting,dc).CopyResource(b.target.Get(),proof->before.Get());
        }
        return true;
    }
    bool Execute(Bound& b,const Command& c,Stats& s) noexcept {
        if(closed)return Fail(s,"closed",E_FAIL);
        const auto completed=done->GetCompletedValue();
        if(completed==UINT64_MAX || FAILED(graphics->GetDeviceRemovedReason()) || FAILED(device->GetDeviceRemovedReason())) {
            closed=true;return Fail(s,"removed",DXGI_ERROR_DEVICE_REMOVED);
        }
        ComPtr<ID3D12Resource> imports[16];
        ID3D12Resource* reads[16]{};
        for(auto i:slots) {
            if(!Resolve(b.images[i],i,imports[i],s))return false;
            reads[i]=imports[i].Get();
        }
        b.key.mask=s.sharedMask;
        Approval* approval=nullptr;
        for(auto& a:approvals) {
            if(a.key==b.key){approval=&a;break;}
            if(!approval && !a.key.target)approval=&a;
        }
        if(!approval || approval->verdict==Verdict::rejected)return Fail(s,approval?"rejected":"identity limit",E_FAIL);
        const bool approved=Accepted(approval->verdict);
        approval->key=b.key;
        Packet* packet=nullptr;
        for(auto& p:packets)if(p.serial<=completed) {
            if(p.Same(b,reads)){packet=&p;s.reused=true;break;}
            if(!packet || p.serial<packet->serial)packet=&p;
        }
        if(!packet)return Fail(s,"busy",DXGI_ERROR_WAS_STILL_DRAWING);
        Proof proof;
        if(!approved) {
            if(!Budget(UInt64(w)*h*16+UInt64(w)*(std::min)(h,stripe)*24+UInt64(w)*64,s) ||
               !proof.Prepare(graphics.Get(),s)) {
                approval->verdict=Verdict::rejected;return false;
            }
        }
        if((!s.reused && !Record(*packet,b,c,reads,s)) || (!approved && !Prime(*packet,s))) {
            *packet=Packet{};approval->verdict=Verdict::rejected;return false;
        }
        if(!c.Current())return Fail(s,"world changed",E_ABORT);
        if(!Submit(*packet,b,c,approved?nullptr:&proof,s)) {
            closed=true;return false;
        }
        if(approved) {
            s.verdict=approval->verdict;s.approved=s.committed=true;return true;
        }
        // The original Dispatch sees the original state. A failed proof
        // always leaves its result, not the private candidate, on screen.
        dc->Dispatch(c.x,c.y,c.z);
        s.original=true;
        {
            Isolation scope(dc.Get(),isolated.Get());
            if(!proof.Compare(dc.Get(),b.target.Get(),c,s)){
                approval->verdict=s.verdict=Verdict::rejected;
                return true;
            }
        }
        if(!s.Passed() || !c.Current()){
            approval->verdict=s.verdict=Verdict::rejected;
            Fail(s,"inactive-proof",E_ABORT);
        } else {
            approval->verdict=s.verdict;
            s.approved=true;
        }
        return true;
    }
};

Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
bool Renderer::TryRetire(ID3D11DeviceContext* context) noexcept {
    if(!state_)return true;
    auto& p=*state_;
    if(!p.retirement.Poll(context,p.owner.Get(),p.dc.Get(),p.ready.Get(),p.ready11.Get(),p.done.Get(),p.serial))return false;
    p.produced=0;
    Reset();
    return true;
}
void Renderer::Reset() noexcept {state_.reset();}
void Renderer::ReleaseShadow() noexcept {
    if(state_)state_->shadow={};
}
bool Renderer::ReadShadow(const ShadowRequest& request,UINT64 token,ID3D12Resource** result) const noexcept {
    if(!result)return false;
    *result=nullptr;
    if(!state_ || state_->closed || state_->retirement.unconfirmed ||
       !state_->shadow.gpu || state_->shadow.token!=token || !state_->shadow.request.Same(request))return false;
    return SUCCEEDED(state_->shadow.gpu.CopyTo(result));
}
bool Renderer::Run(ID3D11DeviceContext* dc,const Command& command,Stats& stats) noexcept {
    ReleaseShadow();
    auto& s=stats;s=Stats{};
    if(!dc || !command.Current())return Fail(s,"inactive",E_ABORT);
    ComPtr<ID3D11DeviceContext4> context;
    LIGHT_HR(dc->QueryInterface(IID_PPV_ARGS(&context)),"context4");
    Bound bound;
    if(!bound.Capture(context.Get(),command,s))return false;
    const bool changed=state_ && (state_->owner.Get()!=dc || state_->w!=s.w || state_->h!=s.h ||
                                  state_->bridge.count<s.tiles);
    if(changed && (state_->retirement.unconfirmed || (state_->serial && state_->done->GetCompletedValue()<state_->serial)))
        return Fail(s,"pending resize",DXGI_ERROR_WAS_STILL_DRAWING);
    if(changed || !state_) {
        std::unique_ptr<Impl> next(new(std::nothrow) Impl);
        if(!next)return Fail(s,"allocation",E_OUTOFMEMORY);
        if(state_ && state_->owner.Get()==dc)std::copy(std::begin(state_->approvals),std::end(state_->approvals),
                                                     std::begin(next->approvals));
        state_.reset();
        if(!next->Init(dc,context.Get(),s)) {
            state_.reset(new(std::nothrow) Impl);
            if(state_) {
                state_->closed=true;state_->owner=dc;state_->w=s.w;state_->h=s.h;state_->bridge.count=s.tiles;
            }
            return false;
        }
        state_=std::move(next);
    }
    const bool consumed=state_->Execute(bound,command,s);
    if(consumed)state_->PublishShadow(bound,command,s);
    return consumed;
}
#undef LIGHT_HR
} // namespace crew::lighting12
