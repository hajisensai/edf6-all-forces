// 贴图共享池的站点、期望字节与查找决策（src/texture_pool_logic.h）离线校验，不需要 EDF.dll：
// 两个 find 调用点的 rel32 都解到 0x195D30、参数一样（r8 = lea [rbp-0x78] 同一个 key，rcx = mov rcx,r14 同一张表），
// 第一处之前加的锁是 0x21358F8，第一处之后是「与本表 head 比较 → jne」，第二处之后是 mov rbx,[node+0x48]；
// 打开点解到 0x192870，0x192870 里调 0x110B460 并写 holder+0x10；指纹里的 +0x48 / +0x40 / handle 布局与常量一致；
// 放组：0x192D50 按 mgr 判空、减缓存节点引用、结尾把 mgr 清零；0x50BC0 是 EnterCriticalSection 的 guard；
// IsPoolKey / PoolGroup 与 PoolFindWith 的每个分支（用假的 map 模拟 0x195D30）；索引解析与按地图路径查组；
// 组的持有（PlanMapOpen / PlanSceneOver）：一个场景里先后打开多张地图 RAB 持有并集、不放不重读，场景结束全放。
// cmake --build build --target texture_pool_test && build\texture_pool_test.exe
#include "../src/texture_pool_logic.h"
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace {
using namespace crew::texpool;
int failures=0,checks=0;
bool Expect(bool ok,const char* what,std::uint32_t rva=0) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %#x %s\n",rva,what);}
    return ok;
}
std::uint32_t Rd32(const std::uint8_t* b) {
    return static_cast<std::uint32_t>(b[0])|static_cast<std::uint32_t>(b[1])<<8|static_cast<std::uint32_t>(b[2])<<16|
           static_cast<std::uint32_t>(b[3])<<24;
}
// stock 里 at 处起的字节是否等于 pattern。
bool Has(const CallSite& s,std::uint32_t at,std::initializer_list<std::uint8_t> pattern) {
    const std::uint32_t off=at-s.context;
    return off+pattern.size()<=s.size && std::memcmp(s.stock+off,pattern.begin(),pattern.size())==0;
}
const Fingerprint* Find(std::uint32_t rva) {
    for(const Fingerprint& f:kFingerprints)if(f.rva==rva)return &f;
    return nullptr;
}
// rip 相对 disp32 解出的目标：指令起点 at，disp 在 at+dispOff，指令长 len。
std::uint32_t RipTarget(const std::uint8_t* insn,std::uint32_t at,int dispOff,int len) {
    return at+len+Rd32(insn+dispOff);
}

