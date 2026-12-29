// Cross-language acceptance. Pass a generated MAP directory or a fixture.
#include "streamworld_manifest.h"
#include <filesystem>
#include <fstream>
#include <cstdio>

namespace fs=std::filesystem;
namespace sw=crew::streamworld;
namespace sm=sw::manifest;
using Bytes=std::vector<unsigned char>;

static Bytes Read(const fs::path& file) {
    std::ifstream s(file,std::ios::binary|std::ios::ate);
    if(!s)return {};
    const auto size=static_cast<std::streamoff>(s.tellg());
    if(size<=0 || size>static_cast<std::streamoff>(sm::kLimit))return {};
    Bytes b(static_cast<std::size_t>(size));
    s.seekg(0);
    if(!s.read(reinterpret_cast<char*>(b.data()),size))return {};
    return b;
}
static bool Check(const fs::path& path,std::uint64_t props) {
    auto manifest=Read(path);
    const auto name=path.stem().wstring();
    auto stream=Read(fs::path(path).replace_extension(".STREAM"));
    std::uint64_t hash=0;
    const auto* binding=stream.empty() ? nullptr : &hash;
    sm::Metadata meta;
    sw::fringe::Profile info;
    if(binding && !sm::Binding(stream,hash))return false;
    if(!sm::Parse(manifest,name.c_str(),binding,meta,info))return false;
    if(sm::Parse(manifest,L"__WRONG_MAP__",binding,meta,info))return false;
    manifest.back()^=1;
    if(sm::Parse(manifest,name.c_str(),binding,meta,info))return false;
    manifest.back()^=1;
    if(!binding)return meta.kind==5 && !meta.full;
    if(meta.objects && meta.objects!=props)return false;
    sw::StreamFile pool;
    const char* why=nullptr;
    if(!sw::ParseStream(stream.data(),stream.size()-16,pool,&why) || pool.kind!=sw::kStreamPool)return false;
    if(sm::Parse(manifest,name.c_str(),nullptr,meta,info))return false;
    hash^=0xF137u;
    if(sm::Parse(manifest,name.c_str(),binding,meta,info))return false;
    if(meta.kind==5 || !info.cols || !info.rows)return false;
    const sw::fringe::Landscape land(std::move(info));
    if(!land.Valid())return false;
    for(double z:{meta.z0-1,meta.z0,meta.z1,meta.z1+1})
        for(double x:{meta.x0-1,meta.x0,meta.x1,meta.x1+1})
            if(!std::isfinite(land.At(x,z)+land.Deck(x,z)))return false;
    std::printf("checked %ls kind %u full %u coast %u grid %u x %u\n",name.c_str(),meta.kind,
        unsigned(meta.full),unsigned(land.Data().urbanCoast),land.Data().cols,land.Data().rows);
    return true;
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=2)return 2;
    const fs::path folder(argv[1]);
    const auto plan=Read(folder/"AF_FRINGE.PROPS");
    const auto hash=plan.empty() ? 0ull : terraindig::Fnv1a64(plan.data(),plan.size());
    int maps=0,failed=0;
    for(const auto& entry:fs::directory_iterator(folder)) {
        if(entry.path().extension()!=L".FRINGE")continue;
        ++maps;
        if(!Check(entry.path(),hash)) {
            std::printf("invalid %ls\n",entry.path().filename().c_str());
            ++failed;
        }
    }
    std::printf("stream profiles %d checked, %d failed\n",maps,failed);
    return !maps || failed ? 1 : 0;
}
