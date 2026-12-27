// RandomAccessArchive owns the compressed source, not the decompressed
// texture. Its sole consumer in this build (0x6B2A0) calls the synchronous
// file reader, checks completion, decompresses to the request and returns.
// Keep the original allocator and separate per-read storage when calls
// overlap. No borrowed pointers are ever written to a live archive.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <Windows.h>

namespace crew::hdstream::scratch {
struct Vector {
    const void* tag=nullptr;
    unsigned char* data=nullptr;
    std::size_t capacity=0,used=0;
};
struct Archive {
    std::uintptr_t unused[2]{};
    void* file=nullptr;
    Vector directory,buffer;
    const unsigned char* header=nullptr;
};
static_assert(offsetof(Archive,file)==0x10 && offsetof(Archive,directory)==0x18 &&
              offsetof(Archive,buffer)==0x38 && offsetof(Archive,header)==0x58 && sizeof(Archive)==0x60);
static_assert(offsetof(Vector,data)==0x8 && offsetof(Vector,capacity)==0x10 && offsetof(Vector,used)==0x18);
inline unsigned Word(const unsigned char* p) noexcept {
    unsigned v=0;
    std::memcpy(&v,p,sizeof v);
    return v;
}
constexpr unsigned kSmall=64u<<10,kLargest=128u<<20;
inline bool Deferred(const Archive& a) noexcept {
    return !a.buffer.data && !a.buffer.capacity && !a.buffer.used;
}
inline unsigned Maximum(const Archive& a) noexcept {
    if(!a.file || !a.header || a.header!=a.directory.data || a.directory.used<40 ||
       a.directory.used>a.directory.capacity || Word(a.header)!=0x415353 || Word(a.header+4)!=0x110)return 0;
    const unsigned count=Word(a.header+0x14),table=Word(a.header+0x18);
    if(!count || table<40 || table>a.directory.used || count>(a.directory.used-table)/32)return 0;
    return Word(a.header+12);
}
inline bool MayDefer(const Archive& a,const Vector* v,std::size_t size) noexcept {
    return v==&a.buffer && Deferred(a) && size>=kSmall && size<=kLargest && Maximum(a)==size;
}
inline unsigned Need(const Archive& a,unsigned index) noexcept {
    const unsigned cap=Maximum(a);
    if(cap<kSmall || cap>kLargest || index>=Word(a.header+0x14))return 0;
    const auto* entry=a.header+Word(a.header+0x18)+std::size_t(index)*32;
    const unsigned stored=Word(entry+4);
    return stored>=8 && stored<=cap ? cap : 0;
}

// A slot holds at most one free native allocation. Neither reader lifetime,
// allocator/free calls, nor scene teardown are inside this short lock.
struct Lease {
    Archive view;
    std::uint64_t generation=0;
};
struct Bank {
    SRWLOCK lock=SRWLOCK_INIT;
    Vector idle{};
    std::uint64_t generation=1;
    void Take(Lease& lease,const Archive& a) noexcept {
        lease.view.file=a.file;lease.view.header=a.header;
        AcquireSRWLockExclusive(&lock);
        lease.generation=generation;
        std::swap(lease.view.buffer,idle);
        ReleaseSRWLockExclusive(&lock);
        lease.view.buffer.tag=a.buffer.tag;
        lease.view.buffer.used=0; // never copy previous bytes during a growth
    }
    // On error the original archive takes ownership of the allocation
    // until the original destructor waits for and closes the file. A
    // returning old lease can never repopulate a new scene's idle slot.
    void Return(Lease& lease,Archive& a,bool success) noexcept {
        auto& v=lease.view.buffer;
        AcquireSRWLockExclusive(&lock);
        if(!success && Deferred(a) && v.data)std::swap(a.buffer,v);
        else if(success && generation==lease.generation && v.capacity>idle.capacity)std::swap(idle,v);
        ReleaseSRWLockExclusive(&lock);
    }
    void Reset(Vector& old) noexcept {
        AcquireSRWLockExclusive(&lock);
        ++generation;std::swap(old,idle);
        ReleaseSRWLockExclusive(&lock);
    }
};
} // namespace crew::hdstream::scratch
