// Real Direct3D 11 (WARP) run of the GPU particle renderer (src/gpufx/gpufx_gpu.cpp): the shaders compile, a lit smoke
// card lands where the projection puts it, scene depth in front hides it, depth just behind softens it, the target's
// alpha and every native binding survive the draw, a stock-texture batch draws with its own texture, and the efs
// trails draw through the stock trail shaders' pipeline (blends, compares, batching, order against cards).
#include "mech_worm.h"
namespace crew::worm {
bool showTestWorm=false, submitted=false;
bool Active() noexcept {return showTestWorm;}
void Snapshot(Frame& f) noexcept {
    f.count=1;
    f.list[0]={{.3f,0,0,0},{0,.3f,0,0},{0,0,.3f,0},{-3,0,-12,1},Head};
}
void Drawn() noexcept {submitted=true;}
}
#include "gpufx/gpufx_efs.h"
#include "gpufx/dx12_device.h"
#include "gpufx/gpufx_efs_pool.h"
#include "gpufx/gpufx_cloud12.h"
#include "gpufx/gpufx_shared12.h"
#include "gpufx/gpufx_gpu.h"
#include "gpufx/gpufx_world.h"
#include "gpufx/gpufx_windsock.h"
#include <windows.h>
#include <d3d11.h>
#include "gpufx/gpufx_efs_d3d.h"
#include <d3dcommon.h>
#include <wrl/client.h>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace crew::gpufx;

static int failures=0;
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

namespace {
void SnapshotNormals() {
    // The homogeneous component must never affect the packed bits.
    auto check=[](float x,float y,float z,float unused) {
        const float w[4]{x,y,z,unused};
        const float len=std::sqrt(x*x+y*y+z*z);
        float reference[3]{x,y,z};
        if(len>1e-6f)for(auto& v:reference)v/=len;
        const auto expected=PackNormal(reference);
        const auto actual=PackSnapshotNormal(w,len);
        CHECK(!std::memcmp(&actual,&expected,sizeof(actual)));
    };
    constexpr float nan=std::numeric_limits<float>::quiet_NaN();
    for(float a:{0.f,-0.f,1e-6f,std::nextafter(1e-6f,0.f),std::nextafter(1e-6f,1.f),1.e30f}) {
        check(a,0.f,0.f,nan);check(0.f,-a,0.f,nan);check(0.f,0.f,a,nan);
    }
    for(unsigned i=0;i<1023;++i) {
        const auto edge=2.f*(float(i)+.5f)/1023.f-1.f;
        for(float a:{edge,std::nextafter(edge,1.f),std::nextafter(edge,-1.f)}) {
            const auto b=std::sqrt(1.f-a*a);
            check(a,b,0.f,nan);check(0.f,a,-b,nan);check(-b,0.f,a,nan);
        }
    }
}
constexpr UINT kSize=96;
struct Rig {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> color,depth,readColor;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11DepthStencilView> dsv;
    bool Make(bool hardware=false,bool translated=false,UINT width=0,UINT height=0,bool shared=false) {
        D3D_FEATURE_LEVEL level{};
        if(translated) {
            const D3D_FEATURE_LEVEL want=D3D_FEATURE_LEVEL_11_0;
            const auto hr=crew::dx12::Device(nullptr,0,&want,1,&device,&level,&context);
            if(FAILED(hr)){std::printf("D3D11On12 device refused %08lX\n",hr);return false;}
        } else if(FAILED(D3D11CreateDevice(nullptr,hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,&level,&context)))return false;
        if(level<D3D_FEATURE_LEVEL_11_0)return false;
        D3D11_TEXTURE2D_DESC d{};d.Width=hardware ? 3840 : kSize;d.Height=hardware ? 2160 : kSize;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;
        if(width && height){d.Width=width;d.Height=height;}
        d.SampleDesc.Count=1;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        if(shared){d.MiscFlags=crew::post12::kSharedFlags;d.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;}
        if(FAILED(device->CreateTexture2D(&d,nullptr,&color)) || FAILED(device->CreateRenderTargetView(color.Get(),nullptr,&rtv)))return false;
        if(shared && !crew::post12::AttachShared(color.Get()))return false;
        d.MiscFlags=0;
        D3D11_TEXTURE2D_DESC r=d;r.Usage=D3D11_USAGE_STAGING;r.BindFlags=0;r.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(device->CreateTexture2D(&r,nullptr,&readColor)))return false;
        return MakeDepth(DXGI_FORMAT_D24_UNORM_S8_UINT);
    }
    bool MakeDepth(DXGI_FORMAT format,bool typed=false) {
        D3D11_TEXTURE2D_DESC z{};color->GetDesc(&z);z.BindFlags=D3D11_BIND_DEPTH_STENCIL;z.MiscFlags=0;
        z.Format=typed ? format : format==DXGI_FORMAT_D32_FLOAT ? DXGI_FORMAT_R32_TYPELESS :
                 format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT ? DXGI_FORMAT_R32G8X24_TYPELESS :
                 format==DXGI_FORMAT_D16_UNORM ? DXGI_FORMAT_R16_TYPELESS : DXGI_FORMAT_R24G8_TYPELESS;
        if(FAILED(device->CreateTexture2D(&z,nullptr,&depth)))return false;
        D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.Format=format;v.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
        return SUCCEEDED(device->CreateDepthStencilView(depth.Get(),&v,&dsv));
    }
    std::vector<std::uint16_t> ReadRaw(ID3D11Resource* from=nullptr) {
        D3D11_TEXTURE2D_DESC d{};color->GetDesc(&d);
        context->CopyResource(readColor.Get(),from ? from : color.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        std::vector<std::uint16_t> out(d.Width*d.Height*4);
        if(FAILED(context->Map(readColor.Get(),0,D3D11_MAP_READ,0,&m))){CHECK(false);return {};}
        for(UINT y=0;y<d.Height;++y)
            std::memcpy(out.data()+y*d.Width*4,static_cast<const unsigned char*>(m.pData)+y*m.RowPitch,d.Width*8);
        context->Unmap(readColor.Get(),0);
        return out;
    }
    // Pixel (x,y) of the colour target: rgb, a (half floats).
    std::vector<float> Read() {
        context->CopyResource(readColor.Get(),color.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        std::vector<float> out(kSize*kSize*4);
        if(FAILED(context->Map(readColor.Get(),0,D3D11_MAP_READ,0,&m)))return out;
        for(UINT y=0;y<kSize;++y) {
            const auto* row=reinterpret_cast<const std::uint16_t*>(static_cast<const unsigned char*>(m.pData)+y*m.RowPitch);
            for(UINT x=0;x<kSize*4;++x) {
                const std::uint16_t h=row[x];
                const int e=(h>>10)&31;const int f=h&1023;
                float v=e==0 ? std::ldexp(static_cast<float>(f),-24) : std::ldexp(static_cast<float>(f|1024),e-25);
                out[y*kSize*4+x]=(h&0x8000) ? -v : v;
            }
        }
        context->Unmap(readColor.Get(),0);
        return out;
    }
};

// Issue two writes to the same native-shaped resource with an intervening
// GPU copy and no CPU wait. Verify both copies after the second submission.
void CheckNativePool(Rig& rig) {
    using namespace crew::gpufx::efspool;
    for(unsigned stride:kStride)for(unsigned count:{1u,19u,256u}) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=stride*count;desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
        desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;desc.StructureByteStride=stride;
        ComPtr<ID3D11Buffer> gpu,copy[2];
        if(FAILED(rig.device->CreateBuffer(&desc,nullptr,&gpu))){CHECK(false);return;}
        CHECK(MatchesBuffer(gpu.Get(),stride,count));
        CHECK(!MatchesBuffer(gpu.Get(),stride,count+1));
        CHECK(!MatchesBuffer(gpu.Get(),stride+4,count));
        ComPtr<ID3D11ShaderResourceView> view;
        if(FAILED(rig.device->CreateShaderResourceView(gpu.Get(),nullptr,&view))){CHECK(false);return;}
        desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=desc.MiscFlags=desc.StructureByteStride=0;
        desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        alignas(8) LONG ctrl[6]={0,0,1,1,0,0};
        void* resource[]={gpu.Get(),view.Get(),nullptr};
        Native owner{&rig,resource,reinterpret_cast<unsigned char*>(ctrl),rig.device.Get(),resource};
        Native held{};Copy(held,owner);
        CHECK(ctrl[2]==2 && ctrl[3]==1);
        std::vector<unsigned char> src(desc.ByteWidth);
        for(int i=0;i<2;++i) {
            if(FAILED(rig.device->CreateBuffer(&desc,nullptr,&copy[i]))){CHECK(false);return;}
            CHECK(!MatchesBuffer(copy[i].Get(),stride,count));
            std::memset(src.data(),0x35+i,src.size());
            Native out{};
            Upload(rig.context.Get(),gpu.Get(),out,held,src.data());
            CHECK(ctrl[2]==3 && ctrl[3]==1 && out.alias==resource && out.resource==resource && out.ctrl==held.ctrl);
            rig.context->CopyResource(copy[i].Get(),gpu.Get());
            InterlockedDecrement(ctrl+2);
        }
        for(int i=0;i<2;++i) {
            D3D11_MAPPED_SUBRESOURCE m{};
            if(FAILED(rig.context->Map(copy[i].Get(),0,D3D11_MAP_READ,0,&m))){CHECK(false);return;}
            std::memset(src.data(),0x35+i,src.size());
            CHECK(!std::memcmp(m.pData,src.data(),src.size()));
            rig.context->Unmap(copy[i].Get(),0);
        }
        CHECK(InterlockedDecrement(ctrl+2)==1);
    }
}

// Native compute input at t5: queue repeated dispatches, evict hot
// entries, then read all outputs. No wait between overwrites.
bool CheckComputeInputs(Rig& rig,ID3DBlob* code) {
    using namespace crew::gpufx::efspool;
    constexpr unsigned count=5,bytes=count*32,rounds=2*kVariants+4;
    ComPtr<ID3D11ComputeShader> cs;
    if(FAILED(rig.device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&cs)))return false;
    ComPtr<ID3D11Buffer> input[kVariants],result,read[rounds];
    ComPtr<ID3D11ShaderResourceView> views[kVariants];
    ComPtr<ID3D11UnorderedAccessView> output;
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth=bytes;desc.Usage=D3D11_USAGE_DEFAULT;desc.StructureByteStride=32;
    desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
    if(FAILED(rig.device->CreateBuffer(&desc,nullptr,&result)) ||
       FAILED(rig.device->CreateUnorderedAccessView(result.Get(),nullptr,&output)))return false;
    for(unsigned i=0;i<kVariants;++i) {
        if(FAILED(rig.device->CreateBuffer(&desc,nullptr,&input[i])) ||
           FAILED(rig.device->CreateShaderResourceView(input[i].Get(),nullptr,&views[i])))return false;
    }
    desc.Usage=D3D11_USAGE_STAGING;desc.BindFlags=desc.MiscFlags=desc.StructureByteStride=0;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    for(auto& copy:read)if(FAILED(rig.device->CreateBuffer(&desc,nullptr,&copy)))return false;
    unsigned char expected[rounds][bytes]{};
    Contents row{};
    alignas(8) LONG ctrl[6]={0,0,1,1,0,0};
    auto* dc=rig.context.Get();
    unsigned copies=0;
    for(unsigned r=0;r<rounds;++r) {
        auto* data=expected[r];
        data[bytes-1]=static_cast<unsigned char>(r/2);
        const int found=row.Find(count,data);
        const unsigned slot=found>=0 ? static_cast<unsigned>(found) : row.next;
        void* resource[]={input[slot].Get(),views[slot].Get(),nullptr};
        Native held{&rig,resource,reinterpret_cast<unsigned char*>(ctrl),rig.device.Get(),resource},local{};
        if(found>=0){Copy(local,held);++copies;}
        else{Upload(dc,input[slot].Get(),local,held,data);row.Store(count,data);}
        auto* srv=static_cast<ID3D11ShaderResourceView*>(static_cast<void**>(local.alias)[1]);
        dc->CSSetShader(cs.Get(),nullptr,0);
        dc->CSSetShaderResources(5,1,&srv);
        dc->CSSetUnorderedAccessViews(0,1,output.GetAddressOf(),nullptr);
        dc->Dispatch(1,1,1);
        ID3D11UnorderedAccessView* unbind=nullptr;
        dc->CSSetUnorderedAccessViews(0,1,&unbind,nullptr);
        srv=nullptr;dc->CSSetShaderResources(5,1,&srv);
        dc->CSSetShader(nullptr,nullptr,0);
        dc->CopyResource(read[r].Get(),result.Get());
        if(InterlockedDecrement(ctrl+2)!=1)return false;
    }
    for(unsigned i=0;i<rounds;++i) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if(FAILED(dc->Map(read[i].Get(),0,D3D11_MAP_READ,0,&mapped)))return false;
        const bool same=!std::memcmp(mapped.pData,expected[i],bytes);
        dc->Unmap(read[i].Get(),0);
        if(!same)return false;
    }
    return copies==rounds/2;
}

void Perspective(float p[16],float zn,float zf) {
    std::memset(p,0,sizeof(float)*16);
    p[0]=p[5]=1.0f;p[11]=-1.0f;p[10]=zf/(zn-zf);p[14]=zn*zf/(zn-zf);
}
}  // namespace

#include "gpufx_paced_timing.inc"

