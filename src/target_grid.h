// The nearest-enemy pick (GameObjectBase slot 14, 0x54C4B0) through a grid of each team's members on the ground, with
// the stock answer (target_grid.cpp: the walk's call 0x54C506 goes to Index::Query; tests/target_grid_test.cpp
// compares it with the stock walk over random teams, docs in the test).
//
// The stock pick: 0x54C4B0 fills a functor (vtable 0x17C2948, its step 0x54A3B0) and walks every hostile team's set
// (0x5E0F20: teams j with relation 2 in team order, each set's members in pointer order, those without +0x2E8 and
// +0x380 bit 7), the functor scoring each member (+0x39C none but bit 1): s = |c - self| in 3D (floats), times the
// member's weight +0x47C when the functor's +0x38 is set, divided by self+0x538 for the one self+0x548 holds (weak);
// a member replaces the best (+0x20, from FLT_MAX) only when strictly lower (the first of a tie, never a NaN). Every
// soldier walked every enemy: soldiers x enemies scores a frame.
//
// The same answer in two passes:
//  1. a copy of the functor scores members nearest first (Grid::NearFirst, each hostile team's grid) until the rings
//     left cannot beat its best: B, a score some member has;
//  2. every member that can score B or lower (its ground distance, padded by 2^-18 and 1e-15 for the floats, times its
//     weight when the pick weighs, at most B), every member kept apart (below) and the held one, sorted into the walk's
//     order (team, pointer), go through the real functor. The winner scores at most B, so it is among them, and
//     dropping members that score more than the winner changes neither the winner (the first lowest) nor the best.
// What keeps a member findable by its cell (the rings' bounds hold for it): it stands in the cell Build gave it and its
// weight is at least the team's least grid weight. A member that is not (inserted since Build, moved off its cell or
// lighter since: Inserted / Updated) is kept apart, scored by every query. Taken out (Erased): never touched again.
// Pure logic over the game's layout (no hooks): target_grid.cpp keeps it current under the manager's lock.
#pragma once
#include "edf/npc_grid.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>
#include <xmmintrin.h>

