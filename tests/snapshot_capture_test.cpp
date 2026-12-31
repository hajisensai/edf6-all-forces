// src/snapshot_capture.cpp on a heap copy of the game's layout: what it reads at a step's end is, bit for bit, what the
// recording's copy (0x6C06A0 -> the pose array) then draws, for a model inside its object, one behind a pointer, a
// humanoid's array and a class that writes its root at the last moment; objects born, gone and moved are told apart.
#include "snapshot_capture.h"
#include "snapshot_probe.h"
#include "config.h"
#include "render_record.h"
#include "edf_layout.h"
#include "native_bone_record.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene_object.h"
#include "worker_pool.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <random>

namespace crew {
unsigned char* image=nullptr;
const Config& Cfg() noexcept {
    static const Config config{};
    return config;
}
// No install or registration can reach the record owner in a default run.
namespace renderrecord {
int calls=0;
bool Install() noexcept { ++calls;return false; }
void Set(Slot,Before) noexcept { ++calls; }
void SetAfter(Slot,Before) noexcept { ++calls; }
void SetProject(Slot,Project) noexcept { ++calls; }
}
void Log(const char* format,...) noexcept {
    va_list a;va_start(a,format);std::vprintf(format,a);va_end(a);std::printf("\n");
}
}

namespace {
using namespace crew;
using namespace crew::snapshot;
int failures=0;
void Expect(bool ok,const char* what) {
    if(!ok){std::printf("FAIL %s\n",what);++failures;}
}
constexpr std::size_t kModelSize=0x4E0;
constexpr unsigned kVtables=0x1000,kModelVt=0x3000;
std::mt19937 rng(20261231);
float Any() { return static_cast<float>(static_cast<int>(rng()%20001)-10000)*0.0137f; }

struct Model { unsigned char* at; std::vector<unsigned char> records; std::vector<float> pose; };
enum Kind { kInside,kPointed,kHumanoid,kRerooted,kNoModel,kKinds };
constexpr unsigned kSlot3[kKinds]={0x5750D0,0x3282E0,0x470CE0,0x2915B0,0x111111};
struct Object {
    Kind kind;
    std::unique_ptr<unsigned char[]> memory{new unsigned char[0x4000]{}},parts;
    std::unique_ptr<unsigned char[]> control{new unsigned char[0x10]{}};
    std::vector<std::unique_ptr<Model>> models;
};
void Animate(Model& m) {
    const auto n=m.records.size()/0x110;
    for(std::size_t i=0;i<n;++i)for(int k=0;k<16;++k)Put(m.records.data()+i*0x110,0xB0+k*4,k%4==3 ? (k==15 ? 1.f : 0.f) : Any());
}
void AddModel(Object& o,unsigned char* at,int bones) {
    auto m=std::make_unique<Model>();
    m->at=at;m->records.resize(static_cast<std::size_t>(bones)*0x110);m->pose.resize(static_cast<std::size_t>(bones)*16);
    Put(at,0,image+kModelVt);
    Put<unsigned>(at,0x31C,1);
    Put(at+0xA0,0x10,m->records.data());Put<std::uint64_t>(at+0xA0,0x20,bones);Put(at+0xA0,0x30,m->pose.data());
    for(int i=0;i<bones;++i) {
        auto* r=m->records.data()+i*0x110;
        Put<int>(r,0x10,i-1);Put<int>(r,0x14,i+1<bones ? i+1 : -1);Put<int>(r,0x20,-1);
        for(int k=0;k<16;++k)Put(r,0x70+k*4,k%5==0 ? 1.f : k%4==3 ? 0.f : Any()*0.01f);
    }
    Animate(*m);
    o.models.push_back(std::move(m));
}
std::unique_ptr<Object> Make(Kind kind) {
    auto o=std::make_unique<Object>();
    o->kind=kind;
    auto* p=o->memory.get();
    Put(p,0,image+kVtables+kind*0x40);
    Put(p,kSelf,p);Put(p,kSelfCtrl,o->control.get());
    Put<int>(o->control.get(),8,1);Put<int>(o->control.get(),0xC,1);
    for(int k=0;k<16;++k)Put(p,0x60+k*4,k%4==3 ? (k==15 ? 1.f : 0.f) : Any());
    const int bones=5+static_cast<int>(rng()%60);
    if(kind==kInside)AddModel(*o,p+0x860,bones);
    if(kind==kPointed){o->parts.reset(new unsigned char[kModelSize]{});AddModel(*o,o->parts.get(),bones);Put(p,0x7A0,o->parts.get());}
    if(kind==kHumanoid) {
        o->parts.reset(new unsigned char[4*0x710]{});
        for(int i=0;i<4;++i)AddModel(*o,o->parts.get()+i*0x710,3+i);
        Put(p,0xA70,o->parts.get()+0x710);              // the body is one of them: once
        Put(p,0x6C8,o->parts.get());Put<std::uint64_t>(p,0x6D8,4);
    }
    if(kind==kRerooted){AddModel(*o,p+0xF10,bones);Put(p,0xF04,0.37f);}
    return o;
}
// The recording: slot 3's root for the one kind, then the copy.
void Draw(Object& o) {
    for(auto& m:o.models) {
        if(o.kind==kRerooted) {
            float root[16];
            std::memcpy(root,o.memory.get()+0x60,64);
            for(int r=0;r<3;++r)for(int k=0;k<3;++k)root[r*4+k]=0.37f*root[r*4+k];
            std::memcpy(m->records.data()+0xB0,root,64);
            native_bones::ApplyAvx(m->records.data(),1,static_cast<int>(m->records.size()/0x110));
        }
        for(std::size_t i=0;i<m->records.size()/0x110;++i)std::memcpy(m->pose.data()+i*16,m->records.data()+i*0x110+0xB0,64);
        if(native_bones::record::heard)native_bones::record::heard(o.memory.get(),m->at+0xA0);
    }
}

struct World {
    std::unique_ptr<unsigned char[]> system{new unsigned char[0x1000]{}};
    std::vector<std::unique_ptr<Object>> listed,pending,gone;
    std::vector<unsigned char*> table;
    struct Node { Node* next; Node* prev; unsigned char* object; void* control; };
    std::vector<Node> nodes;
    unsigned tick=0;
    void Lay() {
        table.clear();
        for(auto& o:listed)table.push_back(o->memory.get());
        nodes.assign(pending.size()+1,{});
        for(std::size_t i=0;i<nodes.size();++i) {
            nodes[i].next=&nodes[(i+1)%nodes.size()];
            if(i)nodes[i].object=pending[i-1]->memory.get();
        }
        auto* s=system.get();
        Put(s,0x428,table.data());Put<std::uint64_t>(s,0x438,table.size());
        Put(s,0x3B0,nodes.data());Put<std::uint64_t>(s,0x3B8,pending.size());
        Put<unsigned>(s,0xCE0,tick);
        Put(image,scene::kObjectManager,s);
    }
    void Record(Compared* out) {
        for(auto& o:pending)listed.push_back(std::move(o));
        pending.clear();
        Lay();
        BeginRecord();
        for(auto& o:listed)if(!(o->memory[0x18]&4))Draw(*o);
        if(out)Compare(*out);
    }
};

void Window() {
    World w;
    w.listed.push_back(Make(kInside));w.listed.push_back(Make(kInside));
    w.tick=18;w.Lay();w.Record(nullptr);
    Put<unsigned>(w.system.get(),0xCD8,6);
    Put<unsigned>(w.system.get(),0xCDC,2);
    Put<float>(w.system.get(),0xCE4,12.125f);
    Captured c;
    Expect(Capture(2000,c) && c.models==2,"two owners in a new capture");
    const auto view=Main().AcquireLast(w.tick,.3f);
    const auto* env=view?view.cur->Data<EnvironmentRow>(Section::Environment):nullptr;
    Expect(env && view.cur->Rows(Section::Environment)==1 && env->paused && env->shaderTime==12.125f,
           "capture publishes the clock and intersects the pause masks");
    RecordedPose rows[2]{};
    auto* const owner=w.listed[0]->memory.get();
    auto& model=*w.listed[0]->models[0];
    auto* const inst=model.at+0xA0;
    auto read=[&]() {
        return view && RecordedPoses(*view.cur,rows,std::size(rows));
    };
    BeginRecord();
    Expect(read() && !rows[0].output && !rows[1].output,"previous recording never authorizes a pose");
    w.Record(nullptr);
    Expect(read() && rows[0].output==model.pose.data() && rows[0].owner==owner && rows[0].instance==inst &&
           rows[1].output && rows[0].id!=rows[1].id,"heard by the live recording");
    Put(owner,kSelfCtrl,w.listed[1]->control.get());
    Expect(read() && !rows[0].output && rows[1].output,"stale weak identity excluded");
    Put(owner,kSelfCtrl,w.listed[0]->control.get());
    w.table[0]=nullptr;
    Expect(read() && !rows[0].output,"unlisted owner excluded");
    w.table[0]=owner;
    owner[scene::kObjFlags]|=scene::kObjDeleted;
    Expect(read() && !rows[0].output,"deleted owner excluded");
    owner[scene::kObjFlags]=0;
    Put(inst,0x30,w.listed[1]->models[0]->pose.data());
    Expect(read() && !rows[0].output,"reallocated pose excluded");
    Put(inst,0x30,model.pose.data());
    Put(inst,0x10,w.listed[1]->models[0]->records.data());
    Expect(read() && !rows[0].output,"swapped bone records excluded");
    Put(inst,0x10,model.records.data());
    const auto n=At<std::uint64_t>(inst,0x20);
    Put<std::uint64_t>(inst,0x20,n-1);
    Expect(read() && !rows[0].output,"resized skeleton excluded");
    Put<std::uint64_t>(inst,0x20,n);
    Put<unsigned>(w.system.get(),0xCE0,19);
    Expect(!read(),"window rejects a stale tick");
    Put<unsigned>(w.system.get(),0xCE0,w.tick);
    Expect(read() && rows[0].output==model.pose.data(),"revalidated the intended owner");
    const float off[3]={64.f,0.f,0.f};
    TellOriginShifted(off);
    Expect(!read(),"move between capture and recording needs a new capture");
    Forget();
    Expect(!read(),"scene reset invalidates a retained view for writes");
    Main().Release();
}

void Run() {
    World w;
    for(int i=0;i<300;++i)w.listed.push_back(Make(static_cast<Kind>(i%kKinds)));
    Expect(Listen(true),"the recording is heard");
    w.Lay();
    Captured c;
    w.tick=1000;w.Lay();
    Expect(Capture(1,c) && !c.models,"nothing is known before the first recording");
    w.tick=1001;w.Lay();
    w.Record(nullptr);                                  // where each class keeps its models, learnt
    bool exact=true,told=true,counts=true;
    for(int step=1;step<=400;++step) {
        w.tick=static_cast<unsigned>(step);
        for(auto& o:w.listed)for(auto& m:o->models)if(rng()%4)Animate(*m);
        unsigned born=0;
        if(step%5==0)for(int i=0;i<6;++i) {              // some replaced, some still waiting to be listed
            auto& o=w.listed[rng()%w.listed.size()];
            const auto kind=static_cast<Kind>(rng()%(kKinds-1));
            auto fresh=Make(kind);
            ++born;
            if(i&1)w.pending.push_back(std::move(fresh));
            else {Put<int>(o->control.get(),8,0);w.gone.push_back(std::move(o));o=std::move(fresh);}
        }
        if(step%7==0)w.listed[rng()%w.listed.size()]->memory[0x18]|=4;
        w.Lay();
        exact&=Capture(step*1000,c) && !c.odd;
        if(step>1)told&=c.fresh==born;
        Compared r;
        if(step%50==0){const float off[3]={100,0,-50};TellOriginShifted(off);}
        w.Record(&r);
        if(step%50==0){exact&=r.moved && !r.ran;continue;}
        const bool ok=r.ran && !r.wrong && !r.missing && !r.extra;
        if(!ok && exact)std::printf("step %d: ran %d wrong %u missing %u extra %u, models %u of %u\n",step,r.ran,r.wrong,r.missing,r.extra,r.models,c.models);
        exact&=ok;
        counts&=r.models==c.models && r.bones==c.bones && c.models>200;
    }
    LogFindings("test");
    Expect(exact,"400 steps: every drawn bone as captured, none missed, none more");
    Expect(told,"births told from the rest");
    Expect(counts,"all of them compared");
    {   // a place the class was never seen to use: learnt once, not missed; captured from then on
        Object* odd=nullptr;
        for(auto& o:w.listed)if(o->kind==kInside && !(o->memory[0x18]&4))odd=o.get();
        AddModel(*odd,odd->memory.get()+0x1800,7);
        ++w.tick;w.Lay();Capture(w.tick*1000,c);
        Compared a,b;
        w.Record(&a);
        ++w.tick;w.Lay();Capture(w.tick*1000,c);
        w.Record(&b);
        Expect(a.ran && a.learnt==1 && !a.missing && !a.wrong && b.ran && !b.learnt && !b.missing && !b.wrong && b.models==a.models+1,
               "a new place is learnt, then captured");
    }
    {   // one bone changed after the capture: found
        ++w.tick;w.Lay();Capture(w.tick*1000,c);
        for(auto& o:w.listed)if(o->kind==kInside && !(o->memory[0x18]&4)){Put(o->models[0]->records.data(),0xB0,-7.25f);break;}
        Compared r;
        w.Record(&r);
        Expect(r.ran && r.wrong==1,"a bone changed after the capture is one wrong bone");
    }
    {   // a jump is a cut, a world moved under everybody is not
        ++w.tick;w.Lay();Capture(w.tick*1000,c);
        Object* jumper=nullptr;
        const float off[3]={5000,0,0};
        TellOriginShifted(off);
        for(auto& o:w.listed) {
            if(!jumper && o->kind==kPointed && !(o->memory[0x18]&4))jumper=o.get();
            Put(o->memory.get(),0x90,At<float>(o->memory.get(),0x90)+off[0]);
            for(auto& m:o->models)for(std::size_t i=0;i<m->records.size()/0x110;++i) {
                auto* r=m->records.data()+i*0x110;
                Put(r,0xE0,At<float>(r,0xE0)+off[0]+(o.get()==jumper ? 50.f : 0.f));
            }
        }
        ++w.tick;w.Lay();
        const bool captured=Capture(w.tick*1000,c);
        if(c.cut!=1)std::printf("captured %d cuts %u\n",captured,c.cut);
        Expect(captured && c.cut==1,"one cut");
        const auto v=Main().Acquire(INT64_MAX);
        const auto* rows=v.cur->Data<RootRow>(Section::Roots);
        unsigned flagged=0;
        for(std::uint32_t i=0;i<v.cur->Rows(Section::Roots);++i)flagged+=(rows[i].flags&kCut)!=0;
        Expect(flagged==1 && v.prev && v.prev->Header().origin[0]-v.cur->Header().origin[0]==5000.0,"the jumper's row, and the origin's move in the header");
        Main().Release();
    }
    Forget();
    bool even=true;
    for(auto* all:{&w.listed,&w.gone})for(auto& o:*all)even&=At<int>(o->control.get(),0xC)==1;
    Expect(even,"every weak count given back");
}
}  // namespace

