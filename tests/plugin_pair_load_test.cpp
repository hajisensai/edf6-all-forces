// The two built plugins, EDF6VehicleCrew.dll and EDF6AutoTurret.dll, loaded for real into one process, in the order
// given (crew-first / turret-first: EDFModLoader loads by file name, but either order must work, common/edf/aimlink.h).
// Copies in a scratch directory of the test's own are loaded (EML6_Load writes its .log beside the DLL). Checked:
//  - each DLL exports exactly its list below (every extern "C" __declspec(dllexport) of src/ and autoturret/src/), each
//    one found by GetProcAddress and lying in that DLL (an export forwarded or resolved into the other is wrong);
//  - every aimlink.h name (and common/log.h kCrashFlush, which crash_dump.cpp looks up in kCrashFlushDll) its owner exports, and aimlink::Resolve finds the peer's names in both orders: nothing while
//    the peer is not loaded, nothing again within the second (its throttle), the export once the peer is there;
//  - with no EDF.dll in the process both EML6_Load return false, before touching any game memory, and each log says
//    "<plugin> <version> loading (build <id>, <bytes> bytes, written ...)" for the very copy loaded, then "REFUSED".
// The original pair modes call only EML6_Load: before the image check it reads its ini (absent here: the defaults) and logs, nothing else
// (src/plugin.cpp, autoturret/src/plugin.cpp). The other exports read game objects or global state the game sets up,
// so they are looked up, never called.
#include <Windows.h>
#pragma warning(push)
#pragma warning(disable:4201)
#include "PluginAPI.h"
#pragma warning(pop)
#include "edf/aimlink.h"
#include "edf/gun_link.h"
#include "../native/landship_layout.h"
#include <cwchar>
#include "../native/landship_ground.h"
#include "log.h"
#include "plugin_load_util.h"
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

