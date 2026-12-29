#pragma once
#include <cstddef>
#include "gpufx_instance12_forward.h"

namespace crew::instance12 {
// Every audited loop advances at [node+0x18], then returns directly to
// this same call while node is non-null. Distinct loops never share a run.
struct Loop {
    unsigned start,bytes,stamp,call,pass;
};
inline constexpr Loop kLoops[]={
    {0x170D81,0x2F,0xF831F4DEu,0x170DA2,0},{0x170DD0,0x2F,0x5B750CFAu,0x170DF1,0},
    {0x171063,0x32,0xA5286906u,0x171087,1},{0x1710D0,0x32,0xE8692CBCu,0x1710F4,1},
    {0x1714C0,0x32,0x52D6778Du,0x1714E4,3},{0x171510,0x32,0xC08FBDBDu,0x171534,3},
    {0x170F10,0x32,0x2CD2A753u,forward::call,forward::stage}};
constexpr bool KnownUnit(unsigned table,unsigned method) noexcept {
    return (table==0x176B9F0 && method==0x1701D0) || (table==0x178FCC0 && method==0x170250);
}
struct Chain {
    const void* renderer=nullptr;
    const void* context=nullptr;
    const void* next=nullptr;
    unsigned call=0,pass=0;
    bool inside=false;
    bool Follows(const Loop& loop,const void* owner,const void* dc,const void* node) const noexcept {
        return !inside && node && owner && dc && next==node && call==loop.call && pass==loop.pass &&
               renderer==owner && context==dc;
    }
    bool Start(const Loop& loop,const void* owner,const void* dc,const void* node,const void* after) noexcept {
        if(!owner || !dc || !node || node==after || inside || (call && !Follows(loop,owner,dc,node)))return false;
        call=loop.call;pass=loop.pass;renderer=owner;context=dc;next=after;inside=true;
        return true;
    }
    bool Continue(const void* after,bool normal) noexcept {
        const bool keep=inside && normal && next && after==next;
        inside=false;return keep;
    }
    bool Allows(const void* dc,int which,unsigned flags) const noexcept {
        return inside && context==dc && forward::Accept(pass,unsigned(which),pass,flags);
    }
};
} // namespace crew::instance12
