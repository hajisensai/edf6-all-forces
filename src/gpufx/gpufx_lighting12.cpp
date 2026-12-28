// Execute the game's original light programs on a native D3D12 list.
// D3D11 supplies the already-bound inputs and receives one verified image.
// Anonymous shared textures stay read/copy-only. The sole UAV is private.
#include "gpufx_lighting12.h"
#include "../render_coverage.h"
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <cmath>
#include <d3d11shader.h>
#include <sstream>
#include <string>
#include <vector>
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

void Diagnosis::Observe(unsigned x,unsigned y,unsigned channel,unsigned reference,unsigned candidate) noexcept {
    if(reference==candidate || channel>=4)return;
    const auto a=reference&0x7fffu,b=candidate&0x7fffu;
    const bool finite=a<0x7c00u && b<0x7c00u;
    const auto dist=finite?(((reference^candidate)&0x8000u)?a+b:(a>b?a-b:b-a)):0u;
    // Keep a maximum for each affected channel, even when it first
    // appears at the bottom of the image. Never select matching pixels.
    unsigned slot=halves;
    if(slot>=limit) {
        unsigned least=limit;
        for(unsigned n=0;n<limit;++n)if(samples[n].channel==channel &&
           (least==limit || samples[n].ulp<samples[least].ulp))least=n;
        if(least!=limit) {
            if(samples[least].ulp<dist)slot=least;
        } else {
            unsigned frequency[4]{};
            for(const auto& item:samples)++frequency[item.channel];
            for(unsigned n=0;n<limit;++n)if(frequency[samples[n].channel]>1 &&
               (least==limit || samples[n].ulp<samples[least].ulp))least=n;
            slot=least;
        }
    }
    if(slot<limit){
        samples[slot]={x,y,channel,reference,candidate};
        samples[slot].ulp=dist;
    }
    ++halves;++channels[channel];
    if(!finite){++nonfinite;return;}
    if(!a && !b){++zero;return;}
    subnormal+=(a && a<1024) || (b && b<1024);
    maxUlp=(std::max)(maxUlp,dist);adjacent+=dist==1;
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

#include "gpufx_lighting12_material.inc"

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
    unsigned attempts=0;
    bool approved=false,rejected=false;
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
    ComPtr<ID3D11Texture2D> before,published,rows[3];
    bool Prepare(ID3D11Device* graphics,Stats& s) noexcept {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=s.w;d.Height=s.h;d.Format=hdr;d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
        LIGHT_HR(graphics->CreateTexture2D(&d,nullptr,&before),"proof input");
        LIGHT_HR(graphics->CreateTexture2D(&d,nullptr,&published),"proof result");
        d.Height=(std::min)(s.h,stripe);d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        for(auto& row:rows)LIGHT_HR(graphics->CreateTexture2D(&d,nullptr,&row),"proof row");
        return true;
    }
    template<class F>
    bool Visit(ID3D11DeviceContext* dc,ID3D11Texture2D* a,ID3D11Texture2D* b,ID3D11Texture2D* third,
               const Command& c,Stats& s,F compare) noexcept {
        ID3D11Texture2D* sources[]={a,b,third};
        const UINT count=third?3:2;
        for(unsigned y=0;y<s.h;y+=stripe) {
            if(!c.Current())return Fail(s,"world changed",E_ABORT);
            D3D11_BOX band{0,y,0,s.w,(std::min)(s.h,y+stripe),1};
            for(unsigned i=0;i<count;++i)dc->CopySubresourceRegion(rows[i].Get(),0,0,0,0,sources[i],0,&band);
            D3D11_MAPPED_SUBRESOURCE data[3]{};
            for(unsigned i=0;i<count;++i) {
                const auto hr=dc->Map(rows[i].Get(),0,D3D11_MAP_READ,0,&data[i]);
                if(FAILED(hr)){
                    while(i)dc->Unmap(rows[--i].Get(),0);
                    return Fail(s,"proof readback",hr);
                }
            }
            for(unsigned j=0;j<band.bottom-y;++j){
                const auto row=[&](unsigned i){return static_cast<const unsigned char*>(data[i].pData)+j*data[i].RowPitch;};
                compare(y+j,row(0),row(1),third?row(2):nullptr);
            }
            for(unsigned i=0;i<count;++i)dc->Unmap(rows[i].Get(),0);
        }
        return true;
    }
    bool Compare(ID3D11DeviceContext* dc,ID3D11Texture2D* output,const Command& c,Stats& s) noexcept {
        const auto inspect=[&](UINT y,const BYTE* stock,const BYTE* native,const BYTE* prior) {
            if(std::memcmp(prior,stock,s.w*8))
                for(unsigned x=0;x<s.w*8;x+=8)s.changed+=std::memcmp(prior+x,stock+x,8)!=0;
            if(std::memcmp(stock,native,s.w*8)) {
                for(unsigned x=0;x<s.w*8;x+=8)if(std::memcmp(stock+x,native+x,8)) {
                    ++s.diagnosis.pixels;
                    for(unsigned i=0;i<8;++i)s.different+=stock[x+i]!=native[x+i];
                    for(unsigned i=0;i<4;++i) {
                        std::uint16_t a,b;
                        std::memcpy(&a,stock+x+2*i,2);std::memcpy(&b,native+x+2*i,2);
                        s.diagnosis.Observe(x/8,y,i,a,b);
                    }
                }
            }
            s.compared+=s.w*8;
        };
        if(!Visit(dc,output,published.Get(),before.Get(),c,s,inspect))return false;
        return !s.different || Fail(s,"lighting output mismatch",E_FAIL);
    }
    bool Distance(ID3D11DeviceContext* dc,ID3D11Texture2D* a,ID3D11Texture2D* b,
                  const Command& c,Stats& s,UInt64& difference) noexcept {
        return Visit(dc,a,b,nullptr,c,s,[&](UINT,const BYTE* left,const BYTE* right,const BYTE*){
            if(std::memcmp(left,right,s.w*8))
                for(unsigned x=0;x<s.w*8;++x)difference+=left[x]!=right[x];
        });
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
    ComPtr<ID3D11Texture2D> depthSlice;
    Transport plan;
    ID3D12Resource* Image() const noexcept {return texture?texture.Get():shared.gpu.Get();}
    void Copy(ID3D11DeviceContext4* dc,ID3D11Texture2D* input,Stats& s) const noexcept {
        if(!texture){dc->CopyResource(shared.host.Get(),input);++s.copies11;return;}
        const auto shape=texture->GetDesc();
        plan.Each(shape,[&](UINT id,UINT x,UINT y,UINT,UINT){
            // A depth-bound source must be copied as a whole subresource
            // into an equal-size image before it can enter the atlas.
            if(depthSlice) {
                const auto level=id%shape.MipLevels;
                dc->CopySubresourceRegion(depthSlice.Get(),level,0,0,0,input,id,nullptr);
                dc->CopySubresourceRegion(shared.host.Get(),0,x,y,0,depthSlice.Get(),level,nullptr);
                ++s.copies11;
            } else dc->CopySubresourceRegion(shared.host.Get(),0,x,y,0,input,id,nullptr);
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
            dc->CopySubresourceRegion(linear.Get(),0,a.dst,0,0,from,0,&box);++s.copies11;
        };
        for(UINT i=0;i<3;++i)region(b.plan.cb[i],b.constants11[i].Get());
        for(UINT i=0;i<5;++i)region(b.plan.srv[i],b.lights[i].Get());
        const D3D11_TILED_RESOURCE_COORDINATE zero{};
        const D3D11_TILE_REGION_SIZE area{count,FALSE,0,0,0};
        dc->CopyTiles(tile.Get(),&zero,&area,linear.Get(),0,D3D11_TILE_COPY_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
        dc->CopyResource(atlas.host.Get(),tile.Get());
        s.copies11+=2;
    }
};
struct Packet {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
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
    ComPtr<ID3D11DeviceContext> owner;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3D11Device5> graphics;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<IDXGIAdapter3> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipelines[3];
    struct Observer {
        ComPtr<ID3D11ComputeShader> host;
        ComPtr<ID3D12PipelineState> gpu;
    } observers[3];
    ComPtr<ID3D12Fence> ready,done;
    ComPtr<ID3D11Fence> ready11,done11;
    Transfer bridge;
    Pair returned;
    Mirror mirrors[16];
    ComPtr<ID3D12Resource> work;
    Packet packets[6];
    Approval approvals[32]{};
    UINT w=0,h=0;
    UInt64 serial=0,produced=0;
    bool software=false,closed=false,orderMaterial=false;
    ~Impl() noexcept {
        // The tiled-resource pool must outlive all commands on its
        // producer, even if the consumer was never submitted.
        if(!dc || !device)return;
        if(produced && ready && ready->GetCompletedValue()<produced && SUCCEEDED(graphics->GetDeviceRemovedReason())) {
            dc->Flush();ready->SetEventOnCompletion(produced,nullptr);
        }
        if(serial && done && done->GetCompletedValue()<serial && SUCCEEDED(graphics->GetDeviceRemovedReason()) &&
           SUCCEEDED(device->GetDeviceRemovedReason())) {
            dc->Flush();done->SetEventOnCompletion(serial,nullptr);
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
        const auto create=dx12::Entry<decltype(&D3D12CreateDevice)>(runtime,"D3D12CreateDevice");
        const auto serialize=dx12::Entry<decltype(&D3D12SerializeRootSignature)>(runtime,"D3D12SerializeRootSignature");
        if(!create || !serialize)return Fail(s,"runtime",E_NOINTERFACE);
        ComPtr<ID3D11Device> base;context->GetDevice(&base);
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> parent;
        LIGHT_HR(base.As(&graphics),"device5");
        LIGHT_HR(base.As(&dxgi),"dxgi");
        LIGHT_HR(dxgi->GetAdapter(&parent),"adapter");
        LIGHT_HR(parent.As(&adapter),"adapter3");
        DXGI_ADAPTER_DESC1 shape{};
        LIGHT_HR(adapter->GetDesc1(&shape),"adapter type");
        software=(shape.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
        // Only the observed hardware profile needs this expression order.
        // No fallback retry with a second shader after a failed comparison.
        orderMaterial=!software && shape.VendorId==0x10DE && shape.DeviceId==0x2B85;
        const auto level=graphics->GetFeatureLevel();
        const UINT flags=(graphics->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED)?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        LIGHT_HR(graphics->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),
                 nullptr,&isolated),"isolated context");
        LIGHT_HR(create(parent.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)),"D3D12 device");
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{hdr,D3D12_FORMAT_SUPPORT1_NONE,D3D12_FORMAT_SUPPORT2_NONE};
        LIGHT_HR(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT,&support,sizeof support),"typed UAV");
        if(!(support.Support2&D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE))return Fail(s,"no typed UAV",DXGI_ERROR_UNSUPPORTED);
        D3D12_COMMAND_QUEUE_DESC desc{};desc.Type=D3D12_COMMAND_LIST_TYPE_DIRECT;
        LIGHT_HR(device->CreateCommandQueue(&desc,IID_PPV_ARGS(&queue)),"queue");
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
    bool Record(Packet& p,const Bound& b,const Command& c,ID3D12Resource* const* images,Stats& s,
                ID3D12Resource* preciseTarget=nullptr,ID3D12PipelineState* observer=nullptr,
                ID3D12Resource* points=nullptr) noexcept {
        if((observer || points) && (!observer || !points || !preciseTarget || c.kind!=Program::shadow))
            return Fail(s,"observation bindings");
        auto* output=preciseTarget?preciseTarget:work.Get();
        p=Packet{};p.key=b.key;p.plan=b.plan;
        auto& shader=pipelines[unsigned(c.kind)];
        if(!shader) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};pd.pRootSignature=root.Get();pd.CS={c.program,programs[unsigned(c.kind)].size};
            ComPtr<ID3DBlob> rebuilt;
            if(orderMaterial && c.kind==Program::shadow) {
                if(!material::Compile(pd.CS,rebuilt,s))return false;
                pd.CS={rebuilt->GetBufferPointer(),rebuilt->GetBufferSize()};
            }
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
        if(points) {
            D3D12_SHADER_RESOURCE_VIEW_DESC markers{};
            markers.ViewDimension=D3D12_SRV_DIMENSION_BUFFER;
            markers.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            markers.Format=DXGI_FORMAT_R32G32_UINT;
            markers.Buffer.NumElements=Diagnosis::limit;
            device->CreateShaderResourceView(points,&markers,handle(7));
        } else device->CreateShaderResourceView(nullptr,&blank,handle(7));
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
        device->CreateUnorderedAccessView(output,nullptr,nullptr,handle(uavSlot));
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
        LIGHT_HR(device->CreateCommandList(0,type,p.allocator.Get(),observer?observer:shader.Get(),IID_PPV_ARGS(&p.list)),"list");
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
        inputs(true);barrier(output,common,uav);
        ID3D12DescriptorHeap* heaps[]={p.views.Get(),p.samplers.Get()};
        list->SetDescriptorHeaps(2,heaps);list->SetComputeRootSignature(root.Get());
        list->SetComputeRootDescriptorTable(0,p.views->GetGPUDescriptorHandleForHeapStart());
        list->SetComputeRootDescriptorTable(1,p.samplers->GetGPUDescriptorHandleForHeapStart());
        if(observer)list->Dispatch(1,1,1);
        else list->Dispatch(c.x,c.y,c.z);
        inputs(false);barrier(bridge.packed.Get(),packedRead,common);
        if(preciseTarget)barrier(output,uav,common);
        else {
            barrier(output,uav,src);
            barrier(returned.gpu.Get(),common,dest);list->CopyResource(returned.gpu.Get(),output);
            barrier(returned.gpu.Get(),dest,common);barrier(output,src,common);
        }
        LIGHT_HR(list->Close(),"close");
        return true;
    }
    bool Kick(Packet& p,Stats& s) noexcept {
        const auto next=serial+1;
        LIGHT_HR(dc->Signal(ready11.Get(),next),"producer signal");
        produced=next;
        dc->Flush();
        LIGHT_HR(queue->Wait(ready.Get(),next),"producer wait");
        ID3D12CommandList* batch=p.list.Get();
        queue->ExecuteCommandLists(1,&batch);s.issued=true;s.copies12=p.copies12;
        const auto signal=queue->Signal(done.Get(),next);
        if(FAILED(signal)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()) && SUCCEEDED(queue->Signal(ready.Get(),next+1)))
                ready->SetEventOnCompletion(next+1,nullptr);
            return Fail(s,"consumer signal",signal);
        }
        p.serial=serial=next;
        const auto wait=dc->Wait(done11.Get(),next);
        if(FAILED(wait)) {
            if(SUCCEEDED(device->GetDeviceRemovedReason()))done->SetEventOnCompletion(next,nullptr);
            return Fail(s,"consumer wait",wait);
        }
        return true;
    }
    bool Submit(Packet& p,const Bound& b,const Command& c,Proof* proof,Stats& s) noexcept {
        Isolation isolatedScope(dc.Get(),isolated.Get());
        if(proof)dc->CopyResource(proof->before.Get(),b.target.Get());
        for(auto slot:slots)if(b.images[slot].texture && !(s.sharedMask&(1u<<slot))) {
            mirrors[slot].Copy(dc.Get(),b.images[slot].texture.Get(),s);
        }
        bridge.Upload(dc.Get(),b,s);
        if(!Kick(p,s))return false;
        if(!c.Current())return Fail(s,"world changed",E_ABORT);
        // Full coverage is guaranteed by the verified thread-group
        // layout and t0 dimensions. Only this copy publishes to the host.
        dc->CopyResource(b.target.Get(),returned.host.Get());++s.copies11;
        if(proof) {
            dc->CopyResource(proof->published.Get(),b.target.Get());
            dc->CopyResource(b.target.Get(),proof->before.Get());
        }
        return true;
    }
    // These methods are reached only after rejecting a complete frame.
    // They cannot publish a result, select a program or change an approval.
    bool Drain(Packet& p,Stats& s) noexcept {
        if(!Kick(p,s)){closed=true;return false;}
        LIGHT_HR(done->SetEventOnCompletion(p.serial,nullptr),"audit fence");
        LIGHT_HR(device->GetDeviceRemovedReason(),"audit device");
        return true;
    }
    struct Audit {
        Impl& owner;
        Packet batch;
        ComPtr<ID3D12Resource> readback;
        void* mapped=nullptr;
        explicit Audit(Impl& impl) noexcept:owner(impl){}
        void Unmap() noexcept {
            if(!mapped)return;
            const D3D12_RANGE none{0,0};
            readback->Unmap(0,&none);mapped=nullptr;
        }
        ~Audit() noexcept {Unmap();}
        bool Init(UINT64 bytes,Stats& s) noexcept {
            if(!bytes || bytes>128ull<<20 || !owner.Budget(2*bytes,s))
                return Fail(s,"audit budget",E_OUTOFMEMORY);
            D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_READBACK;
            heap.CreationNodeMask=heap.VisibleNodeMask=1;
            D3D12_RESOURCE_DESC d{};
            d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            d.Width=bytes;d.Height=d.SampleDesc.Count=1;d.DepthOrArraySize=d.MipLevels=1;
            LIGHT_HR(owner.device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&d,dest,nullptr,
                     IID_PPV_ARGS(&readback)),"audit readback");
            LIGHT_HR(owner.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                     IID_PPV_ARGS(&batch.allocator)),"audit allocator");
            return true;
        }
        void Change(ID3D12Resource* input,D3D12_RESOURCE_STATES oldState,D3D12_RESOURCE_STATES next) noexcept {
            D3D12_RESOURCE_BARRIER step{};step.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            step.Transition={input,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,oldState,next};
            batch.list->ResourceBarrier(1,&step);
        }
        bool Begin(ID3D12Resource* input,Stats& s) noexcept {
            Unmap();
            if(batch.list){
                LIGHT_HR(batch.allocator->Reset(),"audit reset allocator");
                LIGHT_HR(batch.list->Reset(batch.allocator.Get(),nullptr),"audit reset");
            } else {
                LIGHT_HR(owner.device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,batch.allocator.Get(),
                         nullptr,IID_PPV_ARGS(&batch.list)),"audit list");
            }
            Change(input,common,src);
            return true;
        }
        bool Finish(ID3D12Resource* input,Stats& s) noexcept {
            Change(input,src,common);
            LIGHT_HR(batch.list->Close(),"audit close");
            if(!owner.Drain(batch,s))return false;
            LIGHT_HR(readback->Map(0,nullptr,&mapped),"audit map");
            return true;
        }
        const BYTE* At(UINT64 offset) const noexcept {return static_cast<const BYTE*>(mapped)+offset;}
        static void Compare(Diagnosis& d,UINT slot,const BYTE* a,const BYTE* b,UINT64 n) noexcept {
            d.inputs|=1u<<slot;d.checkedBytes+=n;
            if(!std::memcmp(a,b,n))return;
            d.badInputs|=1u<<slot;
            for(UINT64 i=0;i<n;++i)d.differentBytes+=a[i]!=b[i];
        }
        bool Buffers(const Bound& b,Diagnosis& d,Stats& s) noexcept {
            auto& x=owner.bridge;
            D3D11_BUFFER_DESC t{};
            t.ByteWidth=x.count*tileBytes;t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            ComPtr<ID3D11Buffer> host;
            LIGHT_HR(owner.graphics->CreateBuffer(&t,nullptr,&host),"audit host buffer");
            if(!Begin(x.packed.Get(),s))return false;
            batch.list->CopyBufferRegion(readback.Get(),0,x.packed.Get(),0,t.ByteWidth);
            const auto each=[&](auto f) {
                for(UINT i=0;i<3;++i)if(b.plan.cb[i].bytes)f(b.plan.cb[i],b.constants11[i].Get(),16+constants[i]);
                for(UINT i=0;i<5;++i)if(b.plan.srv[i].bytes)f(b.plan.srv[i],b.lights[i].Get(),10+i);
            };
            each([&](const Span& range,ID3D11Buffer* in,UINT){
                const D3D11_BOX box{range.src,0,0,range.src+range.bytes,1,1};
                owner.dc->CopySubresourceRegion(host.Get(),0,range.dst,0,0,in,0,&box);
            });
            if(!Finish(x.packed.Get(),s))return false;
            D3D11_MAPPED_SUBRESOURCE data{};
            LIGHT_HR(owner.dc->Map(host.Get(),0,D3D11_MAP_READ,0,&data),"audit host buffer map");
            each([&](const Span& range,ID3D11Buffer*,UINT slot){
                Compare(d,slot,static_cast<const BYTE*>(data.pData)+range.dst,At(range.dst),range.bytes);
            });
            owner.dc->Unmap(host.Get(),0);
            return true;
        }
        bool Images(UINT slot,const Image& image,ID3D12Resource* input,const Command& c,Diagnosis& d,Stats& s) noexcept {
            auto t=image.shape;
            t.ArraySize=1;t.MiscFlags=0;t.BindFlags=0;
            t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;t.Usage=D3D11_USAGE_STAGING;
            ComPtr<ID3D11Texture2D> host;
            LIGHT_HR(owner.graphics->CreateTexture2D(&t,nullptr,&host),"audit host slice");
            const auto shape=input->GetDesc();
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout[15]{};
            UINT64 sizes[15]{};UINT rows[15]{};
            owner.device->GetCopyableFootprints(&shape,0,t.MipLevels,0,layout,rows,sizes,nullptr);
            for(UINT slice=0;slice<image.shape.ArraySize;++slice){
                if(!c.Current())return Fail(s,"world changed",E_ABORT);
                if(!Begin(input,s))return false;
                D3D12_TEXTURE_COPY_LOCATION out{},from{};
                out.pResource=readback.Get();out.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                from.pResource=input;from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                for(UINT m=0;m<t.MipLevels;++m){
                    from.SubresourceIndex=slice*t.MipLevels+m;out.PlacedFootprint=layout[m];
                    batch.list->CopyTextureRegion(&out,0,0,0,&from,nullptr);
                    owner.dc->CopySubresourceRegion(host.Get(),m,0,0,0,image.texture.Get(),from.SubresourceIndex,nullptr);
                }
                if(!Finish(input,s))return false;
                for(UINT m=0;m<t.MipLevels;++m){
                    D3D11_MAPPED_SUBRESOURCE data{};
                    LIGHT_HR(owner.dc->Map(host.Get(),m,D3D11_MAP_READ,0,&data),"audit host slice map");
                    const auto pitch=layout[m].Footprint.RowPitch;
                    if(sizes[m]>data.RowPitch || sizes[m]>pitch) {
                        owner.dc->Unmap(host.Get(),m);return Fail(s,"audit pitch");
                    }
                    for(UINT row=0;row<rows[m];++row)
                        Compare(d,slot,static_cast<const BYTE*>(data.pData)+row*data.RowPitch,
                                At(layout[m].Offset+row*pitch),sizes[m]);
                    owner.dc->Unmap(host.Get(),m);
                }
            }
            return true;
        }
    };
    bool Inputs(const Packet& p,const Bound& b,const Command& c,Diagnosis& d,Stats& s) noexcept {
        // One face at a time bounds readback size even on large shadow and
        // cube arrays. Compare data only, excluding both APIs' row padding.
        Isolation scope(dc.Get(),isolated.Get());
        UINT64 largest=bridge.count*tileBytes;
        for(auto i:slots)if(p.reads[i]){
            const auto shape=p.reads[i]->GetDesc();
            UINT64 bytes=0;
            device->GetCopyableFootprints(&shape,0,shape.MipLevels,0,nullptr,nullptr,nullptr,&bytes);
            if(!bytes || bytes==UINT64_MAX)return Fail(s,"audit footprints");
            largest=(std::max)(largest,bytes);
        }
        Audit check(*this);
        if(!check.Init(largest,s) || !check.Buffers(b,d,s))return false;
        for(auto i:slots)if(p.reads[i] && !check.Images(i,b.images[i],p.reads[i].Get(),c,d,s))return false;
        return true;
    }
    bool Floats(const Packet& p,const Bound& b,const Command& c,Diagnosis& d,Stats& s) noexcept {
        // All three programs declare u0 as a write-only float4. Keep the
        // same instruction stream and read just the divergent channels
        // before half conversion. Never save images or replace a result.
        constexpr auto wide=DXGI_FORMAT_R32G32B32A32_FLOAT;
        const auto n=(std::min)(d.limit,d.halves);
        if(!n || !Budget(UInt64(w)*h*16+(1u<<20),s))return false;
        const auto pos=[](const Difference& v){return D3D11_BOX{v.x,v.y,0,v.x+1,v.y+1,1};};
        {
            D3D11_TEXTURE2D_DESC t{};
            t.Width=w;t.Height=h;t.SampleDesc.Count=t.MipLevels=t.ArraySize=1;
            t.Format=wide;t.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
            ComPtr<ID3D11Texture2D> target,host;
            ComPtr<ID3D11UnorderedAccessView> output;
            LIGHT_HR(graphics->CreateTexture2D(&t,nullptr,&target),"audit float11");
            LIGHT_HR(graphics->CreateUnorderedAccessView(target.Get(),nullptr,&output),"audit float11 UAV");
            t.Width=1;t.Height=n;t.BindFlags=0;t.Usage=D3D11_USAGE_STAGING;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            LIGHT_HR(graphics->CreateTexture2D(&t,nullptr,&host),"audit float11 samples");
            if(!c.Current())return Fail(s,"world changed",E_ABORT);
            dc->CSSetUnorderedAccessViews(0,1,output.GetAddressOf(),nullptr);
            dc->Dispatch(c.x,c.y,c.z);
            coverage::Count(0,coverage::Op::Dispatch,coverage::Path::Proof11);
            dc->CSSetUnorderedAccessViews(0,1,&c.target,nullptr);
            Isolation scope(dc.Get(),isolated.Get());
            for(UINT i=0;i<n;++i) {
                const auto box=pos(d.samples[i]);
                dc->CopySubresourceRegion(host.Get(),0,0,i,0,target.Get(),0,&box);
            }
            D3D11_MAPPED_SUBRESOURCE data{};
            LIGHT_HR(dc->Map(host.Get(),0,D3D11_MAP_READ,0,&data),"audit float11 map");
            for(UINT i=0;i<n;++i) {
                auto& v=d.samples[i];
                std::memcpy(&v.float11,static_cast<BYTE*>(data.pData)+i*data.RowPitch+v.channel*4,4);
            }
            dc->Unmap(host.Get(),0);
        }
        Isolation scope(dc.Get(),isolated.Get());
        auto shape=Description(w,h,wide);shape.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> target;
        if(!Allocate(shape,false,&target,s))return false;
        ID3D12Resource* reads[16]{};
        for(auto i:slots)reads[i]=p.reads[i].Get();
        Packet wideList;s.sharedMask=p.key.mask;
        if(!Record(wideList,b,c,reads,s,target.Get()))return false;
        if(!c.Current())return Fail(s,"world changed",E_ABORT);
        if(!Drain(wideList,s))return false;
        coverage::Count(0,coverage::Op::Dispatch,coverage::Path::Proof12);
        Audit samples(*this);
        if(!samples.Init(n*512,s) || !samples.Begin(target.Get(),s))return false;
        D3D12_TEXTURE_COPY_LOCATION from{},out{};
        from.pResource=target.Get();from.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        out.pResource=samples.readback.Get();out.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        out.PlacedFootprint.Footprint={wide,1,1,1,256};
        for(UINT i=0;i<n;++i) {
            const auto& v=d.samples[i];
            D3D12_BOX box{v.x,v.y,0,v.x+1,v.y+1,1};
            out.PlacedFootprint.Offset=i*512;
            samples.batch.list->CopyTextureRegion(&out,0,0,0,&from,&box);
        }
        if(!samples.Finish(target.Get(),s))return false;
        for(UINT i=0;i<n;++i){
            auto& v=d.samples[i];
            std::memcpy(&v.float12,samples.At(i*512+v.channel*4),4);
        }
        return true;
    }
