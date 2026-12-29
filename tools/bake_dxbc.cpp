// Host build tool only. D3DCompile needs no graphics device. The resulting
// const arrays are linked into the plugin; no writable runtime cache or
// per-user files. Original shader interfaces and reflection are preserved.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "embedded_dxbc.h"
#include "gpufx/gpufx_compile_defs.h"
#include <cstdio>
#include <cstring>
#include <iterator>

namespace {
struct Recipe {
    const char* unit;
    const char* entry;
    const char* profile;
    const char* source;
    std::size_t size;
};
#include "dxbc_recipes.inc"

bool Bake(std::FILE* out,pD3DCompile compile) {
    const crew::gpufx::ComputeDefines defines;
    std::size_t index=0,total=0;
    for(const Recipe& r:recipes) {
        const auto* macros=std::strcmp(r.profile,"cs_5_0")==0 ? defines.macros.data() : nullptr;
        Microsoft::WRL::ComPtr<ID3DBlob> code,errors;
        if(FAILED(compile(r.source,r.size,r.unit,macros,nullptr,r.entry,r.profile,
                          crew::dxbc::kFlags,0,&code,&errors)) || !code) {
            std::fprintf(stderr,"%s %s (%s) failed\n",r.unit,r.entry,r.profile);
            if(errors)std::fwrite(errors->GetBufferPointer(),1,errors->GetBufferSize(),stderr);
            return false;
        }
        const auto* bytes=static_cast<const unsigned char*>(code->GetBufferPointer());
        const std::size_t n=code->GetBufferSize();
        if(n<32 || std::memcmp(bytes,"DXBC",4))return false;
        std::fprintf(out,"alignas(4) constexpr unsigned char bytes%zu[]={\n",index++);
        for(std::size_t i=0;i<n;++i) {
            std::fprintf(out,"%u,",static_cast<unsigned>(bytes[i]));
            if(i%32==31)std::fputc('\n',out);
        }
        std::fputs("\n};\n",out);
        total+=n;
    }
    std::fputs("constexpr Program programs[]={\n",out);
    for(std::size_t i=0;i<std::size(recipes);++i) {
        const auto& r=recipes[i];
        std::fprintf(out,"    {\"%s\",\"%s\",\"%s\",{bytes%zu,sizeof(bytes%zu)}},\n",r.unit,r.entry,r.profile,i,i);
    }
    std::fputs("};\n",out);
    std::printf("Baked %zu DX11 shaders (%zu bytes)\n",index,total);
    return !std::ferror(out);
}
}

int wmain(int argc,wchar_t** argv) {
    if(argc!=2)return 2;
    const auto dll=LoadLibraryExW(L"d3dcompiler_47.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!dll){std::fprintf(stderr,"No system D3DCompiler 47\n");return 2;}
    const auto address=GetProcAddress(dll,"D3DCompile");
    pD3DCompile compile=nullptr;
    static_assert(sizeof(compile)==sizeof(address));
    std::memcpy(&compile,&address,sizeof(compile));
    std::FILE* out=nullptr;
    if(!compile || _wfopen_s(&out,argv[1],L"wb"))return 2;
    const bool ok=Bake(out,compile);
    return std::fclose(out)==0 && ok ? 0 : 1;
}
