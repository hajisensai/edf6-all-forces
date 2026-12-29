// Voxel buildings: the surface's buffers (voxel_surface.h, the D3D11 half). Who may call what, and when: the header.
#include "render_transfer11.h"
#include "voxel_surface.h"
#include "render_coverage.h"
#include "voxel_shaders.h"
#include "voxel_shaders_code.inc"
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <mutex>
#include <utility>

namespace crew::voxel {
namespace {
using Microsoft::WRL::ComPtr;

// The HLSL's LayoutCb and Mesh.
struct LayoutConstants {
    std::int32_t at[9][4];
    std::uint32_t stride,groupFirst,skinMask,mesh;
    std::int32_t corners[3];std::uint32_t unused;
};
static_assert(sizeof(LayoutConstants)==9*16+32,"the HLSL cbuffer");
struct MeshConstants { float rows[4][3];float back[3][3];std::uint32_t half,unused[2]; };
static_assert(sizeof(MeshConstants)==96,"the HLSL's structured stride");

constexpr std::uint32_t kVertices=4,kIndices=6;      // a quad, or a shell piece
constexpr std::uint32_t kIndexed=64*1024;            // quads the index buffer all surfaces share has: more take a second range
// A page holds many chunks' vertices. Small enough that making or copying one is no spike, large enough that a building is a
// few draws; the last of a part's is a small one if that will do.
constexpr std::uint32_t kPageBytes=1024*1024,kSmallPageBytes=256*1024;
constexpr std::size_t kSparePages=16;                // of each size, kept for the next surface that wants one

// A dynamic buffer that grows: one batch's cells, records, chunks, groups.
struct Upload {
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> view;
    std::size_t capacity=0;
};
struct Shaders {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11ComputeShader> inside,shell;
    ComPtr<ID3D11Buffer> layoutCb;
    ComPtr<ID3D11Buffer> quads;                      // the index buffer: kIndexed quads in order
    Upload fields,records[2],chunks,groups;          // records: InsideFace, ShellPiece
    double msPerQuad=0.0005;                         // of the GPU's time; learned
};
std::mutex g_deviceLock;                             // InitDevice against itself; the rest is the render thread's
Shaders g_shaders;
const char* g_failure=nullptr;

// ---- What was given up ----
struct Memory { ComPtr<ID3D11Buffer> buffer;ComPtr<ID3D11UnorderedAccessView> view;std::uint32_t bytes=0; };
struct Given { Memory what;ID3D11Device* device=nullptr;std::uint64_t frame=0; };
std::mutex g_givenLock;
std::vector<Given> g_given;
std::vector<Memory> g_spare;                         // pages nobody draws any more, of g_spareDevice
ID3D11Device* g_spareDevice=nullptr;
std::uint64_t g_frame=0;
std::atomic<std::uint32_t> g_stray{0};                // mm: Surface::TakeStray
void Strays(float off) noexcept {
    const auto mm=static_cast<std::uint32_t>((std::min)(off,1e6f)*1000);
    if(off>kStrayMost)for(std::uint32_t was=g_stray.load();was<mm && !g_stray.compare_exchange_weak(was,mm);){}
}
void GiveUp(Memory&& what,ID3D11Device* device) noexcept {
    if(!what.buffer)return;
    try {
        const std::lock_guard<std::mutex> lock(g_givenLock);
        g_given.push_back({what,device,g_frame});
    } catch(...) { what.view.Detach();what.buffer.Detach(); }     // no memory to remember it: kept for good rather than taken from a draw
}
// A buffer of the surface's: written by the job that made it and never again. Whoever draws it or builds on it shares it; the
// last to let go gives it up.
struct Page {
    Memory memory;
    ID3D11Device* device=nullptr;
    std::uint32_t room=0;                            // quads
    Page()=default;
    ~Page() { GiveUp(std::move(memory),device); }
    Page(const Page&)=delete;
    Page& operator=(const Page&)=delete;
};
using PageRef=std::shared_ptr<Page>;

// A shown version: its ranges and the buffers they name.
class Held final : public SurfaceDraws {
public:
    std::vector<PageRef> pages;
    void Add(const DrawRange& r) { ranges_.push_back(r); }
    void Name(std::uint32_t version) noexcept { version_=version; }
};

bool Fill(ID3D11DeviceContext* c,ID3D11Buffer* b,const void* bytes,std::size_t size) noexcept {
    D3D11_MAPPED_SUBRESOURCE m{};
    if(FAILED(c->Map(b,0,D3D11_MAP_WRITE_DISCARD,0,&m)))return false;
    std::memcpy(m.pData,bytes,size);
    c->Unmap(b,0);
    return true;
}
bool Put(ID3D11Device* d,ID3D11DeviceContext* c,Upload& u,UINT stride,const void* bytes,std::size_t count) noexcept {
    if(count==0)return true;
    if(u.capacity<count || !u.buffer) {
        const std::size_t capacity=count+count/2+64;
        if(capacity*stride>0x7FFFFFFFu)return false;
        ComPtr<ID3D11Buffer> buffer;ComPtr<ID3D11ShaderResourceView> view;
        D3D11_BUFFER_DESC b{};b.ByteWidth=static_cast<UINT>(capacity*stride);b.Usage=D3D11_USAGE_DYNAMIC;b.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        b.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;b.StructureByteStride=stride;
        if(FAILED(d->CreateBuffer(&b,nullptr,&buffer)) || FAILED(d->CreateShaderResourceView(buffer.Get(),nullptr,&view)))return false;
        u.buffer=std::move(buffer);u.view=std::move(view);u.capacity=capacity;
    }
    return Fill(c,u.buffer.Get(),bytes,count*stride);
}
bool Structured(ID3D11Device* d,UINT stride,const void* bytes,std::size_t count,ComPtr<ID3D11Buffer>& buffer,ComPtr<ID3D11ShaderResourceView>& view) noexcept {
    D3D11_BUFFER_DESC b{};b.ByteWidth=static_cast<UINT>(count*stride);b.Usage=D3D11_USAGE_IMMUTABLE;b.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    b.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;b.StructureByteStride=stride;
    D3D11_SUBRESOURCE_DATA init{};init.pSysMem=bytes;
    return SUCCEEDED(d->CreateBuffer(&b,&init,&buffer)) && SUCCEEDED(d->CreateShaderResourceView(buffer.Get(),nullptr,&view));
}
bool Raw(ID3D11Device* d,std::size_t bytes,UINT bind,const void* data,ComPtr<ID3D11Buffer>& out) noexcept {
    if(bytes==0 || bytes>0x7FFFFFFFu)return false;
    D3D11_BUFFER_DESC b{};b.ByteWidth=static_cast<UINT>(bytes);b.Usage=D3D11_USAGE_DEFAULT;b.BindFlags=bind;
    b.MiscFlags=(bind&(D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE)) ? UINT(D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS) : 0u;
    D3D11_SUBRESOURCE_DATA init{};init.pSysMem=data;
    return SUCCEEDED(d->CreateBuffer(&b,data ? &init : nullptr,&out));
}

void Elements(const VertexLayout& l,LayoutConstants* k) noexcept {
    const std::pair<std::int32_t,std::uint8_t> e[9]={{l.position,l.positionFormat},{l.normal,l.normalFormat},{l.tangent,l.tangentFormat},
        {l.binormal,l.binormalFormat},{l.uv,l.uvFormat},{l.uv1,l.uv1Format},{l.uv2,l.uv2Format},{l.colour,l.colourFormat},{l.weight,l.weightFormat}};
    for(int i=0;i<9;++i){k->at[i][0]=e[i].first;k->at[i][1]=e[i].second;}
    k->stride=static_cast<std::uint32_t>(l.stride);
}
bool Transforms(const StockMesh& mesh,MeshConstants* k) noexcept {
    const float (&m)[12]=mesh.toBuilding;
    for(int r=0;r<4;++r)for(int c=0;c<3;++c)k->rows[r][c]=m[r*3+c];
    k->half=mesh.layout.positionFormat==7 ? 1u : 0u;
    // The inverse of the turn (row vectors): the building's directions to the object's.
    const float* a=m;const float* b=m+3;const float* c=m+6;
    const double det=double(a[0])*(double(b[1])*c[2]-double(b[2])*c[1])-double(a[1])*(double(b[0])*c[2]-double(b[2])*c[0])+
                     double(a[2])*(double(b[0])*c[1]-double(b[1])*c[0]);
    if(!(det>1e-12 || det<-1e-12))return false;
    const double v[3][3]={{double(b[1])*c[2]-double(b[2])*c[1],double(a[2])*c[1]-double(a[1])*c[2],double(a[1])*b[2]-double(a[2])*b[1]},
                          {double(b[2])*c[0]-double(b[0])*c[2],double(a[0])*c[2]-double(a[2])*c[0],double(a[2])*b[0]-double(a[0])*b[2]},
                          {double(b[0])*c[1]-double(b[1])*c[0],double(a[1])*c[0]-double(a[0])*c[1],double(a[0])*b[1]-double(a[1])*b[0]}};
    for(int r=0;r<3;++r)for(int s=0;s<3;++s)k->back[r][s]=static_cast<float>(v[r][s]/det);
    return true;
}
std::size_t ChunkCount(const Grid& g) noexcept {
    const Int3 c=g.Chunks();
    return static_cast<std::size_t>(c.x)*static_cast<std::size_t>(c.y)*static_cast<std::size_t>(c.z);
}
double Since(std::chrono::steady_clock::time_point t) noexcept { return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count(); }

// A new page's memory: one nobody uses any more, or made.
bool MakePage(ID3D11Device* d,std::uint32_t bytes,Page* page) noexcept {
    page->device=d;
    {
        const std::lock_guard<std::mutex> lock(g_givenLock);
        for(Memory& m:g_spare)if(m.bytes==bytes && g_spareDevice==d) {
            page->memory=std::move(m);
            m=std::move(g_spare.back());
            g_spare.pop_back();
            return true;
        }
    }
    Memory m;m.bytes=bytes;
    if(!Raw(d,bytes,D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_UNORDERED_ACCESS,nullptr,m.buffer))return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC v{};v.Format=DXGI_FORMAT_R32_TYPELESS;v.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
    v.Buffer.NumElements=bytes/4;v.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
    if(FAILED(d->CreateUnorderedAccessView(m.buffer.Get(),&v,&m.view)))return false;
    page->memory=std::move(m);
    return true;
}

// What is drawn with one material and layout: a stock mesh, or the inside.
struct MeshPart {
    std::uint32_t mesh=kInsideMesh;
    VertexLayout layout{};
    LayoutConstants constants{};
    PageRef stock;                                   // the stock's vertices: the pieces' source, the whole triangles' buffer
    ComPtr<ID3D11ShaderResourceView> stockView;
    std::vector<std::uint32_t> triangles;            // Shell::triangles' indexes
    std::vector<std::uint32_t> corners;              // three stock indexes each
};
// A version, whole. The next one shares the pages it changes nothing in and has new ones for the rest.
constexpr std::uint32_t kNowhere=~0u;
struct Place { std::uint32_t page=kNowhere,first=0,used=0; };      // in quads (or pieces)
struct PartSet {
    std::vector<PageRef> pages;
    std::vector<std::uint32_t> filled;               // by page: quads, from its start on without a gap
    std::vector<Place> places;                       // by chunk
    PageRef whole;                                   // the unbroken triangles' indexes
    std::uint32_t wholeCount=0;
};
struct Set {
    std::vector<PartSet> parts;
    std::vector<std::uint8_t> broken;                // by shell triangle
};
struct Lot { ChunkId chunk=0;std::uint32_t plan=0,used=0,first=0,records=0; };   // a chunk's records of one part, in plans[plan]
struct Copy { std::uint32_t page=0,from=0,to=0,quads=0; };                      // out of the last version's page
struct Bin {                                         // a page to be made: what is copied into it, what is computed
    std::uint32_t part=0,page=0,bytes=0;
    std::vector<Copy> copies;
    std::vector<Lot> lots;
};
enum class Phase : std::uint8_t { setup, layout, make, whole, move, fill, finish };
struct Work {
    SurfaceJob job;
    Phase phase=Phase::setup;
    std::size_t part=0,bin=0,lot=0;
    std::vector<std::shared_ptr<const SurfacePlan>> plans;   // this one's and those of jobs that failed before it, oldest first
    std::vector<std::uint32_t> planOf;                       // by chunk: plans' number << 16 | the chunk's number in it; ~0
    std::uint32_t chunks=0;
    std::vector<Bin> bins;
    Set next;
    std::uint32_t steps=0;double longest=0;
};
}  // namespace

struct Surface::State {
    // Any thread, under the lock.
    mutable std::mutex lock;
    std::shared_ptr<Held> shown,latest;              // latest: the newest built, shown or not
    SurfaceStats stats;
    std::uint64_t fixedBytes=0;                      // what every version shares
    bool busy=false;
    std::uint32_t failed=0;                          // the newest version that will never be: refused, or broken off

