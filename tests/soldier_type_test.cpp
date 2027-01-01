// The new classes' pure part (src/soldier_type_logic.h): the script boundary mapping, the nameplate and damage colours, the damage
// colour stub's bytes and the site list (src/soldier_sites.inc). The sites against EDF.dll: tests/soldier_native_audit.py.
#include "soldier_type_logic.h"

#include <cstdio>
#include <cstring>

namespace st=crew::soldier_type;
namespace {
int checks=0,failed=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok) { ++failed; std::printf("FAIL %s\n",what); }
}

void ScriptMapping() {
    // Plan §1: both new classes are 0 to the scripts; every stock type (and anything else) passes.
    Check(st::ScriptType(4)==0 && st::ScriptType(5)==0,"types 4 / 5 are 0 at the script boundary");
    for(int t=0;t<4;++t)Check(st::ScriptType(t)==t,"a stock type passes the script boundary");
    Check(st::ScriptType(6)==6 && st::ScriptType(-1)==-1,"other values pass as they are");
    Check(st::IsNewType(4) && st::IsNewType(5) && !st::IsNewType(3) && !st::IsNewType(6),"only 4 and 5 are new");
}

void Plates() {
    const st::Plate* v=st::PlateOf(4);
    const st::Plate* s=st::PlateOf(5);
    Check(v && v->letter==L'V' && v->r==1.0f && v->g==0.55f && v->b==0.0f,"type 4 plate: V, orange (1, 0.55, 0)");
    Check(s && s->letter==L'S' && s->r==0.6f && s->g==0.4f && s->b==1.0f,"type 5 plate: S, blue-purple (0.6, 0.4, 1)");
    Check(!st::PlateOf(0) && !st::PlateOf(3) && !st::PlateOf(6),"no plugin plate for stock types");
    // The reserve / resize patches make a 6-entry table: capacity 6, 6 * 0x30 bytes.
    unsigned char to[st::kMostSiteBytes];
    bool sawAlloc=false,sawResize=false;
    for(const st::Patch& p:st::kPlatePatches) {
        unsigned char from[st::kMostSiteBytes];
        const std::size_t n=st::Decode(p.from,from,sizeof(from));
        Check(n>0 && st::Decode(p.to,to,sizeof(to))==n,"a patch writes as many bytes as it expects");
        if(p.rva==0x8071F7) {
            std::uint32_t size;
            std::memcpy(&size,to+1,4);
            sawAlloc=size==st::kPlateStride*st::kTypes;
        }
        if(p.rva==0x8072B8)sawResize=to[1]==st::kTypes;
    }
    Check(sawAlloc,"the reserve allocates kTypes entries");
    Check(sawResize,"the resize asks for kTypes entries");
    Check(sizeof(st::kPlatePatches)/sizeof(st::kPlatePatches[0])==6,"six reserve / resize immediates");
}

void DamageRows() {
    constexpr st::DamageRows d=st::MakeDamageRows();
    for(int k=0;k<2;++k)
        for(int c=0;c<st::kDamageColumns;++c)
            Check(d.rgba[k][c][0]==st::kPlates[k].r && d.rgba[k][c][1]==st::kPlates[k].g && d.rgba[k][c][2]==st::kPlates[k].b
                  && d.rgba[k][c][3]==1.0f,"a damage row is the plate colour, opaque");
    Check(sizeof(d)==2*3*16,"two rows of three 16-byte colours");
}

void DamageStub() {
    unsigned char stock[st::kMostSiteBytes];
    const st::Site* site=st::FindPrint(st::kDamageSite);
    Check(site && st::Decode(site->hex,stock,sizeof(stock))==st::kDamageSiteSize,"the damage site print is the 22 bytes replaced");
    unsigned char code[96];
    std::memset(code,0xCC,sizeof(code));
    const std::uint64_t table=0x1122334455667788ull,back=0x0102030405060708ull;
    Check(st::BuildDamageStub(code,st::kDamageStubSize-1,stock,table,back)==0,"a short buffer builds nothing");
    const std::size_t n=st::BuildDamageStub(code,sizeof(code),stock,table,back);
    Check(n==st::kDamageStubSize && n==82,"the stub is kDamageStubSize (8 + 38 + 22 + 14) bytes");
    Check(code[7]==0x26,"ja skips the 38-byte plugin path");
    // The test: lea ecx,[rax-4] / cmp ecx,1 / ja stock, the jump landing on the stock bytes.
    const unsigned char head[]={0x8D,0x48,0xFC,0x83,0xF9,0x01,0x77};
    Check(std::memcmp(code,head,sizeof(head))==0,"the stub tests type-4 <= 1 unsigned");
    const std::size_t stockAt=8+code[7];
    Check(stockAt==st::kDamageStubSize-st::kDamageSiteSize-14 && std::memcmp(code+stockAt,stock,st::kDamageSiteSize)==0,
          "ja lands on the stock bytes");
    // The plugin path: offset (3k + column) * 16 into the table.
    const unsigned char path[]={0x8D,0x14,0x49,0x48,0x01,0xDA,0x48,0xC1,0xE2,0x04,0x48,0xB8};
    Check(std::memcmp(code+8,path,sizeof(path))==0,"the plugin path computes (3k + rbx) << 4");
    std::uint64_t got;
    std::memcpy(&got,code+20,8);
    Check(got==table,"the table's address");
    const unsigned char load[]={0x0F,0x10,0x04,0x10,0xFF,0x25,0,0,0,0};
    Check(std::memcmp(code+28,load,sizeof(load))==0,"movups xmm0,[rax+rdx] then jmp [rip]");
    std::memcpy(&got,code+38,8);
    Check(got==back,"the plugin path jumps back");
    Check(stockAt==46,"the stock path follows the plugin path");
    const unsigned char jmp[]={0xFF,0x25,0,0,0,0};
    Check(std::memcmp(code+stockAt+st::kDamageSiteSize,jmp,sizeof(jmp))==0,"the stock path jumps back too");
    std::memcpy(&got,code+stockAt+st::kDamageSiteSize+6,8);
    Check(got==back,"to the same address");
    Check(code[st::kDamageStubSize]==0xCC,"nothing written past the stub");
}

