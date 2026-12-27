// 贴图共享池（docs/plans/plan-2026-11-29-map-redesign.md、docs/re/map-redesign-re-rabtex.md §1–§3.1）的站点、期望字节与查找决策，
// 纯数据，不碰游戏：texture_pool.cpp 安装，tests/texture_pool_test.cpp、tests/texture_pool_audit.py 校验。
//
// 原版：模型每个材质绑定贴图在 0x110F110 里，在全局锁 0x21358F8 内两次调用通用 map find 0x195D30（0x110F640 判断是否
// 找到、0x110F70F 取节点），表是本档案自己的 TEXTURE 表；找不到 = 空贴图。0x195D30 有 40 个调用者，不钩入口，只改这
// 两处调用：两处都换成同一个 PoolFind，本表找不到且 key 是 L"_POOL_<KK>_..." 时再在第 KK 组池档案
// MAP/_SHARED_<KK>.RAB 的 TEXTURE 表里找，找到就把池节点写进输出迭代器。只改一处会让第二处把本表 head 当节点读
// （必崩），所以两处一起装、一起撤。
// 分组（pylib/maptexpool.py）：打开一个池档案会给每个成员建贴图并排上 HD 读取（引擎无条件串流），一个大池常开等于
// 每张地图都把全部池贴图的 HD 留在显存里。安装器按「哪些地图用到」分组，写索引 MAP/_SHARED.IDX（地图 → 组）。
// 插件在打开地图 RAB 前（0x190770 里 0x1907AC 调 0x192870）用同一个 0x192870 打开这张地图要的、还没开的组：
// handle[0] = 档案缓存节点（0x110A89C），目录表对象 = 节点 +0x48（0x1109BDA），TEXTURE 表 = 0x110A940(目录表, L"TEXTURE")。
// 一个场景（任务）里会打开多个地图 RAB（大地图的各个地图件、子区域），所以打开时只加不减：持有的是「本场景打开过的
// 全部地图 RAB 所需组的并集」（PlanMapOpen）。场景组释放时（脚本 FreeResourceGroup(2)：任务结束、进下一个任务的
// 加载前、Before() 演出前后、回标题的 InitializeAll，mission.cpp ReleaseGroupHook；重开 RETRY 不释放）用 0x192D50
// 全部放掉（PlanSceneOver），下一个任务再按它的地图重新开。放掉安全的证据见 docs/re/map-redesign-re-rabtex.md §6：
// 材质只共享 GPU holder，绑定在 0x110B460 打开地图时同步做完，HD 请求对串流记录和 GPU holder 持有强引用（汇编已核）。
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace crew::texpool {
constexpr std::uint32_t kMapFind=0x195D30;      // 通用 std::map<wstring,...> find(rcx=表, rdx=&迭代器, r8=&key) → rax=rdx
constexpr std::uint32_t kBindMaterial=0x110F110; // 每个材质绑定贴图（两个调用点所在函数）
constexpr std::uint32_t kGlobalLock=0x21358F8;  // 两个调用点都在这把锁里（0x110F62F 加锁）
constexpr std::uint32_t kOpenRab=0x192870;      // bool (holder{handle[2], bool ok}*, const wchar_t* 路径)：判存在后 0x110B460
constexpr std::uint32_t kOpenArchive=0x110B460; // handle 打开（0x192955 调用）
constexpr std::uint32_t kDirTable=0x110A940;    // void* (目录表对象, const wstring* 目录名)：返回该目录资源表（没有就建空表）
constexpr std::size_t kNodeDir=0x48;            // 档案缓存节点 → 目录表对象
constexpr std::size_t kTableSize=0x08;          // 资源表（MSVC std::map）{head*, size}
constexpr std::size_t kHolderSize=0x18;         // 0x192870 的 holder：handle{node*, mgr*} + bool
constexpr std::size_t kHolderOk=0x10;           // holder 里 0x192870 写的「打开成功」
constexpr std::uint32_t kReleaseRab=0x192D50;   // void (handle*)：mgr(handle[1]) 非空时减缓存节点引用，到 0 拆档案；最后 mgr=0
constexpr std::uint32_t kLockGuard=0x50BC0;     // guard(rcx) 构造：[rcx]=rdx，EnterCriticalSection(rdx)（0x21358F8 是 CRITICAL_SECTION）
constexpr std::size_t kMaxGroups=64;            // 组号 00..3F，与 pylib/maptexpool.py MAX_GROUPS 一致
constexpr wchar_t kGroupPathFormat[]=L"app:/Map/_SHARED_%02X.RAB";      // ModLoader 解析到 Mods/MAP/_SHARED_<KK>.RAB
constexpr wchar_t kGroupFileFormat[]=L"\\Mods\\MAP\\_SHARED_%02X.RAB";  // 相对游戏 exe 目录，安装检查用
constexpr wchar_t kIndexFile[]=L"\\Mods\\MAP\\_SHARED.IDX";              // 安装器写的索引（地图 → 组）
constexpr char kIndexMagic[]="EDF6 MAP TEXTURE POOL 2";                  // 索引第一行（maptexpool.INDEX_MAGIC）
constexpr char kAliasToken[]="ALIAS";            // 别名行 `ALIAS <档案> <原 key> <池 key>`（天气 RAB 的贴图按名字查，见下）
constexpr wchar_t kPoolPrefix[]=L"_POOL_";       // 池贴图名前缀（表 key 已转大写，安装器写 _POOL_<KK>_<H>.dds）
constexpr std::size_t kPoolPrefixLength=6;

// 天气 RAB（没有 MODEL，贴图是游戏按名字查的）：天气档案是资源管理器 0x18DD30 里 param_1+0xE8 的第二套档案（+0x40，
// 地图是 +0x18），它按名字取贴图的两处（各一对）：先 0x192560(目录表, 名字) 判断有没有，再 0x195780(目录表, 名字) 取节点
// 的 [node+0x48]；目录表是 0x18FDD0(+0x40 档案, 目录名) 取的（= 0x110A940 返回的 lea [目录节点+0x40]，和插件开组时取
// TEXTURE 表同一个对象）。安装器把几张天气 RAB 共有的贴图移进池，档案里不再有，索引里留别名 `ALIAS <档案> <原 key>
// <池 key>`；插件在天气档案打开（0x191EA1 替身）后记下它的 TEXTURE 表和别名，这四处查表（四个 call 换成替身）在原函数
// 找不到、且目录表正是那张天气 TEXTURE 表时，按别名换成池 key 到池组表里找。
constexpr std::uint32_t kSetContains=0x192560;   // bool (目录表, const wstring* 名字)：名字转大写后 0x195D30 找
constexpr std::uint32_t kSetGet=0x195780;        // node value* (目录表, const wstring* 名字)：找不到 0；空名取第一个
constexpr std::size_t kNodeValue=0x48;           // 资源表节点 → 值（0x195780 的返回，0x1957EB / 0x19585D 的 [node+0x48]）

// 改写的两个调用点：E8 rel32 → 0x195D30。context 起的 stock 字节含前后指令，call 在 context+callOffset。
struct CallSite { std::uint32_t context; std::uint32_t call; std::uint8_t size; std::uint8_t stock[51]; };
// 0x110F623 lea rdx,[0x21358F8]; lea rcx,[rsp+0x38]; call 0x50BC0（加锁）; lea r8,[rbp-0x78]; lea rdx,[rsp+0x68]; mov rcx,r14;
// call 0x195D30; mov rcx,[r14]; mov [rsp+0x70],rcx; cmp [rax],rcx; jne 0x110F704
constexpr CallSite kFoundSite={0x110F623,0x110F640,51,
    {0x48,0x8D,0x15,0xCE,0x62,0x02,0x01,0x48,0x8D,0x4C,0x24,0x38,0xE8,0x8C,0x15,0xF4,0xFE,0x4C,0x8D,0x45,0x88,0x48,0x8D,0x54,
     0x24,0x68,0x49,0x8B,0xCE,0xE8,0xEB,0x66,0x08,0xFF,0x49,0x8B,0x0E,0x48,0x89,0x4C,0x24,0x70,0x48,0x39,0x08,0x0F,0x85,0xAE,
     0x00,0x00,0x00}};
// 0x110F6FF mov rbx,r15; jmp +0x62; [0x110F704] lea r8,[rbp-0x78]; lea rdx,[rbp-0x80]; mov rcx,r14; call 0x195D30;
// mov rcx,[rax]; mov rbx,[rcx+0x48]
constexpr CallSite kTakeSite={0x110F6FF,0x110F70F,28,
    {0x49,0x8B,0xDF,0xEB,0x62,0x4C,0x8D,0x45,0x88,0x48,0x8D,0x55,0x80,0x49,0x8B,0xCE,0xE8,0x1C,0x66,0x08,0xFF,0x48,0x8B,0x08,
     0x48,0x8B,0x59,0x48}};
// 0x1907A2 mov rsi,rcx; add rcx,0x18; mov rdx,r8; call 0x192870; test al,al; jne +0x4A（地图 RAB 打开，0x190770 里）
constexpr CallSite kOpenSite={0x1907A2,0x1907AC,19,
    {0x48,0x8B,0xF1,0x48,0x83,0xC1,0x18,0x49,0x8B,0xD0,0xE8,0xBF,0x20,0x00,0x00,0x84,0xC0,0x75,0x4A}};

// 天气档案打开（0x191E60 里，rdi = 天气对象，rsi = 路径）：mov rdx,rsi; lea rcx,[rdi+0x40]; call 0x192870; test al,al; jne
constexpr CallSite kWeatherOpenSite={0x191E9A,0x191EA1,16,
    {0x48,0x8B,0xD6,0x48,0x8D,0x4F,0x40,0xE8,0xCA,0x09,0x00,0x00,0x84,0xC0,0x75,0x16}};
// 0x18DD30 里按名字取贴图（+0x40 档案）的两对：lea rdx,[名字]; mov rcx,rax(表); call 0x192560; test al,al; je
// 与 lea rdx,[名字]; mov rcx,rbx(表); call 0x195780; mov r15,rax / mov [rsp+0x30],rax
constexpr CallSite kContainsSiteA={0x18EE06,0x18EE0D,20,
    {0x48,0x8D,0x55,0xA8,0x48,0x8B,0xC8,0xE8,0x4E,0x37,0x00,0x00,0x84,0xC0,0x0F,0x84,0x85,0x00,0x00,0x00}};
constexpr CallSite kGetSiteA={0x18EE1A,0x18EE21,15,
    {0x48,0x8D,0x55,0xA8,0x48,0x8B,0xCB,0xE8,0x5A,0x69,0x00,0x00,0x4C,0x8B,0xF8}};
constexpr CallSite kContainsSiteB={0x18EFD2,0x18EFD9,16,
    {0x48,0x8D,0x55,0xC8,0x48,0x8B,0xC8,0xE8,0x82,0x35,0x00,0x00,0x84,0xC0,0x74,0x46}};
constexpr CallSite kGetSiteB={0x18EFE2,0x18EFE9,17,
    {0x48,0x8D,0x55,0xC8,0x48,0x8B,0xCB,0xE8,0x92,0x67,0x00,0x00,0x48,0x89,0x44,0x24,0x30}};

// 只核对、不写的指纹。
struct Fingerprint { std::uint32_t rva; std::uint8_t size; std::uint8_t bytes[76]; };
constexpr Fingerprint kFingerprints[]={
    // 0x195D30 开头：r15=[rcx]（head），rbx=r8（key），r14=rdx（输出），[[head]+8]+0x19 isnil
    {kMapFind,35,{0x48,0x89,0x5C,0x24,0x18,0x57,0x41,0x56,0x41,0x57,0x48,0x83,0xEC,0x20,0x4C,0x8B,0x39,0x49,0x8B,0xD8,0x4C,0x8B,
                  0xF2,0x49,0x8B,0xFF,0x4D,0x8B,0x57,0x08,0x41,0x80,0x7A,0x19,0x00}},
    // 0x192560 开头：push rbx; sub rsp,0x50; 安全 cookie; rbx=rcx（目录表）
    {kSetContains,16,{0x40,0x53,0x48,0x83,0xEC,0x50,0x48,0x8B,0x05,0xEB,0xCA,0xE5,0x01,0x48,0x33,0xC4}},
    // 0x195780 开头：mov [rsp+0x18],rbx; push rdi; sub rsp,0x60; 安全 cookie
    {kSetGet,17,{0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83,0xEC,0x60,0x48,0x8B,0x05,0xC7,0x98,0xE5,0x01}},
    // 0x192870 判存在后：lea r9,[0x2139A90]; lea r8,[0x2136FF0]; lea rdx,[rsp+0x20]; mov rcx,rbx; call 0x110B460;
    // mov [rbx+0x10],al; movzx ebx,byte [rbx+0x10]
    {0x19293F,34,{0x4C,0x8D,0x0D,0x4A,0x71,0xFA,0x01,0x4C,0x8D,0x05,0xA3,0x46,0xFA,0x01,0x48,0x8D,0x54,0x24,0x20,0x48,0x8B,0xCB,
                  0xE8,0x06,0x8B,0xF7,0x00,0x88,0x43,0x10,0x0F,0xB6,0x5B,0x10}},
    // 0x110A940 结尾返回 lea rax,[rbx+0x40]（目录节点里的表）
    {0x110AD26,13,{0x48,0x8D,0x4D,0xA7,0xE8,0xB1,0x5E,0xF4,0xFE,0x48,0x8D,0x43,0x40}},
    // 0x1109BD5 读取器 +0xA0 = [节点]+0x48：call; mov r15,[rax]; add r15,0x48
    {0x1109BD5,12,{0xE8,0x26,0x04,0x00,0x00,0x4C,0x8B,0x38,0x49,0x83,0xC7,0x48}},
    // 0x110A89C handle = {节点, mgr}：mov [r14+8],r15; mov [r14],rdi
    {0x110A89C,7,{0x4D,0x89,0x7E,0x08,0x49,0x89,0x3E}},
    // 0x192D50 开头：rdx=[rcx+8]（mgr），为空直接返回；锁 mgr+0x28；dec [[rcx]+0x80]（缓存节点引用）
    {kReleaseRab,45,{0x41,0x56,0x48,0x83,0xEC,0x20,0x48,0x8B,0x51,0x08,0x4C,0x8B,0xF1,0x48,0x85,0xD2,0x0F,0x84,0xE8,0x00,0x00,0x00,
                     0x48,0x83,0xC2,0x28,0x48,0x8D,0x4C,0x24,0x30,0xE8,0x4C,0xDE,0xEB,0xFF,0x49,0x8B,0x06,0xFF,0x88,0x80,0x00,
                     0x00,0x00}},
    // 0x192E3C（0x192D50 结尾）：mov qword [r14+8],0 —— 放掉后 mgr 清零，同一个 holder 再交给 0x192870 时 0x110A410
    // 不会再放一次旧节点
    {0x192E3C,13,{0x48,0x8D,0x4C,0x24,0x30,0x49,0xC7,0x46,0x08,0x00,0x00,0x00,0x00}},
    // 0x50BC0 锁 guard：mov [rcx],rdx; mov rcx,rdx; call [IAT 0x1755870 EnterCriticalSection]
    {kLockGuard,21,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x89,0x11,0x48,0x8B,0xCA,0xFF,0x15,0x9B,0x4C,0x70,0x01}},
    // 0x110A940 开头：rdi=rdx（名字），r15=rcx（目录表），锁 rcx+0x10，然后按名字找
    {kDirTable,76,{0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0xC9,0x48,0x81,0xEC,0xE0,0x00,
                   0x00,0x00,0x0F,0x29,0xB4,0x24,0xD0,0x00,0x00,0x00,0x48,0x8B,0x05,0xF1,0x46,0xEE,0x00,0x48,0x33,0xC4,0x48,0x89,
                   0x45,0x1F,0x48,0x8B,0xFA,0x4C,0x8B,0xF9,0x48,0x8D,0x51,0x10,0x48,0x8D,0x4D,0xA7,0xE8,0x3F,0x62,0xF4,0xFE,0x90,
                   0x4C,0x8B,0xC7,0x48,0x8D,0x55,0x87,0x49,0x8B,0xCF}},
};
constexpr std::size_t kFingerprintCount=sizeof(kFingerprints)/sizeof(kFingerprints[0]);

