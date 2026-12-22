// The stream world objects probe (docs/streamworld-objects-re.md; streamworld_objects.h). Asked for by the autopilot
// alone (EDF6VehicleCrew_StreamWorldObjectsV1): nothing of it runs otherwise but one atomic load a frame.
//
// The sequence is the map load's own (§1), one building at a time:
//   1. Preload (worker thread, or the game thread for the comparison): 0x111020(out, local, mapb, mapo, MapResource,
//      MapMgr) -> 0x1169B0(0, out, local, mapb, mapo, MapResource, MapMgr) on a fragment of the plugin's (a fake mapb /
//      mapo header, one record, its def, its mapo entry, one part: swobj::BuildFragment). The worker sets up its Havok
//      memory router the way the map's own WorkThread_MapPreLoad (0x11D820) does: 0x979C10 ctor, [0x20B73C8] slot 3
//      threadInit(router, 3), 0x97E510 install; after, 0x97E3E0, slot 4 threadQuit(router, 3), 0x979C40 dtor.
//   2. The object (game thread, TP::kAfterHudPublish: after the frame's physics steps): cinfo 0x125AF0(cinfo, entry,
//      external id), +0x30 MapMgr, +0x38 0x52720(SGO), +0x40 record, +0x48 def, +0x60 the Preload; 0x111C50(scene,
//      &weak, matrix, cinfo) gives a weak_ptr (the scene owns the object).
//   3. Preload_Structure slot 0 (0x159310: attach, the Havok bodies added) on the game thread.
//   Not done (§2, §3): MapMgr +0xD8 (0x112ED0), MapMgr +0x140 (0x119750), the network group (0x75F920).
// Removal: scene Delete (0x118A1B0) -> the weak_ptr expires (the object's dtor 0x126640 calls Preload slot 1, detach)
// -> the Preload's shared_ptr released (its dtor) -> the fragment freed.
// streamworld_logic.h names locals `far`: before any Windows header (its empty far / near macros).
#include "streamworld_props_logic.h"
#include "streamworld_objects.h"
#include "streamworld_objects_logic.h"
#include "building_structure_runtime.h"
#include "cull_queue.h"
#include "camcorder.h"
#include "camcorder_capture.h"
#include "debug_spawn.h"
#include "edf41classes.h"
#include "edf_layout.h"
#include "frame_pacing.h"
#include "heli.h"
#include "hud.h"
#include "map_packs.h"
#include "map_spawn.h"
#include "memory.h"
#include "netprobe.h"
#include "plugin_log.h"
#include "scene.h"
#include "scene_object.h"
#include "streamworld_props.h"
#include <Windows.h>
#include <psapi.h>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <new>
#include <vector>

namespace crew {
namespace {
using swobj::ModelStats;
using swobj::Request;
using swobj::RoundStats;

// The map (terrain_props.cpp has the same).
constexpr std::size_t kMapMgr=0x20B2990,kMgrMapb=0x10,kMgrMapo=0x18,kMgrResource=0x28,kMgrObjects=0x140,kMgrObjectCount=0x150;
constexpr std::size_t kResourceCache=0x60;
constexpr std::size_t kMostRecords=1u<<20;
// The calls (entry bytes read off EDF.dll 0x678CCB46).
constexpr unsigned kMakePreload=0x111020,kCinfoCtor=0x125AF0,kSetSgo=0x52720,kFactory=0x111C50,kLookup=0x18DD30;
constexpr unsigned kHktType=0x176AB48,kModelType=0x176AB40;   // L"hkt", L"mb": the type names 0x18DD30 takes
constexpr unsigned kPreloadVtbl=0x176C168,kPreloadAttach=0x159310,kPreloadDetach=0x159370;
// MapMgr +0xD8: std::unordered_map<Preload*, MapObject*> (list head +8, size +0x10, buckets +0x18, mask +0x30). The stock
// pass 2 fills it right before Preload slot 0 (0x11B5D0 try_emplace, node +0x18 = the object); slot 0 -> 0x17DD40 a
// part's havok_Body -> internal_UpdateProperty's lambda 0x17D7D0 reads it back at 0x17D875 (0x11E790 find, key
// havok_Body +0xC8 = the Preload, set by 0x17EAC0 from 0x1585EC) and dereferences the result unchecked at 0x17D87A.
// The game only clears it whole (0x124D50 at the map's teardown); this probe erases its own nodes (0x1243D0, a range).
constexpr std::size_t kMgrPreloadMap=0xD8,kMapNodeNext=0,kMapNodeKey=0x10,kMapNodeValue=0x18;
constexpr unsigned kMapInsert=0x112ED0,kMapFind=0x11E790,kMapErase=0x1243D0,kPropertyRead=0x17D86E;
const unsigned char kMapInsertSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57};
const unsigned char kMapFindSig[]={0x4C,0x8B,0xD1,0x44,0x0F,0xB6,0xCA,0x49,0xBB,0xB3,0x01,0x00,0x00,0x00,0x01,0x00};
const unsigned char kMapEraseSig[]={0x40,0x55,0x56,0x41,0x56,0x48,0x83,0xEC,0x40,0x49,0x8B,0xE8,0x4C,0x8B,0xF2,0x48};
// mov rcx,[MapMgr]; call 0x11E790; mov rdx,[rax+0x30]: the read this probe's attach depends on, as described above
const unsigned char kPropertyReadSig[]={0x48,0x8B,0x0D,0x1B,0x51,0xF3,0x01,0xE8,0x16,0x0F,0xFA,0xFF,0x48,0x8B,0x50,0x30};
const unsigned char kMakePreloadSig[]={0x40,0x53,0x48,0x83,0xEC,0x40,0x48,0x8B,0x44,0x24,0x78,0x48,0x8B,0xD9,0x48,0x89};
const unsigned char kCinfoCtorSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x48};
const unsigned char kSetSgoSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xDA,0x48,0x8B,0xF9};
const unsigned char kFactorySig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x20,0x57};
const unsigned char kLookupSig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C};
const unsigned char kAttachSig[]={0x48,0x89,0x5C,0x24,0x10,0x56,0x48,0x83,0xEC,0x20,0x33,0xDB,0x48,0x8B,0xF1,0x48};
const unsigned char kDetachSig[]={0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x33,0xFF,0x48,0x8B,0xD9,0x48};
const unsigned char kHktTypeBytes[]={'h',0,'k',0,'t',0,0,0};
const unsigned char kModelTypeBytes[]={'m',0,'b',0,0,0};
// A collision entry's body in the world (0x17E720, the test havok_Body::Detach's lambda 0x17EE50 makes before taking it
// out): the body handle's world (+0x100 -> +0x58) has its id (+0xF0) added, or queued to be.
constexpr unsigned kInWorld=0x17E720;
const unsigned char kInWorldSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x48,0x8B,0xD9};
// The Preload_Structure (0x157580) and the MapObject (0x125C80).
constexpr std::size_t kPreloadIndex=0x3C,kPreloadRender[3]={0xC0,0x180,0x240},kRenderUmbra=0x10,kPreloadPartCount=0x320;
// The parts (slot 0 0x159310 walks them): Preload +0x310 an array of 0x120-byte parts, each a map::havok_Body first
// (ctor 0x17C9F0): its first collision entry inline at +0x18 (its body +0x98), further ones in the list at +0xA8
// (head, +0xB0 their count; docs/streamworld-re.md 11.4), +0xC8 the owner (the Preload).
constexpr std::size_t kPreloadParts=0x310,kPartStride=0x120,kFirstEntry=0x18,kFirstEntryBody=0x98,kBodyEntries=0xA8,
                      kBodyEntryCount=0xB0,kBodyOwner=0xC8;
// The entry list is a std::list<Info> (node +0 next; the Info inline at +0x10: 0x17DF70 passes node +0x10), the Info's
// body handle at +0x80 (0x17CD80 moves it in; Detach leaves it, the Preload's dtor lets it go).
constexpr std::size_t kNodeInfo=0x10,kInfoBody=0x80;
constexpr std::uint64_t kMostParts=256,kMostEntries=4096;
constexpr std::size_t kPreloadSpan=0x340-0x10;
constexpr std::size_t kObjDestroyed=0x188,kObjHp=0x19C,kObjRecord=0x1A8,kObjSpan=0x200;
// cinfo (0x125AF0): +0x30 MapMgr, +0x38 SGO, +0x40 record, +0x48 def, +0x60 Preload; at least 0x68 (the stock frame).
constexpr std::size_t kCinfoSize=0x100,kCinfoMgr=0x30,kCinfoSgo=0x38,kCinfoRecord=0x40,kCinfoDef=0x48,kCinfoPreload=0x60;
// Havok (streamworld_shift.cpp has the same).
constexpr std::size_t kHavokGlobal=0x20B2958,kHolders[2]={0x68,0x188};
constexpr std::size_t kBodies=0x38,kBodyCount=0x40,kBodySize=0xB0,kBodyId=0x50,kBodyFlags=0x54;
constexpr std::uint32_t kMostBodies=1u<<20;
constexpr std::size_t kUpdateCount=0x458;
// The schedule.
constexpr int kPerFrame=4;                                  // Preloads / objects a frame on the game thread (§4)
constexpr ULONGLONG kSceneMs=60000,kReadyMs=3000,kSettleMs=1500,kDamageMs=1000,kExpireMs=15000,kReleaseMs=500,kWorkerMs=60000,
                    kDrainMs=120000;
// The down ray ends kRoofClear over the slot's ground point: the map's ground pieces carry the buildings' collision layer
// (Preload_Fmex and Preload_Structure both take filter 0x106120, 0x152EA7 / 0x157EA7), so a ray down to the ground meets
// it on the building layer too (docs/streamworld-objects-re.md §5.4).
constexpr float kRayUp=300.0f,kRoofClear=0.5f,kRayAcross=40.0f,kRayAcrossHeight=2.0f;
// A building's origin need not be under its roof (a courtyard block's or an L's middle is open: the generated buildings,
// docs/streamworld-buildings.md): the down ray then misses a building that has a roof. So a second ray goes down just
// inside the wall the across ray met (it runs +x: kRoofInside further on), ending kRayAcrossHeight over the slot's ground
// point, above the ground there on the flat range and below any roof over a wall that ray hit at that height.
constexpr float kRoofInside=0.5f;
// The orientation shots (Request::shot): the fixed view held this long before its photo (the camera's move and the
// streaming done), a photo's write waited for at most this long, survey rows cast a tick (kSurveySide rays each).
constexpr ULONGLONG kShotSettleMs=1500,kShotSaveMs=10000;
constexpr int kSurveyRowsPerTick=5;
constexpr float kSurveyBelow=10.0f;   // the survey's rays end this far under the slot's ground point
constexpr std::size_t kSlotStride=(swobj::kFragmentMost+kCinfoSize+63)&~std::size_t{63};

struct Shared { void* ptr; unsigned char* ctrl; };
using MakePreloadFn=Shared*(__fastcall*)(Shared*,std::uint32_t,const void*,const void*,void*,void*);
using CinfoCtorFn=void*(__fastcall*)(void*,const void*,std::uint32_t);
using SetSgoFn=void*(__fastcall*)(void*,const void*);
using FactoryFn=Shared*(__fastcall*)(void*,Shared*,const float*,void*);
using PreloadSlotFn=void(__fastcall*)(void*);
struct MapPlace { unsigned char* node; bool fresh; };
using MapInsertFn=MapPlace*(__fastcall*)(void*,MapPlace*,const void* const*);
using MapFindFn=void*(__fastcall*)(void*,const void*);
using MapEraseFn=void*(__fastcall*)(void*,void*,void*);
using InWorldFn=bool(__fastcall*)(const void*);

volatile LONG* Uses(unsigned char* c) noexcept { return reinterpret_cast<volatile LONG*>(c+8); }
volatile LONG* Weaks(unsigned char* c) noexcept { return reinterpret_cast<volatile LONG*>(c+0xC); }
void DropWeak(unsigned char* c) noexcept {
    if(c && InterlockedDecrement(Weaks(c))==0)reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(c,0)[1])(c);
}
void DropStrong(unsigned char* c) noexcept {
    if(!c || InterlockedDecrement(Uses(c))!=0)return;
    reinterpret_cast<void(__fastcall*)(unsigned char*)>(At<void**>(c,0)[0])(c);
    DropWeak(c);
}
bool Alive(unsigned char* c) noexcept { return c && *Uses(c)>0; }

