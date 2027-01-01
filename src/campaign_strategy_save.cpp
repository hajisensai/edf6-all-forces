#include "campaign_strategy_save.h"
#include "campaign_strategy_codec.h"
#include "campaign_strategy_net.h"
#include "loadout_file.h"
#include "plugin_log.h"
#include "worldmap.h"
#include <mutex>
#include <cwchar>

namespace crew::campaign {
namespace {
std::mutex gate;
CampaignState local,remote;
bool guest=false,received=false,ready=false,fresh=false;
wchar_t path[MAX_PATH]{};
std::uint64_t revision=1,serial=0;
Orders orders;
MissionReport report{};
bool visiting=false;

bool Sidecar(const wchar_t* main,wchar_t (&out)[MAX_PATH]) noexcept {
    if(!main)return false;
    const auto* leaf=std::wcsrchr(main,L'\\');
    if(!leaf)leaf=std::wcsrchr(main,L'/');
    if(!leaf || _wcsicmp(leaf+1,L"MAIN.GST"))return false;
    return _snwprintf_s(out,_TRUNCATE,L"%.*lsEDF6AF.campaign.json",int(leaf+1-main),main)>0;
}
void Reset() noexcept {
    ready=fresh=false;path[0]=0;orders={};++revision;local={};
}
bool Write(const CampaignState& s) noexcept {
    if(!Valid(s))return false;
    try {
        if(path[0] && ReplaceFileAtomic(path,Encode(s))){local=s;++revision;return true;}
    }catch(...){Log("CAMPAIGN encoding failed");}
    Log("CAMPAIGN cannot commit %ls",path);return false;
}
}
void NewSlot() noexcept {
    std::lock_guard guard(gate);Reset();fresh=true;
}
void WrittenSlot(const wchar_t* main) noexcept {
    std::lock_guard guard(gate);
    if(!fresh || !Sidecar(main,path))return;
    ready=Write(local);fresh=!ready;
}
void LoadSlot(const wchar_t* main) noexcept {
    std::lock_guard guard(gate);Reset();
    if(!Sidecar(main,path)){Log("CAMPAIGN no slot path; locked");return;}
    if(GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES && GetLastError()==ERROR_FILE_NOT_FOUND){
        ready=true;return;   // read-only visits do not create a sidecar
    }
    std::string raw;
    ready=ReadFileBytes(path,&raw) && raw.size()<4096 && Decode(raw,local);
    if(!ready)Log("CAMPAIGN corrupt or unreadable %ls; writes locked",path);
    else Log("CAMPAIGN loaded %ls supplies=%u samples=%u",path,local.supplies,local.samples);
}
void DeleteSlot(const wchar_t* main) noexcept {
    std::lock_guard guard(gate);
    wchar_t file[MAX_PATH];
    if(!Sidecar(main,file))return;
    if(!_wcsicmp(path,file))Reset();
    if(!DeleteFileW(file) && GetLastError()!=ERROR_FILE_NOT_FOUND)Log("CAMPAIGN delete failed %ls",file);
}
Snapshot Read() noexcept {
    std::lock_guard guard(gate);
    Snapshot snap{guest?remote:local,revision,guest,ready && (!guest || received)};
    snap.state.supplies=local.supplies;snap.state.samples=local.samples;
    return snap;
}
bool Store(Snapshot& edited) noexcept {
    std::lock_guard guard(gate);
    if(guest || !ready || edited.revision!=revision || !Write(edited.state))return false;
    edited.revision=revision;return true;
}
void Publish(Wire& word) noexcept {
    std::lock_guard guard(gate);
    if(ready && !guest)Pack(local,word);
}
void Receive(bool visitor,const std::uint64_t* word) noexcept {
    std::lock_guard guard(gate);
    if(visitor!=guest)++revision;
    guest=visitor;received=visitor && Unpack(word,remote);
}
void StartBattle() noexcept {
    const auto* key=worldmapui::CurrentKey();
    std::lock_guard guard(gate);
    orders={};
    const auto& s=guest?remote:local;
    if(!ready || (guest && !received) || !key || !s.selected || std::wcscmp(key,Keys[s.selected]))return;
    visiting=guest;orders.state=s;orders.token=++serial;
    if(Neutralized(s,s.selected))orders.dronePercent=orders.airCooldownPercent=50;
    report={s.selected,false};
    Log("CAMPAIGN battle %d guest=%d",report.mission,visiting);
}
Orders CurrentOrders() noexcept {std::lock_guard guard(gate);return orders;}
bool ReportLoss(std::uint64_t token,int id,Loss l) noexcept {
    std::lock_guard guard(gate);
    if(!token || token!=orders.token || visiting || id<0 || id>=6 || !Contains(orders.state.deployUnits,id)
        || (l.aliveMask&~orders.state.units[id].aliveSlotMask))return false;
    l.observed=true;report.losses[id]=l;return true;
}
void EndBattle(bool cleared) noexcept {
    std::lock_guard guard(gate);
    if(!orders.token)return;
    orders.token=0;report.won=cleared;
    auto s=local;
    if(visiting){if(!cleared)return;Award(s,Rewards[report.mission]);}
    else if(!SettleMission(s,report))return;
    if(Write(s))Log("CAMPAIGN settled %d win=%d supplies=%u samples=%u",report.mission,cleared,s.supplies,s.samples);
}
}