namespace crew::target_grid {
// TeamManager (*(EDF+0x20B2978)): its lock +8, the rows +0x38 (0x38 bytes a team), their count +0x48.
constexpr std::size_t kMgrLock=0x08,kMgrRows=0x38,kMgrTeamCount=0x48;
// A row: its std::set head +0, size +8, the relations int[] +0x18 and their count +0x28.
constexpr std::size_t kRowBytes=0x38,kRowHead=0x00,kRowSize=0x08,kRowRelations=0x18,kRowRelationCount=0x28;
constexpr int kHostile=2;
// A set node (MSVC _Tree_node): left, parent, right, isnil, the value (GameObjectBase*).
constexpr std::size_t kNodeLeft=0x00,kNodeParent=0x08,kNodeRight=0x10,kNodeNil=0x19,kNodeValue=0x20;
// GameObjectBase: position, gone, flags (bit 7: NoTarget), weight, the held one's divisor and its weak holder.
constexpr std::size_t kObjPos=0x90,kObjGone=0x2E8,kObjFlags=0x380,kObjWeight=0x47C,kObjHeld=0x548,kHeldObject=0x518;
constexpr unsigned char kObjNoTarget=0x80;
// The pick's functor (0x54C4B0's frame): the position it scores from, its best, self, the pick, whether it weighs.
constexpr std::size_t kFnPos=0x10,kFnBest=0x20,kFnSelf=0x28,kFnResult=0x30,kFnWeighs=0x38,kFnBytes=0x40;
constexpr double kShrink=1.0-0x1p-18,kSlack=1e-15;
constexpr float kLeastWeight=1.0f/64.0f;   // lighter (or not finite): kept apart, so one light member does not widen every query
constexpr float kCell=32.0f;   // the default cell (ini TargetGridCell): the grid doubles it when the members spread (npc_grid.h budget); 8 m measured no better in stress:100 and 22% slower in bench:2000 (2026-12-15)

template<class T> T Rd(const void* p,std::size_t off) noexcept {
    T v;std::memcpy(&v,static_cast<const unsigned char*>(p)+off,sizeof(v));return v;
}
using Visit=void(__fastcall*)(void* functor,void* member);
inline Visit VisitOf(const void* functor) noexcept { return Rd<Visit*>(functor,0)[1]; }
// The in-order successor of a set node (the stock walk's order).
inline const void* NextNode(const void* n) noexcept {
    const void* r=Rd<const void*>(n,kNodeRight);
    if(!Rd<unsigned char>(r,kNodeNil)) {
        for(const void* l=Rd<const void*>(r,kNodeLeft);!Rd<unsigned char>(l,kNodeNil);l=Rd<const void*>(r,kNodeLeft))r=l;
        return r;
    }
    const void* p=Rd<const void*>(n,kNodeParent);
    while(!Rd<unsigned char>(p,kNodeNil) && n==Rd<const void*>(p,kNodeRight)){n=p;p=Rd<const void*>(p,kNodeParent);}
    return p;
}
inline bool Live(const void* o) noexcept { return !Rd<unsigned char>(o,kObjGone) && !(Rd<unsigned char>(o,kObjFlags)&kObjNoTarget); }

struct Stats {
    unsigned long long queries=0,answered=0,builds=0,untracked=0,apartMoves=0,first=0,second=0,members=0;
};

class Index {
public:
    // Built for this manager and frame `key`, every set still the size it was tracked at.
    bool Fresh(const void* mgr,std::uint64_t key) const noexcept {
        if(!built || mgr!=manager || key!=frame || Rd<const unsigned char*>(mgr,kMgrRows)!=rows ||
           Rd<std::uint64_t>(mgr,kMgrTeamCount)!=teams.size())return false;
        for(std::size_t t=0;t<teams.size();++t)
            if(Rd<std::uint64_t>(rows+t*kRowBytes,kRowSize)!=teams[t].size)return false;
        return true;
    }
    bool Built() const noexcept { return built; }
    // Only Build can put an object into a cell. Later insertions are
    // scored separately and erase/movement can only remove a cell entry.
    // Build and the update-loop probe are both on the game thread. Do
    // not read the mutable hash table here, even for a negative query.
    bool MayMoveCell(const void* object) const noexcept {
        const auto bit=CellBit(object);
        return (cellMask[bit/64] & (1ull<<(bit%64)))!=0;
    }
    bool Covers(const void* mgr,std::uint64_t key) const noexcept { return built && mgr==manager && key==frame; }
    // Game thread, like Build: stop testing old members for cell changes on a step without a grid.
    void Drop() noexcept { built=false;std::memset(cellMask,0,sizeof(cellMask)); }

    // Every team's set, walked as the stock walk does (in order), into its grid of `cell` m (any size: the queries'
    // bounds hold for every cell). Under the manager's lock.
    void Build(const void* mgr,std::uint64_t key,float cell=kCell) {
        manager=mgr;frame=key;built=true;
        rows=Rd<const unsigned char*>(mgr,kMgrRows);
        const auto count=static_cast<std::size_t>(Rd<std::uint64_t>(mgr,kMgrTeamCount));
        entries.clear();
        std::memset(cellMask,0,sizeof(cellMask));
        teams.resize(count);
        std::size_t total=0;
        for(std::size_t t=0;t<count;++t)total+=static_cast<std::size_t>(Rd<std::uint64_t>(rows+t*kRowBytes,kRowSize));
        Rehash(total*2+64);
        for(std::size_t t=0;t<count;++t) {
            Team& team=teams[t];
            team.points.clear();team.pos.clear();team.apart.clear();
            const unsigned char* const row=rows+t*kRowBytes;
            team.size=Rd<std::uint64_t>(row,kRowSize);
            const void* const head=Rd<const void*>(row,kRowHead);
            float least=std::numeric_limits<float>::infinity();
            for(const void* n=Rd<const void*>(head,kNodeLeft);n!=head;n=Next(n)) {
                void* const o=Rd<void*>(n,kNodeValue);
                const int e=Add(o,static_cast<int>(t));
                const float w=Rd<float>(o,kObjWeight);
                if(!(w>=kLeastWeight && w<std::numeric_limits<float>::infinity())){Apart(e);continue;}
                const auto bit=CellBit(o);
                cellMask[bit/64]|=1ull<<(bit%64);
                least=(std::min)(least,w);
                entries[static_cast<std::size_t>(e)].slot=static_cast<int>(team.points.size());
                team.points.push_back(e);
                const float* const p=reinterpret_cast<const float*>(static_cast<const unsigned char*>(o)+kObjPos);
                team.pos.insert(team.pos.end(),{p[0],p[1],p[2]});
            }
            team.least=team.points.empty() ? 1.0f : least;
            team.grid.Build(static_cast<int>(team.points.size()),[&](int i){ return team.pos.data()+3*static_cast<std::size_t>(i); },cell);
        }
    }

