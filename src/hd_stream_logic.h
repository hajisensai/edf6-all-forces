// The native HD queue is a list of owned jobs. Reorder only contiguous
// texture runs, before the worker removes the first job. A barrier retains
// both its ordinal and all the work on either side. No ownership transfer.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace crew::hdstream {
enum class Class : unsigned { actor,ground,weapon,front,other,barrier };
constexpr unsigned kRanks=static_cast<unsigned>(Class::barrier);
constexpr std::size_t kMax=32768;
constexpr unsigned Index(Class c) noexcept {return static_cast<unsigned>(c);}
using Text=std::wstring_view;
// 100ns units. Only the synchronous DDS job's own first polls are
// accelerated. Back off on genuinely slow storage, never spin.
constexpr unsigned PollDelay(bool reading,unsigned ms,unsigned polls) noexcept {
    if(!reading || ms!=1)return 0;
    return polls<4 ? 2000 : 10000;
}

constexpr wchar_t Fold(wchar_t c) noexcept {
    return c==L'\\' ? L'/' : c>=L'a' && c<=L'z' ? static_cast<wchar_t>(c-32) : c;
}
inline bool Starts(Text s,Text prefix) noexcept {
    if(s.size()<prefix.size())return false;
    for(std::size_t i=0;i<prefix.size();++i)if(Fold(s[i])!=prefix[i])return false;
    return true;
}
inline bool Ends(Text s,Text tail) noexcept {
    return s.size()>=tail.size() && Starts(s.substr(s.size()-tail.size()),tail);
}
inline bool Contains(Text s,Text part) noexcept {
    if(part.size()>s.size() || part.empty())return false;
    for(std::size_t i=0;i<=s.size()-part.size();++i)
        if(Fold(s[i])==part.front() && Starts(s.substr(i),part))return true;
    return false;
}
inline Text Leaf(Text path) noexcept {
    const auto slash=path.find_last_of(L"\\/");
    return slash==Text::npos ? path : path.substr(slash+1);
}
inline Class Priority(Text path,Text member) noexcept {
    const auto leaf=Leaf(path);
    if(leaf.empty())return Class::other;
    const bool outfit=leaf.size()>5 && Starts(leaf,L"P6") && leaf[2]>=L'0' && leaf[2]<=L'9' &&
        leaf[3]>=L'0' && leaf[3]<=L'9' && leaf[4]==L'_';
    if(Starts(leaf,L"EDF41_P_") || Starts(leaf,L"P505_RANGER") || Starts(leaf,L"P506_WINGDIVER") ||
       Starts(leaf,L"P507_FENCER") || Starts(leaf,L"P508_AIRR") || Starts(leaf,L"PALEWING.") ||
       Starts(leaf,L"ARMYSOLDIER.") || Starts(leaf,L"HEAVYARMOR.") || Starts(leaf,L"ENGINEER.") ||
       Starts(leaf,L"PLAYER_") || outfit)return Class::actor;
    if(Ends(path,L"MAP/STREAM/FIELD.RAB"))return Class::ground;
    if(Contains(path,L"/WEAPON/") || Starts(path,L"WEAPON/"))return Class::weapon;
    if(!(Contains(path,L"/MAP/") || Starts(path,L"MAP/")))return Class::other;
    // Do not move distant scenery or full texture-pool groups to the front.
    if(Starts(leaf,L"AF_FRINGE_") || Starts(leaf,L"EDF6BLD_"))return Class::other;
    if(Contains(member,L"FAR_") || Contains(member,L"_LOD") || Contains(member,L"_FAR") ||
       Starts(member,L"FAR"))return Class::other;
    // The dedicated FMB arrays have the map's own stem. An arbitrary
    // "*_normal.dds" in the same archive need not be ground at all.
    const auto map=leaf.substr(0,leaf.find_last_of(L'.'));
    if(member.size()>map.size() && (Ends(member,L"_COLOR.DDS") || Ends(member,L"_NORMAL.DDS"))) {
        const auto stem=member.substr(0,member.find_last_of(L'_'));
        if(stem.size()==map.size()) {
            bool same=true;
            for(std::size_t i=0;i<stem.size();++i)same=same && Fold(stem[i])==Fold(map[i]);
            if(same)return Class::ground;
        }
    }
    // Urban maps can use MDB ground instead of FMB. Their *_fld_* roads
    // and block surfaces need the mask and normal as well as the colour.
    // Keep grouped materials together, including near residential walls.
    if(Starts(member,L"FLD_") || Contains(member,L"_FLD_") || Contains(member,L"SYADOU") ||
       Contains(member,L"HODOU") || Contains(member,L"ASPHALT") || Contains(member,L"TILESTONE") ||
       Contains(member,L"DOURO"))return Class::ground;
    if(Contains(member,L"WALL") || Contains(member,L"KABE") || Contains(member,L"DANCHI") ||
       Starts(member,L"DAN_") || Starts(member,L"BLD_") || Starts(member,L"SK_TILE") ||
       Starts(member,L"SK_WIN") || Starts(member,L"WINDOW") || Starts(member,L"SK_LATTICE"))return Class::front;
    const bool colour=Contains(member,L"DF") || Contains(member,L"ALBEDO") || Contains(member,L"DIFF");
    if(colour && (Contains(member,L"ROAD") || Contains(member,L"CONC") || Contains(member,L"BUILD") ||
        Contains(member,L"MADO") || Contains(member,L"BLOCK")))return Class::front;
    return Class::other;
}

