// EDF6Autopilot: a test-only plugin (never shipped: tools/installer.py PLUGINS does not list it, CMake builds it as a
// MODULE into build/tools) that lets tests/autopilot/drive.py play the game in the background, for measurements
// (the user, 2026-10-07: "use code, or let it run in the background"; no keys sent to the desktop, no focus taken):
//  - EDF.dll reads the keyboard with GetKeyboardState / GetKeyState and checks GetForegroundWindow; those three imports
//    are pointed here: the game window counts as the foreground one, and only the keys listed in <dll>.keys (hex
//    virtual-key codes, written by the driver) count as held (never the desktop's: the user's typing is not the game's);
//  - the system mouse and the desktop's activation stay the user's (KeepDesktop, KeepWindowInactive): the game's cursor is a virtual
//    one, its window is made off screen and never activates;
//  - every second, and when the keys change, a row in <dll>.log: the game's committed memory (and its peak), its RAM,
//    and the machine's free RAM and commit, so a mission's load shows as a curve;
//  - commands in <dll>.cmd (one at a time, cleared once run): "mem", "quit" (the game's own ExitApp way), "crash av|abort|
//    terminate [game]" (a crash on purpose: EDF6VehicleCrew's crash dump checked in the real game), and, written
//    before the launch, "mission <row|RM015|M001|range> [difficulty 0-4] [hq]": straight into that offline mission, no menu
//    (with "hq": that pack's mode and row made current and the HQ menu shown instead, for its pictures)
//    ("range": the test range's own mission pack, row 0 of the offline mode whose content id is the TestRangeContent
//    the installer wrote into the EDF6VehicleCrew.ini next to this DLL; RM015 is the stock mission again). The
//    menus are MAINSCRIPT.AS's routines, each run by name through createCoRoutine(const string &in) (0x12946F0, registered at
//    0x129463E; 0x1294B00 is the (string, any@) overload); its leftover
//    Debug_StartOffline() skips the logo, title, Epic login and slot choice, and the first HQMain() becomes
//    PlayMission_Offline() with the mission row / difficulty set (GS+0x48 / +0x4C, GS = *(EDF+0x20B2890)); for "range"
//    the mode is switched first the way the script's SetMode(int) does it (EnterRangeMode).
//  - "cycle N [STAY] [reboot|retry]" (with the mission, or once in it): withdraw from the mission STAY seconds (default 20)
//    after it runs, the pause menu's way, and enter the same mission again, N times in one launch (CYCLE rows; for
//    the Havok worker reset on the way out: docs/re/mission-cycle-re.md).
//    Each entry and way out also logs MEMMAP / HEAPS (where the commit sits); "probe heap N" adds the live allocations
//    born since the Nth way out, by call path (heap_probe.cpp; mem-3, docs/re/memloop-re.md).
//  - "next <row|RM015|M001|range|...> [difficulty] [reboot]" (once in a mission): leave it at once, the cycle's way, and
//    enter the mission named instead (tools/perfrun.py's legs: several scenarios in one launch). Back in through
//    HQMain the "mission" way (or ReBoot with "reboot"): the pack's mode switched when it is another one (SetMode), the
//    row and difficulty set; then "NEXT k entered".
//  - "running" (with the mission): one "RUNNING: the mission runs (row, difficulty, mode, content id)" row once the
//    first mission runs (its loading over), as "NEXT k entered" for the later ones.
//    All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "key_hold.h"
#include "run_token.h"
#include "probe_args.h"

#include <Windows.h>
#include <psapi.h>
#include <intrin.h>
#include <cstdio>
#include <charconv>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
#pragma warning(push)
#pragma warning(disable:4201)
#include "PluginAPI.h"
#pragma warning(pop)
#include "edf/memory.h"
#include "edf/patch.h"
#include "edf/layout.h"
#include "../../src/game_message.h"
#include "airdrop_probe.h"
#include "building_probe.h"
#include "wdenergy_probe.h"
#include "hector_probe.h"
#include "plasma_probe.h"
#include "players_probe.h"
#include "umbra_probe.h"
#include "voxel_probe.h"
#include "heap_probe.h"
#include "audio_mute.h"
#include "physics_probe.h"
#include "mushroom_probe.h"

namespace {
HMODULE self=nullptr;
wchar_t keysPath[MAX_PATH]{},logPath[MAX_PATH]{},cmdPath[MAX_PATH]{};
// What the autopilot holds: codes 0x00-0xFF are virtual keys, 0x100 + n the virtual pad's button bit n (XInput
// wButtons), 0x110 / 0x111 its left / right trigger (kPadLeftTrigger, kPadRightTrigger), 0x112-0x115 its left stick all
// the way up / down / right / left, 0x116-0x119 its right stick (the look) half way up / down / right / left.
constexpr int kKeyCodes=0x100,kPadBase=0x100,kPadLeftTrigger=0x110,kPadRightTrigger=0x111,kStickUp=0x112,kStickDown=0x113,
              kStickRight=0x114,kStickLeft=0x115,kLookUp=0x116,kLookDown=0x117,kLookRight=0x118,kLookLeft=0x119,
              kInputCodes=0x11A;
volatile LONG held[kInputCodes]{};
volatile HWND gameWindow=nullptr;
ULONGLONG started=0;
unsigned char* image=nullptr;

// The game's script routine starter and its exit (ExitApp 0x1183190: the may-close flag, then WM_CLOSE to its window).
constexpr std::size_t kCreateCoRoutine=0x12946F0,kGlobalState=0x20B2890,kMissionRow=0x48,kDifficulty=0x4C;
constexpr std::size_t kMayClose=0x21360B8,kGameHwnd=0x21360A8;
const unsigned char kCoRoutineSig[]={0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0xD9};
using CoRoutineFn=void*(__fastcall*)(void*,const std::wstring*);
CoRoutineFn realCoRoutine=nullptr;
volatile LONG missionRow=-1,missionDifficulty=1;
volatile LONG offlineMeasurement=0;
volatile LONG campaignProbe=0,campaignAir=0,campaignLoss=0,campaignBay=0;
volatile LONG stayInHq=0;   // "mission ... hq": the pack's mode and row made current, then the HQ menu itself (its pictures)
volatile LONG rangeContent=-1;   // "mission range": the test range's content id read from the ini (-1: not asked)

// The game's mode list: count at GS+0x30, mode pointers at GS+0x20 (0x8C4CE3 walks them). A mode's ModeList item
// (cfg = *(mode+0x10), its values at cfg + *(cfg+8)): +0x68 item 8 the online flag (0x8A2379), +0x74 item 9 the content
// id, +0x80 item 10 the type (0x8C4CA0 compares both).
constexpr std::size_t kModeArray=0x20,kModeCount=0x30,kModeCfg=0x10,kItemOnline=0x68,kItemContent=0x74,kItemType=0x80;
constexpr std::size_t kCurrentMode=0x38;   // GS+0x38: the current mode's index (-1: none), written by SetMode (0xDC4C5)
// The mode switch (GS, index): what the script's `bool SetMode(int)` (0x70FAB0) calls once modes[index] is not null.
constexpr std::size_t kSetMode=0xDC460;
// mov [rsp+8],rbx; mov [rsp+10h],rbp; mov [rsp+18h],rsi; mov [rsp+20h],rdi; push r14; sub rsp,20h;
// mov rax,[rcx+20h]; mov rbp,rcx; mov esi,edx: the modes array indexed by edx
const unsigned char kSetModeSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,
    0x89,0x7C,0x24,0x20,0x41,0x56,0x48,0x83,0xEC,0x20,0x48,0x8B,0x41,0x20,0x48,0x8B,0xE9,0x8B,0xF2};
using SetModeFn=void(__fastcall*)(void*,unsigned);

using ForegroundFn=HWND(WINAPI*)();
using KeyboardStateFn=BOOL(WINAPI*)(PBYTE);
using KeyStateFn=SHORT(WINAPI*)(int);
ForegroundFn realForeground=nullptr;
KeyboardStateFn realKeyboardState=nullptr;
KeyStateFn realKeyState=nullptr;

void Log(const char* format,...) noexcept {
    char line[autopilot::kProbeArgsMax+256];   // a whole probe command line echoed ("CMD %s", "PROBE ... (%s)")
    const int head=std::snprintf(line,sizeof(line),"[%8.1f s] ",(GetTickCount64()-started)/1000.0);
    va_list args;va_start(args,format);
    std::vsnprintf(line+head,sizeof(line)-head-2,format,args);
    va_end(args);
    strcat_s(line,"\r\n");
    const HANDLE f=CreateFileW(logPath,FILE_APPEND_DATA,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_ALWAYS,0,nullptr);
    if(f==INVALID_HANDLE_VALUE)return;
    DWORD wrote=0;WriteFile(f,line,static_cast<DWORD>(std::strlen(line)),&wrote,nullptr);CloseHandle(f);
}

BOOL CALLBACK FindGameWindow(HWND w,LPARAM) {
    DWORD pid=0;GetWindowThreadProcessId(w,&pid);
    if(pid!=GetCurrentProcessId() || !IsWindowVisible(w) || GetWindow(w,GW_OWNER))return TRUE;
    RECT r{};GetClientRect(w,&r);
    if(r.right-r.left<320)return TRUE;
    gameWindow=w;
    return FALSE;
}

// Whether the system cursor is safe from the game (KeepDesktop took SetCursorPos and GetCursorPos): only then is the
// game told it is the foreground window. A game told so moves the cursor every frame (see KeepDesktop), so without the
// cursor taken the autopilot plays without input rather than pull the user's mouse.
volatile LONG desktopSafe=0;

HWND WINAPI Foreground() {
    const HWND real=realForeground();
    DWORD pid=0;GetWindowThreadProcessId(real,&pid);
    if(pid==GetCurrentProcessId() || !gameWindow || !desktopSafe)return real;
    return gameWindow;
}

void* PatchImport(HMODULE module,const char* dll,const char* function,void* hook) noexcept;

// The keyboard (and mouse buttons) the game sees: only the autopilot's held keys, never the desktop's. The game believes
// it is the foreground window (Foreground), so with the real state the user's typing and clicks elsewhere would play it.
volatile LONG crashOnGameThread=0;   // "crash av game": the next keyboard read (the game thread's, every frame) faults
volatile LONG64 keyboardReads=0;     // the game's keyboard reads so far: its frame clock for the held keys (key_hold.h)
BOOL WINAPI KeyboardState(PBYTE keys) {
    InterlockedIncrement64(&keyboardReads);
    if(crashOnGameThread && InterlockedExchange(&crashOnGameThread,0)) {
        Log("CMD crash: an access violation on the game thread %lu (inside EDF.dll's keyboard read)",GetCurrentThreadId());
        *reinterpret_cast<volatile int*>(static_cast<std::uintptr_t>(0x10))=1;
    }
    if(!keys)return FALSE;
    for(int vk=0;vk<kKeyCodes;++vk)keys[vk]=held[vk] ? 0x80 : 0;
    return TRUE;
}

// Desktop keys this stand-in kept from the plugins (down on the desktop, not held by the autopilot), by key: said once
// a key (the user, 2026-10-14: "桌面键盘漏进后台").
volatile LONG keptFromPlugin[kKeyCodes]{};
using AsyncKeyFn=SHORT(WINAPI*)(int);
const AsyncKeyFn realAsyncKey=&GetAsyncKeyState;
SHORT WINAPI KeyState(int vk) {
    const bool mine=vk>=0 && vk<kKeyCodes && held[vk];
    if(!mine && vk>=0 && vk<kKeyCodes && (realAsyncKey(vk)&0x8000) && !InterlockedExchange(&keptFromPlugin[vk],1))
        Log("BACKGROUND the desktop's key 0x%X kept from the plugins",vk);
    return mine ? static_cast<SHORT>(0x8000) : 0;
}

// The plugins read their own keys (EDF6VehicleCrew: the map's M, the damage statistics' I, ...; EDF6AutoTurret: its
// designation keys) and check the foreground window themselves, through one source each (common/edf/input_source.h):
// each is handed this file's stand-ins through its exported <Plugin>_SetInputSourceV1 once it is loaded (they load
// after this plugin), so a background run presses the plugins' keys the way it presses the game's and the desktop's
// never reach them. Not through their import slots any more: another module rewrites those after the game starts
// (measured: EDF6VehicleCrew's GetAsyncKeyState slot replaced 2.1 s in, the desktop's M, I, V and Esc then reached it).
// A plugin built before the export gets the import slots as before, checked again every second.
// V2 hands the virtual pad over too (EDF6VehicleCrew's map reads the pad through its own XInput, which the virtual pad
// above does not reach: the user's real pad did instead).
using SetInputSourceFn=void(__cdecl*)(AsyncKeyFn,HWND(WINAPI*)());
using SetInputSourceV2Fn=void(__cdecl*)(AsyncKeyFn,HWND(WINAPI*)(),DWORD(WINAPI*)(DWORD,void*));
DWORD WINAPI FakeXInputGetState(DWORD user,struct PadState* state);
DWORD WINAPI PadSource(DWORD user,void* state){return FakeXInputGetState(user,static_cast<PadState*>(state));}
struct PluginInput { const wchar_t* module; const char* setter; const char* setterV2; bool handed,patched; };
PluginInput pluginInputs[]={{L"EDF6VehicleCrew.dll","EDF6VehicleCrew_SetInputSourceV1","EDF6VehicleCrew_SetInputSourceV2",false,false},
                            {L"EDF6AutoTurret.dll","EDF6AutoTurret_SetInputSourceV1",nullptr,false,false}};
// The arguments of "probe <name> <args>" into `out` whole (probe_args.h), logged "PROBE <name> queued"; a line whose
// arguments do not fit is logged refused and not forwarded (a cut one reached the plugin as a different request).
bool QueueProbeArgs(const char* text,const char* name,char* out,std::size_t size) noexcept {
    if(autopilot::ProbeArgs(text,name,out,size)) {
        Log("PROBE %s queued for EDF6VehicleCrew (%s)",name,out);
        return true;
    }
    Log("PROBE %s refused: the arguments do not fit (%zu bytes, at most %zu): not forwarded",name,std::strlen(text),size-1);
    return false;
}

