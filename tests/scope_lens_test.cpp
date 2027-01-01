// The picture-in-picture scope's lens view (src/scope_lens.cpp, the production hooks), offline, on a stand-in of the
// engine's System (4 viewport slots), its render recording 0x11978D0 (the slot loop: lock the current camera, the
// projection 0x118DFF0, the tail calls, the submit 0x111B410), its camera calls (the
// factory 0x82F60, the queue's join 0x1195A80, set camera 0x1193FA0, set viewport 0x1198C40) and its command ring:
//  - nothing wanted, a stale want, another camera, a stock-zoomed frame: the recording passes through untouched;
//  - wanted: the lens camera made once (following viewport 0's camera, viewport 3 set to S x S), armed only once the
//    engine took it in; viewport 0's tail always where the engine records it, right after its own world (2026-11-21:
//    holding it until after viewport 3's world ran viewport 0's post stage on viewport 3's renderer state: a frozen
//    screen with a black S x S block top left); viewport 3's tail never recorded; from the second armed recording on,
//    one lens command right before viewport 0's tail (drawing the lens view the last recording rendered), which calls
//    InfantryScopeLensCommand with the device context;
//  - the lens camera aimed as viewport 0's camera, at the lens's field; taken off viewport 3 at the submit;
//  - a resize, the mission's cameras going (recreated), a split screen, viewport 3 in use, a camera that never joins:
//    refused once, logged, until the mission's reset (which lets the weak reference go).
// Not the game: whether the engine renders viewport 3 as docs/re/scope-pip-re.md §4 reads it is for the game (§7).
#include "../src/scope_lens.cpp"
#include "../src/picture_modes.h"
#include "../src/config.h"
#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
bool inFront=false;
std::uint64_t fence=1;
bool RenderFencesPassed(std::uint64_t& value) noexcept {value=fence;return true;}
const Config& Cfg() noexcept {static Config samples;return samples;}
namespace picture {
const Modes& Now() noexcept {static const Modes modes{true};return modes;}
std::uint64_t WindowStep() noexcept {return 0;}
void ResetWindow() noexcept {}
void Refuse(const char*) noexcept {std::abort();}
}
namespace renderrecord {bool FrontHalf() noexcept{return inFront;}}
int logs=0;
std::string lastLog;
void Log(const char* format,...) noexcept { ++logs;lastLog=format; }
ID3D11DeviceContext* commanded=nullptr;
int lensCommands=0;
void InfantryScopeLensCommand(ID3D11DeviceContext* context) noexcept { ++lensCommands;commanded=context; }
bool paused=false;
bool GamePaused() noexcept { return paused; }
}