bool PrintsOk() noexcept {
    static int state=0;
    if(state)return state==1;
    const bool code=mapspawn::PrintsOk("SWOBJ") && Matches(kMakePreload,kMakePreloadSig,sizeof kMakePreloadSig) && Matches(kCinfoCtor,kCinfoCtorSig,sizeof kCinfoCtorSig) &&
                    Matches(kSetSgo,kSetSgoSig,sizeof kSetSgoSig) && Matches(kFactory,kFactorySig,sizeof kFactorySig) &&
                    Matches(kLookup,kLookupSig,sizeof kLookupSig) && mappacks::RouterPrintsOk() &&
                    Matches(kPreloadAttach,kAttachSig,sizeof kAttachSig) && Matches(kPreloadDetach,kDetachSig,sizeof kDetachSig) &&
                    Matches(kHktType,kHktTypeBytes,sizeof kHktTypeBytes) && Matches(kModelType,kModelTypeBytes,sizeof kModelTypeBytes) &&
                    Matches(kInWorld,kInWorldSig,sizeof kInWorldSig) &&
                    Matches(kMapInsert,kMapInsertSig,sizeof kMapInsertSig) && Matches(kMapFind,kMapFindSig,sizeof kMapFindSig) &&
                    Matches(kMapErase,kMapEraseSig,sizeof kMapEraseSig) && Matches(kPropertyRead,kPropertyReadSig,sizeof kPropertyReadSig) &&
                    Matches(scene::kDeleteObject,scene::kDeleteObjectEntry,sizeof scene::kDeleteObjectEntry);
    state=code && At<const void*>(image,kPreloadVtbl)==image+kPreloadAttach && At<const void*>(image,kPreloadVtbl+8)==image+kPreloadDetach ? 1 : 2;
    if(state==2)Log("SWOBJ refused: EDF.dll's map placement code is not what this was written for");
    return state==1;
}

// --- the map ---
struct Map { unsigned char *mgr=nullptr,*mapb=nullptr,*mapo=nullptr,*resource=nullptr; std::uint32_t records=0; };
Map MapNow() noexcept {
    Map m;
    unsigned char* const mgr=At<unsigned char*>(image,kMapMgr);
    if(!mgr || !Readable(mgr,kMgrObjectCount+8))return m;
    unsigned char* const mapb=At<unsigned char*>(mgr,kMgrMapb);
    unsigned char* const mapo=At<unsigned char*>(mgr,kMgrMapo);
    unsigned char* const res=At<unsigned char*>(mgr,kMgrResource);
    if(!mapb || !mapo || !res || !Readable(mapb,0x40) || !Readable(mapo,0x10) || !Readable(res,kResourceCache+8))return m;
    const std::int32_t n=At<std::int32_t>(mapb,swobj::kMapbRecordCount);
    if(n<=0 || static_cast<std::size_t>(n)>kMostRecords)return m;
    m.mgr=mgr;m.mapb=mapb;m.mapo=mapo;m.resource=res;m.records=static_cast<std::uint32_t>(n);
    return m;
}
// A relative field the game's way (0 is null).
const unsigned char* RelOf(const unsigned char* base,const unsigned char* field) noexcept {
    const std::int32_t r=At<std::int32_t>(field,0);
    return r ? base+r : nullptr;
}
bool WideCopy(const unsigned char* src,wchar_t* dst) noexcept {
    dst[0]=0;
    if(!src)return true;
    for(int i=0;i<swobj::kNameLen;++i) {
        if(!Readable(src+2*i,2))return false;
        std::memcpy(dst+i,src+2*i,2);
        if(!dst[i])return true;
    }
    return false;
}
bool EndsWith(const wchar_t* s,const wchar_t* tail) noexcept {
    const std::size_t n=std::wcslen(s),m=std::wcslen(tail);
    return n>=m && std::wcscmp(s+n-m,tail)==0;
}

// The model: a stock record of the open map (the first .mosb with one part), its def and part read into `in`.
struct Model {
    swobj::FragmentIn in;
    std::uint32_t stockRecord=0;
    bool found=false;
};
bool ReadStockModel(const Map& map,Model& out) noexcept {
    const std::int32_t recRel=At<std::int32_t>(map.mapb,swobj::kMapbRecords);
    const std::int32_t entRel=At<std::int32_t>(map.mapo,swobj::kMapoEntries);
    if(!recRel || !entRel)return false;
    for(std::uint32_t i=0;i<map.records;++i) {
        const unsigned char* const rec=map.mapb+recRel+std::size_t{i}*swobj::kRecordSize;
        if(!Readable(rec,swobj::kRecordSize))return false;
        const unsigned char* const def=RelOf(rec,rec);
        if(!def || !Readable(def,swobj::kDefSize))continue;
        wchar_t name[swobj::kNameLen];
        if(!WideCopy(RelOf(def+swobj::kDefName,def+swobj::kDefName),name) || !EndsWith(name,L".mosb"))continue;
        const unsigned char* const entry=map.mapo+entRel+std::size_t{i}*swobj::kEntrySize;
        if(!Readable(entry,swobj::kEntrySize) || At<std::int32_t>(entry,swobj::kEntryPartCount)!=1)continue;
        const unsigned char* const array=RelOf(entry,entry+swobj::kEntryParts);
        if(!array || !Readable(array,4))continue;
        const unsigned char* const part=RelOf(array,array);
        if(!part || !Readable(part,swobj::kPartSize))continue;
        swobj::FragmentIn& in=out.in;
        std::memcpy(in.record,rec,swobj::kRecordSize);
        std::memcpy(in.def,def,swobj::kDefSize);
        const unsigned char* const sgo=RelOf(def+swobj::kDefSgo,def+swobj::kDefSgo);
        in.sgo=reinterpret_cast<std::uintptr_t>(sgo);
        std::memcpy(in.defName,name,sizeof name);
        in.part.kind=At<std::int32_t>(part,swobj::kPartKind);
        bool ok=true;
        for(int k=0;k<6;++k)ok=ok && WideCopy(RelOf(part,part+swobj::kPartNameOffsets[k]),in.part.names[k]);
        if(!ok)continue;
        in.part.f1C=At<float>(part,swobj::kPartF1C);
        in.part.f24=At<float>(part,swobj::kPartF24);
        in.part.f2C=At<float>(part,swobj::kPartF2C);
        const unsigned char* const v3=RelOf(part,part+swobj::kPartVec3);
        const unsigned char* const v4=RelOf(part,part+swobj::kPartVec4);
        if(v3 && Readable(v3,12))std::memcpy(in.part.v3,v3,12);
        if(v4 && Readable(v4,16))std::memcpy(in.part.v4,v4,16);
        out.stockRecord=i;
        out.found=true;
        return true;
    }
    return false;
}

// Memory within +-2 GB of `target` (the fragment's def reaches the stock SGO through an int32), or null.
unsigned char* NearAlloc(std::uintptr_t target,std::size_t size) noexcept {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const std::uintptr_t gran=si.dwAllocationGranularity,reach=0x7FF00000ull;
    const std::uintptr_t lo=target>reach+gran ? target-reach : gran,hi=target+reach-size;
    std::uintptr_t at=(lo+gran-1)&~(gran-1);
    while(at<hi) {
        MEMORY_BASIC_INFORMATION mbi;
        if(!VirtualQuery(reinterpret_cast<void*>(at),&mbi,sizeof mbi))return nullptr;
        const std::uintptr_t base=reinterpret_cast<std::uintptr_t>(mbi.BaseAddress),end=base+mbi.RegionSize;
        if(mbi.State==MEM_FREE) {
            const std::uintptr_t a=(base+gran-1)&~(gran-1);
            if(a+size<=end && a+size<=hi)
                if(void* p=VirtualAlloc(reinterpret_cast<void*>(a),size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE))return static_cast<unsigned char*>(p);
        }
        if(end<=at)return nullptr;
        at=end;
    }
    return nullptr;
}

