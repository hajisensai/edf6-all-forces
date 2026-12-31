#include "map_poses.h"
#include "map_poses_logic.h"
#include "view_events.h"
#include "../config.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../plugin_log.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <cstring>
#include <iterator>

namespace crew::scenedraw {
namespace {
using Microsoft::WRL::ComPtr;
using namespace mapposes;
using UploadFn=void(__fastcall*)(void*,void*,int,int,const void*);
constexpr unsigned kCall=0x175D83,kUpload=0x1116A10,kPoseBytes=32,kLimit=64*1024;
constexpr unsigned char kNops[]={0x0F,0x1F,0x84,0x00,0,0,0,0, 0x0F,0x1F,0x44,0,0};
UploadFn upload=nullptr;
bool ready=false;
// Only the render thread receives world-view edges. Workers can call Poses during that view.
thread_local unsigned depth=0;

struct Format {
    DXGI_FORMAT type=DXGI_FORMAT_UNKNOWN;
    unsigned bytes=0;
    D3D11_SRV_DIMENSION dimension=D3D11_SRV_DIMENSION_UNKNOWN;

    static Format Read(const D3D11_BUFFER_DESC& b,const D3D11_SHADER_RESOURCE_VIEW_DESC& v) noexcept {
        if(v.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER &&
           !(v.ViewDimension==D3D11_SRV_DIMENSION_BUFFEREX && v.BufferEx.Flags==0))return {};
        if(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) {
            if(v.Format!=DXGI_FORMAT_UNKNOWN || !b.StructureByteStride || kPoseBytes%b.StructureByteStride)return {};
            return {v.Format,b.StructureByteStride,v.ViewDimension};
        }
        if(v.Format==DXGI_FORMAT_R32G32B32A32_FLOAT)return {v.Format,16,v.ViewDimension};
        return {};
    }
};

struct PoseRing {
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> views[2][kCapacity/kAlignment];
    struct Known { ID3D11ShaderResourceView* view; D3D11_SRV_DIMENSION dimension; };
    Known known[16]{};
    unsigned entries=0;
    Format format;
    std::uint32_t cursor=0;
    bool disabled=false;
    bool announced=false;

    void Select(ID3D11DeviceContext* dc) noexcept {
        if(context.Get()==dc)return;
        ComPtr<ID3D11Device> current;
        dc->GetDevice(&current);
        context=dc;
        if(current.Get()==device.Get())return;
        for(auto& group:views)for(auto& view:group)view.Reset();
        buffer.Reset();
        device=current;
        entries=cursor=0;
        disabled=false;
    }

    bool Disable(const char* reason) noexcept {
        Log("POSES stock: %s",reason);
        disabled=true;
        return false;
    }

    bool Create(Format source) noexcept {
        if(!source.bytes)return Disable("unsupported pose buffer or view");
        D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
        if(FAILED(device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS,&options,sizeof(options))) ||
           !options.MapNoOverwriteOnDynamicBufferSRV)return Disable("no MapNoOverwriteOnDynamicBufferSRV");
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=kCapacity;
        desc.Usage=D3D11_USAGE_DYNAMIC;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        desc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        if(source.type==DXGI_FORMAT_UNKNOWN) {
            desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            desc.StructureByteStride=source.bytes;
        }
        if(FAILED(device->CreateBuffer(&desc,nullptr,&buffer)))return Disable("CreateBuffer failed");
        format=source;
        return true;
    }

    D3D11_SRV_DIMENSION Accept(ID3D11Buffer* source,ID3D11ShaderResourceView* view) noexcept {
        for(unsigned i=0;i<entries;++i)if(known[i].view==view)return known[i].dimension;
        D3D11_BUFFER_DESC b{};
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        source->GetDesc(&b);
        view->GetDesc(&v);
        const auto desc=Format::Read(b,v);
        if(!buffer && !Create(desc))return D3D11_SRV_DIMENSION_UNKNOWN;
        const bool matches=desc.type==format.type && desc.bytes==format.bytes;
        const auto dimension=matches ? desc.dimension : D3D11_SRV_DIMENSION_UNKNOWN;
        if(entries<std::size(known))known[entries++]={view,dimension};
        return dimension;
    }

