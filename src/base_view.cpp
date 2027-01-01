// The autopilot skips the title's slot picker. Exercise a private sidecar without touching any player's save.
#include "campaign_strategy_save.h"
#include "campaign_strategy_codec.h"
#include "plugin_log.h"
#include <Windows.h>
#include <cwchar>
namespace crew::campaign {
namespace {
wchar_t directory[MAX_PATH]{},mainFile[MAX_PATH]{};
}
using Test=int(__cdecl*)(bool,float*,float*);
static Test Driver() noexcept {

    static const auto test=[](){
        const auto module=GetModuleHandleW(L"EDF6Autopilot.dll");
        return module?reinterpret_cast<Test>(GetProcAddress(module,"EDF6Autopilot_CampaignV1")):nullptr;
    }();
    return test;
}
void ProbeStarted() noexcept {
    if(const auto test=Driver())test(true,nullptr,nullptr);
}
int Probe(bool map,float& x,float& y) noexcept {
    const auto test=Driver();
    if(!test)return 0;
    const int action=test(map,&x,&y);
    if(action==1 || action==-1){
        wchar_t temp[MAX_PATH];
        if(!GetTempPathW(MAX_PATH,temp) ||
           _snwprintf_s(directory,_TRUNCATE,L"%lsEDF6Campaign-roundtrip",temp)<0 ||
           _snwprintf_s(mainFile,_TRUNCATE,L"%ls\\MAIN.GST",directory)<0)return 0;
        if(action==-1){
            LoadSlot(mainFile);
            const auto snap=Read();
            const auto& s=snap.state;
            const bool pass=snap.available && s.supplies==210 && s.samples==3 && s.levels[Intel]==2 &&
                s.units[1].defaultGoal==2 && s.units[1].integrity==100 && s.units[1].sorties==1 &&
                s.sos[0].turnsLeft==1 && s.selected==Rescue && GetFileAttributesW(mainFile)==INVALID_FILE_ATTRIBUTES;
            Log("CAMPAIGN restart %s sorties=%u SOS=%u",pass?"PASS":"FAIL",unsigned(s.units[1].sorties),unsigned(s.sos[0].turnsLeft));
            return 0;
        }
        if(!CreateDirectoryW(directory,nullptr)){
            Log("CAMPAIGN probe temporary slot failed");mainFile[0]=0;return 0;
        }
        NewSlot();WrittenSlot(mainFile);
        auto snap=Read();
        auto& s=snap.state;
        SettleMission(s,{M01,true});
        Upgrade(s,Med);
        Deploy(s,5);
        MissionReport r{M02,false};
        r.losses[5]={true,false,0,0};
        SettleMission(s,r);
        s.units[1].aliveSlotMask=3;Restore(s.units[1],50);
        Log("CAMPAIGN probe private slot created=%d",Store(snap));
    }
    return mainFile[0]?action:0;
}
void ProbeResult() noexcept {
    if(!mainFile[0])return;
    const auto before=Read();
    LoadSlot(mainFile);
    const auto after=Read();
    const auto& s=after.state;
    bool same=false;
    try{same=Encode(before.state)==Encode(s);}catch(...){Log("CAMPAIGN probe encoding failed");}
    const bool pass=after.available && same && s.selected==Rescue && s.units[1].integrity==100 &&
        s.units[1].defaultGoal==2 && s.supplies==210 && s.samples==3 && s.levels[Intel]==2 &&
        Contains(s.deployUnits,0) && Contains(s.deployUnits,1) && Contains(s.deployUnits,2) &&
        Contains(s.deployBuffs,Intel) && Contains(s.deployBuffs,Med) && GetFileAttributesW(mainFile)==INVALID_FILE_ATTRIBUTES;
    Log("CAMPAIGN probe %s reload=%d supplies=%u samples=%u level=%d goal=%d integrity=%d mission=%d",
        pass?"PASS":"FAIL",same,s.supplies,s.samples,s.levels[Intel],s.units[1].defaultGoal,s.units[1].integrity,s.selected);
    // Kept in the job's private TEMP through the following sortie.
    if(!pass){DeleteSlot(mainFile);RemoveDirectoryW(directory);mainFile[0]=0;}
}
}
