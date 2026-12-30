// The standard non-indexed HDR/D32 mask can check all colour and depth
// bits on the GPU. Neither application attachment needs an SRV or a shared
// handle. Compare two successive copies against the private D3D12 output,
// retaining only (pixels, colour-byte differences, depth-byte differences).
constexpr char maskCheckProgram[]=R"(
Texture2D<uint4> hostColour:register(t0);
Texture2D<uint4> trialColour:register(t1);
Texture2D<uint> hostDepth:register(t2);
Texture2D<uint> trialDepth:register(t3);
RWBuffer<uint> result:register(u0);
groupshared uint total,changed,depth;
uint bytes(uint d) {
 d|=d>>4;d|=d>>2;d|=d>>1;
 return countbits(d&0x01010101);
}
[numthreads(8,8,1)] void main(uint2 at:SV_DispatchThreadID,uint id:SV_GroupIndex) {
 if(!id){total=0;changed=0;depth=0;}
 GroupMemoryBarrierWithGroupSync();
 uint w,h;hostColour.GetDimensions(w,h);
 if(all(at<uint2(w,h))) {
  int3 p=int3(at,0);
  uint4 q=hostColour.Load(p)^trialColour.Load(p);
  uint z=hostDepth.Load(p)^trialDepth.Load(p);
  uint c=bytes(q.r|(q.g<<16))+bytes(q.b|(q.a<<16));
  InterlockedAdd(total,1);
  if(c)InterlockedAdd(changed,c);
  if(z)InterlockedAdd(depth,bytes(z));
 }
 GroupMemoryBarrierWithGroupSync();
 if(!id){InterlockedAdd(result[0],total);InterlockedAdd(result[1],changed);InterlockedAdd(result[2],depth);}
})";
struct MaskCheck {
    static bool Reserve(UINT width,UINT height,UINT surfaces) noexcept {
        MEMORYSTATUSEX memory{sizeof(MEMORYSTATUSEX)};
        return !GlobalMemoryStatusEx(&memory) ||
               memory.ullAvailPageFile>=UINT64(width)*height*12*surfaces+(UINT64(128)<<20);
    }
    Texture colour,z;
    ComPtr<ID3D11ShaderResourceView> inputs[4];
    ComPtr<ID3D11ComputeShader> program;
    ComPtr<ID3DDeviceContextState> isolated;
    ComPtr<ID3D11Buffer> counts,staging;
    ComPtr<ID3D11UnorderedAccessView> output;
    bool Views(ID3D11Device5* d,ID3D11Texture2D* candidate,Texture& host,UINT first,DXGI_FORMAT view) noexcept {
        D3D11_TEXTURE2D_DESC shape{};candidate->GetDesc(&shape);
        shape.MiscFlags=0;shape.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Format=view;srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
        return SUCCEEDED(d->CreateTexture2D(&shape,nullptr,&host)) &&
               SUCCEEDED(d->CreateShaderResourceView(host.Get(),&srv,&inputs[first])) &&
               SUCCEEDED(d->CreateShaderResourceView(candidate,&srv,&inputs[first+1]));
    }
    bool Init(ID3D11Device5* d,ID3D11Texture2D* candidate,ID3D11Texture2D* depth) noexcept {
        D3D11_TEXTURE2D_DESC shape{};candidate->GetDesc(&shape);
        if(shape.Format!=DXGI_FORMAT_R16G16B16A16_TYPELESS)return false;
        ComPtr<ID3DBlob> bytes;
        const auto level=d->GetFeatureLevel();
        const UINT flags=(d->GetCreationFlags()&D3D11_CREATE_DEVICE_SINGLETHREADED) ?
            D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED:0;
        if(FAILED(D3DCompile(maskCheckProgram,sizeof(maskCheckProgram)-1,"ui12 mask",nullptr,nullptr,"main","cs_5_0",
                            D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&bytes,nullptr)) ||
           FAILED(d->CreateComputeShader(bytes->GetBufferPointer(),bytes->GetBufferSize(),nullptr,&program)) ||
           FAILED(d->CreateDeviceContextState(flags,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device1),nullptr,&isolated)) ||
           !Views(d,candidate,colour,0,DXGI_FORMAT_R16G16B16A16_UINT) ||
           !Views(d,depth,z,2,DXGI_FORMAT_R32_UINT))return false;
        D3D11_BUFFER_DESC b{};b.ByteWidth=16;b.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};
        u.Format=DXGI_FORMAT_R32_UINT;u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;u.Buffer.NumElements=4;
        if(FAILED(d->CreateBuffer(&b,nullptr,&counts)) || FAILED(d->CreateUnorderedAccessView(counts.Get(),&u,&output)))
            return false;
        b.ByteWidth=32;b.BindFlags=0;b.Usage=D3D11_USAGE_STAGING;b.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        return SUCCEEDED(d->CreateBuffer(&b,nullptr,&staging));
    }
    void Compare(ID3D11DeviceContext4* dc,const Command& c,Evidence& e,UINT after) noexcept {
        ComPtr<ID3DDeviceContextState> previous;
        dc->SwapDeviceContextState(isolated.Get(),&previous);
        dc->ClearState();
        crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(colour.Get(),c.colour.Get());
        crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopyResource(z.Get(),c.depth.Get());
        const UINT zero[4]{};
        dc->ClearUnorderedAccessViewUint(output.Get(),zero);
        ID3D11ShaderResourceView* images[]={inputs[0].Get(),inputs[1].Get(),inputs[2].Get(),inputs[3].Get()};
        dc->CSSetShader(program.Get(),nullptr,0);dc->CSSetShaderResources(0,4,images);
        dc->CSSetUnorderedAccessViews(0,1,output.GetAddressOf(),nullptr);
        dc->Dispatch((e.width+7)/8,(e.height+7)/8,1);++e.comparisons;
        dc->ClearState();
        crew::coverage::Host11(crew::coverage::HostStage::ui,dc).CopySubresourceRegion(staging.Get(),0,after*16,0,0,counts.Get(),0,nullptr);
        dc->SwapDeviceContextState(previous.Get(),nullptr);
    }
    bool Read(ID3D11DeviceContext4* dc,Evidence& e) noexcept {
        D3D11_MAPPED_SUBRESOURCE view{};
        if(FAILED(dc->Map(staging.Get(),0,D3D11_MAP_READ,0,&view)))return false;
        UINT raw[8]{};if(view.pData)std::memcpy(raw,view.pData,sizeof(raw));dc->Unmap(staging.Get(),0);
        const UINT64 pixels=UINT64(e.width)*e.height;
        if(raw[0]!=pixels || raw[4]!=pixels || raw[1]>pixels*8 || raw[2]>pixels*4 ||
           raw[5]>pixels*8 || raw[6]>pixels*4)return false;
        e.bytes=pixels*12;e.different=UINT64(raw[5])+raw[6];
        // Candidate-vs-before equals actual-vs-before only if every byte of
        // the candidate equals the stock result. Never claim coverage otherwise.
        if(!e.different){e.changed=raw[1];e.changedZ=raw[2];}
        return true;
    }
};