// 调用点原有 E8 rel32 指向的地址（RVA）。
constexpr std::uint32_t CallTarget(const CallSite& s) noexcept {
    const std::uint8_t* call=s.stock+(s.call-s.context);
    std::uint32_t rel=0;
    for(int i=0;i<4;++i)rel|=std::uint32_t{call[1+i]}<<(8*i);
    return static_cast<std::uint32_t>(s.call+5+static_cast<std::int32_t>(rel));
}

// 游戏的 std::wstring（MSVC）：容量 < 8 时字符在内联缓冲，否则 +0 是指针。
struct GameWStr {
    union { wchar_t buf[8]; const wchar_t* ptr; } u;
    std::size_t size;
    std::size_t cap;
};
static_assert(sizeof(GameWStr)==0x20,"MSVC std::wstring layout");
inline const wchar_t* Chars(const GameWStr& s) noexcept { return s.cap>=8 ? s.u.ptr : s.u.buf; }
// key 以 _POOL_ 开头（表 key 是大写名，前缀按大写比）。
inline bool IsPoolKey(const GameWStr& s) noexcept {
    if(s.size<kPoolPrefixLength)return false;
    const wchar_t* c=Chars(s);
    for(std::size_t i=0;i<kPoolPrefixLength;++i)if(c[i]!=kPoolPrefix[i])return false;
    return true;
}

