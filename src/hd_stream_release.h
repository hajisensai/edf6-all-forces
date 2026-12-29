// The native HD worker owns one decoded byte vector per DDS request.
// Only the successful synchronous factory can shorten that vector's life.
// Original holders, completion order, and request destruction are unchanged.
#pragma once
#include "hd_stream_scratch.h"

namespace crew::hdstream::decoded {
struct Upload {
    const void* device=nullptr;
    const void* texture=nullptr;
    const void* view=nullptr;
    unsigned calls=0;
};
struct Holder {
    const void* texture;
    const void* extra;
    const void* view;
    const void* auxiliary;
    unsigned width,height;
};
struct Control {
    const void* vt;
    unsigned uses,weak;
    const Holder* held;
};
struct Resource {
    const void* vt;
    const void* renderer;
    const Holder* held;
    const Control* control;
};
struct Request {
    const void* vt;
    const void* stream;
    const void* archive;
    scratch::Vector raw;
    unsigned member,reserved;
    Resource destination,loaded;
    const void* cache[2];
};
static_assert(offsetof(Request,raw)==0x18 && offsetof(Request,member)==0x38 && sizeof(Request)==0x90);
static_assert(offsetof(Request,destination)==0x40 && offsetof(Request,loaded)==0x60);
static_assert(sizeof(Holder)==0x28 && offsetof(Resource,held)==0x10 && offsetof(Control,held)==0x10 && offsetof(Holder,view)==0x10);

struct Receipt {
    unsigned char* request=nullptr;
    const void* vt=nullptr;
    const void* archive=nullptr;
    const void* stream=nullptr;
    unsigned member=0,generation=0;
    const unsigned char* data=nullptr;
    std::size_t bytes=0;

    void Begin(void* object,const void* expected,unsigned epoch) noexcept {
        *this={};
        if(!object || !expected)return;
        Request job{};
        std::memcpy(&job,object,sizeof job);
        if(job.vt!=expected || !job.stream || !job.archive || job.raw.tag || job.raw.data ||
           job.raw.capacity || job.raw.used || job.loaded.held || job.loaded.control)return;
        request=static_cast<unsigned char*>(object);vt=expected;
        stream=job.stream;archive=job.archive;member=job.member;generation=epoch;
    }
    // Called exactly once on the native reader thread. An intervening
    // read, nested request, failed decode or cancellation discards proof.
    void Read(const void* source,const void* dest,unsigned size,unsigned index,unsigned epoch,bool ok) noexcept {
        if(!request)return;
        if(data || !ok || epoch!=generation || source!=archive || index!=member || dest!=request+offsetof(Request,raw) ||
           size<scratch::kSmall || size>scratch::kLargest) {*this={};return;}
        scratch::Vector v{};
        std::memcpy(&v,dest,sizeof v);
        if(v.tag || !v.data || v.capacity!=size || v.used!=size ||
           (reinterpret_cast<std::uintptr_t>(v.data)&31u) || std::memcmp(v.data,"DDS ",4) ||
           scratch::Word(v.data+4)!=124 || scratch::Word(v.data+76)!=32) {*this={};return;}
        data=v.data;bytes=size;
    }
    bool Matches(const void* loaded,const void* src,std::size_t n,unsigned epoch) const noexcept {
        return request && data && epoch==generation && loaded==request+offsetof(Request,loaded) &&
               data==src && n==bytes;
    }
    // 0x1120FD0 creates an independent strong owner for this texture and
    // SRV. 0x1133870 subsequently accesses only the two resource holders.
    // Detach only a fully matched result. Clear the owned fields before
    // the allocator runs so even a reentrant release cannot free twice.
    bool Detach(const void* loaded,const void* renderer,const void* device,const Upload& upload,
                unsigned epoch,scratch::Vector& out) const noexcept {
        if(!Matches(loaded,data,bytes,epoch) || !renderer || !device || device!=upload.device ||
           upload.calls!=1 || !upload.texture || !upload.view || out.data)return false;
        Request job{};
        std::memcpy(&job,request,sizeof job);
        const auto& r=job.loaded;
        if(job.vt!=vt || job.stream!=stream || job.archive!=archive || job.member!=member ||
           job.raw.tag || job.raw.data!=data || job.raw.capacity!=bytes || job.raw.used!=bytes ||
           r.renderer!=renderer || !r.held || !r.control || r.control->held!=r.held || !r.control->uses ||
           r.held->texture!=upload.texture || r.held->view!=upload.view)return false;
        // The game's >=4KiB allocation stores its original base immediately
        // before the aligned pointer. Mirror the native release bound.
        std::uintptr_t base=0;
        std::memcpy(&base,data-sizeof(base),sizeof base);
        const auto p=reinterpret_cast<std::uintptr_t>(data);
        if(!base || base>=p || p-base<8 || p-base>39)return false;
        out=job.raw;
        const scratch::Vector empty{};
        std::memcpy(request+offsetof(Request,raw),&empty,sizeof empty);
        return true;
    }
};
} // namespace crew::hdstream::decoded