#include "gpufx_lighting12_observe.inc"
    // A failed proof stays rejected. Replay both programs once on exactly
    // the same inputs, against private destinations only. None of these
    // diagnostic comparisons can replace or promote the primary result.
    bool Diagnose(Packet& p,const Bound& b,const Command& c,Proof& proof,Diagnosis& diag,Stats& s) noexcept {
        if(!c.Current())return Fail(s,"world changed",E_ABORT);
        if(FAILED(graphics->GetDeviceRemovedReason()) || FAILED(device->GetDeviceRemovedReason()))
            return Fail(s,"removed",DXGI_ERROR_DEVICE_REMOVED);
        s.w=w;s.h=h;
        {
            Isolation scope(dc.Get(),isolated.Get());
            if(!proof.Distance(dc.Get(),proof.published.Get(),returned.host.Get(),c,s,diag.published))return false;
        }
        // Release the pre-dispatch snapshot before creating a matching
        // D3D11 UAV. Keep the candidate snapshot for the D3D12 comparison.
        proof.before.Reset();
        if(!Budget(UInt64(w)*h*8,s))return false;
        D3D11_TEXTURE2D_DESC t{};b.target->GetDesc(&t);
        t.MiscFlags=0;
        LIGHT_HR(graphics->CreateTexture2D(&t,nullptr,&proof.before),"diagnostic surface");
        ComPtr<ID3D11UnorderedAccessView> privateView;
        LIGHT_HR(graphics->CreateUnorderedAccessView(proof.before.Get(),nullptr,&privateView),"diagnostic UAV");
        if(!c.Current())return Fail(s,"world changed",E_ABORT);
        dc->CSSetUnorderedAccessViews(0,1,privateView.GetAddressOf(),nullptr);
        dc->Dispatch(c.x,c.y,c.z);
        coverage::Count(0,coverage::Op::Dispatch,coverage::Path::Proof11);
        dc->CSSetUnorderedAccessViews(0,1,&c.target,nullptr);
        Isolation scope(dc.Get(),isolated.Get());
        if(!proof.Distance(dc.Get(),b.target.Get(),proof.before.Get(),c,s,diag.repeat11))return false;
        if(!c.Current())return Fail(s,"world changed",E_ABORT);
        // The first proof has already completed on the GPU. Reuse the
        // very same list and data, without a second upload or publication.
        if(!Kick(p,s)){closed=true;return false;}
        coverage::Count(0,coverage::Op::Dispatch,coverage::Path::Proof12);
        return proof.Distance(dc.Get(),proof.published.Get(),returned.host.Get(),c,s,diag.repeat12) &&
               proof.Distance(dc.Get(),proof.before.Get(),returned.host.Get(),c,s,diag.cross);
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
        if(!approval || approval->rejected)return Fail(s,approval?"rejected":"identity limit",E_FAIL);
        approval->key=b.key;
        Packet* packet=nullptr;
        for(auto& p:packets)if(p.serial<=completed) {
            if(p.Same(b,reads)){packet=&p;s.reused=true;break;}
            if(!packet || p.serial<packet->serial)packet=&p;
        }
        if(!packet)return Fail(s,"busy",DXGI_ERROR_WAS_STILL_DRAWING);
        Proof proof;
        if(!approval->approved) {
            if(!Budget(UInt64(w)*h*16+UInt64(w)*(std::min)(h,stripe)*24,s) ||
               !proof.Prepare(graphics.Get(),s)) {
                approval->rejected=true;return false;
            }
        }
        if(!s.reused && !Record(*packet,b,c,reads,s)) {
            *packet=Packet{};approval->rejected=true;return false;
        }
        if(!c.Current())return Fail(s,"world changed",E_ABORT);
        if(!Submit(*packet,b,c,approval->approved?nullptr:&proof,s)) {
            closed=true;return false;
        }
        if(approval->approved) {
            s.approved=s.committed=true;return true;
        }
        // The original Dispatch sees the original state. A failed proof
        // always leaves its result, not the private candidate, on screen.
        dc->Dispatch(c.x,c.y,c.z);
        s.original=true;++approval->attempts;
        bool compared=false;
        {
            Isolation scope(dc.Get(),isolated.Get());
            compared=proof.Compare(dc.Get(),b.target.Get(),c,s);
        }
        if(!compared) {
            approval->rejected=true;
            if(s.different && s.compared==UInt64(w)*h*8 && c.Current()) {
                Stats scratch;
                auto& diag=s.diagnosis;
                diag.complete=Diagnose(*packet,b,c,proof,diag,scratch);
                if(diag.complete && c.Current()) {
                    proof=Proof{};
                    diag.checkedInputs=Inputs(*packet,b,c,diag,scratch);
                    if(diag.checkedInputs && !diag.badInputs && c.Current())
                        diag.checkedFloats=Floats(*packet,b,c,diag,scratch);
                    if(diag.checkedFloats && c.kind==Program::shadow && c.Current())
                        Inspect(*packet,b,c,diag,scratch);
                }
                diag.failure=scratch.failure;diag.hr=scratch.hr;
            }
        } else if(s.Exact() && c.Current())approval->approved=s.approved=true;
        else {
            Fail(s,s.changed?"world changed":"empty",S_FALSE);
            if(approval->attempts>=3)approval->rejected=true;
        }
        return true;
    }
};

Renderer::Renderer() noexcept=default;
Renderer::~Renderer() noexcept=default;
void Renderer::Reset() noexcept {state_.reset();}
bool Renderer::Run(ID3D11DeviceContext* dc,const Command& command,Stats& stats) noexcept {
    auto& s=stats;s=Stats{};
    if(!dc || !command.Current())return Fail(s,"inactive",E_ABORT);
    ComPtr<ID3D11DeviceContext4> context;
    LIGHT_HR(dc->QueryInterface(IID_PPV_ARGS(&context)),"context4");
    Bound bound;
    if(!bound.Capture(context.Get(),command,s))return false;
    const bool changed=state_ && (state_->owner.Get()!=dc || state_->w!=s.w || state_->h!=s.h ||
                                  state_->bridge.count<s.tiles);
    if(changed && state_->serial && state_->done->GetCompletedValue()<state_->serial)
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
    s.materialOrder=state_->orderMaterial && command.kind==Program::shadow;
    return state_->Execute(bound,command,s);
}
#undef LIGHT_HR
} // namespace crew::lighting12
