// 贴图共享池（texture_pool_logic.h、docs/re/map-redesign-re-rabtex.md §3.1 / §6）：模型材质在本档案 TEXTURE 表里找不到
// _POOL_<KK>_ 开头的贴图时，到第 KK 组池档案 MAP/_SHARED_<KK>.RAB 的 TEXTURE 表里找。
// 组跟着场景走：打开地图 RAB 前（OpenMapRab，0x1907AC 的替身）按索引打开这张地图要的、还没开的组，不放任何组（一个
// 任务会打开多个地图 RAB，前一个要的组留着）；场景组释放时（TexturePoolSceneOver，mission.cpp 的 FreeResourceGroup(2)
// 钩子：任务结束、换任务、回标题）全部放掉。两段都在插件自己的 SRW 锁里（OpenMapRab 含原 0x192870，PoolFind 只在它
// 里面碰池表），所以池表只在没有绑定进行时换。
// PoolFind 在游戏的全局锁 0x21358F8 里跑（0x110F110 自己加的），自己不取锁，只读组表指针；放组前先在同一把全局锁里
// 撤下组表指针，再在锁外调 0x192D50 拆档案（拆的时候会析构贴图资源、改档案缓存，不能占着全局锁）。
#include "texture_pool.h"
#include "hd_stream.h"
#include "texture_pool_logic.h"
#include "core.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "memory.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <iterator>
#include <string>
#include <vector>

