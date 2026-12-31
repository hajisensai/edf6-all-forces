#pragma once
#include "calls.h"
#include <array>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace crew::d3dcalls {
bool HookPresent() noexcept;
bool StartRecord() noexcept;
void BeginMission(int content,int mission) noexcept;
void EndMission() noexcept;

struct Header {
    std::string plugin,build,session,phase;
    unsigned edf=0;
    int segment=0,content=-1,mission=-1;
    bool final=false;
    double seconds=0;
    std::uint64_t frames=0;
    int mode=0;
    std::uint64_t tscHz=0,emptyTicks=0;
    bool presentHook=false;
    std::uint64_t missedSegments=0;
    Health health{};
};
struct Place { int module=-1; std::uint32_t rva=0; };
struct Module { std::string name; std::uint32_t stamp=0; };
using Located=std::pair<Sample,std::pair<Place,Place>>;
using Loss=std::array<std::uint64_t,3>;

// Running totals of what the process failed to record.
struct Losses {
    std::uint64_t vptrLost=0,lostThreads=0,lostRows=0,unresolvedFrames=0;
    std::uint64_t calls[kIfaces][kMaxSlots]{};
};
Losses ReadLosses() noexcept;

class Segments {
    using Key=std::tuple<unsigned,unsigned,unsigned,std::uintptr_t,std::uintptr_t>;
    static Key Identity(const Sample& s) noexcept;
    std::map<Key,Sample> base;
    Losses lossBase;
public:
    void Close(const std::vector<Sample>& now,const Losses& losses);
    Losses Since(const Losses& now) const noexcept;
    std::vector<Sample> Since(const std::vector<Sample>& now) const;
};

class Modules {
    std::map<std::uintptr_t,int> indices;
    std::vector<Module> names;
    Place Locate(const void* address);
public:
    Located Resolve(const Sample& sample);
    const std::vector<Module>& Names() const noexcept { return names; }
};

std::string Json(const Header& header,const std::vector<Module>& modules,const std::vector<Located>& rows,
                 const std::vector<Loss>& lost);
bool WriteWhole(const std::wstring& path,const std::string& text) noexcept;
}  // namespace crew::d3dcalls
