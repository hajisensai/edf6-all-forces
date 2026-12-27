// npc_arms.h. EDF.dll TimeDateStamp 0x678CCB46, RVAs. GameStatus (*(EDF+0x20B2890)) slot 0: its class (+0x6E90), its 6
// weapon ids per class (+0x6E98 + class*0x18), the weapon records (weapon_records.h: u32 flags, bit 0 owned, then 8 star
// bytes): docs/re/loadout-re.md, as src/loadout.cpp reads them. The preload (0x7A3780 on *(EDF+0x20B29A8)) is
// debug_spawn.cpp's, checked by the same bytes. Whether one file is loaded is read from the resource manager itself
// (docs/re/airdrop-vehicle-re.md), not from its global completion query 0x7A3600 that any other load holds.
#include "npc_arms.h"
#include "npc_tier.h"
#include "npcai.h"
#include "scene.h"
#include "soldier_type_logic.h"
#include "stores.h"
#include "support_soldier.h"
#include "support_firepower.h"
#include "weapon_records.h"
#include "weapon_load_activity.h"
#include "memory.h"
#include <cstring>
#include <cwchar>
#include <iterator>
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"

namespace crew {
namespace {
constexpr unsigned kGameStatus=0x20B2890;
constexpr std::size_t kClass=0x6E90,kWeapons=0x6E98,kClassStride=0x18,kRecordStars=4;
constexpr int kSlotsPerClass[4]={4,4,5,6};   // src/loadout.cpp: Ranger, Wing Diver, Air Raider, Fencer
constexpr int kFencerClass=3;                 // its slots 0..3: Slot1L, 1R, 2L, 2R (docs/re/loadout-re.md 1.2)
constexpr unsigned kPreload=0x7A3780;
constexpr std::size_t kPreloadMgr=0x20B29A8,kObjectMgr=0x20B2958;
const unsigned char kPreloadSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48};
using PreloadFn=void(*)(void*,const wchar_t*,std::int32_t,std::int32_t);

// The resource manager M=*(EDF+0x20B29A8), as its load worker 0x7A1DE0 (run by WorkThread 0x7A3D30) and dispatcher
// 0x7A38D0 use it. The worker, under the lock M+0xC0: a file whose key is in the map M+0x110 is loaded; else, one whose
// path is in the global in-progress list EDF+0x20B3888 is being loaded by another thread (the worker returns at once);
// else it joins that list, loads (lock released), then (lock again) enters the map and leaves the list, and loads its
// dependencies before its WorkThread clears busy. So a file is loaded once its path is in the map, in no in-progress
// list node, and no busy WorkThread is loading it. Keys (0xAC8A0): the path with a-z upper-cased and '/' as '\', a
// MSVC wstring (+0 buffer or pointer, +0x10 size, +0x18 capacity), its u32 sum of UTF-16 units at +0x20. Map keys also
// carry the load's two flags (+0x28, +0x2C; ours 2 and -1) that order the map first, and the in-progress test is by
// path alone: another load of the file with other flags is the same file, so the map is walked whole by path.
constexpr std::size_t kResLock=0xC0,kResMap=0x110,kResMapSize=0x118,kResThreads=0x148,kResThreadStride=0x90,
                      kResThreadBusy=0x5C,kResThreadPath=0x60;
constexpr int kResThreadCount=4;
constexpr std::size_t kLoadingList=0x20B3888;
constexpr std::size_t kNodeLeft=0,kNodeParent=8,kNodeRight=0x10,kNodeNil=0x19,kMapNodeKey=0x20,kListNodeKey=0x10;
constexpr std::size_t kKeySize=0x10,kKeyCapacity=0x18,kKeyHash=0x20;
struct ResSig { unsigned rva; unsigned char bytes[16]; std::size_t n; };
const ResSig kResSigs[]={
    // 0x7A23FF: null handler result skips both publishing the map node and erasing the in-progress key.
    {0x7A23FF,{0x48,0x83,0x7D,0xA8,0x00,0x0F,0x84,0x16,0x06,0x00,0x00},11},
    // 0x7A1E35: mov rdx,[r13+40h] (the WorkThread's manager); add rdx,0C0h (its lock)
    {0x7A1E35,{0x49,0x8B,0x55,0x40,0x48,0x81,0xC2,0xC0,0x00,0x00,0x00},11},
    // 0x7A1EFC: mov rsi,[r13+40h]; mov r14,[rsi+110h] (the map's head); mov rbx,[r14+8] (its root)
    {0x7A1EFC,{0x49,0x8B,0x75,0x40,0x4C,0x8B,0xB6,0x10,0x01,0x00,0x00,0x49,0x8B,0x5E,0x08},15},
    // 0x7A1F0E: cmp byte [rbx+19h],0 (isnil); jne; lea rcx,[rbx+20h] (the key); cmp [rcx+28h],r12d (the first flag)
    {0x7A1F0E,{0x80,0x7B,0x19,0x00,0x75,0x33,0x48,0x8D,0x4B,0x20,0x44,0x39,0x61,0x28},14},
    // 0x7A1F89: mov rsi,[rip+19118F8h] (the in-progress list 0x20B3888); mov rax,[rsi]
    {0x7A1F89,{0x48,0x8B,0x35,0xF8,0x18,0x91,0x01,0x48,0x8B,0x06},10},
    // 0x7A1FB3: lea r10,[rax+10h] (the list node's key); cmp [r10+20h],edi (its sum)
    {0x7A1FB3,{0x4C,0x8D,0x50,0x10,0x41,0x39,0x7A,0x20},8},
    // 0x7A3E09: movzx eax,byte [rbx+5Ch] (busy); test al,al; je; lea rdx,[rbx+60h] (the path), then call 0x7A1DE0
    {0x7A3E09,{0x0F,0xB6,0x43,0x5C,0x84,0xC0,0x74,0x29,0x48,0x8D,0x53,0x60},12},
    // 0x7A3A32 (the dispatcher, this M+8): add rcx,90h (the next WorkThread); cmp rbx,4
    {0x7A3A32,{0x48,0x81,0xC1,0x90,0x00,0x00,0x00,0x48,0x83,0xFB,0x04},11},
    // 0x7A3A9B: lea rcx,[r13+1A0h] (WorkThread 0's path, M+0x1A8 = M+0x148+0x60)
    {0x7A3A9B,{0x49,0x8D,0x8D,0xA0,0x01,0x00,0x00},7},
};

// The weapon paths of this mission: loaded (the mission's own preload, or a load this asked for that completed) or
// asked for and not yet reported done. Bounded: a mission sees few distinct support weapons (each requester's 14 kinds).
constexpr int kPathsMost=128;
struct PathSet {
    int count=0;
    wchar_t path[kPathsMost][96]{};
    bool Has(const wchar_t* p) const noexcept {
        for(int i=0;i<count;++i)if(!_wcsicmp(path[i],p))return true;
        return false;
    }
    bool Full() const noexcept { return count>=kPathsMost; }
    bool Add(const wchar_t* p) noexcept {
        if(Has(p))return true;
        if(count>=kPathsMost)return false;
        wcscpy_s(path[count++],p);return true;
    }
};
PathSet loaded,asked;
void* mission=nullptr;   // the object manager the sets belong to
bool noPlayerLogged=false;   // this mission's "no live player" line written (NoLivePlayer)

// The preload and the manager's layout, set once their bytes matched (tests/npc_arms_test.cpp records them instead).
int profileState=-1;
PreloadFn preloadFn=nullptr;
bool Profile() noexcept {
    if(profileState<0) {
        bool ok=Matches(kPreload,kPreloadSig,sizeof(kPreloadSig));
        for(const auto& sig:kResSigs)ok=ok && Matches(sig.rva,sig.bytes,sig.n);
        if(ok)preloadFn=reinterpret_cast<PreloadFn>(image+kPreload);
        profileState=ok ? 1 : 0;
    }
    return profileState==1;
}

// A path as the manager keys it: a-z upper-cased, '/' as '\' (0xAC8A0 by 0x452F0 / 0x477E0), and its sum.
struct ResKey { wchar_t text[96]{}; std::size_t size=0; std::uint32_t sum=0; };
bool MakeResKey(const wchar_t* path,ResKey& key) noexcept {
    key.size=0;key.sum=0;
    for(;path[key.size];++key.size) {
        if(key.size+1>=std::size(key.text))return false;
        wchar_t c=path[key.size];
        if(c>=L'a' && c<=L'z')c=static_cast<wchar_t>(c-(L'a'-L'A'));
        else if(c==L'/')c=L'\\';
        key.text[key.size]=c;key.sum+=static_cast<std::uint16_t>(c);
    }
    key.text[key.size]=0;
    return true;
}
// Whether the manager's wstring key at `k` is `key`: its sum, size and units (the worker's own test, 0x7A1FB7).
bool KeyIs(const unsigned char* k,const ResKey& key) {
    if(At<std::uint32_t>(k,kKeyHash)!=key.sum || At<std::size_t>(k,kKeySize)!=key.size)return false;
    const auto* text=At<std::size_t>(k,kKeyCapacity)>=8 ? At<const wchar_t*>(k,0) : reinterpret_cast<const wchar_t*>(k);
    return !std::wmemcmp(text,key.text,key.size);
}
bool Nil(const unsigned char* n) { return At<std::uint8_t>(n,kNodeNil)!=0; }
const unsigned char* Link(const unsigned char* n,std::size_t at) { return At<const unsigned char*>(n,at); }
// The next node of an MSVC std::map in order (the head after the last).
const unsigned char* NextNode(const unsigned char* n) {
    const auto* r=Link(n,kNodeRight);
    if(!Nil(r)) {
        while(!Nil(Link(r,kNodeLeft)))r=Link(r,kNodeLeft);
        return r;
    }
    const auto* p=Link(n,kNodeParent);
    while(!Nil(p) && n==Link(p,kNodeRight)){n=p;p=Link(p,kNodeParent);}
    return p;
}
enum class FileLoad { loaded,loading,failed,faulted };
// Under the manager's lock: the map, the in-progress list, the WorkThreads.
FileLoad ReadFileLoad(const unsigned char* mgr,const ResKey& key) noexcept {
    __try {
        const auto* head=Link(mgr,kResMap);
        const std::size_t count=At<std::size_t>(mgr,kResMapSize);
        const auto* n=Link(head,kNodeParent);   // the root, then the leftmost
        if(Nil(n))n=head;
        else while(!Nil(Link(n,kNodeLeft)))n=Link(n,kNodeLeft);
        bool mapped=false;
        for(std::size_t i=0;n!=head && i<count && !mapped;++i,n=NextNode(n))mapped=KeyIs(n+kMapNodeKey,key);
        const auto* list=At<const unsigned char*>(image,kLoadingList);
        bool listed=false;
        std::size_t remaining=At<std::size_t>(image,kLoadingList+sizeof(void*));
        for(const auto* e=Link(list,0);e!=list;e=Link(e,0)) {
            if(!remaining--)return FileLoad::faulted;
            if(KeyIs(e+kListNodeKey,key)){listed=true;break;}
        }
        if(!mapped && !listed)return FileLoad::loading;   // queued; no worker owns it yet
        const bool tracked=weaponload::allSites.load();
        if(tracked && weaponload::Active::Contains(key.text,key.size))return FileLoad::loading;
        for(int t=0;t<kResThreadCount;++t) {
            const unsigned char* const w=mgr+kResThreads+t*kResThreadStride;
            // A mismatched/partial instrumentation profile cannot identify nested loads. A primary worker
            // joins every dependency worker before clearing busy, so in this fallback wait for all four.
            if(At<std::uint8_t>(w,kResThreadBusy) && (!tracked || KeyIs(w+kResThreadPath,key)))return FileLoad::loading;
        }
        // 7A1DE0 only maps the resource and erases its in-progress node on a non-null loader result.
        // A retained node without a map entry after every invocation for this path returned is a failed load.
        if(!mapped)return FileLoad::failed;
        return listed ? FileLoad::loading : FileLoad::loaded;
    } __except(EXCEPTION_EXECUTE_HANDLER){return FileLoad::faulted;}
}
FileLoad QueryFileLoad(const wchar_t* path) noexcept {
    ResKey key;
    if(!MakeResKey(path,key))return FileLoad::faulted;
    unsigned char* mgr=nullptr;
    __try { mgr=At<unsigned char*>(image,kPreloadMgr); } __except(EXCEPTION_EXECUTE_HANDLER){return FileLoad::faulted;}
    if(!mgr)return FileLoad::faulted;
    auto* const lock=reinterpret_cast<CRITICAL_SECTION*>(mgr+kResLock);
    EnterCriticalSection(lock);
    const FileLoad l=ReadFileLoad(mgr,key);
    LeaveCriticalSection(lock);
    return l;
}
void* ObjectManager() noexcept {
    __try { return At<void*>(image,kObjectMgr); } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}
// The mission boundary (PreloadNpcArms, from MissionStart): the sets begin empty whether or not the object manager moved.
// The same requester can supply many independent crews in a step. Only
// deduplicate diagnostics. Loadout selection always sees the live records.
support_net::RequesterArms lastLogged{};
void Reset() noexcept { lastLogged={};mission=ObjectManager();loaded.count=0;asked.count=0;noPlayerLogged=false; }
// Between mission starts, another object manager is another mission too: the sets were the last mission's.
void Follow() noexcept {
    if(ObjectManager()!=mission)Reset();
}
bool Queue(const wchar_t* path) noexcept {
    __try {
        void* const mgr=At<void*>(image,kPreloadMgr);
        if(!mgr || !preloadFn)return false;
        preloadFn(mgr,path,2,-1);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("SUPPORT arms: queuing the load of %ls faulted",path);return false;}
}

struct Records { unsigned char* gs=nullptr; };
bool Owned(const void* context,int id) noexcept {
    auto* gs=static_cast<const Records*>(context)->gs;
    unsigned char* const r=WeaponRecord(gs,static_cast<std::uint32_t>(id));
    return r && Readable(r,4) && (At<std::uint32_t>(r,0)&1u);
}
bool Stars(const void* context,int id,std::uint8_t* out) noexcept {
    auto* gs=static_cast<const Records*>(context)->gs;
    unsigned char* const r=WeaponRecord(gs,static_cast<std::uint32_t>(id));
    if(!r || !Readable(r+kRecordStars,npctier::kStarCount))return false;
    std::memcpy(out,r+kRecordStars,npctier::kStarCount);
    return true;
}
// Whose equipped weapons an inventory takes: none (the records and the saved Fencer hands only), the save's (the game
// status's class and its slots: the mission's preload, before any soldier is built) or the live soldier's own.
enum class Equipped { none,saved,live };
// The game status's weapon records, and its Fencer hand slots into `inv` (the Fencer class's, whatever class plays now);
// with `saved`, its class's slots too.
bool ReadInventory(Records& records,npctier::Inventory& inv,bool saved) noexcept {
    __try {
        records.gs=At<unsigned char*>(image,kGameStatus);
        if(!records.gs || !Readable(records.gs+kClass,4) || !Readable(records.gs+kWeapons,4*kClassStride))return false;
        const auto cls=At<std::int32_t>(records.gs,kClass);
        if(saved && cls>=0 && cls<4)
            for(int i=0;i<kSlotsPerClass[cls];++i)inv.equipped[i]=At<std::int32_t>(records.gs,kWeapons+cls*kClassStride+i*4);
        for(int i=0;i<npctier::kFencerHandSlots;++i)inv.fencer[i]=At<std::int32_t>(records.gs,kWeapons+kFencerClass*kClassStride+i*4);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    inv.context=&records;inv.owned=&Owned;inv.stars=&Stars;
    return true;
}
// This machine's live player soldier as it plays (PlayerHuman), not the save: the test range's loadout (loadout.cpp)
// writes its class and weapons into the game status only around the build and puts the save's back after, and a class
// the plugin builds (soldier_factory.cpp) is in no save. Its class: the soldier's vtable slot 83 (+0x298), the one the
// game's GetPlayerSoldierType 0x1B5030 asks (AssultSoldier 0x550A20 0, PaleWing 0x580510 1, Engineer 0x563D90 2,
// HeavyArmor 0x567240 3; the plugin's classes 4 / 5). Its weapons: [+0x1950] (count +0x1960), which the player build
// 0x5A3F90 fills one per loadout id in the loadout's order (0x5A4330..0x5A44D3, no id skipped), each known by its SGO
// file (npctier::WeaponIdOfFile). A Fencer's first four are its hand slots 1L, 1R, 2L, 2R.
constexpr std::size_t kSoldierWeapons=0x1950,kSoldierWeaponCount=0x1960;
constexpr std::uint64_t kSoldierWeaponsMost=64;
using SoldierTypeFn=int(__fastcall*)(void*);
bool ReadLive(const unsigned char* soldier,npctier::Inventory& inv,int* playerClass) noexcept {
    if(!soldier || !IsSoldierClass(soldier))return false;
    int cls=-1;
    __try {
        auto* const self=const_cast<unsigned char*>(soldier);
        cls=(*reinterpret_cast<SoldierTypeFn* const*>(self))[soldier_type::kSlotType](self);
        if(!Readable(soldier,kSoldierWeaponCount+8))return false;
        const auto list=At<const unsigned char* const*>(soldier,kSoldierWeapons);
        const auto n=At<std::uint64_t>(soldier,kSoldierWeaponCount);
        if(n>kSoldierWeaponsMost || (n && (!list || !Readable(list,static_cast<std::size_t>(n)*8))))return false;
        const int slots=cls>=0 && cls<4 ? kSlotsPerClass[cls] : 0;
        for(int i=0;i<npctier::kWeaponSlots;++i) {
            inv.equipped[i]=-1;
            if(i>=slots || static_cast<std::uint64_t>(i)>=n)continue;
            std::size_t length=0;
            const wchar_t* file=WeaponFile(list[i],&length);
            inv.equipped[i]=npctier::WeaponIdOfFile(file,length);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
    if(cls==kFencerClass)for(int i=0;i<npctier::kFencerHandSlots;++i)inv.fencer[i]=inv.equipped[i];
    if(playerClass)*playerClass=cls;
    return true;
}
// The requester's inventory: the records and the saved Fencer hands, then what `how` says is equipped.
bool ReadPlayer(Records& records,npctier::Inventory& inv,Equipped how,const unsigned char* soldier=nullptr,
                int* playerClass=nullptr) noexcept {
    if(!ReadInventory(records,inv,how==Equipped::saved))return false;
    // No level for this mission (not read, or off in the ini): no cap, the tier below alone (npc_tier.h level cap).
    std::int32_t difficulty=0;float progress=0.0f;int level=-1;
    inv.levelCap=Cfg().npcWeaponLevelCap && SupportMissionLevel(difficulty,progress,level) ? level : -1;
    return how!=Equipped::live || ReadLive(soldier,inv,playerClass);
}
void NoLivePlayer(const char* what) noexcept {
    if(noPlayerLogged)return;
    noPlayerLogged=true;
    Log("SUPPORT arms: %s: this machine's player soldier is not live or not readable: no player weapons, the stock templates'",what);
}
// Whether `plan`'s weapon `word` (a main hand: `hand` false) for `kind` is loaded here; its path asked for when not.
enum class Load { ready,waiting,refused };
Load Ask(std::uint64_t word,SupportWeapon kind,bool hand) noexcept {
    npctier::Arms a;wchar_t path[96];
    if(!(hand ? npctier::UnpackHand(word,kind,&a) : npctier::UnpackArms(word,kind,&a)) || !a.on ||
       !(hand ? npctier::HandPath(a,path,std::size(path)) : npctier::ArmsPath(kind,a,path,std::size(path))))return Load::refused;
    if(loaded.Has(path))return Load::ready;
    if(!asked.Has(path)) {
        // Asked for only once queued: a load never queued is never taken for done by the completion query.
        if(!Profile() || asked.Full() || !Queue(path) || !asked.Add(path)) {
            Log("SUPPORT arms: %ls cannot be loaded here (the preload profile, or %d loads this mission): refused",path,kPathsMost);
            return Load::refused;
        }
        Log("SUPPORT arms: %ls not loaded this mission: its load queued",path);
    }
    const FileLoad result=QueryFileLoad(path);
    if(result==FileLoad::loading)return Load::waiting;
    if(result!=FileLoad::loaded){
        Log("SUPPORT arms: %ls %s: refused",path,result==FileLoad::failed ? "load failed" : "state unreadable");
        return Load::refused;
    }
    loaded.Add(path);
    for(int i=0;i<asked.count;++i)if(!_wcsicmp(asked.path[i],path)){
        --asked.count;
        if(i<asked.count)wcscpy_s(asked.path[i],asked.path[asked.count]);
        break;
    }
    return Load::ready;
}
}  // namespace

bool PresetHandArms(int right,int left,std::uint64_t* arms,std::uint64_t* offhand) noexcept {
    if(!arms || !offhand)return false;
    *arms=0;*offhand=0;
    if(!SupportSoldierArmsReady() || !Profile())return false;
    Records records;
    npctier::Inventory inv;
    if(!ReadPlayer(records,inv,Equipped::none))return false;
    const npctier::Arms r=npctier::PresetHand(inv,right),l=npctier::PresetHand(inv,left);
    if(!r.on || !l.on)return false;
    *arms=npctier::PackArms(r);*offhand=npctier::PackArms(l);
    return true;
}


bool PlayerLoadout(const unsigned char* soldier,int* cls,int* equipped,int slots) noexcept {
    Records records;npctier::Inventory inv;int c=-1;
    if(!ReadPlayer(records,inv,Equipped::live,soldier,&c))return false;
    if(cls)*cls=c;
    for(int i=0;equipped && i<slots;++i)equipped[i]=i<npctier::kWeaponSlots ? inv.equipped[i] : -1;
    return true;
}

void CommanderRequesterArms(const unsigned char* soldier,int kind,support_net::RequesterArms* out) noexcept {
    if(!out)return;
    *out=support_net::RequesterArms{};
    if(kind<0 || kind>=static_cast<int>(support_net::kArmsKinds) || !SupportSoldierArmsReady() || !Profile())return;
    Records records;npctier::Inventory inv;
    if(!ReadPlayer(records,inv,Equipped::live,soldier)){NoLivePlayer("a commander's NPC");return;}
    out->kind[kind]=npctier::PackArms(npctier::PickBase(static_cast<SupportWeapon>(kind),inv));
    Log("COMMANDER arms: kind %d carries the player's weapon %u",kind,static_cast<unsigned>(out->kind[kind]&0xFFFFu));
}

void LocalRequesterArms(support_net::RequesterArms* out) noexcept {
    if(!out)return;
    *out=support_net::RequesterArms{};
    // Without the preload (its bytes not as read, logged by PreloadNpcArms) no weapon could be loaded for a soldier:
    // none is given, as without the weapon hooks (a mission crew would otherwise ask for it every frame, refused).
    if(!SupportSoldierArmsReady() || !Profile())return;
    Records records;
    npctier::Inventory inv;
    if(!ReadPlayer(records,inv,Equipped::live,PlayerHuman())){NoLivePlayer("the requester's weapons");return;}
    for(int k=0;k<static_cast<int>(support_net::kArmsKinds);++k) {
        const auto kind=static_cast<SupportWeapon>(k);
        if(!npctier::KindArmed(kind))continue;
        const npctier::Hands hands=npctier::PickHands(kind,inv);
        out->kind[k]=npctier::PackArms(hands.main);
        out->offhand[k]=npctier::PackArms(hands.off);
    }
    if(Cfg().debug) {
        for(int k=0;k<static_cast<int>(support_net::kArmsKinds);++k)
            if(out->kind[k] && (lastLogged.kind[k]!=out->kind[k] || lastLogged.offhand[k]!=out->offhand[k]))
            Log("SUPPORT arms: kind %d gets weapon %u stars %08llX, second hand %u stars %08llX",k,static_cast<unsigned>(out->kind[k]&0xFFFFu),
                static_cast<unsigned long long>((out->kind[k]>>16)&0xFFFFFFFFull),
                out->offhand[k] ? static_cast<unsigned>(out->offhand[k]&0xFFFFu) : 0xFFFFu,
                static_cast<unsigned long long>((out->offhand[k]>>16)&0xFFFFFFFFull));
        lastLogged=*out;
    }
}

void PreloadNpcArms() noexcept {
    Reset();
    if(!Profile() || !SupportSoldierArmsReady()) {
        if(!Profile())Log("SUPPORT arms: the resource preload (EDF+%X) or the resource manager's layout (its worker EDF+7A1DE0) is not as read: soldiers keep their stock weapons",kPreload);
        return;
    }
    // The default crew weapon can be needed as soon as the mission starts. Preparing one of every class and hand
    // blocks the loading screen even when no support is called. The other loadouts already wait in NpcArmsLoaded.
    Records records;
    npctier::Inventory inv;
    // Before any soldier is built: the save's loadout. A test range loadout or a plugin class is the live soldier's,
    // read by the requests; its weapons then load through NpcArmsLoaded.
    if(!ReadPlayer(records,inv,Equipped::saved))return;
    constexpr auto kind=SupportWeapon::rifle;
    const auto arms=npctier::PickArms(kind,inv);
    wchar_t path[96];
    if(arms.on && npctier::ArmsPath(kind,arms,path,std::size(path)) && Queue(path)) {
        asked.Add(path);   // verify the mission preload succeeded when a plan first uses the rifle
        Log("SUPPORT arms: default rifle %ls queued with the mission's preload",path);
    }
}

support_net::PlanResult NpcArmsLoaded(const support_net::Plan& plan) noexcept {
    using support_net::PlanResult;
    Follow();
    bool waiting=false;
    for(std::uint32_t i=0;i<plan.count && i<support_net::kMaxUnits;++i) {
        const auto& unit=plan.units[i];
        if(!unit.arms && !unit.offhand)continue;
        if(!unit.arms || !IsSupportSoldierResource(unit.resourceId))return PlanResult::refused;
        const auto kind=SupportSoldierWeapon(unit.resourceId);
        for(int hand=0;hand<2;++hand) {
            const std::uint64_t word=hand ? unit.offhand : unit.arms;
            if(!word)continue;
            const Load l=Ask(word,kind,hand!=0);
            if(l==Load::refused)return PlanResult::refused;
            waiting=waiting || l==Load::waiting;
        }
    }
    return waiting ? PlanResult::pending : PlanResult::ready;
}
}  // namespace crew
