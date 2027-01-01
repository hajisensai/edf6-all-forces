// What the recording draws of a model is its bone records' world matrices (rec+0xB0) as the step left them: slot 3 of
// each object in System +0x428 (the loop 0x1197950) calls 0x6C06A0(model), which copies them to the draw pose
// (0x1100F10) when [model+0x31C] & 1. So the step's end holds them already; the step's last call (0x11996B3 ->
// 0x1193D50, which also ends the +0x370 jobs) is where they are read (snapshot_probe.cpp).
//
// Which models an object has is known only to its class's slot 3: `lea rcx,[obj+off]`, a pointer in the object, an array
// (68 callers of 0x6C06A0). It is learnt from the recording: SyncPose tells (object, skeleton), and per vtable the place
// is kept as an offset, or as a pointer field and an offset. Slot 3 0x470CE0 (the humanoids: a pointer and an array of
// parts) is written out. A class is captured from the step after its first recording.
//
// Three classes write their root just before the copy, in slot 3 (0x1100B90): the records at the step's end are not what
// is drawn. The same root is put on a copy of the records and carried down with the same arithmetic (kRerooted).
//
// New objects wait in System +0x3B0 until the next frame's 0x1195F20 lists them: they are drawn by the recording after
// this step, so they are read too. Those marked deleted (+0x18 bit 2) are not.
#include "snapshot_capture.h"
#include "boarding_rig.h"
#include "edf_layout.h"
#include "native_bone_record.h"
#include "objref.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene_object.h"
#include "worker_pool.h"
#include <cfloat>
#include <cmath>
#include <cstring>
#include <memory>