    // A member the game put into the row `row` (0x5E2350, under the lock): kept apart this frame.
    void Inserted(const void* row,void* o) {
        if(!built)return;
        const int t=TeamOf(row);
        if(t<0){built=false;return;}
        ++teams[static_cast<std::size_t>(t)].size;
        Apart(Add(o,t));
    }
    // A member the game took out of the row `row` (0x5E2A70, under the lock): gone, never read again.
    void Erased(const void* row,const void* o) noexcept {
        if(!built)return;
        const int t=TeamOf(row);
        if(t<0){built=false;return;}
        --teams[static_cast<std::size_t>(t)].size;
        for(int e=Head(o);e>=0;e=entries[static_cast<std::size_t>(e)].next)
            if(entries[static_cast<std::size_t>(e)].team==t){Unlink(e);return;}
        built=false;   // not one we had: the walk could see what the grid does not
    }
    // `o` after its own update: kept apart when it left its cell or got lighter than its team's grid allows.
    void Updated(const void* o) {
        if(!built)return;
        for(int e=Head(o);e>=0;e=entries[static_cast<std::size_t>(e)].next) {
            Entry& en=entries[static_cast<std::size_t>(e)];
            if(en.slot<0)continue;
            const Team& team=teams[static_cast<std::size_t>(en.team)];
            const int cell=team.grid.Where(en.slot);
            const float x=Rd<float>(o,kObjPos),z=Rd<float>(o,kObjPos+8),w=Rd<float>(o,kObjWeight);
            if((cell>=0 && team.grid.CellOf(x,z)!=cell) || !(w>=team.least && w<std::numeric_limits<float>::infinity())) {
                Apart(e);++stats.apartMoves;
            }
        }
    }