namespace {
using plugintest::Check;
namespace aimlink=edf::aimlink;

const char* const kCrewExports[]={
    "EML6_Load",
    "EDF6VehicleCrew_SetInputSourceV1","EDF6VehicleCrew_SetInputSourceV2",      // src/plugin.cpp
    "EDF6VehicleCrew_AcceptGunV1","EDF6VehicleCrew_TryGunV1",                    // enemy_control_gun_factory.cpp
    "EDF6VehicleCrew_LandshipGroundV1",                                         // src/havok_mt.cpp
    "EDF6VehicleCrew_LandshipLogV1",                                            // src/plugin.cpp: the land battleship plugin's log line
    "EDF6VehicleCrew_InputHeldV1",                                              // src/map.cpp
    "EDF6VehicleCrew_KeyConfigPagesV1",                                         // src/keyconfig.cpp
    "EDF6AF_DecodeRoomType","EDF6AF_RoomPackCompatible","EDF6AF_RoomTerrainCompatible","EDF6AF_RoomIsolationReady",   // src/mod_room.cpp
    "EDF6AF_RoomPrefix","EDF6AF_RoomProfile",   // src/mod_room.cpp: the room namespace for EDF6Coop
    "EDF6AF_PvpMemberLabel",   // src/room_pvp.cpp: a member row's faction for EDF6Coop
    "EDF6VehicleCrew_PriorityZoneV1",                                           // src/proteus.cpp
    "EDF6VehicleCrew_StabilizerV3",                                             // src/stab.cpp
    "EDF6AF_SupportProtocolVersion","EDF6AF_GetMissionParticipants","EDF6AF_AllowMissionPlayer",
    "EDF6AF_MissionPlayerCreated","EDF6AF_GetMissionAdmissionState",           // src/support_net.cpp
    "EDF6VehicleCrew_ViewRayV1","EDF6VehicleCrew_CameraTurretV2","EDF6VehicleCrew_AimsTurretV4",
    "EDF6VehicleCrew_MapRayV1","EDF6VehicleCrew_TurretObserverV1",
    "EDF6VehicleCrew_PayloadAimV1",                                             // src/turretaim.cpp
    "EDF6VehicleCrew_TeamPullV1","EDF6VehicleCrew_TeamStakeV1",                // src/vehicle_target.cpp
    "EDF6VehicleCrew_StreamWorldV1",                                            // src/streamworld.cpp: the autopilot's stream probe
    "EDF6VehicleCrew_StreamWorldObjectsV1",                                     // src/streamworld_objects.cpp: probe swobj
    "EDF6VehicleCrew_StreamWorldPropsV1",                                       // src/streamworld_props.cpp: probe swprops
    "EDF6VehicleCrew_GunPunchBenchV1",                                          // src/gunpunch_bench.cpp: probe gunpunch
    "EDF6VehicleCrew_FeedbackV1",                                               // src/feedback.cpp: probe feedback
    "EDF6VehicleCrew_BenchViewV1",                                              // src/bench_view.cpp: probe benchview
    "EDF6VehicleCrew_EarthFriendPointV1",                                      // src/streamworld_shift.cpp: forwarded non-deck mission point
    "EDF6VehicleCrew_CruiseSampleV1","EDF6VehicleCrew_PlainSampleV1","EDF6VehicleCrew_PlatoonSampleV1",   // probe cruise, plain, platoon
    "EDF6VehicleCrew_StreamWorldShiftV1","EDF6VehicleCrew_ProbeGunnersOffV1",   // src/streamworld_shift.cpp: probe swshift
};
const char* const kTurretExports[]={
    "EML6_Load","EDF6AutoTurret_SetInputSourceV1","EDF6AutoTurret_SteersV2",   // plugin.cpp
    "EDF6AutoTurret_CrashFlushLogV1",                                           // plugin.cpp: common/log.h kCrashFlush
    "EDF6AutoTurret_OriginShiftedV1",                                           // plugin.cpp: the streamed world moved the origin
    "EDF6AutoTurret_TurretReadoutV1","EDF6AutoTurret_PlayerAimV4","EDF6AutoTurret_TurretLockV1","EDF6AutoTurret_MissionResetV1",   // designate.cpp
};

// The aimlink.h contract: each name, and the DLL that exports it.
struct Link { const char* name; bool crew; };
const Link kLinks[]={
    {aimlink::kViewRay,true},{aimlink::kMapRay,true},{aimlink::kCameraTurret,true},
    {aimlink::kTurretObserver,true},{aimlink::kStabilizer,true},{aimlink::kPriorityZone,true},{aimlink::kInputHeld,true},
    {aimlink::kAimsTurret,true},{aimlink::kPayloadAim,true},{aimlink::kTeamPull,true},{aimlink::kTeamStake,true},
    {aimlink::kGunnersOff,true},
    {aimlink::kTurretReadout,false},{aimlink::kSteers,false},
    {aimlink::kPlayerAim,false},
    {aimlink::kOriginShifted,false},
    {edf::logfile::kCrashFlush,false},   // EDF6VehicleCrew's crash dump flushes EDF6AutoTurret's log through it (crash_dump.cpp)
};
using AnyFn=void(__cdecl*)();
struct Resolver { AnyFn cache=nullptr; ULONGLONG triedAt=0; };
AnyFn Resolve(const Link& l,Resolver& r) {
    return aimlink::Resolve(l.crew ? aimlink::kCrewDll : aimlink::kTurretDll,l.name,r.cache,r.triedAt);
}

using LoadFn=bool(EDFMLAPI*)(PluginInfo*);

struct Plugin {
    const char* label;
    const wchar_t* fileName;
    const char* const* exports;
    std::size_t exportCount;
    const char* loadingPrefix;   // the load line up to the version
    std::filesystem::path copy;
    HMODULE module=nullptr;
};

void CheckExports(const Plugin& p,HMODULE other) {
    const std::set<std::string> have=plugintest::ExportNames(p.module);
    std::set<std::string> want(p.exports,p.exports+p.exportCount);
    for(const auto& n:have)if(!want.count(n))std::fprintf(stderr,"%s exports %s, which this test does not know: add it to the list\n",p.label,n.c_str());
    for(const auto& n:want)if(!have.count(n))std::fprintf(stderr,"%s does not export %s\n",p.label,n.c_str());
    Check(have==want,"each plugin exports exactly its list");
    for(const auto& n:want) {
        const auto f=reinterpret_cast<const void*>(GetProcAddress(p.module,n.c_str()));
        if(!f || plugintest::OwnerOf(f)!=p.module)std::fprintf(stderr,"%s!%s at %p, in module %p\n",p.label,n.c_str(),f,
                                                                static_cast<void*>(plugintest::OwnerOf(f)));
        Check(f!=nullptr,"the export is found");
        Check(plugintest::OwnerOf(f)==p.module,"the export lies in its own DLL");
        if(other && n!="EML6_Load")Check(GetProcAddress(other,n.c_str())==nullptr,"the other DLL does not export the same name");
    }
}

std::uint64_t FileSize(const std::filesystem::path& p) {
    std::error_code ec;
    const auto n=std::filesystem::file_size(p,ec);
    Check(!ec,"the copy's size");
    return n;
}

void CheckRefused(Plugin& p) {
    const auto load=reinterpret_cast<LoadFn>(reinterpret_cast<void*>(GetProcAddress(p.module,"EML6_Load")));
    Check(load!=nullptr,"EML6_Load found");
    PluginInfo info{};
    Check(!load(&info),"EML6_Load returns false with no EDF.dll in the process");
    Check(info.infoVersion==PluginInfo::MaxInfoVer && info.name && info.name[0],"PluginInfo filled in before the refusal");
    Check(info.version.raw!=0,"PluginInfo has the plugin's version");
    std::filesystem::path log=p.copy;
    log.replace_extension(L".log");
    const std::string text=plugintest::WaitForLog(log,"REFUSED: unsupported EDF.dll");
    if(plugintest::Count(text,"REFUSED: unsupported EDF.dll")!=1)std::fprintf(stderr,"%s log:\n%s\n",p.label,text.c_str());
    Check(plugintest::Count(text,"REFUSED: unsupported EDF.dll")==1,"the log says REFUSED once");
    const std::size_t at=text.find(p.loadingPrefix);
    if(at==std::string::npos)std::fprintf(stderr,"%s log:\n%s\n",p.label,text.c_str());
    Check(at!=std::string::npos,"the log has the load line");
    const std::string line=text.substr(at,text.find('\n',at)-at);
    std::printf("%s: %s\n",p.label,line.c_str());
    const std::size_t build=line.find(" loading (build ");
    Check(build!=std::string::npos,"the load line names the build: \"loading (build \"");
    const std::size_t idAt=build+std::strlen(" loading (build "),comma=line.find(", ",idAt);
    Check(comma!=std::string::npos && comma>idAt,"the build id is not empty");
    const std::string file=std::to_string(FileSize(p.copy))+" bytes, written ";
    Check(line.compare(comma+2,file.size(),file)==0,"the load line describes the very DLL file loaded (its size)");
    Check(text.find(p.loadingPrefix)<text.find("REFUSED"),"the load line comes before the refusal");
}
}  // namespace