    ID3D11ShaderResourceView* Write(ID3D11DeviceContext* dc,ID3D11Buffer* source,ID3D11ShaderResourceView* original,
                                    const void* data,unsigned bytes,bool& discard) noexcept {
        Select(dc);
        if(disabled)return nullptr;
        const auto dimension=Accept(source,original);
        if(dimension==D3D11_SRV_DIMENSION_UNKNOWN)return nullptr;
        // A failed Map at the wrap must leave the next writer needing DISCARD.
        auto next=cursor;
        const auto slice=Take(next,bytes);
        const bool ex=dimension==D3D11_SRV_DIMENSION_BUFFEREX;
        auto& view=views[ex ? 1 : 0][slice.offset/kAlignment];
        if(!view) {
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.Format=format.type;
            desc.ViewDimension=dimension;
            const auto first=slice.offset/format.bytes;
            const auto left=kCapacity-slice.offset;
            const auto count=(left<kLimit ? left : kLimit)/format.bytes;
            if(ex) {
                desc.BufferEx.FirstElement=first;
                desc.BufferEx.NumElements=count;
                desc.BufferEx.Flags=0;
            } else {
                desc.Buffer.FirstElement=first;
                desc.Buffer.NumElements=count;
            }
            if(FAILED(device->CreateShaderResourceView(buffer.Get(),&desc,&view))) {
                Disable("CreateShaderResourceView failed");
                return nullptr;
            }
        }
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const auto mode=slice.discard ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE;
        if(FAILED(dc->Map(buffer.Get(),0,mode,0,&mapped))) {
            if(FAILED(device->GetDeviceRemovedReason()))Disable("device lost");
            return nullptr;
        }
        std::memcpy(static_cast<unsigned char*>(mapped.pData)+slice.offset,data,bytes);
        dc->Unmap(buffer.Get(),0);
        cursor=next;
        discard=slice.discard;
        if(!announced) {
            announced=true;
            Log("POSES ring active dimension=%u stride=%u",unsigned(dimension),format.bytes);
        }
        return view.Get();
    }
};
PoseRing ring;

void ViewEdge(void*,unsigned char*,bool begin) noexcept {
    if(begin) {
        ++depth;
        ring.entries=0;
    } else --depth;
}

struct PoseStats {
    unsigned long long hits=0,stock=0,total=0;
    unsigned discards=0;
};
PoseStats stats;

void Record(unsigned bytes,bool discard) noexcept {
    const auto now=GetTickCount64();
    static auto start=now;
    if(bytes)++stats.hits;
    else ++stats.stock;
    stats.total+=bytes;
    if(discard)++stats.discards;
    if(now-start<5000)return;
    Log("POSES ring=%llu stock=%llu kb=%.1f discards=%u",stats.hits,stats.stock,double(stats.total)/1024.0,stats.discards);
    stats={};
    start=now;
}

void* __fastcall Poses(void* target,void* ctx,int first,int count,const void* data) noexcept {
    // The original upload unconditionally dereferences target, holder and buffer.
    auto* holder=At<void*>(target,0x20);
    const auto stock=[&]() noexcept {
        upload(target,ctx,first,count,data);
        return At<void*>(holder,8);
    };
    if(!depth)return stock();
    const auto& cfg=Cfg();
    if(ready && cfg.scenePoses==1 && first==0 && count>0 && unsigned(count)<=kLimit/kPoseBytes) {
        auto* dc=At<ID3D11DeviceContext*>(ctx,8);
        if(dc->GetType()!=D3D11_DEVICE_CONTEXT_IMMEDIATE)return stock();
        if(auto* original=At<ID3D11ShaderResourceView*>(holder,8)) {
            const unsigned bytes=unsigned(count)*kPoseBytes;
            bool discard=false;
            if(auto* view=ring.Write(dc,At<ID3D11Buffer*>(holder,0),original,data,bytes,discard)) {
                if(cfg.debug)Record(bytes,discard);
                return view;
            }
        }
    }
    auto* view=stock();
    if(cfg.debug)Record(0,false);
    return view;
}

bool MatchesSite(const unsigned char* site) noexcept {
    std::uint32_t hash=2166136261u;
    for(std::size_t i=0;i<5+sizeof(kNops);++i)hash=(hash^site[i])*16777619u;
    return hash==0xA36EAAF0u;
}
}

void InstallMapPoses() noexcept {
    if(upload)return;
    auto* site=image+kCall;
    unsigned char original[5+sizeof(kNops)];
    std::memcpy(original,site,sizeof(original));
    if(!MatchesSite(original)){Log("POSES stock: site mismatch");return;}
    if(!AddViewEdge(ViewEdge)){Log("POSES stock: no view edge slot");return;}
    upload=reinterpret_cast<UploadFn>(image+kUpload);
    bool changed=false;
    if(!edf::RedirectCall(image+kCall,image+kUpload,reinterpret_cast<void*>(&Poses),changed)) {
        Log("POSES stock: redirect failed");
        return;
    }
    // Until the reload is gone, the caller ignores our return value and needs the original upload.
    ready=edf::PatchCode(site+5,original+5,kNops,sizeof(kNops));
    if(!ready)Log("POSES stock: view patch failed");
}
}
