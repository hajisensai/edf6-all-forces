// The measurement (measure.h). A sampled view is taken whole: every mesh draw gets the key a rewritten chain would sort by,
// computed before the game draws it and checked against what the game then bound. The draws themselves are the game's.
#include "measure.h"
#include "material_key.h"
#include "measure_logic.h"
#include "../config.h"
#include "../edf_layout.h"
#include "../frame_material_redirect.h"
#include "../frame_pacing.h"
#include "../memory.h"
#include "../native_bone_update.h"
#include "../perf_probe.h"
#include "../plugin_log.h"
#include <d3d11shader.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <memory>
#include <unordered_map>
#include <utility>

namespace crew::scenedraw {
namespace {
using edf::At;
using MeshFn=void(__fastcall*)(unsigned char*,unsigned char*,int,std::uint8_t,void*);
using ModelFn=void(__fastcall*)(void*,void*,int,void*,void*,std::uint8_t);
using RefFn=void(__fastcall*)(void*,void*,int,int,std::uint8_t,void*);
using GroupFn=void(__fastcall*)(void*,void*,int,void*,void*,int);
using PoseFn=void*(__fastcall*)(void*,void*,int,int,const void*);
using SubmitFn=void(__fastcall*)(void*,void*,int);
using FrameFn=void(__fastcall*)(void*);

constexpr unsigned kMesh=0x10FF4E0,kModel=0x1104100,kReference=0x10FF620,kPoses=0x1116A10,kGroup=0x175BF0;
constexpr unsigned kMeshCalls[]={0x1103FD1,0x6C30CB};   // the second is the animation model's own translucent path
constexpr unsigned kModelCalls[]={0x6BFA9B,0x6BFAD7,0x6BFAFA,0x6BFB6B,0x6C2C68};
constexpr unsigned kGroupCalls[]={0x175039,0x175F44};   // voxel_render.cpp holds both: chained over it
constexpr unsigned kReferenceCall=0x175E60,kPosesCall=0x175D83;
constexpr unsigned kPoseBytes=0x20;
constexpr unsigned kState=0x7C,kStateEnd=0x1F8,kVsB0=kConstants.Offset(0,0);
constexpr unsigned kCycle=47,kTake=6;
constexpr ULONGLONG kPeriodMs=5000;

struct MapStats { std::uint64_t groups=0,instances=0,meshes=0,bytes=0,sameView=0,sameFrame=0,lastFrame=0; };
struct ShaderSlots {
    std::vector<unsigned> used;
    bool valid=false;
    // 0x1146A63 retains a bytecode vector in the same 0xB8 record that 0x114534A uses for the shader.
    bool Read(const unsigned char* record,unsigned stage) {
        const auto* bytes=At<const unsigned char*>(record,0x20);
        const auto size=At<std::size_t>(record,0x30);
        if(size<32 || !Readable(bytes,size) || std::memcmp(bytes,"DXBC",4) || At<unsigned>(bytes,24)!=size)return false;
        Microsoft::WRL::ComPtr<ID3D11ShaderReflection> reflection;
        if(FAILED(D3DReflect(bytes,size,IID_PPV_ARGS(&reflection))))return false;
        D3D11_SHADER_DESC desc{};
        if(FAILED(reflection->GetDesc(&desc)))return false;
        for(unsigned i=0;i<desc.BoundResources;++i) {
            D3D11_SHADER_INPUT_BIND_DESC binding{};
            if(FAILED(reflection->GetResourceBindingDesc(i,&binding)))return false;
            Table table{};
            switch(binding.Type) {
            case D3D_SIT_CBUFFER: table=kConstants;break;
            case D3D_SIT_SAMPLER: table=kSamplers;break;
            case D3D_SIT_TBUFFER: case D3D_SIT_TEXTURE: case D3D_SIT_STRUCTURED: case D3D_SIT_BYTEADDRESS:
                table=kResources;break;
            default: return false;
            }
            if(binding.BindPoint>=table.width || binding.BindCount>table.width-binding.BindPoint)return false;
            for(unsigned j=0;j<binding.BindCount;++j)used.push_back(table.Offset(stage,binding.BindPoint+j));
        }
        return true;
    }
};
struct Sampler {
    Tally tally;
    std::vector<DrawNote> notes,work;
    std::unordered_map<std::uint64_t,std::uint64_t> states;
    std::unordered_map<const void*,ShaderSlots> shaders;
    PoseHistory poses;
    SceneStats stats;
    WriteCount writes[kPasses],mark;
    MapStats map[kPasses];
    std::uint64_t odd[4]{};                  // by KeyResult; [0]: the game draws nothing either
    std::uint64_t wrong=0,skinnedDraws=0,views=0;
    std::uint64_t split[kPasses]{},unknown[kPasses]{},frameWrites[kPasses]{};
    unsigned view=0,depth=0;
    std::uint64_t unique=0;
    ULONGLONG since=0;
};
std::unique_ptr<Sampler> sampler;            // the thread that runs the world views owns it
thread_local bool inView=false,inModel=false;
std::atomic<bool> sampling{false};
std::atomic<std::uint64_t> otherThread{0};
MeshFn nextMesh[std::size(kMeshCalls)]{};
ModelFn nextModel[std::size(kModelCalls)]{};
RefFn nextReference=nullptr;
PoseFn nextPoses=nullptr;
GroupFn nextGroup[std::size(kGroupCalls)]{};
SubmitFn nextSubmit=nullptr;
FrameFn nextFrame=nullptr;
std::atomic<std::uint64_t> renderFrame{0};

// The main loop has drained the render queue here. A simulation step can occur zero or several times per frame.
void __fastcall FrameHook(void* world) {
    renderFrame.fetch_add(1,std::memory_order_release);
    nextFrame(world);
}
void __fastcall SubmitHook(void* world,void* object,int pass) {
    if(!tally)return nextSubmit(world,object,pass);
    const auto before=sampler->notes.size();
    nextSubmit(world,object,pass);
    tally->Submitted(before,sampler->notes.size());
}

bool Sampled() noexcept {
    if(tally)return true;
    if(sampling.load(std::memory_order_relaxed))otherThread.fetch_add(1,std::memory_order_relaxed);
    return false;
}
void AddWrites(WriteCount& into,const WriteCount& now,const WriteCount& then,unsigned first,unsigned end) noexcept {
    for(unsigned i=first;i<end;++i) {
        into.requests[i]+=now.requests[i]-then.requests[i];
        into.same[i]+=now.same[i]-then.same[i];
        into.bytes[i]+=now.bytes[i]-then.bytes[i];
    }
}

// Keep the per-draw shadow table and its stack probes out of the control arm.
template<unsigned Site>
__declspec(noinline) void SampleMesh(unsigned char* mesh,unsigned char* ctx,int pass,std::uint8_t late,void* last) {
    auto& s=*sampler;
    MeshDraw draw;
    KeyResult why{};
    Bindings bindings;
    const auto result=ReadMesh(image,mesh,pass,late!=0,draw,why,&bindings);
    const auto bucket=Bucket(unsigned(pass),late!=0);
    const auto before=s.tally.writes;
    nextMesh[Site](mesh,ctx,pass,late,last);
    // The palette and a rigid mesh's matrix are written before the mesh is called, the material's constants inside it.
    AddWrites(s.writes[bucket],s.tally.writes,s.mark,0,2);
    AddWrites(s.writes[bucket],s.tally.writes,before,2,3);
    s.mark=s.tally.writes;
    if(result==MeshResult::absent){++s.odd[0];return;}
    DrawNote note;
    note.pass=static_cast<std::uint8_t>(bucket);
    note.segment=s.tally.segment;
    note.order=s.tally.order;
    note.model=Site==1 || inModel;
    if(result==MeshResult::material) {
        ++s.odd[static_cast<unsigned>(why)];
        note.exact=note.loose=note.noPointers=Mix(~kHashSeed,++s.unique);   // merges with nothing
    } else {
        note.exact=Mix(draw.exact,late);note.loose=Mix(draw.loose,late);
        note.noPointers=Mix(draw.noPointers,late);
        CheckBindings(ctx,draw,bindings,s.wrong);
        if(note.model) {
            if(draw.skinned)++s.skinnedDraws;
            auto state=MixBytes(kHashSeed,ctx+kState,kStateEnd-kState);
            for(unsigned offset:{kVsB0,kConstants.Offset(4,0),kConstants.Offset(4,3)})
                state=Mix(state,At<std::uint64_t>(ctx,offset));
            bool known=true;
            for(unsigned i=0;i<2;++i) {
                const auto* shader=i ? draw.material.pixel : draw.material.vertex;
                if(!shader)continue;
                auto entry=s.shaders.try_emplace(shader);
                auto& slots=entry.first->second;
                if(entry.second)slots.valid=slots.Read(bindings.shaders[i],i ? 4u : 0u);
                if(!slots.valid){known=false;break;}
                state=bindings.Extra(state,ctx,slots.used);
            }
            if(!known)++s.unknown[bucket];
            else {
                const auto at=s.states.emplace(Mix(note.exact,bucket),state);
                if(!at.second && at.first->second!=state)++s.split[bucket];
            }
        }
    }
    s.frameWrites[bucket]+=s.tally.Draw(bucket,note.model,At<const void*>(ctx,kVsB0));
    s.notes.push_back(note);
}
template<unsigned Site>
void __fastcall MeshHook(unsigned char* mesh,unsigned char* ctx,int pass,std::uint8_t late,void* last) {
    if(!Sampled() || pass<0 || unsigned(pass)>=kPasses)return nextMesh[Site](mesh,ctx,pass,late,last);
    SampleMesh<Site>(mesh,ctx,pass,late,last);
}
template<unsigned Site>
void __fastcall ModelHook(void* lod,void* ctx,int pass,void* skeleton,void* pose,std::uint8_t late) {
    const bool outer=inModel;
    inModel=true;
    nextModel[Site](lod,ctx,pass,skeleton,pose,late);
    inModel=outer;
}
void __fastcall ReferenceHook(void* reference,void* ctx,int pass,int instances,std::uint8_t late,void* last) {
    if(Sampled() && pass>=0 && unsigned(pass)<kPasses)++sampler->map[pass].meshes;
    nextReference(reference,ctx,pass,instances,late,last);
}
thread_local int mapPass=0;   // the pose upload does not carry its pass
template<unsigned Site>
void __fastcall GroupHook(void* scratch,void* group,int pass,void* ctx,void* pool,int drawn) {
    const int outer=mapPass;
    mapPass=pass>=0 && unsigned(pass)<kPasses ? pass : 0;
    nextGroup[Site](scratch,group,pass,ctx,pool,drawn);
    mapPass=outer;
}
void* __fastcall PosesHook(void* target,void* ctx,int first,int count,const void* data) {
    if(Sampled() && count>0 && data) {
        auto& s=*sampler;
        auto& m=s.map[mapPass];
        const auto bytes=static_cast<std::size_t>(count)*kPoseBytes;
        const auto key=MixBytes(Mix(kHashSeed,bytes),data,bytes);
        ++m.groups;m.instances+=count;m.bytes+=bytes;
        switch(s.poses.See(key)) {
        case PoseHistory::Match::viewOnly: m.sameView+=bytes;break;
        case PoseHistory::Match::sameFrame: m.sameFrame+=bytes;break;
        case PoseHistory::Match::lastFrame: m.lastFrame+=bytes;break;
        case PoseHistory::Match::fresh: break;
        }
    }
    return nextPoses(target,ctx,first,count,data);
}

double Share(std::uint64_t part,std::uint64_t whole) noexcept {return whole ? 100.0*double(part)/double(whole) : 0.0;}
void Report(Sampler& s) noexcept {
    const double views=double(s.views);
    for(unsigned p=0;p<kPasses;++p) {
        const auto& d=s.stats.pass[p];
        if(!d.draws && !d.outside)continue;
        const auto& selected=d.Selected(p);
        const auto& sizes=selected.draws;
        Log("SCENE DRAWS pass=%u%s views=%llu draws=%llu outside=%llu rule=%s batches=%llu exact=%.3f batched3=%.2f ignore_non_b2=%.3f "
            "sizes=%llu/%llu/%llu/%llu/%llu/%llu",p,p==5 ? " (远景)" : "",d.views,d.draws,d.outside,
            p==0 || p==3 ? "segment" : p==1 ? "view" : "run",selected.batches,PerBatch(d.draws,selected),Batched(d.draws,selected),
            PerBatch(d.draws,d.noPointers),sizes[0],sizes[1],sizes[2],sizes[3],sizes[4],sizes[5]);
        Log("SCENE BATCHES pass=%u columns=run/segment/view/loose_view/loose_segment batches=%llu/%llu/%llu/%llu/%llu "
            "per_batch=%.3f/%.3f/%.3f/%.3f/%.3f",p,d.run.batches,d.segment.batches,d.view.batches,d.loose.batches,
            d.segmentLoose.batches,PerBatch(d.draws,d.run),PerBatch(d.draws,d.segment),PerBatch(d.draws,d.view),
            PerBatch(d.draws,d.loose),PerBatch(d.draws,d.segmentLoose));
        Log("SCENE STATE pass=%u split=%llu unknown_slots=%llu b0_writes=%llu",p,s.split[p],s.unknown[p],s.frameWrites[p]);
        const auto& w=s.writes[p];
        const double n=double(d.draws+d.outside);
        Log("SCENE WRITES pass=%u per_draw=%.3f/%.3f/%.3f same=%.0f/%.0f/%.0f kb_view=%.1f/%.1f/%.1f",p,
            w.requests[0]/n,w.requests[1]/n,w.requests[2]/n,Share(w.same[0],w.requests[0]),Share(w.same[1],w.requests[1]),
            Share(w.same[2],w.requests[2]),w.bytes[0]/1024.0/views,w.bytes[1]/1024.0/views,w.bytes[2]/1024.0/views);
    }
    const auto total=s.stats.Total();
    Log("SCENE TOTAL passes=0/1/3 draws=%llu exact_batches=%llu loose_batches=%llu exact=%.4f loose=%.4f",
        total.draws,total.exact,total.loose,total.Average(total.exact),total.Average(total.loose));
    for(unsigned p=0;p<kPasses;++p) {
        const auto& m=s.map[p];
        if(m.groups)Log("SCENE MAP pass=%u views=%llu groups=%llu instances=%llu meshes=%llu pose_kb_view=%.1f "
            "same_view=%.2f same_frame=%.2f previous_frame=%.2f",p,s.views,m.groups,m.instances,m.meshes,
            m.bytes/1024.0/views,Share(m.sameView,m.bytes),Share(m.sameFrame,m.bytes),Share(m.lastFrame,m.bytes));
        s.frameWrites[p]=s.split[p]=s.unknown[p]=0;
    }
    Log("SCENE CHECK wrong=%llu absent=%llu passes=%llu handler=%llu range=%llu skinned=%llu other_thread=%llu",
        s.wrong,s.odd[0],s.odd[1],s.odd[2],s.odd[3],s.skinnedDraws,otherThread.exchange(0,std::memory_order_relaxed));
    s.stats={};
    for(auto& w:s.writes)w={};
    for(auto& each:s.map)each={};
    for(auto& n:s.odd)n=0;
    s.wrong=s.skinnedDraws=s.views=0;
}
void View(bool begin) noexcept {
    if(begin) {
        if(inView){++sampler->depth;return;}
        if(!sampler)sampler=std::make_unique<Sampler>();
        auto& s=*sampler;
        inView=true;
        if(Cfg().sceneMeasure!=1){s.view=0;return;}
        const auto at=s.view++%kCycle;
        if(at>=kTake)return;
        s.poses.Begin(renderFrame.load(std::memory_order_acquire),at==0);
        s.tally={};s.mark={};s.notes.clear();s.states.clear();
        if(!s.since)s.since=GetTickCount64();
        tally=&s.tally;
        sampling.store(true,std::memory_order_relaxed);
        return;
    }
    if(!inView)return;
    auto& s=*sampler;
    if(s.depth){--s.depth;return;}
    inView=false;
    if(!tally)return;
    tally=nullptr;
    sampling.store(false,std::memory_order_relaxed);
    s.stats.Add(s.notes.data(),s.notes.size(),s.work);
    ++s.views;
    const auto now=GetTickCount64();
    if(now-s.since<kPeriodMs)return;
    s.since=now;
    Report(s);
}
template<unsigned... I>
unsigned ChainMeshes(std::integer_sequence<unsigned,I...>) noexcept {
    return (0u+...+unsigned(perfprobe::ChainCall(kMeshCalls[I],kMesh,reinterpret_cast<void*>(&MeshHook<I>),reinterpret_cast<void**>(&nextMesh[I]))));
}
template<unsigned... I>
unsigned ChainModels(std::integer_sequence<unsigned,I...>) noexcept {
    return (0u+...+unsigned(perfprobe::ChainCall(kModelCalls[I],kModel,reinterpret_cast<void*>(&ModelHook<I>),reinterpret_cast<void**>(&nextModel[I]))));
}
template<unsigned... I>
unsigned ChainGroups(std::integer_sequence<unsigned,I...>) noexcept {
    return (0u+...+unsigned(perfprobe::ChainCall(kGroupCalls[I],kGroup,reinterpret_cast<void*>(&GroupHook<I>),reinterpret_cast<void**>(&nextGroup[I]))));
}
}  // namespace

void InstallMeasure() noexcept {
    if(!Cfg().debug || !Cfg().sceneMeasure)return;
    const auto models=ChainModels(std::make_integer_sequence<unsigned,unsigned(std::size(kModelCalls))>{});
    const auto meshes=ChainMeshes(std::make_integer_sequence<unsigned,unsigned(std::size(kMeshCalls))>{});
    const bool map=ChainGroups(std::make_integer_sequence<unsigned,unsigned(std::size(kGroupCalls))>{})==std::size(kGroupCalls) &&
        perfprobe::ChainCall(kReferenceCall,kReference,reinterpret_cast<void*>(&ReferenceHook),reinterpret_cast<void**>(&nextReference)) &&
        perfprobe::ChainCall(kPosesCall,kPoses,reinterpret_cast<void*>(&PosesHook),reinterpret_cast<void**>(&nextPoses));
    const bool submit=perfprobe::ChainCall(0x11E3A3F,0x11E1630,reinterpret_cast<void*>(&SubmitHook),reinterpret_cast<void**>(&nextSubmit));
    const bool frame=perfprobe::ChainCall(0x11A3066,0x119FB40,reinterpret_cast<void*>(&FrameHook),reinterpret_cast<void**>(&nextFrame));
    constexpr unsigned writer=0x1116A9E;
    const auto* thunk=pacing::MaterialThunk(image+writer);
    const bool history=thunk && Readable(thunk,12) && PaletteWriteRedirect(writer,thunk,At<const void*>(thunk,2));
    const bool views=ViewsInstalled();
    const bool all=models==std::size(kModelCalls) && meshes==std::size(kMeshCalls) && map && submit && frame && views;
    if(all)onView.store(&View,std::memory_order_release);
    Log("SCENE measure models=%u/%zu meshes=%u/%zu map=%d submit=%d frame=%d history=%d tick_wait=%d views=%d on=%d",
        models,std::size(kModelCalls),meshes,std::size(kMeshCalls),map,submit,frame,history,FramePacingTickWaitInstalled(),views,all);
}
}  // namespace crew::scenedraw
