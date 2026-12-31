#include "bullet_world_fixture.h"
#include <chrono>
#include <thread>

namespace {
using namespace bulletfixture;
using namespace crew::bulletstep;
using Mode = Arena::Mode;
constexpr unsigned kShots = 3000;
unsigned checks = 0, failures = 0;

void Check(bool ok, const char* expression, int line) {
    ++checks;
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "line %d: %s\n", line, expression);
    }
}
#define CHECK(expr) Check((expr), #expr, __LINE__)

void EndCase(const Arena& a, const Arena& b) {
    CHECK(a.WithinCapacity());
    CHECK(b.WithinCapacity());
    CHECK(World::Live() == 0);
}

Byte* guardedCounter = nullptr;
long* guardedStrong = nullptr;
long previousStrong = 0;
Byte* expectedWrite = nullptr;

LONG CALLBACK Fault(EXCEPTION_POINTERS* exception) {
    const auto& record = *exception->ExceptionRecord;
    auto* address = reinterpret_cast<Byte*>(record.ExceptionInformation[1]);
    // A one-shot object guard models the other owner's release between the
    // successful weak lock and the increment. No racing thread or timer is needed.
    if (record.ExceptionCode == EXCEPTION_GUARD_PAGE && guardedCounter && address == guardedCounter) {
        previousStrong = _InterlockedExchangeAdd(guardedStrong, -1);
        guardedCounter = nullptr;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION) return EXCEPTION_CONTINUE_SEARCH;
    std::fprintf(stderr, "access violation at %p, address %p, operation %zu\n",
                 record.ExceptionAddress, static_cast<void*>(address), record.ExceptionInformation[0]);
    const bool wrongFault = expectedWrite && (address != expectedWrite || record.ExceptionInformation[0] != 1);
    ExitProcess(wrongFault ? 2u : 1u);
}

using Event = std::array<unsigned, 3>;
std::vector<Event> events;
void __fastcall Destroy(Byte* ctrl) { events.push_back({0, Read<unsigned>(ctrl, 16), Read<unsigned>(ctrl, 20)}); }
void __fastcall DeleteControl(Byte* ctrl) { events.push_back({1, Read<unsigned>(ctrl, 16), Read<unsigned>(ctrl, 20)}); }
constexpr Arena::DestroyFn destroy[]{&Destroy, &DeleteControl};

enum class Action { record, move, splice, invalidate };
Action action = Action::record;
Arena* active = nullptr;
World* world = nullptr;
constexpr Box oldBox{{999, 999, 999}, {1001, 1001, 1001}};
constexpr Box newBox{{1999, 999, 999}, {2001, 1001, 1001}};

void __fastcall TypeOne(Byte* c, const Byte*) { events.push_back({2, active->Index(c), 1}); }
void __fastcall TypeTwo(Byte* c, const Byte*) {
    events.push_back({2, active->Index(c), 2});
    switch (action) {
    case Action::record: break;
    case Action::move: world->Move(0, newBox); break;
    case Action::splice:
        active->Remove(4);
        active->Append(7);
        break;
    case Action::invalidate:
        active->Remove(3);
        std::memset(active->Core(3), 0xCD, Arena::kCore);
        Protect(active->Core(3), Arena::kCore, PAGE_NOACCESS);
        break;
    }
}

void Run(Batch& batch, unsigned threads) {
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < threads; ++i) workers.emplace_back(Work, std::ref(batch));
    for (auto& worker : workers) worker.join();
    CHECK(batch.next.load() >= batch.count);
}

template<class Step>
std::vector<unsigned> Drive(Arena& arena, Step step) {
    active = &arena;
    std::vector<unsigned> order;
    auto* head = arena.Head();
    for (auto* node = Read<Byte*>(head, 0); node != head; node = Read<Byte*>(node, 0)) {
        auto* core = Read<Byte*>(node, 0x10);
        order.push_back(arena.Index(core));
        step(core);
    }
    return order;
}

