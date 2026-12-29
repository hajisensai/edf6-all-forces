// A prop in the stock AI's worlds: what the agents steer round (Register) and what their paths go round (Graphs / Open).
//
// The paths: hkaiPathfindingUtil over the baked graph, whose faces under an object carry its group (ai_ground_logic.h). The
// obstacles below are not part of it.
//
// A dynamic obstacle of the local avoidance (the world's +0x20D0, hkaiCollisionAvoidance::System: 0xF27C0 -> 0xEA7C0 ->
// 0xD57780; the silhouettes that cut the graph are another system's): an agent whose path leads into one is pushed aside
// within a few metres of it, no path is searched round it (docs/notes/streamworld-props.md §5; the stock caller is the vehicles'
// ai_obstacle, 0x62C990 -> 0x62D066):
//   0xEBCE0(aiMgr [image+0x20B2AB8], std::shared_ptr<Obstacle>* out, int world, const Cinfo*) looks the world up
//   (0xEC8C0; none: out null), makes the obstacle (0xF2630: 0x70 bytes, ctor 0xEA500 copies the transform and adds every
//   point to a fresh point-cloud silhouette generator 0xD57EC0, synchronously: the cinfo's points are read before the call
//   returns) and queues a command at aiMgr+0x70 (0xEB780 -> 0xF27C0) that puts a second reference in the world's list at
//   +0x2110. The world drops an obstacle whose use count is 1 on its next step (0xF3AA0): the owner unregisters by letting
//   its own reference go.
// Cinfo (the stock frame's): +8 vec4 points (x, y, z, w; w unread by the generator: the stock fills it from its SGO
// record), +0x10 capacity, +0x18 count, +0x20 4x4 row matrix (the object's: rows x, y, z, translation, w 1), +0x60 an
// optional filter whose u16 +0x40 is the layer (null: 0xFFFF, every layer).
// Game thread (the Havok allocator's thread-local router; the stock calls it from an object's update). No fault handler.
#pragma once
#include "ai_ground_logic.h"
#include "edf_layout.h"
#include "memory.h"
#include "nav_changes.h"
#include "plugin_log.h"
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::aiobstacle {
constexpr std::size_t kAiMgr=0x20B2AB8;
constexpr unsigned kRegister=0xEBCE0;
// Through its call to 0xEC8C0 (the world lookup), rel32 included.
inline constexpr unsigned char kRegisterSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,
                                               0x89,0x7C,0x24,0x20,0x41,0x56,0x48,0x83,0xEC,0x50,0x49,0x8B,0xD9,0x48,0x8B,0xFA,
                                               0x4C,0x8B,0xF1,0x41,0x8B,0xD0,0xE8,0xB5,0x0B,0x00,0x00};
constexpr int kWorlds=2;            // the stock's two AI worlds (0 and 1: the character sizes)
constexpr std::uint32_t kMostPoints=16;

// The worlds: a list at the manager's +0x28 (a node: next +0, key +0x10, ai::World* +0x18: 0xEB8B0's walk of it), each with its
// graph's metadata at +0x28.
constexpr std::size_t kWorldList=0x28,kNodeWorld=0x18,kWorldMeta=0x28;
// The graphs' metadata, whole or none. Game thread, for this tick (a map's end takes the worlds down).
struct Graphs {
    const unsigned char* meta[kWorlds]{};
    int n=0;
    aiground::Baked Have(std::uint32_t record) const noexcept { return aiground::BakedIn(meta,n,record); }
};
inline Graphs GraphsNow() noexcept {
    Graphs g;
    const unsigned char* const mgr=At<unsigned char*>(image,kAiMgr);
    if(!mgr || !Readable(mgr,0x80))return {};
    const unsigned char* const head=At<unsigned char*>(mgr,kWorldList);
    if(!head || !Readable(head,8))return {};
    for(const unsigned char* node=At<unsigned char*>(head,0);node && node!=head;node=At<unsigned char*>(node,0)) {
        if(g.n==kWorlds || !Readable(node,kNodeWorld+8))return {};
        const unsigned char* const graph=At<unsigned char*>(node,kNodeWorld);   // the ai::World
        if(!graph || !Readable(graph,kWorldMeta+8))return {};
        const unsigned char* const meta=At<unsigned char*>(graph,kWorldMeta);
        if(!meta || !Readable(meta,0x14))return {};
        g.meta[g.n++]=meta;
    }
    return g;
}
// The record's object is destroyed (or, `open` false, stands again: 0xF39A0 writes the group's byte either way): queued as the
// stock's own destruction queues it, for every world's next step.
constexpr unsigned kMarkDestroyed=0xEC160;
inline constexpr unsigned char kMarkDestroyedHead[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57};
// The game's code is what this was written for: asked once, one line when it is not, and no ground is opened then.
inline bool OpenOk() noexcept {
    static aiground::Print print;
    return print.Ok([]{return Matches(kMarkDestroyed,kMarkDestroyedHead,sizeof kMarkDestroyedHead);},
                    []{Log("AIGROUND refused: EDF.dll's destroyed-object call (0xEC160) is not what this was written for: the paths keep going round fallen buildings");});
}
// A record's ground was opened: the walkers whose search failed on the graph as it was search again.
inline void Opened(std::uint32_t record) noexcept { if(GraphsNow().Have(record).any)navchanges::GraphChanged(); }
// False: not taken (no AI manager now, or OpenOk refuses).
inline bool Open(std::uint32_t record,bool open) noexcept {
    unsigned char* const mgr=At<unsigned char*>(image,kAiMgr);
    if(!mgr || !OpenOk())return false;
    reinterpret_cast<void(__fastcall*)(unsigned char*,int,bool)>(image+kMarkDestroyed)(mgr,static_cast<int>(record),open);
    if(open)Opened(record);
    return true;
}

