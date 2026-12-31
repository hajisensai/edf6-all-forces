#pragma once

#include "bullet_step_logic.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <malloc.h>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>

namespace bulletfixture {
using Byte = unsigned char;
using crew::bulletstep::detail::Read;
using crew::bulletstep::detail::Write;

inline void Require(bool ok, const char* what) {
    if (!ok) throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), what);
}

class Mapping {
public:
    explicit Mapping(const std::filesystem::path& path) {
        handle_ = LoadLibraryExW(path.c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
        Require(handle_ != nullptr, "LoadLibraryExW");
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(Base());
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(Base() + dos->e_lfanew);
        if (nt->FileHeader.TimeDateStamp != 0x678CCB46) {
            FreeLibrary(handle_);
            throw std::runtime_error("unexpected EDF.dll timestamp");
        }
    }
    ~Mapping() { FreeLibrary(handle_); }
    Mapping(const Mapping&) = delete;
    Mapping& operator=(const Mapping&) = delete;
    Byte* Base() const { return reinterpret_cast<Byte*>(handle_); }
private:
    HMODULE handle_ = nullptr;
};

// The child maps this same private copy in its own process. Even an intentional
// protection fault leaves cleanup to the parent, after both mappings are gone.
class DllCopy {
public:
    explicit DllCopy(const std::filesystem::path& original) {
        wchar_t temp[MAX_PATH + 1];
        const DWORD length = GetTempPath2W(MAX_PATH + 1, temp);
        Require(length && length <= MAX_PATH, "GetTempPath2W");
        dir_ = std::filesystem::path(temp) / (L"edf6-bullet-" + std::to_wstring(GetCurrentProcessId()));
        path_ = dir_ / L"EDF.dll";
        Require(CreateDirectoryW(dir_.c_str(), nullptr) != FALSE, "CreateDirectoryW");
        if (!CopyFileW(original.c_str(), path_.c_str(), TRUE)) {
            const DWORD error = GetLastError();
            RemoveDirectoryW(dir_.c_str());
            throw std::system_error(static_cast<int>(error), std::system_category(), "CopyFileW");
        }
    }
    ~DllCopy() {
        if (!DeleteFileW(path_.c_str()) || !RemoveDirectoryW(dir_.c_str())) {
            std::fprintf(stderr, "DLL cleanup failed: %lu\n", GetLastError());
            std::terminate();
        }
    }
    DllCopy(const DllCopy&) = delete;
    DllCopy& operator=(const DllCopy&) = delete;
    const std::filesystem::path& Path() const { return path_; }
private:
    std::filesystem::path dir_, path_;
};

inline DWORD Protect(void* address, std::size_t size, DWORD mode) {
    DWORD old;
    Require(VirtualProtect(address, size, mode, &old) != FALSE, "VirtualProtect");
    return old;
}

struct Pages {
    const std::size_t size;
    Byte* const data;
    explicit Pages(std::size_t bytes) : size(bytes), data(static_cast<Byte*>(
        VirtualAlloc(nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE))) {
        Require(data != nullptr, "VirtualAlloc");
    }
    ~Pages() { VirtualFree(data, 0, MEM_RELEASE); }
    Pages(const Pages&) = delete;
    Pages& operator=(const Pages&) = delete;
};

class Patches {
public:
    explicit Patches(Byte* base) : base_(base) {}
    ~Patches() {
        for (auto it = saved_.rbegin(); it != saved_.rend(); ++it)
            Apply(it->address, it->bytes, it->length);
    }
    Patches(const Patches&) = delete;
    Patches& operator=(const Patches&) = delete;
    template<class Fn> void Jump(unsigned rva, Fn fn) {
        Byte code[12]{0x48, 0xB8};
        static_assert(sizeof(fn) == 8);
        Write(code, 2, fn);
        code[10] = 0xFF;
        code[11] = 0xE0;
        Set(rva, code, sizeof code);
    }
    void Pointer(unsigned rva, Byte* value) { Set(rva, &value, sizeof value); }
private:
    struct Saved { Byte* address; std::size_t length; Byte bytes[12]; };
    void Set(unsigned rva, const void* source, std::size_t length) {
        Saved old{base_ + rva, length, {}};
        std::memcpy(old.bytes, old.address, length);
        saved_.push_back(old);
        Apply(old.address, source, length);
    }
    static void Apply(Byte* address, const void* source, std::size_t length) {
        const DWORD old = Protect(address, length, PAGE_EXECUTE_READWRITE);
        std::memcpy(address, source, length);
        Protect(address, length, old);
        Require(FlushInstructionCache(GetCurrentProcess(), address, length) != FALSE, "FlushInstructionCache");
    }
    Byte* base_;
    std::vector<Saved> saved_;
};

struct Box { float lo[3], hi[3]; };

class World {
public:
    static constexpr unsigned kBodies = 6000;
    explicit World(Byte* image) : image_(image), patches_(image) {
        // An unresolved image has no Havok TLS allocator.
        patches_.Jump(0x97A6B0, &Allocate);
        patches_.Jump(0x978FB0, &Release);
        patches_.Pointer(0x20F1D00, defaults_.data);
        Write(shapes_.data, 0x1418, &BoxAabb);
        patches_.Pointer(0x20F1930, shapes_.data);

        std::mt19937 rng(5);
        for (unsigned i = 0; i < kBodies; ++i) {
            Box box{};
            for (unsigned axis = 0; axis < 3; ++axis) {
                const float center = std::uniform_real_distribution<float>(-200, 200)(rng);
                const float half = std::uniform_real_distribution<float>(0.1f, 5)(rng);
                box.lo[axis] = center - half;
                box.hi[axis] = center + half;
            }
            SetBody(i, box);
        }
        Rebuild();
        auto* bp = bp_.data;
        Write(bp, 8, bp + 0x100);
        Write(bp, 0x110, bp + 0x200);
        Write(bp, 0x210, bodies_.data);
        Write(bp, 0x10, bp + 0x300);
        Write(bp, 0x18, 1u);
        Write(bp, 0x300, tree_.data);
        tree_.data[0x20] = 1;
        tree_.data[0x1AE0] = 2;
        Write(tree_.data, 8, reinterpret_cast<std::uintptr_t>(nodes_.data) -
                             reinterpret_cast<std::uintptr_t>(tree_.data + 8));

        auto* vt = hknp_.data + 0x400;
        Write(vt, 2 * 8, &Null);
        Write(vt, 3 * 8, &Null);
        Write(vt, 13 * 8, &Valid);
        Write(vt, 16 * 8, &Body);
        Write(vt, 0x1B8, &Cast);
        auto* reader = hknp_.data + 0x20;
        Write(reader, 0, vt);
        Write(reader, 8, bodies_.data);
        Write(reader, 16, bp);
        Write(reader, 24, image_);
        Write(system_.data, 0x68, hknp_.data);
        patches_.Pointer(0x20B2958, system_.data);
        Write(filter_.data, 8, filter_.data + 0x100);
        Write(filter_.data, 0x100, filter_.data + 0x200);
        Write(filter_.data, 0x200 + 6 * 8, &Filter);
        patches_.Pointer(0x20B2970, filter_.data);

        world_ = system_.data + 0x10;
        Write(system_.data, 0, image_);
        source_ = {&world_, nullptr, &Collect, nullptr};
    }
    ~World() { Freeze(false); }
    crew::bulletstep::Source Havok() const { return source_; }
    crew::bulletstep::Native Native() const {
        using namespace crew::bulletstep;
        return {&source_, 1, reinterpret_cast<ClearFn>(image_ + 0x236D90),
                reinterpret_cast<SplitFn>(image_ + 0x2359C0), reinterpret_cast<StepFn>(image_ + 0x233BD0)};
    }
    Byte* Base() const { return image_; }
    Byte* Bodies() const { return bodies_.data; }
    static long Live() { return live_.load(); }
    Box Bounds(unsigned i) const { return Read<Box>(BodyAt(i), 0x60); }
    void Move(unsigned i, const Box& box) {
        SetBody(i, box);
        Rebuild();
    }
    void Freeze(bool freeze) {
        if (!freeze) {
            for (const auto& range : frozen_) Protect(range.start, range.size, range.previous);
            frozen_.clear();
            return;
        }
        if (!frozen_.empty()) return;
        for (const auto* pages : {&bodies_, &nodes_, &tree_, &bp_, &hknp_, &system_, &filter_, &defaults_, &shapes_})
            FreezeRange(pages->data, pages->size);
        // An existing mapping may have different protections on adjacent regions.
        Byte* const end = image_ + 0x213E000;
        for (Byte* p = image_ + 0x1F54000; p < end;) {
            MEMORY_BASIC_INFORMATION info{};
            Require(VirtualQuery(p, &info, sizeof info) != 0, "VirtualQuery");
            Byte* next = (std::min)(end, static_cast<Byte*>(info.BaseAddress) + info.RegionSize);
            FreezeRange(p, next - p);
            p = next;
        }
    }

private:
    struct Range { Byte* start; std::size_t size; DWORD previous; };
    void FreezeRange(Byte* start, std::size_t size) {
        frozen_.push_back({start, size, 0});
        frozen_.back().previous = Protect(start, size, PAGE_READONLY);
    }
    inline static std::atomic<long> live_{0};
    static void* __fastcall Allocate(std::size_t size) {
        void* memory = _aligned_malloc(size, 16);
        if (!memory) throw std::bad_alloc();
        ++live_;
        return memory;
    }
    static void __fastcall Release(Byte* ref) {
        if (!Read<long long>(ref, 8)) return;
        if (_InterlockedExchangeAdd64(reinterpret_cast<long long*>(ref + 16), -1) == 1) {
            _aligned_free(ref);
            --live_;
        }
    }
    static void __fastcall BoxAabb(const Byte* shape, const float* transform, float* out) {
        for (unsigned i = 0; i < 3; ++i) {
            out[i] = transform[12 + i] + Read<float>(shape, 0x40 + i * 4);
            out[4 + i] = transform[12 + i] + Read<float>(shape, 0x50 + i * 4);
        }
        out[3] = out[7] = 0;
    }
    static void* __fastcall Null(void*) { return nullptr; }
    static int __fastcall Valid(void*, unsigned id) { return id < kBodies; }
    static void* __fastcall Body(void* reader, unsigned id) {
        return Read<Byte*>(reader, 8) + id * 0xB0;
    }
    static void* __fastcall Cast(void* reader, void* query, void* transform, void* collector, void* context) {
        using Fn = void*(__fastcall*)(void*, void*, void*, void*, void*, void*, void*);
        const auto cast = reinterpret_cast<Fn>(Read<Byte*>(reader, 24) + 0x1602CD0);
        return cast(Read<void*>(reader, 16), query, transform, nullptr, collector, context, nullptr);
    }
    static bool __fastcall Filter(void*, int, const Byte* args, const Byte* body) {
        return (Read<unsigned>(body, 0x50) * 7 + Read<unsigned>(args, 4)) % 3 != 0;
    }
    static void Collect(void* self, const crew::bulletstep::Query& query) {
        using Fn = void(__fastcall*)(void*, void*, const float*, const float*, const float*);
        auto* world = *static_cast<Byte**>(self);
        const auto cast = reinterpret_cast<Fn>(Read<Byte*>(world - 0x10, 0) + 0x11A70B0);
        cast(query.core + crew::bulletstep::kCollector, world, query.from, query.to, query.extent);
    }

