// Record only the visual output of drill.cpp in its standalone game-free tests.
#pragma once
namespace crew::gpufx {
inline int drillShimmers=0;
inline void GpuFxQueueHeatHaze(const float*,const float*,float,float,float) noexcept { ++drillShimmers; }
namespace shapes {
inline Handle drillBeams=0;
inline Beam lastDrillBeam{};
inline Handle Spawn(const Beam& b) noexcept { lastDrillBeam=b;return ++drillBeams; }
inline bool SetBeam(Handle h,const float* from,const float* to) noexcept {
    std::memcpy(lastDrillBeam.from,from,12);std::memcpy(lastDrillBeam.to,to,12);
    return h!=0;
}
inline bool Kill(Handle h) noexcept { return h!=0; }
}
}
