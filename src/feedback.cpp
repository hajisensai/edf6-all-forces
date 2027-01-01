// 游戏内反馈的运行部分（feedback.h）。除了窗口过程和 Ask，都在渲染线程上、Present 之前。
#include "feedback.h"
#include "feedback_box.h"
#include "feedback_mouse.h"
#include "armory.h"
#include "armory_draw.h"
#include "build_id.h"
#include "config.h"
#include "edf41classes.h"
#include "edf41net.h"
#include "edf/input_source.h"
#include "edf/patch.h"
#include "edf_layout.h"
#include "frame_png.h"
#include "ime_window.h"
#include "memory.h"
#include "plugin_log.h"
#include "scene.h"
#include "step_fresh.h"
#include "swap_flip.h"
#include "ui_fit.h"
#include "vecmath.h"
#include "version.h"
#include "worldmap.h"
#include <Xinput.h>
#include <dxgi.h>
#include <wrl/client.h>

namespace crew::feedback {
namespace {
using Microsoft::WRL::ComPtr;
using box::Event;
using box::Key;

// --- 游戏自己的输入：每帧的输入更新 0x1188270 问两次「窗口在前面吗」(0x1183D60)，答「不在」它就当没有输入，
// 游戏照跑。第一处 keyconfig.cpp 已接管（它也看 InputHeld），第二处管键盘鼠标。
constexpr unsigned kFocus=0x1183D60,kFocusCalls[]={0x1188308,0x1188465};
// 鼠标（feedback_mouse.h）：两个字节、窗口在前面吗（一个字节）、窗口中间的坐标、SetCursorPos 的导入槽、写它们的三个函数。
constexpr unsigned kFreeMouse=0x1FEEE1D,kShowCursor=0x21361E0,kFocused=0x21360BD,kCentreX=0x1FEEE40,kCentreY=0x1FEEE44,
                   kSetCursorPos=0x1755EC8,kLockMouse=0x11845B0,kSetMouse=0x11845F0,kShowMouse=0x11846C0;
const unsigned char kFocusCode[]={0x48,0x8B,0x05,0x89,0x24,0xFB,0x00,0x0F,0xB6,0x40,0x30,0xC3};
const unsigned char kLockMouseCode[]={0x48,0x83,0xEC,0x28,0x84,0xC9,0x74,0x2D,0x80,0x3D,0xFE,0x1A,0xFB,0x00,0x00,0x74,0x24,
    0xF3,0x0F,0x2C,0x15,0x7B,0xA8,0xE6,0x00,0xF3,0x0F,0x2C,0x0D,0x6F,0xA8,0xE6,0x00,0xFF,0x15,0xF1,0x18,0x5D,0x00,
    0xC6,0x05,0x3F,0xA8,0xE6,0x00,0x00,0xC6,0x05,0xFB,0x1B,0xFB,0x00,0x00,0x48,0x83,0xC4,0x28,0xC3};
const unsigned char kSetMouseCode[]={0x88,0x0D,0x27,0xA8,0xE6,0x00,0x88,0x0D,0xE4,0x1B,0xFB,0x00,0xC3};
const unsigned char kShowMouseCode[]={0x88,0x0D,0x1A,0x1B,0xFB,0x00,0xC3};
MouseHold mouse;
bool mouseOk=false;
void CentreMouse() noexcept {      // 走游戏的导入槽：后台测试的虚拟光标（EDF6Autopilot）也在那里
    const auto set=*reinterpret_cast<BOOL(WINAPI**)(int,int)>(image+kSetCursorPos);
    set(static_cast<int>(*reinterpret_cast<const float*>(image+kCentreX)),static_cast<int>(*reinterpret_cast<const float*>(image+kCentreY)));
}
void __fastcall LockMouseHook(bool on) noexcept { mouse.Lock(on); }
void __fastcall SetMouseHook(bool free) noexcept { mouse.Set(free); }
void __fastcall ShowMouseHook(bool show) noexcept { mouse.Show(show); }
bool InstallMouse() noexcept {
    struct Site { unsigned at; const unsigned char* code; std::size_t size,replaced; void* hook; void* thunk; } sites[]={
        {kLockMouse,kLockMouseCode,sizeof(kLockMouseCode),8,reinterpret_cast<void*>(&LockMouseHook),nullptr},
        {kSetMouse,kSetMouseCode,sizeof(kSetMouseCode),6,reinterpret_cast<void*>(&SetMouseHook),nullptr},
        {kShowMouse,kShowMouseCode,sizeof(kShowMouseCode),6,reinterpret_cast<void*>(&ShowMouseHook),nullptr}};
    for(Site& s:sites)if(!Readable(image+s.at,s.size) || std::memcmp(image+s.at,s.code,s.size)!=0)return false;
    bool near_=true;
    for(Site& s:sites)near_=(s.thunk=edf::AllocateNearThunk(image+s.at,s.hook))!=nullptr && near_;
    if(near_) {
        mouse.Use({image+kFreeMouse,image+kShowCursor,image+kFocused,&CentreMouse});
        for(const Site& s:sites)     // 装上一部分也不要紧：没按住时和原版一样
            if(!edf::RedirectToThunk(image+s.at,s.code,s.replaced,s.thunk,edf::Branch::kJump))return false;
        return true;
    }
    for(const Site& s:sites)if(s.thunk)VirtualFree(s.thunk,0,MEM_RELEASE);
    return false;
}
bool __fastcall FocusHook() noexcept {
    return !edf::InputHeld() && reinterpret_cast<bool(__fastcall*)()>(image+kFocus)();
}
bool InstallHold() noexcept {
    if(!Readable(image+kFocus,sizeof(kFocusCode)) || std::memcmp(image+kFocus,kFocusCode,sizeof(kFocusCode))!=0)return false;
    for(const unsigned site:kFocusCalls) {
        if(!Readable(image+site,5) || image[site]!=0xE8)return false;
        int rel=0;
        std::memcpy(&rel,image+site+1,4);
        if(image+site+5+rel!=image+kFocus){if(site==kFocusCalls[0])continue;return false;}   // keyconfig.cpp 的
        bool changed=false;
        if(!edf::RedirectCall(image+site,image+kFocus,reinterpret_cast<void*>(&FocusHook),changed) && !changed)return false;
    }
    mouseOk=InstallMouse();
    return true;
}

// --- 窗口过程：框开着时键盘、字、鼠标键、滚轮都是它的 ---
SRWLOCK eventLock=SRWLOCK_INIT;
std::vector<Event> events;       // under eventLock
ime::TextInput textInput;
HWND window=nullptr;
WNDPROC prevProc=nullptr;
bool unicodeProc=true;
std::atomic<bool> taking{false};  // 框开着
wchar_t highHalf=0;               // 窗口线程
void Queue(Event e) noexcept {
    AcquireSRWLockExclusive(&eventLock);
    try{if(events.size()<4096)events.push_back(std::move(e));}catch(...){}
    ReleaseSRWLockExclusive(&eventLock);
}
void QueueText(std::wstring_view s) noexcept {
    try{Event e;e.kind=Event::Kind::text;e.text=s;Queue(std::move(e));}catch(...){}
}
void QueueKey(Key k,bool pad=false,bool repeat=false) noexcept { Event e;e.key=k;e.pad=pad;e.repeat=repeat;Queue(std::move(e)); }
void Paste(HWND w) noexcept {
    if(!OpenClipboard(w))return;
    if(const HANDLE h=GetClipboardData(CF_UNICODETEXT)) {
        if(const auto* s=static_cast<const wchar_t*>(GlobalLock(h))) {
            QueueText(std::wstring_view(s,wcsnlen(s,(std::min)(GlobalSize(h)/sizeof(wchar_t),static_cast<std::size_t>(kNoteMost)*2))));
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
}
void OnKeyDown(HWND w,WPARAM vk,bool repeat) noexcept {
    // AltGr 就是 Ctrl+Alt：它和字母一起是打字，不是快捷键
    const bool ctrl=GetKeyState(VK_CONTROL)<0 && GetKeyState(VK_MENU)>=0,shift=GetKeyState(VK_SHIFT)<0;
    switch(vk) {
    case VK_LEFT:QueueKey(Key::left);break;
    case VK_RIGHT:QueueKey(Key::right);break;
    case VK_UP:QueueKey(Key::up);break;
    case VK_DOWN:QueueKey(Key::down);break;
    case VK_HOME:QueueKey(Key::home);break;
    case VK_END:QueueKey(Key::end);break;
    case VK_PRIOR:QueueKey(Key::pageUp);break;
    case VK_NEXT:QueueKey(Key::pageDown);break;
    case VK_BACK:QueueKey(Key::back);break;
    case VK_DELETE:QueueKey(Key::del);break;
    case VK_TAB:QueueKey(shift ? Key::backTab : Key::tab);break;
    case VK_ESCAPE:QueueKey(Key::escape,false,repeat);break;
    case VK_RETURN:QueueKey(ctrl ? Key::send : Key::enter,false,repeat);break;
    case VK_INSERT:if(shift)Paste(w);break;
    case 'V':if(ctrl)Paste(w);break;
    default:break;
    }
}
LRESULT CALLBACK WindowProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    LRESULT answer=0;
    if(textInput.Message(w,msg,wp,lp,&answer))return answer;
    // F10 是系统的菜单键：不吞掉，窗口会进菜单状态，游戏的消息循环停住。
    if((msg==WM_SYSKEYDOWN || msg==WM_SYSKEYUP) && wp==VK_F10 && Cfg().feedbackKey==VK_F10)return 0;
    if(taking.load(std::memory_order_acquire)) {
        switch(msg) {
        case WM_KEYDOWN:OnKeyDown(w,wp,(lp&(1<<30))!=0);return 0;
        case WM_CHAR: {
            const wchar_t c=static_cast<wchar_t>(wp);
            if(HighSurrogate(c)){highHalf=c;return 0;}
            if(LowSurrogate(c) && highHalf){const wchar_t both[]={highHalf,c};QueueText({both,2});}
            else if(c>=0x20 && c!=0x7F)QueueText({&c,1});
            highHalf=0;
            return 0;
        }
        case WM_SYSKEYDOWN:if(wp!=VK_F4)return 0;break;   // Alt+F4 照旧
        case WM_DEADCHAR:case WM_SYSCHAR:return 0;
        case WM_MOUSEWHEEL: {
            static int rest=0;
            rest+=GET_WHEEL_DELTA_WPARAM(wp);
            Event e;
            e.kind=Event::Kind::wheel;e.wheel=rest/WHEEL_DELTA;rest%=WHEEL_DELTA;
            POINT at{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};   // 屏幕坐标
            ScreenToClient(w,&at);
            e.x=static_cast<float>(at.x);e.y=static_cast<float>(at.y);
            if(e.wheel)Queue(std::move(e));
            return 0;
        }
        case WM_LBUTTONDOWN:case WM_LBUTTONDBLCLK:case WM_LBUTTONUP: {
            Event e;
            e.kind=msg==WM_LBUTTONUP ? Event::Kind::release : Event::Kind::press;
            e.x=static_cast<float>(static_cast<short>(LOWORD(lp)));e.y=static_cast<float>(static_cast<short>(HIWORD(lp)));
            Queue(std::move(e));
            return 0;
        }
        case WM_RBUTTONDOWN:case WM_RBUTTONDBLCLK:case WM_MBUTTONDOWN:case WM_MBUTTONDBLCLK:case WM_XBUTTONDOWN:case WM_XBUTTONDBLCLK:return 0;
        default:break;
        }
    }
    return unicodeProc ? CallWindowProcW(prevProc,w,msg,wp,lp) : CallWindowProcA(prevProc,w,msg,wp,lp);
}
void Subclass(IDXGISwapChain* chain) noexcept {
    static bool tried=false;
    if(tried)return;
    DXGI_SWAP_CHAIN_DESC d{};
    if(FAILED(chain->GetDesc(&d)) || !d.OutputWindow)return;
    const HWND w=GetAncestor(d.OutputWindow,GA_ROOT);
    if(!w || !IsWindowVisible(w))return;
    tried=true;
    unicodeProc=IsWindowUnicode(w)!=FALSE;
    prevProc=reinterpret_cast<WNDPROC>(unicodeProc ? GetWindowLongPtrW(w,GWLP_WNDPROC) : GetWindowLongPtrA(w,GWLP_WNDPROC));
    if(!prevProc)return;
    const LONG_PTR was=unicodeProc ? SetWindowLongPtrW(w,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&WindowProc))
                                   : SetWindowLongPtrA(w,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&WindowProc));
    if(!was){Log("FEEDBACK the window's procedure could not be subclassed (%lu): no typing",GetLastError());return;}
    prevProc=reinterpret_cast<WNDPROC>(was);
    window=w;
}

// --- 手柄（真的那个，不是 Hold 之后的空手柄）---
bool PadNow(XINPUT_STATE* s) noexcept {
    using Get=DWORD(WINAPI*)(DWORD,XINPUT_STATE*);
    static Get own=nullptr;
    static bool tried=false;
    static DWORD user=0;
    static ULONGLONG next=0;
    if(const edf::PadStateFn given=edf::RawPadSource())return given(0,s)==ERROR_SUCCESS;
    if(!tried) {
        tried=true;
        HMODULE m=LoadLibraryW(L"xinput1_4.dll");
        if(!m)m=LoadLibraryW(L"xinput9_1_0.dll");
        if(m)own=reinterpret_cast<Get>(reinterpret_cast<void*>(GetProcAddress(m,"XInputGetState")));
    }
    if(!own)return false;
    const ULONGLONG now=GetTickCount64();
    if(now<next)return false;
    for(int i=0;i<4;++i) {
        if(own(user,s)==ERROR_SUCCESS)return true;
        user=(user+1)&3;
    }
    next=now+1000;      // 没插：空槽每帧问会卡
    return false;
}
unsigned PadBits(const XINPUT_STATE& s) noexcept {
    unsigned b=s.Gamepad.wButtons;
    if(s.Gamepad.sThumbLY>17000)b|=XINPUT_GAMEPAD_DPAD_UP;
    if(s.Gamepad.sThumbLY<-17000)b|=XINPUT_GAMEPAD_DPAD_DOWN;
    if(s.Gamepad.sThumbLX<-17000)b|=XINPUT_GAMEPAD_DPAD_LEFT;
    if(s.Gamepad.sThumbLX>17000)b|=XINPUT_GAMEPAD_DPAD_RIGHT;
    if(s.Gamepad.bLeftTrigger>40 || s.Gamepad.bRightTrigger>40)b|=0x10000;
    return b;
}
void PadEvents() noexcept {
    static unsigned was=~0u;
    static ULONGLONG repeat=0;
    XINPUT_STATE s{};
    const unsigned bits=PadNow(&s) ? PadBits(s) : 0;
    const ULONGLONG now=GetTickCount64();
    constexpr unsigned kDirs=XINPUT_GAMEPAD_DPAD_UP|XINPUT_GAMEPAD_DPAD_DOWN|XINPUT_GAMEPAD_DPAD_LEFT|XINPUT_GAMEPAD_DPAD_RIGHT;
    unsigned down=bits&~was;
    if(bits&kDirs){if((down&kDirs))repeat=now+380;else if(now>=repeat){down|=bits&kDirs;repeat=now+90;}}
    was=bits;
    if(down&XINPUT_GAMEPAD_DPAD_UP)QueueKey(Key::up,true);
    if(down&XINPUT_GAMEPAD_DPAD_DOWN)QueueKey(Key::down,true);
    if(down&XINPUT_GAMEPAD_DPAD_LEFT)QueueKey(Key::left,true);
    if(down&XINPUT_GAMEPAD_DPAD_RIGHT)QueueKey(Key::right,true);
    if(down&XINPUT_GAMEPAD_A)QueueKey(Key::confirm,true);
    if(down&XINPUT_GAMEPAD_B)QueueKey(Key::cancel,true);
}
bool InFront() noexcept {
    DWORD pid=0;
    GetWindowThreadProcessId(edf::RawForegroundWindow(),&pid);
    return pid==GetCurrentProcessId();
}
bool Down(int vk) noexcept { return vk>0 && (edf::RawAsyncKey(vk)&0x8000)!=0; }
// 关框那一刻按着的键都松开了才把输入还给游戏：不然 Esc、回车、A 会落到游戏里。只等那些键；摇杆不算（漂着的摇杆永远不松）。
struct HeldKeys {
    bool key[256]{};
    unsigned pad=0;
    static unsigned Pad() noexcept {
        XINPUT_STATE s{};
        if(!PadNow(&s))return 0;
        return s.Gamepad.wButtons|(s.Gamepad.bLeftTrigger>128 ? 0x10000u : 0u)|(s.Gamepad.bRightTrigger>128 ? 0x20000u : 0u);
    }
    void Take() noexcept {
        const bool front=InFront();
        for(int k=1;k<255;++k)key[k]=front && Down(k);
        pad=front ? Pad() : 0;
    }
    bool Any() noexcept {
        if(!InFront())return false;
        bool any=false;
        for(int k=1;k<255;++k){key[k]=key[k] && Down(k);any=any || key[k];}
        if(pad)pad&=Pad();
        return any || pad!=0;
    }
};

// --- 渲染线程的状态 ---
void LogLine(const char* s) noexcept { Log("%s",s); }
struct State {
    Courier courier{&LogLine};
    box::Box box;
    bool open=false,draining=false,keyWas=true,escaped=false;
    std::unique_ptr<armory::View> view;
    uigpu::Renderer renderer;
    uitext::Labels labels;
    unsigned frame=0;
    bool broken=false;
    ComPtr<ID3D11Texture2D> staging;
    std::shared_ptr<const Shot> thumb;            // thumbView 是它做的
    ComPtr<ID3D11ShaderResourceView> thumbView;
    int undrawn=0;              // 框开着却没画成，连着几帧
    bool drawn=false;           // 这一帧画成了
    HeldKeys held;
    std::wstring windows;
    framepng::Layout layout=framepng::Layout::none;
    unsigned w=0,h=0;
    int mapping=0;              // 还在等显卡把画面拷出来：试过几次
    bool wantLogs=false;
    Where where;
    wchar_t toast[armory::kTextMost]{};
    bool toastBad=false;
    ULONGLONG toastUntil=0,drainSince=0;
    stepfresh::Step frameSeen=0;
    ULONGLONG frameAt=0;        // 任务上一次走一步是什么时候，0 不在任务里
};
State* st=nullptr;               // 堆上，从不释放（进程退出时渲染线程可能还在）
std::atomic<bool> asked{false},closing{false},ready{false};
SRWLOCK commandLock=SRWLOCK_INIT;
std::vector<std::string> commands;   // under commandLock

int MissionRow() noexcept {
    __try{return worldmapui::CurrentMission();}__except(EXCEPTION_EXECUTE_HANDLER){return -1;}
}
bool OnlineNow() noexcept {
    __try{return edf41net::Online();}__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
Where WhereNow(const State& s) noexcept {
    Where w;
    const ULONGLONG now=GetTickCount64();
    bool room=false;
    const ULONGLONG seen=armoryui::ScreenSeen(&room);
    w.paused=GamePaused();
    if(seen && now-seen<1500)w.scene=room ? Scene::room : Scene::hq;
    else if(s.frameAt && (now-s.frameAt<1500 || w.paused))w.scene=Scene::mission;
    w.online=w.scene==Scene::room || OnlineNow();
    w.mission=MissionRow();
    return w;
}
const wchar_t* WhereText(const Where& w,wchar_t* out,std::size_t cap) noexcept {
    const wchar_t* scene=w.scene==Scene::hq ? EDF_TR(L"本部") : w.scene==Scene::room ? EDF_TR(L"房间") :
                         w.scene==Scene::mission ? EDF_TR(L"任务中") : EDF_TR(L"菜单");
    const wchar_t* net=w.online ? EDF_TR(L"联机") : EDF_TR(L"单人");
    if(w.scene==Scene::menu || w.mission<0)_snwprintf_s(out,cap,_TRUNCATE,L"%ls \x00B7 %ls",scene,net);
    else _snwprintf_s(out,cap,_TRUNCATE,L"%ls \x00B7 %ls %d \x00B7 %ls",scene,EDF_TR(L"任务编号"),w.mission,net);
    return out;
}
Folders Places() {
    Folders f;
    wchar_t path[MAX_PATH]{};
    HMODULE self=nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<const wchar_t*>(&Places),&self);
    GetModuleFileNameW(self,path,MAX_PATH);
    f.plugins=path;
    f.plugins.erase(f.plugins.find_last_of(L'\\'));
    GetModuleFileNameW(nullptr,path,MAX_PATH);
    f.game=path;
    f.game.erase(f.game.find_last_of(L'\\'));
    f.versions="in-game feedback: EDF6VehicleCrew " EDF6VC_VERSION " build " EDF6_BUILD_ID "\r\nlast logged VehicleCrew build: " EDF6_BUILD_ID "\r\ngame: "+Utf8(f.game)+"\r\n";
    return f;
}

// 现在的画面（框还没画上去）：拷一份等显卡写完读出来。缩略图用读出来的像素做（后台缩好），和发出去的是同一张；
// 后备缓冲的 alpha 不是不透明度，直接拿它画会透出底色。
void Grab(State& s,IDXGISwapChain* chain,ID3D11Device* device,ID3D11DeviceContext* context) noexcept {
    s.staging.Reset();
    s.box.hasShot=s.box.shotLost=false;s.mapping=0;
    ComPtr<ID3D11Texture2D> colour;
    if(FAILED(CaptureBackBuffer(chain,&colour)) || !colour)return;
    D3D11_TEXTURE2D_DESC d{};
    colour->GetDesc(&d);
    s.layout=framepng::LayoutOf(d.Format);
    if(s.layout==framepng::Layout::none){Log("FEEDBACK no picture: back buffer format %d",static_cast<int>(d.Format));return;}
    const bool many=d.SampleDesc.Count>1;
    s.w=d.Width;s.h=d.Height;
    D3D11_TEXTURE2D_DESC copy{};
    copy.Width=d.Width;copy.Height=d.Height;copy.MipLevels=1;copy.ArraySize=1;
    copy.Format=framepng::ResolveFormat(d.Format);copy.SampleDesc.Count=1;copy.Usage=D3D11_USAGE_DEFAULT;copy.BindFlags=D3D11_BIND_SHADER_RESOURCE;
    D3D11_TEXTURE2D_DESC read=copy;
    read.Usage=D3D11_USAGE_STAGING;read.BindFlags=0;read.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> plain;
    HRESULT hr=device->CreateTexture2D(&copy,nullptr,&plain);
    if(SUCCEEDED(hr))hr=device->CreateTexture2D(&read,nullptr,&s.staging);
    if(FAILED(hr)){Log("FEEDBACK no picture: 0x%08lX",static_cast<unsigned long>(hr));s.staging.Reset();return;}
    if(many)context->ResolveSubresource(plain.Get(),0,colour.Get(),0,copy.Format);
    else context->CopySubresourceRegion(plain.Get(),0,0,0,0,colour.Get(),0,nullptr);
    context->CopyResource(s.staging.Get(),plain.Get());
    s.box.hasShot=true;
    s.mapping=1;
}
// 显卡写完了就读出来交给后台；没写完下一帧再看，不等它。
void ReadShot(State& s,ID3D11DeviceContext* context) {
    std::unique_ptr<Shot> shot;
    if(s.mapping) {
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr=context->Map(s.staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&m);
        if(hr==DXGI_ERROR_WAS_STILL_DRAWING && ++s.mapping<600)return;
        if(SUCCEEDED(hr)) {
            try {
                shot=std::make_unique<Shot>();
                shot->w=s.w;shot->h=s.h;
                shot->bgra.resize(static_cast<std::size_t>(s.w)*s.h*4);
                for(unsigned y=0;y<s.h;++y)
                    std::memcpy(shot->bgra.data()+static_cast<std::size_t>(y)*s.w*4,static_cast<const unsigned char*>(m.pData)+static_cast<std::size_t>(y)*m.RowPitch,static_cast<std::size_t>(s.w)*4);
                framepng::ToBgra(shot->bgra.data(),static_cast<std::size_t>(s.w)*s.h,s.layout);
            }catch(...){shot.reset();}
            context->Unmap(s.staging.Get(),0);
        }
        if(!shot){s.box.hasShot=false;s.box.shotLost=true;Log("FEEDBACK the picture could not be read (0x%08lX)",static_cast<unsigned long>(hr));}
        s.mapping=0;
        s.staging.Reset();
    }
    if(!shot && !s.wantLogs)return;
    s.courier.Pack(std::move(shot),s.wantLogs,Places());
    s.wantLogs=false;
}

void Open(State& s,IDXGISwapChain* chain,ID3D11Device* device,ID3D11DeviceContext* context) {
    if(s.open)return;
    s.open=true;s.draining=false;s.undrawn=0;
    edf::HoldInput(true);
    AcquireSRWLockExclusive(&eventLock);events.clear();ReleaseSRWLockExclusive(&eventLock);
    taking.store(true,std::memory_order_release);
    const bool fresh=StartsNew(s.box.draft,s.box.Blank());
    if(fresh) {
        s.box.Fresh();
        s.courier.Forget();
        s.where=WhereNow(s);
        Grab(s,chain,device,context);
    }
    s.box.focus=armory::focus::Focus{};
    if(s.box.draft.phase!=Phase::sending){s.wantLogs=true;s.box.draft.packing=true;}   // 接着写原来那份：画面留着，日志收新的
    s.toastUntil=0;
    Log("FEEDBACK open: %s, scene %s, mission %d, %s, picture %ux%u",fresh ? "a new draft" : "the kept draft",SceneName(s.where.scene),
        s.where.mission,s.where.online ? "online" : "offline",s.box.hasShot ? s.w : 0u,s.box.hasShot ? s.h : 0u);
}
void Close(State& s) noexcept {
    if(!s.open)return;
    s.open=false;s.draining=true;s.drainSince=GetTickCount64();
    s.held.Take();
    textInput.Open(window,false);
    Log("FEEDBACK closed: %zu characters kept, phase %d",s.box.editor.Text().size(),static_cast<int>(s.box.draft.phase));
}
void GiveBack(State& s) noexcept {
    if(!s.draining || (s.held.Any() && GetTickCount64()-s.drainSince<5000))return;
    s.draining=false;
    taking.store(false,std::memory_order_release);
    edf::HoldInput(false);
}
void Dispatch(State& s) {
    Letter l;
    l.version=Clipped(std::string(EDF6VC_VERSION " build ")+EDF6_BUILD_ID,kVersionMost);
    l.client=ClientLine(s.where,EDF6VC_VERSION,EDF6_BUILD_ID,WindowsName(),box::KindWord(s.box.kind));
    l.note=Utf8(s.box.editor.Text());
    if(s.box.editor.Blank())l.note=std::string("(no text) ")+box::KindWord(s.box.kind);
    l.withShot=s.box.withShot && s.box.hasShot;
    if(GetModuleHandleW(L"EDF6Autopilot.dll"))RefuseLiveServer();
    s.courier.Send(std::move(l));
}
void Send(State& s) {
    if(!s.box.draft.CanSend(s.box.Blank())){Log("FEEDBACK send refused: nothing written, the logs are not listed yet, or one is being sent");return;}
    if(!s.box.draft.Send(false))return;
    Log("FEEDBACK send: %zu characters, picture %d",s.box.editor.Text().size(),s.box.withShot && s.box.hasShot);
    Dispatch(s);
}
void Retake(State& s,IDXGISwapChain* chain,ID3D11Device* device,ID3D11DeviceContext* context) {
    if(!s.box.draft.Editable())return;
    s.where=WhereNow(s);
    Grab(s,chain,device,context);
    if(s.mapping)s.box.draft.packing=true;
}
// 后台的结果。
void Collect(State& s) {
    if(s.box.draft.packing && !s.mapping && !s.wantLogs) {
        const Ready r=s.courier.Look();
        if(!r.packing) {
            s.box.draft.Packed(r.ok);
            if(s.box.hasShot && !r.shot){s.box.hasShot=false;s.box.shotLost=true;Log("FEEDBACK the picture could not be encoded: it is not sent");}
            Log("FEEDBACK packed: ok %d, %zu files, logs %zu bytes, picture %zu bytes%s",r.ok,r.items.size(),r.zipSize,r.shotSize,r.jpeg ? " (jpeg)" : "");
        }
    }
    Outcome o;
    if(!s.courier.TakeDone(&o))return;
    s.box.draft.Done(o);
    Log("FEEDBACK result: %s id %ld, http %d, error %lu, result %d",o.result==Result::sent ? "sent" : "failed",o.id,o.status,o.error,static_cast<int>(o.result));
    if(o.result==Result::sent)s.courier.Forget();
    if(!s.open) {
        box::Say(o,s.toast,std::size(s.toast));
        s.toastBad=o.result!=Result::sent;
        s.toastUntil=GetTickCount64()+6000;
    }
}

// 测试的命令（EDF6VehicleCrew_FeedbackV1），渲染线程上做。
void Commands(State& s,IDXGISwapChain* chain,ID3D11Device* device,ID3D11DeviceContext* context) {
    std::vector<std::string> todo;
    AcquireSRWLockExclusive(&commandLock);
    todo.swap(commands);
    ReleaseSRWLockExclusive(&commandLock);
    for(const std::string& c:todo) {
        const std::size_t sp=c.find(' ');
        const std::string what=c.substr(0,sp),rest=sp==std::string::npos ? "" : c.substr(sp+1);
        if(what=="open")Open(s,chain,device,context);
        else if(what=="cancel")Close(s);
        else if(what=="send")Send(s);
        else if(what=="text") {
            std::wstring wide;      // 命令文件只有 ASCII：\n 换行，\uXXXX 其他字
            for(std::size_t i=0;i<rest.size();++i) {
                if(rest[i]=='\\' && i+1<rest.size() && rest[i+1]=='n'){wide+=L'\n';++i;}
                else if(rest[i]=='\\' && i+5<rest.size() && rest[i+1]=='u'){wide+=static_cast<wchar_t>(std::strtoul(rest.substr(i+2,4).c_str(),nullptr,16));i+=5;}
                else wide+=static_cast<wchar_t>(static_cast<unsigned char>(rest[i]));
            }
            if(s.box.draft.Editable())s.box.editor.Insert(wide);
        }
        else if(what=="clear"){if(s.box.draft.Editable())s.box.editor.Clear();}
        else if(what=="shot")s.box.withShot=rest!="0";
        else if(what=="kind")s.box.kind=(std::max)(-1,(std::min)(box::kKinds-1,std::atoi(rest.c_str())));
        else if(what=="url") {
            const unsigned short port=LoopbackPort(rest);
            if(port)UseTestServer(port);
            Log("FEEDBACK test server %s: %s",port ? "127.0.0.1" : "refused",port ? rest.c_str() : "only http://127.0.0.1:<port>");
        }
        else if(what!="state"){Log("FEEDBACK unknown command: %s",what.c_str());continue;}
        const char* phases[]={"writing","sending","failed","sent"};
        Log("FEEDBACK state: open %d, phase %s, characters %zu, kind %d, picture %d/%d, packing %d, last %d, id %ld, held %d, server %u, mouse %d/%d, mouse wanted %d/%d%s",
            s.open,phases[static_cast<int>(s.box.draft.phase)],s.box.editor.Text().size(),s.box.kind,s.box.withShot,s.box.hasShot,
            s.box.draft.packing,static_cast<int>(s.box.draft.last.result),s.box.draft.last.id,edf::InputHeld(),TestServer(),
            image[kFreeMouse],image[kShowCursor],mouse.WantFree(),mouse.WantShow(),mouse.Held() ? " (kept)" : "");
    }
}

struct Target { float w=0,h=0; uifit::Map map; float clientX=1,clientY=1; };
void Input(State& s,const Target& t,IDXGISwapChain* chain,ID3D11Device* device,ID3D11DeviceContext* context) {
    std::vector<Event> in;
    if(InFront())PadEvents();
    AcquireSRWLockExclusive(&eventLock);
    in.swap(events);
    ReleaseSRWLockExclusive(&eventLock);
    for(Event& e:in)
        if(e.kind==Event::Kind::press || e.kind==Event::Kind::release || e.kind==Event::Kind::wheel) {   // 客户区 -> 设计坐标
            e.x=(e.x*t.clientX-t.map.ox)/t.map.sx;
            e.y=(e.y*t.clientY-t.map.oy)/t.map.sy;
        }
    s.box.Files(static_cast<int>(s.courier.Look().items.size()));
    const box::Did did=s.box.Step(in);
    if(did.again){s.box.Fresh();s.courier.Forget();s.where=WhereNow(s);Grab(s,chain,device,context);s.wantLogs=true;s.box.draft.packing=true;}
    if(did.retake)Retake(s,chain,device,context);
    if(did.send)Send(s);
    if(did.close)Close(s);
    if(!s.open)return;
    const armory::skin::Rect a=box::kArea;
    textInput.Open(window,s.box.Typing(),POINT{static_cast<LONG>((t.map.ox+(a.x0+box::kPadIn)*t.map.sx)/t.clientX),
                                               static_cast<LONG>((t.map.oy+a.y1*t.map.sy)/t.clientY)});
}
// 框的缩略图：后台缩好的那张，换了就重做贴图。
void Thumb(State& s,ID3D11Device* device,const std::shared_ptr<const Shot>& thumb) noexcept {
    if(thumb!=s.thumb) {
        s.thumb=thumb;
        s.thumbView.Reset();
        if(thumb && thumb->w)s.thumbView.Attach(uigpu::MakeImage(device,reinterpret_cast<const std::uint32_t*>(thumb->bgra.data()),
                                                                static_cast<int>(thumb->w),static_cast<int>(thumb->h),s.renderer.Srgb()));
    }
    if(!s.thumbView)return;
    const armory::skin::Rect t=box::kThumb;
    const float tw=static_cast<float>(thumb->w),th=static_cast<float>(thumb->h),scale=(std::min)(t.W()/tw,t.H()/th),w=tw*scale,h=th*scale;
    s.renderer.Image(s.thumbView.Get(),t.x0+(t.W()-w)*0.5f,t.y0+(t.H()-h)*0.5f,t.x0+(t.W()+w)*0.5f,t.y0+(t.H()+h)*0.5f,0,0,1,1,s.box.withShot ? 0xFFFFFFFFu : 0x50FFFFFFu);
}
// 画成了（或没什么要画）：true。
bool Draw(State& s,IDXGISwapChain* chain,ID3D11Device* device,ID3D11DeviceContext* context) {
    const ULONGLONG now=GetTickCount64();
    const bool toast=!s.open && now<s.toastUntil;
    if(!s.open && !toast)return true;
    if(s.broken)return false;
    if(!s.view)s.view.reset(new armory::View());
    ComPtr<ID3D11Texture2D> colour;
    if(FAILED(CaptureBackBuffer(chain,&colour)) || !colour)return false;
    D3D11_TEXTURE2D_DESC d{};
    colour->GetDesc(&d);
    D3D11_RENDER_TARGET_VIEW_DESC rd{};
    rd.Format=framepng::ResolveFormat(d.Format);
    rd.ViewDimension=d.SampleDesc.Count>1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11RenderTargetView> target;
    if(FAILED(device->CreateRenderTargetView(colour.Get(),&rd,&target)))return false;
    s.view->Clear();
    s.view->open=true;
    const Ready r=s.open ? s.courier.Look() : Ready{};
    if(s.open) {
        wchar_t where[armory::kTextMost]{};
        if(s.windows.empty()){const std::string w=WindowsName();s.windows.assign(w.begin(),w.end());}
        box::Draw(s.box,r,box::About{WhereText(s.where,where,std::size(where)),L"" EDF6VC_VERSION L" (" EDF6_BUILD_ID L")",s.windows.c_str(),s.courier.Percent(),(now/530)%2==0},&s.view->layer[0]);
    }else armory::DrawToast(s.view->layer[0],s.toast,s.toastBad);
    ID3D11RenderTargetView* was[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    ID3D11DepthStencilView* depth=nullptr;
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,was,&depth);
    context->OMSetRenderTargets(1,target.GetAddressOf(),nullptr);
    s.renderer.SetFit(true);
    const auto begun=s.renderer.Begin(context,uigpu::Viewport{0,0,static_cast<float>(d.Width),static_cast<float>(d.Height)});
    if(begun==uigpu::Renderer::Begun::ok) {
        armory::Paint(s.renderer,s.labels,*s.view,hudtext::InUse(),++s.frame);
        if(s.open && s.box.hasShot)Thumb(s,device,r.thumb);
        s.renderer.End();
    }else if(begun==uigpu::Renderer::Begun::broken) {
        s.broken=true;
        Log("FEEDBACK the box cannot be drawn on this device: %s",s.renderer.Why());
    }
    context->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT,was,depth);
    for(ID3D11RenderTargetView* v:was)if(v)v->Release();
    if(depth)depth->Release();
    return begun==uigpu::Renderer::Begun::ok;
}
void Frame(State& s,IDXGISwapChain* chain) {
    const ULONGLONG now=GetTickCount64();
    const stepfresh::Step step=stepfresh::Now();
    if(step!=s.frameSeen) {     // 走了一步：在任务里。一下跳很多：场景结束或换关，还没有新的一步
        s.frameAt=s.frameSeen && step-s.frameSeen<stepfresh::kMissionGap/2 ? now : 0;
        s.frameSeen=step;
    }
    Subclass(chain);
    GiveBack(s);                // 这两件不等画面：画不成的时候输入和鼠标也要还得回去
    mouse.Frame(s.open);
    const Config& c=Cfg();
    const int key=c.feedbackKey;
    const bool down=key>0 && InFront() && Down(key) && !Down(VK_MENU),edge=down && !s.keyWas;
    s.keyWas=down;
    const bool want=asked.exchange(false) || (edge && !s.open);
    AcquireSRWLockShared(&commandLock);
    const bool told=!commands.empty();
    ReleaseSRWLockShared(&commandLock);
    if(!s.open && !s.draining && !want && !told && !s.box.draft.packing && s.box.draft.phase!=Phase::sending && now>=s.toastUntil)return;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if(FAILED(chain->GetDevice(IID_PPV_ARGS(&device))))return;
    device->GetImmediateContext(&context);
    if(want && c.feedback && !s.broken)Open(s,chain,device.Get(),context.Get());
    else if(edge && s.open && key>=VK_F1 && key<=VK_F24)Close(s);   // 功能键再按一次关；绑成字母时它是要打的字
    if(told)Commands(s,chain,device.Get(),context.Get());
    if(s.open) {
        DXGI_SWAP_CHAIN_DESC d{};
        RECT client{};
        Target t;
        if(SUCCEEDED(chain->GetDesc(&d)))t.w=static_cast<float>(d.BufferDesc.Width),t.h=static_cast<float>(d.BufferDesc.Height);
        t.map=uifit::Fit(t.w,t.h);
        if(window && GetClientRect(window,&client) && client.right>0 && client.bottom>0)t.clientX=t.w/static_cast<float>(client.right),t.clientY=t.h/static_cast<float>(client.bottom);
        if(t.w>0.f && t.h>0.f)Input(s,t,chain,device.Get(),context.Get());
    }
    // 在输入之后：刚备好的清单这一帧画出来，下一帧才能点发送
    ReadShot(s,context.Get());
    Collect(s);
    s.drawn=Draw(s,chain,device.Get(),context.Get());
}
// 看不见的框不能一直占着输入：连着这么多帧没画成就关掉，文字留着。
void Unseen(State& s) noexcept {
    if(s.drawn || !s.open){s.undrawn=0;return;}
    if(++s.undrawn<=30 && !s.broken)return;
    Log("FEEDBACK closed: the box could not be drawn for %d frames",s.undrawn);
    Close(s);
}
void OnPresent(void* chain) noexcept {
    if(closing.load(std::memory_order_acquire) || !ready.load(std::memory_order_acquire))return;
    State& s=*st;
    s.drawn=false;
    try{Frame(s,static_cast<IDXGISwapChain*>(chain));}
    catch(...) {
        static bool said=false;
        if(!said){said=true;Log("FEEDBACK out of memory this frame");}
    }
    Unseen(s);
}
// 游戏退出（应用析构之前，游戏线程）：停下上传，至多等两秒。
void OnShutdown() noexcept {
    closing.store(true,std::memory_order_release);
    edf::HoldInput(false);
    if(st)st->courier.Stop(2000);
}
}  // namespace

