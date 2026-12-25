// The map model renderer's shared arrays, grown while a frame is drawn from them (render_arrays.cpp, docs/re/streamworld-objects-re.md).
// The renderer (0x16DD90's object, one a map renderer) keeps three arrays every render object of the map names by index: the groups
// (one a model part, +0xB0, 0x30 bytes each), the colour scales (+0x68) and the rotations (+0x88), 0x10 bytes each. Building a render
// object appends to them under the renderer's lock; a full one is copied to a new block of twice the room and freed. The render thread
// takes no lock: each view it links the groups it draws into a list THROUGH the array (0x171C70) and walks that list (0x170CE0). In a
// stock map everything is built before the first draw. The streamed props build while it draws, so the walk ran into the freed block.
// Here the room is made first, by hand: the new block published whole, the old one kept until no draw can be in it.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace crew::renderarrays {
// The game's vector (0x20 bytes): its data, room and count.
struct Array { void* allocator; unsigned char* data; std::uint64_t room,count; };
static_assert(sizeof(Array)==0x20);
constexpr std::size_t kGroup=0x30,kVec=0x10;
// A group: its vtable, the view it was last cleared for +0x08, the instances linked +0x0C, the first +0x10, the next group +0x18, the
// model part +0x20, +0x28 cleared with the list (0x171DD0). Everything but the vtable and the part is one view's.
constexpr std::size_t kGroupView=0x08,kGroupInstances=0x0C,kGroupFirst=0x10,kGroupNext=0x18,kGroupPart=0x20,kGroupExtra=0x28;
constexpr bool Full(const Array& a) noexcept { return a.count>=a.room; }
constexpr std::uint64_t NextRoom(std::uint64_t room) noexcept { return room*2+2; }   // the game's own step (0x16FE00)
// `count` elements of `stride` bytes copied. A group goes over as no view's (a view counts from 1): the draw linking right now has the
// old one in its list with what it linked so far, and links the new one beside it for the rest. Each instance is drawn once.
inline void CopyOver(unsigned char* to,const unsigned char* from,std::uint64_t count,std::size_t stride) noexcept {
    std::memcpy(to,from,static_cast<std::size_t>(count)*stride);
    if(stride!=kGroup)return;
    for(std::uint64_t i=0;i<count;++i) {
        unsigned char* const g=to+i*kGroup;
        std::memset(g+kGroupView,0,kGroupPart-kGroupView);
        std::memset(g+kGroupExtra,0,kGroup-kGroupExtra);
    }
}
// Room for one more made in `a` ahead of the game's append: make(bytes) the new block (aligned and freed as the game's), keep(old block, its
// room) takes the old one. False: there was room, nothing done.
template<class Make,class Keep> bool MakeRoom(Array& a,std::size_t stride,Make&& make,Keep&& keep) {
    if(!Full(a))return false;
    const std::uint64_t room=NextRoom(a.room),was=a.room;
    unsigned char* const next=make(static_cast<std::size_t>(room)*stride);
    unsigned char* const old=a.data;
    if(old)CopyOver(next,old,a.count,stride);
    // The draw reads only the data pointer, once for each use, after what it points to is written.
    reinterpret_cast<unsigned char* volatile&>(a.data)=next;
    a.room=room;
    if(old)keep(old,was);
    return true;
}
// The blocks taken out, each freed once `due(at, now)`: the frame end's fence has passed often enough since (streamworld_props_logic.h).
struct Old { unsigned char* data; std::uint64_t room,at; std::size_t stride; };
class OldBlocks {
public:
    std::size_t Size() const noexcept { return v_.size(); }
    bool Push(const Old& o) noexcept { try { v_.push_back(o);return true; } catch(...) { return false; } }   // false: no memory, never freed
    template<class Due,class Free> std::size_t Release(std::uint64_t now,Due&& due,Free&& free) noexcept {
        std::size_t kept=0,out=0;
        for(std::size_t i=0;i<v_.size();++i) {
            if(due(v_[i].at,now)){free(v_[i]);++out;}
            else v_[kept++]=v_[i];
        }
        v_.resize(kept);
        return out;
    }
private:
    std::vector<Old> v_;
};
}  // namespace crew::renderarrays