    // The stock walk of `team`'s hostile teams with `functor` (the pick's: see the top), from the index built for this
    // frame (Fresh). False, nothing visited, when it cannot stand in for the walk (the caller walks instead): the team
    // or its relations out of the rows, or the functor's position not finite.
    bool Query(const void* mgr,int team,void* functor) {
        ++stats.queries;
        const auto count=teams.size();
        if(!built || mgr!=manager || team<0 || static_cast<std::size_t>(team)>=count)return false;
        const unsigned char* const row=rows+static_cast<std::size_t>(team)*kRowBytes;
        const auto relCount=Rd<std::uint64_t>(row,kRowRelationCount);
        const int* const rel=Rd<const int*>(row,kRowRelations);
        if(relCount>count)return false;
        const float sx=Rd<float>(functor,kFnPos),sz=Rd<float>(functor,kFnPos+8);
        if(!std::isfinite(sx) || !std::isfinite(sz))return false;
        hostile.clear();
        for(std::size_t j=0;j<relCount;++j)if(rel[j]==kHostile)hostile.push_back(static_cast<int>(j));
        const bool weighs=Rd<unsigned char>(functor,kFnWeighs)!=0;
        const Visit visit=VisitOf(functor);
        ++stats.answered;

        // 1. B from a copy, nearest first.
        alignas(16) unsigned char copy[kFnBytes];
        std::memcpy(copy,functor,kFnBytes);
        bool any=false;
        const auto score=[&](int e) {
            const Entry& en=entries[static_cast<std::size_t>(e)];
            if(en.gone || !Live(en.obj))return;
            any=true;++stats.first;visit(copy,en.obj);
        };
        for(const int j:hostile) {
            const Team& t=teams[static_cast<std::size_t>(j)];
            stats.members+=t.size;
            for(const int e:t.apart)score(e);
            const double least=weighs ? t.least : 1.0;
            t.grid.NearFirst(sx,sz,t.grid.All(),
                [&](float lb){ return (lb*kShrink-kSlack)*least>static_cast<double>(Rd<float>(copy,kFnBest)); },
                [&](int i){ const int e=t.points[static_cast<std::size_t>(i)];
                            if(entries[static_cast<std::size_t>(e)].slot>=0)score(e); });
        }
        if(!any)return true;   // nobody the walk would score: the functor stays as it was
        const double best=Rd<float>(copy,kFnBest);

        // 2. Every member that can score `best` or lower, in the walk's order, through the real functor.
        picks.clear();
        const auto take=[&](int e) {
            const Entry& en=entries[static_cast<std::size_t>(e)];
            if(!en.gone && Live(en.obj))picks.push_back({static_cast<std::uint64_t>(en.team),reinterpret_cast<std::uintptr_t>(en.obj)});
        };
        for(const int j:hostile) {
            const Team& t=teams[static_cast<std::size_t>(j)];
            for(const int e:t.apart)take(e);
            if(t.points.empty())continue;
            const double least=weighs ? t.least : 1.0;
            const double reach=((best>0.0 ? best/least : 0.0)+kSlack)/kShrink;
            const auto inReach=[&](int i) {
                const int e=t.points[static_cast<std::size_t>(i)];
                const Entry& en=entries[static_cast<std::size_t>(e)];
                if(en.slot<0 || en.gone)return;
                const double dx=static_cast<double>(Rd<float>(en.obj,kObjPos))-sx,dz=static_cast<double>(Rd<float>(en.obj,kObjPos+8))-sz;
                double lb=std::sqrt(dx*dx+dz*dz)*kShrink-kSlack;
                if(weighs) {
                    const double w=Rd<float>(en.obj,kObjWeight);
                    if(!(w>=0.0 && w<1e300)){take(e);return;}
                    lb*=w;
                }
                if(!(lb>best))take(e);
            };
            if(reach<1e30) {
                const float r=static_cast<float>(reach)*1.0000005f;
                t.grid.Box(sx-r,sz-r,sx+r,sz+r,inReach);
            }
            else t.grid.Box(std::numeric_limits<float>::quiet_NaN(),0.0f,0.0f,0.0f,inReach);
        }
        // The held one (its score divided): whatever its distance. Read as the functor reads it, without the weak lock's
        // count (a superset: one more member scored changes nothing).
        if(const void* const held=Rd<const void*>(Rd<const void*>(functor,kFnSelf),kObjHeld))
            if(const void* const h=Rd<const void*>(held,kHeldObject))
                for(int e=Head(h);e>=0;e=entries[static_cast<std::size_t>(e)].next)
                    if(std::find(hostile.begin(),hostile.end(),entries[static_cast<std::size_t>(e)].team)!=hostile.end())take(e);
        std::sort(picks.begin(),picks.end());
        picks.erase(std::unique(picks.begin(),picks.end()),picks.end());
        for(const auto& p:picks){++stats.second;visit(functor,reinterpret_cast<void*>(p.second));}
        return true;
    }

