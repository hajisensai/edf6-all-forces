// voxel_runtime.h below its line: the parts of the voxel buildings' frame that are sums alone. tests/voxel_schedule_test.cpp.
#include "voxel_runtime.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

namespace crew::voxel {
namespace {

std::int32_t CellAt(std::int32_t v) noexcept { return v>=0 ? v/kLeastCell : -((kLeastCell-1-v)/kLeastCell); }
bool SameCell(Int3 a,Int3 b) noexcept { return CellAt(a.x)==CellAt(b.x) && CellAt(a.y)==CellAt(b.y) && CellAt(a.z)==CellAt(b.z); }
bool Near(Int3 a,Int3 b) noexcept {
    const auto within=[](std::int32_t u,std::int32_t v) noexcept { return std::llabs(static_cast<long long>(u)-v)<=kLeastCell; };
    return within(a.x,b.x) && within(a.y,b.y) && within(a.z,b.z);
}
std::uint32_t Reach(const Carve& c) noexcept {
    std::uint32_t sum=0;
    for(const std::uint16_t r:c.reach)sum+=r;
    return sum;
}
// `hit` put into `into`, when the two may be one event.
bool Join(Carve& into,const Carve& hit) noexcept {
    if(into.kind!=hit.kind || into.body!=hit.body || into.building!=hit.building)return false;
    if(hit.kind==CarveKind::round) {
        if(!SameCell(into.centre,hit.centre) || into.reach[0]!=hit.reach[0])return false;
        into.damage=static_cast<std::uint16_t>((std::min)(std::uint32_t{0xFFFF},std::uint32_t{into.damage}+hit.damage));
        return true;
    }
    if(hit.kind==CarveKind::blast) {
        if(!Near(into.centre,hit.centre))return false;
        if(Reach(hit)>Reach(into)){into.centre=hit.centre;into.seed=hit.seed;}
        for(std::size_t m=0;m<kMaterials;++m)into.reach[m]=(std::max)(into.reach[m],hit.reach[m]);
        return true;
    }
    return false;
}

}  // namespace

void Coalesce(std::vector<Carve>& hits,std::vector<Carve>* now) {
    now->clear();
    std::vector<Carve> later;
    for(const Carve& hit:hits) {
        // A blast wears and shields differently before and after another blow at the same place: only rounds and blasts among
        // themselves are joined, and an event that moves a body's bookkeeping (settle) is never passed by one of that body.
        auto from=now->begin();
        for(auto it=now->begin();it!=now->end();++it)if(it->kind==CarveKind::settle && it->body==hit.body)from=it+1;
        if(std::any_of(from,now->end(),[&](Carve& c) noexcept { return Join(c,hit); }))continue;
        if(later.empty() && now->size()<kMostCarves)now->push_back(hit);
        else later.push_back(hit);
    }
    hits=std::move(later);
}

void Await(std::vector<Carve>& hits,const Carve& hit) {
    if(hits.size()>=kThickHits && hits.size()==hits.capacity()) {
        std::vector<Carve> less;
        less.reserve(hits.size());
        std::unordered_multimap<std::uint64_t,std::size_t> at;          // those of `less` that may still be joined, by cell
        const auto key=[](std::int32_t x,std::int32_t y,std::int32_t z) noexcept {
            return (std::uint64_t{static_cast<std::uint32_t>(x)}&0x1FFFFF)|(std::uint64_t{static_cast<std::uint32_t>(y)}&0x1FFFFF)<<21|(std::uint64_t{static_cast<std::uint32_t>(z)}&0x1FFFFF)<<42;
        };
        const auto joined=[&](const Carve& c,std::int32_t x,std::int32_t y,std::int32_t z) {
            const auto [from,to]=at.equal_range(key(x,y,z));
            return std::any_of(from,to,[&](const auto& i) noexcept { return Join(less[i.second],c); });
        };
        for(const Carve& c:hits) {
            if(c.kind==CarveKind::settle)at.clear();
            const std::int32_t x=CellAt(c.centre.x),y=CellAt(c.centre.y),z=CellAt(c.centre.z),by=c.kind==CarveKind::blast ? 1 : 0;
            bool in=false;
            for(std::int32_t i=-by;i<=by && !in;++i)for(std::int32_t j=-by;j<=by && !in;++j)for(std::int32_t k=-by;k<=by && !in;++k)in=joined(c,x+i,y+j,z+k);
            if(in)continue;                     // a blast it was put into keeps the cell it is found by: Near has the last word
            at.emplace(key(x,y,z),less.size());
            less.push_back(c);
        }
        if(less.size()>hits.capacity()/2)less.reserve(hits.capacity()*2);        // so that this is done once in as many hits
        hits=std::move(less);
    }
    hits.push_back(hit);
}

RoomWord Accord::Decide(Able own,std::size_t peers,bool hit,double now) noexcept {
    if(word_!=RoomWord::waiting)return word_;
    if(own==Able::no)return word_=RoomWord::off;
    for(const auto& [peer,can]:can_)if(!can){who_=peer;return word_=RoomWord::off;}
    if(hit && since_<0)since_=now;
    if(own==Able::unknown || (can_.size()<peers && !(since_>=0 && now-since_>=kMostAsk)))return word_;
    return word_=RoomWord::on;
}

std::size_t PickToFreeze(const std::vector<TakenRow>& rows) noexcept {
    std::size_t best=kMostTaken;
    for(std::size_t i=0;i<rows.size() && i<kMostTaken;++i) {
        const TakenRow& r=rows[i];
        if(r.moving!=0 || !(r.sinceHit>=kFreezeAfter) || !(r.nearest>=kFreezeBeyond))continue;
        if(best==kMostTaken || r.nearest>rows[best].nearest)best=i;
    }
    return best;
}

std::size_t Deepest(const std::vector<std::uint8_t>& kind,int wide,int deep,int x,int z,double* reach) {
    const std::size_t w=static_cast<std::size_t>(wide),d=static_cast<std::size_t>(deep);
    const std::int64_t most=std::int64_t{100*kUnit}*(100*kUnit);
    // Along its own row, how far the nearest that stands is, squared.
    std::vector<std::int64_t> along(w*d,most);
    for(std::size_t r=0;r<d;++r)for(const bool back:{false,true}) {
        std::int64_t since=-1;
        for(std::size_t n=0;n<w;++n) {
            const std::size_t at=r*w+(back ? w-1-n : n);
            if(kind[at]==1)since=0;
            else if(since>=0)since+=x;
            if(since>=0)along[at]=(std::min)(along[at],since*since);
        }
    }
    std::size_t best=kind.size();std::int64_t far2=-1;
    for(std::size_t r=0;r<d;++r)for(std::size_t c=0;c<w;++c)if(kind[r*w+c]==2) {
        std::int64_t least=most;
        for(std::size_t o=0;o<d && least>far2;++o) {         // nearer than the farthest there is already: not it
            const std::int64_t off=(static_cast<std::int64_t>(o)-static_cast<std::int64_t>(r))*z;
            least=(std::min)(least,along[o*w+c]+off*off);
        }
        if(least>far2){far2=least;best=r*w+c;}
    }
    *reach=std::sqrt(static_cast<double>(far2));
    return best;
}

}  // namespace crew::voxel
