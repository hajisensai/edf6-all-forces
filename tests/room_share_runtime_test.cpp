// Real room_share.cpp joins of a pasted invitation over the game's invitation object: what is said is what was done, and
// one already on its way (looked up, or found and not taken yet) is not asked again. No game, Steam or clipboard.
#include "../src/room_share.cpp"
#include <cstdio>

namespace crew {
unsigned char* image=nullptr;
void Log(const char*,...) noexcept {}
namespace nativedialog {
bool NativeDialogReady() noexcept {return false;}
bool OpenDialog(const wchar_t*,const Button*,int,int,Handle*) noexcept {return false;}
bool DialogAlive(const Handle&) noexcept {return false;}
void CloseDialog(Handle&) noexcept {}
void ForgetDialog(Handle&) noexcept {}
}
}

namespace {
using namespace crew;
using namespace crew::roomshare;
int checks=0,failures=0,asked=0;
std::uint64_t askedLobby=0;
unsigned char invitation[0x100]{};
void Check(bool good,const char* why) {
    ++checks;
    if(!good){++failures;std::printf("FAIL: %s\n",why);}
}
// 0x7C6190: one being looked up drops the next; else pending=1, found=0, nothing kept.
void __fastcall Handler(void*,JoinRequest* request) {
    if(invitation[kInvitationPending])return;
    ++asked;askedLobby=request->lobby;
    invitation[kInvitationPending]=1;invitation[kInvitationFound]=0;
    std::memset(invitation+kInvitationSize,0,8);
}
void LookedUp() { invitation[kInvitationPending]=0;invitation[kInvitationFound]=1;invitation[kInvitationSize]=0x10; }
}

int main() {
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x20C0000,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    if(!image){std::puts("FAIL: image allocation");return 2;}
    unsigned char jump[12]={0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    void* const to=reinterpret_cast<void*>(&Handler);
    std::memcpy(jump+2,&to,sizeof(to));
    std::memcpy(image+kJoinRequested,jump,sizeof(jump));
    constexpr std::uint64_t kMe=0x0110000100ABCDEFull;
    Parsed p{};p.lobby=0x0186000012345678ull;
    wchar_t note[320]{};
    Check(!JoinPasted(p,kMe,note,320) && !std::wcscmp(note,Say(kNotReady)),"no invitation object yet: not joined");
    void* const at=invitation;
    std::memcpy(image+kInvitationGlobal,&at,sizeof(at));
    Check(!JoinPasted(p,0,note,320) && !asked && !std::wcscmp(note,Say(kNotReady)),"no Steam ID: not joined");

    Check(JoinPasted(p,kMe,note,320) && asked==1 && askedLobby==p.lobby,"joined");
    Check(std::wcsstr(note,L"AF") && !std::wcschr(note,L'?') && !std::wcschr(note,L'\uFF1F'),"said as done, not asked");
    Check(!JoinPasted(p,kMe,note,320) && asked==1 && !std::wcscmp(note,Say(kBusy)),"pasted again while it is looked up: not again");
    LookedUp();
    Check(!JoinPasted(p,kMe,note,320) && asked==1 && !std::wcscmp(note,Say(kBusy)),"found, the script about to take it: not again");
    std::memset(invitation+kInvitationSize,0,8);   // taken, or cancelled
    strcpy_s(p.direct,"1.2.3.4:5 6.7.8.9:1");
    Check(JoinPasted(p,kMe,note,320) && asked==2,"over (it failed, say): may be joined again");
    Check(std::wcsstr(note,L"1.2.3.4:5") && !std::wcsstr(note,L"6.7.8.9") && !std::wcschr(note,L'?') && !std::wcschr(note,L'\uFF1F'),
          "with its first direct address, said as done");
    for(const Text* t:{&kJoining,&kJoiningDirect})for(const wchar_t* line:t->t)
        Check(!std::wcschr(line,L'?') && !std::wcschr(line,L'\uFF1F') && std::wcschr(line,L'\u2026'),"every language: a statement");
    std::printf("room share runtime: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
