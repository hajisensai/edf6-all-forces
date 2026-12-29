// Only the slices visible to this draw travel. Never expose a compressed
// host depth attachment to D3D12 or substitute the current eye's camera Z.
// The single-slice scratch is immediately reused inside the same stream.
struct Shadow {
    Inputs::Streams layout{};
    Texture slice;
    Bridge stack;
    Resource array;
    bool Init(const Inputs::Streams& data,ID3D11Device5* host,ID3D12Device* device,TrailEvidence& e) noexcept {
        if(!data.layers)return true;
        if(array)return (layout.layers==data.layers && layout.shadowWidth==data.shadowWidth &&
            layout.shadowHeight==data.shadowHeight && layout.format==data.format) || Fail(e,"shadow shape changed");
        const auto fmt=DXGI_FORMAT(data.format);
        const UINT64 height=UINT64(data.shadowHeight)*data.layers;
        const UINT64 bytes=UINT64(data.shadowWidth)*height*(fmt==DXGI_FORMAT_R32_FLOAT?4:2);
        if(height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || !bytes || bytes>(UINT64(64)<<20))
            return Fail(e,"shadow size");
        MEMORYSTATUSEX m{};m.dwLength=sizeof(m);
        if(!GlobalMemoryStatusEx(&m) || m.ullAvailPageFile<3*bytes+(UINT64(256)<<20))
            return Fail(e,"shadow budget");
        D3D11_TEXTURE2D_DESC t{};t.Width=data.shadowWidth;t.Height=data.shadowHeight;
        t.ArraySize=t.MipLevels=t.SampleDesc.Count=1;t.Format=fmt;
        HRESULT hr;
        if(FAILED(hr=host->CreateTexture2D(&t,nullptr,&slice)))return Fail(e,"shadow slice",hr);
        t.Height=UINT(height);t.MiscFlags=post12::kSharedFlags;t.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(FAILED(hr=host->CreateTexture2D(&t,nullptr,&stack.host)) || !post12::AttachShared(stack.host.Get()) ||
           !post12::BorrowShared(stack.host.Get(),device,&stack.gpu))return Fail(e,"shadow import",FAILED(hr)?hr:E_NOINTERFACE);
        D3D12_HEAP_PROPERTIES props{};props.Type=D3D12_HEAP_TYPE_DEFAULT;props.CreationNodeMask=props.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC d{};d.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;d.Width=data.shadowWidth;
        d.Height=data.shadowHeight;d.MipLevels=1;d.DepthOrArraySize=UINT16(data.layers);d.SampleDesc.Count=1;
        d.Format=fmt;d.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        if(FAILED(hr=device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&d,D3D12_RESOURCE_STATE_COMMON,
                     nullptr,IID_PPV_ARGS(&array))))return Fail(e,"shadow array",hr);
        layout=data;
        return true;
    }
    void Upload(ID3D11DeviceContext4* dc,const Draw& c,TrailEvidence& e) const noexcept {
        const auto& data=c.material.streams;
        for(UINT i=0;i<data.layers;++i) {
            crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopySubresourceRegion(slice.Get(),0,0,0,0,c.shadow.Get(),i+data.first,nullptr);
            crew::coverage::Host11(crew::coverage::HostStage::trails,dc).CopySubresourceRegion(stack.host.Get(),0,0,i*data.shadowHeight,0,slice.Get(),0,nullptr);
            e.copies11+=2;++e.shadowCopies;
        }
    }
    void Record(ID3D12GraphicsCommandList* list,D3D12_RESOURCE_STATES readable) const noexcept {
        constexpr auto idle=D3D12_RESOURCE_STATE_COMMON;
        Move(list,stack.gpu.Get(),idle,D3D12_RESOURCE_STATE_COPY_SOURCE);
        Move(list,array.Get(),idle,D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION src{},dst{};
        src.pResource=stack.gpu.Get();src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource=array.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        for(UINT i=0;i<layout.layers;++i) {
            const D3D12_BOX area{0,i*layout.shadowHeight,0,layout.shadowWidth,(i+1)*layout.shadowHeight,1};
            dst.SubresourceIndex=i;
            list->CopyTextureRegion(&dst,0,0,0,&src,&area);
        }
        Move(list,stack.gpu.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,idle);
        Move(list,array.Get(),D3D12_RESOURCE_STATE_COPY_DEST,readable);
    }
};