namespace {
using namespace crew;
using namespace crew::scopelens;
int checks=0,failures=0;
void Check(bool ok,const char* name){++checks;if(!ok){++failures;std::printf("FAIL %s\n",name);}}

// MSVC's _Ref_count_base stand-in: +0 vtable, +8 uses, +0xC weaks.
struct Control { void* const* vtable; long uses; long weaks; int destroyed; int deleted; };
static_assert(offsetof(Control,uses)==8 && offsetof(Control,weaks)==0xC,"MSVC's control block");
void __fastcall Destroy(void* c){++static_cast<Control*>(c)->destroyed;}
void __fastcall DeleteThis(void* c){++static_cast<Control*>(c)->deleted;}
void* const kControlVtable[]={reinterpret_cast<void*>(&Destroy),reinterpret_cast<void*>(&DeleteThis)};

alignas(16) unsigned char sys[0xD00]{};
unsigned char* sysRef=sys;
alignas(16) unsigned char cam0[0x360]{},lensCam[0x360]{},otherCam[0x360]{};
Control control0{kControlVtable,1,1,0,0},lensControl{kControlVtable,0,0,0,0},otherControl{kControlVtable,1,1,0,0};
alignas(16) unsigned char commandContext[0x2A00]{};
// The list node viewport 3's list holds (next, prev, object, control).
alignas(16) unsigned char node[0x20]{},head[0x20]{};
const float kScopeFov=scopepip::kBaseFov/8.0f;

unsigned char* SlotAt(unsigned i){return sys+0x4D0+i*0x188;}
void SetSlotCamera(unsigned i,void* object,Control* control){Put<void*>(SlotAt(i),8,object);Put<void*>(SlotAt(i),0x10,control);}

// What the stand-in recorders saw, in order.
enum class Kind { project,command,tail,submit };
struct Event { Kind kind; int slot; unsigned tail; void* c; unsigned char block[0x48]; float fov; };
std::vector<Event> events;
int recordingSlot=-1;   // the slot the stand-in loop is in (the recorders do not know it; the events say)
void __fastcall Project(void* camera,const int*) { Event e{};e.kind=Kind::project;e.slot=recordingSlot;e.c=camera;e.fov=At<float>(camera,0x24);events.push_back(e); }
template<unsigned T> void __fastcall Recorder(void*,void*,void* c,void* d) {
    Event e{};e.kind=Kind::tail;e.slot=recordingSlot;e.tail=T;e.c=c;
    if constexpr(T==post)std::memcpy(e.block,d,sizeof(e.block));
    events.push_back(e);
}
void __fastcall Submit(void*) { Event e{};e.kind=Kind::submit;e.slot=recordingSlot;events.push_back(e); }
int viewportSets=0;
void __fastcall SetViewport(void* system,unsigned i,const int* rect) {
    ++viewportSets;
    unsigned char* s=static_cast<unsigned char*>(system)+0x4D0+i*0x188;
    std::memcpy(s+0x34,rect,16);Put<int>(s,0x44,rect[2]);Put<int>(s,0x48,rect[3]);
    Put<void*>(s,0x28,At<std::uint64_t>(s,0x20) ? s : nullptr);   // targets (re)built when it has cameras
}
void __fastcall SetCamera(void* slot,void* weak) {
    auto s=static_cast<unsigned char*>(slot);
    auto w=static_cast<void**>(weak);
    auto next=static_cast<Control*>(w[1]);
    if(next)++next->weaks;
    if(auto old=At<Control*>(s,0x10))--old->weaks;
    Put<void*>(s,8,w[0]);Put<void*>(s,0x10,next);
    if(next)--next->weaks;   // the argument's own reference, released by the callee
}
int insetCommands=0;
void SaveInset(void* chain,ID3D11DeviceContext* ctx,const float* share) noexcept {
    if(chain==commandContext && ctx && share[0]==0.5f && share[1]==0.25f && share[2]==0.25f && share[3]==0.25f)
        ++insetCommands;
}
int factories=0;
void* followed=nullptr;
void __fastcall Factory(void*,void* out,unsigned i,const float* world,void* desc) {
    ++factories;
    Check(i==3 && world[0]==1.0f && world[15]==1.0f && (reinterpret_cast<std::uintptr_t>(world)&15)==0 &&
          (reinterpret_cast<std::uintptr_t>(desc)&15)==0,"the factory: viewport 3, an aligned identity matrix and description");
    followed=At<void*>(desc,0x80);
    if(auto c=At<Control*>(desc,0x88))++c->weaks;   // the TraceCamera's own copy of the followed weak_ptr
    lensControl=Control{kControlVtable,1,1,0,0};   // the queue's strong reference, out's weak one
    auto o=static_cast<void**>(out);o[0]=lensCam;o[1]=&lensControl;
}
// The engine's next update (0x1195A80): the queued camera joins viewport 3's list, becomes current, targets built.
void Join() {
    unsigned char* v=SlotAt(3);
    Put<void*>(head,0,node);Put<void*>(node,0,head);Put<void*>(node,0x10,lensCam);Put<void*>(node,0x18,&lensControl);
    Put<void*>(v,0x18,head);Put<std::uint64_t>(v,0x20,1);
    alignas(16) void* w[2]={lensCam,&lensControl};++lensControl.weaks;SetCamera(v,w);
    Put<void*>(v,0x28,v);
}
// The mission's end (0x11956C0): every slot's camera and list gone.
void Teardown() {
    for(unsigned i=1;i<4;++i){alignas(16) void* w[2]={nullptr,nullptr};SetCamera(SlotAt(i),w);}
    Put<std::uint64_t>(SlotAt(3),0x20,0);Put<void*>(SlotAt(3),0x28,nullptr);
    lensControl.uses=0;++lensControl.destroyed;
}
// The command ring: units of 16 bytes.
alignas(16) unsigned char ring[16*64]{};
int allocated=0,committed=0;
void* __fastcall Alloc(void*,int n){void* u=ring+16*allocated;allocated+=n;return u;}
void __fastcall Commit(void*,int n){committed+=n;Event e{};e.kind=Kind::command;e.slot=recordingSlot;events.push_back(e);}
const unsigned char kDescVtableStandIn[8]{};

void Wire() {
    systemRef=&sysRef;
    crew::scopelens::commands=commandContext;
    project=&Project;
    tails[post]=&Recorder<post>;tails[plain]=&Recorder<plain>;tails[copy]=&Recorder<copy>;
    tails[history]=&Recorder<history>;tails[modeTail]=&Recorder<modeTail>;
    submit=&Submit;setViewport=&SetViewport;setCamera=&SetCamera;factory=&Factory;alloc=&Alloc;commit=&Commit;
    descVtable=kDescVtableStandIn;
    installed.store(true);
}

// One recording, as 0x11978D0 runs it: per slot whose current camera locks, the projection, the tail (the post's block system+0x280 marked with the slot, as 0x119872A
// writes system+0x2A0), the submit.
void Record(bool full=true) {
    events.clear();
    for(unsigned i=0;i<4;++i) {
        unsigned char* s=Slot(Recording(),i);
        auto object=At<unsigned char*>(s,8);auto control=At<Control*>(s,0x10);
        if(!object || !control || control->uses<=0)continue;
        recordingSlot=static_cast<int>(i);
        ++control->uses;
        ProjectHook(object,reinterpret_cast<const int*>(s+0x34));
        void* colour=s+0xF0;
        if(full){std::memset(sys+0x280,0x40+static_cast<int>(i),0x48);TailHook<post>(commandContext+0x2AA0,commandContext,colour,sys+0x280);}
        else TailHook<plain>(commandContext+0x2AA0,commandContext,colour,nullptr);
        TailHook<copy>(nullptr,commandContext,colour,commandContext+0x2AA0);
        if(full && s[0xC8])TailHook<history>(commandContext+0x2AA0,commandContext,colour,s+0x110);
        if(At<int>(s,0)==3)TailHook<modeTail>(commandContext+0x2AA0,commandContext,s+0x110,nullptr);
        --control->uses;
    }
    recordingSlot=-1;
    SubmitHook(commandContext);
}
// The recorded events as a compact string: P<slot> projection, C<slot> lens command, T<slot><tail> tail, S submit.
std::string Trace() {
    std::string out;
    for(const Event& e:events) {
        const char slot=e.slot<0 ? '-' : static_cast<char>('0'+e.slot);
        switch(e.kind) {
        case Kind::project: out+="P";out+=slot;break;
        case Kind::command: out+="C";out+=slot;break;
        case Kind::tail: out+="T";out+=slot;out+=static_cast<char>('a'+e.tail);break;
        case Kind::submit: out+="S";break;
        }
        out+=' ';
    }
    return out;
}
const Event* Find(Kind kind,int nth=0){for(const Event& e:events)if(e.kind==kind && nth--==0)return &e;return nullptr;}

void Main(int w,int h) {
    std::memset(sys,0,sizeof(sys));
    SetSlotCamera(0,cam0,&control0);
    const int rect[4]={0,0,w,h};std::memcpy(SlotAt(0)+0x34,rect,16);Put<int>(SlotAt(0),0x44,w);Put<int>(SlotAt(0),0x48,h);
    Put<std::uint64_t>(SlotAt(0),0x20,1);
    for(int k=0;k<16;++k)Put<float>(cam0,0x220+4*k,static_cast<float>(k+1));
    Put<float>(cam0,0x20,0.7f);Put<float>(cam0,0x24,scopepip::kBaseFov);Put<float>(cam0,0x28,0.25f);Put<float>(cam0,0x2C,4000.0f);
}
}  // namespace

