// No game code is executed. With a DLL path, read just the original
// compute programs from its PE data and compare DX11 to native DX12.
#include "gpufx/gpufx_post12.h"
#include "gpufx/dx12_device.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

namespace {
using namespace crew::post12;
using Microsoft::WRL::ComPtr;
int failures=0;
#define CHECK(x) do {if(!(x)){std::printf("FAIL line %d: %s\n",__LINE__,#x);++failures;}} while(0)
#define HR(x) do {const HRESULT hr_=(x);if(FAILED(hr_)){std::printf("FAIL line %d: %s %08lX\n",__LINE__,#x,hr_);return false;}} while(0)
constexpr auto hdr=DXGI_FORMAT_R16G16B16A16_FLOAT;
constexpr Settings fixture{{{.5f,.25f,4.f,.7f},{1.f,.25f,5.f,.4f}},8.f,{.5f,.7f,.08f,1.f}};

// Optional per-process diagnostics. Enable before either device exists,
// keep the D3D12 queue across renderer resets, and do not filter messages.
struct Validation {
    ComPtr<ID3D11InfoQueue> eleven;
    ComPtr<ID3D12InfoQueue> twelve;
    unsigned warnings=0,errors=0;
    bool Enable(bool gpu) {
        const auto get=crew::dx12::Entry<decltype(&D3D12GetDebugInterface)>(Runtime12(),"D3D12GetDebugInterface");
        if(!get)return false;
        ComPtr<ID3D12Debug> control;
        HR(get(IID_PPV_ARGS(&control)));
        control->EnableDebugLayer();
        if(gpu) {
            ComPtr<ID3D12Debug1> extended;
            HR(control.As(&extended));
            extended->SetEnableGPUBasedValidation(TRUE);
        }
        return true;
    }
    bool Attach(ID3D11Device* host) {
        const auto create=crew::dx12::Entry<decltype(&D3D12CreateDevice)>(Runtime12(),"D3D12CreateDevice");
        if(!create)return false;
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<ID3D12Device> device;
        HR(host->QueryInterface(IID_PPV_ARGS(&eleven)));
        HR(host->QueryInterface(IID_PPV_ARGS(&dxgi)));
        HR(dxgi->GetAdapter(&adapter));
        HR(create(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)));
        HR(device.As(&twelve));
        return true;
    }
    template<class Message,class Queue>
    bool Inspect(Queue* queue,const char* label) {
        const auto count=queue->GetNumStoredMessages();
        const auto lost=queue->GetNumMessagesDiscardedByMessageCountLimit();
        if(lost)std::printf("%s dropped %llu diagnostics\n",label,lost);
        for(UINT64 i=0;i<count;++i) {
            SIZE_T length=0;
            HR(queue->GetMessage(i,nullptr,&length));
            if(length<sizeof(Message))return false;
            std::vector<unsigned char> data(length);
            auto* m=reinterpret_cast<Message*>(data.data());
            HR(queue->GetMessage(i,m,&length));
            const auto severity=unsigned(m->Severity);
            if(severity>unsigned(D3D12_MESSAGE_SEVERITY_WARNING))continue;
            if(severity==unsigned(D3D12_MESSAGE_SEVERITY_WARNING))++warnings;
            else ++errors;
            std::printf("%s message %u: %s\n",label,unsigned(m->ID),m->pDescription);
        }
        return !lost;
    }
    bool Finish(ID3D11DeviceContext* dc,bool gpu) {
        dc->ClearState();dc->Flush();
        const bool a=Inspect<D3D11_MESSAGE>(eleven.Get(),"DX11");
        const bool b=Inspect<D3D12_MESSAGE>(twelve.Get(),"DX12");
        std::printf("post12 validation gpu=%d warnings=%u errors=%u\n",gpu,warnings,errors);
        return a && b && !warnings && !errors;
    }
};

