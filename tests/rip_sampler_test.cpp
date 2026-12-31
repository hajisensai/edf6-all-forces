// The target is another copy of this test, never a game process.
#include "../tools/rip_capture.h"

#include <cstdio>
#include <fstream>
#include <string>

namespace {

bool Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FAIL", what);
    return ok;
}

__declspec(noinline) void Busy(const char* path) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    // The sampler flushes the first sample. In the exit case leave right then.
    while (!GetFileAttributesExA(path, GetFileExInfoStandard, &info) || !info.nFileSizeLow) {
        for (int i = 0; i < 10000; ++i) YieldProcessor();
    }
}

bool Run(bool exits) {
    const auto name = "rip-" + std::to_string(GetCurrentProcessId()) + (exits ? "-exit.txt" : "-full.txt");
    const auto done = name + ".done";
    std::string command = "rip_sampler_test.exe " + (exits ? name : done);
    STARTUPINFOA si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION child{};
    if (!CreateProcessA(".\\rip_sampler_test.exe", command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &child))
        return false;
    bool ok = Check(!rip::OpenOwnedThread(GetCurrentProcessId(), child.dwThreadId), "reject foreign thread");
    HANDLE denied = OpenThread(THREAD_QUERY_INFORMATION | THREAD_SUSPEND_RESUME, FALSE, child.dwThreadId);
    CONTEXT ctx{};
    ok &= Check(denied && rip::Take(child.hProcess, denied, ctx) == rip::Capture::skipped, "no context access");
    if (denied) CloseHandle(denied);
    ok &= Check(ResumeThread(child.hThread) == 0, "zero suspend count after failed context");
    const auto args = ".\\rip_sampler.exe " + std::to_string(child.dwProcessId) +
                      (exits ? " 5 3 " : " 1 3 ") + name + " 2>&1";
    FILE* pipe = _popen(args.c_str(), "r");
    std::string log;
    if (pipe) {
        char buf[512];
        while (std::fgets(buf, sizeof buf, pipe)) log += buf;
        const int rc = _pclose(pipe);
        std::printf("%s", log.c_str());
        ok &= Check(log.find("window_us ") != std::string::npos, "actual time bounds");
        ok &= Check(exits ? rc != 0 && log.find("incomplete: target exited") != std::string::npos : rc == 0,
                    "sampler exit status and reason");
    } else ok = false;
    if (!exits) {
        ok &= Check(ResumeThread(child.hThread) == 0, "zero suspend count after sampling");
        NT_TIB bounds{};
        const bool bounded = rip::Bounds(child.hProcess, child.hThread, bounds);
        const auto result = rip::Take(child.hProcess, child.hThread, ctx);
        ok &= Check(ResumeThread(child.hThread) == 0, "zero suspend count before unwind");
        const auto top = reinterpret_cast<DWORD64>(bounds.StackBase);
        ok &= Check(bounded && result == rip::Capture::ready && rip::stack.base == ctx.Rsp &&
                    ctx.Rsp < top && rip::stack.size == (std::min<DWORD64>)(65536, top - ctx.Rsp),
                    "capture stops at stack base or 64 KiB");
        bool restored = true;
        HANDLE queryOnly = OpenThread(THREAD_QUERY_INFORMATION, FALSE, child.dwThreadId);
        if (queryOnly) {
            // No suspend right on this handle. A failed resume must not be reported as success.
            rip::Suspension guard(queryOnly, restored);
        }
        ok &= Check(queryOnly && !restored, "resume failure reported");
        if (queryOnly) CloseHandle(queryOnly);
        std::ofstream(done) << "done";
    }
    if (WaitForSingleObject(child.hProcess, 3000) != WAIT_OBJECT_0) {
        TerminateProcess(child.hProcess, 1);  // our own busy test only
        ok = false;
    }
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    std::ifstream file(name);
    const auto prefix = "T " + std::to_string(child.dwThreadId) + " ";
    bool sampled = false;
    for (std::string line; std::getline(file, line); )
        if (line.find(prefix) == 0 && line.find("rip_sampler_test.exe+") != std::string::npos) sampled = true;
    ok &= Check(sampled, "busy thread unwound");
    file.close();
    std::remove(name.c_str());
    if (!exits) std::remove(done.c_str());
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2) {
        Busy(argv[1]);
        return 0;
    }
    char live[] = "abcde", copy[6]{};
    rip::stack.base = reinterpret_cast<DWORD64>(live + 1);
    rip::stack.size = 3;
    std::memcpy(rip::stack.data, "XYZ", 3);
    DWORD n = 0;
    bool ok = Check(rip::Read(GetCurrentProcess(), rip::stack.base - 1, copy, 5, &n) && n == 5 &&
                    !std::strcmp(copy, "aXYZe"), "snapshot wins, both edges from live memory");
    ok &= Run(false);
    ok &= Run(true);
    return ok ? 0 : 1;
}