struct Node {
    Node* next;
    Node* prev;
    void* control;
    void* request;
};
struct Queue {Node* head;std::size_t count;};
static_assert(sizeof(Node)==0x20 && offsetof(Node,request)==0x18 && sizeof(Queue)==0x10);
struct Report {
    unsigned changed=0,barriers=0;
    std::array<unsigned,kRanks> count{},firstBefore{},lastBefore{},firstAfter{},lastAfter{};
};
struct Workspace {
    struct Job {Node* node;Class rank;};
    Job scanned[kMax];
    Node* sorted[kMax];
};
// All structural checks finish before changing any link. Foreign nodes
// retain their own position and split the sort into independent sections.
template<class Classify>
bool Prepare(Queue& q,Workspace& w,Report& r,Classify classify) noexcept {
    if(!q.head || !q.count || q.count>kMax)return false;
    Node* prev=q.head;
    for(unsigned i=0;i<q.count;++i) {
        Node* const p=prev->next;
        if(!p || p==q.head || p->prev!=prev)return false;
        const auto rank=classify(*p);
        if(Index(rank)>kRanks)return false;
        w.scanned[i]={p,rank};
        if(rank==Class::barrier)++r.barriers;
        else {
            const unsigned x=Index(rank);
            if(!r.count[x]++)r.firstBefore[x]=i+1;
            r.lastBefore[x]=i+1;
        }
        prev=p;
    }
    if(prev->next!=q.head || q.head->prev!=prev)return false;
    unsigned pos=0;
    while(pos<q.count) {
        if(w.scanned[pos].rank==Class::barrier) {
            w.sorted[pos]=w.scanned[pos].node;++pos;continue;
        }
        const unsigned begin=pos;
        std::array<unsigned,kRanks> cursors{};
        while(pos<q.count && w.scanned[pos].rank!=Class::barrier)++cursors[Index(w.scanned[pos++].rank)];
        unsigned base=begin;
        for(auto& index:cursors){const unsigned size=index;index=base;base+=size;}
        for(unsigned i=begin;i<pos;++i) {
            const auto job=w.scanned[i];
            const auto x=Index(job.rank);
            const unsigned slot=cursors[x]++;
            if(!r.firstAfter[x])r.firstAfter[x]=slot+1;
            r.lastAfter[x]=slot+1;
            w.sorted[slot]=job.node;
            if(i!=slot)++r.changed;
        }
    }
    return true;
}
inline void Apply(Queue& q,const Workspace& w) noexcept {
    Node* prev=q.head;
    for(std::size_t i=0;i<q.count;++i) {
        Node* const next=w.sorted[i];
        prev->next=next;next->prev=prev;prev=next;
    }
    prev->next=q.head;q.head->prev=prev;
}

// A job appended mid-batch cannot continually jump ahead of a background
// job. Finish the snapshot we admitted before considering a new batch.
struct Gate {
    const Node* head=nullptr;
    std::size_t remaining=0;
    unsigned generation=0;
    bool Begin(const Queue& q,unsigned id) noexcept {
        const bool fresh=head!=q.head || generation!=id || !remaining || remaining>q.count;
        head=q.head;generation=id;
        if(fresh)remaining=q.count;
        if(!remaining)return false;
        --remaining;
        return fresh;
    }
};
} // namespace crew::hdstream
