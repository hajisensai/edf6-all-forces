#pragma once
#include <windows.h>

#include <algorithm>
#include <cstring>

namespace rip {

inline HANDLE OpenOwnedThread(DWORD pid, DWORD tid) {
    HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (t && GetProcessIdOfThread(t) != pid) {
        CloseHandle(t);  // TID reused since the snapshot
        return nullptr;
    }
    return t;
}

// Read the bounds before suspension. If the stack switched or grew beyond them, skip this tick.
inline bool Bounds(HANDLE proc, HANDLE thread, NT_TIB& tib) {
    struct BasicInfo {
        LONG status;
        void* teb;
        HANDLE pid, tid;
        ULONG_PTR affinity;
        LONG priority, basePriority;
    } info{};
    using Query = LONG (NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    static const auto query = reinterpret_cast<Query>(reinterpret_cast<void*>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
    return query && query(thread, 0, &info, sizeof info, nullptr) >= 0 &&
           ReadProcessMemory(proc, info.teb, &tib, sizeof tib, nullptr);
}

struct Suspension {
    HANDLE thread;
    bool& restored;
    Suspension(HANDLE t, bool& result) noexcept : thread(t), restored(result) {}
    Suspension(const Suspension&) = delete;
    ~Suspension() noexcept {
        const DWORD count = ResumeThread(thread);
        restored = count != static_cast<DWORD>(-1) && count != 0;
    }
};

struct Snapshot {
    DWORD64 base;
    SIZE_T size;
    unsigned char data[64 * 1024];
};

// StackWalk64 calls back synchronously on the sampler's only thread.
inline Snapshot stack{};

enum class Capture { skipped, ready, resumeFailed };

inline Capture Take(HANDLE proc, HANDLE thread, CONTEXT& ctx) noexcept {
    NT_TIB tib{};
    if (!Bounds(proc, thread, tib)) return Capture::skipped;
    const auto top = reinterpret_cast<DWORD64>(tib.StackBase);
    const auto low = reinterpret_cast<DWORD64>(tib.StackLimit);
    ctx.ContextFlags = CONTEXT_FULL;
    bool copied = false, restored = false;
    if (SuspendThread(thread) == static_cast<DWORD>(-1)) return Capture::skipped;
    {
        Suspension guard(thread, restored);
        if (GetThreadContext(thread, &ctx) && low <= ctx.Rsp && ctx.Rsp < top) {
            stack.base = ctx.Rsp;
            stack.size = (std::min<SIZE_T>)(sizeof stack.data, top - ctx.Rsp);
            copied = ReadProcessMemory(proc, reinterpret_cast<const void*>(ctx.Rsp),
                                       stack.data, stack.size, nullptr) != FALSE;
        }
    }
    if (!restored) return Capture::resumeFailed;
    return copied ? Capture::ready : Capture::skipped;
}

// Split straddling reads too: the live stack may have changed by the time we unwind.
inline BOOL CALLBACK Read(HANDLE proc, DWORD64 address, PVOID dst, DWORD bytes, LPDWORD read) {
    auto* out = static_cast<unsigned char*>(dst);
    if (read) *read = 0;
    DWORD done = 0;
    while (done < bytes) {
        const DWORD64 at = address + done;
        SIZE_T n = bytes - done;
        if (at >= stack.base && at - stack.base < stack.size) {
            const SIZE_T offset = at - stack.base;
            n = (std::min)(n, stack.size - offset);
            std::memcpy(out + done, stack.data + offset, n);
        } else {
            if (at < stack.base) n = (std::min<SIZE_T>)(n, stack.base - at);
            if (!ReadProcessMemory(proc, reinterpret_cast<const void*>(at), out + done, n, nullptr)) return FALSE;
        }
        done += static_cast<DWORD>(n);
        if (read) *read = done;
    }
    return TRUE;
}

}  // namespace rip
