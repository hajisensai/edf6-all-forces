// The built EDF6VehicleCrew.dll and EDF6AutoTurret.dll installed for real over a private EDF.dll mapping, in the order the
// game loads them: every module of src/module_table.h in its own order, so one that finds another's hook where it expects
// the stock code says so in the log here, not first in the game. EDF6Coop's hooks (tests/neighbour) are in there too, and
// the plugins load in the order asked for. No game code runs; the patches die with the process.
#include <Windows.h>
#pragma warning(push)
#pragma warning(disable:4201)
#include "PluginAPI.h"
#pragma warning(pop)
#include "plugin_load_util.h"
#include <cstdint>
#include <cstring>
#include <string>

namespace {
using plugintest::Check;
namespace fs=std::filesystem;
using LoadFn=bool(EDFMLAPI*)(PluginInfo*);

HMODULE Start(const fs::path& path) {
    const auto module=plugintest::LoadPlugin(path);
    const auto entry=reinterpret_cast<LoadFn>(reinterpret_cast<void*>(GetProcAddress(module,"EML6_Load")));
    PluginInfo info{};
    Check(entry && entry(&info),"EML6_Load accepts the game image");
    return module;
}
void Has(const std::string& log,const char* row) {
    if(!plugintest::Count(log,row))std::fprintf(stderr,"%s\nmissing: %s\n",log.c_str(),row);
    Check(plugintest::Count(log,row)==1,"the module's install row, once");
}
void HasNot(const std::string& log,const char* row) {
    if(const auto at=log.find(row);at!=std::string::npos)
        std::fprintf(stderr,"unwanted: %s\n",log.substr(at,log.find('\n',at)-at).c_str());
    Check(log.find(row)==std::string::npos,"nothing refused");
}
}

