#include "building_motion_runtime.h"
#include "building_structure_runtime.h"
#include "terrain_destruct.h"
#include "building_structure_data.h"
#include "building_index.h"
#include "building_sync_logic.h"
#include "building_voxel_motion.h"
#include "building_visual_contacts.h"
#include "building_wreck_group.h"
#include "edf_layout.h"
#include "config.h"
#include "heli.h"
#include "hud.h"
#include "memory.h"
#include "nav_changes.h"
#include "objref.h"
#include "origin_shift.h"
#include "plugin_log.h"
#include "scene.h"
#include <atomic>
#include <cstring>
#include <array>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace crew {
namespace {
using namespace buildingmotion;
using Byte=unsigned char;
struct Delta {
    Vec3 from{},to{};Quaternion rotation{};
    unsigned record=0,ordinal=0,step=0;
    bool inspect=false;
    ULONGLONG retireMs=0;   // a part handed to the native: keeps its pose until its hidden flag has been drawn
    Vec3 Point(Vec3 p) const noexcept {return to+Turn(rotation,p-from);}
};
struct Binding {
    Byte* wrapper=nullptr;
    Byte* world=nullptr;
    unsigned id=0;
    Vec3 pos{};
    std::array<Vec3,3> axes{};
};
struct Part {
    unsigned ordinal=0;
    Byte* record=nullptr;
    Byte* draw=nullptr;
    std::vector<Binding> bodies;
    Vec3 lo{},hi{},centre{};
    float mass=0;
};
// An intact part of the same building, exact in that building's frame (placement, yaw). `passive` marks a
// part the island touched or overlapped when it came loose: that overlap is the joint that just broke, so it
// never pushes the island out; only a later entry from outside is a contact.
struct Box { Vec3 centre,half;unsigned ordinal;float mass;bool passive; };
struct Island {
    WeakRef owner;
    std::uint32_t id=0;            // others record kMovingObject|id as the support they rest on
    Byte* preload=nullptr;
    unsigned record=0;
    std::vector<Part> parts;
    std::vector<Part> attachments; // drawn by the same transform; never contribute mass or collision
    std::vector<Box> obstacles;
    std::vector<std::pair<unsigned,unsigned>> bonds;
    Vec3 placement{},origin{};
    float yaw=0,floor=0,mass=0;
    Body motion;
    bool remote=false,visualFall=false;
    bool navRest=false;           // this pose has been reported as stationary
    // Shatter mode: when due (buildingmotion::ShatterClock: a while after it came loose, or at once on a landing
    // harder than ini BuildingShatterSpeed) the island's parts go to the native CrashModel where they are
    // (ShatterBuildingParts). Once: an island that could not goes on rigid.
    ShatterClock shatter;
    RubbleSink sink;
    bool submergedVisual=false;   // final pose stays hidden until its owner unloads
    unsigned stepsSinceSync=0,steps=0;
    ULONGLONG lastStepMs=0;
    // A guest's copy of the host's group (remote): the last sample and how it is followed (building_sync_logic.h).
    buildingnet::Track net;
    ULONGLONG netMs=0;
    bool tracked=false,still=false;
};
std::recursive_mutex stateLock;
std::vector<Island> islands;
std::mutex drawLock;
std::unordered_map<const Byte*,Delta> draws;
std::atomic<bool> hasDraws{false};
bool installed=false;
std::atomic<bool> unitWriterRegistered{false};
std::uint32_t lastIslandId=0;
std::size_t stepCursor=0;
constexpr std::uint32_t kMovingObject=0x80000000u;

std::uint32_t NewIslandId() {
    lastIslandId=(lastIslandId+1)&~kMovingObject;
    if(!lastIslandId)lastIslandId=1;
    return lastIslandId;
}
std::uint32_t Key(const Island& g) {return g.remote || g.visualFall ? 0u : kMovingObject|g.id;}
// Everything asleep on `support` (and on those, in turn) starts moving again.
void WakeDependents(std::uint32_t support) {
    WakeResting(islands,support,[](Island& g) -> Body& {return g.motion;},[](const Island& g){return Key(g);});
}
void WakeIsland(Island& g) {
    if(!g.motion.sleeping || g.sink.active)return;
    Wake(g.motion);
    WakeDependents(Key(g));
}
Vec3 Low(Vec3 a,Vec3 b) {return {(std::min)(a.x,b.x),(std::min)(a.y,b.y),(std::min)(a.z,b.z)};}
bool Overlap(Vec3 lo,Vec3 hi,Vec3 otherLo,Vec3 otherHi) {
    return lo.x<otherHi.x && otherLo.x<hi.x && lo.y<otherHi.y && otherLo.y<hi.y && lo.z<otherHi.z && otherLo.z<hi.z;
}
// The pivot of a tipping island (in the building frame) rests on this box's top face.
bool CarriesPivot(const Box& b,Vec3 pivot) {
    const auto d=pivot-b.centre;
    return std::fabs(d.x)<=b.half.x+0.25f && std::fabs(d.z)<=b.half.z+0.25f && std::fabs(d.y-b.half.y)<=0.5f;
}
Vec3 BuildingFrame(const Island& g,Vec3 world) {return Rotate(world-g.placement,{0,-g.yaw,0});}

// This is the exact instance-data writer used by both the opaque pass and the other LOD passes
// (MapRenderer::ModelRenderer::RenderObject::Unit, slot 1). Leave the shared orientation palette alone.
void __fastcall DrawUnit(Byte* unit,Byte* resource,int copies,float* instance) {
    using Write=void(__fastcall*)(Byte*,Byte*,int,float*);
    reinterpret_cast<Write>(image+0x1701d0)(unit,resource,copies,instance);
    if(!hasDraws.load(std::memory_order_acquire) || copies<=0)return;
    Delta delta;
    {
        std::lock_guard<std::mutex> lock(drawLock);
        const auto it=draws.find(At<Byte*>(unit,0x28));if(it==draws.end())return;
        delta=it->second;
        it->second.inspect=false;
    }
    for(int i=0;i<copies;++i,instance+=8) {
        const auto q=Product(delta.rotation,{instance[0],instance[1],instance[2],instance[3]});
        const auto p=delta.Point({instance[4],instance[5],instance[6]});
        instance[0]=q.x;instance[1]=q.y;instance[2]=q.z;instance[3]=q.w;
        instance[4]=p.x;instance[5]=p.y;instance[6]=p.z;
    }
    if(delta.inspect) {
        const float* out=instance-8;
        Log("BUILDING DRAW record=%u part=%u step=%u world=(%.3f,%.3f,%.3f) quat=(%.4f,%.4f,%.4f,%.4f)",
            delta.record,delta.ordinal,delta.step,out[4],out[5],out[6],out[0],out[1],out[2],out[3]);
    }
}
// 0x11B0B20 uses this specific world writer slot for an absolute transform; 0xE51570 updates the
// fixed body's transform and broadphase. Never change the shared fixed motion (motion 0).
Byte* Raw(const Binding& b) {
    if(!Readable(b.wrapper,0x108) || At<unsigned>(b.wrapper,0xf0)!=b.id)return nullptr;
    const auto context=At<Byte*>(b.wrapper,0x100);
    if(!Readable(context,0x60) || At<Byte*>(context,0x58)!=b.world || !Readable(b.world,0x48) ||
       At<Byte*>(b.world,0x18)!=image+0x18bc740)return nullptr;
    const unsigned index=b.id&0xffffffu;
    Byte* table=At<Byte*>(b.world,0x38);
    if(!table || index>=At<unsigned>(b.world,0x40))return nullptr;
    Byte* raw=table+index*std::size_t(0xb0);
    return Readable(raw,0xb0) && At<unsigned>(raw,0x50)==b.id ? raw : nullptr;
}
bool CaptureBody(std::vector<Binding>& list,Byte* wrapper) {
    if(!wrapper || !Readable(wrapper,0x108))return false;
    Byte* context=At<Byte*>(wrapper,0x100);
    if(!Readable(context,0x60))return false;
    Binding b{};b.wrapper=wrapper;b.world=At<Byte*>(context,0x58);b.id=At<unsigned>(wrapper,0xf0);
    for(const auto& seen:list)if(seen.id==b.id)return true;
    const Byte* raw=Raw(b);
    if(!raw || At<unsigned>(raw,0x80)!=0)return false;  // only the placement's own fixed collision
    for(unsigned k=0;k<3;++k)b.axes[k]=At<Vec3>(raw,k*16);
    b.pos=At<Vec3>(raw,0x30)+At<Vec3>(raw,0x40);      // native high and residual world position
    if(!Finite(b.pos))return false;
    list.push_back(b);return true;
}
bool CapturePart(Part& p,Byte* preload,Byte* rec,unsigned ordinal,bool visual=false) {
    p.ordinal=ordinal;p.record=rec;
    if(!Readable(rec,0x120))return false;
    const int index=At<int>(rec,0x118);
    auto group=reinterpret_cast<Byte*(__fastcall*)(Byte*,Byte*)>(image+0x1594e0)(preload,rec);
    if(!Readable(group,0x90) || index<0 || static_cast<std::size_t>(index)>=At<std::size_t>(group,0x88))return false;
    p.draw=At<Byte*>(group,0x78)+index*std::size_t(0x50);
    if(!Readable(p.draw,0x50))return false;
    if(visual)return true;
    if(!CaptureBody(p.bodies,At<Byte*>(rec,0x98)))return false;
    // 0x17E310 matches either the primary body or one of the additional shape bodies.
    Byte* head=At<Byte*>(rec,0xa8);
    if(!Readable(head,16))return false;
    Byte* node=At<Byte*>(head,0);
    for(unsigned n=0;node!=head;++n) {
        if(n>=4096 || !Readable(node,0x98))return false;
        Byte* child=At<Byte*>(node,0x90);
        if(child && !CaptureBody(p.bodies,child))return false;
        node=At<Byte*>(node,0);
    }
    return true;
}
void WriteBody(const Binding& b,const Delta& d) {
    alignas(16) float axes[3][4]={};
    for(unsigned k=0;k<3;++k) {
        const auto v=Turn(d.rotation,b.axes[k]);axes[k][0]=v.x;axes[k][1]=v.y;axes[k][2]=v.z;
    }
    const auto p=d.Point(b.pos);
    alignas(16) const double pos[4]={p.x,p.y,p.z,1};
    using Write=void(__fastcall*)(Byte*,unsigned,const void*,const double*,unsigned);
    reinterpret_cast<Write>(image+0xe51570)(b.world+0x18,b.id,axes,pos,0);
}
// A part that came loose is wreck of its building from here: its bodies meet none of the building's pieces, nor they it
// (building_wreck_group_logic.h). We put them where they are each step, so against a piece they are a wall that moves.
void JoinWreck(const Part& p,unsigned record) {
    for(const auto& b:p.bodies)if(Raw(b))BuildingWreckJoin(b.wrapper,record);
}
bool Valid(const Island& island) {
    if(!objref::ExistsHeld(island.owner.Ref()) || At<Byte*>(island.owner.Obj(),0x190)!=island.preload)return false;
    for(const auto& p:island.parts)for(const auto& b:p.bodies)if(!Raw(b))return false;
    return true;
}
void Show(const Island& island) {
    Delta d{island.origin,island.motion.centre,RelativeAttitude(island.motion.angles,island.yaw)};
    for(const auto& p:island.parts)for(const auto& b:p.bodies)WriteBody(b,d);
    const bool inspect=Cfg().debug && !island.sink.active && (island.steps==1 || island.steps==10 || island.steps==30 || island.motion.sleeping);
    if(inspect)for(const auto& part:island.parts) {
        if(part.bodies.empty())continue;
        const auto& b=part.bodies.front();
        if(const auto raw=Raw(b)) {
            const auto observed=At<Vec3>(raw,0x30)+At<Vec3>(raw,0x40);
            const auto target=d.Point(b.pos);
            const auto up=At<Vec3>(raw,0x10),targetUp=Turn(d.rotation,b.axes[1]);
            Log("BUILDING BODY record=%u part=%u step=%u actual=(%.3f,%.3f,%.3f) wanted=(%.3f,%.3f,%.3f) "
                "up=(%.4f,%.4f,%.4f) wantedUp=(%.4f,%.4f,%.4f)",
                island.record,part.ordinal,island.steps,observed.x,observed.y,observed.z,
                target.x,target.y,target.z,up.x,up.y,up.z,targetUp.x,targetUp.y,targetUp.z);
        }
    }
    std::lock_guard<std::mutex> lock(drawLock);
    d.inspect=inspect;d.record=island.record;d.step=island.steps;
    for(const auto& p:island.parts){d.ordinal=p.ordinal;draws[p.draw]=d;}
    for(const auto& p:island.attachments){d.ordinal=p.ordinal;draws[p.draw]=d;}
    hasDraws.store(!draws.empty(),std::memory_order_release);
}
void RemoveVisual(const Part& p) {
    std::lock_guard<std::mutex> lock(drawLock);
    draws.erase(p.draw);hasDraws.store(!draws.empty(),std::memory_order_release);
}
// A moving part the native just released (Event::Remove): its draw flag is cleared on the next render, so it keeps its
// moved pose until then instead of flashing back to where it was placed for a frame.
constexpr ULONGLONG kRetireMs=250;
void RetireVisual(const Part& p) {
    std::lock_guard<std::mutex> lock(drawLock);
    const auto it=draws.find(p.draw);
    if(it!=draws.end())it->second.retireMs=GameMs()+kRetireMs;
}
void ExpireVisuals(ULONGLONG now) {
    std::lock_guard<std::mutex> lock(drawLock);
    for(auto it=draws.begin();it!=draws.end();)
        if(it->second.retireMs && now>=it->second.retireMs)it=draws.erase(it);else ++it;
    hasDraws.store(!draws.empty(),std::memory_order_release);
}
Delta Current(const Island& g) {return {g.origin,g.motion.centre,RelativeAttitude(g.motion.angles,g.yaw)};}
Vec3 V(const float (&v)[3]) {return {v[0],v[1],v[2]};}
// Game thread, under stateLock. A collapsing facade can remove many individual collision bodies in
// one tick. Accumulate their XZ footprints by placement, never from DrawUnit or each physics substep.
struct NavArea { Vec3 lo{INFINITY,INFINITY,INFINITY},hi{-INFINITY,-INFINITY,-INFINITY}; };
std::unordered_map<unsigned,NavArea> navAreas;
// The room's origin moved (origin_shift.h): the falling groups with the poses their parts were placed at, what is drawn
// of them, and the footprints not yet told to the navigation. Parts, obstacles and pivotArm are the building's own frame.
OriginShiftHook originShift([](const float* off) noexcept {
    const Vec3 d{off[0],off[1],off[2]};
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    for(Island& g:islands) {
        g.placement=g.placement+d;g.origin=g.origin+d;g.floor+=d.y;
        g.motion.centre=g.motion.centre+d;
        g.motion.pivotWorld=g.motion.pivotWorld+d;
        g.motion.turnPivot=g.motion.turnPivot+d;
        g.sink.from+=d.y;g.sink.to+=d.y;
        g.net.sample.origin=g.net.sample.origin+d;g.net.sample.centre=g.net.sample.centre+d;
        for(Part& p:g.parts)for(Binding& b:p.bodies)b.pos=b.pos+d;
        for(Part& p:g.attachments)for(Binding& b:p.bodies)b.pos=b.pos+d;
    }
    for(auto& a:navAreas){a.second.lo=a.second.lo+d;a.second.hi=a.second.hi+d;}
    std::lock_guard<std::mutex> drawn(drawLock);
    for(auto& draw:draws){draw.second.from=draw.second.from+d;draw.second.to=draw.second.to+d;}
});
void MarkArea(unsigned record,Vec3 centre,Vec3 half) {
    const auto lo=centre-half,hi=centre+half;
    if(!Finite(lo) || !Finite(hi))return;
    auto& r=navAreas[record];r.lo=Low(r.lo,lo);r.hi=Largest(r.hi,hi);
}
void MarkGroup(const Island& g,bool placed=false) {
    if(g.visualFall)return;
    const auto pose=Current(g);
    const Vec3 yaw{0,g.yaw,0};
    for(const auto& p:g.parts)if(!p.bodies.empty()) {
        const auto centre=g.placement+Rotate((p.lo+p.hi)*0.5f,yaw);
        MarkArea(g.record,placed ? centre : pose.Point(centre),Extent((p.hi-p.lo)*0.5f,placed ? yaw : g.motion.angles));
    }
}
void SetGeometry(Part& out,const buildingdata::Part& p) {
    out.lo=V(p.lo);out.hi=V(p.hi);out.centre=V(p.centre);out.mass=p.mass;
}
// A second impact may remove the only connection inside an already falling assembly. Keep
// each survivor at its current world transform and transfer the velocity at its new centre.
// The collision box is the parts' real bounds; the mass centre only places the turning point.
void Recenter(Island& island,const Delta& current) {
    Vec3 local{};island.mass=0;
    Vec3 lo=island.parts.front().lo,hi=island.parts.front().hi;
    for(const auto& part:island.parts) {
        island.mass+=part.mass;local=local+part.centre*part.mass;
        lo=Low(lo,part.lo);hi=Largest(hi,part.hi);
    }
    local=local*(1.f/island.mass);
    island.origin=island.placement+Rotate(local,{0,island.yaw,0});
    const Vec3 next=current.Point(island.origin);
    island.motion.velocity=island.motion.velocity+Cross(Rotate(island.motion.spin,{0,island.yaw,0}),next-island.motion.centre);
    island.motion.centre=next;island.motion.half=(hi-lo)*0.5f;island.motion.offset=(hi+lo)*0.5f-local;
    island.motion.sleeping=false;Unpin(island.motion);
    island.motion.quiet=0;island.stepsSinceSync=6;
}
void SplitRemaining(Island& group,std::vector<Island>& extra) {
    if(group.remote || group.visualFall || group.parts.empty())return;
    // The pieces take new ids; whatever slept on the old assembly has lost its support.
    WakeDependents(Key(group));
    const Delta previous{group.origin,group.motion.centre,RelativeAttitude(group.motion.angles,group.yaw)};
    std::unordered_map<unsigned,std::size_t> indices;
    for(std::size_t k=0;k<group.parts.size();++k)indices[group.parts[k].ordinal]=k;
    std::vector<std::vector<std::size_t>> neighbors(group.parts.size());
    for(const auto& edge:group.bonds) {
        auto a=indices.find(edge.first),b=indices.find(edge.second);
        if(a!=indices.end() && b!=indices.end()) {
            neighbors[a->second].push_back(b->second);neighbors[b->second].push_back(a->second);
        }
    }
    std::vector<bool> seen(group.parts.size());
    std::vector<Island> pieces;
    for(std::size_t k=0;k<seen.size();++k)if(!seen[k]) {
        std::vector<std::size_t> members{k};seen[k]=true;
        for(std::size_t i=0;i<members.size();++i)for(auto j:neighbors[members[i]])
            if(!seen[j]){members.push_back(j);seen[j]=true;}
        std::sort(members.begin(),members.end());
        Island piece;
        piece.id=NewIslandId();piece.owner=group.owner;piece.preload=group.preload;piece.record=group.record;piece.bonds=group.bonds;
        piece.obstacles=group.obstacles;piece.placement=group.placement;piece.yaw=group.yaw;piece.floor=group.floor;
        piece.motion=group.motion;piece.lastStepMs=group.lastStepMs;piece.shatter=group.shatter;
        for(auto j:members)piece.parts.push_back(std::move(group.parts[j]));
        Recenter(piece,previous);pieces.push_back(std::move(piece));
    }
    // All pieces still have the same rigid transform at the instant of the split.
    // Keep the old visual pose until UpdateBuildingVisualParts assigns each contact.
    pieces.front().attachments=std::move(group.attachments);
    group=std::move(pieces.front());
    for(std::size_t i=1;i<pieces.size();++i)extra.push_back(std::move(pieces[i]));
}
buildingnet::Group StateOf(const Island& group) {
    buildingnet::Group state{};
    const auto& body=group.motion;
    state.record=group.record;state.origin=group.origin;state.centre=body.centre;
    state.angles=body.angles;state.yaw=group.yaw;state.sleeping=body.sleeping;
    for(const auto& part:group.parts)state.parts.push_back(part.ordinal);
    for(const auto& part:group.attachments)state.parts.push_back(part.ordinal);
    std::sort(state.parts.begin(),state.parts.end());
    if(!body.sleeping) {
        state.velocity=body.velocity;state.spin=body.spin;
        // Free fall is the only acceleration the integrator applies on its own (Tick: gravity unless pinned / resting).
        const bool falling=!body.supported && !body.pinned;
        if(falling)state.accel={0,-14.7f,0};
        const float bottom=BoxCentre(body).y-Extent(body.half,body.angles).y;
        state.clearance=falling && std::isfinite(bottom) ? (std::max)(0.f,bottom-group.floor) : 0.f;
    }
    return state;
}
void PublishGroup(const Island& group) { buildingnet::Moved(StateOf(group)); }
// A guest's groups follow their last samples between them.
void FollowRemote(ULONGLONG now) {
    for(auto& g:islands) {
        if(!g.remote || !g.tracked || g.still)continue;
        const float age=static_cast<float>(now-(std::min)(now,g.netMs))*0.001f;
        const auto pose=buildingnet::Follow(g.net,age);
        g.motion.centre=pose.centre;g.motion.angles=pose.angles;
        g.still=buildingnet::Settled(g.net,age);
        Show(g);
        if(g.still && !g.navRest){MarkGroup(g);g.navRest=true;}
    }
}
}

