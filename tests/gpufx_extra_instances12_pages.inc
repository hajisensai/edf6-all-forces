// No game data or draw required. Exercise both sides of the vertical
// scratch-page boundary and the first short transfer after growth.
bool CheckPages() {
    using namespace crew::extra_instances12::transport;
    ComPtr<ID3D11Device> base;
    ComPtr<ID3D11DeviceContext> immediate;
    D3D_FEATURE_LEVEL level{};
    HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,
                         nullptr,0,D3D11_SDK_VERSION,&base,&level,&immediate));
    ComPtr<ID3D11Device5> host;ComPtr<ID3D11DeviceContext4> dc;
    HR(base.As(&host));HR(immediate.As(&dc));
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    HR(crew::dx12::Hub::Acquire(base.Get(),device,queue));
    ComPtr<ID3D12Fence> inbound,completed;
    ComPtr<ID3D11Fence> ready;
    HANDLE eventHandle=nullptr;
    HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&inbound)));
    HR(device->CreateSharedHandle(inbound.Get(),nullptr,GENERIC_ALL,nullptr,&eventHandle));
    const auto status=host->OpenSharedFence(eventHandle,IID_PPV_ARGS(&ready));
    CloseHandle(eventHandle);HR(status);
    HR(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&completed)));
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
    HR(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&allocator)));
    HR(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,allocator.Get(),nullptr,IID_PPV_ARGS(&commands)));
    HR(commands->Close());
    D3D12_RESOURCE_DESC desc{};
    desc.Width=page+2*tile;desc.Height=desc.DepthOrArraySize=desc.MipLevels=1;
    desc.SampleDesc.Count=1;desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_READBACK;
    heap.CreationNodeMask=heap.VisibleNodeMask=1;
    ComPtr<ID3D12Resource> readback;
    HR(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,
                                       nullptr,IID_PPV_ARGS(&readback)));
    const auto change=[](ID3D12GraphicsCommandList* list,ID3D12Resource* resource,
                          D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER b{};b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition={resource,D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,before,after};list->ResourceBarrier(1,&b);
    };
    Atlas atlas;
    UINT64 serial=0;
    for(UINT size:{1u,tile+3u,page-1,page,page+4,page+tile+4,tile-1,1u}) {
        ++serial;
        HR(atlas.Ensure(host.Get(),dc.Get(),device.Get(),size));
        const UINT bytes=atlas.current.Bytes();
        CHECK(bytes==Layout(size).Bytes() && bytes<=desc.Width);
        std::vector<UINT> payload(atlas.capacity.Bytes()/4);
        for(UINT i=0;i<payload.size();++i)
            payload[i]=(i*0x9E3779B9u+(i>>9))^(UINT(serial)*0x92EBC97Bu);
        dc->UpdateSubresource(atlas.raw.Get(),0,nullptr,payload.data(),0,0);
        atlas.Upload(dc.Get());
        HR(dc->Signal(ready.Get(),serial));dc->Flush();
        HR(allocator->Reset());HR(commands->Reset(allocator.Get(),nullptr));
        atlas.Import(commands.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,change);
        commands->CopyBufferRegion(readback.Get(),0,atlas.geometry.Get(),0,bytes);
        change(commands.Get(),atlas.geometry.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_COMMON);
        HR(commands->Close());
        HR(queue->Wait(inbound.Get(),serial));
        ID3D12CommandList* lists[]={commands.Get()};queue->ExecuteCommandLists(1,lists);
        HR(queue->Signal(completed.Get(),serial));
        HR(completed->SetEventOnCompletion(serial,nullptr));
        CHECK(completed->GetCompletedValue()==serial);
        void* actual=nullptr;
        const D3D12_RANGE input{0,bytes},none{0,0};
        HR(readback->Map(0,&input,&actual));
        const bool correct=!std::memcmp(actual,payload.data(),bytes);
        readback->Unmap(0,&none);
        std::printf("instance copy-only request=%u bytes=%u pages=%u correct=%d\n",size,bytes,atlas.current.Pages(),correct);
        CHECK(correct);
    }
    return true;
}
