// EDF4.1 maps' matte leaves (src/edf41_leaf.h) on the supported EDF.dll, mapped without its entry point and never written: what
// src/edf41leaf.cpp relies on in the image, that the shader it puts in differs from the leaves' own in the material output alone,
// and that a device (WARP, nothing drawn) takes it. Run: edf41_leaf_native_test <EDF.dll>
#include "../src/edf41_leaf.h"
#include <Windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace leaf=crew::edf41leaf;
namespace {
int failures=0,checks=0;
bool Check(bool ok,const char* what){++checks;if(!ok){++failures;std::printf("FAIL %s\n",what);}return ok;}

std::vector<std::string> Lines(const void* dxbc) {
    ComPtr<ID3DBlob> text;
    std::vector<std::string> out;
    if(FAILED(D3DDisassemble(dxbc,leaf::kPsSize,D3D_DISASM_DISABLE_DEBUG_INFO,nullptr,&text)))return out;
    std::string line;
    for(const char* p=static_cast<const char*>(text->GetBufferPointer());*p;++p) {
        if(*p=='\n'){out.push_back(line);line.clear();}
        else if(*p!='\r')line+=*p;
    }
    return out;
}
}  // namespace

int wmain(int argc,wchar_t** argv) {
    Check(leaf::Is41Map(L"SK_VALLEY01") && leaf::Is41Map(L"IG_CAVE01"),"4.1's maps are known");
    Check(!leaf::Is41Map(L"NW_DANTI01") && !leaf::Is41Map(L"SK_VALLEY") && !leaf::Is41Map(L"SK_VALLEY011") && !leaf::Is41Map(L"") &&
          !leaf::Is41Map(nullptr),"other maps are not");
    if(argc<2 || !argv[1][0] || GetFileAttributesW(argv[1])==INVALID_FILE_ATTRIBUTES) {
        std::puts("SKIP: pass the supported EDF.dll path (read-only mapping)");
        return failures ? 1 : 77;
    }
    const HMODULE module=LoadLibraryExW(argv[1],nullptr,DONT_RESOLVE_DLL_REFERENCES);
    if(!Check(module!=nullptr,"EDF.dll maps"))return 1;
    const auto* image=reinterpret_cast<const unsigned char*>(module);

    // the table's records: the leaves' program first, the billboards' third, the same input elements
    struct Record { const wchar_t* name;const void* elements;std::uint64_t count;const unsigned char* sgo; };
    const auto* table=reinterpret_cast<const Record*>(image+0x178BAA0);
    Check(table[0].sgo==image+leaf::kLeafSgo && !std::wcscmp(table[0].name,L":XGL_DUTIL:g_map_effect_particle_lightingg_vertex_particle_lighting_element"),"record 0 is the leaves'");
    Check(table[2].sgo+0xE0==image+leaf::kBillboardPs && table[2].elements==table[0].elements && table[2].count==table[0].count,"record 2 is the billboards'");
    // map::LeafRenderer::Leave's draw takes its programs from *(MapMgr+0x38)+0xA8 and the first of them (0x15ECC0: rdi = programs+0x28)
    const unsigned char take[]={0x48,0x8B,0x89,0xA8,0x00,0x00,0x00};
    Check(!std::memcmp(image+0x16CC8A,take,sizeof take) && *reinterpret_cast<const unsigned char* const*>(image+0x178FB88)==image+0x16CB10,
          "the leaves' draw takes the utility's programs");

    const auto out=std::make_unique<unsigned char[][leaf::kLeafSgoSize]>(1);
    if(!Check(leaf::BuildMatte(image,out[0]),"the matte program builds"))return 1;
    const unsigned char* stock=image+leaf::kLeafSgo;
    Check(!std::memcmp(out[0],stock,leaf::kLeafPsIn) && !std::memcmp(out[0]+leaf::kLeafPsIn+leaf::kPsSize,stock+leaf::kLeafPsIn+leaf::kPsSize,
          leaf::kLeafSgoSize-leaf::kLeafPsIn-leaf::kPsSize),"nothing but the Deferred pixel shader changes");
    const auto before=Lines(stock+leaf::kLeafPsIn),after=Lines(out[0]+leaf::kLeafPsIn);
    Check(before.size()>50 && before.size()==after.size(),"both disassemble, the same length");
    int differ=0;
    for(std::size_t i=0;i<before.size() && i<after.size();++i)if(before[i]!=after[i]) {
        ++differ;
        std::printf("line %zu: \"%s\" -> \"%s\"\n",i,before[i].c_str(),after[i].c_str());
        Check(before[i].find("mov o3.xyzw, l(0,0,0,1.000000)")!=std::string::npos &&
              after[i].find("mov o3.xyzw, l(0,1.000000,0,1.000000)")!=std::string::npos,"the material output: roughness 0 -> 1, metallic 0 in both");
    }
    Check(differ==1,"one instruction differs, inputs, outputs and resources the same");

    // creating it checks the container's hash
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,nullptr,&context))) {
        ComPtr<ID3D11PixelShader> ps;
        Check(SUCCEEDED(device->CreatePixelShader(out[0]+leaf::kLeafPsIn,leaf::kPsSize,nullptr,&ps)),"the device takes the shader");
    } else std::puts("WARP unavailable: the shader was not created");
    FreeLibrary(module);
    std::printf("edf41_leaf_native_test: %d checks, %d failed\n",checks,failures);
    return failures ? 1 : 0;
}
