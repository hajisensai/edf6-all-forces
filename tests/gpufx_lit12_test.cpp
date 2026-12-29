// Driver-independent material contracts by default. Offline DX11/12
// runs read only the user's local programs and never load the game DLL.
#include "gpufx/gpufx_lit12.h"
#include "gpufx/gpufx_shared12.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::lit12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("lit12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("lit12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    REQUIRE(!Identify(nullptr,0) && !Identify("DXBC",4) && !Pair(0,0));
    Vertex data[8]{};
    UINT16 ids[10]{0,1,2,3,3,4,4,5,6,7};
    Strip strip{data,ids,8,10};
    REQUIRE(strip.Valid());ids[3]=6;REQUIRE(!strip.Valid());ids[3]=3;
    strip.count=4004;REQUIRE(!strip.Valid());strip.count=8;strip.elements=9;REQUIRE(!strip.Valid());
    for(const auto& p:profiles)REQUIRE(Pair(p.vs.hash,p.ps.hash)==&p && !Pair(p.ps.hash,p.vs.hash));
    REQUIRE(!Pair(profiles[0].vs.hash,profiles[1].ps.hash));
    return true;
}
struct Original {
    Program programs[4]{};
    std::vector<unsigned char> bytes[4];
    bool Load(const char* path) {
        for(UINT i=0;i<std::size(profiles);++i) {
            programs[2*i]=profiles[i].vs;
            programs[2*i+1]=profiles[i].ps;
        }
        std::ifstream file(path,std::ios::binary);
        const auto read=[&](UINT64 offset,void* out,std::size_t size) {
            return bool(file.seekg(std::streamoff(offset)).read(static_cast<char*>(out),std::streamsize(size)));
        };
        IMAGE_DOS_HEADER dos{};IMAGE_NT_HEADERS64 pe{};
        REQUIRE(read(0,&dos,sizeof dos) && dos.e_magic==IMAGE_DOS_SIGNATURE && dos.e_lfanew>0);
        REQUIRE(read(dos.e_lfanew,&pe,sizeof pe) && pe.Signature==IMAGE_NT_SIGNATURE &&
                pe.FileHeader.TimeDateStamp==0x678CCB46 && pe.FileHeader.NumberOfSections<=96 &&
                pe.OptionalHeader.Magic==IMAGE_NT_OPTIONAL_HDR64_MAGIC);
        bool found=false;
        for(UINT i=0;i<pe.FileHeader.NumberOfSections;++i) {
            IMAGE_SECTION_HEADER sec{};
            REQUIRE(read(UINT64(dos.e_lfanew)+sizeof(pe)+i*sizeof(sec),&sec,sizeof(sec)));
            if(sec.VirtualAddress<=layout && UINT64(sec.VirtualAddress)+sec.SizeOfRawData>=layout+152) {
                BYTE data[152]{};
                REQUIRE(read(UINT64(sec.PointerToRawData)+layout-sec.VirtualAddress,data,sizeof data));
                REQUIRE(Layout(data,pe.OptionalHeader.ImageBase));data[16]^=1;
                REQUIRE(!Layout(data,pe.OptionalHeader.ImageBase));found=true;
            }
            for(unsigned j=0;j<std::size(programs);++j) {
                const auto& loc=programs[j];
                if(sec.VirtualAddress>loc.rva || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<loc.rva+loc.size)continue;
                bytes[j].resize(loc.size);
                REQUIRE(read(UINT64(sec.PointerToRawData)+loc.rva-sec.VirtualAddress,bytes[j].data(),loc.size));
            }
        }
        REQUIRE(found);
        for(UINT i=0;i<std::size(programs);++i) {
            const auto* p=Identify(bytes[i].data(),bytes[i].size());
            REQUIRE(p && p->hash==programs[i].hash);
            auto bad=bytes[i];bad.back()^=1;REQUIRE(!Identify(bad.data(),bad.size()));
        }
        return true;
    }
};
}
int main(int argc,char** argv) {
    if(!Contracts())return 1;
    if(argc==1){std::puts("lit12 contracts passed");return 0;}
    if(argc!=3 || std::strcmp(argv[1],"--programs"))return 2;
    Original original;
    if(!original.Load(argv[2]))return 3;
    std::puts("lit12 active material profiles=2 original programs=4");
    return 0;
}
