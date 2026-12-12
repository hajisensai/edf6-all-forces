// EOS performs the native game's SEARCH_TYPE range query before returning rooms.
// Namespace that existing key, including Coop's reflected family. Vanilla's
// invitation check also rejects the namespaced value before joining/loading data.
// A room on one of our mission packs (DLC 65..71, mission_packs.h) also carries the
// pack's identity (AF_PACK): a guest checks it before the native JoinLobby, so a
// different pack definition or a row this machine lacks is refused with a dialog
// instead of a black screen or the wrong mission (docs/mod-room-isolation.md).
#include "coop_attr.h"
#include "mod_room.h"
#include "coop_extension_api.h"
#include "mission_packs.h"
#include "pack_notice.h"
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <atomic>
#include "edf/patch.h"
#include "mission_packs_text.h"
#include "i18n.h"
namespace crew {
extern unsigned char* image;
void Log(const char* format,...) noexcept;
std::uint64_t TerrainDestructFingerprint() noexcept;
namespace {
constexpr char kTerrainAttr[]="AF_TERRAIN";
bool ParseTerrainAttr(const char* text,std::uint64_t& out) noexcept {
    if(!text || std::strlen(text)!=16)return false;
    std::uint64_t v=0;
    for(int i=0;i<16;++i) {
        const char c=text[i];
        const int d=c>='0' && c<='9' ? c-'0' : c>='A' && c<='F' ? c-'A'+10 : c>='a' && c<='f' ? c-'a'+10 : -1;
        if(d<0)return false;
        v=(v<<4)|static_cast<std::uint64_t>(d);
    }
    out=v;
    return true;
}
// EOS_Lobby_AttributeData: the value a union (int64 for type 1, a UTF-8 string for type 3).
struct Data { int version; const char* key; union { std::int64_t value; const char* text; }; int type; };
constexpr int kInt64=1,kString=3;
struct Attribute { int version; Data* data; int visibility; };
struct Options { int version; const Data* data; int mode; };
struct IndexOptions { int version; unsigned index; };
struct KeyOptions { int version; const char* key; };
struct JoinOptions { int version; void* details; const void* user; };
struct Info { int result; void* client; const char* lobby; };
using Callback=void(*)(const Info*);
using Put=int(*)(void*,const Options*);
using Copy=int(*)(void*,const IndexOptions*,Attribute**);
using CopyKey=int(*)(void*,const KeyOptions*,Attribute**);
using Release=void(*)(Attribute*);
using Join=void(*)(void*,const JoinOptions*,void*,Callback);
Put add=nullptr,filter=nullptr;
Copy copy=nullptr;
CopyKey rawCopy=nullptr;
Release release=nullptr;
Join join=nullptr;
using Create=void(*)(void*,const void*,void*,Callback);
Create create=nullptr;
std::atomic<bool> ready{false};
void Refuse(void* client,Callback cb) {
    const Info info{10,client,nullptr};
    if(cb)cb(&info);
}
// Room creation/join happens in the menu, before a mission or its participants
// exist. Check the installed bridge contract and installed admission hook only;
// never ask snapshot/world.ready or AF's mission gate here.
using ResolveCoop=FARPROC(*)(const char*) noexcept;
FARPROC CoopExport(const char* name) noexcept {
    const auto module=GetModuleHandleW(L"EDF6Coop.dll");
    return module ? GetProcAddress(module,name) : nullptr;
}
ResolveCoop resolveCoop=&CoopExport;
// The room protocol's EDF6Coop (coop_attr.h kRoomCoop*): an older one would refuse its own REJOIN / virtual rooms of
// this protocol. The player's words for it, nullptr when EDF6Coop is new enough.
const wchar_t* CoopVersionProblem() noexcept {
    thread_local wchar_t old[768];
    int a=0,b=0,c=0;
    const auto marker=reinterpret_cast<const char*>(resolveCoop("EDF6CoopVersion"));
    coopattr::CoopVersion v=coopattr::CoopVersion::unreadable;
    __try { v=coopattr::RoomCoopVersion(marker,&a,&b,&c); } __except(EXCEPTION_EXECUTE_HANDLER){v=coopattr::CoopVersion::unreadable;}
    if(v!=coopattr::CoopVersion::ok) {
        wchar_t found[64];
        if(v==coopattr::CoopVersion::old)swprintf_s(found,L"EDF6Coop %d.%d.%d",a,b,c);
        else swprintf_s(found,EDF_TR(L"这个 EDF6Coop（读不出版本）"));
        swprintf_s(old,EDF_TR(L"%ls 版本过旧：本版全军出击的联机房间需要 EDF6Coop %d.%d.%d 及以上（旧版不认新的房间协议，"
                   L"重新加入、虚拟房间会被拒绝）。请把 EDF6Coop 升级到 %d.%d.%d。"),found,coopattr::kRoomCoopMajor,coopattr::kRoomCoopMinor,
                   coopattr::kRoomCoopPatch,coopattr::kRoomCoopMajor,coopattr::kRoomCoopMinor,coopattr::kRoomCoopPatch);
        return old;
    }
    return nullptr;
}
const wchar_t* CoopDependencyProblem() noexcept {
    const auto get=reinterpret_cast<EDF6CoopGetExtensionApiFn>(resolveCoop("EDF6CoopGetExtensionApi"));
    if(!get)return EDF_TR(L"未安装匹配版本的 EDF6Coop，或当前版本过旧。");
    // Its version first: an EDF6Coop older than kRoomCoop* does not serve this build's extension ABI either (2.9.0's
    // version 2, net-5), and the player is told which version to upgrade to rather than "incompatible".
    if(const wchar_t* old=CoopVersionProblem())return old;
    EDF6CoopExtensionApi api{};
    if(get(EDF6COOP_EXTENSION_VERSION,sizeof(api),&api)!=1 || api.size!=sizeof(api) ||
       api.version!=EDF6COOP_EXTENSION_VERSION || !api.snapshot || !api.peer || !api.send || !api.poll || !api.sendState)
        return EDF_TR(L"EDF6Coop 联机扩展接口不兼容或不完整。");
    using AdmissionReady=std::uint32_t(*)();
    const auto admission=reinterpret_cast<AdmissionReady>(resolveCoop("EDF6Coop_MissionAdmissionReady"));
    if(!admission || !resolveCoop("EDF6Coop_ResolveMissionPlayerPuid"))
        return EDF_TR(L"EDF6Coop 缺少本版全军出击所需的任务准入与玩家身份接口。");
    // The members' EDF4.1 outfits (outfit41.cpp) and the room pre-sync travel on its member attributes: without them the
    // others would be shown in their stock outfits with no word said, so the room is refused with this reason instead.
    const auto attributes=reinterpret_cast<EDF6CoopGetMemberAttributeApiFn>(resolveCoop("EDF6CoopGetMemberAttributeApi"));
    if(!attributes || !coopattr::Usable(attributes(EDF6COOP_MEMBER_ATTRIBUTE_VERSION)))   // coop_attr.h: what every reader needs
        return EDF_TR(L"EDF6Coop 缺少成员属性接口（各玩家的 4.1 外观等联机同步需要），版本过旧。");
    // 2026-11-24 (net-2, net-7): support_net.cpp takes a frame's messages with one batch poll, and counts on an overflow
    // being recovered (a new generation once the links drain) rather than ending the plugins' networking for the mission.
    const auto capacity=reinterpret_cast<EDF6CoopGetExtensionCapacityFn>(resolveCoop("EDF6CoopGetExtensionCapacity"));
    EDF6CoopExtensionCapacity limits{};limits.size=sizeof(limits);
    constexpr std::uint32_t kNeeded=EDF6COOP_EXTENSION_CAPACITY_RECOVERABLE_FAULT|EDF6COOP_EXTENSION_CAPACITY_POLL_BATCH;
    if(!capacity || capacity(EDF6COOP_EXTENSION_CAPACITY_VERSION,sizeof(limits),&limits)!=1 || limits.size!=sizeof(limits) ||
       (limits.flags&kNeeded)!=kNeeded || !resolveCoop("EDF6CoopPollExtensionBatch"))
        return EDF_TR(L"EDF6Coop 缺少批量收包与拥塞后自动恢复的联机扩展接口，版本过旧。");
    if(admission()!=1)return EDF_TR(L"EDF6Coop 的任务准入保护尚未就绪，已阻止进入联机。");
    return nullptr;
}
void ShowCoopDependencyProblem(const wchar_t* problem) noexcept {
    wchar_t text[1024]{};
    swprintf_s(text,EDF_TR(L"全军出击联机需要匹配版本的 EDF6Coop。\n\n%ls\n\n请同时更新全军出击与 EDF6Coop。单机游戏仍可使用。"),problem);
    notice::Post("coop-dependency",EDF_TR(L"全军出击：无法创建或加入联机房间"),text,0);
}
using ShowDependencyProblem=void(*)(const wchar_t*) noexcept;
ShowDependencyProblem showDependencyProblem=&ShowCoopDependencyProblem;
using FindPack=const packs::Pack*(*)(std::int64_t) noexcept;
FindPack findPack=&InstalledMissionPack;
using GetTerrainFingerprint=std::uint64_t(*)() noexcept;
GetTerrainFingerprint getTerrainFingerprint=&TerrainDestructFingerprint;
bool RequireCoop(const char* action,void* client,Callback cb) {
    const wchar_t* problem=CoopDependencyProblem();
    if(!problem)return true;
    char reason[512]{};
    WideCharToMultiByte(CP_UTF8,0,problem,-1,reason,sizeof(reason),nullptr,nullptr);
    Log("ROOM %s refused: matching EDF6Coop required (extension v1, support protocol 2): %s",action,reason);
    Refuse(client,cb);
    showDependencyProblem(problem);
    return false;
}
void CreateRoom(void* h,const void* o,void* client,Callback cb) {
    if(!ready.load(std::memory_order_acquire)) {
        Log("ROOM create refused: reason=namespace-not-ready");
        return Refuse(client,cb);
    }
    if(!RequireCoop("create",client,cb))return;
    create(h,o,client,cb);
}
bool Type(const Data* d) noexcept {return d && d->key && d->type==1 && !std::strcmp(d->key,"SEARCH_TYPE");}
bool Content(const Data* d) noexcept {return d && d->key && d->type==kInt64 && !std::strcmp(d->key,"DLC");}
bool MissionNo(const Data* d) noexcept {return d && d->key && d->type==kInt64 && !std::strcmp(d->key,"MISSION_NO");}
// What this machine's room published last (PublishedRoomMission): room_pvp.cpp turns PvP on for a PvP preset map.
std::atomic<std::int64_t> publishedContent{-1},publishedMission{-1};
// The game publishes the room's content id (DLC, 0x749CF8); on one of our packs its identity goes with it, from this
// machine's EDF6VehicleCrew.packs.ini. A later change of the room's pack publishes DLC again, and with it the line.
int PublishContent(void* h,const Options* o) {
    const int result=add(h,o);
    const std::int64_t content=o->data->value;
    if(result || !packs::Reserved(content))return result;
    const packs::Pack* pack=findPack(content);
    char line[packs::kLineSize]{};
    if(!pack || !packs::Format(*pack,line)) {
        Log("ROOM publish: content %lld is a mission pack this machine has not installed: no %s",
            static_cast<long long>(content),packs::kAttribute);
        return result;
    }
    // The game's own versions of both structures (its EOS SDK's), as it passed them for DLC.
    Data identity{o->data->version,packs::kAttribute,{0},kString};
    identity.text=line;
    const Options options{o->version,&identity,o->mode};
    const int published=add(h,&options);
    Log("ROOM publish: %s=%s result=%d",packs::kAttribute,line,published);
    return published;
}
int Add(void* h,const Options* o) {
    if(o && Content(o->data))publishedContent.store(o->data->value);
    if(o && MissionNo(o->data))publishedMission.store(o->data->value);
    if(o && Content(o->data))return PublishContent(h,o);
    if(!o || !Type(o->data))return add(h,o);
    // A durable marker survives DirectNet's persisted room attributes, whose
    // game-facing type may already have been decoded by another wrapper.
    const Data profile{o->data->version,"AF_PROFILE",kAllForcesRoomProtocol,1};
    const Options marker{o->version,&profile,0};
    const int marked=add(h,&marker);
    if(marked)return marked;
    // Publish the host's terrain destruction data fingerprint alongside AF_PROFILE so mismatched peers are refused
    // before JoinLobby rather than admitted into the room.
    char terrainHex[17]{};
    std::snprintf(terrainHex,sizeof(terrainHex),"%016llX",static_cast<unsigned long long>(getTerrainFingerprint()));
    Data terrainAttr{o->data->version,kTerrainAttr,{0},kString};
    terrainAttr.text=terrainHex;
    const Options terrainOpt{o->version,&terrainAttr,0};
    const int terrMarked=add(h,&terrainOpt);
    if(terrMarked)return terrMarked;
    Data d=*o->data;d.value=EncodeAllForcesRoom(d.value);
    Options options=*o;options.data=&d;
    return add(h,&options);
}
int Filter(void* h,const Options* o) {
    if(!o || !Type(o->data))return filter(h,o);
    Data d=*o->data;d.value=EncodeAllForcesRoom(d.value);
    Options options=*o;options.data=&d;
    return filter(h,&options);
}
int CopyAttribute(void* h,const IndexOptions* o,Attribute** out) {
    const int result=copy(h,o,out);
    if(!result && out && *out && Type((*out)->data) && AllForcesWireType((*out)->data->value))
        (*out)->data->value=DecodeAllForcesRoom((*out)->data->value);
    return result;
}
// The room's mission pack against this machine's (mission_packs.h Admit): kOk for every room not on one of ours.
// `details` an EOS lobby details handle (rawCopy reads it); reason/ids for the log.
packs::Admission AdmitPack(void* details,std::int64_t& content,int& contentResult) {
    Attribute* attr=nullptr;
    const KeyOptions dlcKey{1,"DLC"};
    contentResult=rawCopy(details,&dlcKey,&attr);
    const bool numeric=contentResult==0 && attr && attr->data && attr->data->type==kInt64;
    content=numeric ? attr->data->value : -1;
    if(attr)release(attr);
    packs::Admission a{};
    if(!numeric) {   // the game publishes DLC with every room (0x749CF8): unreadable is no room to trust
        a.verdict=packs::Verdict::kMalformed;
        return a;
    }
    if(!packs::Reserved(content))return a;
    attr=nullptr;
    const KeyOptions lineKey{1,packs::kAttribute};
    const int lineResult=rawCopy(details,&lineKey,&attr);
    const char* line=lineResult==0 && attr && attr->data && attr->data->type==kString ? attr->data->text : nullptr;
    a=packs::Admit(content,line,findPack(content));
    if(attr)release(attr);
    return a;
}
// The dialog for a room refused for its mission pack (mission_packs.h Explain), the same on every route: the EOS join
// below and EDF6Coop's remembered / virtual rooms (EDF6AF_RoomPackCompatible). Shown on a thread of its own (the
// caller may be EOS's tick thread), never twice at once; `repeatMs` keeps an unchanged refusal from coming back
// sooner (EDF6Coop asks about its remembered room at each room search).
void ExplainPackRefusal(std::int64_t content,bool unread,const packs::Admission& a,const packs::Pack* local,
                        std::uint64_t repeatMs) noexcept {
    wchar_t text[1024]{};
    if(unread || !packs::Explain(content,a,local,text,sizeof(text)/sizeof(text[0])))
        swprintf_s(text,EDF_TR(L"无法读取房间的任务包（内容编号）。\n\n请稍后重试，或请开房者重新创建房间。"));
    char key[96]{};
    std::snprintf(key,sizeof(key),"room-pack;%lld;%s;%s;%d",static_cast<long long>(content),
                  unread ? "content-read-failed" : packs::Reason(a.verdict),a.host.id ? a.host.digest : "-",a.host.rows);
    if(!notice::Post(key,EDF_TR(L"全军出击：无法加入联机房间"),text,repeatMs))
        Log("ROOM join refused: the dialog for %s is already shown (not again)",key);
}
bool RoomPackAdmitted(void* details,void* client,Callback cb) {
    std::int64_t content=-1;
    int contentResult=0;
    const packs::Admission a=AdmitPack(details,content,contentResult);
    if(a.verdict==packs::Verdict::kOk)return true;
    const bool unread=content<0;   // AdmitPack's -1: no numeric DLC
    const packs::Pack* local=packs::Reserved(content) ? findPack(content) : nullptr;
    Log("ROOM join refused: reason=%s content=%lld content_result=%d host=%s/%s/%d local=%s/%s/%d missing_here=%d first=%d",
        unread ? "content-read-failed" : packs::Reason(a.verdict),static_cast<long long>(content),contentResult,
        a.host.id ? a.host.tag : "-",a.host.id ? a.host.digest : "-",a.host.rows,local ? local->tag : "-",
        local ? local->digest : "-",local ? local->rows : 0,a.missingHere,a.firstMissingHere);
    Refuse(client,cb);
    ExplainPackRefusal(content,unread,a,local,0);   // the player's own join: again at each try, once the last one is closed
    return false;
}
void ExplainTerrainRefusal(bool missingOrBad,std::uint64_t host,std::uint64_t mine,std::uint64_t repeatMs) noexcept {
    wchar_t text[1024]{};
    if(missingOrBad)
        swprintf_s(text,EDF_TR(L"无法读取房间的地形破坏数据指纹（AF_TERRAIN），无法加入房间。\n\n请双方安装同一版本的全军出击安装包后再联机。"));
    else
        swprintf_s(text,EDF_TR(L"本机的地形破坏数据（Mods\\MAP\\*.DESTRUCT）与开房者不一致（开房者 %016llX，本机 %016llX%ls），无法加入房间。\n\n"
                          L"请双方安装同一版本的全军出击安装包后再联机。"),
                   static_cast<unsigned long long>(host),static_cast<unsigned long long>(mine),mine==0 ? EDF_TR(L"：本机未安装") : L"");
    char key[96]{};
    std::snprintf(key,sizeof(key),"room-terrain;%d;%016llX;%016llX",missingOrBad ? 1 : 0,
                  static_cast<unsigned long long>(host),static_cast<unsigned long long>(mine));
    if(!notice::Post(key,EDF_TR(L"全军出击：无法加入联机房间"),text,repeatMs))
        Log("ROOM join refused: the dialog for %s is already shown (not again)",key);
}
bool RoomTerrainAdmitted(void* details,void* client,Callback cb) {
    Attribute* attr=nullptr;
    const KeyOptions key{1,kTerrainAttr};
    const int res=rawCopy(details,&key,&attr);
    const char* text=res==0 && attr && attr->data && attr->data->type==kString ? attr->data->text : nullptr;
    std::uint64_t host=0;
    const bool parsed=ParseTerrainAttr(text,host);
    if(attr)release(attr);
    const std::uint64_t mine=getTerrainFingerprint();
    if(parsed && host==mine)return true;
    Log("ROOM join refused: reason=%s host=%016llX local=%016llX attr_result=%d",
        !parsed ? "terrain-fingerprint-missing-or-invalid" : "terrain-fingerprint-mismatch",
        static_cast<unsigned long long>(host),static_cast<unsigned long long>(mine),res);
    Refuse(client,cb);
    ExplainTerrainRefusal(!parsed,host,mine,0);
    return false;
}
void JoinRoom(void* h,const JoinOptions* o,void* client,Callback cb) {
    if(!ready.load(std::memory_order_acquire)) {
        Log("ROOM join refused: reason=namespace-not-ready");
        return Refuse(client,cb);
    }
    if(!RequireCoop("join",client,cb))return;
    // A later-loaded All Forces wrapper can see Coop's synthetic lobby handles.
    // Ask their owner first: passing such a pointer to the EOS SDK is invalid.
    const auto coop=GetModuleHandleW(L"EDF6Coop.dll");
    using VirtualCheck=int(*)(void*);
    const auto check=coop ? reinterpret_cast<VirtualCheck>(GetProcAddress(coop,"EDF6Coop_AllForcesVirtualRoom")) : nullptr;
    const int virtualRoom=o && check ? check(o->details) : -1;
    if(virtualRoom==1) {
        // A synthetic handle is not EOS's: its persisted attributes (AF_PACK included) are Coop's to read, which this
        // plugin cannot do here. EDF6Coop (from hajisensai/edf-coop-stable#36) asks EDF6AF_RoomPackCompatible itself
        // before it lets such a room in (REJOIN, its virtual room, the full-lobby fallback), and that refusal shows the
        // same dialog; an older EDF6Coop does not (docs/mod-room-isolation.md).
        Log("ROOM join allowed: route=coop-virtual (the mission pack is EDF6Coop's to check: EDF6AF_RoomPackCompatible)");
        return join(h,o,client,cb);
    }
    Attribute* attr=nullptr;
    const KeyOptions key{1,"SEARCH_TYPE"};
    const int copied=virtualRoom<0 && o ? rawCopy(o->details,&key,&attr) : -1;
    const bool typed=copied==0 && attr && Type(attr->data);
    const std::int64_t wireType=typed ? attr->data->value : 0;
    const bool allowed=typed && AllForcesWireType(wireType);
    if(attr)release(attr);
    if(allowed) {
        if(!RoomPackAdmitted(o->details,client,cb))return;   // EOS_InvalidParameters, a dialog, no native join
        if(!RoomTerrainAdmitted(o->details,client,cb))return;
        Log("ROOM join allowed: route=eos SEARCH_TYPE=%#llx",static_cast<unsigned long long>(wireType));
        return join(h,o,client,cb);
    }
    const char* reason=!o ? "missing-options" : virtualRoom==0 ? "coop-virtual-profile-rejected" :
        copied!=0 ? "search-type-read-failed" : !typed ? "search-type-invalid" : "incompatible-search-type";
    const std::int64_t other=typed ? OtherAllForcesProtocol(wireType) : 0;
    Log("ROOM join refused: reason=%s virtual=%d attribute_result=%d numeric=%d SEARCH_TYPE=%#llx room_protocol=%lld local=%lld",
        reason,virtualRoom,copied,typed,static_cast<unsigned long long>(wireType),static_cast<long long>(other),
        static_cast<long long>(kAllForcesRoomProtocol));
    // EOS_InvalidParameters. No original JoinLobby call and therefore no
    // game session/resource loading, including direct invitations to vanilla.
    Refuse(client,cb);
    // Another build's All Forces room (an invitation, a remembered room): no compatibility (CLAUDE.md), the player told
    // which protocol each side runs and that the whole room must run the same build.
    if(other) {
        wchar_t text[1024]{};
        if(other<kAllForcesRoomProtocol)
            swprintf_s(text,EDF_TR(L"这个房间是旧版本的全军出击（房间协议 %lld），本机是房间协议 %lld。\n\n联机要求房间内所有人使用同一版本的全军出击，"
                              L"旧版本不能进房。请让开房者更新到与本机相同的版本后再加入。"),
                       static_cast<long long>(other),static_cast<long long>(kAllForcesRoomProtocol));
        else
            swprintf_s(text,EDF_TR(L"这个房间是新版本的全军出击（房间协议 %lld），本机是房间协议 %lld。\n\n联机要求房间内所有人使用同一版本的全军出击，"
                              L"旧版本不能进房。请把本机全军出击更新到开房者的版本后再加入。"),
                       static_cast<long long>(other),static_cast<long long>(kAllForcesRoomProtocol));
        notice::Post("room-protocol",EDF_TR(L"全军出击：无法加入联机房间"),text,0);
    }
}
void** Slot(const char* name) noexcept {
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    const auto rva=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if(!rva)return nullptr;
    for(auto p=reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(image+rva);p->Name;++p) {
        if(_stricmp(reinterpret_cast<const char*>(image+p->Name),"EOSSDK-Win64-Shipping.dll") || !p->OriginalFirstThunk)continue;
        auto names=reinterpret_cast<const IMAGE_THUNK_DATA64*>(image+p->OriginalFirstThunk);
        auto slots=reinterpret_cast<IMAGE_THUNK_DATA64*>(image+p->FirstThunk);
        for(;names->u1.AddressOfData;++names,++slots) {
            if(IMAGE_SNAP_BY_ORDINAL64(names->u1.Ordinal))continue;
            const auto* byName=reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(image+names->u1.AddressOfData);
            if(!std::strcmp(reinterpret_cast<const char*>(byName->Name),name))return reinterpret_cast<void**>(&slots->u1.Function);
        }
    }
    return nullptr;
}
bool InstallHooks() noexcept {
    ready.store(false,std::memory_order_release);
    // Install entry gates first and leave them resident if any subsequent setup
    // fails. A half-installed namespace must never publish/join a vanilla room.
    const char* names[]={"EOS_Lobby_CreateLobby","EOS_Lobby_JoinLobby","EOS_LobbyModification_AddAttribute","EOS_LobbySearch_SetParameter","EOS_LobbyDetails_CopyAttributeByIndex"};
    void* hooks[]={reinterpret_cast<void*>(&CreateRoom),reinterpret_cast<void*>(&JoinRoom),reinterpret_cast<void*>(&Add),reinterpret_cast<void*>(&Filter),reinterpret_cast<void*>(&CopyAttribute)};
    void** next[]={reinterpret_cast<void**>(&create),reinterpret_cast<void**>(&join),reinterpret_cast<void**>(&add),reinterpret_cast<void**>(&filter),reinterpret_cast<void**>(&copy)};
    void** slots[5]{};
    for(unsigned i=0;i<2;++i)if(!(slots[i]=Slot(names[i])))return false;
    for(unsigned i=0;i<5;++i) {
        if(i>=2 && !(slots[i]=Slot(names[i])))return false;
        if(edf::ChainVtableSlot(slots[i],hooks[i],next[i]))continue;
        for(unsigned j=2;j<i;++j)edf::PatchVtableSlot(slots[j],hooks[j],*next[j]);
        return false;
    }
    if(!rawCopy || !release)return false;
    ready.store(true,std::memory_order_release);
    return true;
}
}
bool InstallModRoom() noexcept {
    const auto eos=GetModuleHandleW(L"EOSSDK-Win64-Shipping.dll");
    if(!image)return false;
    rawCopy=eos ? reinterpret_cast<CopyKey>(GetProcAddress(eos,"EOS_LobbyDetails_CopyAttributeByKey")) : nullptr;
    release=eos ? reinterpret_cast<Release>(GetProcAddress(eos,"EOS_Lobby_Attribute_Release")) : nullptr;
    return InstallHooks();
}
}
// Coop reads EOS directly as well as through EDF's IAT. Its read side uses this
// bridge, never the presence of the resource files or a permissive metadata flag.
namespace crew {
bool PublishedRoomMission(std::int64_t* content,std::int64_t* mission) noexcept {
    const std::int64_t c=publishedContent.load(),m=publishedMission.load();
    if(c<0 || m<0)return false;
    if(content)*content=c;
    if(mission)*mission=m;
    return true;
}
}
extern "C" __declspec(dllexport) std::int64_t EDF6AF_DecodeRoomType(std::int64_t value) noexcept {
    return crew::DecodeAllForcesRoom(value);
}
// The room namespace this build publishes and accepts (mod_room.h): SEARCH_TYPE's prefix and the AF_PROFILE value.
// EDF6Coop's own EOS reads take them from here, so a new room protocol is one change on this side.
extern "C" __declspec(dllexport) std::int64_t EDF6AF_RoomPrefix() noexcept { return crew::kAllForcesRoomPrefix; }
extern "C" __declspec(dllexport) std::int64_t EDF6AF_RoomProfile() noexcept { return crew::kAllForcesRoomProtocol; }
// For EDF6Coop's remembered / virtual rooms (their attributes persisted by Coop, which All Forces cannot read through
// a synthetic handle): 1 when a room with content id `dlc` and AF_PACK `line` (nullptr: absent) may be joined here,
// 0 when not: logged, and the player told why in the EOS route's dialog (ExplainPackRefusal: on its own thread, so
// the caller, EOS's tick thread, is never held up; the same refusal not again within a minute). EDF6Coop calls it
// (hajisensai/edf-coop-stable#36) where it admits a remembered room: REJOIN, its virtual room, the full-lobby
// fallback, and the remembered room it adds to a failed room search.
extern "C" __declspec(dllexport) int EDF6AF_RoomPackCompatible(std::int64_t dlc,const char* line) noexcept {
    const crew::packs::Pack* const local=crew::packs::Reserved(dlc) ? crew::findPack(dlc) : nullptr;
    const auto a=crew::packs::Admit(dlc,line,local);
    if(a.verdict==crew::packs::Verdict::kOk)return 1;
    crew::Log("ROOM pack check (EDF6Coop): refused reason=%s content=%lld host=%s/%s/%d local=%s/%s/%d missing_here=%d first=%d",
        crew::packs::Reason(a.verdict),static_cast<long long>(dlc),a.host.id ? a.host.tag : "-",a.host.id ? a.host.digest : "-",
        a.host.rows,local ? local->tag : "-",local ? local->digest : "-",local ? local->rows : 0,a.missingHere,a.firstMissingHere);
    crew::ExplainPackRefusal(dlc,false,a,local,60000);
    return 0;
}
extern "C" __declspec(dllexport) int EDF6AF_RoomTerrainCompatible(const char* line) noexcept {
    std::uint64_t host=0;
    const bool parsed=crew::ParseTerrainAttr(line,host);
    const std::uint64_t mine=crew::getTerrainFingerprint();
    if(parsed && host==mine)return 1;
    crew::Log("ROOM terrain check (EDF6Coop): refused reason=%s host=%016llX local=%016llX",
              !parsed ? "terrain-fingerprint-missing-or-invalid" : "terrain-fingerprint-mismatch",
              static_cast<unsigned long long>(host),static_cast<unsigned long long>(mine));
    crew::ExplainTerrainRefusal(!parsed,host,mine,60000);
    return 0;
}
extern "C" __declspec(dllexport) bool EDF6AF_RoomIsolationReady() noexcept {
    // Coop also asks this before its synthetic/full-lobby DirectNet joins,
    // which may sit outside our native EOS import hook in the chain.
    // EDF6Coop's own routes (REJOIN, its virtual rooms) show no dialog of ours otherwise: an EDF6Coop too old for the
    // room protocol is told once a minute here, on a thread of its own (pack_notice.h).
    if(crew::resolveCoop("EDF6CoopGetExtensionApi"))if(const wchar_t* old=crew::CoopVersionProblem())crew::notice::Post("coop-room-version",EDF_TR(L"全军出击：请升级 EDF6Coop"),old,60000);
    return crew::ready.load(std::memory_order_acquire) && crew::CoopDependencyProblem()==nullptr;
}
