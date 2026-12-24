#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ground_scorch_runtime.h"
#include "ground_scorch.h"
#include "terrain_destruct.h"
#include "heli.h"
#include "origin_shift.h"
#include <chrono>
#include <list>
#include <mutex>

namespace crew {
namespace {
struct BlastMark { float at[3],radius; };
struct Probe { float x,z,y=0.f; bool hit=false; };
struct Sampling {
    BlastMark mark{};
    std::array<Probe,81> probes{};
    std::size_t count=0,next=0;
};
// FX can arrive on another thread. All native physics reads and changes to the field itself run on the game tick.
std::mutex blastMutex,patchMutex;
bool accepting=false;
std::list<BlastMark> pending;
std::map<std::array<int,3>,std::list<BlastMark>::iterator> pendingBins;
float pendingCell=0.5f;
Sampling sampling;
scorch::Field field;
std::map<scorch::TileKey,std::shared_ptr<const scars::Patch>> patches;

std::array<int,3> Bin(const BlastMark& b) {
    std::array<int,3> key{};
    for(int i=0;i<3;++i)key[i]=static_cast<int>(std::floor(b.at[i]/pendingCell));
    return key;
}
void BinWaiting() {
    pendingBins.clear();
    for(auto it=pending.begin();it!=pending.end();) {
        const auto entry=pendingBins.emplace(Bin(*it),it);
        if(entry.second){++it;continue;}
        auto& previous=*entry.first->second;
        if(it->radius>previous.radius)previous=*it;
        it=pending.erase(it);
    }
}
void MergeWaiting() {
    pendingCell*=2.f;
    BinWaiting();
}

// The room's origin moved (origin_shift.h): the blasts waiting, the one being sampled and the field; what is drawn is
// made again from the field at once (a few a frame, as Tick does, would leave the ground bare meanwhile).
OriginShiftHook originShift([](const float* off) noexcept {
    {
        std::lock_guard<std::mutex> lock(blastMutex);
        for(BlastMark& b:pending)AddOffset(b.at,off);
        BinWaiting();
    }
    AddOffset(sampling.mark.at,off);
    for(std::size_t i=0;i<sampling.count;++i) {
        Probe& p=sampling.probes[i];
        p.x+=off[0];p.y+=off[1];p.z+=off[2];
    }
    field.MoveOrigin(off);
    std::lock_guard<std::mutex> lock(patchMutex);
    patches.clear();
    scorch::TileKey key{};
    std::shared_ptr<const scars::Patch> patch;
    while(field.PopDirty(key,patch))if(patch)patches[key]=std::move(patch);
});

bool BeginSampling() {
    {
        std::lock_guard<std::mutex> lock(blastMutex);
        if(pending.empty()){pendingCell=0.5f;return false;}
        sampling={};
        sampling.mark=pending.front();
        pendingBins.erase(Bin(sampling.mark));pending.pop_front();
    }
    auto& b=sampling.mark;
    // Only contact blasts burn the surface below. A large airburst does not paint the patch underneath.
    const float contact=std::min(0.8f,0.12f+b.radius*0.2f);
    float ground;
    if(ScorchGroundAt(b.at[0],b.at[1]+contact,b.at[2],b.at[1]-contact,&ground)) {
        b.at[1]=ground;
        scorch::Field::SamplePoints(b.at,b.radius,[&](float x,float z) {
            sampling.probes[sampling.count++]={x,z};
        });
    }
    return true;
}
}

void QueueGroundScorch(const float* at,float radius) noexcept {
    if(!at || !std::isfinite(radius) || !(radius>0.f))return;
    for(unsigned i=0;i<3;++i)if(!std::isfinite(at[i]) || std::fabs(at[i])>1000000.f)return;
    const BlastMark b{{at[0],at[1],at[2]},std::clamp(radius*0.65f,0.25f,32.f)};
    std::lock_guard<std::mutex> lock(blastMutex);
    if(!accepting)return;
    // Effects in the same spatial bin need just the largest pending probe. When the entire backlog is
    // saturated, coarsen pending positions as well. Keep a real observed position and radius per bin.
    const auto key=Bin(b);
    const auto old=pendingBins.find(key);
    if(old!=pendingBins.end()) {
        if(b.radius>old->second->radius)*old->second=b;
        return;
    }
    pending.push_back(b);
    pendingBins.emplace(key,std::prev(pending.end()));
    while(pending.size()>512)MergeWaiting();
}

void scorch::Scene(bool active) {
    {
        std::lock_guard<std::mutex> lock(blastMutex);
        accepting=active;pendingBins.clear();pending.clear();pendingCell=0.5f;
    }
    sampling={};
    field=Field{};
    std::lock_guard<std::mutex> lock(patchMutex);
    patches.clear();
}

void scorch::Tick() {
    const auto until=std::chrono::steady_clock::now()+std::chrono::microseconds(700);
    // Each sample is at most two map rays. Suspend even a single large explosion across frames.
    for(unsigned queries=0;queries<24 && std::chrono::steady_clock::now()<until;++queries) {
        if(!sampling.count) {
            if(!BeginSampling())break;
            continue;
        }
        auto& b=sampling.mark;
        auto& p=sampling.probes[sampling.next++];
        const float dx=p.x-b.at[0],dz=p.z-b.at[2];
        const float band=std::min(b.radius,0.35f+std::sqrt(dx*dx+dz*dz)*1.4f);
        p.hit=ScorchGroundAt(p.x,b.at[1]+band,p.z,b.at[1]-band,&p.y);
        if(sampling.next==sampling.count) {
            std::size_t cursor=0;
            field.Stamp(b.at,b.radius,[&](float,float,float* y){
                const auto& sample=sampling.probes[cursor++];*y=sample.y;return sample.hit;
            });
            sampling.count=0;
        }
    }
    // A resolution change may dirty every tile; publish a few per frame even during sustained firing.
    for(int n=0;n<4;++n) {
        TileKey key{};
        std::shared_ptr<const scars::Patch> patch;
        if(!field.PopDirty(key,patch))break;
        std::lock_guard<std::mutex> lock(patchMutex);
        if(patch)patches[key]=std::move(patch);
        else patches.erase(key);
    }
}

void scorch::AppendVisible(const scars::Frustum& view,scars::Visible& out) {
    std::lock_guard<std::mutex> lock(patchMutex);
    for(const auto& p:patches)if(view.Contains(*p.second))out.push_back(p.second);
}
}
