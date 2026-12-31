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
unsigned depth=0;

struct Format {
    DXGI_FORMAT type=DXGI_FORMAT_UNKNOWN;
    unsigned bytes=0;

    static Format Read(ID3D11Buffer* buffer,ID3D11ShaderResourceView* view) noexcept {
        D3D11_BUFFER_DESC b{};
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};
        buffer->GetDesc(&b);
        view->GetDesc(&v);
        if(v.ViewDimension!=D3D11_SRV_DIMENSION_BUFFER)return {};
        if(b.MiscFlags&D3D11_RESOURCE_MISC_BUFFER_STRUCTURED) {
            if(v.Format!=DXGI_FORMAT_UNKNOWN || !b.StructureByteStride || kPoseBytes%b.StructureByteStride)return {};
            return {v.Format,b.StructureByteStride};
        }
        if(v.Format==DXGI_FORMAT_R32G32B32A32_FLOAT)return {v.Format,16};
        return {};
    }
};

struct PoseRing {
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> views[kCapacity/kAlignment];
    struct Known { ID3D11ShaderResourceView* view; bool matches; };
    Known known[16]{};
    unsigned entries=0;
    Format format;
    std::uint32_t cursor=0;
    bool disabled=false;

    void Select(ID3D11DeviceContext* dc) noexcept {
        if(context.Get()==dc)return;
        ComPtr<ID3D11Device> current;
        dc->GetDevice(&current);
        context=dc;
        if(current.Get()==device.Get())return;
        for(auto& view:views)view.Reset();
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

    bool Accept(ID3D11Buffer* source,ID3D11ShaderResourceView* view) noexcept {
        for(unsigned i=0;i<entries;++i)if(known[i].view==view)return known[i].matches;
        const auto desc=Format::Read(source,view);
        if(!buffer && !Create(desc))return false;
        const bool matches=desc.type==format.type && desc.bytes==format.bytes;
        if(entries<std::size(known))known[entries++]={view,matches};
        return matches;
    }

    ID3D11ShaderResourceView* Write(ID3D11DeviceContext* dc,ID3D11Buffer* source,ID3D11ShaderResourceView* original,
                                    const void* data,unsigned bytes,bool& discard) noexcept {
        Select(dc);
        if(disabled || !Accept(source,original))return nullptr;
        // A failed Map at the wrap must leave the next writer needing DISCARD.
        auto next=cursor;
        const auto slice=Take(next,bytes);
        auto& view=views[slice.offset/kAlignment];
        if(!view) {
            D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.Format=format.type;
            desc.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
            desc.Buffer.FirstElement=slice.offset/format.bytes;
            const auto left=kCapacity-slice.offset;
            desc.Buffer.NumElements=(left<kLimit ? left : kLimit)/format.bytes;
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

void Record(unsigned bytes,bool discard) noexcept {
    static unsigned long long hits=0,stock=0,total=0;
    static unsigned discards=0;
    const auto now=GetTickCount64();
    static auto start=now;
    if(bytes)++hits;
    else ++stock;
    total+=bytes;
    if(discard)++discards;
    if(now-start<5000)return;
    Log("POSES ring=%llu stock=%llu kb=%.1f discards=%u",hits,stock,double(total)/1024.0,discards);
    hits=stock=total=discards=0;
    start=now;
}

void* __fastcall Poses(void* target,void* ctx,int first,int count,const void* data) noexcept {
    // The original upload unconditionally dereferences target, holder and buffer.
    auto* holder=At<void*>(target,0x20);
    const auto& cfg=Cfg();
    if(ready && cfg.scenePoses==1 && depth && first==0 && count>0 && unsigned(count)<=kLimit/kPoseBytes) {
        if(auto* original=At<ID3D11ShaderResourceView*>(holder,8)) {
            const unsigned bytes=unsigned(count)*kPoseBytes;
            bool discard=false;
            if(auto* view=ring.Write(At<ID3D11DeviceContext*>(ctx,8),At<ID3D11Buffer*>(holder,0),original,data,bytes,discard)) {
                if(cfg.debug)Record(bytes,discard);
                return view;
            }
        }
    }
    upload(target,ctx,first,count,data);
    if(cfg.debug)Record(0,false);
    return At<void*>(holder,8);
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