void CompareStep(Arena& a, Arena& b, const Byte* dt, unsigned threads) {
    const auto native = world->Native();
    events.clear();
    const auto order = Drive(a, [&](Byte* core) { native.step(core, dt); });
    const auto reference = events;
    if (action == Action::move) world->Move(0, oldBox);
    events.clear();
    Walk walk;
    walk.Start(b.Container());
    const auto actual = Drive(b, [&](Byte* core) {
        walk.Advance(native, core, dt, [&](Batch& batch) {
            if (threads == 1) Work(batch);
            else Run(batch, threads);
        });
    });
    walk.Finish();
    CHECK(order == actual);
    CHECK(events == reference);
    CHECK(walk.resyncs == 0);
    CHECK(a.Same(b));
    EndCase(a, b);
    std::printf("step: %u segments, %u barriers, %u swept, %zu callbacks, %u resyncs\n",
                walk.segments, walk.barriers, walk.swept, events.size(), walk.resyncs);
}

bool Touches(const Job& job, const Box& box, double margin) {
    double enter = 0, leave = 1;
    for (unsigned axis = 0; axis < 3; ++axis) {
        const double start = Read<float>(job.core, 0xBB0 + 4 * axis);
        const double delta = job.to[axis] - start;
        const double radius = job.extent[axis] + margin;
        const double lo = box.lo[axis] - radius, hi = box.hi[axis] + radius;
        if (delta == 0) {
            if (start < lo || start > hi) return false;
        } else {
            const double x = (lo - start) / delta, y = (hi - start) / delta;
            enter = (std::max)(enter, (std::min)(x, y));
            leave = (std::min)(leave, (std::max)(x, y));
            if (enter > leave) return false;
        }
    }
    return true;
}

void BruteForce(Arena& a) {
    const auto native = world->Native();
    a.Reset(9, Mode::plain, destroy);
    Byte dt[16]{};
    unsigned total = 0, missing = 0, extra = 0, boundary = 0;
    for (unsigned i = 0; i < a.Count(); ++i) {
        auto* c = a.Core(i);
        Begin(native, c);
        Job job{};
        CHECK(Prelude(c, dt, job));
        Sweep(native, job);
        std::array<bool, World::kBodies> found{};
        const auto* ids = Read<unsigned*>(c, 0x818);
        const auto n = Read<unsigned>(c, 0x820);
        total += n;
        for (unsigned j = 0; j < n; ++j) {
            CHECK(ids[j] < found.size());
            if (ids[j] < found.size()) found[ids[j]] = true;
        }
        for (unsigned j = 0; j < found.size(); ++j) {
            const auto box = world->Bounds(j);
            if (found[j] == Touches(job, box, 0)) continue;
            if (Touches(job, box, -1e-4) != Touches(job, box, 1e-4)) ++boundary;
            else if (found[j]) ++extra;
            else ++missing;
        }
    }
    std::printf("brute force: %u hits, %u missing, %u extra, %u boundary differences\n",
                total, missing, extra, boundary);
    CHECK(total > 0);
    CHECK(missing == 0);
    CHECK(extra == 0);
    CHECK(a.WithinCapacity());
    CHECK(World::Live() == 0);
}

void LastRelease() {
    Arena a(64), b(64);
    const auto native = world->Native();
    const auto original = reinterpret_cast<StepFn>(world->Base() + 0x2349D0);
    Byte dt[16]{};
    for (auto* arena : {&a, &b}) {
        arena->Reset(13, Mode::plain, destroy);
        auto* c = arena->Core(0);
        auto* ctrl = arena->Control(0);
        Write(ctrl, 8, 1u);
        Write(ctrl, 12, 1u);
        guardedStrong = reinterpret_cast<long*>(ctrl + 8);
        guardedCounter = arena->Object(0) + 0x2C;
        previousStrong = 0;
        events.clear();
        Protect(arena->Object(0), 0x1000, PAGE_READWRITE | PAGE_GUARD);
        if (arena == &a) original(c, dt);
        else {
            Job job{};
            CHECK(Prelude(c, dt, job));
            Sweep(native, job);
        }
        CHECK(guardedCounter == nullptr);
        CHECK(previousStrong == 2);
        const std::vector<Event> expected{{0, 0, 0}, {1, 0, 0}};
        CHECK(events == expected);
    }
    CHECK(a.Same(b));
    EndCase(a, b);
}