// Opt-in, offline 4K GPU timestamps, not a game benchmark. Same geometry
// throughout, adding the contact lighting and puddle in separate passes.
static int HardwareTiming(bool translated=false,unsigned hz=0,unsigned frames=0) {
    Rig rig;
    if(!rig.Make(true,translated))return 77;
    ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;DXGI_ADAPTER_DESC desc{};
    if(SUCCEEDED(rig.device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
       SUCCEEDED(adapter->GetDesc(&desc)))std::printf("adapter %ls, 3840x2160 HDR\n",desc.Description);
    auto* c=rig.context.Get();
    Renderer r;
    std::vector<std::uint8_t> flip(static_cast<std::size_t>(kFlipSide)*kFlipSide*4);
    GenerateSmokeFlipbook(flip.data());r.SetFlipbook(flip.data());
    ViewParams view{};
    std::memset(view.view,0,sizeof(view.view));
    view.view[0]=view.view[5]=view.view[10]=view.view[15]=1;
    Perspective(view.proj,.5f,1000.f);
    view.proj[0]*=9.f/16.f;
    view.haze[0]=.0002f;view.haze[1]=.001f;view.haze[3]=8000;
    Instance puff{};puff.pos[2]=-10;puff.size=3;puff.frame=20;puff.soft=2;
    for(float& v:puff.color)v=.7f;
    const float pos[]={0,-1,-4};
    auto tile=shapes::Blank(ShapeType::liquid,pos,0,1);
    tile.u[0]=tile.v[2]=2;tile.p[0]=tile.p[2]=1;
    Batch b[2]{};b[0].instances=&puff;b[0].count=1;
    b[1].kind=Kind::shape;b[1].shapes=&tile;b[1].count=1;
    ID3D11RenderTargetView* rt=rig.rtv.Get();
    c->OMSetRenderTargets(1,&rt,rig.dsv.Get());
    D3D11_VIEWPORT vp{0,0,3840,2160,0,1};c->RSSetViewports(1,&vp);
    c->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,DepthFromViewZ(view.proj,-12.f),0);
    if(hz)return PacedTiming(rig,r,view,b,hz,frames);
    ComPtr<ID3D11Query> disjoint,begin,end;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
    if(FAILED(rig.device->CreateQuery(&q,&disjoint)))return 2;
    q.Query=D3D11_QUERY_TIMESTAMP;
    if(FAILED(rig.device->CreateQuery(&q,&begin)) || FAILED(rig.device->CreateQuery(&q,&end)))return 2;
    const char* labels[]={"haze+smoke","cloud shadow","+4 bounces","+puddle SSR","+DXR synchronous","+DXR async"};
    for(int pass=0;pass<6;++pass) {
        view.rayMode=pass==4 ? 2 : pass==5 ? 1 : 0;
        int submitted=0,composed=0;
        view.cloud[0]=300;view.cloud[1]=180;view.cloud[2]=pass ? -.6f : 0;view.cloud[3]=1100;
        view.bounceCount=pass>=2 ? 4 : 0;
        for(auto& p:view.bounce){p[2]=-9;p[3]=9;p[4]=.6f;p[5]=.3f;p[6]=.1f;}
        if(pass==4) {
            const int result=WarmDxr(rig,r,view,b,170);
            if(result)return result;
        }
        std::vector<double> times;
        for(int sample=0;sample<12;++sample) {
            const float black[4]{};c->ClearRenderTargetView(rt,black);
            c->Begin(disjoint.Get());c->End(begin.Get());
            for(int draw=0;draw<8;++draw) {
                Stats stats{};
                if(!r.Draw(c,rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,view,b,pass>=3 ? 2 : 1,&stats))return 3;
                if(stats.rayFailure) {
                    std::printf("DXR unavailable %s (0x%08lX)\n",stats.rayFailure,stats.rayError);
                    return 77;
                }
                submitted+=stats.rayQueued;composed+=stats.rayComposed;
                if(view.rayMode==1)c->Flush();
            }
            c->End(end.Get());c->End(disjoint.Get());c->Flush();
            auto get=[&](ID3D11Query* query,void* dst,UINT size) {
                for(int i=0;i<5000;++i) {
                    HRESULT hr=c->GetData(query,dst,size,0);
                    if(hr!=S_FALSE)return hr==S_OK;
                    Sleep(1);
                }
                return false;
            };
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};UINT64 first=0,last=0;
            if(!get(disjoint.Get(),&clock,sizeof(clock)) || !get(begin.Get(),&first,sizeof(first)) ||
                !get(end.Get(),&last,sizeof(last)))return 4;
            if(sample>=2 && !clock.Disjoint && clock.Frequency)
                times.push_back(125.*static_cast<double>(last-first)/static_cast<double>(clock.Frequency));
        }
        if(view.rayMode) {
            std::printf("DXR queued %d composed %d of 96\n",submitted,composed);
            if(!submitted || !composed)return 6;
        }
        if(times.empty())return 5;
        std::sort(times.begin(),times.end());
        std::printf("%s median %.4f ms (n=%zu)\n",labels[pass],times[times.size()/2],times.size());
    }
    return 0;
}

// Opt-in, offscreen only. Demand a real native submission for each supported
// format and compare every RGBA16F component of the final haze composite.
static int NativeCloud(bool hardware,bool translated) {
    constexpr UINT w=Cloud12::width,h=Cloud12::height;
    Rig rig;
    if(!rig.Make(hardware,translated,w,h)){std::printf("cloud12: no device\n");return 77;}
    Renderer renderer;
    auto* c=rig.context.Get();
    unsigned nativeDraws=0,fallbacks=0;
    // A diagonal occluder beyond the 6 km lighting range must still
    // obscure an 18 km layer. Check the actual sky beside it as well.
    float projection[16];
    Perspective(projection,.5f,25000.f);
    std::vector<float> samples(w*h,1.f);
    for(UINT y=0;y<h;++y)for(UINT x=0;x<w/2+y/2-h/4;++x)
        samples[y*w+x]=DepthFromViewZ(projection,-12000.f);
    D3D11_TEXTURE2D_DESC z{};
    z.Width=w;z.Height=h;z.MipLevels=z.ArraySize=1;z.SampleDesc.Count=1;z.Format=DXGI_FORMAT_R32_FLOAT;
    z.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA initial{samples.data(),w*sizeof(float),0};
    ComPtr<ID3D11Texture2D> occluder;
    if(FAILED(rig.device->CreateTexture2D(&z,&initial,&occluder)))return 2;
    struct DepthCase {DXGI_FORMAT format;bool typed;};
    constexpr DepthCase cases[]={{DXGI_FORMAT_D32_FLOAT,false},{DXGI_FORMAT_D24_UNORM_S8_UINT,false},
                                 {DXGI_FORMAT_D16_UNORM,true},{DXGI_FORMAT_D32_FLOAT_S8X24_UINT,false},
                                 {DXGI_FORMAT_D32_FLOAT,true}};
    for(const auto& test:cases) {
        const auto format=test.format;
        const bool typed=test.typed;
        if(!rig.MakeDepth(format,typed))return 2;
        const bool resetInFlight=typed && format==DXGI_FORMAT_D32_FLOAT;
        const bool packed=format==DXGI_FORMAT_D24_UNORM_S8_UINT || format==DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
        auto draw=[&](bool native,unsigned scene,bool burst=false) {
            const bool reversed=scene==2;
            const bool split=scene==3;
            ViewParams v{};
            v.nativeCloud=native;
            v.view[0]=v.view[15]=1.f;v.view[6]=-1.f;v.view[9]=1.f;
            Perspective(v.proj,reversed ? 25000.f : .5f,reversed ? .5f : 25000.f);
            v.cloud[0]=scene>=3 ? 18000.f : 100.f;v.cloud[1]=300.f;v.cloud[2]=1.f;v.cloud[3]=1950.f;
            v.cloudMotion[0]=scene*127.25f;
            const float clear[4]={0,0,0,.25f};
            c->ClearRenderTargetView(rig.rtv.Get(),clear);
            if(scene==4) {
                c->OMSetRenderTargets(0,nullptr,nullptr);
                c->CopyResource(rig.depth.Get(),occluder.Get());
            } else c->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,scene==1 ? .5f : reversed ? 0.f : 1.f,0);
            c->OMSetRenderTargets(1,rig.rtv.GetAddressOf(),rig.dsv.Get());
            const D3D11_VIEWPORT vp{split ? w*.5f : 0.f,0,split ? w*.5f : float(w),float(h),0,1};
            c->RSSetViewports(1,&vp);
            Stats st{};
            CHECK(renderer.Draw(c,rig.depth.Get(),format,v,nullptr,0,&st));
            if(!native)CHECK(!st.cloud12Drawn && !st.cloud12Failure);
            else if(st.cloud12Drawn) {
                CHECK(!packed && !st.cloud12Failure);
                ++nativeDraws;
            } else {
                ++fallbacks;
                if(!packed && !(burst && st.cloud12Failure && !std::strcmp(st.cloud12Failure,"DX12 cloud upload busy"))) {
                    std::printf("cloud12: format %u scene %u fallback %s\n",unsigned(format),scene,
                                st.cloud12Failure ? st.cloud12Failure : "missing reason");
                    CHECK(false);
                }
                CHECK(st.cloud12Failure);
            }
            ComPtr<ID3D11RenderTargetView> rtv;
            ComPtr<ID3D11DepthStencilView> dsv;
            c->OMGetRenderTargets(1,&rtv,&dsv);
            CHECK(rtv.Get()==rig.rtv.Get() && dsv.Get()==rig.dsv.Get());
        };
        for(unsigned scene=0;scene<(format==DXGI_FORMAT_D32_FLOAT ? 5u : 4u);++scene) {
            draw(false,scene);
            const auto expected=rig.ReadRaw();
            if(expected.empty())return 3;
            const auto pixel=[&](UINT x){return expected[((h/2)*w+x)*4];};
            CHECK((pixel(3*w/4)!=0)==(scene!=1));
            if(scene>=3)CHECK(pixel(w/4)==0);
            const auto compare=[&]{
                const auto actual=rig.ReadRaw();
                if(actual.size()!=expected.size()){CHECK(false);return;}
                unsigned changed=0,diff=0,invalid=0;
                std::size_t worst=0;
                for(std::size_t i=0;i<expected.size();++i) {
                    if(actual[i]>=0x7c00 || expected[i]>=0x7c00)++invalid;
                    if(actual[i]==expected[i])continue;
                    ++changed;
                    if(i%4==3 || !actual[i] || !expected[i])++invalid;
                    const unsigned delta=std::abs(int(actual[i])-int(expected[i]));
                    if(delta>diff){diff=delta;worst=i;}
                }
                if(changed)std::printf("cloud12: fmt=%u scene=%u changed=%u max=%u at %zu (%x -> %x)\n",
                                        unsigned(format),scene,changed,diff,worst,expected[worst],actual[worst]);
                // Independent DX11 and DX12 hardware compilers may round
                // positive RGB values to adjacent half floats. Require exact
                // coverage, alpha, packed fallback and same-runtime results.
                CHECK(!invalid && diff<=(hardware && !translated && !packed ? 1u : 0u));
            };
            draw(true,scene);
            if(resetInFlight && scene==4)renderer.Reset(); // before any flush/readback at a mission boundary
            compare();
            if(scene==3 && !packed) {
                // Wrap the command slots without a CPU read between views.
                for(unsigned i=0;i<8;++i)draw(true,i%4,true);
                compare();
            }
        }
    }
    renderer.Reset();
    std::printf("cloud12: native=%u fallback=%u failures=%d\n",nativeDraws,fallbacks,failures);
    return failures ? 1 : 0;
}

// Isolate the full-resolution depth copy, 640x360 volume, and 4K HDR haze
// composite. Interleave warmed renderers so switches never time allocations.
static int NativeCloudTiming() {
    Rig rig;
    if(!rig.Make(true) || !rig.MakeDepth(DXGI_FORMAT_D32_FLOAT))return 77;
    auto* c=rig.context.Get();
    c->OMSetRenderTargets(1,rig.rtv.GetAddressOf(),rig.dsv.Get());
    const D3D11_VIEWPORT vp{0,0,3840,2160,0,1};c->RSSetViewports(1,&vp);
    c->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,1.f,0);
    const auto& p=world::PresetFor("AF_STEELTIDE");
    ViewParams v{};
    v.view[0]=v.view[5]=v.view[10]=v.view[15]=1.f;
    Perspective(v.proj,.5f,20000.f);v.proj[0]*=9.f/16.f;
    v.cloud[0]=p.cloudBase;v.cloud[1]=p.cloudThick;v.cloud[2]=p.cloudCover;v.cloud[3]=p.cloudFeature;
    v.haze[0]=p.haze*.001f;v.haze[1]=1.f/p.hazeHeight;v.haze[3]=8000.f;
    std::memcpy(v.hazeColor,p.hazeColor,sizeof(v.hazeColor));
    Renderer renderers[2];
    ComPtr<ID3D11Query> disjoint,begin,end;
    D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
    if(FAILED(rig.device->CreateQuery(&q,&disjoint)))return 2;
    q.Query=D3D11_QUERY_TIMESTAMP;
    if(FAILED(rig.device->CreateQuery(&q,&begin)) || FAILED(rig.device->CreateQuery(&q,&end)))return 2;
    const auto read=[&](ID3D11Query* query,void* dst,UINT bytes) {
        for(int i=0;i<5000;++i) {
            const HRESULT hr=c->GetData(query,dst,bytes,0);
            if(hr!=S_FALSE)return hr==S_OK;
            Sleep(1);
        }
        return false;
    };
    LARGE_INTEGER hz{};QueryPerformanceFrequency(&hz);
    std::vector<double> gpu[2],cpu[2];
    constexpr int draws=4;
    for(int sample=0;sample<36;++sample) {
        const int mode=sample%4==1 || sample%4==2;
        v.nativeCloud=mode!=0;
        const float clear[4]{};c->ClearRenderTargetView(rig.rtv.Get(),clear);
        c->Begin(disjoint.Get());c->End(begin.Get());
        LARGE_INTEGER start{},stop{};QueryPerformanceCounter(&start);
        for(int i=0;i<draws;++i) {
            Stats stats{};
            if(!renderers[mode].Draw(c,rig.depth.Get(),DXGI_FORMAT_D32_FLOAT,v,nullptr,0,&stats) ||
               stats.cloud12Drawn!=v.nativeCloud) {
                std::printf("cloud12 timing failed %s\n",stats.cloud12Failure ? stats.cloud12Failure : "draw");
                return 3;
            }
        }
        QueryPerformanceCounter(&stop);
        c->End(end.Get());c->End(disjoint.Get());c->Flush();
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};UINT64 a=0,b=0;
        if(!read(disjoint.Get(),&clock,sizeof(clock)) || !read(begin.Get(),&a,sizeof(a)) ||
           !read(end.Get(),&b,sizeof(b)))return 4;
        if(sample<4 || clock.Disjoint || !clock.Frequency || b<a)continue;
        gpu[mode].push_back(1000.*double(b-a)/(draws*double(clock.Frequency)));
        cpu[mode].push_back(1000.*double(stop.QuadPart-start.QuadPart)/(draws*double(hz.QuadPart)));
    }
    for(unsigned mode=0;mode<2;++mode) {
        if(gpu[mode].empty())return 5;
        const auto median=[](std::vector<double>& x){std::sort(x.begin(),x.end());return x[x.size()/2];};
        std::printf("4K Steel Tide synthetic sky %s samples=%zu median GPU=%.4f ms CPU=%.4f ms\n",
                    mode ? "DX12 cloud" : "DX11 cloud",gpu[mode].size(),median(gpu[mode]),median(cpu[mode]));
    }
    return 0;
}

