// Driver-independent material contracts by default. Offline DX11/12
// runs read only the user's local programs and never load the game DLL.
#include "gpufx/gpufx_marks12.h"
#include "gpufx/gpufx_material12_install.h"
#include "gpufx_decal12_fixture.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::marks12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("marks12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("marks12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    REQUIRE(!ReusesImage(true) && ReusesImage(false));
    namespace m=crew::material12;
    REQUIRE(!m::Mask(false,false) && m::Mask(true,false)==0x1f &&
            m::Mask(false,true)==0x6f && m::Mask(true,true)==0x7f);
    m::Once layouts,failed;UINT attempts=0;
    REQUIRE(layouts.Run([&]{++attempts;return true;}) && layouts.Run([&]{++attempts;return false;}) && attempts==1);
    REQUIRE(!failed.Run([&]{++attempts;return false;}) && !failed.Run([&]{++attempts;return true;}) && attempts==2);
    m::Targets targets,partial;
    UINT checked=0,bound=0,calls=0;
    const auto check=[&]{++checked;return !bound;};
    const auto bind=[&](unsigned i){++calls;bound|=1u<<i;return true;};
    REQUIRE(!targets.Link(0,check,bind) && !targets.Link(0x80,check,bind) && !calls && !checked);
    REQUIRE(targets.Link(0x6f,check,bind) && bound==0x6f && calls==6 && checked==1);
    REQUIRE(targets.Link(0x1f,check,bind) && bound==0x7f && calls==7 && checked==1);
    REQUIRE(targets.Link(0x7f,check,bind) && calls==7 && checked==1);
    bound=calls=checked=0;
    REQUIRE(!partial.Link(0x7f,check,[&](unsigned i){return i!=3 && bind(i);}) && calls==3);
    REQUIRE(!partial.Link(0x7f,check,bind) && calls==3 && checked==1);
    REQUIRE(!Identify(nullptr,0) && !Identify("DXBC",4) && !Match(0,0));
    UINT ids=0;
    for(const auto& t:materials) {
        REQUIRE(t.id<8 && t.id!=4 && t.id!=5 && !(ids&(1u<<t.id)));
        ids|=1u<<t.id;
        REQUIRE(Match(t.vs.hash,t.ps.hash)==&t && !Match(t.ps.hash,t.vs.hash));
        REQUIRE(t.outputs==(t.id>=6?0x5fu:0x1fu) && t.rainBuffer==(t.id==3));
        REQUIRE(t.textures>3 && t.textures<=6 && t.samplers==(t.id>=6?4u:2u));
    }
    REQUIRE(ids==0xcf);
    Stats proof{};
    proof.recorded=proof.original=proof.executed=proof.mask=proof.width=proof.height=1;
    proof.proof=true;proof.compared=28;
    REQUIRE(!proof.Qualified());proof.changed=1;REQUIRE(proof.Qualified());
    proof.different=1;proof.differing=1;
    const BYTE x[4]{7,0,0,0},y[4]{8,0,0,0},z[4]{9,0,0,0};
    proof.colour.Record(0,x,y,1);REQUIRE(proof.Qualified());
    ++proof.colour.visibilityChanges;REQUIRE(!proof.Qualified());
    proof.colour={};proof.colour.Record(0,x,z,1);REQUIRE(!proof.Qualified());
    proof.colour={};proof.colour.Record(6,x,y,1);REQUIRE(!proof.Qualified());
    Survey s{};REQUIRE(!s.Observe(nullptr));
    return true;
}
struct Original {
    Program programs[12]{};
    std::vector<unsigned char> bytes[12];
    bool Load(const char* path) {
        for(UINT i=0;i<std::size(materials);++i) {
            programs[2*i]=materials[i].vs;
            programs[2*i+1]=materials[i].ps;
        }
        std::ifstream file(path,std::ios::binary);
        const auto read=[&](UINT64 offset,void* out,std::size_t size) {
            return bool(file.seekg(std::streamoff(offset)).read(static_cast<char*>(out),std::streamsize(size)));
        };
        IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS64 pe{};
        REQUIRE(read(0,&dos,sizeof dos) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>0);
        REQUIRE(read(dos.e_lfanew,&pe,sizeof pe) && pe.Signature==IMAGE_NT_SIGNATURE &&
                pe.FileHeader.TimeDateStamp==0x678CCB46 && pe.FileHeader.NumberOfSections<=96 &&
                pe.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC);
        for(UINT i=0;i<pe.FileHeader.NumberOfSections;++i) {
            IMAGE_SECTION_HEADER sec{};
            REQUIRE(read(UINT64(dos.e_lfanew)+sizeof(pe)+i*sizeof(sec),&sec,sizeof(sec)));
            for(unsigned j=0;j<std::size(programs);++j) {
                const auto& loc=programs[j];
                if(sec.VirtualAddress>loc.rva || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<loc.rva+loc.size)continue;
                bytes[j].resize(loc.size);
                REQUIRE(read(UINT64(sec.PointerToRawData)+loc.rva-sec.VirtualAddress,bytes[j].data(),loc.size));
            }
        }
        for(UINT i=0;i<std::size(programs);++i) {
            const auto* p=Identify(bytes[i].data(),bytes[i].size());
            REQUIRE(p && p->hash==programs[i].hash);
            auto bad=bytes[i];bad.back()^=1;REQUIRE(!Identify(bad.data(),bad.size()));
        }
        return true;
    }
};
struct Rig {
    static constexpr UINT width=128,height=96;
    const Original& shaders;
    ID3D11Device* d;
    ID3D11DeviceContext* c;
    decalfixture::Fixture compute;
    crew::decal12::Renderer producer;
    Renderer batch;
    ComPtr<ID3D11VertexShader> vs[6];ComPtr<ID3D11PixelShader> ps[6];
    ComPtr<ID3D11InputLayout> layout[6];
    ComPtr<ID3D11Texture2D> depth,colors[7],staging[7];
    ComPtr<ID3D11DepthStencilView> dsv;ComPtr<ID3D11RenderTargetView> targets[7];
    ComPtr<ID3D11Buffer> vb,ib,camera,pose,user[6];
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11ShaderResourceView> material[4],uv;
    ComPtr<ID3D11DepthStencilState> z;ComPtr<ID3D11BlendState> blend;ComPtr<ID3D11RasterizerState> raster;
    const DXGI_FORMAT formats[7]{DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,
        DXGI_FORMAT_R16G16_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT,DXGI_FORMAT_R11G11B10_FLOAT};
    Rig(const Original& files,const decalfixture::Original& cs,ID3D11Device* device,ID3D11DeviceContext* dc):
        shaders(files),d(device),c(dc),compute(cs,device,dc,width,height,false){}
    bool Buffer(UINT bind,const void* data,UINT bytes,ID3D11Buffer** buffer,UINT stride=0) {
        D3D11_BUFFER_DESC desc{};desc.BindFlags=bind;desc.ByteWidth=bytes;
        if(stride){desc.StructureByteStride=stride;desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;}
        D3D11_SUBRESOURCE_DATA init{data,0,0};HR(d->CreateBuffer(&desc,data?&init:nullptr,buffer));return true;
    }
    bool Material(UINT k,bool bc3,bool immutable=false,bool variant=false) {
        D3D11_TEXTURE2D_DESC desc{};desc.Width=desc.Height=64;desc.SampleDesc.Count=desc.ArraySize=1;desc.MipLevels=7;
        if(immutable)desc.Usage=D3D11_USAGE_IMMUTABLE;
        desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;desc.Format=bc3?DXGI_FORMAT_BC3_UNORM:DXGI_FORMAT_BC1_UNORM;
        const UINT stride=bc3?4:2;
        D3D11_SUBRESOURCE_DATA init[7]{};std::vector<UINT> blocks[7];
        for(UINT i=0;i<7;++i) {
            const auto n=(std::max)(1u,16u>>i);blocks[i].resize(n*n*stride);
            for(UINT j=0;j<n*n;++j) {
                auto* bytes=blocks[i].data()+j*stride;
                if(bc3){bytes[0]=0xffff;bytes+=2;}
                bytes[0]=k==0?0xf800ffff:k==1?0x841f845f:k==2?0x00000000:0x003f007f;
                if(variant && !bc3)bytes[0]=0x0000ffe0;
                bytes[1]=(j&1u) && k==3?0x55555555u:0;
            }
            init[i]={blocks[i].data(),n*stride*4,n*n*stride*4};
        }
        ComPtr<ID3D11Texture2D> texture;HR(d->CreateTexture2D(&desc,init,&texture));
        HR(d->CreateShaderResourceView(texture.Get(),nullptr,material[k].ReleaseAndGetAddressOf()));
        return true;
    }
    bool Init() {
        REQUIRE(compute.Init(false));
        for(UINT i=0;i<6;++i) {
            const auto& v=shaders.bytes[2*i];const auto& p=shaders.bytes[2*i+1];
            HR(d->CreateVertexShader(v.data(),v.size(),nullptr,&vs[i]));HR(d->CreatePixelShader(p.data(),p.size(),nullptr,&ps[i]));
            Remember(vs[i].Get(),v.data(),v.size());Remember(ps[i].Get(),p.data(),p.size());
            const D3D11_INPUT_ELEMENT_DESC attr{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0};
            HR(d->CreateInputLayout(&attr,1,v.data(),v.size(),&layout[i]));
            REQUIRE(Buffer(D3D11_BIND_CONSTANT_BUFFER,nullptr,materials[i].userRows*16,&user[i]));
        }
        float vertices[24][6]{};
        for(UINT i=0;i<4;++i){vertices[i][0]=i&1?.95f:-.95f;vertices[i][1]=i&2?.85f:-.85f;vertices[i][2]=.8f;}
        UINT16 order[35]{0,1,2,3};for(UINT i=4;i<35;++i)order[i]=0xffff;
        float system[38][4]{};
        for(UINT i=0;i<4;++i)system[i][i]=system[4+i][i]=system[8+i][i]=1;
        REQUIRE(Buffer(D3D11_BIND_VERTEX_BUFFER,vertices,sizeof vertices,&vb));
        REQUIRE(Buffer(D3D11_BIND_INDEX_BUFFER,order,sizeof order,&ib));
        REQUIRE(Buffer(D3D11_BIND_CONSTANT_BUFFER,system,sizeof system,&camera));
        REQUIRE(Buffer(D3D11_BIND_CONSTANT_BUFFER,nullptr,64,&pose));
        const float animation[512]{};
        ComPtr<ID3D11Buffer> lookup;REQUIRE(Buffer(D3D11_BIND_SHADER_RESOURCE,animation,sizeof animation,&lookup,4));
        HR(d->CreateShaderResourceView(lookup.Get(),nullptr,&uv));
        for(UINT i=0;i<4;++i)REQUIRE(Material(i,i==1));
        D3D11_TEXTURE2D_DESC t{};t.Width=width;t.Height=height;t.SampleDesc.Count=t.ArraySize=t.MipLevels=1;
        t.Format=DXGI_FORMAT_R32_TYPELESS;t.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        HR(d->CreateTexture2D(&t,nullptr,&depth));D3D11_DEPTH_STENCIL_VIEW_DESC zv{};
        zv.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;zv.Format=DXGI_FORMAT_D32_FLOAT;
        HR(d->CreateDepthStencilView(depth.Get(),&zv,&dsv));
        for(UINT i=0;i<7;++i) {
            t.Format=formats[i];t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
            t.MiscFlags=crew::post12::kSharedFlags;
            HR(d->CreateTexture2D(&t,nullptr,&colors[i]));REQUIRE(crew::post12::AttachShared(colors[i].Get()));
            HR(d->CreateRenderTargetView(colors[i].Get(),nullptr,&targets[i]));
            auto copy=t;copy.MiscFlags=copy.BindFlags=0;copy.Usage=D3D11_USAGE_STAGING;copy.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            HR(d->CreateTexture2D(&copy,nullptr,&staging[i]));
        }
        auto dep=CD3D11_DEPTH_STENCIL_DESC(D3D11_DEFAULT);dep.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ZERO;
        dep.DepthFunc=D3D11_COMPARISON_GREATER;HR(d->CreateDepthStencilState(&dep,&z));
        auto rs=CD3D11_RASTERIZER_DESC(D3D11_DEFAULT);rs.CullMode=D3D11_CULL_FRONT;
        HR(d->CreateRasterizerState(&rs,&raster));
        auto bs=CD3D11_BLEND_DESC(D3D11_DEFAULT);bs.IndependentBlendEnable=TRUE;
        for(auto& out:bs.RenderTarget){out.BlendEnable=TRUE;out.SrcBlend=D3D11_BLEND_SRC_ALPHA;out.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;}
        bs.RenderTarget[4].RenderTargetWriteMask=0;
        HR(d->CreateBlendState(&bs,&blend));
        auto ss=CD3D11_SAMPLER_DESC(D3D11_DEFAULT);ss.Filter=D3D11_FILTER_ANISOTROPIC;ss.MaxAnisotropy=8;
        ss.AddressU=ss.AddressV=ss.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        HR(d->CreateSamplerState(&ss,&sampler));
        return Publish(true) && Publish(false);
    }
    bool Publish(bool proof) {
        auto cmd=compute.Bind(proof?1:2,true,false);
        crew::decal12::Stats s;
        REQUIRE(producer.Run(c,cmd,s,true) && s.committed!=proof && s.original==proof && s.approved);
        c->ClearState();
        REQUIRE(bool(producer.Published().Generation(c))!=proof);
        return true;
    }
    void Clear(bool hole=false) {
        const FLOAT clear[4]{.25f,.23f,.48f,1};
        ID3D11RenderTargetView* rt[7]{};
        for(UINT i=0;i<7;++i)if(targets[i]){rt[i]=targets[i].Get();c->ClearRenderTargetView(rt[i],clear);}
        // D3D11's original pixel shader declares o4 despite the unbound
        // position slot. Bind a write-disabled sentinel on reference draws.
        // The actual D3D12 publication uses the original sparse layout.
        if(hole)rt[4]=nullptr;
        c->ClearDepthStencilView(dsv.Get(),D3D11_CLEAR_DEPTH,.4f,0);c->OMSetRenderTargets(7,rt,dsv.Get());
        c->OMSetDepthStencilState(z.Get(),0);c->OMSetBlendState(blend.Get(),nullptr,UINT_MAX);c->RSSetState(raster.Get());
        const D3D11_VIEWPORT view{0,0,float(width),float(height),0,1};c->RSSetViewports(1,&view);
        const UINT stride=24,offset=0;c->IASetVertexBuffers(0,1,vb.GetAddressOf(),&stride,&offset);
        c->IASetIndexBuffer(ib.Get(),DXGI_FORMAT_R16_UINT,0);c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        c->VSSetConstantBuffers(0,1,camera.GetAddressOf());c->VSSetConstantBuffers(1,1,pose.GetAddressOf());
        c->PSSetConstantBuffers(0,1,camera.GetAddressOf());
    }
    void Bind(UINT index,UINT serial) {
        const auto& m=materials[index];
        c->IASetInputLayout(layout[index].Get());c->VSSetShader(vs[index].Get(),nullptr,0);c->PSSetShader(ps[index].Get(),nullptr,0);
        float transform[4][4]{{1,0,0,.02f*float(serial%3)},{0,1,0,-.03f*float(serial%4)},{0,0,1,0},{0,0,0,1}};
        c->UpdateSubresource(pose.Get(),0,nullptr,transform,0,0);
        float info[19][4]{};
        info[0][0]=.1f+.19f*float(serial%4);info[0][1]=.7f;info[0][2]=.26f;info[0][3]=.8f;
        info[1][0]=.52f;info[1][1]=.4f;info[1][2]=.32f;info[1][3]=.8f;
        info[2][0]=24;info[2][1]=m.id>=6?10.f:.15f;info[2][2]=m.id>=6?.78f:.02f;info[2][3]=.02f;
        for(UINT row=0;row<4;++row){info[3+row][row]=m.id>=6 && row<3?16.f:1.f;info[7+row][row]=1.f;}
        info[5][3]=-8.f;
        const UINT toLocal=m.id==1 || m.id==6?11:7;
        for(UINT row=0;row<4;++row)info[toLocal+row][row]=row==3?1.f:.04f;
        const auto pixel=toLocal+4;
        info[pixel][0]=2.f/(1.375f*width);info[pixel][1]=-2.f/(1.75f*height);
        info[pixel][2]=-1.f/1.375f;info[pixel][3]=1.f/1.75f;
        if(m.id==6)info[16][0]=-1.2f;
        if(m.id==1){info[13][2]=-.04f;info[16][2]=-12.f;info[18][0]=1.f;info[2][2]=.2f;}
        if(m.id==7){info[12][0]=.5f;info[2][3]=.001f;}
        if(m.id==2 || m.id==3) {
            info[12][0]=.5f;info[12][1]=.3f;info[12][2]=1.f;info[12][3]=.7f;
            info[13][0]=.1f;info[13][1]=.6f;info[13][2]=.2f;info[13][3]=.1f;info[14][0]=.3f;
        }
        c->UpdateSubresource(user[index].Get(),0,nullptr,info,0,0);
        c->PSSetConstantBuffers(2,1,user[index].GetAddressOf());
        ID3D11ShaderResourceView* views[6]{};
        auto* plane=compute.result[0].srv.Get();auto* normal=compute.result[1].srv.Get();auto* distance=compute.result[2].srv.Get();
        if(m.id>=6) {
            views[0]=plane;
            for(UINT j=0;j<4;++j)views[j+1]=material[j].Get();
            views[5]=distance;
        } else {
            const UINT offset=m.id==3?0:1;
            if(offset)views[0]=plane;
            views[offset]=material[1].Get();views[offset+1]=material[0].Get();
            if(m.id>=2)views[offset+2]=normal;
            views[m.textures-1]=distance;
            if(m.id==3)views[4]=uv.Get();
        }
        c->PSSetShaderResources(0,6,views);
        ID3D11SamplerState* filters[]{sampler.Get(),sampler.Get(),sampler.Get(),sampler.Get()};
        c->PSSetSamplers(0,4,filters);
    }
    bool Snapshot(std::vector<BYTE>& image) {
        image.clear();
        for(UINT i=0;i<7;++i)if(colors[i]) {
            const auto length=width*(i==2 || i==4?8:4);
            c->CopyResource(staging[i].Get(),colors[i].Get());
            D3D11_MAPPED_SUBRESOURCE map{};HR(c->Map(staging[i].Get(),0,D3D11_MAP_READ,0,&map));
            for(UINT y=0;y<height;++y) {
                auto* row=static_cast<const BYTE*>(map.pData)+map.RowPitch*y;
                image.insert(image.end(),row,row+length);
            }
            c->Unmap(staging[i].Get(),0);
        }
        return true;
    }
    static bool Layout(ID3D11InputLayout* value,UINT stride) noexcept {return value && stride==24;}
    bool Compare(const std::vector<BYTE>& base,const std::vector<BYTE>& live,const std::vector<BYTE>& initial,UINT witness) {
        REQUIRE(live.size()==base.size() && live.size()==initial.size());
        crew::instance12::ColourDelta delta;std::size_t offset=0;
        for(UINT i=0;i<7;++i) {
            const UINT len=i==2 || i==4?8:4;
            for(UINT j=0;j<width*height;++j,offset+=len) {
                const auto* a=base.data()+offset;const auto* b=live.data()+offset;
                if(!std::memcmp(a,b,len))continue;
                REQUIRE(i<4 && delta.Pixel(i,a,b) && (i!=2 || !std::memcmp(a+6,b+6,2)));
                REQUIRE(std::memcmp(base.data()+witness+4*j,initial.data()+witness+4*j,4) &&
                        std::memcmp(live.data()+witness+4*j,initial.data()+witness+4*j,4));
            }
        }
        return offset==live.size();
    }
    bool Group(const std::vector<UINT>& list,bool proof,UINT uploads,std::vector<BYTE>& baseline) {
        std::vector<BYTE> initial,live;
        const UINT total=UINT(list.size());
        Clear();REQUIRE(Snapshot(initial));
        for(UINT i=0;i<total;++i){Bind(list[i],i);c->DrawIndexed(35,0,0);}
        REQUIRE(Snapshot(baseline));
        Clear(!proof);Stats s{};
        for(UINT i=0;i<total;++i) {
            Bind(list[i],i);
            Request r{c,35,&producer.Published(),1,nullptr,&Layout};
            REQUIRE(batch.Add(r,s));
        }
        batch.Finish(s);
        REQUIRE(s.uploads==uploads);
        if(proof) {
            REQUIRE(s.Qualified() && s.approved && s.original==total);
            REQUIRE(Snapshot(live) && live==baseline);
        } else {
            REQUIRE(s.committed==total && s.executed==total && !s.original && !s.proof);
            REQUIRE(Snapshot(live) && Compare(baseline,live,initial,s.mask==8u?width*height*4:0));
        }
        return true;
    }
    bool Swap() {
        const std::vector<UINT> list{4,1,0};
        std::vector<BYTE> baseA,baseB,again;
        for(UINT i=0;i<4;++i)REQUIRE(Material(i,i==1,true));
        const auto a=material[0];
        REQUIRE(Group(list,true,4,baseA));
        REQUIRE(Material(0,false,true,true));
        const auto b=material[0];
        REQUIRE(Group(list,false,1,baseB) && baseB!=baseA);
        material[0]=a;
        REQUIRE(Group(list,false,0,again) && again==baseA);
        REQUIRE(Material(0,false,false,true));
        REQUIRE(Group(list,false,1,again) && again==baseB);
        material[0]=a;
        REQUIRE(Group(list,false,0,again) && again==baseA);
        material[0]=b;
        REQUIRE(Group(list,false,0,again) && again==baseB);
        bool retired=false;
        for(UINT i=0;i<4000 && !retired;++i){retired=batch.TryRetire(c);if(!retired)Sleep(1);}
        REQUIRE(retired);return true;
    }
    bool Run(const std::vector<UINT>& list) {
        std::vector<BYTE> baseline,proof,live,replayed,initial;
        const UINT total=UINT(list.size());
        Clear();REQUIRE(Snapshot(initial));
        for(UINT i=0;i<total;++i){Bind(list[i],i);c->DrawIndexed(35,0,0);}
        REQUIRE(Snapshot(baseline));
        std::printf("marks12 group size=%u first=%u visible=%d\n",total,materials[list[0]].id,baseline!=initial);
        for(UINT loop=0;loop<3;++loop) {
            Clear(loop==1);Stats s{};
            for(UINT i=0;i<total;++i) {
                Bind(list[i],i);if(i==1)REQUIRE(!batch.TryRetire(c));
                if(loop==2 && i==total-1)producer.Revoke();
                Request r{c,35,&producer.Published(),1,nullptr,&Layout};
                if(!batch.Add(r,s)) {
                    if(loop!=2 || i!=total-1){std::printf("mark capture failed %s %08lX\n",s.failure,s.hr);return false;}
                    c->DrawIndexed(35,0,0);
                }
            }
            batch.Finish(s);
            if(s.proof)std::printf("marks12 colour rounded=%llu unsafe=%llu visibility=%llu maxSteps=%u\n",
                s.colour.roundingPixels,s.colour.unsafePixels,s.colour.visibilityChanges,s.colour.maxSteps);
            std::printf("marks12 observed=%u recorded=%u original=%u executed=%u committed=%u mask=%02X "
                        "input=%02X bytes=%llu changed=%llu different=%llu slots=%02X first=%u/%u,%u approved=%d status=%s hr=%08lX\n",
                        total,s.recorded,s.original,s.executed,s.committed,s.mask,s.inputs,s.compared,s.changed,s.different,
                        s.differing,s.plane,s.x,s.y,s.approved,s.failure?s.failure:"ok",s.hr);
            if(loop==2) {
                REQUIRE(!s.executed && s.original+1==total && Snapshot(replayed) && replayed==baseline);
                REQUIRE(Publish(false));
            } else if(!loop) {
                REQUIRE(s.Qualified() && s.approved && s.original==total && Snapshot(proof) && proof==baseline);
            } else {
                REQUIRE(s.committed==total && s.executed==total && !s.original && !s.proof && !s.compared);
                REQUIRE(Snapshot(live) && Compare(baseline,live,initial,s.mask==8u?width*height*4:0));
            }
        }
        REQUIRE(!batch.TryRetire(nullptr));
        bool retired=false;
        for(UINT i=0;i<4000 && !retired;++i){retired=batch.TryRetire(c);if(!retired)Sleep(1);}
        REQUIRE(retired);return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("marks12 contracts passed");return 0;}
    if(argc<3)return 2;
    Original original;
    if(!original.Load(argv[2]))return 3;
    std::puts("marks12 active material profiles=6 original programs=12");
    if(!std::strcmp(argv[1],"--programs"))return 0;
    const bool software=!std::strcmp(argv[1],"--warp");
    if(!software && std::strcmp(argv[1],"--hardware"))return 2;
    bool matrix=false,debug=false,gbv=false;
    for(int i=3;i<argc;++i) {
        if(!std::strcmp(argv[i],"--matrix"))matrix=true;
        else if(!std::strcmp(argv[i],"--sdk"))debug=true;
        else if(!std::strcmp(argv[i],"--gbv"))gbv=debug=true;
        else return 2;
    }
    decalfixture::Original cs;
    if(!cs.Load(argv[2]))return 3;
    decalfixture::Layers layers;
    if(debug && !layers.Enable(gbv))return 4;
    const auto driver=software?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE;
    const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> dc;
    if(FAILED(D3D11CreateDevice(nullptr,driver,nullptr,debug?D3D11_CREATE_DEVICE_DEBUG:0,&level,1,D3D11_SDK_VERSION,
                                 &device,nullptr,&dc)))return debug?5:77;
    if(debug && !layers.Attach(device.Get()))return 5;
    bool ok=false;
    {
        Rig rig(original,cs,device.Get(),dc.Get());
        ok=rig.Init() && rig.Run({4,1,0,4,0,1,4});
        if(matrix) {
            for(UINT i=0;ok && i<6;++i)ok=rig.Run({i});
            if(ok)ok=rig.Run({4,5,0,1,2,3,0,1,4,5});
        }
        if(ok)ok=rig.Swap();
        dc->ClearState();
    }
    dc->Flush();
    if(debug && !layers.Finish(gbv))ok=false;
    std::printf("marks12 result=%s\n",ok?"ok":"failed");
    return ok?0:6;
}