void Sites() {
    Expect(CallTarget(kFoundSite)==kMapFind,"0x110F640 calls 0x195D30",kFoundSite.call);
    Expect(CallTarget(kTakeSite)==kMapFind,"0x110F70F calls 0x195D30",kTakeSite.call);
    Expect(CallTarget(kOpenSite)==kOpenRab,"0x1907AC calls 0x192870",kOpenSite.call);
    Expect(CallTarget(kWeatherOpenSite)==kOpenRab,"0x191EA1 calls 0x192870",kWeatherOpenSite.call);
    Expect(CallTarget(kContainsSiteA)==kSetContains && CallTarget(kContainsSiteB)==kSetContains,"weather contains sites call 0x192560");
    Expect(CallTarget(kGetSiteA)==kSetGet && CallTarget(kGetSiteB)==kSetGet,"weather get sites call 0x195780");
    for(const CallSite* s:{&kFoundSite,&kTakeSite,&kOpenSite,&kWeatherOpenSite,&kContainsSiteA,&kGetSiteA,&kContainsSiteB,&kGetSiteB}) {
        Expect(s->call>=s->context && s->call+5<=s->context+s->size,"the call lies in its context",s->call);
        Expect(s->stock[s->call-s->context]==0xE8,"an E8 rel32 call",s->call);
        Expect(s->size<=sizeof(s->stock),"context fits",s->context);
    }
    Expect(kFoundSite.call>kBindMaterial && kTakeSite.call>kFoundSite.call,"both sites inside 0x110F110, found before take");
    // 加锁：0x110F623 lea rdx,[rip+x] → 0x21358F8，0x110F62F call 0x50BC0
    Expect(Has(kFoundSite,0x110F623,{0x48,0x8D,0x15}) && RipTarget(kFoundSite.stock,0x110F623,3,7)==kGlobalLock,
           "the lock taken before the first site is 0x21358F8",0x110F623);
    Expect(Has(kFoundSite,0x110F62F,{0xE8}) && 0x110F62F+5+Rd32(kFoundSite.stock+(0x110F630-kFoundSite.context))==0x50BC0,
           "0x110F62F calls the lock 0x50BC0",0x110F62F);
    // 两处同样的参数：lea r8,[rbp-0x78]（key），mov rcx,r14（本档案 TEXTURE 表）
    Expect(Has(kFoundSite,0x110F634,{0x4C,0x8D,0x45,0x88}) && Has(kTakeSite,0x110F704,{0x4C,0x8D,0x45,0x88}),
           "both sites pass r8 = &[rbp-0x78] (the upper-case key)");
    Expect(Has(kFoundSite,0x110F63D,{0x49,0x8B,0xCE}) && Has(kTakeSite,0x110F70C,{0x49,0x8B,0xCE}),
           "both sites pass rcx = r14 (the archive's TEXTURE table)");
    // 第一处之后：mov rcx,[r14]; mov [rsp+0x70],rcx; cmp [rax],rcx; jne → 0x110F704（第二处的 lea r8）
    Expect(Has(kFoundSite,0x110F645,{0x49,0x8B,0x0E,0x48,0x89,0x4C,0x24,0x70,0x48,0x39,0x08,0x0F,0x85}),
           "after the first site: compare *rax with the table head",0x110F645);
    Expect(0x110F656+Rd32(kFoundSite.stock+(0x110F652-kFoundSite.context))==0x110F704,"found → the second site's lea r8",0x110F650);
    // 未找到分支：0x110F6FF mov rbx,r15（r15 = 0）; jmp
    Expect(Has(kTakeSite,0x110F6FF,{0x49,0x8B,0xDF,0xEB}),"not found: rbx = r15 (empty texture)",0x110F6FF);
    // 第二处之后：mov rcx,[rax]; mov rbx,[rcx+0x48]（TextureResource*）
    Expect(Has(kTakeSite,0x110F714,{0x48,0x8B,0x08,0x48,0x8B,0x59,0x48}),"after the second site: rbx = [node+0x48]",0x110F714);
    // 打开点：rcx = this+0x18（holder），rdx = r8（路径），之后 test al,al
    Expect(Has(kOpenSite,0x1907A5,{0x48,0x83,0xC1,0x18}) && Has(kOpenSite,0x1907A9,{0x49,0x8B,0xD0}) &&
           Has(kOpenSite,0x1907B1,{0x84,0xC0}),"open site: holder this+0x18, path r8, result in al",0x1907A2);
}

