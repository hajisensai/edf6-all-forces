// The stock blast mark kept off the voxel buildings, and the soot in its place (voxel_mark.h).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "voxel_mark.h"
#include "gpufx/gpufx_shapes.h"
#include "memory.h"
#include "plugin_log.h"
#include "edf_layout.h"
#include "edf/patch.h"
#include <Windows.h>
#include <cstring>
#include <mutex>

namespace crew::voxel {
namespace {
using MarkFn=void(__fastcall*)(void* manager,const float* at,const float* way,const float* first,const float* last,float size,float life,float deep);
constexpr std::size_t kMark=0x2E7290;
constexpr std::size_t kMarkCalls[]={0x23CAFB,0x25DCE2,0x2E713C,0x2E7A0E,0x2E7C35};
MarkFn stock=nullptr;

std::mutex lock;                                // the blasts' effects come on any thread
bool wanted=false;
std::vector<MarkBox> boxes;
std::vector<SootAt> soots;
std::uint32_t kept=0,left=0;                    // since the mission began
SootSight sight;

bool Take(const float at[3],const float way[3],float size) {
    const std::lock_guard<std::mutex> own(lock);
    if(!wanted || !std::isfinite(at[0]+at[1]+at[2]+size))return false;
    if(!std::any_of(boxes.begin(),boxes.end(),[&](const MarkBox& b) { return MarkGap(b,at)<=size*kMarkCorner; })) {
        if(++left==1)Log("VOXEL MARK the first blast mark left as the stock's: at %.1f,%.1f,%.1f size=%.2f",at[0],at[1],at[2],size);
        return false;
    }
    if(++kept==1)Log("VOXEL MARK the first blast mark kept off a building: at %.1f,%.1f,%.1f size=%.2f",at[0],at[1],at[2],size);
    if(size<kLeastSoot)return true;
    for(const SootAt& s:MakeRoom(soots,at,size))gpufx::shapes::Kill(s.handle);
    gpufx::shapes::Soot s;
    std::memcpy(s.center,at,sizeof s.center);
    if(way)WallOf(way,s.wall);
    s.radius=size;s.seed=kept;
    SootAt made;made.handle=gpufx::shapes::Spawn(s);made.radius=size;
    std::memcpy(made.at,at,sizeof made.at);
    if(made.handle!=0)soots.push_back(made);
    return true;
}
void __fastcall MarkHook(void* manager,const float* at,const float* way,const float* first,const float* last,float size,float life,float deep) {
    bool ours=false;
    try { ours=at!=nullptr && size>0 && Take(at,way,size); } catch(...) {}
    if(!ours)stock(manager,at,way,first,last,size,life,deep);
}
}  // namespace

bool InstallMarks() noexcept {
    if(stock)return true;
    const auto calls=[](std::size_t site) noexcept {
        std::int32_t to=0;
        std::memcpy(&to,image+site+1,4);
        return image[site]==0xE8 && static_cast<std::int64_t>(site)+5+to==static_cast<std::int64_t>(kMark);
    };
    for(const std::size_t site:kMarkCalls)if(!calls(site)) {
        Log("HOOK voxel marks NOT installed: EDF.dll at %#zx is not what this was written for",site);
        return false;
    }
    stock=reinterpret_cast<MarkFn>(image+kMark);
    unsigned char before[std::size(kMarkCalls)][5];
    std::size_t done=0;
    for(const std::size_t site:kMarkCalls) {
        std::memcpy(before[done],image+site,5);
        bool changed=false;
        const bool ok=edf::RedirectCall(image+site,image+kMark,reinterpret_cast<void*>(&MarkHook),changed);
        if(changed)++done;
        if(!ok)break;
    }
    if(done==std::size(kMarkCalls)){Log("HOOK voxel marks installed: %zu calls",done);return true;}
    while(done) {                               // all or none; one that is running still has `stock`
        --done;
        unsigned char now[5];
        std::memcpy(now,image+kMarkCalls[done],5);
        edf::PatchCode(image+kMarkCalls[done],now,before[done],5);
    }
    Log("HOOK voxel marks NOT installed: a call could not be redirected; the others are as they were");
    return false;
}

void MarksOn(bool on) noexcept { const std::lock_guard<std::mutex> own(lock);wanted=on; }
void MarkBoxIn(const MarkBox& box) {
    const std::lock_guard<std::mutex> own(lock);
    for(MarkBox& was:boxes)if(was.building==box.building){was=box;return;}
    boxes.push_back(box);
}
void MarkIn(std::uint64_t building,const Pose& pose,const Origin::Box& where) { MarkBoxIn(MarkBoxOf(building,pose,where)); }
void MarkOut(std::uint64_t building) noexcept {
    const std::lock_guard<std::mutex> own(lock);
    boxes.erase(std::remove_if(boxes.begin(),boxes.end(),[&](const MarkBox& b) { return b.building==building; }),boxes.end());
}
void MarkShift(const float offset[3]) noexcept {
    const std::lock_guard<std::mutex> own(lock);
    for(int k=0;k<3;++k) {
        for(MarkBox& b:boxes)b.pose.position[k]+=offset[k];
        for(SootAt& s:soots)s.at[k]+=offset[k];
    }
    for(const SootAt& s:soots)gpufx::shapes::Move(s.handle,s.at);
}
void MarkClear() noexcept {
    const std::lock_guard<std::mutex> own(lock);
    if(kept || left)Log("VOXEL MARK kept off: %u blast marks, left as the stock's: %u; views with soot: %u, not drawn in: %u",kept,left,sight.views,sight.blind);
    for(const SootAt& s:soots)gpufx::shapes::Kill(s.handle);
    boxes.clear();soots.clear();kept=left=0;wanted=false;sight=SootSight{};
}
void MarkShown(bool on) noexcept { gpufx::shapes::ShowSoot(on); }
float MarkGpuMs() noexcept {
    const gpufx::shapes::SootSeen s=gpufx::shapes::TakeSoot();
    const std::lock_guard<std::mutex> own(lock);
    if(sight.Tell(s.views,s.blind))Log("VOXEL MARK no soot is drawn: the opaque pass has no target with the objects' ids (%u of %u views)",sight.blind,sight.views);
    return s.ms;
}

}  // namespace crew::voxel
