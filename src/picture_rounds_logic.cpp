#include "picture_rounds_logic.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace crew::picture::rounds {
namespace {
static_assert(sizeof(Point)==12);
template<class T> T Read(const Byte* address) noexcept {
    T value;
    std::memcpy(&value,address,sizeof(value));
    return value;
}
bool Finite(const Point& p) noexcept {
    return std::isfinite(p.xyz[0]) && std::isfinite(p.xyz[1]) && std::isfinite(p.xyz[2]);
}
Point Before(const Point& old,const Point& now,const Clock& a,const Clock& b,float steps) noexcept {
    Point result{};
    for(unsigned i=0;i<3;++i) {
        const double previous=double(old.xyz[i])+(a.origin[i]-b.origin[i]);
        result.xyz[i]=float(now.xyz[i]+(previous-now.xyz[i])/steps);
    }
    return result;
}
float Distance(const Point& a,const Point& b) noexcept {
    const float x=a.xyz[0]-b.xyz[0],y=a.xyz[1]-b.xyz[1],z=a.xyz[2]-b.xyz[2];
    return std::sqrt(x*x+y*y+z*z);
}
void PositionAt(Byte* out,const Point& a,const Point& b,float alpha) noexcept {
    Point v=b;
    if(!alpha)v=a;
    else if(alpha<1.f)for(unsigned i=0;i<3;++i)v.xyz[i]=a.xyz[i]+alpha*(b.xyz[i]-a.xyz[i]);
    std::memcpy(out,&v,sizeof(v));
}
// The native strip consumer writes colour bytes. Audit only the three
// position components, including every unmodified point between the ends.
std::uint64_t Seal(const Byte* points,unsigned n) noexcept {
    std::uint64_t h=14695981039346656037ull;
    for(unsigned i=0;i<n;++i)for(unsigned j=0;j<sizeof(Point);++j) {
        h^=points[i*kPointBytes+j];h*=1099511628211ull;
    }
    return h;
}
// Capture only proven inputs, not the controller, weak-this, native
// bookkeeping, or the live ring. The render context holds any material
// references it takes itself. No reference is copied between windows.
void FieldsOf(Byte* dst,const Byte* object,const Kind& k) noexcept {
    const Layout f=Fields(k.route);
    auto keep=[&](unsigned at,unsigned size) noexcept {
        std::memcpy(dst+(at-f.first),object+at,size);
    };
    auto material=[&](unsigned at) noexcept {keep(at,32);keep(at+0x30,24);};
    keep(k.receiver,8);
    switch(k.route) {
    case Route::Cannon:
        keep(0xB70,4);keep(0xB80,16);material(0xF10);keep(0xFC0,36);break;
    case Route::Homing:
        keep(0xC34,1);material(0xF00);keep(0x1140,48);break;
    case Route::Rocket:
        keep(0xB80,16);keep(0xC34,1);keep(0xF04,12);material(0xF18);keep(0x1340,16);break;
    case Route::Spear:
    case Route::Needle:
        keep(0xB70,4);keep(0xB80,16);material(0xF00);keep(f.position-0x30,68);break;
    case Route::Solid:
        keep(0x60,64);keep(0xB80,16);material(0xF08);keep(0xF60,4);keep(0xF98,4);
        material(0xFA0);keep(0x1010,4);break;
    case Route::Solid2:
        keep(0x60,64);keep(0xB80,16);material(0xF00);keep(0xF60,4);
        material(0xF90);keep(0x1000,4);break;
    case Route::Pulse:
        keep(0x60,64);keep(0xB80,16);keep(0xF08,4);material(0xF10);keep(0xF70,4);
        material(0xFA0);keep(0x1010,4);break;
    default:break;
    }
    for(const auto base:f.strips)if(base) {
        keep(base+0x0C,4);keep(base+0xC0,2);keep(base+0x118,1);keep(base+0x140,8);
        keep(base+0x168,8);material(base+0x170);
    }
}
constexpr bool ValidKinds() noexcept {
    for(const auto& k:kinds)if(k.Supported()) {
        const auto f=Fields(k.route);
        if(!f.first || (f.first&15) || (k.extent&15) || k.receiver<f.first ||
           f.position+16>k.extent || (f.visibleHead && f.position<f.first) ||
           (f.endpoint && (f.endpoint<f.first || f.endpoint+16>k.extent)))return false;
        for(const auto off:f.strips)if(off && (off<f.first || off+0x1B8>k.extent))return false;
    }
    return true;
}
static_assert(ValidKinds());
}

