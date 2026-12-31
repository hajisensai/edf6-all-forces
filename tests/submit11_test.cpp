// draw::Submit11 on WARP: what it draws, and that the context is as it was found.
#include "draw/submit11.h"
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <vector>
using Microsoft::WRL::ComPtr;
using namespace crew::draw;
static int checks=0,failures=0;
#define CHECK(x) do{++checks;if(!(x)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#x);}}while(0)

static ComPtr<ID3DBlob> Compile(const char* source,const char* entry,const char* profile) {
    ComPtr<ID3DBlob> code,errors;
    if(FAILED(D3DCompile(source,std::strlen(source),"t",nullptr,nullptr,entry,profile,D3DCOMPILE_ENABLE_STRICTNESS,0,&code,&errors)))
        std::printf("%s\n",errors?static_cast<const char*>(errors->GetBufferPointer()):"no compiler");
    return code;
}
// One instance is one pixel of an 8 x 8 target: where it is, and its colour.
static const char kSource[]=R"(
struct P{float4 at:SV_Position;float4 c:COLOR;};
P vs(uint id:SV_VertexID,float2 cell:CELL,float4 c:COLOR){
 P o;float2 k=float2(id&1,id>>1)*2-.25;
 o.at=float4((cell+k)/4-1,0,1);o.at.y=-o.at.y;o.c=c;return o;}
float4 ps(P i):SV_Target{return i.c;}
float4 inverse(P i):SV_Target{return float4(1-i.c.rgb,1);}
)";
struct Cell { float x,y,r,g,b,a; };

