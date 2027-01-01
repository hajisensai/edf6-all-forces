#include "campaign_strategy_save.h"
#include "campaign_strategy_net.h"
#include "campaign_strategy_codec.h"
#include "loadout_file.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <process.h>
namespace fs=std::filesystem;
using namespace crew::campaign;
static bool warned=false;
namespace crew {
void Log(const char* format,...) noexcept {if(std::strstr(format,"corrupt"))warned=true;}
namespace worldmapui {
const wchar_t* CurrentKey() noexcept {return campaign::Keys[campaign::M01];}
}
}
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"failed line %d: %s\n",__LINE__,#x);std::exit(1);}}while(false)
int wmain(int n,wchar_t** args){
    if(n==2){
        LoadSlot(args[1]);
        auto data=Read();
        CHECK(data.available && data.state.samples==0 && data.state.levels[Intel]==2 && data.state.units[3].defaultGoal==1);
        CHECK(data.state.units[3].status==SosLost && data.state.sos[0].active);
        return 0;
    }
    const auto dir=fs::temp_directory_path()/(L"campaign-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    CHECK(fs::create_directory(dir));
    const auto slot=dir/L"saveslot01",second=dir/L"saveslot02";
    CHECK(fs::create_directory(slot) && fs::create_directory(second));
    const auto a=slot/L"MAIN.GST",b=second/L"MAIN.GST",file=slot/L"EDF6AF.campaign.json";
    CHECK(crew::ReplaceFileAtomic(a.c_str(),"unchanged"));
    LoadSlot(a.c_str());auto x=Read();
    CHECK(x.available && Upgrade(x.state,Intel) && Deploy(x.state,3));
    x.state.units[3].defaultGoal=1;
    CHECK(Store(x));
    StartBattle();auto orders=CurrentOrders();
    CHECK(orders.BaseGoal(3)==npcgoal::Kind::advance && orders.BaseGoal(2)==npcgoal::Kind::none);
    CHECK(orders.token && !ReportLoss(0,3,{}) && ReportLoss(orders.token,3,{}));
    EndBattle(false);EndBattle(true);
    CHECK(Read().state.units[3].sorties==1 && Read().state.supplies==0);
    std::wstring exe=L"\""+std::wstring(args[0])+L"\"",arg=L"\""+a.wstring()+L"\"";
    CHECK(_wspawnl(_P_WAIT,args[0],exe.c_str(),arg.c_str(),nullptr)==0);
    Wire w{};Publish(w);
    NewSlot();WrittenSlot(b.c_str());CHECK(!Store(x));
    Receive(true,w);auto guest=Read();
    CHECK(guest.guest && guest.state.units[3].status==SosLost && !Store(guest));
    StartBattle();EndBattle(true);EndBattle(true);
    Receive(false,nullptr);
    CHECK(Read().state.supplies==400 && Read().state.units[3].status==Ready && !Read().state.clearedMainMask);
    LoadSlot(a.c_str());CHECK(Read().state.supplies==0);
    std::string bytes;
    CHECK(crew::ReadFileBytes(a.c_str(),&bytes) && bytes=="unchanged");
    CHECK(crew::ReplaceFileAtomic(file.c_str(),"{"));
    LoadSlot(a.c_str());auto bad=Read();
    CHECK(warned && !bad.available && !Store(bad));
    WrittenSlot(a.c_str());
    CHECK(crew::ReadFileBytes(file.c_str(),&bytes) && bytes=="{");
    DeleteSlot(a.c_str());CHECK(!fs::exists(file) && fs::exists(a));
    DeleteSlot(b.c_str());
    fs::remove(a);fs::remove(slot);fs::remove(second);fs::remove(dir);
}
