// Offline contract for the two native UI consumers. No hooks or live
// pointers. All state transitions belong to one owner, after the caller
// has synchronized with the render consumer (not merely the recorder).
#pragma once
#include "picture_modes.h"

namespace crew::picture::ui {

enum class Factor : unsigned { Unknown, Zero, One, Alpha=5, Inverse=6 };
struct Blend {
    Factor src,dst,srcAlpha,dstAlpha;
    // Only independent, full RGBA writes and additive equations are audited.
    bool add=true,addAlpha=true;
    unsigned writeMask=15;
};
inline constexpr Blend panel{Factor::Alpha,Factor::Inverse,Factor::One,Factor::Zero};
inline constexpr Blend glyph{Factor::Alpha,Factor::Inverse,Factor::Alpha,Factor::Inverse};
inline constexpr Blend straight{Factor::Alpha,Factor::Inverse,Factor::One,Factor::Inverse};
inline constexpr Blend premultiplied{Factor::One,Factor::Inverse,Factor::One,Factor::Inverse};
inline constexpr Blend opaque{Factor::One,Factor::Zero,Factor::One,Factor::Zero};
inline constexpr Blend nativeGlow{Factor::One,Factor::One,Factor::One,Factor::Zero};
inline constexpr Blend glow{Factor::One,Factor::One,Factor::Zero,Factor::One};

enum class Path { Reject, Single, Dual, Replay };
struct Evidence {
    bool known=false,isolated=false;
    bool writesObject=false,readsScene=false,otherOutputs=false;
    bool depthOrStencil=false,coverageDependsOnAlpha=false;
    bool boundedPremultiplied=false,alwaysOpaque=false;
    // Requires an independent second target and a shader that writes
    // the original fragment's alpha to it. No stock shader is assumed
    // to satisfy this, even when the device can blend two outputs.
    bool mirrorsAlpha=false;
    // A second traversal of the UI is forbidden. Replay can only issue
    // the same already frozen sequence with equivalent sample behaviour.
    bool frozenDraws=false,deterministic=false,sameCoverage=false;
};
struct Plan {
    Path path=Path::Reject;
    bool additiveTail=false,nonempty=false;
    constexpr Path Selected() const noexcept {return nonempty ? path : Path::Reject;}
    constexpr explicit Plan(Path requested) noexcept : path(requested) {}