bool Available() noexcept { return ready.load() && Cfg().feedback; }
void Ask() noexcept { asked.store(true); }
bool Install() noexcept {
    if(!InstallHold()){Log("FEEDBACK off: the game's input code is not the stock one");return false;}
    st=new(std::nothrow) State();
    if(!st || !SwapFlipOverlay(&OnPresent)){Log("FEEDBACK off: the Present cannot be hooked");return false;}
    edf41c::AtGameShutdown(&OnShutdown);
    ready.store(true,std::memory_order_release);
    Log("FEEDBACK ready: key 0x%X, enabled %d, mouse release %d",Cfg().feedbackKey,Cfg().feedback,mouseOk);
    return true;
}
}  // namespace crew::feedback

// 测试插件的命令（tests/autopilot "feedback ..."）。没有带着 EDF6Autopilot 运行时不收。
extern "C" __declspec(dllexport) bool __cdecl EDF6VehicleCrew_FeedbackV1(const char* args) {
    using namespace crew::feedback;
    if(!args || !ready.load() || !GetModuleHandleW(L"EDF6Autopilot.dll"))return false;
    RefuseLiveServer();
    AcquireSRWLockExclusive(&commandLock);
    try{if(commands.size()<64)commands.emplace_back(args);}catch(...){}
    ReleaseSRWLockExclusive(&commandLock);
    return true;
}
