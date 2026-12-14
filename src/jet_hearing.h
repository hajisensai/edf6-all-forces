#pragma once
#include "jet_mix.h"
#include "sound_engine.h"
#include "sound_place.h"
#include "worker_pool.h"

namespace crew::jetmix {
// What one jet is heard as now: from its trail, the sample whose sound reaches the camera now (engine::Retarded).
struct Hearing {
    const engine::Sample* r=nullptr;
    SoundPlace p{};
    float cone=0.0f,farGain=1.0f,doppler=1.0f;
    engine::Inputs in{};                     // its sample's, with the listener's own (speed_relative, Direction)
    float rel[3]{};                          // its velocity against the camera's (m/s)
    int n=0;
    engine::Heard h[engine::kMostEventLayers];
    float loud=0.0f;
    int need=0;
};
// Owned by the mixer, frozen until Run joins. Only the output for
// this source is writable. No game object, voice or handle is needed.
struct Source {
    const engine::Trail* trail;
    const engine::Event* event;
    Hearing* output;
    float level;
};
struct Batch {
    const Source* sources;
    int count;
    const float* listener;
    const float* velocity;
    std::uint64_t ms;
    float reach;
    int grain;
};

inline void Calculate(const Batch& batch,const Source& src) noexcept {
    auto& h=*src.output;
    h.r=engine::Retarded(*src.trail,batch.listener,batch.ms);
    h.n=0;h.loud=0;h.need=0;
    if(!h.r)return;
    h.p=soundplace::Place(batch.listener,batch.velocity,h.r->pos,h.r->vel);
    h.cone=engine::ConeAngle(h.r->nose,h.p.toCamera);
    h.in=h.r->in;
    for(int k=0;k<3;++k)h.rel[k]=h.r->vel[k]-batch.velocity[k];
    h.in.v[engine::kSpeedRel]=std::sqrt(soundplace::Dot(h.rel,h.rel));
    h.in.v[engine::kDirection]=std::atan2(std::fabs(h.p.side),h.p.front)*57.29578f;
    h.n=engine::Hear(*src.event,h.in,h.p.distance,h.cone,h.h);
    h.farGain=FarGain(src.event->maxD,h.p.distance,batch.reach);
    h.doppler=engine::Doppler(*src.event,h.p.doppler,h.cone);
    float sum=0.0f;
    for(int k=0;k<h.n;++k)sum+=h.h[k].gain;
    h.loud=src.level*h.farGain*sum;
    for(int k=0;k<h.n;++k)h.need+=src.level*h.farGain*h.h[k].gain>=engine::kCloseGain ? 1 : 0;
}
inline void Part(void* data,int index) noexcept {
    const auto& batch=*static_cast<const Batch*>(data);
    const int first=index*batch.grain;
    const int end=(std::min)(first+batch.grain,batch.count);
    for(int i=first;i<end;++i)Calculate(batch,batch.sources[i]);
}
inline int Prepare(Batch& batch,bool parallel) noexcept {
    int faults=0;
    if(parallel && batch.count>0) {
        faults=workers::Run(&Part,&batch,(batch.count+batch.grain-1)/batch.grain);
        if(!faults)return 0;
    }
    // No external effects before the join. Repeating every row after a
    // worker fault is safe and leaves the mixer's outer SEH in charge.
    for(int i=0;i<batch.count;++i)Calculate(batch,batch.sources[i]);
    return faults;
}
} // namespace crew::jetmix