void BuildingCollisionRemoved(std::uint32_t record,const buildingdata::Part& part,const float* matrix) noexcept {
    const Vec3 lo=V(part.lo),hi=V(part.hi);
    const auto c=(lo+hi)*0.5f,h=(hi-lo)*0.5f;
    const auto axis=[&](int i){return Vec3{matrix[i],matrix[i+1],matrix[i+2]};};
    const Vec3 x=axis(0),y=axis(4),z=axis(8);
    const Vec3 half{std::fabs(x.x)*h.x+std::fabs(y.x)*h.y+std::fabs(z.x)*h.z,0,
                    std::fabs(x.z)*h.x+std::fabs(y.z)*h.y+std::fabs(z.z)*h.z};
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    MarkArea(record,axis(12)+x*c.x+y*c.y+z*c.z,half);
}
bool InstallBuildingMotion() noexcept {
    static constexpr unsigned char nativeWrite[]={0x4c,0x8b,0x51,0x28,0xb9,0xff,0xff,0x00,0x00};
    if(!Matches(0x1701d0,nativeWrite,sizeof nativeWrite) ||
       At<Byte*>(image,0x18bc7c8)!=image+0xe51570)return false;
    const auto slot=reinterpret_cast<void**>(image+0x176b9f8);
    installed=PatchVtableSlot(slot,image+0x1701d0,reinterpret_cast<void*>(&DrawUnit));
    const auto* owner=installed ? edf::CodeOwner(slot) : nullptr;
    unitWriterRegistered.store(owner && !std::strcmp(owner,"building_motion_runtime.cpp"),std::memory_order_release);
    return installed;
}

