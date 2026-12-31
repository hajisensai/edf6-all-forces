// The city's run (tests/autopilot/voxel_city_run.py) from its start to its end without the game: the probe itself (tests/autopilot/
// voxel_probe.cpp, all of it) in a made image, on a made town of boxes that breaks, comes down and is razed as the runtime and the mission
// do it. tests/voxel_probe_city_run_test.py writes what the runner writes, gives the rows to the judge and says what must come out.
//   voxel_probe_city_test DIR [noplayer | short]     DIR: city.txt, city_model.bin, world.txt
// world.txt: a line a building, `record voxels x y z m[9] boxes`, then six numbers a box; the last line `player x y z`.
#include "autopilot/voxel_probe.cpp"
#include <atomic>
#include <map>

namespace autopilot {
namespace {
namespace sim {
constexpr double kFrameMs=1000.0/120;
constexpr unsigned kRazedAt=75*60,kTakes=30;
constexpr int kWide=640,kTall=360,kMost=20000;
std::atomic<double> now{0};
unsigned tick=0;
float foot=0;                                    // the ground's height

struct Shape { alignas(16) Byte head[0x60]{};Extent box; };
struct Piece { std::uint32_t id;float low; };    // on its way down, till its low side is there
struct House {
    alignas(16) Byte object[0x200]{};
    int record=0;bool voxels=false,taken=false,razed=false;
    unsigned hitAt=0;int blows=0,told=0;
    std::vector<Extent> boxes,holes,waiting;
    std::vector<std::uint32_t> standing;
    std::vector<Piece> falling;
};
std::vector<House*> houses;
alignas(16) Byte game[0x1000]{},world[0x400]{},person[0x200]{},preload[0x300]{},view[0x100]{},native[0x20]{};
alignas(16) Byte motion[kMotionStride]{};
std::vector<Byte> store;Byte* bodies=nullptr;
std::vector<void*> owners;std::vector<bool> fell;
std::uint32_t many=1;                            // body 0 is nobody's
void* readerTable[32]{};void* chainTable[32]{};void* chainObject[2]{chainTable,nullptr};
float eye_[3]{},at_[3]{};bool filmed=false;
bool noPlayer=false,noRail=false;
std::uint32_t himself=0;float speed[3]{};            // his body; what the plugin told him to go at, a tick
constexpr std::uint32_t kHisLayer=5;constexpr float kHalf=0.3f,kTallAs=1.8f;
ID3D11Device* device=nullptr;ID3D11DeviceContext* context=nullptr;ID3D11Texture2D* picture=nullptr;ID3D11Texture2D* sheet=nullptr;ID3D11DepthStencilView* target=nullptr;
ID3D11Query* frameDone=nullptr;
std::vector<std::string> acks;

float Dot(const float* a,const float* b) noexcept { return a[0]*b[0]+a[1]*b[1]+a[2]*b[2]; }
void Into(const float* m,const float* p,float* l) noexcept { const float d[3]={p[0]-m[12],p[1]-m[13],p[2]-m[14]};for(int a=0;a<3;++a)l[a]=Dot(d,m+4*a); }
void Turned(const float* m,const float* p,float* l) noexcept { for(int a=0;a<3;++a)l[a]=Dot(p,m+4*a); }
// Where along `d` it goes into the box, nought to one; below zero: it does not, or it begins in it.
float Enters(const Extent& e,const float* o,const float* d,float most) noexcept {
    float in=0,out=most;
    bool inside=true;
    for(int a=0;a<3;++a) {
        inside=inside && o[a]>=e.low[a] && o[a]<=e.high[a];
        if(std::fabs(d[a])<1e-9f){if(o[a]<e.low[a] || o[a]>e.high[a])return -1;continue;}
        const float x=(e.low[a]-o[a])/d[a],y=(e.high[a]-o[a])/d[a];
        in=std::max(in,std::min(x,y));out=std::min(out,std::max(x,y));
    }
    return inside || in>out ? -1 : in;
}
const Shape* ShapeOf(const Byte* b) noexcept { return reinterpret_cast<const Shape*>(At<const Byte*>(b,0x78)); }
void __fastcall BoxOf(const void* shape,const float* m,float* out) {
    const Extent& e=static_cast<const Shape*>(shape)->box;
    Extent w;
    for(int i=0;i<8;++i) {
        const float l[3]={(i&1) ? e.high[0] : e.low[0],(i&2) ? e.high[1] : e.low[1],(i&4) ? e.high[2] : e.low[2]};
        float p[3];
        for(int k=0;k<3;++k)p[k]=l[0]*m[k]+l[1]*m[4+k]+l[2]*m[8+k]+m[12+k];
        w.Add(p,p);
    }
    for(int k=0;k<3;++k){out[k]=w.low[k];out[4+k]=w.high[k];}
}
void Bound(Byte* b) noexcept {                   // the broadphase's own box, as swshift::AabbOf reads it
    alignas(16) float e[8];
    BoxOf(ShapeOf(b),reinterpret_cast<const float*>(b),e);
    const float raw[6]={e[4],e[5],e[6],e[2],e[0],e[1]};
    std::memcpy(b+0x60,raw,sizeof(raw));
}
std::uint32_t Add(House& h,const Extent& box,bool falls) {
    if(many>=kMost){std::printf("SIM out of bodies\n");std::exit(3);}
    const std::uint32_t i=many++,id=i|0x01000000u;
    Byte* const b=bodies+std::size_t{i}*kBodyStride;
    auto* const s=new Shape;
    s->box=box;s->head[0x18]=1;
    std::memcpy(b,h.object+0x60,64);
    Put(b,0x50,id);Put(b,0x54,falls ? kIsDynamic : kIsStatic);Put(b,0x78,static_cast<const void*>(s));
    Put(b,0x8C,falls ? crew::voxel::kFallenLayer : crew::voxel::kStandingLayer);
    Bound(b);
    owners[i]=h.object;fell[i]=falls;
    Put(world+0x20,0x20,many);
    return id;
}
void Drop(std::uint32_t id) noexcept { Put(bodies+std::size_t{id&0xFFFFFFu}*kBodyStride,0x54,std::uint32_t{0}); }
void Build(House& h) {                           // the new ones are in before the old ones go
    std::vector<std::uint32_t> old;
    old.swap(h.standing);
    for(const Extent& e:h.boxes)h.standing.push_back(Add(h,e,false));
    for(const std::uint32_t id:old)Drop(id);
}
void Carve(House& h,const Extent& hole) {
    std::vector<Extent> left;
    for(Extent e:h.boxes) {
        bool apart=false;
        for(int a=0;a<3;++a)apart=apart || e.low[a]>=hole.high[a] || e.high[a]<=hole.low[a];
        if(apart){left.push_back(e);continue;}
        for(int a=0;a<3;++a) {
            if(e.low[a]<hole.low[a]){Extent p=e;p.high[a]=hole.low[a];left.push_back(p);e.low[a]=hole.low[a];}
            if(e.high[a]>hole.high[a]){Extent p=e;p.low[a]=hole.high[a];left.push_back(p);e.high[a]=hole.high[a];}
        }
    }
    h.boxes.swap(left);h.holes.push_back(hole);
}
void Collapse(House& h) {
    std::vector<Extent> all;
    all.swap(h.boxes);
    for(const Extent& e:all)for(float y=e.low[1];y<e.high[1]-0.01f;y+=2) {
        Extent p=e;
        p.low[1]=y;p.high[1]=std::min(y+2,e.high[1]);
        const std::uint32_t id=Add(h,p,true);
        alignas(16) float box[8];
        const Byte* const b=BodyAt(id);
        BoxOf(ShapeOf(b),reinterpret_cast<const float*>(b),box);
        h.falling.push_back({id,box[1]});
    }
    Build(h);
}
void Fall(House& h) noexcept {
    for(Piece& p:h.falling) {
        Byte* const b=bodies+std::size_t{p.id&0xFFFFFFu}*kBodyStride;
        const float by=std::min(0.25f,p.low-foot);
        p.low-=by;Put(b,0x34,At<float>(b,0x34)-by);Bound(b);
        if(p.low<=foot+1e-3f){Put(b,0x54,kIsStatic);Put(b,0x8C,crew::voxel::kStandingLayer);}      // a wall from then on (src/voxel_collision.h)
    }
    h.falling.erase(std::remove_if(h.falling.begin(),h.falling.end(),[](const Piece& p){return p.low<=foot+1e-3f;}),h.falling.end());
}
const float* Frame(const House& h) noexcept { return reinterpret_cast<const float*>(h.object+0x60); }

// Whether a wall is in his way there: his box in the wall's own frame, as wide whichever way he looks.
bool Stopped(const float* at) noexcept {
    for(std::uint32_t i=1;i<many;++i) {
        const Byte* const b=BodyAt(i);
        if(!Live(b,i) || FilterOf(b)!=crew::voxel::kStandingLayer)continue;
        const Extent& e=ShapeOf(b)->box;
        float l[3];
        Into(reinterpret_cast<const float*>(b),at,l);
        if(l[0]>e.low[0]-kHalf && l[0]<e.high[0]+kHalf && l[2]>e.low[2]-kHalf && l[2]<e.high[2]+kHalf && l[1]<e.high[1]-0.01f && l[1]+kTallAs>e.low[1])return true;
    }
    return false;
}
void Walk() noexcept {
    auto* const p=reinterpret_cast<float*>(person+0x90);
    for(int k=0;k<5;++k)for(const int a:{0,2,1}) {
        const float was=p[a];
        p[a]+=a==1 ? -0.04f : speed[a]/300;
        if((a==1 && p[1]<foot+0.05f) || Stopped(p))p[a]=was;
    }
    speed[0]=speed[2]=0;
    Byte* const b=bodies+std::size_t{himself&0xFFFFFFu}*kBodyStride;
    std::memcpy(b+0x30,p,12);Bound(b);
}

// ---- The plugin's ----
bool TargetOf(const void* o,std::uint32_t,crew::gravity::Target*) { return o==person; }
bool SetVelocity(const crew::gravity::Target&,const float* v) { std::memcpy(speed,v,12);return true; }
Byte* Player() { return noPlayer || tick<30 ? nullptr : person; }
bool Camera(const float* e,const float* a) { std::memcpy(eye_,e,12);std::memcpy(at_,a,12);filmed=true;return true; }
void CameraOff() { filmed=false; }
bool Warp(Byte*,const float* p) { std::memcpy(person+0x90,p,12);return true; }
bool Blast(void*,const float* p,float,float) {
    for(House* const h:houses) {
        float l[3];
        Into(Frame(*h),p,l);
        Extent all,hole;
        for(const Extent& e:h->boxes)all.Add(e);
        bool in=h->voxels && all.Any();
        for(int a=0;a<3;++a){in=in && l[a]>=all.low[a]-0.5f && l[a]<=all.high[a]+0.5f;hole.low[a]=l[a]-1.53f;hole.high[a]=l[a]+1.47f;}
        if(!in)continue;
        if(!h->hitAt)h->hitAt=tick;
        ++h->blows;h->waiting.push_back(hole);
    }
    return true;
}
crew::voxel::Totals Total() {
    crew::voxel::Totals t;
    for(const House* const h:houses){t.taken+=h->taken;t.moving+=static_cast<std::uint32_t>(h->falling.size());}
    t.tickMs=t.plainMs=t.plainCpuMs=0.1;t.cpuBytes=t.gpuBytes=1<<20;t.gpuMs=0.3f;
    return t;
}
House* ByKey(crew::voxel::BuildingKey key) noexcept { for(House* const h:houses)if(static_cast<crew::voxel::BuildingKey>(h->record)+1==key)return h;return nullptr; }
bool Meets(const House& h,const float* a,const float* b,float* p) noexcept {
    const float d[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    float best=2;
    for(const Extent& e:h.boxes){const float f=Enters(e,a,d,1);if(f>=0)best=std::min(best,f);}
    for(int k=0;k<3;++k)p[k]=a[k]+d[k]*best;
    return best<=1;
}
bool GridRay(crew::voxel::BuildingKey key,const float* a,const float* b,float* away) {
    const House* const h=ByKey(key);
    float p[3];
    if(!h || !h->taken || !Meets(*h,a,b,p))return false;
    *away=Apart(a,p);return true;
}
bool Torn(crew::voxel::BuildingKey key,const float* a,const float* b) {
    const House* const h=ByKey(key);
    float p[3];
    if(!h || !h->taken || !Meets(*h,a,b,p))return false;
    for(const Extent& e:h->holes) {
        bool in=true,edge=false;
        for(int k=0;k<3;++k){in=in && p[k]>=e.low[k]-0.01f && p[k]<=e.high[k]+0.01f;edge=edge || std::fabs(p[k]-e.low[k])<0.01f || std::fabs(p[k]-e.high[k])<0.01f;}
        if(in && edge)return true;
    }
    return false;
}
bool Fallen(std::uint32_t id) { const std::uint32_t i=id&0xFFFFFFu;return i<many && fell[i]; }
bool FallenTorn(std::uint32_t id,const float*,const float*) { return Fallen(id); }
double DrawMs() { return 0.1; }
bool Stands(crew::voxel::BuildingKey key) { const House* const h=ByKey(key);return h && h->taken; }
int Working(unsigned long*,int) { return 0; }
void Heard(char* out,int size) { std::snprintf(out,static_cast<std::size_t>(size),"word=on began=1"); }
int Resolve() {
    api.player=&Player;api.camera=&Camera;api.cameraOff=&CameraOff;api.warp=&Warp;api.blast=&Blast;api.totals=&Total;api.voxelRay=&GridRay;api.voxelTorn=&Torn;
    api.voxelFallen=&Fallen;api.voxelFallenTorn=&FallenTorn;api.voxelDrawMs=&DrawMs;api.voxelStands=&Stands;api.voxelWorking=&Working;api.targetOf=&TargetOf;api.setVelocity=&SetVelocity;api.voxelHeard=&Heard;
    return static_cast<int>(std::size(kSymbols));
}

// ---- The game's ----
void* __fastcall Owner(std::uint32_t id) { const std::uint32_t i=id&0xFFFFFFu;return i && i<many ? owners[i] : nullptr; }
int __fastcall In(const void*,std::uint32_t id) { const std::uint32_t i=id&0xFFFFFFu;return i<many && Live(BodyAt(i),i); }
void __fastcall Reset(void* hits) { Put(hits,0x0C,std::int32_t{0}); }
void __fastcall Ray(void*,void* hits,const void* in) {
    const float* const a=static_cast<const float*>(in);
    const float d[3]={a[4]-a[0],a[5]-a[1],a[6]-a[2]};
    const std::uint32_t layer=At<std::uint32_t>(in,0x20)&31u;
    float best=2;std::uint32_t met=0;
    if(layer==kRayMap && a[1]>foot && a[5]<foot)best=(foot-a[1])/d[1];
    for(std::uint32_t i=1;i<many;++i) {
        const Byte* const b=BodyAt(i);
        if(!Live(b,i) || i==(himself&0xFFFFFFu))continue;
        if(layer!=crew::voxel::kFallenLayer && FilterOf(b)!=crew::voxel::kStandingLayer)continue;     // the falling one's layer meets both, the others only walls
        const auto* const m=reinterpret_cast<const float*>(b);
        float o[3],w[3];
        Into(m,a,o);Turned(m,d,w);
        const float f=Enters(ShapeOf(b)->box,o,w,1);
        if(f>=0 && f<best){best=f;met=At<std::uint32_t>(b,0x50);}
    }
    if(best>1)return;
    Put(hits,0x0C,std::int32_t{1});Put(hits,0x50,best);Put(hits,0x78,met);
    for(std::size_t k=0;k<3;++k)Put(hits,0x30+4*k,a[k]+d[k]*best);
}
std::uint64_t __fastcall Damage(Byte* object,Byte* info,void*,void*) {
    for(House* const h:houses)if(h->object==object && !h->voxels && At<float>(info,0x50)>=5000 && ++h->told==3){h->boxes.clear();Build(*h);}
    return 0;
}
std::uint64_t __fastcall Unasked(void*,void*,void*,void*) { return 0; }
void __fastcall WorldStep(void*) {
    ++tick;
    Walk();
    for(House* const h:houses) {
        if(h->hitAt && tick>=h->hitAt+kTakes && !h->razed)h->taken=true;
        if(h->taken && !h->waiting.empty() && !h->boxes.empty()) {
            for(const Extent& e:h->waiting)Carve(*h,e);
            h->waiting.clear();
            if(h->blows>=6)Collapse(*h);else Build(*h);
        }
        Fall(*h);
        if(tick!=kRazedAt || h->razed)continue;
        if(h->record==cityBuildings[kRazedBroken].record){h->razed=true;Collapse(*h);}
        if(h->record==cityBuildings[kRazedWhole].record){h->razed=true;h->boxes.clear();Build(*h);}
    }
}
HRESULT STDMETHODCALLTYPE GetDevice(void*,REFIID id,void** out) { return device->QueryInterface(id,out); }
HRESULT STDMETHODCALLTYPE Present(void*,UINT,UINT) { return S_OK; }

// ---- A picture's depth: the same boxes, the ground, and a tree at the first building's side that nobody ever meets, and that the wind moves ----
void Film() {
    float f[3],r[3],u[3];
    for(int k=0;k<3;++k)f[k]=at_[k]-eye_[k];
    float n=std::sqrt(Dot(f,f));
    for(float& v:f)v/=n;
    n=std::hypot(f[0],f[2]);
    r[0]=f[2]/n;r[1]=0;r[2]=-f[0]/n;
    for(int k=0;k<3;++k)u[k]=f[(k+1)%3]*r[(k+2)%3]-f[(k+2)%3]*r[(k+1)%3];
    const float t=0.6f,wide=t*kWide/kTall,zn=0.5f,zf=3000,scale=zf/(zf-zn);
    float v[16]{},p[16]{};
    for(int k=0;k<3;++k){v[4*k]=r[k];v[4*k+1]=u[k];v[4*k+2]=f[k];}
    v[12]=-Dot(eye_,r);v[13]=-Dot(eye_,u);v[14]=-Dot(eye_,f);v[15]=1;
    p[0]=1/wide;p[5]=1/t;p[10]=scale;p[11]=1;p[14]=-zn*scale;
    std::memcpy(view+0x20,v,64);std::memcpy(view+0x60,p,64);

    std::vector<std::pair<Extent,const float*>> things;
    for(std::uint32_t i=1;i<many;++i)if(const Byte* const b=BodyAt(i);Live(b,i) && i!=(himself&0xFFFFFFu))things.push_back({ShapeOf(b)->box,reinterpret_cast<const float*>(b)});
    Extent tree;                                 // half a metre off the wall that is looked at, whichever that is: one before each
    const CityBuilding& c=cityBuildings[kHoled];
    const float wind=tick%7>3 ? 0.15f : -0.15f;
    for(const int a:{0,2})for(const int side:{-1,1}) {
        tree=Extent{};
        const float face=side<0 ? c.low[a]-0.5f : c.high[a]+0.5f;
        float lo[3]={-1+wind,1,-1+wind},hi[3]={1+wind,6,1+wind};
        lo[a]=std::min(face,face+0.3f*static_cast<float>(side));hi[a]=std::max(face,face+0.3f*static_cast<float>(side));
        tree.Add(lo,hi);
        for(const House* const h:houses)if(h->record==c.record)things.push_back({tree,Frame(*h)});
    }
    D3D11_MAPPED_SUBRESOURCE m{};
    if(FAILED(context->Map(sheet,0,D3D11_MAP_WRITE,0,&m))){std::printf("SIM no picture\n");std::exit(3);}
    for(int y=0;y<kTall;++y)for(int x=0;x<kWide;++x) {
        const float a=((static_cast<float>(x)+0.5f)/kWide*2-1)*wide,b=(1-(static_cast<float>(y)+0.5f)/kTall*2)*t;
        float d[3],best=zf;
        for(int k=0;k<3;++k)d[k]=f[k]+r[k]*a+u[k]*b;      // one along `f`: how far along it is the depth
        if(d[1]<0)best=std::min(best,(foot-eye_[1])/d[1]);
        for(const auto& [box,frame]:things) {
            float o[3],w[3];
            Into(frame,eye_,o);Turned(frame,d,w);
            const float s=Enters(box,o,w,best);
            if(s>0)best=std::min(best,s);
        }
        const float z=best>=zf ? 1.0f : scale-zn*scale/best;
        std::memcpy(static_cast<Byte*>(m.pData)+static_cast<std::size_t>(y)*m.RowPitch+static_cast<std::size_t>(x)*4,&z,4);
    }
    context->Unmap(sheet,0);
    context->CopyResource(picture,sheet);
}
void Frame() {
    now=now+kFrameMs;
    if(filmed && depthIs==1) {
        Film();
        reinterpret_cast<void(__fastcall*)(void*,void*,void*)>(image+kViewEndCall-4)(nullptr,native,view);
    }
    if(reinterpret_cast<void*>(At<void**>(chainObject)[8])!=reinterpret_cast<void*>(&Present))
        reinterpret_cast<PresentFn>(chainTable[8])(reinterpret_cast<IDXGISwapChain*>(chainObject),0,0);
}

// ---- The image ----
void Call(unsigned at,unsigned to) noexcept { image[at]=0xE8;Put(image+at,1,static_cast<std::int32_t>(to-at-5)); }
template<class F> void Instead(unsigned at,F* f) noexcept {
    const Byte jump[2]={0x48,0xB8},go[2]={0xFF,0xE0};
    std::memcpy(image+at,jump,2);Put(image+at,2,f);std::memcpy(image+at+10,go,2);
}
Byte* Image() {
    constexpr std::size_t kSize=0x22CE000;
    auto* const p=static_cast<Byte*>(VirtualAlloc(nullptr,kSize,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    if(!p)return nullptr;
    image=p;
    IMAGE_DOS_HEADER dos{};dos.e_magic=IMAGE_DOS_SIGNATURE;dos.e_lfanew=0x100;
    IMAGE_NT_HEADERS64 pe{};pe.Signature=IMAGE_NT_SIGNATURE;pe.FileHeader.TimeDateStamp=0x678CCB46;
    std::memcpy(p,&dos,sizeof(dos));std::memcpy(p+0x100,&pe,sizeof(pe));
    for(const Print& x:kPrints)std::memcpy(p+x.at,x.bytes,x.size);
    for(const unsigned c:kDrawCalls)Call(c,kDraw);
    for(const unsigned c:kStepCalls)Call(c,kStep);
    Call(kMeshCall,kMesh);Call(kViewEndCall,kViewEnd);
    constexpr Byte before[4]={0x48,0x83,0xEC,0x28},after[5]={0x48,0x83,0xC4,0x28,0xC3};
    std::memcpy(p+kViewEndCall-4,before,4);std::memcpy(p+kViewEndCall+5,after,5);p[kViewEnd]=0xC3;
    Put(p,kWorldStepSlot,&WorldStep);Put(p,kUnitSlot,&Unasked);Put(p,kSetProperties,&Unasked);
    for(std::size_t s=0;s<24;++s)Put(p,kStructureTable+8*s,s==13 ? reinterpret_cast<void*>(&Damage) : reinterpret_cast<void*>(&Unasked));
    static Byte table[0x300]{};
    Put(table,0x100+0x18,&BoxOf);Put(p,kAabbTable,static_cast<const void*>(table));
    Put(p,kSystem,static_cast<void*>(game));Put(game,0x68,static_cast<void*>(world));
    static Byte wrapper[16]{},layers[0x100]{};       // which layers meet: a wall and him
    Put(p,kGroupWrapper,static_cast<void*>(wrapper));Put(wrapper,8,static_cast<void*>(layers));
    Put(layers,0x24+4*(crew::voxel::kStandingLayer&31u),std::uint32_t{1}<<kHisLayer);
    readerTable[0x70/8]=reinterpret_cast<void*>(&In);
    Put(world,0x20,static_cast<void*>(readerTable));Put(world+0x20,0x158,static_cast<void*>(motion));
    chainTable[7]=reinterpret_cast<void*>(&GetDevice);chainTable[8]=reinterpret_cast<void*>(&Present);
    Put(p,kRenderer+kSwapChain,static_cast<void*>(chainObject));
    // Its sun: the way the light goes, its colour, the ambient's (docs/re/gpufx-re.md)
    constexpr float light[12]={0.48f,-0.8f,0.36f,0, 3,3,3,0, 0.5f,0.5f,0.5f,0};
    std::memcpy(game+0xB40,light,sizeof(light));
    return p;
}
bool Screen() {
    if(FAILED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context)))return false;
    D3D11_TEXTURE2D_DESC d{};
    d.Width=kWide;d.Height=kTall;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_R32_TYPELESS;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_DEPTH_STENCIL;
    if(FAILED(device->CreateTexture2D(&d,nullptr,&picture)))return false;
    d.BindFlags=0;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    if(FAILED(device->CreateTexture2D(&d,nullptr,&sheet)))return false;
    D3D11_DEPTH_STENCIL_VIEW_DESC v{};v.Format=DXGI_FORMAT_D32_FLOAT;v.ViewDimension=D3D11_DSV_DIMENSION_TEXTURE2D;
    if(FAILED(device->CreateDepthStencilView(picture,&v,&target)))return false;
    const D3D11_VIEWPORT port{0,0,kWide,kTall,0,1};
    context->OMSetRenderTargets(0,nullptr,target);context->RSSetViewports(1,&port);
    Put(native,8,context);
    const D3D11_QUERY_DESC q{D3D11_QUERY_EVENT,0};
    return SUCCEEDED(device->CreateQuery(&q,&frameDone));
}
// The ticks here are no time that passes: what a frame gave the device is done before the next, however busy the machine is.
void Drawn() {
    BOOL done=FALSE;
    context->End(frameDone);
    while(context->GetData(frameDone,&done,sizeof(done),0)==S_FALSE)SwitchToThread();
}
bool Town(const char* dir,bool shorter) {
    std::ifstream in(std::filesystem::path(dir)/"world.txt");
    std::string line;
    while(std::getline(in,line)) {
        std::istringstream s(line);
        std::string first;
        s>>first;
        if(first=="player") {
            float p[3]{};
            s>>p[0]>>p[1]>>p[2];
            foot=p[1];p[1]+=0.05f;std::memcpy(person+0x90,p,12);
            static House him;
            him.object[0x60]=0;
            const float still[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
            std::memcpy(him.object+0x60,still,64);
            himself=Add(him,{{-kHalf,0,-kHalf},{kHalf,kTallAs,kHalf}},true);
            owners[himself&0xFFFFFFu]=person;fell[himself&0xFFFFFFu]=false;
            Put(bodies+std::size_t{himself&0xFFFFFFu}*kBodyStride,0x8C,kHisLayer);
            return bool(s);
        }
        auto* const h=new House;
        int n=0,some=0;
        float m[16]{};m[15]=1;
        h->record=std::stoi(first);
        s>>some>>m[12]>>m[13]>>m[14];
        for(int r=0;r<3;++r)for(int k=0;k<3;++k)s>>m[4*r+k];
        s>>n;
        for(int i=0;i<n;++i){Extent e;for(float& v:e.low)s>>v;for(float& v:e.high)s>>v;if(!noRail || e.high[2]-e.low[2]>0.1f)h->boxes.push_back(e);}
        if(!s)return false;
        h->voxels=some!=0;
        std::memcpy(h->object+0x60,m,64);           // its place is the last row: +0x90
        Put(h->object,0,static_cast<const void*>(image+kStructureTable));Put(h->object,0x190,static_cast<const void*>(preload));Put(h->object,0x1A8,std::int32_t{h->record});
        if(shorter && houses.empty()){delete h;shorter=false;continue;}
        houses.push_back(h);
        Build(*h);
    }
    return false;
}
void Says(const char* format,...) noexcept {
    char line[600];
    va_list args;va_start(args,format);std::vsnprintf(line,sizeof(line),format,args);va_end(args);
    std::printf("%s\n",line);
    if(!std::strncmp(line,"VXPROBE shot ",13))acks.emplace_back(std::string("ack ")+(line+13));
}
int Run(const char* dir,const char* how) {
    noPlayer=!std::strcmp(how,"noplayer");noRail=!std::strcmp(how,"norail");
    clock_=+[]() noexcept -> double { return now; };resolve=&Resolve;
    store.resize(kMost*kBodyStride+16);
    bodies=reinterpret_cast<Byte*>((reinterpret_cast<std::uintptr_t>(store.data())+15)&~std::uintptr_t{15});
    owners.assign(kMost,nullptr);fell.assign(kMost,false);
    Byte* const p=Image();
    Put(world+0x20,0x18,static_cast<void*>(bodies));
    if(!p || !Screen() || !Town(dir,!std::strcmp(how,"short"))){std::printf("SIM not set up\n");return 3;}
    const std::string start_=std::string("start out=")+dir+" mode=city";
    if(!VoxelProbeCommand(p,&Says,nullptr,start_.c_str()))return 1;
    Instead(kBodyToObject,&Owner);Instead(kCastRay,&Ray);Instead(kHitReset,&Reset);      // PrintsMatch has seen the real ones' first bytes
    FlushInstructionCache(GetCurrentProcess(),p,0x22CE000);
    for(unsigned i=0;i<60*60*20 && stage!=Stage::over;++i) {
        At<WorldStepFn>(p,kWorldStepSlot)(nullptr);
        Frame();Drawn();Frame();Drawn();
        VoxelProbeTick();
        for(const std::string& a:acks)VoxelProbeCommand(p,&Says,nullptr,a.c_str());
        acks.clear();
    }
    std::printf("SIM ticks=%u bodies=%u over=%d\n",tick,many,stage==Stage::over);
    return stage==Stage::over ? 0 : 2;
}
}  // namespace sim
}  // namespace
}  // namespace autopilot

int main(int argc,char** argv) {
    if(argc<2)return 3;
    std::setvbuf(stdout,nullptr,_IONBF,0);       // one that hangs has said how far it got
    return autopilot::sim::Run(argv[1],argc>2 ? argv[2] : "");
}