int wmain() {
    {
        std::vector<unsigned char> code(0x2000000);
        image=code.data();
        for(const auto& g:kGuards)std::memcpy(image+g.rva,g.bytes,g.size);
        Check(LensGuardsMatch(),"a stock projection call passes the lens install guards");
        image[kProjectCall+1]^=1;
        Check(!LensGuardsMatch(),"an unowned projection call with a different target is rejected");
        projectHooked=true;
        Check(LensGuardsMatch(),"the lens can install after render_record hooks the shared projection");
        image[kProjectCall-1]^=1;
        Check(!LensGuardsMatch(),"a shared hook still requires the native projection instruction setup");
        projectHooked=false;
        image=nullptr;
    }
    stepfresh::See(1);
    Wire();
    Main(1920,1080);
    const std::string passThrough="P0 T0a T0c S ";

    // Nothing wanted: the recording as it was.
    Record();
    Check(Trace()==passThrough && factories==0,"nothing wanted: the recording passes through, no camera made");

    // Wanted: the camera made (following viewport 0's), viewport 3 S x S; not armed until the engine takes it in.
    Want(cam0,kScopeFov);
    Record();
    const int lensSide=scopepip::LensViewSide(scopepip::LensRadius(1920,1080));
    Check(factories==1 && followed==cam0 && control0.weaks==2,"wanted: one lens camera, following viewport 0's camera");
    Check(At<int>(SlotAt(3),0x3C)==lensSide && At<int>(SlotAt(3),0x40)==lensSide &&
          At<int>(SlotAt(3),0x34)==1920 && At<int>(SlotAt(3),0x38)==1080,"viewport 3 has an S x S target outside the main screen rectangle");
    Check(Trace()==passThrough && !CurrentOf(SlotAt(3)),"...not armed before it joins: the recording as it was");
    Record();
    Check(factories==1 && Trace()==passThrough,"a camera in the queue is not made twice");

    // Joined: armed. The first armed recording has no lens view rendered before it: no command; viewport 3 renders.
    Join();
    Record();
    Check(Trace()=="P0 T0a T0c P3 S " && allocated==0,"armed: viewport 0's tail in place, viewport 3's world after it, its tail never recorded; no lens view yet, no command");
    Check(Side()==lensSide,"the lens view's side is published");
    Record();
    Check(Trace()=="P0 C0 T0a T0c P3 S ","armed again: the lens command (the last recording's lens view) right before viewport 0's tail");
    {
        const Event* lensProject=Find(Kind::project,1);
        Check(lensProject && lensProject->c==lensCam,"viewport 3 renders the lens camera");
        Check(std::memcmp(lensCam+0x220,cam0+0x220,64)==0 && At<float>(lensCam,0x20)==0.7f && At<float>(lensCam,0x28)==0.25f &&
              At<float>(lensCam,0x2C)==4000.0f,"the lens camera is aimed as viewport 0's camera (its matrix, +0x20, near, far)");
        const float r=scopepip::LensRadius(1920,1080);
        Check(lensProject && std::fabs(lensProject->fov-scopepip::LensViewFov(1080,r,kScopeFov))<1e-6f,"...at the lens's field");
        const Event* post0=Find(Kind::tail,0);
        bool slot0Block=post0!=nullptr;
        for(int k=0;post0 && k<0x48;++k)slot0Block=slot0Block && post0->block[k]==0x40;
        Check(slot0Block && post0->slot==0 && post0->c==SlotAt(0)+0xF0,"viewport 0's post recorded in its own iteration, its own block, its own colour");
    }
    Check(allocated==1 && committed==1,"one lens command in the ring");
    {
        using CommandFn=void(__fastcall*)(void*,void*);
        CommandFn fn=nullptr;std::memcpy(&fn,ring,sizeof(fn));
        alignas(16) unsigned char native[0x10]{};
        auto* const context=reinterpret_cast<ID3D11DeviceContext*>(static_cast<std::uintptr_t>(0x1234560));
        Put<ID3D11DeviceContext*>(native,8,context);
        fn(native,nullptr);
        Check(fn==&LensCommand && lensCommands==1 && commanded==context,"the lens command calls InfantryScopeLensCommand with the device context");
    }
    Check(!CurrentOf(SlotAt(3)),"the lens camera is taken off viewport 3 at the submit (no HUD stage, no fourth player)");

    // The simple post path and the history copy are held as well.
    SlotAt(0)[0xC8]=1;
    Record();
    Check(Trace()=="P0 C0 T0a T0c T0d P3 S ","the history copy in place with the rest");
    SlotAt(0)[0xC8]=0;
    Record(false);
    Check(Trace()=="P0 C0 T0b T0c P3 S ","the simple post path: the command before it");
    Check(allocated==3,"one lens command per armed recording after the first");

    // A stock-zoomed frame, another camera, a stale want: not armed.
    Put<float>(cam0,0x24,kScopeFov);
    Record();
    Check(Trace()==passThrough && !CurrentOf(SlotAt(3)),"a frame the stock zoom renders: no lens view");
    Put<float>(cam0,0x24,scopepip::kBaseFov);
    Want(otherCam,kScopeFov);
    Record();
    Check(Trace()==passThrough,"another camera wanted: no lens view");
    // A want not renewed for more than kEveryStep steps (the camera step stopped wanting it): stale, however little
    // wall time passed; a want under the pause menu: none.
    Want(cam0,kScopeFov);stepfresh::See(stepfresh::Now()+stepfresh::kEveryStep+1);
    Record();
    Check(Trace()==passThrough,"a stale want: no lens view");
    Want(cam0,kScopeFov);paused=true;
    Record();
    Check(Trace()==passThrough,"the pause menu: no lens view");
    paused=false;
    Want(cam0,kScopeFov);Sleep(250);
    Record();
    Check(Trace()=="P0 T0a T0c P3 S ","a slow frame (250 ms, no step since the want): still armed");
    Record();
    Want(cam0,kScopeFov);stepfresh::See(stepfresh::Now()+stepfresh::kEveryStep+1);
    Record();
    Check(Trace()==passThrough,"stale again: no lens view");
    Want(cam0,kScopeFov);
    Record();
    Check(Trace()=="P0 T0a T0c P3 S ","wanted again: armed again (no lens view the last recording: no command)");
    Record();
    Check(Trace()=="P0 C0 T0a T0c P3 S ","...then the command");

    // A resize: viewport 3 set to the new side, armed again the next recording.
    Put<int>(SlotAt(0),0x44,1280);Put<int>(SlotAt(0),0x48,720);
    const int sets=viewportSets;
    Record();
    const int smaller=scopepip::LensViewSide(scopepip::LensRadius(1280,720));
    Check(viewportSets==sets+1 && At<int>(SlotAt(3),0x3C)==smaller && Trace()==passThrough,"a resize: viewport 3 resized, no lens that recording");
    Record();
    Check(Trace()=="P0 T0a T0c P3 S " && Side()==smaller,"...then armed at the new side (no command: no lens view at that side yet)");
    Record();
    Check(Trace()=="P0 C0 T0a T0c P3 S ","...then the command");

    // The mission's cameras gone: the weak reference dropped, the camera made again.
    Teardown();
    Record();
    Check(factories==2 && lensControl.uses==1,"the mission's cameras gone: the lens camera made again");
    Join();
    Record();
    Check(Trace()=="P0 T0a T0c P3 S ","...and armed once it joined");

    // Viewport 0 not rendered (its camera did not lock) while the queue made the lens camera current: viewport 3's tail
    // is still never recorded, no command, taken off at the submit.
    {
        Control* saved=At<Control*>(SlotAt(0),0x10);
        control0.uses=0;
        alignas(16) void* w[2]={lensCam,&lensControl};++lensControl.weaks;SetCamera(SlotAt(3),w);
        const int before=allocated;
        Record();
        Check(Trace()=="P3 S " && allocated==before && !CurrentOf(SlotAt(3)),"an unarmed lens view never reaches the screen");
        control0.uses=1;
        Record();
        Check(Trace()=="P0 T0a T0c P3 S ","an unarmed lens view is no lens view for the next recording's command");
        control0.uses=1;(void)saved;
    }

    // The mission's reset: the weak reference let go (the control block deleted with its last weak).
    Teardown();
    Reset();
    Check(!lens.object && lensControl.weaks==0 && lensControl.deleted==1,"the reset lets the lens camera's control block go");

    // The camcorder's picture-in-picture (WantPip -> ArmPip): viewport 3 renders the camcorder's view into its share of the
    // main view, at the native rectangle (not the lens's local one), and its tail IS recorded (a split screen's second viewport).
    {
        const float world[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 7,8,9,1};
        const float share[4]={0.5f,0.25f,0.25f,0.25f};
        const int before=factories;
        WantPip(world,0.9f,share);
        Record();
        Check(factories==before+1 && !PipShown() && Trace()==passThrough,"the picture-in-picture wanted: the camera made, not armed before it joins");
        Join();
        Record();
        Check(Trace()=="P0 T0a T0c P3 T3a T3c S ","armed: viewport 3's world rendered and its tail recorded after viewport 0's");
        Check(PipShown(),"the picture-in-picture is shown once armed");
        {
            const Event* pipProject=Find(Kind::project,1);
            Check(pipProject && pipProject->c==lensCam && std::fabs(pipProject->fov-0.9f)<1e-6f,"viewport 3 renders the camera at the picture-in-picture's field");
            Check(std::memcmp(lensCam+0x220,world,64)==0,"...from the camcorder's own world matrix");
            int rect[4];
            camcorder::PixelRect(camcorder::Share{share[0],share[1],share[2],share[3]},1280,720,rect);
            Check(At<int>(SlotAt(3),0x34)==rect[0] && At<int>(SlotAt(3),0x38)==rect[1] && At<int>(SlotAt(3),0x3C)==rect[2] &&
                  At<int>(SlotAt(3),0x40)==rect[3],"...into its native rectangle on the screen (not the lens's local one)");
        }
        Check(!CurrentOf(SlotAt(3)),"taken off viewport 3 at the submit");
        SetPipBeforeHud(&SaveInset);
        Put<void*>(commandContext,0x90,commandContext);
        Record();
        Check(Trace()=="P0 T0a T0c P3 T3a T3c C- S ","preserve the inset after the native composite, before the HUD");
        RenderCommandFn fn=nullptr;
        std::memcpy(&fn,ring+16*(allocated-1),sizeof(fn));
        alignas(16) unsigned char native[0x10]{};
        Put<ID3D11DeviceContext*>(native,8,reinterpret_cast<ID3D11DeviceContext*>(native));
        if(fn==&PipCommand)fn(native,nullptr);
        Check(insetCommands==1,"the inset command receives the chain and inset rectangle");
        WantPip(nullptr,0.0f,nullptr);
        if(fn==&PipCommand)fn(native,nullptr);
        Check(!PipShown() && insetCommands==1,"a closed inset cancels its queued command immediately");
        WantPip(world,0.9f,share);
        SetSlotCamera(1,otherCam,&otherControl);
        Record();
        Check(!PipShown() && !Find(Kind::command),"a second local player joining releases the inset");
        SetSlotCamera(1,nullptr,nullptr);
        SetPipBeforeHud(nullptr);
        // The lens first: a wanted scope while the picture-in-picture is wanted.
        Want(cam0,kScopeFov);
        Record();
        Check(Trace().find("T3")==std::string::npos,"a scope wanted: the lens, not the picture-in-picture (viewport 3's tail never recorded)");
        stepfresh::See(stepfresh::Now()+stepfresh::kEveryStep+1);
        Record();
        Check(Trace()==passThrough && !PipShown(),"stale wants: neither");
        WantPip(nullptr,0.0f,nullptr);
        Record();
        Check(!PipShown(),"no picture-in-picture wanted");
        Teardown();
        Reset();
    }

    // Refusals: a split screen, viewport 3 in use, a camera that never joins. Logged once, until the reset.
    {
        const int base=factories;
        Want(cam0,kScopeFov);
        SetSlotCamera(1,otherCam,&otherControl);
        const int before=logs;
        Record();Record();
        Check(Refused() && logs==before+1 && Trace()=="P0 T0a T0c P1 T1a T1c S " && factories==base,"a split screen: refused once, no camera made, both players' views as they were");
        SetSlotCamera(1,nullptr,nullptr);
        Record();
        Check(Refused() && Trace()==passThrough,"...until the mission's reset");
        Reset();
        Check(!Refused(),"the reset forgets the refusal");
        Want(cam0,kScopeFov);

        Put<std::uint64_t>(SlotAt(3),0x20,1);
        Record();
        Check(Refused() && factories==base,"viewport 3 in use: refused");
        Put<std::uint64_t>(SlotAt(3),0x20,0);
        Reset();

        Want(cam0,kScopeFov);
        Record();
        Check(factories==base+1 && !Refused(),"made again after the reset");
        createdAt=GetTickCount64()-2*kJoinMs;
        Record();
        Check(Refused(),"a camera that never joins viewport 3: refused");
        Reset();
    }

    {
        // Drive the production alias mapper and native ownership model.
        // The stock join selects the real slot once, then only the copy
        // may ever contain the lens during recording.
        Main(1920,1080);Wire();stepfresh::See(10);
        image=reinterpret_cast<unsigned char*>(0x180000000ull);
        alignas(16) unsigned char layers[2][0x2A0]{};
        unsigned index=0;
        for(auto* c:{cam0,lensCam}) {
            Put<std::uintptr_t>(c,0,reinterpret_cast<std::uintptr_t>(image)+0x1769218);
            Put<void*>(c,0x178,layers[index++]);
            Put<std::uint64_t>(c,0x180,2);Put<std::uint64_t>(c,0x188,2);
        }
        const auto begin=[]() {
            Put<void*>(sys,0x2A0,nullptr);
            Check(picture::RefreshShadow(sys)==picture::Shadow::kOk,"bind real recording");
            Check(Recording()!=sys && picture::RecordSystem()==Recording(),"current System is the recording copy");
            for(unsigned i=0;i<4;++i) {
                const auto* rect=reinterpret_cast<const int*>(Slot(Recording(),i)+0x34);
                Check(SlotOf(Recording(),rect)==static_cast<int>(i) && SlotOf(sys,rect)==-1,"map the slot within the right System");
            }
        };
        const auto close=[]() {picture::KeepShadow();++fence;picture::CollectShadow();};
        Want(cam0,kScopeFov);
        const int count=factories;
        begin();Record();close();
        Check(factories==count+1 && followed==cam0,"factory follows real camera");
        Join();
        begin();Record();
        Check(Trace()=="P0 T0a T0c P3 S " && !CurrentOf(SlotAt(3)) && !CurrentOf(Slot(Recording(),3)),
              "handoff from native join clears its original weak slot once");
        close();
        const auto weak=lensControl.weaks;
        Check(lensLast,"previous lens ready");
        inFront=true;pipShown.store(true);
        SubmitHook(commandContext);
        Check(lensLast && PipShown(),"a first-half submit preserves both display histories");
        inFront=false;
        begin();Record();
        const auto* inset=Find(Kind::project,1);
        Check(Trace()=="P0 C0 T0a T0c P3 S " && inset && inset->c==picture::ShadowOf(lensCam) &&
              !CurrentOf(SlotAt(3)) && !CurrentOf(Slot(Recording(),3)),"private viewport and actual lens command");
        close();
        Check(lensControl.weaks==weak && lensControl.uses==1,"balanced alias weak and strong references");
        Teardown();Reset();picture::DropShadow();
        const float insetWorld[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 34,45,56,1};
        const float insetShare[4]={0.5f,0.25f,0.25f,0.25f};
        WantPip(insetWorld,.9f,insetShare);
        SetPipBeforeHud(&SaveInset);
        begin();Record();close();
        Check(followed==cam0 && !PipShown(),"inset created on the original main camera");
        Join();
        begin();Record();
        const auto* pip=Find(Kind::project,1);
        Check(PipShown() && Trace()=="P0 T0a T0c P3 T3a T3c C- S " && pip &&
              pip->c==picture::ShadowOf(lensCam) && std::fabs(pip->fov-.9f)<1e-6f &&
              At<float>(pip->c,0x250)==34 && !CurrentOf(SlotAt(3)),
              "private inset camera and continuation after native tail");
        close();
        SetPipBeforeHud(nullptr);
        WantPip(nullptr,0.f,nullptr);
        Teardown();Reset();picture::DropShadow();
    }
    std::printf("scope_lens: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