int main() {
    const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    HRESULT hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_DEBUG,&level,1,D3D11_SDK_VERSION,&device,nullptr,&context);
    const bool debug=SUCCEEDED(hr);   // the SDK layers are an optional Windows feature
    if(!debug)hr=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,&level,1,D3D11_SDK_VERSION,&device,nullptr,&context);
    if(FAILED(hr)){std::printf("no WARP %08lx\n",hr);return 1;}
    D3D11_TEXTURE2D_DESC t{8,8,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET};
    ComPtr<ID3D11Texture2D> image,copy;ComPtr<ID3D11RenderTargetView> target;
    device->CreateTexture2D(&t,nullptr,&image);device->CreateRenderTargetView(image.Get(),nullptr,&target);
    t.Usage=D3D11_USAGE_STAGING;t.BindFlags=0;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;device->CreateTexture2D(&t,nullptr,&copy);
    const D3D11_VIEWPORT view{0,0,8,8,0,1};context->RSSetViewports(1,&view);
    context->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
    D3D11_RASTERIZER_DESC rd{D3D11_FILL_SOLID,D3D11_CULL_NONE};rd.DepthClipEnable=TRUE;
    ComPtr<ID3D11RasterizerState> raster;device->CreateRasterizerState(&rd,&raster);context->RSSetState(raster.Get());
    const auto read=[&](unsigned x,unsigned y) {
        context->CopyResource(copy.Get(),image.Get());
        D3D11_MAPPED_SUBRESOURCE m{};unsigned v=0;
        if(SUCCEEDED(context->Map(copy.Get(),0,D3D11_MAP_READ,0,&m))) {
            std::memcpy(&v,static_cast<const char*>(m.pData)+y*m.RowPitch+x*4,4);context->Unmap(copy.Get(),0);
        }
        return v;
    };
    const auto vs=Compile(kSource,"vs","vs_5_0"),ps=Compile(kSource,"ps","ps_5_0"),inverse=Compile(kSource,"inverse","ps_5_0");
    if(!vs || !ps || !inverse)return 1;

    Submit11 submit;
    CHECK(!submit.Open(nullptr));
    CHECK(submit.CreatePipeline({})==PipelineId::none);   // not open
    CHECK(submit.Open(context.Get()) && submit.Owns(context.Get()) && !submit.Owns(nullptr));
    PipelineDesc d{};
    d.vertex={vs->GetBufferPointer(),vs->GetBufferSize()};d.pixel={ps->GetBufferPointer(),ps->GetBufferSize()};
    d.elements[0]={"CELL",0,0,0,Format::float2,true};d.elements[1]={"COLOR",0,0,8,Format::float4,true};
    d.elementCount=2;d.stride[0]=sizeof(Cell);d.topology=Topology::strip;
    const PipelineId plain=submit.CreatePipeline(d);
    d.pixel={inverse->GetBufferPointer(),inverse->GetBufferSize()};
    const PipelineId inverted=submit.CreatePipeline(d);
    CHECK(plain!=PipelineId::none && inverted!=PipelineId::none && plain!=inverted);
    d.elementCount=kMostElements+1;CHECK(submit.CreatePipeline(d)==PipelineId::none);
    d.elementCount=1;CHECK(submit.CreatePipeline(d)==PipelineId::none);   // COLOR has no element

    // What the stock renderer left bound, each piece told apart from Submit11's.
    ComPtr<ID3D11VertexShader> stockVs;ComPtr<ID3D11PixelShader> stockPs;ComPtr<ID3D11InputLayout> stockLayout;
    device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&stockVs);
    device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&stockPs);
    const D3D11_INPUT_ELEMENT_DESC e[]={{"CELL",0,DXGI_FORMAT_R32G32_FLOAT,0,0},{"COLOR",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,0}};
    device->CreateInputLayout(e,2,vs->GetBufferPointer(),vs->GetBufferSize(),&stockLayout);
    const D3D11_BUFFER_DESC bd{256,D3D11_USAGE_DEFAULT,D3D11_BIND_VERTEX_BUFFER};
    ComPtr<ID3D11Buffer> stockBuffer[2];
    for(auto& b:stockBuffer)device->CreateBuffer(&bd,nullptr,&b);
    const auto bind=[&] {
        context->VSSetShader(stockVs.Get(),nullptr,0);context->PSSetShader(stockPs.Get(),nullptr,0);
        context->IASetInputLayout(stockLayout.Get());context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        ID3D11Buffer* b[2]={stockBuffer[0].Get(),stockBuffer[1].Get()};const UINT strides[2]={20,12},offsets[2]={40,64};
        context->IASetVertexBuffers(0,2,b,strides,offsets);
    };
    const auto intact=[&] {
        ComPtr<ID3D11VertexShader> v;ComPtr<ID3D11PixelShader> p;ComPtr<ID3D11InputLayout> l;ComPtr<ID3D11Buffer> b[2];
        D3D11_PRIMITIVE_TOPOLOGY topology{};UINT strides[2]{},offsets[2]{};
        context->VSGetShader(&v,nullptr,nullptr);context->PSGetShader(&p,nullptr,nullptr);context->IAGetInputLayout(&l);
        context->IAGetPrimitiveTopology(&topology);
        for(UINT i=0;i<2;++i)context->IAGetVertexBuffers(i,1,&b[i],&strides[i],&offsets[i]);
        return v==stockVs && p==stockPs && l==stockLayout && topology==D3D11_PRIMITIVE_TOPOLOGY_LINELIST &&
               b[0]==stockBuffer[0] && b[1]==stockBuffer[1] && strides[0]==20 && strides[1]==12 && offsets[0]==40 && offsets[1]==64;
    };
    bind();CHECK(intact());
    Slice slice{};
    CHECK(!submit.Allocate(16,16,slice) && slice.buffer==BufferId::none);   // outside a pass
    const float black[4]{};context->ClearRenderTargetView(target.Get(),black);

    submit.Begin({Targets::bound,0});
    CHECK(!submit.Allocate(0,16,slice) && !submit.Allocate(Submit11::kRingBytes+1,16,slice));
    Packet packets[4]{};
    const Cell cells[3]={{1,1,1,0,0,1},{2,5,0,1,0,1},{3,3,0,0,1,1}};
    void* p=submit.Allocate(sizeof(cells),16,packets[0].vertices[0]);
    CHECK(p && packets[0].vertices[0].bytes==sizeof(cells));
    std::memcpy(p,cells,sizeof(cells));
    packets[0].pipeline=plain;packets[0].count=3;packets[0].instances=2;
    packets[1]=packets[0];packets[1].pipeline=inverted;packets[1].instances=1;packets[1].firstInstance=2;
    packets[2]=packets[0];packets[2].pipeline=PipelineId::none;
    packets[3]=packets[0];packets[3].pipeline=static_cast<PipelineId>(99);
    submit.Begin({Targets::bound,0});   // a second Begin must not take Submit11's own state for the stock one
    submit.Draw(packets,4);
    CHECK(submit.Drawn()==2);   // the two unknown pipelines drew nothing
    Slice second{};
    CHECK(submit.Allocate(20,16,second) && second.offset%16==0 && second.offset>=sizeof(cells));
    submit.End();
    CHECK(intact());
    CHECK(read(1,1)==0xFF0000FF && read(2,5)==0xFF00FF00 && read(3,3)==0xFF00FFFF && read(6,6)==0);

    // Round the ring: every draw reads its own data although the memory is given out again.
    constexpr std::uint32_t large=Submit11::kRingBytes/5*2;
    context->ClearRenderTargetView(target.Get(),black);
    submit.Begin({Targets::bound,0});
    for(unsigned i=0;i<10;++i) {
        Packet k{};auto* out=static_cast<Cell*>(submit.Allocate(large,16,k.vertices[0]));
        CHECK(out);if(!out)break;
        *out={float(i%8),float(i/8),(i+1)*20/255.0f,0,0,1};
        k.pipeline=plain;k.count=3;k.instances=1;
        submit.Draw(&k,1);
    }
    // Two undrawn slices fill the ring: a third is refused, not given the first one's memory.
    Slice a{},b{},c{};
    // (Ten draws end two slices into the ring, so the first of these starts it over.)
    CHECK(submit.Allocate(large,16,a) && a.offset==0 && submit.Allocate(large,16,b));
    CHECK(!submit.Allocate(large,16,c));
    submit.Draw(nullptr,0);
    CHECK(submit.Allocate(large,16,c));
    submit.End();
    for(unsigned i=0;i<10;++i)CHECK(read(i%8,i/8)==(0xFF000000u|(i+1)*20));
    CHECK(intact());

    submit.Begin({Targets::bound,0});submit.Draw(packets,1);
    submit.Close();   // in a pass: the stock state first
    CHECK(intact() && !submit.Owns(context.Get()));
    submit.Begin({Targets::bound,0});submit.Draw(packets,1);submit.End();   // closed: nothing
    CHECK(intact() && submit.Drawn()==13);
    if(debug) {
        ComPtr<ID3D11InfoQueue> queue;device.As(&queue);
        unsigned bad=0,refused=0;
        for(UINT64 i=0;i<queue->GetNumStoredMessages();++i) {
            SIZE_T n=0;queue->GetMessage(i,nullptr,&n);std::vector<char> room(n);
            auto* m=reinterpret_cast<D3D11_MESSAGE*>(room.data());queue->GetMessage(i,m,&n);
            // The layout without COLOR, refused on purpose above, is the one error there may be.
            if(m->ID==D3D11_MESSAGE_ID_CREATEINPUTLAYOUT_MISSINGELEMENT){++refused;continue;}
            if(m->Severity<=D3D11_MESSAGE_SEVERITY_WARNING){++bad;std::printf("%s\n",m->pDescription);}
        }
        CHECK(bad==0 && refused==1);
    }
    std::printf("debug layer=%d checks=%d failures=%d\n",debug,checks,failures);
    return failures!=0;
}
