// Retain only the previous world-space position of an armed round whose
// lane touches an unresident tile. The movement has already been through
// EDF's own swept map, object, shield and fuse tests before we see it.
#pragma once
#include "streamworld_logic.h"
#include <unordered_map>

namespace crew::streamworld::impact {

// One native segment is linear. Its clearance is linear too until it
// crosses an X edge, a Z edge or a B-C diagonal. March all three sets
// of lines, including narrow crests and transitions at a negative seam.
struct Axis {
    double next=2.,step=0.;
    Axis(double a,double d) noexcept {
        if(d==0.)return;
        const double edge=d>0. ? std::floor(a/kCell)+1. : std::ceil(a/kCell)-1.;
        next=(edge*kCell-a)/d;
        step=kCell/std::abs(d);
    }
    void Cross(double t) noexcept {if(next<=t)next+=step;}
};
template<class Resident>
Impact Crossed(const GroundState& ground,const Window& w,const double* p,const double* q,Resident resident,
               bool includeExterior=false) {
    const double dx=q[0]-p[0],dy=q[1]-p[1],dz=q[2]-p[2];
    if(!std::isfinite(dx+dy+dz) || (dx==0. && dy==0. && dz==0.) ||
       std::abs(dx)>2.*w.half || std::abs(dz)>2.*w.half ||
       !(std::abs(p[0])<1.e9 && std::abs(p[2])<1.e9 && std::abs(q[0])<1.e9 && std::abs(q[2])<1.e9))return {};
    const auto* land=ground.BaseTerrain().get();
    Axis x(p[0],dx),z(p[2],dz),fold(p[0]+p[2],dx+dz);
    double begin=0.,cx=INFINITY,cz=INFINITY;
    double a=0.,b=0.,c=0.,d=0.;
    BlockKey last{};
    bool have=false,check=false;
    for(;;) {
        const double end=(std::min)({1.,x.next,z.next,fold.next});
        const double middle=.5*(begin+end),mx=p[0]+middle*dx,mz=p[2]+middle*dz;
        const auto key=BlockOf(mx,mz);
        if(!have || key!=last) {
            last=key;have=true;
            check=(includeExterior || InWindow(w,key)) && !resident(key);
        }
        if(check && end>begin) {
            const double x0=std::floor(mx/kCell)*kCell,z0=std::floor(mz/kCell)*kCell;
            if(x0!=cx || z0!=cz) {
                cx=x0;cz=z0;
                const double lift=w.origin.y+ground.BlockLift(key);
                const auto sample=[&](double wx,double wz) {
                    const double base=land ? land->Deck(wx,wz) : ground.Base(wx,wz);
                    return StoredLocal(QuantizeNear(base-ground.Dig(wx,wz)-lift))+lift;
                };
                a=sample(cx,cz);b=sample(cx+kCell,cz);c=sample(cx,cz+kCell);d=sample(cx+kCell,cz+kCell);
            }
            const auto gap=[&](double t) {
                const double fx=std::clamp(((p[0]-cx)+dx*t)/kCell,0.,1.);
                const double fz=std::clamp(((p[2]-cz)+dz*t)/kCell,0.,1.);
                return p[1]+dy*t-FoldHeight(a,b,c,d,fx,fz);
            };
            const double high=gap(begin),low=gap(end);
            if(high>=0. && low<=0. && high>low) {
                const double t=begin+(end-begin)*(high/(high-low));
                const double wx=p[0]+dx*t,wz=p[2]+dz*t;
                if((land && land->Native(wx,wz)) || resident(BlockOf(wx,wz)))return {};
                return {true,t,wx,p[1]+dy*t,wz};
            }
        }
        if(end>=1.)break;
        x.Cross(end);z.Cross(end);fold.Cross(end);begin=end;
    }
    return {};
}

// The centre can miss a resident tile even though part of the blast
// reaches units on it. Use the true disc, including corner tangencies.
template<class Blocks>
bool TouchesLive(const FarShell& shot,const Blocks& blocks) noexcept {
    if(!(shot.radius>0.) || !std::isfinite(shot.radius+shot.x+shot.z))return false;
    const double r2=shot.radius*shot.radius;
    for(const auto& block:blocks)if(block.live) {
        const double x=shot.x-BlockOriginX(block.at),z=shot.z-BlockOriginZ(block.at);
        const double dx=std::clamp(x,0.,kBlock)-x,dz=std::clamp(z,0.,kBlock)-z;
        if(dx*dx+dz*dz<=r2)return true;
    }
    return false;
}

// An actual stock area dispatch (including timer expiry) may reach
// ground that has not been built yet. Use BuildBlock's exact deck,
// local lift and quantized vertices and the same sphere inequality as
// ReachesPool. The caller owns one event, not one per touched block.
template<class Resident>
bool ReachesCold(const GroundState& ed,double datum,double x,double y,double z,double radius,Resident resident) {
    if(!(radius>0. && radius<=kMaxEditRadius && std::abs(x)<1.e9 && std::abs(z)<1.e9) ||
       !std::isfinite(y+datum))return false;
    const auto* land=ed.BaseTerrain().get();
    const auto first=BlockOf(x-radius,z-radius),last=BlockOf(x+radius,z+radius);
    for(int col=first.x;col<=last.x;++col)for(int row=first.z;row<=last.z;++row) {
        const BlockKey key{col,row};
        if(resident(key))continue;
        const double ox=BlockOriginX(key),oz=BlockOriginZ(key);
        const int i0=(std::max)(0,int(std::ceil((x-radius-ox)/kCell)));
        const int i1=(std::min)(kCells,int(std::floor((x+radius-ox)/kCell)));
        const int j0=(std::max)(0,int(std::ceil((z-radius-oz)/kCell)));
        const int j1=(std::min)(kCells,int(std::floor((z+radius-oz)/kCell)));
        if(i0>i1 || j0>j1)continue;
        const double lift=ed.BlockLift(key);
        for(int j=j0;j<=j1;++j) {
            const double wz=oz+j*kCell,dz=z-wz,left=radius*radius-dz*dz;
            for(int i=i0;i<=i1;++i) {
                const double wx=ox+i*kCell,dx=x-wx;
                if(dx*dx>=left || (land && land->Native(wx,wz)))continue;
                const double deck=land ? land->Deck(wx,wz) : ed.Base(wx,wz);
                const auto q=QuantizeNear(deck-ed.Dig(wx,wz)-(datum+lift));
                const double dy=y-datum-double(static_cast<float>(kBodyY+lift))-double(Dequantize(q));
                if(dy*dy+dx*dx<=left)return true;
            }
        }
    }
    return false;
}

// Each loan holds only a weak control block. An address alone never
// identifies a projectile. Drop the trace when it disappears from the
// current list, including rounds which hit a real object and expired.
template<class Identity>
class Flights {
    struct Flight {
        Identity owner;
        double at[3]{};
        std::uint64_t pass=0;
        std::uint32_t age=0;
        bool taken=false,deferred=false;
    };
    std::unordered_map<const void*,Flight> records;
    std::uint64_t pass=0;
    unsigned scene=0;
public:
    void Clear() noexcept {records.clear();pass=0;}
    void Begin(unsigned map) noexcept {
        if(scene!=map){Clear();scene=map;}
        ++pass;
    }
    void End() noexcept {
        for(auto i=records.begin();i!=records.end();) {
            if(i->second.pass!=pass)i=records.erase(i);
            else ++i;
        }
    }
    std::size_t Size() const noexcept {return records.size();}
    template<class Capture,class Test>
    bool Observe(const void* object,std::uint32_t age,const double* at,bool watch,const Origin& origin,
                 const float* tail,bool deferred,Capture hold,Test test) {
        if(!watch && records.empty())return false;
        // 0x234B35 can advance +B80 without querying a collision.
        // While that happens +BB0 remains the actual next cast start.
        // At 0x235E64 a completed step replaces it with the new head.
        // Project the saved origin through the native float conversion
        // before comparing. Never splice a changed seed into a sweep.
        const auto matches=[&](const double* p) noexcept {
            return tail && static_cast<float>(p[0]-origin.x)==tail[0] &&
                   static_cast<float>(p[1]-origin.y)==tail[1] && static_cast<float>(p[2]-origin.z)==tail[2];
        };
        auto it=records.find(object);
        if(it!=records.end()) {
            Flight& f=it->second;
            if(!f.owner.Is(object) || age<f.age) {
                records.erase(it);it=records.end();
            } else {
                if(f.pass==pass)return f.taken;
                f.pass=pass;
                if(f.taken)return true;
                const bool next=age==f.age+1u;
                if(deferred) {
                    if((next || age==f.age) && matches(f.at)) {
                        f.at[0]=origin.x+tail[0];f.at[1]=origin.y+tail[1];f.at[2]=origin.z+tail[2];
                        f.age=age;f.deferred=true;return false;
                    }
                    records.erase(it);return false;
                }
                // A deferred range is valid only with every intervening
                // age observed on this identity and its last query done.
                if(f.deferred) {
                    if(!next || !matches(at)){records.erase(it);return false;}
                    f.at[0]=origin.x+static_cast<float>(f.at[0]-origin.x);
                    f.at[1]=origin.y+static_cast<float>(f.at[1]-origin.y);
                    f.at[2]=origin.z+static_cast<float>(f.at[2]-origin.z);
                }
                if(next && test(f.at,at,f.deferred)){f.taken=true;return true;}
                if(!watch){records.erase(it);return false;}
            }
        }
        if(it==records.end()) {
            // Only the original age-zero spawn can seed an observed
            // pending cast without a previous confirmed identity.
            if(!watch || (deferred && (age!=0 || !matches(at))))return false;
            auto ref=hold(object);
            if(!ref)return false;
            it=records.try_emplace(object).first;
            it->second.owner=std::move(ref);
        }
        auto& f=it->second;
        std::memcpy(f.at,at,sizeof f.at);
        f.age=age;f.pass=pass;f.deferred=deferred;
        return false;
    }
};
}  // namespace crew::streamworld::impact