// "probe swshift <args>" (docs/re/streamworld-re.md §9.1): handed to EDF6VehicleCrew's EDF6VehicleCrew_StreamWorldShiftV1,
// which queues it for its own game-thread tick. The command file may be read before that plugin is loaded: the arguments
// wait here and Loop hands them over once its export is there (Loop's thread only).
using StreamWorldShiftFn=bool(__cdecl*)(const char*);
char swshiftArgs[autopilot::kProbeArgsMax]{};
bool swshiftWaiting=false,swshiftNoExportLogged=false;
void StreamWorldShiftForward() noexcept {
    if(!swshiftWaiting)return;
    const HMODULE m=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    if(!m)return;
    const auto shift=reinterpret_cast<StreamWorldShiftFn>(GetProcAddress(m,"EDF6VehicleCrew_StreamWorldShiftV1"));
    if(!shift) {
        if(!swshiftNoExportLogged)Log("PROBE swshift: EDF6VehicleCrew.dll has no EDF6VehicleCrew_StreamWorldShiftV1 (an older build)");
        swshiftNoExportLogged=true;
        swshiftWaiting=false;
        return;
    }
    Log("PROBE swshift handed over accepted=%d (%s)",shift(swshiftArgs) ? 1 : 0,swshiftArgs);
    swshiftWaiting=false;
}
// "probe streamworld <args>" (src/streamworld.cpp: status | dig X Z [R] [D] | racetrack key=value...): handed to
// EDF6VehicleCrew_StreamWorldV1 the same way.
char streamworldArgs[autopilot::kProbeArgsMax]{};
bool streamworldWaiting=false,streamworldNoExportLogged=false;
void StreamWorldForward() noexcept {
    if(!streamworldWaiting)return;
    const HMODULE m=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    if(!m)return;
    const auto fn=reinterpret_cast<StreamWorldShiftFn>(GetProcAddress(m,"EDF6VehicleCrew_StreamWorldV1"));
    if(!fn) {
        if(!streamworldNoExportLogged)Log("PROBE streamworld: EDF6VehicleCrew.dll has no EDF6VehicleCrew_StreamWorldV1 (an older build)");
        streamworldNoExportLogged=true;
        streamworldWaiting=false;
        return;
    }
    Log("PROBE streamworld handed over accepted=%d (%s)",fn(streamworldArgs) ? 1 : 0,streamworldArgs);
    streamworldWaiting=false;
}
// "probe swobj <args>" (docs/re/streamworld-objects-re.md §4): the same hand-over to EDF6VehicleCrew_StreamWorldObjectsV1.
char swobjArgs[autopilot::kProbeArgsMax]{};
bool swobjWaiting=false,swobjNoExportLogged=false;
void StreamWorldObjectsForward() noexcept {
    if(!swobjWaiting)return;
    const HMODULE m=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    if(!m)return;
    const auto objects=reinterpret_cast<StreamWorldShiftFn>(GetProcAddress(m,"EDF6VehicleCrew_StreamWorldObjectsV1"));
    if(!objects) {
        if(!swobjNoExportLogged)Log("PROBE swobj: EDF6VehicleCrew.dll has no EDF6VehicleCrew_StreamWorldObjectsV1 (an older build)");
        swobjNoExportLogged=true;
        swobjWaiting=false;
        return;
    }
    Log("PROBE swobj handed over accepted=%d (%s)",objects(swobjArgs) ? 1 : 0,swobjArgs);
    swobjWaiting=false;
}
// "probe swprops <args>" (docs/notes/streamworld-props.md §7): the same hand-over to EDF6VehicleCrew_StreamWorldPropsV1.
char swpropsArgs[160]{};
bool swpropsWaiting=false,swpropsNoExportLogged=false;
void StreamWorldPropsForward() noexcept {
    if(!swpropsWaiting)return;
    const HMODULE m=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    if(!m)return;
    const auto props=reinterpret_cast<StreamWorldShiftFn>(GetProcAddress(m,"EDF6VehicleCrew_StreamWorldPropsV1"));
    if(!props) {
        if(!swpropsNoExportLogged)Log("PROBE swprops: EDF6VehicleCrew.dll has no EDF6VehicleCrew_StreamWorldPropsV1 (an older build)");
        swpropsNoExportLogged=true;
        swpropsWaiting=false;
        return;
    }
    Log("PROBE swprops handed over accepted=%d (%s)",props(swpropsArgs) ? 1 : 0,swpropsArgs);
    swpropsWaiting=false;
}
// "probe gunpunch <command>" (src/gunpunch_bench.h): the same hand-over to EDF6VehicleCrew_GunPunchBenchV1.
char gunpunchArgs[160]{};
bool gunpunchWaiting=false;
void GunPunchForward() noexcept {
    if(!gunpunchWaiting)return;
    const HMODULE m=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    if(!m)return;
    gunpunchWaiting=false;
    const auto run=reinterpret_cast<StreamWorldShiftFn>(GetProcAddress(m,"EDF6VehicleCrew_GunPunchBenchV1"));
    if(!run){Log("PROBE gunpunch: EDF6VehicleCrew.dll has no EDF6VehicleCrew_GunPunchBenchV1 (an older build)");return;}
    Log("PROBE gunpunch handed over accepted=%d (%s)",run(gunpunchArgs) ? 1 : 0,gunpunchArgs);
}
ULONGLONG slotCheckAt=0;
void PluginInputTick() noexcept {
    const ULONGLONG now=GetTickCount64();
    const bool recheck=now-slotCheckAt>=1000;
    if(recheck)slotCheckAt=now;
    for(PluginInput& p:pluginInputs) {
        if(p.handed)continue;
        const HMODULE m=GetModuleHandleW(p.module);
        if(!m)continue;
        if(const auto set=p.setterV2 ? reinterpret_cast<SetInputSourceV2Fn>(GetProcAddress(m,p.setterV2)) : nullptr) {
            set(&KeyState,&Foreground,&PadSource);
            p.handed=true;
            Log("BACKGROUND %ls's input handed over, the virtual pad too (%s)",p.module,p.setterV2);
            continue;
        }
        if(const auto set=reinterpret_cast<SetInputSourceFn>(GetProcAddress(m,p.setter))) {
            set(&KeyState,&Foreground);
            p.handed=true;
            Log("BACKGROUND %ls's input handed over (%s)",p.module,p.setter);
            continue;
        }
        if(p.patched && !recheck)continue;
        const void* fore=PatchImport(m,"USER32.dll","GetForegroundWindow",reinterpret_cast<void*>(&Foreground));
        const void* keys=PatchImport(m,"USER32.dll","GetAsyncKeyState",reinterpret_cast<void*>(&KeyState));
        if(!p.patched)Log("BACKGROUND %ls has no %s (an older build): its import slots patched, foreground=%d asyncKeys=%d",
                          p.module,p.setter,fore!=nullptr,keys!=nullptr);
        else if((fore && fore!=reinterpret_cast<const void*>(&Foreground)) || (keys && keys!=reinterpret_cast<const void*>(&KeyState)))
            Log("BACKGROUND %ls's import slots were replaced (%p, %p): put back",p.module,fore,keys);
        p.patched=true;
    }
}

// --- The system mouse and the desktop's activation stay the user's (2026-10-10: a background run pulled the user's
// mouse to the right edge of the desktop, where the off-screen game window's centre clamps).
// The cause, measured (tests/autopilot drive.py run, the BACKGROUND rows): told it is the foreground window (Foreground
// above, needed for its input to run), EDF.dll's frame loop (0x1183880) takes the mouse as a focused game does: every
// frame GetCursorPos, the delta from its window's centre as the mouse look, then SetCursorPos back to that centre
// (0x1183B7D, returning to EDF+0x1183B83; also 0x11845D1). Pointing EDF.dll's own import slots elsewhere is not
// enough: the Epic overlay (EOSOVH-Win64-Shipping.dll, loaded by EOSSDK some seconds in) rewrites EDF.dll's
// SetCursorPos / GetCursorPos slots to its hooks (EOSOVH+0x249F0 / +0x24020), which go on to USER32. So the cursor
// calls are taken in USER32 itself, for the whole process (KeepDesktop): whoever calls them, through whatever slot,
// meets a virtual cursor. EDF.dll imports no ClipCursor, SetCapture, RegisterRawInputDevices or DirectInput (import
// scan, 2026-10-10); ClipCursor and SendInput are taken anyway so no module can use them (mouse_event is a whole
// function in USER32, not a stub, and is left: see StubWithRoom).
// The window side stays in EDF.dll's imports (its window is made at 2.4 s, before the overlay): ShowWindow
// (SW_SHOWDEFAULT, 0x1183733) shows without activating, SetWindowPos (0x1183788, 0x1184B2C, 0x1184C17) gets
// SWP_NOACTIVATE and keeps the window off screen, SetFocus (0x11837D3) does nothing, CreateWindowExW (0x11836F5) makes
// it off screen with WS_EX_NOACTIVATE; ShowCursor (0x1183798, 0x1183C32) counts on its own. SetForegroundWindow
// (EDF.dll 0xBC2C5 / 0x6B47BE / 0x6B48FE, EOSSDK too) is taken in USER32 with the cursor.
using ShowWindowFn=BOOL(WINAPI*)(HWND,int);
using SetWindowPosFn=BOOL(WINAPI*)(HWND,HWND,int,int,int,int,UINT);
using CreateWindowFn=HWND(WINAPI*)(DWORD,LPCWSTR,LPCWSTR,DWORD,int,int,int,int,HWND,HMENU,HINSTANCE,LPVOID);
ShowWindowFn realShowWindow=nullptr;
SetWindowPosFn realSetWindowPos=nullptr,realEosSetWindowPos=nullptr;
CreateWindowFn realCreateWindow=nullptr;
volatile LONG cursorX=0,cursorY=0,cursorSet=0,cursorCount=0;
volatile LONG windowCalls[2]{};   // ShowCursor, SetFocus: how often EDF.dll asked (both absorbed)
HWND volatile madeWindow=nullptr;   // the game's top-level window, as CreateWindowExW made it

// EDF6_LIVE_VISIBLE=1 (tools/remote_live.py, a laptop whose owner wants to watch): the window is on screen above the others, still inactive.
bool VisibleRun() noexcept {
    static const bool on=GetEnvironmentVariableW(L"EDF6_LIVE_VISIBLE",nullptr,0)>0;
    return on;
}
int WindowX() noexcept {return VisibleRun() ? 0 : GetSystemMetrics(SM_XVIRTUALSCREEN)+GetSystemMetrics(SM_CXVIRTUALSCREEN)+200;}

int WINAPI VirtualShowCursor(BOOL show) {
    InterlockedIncrement(&windowCalls[0]);
    return show ? InterlockedIncrement(&cursorCount) : InterlockedDecrement(&cursorCount);
}

HWND WINAPI NoFocus(HWND) {InterlockedIncrement(&windowCalls[1]);return nullptr;}

// The show commands that activate, as their non-activating forms.
BOOL WINAPI ShowNoActivate(HWND w,int cmd) {
    switch(cmd) {
    case SW_SHOWNORMAL: case SW_SHOWMAXIMIZED: case SW_RESTORE: case SW_SHOWDEFAULT: cmd=SW_SHOWNOACTIVATE;break;
    case SW_SHOW: cmd=SW_SHOWNA;break;
    case SW_MINIMIZE: cmd=SW_SHOWMINNOACTIVE;break;
    default: break;
    }
    return realShowWindow(w,cmd);
}

BOOL MovePos(SetWindowPosFn real,HWND w,HWND after,int x,int y,int cx,int cy,UINT flags) noexcept {
    if(w && w==madeWindow && !(flags&SWP_NOMOVE))x=WindowX();
    // The game places its window itself after it is made: above the others here, or that would undo it.
    if(w && w==madeWindow && VisibleRun()){after=HWND_TOPMOST;flags&=~static_cast<UINT>(SWP_NOZORDER);}
    return real(w,after,x,y,cx,cy,flags|SWP_NOACTIVATE);
}
BOOL WINAPI EdfSetWindowPos(HWND w,HWND after,int x,int y,int cx,int cy,UINT flags) {
    return MovePos(realSetWindowPos,w,after,x,y,cx,cy,flags);
}
BOOL WINAPI EosSetWindowPos(HWND w,HWND after,int x,int y,int cx,int cy,UINT flags) {
    return MovePos(realEosSetWindowPos,w,after,x,y,cx,cy,flags);
}

HWND WINAPI OffScreenWindow(DWORD ex,LPCWSTR cls,LPCWSTR name,DWORD style,int x,int y,int w,int h,HWND parent,HMENU menu,
                            HINSTANCE inst,LPVOID param) {
    const bool top=!parent && !(style&WS_CHILD);
    const HWND made=realCreateWindow(top ? ex|WS_EX_NOACTIVATE|(VisibleRun() ? WS_EX_TOPMOST : 0) : ex,cls,name,style,top ? WindowX() : x,y,w,h,parent,menu,
                                     inst,param);
    if(top && made)madeWindow=made;
    Log("BACKGROUND window %p made %s screen (x %d, asked %d), no activation",made,VisibleRun() ? "on" : "off",
        top ? WindowX() : x,x);
    return made;
}

// The calls taken in USER32 (KeepDesktop): how often, and the first callers by module and offset.
enum DesktopCall { kSetCursor, kGetCursor, kClipCursor, kSendInput, kForeground, kKeyboard, kDesktopCalls };
const char* const kDesktopCallNames[kDesktopCalls]={"SetCursorPos","GetCursorPos","ClipCursor","SendInput",
                                                    "SetForegroundWindow","GetKeyboardState"};
volatile LONG desktopCalls[kDesktopCalls]{};

