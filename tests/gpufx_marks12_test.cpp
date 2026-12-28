// Driver-independent material contracts by default. Offline DX11/12
// runs read only the user's local programs and never load the game DLL.
#include "gpufx/gpufx_marks12.h"
#include "gpufx/gpufx_shared12.h"
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
using namespace crew::marks12;
using Microsoft::WRL::ComPtr;
#define REQUIRE(expr) do {if(!(expr)){std::printf("marks12 failed line %d: %s\n",__LINE__,#expr);return false;}}while(0)
#define HR(expr) do {const auto result_=(expr);if(FAILED(result_)){std::printf("marks12 failed line %d: %s %08lX\n",__LINE__,#expr,result_);return false;}}while(0)
bool Contracts() {
    REQUIRE(!Identify(nullptr,0) && !Identify("DXBC",4) && !Match(0,0));
    UINT ids=0;
    for(const auto& t:materials) {
        REQUIRE(t.id<8 && t.id!=4 && t.id!=5 && !(ids&(1u<<t.id)));
        ids|=1u<<t.id;
        REQUIRE(Match(t.vs.hash,t.ps.hash)==&t && !Match(t.ps.hash,t.vs.hash));
        REQUIRE(t.outputs==(t.id>=6?0x5fu:0x1fu) && t.rainBuffer==(t.id==3));
        REQUIRE(t.textures>3 && t.textures<=6 && t.samplers==(t.id>=6?4u:2u));
    }
    REQUIRE(ids==0xcf);
    Survey s{};REQUIRE(!s.Observe(nullptr));
    return true;
}
struct Original {
    Program programs[12]{};
    std::vector<unsigned char> bytes[12];
    bool Load(const char* path) {
        for(UINT i=0;i<std::size(materials);++i) {
            programs[2*i]=materials[i].vs;
            programs[2*i+1]=materials[i].ps;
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
        for(UINT i=0;i<pe.FileHeader.NumberOfSections;++i) {
            IMAGE_SECTION_HEADER sec{};
            REQUIRE(read(UINT64(dos.e_lfanew)+sizeof(pe)+i*sizeof(sec),&sec,sizeof(sec)));
            for(unsigned j=0;j<std::size(programs);++j) {
                const auto& loc=programs[j];
                if(sec.VirtualAddress>loc.rva || UINT64(sec.VirtualAddress)+sec.SizeOfRawData<loc.rva+loc.size)continue;
                bytes[j].resize(loc.size);
                REQUIRE(read(UINT64(sec.PointerToRawData)+loc.rva-sec.VirtualAddress,bytes[j].data(),loc.size));
            }
        }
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
    if(argc==1){std::puts("marks12 contracts passed");return 0;}
    if(argc!=3 || std::strcmp(argv[1],"--programs"))return 2;
    Original original;
    if(!original.Load(argv[2]))return 3;
    std::puts("marks12 active material profiles=6 original programs=12");
    return 0;
}
