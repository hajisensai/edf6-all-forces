// What the machines of a room must have alike of the installed maps, as one number: AF_TERRAIN (mod_room.cpp: compared before a room is
// joined, whatever its mission) and g= (host_settings_logic.h). Files only, no game: tests/terrain_destruct_test.cpp.
#pragma once
#include <Windows.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

namespace crew::mapdata {
// FNV-1a over the (upper-case name, own hash) of every *.DESTRUCT of the folder (header +0x10: over the whole file but itself: the
// version, kind, flags, dig rectangle, pieces, footprints, hardness and ground gaps, the underlay's too) and of VOXEL_STOCK.VXST
// (+0x28: over what is in it, however it is packed; pylib/voxel_stock.py), in name order, and the streamed maps' data (`streamed`, 0:
// none) and the rules this build makes and breaks the voxel buildings by (`rules`, generated/voxel_rules.h: the generated ones' shapes
// are in no file, each machine works them out). 0: nothing of it installed. `dir` ends in a backslash.
inline std::uint64_t Fingerprint(const std::wstring& dir,std::uint64_t streamed,std::uint64_t rules) {
    std::map<std::wstring,std::uint64_t> files;
    const auto look=[&](const wchar_t* pattern,std::size_t at) {
        WIN32_FIND_DATAW fd{};
        const HANDLE h=FindFirstFileW((dir+pattern).c_str(),&fd);
        if(h==INVALID_HANDLE_VALUE)return;
        do {
            if(fd.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)continue;
            std::wstring name=fd.cFileName;
            for(wchar_t& c:name)c=static_cast<wchar_t>(towupper(c));
            std::uint64_t hash=0;
            unsigned char head[0x30]={};
            if(FILE* f=nullptr;!_wfopen_s(&f,(dir+fd.cFileName).c_str(),L"rb") && f) {
                if(fread(head,1,at+8,f)==at+8)std::memcpy(&hash,head+at,8);
                fclose(f);
            }
            files[name]=hash;
        } while(FindNextFileW(h,&fd));
        FindClose(h);
    };
    look(L"*.DESTRUCT",0x10);
    look(L"VOXEL_STOCK.VXST",0x28);
    std::uint64_t v=1469598103934665603ull;
    const auto mix=[&v](const void* p,std::size_t n) {
        for(std::size_t i=0;i<n;++i){v^=static_cast<const unsigned char*>(p)[i];v*=1099511628211ull;}
    };
    for(const auto& e:files) {
        mix(e.first.data(),e.first.size()*sizeof(wchar_t));
        mix(&e.second,8);
    }
    if(streamed)mix(&streamed,8);
    mix(&rules,8);
    return files.empty() && !streamed ? 0 : (v ? v : 1);
}
}  // namespace crew::mapdata