// --- Havok and scene counts ---
long LiveBodies() noexcept {
    long n=0;
    const auto g=At<unsigned char*>(image,kHavokGlobal);
    if(!g)return -1;
    __try {
        for(const std::size_t holder:kHolders) {
            const unsigned char* const h=At<const unsigned char*>(g,holder);
            if(!h)continue;
            const std::uint32_t count=At<std::uint32_t>(h,kBodyCount);
            const auto bodies=At<const unsigned char*>(h,kBodies);
            if(!bodies || count>kMostBodies)continue;
            for(std::uint32_t i=0;i<count;++i) {
                const unsigned char* const b=bodies+std::size_t{i}*kBodySize;
                if((At<std::uint32_t>(b,kBodyFlags)&3u) && (At<std::uint32_t>(b,kBodyId)&0xFFFFFFu)==i)++n;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) { return -1; }
    return n;
}
long SceneObjects() noexcept {
    const auto sys=static_cast<const unsigned char*>(scene::ObjectManager());
    return sys && Readable(sys+kUpdateCount,8) ? static_cast<long>(At<std::uint64_t>(sys,kUpdateCount)) : -1;
}
// Stock map objects (MapMgr +0x140: {object, control} by record) alive with their destroyed flag set.
long StockDestroyed(const Map& map) noexcept {
    const unsigned char* const data=At<const unsigned char*>(map.mgr,kMgrObjects);
    const std::size_t count=At<std::size_t>(map.mgr,kMgrObjectCount);
    if(!data || count>kMostRecords || !Readable(data,count*16))return -1;
    long n=0;
    for(std::size_t i=0;i<count;++i) {
        const unsigned char* const o=At<const unsigned char*>(data,i*16);
        unsigned char* const c=At<unsigned char*>(data,i*16+8);
        if(o && Alive(c) && Readable(o+kObjDestroyed,1) && At<unsigned char>(o,kObjDestroyed))++n;
    }
    return n;
}
struct Memory { double ws=0.0,priv=0.0,heap=0.0; };
Memory MemoryNow() noexcept {
    PROCESS_MEMORY_COUNTERS_EX m{};
    Memory r;
    if(K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof m)) {
        r.ws=static_cast<double>(m.WorkingSetSize)/(1024.0*1024.0);
        r.priv=static_cast<double>(m.PrivateUsage)/(1024.0*1024.0);
    }
    HEAP_SUMMARY hs{};
    hs.cb=sizeof hs;
    if(HeapSummary(GetProcessHeap(),0,&hs))r.heap=static_cast<double>(hs.cbAllocated)/(1024.0*1024.0);   // the game's malloc heap
    return r;
}
double UsSince(LARGE_INTEGER from) noexcept {
    LARGE_INTEGER now,freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    return static_cast<double>(now.QuadPart-from.QuadPart)*1.0e6/static_cast<double>(freq.QuadPart);
}

// --- the log ---
struct Line {
    char text[2048];
    std::size_t used=0;
    void Add(const char* format,...) noexcept {
        if(used>=sizeof text-1)return;
        va_list args;
        va_start(args,format);
        const int n=std::vsnprintf(text+used,sizeof text-used,format,args);
        va_end(args);
        if(n>0)used+=static_cast<std::size_t>(n)<sizeof text-used ? static_cast<std::size_t>(n) : sizeof text-used-1;
    }
};

// --- the run ---
struct Slot {
    unsigned char* frag=nullptr;    // the fragment (swobj::BuildFragment), then the cinfo
    swobj::FragmentOut layout;
    float pos[3]{};
    std::uint32_t local=0,external=0;
    Shared preload{};               // the Preload's shared_ptr (ours)
    Shared object{};                // the object's weak_ptr (the scene's)
    unsigned char* mapNode=nullptr; // our node in MapMgr +0xD8 (Preload -> object), erased before the Preload goes
    double buildUs=0.0,placeUs=0.0;
    bool rayBefore=false;
    float yaw=0.0f;                 // degrees about +y (Request::row; 0 on the grid)
};

// The worker's job (the slots are the run's; the worker touches only `preload` and `buildUs` of each).
struct Job {
    Slot* slots=nullptr;
    int count=0;
    Map map;
    std::atomic<bool> done{false};
    bool router=false;
};

// One Preload made (either thread): 0x111020 on the slot's fragment. No fault handler here or around any other game
// call of this probe: a fault inside the game's code may hold one of its locks (the resource cache's CRITICAL_SECTION,
// docs/streamworld-objects-re.md), and the crash dump with the last SWOBJ line says more than a game left half-locked.
bool MakePreload(Slot& s,const Map& map) noexcept {
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    Shared out{};
    reinterpret_cast<MakePreloadFn>(image+kMakePreload)(&out,s.local,s.frag+s.layout.mapb,s.frag+s.layout.mapo,map.resource,map.mgr);
    s.preload=out;
    s.buildUs=UsSince(t0);
    return out.ptr!=nullptr;
}

// What the worker's Preloads register with umbra (cull_queue.h): run once the worker is done, dropped when the run is stopped.
cullqueue::Queue workerCulling;

DWORD WINAPI BuildThread(void* arg) {
    Job* const job=static_cast<Job*>(arg);
    const cullqueue::Take own(workerCulling);
    alignas(16) unsigned char router[mappacks::kRouterSize]{};
    job->router=mappacks::RouterUp(router);
    if(job->router) {
        for(int i=0;i<job->count;++i)MakePreload(job->slots[i],job->map);
        mappacks::RouterDown(router);
    }
    job->done.store(true,std::memory_order_release);
    return 0;
}

// The request the export queued (any thread), taken by the tick.
SRWLOCK requestLock=SRWLOCK_INIT;
Request queued;
std::atomic<bool> pending{false};

enum class Phase : std::uint8_t { kIdle,kScene,kBegin,kPack,kBuild,kWorker,kPlace,kSettle,kDamage,kDelete,kExpire,kUndraw,kRelease,kDrain,kSettleMemory,kShoot,
                                  kBurst };

// A batch of orientation shots (Request::shot): for each of its slots the survey (kSurveyRowsPerTick rows a tick), then
// the fixed view (camcorder's CamcorderScript) held kShotSettleMs, then a photo of the whole screen waited for; then
// `then` goes on with the round.
struct Shots {
    const char* label=nullptr;
    int slots[swobj::kMostBuildings]{};
    int count=0,at=0;               // the batch's slots, the one on
    int stage=0;                    // 0 survey, 1 the view held, 2 the photo waited for
    int row=0;                      // the survey's next row
    ULONGLONG since=0,savedAt=0;    // the stage's start; the capture's last result time before the photo was asked
    void (*then)()=nullptr;
};
// The hit photographed as it goes (BurstStep).
struct Burst {
    int stage=0;                    // 0 the view set, 1 held, 2 hit: the photos
    int next=0;                     // the photo due next (swobj::kBurstMs)
    bool waiting=false;             // a photo asked for and not saved yet
    ULONGLONG hitAt=0,askedAt=0,savedAt=0;
};
struct Run {
    Phase phase=Phase::kIdle;
    Request req;
    ULONGLONG since=0;
    Map map;
    Model model[2];             // a, b
    ModelStats stats[2];
    int m=0,round=0;            // the model and round on
    Slot slots[swobj::kMostBuildings];
    bool culledOut=false;       // kUndraw: the round's Preloads out of the culling, at this fence count
    std::uint64_t undrawAt=0;
    int next=0;                 // the slot the game thread is at (build / place)
    unsigned char* block=nullptr;
    Job job;
    HANDLE worker=nullptr;
    LARGE_INTEGER lastTick{};
    double frameMs=0.0,frameMax=0.0;   // this tick's, the step's worst
    float forward[2]{0.0f,1.0f};
    float player[3]{};
    bool printsChecked=false;   // PrintsOk passed (once a run: the bytes do not change)
    const char* inCall=nullptr; // the game call this tick is in (Mark), cleared when the tick returns
    int inSlot=-1;
    ULONGLONG readySince=0;     // the scene ready since (0: not ready this tick)
    Shared held[swobj::kMostNeeds*swobj::kMostRow*swobj::kMostParts]{};   // the model's resources the preflight loaded, held until its Preloads are built
    swobj::Part rowPart[swobj::kMostRow][swobj::kMostParts];   // model b's row (Request::row): each slot's parts and def name
    int rowPartCount[swobj::kMostRow]{};
    wchar_t rowDef[swobj::kMostRow][swobj::kNameLen]{};
    Shots shots;
    Burst burst;
    int lease=-1;               // model b's names' lease (mappacks::Ensure) while it is held
    int packId=-1;              // the pack it holds (mappacks id; the probe expects one, Request::pack)
    bool chosenOk=false;        // the index chose Request::pack, and only it
    int drain=-1;               // the pack let go, waited for until map_packs closes it
    int cycle=0;                // 0: the rounds; k: the k-th open / round / close cycle (Request::cycles)
    ULONGLONG cyclesT0=0;       // the memory wait's start (GetTickCount64): the cycles' t_ms
    ULONGLONG settleNext=0;     // the next memory sample due (GetTickCount64)
    swobj::Settle settle{};     // the memory samples before the cycles
};
Run run;

// --- the probe's storey buildings (Request::pack's STOREYS file, swobj::FindStoreys) ---
// Model b's generated buildings registered with the storey collapse (streamworld_props.h StreamPropProbeAdd) while
// their Preloads and objects are out: added before the Preload is made, the object given once placed, dropped before
// the object's weak reference is let go (ExpireStep), on Stop and before the next run's models replace these.
struct Storeyed {
    buildingdata::Model model[1+swobj::kMostRow];   // [0] model b on the grid, [1 + k] the row's slot k
    bool has[1+swobj::kMostRow]{};
    std::uint32_t records[swobj::kMostBuildings]{};
    bool added[swobj::kMostBuildings]{};
};
Storeyed storeyed;
void StoreysDrop(int slot) noexcept {
    if(!storeyed.added[slot])return;
    StreamPropProbeDrop(storeyed.records[slot]);
    storeyed.added[slot]=false;
}
void StoreysDropAll() noexcept { for(int i=0;i<swobj::kMostBuildings;++i)StoreysDrop(i); }
int StoreysModel(int slot) noexcept { return run.req.rowCount>0 ? 1+slot : 0; }
// <game>\Mods\MAP\<pack>.<ext> whole (false: not there or unreadable).
bool ReadPackFile(const char* pack,const wchar_t* ext,std::vector<unsigned char>& out) noexcept {
    wchar_t path[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,path,static_cast<DWORD>(MAX_PATH));
    wchar_t* slash=n && n<MAX_PATH ? wcsrchr(path,L'\\') : nullptr;
    if(!slash)return false;
    *slash=0;
    wchar_t full[MAX_PATH];
    if(_snwprintf_s(full,_TRUNCATE,L"%ls\\Mods\\MAP\\%hs.%ls",path,pack,ext)<0)return false;
    const HANDLE f=CreateFileW(full,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE)return false;
    LARGE_INTEGER size{};
    bool ok=GetFileSizeEx(f,&size) && size.QuadPart>0 && size.QuadPart<=swobj::kStoreysMost;
    if(ok) {
        try { out.assign(static_cast<std::size_t>(size.QuadPart),0); } catch(...) { ok=false; }
    }
    DWORD got=0;
    ok=ok && ReadFile(f,out.data(),static_cast<DWORD>(out.size()),&got,nullptr) && got==out.size();
    CloseHandle(f);
    return ok;
}
// The storey structures of model b's generated buildings from the pack's STOREYS file (none: they are left to the
// native, logged). Game thread, before the first LayOut of model b; nothing registered (StoreysDropAll first).
void LoadStoreys() noexcept {
    for(bool& h:storeyed.has)h=false;
    if(!run.req.pack[0] || !run.req.modelB)return;
    std::vector<unsigned char> data;
    if(!ReadPackFile(run.req.pack,L"STOREYS",data)) {
        Log("SWOBJ tag=storeys file=none pack=%s (model b's buildings are not the storey collapse's)",run.req.pack);
        return;
    }
    const auto one=[&](int k,const char* stem,int parts) {
        if(parts<2)return;
        std::size_t at=0;
        std::uint32_t bytes=0;
        const swobj::Storeys f=swobj::FindStoreys(data.data(),data.size(),stem,at,bytes);
        if(f!=swobj::Storeys::kFound) {
            Log("SWOBJ tag=storeys model=%d stem=%s %s",k,stem,f==swobj::Storeys::kBad ? "file malformed" : "not in the file");
            return;
        }
        std::vector<unsigned char> kinds(static_cast<std::size_t>(parts)*crew::swprops::kPartBytes,0);   // every probe part is kind 0
        buildingdata::Model m;
        if(const char* why=crew::swprops::detail::StoreyStructure(data.data()+at,bytes,kinds.data(),static_cast<std::uint32_t>(parts),m)) {
            Log("SWOBJ tag=storeys model=%d stem=%s refused: %s",k,stem,why);
            return;
        }
        storeyed.model[k]=std::move(m);
        storeyed.has[k]=true;
        Log("SWOBJ tag=storeys model=%d stem=%s parts=%d",k,stem,parts);
    };
    if(run.req.rowCount)for(int k=0;k<run.req.rowCount;++k)one(1+k,run.req.rowStem[k],run.req.rowParts[k]);
    else one(0,run.req.stemB,run.req.stemBParts);
}

const char* ModelName(int m) noexcept { return m==0 ? "a" : "b"; }

// A game call about to run, written out at once: when the game dies in it, this is the log's last SWOBJ line. A call on
// this (the game) thread stays `run.inCall` until the tick returns: a fault in it leaves the tick through the module's
// handler (src/module_table.h), and the next tick finds it still set (FaultStop) instead of running the same call again.
void Mark(const char* what,int m,int slot,bool here=true) noexcept {
    Log("SWOBJ tag=enter what=%s model=%s round=%d slot=%d",what,ModelName(m),run.round,slot);
    FlushLog();
    if(here){run.inCall=what;run.inSlot=slot;}
}

// Model m's part for a slot: model b's row's (Request::row) or the model's own.
bool InRow(int m) noexcept { return m==1 && run.req.rowCount>0; }
const swobj::Part& PartOf(int m,int slot,int k=0) noexcept { return InRow(m) ? run.rowPart[slot][k] : run.model[m].in.PartAt(k); }
int PartCountOf(int m,int slot) noexcept { return InRow(m) ? run.rowPartCount[slot] : run.model[m].in.partCount; }
// The model's distinct parts (a row may name a stem twice): how many, their slots in `out`.
int DistinctParts(int m,int (&out)[swobj::kMostRow]) noexcept {
    if(!InRow(m)){out[0]=0;return 1;}
    int n=0;
    for(int i=0;i<run.req.rowCount;++i) {
        bool seen=false;
        for(int k=0;k<n && !seen;++k)seen=std::wcscmp(run.rowPart[out[k]][0].names[3],run.rowPart[i][0].names[3])==0;
        if(!seen)out[n++]=i;
    }
    return n;
}
// The orientation shots run in model b's first round of the rounds (not the cycles).
bool Shooting() noexcept { return run.req.shot && run.m==1 && run.round==0 && run.cycle==0; }

// The preflight's resources let go (the Preloads built hold their own; the cache keeps what it keeps). Game thread, the
// map open.
void DropHeld() noexcept {
    for(Shared& h:run.held) {
        DropStrong(h.ctrl);
        h=Shared{};
    }
}

void Stop(const char* why) noexcept {
    if(why)Log("SWOBJ stop: %s",why);
    TraceBuildingCollapse(false);
    if(run.worker) {
        WaitForSingleObject(run.worker,INFINITE);
        CloseHandle(run.worker);
        cullqueue::Drop(workerCulling);
    }
    run.worker=nullptr;
    DropHeld();
    // An extra pack still held is let go: map_packs closes it only once nothing holds its resources (a Preload or object
    // left below keeps it open).
    if(run.lease>=0) {
        Log("SWOBJ tag=pack_left model=b name=%s (the run stopped with it held: let go, closed once nothing holds it)",run.req.pack);
        mappacks::ReleaseLease(run.lease);
    }
    run.lease=-1;
    run.packId=-1;
    run.drain=-1;
    CamcorderScriptOff();
    StoreysDropAll();
    // Preloads, objects and fragments still out are left as they are: an object may still read its Preload and its
    // fragment (MapObject +0x190 / +0x1B8..), and the map's teardown may run before anything here could release them.
    run.phase=Phase::kIdle;
}

void AddState(Line& l) noexcept {
    const Memory mem=MemoryNow();
    l.Add(" bodies=%ld objects=%ld ws_mb=%.1f priv_mb=%.1f frame_ms_max=%.2f",LiveBodies(),SceneObjects(),mem.ws,mem.priv,run.frameMax);
    run.frameMax=0.0;
}

// A BuildingRay down onto a slot, ending kRoofClear over its ground point (the ground is on the same layer).
bool RoofRay(const Slot& s) noexcept {
    const float a[3]={s.pos[0],s.pos[1]+kRayUp,s.pos[2]},b[3]={s.pos[0],s.pos[1]+kRoofClear,s.pos[2]};
    float hit[3];
    return BuildingRay(a,b,hit)>=0.0f;
}

// How many of the round's buildings a downward / across BuildingRay hits. Down: over the origin (RoofRay) or, when that
// misses, just inside the wall the across ray met (kRoofInside).
struct Rays { int down=0,across=0;bool down0=false; };   // down0: slot 0 among `down`
Rays RaysNow(int count,bool onlyNew) noexcept {
    Rays r;
    for(int i=0;i<count;++i) {
        const Slot& s=run.slots[i];
        float hit[3];
        const float c[3]={s.pos[0]-kRayAcross,s.pos[1]+kRayAcrossHeight,s.pos[2]},d[3]={s.pos[0]+kRayAcross,s.pos[1]+kRayAcrossHeight,s.pos[2]};
        const bool across=BuildingRay(c,d,hit)>=0.0f;
        if(across)++r.across;
        bool down=RoofRay(s);
        if(!down && across) {
            float roof[3];
            const float a[3]={hit[0]+kRoofInside,s.pos[1]+kRayUp,hit[2]},b[3]={hit[0]+kRoofInside,s.pos[1]+kRayAcrossHeight,hit[2]};
            down=BuildingRay(a,b,roof)>=0.0f;
        }
        if(down && !(onlyNew && s.rayBefore)){++r.down;if(i==0)r.down0=true;}
    }
    return r;
}

// The round's own bodies in the world: over each slot's Preload parts (+0x310, +0x320 of them), each part's havok_Body
// collision entries (the inline first one, body +0x98, then the list at +0xA8, body Info +0x80) whose body handle 0x17E720 finds in the world. Game thread, the
// Preloads held (ours until the release). The scene's live-body count is no measure of these: blast debris, ragdolls
// and the battle move it by tens within a round.
int OwnBodies() noexcept {
    int n=0;
    for(int i=0;i<run.req.n;++i) {
        const auto p=static_cast<const unsigned char*>(run.slots[i].preload.ptr);
        if(!p || !Readable(p,kPreloadSpan) || At<const void*>(p,0)!=image+kPreloadVtbl)continue;
        const auto parts=At<const unsigned char*>(p,kPreloadParts);
        const std::uint64_t partCount=At<std::uint64_t>(p,kPreloadPartCount);
        if(!parts || partCount>kMostParts)continue;
        for(std::uint64_t k=0;k<partCount;++k) {
            const unsigned char* const body=parts+k*kPartStride;
            // The first entry is inline (Info at +0x18, so its body handle at +0x98); the list holds the further ones.
            // (the inline Info is filled when its first qword is set, as streamworld.cpp BodiesOf reads it: 0x17D180)
            const void* const first=At<const void*>(body,kFirstEntry) ? At<const void*>(body,kFirstEntryBody) : nullptr;
            if(first && reinterpret_cast<InWorldFn>(image+kInWorld)(first))++n;
            const auto head=At<const unsigned char*>(body,kBodyEntries);
            if(!head)continue;
            std::uint64_t seen=0;
            for(auto node=At<const unsigned char*>(head,0);node && node!=head && seen<kMostEntries;node=At<const unsigned char*>(node,0),++seen) {
                const void* const handle=At<const void*>(node,kNodeInfo+kInfoBody);
                if(handle && reinterpret_cast<InWorldFn>(image+kInWorld)(handle))++n;
            }
        }
    }
    return n;
}

bool Registered(const void* preload) noexcept {
    const auto p=static_cast<const unsigned char*>(preload);
    return p && Readable(p+kPreloadRender[0]+kRenderUmbra,8) && At<const void*>(p,kPreloadRender[0]+kRenderUmbra)!=nullptr;
}

// The gate before anything of the round is built (the game thread): every resource the Preload ctor will ask the map's
// resource cache for (swobj::PreloadNeeds), asked the way the ctor's own calls now ask (mappacks::Find: 0x18DD30 on the
// open map's cache, then on each open extra pack's). That call is the load by name: a hit builds the resource from the
// pack's "Model" group (its textures bound inside the same archive) at once and caches it; a miss in every pack is final
// (docs/streamworld-objects-re.md §5.3, §5.6). The hits are held until the round's Preloads are built (DropHeld). False
// (logged, nothing held, the worker not entered) when one is missing: the ctor would take a null model and fault at
// 0x172EDD (the third in-game run).
bool Preflight(int m) noexcept {
    DropHeld();
    Mark("lookup",m,-1);
    const wchar_t* missing=nullptr;
    int parts[swobj::kMostRow];
    const int partCount=DistinctParts(m,parts);
    int heldAt=0;
    for(int p=0;p<partCount;++p) {
        swobj::Need need[swobj::kMostNeeds];
      for(int q=0;q<PartCountOf(m,parts[p]);++q) {
        const swobj::Part& part=PartOf(m,parts[p],q);
        const int count=swobj::PreloadNeeds(part,need);
        for(int k=0;k<count;++k) {
            const bool model=need[k].type==swobj::Res::kModel;
            const wchar_t* const name=part.names[need[k].name];
            LARGE_INTEGER t0;
            QueryPerformanceCounter(&t0);
            mappacks::Ref out{};
            const mappacks::Name asked{model ? mappacks::Kind::kModel : mappacks::Kind::kCollision,name};
            mappacks::Missing(run.map.resource+kResourceCache,run.map.resource,&asked,1,&out);
            Log("SWOBJ tag=lookup model=%s round=%d name=%ls type=%s hit=%d us=%.0f",ModelName(m),run.round,name,model ? "mb" : "hkt",
                out.ptr ? 1 : 0,UsSince(t0));
            if(!model && run.round==0)run.stats[m].lookupHkt=out.ptr!=nullptr && ((p==0 && q==0) || run.stats[m].lookupHkt);
            if(!out.ptr) {
                if(!missing)missing=name;
                continue;
            }
            run.held[heldAt++]=Shared{out.ptr,out.ctrl};
        }
      }
    }
    if(!missing)return true;
    DropHeld();
    run.stats[m].notInPack=true;
    Log("SWOBJ tag=skip model=%s round=%d reason=not_in_pack missing=%ls (the open map's resource pack has no such entry: "
        "nothing built, the worker not entered)",ModelName(m),run.round,missing);
    return false;
}

// A round's fragments laid out over the grid. False (logged) when the ground or the memory is not there.
bool LayOut() noexcept {
    const int n=run.req.n;
    Model& mod=run.model[run.m];
    if(!run.block) {
        run.block=NearAlloc(mod.in.sgo ? mod.in.sgo : reinterpret_cast<std::uintptr_t>(run.map.mapb),kSlotStride*swobj::kMostBuildings);
        if(!run.block){Log("SWOBJ stop: no memory within 2 GB of the map's SGO");return false;}
    }
    int cols=1;
    while(cols*cols<n)++cols;
    const float centre=run.req.d+static_cast<float>(run.m)*(static_cast<float>(cols)+1.0f)*run.req.spacing;
    const float fx=run.forward[0],fz=run.forward[1];
    for(int i=0;i<n;++i) {
        Slot& s=run.slots[i];
        s=Slot{};
        s.frag=run.block+kSlotStride*static_cast<std::size_t>(i);
        float x=0.0f,z=0.0f;
        if(InRow(run.m)) {   // along world +x through the point d ahead: the shots' views are world-aligned
            x=run.player[0]+fx*run.req.d+swobj::RowOffset(i,n,run.req.spacing);
            z=run.player[2]+fz*run.req.d;
            s.yaw=run.req.rowYaw[i];
        } else {
            float across=0.0f,along=0.0f;
            swobj::GridPoint(i,n,run.req.spacing,&across,&along);
            x=run.player[0]+fx*(centre+along)+fz*across;
            z=run.player[2]+fz*(centre+along)-fx*across;
        }
        const float a[3]={x,run.player[1]+kRayUp,z},b[3]={x,run.player[1]-kRayUp,z};
        float hit[3];
        if(MapFixedRay(a,b,hit)<0.0f){Log("SWOBJ stop: no ground under grid point %d (%.0f, %.0f)",i,x,z);return false;}
        std::memcpy(s.pos,hit,12);
        s.local=swobj::LocalIndex(run.map.records,run.m*swobj::kMostBuildings+i);
        s.external=swobj::ExternalId(run.m*swobj::kMostBuildings+i);
        swobj::FragmentIn in=mod.in;
        if(InRow(run.m)) {
            in.partCount=run.rowPartCount[i];
            for(int k=0;k<in.partCount;++k)in.PartAt(k)=run.rowPart[i][k];
            std::memcpy(in.defName,run.rowDef[i],sizeof in.defName);
            in.yaw=s.yaw;
        }
        in.type=1;
        in.durability=run.req.durability;
        std::memcpy(in.pos,s.pos,12);
        in.local=s.local;
        if(!swobj::BuildFragment(s.frag,swobj::kFragmentMost,reinterpret_cast<std::uintptr_t>(s.frag),in,s.layout)) {
            Log("SWOBJ stop: the fragment for slot %d does not fit (SGO out of reach)",i);
            return false;
        }
        StoreysDrop(i);
        if(run.m==1 && storeyed.has[StoreysModel(i)]) {
            // Before the Preload is made: its ctor asks the storey collapse for the record's model (PreloadBodyModes).
            const buildingdata::Model& model=storeyed.model[StoreysModel(i)];
            if(StreamPropProbeAdd(s.local,s.external,&model)) {
                storeyed.records[i]=s.local;
                storeyed.added[i]=true;
                Log("SWOBJ tag=storeys slot=%d record=%u id=%u parts=%zu",i,s.local,s.external,model.parts.size());
            } else Log("SWOBJ tag=storeys slot=%d record=%u refused (record or id taken, or no room)",i,s.local);
        }
        s.rayBefore=RoofRay(s);
    }
    return true;
}

unsigned char* PreloadMap() noexcept { return run.map.mgr+kMgrPreloadMap; }

// MapMgr +0xD8's entry for a slot, as the stock pass 2 makes it (0x11B5B4..0x11B5D8): try_emplace(&preload), node +0x18
// = the object. Then read back the way the attach will (0x11E790): the attach goes on only when that gives the object.
bool MapRegister(Slot& s) noexcept {
    MapPlace at{};
    const void* const key=s.preload.ptr;
    Mark("map_insert",run.m,static_cast<int>(&s-run.slots));
    reinterpret_cast<MapInsertFn>(image+kMapInsert)(PreloadMap(),&at,&key);
    if(!at.node || !Readable(at.node,kMapNodeValue+8) || At<const void*>(at.node,kMapNodeKey)!=key)return false;
    Put<void*>(at.node,kMapNodeValue,s.object.ptr);
    s.mapNode=at.node;
    return reinterpret_cast<MapFindFn>(image+kMapFind)(run.map.mgr,key)==s.object.ptr;
}

// The slot's entry erased (game thread, before its Preload is released: the key is that Preload's address, which the
// next Preload may reuse). Nothing reads it once the object is gone: only an attach / property update of that Preload's
// havok_Bodies does.
void MapUnregister(Slot& s) noexcept {
    unsigned char* const node=s.mapNode;
    s.mapNode=nullptr;
    if(!node)return;
    if(!Readable(node,kMapNodeValue+8) || At<const void*>(node,kMapNodeKey)!=s.preload.ptr) {
        Log("SWOBJ tag=map_erase model=%s round=%d slot=%d skipped=node_changed node=%p",ModelName(run.m),run.round,static_cast<int>(&s-run.slots),
            static_cast<void*>(node));
        return;
    }
    Mark("map_erase",run.m,static_cast<int>(&s-run.slots));
    reinterpret_cast<MapEraseFn>(image+kMapErase)(PreloadMap(),node,At<void*>(node,kMapNodeNext));
}

// The pointers the attach reads, each with whether it is readable: written when a game call of this probe faulted.
void LogPointers(int slot) noexcept {
    if(slot<0 || slot>=run.req.n) {
        Log("SWOBJ tag=fault_ptrs slot=%d mgr=%p map=%p",slot,static_cast<void*>(run.map.mgr),run.map.mgr ? static_cast<void*>(PreloadMap()) : nullptr);
        return;
    }
    const Slot& s=run.slots[slot];
    const auto p=static_cast<const unsigned char*>(s.preload.ptr);
    const bool pOk=p && Readable(p,kPreloadSpan);
    const unsigned char* const parts=pOk ? At<const unsigned char*>(p,kPreloadParts) : nullptr;
    const std::uint64_t partCount=pOk ? At<std::uint64_t>(p,kPreloadPartCount) : 0;
    const bool bodyOk=parts && Readable(parts,kPartStride);
    const void* const owner=bodyOk ? At<const void*>(parts,kBodyOwner) : nullptr;
    const unsigned char* const entries=bodyOk ? At<const unsigned char*>(parts,kBodyEntries) : nullptr;
    const void* const found=run.map.mgr && owner ? reinterpret_cast<MapFindFn>(image+kMapFind)(run.map.mgr,owner) : nullptr;
    const auto o=static_cast<const unsigned char*>(s.object.ptr);
    const bool firstEntry=bodyOk && At<const void*>(parts,kFirstEntry)!=nullptr;
    Log("SWOBJ tag=fault_ptrs slot=%d preload=%p(%d) vtbl=0x%llX parts=%p(%d) part_count=%llu body_owner=%p first_entry=%d "
        "first_body=%p entries=%p(%d) entry_count=%llu "
        "map_found=%p(%d) obj=%p(%d) obj_self=%p map_node=%p",slot,s.preload.ptr,pOk ? 1 : 0,
        pOk ? static_cast<unsigned long long>(At<const unsigned char*>(p,0)-image) : 0ull,static_cast<const void*>(parts),bodyOk ? 1 : 0,
        static_cast<unsigned long long>(partCount),owner,firstEntry ? 1 : 0,firstEntry ? At<const void*>(parts,kFirstEntryBody) : nullptr,
        static_cast<const void*>(entries),entries && Readable(entries,0x18) ? 1 : 0,
        bodyOk ? static_cast<unsigned long long>(At<std::uint64_t>(parts,kBodyEntryCount)) : 0ull,found,
        found && Readable(found,0x38) ? 1 : 0,s.object.ptr,o && Readable(o,kObjSpan) ? 1 : 0,
        o && Readable(o,kObjSpan) ? At<const void*>(o,0x30) : nullptr,static_cast<void*>(s.mapNode));
}

// One object made from a slot's Preload (game thread), its MapMgr +0xD8 entry made and its Preload attached. False
// (logged by the caller) when the factory gave no object (obj +0x18 bit 2 at its creation) or the entry did not read
// back (`map=0` in the place line; not attached: the attach would dereference the missing entry).
bool Place(Slot& s) noexcept {
    unsigned char* const cinfo=s.frag+swobj::kFragmentMost;
    std::memset(cinfo,0,kCinfoSize);
    const unsigned char* const def=s.frag+s.layout.def;
    const unsigned char* const sgo=RelOf(def+swobj::kDefSgo,def+swobj::kDefSgo);
    alignas(16) float matrix[16];
    swobj::PlaceMatrix(s.yaw,s.pos,matrix);   // what the stock pass makes of the record's rotation (+0x14 = s.yaw)
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    reinterpret_cast<CinfoCtorFn>(image+kCinfoCtor)(cinfo,s.frag+s.layout.entry,s.external);
    Put<void*>(cinfo,kCinfoMgr,run.map.mgr);
    reinterpret_cast<SetSgoFn>(image+kSetSgo)(cinfo+kCinfoSgo,sgo);
    Put<const void*>(cinfo,kCinfoRecord,s.frag+s.layout.record);
    Put<const void*>(cinfo,kCinfoDef,def);
    Put<void*>(cinfo,kCinfoPreload,s.preload.ptr);
    Shared weak{};
    reinterpret_cast<FactoryFn>(image+kFactory)(scene::ObjectManager(),&weak,matrix,cinfo);
    s.object=weak;
    if(!weak.ptr){s.placeUs=UsSince(t0);return false;}
    if(!MapRegister(s)){s.placeUs=UsSince(t0);return false;}
    if(storeyed.added[&s-run.slots])StreamPropProbeObject(s.local,weak.ptr,weak.ctrl);
    Mark("attach",run.m,static_cast<int>(&s-run.slots));
    reinterpret_cast<PreloadSlotFn>(At<void**>(s.preload.ptr,0)[0])(s.preload.ptr);
    s.placeUs=UsSince(t0);
    return true;
}

RoundStats& Stats() noexcept { return run.stats[run.m].round[run.round]; }

// --- the steps ---
// What the scene still lacks before the probe can start (nullptr: ready). Each of these comes in its own time after
// the mission starts (the player spawns, the map's rays load, the camera gets its first view), so they are waited for.
const char* SceneMissing(unsigned char*& human,float* eye,float* fwd) noexcept {
    if(!RangePlaceOn())return "the test range mission (RangePlace)";
    human=PlayerHuman();
    if(!human)return "the player";
    if(!MapRayReady())return "the map's rays";
    run.map=MapNow();
    if(!run.map.mgr)return "the map (MapMgr, mapb, mapo, MapResource)";
    if(!edf41c::CameraNow(eye,fwd))return "the camera";
    if(std::sqrt(fwd[0]*fwd[0]+fwd[2]*fwd[2])<0.1f)return "the camera to look level (it looks straight up or down)";
    return nullptr;
}

void ProbeSceneStep() noexcept {
    if(InSession()){Stop("a session is on (the probe runs alone)");return;}
    if(!run.printsChecked) {
        if(!PrintsOk()){Stop(nullptr);return;}
        run.printsChecked=true;
    }
    unsigned char* human=nullptr;
    float eye[3],fwd[3];
    const ULONGLONG now=GameMs();
    const char* const missing=SceneMissing(human,eye,fwd);
    if(missing) {
        run.readySince=0;
        if(now-run.since>kSceneMs) {
            char why[160];
            std::snprintf(why,sizeof why,"waited %llu s for %s",static_cast<unsigned long long>((now-run.since)/1000),missing);
            Stop(why);
        }
        return;
    }
    if(!run.readySince)run.readySince=now;
    if(now-run.readySince<kReadyMs) {   // ready this long without a break: the spawn and the first camera moves are over
        if(now-run.since>kSceneMs)Stop("the scene never stayed ready for 3 s within 60 s");
        return;
    }
    // The mission's own first frames (the load, the spawn) are not the probe's: their worst logged apart, then forgotten.
    Log("SWOBJ tag=ready waited_ms=%llu load_frame_ms_max=%.2f",static_cast<unsigned long long>(now-run.since),run.frameMax);
    run.frameMax=0.0;
    const float len=std::sqrt(fwd[0]*fwd[0]+fwd[2]*fwd[2]);
    run.forward[0]=fwd[0]/len;run.forward[1]=fwd[2]/len;
    std::memcpy(run.player,human+kPosition,12);
    Model stock;
    if(!ReadStockModel(run.map,stock)){Stop("the map has no single-part .mosb record to copy");return;}
    run.model[0]=stock;
    run.model[1]=stock;
    swobj::FragmentIn& b=run.model[1].in;
    swobj::StemNames(run.req.stemB,b.part);
    b.part.kind=0;b.part.f1C=0.0f;b.part.f24=-1.0f;
    std::memset(b.part.v3,0,sizeof b.part.v3);
    if(run.req.stemBParts>0) {   // a generated building: its slab parts, each the same but for the names
        b.partCount=run.req.stemBParts;
        for(int q=0;q<b.partCount;++q) {
            b.PartAt(q)=b.part;
            swobj::SlabNames(run.req.stemB,q,b.PartAt(q));
        }
    }
    std::swprintf(b.defName,swobj::kNameLen,L"%hs.mosb",run.req.stemB);
    for(int k=0;k<run.req.rowCount;++k) {
        // N slab parts `<stem>_sK` (a generated building) or the one part named by the stem itself.
        run.rowPartCount[k]=run.req.rowParts[k]>0 ? run.req.rowParts[k] : 1;
        for(int q=0;q<run.rowPartCount[k];++q) {
            run.rowPart[k][q]=b.part;
            if(run.req.rowParts[k]>0)swobj::SlabNames(run.req.rowStem[k],q,run.rowPart[k][q]);
            else swobj::StemNames(run.req.rowStem[k],run.rowPart[k][q]);
        }
        std::swprintf(run.rowDef[k],swobj::kNameLen,L"%hs.mosb",run.req.rowStem[k]);
        Log("SWOBJ tag=row slot=%d stem=%s yaw=%.1f parts=%d",k,run.req.rowStem[k],run.req.rowYaw[k],run.rowPartCount[k]);
    }
    LoadStoreys();
    run.stats[0].asked=run.req.modelA;
    run.stats[1].asked=run.req.modelB;
    Log("SWOBJ tag=scene records=%u stock_record=%u a=%ls a_part=%ls b=%ls b_part=%ls sgo=%p",run.map.records,stock.stockRecord,
        run.model[0].in.defName,run.model[0].in.part.names[0],b.defName,b.part.names[0],reinterpret_cast<void*>(stock.in.sgo));
    run.m=run.req.modelA ? 0 : 1;
    run.round=0;
    run.phase=Phase::kBegin;
}

void Verdict() noexcept;
void StartCycle() noexcept;
Memory LogMemory(Line& l) noexcept {
    const Memory m=MemoryNow();
    l.Add(" ws=%.1f priv=%.1f heap=%.1f",m.ws,m.priv,m.heap);
    return m;
}

// The lease's pack let go (game thread) after model b's rounds (or a cycle's one): map_packs closes it once nothing holds
// its resources any more (their Preloads released in ExpireStep, the hit's debris gone), Phase::kDrain waits for that.
// False when there is none to wait for.
bool ReleasePack() noexcept {
    if(run.lease<0)return false;
    Mark("pack_release",1,-1);
    mappacks::ReleaseLease(run.lease);
    run.lease=-1;
    run.drain=run.packId;
    run.packId=-1;
    if(run.drain<0)return false;
    run.phase=Phase::kDrain;
    run.since=GameMs();
    return true;
}

// The pack closed or none: the memory wait, the next cycle, or the end.
void AfterClose() noexcept {
    if(run.cycle<run.req.cycles && run.stats[1].packOpen) {
        if(run.cycle==0) {
            run.cyclesT0=GetTickCount64();
            run.settleNext=run.cyclesT0;
            run.settle=swobj::Settle{};
            Line l;
            l.Add("SWOBJ tag=settle_start t_ms=0 samples_needed=%d span_mb=%.1f most_ms=%llu",swobj::kSettleSamples,swobj::kSettleSpanMb,
                  swobj::kSettleMostMs);
            LogMemory(l);
            Log("%s",l.text);
            run.phase=Phase::kSettleMemory;
            return;
        }
        StartCycle();
        return;
    }
    Log("SWOBJ done");
    run.phase=Phase::kIdle;
}

// Waiting for map_packs to close the pack (its Tick counts what still holds its resources).
void DrainStep() noexcept {
    const mappacks::State state=mappacks::Poll(run.drain);
    if(state==mappacks::State::kClosing) {
        if(GameMs()-run.since>kDrainMs)Stop("the extra pack is still held 120 s after its lease was let go (map_packs keeps it open)");
        return;
    }
    const mappacks::Cost c=mappacks::CostOf(run.drain);
    Line l;
    if(run.cycle==0)l.Add("SWOBJ tag=pack_close model=b name=%s",run.req.pack);
    else l.Add("SWOBJ tag=cycle i=%d t_ms=%llu built=%d placed=%d expired=%d",run.cycle,static_cast<unsigned long long>(GetTickCount64()-run.cyclesT0),
               run.stats[1].round[0].built,run.stats[1].round[0].placed,run.stats[1].round[0].expired);
    l.Add(" closed=%d dtor=%d close_us=%.0f drain_ms=%.0f referencers=%d base=%d archive_refs=%d ws_before=%.1f ws_after=%.1f priv_before=%.1f priv_after=%.1f heap_before=%.1f heap_after=%.1f",
          state==mappacks::State::kNone ? 1 : 0,c.dtor ? 1 : 0,c.closeUs,c.drainMs,c.refsAtClose,c.baseRefs,c.archiveRefs,c.wsBefore,c.wsAfter,c.privBefore,c.privAfter,
          c.heapBefore,c.heapAfter);
    AddState(l);
    Log("%s",l.text);
    run.drain=-1;
    if(state!=mappacks::State::kNone){Stop("the extra pack was taken back by another user instead of closing");return;}
    AfterClose();
}

// Before the cycles: one memory sample a second (wall clock: the scene's load goes on whether the game clock runs or
// not) until the last swobj::kSettleSamples of them span under swobj::kSettleSpanMb (private and heap), so the cycles'
// memory carries no load of the scene's own. Not settled in kSettleMostMs: logged stable=0 and no cycles (u6 invalid).
void MemoryWaitStep() noexcept {
    const ULONGLONG now=GetTickCount64();
    if(now<run.settleNext)return;
    run.settleNext=now+swobj::kSettleEveryMs;
    const Memory m=MemoryNow();
    const bool settled=run.settle.Feed(m.priv,m.heap);
    const ULONGLONG waited=now-run.cyclesT0;
    if(!settled && waited<swobj::kSettleMostMs)return;
    Line l;
    l.Add("SWOBJ tag=settle stable=%d waited_ms=%llu samples=%d span_priv=%.1f span_heap=%.1f",settled ? 1 : 0,
          static_cast<unsigned long long>(waited),run.settle.count,swobj::Settle::Span(run.settle.priv),swobj::Settle::Span(run.settle.heap));
    LogMemory(l);
    Log("%s",l.text);
    if(settled){StartCycle();return;}
    Log("SWOBJ done");
    run.phase=Phase::kIdle;
}

// One more cycle: model b's names asked for again (the pack opened anew), one round, the pack let go.
void StartCycle() noexcept {
    ++run.cycle;
    run.m=1;
    run.round=0;
    run.stats[1].packAsked=false;
    run.phase=Phase::kBegin;
}

// The round over the model done: the next model's first round, or the verdict, the pack let go and closed, the cycles.
void NextModel() noexcept {
    run.round=0;
    if(run.cycle==0) {
        if(run.m==0 && run.req.modelB){run.m=1;run.phase=Phase::kBegin;return;}
        Verdict();
    }
    if(ReleasePack())return;
    AfterClose();
}

// Model b's names asked of the packs' indexes before its first lookups (Request::pack: the pack expected to answer):
// mappacks::Ensure opens every pack whose index has one of them (0x190770 into a MapResource of its own, on map_packs'
// worker), the lookups then find what the open map's pack has not. The names are the Preload ctor's (PreloadNeeds) and
// the _hk pieces the destruction asks for. True when the probe waits for it (Phase::kPack); false (logged) when there is
// none to wait for.
bool AskPack() noexcept {
    ModelStats& ms=run.stats[1];
    if(run.m!=1 || run.round!=0 || !run.req.pack[0] || ms.packAsked)return false;
    ms.packAsked=true;
    mappacks::Name names[(swobj::kMostNeeds+2)*swobj::kMostRow*swobj::kMostParts];
    int n=0;
    int parts[swobj::kMostRow];
    const int partCount=DistinctParts(1,parts);
    for(int p=0;p<partCount;++p) {
        swobj::Need need[swobj::kMostNeeds];
        for(int q=0;q<PartCountOf(1,parts[p]);++q) {
            const swobj::Part& part=PartOf(1,parts[p],q);
            const int count=swobj::PreloadNeeds(part,need);
            for(int k=0;k<count;++k)
                names[n++]={need[k].type==swobj::Res::kModel ? mappacks::Kind::kModel : mappacks::Kind::kCollision,part.names[need[k].name]};
            if(part.names[1][0])names[n++]={mappacks::Kind::kModel,part.names[1]};
            if(part.names[2][0])names[n++]={mappacks::Kind::kCollision,part.names[2]};
        }
    }
    const char* const chosen=n ? mappacks::PackOf(names[0].kind,names[0].name) : nullptr;
    run.lease=mappacks::Ensure(names,n);
    int ids[8];
    const int packs=run.lease>=0 ? mappacks::LeasePacks(run.lease,ids,8) : 0;
    run.packId=packs>0 ? ids[0] : -1;
    run.chosenOk=chosen && _stricmp(chosen,run.req.pack)==0 && packs==1;
    Log("SWOBJ tag=pack model=b name=%s chosen=%s packs=%d state=%s cycle=%d",run.req.pack,chosen ? chosen : "-",packs,
        run.lease>=0 ? "opening" : "refused",run.cycle);
    if(run.lease<0)return false;
    run.phase=Phase::kPack;
    run.since=GameMs();
    return true;
}

// Waiting for the lease's packs (the game thread goes on: map_packs' Poll only looks at its worker's done flag).
void PackStep() noexcept {
    const mappacks::LeaseState state=mappacks::PollLease(run.lease);
    if(state==mappacks::LeaseState::kWaiting) {
        if(GameMs()-run.since>kWorkerMs){Stop("the extra pack has not opened within 60 s (its worker still waited for, the pack left)");}
        return;
    }
    const mappacks::Cost c=mappacks::CostOf(run.packId);
    const bool open=state==mappacks::LeaseState::kReady && run.chosenOk;
    if(run.cycle==0)run.stats[1].packOpen=open;
    Line l;
    l.Add("SWOBJ tag=pack model=b name=%s state=%s cycle=%d open_us=%.0f warm_us=%.0f wait_ms=%llu base=%d ws_before=%.1f ws_after=%.1f priv_before=%.1f priv_after=%.1f heap_before=%.1f heap_after=%.1f",
          run.req.pack,open ? "open" : (state==mappacks::LeaseState::kReady ? "not_chosen" : "failed"),run.cycle,c.openUs,c.warmUs,
          static_cast<unsigned long long>(GameMs()-run.since),c.baseRefs,c.wsBefore,c.wsAfter,c.privBefore,c.privAfter,c.heapBefore,c.heapAfter);
    AddState(l);
    Log("%s",l.text);
    if(!open) {
        mappacks::ReleaseLease(run.lease);
        run.lease=-1;
        run.packId=-1;
    }
    run.phase=Phase::kBegin;
}

void StartBuild() noexcept;
void StartShots(const char* label,int only,void (*then)()) noexcept;

void ProbeBeginStep() noexcept {
    if(AskPack())return;
    RoundStats& st=Stats();
    st=RoundStats{};
    if(!Preflight(run.m)){NextModel();return;}
    st.ran=true;
    st.asked=run.req.n;
    if(!LayOut()){Stop(nullptr);return;}
    st.bodies0=LiveBodies();
    Line l;
    l.Add("SWOBJ tag=begin model=%s round=%d n=%d thread=%s",ModelName(run.m),run.round,run.req.n,
          swobj::RoundOnWorker(run.req.thread,run.round) ? "worker" : "game");
    AddState(l);
    Log("%s",l.text);
    // The empty slots photographed before the Preloads are built: a built Preload draws its model at the slot already
    // (the placement adds the collision), so a photo after it is not of the empty ground.
    if(Shooting()){StartShots("empty",-1,&StartBuild);return;}
    StartBuild();
}

// The round's Preloads built, on the worker or the game thread (ProbeBeginStep, after the empty shots when shooting).
void StartBuild() noexcept {
    const bool worker=swobj::RoundOnWorker(run.req.thread,run.round);
    run.next=0;
    if(worker) {
        Job& j=run.job;
        j.slots=run.slots;
        j.count=run.req.n;
        j.map=run.map;
        j.router=false;
        j.done.store(false,std::memory_order_relaxed);
        Mark("worker",run.m,-1,false);   // the worker's Preloads: a death before `tag=built` is in 0x1169B0 on the worker
        run.worker=CreateThread(nullptr,0,&BuildThread,&j,0,nullptr);
        if(!run.worker){Stop("CreateThread failed");return;}
        run.phase=Phase::kWorker;
    } else run.phase=Phase::kBuild;
    run.since=GameMs();
}

void LogBuilt(const char* where) noexcept {
    RoundStats& st=Stats();
    double sum=0.0,most=0.0;
    st.built=0;
    for(int i=0;i<run.req.n;++i) {
        const Slot& s=run.slots[i];
        if(s.preload.ptr && At<const void*>(s.preload.ptr,0)==image+kPreloadVtbl)++st.built;
        sum+=s.buildUs;
        if(s.buildUs>most)most=s.buildUs;
    }
    const Slot& s0=run.slots[0];
    const auto p0=static_cast<const unsigned char*>(s0.preload.ptr);
    Line l;
    l.Add("SWOBJ tag=built model=%s round=%d thread=%s built=%d/%d us_sum=%.0f us_max=%.0f",ModelName(run.m),run.round,where,
          st.built,run.req.n,sum,most);
    if(p0 && Readable(p0,kPreloadSpan))
        l.Add(" vtbl=0x%llX index=%u parts=%llu",static_cast<unsigned long long>(At<const unsigned char*>(p0,0)-image),At<std::uint32_t>(p0,kPreloadIndex),
              static_cast<unsigned long long>(At<std::uint64_t>(p0,kPreloadPartCount)));
    AddState(l);
    Log("%s",l.text);
}

// --- the orientation shots (Request::shot) ---
void StartShots(const char* label,int only,void (*then)()) noexcept {
    Shots& h=run.shots;
    h=Shots{};
    h.label=label;
    h.then=then;
    if(only>=0)h.slots[h.count++]=only;
    else for(int i=0;i<run.req.n;++i)h.slots[h.count++]=i;
    h.since=GameMs();
    Log("SWOBJ tag=shots label=%s slots=%d",label,h.count);
    run.phase=Phase::kShoot;
}

// Survey rows [from, to) of a slot: one log line a row, a character a ray (swobj::SurveyChar).
void SurveyRows(const Slot& s,int slot,const char* label,int from,int to) noexcept {
    for(int j=from;j<to;++j) {
        char h[swobj::kSurveySide+1];
        float top=0;   // the row's highest hit as measured: SurveyChar stops at 61 m
        const float z=s.pos[2]+static_cast<float>(j-swobj::kSurveyHalf)*swobj::kSurveyStep;
        for(int i=0;i<swobj::kSurveySide;++i) {
            const float x=s.pos[0]+static_cast<float>(i-swobj::kSurveyHalf)*swobj::kSurveyStep;
            const float a[3]={x,s.pos[1]+kRayUp,z},b[3]={x,s.pos[1]-kSurveyBelow,z};
            float hit[3];
            const bool got=BuildingRay(a,b,hit)>=0.0f;
            h[i]=swobj::SurveyChar(got,got ? hit[1]-s.pos[1] : 0.0f);
            if(got && hit[1]-s.pos[1]>top)top=hit[1]-s.pos[1];
        }
        h[swobj::kSurveySide]=0;
        Log("SWOBJ tag=survey label=%s slot=%d row=%d x0=%.3f z=%.3f step=%.2f top=%.1f h=%s",label,slot,j,
            s.pos[0]-static_cast<float>(swobj::kSurveyHalf)*swobj::kSurveyStep,z,swobj::kSurveyStep,top,h);
    }
}

void ShootStep() noexcept {
    Shots& h=run.shots;
    if(h.at>=h.count) {
        CamcorderScriptOff();
        Log("SWOBJ tag=shots_done label=%s",h.label);
        if(h.then)h.then();
        return;
    }
    const int slot=h.slots[h.at];
    const Slot& s=run.slots[slot];
    float eye[3],look[3];
    swobj::ShotView(s.pos,eye,look);
    if(h.stage==0) {
        const int to=h.row+kSurveyRowsPerTick<swobj::kSurveySide ? h.row+kSurveyRowsPerTick : swobj::kSurveySide;
        SurveyRows(s,slot,h.label,h.row,to);
        h.row=to;
        if(h.row<swobj::kSurveySide)return;
        if(!CamcorderScript(eye,look)){Stop("the shot's view could not be set (eye on the look point)");return;}
        h.stage=1;
        h.since=GameMs();
        return;
    }
    if(h.stage==1) {
        if(GameMs()-h.since<kShotSettleMs)return;
        alignas(16) float vp[16];
        const bool hasVp=LastShownViewProj(vp);   // the camcorder's view drawn (LastViewProj keeps the game's own meanwhile)
        Line l;
        l.Add("SWOBJ tag=shot label=%s slot=%d stem=%s yaw=%.3f pos=(%.3f,%.3f,%.3f) eye=(%.3f,%.3f,%.3f) look=(%.3f,%.3f,%.3f) vp=",h.label,slot,
              run.req.rowStem[slot],s.yaw,s.pos[0],s.pos[1],s.pos[2],eye[0],eye[1],eye[2],look[0],look[1],look[2]);
        if(hasVp)for(int k=0;k<16;++k)l.Add("%s%.8g",k ? "," : "",vp[k]);
        else l.Add("none");
        Log("%s",l.text);
        h.savedAt=camcap::Read().savedAt;
        camcap::Photo(camcorder::kWhole);   // its file: the writer's "CAMERA photo <path>" line after this one
        h.stage=2;
        h.since=GameMs();
        return;
    }
    const camcap::Status st=camcap::Read();
    const bool done=st.savedAt!=h.savedAt;
    if(!done && GameMs()-h.since<kShotSaveMs)return;
    Log("SWOBJ tag=shot_saved label=%s slot=%d result=%d",h.label,slot,done ? st.saved : 0);
    ++h.at;
    h.stage=0;
    h.row=0;
}

void GoPlace() noexcept {
    run.next=0;
    run.phase=Phase::kPlace;
}
// The Preloads built: placed (the empty slots were photographed before they were built, StartBuild).
void AfterBuilt() noexcept { GoPlace(); }
void GoDelete() noexcept {
    run.phase=Phase::kDelete;
    run.since=GameMs();
}

void WorkerStep() noexcept {
    if(!run.job.done.load(std::memory_order_acquire)) {
        if(GameMs()-run.since>kWorkerMs) {
            Log("SWOBJ stop: the worker has not finished within 60 s (still waited for)");
            Stop(nullptr);
        }
        return;
    }
    WaitForSingleObject(run.worker,INFINITE);
    CloseHandle(run.worker);
    run.worker=nullptr;
    cullqueue::Run(workerCulling);
    if(!run.job.router){Stop("the worker's Havok memory router could not be set up");return;}
    DropHeld();
    LogBuilt("worker");
    AfterBuilt();
}

void BuildStep() noexcept {
    for(int k=0;k<kPerFrame && run.next<run.req.n;++k,++run.next) {
        Mark("preload",run.m,run.next);
        MakePreload(run.slots[run.next],run.map);
    }
    if(run.next<run.req.n)return;
    DropHeld();
    LogBuilt("game");
    AfterBuilt();
}

void PlaceStep() noexcept {
    RoundStats& st=Stats();
    for(int k=0;k<kPerFrame && run.next<run.req.n;++k,++run.next) {
        Slot& s=run.slots[run.next];
        if(!s.preload.ptr || At<const void*>(s.preload.ptr,0)!=image+kPreloadVtbl) {
            Log("SWOBJ tag=place model=%s round=%d slot=%d skipped=no_preload",ModelName(run.m),run.round,run.next);
            continue;
        }
        Mark("place",run.m,run.next);
        const bool ok=Place(s);
        if(s.object.ptr)++st.placed;
        if(ok)++st.attached;
        const auto o=static_cast<const unsigned char*>(s.object.ptr);
        Log("SWOBJ tag=place model=%s round=%d slot=%d ok=%d map=%d obj=%p vtbl=0x%llX record=0x%X hp=%.1f us=%.0f pos=(%.1f,%.1f,%.1f)",ModelName(run.m),
            run.round,run.next,ok ? 1 : 0,s.mapNode ? 1 : 0,s.object.ptr,
            o && Readable(o,kObjSpan) ? static_cast<unsigned long long>(At<const unsigned char*>(o,0)-image) : 0ull,
            o && Readable(o,kObjSpan) ? At<std::uint32_t>(o,kObjRecord) : 0u,o && Readable(o,kObjSpan) ? At<float>(o,kObjHp) : -1.0f,
            s.placeUs,s.pos[0],s.pos[1],s.pos[2]);
    }
    if(run.next<run.req.n)return;
    run.phase=Phase::kSettle;
    run.since=GameMs();
}

void AfterVerify() noexcept;
void SettleStep() noexcept {
    if(GameMs()-run.since<kSettleMs)return;
    RoundStats& st=Stats();
    const Rays r=RaysNow(run.req.n,true);
    st.rayDown=r.down;
    st.rayAcross=r.across;
    st.umbra=0;
    int alive=0;
    for(int i=0;i<run.req.n;++i) {
        if(Registered(run.slots[i].preload.ptr))++st.umbra;
        if(Alive(run.slots[i].object.ctrl))++alive;
    }
    st.bodiesSpawned=LiveBodies();
    st.ownAttached=OwnBodies();
    Line l;
    l.Add("SWOBJ tag=verify model=%s round=%d placed=%d alive=%d ray_down=%d ray_across=%d umbra=%d own_bodies=%d bodies0=%ld bodies_delta=%ld",
          ModelName(run.m),run.round,st.placed,alive,st.rayDown,st.rayAcross,st.umbra,st.ownAttached,st.bodies0,st.bodiesSpawned-st.bodies0);
    AddState(l);
    Log("%s",l.text);
    if(Shooting()){StartShots("built",-1,&AfterVerify);return;}
    AfterVerify();
}

// Building 0 hit: an area of Request::radius at Request::hitY over its ground point; registered with the storey collapse,
// one of Request::storeyRadius at storeyHitY (its lowest storey alone).
void Hit() noexcept {
    ModelStats& ms=run.stats[run.m];
    const Slot& s=run.slots[0];
    const auto o=static_cast<const unsigned char*>(s.object.ptr);
    ms.hpBefore=At<float>(o,kObjHp);
    ms.storeys=storeyed.added[0] ? storeyed.model[StoreysModel(0)].parts.size() : 0;
    ms.stockDestroyedBefore=StockDestroyed(run.map);
    const bool storey=storeyed.added[0];
    const float radius=storey ? run.req.storeyRadius : run.req.radius,y=storey ? run.req.storeyHitY : run.req.hitY;
    const float at[3]={s.pos[0],s.pos[1]+y,s.pos[2]};
    // The collapse's own lines (BUILDING CRACK / RELEASE / FX / DEBRIS) whatever ini Debug says, until the round's delete.
    TraceBuildingCollapse(true);
    Mark("blast",run.m,0);
    ms.damaged=edf41c::Blast(PlayerHuman(),at,radius,run.req.damage);
    Log("SWOBJ tag=damage model=%s blast=%d hp=%.1f r=%.1f y=%.1f storey=%d dmg=%.0f stock_destroyed=%ld",ModelName(run.m),ms.damaged ? 1 : 0,
        ms.hpBefore,radius,y,storey ? 1 : 0,run.req.damage,ms.stockDestroyedBefore);
}

// The verify done: building 0 hit in the first round, else on to the delete. Shooting, the hit is photographed as it
// goes (BurstStep) before the damaged survey and shot.
void AfterVerify() noexcept {
    if(run.round==0 && run.req.damage>0.0f && Alive(run.slots[0].object.ctrl)) {
        if(Shooting()) {
            run.burst=Burst{};
            run.phase=Phase::kBurst;
            run.since=GameMs();
            return;
        }
        Hit();
        run.phase=Phase::kDamage;
    } else run.phase=Phase::kDelete;
    run.since=GameMs();
}

// The hit photographed as it goes: slot 0's fixed view (ShotView) held kShotSettleMs, the hit, then a photo
// swobj::kBurstMs[k] after it (each `SWOBJ tag=shot label=swobj::kBurstLabels[k]`, its actual time `t_ms`; a photo is
// asked for only once the one before is saved, so a slow save makes the next late, never two in flight), then on to the
// damaged survey / shot (DamageStep at once).
void BurstStep() noexcept {
    Burst& b=run.burst;
    const Slot& s=run.slots[0];
    float eye[3],look[3];
    swobj::ShotView(s.pos,eye,look);
    const ULONGLONG now=GameMs();
    if(b.stage==0) {
        if(!CamcorderScript(eye,look)){Stop("the burst's view could not be set (eye on the look point)");return;}
        b.stage=1;
        run.since=now;
        return;
    }
    if(b.stage==1) {
        if(now-run.since<kShotSettleMs)return;
        Hit();
        b.hitAt=now;
        b.stage=2;
        Log("SWOBJ tag=burst_hit slot=0 stem=%s",run.req.rowStem[0]);
        return;
    }
    if(b.waiting) {
        const camcap::Status st=camcap::Read();
        const bool done=st.savedAt!=b.savedAt;
        if(!done && now-b.askedAt<kShotSaveMs)return;
        Log("SWOBJ tag=shot_saved label=%s slot=0 result=%d",swobj::kBurstLabels[b.next-1],done ? st.saved : 0);
        b.waiting=false;
    }
    if(b.next>=swobj::kBurstShots) {
        CamcorderScriptOff();
        run.phase=Phase::kDamage;
        run.since=now-kDamageMs;   // the hit was kBurstMs's last ago already
        return;
    }
    if(now-b.hitAt<swobj::kBurstMs[b.next])return;
    alignas(16) float vp[16];
    const bool hasVp=LastShownViewProj(vp);
    Line l;
    l.Add("SWOBJ tag=shot label=%s slot=0 stem=%s yaw=%.3f t_ms=%llu pos=(%.3f,%.3f,%.3f) eye=(%.3f,%.3f,%.3f) look=(%.3f,%.3f,%.3f) vp=",
          swobj::kBurstLabels[b.next],run.req.rowStem[0],s.yaw,static_cast<unsigned long long>(now-b.hitAt),s.pos[0],s.pos[1],s.pos[2],eye[0],eye[1],
          eye[2],look[0],look[1],look[2]);
    if(hasVp)for(int k=0;k<16;++k)l.Add("%s%.8g",k ? "," : "",vp[k]);
    else l.Add("none");
    Log("%s",l.text);
    b.savedAt=camcap::Read().savedAt;
    camcap::Photo(camcorder::kWhole);
    b.askedAt=now;
    b.waiting=true;
    ++b.next;
}

void DamageStep() noexcept {
    if(GameMs()-run.since<kDamageMs)return;
    ModelStats& ms=run.stats[run.m];
    const Slot& s=run.slots[0];
    const bool alive=Alive(s.object.ctrl);
    const auto o=static_cast<const unsigned char*>(s.object.ptr);
    ms.hpAfter=alive ? At<float>(o,kObjHp) : 0.0f;
    ms.destroyed=!alive || At<unsigned char>(o,kObjDestroyed)!=0;
    ms.stockDestroyedAfter=StockDestroyed(run.map);
    ms.runtimeParts=BuildingModelParts(BuildingId(s.local));
    // What is left of building 0 after the hit: its rays (down / across, as at the verify) and the round's own bodies.
    const Rays r0=RaysNow(1,false);
    Line l;
    l.Add("SWOBJ tag=damaged model=%s alive=%d destroyed=%d hp=%.1f stock_destroyed=%ld runtime_parts=%zu runtime_on=%d ray_down0=%d "
          "ray_across0=%d own_bodies=%d",ModelName(run.m),alive ? 1 : 0,ms.destroyed ? 1 : 0,ms.hpAfter,ms.stockDestroyedAfter,ms.runtimeParts,
          BuildingModeInEffect() ? 1 : 0,r0.down,r0.across,OwnBodies());
    AddState(l);
    Log("%s",l.text);
    if(Shooting())StartShots("damaged",0,&GoDelete);
    else GoDelete();
}

void DeleteStep() noexcept {
    TraceBuildingCollapse(false);
    RoundStats& st=Stats();
    int asked=0;
    for(int i=0;i<run.req.n;++i) {
        Slot& s=run.slots[i];
        if(!Alive(s.object.ctrl))continue;
        auto o=static_cast<unsigned char*>(s.object.ptr);
        if(At<unsigned char>(o,scene::kObjFlags)&scene::kObjDeleted)continue;
        Mark("delete",run.m,i);
        scene::DeleteSceneObject(o);
        ++asked;
    }
    st.bodiesDeleted=LiveBodies();
    const Rays r=RaysNow(run.req.n,true);
    Line l;
    l.Add("SWOBJ tag=delete model=%s round=%d asked=%d ray_down=%d bodies_delta=%ld",ModelName(run.m),run.round,asked,r.down,st.bodiesDeleted-st.bodies0);
    AddState(l);
    Log("%s",l.text);
    run.phase=Phase::kExpire;
    run.since=GameMs();
}

void Verdict() noexcept {
    const ModelStats& b=run.stats[1];
    Line l;
    l.Add("SWOBJ verdict u1=%s u2=%s u3=%s u4=%s u5=%s",swobj::VerdictU1(b),swobj::VerdictU2(run.stats,2,run.req.thread),swobj::VerdictU3(run.stats,2),
          swobj::VerdictU4(run.stats,2),swobj::VerdictU5(true));
    AddState(l);
    Log("%s",l.text);
}

void UndrawStep() noexcept;
void ExpireStep() noexcept {
    RoundStats& st=Stats();
    int expired=0,placed=0;
    for(int i=0;i<run.req.n;++i) {
        const Slot& s=run.slots[i];
        if(!s.object.ctrl)continue;
        ++placed;
        if(!Alive(s.object.ctrl))++expired;
    }
    if(expired<placed && GameMs()-run.since<kExpireMs)return;
    st.expired=expired;
    int umbra=0;
    for(int i=0;i<run.req.n;++i)if(Registered(run.slots[i].preload.ptr))++umbra;
    const Rays r=RaysNow(run.req.n,true);
    st.ownLeft=OwnBodies();
    Line l;
    l.Add("SWOBJ tag=expired model=%s round=%d expired=%d/%d ms=%llu umbra=%d ray_down=%d own_bodies=%d bodies_delta=%ld",ModelName(run.m),run.round,
          expired,placed,static_cast<unsigned long long>(GameMs()-run.since),umbra,r.down,st.ownLeft,LiveBodies()-st.bodies0);
    AddState(l);
    Log("%s",l.text);
    run.culledOut=false;
    run.phase=Phase::kUndraw;
    UndrawStep();
}

// The Preloads out of the culling (a slot whose object was never made is still in it from its build), and once the draw
// that may be running has passed the frame ends' fences (streamworld_props_logic.h RetireQueue), released, then their
// fragments.
void UndrawStep() noexcept {
    std::uint64_t fences=0;
    if(!RenderFencesPassed(fences)){Stop("the render fence wait is not in (frame_pacing.cpp): the Preloads cannot wait out the draw");return;}
    if(!run.culledOut) {
        if(!mapspawn::CullingSettled(run.map.mgr))return;
        for(int i=0;i<run.req.n;++i)
            if(!(run.slots[i].object.ctrl && Alive(run.slots[i].object.ctrl)))mapspawn::LeaveCulling(run.slots[i].preload.ptr);
        run.culledOut=true;
        run.undrawAt=fences;
        return;
    }
    if(!swprops::RetireDue(run.undrawAt,fences))return;
    RoundStats& st=Stats();
    const long liveBefore=LiveBodies();
    int released=0,kept=0;
    for(int i=0;i<run.req.n;++i) {
        Slot& s=run.slots[i];
        if(s.object.ctrl && Alive(s.object.ctrl)){++kept;continue;}
        StoreysDrop(i);   // before its weak reference goes: the registration reads it
        if(s.object.ctrl){DropWeak(s.object.ctrl);s.object=Shared{};}
        MapUnregister(s);
        if(s.preload.ctrl) {
            Mark("release",run.m,i);
            DropStrong(s.preload.ctrl);
            s.preload=Shared{};
            ++released;
        }
    }
    const long liveAfter=LiveBodies();
    st.releaseRemoved=liveBefore>=0 && liveAfter>=0 ? liveBefore-liveAfter : -1;
    Log("SWOBJ tag=release model=%s round=%d released=%d kept=%d bodies_freed=%ld",ModelName(run.m),run.round,released,kept,st.releaseRemoved);
    if(kept) {
        // An object still alive reads its Preload and its fragment: both stay, and no further round may reuse the block.
        if(run.cycle==0)Verdict();
        Stop("objects still alive 15 s after Delete (their Preloads and fragments left)");
        return;
    }
    VirtualFree(run.block,0,MEM_RELEASE);
    run.block=nullptr;
    run.phase=Phase::kRelease;
    run.since=GameMs();
}

void ReleaseStep() noexcept {
    if(GameMs()-run.since<kReleaseMs)return;
    RoundStats& st=Stats();
    st.bodiesReleased=LiveBodies();
    // The slots' positions stay (the fragments are gone): the rays are on the same points.
    const Rays r=RaysNow(run.req.n,true);
    st.raysAfterRelease=swobj::RaysLeft(r.down,r.down0,run.round==0 && run.stats[run.m].damaged);
    Line l;
    l.Add("SWOBJ tag=released model=%s round=%d ray_down=%d rays_left=%d own_attached=%d own_left=%d release_removed=%ld bodies_delta=%ld",ModelName(run.m),
          run.round,r.down,st.raysAfterRelease,st.ownAttached,st.ownLeft,st.releaseRemoved,st.bodiesReleased-st.bodies0);
    AddState(l);
    Log("%s",l.text);
    if(run.cycle==0 && ++run.round<swobj::kRounds){run.phase=Phase::kBegin;return;}
    NextModel();
}

void Begin() noexcept {
    AcquireSRWLockExclusive(&requestLock);
    const Request r=queued;
    pending.store(false,std::memory_order_release);
    ReleaseSRWLockExclusive(&requestLock);
    if(run.block || run.worker){Log("SWOBJ request refused: an earlier run's Preloads are still out");return;}
    StoreysDropAll();
    run.~Run();
    new(&run) Run{};
    run.req=r;
    run.phase=Phase::kScene;
    run.since=GameMs();
    QueryPerformanceCounter(&run.lastTick);
    Log("SWOBJ start: n=%d d=%.0f spacing=%.0f models=%s%s thread=%s dur=%.0f dmg=%.0f r=%.1f b=%s pack=%s cycles=%d row=%d shot=%d",r.n,r.d,
        r.spacing,r.modelA ? "a" : "",r.modelB ? "b" : "",swobj::ThreadName(r.thread),r.durability,r.damage,r.radius,r.stemB,r.pack[0] ? r.pack : "-",
        r.cycles,r.rowCount,r.shot ? 1 : 0);
}
}  // namespace

