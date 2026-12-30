// The voxel buildings in the game's passes (src/voxel_render.cpp, src/voxel_render_logic.h). `logic`: what needs neither game nor
// device. `install`: the hooks put into an image that holds the sites' bytes, all or none. `draw` and `fault`: the hooks run as
// the game runs them, over a renderer of the test's own laid out like the game's (its lists, its instance poses, its cache of
// what is bound), on WARP: the stock model read back, the surface built, drawn on four deferred contexts at once, and the
// pictures compared with the stock's own.
#include "voxel_render_logic.h"
#include "voxel_surface_scene.h"
#include "edf_layout.h"
#include "map_packs.h"
#include <windows.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <thread>

using Microsoft::WRL::ComPtr;
using namespace crew::voxel;
using namespace crew::voxel::render;
using crew::At;
using crew::Put;
using Byte=unsigned char;

static std::atomic<int> failures{0};
#define CHECK(c) do { if(!(c)) { std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c); ++failures; } } while(0)

static std::vector<std::string> logged;
static std::mutex logLock;
static crew::mappacks::Ref fracture{};
static int finds=0;
namespace crew {
unsigned char* image=nullptr;
void Log(const char* format,...) noexcept {
    char text[600];
    va_list a;va_start(a,format);std::vsnprintf(text,sizeof(text),format,a);va_end(a);
    const std::lock_guard<std::mutex> lock(logLock);
    std::printf("  log: %s\n",text);
    logged.emplace_back(text);
}
namespace mappacks {
Ref* Find(void*,Ref* out,const wchar_t* name,const wchar_t*,bool) noexcept {
    ++finds;
    *out={};
    if(!std::wcscmp(name,crew::voxel::kFractureModel) && ::fracture.ptr){*out=::fracture;InterlockedIncrement(reinterpret_cast<volatile LONG*>(::fracture.ctrl+8));}
    return out;
}
}  // namespace mappacks
}  // namespace crew

