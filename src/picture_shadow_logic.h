// The recording's second half observes four views, not an owning copy of
// xgs::game::System. Only the ranges used by that half are present here.
// Never run a native constructor/destructor on any of this storage.
#pragma once
#include "picture_shadow.h"
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace crew::picture::detail {
using Byte=unsigned char;
constexpr unsigned systemBytes=0xCF0, slotStart=0x4D0, slotSize=0x188, views=4;
constexpr unsigned cascade=0x150, cascades=2, ghost=0x1768C10, trace=0x1769218;
struct CameraKind { unsigned rva,size; };
constexpr CameraKind cameraKinds[]={{ghost,0xC20},{trace,0x360},{0x1768FA8,0x690},{0x1768E68,0x390}};
constexpr unsigned cameraLimit=0xC20;
constexpr unsigned SizeOf(std::uintptr_t address) noexcept {
    for(const auto& type:cameraKinds)if(type.rva==address)return type.size;
    return 0;
}
struct Range {unsigned at,bytes;};
// The output block at +280 is handed to the post process. The nested
// resource at +2A0 points into one view and must be rebased separately.
constexpr Range systemReads[]={
    {0x280,0x48},{slotStart,views*slotSize},{0xB00,8},{0xB38,0x138},{0xCE0,0xA}
};
// The game thread's native camera projections consume the two views,
// two cascades and camera position. Other methods on the real camera
// still own its UI children and its simulation state.
constexpr Range inputs[]={{0x20,0x18},{0x220,0x40}};
constexpr Range outputs[]={{0x40,16},{0x190,0x70}};
// The render wrappers carry an external camera at +40 and an owner
// callback at +50. Only their matrices, planes and dirty byte are values.
// Verification in 11D46B0, 11D46D0 and 11B6AD9.
constexpr Range wrapperValues[]={{0,0x40},{0x58,0x1D}};
constexpr unsigned wrappers[]={0x70,0xF0};
constexpr unsigned targets[]={0x68,0x88,0xA8,0xD0,0xF0,0x110,0x130};
static_assert(slotStart+views*slotSize==0xAF0 && slotStart+0x150==slotSize*4);
static_assert(cascade*cascades==0x2A0);

template<class T> T Get(const Byte* base,std::size_t offset) noexcept {
    T value{};
    std::memcpy(&value,base+offset,sizeof(value));
    return value;
}
template<class T> void Set(Byte* base,std::size_t offset,T value) noexcept {
    std::memcpy(base+offset,&value,sizeof(value));
}
template<std::size_t N> void Copy(Byte* to,const Byte* from,const Range (&ranges)[N]) noexcept {
    for(const auto& part:ranges)std::memcpy(to+part.at,from+part.at,part.bytes);
}
inline void RebaseSelf(Byte* to,const Byte* from,unsigned offset,unsigned size) noexcept {
    const auto address=Get<std::uintptr_t>(from,offset);
    const auto index=address-reinterpret_cast<std::uintptr_t>(from);
    // State-dependent ghost agents can point out of the object. They
    // are never executed by the projection. Do not retain a stale alias.
    Set(to,offset,index<size ? to+index : nullptr);
}
inline bool SameExternal(const Byte* a,const Byte* b) noexcept {
    return Get<void*>(a,0x40)==Get<void*>(b,0x40);
}

struct alignas(16) Camera {
    alignas(16) Byte object[cameraLimit]{};
    alignas(16) Byte layers[cascade*cascades]{};
    // A value cache, not a second owner. Never restore a pointer from it.
    alignas(16) Byte values[0x100]{};
    Byte* original=nullptr;
    void* control=nullptr;
    Byte* sourceLayers=nullptr;
    std::uintptr_t kind=0;
    bool live=false,carry=false,projected=false,inset=false;

    void Forget() noexcept {
        original=sourceLayers=nullptr;control=nullptr;
        live=carry=projected=inset=false;kind=0;
    }
    void Inputs() noexcept {
        Copy(object,original,inputs);
        if(kind==ghost)std::memcpy(object+0xB00,original+0xB00,0x40);
        projected=true;
    }
    bool Agrees() const noexcept {
        if(!live || !projected || inset)return true;
        for(auto part:inputs)
            if(std::memcmp(object+part.at,original+part.at,part.bytes))return false;
        return true;
    }
    Shadow Take(Byte* source,void* owner,std::uintptr_t image,bool lens) noexcept {
        const auto type=Get<std::uintptr_t>(source,0)-image;
        const unsigned bytes=SizeOf(type);
        if(!bytes || (lens && type!=trace))return Shadow::kUnknownCamera;
        // The base weak-self and the primary visibility callback either
        // refer to this camera or are empty. A foreign callback cannot
        // assume the shadow has the complete owning object's layout.
        for(auto at:{0x10u,0xC0u}) {
            auto* const ptr=Get<Byte*>(source,at);
            if(ptr && ptr!=source)return Shadow::kUnavailable;
        }
        if(Get<Byte*>(source,0x140))return Shadow::kUnavailable;
        // The native back half unconditionally visits two 0x150 entries
        // even when the projection's own cascade loop is disabled.
        auto* data=Get<Byte*>(source,0x178);
        if(!data || Get<std::uint64_t>(source,0x188)!=cascades ||
           Get<std::uint64_t>(source,0x180)<cascades)return Shadow::kUnavailable;
        const bool same=carry && source==original && control==owner && type==kind && data==sourceLayers;
        // The first 0x260 hold the SceneCamera base. No list ownership or
        // UI traversal is carried over: 11977F0 uses the original System.
        std::memcpy(object,source,0x200);
        std::memset(object+0x200,0,0x20);
        std::memcpy(object+0x220,source+0x220,0x40);
        if(type==ghost) {
            std::memcpy(object+0xB00,source+0xB00,0x40);
            for(unsigned offset:{0xB58u,0xBF8u,0xC00u})RebaseSelf(object,source,offset,bytes);
        }
        RebaseSelf(object,source,0x10,bytes);
        RebaseSelf(object,source,0xC0,bytes);
        std::memcpy(layers,data,sizeof(layers));
        Set(object,0x178,layers);
        Set<std::uint64_t>(object,0x180,cascades);
        if(same)for(auto at:wrappers) {
            const auto* retained=values+(at-0x70);
            if(SameExternal(retained,source+at))Copy(object+at,retained,wrapperValues);
        }
        original=source;control=owner;kind=type;sourceLayers=data;
        live=true;carry=projected=false;inset=lens;
        return Shadow::kOk;
    }
    bool Intact() const noexcept {
        if(!live)return true;
        if(Get<Byte*>(object,0x178)!=layers || Get<Byte*>(original,0x178)!=sourceLayers ||
           Get<std::uint64_t>(original,0x188)!=cascades ||
           Get<void*>(object,0)!=Get<void*>(original,0))return false;
        for(auto at:wrappers)if(!SameExternal(original+at,object+at))return false;
        for(unsigned i=0;i<cascades;++i)
            if(!SameExternal(sourceLayers+i*cascade,layers+i*cascade))return false;
        return true;
    }
    // Recreate only the writes the stock recording made. This preserves
    // the UI's reads of the original viewport at 11D440C and leaves the
    // weak-self, heap headers, callback addresses and model inputs alone.
    void Publish() noexcept {
        if(!live || !projected)return;
        Copy(original,object,outputs);
        for(auto at:wrappers) {
            auto* retained=values+(at-0x70);
            std::memcpy(retained,object+at,0x80);
            Copy(original+at,object+at,wrapperValues);
        }
        for(unsigned i=0;i<cascades;++i) {
            auto* dst=sourceLayers+i*cascade;
            const auto* src=layers+i*cascade;
            Copy(dst,src,wrapperValues);
            std::memcpy(dst+0x80,src+0x80,cascade-0x80);
        }
        carry=true;
    }
};

struct alignas(16) Frame {
    alignas(16) Byte system[systemBytes]{};
    alignas(16) Byte sentinel[0x50]{};
    Camera cameras[views]{};
    Byte* owner=nullptr;
    std::uintptr_t unknown=0;
    bool mapped=false;
    Frame() noexcept=default;
    Frame(const Frame&)=delete;
    Frame& operator=(const Frame&)=delete;
    static Byte* Slot(Byte* base,unsigned i) noexcept {return base+slotStart+i*slotSize;}
    void Drop() noexcept {
        // May be called while render commands are still in flight. Do not
        // touch the bytes they point at or dereference a former owner.
        mapped=false;owner=nullptr;
        for(auto& c:cameras)c.Forget();
    }
    Camera* Find(const void* p) noexcept {
        if(mapped && p)for(auto& c:cameras)if(c.live && c.object==p)return &c;
        return nullptr;
    }
    const void* Identity(const void* p) noexcept {
        auto* c=Find(p);
        return c?c->original:p;
    }
    Byte* Picture(const void* p) noexcept {
        if(mapped && p)for(auto& c:cameras)if(c.live && c.original==p)return c.object;
        return nullptr;
    }
    template<class Holds>
    Shadow Bind(unsigned index,Byte* source,void* control,std::uintptr_t image,Holds& holds,bool lens=false) noexcept {
        if(index>=views || !source || !control || cameras[index].live)return Shadow::kUnavailable;
        // Multiple projections of one camera must observe each other's
        // writes. Do not treat aliased native slots as independent views.
        for(const auto& item:cameras)if(item.live && item.original==source)return Shadow::kUnavailable;
        if(!holds.Take(control))return Shadow::kUnavailable;
        auto& c=cameras[index];
        const auto status=c.Take(source,control,image,lens);
        if(status!=Shadow::kOk) {
            if(status==Shadow::kUnknownCamera)unknown=Get<std::uintptr_t>(source,0)-image;
            return status;
        }
        auto* slot=Slot(system,index);
        // Alias the existing ownership, as a shared_ptr<T> alias does.
        // RecordDraw promotes this weak slot for the duration of a view.
        // The explicit strong pin prevents premature disposal. No dummy
        // counter can outlive the native object's actual resource set.
        if(!lens)Set(slot,8,c.object);
        for(auto offset:targets) {
            auto* const held=Get<void*>(slot,offset+0x18);
            if(held && !holds.Take(held))return Shadow::kUnavailable;
        }
        auto* const view=Get<void*>(slot,0x180);
        if(view && !holds.Take(view))return Shadow::kUnavailable;
        return Shadow::kOk;
    }
    template<class Holds>
    Shadow Read(Byte* source,std::uintptr_t image,Holds& holds) noexcept {
        if(!source || !image)return Shadow::kBroken;
        if(owner!=source)Drop();
        mapped=false;unknown=0;
        for(auto& c:cameras)c.live=false;
        // 1197D85 clears the environment's tree and 1197D8D resets its
        // vector. A nonempty original must still get those destructive
        // calls. Only shadow empty inputs and give them private headers.
        if(Get<std::uint64_t>(source,0xB20) || Get<std::uint64_t>(source,0xB30))
            return Shadow::kUnavailable;
        owner=source;
        Copy(system,source,systemReads);
        std::memset(system+0xB08,0,0x30);
        for(unsigned off:{0u,8u,16u})Set(sentinel,off,sentinel);
        Set<std::uint16_t>(sentinel,0x18,0x101);
        Set(system,0xB28,sentinel);
        auto* const resource=Get<Byte*>(source,0x2A0);
        if(resource) {
            unsigned i=0;
            while(i<views && resource!=Slot(source,i)+0x150)++i;
            if(i==views)return Shadow::kUnavailable;
            Set(system,0x2A0,Slot(system,i)+0x150);
        }
        for(unsigned i=0;i<views;++i) {
            auto* const slot=Slot(source,i);
            auto* const camera=Get<Byte*>(slot,8);
            auto* const control=Get<void*>(slot,0x10);
            if(!camera && !control){cameras[i].Forget();continue;}
            const auto status=Bind(i,camera,control,image,holds);
            if(status!=Shadow::kOk)return status;
        }
        mapped=true;return Shadow::kOk;
    }
    bool Keep() noexcept {
        if(!mapped || Get<Byte*>(system,0xB28)!=sentinel || Get<std::uint64_t>(system,0xB20) ||
           Get<std::uint64_t>(system,0xB30) || Get<Byte*>(sentinel,8)!=sentinel)return false;
        for(const auto& camera:cameras)if(!camera.Intact())return false;
        for(auto& camera:cameras)camera.Publish();
        return true;
    }
};
} // namespace crew::picture::detail