void RandomCases(Arena& a, Arena& b) {
    const auto native = world->Native();
    const auto original = reinterpret_cast<StepFn>(world->Base() + 0x2349D0);
    Byte dt[16]{};
    for (unsigned round = 0; round < 8; ++round) {
        Write(dt, 4, round & 1);
        Write(dt, 8, round + 3);
        a.Reset(round + 1, Mode::prelude, destroy);
        b.Reset(round + 1, Mode::prelude, destroy);
        events.clear();
        for (unsigned i = 0; i < a.Count(); ++i) original(a.Core(i), dt);
        const auto reference = events;
        events.clear();
        for (unsigned i = 0; i < b.Count(); ++i) {
            Job job;
            if (Prelude(b.Core(i), dt, job)) Sweep(native, job);
        }
        CHECK(events == reference);
        CHECK(a.Same(b));
        EndCase(a, b);
        a.Reset(round + 1, Mode::mixed, destroy);
        b.Reset(round + 1, Mode::mixed, destroy);
        CompareStep(a, b, dt, 1 + round % 4);
    }
    std::printf("prelude and mixed step: %u bullets each\n", a.Count() * 8);
}

void BarrierCases() {
    Arena a(8), b(8);
    Byte dt[16]{};
    const auto saved = world->Bounds(0);
    world->Move(0, oldBox);
    action = Action::move;
    for (Arena* arena : {&a, &b}) {
        arena->Reset(4, Mode::plain, destroy);
        Write(arena->Core(2), 0xAF0, 2u);
        for (unsigned i : {0u, 1u, 3u, 4u}) {
            Byte* c = arena->Core(i);
            const float x = i == 0 || i == 3 ? 1000.0f : 2000.0f;
            const float start[4]{x - 2, 1000, 1000, 1};
            std::memcpy(c + 0xB80, start, sizeof start);
            std::memcpy(c + 0xBB0, start, sizeof start);
            std::memset(c + 0xB90, 0, 32);
            Write(c, 0xB90, 240.0f);
            Write(c, 0xBE0, 0.125f);
        }
    }
    CompareStep(a, b, dt, 1);
    for (unsigned i : {0u, 1u, 3u, 4u}) {
        const unsigned hits = i == 0 || i == 4 ? 1 : 0;
        CHECK(Read<unsigned>(b.Core(i), 0x820) == hits);
        if (hits) CHECK(*Read<unsigned*>(b.Core(i), 0x818) == 0);
    }
    world->Move(0, saved);

    action = Action::splice;
    for (Arena* arena : {&a, &b}) {
        arena->Reset(7, Mode::plain, destroy);
        Write(arena->Core(2), 0xAF0, 2u);
        arena->Remove(7);
    }
    CompareStep(a, b, dt, 1);
    CHECK(Read<unsigned>(b.Object(4), 0x2C) == 0);
    CHECK(Read<unsigned>(b.Object(7), 0x2C) == 1);
    action = Action::record;
}

unsigned stepCalls = 0;
void __fastcall CountStep(Byte* core, const Byte* dt) {
    ++stepCalls;
    world->Native().step(core, dt);
}

void Skips() {
    Arena a(8), b(8);
    Byte dt[16]{};
    auto native = world->Native();
    a.Reset(99, Mode::plain, destroy);
    b.Reset(99, Mode::plain, destroy);
    Drive(a, [&](Byte* c) { native.step(c, dt); });
    Walk walk;
    walk.Start(b.Container());
    for (unsigned i = 0; i < 8; ++i)
        if (i != 3) walk.Advance(native, b.Core(i), dt, Work);
    CHECK(walk.resyncs == 1 && walk.segments == 1);
    CHECK(a.Same(b));
    for (unsigned i = 0; i < 8; ++i) {
        CHECK(Read<unsigned>(b.Object(i), 0x2C) == 1);
        CHECK(std::memcmp(a.Core(i) + 0xB80, b.Core(i) + 0xB80, 32) == 0);
    }
    walk.Advance(native, b.Core(3), dt, Work);
    CHECK(walk.resyncs == 2 && walk.segments == 1);
    CHECK(Read<unsigned>(b.Object(3), 0x2C) == 1);
    CHECK(a.Same(b));
    walk.Finish();
    EndCase(a, b);

    b.Reset(99, Mode::plain, destroy);
    Write(b.Core(5), 0xAF0, 2u);
    active = &b;
    action = Action::invalidate;
    Walk invalidate;
    invalidate.Start(b.Container());
    std::array<Byte, Arena::kCore> before{};
    for (unsigned i = 0; i < 8; ++i) {
        if (i == 3) continue;
        if (i == 5) std::memcpy(before.data(), b.Core(3), before.size());
        invalidate.Advance(native, b.Core(i), dt, Work);
    }
    invalidate.Finish();
    Protect(b.Core(3), Arena::kCore, PAGE_READWRITE);
    CHECK(b.Core(3)[0] == 0xCD);
    std::memcpy(b.Core(3), before.data(), before.size());
    CHECK(invalidate.segments == 2 && invalidate.barriers == 1 && invalidate.resyncs == 1);
    for (unsigned i = 0; i < 8; ++i)
        CHECK(Read<unsigned>(b.Object(i), 0x2C) == (i == 5 ? 0u : 1u));
    EndCase(a, b);
    action = Action::record;

    b.Reset(99, Mode::plain, destroy);
    Arena lone(1);
    lone.Reset(10, Mode::plain, destroy);
    Walk outsider;
    outsider.Start(b.Container());
    native.step = &CountStep;
    stepCalls = 0;
    for (unsigned i = 0; i < 8; ++i) {
        if (i == 2) outsider.Advance(native, lone.Core(0), dt, Work);
        outsider.Advance(native, b.Core(i), dt, Work);
    }
    CHECK(stepCalls == 1);
    CHECK(outsider.resyncs == 1 && outsider.segments == 1);
    CHECK(a.Same(b));
    outsider.Finish();
    outsider.Advance(native, lone.Core(0), dt, Work);
    CHECK(stepCalls == 2);
    CHECK(lone.WithinCapacity());
    EndCase(a, b);
}