// Hold the cloud path constant. Compare only the native vs stock patch
// draws, including the order of two overlapping materials and clods.
static int NativeScars(bool hardware,bool translated,bool large) {
    using namespace crew::scars;
    const UINT w=large ? 3840u : 640u,h=large ? 2160u : 360u;
    Rig rig;Renderer renderer;
    auto triangle=[](float z,float depth,bool moving) {
        auto p=std::make_shared<Patch>();
        p->moving=moving;
        p->Add({{-4,-4,z},depth});p->Add({{4,-4,z},depth});p->Add({{0,4,z},depth});
        if(!moving)p->indices={0,1,2};
        return p;
    };
    auto exact=triangle(-10,.4f,false);
    auto sampled=triangle(-10.1f,-.6f,false);
    auto clod=triangle(-9.9f,kEarth+.65f,true);
    unsigned nativeDraws=0,fallbacks=0,changed=0,maxDelta=0;
    for(bool shared:{false,true}) {
        rig=Rig{};
        if(!rig.Make(hardware,translated,w,h,shared) || !rig.MakeDepth(DXGI_FORMAT_D32_FLOAT))return 3;
        auto* c=rig.context.Get();
        ViewParams v{};
        v.view[0]=v.view[5]=v.view[10]=v.view[15]=1.f;
        Perspective(v.proj,.5f,25000.f);
        v.cloud[0]=720;v.cloud[1]=345;v.cloud[2]=.46f;v.cloud[3]=1950;
        v.nativeCloud=true;
        for(unsigned scene=0;scene<(shared ? 12u : 1u);++scene) {
            Visible visible;
            const auto kind=scene%6;
            if(kind<2)visible={exact};
            if(kind==2)visible={sampled};
            if(kind==3 || kind==5)visible={exact,clod};
            if(kind==4)visible={clod,exact};
            const float depth=DepthFromViewZ(v.proj,kind==5 ? -5.f : -10.f);
            const bool split=scene>=6;
            const D3D11_VIEWPORT vp{split ? float(w)/2 : 0,0,split ? float(w)/2 : float(w),float(h),0,1};
            const auto draw=[&](bool native,bool empty) {
                const float clear[4]={1,1,1,.25f};
                c->ClearRenderTargetView(rig.rtv.Get(),clear);
                c->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,depth,0);
                c->OMSetRenderTargets(1,rig.rtv.GetAddressOf(),rig.dsv.Get());
                c->RSSetViewports(1,&vp);
                Stats st{};
                v.nativeScars=native;v.scars=empty ? nullptr : &visible;
                CHECK(renderer.Draw(c,rig.depth.Get(),DXGI_FORMAT_D32_FLOAT,v,nullptr,0,&st));
                CHECK(st.cloud12Drawn && !st.cloud12Failure);
                if(native && !empty) {
                    if(shared) {
                        if(st.scars12Failure)std::printf("ground: %s\n",st.scars12Failure);
                        CHECK(st.scars12Drawn==visible.size() && !st.scars12Failure);
                        nativeDraws+=st.scars12Drawn;
                    } else {
                        CHECK(!st.scars12Drawn && st.scars12Failure);
                        ++fallbacks;
                    }
                } else CHECK(!st.scars12Drawn && !st.scars12Failure);
                return rig.ReadRaw();
            };
            const auto blank=draw(false,true),stock=draw(false,false),actual=draw(true,false);
            if(blank.empty() || stock.size()!=actual.size() || blank.size()!=stock.size())return 4;
            CHECK((blank==stock)==(kind==5));
            for(std::size_t i=0;i<actual.size();++i)if(stock[i]!=actual[i]) {
                const unsigned delta=std::abs(int(stock[i])-int(actual[i]));
                ++changed;maxDelta=(std::max)(maxDelta,delta);
                if(i%4==3 || !shared || !stock[i] || !actual[i] || stock[i]>=0x7c00 || actual[i]>=0x7c00) {
                    CHECK(false);break;
                }
            }
        }
    }
    CHECK(maxDelta<=1 && nativeDraws==18 && fallbacks==1);
    std::printf("ground12: native=%u fallback=%u changed=%u max=%u failures=%d\n",
                nativeDraws,fallbacks,changed,maxDelta,failures);
    return failures ? 1 : 0;
}

// The exact post-scar HDR target is the input to both branches. Require
// the same changed footprint and alpha. RGB may round by one FP16 code in
// a touched channel; count both the range and the total visible error.
static bool EqualAir(const std::vector<std::uint16_t>& before,
                     const std::vector<std::uint16_t>& reference,
                     const std::vector<std::uint16_t>& result,UINT w,UINT h,UINT left,UINT right) {
    if(!w || !h || left>=right || right>w || before.size()!=std::size_t(w)*h*4 ||
       reference.size()!=before.size() || result.size()!=before.size())return false;
    unsigned visible=0,rounded=0;
    double square=0;
    const auto display=[](unsigned b) {
        const int exponent=(b>>10)&31,sign=(b&0x8000)?-1:1;
        const double value=sign*std::ldexp(double((b&1023)+(exponent ? 1024 : 0)),exponent ? exponent-25 : -24);
        return 255.*value/(1.+std::abs(value));
    };
    for(std::size_t i=0;i<reference.size();i+=4) {
        if(result[i+3]!=before[i+3] || reference[i+3]!=before[i+3])return false;
        const auto x=(i/4)%w;
        bool changed=false,candidate=false,rounding=false;
        for(int channel=0;channel<3;++channel) {
            const auto a=reference[i+channel],b=result[i+channel],c=before[i+channel];
            if((a&0x7c00)==0x7c00 || (b&0x7c00)==0x7c00)return false;
            if((a==c)!=(b==c))return false;
            changed|=a!=c;candidate|=b!=c;
            if(a==b)continue;
            if(std::abs(int(a)-int(b))!=1)return false;
            const auto delta=display(a)-display(b);
            if(std::abs(delta)>.5)return false;
            square+=delta*delta;rounding=true;
        }
        if(changed!=candidate || ((x<left || x>=right) && changed))return false;
        visible+=changed;rounded+=rounding;
    }
    return visible && rounded<=(std::max)(1u,visible/16) && square<=.0625+.0004*visible;
}
static int NativeAtmosphere(bool hardware) {
    constexpr unsigned w=320,h=180;
    using Words=std::vector<std::uint16_t>;
    Words original(16,0x3000),good=original;
    good[0]=0x3456;
    CHECK(EqualAir(original,good,good,4,1,0,2));
    auto bad=good;bad[0]++;
    CHECK(EqualAir(original,good,bad,4,1,0,2));
    for(unsigned i:{0u,1u,3u,12u}) {
        bad=good;bad[i]=i ? 0x3001 : original[0];
        CHECK(!EqualAir(original,good,bad,4,1,0,2));
    }
    bad=good;bad[0]=0x7e01;
    CHECK(!EqualAir(original,good,bad,4,1,0,2));
    unsigned passed=0,fallback=0;
    for(const bool shared:{false,true}) {
        Rig rig;Renderer renderer(Renderer::TimingMode::disabled);
        if(!rig.Make(hardware,false,w,h,shared))return 3;
        auto* const c=rig.context.Get();
        ViewParams v{};
        v.view[0]=v.view[5]=v.view[10]=v.view[15]=1.f;
        v.proj[0]=1;
        v.haze[0]=.004f;v.haze[1]=1.f/384;v.haze[3]=4200;
        v.hazeColor[0]=.4f;v.hazeColor[1]=.8f;v.hazeColor[2]=.65f;
        v.cloud[0]=80;v.cloud[1]=140;v.cloud[3]=1200;
        for(const auto format:{DXGI_FORMAT_D32_FLOAT,DXGI_FORMAT_D16_UNORM,DXGI_FORMAT_D24_UNORM_S8_UINT}) {
            if(!rig.MakeDepth(format))return 4;
            for(UINT k=0;k<4;++k) {
                const bool reverse=k==2;
                Perspective(v.proj,reverse?4000.f:.5f,reverse?.5f:4000.f);
                v.cloud[2]=k==0 ? 0.f:k==1 ? .8f:k==2 ? -.8f:1.f;
                v.bounceCount=k==1 ? 1u : 0u;
                v.bounce[0][2]=-22;v.bounce[0][3]=60;v.bounce[0][4]=.26f;
                const UINT x=k==3 ? w/2 : 0;
                const D3D11_VIEWPORT vp{float(x),0,float(w-x),float(h),0,1};
                const float clear[4]={.08f,.18f,.26f,.375f};
                auto render=[&](bool native) {
                    v.nativeCloud=native;v.nativeAtmosphere=native;
                    c->ClearRenderTargetView(rig.rtv.Get(),clear);
                    c->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,
                                             k==3 ? 1.f : DepthFromViewZ(v.proj,-24.f),0);
                    c->OMSetRenderTargets(1,rig.rtv.GetAddressOf(),rig.dsv.Get());c->RSSetViewports(1,&vp);
                    Stats stats{};
                    CHECK(renderer.Draw(c,rig.depth.Get(),format,v,nullptr,0,&stats));
                    CHECK(stats.atmosphereAttempted==native);
                    if(native) {
                        const bool supported=shared && format!=DXGI_FORMAT_D24_UNORM_S8_UINT;
                        if(supported!=stats.atmosphere12)
                            std::printf("atmosphere mismatch shared=%u format=%u scene=%u reason=%s\n",UINT(shared),UINT(format),k,
                                        stats.atmosphereFailure?stats.atmosphereFailure:"unexpected native");
                        CHECK(supported==stats.atmosphere12);
                        if(stats.atmosphere12)++passed;else ++fallback;
                    }
                    return rig.ReadRaw();
                };
                c->ClearRenderTargetView(rig.rtv.Get(),clear);
                const auto previous=rig.ReadRaw();
                const auto all=render(false);
                const auto test=render(true);
                CHECK(EqualAir(previous,all,test,w,h,x,w));
            }
        }
    }
    CHECK(passed==8 && fallback==16);
    std::printf("native atmosphere shared=%u fallback=%u failures=%u\n",passed,fallback,unsigned(failures));
    return failures?1:0;
}

// Read the full input paired with the completed trace. This catches a
// missing mark, wrong slot or stale camera even at pixels where lighting
// happens to be unchanged. No readback is part of normal game rendering.
static int NativeRayPack(bool translated,bool compositeAir=false) {
    constexpr UINT w=rays::kWidth,h=rays::kHeight;
    const rays::Triangle box[]={
        {{-20,-6.75f,2},{20,6.75f,2},{20,-6.75f,2},{1,.08f,.01f}},
        {{-20,-6.75f,2},{-20,6.75f,2},{20,6.75f,2},{1,.08f,.01f}}};
    unsigned native=0,fallback=0,async=0;
    for(bool shared:{false,true}) {
        Rig rig;Renderer renderer(Renderer::TimingMode::disabled);
        if(!rig.Make(true,translated,w,h,shared) || !rig.MakeDepth(DXGI_FORMAT_D32_FLOAT))return 3;
        auto* c=rig.context.Get();
        ViewParams v{};
        v.view[0]=v.view[5]=v.view[10]=v.view[15]=1.f;
        Perspective(v.proj,.5f,25000.f);v.proj[0]=.5625f;
        v.sunWorld[0]=.6f;v.sunWorld[1]=0.f;v.sunWorld[2]=.8f;
        v.cloud[0]=720;v.cloud[1]=345;v.cloud[2]=.46f;v.cloud[3]=1950;
        v.geometry=box;v.triangleCount=2;v.nativeCloud=true;v.rayMode=2;v.clock=1.f;
        auto patch=std::make_shared<crew::scars::Patch>();
        patch->Add({{-4,-4,-10},.5f});patch->Add({{4,-4,-10},.5f});patch->Add({{0,4,-10},.5f});
        patch->indices={0,1,2};
        const crew::scars::Visible marks{patch};
        unsigned scene=0;
        auto draw=[&](Stats& stats) {
            const float clear[4]={.36f,.48f,.57f,.25f};
            c->ClearRenderTargetView(rig.rtv.Get(),clear);
            c->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,DepthFromViewZ(v.proj,-10.f),0);
            const D3D11_VIEWPORT vp{scene==3 ? float(w)/2 : 0,0,scene==3 ? float(w)/2 : float(w),float(h),0,1};
            c->OMSetRenderTargets(1,rig.rtv.GetAddressOf(),rig.dsv.Get());c->RSSetViewports(1,&vp);
            const auto ok=renderer.Draw(c,rig.depth.Get(),DXGI_FORMAT_D32_FLOAT,v,nullptr,0,&stats);
            c->Flush();
            return ok;
        };
        auto warm=[&]() {
            const auto start=GetTickCount64();
            v.nativeRayPack=true;v.rayMode=2;
            for(;;) {
                Stats stats{};
                if(!draw(stats))return 4;
                if(stats.rayFailure) {
                    std::printf("pack: %s %08lX\n",stats.rayFailure,stats.rayError);
                    return stats.rayError==DXGI_ERROR_UNSUPPORTED || stats.rayError==E_NOINTERFACE ? 77 : 5;
                }
                if(stats.rayComposed)return 0;
                CHECK(!stats.rayQueued && !stats.ray12Packed && !stats.ray12Failure);
                if(GetTickCount64()-start>=15000)return 6;
                Sleep(2);
            }
        };
        if(const int rc=warm())return rc;
        std::vector<std::uint16_t> blank;
        for(;scene<4;++scene) {
            v.scars=scene ? &marks : nullptr;
            if(compositeAir)v.cloud[2]=(scene==1 || scene==3) ? 0.f:.46f;
            if(scene==3) {
                v.eyeIndex=1;
                if(const int rc=warm())return rc;
                CHECK(renderer.RayInput(1)!=renderer.RayInput(0));
            }
            std::vector<std::uint16_t> expected,final;
            const unsigned trials=shared && scene==2 ? 12u : 3u;
            for(unsigned trial=0;trial<trials;++trial) {
                v.nativeRayPack=trial!=0;v.nativeScars=trial!=0 && scene>=2;
                v.nativeAtmosphere=compositeAir && trial!=0;
                v.rayMode=trial>=2 ? 1 : 2;
                Stats stats{};
                if(!draw(stats) || !stats.rayComposed || !stats.rayQueued || !renderer.RayInput(v.eyeIndex))return 7;
                if(trial && shared) {
                    if(stats.ray12Failure)std::printf("pack failed %s\n",stats.ray12Failure);
                    CHECK(stats.ray12Packed && stats.ray12Direct && !stats.ray12Failure);
                    if(compositeAir && !stats.atmosphere12)std::printf("history blend refused: %s\n",stats.atmosphereFailure?stats.atmosphereFailure:"unreported");
                    CHECK(stats.atmosphere12==compositeAir && stats.atmosphereHistory==compositeAir);
                    CHECK(stats.scars12Drawn==(scene>=2 ? 1u : 0u));
                    ++native;
                } else if(trial) {
                    CHECK(!stats.ray12Packed && stats.ray12Failure);
                    ++fallback;
                } else CHECK(!stats.ray12Packed && !stats.ray12Failure);
                if(trial>=2){CHECK(stats.rayAge<=2);++async;}
                ComPtr<ID3D11Resource> input;
                renderer.RayInput(v.eyeIndex)->GetResource(&input);
                const auto pixels=rig.ReadRaw(input.Get());
                const auto composite=rig.ReadRaw();
                if(pixels.empty() || composite.size()!=pixels.size())return 8;
                if(!trial) {
                    expected=pixels;final=composite;
                    CHECK(expected[3]!=0);
                    if(!scene)blank=pixels;
                    else CHECK(pixels!=blank);
                } else {
                    CHECK(pixels==expected);
                    CHECK(composite==final);
                }
            }
        }
    }
    CHECK(native==17 && fallback==8 && async==17);
    std::printf("pack12: native=%u fallback=%u async=%u failures=%d\n",native,fallback,async,failures);
    return failures ? 1 : 0;
}

