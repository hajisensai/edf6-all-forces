// Included in namespace ms. The experimental one-list path keeps the
// original 8x rasterization. An equal pixel takes one word. If even one
// sample differs, keep all eight raw words and set the corresponding bit.
// The game shader has no discard, SV_Coverage, SV_SampleIndex, sample
// interpolation, depth, blending or alpha-to-coverage. Only pixels crossed
// by a primitive edge can contain different samples. Each of two triangles
// clipped by seven homogeneous planes produces at most eight triangles.
// A convex triangle crosses each internal grid line at most twice. Allow
// 2*(W+H) cells per resulting triangle, plus 128 endpoint cells. Never
// apply this bound to unknown code, a changed primitive count or geometry.
constexpr char compactExport[]=R"(
Texture2DMS<float4,8> tile:register(t0);
RWByteAddressBuffer info:register(u1);
cbuffer Bounds:register(b3){uint pitch,rows,records,maximum;}
uint pack(float4 c) {
 uint4 q=uint4(round(saturate(c)*255));
 return q.r|(q.g<<8)|(q.b<<16)|(q.a<<24);
}
uint main(float4 pos:SV_Position):SV_Target {
 uint2 pixel=uint2(pos.xy);
 pixel.y-=rows;
 uint2 at=uint2(pixel.x,pixel.y&255);
 uint4 a=uint4(pack(tile.Load(at,0)),pack(tile.Load(at,1)),pack(tile.Load(at,2)),pack(tile.Load(at,3)));
 uint4 b=uint4(pack(tile.Load(at,4)),pack(tile.Load(at,5)),pack(tile.Load(at,6)),pack(tile.Load(at,7)));
 if(!any(pixel)){info.Store(8,rows);info.Store(12,pitch);}
 if(all(a==a.x)&&all(b==a.x))return a.x;
 uint idx;
 info.InterlockedAdd(0,1,idx);
 if(idx>=maximum) {info.InterlockedOr(4,1);return 0;}
 uint pointer=records+idx*8;
 uint mask=pitch+pixel.y*(pitch>>5)+(pixel.x>>5);
 info.InterlockedOr(mask*4,1u<<(pixel.x&31));
 info.Store4(pointer*4,a);info.Store4(pointer*4+16,b);
 return pointer;
})";
constexpr char compactImport[]=R"(
Texture2D<uint> data:register(t0);
float4 main(float4 pos:SV_Position,uint sampleId:SV_SampleIndex):SV_Target {
 uint2 p=uint2(pos.xy);
 uint pitch,height;data.GetDimensions(pitch,height);
 uint offset=data.Load(int3(2,0,0));
 uint selector=data.Load(int3((p.y&31)*(pitch>>5)+(p.x>>5),1+(p.y>>5),0));
 uint value=data.Load(int3(p.x,p.y+offset,0));
 if(selector&(1u<<(p.x&31))) {
   uint addr=value+sampleId;
   value=data.Load(int3(addr%pitch,addr/pitch,0));
 }
 return float4(value&255,(value>>8)&255,(value>>16)&255,value>>24)/255.0;
})";
static_assert(bandRows==256);

