// Shader-free CI checks plus an optional user-installation fixture.
// Binary stdin order is the rigid VS, four skinning VSs and the empty
// ZPass PS. For optional material cases use gpufx_mesh12_inputs.py.
// No game data required or bundled for normal checks.
#include "gpufx/gpufx_mesh12_clip.h"
#include "gpufx/gpufx_mesh12_paint.h"
#include "gpufx/gpufx_mesh12_plan.h"
#include "gpufx/gpufx_shared12.h"
#include "gpufx/gpufx_extra_instances12_transport.h"
#include <array>
#include <algorithm>
#include <random>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
using namespace crew::mesh12;
#define REQUIRE(x) do {if(!(x)){std::printf("mesh12 failed at %d: %s\n",__LINE__,#x);return false;}}while(0)
#define OK(x) do {const auto result_=(x);if(FAILED(result_)){std::printf("mesh12 api at %d: %08lX\n",__LINE__,result_);return false;}}while(0)
constexpr D3D11_INPUT_ELEMENT_DESC input[]={
    {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
    {"BLENDWEIGHT",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,D3D11_APPEND_ALIGNED_ELEMENT,D3D11_INPUT_PER_VERTEX_DATA,0},
    {"BLENDINDICES",0,DXGI_FORMAT_R8G8B8A8_SINT,0,D3D11_APPEND_ALIGNED_ELEMENT,D3D11_INPUT_PER_VERTEX_DATA,0}};
struct Vertex {float position[3],weight[4];signed char joints[4];};
static_assert(sizeof(Vertex)==32);
bool OrderedReservations() {
    // Independent score sort. Lookahead can only withhold allocators
    // for more important future runs, never for an earlier draw.
    std::mt19937 generated(3741);
    for(unsigned round=0;round<1000;++round) {
        DepthReservations rank;
        std::array<unsigned,24> order{},score{};
        for(unsigned i=0;i<order.size();++i) {
            order[i]=i;score[i]=1+generated()%26;
            rank.Note(i*3,i*3+2,score[i]);
        }
        std::stable_sort(order.begin(),order.end(),[&](unsigned i,unsigned j){return score[i]>score[j];});
        for(unsigned i=0;i<rank.capacity;++i) {
            REQUIRE(rank.best[i].first==order[i]*3 && rank.best[i].score==score[order[i]]);
        }
        for(unsigned i=0;i<order.size();++i) {
            unsigned want=0;
            for(unsigned j=0;j<rank.capacity && order[j]!=i;++j) {
                if(order[j]>i && want+1<rank.capacity)++want;
            }
            REQUIRE(want==rank.Ahead(i*3) && want==rank.Ahead(i*3+1));
            REQUIRE(!DepthAdmission::Available(want,want) && DepthAdmission::Available(want+1,want));
        }
    }
    Weights previous;previous.crowded=true;
    DensePlan plan;plan.Start(&previous);
    for(unsigned n=0;n<2;++n) {
        plan.Block(11,true,[](std::size_t i){return i==1 || i==5 ? DispatchKind::other : DispatchKind::actor;});
        plan.Enter(DispatchKind::actor,true);
        REQUIRE(plan.Keep(false)==2);
        plan.Enter(DispatchKind::other,true);plan.Enter(DispatchKind::actor,true);
        REQUIRE(plan.Keep(false)==1);
        plan.Enter(DispatchKind::actor,false);
        REQUIRE(!plan.Keep(false));
        plan.EndBlock();
    }
    // No run projection on a cold camera or in a changed list.
    previous.crowded=false;
    plan.Block(9,true,[](std::size_t i){return i==1 || i==5 ? DispatchKind::other : DispatchKind::actor;});
    plan.Enter(DispatchKind::actor,true);
    REQUIRE(!plan.Keep(false) && plan.Keep(true)==1);
    return true;
}
bool Scheduling() {
    REQUIRE(OrderedReservations());
    namespace atlas=crew::extra_instances12::transport;
    static_assert(kPageBytes==atlas::limit);
    for(UINT rows=1;rows<=16384;++rows) {
        const UINT need=rows*4096;
        const atlas::Layout transfer(need);
        REQUIRE(transfer.Bytes()>=need && transfer.Bytes()-need<atlas::tile);
        UINT written=0;
        for(UINT index=0;index<transfer.Pages();++index) {
            const auto part=transfer.Part(index);
            REQUIRE(part.offset==written && part.Bytes()==part.Height()*atlas::pitch &&
                    part.Height()<=D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
            written+=part.Bytes();
        }
        REQUIRE(written==transfer.Bytes() && !transfer.Part(transfer.Pages()).Bytes());
    }
    REQUIRE(!atlas::Layout(0).Bytes() && !atlas::Layout(UINT(kPageBytes+1)).Bytes());
    struct View {
        const void* context;
        const void* camera;
        float w,h;
        bool SameView(const View& v) const {return context==v.context && camera==v.camera && w==v.w && h==v.h;}
    };
    int camera[2]{};
    crew::field12::SpanHistory<View,Weights> history;
    auto* weights=history.ForView({&history,camera,640,360});
    REQUIRE(weights && !weights->observed);
    constexpr auto field=DispatchKind::terrain,actor=DispatchKind::actor;
    constexpr auto barrier=DispatchKind::other,queue=DispatchKind::queue;
    const DispatchKind block[]{field,barrier,actor,queue,field,actor};
    // A second block is eligible after a successful transfer. No
    // address mismatch, foreign commander, or exhausted GPU slot can
    // acquire a position in the ordered depth stream.
    for(bool stream:{false,true})for(bool ordered:{false,true})for(bool valid:{false,true})
    for(bool preferred:{false,true})for(bool selected:{false,true}) {
        const auto pick=DepthAdmission::Select(stream,ordered,true,valid,preferred,selected);
        REQUIRE(pick.admit==(ordered && valid && (preferred || stream)));
        REQUIRE(pick.reserve==(pick.admit && !preferred && !selected));
        REQUIRE(!DepthAdmission::Available(0,pick.reserve));
        REQUIRE(DepthAdmission::Available(1,pick.reserve)==!pick.reserve);
        REQUIRE(DepthAdmission::Available(2,pick.reserve));
    }
    REQUIRE(DepthAdmission::Select(true,true,false,false,false,false).admit);
    DensePlan plan{};
    plan.Start(weights);
    plan.Block(1,true,[&](std::size_t){return field;});
    plan.Enter(field,true);
    REQUIRE(plan.armed);
    plan.Observe(1000,true);plan.Handoff(1,1000,1);plan.EndBlock();
    // The larger group was rendered straight through D3D11. Learn
    // all its actual workload without a second advance scan or handoff.
    unsigned scans=0;
    plan.Block(4,false,[&](std::size_t){++scans;return actor;});
    for(unsigned i=2;i<6;++i) {
        plan.Enter(block[i],true);REQUIRE(!plan.armed);
        if(block[i]==actor)for(int j=0;j<3;++j)plan.Observe(6000,false);
        if(block[i]==field)for(int j=0;j<2;++j)plan.Observe(1000,true);
    }
    plan.Learn();
    REQUIRE(!scans && plan.active==2 && plan.chosen==1 && plan.peak.draws==8 && plan.peak.indices==38000);
    REQUIRE(weights->observed && weights->average==4333 && weights->target==12 && weights->deadline==2);
    REQUIRE(weights->field==2 && weights->model==7);
    REQUIRE(!history.ForView({&history,camera+1,640,360})->observed);
    REQUIRE(history.ForView({&history,camera,640,360})==weights);
    plan.Start(weights);plan.Block(1,true,[&](std::size_t){return field;});
    plan.Enter(field,true);REQUIRE(!plan.armed);
    plan.Observe(1000,true);plan.EndBlock();
    plan.Block(6,true,[&](std::size_t i){return block[i];});
    REQUIRE(plan.eligible && plan.first==2 && plan.end==6 && plan.passed==1);
    for(unsigned i=0;i<6;++i) {
        plan.Enter(block[i],i!=4);
        if(i==2){REQUIRE(plan.armed);plan.Observe(5000,false);}
        else REQUIRE(!plan.armed);
    }
    REQUIRE(!plan.rangeValid);
    plan.EndBlock();
    // A view ending early must immediately forget a stale horizon.
    plan.Start(weights);plan.Block(1,true,[&](std::size_t){return field;});
    plan.Enter(field,true);plan.Observe(1000,true);plan.Learn();
    REQUIRE(weights->target==1 && weights->deadline==1);
    plan.Start(weights);plan.Block(65537,true,[&](std::size_t){++scans;return actor;});
    REQUIRE(!scans && !plan.eligible);
    // One actor can contain a much larger run than an entire group of
    // ordinary models. The late actor was previously invisible to the
    // category-only estimate. No draw from this view can train itself.
    struct Object {unsigned dummy[4];};
    Object objects[40]{};
    Weights hints{};
    auto classify=[&](std::size_t){return actor;};
    auto token=[&](std::size_t i){return objects+i;};
    plan.Start(&hints);
    plan.Block(16,true,classify,token);
    for(UINT i=0;i<16;++i){plan.Enter(actor,true,token(i));plan.Observe(144,false);}
    plan.EndBlock();
    plan.Block(1,false,classify,token);
    plan.Enter(actor,true,&objects[25]);
    for(UINT i=0;i<96;++i)plan.Observe(24000,false);
    plan.EndBlock();
    plan.Block(1,false,classify,token);plan.Enter(actor,true,objects+17);plan.Observe(99,false);
    REQUIRE(!hints.prior.Find(objects+25,actor,false));
    plan.Learn();
    REQUIRE(hints.deadline==3 && hints.model<hints.target);
    REQUIRE(!hints.prior.Find(objects+25,field,false));
    plan.Start(&hints);plan.Block(16,true,classify,token);
    REQUIRE(!plan.eligible);
    for(UINT i=0;i<16;++i){plan.Enter(actor,true,objects+i);plan.Observe(144,false);}
    plan.EndBlock();
    plan.Block(1,true,classify,[&](std::size_t){return objects+25;});
    REQUIRE(plan.eligible && plan.hits==17 && plan.lookups==17);
    plan.Enter(actor,true,objects+25);REQUIRE(plan.armed);
    plan.Observe(3,false);plan.Learn();
    const auto* nextHint=hints.prior.Find(objects+25,actor,false);
    REQUIRE(nextHint && nextHint->draws==1 && nextHint->indices==3);
    return true;
}
bool Logic() {
    REQUIRE(Scheduling());
    REQUIRE(!PageFits(0) && PageFits(kPageBytes-1) && PageFits(kPageBytes) && !PageFits(kPageBytes+1));
    Sequence sequence{};
    int lists[2]{};
    REQUIRE(!sequence.Advance(lists,0,DispatchKind::actor));
    REQUIRE(sequence.Consume(0));REQUIRE(!sequence.Consume(0));
    REQUIRE(sequence.Advance(lists,0,DispatchKind::terrain));
    REQUIRE(!sequence.Consume(0));
    REQUIRE(sequence.Advance(lists,0,DispatchKind::queue));
    REQUIRE(!sequence.Consume(0));
    REQUIRE(sequence.Advance(lists,0,DispatchKind::actor));REQUIRE(sequence.Consume(0));
    REQUIRE(!sequence.Advance(lists+1,0,DispatchKind::actor));
    REQUIRE(!sequence.Advance(lists+1,3,DispatchKind::actor));
    REQUIRE(!sequence.Consume(0));REQUIRE(!sequence.Consume(3));
    REQUIRE(!sequence.Advance(lists+1,3,DispatchKind::other));
    REQUIRE(!sequence.Advance(lists+1,3,DispatchKind::actor));
    REQUIRE(!sequence.Advance(nullptr,3,DispatchKind::actor));REQUIRE(!sequence.Consume(3));
    REQUIRE(!sequence.Advance(lists,1,DispatchKind::actor));REQUIRE(!sequence.Consume(1));
    REQUIRE(!PaletteSpan(0) && !PaletteSpan(31) && !PaletteSpan(kPaletteBytes+16));
    REQUIRE(PaletteSpan(16)==256 && PaletteSpan(256)==256 && PaletteSpan(272)==512);
    for(UINT bytes=16;bytes<=kPaletteBytes;bytes+=16) {
        const auto span=PaletteSpan(bytes);
        REQUIRE(span>=bytes && span-bytes<kAlignment && !(span%(kAlignment)));
    }
    const Layout rigid=Layout::Read(input,1),skin=Layout::Read(input,3);
    REQUIRE(rigid.Valid(Kind::rigid,12));
    REQUIRE(!rigid.Valid(Kind::rigid,11) && !rigid.Valid(Kind::skin1,32));
    REQUIRE(!Layout::Read(nullptr,1).Valid(Kind::rigid,12));
    REQUIRE(skin.weights.offset==12 && skin.indices.offset==28);
    for(unsigned i=0;i<kKinds;++i) {
        REQUIRE(skin.Valid(Kind(i),sizeof(Vertex)));
        if(i)REQUIRE(!skin.Valid(Kind(i),31));
        std::vector<unsigned char> fake(kVertexBytes[i]);
        REQUIRE(VertexKind(fake.data(),fake.size())==Kind::count);
    }
    for(unsigned i=0;i<3;++i) {
        D3D11_INPUT_ELEMENT_DESC bad[]{input[0],input[1],input[2]};
        bad[i].InputSlot=1;REQUIRE(!Layout::Read(bad,3).Valid(Kind::skin2,32));
        bad[i]=input[i];bad[i].InputSlotClass=D3D11_INPUT_PER_INSTANCE_DATA;
        REQUIRE(!Layout::Read(bad,3).Valid(Kind::skin2,32));
        bad[i]=input[i];bad[i].AlignedByteOffset=0xfffffffe;
        REQUIRE(!Layout::Read(bad,3).Valid(Kind::skin2,32));
    }
    REQUIRE(!PixelSupported(nullptr,kPixelBytes));
    REQUIRE(paint::IdentifyVS(nullptr,0).kind==Kind::count && !paint::IdentifyPS(nullptr,0).textures);
    for(const auto& p:paint::pixels) {
        REQUIRE(p.vectors && p.textures && p.textures<=paint::kChannels && p.bytes<=paint::kMaxPS);
        std::vector<unsigned char> code(p.bytes);
        REQUIRE(!paint::IdentifyPS(code.data(),code.size()).textures);
    }
    REQUIRE(clip::IdentifyVS(nullptr,0).kind==Kind::count);
    REQUIRE(clip::IdentifyPS(nullptr,0).family==clip::Family::unknown);
    for(const auto& family:clip::vertices)for(UINT i=0;i<kKinds;++i) {
        REQUIRE((family.sizes[i]!=0)==(family.hashes[i]!=0));
        REQUIRE(family.sizes[i]<=clip::kMaxVertex);
    }
    for(const auto& shader:clip::pixels) {
        REQUIRE(shader.Clips() && shader.vectors && shader.hash && shader.bytes<=clip::kMaxPixel);
        REQUIRE(!clip::Valid(shader,skin,32));
        REQUIRE(shader.texture==0 || shader.texture==2);
        std::vector<unsigned char> fake(shader.bytes);
        REQUIRE(clip::IdentifyPS(fake.data(),fake.size()).family==clip::Family::unknown);
    }
    Stats result{};result.compared=result.executed=true;
    REQUIRE(!result.Exact());
    result.changed11=result.changed12=1;REQUIRE(result.Exact());
    result.different=1;REQUIRE(!result.Exact());
    Renderer r;REQUIRE(r.Retire());REQUIRE(!r.Begin(nullptr,true,result));REQUIRE(!r.Capture(3,result));
    return true;
}
struct Rig {
    static constexpr UINT width=640,height=360;
    ComPtr<ID3D11Buffer> fieldVB,fieldIB;
    ComPtr<ID3D11DepthStencilState> depthState;
    UINT groundCount=6144;
    UINT Count(unsigned i) const {return i==5 ? groundCount : 3u;}
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> dc;
    ComPtr<ID3D11Buffer> camera,poses[2],vb[2],ib[2];
    ComPtr<ID3D11VertexShader> vs[kKinds];
    ComPtr<ID3D11InputLayout> layouts[kKinds];
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Texture2D> z,read;
    ComPtr<ID3D11DepthStencilView> depth[3];
    ComPtr<ID3D11RasterizerState> raster;
    UINT layer=0;
    ComPtr<ID3D11Query> downstream;
    Renderer renderer;
    bool Buffer(ComPtr<ID3D11Buffer>& out,UINT bytes,UINT bind,const void* data=nullptr) {
        D3D11_BUFFER_DESC b{};b.ByteWidth=bytes;b.BindFlags=bind;
        const D3D11_SUBRESOURCE_DATA initial{data,0,0};
        OK(device->CreateBuffer(&b,data ? &initial : nullptr,&out));return true;
    }
    bool Init(bool hardware) {
        const auto driver=hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP;
        const D3D_FEATURE_LEVEL level=D3D_FEATURE_LEVEL_11_0;
        OK(D3D11CreateDevice(nullptr,driver,nullptr,0,&level,1,D3D11_SDK_VERSION,&device,nullptr,&dc));
        const D3D11_QUERY_DESC q{D3D11_QUERY_OCCLUSION,0};
        OK(device->CreateQuery(&q,&downstream));
        _setmode(_fileno(stdin),_O_BINARY);
        for(unsigned i=0;i<kKinds;++i) {
            std::vector<unsigned char> code(kVertexBytes[i]);
            REQUIRE(std::fread(code.data(),1,code.size(),stdin)==code.size());
            REQUIRE(VertexKind(code.data(),code.size())==Kind(i));
            OK(device->CreateVertexShader(code.data(),code.size(),nullptr,&vs[i]));
            OK(device->CreateInputLayout(input,i ? 3u : 1u,code.data(),code.size(),&layouts[i]));
            TagVertex(vs[i].Get(),code.data(),code.size());
            TagLayout(layouts[i].Get(),input,i ? 3u : 1u);
            code.back()^=1;REQUIRE(VertexKind(code.data(),code.size())==Kind::count);
        }
        REQUIRE(FieldLayout(layouts[0].Get(),24));
        REQUIRE(!FieldLayout(layouts[0].Get(),32) && !FieldLayout(nullptr,24));
        unsigned char pixel[kPixelBytes]{};
        REQUIRE(std::fread(pixel,1,sizeof(pixel),stdin)==sizeof(pixel));
        REQUIRE(PixelSupported(pixel,sizeof(pixel)));
        OK(device->CreatePixelShader(pixel,sizeof(pixel),nullptr,&ps));
        TagPixel(ps.Get(),pixel,sizeof(pixel));
        D3D11_RASTERIZER_DESC rs{};
        rs.CullMode=D3D11_CULL_NONE;rs.FillMode=D3D11_FILL_SOLID;rs.DepthClipEnable=TRUE;
        OK(device->CreateRasterizerState(&rs,&raster));
        struct Ground{float x,y,z,nx,ny,nz;};
        static_assert(sizeof(Ground)==24);
        std::vector<Ground> v;
        std::vector<std::uint16_t> f;
        for(UINT y=0;y<=32;++y)for(UINT x=0;x<=32;++x) {
            v.push_back({x/32.f,y/32.f,.1f+.008f*x+.012f*y,0,1,0});
            if(x<32 && y<32) {
                const auto k=std::uint16_t(y*33+x);
                for(unsigned delta:{0u,33u,1u,1u,33u,34u})f.push_back(std::uint16_t(k+delta));
            }
        }
        REQUIRE(Buffer(fieldVB,UINT(v.size()*sizeof(Ground)),D3D11_BIND_VERTEX_BUFFER,v.data()));
        REQUIRE(Buffer(fieldIB,UINT(f.size()*2),D3D11_BIND_INDEX_BUFFER,f.data()));
        D3D11_DEPTH_STENCIL_DESC zstate{};
        zstate.DepthEnable=TRUE;zstate.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;
        zstate.DepthFunc=D3D11_COMPARISON_LESS_EQUAL;
        OK(device->CreateDepthStencilState(&zstate,&depthState));
        REQUIRE(Buffer(camera,608,D3D11_BIND_CONSTANT_BUFFER));
        REQUIRE(Buffer(poses[0],64,D3D11_BIND_CONSTANT_BUFFER));
        REQUIRE(Buffer(poses[1],192,D3D11_BIND_CONSTANT_BUFFER));
        std::array<Vertex,3> vertices{{{{-.5f,-.5f,.2f},{.1f,.2f,.3f,.4f},{0,1,2,3}},
                                       {{0.f,.7f,.3f},{.1f,.2f,.3f,.4f},{0,1,2,3}},
                                       {{.5f,-.5f,.4f},{.1f,.2f,.3f,.4f},{0,1,2,3}}}};
        REQUIRE(Buffer(vb[0],sizeof(vertices),D3D11_BIND_VERTEX_BUFFER,vertices.data()));
        // For a 192 B palette, joint 4 is inside the cleared tail,
        // joint 5 straddles the 256 B bound and joint 9 lies beyond it.
        vertices[0].joints[3]=4;vertices[1].joints[3]=5;vertices[2].joints[3]=9;
        REQUIRE(Buffer(vb[1],sizeof(vertices),D3D11_BIND_VERTEX_BUFFER,vertices.data()));
        const std::uint16_t shortIndices[]{0,1,2};const UINT longIndices[]{0,1,2};
        REQUIRE(Buffer(ib[0],sizeof(shortIndices),D3D11_BIND_INDEX_BUFFER,shortIndices));
        REQUIRE(Buffer(ib[1],sizeof(longIndices),D3D11_BIND_INDEX_BUFFER,longIndices));
        return true;
    }
    bool Surface(bool shadow,bool shared) {
        layer=shadow ? 1u : 0u;
        dc->ClearState();
        for(auto& view:depth)view.Reset();
        z.Reset();read.Reset();
        D3D11_TEXTURE2D_DESC d{};d.Width=width;d.Height=height;d.SampleDesc.Count=d.MipLevels=1;
        d.ArraySize=shadow ? 3u : 1u;d.Format=DXGI_FORMAT_R32_TYPELESS;
        d.BindFlags=D3D11_BIND_DEPTH_STENCIL|D3D11_BIND_SHADER_RESOURCE;
        d.MiscFlags=shared ? crew::post12::kSharedFlags : 0;
        OK(device->CreateTexture2D(&d,nullptr,&z));
        if(shared)REQUIRE(crew::post12::AttachShared(z.Get()));
        for(UINT i=0;i<d.ArraySize;++i) {
            D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.Format=DXGI_FORMAT_D32_FLOAT;
            v.ViewDimension=shadow ? D3D11_DSV_DIMENSION_TEXTURE2DARRAY : D3D11_DSV_DIMENSION_TEXTURE2D;
            if(shadow){v.Texture2DArray.FirstArraySlice=i;v.Texture2DArray.ArraySize=1;}
            OK(device->CreateDepthStencilView(z.Get(),&v,&depth[i]));
            dc->ClearDepthStencilView(depth[i].Get(),D3D11_CLEAR_DEPTH,.125f*float(i+1),0);
        }
        d.MiscFlags=d.BindFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.Usage=D3D11_USAGE_STAGING;
        OK(device->CreateTexture2D(&d,nullptr,&read));
        return true;
    }
    void Bind(float clear,UINT i) {
        if(!i) {
            dc->ClearDepthStencilView(depth[layer].Get(),D3D11_CLEAR_DEPTH,clear,0);
            dc->OMSetRenderTargets(0,nullptr,depth[layer].Get());
            dc->RSSetState(raster.Get());
            D3D11_VIEWPORT vp{0,0,float(width),float(height),0,1};
            dc->RSSetViewports(1,&vp);
            dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            dc->PSSetShader(ps.Get(),nullptr,0);
        }
        const UINT kind=i%kKinds,which=kind ? 1u : 0u;
        const UINT stride=sizeof(Vertex),offset=0;
        dc->IASetVertexBuffers(0,1,vb[i==9].GetAddressOf(),&stride,&offset);
        dc->IASetIndexBuffer(ib[i%2].Get(),i%2 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT,0);
        dc->IASetInputLayout(layouts[kind].Get());dc->VSSetShader(vs[kind].Get(),nullptr,0);
        float sys[152]{},pose[72]{};
        sys[0]=sys[5]=sys[10]=sys[15]=sys[32]=sys[37]=sys[42]=sys[47]=1.f;
        sys[3]=.01f*float(i);
        for(unsigned j=0;j<4;++j) {
            auto* b=pose+12*j;
            b[0]=.25f;b[5]=.48f;b[10]=1.f;
            b[3]=-.8f+.36f*float(kind);b[7]=i>4 ? .45f : -.45f;
            b[11]=.02f*float(j);
        }
        if(i==5){
            const UINT fieldStride=24;
            dc->IASetVertexBuffers(0,1,fieldVB.GetAddressOf(),&fieldStride,&offset);
            dc->IASetIndexBuffer(fieldIB.Get(),DXGI_FORMAT_R16_UINT,0);
            pose[0]=1.25f;pose[5]=.9f;pose[3]=-.7f;pose[7]=-.5f;
        }
        dc->OMSetDepthStencilState(depthState.Get(),0);
        // These lanes are copied only when the source actually grows.
        pose[48]=pose[53]=pose[58]=pose[60]=pose[65]=pose[70]=.75f;
        dc->UpdateSubresource(camera.Get(),0,nullptr,sys,0,0);
        dc->UpdateSubresource(poses[which].Get(),0,nullptr,pose,0,0);
        ID3D11Buffer* cb[]{camera.Get(),poses[which].Get()};
        dc->VSSetConstantBuffers(0,2,cb);
    }
    // Exercise a real, more distant D3D11 object immediately after the
    // handoff. No staging read, target clear, flush or unbind may mask
    // stale hierarchical Z between these draws.
    bool After(ID3D11VertexShader* expected=nullptr) {
        ComPtr<ID3D11DepthStencilView> current;
        dc->OMGetRenderTargets(0,nullptr,&current);
        REQUIRE(current.Get()==depth[layer].Get());
        ComPtr<ID3D11VertexShader> last;
        dc->VSGetShader(&last,nullptr,nullptr);
        REQUIRE(last.Get()==(expected ? expected : vs[4].Get()));
        float sys[152]{};
        sys[0]=sys[5]=sys[10]=sys[15]=sys[32]=sys[37]=sys[42]=sys[47]=1.f;
        const float pose[16]{2.f,0,0,0,0,2.f,0,0,0,0,.25f,.6f,0,0,0,1.f};
        dc->UpdateSubresource(camera.Get(),0,nullptr,sys,0,0);
        dc->UpdateSubresource(poses[0].Get(),0,nullptr,pose,0,0);
        dc->VSSetConstantBuffers(1,1,poses[0].GetAddressOf());
        dc->IASetInputLayout(layouts[0].Get());dc->VSSetShader(vs[0].Get(),nullptr,0);
        dc->PSSetShader(ps.Get(),nullptr,0);
        dc->Begin(downstream.Get());dc->DrawIndexed(3,0,0);dc->End(downstream.Get());
        return true;
    }
    bool Read(std::vector<float>& out,UINT64& samples) {
        ComPtr<ID3D11DepthStencilView> view;dc->OMGetRenderTargets(0,nullptr,&view);
        REQUIRE(view.Get()==depth[layer].Get());
        ComPtr<ID3D11VertexShader> bound;dc->VSGetShader(&bound,nullptr,nullptr);
        REQUIRE(bound.Get()==vs[0].Get());
        dc->OMSetRenderTargets(0,nullptr,nullptr);dc->CopyResource(read.Get(),z.Get());
        out.resize(width*height);
        for(UINT i=0;i<(layer ? 3u : 1u);++i) {
            D3D11_MAPPED_SUBRESOURCE m{};OK(dc->Map(read.Get(),i,D3D11_MAP_READ,0,&m));
            unsigned changed=0;
            for(UINT y=0;y<height;++y) {
                const auto* row=reinterpret_cast<const float*>(static_cast<const unsigned char*>(m.pData)+y*m.RowPitch);
                if(i==layer)std::memcpy(out.data()+y*width,row,width*sizeof(float));
                else for(UINT x=0;x<width;++x)changed+=row[x]!=.125f*float(i+1);
            }
            dc->Unmap(read.Get(),i);
            REQUIRE(!changed);
        }
        REQUIRE(dc->GetData(downstream.Get(),&samples,sizeof(samples),0)==S_OK);
        return true;
    }
#include "gpufx_mesh12_cutout.inc"
#include "gpufx_mesh12_colour_fixture.inc"
    bool Burst(bool shadow) {
        REQUIRE(Surface(shadow,false));
        for(UINT i=0;i<10;++i){Bind(1.f,i);dc->DrawIndexed(Count(i),0,0);}
        std::vector<float> stock,actual;
        UINT64 samples=0,visible=0;
        REQUIRE(After());REQUIRE(Read(stock,samples));REQUIRE(samples);
        unsigned native=0,reused=0;
        // No intermediate readback. The DX11 wait precedes the next
        // upload into the same D32, even when slots 1..3 are in flight.
        for(UINT frame=0;frame<12;++frame) {
            Stats s{};
            const bool submit=renderer.Begin(dc.Get(),false,s);
            if(!submit)REQUIRE(s.error==DXGI_ERROR_WAS_STILL_DRAWING);
            for(UINT i=0;i<10;++i) {
                Bind(frame%2 ? 1.f : .31f,i);
                if(submit){REQUIRE(renderer.Capture(Count(i),s));}else dc->DrawIndexed(Count(i),0,0);
            }
            if(submit) {
                renderer.End(s);
                REQUIRE(!s.failure && s.copiedDepth && !s.replayed);
                ++native;reused+=s.reusedDepth;
            }
        }
        REQUIRE(After());REQUIRE(Read(actual,visible));REQUIRE(samples==visible);
        REQUIRE(std::memcmp(stock.data(),actual.data(),stock.size()*sizeof(float))==0);
        REQUIRE(native>=4 && reused+1>=native);
        std::printf("mesh12 asynchronous array=%d native=%u reused=%u\n",shadow,native,reused);
        return true;
    }
    // Exercise the real 64 MiB physical limit. Vertices lie at the
    // end of each 24 MiB backing buffer. A and B appear again after
    // page changes, where their old addresses may no longer be read.
    bool Pages() {
        REQUIRE(Surface(true,false));
        Renderer stream;
        constexpr UINT bytes=24u<<20,oversize=65u<<20;
        ComPtr<ID3D11Buffer> boards[4],tail;
        const UINT indices[]{bytes/sizeof(Vertex)-3,bytes/sizeof(Vertex)-2,bytes/sizeof(Vertex)-1};
        REQUIRE(Buffer(tail,sizeof(indices),D3D11_BIND_INDEX_BUFFER,indices));
        for(unsigned i=0;i<4;++i) {
            const UINT size=i==3 ? oversize : bytes;
            REQUIRE(Buffer(boards[i],size,D3D11_BIND_VERTEX_BUFFER));
            const D3D11_BOX region{bytes-3u*UINT(sizeof(Vertex)),0,0,bytes,1,1};
            const float z0=.30f-.05f*float(i);
            const Vertex vertices[]{
                {{-.6f,-.55f,z0},{1,0,0,0},{0,1,2,3}},
                {{.1f,.65f,z0},{1,0,0,0},{0,1,2,3}},
                {{.55f,-.6f,z0},{1,0,0,0},{0,1,2,3}}};
            dc->UpdateSubresource(boards[i].Get(),0,&region,vertices,0,0);
        }
        auto bind=[&](UINT draw) {
            static constexpr UINT id[]{0,1,2,0,1,3};
            Bind(1.f,draw==5 ? 4u : draw);
            const UINT stride=sizeof(Vertex),offset=0;
            dc->IASetVertexBuffers(0,1,boards[id[draw]].GetAddressOf(),&stride,&offset);
            dc->IASetIndexBuffer(tail.Get(),DXGI_FORMAT_R32_UINT,0);
        };
        std::vector<float> reference,actual;
        for(UINT variant=0;variant<2;++variant) {
            const UINT calls=variant ? 6u : 5u;
            for(UINT i=0;i<calls;++i){bind(i);dc->DrawIndexed(3,0,0);}
            UINT64 expected=0;REQUIRE(After());REQUIRE(Read(reference,expected));
            if(!variant) {
                // Submit a tiny immutable list just before growth. No
                // staging read or CPU wait between these two workloads.
                Stats first{};
                Bind(1.f,0);REQUIRE(stream.Begin(dc.Get(),false,first));
                REQUIRE(stream.Capture(3,first));stream.End(first);
                REQUIRE(first.pages==1 && first.copiedDepth && first.bytes<=4096);
                REQUIRE(first.tiledPages==1 && first.tiledBytes==65536);
            }
            for(UINT mode=0;mode<3;++mode) {
                Stats s{},rejection{};
                REQUIRE(stream.Begin(dc.Get(),!mode,s));
                for(UINT i=0;i<5;++i) {
                    bind(i);
                    if(!stream.Capture(3,rejection)) {
                        std::printf("page input %u %s hr=%08lX\n",i,rejection.failure,rejection.error);return false;
                    }
                }
                if(variant) {
                    bind(5);
                    REQUIRE(!stream.Capture(3,rejection) && rejection.requiredBytes>oversize);
                }
                stream.End(s,mode==2);
                if(variant)dc->DrawIndexed(3,0,0);
                REQUIRE(!s.failure && s.draws==5 && s.pages==3 && s.bytes>120u*1024u*1024u);
                REQUIRE(s.tiledPages>=16 && s.tiledBytes>=s.bytes &&
                        s.tiledBytes-s.bytes<UINT64(s.pages)*65536);
                REQUIRE(mode ? !s.compared : s.Exact());
                REQUIRE(s.replayed==(mode==2) && s.copiedDepth==(mode!=2));
                if(mode==1)REQUIRE(s.reusedCommands);
                UINT64 visible=0;REQUIRE(After());REQUIRE(Read(actual,visible));
                REQUIRE(visible==expected && actual==reference);
                std::printf("mesh12 pages=%u mode=%u tooLarge=%u bytes=%u replay=%u reused=%u farPass=%llu\n",
                            s.pages,mode,variant,s.bytes,s.replayed,s.reusedCommands,visible);
            }
        }
        REQUIRE(stream.Retire());
        return true;
    }
    bool FreshInputs() {
        REQUIRE(Surface(false,false));
        std::vector<float> earlier;
        // Same buffer identities, new bytes, then a different index
        // count. Reuse only the completed list with identical commands.
        for(unsigned step=0;step<6;++step) {
            groundCount=step>=4 ? 3072u : 6144u;
            const unsigned size=step>=2 ? 288u : step ? 240u : 192u;
            poses[1].Reset();
            REQUIRE(Buffer(poses[1],size,D3D11_BIND_CONSTANT_BUFFER));
            const float top=.65f-.09f*float(step);
            const Vertex vertices[]{
                {{-.5f,-.5f,.2f},{.1f,.2f,.3f,.4f},{0,1,2,3}},
                {{0.f,top,.3f},{.1f,.2f,.3f,.4f},{0,1,2,3}},
                {{.5f,-.5f,.4f},{.1f,.2f,.3f,.4f},{0,1,2,3}}};
            dc->UpdateSubresource(vb[0].Get(),0,nullptr,vertices,0,0);
            for(UINT i=0;i<10;++i){Bind(1.f,i);dc->DrawIndexed(Count(i),0,0);}
            std::vector<float> stock,actual;
            UINT64 expected=0,seen=0;
            REQUIRE(After());REQUIRE(Read(stock,expected));REQUIRE(expected && stock!=earlier);
            Stats s{};
            REQUIRE(renderer.Begin(dc.Get(),false,s));
            for(UINT i=0;i<10;++i){Bind(1.f,i);REQUIRE(renderer.Capture(Count(i),s));}
            renderer.End(s);
            REQUIRE(!s.failure && s.copiedDepth && !s.replayed);
            REQUIRE(s.savedGeometry==732);
            REQUIRE(s.savedPalette==8u*(kPaletteBytes-PaletteSpan(size)));
            REQUIRE(s.savedTransfer>=s.savedPalette-4095 && s.savedTransfer<=s.savedPalette+4095);
            if(step==2 || step==4)REQUIRE(!s.reusedCommands);
            if(step%2)REQUIRE(s.reusedCommands);
            REQUIRE(After());REQUIRE(Read(actual,seen));REQUIRE(seen==expected && stock==actual);
            earlier=stock;
            std::printf("mesh12 changed source count=%u reusedList=%d saved=%llu b1=%u packed=%u avoided=%llu\n",
                        groundCount,s.reusedCommands,s.savedGeometry,size,s.bytes,s.savedTransfer);
        }
        groundCount=6144;poses[1].Reset();return Buffer(poses[1],192,D3D11_BIND_CONSTANT_BUFFER);
    }
    bool Run(bool shadow,bool shared,float clear) {
        REQUIRE(Surface(shadow,shared));
        for(UINT i=0;i<10;++i){Bind(clear,i);dc->DrawIndexed(Count(i),0,0);}
        std::vector<float> stock,actual;
        UINT64 samples=0;
        REQUIRE(After());REQUIRE(Read(stock,samples));
        REQUIRE((clear>.6f)==(samples>0));
        for(int mode=0;mode<3;++mode) {
            Stats s{};const bool proof=mode==0,cancel=mode==2;
            REQUIRE(renderer.Begin(dc.Get(),proof,s));REQUIRE(!renderer.Retire());
            for(UINT i=0;i<10;++i) {
                Bind(clear,i);
                if(!renderer.Capture(Count(i),s)) {
                    std::printf("capture %u %s %08lX\n",i,s.failure ? s.failure : "unknown",s.error);return false;
                }
            }
            renderer.End(s,cancel);
            if(s.failure) {
                std::printf("submit %s %08lX\n",s.failure,s.error);return false;
            }
            REQUIRE(s.executed==!cancel && s.copiedDepth==!cancel);
            if(proof) {
                std::printf("mesh12 array=%d shared=%d clear=%.2f kinds=%02X changes=%u/%u diff=%u\n",
                    shadow,shared,clear,s.kinds,s.changed11,s.changed12,s.different);
                REQUIRE(s.compared && !s.different && s.Exact()==(clear>0));
            }
            REQUIRE(s.draws==10 && s.indices==6171 && s.kinds==31 && s.slice==layer);
            REQUIRE(s.replayed==cancel);
            UINT64 visible=0;
            REQUIRE(After());REQUIRE(Read(actual,visible));
            REQUIRE(visible==samples);
            if(!proof && !cancel)std::printf("mesh12 far D3D11 samples=%llu/%llu\n",visible,samples);
            REQUIRE(std::memcmp(stock.data(),actual.data(),stock.size()*sizeof(float))==0);
        }
        return true;
    }
};
} // namespace

int main(int argc,char** argv) {
    if(!Logic())return 1;
    if(argc>1) {
        Rig rig;
        if(!rig.Init(!std::strcmp(argv[1],"--hardware")))return 2;
        for(bool shadow:{false,true})for(bool shared:{false,true})for(float clear:{1.f,.31f,0.f})
            if(!rig.Run(shadow,shared,clear))return 3;
        for(bool shadow:{false,true})if(!rig.Burst(shadow))return 4;
        if(!rig.FreshInputs())return 5;
        if(argc>2) {
            if(!std::strcmp(argv[2],"--pages")) {
                if(!rig.Pages())return 8;
            } else if(!std::strcmp(argv[2],"--colour")) {
                if(!rig.PaintCorpus())return 7;
            } else if(std::strcmp(argv[2],"--cutouts") || !rig.Corpus())return 6;
        }
    }
    std::puts("mesh12 ok");
    return 0;
}
