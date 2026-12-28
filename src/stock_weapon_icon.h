// The on-foot weapon layout finds a symbol by name and then also
// consults a separate weak image binding. The symbol may exist before
// the image has been attached. Both have to live for the icon pass.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::weaponicon {
struct Ref { void* object=nullptr;void* control=nullptr; };
static_assert(sizeof(Ref)==16);
constexpr std::size_t kLayout=0x831A40,kSlot=0x17FD150+2*8,kSymbol=0x839FD0,kCall=0x832894;
constexpr std::size_t kLock=0x837AC0,kRelease=0x52AF0,kImage=0xA18;
struct Piece { unsigned at,size,fnv; };
constexpr Piece kVersion[]={
    {0x831A40,0x30,0xB7CB08CD},{0x832846,0xCA,0x22BCAE8A},
    {0x832966,0x145,0x7E988AC8},{0x839FD0,0x44,0x9F81545E},
    {0x837AC0,0x46,0x5CF203C5},{0x52AF0,0x30,0xE5220ECA},
    {0x17E2910,0x16,0xE4F7EB9C}
};
inline bool Same(const unsigned char* base,const Piece& block) noexcept {
    if(!base)return false;
    unsigned hash=2166136261u;
    for(unsigned i=0;i<block.size;++i)hash=(hash^base[block.at+i])*16777619u;
    return hash==block.fnv;
}

using Release=void(__fastcall*)(void*);
using Lock=Ref*(__fastcall*)(const void*,Ref*);
using Lookup=Ref*(__fastcall*)(void*,Ref*,const void*);

// One invocation owns at most one extra native strong reference. Nested
// layouts have their own lease and cannot reuse a different player's icon.
class Frame {
public:
    Frame(Frame*& top,void* gauge,Release release) noexcept
        : top_(top),previous_(top),gauge_(gauge),release_(release) { top=this; }
    Frame(const Frame&)=delete;
    Frame& operator=(const Frame&)=delete;
    ~Frame() noexcept {
        top_=previous_;
        if(held_.control)release_(held_.control);
    }
    bool Hold(void* gauge,const void* weak,Lock acquire) noexcept {
        if(gauge_!=gauge || !weak || !acquire || !release_)return false;
        if(!held_.control)acquire(weak,&held_);
        if(!held_.object || !held_.control)return false;
        Ref current;
        std::memcpy(&current,weak,sizeof current);
        return held_.object==current.object && held_.control==current.control;
    }
private:
    Frame*& top_;
    Frame* previous_;
    void* gauge_;
    Release release_;
    Ref held_{};
};
inline Ref* Find(Frame* top,void* gauge,Ref* out,const void* key,const void* binding,Lock lock,
                 Lookup lookup,bool& deferred) {
    deferred=!top || !top->Hold(gauge,binding,lock);
    if(!deferred)return lookup(gauge,out,key);
    // Exactly the stock missing-symbol result. Its caller still performs
    // the surrounding layout, string cleanup and normal HUD publication.
    *out=Ref{};
    return out;
}
} // namespace crew::weaponicon
