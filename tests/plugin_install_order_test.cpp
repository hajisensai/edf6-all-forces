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
    const bool measuring=std::wstring(argv[6])==L"rotation";
    const auto dir=fs::absolute(argv[4]);
    plugintest::FreshDir(dir);
    const auto crew=plugintest::CopyInto(argv[1],dir),turret=plugintest::CopyInto(argv[2],dir);
    const auto ini=plugintest::CopyInto(argv[3],dir);
    if(measuring)for(const auto& [key,value]:{std::pair{L"StepAb",L"4095"},{L"PerfProbe",L"1"},{L"SceneOcclusion",L"3"}})
        Check(WritePrivateProfileStringW(L"VehicleCrew",key,value,ini.c_str())!=0,"the test's own ini");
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
    HasNot(log,"UNITSTEP off");   // its seats register at the first mission, with the gunners' inputs (npcai.cpp EnsureInputs)
    Has(log,"SOUNDASYNC installed: 48 sites, 3 entries");
    // The whole step's two ends and the sleep are the plugin's, whoever chained over them.
    const auto owned=[&](unsigned site) {
        std::int32_t delta=0;
        std::memcpy(&delta,image+site+1,4);
        const auto* thunk=image+site+5+delta;
        const void* target=nullptr;
        std::memcpy(&target,thunk+2,sizeof target);
        return image[site]==0xE8 && thunk[0]==0x48 && thunk[1]==0xB8 && plugintest::OwnerOf(target)==module;
    };
    Check(owned(0x1199696),"the step's end");
    Check(owned(0x11A309B) && owned(0x11E2589),"frame sync and the opaque pass");
    Has(log,"GPUFX dynamic clustered point lights EDF+11E2589 -> EDF+112C860: hooked");
    if(measuring) {
        HasNot(log,"OCCL inactive");
        HasNot(log,"OCCL skipped: callbacks occupied");
    }
    Check(owned(0x705946) && owned(0x705957),"volume smoothing and the sound frame");
    Check(owned(0x1198FF9)==measuring && (!measuring || owned(0xA0FC48)),"the step's start and the physics sleep");
    if(measuring)Has(log,"HOOK perf Havok collide construct=1 dispatch=2/2 sleep=1");   // chained over the sleep, not refused
    std::printf("plugin_install_order: %d checks passed\n",plugintest::checks);
    std::fflush(stdout);
    return 0;
}
