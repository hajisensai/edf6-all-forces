#pragma once
#include <cstdint>
#include <cstring>

// Read-only samples of the largest native command range in an extreme
// PostCollide dispatch. Counts here are commands, not unique contacts.
namespace crew::perfprobe::postsample {
constexpr unsigned kThreshold=16384,kSamples=4,kBlockLimit=4096,kPayload=0xEE0;
struct Command {
    unsigned ordinal=0,bytes=0,flags=0,channel=0,type=0,ids[2]{};
    bool Pair() const noexcept {return channel==4 && type<12;}
};
struct Sample {unsigned count=0,blocks=0;Command selected[kSamples]{};};
template<class T> T Read(const unsigned char* src,unsigned offset) noexcept {
    T out;
    std::memcpy(&out,src+offset,sizeof out);
    return out;
}
// 0xE77724..46 enters the first block at its byte offset. Later blocks
// (0xA0A6C7..F3) begin at +0x20 and may belong to multiple ranges.
// Skip entire intervening blocks by element count. Never touch any
// payload beyond this range, follow another range or change a cursor.
inline Sample Inspect(const unsigned char* range) noexcept {
    Sample result{};
    if(!range)return result;
    const auto total=Read<unsigned>(range,0xC);
    if(!total || total>kBlockLimit*(kPayload/16))return result;
    auto* block=Read<const unsigned char*>(range,0);
    unsigned off=Read<std::uint16_t>(range,8);
    unsigned available=Read<std::uint16_t>(range,10),base=0;
    const auto want=total<kSamples ? total : kSamples;
    for(;block && result.blocks<kBlockLimit && result.count<want;++result.blocks) {
        if(!available || available>total-base || off>=kPayload || (off&15u) || available>(kPayload-off)/16)break;
        unsigned current=base;
        while(result.count<want) {
            const auto target=want==1 ? 0 : result.count*(total-1)/(want-1);
            if(target>=base+available)break;
            while(current<=target) {
                if(off>kPayload-16)return result;
                const auto* data=block+0x20+off;
                const auto bytes=Read<std::uint16_t>(data,0);
                if(!bytes || (bytes&15u) || bytes>kPayload-off)return result;
                if(current==target) {
                    auto& record=result.selected[result.count++];
                    record.ordinal=current;record.bytes=bytes;record.flags=data[2];record.channel=data[3];
                    record.type=Read<std::uint16_t>(data,4);
                    // 0xDA29BB registers channel 4 as events. Only
                    // types 0..11 have the two body IDs (0xE75DC4).
                    if(record.Pair()) {
                        record.ids[0]=Read<unsigned>(data,8);
                        record.ids[1]=Read<unsigned>(data,12);
                    }
                }
                ++current;
                off+=bytes;
            }
        }
        base+=available;
        if(base==total){++result.blocks;break;}
        if(result.blocks+1>=kBlockLimit)break;
        const auto* next=Read<const unsigned char*>(block,8);
        if(!next || next==block)break;
        block=next;
        off=0;
        const unsigned entries=Read<std::uint16_t>(block,0);
        available=entries<total-base ? entries : total-base;
    }
    return result;
}
} // namespace crew::perfprobe::postsample
