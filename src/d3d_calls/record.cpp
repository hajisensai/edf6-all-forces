#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <exception>
#include <iterator>
#include "record.h"
#include "table.h"
#include "../config.h"
#include "../plugin_log.h"
#include "../swap_flip.h"
#include "edf/host.h"
#include "version.h"
#include "build_id.h"

namespace crew::d3dcalls {
namespace {
constexpr unsigned capacity=8;
constexpr int limit=256;
constexpr std::size_t pendingLimit=8;
struct Boundary {
    int number;
    const char* phase;
    int content,mission;
    std::uint64_t ms,frames;
};

struct Session {
    HANDLE event{};
    wchar_t folder[MAX_PATH]{};
    char id[17]{};
    Boundary boot{};
    LARGE_INTEGER frequency{},start{};
    std::uint64_t tsc{};

    std::uint64_t Hertz() const noexcept {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        const auto ticks=__rdtsc()-tsc;
        const auto elapsed=now.QuadPart-start.QuadPart;
        if(elapsed<=0)return 0;
        return static_cast<std::uint64_t>(static_cast<double>(ticks)*static_cast<double>(frequency.QuadPart)/
                                          static_cast<double>(elapsed));
    }
};

Session session;
bool presentHook=false;
std::atomic<bool> active{false};
Boundary ring[capacity]{};
std::atomic<unsigned> published{},consumed{};
std::atomic<std::uint64_t> missed{};
int number=1; // Only the game thread assigns numbers, including gaps.
std::atomic<bool> overflowAtLimit{};

Boundary Mark(int segment,const char* phase,int content,int mission) noexcept {
    return {segment,phase,content,mission,GetTickCount64(),ReadHealth().frames};
}

void Change(const char* phase,int content,int mission) noexcept {
    if(!active.load(relaxed))return;
    std::atomic_thread_fence(std::memory_order_acquire);
    if(number>limit)return;
    const auto next=Mark(++number,phase,content,mission);
    const auto write=published.load(relaxed);
    if(write-consumed.load(std::memory_order_acquire)==capacity) {
        missed.fetch_add(1,relaxed);
        if(number>limit)overflowAtLimit.store(true,std::memory_order_release);
    } else {
        ring[write%capacity]=next;
        published.store(write+1,std::memory_order_release);
    }
    SetEvent(session.event);
}

bool Pop(Boundary& next) noexcept {
    const auto read=consumed.load(relaxed);
    if(read==published.load(std::memory_order_acquire))return false;
    next=ring[read%capacity];
    consumed.store(read+1,std::memory_order_release);
    return true;
}

struct File {
    std::wstring path;
    std::string text;
};

class Writer {
    Boundary current=session.boot;
    std::vector<Sample> snapshot;
    Segments segments;
    Modules modules;
    std::vector<File> pending;
    std::uint64_t previous=0;
    bool reported=false,dirty=false;

    bool Save(const File& file) {
        if(WriteWhole(file.path,file.text))return true;
        const DWORD error=GetLastError();
        if(!reported)Log("D3DCALLS write error=%lu",error);
        reported=true;
        return false;
    }

