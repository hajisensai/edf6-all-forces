#pragma once
#include <cstdint>
#include <cstring>

namespace crew::perfprobe::castcontact {
// A compound touching a tiled surface can append several hundred
// commands before the first exact-time event. This is consulted only
// after native iteration exhaustion, never on ordinary sweeps.
constexpr unsigned kMaxCommands=1024;
// IDs copied out of the native full-cast collision event. A missing
// event is unknown, never evidence of an external or self collision.
struct Contacts {
    unsigned peer=0,other=0,peerKey=0,selfKey=0,matched=0,scanned=0;
    bool partial=false;
    float hit[3]{},normal[3]{};
};

template<class T> T Read(const unsigned char* p,unsigned offset) noexcept {
    T out;
    std::memcpy(&out,p+offset,sizeof out);
    return out;
}

// 0xE81ED3..0xE81F17 snapshots this motion's opening cursor at
// simulation+0x730. Before 0x12FE480 seals it, +0xC still contains
// -previousCount, +0xA the previous block element count. Follow only
// newly appended commands. The event at 0xEC71D5..0xEC7303 requires
// exact contact-time equality and puts this body's ID second.
inline Contacts Inspect(const unsigned char* range,unsigned total,unsigned body) noexcept {
    Contacts out;
    if(!range || !body)return out;
    constexpr unsigned payload=0xEE0;
    const auto prior=0u-Read<unsigned>(range,12);
    if(prior>total){out.partial=true;return out;}
    auto left=total-prior;
    if(!left)return out;
    const auto* block=Read<const unsigned char*>(range,0);
    unsigned start=Read<std::uint16_t>(range,8),skip=Read<std::uint16_t>(range,10);
    for(unsigned blocks=0;block && blocks<kMaxCommands && left && out.scanned<kMaxCommands;++blocks) {
        const auto count=Read<std::uint16_t>(block,0),used=Read<std::uint16_t>(block,2);
        if(skip>count || start>used || used>payload || (start&15u) || (used&15u))break;
        for(unsigned i=skip;i<count && left && out.scanned<kMaxCommands;++i) {
            if(start+16>used){out.partial=true;return out;}
            const auto* cmd=block+0x20+start;
            const auto size=Read<std::uint16_t>(cmd,0);
            if(!size || (size&15u) || start+size>used){out.partial=true;return out;}
            if(size==0x80 && Read<std::uint32_t>(cmd,2)==0x50400 && Read<unsigned>(cmd,12)==body) {
                const unsigned id=Read<unsigned>(cmd,8);
                if(id && (id&0xFFFFFFu)!=0xFFFFFFu) {
                    if(!out.matched) {
                        out.peer=id;
                        // The body IDs and leaf keys have opposite orders.
                        // 0xEC73BB checks EBX (+0x74) against the current
                        // body's cached leaf, not the other endpoint.
                        out.selfKey=Read<unsigned>(cmd,0x74);
                        out.peerKey=Read<unsigned>(cmd,0x78);
                        std::memcpy(out.hit,cmd+0x10,sizeof out.hit);
                        std::memcpy(out.normal,cmd+0x20,sizeof out.normal);
                    } else if(!out.other && out.peer!=id)out.other=id;
                    ++out.matched;
                }
            }
            ++out.scanned;
            --left;
            start+=size;
        }
        if(!left || start!=used)break;
        const auto* next=Read<const unsigned char*>(block,8);
        if(next==block)break;
        block=next;
        start=skip=0;
    }
    out.partial=left!=0;
    return out;
}

inline int PeerPart(const unsigned* ids,unsigned n,unsigned peer) noexcept {
    if(!peer || (peer&0xFFFFFFu)==0xFFFFFFu)return -2;
    for(unsigned i=0;i<n;++i)if(peer==ids[i])return static_cast<int>(i);
    return -1;
}
} // namespace crew::perfprobe::castcontact