inline int HexDigit(wchar_t c) noexcept {
    return c>=L'0' && c<=L'9' ? c-L'0' : c>=L'A' && c<=L'F' ? c-L'A'+10 : -1;
}
// key 的组号：L"_POOL_<KK>_..."（KK 两位大写十六进制，< kMaxGroups），不是就 -1。
inline int PoolGroup(const GameWStr& s) noexcept {
    if(s.size<kPoolPrefixLength+3 || !IsPoolKey(s))return -1;
    const wchar_t* c=Chars(s)+kPoolPrefixLength;
    const int hi=HexDigit(c[0]),lo=HexDigit(c[1]);
    if(hi<0 || lo<0 || c[2]!=L'_')return -1;
    const int k=hi*16+lo;
    return k<static_cast<int>(kMaxGroups) ? k : -1;
}

// PoolFind 的决策：find(table, out, key) 是原 0x195D30，group(k) 给第 k 组的 TEXTURE 表（没开为空）。
// 本表找到、开关关、key 不是池名、那组没开、组里也没有：*out 保持原结果（end = 空贴图，与原版一样）。
template<class Find,class Group>
void** PoolFindWith(Find find,void* table,void** out,const GameWStr* key,Group group,bool enabled) noexcept {
    find(table,out,key);
    if(*out!=*static_cast<void**>(table) || !enabled)return out;
    const int k=PoolGroup(*key);
    if(k<0)return out;
    void* pool=group(k);
    if(!pool)return out;
    void* hit=nullptr;
    find(pool,&hit,key);
    if(hit!=*static_cast<void**>(pool))*out=hit;
    return out;
}