// Positive modes run the three real plugins in a private test process.
// Only the game image is mapped without resolving imports. No frame is
// executed. The worker threads and all installation patches die with us.
namespace hulltest {
namespace fs=std::filesystem;
constexpr unsigned kHull=0x4C732D,kRead=0x4C731D,kSync=0x4C7339,kAfter=0x4C7345,kVehicle=0x62E82B;
constexpr char kOwner[]="EDF6LandBattleship_OwnsUpdateHullV1";
using Byte=unsigned char;

void Replace(void* at,const void* bytes,std::size_t length) {
    DWORD was=0,ignored=0;
    Check(VirtualProtect(at,length,PAGE_EXECUTE_READWRITE,&was)!=0,"test-only private page writable");
    std::memcpy(at,bytes,length);
    Check(VirtualProtect(at,length,was,&ignored)!=0,"restore private page flags");
    FlushInstructionCache(GetCurrentProcess(),at,length);
}
void Flip(Byte* at) {
    const Byte other=static_cast<Byte>(*at^1);
    Replace(at,&other,1);
}
Byte* Destination(const Byte* site) {
    std::int32_t relative=0;
    std::memcpy(&relative,site+1,sizeof(relative));
    return reinterpret_cast<Byte*>(reinterpret_cast<std::intptr_t>(site)+5+relative);
}
void SetDestination(Byte* site,const Byte* destination) {
    const auto delta=reinterpret_cast<std::intptr_t>(destination)-reinterpret_cast<std::intptr_t>(site)-5;
    Check(delta>=INT32_MIN && delta<=INT32_MAX,"test destination is in range");
    const auto rel=static_cast<std::int32_t>(delta);
    Replace(site+1,&rel,sizeof(rel));
}
const void* Entry(const Byte* thunk) {
    Check(thunk[0]==0x48 && thunk[1]==0xB8 && thunk[10]==0xFF && thunk[11]==0xE0,"standard near thunk");
    const void* address=nullptr;
    std::memcpy(&address,thunk+2,sizeof(address));
    return address;
}
void SimulateOlderExportTable(HMODULE module) {
    if(!GetProcAddress(module,kOwner))return; // also accepts an actual pre-contract binary
    auto* const base=reinterpret_cast<Byte*>(module);
    auto* const dos=reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* const nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    const auto rva=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
    const auto* exports=reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base+rva);
    const auto* names=reinterpret_cast<const DWORD*>(base+exports->AddressOfNames);
    for(DWORD i=0;i<exports->NumberOfNames;++i) {
        auto* const text=base+names[i];
        if(!std::strcmp(reinterpret_cast<const char*>(text),kOwner)) {
            // Change the final digit only in this module's in-memory
            // export name, retaining the other real plugin entrypoints.
            Flip(text+sizeof(kOwner)-2);
            break;
        }
    }
    Check(GetProcAddress(module,kOwner)==nullptr,"old plugin lacks the new ownership proof");
}
HMODULE Start(const fs::path& path,bool old=false) {
    const auto module=plugintest::LoadPlugin(path);
    if(old)SimulateOlderExportTable(module);
    const auto entry=reinterpret_cast<LoadFn>(reinterpret_cast<void*>(GetProcAddress(module,"EML6_Load")));
    Check(entry!=nullptr,"built plugin has loader entry");
    PluginInfo info{};
    Check(entry(&info),"real EML6_Load succeeds with the supported game image");
    std::printf("loaded %s\n",info.name);
    std::fflush(stdout);
    return module;
}
// Exercise the real first owner's dispatch. The only stand-ins are
// EDF's SGO key lookup and the final native emission in our private
// mapping. Both modules must retain one original emission and one seed
// advance, including the two barrel poses of the marked twin battery.
namespace shot {
using Fire=void(__fastcall*)(void*,const float*,std::uint64_t*);
alignas(16) Byte ship[0x800]{},mount[0x2000]{};
int fired=0;
void* holder=nullptr;
float muzzle[16]{};
const void* __fastcall Setting(void* object,const wchar_t* key) {
    static const int revision[]{0,0,landship::layout::revision};
    static const int twin[]{0,0,4};
    if(object==ship+0xA0 && std::wcscmp(key,L"edf6vc_land_battleship")==0)return revision;
    if(object==mount+0xA0 && std::wcscmp(key,L"edf6vc_gun")==0)return twin;
    return nullptr;
}
void __fastcall Count(void* source,const float* pose,std::uint64_t* seed) {
    ++fired;holder=source;
    std::memcpy(muzzle,pose,sizeof(muzzle));
    ++*seed;
}
void Stub(Byte* at,const void* fn) {
    Byte code[]{0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    std::memcpy(code+2,&fn,sizeof(fn));
    Replace(at,code,sizeof(code));
}
void Verify(Byte* game,HMODULE first,HMODULE second,const edf::gunlink::Peer& name,const edf::gunlink::Peer& next) {
    using namespace edf::gunlink;
    auto* const site=game+kSite;
    auto* const thunk=Destination(site);
    const auto function=hulltest::Entry(thunk);
    Check(site[0]==0xE8 && plugintest::OwnerOf(function)==first,"first installed emitter keeps the call");
    const auto owns=reinterpret_cast<Accept>(reinterpret_cast<void*>(GetProcAddress(first,name.accept)));
    const auto peer=reinterpret_cast<Accept>(reinterpret_cast<void*>(GetProcAddress(second,next.accept)));
    Check(owns && owns(site,thunk,function,false) && peer && !peer(site,thunk,function,false),
          "only the actual first owner recognizes this call");
    Check(!owns(site+1,thunk,function,false) && !owns(site,thunk+1,function,false) &&
          !owns(site,thunk,game+kNative,false),"wrong gun site, thunk, or target refused");
    const auto emit=reinterpret_cast<Fire>(thunk);
    Byte stockGun[12],stockLookup[12];
    std::memcpy(stockGun,game+kNative,sizeof(stockGun));
    std::memcpy(stockLookup,game+0x528A0,sizeof(stockLookup));
    Stub(game+kNative,reinterpret_cast<const void*>(&Count));
    Stub(game+0x528A0,reinterpret_cast<const void*>(&Setting));
    void* shipTable=game+0x17C6900;
    void* owner=ship;
    void* part=mount;
    std::memcpy(ship,&shipTable,sizeof(shipTable));
    std::memcpy(mount+0x5C8,&owner,sizeof(owner));
    auto* source=mount+0xF70;
    alignas(16) const float pose[16]={1,0,0,0,0,1,0,0,0,0,1,0,5,6,7,1};
    std::uint64_t seed=800;
    emit(source,pose,&seed);
    Check(fired==1 && holder==source && seed==801 && !std::memcmp(muzzle,pose,sizeof(muzzle)),
          "unclaimed emitter calls the original exactly once");
    std::memcpy(source+0x10,&part,sizeof(part));
    for(int barrel=0;barrel<2;++barrel) {
        std::memcpy(source+0x34,&barrel,sizeof(barrel));
        emit(source,pose,&seed);
        float expected[16];std::memcpy(expected,pose,sizeof(expected));
        expected[12]+=(barrel ? 1.f : -1.f)*landship::layout::acrossShip[3];
        Check(fired==barrel+2 && seed==static_cast<std::uint64_t>(802+barrel) &&
              holder==source && !std::memcmp(muzzle,expected,sizeof(muzzle)) && pose[12]==5.f,
              "one actual shot per barrel with the original seed and offset");
    }
    Replace(game+kNative,stockGun,sizeof(stockGun));
    Replace(game+0x528A0,stockLookup,sizeof(stockLookup));
}
} // namespace shot
// The first owner's exact five bytes, target and thunk are all
// required even when a lookalike belongs to the correctly named DLL.
// Rejections occur before any fleet patch, so a clean retry is valid.
void RefuseGunLookalikes(Byte* game,HMODULE crew,const fs::path& hullFile) {
    const auto fleet=plugintest::LoadPlugin(hullFile);
    const auto load=reinterpret_cast<LoadFn>(reinterpret_cast<void*>(GetProcAddress(fleet,"EML6_Load")));
    Check(load!=nullptr,"fleet entry for refusal tests");
    auto* const site=game+edf::gunlink::kSite;
    auto* const stub=Destination(site);
    const auto* const expected=Entry(stub);
    Check(plugintest::OwnerOf(expected)==crew,"crew owns gun call before the fleet loads");
    const auto reject=[&] {
        PluginInfo info{};
        Check(!load(&info),"unrecognized gun handoff refused");
        Check(Destination(game+kHull)==game+0x1100B90 && Destination(game+0x4C75FB)==game+0x54EE70,
              "refusal happens before the first fleet patch");
    };
    Flip(site+1);reject();Flip(site+1);
    const auto* const other=reinterpret_cast<const void*>(GetProcAddress(crew,edf::gunlink::kCrew.attempt));
    Check(other && other!=expected && plugintest::OwnerOf(other)==crew,"different same-module callback");
    Replace(stub+2,&other,sizeof(other));reject();Replace(stub+2,&expected,sizeof(expected));
    auto* const clone=Destination(game+kVehicle);
    const auto* const vehicle=Entry(clone);
    Check(clone!=stub && plugintest::OwnerOf(vehicle)==crew,"separate crew thunk");
    Replace(clone+2,&expected,sizeof(expected));SetDestination(site,clone);
    reject();
    SetDestination(site,stub);Replace(clone+2,&vehicle,sizeof(vehicle));
}

int Run(int argc,char** argv,const std::string& mode) {
    if(argc!=7)return 2;
    if(!argv[5][0] || GetFileAttributesA(argv[5])==INVALID_FILE_ATTRIBUTES) {
        std::puts("SKIP: ordered hull plugin load needs a private EDF.dll mapping");
        return 77;
    }
    const auto game=fs::absolute(fs::u8path(argv[5]));
    const auto dir=fs::absolute(fs::u8path(argv[3]))/("hull_"+mode);
    const bool reverse=mode=="crew-first",expected=reverse || mode=="land-first";
    Check(expected || mode=="old" || mode=="wrong-offset" || mode=="wrong-target" ||
          mode=="wrong-hull" || mode=="wrong-proxy" || mode=="wrong-read" ||
          mode=="wrong-neighbor" || mode=="clone","known hull test mode");
    plugintest::FreshDir(dir);
    const auto crewFile=plugintest::CopyInto(fs::absolute(fs::u8path(argv[1])),dir);
    const auto turretFile=plugintest::CopyInto(fs::absolute(fs::u8path(argv[2])),dir);
    const auto hullFile=plugintest::CopyInto(fs::absolute(fs::u8path(argv[6])),dir);
    Check(hullFile.filename()==L"EDF6LandBattleship.dll","ship loader name");
    const auto profile=dir/L"profile";
    fs::create_directories(profile);
    for(const auto* var:{L"LOCALAPPDATA",L"APPDATA",L"USERPROFILE"})
        Check(SetEnvironmentVariableW(var,profile.c_str())!=0,"test profile environment");
    Check(SetCurrentDirectoryW(dir.c_str())!=0,"test working directory");
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX|SEM_NOOPENFILEERRORBOX);
    auto* const image=reinterpret_cast<Byte*>(LoadLibraryExW(game.c_str(),nullptr,DONT_RESOLVE_DLL_REFERENCES));
    Check(image && GetModuleHandleW(L"EDF.dll")==reinterpret_cast<HMODULE>(image),"private game image");
    const auto* nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(image+reinterpret_cast<IMAGE_DOS_HEADER*>(image)->e_lfanew);
    Check(nt->FileHeader.TimeDateStamp==0x678CCB46 && nt->OptionalHeader.SizeOfImage==0x22CE000,"game profile");
    Check(image[kHull]==0xE8 && Destination(image+kHull)==image+0x1100B90,"original skeleton call");
    Check(image[kSync]==0xE8 && Destination(image+kSync)==image+0x6ED800,"original body call");
    Start(turretFile);
    HMODULE crew=reverse ? Start(crewFile) : nullptr;
    Byte gunCall[5]{};
    auto* const gun=image+edf::gunlink::kSite;
    if(reverse) {
        std::memcpy(gunCall,gun,sizeof(gunCall));
        RefuseGunLookalikes(image,crew,hullFile);
    }
    const auto fleet=Start(hullFile,mode=="old");
    if(!reverse)std::memcpy(gunCall,gun,sizeof(gunCall));
    auto* const thunk=Destination(image+kHull);
    const auto target=Entry(thunk);
    Check(plugintest::OwnerOf(target)==fleet,"hull is installed by the real fleet DLL");
    if(mode!="old") {
        using Owns=bool(__cdecl*)(const void*,const void*,const void*) noexcept;
        const auto owns=reinterpret_cast<Owns>(reinterpret_cast<void*>(GetProcAddress(fleet,kOwner)));
        Check(owns && owns(image+kHull,thunk,target),"registered hull triple accepted");
        Check(!owns(image+kHull+1,thunk,target) && !owns(image+kHull,thunk+1,target) &&
              !owns(image+kHull,thunk,image+0x1100B90),"wrong triple members refused");
    }
    if(mode=="wrong-offset")Flip(image+kHull+1);
    if(mode=="wrong-proxy")Flip(image+kSync+1);
    if(mode=="wrong-read")Flip(image+kRead+1);
    if(mode=="wrong-neighbor")Flip(image+kHull+5);
    if(mode=="wrong-target") {
        const auto* const foreign=Entry(Destination(image+0x4C4460));
        Check(foreign!=target && plugintest::OwnerOf(foreign)==fleet,"distinct same-module endpoint");
        Replace(thunk+2,&foreign,sizeof(foreign));
    }
    if(mode=="wrong-hull" || mode=="clone") {
        auto* const other=Destination(image+0x4C1265);
        Check(other!=thunk && Entry(other)!=target,"second near thunk in this same plugin");
        if(mode=="clone")Replace(other+2,&target,sizeof(target));
        SetDestination(image+kHull,other);
    }
    Byte snapshot[0x4C734A-0x4C7311]{};
    std::memcpy(snapshot,image+0x4C7311,sizeof(snapshot));
    if(!reverse)crew=Start(crewFile);
    Check(!std::memcmp(gun,gunCall,sizeof(gunCall)),"second plugin leaves first emitter site untouched");
    for(std::size_t i=0;i<sizeof(snapshot);++i) {
        const auto at=0x4C7311+i;
        if(expected && at>kSync && at<kSync+5)continue;
        Check(snapshot[i]==image[at],"no write outside the accepted proxy displacement");
    }
    Check(image[kVehicle]==0xE9 && plugintest::OwnerOf(Entry(Destination(image+kVehicle)))==crew,
          "sibling vehicle tail stays installed even when the hull is refused");
    if(expected) {
        Check(image[kSync]==0xE8 && plugintest::OwnerOf(Entry(Destination(image+kSync)))==crew,
              "synchronous fortress path installed");
        Check(Destination(image+kHull)==thunk && Entry(thunk)==target,"preserve the fleet's original live hook");
        Check(Destination(image+kRead)==image+0x6EDCA0 && Destination(image+kAfter)==image+0x6C7700,
              "both neighboring native targets preserved");
    }
    auto log=crewFile;
    log.replace_extension(L".log");
    const auto text=plugintest::WaitForLog(log,"LOAD complete");
    const char* verdict=expected ? "OBJMT ordered synchronous vehicle=1 fortress=1" : "OBJMT ordered synchronous vehicle=1 fortress=0";
    Check(plugintest::Count(text,verdict)==1,"runtime verdict matches private code bytes");
    if(expected) {
        using namespace edf::gunlink;
        if(reverse)shot::Verify(image,crew,fleet,kCrew,kFleet);
        else shot::Verify(image,fleet,crew,kFleet,kCrew);
    }
    std::printf("plugin_hull_load_%s: %d checks passed\n",mode.c_str(),plugintest::checks);
    std::fflush(stdout);
    return 0;
}
} // namespace hulltest