void Fingerprints() {
    const Fingerprint* f=Find(kMapFind);
    Expect(f && f->size==35 && f->bytes[14]==0x4C && f->bytes[15]==0x8B && f->bytes[16]==0x39,"0x195D30: r15 = [rcx] (head)",kMapFind);
    f=Find(0x19293F);
    Expect(f && RipTarget(f->bytes,0x19293F,3,7)==0x2139A90 && RipTarget(f->bytes+7,0x192946,3,7)==0x2136FF0,
           "0x192870 opens with r9 = 0x2139A90, r8 = 0x2136FF0",0x19293F);
    Expect(f && f->bytes[22]==0xE8 && 0x192955+5+Rd32(f->bytes+23)==kOpenArchive,"0x192955 calls 0x110B460",0x192955);
    Expect(f && f->bytes[27]==0x88 && f->bytes[28]==0x43 && f->bytes[29]==0x10,"holder+0x10 = the open result",0x19295A);
    Expect(kHolderSize>=0x11,"the holder covers handle[2] and the flag");
    f=Find(0x110AD26);
    Expect(f && f->bytes[9]==0x48 && f->bytes[10]==0x8D && f->bytes[11]==0x43 && f->bytes[12]==0x40,
           "0x110A940 returns the directory node's +0x40 (the table)",0x110AD26);
    f=Find(0x1109BD5);
    Expect(f && f->bytes[8]==0x49 && f->bytes[9]==0x83 && f->bytes[10]==0xC7 && f->bytes[11]==kNodeDir,
           "the reader's directory table = cache node + 0x48",0x1109BD5);
    f=Find(0x110A89C);
    Expect(f && f->bytes[4]==0x49 && f->bytes[5]==0x89 && f->bytes[6]==0x3E,"handle[0] = the cache node",0x110A89C);
    f=Find(kDirTable);
    Expect(f && f->bytes[46]==0x48 && f->bytes[47]==0x8B && f->bytes[48]==0xFA && f->bytes[49]==0x4C && f->bytes[50]==0x8B &&
           f->bytes[51]==0xF9,"0x110A940(rcx = directory table, rdx = name)",kDirTable);
    f=Find(kReleaseRab);
    Expect(f && f->bytes[6]==0x48 && f->bytes[7]==0x8B && f->bytes[8]==0x51 && f->bytes[9]==0x08 && f->bytes[16]==0x0F &&
           f->bytes[17]==0x84,"0x192D50: mgr = handle[1], nothing to do when it is null",kReleaseRab);
    Expect(f && f->bytes[31]==0xE8 && kReleaseRab+31+5+Rd32(f->bytes+32)==kLockGuard,"0x192D50 locks mgr+0x28 with 0x50BC0",kReleaseRab);
    Expect(f && f->bytes[39]==0xFF && f->bytes[40]==0x88 && Rd32(f->bytes+41)==0x80,"0x192D50: dec [node+0x80] (the cache ref)",kReleaseRab);
    Expect(0x192D60+6+Rd32(Find(kReleaseRab)->bytes+18)==0x192E4E,"mgr null: straight to the epilogue",0x192D60);
    f=Find(0x192E3C);
    Expect(f && f->bytes[5]==0x49 && f->bytes[6]==0xC7 && f->bytes[7]==0x46 && f->bytes[8]==0x08 && Rd32(f->bytes+9)==0,
           "0x192D50 ends with handle[1] = 0 (a released holder can be opened again)",0x192E3C);
    f=Find(kLockGuard);
    Expect(f && f->bytes[15]==0xFF && f->bytes[16]==0x15 && kLockGuard+15+6+Rd32(f->bytes+17)==0x1755870,
           "0x50BC0 calls [0x1755870] (EnterCriticalSection) on rdx",kLockGuard);
    Expect(kHolderOk<kHolderSize,"holder+0x10 inside the holder");
}

crew::texpool::GameWStr Str(const wchar_t* text) {
    // 测试只用内联长度或指向字面量；指针形式由 cap>=8 区分
    static std::wstring keep[16];
    static int next=0;
    GameWStr s{};
    s.size=std::wcslen(text);
    if(s.size<8){std::wmemcpy(s.u.buf,text,s.size);s.cap=7;}
    else{keep[next%16]=text;s.u.ptr=keep[next%16].c_str();++next;s.cap=s.size;}
    return s;
}

void Keys() {
    Expect(IsPoolKey(Str(L"_POOL_")),"exactly the prefix");
    Expect(IsPoolKey(Str(L"_POOL_0123ABCD.DDS")),"a pool name (heap)");
    Expect(!IsPoolKey(Str(L"_POOL")),"too short");
    Expect(!IsPoolKey(Str(L"_pool_x.dds")),"lower case (table keys are upper case)");
    Expect(!IsPoolKey(Str(L"ROCK_POOL_.DDS")),"prefix only");
    Expect(!IsPoolKey(Str(L"")),"empty");
    GameWStr bad=Str(L"_POOL_AB");   // heap form but size says 5: not a pool key
    bad.size=5;
    Expect(!IsPoolKey(bad),"size governs, not the terminator");
    Expect(PoolGroup(Str(L"_POOL_00_0123456789ABCDEF.DDS"))==0 && PoolGroup(Str(L"_POOL_3F_X.DDS"))==63,"group from the name");
    Expect(PoolGroup(Str(L"_POOL_40_X.DDS"))==-1,"group past kMaxGroups: none");
    Expect(PoolGroup(Str(L"_POOL_0123456789ABCDEF.DDS"))==-1,"no '_' after two digits: none (the ungrouped names)");
    Expect(PoolGroup(Str(L"_POOL_0a_X.DDS"))==-1 && PoolGroup(Str(L"_POOL_0"))==-1,"lower-case digit / too short: none");
}

