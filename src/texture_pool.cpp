// 贴图共享池（texture_pool_logic.h、docs/map-redesign-re-rabtex.md §3.1）：模型材质在本档案 TEXTURE 表里找不到
// _POOL_ 开头的贴图时，到常驻的池档案 MAP/_SHARED.RAB 的 TEXTURE 表里找。
// PoolFind 在游戏的全局锁 0x21358F8 里跑（0x110F110 自己加的），自己不取任何锁，只读池表：池表在 0x110B460 里一次
// 读完，之后档案自己的分发也只在同一把全局锁里写它。池档案由插件在第一次打开地图 RAB 前打开（OpenMapRab），handle
// 永不释放，池贴图因此常驻。
#include "texture_pool.h"
#include "texture_pool_logic.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "memory.h"
#include <atomic>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <iterator>

namespace crew {
namespace {
using namespace texpool;

using MapFindFn=void**(*)(void* table,void** out,const GameWStr* key);
using OpenRabFn=bool(*)(void* holder,const wchar_t* path);
using DirTableFn=void*(*)(void* dir,const GameWStr* name);

std::atomic<void*> poolTable{nullptr};  // 池 TEXTURE 表；EnsurePool 发布（release），PoolFind 读（acquire）
std::atomic<bool> poolTried{false};     // 已尝试打开（成功与否都只试一次：失败说明安装坏了，日志已写）
SRWLOCK poolLock=SRWLOCK_INIT;          // 只在 OpenMapRab 里（游戏的加载线程上，不在全局锁里）串行化打开
alignas(8) unsigned char poolHolder[kHolderSize]{};  // 0x192870 的 holder，永不释放

// 0x110F640 / 0x110F70F 的替身（两处同一个）：rcx = 本档案 TEXTURE 表，rdx = 输出迭代器，r8 = 大写 key。
void** PoolFind(void* table,void** out,const GameWStr* key) noexcept {
    return PoolFindWith(reinterpret_cast<MapFindFn>(image+kMapFind),table,out,key,
                        poolTable.load(std::memory_order_acquire),Cfg().texturePool);
}

// 打开池档案，取它的 TEXTURE 表。只读写插件自己的 holder 与游戏的档案缓存，坏指针在这里变成 nullptr。
void* OpenPool(std::size_t& count) noexcept {
    __try {
        if(!reinterpret_cast<OpenRabFn>(image+kOpenRab)(poolHolder,kPoolPath))return nullptr;
        unsigned char* node=At<unsigned char*>(poolHolder,0);
        if(!node)return nullptr;
        GameWStr name{};
        std::memcpy(name.u.buf,L"TEXTURE",sizeof(L"TEXTURE"));
        name.size=7;name.cap=7;
        void* table=reinterpret_cast<DirTableFn>(image+kDirTable)(node+kNodeDir,&name);
        if(table)count=At<std::size_t>(table,kTableSize);
        return table;
    } __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}

void EnsurePool() noexcept {
    if(poolTried.load(std::memory_order_acquire) || !Cfg().texturePool)return;
    AcquireSRWLockExclusive(&poolLock);
    if(!poolTried.load(std::memory_order_relaxed)) {
        std::size_t count=0;
        void* table=OpenPool(count);
        if(table) {
            poolTable.store(table,std::memory_order_release);
            Log("TEXPOOL pool opened: %ls, %zu textures (table %p, archive %p); held for the whole run",kPoolPath,count,table,
                At<void*>(poolHolder,0));
        } else {
            Log("TEXPOOL pool not opened: %ls could not be read (install broken); _POOL_ textures stay empty",kPoolPath);
        }
        poolTried.store(true,std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&poolLock);
}

// 0x1907AC（0x190770 里打开地图 RAB）的替身：先确保池已打开，再照原样打开地图。
bool OpenMapRab(void* holder,const wchar_t* path) noexcept {
    EnsurePool();
    return reinterpret_cast<OpenRabFn>(image+kOpenRab)(holder,path);
}

bool PoolFileExists() noexcept {
    wchar_t path[MAX_PATH];
    const DWORD n=GetModuleFileNameW(nullptr,path,static_cast<DWORD>(std::size(path)));
    wchar_t* slash=n && n<std::size(path) ? wcsrchr(path,L'\\') : nullptr;
    if(!slash)return false;
    *slash=0;
    if(wcscat_s(path,kPoolFile))return false;
    const DWORD a=GetFileAttributesW(path);
    return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY);
}

bool CheckCode() noexcept {
    for(const CallSite* s:{&kFoundSite,&kTakeSite,&kOpenSite})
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
}  // namespace

bool InstallTexturePool() noexcept {
    if(!Cfg().texturePool){Log("TEXPOOL off (ini TexturePool=0): no call site changed, _POOL_ textures stay empty");return false;}
    if(!PoolFileExists()){Log("TEXPOOL not installed: Mods\\MAP\\_SHARED.RAB missing (install broken); no call site changed");return false;}
    __try {
        if(!CheckCode())return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("TEXPOOL REFUSED: code unreadable");return false;}
    // 两个 find 调用点要么都换要么都不换：只换第一处会让第二处把本表 head 当节点读。先换第二处（单独换它时第一处仍
    // 按本表判断，池节点不会出现），再换第一处，最后换打开点（池表在它之前一直为空，PoolFind 只是原样转发）。
    struct Step { const CallSite* site; std::uint32_t target; void* hook; };
    const Step steps[]={{&kTakeSite,kMapFind,reinterpret_cast<void*>(&PoolFind)},
                        {&kFoundSite,kMapFind,reinterpret_cast<void*>(&PoolFind)},
                        {&kOpenSite,kOpenRab,reinterpret_cast<void*>(&OpenMapRab)}};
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
    Log("TEXPOOL on: material binds %#x / %#x fall back to %ls for _POOL_ names; the pool opens before the first map (%#x)",
        kFoundSite.call,kTakeSite.call,kPoolPath,kOpenSite.call);
    return true;
}
}  // namespace crew