int main(int argc,char** argv) {
    if(argc>=5 && std::string(argv[4]).rfind("hull-",0)==0)
        return hulltest::Run(argc,argv,std::string(argv[4]+5));
    if(argc<5) {
        std::fprintf(stderr,"usage: plugin_pair_load_test <EDF6VehicleCrew.dll> <EDF6AutoTurret.dll> <scratch dir> crew-first|turret-first\n");
        return 2;
    }
    const std::string order=argv[4];
    Check(order=="crew-first" || order=="turret-first","order is crew-first or turret-first");
    Check(GetModuleHandleW(L"EDF.dll")==nullptr,"no EDF.dll in this process");
    const auto scratch=std::filesystem::u8path(argv[3]);
    plugintest::FreshDir(scratch);
    // LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR requires an absolute DLL path,
    // including when a local test passes a relative scratch directory.
    const auto dir=std::filesystem::absolute(scratch);

    Plugin crew{"EDF6VehicleCrew",aimlink::kCrewDll,kCrewExports,std::size(kCrewExports),"EDF6VehicleCrew "};
    Plugin turret{"EDF6AutoTurret",aimlink::kTurretDll,kTurretExports,std::size(kTurretExports),"EDF6AutoTurret "};
    crew.copy=plugintest::CopyInto(std::filesystem::u8path(argv[1]),dir);
    turret.copy=plugintest::CopyInto(std::filesystem::u8path(argv[2]),dir);
    Check(crew.copy.filename()==aimlink::kCrewDll && turret.copy.filename()==aimlink::kTurretDll,
          "the built files carry the names aimlink.h looks them up by");
    Check(turret.copy.filename()==edf::logfile::kCrashFlushDll,"the crash dump looks EDF6AutoTurret's log flush up by its file name");
    Plugin& first=order=="crew-first" ? crew : turret;
    Plugin& second=order=="crew-first" ? turret : crew;
    const bool firstIsCrew=&first==&crew;

    // The first alone: its own names resolve, the peer's do not (and are not retried within the second).
    first.module=plugintest::LoadPlugin(first.copy);
    Check(GetModuleHandleW(second.fileName)==nullptr,"the peer is not loaded yet");
    CheckExports(first,nullptr);
    std::vector<Resolver> resolvers(std::size(kLinks));
    for(std::size_t i=0;i<std::size(kLinks);++i) {
        const Link& l=kLinks[i];
        const bool own=l.crew==firstIsCrew;
        const AnyFn f=Resolve(l,resolvers[i]);
        if(own)Check(f && reinterpret_cast<FARPROC>(f)==GetProcAddress(first.module,l.name),"an own aimlink name resolves at once");
        else Check(f==nullptr && resolvers[i].triedAt!=0,"the peer's name resolves to nothing while the peer is absent");
    }

    // Then the second: the peer's names come once the throttle's second is over.
    second.module=plugintest::LoadPlugin(second.copy);
    CheckExports(first,second.module);
    CheckExports(second,first.module);
    landship::terrain::BatchFn terrain=nullptr;
    ULONGLONG tried=0;
    const auto ground=aimlink::Resolve(aimlink::kCrewDll,landship::terrain::kBatchName,terrain,tried);
    landship::terrain::Sample points[landship::terrain::kPoints]{};
    points[0].height=4.5f;
    Check(ground && !ground(nullptr,points,landship::terrain::kPoints) && points[0].height==4.5f,
          "landship ground query resolves and declines without a physics world");
    for(std::size_t i=0;i<std::size(kLinks);++i) {
        const Link& l=kLinks[i];
        const HMODULE owner=l.crew ? crew.module : turret.module;
        Resolver& r=resolvers[i];
        if(!r.cache) {
            r.triedAt=GetTickCount64();   // as if the last lookup had just failed
            Check(Resolve(l,r)==nullptr,"looked up again only once a second");
            r.triedAt=GetTickCount64()-1000;   // the second over, without waiting it out
        }
        const AnyFn f=Resolve(l,r);
        if(!f)std::fprintf(stderr,"aimlink %s not resolved\n",l.name);
        Check(f!=nullptr,"every aimlink name resolves with both loaded");
        Check(reinterpret_cast<FARPROC>(f)==GetProcAddress(owner,l.name) && plugintest::OwnerOf(reinterpret_cast<const void*>(f))==owner,
              "...to its owner's export");
        Resolver fresh;
        Check(Resolve(l,fresh)==f,"a fresh lookup finds the same export");
    }

    // EML6_Load in the load order, neither with an EDF.dll to work on.
    CheckRefused(first);
    CheckRefused(second);
    Check(GetModuleHandleW(L"EDF.dll")==nullptr,"still no EDF.dll in this process");
    std::printf("plugin_pair_load_test (%s): %d checks passed\n",order.c_str(),plugintest::checks);
    std::fflush(stdout);
    // The plugins stay loaded (as in the game: the crew log's writer thread runs on); the process ends here.
    return 0;
}