bool BuildingInstanceWriter(const void* table,const void* method) noexcept {
    // The installation happens after the map render hooks. Admit only
    // this exact owner and the current slot, never an arbitrary wrapper.
    return unitWriterRegistered.load(std::memory_order_acquire) && image && table==image+0x176B9F0 &&
           method==reinterpret_cast<const void*>(&DrawUnit) &&
           At<const void*>(static_cast<const Byte*>(table),8)==method;
}

void ExcludeMovingBuildingParts(const unsigned char* object,std::vector<std::uint8_t>& parts) noexcept {
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    buildingdata::ExcludeMoving(islands,[&](const Island& g){return g.owner.Is(object);},parts);
}
void ForgetBuildingPart(const unsigned char* object,std::uint32_t ordinal) noexcept {
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    std::vector<Island> parts;
    for(auto& island:islands)if(island.owner.Is(object)) {
        bool removed=false;
        for(auto it=island.parts.begin();it!=island.parts.end();++it)if(it->ordinal==ordinal) {
            RetireVisual(*it);island.parts.erase(it);removed=true;break;
        }
        auto& boxes=island.obstacles;
        // A ledge or edge the island is turning about is gone: it falls free from here.
        const auto& m=island.motion;
        if(m.pinned || m.turning)for(const auto& b:boxes)
            if(b.ordinal==ordinal && CarriesPivot(b,BuildingFrame(island,m.pinned ? m.pivotWorld : m.turnPivot))) {
                Unpin(island.motion);break;
            }
        boxes.erase(std::remove_if(boxes.begin(),boxes.end(),[&](const Box& b){return b.ordinal==ordinal;}),boxes.end());
        if(removed)SplitRemaining(island,parts);
    }
    // Only what actually rested on the part wakes; other rubble of this building stays asleep.
    for(auto& island:islands)
        if(island.owner.Is(object) && island.motion.sleeping && island.motion.restingOn==ordinal+1)WakeIsland(island);
    for(auto& island:parts)islands.push_back(std::move(island));
}
bool BuildingReleasePending(const unsigned char* object) noexcept {
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    return std::any_of(islands.begin(),islands.end(),[&](const Island& g){
        return g.owner.Is(object) && !g.remote && !g.visualFall && !g.parts.empty();});
}
bool BuildingPartPose(const unsigned char* object,std::uint32_t ordinal,RigidMove& out) noexcept {
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    for(const auto& island:islands)if(island.owner.Is(object))
        for(const auto& p:island.parts)if(p.ordinal==ordinal) {
            const auto d=Current(island);
            out.from=d.from;out.to=d.to;out.rotation=d.rotation;
            return true;
        }
    return false;
}
bool DetachBuildingGroup(Byte* object,const buildingdata::Model& model,const buildingdata::Fragment& fragment,
                         const std::vector<Byte*>& native,const std::vector<std::uint8_t>& present,
                         const DetachOptions& options) noexcept {
    if(!installed || fragment.parts.empty())return false;
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    Island island;island.owner=ObjRef::Of(object);if(!island.owner)return false;
    Byte* rec=At<Byte*>(object,0x1c0);
    if(!Readable(rec,0x20))return false;
    const auto rot=At<Vec3>(rec,0x10);const auto position=At<Vec3>(rec,4);
    if(!Finite(rot)||!Finite(position)||std::fabs(rot.x)>0.01f||std::fabs(rot.z)>0.01f)return false;
    island.preload=At<Byte*>(object,0x190);island.record=At<unsigned>(island.preload,0x3c);
    island.yaw=rot.y*0.01745329252f;island.placement=position;
    const Vec3 yaw{0,island.yaw,0},centre=V(fragment.centre);
    Vec3 lo{INFINITY,INFINITY,INFINITY},hi{-INFINITY,-INFINITY,-INFINITY};
    std::vector<bool> members(model.parts.size());
    std::vector<std::uint8_t> still(model.parts.size(),1);
    ExcludeMovingBuildingParts(object,still);
    for(unsigned k:fragment.parts) {
        if(k>=native.size() || !present[k] || model.VisualOnly(k) || !still[k])return false;
        members[k]=true;
        Part p;
        if(!CapturePart(p,island.preload,native[k],k)) {
            if(Cfg().debug)Log("BUILDING record=%u part=%u no movable collision binding; using native CrashModel",island.record,k);
            return false;
        }
        SetGeometry(p,model.parts[k]);
        island.parts.push_back(std::move(p));
        island.mass+=model.parts[k].mass;
        lo=Low(lo,V(model.parts[k].lo));hi=Largest(hi,V(model.parts[k].hi));
    }
    island.origin=position+Rotate(centre,yaw);
    std::vector<bool> joined(model.parts.size());
    for(const auto& link:model.links) {
        if(members[link.a] && members[link.b])island.bonds.emplace_back(link.a,link.b);
        else if(members[link.a] || members[link.b])joined[members[link.a] ? link.b : link.a]=true;
    }
    island.lastStepMs=GameMs();
    // Collide with the group's real bounds; the mass centre (fragment.centre) is only the turning point.
    island.motion=Detach(island.origin,(hi-lo)*0.5f,options.velocity,island.yaw,
                         fragment.tips ? V(fragment.pivot)-centre : Vec3{},(hi+lo)*0.5f-centre);
    if(island.motion.sleeping)return false;
    for(unsigned k=0;k<model.parts.size();++k)if(present[k] && !members[k] && !model.VisualOnly(k)) {
        const auto& p=model.parts[k];const auto partLo=V(p.lo),partHi=V(p.hi);
        island.obstacles.push_back({(partHi+partLo)*0.5f,(partHi-partLo)*0.5f,k,p.mass,
                                    joined[k] || Overlap(lo,hi,partLo,partHi)});
    }
    island.id=NewIslandId();
    island.floor=position.y;
    island.shatter.Arm(island.lastStepMs,options.shatterSeconds);
    if(Cfg().debug)Log("BUILDING MOVE record=%u parts=%zu centre=(%.2f,%.2f,%.2f) tips=%d",island.record,
                       island.parts.size(),island.origin.x,island.origin.y,island.origin.z,fragment.tips);
    for(unsigned k:fragment.parts)ForgetBuildingPart(object,k);
    std::sort(island.parts.begin(),island.parts.end(),[](const Part& a,const Part& b){return a.ordinal<b.ordinal;});
    for(const auto& p:island.parts)JoinWreck(p,island.record);
    MarkGroup(island,true);
    PublishGroup(island);
    islands.push_back(std::move(island));return true;
}