namespace {
bool Logged(const char* what) {
    const std::lock_guard<std::mutex> lock(logLock);
    return std::any_of(logged.begin(),logged.end(),[&](const std::string& s) { return s.find(what)!=std::string::npos; });
}
bool Close(float a,float b,float e=1e-4f) { return std::fabs(a-b)<=e; }
struct P3 { float v[3]; };
P3 Apply(const Place& p,P3 a) { P3 r;Turn(p.q,a.v,r.v);for(int k=0;k<3;++k)r.v[k]+=p.t[k];return r; }
Place Yaw(float degrees,float x,float y,float z) {
    const float h=degrees*3.14159265f/360;
    return {{0,std::sin(h),0,std::cos(h)},{x,y,z}};
}
Place Random(std::mt19937& r) {
    std::uniform_real_distribution<float> d(-1,1);
    Place p;
    float n=0;
    do{n=0;for(float& f:p.q){f=d(r);n+=f*f;}}while(n<0.01f || n>1);
    for(float& f:p.q)f/=std::sqrt(n);
    for(float& f:p.t)f=d(r)*50;
    return p;
}
void Matrix(const Place& p,float* m) {
    const float axes[3][3]={{1,0,0},{0,1,0},{0,0,1}};
    for(int a=0;a<3;++a){float r[3];Turn(p.q,axes[a],r);for(int k=0;k<3;++k)m[4*a+k]=r[k];m[4*a+3]=0;}
    for(int k=0;k<3;++k)m[12+k]=p.t[k];
    m[15]=1;
}
class Draws : public SurfaceDraws {
public:
    Draws(std::uint32_t version,std::vector<DrawRange> r){version_=version;ranges_=std::move(r);}
};

// ---- logic ----
void TestPoses() {
    std::mt19937 r(7);
    for(int i=0;i<200;++i) {
        const Place a=Random(r),b=Random(r);
        const P3 p=Random(r).t[0]>0 ? P3{{1,2,3}} : P3{{-4,5,0.5f}};
        const P3 x=Apply(Compose(a,b),p),y=Apply(a,Apply(b,p)),back=Apply(Inverse(a),Apply(a,p));
        float m[16];Matrix(a,m);
        Place c;
        CHECK(FromMatrix(m,&c));
        const P3 z=Apply(c,p),w=Apply(a,p);
        for(int k=0;k<3;++k){CHECK(Close(x.v[k],y.v[k],2e-3f));CHECK(Close(back.v[k],p.v[k],2e-3f));CHECK(Close(z.v[k],w.v[k],2e-3f));}
        // A body at rest is where the stock put the part; a turned one turns about the building's own origin.
        DrawBody rest;
        CHECK(Near(ShellAt(a,b,rest),a) || Near(a,ShellAt(a,b,rest)));
        DrawBody fell;const Place f=Random(r);
        std::memcpy(fell.rotation,f.q,16);std::memcpy(fell.offset,f.t,12);
        const Place building=Compose(a,Inverse(b));
        const P3 at=Apply(ShellAt(a,b,fell),p),want=Apply(building,Apply(f,Apply(b,p))),in=Apply(InsideAt(a,b,fell),p),wantIn=Apply(building,Apply(f,p));
        for(int k=0;k<3;++k){CHECK(Close(at.v[k],want.v[k],3e-3f));CHECK(Close(in.v[k],wantIn.v[k],3e-3f));}
        // Its bone and the part's place: the vertex's way to the building.
        float bone[16],to[12];Matrix(f,bone);ToBuilding(bone,b,to);
        const P3 v=Apply(b,Apply(f,p));
        for(int k=0;k<3;++k)CHECK(Close(p.v[0]*to[k]+p.v[1]*to[3+k]+p.v[2]*to[6+k]+to[9+k],v.v[k],2e-3f));
    }
    float m[16];Matrix(Place{},m);Place out;
    m[0]=1.1f;CHECK(!FromMatrix(m,&out));
    m[0]=-1;CHECK(!FromMatrix(m,&out));
    float bones[24]{};
    WritePose(Yaw(90,1,2,3),bones,3);
    for(int i=0;i<3;++i)CHECK(bones[i*8+4]==1 && bones[i*8+5]==2 && bones[i*8+6]==3 && bones[i*8+7]==1 && Close(bones[i*8+1],0.70710678f));
    Hide(bones,3);
    for(int i=0;i<3;++i)CHECK(bones[i*8+5]<-90000 && bones[i*8+4]==1);
}
void TestMeshes() {
    const Element e[]={{"BINORMAL",0,7,0},{"Tangent",0,7,8},{"NORMAL",0,7,16},{"POSITION",0,4,24},{"TEXCOORD",0,12,36},{"TEXCOORD",2,12,40},{"BLENDWEIGHT",0,1,44},{"BLENDINDICES",0,21,60}};
    Read r=ReadLayout(e,8,64);
    CHECK(r.layout.position==24 && r.layout.positionFormat==4 && r.layout.tangent==8 && r.layout.uv==36 && r.layout.uv1==-1 && r.layout.uv2==40 && r.layout.weight==44 && r.bone==60 && Writable(r.layout));
    const std::uint16_t strip[]={0,1,2,3,3,0xFFFF,4,5,6,7};
    std::vector<std::uint32_t> t;
    const auto* const s=reinterpret_cast<const Byte*>(strip);
    CHECK(Triangles(s,sizeof(strip),10,DXGI_FORMAT_R16_UINT,true,8,&t));
    CHECK((t==std::vector<std::uint32_t>{0,1,2,2,1,3,4,5,6,6,5,7}));
    CHECK(!Triangles(s,sizeof(strip),10,DXGI_FORMAT_R16_UINT,true,7,&t));
    CHECK(!Triangles(s,sizeof(strip),11,DXGI_FORMAT_R16_UINT,true,8,&t));
    CHECK(!Triangles(s,sizeof(strip),3,DXGI_FORMAT_UNKNOWN,true,8,&t));
    const std::uint32_t list[]={2,1,0,5,4,3,9};
    CHECK(Triangles(reinterpret_cast<const Byte*>(list),sizeof(list),7,DXGI_FORMAT_R32_UINT,false,6,&t) && t.size()==6 && t[3]==5);
    // Bones: one for the mesh, however many carry the same; not two that differ, nor a vertex between two.
    std::vector<float> bones(48,0);
    for(int b=0;b<3;++b)for(int k=0;k<4;++k)bones[static_cast<std::size_t>(b*16+k*5)]=1;
    bones[2*16+13]=5;
    std::vector<Byte> v(64*4,0);
    const auto weight=[&](int i,float w) { std::memcpy(&v[static_cast<std::size_t>(i*64+44)],&w,4); };
    for(int i=0;i<4;++i)weight(i,1);
    v[60]=0;v[64+60]=1;
    CHECK(BoneOf(r,v,bones)==bones.data());
    v[128+60]=2;CHECK(!BoneOf(r,v,bones));
    for(int i=0;i<4;++i)v[static_cast<std::size_t>(i*64+60)]=2;
    CHECK(BoneOf(r,v,bones)==bones.data()+32);
    weight(1,0.5f);CHECK(!BoneOf(r,v,bones));
    weight(1,1);v[60]=9;CHECK(!BoneOf(r,v,bones));
    r.bone=-1;CHECK(!BoneOf(r,v,bones));
    bones.resize(32);CHECK(BoneOf(r,v,bones)==bones.data());
}
void TestLatch() {
    Latch<int> l;
    std::weak_ptr<const int> first;
    {const auto a=std::make_shared<const int>(1);first=a;l.Publish(a);}
    CHECK(!l.Front());                                  // nothing changes until the seam
    CHECK(l.Seam() && l.Front() && *l.Front()==1 && !l.Seam() && *l.Front()==1);
    l.Publish(std::make_shared<const int>(2));l.Publish(std::make_shared<const int>(3));
    CHECK(*l.Front()==1 && l.Seam() && *l.Front()==3);
    for(std::size_t i=1;i<kKeptFrames;++i){CHECK(!first.expired());l.Seam();}
    CHECK(!first.expired());l.Seam();CHECK(first.expired());
    l.Publish(nullptr);CHECK(l.Seam() && !l.Front());
    l.Publish(std::make_shared<const int>(4));l.Seam();l.Clear();CHECK(!l.Front() && !l.Seam());
}
struct FakeSurface {
    int steps=1;float gpu=0;bool refuse=false,fail=false;int id=0;
    std::vector<int>* order=nullptr;double* clock=nullptr;
    bool Start(int) { order->push_back(id);return !refuse; }
    SurfaceStep Step(void*,float) { *clock+=1;return fail ? SurfaceStep::failed : --steps ? SurfaceStep::going : SurfaceStep::done; }
    int late=0;                                         // frames till the graphics card says what it took
    bool Clocked(void*) { return late--<=0; }
    SurfaceStats Stats() const { SurfaceStats s;s.gpuMs=gpu;return s; }
};
struct FakeJob { std::shared_ptr<FakeSurface> surface;int job=0; };
void TestLine() {
    std::vector<int> order;double clock=0;
    BuildLine<FakeJob> line;
    std::vector<std::shared_ptr<FakeSurface>> theirs;
    const auto add=[&](int id,int steps,float gpu,bool refuse=false,bool fail=false) {
        auto s=std::make_shared<FakeSurface>();
        s->id=id;s->steps=steps;s->gpu=gpu;s->refuse=refuse;s->fail=fail;s->order=&order;s->clock=&clock;
        theirs.push_back(s);
        line.Add({s,0});
    };
    const auto run=[&] { return line.Run(static_cast<void*>(nullptr),2.5f,[&] { return clock; }); };
    add(1,3,0);add(2,1,5);add(3,1,-1);add(4,1,0,true);add(5,1,0,false,true);add(6,1,0);
    Built b=run();CHECK(!b.done && line.Size()==6);     // under way: one that is not done holds the others back
    b=run();CHECK(!b.done);
    b=run();CHECK(b.done==2 && line.Size()==4);         // 1, then 2, whose graphics time uses up the frame
    b=run();CHECK(b.done==2 && b.refused==1 && b.failed==1 && line.Empty());
    CHECK((order==std::vector<int>{1,2,3,4,5,6}));      // each told its job once
    add(7,1,0);add(8,1,0);theirs[6].reset();
    b=run();CHECK(b.done==1 && line.Empty() && order.back()==8 && order.size()==7);     // nobody's any more: passed over
    run();CHECK(!line.Timing());
    add(9,1,0);theirs.back()->late=2;
    b=run();CHECK(b.done==1 && line.Empty() && line.Timing());
    run();CHECK(line.Timing());run();CHECK(line.Timing());
    run();CHECK(!line.Timing());                        // asked for in the frames after, with nothing left to build
    add(10,1,0);theirs.back()->late=100;run();theirs.pop_back();
    run();CHECK(!line.Timing());                        // gone: nobody asks
}
void TestBox() {
    CullBox b;float row[16];
    const float at[3]={10,5,0};
    const float in[2][3]={{8,3,-1},{12,6,1}};
    CHECK(!b.Hold(at,5,in[0],in[1],row));
    const float out[2][3]={{8,-20,-1},{30,6,1}};
    CHECK(b.Hold(at,5,out[0],out[1],row));
    const auto holds=[&](const float* low,const float* high) { for(int k=0;k<3;++k)if(row[12+k]-row[5*k]>low[k] || row[12+k]+row[5*k]<high[k])return false;return true; };
    CHECK(holds(out[0],out[1]) && holds(in[0],in[1]) && row[1]==0 && row[15]==1);
    // The room's origin moves by 100: the box moves with it and does not grow.
    float c[3]={row[12]+100,row[13],row[14]};
    const float rad=std::sqrt(row[0]*row[0]+row[5]*row[5]+row[10]*row[10]);
    const float moved[2][3]={{108,-20,-1},{130,6,1}};
    CHECK(!b.Hold(c,rad,moved[0],moved[1],row));
    // The game made its own again: begun anew from that.
    CHECK(b.Hold(at,5,out[0],out[1],row) && holds(out[0],out[1]) && row[0]<20);
    const float bad[3]={NAN,0,0};CHECK(!b.Hold(at,5,bad,out[1],row));
}

// ---- A renderer like the game's ----
template<std::size_t N> struct Block { alignas(16) Byte b[N]{};operator Byte*() { return b; } };
void MakeImage() {
    crew::image=static_cast<Byte*>(VirtualAlloc(nullptr,0x2200000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    CHECK(crew::image);
}
void __fastcall InstanceVisit(Byte*,Byte*,std::uint32_t,std::uint32_t,std::uint8_t,void*) {}
void DrainVisit() noexcept {}
void TestInstall() {
    MakeImage();
    Byte* const im=crew::image;
    FillForTest(im);
    CHECK(!RegisterInstanceDraw(nullptr,DrainVisit) && !RegisterInstanceDraw(InstanceVisit,nullptr));
    CHECK(RegisterInstanceDraw(InstanceVisit,DrainVisit));
    CHECK(!RegisterInstanceDraw(InstanceVisit,DrainVisit) && !InstanceDrawReady());
    void** const slot=reinterpret_cast<void**>(im+0x176B9F8);
    const std::size_t sites[4]={0x175039,0x175F44,0x175E60,0x11A3066};
    Byte was[4][5];
    for(int i=0;i<4;++i)std::memcpy(was[i],im+sites[i],5);
    const auto same=[&] { for(int i=0;i<4;++i)if(std::memcmp(was[i],im+sites[i],5))return false;return true; };
    im[0x1151330]^=1;                                    // one byte of one function
    *slot=im+0x1701D0;
    CHECK(!InstallRender() && !RenderReady() && same() && *slot==im+0x1701D0);
    im[0x1151330]^=1;
    *slot=nullptr;                                       // the last of the hooks refused: the four calls put back
    CHECK(!InstallRender() && !RenderReady() && same());
    *slot=im+0x1701D0;
    CHECK(InstallRender() && RenderReady() && *slot!=im+0x1701D0);
    for(int i=0;i<4;++i)CHECK(im[sites[i]]==0xE8 && std::memcmp(was[i],im+sites[i],5));
    CHECK(InstallRender());                              // twice is once
    CHECK(InstanceDrawReady() && !RegisterInstanceDraw(InstanceVisit,DrainVisit));
    Byte unit[0x38]{};
    const void* const table=im+0x176B9F0;
    const auto writer=*slot;
    CHECK(InspectUnitWriter(table,writer,unit)==UnitWriter::original);
    CHECK(InspectUnitWriter(im+0x178FCC0,writer,unit)==UnitWriter::foreign);
    CHECK(InspectUnitWriter(table,im+0x1701D0,unit)==UnitWriter::foreign);
    CHECK(InspectUnitWriter(table,writer,nullptr)==UnitWriter::foreign);
    *slot=im+0x1701D0;
    CHECK(InspectUnitWriter(table,writer,unit)==UnitWriter::foreign);
    *slot=writer;
}

constexpr int kSide=256,kWorkers=4;
struct Wrap { Block<0x28> b;ComPtr<ID3D11Buffer> buffer; };
struct Mesh {
    Block<0x70> record;Block<0x140> geometry;Wrap vb,ib;std::vector<std::array<Byte,0x28>> elements;
    // The reference {record, instance}; instance -> effect -> table -> +0x58 techniques (0x20 each, passes at +0x18).
    Block<0x10> ref;Block<0x10> instance;Block<0x10> effect;Block<0x60> table;Block<0x20> technique;
};
struct Holder {
    Block<0x1E8> b;std::vector<std::unique_ptr<Mesh>> meshes;std::vector<std::array<Byte,0x70>> objects;std::vector<const Byte*> refs;
    std::vector<std::array<Byte,0x110>> bones;float colour=0,lift=0;
};
struct Group { Block<0x30> b; };
struct Gpu {
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps;ComPtr<ID3D11InputLayout> layout;
    ComPtr<ID3D11RasterizerState> raster;ComPtr<ID3D11DepthStencilState> depth;
} gpu;
struct Worker {                                          // a render worker's context, 0x2768 bytes in the game
    Block<0x2768> b;ComPtr<ID3D11DeviceContext> native;ComPtr<ID3D11Buffer> poses;
    ComPtr<ID3D11Texture2D> target,depth,copy;ComPtr<ID3D11RenderTargetView> rtv;ComPtr<ID3D11DepthStencilView> dsv;
    std::vector<std::uint32_t> picture;
};
Hooks hooks;
std::atomic<int> wrongBindings{0},drawnCalls{0};
std::atomic<bool> faultNested{false};
float placedRows[16];int placed=0;
std::vector<Holder*> holders;
Holder* HolderOf(const Byte* b) { for(Holder* h:holders)if(h->b.b==b)return h;return nullptr; }

struct Constants { float pose[16][8];float colour,lift,pad[2]; };
thread_local Worker* working=nullptr;
thread_local Constants constants;

bool BindingsRight(Byte* ctx) {
    auto* const c=At<ID3D11DeviceContext*>(ctx,8);
    ComPtr<ID3D11Buffer> v,i;UINT stride=0,offset=0,at=0;DXGI_FORMAT f;D3D11_PRIMITIVE_TOPOLOGY t;
    c->IAGetVertexBuffers(0,1,&v,&stride,&offset);c->IAGetIndexBuffer(&i,&f,&at);c->IAGetPrimitiveTopology(&t);
    return v.Get()==At<ID3D11Buffer*>(ctx,0x400) && stride==At<UINT>(ctx,0x500) && i.Get()==At<ID3D11Buffer*>(ctx,0x3F0) && f==At<DXGI_FORMAT>(ctx,0x3F8) &&
           (At<int>(ctx,0x78) || t==At<D3D11_PRIMITIVE_TOPOLOGY>(ctx,0x1F8));
}
std::int64_t __fastcall Prepare(void* ref,Byte* ctx,std::uint32_t,std::uint32_t,std::uint8_t) {
    const Byte* const record=At<const Byte*>(ref,0);
    const Byte* const g=At<const Byte*>(record,0x58);
    auto* const c=At<ID3D11DeviceContext*>(ctx,8);
    const Byte* const vb=At<const Byte*>(g,0x20);const Byte* const ib=At<const Byte*>(g,0x48);
    ID3D11Buffer* const v=At<ID3D11Buffer*>(vb,0);ID3D11Buffer* const i=At<ID3D11Buffer*>(ib,0);
    const UINT stride=At<UINT>(vb,0x24),none=0;const auto f=At<DXGI_FORMAT>(ib,0x24);
    if(At<ID3D11Buffer*>(ctx,0x400)!=v || At<UINT>(ctx,0x500)!=stride){Put(ctx,0x400,v);Put(ctx,0x500,stride);c->IASetVertexBuffers(0,1,&v,&stride,&none);}
    if(At<ID3D11Buffer*>(ctx,0x3F0)!=i || At<DXGI_FORMAT>(ctx,0x3F8)!=f){Put(ctx,0x3F0,i);Put(ctx,0x3F8,f);c->IASetIndexBuffer(i,f,0);}
    if(At<int>(ctx,0x1F8)!=At<int>(record,0x60)){Put(ctx,0x1F8,At<int>(record,0x60));Put(ctx,0x78,At<int>(ctx,0x78)|8);}
    return 0;
}
void __fastcall Pass(Byte* ctx,void* effect,std::int64_t,std::uint64_t) {
    if(faultNested && At<int>(effect,8)==1)*static_cast<volatile int*>(nullptr)=1;
    At<ID3D11DeviceContext*>(ctx,8)->UpdateSubresource(working->poses.Get(),0,nullptr,&constants,0,0);
}
void __fastcall Flush(Byte* state,ID3D11DeviceContext* c) {
    Byte* const ctx=state-0x20;
    if(At<int>(ctx,0x78)&8)c->IASetPrimitiveTopology(At<D3D11_PRIMITIVE_TOPOLOGY>(ctx,0x1F8));
    Put(ctx,0x78,0);
}
void __fastcall StockMeshDraw(Byte* object,Byte* ctx,std::uint32_t flags,std::uint32_t instances,std::uint8_t shadow,void* last) {
    if(*object==1)return;
    const std::size_t list=flags==2 ? 0x58 : 0x38;
    for(std::uint64_t i=0;i<At<std::uint64_t>(object,list+0x10);++i) {
        Byte* const ref=At<Byte**>(object,list)[i];
        const auto t=Prepare(ref,ctx,flags,instances,shadow);
        Pass(ctx,At<void*>(At<Byte*>(ref,8),0),t,0);
        if(At<int>(ctx,0x78))Flush(ctx+0x20,At<ID3D11DeviceContext*>(ctx,8));
        At<ID3D11DeviceContext*>(ctx,8)->DrawIndexedInstanced(At<UINT>(At<Byte*>(ref,0),0x18),instances,0,0,0);
    }
    if(last)Put<std::int64_t>(last,8,0);
}
std::atomic<unsigned> visitedStock{0},drainedStock{0};
void __fastcall WrappedMesh(Byte* object,Byte* ctx,std::uint32_t flags,std::uint32_t instances,
                            std::uint8_t shadow,void* last) {
    visitedStock.fetch_add(1,std::memory_order_relaxed);
    StockMeshDraw(object,ctx,flags,instances,shadow,last);
}
void FlushOrdinary() noexcept {drainedStock.fetch_add(1,std::memory_order_relaxed);}
void __fastcall StockPose(Byte* unit,Byte* resource,int bones,float* out) {
    const Byte* const item=At<const Byte*>(unit,0x28);
    float q[4]={0,0,0,1};
    if(At<std::uint16_t>(item,0x20)!=0xFFFF)std::memcpy(q,At<const Byte*>(resource,0x28)+At<std::uint16_t>(item,0x20)*16,16);
    for(int i=0;i<bones;++i){std::memcpy(out+i*8,q,16);std::memcpy(out+i*8+4,item+0x10,16);}
}
// 0x175BF0: the units' poses by their own slot 1, then each object's meshes through the call the module hooks.
std::uint32_t __fastcall StockDraw(void*,Byte* group,int,Byte* ctx,Byte* resource,std::uint32_t flags) {
    Holder* const h=HolderOf(At<Byte*>(group,0x20));
    const int bones=static_cast<int>(h->bones.size());
    std::uint32_t n=0,drawn=0;
    std::vector<float> poses(static_cast<std::size_t>(bones)*8+8);
    for(Byte* u=At<Byte*>(group,0x10);u;u=At<Byte*>(u,0x10)) {
        poses[static_cast<std::size_t>(bones)*8]=77;     // a word past the bones: nobody writes there
        reinterpret_cast<PoseFn>(At<void**>(u,0)[1])(u,resource,bones,poses.data());
        if(poses[static_cast<std::size_t>(bones)*8]!=77)++wrongBindings;
        if(n<16)std::memcpy(constants.pose[n++],poses.data(),32);
    }
    constants.colour=h->colour;constants.lift=h->lift;
    std::int64_t last[2]={0,-1};
    for(auto& o:h->objects) {
        hooks.mesh(o.data(),ctx,flags,n,0,last);
        drawn+=n;++drawnCalls;
        if(!BindingsRight(ctx))++wrongBindings;
    }
    return drawn;
}
void __fastcall StockPlace(void* r,const float* rows) {
    ++placed;std::memcpy(placedRows,rows,64);
    std::memcpy(static_cast<Byte*>(r)+0x50,rows+12,12);
    Put<float>(r,0x64,std::sqrt(rows[0]*rows[0]+rows[5]*rows[5]+rows[10]*rows[10]));
}
int seams=0;
void __fastcall StockSeam(void*) { ++seams; }

ComPtr<ID3D11Buffer> Buffer(const void* data,std::size_t size,UINT bind) {
    D3D11_BUFFER_DESC d{static_cast<UINT>(size),D3D11_USAGE_DEFAULT,bind,0,0,0};D3D11_SUBRESOURCE_DATA s{data,0,0};
    ComPtr<ID3D11Buffer> b;CHECK(SUCCEEDED(gpu.device->CreateBuffer(&d,data ? &s : nullptr,&b)));return b;
}
std::unique_ptr<Mesh> MakeMesh(const StockMesh& m,bool fractured) {
    auto r=std::make_unique<Mesh>();
    r->vb.buffer=Buffer(m.vertices.data(),m.vertices.size(),D3D11_BIND_VERTEX_BUFFER);
    std::vector<std::uint16_t> i;
    for(const std::uint32_t x:m.indices)i.push_back(static_cast<std::uint16_t>(x));
    r->ib.buffer=Buffer(i.data(),i.size()*2,D3D11_BIND_INDEX_BUFFER);
    Put(r->vb.b.b,0,r->vb.buffer.Get());Put<UINT>(r->vb.b.b,0x24,static_cast<UINT>(m.layout.stride));
    Put<UINT>(r->vb.b.b,0x20,static_cast<UINT>(m.vertices.size()/static_cast<std::size_t>(m.layout.stride)));
    Put(r->ib.b.b,0,r->ib.buffer.Get());Put<int>(r->ib.b.b,0x24,DXGI_FORMAT_R16_UINT);
    static const Element e[]={{"BINORMAL",0,7,0},{"TANGENT",0,7,8},{"NORMAL",0,7,16},{"POSITION",0,4,24},{"TEXCOORD",0,12,36},{"BLENDWEIGHT",0,1,44},{"BLENDINDICES",0,21,60}};
    for(const Element& x:e) {
        std::array<Byte,0x28> b{};
        Put(b.data(),8,x.name);Put(b.data(),0x10,x.channel);Put(b.data(),0x14,x.format);Put(b.data(),0x18,x.offset);
        r->elements.push_back(b);
    }
    Put(r->geometry.b,0x20,r->vb.b.b);Put(r->geometry.b,0x48,r->ib.b.b);
    Put(r->geometry.b,0x128,r->elements.data());Put<std::uint64_t>(r->geometry.b,0x138,r->elements.size());
    Put<UINT>(r->record.b,0x18,static_cast<UINT>(i.size()));Put(r->record.b,0x58,r->geometry.b);Put<int>(r->record.b,0x60,4);
    Put(r->ref.b,0,r->record.b);Put(r->ref.b,8,r->instance.b);Put(r->instance.b,0,r->effect.b);Put(r->effect.b,0,r->table.b);
    Put<int>(r->effect.b,8,fractured);
    Put(r->table.b,0x58,r->technique.b);Put<std::uint64_t>(r->technique.b,0x18,1);
    return r;
}
std::unique_ptr<Holder> MakeHolder(const StockMesh& m,float colour,float lift,std::uint32_t passes=0x3F) {
    auto h=std::make_unique<Holder>();
    h->colour=colour;h->lift=lift;
    h->meshes.push_back(MakeMesh(m,colour>0.9f));
    h->refs.push_back(h->meshes[0]->ref.b);
    h->objects.resize(1);
    for(const std::size_t list:{0x38,0x58}){Put(h->objects[0].data(),list,h->refs.data());Put<std::uint64_t>(h->objects[0].data(),list+0x10,1);}
    h->bones.resize(2);
    for(auto& b:h->bones){float t[16];Matrix(Yaw(0,0,lift,0),t);std::memcpy(b.data()+0x30,t,64);}
    Put(h->b.b,0,crew::image+0x1790498);                 // Holder_SkinningModel: what our own mdbs, their meshes skinned, become
    Put(h->b.b,0x78,h->objects.data());Put<std::uint64_t>(h->b.b,0x88,1);
    Put(h->b.b,0x130,h->bones.data());Put<std::uint64_t>(h->b.b,0x140,2);
    Put<std::uint32_t>(h->b.b,0x1E0,passes);
    holders.push_back(h.get());
    return h;
}
void* unitTable[2];
// A placement: three render objects from +0xC0. Their +0x98 is the address 0x1169B0 gave (0x116DBA: its own [rsp+0x50]): whatever ran
// since has written over it. Where the building stands only whoever placed it knows (`at`).
struct Preload {
    Block<0x340> b;Pose at{};float stack[16];std::vector<std::array<Byte,0x50>> items;std::vector<std::array<Byte,0x38>> units;
    const void* Render() { return b.b+0xC0; }
};
struct City {
    scene::Building building=scene::Make(24,20,3,0.3f,scene::Generated());
    Place parts[2]={Yaw(90,3,0,-2),Yaw(-30,-1,2,4)};
    float lifts[2]={1.5f,-0.75f};
    std::unique_ptr<Holder> models[3],fractured;
    Group groups[3];
    std::vector<std::array<Byte,0x30>> list;std::vector<std::array<float,4>> turns;
    Block<0x200> set,renderer,mgr,resource,mapb,mapo;Block<0x20> control;
    std::unique_ptr<Preload> places[2];
    CRITICAL_SECTION* const lock=reinterpret_cast<CRITICAL_SECTION*>(set.b+0x108);
    City() {
        for(int k=0;k<2;++k) {
            StockMesh m=building.meshes[static_cast<std::size_t>(k)];
            const Place back=Inverse(parts[k]);
            for(std::size_t v=0;v<m.vertices.size();v+=64) {
                P3 p;std::memcpy(p.v,&m.vertices[v+24],12);
                p=Apply(back,p);p.v[1]-=lifts[k];
                std::memcpy(&m.vertices[v+24],p.v,12);m.vertices[v+60]=1;
            }
            models[k]=MakeHolder(m,k ? 0.5f : 0.25f,lifts[k]);
            if(!k)models[2]=MakeHolder(m,0.25f,lifts[0]);            // its far model
        }
        StockMesh one=building.meshes[0];one.indices.resize(6);
        fractured=MakeHolder(one,1.0f,0.0f);
        Put<int>(control.b,8,1);
        list.resize(3);
        for(int k=0;k<3;++k)Put(list[static_cast<std::size_t>(k)].data(),0x20,models[k]->b.b);
        for(int n=0;n<2;++n)Place_(n,Yaw(n ? 0.0f : 40.0f,n ? 22.0f : -14.0f,2,0));
        InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(set.b+0x108));
        Put(set.b,0x90,turns.data());Put<std::uint64_t>(set.b,0xA0,turns.size());
        Put(set.b,0xB8,list.data());Put<std::uint64_t>(set.b,0xC8,3);
        Put(renderer.b,0x68,set.b);Put(mgr.b,0x38,renderer.b);
        Put(mgr.b,0x10,mapb.b);Put(mgr.b,0x18,mapo.b);Put(mgr.b,0x28,resource.b);Put<int>(mapb.b,0x24,1);
        Put(crew::image,0x20B2990,mgr.b);
        for(int n=0;n<2;++n)Link(n);
    }
    void Place_(int n,const Place& at) {
        if(!places[n])places[n]=std::make_unique<Preload>();
        Preload& p=*places[n];
        for(int k=0;k<4;++k)p.at.rotation[k]=at.q[k];
        for(int k=0;k<3;++k)p.at.position[k]=at.t[k];
        for(int k=0;k<16;++k)p.stack[k]=k&1 ? 7.3e-39f : -3.1e11f*static_cast<float>(k+1);
        for(const std::size_t r:{0xC0,0x180,0x240})Put<const float*>(p.b.b+r,0x98,p.stack);
        Put<const void*>(p.b.b+0xC0,0x10,this);
        Put<float>(p.b.b+0xC0,0x50,at.t[0]);Put<float>(p.b.b+0xC0,0x54,at.t[1]+5);Put<float>(p.b.b+0xC0,0x58,at.t[2]);Put<float>(p.b.b+0xC0,0x64,12);
        p.items.resize(2);p.units.resize(3);
        for(std::size_t k=0;k<2;++k) {
            const Place w=Compose(at,parts[k]);
            const std::size_t turn=static_cast<std::size_t>(n)*2+k;
            if(turns.size()<=turn)turns.resize(turn+1);
            std::memcpy(turns[turn].data(),w.q,16);
            Byte* const item=p.items[k].data();
            Put<float>(item,0,k ? 0.0f : 900.0f);        // the roof is seen from any distance
            std::memcpy(item+0x10,w.t,12);Put<float>(item,0x1C,1);Put<std::uint16_t>(item,0x20,static_cast<std::uint16_t>(turn));
            Put(item,0x30,p.units[k*2].data());Put<std::uint64_t>(item,0x40,k ? 1 : 2);
        }
        for(std::size_t u=0;u<3;++u) {
            Byte* const unit=p.units[u].data();
            Put<void**>(unit,0,unitTable);Put<int>(unit,0xC,u==0 ? 0 : u==1 ? 2 : 1);Put(unit,0x28,p.items[u/2].data());
        }
        Put(p.b.b+0xC0,0x78,p.items.data());Put<std::uint64_t>(p.b.b+0xC0,0x88,2);
    }
    // The frame's lists: the units of both placements, the walls' near model or their far one.
    void Lists(bool distant=false) {
        for(auto& g:list){Put<int>(g.data(),0xC,0);Put<void*>(g.data(),0x10,nullptr);}
        for(int n=0;n<2;++n) { units[n][0]=distant ? 1 : 0;for(const int u:units[n])Add(*places[n],static_cast<std::size_t>(u)); }
    }
    int units[2][2]={{0,2},{0,2}};
    void Add(Preload& p,std::size_t u) {
        Byte* const unit=p.units[u].data();
        Byte* const g=list[At<std::uint32_t>(unit,0xC)].data();
        Put(unit,0x10,At<void*>(g,0x10));Put(g,0x10,unit);Put<int>(g,0xC,At<int>(g,0xC)+1);
    }
    void Link(int) {}
};

void Begin(Worker& w) {
    auto* const c=w.native.Get();
    std::memset(w.b.b,0,sizeof(w.b.b));
    Put(w.b.b,8,c);
    const float black[4]={};D3D11_VIEWPORT v{0,0,kSide,kSide,0,1};
    c->ClearRenderTargetView(w.rtv.Get(),black);c->ClearDepthStencilView(w.dsv.Get(),D3D11_CLEAR_DEPTH,1,0);
    c->OMSetRenderTargets(1,w.rtv.GetAddressOf(),w.dsv.Get());c->OMSetDepthStencilState(gpu.depth.Get(),0);
    c->RSSetViewports(1,&v);c->RSSetState(gpu.raster.Get());
    c->VSSetShader(gpu.vs.Get(),nullptr,0);c->PSSetShader(gpu.ps.Get(),nullptr,0);c->IASetInputLayout(gpu.layout.Get());
    c->VSSetConstantBuffers(0,1,w.poses.GetAddressOf());c->PSSetConstantBuffers(0,1,w.poses.GetAddressOf());
}
void Record(Worker& w,City& city,int pass) {
    working=&w;
    Begin(w);
    std::uint64_t scratch[16]={64};
    std::uint32_t n=0;
    for(auto& g:city.list)if(At<int>(g.data(),0xC))n+=hooks.draw(scratch,g.data(),pass,w.b.b,city.set.b+0x68,pass==2 ? 2u : 0u);
    CHECK(n>=4 || n==0);
}
// A frame: recorded by four workers at once, `during` called while they do; executed; read. Then the seam.
void Frame(std::vector<Worker>& workers,City& city,const std::function<void()>& during={}) {
    std::vector<std::thread> threads;
    std::vector<ComPtr<ID3D11CommandList>> lists(workers.size());
    for(std::size_t i=0;i<workers.size();++i)threads.emplace_back([&,i] {
        Record(workers[i],city,static_cast<int>(i));
        if(FAILED(workers[i].native->FinishCommandList(FALSE,&lists[i])))++failures;
    });
    if(during)during();
    for(auto& t:threads)t.join();
    for(std::size_t i=0;i<workers.size();++i) {
        gpu.context->ExecuteCommandList(lists[i].Get(),TRUE);
        gpu.context->CopyResource(workers[i].copy.Get(),workers[i].target.Get());
        D3D11_MAPPED_SUBRESOURCE m{};
        CHECK(SUCCEEDED(gpu.context->Map(workers[i].copy.Get(),0,D3D11_MAP_READ,0,&m)));
        workers[i].picture.resize(kSide*kSide);
        for(int y=0;y<kSide;++y)std::memcpy(&workers[i].picture[static_cast<std::size_t>(y*kSide)],static_cast<const Byte*>(m.pData)+static_cast<std::size_t>(y)*m.RowPitch,kSide*4);
        gpu.context->Unmap(workers[i].copy.Get(),0);
    }
    hooks.seam(nullptr);
}
int Different(const std::vector<std::uint32_t>& a,const std::vector<std::uint32_t>& b) {
    int n=0;for(std::size_t i=0;i<a.size();++i)n+=a[i]!=b[i];return n;
}
int Coloured(const std::vector<std::uint32_t>& a,int red,int x0=0,int x1=kSide) {
    int n=0;
    for(int y=0;y<kSide;++y)for(int x=x0;x<x1;++x)n+=std::abs(static_cast<int>(a[static_cast<std::size_t>(y*kSide+x)]&255)-red)<=2;
    return n;
}
bool MakeGpu(std::vector<Worker>& workers) {
    D3D_FEATURE_LEVEL level{};
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&gpu.device,&level,&gpu.context)))return false;
    static const char code[]=
        "cbuffer C:register(b0){struct{float4 q;float4 t;} pose[16];float colour;float lift;};"
        "float4 V(float3 p:POSITION,uint i:SV_InstanceID):SV_Position{p.y+=lift;float4 q=pose[i].q;"
        "float3 c=cross(q.xyz,p)+q.w*p;p+=2*cross(q.xyz,c);p+=pose[i].t.xyz;return float4(p.x/40,(p.y*0.8-p.z*0.6-4)/30,0.5-(p.z*0.8+p.y*0.6)/400,1);}"
        "float4 P():SV_Target{return float4(colour,0,0,1);}";
    ComPtr<ID3DBlob> v,p,e;
    if(FAILED(D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"V","vs_5_0",0,0,&v,&e)) || FAILED(D3DCompile(code,sizeof(code)-1,nullptr,nullptr,nullptr,"P","ps_5_0",0,0,&p,&e))) {
        std::printf("%s\n",e ? static_cast<const char*>(e->GetBufferPointer()) : "?");return false;
    }
    const D3D11_INPUT_ELEMENT_DESC l{"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0};
    CHECK(SUCCEEDED(gpu.device->CreateVertexShader(v->GetBufferPointer(),v->GetBufferSize(),nullptr,&gpu.vs)));
    CHECK(SUCCEEDED(gpu.device->CreatePixelShader(p->GetBufferPointer(),p->GetBufferSize(),nullptr,&gpu.ps)));
    CHECK(SUCCEEDED(gpu.device->CreateInputLayout(&l,1,v->GetBufferPointer(),v->GetBufferSize(),&gpu.layout)));
    D3D11_RASTERIZER_DESC r{};r.FillMode=D3D11_FILL_SOLID;r.CullMode=D3D11_CULL_NONE;r.DepthClipEnable=TRUE;
    CHECK(SUCCEEDED(gpu.device->CreateRasterizerState(&r,&gpu.raster)));
    D3D11_DEPTH_STENCIL_DESC d{};d.DepthEnable=TRUE;d.DepthWriteMask=D3D11_DEPTH_WRITE_MASK_ALL;d.DepthFunc=D3D11_COMPARISON_LESS;
    CHECK(SUCCEEDED(gpu.device->CreateDepthStencilState(&d,&gpu.depth)));
    for(Worker& w:workers) {
        CHECK(SUCCEEDED(gpu.device->CreateDeferredContext(0,&w.native)));
        w.poses=Buffer(nullptr,sizeof(Constants),D3D11_BIND_CONSTANT_BUFFER);
        D3D11_TEXTURE2D_DESC t{kSide,kSide,1,1,DXGI_FORMAT_R8G8B8A8_UNORM,{1,0},D3D11_USAGE_DEFAULT,D3D11_BIND_RENDER_TARGET,0,0};
        CHECK(SUCCEEDED(gpu.device->CreateTexture2D(&t,nullptr,&w.target)));
        CHECK(SUCCEEDED(gpu.device->CreateRenderTargetView(w.target.Get(),nullptr,&w.rtv)));
        t.Usage=D3D11_USAGE_STAGING;t.BindFlags=0;t.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        CHECK(SUCCEEDED(gpu.device->CreateTexture2D(&t,nullptr,&w.copy)));
        t.Usage=D3D11_USAGE_DEFAULT;t.CPUAccessFlags=0;t.BindFlags=D3D11_BIND_DEPTH_STENCIL;t.Format=DXGI_FORMAT_D32_FLOAT;
        CHECK(SUCCEEDED(gpu.device->CreateTexture2D(&t,nullptr,&w.depth)));
        CHECK(SUCCEEDED(gpu.device->CreateDepthStencilView(w.depth.Get(),nullptr,&w.dsv)));
    }
    return true;
}
void Hook() {
    unitTable[0]=nullptr;
    hooks=InstallForTest({&StockDraw,&StockMeshDraw,&StockPose,&Prepare,&Pass,&Flush,&StockPlace,&StockSeam});
    unitTable[1]=reinterpret_cast<void*>(hooks.pose);
}
// A frame of the game is long to the card; one here is over in a microsecond. So the card is waited for, not counted on: what it was
// given is done by the next one.
void CardDone() {
    D3D11_QUERY_DESC d{D3D11_QUERY_EVENT,0};
    ComPtr<ID3D11Query> q;
    CHECK(SUCCEEDED(gpu.device->CreateQuery(&d,&q)));
    if(!q)return;
    gpu.context->End(q.Get());
    while(gpu.context->GetData(q.Get(),nullptr,0,0)==S_FALSE)SwitchToThread();
}
// The building's cells and its surface, as the runtime follows them.
struct Followed {
    Grid grid;std::shared_ptr<const Shell> shell;std::shared_ptr<const std::vector<StockMesh>> meshes;SurfaceMemory memory;VertexLayout inside{};
    std::shared_ptr<Surface> surface=std::make_shared<Surface>();
    void Queue(const std::vector<ChunkId>& faces) {
        auto p=std::make_shared<SurfacePlan>();
        PlanSurface(grid,shell.get(),faces,&memory,p.get());
        QueueBuild({surface,{std::make_shared<const Grid>(grid),shell,meshes,inside,p}});
    }
    bool Built() {
        for(int i=0;i<400 && surface->BuiltVersion()!=grid.version;++i){RunBuilds(gpu.context.Get(),2);CardDone();hooks.seam(nullptr);}
        surface->Flip();
        return surface->ShownVersion()==grid.version;
    }
};
std::shared_ptr<const std::vector<StockMesh>> ReadBack(Preload& p,int* frames=nullptr,const std::shared_ptr<const StockParts>& parts={}) {
    std::shared_ptr<const std::vector<StockMesh>> m;
    const void* const render=p.Render();
    Readback r=StockModelOf(render,p.at,parts,&m);
    int i=0;
    for(;r==Readback::waiting && i<50;++i){CHECK(!m);RunBuilds(gpu.context.Get(),2);CardDone();hooks.seam(nullptr);r=StockModelOf(render,p.at,parts,&m);}
    if(frames)*frames=i;
    CHECK(r==Readback::ready && m);
    return m;
}
std::shared_ptr<const DrawTable> Table(City& c,std::vector<DrawBody> bodies) {
    return std::make_shared<const DrawTable>(DrawTable{{7,c.places[0]->Render(),std::move(bodies),c.places[0]->at}});
}
DrawBody Body(BodyId id,std::shared_ptr<const SurfaceDraws> d,const Place& at={}) {
    DrawBody b;b.building=7;b.body=id;b.draws=std::move(d);
    std::memcpy(b.rotation,at.q,16);std::memcpy(b.offset,at.t,12);
    return b;
}

