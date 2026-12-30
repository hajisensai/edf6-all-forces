// Exact Deferred pair from a local install via binary stdin. No game
// programs, materials or resources are stored in the test or on disk.
#include "gpufx/gpufx_field_color12_batch.h"
#include "gpufx/gpufx_field12.h"
#include "gpufx/gpufx_shared12.h"
#include "gpufx/gpufx_field_color12_targets.h"
#include <wrl/client.h>
#include <cstdio>
#include <d3dcompiler.h>
#include <string>
#include <cstdarg>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <vector>
#include <set>
#include <utility>

namespace crew {
void Log(const char* format,...) noexcept {
    va_list args;
    va_start(args,format);std::vprintf(format,args);va_end(args);std::puts("");
}
}
namespace {
using namespace crew::fieldcolor;
using Bytes=std::vector<unsigned char>;
bool Read(Bytes& out) {
    UINT size=0;
    if(std::fread(&size,sizeof(size),1,stdin)!=1 || !size || size>256*1024)return false;
    out.resize(size);
    return std::fread(out.data(),1,size,stdin)==size;
}

using Microsoft::WRL::ComPtr;
#define CHECK12(x) do {const auto status_=(x);if(FAILED(status_)){std::printf("field color line %d failed %08lX\n",__LINE__,status_);return false;}}while(0)
struct Vertex {float x,y,z,nx,ny,nz;};
static_assert(sizeof(Vertex)==24);
UINT kW=96,kH=64;
struct Fixture {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> ia;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11DepthStencilState> test;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11Buffer> vb,ib,system,world,user;
    ComPtr<ID3D11ShaderResourceView> views[6];
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11RenderTargetView> rtv[7];
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11Texture2D> targets[8],read[8];
    Program desc{};
    bool compressed=false,shared=false,largeArrays=false;
    unsigned forced=0;
    bool Buffer(ComPtr<ID3D11Buffer>& out,const void* src,UINT bytes,UINT flags,UINT stride=0) {
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=bytes;d.BindFlags=flags;d.StructureByteStride=stride;
        if(stride)d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        const D3D11_SUBRESOURCE_DATA s{src,0,0};
        CHECK12(device->CreateBuffer(&d,&s,&out));
        return true;
    }
    bool Material() {
        for(UINT i=0;i<desc.arrays;++i) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width=d.Height=8;d.MipLevels=1;d.ArraySize=2;
            d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            UINT pixels[64]{};
            for(UINT j=0;j<64;++j)pixels[j]=i ? 0xFFFF8080u : 0xFF316688u+j;
            D3D11_SUBRESOURCE_DATA source[200]={{pixels,32,256},{pixels,32,256}};
            UINT blocks[8][16]{};
            if(compressed) {
                d.Format=i ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_BC1_UNORM;
                d.MipLevels=4;
                for(UINT sub=0;sub<8;++sub) {
                    const UINT width=8u>>(sub%4);
                    const UINT pitch=(width>=8 ? 2u : 1u)*(i ? 16u : 8u);
                    for(UINT block=0;block<4;++block) {
                        UINT* row=blocks[sub]+block*(i ? 4 : 2);
                        if(i) {
                            row[0]=0x0000FFFF;row[1]=0;row[2]=0x843FFC1Fu-17u*sub;row[3]=0x55555555u;
                        } else {
                            row[0]=0x0460FCE0u-sub*128u-block;row[1]=0;
                        }
                    }
                    source[sub]={blocks[sub],pitch,pitch*(width>=8 ? 2u : 1u)};
                }
            }
            std::vector<UINT> layers;
            if(largeArrays) {
                d.Width=d.Height=i ? 512u : 1024u;
                d.ArraySize=i ? 12u : 17u;
                d.MipLevels=i ? 10u : 11u;
                d.Format=DXGI_FORMAT_BC1_UNORM;
                layers.assign(1024*1024/8,i ? 0xF0EEA140u : 0x374522FFu);
                for(UINT sub=0;sub<d.MipLevels*d.ArraySize;++sub) {
                    UINT column=((d.Width>>(sub%d.MipLevels))+3)/4;
                    source[sub]={layers.data(),column*8,column*column*8};
                }
            }
            ComPtr<ID3D11Texture2D> array;
            if(shared)d.MiscFlags=crew::post12::kSharedFlags;
            CHECK12(device->CreateTexture2D(&d,source,&array));
            if(shared && !crew::post12::AttachShared(array.Get()))return false;
            CHECK12(device->CreateShaderResourceView(array.Get(),nullptr,&views[i]));
        }
        UINT mass[4][20]{};
        for(auto& row:mass)for(UINT corner:{4u,8u,12u,16u})row[corner]=0xFF;
        UINT ids[4]{},materials[20]{};
        if(compressed) {
            for(auto index:{8,9,10,16,17,18})materials[index]=1;
        }
        float orientations[16]{};
        for(UINT i=0;i<16;i+=5)orientations[i]=1.f;
        const void* data[]={mass,ids,materials,orientations};
        const UINT sizes[]={sizeof(mass),sizeof(ids),sizeof(materials),sizeof(orientations)};
        constexpr UINT strides[]={80,16,80,64};
        for(UINT i=0;i<4;++i) {
            ComPtr<ID3D11Buffer> b;
            if(!Buffer(b,data[i],sizes[i],D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,strides[i]))return false;
            D3D11_SHADER_RESOURCE_VIEW_DESC v{};
            if(compressed) {
                v.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;
                v.BufferEx.NumElements=sizes[i]/strides[i];
            } else {
                v.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
                v.Buffer.NumElements=sizes[i]/strides[i];
            }
            CHECK12(device->CreateShaderResourceView(b.Get(),&v,&views[desc.arrays+i]));
        }
        D3D11_SAMPLER_DESC sample{};
        sample.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sample.AddressU=sample.AddressV=sample.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        sample.MaxAnisotropy=1;sample.ComparisonFunc=D3D11_COMPARISON_NEVER;sample.MaxLOD=D3D11_FLOAT32_MAX;
        if(compressed)sample.MinLOD=sample.MaxLOD=float(forced);
        CHECK12(device->CreateSamplerState(&sample,&sampler));
        return true;
    }
    bool Setup(const Bytes& v,const Bytes& p,bool hardware,bool native=true) {
        D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        CHECK12(D3D11CreateDevice(nullptr,hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP,
                                 nullptr,0,&level,1,D3D11_SDK_VERSION,&device,nullptr,&dc));
        CHECK12(device->CreateVertexShader(v.data(),v.size(),nullptr,&vs));
        CHECK12(device->CreatePixelShader(p.data(),p.size(),nullptr,&ps));
        OnVertex(vs.Get(),v.data(),v.size());
        OnPixel(ps.Get(),p.data(),p.size());
        Program vtag{};
        if(Tagged(vs.Get(),vtag)!=native || !Tagged(ps.Get(),desc))return false;
        Bytes retained(desc.bytes);
        if(!ReadProgram(ps.Get(),retained.data(),desc.bytes) || retained!=p)return false;
        const D3D11_INPUT_ELEMENT_DESC elements[]={
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
            {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0}};
        CHECK12(device->CreateInputLayout(elements,2,v.data(),v.size(),&ia));
        constexpr Vertex vertices[]={{-.85f,-.70f,.12f,0,1,0},{.7f,-.7f,.68f,0,1,0},
                                      {-.85f,.8f,.22f,0,1,0},{.7f,.8f,.78f,0,1,0}};
        constexpr unsigned short indices[]={0,2,1,1,2,3};
        float systemData[152]{},worldData[16]{},params[64]{};
        for(UINT i=0;i<16;i+=5) {
            worldData[i]=1.f;
            systemData[i]=systemData[i+16]=systemData[i+32]=1.f;
            params[8+i]=1.f;
        }
        const UINT sizes[]={2,2};
        std::memcpy(params+2,sizes,sizeof(sizes));
        params[0]=params[1]=1.f;params[4]=params[5]=-1.f;
        const UINT id=17;
        std::memcpy(systemData+83,&id,4);
        if(desc.user>sizeof(params) || !Buffer(vb,vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER) ||
           !Buffer(ib,indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER) ||
           !Buffer(system,systemData,sizeof(systemData),D3D11_BIND_CONSTANT_BUFFER) ||
           !Buffer(world,worldData,sizeof(worldData),D3D11_BIND_CONSTANT_BUFFER) ||
           !Buffer(user,params,desc.user,D3D11_BIND_CONSTANT_BUFFER) || !Material())return false;
        for(UINT i=0;i<8;++i) {
            D3D11_TEXTURE2D_DESC d{};
            d.Width=kW;d.Height=kH;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
            d.Format=i==7 ? DXGI_FORMAT_R32_TYPELESS : i==0 ? DXGI_FORMAT_R11G11B10_FLOAT :
                     (i==2 || i==4) ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
            if(compressed && i<7) {
                // Live field colours: 26,26,10,34,10,26,26.
                d.Format=i==3 ? DXGI_FORMAT_R16G16_FLOAT : (i==2 || i==4) ?
                         DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R11G11B10_FLOAT;
            }
            d.BindFlags=i==7 ? D3D11_BIND_DEPTH_STENCIL : D3D11_BIND_RENDER_TARGET;
            if(shared){d.BindFlags|=D3D11_BIND_SHADER_RESOURCE;d.MiscFlags=crew::post12::kSharedFlags;}
            CHECK12(device->CreateTexture2D(&d,nullptr,&targets[i]));
            if(shared && !crew::post12::AttachShared(targets[i].Get()))return false;
            if(i==7) {
                D3D11_DEPTH_STENCIL_VIEW_DESC z{};
                z.Format=DXGI_FORMAT_D32_FLOAT;z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
                CHECK12(device->CreateDepthStencilView(targets[i].Get(),&z,&dsv));
            } else CHECK12(device->CreateRenderTargetView(targets[i].Get(),nullptr,&rtv[i]));
            d.MiscFlags=d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.Usage=D3D11_USAGE_STAGING;
            CHECK12(device->CreateTexture2D(&d,nullptr,&read[i]));
        }
        D3D11_RASTERIZER_DESC r{};
        r.CullMode=D3D11_CULL_BACK;r.FillMode=D3D11_FILL_SOLID;r.DepthClipEnable=TRUE;
        CHECK12(device->CreateRasterizerState(&r,&raster));
        D3D11_DEPTH_STENCIL_DESC z{};
        z.DepthEnable=TRUE;z.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;z.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        CHECK12(device->CreateDepthStencilState(&z,&test));
        D3D11_BLEND_DESC b{};b.IndependentBlendEnable=TRUE;
        for(UINT i=0;i<8;++i) {
            auto& t=b.RenderTarget[i];
            t.RenderTargetWriteMask=(i<5 || compressed) ? 15 : 0;
            t.BlendEnable=compressed && (0x6Fu&(1u<<i));
            t.SrcBlend=t.SrcBlendAlpha=D3D11_BLEND_ONE;t.DestBlend=t.DestBlendAlpha=D3D11_BLEND_ZERO;
            t.BlendOp=t.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        }
        CHECK12(device->CreateBlendState(&b,&blend));
        return true;
    }
    void Bind(float initial,bool clear=true) {
        dc->ClearState();
        ID3D11RenderTargetView* target[7]{};
        for(UINT i=0;i<7;++i) {
            target[i]=rtv[i].Get();
            const float color[]={.03f*float(i+1),.1f,.55f,.8f};
            if(clear)dc->ClearRenderTargetView(target[i],color);
        }
        if(clear)dc->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,initial,0);
        dc->OMSetRenderTargets(7,target,dsv.Get());
        dc->OMSetBlendState(blend.Get(),nullptr,~0u);
        dc->OMSetDepthStencilState(test.Get(),0);
        const D3D11_VIEWPORT vp{0.f,0.f,float(kW),float(kH),0.f,1.f};
        dc->RSSetState(raster.Get());dc->RSSetViewports(1,&vp);
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
        dc->VSSetConstantBuffers(0,1,system.GetAddressOf());dc->VSSetConstantBuffers(1,1,world.GetAddressOf());
        dc->PSSetConstantBuffers(0,1,system.GetAddressOf());dc->PSSetConstantBuffers(2,1,user.GetAddressOf());
        for(UINT i=0;i<desc.arrays+4;++i)dc->PSSetShaderResources(i,1,views[i].GetAddressOf());
        for(UINT i=0;i<2;++i)dc->PSSetSamplers(i,1,sampler.GetAddressOf());
        constexpr UINT stride=24,offset=0;
        dc->IASetInputLayout(ia.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        dc->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);
        dc->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);
    }

    // A matching readback after the Z pass alone does not prove that a
    // later hardware depth test sees what was written. Exercise that
    // consumer without any intermediate CPU read or resource copy.
    bool Handoff(const crew::field12::Programs* zcode) {
        crew::field12::Renderer producer;
        crew::field12::Frame frame{};
        frame.depth=dsv;frame.system=system;
        frame.viewport={0,0,float(kW),float(kH),0.f,1.f};
        test->GetDesc(&frame.test);raster->GetDesc(&frame.raster);
        auto& draw=frame.draws.emplace_back();
        draw.vb=vb;draw.ib=ib;draw.count=6;draw.format=DXGI_FORMAT_R16_UINT;
        ComPtr<ID3D11VertexShader> zvs=vs;
        ComPtr<ID3D11PixelShader> zps;
        ComPtr<ID3D11InputLayout> zlayout=ia;
        ComPtr<ID3D11Texture2D> local;
        ComPtr<ID3D11DepthStencilView> privateZ;
        if(zcode) {
            if(!zcode->Valid())return false;
            CHECK12(device->CreateVertexShader(zcode->vertex,sizeof(zcode->vertex),nullptr,&zvs));
            CHECK12(device->CreatePixelShader(zcode->pixel,sizeof(zcode->pixel),nullptr,&zps));
            const D3D11_INPUT_ELEMENT_DESC pos{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
            CHECK12(device->CreateInputLayout(&pos,1,zcode->vertex,sizeof(zcode->vertex),&zlayout));
        } else {
            // The no-asset WARP control uses the generated vertex program
            // and a GPU copy of exactly the same D32 bits.
            D3D11_TEXTURE2D_DESC d{};
            D3D11_DEPTH_STENCIL_VIEW_DESC v{};
            targets[7]->GetDesc(&d);dsv->GetDesc(&v);
            d.MiscFlags=0;
            CHECK12(device->CreateTexture2D(&d,nullptr,&local));
            CHECK12(device->CreateDepthStencilView(local.Get(),&v,&privateZ));
        }
        D3D11_QUERY_DESC q{};q.Query=D3D11_QUERY_OCCLUSION;
        ComPtr<ID3D11Query> query;
        CHECK12(device->CreateQuery(&q,&query));
        auto update=[&](float z,float x) {
            const float m[]={1,0,0,0, 0,1,0,0, 0,0,1,0, x,0,z,1};
            draw.Transform(m);
            dc->UpdateSubresource(world.Get(),0,nullptr,draw.world,0,0);
        };
        auto depthOnly=[&](ID3D11DepthStencilView* target) {
            dc->OMSetRenderTargets(0,nullptr,target);
            dc->IASetInputLayout(zlayout.Get());
            dc->VSSetShader(zvs.Get(),nullptr,0);dc->PSSetShader(zps.Get(),nullptr,0);
            dc->DrawIndexed(6,0,0);
            dc->OMSetRenderTargets(0,nullptr,nullptr);
        };
        // Two additional controls use the deferred producer, followed
        // by a depth-tested draw and then an independent blend-only draw.
        Renderer color;
        D3D11_DEPTH_STENCIL_DESC noZ{};
        noZ.DepthEnable=FALSE;noZ.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;noZ.DepthFunc=D3D11_COMPARISON_ALWAYS;
        ComPtr<ID3D11DepthStencilState> colorOnly;
        CHECK12(device->CreateDepthStencilState(&noZ,&colorOnly));
        D3D11_BLEND_DESC mix{};
        mix.IndependentBlendEnable=TRUE;
        for(UINT i=0;i<8;++i) {
            auto& t=mix.RenderTarget[i];
            t.BlendEnable=i<5;
            t.SrcBlend=D3D11_BLEND_ONE;t.DestBlend=D3D11_BLEND_BLEND_FACTOR;
            t.SrcBlendAlpha=D3D11_BLEND_ZERO;t.DestBlendAlpha=D3D11_BLEND_ONE;
            t.BlendOp=t.BlendOpAlpha=D3D11_BLEND_OP_ADD;t.RenderTargetWriteMask=i<5 ? 15 : 0;
        }
        ComPtr<ID3D11BlendState> blendAfter;
        CHECK12(device->CreateBlendState(&mix,&blendAfter));
        const FLOAT factors[]={.3f,.5f,.7f,.5f};
        unsigned failed=0;
        for(UINT phase=0;phase<(zcode ? 3u : 1u);++phase)for(UINT step=0;step<6;++step) {
            Bytes image[2];
            UINT64 visible[2]{};
            for(UINT pass=0;pass<2;++pass) {
                Bind(1.f);
                if(step%3!=0) {
                    update(.1f,step%3==1 ? 0.f : .06f);
                    dc->DrawIndexed(6,0,0);
                }
                update(-.05f,step<3 ? 0.f : -.04f);
                if(phase) {
                    if(!pass)dc->DrawIndexed(6,0,0);
                    else {
                        Stats stats{};
                        if(!color.Run(dc.Get(),6,stats) || !Bound() ||
                           stats.sharedTargets!=(shared ? 127u : 0u) ||
                           (stats.depthCopies!=2 && stats.depthCopies!=4))return false;
                    }
                } else if(!pass) {
                    depthOnly(dsv.Get());
                    Bind(1.f,false);
                } else if(zcode) {
                    // Force the four-copy fallback once per target style.
                    frame.allowPaired=step!=2;
                    crew::field12::Stats info{};
                    if(!producer.Run(dc.Get(),*zcode,frame,info) || info.issued!=1 || info.indices!=6 || !Bound() ||
                       info.directDepth || (!frame.allowPaired && info.pairedDepth) ||
                       info.depthCopies!=(info.pairedDepth ? 2u : 4u) ||
                       info.depthBytes!=UINT64(kW)*kH*4*info.depthCopies) {
                        std::printf("depth handoff refused %s %08lX\n",info.failure ? info.failure : "unknown",info.error);
                        return false;
                    }
                } else {
                    dc->CopyResource(local.Get(),targets[7].Get());
                    depthOnly(privateZ.Get());
                    dc->CopyResource(targets[7].Get(),local.Get());
                    Bind(1.f,false);
                }
                // The probe draw is farther than the new occluder but
                // nearer than the old one. LEQUAL must reject its overlap.
                update(0.f,0.f);
                if(phase==2) {
                    dc->OMSetDepthStencilState(colorOnly.Get(),0);
                    dc->OMSetBlendState(blendAfter.Get(),factors,~0u);
                }
                dc->Begin(query.Get());
                dc->DrawIndexed(6,0,0);
                dc->End(query.Get());
                if(!Snapshot(image[pass]) ||
                   dc->GetData(query.Get(),&visible[pass],sizeof(UINT64),0)!=S_OK)return false;
            }
            const bool same=visible[0]==visible[1] && image[0]==image[1];
            const bool shouldBeHidden=phase!=2 && step<3;
            if(!same || shouldBeHidden!=(visible[0]==0))++failed;
            std::printf("terrain handoff native=%d shared=%d phase=%u step=%u live=%llu expected=%llu exact=%d\n",
                        zcode!=nullptr,shared,phase,step,visible[1],visible[0],same);
        }
        return !failed;
    }
    bool Bound() const {
        ComPtr<ID3D11VertexShader> v;
        ComPtr<ID3D11PixelShader> p;
        ComPtr<ID3D11DepthStencilView> z;
        dc->VSGetShader(&v,nullptr,nullptr);dc->PSGetShader(&p,nullptr,nullptr);
        ID3D11RenderTargetView* live[7]{};
        dc->OMGetRenderTargets(7,live,&z);
        bool same=z.Get()==dsv.Get() && v.Get()==vs.Get() && p.Get()==ps.Get();
        for(UINT i=0;i<7;++i) {
            same=live[i]==rtv[i].Get() && same;
            if(live[i])live[i]->Release();
        }
        ComPtr<ID3D11InputLayout> layout;
        ComPtr<ID3D11Buffer> vertex,index,b0,b1,p0,p2;
        UINT stride=0,vo=0,io=0;DXGI_FORMAT format{};
        dc->IAGetInputLayout(&layout);dc->IAGetIndexBuffer(&index,&format,&io);
        dc->IAGetVertexBuffers(0,1,&vertex,&stride,&vo);
        dc->VSGetConstantBuffers(0,1,&b0);dc->VSGetConstantBuffers(1,1,&b1);
        dc->PSGetConstantBuffers(0,1,&p0);dc->PSGetConstantBuffers(2,1,&p2);
        if(!same || vertex.Get()!=vb.Get() || index.Get()!=ib.Get() || stride!=24 || vo || io ||
           layout.Get()!=ia.Get() || format!=DXGI_FORMAT_R16_UINT || b0.Get()!=system.Get() ||
           b1.Get()!=world.Get() || p0.Get()!=system.Get() || p2.Get()!=user.Get())return false;
        for(UINT i=0;i<desc.arrays+4;++i) {
            ComPtr<ID3D11ShaderResourceView> srv;
            dc->PSGetShaderResources(i,1,&srv);
            if(srv.Get()!=views[i].Get())return false;
        }
        for(UINT i=0;i<2;++i) {
            ComPtr<ID3D11SamplerState> s;
            dc->PSGetSamplers(i,1,&s);if(s.Get()!=sampler.Get())return false;
        }
        UINT mask=0;
        ComPtr<ID3D11DepthStencilState> dz;
        ComPtr<ID3D11BlendState> blendState;
        ComPtr<ID3D11RasterizerState> rasterState;
        dc->OMGetDepthStencilState(&dz,nullptr);
        dc->OMGetBlendState(&blendState,nullptr,&mask);
        dc->RSGetState(&rasterState);
        return mask==~0u && dz.Get()==test.Get() && blendState.Get()==blend.Get() && rasterState.Get()==raster.Get();
    }
    bool Snapshot(Bytes& bytes) {
        bytes.clear();
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        for(UINT i=0;i<8;++i) {
            dc->CopyResource(read[i].Get(),targets[i].Get());
            D3D11_MAPPED_SUBRESOURCE m{};CHECK12(dc->Map(read[i].Get(),0,D3D11_MAP_READ,0,&m));
            const UINT row=kW*((i==2 || i==4) ? 8u : 4u);
            for(UINT y=0;y<kH;++y) {
                const auto* data=static_cast<const unsigned char*>(m.pData)+m.RowPitch*y;
                bytes.insert(bytes.end(),data,data+row);
            }
            dc->Unmap(read[i].Get(),0);
        }
        return true;
    }
    // Exactly 614 covered pixels at the observed LEQUAL boundary.
    // Other pixels start one positive D32 representation nearer than
    // the mesh. No tolerance is used for either the depth or colours.

    bool Edge(const Bytes& vertex,const Bytes& pixel,bool hardware) {
        compressed=true;
        shared=true;
        if(!Setup(vertex,pixel,hardware))return false;
        constexpr UINT n=32, count=n*n*6;
        std::vector<Vertex> mesh;
        std::vector<unsigned short> indices;
        for(UINT y=0;y<=n;++y)for(UINT x=0;x<=n;++x) {
            float dx=float(x)/float(n),dy=float(y)/float(n);
            const auto corner=static_cast<unsigned short>(mesh.size());
            mesh.push_back({-.87f+1.64f*dx,-.75f+1.49f*dy,.1f+.55f*dx+.2f*dy+.025f*float((x^y)&3u),
                            0.f,1.f,0.f});
            if(y<n && x<n)for(UINT k:{0u,n+1,1u,1u,n+1,n+2})indices.push_back(static_cast<unsigned short>(corner+k));
        }
        if(!Buffer(vb,mesh.data(),UINT(mesh.size()*sizeof(Vertex)),D3D11_BIND_VERTEX_BUFFER) ||
           !Buffer(ib,indices.data(),UINT(indices.size()*sizeof(unsigned short)),D3D11_BIND_INDEX_BUFFER))return false;
        D3D11_TEXTURE2D_DESC d{};d.Width=kW;d.Height=kH;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_R32_FLOAT;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> start;
        CHECK12(device->CreateTexture2D(&d,nullptr,&start));
        Renderer comparison;
        for(unsigned mode=0;mode<6;++mode) {
            float sys[152]{},w[16]{};
            for(UINT j=0;j<16;j+=5)w[j]=sys[j]=sys[j+16]=sys[j+32]=1.f;
            const float a=float(mode);
            w[0]=.970147f;w[1]=-.172f;w[4]=.172f;w[5]=.970147f;
            w[3]=3275.104f*a;w[7]=495.071f*a;w[11]=-531.0175f*a;
            sys[3]=-w[3];sys[7]=-w[7];sys[11]=-w[11];
            sys[32]=.952f;sys[37]=.9475f;sys[42]=.95f;sys[46]=.08f;
            dc->UpdateSubresource(system.Get(),0,nullptr,sys,0,0);
            dc->UpdateSubresource(world.Get(),0,nullptr,w,0,0);
            Bind(1.f);dc->DrawIndexed(count,0,0);
            Bytes baseline;
            if(!Snapshot(baseline))return false;
            const auto* depth=baseline.data()+baseline.size()-4*kW*kH;
            std::vector<UINT> seeded(kW*kH,0);
            UINT visible=0;
            for(UINT k=0;k<seeded.size();++k) {
                const UINT pixelIndex=(k*41u)%UINT(seeded.size());
                UINT value=0;
                std::memcpy(&value,depth+4*pixelIndex,4);
                if(!value || value>=0x3f800000)continue;
                if(visible<614) {
                    seeded[pixelIndex]=value+((mode&1) && (k%2) ? 1u : 0u);
                    ++visible;
                } else seeded[pixelIndex]=value-1;
            }
            if(visible!=614)return false;
            dc->UpdateSubresource(start.Get(),0,nullptr,seeded.data(),4*kW,0);
            Bind(1.f);dc->CopyResource(targets[7].Get(),start.Get());
            Stats report{};
            if(!comparison.Run(dc.Get(),count,report,true,true) || !report.original || !Bound())return false;
            std::printf("edge mode=%u live=%llu private=%llu dx12=%llu mask=%x delta=%llu compared=%llu\n",mode,
                report.liveSamples,report.privateSamples,report.samples,report.differentMask,report.differentBytes,report.compared);
            if(report.liveSamples!=614 || report.Invalid() || report.compared!=baseline.size())return false;
        }
        return true;
    }
    bool BatchScene(const Bytes& vertex,const Bytes& pixel,const Bytes& secondary,bool hardware) {
        shared=true;compressed=true;largeArrays=true;
        if(!Setup(vertex,pixel,hardware))return false;
        ComPtr<ID3D11PixelShader> alt;
        CHECK12(device->CreatePixelShader(secondary.data(),secondary.size(),nullptr,&alt));
        OnPixel(alt.Get(),secondary.data(),secondary.size());
        Batch first,aborted;
        Batch* sequence=&first;
        if(!hardware)return !sequence->Open(dc.Get(),this,3) && sequence->Stopped();
        auto pass=[&](UINT testCase,bool batch,Bytes& output) {
            Bind(testCase ? 1.f : 0.f);
            if(batch && (!sequence->Open(dc.Get(),this,3) || sequence->Retire()))return false;
            const UINT end=testCase==5 ? 1u : 3u;
            for(UINT i=0;i<end;++i) {
                const float off=float(i)*.15f-.2f+float(testCase)*.005f;
                const float t[]={1,0,0,off, 0,1,0,0, 0,0,1,-float(i)*.02f, 0,0,0,1};
                const float dy=.008f*float(i+testCase);
                const Vertex moving[]={{-.85f,-.70f,.12f,0,1,0},{.7f,-.7f,.68f,0,1,0},
                                       {-.85f,.8f-dy,.22f,0,1,0},{.7f,.8f,.78f,0,1,0}};
                dc->UpdateSubresource(vb.Get(),0,nullptr,moving,0,0);
                dc->UpdateSubresource(world.Get(),0,nullptr,t,0,0);
                const bool alternate=i==1 && testCase!=4;
                dc->PSSetShader(alternate ? alt.Get() : ps.Get(),nullptr,0);
                if(!batch || !sequence->Take(dc.Get(),6))dc->DrawIndexed(6,0,0);
            }
            if(batch)sequence->Finish(testCase==5);
            if(!Bound())return false;
            return Snapshot(output);
        };
        auto cycle=[&](UINT testCase) {
            Bytes expected,actual;
            if(!pass(testCase,false,expected) || !pass(testCase,true,actual))return false;
            const auto& r=sequence->Report();
            std::printf("batch case=%u proof=%d approved=%d active=%d held=%u restored=%u declared=%u actual=%u "
                        "published=%d read=%llu samples=%llu/%llu/%llu mask=%X/%X/%X alias=%02X/%02X reason=%s equal=%d reused=%d\n",
                        testCase,r.proof,r.approved,r.complete,r.held,r.replayed,r.expected,r.recorded,r.submitted,
                        r.gpu.compared,r.gpu.liveSamples,r.gpu.privateSamples,r.gpu.samples,r.gpu.differentMask,
                        r.gpu.privateMask,r.gpu.replayMask,r.gpu.sharedTargets,r.gpu.sharedTextures,
                        r.reason ? r.reason : "ok",expected==actual,r.gpu.reusedCommands);
            if(actual!=expected)return false;
            if(testCase==0)return !r.approved && !r.submitted && !r.held;
            if(testCase==1)return r.approved && !r.submitted && !r.held && r.gpu.compared==expected.size() &&
                                  r.gpu.samples && !r.gpu.Invalid() && r.programs==3;
            if(testCase==4 || testCase==5)return r.replayed==1 && !r.submitted && sequence->Stopped();
            return r.approved && r.complete && r.submitted && r.held==3 && !r.replayed &&
                   r.gpu.reusedCommands==(testCase!=2) &&
                   !r.gpu.compared && r.gpu.sharedTargets==127 && r.gpu.sharedTextures==3 && r.gpu.depthCopies==2;
        };
        // Retirement is asynchronous. The game never waits here.
        // In this fixture poll the actual host return marker with a
        // bounded deadline before asserting the ownership was released.
        auto retired=[&]() {
            const auto deadline=GetTickCount64()+3000;
            while(!first.Retire() && GetTickCount64()<deadline)SwitchToThread();
            return first.Retire() && !first.Approved();
        };
        if(kW==3840)return cycle(1) && cycle(2) && cycle(3) && cycle(5) && retired();
        if(!cycle(0) || !cycle(1) || !cycle(2) || !cycle(3))return false;
        dc->OMSetRenderTargets(0,nullptr,nullptr);
        if(sequence->Open(dc.Get(),this,3) || !sequence->Approved())return false;
        if(!cycle(4) || !retired())return false;
        sequence=&aborted;
        if(!cycle(1) || !cycle(5))return false;
        const auto deadline=GetTickCount64()+3000;
        while(!aborted.Retire() && GetTickCount64()<deadline)SwitchToThread();
        if(!aborted.Retire())return false;

        // Five different donors, with one shared dynamic VB and one
        // shared world CB. The previous bindings must not be substituted
        // when the order changes. The result of a later ordinary draw
        // must agree on every pixel of all seven surfaces and depth.
        int owners[5]{};
        LeafStream stream;
        Batch trial;
        auto set=[&](unsigned leaf,unsigned mesh,bool changed) {
            const float off=float(mesh)*.15f-.2f+float(leaf)*.005f;
            const float t[]={1,0,0,off,0,1,0,0,0,0,1,-float(mesh)*.02f,0,0,0,1};
            const float dy=.008f*float(mesh+leaf);
            const Vertex moving[]={{-.85f,-.70f,.12f,0,1,0},{.7f,-.7f,.68f,0,1,0},
                                   {-.85f,.8f-dy,.22f,0,1,0},{.7f,.8f,.78f,0,1,0}};
            dc->UpdateSubresource(vb.Get(),0,nullptr,moving,0,0);
            dc->UpdateSubresource(world.Get(),0,nullptr,t,0,0);
            dc->PSSetShader(mesh==1 && !changed ? alt.Get() : ps.Get(),nullptr,0);
        };
        for(UINT k=0;k<5;++k) {
            const UINT count=k ? 3u : 1u;
            Bind(1.f);
            if(!trial.Open(dc.Get(),owners+k,count,true))return false;
            for(UINT j=0;j<count;++j) {
                set(k+1,j,false);
                if(trial.Take(dc.Get(),6))return false;
                dc->DrawIndexed(6,0,0);
            }
            trial.Finish();
            if(!trial.Approved() || !stream.Keep(trial,k+1,k+1) || !stream.Known(owners+k) ||
               !trial.Retire())return false;
        }
        auto runLeaves=[&](UINT turn,bool batch,Bytes& output) {
            Bind(1.f);
            const bool mismatch=turn==11;
            for(UINT k=0;k<5;++k) {
                const UINT leaf=turn==9 ? 4-k : k;
                const UINT count=leaf ? 3u : 1u;
                const bool last=mismatch && k==2;
                if(batch && !stream.Open(dc.Get(),owners+leaf,count,turn))return false;
                for(UINT j=0;j<count;++j) {
                    const bool changed=last && j==1;
                    set(leaf+turn,j,changed);
                    if(batch && (!last || j<2)) {
                        const bool held=stream.Take(dc.Get(),6);
                        if(held==changed)return false;
                        if(held)continue;
                    }
                    dc->DrawIndexed(6,0,0);
                }
                if(batch && !last && !stream.Close())return false;
            }
            if(batch && !stream.Flush())return false;
            if(!Bound())return false;
            set(1,2,false);dc->DrawIndexed(6,0,0);
            return Snapshot(output);
        };
        for(UINT turn=7;turn<=11;++turn) {
            stream.BeginView(turn,true);
            Bytes host,combined;
            const auto before=stream.Totals();
            if(!runLeaves(turn,false,host) || !runLeaves(turn,true,combined) || combined!=host)return false;
            const auto& after=stream.Totals();
            const auto expected=turn==11 ? 6u : 13u;
            if(after.stopped || after.draws-before.draws!=expected || after.groups!=before.groups+1 ||
               after.merged!=before.merged+1 || after.peak!=5 ||
               after.replayed-before.replayed!=(turn==11 ? 5 : 0))return false;
            if(turn==8 && after.reused!=before.reused+1)return false;
            if(turn==11 && (stream.Known(owners+2) || after.misses!=1))return false;
            std::printf("field stream view=%u leaves=%llu issued=%llu replayed=%llu depthCopies=2 equal=1\n",
                turn,after.leaves-before.leaves,after.draws-before.draws,after.replayed-before.replayed);
        }
        // A hidden middle row is never silently licensed by its two
        // visible neighbours. Prove the two independent sections, then
        // make the middle triangle visible and let the stock device
        // consume and update the returned D32 between them.
        int splitOwner=0;
        Bind(1.f);
        if(!trial.Open(dc.Get(),&splitOwner,3,true))return false;
        for(UINT j=0;j<3;++j) {
            set(1,j,false);
            if(j==1) {
                const Vertex flat[]={{0,0,.5f,0,1,0},{0,0,.5f,0,1,0},{0,0,.5f,0,1,0},{0,0,.5f,0,1,0}};
                dc->UpdateSubresource(vb.Get(),0,nullptr,flat,0,0);
            }
            if(trial.Take(dc.Get(),6))return false;
            dc->DrawIndexed(6,0,0);
        }
        trial.Finish();
        if(trial.Approved() || !trial.Report().screened || trial.Report().visibleMask!=5 ||
           trial.Report().gpu.compared || trial.Report().gpu.Invalid() ||
           stream.Keep(trial,6,12) || stream.Known(&splitOwner))return false;
        const auto drained=GetTickCount64()+3000;
        while(!trial.Retire() && GetTickCount64()<drained)SwitchToThread();
        if(!trial.Retire())return false;
        for(UINT j:{0u,2u}) {
            Bind(1.f);
            if(!trial.Open(dc.Get(),&splitOwner,1,true))return false;
            set(1,j,false);
            if(trial.Take(dc.Get(),6))return false;
            dc->DrawIndexed(6,0,0);trial.Finish();
            if(!trial.Approved() || !trial.Report().gpu.compared ||
               !stream.Keep(trial,7+j,13+j,MeshSection(3,j)) || !trial.Retire())return false;
        }
        if(stream.Known(&splitOwner,MeshSection(3,1)) || stream.Known(&splitOwner) ||
           stream.Known(&splitOwner,MeshSection(2,0)))return false;
        Bytes reference,withSplit;
        const auto before=stream.Totals();
        for(bool native:{false,true}) {
            Bind(1.f);
            for(UINT j=0;j<3;++j) {
                set(2,j,false);
                if(!native || j==1)dc->DrawIndexed(6,0,0);
                else if(!stream.Open(dc.Get(),&splitOwner,1,17,MeshSection(3,j)) ||
                        !stream.Take(dc.Get(),6) || !stream.Close() || !stream.Flush())return false;
            }
            if(!Snapshot(native ? withSplit : reference))return false;
        }
        if(reference!=withSplit || stream.Totals().draws!=before.draws+2)return false;
        std::puts("field partial visibility 101: two new independent proofs, hidden row stays host, live consumer equal");
        const auto retireAt=GetTickCount64()+3000;
        while(!stream.Retire() && GetTickCount64()<retireAt)SwitchToThread();
        return stream.Retire() && !stream.Known(owners);
    }
    bool Verify(const Bytes& vertex,const Bytes& pixel,bool hardware) {
        if(!Setup(vertex,pixel,hardware))return false;
        Bytes blank,expected;
        Bind(1.f);if(!Snapshot(blank))return false;
        Bind(1.f);
        Observe(dc.Get(),6,vertex.data());
        dc->DrawIndexed(6,0,0);
        if(!Snapshot(expected) || expected==blank)return false;
        const auto depth=expected.size()-kW*kH*4;
        UINT covered=0;
        for(std::size_t i=depth;i<expected.size();i+=4)if(std::memcmp(expected.data()+i,blank.data()+i,4))++covered;
        std::printf("original terrain pixels=%u, bytes across 7 MRT + depth=%zu\n",covered,expected.size());
        if(covered<=100)return false;
        Renderer renderer,comparison;
        for(float z:{1.f,.42f,0.f}) {
            Bind(z);dc->DrawIndexed(6,0,0);if(!Snapshot(expected))return false;
            Bind(z);
            Stats proof{};
            if(!comparison.Run(dc.Get(),6,proof,true) || proof.sharedTargets || !proof.original || !Bound() ||
               proof.compared!=expected.size() || proof.Invalid() || proof.differentBytes ||
               proof.privateBytes || proof.replayBytes || proof.samples!=proof.liveSamples || (z==1.f && proof.liveSamples!=covered) ||
               (z==1.f && !proof.coverage)) {
                std::printf("proof refused %s %08lX mask=%X diff=%llu covered=%llu\n",
                            proof.reason ? proof.reason : "mismatch",proof.status,proof.differentMask,
                            proof.differentBytes,proof.coverage);return false;
            }
            // Automatic search uses only an 8-byte counter for a
            // completely hidden draw. Visible candidates must still
            // reproduce every channel and preserve the original result.
            Bind(z);
            Stats scanned{};
            if(!comparison.Run(dc.Get(),6,scanned,true,true) || !scanned.original || !Bound() ||
               scanned.Invalid() || scanned.differentBytes || scanned.privateBytes || scanned.replayBytes ||
               (z==0.f ? (scanned.samples || scanned.compared || scanned.coverage) :
                        (!scanned.samples || scanned.compared!=expected.size() || !scanned.coverage)) ||
               (z==1.f && scanned.samples!=covered))return false;
            if(z==1.f) {
                Stats skipped{};
                Bind(z);
                if(!comparison.Run(dc.Get(),6,skipped,true,true,614) || skipped.samples!=covered ||
                   !skipped.original || skipped.compared || skipped.coverage || skipped.Invalid() || !Bound())return false;
            }
            Bytes originalResult;
            if(!Snapshot(originalResult) || originalResult!=expected)return false;
            Bind(z);
            Stats stats{};
            if(!renderer.Run(dc.Get(),6,stats)) {
                std::printf("native field refused: %s %08lX\n",stats.reason ? stats.reason : "unknown",stats.status);
                return false;
            }
            const UINT inputs=shared ? (1u<<desc.arrays)-1u : 0u;
            const UINT available=shared ? 255u : 0u;
            // The host DSV can be shareable. It must never be a DX12 destination.
            if(stats.sharedTargets!=(available&127u) || stats.sharedTextures!=inputs ||
               proof.sharedTextures!=inputs || proof.availableTargets!=available ||
               stats.availableTargets!=available || scanned.availableTargets!=available ||
               scanned.sharedTargets || (stats.depthCopies!=2 && stats.depthCopies!=4))return false;
            Bytes actual;if(!Bound() || !Snapshot(actual))return false;
            if(expected!=actual) {
                unsigned diff=0;
                for(std::size_t i=0;i<actual.size();++i)if(expected[i]!=actual[i])++diff;
                std::printf("depth %g mismatches=%u\n",double(z),diff);return false;
            }
            std::printf("depth %g exact %zu bytes\n",double(z),actual.size());
        }
        return true;
    }
};

