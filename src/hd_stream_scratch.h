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
#include <new>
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
inline unsigned Need(const Archive& a,unsigned index,unsigned* memberBytes=nullptr) noexcept {
    if(memberBytes)*memberBytes=0;
    const unsigned cap=Maximum(a);
    if(cap<kSmall || cap>kLargest || index>=Word(a.header+0x14))return 0;
    const auto* entry=a.header+Word(a.header+0x18)+std::size_t(index)*32;
    const unsigned stored=Word(entry+4);
    if(stored<8 || stored>cap)return 0;
    if(memberBytes)*memberBytes=stored;
    return cap;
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
    bool Take(Lease& lease,const Archive& a,unsigned stored=0) noexcept {
        lease.view.file=a.file;lease.view.header=a.header;
        AcquireSRWLockExclusive(&lock);
        lease.generation=generation;
        // A previous failed short read can pin a smaller allocation until
        // archive close. Never write a larger member to that private buffer.
        const bool take=Deferred(a) || (stored && a.buffer.capacity<stored);
        if(take) {
            std::swap(lease.view.buffer,idle);
            lease.view.buffer.tag=a.buffer.tag;
            lease.view.buffer.used=0; // never copy previous bytes during a growth
        }
        ReleaseSRWLockExclusive(&lock);
        return take;
    }
    void Trim(std::uint64_t expected,Vector& old) noexcept {
        AcquireSRWLockExclusive(&lock);
        if(generation==expected)std::swap(old,idle);
        ReleaseSRWLockExclusive(&lock);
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

// 0x3FD00 uses the game's throwing allocator (0x12D85B0). The decoder
// 0x3F6B0 uses it too. Contain C++ exceptions inside a normal /EHsc frame,
// with no SEH filter for access violations or unrelated hardware faults.
enum class Failure {none,allocation,other};
struct Call {std::uintptr_t value=0;Failure error=Failure::none;};
template<class F> Call Invoke(F&& call) noexcept {
    try {return {static_cast<std::uintptr_t>(call()),Failure::none};}
    catch(const std::bad_alloc&) {return {0,Failure::allocation};}
    catch(...) {return {0,Failure::other};}
}
struct Outcome {
    std::uintptr_t result=0;
    std::uint64_t generation=0;
    std::size_t capacity=0;
    unsigned allocations=0;
    bool borrowed=false,reused=false,retried=false,unexpected=false,held=false;
    bool Success() const noexcept {return (result&255u)!=0;}
};

// No extra IO on the successful path. Only a failed allocation may
// retry, at most once. The stock read writes its output size immediately
// after synchronous IO and before entering the decoder (0x6B333). Before
// that point a failed read must retain the archive's original lifetime.
template<class Grow,class Read,class Drop>
Outcome Run(Bank& bank,bool enabled,Archive* archive,void* dest,unsigned* size,unsigned index,
            Grow grow,Read read,Drop drop) noexcept {
    Outcome out{};
    unsigned stored=0;
    const unsigned maximum=enabled && archive ? Need(*archive,index,&stored) : 0;
    if(enabled && archive && !maximum) {
        const auto capacity=Maximum(*archive);
        // This includes a previous error's retained short buffer. An
        // invalid member must not bypass the bounds check via that owner.
        if(capacity>=kSmall && capacity<=kLargest)return out;
    }
    Lease lease{};
    out.borrowed=enabled && archive && bank.Take(lease,*archive,stored);
    out.generation=lease.generation;
    auto& v=lease.view.buffer;
    bool retain=false;
    const auto prepareRetry=[&]() noexcept {
        if(out.borrowed && v.data && v.capacity!=stored)drop(v);
        Vector idle{};bank.Trim(lease.generation,idle);drop(idle);
        out.retried=true;
    };
    for(unsigned attempt=0;attempt<2;++attempt) {
        const unsigned need=attempt ? stored : maximum;
        if(out.borrowed) {
            if(!need)break; // invalid table: never read to an empty buffer
            if(v.data && v.capacity>=need) {
                if(!attempt)out.reused=true;
            } else {
                const Call call=Invoke([&]{return grow(&v,need);});
                if(call.error==Failure::other){out.unexpected=true;break;}
                if(call.error==Failure::allocation)++out.allocations;
                if(!call.value || !v.data || v.capacity<need) {
                    if(attempt)break;
                    // Failed before IO. Only the memory for the requested
                    // member is needed for the second and final attempt.
                    prepareRetry();
                    continue;
                }
            }
            v.used=need;
            out.capacity=v.capacity;
        }
        unsigned decoded=0;
        const Call call=Invoke([&]{return read(out.borrowed ? &lease.view : archive,dest,&decoded,index);});
        out.result=call.value;
        if(out.Success()) {
            if(size)*size=decoded;
            break;
        }
        if(call.error==Failure::allocation)++out.allocations;
        if(call.error==Failure::other)out.unexpected=true;
        retain=!decoded;
        if(attempt || !enabled || !archive || retain || call.error!=Failure::allocation)break;
        // The decoder threw after IO completed. Free unused storage before
        // re-seeking the same member. The request still owns its output.
        prepareRetry();
    }
    if(out.borrowed) {
        if(out.Success() || retain) {
            bank.Return(lease,*archive,out.Success());
            out.held=retain && !v.data;
        }
        drop(v); // all native allocator and release calls are outside the lock
    }
    return out;
}
} // namespace crew::hdstream::scratch