// 0x195D30 的模拟：表 = {head*, size}，节点 = 假节点地址；找到写节点，否则写 head。
struct FakeTable {
    void* head;
    std::size_t size;
    std::map<std::wstring,void*> nodes;
};
int finds=0;
void** FakeFind(void* table,void** out,const GameWStr* key) {
    ++finds;
    auto* t=static_cast<FakeTable*>(table);
    const auto it=t->nodes.find(std::wstring(Chars(*key),key->size));
    *out=it==t->nodes.end() ? t->head : it->second;
    return out;
}

FakeTable* fakeGroups[kMaxGroups]{};
int groupAsks=0;
void* FakeGroup(int k) { ++groupAsks; return fakeGroups[k]; }

void Decisions() {
    static_assert(offsetof(FakeTable,head)==0,"head first, as in the game's map");
    int headA=0,headP=0,headQ=0,nodeA=0,nodeP=0,nodeQ=0,nodeShadow=0;
    FakeTable a{&headA,2,{{L"ROCK.DDS",&nodeA},{L"_POOL_02_SHADOWED",&nodeShadow}}};
    FakeTable p{&headP,2,{{L"_POOL_02_GRASS.DDS",&nodeP},{L"_POOL_02_SHADOWED",&nodeP}}};
    FakeTable q{&headQ,1,{{L"_POOL_05_TREE.DDS",&nodeQ},{L"_POOL_02_GRASS.DDS",&nodeQ}}};
    fakeGroups[2]=&p;
    fakeGroups[5]=&q;
    void* out=nullptr;
    const GameWStr rock=Str(L"ROCK.DDS"),grass=Str(L"_POOL_02_GRASS.DDS"),missing=Str(L"_POOL_02_NONE.DDS"),
                   plain=Str(L"DIRT.DDS"),shadow=Str(L"_POOL_02_SHADOWED"),tree=Str(L"_POOL_05_TREE.DDS"),
                   closed=Str(L"_POOL_07_GRASS.DDS"),ungrouped=Str(L"_POOL_GRASS.DDS");

    finds=0;groupAsks=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&rock,&FakeGroup,true)==&out && out==&nodeA && finds==1 && !groupAsks,
           "own hit: no pool lookup");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&shadow,&FakeGroup,true)==&out && out==&nodeShadow && finds==1,"own entry wins over the pool");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&grass,&FakeGroup,true)==&out && out==&nodeP && finds==2,"pool name missing here: its group's node");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&tree,&FakeGroup,true)==&out && out==&nodeQ && finds==2,"another group by its own number");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&missing,&FakeGroup,true)==&out && out==&headA && finds==2,"group miss: own end (empty)");
    finds=0;groupAsks=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&plain,&FakeGroup,true)==&out && out==&headA && finds==1 && !groupAsks,
           "plain name: never the pool");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&closed,&FakeGroup,true)==&out && out==&headA && finds==1,
           "its group not open (another group has the name): own end");
    finds=0;groupAsks=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&ungrouped,&FakeGroup,true)==&out && out==&headA && finds==1 && !groupAsks,
           "a name without a group: never the pool");
    finds=0;groupAsks=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&grass,&FakeGroup,false)==&out && out==&headA && finds==1 && !groupAsks,
           "switched off: own end");
    // 两处连着调（0x110F640 判断、0x110F70F 取节点）得到同一个池节点：第一处的结果 != 本表 head → 第二处 → [node+0x48]
    void* first=nullptr;void* second=nullptr;
    PoolFindWith(&FakeFind,&a,&first,&grass,&FakeGroup,true);
    PoolFindWith(&FakeFind,&a,&second,&grass,&FakeGroup,true);
    Expect(first!=a.head && first==second,"both sites see the same pool node");
}

