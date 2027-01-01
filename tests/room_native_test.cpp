// Real room_native.cpp over a room laid out as the game lays its own (HUiRoom +0x900, MemberInfo, User, control blocks) and
// a fake kick and a fake member panel list at their RVAs: the members' names by id, who is put out, whose menu opens. No game, no EOS.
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
// The room's PlayersGroup list: one panel a member, its user payload a MemberInfo (or something else).
unsigned char group[0x260]{};
Ctrl groupCtrl,panelCtrl[4];
alignas(16) unsigned char panel[4][0x210]{};
void* panels[2*4]{};
bool groupThere=true,casts=true;
int opened=-1,menus=0;
int __fastcall Find(unsigned char* self,const void* name) {
    const wchar_t* const text=*static_cast<const wchar_t* const*>(name);
    const auto* const n=static_cast<const std::size_t*>(name);
    Check(self==room && !std::wcscmp(text,L"PlayersGroup") && n[2]==std::wcslen(text) && n[3]>=8,"the group's name as the game's wstring");
    return groupThere ? 5 : -1;
}
void** __fastcall ListAt(unsigned char*,void** out,int at) {
    Check(at==5,"the index found");
    ++groupCtrl.uses;out[0]=group;out[1]=&groupCtrl;
    return out;
}
void* __cdecl Cast(void* payload,long,void* from,void* to,int) {
    Check(from==crew::image+0x206F960 && to==crew::image+0x206F990,"UserPayload -> MemberInfo");
    return casts ? payload : nullptr;
}
void __fastcall Profile(unsigned char* self,void*) {
    Check(self==room,"the room's own handler");
    ++menus;std::memcpy(&opened,group+0x228+0x20,4);
}
void Jump(unsigned rva,void* to) {
    unsigned char jump[12]{0x48,0xB8,0,0,0,0,0,0,0,0,0xFF,0xE0};
    Poke<void*>(jump+2,to);
    std::memcpy(crew::image+rva,jump,sizeof(jump));
}
void MemberMenus(Man& host,Man& twin,Man& twin2) {
    Check(!NativeMemberReady() && !OpenNativeMember(room,"0002cccc"),"the code not as expected: no menu");
    for(const Sig& sig:kMemberSigs)std::memcpy(crew::image+sig.rva,sig.bytes,sig.size);
    InstallRoomNative();
    Check(NativeMemberReady(),"the code as expected");
    Jump(0x839600,reinterpret_cast<void*>(&Find));Jump(0x89FB80,reinterpret_cast<void*>(&ListAt));
    Jump(0x12DA7AA,reinterpret_cast<void*>(&Cast));Jump(0x8FC790,reinterpret_cast<void*>(&Profile));
    Man* const men[]={&host,&twin,&twin2};
    for(int i=0;i<3;++i){panels[2*i]=panel[i];panels[2*i+1]=&panelCtrl[i];Poke<void*>(panel[i]+0x200,men[i]->info);}
    panels[6]=panel[3];panels[7]=&panelCtrl[3];   // an empty place: no payload
    Poke<void*>(group+0x228+8,panels);Poke<std::size_t>(group+0x228+0x18,4);Poke<std::int32_t>(group+0x228+0x20,-1);
    const auto cursor=[]{std::int32_t at=0;std::memcpy(&at,group+0x228+0x20,4);return at;};
    Check(OpenNativeMember(room,"0002cccc") && menus==1 && opened==2,"his panel's menu, not his namesake's");
    Check(cursor()==-1 && groupCtrl.uses==1,"the cursor put back, the group's reference given back");
    Check(!OpenNativeMember(room,"0002eeee") && menus==1 && cursor()==-1,"nobody of that id");
    panelCtrl[2].uses=0;
    Check(!OpenNativeMember(room,"0002cccc") && menus==1,"his panel is gone");
    panelCtrl[2].uses=1;casts=false;
    Check(!OpenNativeMember(room,"0002cccc") && menus==1,"a payload that is no member");
    casts=true;groupThere=false;
    Check(!OpenNativeMember(room,"0002cccc") && menus==1 && groupCtrl.uses==1,"no such list");
    Check(!OpenNativeMember(room,"") && !OpenNativeMember(nullptr,"0002cccc"),"nobody named");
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
    MemberMenus(host,twin,twin2);
    std::printf("room_native_test: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
