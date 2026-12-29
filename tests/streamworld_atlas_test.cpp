#include "streamworld_atlas.h"
#include "streamworld_atlas_logic.h"
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <string>

namespace {
unsigned total=0,failed=0;
void Check(bool ok,const char* label) {
    ++total;
    if(!ok){std::printf("FAIL: %s\n",label);++failed;}
}
} // namespace
int main(int argc,char** argv) {
    using namespace crew::streamatlas::detail;
    Check(crew::streamatlas::IsArraySite(kColourSite.call) && crew::streamatlas::IsArraySite(kNormalSite.call) &&
          !crew::streamatlas::IsArraySite(0x152E91),"only the two map pack FMEX material lookups");
    for(unsigned i=0;i<100;++i) {
        const auto model=std::wstring(L"edf6sw_blk_")+(i<10 ? L"0" : L"")+std::to_wstring(i)+L".fmep";
        Check(UsesPrivate(model,L"IG_HEIGEN601"),"mixed slot");
        Check(UsesPrivate(model,L"app:/Map/AF_STEELTIDE.mac"),"big map slot");
        Check(!UsesPrivate(model,L"app:/map/af_stream_range.MAC"),"original range");
    }
    Check(!UsesPrivate(L"town.fmep",L"IG_HEIGEN601.MAC"),"town kept");
    Check(!UsesPrivate(L"edf6sw_blk_01.fmep",L""),"map absent");
    Check(!IsSlot(L"edf6sw_blk_01.hkt"),"no collision name");
    Check(IsSlot(L"edf6sw_blk_100.fmep") && IsSlot(L"EDF6SW_BLK_143"),"last Steel Tide slots");
    Check(!IsSlot(L"edf6sw_blk_144.fmep") && !IsSlot(L"edf6sw_blk_099"),"outside pool or noncanonical number");
    Check(!IsSlot(L"edf6sw_blk_10a.fmep") && !IsSlot(L"edf6sw_blk_100.fmep.fmep"),"invalid extended slot");
    Check(!IsSlot(L"edf6sw_blk_0A.fmep"),"alphabetic");
    Check(!IsSlot(L"map_edf6sw_blk_99.fmep"),"prefix");
    Check(IsSlot(L"MAP\\EDF6SW_BLK_99.FMEP"),"upper case");
    Check(IsSlot(L"EDF6SW_BLK_01"),"already stripped");
    Check(Identify(L"|afsw|_color.dds")==Array::colour && Identify(L"|AFSW|_NORMAL.DDS")==Array::normal,"two private names");
    Check(Identify(L"afswtex_color.dds")==Array::original && Identify(L"AF_STEELTIDE_normal.dds")==Array::original,
          "original legitimate names always handled by the map");
    Check(Identify(L"|afsw|_normal.dds.extra")==Array::original,"exact names only");
    Check(!Supported([](unsigned rva,const unsigned char*,std::size_t){return rva!=kNormalSite.context;}),
          "partial support must not introduce any private keys");
    if(argc>1 && argv[1][0]) {
        HMODULE lib=LoadLibraryExA(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
        Check(lib!=nullptr,"read game image without running it");
        if(lib) {
            const auto* image=reinterpret_cast<const unsigned char*>(lib);
            const auto* pe=reinterpret_cast<const IMAGE_NT_HEADERS64*>(image+reinterpret_cast<const IMAGE_DOS_HEADER*>(image)->e_lfanew);
            Check(Supported([&](unsigned pos,const unsigned char* data,std::size_t length){
                if(pos+length>pe->OptionalHeader.SizeOfImage || std::memcmp(image+pos,data,length)) {
                    std::printf("signature mismatch at %#x\n",pos);return false;
                }
                return true;
            }),"all FMEX call sites, texture slot and archive contract");
            FreeLibrary(lib);
        }
    }
    std::printf("streamworld atlas: %u checks, %u failed\n",total,failed);
    return failed ? 1 : 0;
}
