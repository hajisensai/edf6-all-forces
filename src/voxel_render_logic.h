// Voxel buildings: the parts of the picture that need no game (voxel_render.cpp uses them, tests/voxel_render_test.cpp checks
// them): poses, the stock model read back, which table a frame draws, the builds' order and budget, the culling box, and the
// vertex / index buffer swapped under the game's draw and put back. Header only.
#pragma once
#include "voxel_render.h"
#include "render_coverage.h"
#include <d3d11.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace crew::voxel::render {

// ---- Poses ----
// A turn (unit quaternion) and then a move: p' = q p q* + t. The game's instance pose (0x1701D0) is the same thing.
struct Place { float q[4]{0,0,0,1};float t[3]{}; };
inline void Turn(const float (&q)[4],const float (&v)[3],float (&out)[3]) noexcept {
    const float c[3]={q[1]*v[2]-q[2]*v[1]+q[3]*v[0],q[2]*v[0]-q[0]*v[2]+q[3]*v[1],q[0]*v[1]-q[1]*v[0]+q[3]*v[2]};
    const float r[3]={v[0]+2*(q[1]*c[2]-q[2]*c[1]),v[1]+2*(q[2]*c[0]-q[0]*c[2]),v[2]+2*(q[0]*c[1]-q[1]*c[0])};
    for(int k=0;k<3;++k)out[k]=r[k];
}
// b first, then a.
inline Place Compose(const Place& a,const Place& b) noexcept {
    Place r;
    const float *p=a.q,*s=b.q;
    r.q[0]=p[3]*s[0]+p[0]*s[3]+p[1]*s[2]-p[2]*s[1];
    r.q[1]=p[3]*s[1]-p[0]*s[2]+p[1]*s[3]+p[2]*s[0];
    r.q[2]=p[3]*s[2]+p[0]*s[1]-p[1]*s[0]+p[2]*s[3];
    r.q[3]=p[3]*s[3]-p[0]*s[0]-p[1]*s[1]-p[2]*s[2];
    const float n=1.0f/std::sqrt(r.q[0]*r.q[0]+r.q[1]*r.q[1]+r.q[2]*r.q[2]+r.q[3]*r.q[3]);
    for(float& f:r.q)f*=n;
    Turn(a.q,b.t,r.t);
    for(int k=0;k<3;++k)r.t[k]+=a.t[k];
    return r;
}
inline Place Inverse(const Place& a) noexcept {
    Place r;
    for(int k=0;k<3;++k)r.q[k]=-a.q[k];
    r.q[3]=a.q[3];
    const float back[3]={-a.t[0],-a.t[1],-a.t[2]};
    Turn(r.q,back,r.t);
    return r;
}
// A world matrix as the game keeps it (row vectors, the move in the last row). False: it scales, shears or mirrors.
inline bool FromMatrix(const float* m,Place* out) noexcept {
    for(int a=0;a<3;++a)for(int b=a;b<3;++b) {
        const float d=m[4*a]*m[4*b]+m[4*a+1]*m[4*b+1]+m[4*a+2]*m[4*b+2];
        if(!(std::fabs(d-(a==b ? 1.0f : 0.0f))<2e-3f))return false;
    }
    const float det=m[0]*(m[5]*m[10]-m[6]*m[9])-m[1]*(m[4]*m[10]-m[6]*m[8])+m[2]*(m[4]*m[9]-m[5]*m[8]);
    if(!(det>0))return false;
    // Column vectors' R[i][j] is m[4*j+i].
    const float t=m[0]+m[5]+m[10];
    float q[4];
    if(t>0) {
        const float s=std::sqrt(t+1)*2;
        q[3]=s/4;q[0]=(m[6]-m[9])/s;q[1]=(m[8]-m[2])/s;q[2]=(m[1]-m[4])/s;
    } else if(m[0]>m[5] && m[0]>m[10]) {
        const float s=std::sqrt(1+m[0]-m[5]-m[10])*2;
        q[3]=(m[6]-m[9])/s;q[0]=s/4;q[1]=(m[4]+m[1])/s;q[2]=(m[8]+m[2])/s;
    } else if(m[5]>m[10]) {
        const float s=std::sqrt(1+m[5]-m[0]-m[10])*2;
        q[3]=(m[8]-m[2])/s;q[0]=(m[4]+m[1])/s;q[1]=s/4;q[2]=(m[9]+m[6])/s;
    } else {
        const float s=std::sqrt(1+m[10]-m[0]-m[5])*2;
        q[3]=(m[1]-m[4])/s;q[0]=(m[8]+m[2])/s;q[1]=(m[9]+m[6])/s;q[2]=s/4;
    }
    const float n=1.0f/std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    for(int k=0;k<4;++k)out->q[k]=q[k]*n;
    for(int k=0;k<3;++k)out->t[k]=m[12+k];
    return true;
}
inline bool Near(const Place& a,const Place& b) noexcept {      // the same part of the same model, seen from two placements
    float dot=0,apart=0;
    for(int k=0;k<4;++k)dot+=a.q[k]*b.q[k];
    for(int k=0;k<3;++k)apart=(std::max)(apart,std::fabs(a.t[k]-b.t[k]));
    return std::fabs(dot)>0.99999f && apart<0.02f;
}
// Where a body's piece of a part is drawn. `stock`: the pose the game just wrote for the part; `part`: the part in the building's
// frame (constant); `body`: DrawBody's. The building's placement is read out of the stock pose, not kept: so a body is always
// where its building is drawn, on the frame the room's origin moves too.
inline Place BuildingAt(const Place& stock,const Place& part) noexcept { return Compose(stock,Inverse(part)); }
inline Place BodyPlace(const DrawBody& b) noexcept {
    Place r;
    for(int k=0;k<4;++k)r.q[k]=b.rotation[k];
    for(int k=0;k<3;++k)r.t[k]=b.offset[k];
    return r;
}
inline Place ShellAt(const Place& stock,const Place& part,const DrawBody& b) noexcept {
    return Compose(Compose(BuildingAt(stock,part),BodyPlace(b)),part);
}
inline Place InsideAt(const Place& stock,const Place& part,const DrawBody& b) noexcept {
    return Compose(BuildingAt(stock,part),BodyPlace(b));
}
constexpr float kHiddenDown=100000.0f;          // m: how a stock instance is not drawn
// `out`: the bones' poses as 0x1701D0 wrote them (a float4 turn, a float4 place).
inline Place ReadPose(const float* out) noexcept {
    Place r;
    std::memcpy(r.q,out,sizeof(r.q));std::memcpy(r.t,out+4,sizeof(r.t));
    return r;
}
inline void Hide(float* out,int bones) noexcept { for(int i=0;i<bones;++i)out[i*8+5]-=kHiddenDown; }
inline void WritePose(const Place& p,float* out,int bones) noexcept {
    for(int i=0;i<bones;++i) {
        std::memcpy(out+i*8,p.q,sizeof(p.q));std::memcpy(out+i*8+4,p.t,sizeof(p.t));
        out[i*8+7]=1.0f;
    }
}