    // Evaluate the complete ordered list before redirecting any draws.
    // Dual stores the additive term and the remaining destination weight
    // separately. Single can only encode weights equal to 1 - layer.a.
    constexpr bool Append(const Blend& b,const Evidence& e) noexcept {
        using F=Factor;
        const bool plain=e.known && e.isolated && !e.writesObject && !e.readsScene && !e.otherOutputs &&
            !e.depthOrStencil && !e.coverageDependsOnAlpha && b.add && b.addAlpha && b.writeMask==15;
        const bool overwrite=b.src==F::One && b.dst==F::Zero;
        const bool over=(b.src==F::Alpha || (b.src==F::One && e.boundedPremultiplied)) && b.dst==F::Inverse;
        const bool plus=(b.src==F::One || b.src==F::Alpha) && b.dst==F::One;
        const bool preserve=b.srcAlpha==F::Zero && b.dstAlpha==F::One;
        const bool replace=b.srcAlpha==F::One && b.dstAlpha==F::Zero;
        const bool coverage=b.srcAlpha==F::One && b.dstAlpha==F::Inverse;
        const bool squared=b.srcAlpha==F::Alpha && b.dstAlpha==F::Inverse;
        const bool single=(over && coverage) || (overwrite && replace && e.alwaysOpaque) || (plus && preserve);
        const bool affine=(over || overwrite || plus) && (coverage || squared || replace || preserve);
        const bool dual=path==Path::Dual && e.mirrorsAlpha;
        const bool replay=path==Path::Replay && e.frozenDraws && e.deterministic && e.sameCoverage;
        // Saturation before a later attenuation is not affine on UNORM.
        if(!plain || (additiveTail && !plus) || !((path==Path::Single && single) || (affine && (dual || replay))))
            path=Path::Reject;
        nonempty=true;
        additiveTail|=plus;
        return path!=Path::Reject;
    }
};

struct Target {
    std::uint64_t scene=0,device=0,colour=0;
    unsigned width=0,height=0,format=0,samples=0,quality=0;
    // A separate view identity covers the camera, player, clip and rect.
    std::uint64_t view=0,depth=0;
    constexpr bool Valid() const noexcept {
        // The tested linear RGBA8 render target, including the HUD's
        // standard sample pattern. The swap chain may be single-sample.
        return scene && device && colour && view && width && width<=16384 && height && height<=16384 && format==28 &&
               ((samples==1 && !quality) || (samples==8 && quality==0xffffffffu));
    }
    constexpr bool operator==(Target b) const noexcept {
        return scene==b.scene && device==b.device && colour==b.colour && width==b.width && height==b.height &&
               format==b.format && samples==b.samples && quality==b.quality && view==b.view && depth==b.depth;
    }
};

// Table is private to the owner. A render-side rejection must be handed
// back with the completion receipt. Scan even while drawing the stock UI.
class Restrictions {
    unsigned blocked_[32]{},used_=0;
    std::uint64_t last_=0;
    bool seen_=false,refused_=false;
public:
    bool Observe(unsigned type,std::uint64_t step,bool unsafe) noexcept {
        for(unsigned i=0;i<used_;++i)if(blocked_[i]==type) {
            last_=step;
            return false;
        }
        if(!unsafe)return false;
        seen_=true;last_=step;
        if(!type || used_==32) {refused_=true;return false;}
        blocked_[used_++]=type;
        return true; // report a newly seen class once
    }
    bool Blocked(std::uint64_t step) const noexcept {
        return refused_ || (seen_ && (step<last_ || step-last_<60));
    }
    Modes Filter(Modes modes,std::uint64_t step) const noexcept {
        if(Blocked(step))modes.ui=modes.app=modes.thread=false;
        return modes;
    }
};

enum class Action { Stock, Record, Reuse, Wait };
struct Window {
    bool active=false,exclusive=false,markersFrozen=false,vr=false,online=false;
};
// A provisional blend plan is not publication authority. A visible proof
// must cover every sample and resolved pixel of this exact target. Small
// RGB rounding is permitted, but a coverage or alpha change is not.
struct Comparison {
    std::uint64_t tested=0,visible=0;
    unsigned rgb=0,alpha=0,outside=0,missing=0;
    constexpr bool Matches(std::uint64_t count) const noexcept {
        return tested==count && visible && visible<=tested && rgb<=1 && !alpha && !outside && !missing;
    }
};
// A direct comparison on a transparent backdrop alone cannot establish
// alpha independence. In the panel/glyph subset a prior or subsequent
// replacement of destination alpha is sufficient at every affected sample.
struct ReplayCoverage {
    std::uint64_t tested=0,touched=0,reset=0,different=0;
    constexpr bool Independent(std::uint64_t n) const noexcept {
        return tested==n && touched && touched<=tested && touched==reset && !different;
    }
};
struct Receipt {
    unsigned epoch=0;
    bool cameraChildren=false,tree=false,stateRestored=false;
    Comparison samples{},resolved{};
    ReplayCoverage replay{};
};
class Cache {
    Target target_{};
    std::uint64_t step_=0,latest_=0;
    unsigned pending_=0;
    Path path_=Path::Reject;
    bool ready_=false;
public:
    // Step numbers can repeat over picture frames. The epoch identifies
    // this recording only. It must never be used to advance animation.
    Action Begin(Window w,Target target,std::uint64_t step,unsigned epoch,bool advanced,Path plan) noexcept {
        if(pending_)return Action::Wait;
        if(!(target_==target) || step<latest_ || path_!=plan)ready_=false;
        latest_=step;
        if(!w.active || !w.exclusive || !w.markersFrozen || w.vr || w.online ||
           !target.Valid() || !epoch || plan==Path::Reject) {
            ready_=false;
            return Action::Stock;
        }
        if(ready_ && step_==step)return Action::Reuse;
        if(!advanced) {ready_=false;return Action::Stock;}
        pending_=epoch;target_=target;step_=step;path_=plan;ready_=false;
        return Action::Record;
    }
    bool Finish(Receipt r) noexcept {
        if(!pending_ || r.epoch!=pending_ || !r.cameraChildren || !r.tree || !r.stateRestored)return false;
        pending_=0;
        const auto pixels=std::uint64_t(target_.width)*target_.height;
        const auto samples=pixels*target_.samples;
        ready_=r.samples.Matches(samples) && r.resolved.Matches(pixels) &&
            (path_!=Path::Replay || r.replay.Independent(samples));
        return ready_;
    }
    bool CanReleaseObjects() const noexcept {return !pending_;}
    bool CanCompose(Target t,std::uint64_t step) const noexcept {
        return ready_ && target_==t && step>=step_ && step-step_<=1;
    }
};
} // namespace crew::picture::ui