namespace crew::snapshot {
namespace {
using Bytes=const unsigned char*;
constexpr std::size_t kList=0x428,kListCount=0x438,kPending=0x3B0,kPendingCount=0x3B8,kTick=0xCE0,kViewports=0x4D8,
                      kViewportStride=0x188;
constexpr std::size_t kInst=0xA0,kDrawBits=0x31C,kRecords=0x10,kBoneCount=0x20,kPose=0x30;
constexpr std::size_t kBoneStride=native_bones::kStride,kBoneWorld=native_bones::kWorld;
constexpr std::size_t kCamWorld=0x220,kCamFov=0x24;
constexpr unsigned kMostBones=256,kMostObjects=65536;
constexpr float kCutMove=10.f,kCutTurn=1.f;      // in one step, as frame_rate_objects.cpp's

constexpr unsigned kHumanoid=0x470CE0;           // slot 3: 0x6C06A0([obj+0xA70]), then 0x499480(obj+0x6C0)'s array
constexpr std::size_t kHumanoidModel=0xA70,kParts=0x6C8,kPartCount=0x6D8,kPartStride=0x710;
constexpr unsigned kHumanoids[]={kHumanoid,0x444E10};
struct Rerooted { unsigned slot3; std::uint32_t skeleton,root,scale; };   // scale: the axes' factor, 0 none
constexpr Rerooted kRerooted[]={{0x2915B0,0xFB0,0x60,0xF04},{0x29F720,0xF50,0x60,0xEA4},{0x37CA10,0x1200,0x860,0}};

// A model of the class: at obj+add, or at [obj+field]+add.
struct Place { std::uint32_t field,add; bool pointer; };
constexpr int kMostPlaces=12;
constexpr std::size_t kEmbedded=0x4000,kFields=0x2400,kNear=0x40;
struct Class {
    const void* vtable=nullptr;
    const Rerooted* rerooted=nullptr;
    bool humanoid=false;
    int places=0;
    Place place[kMostPlaces]{};
};
std::vector<Class> classes;
edf::HashIndex<const void*> classIndex;
const void* modelVtables[8]{};                   // AnimationModel's and what derives from it, as the recording showed them
int modelKinds=0;

struct Synced { Bytes owner,skeleton; bool taught; };
std::vector<Synced> synced;

struct Found {
    Bytes object;
    unsigned char* control;
    const Class* cls;
    std::uint32_t models,bones,firstRow,firstBone;
    ObjId id;
    bool fresh;
};
std::vector<Bytes> objects;
std::vector<Found> found;
struct Source {
    Bytes object,control,instance,records;
    float* pose;
    ObjId id;
    std::uint32_t part;
};
// Owner-only side table. Its identities die at the next capture.
std::vector<Source> skeletons;
edf::HashIndex<const void*> listedOwners,recordedInstances;
struct Last { float pos[3],up[3],ahead[3]; std::uint32_t generation=0; };
std::vector<Last> lasts;                         // by slot: the first model's root a step ago
void Hold(void* control) noexcept { objref::Retain(control); }
void Drop(void* control) noexcept { __try { objref::Release(control); } __except(EXCEPTION_EXECUTE_HANDLER) {} }
ObjectIds& Ids() noexcept { static ObjectIds& ids=*new ObjectIds(&Hold,&Drop);return ids; }

double origin[3]{};
unsigned originMoves=0,capturedMoves=0;
std::uint64_t capturedTick=~std::uint64_t{0};
void TrackOrigin() noexcept {
    // The game thread registers once, on the first real capture only.
    // In particular, loading the DLL with the probe off installs no hook.
    static OriginShiftHook originShift([](const float* off) noexcept {
        for(int i=0;i<3;++i)origin[i]-=off[i];
        ++originMoves;
        for(auto& l:lasts)AddOffset(l.pos,off);
    });
}

struct Odd { const void* vtable; std::uint32_t place; unsigned wrong,missing; Bytes object; int bone; float drawn,captured; };
std::vector<Odd> odds;

bool ModelVtable(const void* vt) noexcept {
    for(int i=0;i<modelKinds;++i)if(modelVtables[i]==vt)return true;
    return false;
}
bool Drawn(Bytes model) noexcept {
    if(!model || !ModelVtable(At<const void*>(model,0)) || !(model[kDrawBits]&1))return false;
    const auto bones=At<std::uint64_t>(model+kInst,kBoneCount);
    return bones && bones<=kMostBones && At<Bytes>(model+kInst,kRecords);
}
Bytes At_(Bytes object,const Place& p) noexcept {
    if(!p.pointer)return object+p.add;
    const auto to=At<Bytes>(object,p.field);
    return to ? to+p.add : nullptr;
}
// Each model of the object the recording would copy, once, in a fixed order.
template<class F> void Models(Bytes object,const Class& c,F each) noexcept {
    std::uint32_t n=0;
    if(c.humanoid) {
        const auto body=At<Bytes>(object,kHumanoidModel);
        const auto parts=At<Bytes>(object,kParts);
        const auto count=At<std::uint64_t>(object,kPartCount);
        // The body may be one of the parts: once, in the array's turn.
        if(!(parts && count<=128 && body>=parts && body<parts+count*kPartStride) && Drawn(body))each(n++,body,0u);
        if(parts && count<=128)for(std::uint64_t i=0;i<count;++i)
            if(Drawn(parts+i*kPartStride))each(n++,parts+i*kPartStride,1u+static_cast<std::uint32_t>(i%8));
    }
    Bytes seen[kMostPlaces];
    int known=0;
    for(int i=0;i<c.places;++i) {
        const auto model=At_(object,c.place[i]);
        if(!Drawn(model))continue;
        bool twice=false;
        for(int k=0;k<known;++k)twice|=seen[k]==model;
        if(twice)continue;
        seen[known++]=model;
        each(n++,model,static_cast<std::uint32_t>(i));
    }
}

Class& ClassOf(Bytes object) {
    const auto* vt=At<const void*>(object,0);
    const int at=classIndex.Find(vt);
    if(at>=0)return classes[static_cast<std::size_t>(at)];
    Class c;
    c.vtable=vt;
    const auto slot3=static_cast<unsigned>(At<Bytes>(vt,0x18)-image);
    for(const auto h:kHumanoids)c.humanoid|=slot3==h;
    for(const auto& r:kRerooted)if(r.slot3==slot3)c.rerooted=&r;
    classIndex.Set(vt,static_cast<int>(classes.size()));
    classes.push_back(c);
    return classes.back();
}
// True: something new was learnt, the capture before could not have had this model.
bool Learn(Bytes owner,Bytes model) {
    const auto* vt=At<const void*>(model,0);
    bool taught=false;
    if(!ModelVtable(vt)) {
        if(modelKinds==static_cast<int>(std::size(modelVtables)))return false;
        modelVtables[modelKinds++]=vt;
        taught=true;
    }
    const auto known=classes.size();
    auto& c=ClassOf(owner);
    taught|=classes.size()!=known;
    if(c.humanoid) {
        const auto parts=At<Bytes>(owner,kParts);
        if(model==At<Bytes>(owner,kHumanoidModel) || (parts && model>=parts && model<parts+At<std::uint64_t>(owner,kPartCount)*kPartStride))return taught;
    }
    for(int i=0;i<c.places;++i)if(At_(owner,c.place[i])==model)return taught;
    if(c.places==kMostPlaces)return false;
    // Inside the object: the offset. Otherwise a pointer in the object to it or to what it stands in.
    if(model>owner && model<owner+kEmbedded) {
        c.place[c.places++]={0,static_cast<std::uint32_t>(model-owner),false};
        return true;
    }
    __try {
        for(std::uint32_t f=0x38;f<kFields;f+=8) {
            const auto to=At<Bytes>(owner,f);
            if(to && to<=model && model<to+kNear) {
                c.place[c.places++]={f,static_cast<std::uint32_t>(model-to),true};
                return true;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}   // past the object's end: not found there
    return false;
}
// The recording copies this skeleton now (native_bone_update.cpp SyncPose), for the object whose slot 3 runs.
void __fastcall Heard(unsigned char* owner,unsigned char* skeleton) noexcept {
    if(!owner)return;
    const bool taught=Learn(owner,skeleton-kInst);
    synced.push_back({owner,skeleton,taught});   // reserved: Listen
}

void Read(void*,std::uint32_t begin,std::uint32_t end) noexcept {
    for(auto i=begin;i<end;++i) {
        auto& f=found[i];
        const auto object=objects[i];
        f={object,nullptr,nullptr,0,0,0,0,{},false};
        if(object[scene::kObjFlags]&scene::kObjDeleted)continue;
        const int at=classIndex.Find(At<const void*>(object,0));
        if(at<0)continue;
        const auto& c=classes[static_cast<std::size_t>(at)];
        if(!c.places && !c.humanoid)continue;
        auto* const control=At<unsigned char*>(object,kSelfCtrl);
        if(At<Bytes>(object,kSelf)!=object || !control || At<std::int32_t>(control,edf::kCtrlUses)<=0)continue;
        f.control=control;f.cls=&c;
        Models(object,c,[&](std::uint32_t,Bytes model,std::uint32_t) noexcept {
            ++f.models;
            f.bones+=static_cast<std::uint32_t>(At<std::uint64_t>(model+kInst,kBoneCount));
        });
    }
}

// The bones' worlds without their fourth column, their bounds; how many have another fourth column.
unsigned CopyBones(Bytes records,std::uint32_t count,BoneRow* out,float* centre,float& radius) noexcept {
    const __m128 fourth=_mm_setr_ps(0.f,0.f,0.f,1.f);
    __m128 low=_mm_set1_ps(FLT_MAX),high=_mm_set1_ps(-FLT_MAX);
    unsigned odd=0;
    for(std::uint32_t i=0;i<count;++i,records+=kBoneStride) {
        const auto* m=reinterpret_cast<const float*>(records+kBoneWorld);
        const __m128 r0=_mm_loadu_ps(m),r1=_mm_loadu_ps(m+4),r2=_mm_loadu_ps(m+8),r3=_mm_loadu_ps(m+12);
        _mm_storeu_ps(out[i].m,_mm_blend_ps(r0,_mm_shuffle_ps(r1,r1,0),8));
        _mm_storeu_ps(out[i].m+4,_mm_shuffle_ps(r1,r2,_MM_SHUFFLE(1,0,2,1)));
        _mm_storeu_ps(out[i].m+8,_mm_blend_ps(_mm_shuffle_ps(r3,r3,_MM_SHUFFLE(2,1,0,0)),_mm_shuffle_ps(r2,r2,2),1));
        const __m128 last=_mm_movehl_ps(_mm_unpackhi_ps(r2,r3),_mm_unpackhi_ps(r0,r1));   // r0w r1w r2w r3w
        odd+=_mm_movemask_ps(_mm_cmpneq_ps(last,fourth))!=0;
        low=_mm_min_ps(low,r3);high=_mm_max_ps(high,r3);
    }
    float a[4],b[4];
    _mm_storeu_ps(a,low);_mm_storeu_ps(b,high);
    float r=0;
    for(int i=0;i<3;++i){centre[i]=0.5f*(a[i]+b[i]);r+=(b[i]-a[i])*(b[i]-a[i]);}
    radius=0.5f*std::sqrt(r);
    return odd;
}

void Orientation(const float* m,RootRow& r) noexcept;
unsigned WriteBones(Bytes records,std::uint32_t count,BoneRow* out,RootRow& r) noexcept {
    Orientation(reinterpret_cast<const float*>(records+kBoneWorld),r);
    return CopyBones(records,count,out,r.centre,r.radius);
}
// Slot 3's root on a copy of the records, its children after it, as 0x1100B90 and 0x1100010 do it. Apart from Copy: the
// copy is 68 KB of stack.
__declspec(noinline) unsigned WriteRerooted(const Rerooted& r,Bytes object,Bytes records,std::uint32_t count,BoneRow* out,
                                            RootRow& row) noexcept {
    alignas(32) unsigned char copy[kMostBones*kBoneStride];
    std::memcpy(copy,records,count*kBoneStride);
    float m[16];
    std::memcpy(m,object+r.root,sizeof m);
    if(r.scale) {
        const float s=At<float>(object,r.scale);
        for(int axis=0;axis<3;++axis)for(int k=0;k<3;++k)m[axis*4+k]=s*m[axis*4+k];
    }
    std::memcpy(copy+kBoneWorld,m,sizeof m);
    const int first=At<int>(copy,0x14),after=At<int>(copy,0x20);
    if(first>=0) {
        const int end=after==-1 ? static_cast<int>(count) : after;
        if(end>first && static_cast<std::uint32_t>(end)<=count)native_bones::ApplyAvx(copy,first,end);
    }
    return WriteBones(copy,count,out,row);
}

void Orientation(const float* m,RootRow& r) noexcept {
    const float s=std::sqrt(m[0]*m[0]+m[1]*m[1]+m[2]*m[2]),k=s>1e-6f ? 1.f/s : 0.f;
    const float a=m[0]*k,b=m[1]*k,c=m[2]*k,d=m[4]*k,e=m[5]*k,f=m[6]*k,g=m[8]*k,h=m[9]*k,i=m[10]*k;
    float q[4];
    if(a+e+i>0){const float t=std::sqrt(1+a+e+i)*2;q[3]=t*.25f;q[0]=(f-h)/t;q[1]=(g-c)/t;q[2]=(b-d)/t;}
    else if(a>e && a>i){const float t=std::sqrt(1+a-e-i)*2;q[0]=t*.25f;q[3]=(f-h)/t;q[1]=(b+d)/t;q[2]=(g+c)/t;}
    else if(e>i){const float t=std::sqrt(1+e-a-i)*2;q[1]=t*.25f;q[3]=(g-c)/t;q[0]=(b+d)/t;q[2]=(f+h)/t;}
    else{const float t=std::sqrt(1+i-a-e)*2;q[2]=t*.25f;q[3]=(b-d)/t;q[0]=(g+c)/t;q[1]=(f+h)/t;}
    std::memcpy(r.rot,q,sizeof q);
    std::memcpy(r.pos,m+12,sizeof r.pos);
    r.scale=s;
}

struct Copying { RootRow* rows; BoneRow* bones; std::atomic<unsigned> odd{0},cut{0}; bool cutAll; };
void Copy(void* ctx,std::uint32_t begin,std::uint32_t end) noexcept {
    auto& to=*static_cast<Copying*>(ctx);
    unsigned odd=0,cuts=0;
    for(auto i=begin;i<end;++i) {
        const auto& f=found[i];
        if(!f.models)continue;
        std::uint32_t row=f.firstRow,bone=f.firstBone;
        const std::uint32_t kind=static_cast<std::uint32_t>(f.cls-classes.data())*16;
        Models(f.object,*f.cls,[&](std::uint32_t part,Bytes model,std::uint32_t place) noexcept {
            const auto skeleton=model+kInst;
            const auto records=At<Bytes>(skeleton,kRecords);
            const auto count=static_cast<std::uint32_t>(At<std::uint64_t>(skeleton,kBoneCount));
            auto& r=to.rows[row];
            r.id=f.id;r.flags=f.fresh ? kNew : 0u;
            r.part=static_cast<std::uint16_t>(part);r.parts=static_cast<std::uint16_t>(f.models);
            r.poseOffset=bone;r.poseCount=count;
            r.materialRow=0;r.meshRow=kind+(place&15);
            const auto* again=f.cls->rerooted;
            odd+=again && skeleton==f.object+again->skeleton ? WriteRerooted(*again,f.object,records,count,to.bones+bone,r)
                                                             : WriteBones(records,count,to.bones+bone,r);
            skeletons[row]={f.object,f.control,skeleton,records,At<float*>(skeleton,kPose),f.id,part};
            ++row;bone+=count;
        });
        // The object jumped: its first model's root, against a step ago.
        const auto* m=reinterpret_cast<const float*>(to.bones+f.firstBone);
        auto& last=lasts[f.id.slot];
        if(!f.fresh && last.generation==f.id.generation) {
            float moved=0,up=0,ahead=0,ups[2]{},aheads[2]{};   // each axis against its own length: a scale need not be even
            for(int k=0;k<3;++k) {
                const float d=m[9+k]-last.pos[k];
                moved+=d*d;up+=m[3+k]*last.up[k];ahead+=m[6+k]*last.ahead[k];
                ups[0]+=m[3+k]*m[3+k];ups[1]+=last.up[k]*last.up[k];
                aheads[0]+=m[6+k]*m[6+k];aheads[1]+=last.ahead[k]*last.ahead[k];
            }
            const float least=std::cos(kCutTurn);
            if(!(moved<=kCutMove*kCutMove) || up<least*std::sqrt(ups[0]*ups[1]) || ahead<least*std::sqrt(aheads[0]*aheads[1])) {
                for(std::uint32_t k=f.firstRow;k<row;++k)to.rows[k].flags|=kCut;
                ++cuts;
            }
        }
        std::memcpy(last.pos,m+9,12);std::memcpy(last.up,m+3,12);std::memcpy(last.ahead,m+6,12);
        last.generation=f.id.generation;
    }
    to.odd.fetch_add(odd,std::memory_order_relaxed);
    to.cut.fetch_add(cuts,std::memory_order_relaxed);
}

std::int64_t Now() noexcept { LARGE_INTEGER t;QueryPerformanceCounter(&t);return t.QuadPart; }

void Cameras(Bytes system,SnapshotWriter& w) {
    CameraRow rows[4];
    std::uint32_t n=0;
    for(std::uint32_t i=0;i<4;++i) {
        const auto* viewport=system+kViewports+i*kViewportStride;
        const auto camera=At<Bytes>(viewport,0),control=At<Bytes>(viewport,8);
        if(!camera || !control || At<std::int32_t>(control,edf::kCtrlUses)<=0)continue;
        auto& r=rows[n++];
        std::memcpy(r.world,camera+kCamWorld,sizeof r.world);
        r.fov=At<float>(camera,kCamFov);
        r.view=i;r.zNear=r.zFar=0.f;
    }
    if(auto* to=w.Reserve<CameraRow>(Section::Cameras,n))std::memcpy(to,rows,n*sizeof(CameraRow));
}

bool CaptureStep(std::int64_t moment,Captured& out) {
    const auto* const system=static_cast<Bytes>(scene::ObjectManager());
    if(!system)return false;
    const auto listed=At<std::uint64_t>(system,kListCount),pending=At<std::uint64_t>(system,kPendingCount);
    if(listed>kMostObjects || pending>kMostObjects)return false;
    const auto* const list=At<Bytes const*>(system,kList);
    objects.resize(static_cast<std::size_t>(listed+pending));
    if(listed)std::memcpy(objects.data(),list,static_cast<std::size_t>(listed)*sizeof(Bytes));
    std::size_t n=static_cast<std::size_t>(listed);
    if(pending) {
        const auto head=At<Bytes>(system,kPending);
        for(auto node=At<Bytes>(head,0);node!=head && n<objects.size();node=At<Bytes>(node,0))
            if(const auto o=At<Bytes>(node,0x10))objects[n++]=o;
    }
    objects.resize(n);
    found.resize(n);
    if(workers::ParallelFor(workers::Lane::Sim,static_cast<std::uint32_t>(n),48,&Read,nullptr))return false;
    out.read=Now();

    auto& ids=Ids();
    std::uint32_t rows=0,bones=0;
    for(auto& f:found) {
        if(!f.models)continue;
        f.id=ids.Take(f.object,f.control,f.fresh);
        f.firstRow=rows;f.firstBone=bones;
        rows+=f.models;bones+=f.bones;
        ++out.objects;out.fresh+=f.fresh;
    }
    ids.Sweep();
    if(lasts.size()<ids.Slots())lasts.resize(ids.Slots()+ids.Slots()/4+64);
    skeletons.resize(rows);
    out.numbered=Now();

    auto& main=Main();
    if(!main.Begin())return false;
    SnapshotWriter w(main);
    Copying to{};
    to.rows=w.Reserve<RootRow>(Section::Roots,rows);
    to.bones=w.Reserve<BoneRow>(Section::Poses,bones);
    Cameras(system,w);
    auto* clock=w.Reserve<EnvironmentRow>(Section::Environment,1);
    if(!to.rows || !to.bones || !clock){main.Abandon();return false;}
    // The application advances this clock at 1198E1C only when these
    // two masks have no bits in common. Keep the actual step's value.
    clock->shaderTime=At<float>(system,0xCE4);
    clock->paused=(At<std::uint32_t>(system,0xCD8)&At<std::uint32_t>(system,0xCDC))!=0;
    if(workers::ParallelFor(workers::Lane::Sim,static_cast<std::uint32_t>(n),12,&Copy,&to)){main.Abandon();return false;}
    SnapshotHeader h;
    h.tick=At<std::uint32_t>(system,kTick);
    h.qpc=moment;
    std::memcpy(h.origin,origin,sizeof origin);
    if(!main.Publish(h))return false;
    capturedTick=h.tick;capturedMoves=originMoves;
    out.models=rows;out.bones=bones;
    out.odd=to.odd.load();out.cut=to.cut.load();
    out.copied=Now();
    return true;
}
bool CaptureCaught(std::int64_t moment,Captured& out) {
    try { return CaptureStep(moment,out); } catch(const std::bad_alloc&) { return false; }
}

struct Check { std::uint32_t row,wrong; int bone; float drawn,captured; };
std::vector<Check> checks;
edf::HashIndex<const void*> rowOf;
struct Checking { const RootRow* rows; const BoneRow* bones; };
void CheckRows(void* ctx,std::uint32_t begin,std::uint32_t end) noexcept {
    const auto& c=*static_cast<Checking*>(ctx);
    for(auto i=begin;i<end;++i) {
        auto& k=checks[i];
        const int at=rowOf.Find(synced[i].skeleton);
        k={~0u,0,-1,0,0};
        if(at<0)continue;
        k.row=static_cast<std::uint32_t>(at);
        const auto& r=c.rows[at];
        const auto* drawn=At<const float*>(synced[i].skeleton,kPose);
        if(!drawn || At<std::uint64_t>(synced[i].skeleton,kBoneCount)!=r.poseCount){k.wrong=r.poseCount;continue;}
        for(std::uint32_t b=0;b<r.poseCount;++b) {
            const auto* a=drawn+b*16;
            const auto* s=c.bones[r.poseOffset+b].m;
            float whole[16]={s[0],s[1],s[2],0.f,s[3],s[4],s[5],0.f,s[6],s[7],s[8],0.f,s[9],s[10],s[11],1.f};
            if(!std::memcmp(a,whole,sizeof whole))continue;
            if(!k.wrong++) {
                k.bone=static_cast<int>(b);
                for(int e=0;e<16;++e)if(std::memcmp(a+e,whole+e,4)){k.drawn=a[e];k.captured=whole[e];break;}
            }
        }
    }
}
Odd& OddOf(const Synced& s) {
    const auto* vt=At<const void*>(s.owner,0);
    const auto off=static_cast<std::int64_t>(s.skeleton-kInst-s.owner);
    const auto place=off>0 && off<static_cast<std::int64_t>(kEmbedded) ? static_cast<std::uint32_t>(off) : ~0u;
    for(auto& o:odds)if(o.vtable==vt && o.place==place)return o;
    odds.push_back({vt,place,0,0,nullptr,-1,0,0});
    return odds.back();
}
void CompareStep(Compared& out) {
    const auto* const system=static_cast<Bytes>(scene::ObjectManager());
    if(!system || synced.empty() || At<std::uint32_t>(system,kTick)!=capturedTick)return;
    if(capturedMoves!=originMoves){out.moved=true;return;}
    const auto v=Main().Acquire(INT64_MAX);
    if(!v || v.cur->Header().tick!=capturedTick || v.cur->Rows(Section::Roots)!=skeletons.size())return;
    Checking c{v.cur->Data<RootRow>(Section::Roots),v.cur->Data<BoneRow>(Section::Poses)};
    if(!c.rows || !c.bones)return;
    rowOf.Clear();
    for(std::size_t i=0;i<skeletons.size();++i)rowOf.Set(skeletons[i].instance,static_cast<int>(i));
    checks.resize(synced.size());
    if(workers::ParallelFor(workers::Lane::Sim,static_cast<std::uint32_t>(synced.size()),16,&CheckRows,&c))return;
    out.ran=true;
    for(std::size_t i=0;i<synced.size();++i) {
        const auto& k=checks[i];
        const auto& s=synced[i];
        if(k.row==~0u && s.taught){++out.learnt;continue;}
        if(k.row==~0u){++out.missing;++OddOf(s).missing;continue;}
        if(k.wrong) {
            boardrig::Sample sample;
            if(boardrig::Get(s.skeleton,At<const void*>(s.skeleton,kRecords),sample)){++out.boarding;continue;}
            auto& o=OddOf(s);
            o.wrong+=k.wrong;o.object=s.owner;o.bone=k.bone;o.drawn=k.drawn;o.captured=k.captured;
        }
        ++out.models;out.bones+=c.rows[k.row].poseCount;out.wrong+=k.wrong;
    }
    const auto drawn=out.models+out.boarding;
    out.extra=skeletons.size()>drawn ? static_cast<unsigned>(skeletons.size())-drawn : 0;
}
void CompareCaught(Compared& out) { try { CompareStep(out); } catch(const std::bad_alloc&) {} }

// The class's RTTI name (".?AVGiantAnt@@"), read once for a line of the log.
void NameOf(const void* vtable,char (&out)[64]) noexcept {
    std::memcpy(out,"?",2);
    __try {
        const auto* locator=At<Bytes>(static_cast<Bytes>(vtable)-8,0);
        const auto* name=reinterpret_cast<const char*>(image+At<std::uint32_t>(locator,0xC)+0x10);
        int i=0;
        for(;i<63 && name[i];++i)out[i]=name[i];
        out[i]=0;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
bool Eligible(const Source& s,const RootRow& row) noexcept {
    if(s.id!=row.id || s.part!=row.part || !row.poseCount || row.poseCount>kMostBones ||
       !s.object || !s.control || !s.instance || !s.records || !s.pose || listedOwners.Find(s.object)<0)return false;
    const auto seen=recordedInstances.Find(s.instance);
    if(seen<0 || synced[static_cast<std::size_t>(seen)].owner!=s.object)return false;
    // Only now may we touch the current recording's owner and instance.
    // A reused address with a different control block is a different actor.
    if((s.object[scene::kObjFlags]&scene::kObjDeleted) || At<Bytes>(s.object,kSelf)!=s.object ||
       At<Bytes>(s.object,kSelfCtrl)!=s.control || At<std::int32_t>(s.control,edf::kCtrlUses)<=0 ||
       At<std::uint64_t>(s.instance,kBoneCount)!=row.poseCount || At<Bytes>(s.instance,kRecords)!=s.records ||
       At<float*>(s.instance,kPose)!=s.pose)return false;
    const auto dst=reinterpret_cast<std::uintptr_t>(s.pose);
    const auto rec=reinterpret_cast<std::uintptr_t>(s.records);
    const auto inst=reinterpret_cast<std::uintptr_t>(s.instance);
    const auto bytes=std::size_t(row.poseCount)*64;
    if((dst<rec ? rec-dst<bytes : dst-rec<std::size_t(row.poseCount)*kBoneStride) ||
       (dst<inst ? inst-dst<bytes : dst-inst<0xB1))return false;
    return Readable(s.pose,bytes,true);
}

bool CheckRecording(const Snapshot& cur,RecordedPose* out,std::size_t n) {
    const auto system=static_cast<Bytes>(scene::ObjectManager());
    const auto* rows=cur.Data<RootRow>(Section::Roots);
    if(!system || !rows || !out || n!=cur.Rows(Section::Roots) || n!=skeletons.size() ||
       capturedTick!=cur.Header().tick || At<std::uint32_t>(system,kTick)!=capturedTick ||
       capturedMoves!=originMoves)return false;
    const auto size=At<std::uint64_t>(system,kListCount);
    const auto* list=At<Bytes const*>(system,kList);
    if(size>kMostObjects || (size && !list))return false;
    listedOwners.Clear();
    for(std::size_t i=0;i<size;++i)if(list[i])listedOwners.Set(list[i],static_cast<int>(i));
    recordedInstances.Clear();
    for(std::size_t i=0;i<synced.size();++i) {
        const auto& entry=synced[i];
        const auto existing=recordedInstances.Find(entry.skeleton);
        if(existing==-1)recordedInstances.Set(entry.skeleton,static_cast<int>(i));
        else if(existing>=0 && synced[static_cast<std::size_t>(existing)].owner!=entry.owner)
            recordedInstances.Set(entry.skeleton,-2);  // ambiguous owner
    }
    for(std::size_t i=0;i<n;++i) {
        const auto& s=skeletons[i];
        out[i]={};
        if(Eligible(s,rows[i]))out[i]={s.object,s.control,s.instance,s.pose,s.id,s.part,rows[i].poseCount};
    }
    return true;
}
bool RecordingCaught(const Snapshot& cur,RecordedPose* out,std::size_t n) noexcept {
    try { return CheckRecording(cur,out,n); }
    catch(const std::bad_alloc&) { return false; }
}
void ForgetIds() { Ids().Clear(); }
}  // namespace

bool Listen(bool on) noexcept {
    if(!native_bones::record::history)return false;
    if(on) {
        try { synced.reserve(kMostObjects); } catch(const std::bad_alloc&) { return false; }
        synced.clear();
        TrackOrigin();
    }
    native_bones::record::heard=on ? &Heard : nullptr;
    return true;
}
const unsigned char* CaptureSystem() noexcept {
    return static_cast<Bytes>(scene::ObjectManager());
}
bool RecordedPoses(const Snapshot& cur,RecordedPose* rows,std::size_t n) noexcept {
    __try { return RecordingCaught(cur,rows,n); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void BeginRecord() noexcept { synced.clear(); }

bool Capture(std::int64_t moment,Captured& out) noexcept {
    out={};
    __try { if(CaptureCaught(moment,out))return true; }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
    Main().Abandon();
    return false;
}
void Compare(Compared& out) noexcept {
    out={};
    __try { CompareCaught(out); }
    __except(EXCEPTION_EXECUTE_HANDLER) { out={}; }
    Main().Release();
}
void Forget() noexcept {
    ForgetIds();
    Main().Clear();
    capturedTick=~std::uint64_t{0};
    synced.clear();skeletons.clear();objects.clear();found.clear();
    rowOf.Clear();listedOwners.Clear();recordedInstances.Clear();
}
void LogFindings(const char* stage) noexcept {
    for(const auto& o:odds) {
        char name[64];
        NameOf(o.vtable,name);
        Log("SNAPSHOT %s finding %s model +0x%X: wrong bones %u, missing models %u; last wrong %p bone %d drawn %.9g captured %.9g",
            stage,name,o.place,o.wrong,o.missing,o.object,o.bone,static_cast<double>(o.drawn),static_cast<double>(o.captured));
    }
    odds.clear();
}
}  // namespace crew::snapshot
