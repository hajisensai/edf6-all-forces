// A real place's objects as the installer made them (tools/worldbuildings_pack.py, docs/notes/streamworld-buildings.md "安装"):
// Mods\MAP\<map>.PACKS lists the map's props table and every map pack file its objects are in, with size and CRC-32.
//
//   EDF6 place packs 1
//   <file name>\t<size>\t<crc32, 8 hex digits>        sorted by name, one a line, every line ended by \n
//
// The room's fingerprint takes the list and the listed files' sizes (StreamWorldDataFingerprint), a place's load the bytes
// (StreamWorldPropsMapLoading); map_packs keeps the listed packs' indexes out until their map loads. Plain logic, no game.
#pragma once
#include "streamworld_site.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace crew::streamworld::packs {
constexpr char kMagic[]="EDF6 place packs 1\n";
constexpr std::size_t kMostBytes=1u<<20;
struct File { std::string name; std::uint64_t size=0; std::uint32_t crc=0; };

inline bool NameOk(const std::string& s) noexcept {
    if(s.empty() || s.size()>60 || s.front()=='.')return false;
    for(const char c:s)if(!((c>='A' && c<='Z') || (c>='a' && c<='z') || (c>='0' && c<='9') || c=='_' || c=='.'))return false;
    return true;
}
// The list; false when it is not one written whole.
inline bool Parse(const unsigned char* data,std::size_t size,std::vector<File>& out) {
    out.clear();
    const std::size_t magic=sizeof kMagic-1;
    if(size<=magic || size>kMostBytes || std::memcmp(data,kMagic,magic)!=0 || data[size-1]!='\n')return false;
    const std::string text(reinterpret_cast<const char*>(data)+magic,size-magic);
    for(std::size_t at=0;at<text.size();) {
        const std::size_t end=text.find('\n',at);
        const std::string line=text.substr(at,end-at);
        at=end+1;
        const std::size_t a=line.find('\t'),b=a==std::string::npos ? a : line.find('\t',a+1);
        if(b==std::string::npos || b-a<2 || b-a>16 || line.size()-b!=9)return false;
        File f;
        f.name=line.substr(0,a);
        if(!NameOk(f.name) || (!out.empty() && !(out.back().name<f.name)))return false;
        for(std::size_t i=a+1;i<b;++i) {
            if(line[i]<'0' || line[i]>'9')return false;
            f.size=f.size*10+static_cast<std::uint64_t>(line[i]-'0');
        }
        for(std::size_t i=b+1;i<line.size();++i) {
            const char c=line[i];
            const int v=c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : -1;
            if(v<0)return false;
            f.crc=f.crc<<4|static_cast<std::uint32_t>(v);
        }
        out.push_back(std::move(f));
    }
    return !out.empty();
}
// The first listed file that is not there as listed, or null. crcOf(name, &size, &crc): false when it cannot be read.
template<class CrcOf> const File* Bad(const std::vector<File>& files,CrcOf&& crcOf) {
    for(const File& f:files) {
        std::uint64_t size=0;
        std::uint32_t crc=0;
        if(!crcOf(f.name,&size,&crc) || size!=f.size || crc!=f.crc)return &f;
    }
    return nullptr;
}
// The packs (names without extension) of the list, each once: a name whose .IDX is listed.
inline std::vector<std::string> Packs(const std::vector<File>& files) {
    std::vector<std::string> out;
    for(const File& f:files)if(f.name.size()>4 && f.name.compare(f.name.size()-4,4,".IDX")==0)out.push_back(f.name.substr(0,f.name.size()-4));
    return out;
}
// A list off the disk; false when it is not there or not one written whole.
inline bool ReadList(const std::wstring& path,std::vector<File>& out) {
    out.clear();
    FILE* f=nullptr;
    if(_wfopen_s(&f,path.c_str(),L"rb") || !f)return false;
    std::vector<unsigned char> b(kMostBytes+1);
    b.resize(fread(b.data(),1,b.size(),f));
    fclose(f);
    return Parse(b.data(),b.size(),out);
}
// A file's size and CRC-32, read in pieces.
inline bool FileCrc(const std::wstring& path,std::uint64_t* size,std::uint32_t* crc) {
    FILE* f=nullptr;
    if(_wfopen_s(&f,path.c_str(),L"rb") || !f)return false;
    std::vector<unsigned char> part(std::size_t{1}<<20);
    std::uint32_t c=0xFFFFFFFFu;
    std::uint64_t total=0;
    for(std::size_t n;(n=fread(part.data(),1,part.size(),f))>0;total+=n)c=site::Crc32Part(c,part.data(),n);
    const bool ok=ferror(f)==0;
    fclose(f);
    *size=total;*crc=~c;
    return ok;
}
}  // namespace crew::streamworld::packs
