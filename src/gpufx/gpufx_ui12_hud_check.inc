// A visible contribution is an alpha change, or an RGB step larger than
// the permitted single-code difference. Record that fact separately for
// each of the eight original samples and the resolved pixel. If the
// reference is weak or unchanged the candidate must match it exactly.
// Otherwise missing the original change cannot pass the per-code test.
// Three nine-bit masks share a word. This is temporary proof storage.
constexpr char compareSamples[]=R"(
Texture2DMS<float4,8> reference:register(t0);
Texture2DMS<float4,8> candidate:register(t1);
Texture2D<float4> baseline:register(t2);
Texture2D<float4> resolved:register(t3);
RWBuffer<uint> result:register(u0);
uint4 diff(float4 a,float4 b){
 return uint4(abs(round(a*255)-round(b*255)));
}
[numthreads(8,8,1)] void main(uint2 p:SV_DispatchThreadID) {
 uint w,h,s;candidate.GetDimensions(w,h,s);
 if(any(p>=uint2(w,h)) || s!=8)return;
 uint id=p.y*w+p.x,index=12+id/3,shift=(id%3)*9;
#ifdef INITIAL
 uint bits=0;
 [unroll]for(uint i=0;i<8;++i) {
  uint4 v=diff(reference.Load(p,i),candidate.Load(p,i));
  if(any(v.rgb>1)||v.a!=0)bits|=1u<<i;
 }
 uint4 pixel=diff(baseline.Load(int3(p,0)),resolved.Load(int3(p,0)));
 if(any(pixel.rgb>1)||pixel.a!=0)bits|=256;
 InterlockedAdd(result[0],1);
 if(bits) {
  InterlockedOr(result[index],bits<<shift);
  InterlockedAdd(result[1],countbits(bits&255));
  InterlockedAdd(result[2],bits>>8);
 }
#else
 uint marks=(result[index]>>shift)&511;
 uint outside=0,alpha=0,big=0,ds=0,dp=0,rs=0,rp=0;
 [unroll]for(uint j=0;j<=8;++j) {
  uint4 v;
  if(j<8)v=diff(reference.Load(p,min(j,7u)),candidate.Load(p,min(j,7u)));
  else v=diff(baseline.Load(int3(p,0)),resolved.Load(int3(p,0)));
  if(any(v)) {
   uint rgb=max(v.r,max(v.g,v.b));
   big=max(big,rgb);
   bool proven=(marks&(1u<<j))!=0;
   if(!proven)outside++;
   if(v.a!=0)alpha++;
   if(!proven || rgb>1 || v.a!=0){if(j==8)dp=1;else ds++;}
   else {if(j==8)rp=1;else rs++;}
  }
 }
 InterlockedAdd(result[3],1);
 if(ds)InterlockedAdd(result[4],ds);
 if(dp)InterlockedAdd(result[5],dp);
 if(rs)InterlockedAdd(result[6],rs);
 if(rp)InterlockedAdd(result[7],rp);
 if(outside)InterlockedAdd(result[8],outside);
 if(alpha)InterlockedAdd(result[9],alpha);
 if(big)InterlockedMax(result[10],big);
#endif
})";

struct Controls {
    Buffer data,readback;
    ComPtr<ID3D11UnorderedAccessView> results;
    ComPtr<ID3D11ComputeShader> shaders[2];
    static constexpr UINT bytes=12*sizeof(UINT);

    bool Init(ID3D11Device* host,UINT width,UINT height,BatchEvidence& e) noexcept {
        const D3D_SHADER_MACRO initial[]={{"INITIAL","1"},{nullptr,nullptr}};
        for(UINT i=0;i<2;++i) {
            ms::Blob code;
            SampleEvidence status{};
            if(!ms::Compile(compareSamples,"cs_5_0",code,status,i?nullptr:initial))
                return Fail(e,"compare program",status.hr);
            const auto hr=host->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shaders[i]);
            if(FAILED(hr))return Fail(e,"compare shader",hr);
        }
        D3D11_BUFFER_DESC b{};b.ByteWidth=bytes+4*((width*height+2)/3);b.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
        D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        u.Format=DXGI_FORMAT_R32_UINT;u.Buffer.NumElements=b.ByteWidth/4;
        auto hr=host->CreateBuffer(&b,nullptr,&data);
        if(FAILED(hr) || FAILED(hr=host->CreateUnorderedAccessView(data.Get(),&u,&results)))
            return Fail(e,"coverage control",hr);
        b={};b.ByteWidth=bytes;b.Usage=D3D11_USAGE_STAGING;b.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        hr=host->CreateBuffer(&b,nullptr,&readback);
        return SUCCEEDED(hr) || Fail(e,"coverage readback",hr);
    }
    void Compare(const ms::Draw& c,ms::Proof& images,ID3DDeviceContextState* scratch,UINT stage,BatchEvidence& e) noexcept {
        auto* dc=c.dc.Get();
        ms::Isolation scope(dc,scratch);
        if(!stage) {
            const UINT zero[4]{};dc->ClearUnorderedAccessViewUint(results.Get(),zero);
            crew::coverage::Host11(crew::coverage::HostStage::hud,dc).ResolveSubresource(images.resolve[0].Get(),0,c.dest.Get(),0,ms::colour);
        }
        crew::coverage::Host11(crew::coverage::HostStage::hud,dc).ResolveSubresource(images.resolve[1].Get(),0,images.trial.Get(),0,ms::colour);
        ID3D11ShaderResourceView* srv[]={images.inputs[0].Get(),images.inputs[1].Get(),
                                         images.inputs[2].Get(),images.inputs[3].Get()};
        dc->CSSetShader(shaders[stage].Get(),nullptr,0);
        dc->CSSetShaderResources(0,4,srv);
        dc->CSSetUnorderedAccessViews(0,1,results.GetAddressOf(),nullptr);
        dc->Dispatch((c.key.w+7)/8,(c.key.h+7)/8,1);++e.compared;
        dc->ClearState();
        if(stage) {
            const D3D11_BOX box{0,0,0,bytes,1,1};
            crew::coverage::Host11(crew::coverage::HostStage::hud,dc).CopySubresourceRegion(readback.Get(),0,0,0,0,data.Get(),0,&box);
        }
    }
    bool Read(ID3D11DeviceContext* dc,BatchEvidence& e) noexcept {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        auto hr=dc->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped);
        if(FAILED(hr))return Fail(e,"proof readback",hr);
        UINT v[12]{};if(mapped.pData)std::memcpy(v,mapped.pData,sizeof(v));
        dc->Unmap(readback.Get(),0);
        e.pixels=v[3];e.samples=e.pixels*8;e.changed=v[1];e.affected=v[2];
        e.sampleErrors=v[4];e.pixelErrors=v[5];e.roundedSamples=v[6];e.roundedPixels=v[7];
        e.outside=v[8];e.alpha=v[9];e.peakRGB=v[10];
        if(!e.pixels || e.pixels!=e.width*e.height || v[0]!=e.pixels ||
           e.changed>e.samples || e.affected>e.pixels)return Fail(e,"incomplete proof",E_FAIL);
        if(!e.Matches())return Fail(e,"display mismatch",E_FAIL);
        return true;
    }
};
