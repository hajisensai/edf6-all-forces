// Explicit software-only integration fixture. The paired shaders are supplied
// on stdin by gpufx_instance12_native.py from the owner's local archive.
// There is no hardware fallback, exported shader data or game process.
#include "gpufx/gpufx_instance12.h"
#include "gpufx/gpufx_instance12_plan.h"
#include "gpufx/gpufx_extra_instances12_transport.h"
#include "gpufx/gpufx_extra_instances12_effect.h"
#include "gpufx/gpufx_shared12.h"
#include <dxgi1_4.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include <fcntl.h>
#include <io.h>
using Microsoft::WRL::ComPtr;
using namespace crew::instance12;

namespace {
using Bytes=std::vector<unsigned char>;
#define CHECK(test) do {if(!(test)){std::printf("FAIL %d: %s\n",__LINE__,#test);return false;}}while(0)
#define HR(call) do {auto h_=(call);if(FAILED(h_)){std::printf("FAIL %d %08lX: %s\n",__LINE__,h_,#call);return false;}}while(0)
constexpr UINT width=192,height=128;
constexpr DXGI_FORMAT formats[]={DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,
    DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
    DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R32_TYPELESS};
struct Vertex {
    float xyz[3];
    int index[4]{};
    float n[3]{0,0,1},b[3]{0,1,0},t[3]{1,0,0},uv[2]{.5f,.5f};
};
struct Fixture {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11Texture2D> out[8],stage[8];
    ComPtr<ID3D11RenderTargetView> rtv[7];
    ComPtr<ID3D11DepthStencilView> dsv;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11Buffer> vertex,stream,index,world,mat,transforms[2];
    ComPtr<ID3D11ShaderResourceView> structured[2],tex;
    ComPtr<ID3D11SamplerState> sampler;
    UINT pass=0,nIndices=3,nInstances=3;
    bool colour=false,map=false,rigid=false;
    UINT targetCount=7;
    const Program* lit=nullptr;
    unsigned sharedMask=0;

