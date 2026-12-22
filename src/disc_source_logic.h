// A shared disc's source: the list shown and which processes one is (disc_source.cpp), pure: tests/disc_source_test.cpp.
// Windows' process loopback takes a process and everything under it, so the choice of the root decides what is heard:
//  - up to the app's own top process: a browser or a web player sounds from a helper (its audio service), which it
//    replaces at will; a WebView2 helper belongs to the app that hosts it;
//  - never the game, what the game started, or anything the game was started from (Steam, a mod launcher, the desktop):
//    a tree with the game in it would share the game's own sound.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cwchar>

namespace disc_source {
// The sounding apps as the look page shows them (look_source.h).
constexpr int kMostApps=16,kNameChars=48;
struct List {
    struct App { wchar_t name[kNameChars]; bool live; };   // not live: it stopped sounding while the list was up
    App apps[kMostApps]{};
    int count=0;
    int chosen=-1;           // the app shared now
    unsigned serial=0;       // an index means one app for as long as the serial stays; 0: the first look is not done
};

struct Process {
    std::uint32_t pid=0,parent=0;
    std::uint64_t started=0;      // creation time; 0: not known
    const wchar_t* path=nullptr;  // full path; null: not known
};
inline const wchar_t* FileOf(const wchar_t* path) noexcept {
    const wchar_t* const slash=path ? std::wcsrchr(path,L'\\') : nullptr;
    return slash ? slash+1 : path ? path : L"";
}

class Tree {
public:
    Tree(const Process* rows,std::size_t n,std::uint32_t game) noexcept:rows_(rows),n_(n),game_(game) {}
    const Process* Find(std::uint32_t pid) const noexcept {
        if(pid)for(std::size_t i=0;i<n_;++i)if(rows_[i].pid==pid)return rows_+i;
        return nullptr;
    }
    // The process that started `p`, null when it is gone (its id may be another process' by now: younger than `p`).
    const Process* Parent(const Process& p) const noexcept {
        const Process* const up=p.parent==p.pid ? nullptr : Find(p.parent);
        return up && up->started && p.started && up->started>p.started ? nullptr : up;
    }
    // `pid` is `top` or under it.
    bool Under(std::uint32_t pid,std::uint32_t top) const noexcept {
        const Process* p=Find(pid);
        for(std::size_t i=0;p && i<=n_;++i,p=Parent(*p))if(p->pid==top)return true;
        return false;
    }
    bool Allowed(std::uint32_t pid) const noexcept { return Find(pid) && !Under(game_,pid) && !Under(pid,game_); }
    // The top process of the app `pid` belongs to; null when it may not be shared.
    const Process* Root(std::uint32_t pid) const noexcept {
        const Process* p=Find(pid);
        if(!p || !p->path || !Allowed(pid))return nullptr;
        for(std::size_t i=0;i<n_;++i) {
            const Process* const up=Parent(*p);
            if(!up || !up->path || !Allowed(up->pid))break;
            if(_wcsicmp(up->path,p->path) && _wcsicmp(FileOf(p->path),L"msedgewebview2.exe"))break;
            p=up;
        }
        return p;
    }
private:
    const Process* rows_;
    std::size_t n_;
    std::uint32_t game_;
};
}  // namespace disc_source