struct alignas(16) Cinfo {
    std::uint64_t head=0;
    const float* points=nullptr;
    std::uint64_t capacity=0,count=0;
    float matrix[16]{};
    const void* filter=nullptr;
    std::uint64_t pad=0;
};
static_assert(offsetof(Cinfo,points)==8 && offsetof(Cinfo,count)==0x18 && offsetof(Cinfo,matrix)==0x20 && offsetof(Cinfo,filter)==0x60,
              "the stock cinfo's layout");

// One prop's references, one per world (null: that world has none).
struct Handle { unsigned char* ptr[kWorlds]{}; unsigned char* ctrl[kWorlds]{}; };
inline bool Held(const Handle& h) noexcept { for(int w=0;w<kWorlds;++w)if(h.ctrl[w])return true; return false; }

// The ring the commands go through, the manager's +0x70 (streamworld_props_logic.h kRingCells): cells the AI's thread handed back and nobody
// took yet +0x40 (0x51F00 adds, 0x51D00 takes them all), cells left to the writer +0x48.
constexpr std::size_t kRing=0x70,kRingBack=0x40,kRingLeft=0x48;
constexpr unsigned kRingTake=0x51D00;
inline constexpr unsigned char kRingTakeSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x8B,0x41,0x48,0x8B,0xFA,0x48,0x8B,0xD9,0x3B,0xC2,0x7D,0x28};
// How long (s of the game's) the AI's thread has been at its step: 0xEC1F0 adds each frame's time and clears it with the next step's command.
constexpr std::size_t kStepSince=0x68;

inline bool PrintsOk() noexcept {
    static aiground::Print print;
    return print.Ok([]{return Matches(kRegister,kRegisterSig,sizeof kRegisterSig) && Matches(kRingTake,kRingTakeSig,sizeof kRingTakeSig);},
                    []{Log("AIOBSTACLE refused: EDF.dll's obstacle registration (0xEBCE0) is not what this was written for");});
}

// Cells of the ring a command may take now without the game's thread waiting for the AI's; -1: no AI here. Game thread (the ring's writer).
inline int RingRoom() noexcept {
    const unsigned char* const mgr=At<unsigned char*>(image,kAiMgr);
    if(!mgr || !PrintsOk() || !Readable(mgr,0xE8))return -1;
    return At<int>(mgr,kRing+kRingLeft)+*reinterpret_cast<const volatile long*>(mgr+kRing+kRingBack);
}
inline double StepBehindMs() noexcept {
    const unsigned char* const mgr=At<unsigned char*>(image,kAiMgr);
    return mgr && Readable(mgr,0xE8) ? static_cast<double>(At<float>(mgr,kStepSince))*1000.0 : 0.0;
}

// Registers the hull `pts` (n x xyz, the object's own frame) under `matrix` in every world there is. The worlds it went
// into (0..kWorlds).
inline int Register(const float* pts,std::uint32_t n,const float matrix[16],Handle& out) noexcept {
    out=Handle{};
    if(n<3 || n>kMostPoints || !PrintsOk())return 0;
    unsigned char* const mgr=At<unsigned char*>(image,kAiMgr);
    if(!mgr || !Readable(mgr,0x80))return 0;
    alignas(16) float v[kMostPoints*4];
    for(std::uint32_t i=0;i<n;++i){v[i*4]=pts[i*3];v[i*4+1]=pts[i*3+1];v[i*4+2]=pts[i*3+2];v[i*4+3]=0.0f;}
    Cinfo c;
    c.points=v;c.capacity=n;c.count=n;
    std::memcpy(c.matrix,matrix,sizeof c.matrix);
    using Fn=void*(__fastcall*)(unsigned char*,void*,int,const Cinfo*);
    const auto fn=reinterpret_cast<Fn>(image+kRegister);
    int in=0;
    for(int w=0;w<kWorlds;++w) {
        alignas(16) unsigned char sp[16]{};
        fn(mgr,sp,w,&c);
        std::memcpy(&out.ptr[w],sp,8);
        std::memcpy(&out.ctrl[w],sp+8,8);
        if(out.ctrl[w])++in;
    }
    return in;
}

// Our references let go (the world drops the obstacle on its next step). A control block's dispose / free when ours was
// the last (the world already gone from it).
inline void Release(Handle& h) noexcept {
    for(int w=0;w<kWorlds;++w) {
        unsigned char* const c=h.ctrl[w];
        h.ptr[w]=h.ctrl[w]=nullptr;
        if(!c || InterlockedDecrement(reinterpret_cast<volatile long*>(c+8))!=0)continue;
        reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(c,0)[0])(c);
        if(InterlockedDecrement(reinterpret_cast<volatile long*>(c+0xC))==0)
            reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(c,0)[1])(c);
    }
}
}  // namespace crew::aiobstacle