// 索引：每行 <档案文件名（大写）> <KK> <KK> ...；组用位掩码（kMaxGroups <= 64）。
static_assert(kMaxGroups<=64,"groups fit a 64-bit mask");

// 组的开放计划：held = 已打开（含打开失败仍占着 holder 的）组。
struct GroupPlan { std::uint64_t open; std::uint64_t release; };
// 打开一个地图 RAB 前：只开它要的、还没开的组，什么都不放（同一场景先前打开的地图 RAB 要的组留着，不来回重读）。
constexpr GroupPlan PlanMapOpen(std::uint64_t held,std::uint64_t want) noexcept { return {want&~held,0}; }
// 场景组释放（任务结束 / 换任务 / 回标题）：全部放掉，下一个场景从空集开始。
constexpr GroupPlan PlanSceneOver(std::uint64_t held) noexcept { return {0,held}; }
struct Alias { std::string key; std::string pool; };   // 天气贴图的原 key（大写）→ 池 key
struct IndexEntry { std::string name; std::uint64_t groups; std::vector<Alias> aliases; };
using Index=std::vector<IndexEntry>;

// An installed original weather RAB can coexist with aliases from a
// previous pooled revision. Only defer those groups if this is a complete,
// texture-only archive with every local key and its HD counterpart. Never
// use this test for models: they bind textures during archive loading.
constexpr std::size_t kWeatherPrefix=4096,kWeatherName=96;
inline bool OwnWeatherKeys(const IndexEntry& entry,const unsigned char* b,std::size_t bytes,
                           std::uint64_t fileSize) noexcept {
    if(!b || bytes<40 || entry.aliases.empty() || entry.aliases.size()>64)return false;
    auto word=[b](std::size_t at) {std::uint32_t n=0;std::memcpy(&n,b+at,4);return n;};
    const auto start=word(8),count=word(20),folders=word(36);
    if(word(0)!=0x415353 || word(4)!=0x110 || start>bytes || start>kWeatherPrefix || start>fileSize ||
       !count || count>128 || word(24)!=40 || word(28)!=40+count*32 || word(32)!=2 ||
       folders!=40+count*40 || folders+8>start)return false;
    char chars[kWeatherName]{};
    auto name=[&](std::size_t base) -> std::string_view {
        std::size_t at=base+word(base);
        if((at&1) || at<folders+8)return {};
        for(std::size_t i=0;i<sizeof(chars) && at+2<=start;++i,at+=2) {
            if(b[at+1])return {};
            const auto c=b[at];
            if(!c)return {chars,i};
            if(c<0x21 || c>0x7e)return {};
            chars[i]=static_cast<char>(c>='a' && c<='z' ? c-32 : c);
        }
        return {};
    };
    if(name(folders)!="TEXTURE" || name(folders+4)!="HD-TEXTURE")return false;
    std::uint64_t local=0,lod=0,hd=0,groups=0;
    for(unsigned i=0;i<count;++i) {
        const auto at=40u+i*32u;
        const auto flag=word(at+12),size=word(at+4);
        const auto data=word(at+24)|(static_cast<std::uint64_t>(word(at+28))<<32);
        if(flag>1 || word(at+8)!=flag || !size || data<start || data>fileSize || size>fileSize-data)return false;
        auto key=name(at);
        if(key.size()<5 || key.substr(key.size()-4)!=".DDS")return false;
        const bool low=key.size()>8 && key.substr(key.size()-8)==".LOD.DDS";
        if(low) {
            if(flag)return false;
            // Remove the redundant ".LOD" from the local key.
            std::memcpy(chars+key.size()-8,".DDS",4);
            key.remove_suffix(4);
        }
        std::size_t j=0;
        while(j<entry.aliases.size() && entry.aliases[j].key!=key)++j;
        if(j==entry.aliases.size())return false;
        const auto bit=std::uint64_t{1}<<j;
        auto& mask=flag ? hd : local;
        if(mask&bit)return false;
        mask|=bit;
        if(low)lod|=bit;
        const std::string_view pool=entry.aliases[j].pool;
        if(pool.size()<10 || pool.substr(0,6)!="_POOL_" || pool[8]!='_')return false;
        const int hi=HexDigit(pool[6]),lo=HexDigit(pool[7]);
        if(hi<0 || hi>=4 || lo<0)return false;
        groups|=std::uint64_t{1}<<(hi*16+lo);
    }
    return groups==entry.groups && hd==lod && local==(UINT64_MAX>>(64-entry.aliases.size()));
}

