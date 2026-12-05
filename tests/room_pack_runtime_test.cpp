// Real room_pack.cpp over a fake EDF.dll image (the signatures at their RVAs, the follow's GetInput call with its real
// rel32, HUiRoom's OnUpdate / destructor slots on fake functions): no game, EDF6Coop or room_ui.cpp.
//   (default)  a refused signature leaves everything stock; installed, a guest waiting for the host's word keeps the
//              room's frame input (OnUpdate sees ctx+8) while the follow's own GetInput answers null; not waiting, the
//              follow's GetInput is the stock answer.
//              The terrain dig data gate: not installed, 准备 not held but the room's dig channel refused (logged); installed,
//              a guest's 准备 and dig channel refused until the host's word reads with this machine's g=;
//              the verdict kept past the room screen (its missions read it), a new screen deciding again.
//   hosting    the host's side of the gate: every other member's word read for its room pack hook state (the dig state
//              bit) and its g=; one guest without the hooks, with other data, or with its word unread closes the host's
//              digging for the whole room (logged naming it), a member joining mid-mission decides it again.
//   partial    a later step failing after the room's slots and the follow's call were already hooked: the whole feature
//              refused (k= empty, every hook passing straight on), no half state.
// Link with /Gy and /OPT:REF.
#include "../src/room_pack.cpp"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace crew {
unsigned char* image=nullptr;
int logs=0;
char lastLog[512]{};
void Log(const char* format,...) noexcept {
    va_list a;
    va_start(a,format);
    vsnprintf_s(lastLog,sizeof(lastLog),_TRUNCATE,format,a);
    va_end(a);
    ++logs;
    std::printf("  log: %s\n",lastLog);
}
const packs::Pack* InstalledMissionPack(std::int64_t) noexcept { return nullptr; }
bool RoomSlotCoopStillToLoad() noexcept { return false; }
constexpr std::uint64_t kMyTerrain=0x1234ABCD5678EF00ull;
std::uint64_t TerrainDestructFingerprint() noexcept { return kMyTerrain; }
bool BuildingHooksReady() noexcept { return true; }
namespace coopattr {
// The host's word: null, not out (a guest keeps waiting); otherwise the host member publishes it.
const char* hostWord=nullptr;
// This machine hosting: the room is this machine (the host) and its guests, each with its word (null: not out yet).
bool hosting=false;
struct Guest { const char* id; bool present; const char* word; };
Guest guests[2]={{"GUEST1",false,nullptr},{"GUEST2",false,nullptr}};
void Member(EDF6CoopMemberValueFn each,void* context,const char* id,bool host,bool self,const char* word) {
    EDF6CoopMemberValue m{};
    m.memberId=id;m.isHost=host ? 1 : 0;m.isSelf=self ? 1 : 0;m.hasValue=word ? 1 : 0;m.value=word ? word : "";
    m.valueBytes=static_cast<std::uint32_t>(std::strlen(m.value));
    each(context,&m);
}
std::uint32_t EDF6COOP_MA_CALL FakeSnapshot(const char*,EDF6CoopMemberValueFn each,void* context,std::uint64_t*) {
    Member(each,context,"HOST",true,hosting,hostWord);
    if(hosting)
        for(const Guest& g:guests)
            if(g.present)Member(each,context,g.id,false,false,g.word);
    return 1;
}
Table MakeTable() {
    Table t{};
    t.size=sizeof(t);t.version=EDF6COOP_MEMBER_ATTRIBUTE_VERSION;t.snapshot=&FakeSnapshot;
    return t;
}
const Table fakeTable=MakeTable();
const Table* Api() noexcept { return &fakeTable; }
EDF6CoopRoomState Room() noexcept {
    EDF6CoopRoomState s{};
    s.size=sizeof(s);s.inRoom=1;s.memberCount=2;s.isHost=hosting ? 1 : 0;s.generation=1;
    return s;
}
}  // namespace coopattr
}  // namespace crew