struct Probe {
    Source havok;
    unsigned prepared = 0;
    std::atomic<unsigned> collected{0}, finished{0}, errors{0};
    static void Prepare(void* self) {
        auto& p = *static_cast<Probe*>(self);
        if (p.collected != p.prepared * 32 || p.finished != p.prepared * 4) ++p.errors;
        ++p.prepared;
    }
    static void First(void* self, const Query& q) {
        auto& p = *static_cast<Probe*>(self);
        if (p.prepared != 1 + active->Index(q.core) / 33) ++p.errors;
        p.havok.collect(p.havok.self, q);
    }
    static void Append(void* self, const Query& q) {
        auto& p = *static_cast<Probe*>(self);
        if (p.prepared != 1 + active->Index(q.core) / 33) ++p.errors;
        ++p.collected;
        auto* collector = q.core + kCollector;
        Read<const Arena::AddFn*>(collector, 0)[0](collector, 0);
    }
    static void Finish(void* self) noexcept {
        auto& p = *static_cast<Probe*>(self);
        // Every Work here runs on a fresh thread, including threads finding no jobs.
        static thread_local bool finishedOnce = false;
        if (finishedOnce) ++p.errors;
        finishedOnce = true;
        ++p.finished;
    }
};

void SecondSource() {
    Arena a(65), b(65);
    Probe probe{world->Havok()};
    const Source sources[]{{&probe, nullptr, &Probe::First, nullptr},
                           {&probe, &Probe::Prepare, &Probe::Append, &Probe::Finish}};
    Byte dt[16]{};
    for (auto* arena : {&a, &b}) {
        arena->Reset(3, Mode::plain, destroy);
        Write(arena->Core(32), 0xAF0, 1u);
        auto native = world->Native();
        if (arena == &b) {
            native.sources = sources;
            native.sourceCount = 2;
        }
        Walk walk;
        walk.Start(arena->Container());
        Drive(*arena, [&](Byte* c) {
            walk.Advance(native, c, dt, [](Batch& batch) { Run(batch, 4); });
        });
        walk.Finish();
        CHECK(walk.segments == 2 && walk.swept == 64 && walk.resyncs == 0);
    }
    CHECK(probe.prepared == 2 && probe.finished == 8 && probe.collected == 64 && probe.errors == 0);
    for (unsigned i = 0; i < a.Count(); ++i) {
        if (i == 32) continue;
        const auto n = Read<unsigned>(a.Core(i), 0x820);
        auto* x = Read<unsigned*>(a.Core(i), 0x818);
        auto* y = Read<unsigned*>(b.Core(i), 0x818);
        CHECK(Read<unsigned>(b.Core(i), 0x820) == n + 1);
        CHECK(std::memcmp(x, y, n * sizeof(unsigned)) == 0 && y[n] == 0);
    }
    EndCase(a, b);
}

