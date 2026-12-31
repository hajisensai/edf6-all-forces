// The voxel buildings' probe (test only, part of EDF6Autopilot). What is asked and why: docs/plan-2026-12-22-voxel-buildings.md
// §10 and §13; what the answers must look like: pylib/voxel_judge.py. Addresses are RVAs of EDF.dll TimeDateStamp 0x678CCB46.
//
// Each item is a step function called once a scene tick on the game thread (Application::OnWorldStepBegin, before the
// tick's physics steps) until it says it is over or its ticks run out. Items that share nothing run side by side (`uses` and
// `after` in kItems; voxel_probe_logic.h StartItems). A fault inside one is caught, logged with its address and ends that item
// alone; its `end` takes back what it put in, under the same guard. Rows (VXPROBE ...):
//   VXPROBE begin P / VXPROBE end P why=done|late|fault    around an item; a launch that dies names it by its last begin
//   VXPROBE shot NAME                                      the driver photographs the window and answers `probe voxel ack NAME`
//   VXPROBE P1 ... key=value ...                           measurements (the judge's; anything else is for the reader)
//   VXPROBE done
// Threads: the draw hooks run on the render workers, the present hook on the render thread; they read tables that the game
// thread fills before it raises a flag, and only count or queue rows.
//
// The plugin's own functions (camera, bullets, the Havok router) are called by their decorated names, found in the linker
// map the driver places beside EDF6VehicleCrew.dll. One that is missing is logged; only what needs it is not measured.
#define NOMINMAX
#include "voxel_probe.h"
#include "voxel_probe_logic.h"
#include "edf/memory.h"
#include "edf/patch.h"
#include "../../src/edf41classes.h"
#include "../../src/gravity.h"
#include "../../src/plugin_net_logic.h"
#include "../../src/thread_cpu.h"
#include "../../src/streamworld_shift_logic.h"
#include "../../src/voxel_runtime.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace autopilot {
namespace {
using Byte=unsigned char;
using namespace voxelprobe;

// ---- The game ----
constexpr std::size_t kWorldStepSlot=0x17E91E0,kSystem=0x20B2958,kStructureTable=0x176B818,kUnitSlot=0x176B9F8;
constexpr unsigned kBodyToObject=0x108260,kCreateBody=0x11AC750,kDescCtor=0x11B0780,kDescTransform=0x11B1B30,kDescFilter=0x11B1880;
constexpr unsigned kAddRef=0x978F20,kRelease=0x978FB0,kMaterialDtor=0x9840C0,kCinfoDtor=0xDA0A90;
constexpr unsigned kAllocate=0x97A6B0,kCompoundCtor=0xDC3CF0,kCompoundReady=0xD65C40,kBoxMake=0xE0EDB0,kBoxConfig=0xDB1900;
constexpr unsigned kInstanceShape=0xDCF750,kInstanceDtor=0xDCF310;
constexpr unsigned kBodyMass=0x11B13D0,kBodyInertia=0x11B1270,kBodyPlace=0x11B1A00;
constexpr unsigned kSetMotion=0x11B1960,kSetFilter=0x11B1840,kBodyFromId=0x11AD2E0,kSetVelocity=0x11B18F0;
constexpr unsigned kGroupWrapper=0x20B2970,kCastRay=0x11A7EE0,kHitReset=0xFDF00,kHitTable=0x1768B78,kGroundTable=0x179CBE8;
constexpr unsigned kDrawCalls[2]={0x175039,0x175F44},kDraw=0x175BF0,kMeshCall=0x175E60,kMesh=0x10FF620,kUnitPose=0x1701D0;
constexpr unsigned kViewEndCall=0x11E3AE2,kViewEnd=0x11B63A0;
constexpr unsigned kStepCalls[2]={0x1199359,0x1199479},kStep=0x11AD780;
constexpr unsigned kSetTurn=0x11B1760;           // a body's angular velocity, the world's axes (docs/re/gravity-re.md)
constexpr std::size_t kSetProperties=0x1756888,kRenderer=0x2136FF0,kSwapChain=0x90;
constexpr std::size_t kBodyStride=0xB0,kMotionStride=0x80,kAabbTable=0x20F1930;
constexpr std::uint32_t kLayerBuilding=crew::voxel::kStandingLayer,kRayBuilding=0x1B,kRayMap=0x16;
constexpr std::uint32_t kTdVehicle=0x2006480,kTdHuman=0x2016A98;
constexpr float kConvexRadius=0.015f,kGravity=14.7f,kTick=1.0f/60.0f;
constexpr std::uint32_t kNone=0xFFFFFFFFu;

// The code this was read from: an entry that differs refuses the whole probe (nothing is called or patched).
struct Print { unsigned at;Byte bytes[8];unsigned size; };
constexpr Print kPrints[]={
    {kDraw,{0x4C,0x8B,0xDC,0x56,0x57,0x41,0x55},7},{kCreateBody,{0x40,0x55,0x53,0x56,0x57},5},
    {kDescCtor,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x4C},8},{kDescTransform,{0x0F,0x28,0x42,0x30,0x0F,0x29,0x41,0x40},8},
    {kDescFilter,{0x89,0x51,0x20,0xC3},4},{kCompoundCtor,{0x40,0x53,0x57,0x48,0x83,0xEC,0x48},7},
    {kBoxMake,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C},8},{kBoxConfig,{0xB8,0xFF,0xFF,0xFF,0xFF,0xC7,0x01,0x0A},8},
    {kInstanceShape,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B},8},
    {kSetMotion,{0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83},8},{kSetFilter,{0x48,0x83,0xEC,0x38,0x48,0x8B,0x81,0x00},8},
    {kBodyFromId,{0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83},8},{kSetVelocity,{0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x4C},8},
    {kUnitPose,{0x4C,0x8B,0x51,0x28,0xB9,0xFF,0xFF,0x00},8},
    {kBodyPlace,{0x40,0x55,0x48,0x83,0xEC,0x70,0x48,0x8D},8},{kBodyToObject,{0x48,0x83,0xEC,0x28,0x48,0x8B,0x05,0xED},8},
    {kSetTurn,{0x48,0x8B,0x81,0x00,0x01,0x00,0x00,0x4C},8},{kSetTurn+0x1F,{0x48,0xFF,0xA0,0xB0,0x00,0x00,0x00},7},     // its twin (kSetVelocity) but for the slot
    {kCastRay,{0x40,0x53,0x56,0x57,0x48,0x81,0xEC,0xA0},8},{kHitReset,{0x33,0xD2,0xB8,0xFF,0xFF,0x00,0x00,0x89},8},
};

Byte* image=nullptr;
LogFn say=nullptr;
HoldKeyFn holdKey=nullptr;

template<class T> T At(const void* p,std::size_t off=0) noexcept { T v{};std::memcpy(&v,static_cast<const Byte*>(p)+off,sizeof(T));return v; }
template<class T> void Put(void* p,std::size_t off,const T& v) noexcept { std::memcpy(static_cast<Byte*>(p)+off,&v,sizeof(T)); }
template<class F> F Fn(unsigned rva) noexcept { return reinterpret_cast<F>(image+rva); }
template<class F> F Slot(const void* object,std::size_t slot) noexcept { return reinterpret_cast<F>(At<void**>(object)[slot]); }

// ---- Rows ----
SRWLOCK rowLock=SRWLOCK_INIT;
std::vector<std::string> rows;
const char* runningItem="none";                  // whose turn it is: of a row that anyone may write
void Row(const char* format,...) noexcept {
    char line[640];
    va_list args;va_start(args,format);
    std::vsnprintf(line,sizeof(line),format,args);
    va_end(args);
    AcquireSRWLockExclusive(&rowLock);
    try { rows.emplace_back(line); } catch(...) {}
    ReleaseSRWLockExclusive(&rowLock);
}

double Counter() noexcept {
    static const double per=[]{LARGE_INTEGER f;QueryPerformanceFrequency(&f);return 1000.0/static_cast<double>(f.QuadPart);}();
    LARGE_INTEGER t;QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart)*per;
}
double(*clock_)() noexcept=&Counter;             // tests/voxel_probe_city_test.cpp has its own, and its own `resolve`
double Ms() noexcept { return clock_(); }
struct Sample {                                  // milliseconds, sorted when asked
    std::vector<double> v;
    void Add(double ms) { v.push_back(ms); }
    double At(double q) { if(v.empty())return -1;std::sort(v.begin(),v.end());return v[static_cast<std::size_t>(q*static_cast<double>(v.size()-1))]; }
};
std::uint32_t seed=0x1222;
float Random(float low,float high) noexcept {
    seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
    return low+(high-low)*(static_cast<float>(seed>>8)/16777215.0f);
}

// ---- The plugin's functions, by name ----
struct Api {
    Byte*(*player)()=nullptr;
    bool(*lastShown)(float*)=nullptr;
    bool(*camera)(const float*,const float*)=nullptr;
    void(*cameraOff)()=nullptr;
    void(*aim)(const float*,const float*,float*)=nullptr;
    bool(*fire)(void*,const float*,const crew::edf41c::Bullet&,void**)=nullptr;
    bool(*blast)(void*,const float*,float,float)=nullptr;
    bool(*isA)(const void*,std::uint32_t)=nullptr;
    bool(*targetOf)(const void*,std::uint32_t,crew::gravity::Target*)=nullptr;
    bool(*setVelocity)(const crew::gravity::Target&,const float*)=nullptr;
    bool(*routerUp)(Byte*)=nullptr;
    void(*routerDown)(Byte*)=nullptr;
    bool(*warp)(Byte*,const float*)=nullptr;
    const crew::plugin_net::OriginTag&(*origin)()=nullptr;
    crew::voxel::Totals(*totals)()=nullptr;       // the runtime's own (src/voxel_runtime.h): the acceptance alone needs them
    bool(*voxelRay)(crew::voxel::BuildingKey,const float*,const float*,float*)=nullptr;
    bool(*voxelTorn)(crew::voxel::BuildingKey,const float*,const float*)=nullptr;
    bool(*voxelFallen)(std::uint32_t)=nullptr;
    bool(*voxelFallenTorn)(std::uint32_t,const float*,const float*)=nullptr;
    void(*voxelSootShown)(bool)=nullptr;
    double(*voxelDrawMs)()=nullptr;
    double(*voxelDrawWallMs)()=nullptr;
    bool(*voxelSelfCheck)(crew::voxel::BuildingKey)=nullptr;
    bool(*voxelStands)(crew::voxel::BuildingKey)=nullptr;
    int(*voxelWorking)(unsigned long*,int)=nullptr;
    void(*voxelHeard)(char*,int)=nullptr;
} api;
struct Symbol { const char* name;void* slot; };
// voxel_probe_run.py --dry looks for every one of these in the build's map (voxel_run.py --dry: the runtime's own as well).
const Symbol kSymbols[]={
    {"?PlayerHuman@crew@@YAPEAEXZ",&api.player},
    {"?LastShownViewProj@crew@@YA_NPEAM@Z",&api.lastShown},
    {"?CamcorderScript@crew@@YA_NPEBM0@Z",&api.camera},
    {"?CamcorderScriptOff@crew@@YAXXZ",&api.cameraOff},
    {"?AimMatrix@edf41c@crew@@YAXPEBM0PEAM@Z",&api.aim},
    {"?FireMade@edf41c@crew@@YA_NPEAXPEBMAEBUBullet@12@PEAPEAX@Z",&api.fire},
    {"?Blast@edf41c@crew@@YA_NPEAXPEBMMM@Z",&api.blast},
    {"?IsA@gravity@crew@@YA_NPEBXI@Z",&api.isA},
    {"?TargetOf@gravity@crew@@YA_NPEBXIPEAUTarget@12@@Z",&api.targetOf},
    {"?SetVelocity@gravity@crew@@YA_NAEBUTarget@12@PEBM@Z",&api.setVelocity},
    {"?RouterUp@mappacks@crew@@YA_NPEAE@Z",&api.routerUp},
    {"?RouterDown@mappacks@crew@@YAXPEAE@Z",&api.routerDown},
    {"?WarpHuman@crew@@YA_NPEAEPEBM@Z",&api.warp},
    {"?CurrentOrigin@plugin_net@crew@@YAAEBUOriginTag@12@XZ",&api.origin},
    {"?VoxelTotals@voxel@crew@@YA?AUTotals@12@XZ",&api.totals},
    {"?VoxelRay@voxel@crew@@YA_N_KQEBM1PEAM@Z",&api.voxelRay},
    {"?VoxelTorn@voxel@crew@@YA_N_KQEBM1@Z",&api.voxelTorn},
    {"?VoxelFallen@voxel@crew@@YA_NI@Z",&api.voxelFallen},
    {"?VoxelFallenTorn@voxel@crew@@YA_NIQEBM0@Z",&api.voxelFallenTorn},
    {"?VoxelSootShown@voxel@crew@@YAX_N@Z",&api.voxelSootShown},
    {"?VoxelDrawMs@voxel@crew@@YANXZ",&api.voxelDrawMs},{"?VoxelDrawWallMs@voxel@crew@@YANXZ",&api.voxelDrawWallMs},
    {"?VoxelSelfCheck@voxel@crew@@YA_N_K@Z",&api.voxelSelfCheck},
    {"?VoxelStands@voxel@crew@@YA_N_K@Z",&api.voxelStands},
    {"?VoxelHeard@voxel@crew@@YAXPEADH@Z",&api.voxelHeard},
    {"?VoxelWorking@voxel@crew@@YAHPEAKH@Z",&api.voxelWorking},
};

// What of the plugin's takes a place or a speed from here: never one that is not finite. Havok's broad phase does not come back from
// one, and the game stands (the acceptance's first run). Told once each; whoever asked is left without what it asked for.
Api plugins;                                     // as they were found
bool Numbers(const char* what,const float* v,int n) noexcept {
    static int said=0;
    for(int i=0;i<n;++i)if(!std::isfinite(v[i])) {
        if(++said<=40)Row("VXPROBE numberless %s at=%g,%g,%g item=%s",what,v[0],n>1 ? v[1] : 0.0f,n>2 ? v[2] : 0.0f,runningItem);
        return false;
    }
    return true;
}
unsigned blastsSent=0;                           // those the plugin said it made
void Checked() noexcept {
    plugins=api;
    if(api.blast)api.blast=[](void* who,const float* at,float radius,float damage) {
        const float all[5]={at[0],at[1],at[2],radius,damage};
        const bool made=Numbers("blast",all,5) && plugins.blast(who,at,radius,damage);
        blastsSent+=made ? 1u : 0u;
        return made;
    };
    if(api.warp)api.warp=[](Byte* who,const float* at) { return Numbers("warp",at,3) && plugins.warp(who,at); };
    if(api.fire)api.fire=[](void* who,const float* m,const crew::edf41c::Bullet& b,void** made) {
        if(made)*made=nullptr;
        return Numbers("fire",m,16) && plugins.fire(who,m,b,made);
    };
    if(api.setVelocity)api.setVelocity=[](const crew::gravity::Target& t,const float* v) { return Numbers("speed",v,3) && plugins.setVelocity(t,v); };
    if(api.camera)api.camera=[](const float* eye,const float* at) { return Numbers("camera",eye,3) && Numbers("camera",at,3) && plugins.camera(eye,at); };
}
// The map must be the loaded DLL's: its timestamp the image's; every address a function's first byte.
int ResolveApi() {
    const HMODULE mod=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    wchar_t file[MAX_PATH]{};
    if(!mod || !GetModuleFileNameW(mod,file,MAX_PATH)){Row("VXPROBE map: the plugin is not loaded");return 0;}
    const auto base=reinterpret_cast<const Byte*>(mod);
    const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
    std::ifstream map(std::filesystem::path(file).replace_extension(L".map"));
    if(!map){Row("VXPROBE map: no linker map beside %ls",file);return 0;}
    std::uintptr_t preferred=0,stamp=0;
    int found=0;
    std::string line;
    while(std::getline(map,line)) {
        constexpr char kBase[]=" Preferred load address is ",kStamp[]=" Timestamp is ";
        if(!line.compare(0,sizeof(kBase)-1,kBase))std::from_chars(line.data()+sizeof(kBase)-1,line.data()+line.size(),preferred,16);
        if(!line.compare(0,sizeof(kStamp)-1,kStamp)) {
            std::from_chars(line.data()+sizeof(kStamp)-1,line.data()+line.size(),stamp,16);
            if(stamp!=pe->FileHeader.TimeDateStamp){Row("VXPROBE map: not the loaded DLL's (stamp %zx, loaded %lx)",stamp,pe->FileHeader.TimeDateStamp);return 0;}
        }
        if(!preferred || !stamp || line.compare(0,6," 0001:"))continue;
        std::istringstream fields(line);
        std::string section,name,type;
        std::uintptr_t va=0;
        fields>>section>>name>>std::hex>>va>>type;
        if(type!="f")continue;
        for(const Symbol& s:kSymbols) {
            if(name!=s.name)continue;
            const auto at=reinterpret_cast<DWORD64>(base)+(va-preferred);
            DWORD64 owner=0;
            const auto entry=RtlLookupFunctionEntry(at,&owner,nullptr);
            if(entry && owner!=reinterpret_cast<DWORD64>(mod))continue;     // a leaf has no entry; another module's is wrong
            if(entry && owner+entry->BeginAddress!=at)continue;
            void* const p=reinterpret_cast<void*>(at);
            std::memcpy(s.slot,&p,sizeof(p));
            ++found;
        }
    }
    for(const Symbol& s:kSymbols)if(!At<void*>(s.slot))Row("VXPROBE map: missing %s",s.name);
    return found;
}

int(*resolve)()=&ResolveApi;

// ---- Havok ----
Byte* Game() noexcept { return At<Byte*>(image,kSystem); }
Byte* World() noexcept { Byte* const g=Game();return g ? At<Byte*>(g,0x68) : nullptr; }
Byte* Writer() noexcept { return World()+0x18; }
const Byte* Reader() noexcept { return World()+0x20; }
struct Body { Byte* p=nullptr;void* ctrl=nullptr;std::uint32_t id=kNone; };

std::uint32_t BodyCount() noexcept { return At<std::uint32_t>(Reader(),0x20); }
const Byte* BodyAt(std::uint32_t id) noexcept { return At<const Byte*>(Reader(),0x18)+std::size_t{id&0xFFFFFFu}*kBodyStride; }
const Byte* MotionOf(std::uint32_t id) noexcept {
    return At<const Byte*>(Reader(),0x158)+std::size_t{At<std::uint32_t>(BodyAt(id),0x80)}*kMotionStride;
}
bool Live(const Byte* b,std::uint32_t index) noexcept { return (At<std::uint32_t>(b,0x54)&3u) && (At<std::uint32_t>(b,0x50)&0xFFFFFFu)==index; }
// Whether the world has it in: one that was taken out of it (a part that broke off, what a grid stands in for) is live till its owner goes.
bool InWorld(std::uint32_t id) noexcept {
    const Byte* const reader=Reader();
    return reinterpret_cast<int(__fastcall*)(const void*,std::uint32_t)>(At<void* const*>(reader)[0x70/8])(reader,id)!=0;
}
std::uint32_t LiveBodies() noexcept {
    std::uint32_t n=0;
    for(std::uint32_t i=0,m=BodyCount();i<m;++i)n+=Live(BodyAt(i),i) ? 1u : 0u;
    return n;
}
// The body's box in the world, as the broadphase has it (grown by what a moving one covers in a step).
void BoundsOf(std::uint32_t id,float* low,float* high) noexcept {
    swshift::AabbOf(reinterpret_cast<const float*>(BodyAt(id)+0x60),low,high);
}
void* OwnerOf(std::uint32_t id) noexcept { return Fn<void*(__fastcall*)(std::uint32_t)>(kBodyToObject)(id); }

// The live body of this very id (its high byte tells it from a later one in the same slot); null: gone.
const Byte* StillThere(std::uint32_t id) noexcept {
    const std::uint32_t i=id&0xFFFFFFu;
    if(i>=BodyCount())return nullptr;
    const Byte* const b=BodyAt(id);
    return Live(b,i) && At<std::uint32_t>(b,0x50)==id ? b : nullptr;
}
std::uint32_t FilterOf(const Byte* b) noexcept { return At<std::uint32_t>(b,0x8C); }
// The box of its shape's real vertices where the body is now: not the body's own box at +0x60, which is grown by its motion.
bool ExtentAt(const Byte* body,const float* at,Extent* out) noexcept {
    using AabbFn=void(__fastcall*)(const void*,const float*,float*);
    const Byte* const table=At<const Byte*>(image,kAabbTable);
    return ShapeExtent(At<const Byte*>(body,0x78),at,[](const void*,std::size_t){return true;},   // under each item's guard
                       [&](const Byte* leaf,const float* m,float* box) {
                           const auto f=At<AabbFn>(table,std::size_t{leaf[0x18]}*0x100+0x18);
                           if(f)f(leaf,m,box);
                           return f!=nullptr;
                       },out);
}
// The group filter's layer table (docs/re/havok-group-filter-re.md): bit a of row b.
bool LayersMeet(std::uint32_t a,std::uint32_t b) noexcept {
    const Byte* const filter=At<const Byte*>(At<const Byte*>(image,kGroupWrapper),8);
    return (At<std::uint32_t>(filter,0x24+4*std::size_t{b&31u})>>(a&31u)&1u)!=0;
}

void AddRef(void* shape) noexcept { Fn<void(__fastcall*)(void*)>(kAddRef)(shape); }
void Release(void* shape) noexcept { if(shape)Fn<void(__fastcall*)(void*)>(kRelease)(shape); }

// The boxes as one hknpCompoundShape, one reference the caller's; null: refused. Any thread with a Havok router.
void* MakeShape(const Box* boxes,int n) noexcept {
    struct alignas(16) Instance { float rotation[4],place[3];std::uint32_t flags;float scale[3];std::uint32_t id;std::int64_t child,rest; };
    static_assert(sizeof(Instance)==0x40);
    struct Info { Instance* instances;std::int32_t count,capacity;std::uint16_t zero;std::int32_t two;std::uint64_t a,b; };
    static_assert(sizeof(Info)==0x28 && offsetof(Info,two)==0x14);
    if(n<=0 || n>256)return nullptr;
    auto* const list=static_cast<Instance*>(_aligned_malloc(sizeof(Instance)*static_cast<std::size_t>(n),16));
    if(!list)return nullptr;
    int made=0;
    for(;made<n;++made) {
        alignas(16) float bounds[8]={boxes[made].low[0],boxes[made].low[1],boxes[made].low[2],0,
                                     boxes[made].high[0],boxes[made].high[1],boxes[made].high[2],0};
        alignas(16) Byte config[0x80]{};
        Fn<void*(__fastcall*)(void*)>(kBoxConfig)(config);
        void* box=nullptr;
        Fn<void*(__fastcall*)(void**,const float*,float,const void*)>(kBoxMake)(&box,bounds,kConvexRadius,config);
        if(!box)break;
        list[made]=Instance{{0,0,0,1},{0,0,0},0x0040FFFFu,{1,1,1},0xFFFFFFFFu,0,0};
        Fn<void(__fastcall*)(void*,void*)>(kInstanceShape)(&list[made],box);
        Release(box);                            // the instance's now
    }
    void* shape=nullptr;
    if(made==n) {
        if(void* const room=Fn<void*(__fastcall*)(std::size_t)>(kAllocate)(0x110)) {
            Info info{list,n,0,0,2,0,0};
            shape=Fn<void*(__fastcall*)(void*,const Info*)>(kCompoundCtor)(room,&info);
            Fn<void(__fastcall*)(void*)>(kCompoundReady)(shape);
        }
    }
    for(int i=0;i<made;++i)Fn<void(__fastcall*)(void*)>(kInstanceDtor)(&list[i]);
    _aligned_free(list);
    return shape;
}

void DropControl(void* ctrl) noexcept {          // a std::_Ref_count_base's strong reference
    if(!ctrl)return;
    auto* const uses=reinterpret_cast<volatile long*>(static_cast<Byte*>(ctrl)+8);
    if(_InterlockedDecrement(uses))return;
    Slot<void(__fastcall*)(void*)>(ctrl,0)(ctrl);
    if(!_InterlockedDecrement(uses+1))Slot<void(__fastcall*)(void*)>(ctrl,1)(ctrl);
}
void SetOwner(std::uint32_t id,void* owner) noexcept {
    // The size is read as 64 bits off the stack (EDF+DAF270): an int there leaves its upper half to chance, and the copy goes wild.
    Slot<void(__fastcall*)(void*,std::uint32_t,std::uint32_t,const void*,std::size_t)>(Writer(),45)(Writer(),id,0,&owner,sizeof(owner));
}
enum Motion { kStatic,kKeyframed,kDynamic };
void SetMotion(const Body& b,Motion motion) noexcept { Fn<void(__fastcall*)(void*,int)>(kSetMotion)(b.p,motion); }
void SetFilter(const Body& b,std::uint32_t filter) noexcept { Fn<void(__fastcall*)(void*,std::uint32_t,std::uint8_t)>(kSetFilter)(b.p,filter,1); }
// Only one the solver moves: a static body has no motion of its own, all of them share the world's first.
bool SetSpeed(std::uint32_t id,const float* v) noexcept {
    const std::uint32_t i=id&0xFFFFFFu;
    if(i>=BodyCount() || !Live(BodyAt(i),i) || !AWallStops(At<std::uint32_t>(BodyAt(i),0x54)))return false;
    void* const p=Fn<void*(__fastcall*)(void*,std::uint32_t)>(kBodyFromId)(Game()+0x10,id);
    if(!p)return false;
    alignas(16) const float speed[4]={v[0],v[1],v[2],0};
    Fn<void(__fastcall*)(void*,const float*)>(kSetVelocity)(p,speed);
    return true;
}
// Turned about the upright alone, radians a second.
void SetTurn(std::uint32_t id,float about) noexcept {
    const std::uint32_t i=id&0xFFFFFFu;
    if(i>=BodyCount() || !Live(BodyAt(i),i) || !AWallStops(At<std::uint32_t>(BodyAt(i),0x54)))return;
    void* const p=Fn<void*(__fastcall*)(void*,std::uint32_t)>(kBodyFromId)(Game()+0x10,id);
    alignas(16) const float turn[4]={0,about,0,0};
    if(p)Fn<void(__fastcall*)(void*,const float*)>(kSetTurn)(p,turn);
}
// As 0x4CD930 makes one. `like`: a body whose material and motion properties it shares (null: its own).
bool ExtentOf(const Byte* body,Extent* out) noexcept { return ExtentAt(body,reinterpret_cast<const float*>(body),out); }
// How deep it is in a box that stands along the axes, by its own box as it is turned (voxel_probe_logic.h Deep).
float DeepIn(const Byte* body,const Extent& in) noexcept {
    constexpr float kNowhere[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    Extent own;
    return ExtentAt(body,kNowhere,&own) ? Deep(Turn(own,reinterpret_cast<const float*>(body)),in) : std::numeric_limits<float>::quiet_NaN();
}
Body MakeBody(void* shape,const float* place,Motion motion,std::uint32_t filter,void* owner,const Body* like=nullptr) noexcept {
    if(!Numbers("body",place,3))return {};
    alignas(16) Byte desc[0x1C0]{};
    Fn<void(__fastcall*)(void*)>(kDescCtor)(desc);
    desc[0x38]=static_cast<Byte>(motion);
    if(motion==kKeyframed)desc[0x26]=1;
    AddRef(shape);AddRef(shape);
    void* const oldA=At<void*>(desc,0x10);void* const oldB=At<void*>(desc,0x1A0);
    Put(desc,0x10,shape);Put(desc,0x1A0,shape);
    Release(oldA);Release(oldB);
    alignas(16) const float m[16]={1,0,0,0,0,1,0,0,0,0,1,0,place[0],place[1],place[2],1};
    Fn<void(__fastcall*)(void*,const float*)>(kDescTransform)(desc,m);
    Fn<void(__fastcall*)(void*,std::uint32_t)>(kDescFilter)(desc,filter);
    if(like) {
        for(const std::size_t from:{std::size_t{0xD0},std::size_t{0xE0}}) {
            const std::size_t to=from==0xD0 ? 0x180 : 0x190;
            void* const ctrl=At<void*>(like->p,from+8);
            if(ctrl)_InterlockedIncrement(reinterpret_cast<volatile long*>(static_cast<Byte*>(ctrl)+8));
            Put(desc,to,At<void*>(like->p,from));Put(desc,to+8,ctrl);
        }
    }
    void* out[2]={};
    Fn<void*(__fastcall*)(void*,void**,void*)>(kCreateBody)(Game()+0x10,out,desc);
    Body b;b.p=static_cast<Byte*>(out[0]);b.ctrl=out[1];
    if(b.p)b.id=At<std::uint32_t>(b.p,0xF0);
    Release(At<void*>(desc,0x1A0));
    DropControl(At<void*>(desc,0x198));DropControl(At<void*>(desc,0x188));
    Release(At<void*>(desc,0xC8));
    Fn<void(__fastcall*)(void*)>(kMaterialDtor)(desc+0xC0);
    Fn<void(__fastcall*)(void*)>(kCinfoDtor)(desc+0x10);
    if(b.p && owner)SetOwner(b.id,owner);
    return b;
}
void DropBody(Body& b) noexcept { if(b.p)DropControl(b.ctrl);b=Body{}; }
void SetShape(std::uint32_t id,void* shape) noexcept {
    Slot<void(__fastcall*)(void*,std::uint32_t,void*,int)>(Writer(),34)(Writer(),id,shape,0);
}
void SetPlace(const Body& b,const float* place) noexcept {
    if(!Numbers("place",place,3))return;
    alignas(16) const float at[4]={place[0],place[1],place[2],1};
    Fn<void(__fastcall*)(void*,const float*)>(kBodyPlace)(b.p,at);
}

struct Hit { float distance=-1;std::uint32_t body=kNone;float point[3]{}; };
Hit Cast(const float* a,const float* b,std::uint32_t filter,bool ground=false) noexcept {
    struct alignas(16) Input { float from[4],to[4];std::uint32_t filter,zero;std::uint64_t rest; };
    if(!Numbers("ray",a,3) || !Numbers("ray",b,3))return {};
    const Input in{{a[0],a[1],a[2],1},{b[0],b[1],b[2],1},filter,0,0};
    alignas(16) Byte hits[0xA0]{};
    Put(hits,0,static_cast<const void*>(image+(ground ? kGroundTable : kHitTable)));
    Fn<void(__fastcall*)(void*)>(kHitReset)(hits);
    Fn<void(__fastcall*)(void*,void*,const Input*)>(kCastRay)(Game()+0x10,hits,&in);
    Hit h;
    if(!At<std::int32_t>(hits,0x0C))return h;
    const float f=At<float>(hits,0x50);
    if(!std::isfinite(f) || f<0 || f>1)return h;
    h.distance=f*std::sqrt((b[0]-a[0])*(b[0]-a[0])+(b[1]-a[1])*(b[1]-a[1])+(b[2]-a[2])*(b[2]-a[2]));
    h.body=At<std::uint32_t>(hits,0x78);
    std::memcpy(h.point,hits+0x30,12);
    return h;
}
// The nearer of two rays: the buildings' and the fallen ones' own layer. By the layer table the first does not meet a fallen body,
// the second meets standing and fallen ones and nothing else; A2M tells what rays do in the world.
Hit CastBoth(const float* a,const float* b) noexcept {
    const Hit one=Cast(a,b,kRayBuilding),two=Cast(a,b,crew::voxel::kFallenLayer);
    return one.distance<0 || (two.distance>=0 && two.distance<one.distance) ? two : one;
}
bool OfBuildings(std::uint32_t body) noexcept;
float GroundUnder(float x,float y,float z) noexcept {   // the map's ground under y, whatever stands or lies on it of the buildings; -10000: none
    const float bottom=y-600;
    return GroundBelow<Hit>(y,[&](float from,Hit* h) noexcept {
        const float a[3]={x,from,z},b[3]={x,bottom,z};
        if(from<=bottom)return false;
        *h=Cast(a,b,kRayMap,true);
        return h->distance>=0;
    },[](const Hit& h) noexcept { return OfBuildings(h.body); });
}
float GroundAt(float x,float z) noexcept { return GroundUnder(x,300,z); }

// ---- A wall of cells (voxel_probe_logic.h) as a body ----
struct Wall : Grid {
    Body body;
    void* shapes[2]{};                           // whole, holed
    int boxes[2]{};
};
bool RaiseWall(Wall& w,float x,float z,void* owner,bool holed) noexcept {
    const float half=w.cell*static_cast<float>(w.nx)/2;
    float y=10000;                                // its lowest corner: no gap under it on a slope
    for(int i=0;i<=8;++i)y=std::min(y,GroundAt(x-half+half*static_cast<float>(i)/4,z));
    if(y<-9000)return false;
    w.corner[0]=x-half;w.corner[1]=y-0.02f;w.corner[2]=z;
    Box boxes[256];
    for(int k=0;k<2;++k) {
        w.boxes[k]=WallBoxes(w,k==1,boxes,256);
        w.shapes[k]=MakeShape(boxes,w.boxes[k]);
        if(!w.shapes[k])return false;
    }
    w.body=MakeBody(w.shapes[holed ? 1 : 0],w.corner,kStatic,kLayerBuilding,owner);
    return w.body.p!=nullptr;
}
void LowerWall(Wall& w) noexcept { DropBody(w.body);for(void*& s:w.shapes){Release(s);s=nullptr;} }

// ---- The run ----
struct Building { Byte* object=nullptr;std::uint32_t body=kNone;float place[3]{};int bodies=0; };
// kTall is a closed box and hides the whole of kBehind from kTallEye (P6; tests/test_voxel_probe_run.py works that out).
enum Which { kSmall,kTall,kBehind,kTurned,kWay,kBuildings };   // kTurned, kWay: the acceptance's alone
constexpr float kProbeField[kTurned][2]={{0,75},{-60,110},{-60,150}};   // from the player's start, m (x, z)
constexpr float kAcceptField[kBuildings][2]={{0,25},{28,31},{10,90},{115,90},{95,-30}};   // then a house turned by 30 degrees, and one for the damage told straight to it
constexpr float kTallEye[3]={5,14,-60},kTallAt[3]={0,12,0};                // from kTall's place
const float (*expected)[2]=kProbeField;
int buildingCount=kTurned;
bool accepting=false;
// A stock city's (`mode=city`, voxel_city_run.py): which of the map's records they are, and the box of each one's matter in its own frame.
enum CityWhich { kHoled,kFelled,kRazedBroken,kRazedWhole,kStocks };
struct CityBuilding { std::int32_t record=-1;float low[3]{},high[3]{}; } cityBuildings[kBuildings];
bool inCity=false;
// A real place's streamed ones (`mode=world`, bigworld_voxel.py), as a city's: one holed, one felled, and one nobody touches (kApart).
bool inWorld=false;
constexpr int kApart=kRazedBroken,kWorldBuildings=3;
float farAt[2]{};                                // m from the player's start: there none of them stands by itself but for having been broken
float goneAt[2]{};                               // and there their blocks are let go, whatever became of them
float cityField[kBuildings][2]{};
crew::voxel::BuildingKey keys[5]{};              // the acceptance's first two buildings, the turned one, the self-check's and kWay's, as the props' table names them
constexpr float kSelfField[2]={-95,-30};         // the self-check's own block, like the first two: nothing else is asked of it, whatever becomes of it
Building buildings[kBuildings];
bool OfBuildings(std::uint32_t body) noexcept {          // a probed one's, or fallen of any
    if(api.voxelFallen && api.voxelFallen(body))return true;
    const void* const owner=OwnerOf(body);
    return owner && std::any_of(std::begin(buildings),std::end(buildings),[&](const Building& b) { return b.object==owner; });
}
float start[3]{};                                // the player's place when armed
Byte* player=nullptr;
wchar_t folder[MAX_PATH]{};

const float* PlaceOf(const void* object) noexcept { return reinterpret_cast<const float*>(static_cast<const Byte*>(object)+0x90); }

void FindBuildings() noexcept {
    for(Building& b:buildings)b=Building{};
    float best[kBuildings];
    std::fill(std::begin(best),std::end(best),inWorld ? 1.0f : 12.0f);      // told where they stand to the centimetre
    for(std::uint32_t i=0,n=BodyCount();i<n;++i) {
        const Byte* const b=BodyAt(i);
        if(!Live(b,i))continue;
        const std::uint32_t id=At<std::uint32_t>(b,0x50);
        auto* const object=static_cast<Byte*>(OwnerOf(id));
        if(!object || At<const Byte*>(object)!=image+kStructureTable)continue;
        for(int k=0;k<buildingCount;++k) {
            if(inCity && !inWorld && At<std::int32_t>(object,0x1A8)!=cityBuildings[k].record)continue;
            const float* const at=PlaceOf(object);
            const float dx=at[0]-start[0]-expected[k][0],dz=at[2]-start[2]-expected[k][1],apart=std::sqrt(dx*dx+dz*dz);
            if(object==buildings[k].object){++buildings[k].bodies;continue;}
            if(apart>=best[k])continue;
            best[k]=apart;
            buildings[k].object=object;buildings[k].body=id;buildings[k].bodies=1;
            std::memcpy(buildings[k].place,at,12);
        }
    }
}

// ---- Photos ----
unsigned ticks=0;                                // since the stage began
char shotName[32]{};
volatile LONG shotAcked=0;                       // the driver has done what it was last asked for, a photo or a flight
int shotTicks=-1,shotAt=0;
float looked[6]{};bool looking=false;unsigned movedAt=0;
bool Look(const float* eye,const float* at) noexcept {
    const float now[6]={eye[0],eye[1],eye[2],at[0],at[1],at[2]};
    if(looking && !std::memcmp(now,looked,sizeof(now)))return true;     // the last item's view: nothing to settle
    std::memcpy(looked,now,sizeof(now));movedAt=ticks;
    return looking=api.camera && api.camera(eye,at);
}
void LookAway() noexcept { if(looking && api.cameraOff)api.cameraOff();looking=false; }     // the soldier's own again: he can walk
// Called every tick until true: the view has settled (90 ticks after the camera moved, 40 after anything else changed), the
// driver has its photo (or did not answer in 15 s).
bool Photo(const char* name) noexcept {
    if(shotTicks<0) {
        shotTicks=0;strncpy_s(shotName,name,_TRUNCATE);InterlockedExchange(&shotAcked,0);
        shotAt=std::max(40,90-static_cast<int>(std::min(ticks-movedAt,90u)));
    }
    ++shotTicks;
    if(shotTicks==shotAt)Row("VXPROBE shot %s",name);
    const bool late=shotTicks>shotAt+900;
    if(late)Row("VXPROBE shot-missed %s",name);
    if(!late && !(shotTicks>shotAt && InterlockedCompareExchange(&shotAcked,0,0)))return false;
    shotTicks=-1;
    return true;
}
// A box's outline on the screen, 0..1 from the top left: what the driver compares the photos in.
bool ScreenBox(const float* low,const float* high,float* out) noexcept {
    alignas(16) float m[16];
    if(!api.lastShown || !api.lastShown(m))return false;
    out[0]=out[1]=2;out[2]=out[3]=-1;
    for(int i=0;i<8;++i) {
        const float p[3]={(i&1) ? high[0] : low[0],(i&2) ? high[1] : low[1],(i&4) ? high[2] : low[2]};
        float c[4];
        for(int k=0;k<4;++k)c[k]=p[0]*m[k]+p[1]*m[4+k]+p[2]*m[8+k]+m[12+k];
        if(c[3]<0.1f)return false;
        const float x=(c[0]/c[3]+1)/2,y=(1-c[1]/c[3])/2;
        out[0]=std::min(out[0],x);out[1]=std::min(out[1],y);out[2]=std::max(out[2],x);out[3]=std::max(out[3],y);
    }
    return true;
}
void RowBox(const char* item,const char* name,const float* low,const float* high) noexcept {
    float b[4];
    if(ScreenBox(low,high,b))Row("VXPROBE %s box %s x0=%.4f y0=%.4f x1=%.4f y1=%.4f",item,name,b[0],b[1],b[2],b[3]);
    else Row("VXPROBE %s box %s none",item,name);
}

// ---- The draw hooks ----
using DrawFn=void(__fastcall*)(void*,Byte*,int,Byte*,Byte*,std::uint32_t);
using MeshFn=void(__fastcall*)(Byte*,Byte*,std::uint64_t,std::uint32_t,std::uint8_t,void*);
using PoseFn=void(__fastcall*)(Byte*,Byte*,int,Byte*);
DrawFn nextDraw[2]{};
MeshFn nextMesh=nullptr;
PoseFn nextPose=nullptr;
constexpr int kItemsMost=96,kPasses=8,kModelsMost=24;
struct Drawn {
    const Byte* items[kItemsMost];LONG n;        // the placement's draw items (Preload's three render objects)
    volatile LONG units[kPasses];                // drawn since the last Reset, by pass
    volatile LONG coloured[kPasses];             // those of them drawn with a colour target bound
    volatile LONG hidden;
    void* volatile models[kModelsMost];          // the models its groups drew with
} drawn[kBuildings];
volatile LONG watching=0,copyMode=0,copied[kPasses],copyFaults=0,replaced[kPasses],groupsSeen[kPasses],presents=0;
constexpr float kCopyShift=20;
volatile DWORD drawThreads[32];
volatile LONG drawTypes[4];                      // immediate, deferred, other

struct OwnGeometry { const void* mesh;Byte* copies[2]; };   // [0] taller vertices, [1] lifted vertices
OwnGeometry own[96];
volatile LONG owns=0;
thread_local int tlsOwn=-1,tlsReplaced=0;          // the copy's vertices; meshes drawn with ours instead, this copy

void KeepOne(volatile DWORD* list,int n,DWORD id) noexcept {
    for(int i=0;i<n;++i) {
        if(list[i]==id)return;
        if(!list[i] && !InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&list[i]),static_cast<LONG>(id),0))return;
    }
}
int DrawnBy(const Byte* item) noexcept {
    for(int k=0;k<kBuildings;++k)for(LONG i=0;i<drawn[k].n;++i)if(drawn[k].items[i]==item)return k;
    return -1;
}
void __fastcall ShiftedPose(Byte* unit,Byte* view,int bones,Byte* out) {
    alignas(16) Byte poses[64*0x20];
    if(bones>64)bones=64;
    nextPose(unit,view,bones,poses);
    for(int i=0;i<bones;++i)*reinterpret_cast<float*>(poses+i*0x20+0x10)+=kCopyShift;
    std::memcpy(out,poses,static_cast<std::size_t>(bones)*0x20);
}
void __fastcall PoseHook(Byte* unit,Byte* view,int bones,Byte* out) {
    nextPose(unit,view,bones,out);
    if(!InterlockedCompareExchange(&watching,0,0))return;
    const int k=DrawnBy(At<const Byte*>(unit,0x28));
    if(k<0 || !drawn[k].hidden)return;
    for(int i=0;i<bones;++i)*reinterpret_cast<float*>(out+i*0x20+0x14)-=100000.0f;   // the render contract's way of not drawing it
}
int Fault(EXCEPTION_POINTERS* e,const char* where) noexcept;
void SeeDepth(ID3D11DeviceContext* c) noexcept;
int ColourTargets(ID3D11DeviceContext* c) noexcept {
    ID3D11RenderTargetView* views[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    if(c)c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,views,nullptr);
    int n=0;
    for(auto* v:views)if(v){++n;v->Release();}
    return n;
}
void Watch(int site,void* scratch,Byte* group,int pass,Byte* context,Byte* view,std::uint32_t flags) noexcept {
    __try {
        const int p=pass&(kPasses-1);
        InterlockedIncrement(&groupsSeen[p]);
        KeepOne(drawThreads,32,GetCurrentThreadId());
        if(auto* const d3d=At<ID3D11DeviceContext*>(context,8)) {
            const D3D11_DEVICE_CONTEXT_TYPE t=d3d->GetType();
            InterlockedIncrement(&drawTypes[t==D3D11_DEVICE_CONTEXT_IMMEDIATE ? 0 : t==D3D11_DEVICE_CONTEXT_DEFERRED ? 1 : 2]);
        }
        Byte* const model=At<Byte*>(group,0x20);
        Byte* unit=At<Byte*>(group,0x10);
        int targets=-1;
        for(int left=std::min(At<int>(group,0xC),4096);unit && left>0;--left,unit=At<Byte*>(unit,0x10)) {
            const int k=DrawnBy(At<const Byte*>(unit,0x28));
            if(k<0)continue;
            InterlockedIncrement(&drawn[k].units[p]);
            if(targets<0)targets=ColourTargets(At<ID3D11DeviceContext*>(context,8));
            if(targets)InterlockedIncrement(&drawn[k].coloured[p]);
            if(p==1)SeeDepth(At<ID3D11DeviceContext*>(context,8));
            for(void* volatile& m:drawn[k].models) {
                if(m==model)break;
                if(!m && !InterlockedCompareExchangePointer(&m,model,nullptr))break;
            }
            const LONG mode=InterlockedCompareExchange(&copyMode,0,0);
            if(!mode || k!=kSmall)continue;
            alignas(16) Byte one[0x40],mine[0x60];
            std::memcpy(one,group,sizeof(one));std::memcpy(mine,unit,sizeof(mine));
            void* table[8];
            std::memcpy(table,At<void**>(unit),sizeof(table));
            table[1]=reinterpret_cast<void*>(&ShiftedPose);
            Put(mine,0,static_cast<void**>(table));Put(mine,0x10,static_cast<void*>(nullptr));
            Put(one,0xC,1);Put(one,0x10,static_cast<Byte*>(mine));
            tlsReplaced=0;
            tlsOwn=mode-2;                       // 1: the model's vertices, 2: vertices of ours
            nextDraw[site](scratch,one,pass,context,view,flags);
            tlsOwn=-1;
            InterlockedIncrement(&copied[p]);
            if(tlsReplaced)InterlockedIncrement(&replaced[p]);
        }
    } __except(Fault(GetExceptionInformation(),"draw")) {
        tlsOwn=-1;
        InterlockedIncrement(&copyFaults);
        InterlockedExchange(&copyMode,0);
    }
}
template<int S> void __fastcall DrawHook(void* scratch,Byte* group,int pass,Byte* context,Byte* view,std::uint32_t flags) {
    nextDraw[S](scratch,group,pass,context,view,flags);
    if(InterlockedCompareExchange(&watching,0,0))Watch(S,scratch,group,pass,context,view,flags);
}
void __fastcall MeshHook(Byte* mesh,Byte* context,std::uint64_t pass,std::uint32_t count,std::uint8_t flag,void* last) {
    if(tlsOwn>=0)
        for(LONG i=0,n=owns;i<n;++i)if(own[i].mesh==mesh){mesh=own[i].copies[tlsOwn];++tlsReplaced;break;}
    nextMesh(mesh,context,pass,count,flag,last);
}

// ---- Umbra's occlusion culling (bit 1 of the camera's properties, set anew every frame before its query) ----
using PropertiesFn=void(__fastcall*)(void*,std::uint32_t);
PropertiesFn nextProperties=nullptr;
volatile LONG cullOff=0,propertySeen=0,propertyCalls=0;
void __fastcall PropertiesHook(void* camera,std::uint32_t mask) {
    InterlockedIncrement(&propertyCalls);
    InterlockedOr(&propertySeen,static_cast<LONG>(mask));
    nextProperties(camera,cullOff ? mask&~2u : mask);
}

// ---- The scene's depth (asked by the game's thread, copied where a view's world ends, read at a present) ----
// 0 nothing, 1 asked, 2 copied, 3 read, 4 it cannot be had (depthWhy).
volatile LONG depthIs=0;
const char* depthWhy="";
float depthEye[3]{};                             // the camera asked for: other views (a sight's, the map's) end too
DepthPicture depthSeen;
ID3D11Texture2D* depthStaging=nullptr;DXGI_FORMAT depthFormat=DXGI_FORMAT_UNKNOWN;
ID3D11Texture2D* volatile depthBound=nullptr;    // what the colours of our buildings were drawn against, when none is bound at the end
ID3D11Texture2D* BoundDepth(ID3D11DeviceContext* c) noexcept {
    ID3D11DepthStencilView* view=nullptr;
    c->OMGetRenderTargets(0,nullptr,&view);
    if(!view)return nullptr;
    D3D11_DEPTH_STENCIL_VIEW_DESC d{};
    view->GetDesc(&d);
    ID3D11Resource* r=nullptr;ID3D11Texture2D* t=nullptr;
    view->GetResource(&r);view->Release();
    if(!r)return nullptr;
    if(d.ViewDimension==D3D11_DSV_DIMENSION_TEXTURE2D && d.Texture2D.MipSlice==0)r->QueryInterface(__uuidof(ID3D11Texture2D),reinterpret_cast<void**>(&t));
    r->Release();
    return t;
}
void NoDepth(const char* why) noexcept { depthWhy=why;InterlockedExchange(&depthIs,4); }
void SeeDepth(ID3D11DeviceContext* c) noexcept {
    if(InterlockedCompareExchange(&depthIs,0,0)!=1 || depthBound || !c || ColourTargets(c)==0)return;
    ID3D11Texture2D* const t=BoundDepth(c);
    if(t && InterlockedCompareExchangePointer(reinterpret_cast<void* volatile*>(&depthBound),t,nullptr))t->Release();
}
void TakeDepth(ID3D11DeviceContext* c,const Byte* view) noexcept {
    if(!c || !view)return;
    float eye[3];
    if(!depthSeen.Take(reinterpret_cast<const float*>(view+0x20),reinterpret_cast<const float*>(view+0x60)) || !depthSeen.Eye(eye) || Apart(eye,depthEye)>1)return;
    UINT n=1;D3D11_VIEWPORT port{};
    c->RSGetViewports(&n,&port);
    ID3D11Texture2D* t=BoundDepth(c);
    if(!t)t=static_cast<ID3D11Texture2D*>(InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&depthBound),nullptr));
    if(!t)return;                                // the next frame's, then
    D3D11_TEXTURE2D_DESC d{};
    t->GetDesc(&d);
    switch(d.Format) {
    case DXGI_FORMAT_D32_FLOAT:case DXGI_FORMAT_R32_TYPELESS:depthFormat=DXGI_FORMAT_R32_TYPELESS;break;
    case DXGI_FORMAT_D24_UNORM_S8_UINT:case DXGI_FORMAT_R24G8_TYPELESS:depthFormat=DXGI_FORMAT_R24G8_TYPELESS;break;
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:case DXGI_FORMAT_R32G8X24_TYPELESS:depthFormat=DXGI_FORMAT_R32G8X24_TYPELESS;break;
    default:t->Release();NoDepth("format");return;
    }
    if(d.SampleDesc.Count!=1 || d.ArraySize!=1 || n==0 || !(port.Width>=640)){t->Release();NoDepth("samples");return;}
    d.MipLevels=1;d.Format=depthFormat;d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ID3D11Device* device=nullptr;
    c->GetDevice(&device);
    if(depthStaging){depthStaging->Release();depthStaging=nullptr;}
    const bool made=SUCCEEDED(device->CreateTexture2D(&d,nullptr,&depthStaging));
    device->Release();
    if(made) {
        c->CopySubresourceRegion(depthStaging,0,0,0,0,t,0,nullptr);
        depthSeen.wide=static_cast<int>(d.Width);depthSeen.high=static_cast<int>(d.Height);
        depthSeen.port[0]=port.TopLeftX;depthSeen.port[1]=port.TopLeftY;depthSeen.port[2]=port.Width;depthSeen.port[3]=port.Height;
    }
    t->Release();
    if(made)InterlockedExchange(&depthIs,2);else NoDepth("staging");
}
void ReadDepth(ID3D11DeviceContext* c) {
    D3D11_MAPPED_SUBRESOURCE m{};
    const HRESULT hr=c->Map(depthStaging,0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
    if(hr==DXGI_ERROR_WAS_STILL_DRAWING)return;
    if(FAILED(hr)){NoDepth("map");return;}
    depthSeen.depth.resize(static_cast<std::size_t>(depthSeen.wide)*static_cast<std::size_t>(depthSeen.high));
    const std::size_t stride=depthFormat==DXGI_FORMAT_R32G8X24_TYPELESS ? 8 : 4;
    for(int y=0;y<depthSeen.high;++y)for(int x=0;x<depthSeen.wide;++x) {
        const Byte* const at=static_cast<const Byte*>(m.pData)+static_cast<std::size_t>(y)*m.RowPitch+static_cast<std::size_t>(x)*stride;
        depthSeen.depth[static_cast<std::size_t>(y)*static_cast<std::size_t>(depthSeen.wide)+static_cast<std::size_t>(x)]=
            depthFormat==DXGI_FORMAT_R24G8_TYPELESS ? static_cast<float>(At<std::uint32_t>(at)&0xFFFFFFu)/16777215.0f : At<float>(at);
    }
    c->Unmap(depthStaging,0);
    InterlockedExchange(&depthIs,3);
}
using ViewFn=void(__fastcall*)(void*,Byte*,const Byte*);
ViewFn nextViewEnd=nullptr;
void __fastcall ViewEndHook(void* manager,Byte* native,const Byte* view) {
    if(InterlockedCompareExchange(&depthIs,0,0)==1)
        __try { TakeDepth(native ? At<ID3D11DeviceContext*>(native,8) : nullptr,view); } __except(Fault(GetExceptionInformation(),"view end")) { NoDepth("fault"); }
    nextViewEnd(manager,native,view);
}

// ---- The physics steps' time (game thread) ----
using StepFn=void(__fastcall*)(void*,void*,void*,float);
StepFn nextStep[2]{};
double stepMs=0,lastStepMs=0;                    // this tick's, the last whole tick's
void Stepping(bool on) noexcept;
template<int S> void __fastcall StepHook(void* world,void* queue,void* pool,float dt) {
    const double t=Ms();
    Stepping(true);
    nextStep[S](world,queue,pool,dt);
    Stepping(false);
    stepMs+=Ms()-t;
}

// ---- What a hit building is asked ----
using MessageFn=std::uint64_t(__fastcall*)(Byte*,std::uint32_t,Byte*,void*);
using HitFn=std::uint64_t(__fastcall*)(Byte*,Byte*,void*,void*);
MessageFn nextMessage=nullptr;
HitFn nextDamage=nullptr,nextRoot=nullptr;
struct Asked { LONG message,damage,root,found; } asked[kBuildings];
// Our bodies and the buildings they stand for: what the runtime looks a hit up in where it comes in (slot 9).
struct Claim { std::uint32_t body;const Byte* object; } claims[4]{};
void Claimed(int at,const Body& b,const Byte* object) noexcept { claims[at]=Claim{b.id,object}; }
// Whether a contact of the hit names one of them and it is this building's. The contacts: +0x78, how many +0x88, 0x30 bytes each,
// the body that was met at +0x20.
bool FoundBy(const Byte* object,const Byte* gdi) noexcept {
    __try {
        const auto* const list=At<const Byte*>(gdi,0x78);const auto n=At<std::uint64_t>(gdi,0x88);
        for(std::uint64_t i=0;list && i<n && i<64;++i)for(const Claim& c:claims)
            if(c.object==object && At<std::uint32_t>(list,static_cast<std::size_t>(i)*0x30+0x20)==c.body)return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
volatile LONG hitRows=0;
int BuildingOf(const Byte* object) noexcept { for(int k=0;k<kBuildings;++k)if(buildings[k].object==object)return k;return -1; }
void RowHit(const char* slot,int k,const Byte* gdi) noexcept {
    if(InterlockedDecrement(&hitRows)<0)return;
    __try {
        const auto* const f=reinterpret_cast<const float*>(gdi);
        Row("VXPROBE hit slot=%s building=%d thread=%lu damage=%.3f radius=%.2f flags=%x at=%.2f,%.2f,%.2f contacts=%lld body=%x",slot,k,GetCurrentThreadId(),
            f[0x50/4],f[0x58/4],At<std::uint16_t>(gdi,0x60),f[0x30/4],f[0x34/4],f[0x38/4],At<long long>(gdi,0x88),At<long long>(gdi,0x88)>0 ? At<std::uint32_t>(At<const Byte*>(gdi,0x78),0x20) : kNone);
    } __except(EXCEPTION_EXECUTE_HANDLER) { Row("VXPROBE hit slot=%s building=%d (its damage could not be read)",slot,k); }
}
std::uint64_t __fastcall MessageHook(Byte* object,std::uint32_t what,Byte* data,void* d) {
    const int k=what==0x10000000u ? BuildingOf(object) : -1;
    if(k>=0){InterlockedIncrement(&asked[k].message);if(FoundBy(object,data))InterlockedIncrement(&asked[k].found);RowHit("9",k,data);}
    return nextMessage(object,what,data,d);
}
std::uint64_t __fastcall DamageHook(Byte* object,Byte* gdi,void* c,void* d) {
    const int k=BuildingOf(object);
    if(k>=0){InterlockedIncrement(&asked[k].damage);RowHit("13",k,gdi);}
    return nextDamage(object,gdi,c,d);
}
std::uint64_t __fastcall RootHook(Byte* object,Byte* gdi,void* c,void* d) {
    const int k=BuildingOf(object);
    if(k>=0)InterlockedIncrement(&asked[k].root);
    return nextRoot(object,gdi,c,d);
}

// ---- The present hook: the immediate context, on the render thread ----
struct Vertices {                                // one geometry of a watched building's models
    const Byte* geometry;ID3D11Buffer* source;ID3D11Buffer* staging;ID3D11Buffer* ours[2];
    int building,format,offset;std::uint32_t count,stride,bytes;
    std::vector<Byte> data;
};
std::vector<Vertices> vertices;                  // filled on the game thread, then the render thread's until readDone
volatile LONG readAsked=0,readDone=0,timeAsked=0,timeDone=0;
LONG readAt=0,readFrames=0;
// The longest frames while `framing`, with what the threads were at in them: a thread of the probe's own asks the kernel (Watcher).
// By the clock, so whatever they waited for is in it: `step` the physics, `drawn` our part of the drawing, `present` the game's own present.
struct LongFrame { double ms=0;FrameWas was;Robbed robbed;double tick=0,commit=0,step=0,stepped=0,drawn=0,present=0;int moving=0,segment=0,late=-1;bool taking=false; };      // late: of `lates`; stepped: `step` by the clock
// The processor time of some threads, by their own counters (all of it under frameLog.lock but the rate).
std::atomic<double> cyclesMs{0};                 // a millisecond's: 0 till the watcher has measured it
struct CpuOf {
    static constexpr int kMost=40;
    HANDLE thread[kMost]{};DWORD id[kMost]{};ULONG64 was[kMost]{};int n=0;
    bool fresh=true,own=false;                   // fresh: one came to it since, so what it had is not told. own: the handles are to be closed
    void Add(HANDLE h,DWORD i) noexcept { if(!h || n>=kMost){fresh=true;return;}thread[n]=h;id[n]=i;QueryThreadCycleTime(h,&was[n]);++n;fresh=true; }
    bool Has(DWORD i) const noexcept { return std::find(id,id+n,i)!=id+n; }
    double Since() noexcept {                    // since the last call, under 0: not told
        const double rate=cyclesMs.load(std::memory_order_relaxed);
        double sum=0;bool told=!fresh && rate>0;
        for(int i=0;i<n;++i) {
            ULONG64 now=0;
            if(!QueryThreadCycleTime(thread[i],&now)){told=false;continue;}
            sum+=static_cast<double>(now-was[i]);was[i]=now;
        }
        fresh=false;
        return told ? sum/rate : -1;
    }
    void Clear() noexcept { if(own)for(int i=0;i<n;++i)CloseHandle(thread[i]);n=0;fresh=true; }
};
// The threads that make a physics step: the game's own and the engine's pool ([0x20B30A0]+8: +0x18 its workers, +0x20 how many; a worker's
// +0x38 its thread, +8 the handle: 0x1310060, 0x9E54B0). Opened anew each time: a step's, on the game thread.
bool StepThreads(CpuOf* c) noexcept {
    __try {
        const auto* const holder=At<const Byte*>(image+0x20B30A0);
        const auto* const pool=holder ? At<const Byte*>(holder,8) : nullptr;
        if(!pool || At<const Byte*>(pool)!=image+0x1AFED80)return false;
        const int many=At<int>(pool,0x20);
        if(many<0 || many>=CpuOf::kMost)return false;
        const auto* const list=At<const Byte*>(pool,0x18);
        for(int i=0;i<many;++i)c->Add(At<HANDLE>(At<const Byte*>(At<const Byte*>(list,static_cast<std::size_t>(i)*8),0x38),8),0);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
struct FrameLog {
    static constexpr int kKept=64;
    SRWLOCK lock=SRWLOCK_INIT;
    bool on=false;
    double since=0,from=0;crew::threadwatch::Look last;      // the last look, and when; from: the frame's beginning
    LongFrame now,longest[kKept];
    int segment=0;bool keep=true;                    // keep: of a stretch whose long frames are asked after
    bool busy=false;double takenTill=0;              // something of ours moves or was changed, as of the last tick; a building's first bodies were made until then
    double stepFrom=0;                               // a step that goes on, 0: none; one over several frames is shared out among them
    CpuOf ours,steps;bool stepsTold=false,stepBeside=false;     // our workers'; the step's own threads', and whether one of ours was at work in it
    Sample own;                                      // of every frame, what was measured to be ours
    double tookFrom=0;                               // the look the processors were last counted at
    void Took(double at,const crew::threadwatch::Look& l,double idled,double mine,int cores,bool starved) noexcept {      // before Until
        const double begins=(std::max)(tookFrom,from);
        if(tookFrom>0 && from>0)now.robbed.See(last,l,idled,mine,at-tookFrom,at-begins,stepFrom>0 ? at-(std::max)(begins,stepFrom) : 0,cores,starved);
        tookFrom=at;
    }
    // The time up to `at` is the worse for us of what was seen at its two ends.
    void Until(double at,const crew::threadwatch::Look& l) noexcept {
        FrameWas a;a.See(last,1);
        const double ran=ours.Since();
        now.was.See(a.run+a.held+a.unseen>0 ? last : l,at-since,ran<0 ? 1e300 : ran);
        since=at;last=l;
        stepBeside=stepBeside || l.at;
    }
    void Stepped(double at) noexcept {               // the step's part of the frame, up to `at`
        const double cpu=stepsTold ? steps.Since() : -1;
        now.stepped+=at-stepFrom;now.step+=StepCost(at-stepFrom,cpu,stepBeside || last.at);
        stepFrom=at;stepBeside=last.at;
    }
    void Over(double at,double ms,double draws,double drawn_) noexcept {     // the frame's end: the render thread's. draws: what ours took of it, of the processor, by the clock
        AcquireSRWLockExclusive(&lock);
        if(on) {
            Until(at,last);
            if(stepFrom>0)Stepped(at);
            now.drawn=drawn_;
            now.ms=ms;now.segment=segment;now.taking=at-ms<takenTill;now.was.busy=now.was.busy || busy;
            now.was.own+=draws;
            try { own.Add(now.was.own); } catch(...) {}
            LongFrame* const least=std::min_element(longest,longest+kKept,[](const LongFrame& a,const LongFrame& b){return a.ms<b.ms;});
            if(keep && ms>least->ms)*least=now;
            now=LongFrame{};from=at;
        }
        ReleaseSRWLockExclusive(&lock);
    }
    void Step(double at,bool begins) noexcept {
        AcquireSRWLockExclusive(&lock);
        if(on && !begins && stepFrom>0)Stepped(at);
        stepFrom=on && begins ? at : 0;
        if(stepFrom>0) {
            steps.Clear();
            static const HANDLE stepper=OpenThread(THREAD_QUERY_INFORMATION,FALSE,GetCurrentThreadId());     // the game thread's by its number: the frame's end asks from another
            steps.Add(stepper,0);
            stepsTold=StepThreads(&steps);steps.Since();stepBeside=last.at;
        }
        ReleaseSRWLockExclusive(&lock);
    }
    void Presented(double ms) noexcept { AcquireSRWLockExclusive(&lock);now.present+=ms;ReleaseSRWLockExclusive(&lock); }
} frameLog;
// What one of the two stood at a lock for: both stacks as they were, copied by the watcher and read when the rows are written. It may hold
// any lock while it is suspended, so nothing is asked, named or allocated meanwhile.
struct Stack { std::uintptr_t rip=0;std::uintptr_t word[640]{};int words=0; };
struct Stuck { bool game=false;double at=0;DWORD thread=0,owner=0;std::uintptr_t lock=0,ownerStart=0;crew::threadwatch::Seen ownerIs;bool ours=false;Stack stack,ownerStack; };
constexpr int kMostStuck=6;
Stuck stuck[kMostStuck];
volatile LONG stuckCount=0;
bool CopyStack(DWORD id,Stack* s,CONTEXT* c) noexcept {
    const HANDLE t=OpenThread(THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_QUERY_INFORMATION,FALSE,id);
    if(!t)return false;
    bool got=false;
    *c={};c->ContextFlags=CONTEXT_CONTROL|CONTEXT_INTEGER;
    if(SuspendThread(t)!=static_cast<DWORD>(-1)) {
        got=GetThreadContext(t,c)!=FALSE;
        MEMORY_BASIC_INFORMATION region{};
        if(got && VirtualQuery(reinterpret_cast<const void*>(c->Rsp),&region,sizeof(region)) && region.State==MEM_COMMIT) {
            const std::uintptr_t end=reinterpret_cast<std::uintptr_t>(region.BaseAddress)+region.RegionSize;
            s->words=static_cast<int>(std::min<std::size_t>((end-c->Rsp)/8,std::size(s->word)));
            std::memcpy(s->word,reinterpret_cast<const void*>(c->Rsp),static_cast<std::size_t>(s->words)*8);
        }
        ResumeThread(t);
    }
    CloseHandle(t);
    s->rip=c->Rip;
    return got;
}
// The critical section it waits for, by its owner: a thread of this process, not the one that waits. An SRW lock has none to name.
bool OwnerOfLock(std::uintptr_t at,DWORD waits,Stuck* s) noexcept {
    CRITICAL_SECTION cs{};
    SIZE_T n=0;
    if(at<0x10000 || (at&7) || !ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(at),&cs,sizeof(cs),&n) || n!=sizeof(cs))return false;
    const auto id=reinterpret_cast<std::uintptr_t>(cs.OwningThread);
    if(!id || (id&3) || id>0xFFFFFF || id==waits || cs.RecursionCount<1 || cs.RecursionCount>1000 || cs.LockCount==-1 || (cs.LockCount&1))return false;
    const HANDLE t=OpenThread(THREAD_QUERY_INFORMATION,FALSE,static_cast<DWORD>(id));
    if(!t)return false;
    const bool mine=GetProcessIdOfThread(t)==GetCurrentProcessId();
    if(mine) {
        s->lock=at;s->owner=static_cast<DWORD>(id);s->ownerIs=crew::threadwatch::Ask(t);
        using QueryFn=LONG(NTAPI*)(HANDLE,int,void*,ULONG,ULONG*);
        static const auto query=reinterpret_cast<QueryFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQueryInformationThread")));
        if(query)query(t,9,&s->ownerStart,sizeof(s->ownerStart),nullptr);        // ThreadQuerySetWin32StartAddress
    }
    CloseHandle(t);
    return mine;
}
void SeeStuck(bool game,DWORD thread,double at,const unsigned long* ours,int many) noexcept {
    const LONG n=stuckCount;
    if(n>=kMostStuck || !thread)return;
    Stuck& s=stuck[n];
    s=Stuck{};s.game=game;s.at=at;s.thread=thread;
    CONTEXT c;
    if(!CopyStack(thread,&s.stack,&c))return;
    for(const DWORD64 r:{c.Rbx,c.Rsi,c.Rdi,c.Rbp,c.R12,c.R13,c.R14,c.R15,c.Rcx,c.Rdx})if(!s.owner)OwnerOfLock(r,thread,&s);
    for(int i=0;i<s.stack.words && i<96 && !s.owner;++i)OwnerOfLock(s.stack.word[i],thread,&s);
    if(s.owner)CopyStack(s.owner,&s.ownerStack,&c);
    for(int i=0;i<many;++i)s.ours=s.ours || ours[i]==s.owner;
    InterlockedExchange(&stuckCount,n+1);
}
// A frame that goes on for too long, while it does: where the two threads are, once; and who has the processors, again and again until it is
// over, by a thread of its own (Asker): an answer takes milliseconds, and the watcher's looks are what the frame is measured by.
struct Late { double age=0;Taken taken;int asked=0,starvedAt=0;Stack game,render;long priority[2]{}; };       // taken: the first answer; starvedAt: in how many of them one of the game's was ready and had none
constexpr int kMostLate=192;
constexpr double kLateAt=6;                      // ms; the median is 3, and it is looked at every 4
std::vector<Late> lates;std::vector<Byte> answer;    // the watcher's, and the asker's; read when both are over
int latesUsed=0;
int processors=0;
int SeeLate(DWORD game,DWORD render,long gameIs,long renderIs) noexcept {        // its place in `lates`; -1: no more of them
    if(latesUsed>=static_cast<int>(lates.size()))return -1;
    Late& l=lates[static_cast<std::size_t>(latesUsed)];
    l=Late{};
    CONTEXT c;
    CopyStack(render,&l.render,&c);CopyStack(game,&l.game,&c);
    l.priority[0]=gameIs;l.priority[1]=renderIs;
    return latesUsed++;
}
ULONG Processes() noexcept {                     // into `answer`; its size, 0: none
    using QueryFn=LONG(NTAPI*)(int,void*,ULONG,ULONG*);
    static const auto query=reinterpret_cast<QueryFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"NtQuerySystemInformation")));
    ULONG got=0;
    return query && query(5,answer.data(),static_cast<ULONG>(answer.size()),&got)>=0 ? got : 0;       // SystemProcessInformation: every thread's state
}
// Of which frame it is asked, and what the last answer said of it: the watcher writes the first two, the asker the rest.
struct Asking { SRWLOCK lock=SRWLOCK_INIT;double frame=0;int late=-1;double told=0;bool starved=false; } asking;
volatile LONG asks=0;DWORD watcherIs=0;
DWORD WINAPI Asker(void*) noexcept {
    double was=0;
    while(InterlockedCompareExchange(&asks,0,0)) {
        AcquireSRWLockShared(&asking.lock);
        const double frame=asking.frame;const int late=asking.late;
        ReleaseSRWLockShared(&asking.lock);
        if(frame<=0 || late<0){Sleep(1);continue;}
        const double at=Ms();
        const ULONG got=Processes();
        Taken t;
        try { if(got)t=WhoRuns(answer.data(),got,GetCurrentProcessId(),{GetCurrentThreadId(),watcherIs}); } catch(...) {}
        if(got) {
            Late& l=lates[static_cast<std::size_t>(late)];
            if(!l.asked++){l.taken=t;l.age=at-frame;}
            l.starvedAt+=t.starved>0;
            AcquireSRWLockExclusive(&asking.lock);
            asking.told=frame;asking.starved=t.starved>0;
            ReleaseSRWLockExclusive(&asking.lock);
        }
        if(was==frame || !got)Sleep(4);             // the second answer at once after the first, then with a pause
        was=frame;
    }
    return 0;
}
void Place(std::uintptr_t at,char* out,std::size_t size) noexcept {
    HMODULE m=nullptr;
    char name[MAX_PATH]="";
    if(at && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(at),&m) && GetModuleFileNameA(m,name,sizeof(name))) {
        const char* const slash=std::strrchr(name,'\\');
        std::snprintf(out,size,"%.24s+%llX",slash ? slash+1 : name,static_cast<unsigned long long>(at-reinterpret_cast<std::uintptr_t>(m)));
    } else std::snprintf(out,size,"%llX",static_cast<unsigned long long>(at));
}
// The return addresses on a copied stack: into a module's code, and after a call.
void Calls(const Stack& s,char* out,std::size_t size) noexcept {
    std::size_t used=0;
    out[0]=0;
    int found=0;
    const auto put=[&](std::uintptr_t at) {
        char one[64];
        Place(at,one,sizeof(one));
        const int n=std::snprintf(out+used,size-used,"%s%s",found++ ? "," : "",one);
        used=n<0 ? size-1 : std::min(size-1,used+static_cast<std::size_t>(n));
    };
    put(s.rip);
    for(int i=0;i<s.words && found<11 && used+48<size;++i) {
        const std::uintptr_t at=s.word[i];
        MEMORY_BASIC_INFORMATION r{};
        if(at<0x10000 || !VirtualQuery(reinterpret_cast<const void*>(at),&r,sizeof(r)) || r.Type!=MEM_IMAGE || r.State!=MEM_COMMIT || !(r.Protect&(PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)))continue;
        if(at-reinterpret_cast<std::uintptr_t>(r.BaseAddress)<7)continue;
        const Byte* const p=reinterpret_cast<const Byte*>(at);
        if(p[-5]==0xE8 || (p[-6]==0xFF && (p[-5]==0x15 || (p[-5]&0xF8)==0x90)) || (p[-2]==0xFF && (p[-1]&0xF8)==0xD0) || (p[-3]==0xFF && (p[-2]&0xF8)==0x50))put(at);
    }
}
void Stepping(bool on) noexcept { frameLog.Step(Ms(),on); }
volatile LONG gameThread=0,renderThread=0,looking_=0;
HANDLE watcher=nullptr,asker=nullptr;
DWORD WINAPI Watcher(void*) noexcept {
    using namespace crew::threadwatch;
    const auto open=[](DWORD id) { return id ? OpenThread(THREAD_QUERY_INFORMATION,FALSE,id) : nullptr; };
    HANDLE timer_=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
    constexpr int kMostOurs=8;
    HANDLE game=nullptr,render=nullptr;
    CpuOf work;work.own=true;                    // for as long as the watch lasts: one that has gone idle since the last look worked in between
    if(cyclesMs.load()<=0)cyclesMs.store(crew::threadcpu::Rate()*1000);
    double lockedSince[2]{};bool told[2]{};
    // How much every processor idled so far, and the game had of them, in cycles of the clock Ms' own ticks are told against here.
    std::uint64_t idle[256]{},wasIdle=0,wasMine=0,wasClock=0;
    const auto idled=[&]() noexcept { ULONG n=sizeof idle;std::uint64_t all=0;if(QueryIdleProcessorCycleTime(&n,idle))for(ULONG i=0;i<n/8;++i)all+=idle[i];return all; };
    double lateOf=0;int late=-1;                      // the frame that was seen to be late, and its place
    while(InterlockedCompareExchange(&looking_,0,0)) {
        LARGE_INTEGER due;due.QuadPart=-40000;       // 4 ms
        if(!timer_ || !SetWaitableTimer(timer_,&due,0,nullptr,nullptr,FALSE) || WaitForSingleObject(timer_,100)!=WAIT_OBJECT_0)Sleep(1);
        if(!game)game=open(static_cast<DWORD>(gameThread));
        if(!render)render=open(static_cast<DWORD>(renderThread));
        unsigned long id[kMostOurs]{};
        crew::threadwatch::Look l;
        const int many=api.voxelWorking ? api.voxelWorking(id,kMostOurs) : 0;
        l.at=!api.voxelWorking || many>0;
        l.worker=api.voxelWorking ? crew::threadwatch::Is::kWait : crew::threadwatch::Is::kUnknown;
        for(int i=0;i<many;++i) {
            if(!work.Has(id[i])) {
                const HANDLE h=open(id[i]);
                work.Add(h,id[i]);
                AcquireSRWLockExclusive(&frameLog.lock);
                frameLog.ours.Add(h,id[i]);
                ReleaseSRWLockExclusive(&frameLog.lock);
            }
            const auto k=std::find(work.id,work.id+work.n,id[i])-work.id;
            l.worker=Together(l.worker,k<work.n ? Ask(work.thread[k]).is : crew::threadwatch::Is::kUnknown);
        }
        const Seen g=Ask(game),r=Ask(render);
        l.game=g.is;l.why=g.why;l.render=r.is;l.renderWhy=r.why;
        const double at=Ms();
        for(int k=0;k<2;++k) {                       // at a lock for 8 ms: once, whose it is
            if((k ? r : g).is!=crew::threadwatch::Is::kLock){lockedSince[k]=0;told[k]=false;continue;}
            if(lockedSince[k]==0)lockedSince[k]=at;
            if(told[k] || at-lockedSince[k]<6 || !frameLog.on)continue;
            told[k]=true;
            SeeStuck(k==0,static_cast<DWORD>(k ? renderThread : gameThread),at,id,many);
        }
        const std::uint64_t idleNow=idled(),clock=__rdtsc();
        ULONG64 mineNow=0;QueryProcessCycleTime(GetCurrentProcess(),&mineNow);
        AcquireSRWLockShared(&asking.lock);
        const double starvedIn=asking.starved ? asking.told : 0;
        ReleaseSRWLockShared(&asking.lock);
        AcquireSRWLockExclusive(&frameLog.lock);
        const double took=at-frameLog.tookFrom,perMs=wasClock && took>0 ? static_cast<double>(clock-wasClock)/took : 0;
        if(frameLog.on)frameLog.Took(at,l,perMs>0 ? static_cast<double>(idleNow-wasIdle)/perMs : -1,perMs>0 ? static_cast<double>(mineNow-wasMine)/perMs : -1,processors,starvedIn>0 && starvedIn==frameLog.from);
        if(frameLog.on && at>frameLog.since)frameLog.Until(at,l);
        const double began=frameLog.from;
        const bool wanted=frameLog.on && frameLog.keep && began>0 && at-began>=kLateAt;
        ReleaseSRWLockExclusive(&frameLog.lock);
        wasIdle=idleNow;wasMine=mineNow;wasClock=clock;
        if(wanted && lateOf!=began) {
            lateOf=began;late=SeeLate(static_cast<DWORD>(gameThread),static_cast<DWORD>(renderThread),g.priority,r.priority);
            AcquireSRWLockExclusive(&frameLog.lock);
            if(frameLog.from==began)frameLog.now.late=late;       // it may have ended meanwhile: then it was not that long
            ReleaseSRWLockExclusive(&frameLog.lock);
        }
        AcquireSRWLockExclusive(&asking.lock);
        asking.frame=wanted ? began : 0;asking.late=late;
        ReleaseSRWLockExclusive(&asking.lock);
    }
    AcquireSRWLockExclusive(&frameLog.lock);
    frameLog.ours.Clear();
    ReleaseSRWLockExclusive(&frameLog.lock);
    work.Clear();
    for(const HANDLE h:{timer_,game,render})if(h)CloseHandle(h);
    return 0;
}
void WatchThreads(bool on) noexcept {
    if(on==(watcher!=nullptr))return;
    if(on) {
        InterlockedExchange(&looking_,1);
        watcher=CreateThread(nullptr,0,&Watcher,nullptr,0,nullptr);
        if(watcher)SetThreadPriority(watcher,THREAD_PRIORITY_TIME_CRITICAL);
        watcherIs=watcher ? GetThreadId(watcher) : 0;
        InterlockedExchange(&asks,1);
        asker=CreateThread(nullptr,0,&Asker,nullptr,0,nullptr);
        if(asker)SetThreadPriority(asker,THREAD_PRIORITY_TIME_CRITICAL);
        else Row("VXPROBE no thread to watch the frames with");
    } else {
        InterlockedExchange(&looking_,0);
        WaitForSingleObject(watcher,INFINITE);CloseHandle(watcher);watcher=nullptr;
        InterlockedExchange(&asks,0);
        if(asker){WaitForSingleObject(asker,INFINITE);CloseHandle(asker);asker=nullptr;}
        asking.frame=0;asking.late=-1;asking.told=0;asking.starved=false;
    }
}
volatile LONG framing=0;Sample frameMs;double lastPresent=0;   // the frames' lengths while `framing` (the render thread's; read once it is off)
using PresentFn=HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*,UINT,UINT);
PresentFn nextPresent=nullptr;

float FromHalf(std::uint16_t h) noexcept {
    const float sign=(h&0x8000) ? -1.0f : 1.0f;
    const int e=(h>>10)&31;const float m=static_cast<float>(h&1023)/1024.0f;
    return e ? sign*std::ldexp(1+m,e-15) : sign*std::ldexp(m,-14);
}
std::uint16_t ToHalf(float v) noexcept {
    std::uint32_t b;std::memcpy(&b,&v,4);
    const auto sign=static_cast<std::uint16_t>((b>>16)&0x8000);
    const int e=static_cast<int>((b>>23)&255)-112;
    if(e<=0)return sign;
    if(e>=31)return static_cast<std::uint16_t>(sign|0x7BFF);
    return static_cast<std::uint16_t>(sign|(e<<10)|((b>>13)&1023));
}
void MoveHeight(std::vector<Byte>& data,const Vertices& v,float scale,float add) noexcept {
    for(std::uint32_t i=0;i<v.count;++i) {
        Byte* const at=data.data()+std::size_t{i}*v.stride+static_cast<std::size_t>(v.offset);
        if(v.format==7){const auto h=ToHalf(FromHalf(At<std::uint16_t>(at,2))*scale+add);Put(at,2,h);}
        else Put(at,4,At<float>(at,4)*scale+add);
    }
}
bool OwnBuffers(ID3D11Device* device,Vertices& v) {
    for(int k=0;k<2;++k) {
        std::vector<Byte> data=v.data;
        MoveHeight(data,v,k ? 1.0f : 1.5f,k ? 6.0f : 0.0f);
        D3D11_BUFFER_DESC d{};d.ByteWidth=v.bytes;d.Usage=D3D11_USAGE_DEFAULT;d.BindFlags=D3D11_BIND_VERTEX_BUFFER;
        const D3D11_SUBRESOURCE_DATA from{data.data(),0,0};
        if(FAILED(device->CreateBuffer(&d,&from,&v.ours[k])))return false;
    }
    return true;
}
void ReadStep(ID3D11Device* device,ID3D11DeviceContext* context) {
    if(!readAt) {
        for(Vertices& v:vertices) {
            D3D11_BUFFER_DESC d{};
            v.source->GetDesc(&d);
            v.bytes=d.ByteWidth;
            d.Usage=D3D11_USAGE_STAGING;d.BindFlags=0;d.MiscFlags=0;d.StructureByteStride=0;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if(SUCCEEDED(device->CreateBuffer(&d,nullptr,&v.staging)))context->CopyResource(v.staging,v.source);
        }
        readAt=presents;
        return;
    }
    bool all=true;
    for(Vertices& v:vertices) {
        if(!v.staging || !v.data.empty())continue;
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr=context->Map(v.staging,0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
        if(hr==DXGI_ERROR_WAS_STILL_DRAWING){all=false;continue;}
        if(FAILED(hr)){v.staging->Release();v.staging=nullptr;continue;}
        v.data.assign(static_cast<const Byte*>(m.pData),static_cast<const Byte*>(m.pData)+v.bytes);
        context->Unmap(v.staging,0);
        readFrames=std::max(readFrames,presents-readAt);
    }
    if(!all)return;
    for(Vertices& v:vertices)if(!v.data.empty() && v.offset>=0 && !OwnBuffers(device,v))Row("VXPROBE P3 own vertex buffer refused bytes=%u",v.bytes);
    InterlockedExchange(&readDone,1);
}
// A stand-in for the surface shader: four 64-byte vertices a quad, 1024 quads a chunk, the noise the break needs.
constexpr char kShader[]=
    "RWByteAddressBuffer o:register(u0);\n"
    "float N(float3 p){float a=0;for(int i=0;i<8;i++){a+=sin(dot(p,float3(12.9,78.2,37.7))+i)*.5;p=p*1.9+a;}return a;}\n"
    "[numthreads(64,1,1)]void main(uint3 t:SV_DispatchThreadID){for(uint k=0;k<4;k++){float3 p=float3(t.x&31,t.x>>5,k);"
    "float n=N(p);uint a=(t.x*4+k)*64;o.Store4(a,asuint(float4(p+n,1)));o.Store4(a+16,asuint(float4(N(p+.1),N(p+.2),N(p+.3),0)));"
    "o.Store4(a+32,asuint(float4(n,p)));o.Store4(a+48,asuint(float4(p,n)));}}\n";
struct Timer {
    ID3D11ComputeShader* shader=nullptr;ID3D11Buffer* buffer=nullptr;ID3D11UnorderedAccessView* view=nullptr;
    ID3D11Query* disjoint=nullptr;ID3D11Query* stamps[2]{};
    int size=0,runs=0;bool out=false;Sample ms[3];
} timer;
constexpr int kChunks[3]={1,8,32};
bool TimerMake(ID3D11Device* device) {
    const HMODULE dll=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto compile=dll ? reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(dll,"D3DCompile"))) : nullptr;
    if(!compile)return false;
    ID3DBlob* code=nullptr;ID3DBlob* errors=nullptr;
    HRESULT hr=compile(kShader,sizeof(kShader)-1,nullptr,nullptr,nullptr,"main","cs_5_0",0,0,&code,&errors);
    if(errors){Row("VXPROBE P3 shader: %.200s",static_cast<const char*>(errors->GetBufferPointer()));errors->Release();}
    if(FAILED(hr))return false;
    hr=device->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&timer.shader);
    code->Release();
    D3D11_BUFFER_DESC d{};d.ByteWidth=32*1024*4*64;d.BindFlags=D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_VERTEX_BUFFER;
    d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    if(FAILED(hr) || FAILED(device->CreateBuffer(&d,nullptr,&timer.buffer)))return false;
    D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=DXGI_FORMAT_R32_TYPELESS;u.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
    u.Buffer.NumElements=d.ByteWidth/4;u.Buffer.Flags=D3D11_BUFFER_UAV_FLAG_RAW;
    const D3D11_QUERY_DESC dis{D3D11_QUERY_TIMESTAMP_DISJOINT,0},stamp{D3D11_QUERY_TIMESTAMP,0};
    return SUCCEEDED(device->CreateUnorderedAccessView(timer.buffer,&u,&timer.view)) && SUCCEEDED(device->CreateQuery(&dis,&timer.disjoint)) &&
           SUCCEEDED(device->CreateQuery(&stamp,&timer.stamps[0])) && SUCCEEDED(device->CreateQuery(&stamp,&timer.stamps[1]));
}
void TimeStep(ID3D11Device* device,ID3D11DeviceContext* c) {
    if(!timer.shader && !TimerMake(device)){Row("VXPROBE P3 compute refused");InterlockedExchange(&timeDone,1);return;}
    if(timer.out) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};UINT64 a=0,b=0;
        if(c->GetData(timer.disjoint,&d,sizeof(d),D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return;
        if(c->GetData(timer.stamps[0],&a,8,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK || c->GetData(timer.stamps[1],&b,8,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)return;
        timer.out=false;
        if(!d.Disjoint && d.Frequency)timer.ms[timer.size].Add(static_cast<double>(b-a)*1000.0/static_cast<double>(d.Frequency));
        if(++timer.runs==60) {
            Sample& s=timer.ms[timer.size];
            Row("VXPROBE P3 compute chunks=%d p50=%.4f p95=%.4f runs=%zu",kChunks[timer.size],s.At(.5),s.At(.95),s.v.size());
            timer.runs=0;
            if(++timer.size==3){InterlockedExchange(&timeDone,1);return;}
        }
    }
    ID3D11ComputeShader* oldShader=nullptr;ID3D11UnorderedAccessView* oldView=nullptr;
    ID3D11ClassInstance* classes[256]{};UINT nClasses=256;
    c->CSGetShader(&oldShader,classes,&nClasses);c->CSGetUnorderedAccessViews(0,1,&oldView);
    c->Begin(timer.disjoint);c->End(timer.stamps[0]);
    const UINT keep=0xFFFFFFFFu;
    c->CSSetShader(timer.shader,nullptr,0);c->CSSetUnorderedAccessViews(0,1,&timer.view,&keep);
    c->Dispatch(static_cast<UINT>(16*kChunks[timer.size]),1,1);
    c->CSSetUnorderedAccessViews(0,1,&oldView,&keep);c->CSSetShader(oldShader,classes,nClasses);
    c->End(timer.stamps[1]);c->End(timer.disjoint);
    for(UINT i=0;i<nClasses;++i)if(classes[i])classes[i]->Release();
    if(oldShader)oldShader->Release();
    if(oldView)oldView->Release();
    timer.out=true;
}
void PresentWork(IDXGISwapChain* chain) {
    ID3D11Device* device=nullptr;ID3D11DeviceContext* context=nullptr;
    if(FAILED(chain->GetDevice(__uuidof(ID3D11Device),reinterpret_cast<void**>(&device))))return;
    device->GetImmediateContext(&context);
    if(readAsked && !readDone)ReadStep(device,context);
    else if(timeAsked && !timeDone)TimeStep(device,context);
    if(depthIs==2)ReadDepth(context);
    context->Release();device->Release();
}
void PresentGuard(IDXGISwapChain* chain) noexcept {
    __try { PresentWork(chain); }
    __except(Fault(GetExceptionInformation(),"present")) { InterlockedExchange(&readDone,1);InterlockedExchange(&timeDone,1);if(depthIs==2)NoDepth("fault"); }
}
HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain* chain,UINT sync,UINT flags) {
    InterlockedIncrement(&presents);
    const double now=Ms();
    InterlockedExchange(&renderThread,static_cast<LONG>(GetCurrentThreadId()));
    if(framing && lastPresent>0){try { frameMs.Add(now-lastPresent); } catch(...) {}frameLog.Over(now,now-lastPresent,api.voxelDrawMs ? api.voxelDrawMs() : 0.0,api.voxelDrawWallMs ? api.voxelDrawWallMs() : -1.0);}
    lastPresent=now;
    if((readAsked && !readDone) || (timeAsked && !timeDone) || depthIs==2)PresentGuard(chain);
    const double from=Ms();
    const HRESULT is=nextPresent(chain,sync,flags);
    if(framing)frameLog.Presented(Ms()-from);
    return is;
}

// ---- Hooking ----
bool Chain(unsigned rva,unsigned stock,void* hook,void** next) noexcept {
    __try {
        Byte* const site=image+rva;
        if(site[0]!=0xE8)return false;
        Byte* const now=site+5+At<std::int32_t>(site,1);
        const bool thunk=now!=image+stock && edf::Readable(now,12) && now[0]==0x48 && now[1]==0xB8 && now[10]==0xFF && now[11]==0xE0;
        if(now!=image+stock && !thunk)return false;
        *next=now;
        bool changed=false;
        if(edf::RedirectCall(site,now,hook,changed,edf::Claim::kLayered) || changed)return changed;
        *next=nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
template<class F> bool ChainSlot(std::size_t at,F hook,F* next) noexcept {
    return edf::ChainVtableSlot(reinterpret_cast<void**>(image+at),reinterpret_cast<void*>(hook),reinterpret_cast<void**>(next));
}
bool drawHooked=false,meshHooked=false,poseHooked=false,propertiesHooked=false,hitHooked=false,stepHooked=false,presentHooked=false,endHooked=false;
void InstallHooks() noexcept {
    drawHooked=Chain(kDrawCalls[0],kDraw,reinterpret_cast<void*>(&DrawHook<0>),reinterpret_cast<void**>(&nextDraw[0]));
    drawHooked=Chain(kDrawCalls[1],kDraw,reinterpret_cast<void*>(&DrawHook<1>),reinterpret_cast<void**>(&nextDraw[1])) && drawHooked;
    meshHooked=Chain(kMeshCall,kMesh,reinterpret_cast<void*>(&MeshHook),reinterpret_cast<void**>(&nextMesh));
    poseHooked=ChainSlot(kUnitSlot,&PoseHook,&nextPose);
    propertiesHooked=ChainSlot(kSetProperties,&PropertiesHook,&nextProperties);
    hitHooked=ChainSlot(kStructureTable+9*8,&MessageHook,&nextMessage) && ChainSlot(kStructureTable+13*8,&DamageHook,&nextDamage) &&
              ChainSlot(kStructureTable+16*8,&RootHook,&nextRoot);
    stepHooked=Chain(kStepCalls[0],kStep,reinterpret_cast<void*>(&StepHook<0>),reinterpret_cast<void**>(&nextStep[0])) &&
               Chain(kStepCalls[1],kStep,reinterpret_cast<void*>(&StepHook<1>),reinterpret_cast<void**>(&nextStep[1]));
    if(accepting)endHooked=Chain(kViewEndCall,kViewEnd,reinterpret_cast<void*>(&ViewEndHook),reinterpret_cast<void**>(&nextViewEnd));
    if(auto* const chain=At<void*>(image,kRenderer+kSwapChain))
        presentHooked=edf::ChainVtableSlot(At<void**>(chain)+8,reinterpret_cast<void*>(&PresentHook),reinterpret_cast<void**>(&nextPresent));
    Row("VXPROBE hooks draw=%d mesh=%d pose=%d umbra=%d hit=%d step=%d present=%d end=%d",drawHooked,meshHooked,poseHooked,propertiesHooked,hitHooked,
        stepHooked,presentHooked,endHooked);
}

// The game thread's.
void CollectItems() noexcept {
    InterlockedExchange(&watching,0);
    for(int k=0;k<kBuildings;++k) {
        Drawn& d=drawn[k];
        d.n=0;
        if(!buildings[k].object)continue;
        const Byte* const preload=At<const Byte*>(buildings[k].object,0x190);
        for(const std::size_t r:{std::size_t{0xC0},std::size_t{0x180},std::size_t{0x240}}) {
            const Byte* const items=At<const Byte*>(preload,r+0x78);
            const auto n=At<std::uint64_t>(preload,r+0x88);
            for(std::uint64_t i=0;items && i<n && i<64 && d.n<kItemsMost;++i)d.items[d.n++]=items+i*0x50;
        }
        Row("VXPROBE building=%d object=%p at=%.1f,%.1f,%.1f bodies=%d items=%ld",k,buildings[k].object,buildings[k].place[0],buildings[k].place[1],
            buildings[k].place[2],buildings[k].bodies,d.n);
    }
}
void ResetDraws() noexcept {
    for(Drawn& d:drawn)for(int p=0;p<kPasses;++p){InterlockedExchange(&d.units[p],0);InterlockedExchange(&d.coloured[p],0);}
    for(volatile LONG& c:copied)InterlockedExchange(&c,0);
    for(volatile LONG& c:replaced)InterlockedExchange(&c,0);
    for(volatile LONG& c:groupsSeen)InterlockedExchange(&c,0);
}

// ---- P2: the draws, and a unit of ours ----
constexpr float kSmallSize[3]={10,9,8};          // sample_0001 (tools/worldmap_buildings.py sample), what stands at kSmall
int phase=0;unsigned since=0;                    // the running item's own (Tick hands each its own back)
void Next() noexcept { ++phase;since=0; }

bool P2(unsigned) noexcept {
    const Building& b=buildings[kSmall];
    if(!b.object || !drawHooked){Row("VXPROBE P2 nothing to draw: building=%d hook=%d",b.object!=nullptr,drawHooked);return true;}
    const float low[3]={b.place[0]+kCopyShift-kSmallSize[0]/2,b.place[1],b.place[2]-kSmallSize[2]/2};
    const float high[3]={low[0]+kSmallSize[0],low[1]+kSmallSize[1],low[2]+kSmallSize[2]};
    switch(phase) {
    case 0: {
        const float eye[3]={b.place[0]+kCopyShift/2,b.place[1]+9,b.place[2]-38},at[3]={b.place[0]+kCopyShift/2,b.place[1]+3,b.place[2]};
        if(!Look(eye,at))Row("VXPROBE P2 no camera");
        CollectItems();ResetDraws();InterlockedExchange(&copyFaults,0);InterlockedExchange(&watching,1);
        since=static_cast<unsigned>(presents);phase=1;return false;
    }
    case 1:
        if(!Photo("p2-off"))return false;
        {
            char threads[160]{};
            int at=0,n=0;
            for(const DWORD t:drawThreads)if(t){++n;if(at<140)at+=std::snprintf(threads+at,sizeof(threads)-static_cast<std::size_t>(at),"%s%lu",at ? "," : "",t);}
            const LONG frames=presents-static_cast<LONG>(since);
            Row("VXPROBE P2 threads=%d ids=%s immediate=%ld deferred=%ld other=%ld frames=%ld",n,threads,drawTypes[0],drawTypes[1],drawTypes[2],frames);
            for(int p=0;p<kPasses;++p)if(groupsSeen[p])
                Row("VXPROBE P2 pass=%d groups=%ld small=%ld tall=%ld behind=%ld coloured=%ld",p,groupsSeen[p],drawn[kSmall].units[p],drawn[kTall].units[p],
                    drawn[kBehind].units[p],drawn[kSmall].coloured[p]+drawn[kTall].coloured[p]+drawn[kBehind].coloured[p]);
            int models=0;for(void* m:drawn[kSmall].models)models+=m!=nullptr;
            Row("VXPROBE P2 mapped models=%d",models);
        }
        RowBox("P2","copy",low,high);
        {
            const float realLow[3]={low[0]-kCopyShift,low[1],low[2]},realHigh[3]={high[0]-kCopyShift,high[1],high[2]};
            RowBox("P2","real",realLow,realHigh);
        }
        ResetDraws();InterlockedExchange(&copyMode,1);Next();return false;
    case 2:
        if(!Photo("p2-copy"))return false;
        {
            LONG all=0;for(const LONG c:copied)all+=c;
            Row("VXPROBE P2 copies=%ld p0=%ld p1=%ld p2=%ld p3=%ld p4=%ld p5=%ld faults=%ld",all,copied[0],copied[1],copied[2],copied[3],copied[4],copied[5],copyFaults);
        }
        InterlockedExchange(&copyMode,0);
        return true;
    default:return true;
    }
}
void EndDraws() noexcept {
    InterlockedExchange(&copyMode,0);
    for(Drawn& d:drawn)InterlockedExchange(&d.hidden,0);
    InterlockedExchange(&cullOff,0);
}

// ---- P3: vertices read back, compute timed ----
// Every geometry of the watched building's models: model +0x78 meshes (0x70 each, +0x88), their draws at +0x38 / +0x48 and
// +0x58 / +0x68 (a list of {record, technique}*), record +0x58 the geometry: +0x20 the vertex buffer {ID3D11Buffer*, bytes +0x18,
// count +0x20, stride +0x24}, +0x128 / +0x138 its layout (0x28 each: name +8, channel +0x10, format +0x14, offset +0x18).
struct RefWalk { const Byte* mesh;Byte* record;Byte* geometry; };
int WalkRefs(int building,RefWalk* out,int most) noexcept {
    int n=0;
    for(void* m:drawn[building].models) {
        if(!m)break;
        const Byte* const model=static_cast<const Byte*>(m);
        const Byte* const meshes=At<const Byte*>(model,0x78);
        for(std::uint64_t i=0,c=std::min<std::uint64_t>(At<std::uint64_t>(model,0x88),64);i<c;++i) {
            const Byte* const mesh=meshes+i*0x70;
            for(const std::size_t list:{std::size_t{0x38},std::size_t{0x58}})
                for(std::uint64_t r=0,rc=std::min<std::uint64_t>(At<std::uint64_t>(mesh,list+0x10),64);r<rc && n<most;++r) {
                    Byte* const record=At<Byte*>(At<Byte**>(mesh,list)[r]);
                    out[n++]=RefWalk{mesh,record,At<Byte*>(record,0x58)};
                }
        }
    }
    return n;
}
void AskVertices() {
    RefWalk refs[256];
    for(const int k:{static_cast<int>(kSmall),static_cast<int>(kTall)}) {
        const int n=WalkRefs(k,refs,256);
        for(int i=0;i<n;++i) {
            const Byte* const g=refs[i].geometry;
            if(!g || std::any_of(vertices.begin(),vertices.end(),[&](const Vertices& v){return v.geometry==g;}))continue;
            const Byte* const vb=At<const Byte*>(g,0x20);
            Vertices v{g,At<ID3D11Buffer*>(vb),nullptr,{nullptr,nullptr},k,0,-1,At<std::uint32_t>(vb,0x20),At<std::uint32_t>(vb,0x24),0,{}};
            if(!v.source || !v.count || !v.stride)continue;
            std::string layout;
            const Byte* const elements=At<const Byte*>(g,0x128);
            for(std::uint64_t e=0,c=std::min<std::uint64_t>(At<std::uint64_t>(g,0x138),16);e<c;++e) {
                const Byte* const x=elements+e*0x28;
                const char* const name=At<const char*>(x,8);
                const int format=At<int>(x,0x14),offset=At<int>(x,0x18);
                char one[64];
                std::snprintf(one,sizeof(one),"%s%.16s%d:%d@%d",e ? "," : "",edf::Readable(name,1) ? name : "?",At<int>(x,0x10),format,offset);
                layout+=one;
                if(edf::Readable(name,9) && !_stricmp(name,"position") && (format==1 || format==4 || format==7)){v.format=format;v.offset=offset;}
            }
            Row("VXPROBE P3 geometry=%zu building=%d count=%u stride=%u layout=%s",vertices.size(),k,v.count,v.stride,layout.c_str());
            v.source->AddRef();
            vertices.push_back(std::move(v));
        }
    }
}
void KeepVertices() {
    for(std::size_t i=0;i<vertices.size();++i) {
        const Vertices& v=vertices[i];
        wchar_t path[MAX_PATH];
        swprintf_s(path,L"%ls\\vb%zu.bin",folder,i);
        std::ofstream f(path,std::ios::binary);
        const std::size_t used=std::min<std::size_t>(v.data.size(),std::size_t{v.count}*v.stride);
        f.write(reinterpret_cast<const char*>(v.data.data()),static_cast<std::streamsize>(used));
        Row("VXPROBE P3 read geometry=%zu bytes=%u used=%zu written=%d own=%d",i,v.bytes,used,f.good() ? 1 : 0,v.ours[0] && v.ours[1]);
    }
}
bool P3(unsigned) {
    if(phase==0) {
        if(!presentHooked){Row("VXPROBE P3 no present hook");return true;}
        if(!since) {                             // a view with both buildings in it, until the draws have named their models
            const float eye[3]={start[0]-30,start[1]+10,start[2]},at[3]={start[0]-25,start[1]+6,start[2]+90};
            Look(eye,at);
            CollectItems();InterlockedExchange(&watching,1);
        }
        if(++since<240 && (since<30 || !drawn[kSmall].models[0] || !drawn[kTall].models[0]))return false;
        AskVertices();
        if(vertices.empty())Row("VXPROBE P3 no geometry found (no draw of the building was seen)");
        else InterlockedExchange(&readAsked,1);
        Next();return false;
    }
    if(!vertices.empty() && !readDone)return false;
    if(!vertices.empty()){Row("VXPROBE P3 readback frames=%ld geometries=%zu",readFrames,vertices.size());KeepVertices();}
    return true;
}
bool P3c(unsigned) noexcept {                    // the shader's time, on the render thread
    if(!presentHooked)return true;
    InterlockedExchange(&timeAsked,1);
    return timeDone!=0;
}

// Copies of a building's meshes whose geometry names our buffers (never freed: a render worker may still hold one).
Byte* CopyOf(const void* from,std::size_t size) noexcept {
    auto* const p=static_cast<Byte*>(_aligned_malloc(size,16));
    if(p)std::memcpy(p,from,size);
    return p;
}
Byte* geometryCopies[256][2];                    // by index into `vertices`
void MakeOwn() {
    for(std::size_t i=0;i<vertices.size() && i<256;++i)for(int k=0;k<2;++k) {
        if(!vertices[i].ours[k])continue;
        Byte* const g=CopyOf(vertices[i].geometry,0x140);
        Byte* const vb=CopyOf(At<const Byte*>(vertices[i].geometry,0x20),0x40);
        Put(vb,0,vertices[i].ours[k]);Put(g,0x20,vb);
        geometryCopies[i][k]=g;
    }
}
Byte* OwnGeometryOf(const Byte* g,int k) noexcept {
    for(std::size_t i=0;i<vertices.size() && i<256;++i)if(vertices[i].geometry==g)return geometryCopies[i][k];
    return nullptr;
}
int MakeOwnMeshes(int building) noexcept {
    int refused=0;
    for(void* m:drawn[building].models) {
        if(!m)break;
        const Byte* const meshes=At<const Byte*>(m,0x78);
        for(std::uint64_t i=0,c=std::min<std::uint64_t>(At<std::uint64_t>(m,0x88),64);i<c && owns<96;++i) {
            const Byte* const mesh=meshes+i*0x70;
            OwnGeometry o{mesh,{nullptr,nullptr}};
            for(int k=0;k<2;++k) {
                Byte* const copy=CopyOf(mesh,0x70);
                for(const std::size_t list:{std::size_t{0x38},std::size_t{0x58}}) {
                    const auto rc=std::min<std::uint64_t>(At<std::uint64_t>(mesh,list+0x10),64);
                    auto** const refs=static_cast<Byte**>(_aligned_malloc(8*rc+8,16));
                    for(std::uint64_t r=0;r<rc;++r) {
                        refs[r]=CopyOf(At<Byte**>(mesh,list)[r],0x10);
                        Byte* const record=CopyOf(At<Byte*>(refs[r]),0x80);
                        Byte* const g=OwnGeometryOf(At<Byte*>(record,0x58),k);
                        if(g)Put(record,0x58,g);else ++refused;
                        Put(refs[r],0,record);
                    }
                    Put(copy,list,refs);
                }
                o.copies[k]=copy;
            }
            own[owns]=o;
            InterlockedIncrement(&owns);
        }
    }
    return refused;
}
// P2 with vertex buffers of ours (half as tall again), as the runtime's render will: the same scope, the mesh's buffer replaced.
bool P2b(unsigned) {
    const Building& b=buildings[kSmall];
    if(phase==0) {
        if(!b.object || !readDone || !meshHooked){Row("VXPROBE P2B nothing to draw with: read=%ld hook=%d",readDone,meshHooked);return true;}
        const float eye[3]={b.place[0]+kCopyShift/2,b.place[1]+9,b.place[2]-38},at[3]={b.place[0]+kCopyShift/2,b.place[1]+3,b.place[2]};
        Look(eye,at);
        MakeOwn();
        const int refused=MakeOwnMeshes(kSmall);
        Row("VXPROBE P2B meshes=%ld without=%d",owns,refused);
        InterlockedExchange(&copyFaults,0);InterlockedExchange(&watching,1);
        Next();return false;
    }
    if(phase==1) {                               // its own picture without, a second before the one with: the same light
        if(!Photo("p2b-off"))return false;
        const float low[3]={b.place[0]+kCopyShift-kSmallSize[0]/2,b.place[1]+kSmallSize[1]*1.08f,b.place[2]-kSmallSize[2]/2};
        const float high[3]={low[0]+kSmallSize[0],b.place[1]+kSmallSize[1]*1.4f,low[2]+kSmallSize[2]};
        RowBox("P2B","top",low,high);
        ResetDraws();InterlockedExchange(&copyMode,2);
        Next();return false;
    }
    if(!Photo("p2b-own"))return false;
    LONG all=0;for(const LONG c:copied)all+=c;
    Row("VXPROBE P2B copies=%ld p1=%ld faults=%ld replaced=%ld",all,copied[1],copyFaults,replaced[1]);
    return true;
}
void LookAtTall() noexcept {                     // P6's view and A1's
    const float* const at=buildings[kTall].place;
    const float eye[3]={at[0]+kTallEye[0],at[1]+kTallEye[1],at[2]+kTallEye[2]},to[3]={at[0]+kTallAt[0],at[1]+kTallAt[1],at[2]+kTallAt[2]};
    Look(eye,to);
}
// §13's first fallback: the model's own records pointed at geometry of ours (6 m up), then back.
struct Swap { Byte* record;Byte* geometry; } swaps[256];
int swapCount=0;
bool A1(unsigned) {
    constexpr float kTallSize[3]={24,18,22};
    const Building& b=buildings[kTall];
    if(phase==0) {
        if(!b.object || !readDone){Row("VXPROBE A1 nothing to swap: building=%d read=%ld",b.object!=nullptr,readDone);return true;}
        LookAtTall();
        Next();return false;
    }
    if(phase==1) {
        if(!Photo("a1-off"))return false;
        const float low[3]={b.place[0]-kTallSize[0]/2,b.place[1]+kTallSize[1]+1,b.place[2]-kTallSize[2]/2};
        const float high[3]={low[0]+kTallSize[0],low[1]+4,low[2]+kTallSize[2]};
        RowBox("A1","above",low,high);
        if(!geometryCopies[0][0])MakeOwn();
        RefWalk refs[256];
        const int n=WalkRefs(kTall,refs,256);
        int without=0;
        for(int i=0;i<n;++i) {
            Byte* const g=OwnGeometryOf(refs[i].geometry,1);
            if(!g){++without;continue;}
            if(std::any_of(swaps,swaps+swapCount,[&](const Swap& s){return s.record==refs[i].record;}))continue;
            swaps[swapCount++]=Swap{refs[i].record,refs[i].geometry};
            InterlockedExchangePointer(reinterpret_cast<void* volatile*>(refs[i].record+0x58),g);
        }
        Row("VXPROBE A1 swapped=%d without=%d",swapCount,without);
        Next();return false;
    }
    return Photo("a1-on");
}
void EndA1() noexcept {
    for(;swapCount;--swapCount)InterlockedExchangePointer(reinterpret_cast<void* volatile*>(swaps[swapCount-1].record+0x58),swaps[swapCount-1].geometry);
    EndDraws();
}

// ---- P1: a compound changed in place ----
Wall wall,driveWall,rangeWall;
Body catcher;void* catcherShape=nullptr;
Byte* vehicle=nullptr;
struct Rays { int all=0,open=0,same=0,wrong=0,edge=0,other=0;float worst=0; } rays[2];
Sample swapMs;
void* workerShapes[2]{};
volatile LONG workerDone=0;
struct Built { Sample ms[3];int made=0,refused=0;bool router=false; } built[2];   // whole, holed, 82 boxes; [0] the game thread, [1] a worker
void BuildShapes(Built& out,bool keep) {
    Box boxes[256];
    for(int k=0;k<3;++k) {
        int n=0;
        if(k<2)n=WallBoxes(wall,k==1,boxes,256);
        else for(;n<82;++n) {                    // the most a prototype's chunk took (plan §9)
            const auto x=static_cast<float>(n%9)*0.8f,y=static_cast<float>(n/9)*0.8f;
            boxes[n]=Box{{x,y,0},{x+0.5f,y+0.5f,0.5f}};
        }
        for(int i=0;i<40;++i) {
            const double t=Ms();
            void* const s=MakeShape(boxes,n);
            out.ms[k].Add(Ms()-t);
            if(!s){++out.refused;continue;}
            ++out.made;
            if(keep && k<2 && i==39)workerShapes[k]=s;else Release(s);
        }
    }
}
void WorkerBody() noexcept {
    alignas(16) Byte router[0x100]{};
    built[1].router=api.routerUp(router);
    if(!built[1].router)return;
    BuildShapes(built[1],true);
    api.routerDown(router);
}
DWORD WINAPI Worker(void*) {
    __try { WorkerBody(); } __except(Fault(GetExceptionInformation(),"worker")) {}
    InterlockedExchange(&workerDone,1);
    return 0;
}
void RowBuilt(const char* where,Built& b) {
    Row("VXPROBE P1 shapes thread=%s router=%d made=%d refused=%d whole_p50=%.4f whole_p95=%.4f hole_p50=%.4f hole_p95=%.4f b82_p50=%.4f b82_p95=%.4f",where,
        b.router,b.made,b.refused,b.ms[0].At(.5),b.ms[0].At(.95),b.ms[1].At(.5),b.ms[1].At(.95),b.ms[2].At(.5),b.ms[2].At(.95));
}
void CastAtWall(bool holed,int n) noexcept {
    Rays& r=rays[holed ? 1 : 0];
    for(int i=0;i<n;++i) {
        float a[3],b[3];
        WallSegment(wall,i,&Random,a,b);
        const auto [want,edge]=AskWall(wall,holed,a,b);
        ++r.all;
        if(edge){++r.edge;continue;}
        if(want<0)++r.open;
        const Hit got=Cast(a,b,kRayBuilding);
        if(got.distance>=0 && got.body!=wall.body.id){++r.other;continue;}
        const float apart=(want<0)!=(got.distance<0) ? 99.0f : want<0 ? 0.0f : std::fabs(want-got.distance);
        r.worst=std::max(r.worst,apart);
        if(apart<=0.05f)++r.same;
        else if(++r.wrong<=6)Row("VXPROBE P1 ray holed=%d from=%.3f,%.3f,%.3f to=%.3f,%.3f,%.3f grid=%.3f havok=%.3f",holed,a[0],a[1],a[2],b[0],b[1],b[2],want,
                                 got.distance);
    }
}
Byte* FindVehicle() noexcept {
    for(std::uint32_t i=0,n=BodyCount();i<n;++i) {
        const Byte* const b=BodyAt(i);
        if(!Live(b,i) || (At<std::uint32_t>(b,0x54)&1u))continue;
        auto* const o=static_cast<Byte*>(OwnerOf(At<std::uint32_t>(b,0x50)));
        if(o && api.isA && api.isA(o,kTdVehicle))return o;
    }
    return nullptr;
}
// Somebody sent at a wall: which of their bodies a standing wall stops, and how far the furthest vertex of those has got. Where
// their object says it is tells nothing: a tank's is metres behind its bonnet.
// A vehicle's `hull`, its biggest body, is what is driven and what a wall has to stop: the gun of the mission's tank, half a tonne on
// a hinge, reaches 2.2 m past it and may go where the game's own solver lets it (what it does at the stock's wall, `stock`, is the measure).
std::uint32_t carFilter=0;                       // of its hull, once one was seen
struct Pushed {
    std::uint32_t ids[64]{};float most[64]{};int n=0,hull=-1;
    float highest=-1e9f;                         // the lowest vertex, at its highest: over a wall is not through it
    float from[3]{},origin=-1e9f,edge=0;Astray lost;
    Press press;Extent now,body;bool seen=false;     // body: of the hull
    // Not every body of somebody's is on them: one left behind (or not brought along yet) would be their first or their last vertex.
    static bool Near(const Byte* b,const void* who) noexcept {
        const float* const p=PlaceOf(who);
        return std::fabs(At<float>(b,0x30)-p[0])<12 && std::fabs(At<float>(b,0x34)-p[1])<12 && std::fabs(At<float>(b,0x38)-p[2])<12;
    }
    void Take(const void* who,bool vehicle_=false) noexcept {
        *this=Pushed{};
        float size=0;
        std::memcpy(from,PlaceOf(who),12);
        edge=from[2];
        int led=0,apart=0;
        for(std::uint32_t i=0,m=BodyCount();i<m && n<64;++i) {
            const Byte* const b=BodyAt(i);
            const std::uint32_t flags=At<std::uint32_t>(b,0x54);
            if(!Live(b,i) || !(flags&kIsDynamic) || !LayersMeet(FilterOf(b)&31u,kLayerBuilding))continue;
            const std::uint32_t id=At<std::uint32_t>(b,0x50);
            if(OwnerOf(id)!=who)continue;
            if(!Near(b,who)){++apart;continue;}
            if(!AWallStops(flags)){++led;continue;}
            most[n]=-1e9f;ids[n++]=id;
            Extent e;
            if(!ExtentOf(b,&e))continue;
            edge=std::max(edge,e.high[2]);
            const float v=(e.high[0]-e.low[0])*(e.high[1]-e.low[1])*(e.high[2]-e.low[2]);
            if(vehicle_ && v>size){size=v;hull=n-1;carFilter=FilterOf(b);}
        }
        Row("VXPROBE pushed parts=%d keyframed=%d apart=%d at=%.2f,%.2f,%.2f",n,led,apart,from[0],from[1],from[2]);     // parts 0: only led ones, and the wall says nothing
    }
    bool See(const void* who,const Wall* w=nullptr) noexcept {   // every tick; false: none of them is there, or one could not be measured
        if(w)lost.See(PlaceOf(who),*w);
        now=Extent{};body=Extent{};seen=n>0;
        origin=std::max(origin,PlaceOf(who)[2]);
        for(int i=0;i<n && seen;++i)if(const Byte* const b=StillThere(ids[i]);b && Near(b,who)) {
            Extent e;
            seen=ExtentOf(b,&e);
            now.Add(e);
            most[i]=std::max(most[i],e.high[2]);
            if(i==hull)body=e;
        }
        seen=seen && now.Any() && (hull<0 || body.Any());
        if(seen){press.See((hull<0 ? now : body).high[2]);highest=std::max(highest,now.low[1]);}
        return seen;
    }
    float Edge() const noexcept { return press.most>-1e8f ? press.most : std::numeric_limits<float>::quiet_NaN(); }
    int Parts() const noexcept { return seen ? n : 0; }
    // How far the furthest of the others got; and each that got past `face`, by itself.
    float Rest() const noexcept { float far_=-1e9f;for(int i=0;i<n;++i)if(i!=hull)far_=std::max(far_,most[i]);return far_; }
    void RowParts(const char* wall_,float face) const noexcept {
        for(int i=0;i<n;++i) {
            const Byte* const b=StillThere(ids[i]);
            Extent e;
            if(!b || (i!=hull && most[i]<=face) || !ExtentOf(b,&e))continue;
            Row("VXACC part wall=%s body=%x hull=%d filter=%x flags=%x into=%.3f size=%.2f,%.2f,%.2f",wall_,ids[i],i==hull,FilterOf(b),At<std::uint32_t>(b,0x54),most[i]-face,e.high[0]-e.low[0],
                e.high[1]-e.low[1],e.high[2]-e.low[2]);
        }
    }
    // Which way the hull points, from the way it points by itself (its shape's own +z), degrees; and how deep it, and the deepest of the
    // others, ever were in `in`.
    float Yaw() const noexcept { const Byte* const b=hull<0 ? nullptr : StillThere(ids[hull]);return b ? std::atan2(At<float>(b,0x20),At<float>(b,0x28))*57.2958f : 0; }
    float hullDeep=-1e9f,restDeep=-1e9f;
    void SeeDeep(const Extent& in) noexcept {
        for(int i=0;i<n;++i)if(const Byte* const b=StillThere(ids[i])){float& most_=i==hull ? hullDeep : restDeep;most_=std::max(most_,DeepIn(b,in));}
    }
    float Moved(const void* who) const noexcept { return std::hypot(PlaceOf(who)[0]-from[0],PlaceOf(who)[2]-from[2]); }
    // Where they are, four times a second: what happened is read off this, not guessed from the last row.
    void Track(const char* item,const void* who,unsigned t) const noexcept {
        const float* const p=PlaceOf(who);
        if(t%15==1)Row("VXPROBE %s track t=%u at=%.2f,%.2f,%.2f reach=%.3f..%.3f high=%.2f",item,t,p[0],p[1],p[2],now.low[2],now.high[2],now.high[1]);
    }
} person,car;
// What stands in the way of somebody who did not get through: rays ahead of them on their own layer, the buildings' and the map's.
std::uint32_t LayerOf(const Pushed& who) noexcept { const Byte* const b=who.n ? StillThere(who.ids[0]) : nullptr;return b ? FilterOf(b)&31u : 0; }
void RowBlocked(const char* item,const void* who,const Pushed& them,const Wall& w) noexcept {
    const float* const p=PlaceOf(who);
    for(const std::uint32_t layer:{LayerOf(them),kRayBuilding,kRayMap})for(const float up:{0.15f,0.6f,1.2f,1.8f}) {
        const float a[3]={p[0],p[1]+up,std::min(p[2],w.corner[2])-1},b[3]={p[0],p[1]+up,w.corner[2]+w.cell+1};
        const Hit h=Cast(a,b,layer);
        if(h.distance<0)continue;
        const void* const o=OwnerOf(h.body);
        Row("VXPROBE %s blocked layer=%x up=%.2f z=%.3f body=%x filter=%x mine=%d wall=%d",item,layer,up,h.point[2],h.body,FilterOf(BodyAt(h.body)),o==who,h.body==w.body.id);
    }
}
struct Told { int asked=0,set=0,direct=0; } told;    // how often the plugin's own way took a speed, and how often it went to the bodies
void Push(Byte* target,float z,bool direct=false) noexcept {       // at `z` m/s along +z, held down
    alignas(16) Byte room[sizeof(crew::gravity::Target)]{};
    auto* const at=reinterpret_cast<crew::gravity::Target*>(room);
    const float velocity[3]={0,z ? -1.0f : 0.0f,z};
    // Its hull alone: the rest hangs on it, as when it drives. Each of its parts told a speed of its own, the ones a wall does not
    // meet drive the others through it, and the vehicle comes apart.
    if(direct){if(car.hull>=0)told.direct+=SetSpeed(car.ids[car.hull],velocity);return;}
    ++told.asked;
    if(api.targetOf(target,0xFFFFFFu,at) && api.setVelocity(*at,velocity))++told.set;
}
// How many bodies of people and vehicles are in a line of fire: a round that meets one tells nothing of the wall.
int InLine(const float* low,const float* high) noexcept {
    int n=0;
    for(std::uint32_t i=0,m=BodyCount();i<m;++i) {
        const Byte* const b=BodyAt(i);
        if(!Live(b,i) || (At<std::uint32_t>(b,0x54)&1u))continue;
        float lo[3],hi[3];
        BoundsOf(i,lo,hi);
        if(lo[0]>high[0] || hi[0]<low[0] || lo[1]>high[1] || hi[1]<low[1] || lo[2]>high[2] || hi[2]<low[2])continue;
        const void* const o=OwnerOf(At<std::uint32_t>(b,0x50));
        if(o && api.isA && (api.isA(o,kTdHuman) || api.isA(o,kTdVehicle)))++n;
    }
    return n;
}
// A hundred rounds along +z, one a tick; whose each hit is, the owners' own hooks count (`asked`).
struct Volley {
    int fired=0,inLine=0;unsigned quiet=0;bool rocket=false;
    void Begin(int a,int b,bool rockets=false) noexcept {
        *this=Volley{};rocket=rockets;
        for(const int k:{a,b})for(LONG* const n:{&asked[k].message,&asked[k].damage,&asked[k].root})InterlockedExchange(n,0);
    }
    void Shoot(const float* from) noexcept {
        alignas(16) float m[16];
        const float ahead[3]={0,0,1};
        api.aim(from,ahead,m);
        crew::edf41c::Bullet r;
        r.factory=rocket ? L"RocketBullet01_LowLight" : L"SolidBullet01";r.speed=2;r.life=60;r.damage=0.001f;r.size=0.1f;
        if(rocket)r.explosion=0.5f;
        void* made=nullptr;
        if(api.fire(player,m,r,&made) && made)++fired;
    }
    // Every tick: over when each round has told its owner, or none can still be flying.
    bool Over(unsigned t,int a,int b,const float* low,const float* high) noexcept {
        if(t%5==1)inLine=std::max(inLine,InLine(low,high));
        quiet=asked[a].message+asked[b].message>=fired ? quiet+1 : 0;
        return t>100 && (quiet>=10 || t>=200);
    }
} volley;
bool P1(unsigned) {
    const float* const me=PlaceOf(player);
    ++since;
    const float face=wall.corner[2];
    switch(phase) {
    case 0: {
        LookAway();
        if(!RaiseWall(wall,start[0],start[2]+14,nullptr,false)){Row("VXPROBE P1 the wall was refused shape=%p body=%p",wall.shapes[0],wall.body.p);return true;}
        const Byte* const b=BodyAt(wall.body.id);
        Row("VXPROBE P1 wall body=%x flags=%x filter=%x boxes=%d,%d",wall.body.id,At<std::uint32_t>(b,0x54),FilterOf(b),wall.boxes[0],wall.boxes[1]);
        BuildShapes(built[0],false);built[0].router=true;RowBuilt("game",built[0]);
        if(api.routerUp && api.routerDown) {
            if(const HANDLE t=CreateThread(nullptr,0,&Worker,nullptr,0,nullptr))CloseHandle(t);else InterlockedExchange(&workerDone,1);
        } else InterlockedExchange(&workerDone,1);
        person.Take(player);holdKey('W',true);
        Next();return false;
    }
    case 1:                                      // up to the whole wall
        person.See(player,&wall);person.Track("P1",player,since);
        if(!person.press.Over(face) && since<420)return false;
        holdKey('W',false);                      // he waits there for the worker
        if(!workerDone)return false;
        RowBuilt("worker",built[1]);
        Row("VXPROBE P1 person wall=whole walked=%.2f origin=%.3f edge=%.3f face=%.3f parts=%d from=%.3f off=%.2f aside=%.2f half=%.2f",person.Moved(player),person.origin,
            person.Edge(),face,person.Parts(),person.edge,person.lost.off,person.lost.aside,Half(wall));
        Next();return false;
    case 2: {                                    // 200 changes with the person against it, a worker's shapes every other time
        const bool holed=since%2!=0;
        void* s=wall.shapes[holed ? 1 : 0];
        if((since/2)%2 && workerShapes[0] && workerShapes[1])s=workerShapes[holed ? 1 : 0];
        const double t=Ms();
        SetShape(wall.body.id,s);
        swapMs.Add(Ms()-t);
        CastAtWall(holed,1000);
        if(since<201)return false;               // 201 changes: it is left holed
        Row("VXPROBE P1 swaps=%zu p50=%.4f p95=%.4f worst=%.4f worker_shapes=%d",swapMs.v.size(),swapMs.At(.5),swapMs.At(.95),swapMs.At(1),workerShapes[1]!=nullptr);
        for(int k=0;k<2;++k)Row("VXPROBE P1 rays holed=%d all=%d open=%d same=%d wrong=%d edge=%d other=%d worst=%.4f",k,rays[k].all,rays[k].open,rays[k].same,
                                rays[k].wrong,rays[k].edge,rays[k].other,rays[k].worst);
        person.Take(player);holdKey('W',true);
        Next();return false;
    }
    default: {                                   // through the hole: the last of them past the wall's back
        const bool seen=person.See(player,&wall),passed=seen && person.now.low[2]>face+wall.cell;
        person.Track("P1",player,since);
        if(since==60 || (passed && since<60))Row("VXPROBE P1 person after=200 moved=%.3f",person.Moved(player));
        if(since<300 && !passed)return false;
        holdKey('W',false);
        if(!passed)RowBlocked("P1",player,person,wall);
        if(seen)Row("VXPROBE P1 person wall=holed passed=%d ticks=%u origin=%.3f trail=%.3f x=%.3f off=%.2f aside=%.2f half=%.2f",passed,since,me[2],person.now.low[2],
                    me[0]-wall.HoleMiddle(),person.lost.off,person.lost.aside,Half(wall));
        else Row("VXPROBE P1 person lost");
        return true;
    }
    }
}
void EndP1() noexcept {
    holdKey('W',false);
    LowerWall(wall);
    if(workerDone)for(void*& s:workerShapes){Release(s);s=nullptr;}   // else the worker still writes them
}
bool carDirect=false;
bool P1v(unsigned) {                             // a vehicle at a wall of 1 m cells of its own
    ++since;
    if(phase==0) {
        if(!vehicle)vehicle=FindVehicle();
        const float* const at=vehicle ? PlaceOf(vehicle) : nullptr;
        const float ground=at ? GroundAt(at[0],at[2]) : 0;
        if((!at || std::fabs(at[1]-ground)>3) && since<60*20)return false;     // the mission makes it once the ground is there
        driveWall.cell=1;driveWall.holeX0=4;driveWall.holeX1=12;driveWall.holeY=8;
        if(!at || std::fabs(at[1]-ground)>3 || !api.targetOf || !api.setVelocity || !RaiseWall(driveWall,at[0],at[2]+16,nullptr,false)) {
            Row("VXPROBE P1V vehicle none found=%d y=%.2f ground=%.2f",vehicle!=nullptr,at ? at[1] : 0.0f,ground);
            return true;
        }
        car.Take(vehicle,true);
        Next();return false;
    }
    // The plugin's way first; a second in which that has not moved it a metre, and its bodies are told themselves.
    if(phase==1 && since==60 && car.Moved(vehicle)<1){carDirect=true;Row("VXPROBE P1V told directly from here moved=%.2f asked=%d set=%d",car.Moved(vehicle),told.asked,told.set);}
    Push(vehicle,7,carDirect);
    const bool seen=car.See(vehicle,&driveWall);
    car.Track("P1V",vehicle,since);
    const float face=driveWall.corner[2];
    if(phase==1) {
        if(!car.press.Over(face) && since<420)return false;
        Row("VXPROBE P1V vehicle wall=whole moved=%.2f origin=%.3f edge=%.3f face=%.3f parts=%d from=%.3f off=%.2f aside=%.2f half=%.2f told=%d set=%d direct=%d",car.Moved(vehicle),
            car.origin,car.Edge(),face,car.Parts(),car.edge,car.lost.off,car.lost.aside,Half(driveWall),told.asked,told.set,told.direct);
        SetShape(driveWall.body.id,driveWall.shapes[1]);
        car.lost=Astray{};
        Next();return false;
    }
    const bool passed=seen && car.now.low[2]>face+driveWall.cell;
    if(since<300 && !passed)return false;
    if(!passed)RowBlocked("P1V",vehicle,car,driveWall);
    if(seen)Row("VXPROBE P1V vehicle wall=holed passed=%d origin=%.3f trail=%.3f ticks=%u off=%.2f aside=%.2f half=%.2f",passed,PlaceOf(vehicle)[2],car.now.low[2],since,car.lost.off,
                car.lost.aside,Half(driveWall));
    else Row("VXPROBE P1V vehicle lost");
    Push(vehicle,0);
    return true;
}
void EndP1v() noexcept { LowerWall(driveWall); }
// Bullets at a wall of their own, beside the way of the person and the vehicle: those that stop there tell the wall's owner,
// those that pass the catcher's. First whole, then with its hole.
bool P1b(unsigned) {
    ++since;
    const float x=rangeWall.HoleMiddle();
    if(phase==0) {
        if(!api.fire || !api.aim || !hitHooked || !buildings[kSmall].object || !buildings[kTall].object){Row("VXPROBE P1B bullets none");return true;}
        const Box plate{{0,0,0},{12,9,1}};
        catcherShape=MakeShape(&plate,1);
        if(!catcherShape || !RaiseWall(rangeWall,start[0]+13,start[2]+14,buildings[kSmall].object,false)){Row("VXPROBE P1B bullets: the wall was refused");return true;}
        const float at[3]={rangeWall.HoleMiddle()-6,rangeWall.corner[1],rangeWall.corner[2]+12};
        catcher=MakeBody(catcherShape,at,kStatic,kLayerBuilding,buildings[kTall].object);
        if(!catcher.p){Row("VXPROBE P1B bullets: the catcher was refused");return true;}
        Claimed(0,rangeWall.body,buildings[kSmall].object);Claimed(1,catcher,buildings[kTall].object);
        InterlockedExchange(&hitRows,3);
        Next();return false;
    }
    if(since==1)volley.Begin(kSmall,kTall);
    if(since<=100) {
        const float from[3]={x+Random(-1.2f,1.2f),rangeWall.corner[1]+Random(1.2f,2.8f),rangeWall.corner[2]-6};
        volley.Shoot(from);
    }
    const float low[3]={x-1.5f,rangeWall.corner[1]+1,rangeWall.corner[2]-6.5f},high[3]={x+1.5f,rangeWall.corner[1]+3,rangeWall.corner[2]+12};
    if(!volley.Over(since,kSmall,kTall,low,high))return false;
    Row("VXPROBE P1B bullets wall=%s fired=%d on_wall=%ld behind=%ld inline=%d",phase==2 ? "holed" : "whole",volley.fired,asked[kSmall].message,asked[kTall].message,volley.inLine);
    if(phase==2)return true;
    SetShape(rangeWall.body.id,rangeWall.shapes[1]);
    Next();return false;
}
void EndP1b() noexcept { claims[0]=claims[1]=Claim{};DropBody(catcher);Release(catcherShape);catcherShape=nullptr;LowerWall(rangeWall); }

// ---- P4: falling compounds ----
constexpr int kFalling[3]={8,16,24};
struct Fallen { Body body;float ground=0,first=0; } falling[24];
void* fallShape=nullptr;
constexpr Box kEll[2]={{{0,0,0},{6,0.5f,4}},{{0,0.5f,0},{0.5f,3.5f,4}}};
// Highest and lowest corner of a falling one: the body transform (its columns at +0, +0x10, +0x20, its place at +0x30) on the
// boxes' corners. The body's own box is grown ahead of its motion, so it cannot tell a rise of centimetres.
void Heights(const Byte* b,float& low,float& high) noexcept {
    const float up[3]={At<float>(b,0x04),At<float>(b,0x14),At<float>(b,0x24)},y=At<float>(b,0x34);
    low=1e9f;high=-1e9f;
    for(const Box& box:kEll)for(int i=0;i<8;++i) {
        const float h=y+up[0]*((i&1) ? box.high[0] : box.low[0])+up[1]*((i&2) ? box.high[1] : box.low[1])+up[2]*((i&4) ? box.high[2] : box.low[2]);
        low=std::min(low,h);high=std::max(high,h);
    }
}
float extentsApart=0;                            // ExtentOf against Heights: the most they ever differed
Sample fallMs;
std::uint32_t fallFilter=0;
// What a number of falling ones did, tick by tick.
struct FallSeen {
    float rise=-1000;double first=0,most=0;int rest=0,lost=0,nan=0;unsigned quiet=0;
    void See(const int* which,int n,unsigned t) noexcept {
        double energy=0,mass=0;
        rest=lost=nan=0;
        for(int k=0;k<n;++k) {
            const Fallen& f=falling[which[k]];
            const Byte* const b=f.body.p ? StillThere(f.body.id) : nullptr;
            if(!b){++lost;continue;}
            const Byte* const m=MotionOf(f.body.id);
            Extent e;
            const float v[3]={At<float>(m,0x60),At<float>(m,0x64),At<float>(m,0x68)},speed=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);
            if(!ExtentOf(b,&e) || !std::isfinite(speed)){++nan;continue;}
            rise=std::max(rise,e.high[1]-f.first);
            const double kg=Fn<float(__fastcall*)(void*)>(kBodyMass)(f.body.p);
            energy+=kg*(0.5*speed*speed+kGravity*(At<double>(m,0x18)-f.ground));mass+=kg;
            if(speed<0.15f)++rest;
            if(e.high[1]<f.ground-1)++lost;
        }
        energy*=mass>0 ? n/mass : 0;             // joules for a kilogram of each
        if(t==2)first=energy;
        most=std::max(most,energy);
        quiet=rest==n ? quiet+1 : 0;
    }
    // A second at rest, after a fall of at least that long: nothing more will happen.
    bool Over(unsigned t) const noexcept { return (t>100 && quiet>=60) || t>=300; }
} batch;
bool Drop(Fallen& f,void* shape,float x,float over,float z,std::uint32_t filter,const Body* like) noexcept {
    f.ground=GroundAt(x,z);
    const float at[3]={x,f.ground+over,z};
    f.body=MakeBody(shape,at,kDynamic,filter,nullptr,like);
    Extent e;
    if(!f.body.p || !ExtentOf(BodyAt(f.body.id),&e))return false;
    f.first=e.high[1];
    return true;
}
void ClearFallen() noexcept { for(int i=23;i>=0;--i)DropBody(falling[i].body); }
// The second half: a 1.5 m cube let go over the middle of a slab, or an L over a piece that still stands. Side by side:
//   wreck     onto a standing part;
//   pair      both falling: the cube thrown down after the slab, so that they meet in the air;
//   same      the same again: blocks are in no group (voxel_collision.h FallenFilter), one building's meet as any two do;
//   frozen    the slab has come down, then static, its layer kept, and the cube comes after it;
//   frozen0F  the same, its layer made the standing one's as well: what people, rounds and rays meet by the layer table.
Body wreck;void* wreckShape=nullptr;void* slabShape=nullptr;void* cubeShape=nullptr;
constexpr Box kWreck{{0,0,0},{8,3,6}},kSlab{{0,0,0},{6,1,4}},kCube{{0,0,0},{1.5f,1.5f,1.5f}};
constexpr float kEllCentre=2.08f;                // of its mass, along x (volumes 12 at 3 m, 6 at 0.25 m)
struct Pile { const char* name;int upper,lower;bool freeze;std::uint32_t layer;float x;FallSeen seen;Meeting met;int stage=0;unsigned t=0; } piles[]={
    {"wreck",0,-1,false,0,60},{"pair",2,1,false,0,80},{"same",4,3,false,0,95},
    {"frozen",6,5,true,crew::voxel::kFallenLayer,110},{"frozen0F",8,7,true,kLayerBuilding,125},
};
constexpr float kPilesZ=20;
bool LetGo(Pile& p) noexcept {                   // the cube, over the slab as it lies or falls now
    const Byte* const slab=StillThere(falling[p.lower].body.id);
    Extent e;
    if(!slab || !ExtentOf(slab,&e))return false;
    const float x=(e.low[0]+e.high[0]-1.5f)/2,z=(e.low[2]+e.high[2]-1.5f)/2,ground=GroundAt(x,z);
    if(!Drop(falling[p.upper],cubeShape,x,e.high[1]+(p.freeze ? 3.0f : 1.0f)-ground,z,crew::voxel::FallenFilter(crew::voxel::Fall::moving),nullptr))return false;
    constexpr float kDown[3]={0,-6,0};
    return p.freeze || SetSpeed(falling[p.upper].body.id,kDown);
}
bool P4Piles() noexcept {
    wreckShape=MakeShape(&kWreck,1);slabShape=MakeShape(&kSlab,1);cubeShape=MakeShape(&kCube,1);
    if(!wreckShape || !slabShape || !cubeShape)return false;
    const float z=start[2]+kPilesZ;
    for(Pile& p:piles) {
        const float x=start[0]+p.x;
        if(p.lower<0) {
            const float at[3]={x,GroundAt(x+4,z+3),z};
            wreck=MakeBody(wreckShape,at,kStatic,kLayerBuilding,nullptr);
            if(!wreck.p || !Drop(falling[p.upper],fallShape,x+4-kEllCentre,8,z+1,fallFilter,nullptr))return false;
            p.stage=2;
        } else if(!Drop(falling[p.lower],slabShape,x,p.freeze ? 2.0f : 8.0f,z,crew::voxel::FallenFilter(crew::voxel::Fall::moving),nullptr))return false;
        else if(!p.freeze){if(!LetGo(p))return false;p.stage=2;}
    }
    return true;
}
// A tick of one: true when it is over (its row written).
bool PileOver(Pile& p) noexcept {
    ++p.t;
    if(p.stage==3)return true;
    const int members[2]={p.upper,p.lower};
    if(p.stage==0) {                             // the slab alone, until it has lain for half a second
        p.seen.See(&p.lower,1,p.t);
        if(p.seen.quiet<30 && p.t<300)return false;
        const Body& slab=falling[p.lower].body;
        if(p.seen.quiet<30 || !StillThere(slab.id)){Row("VXPROBE P4 pile=%s the slab never settled",p.name);p.stage=3;return true;}
        SetMotion(slab,kStatic);                 // static first: nothing it overlaps can push it any more
        SetFilter(slab,(crew::voxel::FallenFilter(crew::voxel::Fall::moving)&~31u)|p.layer);
        p.stage=1;p.t=0;
        return false;
    }
    if(p.stage==1) {
        if(p.t<3)return false;
        const Byte* const slab=StillThere(falling[p.lower].body.id);
        if(slab)Row("VXPROBE P4 settled pile=%s flags=%x filter=%x",p.name,At<std::uint32_t>(slab,0x54),FilterOf(slab));
        if(!slab || !LetGo(p)){Row("VXPROBE P4 pile=%s the cube was refused slab=%d",p.name,slab!=nullptr);p.stage=3;return true;}
        p.seen=FallSeen{};p.t=0;p.stage=2;
        return false;
    }
    const int n=p.lower<0 || p.freeze ? 1 : 2;
    p.seen.See(members,n,p.t);
    const Byte* const a=StillThere(falling[p.upper].body.id);
    const Byte* const b=StillThere(p.lower<0 ? wreck.id : falling[p.lower].body.id);
    Extent up,down;
    if(a && b && ExtentOf(a,&up) && ExtentOf(b,&down)) {
        const Byte* const m=MotionOf(falling[p.upper].body.id);
        const double x=At<double>(m,0x10),z=At<double>(m,0x20);
        const bool level=down.high[1]-down.low[1]<(p.lower<0 ? 3.3f : 1.3f);       // tilted, its top is no plane
        const float speed=n==2 ? std::fabs(At<float>(MotionOf(falling[p.lower].body.id),0x64)) : 0.0f;
        p.met.See(up.low[1]-down.high[1],level && x>down.low[0]+0.5 && x<down.high[0]-0.5 && z>down.low[2]+0.5 && z<down.high[2]-0.5,speed);
        if(p.t%15==1)Row("VXPROBE P4 track pile=%s t=%u upper=%.3f..%.3f lower=%.3f..%.3f",p.name,p.t,up.low[1],up.high[1],down.low[1],down.high[1]);
    }
    if(!p.seen.Over(p.t))return false;
    const FallSeen& f=p.seen;
    Row("VXPROBE P4 pile=%s bodies=%d rise=%.4f rest=%d lost=%d nan=%d on_top=%d through=%d energy_first=%.2f energy_most=%.2f ticks=%u met=%.2f",p.name,n,f.rise,f.rest,f.lost,f.nan,
        p.met.on,p.met.through,f.first,f.most,p.t,p.met.speed);
    p.stage=3;
    return true;
}
bool P4(unsigned) {
    ++since;
    if(phase<3) {
        const int n=kFalling[phase];
        if(since==1) {
            if(!fallShape) {                     // an L of floor and wall: its centre of mass is off its middle
                fallShape=MakeShape(kEll,2);
                fallFilter=crew::voxel::FallenFilter(crew::voxel::Fall::moving);
                Row("VXPROBE P4 layers fallen_fallen=%d fallen_standing=%d ray_fallen=%d ray_standing=%d",LayersMeet(crew::voxel::kFallenLayer,crew::voxel::kFallenLayer),
                    LayersMeet(crew::voxel::kFallenLayer,kLayerBuilding),LayersMeet(kRayBuilding,crew::voxel::kFallenLayer),LayersMeet(kRayBuilding,kLayerBuilding));
            }
            if(!fallShape){Row("VXPROBE P4 shape refused");return true;}
            fallMs.v.clear();batch=FallSeen{};
            Row("VXPROBE P4 before bodies=%d step=%.4f",n,lastStepMs);
            for(int i=0;i<n;++i)
                if(!Drop(falling[i],fallShape,start[0]+60+static_cast<float>(i%6)*9,6,start[2]+20+static_cast<float>(i/6)*9,fallFilter,i ? &falling[0].body : nullptr)) {
                    Row("VXPROBE P4 body refused");return true;
                }
            if(!phase) {
                alignas(16) float inertia[4]{};
                void* const p=falling[0].body.p;
                Fn<void(__fastcall*)(void*,float*)>(kBodyInertia)(p,inertia);
                const Byte* const m=MotionOf(falling[0].body.id);const Byte* const b=BodyAt(falling[0].body.id);
                Row("VXPROBE P4 mass=%.3f inertia=%.3f,%.3f,%.3f centre=%.3f,%.3f,%.3f flags=%x",Fn<float(__fastcall*)(void*)>(kBodyMass)(p),inertia[0],inertia[1],
                    inertia[2],At<double>(m,0x10)-At<float>(b,0x30),At<double>(m,0x18)-At<float>(b,0x34),At<double>(m,0x20)-At<float>(b,0x38),At<std::uint32_t>(b,0x54));
            }
            return false;
        }
        int all[24];
        for(int i=0;i<n;++i) {
            all[i]=i;
            const Byte* const b=StillThere(falling[i].body.id);
            Extent e;float low,high;
            if(!b || !ExtentOf(b,&e))continue;
            Heights(b,low,high);
            extentsApart=std::max({extentsApart,std::fabs(low-e.low[1]),std::fabs(high-e.high[1])});
        }
        batch.See(all,n,since);
        fallMs.Add(lastStepMs);
        if(!batch.Over(since))return false;
        if(phase==2)Row("VXPROBE P4 extents apart=%.4f",extentsApart);
        Row("VXPROBE P4 bodies=%d rise=%.4f rest=%d lost=%d nan=%d energy_first=%.2f energy_most=%.2f step_p50=%.4f step_p95=%.4f",n,batch.rise,batch.rest,batch.lost,batch.nan,batch.first,
            batch.most,fallMs.At(.5),fallMs.At(.95));
        ClearFallen();
        Next();return false;
    }
    if(since==1) {
        if(P4Piles())return false;
        Row("VXPROBE P4 pile refused");return true;
    }
    bool over=true;
    for(Pile& p:piles)over=PileOver(p) && over;
    return over;
}
void EndP4() noexcept { ClearFallen();DropBody(wreck);for(void** s:{&fallShape,&wreckShape,&slabShape,&cubeShape}){Release(*s);*s=nullptr;} }

// ---- A2: §13's second fallback, a body we move ourselves ----
Body kept;void* keptShape=nullptr;float keptAt[3]{},keptSpeed=0,keptTop=0;unsigned landed=0;Sample keptMs;
bool A2(unsigned) {
    ++since;
    if(since==1) {
        const Box slab{{0,0,0},{6,1,4}};
        keptShape=MakeShape(&slab,1);
        const float x=start[0]-90,z=start[2]+20;
        keptAt[0]=x;keptAt[1]=GroundAt(x+3,z+2)+8;keptAt[2]=z;
        keptSpeed=0;keptTop=keptAt[1]+1;
        if(keptShape)kept=MakeBody(keptShape,keptAt,kKeyframed,crew::voxel::FallenFilter(crew::voxel::Fall::moving),nullptr);
        if(!kept.p){Row("VXPROBE A2 body refused");return true;}
        Row("VXPROBE A2 flags=%x",At<std::uint32_t>(BodyAt(kept.id),0x54));
        return false;
    }
    if(!landed) {
        const double t=Ms();
        keptSpeed+=kGravity*kTick;
        const float fall=keptSpeed*kTick;
        float down=fall;bool ground=false;
        for(int i=0;i<4;++i) {                   // its corners look ahead
            const float a[3]={keptAt[0]+((i&1) ? 5.9f : 0.1f),keptAt[1]+0.5f,keptAt[2]+((i&2) ? 3.9f : 0.1f)},b[3]={a[0],keptAt[1]-fall-0.05f,a[2]};
            const Hit h=Cast(a,b,kRayMap,true);
            if(h.distance>=0 && h.body!=kept.id && keptAt[1]-h.point[1]<=down){down=keptAt[1]-h.point[1];ground=true;}
        }
        keptAt[1]-=down;
        SetPlace(kept,keptAt);
        keptMs.Add(Ms()-t);
        if(ground)landed=since;
        if(since>400){Row("VXPROBE A2 never landed at=%.3f",keptAt[1]);return true;}
        return false;
    }
    if(since<landed+30)return false;
    const float a[3]={keptAt[0]+3,keptAt[1]+0.5f,keptAt[2]-3},b[3]={a[0],a[1],keptAt[2]+3};
    const Hit side=CastBoth(a,b);
    const Byte* const body=BodyAt(kept.id);
    float gap=1000;                              // where its body is, over the ground under its corners
    for(int i=0;i<4;++i)gap=std::min(gap,At<float>(body,0x34)-GroundUnder(keptAt[0]+((i&1) ? 5.9f : 0.1f),At<float>(body,0x34)+0.5f,keptAt[2]+((i&2) ? 3.9f : 0.1f)));
    Row("VXPROBE A2 landed=%u gap=%.4f side=%.4f side_ours=%d ray_meets=%d follows=%.4f cost_p95=%.4f",landed,gap,side.distance,side.body==kept.id,
        LayersMeet(kRayBuilding,crew::voxel::kFallenLayer) || LayersMeet(crew::voxel::kFallenLayer,crew::voxel::kFallenLayer),std::fabs(At<float>(body,0x34)-keptAt[1]),keptMs.At(.95));
    return true;
}
void EndA2() noexcept { DropBody(kept);Release(keptShape);keptShape=nullptr; }

// ---- A2M: which layers' rays meet a body of which layer ----
// Boxes in the air, out of everybody's way, each asked by a ray of every layer that matters, a few ticks after they were added.
constexpr std::uint32_t kBodyLayers[]={kLayerBuilding,0x11,0x14,crew::voxel::kFallenLayer,6,7,8};
constexpr std::uint32_t kRayLayers[]={1,2,6,7,8,10,11,12,15,16,kRayMap,crew::voxel::kFallenLayer,kRayBuilding};
constexpr int kMatrix=static_cast<int>(std::size(kBodyLayers))*3;
Body matrix[kMatrix];void* matrixShape=nullptr;
bool A2m(unsigned) {
    ++since;
    if(since==1) {
        const Box one{{0,0,0},{2,2,2}};
        matrixShape=MakeShape(&one,1);
        for(int i=0;i<kMatrix && matrixShape;++i) {
            const float at[3]={start[0]-150-static_cast<float>(i%3)*8,GroundAt(start[0],start[2])+60,start[2]+static_cast<float>(i/3)*8};
            matrix[i]=MakeBody(matrixShape,at,static_cast<Motion>(i%3),kBodyLayers[i/3],nullptr);
            if(!matrix[i].p)Row("VXPROBE A2M body refused layer=%x motion=%d",kBodyLayers[i/3],i%3);
        }
        return !matrixShape;
    }
    if(since<6)return false;
    for(int i=0;i<kMatrix;++i) {
        const Byte* const b=matrix[i].p ? StillThere(matrix[i].id) : nullptr;
        if(!b)continue;
        const float* const at=reinterpret_cast<const float*>(b+0x30);
        const float from[3]={at[0]+1,at[1]+1,at[2]-2},to[3]={at[0]+1,at[1]+1,at[2]+3};
        std::uint32_t queried=0,hit=0,table=0;
        for(const std::uint32_t layer:kRayLayers) {
            queried|=1u<<layer;
            if(Cast(from,to,layer).body==matrix[i].id)hit|=1u<<layer;
            if(LayersMeet(layer,kBodyLayers[i/3]))table|=1u<<layer;
        }
        Row("VXPROBE A2M body layer=%x motion=%d asked=%08x hit=%08x table=%08x",kBodyLayers[i/3],i%3,queried,hit,table);
    }
    return true;
}
void EndA2m() noexcept { for(int i=kMatrix-1;i>=0;--i)DropBody(matrix[i]);Release(matrixShape);matrixShape=nullptr; }

// ---- P5: whose damage is it ----
Body ours;void* oursShape=nullptr;Byte* struck=nullptr;unsigned hitAt=0;
bool ShotOver() noexcept {                       // half a second after its first hit, or none came
    const Asked& a=asked[kTall];
    if(since==1)hitAt=0;
    else if(!hitAt && a.message+a.damage+a.root)hitAt=since;
    return since>=90 || (hitAt && since>=hitAt+30);
}
void ShootAt(const float* at,bool rocket) noexcept {
    if(rocket){if(api.blast)api.blast(player,at,3,5);return;}
    alignas(16) float m[16];
    const float from[3]={at[0],at[1],at[2]-8},ahead[3]={0,0,1};
    api.aim(from,ahead,m);
    crew::edf41c::Bullet b;b.factory=L"SolidBullet01";b.speed=2;b.life=60;b.damage=5;b.size=0.1f;
    void* made=nullptr;
    api.fire(player,m,b,&made);
}
// Whose body the shot at `at` meets first: a hit told to the building says nothing of ours unless ours is what stood there.
const char* sight="none";
void Sight(const float* at,const Building& b) noexcept {
    const float from[3]={at[0],at[1],at[2]-8},to[3]={at[0],at[1],at[2]+4};
    const Hit h=Cast(from,to,kRayBuilding);
    sight=h.distance<0 ? "none" : ours.p && h.body==ours.id ? "ours" : OwnerOf(h.body)==b.object ? "stock" : "other";
}
// A place on its front: its box is mostly air, so rays are sent along +z over the whole of it, the nearest to the middle taken.
bool FrontOf(const Building& b,const float* low,const float* high,float* at) noexcept {
    float best=1e9f;
    for(int i=0;i<21*9;++i) {
        const float x=low[0]+(high[0]-low[0])*(static_cast<float>(i%21)+0.5f)/21,y=low[1]+(high[1]-low[1])*(static_cast<float>(i/21)+0.5f)/9;
        const float from[3]={x,y,low[2]-3},to[3]={x,y,high[2]+1};
        const Hit h=Cast(from,to,kRayBuilding);
        const float apart=std::hypot(x-(low[0]+high[0])/2,y-(low[1]+high[1])/2);
        if(h.distance<0 || OwnerOf(h.body)!=b.object || (ours.p && h.body==ours.id) || apart>=best)continue;
        best=apart;std::memcpy(at,h.point,12);
    }
    return best<1e8f;
}
// As it was before anything was shot at it: a building that is down (or going) is not asked slot 13, and that would be the last
// shot's doing. What its strength was comes first: the row says it.
float fullHp=0,beforeHp=0;
void Restore(const Building& b) noexcept {
    if(fullHp<=0)fullHp=At<float>(b.object,0x19C);
    if(At<float>(b.object,0x19C)<fullHp)Row("VXPROBE P5 its strength was %.2f of %.2f and is put back flag=%d",At<float>(b.object,0x19C),fullHp,b.object[0x188]);
    Put(b.object,0x19C,fullHp);b.object[0x188]=0;
    beforeHp=At<float>(b.object,0x19C);
}
bool P5(unsigned) {
    ++since;
    Building& b=buildings[kTall];
    if(!b.object || !api.fire || !api.aim){Row("VXPROBE P5 nothing to hit with");return true;}
    if(phase<4) {
        const bool rocket=phase&1,oursNow=phase<2;     // ours first: the stock's may bring it down
        if(since==1) {
            const Byte* const stock=BodyAt(b.body);
            float low[3],high[3];
            BoundsOf(b.body,low,high);
            if(!oursShape) {
                const Box plate{{0,0,0},{8,8,0.5f}};
                oursShape=MakeShape(&plate,1);
                const float at[3]={b.place[0]-4,GroundAt(b.place[0],b.place[2]-30),b.place[2]-30};
                if(oursShape)ours=MakeBody(oursShape,at,kStatic,At<std::uint32_t>(stock,0x8C),b.object);
                Row("VXPROBE P5 stock body=%x filter=%x aabb=%.1f,%.1f,%.1f..%.1f,%.1f,%.1f hp=%.1f ours=%x",b.body,At<std::uint32_t>(stock,0x8C),low[0],low[1],low[2],high[0],
                    high[1],high[2],At<float>(b.object,0x19C),ours.id);
            }
            Claimed(2,ours,b.object);
            Restore(b);
            asked[kTall]=Asked{};InterlockedExchange(&hitRows,4);
            const float mine[3]={b.place[0],GroundAt(b.place[0],b.place[2]-31)+4,b.place[2]-30};
            float theirs[3]={(low[0]+high[0])/2,(low[1]+high[1])/2,low[2]};
            if(oursNow && !ours.p){Row("VXPROBE P5 our body was refused");phase=2;since=0;return false;}
            if(!oursNow)Row("VXPROBE P5 front found=%d at=%.2f,%.2f,%.2f",FrontOf(b,low,high,theirs),theirs[0],theirs[1],theirs[2]);
            Sight(oursNow ? mine : theirs,b);
            ShootAt(oursNow ? mine : theirs,rocket);
        }
        if(!ShotOver())return false;
        Row("VXPROBE P5 body=%s by=%s message=%ld damage=%ld root=%ld hp=%.2f sight=%s before=%.2f found=%ld",oursNow ? "ours" : "stock",rocket ? "rocket" : "bullet",asked[kTall].message,asked[kTall].damage,
            asked[kTall].root,At<float>(b.object,0x19C),sight,beforeHp,asked[kTall].found);
        Next();return false;
    }
    if(phase==4) {                               // the stock body itself with our shape in it: the takeover's other way
        if(since==1) {
            const Byte* const stock=BodyAt(b.body);
            float place[3],low[3],high[3];
            std::memcpy(place,stock+0x30,12);BoundsOf(b.body,low,high);
            Box cover;                           // its bounds, in its frame (yaw 0: the axes are the world's)
            for(int k=0;k<3;++k){cover.low[k]=low[k]-place[k];cover.high[k]=high[k]-place[k];}
            void* const s=MakeShape(&cover,1);
            if(!s){Row("VXPROBE P5 cover refused");Next();return false;}
            SetShape(b.body,s);Release(s);
            Restore(b);
            asked[kTall]=Asked{};InterlockedExchange(&hitRows,2);
            const float at[3]={(low[0]+high[0])/2,(low[1]+high[1])/2,low[2]};
            Sight(at,b);
            ShootAt(at,false);
        }
        if(!ShotOver())return false;
        Row("VXPROBE P5 body=reshaped by=bullet message=%ld damage=%ld root=%ld sight=%s before=%.2f",asked[kTall].message,asked[kTall].damage,asked[kTall].root,sight,beforeHp);
        Next();return false;
    }
    if(since==1) {                               // the final state, as the props' replay writes it
        struck=b.object;
        Put(b.object,0x19C,0.0f);
        b.object[0x188]=1;
        Row("VXPROBE P5 final written");
        return false;
    }
    if(since%15 && since<180)return false;       // its object may be gone: ask the world, not the old pointer
    int bodies=0;
    for(std::uint32_t i=0,n=BodyCount();i<n;++i)if(Live(BodyAt(i),i) && OwnerOf(At<std::uint32_t>(BodyAt(i),0x50))==struck)++bodies;
    if(bodies && since<180)return false;
    Row("VXPROBE P5 final there=%d bodies=%d flag=%d",bodies>0,bodies,bodies ? struck[0x188] : -1);
    return true;
}
void EndP5() noexcept { claims[2]=Claim{};DropBody(ours);Release(oursShape);oursShape=nullptr; }

// ---- P6: is what stands behind a hole drawn ----
// Alone (from beside the front one: the control), then from in front of it: shown, taken away, taken away with the culling off.
bool P6(unsigned) {
    static const char* const kNames[4]={"p6-alone","p6-shown","p6-hidden","p6-uncut"};
    const Building& front=buildings[kTall];const Building& behind=buildings[kBehind];
    if(!front.object || !behind.object || !poseHooked || !drawHooked){Row("VXPROBE P6 nothing to look at front=%d behind=%d",front.object!=nullptr,behind.object!=nullptr);return true;}
    if(!since) {
        since=1;
        if(!phase) {
            CollectItems();
            const float eye[3]={behind.place[0]+45,behind.place[1]+4,behind.place[2]-30},at[3]={behind.place[0],behind.place[1]+4,behind.place[2]};
            Look(eye,at);
        } else LookAtTall();
        InterlockedExchange(&drawn[kTall].hidden,phase>=2);
        InterlockedExchange(&cullOff,phase==3);
        InterlockedExchange(&watching,1);
    }
    if(shotTicks>=0 && shotTicks==shotAt-30)ResetDraws();     // the view has settled: count from here to the photo
    if(!Photo(kNames[phase]))return false;
    const float low[3]={behind.place[0]-5,behind.place[1],behind.place[2]-4},high[3]={behind.place[0]+5,behind.place[1]+9,behind.place[2]+4};
    RowBox("P6",kNames[phase],low,high);
    Row("VXPROBE P6 view=%s behind_p1=%ld behind_colour=%ld front_p0=%ld front_p1=%ld properties=%lx calls=%ld",kNames[phase],drawn[kBehind].units[1],drawn[kBehind].coloured[1],
        drawn[kTall].units[0],drawn[kTall].units[1],propertySeen,propertyCalls);
    if(phase==3)return true;
    Next();
    return false;
}

// ---- P7: room for bodies ----
constexpr int kMany=2000;
Body many[kMany];void* manyShape=nullptr;std::uint32_t liveBefore=0;Sample manyMs;
int OursLeft() noexcept {                        // by their shape, which nobody else has: others' bodies come and go meanwhile
    int n=0;
    for(std::uint32_t i=0,m=BodyCount();i<m;++i)n+=Live(BodyAt(i),i) && At<void*>(BodyAt(i),0x78)==manyShape;
    return n;
}
float ManyAt(int i,int axis) noexcept { return axis==0 ? start[0]+static_cast<float>(i%50)*3 : axis==1 ? start[1]+400 : start[2]+static_cast<float>(i/50)*3; }
// Rays down at each of them, on the buildings' layer, the map's, a round's and a part of the player's that a wall stops; and how
// many have their box in the world where they were put.
void RowManyRays() noexcept {
    std::uint32_t person_=0;
    for(std::uint32_t i=0,n=BodyCount();i<n && !person_;++i) {
        const Byte* const b=BodyAt(i);
        if(!Live(b,i) || !AWallStops(At<std::uint32_t>(b,0x54)) || !LayersMeet(FilterOf(b)&31u,kLayerBuilding))continue;
        if(OwnerOf(At<std::uint32_t>(b,0x50))==player)person_=FilterOf(b)&31u;
    }
    const std::uint32_t layers[4]={kRayBuilding,kRayMap,12,person_};
    int box=0,hits[4]{};
    for(int i=0;i<kMany;++i) {
        if(!many[i].p)break;
        const float x=ManyAt(i,0),y=ManyAt(i,1),z=ManyAt(i,2);
        float low[3],high[3];
        BoundsOf(many[i].id&0xFFFFFFu,low,high);
        box+=std::fabs(low[0]-x)<0.2f && std::fabs(high[0]-x-1)<0.2f && std::fabs(low[1]-y)<0.2f && std::fabs(high[1]-y-1)<0.2f && std::fabs(low[2]-z)<0.2f && std::fabs(high[2]-z-1)<0.2f;
        const float a[3]={x+0.5f,y+4,z+0.5f},b[3]={a[0],y-1,a[2]};
        for(int k=0;k<4;++k) {
            const Hit h=Cast(a,b,layers[k]);
            hits[k]+=h.body==many[i].id && std::fabs(h.distance-3)<0.05f;
        }
    }
    Row("VXPROBE P7 rays tick=%u box=%d build=%d map=%d round=%d person=%d person_layer=%x",since,box,hits[0],hits[1],hits[2],person_ ? hits[3] : -1,person_);
}
bool P7(unsigned) {
    ++since;
    if(since==1) {
        const Box one{{0,0,0},{1,1,1}};
        manyShape=MakeShape(&one,1);
        liveBefore=LiveBodies();
        Row("VXPROBE P7 before live=%u slots=%u capacity=%u step=%.4f",liveBefore,BodyCount(),At<std::uint32_t>(Reader(),0x24)&0x3FFFFFFFu,lastStepMs);
        if(!manyShape)return true;
        const double t=Ms();
        int made=0;
        for(int i=0;i<kMany;++i) {
            const float at[3]={ManyAt(i,0),ManyAt(i,1),ManyAt(i,2)};
            many[i]=MakeBody(manyShape,at,kStatic,kLayerBuilding,nullptr,i ? &many[0] : nullptr);
            if(!many[i].p)break;
            ++made;
        }
        const double ms=Ms()-t;
        Row("VXPROBE P7 added=%d asked=%d ms=%.2f live=%u slots=%u capacity=%u",made,kMany,ms,LiveBodies(),BodyCount(),
            At<std::uint32_t>(Reader(),0x24)&0x3FFFFFFFu);
        return false;
    }
    if(since<62) {
        if(since==3 || since==10)RowManyRays();  // at once, and once the steps have taken them in
        if(since>2)manyMs.Add(lastStepMs);
        return false;
    }
    if(since==62) {
        const double t=Ms();
        for(int i=kMany-1;i>=0;--i)DropBody(many[i]);
        Row("VXPROBE P7 step_p50=%.4f step_p95=%.4f dropped_ms=%.2f",manyMs.At(.5),manyMs.At(.95),Ms()-t);
        return false;
    }
    if(since<70)return false;
    Row("VXPROBE P7 after ours=%d live=%u was=%u",OursLeft(),LiveBodies(),liveBefore);
    return true;
}
void EndP7() noexcept { for(int i=kMany-1;i>=0;--i)DropBody(many[i]);Release(manyShape);manyShape=nullptr; }

// ---- P8: people sent through a hole, and at a wall beside one ----
// The mission sends a squad down each lane 20 s in (voxel_probe_run.py); both walls stand before that.
Wall lanes[2];
constexpr float kLaneX[2]={-30,-55},kLaneZ=20;
struct Walker { const void* who;int lane;float x,z,crossedX;bool close,crossed,late; };
std::vector<Walker> walkers;
void LanesUp() noexcept {
    for(int k=0;k<2;++k) {
        Wall& w=lanes[k];
        if(k){w.holeX0=11;w.holeX1=16;}          // lane 1 runs into the solid part, its hole 3 m to the side
        const bool up=RaiseWall(w,start[0]+kLaneX[k],start[2]+kLaneZ,nullptr,true);
        Row("VXPROBE P8 lane=%d wall=%d hole=%.2f..%.2f z=%.2f",k,up,w.corner[0]+static_cast<float>(w.holeX0)*w.cell,w.corner[0]+static_cast<float>(w.holeX1)*w.cell,w.corner[2]);
    }
}
void Watchers(unsigned tick) {                   // all through the run, twice a second
    if(tick%30 || !api.isA)return;
    for(std::uint32_t i=0,n=BodyCount();i<n;++i) {
        const Byte* const b=BodyAt(i);
        if(!Live(b,i) || (At<std::uint32_t>(b,0x54)&1u))continue;
        const void* const o=OwnerOf(At<std::uint32_t>(b,0x50));
        if(!o || o==player || !api.isA(o,kTdHuman))continue;
        const float* const p=PlaceOf(o);
        const float x=p[0],z=p[2];
        auto it=std::find_if(walkers.begin(),walkers.end(),[&](const Walker& w){return w.who==o;});
        if(it==walkers.end()) {
            const int lane=std::fabs(x-start[0]-kLaneX[0])<12 ? 0 : std::fabs(x-start[0]-kLaneX[1])<12 ? 1 : -1;
            if(lane<0 || walkers.size()>=16)continue;
            walkers.push_back(Walker{o,lane,x,z,0,false,false,z>=lanes[lane].corner[2]+0.25f});
            it=walkers.end()-1;
        }
        if(tick%120==0)Row("VXPROBE P8 path who=%d lane=%d x=%.2f z=%.2f",static_cast<int>(it-walkers.begin()),it->lane,x-start[0]-kLaneX[it->lane],z-lanes[it->lane].corner[2]);
        const float plane=lanes[it->lane].corner[2]+0.25f;
        if(std::fabs(z-plane)<4)it->close=true;
        if(it->z<plane && z>=plane && !it->crossed){it->crossed=true;it->crossedX=it->x+(x-it->x)*(plane-it->z)/std::max(z-it->z,1e-3f);}
        it->x=x;it->z=z;
    }
}
bool P8(unsigned) noexcept {
    int all[2]{},close[2]{},through[2]{},around[2]{},late[2]{};
    for(const Walker& w:walkers) {
        const Wall& l=lanes[w.lane];
        ++all[w.lane];close[w.lane]+=w.close;late[w.lane]+=w.late;
        if(!w.crossed)continue;
        const float x0=l.corner[0]+static_cast<float>(l.holeX0)*l.cell,x1=l.corner[0]+static_cast<float>(l.holeX1)*l.cell;
        const float x=w.crossedX;
        if(x>=x0 && x<=x1)++through[w.lane];
        else if(x<l.corner[0] || x>l.corner[0]+static_cast<float>(l.nx)*l.cell)++around[w.lane];
        else Row("VXPROBE P8 crossed the solid part lane=%d x=%.2f",w.lane,x-l.corner[0]);
    }
    const bool enough=all[0] && all[1] && through[0]+around[0]+late[0]>=all[0] && through[1]+around[1]+late[1]>=all[1];
    if(++since<60*70 && !enough)return false;    // the mission's squads have had 25 s and more after they set off
    for(int k=0;k<2;++k)Row("VXPROBE P8 lane=%d people=%d near=%d through=%d around=%d late=%d",k,all[k],close[k],through[k],around[k],late[k]);
    return true;
}
void EndP8() noexcept { for(Wall& w:lanes)LowerWall(w); }

// ---- The acceptance (docs §11): the same launch-long run on the real runtime, `mode=accept` ----
// Buildings: [0] a block 25 m ahead of the player (its front 14 m ahead), [1] the same ahead of the vehicle: closed boxes with a
// flat front square to the way there. Ten houses 90 m ahead. Rows are VXACC ...; voxel_judge.py ACCEPT has the limits.
constexpr float kBlock[3]={24,18,22};
std::uint32_t failedSum=0,mostWaited=0;double worstCommit=0;double worstTick=0,worstWorker=0;
double plainTick=0,plainCpu=0,takeTick=0,takeCpu=0;       // Totals::plainMs and its like
float worstGpu=-1,worstSoot=-1;
crew::voxel::Totals counted;                     // this tick's: the counters are "since the last call", so one call a tick
void SeeGap() noexcept;
void SeeSoft() noexcept;
void Count() noexcept {
    counted=api.totals();
    SeeGap();SeeSoft();
    failedSum+=counted.failedSurfaces;mostWaited=std::max(mostWaited,counted.mostWaited);worstCommit=std::max(worstCommit,counted.commitMs);
    worstTick=std::max(worstTick,counted.tickMs);worstWorker=std::max(worstWorker,counted.workerMs);
    plainTick=std::max(plainTick,counted.plainMs);plainCpu=std::max(plainCpu,counted.plainCpuMs);takeTick=std::max(takeTick,counted.takeMs);takeCpu=std::max(takeCpu,counted.takeCpuMs);
    worstGpu=std::max(worstGpu,counted.gpuMs+std::max(counted.sootMs,0.0f));worstSoot=std::max(worstSoot,counted.sootMs);
    InterlockedExchange(&gameThread,static_cast<LONG>(GetCurrentThreadId()));
    AcquireSRWLockExclusive(&frameLog.lock);
    LongFrame& f=frameLog.now;
    f.tick=std::max(f.tick,counted.tickMs);f.commit=std::max(f.commit,counted.commitMs);f.moving=std::max(f.moving,static_cast<int>(counted.moving));
    f.was.own+=std::max(counted.plainCpuMs,counted.takeCpuMs);
    frameLog.busy=counted.moving || counted.commitMs>0;
    if(counted.takeMs>0)frameLog.takenTill=Ms()+50;       // what else it costs, the physics' own say, is in the frames right after
    ReleaseSRWLockExclusive(&frameLog.lock);
}
// How much of the machine's processors the game took in a stretch, and the others: shares of all of them.
struct Machine { double all=0,busy=0,mine=0; } machineAt;
double machineMine=-1,machineOthers=-1;
Machine MachineNow() noexcept {
    FILETIME idle{},kernel{},user{},made{},gone{},k{},u{};
    const auto of=[](const FILETIME& f) noexcept { return static_cast<double>((static_cast<std::uint64_t>(f.dwHighDateTime)<<32)|f.dwLowDateTime); };
    if(!GetSystemTimes(&idle,&kernel,&user) || !GetProcessTimes(GetCurrentProcess(),&made,&gone,&k,&u))return {};
    return {of(kernel)+of(user),of(kernel)+of(user)-of(idle),of(k)+of(u)};       // the kernel's has the idle in it
}
// Which other programs had the processors, as two askings some time apart have it: "secs=.. who=name:processors,..".
struct Census { double at=0;std::vector<Had> had; } censusAt;
char othersBefore[260]="-",othersDuring[260]="-";      // from the last stretch's end to this one's beginning, and in it
void TakeCensus(char (&out)[260]) noexcept {
    std::snprintf(out,sizeof(out),"-");
    if(answer.empty())return;
    try {
        Census now;now.at=Ms();
        if(const ULONG got=Processes())now.had=WhatRan(answer.data(),got);
        int used=std::snprintf(out,sizeof(out),"secs=%.1f who=",censusAt.at>0 ? (now.at-censusAt.at)/1000 : 0.0),n=0;
        for(const Share& s:Shares(censusAt.had,now.had,GetCurrentProcessId(),now.at-censusAt.at)) {
            if(n>=8 || s.cores<0.01 || used>static_cast<int>(sizeof(out))-40)break;
            used+=std::snprintf(out+used,sizeof(out)-static_cast<std::size_t>(used),"%s%s:%.2f",n++ ? "," : "",s.name[0] ? s.name : "_",s.cores);
        }
        if(!n)std::snprintf(out+used,sizeof(out)-static_cast<std::size_t>(used),"-");
        censusAt=std::move(now);
    } catch(...) {}
}
// One stretch of frames; `segment` over 0: another of a row of them, and the longest of the row's go on being kept.
void Frames(bool on,int segment=0,bool keep=true) {
    if(on) {
        frameMs.v.clear();
        if(segment==0){InterlockedExchange(&stuckCount,0);latesUsed=0;}
        if(lates.empty()) {
            lates.resize(kMostLate);answer.resize(8u<<20);
            SYSTEM_INFO i;GetSystemInfo(&i);processors=static_cast<int>(i.dwNumberOfProcessors);
        }
        TakeCensus(othersBefore);
        machineAt=MachineNow();
        WatchThreads(true);
        if(api.voxelDrawMs)api.voxelDrawMs();if(api.voxelDrawWallMs)api.voxelDrawWallMs();
    }
    AcquireSRWLockExclusive(&frameLog.lock);
    frameLog.on=on;frameLog.from=0;
    if(on){frameLog.stepFrom=0;frameLog.tookFrom=0;frameLog.since=Ms();frameLog.last={};frameLog.now={};frameLog.own.v.clear();frameLog.segment=segment;frameLog.keep=keep;if(segment==0)for(LongFrame& f:frameLog.longest)f={};}
    ReleaseSRWLockExclusive(&frameLog.lock);
    InterlockedExchange(&framing,on ? 1 : 0);
    if(on)return;
    WatchThreads(false);
    const Machine m=MachineNow();
    const double all=m.all-machineAt.all;
    machineMine=all>0 ? (m.mine-machineAt.mine)/all : -1;machineOthers=all>0 ? (m.busy-machineAt.busy)/all-machineMine : -1;
    TakeCensus(othersDuring);
}
// What the longest frames were made of (voxel_judge.py `ten`).
void RowLong() noexcept {
    std::sort(std::begin(frameLog.longest),std::end(frameLog.longest),[](const LongFrame& a,const LongFrame& b){return a.ms>b.ms;});
    int said=0;
    for(const LongFrame& f:frameLog.longest) {
        if(f.ms<=0)continue;
        const FrameWas& w=f.was;
        char game[48],render[48];
        crew::threadwatch::Reasons(w.at.why,game,sizeof(game));crew::threadwatch::Reasons(w.at.renderWhy,render,sizeof(render));
        const auto& g=w.at.game;const auto& r=w.at.render;
        const Late* const late=f.late>=0 ? &lates[static_cast<std::size_t>(f.late)] : nullptr;
        Row("VXACC long seg=%d ms=%.2f ours=%.2f own=%.2f unsure=%.2f run=%.2f held=%.2f kept=%.2f wait=%.2f unseen=%.2f busy=%d taking=%d gpu=%.3f tick=%.3f commit=%.3f moving=%d game=%.1f,%.1f,%.1f,%.1f,%.1f render=%.1f,%.1f,%.1f,%.1f,%.1f why=%s/%s step=%.2f drawn=%.2f present=%.2f late=%d robbed=%.2f starved=%.2f step_robbed=%.2f full=%.2f idle=%.2f mine=%.2f others=%.2f cores=%d stepped=%.2f",
            f.segment,f.ms,w.Ours(),w.own,w.Unsure(),w.run,w.held,w.kept,w.wait,w.unseen,w.busy,f.taking,std::max(worstGpu,0.0f),f.tick,f.commit,f.moving,g.run,g.ready,g.page,g.lock,g.wait,r.run,r.ready,r.page,r.lock,r.wait,game,render,stepHooked ? f.step : -1.0,f.drawn,f.present,f.late,f.robbed.two,f.robbed.third,f.robbed.step,f.robbed.full,
            f.robbed.ms>0 ? f.robbed.idle/f.robbed.ms : -1.0,f.robbed.ms>0 ? f.robbed.mine/f.robbed.ms : -1.0,f.robbed.ms>0 ? processors-(f.robbed.idle+f.robbed.mine)/f.robbed.ms : -1.0,processors,f.stepped);
        if(!late || said++>=24)continue;
        char who[240]="-";
        std::size_t used=0;
        for(int i=0;i<late->taken.named && used<sizeof(who)-1;++i) {
            const Taken::Of& o=late->taken.most[i];
            const int n=std::snprintf(who+used,sizeof(who)-used,"%s%s:%d@%d",i ? "," : "",o.name[0] ? o.name : "_",o.threads,o.priority);
            used=n<0 ? sizeof(who)-1 : std::min(sizeof(who)-1,used+static_cast<std::size_t>(n));
        }
        Row("VXACC late n=%d age=%.1f asked=%d starved=%d threads=%d,%d ready=%d@%d priority=%ld,%ld who=%s",f.late,late->age,late->asked,late->starvedAt,late->taken.mine,late->taken.others,late->taken.starved,late->taken.highest,late->priority[0],late->priority[1],late->asked ? who : "unasked");
        char calls[360];
        Calls(late->render,calls,sizeof(calls));Row("VXACC late n=%d render=%s",f.late,calls);
        Calls(late->game,calls,sizeof(calls));Row("VXACC late n=%d game=%s",f.late,calls);
    }
    for(int i=0;i<stuckCount;++i) {
        const Stuck& s=stuck[i];
        char lock[64],begins[64],calls[360];
        Place(s.lock,lock,sizeof(lock));Place(s.ownerStart,begins,sizeof(begins));
        Row("VXACC stuck n=%d who=%s lock=%s owner=%lu ours=%d start=%s state=%d why=%d priority=%ld",i,s.game ? "game" : "render",s.lock ? lock : "-",s.owner,s.ours,s.owner ? begins : "-",
            static_cast<int>(s.ownerIs.is),s.ownerIs.why,s.ownerIs.priority);
        Calls(s.stack,calls,sizeof(calls));
        Row("VXACC stuck n=%d waits=%s",i,calls);
        if(s.owner){Calls(s.ownerStack,calls,sizeof(calls));Row("VXACC stuck n=%d owns=%s",i,calls);}
    }
}
// Every body of the building in the world that stands, or that fell: `f(body)`.
template<class F> void EachOf(const Building& b,bool fallen,F&& f) noexcept {
    for(std::uint32_t i=0,m=BodyCount();i<m;++i) {
        const Byte* const x=BodyAt(i);
        if(!Live(x,i))continue;
        const std::uint32_t id=At<std::uint32_t>(x,0x50);
        if(OwnerOf(id)==b.object && api.voxelFallen(id)==fallen && InWorld(id))f(x);
    }
}
// The highest vertex of those; -1e9: it has none. `n`: how many.
float TopOf(const Building& b,bool fallen,int* n=nullptr) noexcept {
    float top=-1e9f;
    int seen=0;
    EachOf(b,fallen,[&](const Byte* x){Extent e;if(ExtentOf(x,&e)){++seen;top=std::max(top,e.high[1]);}});
    if(n)*n=seen;
    return top;
}
// The standing part's face toward the player, as Havok has it: the nearest of 35 rays along +z over somebody's width and height.
float FaceOf(const Building& b,float x0,float x1,float y0,float y1) noexcept {
    float face=1e9f;
    for(int i=0;i<35;++i) {
        const float x=x0+(x1-x0)*static_cast<float>(i%7)/6,y=y0+(y1-y0)*static_cast<float>(i/7)/4,z=b.place[2]-kBlock[2]/2;
        const float a[3]={x,y,z-3},c[3]={x,y,z+3};
        const Hit h=CastBoth(a,c);
        if(h.distance>=0 && OwnerOf(h.body)==b.object && !api.voxelFallen(h.body))face=std::min(face,h.point[2]);
    }
    return face<1e8f ? face : std::numeric_limits<float>::quiet_NaN();
}
bool Ready(const char* what) noexcept {
    if(api.totals && api.voxelRay && api.voxelFallen && api.voxelStands && api.blast && buildings[0].object && buildings[1].object)return true;
    Row("VXACC %s none: runtime=%d blast=%d house=%d block=%d",what,api.totals && api.voxelRay && api.voxelFallen,api.blast!=nullptr,buildings[0].object!=nullptr,buildings[1].object!=nullptr);
    return false;
}
// Everything the game shows the runtime for the first time, each asked by itself (src/voxel_selfcheck.h): before anything is damaged, so
// that one launch says all that is wrong. Its rows are the plugin's own (VXSELF, in EDF6VehicleCrew.log).
bool AccSelf(unsigned t) {
    if(!api.voxelSelfCheck){Row("VXACC self none: not in the map");return true;}
    if(!t) {                                     // the one it takes, with its roof and what is let down on it, in the picture
        const float x=start[0]+kSelfField[0],z=start[2]+kSelfField[1],p[3]={x,GroundAt(x,z),z};
        const float eye[3]={p[0]+16,p[1]+30,p[2]-42},at[3]={p[0],p[1]+10,p[2]};
        Look(eye,at);
    }
    if(!api.voxelSelfCheck(keys[3]))return false;
    Row("VXACC self ticks=%u",t);
    return true;
}
Sample idleTicks;                                // one tick at worst says how busy the machine was, not what a tick takes
bool AccIdle(unsigned t) {
    if(!t){if(!Ready("idle"))return true;Frames(true);worstTick=0;idleTicks.v.clear();return false;}
    idleTicks.Add(counted.tickMs);
    if(t<300)return false;
    if(t==300){Frames(false);return false;}
    if(t<305)return false;
    Row("VXACC idle taken=%u ticks=%zu tick_p50=%.4f tick_p95=%.4f tick_worst=%.4f frame_p50=%.3f frame_p95=%.3f frame_worst=%.3f",counted.taken,idleTicks.v.size(),idleTicks.At(.5),idleTicks.At(.95),worstTick,frameMs.At(.5),frameMs.At(.95),frameMs.At(1));
    return true;
}
// A hole in either roof first: only a damaged building is the runtime's, and it is the runtime's wall that is asked about.
unsigned roofsAt=0;
// The radius of every blast of the acceptance, m. The stock's rule is the runtime's: under 3 m a blast breaks no building of the common
// kind, and little under 6 opens concrete (docs/voxel-havok-re.md "What breaks a building"; what these make of the sample's buildings:
// `voxel_yard_test try`, for what the ground takes off it, 8.5, too). The damage is for whoever is near, and nobody is to die of it.
constexpr float kBlow=10,kBlowDamage=10;
// Both of the acceptance's own two, and only they: the third way's house is taken over too.
unsigned OursNow() noexcept { return api.voxelStands ? static_cast<unsigned>(api.voxelStands(keys[0]))+static_cast<unsigned>(api.voxelStands(keys[1])) : 0u; }
// The takeover, seen from the wall that the roof's hole does not touch: every place of it a ray met before must be met on every tick
// after, the tick of the change and those that follow it above all.
constexpr int kGapRays=140;
struct Gap { float a[3],c[3],was; } gaps[kGapRays];
int gapRays=0,gapMissed=0;unsigned gapTicks=0,gapAfter=0,gapFirst=0;float gapWorst=0;bool gapSaid=false;
unsigned gapAlone=0,gapFrom=0,gapSteps[3]{};int gapLost[3]{};      // looks and what was missed in them: on the tick the stock's bodies went, on the first after it (a tick has the physics' two steps in it), on the second

void AimGap() noexcept {
    for(int i=0;i<kGapRays;++i) {
        const Building& b=buildings[i&1];
        const float z=b.place[2]-kBlock[2]/2;
        Gap g{{b.place[0]+Random(-10,10),b.place[1]+Random(0.6f,10),z-3},{},0};
        g.c[0]=g.a[0];g.c[1]=g.a[1];g.c[2]=z+3;
        const Hit h=CastBoth(g.a,g.c);
        if(h.distance<0 || OwnerOf(h.body)!=b.object)continue;
        g.was=h.distance;gaps[gapRays++]=g;
    }
}
extern int takeoverIs;
void SeeGap() noexcept {
    if(!roofsAt || gapSaid)return;
    ++gapTicks;
    const unsigned alone=OursNow();
    if(alone>=2)++gapAfter;
    if(alone>gapAlone){gapAlone=alone;gapFrom=gapTicks;}
    const int missedBefore=gapMissed;
    for(int i=0;i<gapRays;++i) {
        const Hit h=CastBoth(gaps[i].a,gaps[i].c);
        if(h.distance<0){if(!gapMissed++)gapFirst=gapTicks;}
        else gapWorst=std::max(gapWorst,std::fabs(h.distance-gaps[i].was));
    }
    if(gapAlone!=0 && gapTicks-gapFrom<3){++gapSteps[gapTicks-gapFrom];gapLost[gapTicks-gapFrom]+=gapMissed-missedBefore;}
    if(gapAfter<10 && takeoverIs>=0)return;      // until they are taken over, or it is said that they will not be
    gapSaid=true;
    Row("VXACC gap rays=%d ticks=%u after=%u missed=%d first=%u moved=%.3f step0=%d step1=%d step2=%d seen=%u,%u,%u",gapRays,gapTicks,gapAfter,gapMissed,gapFirst,gapWorst,
        gapLost[0],gapLost[1],gapLost[2],gapSteps[0],gapSteps[1],gapSteps[2]);
}
// The blocks that have come down but are still on the falling ones' layer: whether somebody stands in one while it is, and whether
// anybody did when it became a wall. In it: a line across his place, 0.1 m off its sides, meets it.
struct SoftBlock { std::uint32_t id;bool held; } softs[64];
int softCount=0,softHeld=0,turnedFree=0,turnedInside=0;unsigned heldTicks=0;
bool InBody(std::uint32_t id,const Extent& e) noexcept {
    for(int i=0;i<18;++i) {
        const float up=e.low[1]+0.3f+(e.high[1]-e.low[1]-0.4f)*static_cast<float>(i%3)/2,across=0.1f+0.4f*static_cast<float>(i/3%3);
        const int along=i<9 ? 0 : 2,other=2-along;
        float a[3]={0,up,0},c[3]={0,up,0};
        a[along]=e.low[along]+0.1f;c[along]=e.high[along]-0.1f;
        a[other]=c[other]=e.low[other]+(e.high[other]-e.low[other])*across;
        if(CastBoth(a,c).body==id || CastBoth(c,a).body==id)return true;
    }
    return false;
}
bool SomebodyIn(std::uint32_t id) noexcept {
    if(player) {
        const float* const p=PlaceOf(player);
        Extent e;
        for(int k=0;k<3;++k){e.low[k]=p[k]+(k==1 ? 0.0f : -0.35f);e.high[k]=p[k]+(k==1 ? 1.7f : 0.35f);}
        if(InBody(id,e))return true;
    }
    Extent all;
    for(int i=0;i<car.n;++i)if(const Byte* const b=StillThere(car.ids[i])){Extent e;if(ExtentOf(b,&e))all.Add(e);}
    return all.Any() && InBody(id,all);
}
void SeeSoft() noexcept {
    for(int i=softCount-1;i>=0;--i) {
        const Byte* const b=StillThere(softs[i].id);
        const bool there=b && (At<std::uint32_t>(b,0x54)&kIsStatic);
        if(there && (FilterOf(b)&31u)==crew::voxel::kFallenLayer) {
            if(SomebodyIn(softs[i].id)){++heldTicks;if(!softs[i].held){softs[i].held=true;++softHeld;}}
            continue;
        }
        if(there)++(SomebodyIn(softs[i].id) ? turnedInside : turnedFree);
        softs[i]=softs[--softCount];
    }
    for(std::uint32_t i=0,m=BodyCount();i<m && softCount<static_cast<int>(std::size(softs));++i) {
        const Byte* const b=BodyAt(i);
        if(!Live(b,i) || !(At<std::uint32_t>(b,0x54)&kIsStatic) || (FilterOf(b)&31u)!=crew::voxel::kFallenLayer)continue;
        const std::uint32_t id=At<std::uint32_t>(b,0x50);
        if(!api.voxelFallen(id))continue;
        bool known=false;
        for(int k=0;k<softCount;++k)known|=softs[k].id==id;
        if(!known)softs[softCount++]=SoftBlock{id,false};
    }
}
// Nothing after the first damage can be asked of a building that is still the stock's: a takeover that does not come, or a front that
// is not there to be met, ends the launch at once, and says which (voxel_judge.py `takeover`).
// The plugin's own count of every stage from the hit to the building taken over, beside what was sent from here.
void RowHeard() noexcept {
    char said[640]="none";
    if(api.voxelHeard)api.voxelHeard(said,static_cast<int>(sizeof(said)));
    Row("VXACC heard sent=%u %s",blastsSent,said);
}
// The damage of the game's own, told straight to the building (its object's slot 13, what every bullet, wheel and script ends in):
// 5000 of it where `at` is, from nobody. `met`: the body that was hit.
bool Tell(const Building& b,const float* at,std::uint32_t met) noexcept {
    if(!b.object || !Numbers("tell",at,3))return false;
    alignas(16) Byte info[0x90]{},contact[0x30]{};
    std::memcpy(contact,at,12);Put(contact,0x20,met);
    std::memcpy(info+0x30,at,12);Put(info,0x50,5000.0f);Put(info,0x60,std::uint16_t{1});
    Put(info,0x78,static_cast<const void*>(contact));Put(info,0x88,std::uint64_t{1});
    const auto* const slots=At<const std::uintptr_t*>(b.object);
    reinterpret_cast<HitFn>(slots[13])(b.object,info,nullptr,nullptr);
    return true;
}
// Three ways to a building, one each: a round of the game's own, a blast, and the damage told to it. What does not come through is
// said by itself (voxel_judge.py `way`), and one that does then opens the building the other could not.
enum Way { kByBlast,kByRound,kByDamage,kWays };
constexpr const char* kWayNames[kWays]={"blast","round","damage"};
constexpr int kWayAt[kWays]={kSmall,kTall,kWay};
constexpr unsigned kWayTicks=60*10;
int wayIs[kWays]{};                              // 0 not yet, 1 it came through, -1 it did not
bool RoofOf(const Building& b,Hit* out) noexcept {      // from above: where its roof is, and not where one was thought to be
    const float a[3]={b.place[0]+1,b.place[1]+kBlock[1]+20,b.place[2]+1},c[3]={a[0],b.place[1],a[2]};
    *out=CastBoth(a,c);
    return b.object && out->distance>=0 && OwnerOf(out->body)==b.object;
}
bool HitBy(int way,const Building& b,const Hit& h) noexcept {
    if(way==kByBlast)return api.blast(player,h.point,kBlow,kBlowDamage);
    if(way==kByDamage)return Tell(b,h.point,h.body);
    if(!api.fire || !api.aim)return false;
    alignas(16) float m[16];
    const float from[3]={h.point[0]-0.3f,h.point[1]+3,h.point[2]-0.3f},down[3]={0.3f,-3,0.3f};
    api.aim(from,down,m);
    crew::edf41c::Bullet r;
    r.factory=L"SolidBullet01";r.speed=1;r.life=60;r.damage=5000;r.size=0.1f;
    void* made=nullptr;
    if(!api.fire(player,m,r,&made) || !made)return false;
    // What a weapon that breaks buildings has said of its rounds: the damage info's flags, at +0x60 of the bullet's own (+0x870).
    Put(made,0x8D0,static_cast<std::uint16_t>(At<std::uint16_t>(made,0x8D0)|1u));
    return true;
}
int takeoverIs=0;                                // 0 not yet, 1 the runtime has both, -1 it has not and nothing more is asked
void NoTakeover(const char* why,float at) noexcept {
    if(takeoverIs<0)return;
    takeoverIs=-1;
    Row("VXACC takeover ok=0 why=%s at=%g alone=%u taken=%u ticks=%u",why,at,counted.alone,counted.taken,roofsAt ? ticks-roofsAt : 0u);
    RowHeard();
}
bool TakenOver() noexcept {
    if(takeoverIs!=0)return takeoverIs>0;
    if(!roofsAt) {
        AimGap();
        roofsAt=ticks;
        for(int w=0;w<kWays;++w) {
            const int k=kWayAt[w];
            const float* const p=buildings[k].place;
            Hit h;
            const bool roof=RoofOf(buildings[k],&h);
            if(!roof && k<2){NoTakeover("no-roof",static_cast<float>(k));return false;}
            Row("VXACC roof building=%d there=%d at=%.2f,%.2f,%.2f",k,roof,h.point[0]-p[0],h.point[1]-p[1],h.point[2]-p[2]);
            if(roof && HitBy(w,buildings[k],h))continue;
            wayIs[w]=-1;
            Row("VXACC way name=%s ok=0 why=%s building=%d",kWayNames[w],roof ? "not-sent" : "no-roof",k);
        }
        return false;
    }
    bool open=false;
    int works=-1;
    for(int w=0;w<kWays;++w) {
        if(!wayIs[w] && (api.voxelStands(keys[kWayAt[w]==kWay ? 4 : kWayAt[w]]) || ticks-roofsAt>=kWayTicks)) {
            wayIs[w]=ticks-roofsAt<kWayTicks ? 1 : -1;
            Row("VXACC way name=%s ok=%d why=%s building=%d ticks=%u",kWayNames[w],wayIs[w]>0,wayIs[w]>0 ? "none" : "never",kWayAt[w],ticks-roofsAt);
        }
        open|=!wayIs[w];
        if(wayIs[w]>0 && works<0)works=w;
    }
    if(OursNow()<2) {
        if(open)return false;
        if(works<0 || ticks-roofsAt>2*kWayTicks+60){NoTakeover("never",static_cast<float>(ticks-roofsAt)/60);return false;}
        static bool again=false;                 // by the way that came through, those that another did not open
        if(!again)for(int k=0;k<2;++k) {
            Hit h;
            if(!api.voxelStands(keys[k]) && RoofOf(buildings[k],&h))Row("VXACC way again=%s building=%d sent=%d",kWayNames[works],k,HitBy(works,buildings[k],h));
        }
        again=true;
        return false;
    }
    if(open)return false;                        // the third one's answer too, before anything else is asked
    for(int k=0;k<2;++k) {
        const Building& b=buildings[k];
        if(!std::isfinite(FaceOf(b,b.place[0]-8,b.place[0]+8,b.place[1]+0.6f,b.place[1]+3))){NoTakeover("no-front",static_cast<float>(k));return false;}
    }
    takeoverIs=1;
    Row("VXACC takeover ok=1 alone=%u ticks=%u",counted.alone,ticks-roofsAt);
    RowHeard();
    return true;
}
// Straight ahead at one height and width, the grids say whether the wall is open 5 m deep.
bool OpenAhead(const Building& b,crew::voxel::BuildingKey key,float x0,float x1,float y0,float y1) noexcept {
    for(int i=0;i<9;++i) {
        const float x=x0+(x1-x0)*static_cast<float>(i%3)/2-b.place[0],y=y0+(y1-y0)*static_cast<float>(i/3)/2-b.place[1];
        const float a[3]={x,y,-kBlock[2]/2-2},c[3]={x,y,-kBlock[2]/2+3};
        float d=0;
        if(api.voxelRay(key,a,c,&d))return false;
    }
    return true;
}
// How deep the wall there is, m from its face: from inside back out, by the grids, over somebody's width and height; the deepest of
// nine. Something solid 3 m in counts as wall, so that a doubt asks for more way, never for less.
constexpr float kInside=3;
float DeepOf(const Building& b,crew::voxel::BuildingKey key,float x0,float x1,float y0,float y1) noexcept {
    float deep=0;
    for(int i=0;i<9;++i) {
        const float x=x0+(x1-x0)*static_cast<float>(i%3)/2-b.place[0],y=y0+(y1-y0)*static_cast<float>(i/3)/2-b.place[1];
        const float a[3]={x,y,-kBlock[2]/2+kInside},c[3]={x,y,-kBlock[2]/2-1};
        float d=0;
        deep=std::max(deep,api.voxelRay(key,a,c,&d) ? kInside-d : kInside);
    }
    return deep;
}
// Whether somebody of this width and height may get `past` m past the front: the grids are open and no fallen block lies there. What
// else stops them, a standing body the grids do not have, is just what is looked for.
bool WayFree(const Building& b,crew::voxel::BuildingKey key,const Extent& e,float past) noexcept {
    for(int i=0;i<15;++i) {
        const float x=e.low[0]+(e.high[0]-e.low[0])*static_cast<float>(i%3)/2,y=e.low[1]+0.35f+(e.high[1]-e.low[1]-0.35f)*static_cast<float>(i/3)/4,z=b.place[2]-kBlock[2]/2;
        const float a[3]={x-b.place[0],y-b.place[1],-kBlock[2]/2-2},c[3]={a[0],a[1],-kBlock[2]/2+past};
        float d=0;
        if(api.voxelRay(key,a,c,&d))return false;
        const float from[3]={x,y,z-2},to[3]={x,y,z+past};
        const Hit h=CastBoth(from,to);
        if(h.distance>=0 && api.voxelFallen(h.body))return false;
    }
    return true;
}
float Length(const Extent& e) noexcept { return e.high[2]-e.low[2]; }
float personFace=0,carFace=0,personDeep=0,carDeep=0,personHole[3]{};
// The middle of a room behind the first block's front (its walls lie at its middle and 6 m to either side), 13 m before it.
constexpr float kPersonX=2.5f;
unsigned personAt=0;
void PersonBack(const Building& b) noexcept {
    const float x=b.place[0]+kPersonX,z=b.place[2]-kBlock[2]/2-13,at[3]={x,GroundAt(x,z)+0.1f,z};
    if(api.warp)api.warp(player,at);
}
// The person at the first block's whole wall; back out of the blast; through the hole made there.
bool AccPerson(unsigned) {
    const Building& b=buildings[0];
    const float* const me=PlaceOf(player);
    ++since;
    if(phase==0) {
        if(since==1){if(!Ready("person"))return true;LookAway();personAt=0;}
        if(!TakenOver())return false;
        if(!personAt){PersonBack(b);personAt=since;}
        if(since<personAt+60)return false;
        personFace=FaceOf(b,me[0]-0.35f,me[0]+0.35f,me[1]+0.3f,me[1]+1.6f);
        personDeep=DeepOf(b,keys[0],me[0]-0.35f,me[0]+0.35f,me[1]+0.3f,me[1]+1.6f);
        if(!std::isfinite(personFace)){NoTakeover("no-front-before-the-person",me[0]-b.place[0]);return true;}
        person.Take(player);holdKey('W',true);
        Next();return false;
    }
    const bool seen=person.See(player);
    if(!seen && phase>1){Row("VXACC person lost");return true;}
    if(phase==1) {
        if(!person.press.Over(personFace) && since<420)return false;
        holdKey('W',false);
        Row("VXACC person wall=whole walked=%.2f origin=%.3f into=%.3f taken=%u parts=%d",person.Moved(player),person.origin-personFace,person.Edge()-personFace,counted.taken,
            person.Parts());
        const float at[3]={me[0],me[1]+1.5f,personFace};
        std::memcpy(personHole,at,sizeof(at));
        PersonBack(b);
        Next();
    } else if(phase==2) {
        if(since<30)return false;
        api.blast(player,personHole,kBlow,kBlowDamage);
        Next();
    } else if(phase==3) {
        if(since==60)PersonBack(b);              // where its wave has moved him to is no matter
        if(since<360 && !(since>120 && OpenAhead(b,keys[0],me[0]-0.4f,me[0]+0.4f,me[1]+0.4f,me[1]+1.8f)))return false;
        holdKey('W',true);
        Next();
    } else {
        const float trail=person.now.low[2]-personFace;
        const bool passed=trail>personDeep;      // all of them, not a foot in the hole
        if(since<480 && !passed)return false;
        holdKey('W',false);
        Row("VXACC person wall=holed passed=%d trail=%.3f deep=%.3f clear=%d ticks=%u",passed,trail,personDeep,WayFree(b,keys[0],person.now,personDeep+Length(person.now)+0.3f),since);
        return true;
    }
    return false;
}
void EndPerson() noexcept { holdKey('W',false); }
// The control of the vehicle at a wall: the second block while it is the stock's own, the same vehicle, the same line, the same push.
// What gets into that wall gets into the game's walls; ours may let no more of it in.
// The vehicle at a wall as often as this, each time as far as it gets, then let go for a second, then back: one ram says little of what a
// gun on a hinge does. Held at 7 m/s every tick, which no engine does: it goes further in than it could be driven, into the stock's wall as
// into ours, so the stock's is the measure. What stays in once nothing drives it is the wall's own answer.
struct Rams {
    static constexpr int kTries=3;
    int done=0,stage=0;unsigned t=0;float face=0,back=0,into=-1e9f,rest=-1e9f,stay=-1e9f,stayRest=-1e9f,origin=-1e9f,moved=0;
    void Begin(float face_) noexcept { *this=Rams{};face=face_;back=car.body.high[2]; }
    bool Step(const char* at) noexcept {       // every tick; true: over
        const bool seen=car.See(vehicle);
        ++t;
        if(stage==0) {
            Push(vehicle,7,true);
            if(!car.press.Over(face) && t<420)return false;
            moved=std::max(moved,car.Moved(vehicle));origin=std::max(origin,car.origin-face);
            stage=1;t=0;
            return false;
        }
        if(stage==1) {
            if(t<60)return false;
            float others=-1e9f;
            for(int i=0;i<car.n;++i)if(const Byte* const b=i==car.hull ? nullptr : StillThere(car.ids[i])){Extent e;if(Pushed::Near(b,vehicle) && ExtentOf(b,&e))others=std::max(others,e.high[2]);}
            const float in=car.Edge()-face,more=car.Rest()-face,left=seen ? car.body.high[2]-face : -1e9f;
            Row("VXACC ram wall=%s try=%d into=%.3f rest=%.3f stay=%.3f stay_rest=%.3f yaw=%.1f parts=%d",at,done,in,more,left,others-face,car.Yaw(),car.Parts());
            car.RowParts(at,face);
            if(std::isfinite(in))into=std::max(into,in);
            rest=std::max(rest,more);stay=std::max(stay,left);stayRest=std::max(stayRest,others-face);
            stage=2;t=0;
            return false;
        }
        Push(vehicle,seen && car.body.high[2]>back ? -7.0f : 0.0f,true);
        if(t<60 || (t<420 && seen && car.body.high[2]>back))return false;
        if(++done==kTries)return true;
        car.Take(vehicle,true);
        stage=0;t=0;
        return false;
    }
} rams;
bool AccStock(unsigned) {
    const Building& b=buildings[1];
    static float face=0;
    ++since;
    if(phase==0) {
        if(since==1){if(!Ready("stock"))return true;LookAway();vehicle=FindVehicle();}
        if(!vehicle || !api.setVelocity){Row("VXACC stock none");return true;}
        car.Take(vehicle,true);
        if(!car.See(vehicle) || car.hull<0){Row("VXACC stock none of its parts meets a wall");return true;}
        const float ground=GroundAt(b.place[0],car.now.high[2]+3);
        face=FaceOf(b,car.now.low[0],car.now.high[0],ground+0.4f,ground+2.2f);
        if(!std::isfinite(face)){Row("VXACC stock no front");return true;}
        rams.Begin(face);
        Next();return false;
    }
    if(!rams.Step("stock"))return false;
    Row("VXACC stock moved=%.2f origin=%.3f into=%.3f rest=%.3f stay=%.3f stay_rest=%.3f tries=%d parts=%d ours=%d",rams.moved,rams.origin,rams.into,rams.rest,rams.stay,rams.stayRest,rams.done,car.Parts(),
        api.voxelStands(keys[1]));
    return true;
}
// A line at the block's front, 1000 of them: Havok's answer and the grids'. Both what stands and what fell belong to the building;
// the grids asked are the standing part's, so a ray that a fallen one stops is told by its layer and is not theirs to answer.
// Half of them at the hole, about `holeX`: spread over the whole front too few go through it to say anything of it.
// They end in the middle of a cell. A line that ends in a wall's very face, which cells have every half metre, may be said to touch it or
// not, and Havok and the grid round it each its own way (round 15: 6.060 of 6.060 m); so may one that runs in the plane between two (RowSeams).
void RowGridRays(const Building& b,crew::voxel::BuildingKey key,const char* when,float holeX) {
    int all=0,open=0,same=0,fallen=0,other=0,wrong=0;
    Sample apart;
    for(int i=0;i<1000;++i) {
        const bool at=i&1;
        const float x=at ? holeX+Random(-2.2f,2.2f) : Random(-10.5f,10.5f),y=at ? Random(0.6f,4.5f) : Random(0.6f,11);
        const float a[3]={b.place[0]+x,b.place[1]+y,b.place[2]-kBlock[2]/2-2},c[3]={a[0]+Random(-1,1),a[1]+Random(-0.4f,0.4f),a[2]+6.25f};
        const float ga[3]={a[0]-b.place[0],a[1]-b.place[1],a[2]-b.place[2]},gc[3]={c[0]-b.place[0],c[1]-b.place[1],c[2]-b.place[2]};
        float grid=-1;
        const bool solid=api.voxelRay(key,ga,gc,&grid);
        const Hit h=CastBoth(a,c);
        if(h.distance>=0 && api.voxelFallen(h.body)){++fallen;continue;}
        if(h.distance>=0 && OwnerOf(h.body)!=b.object){++other;continue;}
        ++all;
        if(!solid)++open;
        if(solid==(h.distance>=0))++same;
        else if(++wrong<=8)Row("VXACC ray when=%s i=%d grid=%.5f havok=%.5f long=%.5f body=%x at=%.4f,%.4f,%.4f from=%.5f,%.5f,%.5f to=%.5f,%.5f,%.5f",when,i,solid ? grid : -1.0f,h.distance,Apart(a,c),h.distance>=0 ? h.body : kNone,
            h.point[0]-b.place[0],h.point[1]-b.place[1],h.point[2]-b.place[2],ga[0],ga[1],ga[2],gc[0],gc[1],gc[2]);
        if(solid && h.distance>=0)apart.Add(std::fabs(grid-h.distance));
    }
    Row("VXACC rays when=%s all=%d open=%d same=%d fallen=%d other=%d apart_p99=%.4f apart_worst=%.4f",when,all,open,same,fallen,other,apart.At(.99),apart.At(1));
}
constexpr float kLedgeX=8.75f;                   // the middle of the second block's right room
constexpr float kBayX=8.5f,kBayHalf=2.75f;       // the piece of it that comes down whole and lies there, somebody beside it (voxel_yard_test try)
constexpr float kStandBy=0.6f;                   // m from it: near enough to keep it whole, far enough not to be hit by it
// Along the planes in which the collision's boxes meet (every half metre of the front), on them and a hair beside: a wall has no slit there.
void RowSeams(const Building& b,crew::voxel::BuildingKey key) {
    constexpr float kBeside[4]={0,1e-4f,1e-3f,1e-2f};
    for(const float beside:kBeside) {
        int all=0,met=0;
        for(int i=0;i<400;++i) {
            const float x=(i&1 ? 0.5f*std::floor(Random(-20,20)) : Random(-10,10))+(i&1 ? beside : 0),y=(i&1 ? Random(1,11) : 0.5f*std::floor(Random(2,22)))+(i&1 ? 0 : beside);
            const float ga[3]={x,y,-kBlock[2]/2-2},gc[3]={x,y,-kBlock[2]/2+1};
            float d=0;
            bool whole=true;                     // wall all round it: not at the edge of the hole
            for(int c=0;c<4 && whole;++c) {
                const float sa[3]={x+(c&1 ? 0.2f : -0.2f),y+(c&2 ? 0.2f : -0.2f),ga[2]},sc[3]={sa[0],sa[1],gc[2]};
                whole=api.voxelRay(key,sa,sc,&d);
            }
            if(!whole)continue;
            const float a[3]={b.place[0]+x,b.place[1]+y,b.place[2]+ga[2]},c[3]={a[0],a[1],b.place[2]+gc[2]};
            const Hit h=CastBoth(a,c);
            ++all;met+=h.distance>=0;
        }
        Row("VXACC seams beside=%.4f all=%d met=%d",beside,all,met);
    }
}
// The vehicle at the second block's whole wall; back out of the blast; what falls there, watched every tick until it lies.
float blockTop=0,highest=0;int seenFalling=0;unsigned quietAt=0;
// Another block let go over one that has come to rest: it must lie on it. While a building's blocks fall they share a group and
// do not meet; one at rest has left that group (docs §7), or the next would fall through it.
constexpr float kPutSize=0.3f,kPutOver=1,kLetGo=0.1f;      // let go this far over a place: what comes down a metre onto a slope is thrown off it
constexpr Box kPut{{-kPutSize/2,-kPutSize/2,-kPutSize/2},{kPutSize/2,kPutSize/2,kPutSize/2}};
Body put;void* putShape=nullptr;PutDown putDown;float putAt[3]{};
int liesThere=0;bool putTried=false;
std::uint32_t movingFilter=0;                    // of this building's blocks while they fell; 0: none was seen
// Where something was let go already and slid off: another place then.
struct Been {
    float at[3][2]{};int n=0;
    bool Beside(float x,float z) const noexcept { for(int i=0;i<n;++i)if(std::hypot(at[i][0]-x,at[i][1]-z)<0.6f)return true;return false; }
    bool Add(const float* p) noexcept { if(n>=2)return false;at[n][0]=p[0];at[n++][1]=p[2];return true; }     // false: that was the third
} been;
bool Free(const float* over,float need) noexcept {      // so much room over a place
    const float a[3]={over[0],over[1]+0.05f,over[2]},b[3]={over[0],over[1]+need,over[2]};
    return CastBoth(a,b).distance<0;
}
// What is met first under a point, but for the body `but`.
Hit Under(float x,float from,float z,float to,std::uint32_t but) noexcept {
    Hit h;
    for(int i=0;i<kThroughMost && from>to;++i) {
        const float a[3]={x,from,z},b[3]={x,to,z};
        h=CastBoth(a,b);
        if(h.distance<0 || h.body!=but)return h;
        from=std::min(from,h.point[1])-0.05f;
    }
    return Hit{};
}
// How high what `body` stands on is under it, the nearest of a net of places: near nought, or nothing holds it. -1: nothing told.
float HangsOver(const Byte* body) noexcept {
    Extent e;
    if(!ExtentOf(body,&e))return -1;
    const std::uint32_t id=At<std::uint32_t>(body,0x50);
    float least=1e9f;
    constexpr int kNet=17;
    for(int i=0;i<kNet*kNet;++i) {
        const float x=e.low[0]+(e.high[0]-e.low[0])*(static_cast<float>(i%kNet)+0.5f)/kNet,z=e.low[2]+(e.high[2]-e.low[2])*(static_cast<float>(i/kNet)+0.5f)/kNet;
        float from=e.low[1]-0.5f,bottom=1e9f;    // its underside, from below
        for(int n=0;n<kThroughMost && from<e.high[1];++n) {
            const float a[3]={x,from,z},b[3]={x,e.high[1]+0.1f,z};
            const Hit h=CastBoth(a,b);
            if(h.distance<0)break;
            if(h.body==id){bottom=h.point[1];break;}
            from=std::max(from,h.point[1])+0.05f;
        }
        if(bottom>1e8f)continue;
        float holds=GroundUnder(x,bottom+0.3f,z);
        const Hit h=Under(x,bottom+0.3f,z,e.low[1]-3,id);
        if(h.distance>=0)holds=std::max(holds,h.point[1]);
        least=std::min(least,std::max(bottom-holds,0.0f));
    }
    return least>1e8f ? -1.0f : std::min(least,99.0f);
}
// One tick of what was put down, a body or a man: how far his underside is over what of the building's own is under it now, but the ground.
template<class Ours> void SeeOver(const TurnedBox& box,float low,std::uint32_t but,Ours&& ours) noexcept {
    const float over=GapUnder(box,[&](float px,float from,float pz,float* y) {
        const Hit h=Under(px,from,pz,low-3,but);
        *y=h.point[1];
        return h.distance>=0 && ours(h.body);
    });
    putDown.See(low,std::hypot(box.middle[0]-putAt[0],box.middle[2]-putAt[2]),over);
}
template<class Ours> void SeePut(const Byte* x,Ours&& ours) noexcept {
    Extent e;
    if(!ExtentOf(x,&e))return;
    Extent box;
    box.Add(kPut.low,kPut.high);
    SeeOver(Turn(box,reinterpret_cast<const float*>(x)),e.low[1],put.id,ours);
}
// A box of one that falls, or on whose layer `filter` says, let go over the place.
void EndBlock() noexcept { DropBody(put);Release(putShape);putShape=nullptr; }
void LetGo(const float* at,std::uint32_t filter) noexcept {
    EndBlock();
    const float from[3]={at[0],at[1]+kLetGo+kPutSize/2,at[2]};
    putShape=MakeShape(&kPut,1);
    if(putShape)put=MakeBody(putShape,from,kDynamic,filter,nullptr);
}
void Aim(const float* at) noexcept { putDown=PutDown{};putDown.surface=at[1];std::memcpy(putAt,at,12); }
float Within9(float v) noexcept { return std::clamp(v,-9.0f,9.0f); }
// A place of `body` further over the ground than anything may sink in, with `need` m of room over it, none it has been put on yet
// (voxel_probe_logic.h FindSpot). `over`: how high the highest one level enough is, whether it will do or not.
bool SpotOn(const Byte* body,float need,Spot* at,float* over,float most,SpotSeen* seen) noexcept {
    Extent e;
    if(!ExtentOf(body,&e))return false;
    const std::uint32_t id=At<std::uint32_t>(body,0x50);
    return FindSpot(e,kPutSize,most,PutDown::kUnder+0.1f,[&](float x,float from,float z,float to,float* y) {
        const float a[3]={x,from,z},c[3]={x,to,z};
        const Hit h=CastBoth(a,c);
        *y=h.point[1];
        return h.distance>=0 && h.body==id;
    },GroundUnder,[&](const float* top) { return !been.Beside(top[0],top[2]) && Free(top,need); },at,over,seen);
}
// Straight down, as on a rail: what is asked is whether the block bears it, and that a slope answers as well as a level place. Let go
// alone it slides off anything steeper than masonry lies on, and how a block comes to lie is nobody's to choose (vxrun20: no place of it was level).
void Guide() noexcept {
    const Byte* const m=MotionOf(put.id);
    if(!m)return;
    const float down[3]={0,At<float>(m,0x64),0};
    if(std::hypot(At<float>(m,0x60),At<float>(m,0x68))>1e-4f)SetSpeed(put.id,down);
}
// Every tick; true: over, and said. Three places at most: of one it slid off nothing is learned.
bool Settled(const Building& b,unsigned t) noexcept {
    static unsigned putSince=0,from=0;
    static float over=-1,hangs=-1;
    static SpotSeen seen;                        // of the blocks looked at last: why there was no place
    if(t==1){seen=SpotSeen{};over=hangs=-1;putTried=false;putDown=PutDown{};putSince=0;been=Been{};from=0;}
    if(!putTried && t<=from+121 && t%10==1) {    // what has just come down may still be put straight: looked at again for two seconds
        liesThere=0;
        Spot at;
        seen=SpotSeen{};
        EachOf(b,true,[&](const Byte* x) {
            if(!(At<std::uint32_t>(x,0x54)&kIsStatic))return;
            ++liesThere;
            if(movingFilter && !putTried && SpotOn(x,kPutSize+0.2f,&at,&over,kPutSize,&seen)){putTried=true;hangs=HangsOver(x);}
        });
        if(putTried){Aim(at.at);putDown.surface=at.low;LetGo(at.at,movingFilter);putSince=t;}
    }
    if(!putTried && t<=from+121)return false;
    const Byte* const x=put.p ? StillThere(put.id) : nullptr;
    if(x)SeePut(x,[&](std::uint32_t id) { return OwnerOf(id)==b.object && api.voxelFallen(id); });
    if(x && !putDown.Over() && t<putSince+180){Guide();return false;}
    Row("VXACC settled lying=%d tried=%d on=%d through=%d off=%d lies=%u seen=%u aside=%.2f surface=%.3f lowest=%.3f over=%.3f gap=%.3f hangs=%.3f met=%d level=%d high=%d",liesThere,putTried && put.p,putDown.On(),putDown.through,
        putDown.off,putDown.lies,putDown.seen,putDown.aside,putDown.surface,putDown.seen ? putDown.lowest : -1.0f,putTried ? putAt[1]-GroundUnder(putAt[0],putAt[1]+0.5f,putAt[2]) : over,Within9(putDown.gap),
        hangs,seen.met,seen.level,seen.high);
    if(putDown.off && been.Add(putAt)){EndBlock();putTried=false;from=t;return false;}
    return true;
}
// A saw at work on a building's front (voxel_probe_logic.h), two rounds a tick: what is told to the building names a body of it, so one
// is looked for anew each time (a cut makes the chunk's body anew).
Saw saw;int sawn=0;
bool Sawing(const Building& b) noexcept {
    if(sawn>=saw.n)return false;
    std::uint32_t body=kNone;
    EachOf(b,false,[&](const Byte* x){if(body==kNone)body=At<std::uint32_t>(x,0x50);});
    if(body==kNone){Row("VXACC saw stopped at=%d of=%d: nothing of it stands",sawn,saw.n);sawn=saw.n;return false;}
    for(int i=0;i<2 && sawn<saw.n;++i,++sawn) {
        const float at[3]={b.place[0]+saw.at[sawn][0],b.place[1]+saw.at[sawn][1],b.place[2]+saw.at[sawn][2]};
        Tell(b,at,body);
    }
    if(sawn>=saw.n)Row("VXACC saw done of=%d",saw.n);
    return true;
}
bool AccBlock(unsigned) {
    const Building& b=buildings[1];
    ++since;
    if(phase==0) {
        if(since==1){if(!Ready("vehicle"))return true;vehicle=FindVehicle();}
        if(!vehicle || !api.targetOf || !api.setVelocity){Row("VXACC vehicle none");return true;}
        if(!TakenOver())return false;
        car.Take(vehicle,true);
        if(!car.See(vehicle)){Row("VXACC vehicle none of its parts meets a wall");return true;}
        const float ground=GroundAt(b.place[0],car.now.high[2]+3);
        carFace=FaceOf(b,car.now.low[0],car.now.high[0],ground+0.4f,ground+2.2f);
        carDeep=DeepOf(b,keys[1],car.now.low[0],car.now.high[0],ground+0.4f,ground+2.2f);
        if(!std::isfinite(carFace)){NoTakeover("no-front-before-the-vehicle",(car.now.low[0]+car.now.high[0])/2-b.place[0]);return true;}
        rams.Begin(carFace);
        Next();return false;
    }
    if(phase==3) {
        if(since<60)return false;                // the hole under it first
        if(api.warp && since%15==0) {            // whoever stands beside what comes down keeps it whole: with nobody near it goes to rubble
            const float x=b.place[0]+kBayX,z=b.place[2]-kBlock[2]/2-kStandBy,by[3]={x,GroundAt(x,z-1)+0.1f,z};
            if(std::hypot(PlaceOf(player)[0]-x,PlaceOf(player)[2]-z)>0.15f)api.warp(player,by);
        }
        if(since<90)return false;
        Sawing(b);
        int n=0;
        highest=std::max(highest,TopOf(b,true,&n));seenFalling=std::max(seenFalling,n);
        Blocks mine;                             // this building's: the person's, blown at meanwhile, has some of its own
        EachOf(b,true,[&](const Byte* x){const std::uint32_t f=At<std::uint32_t>(x,0x54);mine.See(f);if(!(f&kIsStatic))movingFilter=FilterOf(x);});
        quietAt=mine.moving ? 0 : quietAt+1;
        if(since<900 && !(since>150 && seenFalling && quietAt>=60))return false;
        PersonBack(buildings[0]);                // from it again, or it does not become a wall
        Row("VXACC fall rise=%.4f moving=%d lying=%d elsewhere=%d ticks=%u taken=%u seen=%d",highest<-1e8f ? -999.0f : highest-blockTop,mine.moving,mine.lying,
            static_cast<int>(counted.moving)-mine.moving,since,counted.taken,seenFalling);
        RowGridRays(b,keys[1],"fresh",kLedgeX);RowSeams(b,keys[1]);
        Next();return false;
    }
    if(phase==4)return Settled(b,since);
    if(phase==1) {
        if(!rams.Step("ours"))return false;
        Row("VXACC vehicle wall=whole moved=%.2f origin=%.3f into=%.3f rest=%.3f stay=%.3f stay_rest=%.3f tries=%d taken=%u parts=%d",rams.moved,rams.origin,rams.into,rams.rest,rams.stay,rams.stayRest,
            rams.done,counted.taken,car.Parts());
        Next();return false;
    }
    const bool seen=car.See(vehicle);
    Push(vehicle,-7,true);                            // out of the blast, and out of the bullets' line after it
    if(seen && car.now.high[2]>carFace-14 && since<360)return false;
    Push(vehicle,0,true);
    blockTop=std::max(TopOf(b,false),TopOf(b,true));highest=-1e9f;quietAt=0;movingFilter=0;
    saw=Saw::Bay(kBayX,-kBlock[2]/2,kBayHalf);sawn=0;
    const float at[3]={b.place[0]+kLedgeX,b.place[1]+1.5f,carFace};
    api.blast(player,at,kBlow,kBlowDamage);
    Next();
    return false;
}
// Whether what a round of that line first meets is a fallen block: the line and four beside it, a round being 0.1 m thick.
bool FallenIn(const float* a,const float* c) noexcept {
    for(int i=0;i<5;++i) {
        const float dx=i==1 ? 0.15f : i==2 ? -0.15f : 0,dy=i==3 ? 0.15f : i==4 ? -0.15f : 0;
        const float from[3]={a[0]+dx,a[1]+dy,a[2]},to[3]={c[0]+dx,c[1]+dy,c[2]};
        const Hit h=CastBoth(from,to);
        if(h.distance>=0 && api.voxelFallen(h.body))return true;
    }
    return false;
}
int fallenInLine=0;                              // ticks of this volley with one before the wall, or in the hole
float lines[2][2];float hpWas=0;bool lineThere[2]{};           // x, y from the block's place: blocked near its front, open 4 m deep
bool AccBullets(unsigned) {
    const Building& b=buildings[1];
    const float front=b.place[2]-kBlock[2]/2;
    ++since;
    if(phase==0) {
        if(!Ready("bullets") || !api.fire || !api.aim || !hitHooked)return true;
        for(int i=0;i<4000 && !(lineThere[0] && lineThere[1]);++i) {
            const float x=Random(-10.5f,10.5f),y=Random(1,10);      // the hole is at kLedgeX
            float nearest=1e9f;int blocked=0;
            for(int c=0;c<5;++c) {               // the line and four 0.3 m about it, so that a round's own size does not decide
                const float a[3]={x+(c==1 ? 0.3f : c==2 ? -0.3f : 0),y+(c==3 ? 0.3f : c==4 ? -0.3f : 0),-kBlock[2]/2-6},e[3]={a[0],a[1],-kBlock[2]/2+4};
                float d=0;
                if(api.voxelRay(keys[1],a,e,&d)){++blocked;nearest=std::min(nearest,d);}
            }
            const int kind=blocked==5 && nearest<7 ? 0 : !blocked ? 1 : -1;
            if(kind<0 || lineThere[kind])continue;
            const float a[3]={b.place[0]+x,b.place[1]+y,front-6},e[3]={a[0],a[1],front+4};
            if(FallenIn(a,e))continue;           // a round would tell the same building, and not of its wall
            lineThere[kind]=true;lines[kind][0]=x;lines[kind][1]=y;
        }
        const Box plate{{-1,-1,0},{1,1,0.5f}};
        catcherShape=MakeShape(&plate,1);
        Next();return false;
    }
    const int k=phase-1;                         // the wall, the hole
    if(!lineThere[k]) {
        Row("VXACC bullets at=%s none",k ? "hole" : "wall");
        if(k)return true;
        Next();return false;
    }
    const float x=b.place[0]+lines[k][0],y=b.place[1]+lines[k][1];
    if(since==1) {
        const float at[3]={x,y,front+4};
        if(k && catcherShape)catcher=MakeBody(catcherShape,at,kStatic,kLayerBuilding,buildings[0].object);
        volley.Begin(0,1);fallenInLine=0;hpWas=At<float>(b.object,0x19C);
        InterlockedExchange(&hitRows,k ? 0 : 300);        // each round at the wall: the body it met, and each slot it was told to
    }
    const float sent[3]={x,y,front-6},ends[3]={x,y,front+4.2f};
    fallenInLine+=FallenIn(sent,ends);
    if(since<=100){const float from[3]={x,y,front-6};volley.Shoot(from);}
    const float low[3]={x-0.3f,y-0.3f,front-6.5f},high[3]={x+0.3f,y+0.3f,front+4};
    if(!volley.Over(since,0,1,low,high))return false;
    InterlockedExchange(&hitRows,0);
    Row("VXACC bullets at=%s fired=%d on_block=%ld behind=%ld inline=%d fallen=%d slot13=%ld slot16=%ld hp_lost=%.4f gone=%d",k ? "hole" : "wall",volley.fired,asked[1].message,asked[0].message,volley.inLine,
        fallenInLine,asked[1].damage,asked[1].root,hpWas-At<float>(b.object,0x19C),b.object[0x188]!=0);
    if(k)return true;
    Next();return false;
}
void EndBullets() noexcept { DropBody(catcher);Release(catcherShape);catcherShape=nullptr; }
// The vehicle again, through the hole: after the bullets, or it stands in their line. It is through when its tail is, so there must be
// room for all of it behind the wall: what stands there (columns, partitions) is blown away first, a length at a time.
constexpr int kDeeper=12;                        // two beside each other at each depth, then once more, lower: a stump of a column is left as often as not
constexpr float kDepths[4]={0,3,7,11};           // m from the front
bool AccDrive(unsigned) {
    const Building& b=buildings[1];
    ++since;
    if(!vehicle || !car.n || !api.setVelocity){Row("VXACC vehicle not sent at the hole");return true;}
    if(!car.See(vehicle)){Row("VXACC vehicle lost");return true;}
    const float past=carDeep+Length(car.now)+0.5f;
    if(phase<kDeeper) {
        if(since==1) {
            if(WayFree(b,keys[1],car.now,past)){phase=kDeeper;since=0;return false;}
            const bool lower=phase>=8;
            const float at[3]={(car.now.low[0]+car.now.high[0])/2+(lower ? 0.0f : phase&1 ? 1.25f : -1.25f),b.place[1]+(lower ? 0.6f : 1.5f),
                               b.place[2]-kBlock[2]/2+kDepths[lower ? phase-8 : phase/2]};
            api.blast(player,at,kBlow,kBlowDamage);
        }
        if(since<90)return false;                // and what falls has come down
        Next();return false;
    }
    Push(vehicle,7,true);
    const float trail=car.now.low[2]-carFace;
    const bool passed=trail>carDeep;
    if(since<420 && !passed)return false;
    Row("VXACC vehicle wall=holed passed=%d trail=%.3f deep=%.3f clear=%d ticks=%u",passed,trail,carDeep,WayFree(b,keys[1],car.now,past),since);
    Push(vehicle,0,true);
    return true;
}
// Rounds, rockets, a person and the vehicle, each sent at an upright plate that is a falling block (dynamic, on their layer), one that
// has just come down (static, still on it) and one that has become a wall: through the first two, stopped by the third.
constexpr Box kPlate{{-3,0,0},{3,12,0.5f}};       // higher than anybody climbs
constexpr float kPlateDeep=0.5f;
constexpr float kWalkX=42;                       // his way is beside the line of fire: he stands there after it
const char* const kStates[4]={"moving","landed","hard","stock"};     // stock: the vehicle alone, at a plate that is a building's the runtime never touched
const char* const kSent[4]={"bullet","rocket","person","vehicle"};
Body plate,plateBack;void* plateShape=nullptr;float plateAt[3]{};
void RaisePlate(int state,float x,float z,bool catching) noexcept {
    DropBody(plate);DropBody(plateBack);
    plateAt[0]=x;plateAt[1]=GroundAt(x,z)+0.02f;plateAt[2]=z;
    std::uint32_t stockFilter=kLayerBuilding;
    if(state==3)EachOf(buildings[kTall],false,[&](const Byte* x){stockFilter=FilterOf(x);});
    plate=MakeBody(plateShape,plateAt,state ? kStatic : kDynamic,state==3 ? stockFilter : state==2 ? kLayerBuilding : crew::voxel::kFallenLayer,buildings[state==3 ? kTall : kSmall].object);
    const float back[3]={x,plateAt[1],z+4};
    if(catching)plateBack=MakeBody(plateShape,back,kStatic,kLayerBuilding,buildings[1].object);
}
constexpr int kLastLayer=15;                     // the three states by four, then the stock's by the vehicle
bool AccLayers(unsigned) {
    const int state=phase/4,by=phase%4;
    ++since;
    if(since==1 && !phase) {
        LookAway();
        if(!Ready("layer") || !api.fire || !api.aim || !api.warp || !hitHooked)return true;
        plateShape=MakeShape(&kPlate,1);
        if(!plateShape)return true;
    }
    // The vehicle at a wall as often as at the houses' (Rams), and the worst of it; at what lets it through once is enough.
    static struct Tries { int done=0;bool passed=false;float into=-1e9f,trail=-1e9f,up=-1e9f,hull=-1e9f,rest=-1e9f,yaw=0; } tries;
    if(since==1 && by>=2)tries=Tries{};
    const auto done=[&]{DropBody(plate);DropBody(plateBack);if(phase==kLastLayer)return true;if(phase==11)phase=kLastLayer-1;Next();return false;};
    if(by<2) {
        if(since==1){RaisePlate(state,start[0]-30,start[2]-30,true);volley.Begin(0,1,by==1);return false;}
        const float from[3]={plateAt[0],plateAt[1]+1.5f,plateAt[2]-6};
        if(since<=100 && (!by || since%8==2))volley.Shoot(from);
        const float low[3]={from[0]-0.3f,from[1]-0.3f,from[2]-0.5f},high[3]={from[0]+0.3f,from[1]+0.3f,plateAt[2]+4};
        if(!volley.Over(since,0,1,low,high))return false;
        Row("VXACC layer state=%s by=%s fired=%d stopped=%ld through=%ld inline=%d plate=%d",kStates[state],kSent[by],volley.fired,asked[0].message,asked[1].message,volley.inLine,
            plate.p && plateBack.p);
        return done();
    }
    const bool man=by==2;
    Pushed& who=man ? person : car;
    if(!man && (!vehicle || !api.targetOf || !api.setVelocity)){Row("VXACC layer state=%s by=vehicle none",kStates[state]);return done();}
    void* const them=man ? static_cast<void*>(player) : vehicle;
    if(man) {
        if(since==1) {
            const float at[3]={start[0]-kWalkX,GroundAt(start[0]-kWalkX,start[2]-34)+0.1f,start[2]-34};
            api.warp(player,at);
            return false;
        }
        if(since<30)return false;
        if(since==30){who.Take(them);RaisePlate(state,start[0]-kWalkX,start[2]-30,false);holdKey('W',true);}
    } else {                                     // well clear of the building and of what lies before it
        if(since==1)who.Take(them,true);
        // Square to the plate all the while: at 33 degrees and at 104 (the 8th launch) it is not the same thing that is pushed in.
        if(who.hull>=0)SetTurn(who.ids[who.hull],-4*who.Yaw()/57.2958f);
        if(!plate.p) {
            Push(vehicle,-7,true);
            if(who.See(them) && who.now.high[2]>start[2]-8 && since<500)return false;
            Push(vehicle,0,true);
            if(!who.seen){Row("VXACC layer state=%s by=vehicle none",kStates[state]);return done();}
            const float z=who.now.high[2]+6,x=(who.now.low[0]+who.now.high[0])/2;
            who.Take(them,true);RaisePlate(state,x,z,false);
            since=500;
            return false;
        }
        Push(vehicle,7,true);
    }
    const bool seen=who.See(them);
    const float trail=seen ? who.now.low[2]-plateAt[2]-kPlateDeep : -99.0f;
    Extent stands;
    for(int k=0;k<3;++k){stands.low[k]=plateAt[k]+kPlate.low[k];stands.high[k]=plateAt[k]+kPlate.high[k];}
    if(seen)who.SeeDeep(stands);
    const unsigned most=man ? 300u : 800u;
    if(since<most && !(seen && trail>0) && (man || state<2 || !who.press.Over(plateAt[2])))return false;
    if(man)holdKey('W',false);else Push(vehicle,0,true);
    tries.passed=tries.passed || (seen && trail>0);
    tries.into=std::max(tries.into,who.Edge()-plateAt[2]);tries.trail=std::max(tries.trail,trail);tries.up=std::max(tries.up,who.highest-plateAt[1]);
    const bool last=++tries.done>=(man || state<2 || tries.passed ? 1 : Rams::kTries);
    if(last)
        Row("VXACC layer state=%s by=%s passed=%d into=%.3f trail=%.3f up=%.2f parts=%d plate=%d",kStates[state],kSent[by],tries.passed,tries.into,tries.trail,tries.up,who.Parts(),plate.p!=nullptr);
    if(man)return done();
    who.RowParts(kStates[state],plateAt[2]);
    if(std::fabs(who.Yaw())>std::fabs(tries.yaw))tries.yaw=who.Yaw();
    tries.hull=std::max(tries.hull,who.hullDeep);tries.rest=std::max(tries.rest,who.restDeep);
    if(!last){DropBody(plate);who.Take(them,true);since=2;return false;}
    Row("VXACC deep state=%s hull=%.3f rest=%.3f yaw=%.1f tries=%d",kStates[state],tries.hull,tries.rest,tries.yaw,tries.done);
    return done();
}
void EndLayers() noexcept { holdKey('W',false);DropBody(plate);DropBody(plateBack);Release(plateShape);plateShape=nullptr; }
// Eight blocks of one building face to face, let go in one tick over open ground: nothing may push them apart.
Body stack[8];void* stackShape=nullptr;float stackAt[8][3]{};float stackRise=0,stackAside=0;
bool AccTouching(unsigned) {
    ++since;
    if(since==1) {
        const Box one{{0,0,0},{1,1,1}};
        stackShape=MakeShape(&one,1);
        const float y=GroundAt(start[0]-60,start[2]-20)+2;
        for(int i=0;i<8 && stackShape;++i) {
            const float at[3]={start[0]-60+static_cast<float>(i&1),y+static_cast<float>(i>>1&1),start[2]-20+static_cast<float>(i>>2)};
            std::memcpy(stackAt[i],at,12);
            stack[i]=MakeBody(stackShape,at,kDynamic,crew::voxel::kFallenLayer,buildings[0].object);
        }
        return !stackShape;
    }
    int there=0;
    for(int i=0;i<8;++i)if(const Byte* const b=stack[i].p ? StillThere(stack[i].id) : nullptr) {
        ++there;
        stackRise=std::max(stackRise,At<float>(b,0x34)-stackAt[i][1]);
        stackAside=std::max(stackAside,std::hypot(At<float>(b,0x30)-stackAt[i][0],At<float>(b,0x38)-stackAt[i][2]));
    }
    if(since<25)return false;                    // they come down on the 31st: until then nothing but each other is in their way
    const Byte* const first=stack[0].p ? StillThere(stack[0].id) : nullptr;
    Row("VXACC touching bodies=%d rise=%.4f aside=%.4f fell=%.3f",there,stackRise,stackAside,first ? stackAt[0][1]-At<float>(first,0x34) : 0.0f);
    return true;
}
void EndTouching() noexcept { for(Body& b:stack)DropBody(b);Release(stackShape);stackShape=nullptr; }
// Through a tunnel blown in the first block to the house behind it, the picture with the occlusion culling and without: a culled
// house is missing from the first.
bool AccBeyond(unsigned) {
    if(!since && !phase && !Ready("beyond"))return true;
    const Building& house=buildings[kBehind];
    if(!house.object || !api.warp){Row("VXACC beyond none");return true;}
    const float y=GroundAt(start[0],start[2]);
    const float eye[3]={start[0]+1.7f,y+3,start[2]},at[3]={house.place[0],y+3,house.place[2]-4};
    if(phase==0) {
        if(!since){const float aside[3]={start[0]-14,GroundAt(start[0]-14,start[2]-14)+0.1f,start[2]-14};api.warp(player,aside);}
        if(since<8) {
            const float t=(14+3*static_cast<float>(since))/(at[2]-eye[2]);
            const float hit[3]={eye[0]+(at[0]-eye[0])*t,y+3,eye[2]+(at[2]-eye[2])*t};
            api.blast(player,hit,kBlow,kBlowDamage);
        }
        if(++since<360)return false;
        CollectItems();InterlockedExchange(&watching,1);
        Next();return false;
    }
    if(!since++){Look(eye,at);InterlockedExchange(&cullOff,phase==2);}
    if(shotTicks>=0 && shotTicks==shotAt-30)ResetDraws();
    if(!Photo(phase==1 ? "acc-beyond" : phase==2 ? "acc-beyond-uncut" : "acc-beyond-again"))return false;
    if(phase==3){InterlockedExchange(&watching,0);return true;}      // as the first: what of the difference is the time between them
    int clear=0;
    for(int i=0;i<45;++i) {
        const float to[3]={at[0]-4.5f+static_cast<float>(i%9)*9/8,y+1+static_cast<float>(i/9)*1.5f,house.place[2]+4};
        const Hit h=CastBoth(eye,to);
        clear+=h.distance>=0 && OwnerOf(h.body)==house.object;
    }
    const float low[3]={at[0]-4.5f,y+1,at[2]},high[3]={at[0]+4.5f,y+7,at[2]};
    RowBox("ACC","beyond",low,high);
    Row("VXACC beyond culling=%d clear=%d of=45 units=%ld",phase!=2,clear,drawn[kBehind].units[1]);
    Next();return false;
}
// The frames seen from 500 m, before the ten are blown up and after.
bool AccVista(unsigned) {
    if(!since++) {
        const float y=GroundAt(start[0],start[2]);
        const float eye[3]={start[0],y+60,start[2]-500},at[3]={start[0],y+4,start[2]+60};
        Look(eye,at);
    }
    if(since==90)Frames(true);
    if(since<390)return false;
    if(since==390)Frames(false);
    if(since<395)return false;
    Row("VXACC vista taken=%u p50=%.3f p95=%.3f frames=%zu",counted.taken,frameMs.At(.5),frameMs.At(.95),frameMs.v.size());
    return true;
}
// Ten houses blown up in ten ticks, a fixed camera over the blocks: the frames before and during, the break as a photo.
// Then again, and again: three stretches before anything is broken, then four times one in which it breaks and one in which it lies there
// broken. A single frame that took long says nothing of whose it was; that it happens whenever something breaks, and else not, does. Else:
// before anything is broken the same ten blasts go off four times, as high and one after the other, but 16 m before the houses, where there
// is nothing to break. What the stock takes for a blast is in those (`blasts`), and nothing of ours.
struct Stretch { const char* kind;Sample ms,own;double mine=-1,others=-1;std::string before,during; };
std::vector<Stretch> stretches;
constexpr int kRounds=4,kBefore=3;
const char* stretchRuns=nullptr;
void NewStretches() { if(stretchRuns)Frames(false);stretchRuns=nullptr;stretches.clear(); }
void NextStretch(const char* kind) {             // ends the one that runs, begins `kind` (null: none)
    const char*& runs=stretchRuns;
    if(runs){Frames(false);stretches.push_back({runs,frameMs,frameLog.own,machineMine,machineOthers,othersBefore,othersDuring});}
    runs=kind;
    if(kind)Frames(true,static_cast<int>(stretches.size()),kind[0]!='w');
}
void RowTen(const char* what="ten") noexcept {     // `what`: which of them, where there are more than one in a run
    double p95[kBefore],p50[kBefore];std::size_t frames=0;
    for(int i=0;i<kBefore;++i){p95[i]=stretches[static_cast<std::size_t>(i)].ms.At(.95);p50[i]=stretches[static_cast<std::size_t>(i)].ms.At(.5);frames+=stretches[static_cast<std::size_t>(i)].ms.v.size();}
    std::sort(p95,p95+kBefore);std::sort(p50,p50+kBefore);
    const double limit=p95[kBefore/2]+8;         // voxel_judge.py TEN_WORST_MS
    Row("VXACC ten what=%s base_p50=%.3f base_p95=%.3f base_frames=%zu limit=%.3f",what,p50[kBefore/2],p95[kBefore/2],frames,limit);
    for(std::size_t i=0;i<stretches.size();++i) {
        Stretch& s=stretches[i];
        const std::ptrdiff_t over=std::count_if(s.ms.v.begin(),s.ms.v.end(),[&](double ms){return ms>limit;});
        Row("VXACC ten seg=%zu kind=%s frames=%zu p50=%.3f p95=%.3f worst=%.3f own_p95=%.3f own_worst=%.3f over=%d cpu=%.3f cpu_others=%.3f",i,s.kind,s.ms.v.size(),s.ms.At(.5),s.ms.At(.95),s.ms.At(1),
            api.voxelDrawMs ? s.own.At(.95) : -1.0,api.voxelDrawMs ? s.own.At(1) : -1.0,static_cast<int>(over),s.mine,s.others);
        Row("VXACC others seg=%zu when=before %s",i,s.before.c_str());Row("VXACC others seg=%zu when=during %s",i,s.during.c_str());
    }
}
constexpr unsigned kBlasting=300;                // ticks a round of those takes: 240 are looked at, the rest is for the smoke
void TenBlasts(unsigned tick,int round,float y,float z) noexcept {     // one a tick, tick 0 to 9
    constexpr float kAside[kRounds][2]={{0,3},{-3,3},{3,3},{0,6}};
    if(tick>=10)return;
    const float at[3]={start[0]-90+20*static_cast<float>(tick)+kAside[round][0],y+kAside[round][1],z};
    api.blast(player,at,kBlow,kBlowDamage);
}
bool AccTen(unsigned) {
    if(!Ready("ten"))return true;
    const float y=GroundAt(start[0],start[2]+90);
    if(phase==0) {
        if(!since++) {
            const float eye[3]={start[0],y+26,start[2]+25},at[3]={start[0],y+4,start[2]+90};
            Look(eye,at);
        }
        if(since==1)NewStretches();
        if(since==60 || since==140 || since==220)NextStretch("whole");
        if(since==300)NextStretch(nullptr);
        if(since<=300)return false;
        const unsigned in=since-301,round=in/kBlasting,at_=in%kBlasting;
        if(round<kRounds) {
            if(at_==0)NextStretch("blasts");
            TenBlasts(at_,static_cast<int>(round),y,start[2]+70);
            if(at_==240)NextStretch(nullptr);
            return false;
        }
        if(!Photo("acc-before"))return false;
        Next();return false;
    }
    if(phase==1) {
        static int round=0;static unsigned still=0;
        if(since==0){if(stretches.size()<=kBefore+kRounds)round=0;still=0;NextStretch("breaks");}
        TenBlasts(since,round,y,start[2]+86);
        ++since;
        if(since<240)return false;
        if(since==240)NextStretch(nullptr);
        if(still<30) {                           // till all of it lies
            still=counted.moving ? 0 : still+1;
            if(still<30 && since<600)return false;
            still=30;quietAt=since;
            NextStretch("lies");
        }
        if(since<quietAt+120)return false;
        NextStretch(nullptr);
        if(++round<kRounds){since=0;return false;}
        RowTen();RowLong();
        Next();return false;
    }
    if(!Photo("acc-after"))return false;
    const float low[3]={start[0]-40,y,start[2]+86},high[3]={start[0]+40,y+9,start[2]+86};      // of them those that are on the photo: 93 m are
    RowBox("ACC","fronts",low,high);
    Row("VXACC sync failed=%u waited=%u taken=%u commit_worst=%.3f tick_worst=%.3f plain=%.3f plain_cpu=%.3f take=%.3f take_cpu=%.3f worker_worst=%.3f gpu=%.3f soot=%.3f cpu_mb=%.2f gpu_mb=%.2f",failedSum,mostWaited,counted.taken,worstCommit,worstTick,plainTick,plainCpu,takeTick,takeCpu,worstWorker,
        worstGpu,worstSoot,static_cast<double>(counted.cpuBytes)/1048576,static_cast<double>(counted.gpuBytes)/1048576);
    return true;
}
void EndTen() noexcept { Frames(false);EndDraws(); }
// Away and back: the player flown 6 km out by the streamed ground's own probe (the driver sends it), the origin moved under him and
// the damaged buildings let go, then put back over them. The runtime's ledger says what came back (voxel_judge.py `kept`).
crew::plugin_net::OriginTag originThen;float startThen[3]{};
Flight flight;
void Fly(const char* name) noexcept { shotAt=0;strncpy_s(shotName,name,_TRUNCATE);InterlockedExchange(&shotAcked,0);flight.Ask();Row("VXPROBE fly %s",name); }
bool Flown() noexcept { return flight.Over(InterlockedCompareExchange(&shotAcked,0,0)!=0); }
void ToOpenGround() noexcept {                   // the flight begins with a tank set down beside him
    const float at[3]={start[0]-30,GroundAt(start[0]-30,start[2]-50)+0.1f,start[2]-50};
    api.warp(player,at);
}
bool FlyOut(const char* name) noexcept {         // since: from 1 on. True: he is there
    if(since==1){originThen=api.origin();std::memcpy(startThen,start,12);ToOpenGround();}
    if(since==60)Fly(name);
    return Flown();
}
void StartNow() noexcept {                       // where the field is by the origin of now
    const auto now=api.origin();
    start[0]=startThen[0]-static_cast<float>(now.x-originThen.x)*1024.0f;start[2]=startThen[2]-static_cast<float>(now.z-originThen.z)*1024.0f;
}
// since: from 1 on. True: the first two stand there again, or he has waited 20 s.
bool ComeBack(bool* back) noexcept {
    StartNow();
    const float over[3]={start[0],startThen[1]+60,start[2]-20};     // held in the air until the ground is laid under him again
    api.warp(player,over);
    if(since%30==0)FindBuildings();
    *back=buildings[0].object && buildings[1].object;
    quietAt=since==1 || !*back ? 0 : quietAt+1;
    if(since<60*20 && quietAt<120)return false;
    const float down[3]={start[0],GroundAt(start[0],start[2])+0.1f,start[2]};
    if(down[1]>-9000)api.warp(player,down);
    return true;
}
bool AccAway(unsigned) {
    ++since;
    if(phase==0) {
        if(since==1) {
            LookAway();
            if(!api.warp || !api.origin){Row("VXACC away none");return true;}
        }
        if(FlyOut("away"))Next();
        return false;
    }
    player=api.player();
    if(!player){Row("VXACC away the player is gone");return true;}
    if(since==1)Row("VXACC away flown epoch=%u was=%u at=%.1f,%.1f",api.origin().epoch,originThen.epoch,PlaceOf(player)[0],PlaceOf(player)[2]);
    bool back=false;
    if(!ComeBack(&back))return false;
    Row("VXACC away back=%d epoch=%u ticks=%u",back,api.origin().epoch,since);
    if(back)for(int k=0;k<2;++k){Row("VXACC moved building=%d",k);RowGridRays(buildings[k],keys[k],"back",k ? kLedgeX : kPersonX);}
    return true;
}
// A piece cut out of the front over his head comes down on the person: while he is in it, it must not become a wall.
constexpr struct { int which;float aside; } kUnder[]={{0,-9},{1,-9},{0,9}};      // in rooms nothing else has opened
constexpr int kUnders=static_cast<int>(std::size(kUnder));
bool AccUnder(unsigned) {
    if(!since && !phase && !Ready("under"))return true;
    const Building& b=buildings[kUnder[phase].which];
    const float x=b.place[0]+kUnder[phase].aside,front=b.place[2]-kBlock[2]/2;
    const float foot=b.place[1];
    ++since;
    if(since==1) {
        const float hole[3]={x,foot+1.5f,front};
        const float away[3]={x,GroundAt(x,front-14)+0.1f,front-14};
        api.warp(player,away);
        api.blast(player,hole,kBlow,kBlowDamage);
        saw=Saw::Panel(kUnder[phase].aside,-kBlock[2]/2);sawn=0;
        softHeld=turnedFree=turnedInside=0;heldTicks=0;
    }
    if(since==120){const float in[3]={x,GroundUnder(x,foot+2,front+0.3f)+0.1f,front+0.3f};api.warp(player,in);}
    if(since>=140)Sawing(b);                     // all round it: no wave throws him out from under it
    if(since<420)return false;
    Row("VXACC under try=%d held=%d ticks=%u inside=%d free=%d",phase,softHeld,heldTicks,turnedInside,turnedFree);
    if(phase==kUnders-1 || softHeld)return true;
    Next();return false;
}

// The picture against the collision (§11), pixel by pixel: where the scene's depth has what is drawn, where Havok has what is met. Of
// each pixel both ways (voxel_probe_logic.h Weigh), or a hole in only one of the two would pass. flat: the model's own faces, of
// whatever slope; rough: at a break and on a block that fell; other: somebody else's, or behind something; open: nothing there.
constexpr const char* kStages[]={"whole","holed","fallen","heap","back"};
constexpr int kBack=4;                            // the holed one, put up again
constexpr const char* kSeenFrom[]={"close","mid","away","side","roof","corner","walls","pitch"};
// From there to the nearest place anything is met at, the ground too; whose body that is (kNone: the ground's). Asked closer when it is
// further than `most`.
float Met(const float* p,float most,std::uint32_t* body) noexcept {
    constexpr float kReach=1;
    const float best=std::fabs(p[1]-GroundUnder(p[0],p[1]+kReach,p[2]));
    *body=kNone;
    std::uint32_t met=kNone;
    return NearestMet(p,best,kReach,most,[&](const float* from,const float* to) { const Hit h=CastBoth(from,to);met=h.body;return h.distance; },[&] { *body=met; });
}
// In the building's frame: its matrix's rows are its axes in the world (row vectors, object+0x60, the place the last row).
void Local(const Building& b,const float* p,float* out) noexcept {
    const float* const m=reinterpret_cast<const float*>(b.object+0x60);
    for(int r=0;r<3;++r)out[r]=(p[0]-m[12])*m[4*r]+(p[1]-m[13])*m[4*r+1]+(p[2]-m[14])*m[4*r+2];
}
// What somebody else has in front of a building: drawn before any damage, outside the model's own outline (which the sample's plain box
// and house have no more of than this: tests/test_voxel_probe_run.py), so neither its picture nor its collision answers for it. Pixel by
// pixel, how far from the eye; in the later pictures from the same place it is told by being there still, at the same distance.
constexpr float kOutline[2][2][3]={{{-12,-1.5f,-11},{12,18,11}},{{-5,-1.5f,-4},{5,9,4}}};
constexpr float kOffIt=0.03f;
SeenBefore foreign[std::size(kSeenFrom)];
// In a city a thing drawn is the building's if it is on its model (voxel_city_run.py writes the holed one's), and what stood by it before
// its first hit is somebody else's: trees move with the wind from picture to picture.
ModelFaces cityModel;
Strangers strangers;
bool OffTheOutline(const Building& b,int which,const float* p) noexcept {
    float l[3];
    Local(b,p,l);
    const auto& mine=cityBuildings[which];
    const float o[2][3]={{inCity ? mine.low[0] : kOutline[which==kTurned || which==kBehind][0][0],inCity ? mine.low[1] : kOutline[which==kTurned || which==kBehind][0][1],
                          inCity ? mine.low[2] : kOutline[which==kTurned || which==kBehind][0][2]},
                         {inCity ? mine.high[0] : kOutline[which==kTurned || which==kBehind][1][0],inCity ? mine.high[1] : kOutline[which==kTurned || which==kBehind][1][1],
                          inCity ? mine.high[2] : kOutline[which==kTurned || which==kBehind][1][2]}};
    for(int a=0;a<3;++a)if(l[a]<o[0][a]-kOffIt || l[a]>o[1][a]+kOffIt)return true;
    return false;
}
// Somebody else's: not on its model nor at a break of it, and where such a thing was before.
bool Strange(const Building& b,crew::voxel::BuildingKey key,const float* p,const float* dir) noexcept {
    if(!strangers.Near(p))return false;
    float l[3],before[3],behind[3],lb[3],lh[3];
    Local(b,p,l);
    if(cityModel.Near(l))return false;
    for(int a=0;a<3;++a){before[a]=p[a]-dir[a]*0.05f;behind[a]=p[a]+dir[a]*0.05f;}
    Local(b,before,lb);Local(b,behind,lh);
    return !api.voxelTorn(key,lb,lh);
}
// What one picture says. `doubts`: places met with nothing seen near them. The far edge of a heap is worn away on the side nobody sees from
// there: what is drawn of it is 0.2 m from what is met, what is seen 0.4 to 0.6 (voxel_yard_test heaps). Whether anything is drawn by a
// place takes a look from elsewhere (SeeAgain): what counts is the nearest that any look finds.
struct Doubt { float place[3],from[3],apart;bool torn;int tried=0;      // from: the way to the eye it was missed from
    float Few() const noexcept { return Enough(torn); }  // nearer than that: no doubt
    float Most() const noexcept { return torn ? kRoughMost : kFlatMost; }
};
struct Tally { Sample flat,rough;int bare=0,ghost=0,other=0,open=0;std::vector<Doubt> doubts; } tally;
bool tallied=false;                              // the picture was one of what was asked about
constexpr std::size_t kMostDoubts=48;
void RowTally(int stage,int from) {
    for(const Doubt& d:tally.doubts){(d.torn ? tally.rough : tally.flat).Add(d.apart);tally.ghost+=d.apart>d.Most();}
    Row("VXACC depth stage=%s at=%s flat=%zu flat_p99=%.4f flat_worst=%.4f rough=%zu rough_p99=%.4f rough_worst=%.4f bare=%d ghost=%d other=%d open=%d",kStages[stage],kSeenFrom[from],tally.flat.v.size(),
        tally.flat.At(.99),tally.flat.At(1),tally.rough.v.size(),tally.rough.At(.99),tally.rough.At(1),tally.bare,tally.ghost,tally.other,tally.open);
    tally=Tally{};
}
// The picture from there, for every place in doubt that it shows.
void SeeAgain(int stage,int from) {
    float eye[3];
    if(!depthSeen.Eye(eye))return;
    auto& all=tally.doubts;
    for(std::size_t i=0;i<all.size();) {
        Doubt& d=all[i];
        double x=0,y=0;
        const bool in=depthSeen.Pixel(d.place,&x,&y) && x>=0 && y>=0 && x<depthSeen.wide-1 && y<depthSeen.high-1;
        const float apart=in ? std::min(NearestDrawn(depthSeen,static_cast<int>(std::lround(x)),static_cast<int>(std::lround(y)),eye,d.place,1),9.0f) : 9.0f;
        if(in)Row("VXACC again stage=%s at=%s place=%.2f,%.2f,%.2f eye=%.2f,%.2f,%.2f apart=%.3f was=%.3f most=%.2f",kStages[stage],kSeenFrom[from],d.place[0],d.place[1],d.place[2],eye[0],eye[1],eye[2],apart,d.apart,d.Most());
        d.apart=std::min(d.apart,apart);
        if(d.apart>d.Few()){++i;continue;}
        (d.torn ? tally.rough : tally.flat).Add(d.apart);
        all.erase(all.begin()+static_cast<std::ptrdiff_t>(i));
    }
}
void RowDepth(int stage,int from,int which,const Extent& box,std::uint32_t only) {
    tally=Tally{};tallied=true;
    const Building& b=buildings[which];
    const crew::voxel::BuildingKey key=which==kTurned ? keys[2] : which<2 ? keys[which] : 0;
    Sample& flat=tally.flat;Sample& rough=tally.rough;
    float eye[3];
    if(!depthSeen.Eye(eye))return;
    constexpr float kRound=1;                    // m: what is drawn that far outside where the building ends is still taken for its own
    float low[3],high[3],screen[4]={1e9f,1e9f,-1e9f,-1e9f};
    for(int a=0;a<3;++a){low[a]=box.low[a]-(a==1 || stage==2 ? 0.3f : kRound);high[a]=box.high[a]+(stage==2 ? 0.3f : kRound);}
    // The pixels that look into the box, by asking them: a coarse net over the picture first.
    const auto into=[&](int x,int y,float* dir,float* in,float* out) {
        return depthSeen.Ray(x,y,dir) && Within(eye,dir,low,high,in,out);
    };
    float dir[3],in=0,out=0;
    const int x0=static_cast<int>(depthSeen.port[0]),y0=static_cast<int>(depthSeen.port[1]),wide=static_cast<int>(depthSeen.port[2]),tall=static_cast<int>(depthSeen.port[3]);
    for(int y=y0;y<y0+tall;y+=4)for(int x=x0;x<x0+wide;x+=4)if(into(x,y,dir,&in,&out)) {
        screen[0]=std::min(screen[0],static_cast<float>(x));screen[1]=std::min(screen[1],static_cast<float>(y));
        screen[2]=std::max(screen[2],static_cast<float>(x));screen[3]=std::max(screen[3],static_cast<float>(y));
    }
    if(screen[2]<screen[0]){Row("VXACC depth stage=%s at=%s none why=view",kStages[stage],kSeenFrom[from]);tallied=false;return;}
    if(stage==0) {
        SeenBefore& f=foreign[from];
        f.Begin(depthSeen);
        int count=0;
        Extent where;
        for(int y=static_cast<int>(screen[1]);y<=static_cast<int>(screen[3]);++y)for(int x=static_cast<int>(screen[0]);x<=static_cast<int>(screen[2]);++x) {
            float p[3];
            if(!depthSeen.Drawn(x,y,p) || p[0]<low[0] || p[1]<low[1] || p[2]<low[2] || p[0]>high[0] || p[1]>high[1] || p[2]>high[2] || !OffTheOutline(b,which,p))continue;
            f.Set(x,y,Apart(p,eye));
            ++count;
            for(int a=0;a<3;++a){where.low[a]=std::min(where.low[a],p[a]-b.place[a]);where.high[a]=std::max(where.high[a],p[a]-b.place[a]);}
        }
        if(inCity && !api.voxelStands(keys[which]))
            for(int y=static_cast<int>(screen[1]);y<=static_cast<int>(screen[3]);y+=2)for(int x=static_cast<int>(screen[0]);x<=static_cast<int>(screen[2]);x+=2) {
                float p[3],l[3];
                if(!depthSeen.Drawn(x,y,p) || p[0]<low[0] || p[1]<low[1] || p[2]<low[2] || p[0]>high[0] || p[1]>high[1] || p[2]>high[2])continue;
                Local(b,p,l);
                if(!cityModel.Near(l) && p[1]>=GroundUnder(p[0],p[1]+1,p[2])+0.1f)strangers.Add(p);
            }
        Row("VXACC foreign at=%s pixels=%d places=%zu from=%.2f,%.2f,%.2f to=%.2f,%.2f,%.2f",kSeenFrom[from],count,strangers.Count(),count ? where.low[0] : 0.0f,count ? where.low[1] : 0.0f,count ? where.low[2] : 0.0f,
            count ? where.high[0] : 0.0f,count ? where.high[1] : 0.0f,count ? where.high[2] : 0.0f);
    }
    int said=0;
    // So many pixels at random; then on, of the breaks alone, until there are enough of them: from far off they are few in the picture.
    constexpr int kPixels=1200,kMostPixels=16000;
    constexpr std::size_t kBreaks=200,kFlats=120; // and of whole faces: a block that fell has few, a roof seen through a wide box too
    for(int i=0;i<kPixels || (i<kMostPixels && ((stage!=0 && rough.v.size()<kBreaks) || flat.v.size()<kFlats));++i) {
        const bool breaks=i>=kPixels && flat.v.size()>=kFlats;
        const int x=static_cast<int>(Random(screen[0],screen[2]+1)),y=static_cast<int>(Random(screen[1],screen[3]+1));
        if(!into(x,y,dir,&in,&out))continue;
        float drawnAt[3];
        const bool any=depthSeen.Drawn(x,y,drawnAt);
        const float seen=any ? Apart(drawnAt,eye) : 1e9f;
        if((stage<2 || stage==kBack) && any && (inCity ? Strange(b,key,drawnAt,dir) : foreign[from].Still(depthSeen,x,y,seen,1))){++tally.other;continue;}
        float a[3],c[3],la[3],lc[3];
        const float begin=std::max(in-0.5f,0.0f);
        for(int k=0;k<3;++k){a[k]=eye[k]+dir[k]*begin;c[k]=eye[k]+dir[k]*(out+0.5f);}
        const auto torn=[&](const float* from_,const float* to_) { Local(b,from_,la);Local(b,to_,lc);return api.voxelTorn(key,la,lc); };
        const auto there=[&](auto&& is) {
            float from_[3],to_[3];
            for(int k=0;k<3;++k){from_[k]=drawnAt[k]-dir[k]*0.02f;to_[k]=drawnAt[k]+dir[k]*0.02f;}
            return is(from_,to_);
        };
        const auto tornDrawn=[&] { return there(torn); };
        const auto tornOf=[&](std::uint32_t id) { return [id](const float* from_,const float* to_) { return id!=kNone && api.voxelFallenTorn(id,from_,to_); }; };      // a fallen block's own
        if(breaks && stage!=2 && (key==0 || !(torn(a,c) || (any && seen<=out && tornDrawn()))))continue;      // by the grid first: a ray costs more
        const Hit h=CastBoth(a,c);
        Pixel p;
        p.before=seen<in-0.05f;p.drawn=seen<=out;p.met=h.distance>=0;
        p.ground=p.drawn && drawnAt[1]<GroundUnder(drawnAt[0],drawnAt[1]+1,drawnAt[2])+0.1f;
        const bool fell=p.met && api.voxelFallen(h.body);
        const auto belongs=[&](std::uint32_t body) { return body!=kNone && (stage==2 ? body==only : OwnerOf(body)==b.object); };
        p.mine=p.met && belongs(h.body);
        const std::uint32_t block=stage==2 ? only : fell ? h.body : kNone;
        p.torn=block!=kNone ? tornOf(block)(a,c) : key!=0 && torn(a,c);
        if(!p.torn && block!=kNone && any && seen<=out)p.torn=there(tornOf(block));
        // A break's edge stands in front of what is whole behind it: what is drawn is the break. By a block that lies, the building's own.
        if(!p.torn && (stage!=2 || !p.mine) && key!=0 && any && seen<=out)p.torn=tornDrawn();
        std::uint32_t body=p.met ? h.body : kNone;
        if(!(p.met && p.drawn && std::fabs(seen-begin-h.distance)<=0.02f)) {
            if(p.drawn && !p.ground && !p.before) {
                p.drawnToMet=std::min(Met(drawnAt,Enough(p.torn),&body),9.0f);
                p.torn=p.torn || (body!=kNone && api.voxelFallen(body) && there(tornOf(body)));      // a fallen block's broken edge, and what stands out of it
                if(!p.met)p.mine=belongs(body);
            }
            if(p.met && p.mine && !p.before)p.metToDrawn=std::min(MetToDrawn(depthSeen,x,y,eye,h.point,1,p.torn ? kRoughMost : kFlatMost,[&](double dx,double dy,float* q) {
                float through[3];
                if(!depthSeen.Ray(x+dx,y+dy,through))return false;
                float from_[3],to_[3];
                for(int k=0;k<3;++k){from_[k]=eye[k]+through[k]*begin;to_[k]=eye[k]+through[k]*(out+0.5f);}
                const Hit other_=CastBoth(from_,to_);
                if(other_.distance<0 || other_.body!=h.body)return false;
                std::memcpy(q,other_.point,12);
                return true;
            }),9.0f);
        }
        p.covered=p.met && p.drawn && !p.ground && seen<begin+h.distance-(p.torn ? kRoughMost : kFlatMost);
        const Weighed w=Weigh(p);
        if(w.kind==Weighed::other){++tally.other;continue;}
        if(w.kind==Weighed::open){++tally.open;continue;}
        if(p.mine && p.metToDrawn>Enough(p.torn) && w.apart==p.metToDrawn && !w.bare && tally.doubts.size()<kMostDoubts) {
            Doubt d{};
            for(int k=0;k<3;++k){d.place[k]=h.point[k];d.from[k]=-dir[k];}
            d.apart=w.apart;d.torn=p.torn;
            tally.doubts.push_back(d);
        } else {
            (w.kind==Weighed::flat ? flat : rough).Add(w.apart);
            tally.bare+=w.bare;tally.ghost+=w.ghost;
        }
        // What is drawn there and not met, by the broken cells it lies in: a fallen block's, or the standing part's, its rubble's and its litter's (VoxelTorn).
        std::uint32_t drawnOf=kNone;
        if(w.bare && any && said<40)EachOf(b,true,[&](const Byte* t) { const std::uint32_t id=At<std::uint32_t>(t,0x50);if(drawnOf==kNone && there(tornOf(id)))drawnOf=id; });
        const bool drawnStands=w.bare && any && key!=0 && tornDrawn();
        if((w.bare || w.ghost) && ++said<=40)
            Row("VXACC pixel stage=%s at=%s x=%d y=%d apart=%.3f drawn=%.3f met=%.3f torn=%d bare=%d ghost=%d place=%.2f,%.2f,%.2f seen=%.2f,%.2f,%.2f hit=%x body=%x fell=%d still=%d drawn_of=%x drawn_stands=%d",kStages[stage],kSeenFrom[from],x,y,w.apart,any ? seen : -1.0f,
                p.met ? begin+h.distance : -1.0f,p.torn,w.bare,w.ghost,p.met ? h.point[0] : drawnAt[0],p.met ? h.point[1] : drawnAt[1],p.met ? h.point[2] : drawnAt[2],any ? drawnAt[0] : 0.0f,any ? drawnAt[1] : 0.0f,any ? drawnAt[2] : 0.0f,p.met ? h.body : kNone,body,
                body!=kNone && api.voxelFallen(body),body==kNone || (At<std::uint32_t>(BodyAt(body),0x54)&kIsStatic),drawnOf,drawnStands);
    }
}
void CityTone() noexcept;
// One view: the camera there, the picture still, its depth, and the answer. True: over.
bool DepthFrom(int stage,int from,int which,const Extent& box,std::uint32_t only,const float* eye,const float* at) {
    static unsigned waited=0;
    static int again=0;static float againEye[3];     // looks from elsewhere
    constexpr int kMostAgain=9;
    if(!since) {                                 // a block on its way is drawn and met at two ticks: seen once it lies, or once it has had its time
        int moving=0;
        EachOf(buildings[which],true,[&](const Byte* x){moving+=!(At<std::uint32_t>(x,0x54)&kIsStatic);});
        if(moving && ++waited<600)return false;
        if(moving)Row("VXACC unsettled stage=%s at=%s moving=%d",kStages[stage],kSeenFrom[from],moving);
        waited=0;
    }
    if(!since++){Look(eye,at);InterlockedExchange(&watching,1);return false;}
    if(since<100)return false;
    if(since==100){std::memcpy(depthEye,again ? againEye : eye,sizeof(depthEye));InterlockedExchange(&depthIs,1);return false;}
    const LONG is=InterlockedCompareExchange(&depthIs,0,0);
    if(is<3 && since<400)return false;
    const bool took=is==3 && [&]{float e[3];return depthSeen.Eye(e);}();
    if(took) {
        if(again)SeeAgain(stage,from);else RowDepth(stage,from,which,box,only);
        if(inCity && !again && stage==1 && from==1)CityTone();       // before anybody looks from elsewhere: as the photo was taken
        const Doubt* next=nullptr;               // the first with a way to it that was not tried; three at most each
        for(Doubt& d:tally.doubts) {
            if(again>=kMostAgain || next)break;
            if(d.tried<3 && AgainFrom(d.place,d.from,d.tried,againEye,[](const float* a,const float* c){return CastBoth(a,c).distance;})){++d.tried;next=&d;}
            else d.tried=3;
        }
        if(next) {
            ++again;
            Look(againEye,next->place);
            InterlockedExchange(&depthIs,0);
            since=1;
            return false;
        }
        if(tallied)RowTally(stage,from);
    } else Row("VXACC depth stage=%s at=%s none why=%s",kStages[stage],kSeenFrom[from],is==4 ? depthWhy : is==3 ? "eye" : "never");
    again=0;
    InterlockedExchange(&depthIs,0);
    return true;
}
bool BlockFrom(int stage) {
    const Building& b=buildings[0];
    constexpr float kAway[3]={10,35,100};
    const float front=b.place[2]-kBlock[2]/2,foot=b.place[1];
    Extent box;
    const float half=kBlock[0]/2-0.5f;           // the front alone, off its corners
    box.low[0]=b.place[0]-half;box.high[0]=b.place[0]+half;box.low[1]=foot+0.6f;box.high[1]=foot+11;box.low[2]=front;box.high[2]=front+6;
    const float eye[3]={b.place[0]+3,foot+5,front-kAway[phase%3]},at[3]={b.place[0],foot+5,front};
    return DepthFrom(stage,phase%3,0,box,kNone,eye,at);
}
// What the front is not: a side, the roof and a corner of the block, and a house none of whose walls lies along an axis, with a pitched
// roof. `k`: kSeenFrom's from "side" on. In the world, from the building's place: the box, the eye, what it looks at, and for the
// hole made there where the way to it begins and which way it goes.
struct Side { int which;float low[3],high[3],eye[3],at[3],from[3],way[3]; };
constexpr Side kSides[]={
    {0,{-12,0.6f,-9},{-6,11,9},{-29,7,-6},{-12,5,0},{-20,4,3},{1,0,0}},
    {0,{-10,17,-10},{10,18.5f,-2},{4,32,-25},{0,18,-6},{2,26,-6},{0,-1,0}},
    {0,{-12,0.6f,-11},{-8,11,-7},{-24,7,-24},{-12,5,-11},{-18,8,-17},{0.7071f,0,0.7071f}},
    {kTurned,{-6.5f,0.6f,-6.5f},{6.5f,5.8f,6.5f},{3,4,-20},{0,3,0},{2,3,-12},{0,0,1}},
    {kTurned,{-6.5f,6.1f,-6.5f},{6.5f,9.2f,6.5f},{3,18,-16},{0,7,0},{-1.5f,15,-1.5f},{0,-1,0}},
};
constexpr int kSideCount=static_cast<int>(std::size(kSides));
bool SideFrom(int stage,int k) {
    const Side& s=kSides[k];
    const float* const p=buildings[s.which].place;
    if(!buildings[s.which].object){Row("VXACC depth stage=%s at=%s none why=building",kStages[stage],kSeenFrom[3+k]);return true;}
    Extent box;float eye[3],at[3];
    for(int a=0;a<3;++a){box.low[a]=p[a]+s.low[a];box.high[a]=p[a]+s.high[a];eye[a]=p[a]+s.eye[a];at[a]=p[a]+s.at[a];}
    return DepthFrom(stage,3+k,s.which,box,kNone,eye,at);
}
// What comes down with nobody near becomes rubble of the building: it is there, met where it is drawn, and holds what is put on it. Whether
// one block does is its landing's: one that lies aslant or half out of the building stays a block, a wall by then (docs §7). So rubble is looked for all
// over the ground floor of the second block, against how that was while the block stood whole, and blocks by their bodies; and whatever there is
// of either is trodden: by the next that falls, by what is on the vehicle's layer, by a man.
constexpr float kHeapX=-8.5f,kHeapHalf=2.75f;    // where one more comes down: the room at the other end of its front, which no item before broke (AccDrive's blasts reach -5.4)
struct Heap {
    static constexpr int kWide=56,kDeep=52,kAll=kWide*kDeep;   // half a metre apart, two metres past every wall
    float was[kAll]{};                           // the height that was free, over the building's foot, while it stood whole
    bool known[kAll]{},up[kAll]{};
    int based=0,asked=0;                         // columns done
    int columns=0,raised=0,grid=0,agree=0;
} heap;
float heapMiddle=kHeapX;                         // of its front, where the picture is taken
void HeapPlace(int i,float* x,float* z) noexcept {
    *x=-kBlock[0]/2-1.75f+0.5f*static_cast<float>(i%Heap::kWide);*z=-kBlock[2]/2-1.75f+0.5f*static_cast<float>(i/Heap::kWide);
}
constexpr float kUnderFloor=autopilot::voxelprobe::kUnderCeiling;
// The first surface under the ground floor's ceiling over this column, over the building's foot: by the bodies, by the grid; the ground where
// there is none. False: a fallen block or somebody else's is there, or it is solid up to the ceiling, and nothing can be told.
bool HeapAt(const Building& b,int i,float* met,float* grid) noexcept {
    float x=0,z=0;
    HeapPlace(i,&x,&z);
    const float ga[3]={x,kUnderFloor,z},gc[3]={x,-1,z},a[3]={b.place[0]+x,b.place[1]+kUnderFloor,b.place[2]+z},c[3]={a[0],b.place[1]-1,a[2]};
    const float ground=GroundUnder(a[0],a[1],a[2])-b.place[1];
    const Hit h=CastBoth(a,c);
    const bool mine=h.distance>=0 && OwnerOf(h.body)==b.object && !api.voxelFallen(h.body);
    float d=0;
    const bool solid=api.voxelRay(keys[1],ga,gc,&d);
    *met=mine ? std::max(h.point[1]-b.place[1],ground) : ground;
    *grid=solid ? std::max(kUnderFloor-d,ground) : ground;
    if(h.distance>=0 && !mine && h.point[1]-b.place[1]>ground+0.1f)return false;
    return !(mine && h.distance<0.05f) && !(solid && d<0.05f);
}
// How it is while the block stands whole, so many columns a tick; none within reach of a wall, whose own height a ray from inside it does
// not tell. True: done.
bool HeapBase(const Building& b) noexcept {
    for(const int end=std::min(heap.based+300,Heap::kAll);heap.based<end;++heap.based) {
        const int i=heap.based;
        float x=0,z=0,grid=0;
        HeapPlace(i,&x,&z);
        heap.known[i]=HeapAt(b,i,&heap.was[i],&grid);
        for(int k=0;k<4 && heap.known[i];++k) {
            const float dx=k==0 ? 1.0f : k==1 ? -1.0f : 0.0f,dz=k==2 ? 1.0f : k==3 ? -1.0f : 0.0f;
            const float px=b.place[0]+x,y=b.place[1]+1.5f,pz=b.place[2]+z,from[3]={px-0.6f*dx,y,pz-0.6f*dz},to[3]={px+0.3f*dx,y,pz+0.3f*dz};
            heap.known[i]=CastBoth(from,to).distance<0;
        }
        heap.columns+=heap.known[i];
    }
    return heap.based==Heap::kAll;
}
// What has risen since, and where most of it is in one view of the front: `middle`. True: done.
bool HeapNow(const Building& b,float* middle) noexcept {
    for(const int end=std::min(heap.asked+600,Heap::kAll);heap.asked<end;++heap.asked) {
        const int i=heap.asked;
        float met=0,grid=0;
        if(!heap.known[i] || !HeapAt(b,i,&met,&grid))continue;
        heap.up[i]=met>heap.was[i]+0.25f;
        heap.raised+=heap.up[i];heap.grid+=grid>heap.was[i]+0.25f;heap.agree+=heap.up[i] && std::fabs(grid-met)<=0.1f;
    }
    if(heap.asked<Heap::kAll)return false;
    int most=0;
    *middle=kHeapX;
    for(float x=-kBlock[0]/2+kHeapHalf;x<=kBlock[0]/2-kHeapHalf;x+=0.5f) {
        int n=0;
        for(int i=0;i<Heap::kAll;++i){float cx=0,cz=0;HeapPlace(i,&cx,&cz);n+=heap.up[i] && std::fabs(cx-x)<=kHeapHalf && cz>=-kBlock[2]/2 && cz<=-kBlock[2]/2+5;}
        if(n>most){most=n;*middle=x;}
    }
    return true;
}
// The levellest place of what has risen, `half` m to each side of it, in that view if there is any, with `need` m of room over it: in the
// middle of a column, or for what is wider than one where four meet.
bool HeapSpot(const Building& b,float middle,float need,float half,float* at) noexcept {
    for(const bool inView:{true,false}) {
        float slope=1e9f;
        for(int j=0;j<Heap::kAll*(half>0.25f ? 2 : 1);++j) {
            const int i=j%Heap::kAll;
            float cx=0,cz=0;
            HeapPlace(i,&cx,&cz);
            if(j>=Heap::kAll){cx+=0.25f;cz+=0.25f;}
            if(!heap.up[i] || (inView && (std::fabs(cx-middle)>kHeapHalf || cz>-kBlock[2]/2+5)))continue;
            const float x=b.place[0]+cx,z=b.place[2]+cz;
            float low=1e9f,high=-1e9f;
            for(int k=0;k<25;++k) {
                const float px=x+static_cast<float>(k%5-2)*half/2,pz=z+static_cast<float>(k/5-2)*half/2;
                const float from[3]={px,b.place[1]+kUnderFloor,pz},to[3]={px,b.place[1]-1,pz};
                const Hit h=CastBoth(from,to);
                const float y=h.distance>=0 ? h.point[1] : to[1];
                low=std::min(low,y);high=std::max(high,y);
            }
            // Its middle is on what has risen: where four meet, or beside one of few, it may be the floor.
            const float ma[3]={x,b.place[1]+kUnderFloor,z},mc[3]={x,b.place[1]-1,z};
            const Hit middle_=CastBoth(ma,mc);
            const float top[3]={x,high,z};
            if(middle_.distance<0 || !(middle_.point[1]-b.place[1]>heap.was[i]+0.25f) || high-low>=slope || been.Beside(x,z) || !Free(top,need))continue;
            slope=high-low;std::memcpy(at,top,12);
        }
        if(slope<1e8f)return true;
    }
    return false;
}
// The same of the blocks that lie, the biggest that has one, of this building or else of the other; how many of this one's lie, and which it is on.
Extent trodden;std::uint32_t troddenId=kNone;const Byte* troddenOf=nullptr;
bool BlockSpot(const Building& b,float need,float* at,bool tell=false) noexcept {
    constexpr float kSteep=0.16f;                // 28 degrees: masonry on masonry lies there yet
    float most=0;
    liesThere=0;
    for(const Building* const of:{&b,static_cast<const Building*>(&buildings[&b==&buildings[1] ? 0 : 1])})if(of->object && most<=0)EachOf(*of,true,[&](const Byte* x) {
        Extent e;
        if(!(At<std::uint32_t>(x,0x54)&kIsStatic))return;
        liesThere+=of==&b;
        if(!ExtentOf(x,&e))return;
        const float size=(e.high[0]-e.low[0])*(e.high[1]-e.low[1])*(e.high[2]-e.low[2]);
        Spot spot;
        float over=-1;
        if(size<=most)return;
        SpotSeen seen;
        const bool will=SpotOn(x,need,&spot,&over,kSteep,&seen);
        if(tell)Row("VXACC spot block=%x own=%d size=%.1f met=%d level=%d high=%d will=%d top=%.2f",At<std::uint32_t>(x,0x50),of==&b,size,seen.met,seen.level,seen.high,will,over);
        if(!will)return;
        most=size;std::memcpy(at,spot.at,12);trodden=e;troddenOf=of->object;troddenId=At<std::uint32_t>(x,0x50);
    });
    return most>0;
}
// Every tick; true: all six are said. On rubble, on a block: the box of one that falls, the same box on the vehicle's layer, the man.
bool Tread(const Building& b) noexcept {
    static int which=0;static unsigned let=0;static bool there=false;
    static float foot=1;                         // half as wide as he is: the least he was seen to be, not what a fall or a turn makes of his box
    struct Tick { float low,aside,gap; };
    static std::vector<Tick> path;
    if(since==1){which=0;let=0;been=Been{};}
    const int by=which%3;
    const bool man=by==2;
    if(!let) {
        float at[3];
        if(man) {
            person.Take(player);
            if(person.See(player))foot=std::min(foot,std::clamp(std::max(person.now.high[0]-person.now.low[0],person.now.high[2]-person.now.low[2])/2,0.1f,1.0f));
        }
        there=(by!=1 || carFilter) && (which<3 ? HeapSpot(b,heapMiddle,man ? 2.0f : kPutSize+0.2f,man ? foot+0.1f : kPutSize/2,at) : BlockSpot(b,man ? 2.0f : kPutSize+0.2f,at));
        putDown=PutDown{};path.clear();
        if(there) {
            Aim(at);
            if(man){const float to[3]={at[0],at[1]+kLetGo,at[2]};there=api.warp && api.warp(player,to);}
            else LetGo(at,by ? carFilter : movingFilter ? movingFilter : std::uint32_t{crew::voxel::kFallenLayer});
        }
        let=since;
    }
    const unsigned t=since-let;
    const Byte* const whose=which<3 ? b.object : troddenOf;
    const auto its=[&](std::uint32_t id) { return OwnerOf(id)==whose; };
    const unsigned was=putDown.seen;
    float lowNow=0;
    if(there && man) {
        if(t<30)return false;                    // he is there, and his bodies with him
        if(t==30)person.Take(player);
        if(person.See(player)) {
            const Extent& e=person.now;
            const float x=(e.low[0]+e.high[0])/2,z=(e.low[2]+e.high[2])/2;
            float under=0;                       // right under him
            const auto below=[&](float dx,float dz,float* y) { const Hit h=Under(x+dx,e.low[1]+foot,z+dz,e.low[1]-3,kNone);*y=h.point[1];return h.distance>=0 && its(h.body); };
            const float rest=BallOn(foot,below);
            lowNow=e.low[1];
            putDown.See(e.low[1],std::hypot(x-putAt[0],z-putAt[2]),rest>-1e8f ? e.low[1]-rest : 1e9f);
            if(putDown.Over() || t==209)Row("VXACC foot on=%s half=%.3f low=%.3f rest=%.3f under=%.3f",which<3 ? "rubble" : "block",foot,e.low[1]-b.place[1],rest>-1e8f ? rest-b.place[1] : -1.0f,below(0,0,&under) ? under-b.place[1] : -1.0f);
        }
    } else if(there)if(const Byte* const x=put.p ? StillThere(put.id) : nullptr) {
        Extent e;
        if(ExtentOf(x,&e))lowNow=e.low[1];
        SeePut(x,its);
    }
    if(putDown.seen>was)path.push_back({lowNow-b.place[1],putDown.aside,Within9(putDown.gap)});
    if(there && !putDown.Over() && t<(man ? 210u : 180u))return false;
    static const char* const kBy[3]={"box","car","man"};
    Row("VXACC tread on=%s by=%s tried=%d lies_on=%d through=%d off=%d lies=%u seen=%u aside=%.2f surface=%.3f lowest=%.3f gap=%.3f",which<3 ? "rubble" : "block",kBy[by],there && (man || put.p),
        putDown.On(),putDown.through,putDown.off,putDown.lies,putDown.seen,putDown.aside,there ? putDown.surface-b.place[1] : 0.0f,putDown.seen ? putDown.lowest-b.place[1] : -1.0f,Within9(putDown.gap));
    // One that did not come to lie: how it went, tick by tick.
    for(std::size_t i=0;!putDown.On() && i<path.size();i+=15) {
        char at[400]="";
        std::size_t n=0;
        for(std::size_t j=i;j<path.size() && j<i+15;++j)n+=static_cast<std::size_t>(std::snprintf(at+n,sizeof(at)-n,"%s%.3f:%.2f:%.3f",j>i ? "," : "",path[j].low,path[j].aside,path[j].gap));
        Row("VXACC trod on=%s by=%s tick=%zu low_aside_gap=%s",which<3 ? "rubble" : "block",kBy[by],i,at);
    }
    EndBlock();
    let=0;
    if(putDown.off && been.Add(putAt))return false;
    been=Been{};
    return ++which==6;
}
bool AccWhole(unsigned) {
    if(!since && !phase && (!Ready("depth") || !endHooked))return true;
    if(!phase && !since && !HeapBase(buildings[1]))return false;
    static bool answered=false;
    if(!answered && !(phase<3 ? BlockFrom(0) : SideFrom(0,phase-3)))return false;
    answered=true;
    if(phase==0 && !Photo("acc-whole"))return false;       // what else stands before it, for a person to see
    answered=false;
    if(phase==2+kSideCount)return true;
    Next();return false;
}
// The same five with a hole in each: last of all, what it makes fall is in nobody's way.
bool AccSides(unsigned) {
    if(!phase) {
        if(!since && (!Ready("depth") || !endHooked))return true;
        if(++since==1){FindBuildings();LookAway();}
        if(since%20==1 && since<20*kSideCount) {
            const Side& s=kSides[since/20];
            const float* const p=buildings[s.which].place;
            float a[3],c[3];
            for(int k=0;k<3;++k){a[k]=p[k]+s.from[k];c[k]=a[k]+s.way[k]*20;}
            const Hit h=buildings[s.which].object ? CastBoth(a,c) : Hit{};
            Row("VXACC hole at=%s hit=%d",kSeenFrom[3+since/20],h.distance>=0);
            if(h.distance>=0)api.blast(player,h.point,kBlow,kBlowDamage);
        }
        if(since<60*10)return false;             // what it lets fall has come down
        Next();return false;
    }
    if(!SideFrom(1,phase-1))return false;
    if(phase==kSideCount)return true;
    Next();return false;
}
Extent blockSeen;std::uint32_t blockId=kNone;int blockOf=0;
bool AccPicture(unsigned) {
    if(!since && !phase && (!Ready("depth") || !endHooked))return true;
    if(!BlockFrom(1))return false;
    if(phase==2)return true;
    Next();return false;
}
// A block that lies where it fell, right after some were brought down: later the rounds and the tank have been at them.
bool AccFallen(unsigned) {
    if(!phase) {
        if(++since==1){if(!Ready("depth") || !endHooked)return true;blockId=kNone;}
        int moving=0;
        for(int k=0;k<2;++k)EachOf(buildings[k],true,[&](const Byte* x){moving+=!(At<std::uint32_t>(x,0x54)&kIsStatic);});
        if(moving && since<600)return false;
        float most=0;                            // the biggest: of those in front of their house, if there are any
        for(const bool front:{true,false})if(blockId==kNone)for(int k=0;k<2;++k)EachOf(buildings[k],true,[&](const Byte* x){
            Extent e;
            if(!(At<std::uint32_t>(x,0x54)&kIsStatic) || !ExtentOf(x,&e) || (front && e.low[2]>buildings[k].place[2]-kBlock[2]/2+1))return;
            const float size=(e.high[0]-e.low[0])*(e.high[1]-e.low[1])*(e.high[2]-e.low[2]);
            if(size>most){most=size;blockSeen=e;blockId=At<std::uint32_t>(x,0x50);blockOf=k;}
        });
        if(blockId==kNone){Row("VXACC depth stage=fallen at=close none why=nothing");return true;}
        Next();return false;
    }
    constexpr float kAway[3]={7,20,60};
    float at[3];
    for(int a=0;a<3;++a)at[a]=(blockSeen.low[a]+blockSeen.high[a])/2;
    const float d=kAway[phase-1],eye[3]={at[0]+0.3f*d,at[1]+0.45f*d,at[2]-0.84f*d};
    if(!DepthFrom(2,phase-1,blockOf,blockSeen,blockId,eye,at))return false;
    if(phase==3)return true;
    Next();return false;
}
void EndDepth() noexcept { InterlockedExchange(&depthIs,0);InterlockedExchange(&watching,0); }

// ---- The game's own city (docs §4): `mode=city`, voxel_city_run.py ----
// Five of a stock map's buildings: one that gets a hole, one brought down by its lowest storey, one broken and one whole that the mission's
// script razes, and one that has no voxels. No beds are made for them: every view is from above, where a ray says most of the building is seen.
void OutOf(const Building& b,const float* l,float* p) noexcept {      // Local, the other way
    const float* const m=reinterpret_cast<const float*>(b.object+0x60);
    for(int k=0;k<3;++k)p[k]=l[0]*m[k]+l[1]*m[4+k]+l[2]*m[8+k]+m[12+k];
}
void PlaceIn(int which,float x,float y,float z,float* p) noexcept {   // 0..1 across its box
    const CityBuilding& c=cityBuildings[which];
    const float l[3]={c.low[0]+(c.high[0]-c.low[0])*x,c.low[1]+(c.high[1]-c.low[1])*y,c.low[2]+(c.high[2]-c.low[2])*z};
    OutOf(buildings[which],l,p);
}
void CityEye(int which,float away,float* eye,float* at) noexcept {
    static int chosen[kBuildings]={-1,-1,-1,-1,-1};
    PlaceIn(which,0.5f,0.75f,0.5f,at);
    const CityBuilding& c=cityBuildings[which];
    const float half=std::hypot(c.high[0]-c.low[0],c.high[2]-c.low[2])/2;
    const auto from=[&](int i,float d) {
        const float a=static_cast<float>(i)*0.3926991f+0.2f;
        eye[0]=at[0]+(half+0.77f*d)*std::sin(a);eye[1]=at[1]+0.64f*(half+d);eye[2]=at[2]+(half+0.77f*d)*std::cos(a);
    };
    if(chosen[which]<0) {
        int best=-1;
        for(int i=0;i<16;++i) {
            from(i,40);
            int seen=0;
            for(int k=0;k<48;++k) {
                float p[3],to[3];
                PlaceIn(which,static_cast<float>(k%4)/3,0.3f+0.7f*static_cast<float>(k/4%3)/2,static_cast<float>(k/12)/3,p);
                for(int n=0;n<3;++n)to[n]=eye[n]+(p[n]-eye[n])*1.3f;
                const Hit h=CastBoth(eye,to);
                seen+=h.distance>=0 && OwnerOf(h.body)==buildings[which].object;
            }
            if(seen>best){best=seen;chosen[which]=i;}
        }
        Row("VXCITY eye building=%d way=%d seen=%d of 48",which,chosen[which],best);
    }
    from(chosen[which],away);
}
void CityLook(int which,float away) noexcept { float eye[3],at[3];CityEye(which,away,eye,at);Look(eye,at); }
// Where the way from the eye meets the building, a share of its height up.
bool CitySeen(int which,float up,Hit* h) noexcept {
    float eye[3],at[3],p[3];
    CityEye(which,30,eye,at);
    PlaceIn(which,0.5f,up,0.5f,p);
    for(int n=0;n<3;++n)p[n]=eye[n]+(p[n]-eye[n])*1.3f;
    *h=CastBoth(eye,p);
    return h->distance>=0 && OwnerOf(h->body)==buildings[which].object;
}
float CityHeight(int which) noexcept { return cityBuildings[which].high[1]-cityBuildings[which].low[1]; }
// How high what stands of it is (or its blocks, `fallen`), as a share of its height; 0: nothing of it stands.
float CityUp(int which,bool fallen=false) noexcept {
    const float top=TopOf(buildings[which],fallen);
    float foot[3];
    PlaceIn(which,0.5f,0,0.5f,foot);
    return top<-1e8f ? 0.0f : std::max(top-foot[1],0.0f)/std::max(CityHeight(which),1.0f);
}
bool CityReady(const char* what) noexcept {
    int there=0;
    for(const Building& b:buildings)there+=b.object!=nullptr;
    if(api.totals && api.voxelRay && api.voxelFallen && api.voxelStands && api.blast && there==buildingCount)return true;
    Row("VXCITY %s none: runtime=%d blast=%d buildings=%d",what,api.totals && api.voxelRay && api.voxelFallen,api.blast!=nullptr,there);
    return false;
}
// The mission's script razes both after a while (voxel_city_run.py RAZED_S): one that we have a hole in by then, one that nobody touched.
bool CityScript(unsigned) {
    static unsigned stood=0,down=0,gone=0;static float held=0,pile=0;
    if(!since) {
        if(!CityReady("script"))return true;
        CityLook(kRazedBroken,45);
        Hit h;
        const bool sent=CitySeen(kRazedBroken,0.85f,&h) && api.blast(player,h.point,kBlow,kBlowDamage);
        Row("VXCITY script sent=%d whole=%.2f,%.2f",sent,CityUp(kRazedBroken),CityUp(kRazedWhole));
    }
    ++since;
    if(!stood && api.voxelStands(keys[kRazedBroken]))stood=since;
    if(stood && since==stood+180)held=CityUp(kRazedBroken);
    if(since%10==0) {
        if(!gone && CityUp(kRazedWhole)<0.3f)gone=since;
        if(!down && stood && CityUp(kRazedBroken)<0.3f)down=since;
        if(gone)pile=CityUp(kRazedBroken,true);  // of its blocks: they may stand on each other as high as it was
    }
    if(!(gone && down && (pile<0.4f || since>=down+60*30)) && since<60*200)return false;
    Row("VXCITY razed stood=%u held=%.2f down=%u gone=%u pile=%.2f whole_voxels=%d ticks=%u",stood,held,down,gone,pile,api.voxelStands(keys[kRazedWhole]),since);
    if(!down) {                                  // what it is that stands
        int n=0;
        const float over=CityHeight(kRazedBroken)*0.3f;
        float foot[3];
        PlaceIn(kRazedBroken,0.5f,0,0.5f,foot);
        EachOf(buildings[kRazedBroken],false,[&](const Byte* x) {
            Extent e;
            if(!ExtentOf(x,&e) || e.high[1]-foot[1]<over || ++n>12)return;
            Row("VXCITY left id=%#x filter=%#x motion=%u low=%.1f,%.1f,%.1f high=%.1f,%.1f,%.1f",At<std::uint32_t>(x,0x50),At<std::uint32_t>(x,0x54),At<std::uint32_t>(x,0x80),e.low[0],e.low[1],e.low[2],e.high[0],e.high[1],e.high[2]);
        });
    }
    return true;
}
// One without voxels: hit as a round hits it, its lowest part each time, till it is down as the stock's go.
bool CityStocks(unsigned) {
    static int blows=0;static float before=0;
    if(!since && !CityReady("stock"))return true;
    if(!since){CityLook(kStocks,45);before=CityUp(kStocks);}
    const bool ends=since>=60*60;
    if(since++%15==0 || ends) {
        std::uint32_t met=kNone;
        Extent where;
        EachOf(buildings[kStocks],false,[&](const Byte* x) {
            Extent e;
            if(ExtentOf(x,&e) && (met==kNone || e.low[1]<where.low[1])){met=At<std::uint32_t>(x,0x50);where=e;}
        });
        const float up=CityUp(kStocks);
        const bool gone=before>0 && up<0.3f*before;
        if(gone || met==kNone || ends) {
            Row("VXCITY stock told=%d gone=%d voxels=%d before=%.2f up=%.2f ticks=%u",blows,gone,api.voxelStands(keys[kStocks]),before,up,since);
            return true;
        }
        const float at[3]={(where.low[0]+where.high[0])/2,(where.low[1]+where.high[1])/2,(where.low[2]+where.high[2])/2};
        blows+=Tell(buildings[kStocks],at,met);
    }
    return false;
}
bool CityDepth(int stage,int from) {
    constexpr float kAway[3]={18,35,70};
    Extent box;
    for(int i=0;i<8;++i) {
        float p[3];
        PlaceIn(kHoled,static_cast<float>(i&1),(i&2) ? 1.0f : 0.0f,(i&4) ? 1.0f : 0.0f,p);
        for(int a=0;a<3;++a){box.low[a]=std::min(box.low[a],p[a]);box.high[a]=std::max(box.high[a],p[a]);}
    }
    box.low[1]+=0.6f;
    float eye[3],at[3];
    CityEye(kHoled,kAway[from],eye,at);
    return DepthFrom(stage,from,kHoled,box,kNone,eye,at);
}
// Bars in a line with a floor behind them, a storey up or more, of a sixth building (voxel_city_run.py rail_of): how they are met as the stock's
// own, and when the building is ours, a hole beside them. A ray at each bar and between each two from outside, on the layer of a round;
// somebody who goes for them from behind; and who is let down on top of them.
struct Rail {
    using Place=std::array<float,3>;
    int record=-1;float out[2]{};Place stand{},top{},beside{};std::vector<Place> bars,between;
    // How far a place is past them.
    float Past(float x,float z) const noexcept { return (x-top[0])*out[0]+(z-top[2])*out[1]; }
} rail;
int RailMet(const std::vector<Rail::Place>& at) noexcept {
    int n=0;
    for(const Rail::Place& p:at) {
        const float a[3]={p[0]+rail.out[0],p[1],p[2]+rail.out[1]},b[3]={p[0]-0.3f*rail.out[0],p[1],p[2]-0.3f*rail.out[1]};
        const Hit h=CastBoth(a,b);
        n+=h.distance>=0.5f;                     // before that it is something else
    }
    return n;
}
bool CityRail(unsigned) {
    static float foot=1,reach=-9,low=9,near_=9,sunk=-9;static int seen=0,on=0,told_=0;static unsigned quiet=0;static bool taken_=false;
    const auto key=static_cast<crew::voxel::BuildingKey>(rail.record)+1;
    if(!since && !phase) {
        if(!CityReady("rail") || rail.record<0 || !api.warp || !api.targetOf || !api.setVelocity){Row("VXCITY rail none record=%d",rail.record);return true;}
    }
    const auto his=[&](float* x,float* z) noexcept { *x=(person.now.low[0]+person.now.high[0])/2;*z=(person.now.low[2]+person.now.high[2])/2; };
    ++since;
    switch(phase%4) {
    case 0:                                      // behind them
        if(since==1) {
            foot=1;reach=sunk=-9;low=near_=9;seen=on=told_=0;
            taken_=api.voxelStands(key);
            const float at[3]={rail.stand[0],rail.stand[1]+0.1f,rail.stand[2]};
            LookAway();api.warp(player,at);
        }
        if(since<40)return false;
        person.Take(player);
        Next();return false;
    case 1: {                                    // three seconds at a walk
        float x=0,z=0;
        if(person.See(player)) {
            his(&x,&z);
            ++seen;
            foot=std::min(foot,std::max(person.now.high[0]-person.now.low[0],person.now.high[2]-person.now.low[2])/2);
            if(person.now.low[1]>rail.stand[1]-0.5f)reach=std::max(reach,rail.Past(x,z));
            low=std::min(low,person.now.low[1]-rail.stand[1]);
        }
        alignas(16) Byte room[sizeof(crew::gravity::Target)]{};
        auto* const at=reinterpret_cast<crew::gravity::Target*>(room);
        const float velocity[3]={3*rail.out[0],-1,3*rail.out[1]};
        told_+=api.targetOf(player,0xFFFFFFu,at) && api.setVelocity(*at,velocity);
        if(since<180)return false;
        const float over[3]={rail.top[0],rail.top[1]+0.1f,rail.top[2]};
        api.warp(player,over);
        Next();return false;
    }
    case 2: {                                    // a hand wide: he slides off to a side, unless he is held over them for the first half second
        if(since==5)person.Take(player);
        if(since<30) {
            alignas(16) Byte room[sizeof(crew::gravity::Target)]{};
            auto* const at=reinterpret_cast<crew::gravity::Target*>(room);
            const float down[3]={0,-1,0};
            if(api.targetOf(player,0xFFFFFFu,at))api.setVelocity(*at,down);
        }
        float x=0,z=0;
        if(since>=5 && person.See(player)) {
            his(&x,&z);
            const float aside=std::fabs(rail.Past(x,z));
            if(person.now.low[1]<rail.top[1]+0.5f && aside<foot/2){++on;sunk=std::max(sunk,rail.top[1]-person.now.low[1]);}
            near_=std::min(near_,aside);
        }
        if(since<90)return false;
        std::vector<Rail::Place> along=rail.bars;
        for(Rail::Place& p:along)p[1]=rail.top[1]-0.03f;       // what they carry, drawn over each of them
        const int bars=RailMet(rail.bars),shut=RailMet(rail.between),top=RailMet(along);
        Row("VXCITY rail when=%s ours=%d bars=%zu hit=%d top=%d gaps=%zu shut=%d told=%d seen=%d foot=%.3f reach=%.3f low=%.3f over=%d sunk=%.3f aside=%.3f",phase<4 ? "whole" : "holed",taken_,rail.bars.size(),bars,top,
            rail.between.size(),shut,told_,seen,foot,reach,low,on,sunk,near_);
        const float home[3]={start[0],GroundAt(start[0],start[2])+0.1f,start[2]};
        api.warp(player,home);
        if(phase>4)return true;
        Row("VXCITY rail sent=%d",api.blast(player,rail.beside.data(),kBlow,kBlowDamage));
        Next();return false;
    }
    default:                                     // till it is ours and nothing of it moves
        quiet=api.voxelStands(key) && !counted.moving ? quiet+1 : 0;
        if(quiet<120 && since<60*30)return false;
        quiet=0;
        Next();return false;
    }
}
// The scene's directional light, as src/gpufx/gpufx.cpp ReadLight has it: the way to it, its colour, the ambient's. False: there is none.
bool Sun(float* to,float* colour,float* ambient) noexcept {
    __try {
        const Byte* const r=At<const Byte*>(image,0x20B2958);
        if(!r)return false;
        const float* const d=reinterpret_cast<const float*>(r+0xB40);
        const float size=std::hypot(d[0],d[1],d[2]);
        if(!(size>0.7f && size<1.4f))return false;
        for(int a=0;a<3;++a){to[a]=-d[a]/size;colour[a]=d[4+a];ambient[a]=d[8+a];}
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// Whether a building, or what fell of one, is between a place and that way: the rays' word, which SeeAgain holds against the picture.
bool Shut(const float* p,const float* n,const float* way,float most) noexcept {
    float a[3],b[3];
    for(int k=0;k<3;++k){a[k]=p[k]+n[k]*0.05f+way[k]*0.05f;b[k]=a[k]+way[k]*most;}
    return CastBoth(a,b).distance>=0;
}
// Of the view the photo city-hole was taken from (the second CityDepth of the broken one): where in the picture its own faces are, and where breaks
// that face the way those do, those the sun reaches and those in some shadow apart. voxel_judge.py says by the photo whether a break is the
// lighter of the two under the same light, and whether a shadow does to it what it does to all else.
void CityTone() noexcept {
    const Building& b=buildings[kHoled];
    const CityBuilding& c=cityBuildings[kHoled];
    constexpr std::size_t kMost=200,kKept=600;
    struct Place { float x,y,at[3],out[3]; };
    std::vector<Place> of[2][6];
    std::size_t seen[2][6]{};
    float eye[3],from[3],sun[3],colour[3],ambient[3];
    if(!depthSeen.Eye(eye))return;
    if(!Sun(sun,colour,ambient)){Row("VXCITY light none");return;}
    Row("VXCITY light sun=%.3f,%.3f,%.3f colour=%.3f,%.3f,%.3f ambient=%.3f,%.3f,%.3f",sun[0],sun[1],sun[2],colour[0],colour[1],colour[2],ambient[0],ambient[1],ambient[2]);
    Local(b,eye,from);
    const int left=static_cast<int>(depthSeen.port[0]),top=static_cast<int>(depthSeen.port[1]);
    // Every place of it: a broken edge is a few of them high.
    for(int y=top;y<top+static_cast<int>(depthSeen.port[3])-1;++y)for(int x=left;x<left+static_cast<int>(depthSeen.port[2])-1;++x) {
        float p[3],q[2][3],l[3],m[2][3],n[3];
        if(!depthSeen.Drawn(x,y,p) || !depthSeen.Drawn(x+1,y,q[0]) || !depthSeen.Drawn(x,y+1,q[1]))continue;
        Local(b,p,l);
        bool in=true;
        for(int a=0;a<3;++a)in&=l[a]>c.low[a]-(a==1 ? 0.0f : 0.5f) && l[a]<c.high[a]+0.5f;
        if(!in)continue;
        for(int k=0;k<2;++k){Local(b,q[k],m[k]);in&=std::hypot(m[k][0]-l[0],m[k][1]-l[1],m[k][2]-l[2])<0.5f;}
        FaceTo(from,l,m[0],m[1],n);
        const float size=std::hypot(n[0],n[1],n[2]);
        if(!in || !(size>1e-9f))continue;
        const int axis=std::fabs(n[1])>=std::fabs(n[0]) && std::fabs(n[1])>=std::fabs(n[2]) ? 1 : std::fabs(n[0])>=std::fabs(n[2]) ? 0 : 2;
        if(std::fabs(n[axis])/size<0.9f)continue;                    // along the building's own frame: what faces one way has one light
        // The photo is read three pixels wide there: all of them on this face. A gutter or the foot of a wall is a line of one, and what
        // is read of it is the shade behind (Prague, 1224: 0.041 where the building's own faces that look down are only that).
        bool wide=true;
        for(int k=0;k<4 && wide;++k) {
            const int ax=x+(k==0 ? -2 : k==1 ? 2 : 0),ay=y+(k==2 ? -2 : k==3 ? 2 : 0);
            float a[3],in_[3],off=0;
            wide=ax>=left && ay>=top && ax<left+static_cast<int>(depthSeen.port[2]) && ay<top+static_cast<int>(depthSeen.port[3]) && depthSeen.Drawn(ax,ay,a);
            if(!wide)break;
            Local(b,a,in_);
            for(int i=0;i<3;++i)off+=(in_[i]-l[i])*n[i]/size;
            wide=std::fabs(off)<0.05f;
        }
        if(!wide)continue;
        float out[3]={l[0],l[1],l[2]},into[3]={l[0],l[1],l[2]};
        out[axis]+=n[axis]<0 ? -0.05f : 0.05f;into[axis]-=n[axis]<0 ? -0.05f : 0.05f;
        const bool torn=!cityModel.Near(l);
        const int way=axis*2+(n[axis]<0);
        // Its own faces are those one saw from here as it stood whole: one that the hole laid open (the garret's floor) lies in the hole's shadow,
        // and is no measure of what the sun does to a break. It is a few hundred thousand places: one in sixteen of them is asked.
        if(!torn && ((x|y)&3 || !cityModel.Seen(from,l)))continue;
        // Nor is a ledge, a sill or the foot of a wall: dirt and the wall behind darken it (Prague, 1224: the only faces of its own that look
        // up, 0.3 m of them along the street, at a third of the light of a floor laid open). As wide as a hand's reach, or it is no face.
        if(!torn && !cityModel.Broad(l,axis))continue;
        // Its own near a break are neither: soot and cracks. All that is of neither is somebody else's.
        if(torn!=api.voxelTorn(keys[kHoled],out,into))continue;
        Place at{(static_cast<float>(x)+0.5f-depthSeen.port[0])/depthSeen.port[2],(static_cast<float>(y)+0.5f-depthSeen.port[1])/depthSeen.port[3],{p[0],p[1],p[2]},{}};
        float up[3];
        for(int a=0;a<3;++a)up[a]=l[a]+(a==axis ? (n[a]<0 ? -1.0f : 1.0f) : 0.0f);
        OutOf(b,up,at.out);
        for(int a=0;a<3;++a)at.out[a]-=p[a];
        auto& to=of[torn][way];
        const std::size_t nth=seen[torn][way]++;             // each as likely as another
        if(to.size()<kKept)to.push_back(at);
        else if(const auto k=static_cast<std::size_t>(Random(0,static_cast<float>(nth+1)));k<kKept)to[k]=at;
    }
    for(int k=0;k<2;++k)for(int way=0;way<6;++way) {
        std::vector<const Place*> lit[2];
        for(const Place& p:of[k][way]) {
            const bool sees=p.out[0]*sun[0]+p.out[1]*sun[1]+p.out[2]*sun[2]>0.05f && !Shut(p.at,p.out,sun,300);
            if(lit[sees].size()<kMost)lit[sees].push_back(&p);
        }
        for(int s=0;s<2;++s) {
            // How much of the sky there is over it, of 13 ways: the ambient's part.
            int open=0,cast=0;
            for(std::size_t i=0;i<lit[s].size();i+=5)for(int w=0;w<13;++w) {
                const float tilt=w==0 ? 0.0f : w<5 ? 0.5f : 1.0f,round=static_cast<float>(w)*2.4f;
                const float way_[3]={std::sin(tilt)*std::cos(round),std::cos(tilt),std::sin(tilt)*std::sin(round)};
                const Place& p=*lit[s][i];
                ++cast;open+=way_[0]*p.out[0]+way_[1]*p.out[1]+way_[2]*p.out[2]>0.01f && !Shut(p.at,p.out,way_,150);
            }
            for(std::size_t i=0;i<lit[s].size();i+=20) {
                char at[320]="";
                std::size_t n=0;
                for(std::size_t j=i;j<lit[s].size() && j<i+20;++j)n+=static_cast<std::size_t>(std::snprintf(at+n,sizeof(at)-n,"%s%.4f:%.4f",j>i ? "," : "",lit[s][j]->x,lit[s][j]->y));
                Row("VXCITY tone of=%s way=%d lit=%d n=%zu sky=%.2f at=%s",k ? "break" : "own",way,s,lit[s].size(),cast ? static_cast<double>(open)/cast : 0.0,at);
            }
        }
    }
}
bool CityWhole(unsigned) {
    if(!phase) {
        if(!since && (!CityReady("whole") || !endHooked))return true;
        if(!since++){CityLook(kHoled,35);worstTick=0;}
        if(since==90)Frames(true);
        if(since<390)return false;
        if(since==390)Frames(false);
        if(since<395 || !Photo("city-whole"))return false;
        Row("VXCITY idle tick_worst=%.4f p50=%.3f p95=%.3f worst=%.3f frames=%zu taken=%u",worstTick,frameMs.At(.5),frameMs.At(.95),frameMs.At(1),frameMs.v.size(),counted.taken);
        Next();return false;
    }
    if(!CityDepth(0,phase-1))return false;
    if(phase==3)return true;
    Next();return false;
}
// Three stretches of the view as it is, nothing broken yet: AccTen's. The camera's jump and the pictures just taken are the probe's own doing,
// and have a second and a half to be over. True: all in.
bool CityBefore(unsigned at) {
    if(at==1)NewStretches();
    if(at==90 || at==170 || at==250)NextStretch("whole");
    if(at==330)NextStretch(nullptr);
    return at>=335;
}
Hit cityHole;                                    // where the holed one was hit first
// The first hit on a whole one: it is there on every tick till ours are, and from then on; and nobody waits for them to be made.
bool CityHole(unsigned) {
    static unsigned stood=0,still=0;static int missed=0,aimed=0,round=0;static float moved=0;
    Hit& first=cityHole;
    if(still<335) {
        if(!still && !CityReady("hole"))return true;
        if(!still)CityLook(kHoled,35);
        CityBefore(++still);
        return false;
    }
    if(!phase) {
        if(!since) {
            Hit h;
            if(!CityReady("hole") || !CitySeen(kHoled,0.9f,&h)){Row("VXCITY hole none: not seen");return true;}
            float eye[3],at[3];
            CityEye(kHoled,30,eye,at);
            gapRays=0;
            for(int i=0;i<4000 && gapRays<kGapRays;++i) {
                Gap g{};
                float p[3];
                PlaceIn(kHoled,Random(0,1),Random(0,1),Random(0,1),p);
                for(int n=0;n<3;++n){g.a[n]=eye[n];g.c[n]=eye[n]+(p[n]-eye[n])*1.3f;}
                const Hit x=CastBoth(g.a,g.c);
                if(x.distance<0 || OwnerOf(x.body)!=buildings[kHoled].object || Apart(x.point,h.point)<kBlow+3)continue;
                g.was=x.distance;gaps[gapRays++]=g;
            }
            aimed=gapRays;gapRays=0;             // SeeGap's own are the field's
            first=h;
            NextStretch("breaks");
            Row("VXCITY hole sent=%d rays=%d at=%.2f,%.2f,%.2f",api.blast(player,h.point,kBlow,kBlowDamage),aimed,h.point[0],h.point[1],h.point[2]);
        }
        ++since;
        if(!stood && api.voxelStands(keys[kHoled]))stood=since;
        for(int i=0;i<aimed;++i) {
            const Hit x=CastBoth(gaps[i].a,gaps[i].c);
            if(x.distance<0 || x.distance>gaps[i].was+1){++missed;continue;}
            moved=std::max(moved,gaps[i].was-x.distance);
        }
        if(since<60*30 && !(stood && since>=stood+180))return false;
        NextStretch(nullptr);
        Row("VXCITY take ticks=%u stood=%d rays=%d missed=%d nearer=%.3f",stood,stood!=0,aimed,missed,moved);
        Next();return false;
    }
    if(phase==1) {
        // It lies there broken, then it is hit again beside the first, as AccTen's houses are.
        static unsigned quiet=0,lies=0;
        ++since;
        if(!lies) {
            quiet=counted.moving ? 0 : quiet+1;
            if(quiet<30 && since<600)return false;
            lies=since;NextStretch("lies");
        }
        if(since<lies+120)return false;
        if(since==lies+120) {
            NextStretch(nullptr);
            if(++round==kRounds){RowTen("take");RowLong();Next();return false;}
            constexpr float kAside[kRounds][2]={{0,0},{-3,0},{3,0},{0,-3}};
            float eye[3],at[3];
            CityEye(kHoled,35,eye,at);
            const float x=first.point[0]-eye[0],z=first.point[2]-eye[2],n=std::max(std::hypot(x,z),0.1f);
            const float p[3]={first.point[0]-z/n*kAside[round][0],first.point[1]+kAside[round][1],first.point[2]+x/n*kAside[round][0]};
            NextStretch("breaks");
            api.blast(player,p,kBlow,kBlowDamage);
        }
        if(since<lies+120+180)return false;
        NextStretch(nullptr);
        since=quiet=lies=0;
        return false;
    }
    if(phase==2) {
        if(++since<240 || !Photo("city-hole"))return false;
        Next();return false;
    }
    if(!CityDepth(1,phase-3))return false;
    if(phase==5)return true;
    Next();return false;
}
// Its lowest storey blown away, all of what it stands on, till it comes down.
bool CityFall(unsigned) {
    static int sent=0,most=0,sunk=0;static unsigned down=0,quiet=0;static float before=0;
    if(!phase) {
        if(!since) {
            if(!CityReady("fall"))return true;
            CityLook(kFelled,45);
            before=CityUp(kFelled);
        }
        static unsigned after=0;
        if(++since<90 || (!after && !Photo("city-fall-before")) || !CityBefore(++after))return false;      // the photo's own time is not the fall's
        Next();return false;
    }
    if(phase==1) {
        // Volleys of eight, and what they bring down, till all of it lies; between them as long a look at it as the shortest of those.
        constexpr int kVolley=8,kMostSent=3*kFootAims;
        static unsigned began=0,lies=0;static int volleys=0;
        if(!lies && since==began)NextStretch("breaks");
        if(!lies && (since-began)%20==0 && sent<(volleys+1)*kVolley) {
            // The ground is looked for from above it: the box reaches into it, and what is blown up under it blows at nothing.
            const CityBuilding& c=cityBuildings[kFelled];
            const FootAim aim=FootAimAt(sent);
            const float l[3]={c.low[0]+(c.high[0]-c.low[0])*aim.x,3,c.low[2]+(c.high[2]-c.low[2])*aim.z};
            float p[3];
            OutOf(buildings[kFelled],l,p);
            p[1]=GroundUnder(p[0],p[1],p[2])+1.5f;
            if(p[1]>-9000)api.blast(player,p,kBlow,kBlowDamage);
            ++sent;
        }
        ++since;
        if(lies) {
            if(since<lies+150)return false;
            NextStretch(nullptr);
            lies=0;began=since;++volleys;
            if(volleys<kRounds || (!down && sent<kMostSent)){quiet=0;return false;}
        } else {
            if(since%10)return false;
            int moving=0;
            EachOf(buildings[kFelled],true,[&](const Byte* x){moving+=!(At<std::uint32_t>(x,0x54)&kIsStatic);});
            most=std::max(most,moving);
            if(!down && CityUp(kFelled)<0.6f*before)down=since;
            quiet=moving || sent<(volleys+1)*kVolley ? 0 : quiet+10;
            if(quiet<120 && since-began<60*20)return false;
            NextStretch("lies");
            lies=since;
            return false;
        }
        int said=0;
        EachOf(buildings[kFelled],true,[&](const Byte* x) {
            Extent e;
            if(!ExtentOf(x,&e))return;
            const float ground=GroundUnder((e.low[0]+e.high[0])/2,e.high[1]+2,(e.low[2]+e.high[2])/2);
            const bool under=ground<-9000 || e.high[1]<ground-1;
            sunk+=under;
            // Each by itself: a block that is under the ground and a ray that found another ground than it lies on look the same in a sum.
            const float mid[2]={(e.low[0]+e.high[0])/2,(e.low[2]+e.high[2])/2};
            const float a[3]={mid[0],e.high[1]+2,mid[1]},b[3]={mid[0],e.low[1]-60,mid[1]};
            const Hit h=Cast(a,b,kRayMap,true);
            if(under || ++said<=30)
                Row("VXCITY block body=%x under=%d still=%d low=%.2f,%.2f,%.2f high=%.2f,%.2f,%.2f ground=%.2f met=%x at=%.2f ours=%d",At<std::uint32_t>(x,0x50),under,(At<std::uint32_t>(x,0x54)&kIsStatic)!=0,e.low[0],e.low[1],e.low[2],
                    e.high[0],e.high[1],e.high[2],ground,h.distance>=0 ? h.body : kNone,h.distance>=0 ? h.point[1] : -10000.0f,h.distance>=0 && OfBuildings(h.body));
        });
        Row("VXCITY fall sent=%d down=%u before=%.2f up=%.2f moving=%d still=%d sunk=%d ticks=%u",sent,down,before,CityUp(kFelled),most,quiet>=120,sunk,since);
        Next();return false;
    }
    if(phase==2) {
        if(++since<5)return false;
        RowTen("fall");RowLong();
        Next();return false;
    }
    if(!Photo("city-fall"))return false;
    Row("VXCITY sum failed=%u waited=%u taken=%u commit_worst=%.3f tick_worst=%.3f plain=%.3f plain_cpu=%.3f take=%.3f take_cpu=%.3f worker_worst=%.3f gpu=%.3f cpu_mb=%.2f gpu_mb=%.2f",failedSum,mostWaited,counted.taken,worstCommit,worstTick,plainTick,plainCpu,takeTick,takeCpu,worstWorker,worstGpu,
        static_cast<double>(counted.cpuBytes)/1048576,static_cast<double>(counted.gpuBytes)/1048576);
    RowHeard();
    return true;
}
// ---- The big world (bigworld_voxel.py): `mode=world` on a place, `mode=shift` on the range ----
void RowSum(const char* of) noexcept {
    Row("%s sum failed=%u waited=%u taken=%u commit_worst=%.3f tick_worst=%.3f plain=%.3f plain_cpu=%.3f take=%.3f take_cpu=%.3f worker_worst=%.3f gpu=%.3f cpu_mb=%.2f gpu_mb=%.2f",of,failedSum,mostWaited,counted.taken,worstCommit,worstTick,
        plainTick,plainCpu,takeTick,takeCpu,worstWorker,worstGpu,static_cast<double>(counted.cpuBytes)/1048576,static_cast<double>(counted.gpuBytes)/1048576);
}
// All blocks of the runtime's that fell, whoever's: f(body, its extent).
template<class F> void EachFallen(F&& f) noexcept {
    for(std::uint32_t i=0,n=BodyCount();i<n;++i) {
        const Byte* const x=BodyAt(i);
        if(!Live(x,i))continue;
        const std::uint32_t id=At<std::uint32_t>(x,0x50);
        Extent e;
        if(api.voxelFallen(id) && InWorld(id) && ExtentOf(x,&e))f(x,e);
    }
}
// Far off, where the place's buildings are drawn merged, group by group (but for a group one of which is broken: each of it by itself then): the
// felled one must not be up again there, the untouched one, merged, must be seen. Further, till their blocks are let go. Then back: what is
// broken is broken as it was, by the same rays, and drawn so.
constexpr int kKeptRays=600;
struct Kept { float a[3],c[3],was;bool torn; } keptRays[kKeptRays];int keptCount=0;
float wasUp[kBuildings]{},frameThen[kBuildings][16]{};
// How many places of the last picture are in the box of one of them, by its frame of before: in its upper part, and in the lower; and of
// those above how many nothing was drawn at from the same eye when it had just been felled. A street's houses touch: their roofs are in its box.
constexpr float kFarSame=0.5f;                   // m along the line of sight: a roof merged is the roof that stands by itself
SeenBefore asFelled;
bool InBox(int which,const float* p,float* up) noexcept {
    const float* const m=frameThen[which];
    const CityBuilding& c=cityBuildings[which];
    float l[3];
    for(int r=0;r<3;++r)l[r]=(p[0]-m[12])*m[4*r]+(p[1]-m[13])*m[4*r+1]+(p[2]-m[14])*m[4*r+2];
    *up=l[1];
    return l[0]>=c.low[0]-0.5f && l[0]<=c.high[0]+0.5f && l[2]>=c.low[2]-0.5f && l[2]<=c.high[2]+0.5f && l[1]>=1 && l[1]<=c.high[1]+1;
}
void KeepFelled() {
    float eye[3];
    if(!depthSeen.Eye(eye))return;
    asFelled.Begin(depthSeen);
    const int x0=static_cast<int>(depthSeen.port[0]),y0=static_cast<int>(depthSeen.port[1]);
    for(int y=y0;y<y0+static_cast<int>(depthSeen.port[3]);++y)for(int x=x0;x<x0+static_cast<int>(depthSeen.port[2]);++x) {
        float p[3],up;
        if(depthSeen.Drawn(x,y,p) && InBox(kFelled,p,&up))asFelled.Set(x,y,Apart(eye,p));
    }
}
void RowFar(int which) noexcept {
    const CityBuilding& c=cityBuildings[which];
    const float half=(std::max(c.low[1],0.0f)+c.high[1])/2;
    int upper=0,lower=0,anew=0;
    float eye[3];
    if(!depthSeen.Eye(eye)){Row("VXWORLD far building=%d none why=eye",which);return;}
    const int x0=static_cast<int>(depthSeen.port[0]),y0=static_cast<int>(depthSeen.port[1]);
    for(int y=y0;y<y0+static_cast<int>(depthSeen.port[3]);++y)for(int x=x0;x<x0+static_cast<int>(depthSeen.port[2]);++x) {
        float p[3],up;
        if(!depthSeen.Drawn(x,y,p) || !InBox(which,p,&up))continue;
        ++(up>half+1 ? upper : lower);
        if(which==kFelled && up>half+1)anew+=!asFelled.Still(depthSeen,x,y,Apart(eye,p),1,kFarSame);
    }
    const float* const m=frameThen[which];
    if(which!=kFelled)Row("VXWORLD far building=%d upper=%d lower=%d away=%.0f",which,upper,lower,Apart(eye,m+12));
    else if(asFelled.wide)Row("VXWORLD far building=%d upper=%d new=%d lower=%d away=%.0f",which,upper,anew,lower,Apart(eye,m+12));
    else Row("VXWORLD far building=%d none why=no-picture-as-felled",which);
}
bool FarFrom(int which,bool fresh) {              // since: from 1 on. True: over. `fresh`: he is still there, and it is kept for later
    const float* const m=frameThen[which];
    if(since==1) {
        const float dx=start[0]+farAt[0]-m[12],dz=start[2]+farAt[1]-m[14],n=std::max(std::hypot(dx,dz),1.0f);
        const float eye[3]={m[12]+dx/n*220,m[13]+170,m[14]+dz/n*220},at[3]={m[12],m[13]+CityHeight(which)/2,m[14]};
        Look(eye,at);InterlockedExchange(&watching,1);
        return false;
    }
    if(since<100)return false;
    if(since==100){std::memcpy(depthEye,looked,sizeof(depthEye));InterlockedExchange(&depthIs,1);return false;}
    const LONG is=InterlockedCompareExchange(&depthIs,0,0);
    if(is<3 && since<400)return false;
    if(since<1000) {
        if(is==3){if(fresh)KeepFelled();else RowFar(which);}
        else Row("VXWORLD %s building=%d none why=%s",fresh ? "near" : "far",which,is==4 ? depthWhy : "never");
        InterlockedExchange(&depthIs,0);since=1000;
    }
    return Photo(fresh ? "world-near-felled" : which==kFelled ? "world-far-felled" : "world-far-apart");
}
// The three as the plugin has them put up, each by itself (1) or not, and how far off the player is.
void RowAway(const char* what,const float* at) noexcept {
    float off[kWorldBuildings];
    for(int k=0;k<kWorldBuildings;++k)off[k]=std::hypot(at[0]-frameThen[k][12],at[2]-frameThen[k][14]);
    Row("VXWORLD %s holed=%d felled=%d apart=%d ticks=%u at=%.0f,%.0f off=%.0f,%.0f,%.0f",what,buildings[kHoled].object!=nullptr,buildings[kFelled].object!=nullptr,buildings[kApart].object!=nullptr,since,at[0],at[2],off[0],off[1],off[2]);
}
bool WorldFar(unsigned) {
    static unsigned none=0,quiet=0;
    ++since;
    switch(phase) {
    case 0: {
        if(!CityReady("far") || !api.warp || !api.voxelTorn || !endHooked)return true;
        float eye[3],at[3];
        CityEye(kHoled,30,eye,at);
        keptCount=0;asFelled=SeenBefore{};none=quiet=0;
        for(int i=0;i<6000 && keptCount<kKeptRays;++i) {
            Kept k{};
            float p[3];
            PlaceIn(kHoled,Random(0,1),Random(0,1),Random(0,1),p);
            if(i&1)for(int n=0;n<3;++n)p[n]=cityHole.point[n]+Random(-4,4);
            for(int n=0;n<3;++n){k.a[n]=eye[n];k.c[n]=eye[n]+(p[n]-eye[n])*1.3f;}
            float a[3],c[3];
            Local(buildings[kHoled],k.a,a);Local(buildings[kHoled],k.c,c);
            if(!api.voxelRay(keys[kHoled],a,c,&k.was))continue;
            const float n=Apart(k.a,k.c);
            float before[3],behind[3];
            for(int q=0;q<3;++q){before[q]=a[q]+(c[q]-a[q])*(k.was-0.05f)/n;behind[q]=a[q]+(c[q]-a[q])*(k.was+0.05f)/n;}
            k.torn=api.voxelTorn(keys[kHoled],before,behind);
            keptRays[keptCount++]=k;
        }
        for(int k=0;k<buildingCount;++k){std::memcpy(frameThen[k],buildings[k].object+0x60,64);wasUp[k]=CityUp(k);}
        Next();return false;
    }
    case 1:
        if(!FarFrom(kFelled,true))return false;
        LookAway();
        Next();return false;
    case 2: {
        const float at[3]={start[0]+farAt[0],start[1]+80,start[2]+farAt[1]};
        api.warp(player,at);
        if(since%30==0)FindBuildings();
        none=buildings[kApart].object ? 0 : none+1;                     // a broken one's group is never merged: it stands by itself for good
        if(since<60*60 && none<60*10)return false;
        RowAway("away",at);
        Next();return false;
    }
    case 3:case 4: {
        const float at[3]={start[0]+farAt[0],start[1]+80,start[2]+farAt[1]};
        api.warp(player,at);
        if(FarFrom(phase==3 ? kFelled : kApart,false)){Next();none=0;}
        return false;
    }
    case 5: {
        // Out of the place. The blocks round its middle, 2 km each way, are never let go (streamworld_logic.h AppendCore), and the three stand
        // on those: they stay, however far he is. That a state is taken up again is AccShift's to see, on a field that does leave.
        if(since==1)LookAway();
        const float at[3]={start[0]+goneAt[0],start[1]+80,start[2]+goneAt[1]};
        api.warp(player,at);
        if(since%30==0)FindBuildings();
        int there=0;
        for(const Building& b:buildings)there+=b.object!=nullptr;
        none=there ? 0 : none+1;
        if(since<60*10 && none<60*3)return false;
        RowAway("gone",at);
        Next();return false;
    }
    case 6: {
        const float over[3]={start[0],start[1]+60,start[2]};        // held in the air until the ground is laid under him again
        api.warp(player,over);
        if(since%30==0)FindBuildings();
        const bool there=buildings[kHoled].object && buildings[kApart].object;       // of the felled one there may be nothing left
        quiet=there && !counted.moving && api.voxelStands(keys[kHoled]) ? quiet+1 : 0;
        if(since<60*40 && quiet<120)return false;
        const float down[3]={start[0],GroundAt(start[0],start[2])+0.1f,start[2]};
        if(down[1]>-9000)api.warp(player,down);
        Row("VXWORLD back there=%d felled=%d ticks=%u moving=%u",there,buildings[kFelled].object!=nullptr,since,counted.moving);
        if(!there)return true;
        int same=0,stayed=0,torn=0,fallen=0;
        for(int i=0;i<keptCount;++i) {
            const Kept& k=keptRays[i];
            float a[3],c[3],grid=-1;
            Local(buildings[kHoled],k.a,a);Local(buildings[kHoled],k.c,c);
            const bool met=api.voxelRay(keys[kHoled],a,c,&grid);
            const Hit h=CastBoth(k.a,k.c);
            if(h.distance>=0 && (api.voxelFallen(h.body) || OwnerOf(h.body)!=buildings[kHoled].object)){++fallen;continue;}
            stayed+=met && std::fabs(grid-k.was)<=0.02f;
            same+=met && h.distance>=0 && std::fabs(grid-h.distance)<=0.02f;
            torn+=k.torn;
        }
        Row("VXWORLD kept rays=%d kept=%d same=%d torn=%d aside=%d up=%.3f was=%.3f fell=%d apart=%.3f apart_was=%.3f apart_ours=%d",keptCount-fallen,stayed,same,torn,fallen,buildings[kFelled].object ? CityUp(kFelled) : 0.0f,wasUp[kFelled],
            api.voxelStands(keys[kFelled]),CityUp(kApart),wasUp[kApart],api.voxelStands(keys[kApart]));
        Next();return false;
    }
    case 7:case 8:
        --since;                                 // DepthFrom counts them itself
        if(!CityDepth(kBack,phase-7))return false;
        Next();return false;
    default:
        if(since==1)CityLook(kHoled,35);
        if(!Photo("world-back"))return false;
        RowSum("VXWORLD");
        return true;
    }
}
void EndFar() noexcept { EndDepth();LookAway(); }

// The origin moved while blocks are in the air. It moves when he is far from it: so out first, by which it comes to lie kilometres from the
// field, then back, and with the next flight asked for it moves to where he stands, at the field. Ten houses' feet are blown away till it does.
struct Flying { std::uint32_t id;float low[3]; };
std::vector<Flying> flyingWere,flyingNow;
bool AccShift(unsigned) {
    constexpr int kHouses=10,kEach=8,kApartTicks=6;
    static unsigned epochWas=0;static int sent=0,tried=0;static bool moved=false,raysDue=false,inAir=false;static unsigned settled=0;static MoveAsk ask;
    ++since;
    if(phase==0) {
        if(since==1 && (!Ready("shift") || !api.warp || !api.origin || !endHooked)){Row("VXSHIFT none");return true;}
        if(since==1){LookAway();sent=tried=0;}
        if(FlyOut("shift-out"))Next();
        return false;
    }
    player=api.player();
    if(!player){Row("VXSHIFT none: the player is gone");return true;}
    if(phase==1) {
        bool back=false;
        if(!ComeBack(&back))return false;
        const auto now=api.origin();
        Row("VXSHIFT out epoch=%u was=%u back=%d",now.epoch,originThen.epoch,back);
        if(!back || now.epoch==originThen.epoch)return true;
        Next();return false;
    }
    const Building& b=buildings[0];
    if(phase==2) {                               // a hole of its own, for what must be right after it
        if(since==60) {
            const float at[3]={b.place[0]+kPersonX,b.place[1]+1.5f,b.place[2]-kBlock[2]/2};
            api.blast(player,at,kBlow,kBlowDamage);
        }
        if(since<60*8)return false;
        Row("VXSHIFT holed ours=%d",api.voxelStands(keys[0]));
        RowGridRays(b,keys[0],"before",kPersonX);
        Next();return false;
    }
    if(phase==3) {
        if(since==1) {
            ToOpenGround();
            epochWas=api.origin().epoch;moved=raysDue=inAir=false;settled=0;ask=MoveAsk{};flyingWere.clear();
        }
        if(since>=60 && !moved && since%kApartTicks==0 && sent<kHouses*kEach) {
            const FootAim aim=FootAimAt(sent%kEach);
            const float x=start[0]-90+20*static_cast<float>(sent/kEach)+(aim.x-0.5f)*10,z=start[2]+90+(aim.z-0.5f)*8;
            const float p[3]={x,GroundUnder(x,startThen[1]+3,z)+1.5f,z};
            if(p[1]>-9000)api.blast(player,p,kBlow,kBlowDamage);
            ++sent;
        }
        flyingNow.clear();
        EachFallen([&](const Byte* x,const Extent& e){if(!(At<std::uint32_t>(x,0x54)&kIsStatic))flyingNow.push_back({At<std::uint32_t>(x,0x50),{e.low[0],e.low[1],e.low[2]}});});
        // The move comes a third to two thirds of a second after the flight is asked for: asked when enough is on its way down, and blown on till then.
        if(ask.Due(static_cast<int>(flyingNow.size()),since,sent>=kHouses*kEach)){Row("VXSHIFT ask moving=%zu sent=%d since=%u",flyingNow.size(),sent,since);Fly("shift-mid");}
        const auto now=api.origin();
        if(ask.asked && !moved && now.epoch!=epochWas) {
            const float was[2]={start[0],start[2]};
            StartNow();
            const float off[3]={start[0]-was[0],0,start[2]-was[1]};
            int stayed=0;float most=0;
            for(const Flying& f:flyingWere)for(const Flying& g:flyingNow)if(g.id==f.id) {
                const float due[3]={f.low[0]+off[0],f.low[1]+off[1],f.low[2]+off[2]};
                ++stayed;most=std::max(most,Apart(due,g.low));
            }
            Row("VXSHIFT moved epoch=%u was=%u by=%.0f,%.0f moving=%zu kept=%d apart=%.3f sent=%d",now.epoch,epochWas,off[0],off[2],flyingWere.size(),stayed,most,sent);
            moved=raysDue=true;inAir=!flyingWere.empty();
        }
        // Its object is made again after the move, a tick or a few later: as soon as there is one.
        if(raysDue) {
            FindBuildings();
            if(b.object){RowGridRays(b,keys[0],"shifted",kPersonX);raysDue=false;}
        }
        flyingWere.swap(flyingNow);
        if(!ask.asked || !Flown())return false;
        if(!moved){Row("VXSHIFT none: the origin did not move");return true;}
        Next();return false;
    }
    if(phase==4) {
        bool back=false;
        if(!ComeBack(&back))return false;
        Row("VXSHIFT back there=%d epoch=%u",back,api.origin().epoch);
        if(!back)return true;
        if(!inAir && ++tried<3 && sent<kHouses*kEach){phase=2;Next();return false;}      // all of it was down as the origin moved: once more, with the houses that are left
        Next();return false;
    }
    if(phase==5) {
        settled=counted.moving ? 0 : settled+1;
        if(since<60*30 && settled<120)return false;
        int all=0,sunk=0,moving=0;
        EachFallen([&](const Byte* x,const Extent& e) {
            const float ground=GroundUnder((e.low[0]+e.high[0])/2,e.high[1]+2,(e.low[2]+e.high[2])/2);
            ++all;sunk+=ground<-9000 || e.high[1]<ground-1;moving+=!(At<std::uint32_t>(x,0x54)&kIsStatic);
        });
        Row("VXSHIFT lies bodies=%d sunk=%d moving=%d ours=%d",all,sunk,moving,api.voxelStands(keys[0]));
        RowGridRays(b,keys[0],"back",kPersonX);
        Next();return false;
    }
    if(phase<=8) {
        --since;                                 // DepthFrom counts them itself; phase%3 is which view
        if(!BlockFrom(1))return false;
        Next();return false;
    }
    if(since==1) {
        const float eye[3]={start[0],startThen[1]+45,start[2]+10},at[3]={start[0],startThen[1],start[2]+90};
        Look(eye,at);
    }
    if(!Photo("shift-back"))return false;
    RowSum("VXSHIFT");
    return true;
}
// Five lines, a building each: its record, its place from the player's start (x, z), the low and the high corner of its box (m); and the
// first one's own triangles. What is wrong with them, null: nothing. A place's: three lines, the key as the runtime has it (hex) for the
// record, and a last one, how far from the start (x, z) none of them stands by itself.
const char* ReadCity() {
    std::ifstream in(std::filesystem::path(folder)/L"city.txt");
    for(int k=0;inWorld && k<kWorldBuildings;++k) {
        CityBuilding& c=cityBuildings[k];
        in>>std::hex>>keys[k]>>std::dec>>cityField[k][0]>>cityField[k][1];
        for(float& v:c.low)in>>v;
        for(float& v:c.high)in>>v;
    }
    if(inWorld && !(in>>farAt[0]>>farAt[1]>>goneAt[0]>>goneAt[1]))return "no city.txt of three buildings and two places far off";
    for(int k=0;!inWorld && k<kBuildings;++k) {
        CityBuilding& c=cityBuildings[k];
        in>>c.record>>cityField[k][0]>>cityField[k][1];
        for(float& v:c.low)in>>v;
        for(float& v:c.high)in>>v;
        if(!in || c.record<0)return "no city.txt of five buildings";
        keys[k]=static_cast<crew::voxel::BuildingKey>(c.record)+1;      // src/voxel_city.h CityKey
    }
    if(!inWorld) {
        std::string word;
        std::size_t bars=0,spaces=0;
        rail=Rail{};
        in>>word>>rail.record;
        if(rail.record>=0) {
            in>>bars>>spaces;
            if(!in || bars>200 || spaces>200)return "no rail in city.txt";
            const auto place=[&](Rail::Place& p) { for(float& v:p)in>>v; };
            place(rail.stand);in>>rail.out[0]>>rail.out[1];place(rail.top);place(rail.beside);
            rail.bars.resize(bars);rail.between.resize(spaces);
            for(auto* const of:{&rail.bars,&rail.between})for(Rail::Place& p:*of)place(p);
        }
        if(!in || word!="rail")return "no rail in city.txt";
    }
    std::ifstream model(std::filesystem::path(folder)/L"city_model.bin",std::ios::binary|std::ios::ate);
    const auto size=static_cast<std::streamoff>(model.tellg());
    if(!model || size<=0 || size%36)return "no city_model.bin of triangles";
    std::vector<float> corners(static_cast<std::size_t>(size)/4);
    model.seekg(0);
    if(!model.read(reinterpret_cast<char*>(corners.data()),size))return "city_model.bin could not be read";
    // A model of another building, or in another unit, is as good as none; and one of kilometres is never done with being sorted into cubes.
    if(!OfThatSize(corners,cityBuildings[kHoled].low,cityBuildings[kHoled].high))return "city_model.bin is not as large as its building";
    cityModel.Take(std::move(corners));
    return nullptr;
}
struct Item { const char* name;unsigned most;bool(*step)(unsigned);void(*end)() noexcept;std::uint32_t uses,after;bool damaged=false; };      // damaged: of buildings the runtime has
bool P2Step(unsigned t) { return P2(t); }
bool P3cStep(unsigned t) { return P3c(t); }
bool P8Step(unsigned t) { return P8(t); }
// What two items cannot both have: the camera and the draws' tables, the soldier's keys, the physics steps' time, the count of hits,
// the vehicle.
constexpr std::uint32_t kView=1,kKeys=2,kSteps=4,kHits=8,kCar=16,kAll=0xFFFFFFFFu;
template<int N> constexpr std::uint32_t After(const Item(&list)[N],std::initializer_list<const char*> names) noexcept {
    std::uint32_t bits=0;
    for(const char* const name:names)for(int i=0;i<N;++i) {
        const char* a=list[i].name;const char* b=name;
        while(*a && *a==*b){++a;++b;}
        if(*a==*b)bits|=1u<<i;
    }
    return bits;
}
void Nothing() noexcept {}
// The gates first on what they need; what could take the launch down with it last. Ticks: 60 a second. The names in this order are
// voxel_judge.py's runs(ITEMS).
constexpr std::size_t kMostItems=32;             // the bits of Item::after
Item kItems[]={
    {"P2",60*45,&P2Step,&EndDraws,kView,0},{"P1",60*70,&P1,&EndP1,kView|kKeys,0},{"P1V",60*40,&P1v,&EndP1v,kCar,0},{"P1B",60*25,&P1b,&EndP1b,kHits,0},
    {"P3",60*30,&P3,&EndDraws,kView,0},{"P3C",60*30,&P3cStep,&Nothing,0,0},{"P2B",60*25,&P2b,&EndDraws,kView,0},{"P6",60*80,&P6,&EndDraws,kView,0},
    {"A1",60*45,&A1,&EndA1,kView,0},{"P4",60*45,&P4,&EndP4,kSteps,0},{"A2",60*15,&A2,&EndA2,0,0},{"A2M",60*5,&A2m,&EndA2m,0,0},{"P7",60*15,&P7,&EndP7,kSteps,0},
    {"P8",60*75,&P8Step,&EndP8,0,0},{"P5",60*25,&P5,&EndP5,kHits,0},
};
bool AccHeap(unsigned) {
    const Building& b=buildings[1];
    ++since;
    if(phase==0) {
        if(since==1) {
            if(!Ready("heap") || !endHooked)return true;
            LookAway();PersonBack(buildings[0]);
            saw=Saw::Bay(kHeapX,-kBlock[2]/2,kHeapHalf);sawn=0;seenFalling=0;quietAt=0;
            const float at[3]={b.place[0]+kHeapX,b.place[1]+1.5f,b.place[2]-kBlock[2]/2};
            api.blast(player,at,kBlow,kBlowDamage);
        }
        if(since<120)return false;
        Next();return false;
    }
    if(phase==1) {
        if(!heap.asked)Sawing(b);
        int moving=0;
        EachOf(b,true,[&](const Byte* x){const std::uint32_t f=At<std::uint32_t>(x,0x54);if(!(f&kIsStatic)){++moving;movingFilter=FilterOf(x);}});
        seenFalling=std::max(seenFalling,moving);
        quietAt=moving ? 0 : quietAt+1;
        if(!heap.asked && since<900 && !(since>150 && seenFalling && quietAt>=60))return false;
        if(!HeapNow(b,&heapMiddle))return false;
        float at[3];
        been=Been{};troddenId=kNone;
        const bool spot=BlockSpot(b,kPutSize+0.2f,at,true);
        Row("VXACC heap fell=%d columns=%d raised=%d grid=%d agree=%d blocks=%d spot=%d x=%.2f",seenFalling,heap.columns,heap.raised,heap.grid,heap.agree,liesThere,spot,heapMiddle);
        Next();return false;
    }
    if(phase==2) {
        if(!Tread(b))return false;
        PersonBack(buildings[0]);
        Next();since=0;return false;
    }
    --since;                                     // DepthFrom counts them itself
    Extent box;
    box.low[0]=b.place[0]+heapMiddle-kHeapHalf;box.high[0]=b.place[0]+heapMiddle+kHeapHalf;box.low[1]=b.place[1]+0.3f;box.high[1]=b.place[1]+2;
    box.low[2]=b.place[2]-kBlock[2]/2;box.high[2]=box.low[2]+5;
    constexpr float kAway[3]={7,20,60};
    const bool block=heap.raised<8 && troddenId!=kNone;      // no rubble to look at: the block that was trodden
    if(block)box=trodden;
    const float d=kAway[phase-3],at[3]={(box.low[0]+box.high[0])/2,block ? (box.low[1]+box.high[1])/2 : b.place[1]+1,block ? (box.low[2]+box.high[2])/2 : box.low[2]+1.5f},
                eye[3]={at[0],at[1]+(block ? 0.45f : 0.3f)*d,at[2]-(block ? 0.84f : 0.95f)*d};
    if(!DepthFrom(3,phase-3,1,box,block ? troddenId : kNone,eye,at))return false;
    if(phase==5)return true;
    Next();return false;
}
void EndHeap() noexcept { EndBlock();EndDepth(); }
// What a blast leaves on the ground and on people beside a building of ours, where the stock's mark is kept off, and far from all of
// them, where it is not. The rows of the marks themselves are the plugin's (src/voxel_mark.cpp). The soot is looked at with and without it,
// moments apart: against a picture from before the blast, what rubble came to lie on the ground there, each time elsewhere, is in it too.
bool AccMarks(unsigned) {
    constexpr float kMark=4;                     // the blasts' radius, m
    static float soot=-1;
    const Building& b=buildings[kWay];
    // The wall the sun is on, and what is before it: a hole, its soot and somebody just beside, in one view.
    static float face=0;                         // its x
    const float z=b.place[2],g=GroundAt(b.place[0]-9,z);
    if(phase==0 && !since && b.object) {
        const float a[3]={b.place[0]-15,g+1.5f,z},c[3]={b.place[0],g+1.5f,z};
        const Hit h=CastBoth(a,c);
        face=h.distance>=0 && OwnerOf(h.body)==b.object ? h.point[0] : b.place[0]-5;
    }
    const float x=face;
    const float man[3]={x-2.5f,GroundAt(x-2.5f,z+2.5f)+0.1f,z+2.5f},aside[3]={x-32,GroundAt(x-32,z-20)+0.1f,z-20};
    const float ox=start[0]-50,oz=start[2]-60,og=GroundAt(ox,oz);      // 30 m and more from every building of the field
    const auto view=[](float ex,float ey,float ez,float ax,float ay,float az) { const float eye[3]={ex,ey,ez},at[3]={ax,ay,az};Look(eye,at); };
    const auto ground=[&] { view(x-5,g+7,z-3,x-1,g,z); };
    const auto box=[](const char* name,float bx,float by,float bz,float half,float low,float high) {
        const float lo[3]={bx-half,by+low,bz-half},hi[3]={bx+half,by+high,bz+half};
        RowBox("ACC",name,lo,hi);
    };
    ++since;
    soot=std::max(soot,counted.sootMs);
    switch(phase) {
    case 0:                                      // somebody before the house
        if(since==1){if(!Ready("marks") || !b.object || !api.warp || !api.voxelSootShown)return true;soot=-1;LookAway();api.warp(player,man);view(x-10,g+4.5f,z-3,x-1,g+0.8f,z+0.7f);}
        if(since<90 || !Photo("acc-marks-man-before"))return false;
        Next();return false;
    case 1:                                      // away from it, and back when the smoke has gone
        if(since==1)api.warp(player,aside);
        if(since==40){const float at[3]={x,g+1,z};api.blast(player,at,kBlow,kBlowDamage);}
        if(since==600)api.warp(player,man);
        if(since<690 || !Photo("acc-marks-man"))return false;
        box("man",man[0],man[1],man[2],0.2f,0.4f,1.5f);
        box("soot",x-0.9f,g,z-0.2f,0.5f,0,0.1f);
        Next();return false;
    case 2:
        if(since==1)api.voxelSootShown(false);
        if(!Photo("acc-marks-man-bare"))return false;
        api.voxelSootShown(true);
        Next();return false;
    case 3:                                      // the hole from near by, and the ground before it
        if(since==1){api.warp(player,aside);view(x-6,g+2.5f,z-2,x,g+1,z);}
        if(since<30 || !Photo("acc-marks-breach"))return false;
        Next();return false;
    case 4:                                      // with nobody in the picture: no model's mesh is drawn in such a view
        if(since==1)ground();
        if(!Photo("acc-marks-ground"))return false;
        box("alone",x-0.9f,g,z-0.2f,0.5f,0,0.1f);
        Next();return false;
    case 5:
        if(since==1)api.voxelSootShown(false);
        if(!Photo("acc-marks-ground-bare"))return false;
        api.voxelSootShown(true);
        Next();return false;
    case 6:
        if(since==1)view(ox+4,og+6,oz-9,ox,og,oz);
        if(!Photo("acc-marks-open-before"))return false;
        Next();return false;
    default:
        if(since==1){const float at[3]={ox,og+0.3f,oz};api.blast(player,at,kMark,kBlowDamage);}
        if(since<600 || !Photo("acc-marks-open"))return false;
        box("open",ox,og,oz,1,0,0.1f);
        Row("VXACC marks at=%.1f,%.1f,%.1f open=%.1f,%.1f,%.1f soot=%.3f",x,g+1,z,ox,og,oz,soot);
        return true;
    }
}
void EndMarks() noexcept { if(api.voxelSootShown)api.voxelSootShown(true);LookAway(); }
Item kAcceptItems[]={
    {"self",60*400,&AccSelf,&LookAway,kAll,0},
    {"idle",60*15,&AccIdle,&EndTen,kAll,0},{"whole",60*60,&AccWhole,&EndDepth,kAll,0},{"stock",60*70,&AccStock,&Nothing,kAll,0},{"person",60*40,&AccPerson,&EndPerson,kView|kKeys,0,true},{"block",60*110,&AccBlock,&EndBlock,kCar|kHits|kKeys,0,true},
    {"fallen",60*40,&AccFallen,&EndDepth,kAll,0,true},
    {"bullets",60*20,&AccBullets,&EndBullets,kHits,0,true},{"drive",60*40,&AccDrive,&Nothing,kCar|kHits,0,true},{"A2M",60*5,&A2m,&EndA2m,0,0},
    {"touching",60*5,&AccTouching,&EndTouching,0,0},{"picture",60*40,&AccPicture,&EndDepth,kAll,0,true},{"layers",60*200,&AccLayers,&EndLayers,kAll,0,true},{"beyond",60*40,&AccBeyond,&EndDraws,kAll,0,true},
    {"vista",60*15,&AccVista,&EndTen,kAll,0,true},{"ten",60*80,&AccTen,&EndTen,kAll,0,true},{"vista2",60*15,&AccVista,&EndTen,kAll,0,true},{"away",60*110,&AccAway,&Nothing,kAll,0,true},
    {"under",60*40,&AccUnder,&Nothing,kAll,0,true},{"sides",60*60,&AccSides,&EndDepth,kAll,0,true},{"heap",60*90,&AccHeap,&EndHeap,kAll,0,true},
    {"marks",60*90,&AccMarks,&EndMarks,kAll,0,true},
};
Item kCityItems[]={
    {"script",60*210,&CityScript,&LookAway,kAll,0},{"stocks",60*65,&CityStocks,&LookAway,kAll,0},{"whole",60*60,&CityWhole,&EndDepth,kAll,0},{"hole",60*130,&CityHole,&EndDepth,kAll,0},
    {"fall",60*140,&CityFall,&EndTen,kAll,0},{"rail",60*60,&CityRail,&LookAway,kAll,0},
};
Item kWorldItems[]={
    {"whole",60*60,&CityWhole,&EndDepth,kAll,0},{"hole",60*130,&CityHole,&EndDepth,kAll,0},{"fall",60*140,&CityFall,&EndTen,kAll,0},{"far",60*300,&WorldFar,&EndFar,kAll,0},
};
Item kShiftItems[]={{"shift",60*300,&AccShift,&EndDepth,kAll,0}};
void Order() noexcept {
    const auto after=[](auto& list,const char* name,std::initializer_list<const char*> names) {
        const std::uint32_t bits=After(list,names);
        for(Item& i:list)if(!std::strcmp(i.name,name))i.after=bits;
    };
    after(kItems,"P2B",{"P3"});after(kItems,"A1",{"P3"});
    after(kItems,"P5",{"P2","P1","P1V","P1B","P3","P3C","P2B","P6","A1","P4","A2","A2M","P7"});
    after(kCityItems,"stocks",{"script"});after(kCityItems,"whole",{"stocks"});after(kCityItems,"hole",{"whole"});after(kCityItems,"fall",{"hole"});after(kCityItems,"rail",{"fall"});
    after(kWorldItems,"hole",{"whole"});after(kWorldItems,"fall",{"hole"});after(kWorldItems,"far",{"fall"});
    after(kAcceptItems,"idle",{"self"});after(kAcceptItems,"whole",{"idle"});after(kAcceptItems,"stock",{"whole"});after(kAcceptItems,"person",{"stock"});after(kAcceptItems,"block",{"person"});after(kAcceptItems,"fallen",{"block"});after(kAcceptItems,"bullets",{"fallen"});after(kAcceptItems,"drive",{"bullets"});
    after(kAcceptItems,"A2M",{"idle"});after(kAcceptItems,"touching",{"idle"});after(kAcceptItems,"picture",{"person","drive"});after(kAcceptItems,"layers",{"picture"});after(kAcceptItems,"beyond",{"layers"});
    after(kAcceptItems,"vista",{"beyond"});after(kAcceptItems,"ten",{"vista"});after(kAcceptItems,"vista2",{"ten"});after(kAcceptItems,"away",{"vista2"});after(kAcceptItems,"under",{"away"});after(kAcceptItems,"sides",{"under"});after(kAcceptItems,"heap",{"sides"});after(kAcceptItems,"marks",{"heap"});
}
const Item* items=kItems;
int itemCount=static_cast<int>(std::size(kItems));
static_assert(std::size(kItems)<=kMostItems && std::size(kAcceptItems)<=kMostItems && std::size(kCityItems)<=kMostItems && std::size(kWorldItems)<=kMostItems);
Is itemIs[kMostItems]{};
struct Run { int phase=0;unsigned since=0,ticks=0; } runs[kMostItems];
bool Wanted(const char* name) noexcept { for(int i=0;i<itemCount;++i)if(!std::strcmp(items[i].name,name))return itemIs[i]!=Is::unwanted;return false; }

int Fault(EXCEPTION_POINTERS* e,const char* where) noexcept {
    const auto at=reinterpret_cast<std::uintptr_t>(e->ExceptionRecord->ExceptionAddress);
    const auto base=reinterpret_cast<std::uintptr_t>(image);
    const bool touched=e->ExceptionRecord->ExceptionCode==EXCEPTION_ACCESS_VIOLATION && e->ExceptionRecord->NumberParameters>=2;
    Row("VXPROBE fault in=%s code=%lx at=%s%zx touched=%zx thread=%lu",where,e->ExceptionRecord->ExceptionCode,at-base<0x22CE000 ? "EDF+" : "",
        at-base<0x22CE000 ? at-base : at,touched ? static_cast<std::size_t>(e->ExceptionRecord->ExceptionInformation[1]) : std::size_t{0},GetCurrentThreadId());
    return EXCEPTION_EXECUTE_HANDLER;
}
int Guarded(const Item& item,unsigned t) noexcept {      // 0 goes on, 1 over, 2 a fault
    __try { return item.step(t) ? 1 : 0; } __except(Fault(GetExceptionInformation(),item.name)) { return 2; }
}
bool GuardedCall(void(*f)() noexcept,const char* name) noexcept {
    __try { f();return true; } __except(Fault(GetExceptionInformation(),name)) { return false; }
}
bool GuardedWatch(unsigned t) noexcept {
    __try { Watchers(t);return true; } __except(Fault(GetExceptionInformation(),"P8 paths")) { return false; }
}

enum class Stage { idle,waiting,settling,running,over };
volatile LONG armed=0;
Stage stage=Stage::idle;
bool watchWalkers=true;
float givenPlayer[2]{};bool given=false;
using WorldStepFn=void(__fastcall*)(void*);
WorldStepFn nextWorldStep=nullptr;

// The streamed ground comes seconds after the player, who falls meanwhile and is left on the spare tiles 600 m under it. Nothing is
// measured before he has stood on the map's own for a second: put back on it until he does.
Footing footing;bool footed=false;unsigned prepared=0,warps=0;
void Stand() noexcept {
    const float* const p=PlaceOf(player);
    const float ground=GroundAt(p[0],p[2]);
    footed=ground>-9000 && footing.See(p[1],ground);
    if(!footed && ground>-9000 && std::fabs(p[1]-ground)>1.5f && ticks%30==0 && api.warp) {
        const float at[3]={p[0],ground+0.1f,p[2]};
        warps+=api.warp(player,at) ? 1u : 0u;
    }
    if(footed || ticks==60*40-1)Row("VXPROBE ground ready=%d ticks=%u y=%.2f ground=%.2f warps=%u",footed,ticks,p[1],ground,warps);
}
void Prepare() noexcept {
    std::memcpy(start,PlaceOf(player),12);
    if(given){start[0]=givenPlayer[0];start[2]=givenPlayer[1];}
    Row("VXPROBE start player=%.2f,%.2f,%.2f ground=%.2f vehicle=%d",PlaceOf(player)[0],PlaceOf(player)[1],PlaceOf(player)[2],GroundAt(start[0],start[2]),FindVehicle()!=nullptr);
    FindBuildings();
}
// What the probe is at, in a line: what it waits for, or the items that run.
void Doing(char* out,std::size_t size) noexcept {
    if(stage==Stage::waiting)std::snprintf(out,size,"waits for the player%s",player ? "'s world" : "");
    else if(stage==Stage::settling && !prepared)std::snprintf(out,size,"waits for the ground under the player held=%u of 60",footing.held);
    else if(stage==Stage::settling) {
        int there=0;for(const Building& b:buildings)there+=b.object!=nullptr;
        std::snprintf(out,size,"waits for the buildings there=%d of %d",there,buildingCount);
    } else {
        std::size_t used=0;
        out[0]=0;
        for(int i=0;i<itemCount && used+80<size;++i)if(itemIs[i]==Is::running)
            used+=static_cast<std::size_t>(std::snprintf(out+used,size-used,"%s%s phase=%d since=%u ticks=%u",used ? ", " : "at ",items[i].name,runs[i].phase,runs[i].since,runs[i].ticks));
        if(shotTicks>=0 && used+80<size)std::snprintf(out+used,size-used," photo=%s",shotName);
        if(!used)std::snprintf(out,size,stage==Stage::over ? "over" : "between two items");
    }
}
void Tick() noexcept {
    lastStepMs=stepMs;stepMs=0;
    ++ticks;
    // That the game goes on: by the clock, however slow its frames are (voxel_probe_run.py Watch: a minute without one ends it).
    static double beatAt=-1e9;static unsigned beats=0;
    if(const double now=Ms();now-beatAt>=5000) {
        char doing[320];
        Doing(doing,sizeof(doing));
        beatAt=now;Row("VXPROBE beat n=%u ticks=%u %s",++beats,ticks,doing);
    }
    switch(stage) {
    case Stage::waiting:
        player=api.player ? api.player() : nullptr;
        if(ticks>60*120){Row("VXPROBE stop: no player in two minutes");stage=Stage::over;Row("VXPROBE done");return;}
        if(!player || !World())return;
        stage=Stage::settling;ticks=0;
        return;
    case Stage::settling:
        if(!prepared) {
            if(!GuardedCall(&Stand,"ground"))footed=true;
            if(!footed && ticks<60*40)return;
            prepared=ticks;
            GuardedCall(&Prepare,"prepare");if(Wanted("P8"))GuardedCall(&LanesUp,"lanes");
            return;
        }
        if(ticks>prepared+30 && ticks%60==0) {
            GuardedCall(&FindBuildings,"buildings");
            int there=0;for(const Building& b:buildings)there+=b.object!=nullptr;
            if(there<buildingCount && ticks<prepared+60*30)return;
            Row("VXPROBE buildings there=%d of %d after=%u",there,buildingCount,ticks);
            static bool hooked=false;            // once a launch: twice they would call themselves
            if(!hooked)GuardedCall(&InstallHooks,"hooks");
            hooked=true;
            GuardedCall(&CollectItems,"items");
            stage=Stage::running;
        }
        return;
    case Stage::running: {
        if(watchWalkers && Wanted("P8"))watchWalkers=GuardedWatch(ticks);
        if(accepting && api.totals)GuardedCall(&Count,"totals");
        if(takeoverIs<0)for(int i=0;i<itemCount;++i) {
            if((itemIs[i]!=Is::running && itemIs[i]!=Is::waiting) || !items[i].damaged)continue;
            if(itemIs[i]==Is::running)GuardedCall(items[i].end,items[i].name);
            Row("VXPROBE end %s why=no-takeover",items[i].name);
            itemIs[i]=Is::over;
        }
        StartItems([](int i){return Plan{items[i].uses,items[i].after};},itemIs,itemCount);
        for(int i=0;i<itemCount;++i) {
            if(itemIs[i]!=Is::running)continue;
            const Item& now=items[i];
            Run& run=runs[i];
            if(!run.ticks){Row("VXPROBE begin %s",now.name);if(now.uses&kView)shotTicks=-1;}
            phase=run.phase;since=run.since;
            runningItem=now.name;
            const int how=Guarded(now,run.ticks);
            run.phase=phase;run.since=since;
            if(!how && ++run.ticks<now.most)continue;
            const bool cleared=GuardedCall(now.end,now.name);
            Row("VXPROBE end %s why=%s phase=%d ticks=%u cleared=%d",now.name,how==1 ? "done" : how==2 ? "fault" : "late",run.phase,run.ticks,cleared);
            itemIs[i]=Is::over;
        }
        if(AllOver(itemIs,itemCount)) {
            InterlockedExchange(&watching,0);
            LookAway();
            if(accepting && roofsAt)RowHeard();
            Row("VXPROBE done after=%u",ticks);stage=Stage::over;
        }
        return;
    }
    default:return;
    }
}
void __fastcall WorldStepHook(void* self) {
    nextWorldStep(self);
    if(InterlockedCompareExchange(&armed,0,0))Tick();
}

bool PrintsMatch() noexcept {
    __try {
        const auto* const pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
        if(pe->FileHeader.TimeDateStamp!=0x678CCB46){say("VXPROBE refused: EDF.dll stamp %lx",pe->FileHeader.TimeDateStamp);return false;}
        for(const Print& p:kPrints)if(std::memcmp(image+p.at,p.bytes,p.size)){say("VXPROBE refused: EDF+%X is not what was read",p.at);return false;}
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// key=value out of `args`; false: not there.
bool Value(const char* args,const char* key,char* out,std::size_t size) noexcept {
    const char* const at=std::strstr(args,key);
    if(!at)return false;
    std::size_t n=std::strcspn(at+std::strlen(key)," \r\n");
    if(n>=size)return false;
    std::memcpy(out,at+std::strlen(key),n);out[n]=0;
    return n!=0;
}
// Whether what is asked for now has no item that ran before in this launch.
bool Other(const char* args) noexcept { return std::strstr(args," mode=world")!=nullptr && items==kShiftItems; }
// All that the last one left of its mission: the player, the buildings and the camera are gone with it.
void Anew() noexcept {
    InterlockedExchange(&armed,0);
    Sleep(200);                                  // a tick under way is over by then: the scene's own is a sixtieth
    InterlockedExchange(&watching,0);InterlockedExchange(&depthIs,0);InterlockedExchange(&shotAcked,0);
    footing=Footing{};footed=false;prepared=warps=0;flight=Flight{};
    for(Building& b:buildings)b=Building{};
    for(SeenBefore& f:foreign)f=SeenBefore{};
    for(Is& i:itemIs)i=Is{};
    for(Run& r:runs)r=Run{};
    player=nullptr;given=false;looking=false;shotTicks=-1;movedAt=0;inCity=accepting=false;
    failedSum=mostWaited=0;worstCommit=worstTick=worstWorker=plainTick=plainCpu=takeTick=takeCpu=0;worstGpu=worstSoot=-1;
}
}  // namespace

bool VoxelProbeCommand(unsigned char* edf,LogFn log,HoldKeyFn hold,const char* args) noexcept {
    while(*args==' ')++args;
    char text[MAX_PATH]{};
    if(!std::strncmp(args,"ack ",4)) {
        if(sscanf_s(args+4,"%31s",text,static_cast<unsigned>(sizeof(text)))==1 && !std::strcmp(text,shotName))InterlockedExchange(&shotAcked,1);
        return true;
    }
    if(std::strncmp(args,"start",5)){log("VXPROBE refused: %s",args);return false;}
    // A second one in the same launch: only of items that have not run, in another mission (theirs remember where they are).
    if(armed && (stage!=Stage::over || !Other(args))){log("VXPROBE refused: it runs once a launch");return false;}
    if(armed)Anew();
    image=edf;say=log;holdKey=hold;
    if(!PrintsMatch())return false;
    if(!Value(args,"out=",text,sizeof(text)) || !MultiByteToWideChar(CP_UTF8,0,text,-1,folder,MAX_PATH)){log("VXPROBE refused: no out=");return false;}
    if(std::strstr(args," mode=accept")) {
        accepting=true;expected=kAcceptField;buildingCount=kBuildings;items=kAcceptItems;itemCount=static_cast<int>(std::size(kAcceptItems));
        if(!Value(args,"keys=",text,sizeof(text)) || sscanf_s(text,"%llx,%llx,%llx,%llx,%llx",&keys[0],&keys[1],&keys[2],&keys[3],&keys[4])!=5){log("VXPROBE refused: mode=accept without keys=");return false;}
    }
    if(std::strstr(args," mode=shift")) {
        accepting=true;expected=kAcceptField;buildingCount=kBuildings;items=kShiftItems;itemCount=static_cast<int>(std::size(kShiftItems));
        if(!Value(args,"keys=",text,sizeof(text)) || sscanf_s(text,"%llx,%llx,%llx,%llx,%llx",&keys[0],&keys[1],&keys[2],&keys[3],&keys[4])!=5){log("VXPROBE refused: mode=shift without keys=");return false;}
    }
    inWorld=std::strstr(args," mode=world")!=nullptr;
    if(inWorld || std::strstr(args," mode=city")) {
        inCity=accepting=true;expected=cityField;buildingCount=inWorld ? kWorldBuildings : kBuildings;items=inWorld ? kWorldItems : kCityItems;itemCount=static_cast<int>(inWorld ? std::size(kWorldItems) : std::size(kCityItems));
        log("VXPROBE doing reads the city");     // at once, not as a row: those are written when this has returned
        if(const char* const wrong=ReadCity()){log("VXPROBE refused: %s: %s",inWorld ? "mode=world" : "mode=city",wrong);return false;}
    }
    if(Value(args,"items=",text,sizeof(text))) {
        const std::string list=std::string(",")+text+",";
        for(int i=0;i<itemCount;++i)itemIs[i]=list.find(std::string(",")+items[i].name+",")!=std::string::npos ? Is::waiting : Is::unwanted;
    } else for(int i=0;i<itemCount;++i)itemIs[i]=Is::waiting;
    if(Value(args,"player=",text,sizeof(text)))given=sscanf_s(text,"%f,%f",&givenPlayer[0],&givenPlayer[1])==2;
    Order();
    int found=0;
    log("VXPROBE doing reads the plugin's map");
    try { found=resolve();Checked(); } catch(...) { log("VXPROBE map: could not be read"); }
    Row("VXPROBE map found=%d of %zu",found,std::size(kSymbols));
    if(!api.player){VoxelProbeTick();log("VXPROBE refused: no player without the plugin's map");return false;}
    if(!nextWorldStep && !ChainSlot(kWorldStepSlot,&WorldStepHook,&nextWorldStep)){log("VXPROBE refused: the scene tick is not where it was");return false;}
    stage=Stage::waiting;ticks=0;
    log("VXPROBE doing waits for the scene's first tick");
    InterlockedExchange(&armed,1);
    return true;
}
void VoxelProbeTick() noexcept {
    std::vector<std::string> out;
    AcquireSRWLockExclusive(&rowLock);
    out.swap(rows);
    ReleaseSRWLockExclusive(&rowLock);
    for(const std::string& r:out)if(say)say("%s",r.c_str());
}
}  // namespace autopilot
