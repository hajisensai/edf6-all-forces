// The measurement (measure.h). A sampled view is taken whole: every mesh draw gets the key a rewritten chain would sort by,
// computed before the game draws it and checked against what the game then bound. The draws themselves are the game's.
#include "measure.h"
#include "material_key.h"
#include "measure_logic.h"
#include "../config.h"
#include "../edf_layout.h"
#include "../memory.h"
#include "../perf_probe.h"
#include "../plugin_log.h"
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace crew::scenedraw {
namespace {
using edf::At;
using MeshFn=void(__fastcall*)(unsigned char*,unsigned char*,int,std::uint8_t,void*);
using ModelFn=void(__fastcall*)(void*,void*,int,void*,void*,std::uint8_t);
using RefFn=void(__fastcall*)(void*,void*,int,int,std::uint8_t,void*);
using GroupFn=void(__fastcall*)(void*,void*,int,void*,void*,int);
using PoseFn=void(__fastcall*)(void*,void*,int,int,const void*);

constexpr unsigned kMesh=0x10FF4E0,kModel=0x1104100,kReference=0x10FF620,kPoses=0x1116A10,kGroup=0x175BF0;
constexpr unsigned kMeshCalls[]={0x1103FD1,0x6C30CB};   // the second is the animation model's own translucent path
constexpr unsigned kModelCalls[]={0x6BFA9B,0x6BFAD7,0x6BFAFA,0x6BFB6B,0x6C2C68};
constexpr unsigned kGroupCalls[]={0x175039,0x175F44};   // voxel_render.cpp holds both: chained over it
constexpr unsigned kReferenceCall=0x175E60,kPosesCall=0x175D83;
constexpr unsigned kPoseBytes=0x20;
// The render context's record of what is bound: state words 0x7C..0x1F8, VS, PS, layout, VS b0, PS b0, PS b3.
constexpr unsigned kState=0x7C,kStateEnd=0x1F8,kVertex=0x990,kPixel=0x9B0,kLayout=0x9C0;
constexpr unsigned kVsB0=0xCC8,kPsB0=0xE88,kPsB3=0xEA0;
constexpr unsigned kCycle=48,kTake=3;   // three views in a row: one frame at the usual three views a frame
constexpr ULONGLONG kPeriodMs=5000;

struct MapStats { std::uint64_t groups=0,instances=0,meshes=0,bytes=0,sameView=0,sameBefore=0; };
struct Sampler {
    Tally tally;
    std::vector<DrawNote> notes,work;
    std::unordered_map<std::uint64_t,std::uint64_t> states;
    std::unordered_set<std::uint64_t> poses,before;
    SceneStats stats;
    WriteCount writes[kPasses],mark;
    MapStats map[kPasses];
    std::uint64_t odd[4]{};                  // by KeyResult; [0]: the game draws nothing either
    std::uint64_t wrong=0,split=0,skinnedDraws=0,frameWrites=0,views=0;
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

template<unsigned Site>
void __fastcall MeshHook(unsigned char* mesh,unsigned char* ctx,int pass,std::uint8_t late,void* last) {
    if(!Sampled() || pass<0 || unsigned(pass)>=kPasses)return nextMesh[Site](mesh,ctx,pass,late,last);
    auto& s=*sampler;
    MeshDraw draw;
    KeyResult why{};
    const auto result=ReadMesh(image,mesh,pass,late!=0,draw,why);
    const auto before=s.tally.writes;
    nextMesh[Site](mesh,ctx,pass,late,last);
    // The palette and a rigid mesh's matrix are written before the mesh is called, the material's constants inside it.
    AddWrites(s.writes[pass],s.tally.writes,s.mark,0,2);
    AddWrites(s.writes[pass],s.tally.writes,before,2,3);
    s.mark=s.tally.writes;
    if(result==MeshResult::absent){++s.odd[0];return;}
    DrawNote note;
    note.pass=static_cast<std::uint8_t>(pass);
    note.segment=s.tally.segment;
    note.model=Site==1 || inModel;
    if(result==MeshResult::material) {
        ++s.odd[static_cast<unsigned>(why)];
        note.exact=note.loose=Mix(~kHashSeed,++s.unique);   // merges with nothing
    } else {
        note.exact=Mix(draw.exact,late);note.loose=Mix(draw.loose,late);
        if(At<const void*>(ctx,kVertex)!=draw.material.vertex || At<const void*>(ctx,kPixel)!=draw.material.pixel ||
           At<const void*>(ctx,kLayout)!=draw.layout)++s.wrong;
        if(note.model) {
            if(draw.skinned)++s.skinnedDraws;
            auto state=MixBytes(kHashSeed,ctx+kState,kStateEnd-kState);
            for(const unsigned at:{kVsB0,kPsB0,kPsB3})state=Mix(state,At<std::uint64_t>(ctx,at));
            const auto at=s.states.emplace(Mix(note.exact,pass),state);
            if(!at.second && at.first->second!=state)++s.split;
        }
    }
    s.tally.frameConstants=At<const void*>(ctx,kVsB0);
    s.notes.push_back(note);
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
void __fastcall PosesHook(void* target,void* ctx,int first,int count,const void* data) {
    if(Sampled() && count>0 && data) {
        auto& s=*sampler;
        auto& m=s.map[mapPass];
        const auto bytes=static_cast<std::size_t>(count)*kPoseBytes;
        const auto key=MixBytes(Mix(kHashSeed,bytes),data,bytes);
        ++m.groups;m.instances+=count;m.bytes+=bytes;
        if(!s.poses.insert(key).second)m.sameView+=bytes;
        else if(s.before.count(key))m.sameBefore+=bytes;
    }
    nextPoses(target,ctx,first,count,data);
}

double Share(std::uint64_t part,std::uint64_t whole) noexcept {return whole ? 100.0*double(part)/double(whole) : 0.0;}
void Report(Sampler& s) noexcept {
    const double views=double(s.views);
    for(unsigned p=0;p<kPasses;++p) {
        const auto& d=s.stats.pass[p];
        if(!d.draws && !d.outside)continue;
        Log("SCENE DRAWS pass=%u views=%llu draws=%llu outside=%llu per_batch=%.2f/%.2f/%.2f/%.2f batched3=%.0f/%.0f/%.0f "
            "sizes=%llu/%llu/%llu/%llu/%llu/%llu",p,d.views,d.draws,d.outside,PerBatch(d.draws,d.run),PerBatch(d.draws,d.segment),
            PerBatch(d.draws,d.view),PerBatch(d.draws,d.loose),Batched(d.draws,d.run),Batched(d.draws,d.segment),Batched(d.draws,d.view),
            d.view.draws[0],d.view.draws[1],d.view.draws[2],d.view.draws[3],d.view.draws[4],d.view.draws[5]);
        const auto& w=s.writes[p];
        const double n=double(d.draws+d.outside);
        Log("SCENE WRITES pass=%u per_draw=%.3f/%.3f/%.3f same=%.0f/%.0f/%.0f kb_view=%.1f/%.1f/%.1f",p,
            w.requests[0]/n,w.requests[1]/n,w.requests[2]/n,Share(w.same[0],w.requests[0]),Share(w.same[1],w.requests[1]),
            Share(w.same[2],w.requests[2]),w.bytes[0]/1024.0/views,w.bytes[1]/1024.0/views,w.bytes[2]/1024.0/views);
    }
    for(unsigned p=0;p<kPasses;++p) {
        const auto& m=s.map[p];
        if(m.groups)Log("SCENE MAP pass=%u views=%llu groups=%llu instances=%llu meshes=%llu pose_kb_view=%.1f same_view=%.0f same_before=%.0f",
            p,s.views,m.groups,m.instances,m.meshes,m.bytes/1024.0/views,Share(m.sameView,m.bytes),Share(m.sameBefore,m.bytes));
    }
    Log("SCENE CHECK wrong=%llu split=%llu b0_writes=%llu absent=%llu passes=%llu handler=%llu range=%llu skinned=%llu other_thread=%llu",
        s.wrong,s.split,s.frameWrites,s.odd[0],s.odd[1],s.odd[2],s.odd[3],s.skinnedDraws,otherThread.exchange(0,std::memory_order_relaxed));
    s.stats={};
    for(auto& w:s.writes)w={};
    for(auto& each:s.map)each={};
    for(auto& n:s.odd)n=0;
    s.wrong=s.split=s.skinnedDraws=s.frameWrites=s.views=0;
}
void View(bool begin) noexcept {
    if(begin) {
        if(inView){++sampler->depth;return;}
        if(!sampler)sampler=std::make_unique<Sampler>();
        auto& s=*sampler;
        inView=true;
        const auto at=s.view++%kCycle;
        if(at==0)s.before.clear();
        if(at>=kTake || Cfg().sceneMeasure!=1)return;
        s.tally={};s.mark={};s.notes.clear();s.states.clear();s.poses.clear();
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
    s.frameWrites+=s.tally.frameWrites;
    s.before.insert(s.poses.begin(),s.poses.end());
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
    // Views last: nothing is sampled unless every kind of draw is seen.
    const bool all=models==std::size(kModelCalls) && meshes==std::size(kMeshCalls) && map;
    if(all)onView.store(&View,std::memory_order_release);
    Log("SCENE measure models=%u/%zu meshes=%u/%zu map=%d on=%d",models,std::size(kModelCalls),meshes,std::size(kMeshCalls),map,all);
}
}  // namespace crew::scenedraw