int main() {
    std::vector<unsigned char> module(0x2200000);
    image=module.data();
    for(int k=0;k<kKinds;++k)Put(image+kVtables+k*0x40,0x18,image+kSlot3[k]);
    native_bones::record::history.reset(new native_bones::record::Hints);
    Expect(Cfg().snapshotProbe==0 && Cfg().snapshotProbeSeconds==45 && Cfg().snapshotProbeDelay==20,"generated probe defaults");
    Expect(!InstallProbe(),"disabled at startup");
    ResetProbe();
    ProbeSceneOver();
    Expect(!renderrecord::calls && !native_bones::record::heard && !OriginShiftHook::first,
           "disabled capture has no observer or origin hook");
    Expect(Listen(false) && !native_bones::record::heard && !OriginShiftHook::first,"probing availability registers nothing");
    Run();
    Window();
    const auto* installed=OriginShiftHook::first;
    Expect(installed && Listen(false) && !native_bones::record::heard,"capture stopped");
    Expect(Listen(true) && OriginShiftHook::first==installed,"recapture never double-registers the origin hook");
    Listen(false);
    workers::Shutdown();
    if(failures){std::printf("snapshot capture: %d failure(s)\n",failures);return 1;}
    std::printf("snapshot capture: ok\n");
    return 0;
}