// ---- The stock model read back ----
struct Element { const char* name="";int channel=0,format=0,offset=0; };
constexpr int kFloat4=1,kFloat3=4,kHalf4=7,kFloat2=12,kUbyte4=21;
// What the surface writes, and where a skinned vertex's bone is (-1: not skinned).
struct Read { VertexLayout layout{};int bone=-1; };
inline Read ReadLayout(const Element* e,std::size_t n,std::int32_t stride) noexcept {
    Read r;
    r.layout.stride=stride;
    VertexLayout& l=r.layout;
    for(std::size_t i=0;i<n;++i) {
        const auto is=[&](const char* name) { return !_stricmp(e[i].name,name); };
        const auto set=[&](std::int32_t& at,std::uint8_t& format) { if(at<0){at=e[i].offset;format=static_cast<std::uint8_t>(e[i].format);} };
        const int c=e[i].channel;
        if(is("position") && !c)set(l.position,l.positionFormat);
        else if(is("normal") && !c)set(l.normal,l.normalFormat);
        else if(is("tangent") && !c)set(l.tangent,l.tangentFormat);
        else if(is("binormal") && !c)set(l.binormal,l.binormalFormat);
        else if(is("texcoord") && c==0)set(l.uv,l.uvFormat);
        else if(is("texcoord") && c==1)set(l.uv1,l.uv1Format);
        else if(is("texcoord") && c==2)set(l.uv2,l.uv2Format);
        else if(is("color") && !c)set(l.colour,l.colourFormat);
        else if(is("blendweight") && !c)set(l.weight,l.weightFormat);
        else if(is("blendindices") && !c)r.bone=e[i].format==kUbyte4 ? e[i].offset : -2;     // -2: some other kind
    }
    return r;
}
// The index buffer as a triangle list. False: an index past the vertices, or a format that is none.
inline bool Triangles(const unsigned char* data,std::size_t bytes,std::uint32_t count,DXGI_FORMAT format,bool strip,std::uint32_t vertices,
                      std::vector<std::uint32_t>* out) {
    const std::size_t size=format==DXGI_FORMAT_R16_UINT ? 2u : format==DXGI_FORMAT_R32_UINT ? 4u : 0u;
    if(!size || std::size_t{count}*size>bytes)return false;
    const std::uint32_t cut=size==2 ? 0xFFFFu : ~0u;
    const auto at=[&](std::uint32_t i) { std::uint32_t v=0;std::memcpy(&v,data+i*size,size);return v; };
    out->clear();
    if(!strip) {
        out->reserve(count);
        for(std::uint32_t i=0;i<count/3*3;++i){out->push_back(at(i));if(out->back()>=vertices)return false;}
        return true;
    }
    std::uint32_t a=0,b=0,run=0;
    for(std::uint32_t i=0;i<count;++i) {
        const std::uint32_t v=at(i);
        if(v==cut){run=0;continue;}
        if(v>=vertices)return false;
        if(run>=2 && a!=b && b!=v && a!=v) {
            if(run%2)out->insert(out->end(),{b,a,v});           // every other one is wound the other way in a strip
            else out->insert(out->end(),{a,b,v});
        }
        a=b;b=v;++run;
    }
    return true;
}
constexpr std::size_t kMostBones=256;
inline bool SameMatrix(const float* a,const float* b) noexcept {
    for(int k=0;k<16;++k)if(!(std::fabs(a[k]-b[k])<1e-4f))return false;
    return true;
}
inline bool Identity(const float* m) noexcept {
    constexpr float one[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    return SameMatrix(m,one);
}
// The bone matrix a mesh's vertices are drawn with (`bones`: 16 floats each): one for the whole mesh, or null (its vertices hang
// on bones that differ, or on several at once: the surface has one matrix a mesh). A rigid mesh (r.bone -1): all must be alike.
inline const float* BoneOf(const Read& r,const std::vector<unsigned char>& vertices,const std::vector<float>& bones) noexcept {
    const std::size_t n=bones.size()/16;
    if(!n || r.bone==-2)return nullptr;
    if(r.bone<0) {
        for(std::size_t i=1;i<n;++i)if(!SameMatrix(bones.data(),bones.data()+i*16))return nullptr;
        return bones.data();
    }
    const float* found=nullptr;
    const std::size_t stride=static_cast<std::size_t>(r.layout.stride);
    std::size_t last=~std::size_t{0};
    for(std::size_t v=0;v+stride<=vertices.size();v+=stride) {
        if(r.layout.weight>=0 && r.layout.weightFormat==kFloat4) {
            float w=0;std::memcpy(&w,vertices.data()+v+static_cast<std::size_t>(r.layout.weight),4);
            if(!(w>0.999f))return nullptr;
        }
        const std::size_t b=vertices[v+static_cast<std::size_t>(r.bone)];
        if(b==last)continue;
        last=b;
        if(b>=n)return nullptr;
        if(!found)found=bones.data()+b*16;
        else if(!SameMatrix(found,bones.data()+b*16))return nullptr;
    }
    return found;
}
// StockMesh::toBuilding: a vertex times its bone's matrix, then the part's place.
inline void ToBuilding(const float* bone,const Place& part,float (&out)[12]) noexcept {
    for(int r=0;r<4;++r) {
        const float row[3]={bone[4*r],bone[4*r+1],bone[4*r+2]};
        float turned[3];
        Turn(part.q,row,turned);
        for(int k=0;k<3;++k)out[3*r+k]=turned[k]+(r==3 ? part.t[k] : 0.0f);
    }
}

// ---- Which table a frame draws ----
// The game thread publishes; at the frame's seam (nothing is being drawn: the render thread has done all it was given) the newest
// becomes the one every pass of the next frame reads. The ones before are kept kKeptFrames seams.
constexpr std::size_t kKeptFrames=4;
template<class T> class Latch {
public:
    void Publish(std::shared_ptr<const T> next) { const std::lock_guard<std::mutex> lock(lock_);next_=std::move(next);fresh_=true; }
    // True: another table from now on.
    bool Seam() {
        const std::lock_guard<std::mutex> lock(lock_);
        kept_.push_back(nullptr);
        const bool changed=fresh_ && next_!=now_;
        if(fresh_) {
            kept_.back()=std::move(now_);
            now_=std::move(next_);
            next_.reset();fresh_=false;
            front_.store(now_.get(),std::memory_order_release);
        }
        while(kept_.size()>kKeptFrames)kept_.pop_front();
        return changed;
    }
    const T* Front() const noexcept { return front_.load(std::memory_order_acquire); }
    void Clear() {                               // nothing is being drawn
        const std::lock_guard<std::mutex> lock(lock_);
        front_.store(nullptr,std::memory_order_release);
        now_.reset();next_.reset();fresh_=false;kept_.clear();
    }
private:
    std::mutex lock_;
    std::shared_ptr<const T> next_,now_;
    std::deque<std::shared_ptr<const T>> kept_;
    std::atomic<const T*> front_{nullptr};
    bool fresh_=false;
};

// ---- The builds ----
// One after another in the order given, about budgetMs a frame. A surface is told its job once, when its turn comes; one that
// nobody but its job holds any more (its building went, or was made anew) is passed over.
// S: Start(SurfaceJob) -> bool, Step(context, ms) -> SurfaceStep, Clocked(context) -> bool, Stats() -> SurfaceStats. `now`: ms.
struct Built { unsigned done=0,failed=0,refused=0;float ms=0; };
template<class Job> class BuildLine {
public:
    void Add(Job&& job) { waiting_.push_back(std::move(job)); }
    bool Empty() const noexcept { return waiting_.empty(); }
    std::size_t Size() const noexcept { return waiting_.size(); }
    void Clear() { waiting_.clear();timed_.clear();begun_=false; }
    // Whether anything is left to ask the graphics card for: the time of what was built in the frames before.
    bool Timing() const noexcept { return !timed_.empty(); }
    template<class Context,class Now> Built Run(Context* context,float budgetMs,Now&& now) {
        Built r;
        timed_.erase(std::remove_if(timed_.begin(),timed_.end(),[&](const auto& t) { const auto s=t.lock();return !s || s->Clocked(context); }),timed_.end());
        while(!waiting_.empty() && r.ms<budgetMs) {
            Job& j=waiting_.front();
            if(!begun_) {
                if(j.surface && j.surface.use_count()==1){waiting_.pop_front();continue;}
                if(!j.surface || !j.surface->Start(std::move(j.job))){++r.refused;waiting_.pop_front();continue;}
                begun_=true;
            }
            const double from=now();
            const SurfaceStep s=j.surface->Step(context,budgetMs-r.ms);
            r.ms+=static_cast<float>(now()-from);
            if(s==SurfaceStep::going)break;      // it used what it was given
            r.ms+=(std::max)(j.surface->Stats().gpuMs,0.0f);          // what it left the graphics card to do is this frame's too
            if(s==SurfaceStep::done){++r.done;timed_.push_back(j.surface);}else ++r.failed;
            waiting_.pop_front();begun_=false;
        }
        return r;
    }
private:
    std::deque<Job> waiting_;
    std::vector<typename decltype(Job::surface)::weak_type> timed_;
    bool begun_=false;
};

// ---- The culling box ----
// A placement's box in the world, axis by axis: the stock's sphere first, then every body it must hold. It only grows; the room's
// origin moving moves it. The game keeps the box's centre and radius at the render object (0x11B30C0), read back here to
// tell a box of ours from one the game made since.
struct CullBox {
    float low[3]{},high[3]{},centre[3]{},radius=-1;
    // Now `at` / `r` are the render object's. True: `row` (half x, half y, half z, centre: 4 x 4 floats) is to be given to umbra.
    bool Hold(const float (&at)[3],float r,const float* bodyLow,const float* bodyHigh,float (&row)[16]) noexcept {
        for(int k=0;k<3;++k)if(!(bodyLow[k]<=bodyHigh[k]) || !std::isfinite(bodyLow[k]) || !std::isfinite(bodyHigh[k]))return false;
        if(radius<0 || std::fabs(r-radius)>1e-3f*(1+radius)) {
            for(int k=0;k<3;++k){low[k]=at[k]-r;high[k]=at[k]+r;}
        } else {
            for(int k=0;k<3;++k){const float moved=at[k]-centre[k];low[k]+=moved;high[k]+=moved;}
        }
        bool grew=false;
        for(int k=0;k<3;++k) {
            if(bodyLow[k]<low[k]){low[k]=bodyLow[k]-kSpare;grew=true;}      // some room: not a new box every frame of a fall
            if(bodyHigh[k]>high[k]){high[k]=bodyHigh[k]+kSpare;grew=true;}
        }
        float sum=0;
        for(int i=0;i<16;++i)row[i]=0;
        for(int k=0;k<3;++k) {
            const float half=(high[k]-low[k])/2;
            row[4*k+k]=half;row[12+k]=(high[k]+low[k])/2;sum+=half*half;
        }
        row[15]=1;
        if(grew){for(int k=0;k<3;++k)centre[k]=row[12+k];radius=std::sqrt(sum);}
        else{for(int k=0;k<3;++k)centre[k]=at[k];radius=r;}
        return grew;
    }
    static constexpr float kSpare=2.0f;
};

// ---- The buffers swapped under a stock draw ----
// The game keeps what it bound in its context's own cache and skips what is bound already: so whatever is bound here is put
// back before the game draws again. Works on a deferred context as on the immediate one.
// What was bound till it is again, held for that long. Out of the swap's own hands: a fault in the draw unwinds nothing, and whoever takes
// that lets go of it (Drop).
struct BoundInput {
    ID3D11Buffer *vertices=nullptr,*indices=nullptr;
    void Drop() noexcept { for(ID3D11Buffer** b:{&vertices,&indices})if(ID3D11Buffer* const was=std::exchange(*b,nullptr))was->Release(); }
};
class InputSwap {
public:
    InputSwap(ID3D11DeviceContext* c,BoundInput& bound) noexcept : context_(c),vertices_(bound.vertices),indices_(bound.indices),bound_(bound) {
        bound.Drop();
        c->IAGetVertexBuffers(0,1,&vertices_,&stride_,&offset_);
        c->IAGetIndexBuffer(&indices_,&format_,&indexOffset_);
        c->IAGetPrimitiveTopology(&topology_);
        if(topology_!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }
    void Draw(const DrawRange& r,UINT instances) noexcept {
        const UINT none=0;
        if(r.vertices!=boundVertices_ || r.stride!=boundStride_)context_->IASetVertexBuffers(0,1,&r.vertices,&r.stride,&none);
        if(r.indices!=boundIndices_)context_->IASetIndexBuffer(r.indices,DXGI_FORMAT_R32_UINT,0);
        boundVertices_=r.vertices;boundStride_=r.stride;boundIndices_=r.indices;
        // This is an independently generated voxel range, not a repeated
        // invocation of the original draw instruction in the game image.
        context_->DrawIndexedInstanced(r.indexCount,instances,r.firstIndex,r.baseVertex,0);
        coverage::Count(coverage::Channel::voxel_range,coverage::Op::DrawIndexedInstanced,coverage::Path::Extra11);
    }
    ~InputSwap() {
        context_->IASetVertexBuffers(0,1,&vertices_,&stride_,&offset_);
        context_->IASetIndexBuffer(indices_,format_,indexOffset_);
        if(topology_!=D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST)context_->IASetPrimitiveTopology(topology_);
        bound_.Drop();
    }
    InputSwap(const InputSwap&)=delete;
    InputSwap& operator=(const InputSwap&)=delete;
private:
    ID3D11DeviceContext* context_;
    ID3D11Buffer *&vertices_,*&indices_;
    BoundInput& bound_;
    UINT stride_=0,offset_=0,indexOffset_=0;
    DXGI_FORMAT format_=DXGI_FORMAT_UNKNOWN;
    D3D11_PRIMITIVE_TOPOLOGY topology_=D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer *boundVertices_=nullptr,*boundIndices_=nullptr;
    UINT boundStride_=0;
};
// The ranges of one mesh (SurfaceDraws keeps them by mesh).
inline std::pair<const DrawRange*,const DrawRange*> RangesOf(const SurfaceDraws& d,std::uint32_t mesh) noexcept {
    const auto& all=d.Ranges();
    const DrawRange* const first=all.data();
    const DrawRange* a=first;
    const DrawRange* const end=first+all.size();
    while(a!=end && a->mesh!=mesh)++a;
    const DrawRange* b=a;
    while(b!=end && b->mesh==mesh)++b;
    return {a,b};
}

// ---- The frame's count ----
// `good`: every stock instance hidden was drawn again, nothing faulted, nothing was left out.
struct Counts {
    std::uint32_t hidden=0,redrawn=0,nested=0,ranges=0,faults=0,unserved=0,crowded=0;
    std::uint64_t ticks=0;
    bool Good() const noexcept { return hidden==redrawn && !faults && !unserved && !crowded; }
};

// ---- The game's functions, and the hooks for a test that has none ----
using DrawFn=std::uint32_t(__fastcall*)(void* scratch,unsigned char* group,int pass,unsigned char* context,unsigned char* resource,std::uint32_t flags);
using MeshFn=void(__fastcall*)(unsigned char* object,unsigned char* context,std::uint32_t flags,std::uint32_t instances,std::uint8_t shadow,void* last);
using PoseFn=void(__fastcall*)(unsigned char* unit,unsigned char* resource,int bones,float* out);
using PrepareFn=std::int64_t(__fastcall*)(void* ref,unsigned char* context,std::uint32_t flags,std::uint32_t instances,std::uint8_t shadow);
using PassFn=void(__fastcall*)(unsigned char* context,void* technique,std::int64_t which,std::uint64_t pass);
using FlushFn=void(__fastcall*)(unsigned char* state,ID3D11DeviceContext* context);
using PlaceFn=void(__fastcall*)(void* renderObject,const float* rows);
using SeamFn=void(__fastcall*)(void* world);
struct Native { DrawFn draw=nullptr;MeshFn mesh=nullptr;PoseFn pose=nullptr;PrepareFn prepare=nullptr;PassFn pass=nullptr;FlushFn flush=nullptr;
                PlaceFn place=nullptr;SeamFn seam=nullptr; };
#ifdef EDF6_VOXEL_RENDER_TEST
struct Hooks { DrawFn draw=nullptr;MeshFn mesh=nullptr;PoseFn pose=nullptr;SeamFn seam=nullptr; };
Hooks InstallForTest(const Native& native) noexcept;      // the module on, over these functions, no code patched
Counts LastFrame() noexcept;                              // the counts of the frame the last seam ended
void FillForTest(unsigned char* image) noexcept;          // every site's bytes as InstallRender wants them
#endif

}  // namespace crew::voxel::render