namespace {
using namespace crew;
using namespace crew::roompack;
int failures=0;
void Expect(bool ok,const char* what) {
    std::printf("%s: %s\n",ok ? "ok" : "FAIL",what);
    if(!ok)++failures;
}

constexpr std::size_t kImageSize=0x20B3000;
unsigned char room[0x1000];
unsigned char status[0x200];
unsigned char mode[0x100];
void* seenInput=reinterpret_cast<void*>(1);
void* followAnswer=reinterpret_cast<void*>(1);
int updates=0,gones=0;

// The follow's call as HUiRoom::OnUpdate makes it (from inside the frame), whatever the call site now leads to.
void* CallFollowSite(unsigned char* self,void* ctx) {
    const unsigned char* const site=image+0x8FE47A;
    std::int32_t rel=0;
    std::memcpy(&rel,site+1,4);
    return reinterpret_cast<GetInputFn>(const_cast<unsigned char*>(site)+5+rel)(self,ctx);
}
std::uint64_t __fastcall FakeUpdate(unsigned char* self,void* ctx) {
    ++updates;
    std::memcpy(&seenInput,static_cast<unsigned char*>(ctx)+8,sizeof(void*));
    followAnswer=CallFollowSite(self,ctx);
    return 7;
}
void* __fastcall FakeGone(unsigned char* self,unsigned) { ++gones; return self; }

template<std::size_t N> void Put(std::size_t rva,const unsigned char (&bytes)[N]) { std::memcpy(image+rva,bytes,N); }
void PutPointer(std::size_t rva,const void* p) { std::memcpy(image+rva,&p,sizeof(p)); }
void* SlotValue(std::size_t rva) { void* p=nullptr; std::memcpy(&p,image+rva,sizeof(p)); return p; }

bool BuildImage() {
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,kImageSize,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    if(!image)return false;
    Put(kRoomFilter,kFilterSig);
    Put(kSettingFilter,kFilterSig);
    Put(kFollow,kFollowSig);
    Put(kFollowCall,kFollowCallSig);
    Put(kFollowInput,kFollowInputSig);   // its E8's real rel32 leads to 0x8DAD00
    Put(kExitYes,kExitYesSig);
    Put(kSetExitCode,kSetExitCodeSig);
    Put(kCloseScreen,kCloseScreenSig);
    Put(kTransition,kTransitionSig);
    std::memcpy(image+kCloseTransition,kCloseTransitionText,sizeof(kCloseTransitionText));
    static const unsigned char getInput[]={0x48,0x8B,0x42,0x08,0xC3};   // GetInput(room, ctx): ctx->input
    Put(kGetInput,getInput);
    PutPointer(kRoomFilterSlot,image+kRoomFilter);
    PutPointer(kSettingFilterSlot,image+kSettingFilter);
    PutPointer(kRoomUpdateSlot,reinterpret_cast<void*>(&FakeUpdate));
    PutPointer(kRoomGoneSlot,reinterpret_cast<void*>(&FakeGone));
    // The current mode: the stock game's (content 0), not a pack of ours.
    PutPointer(kGameStatus,status);
    const unsigned char* const m=mode;
    std::memcpy(status+kCurrentMode,&m,sizeof(m));
    const std::int32_t base=0x10,content=0;
    std::memcpy(mode+kModeBase,&base,4);
    std::memcpy(mode+base+kModeContent,&content,4);
    FlushInstructionCache(GetCurrentProcess(),image,kImageSize);
    return true;
}
// The host switched the room to pack 66 (the lobby read: +0x948 = 1, +0x94C = 66), or not.
void LobbySays(bool read,std::int32_t content) {
    room[kLobbyRead]=read ? 1 : 0;
    std::memcpy(room+kLobbyContent,&content,4);
}
std::uint64_t Frame(void* input) {
    alignas(16) unsigned char ctx[kCtxSize]{};
    std::memcpy(ctx+kCtxInput,&input,sizeof(input));
    seenInput=reinterpret_cast<void*>(1);followAnswer=reinterpret_cast<void*>(1);
    return reinterpret_cast<UpdateFn>(SlotValue(kRoomUpdateSlot))(room,ctx);
}
bool Mine(const char* expect) {
    char k[256];
    std::memset(k,'?',sizeof(k));
    FormatMine(k,sizeof(k));
    return !std::strcmp(k,expect);
}

void Normal() {
    unsigned char input[16]{};
    // A signature off: refused before anything is written.
    image[kFollowInput+1]^=0xFF;
    Expect(!InstallRoomPack() && std::strstr(lastLog,"REFUSED"),"a signature off: InstallRoomPack refuses (REFUSED logged)");
    Expect(SlotValue(kRoomUpdateSlot)==reinterpret_cast<void*>(&FakeUpdate) && SlotValue(kRoomGoneSlot)==reinterpret_cast<void*>(&FakeGone) &&
           SlotValue(kRoomFilterSlot)==image+kRoomFilter && SlotValue(kSettingFilterSlot)==image+kSettingFilter,"and no slot touched");
    Expect(Mine(""),"and this machine's k= is empty");
    Expect(GuestTerrainArmable() && std::strstr(lastLog,"not installed"),
           "not installed: 准备 not held for the terrain check (logged: terrain destruction off online here)");
    Expect(TerrainDestructRefusal(false)!=nullptr && TerrainDestructRefusal(true)!=nullptr,
           "not installed: the room's dig channel refused, guest and host alike (never a silent pass)");
    Expect(!ChecksRoomTerrain(),"not installed: this machine's word carries no dig state (its host closes the room's digging)");
    image[kFollowInput+1]^=0xFF;
    const unsigned char* const site=image+kFollowInputCall;
    std::int32_t rel=0;std::memcpy(&rel,site+1,4);
    Expect(site+5+rel==image+kGetInput,"the follow's call leads to GetInput 0x8DAD00 (its real rel32)");

    Expect(InstallRoomPack() && std::strstr(lastLog,"HOOK room pack=1"),"installed whole: HOOK room pack=1");
    Expect(SlotValue(kRoomUpdateSlot)!=reinterpret_cast<void*>(&FakeUpdate) && SlotValue(kRoomGoneSlot)!=reinterpret_cast<void*>(&FakeGone) &&
           SlotValue(kRoomFilterSlot)!=image+kRoomFilter && SlotValue(kSettingFilterSlot)!=image+kSettingFilter,"every slot chained");
    std::memcpy(&rel,site+1,4);
    Expect(site[0]==0xE8 && site+5+rel!=image+kGetInput,"the follow's call redirected");

    // Not switched (the lobby not read yet, then the room's own content): the stock follow and frame.
    LobbySays(false,0);
    Expect(Frame(input)==7 && seenInput==input && followAnswer==input,"lobby not read: the frame and the follow both get the input");
    LobbySays(true,0);
    Expect(Frame(input)==7 && seenInput==input && followAnswer==input,"the room's own content: the stock follow");

    // The host switched to pack 66 and its word is not read: the follow held, nothing else of the frame.
    LobbySays(true,66);
    for(int i=0;i<3;++i) {
        const std::uint64_t r=Frame(input);
        Expect(r==7 && seenInput==input,"waiting for the host's word: the room's frame keeps its input (stock buttons, Leave, EDF6Coop)");
        Expect(followAnswer==nullptr,"waiting for the host's word: the follow's own GetInput answers null (no switch)");
    }
    // The host's word never arriving holds nothing but the follow: back to the room's own content, the follow is stock.
    LobbySays(true,0);
    Expect(Frame(input)==7 && seenInput==input && followAnswer==input,"the host switched back: the stock follow again");
    // The terrain dig data: the host's word not out yet, a guest's 准备 and its dig channel refused, the host's channel not.
    Expect(!GuestTerrainArmable() && std::strstr(lastLog,"not read yet"),"the host's word not read: the guest's 准备 refused (logged)");
    Expect(TerrainDestructRefusal(false)!=nullptr,"the host's word not read: a guest's dig channel refused (the host's: Hosting)");
    // Another machine's dig data in the word: refused (the room's exit after the frame is the game's own code, not run
    // here: the screen is destroyed before another frame).
    char text[hostcfg::kWordMost]{},other[hostcfg::kWordMost]{};
    hostcfg::Word w;
    strcpy_s(w.version,"0.8.0");
    w.terrain=kMyTerrain^1;
    Expect(hostcfg::FormatWord(w,other,sizeof(other)),"the host's word with another machine's g=");
    w.terrain=kMyTerrain;
    Expect(hostcfg::FormatWord(w,text,sizeof(text)),"the host's word with this machine's g=");
    coopattr::hostWord=other;
    Expect(!GuestTerrainArmable() && std::strstr(lastLog,"not this machine's"),"the host's g= another machine's: 准备 refused (logged)");
    Expect(TerrainDestructRefusal(false)!=nullptr,"the host's g= another machine's: the dig channel refused");
    coopattr::hostWord=text;
    Expect(!GuestTerrainArmable() && TerrainDestructRefusal(false)!=nullptr,"refused stays refused for this room screen");
    reinterpret_cast<GoneFn>(SlotValue(kRoomGoneSlot))(room,1);
    Frame(input);   // a new room screen (at the same address): decided again, the host's word read
    Expect(GuestTerrainArmable() && TerrainDestructRefusal(false)==nullptr,"the host's g= this machine's: 准备 and the dig channel allowed");
    // The screen destroyed: its destructor still reaches the stock one; the verdict stays for the room's missions.
    const int before=gones;
    reinterpret_cast<GoneFn>(SlotValue(kRoomGoneSlot))(room,1);
    Expect(gones==before+1,"the room's destructor chained on to the stock one");
    Expect(TerrainDestructRefusal(false)==nullptr,"the room screen gone (a mission): the verdict kept");
    // The next room screen decides again: pending (the word gone) until read.
    coopattr::hostWord=nullptr;
    LobbySays(true,0);
    Frame(input);
    Expect(TerrainDestructRefusal(false)!=nullptr && !GuestTerrainArmable(),"a new room screen: pending again until the host's word reads");
    coopattr::hostWord=text;
    reinterpret_cast<GoneFn>(SlotValue(kRoomGoneSlot))(room,1);   // and another screen, the word out by its first frame
    Frame(input);
    Expect(TerrainDestructRefusal(false)==nullptr && GuestTerrainArmable(),"read from the room's frame: ok");
    Expect(Mine(""),"installed, no pack installed here: k= is empty (FormatInstalled over none)");
    Expect(ChecksRoomTerrain(),"installed: this machine's word carries the dig state");
}

// The host's side of the gate: every other member's word read for its g= and its room pack hook state.
// A guest's word: this build's features, the dig state bit as its hooks say, its g=.
void GuestWord(char (&out)[hostcfg::kWordMost],bool hooks,std::uint64_t terrain) {
    hostcfg::Word w;
    strcpy_s(w.version,"0.8.0");
    w.features=hostcfg::kFeatures|(hooks ? hostcfg::kStateRoomDig : 0u);
    w.terrain=terrain;
    if(!hostcfg::FormatWord(w,out,sizeof(out)))out[0]=0;
}
// The host's verdict now (its 250 ms survey beat let through: no wall clock in the test).
const char* HostNow() {
    hostTerrainAt=0;
    return TerrainDestructRefusal(true);
}
void Hosting() {
    Expect(InstallRoomPack(),"installed whole");
    coopattr::hosting=true;
    char ok[hostcfg::kWordMost]{},noHooks[hostcfg::kWordMost]{},otherData[hostcfg::kWordMost]{},self[hostcfg::kWordMost]{};
    GuestWord(ok,true,kMyTerrain);
    GuestWord(noHooks,false,kMyTerrain);
    GuestWord(otherData,true,kMyTerrain^1);
    GuestWord(self,true,kMyTerrain);
    Expect(ok[0] && noHooks[0] && otherData[0],"the guests' words formatted");
    coopattr::hostWord=self;
    Expect(hostTerrainWhy.load()!=nullptr,"before any survey: closed (never open unchecked)");
    // Alone in the room: no other member to hold it.
    Expect(HostNow()==nullptr && std::strstr(lastLog,"terrain destruction on"),"hosting alone: open (logged)");
    // A guest whose word is not out yet: closed until it reads.
    coopattr::guests[0]={"GUEST1",true,nullptr};
    Expect(HostNow()!=nullptr && std::strstr(lastLog,"off for the whole room") && std::strstr(lastLog,"GUEST1") &&
           std::strstr(lastLog,"not read yet"),"a guest's word not read: the host's digging closed for the whole room (logged with the guest)");
    // The case of the decision board's item: the guest's room pack hooks not installed (no dig state in its word).
    coopattr::guests[0].word=noHooks;
    const char* const why=HostNow();
    Expect(why!=nullptr && std::strstr(why,"hooks are not installed"),"a guest without the room pack hooks: the host refuses its own digging");
    Expect(std::strstr(lastLog,"off for the whole room") && std::strstr(lastLog,"GUEST1") && std::strstr(lastLog,"hooks are not installed") &&
           std::strstr(lastLog,"state bit 0"),"and logs this room's terrain destruction off, naming the guest");
    const int logsBefore=logs;
    Expect(HostNow()==why && logs==logsBefore,"the same verdict again: not logged again");
    // Its hooks there but other dig data: closed.
    coopattr::guests[0].word=otherData;
    Expect(HostNow()!=nullptr && std::strstr(lastLog,"not the host's"),"a guest with other dig data (g=): closed (logged)");
    // A word of another build: closed.
    coopattr::guests[0].word="6;v=old";
    Expect(HostNow()!=nullptr && std::strstr(lastLog,"does not read"),"a guest's word of another build: closed (logged)");
    // Every guest right: open again.
    coopattr::guests[0].word=ok;
    Expect(HostNow()==nullptr && std::strstr(lastLog,"terrain destruction on"),"the guest's hooks and g= the host's: open (logged)");
    // A member joining mid-mission decides again: closed until its word reads right, open once it does.
    coopattr::guests[1]={"GUEST2",true,nullptr};
    Expect(HostNow()!=nullptr && std::strstr(lastLog,"GUEST2"),"a member joining mid-mission, its word not read: closed again");
    coopattr::guests[1].word=noHooks;
    Expect(HostNow()!=nullptr && std::strstr(lastLog,"GUEST2") && std::strstr(lastLog,"hooks are not installed"),
           "the joiner without the room pack hooks: stays closed for the whole room (logged)");
    coopattr::guests[1].word=ok;
    Expect(HostNow()==nullptr && std::strstr(lastLog,"(2)"),"the joiner's word right: open for the room again");
    // The joiner without hooks leaving: the rest decide.
    coopattr::guests[1].word=noHooks;
    Expect(HostNow()!=nullptr,"closed by the joiner");
    coopattr::guests[1].present=false;
    Expect(HostNow()==nullptr,"the member holding it left: open again");
    // Within the survey beat, the last verdict stands (the next survey decides).
    coopattr::guests[1]={"GUEST2",true,noHooks};
    hostTerrainAt=GetTickCount64();
    Expect(TerrainDestructRefusal(true)==nullptr,"within 250 ms of a survey: the last verdict");
    Expect(HostNow()!=nullptr,"the next survey: closed");
    // A guest machine's own verdict is not the host's survey.
    coopattr::hosting=false;
    coopattr::hostWord=ok;
    reinterpret_cast<GoneFn>(SlotValue(kRoomGoneSlot))(room,1);
    unsigned char input[16]{};
    LobbySays(true,0);
    Frame(input);
    Expect(TerrainDestructRefusal(false)==nullptr,"as a guest: its own verdict (the host's g= this machine's)");
}

void Partial() {
    unsigned char input[16]{};
    PutPointer(kSettingFilterSlot,nullptr);   // the last chain fails, after the room's slots and the follow's call
    Expect(!InstallRoomPack() && std::strstr(lastLog,"REFUSED"),"a later step failing: InstallRoomPack refuses (REFUSED logged)");
    Expect(Mine(""),"refused whole: this machine's k= is empty (no host offers it a pack of ours)");
    const unsigned char* const site=image+kFollowInputCall;
    std::int32_t rel=0;std::memcpy(&rel,site+1,4);
    Expect(site+5+rel!=image+kGetInput && SlotValue(kRoomUpdateSlot)!=reinterpret_cast<void*>(&FakeUpdate),
           "the room's OnUpdate and the follow's call were hooked before the failing step (the half state this covers)");
    LobbySays(true,66);
    Expect(Frame(input)==7 && seenInput==input && followAnswer==input,"refused whole: the hooks already written pass straight on");
}
}  // namespace

int main(int argc,char** argv) {
    if(!BuildImage()){std::puts("FAIL: the fake image");return 1;}
    const char* const which=argc>1 ? argv[1] : "normal";
    if(!std::strcmp(which,"partial"))Partial();
    else if(!std::strcmp(which,"hosting"))Hosting();
    else Normal();
    std::printf("%s: %d failure(s)\n",which,failures);
    return failures ? 1 : 0;
}