    Byte* BodyAt(unsigned id) const { return bodies_.data + id * 0xB0; }
    void SetBody(unsigned id, const Box& box) {
        Write(BodyAt(id), 0x50, id);
        Write(BodyAt(id), 0x60, box);
    }
    void Rebuild() {
        std::vector<unsigned> ids(kBodies);
        std::iota(ids.begin(), ids.end(), 0u);
        next_ = 1;
        Box root{};
        Build(ids.data(), kBodies, root);
    }
    unsigned Build(unsigned* ids, unsigned count, Box& bounds) {
        const unsigned index = next_++;
        auto* node = nodes_.data + index * 0x80;
        bounds = Bounds(ids[0]);
        for (unsigned i = 1; i < count; ++i) {
            const Box box = Bounds(ids[i]);
            for (unsigned a = 0; a < 3; ++a) {
                bounds.lo[a] = (std::min)(bounds.lo[a], box.lo[a]);
                bounds.hi[a] = (std::max)(bounds.hi[a], box.hi[a]);
            }
        }
        const bool leaf = count <= 4;
        if (!leaf) {
            unsigned axis = 0;
            for (unsigned a = 1; a < 3; ++a)
                if (bounds.hi[a] - bounds.lo[a] > bounds.hi[axis] - bounds.lo[axis]) axis = a;
            std::sort(ids, ids + count, [this, axis](unsigned x, unsigned y) {
                return Bounds(x).lo[axis] < Bounds(y).lo[axis];
            });
        }
        for (unsigned lane = 0; lane < 4; ++lane) {
            // Empty lanes have inverted bounds, so they cannot contribute a body.
            Box child{{1, 1, 1}, {-1, -1, -1}};
            unsigned id = 0;
            if (!leaf) {
                const unsigned first = count * lane / 4;
                id = Build(ids + first, count * (lane + 1) / 4 - first, child);
            } else if (lane < count) {
                id = ids[lane];
                child = Bounds(id);
            }
            for (unsigned a = 0; a < 3; ++a) {
                Write(node, a * 0x20 + lane * 4, child.lo[a]);
                Write(node, a * 0x20 + 0x10 + lane * 4, child.hi[a]);
            }
            Write(node, 0x60 + lane * 4, id);
        }
        node[0x70] = leaf;
        return index;
    }

