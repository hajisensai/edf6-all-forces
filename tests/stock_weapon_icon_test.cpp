// Run the installed UI's own weak acquire and release on private data.
#define NOMINMAX
#include <Windows.h>
#include "stock_weapon_icon.h"
#include "umbra_property.h"
#include <cstdio>
#include <initializer_list>

namespace {
namespace icon=crew::weaponicon;
unsigned checks=0,failed=0,found=0;
void Check(bool ok,const char* why) {
    ++checks;
    if(!ok){++failed;std::fprintf(stderr,"FAIL %s\n",why);}
}
struct Count {void* table=nullptr;long owners=1;long weak=1;};
icon::Ref* __fastcall Lookup(void* owner,icon::Ref* dst,const void* key) {
    ++found;
    *dst={owner,const_cast<void*>(key)};
    return dst;
}
void Run(unsigned char* image) {
    for(const auto& piece:icon::kVersion) {
        Check(icon::Same(image,piece),"verified native layout");
        auto other=piece;other.fnv^=1;
        Check(!icon::Same(image,other),"mismatched fingerprint refused");
    }
    namespace vis=crew::visibility;
    for(const auto bad:{0,1,2,3}) {
        int site=0;
        const auto allow=vis::Known([&](unsigned rva,const unsigned char* bytes,std::size_t n) noexcept {
            return ++site!=bad && !std::memcmp(image+rva,bytes,n);
        });
        Check(allow==(bad==0),"property publisher and original import signature");
    }
    int alive=0;
    for(int property=-1;property<5;++property)for(bool enabled:{false,true}) {
        int calls=0;
        const auto invoke=[&](void* value,int p,bool e) noexcept {
            ++calls;Check(value==&alive && p==property && e==enabled,"visibility flags preserved");
        };
        Check(!vis::Set(nullptr,property,enabled,invoke) && calls==0,"detached node never queues a null parent");
        Check(vis::Set(&alive,property,enabled,invoke) && calls==1,"active node forwarded once");
    }
    if(failed)return;
    auto acquire=reinterpret_cast<icon::Lock>(image+icon::kLock);
    auto release=reinterpret_cast<icon::Release>(image+icon::kRelease);
    int a=1,b=2,k=3;
    Count owner,other,expired;
    expired.owners=0;
    icon::Ref live{&a,&owner},second{&b,&other},dead{&a,&expired},empty{},noImage{nullptr,&other};
    icon::Frame* top=nullptr;
    icon::Ref out{&b,&k};bool wait=false;
    const auto find=[&](void* gauge,const icon::Ref& weak) {
        return icon::Find(top,gauge,&out,&k,&weak,acquire,&Lookup,wait);
    };
    Check(find(&a,live)==&out && wait && !out.object && !out.control && !found,"no layout lifetime");
    {
        icon::Frame scope(top,&a,release);
        Check(find(&a,empty)==&out && wait && !out.object && !out.control,"missing control at the first HUD draw");
        Check(find(&a,dead)==&out && wait && !out.object && !expired.owners && !found,"retired image not resurrected");
        Check(find(&b,live)==&out && wait && owner.owners==1,"foreign layout");
        Check(find(&a,live)==&out && !wait && out.object==&a && out.control==&k && found==1,"late binding reaches original lookup");
        Check(owner.owners==2 && owner.weak==1,"strong reference until layout returns");
        Check(find(&a,live)==&out && !wait && owner.owners==2 && found==2,"no duplicate lease");
        Check(find(&a,second)==&out && wait && other.owners==1 && found==2,"changed image deferred");
        {
            icon::Frame inner(top,&b,release);
            Check(find(&b,second)==&out && !wait && out.object==&b && found==3 && other.owners==2,"independent nested layout");
        }
        Check(top==&scope && other.owners==1 && owner.owners==2,"original scope restored");
    }
    Check(!top && owner.owners==1 && owner.weak==1,"balanced original reference");
    {
        icon::Frame scope(top,&b,release);
        Check(find(&b,noImage)==&out && wait && !out.object && !out.control && found==3,"null alias deferred");
    }
    Check(other.owners==1 && other.weak==1,"balanced null alias");
    for(unsigned i=0;i<4096;++i) {
        icon::Frame scope(top,&a,release);
        Check(find(&a,(i&1)?dead:live)==&out && wait==bool(i&1) && owner.owners==((i&1)?1:2),"HUD alternating availability");
    }
    Check(!top && owner.owners==1 && !expired.owners && found==2051,"no leaked pin");
}
}

int wmain(int argc,wchar_t** argv) {
    if(argc!=2 || !*argv[1] || GetFileAttributesW(argv[1])==INVALID_FILE_ATTRIBUTES)return 77;
    const HMODULE h=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    if(!h)return 1;
    auto* image=reinterpret_cast<unsigned char*>(h);
    const auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
    const auto nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+dos->e_lfanew);
    if(nt->FileHeader.TimeDateStamp!=0x678CCB46 || nt->OptionalHeader.SizeOfImage<0x17FD168)return 1;
    Run(image);
    FreeLibrary(h);
    std::printf("stock_weapon_icon_test %u checks %u errors\n",checks,failed);
    return failed ? 1 : 0;
}
