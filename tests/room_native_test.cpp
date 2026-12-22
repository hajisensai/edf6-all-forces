// Real room_native.cpp over a room laid out as the game lays its own (HUiRoom +0x900, MemberInfo, User, control blocks) and
// a fake kick at its RVA: the members' names by id, and who is put out. No game, no EOS.
// Link with /Gy and /OPT:REF.
#include <Windows.h>
namespace { HMODULE FakeEos(const wchar_t*) noexcept;FARPROC FakeProc(HMODULE,const char*) noexcept; }
#define GetModuleHandleW FakeEos
#define GetProcAddress FakeProc
#include "../src/room_native.cpp"
#undef GetModuleHandleW
#undef GetProcAddress
#include <cstdio>
#include <vector>

namespace crew {
unsigned char* image=nullptr;
void Log(const char*,...) noexcept {}
}
namespace {
using namespace crew::roomnative;
int failures=0,checks=0;
void Check(bool ok,const char* what) { ++checks;if(!ok){++failures;std::printf("FAIL %s\n",what);} }

int __cdecl ToText(void* puid,char* out,std::int32_t* length) {   // the handle is the text's address
    const auto n=static_cast<std::int32_t>(std::strlen(static_cast<const char*>(puid)))+1;
    if(*length<n)return 1;
    std::memcpy(out,puid,static_cast<std::size_t>(n));*length=n;
    return 0;
}
HMODULE FakeEos(const wchar_t*) noexcept { return reinterpret_cast<HMODULE>(0x1000); }
FARPROC FakeProc(HMODULE,const char*) noexcept { return reinterpret_cast<FARPROC>(&ToText); }

template<class T> void Poke(unsigned char* at,T v) { std::memcpy(at,&v,sizeof(v)); }
struct Ctrl { void** vt=nullptr;long uses=1,weaks=1; };
struct Man {
    alignas(16) unsigned char info[0x100]{};
    alignas(16) unsigned char user[0x100]{};
    Ctrl infoCtrl,userCtrl;
    char id[40]{};
    std::wstring name;
    Man(const char* who,const wchar_t* called) : name(called) {
        strcpy_s(id,who);
        Poke<void*>(user+0x18,id);
        info[0x10]=1;
        // std::wstring at +0x18: its text in place up to 7 characters, on the heap past them
        if(name.size()<8){std::memcpy(info+0x18,name.c_str(),(name.size()+1)*2);Poke<std::size_t>(info+0x30,7);}
        else{Poke<const wchar_t*>(info+0x18,name.c_str());Poke<std::size_t>(info+0x30,name.capacity());}
        Poke<std::size_t>(info+0x28,name.size());
        Poke<void*>(info+0x98,user);Poke<void*>(info+0xA0,&userCtrl);
    }
};
unsigned char room[0x1000]{},impl[0x100]{},core[0x200]{};
void* list[2*8]{};
void Members(std::initializer_list<Man*> men) {
    int n=0;
    for(Man* m:men){list[2*n]=m->info;list[2*n+1]=&m->infoCtrl;++n;}
    Poke<void*>(room+0x900,list);Poke<std::size_t>(room+0x908,8);Poke<std::size_t>(room+0x910,static_cast<std::size_t>(n));
}
const unsigned char* kicked=nullptr;
int kicks=0;
void __fastcall Kick(unsigned char* roomImpl,void** user,unsigned char flag) {
    ++kicks;kicked=static_cast<const unsigned char*>(user[0]);
    Check(roomImpl==impl && flag==0,"the room it is asked of");
    --static_cast<Ctrl*>(user[1])->uses;   // the shared_ptr is the callee's
}
}  // namespace

int main() {
    constexpr std::size_t kImage=0x2200000;
    crew::image=static_cast<unsigned char*>(VirtualAlloc(nullptr,kImage,MEM_RESERVE|MEM_COMMIT,PAGE_EXECUTE_READWRITE));
    if(!crew::image)return 1;
    unsigned char jump[12]{0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};   // mov rax,imm64; jmp rax
    Poke<void*>(jump+2,reinterpret_cast<void*>(&Kick));
    std::memcpy(crew::image+0x12BE770,jump,sizeof(jump));
    Poke<void*>(crew::image+0x20B2AC0,core+0x98);
    Poke<void*>(core+0xC0,impl);
    InitializeCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(room+0xA88));
    InstallRoomNative();
    room[0x9D4]=1;

    Man host("0002aaaa",L"Host"),twin("0002bbbb",L"\x540C\x540D"),twin2("0002cccc",L"\x540C\x540D"),longName("0002dddd",L"A Name Past Seven");
    Members({&host,&twin,&twin2,&longName});
    static NativeRoomState st;
    ReadNativeRoom(room,&st);
    Check(st.valid && st.memberCount==4,"every member read");
    Check(!std::strcmp(st.member[0].id,"0002aaaa") && !std::wcscmp(st.member[0].name,L"Host"),"a short name");
    Check(!std::strcmp(st.member[3].id,"0002dddd") && !std::wcscmp(st.member[3].name,L"A Name Past Seven"),"a long name");

    Check(KickNativeMember(room,"0002cccc") && kicks==1 && kicked==twin2.user,"the one of that id, not his namesake");
    Check(twin2.userCtrl.uses==1,"the reference given over");
    Members({&host,&longName,&twin2});   // rows moved
    Check(KickNativeMember(room,"0002dddd") && kicked==longName.user,"wherever he is now");
    kicks=0;
    Check(!KickNativeMember(room,"0002bbbb") && kicks==0,"he left: nobody is put out");
    Check(!KickNativeMember(room,"") && !KickNativeMember(room,nullptr) && kicks==0,"nobody named");
    longName.userCtrl.uses=0;
    Check(!KickNativeMember(room,"0002dddd") && kicks==0 && longName.userCtrl.uses==0,"his User is gone: not brought back");
    room[0x9D4]=0;
    Check(!KickNativeMember(room,"0002cccc") && kicks==0,"the sortie is locked in");
    Poke<std::size_t>(room+0x910,99);
    ReadNativeRoom(room,&st);
    Check(st.memberCount==0,"a count past the list's room is not read");
    std::printf("room_native_test: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
