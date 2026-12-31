// Included in the instance renderer. Geometry and effect sprites use
// different shader tables, but preserve exactly the same texture views,
// slice/mip ranges, allocation budget and BC storage on both devices.
enum class ImageKind { Colour,Environment,Shadow,ViewPosition,ReflectionArray };
struct Images {
    ComPtr<ID3D11Device5> host;
    ComPtr<ID3D11DeviceContext4> dc;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12GraphicsCommandList> list;
    std::vector<Image> images;
    UINT64 textureBytes=0;
    bool imagesFull=false;
    bool Fence(ComPtr<ID3D12Fence>& gpu,ComPtr<ID3D11Fence>& cpu,Evidence& e) noexcept {
        HANDLE handle=nullptr;
        INSTANCE_HR(device->CreateFence(0,D3D12_FENCE_FLAG_SHARED,IID_PPV_ARGS(&gpu)),"fence");
        INSTANCE_HR(device->CreateSharedHandle(gpu.Get(),nullptr,GENERIC_ALL,nullptr,&handle),"share fence");
        const auto hr=host->OpenSharedFence(handle,IID_PPV_ARGS(&cpu));
        CloseHandle(handle);
        INSTANCE_HR(hr,"open fence");
        return true;
    }
    bool Heap(D3D12_DESCRIPTOR_HEAP_TYPE type,UINT count,bool visible,
              ComPtr<ID3D12DescriptorHeap>& out,Evidence& e) noexcept {
        D3D12_DESCRIPTOR_HEAP_DESC desc{};
        desc.Type=type;desc.NumDescriptors=count;
        if(visible)desc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        INSTANCE_HR(device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&out)),"descriptor heap");return true;
    }
    bool Allocate(UINT64 bytes,ComPtr<ID3D12Resource>& result,Evidence& e) noexcept {
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width=bytes;desc.Height=desc.SampleDesc.Count=1;desc.DepthOrArraySize=desc.MipLevels=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        INSTANCE_HR(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,common,nullptr,
                    IID_PPV_ARGS(&result)),"native buffer");return true;
    }
    // Texture transport retains the actual format, mips and SRV range.
    // Where BC sharing is unavailable, each 4x4 block is moved as an
    // integer texel and reconstituted with the device's exact footprints.
    static DXGI_FORMAT Block(DXGI_FORMAT f) noexcept {
        switch(f) {
        case DXGI_FORMAT_BC1_TYPELESS:case DXGI_FORMAT_BC1_UNORM:case DXGI_FORMAT_BC1_UNORM_SRGB:
        case DXGI_FORMAT_BC4_TYPELESS:case DXGI_FORMAT_BC4_UNORM:case DXGI_FORMAT_BC4_SNORM:
            return DXGI_FORMAT_R16G16B16A16_UINT;
        case DXGI_FORMAT_BC2_TYPELESS:case DXGI_FORMAT_BC2_UNORM:case DXGI_FORMAT_BC2_UNORM_SRGB:
        case DXGI_FORMAT_BC3_TYPELESS:case DXGI_FORMAT_BC3_UNORM:case DXGI_FORMAT_BC3_UNORM_SRGB:
        case DXGI_FORMAT_BC5_TYPELESS:case DXGI_FORMAT_BC5_UNORM:case DXGI_FORMAT_BC5_SNORM:
        case DXGI_FORMAT_BC6H_TYPELESS:case DXGI_FORMAT_BC6H_UF16:case DXGI_FORMAT_BC6H_SF16:
        case DXGI_FORMAT_BC7_TYPELESS:case DXGI_FORMAT_BC7_UNORM:case DXGI_FORMAT_BC7_UNORM_SRGB:
            return DXGI_FORMAT_R32G32B32A32_UINT;
        default:return DXGI_FORMAT_UNKNOWN;
        }
    }
    static UINT Blocks(UINT size,UINT mip) noexcept {return (std::max)(1u,((size>>mip)+3)/4);}
    bool ForwardImage(const Material& m,Image& image,bool shadow,Evidence& e) noexcept {
        const auto& d=image.desc;
        const auto& v=m.desc;
        if(shadow) {
            const auto& a=v.Texture2DArray;
            if(v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2DARRAY || v.Format!=DXGI_FORMAT_R32_FLOAT ||
               d.Format!=DXGI_FORMAT_R32_TYPELESS || d.MipLevels!=1 || a.MostDetailedMip || a.MipLevels!=1 ||
               d.BindFlags!=(D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_DEPTH_STENCIL) ||
               !forward::Shadow(a.FirstArraySlice,a.ArraySize,d.ArraySize))
                return Fail(e,"shadow view");
            image.slices=d.ArraySize;e.shadowSlices=a.ArraySize;
            return true;
        }
        const bool array=v.ViewDimension==D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
        if((!array && v.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURECUBE) || d.Width!=d.Height ||
           d.Format!=DXGI_FORMAT_BC6H_UF16 || v.Format!=d.Format || !(d.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE) ||
           d.BindFlags!=D3D11_BIND_SHADER_RESOURCE)return Fail(e,"environment cube");
        const auto first=array?v.TextureCubeArray.First2DArrayFace:0u;
        const auto count=array?v.TextureCubeArray.NumCubes:1u;
        const auto mip=array?v.TextureCubeArray.MostDetailedMip:v.TextureCube.MostDetailedMip;
        const auto levels=array?v.TextureCubeArray.MipLevels:v.TextureCube.MipLevels;
        if(!forward::Cube(first,count,d.ArraySize,mip,levels,d.MipLevels))return Fail(e,"environment range");
        image.first=first;image.slices=e.cubeFaces=6*count;
        return true;
    }
    bool DescribeImage(const Material& m,ImageKind kind,Image& a,Evidence& e) noexcept {
        ComPtr<ID3D11Resource> src11;m.view->GetResource(&src11);
        INSTANCE_HR(src11.As(&a.source),"sampled texture");
        auto& d=a.desc;a.source->GetDesc(&d);
        if(d.SampleDesc.Count!=1 || d.SampleDesc.Quality || !d.MipLevels ||
           d.MipLevels>D3D12_REQ_MIP_LEVELS || (d.Usage!=D3D11_USAGE_DEFAULT && d.Usage!=D3D11_USAGE_IMMUTABLE) ||
           d.CPUAccessFlags || (d.MiscFlags&D3D11_RESOURCE_MISC_RESOURCE_CLAMP))return Fail(e,"material image");
        if(kind==ImageKind::ViewPosition) {
            if(m.desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || d.ArraySize!=1 ||
               d.MipLevels!=1 || m.desc.Texture2D.MostDetailedMip || m.desc.Texture2D.MipLevels!=1 ||
               d.Format!=m.desc.Format || !(d.BindFlags&D3D11_BIND_SHADER_RESOURCE) ||
               (d.Format!=DXGI_FORMAT_R16G16B16A16_FLOAT && d.Format!=DXGI_FORMAT_R32G32B32A32_FLOAT))
                return Fail(e,"effect position image");
        } else if(kind!=ImageKind::Colour) {
            if(kind==ImageKind::ReflectionArray && m.desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURECUBEARRAY)
                return Fail(e,"reflection array view");
            if(!ForwardImage(m,a,kind==ImageKind::Shadow,e))return false;
        } else if(m.desc.ViewDimension!=D3D11_SRV_DIMENSION_TEXTURE2D || d.ArraySize!=1 ||
                  d.BindFlags!=D3D11_BIND_SHADER_RESOURCE || (d.MiscFlags&D3D11_RESOURCE_MISC_TEXTURECUBE))
            return Fail(e,"material view");
        return true;
    }
    bool ReuseImage(Image& a,ImageKind kind) noexcept {
        const auto& d=a.desc;
        if(kind==ImageKind::Colour && post12::BorrowShared(a.source.Get(),device.Get(),&a.copy.gpu))return true;
        if(d.Usage==D3D11_USAGE_IMMUTABLE && !a.first && a.slices==d.ArraySize) {
            if(post12::FindImmutable12(a.source.Get(),device.Get(),d,a.slices,d.Format,&a.copy.gpu)) {
                a.uploaded=true;return true;
            }
            a.cacheImmutable=true;
        }
        a.block=Block(d.Format);
        return false;
    }
    bool Transport(const Image& a,ImageKind kind,D3D11_TEXTURE2D_DESC& link,UINT64& bytes,Evidence& e) noexcept {
        const auto& d=a.desc;
        link=d;link.Usage=D3D11_USAGE_DEFAULT;
        link.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        if(a.block!=DXGI_FORMAT_UNKNOWN) {
            link.Width=Blocks(d.Width,0);link.Height=0;link.MipLevels=1;link.ArraySize=1;link.Format=a.block;
            for(UINT i=0;i<d.MipLevels;++i)link.Height+=Blocks(d.Height,i)*a.slices;
            if(link.Height>D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)return Fail(e,"block extent");
        }
        bytes=UINT64(link.Width)*link.Height*link.ArraySize*
            (a.block==DXGI_FORMAT_UNKNOWN ? (kind==ImageKind::Shadow?4u:16u) : 48u);
        return true;
    }
    struct ImageKey {
        ID3D11Texture2D* source;
        UINT first,slices;
        bool operator==(const ImageKey& b) const noexcept {
            return source==b.source && first==b.first && slices==b.slices;
        }
    };
    static ImageKey KeyOf(const Image& a) noexcept {return {a.source.Get(),a.first,a.slices};}
    bool ImageCost(const Material& m,ImageKind kind,UINT64& bytes,Evidence& e) {
        ImageKey key{};
        return ImageCost(m,kind,bytes,e,key);
    }
    // Return the key as well when summing a draw. The view keeps its source alive.
    bool ImageCost(const Material& m,ImageKind kind,UINT64& bytes,Evidence& e,ImageKey& key) {
        Image a{};
        if(!DescribeImage(m,kind,a,e))return false;
        key=KeyOf(a);
        if(ReuseImage(a,kind)){bytes=0;return true;}
        D3D11_TEXTURE2D_DESC link{};
        return Transport(a,kind,link,bytes,e);
    }
    bool PrepareImage(Material& m,ImageKind kind,Evidence& e) {
        imagesFull=false;
        Image a{};
        if(!DescribeImage(m,kind,a,e))return false;
        const auto key=KeyOf(a);
        for(UINT i=0;i<images.size();++i)if(KeyOf(images[i])==key){m.image=i;return true;}
        if(!e.proof)return Fail(e,"texture generation");
        if(!ReuseImage(a,kind)) {
            const auto& d=a.desc;
            D3D11_TEXTURE2D_DESC link{};UINT64 allowance=0;
            if(!Transport(a,kind,link,allowance,e))return false;
            const auto fit=extra_instances12::FitImage(textureBytes,allowance);
            if(fit!=extra_instances12::BudgetFit::fits) {
                imagesFull=fit==extra_instances12::BudgetFit::evict;
                return Fail(e,"texture allocation budget");
            }
            if(!a.copy.Create(host.Get(),device.Get(),link,e))return false;
            if(a.block!=DXGI_FORMAT_UNKNOWN) {
                a.blocks=std::move(a.copy.gpu);
                D3D12_RESOURCE_DESC native{};native.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                native.Width=d.Width;native.Height=d.Height;native.Format=d.Format;
                native.MipLevels=UINT16(d.MipLevels);native.DepthOrArraySize=UINT16(a.slices);native.SampleDesc.Count=1;
                D3D12_HEAP_PROPERTIES props{};props.Type=D3D12_HEAP_TYPE_DEFAULT;
                props.CreationNodeMask=props.VisibleNodeMask=1;
                INSTANCE_HR(device->CreateCommittedResource(&props,D3D12_HEAP_FLAG_NONE,&native,common,nullptr,
                    IID_PPV_ARGS(&a.copy.gpu)),"BC texture");
                UINT64 bytes=0;
                // Large probe arrays are common in residential scenes.
                // Allocate exactly the live mip/face set on the heap,
                // under the existing image budget, never on the stack.
                a.offsets.resize(d.MipLevels*a.slices);
                device->GetCopyableFootprints(&native,0,d.MipLevels*a.slices,0,a.offsets.data(),nullptr,nullptr,&bytes);
                if(!bytes || bytes==UINT64_MAX || !Allocate(bytes,a.linear,e))return Fail(e,"BC footprint");
            }
            textureBytes+=allowance;
        }
        m.image=UINT(images.size());images.push_back(std::move(a));return true;
    }
    void RefreshImage(Image& a) noexcept {
        if(!a.copy.host || a.uploaded)return;
        if(!a.blocks){crew::coverage::Host11(crew::coverage::HostStage::instances,dc).CopyResource(a.copy.host.Get(),a.source.Get());return;}
        UINT y=0;
        for(UINT slice=0;slice<a.slices;++slice)for(UINT i=0;i<a.desc.MipLevels;++i) {
            const auto index=D3D11CalcSubresource(i,a.first+slice,a.desc.MipLevels);
            crew::coverage::Host11(crew::coverage::HostStage::instances,dc).CopySubresourceRegion(a.copy.host.Get(),0,0,y,0,a.source.Get(),index,nullptr);
            y+=Blocks(a.desc.Height,i);
        }
    }
    void RecordImage(Image& a) noexcept {
        auto* cmd=list.Get();
        if(!a.blocks || a.uploaded){Move(cmd,a.copy.gpu.Get(),common,pixel);return;}
        const auto desc=a.copy.gpu->GetDesc();
        const auto* offsets=a.offsets.data();
        const UINT total=UINT(desc.MipLevels)*a.slices;
        Move(cmd,a.blocks.Get(),common,src);Move(cmd,a.linear.Get(),common,dst);
        D3D12_TEXTURE_COPY_LOCATION tex{},buf{};
        tex.pResource=a.blocks.Get();tex.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        buf.pResource=a.linear.Get();buf.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        UINT y=0;
        for(UINT i=0;i<total;++i) {
            auto& b=buf.PlacedFootprint;
            b=offsets[i];b.Footprint.Format=a.block;
            const UINT mip=i%desc.MipLevels;
            b.Footprint.Width=Blocks(a.desc.Width,mip);b.Footprint.Height=Blocks(a.desc.Height,mip);
            const D3D12_BOX region{0,y,0,b.Footprint.Width,y+b.Footprint.Height,1};
            cmd->CopyTextureRegion(&buf,0,0,0,&tex,&region);y+=b.Footprint.Height;
        }
        Move(cmd,a.blocks.Get(),src,common);Move(cmd,a.linear.Get(),dst,src);
        Move(cmd,a.copy.gpu.Get(),common,dst);tex.pResource=a.copy.gpu.Get();
        for(UINT i=0;i<total;++i) {
            tex.SubresourceIndex=i;buf.PlacedFootprint=offsets[i];
            cmd->CopyTextureRegion(&tex,0,0,0,&buf,nullptr);
        }
        Move(cmd,a.copy.gpu.Get(),dst,pixel);Move(cmd,a.linear.Get(),src,common);
    }

    static void DescribeView(const Material& m,ImageKind kind,D3D12_SHADER_RESOURCE_VIEW_DESC& v) noexcept {
        v.Format=m.desc.Format;
        if(kind==ImageKind::ReflectionArray) {
            const auto& r=m.desc.TextureCubeArray;
            v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
            v.TextureCubeArray={r.MostDetailedMip,r.MipLevels,0,r.NumCubes,0};
        } else if(kind==ImageKind::Environment) {
            // Reflection declares TextureCube, not an array index.
            // The private resource starts at the original view's
            // first face and retains every cube and mip in range.
            const bool array=m.desc.ViewDimension==D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
            v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURECUBE;
            v.TextureCube.MipLevels=array?m.desc.TextureCubeArray.MipLevels:m.desc.TextureCube.MipLevels;
            v.TextureCube.MostDetailedMip=array?m.desc.TextureCubeArray.MostDetailedMip:
                m.desc.TextureCube.MostDetailedMip;
            v.TextureCube.ResourceMinLODClamp=0;
        } else if(kind==ImageKind::Shadow) {
            const auto& shadow=m.desc.Texture2DArray;
            v.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            v.Texture2DArray={shadow.MostDetailedMip,shadow.MipLevels,
                shadow.FirstArraySlice,shadow.ArraySize,0,0};
        } else {
            v.Texture2D.MipLevels=m.desc.Texture2D.MipLevels;
            v.Texture2D.MostDetailedMip=m.desc.Texture2D.MostDetailedMip;
        }
    }
};
