// Read-only physical check on the current publication. The current game
// still stores both ends in one coordinate frame. Use exactly that frame
// (including its float rounding) for the direct and per-area results.
// Only the independent native-image test places islands at different
// local anchors. Never shift any gameplay coordinates in this code.
namespace direct {
namespace scan=sw::islands::cast;
using Directory=sw::islands::Directory;
using Body=sw::islands::Body;
struct Survey {
    unsigned aimed=0,issued=0,across=0,bodies=0,hits=0,misses=0,mismatches=0,failed=0;
    double longest=0.,error=0.;
    unsigned visits=0,routed=0,missed=0,strict=0,over2=0,projected=0;
};
bool Stock(const unsigned char* world,const scan::Request& q,const Id* ids,unsigned n,scan::Hit& hit) noexcept {
    // The world and the list path both use the stock nearest-hit
    // collector, not a first-overlap or a synthetic hit.
    if(!world || !ObjectQueryWindowIdle() || World()!=world || q.radius!=0. || (ids!=nullptr)!=(n!=0))return false;
    __try {
        const auto* sys=At<const unsigned char*>(image,kHavokGlobal);
        if(!sys || !Readable(sys,0x70) || At<const void*>(sys,kHolder)!=world)return false;
        for(unsigned i=0;i<n;++i) {
            const auto* body=Exact(world,ids[i]);
            if(!body || !body[0x88])return false;
            const auto* shape=At<const unsigned char*>(body,kBodyShape);
            if(!shape || !Readable(shape,0x20))return false;
        }
        alignas(16) Input in{};
        for(unsigned j=0;j<3;++j){in.from[j]=q.start[j];in.to[j]=q.finish[j];}
        in.from[3]=in.to[3]=1.f;in.filter=q.filter;
        alignas(16) unsigned char col[0xA0]{};
        Put<const void*>(col,0,image+kCollector);
        reinterpret_cast<void(__fastcall*)(void*)>(image+kReset)(col);
        using All=void(__fastcall*)(const void*,void*,const Input*);
        using Subset=void(__fastcall*)(const void*,void*,const Input*,const Id*,int);
        if(!n)reinterpret_cast<All>(image+0x11A7EE0)(sys+0x10,col,&in);
        else reinterpret_cast<Subset>(image+0x11A7480)(sys+0x10,col,&in,ids,static_cast<int>(n));
        if(!ObjectQueryWindowIdle() || World()!=world)return false;
        const auto count=At<Id>(col,0x0C);
        if(!count)return true;
        hit.id=At<Id>(col,0x78);
        hit.key=At<Id>(col,0x7C);hit.material=At<std::uint16_t>(col,0x88);
        hit.tag=At<Id>(col,0x8C);hit.flags=At<Id>(col,0x9C);
        hit.fraction=At<float>(col,0x50);
        if(count!=1 || !(hit.fraction>=0.f && hit.fraction<=1.f) || !Exact(world,hit.id))return false;
        for(unsigned j=0;j<3;++j) {
            hit.point[j]=At<float>(col,0x30+4*j);hit.normal[j]=At<float>(col,0x40+4*j);
            if(!std::isfinite(hit.point[j]+hit.normal[j]))return false;
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
struct Ground {
    bool found=false;
    double east=0.,height=0.,north=0.;
};
// The native AABB query only walks our local pages and reads body
// generations. 0x1605CC0 sees a null query filter and flags=1 on
// our private collector, so it does not request game callbacks or
// distance sorting. Never pass it an unchecked CPU table or node.
bool Walk(const void* offset,const void* box,const void* context,unsigned root) noexcept {
    __try {
        const auto* cpu=At<const unsigned char*>(image,0x20B8470);
        if(!cpu || !Readable(cpu,0x24))return false;
        using Function=void(__fastcall*)(const void*,const void*,const void*,unsigned);
        reinterpret_cast<Function>(image+0x15FB510)(offset,box,context,root);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Compare(const unsigned char* world,const Directory& listing,const Body* roster,unsigned n,
             const sw::islands::tree::Index& index,
             const scan::Path& ray,scan::Scratch& scratchpad,Survey& survey,scan::Hit& reference) {
    scan::Request local;
    const double centre[]={origin.x,0.,origin.z};
    for(unsigned i=0;i<3;++i) {
        local.start[i]=static_cast<float>(ray.start[i]-centre[i]);
        local.finish[i]=static_cast<float>(ray.finish[i]-centre[i]);
    }
    local.filter=ray.filter;
    if(!Stock(world,local,nullptr,0,reference)){++survey.failed;return false;}
    const auto view=[](unsigned,const sw::islands::Area&,scan::Chart& basis){
        basis={origin.x,origin.z,false};return true;
    };
    const auto* base=At<const unsigned char*>(world,kBodies);
    const auto capacity=At<Id>(world,kBodyCount);
    if(!base || !capacity || capacity>kMostBodies || !Readable(base,std::size_t{capacity}*kBodySize)) {
        ++survey.failed;return false;
    }
    scan::Hit answers[sw::islands::kLimit]{};
    std::vector<Id> candidates;
    const auto invoke=[&](const scan::Request& request,const Id* ids,unsigned count,scan::Hit& hit) {
        ++survey.visits;
        if(!count || !index.Visit(listing,listing.frame,roster,base,capacity,request.group,ray,candidates,Walk) ||
           candidates.size()!=count || !std::equal(candidates.begin(),candidates.end(),ids) ||
           World()!=world || At<const void*>(world,kBodies)!=base || At<Id>(world,kBodyCount)!=capacity) {
            ++survey.missed;return false;
        }
        survey.routed+=count;
        if(!Stock(world,request,candidates.data(),count,hit))return false;
        answers[request.group]=hit;
        return true;
    };
    const auto selected=scan::Nearest(listing,listing.frame,roster,n,ray,scratchpad,view,invoke);
    ++survey.issued;
    survey.bodies+=selected.offered;
    survey.across+=selected.searched>1;
    if(!selected.complete){++survey.failed;return false;}
    if(selected.id!=reference.id){++survey.mismatches;return false;}
    if(selected.id==sw::kNoBodyId){++survey.misses;return false;}
    const auto* entry=listing.Find(listing.frame,selected.id);
    const auto* body=Exact(world,reference.id);
    if(!entry || entry->island!=selected.group || !body || selected.group>=std::size(answers)) {
        ++survey.mismatches;return false;
    }
    const auto& hit=answers[selected.group];
    const bool fixed=(At<Id>(body,kBodyFlags)&1u)!=0;
    const auto* rotation=reinterpret_cast<const float*>(body);
    // The position origin is the high part read by the two native
    // ray paths. Keep an independent record of the old 2 mm criterion.
    const auto* basePoint=reinterpret_cast<const float*>(body+kBodyPos);
    scan::Hit other;
    auto verdict=scan::CompareRay(local,reference,hit,basePoint,fixed,other,rotation);
    survey.error=(std::max)(survey.error,verdict.error);
    survey.over2+=verdict.error>.002;
    survey.strict+=verdict.legacy;
    if(!verdict.legacy) {
        // Removing only the selected body from a scratch list permits
        // an independent nearest-obstruction check. No game list or
        // collider is modified. Different triangles fail SameFace.
        candidates.clear();
        for(const auto& group:scratchpad.ids)for(const auto id:group)
            if(id!=reference.id)candidates.push_back(id);
        if(!candidates.empty() && !Stock(world,local,candidates.data(),static_cast<unsigned>(candidates.size()),other)) {
            ++survey.failed;return false;
        }
        verdict=scan::CompareRay(local,reference,hit,basePoint,fixed,other,rotation);
        const auto word=scan::Word;
        Log("SWPROJECTION epoch=%u sample=%u full=%u selected=%u key=%u other_key=%u material=%u other_material=%u "
            "tag=%u other_tag=%u flags=%u other_flags=%u normal=%d axes=%d t=%u u=%u competitor=%u next=%u "
            "sx=%u sy=%u sz=%u ex=%u ey=%u ez=%u bx=%u by=%u bz=%u px=%u py=%u pz=%u qx=%u qy=%u qz=%u "
            "nx=%u ny=%u nz=%u c0=%u c1=%u c2=%u c3=%u c4=%u c5=%u c6=%u c7=%u c8=%u "
            "error_mm=%.6f bound_mm=%.6f clear=%d accepted=%d",
            static_cast<unsigned>(listing.frame.step),survey.issued,reference.id,hit.id,reference.key,hit.key,
            reference.material,hit.material,reference.tag,hit.tag,reference.flags,hit.flags,
            std::equal(std::begin(reference.normal),std::end(reference.normal),std::begin(hit.normal)) ? 1 : 0,
            fixed && scan::Rigid(rotation) ? 1 : 0,word(reference.fraction),word(hit.fraction),other.id,word(other.fraction),
            word(local.start[0]),word(local.start[1]),word(local.start[2]),word(local.finish[0]),word(local.finish[1]),word(local.finish[2]),
            word(basePoint[0]),word(basePoint[1]),word(basePoint[2]),word(reference.point[0]),word(reference.point[1]),word(reference.point[2]),
            word(hit.point[0]),word(hit.point[1]),word(hit.point[2]),
            word(hit.normal[0]),word(hit.normal[1]),word(hit.normal[2]),
            word(rotation[0]),word(rotation[1]),word(rotation[2]),word(rotation[4]),word(rotation[5]),word(rotation[6]),
            word(rotation[8]),word(rotation[9]),word(rotation[10]),verdict.error*1000.,verdict.limit*1000.,
            verdict.clear ? 1 : 0,verdict.accepted ? 1 : 0);
        survey.projected+=verdict.accepted;
    }
    if(!verdict.accepted){++survey.mismatches;return false;}
    ++survey.hits;
    return true;
}
void Trace(const unsigned char* world,const Directory& listing,const Body* roster,unsigned count) noexcept {
    if(thread!=GetCurrentThreadId() || fault || !Eligible() || listing.frame.world || !count ||
       listing.frame.scene!=session || listing.frame.step!=originEpoch+1u || !ObjectQueryWindowIdle())return;
    Survey survey;
    sw::islands::tree::Index index;
    const auto begin=NowMs();
    try {
        if(!index.Build(listing,roster,count)) {
            Log("SWISLAND_TREE refused epoch=%u",static_cast<unsigned>(listing.frame.step));return;
        }
        Ground sites[sw::islands::kLimit]{};
        scan::Scratch scratchpad;
        const auto tryFloor=[&](Id id,Key key) {
            const auto* row=listing.Find(listing.frame,id);
            if(!row || row->island>=std::size(sites) || sites[row->island].found)return;
            const double x=sw::BlockOriginX(key)+417.25,z=sw::BlockOriginZ(key)+291.75;
            const double top=HavokTop()-16.;
            scan::Hit reference;
            const scan::Path vertical{{x,top,z},{x,-top,z},22};
            if(!Compare(world,listing,roster,count,index,vertical,scratchpad,survey,reference))return;
            const auto* touched=listing.Find(listing.frame,reference.id);
            if(!touched || touched->island!=row->island){++survey.mismatches;return;}
            sites[row->island]={true,x,reference.point[1],z};
            ++survey.aimed;
        };
        for(const auto& b:blocks)if(b.live && b.resolved)tryFloor(b.bodyId,b.at);
        for(const auto& p:reservefloor::residents)if(p.second.active)tryFloor(p.second.tile.binding.id,p.first);
        for(const auto& a:sites)if(a.found)for(const auto& b:sites)if(b.found && &a!=&b) {
            survey.longest=(std::max)(survey.longest,std::hypot(b.east-a.east,b.north-a.north));
            const scan::Path diagonal{{a.east,a.height+2.,a.north},{b.east,b.height-2.,b.north},12};
            scan::Hit reference;
            Compare(world,listing,roster,count,index,diagonal,scratchpad,survey,reference);
        }
    } catch(...){++survey.failed;}
    Log("SWISLAND_CAST epoch=%u groups=%u sites=%u issued=%u crossing=%u candidates=%u hits=%u misses=%u "
        "mismatch=%u failed=%u shared=1 longest=%.4f error_mm=%.4f ms=%.4f "
        "rows=%u nodes=%u visits=%u routed=%u missed=%u strict=%u over2=%u projected=%u",
        static_cast<unsigned>(listing.frame.step),listing.count,survey.aimed,survey.issued,survey.across,survey.bodies,
        survey.hits,survey.misses,survey.mismatches,survey.failed,survey.longest,survey.error*1000.,NowMs()-begin,
        index.roots,index.nodes,survey.visits,survey.routed,survey.missed,survey.strict,survey.over2,survey.projected);
}
} // namespace direct
