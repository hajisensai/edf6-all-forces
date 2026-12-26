// Original (non-pool) placements in an extending mission. No game memory.
// The game shifts static collision but leaves each FMEX world matrix alone.
// A placement outside the physics window travels below the playable space
// until it is in reach again. Positions are always derived from the original
// world anchor, including when a room skips epochs on late join.
#pragma once
#include "streamworld_origin.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace crew::streamworld::anchor {
struct Fixed {
    std::uint32_t id=0;
    const void* shape=nullptr;
    double world[3]{};
    double local[3]{};
    bool parked=false;
};
inline bool Current(const Fixed& old,std::uint32_t id,const void* shape,const double* at) noexcept {
    if(old.id!=id || old.shape!=shape)return false;
    // The engine may round a translation once while adding a block-sized
    // offset. Replaced or deliberately moved parts lose their old anchor.
    for(int a=0;a<3;++a)if(!(std::fabs(at[a]-old.local[a])<=.008))return false;
    return true;
}
inline bool Park(double* at,const float* lo,const float* hi) noexcept {
    const double west=lo[0]+kShiftRoom,east=hi[0]-kShiftRoom;
    const double south=lo[2]+kShiftRoom,north=hi[2]-kShiftRoom;
    if(!(west<east && south<north) || (at[0]>=west && at[0]<=east && at[2]>=south && at[2]<=north))return false;
    at[0]=std::clamp(at[0],west,east);
    at[2]=std::clamp(at[2],south,north);
    at[1]=(std::max)(lo[1]+kShiftRoom,-16384.);
    return true;
}
// True when shiftWorld alone cannot put this body where it belongs.
inline bool Project(Fixed& next,const Fixed* old,std::uint32_t id,const void* shape,const double* at,
                    const OriginEpoch& from,const float* offset,const float* lo,const float* hi) noexcept {
    const bool reuse=old && Current(*old,id,shape,at);
    next.id=id;next.shape=shape;
    const double before[]={from.x,0.,from.z};
    for(int a=0;a<3;++a) {
        next.world[a]=reuse ? old->world[a] : at[a]+before[a];
        next.local[a]=next.world[a]-(before[a]-offset[a]);
    }
    next.parked=Park(next.local,lo,hi);
    return next.parked || (reuse && old->parked) ||
           (reuse && from.x==offset[0] && from.z==offset[2] &&
            (next.world[0]!=at[0]+from.x || next.world[2]!=at[2]+from.z));
}
struct Draw {
    unsigned char* owner=nullptr;
    float first[3]{};
};
inline bool ProjectDraw(Draw& d,unsigned char* owner,const float* box,const float* world,const float* oldObb,
                        const float* w,double originX,double originZ,const float* lo,const float* hi,
                        float* dest,float* obb) noexcept {
    // Trust type 1/2 chunks only after re-deriving the current Umbra box.
    // The model-space box may have grown since a crater was dug.
    float current[16];
    if(!owner || !ObbOf(box,box+4,world,w,current))return false;
    for(int i=0;i<16;++i)
        if(!(std::fabs(current[i]-oldObb[i])<=.002f+.00002f*std::fabs(oldObb[i])))return false;
    if(d.owner!=owner) {
        d.owner=owner;
        for(int i=0;i<3;++i)d.first[i]=world[12+i];
    }
    double pos[]={d.first[0]-originX,double(d.first[1]),d.first[2]-originZ};
    Park(pos,lo,hi);
    for(int i=0;i<16;++i)dest[i]=world[i];
    for(int i=0;i<3;++i)dest[12+i]=static_cast<float>(pos[i]);
    return ObbOf(box,box+4,dest,w,obb);
}
} // namespace crew::streamworld::anchor
