// Reliable messages EDF6Coop answered WOULD_BLOCK (extension ABI 3: the backlog to that peer over the sender's limit, a
// backpressure, never a fault): kept here in order and sent again at the start of the next frames (Flush), before anything
// newer of the same peer and lane, so a lane's order holds. A peer's link ending drops its own (Drop: they were of the
// ended generation; the channels hear that peer `left` and resend their state once it is `joined` again). Pure: the
// transport is the caller's `post(peer, lane, bytes, size)` returning EDF6COOP_EXTENSION_SEND_* (support_net.cpp
// SendOn, tests/netbus_fixture.h). Game thread only.
#pragma once
#include "coop_extension_api.h"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::net_outbox {
constexpr std::uint32_t kMost=256;   // messages waiting, every peer and lane together

class Outbox {
public:
    // A reliable message to `peer` on `lane`: taken (posted now, or kept behind EDF6Coop's backlog for the next frame).
    // False: refused (its link down, bad arguments) or this outbox full.
    template<class Post>
    bool Send(std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t size,Post&& post) noexcept {
        if(!peer || !bytes || !size || size>EDF6COOP_EXTENSION_MAX_PAYLOAD || lane>=EDF6COOP_EXTENSION_LANES)return false;
        if(Waiting(peer,lane))return Keep(peer,lane,bytes,size);
        const std::uint32_t result=post(peer,lane,bytes,size);
        if(result==EDF6COOP_EXTENSION_SEND_WOULD_BLOCK)return Keep(peer,lane,bytes,size);
        return result==EDF6COOP_EXTENSION_SEND_ACCEPTED;
    }
    // The waiting ones again, oldest first; one still blocked holds back the later ones of its peer and lane. A refused
    // one (its link ended without Drop yet) is dropped: `lost` is told it.
    template<class Post,class Lost>
    void Flush(Post&& post,Lost&& lost) noexcept {
        std::uint32_t kept=0;
        for(std::uint32_t i=0;i<count_;++i) {
            Item& m=items_[i];
            bool blocked=false;
            for(std::uint32_t j=0;j<kept && !blocked;++j)blocked=items_[j].peer==m.peer && items_[j].lane==m.lane;
            const std::uint32_t result=blocked ? EDF6COOP_EXTENSION_SEND_WOULD_BLOCK : post(m.peer,m.lane,m.bytes,m.size);
            if(result==EDF6COOP_EXTENSION_SEND_WOULD_BLOCK){if(kept!=i)items_[kept]=m;++kept;}
            else if(result!=EDF6COOP_EXTENSION_SEND_ACCEPTED)lost(m.peer,result);
        }
        count_=kept;
    }
    // `peer`'s waiting messages dropped (its link ended); 0: every peer's.
    void Drop(std::uint32_t peer) noexcept {
        std::uint32_t kept=0;
        for(std::uint32_t i=0;i<count_;++i)if(peer && items_[i].peer!=peer)items_[kept++]=items_[i];
        count_=kept;
    }
    bool Waiting(std::uint32_t peer,std::uint8_t lane) const noexcept {
        for(std::uint32_t i=0;i<count_;++i)if(items_[i].peer==peer && items_[i].lane==lane)return true;
        return false;
    }
    std::uint32_t Count() const noexcept { return count_; }
    std::uint64_t Refused() const noexcept { return refused_; }   // messages refused because the outbox was full
private:
    struct Item { std::uint32_t peer=0;std::uint8_t lane=0;std::uint16_t size=0;unsigned char bytes[EDF6COOP_EXTENSION_MAX_PAYLOAD]; };
    bool Keep(std::uint32_t peer,std::uint8_t lane,const void* bytes,std::size_t size) noexcept {
        if(count_>=kMost){++refused_;return false;}
        Item& m=items_[count_++];
        m.peer=peer;m.lane=lane;m.size=static_cast<std::uint16_t>(size);std::memcpy(m.bytes,bytes,size);
        return true;
    }
    Item items_[kMost];
    std::uint32_t count_=0;
    std::uint64_t refused_=0;
};
}  // namespace crew::net_outbox