// 解析安装器写的索引（ASCII、LF）：组行 `<档案> <KK> ...`，别名行 `ALIAS <档案> <原 key> <池 key>`（档案须已有组行）。
// 第一行不是 kIndexMagic、组号不是两位大写十六进制或越界、档案名重复、别名行格式不对或档案没有组行：false。
inline bool ParseIndex(std::string_view text,Index& out) {
    out.clear();
    bool first=true;
    const auto split=[](std::string_view line,std::vector<std::string_view>& toks)->bool {
        toks.clear();
        std::size_t at=0;
        while(at<=line.size()) {
            const std::size_t sp=line.find(' ',at);
            const std::string_view tok=line.substr(at,sp==std::string_view::npos ? std::string_view::npos : sp-at);
            at=sp==std::string_view::npos ? line.size()+1 : sp+1;
            if(tok.empty())return false;
            toks.push_back(tok);
        }
        return true;
    };
    std::vector<std::string_view> toks;
    while(!text.empty()) {
        const std::size_t eol=text.find('\n');
        const std::string_view line=text.substr(0,eol);
        text=eol==std::string_view::npos ? std::string_view{} : text.substr(eol+1);
        if(first){if(line!=kIndexMagic)return false;first=false;continue;}
        if(line.empty())continue;
        if(!split(line,toks))return false;
        if(toks[0]==kAliasToken) {
            if(toks.size()!=4)return false;
            IndexEntry* owner=nullptr;
            for(IndexEntry& o:out)if(o.name==toks[1])owner=&o;
            if(!owner || toks[2].empty() || toks[3].substr(0,6)!="_POOL_")return false;
            owner->aliases.push_back({std::string(toks[2]),std::string(toks[3])});
            continue;
        }
        IndexEntry e{std::string(toks[0]),0,{}};
        for(std::size_t i=1;i<toks.size();++i) {
            const std::string_view tok=toks[i];
            if(tok.size()!=2)return false;
            const int hi=HexDigit(static_cast<wchar_t>(tok[0])),lo=HexDigit(static_cast<wchar_t>(tok[1]));
            if(hi<0 || lo<0 || hi*16+lo>=static_cast<int>(kMaxGroups))return false;
            e.groups|=std::uint64_t{1}<<(hi*16+lo);
        }
        for(const IndexEntry& o:out)if(o.name==e.name)return false;
        out.push_back(std::move(e));
    }
    return !first;
}