    bool Buffer(ID3D11Buffer** result,const void* data,UINT bytes,UINT bind,UINT stride=0) {
        D3D11_BUFFER_DESC d{};d.ByteWidth=bytes;d.BindFlags=bind;d.StructureByteStride=stride;
        if(stride)d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
        D3D11_SUBRESOURCE_DATA initial{data,0,0};
        HR(device->CreateBuffer(&d,data?&initial:nullptr,result));return true;
    }
    bool MapLayout(const Bytes& v) {
        constexpr auto a=D3D11_INPUT_PER_VERTEX_DATA;
        constexpr auto half=DXGI_FORMAT_R16G16B16A16_FLOAT;
        const D3D11_INPUT_ELEMENT_DESC elements[]={
            {"BINORMAL",0,half,0,0,a,0},{"TANGENT",0,half,0,8,a,0},{"NORMAL",0,half,0,16,a,0},
            {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,24,a,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,36,a,0},
            {"BLENDWEIGHT",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,44,a,0},
            {"BLENDINDICES",0,DXGI_FORMAT_R8G8B8A8_UINT,0,60,a,0}};
        HR(device->CreateInputLayout(elements,7,v.data(),v.size(),&layout));
        KeepLayout(layout.Get(),elements,7);
        struct MapVertex {
            unsigned short axes[12]{0,0x3c00,0,0,0x3c00,0,0,0,0,0,0x3c00,0};
            float point[3]{},uv[2]{.5f,.5f},weight[4]{1,0,0,0};
            unsigned char indices[4]{};
        };
        static_assert(sizeof(MapVertex)==64);
        MapVertex values[48]{};
        unsigned short indices[48]{};
        for(UINT i=0;i<48;++i) {
            const float x=i%3==0?-.82f:i%3==1?0.f:.82f;
            values[i].point[0]=(i/3)&1u ? -x : x;
            values[i].point[1]=i%3==1?.78f:-.78f;
            values[i].point[2]=.48f;
            // Exercise the highest possible unsigned-byte index, not
            // only a degenerate zero-weight/zero-index sample.
            if(sharedMask==0x7F)values[i].indices[0]=255;
            indices[i]=static_cast<unsigned short>(i);
        }
        CHECK(Buffer(&vertex,values,sizeof(values),D3D11_BIND_VERTEX_BUFFER));
        CHECK(Buffer(&index,indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER));
        D3D11_BUFFER_DESC streamDesc{};
        streamDesc.ByteWidth=1048576;streamDesc.Usage=D3D11_USAGE_DYNAMIC;
        streamDesc.BindFlags=D3D11_BIND_VERTEX_BUFFER;streamDesc.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        HR(device->CreateBuffer(&streamDesc,nullptr,&stream));
        return true;
    }
    bool MapTexture(UINT slot,DXGI_FORMAT format) {
        D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=16;td.MipLevels=4;td.ArraySize=td.SampleDesc.Count=1;
        td.Format=format;td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        UINT pixels[64]{};for(auto& pixel:pixels)pixel=0xFFA1934Cu;
        const UINT bytes=format==DXGI_FORMAT_BC1_UNORM?8:16;
        D3D11_SUBRESOURCE_DATA data[4]{};
        for(UINT i=0;i<4;++i)data[i]={pixels,(i>=2?1u:4u>>i)*bytes,0};
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> view;
        HR(device->CreateTexture2D(&td,data,&texture));
        HR(device->CreateShaderResourceView(texture.Get(),nullptr,&view));
        dc->PSSetShaderResources(slot,1,view.GetAddressOf());
        return true;
    }
    bool MapMatrices() {
        std::vector<float> poses(9000*8);
        const UINT target=sharedMask==0x7F ? 255u:0u;
        poses[8*target+3]=poses[8*target+7]=1;
        std::vector<float> basis(16*(target+1));
        for(UINT i=0;i<4;++i)basis[16*target+5*i]=1;
        for(UINT i=0;i<2;++i) {
            D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
            b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;b.StructureByteStride=i?64:32;
            b.ByteWidth=i?64*(target+1):288000;
            D3D11_SUBRESOURCE_DATA raw{i?basis.data():poses.data(),0,0};
            HR(device->CreateBuffer(&b,&raw,&transforms[i]));
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};
            d.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;d.BufferEx.NumElements=i?target+1:9000;
            HR(device->CreateShaderResourceView(transforms[i].Get(),&d,&structured[i]));
        }
        return true;
    }
#include "gpufx_extra_instances12_warp.inc"
    bool Init(const Bytes& v,const Bytes& p,UINT selected,UINT fixture) {
        rigid=fixture==5 || fixture==6;
        CHECK(fixture<=6);
        pass=selected;colour=pass==1 || pass==forward::stage;
        if(pass==forward::stage && !rigid) {
            lit=Match({UINT(v.size()),Stamp(v.data(),v.size())},{UINT(p.size()),Stamp(p.data(),p.size())});
            CHECK(lit && lit->lighting && !lit->debris && fixture<=2);
        }
        targetCount=colour ? (pass==forward::stage?1u:fixture==5?5u:7u) : 0u;
        const bool bc=fixture==1 || (rigid && fixture==5);
        map=fixture>=2 && !rigid;
        sharedMask=fixture==3?0x7Fu:fixture==4?0x6Fu:0u;
        CHECK(!sharedMask || colour);
        if(map){nIndices=48;nInstances=1;}
        D3D_FEATURE_LEVEL level{};
        HR(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS,
                             nullptr,0,D3D11_SDK_VERSION,&device,&level,&dc));
        ComPtr<IDXGIDevice> dxgi;ComPtr<IDXGIAdapter> adapter;ComPtr<IDXGIAdapter1> adapter1;
        HR(device.As(&dxgi));HR(dxgi->GetAdapter(&adapter));HR(adapter.As(&adapter1));
        DXGI_ADAPTER_DESC1 desc{};HR(adapter1->GetDesc1(&desc));
        CHECK((desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0);
        HR(device->CreateVertexShader(v.data(),v.size(),nullptr,&vs));
        HR(device->CreatePixelShader(p.data(),p.size(),nullptr,&ps));
        KeepProgram(vs.Get(),v.data(),v.size());KeepProgram(ps.Get(),p.data(),p.size());
        constexpr auto f3=DXGI_FORMAT_R32G32B32_FLOAT;
        constexpr auto a=D3D11_INPUT_PER_VERTEX_DATA;
        const D3D11_INPUT_ELEMENT_DESC elements[]={
            {"POSITION",0,f3,0,0,a,0},{"BLENDINDICES",0,DXGI_FORMAT_R32G32B32A32_SINT,0,12,a,0},
            {"NORMAL",0,f3,0,28,a,0},{"BINORMAL",0,f3,0,40,a,0},{"TANGENT",0,f3,0,52,a,0},
            {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,64,a,0},
            {"TEXCOORD",1,DXGI_FORMAT_R32G32_FLOAT,0,64,a,0},
            {"TEXCOORD",2,DXGI_FORMAT_R32G32_FLOAT,0,64,a,0},
            {"TEXCOORD",3,DXGI_FORMAT_R32G32_FLOAT,0,64,a,0},
            {"INSTANCING_change_color",0,f3,1,0,D3D11_INPUT_PER_INSTANCE_DATA,1},
            {"INSTANCING_interior_random_seed",0,DXGI_FORMAT_R32_FLOAT,1,12,D3D11_INPUT_PER_INSTANCE_DATA,1}};
        if(map) {CHECK(MapLayout(v));}
        else if(rigid) {CHECK(DebrisLayout(v));}
        else {
            HR(device->CreateInputLayout(elements,UINT(std::size(elements)),v.data(),v.size(),&layout));
            KeepLayout(layout.Get(),elements,UINT(std::size(elements)));
        }
        const Vertex vertices[]={{{-.22f,-.6f,.48f}},{{0,.6f,.48f}},{{.22f,-.6f,.48f}}};
        const unsigned short indices[]={0,1,2};
        const float colours[][4]={{0,0,0,0},{.95f,.25f,.5f,1},{.1f,1,.5f,1},{1,1,1,1}};
        if(!map) {
            CHECK(Buffer(&vertex,vertices,sizeof(vertices),D3D11_BIND_VERTEX_BUFFER));
            if(!rigid)CHECK(Buffer(&stream,colours,sizeof(colours),D3D11_BIND_VERTEX_BUFFER));
            CHECK(Buffer(&index,indices,sizeof(indices),D3D11_BIND_INDEX_BUFFER));
        }
        float camera[152]{},material[32]{};
        for(UINT k=0;k<9;++k)for(UINT i=0;i<4;++i)camera[k*16+i*5]=1;
        for(auto& value:material)value=1;
        const UINT bones=1;if(!rigid)std::memcpy(material,&bones,sizeof(bones));
        CHECK(Buffer(&world,camera,sizeof(camera),D3D11_BIND_CONSTANT_BUFFER));
        CHECK(Buffer(&mat,material,map?48u:rigid?80u:UINT(sizeof(material)),D3D11_BIND_CONSTANT_BUFFER));
        const float poses[][8]={{0,0,0,0,0,0,0,0},{0,0,0,1,-.55f,0,0,1},
                                {0,0,0,1,0,0,0,1},{0,0,0,1,.55f,0,0,1}};
        float basis[2][16]{};for(UINT i=0;i<4;++i)basis[1][5*i]=1;
        if(map){CHECK(MapMatrices());}
        else if(!rigid) {
            CHECK(Buffer(&transforms[0],poses,sizeof(poses),D3D11_BIND_SHADER_RESOURCE,32));
            CHECK(Buffer(&transforms[1],basis,sizeof(basis),D3D11_BIND_SHADER_RESOURCE,64));
        }
        if(!map && !rigid)for(UINT i=0;i<2;++i) {
            D3D11_SHADER_RESOURCE_VIEW_DESC d{};
            d.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;d.Buffer.FirstElement=1;d.Buffer.NumElements=i?1:3;
            HR(device->CreateShaderResourceView(transforms[i].Get(),&d,&structured[i]));
        }
        for(UINT i=colour ? 0u:7u;i<8;++i) {
            D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;
            d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;d.Format=pass==forward::stage && !i?DXGI_FORMAT_R16G16B16A16_FLOAT:formats[i];
            d.BindFlags=i==7?D3D11_BIND_DEPTH_STENCIL:D3D11_BIND_RENDER_TARGET;
            if(pass==3)d.ArraySize=4;
            const bool share=(sharedMask&(1u<<i))!=0;
            if(share) {
                d.BindFlags|=D3D11_BIND_SHADER_RESOURCE;
                d.MiscFlags=crew::post12::kSharedFlags;
            }
            HR(device->CreateTexture2D(&d,nullptr,&out[i]));
            if(share)CHECK(crew::post12::AttachShared(out[i].Get()));
            if(i==7) {
                D3D11_DEPTH_STENCIL_VIEW_DESC z{};z.Format=DXGI_FORMAT_D32_FLOAT;
                z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
                if(pass==3) {
                    z.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2DARRAY;z.Texture2DArray.ArraySize=1;
                    for(UINT slice=0;slice<4;++slice) {
                        z.Texture2DArray.FirstArraySlice=slice;
                        ComPtr<ID3D11DepthStencilView> other;
                        HR(device->CreateDepthStencilView(out[i].Get(),&z,&other));
                        dc->ClearDepthStencilView(other.Get(),D3D11_CLEAR_DEPTH,.125f*(slice+1),0);
                    }
                    z.Texture2DArray.FirstArraySlice=2;
                }
                HR(device->CreateDepthStencilView(out[i].Get(),&z,&dsv));
            } else HR(device->CreateRenderTargetView(out[i].Get(),nullptr,&rtv[i]));
            d.BindFlags=d.MiscFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            HR(device->CreateTexture2D(&d,nullptr,&stage[i]));
        }
        D3D11_TEXTURE2D_DESC td{};td.Width=td.Height=8;td.MipLevels=4;td.ArraySize=td.SampleDesc.Count=1;
        td.Format=bc?DXGI_FORMAT_BC1_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM;
        td.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        UINT pixels[64]{};for(auto& pixel:pixels)pixel=0xFFA1934Cu;
        D3D11_SUBRESOURCE_DATA data[4]{};
        for(UINT i=0;i<4;++i)data[i]={pixels,bc?(i?8u:16u):(32u>>i),0};
        ComPtr<ID3D11Texture2D> texture;
        HR(device->CreateTexture2D(&td,data,&texture));HR(device->CreateShaderResourceView(texture.Get(),nullptr,&tex));
        D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxAnisotropy=1;sd.ComparisonFunc=D3D11_COMPARISON_ALWAYS;sd.MaxLOD=10;
        HR(device->CreateSamplerState(&sd,&sampler));
        ID3D11RenderTargetView* coloursOut[7]{};for(UINT i=0;i<7;++i)coloursOut[i]=rtv[i].Get();
        dc->OMSetRenderTargets(targetCount,colour?coloursOut:nullptr,dsv.Get());
        D3D11_RASTERIZER_DESC rd{};rd.CullMode=D3D11_CULL_NONE;rd.FillMode=D3D11_FILL_SOLID;
        rd.ScissorEnable=TRUE;rd.DepthClipEnable=TRUE;
        if(map)rd.CullMode=D3D11_CULL_FRONT;
        ComPtr<ID3D11RasterizerState> raster;HR(device->CreateRasterizerState(&rd,&raster));
        dc->RSSetState(raster.Get());
        D3D11_VIEWPORT area{0,0,float(width),float(height),0,1};dc->RSSetViewports(1,&area);
        const D3D11_RECT rect{4,8,width-4,height-8};dc->RSSetScissorRects(1,&rect);
        dc->IASetInputLayout(layout.Get());
        dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ID3D11Buffer* verticesIn[]={vertex.Get(),stream.Get()};
        const UINT strides[]={map?64u:UINT(sizeof(Vertex)),map?0u:rigid?32u:16u},offsets[]={0,map?275024u:rigid?32u:16u};
        dc->IASetVertexBuffers(0,2,verticesIn,strides,offsets);
        dc->IASetIndexBuffer(index.Get(),DXGI_FORMAT_R16_UINT,0);
        dc->VSSetShader(vs.Get(),nullptr,0);dc->PSSetShader(ps.Get(),nullptr,0);
        dc->VSSetConstantBuffers(0,1,world.GetAddressOf());dc->PSSetConstantBuffers(0,1,world.GetAddressOf());
        dc->VSSetConstantBuffers(2,1,mat.GetAddressOf());dc->PSSetConstantBuffers(2,1,mat.GetAddressOf());
        for(UINT i=0;i<2;++i)dc->VSSetShaderResources(i,1,structured[i].GetAddressOf());
        for(UINT i=0;i<(rigid?4u:SamplerTables::slots);++i) {
            dc->PSSetShaderResources(rigid?i:i+2,1,tex.GetAddressOf());dc->PSSetSamplers(i,1,sampler.GetAddressOf());
        }
        if(rigid && pass==forward::stage)CHECK(DebrisLights());
        if(map) {
            CHECK(MapTexture(2,DXGI_FORMAT_BC7_UNORM));
            CHECK(MapTexture(3,DXGI_FORMAT_BC5_UNORM));
            CHECK(MapTexture(4,DXGI_FORMAT_BC1_UNORM));
            D3D11_BLEND_DESC bd{};bd.IndependentBlendEnable=TRUE;
            for(UINT i=0;i<8;++i) {
                auto& t=bd.RenderTarget[i];t.BlendEnable=(0x6Fu>>i)&1u;
                t.SrcBlend=t.SrcBlendAlpha=D3D11_BLEND_ONE;
                t.DestBlend=t.DestBlendAlpha=D3D11_BLEND_ZERO;
                t.BlendOp=t.BlendOpAlpha=D3D11_BLEND_OP_ADD;t.RenderTargetWriteMask=15;
            }
            ComPtr<ID3D11BlendState> blend;HR(device->CreateBlendState(&bd,&blend));
            dc->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);
            D3D11_DEPTH_STENCIL_DESC z{};z.DepthEnable=TRUE;
            z.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;z.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
            ComPtr<ID3D11DepthStencilState> state;HR(device->CreateDepthStencilState(&z,&state));
            dc->OMSetDepthStencilState(state.Get(),0);
        }
        if(lit) {
            CHECK(DebrisLights(2+lit->Materials(),lit->Materials(),lit->cubeArray));
            if(lit->auxiliary) {
                float matrix[16]{};for(UINT i=0;i<4;++i)matrix[5*i]=1;
                ComPtr<ID3D11Buffer> constants;
                CHECK(Buffer(&constants,matrix,sizeof(matrix),D3D11_BIND_CONSTANT_BUFFER));
                dc->VSSetConstantBuffers(10,1,constants.GetAddressOf());
                // Exercise a nonzero start so a copy of the backing
                // buffer rather than the shader view cannot pass.
                float values[4][20]{};
                for(UINT i=1;i<4;++i)values[i][0]=.25f*i;
                ComPtr<ID3D11Buffer> aux;
                CHECK(Buffer(&aux,values,sizeof(values),D3D11_BIND_SHADER_RESOURCE,80));
                D3D11_SHADER_RESOURCE_VIEW_DESC range{};
                range.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
                range.Buffer.FirstElement=1;range.Buffer.NumElements=3;
                ComPtr<ID3D11ShaderResourceView> source;
                HR(device->CreateShaderResourceView(aux.Get(),&range,&source));
                dc->VSSetShaderResources(2,1,source.GetAddressOf());
            }
        }
        return true;
    }
    void Clear() {
        const FLOAT value[]={.25f,.5f,.375f,1};
        if(colour)for(auto& r:rtv)dc->ClearRenderTargetView(r.Get(),value);
        dc->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,1,0);
    }
    bool Read(Bytes& bytes) {
        bytes.clear();
        for(UINT i=colour?0u:7u;i<8;++i) {
            dc->CopyResource(stage[i].Get(),out[i].Get());
            for(UINT slice=0;slice<(pass==3?4u:1u);++slice) {
                D3D11_MAPPED_SUBRESOURCE m{};
                HR(dc->Map(stage[i].Get(),slice,D3D11_MAP_READ,0,&m));
                for(UINT y=0;y<height;++y) {
                    const auto* line=static_cast<const unsigned char*>(m.pData)+y*m.RowPitch;
                    bytes.insert(bytes.end(),line,line+width*(i==2 || i==4 || (pass==forward::stage && !i) ? 8 : 4));
                }
                dc->Unmap(stage[i].Get(),slice);
            }
        }
        return true;
    }
    bool Verify() {
        if(rigid)return DebrisVerify();
        Renderer renderer;
        Evidence e;
        CHECK(!renderer.Begin(dc.Get(),pass,false,e));
        // Give the two terminals disjoint visible regions. A submission
        // that lost either command cannot pass by redrawing its sibling.
        auto select=[&](bool right) {
            const D3D11_RECT rect{right ? LONG(width/2) : 4L,8,right ? LONG(width-4) : LONG(width/2),height-8};
            dc->RSSetScissorRects(1,&rect);
            float camera[152]{};
            for(UINT k=0;k<9;++k)for(UINT i=0;i<4;++i)camera[k*16+i*5]=1;
            camera[3]=right ? .125f : -.04f;
            dc->UpdateSubresource(world.Get(),0,nullptr,camera,0,0);
        };
        Bytes initial,first,baseline,trial;
        Clear();CHECK(Read(initial));
        select(false);dc->DrawIndexedInstanced(nIndices,nInstances,0,0,0);CHECK(Read(first) && first!=initial);
        select(true);dc->DrawIndexedInstanced(nIndices,nInstances,0,0,0);CHECK(Read(baseline) && baseline!=first);
        auto take=[&](bool right,UINT n=3u) {
            select(right);
            return renderer.Capture(right?kCached:kMaterial,nIndices,n==3?nInstances:n,e,lit && lit->auxiliary ? 1u : 0u);
        };
        Clear();
        if(!renderer.Begin(dc.Get(),pass,true,e) || !take(false) || !take(true)) {
            std::printf("initial failure %s hr=%08lX\n",e.failure?e.failure:"unknown",e.hr);return false;
        }
        renderer.End(e);
        std::printf("instanced WARP pass=%u submitted=%u instances=%llu proof=%llu changed=%llu depth=%llu/%llu diff=%llu "
                    "mask=%02X at=%u,%u status=%s hr=%08lX\n",pass,e.submitted,e.instances,e.bytes,e.changed,
                    e.originalZ,e.candidateZ,e.different,e.differentMask,e.x,e.y,e.failure?e.failure:"complete",e.hr);
        CHECK(e.Exact() && renderer.Qualified() && !e.published && e.qualified);
        const bool direct=sharedMask==0x7F;
        CHECK(e.aliasReady==direct && !e.direct && e.seedCopies==targetCount+1 && !e.returnCopies);
        if(lit) {
            CHECK(e.Forward() && e.bytes==UINT64(width)*height*12 && e.changed && !e.alphaChanged);
            CHECK(e.lightBytes==230912 && e.cubeFaces==(lit->cubeArray?30u:6u) && e.shadowSlices==2);
            std::printf("map Forward materials=%u faces=%u shadows=%u lights=%u auxiliary=%d\n",
                        lit->Materials(),e.cubeFaces,e.shadowSlices,e.lightBytes,lit->auxiliary);
        }
        CHECK(e.samplerSets==1 && e.samplerWrites==SamplerTables::slots);
        CHECK(e.unusedPoseBytes==(map ? 288000u-8192u : 0u));
        CHECK(e.slice==(pass==3?2u:0u) && e.streams==(map?1u:3u));
        CHECK(Read(trial) && baseline==trial);
        Clear();
        CHECK(renderer.Begin(dc.Get(),pass,false,e));
        CHECK(take(false) && take(true));
        renderer.End(e);
        CHECK(e.published && !e.failure && !e.replayed && !e.bytes && e.submitted==2);
        CHECK(e.direct==direct && e.seedCopies==(direct ? 1u:targetCount+1) && e.seedCopies==e.returnCopies);
        CHECK(e.samplerSets==1 && !e.samplerWrites);
        std::printf("map targets mask=%02X direct=%d copies=%u/%u\n",sharedMask,e.direct,e.seedCopies,e.returnCopies);
        CHECK(Read(trial) && baseline==trial);
        ComPtr<ID3D11Buffer> restored;
        UINT stride=0,offset=0;
        dc->IAGetVertexBuffers(1,1,&restored,&stride,&offset);
        CHECK(restored.Get()==stream.Get() && stride==(map?0u:16u) && offset==(map?275024u:16u));
        ComPtr<ID3D11DepthStencilView> original;
        dc->OMGetRenderTargets(0,nullptr,&original);CHECK(original.Get()==dsv.Get());
        Clear();
        CHECK(renderer.Begin(dc.Get(),pass,false,e));
        CHECK(take(false));
        CHECK(!take(true,2));
        renderer.End(e);
        CHECK(e.failure && !e.published && e.replayed==1 && !e.submitted);
        CHECK(Read(trial) && first==trial);
        Clear();
        CHECK(renderer.Begin(dc.Get(),pass,false,e));
        CHECK(take(false) && take(true));
        renderer.End(e,true);
        CHECK(e.replayed==2 && !e.published && !e.submitted);
        CHECK(Read(trial) && baseline==trial);
        if(lit) {
            if(lit->auxiliary) {
                ComPtr<ID3D11ShaderResourceView> source;
                dc->VSGetShaderResources(2,1,&source);CHECK(source);
                Clear();CHECK(renderer.Begin(dc.Get(),pass,false,e) && take(false));
                ID3D11ShaderResourceView* empty=nullptr;
                dc->VSSetShaderResources(2,1,&empty);
                CHECK(!take(true));
                renderer.End(e);
                CHECK(e.failure && e.replayed==1 && !e.published && !e.submitted);
                ComPtr<ID3D11ShaderResourceView> now;
                dc->VSGetShaderResources(2,1,&now);CHECK(!now);
                dc->VSSetShaderResources(2,1,source.GetAddressOf());
                CHECK(Read(trial) && trial==first);
            }
            // A missing light grid after the first captured material
            // must roll back the whole interval before the bad terminal.
            const auto last=2+lit->textures+forward::lightSlots-1;
            ComPtr<ID3D11ShaderResourceView> saved;
            dc->PSGetShaderResources(last,1,&saved);CHECK(saved);
            Clear();CHECK(renderer.Begin(dc.Get(),pass,false,e) && take(false));
            ID3D11ShaderResourceView* empty=nullptr;
            dc->PSSetShaderResources(last,1,&empty);
            CHECK(!take(true));
            renderer.End(e);
            CHECK(e.failure && e.replayed==1 && !e.published && !e.submitted);
            ComPtr<ID3D11ShaderResourceView> now;
            dc->PSGetShaderResources(last,1,&now);CHECK(!now);
            dc->PSSetShaderResources(last,1,saved.GetAddressOf());
            CHECK(Read(trial) && trial==first);
            select(true);dc->DrawIndexedInstanced(nIndices,nInstances,0,0,0);
            CHECK(Read(trial) && trial==baseline);
        }
        if(direct) {
            // A same-shaped replacement target is not covered by the proof.
            // A stale descriptor must never write into the old framebuffer.
            D3D11_TEXTURE2D_DESC desc{};out[4]->GetDesc(&desc);
            ComPtr<ID3D11Texture2D> other;
            ComPtr<ID3D11RenderTargetView> alternate;
            HR(device->CreateTexture2D(&desc,nullptr,&other));
            CHECK(crew::post12::AttachShared(other.Get()));
            HR(device->CreateRenderTargetView(other.Get(),nullptr,&alternate));
            ID3D11RenderTargetView* views[7]{};
            for(UINT i=0;i<7;++i)views[i]=rtv[i].Get();
            views[4]=alternate.Get();dc->OMSetRenderTargets(7,views,dsv.Get());
            CHECK(renderer.Begin(dc.Get(),pass,false,e));
            CHECK(!take(false));
            renderer.End(e);CHECK(e.failure && !e.submitted && !e.published && !e.replayed);
            views[4]=rtv[4].Get();dc->OMSetRenderTargets(7,views,dsv.Get());
            CHECK(Read(trial) && trial==baseline);
        }
        // No changed pixel is not a proof. Keep the old host contents
        // even though an empty scissor also agrees byte for byte.
        const D3D11_RECT empty{4,4,4,4};dc->RSSetScissorRects(1,&empty);
        CHECK(renderer.Begin(dc.Get(),pass,true,e) && renderer.Capture(kMaterial,nIndices,nInstances,e));
        renderer.End(e);
        CHECK(!e.failure && !e.Exact() && e.bytes && !e.different && !renderer.Qualified());
        CHECK(!renderer.Begin(dc.Get(),pass,false,e));
        CHECK(Read(trial) && baseline==trial);
        CHECK(renderer.Retire());
        return true;
    }
};
#include "gpufx_extra_instances12_pages.inc"
#include "gpufx_extra_instances12_effect_warp.inc"
bool Input(Bytes& data) {
    UINT n=0;
    if(std::fread(&n,sizeof(n),1,stdin)!=1 || !n || n>maxPixelBytes)return false;
    data.resize(n);
    return std::fread(data.data(),1,n,stdin)==n;
}
}
int main(int argc,char** argv) {
    if(argc==2 && !std::strcmp(argv[1],"--pages"))return CheckPages()?0:1;
    if(argc!=1)return 2;
    if(_setmode(_fileno(stdin),_O_BINARY)==-1)return 1;
    UINT params[2]{};
    if(std::fread(params,sizeof(UINT),2,stdin)!=2)return 77;
    Bytes vs,ps;
    if(!Input(vs) || !Input(ps))return 1;
    if(params[1]==7) {
        QuadFixture quad;
        if(!quad.InitQuad(vs,ps,params[0]) || !quad.Test())return 1;
        std::puts("EFS native instanced proof, publication, occupancy and retirement passed");return 0;
    }
    Fixture fixture;
    if(!fixture.Init(vs,ps,params[0],params[1]) || !fixture.Verify())return 1;
    std::puts("instanced WARP proof, publish, state, mismatch and cancellation passed");return 0;
}