struct Original {
    Programs code;
    std::vector<unsigned char> bytes[kKernels];
    bool Open(const char* path) {
        std::ifstream f(path,std::ios::binary);
        if(!f)return false;
        auto get=[&](std::size_t start,void* target,std::size_t length) {
            return bool(f.seekg(std::streamoff(start)).read(static_cast<char*>(target),std::streamsize(length)));
        };
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS64 nt{};
        if(!get(0,&dos,sizeof(dos)) || dos.e_magic!=IMAGE_DOS_SIGNATURE || dos.e_lfanew<=0 ||
           !get(dos.e_lfanew,&nt,sizeof(nt)) || nt.Signature!=IMAGE_NT_SIGNATURE ||
           nt.FileHeader.TimeDateStamp!=0x678CCB46 || nt.FileHeader.NumberOfSections>96 ||
           nt.OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC)return false;
        for(unsigned i=0;i<nt.FileHeader.NumberOfSections;++i) {
            IMAGE_SECTION_HEADER sec{};
            if(!get(std::size_t(dos.e_lfanew)+sizeof(nt)+i*sizeof(sec),&sec,sizeof(sec)))return false;
            for(unsigned k=0;k<kKernels;++k) {
                const auto loc=locations[k];
                if(loc.rva<sec.VirtualAddress || loc.rva+loc.length>std::size_t(sec.VirtualAddress)+sec.SizeOfRawData)continue;
                bytes[k].resize(loc.length);
                if(!get(std::size_t(sec.PointerToRawData)+loc.rva-sec.VirtualAddress,bytes[k].data(),loc.length))return false;
                code.bytes[k]=bytes[k].data();
            }
        }
        return code.Valid();
    }
};
void Plans() {
    Plan plan{};
    CHECK(!plan.Build(0,100,0,0,nullptr));
    CHECK(!ScratchExtent(Image::result,3840,2160,1920,1080).Bytes());
    CHECK(ScratchExtent(Image::a,3840,2160,1920,1080).Bytes()==16588800);
    CHECK(ScratchExtent(Image::b,3840,2160,1920,1080).Bytes()==4147200);
    const auto a=ScratchExtent(Image::a,1007,573,503,286);
    const auto b=ScratchExtent(Image::b,1007,573,503,286);
    CHECK(a.width==503 && a.height==286 && b.width==252 && b.height==144);
    for(auto id:{Image::bloom0,Image::bloom1}) {
        const auto bloom=ScratchExtent(id,1007,573,700,320);
        CHECK(bloom.width==700 && bloom.height==320);
    }
    CHECK(plan.Build(3840,2160,0,0,nullptr) && plan.count==1 && plan.steps[0].kernel==Kernel::plain);
    CHECK(!plan.Build(3840,2160,128,128,&fixture));
    CHECK(plan.Build(3840,2160,1920,1080,&fixture) && plan.count==15);
    constexpr Kernel expected[]={Kernel::halve,Kernel::halve,Kernel::halve,Kernel::highPass,Kernel::blur,Kernel::blur,
        Kernel::reduce,Kernel::highPass,Kernel::blur,Kernel::blur,Kernel::crop,Kernel::reduce,Kernel::reduce,
        Kernel::adapt,Kernel::combine};
    constexpr unsigned groups[][2]={{120,68},{60,34},{30,17},{30,17},{30,17},{30,17},{8,5},{8,5},{8,5},{8,5},
                                    {4,3},{1,1},{1,1},{1,1},{240,135}};
    for(unsigned i=0;i<15;++i) {
        const auto& pass=plan.steps[i];
        CHECK(pass.kernel==expected[i] && pass.x==groups[i][0] && pass.y==groups[i][1]);
        for(auto src:pass.src)CHECK(src!=pass.dst);
    }
    const unsigned crop[]={30,16,60,33};
    CHECK(!std::memcmp(plan.steps[10].b2,crop,sizeof(crop)));
    CHECK(plan.steps[13].src[0]==Image::a && plan.steps[14].src[3]==Image::exposure);
    for(unsigned pass:{4u,5u,8u,9u}) {
        float sum=0;
        for(int j=0;j<15;++j) {
            int xy[2]{};float weight=0;
            const auto* tap=plan.steps[pass].b2+j*16;
            std::memcpy(xy,tap,8);std::memcpy(&weight,tap+8,4);
            CHECK(xy[pass%2]==(j<8 ? j : 7-j) && !xy[1-pass%2] && weight>0.f);
            sum+=weight;
        }
        CHECK(std::abs(sum-1.f)<1.e-6f);
    }
    CHECK(plan.Build(16384,16384,8192,8192,&fixture) && plan.count==16);
    CHECK(plan.Build(320,180,160,90,&fixture) && plan.count==14);
    auto bad=fixture;bad.bloom[0].fade=0;
    CHECK(!plan.Build(320,180,160,90,&bad));
    Programs empty{};
    CHECK(!empty.Valid());
}