// Portable test fixture. Its original shaders exercise the same resource
// dimensions, structured strides and five outputs without any game data.

bool AutomaticSelection() {
    if(!Selection::Parse(L"auto",4).scan || Selection::Parse(L"1",1).target!=1 ||
       Selection::Parse(L"97",2).target!=97 || Selection::Parse(L"-1",2).target ||
       Selection::Parse(L"4294967296",10).target || Selection::Parse(nullptr,0).target)return false;
    Scan empty;
    Stats miss{};
    miss.original=true;
    unsigned tries=0;
    for(unsigned ms=0;ms<36000;++ms)if(empty.Choose(ms) && empty.Accept(1)) {
        if(empty.Stop(true,miss)!=(++tries==Scan::size))return false;
    }
    if(tries!=16 || empty.confirmed || empty.Choose(36000))return false;
    Scan live;
    Stats hit=miss;
    hit.compared=245760;hit.coverage=49;hit.samples=hit.liveSamples=hit.privateSamples=20;
    if(!Selection::Parse(L"find614",7).focus || Selection::Parse(L"find617",7).scan ||
       !Selection::Parse(L"sweep",5).sweep || Selection::Parse(L"sweet",5).scan)return false;
    auto bad=hit;
    ++bad.privateSamples;
    if(!bad.Invalid())return false;
    bad=hit;bad.inputs=4;if(!bad.Invalid())return false;
    bad=hit;bad.privateMask=128;if(!bad.Invalid())return false;
    for(unsigned ms=0;ms<18000;++ms) {
        if(!live.Choose(ms))continue;
        hit.program=ms>=5000 && ms<10000 && ms%2 ? 2u : 1u;
        if(!live.Accept(hit.program))continue;
        if((live.confirmed==1 && ms<5000) || (live.confirmed==2 && ms<10000))return false;
        const bool end=live.Stop(true,hit);
        if(end!=(live.confirmed==3))return false;
    }
    if(live.confirmed!=3 || live.signatures[0]!=1 || live.signatures[1]!=2 ||
       live.signatures[2]!=1 || live.Choose(20000))return false;
    Scan failed;
    hit.differentMask=2;
    return failed.Stop(true,hit) && !failed.confirmed && failed.Stop(false,miss);
}