namespace crew {
namespace {
using namespace texpool;

using MapFindFn=void**(*)(void* table,void** out,const GameWStr* key);
using OpenRabFn=bool(*)(void* holder,const wchar_t* path);
using ReleaseRabFn=void(*)(void* handle);
using DirTableFn=void*(*)(void* dir,const GameWStr* name);
using SetContainsFn=bool(*)(void* table,const GameWStr* key);
using SetGetFn=void*(*)(void* table,const GameWStr* key);

struct Group {
    alignas(8) unsigned char holder[kHolderSize];  // 0x192870 的 holder；放掉后 mgr 被 0x192D50 清零，可以再用
    std::atomic<void*> table;                      // 组 TEXTURE 表；OpenMapRab 发布（release），PoolFind 读（acquire）
};
Group groups[kMaxGroups]{};
Index poolIndex;                       // 安装时读一次，之后只读
SRWLOCK groupLock=SRWLOCK_INIT;        // OpenMapRab 整段（游戏的加载线程上，不在全局锁里）
std::uint64_t openGroups=0;            // 已打开的组（只在 groupLock 里读写）

void* GroupTable(int k) noexcept { return groups[k].table.load(std::memory_order_acquire); }

// 0x110F640 / 0x110F70F 的替身（两处同一个）：rcx = 本档案 TEXTURE 表，rdx = 输出迭代器，r8 = 大写 key。
void** PoolFind(void* table,void** out,const GameWStr* key) noexcept {
    return PoolFindWith(reinterpret_cast<MapFindFn>(image+kMapFind),table,out,key,&GroupTable,Cfg().texturePool);
}

void GroupPath(int k,wchar_t (&path)[40]) noexcept { swprintf_s(path,kGroupPathFormat,k); }

// 已打开的 holder 的 TEXTURE 表（档案节点 +kNodeDir 的目录里取）；没有 nullptr。调用方包 SEH。
void* TextureTableOf(unsigned char* holder,std::size_t& count) {
    unsigned char* node=At<unsigned char*>(holder,0);
    if(!node)return nullptr;
    GameWStr name{};
    std::memcpy(name.u.buf,L"TEXTURE",sizeof(L"TEXTURE"));
    name.size=7;name.cap=7;
    void* table=reinterpret_cast<DirTableFn>(image+kDirTable)(node+kNodeDir,&name);
    if(table)count=At<std::size_t>(table,kTableSize);
    return table;
}

// 打开第 k 组，取它的 TEXTURE 表。只读写插件自己的 holder 与游戏的档案缓存，坏指针在这里变成 nullptr。
void* OpenGroup(int k,std::size_t& count) noexcept {
    wchar_t path[40];
    GroupPath(k,path);
    unsigned char* holder=groups[k].holder;
    __try {
        if(!reinterpret_cast<OpenRabFn>(image+kOpenRab)(holder,path))return nullptr;
        return TextureTableOf(holder,count);
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}

// 放掉第 k 组：先在游戏全局锁里撤下表指针（与 PoolFind 互斥），再在锁外拆档案。打开失败的 holder 也可能已拿到
// 缓存节点（0x110B460 失败路径），0x192D50 按 mgr 判断，照样放。
void ReleaseGroup(int k) noexcept {
    auto* lock=reinterpret_cast<CRITICAL_SECTION*>(image+kGlobalLock);
    EnterCriticalSection(lock);
    groups[k].table.store(nullptr,std::memory_order_release);
    LeaveCriticalSection(lock);
    unsigned char* holder=groups[k].holder;
    __try {
        reinterpret_cast<ReleaseRabFn>(image+kReleaseRab)(holder);
        holder[kHolderOk]=0;
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("TEXPOOL group %02X: release faulted",k);}
}

// 按计划开 / 放组（在 groupLock 里）。打开失败也记为占着 holder（0x110B460 失败路径也可能已拿到缓存节点）：场景结束
// 时照样放。
void ApplyPlan(const GroupPlan& plan,const wchar_t* what) noexcept {
    std::uint64_t opened=0,failed=0;
    std::size_t textures=0;
    for(int k=0;k<static_cast<int>(kMaxGroups);++k) {
        const std::uint64_t bit=std::uint64_t{1}<<k;
        if(!(plan.open&bit) || (openGroups&bit))continue;
        std::size_t count=0;
        void* table=OpenGroup(k,count);
        openGroups|=bit;
        if(!table){failed|=bit;continue;}
        groups[k].table.store(table,std::memory_order_release);
        opened|=bit;
        textures+=count;
    }
    std::uint64_t released=0;
    for(int k=0;k<static_cast<int>(kMaxGroups);++k) {
        const std::uint64_t bit=std::uint64_t{1}<<k;
        if(!(plan.release&bit) || !(openGroups&bit))continue;
        ReleaseGroup(k);
        openGroups&=~bit;
        released|=bit;
    }
    if(opened|released|failed)
        Log("TEXPOOL %ls: groups %#llx open (opened %#llx with %zu textures, released %#llx)",what,
            static_cast<unsigned long long>(openGroups),static_cast<unsigned long long>(opened),textures,
            static_cast<unsigned long long>(released));
    if(failed)
        Log("TEXPOOL %ls: groups %#llx could not be read (install broken); their _POOL_ textures stay empty",what,
            static_cast<unsigned long long>(failed));
}

// 0x1907AC（0x190770 里打开地图 RAB）的替身：补开这张地图要的组（本场景已开的留着），再照原样打开地图（同一把锁里：
// 绑定期间组不变）。开关运行中关掉时不再开新组；已开的等场景结束放。
bool OpenMapRab(void* holder,const wchar_t* path) noexcept {
    AcquireSRWLockExclusive(&groupLock);
    if(Cfg().texturePool) {
        wchar_t what[300];
        _snwprintf_s(what,_TRUNCATE,L"map %ls",path ? path : L"?");   // 截断而不是 swprintf_s 的无效参数处理（过长路径）
        ApplyPlan(PlanMapOpen(openGroups,GroupsFor(poolIndex,path)),what);
    }
    const bool ok=reinterpret_cast<OpenRabFn>(image+kOpenRab)(holder,path);
    ReleaseSRWLockExclusive(&groupLock);
    return ok;
}

// ---- 天气 RAB（texture_pool_logic.h 里 kSetContains 一段）----
// 天气对象的 holder（this+0x40）→ 它的 TEXTURE 表和别名。游戏同时可能有几个天气对象（0x191E60 两个调用者），按 holder
// 各占一格。写只在 groupLock 里（天气打开替身、场景结束）；读（四个查表替身）无锁：先读表再读别名，写时先发布别名再发布
// 表、清除时先清表再清别名。
struct WeatherSlot {
    std::atomic<void*> holder{nullptr};
    std::atomic<void*> table{nullptr};
    std::atomic<const std::vector<Alias>*> aliases{nullptr};
};
constexpr std::size_t kWeatherSlots=8;
WeatherSlot weatherSlots[kWeatherSlots];

void ClearWeatherSlot(WeatherSlot& w) noexcept {
    w.table.store(nullptr,std::memory_order_release);
    w.aliases.store(nullptr,std::memory_order_release);
    w.holder.store(nullptr,std::memory_order_release);
}

// 目录表 table 是某个在册天气档案的 TEXTURE 表时，返回它的别名；否则 nullptr。
const std::vector<Alias>* WeatherAliasesOf(void* table) noexcept {
    if(!table)return nullptr;
    for(WeatherSlot& w:weatherSlots)
        if(w.table.load(std::memory_order_acquire)==table)
            return w.aliases.load(std::memory_order_acquire);
    return nullptr;
}

// 原函数没找到：按别名换成池 key，在池组表里找，返回池里的节点（没有 nullptr）。在游戏全局锁里读组表（与 ReleaseGroup
// 撤表互斥；全局锁可重入，调用方已持有时照样进）。
void* WeatherPoolNode(void* table,const GameWStr* key) noexcept {
    const std::vector<Alias>* aliases=WeatherAliasesOf(table);
    if(!aliases || !key)return nullptr;
    auto* lock=reinterpret_cast<CRITICAL_SECTION*>(image+kGlobalLock);
    EnterCriticalSection(lock);
    void* node=AliasLookup(*aliases,*key,[](const std::string& poolKey)->void* {
        wchar_t chars[64];
        if(poolKey.size()>=std::size(chars))return nullptr;
        for(std::size_t i=0;i<poolKey.size();++i)chars[i]=static_cast<unsigned char>(poolKey[i]);
        chars[poolKey.size()]=0;
        GameWStr k{};
        k.size=poolKey.size();
        if(poolKey.size()<8){k.cap=7;std::memcpy(k.u.buf,chars,(poolKey.size()+1)*sizeof(wchar_t));}
        else{k.cap=poolKey.size();k.u.ptr=chars;}
        const int g=PoolGroup(k);
        void* pool=g<0 ? nullptr : GroupTable(g);
        if(!pool)return nullptr;
        void* hit=nullptr;
        reinterpret_cast<MapFindFn>(image+kMapFind)(pool,&hit,&k);
        return hit!=*static_cast<void**>(pool) ? hit : nullptr;
    });
    LeaveCriticalSection(lock);
    return node;
}

// 0x18DD30 里天气贴图查表的两对替身（判有没有 / 取节点值）。原函数找到了就原样返回。
bool WeatherContains(void* table,const GameWStr* key) noexcept {
    if(reinterpret_cast<SetContainsFn>(image+kSetContains)(table,key))return true;
    return Cfg().texturePool && WeatherPoolNode(table,key)!=nullptr;
}
void* WeatherGet(void* table,const GameWStr* key) noexcept {
    void* v=reinterpret_cast<SetGetFn>(image+kSetGet)(table,key);
    if(v || !Cfg().texturePool)return v;
    void* node=WeatherPoolNode(table,key);
    return node ? At<void*>(node,kNodeValue) : nullptr;
}

// A stale weather index can point at a complete, original weather archive.
// Check only the fixed-size local directory prefix before the normal open.
// A missing key, truncated file, model, different mount or unpaired LOD
// keeps the old groups-first order.
bool WeatherHasOwnFiles(const wchar_t* path,const IndexEntry& entry) noexcept {
    if(!path || entry.aliases.empty() || entry.name.size()>128 ||
       (_wcsnicmp(path,L"app:/map/",9) && _wcsnicmp(path,L"app:\\map\\",9)) ||
       std::wcslen(path)!=9+entry.name.size())return false;
    wchar_t file[MAX_PATH]{};
    const auto n=GetModuleFileNameW(nullptr,file,MAX_PATH);
    auto* slash=n && n<MAX_PATH ? std::wcsrchr(file,L'\\') : nullptr;
    constexpr wchar_t prefix[]=L"\\Mods\\MAP\\";
    if(!slash || std::size_t(slash-file)+std::size(prefix)+entry.name.size()>std::size(file))return false;
    std::memcpy(slash,prefix,sizeof prefix);
    auto* dest=slash+std::size(prefix)-1;
    for(const char c:entry.name) {
        if(!((c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_' || c=='-' || c=='.'))return false;
        *dest++=static_cast<wchar_t>(c);
    }
    *dest=0;
    const auto handle=CreateFileW(file,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                  nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(handle==INVALID_HANDLE_VALUE)return false;
    unsigned char bytes[kWeatherPrefix];
    DWORD got=0;
    LARGE_INTEGER length{};
    const bool read=GetFileSizeEx(handle,&length) && length.QuadPart>0 &&
                    ReadFile(handle,bytes,static_cast<DWORD>(sizeof bytes),&got,nullptr);
    CloseHandle(handle);
    return read && OwnWeatherKeys(entry,bytes,got,static_cast<std::uint64_t>(length.QuadPart));
}

// The loader can mount a different file or return a cached handle. Confirm
// every key against its actual table before omitting any alias groups.
bool WeatherLoadedLocally(void* table,const IndexEntry& entry) noexcept {
    if(!table)return false;
    auto* const lock=reinterpret_cast<CRITICAL_SECTION*>(image+kGlobalLock);
    EnterCriticalSection(lock);
    bool complete=true;
    __try {
        for(std::size_t a=0;a<entry.aliases.size();++a) {
            const auto& alias=entry.aliases[a];
            wchar_t chars[kWeatherName]{};
            if(alias.key.empty() || alias.key.size()>=std::size(chars)){complete=false;break;}
            for(std::size_t i=0;i<alias.key.size();++i)chars[i]=static_cast<unsigned char>(alias.key[i]);
            GameWStr key{};
            key.size=alias.key.size();key.cap=std::size(chars)-1;key.u.ptr=chars;
            void* hit=nullptr;
            reinterpret_cast<MapFindFn>(image+kMapFind)(table,&hit,&key);
            if(!hit || hit==*static_cast<void**>(table) || !At<void*>(hit,kNodeValue)) {complete=false;break;}
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){complete=false;}
    LeaveCriticalSection(lock);
    return complete;
}

// 0x191EA1（天气档案打开）的替身。同一个 holder 上次的记录先清掉（0x191E91 已放掉旧档案）。
bool OpenWeatherRab(void* holder,const wchar_t* path) noexcept {
    AcquireSRWLockExclusive(&groupLock);
    for(WeatherSlot& w:weatherSlots)
        if(w.holder.load(std::memory_order_relaxed)==holder)ClearWeatherSlot(w);
    const auto* entry=Cfg().texturePool ? FindEntry(poolIndex,path) : nullptr;
    const auto plan=PlanMapOpen(openGroups,entry ? entry->groups : 0);
    const bool checkLocal=plan.open && entry && WeatherHasOwnFiles(path,*entry);
    wchar_t what[300];
    _snwprintf_s(what,_TRUNCATE,L"weather %ls",path ? path : L"?");
    if(!checkLocal)ApplyPlan(plan,what);
    const bool ok=reinterpret_cast<OpenRabFn>(image+kOpenRab)(holder,path);
    std::size_t count=0;
    void* table=nullptr;
    if(ok && entry && !entry->aliases.empty()) {
        __try {
            table=TextureTableOf(static_cast<unsigned char*>(holder),count);
        } __except(EXCEPTION_EXECUTE_HANDLER){table=nullptr;}
    }
    if(checkLocal) {
        if(!WeatherLoadedLocally(table,*entry))ApplyPlan(plan,what);
        else Log("TEXPOOL %ls: %zu native keys present, unused groups %#llx skipped",what,count,
                 static_cast<unsigned long long>(plan.open));
    }
    if(ok && entry && !entry->aliases.empty()) {
        WeatherSlot* mine=nullptr;
        for(WeatherSlot& w:weatherSlots)
            if(!w.holder.load(std::memory_order_relaxed)){mine=&w;break;}
        if(mine && table) {
            mine->holder.store(holder,std::memory_order_relaxed);
            mine->aliases.store(&entry->aliases,std::memory_order_release);
            mine->table.store(table,std::memory_order_release);
        } else
            Log("TEXPOOL weather %ls: pooled textures cannot be found (%s)",path ? path : L"?",
                mine ? "no TEXTURE table" : "no free slot");
    }
    ReleaseSRWLockExclusive(&groupLock);
    return ok;
}

bool installed=false;   // InstallTexturePool 成功后为真（之后只读）

// 游戏 exe 目录 + rel（失败返回空）。
std::wstring GamePath(const wchar_t* rel) {
    wchar_t path[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,path,static_cast<DWORD>(std::size(path)));
    wchar_t* slash=n && n<std::size(path) ? wcsrchr(path,L'\\') : nullptr;
    if(!slash)return {};
    *slash=0;
    return std::wstring(path)+rel;
}

bool FileExists(const std::wstring& path) noexcept {
    const DWORD a=path.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(path.c_str());
    return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY);
}

// 读索引并核对它点到的组档案都在。失败的原因写进 why。
bool LoadIndex(const char*& why) {
    const std::wstring path=GamePath(kIndexFile);
    std::FILE* f=nullptr;
    if(path.empty() || _wfopen_s(&f,path.c_str(),L"rb") || !f){why="Mods\\MAP\\_SHARED.IDX missing";return false;}
    std::string text;
    char buf[4096];
    for(std::size_t n;(n=std::fread(buf,1,sizeof(buf),f))>0;)text.append(buf,n);
    std::fclose(f);
    if(!ParseIndex(text,poolIndex)){why="Mods\\MAP\\_SHARED.IDX is not an index";return false;}
    std::uint64_t all=0;
    for(const IndexEntry& e:poolIndex)all|=e.groups;
    for(int k=0;k<static_cast<int>(kMaxGroups);++k) {
        if(!(all&(std::uint64_t{1}<<k)))continue;
        wchar_t rel[48];
        swprintf_s(rel,kGroupFileFormat,k);
        if(!FileExists(GamePath(rel))){why="a pool group Mods\\MAP\\_SHARED_<KK>.RAB the index names is missing";return false;}
    }
    return true;
}

bool CheckCode() noexcept {
    for(const CallSite* s:{&kFoundSite,&kTakeSite,&kOpenSite,&kWeatherOpenSite,&kContainsSiteA,&kGetSiteA,&kContainsSiteB,
                           &kGetSiteB})
        if(!Matches(s->context,s->stock,s->size)){Log("TEXPOOL REFUSED: unexpected code at %#x",s->context);return false;}
    for(const Fingerprint& f:kFingerprints)
        if(!Matches(f.rva,f.bytes,f.size)){Log("TEXPOOL REFUSED: unexpected code at %#x",f.rva);return false;}
    return true;
}

// 改回原来的 E8 rel32（RedirectCall 写的是指向近处 thunk 的 rel32），再释放那页 thunk（havok_mt.cpp 同法）。
void Restore(const CallSite& s,std::uint32_t target) noexcept {
    unsigned char now[5];
    std::memcpy(now,image+s.call,sizeof(now));
    std::int32_t rel=0;
    std::memcpy(&rel,now+1,sizeof(rel));
    void* thunk=image+s.call+5+rel;
    if(edf::PatchCode(image+s.call,now,s.stock+(s.call-s.context),sizeof(now)) && thunk!=image+target)
        VirtualFree(thunk,0,MEM_RELEASE);
}

// CheckCode 读到不可读的页时按 SEH 拒绝（与 C++ 异常分开放，C2712）。
bool CheckCodeGuarded() noexcept {
    __try {
        return CheckCode();
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("TEXPOOL REFUSED: code unreadable");return false;}
}

// LoadIndex 分配内存可能抛 bad_alloc：按「读不了」处理。
bool LoadIndexNoThrow(const char*& why) noexcept {
    try {
        return LoadIndex(why);
    } catch(...){why="Mods\\MAP\\_SHARED.IDX could not be read";return false;}
}
}  // namespace

bool InstallTexturePool() noexcept {
    if(!Cfg().texturePool){Log("TEXPOOL off (ini TexturePool=0): no call site changed, _POOL_ textures stay empty");return false;}
    const char* why=nullptr;
    if(!LoadIndexNoThrow(why)){Log("TEXPOOL not installed: %s (install broken); no call site changed",why);return false;}
    if(!MissionSceneEndHooked()) {
        Log("TEXPOOL REFUSED: the scene's end (FreeResourceGroup 0x70E35E) is not hooked, so the pool groups would never be "
            "released; no call site changed, _POOL_ textures stay empty");
        return false;
    }
    if(!CheckCodeGuarded())return false;
    // 两个 find 调用点要么都换要么都不换：只换第一处会让第二处把本表 head 当节点读。先换第二处（单独换它时第一处仍
    // 按本表判断，池节点不会出现），再换第一处，最后换打开点（组在它之前一直没开，PoolFind 只是原样转发）。
    struct Step { const CallSite* site; std::uint32_t target; void* hook; };
    const Step steps[]={{&kTakeSite,kMapFind,reinterpret_cast<void*>(&PoolFind)},
                        {&kFoundSite,kMapFind,reinterpret_cast<void*>(&PoolFind)},
                        {&kOpenSite,kOpenRab,reinterpret_cast<void*>(&OpenMapRab)},
                        // 天气：四处查表替身在没有在册天气表时原样转发（先换），天气打开点最后换。
                        {&kContainsSiteA,kSetContains,reinterpret_cast<void*>(&WeatherContains)},
                        {&kContainsSiteB,kSetContains,reinterpret_cast<void*>(&WeatherContains)},
                        {&kGetSiteA,kSetGet,reinterpret_cast<void*>(&WeatherGet)},
                        {&kGetSiteB,kSetGet,reinterpret_cast<void*>(&WeatherGet)},
                        {&kWeatherOpenSite,kOpenRab,reinterpret_cast<void*>(&OpenWeatherRab)}};
    std::size_t done=0;
    for(const Step& s:steps) {
        bool changed=false;
        const bool ok=RedirectCall(image+s.site->call,image+s.target,s.hook,changed);
        if(changed)++done;
        if(!ok || !changed) {
            for(std::size_t i=done;i-->0;)Restore(*steps[i].site,steps[i].target);
            Log("TEXPOOL REFUSED: call site %#x could not be redirected (all put back); _POOL_ textures stay empty",s.site->call);
            return false;
        }
    }
    installed=true;
    hdstream::InstallSharing();
    Log("TEXPOOL on: material binds %#x / %#x fall back to the pool groups MAP/_SHARED_<KK>.RAB for _POOL_<KK>_ names; "
        "%zu maps in the index, each map's groups open before it (%#x) and stay open until the scene's resource group "
        "is released (mission end / next mission / title); weather archives (open %#x) pool their textures through "
        "aliases answered at %#x / %#x / %#x / %#x",
        kFoundSite.call,kTakeSite.call,poolIndex.size(),kOpenSite.call,kWeatherOpenSite.call,kContainsSiteA.call,
        kGetSiteA.call,kContainsSiteB.call,kGetSiteB.call);
    return true;
}

void TexturePoolSceneOver() noexcept {
    hdstream::SceneOver();
    if(!installed)return;
    AcquireSRWLockExclusive(&groupLock);
    for(WeatherSlot& w:weatherSlots)ClearWeatherSlot(w);
    ApplyPlan(PlanSceneOver(openGroups),L"scene over");
    ReleaseSRWLockExclusive(&groupLock);
}
}  // namespace crew