    void Publish(const Boundary& end,bool final,bool changed) {
        // Threads can add rows between the two passes; what does not fit belongs to the next write.
        snapshot.resize(Snapshot(nullptr,0)+kRows);
        snapshot.resize(std::min(Snapshot(snapshot.data(),snapshot.size()),snapshot.size()));
        const auto totals=ReadLosses();
        const auto own=segments.Since(totals);
        std::uint64_t total=0,lost=0;
        for(const auto& s:snapshot)total+=s.count;
        std::vector<Loss> losses;
        for(unsigned i=0;i<kIfaces;++i) {
            for(unsigned slot=0;slot<kMaxSlots;++slot) {
                const auto count=own.calls[i][slot];
                if(count)losses.push_back({i,slot,count});
                lost+=count;
                total+=totals.calls[i][slot];
            }
        }
        if(!changed && !dirty && previous==total)return;
        previous=total;

        Header h;
        h.plugin=EDF6VC_VERSION;
        h.build=EDF6_BUILD_ID;
        h.session=session.id;
        h.edf=edf::kImageTimeDateStamp;
        h.segment=current.number;
        h.phase=current.phase;
        h.content=current.content;
        h.mission=current.mission;
        h.final=final;
        h.seconds=static_cast<double>(end.ms-current.ms)/1000.0;
        h.frames=end.frames-current.frames;
        h.mode=static_cast<int>(mode);
        h.presentHook=presentHook;
        h.health=ReadHealth();
        h.health.vptrLost=own.vptrLost;
        h.health.lostThreads=own.lostThreads;
        h.health.lostRows=own.lostRows;
        h.health.unresolvedFrames=own.unresolvedFrames;
        // Stays a session total: the segment that swallowed a missed boundary is written after later losses are known.
        h.missedSegments=missed.load(relaxed);
        if(mode==Mode::time) {
            h.tscHz=session.Hertz();
            h.emptyTicks=EmptyTicks();
        }
        std::vector<Located> rows;
        for(const auto& s:segments.Since(snapshot))rows.push_back(modules.Resolve(s));
        wchar_t name[48];
        swprintf_s(name,L"\\calls-%hs-%02d.json",session.id,current.number);
        File file{std::wstring(session.folder)+name,Json(h,modules.Names(),rows,losses)};
        dirty=!Save(file);
        if(final) {
            // A failed final write must keep its own snapshot across later boundaries.
            if(dirty) {
                // A full disk must not keep a whole session's text in the game's memory.
                if(pending.size()==pendingLimit) {
                    Log("D3DCALLS segment dropped, not writable: %ls",pending.front().path.c_str()+std::wcslen(session.folder)+1);
                    pending.erase(pending.begin());
                    missed.fetch_add(1,relaxed);
                }
                pending.push_back(std::move(file));
            }
            dirty=false;
            Log("D3DCALLS segment=%d phase=%s frames=%llu rows=%zu lost=%llu vptrLost=%llu",
                current.number,current.phase,h.frames,rows.size(),lost,h.health.vptrLost);
            segments.Close(snapshot,totals);
        }
    }

public:
    void Run() {
        for(;;) {
            const DWORD wake=WaitForSingleObject(session.event,10000);
            if(wake==WAIT_FAILED) {
                Log("D3DCALLS wait error=%lu",GetLastError());
                return;
            }
            // Observe the terminal overflow before draining, so none of the eight preceding entries can be skipped.
            const bool exhausted=overflowAtLimit.load(std::memory_order_acquire);
            bool changed=false;
            Boundary next{};
            while(Pop(next)) {
                Publish(next,true,true);
                current=next;
                changed=true;
                if(current.number>limit)break;
            }
            if(current.number>limit || exhausted) {
                if(current.number<=limit)Publish(Mark(limit+1,"",-1,-1),true,true);
                Log("D3DCALLS segment limit=%d",limit);
                return;
            }
            Publish(Mark(0,"",-1,-1),false,changed);
            // One failure is enough to tell the disk is still full.
            while(wake==WAIT_TIMEOUT && !pending.empty() && Save(pending.front()))pending.erase(pending.begin());
        }
    }
};

DWORD WINAPI WriteThread(void*) noexcept {
    try {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        Writer{}.Run();
    } catch(const std::exception& e) {
        // Out of memory also surfaces as a stream or length error; none of them may end the game.
        Log("D3DCALLS stopped: %s",e.what());
    }
    active.store(false,std::memory_order_release);
    return 0;
}

bool Folder() noexcept {
    const wchar_t* ini=ConfigPath();
    if(!ini || !*ini || wcscpy_s(session.folder,ini))return false;
    wchar_t* slash=std::wcsrchr(session.folder,L'\\');
    if(!slash) {
        SetLastError(ERROR_BAD_PATHNAME);
        return false;
    }
    slash[1]=0;
    constexpr wchar_t name[]=L"EDF6VehicleCrew_calls";
    if(std::wcslen(session.folder)+std::size(name)>std::size(session.folder)) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return false;
    }
    wcscat_s(session.folder,name);
    return CreateDirectoryW(session.folder,nullptr) || GetLastError()==ERROR_ALREADY_EXISTS;
}
}  // namespace

bool HookPresent() noexcept {
    presentHook=SwapFlipCallsPresent([](void*) noexcept { FramePresented(); });
    return presentHook;
}

bool StartRecord() noexcept {
    if(mode==Mode::off || session.event)return false;
    if(!Folder()) {
        Log("D3DCALLS folder error=%lu",GetLastError());
        return false;
    }
    FILETIME time;
    GetSystemTimeAsFileTime(&time);
    sprintf_s(session.id,"%016llx",(static_cast<std::uint64_t>(time.dwHighDateTime)<<32)|time.dwLowDateTime);
    session.boot={1,"boot",-1,-1,GetTickCount64(),0};
    if(mode==Mode::time) {
        QueryPerformanceFrequency(&session.frequency);
        QueryPerformanceCounter(&session.start);
        session.tsc=__rdtsc();
    }
    session.event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if(!session.event) {
        Log("D3DCALLS event error=%lu",GetLastError());
        return false;
    }
    active.store(true,std::memory_order_release);
    const auto thread=CreateThread(nullptr,0,WriteThread,nullptr,0,nullptr);
    if(!thread) {
        const DWORD error=GetLastError();
        active.store(false,std::memory_order_release);
        CloseHandle(session.event);
        session.event=nullptr;
        Log("D3DCALLS thread error=%lu",error);
        return false;
    }
    CloseHandle(thread);
    Log("D3DCALLS start session=%s mode=%d presentHook=%d",session.id,static_cast<int>(mode),presentHook);
    return true;
}

void BeginMission(int content,int mission) noexcept { Change("mission",content,mission); }
void EndMission() noexcept { Change("menu",-1,-1); }
}  // namespace crew::d3dcalls
