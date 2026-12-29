#pragma once
// A one-shot heard for a time shorter than its recording (docs/plans/feature-wt-sound.md 「机炮」): an autocannon's round lasts
// about as long as the wait to the next one, or a long burst would pile a voice on a voice. Its last kCutFade is a
// raised-cosine fade to nothing (cut dead it would click). Pure: jetaudio.cpp plays it, tools/autocannon_render.cpp
// renders it, tests/autocannon_sound_test.cpp checks it.
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace crew::shotcut {
constexpr float kCutFade=0.4f;   // of the time played
// The frames of a `rate` recording of `frames` heard in `seconds` at playback rate `ratio`; no time given (0): all.
inline std::size_t Frames(std::size_t frames,float seconds,float ratio,float rate) noexcept {
    if(!(seconds>0.0f) || !(ratio>0.0f) || !(rate>0.0f))return frames;
    const double n=static_cast<double>(seconds)*ratio*rate;
    return n<static_cast<double>(frames) ? static_cast<std::size_t>(n) : frames;
}
// Frame `i` of `n`: its gain.
inline float Fade(std::size_t i,std::size_t n) noexcept {
    const float whole=static_cast<float>(n),from=whole*(1.0f-kCutFade),at=static_cast<float>(i);
    if(at<=from)return 1.0f;
    return at>=whole ? 0.0f : 0.5f+0.5f*std::cos(3.14159265f*(at-from)/(whole-from));
}
// The first `keep` frames of `pcm` (`channels` interleaved), faded out, into `out` (its room kept between shots).
inline void Cut(const std::vector<std::int16_t>& pcm,int channels,std::size_t keep,std::vector<std::int16_t>& out) {
    out.resize(keep*static_cast<std::size_t>(channels));
    for(std::size_t i=0;i<keep;++i) {
        const float g=Fade(i,keep);
        for(int c=0;c<channels;++c) {
            const std::size_t k=i*static_cast<std::size_t>(channels)+static_cast<std::size_t>(c);
            out[k]=static_cast<std::int16_t>(std::lround(static_cast<float>(pcm[k])*g));
        }
    }
}
}  // namespace crew::shotcut
