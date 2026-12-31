#pragma once
#include "target_grid.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace crew::teamwake {
using target_grid::Rd;
constexpr unsigned kWake=0x10000002;
enum class Class : unsigned char { unknown, inert, always };
using Classify=Class(*)(const void*) noexcept;
using ClassesMoved=bool(*)() noexcept;

struct Stats {
    std::uint64_t broadcasts=0,members=0,visited=0,rebuilds=0,checked=0,mismatched=0;
};

// The manager lock is recursive. No iterator, node or pointer into the vector survives a callback.
class Rosters {
public:
    Rosters(Classify classify,ClassesMoved moved) noexcept : classify_(classify),moved_(moved) {}
    Stats stats;
    void (*mismatch)(int,void*) noexcept=nullptr;

    void Reset() noexcept {
        ++reset_;
        manager_=nullptr;
        rows_=nullptr;
        for(auto& r:teams_) {
            r.built=false;
            r.list.clear();
            ++r.version;
        }
    }
    void ResleptAll() noexcept { ++generation_; }

    void Inserted(void* row,void* object) {
        Row* r=Changed(row,object,true);
        if(!r)return;
        auto& list=r->list;
        list.reserve(r->size+1);
        const auto it=std::lower_bound(list.begin(),list.end(),object);
        if(it==list.end() || *it!=object)list.insert(it,object);
        r->Sync();
    }
    void Erased(void* row,void* object) noexcept {
        Row* r=Changed(row,object,false);
        if(!r)return;
        auto& list=r->list;
        const auto it=std::lower_bound(list.begin(),list.end(),object);
        if(it!=list.end() && *it==object)list.erase(it);
        r->Sync();
        if(!r->size)list.clear();
    }

    void Broadcast(void* mgr,int team,unsigned message,void* payload) {
        using namespace target_grid;
        if(team<0 || static_cast<std::uint64_t>(team)>=Rd<std::uint64_t>(mgr,kMgrTeamCount))return;
        const auto* rows=Rd<const unsigned char*>(mgr,kMgrRows);
        if(mgr!=manager_ || rows!=rows_) {
            Reset();
            manager_=mgr;
            rows_=rows;
        }
        if(moved_())ResleptAll();
        const auto index=static_cast<std::size_t>(team);
        const void* row=rows+index*kRowBytes;
        ++stats.broadcasts;
        stats.members+=Rd<std::uint64_t>(row,kRowSize);
        if(message!=kWake || index>=teams_.size()) {
            Walk(Rd<const void*>(row,kRowHead),[&](void* o){ Visit(o,message,payload); });
            return;
        }

        Row& r=teams_[index];
        r.row=row;
        auto& list=r.list;
        if(!r.Current(generation_))Build(r);
        else {
            list.erase(std::remove_if(list.begin(),list.end(),[this](void* o){return !Needed(o);}),list.end());
            ++r.version;
        }
        if(mismatch && (++samples_&255)==0) {
            ++stats.checked;
            Walk(r.head,[&](void* o){
                if(Needed(o) && !std::binary_search(list.begin(),list.end(),o)) {
                    ++stats.mismatched;
                    mismatch(team,o);
                }
            });
        }

        const auto reset=reset_;
        for(std::size_t i=0;i<list.size();) {
            void* const o=list[i];
            const auto version=r.version;
            Visit(o,message,payload);
            if(reset!=reset_)return;
            if(!r.Current(generation_))Build(r);
            if(version==r.version)++i;
            else i=static_cast<std::size_t>(std::upper_bound(list.begin(),list.end(),o)-list.begin());
        }
    }

private:
    struct Row {
        const void* row=nullptr;
        const void* head=nullptr;
        std::vector<void*> list;
        std::uint64_t size=0,generation=0;
        const void* first=nullptr;
        const void* last=nullptr;
        std::uint32_t version=0;
        bool built=false;