void Aliases() {
    Index idx;
    Expect(ParseIndex("EDF6 MAP TEXTURE POOL 2\nM_FINE.RAB 00 01\nALIAS M_FINE.RAB SKY.DDS _POOL_00_AB\n"
                      "ALIAS M_FINE.RAB SKY.DDS _POOL_01_CD\nALIAS M_FINE.RAB SUN02.DDS _POOL_00_EF\nN.RAB 01\n",idx) &&
           idx.size()==2 && idx[0].aliases.size()==3 && idx[1].aliases.empty() &&
           idx[0].aliases[1].key=="SKY.DDS" && idx[0].aliases[1].pool=="_POOL_01_CD","alias lines attach to their archive");
    Expect(!ParseIndex("EDF6 MAP TEXTURE POOL 2\nALIAS A.RAB K _POOL_00_A\nA.RAB 00\n",idx),"alias before its archive's group line: refused");
    Expect(!ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB 00\nALIAS B.RAB K _POOL_00_A\n",idx),"alias of an unknown archive: refused");
    Expect(!ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB 00\nALIAS A.RAB K\n",idx) &&
           !ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB 00\nALIAS A.RAB K _POOL_00_A X\n",idx),"alias with the wrong field count: refused");
    Expect(!ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB 00\nALIAS A.RAB K NOTPOOL\n",idx),"alias to a non-pool key: refused");
    ParseIndex("EDF6 MAP TEXTURE POOL 2\nM_FINE.RAB 00\nALIAS M_FINE.RAB SKY.DDS _POOL_00_AB\nALIAS M_FINE.RAB SKY.DDS _POOL_00_CD\n",idx);
    Expect(FindEntry(idx,L"app:/Map/m_fine.rab")==&idx[0] && !FindEntry(idx,L"app:/Map/M_FINE.RAB2") && !FindEntry(idx,nullptr),
           "FindEntry by file name");
    const auto name=[](const wchar_t* w){GameWStr k{};k.size=std::wcslen(w);k.cap=k.size<8 ? 7 : k.size;
        if(k.size<8)std::memcpy(k.u.buf,w,(k.size+1)*sizeof(wchar_t));else k.u.ptr=w;return k;};
    std::vector<std::string> asked;
    const auto pool=[&](const std::string& pk)->void*{asked.push_back(pk);return pk=="_POOL_00_CD" ? &asked : nullptr;};
    const std::vector<Alias>& al=idx[0].aliases;
    Expect(AliasLookup(al,name(L"sky.dds"),pool)==&asked && asked.size()==2 && asked[0]=="_POOL_00_AB",
           "any case; the first pool key that answers wins, the others are tried in order");
    asked.clear();
    Expect(!AliasLookup(al,name(L"other.dds"),pool) && asked.empty(),"no alias: nothing asked");
    Expect(!AliasLookup(al,name(L""),pool) && !AliasLookup({},name(L"sky.dds"),pool),"empty key / no aliases: nothing");
    Expect(!AliasLookup(al,name(L"sk\u00ffy.dds"),pool) && asked.empty(),"a non-ASCII name matches no alias");
}

void WeatherFiles() {
    const IndexEntry entry{"HEIGEN_CLOUDY.RAB",0x18,{{"SKY.DDS","_POOL_03_A.DDS"},{"ENV.DDS","_POOL_04_B.DDS"}}};
    std::vector<unsigned char> bytes(168);
    auto put=[&](std::size_t at,std::uint32_t n){std::memcpy(bytes.data()+at,&n,4);};
    auto name=[&](unsigned at,const char* s) {
        put(at,static_cast<unsigned>(bytes.size())-at);
        while(*s){bytes.push_back(static_cast<unsigned char>(*s++));bytes.push_back(0);}
        bytes.push_back(0);bytes.push_back(0);
    };
    put(0,0x415353);put(4,0x110);put(20,3);put(24,40);put(28,136);put(32,2);put(36,160);
    name(160,"TEXTURE");name(164,"HD-TEXTURE");
    name(40,"Sky.dds");name(72,"Env.lod.dds");name(104,"ENV.dds");put(112,1);put(116,1);
    const auto start=static_cast<unsigned>(bytes.size());
    put(8,start);
    for(unsigned i=0;i<3;++i){put(44+32*i,8);put(64+32*i,start+8*i);}
    auto ready=[&](){return OwnWeatherKeys(entry,bytes.data(),bytes.size(),start+24);};
    Expect(ready(),"complete original weather archive with independently named LOD and HD files");
    for(unsigned i=0;i<start;++i)
        Expect(!OwnWeatherKeys(entry,bytes.data(),i,start+24),"truncated weather header keeps the original path");
    Expect(!OwnWeatherKeys(entry,bytes.data(),start,start+23),"truncated weather payload");
    auto extra=entry;extra.groups|=2;
    Expect(!OwnWeatherKeys(extra,bytes.data(),start,start+24),"a non-alias group cannot be skipped");
    extra=entry;extra.aliases.push_back({"ENV.DDS","_POOL_04_C.DDS"});
    Expect(!OwnWeatherKeys(extra,bytes.data(),start,start+24),"recovery aliases use normal loading");
    extra=entry;extra.aliases[1].key="WIND.DDS";
    Expect(!OwnWeatherKeys(extra,bytes.data(),start,start+24),"missing weather name");
    put(112,0);put(116,0);Expect(!ready(),"duplicate LOD key without its HD partner");put(112,1);put(116,1);
    put(48,2);Expect(!ready(),"non-texture member keeps the original order");put(48,0);
    put(40,0xffffffffu);Expect(!ready(),"invalid relative name offset");
}

void InstalledWeather(const std::string& directory) {
    std::ifstream index(directory+"/_SHARED.IDX",std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(index)),std::istreambuf_iterator<char>());
    Index entries;
    Expect(ParseIndex(text,entries),"installed texture pool index");
    const auto entry=FindEntry(entries,L"APP:\\MAP\\AF_STEELTIDE_cloudy.rab");
    if(!Expect(entry!=nullptr,"installed Steel Tide weather entry"))return;
    std::ifstream file(directory+"/"+entry->name,std::ios::binary|std::ios::ate);
    const auto size=file.tellg();
    unsigned char bytes[kWeatherPrefix]{};
    file.seekg(0);file.read(reinterpret_cast<char*>(bytes),sizeof bytes);
    Expect(size>0 && OwnWeatherKeys(*entry,bytes,static_cast<std::size_t>(file.gcount()),
                                   static_cast<std::uint64_t>(size)),"installed original contains its local aliases");
}

void Indexes() {
    Index idx;
    Expect(ParseIndex("EDF6 MAP TEXTURE POOL 2\nNW_A.RAB 00 03\nNW_B.RAB 3F\n\n",idx) && idx.size()==2 &&
           idx[0].name=="NW_A.RAB" && idx[0].groups==0x9 && idx[1].groups==(std::uint64_t{1}<<63),"an index parses");
    Expect(ParseIndex("EDF6 MAP TEXTURE POOL 2\n",idx) && idx.empty(),"magic alone: empty index");
    Expect(!ParseIndex("",idx) && !ParseIndex("EDF6 MAP TEXTURE POOL 1\nA.RAB 00\n",idx),"no magic / the old version: refused");
    Expect(!ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB 40\n",idx),"group past kMaxGroups: refused");
    Expect(!ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB 0a\n",idx) && !ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB 001\n",idx),
           "not two upper-case hex digits: refused");
    Expect(!ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB  00\n",idx) && !ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB 00 \n",idx),
           "an empty field: refused");
    Expect(!ParseIndex("EDF6 MAP TEXTURE POOL 2\nA.RAB 00\nA.RAB 01\n",idx),"an archive twice: refused");
    Expect(!ParseIndex("EDF6 MAP TEXTURE POOL 2\r\nA.RAB 00\r\n",idx),"CRLF: refused (the installer writes LF)");
    ParseIndex("EDF6 MAP TEXTURE POOL 2\nNW_A.RAB 00 03\nNW_B.RAB 01\n",idx);
    Expect(GroupsFor(idx,L"app:/Map/nw_a.rab")==0x9 && GroupsFor(idx,L"app:/Map/NW_B.RAB")==0x2,"by file name, any case");
    Expect(GroupsFor(idx,L"C:\\x\\NW_A.RAB")==0x9 && GroupsFor(idx,L"NW_A.RAB")==0x9,"backslash / no folder");
    Expect(GroupsFor(idx,L"app:/Map/NW_A.RAB2")==0 && GroupsFor(idx,L"app:/Map/NW_.RAB")==0 && GroupsFor(idx,L"app:/Map/")==0 &&
           GroupsFor(idx,nullptr)==0,"no prefix / suffix matches: no groups");
    Expect(GroupsFor(idx,L"app:/NW_A.RAB/X.RAB")==0,"the last path part only");
}
// 组的持有：按 texture_pool.cpp ApplyPlan 的规则（先开 plan.open 里没开的，再放 plan.release 里开着的）模拟一个场景里
// 先后打开多个地图 RAB、场景结束、下一个任务。
struct Held {
    std::uint64_t open=0;
    int reads=0,releases=0;   // 打开 / 放掉的组次数（重读一组就是一次 reads）
    void Apply(const GroupPlan& p) {
        for(int k=0;k<static_cast<int>(kMaxGroups);++k) {
            const std::uint64_t bit=std::uint64_t{1}<<k;
            if((p.open&bit) && !(open&bit)){open|=bit;++reads;}
        }
        for(int k=0;k<static_cast<int>(kMaxGroups);++k) {
            const std::uint64_t bit=std::uint64_t{1}<<k;
            if((p.release&bit) && (open&bit)){open&=~bit;++releases;}
        }
    }
};

void Holding() {
    Index idx;
    Expect(ParseIndex("EDF6 MAP TEXTURE POOL 2\nBIG.RAB 00 01\nSUB_A.RAB 01 02\nSUB_B.RAB 03\nNEXT.RAB 02 04\n",idx),"holding index");
    Held h;
    // 大地图 → 子区域 A → 子区域 B → 再回 A：每次只补开缺的组，一组都不放、不重读
    h.Apply(PlanMapOpen(h.open,GroupsFor(idx,L"app:/Map/BIG.RAB")));
    Expect(h.open==0x3 && h.reads==2 && !h.releases,"the big map opens its groups");
    h.Apply(PlanMapOpen(h.open,GroupsFor(idx,L"app:/Map/SUB_A.RAB")));
    Expect(h.open==0x7 && h.reads==3 && !h.releases,"a sub-area adds only its missing group; the big map's stay open");
    h.Apply(PlanMapOpen(h.open,GroupsFor(idx,L"app:/Map/SUB_B.RAB")));
    Expect(h.open==0xF && h.reads==4 && !h.releases,"another sub-area: the union of every map RAB opened so far");
    h.Apply(PlanMapOpen(h.open,GroupsFor(idx,L"app:/Map/SUB_A.RAB")));
    h.Apply(PlanMapOpen(h.open,GroupsFor(idx,L"app:/Map/BIG.RAB")));
    Expect(h.open==0xF && h.reads==4 && !h.releases,"opening them again reads nothing again");
    h.Apply(PlanMapOpen(h.open,GroupsFor(idx,L"app:/Map/UNPOOLED.RAB")));
    Expect(h.open==0xF && !h.releases,"a map with no groups releases nothing");
    // 场景结束（任务结束 / 换任务 / 回标题）：全部放掉
    h.Apply(PlanSceneOver(h.open));
    Expect(!h.open && h.releases==4,"the scene's end lets every group go");
    h.Apply(PlanSceneOver(h.open));
    Expect(!h.open && h.releases==4,"a second scene end (title after a mission end) has nothing left");
    // 下一个任务：只按它的地图开
    h.Apply(PlanMapOpen(h.open,GroupsFor(idx,L"app:/Map/NEXT.RAB")));
    Expect(h.open==0x14 && h.reads==6,"the next mission holds only its own maps' groups");
    Expect(PlanMapOpen(0x14,0x14).open==0 && PlanMapOpen(0x14,0x15).open==0x1 && PlanMapOpen(0x14,0x15).release==0,
           "PlanMapOpen: the missing ones, never a release");
    Expect(PlanSceneOver(0x14).open==0 && PlanSceneOver(0x14).release==0x14,"PlanSceneOver: all held, nothing opened");
}
}  // namespace

int main(int argc,char** argv) {
    Sites();
    Fingerprints();
    Keys();
    Decisions();
    Aliases();
    WeatherFiles();
    if(argc==2)InstalledWeather(argv[1]);
    Indexes();
    Holding();
    std::printf("texture_pool_test: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