    Stats stats;

private:
    struct Entry { void* obj; int team; int slot; int next; bool gone; };   // slot: its grid point, -1 apart
    struct Team {
        npc::grid::Grid grid;
        std::vector<int> points;      // grid point -> entry
        std::vector<float> pos;       // the points' positions at Build
        std::vector<int> apart;       // entries scored by every query
        float least=1.0f;             // the least weight of the grid's points
        std::uint64_t size=0;         // the set's size, as tracked
    };
    const void* manager=nullptr;
    const unsigned char* rows=nullptr;
    std::uint64_t frame=0;
    bool built=false;
    std::uint64_t cellMask[256]{};
    static std::size_t CellBit(const void* o) noexcept {
        return ((reinterpret_cast<std::uintptr_t>(o)>>4)*0x9E3779B97F4A7C15ull)>>50;
    }
    std::vector<Entry> entries;
    std::vector<Team> teams;
    std::vector<int> hostile;
    std::vector<std::pair<std::uint64_t,std::uintptr_t>> picks;
    // An open-addressed map object -> its newest entry (entries of one object chained by `next`).
    std::vector<const void*> keys;
    std::vector<int> heads;
    std::size_t used=0;

    static const void* Next(const void* n) noexcept { return NextNode(n); }
    int TeamOf(const void* row) const noexcept {
        const auto at=static_cast<const unsigned char*>(row);
        if(at<rows)return -1;
        const auto off=static_cast<std::size_t>(at-rows);
        if(off%kRowBytes || off/kRowBytes>=teams.size())return -1;
        return static_cast<int>(off/kRowBytes);
    }
    void Apart(int e) {
        Entry& en=entries[static_cast<std::size_t>(e)];
        en.slot=-1;
        teams[static_cast<std::size_t>(en.team)].apart.push_back(e);
    }
    std::size_t Slot(const void* o) const noexcept {
        const auto h=(reinterpret_cast<std::uintptr_t>(o)>>4)*0x9E3779B97F4A7C15ull;
        return static_cast<std::size_t>(h>>32)&(keys.size()-1);
    }
    void Rehash(std::size_t want) {
        std::size_t cap=64;
        while(cap<want)cap*=2;
        keys.assign(cap,nullptr);heads.assign(cap,-1);used=0;
        for(std::size_t e=0;e<entries.size();++e)if(!entries[e].gone){entries[e].next=-1;Link(static_cast<int>(e));}
    }
    int Head(const void* o) const noexcept {
        if(keys.empty())return -1;
        for(std::size_t i=Slot(o);keys[i];i=(i+1)&(keys.size()-1))if(keys[i]==o)return heads[i];
        return -1;
    }
    int Add(void* o,int team) {
        entries.push_back(Entry{o,team,-1,-1,false});
        const int e=static_cast<int>(entries.size()-1);
        if((used+1)*2>keys.size())Rehash(keys.size()*2);   // relinks every entry, the new one too
        else Link(e);
        return e;
    }
    void Link(int e) {
        const void* const o=entries[static_cast<std::size_t>(e)].obj;
        std::size_t i=Slot(o);
        for(;keys[i];i=(i+1)&(keys.size()-1))
            if(keys[i]==o){entries[static_cast<std::size_t>(e)].next=heads[i];heads[i]=e;return;}
        keys[i]=o;heads[i]=e;++used;
    }
    void Unlink(int e) {
        Entry& en=entries[static_cast<std::size_t>(e)];
        en.gone=true;
        const std::size_t mask=keys.size()-1;
        std::size_t i=Slot(en.obj);
        while(keys[i]!=en.obj)i=(i+1)&mask;
        if(heads[i]==e)heads[i]=en.next;
        else for(int p=heads[i];p>=0;p=entries[static_cast<std::size_t>(p)].next)
            if(entries[static_cast<std::size_t>(p)].next==e){entries[static_cast<std::size_t>(p)].next=en.next;break;}
        if(heads[i]>=0)return;
        // the object's last entry: its key out, the run after it shifted back
        keys[i]=nullptr;--used;
        for(std::size_t j=(i+1)&mask;keys[j];j=(j+1)&mask) {
            const std::size_t home=Slot(keys[j]);
            if(((j-home)&mask)>=((j-i)&mask)){keys[i]=keys[j];heads[i]=heads[j];keys[j]=nullptr;i=j;}
        }
    }
};

// The stock soldier's own enemy search (AssultSoldier slot 7: 0x59777B calls the walk 0x5E0F20 with SearchAttackTarget,
// vtable 0x17D24C0, its step 0x598C50), when its countdown +0x1CE0 runs out (every 60-119 thinks). The step, per member
// the walk visits (team j with relation 2 in team order, each set in pointer order, not +0x2E8 and not +0x380 bit 7):
// ++count (+0x20, the soldier keeps it at +0x1D3C to see a crowd arrive); when the member's +0x4A0 is set,
// s = sqrtss((dx*dx + dy*dy) + dz*dz) (floats, member - soldier +0x90) and the member replaces the best (+0x10) and the
// result (+0x18) only when s < best (the first of a tie, never a NaN).
// Every member is read anyway (the count), so the answer is the same scan over a flat copy of each set's order instead of
// the tree walk and two indirect calls a member: Members keeps, per team, the set's objects in the walk's order, refilled
// when the set changed (Changed: the hooked insert / erase, under the manager's lock, the only calls of the set's insert
// and erase: target_grid.cpp) or its head or size is not what it was; every order dropped when the rows move, their
// count changes or the scene is another (FrameKey's high half). A set unchanged keeps its order across steps. The objects' own fields (flags,
// position, +0x4A0) are read live at the search, as the step reads them. The square root is skipped for a member whose
// d^2 exceeds the best's (sqrt is monotonic: its s cannot be lower than the best), which changes no result.
constexpr std::size_t kSfSelf=0x08,kSfBest=0x10,kSfResult=0x18,kSfCount=0x20,kSfBytes=0x28;
constexpr std::size_t kObjSearchable=0x4A0;

class Members {
public:
    // A member in or out of the set at `row` (the hooks, under the lock).
    void Changed(const void* row) noexcept {
        const auto at=static_cast<const unsigned char*>(row);
        if(rows && at>=rows) {
            const auto off=static_cast<std::size_t>(at-rows);
            if(off%kRowBytes==0 && off/kRowBytes<teams.size()){teams[off/kRowBytes].stale=true;return;}
        }
        for(auto& t:teams)t.stale=true;
    }
    // The walk of `team`'s hostile teams with the search functor (its step the stock one: the caller checks), at step
    // `key`, under the manager's lock. False, nothing touched, when it cannot stand in for the walk (the team or its
    // relations out of the rows): the caller walks.
    bool Search(const void* mgr,int team,void* functor,std::uint64_t key) {
        const auto count=static_cast<std::size_t>(Rd<std::uint64_t>(mgr,kMgrTeamCount));
        const unsigned char* const now=Rd<const unsigned char*>(mgr,kMgrRows);
        if(team<0 || static_cast<std::size_t>(team)>=count || !now)return false;
        const unsigned char* const row=now+static_cast<std::size_t>(team)*kRowBytes;
        const auto relCount=Rd<std::uint64_t>(row,kRowRelationCount);
        const int* const rel=Rd<const int*>(row,kRowRelations);
        if(relCount>count)return false;
        if(mgr!=manager || now!=rows || count!=teams.size() || (key>>32)!=scene) {
            manager=mgr;rows=now;scene=key>>32;
            teams.resize(count);
            for(Team& t:teams)t.stale=true;   // refilled on first use, their capacity kept
        }
        ++searches;
        const auto* const self=Rd<const unsigned char*>(functor,kSfSelf);
        const float sx=Rd<float>(self,kObjPos),sy=Rd<float>(self,kObjPos+4),sz=Rd<float>(self,kObjPos+8);
        float best=Rd<float>(functor,kSfBest);
        void* result=Rd<void*>(functor,kSfResult);
        std::uint32_t visited=Rd<std::uint32_t>(functor,kSfCount);
        float bestD2=std::numeric_limits<float>::infinity();
        for(std::size_t j=0;j<relCount;++j) {
            if(rel[j]!=kHostile)continue;
            const std::vector<void*>& objs=Order(j);
            const std::size_t n=objs.size();
            for(std::size_t i=0;i<n;++i) {
                if(i+8<n) {
                    const auto* const ahead=static_cast<const char*>(objs[i+8]);
                    _mm_prefetch(ahead+kObjPos,_MM_HINT_T0);_mm_prefetch(ahead+kObjGone,_MM_HINT_T0);
                    _mm_prefetch(ahead+kObjFlags,_MM_HINT_T0);_mm_prefetch(ahead+kObjSearchable,_MM_HINT_T0);
                }
                void* const o=objs[i];
                if(!Live(o))continue;
                ++visited;
                if(!Rd<unsigned char>(o,kObjSearchable))continue;
                const float dx=Rd<float>(o,kObjPos)-sx,dy=Rd<float>(o,kObjPos+4)-sy,dz=Rd<float>(o,kObjPos+8)-sz;
                const float d2=(dx*dx+dy*dy)+dz*dz;
                if(d2>bestD2)continue;
                const float s=_mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(d2)));
                if(s<best){best=s;result=o;bestD2=d2;}
            }
            scanned+=n;
        }
        std::memcpy(static_cast<unsigned char*>(functor)+kSfBest,&best,sizeof(best));
        std::memcpy(static_cast<unsigned char*>(functor)+kSfResult,&result,sizeof(result));
        std::memcpy(static_cast<unsigned char*>(functor)+kSfCount,&visited,sizeof(visited));
        return true;
    }
    unsigned long long searches=0,refills=0,scanned=0;

