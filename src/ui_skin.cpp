// The installed stock UI textures read once: ui_skin.h.
#include "ui_skin.h"
#include "ui_skin_logic.h"
#include "config.h"
#include "plugin_log.h"

#include <Windows.h>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <new>

namespace crew::uiskin {
namespace {

struct Loaded {
    bool ok=false;
    Image images[kPieces*kSets]{};
};

std::uint32_t U32(const unsigned char* p) noexcept {
    std::uint32_t v;
    std::memcpy(&v,p,4);
    return v;
}

// <the ini's folder>\EDF6VehicleCrew.uiskin.bin into `out`; false (logged) when it cannot be.
bool PathOf(wchar_t* out,std::size_t cap) noexcept {
    const wchar_t* ini=ConfigPath();
    wchar_t* slash=nullptr;
    if(!ini || wcscpy_s(out,cap,ini) || !(slash=wcsrchr(out,L'\\'))) {
        Log("UISKIN the plugin's folder is not known: the stock pieces are not drawn");
        return false;
    }
    slash[1]=0;
    wchar_t name[64]{};
    for(std::size_t i=0;kFile[i] && i+1<std::size(name);++i)name[i]=static_cast<wchar_t>(kFile[i]);
    if(wcscat_s(out,cap,name)){Log("UISKIN the skin file's path is too long: the stock pieces are not drawn");return false;}
    return true;
}

void Load(Loaded* l) noexcept {
    wchar_t path[MAX_PATH];
    if(!PathOf(path,std::size(path)))return;
    HANDLE f=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(f==INVALID_HANDLE_VALUE) {
        Log("UISKIN %ls missing (error %lu): the stock pieces are not drawn (reinstall)",path,GetLastError());
        return;
    }
    LARGE_INTEGER size{};
    unsigned char* data=nullptr;
    DWORD got=0;
    const bool read=GetFileSizeEx(f,&size) && size.QuadPart>kHeaderBytes && size.QuadPart<(64ll<<20) &&
                    (data=new(std::nothrow) unsigned char[static_cast<std::size_t>(size.QuadPart)])!=nullptr &&
                    ReadFile(f,data,static_cast<DWORD>(size.QuadPart),&got,nullptr) && got==size.QuadPart;
    CloseHandle(f);
    if(!read){Log("UISKIN %ls could not be read: the stock pieces are not drawn",path);delete[] data;return;}
    const std::size_t n=static_cast<std::size_t>(size.QuadPart);
    const int count=static_cast<int>(U32(data+8));
    if(U32(data)!=kMagic || U32(data+4)!=kFormat || count!=kPieces*kSets ||
       n<static_cast<std::size_t>(kHeaderBytes)+static_cast<std::size_t>(count)*kEntryBytes) {
        Log("UISKIN %ls is not format %u with %d textures: the stock pieces are not drawn (reinstall)",path,kFormat,
            kPieces*kSets);
        delete[] data;
        return;
    }
    Image images[kPieces*kSets]{};
    for(int i=0;i<count;++i) {
        const unsigned char* e=data+kHeaderBytes+static_cast<std::size_t>(i)*kEntryBytes;
        char name[kNameBytes+1]{};
        std::memcpy(name,e,kNameBytes);
        const std::uint32_t w=U32(e+kNameBytes), h=U32(e+kNameBytes+4), at=U32(e+kNameBytes+8);
        const std::size_t bytes=static_cast<std::size_t>(w)*h*4;
        const Geometry g=GeometryOf(static_cast<Piece>(i/kSets+1),i%kSets);
        if(std::strcmp(name,kTextures[i].file)!=0 || static_cast<int>(w)!=g.w || static_cast<int>(h)!=g.h || (at&3) ||
           at>n || bytes>n-at) {
            Log("UISKIN %ls: texture %d is not %s %dx%d: the stock pieces are not drawn (reinstall)",path,i,
                kTextures[i].file,g.w,g.h);
            delete[] data;
            return;
        }
        images[i]=Image{static_cast<int>(w),static_cast<int>(h),reinterpret_cast<const std::uint32_t*>(data+at)};
    }
    for(int i=0;i<count;++i)l->images[i]=images[i];
    l->ok=true;   // `data` kept for the process (the images point into it)
    Log("UISKIN %ls: %d stock textures",path,count);
}

Loaded& Get() noexcept {
    static Loaded loaded;
    static std::once_flag once;
    try { std::call_once(once,[]{ Load(&loaded); }); } catch(...) {}
    return loaded;
}

}  // namespace

bool ImageOf(int index,Image* out) noexcept {
    if(index<0 || index>=kPieces*kSets)return false;
    const Loaded& l=Get();
    if(!l.ok)return false;
    *out=l.images[index];
    return true;
}

}  // namespace crew::uiskin
