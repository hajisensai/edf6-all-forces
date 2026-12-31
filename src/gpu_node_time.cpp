#include "gpu_node_time.h"
#pragma warning(push,0)
#include <winternl.h>
#include <d3dkmthk.h>
#pragma warning(pop)
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>

namespace crew::gputime {
namespace {
// gdi32 exports them all; resolved by name so the plugin does not import them for a test switch.
struct Api {
    decltype(&D3DKMTQueryStatistics) statistics=nullptr;
    decltype(&D3DKMTOpenAdapterFromLuid) open=nullptr;
    decltype(&D3DKMTCloseAdapter) close=nullptr;
    decltype(&D3DKMTQueryAdapterInfo) info=nullptr;
    Api() noexcept {
        const HMODULE gdi=GetModuleHandleW(L"gdi32.dll");
        if(!gdi)return;
        const auto get=[gdi](auto& to,const char* name) noexcept {
            to=reinterpret_cast<std::remove_reference_t<decltype(to)>>(reinterpret_cast<void*>(GetProcAddress(gdi,name)));};
        get(statistics,"D3DKMTQueryStatistics");get(open,"D3DKMTOpenAdapterFromLuid");
        get(close,"D3DKMTCloseAdapter");get(info,"D3DKMTQueryAdapterInfo");
    }
};
const Api& Kernel() noexcept {static const Api api;return api;}
}  // namespace

NodeTime::~NodeTime() {
    if(!adapter_ || !Kernel().close)return;
    D3DKMT_CLOSEADAPTER close{adapter_};
    Kernel().close(&close);
}

bool NodeTime::Open(ID3D11Device* device) noexcept {
    if(device==device_)return true;
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    if(FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi))) || FAILED(dxgi->GetAdapter(&adapter)) || FAILED(adapter->GetDesc(&desc)))return false;
    const Api& api=Kernel();
    if(adapter_ && api.close) {
        D3DKMT_CLOSEADAPTER close{adapter_};
        api.close(&close);
    }
    adapter_=0;luid_=desc.AdapterLuid;device_=device;
    D3DKMT_OPENADAPTERFROMLUID open{};
    open.AdapterLuid=luid_;
    if(api.open && api.open(&open)>=0)adapter_=open.hAdapter;
    return true;
}

NodeTime::Reading NodeTime::Read(ID3D11Device* device) noexcept {
    Reading out;
    const Api& api=Kernel();
    if(!device || !api.statistics || !Open(device))return out;
    D3DKMT_QUERYSTATISTICS query{};
    query.Type=D3DKMT_QUERYSTATISTICS_ADAPTER;
    query.AdapterLuid=luid_;
    if(api.statistics(&query)<0)return out;
    out.nodes=(std::min)(static_cast<unsigned>(query.QueryResult.AdapterInformation.NodeCount),kNodes);
    for(unsigned i=0;i<out.nodes;++i) {
        query={};
        query.Type=D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
        query.AdapterLuid=luid_;
        query.hProcess=GetCurrentProcess();
        query.QueryProcessNode.NodeId=i;
        if(api.statistics(&query)<0)continue;
        out.running[i]=static_cast<std::uint64_t>(query.QueryResult.ProcessNodeInformation.RunningTime.QuadPart);
        out.ok=true;
    }
    if(adapter_ && api.info) {
        D3DKMT_NODE_PERFDATA data{};
        D3DKMT_QUERYADAPTERINFO ask{};
        ask.hAdapter=adapter_;ask.Type=KMTQAITYPE_NODEPERFDATA;
        ask.pPrivateDriverData=&data;ask.PrivateDriverDataSize=sizeof(data);
        if(api.info(&ask)>=0) {
            out.mhz=static_cast<unsigned>(data.Frequency/1000000);
            out.maxMhz=static_cast<unsigned>(data.MaxFrequency/1000000);
        }
    }
    return out;
}
}  // namespace crew::gputime