bool SharedShapes() {
    D3D11_TEXTURE2D_DESC d{};
    d.Width=3840;d.Height=2160;d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
    d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;
    for(UINT i=0;i<7;++i) {
        d.Format=surfaces::formats[i];
        if(!surfaces::Target(i,d))return false;
        auto changed=d;
        changed.SampleDesc.Count=4;
        if(surfaces::Target(i,changed))return false;
        changed=d;changed.BindFlags|=D3D11_BIND_UNORDERED_ACCESS;
        if(surfaces::Target(i,changed))return false;
        changed=d;changed.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        if(surfaces::Target(i,changed))return false;
    }
    UINT header[36]{};
    header[0]=124;header[18]=32;header[19]=4;header[20]=0x30315844;
    header[31]=DXGI_FORMAT_BC1_UNORM;header[32]=D3D11_RESOURCE_DIMENSION_TEXTURE2D;
    const auto* raw=reinterpret_cast<const unsigned char*>(header);
    for(UINT width:{512u,1024u}) {
        header[2]=header[3]=width;
        header[6]=width==512 ? 10u : 11u;
        header[34]=width==512 ? 12u : 17u;
        SIZE_T bytes=0;
        for(UINT i=width;i;i>>=1)bytes+=8*((i+3)/4)*((i+3)/4)*header[34];
        if(!surfaces::Array(raw,raw+144,bytes,0) || surfaces::Array(raw,raw+144,bytes-1,0) ||
           surfaces::Array(raw,raw+120,bytes,0) || surfaces::Array(raw,raw+144,bytes,width/2))return false;
        header[34]--;
        if(surfaces::Array(raw,raw+144,bytes,0))return false;
    }
    return true;
}
bool Independent() {
    std::set<UINT> sections;
    for(UINT count=2;count<=kMaxMeshes;++count) {
        for(UINT i=0;i<count;++i) {
            const auto part=MeshSection(count,i);
            if(!sections.insert(part).second || !ValidSection(part,1) || ValidSection(part,2))return false;
        }
        if(ValidSection(MeshSection(count,count),1) || !ValidSection(0,count))return false;
    }
    if(ValidSection(MeshSection(kMaxMeshes+1,0),1) || ValidSection(0,0))return false;
    if(!SharedShapes())return false;
    if(!AutomaticSelection())return false;
    constexpr char source[]=R"(
cbuffer xgl_system : register(b0) {float4 camera[38];};
cbuffer xgl_transform : register(b1) {float4 world[4];};
cbuffer xgl_user_param : register(b2) {float4 terrain[7];};
Texture2DArray g_color_array:register(t0);
Texture2DArray g_N_array:register(t1);
SamplerState g_color_array_sampler:register(s0);
SamplerState g_N_array_sampler:register(s1);
struct Layer {uint4 v[5];};
StructuredBuffer<Layer> g_mass:register(t2);
StructuredBuffer<uint4> g_material_id_list:register(t3);
StructuredBuffer<Layer> g_materials:register(t4);
StructuredBuffer<float4x4> g_orientations:register(t5);
struct In {float4 pos:SV_POSITION;float3 eye:EYE_VECTOR;float3 view:VIEW_POSITION;float3 n:NORMAL;float3 p:LOCAL_POS;};
In vertex(float3 p:POSITION,float3 n:NORMAL) {
    In o;o.pos=float4(p+float3(world[0].w,world[1].w,world[2].w),world[3].w);o.eye=n;o.view=p;o.n=n;o.p=p;return o;
}
struct Out {float4 a:SV_TARGET0;float4 b:SV_TARGET1;float4 c:SV_TARGET2;float4 d:SV_TARGET3;float4 e:SV_TARGET4;};
Out pixel(In i) {
    Out o;float3 uv=float3(i.p.xy,0);
    o.a=g_color_array.Sample(g_color_array_sampler,uv);
    o.b=g_N_array.Sample(g_N_array_sampler,uv);
    o.c=float4(i.eye+i.n+camera[0].xyz,1);
    o.d=float4(g_mass[0].v[1].x/255.0,g_material_id_list[0].x,g_materials[0].v[0].x,g_orientations[0][0].x);
    o.e=float4(i.view,i.pos.z+terrain[0].x);return o;
}
)";
    auto compile=[](const char* code,const char* entry,const char* profile,Bytes& out) {
        ComPtr<ID3DBlob> blob;
        CHECK12(D3DCompile(code,std::strlen(code),"field resource fixture",nullptr,nullptr,entry,profile,
                           D3DCOMPILE_ENABLE_STRICTNESS,0,&blob,nullptr));
        const auto* first=static_cast<const unsigned char*>(blob->GetBufferPointer());
        out.assign(first,first+blob->GetBufferSize());
        return true;
    };
    Bytes vs,ps,bad;
    if(!compile(source,"vertex","vs_5_0",vs) || !compile(source,"pixel","ps_5_0",ps))return false;
    Program p{};
    if(VertexMatch(vs.data(),vs.size()) || !DescribePixel(ps.data(),ps.size(),p) ||
       p.system!=608 || p.user!=112 || p.arrays!=2 || p.outputs!=5)return false;
    std::string wrong(source);
    wrong[wrong.find("register(t5)")+10]='7';
    if(!compile(wrong.c_str(),"pixel","ps_5_0",bad) || DescribePixel(bad.data(),bad.size(),p))return false;
    if(DescribePixel(nullptr,0,p) || DescribePixel(vs.data(),vs.size(),p))return false;
    Fixture fixture;
    if(!fixture.Setup(vs,ps,false,false))return false;
    Batch unsupported;
    if(unsupported.Open(fixture.dc.Get(),&fixture,3) || !unsupported.Stopped())return false;
    Bytes blank,drawn,hidden;
    fixture.Bind(1.f);
    Renderer renderer;
    Stats rejected{};
    if(renderer.Run(fixture.dc.Get(),6,rejected,false,true) || rejected.original ||
       !rejected.reason || std::strcmp(rejected.reason,"coverage requires isolated targets"))return false;
    if(renderer.Run(fixture.dc.Get(),6,rejected,true) || rejected.original ||
       !rejected.reason || std::strcmp(rejected.reason,"shader signature") || !fixture.Bound())return false;
    if(renderer.Run(fixture.dc.Get(),5,rejected) || !fixture.Bound())return false;
    if(!fixture.Snapshot(blank))return false;
    fixture.Bind(1.f);fixture.dc->DrawIndexed(6,0,0);
    if(!fixture.Snapshot(drawn) || drawn.size()!=blank.size())return false;
    std::size_t offset=0;
    for(UINT i=0;i<8;++i) {
        const auto bytes=kW*kH*((i==2 || i==4) ? 8u : 4u);
        const bool changed=std::memcmp(drawn.data()+offset,blank.data()+offset,bytes)!=0;
        if(changed!=(i<5 || i==7))return false;
        offset+=bytes;
    }
    fixture.Bind(0.f);if(!fixture.Snapshot(blank))return false;
    fixture.Bind(0.f);fixture.dc->DrawIndexed(6,0,0);
    if(!fixture.Snapshot(hidden) || hidden!=blank)return false;
    if(!fixture.Handoff(nullptr))return false;
    std::puts("terrain WARP: 7 MRT, 5 writes, 2 preserved, depth rejection, resource signature and invalid slots passed");
    return true;
}
}
int main(int argc,char** argv) {
    if(argc==1)return Independent() ? 0 : 7;
    const bool large=argc==2 && !std::strcmp(argv[1],"--batch4k");
    const bool software=argc==2 && !std::strcmp(argv[1],"--batch-warp");
    const bool batch=large || software || (argc==2 && !std::strcmp(argv[1],"--batch"));
    const bool handoff=argc==2 && (!std::strcmp(argv[1],"--handoff") || !std::strcmp(argv[1],"--handoff-warp"));
    const bool hw=argc==2 && (!std::strcmp(argv[1],"--hardware") || !std::strcmp(argv[1],"--handoff"));
    const bool check=hw || handoff || (argc==2 && !std::strcmp(argv[1],"--warp"));
    if(argc!=2 || (!batch && !check && std::strcmp(argv[1],"--audit"))) {
        std::puts("SKIP: supply local Deferred pairs via --audit on binary stdin");
        return 77;
    }
    _setmode(_fileno(stdin),_O_BINARY);
    UINT n=0;
    if(std::fread(&n,sizeof(n),1,stdin)!=1 || !n || n>1024)return 1;

    if(batch) {
        Bytes vs,primary,also,secondary;
        if(n!=2 || !Read(vs) || !Read(primary) || !Read(also) || !Read(secondary) || vs!=also)return 11;
        if(large){kW=3840;kH=2160;}
        return Fixture{}.BatchScene(vs,primary,secondary,!software) ? 0 : 12;
    }
    std::set<UINT> variant;
    UINT arrays[3]{};
    std::set<std::pair<UINT,UINT>> constants;
    for(UINT i=0;i<n;++i) {
        Bytes vs,ps;
        if(!Read(vs) || !Read(ps))return 2;
        Program desc{};
        if(!VertexMatch(vs.data(),vs.size()) || !DescribePixel(ps.data(),ps.size(),desc)) {
            std::printf("invalid Deferred pair %u: %zu/%zu\n",i,vs.size(),ps.size());
            return 3;
        }
        if(desc.arrays<1 || desc.arrays>2 || desc.outputs!=5 || desc.bytes!=ps.size())return 4;
        if(handoff) {
            crew::field12::Programs depth{};
            if(std::fread(depth.vertex,1,sizeof(depth.vertex),stdin)!=sizeof(depth.vertex) ||
               std::fread(depth.pixel,1,sizeof(depth.pixel),stdin)!=sizeof(depth.pixel) || !depth.Valid())return 9;
            for(bool share:{false,true}) {
                Fixture test;
                test.shared=share;
                if(!test.Setup(vs,ps,hw) || !test.Handoff(&depth))return 10;
            }
        } else if(check) {
            if(hw && (desc.signature==0xB0CB5EE3 || desc.signature==0xADDCED94) &&
               !Fixture{}.Edge(vs,ps,hw))return 8;
            for(unsigned run=0;run<10;++run) {
                Fixture fixture;
                fixture.shared=run>=5;
                fixture.compressed=run%5>0;
                fixture.forced=run%5 ? run%5-1 : 0;
                std::printf("input=%u compressed=%d mip=%u\n",i,fixture.compressed,fixture.forced);
                if(!fixture.Verify(vs,ps,hw))return 6;
            }
        }
        ++arrays[desc.arrays];
        variant.insert(desc.signature);
        constants.emplace(desc.system,desc.user);
        vs[vs.size()-1]^=1;
        if(VertexMatch(vs.data(),vs.size()) || DescribePixel(vs.data(),vs.size(),desc) ||
           DescribePixel(ps.data(),64,desc))return 5;
    }
    std::printf("Deferred pairs=%u pixel variants=%zu oneArray=%u twoArrays=%u cb0/b2",n,variant.size(),arrays[1],arrays[2]);
    for(const auto& p:constants)std::printf(" %u/%u",p.first,p.second);
    std::puts("");
    return 0;
}