struct Asset {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> read;
    ComPtr<ID3D11UnorderedAccessView> write;
    unsigned element=0;
    static constexpr UINT guard[4]={0x7fc01020,0x87654321,0x3f800000,0xfeed1234};
    bool Texture(ID3D11Device* device,UINT w,UINT h,DXGI_FORMAT format,bool shared=false) {
        D3D11_TEXTURE2D_DESC d{};
        d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;d.Format=format;d.SampleDesc.Count=1;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        if(shared) {
            d.BindFlags|=D3D11_BIND_RENDER_TARGET;
            d.MiscFlags=D3D11_RESOURCE_MISC_SHARED|D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
        }
        HR(device->CreateTexture2D(&d,nullptr,&texture));
        HR(device->CreateShaderResourceView(texture.Get(),nullptr,&read));
        HR(device->CreateUnorderedAccessView(texture.Get(),nullptr,&write));
        return !shared || AttachShared(texture.Get());
    }
    bool Exposure(ID3D11Device* device,unsigned first=0) {
        if(first>2)return false;
        element=first;
        const float initial=first ? .375f : 1.25f;
        UINT payload[4]{};
        std::memcpy(payload,guard,sizeof(payload));
        std::memcpy(payload+element,&initial,sizeof(initial));
        const D3D11_SUBRESOURCE_DATA data{payload,0,0};
        D3D11_BUFFER_DESC b{};b.ByteWidth=4;b.StructureByteStride=4;
        if(element)b.ByteWidth=sizeof(payload);
        b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        b.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        HR(device->CreateBuffer(&b,&data,&buffer));
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;srv.BufferEx.NumElements=1;
        D3D11_UNORDERED_ACCESS_VIEW_DESC uav{};uav.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;uav.Buffer.NumElements=1;
        srv.BufferEx.FirstElement=uav.Buffer.FirstElement=element;
        if(element==2)srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
        HR(device->CreateShaderResourceView(buffer.Get(),&srv,&read));
        HR(device->CreateUnorderedAccessView(buffer.Get(),&uav,&write));
        return true;
    }
};
struct Fixture {
    ID3D11Device* device;
    ID3D11DeviceContext* dc;
    unsigned w,h,sw,sh;
    DXGI_FORMAT format;
    bool sharing=false;
    Asset images[kImages],output,exposure;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11ComputeShader> shaders[kKernels];
    ComPtr<ID3D11Buffer> constants,values;
    ComPtr<ID3D11Texture2D> staging;
    std::vector<std::uint16_t> pixels;
    Fixture(ID3D11Device* d,ID3D11DeviceContext* c,unsigned width,unsigned height,DXGI_FORMAT fmt,bool split=false)
        :device(d),dc(c),w(width),h(height),sw(split ? width : width/2),sh(height/2),format(fmt),pixels(w*h*4){}
    bool Init(const Programs& code,bool direct=false) {
        sharing=direct;
        for(unsigned i=0;i<kKernels;++i)
            HR(device->CreateComputeShader(code.bytes[i],locations[i].length,nullptr,&shaders[i]));
        if(!images[unsigned(Image::scene)].Texture(device,w,h,hdr,sharing) ||
           !images[unsigned(Image::result)].Texture(device,w,h,format) ||
           !images[unsigned(Image::exposure)].Exposure(device) ||
           !output.Texture(device,w,h,format,sharing && format==hdr) || !exposure.Exposure(device))return false;
        // Match the host's ordinary, non-shared DX11 scratch factory.
        // Sharing the reference CS destinations would exercise a second,
        // unrelated simultaneous-access UAV on D3D11On12.
        for(auto id:{Image::a,Image::b,Image::bloom0,Image::bloom1})
            if(!images[unsigned(id)].Texture(device,sw,sh,hdr))return false;
        D3D11_SAMPLER_DESC s{};
        s.AddressU=s.AddressV=s.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        s.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;s.MaxLOD=D3D11_FLOAT32_MAX;s.MaxAnisotropy=1;s.ComparisonFunc=D3D11_COMPARISON_ALWAYS;
        HR(device->CreateSamplerState(&s,&sampler));
        D3D11_BUFFER_DESC b{};b.ByteWidth=256;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        HR(device->CreateBuffer(&b,nullptr,&constants));
        b.ByteWidth=16;b.BindFlags=0;b.Usage=D3D11_USAGE_STAGING;b.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        HR(device->CreateBuffer(&b,nullptr,&values));
        D3D11_TEXTURE2D_DESC d{};output.texture->GetDesc(&d);
        d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        HR(device->CreateTexture2D(&d,nullptr,&staging));
        return true;
    }
    void Fill(unsigned iteration) {
        for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
            auto* p=pixels.data()+4*(y*w+x);
            p[0]=std::uint16_t(0x3000+((x*23+iteration*547)%0x1200));
            p[1]=std::uint16_t(0x3600+((y*19+iteration*719)%0xb00));
            p[2]=std::uint16_t(0x3800+((x+y+iteration*31)%0x600));
            // Plain copies alpha, whereas the final bloom pass writes one.
            p[3]=std::uint16_t(0x3000+((x*3+y*5+iteration*11)%0xc00));
        }
        dc->UpdateSubresource(images[unsigned(Image::scene)].texture.Get(),0,nullptr,pixels.data(),w*8,0);
    }
    void Reference(const Plan& plan) {
        dc->ClearState();
        dc->CSSetSamplers(0,1,sampler.GetAddressOf());
        dc->CSSetConstantBuffers(2,1,constants.GetAddressOf());
        for(unsigned i=0;i<plan.count;++i) {
            const auto& d=plan.steps[i];
            dc->UpdateSubresource(constants.Get(),0,nullptr,d.b2,0,0);
            ID3D11ShaderResourceView* views[4]{};
            for(unsigned j=0;j<4;++j)if(d.src[j]!=Image::none)views[j]=images[unsigned(d.src[j])].read.Get();
            dc->CSSetShaderResources(0,4,views);
            dc->CSSetUnorderedAccessViews(0,1,images[unsigned(d.dst)].write.GetAddressOf(),nullptr);
            dc->CSSetShader(shaders[unsigned(d.kernel)].Get(),nullptr,0);
            dc->Dispatch(d.x,d.y,1);
            ID3D11ShaderResourceView* empty[4]{};
            ID3D11UnorderedAccessView* noOutput=nullptr;
            dc->CSSetShaderResources(0,4,empty);
            dc->CSSetUnorderedAccessViews(0,1,&noOutput,nullptr);
        }
        dc->ClearState();
    }
    bool Read(Asset& dst,Asset& adaptation,std::vector<unsigned char>& out,float& value) {
        dc->CopyResource(staging.Get(),dst.texture.Get());
        dc->CopySubresourceRegion(values.Get(),0,0,0,0,adaptation.buffer.Get(),0,nullptr);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        HR(dc->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped));
        const unsigned bytes=(format==hdr ? 8 : 4)*w;
        out.resize(bytes*h);
        for(unsigned y=0;y<h;++y)
            std::memcpy(out.data()+y*bytes,static_cast<unsigned char*>(mapped.pData)+y*mapped.RowPitch,bytes);
        dc->Unmap(staging.Get(),0);
        HR(dc->Map(values.Get(),0,D3D11_MAP_READ,0,&mapped));
        const auto* words=static_cast<const UINT*>(mapped.pData);
        std::memcpy(&value,words+adaptation.element,4);
        if(adaptation.element)for(UINT i=0;i<4;++i)
            if(i!=adaptation.element)CHECK(words[i]==Asset::guard[i]);
        dc->Unmap(values.Get(),0);
        return true;
    }
    void Share(Frame& frame) {
        frame.useShared=sharing;
        if(sharing)for(unsigned i=0;i<4;++i)frame.scratch[i]=images[unsigned(Image::a)+i].texture.Get();
    }
    bool Test(Renderer& renderer,const Programs& code,bool full) {
        Frame frame{};
        Share(frame);
        frame.scene=images[unsigned(Image::scene)].read.Get();frame.result=output.write.Get();
        auto settings=fixture;
        if(full) {
            frame.settings=&settings;
            frame.sampler=sampler.Get();frame.exposureIn=exposure.read.Get();frame.exposureOut=exposure.write.Get();
            frame.scratchWidth=sw;frame.scratchHeight=sh;
        }
        Stats stats{};
        auto invalid=frame;invalid.result=nullptr;
        CHECK(!renderer.Run(dc,code,invalid,stats) && !stats.dispatches && !stats.draws && stats.failure);
        if(full) {
            invalid=frame;
            invalid.exposureOut=images[unsigned(Image::exposure)].write.Get();
            CHECK(!renderer.Run(dc,code,invalid,stats) && !stats.exposureExports && !stats.exposureImports && stats.failure);
            ComPtr<ID3D11Predicate> predicate;
            const D3D11_QUERY_DESC desc{D3D11_QUERY_OCCLUSION_PREDICATE,0};
            HR(device->CreatePredicate(&desc,&predicate));
            dc->Begin(predicate.Get());dc->End(predicate.Get());
            dc->SetPredication(predicate.Get(),TRUE);
            CHECK(!renderer.Run(dc,code,frame,stats) && !stats.exposureExports && !stats.exposureImports && stats.failure);
            dc->SetPredication(nullptr,FALSE);
        }
        if(sharing && full) {
            auto duplicate=frame;duplicate.scratch[1]=duplicate.scratch[0];
            CHECK(!renderer.Run(dc,code,duplicate,stats) && !stats.dispatches && !stats.draws && stats.failure);
            duplicate=frame;
            duplicate.scratch[0]=images[unsigned(Image::scene)].texture.Get();
            CHECK(!renderer.Run(dc,code,duplicate,stats) && !stats.dispatches && !stats.draws && stats.failure);
        }
        const bool rotate=sharing && format==hdr && w==640;
        Asset otherScene,otherOutput,otherScratch,following;
        Asset otherExposure,otherReference,consumer;
        ComPtr<ID3D11Query> workload;
        const D3D11_QUERY_DESC query{D3D11_QUERY_PIPELINE_STATISTICS,0};
        HR(device->CreateQuery(&query,&workload));
        if(full && !consumer.Texture(device,w,h,format))return false;
        if(full && rotate && (!otherExposure.Exposure(device,2) || !otherReference.Exposure(device,1)))return false;
        if(sharing && format==hdr && !following.Texture(device,w,h,hdr))return false;
        if(rotate && (!otherScene.Texture(device,w,h,hdr,true) || !otherOutput.Texture(device,w,h,hdr,true) ||
                      !otherScratch.Texture(device,sw,sh,hdr)))return false;
        const unsigned frames=rotate ? 6u : 4u;
        for(unsigned iteration=0;iteration<frames;++iteration) {
            // On ring wrap, switch to a different camera's same-sized
            // resources, then switch back. Stale descriptors must never win.
            if(iteration>=4) {
                std::swap(otherScene,images[unsigned(Image::scene)]);
                std::swap(otherScratch,images[unsigned(Image::bloom0)]);
                std::swap(otherOutput,output);
                if(full) {
                    std::swap(otherExposure,exposure);
                    std::swap(otherReference,images[unsigned(Image::exposure)]);
                    frame.exposureIn=exposure.read.Get();frame.exposureOut=exposure.write.Get();
                    D3D11_UNORDERED_ACCESS_VIEW_DESC offset{};frame.exposureOut->GetDesc(&offset);
                    if(exposure.element) {
                        offset.Buffer.FirstElement=1;
                        ComPtr<ID3D11UnorderedAccessView> different;
                        HR(device->CreateUnorderedAccessView(exposure.buffer.Get(),&offset,&different));
                        invalid=frame;invalid.exposureOut=different.Get();
                        CHECK(!renderer.Run(dc,code,invalid,stats) && !stats.exposureExports && !stats.exposureImports);
                    }
                }
                frame.scene=images[unsigned(Image::scene)].read.Get();frame.result=output.write.Get();
                Share(frame);
            }
            Plan plan{};
            settings.bloom[0].brightness=.3f+.2f*iteration;
            CHECK(plan.Build(w,h,sw,sh,frame.settings));
            Fill(iteration);
            Reference(plan);
            // The caller reconciles the game's cache only after success.
            dc->CSSetConstantBuffers(2,1,constants.GetAddressOf());
            if(full)dc->CSSetShaderResources(3,1,&frame.exposureIn);
            dc->Begin(workload.Get());
            const bool submitted=renderer.Run(dc,code,frame,stats);
            dc->End(workload.Get());
            if(!submitted) {
                std::printf("post refused %s %08lX\n",stats.failure ? stats.failure : "unknown",stats.error);return false;
            }
            CHECK(stats.dispatches+1==plan.count && stats.draws==1 && !stats.failure);
            CHECK(stats.exposureExports==unsigned(full) && stats.exposureImports==unsigned(full));
            CHECK(stats.width==w && stats.height==h);
            CHECK(stats.directInputs==unsigned(sharing) && stats.directOutputs==unsigned(sharing && format==hdr));
            CHECK(!stats.directScratch && stats.privateScratch==(full ? 4u : 0u));
            const auto pixels12=2ull*sw*sh+1ull*(std::min)(sw,(w+1)/2)*(std::min)(sh,(h+1)/2)
                +1ull*((w+3)/4)*((h+3)/4);
            CHECK(stats.scratchBytes==(full ? pixels12*8 : 0u));
            if(full)CHECK(!std::memcmp(stats.finalConstants,plan.steps[plan.count-1].b2,64));
            ComPtr<ID3D11Buffer> before;dc->CSGetConstantBuffers(2,1,&before);
            CHECK(before.Get()==constants.Get());
            if(full) {
                // Consume the original t3 immediately, before a readback
                // or flush can mask a stale copy or a broken interop wait.
                ComPtr<ID3D11ShaderResourceView> restored;dc->CSGetShaderResources(3,1,&restored);
                CHECK(restored.Get()==frame.exposureIn);
                const auto& last=plan.steps[plan.count-1];
                ID3D11ShaderResourceView* views[3]{};
                for(unsigned i=0;i<3;++i)views[i]=images[unsigned(last.src[i])].read.Get();
                dc->CSSetShaderResources(0,3,views);
                dc->CSSetSamplers(0,1,sampler.GetAddressOf());
                dc->CSSetShader(shaders[unsigned(Kernel::combine)].Get(),nullptr,0);
                dc->CSSetUnorderedAccessViews(0,1,consumer.write.GetAddressOf(),nullptr);
                dc->Dispatch(last.x,last.y,1);
                dc->ClearState();
            }
            if(following.texture) {
                // Read the exact result as the next native shader would.
                // No intervening flush, copy, map or CPU fence may hide
                // stale resource state via a staging operation.
                dc->CSSetShader(shaders[unsigned(Kernel::plain)].Get(),nullptr,0);
                dc->CSSetShaderResources(0,1,output.read.GetAddressOf());
                dc->CSSetUnorderedAccessViews(0,1,following.write.GetAddressOf(),nullptr);
                dc->Dispatch((w+15)/16,(h+15)/16,1);
                dc->ClearState();
            }
            if(iteration+1==frames)renderer.Reset();
            std::vector<unsigned char> expected,actual;
            float reference=0,value=0;
            if(!Read(images[unsigned(Image::result)],images[unsigned(Image::exposure)],expected,reference) ||
               !Read(output,exposure,actual,value))return false;
            D3D11_QUERY_DATA_PIPELINE_STATISTICS work{};
            CHECK(dc->GetData(workload.Get(),&work,sizeof(work),0)==S_OK);
            CHECK(!work.IAVertices && !work.IAPrimitives && !work.VSInvocations && !work.PSInvocations &&
                  !work.HSInvocations && !work.DSInvocations && !work.GSInvocations && !work.CSInvocations);
            unsigned changed=0,delta=0;
            for(std::size_t i=0;i<actual.size();i+=format==hdr ? 2 : 1) {
                const auto channel=[&](const std::vector<unsigned char>& v){
                    return int(v[i])+(format==hdr ? int(v[i+1])*256 : 0);
                };
                const auto error=unsigned(std::abs(channel(actual)-channel(expected)));
                if(error)++changed;
                delta=(std::max)(delta,error);
            }
            std::printf("%ux%u fmt=%u dispatch=%u draw=%u frame=%u exposure=%.8g/%.8g changed=%u max=%u\n",
                        w,h,unsigned(format),stats.dispatches,stats.draws,iteration,reference,value,changed,delta);
            CHECK(std::any_of(expected.begin(),expected.end(),[](unsigned char b){return b!=0;}));
            CHECK(std::isfinite(reference) && reference>0.f && (full ? reference!=1.25f : reference==1.25f));
            CHECK(!std::memcmp(&value,&reference,sizeof(value)) && actual==expected);
            if(full) {
                if(!Read(consumer,exposure,actual,value))return false;
                CHECK(!std::memcmp(&value,&reference,sizeof(value)) && actual==expected);
            }
            if(following.texture) {
                if(!Read(following,exposure,actual,value))return false;
                CHECK(!std::memcmp(&value,&reference,sizeof(value)) && actual==expected);
            }
        }
        dc->ClearState();
        return true;
    }
    // GPU timestamps span both interop fences. No staging, shader creation
    // or query polling in the window. Four invocations wrap the upload ring.
    bool Timing(Renderer& renderer,const Programs& code) {
        Fill(0);
        Frame frame{};
        Share(frame);
        frame.scene=images[unsigned(Image::scene)].read.Get();frame.result=output.write.Get();
        frame.settings=&fixture;frame.sampler=sampler.Get();
        frame.exposureIn=exposure.read.Get();frame.exposureOut=exposure.write.Get();
        frame.scratchWidth=sw;frame.scratchHeight=sh;
        ComPtr<ID3D11Query> period,begin,end;
        D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
        HR(device->CreateQuery(&q,&period));
        q.Query=D3D11_QUERY_TIMESTAMP;
        HR(device->CreateQuery(&q,&begin));HR(device->CreateQuery(&q,&end));
        auto fetch=[&](ID3D11Query* query,void* target,UINT length) {
            for(int i=0;i<5000;++i) {
                const auto hr=dc->GetData(query,target,length,0);
                if(hr!=S_FALSE)return hr==S_OK;
                Sleep(1);
            }
            return false;
        };
        std::vector<double> gpu[2],cpu[2];
        LARGE_INTEGER frequency{};QueryPerformanceFrequency(&frequency);
        constexpr unsigned count=4;
        for(unsigned sample=0;sample<36;++sample) {
            const unsigned mode=sample%4==1 || sample%4==2;
            dc->Begin(period.Get());dc->End(begin.Get());
            LARGE_INTEGER a{},b{};QueryPerformanceCounter(&a);
            for(unsigned i=0;i<count;++i) {
                if(mode) {
                    Stats stats{};
                    if(!renderer.Run(dc,code,frame,stats) || stats.draws!=1 || stats.directScratch ||
                       stats.privateScratch!=4 || (sharing && (stats.directInputs!=1 || stats.directOutputs!=1)))return false;
                } else {
                    Plan plan{};
                    if(!plan.Build(w,h,sw,sh,&fixture))return false;
                    Reference(plan);
                }
            }
            QueryPerformanceCounter(&b);
            dc->End(end.Get());dc->End(period.Get());dc->Flush();
            UINT64 first=0,last=0;
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT stamp{};
            if(!fetch(period.Get(),&stamp,sizeof(stamp)) || !fetch(begin.Get(),&first,sizeof(first)) ||
               !fetch(end.Get(),&last,sizeof(last)))return false;
            if(sample<4 || stamp.Disjoint || !stamp.Frequency || last<first)continue;
            gpu[mode].push_back(1000.*double(last-first)/(double(stamp.Frequency)*count));
            cpu[mode].push_back(1000.*double(b.QuadPart-a.QuadPart)/(double(frequency.QuadPart)*count));
        }
        auto median=[](std::vector<double>& v){std::sort(v.begin(),v.end());return v[v.size()/2];};
        for(unsigned mode=0;mode<2;++mode) {
            if(gpu[mode].empty())return false;
            std::printf("%ux%u post %s samples=%zu GPU=%.4f ms CPU=%.4f ms\n",
                        w,h,mode ? "DX12" : "DX11",gpu[mode].size(),median(gpu[mode]),median(cpu[mode]));
        }
        return true;
    }
};
}

