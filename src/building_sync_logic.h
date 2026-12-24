#pragma once
#include "building_sync.h"
#include "wire.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>

namespace crew::buildingnet {
// v2 (room protocol 45): a group's motion (velocity, spin, acceleration, clearance), the pushed effect and shatter
// messages. v3 (room protocol 64): the building as a u64 id the room shares (building_structure_runtime.h BuildingId: a
// map record + 1, or 2^63 | a streamed prop's id), not this machine's record. An older build is kept out of the room by the
// room protocol; this one refuses its v1 / v2 messages.
constexpr std::uint32_t kMagic=0x444c5542u,kVersion=3; // BULD
constexpr std::size_t kHeader=32,kBrokenBody=64,kGroupBody=96,kShatterBody=kGroupBody+4,kEffectBody=48;
// request / broken / group: the host's journal (a guest pulls it after its last sequence). effect / shatter: pushed by
// the host as they happen, sequence 0, never in the journal (a guest that joins later does not replay them).
enum class Kind : std::uint32_t { request=1, broken, group, effect, shatter };
constexpr bool Pushed(Kind k) { return k==Kind::effect || k==Kind::shatter; }
struct Run {
    std::uint64_t data=0;
    std::uint32_t serial=0;
    bool operator==(Run other) const { return data==other.data && serial==other.serial; }
};
// The structs' `record` is this machine's (the runtime's): the wire carries `building` instead, the room's id of it
// (the sender fills it in, the receiver maps it back; Decode leaves the records 0).
struct Change {
    Kind kind=Kind::request;
    std::uint64_t building=0;
    Break hit{};
    Group motion{};      // group, shatter
    Fx effect{};
    std::uint32_t seed=0; // shatter
};
// The room's origin moved (origin_shift.h): the positions of the kind it is.
inline void MoveChange(Change& c,const float* off) noexcept {
    const Vec3 d{off[0],off[1],off[2]};
    switch(c.kind) {
    case Kind::broken: c.hit.centre=c.hit.centre+d;c.hit.contact=c.hit.contact+d;break;
    case Kind::group: case Kind::shatter: c.motion.origin=c.motion.origin+d;c.motion.centre=c.motion.centre+d;break;
    case Kind::effect: c.effect.pos=c.effect.pos+d;c.effect.ground+=d.y;break;
    case Kind::request: break;
    }
}
using Bytes=std::vector<unsigned char>;
using Key=std::tuple<Kind,std::uint64_t,std::uint32_t>;
inline Key Identity(const Change& c) {
    if(c.kind==Kind::broken)return {c.kind,c.building,c.hit.part};
    return {c.kind,c.building,*std::min_element(c.motion.parts.begin(),c.motion.parts.end())};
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
        if(c.kind!=Kind::broken && c.kind!=Kind::group)return;   // effects and shatters are pushed, never kept
        if(c.kind==Kind::group) {
            auto& ids=c.motion.parts;
            ids.erase(std::remove_if(ids.begin(),ids.end(),[&](auto id){
                return last_.count({Kind::broken,c.building,id})!=0;
            }),ids.end());
            if(ids.empty())return;
            std::sort(ids.begin(),ids.end());
            ids.erase(std::unique(ids.begin(),ids.end()),ids.end());
            const auto same=last_.find(Identity(c));
            if(same==last_.end() || rows_.at(same->second).motion.parts!=ids){
                // An impact split a moving cluster. A joining guest must see exactly one
                // owner for each member even between publishing the two resulting poses.
                std::vector<Change> remainders;
                const auto record=c.building;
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
        const std::uint64_t record=c.building;
        const auto id=c.hit.part;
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
    void MoveOrigin(const float* off) noexcept { for(auto& row:rows_)MoveChange(row.second,off); }
};
inline void Put(wire::Writer& w,Vec3 v) { w.F(v.x).F(v.y).F(v.z); }
inline Vec3 Get(wire::Reader& r) { return {r.F(),r.F(),r.F()}; }
inline void Put64(wire::Writer& w,std::uint64_t v) { w.U32(static_cast<std::uint32_t>(v)).U32(static_cast<std::uint32_t>(v>>32)); }
inline std::uint64_t Get64(wire::Reader& r) { const auto lo=r.U32();return lo|(static_cast<std::uint64_t>(r.U32())<<32); }
inline void PutGroup(wire::Writer& w,std::uint64_t building,const Group& g,std::uint32_t count) {
    Put64(w,building);w.U32(g.sleeping ? 1 : 0);
    Put(w,g.origin);Put(w,g.centre);Put(w,g.angles);w.F(g.yaw);
    Put(w,g.velocity);Put(w,g.spin);Put(w,g.accel);w.F(g.clearance).U32(count);
}
inline Bytes Encode(Run run,std::uint64_t seq,const Change& c) {
    if(!run.data || !run.serial || Pushed(c.kind)!=(seq==0 && c.kind!=Kind::request))return {};
    if(c.kind!=Kind::request && !c.building)return {};
    std::uint32_t count=0;
    const bool posed=c.kind==Kind::group || c.kind==Kind::shatter;
    if(posed) {
        if(c.motion.parts.empty())return {};
        auto top=*std::max_element(c.motion.parts.begin(),c.motion.parts.end());
        if(top>=kMaxParts)return {};
        count=1+top/8;
    }
    std::size_t body=0;
    switch(c.kind) {
    case Kind::request: break;
    case Kind::broken: body=kBrokenBody; break;
    case Kind::group: body=kGroupBody+count; break;
    case Kind::shatter: body=kShatterBody+count; break;
    case Kind::effect: body=kEffectBody; break;
    default: return {};
    }
    Bytes out(kHeader+body);
    wire::Writer w(out.data(),out.size());
    w.U32(kMagic).U32(kVersion).U32(static_cast<std::uint32_t>(c.kind)).U32(run.serial);
    Put64(w,run.data);Put64(w,seq);
    if(c.kind==Kind::broken) {
        const auto& b=c.hit;
        Put64(w,c.building);w.U32(b.part).U32(b.type).U32(b.flags).U32(b.seed);
        Put(w,b.centre);Put(w,b.direction);Put(w,b.contact);w.F(b.radius);
    } else if(posed) {
        if(c.kind==Kind::shatter)w.U32(c.seed);
        PutGroup(w,c.building,c.motion,count);
        const std::size_t mask=kHeader+(c.kind==Kind::shatter ? kShatterBody : kGroupBody);
        for(auto id:c.motion.parts)out[mask+id/8]|=static_cast<unsigned char>(1u<<(id%8));
    } else if(c.kind==Kind::effect) {
        const auto& f=c.effect;
        Put64(w,c.building);w.U32(f.kind);Put(w,f.pos);w.F(f.ground).F(f.weight).F(f.footX).F(f.footZ).F(f.speed).F(f.yaw);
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
    if(Pushed(c.kind)!=(seq==0))return false;   // the journal's rows are numbered, the pushed messages are not
    if(c.kind==Kind::broken) {
        auto& b=c.hit;c.building=Get64(r);b.part=r.U32();b.type=r.U32();b.flags=r.U32();b.seed=r.U32();
        b.centre=Get(r);b.direction=Get(r);b.contact=Get(r);b.radius=r.F();
        return c.building && b.part<=kFoundation && b.flags<=0xffff && b.radius>=0 && r.Ok() && r.Used()==n;
    }
    if(c.kind==Kind::effect) {
        auto& f=c.effect;c.building=Get64(r);f.kind=r.U32();f.pos=Get(r);
        f.ground=r.F();f.weight=r.F();f.footX=r.F();f.footZ=r.F();f.speed=r.F();f.yaw=r.F();
        return c.building && r.Ok() && r.Used()==n && f.kind<=3 && buildingmotion::Finite(f.pos) && f.weight>=0 && f.footX>=0 &&
               f.footZ>=0 && f.speed>=0 && std::isfinite(f.ground+f.weight+f.footX+f.footZ+f.speed+f.yaw);
    }
    if(c.kind!=Kind::group && c.kind!=Kind::shatter)return false;
    if(c.kind==Kind::shatter)c.seed=r.U32();
    auto& g=c.motion;c.building=Get64(r);
    const auto sleeping=r.U32();g.sleeping=sleeping!=0;
    g.origin=Get(r);g.centre=Get(r);g.angles=Get(r);g.yaw=r.F();
    g.velocity=Get(r);g.spin=Get(r);g.accel=Get(r);g.clearance=r.F();
    const auto count=r.U32();
    if(!r.Ok() || !c.building || sleeping>1 || !count || count>kMaxParts/8 || r.Used()+count!=n)return false;
    using buildingmotion::Finite;
    if(!Finite(g.origin) || !Finite(g.centre) || !Finite(g.angles) || !std::isfinite(g.yaw) || !Finite(g.velocity) ||
       !Finite(g.spin) || !Finite(g.accel) || !std::isfinite(g.clearance) || g.clearance<0)return false;
    const auto* mask=static_cast<const unsigned char*>(p)+r.Used();
    if(!mask[count-1])return false;
    for(std::uint32_t bit=0;bit<count*8;++bit)if(mask[bit/8]&(1u<<(bit%8)))g.parts.push_back(bit);
    return true;
}

// ---- A guest's pose of a group between the host's samples (pulled about every 6 of its steps) ----
// Each sample is extrapolated from when it arrived (at most kExtrapolate s: past that the group waits where its
// motion took it; never below the floor the host measured under it), and the pose the guest showed when it arrived
// eases into it over kBlend s instead of jumping.
constexpr float kExtrapolate=0.15f,kBlend=0.12f,kSnapDistance=8.f;
struct Pose { Vec3 centre{},angles{}; };
inline Pose Predict(const Group& s,float age) {
    Pose out{s.centre,s.angles};
    if(s.sleeping || !(age>0))return out;
    const float t=(std::min)(age,kExtrapolate);
    out.centre=s.centre+s.velocity*t+s.accel*(0.5f*t*t);
    out.angles=s.angles+s.spin*t;
    // A falling group stops at the floor (its lowest point dropping `clearance` reaches it); it never sinks into it.
    out.centre.y=(std::max)(out.centre.y,s.centre.y-s.clearance);
    if(!buildingmotion::Finite(out.centre) || !buildingmotion::Finite(out.angles))return {s.centre,s.angles};
    return out;
}
inline float AngleGap(float a,float b) {
    constexpr float kTau=6.283185307f;
    const float d=std::remainder(a-b,kTau);
    return std::isfinite(d) ? d : 0.f;
}
inline Vec3 AngleGap(Vec3 a,Vec3 b) { return {AngleGap(a.x,b.x),AngleGap(a.y,b.y),AngleGap(a.z,b.z)}; }
// What the guest showed when the sample arrived, as an offset from the sample (zero: start at the sample).
struct Track {
    Group sample;
    Vec3 errCentre{},errAngles{};
};
inline Track Arrive(const Group& sample,const Pose* shown) {
    Track t{sample,{},{}};
    if(!shown)return t;
    const Vec3 d=shown->centre-sample.centre;
    if(!buildingmotion::Finite(d) || buildingmotion::Dot(d,d)>kSnapDistance*kSnapDistance)return t;
    t.errCentre=d;t.errAngles=AngleGap(shown->angles,sample.angles);
    return t;
}
inline Pose Follow(const Track& t,float age) {
    Pose p=Predict(t.sample,age);
    const float keep=age>0 ? (std::max)(0.f,1.f-age/kBlend) : 1.f;
    p.centre=p.centre+t.errCentre*keep;
    p.angles=p.angles+t.errAngles*keep;
    // The eased offset never takes the group below its floor either.
    p.centre.y=(std::max)(p.centre.y,t.sample.centre.y-t.sample.clearance);
    return p;
}
inline bool Settled(const Track& t,float age) { return t.sample.sleeping && age>=kBlend; }
} // namespace crew::buildingnet