// 路径（L"app:/Map/XXX.rab" 一类）按文件名（最后一个 / 或 \ 之后）不分大小写（ASCII）查索引条目；没有 nullptr。
inline const IndexEntry* FindEntry(const Index& index,const wchar_t* path) noexcept {
    if(!path)return nullptr;
    const wchar_t* base=path;
    for(const wchar_t* p=path;*p;++p)if(*p==L'/' || *p==L'\\')base=p+1;
    for(const IndexEntry& e:index) {
        std::size_t i=0;
        for(;i<e.name.size() && base[i];++i) {
            wchar_t c=base[i];
            if(c>=L'a' && c<=L'z')c=static_cast<wchar_t>(c-L'a'+L'A');
            if(c!=static_cast<unsigned char>(e.name[i]))break;
        }
        if(i==e.name.size() && !base[i])return &e;
    }
    return nullptr;
}
// 地图 RAB 要开的组。
inline std::uint64_t GroupsFor(const Index& index,const wchar_t* path) noexcept {
    const IndexEntry* e=FindEntry(index,path);
    return e ? e->groups : 0;
}

// 天气贴图的别名查找：key 是游戏传来的名字（任意大小写），按大写 ASCII 在 aliases 里找原 key，返回池 key（可能多条，全试）。
// 游戏用的名字是 wstring；非 ASCII 字符不会匹配任何别名（安装器只收 ASCII 名）。
inline std::string UpperAscii(const GameWStr& k) {
    std::string r;
    const wchar_t* c=Chars(k);
    r.reserve(k.size);
    for(std::size_t i=0;i<k.size;++i) {
        wchar_t w=c[i];
        if(w>=L'a' && w<=L'z')w=static_cast<wchar_t>(w-L'a'+L'A');
        if(w<0x21 || w>0x7e)return {};
        r.push_back(static_cast<char>(w));
    }
    return r;
}
// 原函数没找到（miss）时，按别名在池里找：pool(poolKey) 返回池 key 对应的节点（没有 nullptr）。第一个命中的节点；没有 nullptr。
template<class PoolLookup>
void* AliasLookup(const std::vector<Alias>& aliases,const GameWStr& key,PoolLookup pool) {
    if(aliases.empty() || key.size==0)return nullptr;
    const std::string up=UpperAscii(key);
    if(up.empty())return nullptr;
    for(const Alias& a:aliases)
        if(a.key==up)
            if(void* node=pool(a.pool))return node;
    return nullptr;
}
}  // namespace crew::texpool