struct Batch {
    UINT pitch=0,metaRows=0,records=0,maximum=0;
    ComPtr<ID3D12DescriptorHeap> local;
    Resource additional;
    bool Enabled() const noexcept {return pitch!=0;}
    void Plan(UINT w,UINT h) noexcept {
        pitch=(std::max)(512u,(w+63)&~63u);
        maximum=(std::min)(w*h,32*(w+h)+128);
        records=(1+(h+31)/32)*pitch;
        metaRows=(records+8*maximum+pitch-1)/pitch;
    }
    UINT64 LogicalBytes(UINT w,UINT h,UINT n) const noexcept {
        return Enabled()?UINT64(w)*n*32+UINT64(pitch)*(h+2*metaRows)*4:UINT64(w)*n*64;
    }
    bool Create(ID3D12Device* device,ID3D12DescriptorHeap* views,SampleEvidence& e) noexcept {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type=D3D12_HEAP_TYPE_DEFAULT;hp.CreationNodeMask=hp.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;d.Width=UINT64(pitch)*metaRows*4;
        d.Height=d.DepthOrArraySize=d.MipLevels=1;d.SampleDesc.Count=1;d.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        d.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        auto hr=device->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,
                                                nullptr,IID_PPV_ARGS(&additional));
        if(FAILED(hr))return Fail(e,"sample exceptions",hr);
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;heap.NumDescriptors=1;
        hr=device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&local));
        if(FAILED(hr))return Fail(e,"sample counter heap",hr);
        D3D12_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format=DXGI_FORMAT_R32_TYPELESS;u.ViewDimension=D3D12_UAV_DIMENSION_BUFFER;
        u.Buffer.Flags=D3D12_BUFFER_UAV_FLAG_RAW;u.Buffer.NumElements=pitch*metaRows;
        auto gpuView=views->GetCPUDescriptorHandleForHeapStart();
        gpuView.ptr+=2*device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device->CreateUnorderedAccessView(additional.Get(),nullptr,&u,gpuView);
        device->CreateUnorderedAccessView(additional.Get(),nullptr,&u,local->GetCPUDescriptorHandleForHeapStart());
        return true;
    }
    void Begin(ID3D12GraphicsCommandList* list,ID3D12Device* device,D3D12_GPU_DESCRIPTOR_HANDLE slot) noexcept {
        slot.ptr+=device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        const UINT zero[4]{};
        list->ClearUnorderedAccessViewUint(slot,local->GetCPUDescriptorHandleForHeapStart(),additional.Get(),zero,0,nullptr);
        D3D12_RESOURCE_BARRIER order{};
        order.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;order.UAV={additional.Get()};list->ResourceBarrier(1,&order);
        const UINT params[]={pitch,metaRows,records,maximum};
        list->SetGraphicsRoot32BitConstants(5,4,params,0);
        list->SetGraphicsRootUnorderedAccessView(6,additional->GetGPUVirtualAddress());
    }
    void Copy(ID3D12GraphicsCommandList* list,ID3D12Resource* carrierTexture) noexcept {
        D3D12_TEXTURE_COPY_LOCATION from{},to{};
        from.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;from.pResource=additional.Get();
        from.PlacedFootprint.Footprint={DXGI_FORMAT_R32_UINT,pitch,metaRows,1,pitch*4};
        to.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;to.pResource=carrierTexture;
        list->CopyTextureRegion(&to,0,0,0,&from,nullptr);
    }
    bool Validate(ID3D11Device* host,ID3D11DeviceContext* dc,ID3D11Texture2D* texture,SampleEvidence& e) noexcept {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=4;d.Height=d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=DXGI_FORMAT_R32_UINT;
        d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        Texture header;
        auto hr=host->CreateTexture2D(&d,nullptr,&header);
        if(FAILED(hr))return Fail(e,"sample header",hr);
        const D3D11_BOX region{0,0,0,4,1,1};crew::coverage::Host11(crew::coverage::HostStage::msaa,dc).CopySubresourceRegion(header.Get(),0,0,0,0,texture,0,&region);
        D3D11_MAPPED_SUBRESOURCE view{};
        if(FAILED(hr=dc->Map(header.Get(),0,D3D11_MAP_READ,0,&view)))return Fail(e,"sample header read",hr);
        UINT data[4]{};
        if(view.pData)std::memcpy(data,view.pData,sizeof(data));
        dc->Unmap(header.Get(),0);
        e.exceptions=data[0];e.overflow=data[1];
        if(data[0]>maximum || data[1] || data[2]!=metaRows || data[3]!=pitch)
            return Fail(e,"sample exception count",E_FAIL);
        return true;
    }
};