unsigned MovingEnd(unsigned count,bool newestFirst,unsigned distance) noexcept {
    if(distance>=count)return count;
    return newestFirst ? distance : count-1-distance;
}
void PlaceEnd(Byte* point,const Point& kept,const Point& delta,float weight) noexcept {
    Point result=kept;
    if(weight!=0.f)for(unsigned i=0;i<3;++i)result.xyz[i]+=weight*delta.xyz[i];
    std::memcpy(point,&result,sizeof(result));
}
const Frame::Position* Frame::History::Find(const Position& p) const noexcept {
    const int at=lookup.Find(p.key);
    if(at<0)return nullptr;
    const auto& v=rows[static_cast<std::size_t>(at)];
    return v.type==p.type ? &v : nullptr;
}
void Frame::Forget(History& h) noexcept {
    if(drop_)for(const auto& row:h.rows)drop_(row.key.b);
    h.lookup.Clear();h.rows.clear();h.clock={};
}
void Frame::Reset() noexcept {
    projected_=false;epoch_=0;
    rows_.clear();storage_.clear();bindings_.Clear();
    Forget(previous_);Forget(current_);
}
void Frame::Rotate(const Clock& time,std::size_t count) {
    advance_=!current_.clock.epoch || time.fresh || time.step!=current_.clock.step;
    if(advance_) {
        std::swap(previous_,current_);
        Forget(current_);
        current_.clock=time;
        current_.rows.reserve(count);current_.lookup.Reserve(count);
    }
    if(time.cut || previous_.clock.step>=time.step || time.step-previous_.clock.step>4)
        Forget(previous_);
}
void Frame::Match(Position& p,Bound& b,const Clock& time) {
    // A new identity appearing in a repeated window has no predecessor.
    // Same-step rebindings never overwrite the history of the last step.
    const bool observed=advance_ || current_.Find(p);
    if(!advance_)++counts_.probes;
    const Position* old=observed && previous_.clock.epoch ? previous_.Find(p):nullptr;
    ++counts_.probes;
    if(old) {
        const float gap=float(time.step-previous_.clock.step);
        b.previous=Before(old->pos,p.pos,previous_.clock,time,gap);
        b.other=Before(old->end,p.end,previous_.clock,time,gap);
        const float distance=Distance(b.previous,p.pos);
        const float other=b.kind->route==Route::Cannon ? Distance(b.other,p.end) : 0.f;
        const float speed=(std::max)(distance,other);
        if(!std::isfinite(distance) || !std::isfinite(other) || speed>(std::max)(60.f,old->speed*3.f))
            ++counts_.jumped;
        else {
            p.speed=speed;b.moved=true;
            ++counts_.moved;++counts_.matched;
        }
    }
    if(advance_) {
        current_.lookup.Set(p.key,static_cast<int>(current_.rows.size()));
        current_.rows.push_back(p);
        if(hold_)hold_(p.key.b);
    }
}
bool Frame::Append(const Input& source,const Clock& time,Readable read,bool audit) {
    const auto* k=source.kind;
    if(!k || !k->Supported()) {++counts_.excluded;return true;}
    const auto* obj=source.object;
    if(!source.control || !obj || source.bytes<k->extent || !read(obj,k->extent)) {
        ++counts_.invalid;return false;
    }
    const Layout f=Fields(k->route);
    const auto* receiver=obj+k->receiver;
    ++counts_.probes;
    if(bindings_.Find(receiver)>=0){++counts_.invalid;return false;}
    Position p{{obj,source.control},k->type,Read<Point>(obj+f.position)};
    if(f.endpoint)p.end=Read<Point>(obj+f.endpoint);
    if(!Finite(p.pos) || !Finite(p.end)){++counts_.invalid;return false;}

    Bound b{};
    b.kind=k;b.pos=p.pos;b.end=p.end;
    const auto start=storage_.size();
    b.begin=start;
    storage_.resize(start+k->extent-f.first);
    FieldsOf(At(start),obj,*k);
    const unsigned strips=unsigned(f.strips[0]!=0)+unsigned(f.strips[1]!=0);
    const unsigned samples=counts_.sampled;
    counts_.strips+=strips;
    // One receiver can own a pair of strips and a cap. If either live
    // descriptor is invalid, leave that *entire receiver* with the game.
    // Nothing from the rejected body or its first strip may be published.
    const auto omit=[&]() {
        storage_.resize(start);counts_.sampled=samples;
        counts_.skipped+=strips;
        return true;
    };
    for(unsigned j=0;j<strips;++j) {
        const auto* base=obj+f.strips[j];
        const auto n=Read<std::uint64_t>(base+0x168);
        if(!n)continue;
        const auto* points=Read<const Byte*>(base+0x158);
        const auto capacity=Read<std::uint64_t>(base+0x160);
        if(!points || n>capacity || n>kMaxPoints || !read(points,std::size_t(n)*kPointBytes))
            return omit();
        auto& s=b.strips[j];s.begin=storage_.size();s.count=static_cast<unsigned>(n);
        const std::size_t bytes=std::size_t(n)*kPointBytes;
        storage_.resize(s.begin+bytes);
        std::memcpy(At(s.begin),points,bytes);
        if(audit && counts_.sampled<32) {
            s.checked=true;s.seal=Seal(points,s.count);++counts_.sampled;
        }
        for(unsigned i=0;i<2 && i<s.count;++i) {
            s.kept[i]=Read<Point>(points+MovingEnd(s.count,false,i)*kPointBytes);
            if(!Finite(s.kept[i]))return omit();
        }
    }
    Match(p,b,time);
    bindings_.Set(receiver,static_cast<int>(rows_.size()));
    rows_.push_back(b);
    return true;
}
bool Frame::Bind(const Clock& time,const Input* items,std::size_t n,Readable read,bool audit) noexcept {
    counts_={};
    if(epoch_ || !time.epoch || (n && !items) || n>kObjects || !read ||
       (hold_==nullptr)!=(drop_==nullptr) || (!time.fresh && current_.clock.epoch &&
       current_.clock.step!=time.step)) {
        ++counts_.failed;
        return false;
    }
    for(const auto d:time.origin)if(!std::isfinite(d)){++counts_.failed;return false;}
    try {
        const auto need=storage_.size();
        storage_.clear();rows_.clear();bindings_.Clear();
        if(need)storage_.reserve(need+need/4);
        rows_.reserve(n+n/4);bindings_.Reserve(n);
        Rotate(time,n);
        counts_.seen=static_cast<unsigned>(n);
        for(std::size_t i=0;i<n;++i) {
            if(!Append(items[i],time,read,audit)) {
                ++counts_.failed;Reset();return false;
            }
        }
        // Pointer fields are populated only now. During capture this
        // arena can reallocate many times, even in its first bound row.
        if(!storage_.empty() && (reinterpret_cast<std::uintptr_t>(storage_.data())&15)) {
            ++counts_.failed;Reset();return false;
        }
        for(auto& b:rows_) {
            const auto f=Fields(b.kind->route);
            for(unsigned j=0;j<2 && f.strips[j];++j) {
                const auto& s=b.strips[j];
                Byte* target=s.count ? At(s.begin):nullptr;
                std::memcpy(Field(b,f.strips[j]+0x158),&target,sizeof(target));
            }
        }
        epoch_=time.epoch;return true;
    } catch(const std::bad_alloc&) {
        ++counts_.failed;
    } catch(const std::length_error&) {
        ++counts_.failed;
    }
    Reset();return false;
}
void Frame::Apply(const Bound& b,float alpha) noexcept {
    if(!b.moved)return;
    const auto f=Fields(b.kind->route);
    if(f.visibleHead)PositionAt(Field(b,f.position),b.previous,b.pos,alpha);
    if(f.endpoint)PositionAt(Field(b,f.endpoint),b.other,b.end,alpha);
    Point delta{};
    for(unsigned i=0;i<3;++i)delta.xyz[i]=(alpha-1.f)*(b.pos.xyz[i]-b.previous.xyz[i]);
    for(const auto& s:b.strips)for(unsigned i=0;i<2 && i<s.count;++i) {
        const auto index=MovingEnd(s.count,false,i);
        PlaceEnd(At(s.begin)+index*kPointBytes,s.kept[i],delta,alpha==1.f?0.f:i ? .5f : 1.f);
    }
}
bool Frame::Draw(std::uint32_t epoch,float alpha) noexcept {
    if(!epoch || epoch!=epoch_ || !std::isfinite(alpha) || alpha<0.f || alpha>1.f)return false;
    for(const auto& b:rows_)Apply(b,alpha);
    projected_=true;return true;
}
Byte* Frame::Shadow(std::uint32_t epoch,const void* receiver,unsigned draw) noexcept {
    if(!epoch || epoch!=epoch_ || !projected_)return nullptr;
    const auto found=bindings_.Find(receiver);
    if(found<0)return nullptr;
    const auto& b=rows_[static_cast<std::size_t>(found)];
    return b.kind->draw==draw ? Field(b,b.kind->receiver) : nullptr;
}
void Frame::Restore(std::uint32_t epoch) noexcept {
    if(!epoch_)return;
    if(epoch_!=epoch)++counts_.wrong;
    for(const auto& b:rows_) {
        Apply(b,1.f);
        for(const auto& s:b.strips)if(s.checked && s.seal!=Seal(At(s.begin),s.count))++counts_.wrong;
    }
    epoch_=0;projected_=false;bindings_.Clear();
}
} // namespace crew::picture::rounds
