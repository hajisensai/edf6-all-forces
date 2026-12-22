// The text box's window half (src/ime_window.h) on a real, never shown window made as the game makes its own: no input
// context, the WM_IME_* messages swallowed by its procedure. Pure rules: armory_walk_test.cpp.
#include "../src/ime_window.h"
#include <cstdio>
#include <string>

namespace {
int failures=0,checks=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failures;std::printf("FAIL %s\n",what);} }
crew::ime::TextInput input,other;   // armory.cpp's and worldmap.cpp's
bool taking=false;       // the box is open: WM_CHAR is ours (armory.cpp WindowProc)
int swallowed=0;
LRESULT CALLBACK Proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    LRESULT answer=0;
    if(input.Message(w,msg,wp,lp,&answer) || other.Message(w,msg,wp,lp,&answer))return answer;
    if(taking && msg==WM_CHAR){input.Put(static_cast<wchar_t>(wp));return 0;}
    if((msg>=WM_IME_STARTCOMPOSITION && msg<=WM_IME_COMPOSITION) || msg==WM_IME_CHAR){++swallowed;return 0;}   // the game's hook 0x7D2C40
    return DefWindowProcW(w,msg,wp,lp);
}
void Pump() { MSG m;while(PeekMessageW(&m,nullptr,0,0,PM_REMOVE))DispatchMessageW(&m); }
bool Has(HWND w) { const HIMC c=ImmGetContext(w);if(c)ImmReleaseContext(w,c);return c!=nullptr; }
void Set(HWND w,bool box) { taking=box;input.Open(w,box,POINT{10,20});Pump(); }
}  // namespace

int main() {
    WNDCLASSW cls{};
    cls.lpfnWndProc=Proc;cls.hInstance=GetModuleHandleW(nullptr);cls.lpszClassName=L"edf6_ime_window_test";
    RegisterClassW(&cls);
    const HWND w=CreateWindowW(cls.lpszClassName,L"",WS_POPUP,0,0,64,64,nullptr,nullptr,cls.hInstance,nullptr);
    if(!w){std::printf("no window: %lu\n",GetLastError());return 1;}
    const bool imm=Has(w);   // a session without input contexts at all: that part cannot be asked
    ImmAssociateContext(w,nullptr);
    Pump();

    Set(w,true);
    if(imm)Check(Has(w),"the open box has an input context");
    else std::printf("no input contexts in this session: association not checked\n");
    SendMessageW(w,WM_IME_STARTCOMPOSITION,0,0);
    Check(swallowed==0,"the game's procedure gets the composition while the box is open");
    Check(input.Holds(true,true),"composing: the keys are the input method's");
    const std::wstring phrase=L"\x5168\x519B\x51FA\x51FB\x5168\x519B\x51FA\x51FB\x5168\x519B";
    for(const wchar_t c:phrase)SendMessageW(w,WM_IME_CHAR,c,1);
    SendMessageW(w,WM_IME_ENDCOMPOSITION,0,0);
    Pump();
    wchar_t out[crew::ime::kTypedMost];
    const int n=input.Take(out,true);
    Check(std::wstring(out,n)==phrase,"the committed text comes as characters, all of it");
    Check(input.Holds(true,true),"the key that ended it is still down");
    Check(!input.Holds(true,false) && !input.Holds(true,true),"let go: the next press is the page's");

    SendMessageW(w,WM_IME_STARTCOMPOSITION,0,0);
    SendMessageW(w,WM_KILLFOCUS,0,0);
    input.Holds(true,false);
    Check(!input.Holds(true,true),"the focus lost: not composing");

    SendMessageW(w,WM_IME_STARTCOMPOSITION,0,0);
    Set(w,false);
    input.Holds(false,false);
    Check(!input.Holds(false,true),"the box closed: not composing");
    if(imm)Check(!Has(w),"the closed box gives the window back as it was");
    SendMessageW(w,WM_IME_STARTCOMPOSITION,0,0);
    Check(swallowed==1,"closed: the messages are the game's");
    Set(w,true);
    Check(!input.Holds(true,true),"opened again: not composing");
    Set(w,false);
    if(imm){   // two boxes that overlap, the first closed last: the window is given back once, by the last of them
        other.Open(w,true);Pump();
        Set(w,true);
        other.Open(w,false);Pump();
        Check(Has(w),"the other box closed: this one keeps the input method");
        Set(w,false);
        Check(!Has(w),"both closed: the window is as it was");
    }
    DestroyWindow(w);
    std::printf("ime_window_test: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
