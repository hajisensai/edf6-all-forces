// 贴图共享池的站点、期望字节与查找决策（src/texture_pool_logic.h）离线校验，不需要 EDF.dll：
// 两个 find 调用点的 rel32 都解到 0x195D30、参数一样（r8 = lea [rbp-0x78] 同一个 key，rcx = mov rcx,r14 同一张表），
// 第一处之前加的锁是 0x21358F8，第一处之后是「与本表 head 比较 → jne」，第二处之后是 mov rbx,[node+0x48]；
// 打开点解到 0x192870，0x192870 里调 0x110B460 并写 holder+0x10；指纹里的 +0x48 / +0x40 / handle 布局与常量一致；
// IsPoolKey 与 PoolFindWith 的每个分支（用假的 map 模拟 0x195D30）。
// cmake --build build --target texture_pool_test && build\texture_pool_test.exe
#include "../src/texture_pool_logic.h"
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <initializer_list>
#include <map>
#include <string>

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
    for(const CallSite* s:{&kFoundSite,&kTakeSite,&kOpenSite}) {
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

void Decisions() {
    static_assert(offsetof(FakeTable,head)==0,"head first, as in the game's map");
    int headA=0,headP=0,nodeA=0,nodeP=0,nodeShadow=0;
    FakeTable a{&headA,2,{{L"ROCK.DDS",&nodeA},{L"_POOL_SHADOWED",&nodeShadow}}};
    FakeTable p{&headP,2,{{L"_POOL_GRASS.DDS",&nodeP},{L"_POOL_SHADOWED",&nodeP}}};
    void* out=nullptr;
    const GameWStr rock=Str(L"ROCK.DDS"),grass=Str(L"_POOL_GRASS.DDS"),missing=Str(L"_POOL_NONE.DDS"),plain=Str(L"DIRT.DDS"),
                   shadow=Str(L"_POOL_SHADOWED");

    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&rock,&p,true)==&out && out==&nodeA && finds==1,"own hit: no pool lookup");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&shadow,&p,true)==&out && out==&nodeShadow && finds==1,"own entry wins over the pool");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&grass,&p,true)==&out && out==&nodeP && finds==2,"pool name missing here: pool node");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&missing,&p,true)==&out && out==&headA && finds==2,"pool miss: own end (empty)");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&plain,&p,true)==&out && out==&headA && finds==1,"plain name: never the pool");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&grass,nullptr,true)==&out && out==&headA && finds==1,"pool not open: own end");
    finds=0;
    Expect(PoolFindWith(&FakeFind,&a,&out,&grass,&p,false)==&out && out==&headA && finds==1,"switched off: own end");
    // 两处连着调（0x110F640 判断、0x110F70F 取节点）得到同一个池节点：第一处的结果 != 本表 head → 第二处 → [node+0x48]
    void* first=nullptr;void* second=nullptr;
    PoolFindWith(&FakeFind,&a,&first,&grass,&p,true);
    PoolFindWith(&FakeFind,&a,&second,&grass,&p,true);
    Expect(first!=a.head && first==second,"both sites see the same pool node");
}
}  // namespace

int main() {
    Sites();
    Fingerprints();
    Keys();
    Decisions();
    std::printf("texture_pool_test: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
