// Optional binary stdin is the unmodified terrain ZPass shader pair from
// the user's install. The default CI test needs neither the game nor a GPU.
#include "gpufx/gpufx_field12.h"
#include "continuous_laser_logic.h"
#include "gpufx/dx12_device.h"
#include "gpufx/gpufx_shared12.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <vector>

namespace {
using namespace crew::field12;
using Microsoft::WRL::ComPtr;
#define TRY(expr) do {const auto hr_=(expr);if(FAILED(hr_)){std::printf("field12 line %d %08lX\n",__LINE__,hr_);return false;}}while(0)

struct Vertex {float x,y,z,nx,ny,nz;};
static_assert(sizeof(Vertex)==kStride);
struct Rig {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11DepthStencilView> firstLayer;
    ComPtr<ID3D11Buffer> world;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Texture2D> depth,staging;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> state;
    Frame frame;
    Renderer renderer;
    UINT width=640,height=360;
    bool array=false;
    bool shared=false;
    bool Buffer(ComPtr<ID3D11Buffer>& out,UINT size,UINT flags,const void* data=nullptr) {
        D3D11_BUFFER_DESC b{};b.ByteWidth=size;b.BindFlags=flags;
        const D3D11_SUBRESOURCE_DATA init{data,0,0};
        TRY(device->CreateBuffer(&b,data ? &init : nullptr,&out));
        return true;
    }
    bool Init(const Programs& code,bool hardware,bool translated,bool large,bool shadow,bool direct) {
        D3D_FEATURE_LEVEL level{},want=D3D_FEATURE_LEVEL_11_0;
        if(translated) {
            TRY(crew::dx12::Device(nullptr,0,&want,1,&device,&level,&dc));
        } else {
            const auto driver=hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
            TRY(D3D11CreateDevice(nullptr,driver,nullptr,0,&want,1,D3D11_SDK_VERSION,&device,&level,&dc));
        }
        array=shadow;
        shared=direct;
        if(large){width=3840;height=2160;}
        if(array)width=height=2048;
        TRY(device->CreateVertexShader(code.vertex,sizeof(code.vertex),nullptr,&vs));
        TRY(device->CreatePixelShader(code.pixel,sizeof(code.pixel),nullptr,&ps));
        const D3D11_INPUT_ELEMENT_DESC pos{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
        TRY(device->CreateInputLayout(&pos,1,code.vertex,sizeof(code.vertex),&layout));
        D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.SampleDesc.Count=1;d.MipLevels=d.ArraySize=1;
        if(array)d.ArraySize=3;
        d.Format=DXGI_FORMAT_R32_TYPELESS;d.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        if(shared)d.MiscFlags=crew::post12::kSharedFlags;
        TRY(device->CreateTexture2D(&d,nullptr,&depth));
        if(shared && !crew::post12::AttachShared(depth.Get()))return false;
        d.MiscFlags=0;
        D3D11_DEPTH_STENCIL_VIEW_DESC z{};z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;z.Format=DXGI_FORMAT_D32_FLOAT;
        if(array) {
            z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DARRAY;z.Texture2DArray.ArraySize=1;
            for(UINT i:{0u,2u}) {
                z.Texture2DArray.FirstArraySlice=i;
                ComPtr<ID3D11DepthStencilView> other;
                TRY(device->CreateDepthStencilView(depth.Get(),&z,&other));
                dc->ClearDepthStencilView(other.Get(),D3D11_CLEAR_DEPTH,i ? .875f : .125f,0);
            }
            z.Texture2DArray.FirstArraySlice=1;
            TRY(device->CreateDepthStencilView(depth.Get(),&z,&firstLayer));
            // The stock array view spans two layers. Only its first
            // layer receives geometry from this VS without an array index.
            z.Texture2DArray.ArraySize=2;
        }
        TRY(device->CreateDepthStencilView(depth.Get(),&z,&frame.depth));
        d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        TRY(device->CreateTexture2D(&d,nullptr,&staging));
        frame.test.DepthEnable=TRUE;frame.test.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        frame.test.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        frame.raster.CullMode=D3D11_CULL_BACK;frame.raster.FillMode=D3D11_FILL_SOLID;frame.raster.DepthClipEnable=TRUE;
        TRY(device->CreateDepthStencilState(&frame.test,&state));TRY(device->CreateRasterizerState(&frame.raster,&raster));
        frame.viewport={0.f,0.f,float(width),float(height),0.f,1.f};
        if(!Buffer(frame.system,608,D3D11_BIND_CONSTANT_BUFFER) || !Buffer(world,64,D3D11_BIND_CONSTANT_BUFFER))return false;
        std::vector<Vertex> vertices;
        std::vector<std::uint16_t> indices;
        for(UINT y=0;y<=32;++y)for(UINT x=0;x<=32;++x) {
            vertices.push_back({x/32.f,y/32.f,.1f+.008f*x+.012f*y,0,1,0});
            if(x<32 && y<32) {
                const auto k=std::uint16_t(y*33+x);
                for(unsigned delta:{0u,33u,1u,1u,33u,34u})indices.push_back(std::uint16_t(k+delta));
            }
        }
        for(UINT i=0;i<64;++i) {
            Draw draw{};
            draw.count=UINT(indices.size());draw.format=DXGI_FORMAT_R16_UINT;
            if(!Buffer(draw.vb,UINT(vertices.size()*sizeof(Vertex)),D3D11_BIND_VERTEX_BUFFER,vertices.data()) ||
               !Buffer(draw.ib,UINT(indices.size()*2),D3D11_BIND_INDEX_BUFFER,indices.data()))return false;
            const float model[]={.25f,0,0,0, 0,.25f,0,0, 0,0,1,0,
                                 .25f*float(i%8)-1.f,.25f*float(i/8)-1.f,.015f*float(i%4),1.f};
            draw.Transform(model);frame.draws.push_back(std::move(draw));
        }
        return true;
    }
    void Bind(float initial) {
        dc->ClearState();
        dc->ClearDepthStencilView(array ? firstLayer.Get() : frame.depth.Get(),D3D11_CLEAR_DEPTH,initial,0);
        dc->OMSetRenderTargets(0,nullptr,frame.depth.Get());
        dc->OMSetDepthStencilState(state.Get(),0);
        dc->RSSetState(raster.Get());dc->RSSetViewports(1,&frame.viewport);
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->IASetInputLayout(layout.Get());
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
        dc->VSSetConstantBuffers(0,1,frame.system.GetAddressOf());dc->VSSetConstantBuffers(1,1,world.GetAddressOf());
    }
    void Stock(float farther=0.f) {
        constexpr UINT offset=0;
        for(const auto& draw:frame.draws) {
            float object[16];
            std::memcpy(object,draw.world,sizeof(object));
            object[11]+=farther;
            dc->UpdateSubresource(world.Get(),0,nullptr,object,0,0);
            dc->IASetVertexBuffers(0,1,draw.vb.GetAddressOf(),&kStride,&offset);
            dc->IASetIndexBuffer(draw.ib.Get(),draw.format,0);
            dc->DrawIndexed(draw.count,0,0);
        }
    }
    bool Read(std::vector<float>& result) {
        ComPtr<ID3D11DepthStencilView> bound;
        dc->OMGetRenderTargets(0,nullptr,&bound);
        if(bound.Get()!=frame.depth.Get())return false;
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        dc->CopyResource(staging.Get(),depth.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        if(array)for(UINT i:{0u,2u}) {
            TRY(dc->Map(staging.Get(),i,D3D11_MAP_READ,0,&m));
            unsigned changed=0;
            for(UINT y=0;y<height;++y) {
                const auto* row=reinterpret_cast<const float*>(static_cast<unsigned char*>(m.pData)+y*m.RowPitch);
                for(UINT x=0;x<width;++x)changed+=row[x]!=(i ? .875f : .125f);
            }
            dc->Unmap(staging.Get(),i);
            if(changed){std::printf("field12 changed neighbouring cascade %u: %u pixels\n",i,changed);return false;}
        }
        const UINT slice=array ? 1u : 0u;
        TRY(dc->Map(staging.Get(),slice,D3D11_MAP_READ,0,&m));
        result.resize(width*height);
        for(UINT y=0;y<height;++y)
            std::memcpy(result.data()+y*width,static_cast<unsigned char*>(m.pData)+y*m.RowPitch,width*4);
        dc->Unmap(staging.Get(),slice);
        return true;
    }
    bool Verify(const Programs& code) {
        for(unsigned i=0;i<6;++i) {
            float cb[152]{};
            cb[0]=cb[5]=cb[10]=cb[15]=1.f;
            cb[3]=.13f*float(i)-.24f;cb[7]=.02f*float(i);
            cb[32]=.9f;cb[37]=.85f;cb[42]=.95f;cb[47]=1.f;
            dc->UpdateSubresource(frame.system.Get(),0,nullptr,cb,0,0);
            const float initial=i%2 ? .35f : 1.f;
            std::vector<float> expected,actual;
            if(!array && !i) {
                const auto& item=frame.draws.front();
                float matrix[16]{};
                for(unsigned j=0;j<16;++j)matrix[j]=item.world[(j%4)*4+j/4];
                for(float clear:{1.f,0.f}) {
                    Bind(clear);
                    const UINT offset=0;
                    dc->IASetVertexBuffers(0,1,item.vb.GetAddressOf(),&kStride,&offset);
                    dc->IASetIndexBuffer(item.ib.Get(),item.format,0);
                    dc->UpdateSubresource(world.Get(),0,nullptr,item.world,0,0);
                    Comparison proof{};
                    if(!CompareDepth(dc.Get(),code,item.count,matrix,proof)) {
                        std::printf("depth proof failed %s\n",proof.result.failure ? proof.result.failure : "unknown");return false;
                    }
                    std::printf("private depth direct=%d samples=%llu/%llu changes=%u/%u diff=%u\n",
                                proof.result.directDepth,proof.samples11,proof.result.samples,
                                proof.changed11,proof.changed12,proof.different);
                    if(proof.Exact()!=(clear==1.f) || !proof.sameWorld || proof.result.directDepth || !proof.result.pairedDepth ||
                       proof.samples11!=proof.result.samples || proof.different ||
                       !Read(actual) || !std::all_of(actual.begin(),actual.end(),[clear](float value){return value==clear;}))
                        return false;
                }
            }
            Bind(initial);Stock();if(!Read(expected))return false;
            Bind(initial);Stats stats{};
            if(!renderer.Run(dc.Get(),code,frame,stats)) {
                std::printf("field12 refused %s %08lX\n",stats.failure ? stats.failure : "unknown",stats.error);return false;
            }
            if(i==5)renderer.Reset();
            if(!Read(actual))return false;
            unsigned filled=0,changed=0;
            for(std::size_t j=0;j<expected.size();++j) {
                filled+=expected[j]<initial;
                changed+=actual[j]!=expected[j];
            }
            std::printf("field12 %ux%u frame=%u draws=%u indices=%u bytes=%u visible=%u changed=%u direct=%d paired=%d copies=%u\n",
                        width,height,i,stats.issued,stats.indices,stats.bytes,filled,changed,stats.directDepth,stats.pairedDepth,stats.depthCopies);
            if(changed || !filled || filled==width*height || stats.issued!=64 || stats.indices!=64*6144 ||
               stats.slice!=unsigned(array) || stats.directDepth || !stats.pairedDepth || stats.depthCopies!=2 ||
               stats.depthBytes!=UINT64(width)*height*8)return false;
        }
        // Command reuse must depend on all recorded inputs, but never
        // assume unchanged geometry, camera or incoming depth values.
        const auto viewport=frame.viewport;
        auto trial=[&](bool hit) {
            std::vector<float> expected,actual;
            Bind(.925f);Stock();if(!Read(expected))return false;
            Bind(.925f);
            Stats stats{};
            if(!renderer.Run(dc.Get(),code,frame,stats) || !Read(actual) || expected!=actual ||
               stats.reusedCommands!=hit) {
                std::printf("reuse mismatch expect=%d got=%d reported=%s\n",hit,stats.reusedCommands,
                    stats.failure ? stats.failure : "none");
                return false;
            }
            return true;
        };
        if(!trial(false)||!trial(true))return false;
        auto& first=frame.draws.front();
        auto& last=frame.draws.back();
        std::swap(first.vb,last.vb);
        const Vertex changed={.08f,.2f,.32f,0,1,0};
        D3D11_BOX vertex{0,0,0,sizeof(Vertex),1,1};
        dc->UpdateSubresource(first.vb.Get(),0,&vertex,&changed,0,0);
        const std::uint16_t emptyTriangle[3]{};
        D3D11_BOX indices{6,0,0,12,1,1};
        dc->UpdateSubresource(first.ib.Get(),0,&indices,emptyTriangle,0,0);
        float cb[152]{};
        cb[0]=cb[5]=cb[10]=cb[15]=1.f;
        cb[3]=.05f;cb[7]=.07f;
        cb[32]=.8f;cb[37]=.7f;cb[42]=.8f;cb[47]=1.f;
        dc->UpdateSubresource(frame.system.Get(),0,nullptr,cb,0,0);
        if(!trial(true))return false;
        const float original=last.world[11];last.world[11]+=.05f;
        if(!trial(false)||!trial(true))return false;
        first.count-=3;
        if(!trial(false)||!trial(true))return false;
        frame.viewport.Width-=32.f;
        if(!trial(false)||!trial(true))return false;
        first.count+=3;
        last.world[11]=original;
        frame.viewport=viewport;
        if(!trial(true))return false;
        // Growing the atlas changes the recorded GPU addresses. Neither
        // the new list nor a return to the old layout may reuse them.
        renderer.Reset();
        const auto all=frame.draws;
        frame.draws.resize(1);
        if(!trial(false)||!trial(true))return false;
        frame.draws=all;
        if(!trial(false))return false;
        frame.draws.resize(1);
        if(!trial(false))return false;
        frame.draws=all;
        // Depth readbacks alone cannot detect stale hierarchical depth.
        // Write a more distant surface before the terrain. Then attempt
        // an intermediate-depth draw immediately after the queue handoff,
        // without an intervening copy, query, flush or readback.
        std::vector<float> expected,actual,background;
        Bind(1.f);Stock(.09f);Stock(.04f);if(!Read(background))return false;
        Bind(1.f);Stock(.09f);Stock();Stock(.04f);if(!Read(expected) || expected==background)return false;
        for(bool paired:{true,false}) {
            frame.allowPaired=paired;
            Bind(1.f);Stock(.09f);
            Stats stats{};
            if(!renderer.Run(dc.Get(),code,frame,stats))return false;
            Stock(.04f);
            if(!Read(actual) || actual!=expected || stats.directDepth || stats.pairedDepth!=paired ||
               stats.depthCopies!=(paired ? 2u : 4u) ||
               stats.depthBytes!=UINT64(width)*height*4*stats.depthCopies)return false;
            frame.additional=true;
            if(renderer.Run(dc.Get(),code,frame,stats) || !stats.failure || stats.issued)return false;
            frame.additional=false;
        }
        return true;
    }
};
}

int main(int argc,char** argv) {
    using namespace crew::field12;
    const auto select=[](const char* sequence) {
        return Select(std::strlen(sequence),[&](std::size_t i) {
            return sequence[i]=='F' ? Submission::terrain : sequence[i]=='Q' ? Submission::queued : Submission::barrier;
        });
    };
    const auto mixed=select("QFQFFQQFQXFFF");
    if(mixed.first!=1 || mixed.end!=8 || mixed.terrain!=4 || mixed.runs!=3)return 1;
    const auto blocked=select("FFXFFFQQ");
    if(blocked.first!=3 || blocked.end!=6 || blocked.terrain!=3 || blocked.runs!=1)return 1;
    if(select("QQQQXQ").terrain || select("FQQQQQFXFFF").first!=8)return 1;
    for(unsigned flags=0;flags<32;++flags) {
        const bool enabled=(flags&1)!=0,multi=(flags&2)!=0,legacy=(flags&4)!=0;
        const bool comparing=(flags&8)!=0,explicitSweep=(flags&16)!=0;
        const bool actual=PreferDense(enabled,multi,legacy,comparing,explicitSweep);
        if(!enabled || !multi || legacy){if(actual)return 1;}
        else if(comparing ? actual!=explicitSweep : !actual)return 1;
    }
    for(unsigned ordinal:{0u,1u,2u,96u})for(bool matched:{false,true})for(bool native:{false,true}) {
        if(!ProbeDraw(false,matched,native,ordinal))return 1;
        if(ProbeDraw(true,matched,native,ordinal)!=(matched && native && ordinal>=2))return 1;
    }
    SpanPreference choice;
    if(!choice.Accept(1,1) || choice.Accept(0,1) || choice.Accept(1,0))return 1;
    choice.Observe(19,12);
    if(choice.target!=9 || choice.Accept(1,8) || !choice.Accept(2,9) || !choice.Accept(19,1))return 1;
    const unsigned spans[]={1,2,1,2,1,2,2,6,3,4,1,2,1,1,1,4,15,2,12};
    auto accepted=[&]() {
        unsigned ordinal=0;
        for(auto n:spans)if(choice.Accept(++ordinal,n))return ordinal;
        return 0u;
    };
    if(accepted()!=17)return 1;
    choice.Observe(38,64);
    if(accepted())return 1; // a shorter view stays entirely on the original path
    choice.Observe(19,15);
    if(choice.target!=12 || accepted()!=17)return 1;
    choice.Observe(1,64);
    if(!choice.Accept(1,1))return 1;
    choice.Observe(0,0);
    if(!choice.Accept(1,1) || choice.Accept(1,0) || choice.Accept(2,0))return 1;
    using crew::continuous::ViewKey;
    SpanHistory<ViewKey> history;
    int objects[24]{};
    const ViewKey left{objects,objects+1,0,0,1920,2160},right{objects,objects+1,1920,0,1920,2160};
    const ViewKey player{objects,objects+2,0,0,1920,2160},other{objects+3,objects+1,0,0,1920,2160};
    if(history.ForView({}) || history.ForView({objects,objects+1,0,0,0,0}))return 1;
    auto* a=history.ForView(left);auto* b=history.ForView(right);
    if(!a || !b || a==b || a->observed || b->observed)return 1;
    a->Observe(20,16);
    b->Observe(8,8);
    if(history.ForView(left)!=a || history.ForView(right)!=b || a->Accept(2,6) || !b->Accept(2,6))return 1;
    if(history.ForView(player)->observed || history.ForView(other)->observed)return 1;
    for(unsigned i=4;i<24;++i)history.ForView({objects,objects+i,0,0,1920,2160})->Observe(5,9);
    if(history.ForView(left)->observed)return 1;
    Draw transform{};
    const float world[16]={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    transform.Transform(world);
    for(int i=0;i<16;++i)if(transform.world[i]!=world[(i%4)*4+i/4])return 1;
    Programs code{};
    if(code.Valid())return 1;
    if(argc==1){std::printf("field12 transform: ok\n");return 0;}
    const bool hardware=!std::strcmp(argv[1],"--hardware"),translated=!std::strcmp(argv[1],"--on12");
    const bool direct=argc>2 && !std::strcmp(argv[argc-1],"--shared");
    const int args=argc-int(direct);
    const bool large=args==3 && !std::strcmp(argv[2],"--4k");
    const bool shadow=args==3 && !std::strcmp(argv[2],"--shadow");
    if((!hardware && !translated && std::strcmp(argv[1],"--warp")) || (args!=2 && !large && !shadow))return 2;
    _setmode(_fileno(stdin),_O_BINARY);
    if(std::fread(code.vertex,1,sizeof(code.vertex),stdin)!=sizeof(code.vertex) ||
       std::fread(code.pixel,1,sizeof(code.pixel),stdin)!=sizeof(code.pixel) || !code.Valid())return 3;
    Rig test;
    if(!test.Init(code,hardware,translated,large,shadow,direct))return 4;
    return test.Verify(code) ? 0 : 5;
}
