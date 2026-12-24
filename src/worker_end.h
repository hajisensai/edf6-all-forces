// A worker thread's end, taken by the game thread. What a worker says last ("done") is not its end: it still lets go of what it holds on
// its stack, runs the DLLs' detach under the loader's lock and may stand without a processor all through it (run 12 of 2026-12-23: the
// game thread 139 ms in a wait for a build thread that had said done). So in play a worker is over when its thread is, that is asked
// (Take), and one not over yet is asked again the next tick. Only where what the worker reads goes away is it waited for (WaitOver).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace crew::workerend {
inline bool Over(HANDLE thread) noexcept { return thread && WaitForSingleObject(thread,0)==WAIT_OBJECT_0; }
// Over within `ms`, for a tick that has a time of its own to spend on it (0 or less, or not a number: asked only).
inline bool Within(HANDLE thread,double ms) noexcept {
    return thread && WaitForSingleObject(thread,ms>0.0 ? static_cast<DWORD>(ms<60000.0 ? ms : 60000.0) : 0)==WAIT_OBJECT_0;
}
// The handle closed and cleared when the thread is over; else left (false). Never waits.
inline bool Take(HANDLE& thread) noexcept {
    if(!Over(thread))return false;
    CloseHandle(thread);
    thread=nullptr;
    return true;
}
// For the end of a scene or a map alone: what the thread reads is freed next, so it is waited for however long it takes.
inline void WaitOver(HANDLE& thread) noexcept {
    if(!thread)return;
    WaitForSingleObject(thread,INFINITE);
    CloseHandle(thread);
    thread=nullptr;
}
}  // namespace crew::workerend