    Byte* image_;
    Pages bodies_{kBodies * 0xB0}, nodes_{(kBodies + 1) * 0x80}, tree_{0x2000};
    Pages bp_{0x1000}, hknp_{0x1000}, system_{0x1000}, filter_{0x1000};
    Pages defaults_{0xA00}, shapes_{0x10000};
    unsigned next_ = 1;
    Byte* world_ = nullptr;
    crew::bulletstep::Source source_{};
    std::vector<Range> frozen_;
    Patches patches_;
};

class Arena {
public:
    static constexpr unsigned kCapacity = 2048;
    static constexpr std::size_t kCore = 0x1000;
    using AddFn = void(__fastcall*)(Byte*, unsigned);
    using DestroyFn = void(__fastcall*)(Byte*);
    enum class Mode { plain, prelude, mixed };

    explicit Arena(unsigned count) : count_(count),
        memory_(count * (kCore + kLists + kQueue + kObject + 6 * kControl + kNode) + 0x1000),
        lists_(Base() + kCore * count), queues_(lists_ + kLists * count),
        objects_(queues_ + kQueue * count), controls_(objects_ + kObject * count),
        nodes_(controls_ + 6 * kControl * count), container_(nodes_ + kNode * count) {}

    Byte* Base() const { return memory_.data; }
    std::size_t Size() const { return memory_.size; }
    unsigned Count() const { return count_; }
    Byte* Container() const { return container_; }
    Byte* Head() const { return container_ + 0x40; }
    Byte* Core(unsigned i) const { return Base() + i * kCore; }
    unsigned Index(const Byte* core) const { return static_cast<unsigned>((core - Base()) / kCore); }
    Byte* Node(unsigned i) const { return nodes_ + i * kNode; }
    Byte* Object(unsigned i) const { return objects_ + i * kObject; }
    Byte* Control(unsigned i, unsigned slot = 0) const { return controls_ + (i * 6 + slot) * kControl; }

