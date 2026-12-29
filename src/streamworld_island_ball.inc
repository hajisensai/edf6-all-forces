// The 0x23238F recorder receives a pointer to the actual 0x70-byte
// shape contact, including the 32-bit generation at +0x48. Copy its
// values, never the collector or its pointers. After Step, validate all
// generations again and dispatch only 0x11A8A90 on a local collector.
namespace sphere {
using Hit=sw::route::Hit;
using Shot=Flight::Sphere;

bool Compatible() noexcept {
    struct Code {unsigned first,end;std::uint64_t digest;};
    constexpr Code code[]={
        {0x231720,0x231839,0x5124E22565D3BCF3ull},
        {0x11A8A90,0x11A8E37,0x7280951B6AC02AD2ull},
        {0x11A8F8C,0x11A8FD2,0x6511CCE72EBD6219ull},
        {0xEA57B0,0xEA5C52,0xC651ABB8EA13879Cull},
        {0xE5B570,0xE5B762,0x8240E03E386B2B0Bull},
        {0xE10120,0xE1019F,0xDFEA3BC464BD4B11ull},
        {0x232350,0x23238F,0x8709C7207CA19874ull},
        {0x11A6670,0x11A66AA,0x3BBB4B2756332127ull},
    };
    for(const auto& part:code) {
        if(!Readable(image+part.first,part.end-part.first))return false;
        std::uint64_t h=0xcbf29ce484222325ull;
        for(unsigned i=part.first;i<part.end;++i)h=(h^image[i])*1099511628211ull;
        if(h!=part.digest && !Patched(part.first,part.end,part.digest)){Log("SWBALL unsupported code=0x%X",part.first);return false;}
    }
    return true;
}
struct Counts {
    bool enabled=false;
    unsigned recorded=0,invalid=0,expired=0,errors=0,matched=0,wrong=0,through=0,foreign=0,multi=0;
    double elapsed=0.;
} count;
const unsigned char* Shape(const unsigned char* core,float radius) noexcept {
    const auto* shape=At<const unsigned char*>(core,0x18);
    if(!(radius>=0.f && std::isfinite(radius)) || At<float>(core,0)!=radius || At<float>(core,0xBE0)!=radius ||
       !shape || At<const void*>(core,0x20)!=shape || !Readable(shape,0x90) || At<const void*>(shape,0)!=image+0x18BBC18 || shape[0x18]!=1 ||
       At<float>(shape,0x20)!=radius || At<Id>(shape,0x40)!=0x40 || At<Id>(shape,0x44)!=1)return nullptr;
    for(unsigned i=0;i<3;++i)if(At<float>(shape,0x80+4*i)!=0.f)return nullptr;
    return shape;
}
bool Copy(Shot& out,const unsigned char* core,const Id* contact,const float* point,const Id* ids,unsigned n,
          const WeakRef& target) noexcept {
    const auto* raw=reinterpret_cast<const unsigned char*>(point);
    if(!Readable(raw,0x70) || raw+0x48!=reinterpret_cast<const unsigned char*>(contact) ||
       At<Id>(raw,0x48)!=*contact || point==reinterpret_cast<const float*>(core+0x920))return false;
    out.radius=At<float>(core,0xBE0);
    if(!Shape(core,out.radius))return false;
    out.filter=At<Id>(core,0x894);
    auto& hit=out.observed;
    hit.fraction=At<float>(raw,0x20);
    if(!(hit.fraction>=0.f && hit.fraction<=1.f))return false;
    double norm=0.;
    for(unsigned i=0;i<3;++i) {
        out.a[i]=At<float>(core,0x8A0+4*i);out.b[i]=At<float>(core,0x8B0+4*i);
        hit.at[i]=point[i];hit.normal[i]=At<float>(raw,0x10+4*i);
        if(!std::isfinite(out.a[i]+out.b[i]+hit.normal[i]))return false;
        norm+=double(hit.normal[i])*hit.normal[i];
    }
    if(!(norm>=.98 && norm<=1.02))return false;
    try {out.ids.assign(ids,ids+n);}catch(...){return false;}
    out.target=ObjRef::Of(target.ObjPtr());
    if(!objref::ExistsHeld(out.target) || out.target.Ctrl()!=target.Ctrl())return false;
    hit.id=*contact;
    return true;
}
void Record(Flight& s,const unsigned char* core,const Id* contact,const float* point,const Id* ids,
            unsigned n,const WeakRef& target) noexcept {
    if(!count.enabled || s.ball.observed.Present())return;
    ++count.recorded;
    if(!Copy(s.ball,core,contact,point,ids,n,target))++count.invalid;
}
// Only +0x40..+0xAF of the original 0xB0 byte command. 0x231720
// uses the unit axes, map-clipped endpoints, filter, then 0x32.
struct alignas(16) Command {
    const void* shape;
    std::uint64_t spare=0;
    float axes[12]={1,0,0,0,0,1,0,0,0,0,1,0};
    float a[4]={0,0,0,1},b[4]={0,0,0,1};
    Id filter=0,flags=0x32;
    std::uint64_t tail=0;
};
static_assert(sizeof(Command)==0x70 && offsetof(Command,a)==0x40 && offsetof(Command,filter)==0x60);
bool Invoke(const unsigned char* world,const Command& cmd,const unsigned char* const* targets,unsigned n,Hit& hit) noexcept {
    __try {
        if(!n || !Readable(world,0x978) || world!=World() || !ObjectQueryWindowIdle())return false;
        const auto* dispatcher=At<const unsigned char*>(world,0x520);
        const auto* tag=At<const unsigned char*>(world,0x970);
        if(!dispatcher || !Readable(dispatcher,0x36B8) || At<const void*>(dispatcher,0)!=image+0x18BFD18 ||
           (tag && !Readable(tag,8)))return false;
        const void* context[]={dispatcher,At<const void*>(world,0x4D8),tag};
        alignas(16) unsigned char result[0xA0]{};
        Put<const void*>(result,0,image+kCollector);
        reinterpret_cast<void(__fastcall*)(void*)>(image+kReset)(result);
        using Cast=void(__fastcall*)(const void*,void*,const Command*,const void*,unsigned);
        reinterpret_cast<Cast>(image+0x11A8A90)(context,result,&cmd,targets,n);
        if(!ObjectQueryWindowIdle() || world!=World())return false;
        const auto entries=At<Id>(result,0x0C);
        if(!entries)return true;
        hit.id=At<Id>(result,0x78);
        hit.fraction=At<float>(result,0x50);
        if(entries!=1 || !Exact(world,hit.id) || !(hit.fraction>=0.f && hit.fraction<=1.f))return false;
        for(unsigned i=0;i<3;++i) {
            hit.at[i]=At<float>(result,0x30+4*i);
            hit.normal[i]=At<float>(result,0x40+4*i);
            if(!std::isfinite(hit.at[i]+hit.normal[i]))return false;
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
void Test(const Flight& s,const unsigned char* world) {
    const auto& shot=s.ball;
    const auto& expected=shot.observed;
    const auto* core=s.round.Obj()+kBulletCore;
    const auto* geometry=Shape(core,shot.radius);
    if(!geometry || At<Id>(core,0x894)!=shot.filter || !objref::ExistsHeld(shot.target) ||
       !Exact(world,expected.id) || RearBodyOwner(expected.id)!=shot.target.ObjPtr()) {
        ++count.expired;return;
    }
    Command cmd{};
    cmd.shape=geometry;cmd.filter=shot.filter;
    for(unsigned i=0;i<3;++i){cmd.a[i]=shot.a[i];cmd.b[i]=shot.b[i];}
    const auto size=static_cast<unsigned>(shot.ids.size());
    std::vector<const unsigned char*> targets;
    targets.reserve(size);
    bool expired=false;
    const auto cast=[&](Key,const Id* ids,unsigned n,Hit& hit) {
        targets.clear();
        for(unsigned i=0;i<n;++i) {
            const auto* b=Exact(world,ids[i]);
            const auto* shape=b ? At<const unsigned char*>(b,kBodyShape) : nullptr;
            if(!shape || !Readable(shape,0x20) ||
               std::find(s.offered.begin(),s.offered.end(),ids[i])==s.offered.end()) {
                expired=true;return false;
            }
            targets.push_back(b);
        }
        if(!Invoke(world,cmd,targets.data(),n,hit)){count.enabled=false;return false;}
        return true;
    };
    Hit all;
    if(!cast({},shot.ids.data(),size,all)){if(expired)++count.expired;else ++count.errors;return;}
    const auto resolve=[&](Id id,Key& key){return Destination(world,id,key);};
    const auto split=sw::route::Closest(shot.ids.data(),size,s.source,scratch,resolve,cast);
    if(!split.complete || split.seen!=size){if(expired)++count.expired;else ++count.errors;return;}
    const auto& hit=split.closest;
    if(!hit.Present() || !all.Present()) {
        if(++count.wrong<=24)
            Log("SWBALL gap epoch=%u serial=%u step=%u original=%u whole=%u selected=%u",
                s.epoch,s.serial,s.step,expected.id,all.id,hit.id);
        return;
    }
    bool same=expected.id==all.id && hit.id==all.id && hit.fraction==all.fraction && hit.fraction==expected.fraction;
    double error=0.;
    for(unsigned i=0;i<3;++i) {
        same&=all.at[i]==hit.at[i] && expected.normal[i]==hit.normal[i] && all.normal[i]==hit.normal[i];
        const double gap=double(hit.at[i])-expected.at[i];
        error+=gap*gap;
    }
    same&=error<=.002*.002;
    count.matched+=same;count.wrong+=!same;count.through+=same && s.fired!=s.epoch;
    count.foreign+=same && split.destination!=s.source;count.multi+=same && split.domains>1;
    if(count.matched+count.wrong<=64 || (!same && count.wrong<=24) || s.fired!=s.epoch)
        Log("SWBALL hit epoch=%u fired=%u serial=%u step=%u source=(%d,%d) cell=(%d,%d) filter=%u ids=%u groups=%u "
            "original=%u whole=%u selected=%u paired=%d same=%d radius=%.8f error_mm=%.5f",
            s.epoch,s.fired,s.serial,s.step,s.source.x,s.source.z,split.destination.x,split.destination.z,
            shot.filter,size,split.domains,expected.id,all.id,hit.id,1,
            same ? 1 : 0,shot.radius,std::sqrt(error)*1000.);
}
void Inspect(const Flight& s,const unsigned char* world) noexcept {
    if(!s.ball.observed.Present())return;
    const auto begin=NowMs();
    try {if(count.enabled)Test(s,world);else ++count.errors;}
    catch(...){++count.errors;count.enabled=false;}
    count.elapsed+=NowMs()-begin;
}
void Finish() noexcept {
    Log("SWBALL done recorded=%u invalid=%u expired=%u errors=%u matched=%u mismatch=%u through=%u foreign=%u multi=%u ms=%.4f",
        count.recorded,count.invalid,count.expired,count.errors,count.matched,count.wrong,count.through,count.foreign,count.multi,count.elapsed);
}
} // namespace sphere
