// Compiles the voxel surface's compute shaders (src/voxel_shaders.h) to bytecode while the plugin is built, so that no player
// waits for it: voxel_surface.cpp includes what this writes. Run by CMake (edf6_voxel_shaders).
//   voxel_shader_compile <out.inc>
#include "voxel_shaders.h"
#include <windows.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

using namespace crew::voxel;

int main(int argc,char** argv) {
    if(argc!=2){std::fprintf(stderr,"voxel_shader_compile <out.inc>\n");return 2;}
    const auto text=[](float v) { char s[32];std::snprintf(s,sizeof(s),"%.8f",static_cast<double>(v));return std::string(s); };
    const std::pair<const char*,std::string> values[]={{"SEED",std::to_string(kSurfaceSeed)+"u"},{"APRON",std::to_string(kApron)},{"CHUNK",std::to_string(kChunk)},
        {"MOSTCORNER",text(kMostCorner)},{"MIDDLENOISE",text(kMiddleNoise)},{"MOSTOFF",text(kMostOff)},{"BAROUT",text(kBarOut)},{"BARQUADS",std::to_string(kBarQuads)},
        {"COLUMNS",std::to_string(kAtlasColumns)},{"ROWS",std::to_string(kAtlasRows)},{"PERIOD",text(kTilePeriod)},{"GUTTER",text(kTileGutter)}};
    std::vector<D3D_SHADER_MACRO> macros;
    for(const auto& v:values)macros.push_back({v.first,v.second.c_str()});
    macros.push_back({nullptr,nullptr});
    std::string out="// Written by tools/voxel_shader_compile.cpp from src/voxel_shaders.h.\n";
    for(const char* const name:{"CsInside","CsShell"}) {
        Microsoft::WRL::ComPtr<ID3DBlob> code,errors;
        const HRESULT r=D3DCompile(kSurfaceShaders,sizeof(kSurfaceShaders)-1,"voxel_shaders.h",macros.data(),nullptr,name,"cs_5_0",
                                   D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_WARNINGS_ARE_ERRORS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors);
        if(FAILED(r)) {
            std::fprintf(stderr,"%s: 0x%08lX %s\n",name,static_cast<unsigned long>(r),errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
            return 1;
        }
        const auto* bytes=static_cast<const unsigned char*>(code->GetBufferPointer());
        out+="alignas(4) constexpr unsigned char k"+std::string(name)+"Code[]={";
        for(std::size_t i=0;i<code->GetBufferSize();++i){if(i%32==0)out+='\n';out+=std::to_string(static_cast<unsigned>(bytes[i]));out+=',';}
        out+="\n};\n";
    }
    std::FILE* f=nullptr;
    if(fopen_s(&f,argv[1],"wb") || !f || std::fwrite(out.data(),1,out.size(),f)!=out.size() || std::fclose(f)){std::fprintf(stderr,"cannot write %s\n",argv[1]);return 1;}
    return 0;
}