void UpdateBuildingVisualParts(Byte* object,const buildingdata::Model& model,const std::vector<Byte*>& native,
                               const std::vector<std::uint8_t>& present) noexcept {
    if(native.size()!=model.parts.size() || present.size()!=native.size() ||
       std::find(model.visualOnly.begin(),model.visualOnly.end(),1)==model.visualOnly.end())return;
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    auto* placement=At<Byte*>(object,0x1c0);
    if(!Readable(placement,0x20))return;
    const Vec3 pos=At<Vec3>(placement,4),rot=At<Vec3>(placement,0x10);
    if(!Finite(pos) || !Finite(rot) || std::fabs(rot.x)>0.01f || std::fabs(rot.z)>0.01f)return;
    const Vec3 yaw{0,rot.y*0.01745329252f,0};
    auto* preload=At<Byte*>(object,0x190);
    const auto record=At<unsigned>(preload,0x3c);
    std::vector<int> owner(native.size(),-1);
    for(std::size_t i=0;i<islands.size();++i)if(islands[i].owner.Is(object) && !islands[i].remote) {
        for(const auto& p:islands[i].parts)owner[p.ordinal]=static_cast<int>(i);
        for(const auto& p:islands[i].attachments)owner[p.ordinal]=static_cast<int>(i);
    }
    const auto delta=[&](int i) -> Delta {
        if(i<0)return {};
        const auto& g=islands[i];
        return {g.origin,g.motion.centre,RelativeAttitude(g.motion.angles,g.yaw)};
    };
    const auto supports=ChooseVisualSupports(model,present,owner,[&](unsigned visual,unsigned solid,const float (&local)[3]){
        const Vec3 spot=pos+Rotate(V(local),yaw);
        const auto gap=delta(owner[visual]).Point(spot)-delta(owner[solid]).Point(spot);
        return Dot(gap,gap);
    });
    std::vector<std::size_t> changed;
    for(unsigned id=0;id<model.parts.size();++id) {
        if(!model.VisualOnly(id) || !present[id])continue;
        const auto& target=supports[id];
        const int old=owner[id];
        // Once a fixture has completely fallen away, later contacts do not re-weld it.
        if(old>=0 && islands[old].visualFall)continue;
        if(!target.contacts) {
            // If every solid part this visual fixture was linked to has been destroyed, drop it instead of leaving it floating.
            bool hadSolidLink=false;
            for(const auto& l:model.links) {
                if((l.a==id && !model.VisualOnly(l.b)) || (l.b==id && !model.VisualOnly(l.a))){hadSolidLink=true;break;}
            }
            if(!hadSolidLink)continue;
        }
        const int destIsland=target.contacts ? target.island : -2;
        if(destIsland==old)continue;
        if(Cfg().debug)
            Log("BUILDING VISUAL record=%u part=%u support=%s anchor=%d contacts=%u",record,id,
                destIsland==-1 ? "standing" : destIsland==-2 ? "fall" : "group",
                destIsland==-2 ? -1 : static_cast<int>(target.ordinal),target.contacts);
        Part p;
        if(!CapturePart(p,preload,native[id],id,true))continue;
        SetGeometry(p,model.parts[id]);
        const auto prior=delta(old);
        if(old>=0) {
            auto& attachments=islands[old].attachments;
            attachments.erase(std::remove_if(attachments.begin(),attachments.end(),
                [&](const Part& member){return member.ordinal==id;}),attachments.end());
            changed.push_back(static_cast<std::size_t>(old));
        }
        if(destIsland>=0) {
            islands[destIsland].attachments.push_back(std::move(p));
            changed.push_back(static_cast<std::size_t>(destIsland));
        } else if(destIsland==-1) {
            RemoveVisual(p);
            buildingnet::Group rest{};
            rest.record=record;rest.parts={id};rest.yaw=yaw.y;rest.angles=yaw;rest.sleeping=true;
            buildingnet::Moved(rest);
        } else {
            Island fall;fall.owner=ObjRef::Of(object);if(!fall.owner)continue;
            fall.preload=preload;fall.record=record;fall.placement=pos;fall.yaw=yaw.y;
            fall.origin=pos+Rotate(p.centre,yaw);fall.floor=pos.y;
            // A visual-only fall uses the same motion integrator, but is absent from
            // Havok, the moving-body broadphase and every structural damage calculation.
            fall.id=NewIslandId();
            fall.motion.centre=prior.Point(fall.origin);
            fall.motion.half=(p.hi-p.lo)*0.5f;fall.motion.offset=(p.hi+p.lo)*0.5f-p.centre;
            fall.motion.angles=old<0 ? yaw : islands[old].motion.angles;
            if(old>=0) {
                const auto& body=islands[old].motion;
                fall.motion.spin=body.spin;
                fall.motion.velocity=body.velocity+Cross(Rotate(body.spin,yaw),fall.motion.centre-body.centre);
            }
            for(unsigned k=0;k<model.parts.size();++k)if(present[k] && owner[k]<0 && !model.VisualOnly(k)) {
                const auto lo=V(model.parts[k].lo),hi=V(model.parts[k].hi);
                // A fixture overlaps the solids it was mounted on (measured at its pose now, which follows a
                // moving support); only falling into one later is a contact.
                const Box box{(lo+hi)*0.5f,(hi-lo)*0.5f,k,model.parts[k].mass,false};
                const Vec3 at=BoxCentre(fall.motion);
                Contact start{};
                const bool inside=SweepBox(box.centre,box.half,{at,at,fall.motion.half,fall.motion.angles,fall.motion.angles},
                                           start,yaw.y,pos) && start.penetration>0;
                fall.obstacles.push_back(box);fall.obstacles.back().passive=inside;
            }
            fall.visualFall=true;fall.lastStepMs=GameMs();fall.parts.push_back(std::move(p));
            changed.push_back(islands.size());islands.push_back(std::move(fall));
        }
    }
    std::sort(changed.begin(),changed.end());
    changed.erase(std::unique(changed.begin(),changed.end()),changed.end());
    for(const auto i:changed)if(!islands[i].parts.empty()){
        Show(islands[i]);PublishGroup(islands[i]);
    }
}
bool BuildingGroupState(const unsigned char* object,std::uint32_t ordinal,buildingnet::Group& out) noexcept {
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    for(const auto& island:islands)if(island.owner.Is(object) && !island.remote)
        for(const auto& p:island.parts)if(p.ordinal==ordinal){out=StateOf(island);return true;}
    return false;
}
bool ApplyBuildingPose(const buildingnet::Group& state,Byte* object,const buildingdata::Model& model,std::size_t built,bool snap) noexcept {
    if(!installed || state.parts.empty() || !Readable(object,0x1c8))return false;
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    auto* preload=At<Byte*>(object,0x190);
    if(!Readable(preload,0x328) || At<unsigned>(preload,0x3c)!=state.record)return false;
    auto group=std::find_if(islands.begin(),islands.end(),[&](const Island& g) {
        return g.owner.Is(object) && g.remote && g.parts.size()==state.parts.size() &&
               std::equal(g.parts.begin(),g.parts.end(),state.parts.begin(),[](const Part& p,unsigned id){return p.ordinal==id;});
    });
    // What this machine shows of the sample's group now (its parts' current island moved to the sample's origin): the
    // sample is eased in from there.
    buildingnet::Pose shown{};
    bool showing=false;
    const auto showOf=[&](const Island& g) {
        shown={Current(g).Point(state.origin),g.motion.angles};showing=g.tracked;
    };
    if(group!=islands.end())showOf(*group);
    else for(const auto& previous:islands)if(previous.remote && previous.owner.Is(object) &&
        std::any_of(previous.parts.begin(),previous.parts.end(),[&](const Part& p){return p.ordinal==state.parts.front();})) {
        showOf(previous);break;
    }
    if(group==islands.end()) {
        auto* entry=At<Byte*>(object,0x1b8);
        if(!Readable(entry,12) || built>model.parts.size() || At<unsigned>(entry,8)!=built)return false;
        auto* descriptors=entry+At<int>(entry,4);
        auto* records=At<Byte*>(preload,0x310);
        const auto count=At<size_t>(preload,0x320);
        if(!Readable(descriptors,built*4) || count>8192 || !Readable(records,count*0x120))return false;
        Island remote{};remote.owner=ObjRef::Of(object);if(!remote.owner)return false;
        remote.remote=true;remote.record=state.record;remote.preload=preload;remote.origin=state.origin;remote.yaw=state.yaw;
        remote.placement=At<Vec3>(object,0x90);
        // Another hit may have divided a cluster since the previous packet. Reuse the original
        // fixed-body bindings, otherwise a second delta would be applied on top of its first.
        std::vector<const Part*> held(model.parts.size(),nullptr);
        for(const auto& previous:islands)if(previous.remote && previous.owner.Is(object))
            for(const auto& part:previous.parts)if(part.ordinal<held.size())held[part.ordinal]=&part;
        buildingdata::AddressIndex byDescriptor;   // the placement's records by their part descriptor
        byDescriptor.Reserve(count);
        for(size_t j=0;j<count;++j)byDescriptor.Add(At<Byte*>(records+j*0x120,0x110),static_cast<std::uint32_t>(j));
        byDescriptor.Close();
        for(auto ordinal:state.parts) {
            if(ordinal>=built)return false;
            if(const Part* old=held[ordinal]){remote.parts.push_back(*old);continue;}
            const Byte* slot=descriptors+4*ordinal;
            const auto* descriptor=slot+At<int>(slot,0);
            Part p{};
            if(byDescriptor.FirstOf(descriptor,[&](std::uint32_t j){
                   return CapturePart(p,preload,records+std::size_t{j}*0x120,ordinal,model.VisualOnly(ordinal));
               })==buildingdata::AddressIndex::kNone)return false;
            SetGeometry(p,model.parts[ordinal]);
            remote.parts.push_back(std::move(p));
        }
        for(auto& previous:islands)if(previous.remote && previous.owner.Is(object)) {
            auto& parts=previous.parts;
            const auto transferred=[&](const Part& p){
                return std::binary_search(state.parts.begin(),state.parts.end(),p.ordinal);
            };
            // Invalidate the group's old footprint before remove_if moves its body bindings.
            if(std::any_of(parts.begin(),parts.end(),[&](const Part& p){return !p.bodies.empty() && transferred(p);}))
                MarkGroup(previous);
            parts.erase(std::remove_if(parts.begin(),parts.end(),transferred),parts.end());
        }
        for(const auto& p:remote.parts)JoinWreck(p,remote.record);
        islands.push_back(std::move(remote));group=std::prev(islands.end());
    }
    if(!Valid(*group) || group->parts.size()!=state.parts.size())return false;
    if(!group->tracked)MarkGroup(*group,true);
    // A dropped wake packet can make a second sleeping pose the first evidence of a move. Clear the
    // old footprint now and let FollowRemote mark the corrected one after blending, once per change.
    if(group->navRest) {
        const auto same=[](Vec3 a,Vec3 b){return a.x==b.x && a.y==b.y && a.z==b.z;};
        if(!state.sleeping || !same(group->origin,state.origin) || group->yaw!=state.yaw ||
           !same(group->motion.centre,state.centre) || !same(group->motion.angles,state.angles)) {
            MarkGroup(*group);group->navRest=false;
        }
    }
    group->origin=state.origin;group->yaw=state.yaw;
    group->net=buildingnet::Arrive(state,snap || !showing ? nullptr : &shown);
    group->netMs=GameMs();group->tracked=true;group->still=false;
    const auto pose=buildingnet::Follow(group->net,0);
    group->motion.centre=pose.centre;group->motion.angles=pose.angles;group->motion.sleeping=state.sleeping;
    Show(*group);return true;
}
void WakeBuildingFloor(float x0,float z0,float x1,float z1) noexcept {
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    for(auto& group:islands)if(!group.remote && group.motion.sleeping) {
        const auto half=Extent(group.motion.half,group.motion.angles),p=BoxCentre(group.motion);
        if(p.x+half.x<x0 || p.x-half.x>x1 || p.z+half.z<z0 || p.z-half.z>z1)continue;
        WakeIsland(group);
    }
}
namespace {
struct Strike { WeakRef target;unsigned ordinal;Vec3 point,normal;float weight,speed; };
struct Shatter { WeakRef target;std::vector<std::uint32_t> parts;float weight,speed,ground;std::uint32_t retireId=0; };
struct Fx { unsigned record;int kind;Vec3 pos;float ground,weight,footX,footZ,speed,yaw; };
// What a step leaves to do after the motion lock is released: each may re-enter the structure (a support check, the
// collapse queue, the native release).
struct After {
    std::vector<Strike> strikes;
    std::vector<Shatter> shatters;
    std::vector<Fx> fx;
};
// An effect where the island meets something (impact: the contact point; settle: the face it rests on), which is also
// the surface its dust spreads on.
Fx Effect(const Island& g,int kind,Vec3 pos,float speed) {
    const auto half=Extent(g.motion.half,g.motion.angles);
    return {g.record,kind,pos,pos.y,g.mass,half.x*2.f,half.z*2.f,speed,g.yaw};
}
// Run before the all-asleep fast path. Only the host advances this clock; peers follow the usual
// motion samples and remove each part via the existing break journal, even if the final sample was lost.
void SinkResting(ULONGLONG now,After& after) {
    for(auto& g:islands) {
        if(g.remote || g.parts.empty() || g.shatter.Pending() || g.submergedVisual)continue;
        const bool already=g.sink.active;
        const bool done=g.sink.Advance(now,g.motion,g.floor,Cfg().buildingRubbleSeconds);
        if(!g.sink.active)continue;
        if(!already) {
            MarkGroup(g);g.navRest=false;
            WakeDependents(Key(g));
        }
        Show(g);
        if(!already || done || now-g.sink.lastSync>=100) {
            PublishGroup(g);
            g.sink.lastSync=now;
        }
        if(!done)continue;
        if(g.visualFall){g.submergedVisual=true;continue;}
        Shatter job{g.owner,{},g.mass,0,g.floor,g.id};
        for(const auto& p:g.parts)job.parts.push_back(p.ordinal);
        after.shatters.push_back(std::move(job));
    }
}
// Shatter islands that are due and have room for their debris, queued once each (failing that they fall on rigid).
// The building stays alive until the last physical group has been released.
void DueShatters(ULONGLONG now,After& after) {
    for(auto& g:islands) {
        if(g.remote || g.visualFall || g.parts.empty() || !g.shatter.Due(now))continue;
        if(!BuildingDebrisRoom(g.parts.size()))continue;   // over budget: the next frame, never dropped
        g.shatter.Queue();
        Shatter job{g.owner,{},g.mass,std::sqrt(Dot(g.motion.velocity,g.motion.velocity)),g.floor};
        for(const auto& p:g.parts)job.parts.push_back(p.ordinal);
        after.shatters.push_back(std::move(job));
    }
}
// The island the queued job came from is no longer pending: called just before its parts go, so the building's last
// shatter (and only that one) finds nothing pending and finishes the building.
void HandOver(const Shatter& job) {
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    for(auto& g:islands)if(g.owner.Is(job.target.Obj()) && g.shatter.queued &&
                           std::any_of(g.parts.begin(),g.parts.end(),[&](const Part& p){return p.ordinal==job.parts.front();}))
        g.shatter.Handed();
}
void Dispatch(const After& after) {
    for(const auto& hit:after.strikes)if(objref::ExistsHeld(hit.target.Ref()))
        BuildingStruck(hit.target.Obj(),hit.ordinal,hit.point,hit.normal,hit.weight,hit.speed);
    for(const auto& job:after.shatters)if(objref::ExistsHeld(job.target.Ref())) {
        if(job.retireId) {
            // A strike above can split this island. Never retire a newly detached piece by its previous id.
            std::lock_guard<std::recursive_mutex> lock(stateLock);
            if(std::none_of(islands.begin(),islands.end(),[&](const Island& g){
                return g.id==job.retireId && g.owner.Is(job.target.Obj()) && g.sink.active && !g.parts.empty();
            }))continue;
        } else HandOver(job);
        ShatterBuildingParts(job.target.Obj(),job.parts,job.weight,job.speed,job.ground,job.retireId!=0);
    }
    for(const auto& f:after.fx)
        BuildingCollapseFx(f.record,f.kind,f.pos,f.ground,f.weight,f.footX,f.footZ,f.speed,f.yaw);
}
// A moving island whose object still exists but lost some fixed bodies (removed without ForgetBuildingPart)
// keeps every other part exactly where it is now and goes on falling. Writing the original transform back
// would put a falling block in the air again as a standing part that no later check ever releases.
void DropLostParts(Island& island,std::vector<Island>& extra) {
    bool lost=false;
    for(auto p=island.parts.begin();p!=island.parts.end();) {
        const bool gone=std::any_of(p->bodies.begin(),p->bodies.end(),[](const Binding& b){return !Raw(b);});
        if(!gone){++p;continue;}
        if(Cfg().debug)Log("BUILDING record=%u part=%u lost its body while moving; the rest keep their pose",
                           island.record,p->ordinal);
        if(!lost)MarkGroup(island);
        RemoveVisual(*p);p=island.parts.erase(p);lost=true;
    }
    if(lost && !island.parts.empty())SplitRemaining(island,extra);
}
}
static void AdvanceBuildingMotion() noexcept {
    BuildingCollapseTick();
    const auto now=GameMs();
    ExpireVisuals(now);
    After after;
    std::unique_lock<std::recursive_mutex> lock(stateLock);
    if(islands.empty())return;
    std::vector<Island> extra;
    for(auto i=islands.begin();i!=islands.end();) {
        const bool alive=objref::ExistsHeld(i->owner.Ref()) && At<Byte*>(i->owner.Obj(),0x190)==i->preload;
        if(alive && !i->remote && (!i->motion.sleeping || i->sink.active))DropLostParts(*i,extra);
        if(!alive || i->parts.empty()) {
            // Never written back: a destroyed or reused object has no bodies of ours left to restore.
            if(!alive)MarkGroup(*i);
            WakeDependents(Key(*i));
            for(const auto& p:i->parts)RemoveVisual(p);
            for(const auto& p:i->attachments)RemoveVisual(p);
            i=islands.erase(i);
        } else ++i;
    }
    for(auto& piece:extra)islands.push_back(std::move(piece));
    FollowRemote(now);
    SinkResting(now,after);
    DueShatters(now,after);
    if(std::none_of(islands.begin(),islands.end(),[](const Island& g){return !g.remote && !g.motion.sleeping;})) {
        lock.unlock();
        Dispatch(after);
        return;
    }
    std::unordered_map<std::uint32_t,size_t> byKey;
    for(size_t k=0;k<islands.size();++k)if(const auto key=Key(islands[k]))byKey[key]=k;
    // Broadphase once for this step. The rotation-safe extent includes the distance that
    // can be travelled during the capped catch-up interval. Sleeping rubble remains solid.
    struct Range { size_t index;Vec3 p;float radius; };
    std::vector<Range> ranges;
    for(size_t k=0;k<islands.size();++k)if(!islands[k].remote && !islands[k].visualFall && !islands[k].sink.active) {
        const auto& body=islands[k].motion;
        ranges.push_back({k,BoxCentre(body),std::sqrt(Dot(body.half,body.half))+0.25f*std::sqrt(Dot(body.velocity,body.velocity))+0.5f});
    }
    std::sort(ranges.begin(),ranges.end(),[](const Range& a,const Range& b){return a.p.x-a.radius<b.p.x-b.radius;});
    std::vector<std::vector<size_t>> nearby(islands.size());
    for(size_t a=0;a<ranges.size();++a)for(size_t b=a+1;b<ranges.size();++b) {
        const auto& x=ranges[a];const auto& y=ranges[b];
        if(y.p.x-y.radius>x.p.x+x.radius)break;
        if(islands[x.index].motion.sleeping && islands[y.index].motion.sleeping)continue;   // settled rubble asks nothing
        const float reach=x.radius+y.radius;
        if(Dot(x.p-y.p,x.p-y.p)>reach*reach)continue;
        if(!islands[x.index].motion.sleeping)nearby[x.index].push_back(y.index);
        if(!islands[y.index].motion.sleeping)nearby[y.index].push_back(x.index);
    }
    // One step budget for all islands this frame, shared round-robin; distant ones step at half rate.
    float eye[3]{},look[3]{};
    const bool camera=CameraRay(eye,look);
    std::vector<size_t> awake;
    std::vector<float> distance2;
    for(size_t k=0;k<islands.size();++k) {
        auto& group=islands[k];
        if(group.remote || group.motion.sleeping || now<=group.lastStepMs){group.lastStepMs=now;continue;}
        awake.push_back(k);
        const Vec3 gap=BoxCentre(group.motion)-Vec3{eye[0],eye[1],eye[2]};
        distance2.push_back(camera ? Dot(gap,gap) : 0.f);
    }
    std::vector<Vec3> momentum(islands.size());
    int budget=kFrameStepBudget;
    stepCursor=StepFrame(distance2,stepCursor,budget,[&](size_t slot,int stride,int& left) {
        const size_t index=awake[slot];
        auto& group=islands[index];
        const float elapsed=static_cast<float>((std::min)(now-group.lastStepMs,ULONGLONG{250}))*0.001f;
        group.lastStepMs=now;
        const Vec3 at=BoxCentre(group.motion);
        const float a[]={at.x,group.placement.y+0.2f,at.z};
        if(!TerrainBuildingGround(a[0],group.placement.y,a[2],group.floor)) {
            const float rayEnd[]={a[0],a[1]-20.f,a[2]};float hit[3]{};
            if(MapRay(a,rayEnd,hit)>=0 && std::isfinite(hit[1]))group.floor=hit[1];
        }
        const float span=static_cast<float>(kStepSeconds)*static_cast<float>(stride);
        auto sweep=[&](const Query& q,Contact& out) {
            bool found=SweepFloor(group.floor,q,out);
            const Vec3 pivot=BuildingFrame(group,group.motion.pivotWorld);
            for(const Box& box:group.obstacles) {
                // A swept enclosure includes the empty corner below the rotating floor.
                // The pivot constraint already resolves this one supporting face.
                if(group.motion.pinned && CarriesPivot(box,pivot))continue;
                Contact c{};
                if(SweepBox(box.centre,box.half,q,c,group.yaw,group.placement,!box.passive) &&
                   (!found || c.fraction<out.fraction)) {
                    c.object=box.ordinal+1;found=true;out=c;
                }
            }
            const float v2=Dot(group.motion.velocity,group.motion.velocity);
            const float dt=v2>1.e-8f ? std::clamp(Dot(q.to-q.from,group.motion.velocity)/v2,0.f,span) : 0;
            for(size_t other:nearby[index]) {
                const auto& body=islands[other].motion;
                Query relative=q;relative.to=q.to-body.velocity*dt;
                Contact c{};
                if(SweepGroup(body,islands[other].record==group.record,relative,c) &&
                   (!found || c.fraction<out.fraction)) {
                    c.object=Key(islands[other]);c.velocity=body.velocity;found=true;out=c;
                }
            }
            return found;
        };
        const bool wasAsleep=group.motion.sleeping;
        if(group.navRest){MarkGroup(group);group.navRest=false;}
        const auto step=Step(group.motion,elapsed,left,sweep,stride);
        if(!step.steps)return;
        ++group.steps;
        Show(group);
        if(BuildingCollapseTraced())
            Log("BUILDING ISLAND record=%u part=%u y=%.2f at=(%.2f,%.2f) v=(%.2f,%.2f,%.2f) spin=(%.2f,%.2f,%.2f) hit=%08x speed=%.2f",group.record,
                group.parts.empty() ? 0u : group.parts.front().ordinal,group.motion.centre.y,group.motion.centre.x,group.motion.centre.z,
                group.motion.velocity.x,group.motion.velocity.y,group.motion.velocity.z,group.motion.spin.x,group.motion.spin.y,
                group.motion.spin.z,step.impact.object,step.impact.speed);
        if(!group.visualFall) {
            if(step.impact.speed>3.f)after.fx.push_back(Effect(group,2,step.impact.point,step.impact.speed));
            if(!wasAsleep && group.motion.sleeping) {
                MarkGroup(group);group.navRest=true;
                const auto half=Extent(group.motion.half,group.motion.angles);
                after.fx.push_back(Effect(group,3,BoxCentre(group.motion)-Vec3{0,half.y,0},0));
            }
            // A hard landing breaks a shatter island at once (DueShatters below).
            group.shatter.Landed(now,step.impact.speed,Cfg().buildingShatterSpeed);
        }
        if(step.impact.speed>2.f && (step.impact.object&kMovingObject)) {
            const auto hit=byKey.find(step.impact.object);
            if(hit!=byKey.end()) {
                auto& other=islands[hit->second];
                const float clampedSpeed=(std::min)(step.impact.speed,12.f);
                const float share=group.mass/(group.mass+other.mass);
                // Step() already reflected `group` along +normal; only transfer momentum to `other` along -normal.
                // Adding the same -normal impulse to `group` drove it back into `other`, launching debris like ragdolls.
                const Vec3 impulse=step.impact.normal*(-clampedSpeed*1.05f*share);
                momentum[hit->second]=momentum[hit->second]+impulse;
            }
        }
        // Landing on a standing part of the building is a load on it (BuildingStruck: its bearing contacts give way, or
        // it is crushed). Ground/terrain contacts settle the island normally. Dispatch after the pass; a hit can grow
        // the island list.
        if(!group.visualFall && step.impact.speed>2.f && step.impact.object && !(step.impact.object&kMovingObject))
            for(const Box& b:group.obstacles)if(step.impact.object==b.ordinal+1) {
                after.strikes.push_back({group.owner,b.ordinal,step.impact.point,step.impact.normal*(-1.f),group.mass,
                                         step.impact.speed});
                break;
            }
        if(++group.stepsSinceSync>=6 || group.motion.sleeping) {
            PublishGroup(group);
            group.stepsSinceSync=0;
        }
        if(Cfg().debug && (step.impact.speed>3.f || group.motion.sleeping))
            Log("BUILDING CONTACT record=%u parts=%zu speed=%.2f height=%.2f roll=%.2f pitch=%.2f asleep=%d on=%08x stride=%d",
                group.record,group.parts.size(),step.impact.speed,group.motion.centre.y,group.motion.angles.z,
                group.motion.angles.x,group.motion.sleeping,group.motion.restingOn,stride);
    });
    for(size_t k=0;k<islands.size();++k)if(Dot(momentum[k],momentum[k])>0.0001f) {
        islands[k].motion.velocity=islands[k].motion.velocity+momentum[k];
        islands[k].motion.quiet=0;islands[k].motion.turning=false;WakeIsland(islands[k]);
    }
    static ULONGLONG budgetLogMs=0;
    if(Cfg().debug && budget<=0 && now-budgetLogMs>=1000) {
        budgetLogMs=now;
        Log("BUILDING STEP budget=%d spent awake=%zu next=%zu",kFrameStepBudget,awake.size(),stepCursor);
    }
    DueShatters(now,after);
    lock.unlock();
    Dispatch(after);
}
void BuildingMotionTick() noexcept {
    AdvanceBuildingMotion();
    // Include the native shatters dispatched after integration, even if the last island disappeared.
    std::unique_lock<std::recursive_mutex> lock(stateLock);
    if(navAreas.empty())return;
    std::unordered_map<unsigned,NavArea> changed;
    changed.swap(navAreas);
    lock.unlock();
    for(const auto& entry:changed) {
        const auto& r=entry.second;
        navchanges::Changed(r.lo.x,r.lo.z,r.hi.x,r.hi.z);
    }
}
void ResetBuildingMotion(bool restore) noexcept {
    ResetBuildingCollapse();
    std::lock_guard<std::recursive_mutex> lock(stateLock);
    navAreas.clear();
    for(auto& group:islands) {
        // A partly released group can contain a missing wrapper. Retire
        // visual overrides only after restoring its remaining live bodies.
        if(restore && objref::ExistsHeld(group.owner.Ref()) && At<Byte*>(group.owner.Obj(),0x190)==group.preload)
            for(const auto& p:group.parts)for(const auto& b:p.bodies)if(Raw(b)){WriteBody(b,Delta{});BuildingWreckLeave(b.wrapper);}
        for(const auto& p:group.parts)RemoveVisual(p);
        for(const auto& p:group.attachments)RemoveVisual(p);
    }
    islands.clear();
    ResetBuildingWrecks();
    std::lock_guard<std::mutex> drawing(drawLock);
    draws.clear();hasDraws.store(false,std::memory_order_release);
}
}