        void Sync() noexcept {
            head=Rd<const void*>(row,target_grid::kRowHead);
            size=Rd<std::uint64_t>(row,target_grid::kRowSize);
            first=Rd<const void*>(head,target_grid::kNodeLeft);
            last=Rd<const void*>(head,target_grid::kNodeRight);
        }
        bool Current(std::uint64_t expected) const noexcept {
            // The whole tree can be replaced without either set hook. Test the live head before dereferencing it.
            return built && generation==expected && head==Rd<const void*>(row,target_grid::kRowHead) &&
                size==Rd<std::uint64_t>(row,target_grid::kRowSize) &&
                first==Rd<const void*>(head,target_grid::kNodeLeft) && last==Rd<const void*>(head,target_grid::kNodeRight);
        }
    };
    std::array<Row,64> teams_{};
    const void* manager_=nullptr;
    const unsigned char* rows_=nullptr;
    std::uint64_t generation_=0,reset_=0,samples_=0;
    Classify classify_;
    ClassesMoved moved_;

    Row* Changed(void* row,void* object,bool insert) noexcept {
        const auto offset=reinterpret_cast<std::uintptr_t>(row)-reinterpret_cast<std::uintptr_t>(rows_);
        const auto i=offset/target_grid::kRowBytes;
        if(!rows_ || i>=teams_.size() || offset%target_grid::kRowBytes)return nullptr;
        Row& r=teams_[i];
        ++r.version;
        if(!r.built)return nullptr;
        const auto size=Rd<std::uint64_t>(row,target_grid::kRowSize);
        // An unchanged count proves nothing: a new manager at recycled addresses can put another object
        // in the very node this roster was built from. Node addresses alone must not vouch for its members.
        if(r.head!=Rd<const void*>(row,target_grid::kRowHead) || (insert ? size!=r.size+1 : size+1!=r.size)) {
            r.built=false;
            return nullptr;
        }
        // A whole-tree copy of equal size may precede this notification. Do not bless unrelated
        // endpoint changes when Sync records the new size. Only read nodes from the live tree.
        if(r.size && size) {
            const auto* first=Rd<const void*>(r.head,target_grid::kNodeLeft);
            const auto* last=Rd<const void*>(r.head,target_grid::kNodeRight);
            if((first!=r.first && last!=r.last) ||
               (insert && first!=r.first && Rd<void*>(first,target_grid::kNodeValue)!=object) ||
               (insert && last!=r.last && Rd<void*>(last,target_grid::kNodeValue)!=object)) {
                r.built=false;
                return nullptr;
            }
        }
        return &r;
    }
    bool Needed(void* o) const noexcept {
        return !Rd<unsigned char>(o,target_grid::kObjSearchable) || classify_(Rd<const void*>(o,0))!=Class::inert;
    }
    template<class F> static void Walk(const void* head,F step) {
        using namespace target_grid;
        for(auto n=Rd<const void*>(head,kNodeLeft);n!=head;n=NextNode(n))step(Rd<void*>(n,kNodeValue));
    }
    void Build(Row& r) {
        r.built=false;
        r.Sync();
        r.list.clear();
        r.list.reserve(r.size);
        Walk(r.head,[&](void* o){if(Needed(o))r.list.push_back(o);});
        r.generation=generation_;
        r.built=true;
        ++r.version;
        ++stats.rebuilds;
    }
    void Visit(void* o,unsigned message,void* payload) {
        using Before=void(__fastcall*)(void*,unsigned*,void**);
        using Receive=void(__fastcall*)(void*,unsigned,void*);
        ++stats.visited;
        // Each recipient gets private arguments. Any slot may replace the object's vtable.
        Rd<Before>(Rd<const void*>(o,0),0x50)(o,&message,&payload);
        Rd<Receive>(Rd<const void*>(o,0),0x48)(o,message,payload);
        Rd<Receive>(Rd<const void*>(o,0),0x58)(o,message,payload);
    }
};
}  // namespace crew::teamwake
