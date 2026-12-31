// Stands in for EDF6Coop.dll in plugin_install_order_test: its hit authority's two hooks, written the way
// edf-coop-stable's multislot/src/midhook.cpp (MidThunkCode) and hitauthgame.cpp (InstallHitAuthority) write them. They are
// the only code of the game it changes that this plugin's checks read. Built as EDF6Coop.dll: the plugin asks whose the
// handler is.
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace {
using Code=std::vector<unsigned char>;
void Append(Code& c,std::initializer_list<unsigned char> b) { c.insert(c.end(),b.begin(),b.end()); }
void Append64(Code& c,std::uint64_t v) {
    const auto at=c.size();
    c.resize(at+8);
    std::memcpy(c.data()+at,&v,8);
}
void Handler(void*) {}
Code Thunk(std::uint64_t handler,const unsigned char* displaced,std::size_t size,std::uint64_t resume) {
    Code c;
    Append(c,{0x50,0x48,0xB8});
    Append64(c,resume);
    Append(c,{0x48,0x87,0x04,0x24});
    Append(c,{0x50,0x51,0x52,0x53,0x55,0x56,0x57});
    for(unsigned char r=0x50;r<0x58;++r)Append(c,{0x41,r});
    Append(c,{0x9C,0x48,0x83,0xEC,0x60,0x48,0x8B,0xDC,0x0F,0x11,0x04,0x24});
    for(unsigned char i=1;i<6;++i)Append(c,{0x0F,0x11,static_cast<unsigned char>(0x44+8*i),0x24,static_cast<unsigned char>(16*i)});
    Append(c,{0x48,0x8B,0xCC,0x48,0x83,0xE4,0xF0,0x48,0x83,0xEC,0x20,0x48,0xB8});
    Append64(c,handler);
    Append(c,{0xFF,0xD0,0x48,0x8B,0xE3,0x0F,0x10,0x04,0x24});
    for(unsigned char i=1;i<6;++i)Append(c,{0x0F,0x10,static_cast<unsigned char>(0x44+8*i),0x24,static_cast<unsigned char>(16*i)});
    Append(c,{0x48,0x83,0xC4,0x60,0x9D});
    for(unsigned char r=0x5F;r>=0x58;--r)Append(c,{0x41,r});
    Append(c,{0x5F,0x5E,0x5D,0x5B,0x5A,0x59,0x58,0x48,0x8D,0x64,0x24,0x08});
    c.insert(c.end(),displaced,displaced+size);
    Append(c,{0xFF,0x25,0,0,0,0});
    Append64(c,resume);
    return c;
}
}

extern "C" __declspec(dllexport) bool InstallHooks(unsigned char* image) {
    constexpr unsigned char stock[]{0x48,0x89,0x5C,0x24,0x10};
    unsigned char* page=nullptr;
    for(auto at=(reinterpret_cast<std::uintptr_t>(image)&~0xFFFFull)-0x10000;!page && at>0x10000;at-=0x10000)
        page=static_cast<unsigned char*>(VirtualAlloc(reinterpret_cast<void*>(at),0x1000,MEM_RESERVE|MEM_COMMIT,
                                                      PAGE_EXECUTE_READWRITE));
    if(!page)return false;
    for(unsigned site:{0x54AA50u,0x54D770u}) {
        auto* const at=image+site;
        if(std::memcmp(at,stock,5)!=0)return false;
        const auto code=Thunk(reinterpret_cast<std::uint64_t>(&Handler),stock,5,reinterpret_cast<std::uint64_t>(at+5));
        std::memcpy(page,code.data(),code.size());
        const auto delta=page-(at+5);
        const auto rel=static_cast<std::int32_t>(delta);
        DWORD old;
        if(rel!=delta || !VirtualProtect(at,5,PAGE_EXECUTE_READWRITE,&old))return false;
        at[0]=0xE9;
        std::memcpy(at+1,&rel,4);
        VirtualProtect(at,5,old,&old);
        page+=0x200;
    }
    return true;
}