    // The render thread's.
    std::unique_ptr<Work> work;
    std::vector<std::shared_ptr<const SurfacePlan>> owed;    // the plans of failed jobs, not in `last`
    std::vector<MeshPart> parts;                         // [0] the inside
    bool ready=false;
    Set last;                                        // the newest built
    std::vector<MeshConstants> meshes;               // by StockMesh::mesh
    ComPtr<ID3D11Buffer> skin,transforms;ComPtr<ID3D11ShaderResourceView> skinView,transformsView;
    std::uint32_t skinMask=0;std::size_t chunks=0,triangles=0;
    ComPtr<ID3D11Query> begin,end,disjoint;bool timing=false;std::uint32_t timed=0;
    ComPtr<ID3D11Buffer> stray,strayRead;ComPtr<ID3D11UnorderedAccessView> strayView;    // the shaders' Hold; it only grows
    bool strayAsked=false;
    const ID3D11Device* device=nullptr;              // all of it is this one's: no job on another, its owner makes a new surface

    SurfaceStep Fail() noexcept;
    SurfaceStep Unit(ID3D11DeviceContext* context,double left,std::uint32_t* quads);
    SurfaceStep Setup(ID3D11Device* d);
    SurfaceStep Layout();
    SurfaceStep Make(ID3D11Device* d);
    SurfaceStep Whole(ID3D11Device* d);
    SurfaceStep Move(ID3D11DeviceContext* context,std::uint32_t* quads);
    SurfaceStep Records(ID3D11DeviceContext* context,double left,std::uint32_t* quads);
    SurfaceStep Finish();
};

namespace {
// `many` groups at once, in as few Dispatches as there may be: groups of one do not wait for each other.
bool Dispatch(ID3D11DeviceContext* context,LayoutConstants k,std::size_t many) noexcept {
    for(std::size_t first=0;first<many;first+=65535) {
        k.groupFirst=static_cast<std::uint32_t>(first);
        if(!Fill(context,g_shaders.layoutCb.Get(),&k,sizeof(k)))return false;
        context->Dispatch(static_cast<UINT>((std::min)(many-first,std::size_t{65535})),1,1);
        coverage::Count(coverage::Channel::voxel_surface,coverage::Op::Dispatch,coverage::Path::Extra11);
    }
    return true;
}
using GroupList=std::vector<std::array<std::uint32_t,2>>;
}  // namespace

Surface::Surface() noexcept { try { state_=std::make_unique<State>(); } catch(...) {} }
Surface::~Surface()=default;

float Surface::TakeStray() noexcept { return static_cast<float>(g_stray.exchange(0))/1000; }

const char* Surface::Failure() noexcept { return g_failure; }

bool Surface::InitDevice(ID3D11Device* device) noexcept {
    const std::lock_guard<std::mutex> lock(g_deviceLock);
    if(!device){g_failure="no device";return false;}
    if(g_shaders.device.Get()==device)return g_shaders.shell!=nullptr;
    g_shaders=Shaders{};
    {
        std::vector<Memory> gone;
        const std::lock_guard<std::mutex> given(g_givenLock);
        gone.swap(g_spare);
        g_spareDevice=device;
    }
    g_shaders.device=device;                         // tried on this one, whatever comes of it
    g_failure=nullptr;
    try {
        if(device->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0){g_failure="feature level below 11_0 (no cs_5_0)";return false;}
        ComPtr<ID3D11ComputeShader> made[2];
        const std::pair<const unsigned char*,std::size_t> codes[2]={{kCsInsideCode,sizeof(kCsInsideCode)},{kCsShellCode,sizeof(kCsShellCode)}};
        for(int i=0;i<2;++i)if(FAILED(device->CreateComputeShader(codes[i].first,codes[i].second,nullptr,&made[i]))){g_failure="a compute shader was refused";return false;}
        D3D11_BUFFER_DESC b{};b.Usage=D3D11_USAGE_DYNAMIC;b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;b.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
        b.ByteWidth=sizeof(LayoutConstants);
        if(FAILED(device->CreateBuffer(&b,nullptr,&g_shaders.layoutCb))){g_failure="a constant buffer was refused";return false;}
        std::vector<std::uint32_t> index(std::size_t{kIndexed}*kIndices);
        for(std::uint32_t q=0,at=0;q<kIndexed;++q)for(const std::uint32_t i:{0u,1u,2u,0u,2u,3u})index[at++]=q*kVertices+i;
        if(!Raw(device,index.size()*4,D3D11_BIND_INDEX_BUFFER,index.data(),g_shaders.quads)){g_failure="an index buffer was refused";return false;}
        g_shaders.inside=made[0];g_shaders.shell=made[1];
        return true;
    } catch(...) { g_failure="out of memory";return false; }
}

void Surface::Retire(std::uint64_t frame) noexcept {
    std::vector<Given> gone;                          // released outside the lock
    try {
        const std::lock_guard<std::mutex> lock(g_givenLock);
        if(frame<g_frame)for(Given& g:g_given)g.frame=frame;
        g_frame=frame;
        const auto keep=std::partition(g_given.begin(),g_given.end(),[&](const Given& g) { return frame-g.frame<static_cast<std::uint64_t>(kRetireFrames); });
        gone.assign(std::make_move_iterator(keep),std::make_move_iterator(g_given.end()));
        g_given.erase(keep,g_given.end());
        for(Given& g:gone) {
            const std::uint32_t bytes=g.what.bytes;
            if(!g.what.view || g.device!=g_spareDevice || (bytes!=kPageBytes && bytes!=kSmallPageBytes))continue;
            if(std::count_if(g_spare.begin(),g_spare.end(),[&](const Memory& m) { return m.bytes==bytes; })<static_cast<std::ptrdiff_t>(kSparePages)) {
                g_spare.push_back(g.what);
                g.what=Memory{};
            }
        }
    } catch(...) {}
}

bool Surface::Start(SurfaceJob job) noexcept {
    if(!state_ || !job.plan)return false;
    State& s=*state_;
    const std::uint32_t version=job.plan->version;
    if(Begin(std::move(job)))return true;
    const std::lock_guard<std::mutex> held(s.lock);
    s.failed=version;
    return false;
}
bool Surface::Begin(SurfaceJob&& job) noexcept {
    if(state_->work || !job.shape)return false;
    State& s=*state_;
    if(s.device && s.device!=g_shaders.device.Get())return false;
    s.device=g_shaders.device.Get();
    try {
        const SurfacePlan& plan=*job.plan;
        const std::size_t chunks=ChunkCount(*job.shape),triangles=job.shell ? job.shell->triangles.size() : 0;
        if(s.chunks && (s.chunks!=chunks || s.triangles!=triangles))return false;
        if(plan.fields.size()!=plan.chunks.size()*kFieldWords || plan.chunks.size()>0xffff)return false;
        std::size_t faces=0,pieces=0;
        for(const ChunkDraw& c:plan.chunks) {
            if(c.chunk>=chunks || c.firstFace!=faces || c.firstPiece!=pieces)return false;
            faces+=c.faces;pieces+=c.shellPieces;
        }
        if(faces!=plan.faces.size() || pieces!=plan.pieces.size())return false;
        for(const std::uint32_t t:plan.broken)if(t>=triangles)return false;
        if(job.shell && !s.chunks)Strays(job.shell->stray);
        auto work=std::make_unique<Work>();
        s.owed.push_back(job.plan);                  // until it is built
        work->plans=s.owed;
        work->phase=s.ready ? Phase::layout : Phase::setup;
        s.chunks=chunks;s.triangles=triangles;
        work->job=std::move(job);
        s.work=std::move(work);
        const std::lock_guard<std::mutex> held(s.lock);
        s.busy=true;
        return true;
    } catch(...) { return false; }
}

// The last version is as it was, all of it: a job writes only pages of its own. Its plan stays owed.
SurfaceStep Surface::State::Fail() noexcept {
    const std::uint32_t version=work ? work->job.plan->version : 0;
    work.reset();
    const std::lock_guard<std::mutex> held(lock);
    busy=false;
    failed=version;
    return SurfaceStep::failed;
}

// ---- Once: the parts, what is read of the stock model. One mesh a unit ----
SurfaceStep Surface::State::Setup(ID3D11Device* d) {
    const SurfaceJob& job=work->job;
    if(parts.empty()) {
        if(!Writable(job.inside))return SurfaceStep::failed;
        parts.emplace_back();
        parts[0].layout=job.inside;
    }
    if(job.shell && work->part<(job.meshes ? job.meshes->size() : 0)) {
        const StockMesh& m=(*job.meshes)[work->part++];
        for(const MeshPart& p:parts)if(p.mesh==m.mesh)return SurfaceStep::going;     // a job that failed got this far
        if(m.vertices.empty() || !Writable(m.layout))return SurfaceStep::going;
        // Of every one, not only those the shell has triangles of: a block's corner rounds as the mesh of the wall that is gone did
        // (SkinCorner::second), and with none to round by it went to the building's origin.
        MeshConstants k{};
        if(!Transforms(m,&k))return SurfaceStep::failed;
        if(meshes.size()<=m.mesh)meshes.resize(m.mesh+std::size_t{1});
        meshes[m.mesh]=k;
        MeshPart p;
        p.mesh=m.mesh;p.layout=m.layout;
        const auto& listed=job.shell->triangles;
        for(std::size_t t=static_cast<std::size_t>(std::lower_bound(listed.begin(),listed.end(),m.mesh<<24)-listed.begin());t<listed.size() && listed[t]>>24==m.mesh;++t) {
            const std::size_t at=static_cast<std::size_t>(listed[t]&0xFFFFFFu)*3;
            if(at+3>m.indices.size())return SurfaceStep::failed;
            p.triangles.push_back(static_cast<std::uint32_t>(t));
            p.corners.insert(p.corners.end(),m.indices.begin()+static_cast<std::ptrdiff_t>(at),m.indices.begin()+static_cast<std::ptrdiff_t>(at+3));
        }
        if(p.triangles.empty())return SurfaceStep::going;
        std::vector<unsigned char> bytes=m.vertices;
        bytes.resize((bytes.size()+3)&~std::size_t{3});
        p.stock=std::make_shared<Page>();
        p.stock->device=d;p.stock->memory.bytes=static_cast<std::uint32_t>(bytes.size());
        if(!Raw(d,bytes.size(),D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_SHADER_RESOURCE,bytes.data(),p.stock->memory.buffer))return SurfaceStep::failed;
        D3D11_SHADER_RESOURCE_VIEW_DESC v{};v.Format=DXGI_FORMAT_R32_TYPELESS;v.ViewDimension=D3D11_SRV_DIMENSION_BUFFEREX;
        v.BufferEx.NumElements=static_cast<UINT>(bytes.size()/4);v.BufferEx.Flags=D3D11_BUFFEREX_SRV_FLAG_RAW;
        if(FAILED(d->CreateShaderResourceView(p.stock->memory.buffer.Get(),&v,&p.stockView)))return SurfaceStep::failed;
        parts.push_back(std::move(p));
        return SurfaceStep::going;
    }
    if(job.shell && !job.meshes)return SurfaceStep::failed;
    if(meshes.empty())meshes.resize(1);
    if(!Structured(d,sizeof(MeshConstants),meshes.data(),meshes.size(),transforms,transformsView))return SurfaceStep::failed;
    if(job.shell && !job.shell->skin.empty()) {
        if(!Structured(d,sizeof(SkinCorner),job.shell->skin.data(),job.shell->skin.size(),skin,skinView))return SurfaceStep::failed;
        skinMask=static_cast<std::uint32_t>(job.shell->skin.size()-1);
    }
    for(MeshPart& p:parts) {
        Elements(p.layout,&p.constants);
        p.constants.corners[0]=job.shape->size.x+1;p.constants.corners[1]=job.shape->size.y+1;p.constants.corners[2]=job.shape->size.z+1;
        p.constants.skinMask=skinMask;p.constants.mesh=p.mesh==kInsideMesh ? 0 : p.mesh;
    }
    last.parts.assign(parts.size(),PartSet{});
    for(PartSet& p:last.parts)p.places.assign(chunks,Place{});
    last.broken.assign(triangles,0);
    {
        std::uint64_t bytes=job.shell ? job.shell->skin.size()*sizeof(SkinCorner) : 0;
        for(const MeshPart& p:parts)bytes+=p.stock ? p.stock->memory.bytes : 0;
        const std::lock_guard<std::mutex> held(lock);
        fixedBytes=bytes;
    }
    // The software capture never creates or submits timing queries,
    // including after an earlier one-shot recording has stopped.
    if(!coverage::Requested()) {
        D3D11_QUERY_DESC q{};q.Query=D3D11_QUERY_TIMESTAMP;
        if(FAILED(d->CreateQuery(&q,&begin)) || FAILED(d->CreateQuery(&q,&end)))begin.Reset();
        q.Query=D3D11_QUERY_TIMESTAMP_DISJOINT;
        if(FAILED(d->CreateQuery(&q,&disjoint)))begin.Reset();
    }
    {
        const std::uint32_t none=0;
        if(!Raw(d,4,D3D11_BIND_UNORDERED_ACCESS,&none,stray))return SurfaceStep::failed;
        D3D11_UNORDERED_ACCESS_VIEW_DESC v{};v.Format=DXGI_FORMAT_R32_TYPELESS;v.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
        v.Buffer.NumElements=1;v.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
        D3D11_BUFFER_DESC b{};b.ByteWidth=4;b.Usage=D3D11_USAGE_STAGING;b.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        if(FAILED(d->CreateUnorderedAccessView(stray.Get(),&v,&strayView)) || FAILED(d->CreateBuffer(&b,nullptr,&strayRead)))return SurfaceStep::failed;
    }
    ready=true;
    work->part=0;work->phase=Phase::layout;
    return SurfaceStep::going;
}

// ---- Where everything goes ----
// A page anything changes in is packed anew with what else is in it, and with it every page that has come to be less than
// half full: so pages have no gaps, and a building shot to pieces has at most about twice as many as it needs.
SurfaceStep Surface::State::Layout() {
    Work& w=*work;
    w.planOf.assign(chunks,~0u);
    w.next=last;
    for(std::size_t p=0;p<w.plans.size();++p) {
        const SurfacePlan& plan=*w.plans[p];
        for(std::size_t i=0;i<plan.chunks.size();++i)w.planOf[plan.chunks[i].chunk]=static_cast<std::uint32_t>(p<<16|i);
        for(const std::uint32_t t:plan.broken)w.next.broken[t]=1;
    }
    std::vector<std::vector<Lot>> lots(parts.size());        // by part, of the changed chunks, ascending
    for(ChunkId c=0;c<chunks;++c) {
        if(w.planOf[c]==~0u)continue;
        ++w.chunks;
        const std::uint32_t number=w.planOf[c]>>16;
        const SurfacePlan& plan=*w.plans[number];
        const ChunkDraw& draw=plan.chunks[w.planOf[c]&0xffff];
        lots[0].push_back({c,number,draw.insideFaces,draw.firstFace,draw.faces});
        for(std::size_t p=1;p<parts.size();++p)lots[p].push_back({c,number,0,0,0});
        for(std::uint32_t i=0;i<draw.shellPieces;) {
            const std::uint32_t mesh=plan.pieces[draw.firstPiece+i].face>>24;
            std::uint32_t n=1;
            while(i+n<draw.shellPieces && plan.pieces[draw.firstPiece+i+n].face>>24==mesh)++n;
            std::size_t p=1;
            while(p<parts.size() && parts[p].mesh!=mesh)++p;
            if(p==parts.size() || lots[p].back().used)return SurfaceStep::failed;
            lots[p].back()={c,number,n,draw.firstPiece+i,n};
            i+=n;
        }
    }
    for(std::size_t p=0;p<parts.size();++p) {
        const PartSet& from=last.parts[p];PartSet& to=w.next.parts[p];
        const std::uint32_t quadBytes=kVertices*static_cast<std::uint32_t>(parts[p].layout.stride),room=kPageBytes/quadBytes,little=kSmallPageBytes/quadBytes;
        std::vector<std::uint8_t> anew(from.pages.size(),0),changed(chunks,0);
        bool any=false;
        for(const Lot& j:lots[p]) {
            const Place& at=from.places[j.chunk];
            changed[j.chunk]=1;
            if(at.used){anew[at.page]=1;any=true;}
            any=any || j.used;
        }
        if(!any)continue;
        for(std::size_t i=0;i<anew.size();++i)if(from.filled[i]<from.pages[i]->room/2)anew[i]=1;
        to.pages.clear();to.filled.clear();
        std::vector<std::uint32_t> kept(from.pages.size(),kNowhere);
        for(std::size_t i=0;i<anew.size();++i)if(!anew[i]) {
            kept[i]=static_cast<std::uint32_t>(to.pages.size());
            to.pages.push_back(from.pages[i]);to.filled.push_back(from.filled[i]);
        }
        const std::size_t first=w.bins.size();
        std::size_t next=0;
        for(ChunkId c=0;c<chunks;++c) {
            const Lot* lot=nullptr;
            if(changed[c])lot=&lots[p][next++];
            const Place& old=from.places[c];Place& at=to.places[c];
            const std::uint32_t used=lot ? lot->used : old.used;
            if(used==0){at=Place{};continue;}
            if(!lot && !anew[old.page]){at.page=kept[old.page];continue;}
            if(w.bins.size()==first || to.filled.back()+used>room) {
                Bin b;
                b.part=static_cast<std::uint32_t>(p);b.page=static_cast<std::uint32_t>(to.pages.size());
                w.bins.push_back(std::move(b));
                to.pages.emplace_back();to.filled.push_back(0);
            }
            Bin& bin=w.bins.back();
            at={bin.page,to.filled.back(),used};
            to.filled.back()+=used;
            if(lot)bin.lots.push_back(*lot);
            else if(!bin.copies.empty() && bin.copies.back().page==old.page && bin.copies.back().from+bin.copies.back().quads==old.first &&
                    bin.copies.back().to+bin.copies.back().quads==at.first)bin.copies.back().quads+=used;
            else bin.copies.push_back({old.page,old.first,at.first,used});
        }
        for(std::size_t i=first;i<w.bins.size();++i) {
            Bin& b=w.bins[i];
            const std::uint64_t filled=to.filled[b.page];
            if(filled*quadBytes>0x7FFFFFFFu)return SurfaceStep::failed;
            b.bytes=filled<=little ? kSmallPageBytes : filled<=room ? kPageBytes : static_cast<std::uint32_t>(filled*quadBytes);
        }
    }
    w.phase=Phase::make;
    return SurfaceStep::going;
}

// ---- Every page the job needs, before anything is written. One a unit ----
SurfaceStep Surface::State::Make(ID3D11Device* d) {
    Work& w=*work;
    if(w.bin==w.bins.size()){w.bin=0;w.part=0;w.phase=Phase::whole;return SurfaceStep::going;}
    const Bin& b=w.bins[w.bin++];
    auto page=std::make_shared<Page>();
    if(!MakePage(d,b.bytes,page.get()))return SurfaceStep::failed;
    page->room=b.bytes/(kVertices*static_cast<std::uint32_t>(parts[b.part].layout.stride));
    w.next.parts[b.part].pages[b.page]=std::move(page);
    return SurfaceStep::going;
}

// ---- The triangles nothing is broken of, where some broke. One part a unit ----
SurfaceStep Surface::State::Whole(ID3D11Device* d) {
    Work& w=*work;
    while(w.part<parts.size()) {
        const MeshPart& part=parts[w.part];PartSet& to=w.next.parts[w.part];
        ++w.part;
        if(!part.stock)continue;
        std::uint32_t whole=0;
        for(const std::uint32_t t:part.triangles)whole+=!w.next.broken[t];
        if(whole*3==to.wholeCount)continue;
        to.whole.reset();to.wholeCount=whole*3;
        if(whole==0)continue;
        std::vector<std::uint32_t> index;
        index.reserve(std::size_t{whole}*3);
        for(std::size_t t=0;t<part.triangles.size();++t)
            if(!w.next.broken[part.triangles[t]])index.insert(index.end(),part.corners.begin()+static_cast<std::ptrdiff_t>(t*3),part.corners.begin()+static_cast<std::ptrdiff_t>(t*3+3));
        to.whole=std::make_shared<Page>();
        to.whole->device=d;to.whole->memory.bytes=static_cast<std::uint32_t>(index.size()*4);
        return Raw(d,index.size()*4,D3D11_BIND_INDEX_BUFFER,index.data(),to.whole->memory.buffer) ? SurfaceStep::going : SurfaceStep::failed;
    }
    w.phase=Phase::move;
    return SurfaceStep::going;
}

// ---- What a new page takes over from the last version's. One page a unit ----
SurfaceStep Surface::State::Move(ID3D11DeviceContext* context,std::uint32_t* quads) {
    Work& w=*work;
    if(w.bin==w.bins.size()){w.bin=0;w.lot=0;w.phase=Phase::fill;return SurfaceStep::going;}
    const Bin& b=w.bins[w.bin++];
    const UINT quadBytes=kVertices*static_cast<UINT>(parts[b.part].layout.stride);
    ID3D11UnorderedAccessView* none[1]{};
    context->CSSetUnorderedAccessViews(0,1,none,nullptr);       // copied into: not while bound
    for(const Copy& c:b.copies) {
        const D3D11_BOX box{c.from*quadBytes,0,0,(c.from+c.quads)*quadBytes,1,1};
        crew::coverage::Host11(crew::coverage::HostStage::voxel,context).CopySubresourceRegion(w.next.parts[b.part].pages[b.page]->memory.buffer.Get(),0,c.to*quadBytes,0,0,
                                       last.parts[b.part].pages[c.page]->memory.buffer.Get(),0,&box);
        *quads+=c.quads/8;                                      // a copy against the computing of it: about
    }
    return SurfaceStep::going;
}

// ---- The vertices. As many chunks of one page a unit as the time left may bear, at least one ----
SurfaceStep Surface::State::Records(ID3D11DeviceContext* context,double left,std::uint32_t* quads) {
    Work& w=*work;Shaders& g=g_shaders;
    while(w.bin<w.bins.size() && w.lot>=w.bins[w.bin].lots.size()){++w.bin;w.lot=0;}
    if(w.bin==w.bins.size()){w.phase=Phase::finish;return SurfaceStep::going;}
    const Bin& bin=w.bins[w.bin];
    const MeshPart& part=parts[bin.part];const PartSet& to=w.next.parts[bin.part];
    const bool inside=bin.part==0;
    const Grid& shape=*w.job.shape;
    std::vector<ChunkConstants> list;GroupList groups;
    std::vector<std::uint32_t> words;std::vector<InsideFace> faces;std::vector<ShellPiece> pieces;
    // A unit is small when time is short, so that the clock is looked at between two.
    const double most=std::isfinite(left) ? (std::min)(left/g.msPerQuad,2048.0) : std::numeric_limits<double>::infinity();
    std::uint32_t here=0;
    for(;w.lot<bin.lots.size() && (list.empty() || here+bin.lots[w.lot].used<=most);++w.lot) {
        const Lot& j=bin.lots[w.lot];
        const SurfacePlan& plan=*w.plans[j.plan];
        const Int3 at=ChunkAt(shape.Chunks(),j.chunk);
        ChunkConstants c{};
        c.chunk[0]=at.x;c.chunk[1]=at.y;c.chunk[2]=at.z;
        c.cell[0]=shape.cell.x;c.cell[1]=shape.cell.y;c.cell[2]=shape.cell.z;
        c.origin[0]=shape.origin.x;c.origin[1]=shape.origin.y;c.origin[2]=shape.origin.z;
        c.fieldAt=static_cast<std::uint32_t>(words.size());
        const auto field=plan.fields.begin()+static_cast<std::ptrdiff_t>(std::size_t{w.planOf[j.chunk]&0xffff}*kFieldWords);
        words.insert(words.end(),field,field+static_cast<std::ptrdiff_t>(kFieldWords));
        c.first=static_cast<std::uint32_t>(inside ? faces.size() : pieces.size());c.count=j.records;
        c.vertex=to.places[j.chunk].first*kVertices;
        if(inside)faces.insert(faces.end(),plan.faces.begin()+j.first,plan.faces.begin()+j.first+j.records);
        else pieces.insert(pieces.end(),plan.pieces.begin()+j.first,plan.pieces.begin()+j.first+j.records);
        const std::uint32_t group=inside ? 8u : 16u;            // the shaders' threads
        for(std::uint32_t i=0;i<j.records;i+=group)groups.push_back({static_cast<std::uint32_t>(list.size()),i});
        list.push_back(c);
        here+=j.used;
    }
    ID3D11Device* const d=g.device.Get();
    if(!Put(d,context,g.fields,4,words.data(),words.size()) || !Put(d,context,g.chunks,sizeof(ChunkConstants),list.data(),list.size()) ||
       !Put(d,context,g.groups,8,groups.data(),groups.size()) || !Put(d,context,g.records[0],sizeof(InsideFace),faces.data(),faces.size()) ||
       !Put(d,context,g.records[1],sizeof(ShellPiece),pieces.data(),pieces.size()))return SurfaceStep::failed;
    ID3D11UnorderedAccessView* view[2]={to.pages[bin.page]->memory.view.Get(),strayView.Get()};
    context->CSSetUnorderedAccessViews(0,2,view,nullptr);
    ID3D11ShaderResourceView* sources[8]={g.fields.view.Get(),skinView.Get(),g.records[1].view.Get(),part.stockView.Get(),g.chunks.view.Get(),g.groups.view.Get(),
                                          g.records[0].view.Get(),transformsView.Get()};
    context->CSSetShaderResources(0,8,sources);
    context->CSSetConstantBuffers(0,1,g.layoutCb.GetAddressOf());
    context->CSSetShader(inside ? g.inside.Get() : g.shell.Get(),nullptr,0);
    if(!Dispatch(context,part.constants,groups.size()))return SurfaceStep::failed;
    *quads+=here;
    return SurfaceStep::going;
}

// ---- The ranges, the version ----
SurfaceStep Surface::State::Finish() {
    Work& w=*work;
    const auto made=std::make_shared<Held>();
    made->Name((std::max)(w.job.plan->version,1u));
    SurfaceStats now;
    now.chunks=w.chunks;now.steps=w.steps+1;
    for(std::size_t p=0;p<parts.size();++p) {
        const MeshPart& part=parts[p];const PartSet& to=w.next.parts[p];
        const auto stride=static_cast<std::uint32_t>(part.layout.stride);
        if(to.wholeCount) {
            made->Add({part.mesh,0,to.wholeCount,0,stride,part.stock->memory.buffer.Get(),to.whole->memory.buffer.Get()});
            made->pages.push_back(part.stock);made->pages.push_back(to.whole);
            now.triangles+=to.wholeCount/3;
        }
        for(std::size_t i=0;i<to.pages.size();++i) {
            for(std::uint32_t first=0;first<to.filled[i];first+=kIndexed)
                made->Add({part.mesh,0,(std::min)(kIndexed,to.filled[i]-first)*kIndices,static_cast<std::int32_t>(first*kVertices),stride,to.pages[i]->memory.buffer.Get(),g_shaders.quads.Get()});
            made->pages.push_back(to.pages[i]);
            now.triangles+=to.filled[i]*2;
        }
    }
    // The shared index buffer lives as long as the device's shaders, and longer if this does.
    const auto quads=std::make_shared<Page>();
    quads->device=g_shaders.device.Get();quads->memory.buffer=g_shaders.quads;
    made->pages.push_back(quads);
    last=std::move(w.next);
    owed.clear();
    const std::lock_guard<std::mutex> held(lock);
    now.gpuMs=stats.gpuMs;now.stray=stats.stray;
    stats=now;
    latest=made;
    return SurfaceStep::done;
}

SurfaceStep Surface::State::Unit(ID3D11DeviceContext* context,double left,std::uint32_t* quads) {
    ID3D11Device* const d=g_shaders.device.Get();
    switch(work->phase) {
        case Phase::setup:return Setup(d);
        case Phase::layout:return Layout();
        case Phase::make:return Make(d);
        case Phase::whole:return Whole(d);
        case Phase::move:return Move(context,quads);
        case Phase::fill:return Records(context,left,quads);
        default:return Finish();
    }
}

bool Surface::Clocked(ID3D11DeviceContext* context) noexcept {
    if(!state_ || !context)return true;
    State& s=*state_;Shaders& g=g_shaders;
    if(s.strayAsked) {
        D3D11_MAPPED_SUBRESOURCE m{};
        if(context->Map(s.strayRead.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m)==DXGI_ERROR_WAS_STILL_DRAWING)return false;
        s.strayAsked=false;
        if(m.pData) {
            std::uint32_t mm=0;
            std::memcpy(&mm,m.pData,4);
            context->Unmap(s.strayRead.Get(),0);
            const std::lock_guard<std::mutex> lock(s.lock);
            const float off=static_cast<float>(mm)/1000;
            if(off>s.stats.stray)Strays(off);
            s.stats.stray=off;
        }
    }
    if(!s.timing || coverage::Requested())return true;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT f{};UINT64 a=0,b=0;
    if(context->GetData(s.disjoint.Get(),&f,sizeof(f),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
       context->GetData(s.begin.Get(),&a,sizeof(a),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK ||
       context->GetData(s.end.Get(),&b,sizeof(b),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return false;
    s.timing=false;
    if(!f.Disjoint && f.Frequency) {
        const double ms=double(b-a)*1000.0/double(f.Frequency);
        if(s.timed>=256)g.msPerQuad=std::clamp((g.msPerQuad+ms/s.timed)*0.5,1e-6,1e-2);
        const std::lock_guard<std::mutex> lock(s.lock);
        s.stats.gpuMs=static_cast<float>(ms);
    }
    return true;
}

SurfaceStep Surface::Step(ID3D11DeviceContext* context,float budgetMs) noexcept {
    if(!state_ || !state_->work)return SurfaceStep::idle;
    State& s=*state_;Shaders& g=g_shaders;
    if(!context || !g.shell)return s.Fail();
    const auto start=std::chrono::steady_clock::now();
    Clocked(context);
    const bool timed=!coverage::Requested() && s.begin && !s.timing;
    if(timed){context->Begin(s.disjoint.Get());context->End(s.begin.Get());}
    SurfaceStep r=SurfaceStep::going;
    std::uint32_t quads=0;
    const double budget=static_cast<double>(budgetMs);
    double spent=0;
    try {
        do {
            r=s.Unit(context,budget-spent,&quads);
            spent=Since(start)+quads*g.msPerQuad;
        } while(r==SurfaceStep::going && spent<budget);
    } catch(...) { r=SurfaceStep::failed; }
    ID3D11UnorderedAccessView* noView[2]{};ID3D11ShaderResourceView* noSource[8]{};ID3D11Buffer* noCb[1]{};
    context->CSSetUnorderedAccessViews(0,2,noView,nullptr);
    context->CSSetShaderResources(0,8,noSource);
    context->CSSetConstantBuffers(0,1,noCb);
    context->CSSetShader(nullptr,nullptr,0);
    if(timed){context->End(s.end.Get());context->End(s.disjoint.Get());s.timing=true;s.timed=quads;}
    if(r==SurfaceStep::failed)return s.Fail();
    if(r==SurfaceStep::done){crew::coverage::Host11(crew::coverage::HostStage::voxel,context).CopyResource(s.strayRead.Get(),s.stray.Get());s.strayAsked=true;}
    ++s.work->steps;
    s.work->longest=(std::max)(s.work->longest,Since(start));
    if(r==SurfaceStep::done) {
        const std::lock_guard<std::mutex> lock(s.lock);
        s.stats.stepMs=static_cast<float>(s.work->longest);
        s.busy=false;
        s.work.reset();
    }
    return r;
}

bool Surface::Build(ID3D11DeviceContext* context,SurfaceJob job) noexcept {
    if(!Start(std::move(job)))return false;
    SurfaceStep r=SurfaceStep::going;
    while(r==SurfaceStep::going)r=Step(context,std::numeric_limits<float>::infinity());
    return r==SurfaceStep::done;
}

bool Surface::Busy() const noexcept {
    if(!state_)return false;
    const std::lock_guard<std::mutex> lock(state_->lock);
    return state_->busy;
}
std::uint32_t Surface::BuiltVersion() const noexcept {
    if(!state_)return 0;
    const std::lock_guard<std::mutex> lock(state_->lock);
    return state_->latest ? state_->latest->Version() : 0;
}
std::uint32_t Surface::FailedVersion() const noexcept {
    if(!state_)return ~0u;                          // no memory for it at all
    const std::lock_guard<std::mutex> lock(state_->lock);
    return state_->failed;
}
std::uint32_t Surface::ShownVersion() const noexcept {
    if(!state_)return 0;
    const std::lock_guard<std::mutex> lock(state_->lock);
    return state_->shown ? state_->shown->Version() : 0;
}
void Surface::Flip() noexcept {
    if(!state_)return;
    std::shared_ptr<Held> old;                       // let go outside the lock
    const std::lock_guard<std::mutex> lock(state_->lock);
    old=std::exchange(state_->shown,state_->latest);
}
std::shared_ptr<const SurfaceDraws> Surface::Shown() const noexcept {
    if(!state_)return nullptr;
    const std::lock_guard<std::mutex> lock(state_->lock);
    return state_->shown;
}
SurfaceStats Surface::Stats() const noexcept {
    if(!state_)return {};
    const std::lock_guard<std::mutex> lock(state_->lock);
    SurfaceStats now=state_->stats;
    now.bytes=state_->fixedBytes;
    const Held* const shown=state_->shown.get();const Held* const latest=state_->latest.get();
    const auto add=[&](const Held& h,const Held* without) {
        for(const PageRef& p:h.pages) {
            if(without && std::find(without->pages.begin(),without->pages.end(),p)!=without->pages.end())continue;
            now.bytes+=std::none_of(state_->parts.begin(),state_->parts.end(),[&](const MeshPart& part) { return part.stock==p; }) ? p->memory.bytes : 0;
        }
    };
    if(latest)add(*latest,nullptr);
    if(shown && shown!=latest)add(*shown,latest);
    return now;
}

}  // namespace crew::voxel
