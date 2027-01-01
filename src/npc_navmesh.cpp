// The soldiers walk the stock navmesh through their own navigation agent (docs/re/npc-navmesh-re.md). Each human has an
// ai::Character at h+0x850 that the AI world steps every frame (0xE7C80): given a goal (0xE65A0) it finds a navmesh path
// and steers along it (+0x150), and with flag 0x80 it keeps the path's corners (0xE7990: +0x290 / +0x2A0). The stock
// soldier gives it its own goal every frame (MoveAndLook 0x5A2C6E, the route state 0x584F6D) and turns from walls by
// 0x58F7E0 (0x5A2DDB). Those three calls are redirected: an agent the plugin walked within npc::navmesh::kClaimFrames
// keeps the plugin's goal, and its wall slide is stepped once a frame by the plugin (Slide), on the plugin's heading.
// All addresses are RVAs into EDF.dll 0x678CCB46.
#include "npc_navmesh.h"
#include "stream_navigation.h"
#include "ai_obstacle.h"
#include "nav_changes.h"
#include "edf_layout.h"
#include "config.h"
#include "memory.h"
#include "plugin_log.h"
#include "scene.h"
#include <atomic>
#include <intrin.h>
#include <cstring>
#include <iterator>

namespace crew::navmesh {
namespace {
using npc::navmesh::Corner;
constexpr std::size_t kAgent=0x850;        // human: the ai::Character (shared_ptr's object; control block +0x858)
constexpr std::size_t kSteers=0x1D54;      // human byte: the stock walk follows the agent's steering (0x57E7FD)
constexpr std::size_t kFlags=0x68;         // agent: flags (0x80: keep the corners, E7990)
constexpr std::uint32_t kKeepCorners=0x80;
constexpr std::size_t kSteer=0x150;        // agent: the velocity the navigator wants (E7C80 from hkaiCharacter+0x90)
constexpr std::size_t kCornerData=0x290,kCornerCapacity=0x298,kCornerCount=0x2A0;   // agent: the corners' vector
constexpr std::size_t kStepFlags=0xE8;     // agent: the flags as the world's step took them (E7C80); 2: a search to start (E8220)
constexpr std::uint32_t kSearch=2;         // flags: a goal given, its search not started
constexpr std::size_t kNavigator=0x1E0;    // agent: the hkaiNavigator
constexpr std::size_t kNavRequest=0x210;   // hkaiNavigator: its path request (B7DE10 makes it, B7C8A0 lets it go once answered)
constexpr std::size_t kSlideOut=0x20;      // 0x58F7E0's out: int state, byte jump at +4, the heading at +0x10
constexpr std::size_t kCreateParamGoalRadius=0x84;   // 0xEBA20 param: m_goalReachedRadius (2.0f in 0x56E0A0 -> 0xE7170 -> 0xB7EF80)

constexpr unsigned kSetGoal=0xE65A0;       // ai::Character::SetGoal(agent, float4* goal)
constexpr unsigned kWallSlide=0x58F7E0;    // human wall slide / jump (h, out, float4* heading)
constexpr unsigned kCreateAgent=0xEBA20;   // ai::World::CreateCharacter(world, &out, navIdx, &param)
constexpr unsigned kOpenGround=aiobstacle::kMarkDestroyed;   // the AI manager's "this record's object is destroyed" (mgr, record, bool)
struct Site { unsigned at,target; };
constexpr Site kSites[]={
    {0x5A2C6E,kSetGoal},      // MoveAndLook: the stock soldier's goal
    {0x584F6D,kSetGoal},      // the route state 0x584D30: the script route's goal
    {0x5A2DDB,kWallSlide},    // MoveAndLook: the wall slide on the stock heading
    {0x126983,kOpenGround},   // a map object's hit points gone
    {0x11E935,kOpenGround},   // ...one that falls with another
    {0x56E1A6,kCreateAgent},  // SoldierBase agent init: clamp 2.0 m goal-reached radius so scripted routes do not stall short
};
struct Signature { std::size_t rva; unsigned char bytes[16]; std::size_t size; };
const Signature kSignatures[]={
    {kSetGoal,{0xF3,0x0F,0x10,0x41,0x50,0x0F,0x2E,0x02},8},                     // movss xmm0,[rcx+0x50]; ucomiss xmm0,[rdx]
    {kWallSlide,{0x48,0x8B,0xC4,0x55,0x53,0x56},6},                             // mov rax,rsp; push rbp/rbx/rsi
    {kCreateAgent,{0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57},11}, // push rbp/rbx/rsi/rdi/r12/r14/r15
    {0x56E198,{0xF3,0x0F,0x10,0x05,0x18,0x88,0x6C,0x01,0xF3,0x41,0x0F,0x11,0x43,0xCC},14}, // movss [r11-0x34], 2.0f
    {0x5A2C13,{0x48,0x8B,0x89,0x50,0x08,0x00,0x00},7},                          // MoveAndLook: mov rcx,[rcx+0x850]
    {0x5A2CC0,{0x80,0xBB,0x54,0x1D,0x00,0x00,0x00},7},                          // cmp byte [rbx+0x1D54],0
    {0x5A2D35,{0x0F,0x10,0xB0,0x50,0x01,0x00,0x00},7},                          // movups xmm6,[rax+0x150]: the steering
    {0x5A2DC8,{0x4C,0x8D,0x44,0x24,0x30,0x66,0x0F,0x7F,0x74,0x24,0x30,0x48,0x8D,0x54,0x24,0x60},16},   // the slide's heading / out
    {0x584F37,{0x48,0x8B,0x8B,0x50,0x08,0x00,0x00},7},                          // the route state: mov rcx,[rbx+0x850]
    {0x57E7F3,{0x80,0xB9,0xF0,0x1E,0x00,0x00,0x00,0x0F,0x94,0xC0,0x88,0x81,0x54,0x1D,0x00,0x00},16},   // +0x1D54 = (+0x1EF0 == 0)
    {0xE79B2,{0x4C,0x89,0xA1,0xA0,0x02,0x00,0x00,0xF6,0x41,0x68,0x80},11},      // E7990: count = 0; test flags,0x80
    {0xE7A15,{0x48,0x81,0xC3,0x88,0x02,0x00,0x00},7},                           // add rbx,0x288: the vector
    {0xE7AEB,{0x48,0x8B,0x43,0x18,0x48,0x8B,0xC8,0x48,0xC1,0xE1,0x04,0x48,0x03,0x4B,0x08},15},   // count +0x18, data +8
    {0xE7CE3,{0x89,0x8B,0xE8,0x00,0x00,0x00},6},                                // E7C80: mov [rbx+0xE8],ecx: the step's flags
    {0xE830F,{0x48,0x8B,0x8B,0xE0,0x01,0x00,0x00},7},                           // E8220: mov rcx,[rbx+0x1E0]: the navigator
    {0xB7AED8,{0x48,0x39,0xBB,0x10,0x02,0x00,0x00,0x40,0x0F,0x95,0xC7,0xFF,0xC7},13},   // no path: state 1, 2 with a request out
    {0xB7CAD6,{0x48,0xC7,0x83,0x10,0x02,0x00,0x00,0x00,0x00,0x00,0x00},11},     // B7C8A0, the answer handed over: the request gone
    {0xE7F17,{0x0F,0x11,0xB3,0x50,0x01,0x00,0x00},7},                           // E7C80: movups [rbx+0x150],xmm6
};

using SetGoalFn=void(__fastcall*)(void* agent,const float* goal);
using WallSlideFn=void(__fastcall*)(void* h,void* out,const float* heading);
using OpenGroundFn=void(__fastcall*)(unsigned char* mgr,int record,bool open);
using CreateAgentFn=void*(__fastcall*)(void* aiWorld,void* out,unsigned navIdx,void* param);
SetGoalFn setGoal=nullptr;
WallSlideFn wallSlide=nullptr;
CreateAgentFn createAgent=nullptr;
OpenGroundFn openGround=nullptr;
bool ready=false;

// The agents the plugin walks: open addressing on the agent's address, the frame (+1) it was last walked. A slot is never
// emptied: one gone stale (ClaimFresh false) is taken by the next agent that needs one.
constexpr std::size_t kSlots=1024,kProbe=32;
struct Claim { std::atomic<const void*> agent{nullptr}; std::atomic<std::uint64_t> frame{0}; };
Claim claims[kSlots];
std::size_t SlotOf(const void* agent) noexcept {
    auto v=reinterpret_cast<std::uintptr_t>(agent)>>4;
    v^=v>>17;v*=0x9E3779B97F4A7C15ull;
    return static_cast<std::size_t>(v>>40)&(kSlots-1);
}
Claim* FindClaim(const void* agent) noexcept {
    for(std::size_t i=0,s=SlotOf(agent);i<kProbe;++i,s=(s+1)&(kSlots-1)) {
        const void* a=claims[s].agent.load(std::memory_order_relaxed);
        if(!a)break;
        if(a==agent)return &claims[s];
    }
    return nullptr;
}
bool Claimed(const void* agent) noexcept {
    const Claim* c=FindClaim(agent);
    return c && npc::navmesh::ClaimFresh(c->frame.load(std::memory_order_relaxed),GameFrame());
}
void Hold(const void* agent) noexcept {
    const std::uint64_t now=GameFrame(),stamp=now+1;
    std::size_t free=kSlots;
    for(std::size_t i=0,s=SlotOf(agent);i<kProbe;++i,s=(s+1)&(kSlots-1)) {
        const void* a=claims[s].agent.load(std::memory_order_relaxed);
        if(a==agent){claims[s].frame.store(stamp,std::memory_order_relaxed);return;}
        if(free==kSlots && (!a || !npc::navmesh::ClaimFresh(claims[s].frame.load(std::memory_order_relaxed),now)))free=s;
        if(!a)break;
    }
    if(free==kSlots)return;   // 32 live agents on one probe: this one stays the stock's (its goal is given anyway)
    claims[free].frame.store(stamp,std::memory_order_relaxed);
    claims[free].agent.store(agent,std::memory_order_relaxed);
}

void __fastcall SetGoalHook(void* agent,const float* goal) {
    if(ready && agent && Claimed(agent))return;   // the plugin's goal stands (it gives it every frame it walks)
    setGoal(agent,goal);
}
void* __fastcall CreateSoldierAgentHook(void* aiWorld,void* out,unsigned navIdx,void* param) {
    if(ready && param) {
        __try {
            auto* p=static_cast<unsigned char*>(param);
            const float clamped=npc::navmesh::SoldierGoalRadius(At<float>(p,kCreateParamGoalRadius));
            std::memcpy(p+kCreateParamGoalRadius,&clamped,sizeof(clamped));
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
    }
    return createAgent(aiWorld,out,navIdx,param);
}
void __fastcall OpenGroundHook(unsigned char* mgr,int record,bool open) {
    openGround(mgr,record,open);
    if(open && record>=0)aiobstacle::Opened(static_cast<std::uint32_t>(record));
}
void __fastcall WallSlideHook(void* h,void* out,const float* heading) {
    if(ready && h) {
        const void* agent=At<const void*>(static_cast<unsigned char*>(h),kAgent);
        if(agent && Claimed(agent)) {
            // The plugin steps it on its own heading (Slide): stepped here too it would run twice as fast. The out as the
            // function leaves it with nothing to do (state 0, no jump, heading 0 0 0 1).
            std::memset(out,0,kSlideOut);
            const float one=1.0f;
            std::memcpy(static_cast<unsigned char*>(out)+0x1C,&one,4);
            return;
        }
    }
    wallSlide(h,out,heading);
}

bool CallsTarget(const Site& s) noexcept {
    const unsigned char* p=image+s.at;
    if(!Readable(p,5) || p[0]!=0xE8)return false;
    std::int32_t rel;
    std::memcpy(&rel,p+1,4);
    return p+5+rel==image+s.target;
}

Corner corners[npc::navmesh::kMaxCorners];   // the agent's corners this Walk read (Step::corners)

// The agent's corners, copied (the vector is rebuilt by the world step: read once, used from the copy).
int ReadCorners(const unsigned char* agent) noexcept {
    int n=0;
    __try {
        const auto* data=At<const Corner*>(agent,kCornerData);
        n=npc::navmesh::Usable(data,At<std::int64_t>(agent,kCornerCount),At<std::int64_t>(agent,kCornerCapacity));
        if(n>0)std::memcpy(corners,data,sizeof(Corner)*static_cast<std::size_t>(n));
        n=npc::navmesh::Usable(corners,n,n);
    } __except(EXCEPTION_EXECUTE_HANDLER){n=0;}
    return n;
}
bool ReadAgent(const unsigned char* h,unsigned char** agent) noexcept {
    __try {
        *agent=At<unsigned char*>(h,kAgent);
        return *agent && h[kSteers]!=0;
    } __except(EXCEPTION_EXECUTE_HANDLER){*agent=nullptr;return false;}
}
// The goal given (every frame the plugin walks the agent: E65A0 marks the agent wanted each call, +0x198's +0x58, and
// searches again only for a goal that changed) and the corners kept.
bool Give(unsigned char* agent,const float* goal,float* steer) noexcept {
    alignas(16) const float g[4]={goal[0],goal[1],goal[2],0.0f};
    __try {
        auto* flags=reinterpret_cast<volatile long*>(agent+kFlags);
        if(!(*flags&static_cast<long>(kKeepCorners)))_InterlockedOr(flags,static_cast<long>(kKeepCorners));
        setGoal(agent,g);
        std::memcpy(steer,agent+kSteer,12);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    return true;
}
// The same goal searched for again (SearchAgain): 0xE65A0 marks a search only for a goal that differs from the one it has, so it
// is given one beside it first. No step of the world runs in between: the agent only ever searches for its own.
void Search(unsigned char* agent,const float* goal) noexcept {
    alignas(16) const float beside[4]={goal[0]+0.25f,goal[1],goal[2],0.0f},g[4]={goal[0],goal[1],goal[2],0.0f};
    __try { setGoal(agent,beside);setGoal(agent,g); } __except(EXCEPTION_EXECUTE_HANDLER){}
}
// Whether the agent's search is still to come back: asked for and not started, or started and not answered.
bool SearchUnderWay(const unsigned char* agent) noexcept {
    __try {
        if((At<std::uint32_t>(agent,kFlags)|At<std::uint32_t>(agent,kStepFlags))&kSearch)return true;
        const auto* nav=At<const unsigned char*>(agent,kNavigator);
        return nav && At<const void*>(nav,kNavRequest)!=nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Changed(float x,float z,float endX,float endZ) noexcept {
    return navchanges::Affected(x,z,endX,endZ,npc::navigation::Profile{}.radius);
}
}  // namespace

const char* PathName(npc::navmesh::Path p) noexcept {
    switch(p) {
    case npc::navmesh::Path::pending: return "pending";
    case npc::navmesh::Path::reach: return "reach";
    case npc::navmesh::Path::partial: return "partial";
    case npc::navmesh::Path::none: break;
    }
    return "none";
}


bool Ready() noexcept { return ready; }

void ReleaseGoal(const unsigned char* h) noexcept {
    // Keep the key so a collision chain remains searchable. Only the game thread changes claims.
    const auto* agent=At<const void*>(h,kAgent);
    if(agent)if(auto* c=FindClaim(agent))c->frame.store(0,std::memory_order_relaxed);
}

bool Install() noexcept {
    static bool tried=false;
    if(tried)return ready;
    tried=true;
    bool profile=true;
    __try {
        for(const auto& s:kSignatures)profile=profile && Matches(s.rva,s.bytes,s.size);
        for(const auto& s:kSites)profile=profile && CallsTarget(s);
    } __except(EXCEPTION_EXECUTE_HANDLER){profile=false;}
    int done=0;
    if(profile) {
        setGoal=reinterpret_cast<SetGoalFn>(image+kSetGoal);
        wallSlide=reinterpret_cast<WallSlideFn>(image+kWallSlide);
        createAgent=reinterpret_cast<CreateAgentFn>(image+kCreateAgent);
        openGround=reinterpret_cast<OpenGroundFn>(image+kOpenGround);
        for(const auto& s:kSites) {
            void* hook=s.target==kSetGoal ? reinterpret_cast<void*>(&SetGoalHook)
                     : s.target==kWallSlide ? reinterpret_cast<void*>(&WallSlideHook)
                     : s.target==kOpenGround ? reinterpret_cast<void*>(&OpenGroundHook)
                     : reinterpret_cast<void*>(&CreateSoldierAgentHook);
            bool changed=false;
            if(RedirectCall(image+s.at,image+s.target,hook,changed))++done;
            else Log("NAVMESH call %#x %s",s.at,changed ? "half patched" : "not patched");
        }
    }
    // A redirect that fails leaves the hooks passing every call through (`ready` false): the stock goal and slide stay
    // the stock's everywhere, and the soldiers walk the grid router.
    ready=done==static_cast<int>(std::size(kSites));
    Log("HOOK npc navmesh=%d (profile=%d, %d/%d calls, config=%d): the soldiers walk the stock navmesh",ready,profile,done,
        static_cast<int>(std::size(kSites)),Cfg().npcNavmesh);
    return ready;
}

Outcome Walk(unsigned char* h,npc::navmesh::Track& t,const float* pos,const float* to,float stop,ULONGLONG ms,
             const Hull& hull,FloorFn floor,Step& out) noexcept {
    using namespace npc::navmesh;
    if(!ready || !Cfg().npcNavmesh || hull.object || !Finite3(pos) ||
       !Finite3(to))return Outcome::grid;
    unsigned char* agent=nullptr;
    if(!ReadAgent(h,&agent))return Outcome::grid;
    if(agent!=t.agent)t=Track{};
    float baked[3];
    if(!streamnav::BakedGoal(pos,to,stop,baked)) {
        Hold(agent);
        t.hasSent=false;
        return Outcome::grid;
    }
    to=baked;
    if(GoalMoved(t.hasSent,t.asked,to,pos)) {
        float goal[3];
        floor(to,goal);
        Retarget(t,agent,to,goal,ms);
    }
    Hold(agent);
    float steer[3]{};
    if(!Give(agent,t.sent,steer))return Outcome::grid;
    // On the goal: stands (the agent stays the plugin's while its MoveTo is called: the stock does not walk it off).
    const float flat=Flat(pos[0],pos[2],to[0],to[2]);
    if(std::isfinite(stop) && flat<=stop && std::fabs(pos[1]-t.sent[1])<kReachRise) {
        Restart(t.progress);
        return Outcome::stand;
    }
    const int n=ReadCorners(agent);
    const Path path=Judge(t,corners,n,ms);
    const int k=n>=2 ? NextCorner(corners,n,pos) : 0;
    const float left=n>=2 ? PathLeft(corners,n,pos,k) : flat;
    // The baked path still provides the exit. Never clear the grid search here:
    // MoveTo invalidates it once on the transition, and A* continues across frames.
    t.changedGround=navchanges::Any() && ChangedAhead(corners,n,k,pos,steer,t.sent,path,t.changedGround,Changed);
    // Track per-step navmesh walker count so high-load scenes can stagger HullClear object rays.
    static ULONGLONG walkStep=~0ull;
    static unsigned walksThisStep=0,prevWalks=0;
    const ULONGLONG curStep=GameFrame();
    if(curStep!=walkStep) {
        prevWalks=walksThisStep;
        walksThisStep=0;
        walkStep=curStep;
    }
    ++walksThisStep;
    ULONGLONG hullInterval=kHullEveryMs;
    if(Cfg().npcAiStagger && prevWalks>32 && GridUntil(t)<=ms) {
        // Scale from 100 ms up to 350 ms under heavy soldier counts, with per-soldier phase jitter to avoid bursts.
        const ULONGLONG extra=prevWalks>256 ? 250ull : static_cast<ULONGLONG>(prevWalks-32)*250ull/224ull;
        const ULONGLONG phase=(reinterpret_cast<std::uintptr_t>(h)>>5)&31ull;
        hullInterval=kHullEveryMs+extra+phase;
    }
    // The vehicles' bodies are not in the navmesh: the path ahead checked (every kHullEveryMs, while walking it or round
    // a vehicle; a stall's spell is the grid router's alone). Blocked, the grid router walks round until it is clear.
    if(hull.clear && n>=2 && ms>=t.gridUntil && ms-t.hullAt>=hullInterval) {
        t.hullAt=ms;
        const int blocked=BlockedCorner(corners,n,pos,k,[&hull](const float* a,const float* b) noexcept {
            return hull.clear(hull.object,a,b);
        });
        if(Cfg().debug && blocked>=0 && GridUntil(t)<=ms)
            Log("NAVMESH %p: a vehicle on the leg to corner %d/%d, the grid router walks round",h,blocked,n);
        HullChecked(t,blocked>=0,ms);
    }
    Router router=t.changedGround ? Router::grid : Choose(path,left,GridUntil(t),ms);
    if(StillBlocked(t.blockedLeg,path,pos,k ? &corners[k] : nullptr))router=Router::grid;
    if(router==Router::navmesh && Stalled(t.progress,pos,ms)) {
        if(path==Path::partial && k)t.blockedLeg=BlockedLeg{true,{pos[0],pos[1],pos[2]},corners[k]};
        t.gridUntil=ms+kGridMs;
        router=Router::grid;
        Log("NAVMESH %p: stalled %llu ms %s at %.1f m left (%d corners), the grid router walks %llu ms",h,
            static_cast<unsigned long long>(kStallMs),PathName(path),left,n,static_cast<unsigned long long>(kGridMs));
    }
    if(SearchAgain(t,path,router==Router::grid,SearchUnderWay(agent),navchanges::Graph(),SearchPhase(reinterpret_cast<std::uintptr_t>(h)),ms))
        Search(agent,t.sent);
    if(Cfg().debug && ms-t.logAt>=5000) {
        t.logAt=ms;
        Log("NAVMESH %p: %s, %d corners, next %d, %.1f m left, steer %.2f %.2f, %s",h,PathName(path),n,k,left,steer[0],
            steer[2],router==Router::navmesh ? "navmesh" : t.changedGround ? "grid (changed ground)" : "grid");
    }
    t.path=path;
    if(router==Router::grid){Restart(t.progress);return Outcome::grid;}
    // A coincident corner on a different floor can have no horizontal
    // heading for many ticks. This is still a walk request. Restarting its
    // progress here prevented Stalled from ever handing it to the grid.
    if(!Heading(steer,n>=2 ? corners : nullptr,n,k,pos,out.dir))return Outcome::stand;
    out.left=left;
    out.path=path;
    if(n>=2) {
        out.way[0]=corners[k].x;out.way[1]=corners[k].y;out.way[2]=corners[k].z;
        out.corners=corners+k;out.count=n-k;
    } else {
        out.way[0]=pos[0]+out.dir[0];out.way[1]=pos[1];out.way[2]=pos[2]+out.dir[2];
        out.corners=nullptr;out.count=0;
    }
    return Outcome::walk;
}

bool Slide(unsigned char* h,const float* pos,float* dir,bool* jump) noexcept {
    *jump=false;
    if(!ready || !Cfg().npcNavmesh || !streamnav::Native(pos))return false;
    const void* agent=nullptr;
    __try { agent=At<const void*>(h,kAgent); } __except(EXCEPTION_EXECUTE_HANDLER){agent=nullptr;}
    if(!agent || !Claimed(agent))return false;
    alignas(16) unsigned char result[kSlideOut]{};
    alignas(16) const float heading[4]={dir[0],0.0f,dir[2],0.0f};
    __try { wallSlide(h,result,heading); } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    std::int32_t state;
    std::memcpy(&state,result,4);
    if(!state)return true;
    float turned[3];
    std::memcpy(turned,result+0x10,12);
    npc::navmesh::ApplySlide(pos,turned,result[4]!=0,dir,jump,Changed);
    return true;
}

int PathAhead(const unsigned char* h,const float* pos,float* out,int most) noexcept {
    unsigned char* agent=nullptr;
    if(!ready || !ReadAgent(h,&agent))return 0;
    const int n=ReadCorners(agent);
    if(n<2)return 0;
    int k=0;
    for(int i=npc::navmesh::NextCorner(corners,n,pos);i<n && k<most;++i,++k) {
        out[k*3]=corners[i].x;out[k*3+1]=corners[i].y;out[k*3+2]=corners[i].z;
    }
    return k;
}
}  // namespace crew::navmesh