    void Remove(unsigned i) {
        Byte* node = Node(i);
        auto* prev = Read<Byte*>(node, 8);
        auto* next = Read<Byte*>(node, 0);
        Write(prev, 0, next);
        Write(next, 8, prev);
        Write(container_, 0x10, Read<std::size_t>(container_, 0x10) - 1);
    }
    void Append(unsigned i) {
        auto* tail = Read<Byte*>(Head(), 8);
        auto* node = Node(i);
        Write(node, 0x10, Core(i));
        Write(node, 8, tail);
        Write(node, 0, Head());
        Write(tail, 0, node);
        Write(Head(), 8, node);
        Write(container_, 0x10, Read<std::size_t>(container_, 0x10) + 1);
    }

    void Reset(unsigned seed, Mode mode, const DestroyFn* destroy) {
        std::memset(Base(), 0, Size());
        std::mt19937 rng(seed);
        auto random = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rng); };
        const bool plain = mode == Mode::plain;
        Write(container_, 8, Head());
        Write(Head(), 0, Head());
        Write(Head(), 8, Head());
        for (unsigned i = 0; i < count_; ++i) {
            Byte* c = Core(i);
            Append(i);
            Write(c, 0x800, &add_);
            Write(c, 0x888, c);
            Write(c, 0x890, 1u);
            Write(c, 0x894, 5u);
            auto* list = lists_ + i * kLists;
            for (unsigned offset : kOffsets) {
                Write(c, offset, list);
                Write(c, offset + 12, 0x80000000u | kCapacity);
                list += kCapacity * sizeof(unsigned);
            }
            const float scale = rng() % 10 ? 200.0f : 1.0e4f;
            const bool still = rng() % 16 == 0;
            for (unsigned axis = 0; axis < 3; ++axis) {
                const float p = random(-scale, scale);
                Write(c, 0xB80 + 4 * axis, p);
                Write(c, 0xBB0 + 4 * axis, p);
                Write(c, 0xB90 + 4 * axis, still || rng() % 9 == 0 ? 0.0f : random(-3000, 3000));
                Write(c, 0xBA0 + 4 * axis, still ? 0.0f : random(-10, 10));
            }
            Write(c, 0xB8C, 1.0f);
            Write(c, 0xB9C, random(-1, 1));
            Write(c, 0xBAC, random(-1, 1));
            Write(c, 0xBBC, 1.0f);
            Write(c, 0xBE0, rng() % 4 ? random(0, 3) : 0.0f);
            Write(c, 0xBC0, plain ? 0u : rng() % 2);
            unsigned flags = rng() & 0x7FFE0FFEu;
            if (!plain) {
                if (rng() % 12 == 0) flags |= 1;
                c[0xC00] = rng() % 12 == 0;
            }
            if (mode == Mode::mixed) {
                if (rng() % 12 == 0) flags |= 0x8000;
                const unsigned choice = rng() % 20;
                Write(c, 0xAF0, choice < 3 ? choice : choice == 3 ? 7u : 0u);
            }
            Write(c, 0xAF4, flags);
            c[0x8C1] = 1;
            Write(c, 0x820, 3u);

            auto control = [&](unsigned slot, unsigned strong, unsigned weak) {
                auto* ctrl = Control(i, slot);
                Write(ctrl, 0, destroy);
                Write(ctrl, 8, strong);
                Write(ctrl, 12, weak);
                Write(ctrl, 16, i);
                Write(ctrl, 20, slot);
                return ctrl;
            };
            const unsigned owner = plain ? 3 : rng() % 5;
            if (owner) {
                Write(c, 0x9D8, control(0, owner == 1 ? 0 : owner == 2 ? 1 : 2, owner == 2 ? 1 : 3));
                if (plain || rng() % 5) Write(c, 0x9D0, Object(i));
            }
            Byte* queue = queues_ + i * kQueue;
            const unsigned entries = mode == Mode::mixed ? rng() % 6 : 0u;
            Write(c, 0x6C8, queue);
            Write(c, 0x6D0, std::size_t{6});
            Write(c, 0x6D8, std::size_t{entries});
            for (unsigned e = 0; e < entries; ++e)
                Write(queue, e * 0x50 + 0x38, control(1 + e, 1, 1 + rng() % 2));
        }
    }

    bool WithinCapacity() const {
        for (unsigned i = 0; i < count_; ++i) {
            const auto* c = Core(i);
            if (Read<Byte*>(c, 0x6C8) != queues_ + i * kQueue || Read<std::size_t>(c, 0x6D8) >= 6)
                return false;
            auto* list = lists_ + i * kLists;
            for (unsigned offset : kOffsets) {
                if (Read<Byte*>(c, offset) != list || Read<unsigned>(c, offset + 8) >= kCapacity ||
                    Read<unsigned>(c, offset + 12) != (0x80000000u | kCapacity)) return false;
                list += kCapacity * sizeof(unsigned);
            }
        }
        return true;
    }

    bool Same(const Arena& other) const {
        if (Size() != other.Size()) return false;
        const auto a = reinterpret_cast<std::uintptr_t>(Base());
        const auto b = reinterpret_cast<std::uintptr_t>(other.Base());
        for (std::size_t offset = 0; offset < Size(); offset += 8) {
            const auto x = Read<std::uintptr_t>(Base(), offset);
            const auto y = Read<std::uintptr_t>(other.Base(), offset);
            if (x == y || (x - a < Size() && y - b == x - a)) continue;
            std::printf("arena difference at 0x%zx: %zx vs %zx\n", offset, x, y);
            return false;
        }
        return true;
    }

private:
    static void __fastcall Add(Byte* collector, unsigned id) {
        const unsigned n = Read<unsigned>(collector, 0x20);
        if (n + 1 >= kCapacity) {
            std::fprintf(stderr, "collector at capacity\n");
            std::exit(1);
        }
        Read<unsigned*>(collector, 0x18)[n] = id;
        Write(collector, 0x20, n + 1);
    }
    inline static const AddFn add_ = &Add;
    static constexpr unsigned kOffsets[]{0x818, 0x8C8, 0x8D8};
    static constexpr std::size_t kLists = 3 * kCapacity * sizeof(unsigned);
    static constexpr std::size_t kQueue = 0x200, kObject = 0x40, kControl = 0x20, kNode = 0x20;
    unsigned count_;
    Pages memory_;
    Byte *lists_, *queues_, *objects_, *controls_, *nodes_, *container_;
};

}  // namespace bulletfixture