void FrozenRound(Arena& arena, unsigned threads, bool corrupt) {
    const Source sources[]{world->Havok(), {world->Bodies(), nullptr, [](void* self, const Query&) {
        *static_cast<volatile Byte*>(self) = 0xCD;
    }, nullptr}};
    auto native = world->Native();
    native.sources = sources;
    native.sourceCount = corrupt ? 2 : 1;
    Byte dt[16]{};
    Walk walk;
    walk.Start(arena.Container());
    Drive(arena, [&](Byte* c) {
        walk.Advance(native, c, dt, [&](Batch& batch) { Run(batch, threads); });
    });
    walk.Finish();
    CHECK(walk.swept == arena.Count() && walk.segments == 1 && walk.resyncs == 0);
}

void Concurrency(Arena& a, Arena& b) {
    const auto native = world->Native();
    Byte dt[16]{};
    world->Freeze(true);
    for (unsigned round = 0; round < 20; ++round) {
        a.Reset(500 + round, Mode::plain, destroy);
        Drive(a, [&](Byte* c) { native.step(c, dt); });
        for (unsigned threads : {1u, 2u, 4u, 8u}) {
            b.Reset(500 + round, Mode::plain, destroy);
            FrozenRound(b, threads, false);
            CHECK(a.Same(b));
            EndCase(a, b);
        }
    }
    world->Freeze(false);
    std::printf("read-only: 1/2/4/8 threads x 20 rounds x %u bullets\n", a.Count());
    std::printf("positive control: one changed byte, expecting an arena difference\n");
    b.Core(2)[0xB90] ^= 1;
    CHECK(!a.Same(b));
    b.Core(2)[0xB90] ^= 1;
    CHECK(a.Same(b));
}

DWORD WriteControl(const std::filesystem::path& path) {
    wchar_t exe[MAX_PATH + 1];
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH + 1);
    Require(length && length <= MAX_PATH, "GetModuleFileNameW");
    std::wstring command = L"\"" + std::wstring(exe) + L"\" \"" + path.wstring() + L"\" --write-control";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION child{};
    Require(CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, 0,
                           nullptr, nullptr, &startup, &child) != FALSE, "CreateProcessW");
    CloseHandle(child.hThread);
    Require(WaitForSingleObject(child.hProcess, INFINITE) == WAIT_OBJECT_0, "WaitForSingleObject");
    DWORD code = 0;
    Require(GetExitCodeProcess(child.hProcess, &code) != FALSE, "GetExitCodeProcess");
    CloseHandle(child.hProcess);
    return code;
}

void Suite(const std::filesystem::path& path) {
    Mapping mapping(path);
    World fixture(mapping.Base());
    world = &fixture;
    Patches barriers(mapping.Base());
    barriers.Jump(0x234420, &TypeOne);
    barriers.Jump(0x233CB0, &TypeTwo);
    Arena a(kShots), b(kShots);
    BruteForce(a);
    LastRelease();
    RandomCases(a, b);
    BarrierCases();
    Skips();
    SecondSource();
    Concurrency(a, b);
    std::printf("positive control: expecting a child write fault\n");
    const DWORD code = WriteControl(path);
    std::printf("write control exit = %lu\n", code);
    CHECK(code == 1);
    CHECK(World::Live() == 0);
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const bool child = argc == 3 && std::wcscmp(argv[2], L"--write-control") == 0;
    const auto start = std::chrono::steady_clock::now();
    try {
        if (argc < 2 || !std::filesystem::exists(argv[1])) return 77;
        auto* handler = AddVectoredExceptionHandler(1, &Fault);
        Require(handler != nullptr, "AddVectoredExceptionHandler");
        if (child) {
            Mapping mapping(argv[1]);
            World fixture(mapping.Base());
            world = &fixture;
            Arena arena(kShots);
            arena.Reset(500, Mode::plain, destroy);
            expectedWrite = world->Bodies();
            world->Freeze(true);
            FrozenRound(arena, 1, true);
            return 2;
        }
        const DllCopy copy(argv[1]);
        Suite(copy.Path());
        RemoveVectoredExceptionHandler(handler);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        if (child) return 2;
        ++failures;
    }
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    std::printf("elapsed %.3fs, checks=%u failures=%u\n", elapsed.count(), checks, failures);
    return failures || !checks ? 1 : 0;
}