void ResultScreenStubs() {
    constexpr st::ResultColours c=st::MakeResultColours();
    for(int k=0;k<2;++k)
        Check(c.rgba[k][0]==st::kPlates[k].r && c.rgba[k][1]==st::kPlates[k].g && c.rgba[k][2]==st::kPlates[k].b
              && c.rgba[k][3]==1.0f,"result screen colour matches plate, opaque");
    unsigned char stock[st::kMostSiteBytes];
    struct NameCase { std::size_t site; std::int32_t disp; };
    for(const NameCase tc:{NameCase{st::kResultWeaponNameSite,st::kResultNameFallbackDisp},
                           NameCase{st::kResultArmorNameSite,st::kResultNameFallbackDisp},
                           NameCase{st::kResultNotifyNameSite,st::kResultNotifyNameFallbackDisp}}) {
        const st::Site* s=st::FindPrint(tc.site);
        Check(s && st::Decode(s->hex,stock,sizeof(stock))==st::kResultSiteSize,"result name site is 8 bytes");
        unsigned char code[128];
        std::memset(code,0xCC,sizeof(code));
        const std::uint64_t n4=0x1111222233334444ull,n5=0x5555666677778888ull,back=0x0102030405060708ull;
        Check(st::BuildResultNameStub(code,st::kResultNameStubSize-1,stock,n4,n5,back,tc.disp)==0,"short name stub buffer rejected");
        const std::size_t n=st::BuildResultNameStub(code,sizeof(code),stock,n4,n5,back,tc.disp);
        Check(n==st::kResultNameStubSize,"result name stub exact size");
        Check(code[3]==0x72 && static_cast<std::size_t>(5+code[4])==st::kResultNameStockAt,"jb lands on stock mov rdx");
        Check(code[5]==0x74 && static_cast<std::size_t>(7+code[6])==st::kResultNameC4At,"je lands on class 4 path");
        Check(code[10]==0x75 && static_cast<std::size_t>(12+code[11])==st::kResultNameFbAt,"jne lands on fallback");
        std::uint64_t got;
        std::memcpy(&got,code+st::kResultNameHead+2,8);
        Check(got==n5,"class 5 name pointer address");
        std::memcpy(&got,code+st::kResultNameC4At+2,8);
        Check(got==n4,"class 4 name pointer address");
        std::int32_t gotDisp=0;
        std::memcpy(&gotDisp,code+st::kResultNameFbAt+3,4);
        Check(gotDisp==tc.disp,"name fallback rbp disp matches site");
        Check(std::memcmp(code+st::kResultNameStockAt,stock,st::kResultSiteSize)==0,"stock bytes preserved in name stub");
        Check(code[st::kResultNameStubSize]==0xCC,"nothing written past result name stub");
    }
    struct ColCase { std::size_t site; std::int32_t disp; };
    for(const ColCase tc:{ColCase{st::kResultColourSite,st::kResultColourFallbackDisp},
                          ColCase{st::kResultNotifyColourSite,st::kResultNotifyColourFallbackDisp}}) {
        const st::Site* cs=st::FindPrint(tc.site);
        Check(cs && st::Decode(cs->hex,stock,sizeof(stock))==st::kResultSiteSize,"result colour site is 8 bytes");
        unsigned char colCode[128];
        std::memset(colCode,0xCC,sizeof(colCode));
        const std::uint64_t c4=0x1122334455667788ull,c5=0x8877665544332211ull,back=0x0102030405060708ull;
        Check(st::BuildResultColourStub(colCode,st::kResultColStubSize-1,stock,c4,c5,back,tc.disp)==0,"short colour stub buffer rejected");
        const std::size_t cn=st::BuildResultColourStub(colCode,sizeof(colCode),stock,c4,c5,back,tc.disp);
        Check(cn==st::kResultColStubSize,"result colour stub exact size");
        Check(colCode[4]==0x72 && static_cast<std::size_t>(6+colCode[5])==st::kResultColStockAt,"jb lands on stock movups");
        Check(colCode[6]==0x74 && static_cast<std::size_t>(8+colCode[7])==st::kResultColC4At,"je lands on class 4 colour");
        Check(colCode[12]==0x75 && static_cast<std::size_t>(14+colCode[13])==st::kResultColFbAt,"jne lands on colour fallback");
        std::uint64_t got;
        std::memcpy(&got,colCode+st::kResultColHead+2,8);
        Check(got==c5,"class 5 colour address");
        std::memcpy(&got,colCode+st::kResultColC4At+2,8);
        Check(got==c4,"class 4 colour address");
        std::int32_t gotDisp=0;
        std::memcpy(&gotDisp,colCode+st::kResultColFbAt+3,4);
        Check(gotDisp==tc.disp,"colour fallback rbp disp matches site");
        Check(std::memcmp(colCode+st::kResultColStockAt,stock,st::kResultSiteSize)==0,"stock bytes preserved in colour stub");
        Check(colCode[st::kResultColStubSize]==0xCC,"nothing written past result colour stub");
    }
}

