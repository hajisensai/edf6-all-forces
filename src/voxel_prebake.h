// Voxel buildings: the shapes of a map's own buildings, made before they are hit (docs/plan-2026-12-22-voxel-buildings.md §4).
//
// What a cell holds (voxel_forms.h) takes a tenth of a second for most of them and two and a half for the largest, too long for the
// frame of a hit. So they are made while nobody asks: one thread goes through the list it is given, the nearest first, and rests after
// each as long as it took. What somebody asks for has threads of its own, one for each up to `asked` of them, and is next there; while it is made its building stands as the
// stock's, drawn and met, and the hits on it wait (voxel_yard.cpp Dispatch): the game thread never waits, and nothing is ever without
// bodies. What was made is kept, the nearest of it up to a limit of memory.
//
// All of them run at the priority they are given, the game thread's: they take the heap's lock, and one kept off the processor with it
// in hand holds the game (docs/voxel-havok-re.md "The worker"). Seldom is what they are, not slow.
#pragma once
#include "voxel_origin.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace crew::voxel {

struct Prebaked { Grid grid;std::shared_ptr<const StockParts> parts;std::size_t bytes=0; };
std::size_t BytesOf(const Grid& grid) noexcept;         // its cells and its forms

class Prebake {
public:
    using Made=std::shared_ptr<const Prebaked>;
    using Make=std::function<Made(std::uint32_t building,std::string* why)>;      // on any of the threads, several at a time; null and why: there is none, for good
    using Raise=std::function<void()>;          // first thing on each thread
    static constexpr int kMostAsked=3;
    explicit Prebake(std::size_t most,Raise raise={},int asked=1) : most_(most),raise_(std::move(raise)),lanes_(1+std::clamp(asked,1,kMostAsked)) {}
    ~Prebake();                                 // waits for what is being made
    Prebake(const Prebake&)=delete;
    Prebake& operator=(const Prebake&)=delete;

    // Game thread; none of these waits for a building.
    void Begin(Make make);                      // what was made before is another map's: gone
    void End() noexcept;                        // what is being made is dropped when it is done
    void Want(std::vector<std::uint32_t> nearest);     // which to have ready, the nearest first; in place of the last list
    // Asked for: made next, on another thread, whatever the list says, and kept till this has given it out.
    Readback Ask(std::uint32_t building,Made* out,std::string* why);
    struct Sum { std::uint32_t made=0,asked=0,refused=0,kept=0;std::size_t bytes=0;double worstMs=0,worstAskedMs=0; };    // worstAskedMs: from the first Ask to ready
    Sum Count() const;
    int Busy(unsigned long* threads,int most) const noexcept;       // any thread: those that are at a building now
private:
    using Clock=std::chrono::steady_clock;
    enum class Is : std::uint8_t { waiting, making, made, refused };
    struct One { Is is=Is::waiting;bool asked=false;std::uint32_t rank=UINT32_MAX;Made made;std::string why;Clock::time_point since{}; };
    void Run(int lane) noexcept;
    bool Next(bool asked,std::uint32_t* building);      // under the lock
    void Trim(std::uint32_t but);                       // under the lock
    void Forget(std::unordered_map<std::uint32_t,One>::iterator it);
    const std::size_t most_;
    Raise raise_;
    mutable std::mutex lock_;
    std::condition_variable wake_[2];
    const int lanes_;
    std::thread thread_[1+kMostAsked];          // [0]: the list's; the others: what is asked for, each begun when those before it are all at one
    int idle_=0;                                // of the others
    std::atomic<unsigned long> at_[1+kMostAsked]{};        // the thread's id while it is at one
    bool quit_=false;
    std::uint32_t map_=0;                       // one more with every Begin and End
    Make make_;
    std::unordered_map<std::uint32_t,One> all_;
    std::vector<std::uint32_t> list_;
    std::deque<std::uint32_t> asked_;
    std::size_t bytes_=0,sizes_=0;              // of those kept; of all made, for what the next one may take
    Sum sum_;
};

}  // namespace crew::voxel