void Caller(DesktopCall which,void* at) noexcept {
    const LONG n=InterlockedIncrement(&desktopCalls[which]);
    if(n>3)return;
    HMODULE m=nullptr;
    char name[MAX_PATH]="?";
    if(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCSTR>(at),&m) && m)GetModuleFileNameA(m,name,MAX_PATH);
    const char* base=std::strrchr(name,'\\');
    Log("BACKGROUND %s (call %ld) taken, from %s+%#llx",kDesktopCallNames[which],n,base ? base+1 : name,
        static_cast<unsigned long long>(static_cast<unsigned char*>(at)-reinterpret_cast<unsigned char*>(m)));
}

// The virtual cursor: SetCursorPos moves only it; GetCursorPos reads it (until the first set, where the real one was,
// read with GetCursorInfo: GetCursorPos itself is taken).
BOOL WINAPI DeskSetCursorPos(int x,int y) {
    Caller(kSetCursor,_ReturnAddress());
    InterlockedExchange(&cursorX,x);InterlockedExchange(&cursorY,y);InterlockedExchange(&cursorSet,1);
    return TRUE;
}
BOOL WINAPI DeskGetCursorPos(LPPOINT p) {
    Caller(kGetCursor,_ReturnAddress());
    if(!p)return FALSE;
    if(!cursorSet) {
        CURSORINFO real{};real.cbSize=sizeof(real);
        if(!GetCursorInfo(&real))return FALSE;
        InterlockedExchange(&cursorX,real.ptScreenPos.x);InterlockedExchange(&cursorY,real.ptScreenPos.y);
        InterlockedExchange(&cursorSet,1);
    }
    p->x=cursorX;p->y=cursorY;
    return TRUE;
}
BOOL WINAPI DeskClipCursor(const RECT*) {Caller(kClipCursor,_ReturnAddress());return TRUE;}
UINT WINAPI DeskSendInput(UINT count,LPINPUT,int) {Caller(kSendInput,_ReturnAddress());return count;}
BOOL WINAPI DeskSetForegroundWindow(HWND) {Caller(kForeground,_ReturnAddress());return TRUE;}
// The keyboard: the same overlay rewrites EDF.dll's GetKeyboardState / GetKeyState slots too (so the held keys never
// reached the game, 2026-10-10: holding W did not move the player), so the autopilot's keys are given in USER32 as well.
// Only GetKeyboardState (EDF.dll's key read, 0x95FA51): GetKeyState / GetAsyncKeyState are whole functions in USER32,
// and writing over their start crashed the game in USER32 once the overlay came up (2026-10-10, EDF6.exe.117352.dmp);
// the entries diverted here are all import stubs (jmp [win32u] padded to 16 bytes), checked against .pdata.
BOOL WINAPI DeskKeyboardState(PBYTE keys) {Caller(kKeyboard,_ReturnAddress());return KeyboardState(keys);}

struct Diversion { const char* function; void* hook; };
// SetPhysicalCursorPos / GetPhysicalCursorPos: on this Windows the same exports as SetCursorPos / GetCursorPos (one
// address each, 2026-10-10); listed so a build where they differ is covered too.
const Diversion kDiversions[]={
    {"SetCursorPos",reinterpret_cast<void*>(&DeskSetCursorPos)},
    {"SetPhysicalCursorPos",reinterpret_cast<void*>(&DeskSetCursorPos)},
    {"GetCursorPos",reinterpret_cast<void*>(&DeskGetCursorPos)},
    {"GetPhysicalCursorPos",reinterpret_cast<void*>(&DeskGetCursorPos)},
    {"ClipCursor",reinterpret_cast<void*>(&DeskClipCursor)},
    {"SendInput",reinterpret_cast<void*>(&DeskSendInput)},
    {"SetForegroundWindow",reinterpret_cast<void*>(&DeskSetForegroundWindow)},
    {"GetKeyboardState",reinterpret_cast<void*>(&DeskKeyboardState)}};
constexpr int kDiversionCount=static_cast<int>(sizeof(kDiversions)/sizeof(kDiversions[0]));

// Whether the 12 bytes at `at` are an import stub and its int3 padding (jmp [rip+x]; rex.w jmp [rip+x]; or
// mov edx,imm32 then rex.w jmp [rip+x]): only those are written over, so no neighbouring code is ever touched.
// Decided by USER32's unwind table, not by the bytes: an overlay (Steam's) may already have written its own jump over
// a stub (2026-10-10: the byte check then refused every entry and the run pulled the mouse again). A stub has no
// unwind entry and starts a 16-byte slot; a real function (GetKeyState, mouse_event) has one and is never written.
bool StubWithRoom(const unsigned char* at) noexcept {
    DWORD64 base=0;
    const auto address=reinterpret_cast<DWORD64>(at);
    if(address%16)return false;
    for(std::size_t i=0;i<12;++i)if(RtlLookupFunctionEntry(address+i,&base,nullptr))return false;
    return true;
}

// `at` made to start with an absolute jump to `hook` (mov rax,imm64; jmp rax). The original is never called again.
bool Divert(unsigned char* at,void* hook) noexcept {
    if(!StubWithRoom(at))return false;
    unsigned char jump[12]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    std::memcpy(jump+2,&hook,sizeof(hook));
    DWORD old=0;
    if(!VirtualProtect(at,sizeof(jump),PAGE_EXECUTE_READWRITE,&old))return false;
    std::memcpy(at,jump,sizeof(jump));
    VirtualProtect(at,sizeof(jump),old,&old);
    FlushInstructionCache(GetCurrentProcess(),at,sizeof(jump));
    return true;
}

// Every USER32 entry above diverted once (an alias already diverted is skipped); how many entries were written.
int KeepDesktop() noexcept {
    const HMODULE user32=GetModuleHandleW(L"user32.dll");
    unsigned char* done[kDiversionCount]{};
    int count=0;
    for(int i=0;i<kDiversionCount;++i) {
        auto at=reinterpret_cast<unsigned char*>(GetProcAddress(user32,kDiversions[i].function));
        if(!at){Log("BACKGROUND user32 has no %s",kDiversions[i].function);continue;}
        bool alias=false;
        for(int j=0;j<i;++j)alias=alias || done[j]==at;
        if(alias){Log("BACKGROUND %s: the same export as one already taken",kDiversions[i].function);continue;}
        if(Divert(at,kDiversions[i].hook)){done[i]=at;++count;}
        else Log("BACKGROUND %s: not diverted (not an import stub: %02X %02X %02X %02X %02X %02X)",kDiversions[i].function,
                 at[0],at[1],at[2],at[3],at[4],at[5]);
    }
    const auto taken=[&](const char* fn) {
        const void* at=GetProcAddress(user32,fn);
        for(int i=0;i<kDiversionCount;++i)if(done[i] && done[i]==at)return true;
        return false;
    };
    desktopSafe=taken("SetCursorPos") && taken("GetCursorPos");
    if(!desktopSafe)Log("BACKGROUND the cursor calls are not taken: the game is NOT told it is in the foreground "
                        "(no input reaches it, but the user's mouse stays theirs)");
    return count;
}

// Where an import slot of EDF.dll points now (module and offset): the overlay's rewrite shows here.
void LogSlot(const char* what,std::size_t rva) noexcept {
    void* const to=*reinterpret_cast<void* const*>(image+rva);
    HMODULE m=nullptr;char name[MAX_PATH]="?";
    if(GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          static_cast<LPCSTR>(to),&m) && m)GetModuleFileNameA(m,name,MAX_PATH);
    const char* base=std::strrchr(name,'\\');
    Log("BACKGROUND EDF.dll import %s -> %s+%#llx",what,base ? base+1 : name,
        static_cast<unsigned long long>(static_cast<unsigned char*>(to)-reinterpret_cast<unsigned char*>(m)));
}

// The window side in the imports of EDF.dll (and EOSSDK's SetWindowPos); how many of the slots were found.
int KeepWindowInactive(HMODULE edf) noexcept {
    int done=0;
    auto put=[&](HMODULE m,const char* fn,void* hook)->void* {
        void* const was=m ? PatchImport(m,"USER32.dll",fn,hook) : nullptr;
        if(was)++done;
        else Log("BACKGROUND %s: no import slot",fn);
        return was;
    };
    put(edf,"ShowCursor",reinterpret_cast<void*>(&VirtualShowCursor));
    put(edf,"SetFocus",reinterpret_cast<void*>(&NoFocus));
    realShowWindow=reinterpret_cast<ShowWindowFn>(put(edf,"ShowWindow",reinterpret_cast<void*>(&ShowNoActivate)));
    realSetWindowPos=reinterpret_cast<SetWindowPosFn>(put(edf,"SetWindowPos",reinterpret_cast<void*>(&EdfSetWindowPos)));
    realCreateWindow=reinterpret_cast<CreateWindowFn>(put(edf,"CreateWindowExW",reinterpret_cast<void*>(&OffScreenWindow)));
    realEosSetWindowPos=reinterpret_cast<SetWindowPosFn>(put(GetModuleHandleW(L"EOSSDK-Win64-Shipping.dll"),"SetWindowPos",
                                                            reinterpret_cast<void*>(&EosSetWindowPos)));
    if(!realShowWindow)realShowWindow=&ShowWindow;
    if(!realSetWindowPos)realSetWindowPos=&SetWindowPos;
    if(!realEosSetWindowPos)realEosSetWindowPos=&SetWindowPos;
    if(!realCreateWindow)realCreateWindow=&CreateWindowExW;
    return done;
}

// --- The virtual pad. The game reads no gameplay key through the keyboard imports above (2026-10-10: W held through
// GetKeyboardState, which it reads twice a frame, moved nothing; its key reads there only ask "is any key down"), but it
// loads xinput9_1_0.dll and polls XInputGetState (EDF.dll's string at 0x1AE0310) for pads. So the autopilot is a pad:
// once that DLL is in, its XInputGetState starts with a jump to PadState, which reports pad 0 connected with the held
// pad codes as its buttons and triggers; other pads are not connected. Only written when the export is a whole function
// of at least 12 bytes by its unwind entry (so nothing beyond it is touched). The user's own pads are then not seen by
// this background game: they are the user's.
struct PadGamepad { WORD buttons; BYTE leftTrigger,rightTrigger; SHORT lx,ly,rx,ry; };
struct PadState { DWORD packet; PadGamepad pad; };
volatile LONG padPacket=0,padReads=0;
bool padIn=false;
ULONGLONG padLookAt=0;

DWORD WINAPI FakeXInputGetState(DWORD user,PadState* state) {
    InterlockedIncrement(&padReads);
    if(user>=4)return ERROR_DEVICE_NOT_CONNECTED;
    if(!state)return ERROR_BAD_ARGUMENTS;
    WORD buttons=0;
    for(int bit=0;bit<16;++bit)if(held[kPadBase+bit])buttons=static_cast<WORD>(buttons|(1u<<bit));
    *state=PadState{};
    state->pad.buttons=buttons;
    state->pad.leftTrigger=held[kPadLeftTrigger] ? 255 : 0;
    state->pad.rightTrigger=held[kPadRightTrigger] ? 255 : 0;
    state->pad.ly=held[kStickUp] ? 32767 : held[kStickDown] ? -32768 : 0;
    state->pad.lx=held[kStickRight] ? 32767 : held[kStickLeft] ? -32768 : 0;
    state->pad.ry=held[kLookUp] ? 16384 : held[kLookDown] ? -16384 : 0;
    state->pad.rx=held[kLookRight] ? 16384 : held[kLookLeft] ? -16384 : 0;
    state->packet=static_cast<DWORD>(InterlockedIncrement(&padPacket));
    return ERROR_SUCCESS;
}

// XInputGetCapabilities: EDF.dll asks it before each read (0x11883BC, flag 1 = gamepad) and reads only a pad that
// answers, so the virtual pad answers as a wired gamepad (type 1, subtype 1) on every index the game asks.
struct PadCaps { BYTE type,subType; WORD flags; PadGamepad pad; WORD leftMotor,rightMotor; };
DWORD WINAPI FakeXInputGetCapabilities(DWORD user,DWORD,PadCaps* caps) {
    if(user>=4)return ERROR_DEVICE_NOT_CONNECTED;
    if(!caps)return ERROR_BAD_ARGUMENTS;
    *caps=PadCaps{};
    caps->type=1;caps->subType=1;
    caps->pad.buttons=0xF3FF;caps->pad.leftTrigger=caps->pad.rightTrigger=255;
    return ERROR_SUCCESS;
}

bool WholeFunction(const unsigned char* at,std::size_t bytes) noexcept {
    DWORD64 base=0;
    const auto address=reinterpret_cast<DWORD64>(at);
    const RUNTIME_FUNCTION* f=RtlLookupFunctionEntry(address,&base,nullptr);
    return f && base+f->BeginAddress==address && f->EndAddress-f->BeginAddress>=bytes;
}

// Once a second until xinput9_1_0.dll is loaded, then once.
void InstallPad() noexcept {
    const ULONGLONG now=GetTickCount64();
    if(now<padLookAt)return;
    padLookAt=now+1000;
    const HMODULE xinput=GetModuleHandleW(L"xinput9_1_0.dll");
    if(!xinput)return;
    padIn=true;
    const struct { const char* name; void* hook; } kPadCalls[]={
        {"XInputGetState",reinterpret_cast<void*>(&FakeXInputGetState)},
        {"XInputGetCapabilities",reinterpret_cast<void*>(&FakeXInputGetCapabilities)}};
    unsigned char* found[2]{};
    for(int i=0;i<2;++i) {
        found[i]=reinterpret_cast<unsigned char*>(GetProcAddress(xinput,kPadCalls[i].name));
        if(!found[i] || !WholeFunction(found[i],12)) {
            Log("PAD xinput9_1_0!%s %p not a whole function: no virtual pad",kPadCalls[i].name,found[i]);
            return;
        }
    }
    for(int i=0;i<2;++i) {
        unsigned char jump[12]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
        std::memcpy(jump+2,&kPadCalls[i].hook,sizeof(void*));
        DWORD old=0;
        if(!VirtualProtect(found[i],sizeof(jump),PAGE_EXECUTE_READWRITE,&old)){Log("PAD %s not writable",kPadCalls[i].name);return;}
        std::memcpy(found[i],jump,sizeof(jump));
        VirtualProtect(found[i],sizeof(jump),old,&old);
        FlushInstructionCache(GetCurrentProcess(),found[i],sizeof(jump));
    }
    Log("PAD the virtual pad is in (xinput9_1_0!XInputGetState %p, XInputGetCapabilities %p)",found[0],found[1]);
}

