#pragma once
// The process's one fork-join pool: soldier decisions, jet engine sounds, the step's snapshot, the picture thread.
// ParallelFor(lane,count,grain,body,ctx) calls body(ctx,begin,end) over [0,count) in pieces of `grain`;
// Run(fn,ctx,n) calls fn(ctx,i) for every i in [0,n). Both run on the workers and the calling thread and return after
// every piece has completed. Several threads may call at the same time (each call is its own batch).
//
// - Lanes: a free worker takes Frame before Sim before Background, and one working on a lower lane leaves its batch at
//   the next piece for a waiting higher one. So a piece is the longest a higher lane waits: 50-100 us, at most 200.
//   A batch has at most 3 (Frame), 6 (Sim) or 2 (Background) helpers; Run is Sim with no cap of its own.
// - A body does not block, does not wait for another batch, writes no Havok or game object, draws no shared random
//   number. A call made from inside a body runs on that thread alone.
// - Threads: min(hardware threads - 1, 8) workers plus the caller, made on the first call that needs them. SetLimit
//   caps the count (1: the caller alone, the fixtures' single-thread reference).
// - Order: the calls run in any order on any thread; a task writes only its own index's result, so the outcome is the
//   same for every thread count.
// - Floating point: every worker takes the caller's MXCSR (rounding, denormals) for the batch, so the same task gives
//   the same bits on any thread.
// - Faults: every piece (Run: every index) runs inside __try. A fault ends that piece only (the others go on); its
//   code, address, first index and thread come back in Fault, and the first fault of the process writes a minidump
//   (SetDumpWriter) to <%LOCALAPPDATA%\CrashDumps>\<exe>.<pid>.npcmt.dmp. The caller decides what a faulted index means.
#include <Windows.h>
#include <DbgHelp.h>
#include <cstdint>

namespace crew::workers {
using TaskFn=void(*)(void* ctx,int index) noexcept;
using RangeFn=void(*)(void* ctx,std::uint32_t begin,std::uint32_t end) noexcept;
enum class Lane : std::uint8_t { Frame, Sim, Background, Count };   // the order a free worker takes them in

struct Fault {
    int count=0;                 // calls (ParallelFor: pieces) that faulted
    DWORD code=0;                // the first one's exception code, address, index and thread
    const void* address=nullptr;
    int index=-1;
    DWORD thread=0;
    bool dumped=false;           // the first fault of the process, dumped by this Run
};

using DumpWriter=BOOL(WINAPI*)(HANDLE,DWORD,HANDLE,MINIDUMP_TYPE,PMINIDUMP_EXCEPTION_INFORMATION,
                               PMINIDUMP_USER_STREAM_INFORMATION,PMINIDUMP_CALLBACK_INFORMATION);
// The minidump writer for a task's fault (crew::MiniDumpWriter(), serialized; null: no dump) and its dump type.
void SetDumpWriter(DumpWriter writer,MINIDUMP_TYPE type) noexcept;

// The most threads a Run uses, the caller included: 0 = min(hardware - 1, 8) + 1, 1 = the caller alone.
void SetLimit(int threads) noexcept;
// The threads the next Run of a big enough job would use, the caller included.
int Threads() noexcept;
// body(ctx,begin,end) over [0,count); returns when all is done. Returns the faulted pieces' count (0: all ran).
int ParallelFor(Lane lane,std::uint32_t count,std::uint32_t grain,RangeFn body,void* ctx,Fault* fault=nullptr) noexcept;
// fn(ctx,i) for i in [0,count), two indices to a piece. Returns the faulted calls' count (0: all ran to their end).
int Run(TaskFn fn,void* ctx,int count,Fault* fault=nullptr) noexcept;
// The workers ended and joined (tests; the plugin keeps them parked on a semaphore for the process). No batch may be running.
void Shutdown() noexcept;
}  // namespace crew::workers