int wmain(int argc,wchar_t** argv) {
    if(argc!=9)return 2;
    const fs::path game=argv[5];
    if(!fs::exists(game))return 77;
    const std::wstring mode=argv[6];
    const bool picture=mode==L"picture" || mode==L"picture_rotation";
    const bool measuring=mode==L"rotation" || mode==L"picture_rotation";
    const bool probe=mode==L"snapshot";
    if(!picture && !measuring && !probe && mode!=L"shipped")return 2;
    const auto dir=fs::absolute(argv[4]);
    plugintest::FreshDir(dir);
    const auto crew=plugintest::CopyInto(argv[1],dir),turret=plugintest::CopyInto(argv[2],dir);
    const auto ini=plugintest::CopyInto(argv[3],dir);
    if(measuring) {
        for(const auto& [key,value]:{std::pair{L"StepAb",L"4095"},{L"PerfProbe",L"1"},{L"PerfGpuTime",L"1"},{L"SceneTerrain",L"1"},{L"SceneOcclusion",L"3"}})
            Check(WritePrivateProfileStringW(L"VehicleCrew",key,value,ini.c_str())!=0,"the test's own ini");
        Check(SetEnvironmentVariableW(L"EDF6_RENDER_COVERAGE",L"1")!=0,"enable terminal probes");
    }
    if(probe)Check(WritePrivateProfileStringW(L"VehicleCrew",L"SnapshotProbe",L"1",ini.c_str())!=0,"probe ini");
    if(picture) {
        for(const auto* key:{L"PictureSplit",L"SplitRecord",L"SnapshotPoses",L"SnapshotCamera",L"SnapshotRounds"})
            Check(WritePrivateProfileStringW(L"VehicleCrew",key,L"1",ini.c_str())!=0,"picture ini");
    }
    const auto profile=dir/L"profile";
    fs::create_directories(profile);
    for(const auto* var:{L"LOCALAPPDATA",L"APPDATA",L"USERPROFILE"})
        Check(SetEnvironmentVariableW(var,profile.c_str())!=0,"the test's own profile");
    Check(SetCurrentDirectoryW(dir.c_str())!=0,"the test's own directory");
    auto* const image=reinterpret_cast<unsigned char*>(LoadLibraryExW(game.c_str(),nullptr,DONT_RESOLVE_DLL_REFERENCES));
    Check(image!=nullptr,"private game image");
    HMODULE module=nullptr;
    const std::wstring order=argv[7];   // t the turret plugin, n the neighbour, c this one
    Check(order.size()==3,"three plugins");
    for(wchar_t which:order) {
        if(which==L't')Start(turret);
        else if(which==L'c')module=Start(crew);
        else {
            const auto coop=LoadLibraryW(argv[8]);
            const auto install=coop ? reinterpret_cast<bool(*)(unsigned char*)>(
                reinterpret_cast<void*>(GetProcAddress(coop,"InstallHooks"))) : nullptr;
            Check(install && install(image),"EDF6Coop's hooks find the stock code and go in");
        }
    }
    auto path=crew;
    const auto log=plugintest::WaitForLog(path.replace_extension(L".log"),"LOAD complete");
    for(const char* row:{"TEAMWAKE installed","HOOK BULLETBLOCKS installed=1","BULLETSTEP installed","CROWDPOSE installed",
                         "LOCKWALK 22E510 installed","EXPANDCULL armed","TARGETGRID nearest-enemy pick on team grids","OBJMT installed","HAVOKMT installed","SCENEPOOL installed"})Has(log,row);
    for(const char* row:{"TEAMWAKE REFUSED","BULLETSTEP REFUSED","EXPANDCULL REFUSED","CROWDPOSE off","STEPAB REFUSED","redirect failed, off","fingerprint mismatch","not the stock code"})
        HasNot(log,row);
    Check((plugintest::Count(log,"TEAMWAKE 54AA50 carries EDF6Coop's")==1)==(order.find(L'n')<order.find(L'c')),
          "the neighbour's hook named when it was there first");
    Has(log,measuring ? "STEPAB installed" : "STEPAB off");
    Has(log,"UNITSTEP installed");
    Has(log,"WHEELPROBE installed");
    Has(log,"SceneOcclusion ready");
    HasNot(log,"SceneOcclusion disabled");
    HasNot(log,"UNITSTEP off");   // its seats register at the first mission, with the gunners' inputs (npcai.cpp EnsureInputs)
    Has(log,"SOUNDASYNC installed: 48 sites, 3 entries");
    HasNot(log,"SCENE terrain refused");
    Has(log,measuring ? "SCENE terrain installed on=1" : "SCENE terrain installed on=0");
    Has(log,"BONES skin palette: AVX=1");
    Has(log,"PALETTE exact world uploads=1 rigidSites=2 skinSites=3 material=1");
    const void* terrain=nullptr;
    std::memcpy(&terrain,image+0x1769600,sizeof terrain);
    Check(plugintest::OwnerOf(terrain)==module,"terrain draw slot belongs to the plugin");
    // The whole step's two ends and the sleep are the plugin's, whoever chained over them.
    const auto owned=[&](unsigned site) {
        std::int32_t delta=0;
        std::memcpy(&delta,image+site+1,4);
        const auto* thunk=image+site+5+delta;
        const void* target=nullptr;
        std::memcpy(&target,thunk+2,sizeof target);
        return image[site]==0xE8 && thunk[0]==0x48 && thunk[1]==0xB8 && plugintest::OwnerOf(target)==module;
    };
    Check(owned(0x11A3066),"the game thread's post-fence publication");
    Has(log,"HOOK frame seam=1 subscribers=2");
    // These are the real plugins, in their real install order. The
    // simulation probe and the render window share exactly one step
    // listener. Neither can occupy the boundary when both are off.
    Check(owned(0x11996B3)==(picture || probe),"snapshot step listener");
    Check(image[0x1197914]==(picture?0xE9:0x48) && image[0x1197A3A]==(picture?0xE9:0xC6),
          "both recording boundaries or neither");
    if(probe)Has(log,"SNAPSHOT measurement installed:");
    else HasNot(log,"SNAPSHOT measurement installed:");
    if(picture) {
        Has(log,"PICTURE installed capable=");
        unsigned capabilities=0;
        Check(sscanf_s(log.c_str()+log.find("PICTURE installed capable="),
                       "PICTURE installed capable=%x",&capabilities)==1 && (capabilities&15)==15,
              "recording, pose, camera and projectile owners agree");
        Has(log,"PICTURE rounds slot ownership classes=13 known=51 thread=0");
        Check(owned(0x7058B7) && owned(0x1198E33),"marker and environment are still owned");
    } else HasNot(log,"PICTURE installed");
    HasNot(log,"PICTURE refused");
    HasNot(log,"SNAPSHOT refused");
    Check(owned(0x1199696),"the step's end");
    Check(owned(0x1104131) && owned(0x1144EDC),"skin and material uploads");
    Check(owned(0x11A309B) && owned(0x11E2589),"frame sync and the opaque pass");
    Has(log,"GPUFX dynamic clustered point lights EDF+11E2589 -> EDF+112C860: hooked");
    if(measuring) {
        HasNot(log,"OCCL inactive");
        HasNot(log,"OCCL skipped: callbacks occupied");
    }
    Check(owned(0x705946) && owned(0x705957),"volume smoothing and the sound frame");
    Check(owned(0x1198FF9)==measuring && (!measuring || owned(0xA0FC48)),"the step's start and the physics sleep");
    if(measuring) {
        Has(log,"HOOK perf Havok collide construct=1 dispatch=2/2 sleep=1");   // chained over the sleep, not refused
        Has(log,"HOOK perf split=1 submits=5/5 meshes=2/2");
        Has(log,"HOOK perf d0 update=1 draw=1 jobs=1 front=1 resolve=1 ui=1 pose=1 ring=1 commander=1 submits=5/5 batches=7/7 command=1");
        Check(image[0x10F8CC]==0xE8,"coverage still intercepts the stock terrain draw");
    }
    std::printf("plugin_install_order: %d checks passed\n",plugintest::checks);
    std::fflush(stdout);
    return 0;
}