// A key held (or let go) by the probe, on top of the keys file's (the next change of that file sets them all again).
void HoldKey(int code,bool down) noexcept {if(code>=0 && code<kInputCodes)InterlockedExchange(&held[code],down ? 1 : 0);}

// The import slot of `function` (from `dll`) in `module`'s import table pointed at `hook`; the old target returned.
void* PatchImport(HMODULE module,const char* dll,const char* function,void* hook) noexcept {
    auto base=reinterpret_cast<unsigned char*>(module);
    const auto dos=reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    const auto nt=reinterpret_cast<IMAGE_NT_HEADERS*>(base+dos->e_lfanew);
    const auto& dir=nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    for(auto d=reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base+dir.VirtualAddress);d->Name;++d) {
        if(_stricmp(reinterpret_cast<const char*>(base+d->Name),dll))continue;
        auto names=reinterpret_cast<IMAGE_THUNK_DATA*>(base+d->OriginalFirstThunk);
        auto slots=reinterpret_cast<IMAGE_THUNK_DATA*>(base+d->FirstThunk);
        for(;names->u1.AddressOfData;++names,++slots) {
            if(IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))continue;
            const auto by=reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base+names->u1.AddressOfData);
            if(std::strcmp(by->Name,function))continue;
            DWORD old=0;
            if(!VirtualProtect(&slots->u1.Function,sizeof(void*),PAGE_READWRITE,&old))return nullptr;
            void* const was=reinterpret_cast<void*>(slots->u1.Function);
            slots->u1.Function=reinterpret_cast<ULONG_PTR>(hook);
            VirtualProtect(&slots->u1.Function,sizeof(void*),old,&old);
            return was;
        }
    }
    return nullptr;
}

void LogMemory(const char* why) noexcept {
    PROCESS_MEMORY_COUNTERS_EX p{};
    MEMORYSTATUSEX m{};m.dwLength=sizeof(m);
    if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&p),sizeof(p)) ||
       !GlobalMemoryStatusEx(&m))return;
    constexpr double kMb=1024.0*1024.0;
    Log("MEM %s commit %.0f MB (peak %.0f) ram %.0f MB | machine ram free %.0f / %.0f, commit free %.0f / %.0f",why,
        p.PrivateUsage/kMb,p.PeakPagefileUsage/kMb,p.WorkingSetSize/kMb,m.ullAvailPhys/kMb,m.ullTotalPhys/kMb,
        m.ullAvailPageFile/kMb,m.ullTotalPageFile/kMb);
}

// mem-3 (the mission cycle's growth): where the commit sits, at each cycle's entry and exit. MEMMAP: the address space
// walked (VirtualQuery): committed bytes of private / mapped / image regions, the private ones also split into the
// process heaps' segments (HeapSummary's committed) and the rest (VirtualAlloc'd directly: the engine's own pools,
// D3D12 / driver allocations), with the count of private allocations and of those of 1 MB and more. HEAPS: every
// process heap's committed and allocated bytes, the four biggest by handle. Logged by both runs of a comparison (the
// stock game and the plugins), so the autopilot carries it and not EDF6VehicleCrew.
void LogMemoryMap(const char* why) noexcept {
    constexpr double kMb=1024.0*1024.0;
    HANDLE heaps[256]{};
    DWORD count=GetProcessHeaps(256,heaps);
    if(count>256)count=256;
    struct Heap { HANDLE h; SIZE_T committed, allocated; };
    Heap top[4]{};
    SIZE_T heapCommitted=0,heapAllocated=0;
    for(DWORD i=0;i<count;++i) {
        HEAP_SUMMARY s{};s.cb=sizeof(s);
        if(!HeapSummary(heaps[i],0,&s))continue;
        heapCommitted+=s.cbCommitted;heapAllocated+=s.cbAllocated;
        Heap h{heaps[i],s.cbCommitted,s.cbAllocated};
        for(auto& t:top)if(h.committed>t.committed)std::swap(h,t);
    }
    SIZE_T privateBytes=0,mappedBytes=0,imageBytes=0,bigBytes=0;
    unsigned allocations=0,big=0;
    const char* at=nullptr;
    void* lastBase=nullptr;SIZE_T lastBaseBytes=0;
    MEMORY_BASIC_INFORMATION m{};
    auto closeAllocation=[&]() noexcept {
        if(!lastBase)return;
        ++allocations;
        if(lastBaseBytes>=1024*1024){++big;bigBytes+=lastBaseBytes;}
        lastBase=nullptr;lastBaseBytes=0;
    };
    while(VirtualQuery(at,&m,sizeof(m))==sizeof(m)) {
        if(m.State==MEM_COMMIT) {
            if(m.Type==MEM_PRIVATE) {
                privateBytes+=m.RegionSize;
                if(m.AllocationBase!=lastBase){closeAllocation();lastBase=m.AllocationBase;}
                lastBaseBytes+=m.RegionSize;
            } else if(m.Type==MEM_MAPPED)mappedBytes+=m.RegionSize;
            else if(m.Type==MEM_IMAGE)imageBytes+=m.RegionSize;
        }
        const char* next=static_cast<const char*>(m.BaseAddress)+m.RegionSize;
        if(next<=at)break;
        at=next;
    }
    closeAllocation();
    Log("MEMMAP %s private %.0f MB (heaps %.0f committed / %.0f allocated in %lu heaps, the rest %.0f) in %u allocations "
        "(%u of 1 MB+: %.0f MB), mapped %.0f MB, image %.0f MB",why,privateBytes/kMb,heapCommitted/kMb,
        heapAllocated/kMb,count,(privateBytes>heapCommitted ? privateBytes-heapCommitted : 0)/kMb,allocations,big,
        bigBytes/kMb,mappedBytes/kMb,imageBytes/kMb);
    Log("HEAPS %s %p %.0f/%.0f, %p %.0f/%.0f, %p %.0f/%.0f, %p %.0f/%.0f MB (committed/allocated)",why,
        top[0].h,top[0].committed/kMb,top[0].allocated/kMb,top[1].h,top[1].committed/kMb,top[1].allocated/kMb,
        top[2].h,top[2].committed/kMb,top[2].allocated/kMb,top[3].h,top[3].committed/kMb,top[3].allocated/kMb);
}

