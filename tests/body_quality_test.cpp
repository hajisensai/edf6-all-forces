// The body quality upgrade's pure part (src/body_quality_logic.h) offline: which stock presets move to which target,
// the remap table, the library check, the caves' bytes. With EDF.dll (argv[1]) also the addresses it patches and calls
// against the file: the four ragdoll quality reads, the wrapper call, the write interface's slots, the shell casing.
// cmake --build build --target body_quality_test && build\body_quality_test.exe [EDF.dll]
#include "../src/body_quality_logic.h"
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {
using namespace crew::bodyquality;
int failures=0,checks=0;
void Expect(bool ok,const char* what,unsigned v=0) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s (%#x)\n",what,v);}
}

void Presets() {
    // DEBRIS .. WELDED are the discrete ones (USE_DISCRETE_AABB_EXPANSION, clip sphere); the rest are not.
    for(unsigned i=0;i<kPresetCount;++i) {
        const bool discrete=(kStock[i].requested&kFlagDiscreteAabbExpansion)!=0;
        Expect(discrete==(i>=kDebris && i<=kWelded),"discrete expansion exactly on DEBRIS..WELDED",i);
        if(discrete)Expect(kStock[i].rangePolicy==kClipSphere,"a discrete preset clips to a sphere",i);
        Expect(kStock[i].rangePolicy==kStock[i].weldPolicy,"both policies alike in the stock library",i);
    }
    for(unsigned i=0;i<kPresetCount;++i)
        if(i!=kFullCastId)Expect(Continuity(i)<Continuity(kFullCastId),"FULL_CAST casts most",i);
    Expect(Continuity(kVehicle)==Continuity(kCharacter),"VEHICLE and CHARACTER cast alike");
    Expect((kStock[kVehicle].requested&kFlagMotionWelding)!=0 && (kStock[kCharacter].requested&kFlagMotionWelding)==0,
           "VEHICLE welds motion, CHARACTER does not");
    Expect(Continuity(kWelded)<Continuity(kVehicle),"the chassis' WELDED casts less than VEHICLE");
    Expect(Continuity(kGrenade)>Continuity(kDynamic),"GRENADE casts more than DYNAMIC");
}

void Upgrades() {
    // Ragdolls: part data quality 1 (DEBRIS) and 7+ (the vehicle wreck's), the keyframed mode's 3.
    Expect(Upgrade(kDebris,kFullCastId)==kFullCastId,"DEBRIS -> FULL_CAST");
    Expect(Upgrade(kWelded,kFullCastId)==kFullCastId,"WELDED -> FULL_CAST");
    Expect(Upgrade(kCritical,kFullCastId)==kFullCastId,"CRITICAL -> FULL_CAST");
    Expect(Upgrade(kFullCastId,kFullCastId)==kFullCastId,"FULL_CAST stays");
    // Never down, never off a static or a user quality, never to STATIC.
    Expect(Upgrade(kStatic,kFullCastId)==kStatic,"STATIC stays");
    Expect(Upgrade(kFullCastId,kVehicle)==kFullCastId,"no downgrade");
    Expect(Upgrade(kCharacter,kVehicle)==kCharacter,"as good: CHARACTER stays under VEHICLE");
    Expect(Upgrade(kCharacter,kFullCastId)==kFullCastId,"CHARACTER -> FULL_CAST");
    Expect(Upgrade(16,kFullCastId)==16,"user quality stays");
    Expect(Upgrade(0xFF,kFullCastId)==0xFF,"invalid stays");
    Expect(Upgrade(kDebris,kStatic)==kDebris,"STATIC is no target");
    Expect(Upgrade(kDebris,kPresetCount)==kDebris,"no target past the presets");
    Expect(Upgrade(kWelded,kVehicle)==kVehicle,"chassis WELDED -> VEHICLE");
    for(unsigned t=1;t<kPresetCount;++t)
        for(unsigned q=0;q<256;++q) {
            const unsigned u=Upgrade(q,t);
            Expect(u==q || u==t,"Upgrade gives q or the target",q|t<<8);
            if(q<kPresetCount)Expect(Continuity(u)>=Continuity(q),"Upgrade never casts less",q|t<<8);
        }
}

void ChassisChanges() {
    constexpr unsigned id=0x34000031;
    Expect(LiveChassis(id,id,2),"live body");
    Expect(!LiveChassis(id,id,0),"released slot");
    Expect(!LiveChassis(id,id+0x1000000u,2),"reused slot with a different generation");
    Expect(!LiveChassis(0xFFFFFFFFu,0xFFFFFFFFu,3),"invalid body");
    ChassisLedger records;
    constexpr unsigned n=2048;
    unsigned char objects[n]{};
    for(unsigned k=0;k<n;++k) {
        const auto i=(k*127u)%n;
        auto* const e=records.Track(objects+i,0x1000000u+i,kWelded,true);
        Expect(e && e->original==kWelded && !e->flipped,"track crowded roster",i);
        if(e){e->applied=kVehicle;e->flipped=(i&1u)!=0;}
    }
    for(unsigned i=0;i<n;++i) {
        auto* const e=records.Track(objects+i,0x1000000u+i,kVehicle,false);
        Expect(e && e->original==kWelded && e->flipped==((i&1u)!=0),"restore crowded roster",i);
        if(e)records.Drop(e);
        Expect(!records.Track(objects+i,0x1000000u+i,kWelded,false),"dropped record stays absent",i);
    }
    auto* e=records.Track(objects,id,kDebris,true);
    if(e){e->applied=kFullCastId;e->flipped=true;}
    e=records.Track(objects,id+0x1000000u,kFullCastId,true);
    Expect(e && e->original==kFullCastId && !e->flipped,"generation reused with matching applied quality");
    Expect(!records.Track(objects,id,kFullCastId,false),"old generation cannot be restored");
    e=records.Track(objects,id,kWelded,true);
    if(e)e->applied=kVehicle;
    Expect(!records.Track(objects+1,id,kVehicle,false),"wrapper replaced");
    e=records.Track(objects,id,kWelded,true);
    if(e)e->applied=kVehicle;
    Expect(!records.Track(objects,id,kCharacter,false),"quality changed by game");
    records.Track(objects,id,kWelded,true);
    records.Clear();
    Expect(!records.Track(objects,id,kWelded,false),"world replaced");
}

void Tables() {
    std::uint8_t t[256];
    BuildTable(t,false,kFullCastId);
    bool identity=true;
    for(unsigned q=0;q<256;++q)identity&=t[q]==q;
    Expect(identity,"off: identity");
    BuildTable(t,true,kFullCastId);
    for(unsigned q=0;q<256;++q)Expect(t[q]==Upgrade(q,kFullCastId),"on: Upgrade's",q);
    Expect(t[kDebris]==kFullCastId && t[kStatic]==kStatic && t[0xFF]==0xFF,"on: the ragdoll cases");
}

void Library() {
    for(unsigned i=0;i<kPresetCount;++i) {
        Entry e{kStock[i].supported,kStock[i].requested,kStock[i].rangePolicy,kStock[i].weldPolicy};
        Expect(IsStock(e,i),"stock entry recognised",i);
        Entry f=e;f.requested^=kFlagDiscreteAabbExpansion;
        Expect(!IsStock(f,i),"changed flags refused",i);
        f=e;f.rangePolicy=kNone;
        Expect(!IsStock(f,i),"changed policy refused",i);
    }
    Entry e{kStock[0].supported,kStock[0].requested,kStock[0].rangePolicy,kStock[0].weldPolicy};
    Expect(!IsStock(e,kPresetCount),"no preset past 13");
    Expect(kLibEntries+kEntryStride*kPresetCount<=0x20+0x30*32,"14 entries inside the library's array");
}

void Caves() {
    const std::uint64_t table=0x1122334455667788ull;
    for(const Site& s:kSites) {
        unsigned char c[kCaveSize];
        const std::size_t n=BuildCave(s,table,c);
        Expect(n<=kCaveSize && n>=StockSize(s)+17,"cave size",s.rva);
        // The read first: the same displacement, the same destination; then push rax / mov rax,imm64 / lookup / pop / ret.
        if(s.edx) {
            const unsigned char read[]={0x0F,0xB6,0x90,0xCC,0x00,0x00,0x00};
            Expect(!std::memcmp(c,read,7),"edx cave reads the quality byte",s.rva);
            Expect(c[7]==0x50 && c[8]==0x48 && c[9]==0xB8 && !std::memcmp(c+10,&table,8),"edx cave loads the table",s.rva);
            const unsigned char look[]={0x0F,0xB6,0x14,0x10,0x58,0xC3};
            Expect(n==24 && !std::memcmp(c+18,look,6),"edx cave looks up dl and returns",s.rva);
        } else {
            Expect(!std::memcmp(c,kR8Read,8),"r8 cave starts with the stock read",s.rva);
            Expect(c[8]==0x50 && c[9]==0x48 && c[10]==0xB8 && !std::memcmp(c+11,&table,8),"r8 cave loads the table",s.rva);
            const unsigned char look[]={0x46,0x0F,0xB6,0x04,0x00,0x58,0xC3};
            Expect(n==26 && !std::memcmp(c+19,look,7),"r8 cave looks up r8b and returns",s.rva);
        }
        Expect(StockSize(s)>=5,"room for the rel32 call",s.rva);
    }
}

// ---- EDF.dll as a file ----
struct Pe {
    std::vector<unsigned char> file;
    std::uint64_t imageBase=0;
    std::uint32_t timeDateStamp=0;
    struct Sec { std::uint32_t va,size,raw,rawSize; };
    std::vector<Sec> secs;
    const unsigned char* At(std::uint32_t rva,std::size_t n) const {
        for(const Sec& s:secs)
            if(rva>=s.va && rva+n<=s.va+s.rawSize && s.raw+(rva-s.va)+n<=file.size())return file.data()+s.raw+(rva-s.va);
        return nullptr;
    }
};
bool Load(const char* path,Pe& pe) {
    FILE* f=nullptr;
    if(fopen_s(&f,path,"rb") || !f)return false;
    std::fseek(f,0,SEEK_END);
    const long size=std::ftell(f);
    std::fseek(f,0,SEEK_SET);
    pe.file.resize(size>0 ? static_cast<std::size_t>(size) : 0);
    const bool read=size>0 && std::fread(pe.file.data(),1,pe.file.size(),f)==pe.file.size();
    std::fclose(f);
    if(!read || pe.file.size()<0x400)return false;
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(pe.file.data());
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE || static_cast<std::size_t>(dos->e_lfanew)+sizeof(IMAGE_NT_HEADERS64)>pe.file.size())return false;
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(pe.file.data()+dos->e_lfanew);
    if(nt->Signature!=IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic!=IMAGE_NT_OPTIONAL_HDR64_MAGIC)return false;
    pe.imageBase=nt->OptionalHeader.ImageBase;
    pe.timeDateStamp=nt->FileHeader.TimeDateStamp;
    const auto* sec=IMAGE_FIRST_SECTION(nt);
    for(unsigned i=0;i<nt->FileHeader.NumberOfSections;++i)
        pe.secs.push_back({sec[i].VirtualAddress,sec[i].Misc.VirtualSize,sec[i].PointerToRawData,sec[i].SizeOfRawData});
    return true;
}
std::int32_t Rel(const unsigned char* b) { std::int32_t v; std::memcpy(&v,b,4); return v; }