private:
    struct Team { const void* head=nullptr; std::uint64_t size=0; bool stale=true; std::vector<void*> objs; };
    const void* manager=nullptr;
    const unsigned char* rows=nullptr;
    std::uint64_t scene=~0ull;
    std::vector<Team> teams;

    const std::vector<void*>& Order(std::size_t j) {
        Team& t=teams[j];
        const unsigned char* const row=rows+j*kRowBytes;
        const void* const head=Rd<const void*>(row,kRowHead);
        const auto size=Rd<std::uint64_t>(row,kRowSize);
        if(t.stale || t.head!=head || t.size!=size) {
            ++refills;
            t.objs.clear();
            for(const void* n=Rd<const void*>(head,kNodeLeft);n!=head;n=NextNode(n))t.objs.push_back(Rd<void*>(n,kNodeValue));
            t.head=head;t.size=size;t.stale=false;
        }
        return t.objs;
    }
};
}  // namespace crew::target_grid

namespace crew {
// Proteus chains the search step's slot (its allies' priority, proteus.cpp): true when `visit` is that chain and it
// passes every member straight to `stock` now (no priority zone up).
bool ProteusSearchTransparent(const void* visit,const void* stock) noexcept;
// The hooks (target_grid.cpp), at load: false (logged) when the stock code is not as expected, nothing left patched.
bool InstallTargetGrid() noexcept;
bool TargetGridInstalled() noexcept;
// One listener registered at load. Both callbacks run after the change under the manager lock.
struct TeamSetListener {
    void (*inserted)(void* row,void* object) noexcept;
    void (*erased)(void* row,void* object) noexcept;
};
void SetTeamSetListener(const TeamSetListener&) noexcept;
using ObjectUpdateFn=std::uintptr_t(__fastcall*)(void*,void*);
using ObjectUpdateFilter=std::uintptr_t(*)(void*,void*,ObjectUpdateFn);
// Only the owner of both update calls can route every slot-5 update.
bool SetObjectUpdateFilter(ObjectUpdateFilter filter) noexcept;
}
