// High-load throttling and update decimation for pure visual particles (ParticleObject & LineParticleObject).
// Both are client-only xgs::game::SceneObject subclasses whose slot-5 OnUpdate enqueues a worker lambda
// that advances the emitter and self-deletes via 0x118A1B0 when aliveCount == 0 && emitting == 0.
// Addresses: EDF.dll TimeDateStamp 0x678CCB46.
#pragma once
#include <cstddef>
#include <cstdint>

namespace crew::particle_throttle {

// Stock EDF.dll vtable slot 5 (OnUpdate) entries and target functions.
constexpr unsigned kParticleVtableSlot5=0x17A8FB0;
constexpr unsigned kParticleOnUpdate=0x302660;
constexpr std::size_t kParticleEmitting=0x1F0;
constexpr std::size_t kParticleAliveCount=0x330;

constexpr unsigned kLineParticleVtableSlot5=0x17A8868;
constexpr unsigned kLineParticleOnUpdate=0x2F33B0;
constexpr std::size_t kLineParticleEmitting=0x1F0;
constexpr std::size_t kLineParticleAliveCount=0x2E0;

// Maximum decimation stride under extreme load: every particle object still advances at least once every 4 steps
// so lifetimes always progress and objects never stall permanently.
constexpr unsigned kMaxStride=4;

struct Settings {
    bool enabled=true;
    unsigned softCap=600;
    unsigned hardCap=1800;
};

struct Decision {
    bool stopEmitting=false;   // clear obj+0x1F0 so excess emitters finish cleanly
    bool skipUpdate=false;     // skip enqueuing OnUpdate this step
    unsigned stride=1;
};

struct Stats {
    unsigned long long total=0;
    unsigned long long ran=0;
    unsigned long long skipped=0;
    unsigned long long capped=0;
    unsigned peakPerStep=0;
};

inline unsigned StepStride(unsigned prevStepCount,unsigned softCap) noexcept {
    if(!softCap || prevStepCount<=softCap)return 1;
    const unsigned ratio=prevStepCount/softCap;
    if(ratio<=1)return 2;
    if(ratio==2)return 3;
    return kMaxStride;
}

inline unsigned HashAddress(std::uintptr_t addr) noexcept {
    std::uint64_t x=static_cast<std::uint64_t>(addr>>4);
    x^=x>>33;
    x*=0xff51afd7ed558ccdull;
    x^=x>>33;
    return static_cast<unsigned>(x);
}

inline bool ShouldRunUpdate(std::uintptr_t addr,unsigned stepIndex,unsigned stride) noexcept {
    if(stride<=1)return true;
    return ((HashAddress(addr)+stepIndex)%stride)==0;
}

class Controller {
public:
    void Reset() noexcept {
        scene_=nullptr;
        hasStep_=false;
        currentStep_=0;
        stepIndex_=0;
        seenThisStep_=0;
        prevStepCount_=0;
        stats_=Stats{};
    }

    // Evaluate one particle object's OnUpdate call on the game thread.
    // `emitting` is the object's current +0x1F0 flag; `aliveCount` is its active particle count (+0x330 / +0x2E0).
    Decision OnUpdate(std::uint64_t gameStep,std::uintptr_t objAddr,bool emitting,std::int64_t aliveCount,
                      const Settings& cfg,const void* scene=nullptr) noexcept {
        // A different scene (or the same allocation restarted at step zero) has its own budget.
        if(scene!=scene_ || gameStep<currentStep_) {
            scene_=scene;
            hasStep_=false;
            prevStepCount_=0;
            stepIndex_=0;
        }
        if(!hasStep_ || gameStep!=currentStep_) {
            if(hasStep_) {
                prevStepCount_=seenThisStep_;
                if(seenThisStep_>stats_.peakPerStep)stats_.peakPerStep=seenThisStep_;
                ++stepIndex_;
            }
            hasStep_=true;
            currentStep_=gameStep;
            seenThisStep_=0;
        }
        const unsigned order=++seenThisStep_;
        if(order>stats_.peakPerStep)stats_.peakPerStep=order;
        ++stats_.total;

        Decision d{};
        if(!cfg.enabled) {
            ++stats_.ran;
            return d;
        }

        if(cfg.hardCap && order>cfg.hardCap && emitting) {
            d.stopEmitting=true;
            emitting=false;
            ++stats_.capped;
        }

        // The native worker advances ages only when it runs. Skipping a
        // fading particle extends its lifetime (up to 4x), keeping its draw,
        // culling and scene-list entry alive. Throttle active emitters only.
        if(!emitting && (!d.stopEmitting || aliveCount<=0)) {
            ++stats_.ran;
            return d;
        }

        const unsigned load=prevStepCount_>order ? prevStepCount_ : order;
        d.stride=StepStride(load,cfg.softCap);
        if(!ShouldRunUpdate(objAddr,stepIndex_,d.stride)) {
            d.skipUpdate=true;
            ++stats_.skipped;
            return d;
        }
        ++stats_.ran;
        return d;
    }

    Stats TakeStats() noexcept {
        const Stats out=stats_;
        stats_=Stats{};
        return out;
    }

    unsigned PrevStepCount() const noexcept { return prevStepCount_; }
    unsigned SeenThisStep() const noexcept { return seenThisStep_; }

private:
    const void* scene_=nullptr;
    bool hasStep_=false;
    std::uint64_t currentStep_=0;
    unsigned stepIndex_=0;
    unsigned seenThisStep_=0;
    unsigned prevStepCount_=0;
    Stats stats_{};
};

}  // namespace crew::particle_throttle
