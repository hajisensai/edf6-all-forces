#pragma once
#include "objref.h"
#include <cstdint>

namespace crew::animahead {
constexpr unsigned kMax=256;
struct Row {
    ObjRef object;
    unsigned char* ctrl;
    int layer;
    std::uint32_t ran,evaluated;
    std::int32_t events;
    bool vehicle;
};

class Table {
    static constexpr unsigned mask=2*kMax-1;
    Row rows[kMax]{};
    unsigned short index[2*kMax]{},order[kMax]{};
    unsigned size=0;
    std::uint32_t step=0;

    static unsigned Hash(const unsigned char* ctrl) noexcept {
        const auto key=reinterpret_cast<std::uintptr_t>(ctrl)>>4;
        return static_cast<unsigned>((key*0x9E3779B97F4A7C15ull)>>55);
    }
    void Insert(unsigned n) noexcept {
        unsigned at=Hash(rows[n].ctrl);
        while(index[at])at=(at+1)&mask;
        index[at]=static_cast<unsigned short>(n+1);
    }
    void Erase(unsigned n) noexcept {
        unsigned at=Hash(rows[n].ctrl);
        while(index[at]!=n+1)at=(at+1)&mask;
        index[at]=0;
        // Reinsert the tail so even a cluster spanning slot zero stays searchable.
        for(at=(at+1)&mask;index[at];at=(at+1)&mask) {
            const unsigned other=index[at]-1;
            index[at]=0;
            Insert(other);
        }
    }
public:
    void Begin() noexcept {
        if(++step==0) {
            // Step one must not accept a mark from the previous cycle.
            Clear();
            ++step;
        }
    }
    Row* Find(const ObjRef& object,unsigned char* ctrl) noexcept {
        for(unsigned at=Hash(ctrl);index[at];at=(at+1)&mask) {
            Row& r=rows[index[at]-1];
            if(r.ctrl==ctrl && r.object.obj==object.obj && r.object.ctrl==object.ctrl)return &r;
        }
        return nullptr;
    }
    Row* Note(const ObjRef& object,unsigned char* ctrl,int layer,bool vehicle) noexcept {
        Row* row=Find(object,ctrl);
        if(!row) {
            unsigned n=size;
            if(size==kMax) {
                std::uint32_t age=2;
                for(unsigned i=0;i<size;++i)if(step-rows[i].ran>age) {
                    age=step-rows[i].ran;
                    n=i;
                }
                if(n==kMax)return nullptr;
                Erase(n);
            } else ++size;
            row=&rows[n];
            *row={object,ctrl,layer,step,0,0,vehicle};
            Insert(n);
        } else {
            row->layer=layer;
            row->ran=step;
            row->vehicle=vehicle;
        }
        return row;
    }
    bool Evaluated(const Row& row) const noexcept {
        return step && row.evaluated==step && row.ran!=step;
    }
    bool Consume(const Row& row,unsigned char* ctrl,int layer) const noexcept {
        return Evaluated(row) && row.ctrl==ctrl && row.layer==layer;
    }
    template<class Allow> unsigned Pick(Allow allow) noexcept {
        bool chosen[kMax]{};
        unsigned total=0;
        for(unsigned i=0;i<size;++i) {
            const Row& row=rows[i];
            if(row.ran!=step-1 || !allow(row))continue;
            unsigned at=Hash(row.ctrl);
            while(index[at]) {
                const unsigned n=index[at]-1;
                if(chosen[n] && rows[n].ctrl==row.ctrl)break;
                at=(at+1)&mask;
            }
            if(index[at])continue;
            chosen[i]=true;
            order[total++]=static_cast<unsigned short>(i);
        }
        return total>=4 ? total : 0;
    }
    Row& Picked(unsigned i) noexcept {return rows[order[i]];}
    void Done(Row& row,std::int32_t events) noexcept {
        row.events=events;
        row.evaluated=step;
    }
    void Clear() noexcept {
        size=step=0;
        for(auto& entry:index)entry=0;
    }
};
}