int main(int argc,char** argv) {
    Plans();
    if(argc==1){std::printf("post12 plan failures=%d\n",failures);return failures ? 1 : 0;}
    bool sharing=false,timing=false,fourK=false,odd=false,all=false,debug=false,gpu=false,invalid=argc<3;
    for(int i=3;i<argc;++i) {
        if(!std::strcmp(argv[i],"--shared"))sharing=true;
        else if(!std::strcmp(argv[i],"--4k"))fourK=true;
        else if(!std::strcmp(argv[i],"--odd"))odd=true;
        else if(!std::strcmp(argv[i],"--all-formats"))all=true;
        else if(!std::strcmp(argv[i],"--timing"))timing=true;
        else if(!std::strcmp(argv[i],"--sdk"))debug=true;
        else if(!std::strcmp(argv[i],"--gbv")){debug=true;gpu=true;}
        else invalid=true;
    }
    if(invalid || (timing && (odd || all || debug)) || (fourK && odd) ||
       (std::strcmp(argv[1],"--hardware") && std::strcmp(argv[1],"--warp") && std::strcmp(argv[1],"--on12"))) {
        std::printf("usage: gpufx_post12_test [--hardware|--warp|--on12 path-to-EDF.dll "
                    "[--4k|--odd|--timing] [--shared] [--all-formats] [--sdk|--gbv]]\n");return 2;
    }
    Original original;
    if(!original.Open(argv[2])){std::printf("post12: expected local Steam 17055427 shader data\n");return 3;}
    Validation layers;
    if(debug && !layers.Enable(gpu)){std::printf("post12: debug layer unavailable\n");return 5;}
    const unsigned flags=debug ? D3D11_CREATE_DEVICE_DEBUG : 0u;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    D3D_FEATURE_LEVEL level{},want=D3D_FEATURE_LEVEL_11_0;
    if(!std::strcmp(argv[1],"--on12")) {
        if(FAILED(crew::dx12::Device(nullptr,flags,&want,1,&device,&level,&dc)))return debug ? 5 : 77;
    } else {
        const auto driver=!std::strcmp(argv[1],"--warp") ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
        if(FAILED(D3D11CreateDevice(nullptr,driver,nullptr,flags,&want,1,D3D11_SDK_VERSION,&device,&level,&dc)))
            return debug ? 5 : 77;
    }
    if(debug && !layers.Attach(device.Get()))return 5;
    Renderer renderer;
    if(timing) {
        Fixture t(device.Get(),dc.Get(),3840,2160,hdr);
        return !failures && t.Init(original.code,sharing) && t.Timing(renderer,original.code) ? 0 : 4;
    }
    for(auto format:{hdr,DXGI_FORMAT_R8G8B8A8_UNORM,DXGI_FORMAT_R10G10B10A2_UNORM,DXGI_FORMAT_R11G11B10_FLOAT}) {
        if(!all && format!=hdr && format!=DXGI_FORMAT_R8G8B8A8_UNORM)continue;
        Fixture t(device.Get(),dc.Get(),fourK ? 3840u : odd ? 1007u : 640u,fourK ? 2160u : odd ? 573u : 360u,format);
        if(!t.Init(original.code,sharing) || !t.Test(renderer,original.code,false) || !t.Test(renderer,original.code,true)) {
            ++failures;break;
        }
    }
    if(all && !failures) {
        // A half-width camera still samples the full physical bloom
        // allocation. Its reduction images may use only the active area.
        Fixture split(device.Get(),dc.Get(),640,360,hdr,true);
        if(!split.Init(original.code,sharing) || !split.Test(renderer,original.code,true))++failures;
    }
    renderer.Reset();
    if(debug && !layers.Finish(dc.Get(),gpu))++failures;
    std::printf("post12 failures=%d\n",failures);
    return failures ? 1 : 0;
}