void StreamWorldObjectsTick() noexcept {
    if(run.phase==Phase::kIdle) {
        if(!pending.load(std::memory_order_acquire))return;
        Begin();
        if(run.phase==Phase::kIdle)return;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    run.frameMs=static_cast<double>(now.QuadPart-run.lastTick.QuadPart)*1000.0/static_cast<double>(freq.QuadPart);
    run.lastTick=now;
    if(run.frameMs>run.frameMax)run.frameMax=run.frameMs;
    if(run.inCall) {
        // The last tick left inside a game call (a fault the module's handler caught): that call is not run again.
        const char* const what=run.inCall;
        const int slot=run.inSlot;
        run.inCall=nullptr;
        LogPointers(slot);
        char why[160];
        std::snprintf(why,sizeof why,"%s faulted (model %s round %d slot %d): not run again, the pointers above",what,ModelName(run.m),run.round,slot);
        Stop(why);
        return;
    }
    switch(run.phase) {
    case Phase::kScene: ProbeSceneStep();break;
    case Phase::kBegin: ProbeBeginStep();break;
    case Phase::kPack: PackStep();break;
    case Phase::kWorker: WorkerStep();break;
    case Phase::kBuild: BuildStep();break;
    case Phase::kPlace: PlaceStep();break;
    case Phase::kSettle: SettleStep();break;
    case Phase::kDamage: DamageStep();break;
    case Phase::kDelete: DeleteStep();break;
    case Phase::kExpire: ExpireStep();break;
    case Phase::kUndraw: UndrawStep();break;
    case Phase::kRelease: ReleaseStep();break;
    case Phase::kDrain: DrainStep();break;
    case Phase::kSettleMemory: MemoryWaitStep();break;
    case Phase::kShoot: ShootStep();break;
    case Phase::kBurst: BurstStep();break;
    default: break;
    }
    run.inCall=nullptr;
    mappacks::MeasureHeap(run.phase!=Phase::kIdle);
}

void ResetStreamWorldObjects() noexcept {
    if(run.phase!=Phase::kIdle)Log("SWOBJ stop: reset during the run (the mission ended, or the module was turned off)%s%s",
                                   run.inCall ? " in " : "",run.inCall ? run.inCall : "");
    TraceBuildingCollapse(false);
    if(run.worker) {
        WaitForSingleObject(run.worker,INFINITE);
        CloseHandle(run.worker);
        run.worker=nullptr;
        cullqueue::Drop(workerCulling);
    }
    // What is still out belongs to the ended map's scene now (Stop's note); a new run starts clean. The preflight's held
    // resources too: their cache may be gone with the map, so they are not let go into it.
    for(Shared& h:run.held)h=Shared{};
    if(run.lease>=0) {
        Log("SWOBJ tag=pack_left model=b name=%s (reset with it held: let go, closed once nothing holds it)",run.req.pack);
        mappacks::ReleaseLease(run.lease);
    }
    run.lease=-1;
    run.packId=-1;
    run.drain=-1;
    run.block=nullptr;
    run.phase=Phase::kIdle;
    mappacks::MeasureHeap(false);
}
}  // namespace crew

// The autopilot's `probe swobj <args>` (tests/autopilot/autopilot.cpp): any thread. False when the arguments do not
// parse (logged); a request already queued is replaced.
extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_StreamWorldObjectsV1(const char* args) {
    swobj::Request r;
    const char* why="";
    if(!swobj::ParseRequest(args,r,&why)) {
        crew::Log("SWOBJ request refused: %s (\"%s\")",why,args ? args : "");
        return false;
    }
    AcquireSRWLockExclusive(&crew::requestLock);
    crew::queued=r;
    crew::pending.store(true,std::memory_order_release);
    ReleaseSRWLockExclusive(&crew::requestLock);
    crew::Log("SWOBJ request queued: %s",args ? args : "");
    return true;
}
