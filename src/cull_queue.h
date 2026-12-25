// A build thread's own culling registrations (docs/re/streamworld-objects-re.md §3.4).
//
// A Preload's ctor does not register its render objects with umbra: it queues commands at MapMgr +0x1E8 (seven writers,
// 0x10A0F0 .. 0x10A830), and the next step's start (0x705A60 -> 0x11D9C0) runs the queue on the game thread. The stock never
// has both at once: while its load builds Preloads the MapMgr's +0x19C keeps the steps' hands off the queue. A Preload built on
// a worker mid-mission breaks that, twice over: a writer leaves the queue's lock before it writes its object and matrix
// (0x10A325 / 0x10A932), so a run in between reads a null object; and 0x11D9C0 runs the queue (0x10AAD0) and empties it
// (0x10AB70) under two separate locks, so what is queued in between is dropped, that building never drawn.
// So a build thread queues into a Queue of its own (Take, for the scope), which nobody runs while it builds; the game thread
// runs it once the build is over (Run), or drops it with the Preloads (Drop). All seven writers open the queue through
// 0x10AA90(ctx, buffer, lock), the one place taken here; a thread with no Queue of its own goes on as the stock.
#pragma once
#include <Windows.h>
#include <cstddef>
#include <cstdint>

namespace crew::cullqueue {
// The game's queue object: its lock, then the byte buffer (+0x28: a word it does not read, data, capacity, bytes used).
class Queue {
public:
    Queue() noexcept { InitializeCriticalSection(&lock_); }
    Queue(const Queue&)=delete;
    Queue& operator=(const Queue&)=delete;
    bool Empty() const noexcept { return !used_; }
    void* Buffer() noexcept { return &head_; }
private:
    CRITICAL_SECTION lock_;   // never deleted: a Queue lives as long as the plugin, its buffer (the game's allocation) kept for reuse
    void* head_=nullptr;
    unsigned char* data_=nullptr;
    std::size_t capacity_=0,used_=0;
};
static_assert(sizeof(CRITICAL_SECTION)==0x28 && sizeof(Queue)==0x48,"the game's layout: the buffer at +0x28, its use at +0x40");

// IP::kMission, before any map: 0x10AA90 taken. False (logged): not what this was written for; nothing may be built on a worker.
bool Install() noexcept;
bool Installed() noexcept;
// This thread's registrations go into `q` while it lives. A build thread's whole work.
class Take {
public:
    explicit Take(Queue& q) noexcept;
    ~Take();
    Take(const Take&)=delete;
    Take& operator=(const Take&)=delete;
};
// Game thread, the build over: what it queued registered now (as the step's start does), or forgotten.
void Run(Queue& q) noexcept;
void Drop(Queue& q) noexcept;
}  // namespace crew::cullqueue