void TestDraw() {
    MakeImage();
    CHECK(RegisterInstanceDraw(&WrappedMesh,&FlushOrdinary));
    std::vector<Worker> w(kWorkers);
    if(!MakeGpu(w)){CHECK(!"a device");return;}
    Hook();
    City city;
    city.Lists();
    Frame(w,city);
    const auto stock=w[0].picture;
    const auto ordinary=visitedStock.load();
    CHECK(ordinary && ordinary==unsigned(drawnCalls.load()) && drainedStock.load()==0);
    std::printf("the stock: %d of wall, %d of roof\n",Coloured(stock,64),Coloured(stock,128));
    CHECK(Coloured(stock,64)>1500 && Coloured(stock,128)>500);
    for(const auto& x:w)CHECK(!Different(x.picture,stock));

    // No fracture material: said once, and nothing is taken over.
    VertexLayout inside;
    CHECK(!FractureLayout(&inside) && !FractureLayout(&inside) && Logged("VOXEL FRACTURE"));
    CHECK(std::count_if(logged.begin(),logged.end(),[](const std::string& s) { return s.find("no building breaks into cells")!=std::string::npos; })==1);
    // The game's other model class too; neither, or a word that is not to be read, is refused with what was met.
    ResetRender();
    fracture={city.fractured->b.b,city.control.b};
    logged.clear();
    Put(city.fractured->b.b,0,crew::image+0x1790000);
    CHECK(!FractureLayout(&inside) && Logged("it is no model") && Logged("first_rva=0x1790000") && Logged("passes=0x3f"));
    ResetRender();
    Put(city.fractured->b.b,0,crew::image+0x17903C8);
    CHECK(FractureLayout(&inside) && inside.stride==64);
    ResetRender();
    Put(city.fractured->b.b,0,crew::image+0x1790498);
    CHECK(FractureLayout(&inside) && inside.stride==64 && inside.position==24);

    // The model comes back as it is, with each part's way to the building.
    int frames=0;
    Followed f;
    f.meshes=ReadBack(*city.places[0],&frames);
    if(!f.meshes)return;
    CHECK(frames>=1 && f.meshes->size()==2);
    for(std::size_t k=0;k<2;++k) {
        const StockMesh &m=(*f.meshes)[k],&want=city.building.meshes[k];
        CHECK(m.mesh==k && m.indices==want.indices && m.vertices.size()==want.vertices.size());
        for(std::size_t v=0;v+64<=m.vertices.size();v+=64) {
            float a[3],b[3];std::memcpy(a,&m.vertices[v+24],12);std::memcpy(b,&want.vertices[v+24],12);
            for(std::size_t i=0;i<3;++i)CHECK(Close(a[0]*m.toBuilding[i]+a[1]*m.toBuilding[3+i]+a[2]*m.toBuilding[6+i]+m.toBuilding[9+i],b[i],2e-3f));
        }
    }
    std::shared_ptr<const std::vector<StockMesh>> second;    // the same model placed elsewhere costs nothing
    CHECK(StockModelOf(city.places[1]->Render(),city.places[1]->at,nullptr,&second)==Readback::ready && second==f.meshes);

    {   // Another thread adds to the lists (0x1729D0 has them for a whole placement): nobody stands for it, and nothing is refused.
        std::atomic<int> has{0};
        std::thread other([&] { EnterCriticalSection(city.lock);has=1;while(has!=2)std::this_thread::yield();LeaveCriticalSection(city.lock); });
        while(has!=1)std::this_thread::yield();
        std::atomic<bool> through{false};
        std::thread late([&] { for(int i=0;i<200 && !through;++i)std::this_thread::sleep_for(std::chrono::milliseconds(10));has=2; });   // that a wait shows as a failure, not as a test that hangs
        std::shared_ptr<const std::vector<StockMesh>> none;
        CHECK(StockModelOf(city.places[1]->Render(),city.places[1]->at,nullptr,&none)==Readback::waiting && !none && has==1);
        CHECK(PublishDraws(Table(city,{Body(kStanding,nullptr)})) && has==1);      // looked at before: the lists are not needed
        CHECK(Logged("VOXEL MODEL put off") && !Logged("VOXEL BUILDING refused"));
        through=true;late.join();other.join();
        CHECK(StockModelOf(city.places[1]->Render(),city.places[1]->at,nullptr,&none)==Readback::ready && none==f.meshes);
    }

    // A surface of the whole building: the same picture as the stock's, drawn by us.
    f.grid=city.building.grid;f.inside=inside;
    auto shell=std::make_shared<Shell>();
    CHECK(CutShell(f.grid,*f.meshes,shell.get()));
    f.shell=shell;
    // Before anything is built the stock stands: no frame without it.
    PublishDraws(Table(city,{Body(kStanding,nullptr)}));
    hooks.seam(nullptr);
    Frame(w,city);
    CHECK(!Different(w[0].picture,stock) && !LastFrame().hidden);
    // The immediate context's state is the caller's again after a build.
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
    ID3D11Buffer* const some=city.models[0]->meshes[0]->vb.buffer.Get();const UINT stride=64,none=0;
    gpu.context->IASetVertexBuffers(0,1,&some,&stride,&none);
    const auto constant=Buffer(nullptr,16,D3D11_BIND_CONSTANT_BUFFER);
    gpu.context->CSSetConstantBuffers(0,1,constant.GetAddressOf());
    f.Queue({});
    CHECK(f.Built());
    {
        D3D11_PRIMITIVE_TOPOLOGY t;ComPtr<ID3D11Buffer> v;UINT s,o;
        gpu.context->IAGetPrimitiveTopology(&t);gpu.context->IAGetVertexBuffers(0,1,&v,&s,&o);
        ComPtr<ID3D11Buffer> cb;gpu.context->CSGetConstantBuffers(0,1,&cb);
        CHECK(cb==constant);
        CHECK(t==D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP && v.Get()==some && s==64);
        gpu.context->ClearState();
    }
    const auto whole=f.surface->Shown();
    PublishDraws(Table(city,{Body(kStanding,whole)}));
    hooks.seam(nullptr);
    const auto beforeDamage=visitedStock.load();
    CHECK(!drainedStock.load());
    Frame(w,city);
    Counts c=LastFrame();
    // Unchanged parts still pass through the observer, but a group with
    // a hidden pose and any reconstructed geometry bypass the observer.
    CHECK(visitedStock.load()-beforeDamage<ordinary);
    CHECK(drainedStock.load()>=unsigned(kWorkers) && drainedStock.load()<=c.hidden);
    for(const auto& x:w)CHECK(Different(x.picture,stock)<=12);       // an edge's pixel may round the other way
    CHECK(c.hidden==2*kWorkers && c.redrawn==c.hidden && c.ranges>0 && c.Good() && RenderReady());
    CHECK(!wrongBindings);
    // The far model chosen: what is drawn of a damaged one is the near one's, cut the same.
    city.Lists(true);Frame(w,city);
    CHECK(Different(w[0].picture,stock)<=12 && LastFrame().Good());
    city.Lists();

    // The room's origin moves (items, turns and matrix): the same table draws it where the stock now would.
    city.Place_(0,Yaw(40,-14,8,0));
    PublishDraws(nullptr);hooks.seam(nullptr);
    Frame(w,city);const auto higher=w[0].picture;
    CHECK(Different(higher,stock)>500);
    PublishDraws(Table(city,{Body(kStanding,whole)}));hooks.seam(nullptr);
    Frame(w,city);CHECK(Different(w[0].picture,higher)<=12);
    city.Place_(0,Yaw(40,-14,2,0));
    Frame(w,city);CHECK(Different(w[0].picture,stock)<=12);

    // Its items are made anew elsewhere while another thread has the lists: a table given then has it drawn by us all the same, in every
    // frame till the lists can be asked, and is wanted again.
    {
        const auto were=city.places[0]->items;
        std::vector<std::array<Byte,0x50>> moved(were);
        std::swap(city.places[0]->items,moved);              // the old ones stay where they were
        city.Place_(0,Yaw(40,-14,2,0));city.Lists();
        std::atomic<int> has{0};
        std::thread other([&] { EnterCriticalSection(city.lock);has=1;while(has!=2)std::this_thread::yield();LeaveCriticalSection(city.lock); });
        while(has!=1)std::this_thread::yield();
        for(int i=0;i<70;++i)CHECK(!PublishDraws(Table(city,{Body(kStanding,whole)})));
        hooks.seam(nullptr);Frame(w,city);
        CHECK(LastFrame().hidden==2*kWorkers && LastFrame().Good() && Different(w[0].picture,stock)<=12);
        CHECK(Logged("VOXEL MODEL held"));
        has=2;other.join();
        CHECK(PublishDraws(Table(city,{Body(kStanding,whole)})));hooks.seam(nullptr);Frame(w,city);
        CHECK(LastFrame().hidden==2*kWorkers && LastFrame().Good());
    }

    // A hole through it: the inside is drawn with the fracture's model, and through the hole.
    std::vector<ChunkId> faces;
    const Int3 chunks=f.grid.Chunks();
    for(int y=4;y<12;++y)for(int z=0;z<f.grid.size.z;++z)for(int x=6;x<18;++x) {
        Cell& cell=f.grid.cells[f.grid.Index(x,y,z)];
        if(!IsSolid(cell))continue;
        cell=Emptied(cell);f.grid.health[f.grid.Index(x,y,z)]=0;
    }
    ++f.grid.version;
    for(ChunkId i=0;i<static_cast<ChunkId>(chunks.x*chunks.y*chunks.z);++i)faces.push_back(i);
    f.Queue(faces);
    // While it is built the version before stands, on every worker, whatever is published during the frame.
    CHECK(f.Built());
    const auto holed=f.surface->Shown();
    CHECK(holed!=whole && holed->Version()>whole->Version());
    Frame(w,city,[&] { PublishDraws(Table(city,{Body(kStanding,holed)})); });
    for(const auto& x:w)CHECK(Different(x.picture,stock)<=12);       // the frame under way keeps its table
    Frame(w,city);
    for(const auto& x:w){CHECK(!Different(x.picture,w[0].picture));CHECK(Coloured(x.picture,255)>100);}
    std::printf("the hole: %d differ, %d of the inside\n",Different(w[0].picture,stock),Coloured(w[0].picture,255));
    CHECK(Different(w[0].picture,stock)>150 && LastFrame().Good() && LastFrame().hidden==2*kWorkers);
    // The inside is where the building is: it fills the hole and shows nowhere beside it.
    int outline=0;for(std::size_t i=0;i<stock.size();++i)outline+=((stock[i]&255)==0)!=((w[0].picture[i]&255)==0);
    CHECK(outline<=12);
    // The other building is not touched.
    int other=0;for(int y=0;y<kSide;++y)for(int x=kSide/2+20;x<kSide;++x)other+=w[0].picture[static_cast<std::size_t>(y*kSide+x)]!=stock[static_cast<std::size_t>(y*kSide+x)];
    CHECK(!other);

    // A second body with its own pose; one with nothing to draw yet is left out and counted; nothing left at all is nothing.
    const Place tilted{{std::sin(0.3f),0,0,std::cos(0.3f)},{6,9,-3}};         // turned about an axis no part shares
    PublishDraws(Table(city,{Body(kStanding,std::make_shared<Draws>(9,std::vector<DrawRange>{})),Body(1,whole,tilted),Body(2,nullptr)}));hooks.seam(nullptr);
    Frame(w,city);const auto fell=w[0].picture;
    CHECK(LastFrame().Good());
    city.Place_(0,Compose(Yaw(40,-14,2,0),tilted));PublishDraws(nullptr);hooks.seam(nullptr);Frame(w,city);
    CHECK(Different(w[0].picture,fell)<=12);
    city.Place_(0,Yaw(40,-14,2,0));
    PublishDraws(Table(city,{Body(kStanding,std::make_shared<Draws>(10,std::vector<DrawRange>{}))}));hooks.seam(nullptr);Frame(w,city);
    CHECK(!Coloured(w[0].picture,64,0,kSide/2-20) && Coloured(w[0].picture,64,kSide/2)>500);
    CHECK(!wrongBindings);

    // The culling box: grown through the game's own call, on the render object umbra has.
    const float low[3]={-40,-3,-5},high[3]={0,5,5};
    GrowCull(city.places[0]->Render(),low,high);
    CHECK(placed==1 && placedRows[12]-placedRows[0]<=-40);
    GrowCull(city.places[0]->Render(),low,high);CHECK(placed==1);

    // Taken away: out of the table, and the mission's end lets go of everything.
    const long uses=At<int>(city.control.b,8);
    ResetRender();
    CHECK(At<int>(city.control.b,8)==uses-1);
    Frame(w,city);CHECK(!Different(w[0].picture,stock) && !LastFrame().hidden);
    CHECK(Logged("VOXEL DRAW frame=") && Logged("VOXEL BUILD"));
    CHECK(!wrongBindings);
    // A building of parts: one that is not the grid's stays the stock's to draw, and is no part of the model that is cut.
    {
        ResetRender();
        Byte* const preload=city.places[0]->b.b;
        struct { std::int32_t head[4],list[2];Byte desc[2][0x40]; } entry{};
        Block<2*0x120> records;
        entry.head[1]=16;entry.head[2]=2;
        for(int i=0;i<2;++i) {
            entry.list[i]=static_cast<std::int32_t>(entry.desc[i]-reinterpret_cast<Byte*>(&entry.list[i]));
            entry.desc[i][0]=2;entry.desc[i][1]=1;
            Put<const Byte*>(records.b+i*0x120,0x110,entry.desc[i]);Put<std::int32_t>(records.b+i*0x120,0x118,i);
        }
        Put<const void*>(preload,0x18,&entry);Put<const Byte*>(preload,0x310,records.b);Put<std::uint64_t>(preload,0x320,2);
        const auto parts=std::make_shared<StockParts>();
        parts->own={1};parts->rest.push_back({});
        const auto one=ReadBack(*city.places[0],nullptr,parts);
        CHECK(one && one->size()==1 && (*one)[0].indices==city.building.meshes[1].indices);
        {   // Its items made anew while the lists cannot be had: ours is found among them again, the stock's is not counted as one of ours.
            VertexLayout with;CHECK(FractureLayout(&with));
            const auto* const m=city.fractured->meshes[0].get();
            const std::uint32_t index[3]={0,1,2};const auto ib=Buffer(index,12,D3D11_BIND_INDEX_BUFFER);
            const auto d=std::make_shared<Draws>(3,std::vector<DrawRange>{{0,0,3,0,64,m->vb.buffer.Get(),ib.Get()}});
            const auto table=[&] { return std::make_shared<const DrawTable>(DrawTable{{7,city.places[0]->Render(),{Body(kStanding,d)},city.places[0]->at,parts}}); };
            CHECK(PublishDraws(table()));hooks.seam(nullptr);Frame(w,city);
            CHECK(LastFrame().hidden==kWorkers && LastFrame().Good());
            std::vector<std::array<Byte,0x50>> moved(city.places[0]->items);
            std::swap(city.places[0]->items,moved);
            city.Place_(0,Yaw(40,-14,2,0));city.Lists();
            std::atomic<int> has{0};
            std::thread holder([&] { EnterCriticalSection(city.lock);has=1;while(has!=2)std::this_thread::yield();LeaveCriticalSection(city.lock); });
            while(has!=1)std::this_thread::yield();
            CHECK(!PublishDraws(table()));hooks.seam(nullptr);Frame(w,city);
            CHECK(LastFrame().hidden==kWorkers && LastFrame().Good());
            has=2;holder.join();
            CHECK(PublishDraws(table()));hooks.seam(nullptr);Frame(w,city);
            CHECK(LastFrame().hidden==kWorkers && LastFrame().Good());
        }
        ResetRender();
        entry.head[2]=1;                                 // another building's entry: refused, whole
        std::shared_ptr<const std::vector<StockMesh>> no;
        CHECK(StockModelOf(city.places[0]->Render(),city.places[0]->at,parts,&no)==Readback::refused && !no && Logged("which of its parts are the grid's cannot be told"));
    }
}
void TestFault() {
    MakeImage();
    std::vector<Worker> w(kWorkers);
    if(!MakeGpu(w)){CHECK(!"a device");return;}
    Hook();
    City city;
    city.Lists();
    Frame(w,city);const auto stock=w[0].picture;
    fracture={city.fractured->b.b,city.control.b};
    VertexLayout inside;CHECK(FractureLayout(&inside));
    CHECK(ReadBack(*city.places[0]));
    // Drawn with a range of the fracture's, whose pass faults: that frame ends, the stock stands from the next on.
    const auto* const m=city.fractured->meshes[0].get();
    const std::uint32_t index[3]={0,1,2};const auto ib=Buffer(index,12,D3D11_BIND_INDEX_BUFFER);
    const auto d=std::make_shared<Draws>(3,std::vector<DrawRange>{{0,0,3,0,64,m->vb.buffer.Get(),ib.Get()},{kInsideMesh,0,3,0,64,m->vb.buffer.Get(),ib.Get()}});
    PublishDraws(Table(city,{Body(kStanding,d)}));hooks.seam(nullptr);
    Frame(w,city);CHECK(LastFrame().Good() && LastFrame().hidden==2*kWorkers && !wrongBindings);
    // What was bound when it faulted is not held for good.
    const auto held=[&] {
        ULONG n=0;
        for(Holder* const h:holders)for(const auto& mesh:h->meshes)for(ID3D11Buffer* const b:{mesh->vb.buffer.Get(),mesh->ib.buffer.Get()}){b->AddRef();n+=b->Release();}
        return n;
    };
    const ULONG before=held();
    faultNested=true;
    Frame(w,city);
    CHECK(held()==before);
    CHECK(LastFrame().faults && !LastFrame().Good() && !RenderReady() && Logged("VOXEL DRAW fault"));
    Frame(w,city);
    CHECK(!Different(w[0].picture,stock) && !LastFrame().hidden);
    faultNested=false;
    ResetRender();CHECK(RenderReady());
    // One that is said to stand where it is not (the origin has moved, and only one of the two with it), and one whose far model is drawn where the near one is not, stay the stock's.
    Pose elsewhere=city.places[0]->at;elsewhere.position[0]+=512;
    std::shared_ptr<const std::vector<StockMesh>> none;
    CHECK(StockModelOf(city.places[0]->Render(),elsewhere,nullptr,&none)==Readback::refused && !none && Logged("VOXEL BUILDING refused") && Logged("nowhere near where it stands"));
    CHECK(Logged("VOXEL BUILDING met: stands=498.000,2.000,0.000") && Logged("count=2 first="));
    CHECK(StockModelOf(city.places[0]->Render(),city.places[0]->at,nullptr,&none)!=Readback::refused);
    Put<std::uint32_t>(city.models[2]->b.b,0x1E0,0x7F);
    CHECK(StockModelOf(city.places[0]->Render(),city.places[0]->at,nullptr,&none)==Readback::refused);
}
void TestLogic() { TestPoses();TestMeshes();TestLatch();TestLine();TestBox(); }
}  // namespace

int main(int argc,char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    const std::string part=argc>1 ? argv[1] : "";
    int ran=0;
    // One part a process: the module's state is a process's.
    const std::pair<const char*,void(*)()> parts[]={{"logic",TestLogic},{"install",TestInstall},{"draw",TestDraw},{"fault",TestFault}};
    for(const auto& p:parts)if(part==p.first){++ran;p.second();}
    if(!ran){std::printf("voxel_render: one of logic install draw fault\n");return 2;}
    std::printf("voxel_render: %d parts, %d failed\n",ran,failures.load());
    return failures ? 1 : 0;
}
