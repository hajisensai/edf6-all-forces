// Real room_ui.cpp frames of the HQ and of the room over fake screens: 整备 is opened on each from its first frame and again
// whenever its input comes back, the screen never has its own input under it (nothing of the stock menu can be pressed or
// seen), each screen apart, and no setting gives the stock menu back but the plugin's own Enabled.
// No game, layouts, DLLs or input devices are loaded. Link with /Gy and /OPT:REF.
#include "../src/room_ui.cpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace crew {
unsigned char* image=nullptr;
Config testConfig{};
const Config& Cfg() noexcept { return testConfig; }
void Log(const char*,...) noexcept {}
volatile bool unexpected=true;
bool packAsked=false,armoryInstalled=true,armoryOpen=false,homeHq=false,homeRoom=false,shareIdle=false,memberOpens=true;
int opens=0,openTab=-1,openAsk=-1,memberRefusals=0,syncTicks=0;
bool openWaiting=false;
const char* memberAsk=nullptr;
char memberOpened[16]{};
int previewHides=0,syncLeaves=0;
__declspec(noinline) void Unexpected(const char* who) noexcept {
    std::printf("FAIL: %s is not this fixture's\n",who);
    if(unexpected)std::abort();
}
#define UnexpectedRoomDependency() Unexpected(__FUNCTION__)
void PvpRoomTick() noexcept {}
void RoomPvpTick() noexcept {}
roompvp::View RoomPvpView() noexcept {UnexpectedRoomDependency();return {};}
void RoomPvpChange(const roompvp::Action&) noexcept {UnexpectedRoomDependency();}
void RoomPvpSummary(wchar_t*,std::size_t) noexcept {UnexpectedRoomDependency();}
bool RoomPvpWaitingLine(wchar_t*,std::size_t) noexcept {UnexpectedRoomDependency();return false;}
void Outfit41RoomTick() noexcept {}
void KeyConfigTick() noexcept {}
void Edf5OnlineRoomTick() noexcept {}
void HostSettingsRoomTick() noexcept {}
int HostSettingsLines(roomsync::SyncLine*,int) noexcept {UnexpectedRoomDependency();return 0;}
const wchar_t* ConfigPath() noexcept {return L".\\no-such-room-home.ini";}
void UseTextLanguage() noexcept {}
bool PackSwitchAsked() noexcept {return packAsked;}
bool MapHoldsKeys() noexcept {return true;}   // no key of this machine is read
int SupportCallCount() noexcept {return 0;}
const wchar_t* SupportCallName(int) noexcept {UnexpectedRoomDependency();return nullptr;}
int SupportCallSeats(int) noexcept {UnexpectedRoomDependency();return 0;}
const wchar_t* SupportCallKey(int) noexcept {UnexpectedRoomDependency();return nullptr;}
bool SaveSupportLoadouts(const LoadoutSave*,int,int*,wchar_t*,std::size_t) noexcept {UnexpectedRoomDependency();return false;}
bool StartVariantGeneration(wchar_t*,std::size_t) noexcept {UnexpectedRoomDependency();return false;}
GenerateStatus VariantGenerationStatus() noexcept {UnexpectedRoomDependency();return GenerateStatus{};}
bool OnlineHostOnly() noexcept {return false;}
const SupportConfig& SupportCfg() noexcept {UnexpectedRoomDependency();static SupportConfig value{};return value;}
namespace roomshare {
bool InstallRoomShare() noexcept {return true;}
void RoomShareTick(bool idle) noexcept {shareIdle=idle;}
}
namespace roomnative {
bool InstallRoomNative() noexcept {return true;}
bool NativeReady(const unsigned char*) noexcept {return false;}
bool OpenNativeMember(unsigned char*,const char* id) noexcept {strcpy_s(memberOpened,id);return memberOpens;}
}
namespace roompreview {
bool InstallPreviewHooks() noexcept {UnexpectedRoomDependency();return false;}
void ShowPreview(const PreviewSpec&) noexcept {UnexpectedRoomDependency();}
void HidePreview() noexcept {++previewHides;}
void ShowSquad(const SquadSpec&) noexcept {UnexpectedRoomDependency();}
void HideSquad() noexcept {}
void TickPreview(bool) noexcept {}
void SetViewPlacement(const ViewRect&,const ViewCamera&) noexcept {UnexpectedRoomDependency();}
void ClearViewPlacement() noexcept {}
float ScreenAspectNow() noexcept {UnexpectedRoomDependency();return 16.f/9.f;}
}
// 整备 (armory.cpp): open until told otherwise, its input claim while open.
namespace armoryui {
bool Install() noexcept {UnexpectedRoomDependency();return false;}
bool Installed() noexcept {return armoryInstalled;}
void Open(unsigned char*,Where,const roommenu::Menu*,roommenu::IniRead,void*,bool,int tab,bool waiting,bool) noexcept {
    ++opens;openTab=tab;openWaiting=waiting;armoryOpen=true;
}
void SetHome(bool hq,bool room) noexcept {homeHq=hq;homeRoom=room;}
bool Home(bool room) noexcept {return room ? homeRoom : homeHq;}
int LastTab() noexcept {return 3;}
bool Busy() noexcept {return armoryOpen;}
void AskOpen(int tab) noexcept {openAsk=tab;}
void ButtonRefused(const wchar_t*) noexcept {UnexpectedRoomDependency();}
bool IsOpen() noexcept {return armoryOpen;}
bool Frame(unsigned char*,bool,bool) noexcept {return armoryOpen;}
bool PreviewWanted(roompreview::PreviewSpec*,roompreview::ViewRect*,roompreview::ViewCamera*,bool*,roompreview::SquadSpec*) noexcept {return false;}
bool TakeMapRequest() noexcept {return false;}
const wchar_t* TakeButtonRequest() noexcept {return nullptr;}
const char* TakeMemberRequest() noexcept {const char* id=memberAsk;memberAsk=nullptr;return id;}
void MemberRefused() noexcept {++memberRefusals;}
void MapPressed(bool) noexcept {UnexpectedRoomDependency();}
int TakeOpenAsk() noexcept {const int tab=openAsk;openAsk=-1;return tab;}
void Forget() noexcept {armoryOpen=false;}
void ScreenGone(unsigned char*) noexcept {armoryOpen=false;}
}
namespace worldmapui {
bool CopyStripped(const unsigned char* ctx,unsigned char* out,unsigned strip) noexcept {
    const unsigned char* const in=*reinterpret_cast<const unsigned char* const*>(ctx+8);
    if(!in)return false;
    out[0]=strip==0xFFFFFFFFu ? 0 : in[0];
    return true;
}
}
// The native dialogs (room_dialog.cpp): not ready here, so the menu keeps its overlay path this fixture drives; with no
// dialog open, closing / forgetting one is a no-op.
namespace nativedialog {
bool InstallNativeDialog() noexcept {UnexpectedRoomDependency();return false;}
bool NativeDialogReady() noexcept {return false;}
bool DescriptionDialogReady() noexcept {return false;}
int FocusedButton(const Handle&) noexcept {return -1;}
bool OpenDialog(const wchar_t*,const Button*,int,int,Handle*) noexcept {UnexpectedRoomDependency();return false;}
bool DialogAlive(const Handle&) noexcept {UnexpectedRoomDependency();return false;}
bool TakePicked(Handle&,std::uint64_t*) noexcept {UnexpectedRoomDependency();return false;}
void RequestCloseDialogs() noexcept {}
void CloseDialog(Handle& h) noexcept {h=Handle{};}
void ForgetDialog(Handle& h) noexcept {h=Handle{};}
}
namespace roomsync {
void TickRoomSync() noexcept {++syncTicks;}
void SetRoomArmed(bool) noexcept {}
void LeaveRoomSync() noexcept {++syncLeaves;}
int RoomSyncLines(SyncLine*,int) noexcept {UnexpectedRoomDependency();return 0;}
void ForgetRoomList() noexcept {}
}
}

