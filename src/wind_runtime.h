#pragma once
#include "wind_sound.h"

namespace crew {
// The driver advertises its offline launch before the first mission starts.
void WindInputSourceChanged() noexcept;
void WindTick() noexcept;
void ResetWind() noexcept;
namespace audio {
void SubmitWind(const wind::Frame& f) noexcept;
}
namespace gpufx {
// Simulation wind, independent of the local graphics and sound switches.
wind::Vec FlightWind(const float* local=nullptr) noexcept;
// Game-thread snapshot only. No game pointer is dereferenced on audio.
wind::Field WindAt(const float* at,const void* rider,const void* vehicle) noexcept;
struct AirReading {
    struct Row { float cell[3]{},sample[4]{}; };
    Row rows[2]{};
    unsigned count=0;
    float when=-1.f;
    void MoveOrigin(const float* delta) noexcept {
        for(unsigned j=0;j<count;++j)
            for(unsigned i=0;i<3;++i)rows[j].cell[i]+=delta[i];
    }
};
}
}