void Sites() {
    for(const st::Site& s:st::kPrints) {
        unsigned char b[st::kMostSiteBytes];
        Check(st::Decode(s.hex,b,sizeof(b))>0,s.what);
    }
    unsigned char b[4];
    Check(st::Decode("4883 ec",b,sizeof(b))==3 && b[0]==0x48 && b[1]==0x83 && b[2]==0xEC,"spaces between bytes are skipped");
    Check(st::Decode("488",b,sizeof(b))==0,"an odd digit is malformed");
    Check(st::Decode("48XY",b,sizeof(b))==0,"a non-hex digit is malformed");
    Check(st::Decode("4848484848",b,sizeof(b))==0,"too long for the buffer");
    Check(st::FindPrint(0x550A20) && !st::FindPrint(0x1234),"FindPrint finds the listed only");
    // Each print the code relies on is there.
    for(std::size_t rva:{0x54FE50,0x54FF10,0x54FF39,0x5505B0,0x550654,0x550414,0x550420,0x550A20,0x12D85EC,0x804875,0x806FE0,
                         0x8073A4,0x3D450,0x81F837,0x81F844,0x81F85A,0x1B5092,0x222810,0x8D6806,0x8D6917,0x8D6960,0x8D72B3,
                         0x8D7D4C,0x8D7D5E,0x8D7ECB})
        Check(st::FindPrint(rva)!=nullptr,"a print the code checks is listed");
    // The script sites are the slot 83 call inside their prints (3 bytes in: after mov rax,[rcx]).
    for(std::size_t i=0;i<2;++i) {
        const st::Site* p=st::FindPrint(st::kScriptSites[i]-3);
        unsigned char code[st::kMostSiteBytes];
        Check(p && st::Decode(p->hex,code,sizeof(code))>=9 && std::memcmp(code+3,st::kTypeCall,st::kScriptSiteSize)==0,
              "a script site is the slot 83 call");
    }
    Check(st::kMainVtable[st::kSlotType]==0x550A20 && st::kMainVtable[1]==st::kDtor,"slot 83 the type, slot 1 the destructor");
    Check(st::kStockSize%16==0,"the plugin's part starts 16-aligned");
}
}  // namespace

int main() {
    ScriptMapping();
    Plates();
    DamageRows();
    DamageStub();
    ResultScreenStubs();
    {
        st::ResultLabel label{};
        const auto all=[](const wchar_t*){return true;};
        st::StockResultLabels labels;
        const wchar_t* saved[4]{};
        for(unsigned n=0;n<4;++n)saved[n]=labels.Copy(n,nullptr,all);
        for(unsigned n=0;n<4;++n)Check(saved[n][0]==L"RWAF"[n] && !saved[n][1],"independent fallback for every stock slot");
        wchar_t source[]=L"Ranger";
        labels.Copy(0,source,all);
        source[0]=0;
        Check(saved[0][1]==L'a' && saved[1][0]==L'W',"copied stock table survives source release");
        labels.Copy(0,source,all);
        Check(!saved[0][1],"empty next result clears previously copied name");
        wchar_t first[]=L"Driver";
        label.Set(first,L'V',all);
        first[0]=0;
        Check(label.text[0]==L'D' && label.text[6]==0,"the language table can go away after the result lookup");
        label.Set(nullptr,L'V',all);
        Check(label.text[0]==L'V' && !label.text[1],"a missing next lookup never reuses the previous label");
        const wchar_t next[]=L"Blade";
        label.Set(next,L'S',[&](const wchar_t* p){return p!=next+2;});
        Check(label.text[0]==L'S' && !label.text[1],"a partially available name is not published");
        label.Set(next,L'S',all);
        Check(label.text[0]==L'B' && label.text[5]==0,"the next result screen can supply fresh text");
    }
    Sites();
    std::printf("soldier_type_test: %d/%d checks passed\n",checks-failed,checks);
    return failed ? 1 : 0;
}