namespace {
using namespace crew;
using namespace crew::roomui;
int checks=0,failures=0;
void Check(bool good,const char* why) {
    ++checks;
    if(!good){++failures;std::printf("FAIL: %s\n",why);}
}

std::uint64_t RoomFrame(Screen& screen,unsigned char* self,void* ctx) { return Frame(screen,self,ctx); }
// A screen: its ctx (+8 its input), and what its own update was given.
struct Page {
    alignas(16) unsigned char self[0x100]{};
    alignas(16) unsigned char ctx[kCtxSize]{};
    unsigned char input[16]{};
};
int updates=0;
void* lastCtx=nullptr;
void* lastInput=nullptr;
unsigned char lastKeys=0;
std::uint64_t __fastcall Update(unsigned char*,void* ctx) {
    ++updates;lastCtx=ctx;
    std::memcpy(&lastInput,static_cast<unsigned char*>(ctx)+kCtxInput,sizeof(lastInput));
    lastKeys=lastInput ? *static_cast<unsigned char*>(lastInput) : 0;
    return 7;
}
void* __fastcall Gone(unsigned char* self,unsigned) { return self; }
void* __fastcall GetInputStub(void*,void* ctx) {
    void* in=nullptr;
    std::memcpy(&in,static_cast<unsigned char*>(ctx)+kCtxInput,sizeof(in));
    return in;
}
void Input(Page& p,bool on) {
    void* const in=on ? p.input : nullptr;
    p.input[0]=0x55;   // keys held
    std::memcpy(p.ctx+kCtxInput,&in,sizeof(in));
}
void Reset() {
    for(Screen* s:{&screens[0],&screens[1]}){s->next=&Update;s->gone=&Gone;s->ok=true;}
    st=State{};followed.store(nullptr);followedGone.store(false);autoTried.store(nullptr);ClearRetired(track);
    testConfig=Config{};
    packAsked=armoryOpen=homeHq=homeRoom=shareIdle=openWaiting=false;armoryInstalled=memberOpens=true;
    opens=updates=memberRefusals=syncTicks=0;openTab=openAsk=-1;memberAsk=nullptr;memberOpened[0]=0;
    PublishHome();
}
void EveryWayIn() {
    for(int which:{0,1}) {
        Reset();
        Screen& screen=screens[which];
        Page p;
        Check(homeHq && homeRoom,"the picture of both before the first frame (a draw ahead of it shows nothing stock)");
        Input(p,false);
        Check(RoomFrame(screen,p.self,p.ctx)==7 && opens==1 && openWaiting && openTab==-1,"the first frame opens 整备, the input not there yet");
        Check(lastCtx!=p.ctx && !lastInput,"the screen's update never has its own input");
        Input(p,true);
        RoomFrame(screen,p.self,p.ctx);
        Check(opens==1 && !lastInput && updates==2 && shareIdle==Foreground(),"with its input: 整备 stays, the stock menu gets no key");
        armoryOpen=false;                      // the mission select went some way other than back to 整备
        Input(p,false);RoomFrame(screen,p.self,p.ctx);
        Check(opens==1 && !lastInput,"covered by a sub-screen: not opened over it");
        Input(p,true);RoomFrame(screen,p.self,p.ctx);
        Check(opens==2 && openTab==3 && !lastInput,"the input back: 整备 again, where it was, in that very frame");
        resetAsked.store(true);armoryOpen=false;   // a mission started; the room object outlived it
        RoomFrame(screen,p.self,p.ctx);
        Check(opens==3 && !lastInput,"back from a mission on the same object");
        // the same object kept through a mission, its input not back yet: nothing stock is drawn, so 整备 must be there
        Input(p,false);RoomFrame(screen,p.self,p.ctx);
        resetAsked.store(true);
        RoomFrame(screen,p.self,p.ctx);
        Check(opens==4 && openWaiting && !lastInput,"a kept screen without its input after a mission: 整备 opened, waiting (never an empty screen)");
        // that object destroyed, another at its address
        (which ? HqGoneHook : RoomGoneHook)(p.self,1);
        Input(p,false);RoomFrame(screen,p.self,p.ctx);
        Check(opens==5 && openWaiting && !lastInput,"a new screen at a dead one's address is opened on from its first frame");
        // the next screen while the old one finishes
        Page next;Input(next,true);
        armoryOpen=false;RoomFrame(screen,next.self,next.ctx);
        Check(opens==6 && !lastInput,"the next screen");
        Input(p,true);
        const int before=updates;
        Check(RoomFrame(screen,p.self,p.ctx)==7 && updates==before+1 && opens==6 && !lastInput,
              "the replaced one finishing: its update runs without input (its buttons are not seen), nothing opened");
        testConfig.enabled=false;
        RoomFrame(screen,p.self,p.ctx);
        Check(lastCtx==p.ctx,"the plugin off: the replaced one with its own input");
    }
}
void PackSwitch() {
    Reset();
    Page p;Input(p,true);
    RoomFrame(screens[1],p.self,p.ctx);
    packAsked=true;armoryOpen=false;
    RoomFrame(screens[1],p.self,p.ctx);
    Check(opens==1 && lastInput && lastInput!=p.input && lastKeys==0,"a pack switch: the HQ has its input, with no key in it");
}
void Apart() {
    Reset();
    screens[0].ok=false;                       // the room's update could not be chained
    Page p;Input(p,true);
    RoomFrame(screens[1],p.self,p.ctx);
    Check(homeHq && !homeRoom,"the room stays the game's own, whole; the HQ is 整备");
    Reset();
    armoryInstalled=false;
    RoomFrame(screens[1],p.self,p.ctx);
    Check(!homeHq && !homeRoom && !opens && lastCtx==p.ctx,"整备 not installed: the stock screen with its own input");
}
void EnabledOff() {
    Reset();
    Page p;Input(p,true);
    RoomFrame(screens[0],p.self,p.ctx);
    Check(syncTicks==1,"the room's pre-sync ticks");
    testConfig.enabled=false;
    RoomFrame(screens[0],p.self,p.ctx);
    Check(!homeHq && !homeRoom && !armoryOpen && lastCtx==p.ctx && syncLeaves==1,"Enabled=0: the plugin off, the screen its own");
    testConfig.enabled=true;Input(p,false);opens=0;
    RoomFrame(screens[0],p.self,p.ctx);
    Check(opens==1 && openWaiting,"on again without the input: 整备 is there");
}
void Member() {
    Reset();
    Page p;Input(p,true);
    memberAsk="id7";
    RoomFrame(screens[0],p.self,p.ctx);
    Check(!std::strcmp(memberOpened,"id7") && !memberRefusals,"a member's own menu opened after the room's update");
    memberAsk="id8";memberOpens=false;
    RoomFrame(screens[0],p.self,p.ctx);
    Check(memberRefusals==1,"not opened: said");
    Input(p,false);memberAsk="id9";
    RoomFrame(screens[0],p.self,p.ctx);
    Check(!std::strcmp(memberOpened,"id8") && memberAsk,"something of the game's over the room: kept until it is gone");
}
}

int main() {
    using namespace crew;
    std::setvbuf(stdout,nullptr,_IONBF,0);   // an abort keeps what was said before it
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1810000,MEM_COMMIT|MEM_RESERVE,PAGE_EXECUTE_READWRITE));
    if(!image){std::puts("FAIL: image allocation");return 2;}
    unsigned char jump[12]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    void* const to=reinterpret_cast<void*>(&GetInputStub);
    std::memcpy(jump+2,&to,sizeof(to));
    std::memcpy(image+kGetInput,jump,sizeof(jump));
    EveryWayIn();PackSwitch();Apart();syncLeaves=0;EnabledOff();Member();
    VirtualFree(image,0,MEM_RELEASE);image=nullptr;
    std::printf("room home runtime: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