// The script's routines as they start: with a mission asked for, the title becomes Debug_StartOffline and the first HQ
// menu the mission itself (the declarations are the script's: "string Name()").
// The first calls' arguments, each read as an MSVC std::wstring (diagnostics while the signature is unconfirmed).
void DumpArg(const char* name,const void* p) noexcept {
    wchar_t text[64]{};
    unsigned long long size=0,cap=0;
    __try {
        const auto b=static_cast<const unsigned char*>(p);
        size=*reinterpret_cast<const unsigned long long*>(b+0x10);
        cap=*reinterpret_cast<const unsigned long long*>(b+0x18);
        const wchar_t* chars=cap>7 ? *reinterpret_cast<wchar_t* const*>(b) : reinterpret_cast<const wchar_t*>(b);
        for(int i=0;i<63 && i<static_cast<int>(size<200 ? size : 0);++i)text[i]=chars[i];
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    char narrow[64]{};
    for(int i=0;i<63 && text[i];++i)narrow[i]=text[i]<128 && text[i]>=32 ? static_cast<char>(text[i]) : '?';
    Log("  %s=%p size=%llu cap=%llu \"%s\"",name,p,size,cap,narrow);
}

volatile LONG dumped=0;

// The offline mode (item 8 online 0, item 10 type 0) whose content id is `content`; -1 if none (or unreadable). The
// pack's online mode carries the same id, hence the two checks.
int FindRangeMode(const unsigned char* gs,int content) noexcept {
    __try {
        const unsigned count=*reinterpret_cast<const unsigned*>(gs+kModeCount);
        const auto modes=*reinterpret_cast<unsigned char* const* const*>(gs+kModeArray);
        for(unsigned i=0;i<count;++i) {
            if(!modes[i])continue;
            const auto cfg=*reinterpret_cast<const unsigned char* const*>(modes[i]+kModeCfg);
            const unsigned char* values=cfg+*reinterpret_cast<const int*>(cfg+8);
            if(!*reinterpret_cast<const int*>(values+kItemOnline) && !*reinterpret_cast<const int*>(values+kItemType) &&
               *reinterpret_cast<const int*>(values+kItemContent)==content)return static_cast<int>(i);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){Log("RANGE the mode list is unreadable");}
    return -1;
}

// Mode `index`'s content id (-1: none, or unreadable): for the NEXT row, which pack the leg really runs in.
LONG ModeField(const unsigned char* gs,int index,std::size_t field) noexcept {
    __try {
        if(index<0 || static_cast<unsigned>(index)>=*reinterpret_cast<const unsigned*>(gs+kModeCount))return -1;
        const auto modes=*reinterpret_cast<unsigned char* const* const*>(gs+kModeArray);
        if(!modes[index])return -1;
        const auto cfg=*reinterpret_cast<const unsigned char* const*>(modes[index]+kModeCfg);
        return *reinterpret_cast<const int*>(cfg+*reinterpret_cast<const int*>(cfg+8)+field);
    } __except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}
LONG ModeContent(const unsigned char* gs,int index) noexcept { return ModeField(gs,index,kItemContent); }

// "mission range" / "mission edf41:ROW": that pack's offline mode made current, as SetMode(int) does; false leaves the menu as
// is.
volatile LONG enteredContent=-1;   // the pack's content id the last HQMain entered (-1: the stock list), for "cycle ... reboot"
// rangeContent's "the stock offline list" (content id 0, the story's offline mode), asked by "next" for a stock mission:
// a launch starts in it, but a leg before may have switched to a pack's mode.
constexpr LONG kStockContent=-2;
bool EnterRangeMode(unsigned char* gs) noexcept {
    const LONG content=InterlockedExchange(&rangeContent,-1);
    InterlockedExchange(&enteredContent,content);
    if(content==-1)return true;   // no range asked: the row alone
    if(!content){Log("RANGE the pack's content id is 0 in EDF6VehicleCrew.ini (the pack is not installed)");return false;}
    const LONG id=content==kStockContent ? 0 : content;
    const int mode=FindRangeMode(gs,id);
    if(mode<0){Log("RANGE no offline mode with content id %ld",id);return false;}
    // Already current (a leg in the same pack): SetMode not called again (it resets the mode's save block, 0xDB580).
    if(*reinterpret_cast<const int*>(gs+kCurrentMode)==mode) {
        Log("RANGE mode %d (content id %ld) already current",mode,id);
        return true;
    }
    if(!edf::Matches(image,kSetMode,kSetModeSig,sizeof(kSetModeSig))){Log("RANGE EDF+%#zx does not match",kSetMode);return false;}
    reinterpret_cast<SetModeFn>(image+kSetMode)(gs,static_cast<unsigned>(mode));
    Log("RANGE mode %d (content id %ld) made current",mode,id);
    return true;
}

// --- "cycle N [STAY] [reboot|retry]": leave the mission and enter the same one again, N times in one launch, the way a
// player withdraws (docs/re/mission-cycle-re.md). For the Havok worker reset (EDF6VehicleCrew's HavokMultithread): the
// mission's end frees the scene's resource group (MAINSCRIPT.AS PlayMission_Common: FreeGroup(RESOURCE_GROUP_SCENE)
// -> FreeResourceGroup(2), EDF+0x70E330), which rebuilds Havok's thread pool (0x118F0A0 at 0x70E38E).
//  - leaving: the pause menu's "withdraw" (HUiPause, 0x935340) is MissionMgr::End(mgr, MISSION_RESULT_ABORT = 2)
//    (0x1F67F0; mgr = *(EDF+0x20B28A8)); the autopilot makes the same call on the game thread, from
//    Application::OnWorldStepBegin (vtable slot EDF+0x17E91E0, 0x705A60), right after it ran the mission's update
//    (MissionMgr::Update 0x1F6F40, which ends a mission the same way itself), STAY seconds after the mission runs;
//  - back in the script, Result_Offline (the result screen, the save, a key press to close it) becomes
//    PlayMission_Offline: the same row again, nothing written to the save. With "reboot" it becomes ReBoot instead
//    (SystemReset 0x70FE00, its Havok reset at 0x70FEC6; then Boot, the title and HQMain the "mission" way again).
constexpr std::size_t kMissionMgr=0x20B28A8,kMissionEnd=0x1F67F0,kMissionRunning=0x1F68B0,kWorldStepSlot=0x17E91E0,
                      kWorldStep=0x705A60;
constexpr int kMissionAbort=2,kMissionRetry=3;   // MAINSCRIPT COMMONTYPES.INNER.H MissionResult: UNKNOWN, CLEAR, ABORT, RETRY, ...
// sub rsp,28h; mov rax,rcx; mov rcx,[rcx+40h]; test rcx,rcx; je; mov [rax+54h],edx; mov rax,[rcx]; call [rax+18h];
// mov ecx,2
const unsigned char kMissionEndSig[]={0x48,0x83,0xEC,0x28,0x48,0x8B,0xC1,0x48,0x8B,0x49,0x40,0x48,0x85,0xC9,0x74,0x17,
    0x89,0x50,0x54,0x48,0x8B,0x01,0xFF,0x50,0x18,0xB9,0x02,0x00,0x00,0x00};
// mov rcx,[rcx+40h]; test rcx,rcx; jne +3; xor al,al; ret (then the script's state != 3)
const unsigned char kMissionRunningSig[]={0x48,0x8B,0x49,0x40,0x48,0x85,0xC9,0x75,0x03,0x32,0xC0,0xC3};
// sub rsp,48h; lea rdx,[rip+...] ("Application::OnWorldStepBegin")
const unsigned char kWorldStepSig[]={0x48,0x83,0xEC,0x48,0x48,0x8D,0x15,0x35,0x3B,0x0E,0x01};
using MissionEndFn=void(__fastcall*)(void*,int);
using MissionRunningFn=bool(__fastcall*)(void*);
using WorldStepFn=void(__fastcall*)(void*);
WorldStepFn realWorldStep=nullptr;
enum CyclePhase : LONG { kCycleOff, kCycleEntering, kCycleStaying, kCycleLeaving, kCycleDone };
volatile LONG cyclePhase=kCycleOff,cycleTotal=0,cycleLeft=0,cycleStayMs=20000,cycleReboot=0,cycleRebooting=0;
// "next": the cycle is a single leave at once, back into the mission AskMission set (not the one left); nextCount the
// legs entered so far ("NEXT k entered").
volatile LONG cycleNext=0,nextCount=0,cycleRetry=0;
ULONGLONG cycleSince=0;   // the game thread's: when the current mission was first seen running

void* MissionMgr() noexcept {return *reinterpret_cast<void**>(image+kMissionMgr);}

volatile LONG mushroomRequest=0;
LONG ReadPackContent(const wchar_t* key) noexcept;
// Game thread: the requested range row is running inside a cycle that protects the save.
bool InRangeRow(int row) noexcept {
    auto* const gs=*reinterpret_cast<unsigned char**>(image+kGlobalState);
    const LONG content=ReadPackContent(L"TestRangeContent");
    const int mode=gs ? *reinterpret_cast<int*>(gs+kCurrentMode) : -1;
    auto* const mgr=MissionMgr();
    return cyclePhase==kCycleStaying && mgr && reinterpret_cast<MissionRunningFn>(image+kMissionRunning)(mgr) &&
        content>0 && mode>=0 && *reinterpret_cast<int*>(gs+kMissionRow)==row && FindRangeMode(gs,content)==mode;
}
bool InRangeEight() noexcept {return InRangeRow(8);}
bool RangerTapAllowed() noexcept {
    return cyclePhase==kCycleStaying && !cycleLeft && GetTickCount64()-cycleSince>=25000 && InRangeRow(0);
}
void MushroomStep() noexcept {
    if(!mushroomRequest)return;
    const auto action=static_cast<autopilot::MushroomAction>(InterlockedExchange(&mushroomRequest,0));
    if(!InRangeEight()) {
        Log("MUSHROOM QA refused: requires an active offline range:8 mission with cycle save protection");
        return;
    }
    autopilot::MushroomSample(image,&Log,action);
}
// "probe benchview <command>" (src/bench_view.h): the render bench's camera and player, handed over on the game thread
// under the same guard: the raised armour must not outlive a run whose save is not protected.
char benchviewArgs[160]{};
volatile LONG benchviewRequest=0;
void BenchViewStep() noexcept {
    if(!InterlockedExchange(&benchviewRequest,0))return;
    if(!InRangeEight()) {
        Log("PROBE benchview refused: requires an active offline range:8 mission with cycle save protection");
        return;
    }
    const HMODULE m=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    const auto run=m ? reinterpret_cast<StreamWorldShiftFn>(GetProcAddress(m,"EDF6VehicleCrew_BenchViewV1")) : nullptr;
    if(!run){Log("PROBE benchview: EDF6VehicleCrew.dll has no EDF6VehicleCrew_BenchViewV1 (an older build)");return;}
    Log("PROBE benchview handed over accepted=%d (%s)",run(benchviewArgs) ? 1 : 0,benchviewArgs);
}

// "probe feedback <command>" (src/feedback.cpp EDF6VehicleCrew_FeedbackV1; anywhere, the title too): url http://127.0.0.1:PORT,
// open, text TEXT (ASCII; backslash n and backslash uXXXX taken), clear, shot 0|1, kind N, send, cancel, state. In order, kept until the plugin
// takes them. Loop's thread only. With this plugin loaded EDF6VehicleCrew never sends to the real site.
std::vector<std::string> feedbackCommands;
void FeedbackStep() noexcept {
    if(feedbackCommands.empty())return;
    const HMODULE m=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    const auto run=m ? reinterpret_cast<StreamWorldShiftFn>(GetProcAddress(m,"EDF6VehicleCrew_FeedbackV1")) : nullptr;
    if(!run)return;
    std::size_t taken=0;
    while(taken<feedbackCommands.size() && run(feedbackCommands[taken].c_str()))++taken;
    feedbackCommands.erase(feedbackCommands.begin(),feedbackCommands.begin()+static_cast<std::ptrdiff_t>(taken));
}

volatile LONG plainRequested=0,platoonRequested=0;
void PlainSampleStep() noexcept {
    if((!plainRequested && !platoonRequested) || cyclePhase!=kCycleStaying)return;
    static unsigned stage=0;
    static ULONGLONG next=0;
    const auto now=GetTickCount64();
    if(now-cycleSince<25000 || now<next)return;
    if(cycleLeft || !InRangeRow(0)) {
        InterlockedExchange(&plainRequested,0);InterlockedExchange(&platoonRequested,0);
        Log("PROBE plain refused: requires the first protected offline range:0 scene");
        return;
    }
    const HMODULE m=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    using Place=int(*)(unsigned);
    if(platoonRequested) {
        const auto group=m ? reinterpret_cast<Place>(GetProcAddress(m,"EDF6VehicleCrew_PlatoonSampleV1")) : nullptr;
        const int count=group ? group(stage) : -1;
        Log("PROBE platoon step=%u count=%d",stage,count);
        if(count!=1 || ++stage>86)InterlockedExchange(&platoonRequested,0);
        next=now+100;return;
    }
    const auto place=m ? reinterpret_cast<Place>(GetProcAddress(m,"EDF6VehicleCrew_PlainSampleV1")) : nullptr;
    const int result=place?place(stage):-1;
    Log("PROBE plain step=%u result=%d",stage,result);
    if(!place || ++stage==54){InterlockedExchange(&plainRequested,0);return;}
    next=now+(stage==52 ? 5000 : stage==53 ? 16000 : 165);
}

volatile LONG cruiseRequested=0;
void CruiseSampleStep() noexcept {
    if(!cruiseRequested || cyclePhase!=kCycleStaying || GetTickCount64()-cycleSince<25000)return;
    if(!InterlockedExchange(&cruiseRequested,0))return;
    if(cycleLeft || !InRangeRow(0)) {
        Log("PROBE cruise refused: requires the first protected offline range:0 scene");
        return;
    }
    const HMODULE m=GetModuleHandleW(L"EDF6VehicleCrew.dll");
    using Launch=unsigned(*)();
    const auto launch=m ? reinterpret_cast<Launch>(GetProcAddress(m,"EDF6VehicleCrew_CruiseSampleV1")) : nullptr;
    Log("PROBE cruise launched=%u",launch ? launch() : 0u);
}

// On the game thread, once a world step (after the step's own mission update).
void CycleStep() noexcept {
    const LONG phase=cyclePhase;
    if(phase!=kCycleEntering && phase!=kCycleStaying)return;
    void* const mgr=MissionMgr();
    const bool running=mgr && reinterpret_cast<MissionRunningFn>(image+kMissionRunning)(mgr);
    const ULONGLONG now=GetTickCount64();
    if(phase==kCycleEntering) {
        if(!running)return;
        cycleSince=now;
        const LONG left=cycleLeft,total=cycleTotal;
        unsigned char* const gs=*reinterpret_cast<unsigned char**>(image+kGlobalState);
        const int row=*reinterpret_cast<int*>(gs+kMissionRow);
        Log("CYCLE %ld/%ld entered: the mission runs (row %d)",left,total,row);
        LogMemory("cycle entered");LogMemoryMap("cycle entered");
        if(cycleNext) {
            const int mode=*reinterpret_cast<const int*>(gs+kCurrentMode);
            Log("NEXT %ld entered: the mission runs (row %d, difficulty %d, mode %d, content id %ld)",
                InterlockedIncrement(&nextCount),row,*reinterpret_cast<int*>(gs+kDifficulty),mode,ModeContent(gs,mode));
        }
        if(left>=total) {
            InterlockedExchange(&cyclePhase,kCycleDone);
            Log("CYCLE done: left and entered again %ld times",total);
            return;
        }
        InterlockedExchange(&cyclePhase,kCycleStaying);
        return;
    }
    if(!running || now-cycleSince<static_cast<ULONGLONG>(cycleStayMs))return;   // (ended on its own: Result_Offline next)
    if(cycleRetry && !cycleNext) {
        Log("CYCLE %ld/%ld MissionMgr::End(RETRY)",cycleLeft+1,cycleTotal);
        InterlockedIncrement(&cycleLeft);
        InterlockedExchange(&cyclePhase,kCycleEntering);
        reinterpret_cast<MissionEndFn>(image+kMissionEnd)(mgr,kMissionRetry);
        return;
    }
    InterlockedExchange(&cyclePhase,kCycleLeaving);
    Log("CYCLE %ld/%ld leaving: MissionMgr::End(ABORT), as the pause menu's withdraw, after %.1f s (game thread %lu)",
        cycleLeft+1,cycleTotal,(now-cycleSince)/1000.0,GetCurrentThreadId());
    reinterpret_cast<MissionEndFn>(image+kMissionEnd)(mgr,kMissionAbort);
}

// "running": once, when MissionMgr first says a mission runs (the loading over), one RUNNING row with what the game
// state holds then, as "NEXT k entered" has it (tools/perfrun.py times a launch's first leg from it, as the later
// legs from theirs).
volatile LONG watchRunning=0;
void RunningStep() noexcept {
    if(!watchRunning)return;
    void* const mgr=MissionMgr();
    if(!mgr || !reinterpret_cast<MissionRunningFn>(image+kMissionRunning)(mgr))return;
    if(!InterlockedExchange(&watchRunning,0))return;
    unsigned char* const gs=*reinterpret_cast<unsigned char**>(image+kGlobalState);
    const int mode=*reinterpret_cast<const int*>(gs+kCurrentMode);
    Log("RUNNING: the mission runs (row %d, difficulty %d, mode %d, content id %ld)",
        *reinterpret_cast<int*>(gs+kMissionRow),*reinterpret_cast<int*>(gs+kDifficulty),mode,ModeContent(gs,mode));
}

void __fastcall WorldStep(void* app) {
    realWorldStep(app);
    RunningStep();
    if(campaignProbe==4){
        static ULONGLONG since=0;
        auto* gs=*reinterpret_cast<unsigned char**>(image+kGlobalState);
        auto* mgr=MissionMgr();
        if(gs && mgr && reinterpret_cast<MissionRunningFn>(image+kMissionRunning)(mgr)){
            const int mode=*reinterpret_cast<int*>(gs+kCurrentMode);
            if(mode>=0 && ModeContent(gs,mode)==68 && ModeField(gs,mode,kItemOnline)==0){
                if(!since)since=GetTickCount64();
                if(GetTickCount64()-since>=(campaignBay?34000ull:14000ull)){
                    InterlockedExchange(&campaignProbe,3);
                    Log("CAMPAIGN leaving offline range via MissionMgr::End(ABORT)");
                    reinterpret_cast<MissionEndFn>(image+kMissionEnd)(mgr,kMissionAbort);
                }
            }
        }
    }
    MushroomStep();
    BenchViewStep();
    CruiseSampleStep();
    PlainSampleStep();
    CycleStep();
    if(autopilot::BuildingShotPending()) {
        auto* gs=*reinterpret_cast<unsigned char**>(image+kGlobalState);
        void* mgr=MissionMgr();
        const int mode=gs ? *reinterpret_cast<int*>(gs+kCurrentMode) : -1;
        const bool offline=gs && mgr && reinterpret_cast<MissionRunningFn>(image+kMissionRunning)(mgr) &&
            ModeContent(gs,mode)==0 && ModeField(gs,mode,kItemOnline)==0;
        const bool base228=gs && mgr && ModeContent(gs,mode)==65 && ModeField(gs,mode,kItemOnline)==0 &&
            *reinterpret_cast<int*>(gs+kMissionRow)==80 && reinterpret_cast<MissionRunningFn>(image+kMissionRunning)(mgr);
        const bool concourse=gs && mgr && ModeContent(gs,mode)==69 && ModeField(gs,mode,kItemOnline)==0 &&
            *reinterpret_cast<int*>(gs+kMissionRow)==5 && reinterpret_cast<MissionRunningFn>(image+kMissionRunning)(mgr);
        autopilot::BuildingShotStep(concourse ? -105 : base228 ? -228 : offline ? *reinterpret_cast<int*>(gs+kMissionRow) : -1,&Log);
    }
}

// The cycle's hook (Application::OnWorldStepBegin's slot), once; false (and "<who> refused" logged) when EDF.dll's
// bytes do not match or the slot is not taken.
bool HookWorldStep(const char* who) noexcept {
    if(!edf::Matches(image,kMissionEnd,kMissionEndSig,sizeof(kMissionEndSig)) ||
       !edf::Matches(image,kMissionRunning,kMissionRunningSig,sizeof(kMissionRunningSig)) ||
       !edf::Matches(image,kWorldStep,kWorldStepSig,sizeof(kWorldStepSig))) {
        Log("%s refused: EDF+%#zx / %#zx / %#zx do not match",who,kMissionEnd,kMissionRunning,kWorldStep);
        return false;
    }
    if(!realWorldStep) {
        void** const slot=reinterpret_cast<void**>(image+kWorldStepSlot);
        void* next=nullptr;
        if(!edf::ChainVtableSlot(slot,reinterpret_cast<void*>(&WorldStep),&next)) {
            Log("%s refused: Application::OnWorldStepBegin's slot EDF+%#zx not hooked",who,kWorldStepSlot);
            return false;
        }
        realWorldStep=reinterpret_cast<WorldStepFn>(next);
    }
    return true;
}

// "running" (with the mission, before the launch): RunningStep's one RUNNING row.
void AskRunning() noexcept {
    if(!HookWorldStep("RUNNING"))return;
    InterlockedExchange(&watchRunning,1);
    Log("RUNNING armed: a row once the mission runs");
}

// "cycle N [STAY seconds, default 20] [reboot]".
void AskCycle(const char* text) noexcept {
    int count=0;double stay=20.0;char how[16]{};
    const int got=sscanf_s(text,"%*s %d %lf %15s",&count,&stay,how,static_cast<unsigned>(sizeof(how)));
    if(got<1 || count<1 || count>10000 || !(stay>=1.0 && stay<=3600.0) || (got>=3 && _stricmp(how,"reboot") && _stricmp(how,"retry"))) {
        Log("CYCLE refused: \"%s\" (cycle N [STAY 1-3600 s] [reboot|retry], N 1-10000)",text);
        return;
    }
    if(cyclePhase!=kCycleOff && cyclePhase!=kCycleDone){Log("CYCLE refused: a cycle is already running");return;}
    if(!HookWorldStep("CYCLE"))return;
    cycleNext=0;
    cycleRetry=got>=3 && !_stricmp(how,"retry");
    cycleTotal=count;cycleLeft=0;cycleStayMs=static_cast<LONG>(stay*1000.0);cycleReboot=got>=3 && !cycleRetry;cycleRebooting=0;
    InterlockedExchange(&cyclePhase,kCycleEntering);
    Log("CYCLE armed: leave and enter again %d times, %.1f s in each mission, back in by %s",count,stay,
        cycleRetry ? "RETRY" : cycleReboot ? "ReBoot (SystemReset)" : "PlayMission_Offline");
}

// The script's next routine while a cycle runs: Result_Offline after a withdraw becomes the same mission again
// (or ReBoot). Null: the routine as asked.
const std::wstring* CycleRoutine(const std::wstring& decl) noexcept {
    static const std::wstring play=L"string PlayMission_Offline()",reboot=L"string ReBoot()",hq=L"string HQMain()";
    const LONG phase=cyclePhase;
    if(phase!=kCycleStaying && phase!=kCycleLeaving && phase!=kCycleEntering)return nullptr;
    if(decl==L"string Result_Offline()" && phase!=kCycleEntering) {
        // Mission() already returned the completed mission's result, and no new
        // mission has been entered. Use the same getter as the script (mission-cycle-re.md).
        constexpr unsigned char resultSig[]={0x48,0x8B,0x51,0x40,0x48,0x85,0xD2,0x74,0x0A,0x48,0x8B,0x02,
                                            0x48,0x8B,0xCA,0x48,0xFF,0x60,0x38,0x8B,0x41,0x50,0xC3};
        void* mgr=MissionMgr();
        if(mgr && edf::Matches(image,0x1F6820,resultSig,sizeof(resultSig))) {
            const int r=reinterpret_cast<int(__fastcall*)(void*)>(image+0x1F6820)(mgr);
            Log("CYCLE result=%d %s",r,r==1 ? "CLEAR" : r==2 ? "ABORT" : r==3 ? "RETRY" : "NON_CLEAR");
        }
        const LONG left=InterlockedIncrement(&cycleLeft);
        Log("CYCLE %ld/%ld left%s: Result_Offline skipped (no result screen, nothing saved) -> %s",left,cycleTotal,
            phase==kCycleStaying ? " (the mission ended on its own)" : "",
            cycleReboot ? "ReBoot" : cycleNext ? "HQMain (the next mission)" : "PlayMission_Offline");
        LogMemory("cycle left");LogMemoryMap("cycle left");autopilot::HeapProbeMark("cycle left");
        InterlockedExchange(&cyclePhase,kCycleEntering);
        if(cycleNext) {
            // The mission "next" asked (AskMission's missionRow / rangeContent / difficulty), not the one left: HQMain
            // (what Result_Common itself returns once its screen is closed) the "mission" way, or ReBoot's way there.
            if(!cycleReboot)return &hq;
            cycleRebooting=1;
            return &reboot;
        }
        if(!cycleReboot)return &play;
        auto gs=*reinterpret_cast<unsigned char**>(image+kGlobalState);
        missionDifficulty=*reinterpret_cast<int*>(gs+kDifficulty);
        rangeContent=enteredContent;
        missionRow=*reinterpret_cast<int*>(gs+kMissionRow);   // StartToTitle / HQMain take the "mission" way again
        cycleRebooting=1;
        return &reboot;
    }
    if(decl==L"string HQMain()")cycleRebooting=0;
    // (the launch's own StartToTitle comes before the first mission: not a failure)
    if(decl==L"string StartToTitle()" && !cycleRebooting && (phase!=kCycleEntering || cycleLeft>0)) {
        InterlockedExchange(&cyclePhase,kCycleDone);
        Log("CYCLE failed: the script went back to the title (%ld/%ld left)",cycleLeft,cycleTotal);
    }
    return nullptr;
}

void* __fastcall CoRoutine(void* out,const std::wstring* decl) {
    if(InterlockedIncrement(&dumped)<=60){Log("COROUTINE call");DumpArg("rcx",out);DumpArg("rdx",decl);}
    if(decl)
        if(const std::wstring* next=CycleRoutine(*decl)) {
            if(*next!=L"string HQMain()")return realCoRoutine(out,next);
            decl=next;   // "next": HQMain taken the "mission" way below
        }
    if(missionRow>=0 && decl) {
        if(*decl==L"string StartToTitle()") {
            static const std::wstring offline=L"string Debug_StartOffline()";
            Log("SCRIPT StartToTitle -> Debug_StartOffline");
            return realCoRoutine(out,&offline);
        }
        if(*decl==L"string HQMain()") {
            const LONG row=InterlockedExchange(&missionRow,-1);
            auto gs=*reinterpret_cast<unsigned char**>(image+kGlobalState);
            if(gs && !EnterRangeMode(gs)) {
                Log("SCRIPT HQMain: the pack's mode not entered, the menu as is");
                return realCoRoutine(out,decl);
            }
            if(gs && InterlockedExchange(&stayInHq,0)) {
                *reinterpret_cast<int*>(gs+kMissionRow)=row;
                *reinterpret_cast<int*>(gs+kDifficulty)=missionDifficulty;
                Log("SCRIPT HQMain stays: row %ld, the HQ menu shown",row);
                return realCoRoutine(out,decl);
            }
            if(gs) {
                *reinterpret_cast<int*>(gs+kMissionRow)=row;
                *reinterpret_cast<int*>(gs+kDifficulty)=missionDifficulty;
                static const std::wstring play=L"string PlayMission_Offline()";
                Log("SCRIPT HQMain -> PlayMission_Offline: row %ld, difficulty %ld",row,missionDifficulty);
                LogMemory("mission start");
                autopilot::AirdropProbeMissionStarted();
                return realCoRoutine(out,&play);
            }
            Log("SCRIPT HQMain: no game state, the menu as is");
        }
    }
    return realCoRoutine(out,decl);
}

bool HookCoRoutine() noexcept {
    unsigned char* const at=image+kCreateCoRoutine;
    if(!edf::Matches(image,kCreateCoRoutine,kCoRoutineSig,sizeof(kCoRoutineSig)))return false;
    // The original: its first instruction (mov [rsp+18h],rbx, 5 bytes, position-free), then on at +5.
    unsigned char tramp[5+12]={0x48,0x89,0x5C,0x24,0x18,0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    const auto back=reinterpret_cast<std::uintptr_t>(at+5);
    std::memcpy(tramp+7,&back,8);
    realCoRoutine=reinterpret_cast<CoRoutineFn>(edf::AllocateNearCode(at,tramp,sizeof(tramp)));
    void* const thunk=edf::AllocateNearThunk(at,reinterpret_cast<void*>(&CoRoutine));
    if(!realCoRoutine || !thunk)return false;
    unsigned char jump[5]={0xE9};
    const auto rel=static_cast<std::int32_t>(static_cast<unsigned char*>(thunk)-(at+5));
    std::memcpy(jump+1,&rel,4);
    return edf::PatchCode(at,kCoRoutineSig,jump,sizeof(jump));
}

// The way the game's own quit ends it (ExitApp 0x1183190): its may-close flag, then WM_CLOSE posted to its window (posted:
// this thread is not the window's), so its loop ends and it exits as from the menu.
void Quit() noexcept {
    const HWND window=*reinterpret_cast<HWND*>(image+kGameHwnd);
    DWORD old=0;
    unsigned char* const flag=image+kMayClose;
    if(VirtualProtect(flag,1,PAGE_READWRITE,&old)){*flag=1;VirtualProtect(flag,1,old,&old);}
    Log("QUIT window %p",window);
    PostMessageW(window,WM_CLOSE,0,0);
}

// A mission pack's content id: [VehicleCrew] `key` of the EDF6VehicleCrew.ini in this DLL's own directory
// (Mods/Plugins), written by the installer (TestRangeContent, EDF41Content); 0 when the pack is not installed.
LONG ReadPackContent(const wchar_t* key) noexcept {
    wchar_t ini[MAX_PATH]{};
    if(!GetModuleFileNameW(self,ini,MAX_PATH))return 0;
    wchar_t* slash=wcsrchr(ini,L'\\');
    if(!slash)return 0;
    if(wcscpy_s(slash+1,MAX_PATH-(slash+1-ini),L"EDF6VehicleCrew.ini"))return 0;
    const UINT id=GetPrivateProfileIntW(L"VehicleCrew",key,0,ini);
    return id<=65535 ? static_cast<LONG>(id) : 0;
}

// "mission <row|RM015|M001|range|edf41:ROW> [difficulty]": the offline list's row (0-based: RM015 is 13, M001 is 1),
// difficulty 0-4. RM015 is the stock mission again (the test range left it for its own pack); "range" is that pack's
// row 0, "range:ROW" its row ROW (1.. the PvP presets: tools/make_edf5_campaign.py PVP_ROWS); "edf41:ROW" row ROW of the EDF4.1 story pack (EDF41Content), "edf41mp01:ROW" / "edf41mp02:ROW" of its
// Mission Pack 1 / 2 (EDF41Content + 1 / + 2: the plugin's run of the three 4.1 packs); "edf5:ROW" row ROW of the EDF5
// campaign's main pack (EDF5CampaignContent: its last mission M099 is row 109).
bool AskMission(const char* text) noexcept {
    char name[32]{},mode[8]{};int difficulty=1;
    if(sscanf_s(text,"%*s %31s %d %7s",name,static_cast<unsigned>(sizeof(name)),&difficulty,mode,
                static_cast<unsigned>(sizeof(mode)))<1)return false;
    const bool rangeRow=!_strnicmp(name,"range:",6);
    const bool range=rangeRow || !_stricmp(name,"range");
    // which of the 4.1 packs: -1 none, 0 the story, 1 / 2 its mission packs
    const int pack41=!_strnicmp(name,"edf41:",6) ? 0 : !_strnicmp(name,"edf41mp01:",10) ? 1
                    : !_strnicmp(name,"edf41mp02:",10) ? 2 : -1;
    const bool edf41=pack41>=0;
    const bool edf5=!_strnicmp(name,"edf5:",5);
    int row=0;
    if(!_stricmp(name,"RM015"))row=13;
    else if(!_stricmp(name,"M001"))row=1;
    else if(!_stricmp(name,"RM034A"))row=62;
    else if(!range || rangeRow) {
        const char* start=rangeRow || edf41 || edf5 ? std::strchr(name,':')+1 : name;
        const char* end=start+std::strlen(start);
        const auto parsed=std::from_chars(start,end,row);
        if(parsed.ec!=std::errc{} || parsed.ptr!=end || row<0) {
            Log("MISSION refused: unknown mission or invalid row '%s'",name);
            return false;
        }
    }
    stayInHq=!_stricmp(mode,"hq") ? 1 : 0;
    missionDifficulty=difficulty<0 || difficulty>4 ? 1 : difficulty;
    const long first41=edf41 ? ReadPackContent(L"EDF41Content") : -1;
    rangeContent=range ? ReadPackContent(L"TestRangeContent") : edf41 ? (first41>0 ? first41+pack41 : first41)
                 : edf5 ? ReadPackContent(L"EDF5CampaignContent") : -1;
    missionRow=row;
    Log("MISSION asked: %s row %d, difficulty %ld (applied when the script starts its title)",
        range ? "the test range pack's" : edf5 ? "the EDF5 campaign's" : pack41==0 ? "the EDF4.1 story pack's"
        : pack41==1 ? "the EDF4.1 Mission Pack 1's" : pack41==2 ? "the EDF4.1 Mission Pack 2's" : "offline",row,missionDifficulty);
    if(range || edf41 || edf5)Log("MISSION the pack's content id %ld (EDF6VehicleCrew.ini %s)",rangeContent,
                                  range ? "TestRangeContent" : edf5 ? "EDF5CampaignContent" : "EDF41Content");
    return true;
}

// "next <row|RM015|M001|range|edf41:ROW|...> [difficulty] [reboot]" (in a mission): leave it at once (the cycle's
// MissionMgr::End(ABORT) on the game thread, Result_Offline skipped: nothing saved) and enter the mission named, the way
// "mission" enters the launch's first: HQMain -> its pack's mode (SetMode only when another one is current; the stock
// list's for a stock mission) -> PlayMission_Offline with the row and difficulty. "reboot": by ReBoot (SystemReset)
// first, as "cycle ... reboot". Then "NEXT k entered" (k the legs entered by "next" so far).
void AskNext(const char* text) noexcept {
    char name[32]{},how[16]{};int difficulty=1;
    const int got=sscanf_s(text,"%*s %31s %d %15s",name,static_cast<unsigned>(sizeof(name)),&difficulty,how,
                           static_cast<unsigned>(sizeof(how)));
    if(got<1 || (got>=3 && _stricmp(how,"reboot"))) {
        Log("NEXT refused: \"%s\" (next MISSION [DIFFICULTY 0-4] [reboot])",text);
        return;
    }
    if(cyclePhase!=kCycleOff && cyclePhase!=kCycleDone){Log("NEXT refused: a cycle or a next is already running");return;}
    if(!HookWorldStep("NEXT"))return;
    char ask[64]{};
    sprintf_s(ask,"mission %s %d",name,difficulty);
    if(!AskMission(ask))return;
    if(rangeContent==-1)rangeContent=kStockContent;   // a stock mission: the stock list's mode again
    cycleNext=1;
    cycleTotal=1;cycleLeft=0;cycleStayMs=0;cycleReboot=got>=3;cycleRebooting=0;
    cycleSince=0;
    InterlockedExchange(&cyclePhase,kCycleStaying);   // the mission running now is left on the next world step
    Log("NEXT armed: %s, difficulty %d, back in by %s",name,difficulty,cycleReboot ? "ReBoot (SystemReset)" : "HQMain");
}

// "crash av|abort|terminate [game]": a crash on purpose, for EDF6VehicleCrew's crash dump (src/crash_dump.cpp) in the
// real game: an access violation, or ucrtbase's abort() / terminate() (the game's CRT). On this thread (the command
// loop's); "av game": on the game thread, at its next keyboard read (KeyboardState, under EDF.dll's frames).
void Crash(const char* text) noexcept {
    char how[16]{},where[16]{};
    sscanf_s(text,"%*s %15s %15s",how,static_cast<unsigned>(sizeof(how)),where,static_cast<unsigned>(sizeof(where)));
    LogMemory("crash");
    if(!std::strcmp(how,"av") && !std::strcmp(where,"game")){InterlockedExchange(&crashOnGameThread,1);return;}
    using VoidFn=void(__cdecl*)();
    const HMODULE ucrt=GetModuleHandleW(L"ucrtbase.dll");
    if(!std::strcmp(how,"abort") || !std::strcmp(how,"terminate")) {
        if(const auto f=ucrt ? reinterpret_cast<VoidFn>(GetProcAddress(ucrt,how)) : nullptr)f();
        Log("CMD crash %s: ucrtbase.dll has no %s",how,how);
        return;
    }
    if(!std::strcmp(how,"av"))*reinterpret_cast<volatile int*>(static_cast<std::uintptr_t>(0x10))=1;
    else Log("CMD crash: unknown kind %s (av, abort, terminate)",how);
}

char runToken[33]{};
constexpr auto sampleToken="0123456789abcdef0123456789abcdef";
static_assert(std::string_view(autopilot::Payload("0123456789abcdef0123456789abcdef\tquit",sampleToken))=="quit");
static_assert(!autopilot::Payload("quit",sampleToken));
static_assert(!autopilot::Payload("1123456789abcdef0123456789abcdef quit",sampleToken));
static_assert(!autopilot::Payload("0123456789abcdef0123456789abcdef0 quit",sampleToken));

bool CheckRun() noexcept {
    wchar_t path[MAX_PATH]{};
    wcscpy_s(path,logPath);
    auto dot=wcsrchr(path,L'.');
    wcscpy_s(dot,MAX_PATH-(dot-path),L".run");
    if(GetEnvironmentVariableA("EDF6_AUTOPILOT_RUN",runToken,sizeof(runToken))!=32)return false;
    const HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    if(f==INVALID_HANDLE_VALUE)return false;
    char file[33]{};
    DWORD got=0;
    const BOOL ok=ReadFile(f,file,sizeof(file),&got,nullptr);
    CloseHandle(f);
    return ok && autopilot::ThisRun(runToken,{file,got});
}

// One command from <dll>.cmd (the driver writes it, this clears it once done).
void RunCommand(const char* text) noexcept {
    char word[32]{};
    if(sscanf_s(text,"%31s",word,static_cast<unsigned>(sizeof(word)))!=1)return;
    Log("CMD %s",text);
    if(!std::strcmp(word,"quit")){LogMemory("quit");Quit();return;}
    if(!std::strcmp(word,"mem"))LogMemory("cmd");
    else if(!std::strcmp(word,"memmap")){LogMemory("snapshot");LogMemoryMap("snapshot");}
    else if(!std::strcmp(word,"mission"))AskMission(text);
    else if(!std::strcmp(word,"cycle"))AskCycle(text);
    else if(!std::strcmp(word,"next"))AskNext(text);
    else if(!std::strcmp(word,"running"))AskRunning();
    else if(!std::strcmp(word,"probe")) {
        char what[32]{};
        const bool named=sscanf_s(text,"%*s %31s",what,static_cast<unsigned>(sizeof(what)))==1;
        if(named && !std::strcmp(what,"airdrop"))
            Log("PROBE airdrop installed=%d",autopilot::InstallAirdropProbe(image,&Log,&HoldKey));
        else if(named && !std::strcmp(what,"platoon173"))InterlockedExchange(&platoonRequested,1);
        else if(named && !std::strcmp(what,"plain153"))InterlockedExchange(&plainRequested,1);
        else if(named && !std::strcmp(what,"cruise"))InterlockedExchange(&cruiseRequested,1);
        else if(named && !std::strcmp(what,"ranger_live"))
            Log("PROBE live ranger installed=%d",autopilot::InstallAirdropProbe(image,&Log,nullptr,true) &&
                autopilot::InstallRangerTap(&RangerTapAllowed));
        else if(named && !std::strcmp(what,"airdrop_ranger"))
            Log("PROBE ranger installed=%d",autopilot::InstallAirdropProbe(image,&Log,nullptr) &&
                autopilot::InstallRangerTap(&RangerTapAllowed));
        else if(named && !std::strcmp(what,"airdrop_observe"))
            Log("PROBE airdrop observer installed=%d",autopilot::InstallAirdropProbe(image,&Log,nullptr));
        else if(named && !std::strcmp(what,"building")) {
            char stage[12]{};
            bool ok=sscanf_s(text,"%*s %*s %11s",stage,static_cast<unsigned>(sizeof(stage)))==1 &&
                    HookWorldStep("BUILDTEST");
            float xyzr[4]{};
            if(ok && (!std::strcmp(stage,"at") || !std::strcmp(stage,"ndc")))
                ok=sscanf_s(text,"%*s %*s %*s %f %f %f %f",&xyzr[0],&xyzr[1],&xyzr[2],&xyzr[3])>=3 &&
                   autopilot::ArmBuildingPoint(!std::strcmp(stage,"at"),xyzr[0],xyzr[1],xyzr[2],xyzr[3]>0.f ? xyzr[3] : 3.f);
            else ok=ok && autopilot::ArmBuildingShot(stage);
            Log("BUILDTEST arm %s %d",stage,ok);
        }
        else if(named && !std::strcmp(what,"wdenergy"))
            Log("PROBE wdenergy installed=%d",autopilot::InstallWdEnergyProbe(image,&Log));
        else if(named && !std::strcmp(what,"hector"))
            Log("PROBE hector installed=%d",autopilot::InstallHectorProbe(image,&Log));
        else if(named && !std::strcmp(what,"mushroom")) {
            char arg[16]{};
            sscanf_s(text,"%*s %*s %15s",arg,static_cast<unsigned>(sizeof(arg)));
            using Action=autopilot::MushroomAction;
            const auto action=!std::strcmp(arg,"aim") ? Action::aim : !std::strcmp(arg,"protect") ? Action::protect :
                              !std::strcmp(arg,"kill") ? Action::kill : !std::strcmp(arg,"hit") ? Action::hit :
                              (!arg[0] || !std::strcmp(arg,"status")) ? Action::status : Action::none;
            if(action==Action::none)Log("MUSHROOM QA expected status, hit, kill, protect or aim");
            else if(cyclePhase!=kCycleStaying)Log("MUSHROOM QA refused: cycle is not protecting a running mission");
            else if(InterlockedCompareExchange(&mushroomRequest,static_cast<LONG>(action),0))
                Log("MUSHROOM QA refused: previous command still pending");
        }
        else if(named && !std::strcmp(what,"plasma")) {   // "probe plasma [MODE|cycle SECONDS]", again to switch
            const char* args=std::strstr(text,"plasma")+6;
            Log("PROBE plasma installed=%d",autopilot::PlasmaProbeCommand(image,&Log,args));
        }
        else if(named && !std::strcmp(what,"players"))
            Log("PROBE players installed=%d",autopilot::InstallPlayersProbe(image,&Log));
        else if(named && !std::strcmp(what,"umbra"))
            Log("PROBE umbra installed=%d",autopilot::InstallUmbraProbe(image,&Log));
        else if(named && !std::strcmp(what,"physics")) {
            unsigned ticks=0;
            sscanf_s(text,"%*s %*s %u",&ticks);
            Log("PROBE physics installed=%d ticks=%u",autopilot::InstallPhysicsProbe(image,&Log,logPath,ticks),
                ticks ? ticks : 6000u);
        }
        else if(named && !std::strcmp(what,"swshift")) {   // "probe swshift mode=ABC d=2000 n=6 [wait=10]"
            if(QueueProbeArgs(text,"swshift",swshiftArgs,sizeof(swshiftArgs))) {
                swshiftWaiting=true;
                StreamWorldShiftForward();
            }
        }
        else if(named && !std::strcmp(what,"streamworld")) {   // "probe streamworld status | dig X Z [R] [D] | racetrack ..."
            if(QueueProbeArgs(text,"streamworld",streamworldArgs,sizeof(streamworldArgs))) {
                streamworldWaiting=true;
                StreamWorldForward();
            }
        }
        else if(named && !std::strcmp(what,"swobj")) {   // "probe swobj [n=4] [d=200] [models=ab] [thread=both] ..."
            if(QueueProbeArgs(text,"swobj",swobjArgs,sizeof(swobjArgs))) {
                swobjWaiting=true;
                StreamWorldObjectsForward();
            }
        }
        else if(named && !std::strcmp(what,"swprops")) {   // "probe swprops [destroy=6] [break=4] [settle=60] [walk=0]"
            const char* args=std::strstr(text,"swprops")+7;
            while(*args==' ')++args;
            strncpy_s(swpropsArgs,args,_TRUNCATE);
            swpropsWaiting=true;
            Log("PROBE swprops queued for EDF6VehicleCrew (%s)",swpropsArgs);
            StreamWorldPropsForward();
        }
        else if(named && !std::strcmp(what,"gunpunch")) {   // "probe gunpunch shot row=<id> tag=<set>" ...
            const char* args=std::strstr(text,"gunpunch")+8;
            while(*args==' ')++args;
            strncpy_s(gunpunchArgs,args,_TRUNCATE);
            gunpunchWaiting=true;
            GunPunchForward();
        }
        else if(named && !std::strcmp(what,"benchview")) {   // "probe benchview on eye=x,y,z look=x,y,z stand=x,z" | "off"
            if(benchviewRequest)Log("PROBE benchview refused: the last one is still waiting");
            else if(QueueProbeArgs(text,"benchview",benchviewArgs,sizeof(benchviewArgs)))InterlockedExchange(&benchviewRequest,1);
        }
        else if(named && (!std::strcmp(what,"campaign") || !std::strcmp(what,"campaignair") || !std::strcmp(what,"campaignloss") || !std::strcmp(what,"campaignbay")) && stayInHq && HookWorldStep("CAMPAIGN")){
            InterlockedExchange(&campaignLoss,!std::strcmp(what,"campaignloss"));
            InterlockedExchange(&campaignBay,!std::strcmp(what,"campaignbay"));
            InterlockedExchange(&campaignAir,campaignBay || !std::strcmp(what,"campaignair"));
            InterlockedExchange(&campaignProbe,1);
        }
        else if(named && !std::strcmp(what,"campaignreload") && stayInHq)InterlockedExchange(&campaignProbe,2);
        else if(named && !std::strcmp(what,"feedback")) {
            char args[480]{};
            if(QueueProbeArgs(text,"feedback",args,sizeof(args)) && feedbackCommands.size()<32)feedbackCommands.emplace_back(args);
        }
        else if(named && !std::strcmp(what,"voxel"))   // "probe voxel start out=DIR [items=P1,...]" | "probe voxel ack NAME"
            Log("PROBE voxel taken=%d",autopilot::VoxelProbeCommand(image,&Log,&HoldKey,std::strstr(text,"voxel")+5));
        else if(named && !std::strcmp(what,"heap")) {   // "probe heap [N]": counting from the Nth cycle left (default 2)
            int from=2;
            sscanf_s(text,"%*s %*s %d",&from);
            Log("PROBE heap installed=%d",autopilot::InstallHeapProbe(&Log,from));
        }
        else Log("CMD probe: unknown probe %s",what);
    }
    else if(!std::strcmp(word,"crash"))Crash(text);
    else Log("CMD unknown: %s",word);
}

void PollCommand() noexcept {
    char text[4096]{};
    // Deleted when closed (FILE_FLAG_DELETE_ON_CLOSE): the file deleted is the one read. A command the driver renames
    // over it meanwhile (drive.replace_open, POSIX semantics) is another file and stays for the next poll; deleting by
    // name after the read deleted that one unread.
    const HANDLE f=CreateFileW(cmdPath,GENERIC_READ|DELETE,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,
                               OPEN_EXISTING,FILE_FLAG_DELETE_ON_CLOSE,nullptr);
    if(f==INVALID_HANDLE_VALUE)return;
    DWORD got=0;
    const BOOL ok=ReadFile(f,text,sizeof(text)-1,&got,nullptr);
    CloseHandle(f);
    static autopilot::RejectedLines rejected;
    if(!ok || got==sizeof(text)-1 || std::memchr(text,0,got)){
        if(rejected.First({text,got}))Log("CMD invalid file");
        return;
    }
    char* next=nullptr;
    for(char* line=strtok_s(text,"\r\n",&next);line;line=strtok_s(nullptr,"\r\n",&next)){
        if(const char* payload=autopilot::Payload(line,runToken))RunCommand(payload);
        else if(rejected.First(line))Log("CMD ignored: wrong test run");
    }
}

// The keys file read every 15 ms: whitespace separated hex virtual-key codes, all held until the file changes; a key
// let go stays held until one whole game frame has read it (key_hold.h).
autopilot::KeyHold keyHolds[kInputCodes]{};
DWORD WINAPI Loop(void*) {
    char last[512]{};
    autopilot::RejectedLines rejected;
    ULONGLONG nextMemory=0;
    unsigned memoryRows=0;
    for(;;) {
        if(!gameWindow)EnumWindows(&FindGameWindow,0);
        char raw[512+34]{};
        const char* text="";
        const HANDLE f=CreateFileW(keysPath,GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr);
        if(f!=INVALID_HANDLE_VALUE){
            DWORD got=0;
            const BOOL ok=ReadFile(f,raw,sizeof(raw)-1,&got,nullptr);
            CloseHandle(f);
            text=nullptr;
            if(ok && got<sizeof(raw)-1 && !std::memchr(raw,0,got)){
                // Each line sets the whole key state. Only the last authenticated state applies.
                char* more=nullptr;
                for(char* line=strtok_s(raw,"\r\n",&more);line;line=strtok_s(nullptr,"\r\n",&more)){
                    if(const char* payload=autopilot::Payload(line,runToken))text=payload;
                    else if(rejected.First(line))Log("KEYS ignored: wrong test run");
                }
            }else if(rejected.First({raw,got}))Log("KEYS invalid file");
        }
        if(text && std::strcmp(text,last)) {
            LONG next[kInputCodes]{};
            for(const char* p=text;*p;) {
                char* end=nullptr;
                const unsigned long vk=std::strtoul(p,&end,16);
                if(end==p){++p;continue;}
                if(vk<kInputCodes)next[vk]=1;
                // One relative movement per changed command, in the game's
                // virtual desktop only. Signed 12-bit offset biased by 2048.
                if(cursorSet && vk>=0x2000 && vk<0x4000) {
                    const LONG delta=static_cast<LONG>(vk&0xfff)-2048;
                    InterlockedExchangeAdd(vk<0x3000 ? &cursorX : &cursorY,delta);
                }
                p=end;
            }
            const std::uint64_t reads=static_cast<std::uint64_t>(InterlockedCompareExchange64(&keyboardReads,0,0));
            for(int vk=0;vk<kInputCodes;++vk) {
                InterlockedExchange(&held[vk],autopilot::Hold(keyHolds[vk],next[vk]!=0,reads) ? 1 : 0);
                if(autopilot::Waiting(keyHolds[vk]))
                    Log("KEYS 0x%X let go after %llu of the game's keyboard reads: held until it has read %llu (one whole frame)",
                        vk,reads-keyHolds[vk].downAt,autopilot::kReadsForAFrame);
            }
            strcpy_s(last,text);
            Log("KEYS [%s]",text);
        }
        for(int vk=0;vk<kInputCodes;++vk)if(autopilot::Waiting(keyHolds[vk])) {
            const std::uint64_t reads=static_cast<std::uint64_t>(InterlockedCompareExchange64(&keyboardReads,0,0));
            if(!autopilot::Hold(keyHolds[vk],false,reads)) {
                InterlockedExchange(&held[vk],0);
                Log("KEYS 0x%X up: the game's frame read it held",vk);
            }
        }
        const ULONGLONG now=GetTickCount64();
        if(now>=nextMemory) {
            LogMemory("tick");
            if(!(++memoryRows%10)) {
                Log("BACKGROUND taken in user32: SetCursorPos %ld, GetCursorPos %ld, ClipCursor %ld, "
                    "SendInput %ld, SetForegroundWindow %ld, key state %ld; the game's virtual cursor (%ld, %ld); "
                    "EDF.dll's ShowCursor %ld, SetFocus %ld",desktopCalls[kSetCursor],desktopCalls[kGetCursor],
                    desktopCalls[kClipCursor],desktopCalls[kSendInput],
                    desktopCalls[kForeground],desktopCalls[kKeyboard],cursorX,cursorY,windowCalls[0],windowCalls[1]);
                LogSlot("SetCursorPos",0x1755EC8);LogSlot("GetCursorPos",0x1755F80);
                LogSlot("GetKeyboardState",0x1756008);LogSlot("GetKeyState",0x1756010);
                Log("PAD XInputGetState read %ld times",padReads);
                // Steam 17055427, Renderer_InitDevice and the current DXGI description.
                Log("DISPLAY windowedArg=%d mode=%d windowed=%d",
                    std::wcsstr(GetCommandLineW(),L"-windowed") ? 1 : 0,
                    edf::At<int>(image,0x2136FF0+0x30),edf::At<int>(image,0x2136FF0+0xE0));
            }
            nextMemory=now+1000;
        }
        PollCommand();
        FeedbackStep();              // here, not in WorldStep: that one is hooked only once a mission change is asked for
        if(!padIn)InstallPad();
        PluginInputTick();
        StreamWorldShiftForward();
        StreamWorldPropsForward();   // first: its walk holds a racetrack asked with it
        StreamWorldForward();
        StreamWorldObjectsForward();
        GunPunchForward();
        autopilot::AirdropProbeTick();
        autopilot::WdEnergyProbeTick();
        autopilot::HectorProbeTick();
        autopilot::PlasmaProbeTick();
        autopilot::UmbraProbeTick();
        autopilot::PlayersProbeTick();
        autopilot::PhysicsProbeTick();
        autopilot::VoxelProbeTick();
        Sleep(15);
    }
}
}  // namespace

// A device may be created before the game status singleton exists.
// Only a pre-launch, hidden, offline mission is eligible at that point.
extern "C" __declspec(dllexport) bool __cdecl EDF6Autopilot_OfflineRunV1() noexcept {
    return InterlockedCompareExchange(&offlineMeasurement,0,0)==1 &&
           InterlockedCompareExchange(&missionRow,0,0)>=0 && !InterlockedCompareExchange(&stayInHq,0,0);
}

// Only the six freshly bound infantry NPCs in the isolated, offline QA mission.
// Use the native damage message, never write a death flag or edit the report.
extern "C" __declspec(dllexport) void __cdecl EDF6Autopilot_CampaignDamageV1(unsigned char* npc,int slot) noexcept {
    if(!campaignLoss || campaignProbe!=4 || !npc || slot<0 || slot>=6)return;
    auto* gs=*reinterpret_cast<unsigned char**>(image+kGlobalState);
    if(!gs)return;
    const auto mode=*reinterpret_cast<int*>(gs+kCurrentMode);
    if(mode<0 || ModeContent(gs,mode)!=68 || ModeField(gs,mode,kItemOnline)!=0)return;
    constexpr unsigned char sig[]={0x48,0x89,0x5C,0x24,0x18,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0x01,0x48,0x8B,0xF9};
    if(!edf::Matches(image,0x1DA480,sig,sizeof(sig)) || *reinterpret_cast<void**>(npc+edf::kHumanPad))return;
    alignas(16) unsigned char gdi[0x90]{};
    alignas(16) float hit[16]{};
    std::memcpy(hit,npc+edf::kPosition,12);
    hit[3]=hit[5]=1.f;
    std::memcpy(gdi+0x30,hit,16);
    *reinterpret_cast<int*>(gdi+0x24)=-1;
    *reinterpret_cast<float*>(gdi+0x50)=10000000.f;
    gdi[0x60]=0x40;
    *reinterpret_cast<float**>(gdi+0x78)=hit;
    reinterpret_cast<bool(*)(void*,std::uint32_t,void*)>(image+0x1DA480)(npc,crew::kMsgDamage,gdi);
    Log("CAMPAIGN NPC damage slot=%d dead=%d",slot,int(npc[edf::kDead]));
}

// Offline HQ only. One press and release at design coordinates, always through the real focus and hit testing.
extern "C" __declspec(dllexport) int __cdecl EDF6Autopilot_CampaignV1(bool map,float* x,float* y) noexcept {
    if(!x || !y){
        InterlockedCompareExchange(&campaignProbe,4,1);
        return 0;
    }
    if(campaignProbe==2){InterlockedExchange(&campaignProbe,3);return -1;}
    if(campaignProbe!=1)return 0;
    constexpr int base[][2]={{230,40},{425,40},{525,40},{200,248},{1550,912},{200,338},{200,412},{200,480},{200,560},
        {410,114},{200,260},{200,338},{1520,480},{1520,914},{200,414},{200,492},{200,562},{200,632},{1700,40}};
    constexpr int pins[][2]={{220,868},{220,330},{220,522},{220,688},{1490,455},{1710,455},{1490,520},
        {1450,720},{1450,780},{1740,923},{1720,42}};
    static unsigned step=0;
    static bool pressed=false;
    static ULONGLONG next=0;
    const auto now=GetTickCount64();
    if(!next){next=now+1800;return campaignBay?-3:campaignAir?-2:1;}
    if(now<next)return 2;
    const auto count=sizeof(base)/sizeof(base[0]);
    if(step>=count+sizeof(pins)/sizeof(pins[0]))return 2;
    if(map!=(step>=count))return 2;
    const auto& point=map?pins[step-count]:base[step];
    *x=float(point[0]);*y=float(point[1]);
    if(campaignBay && step==22)*y=330;
    if(campaignAir && step>=23 && step<=25){
        *x=step==24?1490.f:1710.f;
        *y=step==23?520.f:590.f;
    }
    pressed=!pressed;
    if(!pressed){Log("CAMPAIGN input %u %d,%d",step,int(*x),int(*y));++step;next=now+(step==29?3500:480);}
    return pressed?3:4;
}

extern "C" __declspec(dllexport) bool EDFMLAPI EML6_Load(PluginInfo* info) {
    if(!info)return false;
    started=GetTickCount64();
    GetModuleFileNameW(self,keysPath,MAX_PATH);
    wcscpy_s(logPath,keysPath);
    wcscpy_s(cmdPath,keysPath);
    wchar_t* dot=wcsrchr(keysPath,L'.');wcscpy_s(dot,MAX_PATH-(dot-keysPath),L".keys");
    dot=wcsrchr(logPath,L'.');wcscpy_s(dot,MAX_PATH-(dot-logPath),L".log");
    dot=wcsrchr(cmdPath,L'.');wcscpy_s(dot,MAX_PATH-(dot-cmdPath),L".cmd");
    info->infoVersion=PluginInfo::MaxInfoVer;info->name="EDF6 Autopilot (test only)";info->version=PLUG_VER(0,1,0,0);
    if(!CheckRun()){
        Log("NOT THIS TEST RUN: autopilot stays off");
        return false;
    }
    // Silent before anything else, in every run this plugin is in (audio_mute.h); only drive.py --audible, which leaves
    // <dll>.audible beside it, plays. Not silenced: the run ends here, before the game has made a sound.
    wchar_t audiblePath[MAX_PATH]{};
    wcscpy_s(audiblePath,logPath);
    dot=wcsrchr(audiblePath,L'.');wcscpy_s(dot,MAX_PATH-(dot-audiblePath),L".audible");
    if(!autopilot::StartAudioMute(GetFileAttributesW(audiblePath)!=INVALID_FILE_ATTRIBUTES,&Log))
        TerminateProcess(GetCurrentProcess(),1);
    const HMODULE edf=GetModuleHandleW(L"EDF.dll");
    if(!edf){Log("no EDF.dll");return false;}
    image=reinterpret_cast<unsigned char*>(edf);
    // Every command/hook below uses fixed RVAs, including Quit(). A coroutine
    // prologue alone does not validate those independent globals on another build.
    const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE)return false;
    const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    if(nt->Signature!=IMAGE_NT_SIGNATURE || nt->FileHeader.Machine!=IMAGE_FILE_MACHINE_AMD64 ||
       nt->FileHeader.TimeDateStamp!=0x678CCB46 || nt->OptionalHeader.SizeOfImage!=0x22CE000) {
        Log("unsupported EDF.dll: no hooks or commands installed");
        return false;
    }
    realForeground=reinterpret_cast<ForegroundFn>(PatchImport(edf,"USER32.dll","GetForegroundWindow",reinterpret_cast<void*>(&Foreground)));
    realKeyboardState=reinterpret_cast<KeyboardStateFn>(PatchImport(edf,"USER32.dll","GetKeyboardState",reinterpret_cast<void*>(&KeyboardState)));
    realKeyState=reinterpret_cast<KeyStateFn>(PatchImport(edf,"USER32.dll","GetKeyState",reinterpret_cast<void*>(&KeyState)));
    Log("LOADED foreground=%d keyboardState=%d keyState=%d",realForeground!=nullptr,realKeyboardState!=nullptr,realKeyState!=nullptr);
    if(!realForeground)realForeground=&GetForegroundWindow;
    if(!realKeyboardState)realKeyboardState=&GetKeyboardState;
    if(!realKeyState)realKeyState=&GetKeyState;
    const int background=KeepWindowInactive(edf);
    Log("BACKGROUND window kept inactive and %s screen: %d of 6 import slots",VisibleRun() ? "on" : "off",background);
    Log("BACKGROUND user32 diverted in the whole process: %d entries (aliases once)",KeepDesktop());
    // Windows 11 throttles a process whose window is off screen / occluded: its timer resolution request is ignored
    // (Sleep back to 15.6 ms) and EcoQoS may slow its threads. A player's game is in front and never sees this; the
    // background runs must not, or their frame rates measure the throttling (test plugin only, never the shipped ones).
    PROCESS_POWER_THROTTLING_STATE throttle{};
    throttle.Version=PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    throttle.ControlMask=PROCESS_POWER_THROTTLING_EXECUTION_SPEED|PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    throttle.StateMask=0;
    const BOOL unthrottled=SetProcessInformation(GetCurrentProcess(),ProcessPowerThrottling,&throttle,sizeof(throttle));
    Log("BACKGROUND power throttling off (timer resolution kept, no EcoQoS)=%d (error %lu)",unthrottled ? 1 : 0,
        unthrottled ? 0ul : GetLastError());
    const bool routine=HookCoRoutine();
    Log("HOOK createCoRoutine=%d",routine);
    LogMemory("load");
    PollCommand();   // a mission asked before the launch, before the script's main loop runs
    if(background==6 && routine && missionRow>=0 && !stayInHq)InterlockedExchange(&offlineMeasurement,1);
    CloseHandle(CreateThread(nullptr,0,&Loop,nullptr,0,nullptr));
    return true;
}

BOOL WINAPI DllMain(HINSTANCE instance,DWORD reason,LPVOID) {
    if(reason==DLL_PROCESS_ATTACH){self=instance;DisableThreadLibraryCalls(instance);}
    return TRUE;
}