void Native(const Pe& pe) {
    Expect(pe.timeDateStamp==0x678CCB46u,"the supported EDF.dll",pe.timeDateStamp);
    for(const Site& s:kSites) {
        const unsigned char* b=pe.At(s.rva,StockSize(s));
        Expect(b && !std::memcmp(b,StockBytes(s),StockSize(s)),"ragdoll quality read at the site",s.rva);
        // Each read feeds the write interface's setBodyQuality: r8 sites call [vtbl+0x128] within the next few bytes.
        if(!s.edx) {
            const unsigned char* after=pe.At(s.rva+8,24);
            bool calls=false;
            for(int i=0;after && i+6<=24;++i)calls|=after[i]==0xFF && (after[i+1]&0xF8)==0x90 && Rel(after+i+2)==0x128;
            Expect(calls,"r8 site followed by call [reg+0x128]",s.rva);
        }
    }
    const unsigned char* call=pe.At(kWrapperCall,5);
    Expect(call && call[0]==0xE8 && kWrapperCall+5+Rel(call+1)==kWrapperSetQuality,"0x6ED585 calls SetQuality 0x6ED2D0");
    const unsigned char* wrap=pe.At(kWrapperSetQuality+0xB,4);   // 0x6ED2DB movzx r8d,dl: the wrapper takes dl only
    Expect(wrap && wrap[0]==0x44 && wrap[1]==0x0F && wrap[2]==0xB6 && wrap[3]==0xC2,"0x6ED2D0 reads dl only");
    const std::size_t slots[]={kSlotSetQuality,kSlotAddFlags,kSlotClearFlags};
    const unsigned fns[]={kSetQualityFn,kAddFlagsFn,kClearFlagsFn};
    for(int i=0;i<3;++i) {
        const unsigned char* v=pe.At(static_cast<std::uint32_t>(kIfaceVtable+slots[i]*8),8);
        std::uint64_t va=0;
        if(v)std::memcpy(&va,v,8);
        Expect(v && va-pe.imageBase==fns[i],"write interface slot",static_cast<unsigned>(slots[i]));
    }
    const unsigned char liveBody[]={0x8B,0xC2,0x25,0xFF,0xFF,0xFF,0,0x3D,0xFF,0xFF,0xFF,0,0x74,0x23,
        0x3B,0x41,0x20,0x73,0x1E,0x4C,0x69,0xC0,0xB0,0,0,0,0x4C,0x03,0x41,0x18,0x41,0xF6,0x40,0x54,3,0x74,
        0x0C,0x41,0x39,0x50,0x50,0x75,6};
    const auto* live=pe.At(0xDAC200,sizeof liveBody);
    Expect(live && !std::memcmp(live,liveBody,sizeof liveBody),"native validity checks index, flags and generation");
    // setBodyQuality writes body+0x89 (cmp/mov byte [rsi+0x89],dil at 0xE512FC / 0xE51305).
    const unsigned char* q=pe.At(0xE51305,7);
    const unsigned char movQ[]={0x40,0x88,0xBE,0x89,0x00,0x00,0x00};
    Expect(q && !std::memcmp(q,movQ,7),"setBodyQuality writes body+0x89");
    // add / clear flags: or / and-not into body+0x54.
    const unsigned char* add=pe.At(0xE4EE1A,5);
    const unsigned char orFlags[]={0x0B,0xD3,0x89,0x51,0x54};
    Expect(add && !std::memcmp(add,orFlags,5),"slot 43 ORs body flags");
    const unsigned char* clr=pe.At(0xE4ED16,7);
    const unsigned char andNot[]={0xF7,0xD3,0x23,0xD8,0x89,0x59,0x54};
    Expect(clr && !std::memcmp(clr,andNot,7),"slot 44 clears body flags");
    // The 0x2C5560 body (DEBRIS at 0x2C58BE) is ShellCase_RB's: lea rax,[vtable] at 0x2C559D.
    const unsigned char* lea=pe.At(kShellCaseVtableLea,7);
    Expect(lea && lea[0]==0x48 && lea[1]==0x8D && lea[2]==0x05 && kShellCaseVtableLea+7+Rel(lea+3)==kShellCaseVtable,
           "0x2C5560 builds ShellCase_RB");
    const unsigned char* debris=pe.At(0x2C58BE,15);
    const unsigned char shell[]={0x41,0xB0,0x01,0x8B,0x92,0xF0,0x00,0x00,0x00,0xFF,0x90,0x28,0x01,0x00,0x00};
    Expect(debris && !std::memcmp(debris,shell,15),"the shell casing set to DEBRIS through slot 37");
    // The library pointer: 0xDA2020 stores the library at world+0x930 (mov [rbx+0x930],rax).
    const unsigned char* fn=pe.At(0xDA2700,0x60);
    const unsigned char store[]={0x48,0x89,0x83,0x30,0x09,0x00,0x00};
    bool stores=false;
    for(int i=0;fn && i+7<=0x60;++i)stores|=!std::memcmp(fn+i,store,7);
    Expect(stores,"the world keeps its quality library at +0x930");
}
}  // namespace

int main(int argc,char** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    Presets();
    Upgrades();
    ChassisChanges();
    Tables();
    Library();
    Caves();
    if(argc<2 || !argv[1][0] || GetFileAttributesA(argv[1])==INVALID_FILE_ATTRIBUTES) {
        std::printf("%s: %d checks, %d failed; SKIP: the EDF.dll checks need EDF.dll\n",failures ? "FAIL" : "ok",checks,failures);
        return failures ? 1 : 77;
    }
    Pe pe;
    Expect(Load(argv[1],pe),"EDF.dll read");
    if(!pe.secs.empty())Native(pe);
    std::printf("%s: %d checks, %d failed\n",failures ? "FAIL" : "ok",checks,failures);
    return failures ? 1 : 0;
}