int main(int argc,char** argv) {
    if(argc>1) {
        if(argc==2 && std::strcmp(argv[1],"--scene12-warp")==0)return NativeAtmosphere(false);
        if(argc==2 && std::strcmp(argv[1],"--scene12")==0)return NativeAtmosphere(true);
        if(argc==2 && std::strcmp(argv[1],"--scene12-rays")==0)return NativeRayPack(false,true);
        if(argc==2 && std::strcmp(argv[1],"--native-ray-pack")==0)return NativeRayPack(false);
        if(argc==2 && std::strcmp(argv[1],"--native-ray-pack-on12")==0)return NativeRayPack(true);
        if(argc==2 && std::strcmp(argv[1],"--native-scars")==0)return NativeScars(true,false,false);
        if(argc==2 && std::strcmp(argv[1],"--native-scars-4k")==0)return NativeScars(true,false,true);
        if(argc==2 && std::strcmp(argv[1],"--native-scars-warp")==0)return NativeScars(false,false,false);
        if(argc==2 && std::strcmp(argv[1],"--native-scars-on12")==0)return NativeScars(true,true,false);
        if(argc==2 && std::strcmp(argv[1],"--native-cloud")==0)return NativeCloud(true,false);
        if(argc==2 && std::strcmp(argv[1],"--native-cloud-warp")==0)return NativeCloud(false,false);
        if(argc==2 && std::strcmp(argv[1],"--native-cloud-on12")==0)return NativeCloud(true,true);
        if(argc==2 && std::strcmp(argv[1],"--native-cloud-timing")==0)return NativeCloudTiming();
        const bool translated=std::strcmp(argv[1],"--dx12-timing")==0;
        if(translated || std::strcmp(argv[1],"--hardware-timing")==0) {
            if(argc==2)return HardwareTiming(translated);
            unsigned hz=170,frames=120;
            if(argc<=5 && std::strcmp(argv[2],"--paced")==0 &&
               (argc<4 || ReadCount(argv[3],30,360,hz)) &&
               (argc<5 || ReadCount(argv[4],8,1200,frames)))return HardwareTiming(translated,hz,frames);
        }
        std::printf("usage: gpufx_gpu_test [--native-ray-pack[-on12] | --native-scars[-4k|-warp|-on12] | --native-cloud[-warp|-on12|-timing] | "
                    "--hardware-timing|--dx12-timing [--paced [Hz=30..360 [frames=8..1200]]]]\n");
        return 2;
    }
    SnapshotNormals();
    if(failures)return 1;
    Rig rig;
    if(!rig.Make()){std::printf("gpufx_gpu: no WARP device; skipped\n");return 77;}
    CheckNativePool(rig);
    std::vector<std::uint8_t> flip(static_cast<std::size_t>(kFlipSide)*kFlipSide*4);
    GenerateSmokeFlipbook(flip.data());

    ViewParams vp{};
    std::memset(vp.view,0,sizeof(vp.view));vp.view[0]=vp.view[5]=vp.view[10]=vp.view[15]=1.0f;
    Perspective(vp.proj,0.5f,1000.0f);
    // One card 10 m ahead, size 3 (covers +-0.3 of the screen: 29 px from the centre), frame 20 (a dense one).
    Instance card{};card.pos[2]=-10.0f;card.size=3.0f;card.color[0]=card.color[1]=card.color[2]=0.7f;card.color[3]=1.0f;
    card.frame=20.0f;card.soft=2.0f;
    Batch batch{};batch.instances=&card;batch.count=1;

    // Native state the draw must leave as it found it.
    D3D11_BLEND_DESC bd{};bd.RenderTarget[0].RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
    ComPtr<ID3D11BlendState> nativeBlend;rig.device->CreateBlendState(&bd,&nativeBlend);
    const D3D11_VIEWPORT nativeVp{0.0f,0.0f,static_cast<float>(kSize),static_cast<float>(kSize),0.0f,1.0f};
    auto bindNative=[&]{
        ID3D11RenderTargetView* t=rig.rtv.Get();
        rig.context->OMSetRenderTargets(1,&t,rig.dsv.Get());
        const float f[4]{0.1f,0.2f,0.3f,0.4f};
        rig.context->OMSetBlendState(nativeBlend.Get(),f,0x1234u);
        rig.context->RSSetViewports(1,&nativeVp);
    };
    auto centre=[](const std::vector<float>& px,int dx=0){const std::size_t i=((kSize/2)*kSize+kSize/2+dx)*4;return &px[i];};

    Renderer r;
    r.SetFlipbook(flip.data());
    const float clear[4]{0.0f,0.0f,0.0f,0.25f};
    {
        ViewParams sky=vp;
        sky.nativeCloud=true; // shadows alone must never trigger the volume
        sky.cloud[0]=100.f;sky.cloud[1]=300.f;sky.cloud[2]=-1.f;sky.cloud[3]=1950.f;
        const float white[]={1.f,1.f,1.f,1.f};
        auto surface=[&](float depth,float sun) {
            sky.sunWorld[1]=sun;
            rig.context->ClearRenderTargetView(rig.rtv.Get(),white);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,depth,0);
            bindNative();Stats stats{};
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,sky,nullptr,0,&stats));
            CHECK(!stats.cloud12Drawn && !stats.cloud12Failure);
            auto pixels=rig.Read();return centre(pixels)[0];
        };
        CHECK(surface(.5f,.8f)<.99f);
        CHECK(surface(1.f,.8f)>.99f && surface(.5f,-.8f)>.99f);
        // Moving the bank changes its ground shadow. Translate the eye
        // together with the bank and the same point is in shadow again.
        const float before=surface(.5f,.8f);
        sky.cloud[2]=-.42f;
        float low=1.f,high=0.f;
        for(int i=0;i<20;++i) {
            sky.cloudMotion[0]=i*541.f;
            const float brightness=surface(.5f,.8f);
            low=(std::min)(low,brightness);high=(std::max)(high,brightness);
        }
        CHECK(high-low>.04f);
        sky.cloud[2]=-1.f;
        sky.view[12]=-sky.cloudMotion[0];
        CHECK(std::fabs(surface(.5f,.8f)-before)<.002f);
    }
    // The same packed head and depth pass as the plugin. No particle batch.
    crew::worm::showTestWorm=true;
    for(float depthValue:{1.f,.5f}){
        rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
        rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,depthValue,0);
        bindNative();
        Stats stats{};
        CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,nullptr,0,&stats));
        CHECK(crew::worm::submitted);
        const auto frame=rig.Read();
        CHECK(depthValue==1.f ? centre(frame)[0]>0.f : centre(frame)[0]==0.f);
    }
    crew::worm::showTestWorm=false;
    // From below and above, the same opaque bank hides distant geometry
    // but must not bleed over a foreground surface. No particle batches.
    for(float side:{-1.f,1.f}) {
        ViewParams clouds=vp;
        clouds.cloud[0]=100.f;clouds.cloud[1]=300.f;
        clouds.cloud[2]=1.f;clouds.cloud[3]=1950.f;
        clouds.view[5]=0.f;clouds.view[10]=0.f;
        clouds.view[6]=side;clouds.view[9]=-side;
        clouds.view[14]=side>0.f ? -500.f : 0.f;
        for(bool farScene:{false,true}) {
            clouds.nativeCloud=side>0.f; // packed depth must fall back without losing this frame's clouds
            rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,farScene ? 1.f : .5f,0);
            bindNative();
            Stats stats{};
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,clouds,nullptr,0,&stats));
            CHECK(!stats.cloud12Drawn && bool(stats.cloud12Failure)==clouds.nativeCloud);
            CHECK(!stats.uploadCapacity && !stats.uploadInstances);
            const auto pixels=rig.Read();
            CHECK(farScene ? centre(pixels)[0]>.05f : centre(pixels)[0]==0.f);
            CHECK(std::fabs(centre(pixels)[3]-.25f)<1e-3f);
        }
    }
    // Open sky (nothing drawn: the depth at the far plane) shows a bank 18 km off, whatever the camera's far clip,
    // and nothing past the end of the layer.
    {
        auto brightness=[&](float base){
            ViewParams v=vp;
            v.cloud[0]=base;v.cloud[1]=300.f;v.cloud[2]=1.f;v.cloud[3]=1950.f;
            v.view[5]=0.f;v.view[10]=0.f;v.view[6]=-1.f;v.view[9]=1.f;v.view[14]=0.f;
            rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,1.f,0);
            bindNative();
            Stats stats{};
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,v,nullptr,0,&stats));
            const auto pixels=rig.Read();
            return centre(pixels)[0];
        };
        const float nearBank=brightness(100.f),farBank=brightness(18000.f),gone=brightness(40000.f);
        std::printf("clouds: near %.3f, 18 km %.3f, 40 km %.3f\n",nearBank,farBank,gone);
        CHECK(nearBank>.05f && farBank>.05f && gone==0.f);
    }
    // 1. Far scene: the card shows in the centre, not in the corner; the alpha channel is untouched.
    rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
    rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,1.0f,0);
    bindNative();
    Stats st{};
    CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&batch,1,&st));
    if(st.refused)std::printf("refused: %s\n",st.refused);
    CHECK(st.drawn==1 && st.batches==1 && !st.reversed && st.lookNegZ && st.width==kSize);
    auto px=rig.Read();
    const float lit=centre(px)[0];
    std::printf("centre %.3f %.3f %.3f a=%.3f corner %.3f\n",centre(px)[0],centre(px)[1],centre(px)[2],centre(px)[3],px[0]);
    CHECK(lit>0.05f);
    CHECK(px[0]==0.0f && px[1]==0.0f);
    CHECK(std::fabs(centre(px)[3]-0.25f)<1e-3f);
    // Native bindings back.
    {
        ID3D11RenderTargetView* t=nullptr;ComPtr<ID3D11DepthStencilView> d;
        rig.context->OMGetRenderTargets(1,&t,&d);
        CHECK(t==rig.rtv.Get() && d.Get()==rig.dsv.Get());
        if(t)t->Release();
        ComPtr<ID3D11BlendState> b;float f[4]{};UINT mask=0;
        rig.context->OMGetBlendState(&b,f,&mask);
        CHECK(b.Get()==nativeBlend.Get() && mask==0x1234u && f[3]==0.4f);
        UINT n=1;D3D11_VIEWPORT v{};rig.context->RSGetViewports(&n,&v);
        CHECK(n==1 && v.Width==nativeVp.Width);
    }
    // The only visible card is the final one of two batches, just inside or past the small
    // upload buffer. Alternate sizes to catch a stale SRV, missing base offset or a truncated draw.
    {
        Instance hidden=card;hidden.pos[0]=1000.0f;
        std::vector<Instance> outside(1024,hidden);
        for(int n:{1024,1025,2}) {
            Batch pair[]={batch,batch};
            pair[0].instances=outside.data();pair[0].count=n-1;
            rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
            bindNative();
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,pair,2,&st));
            CHECK(st.uploadInstances==n && st.uploadCapacity==(n<=1024 ? 1024 : 65536));
            CHECK(st.drawn==n && rig.Read()==px);
        }
    }
    {
        ViewParams bounce=vp;
        bounce.bounceCount=1;
        auto& patch=bounce.bounce[0];
        patch[2]=-8.f;patch[3]=8.f;patch[4]=.72f;patch[5]=.21f;patch[6]=.08f;
        auto sample=[&](float z,bool smoke) {
            rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,z,0);
            bindNative();
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,bounce,
                         smoke ? &batch : nullptr,smoke ? 1 : 0,&st));
            auto frame=rig.Read();return centre(frame)[0];
        };
        const float reflected=sample(DepthFromViewZ(vp.proj,-10.f),false);
        const float scatter=sample(1.f,true);
        CHECK(sample(1.f,false)==0.f && sample(DepthFromViewZ(vp.proj,-25.f),false)==0.f);
        std::printf("blast bounce %.3f smoke %.3f -> %.3f\n",reflected,lit,scatter);
        CHECK(reflected>.05f && scatter>lit+.01f);
    }
    // 2. Scene 5 m ahead (in front of the card): nothing drawn.
    const float z5=DepthFromViewZ(vp.proj,-5.0f);
    // A scar reuses the same immutable ground triangles across views. Its exact scene depth burns, while
    // a foreground surface or empty space at those pixels keeps its original colour.
    {
        using namespace crew::scars;
        auto patch=std::make_shared<Patch>();
        // A deeply subdivided leaf can put a visible triangle beyond the 16-bit index range.
        patch->vertices.resize(65536);
        patch->Add({{-3,-3,-10},0.6f});patch->Add({{3,-3,-10},0.6f});patch->Add({{0,3,-10},0.6f});
        patch->indices={65536,65537,65538};
        CHECK(Frustum(vp.view,vp.proj).Contains(*patch));
        Patch away;away.Add({{200,0,-10},0.4f});
        CHECK(!Frustum(vp.view,vp.proj).Contains(away));
        Visible visible={patch};
        vp.scars=&visible;
        const float background[4]={1,1,1,0.25f};
        const float z10=DepthFromViewZ(vp.proj,-10.f);
        auto render=[&](float scene){
            rig.context->ClearRenderTargetView(rig.rtv.Get(),background);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,scene,0);
            bindNative();
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,nullptr,0,&st));
            return rig.Read();
        };
        px=render(z10);
        CHECK(centre(px)[0]>0.2f && centre(px)[0]<0.7f && centre(px)[3]==0.25f && px[0]==1.f);
        const auto first=patch->gpu;
        CHECK(first);
        CHECK(centre(render(z5))[0]==1.f && centre(render(1.f))[0]==1.f);
        CHECK(render(z10)==px && first==patch->gpu);
        auto sampled=std::make_shared<Patch>();
        sampled->Add({{-3,-3,-10},-0.6f});sampled->Add({{3,-3,-10},-0.6f});sampled->Add({{0,3,-10},-0.6f});
        sampled->indices={0,1,2};visible[0]=sampled;
        // A slightly offset map collision surface still projects, while a vehicle in front wins.
        CHECK(centre(render(DepthFromViewZ(vp.proj,-9.9f)))[0]<0.7f);
        CHECK(centre(render(DepthFromViewZ(vp.proj,-9.0f)))[0]==1.f);
        CHECK(centre(render(1.0f))[0]==1.f);
        vp.scars=nullptr;
    }
    rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
    rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,z5,0);
    bindNative();
    CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&batch,1,&st));
    px=rig.Read();
    CHECK(centre(px)[0]==0.0f);
    // 3. Scene 0.5 m behind the card (soft range 2 m): about a quarter of the far case.
    const float z105=DepthFromViewZ(vp.proj,-10.5f);
    rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
    rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,z105,0);
    bindNative();
    CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&batch,1,&st));
    px=rig.Read();
    const float soft=centre(px)[0];
    std::printf("soft %.4f of %.4f\n",soft,lit);
    CHECK(soft>0.0f && soft<lit*0.5f);
    // World clouds form a horizontal shelf regardless of the smoke flipbook frame.
    {
        const auto desc=world::CloudDesc();
        Instance cloud=card;
        cloud.size=150.0f;cloud.pos[2]=-300.0f;
        cloud.emissive=desc.emissive;cloud.soft=desc.soft;
        Batch b=batch;b.instances=&cloud;
        auto drawCloud=[&](float depth){
            rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,depth,0);
            bindNative();
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&b,1,&st));
            return rig.Read();
        };
        const auto bank=drawCloud(1.0f);
        CHECK(centre(bank)[0]>0.05f && centre(bank,12)[0]>0.0f);
        CHECK(centre(bank,kSize*12)[0]==0.0f);
        CHECK(std::fabs(centre(bank)[3]-0.25f)<1e-3f);
        cloud.frame=0.0f;
        CHECK(drawCloud(1.0f)==bank);
        CHECK(centre(drawCloud(z5))[0]==0.0f);
    }
    // 4. A stock-texture batch (blend 2, ONE/ONE): a white 1x1 texture adds texel * colour (alpha not applied to it) and
    // adds its alpha to the target's.
    {
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=1;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        const std::uint32_t white=0xFFFFFFFFu;D3D11_SUBRESOURCE_DATA init{&white,4,0};
        ComPtr<ID3D11Texture2D> t;ComPtr<ID3D11ShaderResourceView> v;
        CHECK(SUCCEEDED(rig.device->CreateTexture2D(&d,&init,&t)) && SUCCEEDED(rig.device->CreateShaderResourceView(t.Get(),nullptr,&v)));
        Instance glow=card;glow.color[0]=2.0f;glow.color[1]=1.0f;glow.color[2]=0.5f;glow.color[3]=0.5f;glow.soft=0.001f;glow.frame=0.0f;
        Batch b{};b.texture=v.Get();b.kind=Kind::nativeAdditive;b.gridX=b.gridY=b.frames=1;b.cornerScale=0.70710678f;b.instances=&glow;b.count=1;
        rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
        rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,1.0f,0);
        bindNative();
        CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&b,1,&st));
        px=rig.Read();
        std::printf("additive %.3f %.3f %.3f a=%.3f\n",centre(px)[0],centre(px)[1],centre(px)[2],centre(px)[3]);
        CHECK(std::fabs(centre(px)[0]-2.0f)<0.01f && std::fabs(centre(px)[1]-1.0f)<0.01f && std::fabs(centre(px)[3]-0.75f)<1e-3f);
        // The stock corner layout: half width size/sqrt2 = 2.12 m at 10 m -> 0.212 of the half screen = 10 px; 14 px out is clear.
        CHECK(centre(px,8)[0]>0.5f && centre(px,14)[0]==0.0f);
    }
    // 4b. A round's halo (Kind::glow, gpufx_glow.h): no texture of its own, colour added with a (1 - r^2)^2 falloff,
    // the target's alpha kept. Half width 3 m at 10 m, pulled 1.5 m nearer: about 17 px; the centre is the colour.
    {
        Instance halo=card;halo.color[0]=2.0f;halo.color[1]=1.0f;halo.color[2]=0.5f;halo.color[3]=1.0f;halo.soft=0.75f;
        halo.frame=0.0f;halo.emissive=1.0f;
        Batch b{};b.kind=Kind::glow;b.gridX=b.gridY=b.frames=1;b.instances=&halo;b.count=1;b.sorted=false;
        rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
        rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,1.0f,0);
        bindNative();
        CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&b,1,&st));
        px=rig.Read();
        std::printf("halo %.3f %.3f %.3f a=%.3f, 8 px out %.3f, 20 px out %.3f\n",centre(px)[0],centre(px)[1],centre(px)[2],
                    centre(px)[3],centre(px,8)[0],centre(px,20)[0]);
        CHECK(std::fabs(centre(px)[0]-2.0f)<0.05f && std::fabs(centre(px)[1]-1.0f)<0.03f && std::fabs(centre(px)[2]-0.5f)<0.02f);
        CHECK(std::fabs(centre(px)[3]-0.25f)<1e-3f);   // alpha untouched
        CHECK(centre(px,8)[0]>0.6f && centre(px,8)[0]<1.8f);   // falling off
        CHECK(centre(px,20)[0]==0.0f);
        // Behind the scene (depth 0: everything in front of it): hidden.
        rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
        rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,0.0f,0);
        bindNative();
        CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&b,1,&st));
        px=rig.Read();
        CHECK(centre(px)[0]==0.0f);
    }
    // 5. One stock draw of two textures (Batch::more): the instance's slot (its `soft`) picks the texture; slot 0 is
    // `texture`. White at the centre, green 4 m (19 px) to the right, both additive at colour 1.
    {
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=1;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        const std::uint32_t white=0xFFFFFFFFu,green=0xFF00FF00u;
        D3D11_SUBRESOURCE_DATA wi{&white,4,0},gi{&green,4,0};
        ComPtr<ID3D11Texture2D> tw,tg;ComPtr<ID3D11ShaderResourceView> vw,vg;
        CHECK(SUCCEEDED(rig.device->CreateTexture2D(&d,&wi,&tw)) && SUCCEEDED(rig.device->CreateShaderResourceView(tw.Get(),nullptr,&vw)));
        CHECK(SUCCEEDED(rig.device->CreateTexture2D(&d,&gi,&tg)) && SUCCEEDED(rig.device->CreateShaderResourceView(tg.Get(),nullptr,&vg)));
        Instance two[2]{card,card};
        for(auto& c:two){c.color[0]=c.color[1]=c.color[2]=1.0f;c.color[3]=1.0f;c.frame=0.0f;c.size=1.0f;}
        two[0].soft=0.0f;two[1].soft=1.0f;two[1].pos[0]+=4.0f;
        Batch b{};b.texture=vw.Get();b.more[0]=vg.Get();b.moreCount=1;b.kind=Kind::nativeAdditive;b.gridX=b.gridY=b.frames=1;
        b.cornerScale=0.70710678f;b.instances=two;b.count=2;b.sorted=false;
        rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
        rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,1.0f,0);
        bindNative();
        CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&b,1,&st));
        CHECK(st.batches==1);
        px=rig.Read();
        const float* w=centre(px);const float* g=centre(px,19);
        std::printf("table slot0 %.3f %.3f %.3f slot1 %.3f %.3f %.3f\n",w[0],w[1],w[2],g[0],g[1],g[2]);
        CHECK(w[0]>0.9f && w[1]>0.9f && w[2]>0.9f);
        CHECK(g[0]<0.01f && g[1]>0.9f && g[2]<0.01f);
    }
    // 6. A stock blend-1 batch from a 2x2 atlas (4 frames): frame 3 is the bottom-right tile, upright at stock rot
    // -pi/4 (the tile's top-left texel top left on screen), alpha written ONE/ZERO, the stock distance fade applied.
    {
        // 4x4 texels: each 2x2 tile one frame; the bottom-right tile's own 2x2: red, green / blue, white (alpha 1).
        std::uint32_t texels[16];
        for(auto& tx:texels)tx=0xFF000000u;   // other tiles black
        texels[2*4+2]=0xFF0000FFu;texels[2*4+3]=0xFF00FF00u;texels[3*4+2]=0xFFFF0000u;texels[3*4+3]=0xFFFFFFFFu;
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=4;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA init{texels,16,0};
        ComPtr<ID3D11Texture2D> t;ComPtr<ID3D11ShaderResourceView> v;
        CHECK(SUCCEEDED(rig.device->CreateTexture2D(&d,&init,&t)) && SUCCEEDED(rig.device->CreateShaderResourceView(t.Get(),nullptr,&v)));
        Instance c=card;c.color[0]=c.color[1]=c.color[2]=1.0f;c.color[3]=1.0f;c.soft=0.001f;c.frame=3.0f;
        c.rot=StockRotToOurs(-0.78539816f);
        Batch b{};b.texture=v.Get();b.kind=Kind::nativeAlpha;b.gridX=b.gridY=2;b.frames=4;b.cornerScale=0.70710678f;b.uInset=0.0005f;
        b.instances=&c;b.count=1;
        ViewParams fv=vp;fv.fadeMul=0.05f;fv.fadeAdd=0.0f;   // 10 m: 1 - 0.5 -> alpha 0.5
        rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
        rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,1.0f,0);
        bindNative();
        CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,fv,&b,1,&st));
        px=rig.Read();
        // Half width 10 px: 5 px up-left of the centre is the tile's top-left quarter (red), 5 px down-right its white.
        const float* tl=&px[((kSize/2-5)*kSize+kSize/2-5)*4];
        const float* br=&px[((kSize/2+5)*kSize+kSize/2+5)*4];
        const float* tr=&px[((kSize/2-5)*kSize+kSize/2+5)*4];
        std::printf("atlas tl %.3f %.3f %.3f a=%.3f tr %.3f %.3f %.3f br %.3f %.3f %.3f\n",tl[0],tl[1],tl[2],tl[3],tr[0],tr[1],tr[2],br[0],br[1],br[2]);
        CHECK(tl[0]>0.3f && tl[0]>tl[1]*2.0f && tl[0]>tl[2]*2.0f);
        CHECK(tr[1]>0.3f && tr[1]>tr[0]*2.0f);
        CHECK(br[0]>0.3f && br[1]>0.3f && br[2]>0.3f);
        CHECK(std::fabs(tl[3]-0.5f)<0.01f);   // ONE/ZERO: the card's alpha replaces the target's 0.25
        CHECK(tl[0]<0.55f);                    // faded to half over black
    }
    // 7. The stock lit kinds with a made-up stock lighting: light 0 (red) faces the card's normal, light 1 (green) too,
    // the ambient blue 0.125, one point light (blue 1) 2 m behind the card in its cluster; no shadow (cascade range 0).
    // Set 0xA40 (the instance's normal, towards the camera): (0.5, 0.25, 1.125). Set 0xC08 (an up normal): neither
    // directional light, the ambient and the point light: (0, 0, 1.125). Without the lighting the lit batch is skipped.
    {
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=1;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        const std::uint32_t white=0xFFFFFFFFu;D3D11_SUBRESOURCE_DATA init{&white,4,0};
        ComPtr<ID3D11Texture2D> t;ComPtr<ID3D11ShaderResourceView> v;
        CHECK(SUCCEEDED(rig.device->CreateTexture2D(&d,&init,&t)) && SUCCEEDED(rig.device->CreateShaderResourceView(t.Get(),nullptr,&v)));
        auto constants=[&](const float* data,UINT bytes){
            ComPtr<ID3D11Buffer> b;D3D11_BUFFER_DESC bd2{};bd2.ByteWidth=bytes;bd2.Usage=D3D11_USAGE_DEFAULT;bd2.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
            D3D11_SUBRESOURCE_DATA i{data,0,0};CHECK(SUCCEEDED(rig.device->CreateBuffer(&bd2,&i,&b)));return b;
        };
        auto structured=[&](const void* data,UINT stride,UINT count,ComPtr<ID3D11Buffer>& b){
            D3D11_BUFFER_DESC bd2{};bd2.ByteWidth=stride*count;bd2.Usage=D3D11_USAGE_DEFAULT;bd2.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            bd2.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;bd2.StructureByteStride=stride;
            D3D11_SUBRESOURCE_DATA i{data,0,0};CHECK(SUCCEEDED(rig.device->CreateBuffer(&bd2,&i,&b)));
            ComPtr<ID3D11ShaderResourceView> view;CHECK(SUCCEEDED(rig.device->CreateShaderResourceView(b.Get(),nullptr,&view)));return view;
        };
        float sys[152]{};
        sys[4*4+0]=1.0f;sys[5*4+1]=1.0f;sys[6*4+2]=1.0f;   // view -> world: identity, the camera at the origin
        const std::uint32_t screen[2]{kSize,kSize};std::memcpy(&sys[20*4],screen,sizeof(screen));
        sys[21*4+2]=-1.0f;sys[22*4+0]=0.5f;                // light 0 travels -z (towards the card's front), red 0.5
        sys[24*4+2]=-1.0f;sys[25*4+1]=0.25f;               // light 1 the same way, green 0.25
        sys[33*4+2]=0.125f;                                // ambient
        float sh[100]{};
        const std::uint32_t one=1;std::memcpy(&sh[19*4+1],&one,4);   // one point light
        sh[23*4+3]=0.5f;sh[24*4+3]=1.0f;                   // cluster depth 0.5 * 128 = 64
        ComPtr<ID3D11Buffer> sysCb=constants(sys,sizeof(sys)),shCb=constants(sh,sizeof(sh));
        std::vector<std::uint32_t> mask(65*129,0u);
        for(int i=0;i<129;++i){mask[i*65+0]=1u;mask[i*65+64]=1u;}
        float point[16]{};point[2]=-8.0f;point[3]=10.0f;point[6]=1.0f;point[14]=1.0f;point[15]=1.0f;
        ComPtr<ID3D11Buffer> mb[3],pb;
        ComPtr<ID3D11ShaderResourceView> masks[3];
        for(int i=0;i<3;++i)masks[i]=structured(mask.data(),260,129,mb[i]);
        ComPtr<ID3D11ShaderResourceView> points=structured(point,64,1,pb);
        D3D11_TEXTURE2D_DESC sd{};sd.Width=sd.Height=16;sd.MipLevels=1;sd.ArraySize=2;sd.Format=DXGI_FORMAT_R32_FLOAT;sd.SampleDesc.Count=1;
        sd.Usage=D3D11_USAGE_DEFAULT;sd.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> shadowTex;ComPtr<ID3D11ShaderResourceView> shadowMap;
        CHECK(SUCCEEDED(rig.device->CreateTexture2D(&sd,nullptr,&shadowTex)) && SUCCEEDED(rig.device->CreateShaderResourceView(shadowTex.Get(),nullptr,&shadowMap)));
        ViewParams lv=vp;
        lv.lights.system=sysCb.Get();lv.lights.shadow=shCb.Get();lv.lights.shadowMap=shadowMap.Get();lv.lights.points=points.Get();
        for(int i=0;i<3;++i)lv.lights.masks[i]=masks[i].Get();
        Instance c=card;c.color[0]=c.color[1]=c.color[2]=1.0f;c.color[3]=1.0f;c.soft=0.001f;c.frame=0.0f;
        const float towards[3]{0.0f,0.0f,1.0f};c.emissive=PackNormal(towards);
        Batch b{};b.texture=v.Get();b.kind=Kind::nativeLitAlpha;b.gridX=b.gridY=b.frames=1;b.cornerScale=0.70710678f;
        b.litSet=1;b.litWeights[0]=1.0f;b.instances=&c;b.count=1;
        auto drawLit=[&](const ViewParams& p){
            rig.context->ClearRenderTargetView(rig.rtv.Get(),clear);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,1.0f,0);
            bindNative();
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,p,&b,1,&st));
            return rig.Read();
        };
        px=drawLit(lv);
        std::printf("lit set A %.3f %.3f %.3f a=%.3f\n",centre(px)[0],centre(px)[1],centre(px)[2],centre(px)[3]);
        CHECK(std::fabs(centre(px)[0]-0.5f)<0.01f && std::fabs(centre(px)[1]-0.25f)<0.01f && std::fabs(centre(px)[2]-1.125f)<0.01f);
        {
            // Same central shadow sample, different outer taps.
            sh[17*4]=sh[8*4]=100.f;sh[6*4+2]=-1.f;sh[6*4+3]=.5f;sh[8*4+2]=.1f;
            rig.context->UpdateSubresource(shCb.Get(),0,nullptr,sh,0,0);
            auto penumbra=[&](float outer) {
                float tex[16*16];std::fill_n(tex,16*16,outer);
                tex[8*16+8]=.45f;
                rig.context->UpdateSubresource(shadowTex.Get(),0,nullptr,tex,16*sizeof(float),0);
                auto frame=drawLit(lv);return centre(frame)[0];
            };
            const float dark=penumbra(.1f),bright=penumbra(.9f);
            std::printf("shadow edge %.3f -> %.3f\n",dark,bright);
            CHECK(dark>0 && bright>dark && bright<.5f);
            sh[17*4]=sh[8*4]=0.f;rig.context->UpdateSubresource(shCb.Get(),0,nullptr,sh,0,0);
        }
        b.litSet=2;
        px=drawLit(lv);
        std::printf("lit set B %.3f %.3f %.3f\n",centre(px)[0],centre(px)[1],centre(px)[2]);
        CHECK(centre(px)[0]<0.01f && centre(px)[1]<0.01f && std::fabs(centre(px)[2]-1.125f)<0.01f);
        px=drawLit(vp);
        CHECK(centre(px)[0]==0.0f && centre(px)[2]==0.0f && st.drawn==0);
    }
    // 8. The efs quads (gpufx_efs.h) with a made-up efs system constants (the view, the projection, the camera, the
    // fog / distance alpha / glow terms): a 1.5 m quad 10 m ahead, white texture, colour (1, 0.5, 0.25).
    {
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=1;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        const std::uint32_t white=0xFFFFFFFFu;D3D11_SUBRESOURCE_DATA init{&white,4,0};
        ComPtr<ID3D11Texture2D> t;ComPtr<ID3D11ShaderResourceView> v;
        CHECK(SUCCEEDED(rig.device->CreateTexture2D(&d,&init,&t)) && SUCCEEDED(rig.device->CreateShaderResourceView(t.Get(),nullptr,&v)));
        auto system=[&](auto&& edit){
            float sys[152]{};
            sys[0*4+0]=sys[1*4+1]=sys[2*4+2]=1.0f;                              // world -> view: identity
            sys[4*4+0]=sys[5*4+1]=sys[6*4+2]=1.0f;                              // view -> world, the camera at the origin
            sys[8*4+0]=vp.proj[0];sys[9*4+1]=vp.proj[5];                        // the projection's columns
            sys[10*4+2]=vp.proj[10];sys[10*4+3]=vp.proj[14];sys[11*4+2]=vp.proj[11];
            sys[34*4+2]=1.0f;sys[35*4+1]=1.0f;                                  // fog / glow powers; no fog, no glow, alpha 1
            edit(sys);
            ComPtr<ID3D11Buffer> b;D3D11_BUFFER_DESC bd2{};bd2.ByteWidth=sizeof(sys);bd2.Usage=D3D11_USAGE_DEFAULT;
            bd2.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA i{sys,0,0};
            CHECK(SUCCEEDED(rig.device->CreateBuffer(&bd2,&i,&b)));
            return b;
        };
        const float identity[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        EfsRecord rec{};rec.translate[2]=-10.0f;rec.scale[0]=rec.scale[1]=rec.scale[2]=1.0f;rec.quat[3]=1.0f;
        EfsComposite comp{};comp.position[2]=comp.position[3]=1.5f;comp.texcoord[2]=comp.texcoord[3]=1.0f;
        comp.color[0]=1.0f;comp.color[1]=0.5f;comp.color[2]=0.25f;comp.color[3]=1.0f;
        const float fetch[4][4]{{-1.0f,1.0f,0.0f,0.0f},{1.0f,1.0f,1.0f,0.0f},{-1.0f,-1.0f,0.0f,1.0f},{1.0f,-1.0f,1.0f,1.0f}};
        const std::uint32_t idx[6]{0,1,2,2,1,3};
        float strip[16];CHECK(EfsStripFetch(fetch,4,idx,strip));
        float basis[9];EfsBasis(identity,nullptr,basis);
        Instance q[2];
        auto drawEfs=[&](Kind kind,ID3D11Buffer* sys,const float* clearTo,float depthTo,int depthTest){
            EfsQuad(rec,comp,identity,basis,0.0f,0.0f,depthTest,q);
            Batch b{};b.texture=v.Get();b.kind=kind;b.gridX=b.gridY=b.frames=1;b.instances=q;b.count=2;
            std::memcpy(b.efsFetch,strip,sizeof(strip));
            ViewParams ev=vp;ev.efsSystem=sys;
            rig.context->ClearRenderTargetView(rig.rtv.Get(),clearTo);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,depthTo,0);
            bindNative();
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,ev,&b,1,&st));
            return rig.Read();
        };
        auto near3=[](const float* p,float x,float y,float z,float e=0.01f){
            return std::fabs(p[0]-x)<e && std::fabs(p[1]-y)<e && std::fabs(p[2]-z)<e;
        };
        ComPtr<ID3D11Buffer> plain=system([](float*){});
        // Blend 0: SRC_ALPHA / INV_SRC_ALPHA, alpha ONE / ZERO. Half width 1.5 m at 10 m: 7 px; 4 px out drawn, 10 px clear.
        px=drawEfs(Kind::efsAlpha,plain.Get(),clear,1.0f,0);
        std::printf("efs alpha %.3f %.3f %.3f a=%.3f drawn %d\n",centre(px)[0],centre(px)[1],centre(px)[2],centre(px)[3],st.drawn);
        CHECK(st.drawn==1 && near3(centre(px),1.0f,0.5f,0.25f) && std::fabs(centre(px)[3]-1.0f)<1e-3f);
        CHECK(centre(px,4)[0]>0.9f && centre(px,10)[0]==0.0f);
        comp.color[3]=0.5f;
        px=drawEfs(Kind::efsAlpha,plain.Get(),clear,1.0f,0);
        CHECK(near3(centre(px),0.5f,0.25f,0.125f) && std::fabs(centre(px)[3]-0.5f)<1e-3f);
        comp.color[3]=1.0f;
        // The distance alpha: 1 - (dist * 0.05) at 10 m: a half.
        ComPtr<ID3D11Buffer> faded=system([](float* s){s[35*4+2]=0.05f;});
        px=drawEfs(Kind::efsAlpha,faded.Get(),clear,1.0f,0);
        std::printf("efs faded %.3f a=%.3f\n",centre(px)[0],centre(px)[3]);
        CHECK(near3(centre(px),0.5f,0.25f,0.125f,0.02f) && std::fabs(centre(px)[3]-0.5f)<0.02f);
        // Full fog (green): the colour replaced by the fog's.
        ComPtr<ID3D11Buffer> fogged=system([](float* s){s[34*4+0]=0.1f;s[36*4+1]=1.0f;s[36*4+3]=1.0f;});
        px=drawEfs(Kind::efsAlpha,fogged.Get(),clear,1.0f,0);
        std::printf("efs fog %.3f %.3f %.3f\n",centre(px)[0],centre(px)[1],centre(px)[2]);
        CHECK(near3(centre(px),0.0f,1.0f,0.0f,0.02f));
        // The glow floor 2 (Sys37.rgb * w at o2.z = 1): above the texel colour.
        ComPtr<ID3D11Buffer> glowing=system([](float* s){s[34*4+3]=0.1f;s[37*4+0]=s[37*4+1]=s[37*4+2]=1.0f;s[37*4+3]=2.0f;});
        px=drawEfs(Kind::efsAlpha,glowing.Get(),clear,1.0f,0);
        CHECK(near3(centre(px),2.0f,2.0f,2.0f,0.02f));
        // Blend 1 / 2: the target plus / minus colour * alpha (alpha 0.5), the alpha replaced.
        const float grey[4]{0.75f,0.75f,0.75f,0.25f};
        comp.color[3]=0.5f;
        px=drawEfs(Kind::efsAdditive,plain.Get(),grey,1.0f,0);
        std::printf("efs add %.3f %.3f %.3f a=%.3f\n",centre(px)[0],centre(px)[1],centre(px)[2],centre(px)[3]);
        CHECK(near3(centre(px),1.25f,1.0f,0.875f) && std::fabs(centre(px)[3]-0.5f)<1e-3f);
        px=drawEfs(Kind::efsSubtract,plain.Get(),grey,1.0f,0);
        std::printf("efs subtract %.3f %.3f %.3f\n",centre(px)[0],centre(px)[1],centre(px)[2]);
        CHECK(near3(centre(px),0.25f,0.5f,0.625f));
        comp.color[3]=1.0f;
        // The depth test (the stock LESS): a scene 5 m ahead hides it, a far one does not; untested it shows through.
        px=drawEfs(Kind::efsAlpha,plain.Get(),clear,z5,1);
        CHECK(centre(px)[0]==0.0f);
        px=drawEfs(Kind::efsAlpha,plain.Get(),clear,1.0f,1);
        CHECK(near3(centre(px),1.0f,0.5f,0.25f));
        // The boundary on D24: a scene at the quad's own depth (stored as 24-bit UNORM) hides it under LESS and shows
        // it under LESS_EQUAL, as the hardware test of the fragment's converted depth does.
        const float z10=DepthFromViewZ(vp.proj,-10.0f);
        px=drawEfs(Kind::efsAlpha,plain.Get(),clear,z10,1);
        std::printf("efs depth at its own D24 depth: LESS %.3f",centre(px)[0]);
        CHECK(centre(px)[0]==0.0f);
        px=drawEfs(Kind::efsAlpha,plain.Get(),clear,z10,2);
        std::printf(", LESS_EQUAL %.3f\n",centre(px)[0]);
        CHECK(near3(centre(px),1.0f,0.5f,0.25f));
        px=drawEfs(Kind::efsAlpha,plain.Get(),clear,z5,0);
        CHECK(near3(centre(px),1.0f,0.5f,0.25f));
        // Without the system constants the efs batch is skipped.
        px=drawEfs(Kind::efsAlpha,nullptr,clear,1.0f,0);
        CHECK(centre(px)[0]==0.0f && st.drawn==0);
    }
    // 4b. The efs trails (Kind::trail*): drawn by the stock trail shaders. The game's bytecode is not in this repo, so
    // the test compiles HLSL with the stock signatures and the stock math (docs/re/gpufx-re.md "trails": the VS of
    // ":EFS_DUTIL:g_effect_ext_line" line by line, its PS tex * g_color * COLOR, alpha sat(a) * sat(FOG_FADE.y)).
    {
        static const char kStockTrail[]=R"(
cbuffer xgl_system:register(b0){float4 sys[38];}
cbuffer xgl_transform:register(b1){float4 world[4];}
cbuffer xgl_user_param:register(b2){float4 g_color;}
Texture2D tex:register(t0);SamplerState smp:register(s0);
struct VI{float3 pos:POSITION;float4 color:COLOR;float3 uv:UV_SIZE;float3 front:FRONT;};
struct VO{float4 p:SV_POSITION;float3 view:VIEW_POSITION;float3 fog:FOG_FADE;float4 color:COLOR;float3 uv:UV_SIZE;float3 front:FRONT;};
VO vs(VI i){
    VO o;float4 p=float4(i.pos,1);
    float3 w=float3(dot(p,world[0]),dot(p,world[1]),dot(p,world[2]));
    float3 f=float3(dot(i.front,world[0].xyz),dot(i.front,world[1].xyz),dot(i.front,world[2].xyz));
    float3 e=w-float3(sys[4].w,sys[5].w,sys[6].w);float d=length(e);
    float4 P=float4(w+normalize(cross(e,f))*i.uv.z,1);
    o.p=float4(dot(P,sys[12]),dot(P,sys[13]),dot(P,sys[14]),dot(P,sys[15]));
    o.view=float3(dot(P,sys[0]),dot(P,sys[1]),dot(P,sys[2]));
    o.fog=float3(d*sys[34].x+sys[34].y,1-(d*sys[35].z+sys[35].w),d*sys[34].w+sys[35].x);
    o.color=i.color;o.uv=i.uv;o.front=i.front;return o;
}
float4 ps(VO i):SV_Target{float4 c=tex.Sample(smp,i.uv.xy)*g_color*i.color;return float4(c.rgb,saturate(c.a)*saturate(i.fog.y));}
)";
        using Compile=HRESULT(WINAPI*)(LPCVOID,SIZE_T,LPCSTR,const D3D_SHADER_MACRO*,ID3DInclude*,LPCSTR,LPCSTR,UINT,UINT,ID3DBlob**,ID3DBlob**);
        HMODULE compiler=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
        CHECK(compiler!=nullptr);
        const auto compile=compiler ? reinterpret_cast<Compile>(reinterpret_cast<void*>(GetProcAddress(compiler,"D3DCompile"))) : nullptr;
        ComPtr<ID3DBlob> vsCode,psCode,errors;
        {
            constexpr char source[]=R"(
struct Element {uint4 a;uint4 b;};
StructuredBuffer<Element> incoming:register(t5);
RWStructuredBuffer<Element> result:register(u0);
[numthreads(32,1,1)] void main(uint3 id:SV_DispatchThreadID) {
    uint n,stride;
    incoming.GetDimensions(n,stride);
    if(id.x<n)result[id.x]=incoming[id.x];
})";
            ComPtr<ID3DBlob> code;
            CHECK(compile && SUCCEEDED(compile(source,sizeof(source)-1,"compute input",nullptr,nullptr,
                                               "main","cs_5_0",0,0,&code,&errors)));
            CHECK(code && CheckComputeInputs(rig,code.Get()));
        }
        CHECK(compile && SUCCEEDED(compile(kStockTrail,sizeof(kStockTrail)-1,"trail",nullptr,nullptr,"vs","vs_5_0",0,0,&vsCode,&errors)));
        if(errors)std::printf("%s\n",static_cast<const char*>(errors->GetBufferPointer()));
        CHECK(compile && SUCCEEDED(compile(kStockTrail,sizeof(kStockTrail)-1,"trail",nullptr,nullptr,"ps","ps_5_0",0,0,&psCode,&errors)));
        if(!vsCode || !psCode){std::printf("gpufx_gpu: trail shaders did not compile\n");return 1;}
        const float white[4]{1.0f,1.0f,1.0f,1.0f};
        // A bytecode D3D refuses: nothing made, trail batches never drawn.
        {
            Renderer bad;
            const unsigned char junk[64]{'D','X','B','C'};
            CHECK(!bad.PrepareTrails(rig.context.Get(),junk,sizeof(junk),psCode->GetBufferPointer(),psCode->GetBufferSize(),white));
            CHECK(!bad.TrailsReady());
        }
        CHECK(!r.TrailsReady());
        CHECK(r.PrepareTrails(rig.context.Get(),vsCode->GetBufferPointer(),vsCode->GetBufferSize(),psCode->GetBufferPointer(),
                              psCode->GetBufferSize(),white));
        CHECK(r.TrailsReady());
        D3D11_TEXTURE2D_DESC d{};d.Width=d.Height=1;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;
        d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        const std::uint32_t texel=0xFFFFFFFFu;D3D11_SUBRESOURCE_DATA init{&texel,4,0};
        ComPtr<ID3D11Texture2D> t;ComPtr<ID3D11ShaderResourceView> v;
        CHECK(SUCCEEDED(rig.device->CreateTexture2D(&d,&init,&t)) && SUCCEEDED(rig.device->CreateShaderResourceView(t.Get(),nullptr,&v)));
        auto system=[&](float fadeMul){
            float sys[152]{};
            sys[0*4+0]=sys[1*4+1]=sys[2*4+2]=1.0f;                              // view: identity; the camera (Sys[4..6].w) at 0
            sys[12*4+0]=vp.proj[0];sys[13*4+1]=vp.proj[5];                      // view-projection: the projection
            sys[14*4+2]=vp.proj[10];sys[14*4+3]=vp.proj[14];sys[15*4+2]=vp.proj[11];
            sys[35*4+2]=fadeMul;                                                // the distance fade: 1 - dist * fadeMul
            ComPtr<ID3D11Buffer> b;D3D11_BUFFER_DESC bd2{};bd2.ByteWidth=sizeof(sys);bd2.Usage=D3D11_USAGE_DEFAULT;
            bd2.BindFlags=D3D11_BIND_CONSTANT_BUFFER;D3D11_SUBRESOURCE_DATA i{sys,0,0};
            CHECK(SUCCEEDED(rig.device->CreateBuffer(&bd2,&i,&b)));
            return b;
        };
        ComPtr<ID3D11Buffer> plain=system(0.0f),faded=system(0.05f);
        // A trail along x 10 m ahead (x -2..2, half width 1: the VS turns it to face the camera, so y -1..1), colour
        // (1, 0.5, 0.25, alpha), moved by its transform from points around the origin.
        const float move[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,-10.0f,1};
        auto points=[](float y,float alpha,int n){
            std::vector<TrailPoint> p(static_cast<std::size_t>(n));
            for(int i=0;i<n;++i) {
                TrailPoint& q=p[static_cast<std::size_t>(i)];
                q.pos[0]=-2.0f+4.0f*static_cast<float>(i)/static_cast<float>(n-1);q.pos[1]=y;
                q.color[0]=1.0f;q.color[1]=0.5f;q.color[2]=0.25f;q.color[3]=alpha;q.v=0.5f;q.halfWidth=1.0f;
            }
            return p;
        };
        std::vector<TrailQuad> quads(16);
        auto trailBatch=[&](Kind kind,const TrailQuad* q,int n,int depthFunc){
            Batch b{};b.kind=kind;b.texture=v.Get();b.trail=q;b.count=n;b.depthFunc=depthFunc;return b;
        };
        auto drawTrails=[&](const Batch* b,int n,ID3D11Buffer* sys,const float* clearTo,float depthTo){
            ViewParams tv=vp;tv.trailSystem=sys;
            rig.context->ClearRenderTargetView(rig.rtv.Get(),clearTo);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,depthTo,0);
            bindNative();
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,tv,b,n,&st));
            return rig.Read();
        };
        auto near3=[](const float* p,float x,float y,float z,float e=0.01f){
            return std::fabs(p[0]-x)<e && std::fabs(p[1]-y)<e && std::fabs(p[2]-z)<e;
        };
        auto at=[](const std::vector<float>& px,int dx,int dy){
            const int h=static_cast<int>(kSize)/2;
            return &px[static_cast<std::size_t>((h+dy)*static_cast<int>(kSize)+h+dx)*4];
        };
        // ExtLine, one quad, blend 0 (SRC_ALPHA / INV_SRC_ALPHA, alpha ONE / ZERO): 2 m at 10 m is 9.6 px each way.
        auto p=points(0.0f,1.0f,2);
        int n=ExtLineQuads(p.data(),2u,move,quads.data());
        Batch b=trailBatch(Kind::trailAlpha,quads.data(),n,0);
        px=drawTrails(&b,1,plain.Get(),clear,1.0f);
        std::printf("trail alpha %.3f %.3f %.3f a=%.3f drawn %d batches %d\n",centre(px)[0],centre(px)[1],centre(px)[2],centre(px)[3],st.drawn,st.batches);
        CHECK(st.drawn==1 && st.batches==1 && st.bucketDrawn[5]==1);
        CHECK(near3(centre(px),1.0f,0.5f,0.25f) && std::fabs(centre(px)[3]-1.0f)<1e-3f);
        CHECK(near3(at(px,7,3),1.0f,0.5f,0.25f) && at(px,12,0)[0]==0.0f && at(px,0,7)[0]==0.0f && at(px,0,-7)[0]==0.0f);
        CHECK(near3(at(px,0,3),1.0f,0.5f,0.25f) && near3(at(px,0,-3),1.0f,0.5f,0.25f));
        // The stock's alpha: half alpha over black; the distance fade (1 - 10 * 0.05) halves it again.
        p=points(0.0f,0.5f,2);n=ExtLineQuads(p.data(),2u,move,quads.data());
        px=drawTrails(&b,1,plain.Get(),clear,1.0f);
        CHECK(near3(centre(px),0.5f,0.25f,0.125f) && std::fabs(centre(px)[3]-0.5f)<1e-3f);
        px=drawTrails(&b,1,faded.Get(),clear,1.0f);
        std::printf("trail faded %.3f a=%.3f\n",centre(px)[0],centre(px)[3]);
        CHECK(near3(centre(px),0.25f,0.125f,0.0625f,0.01f) && std::fabs(centre(px)[3]-0.25f)<0.01f);
        // Blends 1 / 2 over grey: plus / minus colour * alpha.
        const float grey[4]{0.75f,0.75f,0.75f,0.25f};
        b.kind=Kind::trailAdditive;px=drawTrails(&b,1,plain.Get(),grey,1.0f);
        std::printf("trail add %.3f %.3f %.3f\n",centre(px)[0],centre(px)[1],centre(px)[2]);
        CHECK(near3(centre(px),1.25f,1.0f,0.875f));
        b.kind=Kind::trailSubtract;px=drawTrails(&b,1,plain.Get(),grey,1.0f);
        CHECK(near3(centre(px),0.25f,0.5f,0.625f));
        // The stock compare: a scene 5 m ahead hides it under LESS and LESS_EQUAL, not untested; at its own D24 depth
        // LESS hides it and LESS_EQUAL does not.
        b.kind=Kind::trailAlpha;p=points(0.0f,1.0f,2);n=ExtLineQuads(p.data(),2u,move,quads.data());
        b.depthFunc=1;px=drawTrails(&b,1,plain.Get(),clear,z5);CHECK(centre(px)[0]==0.0f);
        b.depthFunc=2;px=drawTrails(&b,1,plain.Get(),clear,z5);CHECK(centre(px)[0]==0.0f);
        b.depthFunc=0;px=drawTrails(&b,1,plain.Get(),clear,z5);CHECK(near3(centre(px),1.0f,0.5f,0.25f));
        b.depthFunc=1;px=drawTrails(&b,1,plain.Get(),clear,1.0f);CHECK(near3(centre(px),1.0f,0.5f,0.25f));
        const float z10=DepthFromViewZ(vp.proj,-10.0f);
        b.depthFunc=1;px=drawTrails(&b,1,plain.Get(),clear,z10);
        std::printf("trail at its own D24 depth: LESS %.3f",centre(px)[0]);
        CHECK(centre(px)[0]==0.0f);
        b.depthFunc=2;px=drawTrails(&b,1,plain.Get(),clear,z10);
        std::printf(", LESS_EQUAL %.3f\n",centre(px)[0]);
        CHECK(near3(centre(px),1.0f,0.5f,0.25f));
        b.depthFunc=0;
        // Locus, 9 points: 8 quads in one draw, a continuous band across.
        p=points(0.0f,1.0f,9);n=LocusQuads(p.data(),9u,move,quads.data());
        CHECK(n==8);
        b=trailBatch(Kind::trailAlpha,quads.data(),n,0);
        px=drawTrails(&b,1,plain.Get(),clear,1.0f);
        CHECK(st.drawn==8 && st.batches==1);
        int covered=0;
        for(int x=-9;x<=9;++x)covered+=near3(at(px,x,0),1.0f,0.5f,0.25f) ? 1 : 0;
        CHECK(covered==19);
        // Mixed with a particle batch, in order: the later one on top, and the pipelines swap both ways (the second
        // trail, 3 m up, after the card).
        const auto lower=points(0.0f,1.0f,2);
        std::vector<TrailQuad> q2(2);
        ExtLineQuads(lower.data(),2u,move,q2.data());
        const float up[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,3.0f,-10.0f,1};
        ExtLineQuads(lower.data(),2u,up,q2.data()+1);
        Batch cardFirst[2]{batch,trailBatch(Kind::trailAlpha,q2.data(),1,0)};
        px=drawTrails(cardFirst,2,plain.Get(),clear,1.0f);
        CHECK(near3(centre(px),1.0f,0.5f,0.25f) && st.batches==2);
        Batch trailFirst[3]{trailBatch(Kind::trailAlpha,q2.data(),1,0),batch,trailBatch(Kind::trailAlpha,q2.data()+1,1,0)};
        px=drawTrails(trailFirst,3,plain.Get(),clear,1.0f);
        std::printf("trail under a card %.3f %.3f %.3f; above %.3f\n",centre(px)[0],centre(px)[1],centre(px)[2],at(px,0,-14)[0]);
        CHECK(st.batches==3 && st.drawn==3 && st.bucketDrawn[5]==2);
        CHECK(!near3(centre(px),1.0f,0.5f,0.25f));                     // the card over it
        CHECK(near3(at(px,0,-14),1.0f,0.5f,0.25f));                     // the second trail (y 3 m: 14 px up) on top
        // Without the system constants the trail batch is skipped.
        b=trailBatch(Kind::trailAlpha,quads.data(),n,0);
        px=drawTrails(&b,1,nullptr,clear,1.0f);
        CHECK(centre(px)[0]==0.0f && st.drawn==0);
        // These blobs belong to the test's compiler module. An embedded
        // renderer need not hold any reference to that module on its own.
        vsCode.Reset();psCode.Reset();errors.Reset();
        if(compiler)FreeLibrary(compiler);
    }
    // 4c. The shapes (Kind::shape, gpufx_shapes.h): drawn from their StructuredBuffer by the shape VS / PS, additive
    // with an alpha darkening term (premultiplied), RGB only; the frame's alpha stays.
    {
        using namespace shapes;
        const Envelope still{kForever,0.0f,0.0f};
        auto drawPrims=[&](const std::vector<ShapePrim>& prims,const float bg[4],float sceneZ){
            Batch b{};b.kind=Kind::shape;b.shapes=prims.data();b.count=static_cast<int>(prims.size());
            rig.context->ClearRenderTargetView(rig.rtv.Get(),bg);
            rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,sceneZ,0);
            bindNative();
            st=Stats{};
            CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&b,1,&st));
            if(st.refused)std::printf("shapes refused: %s\n",st.refused);
            CHECK(st.shapesDrawn==b.count && st.batches==1);
            return rig.Read();
        };
        auto drawShapes=[&](ShapeSet& set,const float bg[4],float sceneZ){
            std::vector<ShapePrim> prims;set.Build(prims);
            return drawPrims(prims,bg,sceneZ);
        };
        {
            sock::Socket sleeve{};
            sleeve.planted=true;sleeve.foot={0,-3,-8};
            auto fabric=[&](float wind,float sceneZ) {
                for(int i=0;i<120;++i)sleeve.Advance(1.f/60.f,{wind,0,0});
                std::vector<ShapePrim> mesh;
                sleeve.Draw(2,1,true,mesh);
                return drawPrims(mesh,clear,sceneZ);
            };
            auto leftward=fabric(-9,1),rightward=fabric(9,1),behind=fabric(9,DepthFromViewZ(vp.proj,-3.f));
            int leftPixels=0,rightPixels=0,leaks=0;
            for(std::size_t k=0;k<leftward.size();k+=4) {
                const auto x=(k/4)%kSize;
                if(x<kSize/2 && leftward[k]>2*leftward[k+1] && leftward[k]>.03f)++leftPixels;
                if(x>kSize/2 && rightward[k]>2*rightward[k+1] && rightward[k]>.03f)++rightPixels;
                if(behind[k]>.001f)++leaks;
            }
            std::printf("windsock orange left %d right %d occluded leaks %d\n",leftPixels,rightPixels,leaks);
            CHECK(leftPixels>8 && rightPixels>8 && leaks==0);
        }
        {
            const float pos[]={0,-1,-4};
            auto tile=Blank(ShapeType::liquid,pos,0,1);
            tile.u[0]=tile.v[2]=2;tile.p[0]=1;tile.p[2]=1;
            auto wet=drawPrims({tile},clear,1.0f);
            auto draining=tile;draining.fade=.5f;
            auto drained=drawPrims({draining},clear,1.f);
            int half=0;
            for(std::size_t j=0;j<wet.size();j+=4)
                if(wet[j]>.01f && std::fabs(wet[j]*.5f-drained[j])<.001f)++half;
            std::printf("water receding at half opacity %d pixels\n",half);
            CHECK(half>50);
            auto calm=tile;calm.p[2]=0;
            auto stillWater=drawPrims({calm},clear,1.f);
            calm.p[1]=1.2f;
            auto standing=drawPrims({calm},clear,1.f);
            calm.p[3]=.7f;calm.soft=-1.f;
            auto drifting=drawPrims({calm},clear,1.f);
            CHECK(standing!=stillWater && drifting!=standing);
            const float redWall[4]{1,0,0,.25f};
            auto skyOnly=drawPrims({tile},redWall,1.f);
            auto mirror=drawPrims({tile},redWall,DepthFromViewZ(vp.proj,-8.f));
            int hits=0;
            for(std::size_t j=0;j<mirror.size();j+=4)if(mirror[j]>skyOnly[j]+.005f)++hits;
            std::printf("puddle reflection hits %d\n",hits);
            CHECK(hits>50);
            tile.p[1]=0.65f;
            auto later=drawPrims({tile},clear,1.0f);
            tile.color[0]=0;tile.color[1]=-4;tile.color[2]=0.25f;tile.color[3]=1;
            auto wave=drawPrims({tile},clear,1.0f);
            CHECK(wave!=later);
            auto blocked=drawPrims({tile},clear,DepthFromViewZ(vp.proj,-1.0f));
            int visible=0,changed=0,leaked=0;
            for(std::size_t j=0;j<wet.size();j+=4){
                if(wet[j]>0)++visible;
                if(wet[j]!=later[j])++changed;
                if(blocked[j]>0)++leaked;
            }
            std::printf("water visible %d animated %d occluded leaks %d\n",visible,changed,leaked);
            CHECK(visible>100 && changed>30 && !leaked);
            const float anchor[]={-40,0,-80};
            auto rewind=Blank(ShapeType::history,anchor,0,1);
            rewind.p[0]=3;rewind.p[1]=rewind.p[2]=-1;
            auto cue=drawPrims({rewind},clear,1);
            std::printf("history origin %.4f centre %.4f\n",centre(cue,-24)[0],centre(cue)[0]);
            CHECK(centre(cue,-24)[0]>0.12f && centre(cue)[0]<0.01f);
            vp.view[12]=80;
            auto moved=drawPrims({rewind},clear,1);
            vp.view[12]=0;
            CHECK(centre(moved,24)[0]>0.12f && centre(moved,-24)[0]<0.01f);
            rewind.pos[2]=80; // Camera facing away: the environmental wave still arrives.
            rewind.p[1]=4;
            auto away=drawPrims({rewind},clear,1);
            CHECK(centre(away)[0]>0.45f && centre(away)[0]<0.9f);
            rewind.p[2]=0.6f;
            auto story=drawPrims({rewind},clear,1);
            CHECK(centre(story)[0]>0.97f && std::fabs(centre(story)[3]-0.25f)<0.001f);
        }
        // Soot on a wall 10 m ahead: on the map's own surface (id 1), not on somebody who stands there, nor where no ids are.
        {
            const float at[]={0,0,-10};
            auto soot=Blank(ShapeType::soot,at,0,1);
            soot.p[0]=6;soot.p[1]=0.6f;soot.p[2]=5;
            const float white[4]{1,1,1,0.25f};
            D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=kSize;td.MipLevels=td.ArraySize=1;td.Format=DXGI_FORMAT_R16G16B16A16_FLOAT;td.SampleDesc.Count=1;
            td.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
            ComPtr<ID3D11Texture2D> ids;ComPtr<ID3D11RenderTargetView> idsTarget;
            CHECK(SUCCEEDED(rig.device->CreateTexture2D(&td,nullptr,&ids)) && SUCCEEDED(rig.device->CreateRenderTargetView(ids.Get(),nullptr,&idsTarget)));
            auto dark=[&](float id,bool given) {
                const float fill[4]{0,0,-10,id};
                rig.context->ClearRenderTargetView(idsTarget.Get(),fill);
                rig.context->ClearRenderTargetView(rig.rtv.Get(),white);
                rig.context->ClearDepthStencilView(rig.dsv.Get(),D3D11_CLEAR_DEPTH,DepthFromViewZ(vp.proj,-10.0f),0);
                bindNative();
                ViewParams v=vp;
                if(given){v.ids=ids.Get();v.idsFormat=DXGI_FORMAT_R16G16B16A16_FLOAT;}
                Batch sooty{};sooty.kind=Kind::shape;sooty.shapes=&soot;sooty.count=1;sooty.sorted=false;sooty.soot=true;
                st=Stats{};
                CHECK(r.Draw(rig.context.Get(),rig.depth.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,v,&sooty,1,&st));
                CHECK(st.shapesDrawn==1);
                return centre(rig.Read())[0];
            };
            const float map=dark(1,true),man=dark(0,true),other=dark(2,true),none=dark(1,false);
            // Half its radius off the wall, as a blast's middle over the ground is: as plain to be seen under it as one on the wall.
            soot.pos[2]=-7;
            const float under=dark(1,true),underMan=dark(0,true);
            soot.pos[2]=-4.1f;
            const float past=dark(1,true);
            std::printf("soot: half a radius off %.3f (somebody %.3f), almost out of reach %.3f\n",under,underMan,past);
            CHECK(under<=0.6f && under<=map+0.1f && underMan==1.0f && past>0.9f && past<=1.0f);
            soot.pos[2]=-10;
            std::printf("soot: the map %.3f, somebody %.3f, id 2 %.3f, no ids %.3f, gpu %.4f ms\n",map,man,other,none,st.sootMs);
            CHECK(map<0.8f && man==1.0f && other==1.0f && none==1.0f);
            for(int i=0;i<20 && st.sootMs<0;++i)dark(1,true);
            CHECK(st.sootMs>=0);
        }
        // A glow 10 m ahead, radius 2 (0.2 of the half screen): lit in the centre, nothing in the corner, alpha kept.
        {
            ShapeSet set;GlowSphere g{};g.center[2]=-10.0f;g.env=still;set.Add(g);
            px=drawShapes(set,clear,1.0f);
            std::printf("shape glow %.3f %.3f %.3f a=%.3f edge %.3f\n",centre(px)[0],centre(px)[1],centre(px)[2],
                centre(px)[3],centre(px,20)[0]);
            CHECK(centre(px)[0]>1.0f && centre(px)[1]>0.5f && std::fabs(centre(px)[3]-0.25f)<1e-3f);
            CHECK(centre(px,40)[0]<centre(px)[0]*0.05f && px[0]==0.0f);
            // Behind the scene (a wall 5 m ahead): hidden by the soft depth fade.
            px=drawShapes(set,clear,DepthFromViewZ(vp.proj,-5.0f));
            CHECK(centre(px)[0]<0.01f);
        }
        // The Tortuga shell is translucent at its front and stronger at grazing angles. From inside the
        // dome a ray can still reach the far wall. An object in front of either intersection hides it.
        {
            ShapeSet set;
            ShieldShell dome{};
            dome.center[2]=-12.0f;dome.radius=4.0f;dome.env={kForever,0.0f,0.7f};
            const auto shell=set.Add(dome);
            set.Step(0.0f);
            auto blue=[](const std::vector<float>& frame,int dx) {
                return frame[((kSize/2-3)*kSize+kSize/2+dx)*4+2];
            };
            px=drawShapes(set,clear,1.0f);
            const float face=blue(px,0),rim=blue(px,15);
            const float grey[4]{0.5f,0.5f,0.5f,0.25f};
            px=drawShapes(set,grey,1.0f);
            const float transmitted=(blue(px,0)-face)/0.5f;
            std::printf("shield face %.3f rim %.3f transmittance %.3f\n",face,rim,transmitted);
            CHECK(face>0.001f && rim>face && transmitted>0.1f && transmitted<0.999f);
            CHECK(blue(px,25)==0.5f && std::fabs(centre(px)[3]-0.25f)<1e-3f);
            px=drawShapes(set,clear,DepthFromViewZ(vp.proj,-5.0f));
            CHECK(blue(px,0)==0.0f && blue(px,15)==0.0f);

            const float eye[3]{};
            CHECK(set.Move(shell,eye));
            px=drawShapes(set,clear,1.0f);
            const float inside=blue(px,0);
            CHECK(inside>0.001f);
            px=drawShapes(set,clear,DepthFromViewZ(vp.proj,-2.0f));
            CHECK(blue(px,0)==0.0f);

            CHECK(set.Release(shell));set.Step(0.35f);
            px=drawShapes(set,clear,1.0f);
            CHECK(blue(px,0)>0.001f && blue(px,0)<inside*0.9f);
            set.Step(0.36f);
            std::vector<ShapePrim> expired;set.Build(expired);
            CHECK(expired.empty());
        }
        // A beam across the view 10 m ahead: lit on its line, its core whiter than its edge.
        {
            ShapeSet set;Beam be{};be.from[0]=-20.0f;be.from[2]=be.to[2]=-10.0f;be.to[0]=20.0f;be.to[1]=0.0f;
            be.flicker=0.0f;be.farFade=0.0f;be.env=still;set.Add(be);
            px=drawShapes(set,clear,1.0f);
            const float* off=&px[((kSize/2+30)*kSize+kSize/2)*4];
            std::printf("shape beam %.3f %.3f %.3f off %.3f\n",centre(px)[0],centre(px)[1],centre(px)[2],off[0]);
            CHECK(centre(px)[0]>1.0f && centre(px)[2]>1.0f && off[0]<0.01f);
        }
        // A dark core 20 m ahead before a grey scene: its centre goes black (the sphere covers the scene and the halo
        // behind it), the lens
        // reads the scene copy (the rig's target is a shader resource), the corner keeps the scene.
        {
            ShapeSet set;DarkCore c{};c.center[2]=-20.0f;c.radius=2.0f;c.env=still;
            c.diskNormal[0]=0.0f;c.diskNormal[1]=0.0f;c.diskNormal[2]=1.0f;   // face on: the hole in the disc over the sphere
            set.Add(c);
            const float grey[4]{0.5f,0.5f,0.5f,0.25f};
            px=drawShapes(set,grey,1.0f);
            std::printf("shape dark core %.3f %.3f %.3f lens %d corner %.3f\n",centre(px)[0],centre(px)[1],
                centre(px)[2],st.sceneColor ? 1 : 0,px[0]);
            CHECK(centre(px)[0]<0.05f && centre(px)[1]<0.05f && centre(px)[2]<0.05f);
            CHECK(st.sceneColor);
            CHECK(std::fabs(px[0]-0.5f)<0.01f && std::fabs(px[3]-0.25f)<1e-3f);
        }
        // A rune disc facing the camera 10 m ahead: some lines lit inside its radius, none outside.
        {
            ShapeSet set;RuneDisc d{};d.center[2]=-10.0f;d.normal[1]=0.0f;d.normal[2]=1.0f;d.radius=4.0f;
            d.revealTime=0.0f;d.env=still;set.Add(d);
            px=drawShapes(set,clear,1.0f);
            int litPx=0;
            for(std::size_t i=0;i<px.size();i+=4)if(px[i]>0.05f)++litPx;
            std::printf("shape rune lit %d px corner %.3f\n",litPx,px[0]);
            CHECK(litPx>50 && litPx<static_cast<int>(kSize*kSize/2) && px[0]==0.0f);
        }
        // A ground crack on a wall 10 m ahead (its plane the scene's depth): cracks glow inside the radius, the scene
        // past it untouched; with the scene far behind the slab nothing lands.
        {
            ShapeSet set;GroundCrack k{};k.center[2]=-10.0f;k.normal[1]=0.0f;k.normal[2]=1.0f;k.radius=4.0f;
            k.scorch=0.0f;k.env=still;set.Add(k);
            const float zWall=DepthFromViewZ(vp.proj,-10.0f);
            px=drawShapes(set,clear,zWall);
            int litPx=0;
            for(std::size_t i=0;i<px.size();i+=4)if(px[i]>0.05f)++litPx;
            std::printf("shape crack lit %d px corner %.3f\n",litPx,px[0]);
            CHECK(litPx>20 && px[0]==0.0f);
            px=drawShapes(set,clear,1.0f);
            litPx=0;
            for(std::size_t i=0;i<px.size();i+=4)if(px[i]>0.05f)++litPx;
            CHECK(litPx==0);
        }
    }
    // 5. A refusal changes nothing: depth of another size.
    {
        D3D11_TEXTURE2D_DESC z{};rig.depth->GetDesc(&z);z.Width=z.Height=32;
        ComPtr<ID3D11Texture2D> other;rig.device->CreateTexture2D(&z,nullptr,&other);
        bindNative();
        CHECK(!r.Draw(rig.context.Get(),other.Get(),DXGI_FORMAT_D24_UNORM_S8_UINT,vp,&batch,1,&st) && st.refused);
    }
    if(failures){std::printf("gpufx_gpu: %d failure(s)\n",failures);return 1;}
    std::printf("gpufx_gpu: ok\n");
    return 0;
}
