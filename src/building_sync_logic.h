#pragma once
#include "building_sync.h"
#include "wire.h"
#include <algorithm>
#include <limits>
#include <map>
#include <tuple>

namespace crew::buildingnet {
constexpr std::uint32_t kMagic=0x444c5542u,kVersion=1; // BULD
constexpr std::size_t kHeader=32;
enum class Kind : std::uint32_t { request=1, broken, group };
struct Run {
    std::uint64_t data=0;
    std::uint32_t serial=0;
    bool operator==(Run other) const { return data==other.data && serial==other.serial; }
};
struct Change {
    Kind kind=Kind::request;
    Break hit{};
    Group motion{};
};
using Bytes=std::vector<unsigned char>;
using Key=std::tuple<Kind,std::uint32_t,std::uint32_t>;
inline Key Identity(const Change& c) {
    if(c.kind==Kind::broken)return {c.kind,c.hit.record,c.hit.part};
    return {c.kind,c.motion.record,*std::min_element(c.motion.parts.begin(),c.motion.parts.end())};
}
class Journal {
    std::map<Key,std::uint64_t> last_;
    std::map<std::uint64_t,Change> rows_;
    std::uint64_t next_=0;
    void Save(Change c) {
        const auto key=Identity(c);
        auto& last=last_[key];
        if(last)rows_.erase(last);
        last=++next_;
        rows_.emplace(last,std::move(c));
    }
public:
    void Put(Change c) {
        if(c.kind==Kind::group) {
            auto& ids=c.motion.parts;
            ids.erase(std::remove_if(ids.begin(),ids.end(),[&](auto id){
                return last_.count({Kind::broken,c.motion.record,id})!=0;
            }),ids.end());
            if(ids.empty())return;
            std::sort(ids.begin(),ids.end());
            ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
            const auto same=last_.find(Identity(c));
            if(same==last_.end() || rows_.at(same->second).motion.parts!=ids){
                // An impact split a moving cluster. A joining guest must see exactly one
                // owner for each member even between publishing the two resulting poses.
                std::vector<Change> remainders;
                const auto record=c.motion.record;
                auto it=last_.lower_bound({Kind::group,record,0});
                while(it!=last_.end() && std::get<0>(it->first)==Kind::group && std::get<1>(it->first)==record){
                    const auto old=rows_.find(it->second);
                    auto& members=old->second.motion.parts;
                    const auto end=std::remove_if(members.begin(),members.end(),[&](auto id) {
                        return std::binary_search(ids.begin(),ids.end(),id);
                    });
                    if(end==members.end()){++it;continue;}
                    members.erase(end,members.end());
                    if(!members.empty())remainders.push_back(std::move(old->second));
                    rows_.erase(old);it=last_.erase(it);
                }
                for(auto& rest:remainders)Save(std::move(rest));
            }
            Save(std::move(c));
            return;
        }
        const auto record=c.hit.record,id=c.hit.part;
        if(last_.count({Kind::broken,record,id}))return;
        Save(std::move(c));
        // A further impact can remove the lowest ordinal of a moving cluster. Discard
        // its former identity before recording the surviving members for a future join.
        auto it=last_.lower_bound({Kind::group,record,0});
        while(it!=last_.end() && std::get<0>(it->first)==Kind::group && std::get<1>(it->first)==record) {
            const auto old=rows_.find(it->second);
            auto& ids=old->second.motion.parts;
            auto member=std::find(ids.begin(),ids.end(),id);
            if(member==ids.end()){++it;continue;}
            ids.erase(member);
            Change rest=std::move(old->second);
            rows_.erase(old);last_.erase(it);
            if(!rest.motion.parts.empty())Save(std::move(rest));
            break;
        }
    }
    const auto& Rows() const { return rows_; }
};
inline void Put(wire::Writer& w,Vec3 v) { w.F(v.x).F(v.y).F(v.z); }
inline Vec3 Get(wire::Reader& r) { return {r.F(),r.F(),r.F()}; }
inline void Put64(wire::Writer& w,std::uint64_t v) { w.U32(static_cast<std::uint32_t>(v)).U32(static_cast<std::uint32_t>(v>>32)); }
inline std::uint64_t Get64(wire::Reader& r) { const auto lo=r.U32();return lo|(static_cast<std::uint64_t>(r.U32())<<32); }
inline Bytes Encode(Run run,std::uint64_t seq,const Change& c) {
    if(!run.data || !run.serial)return {};
    std::uint32_t count=0;
    if(c.kind==Kind::group) {
        if(c.motion.parts.empty())return {};
        auto top=*std::max_element(c.motion.parts.begin(),c.motion.parts.end());
        if(top>=kMaxParts)return {};
        count=1+top/8;
    }
    Bytes out(kHeader+(c.kind==Kind::request ? 0 : c.kind==Kind::broken ? 60 : 52+count));
    wire::Writer w(out.data(),out.size());
    w.U32(kMagic).U32(kVersion).U32(static_cast<std::uint32_t>(c.kind)).U32(run.serial);
    Put64(w,run.data);Put64(w,seq);
    if(c.kind==Kind::broken) {
        const auto& b=c.hit;
        w.U32(b.record).U32(b.part).U32(b.type).U32(b.flags).U32(b.seed);
        Put(w,b.centre);Put(w,b.direction);Put(w,b.contact);w.F(b.radius);
    } else if(c.kind==Kind::group) {
        const auto& g=c.motion;w.U32(g.record).U32(g.sleeping ? 1 : 0);
        Put(w,g.origin);Put(w,g.centre);Put(w,g.angles);w.F(g.yaw).U32(count);
        for(auto id:g.parts)out[kHeader+52+id/8]|=static_cast<unsigned char>(1u<<(id%8));
    }
    return out;
}
inline bool Decode(const void* p,std::size_t n,Run& run,std::uint64_t& seq,Change& c) {
    if(!p || n<kHeader || n>1024)return false;
    wire::Reader r(p,n);
    if(r.U32()!=kMagic || r.U32()!=kVersion)return false;
    c=Change{};c.kind=static_cast<Kind>(r.U32());run.serial=r.U32();run.data=Get64(r);seq=Get64(r);
    if(!run.data || !run.serial)return false;
    if(c.kind==Kind::request)return n==kHeader;
    if(!seq)return false;
    if(c.kind==Kind::broken) {
        auto& b=c.hit;b.record=r.U32();b.part=r.U32();b.type=r.U32();b.flags=r.U32();b.seed=r.U32();
        b.centre=Get(r);b.direction=Get(r);b.contact=Get(r);b.radius=r.F();
        return b.part<=kFoundation && b.flags<=0xffff && b.radius>=0 && r.Ok() && r.Used()==n;
    }
    if(c.kind!=Kind::group)return false;
    auto& g=c.motion;g.record=r.U32();
    const auto sleeping=r.U32();g.sleeping=sleeping!=0;
    g.origin=Get(r);g.centre=Get(r);g.angles=Get(r);g.yaw=r.F();
    const auto count=r.U32();
    if(!r.Ok() || sleeping>1 || !count || count>kMaxParts/8 || r.Used()+count!=n)return false;
    const auto* mask=static_cast<const unsigned char*>(p)+r.Used();
    if(!mask[count-1])return false;
    for(std::uint32_t bit=0;bit<count*8;++bit)if(mask[bit/8]&(1u<<(bit%8)))g.parts.push_back(bit);
    return true;
}
} // namespace crew::buildingnet
