// A render window binds only the pose arrays observed in that recording.
// The parallel portion reads pinned snapshots and fills private output.
// The owner alone writes the validated destinations, then restores them
// after the render fence. No Havok state or live bone record is written.
#pragma once
#include "snapshot.h"
#include "snapshot_blend.h"
#include "frame_rate_logic.h"
#include "fp_view.h"
#include "worker_pool.h"
#include <algorithm>
#include <cstring>

namespace crew::picture::poses {
using snapshot::BoneRow;
using snapshot::FrameView;
using snapshot::RootRow;
using snapshot::Section;

enum class Rig : std::uint8_t { Independent, Leader, Follower };

// One entry per current root, filled by the recording owner in the window.
// Empty entries describe invisible, deleted or unrecorded skeletons.
struct Observation {
    snapshot::ObjId owner{};
    std::uint32_t part=0,bones=0;
    const void* captured=nullptr;
    const void* recorded=nullptr;
    float* output=nullptr;
    Rig rig=Rig::Independent;
};
struct Counts {
    std::uint32_t rows=0,bound=0,rewritten=0,aliased=0,blended=0,asCur=0,wrong=0,faults=0;
};

class Table {
    struct Binding {
        float* target=nullptr;
        const BoneRow* previous=nullptr;
        std::uint32_t at=0,bones=0;
        Rig rig=Rig::Independent;
        bool dirty=false;
    };
    struct Span {std::uintptr_t start,end;std::uint32_t row;};
    std::vector<Binding> bindings_;
    std::vector<Span> spans_;
    std::vector<float> before_,after_;
    snapshot::RowIndex index_;
    std::uint32_t epoch_=0;
    std::uint32_t leader_=UINT32_MAX;
    bool validRig_=true,rigid_=false,written_=false;
    float alpha_=1.f,shift_[3]{};
    fpview::M4 delta_{};
    Counts counts_{};

    static bool Fits(const RootRow& row,std::uint32_t count) noexcept {
        return row.poseCount && row.poseOffset<count && row.poseCount<=count-row.poseOffset;
    }
    static bool Matches(const BoneRow* bones,const float* pose,std::uint32_t count) noexcept {
        for(std::uint32_t i=0;i<count;++i) {
            float expected[16];
            snapshot::ExpandBone(bones[i].m,expected);
            if(std::memcmp(pose+i*16,expected,sizeof expected))return false;
        }
        return true;
    }
    void RejectAlias(std::uint32_t i) noexcept {
        auto& b=bindings_[i];
        if(!b.target)return;
        b.target=nullptr;
        ++counts_.aliased;--counts_.bound;
        if(b.rig!=Rig::Independent)validRig_=false;
    }
    void VerifyUnique() noexcept {
        std::sort(spans_.begin(),spans_.end(),[](const Span& a,const Span& b){return a.start<b.start;});
        // Reject both ends of every overlap, including nested ranges.
        std::size_t widest=0;
        for(std::size_t i=1;i<spans_.size();++i) {
            const auto& last=spans_[widest];
            if(spans_[i].start<last.end) {
                RejectAlias(last.row);
                RejectAlias(spans_[i].row);
            }
            if(spans_[i].end>last.end)widest=i;
        }
    }
    bool RootDelta() noexcept {
        if(!validRig_ || leader_==UINT32_MAX)return false;
        const auto& b=bindings_[leader_];
        if(!b.target || !b.previous)return false;
        fpview::M4 prev,cur,inverse,shown;
        snapshot::ExpandBone(b.previous->m,prev.m);
        for(int k=0;k<3;++k)prev.m[12+k]+=shift_[k];
        std::memcpy(cur.m,&before_[b.at],sizeof cur.m);
        if(!framerate::InterpolateRigid(prev.m,cur.m,alpha_,shown.m,10.f,1.f) ||
           !fpview::InverseAffine(cur,&inverse))return false;
        delta_=fpview::Mul(inverse,shown);
        return true;
    }
    bool ShouldBlend(const Binding& b) const noexcept {
        return b.target && b.previous && (b.rig==Rig::Independent || rigid_);
    }
    static void Blend(void* ctx,std::uint32_t first,std::uint32_t end) noexcept {
        auto& t=*static_cast<Table*>(ctx);
        const __m128 weight=_mm_set1_ps(t.alpha_);
        for(auto i=first;i<end;++i) {
            const auto& b=t.bindings_[i];
            if(!t.ShouldBlend(b))continue;
            float* result=&t.after_[b.at];
            if(b.rig!=Rig::Independent) {
                framerate::MulBonesTo(&t.before_[b.at],result,b.bones,t.delta_.m);
                continue;
            }
            for(std::uint32_t k=0;k<b.bones;++k) {
                float pose[12];
                snapshot::BlendBone(b.previous[k].m,t.current_[t.rows_[i].poseOffset+k].m,weight,t.shift_,pose);
                snapshot::ExpandBone(pose,result+16*k);
            }
        }
    }

    const RootRow* rows_=nullptr;
    const BoneRow* current_=nullptr;
public:
    using Dispatch=int(*)(workers::Lane,std::uint32_t,std::uint32_t,workers::RangeFn,void*,workers::Fault*) noexcept;
    const Counts& Stats() const noexcept { return counts_; }
    float* TargetOf(std::uint32_t epoch,std::uint32_t row) const noexcept {
        return epoch && epoch==epoch_ && row<bindings_.size() ? bindings_[row].target : nullptr;
    }
    bool CopyRecorded(std::uint32_t epoch,std::uint32_t row,std::uint32_t bone,float* dst) const noexcept {
        if(!dst || !TargetOf(epoch,row) || bone>=bindings_[row].bones)return false;
        std::memcpy(dst,&before_[bindings_[row].at+bone*16],64);
        return true;
    }
    // Only the owner releases the snapshot lease, after Restore. Expired
    // addresses are forgotten without probing or writing them.
    void Discard() noexcept {
        bindings_.clear();spans_.clear();
        rows_=nullptr;current_=nullptr;epoch_=0;leader_=UINT32_MAX;
        validRig_=true;rigid_=written_=false;
    }
    bool Bind(const FrameView& view,std::uint32_t epoch,const Observation* observed,std::size_t n) {
        Discard();
        counts_={};
        if(!view || !epoch || !observed || n!=view.cur->Rows(Section::Roots))return false;
        const auto* roots=view.cur->Data<RootRow>(Section::Roots);
        const auto* bones=view.cur->Data<BoneRow>(Section::Poses);
        const auto size=view.cur->Rows(Section::Poses);
        if(!roots || !bones || !size)return false;
        const auto* prev=view.prev && view.gap>=1 && view.gap<=4 && !view.cur->Header().cutAll ? view.prev : nullptr;
        const auto* oldBones=prev ? prev->Data<BoneRow>(Section::Poses) : nullptr;
        index_.Build(prev);
        for(int k=0;k<3;++k)shift_[k]=prev ? static_cast<float>(prev->Header().origin[k]-view.cur->Header().origin[k]) : 0.f;
        bindings_.resize(n);spans_.reserve(n);
        before_.resize(std::size_t(size)*16);after_.resize(before_.size());
        counts_.rows=static_cast<std::uint32_t>(n);
        std::uint32_t cursor=0;
        for(std::uint32_t i=0;i<n;++i) {
            const auto& r=roots[i];
            const auto& o=observed[i];
            // Capture builds a non-overlapping, densely packed row stream.
            if(!Fits(r,size) || cursor!=r.poseOffset || r.poseCount>UINT32_MAX/16u-cursor) {
                Discard();return false;
            }
            cursor+=r.poseCount;
            if(!o.output || !o.owner || o.owner!=r.id || o.part!=r.part || !o.recorded ||
               o.captured!=o.recorded || o.bones!=r.poseCount) {
                if(o.rig!=Rig::Independent)validRig_=false;
                continue;
            }
            const auto start=reinterpret_cast<std::uintptr_t>(o.output);
            const auto bytes=std::size_t(o.bones)*64;
            if(start>UINTPTR_MAX-bytes || (start%alignof(float))) {
                if(o.rig!=Rig::Independent)validRig_=false;
                continue;
            }
            // Remember every live range, even one that fails the pose
            // comparison. Writing its alias would still alter that row.
            spans_.push_back({start,start+bytes,i});
            // Compare the prefix and the tail. A boarding pose or IK
            // overlay can start outside the first four joints.
            if(!Matches(bones+r.poseOffset,o.output,o.bones)) {
                ++counts_.rewritten;
                if(o.rig!=Rig::Independent)validRig_=false;
                continue;
            }
            auto& target=bindings_[i];
            target.target=o.output;target.rig=o.rig;
            target.at=r.poseOffset*16;target.bones=r.poseCount;
            std::memcpy(&before_[target.at],o.output,bytes);
            ++counts_.bound;
            if(oldBones && !(r.flags&(snapshot::kNew|snapshot::kCut))) {
                const auto* old=index_.Find(r);
                if(old && old->meshRow==r.meshRow && old->poseCount==r.poseCount &&
                   Fits(*old,prev->Rows(Section::Poses)))target.previous=oldBones+old->poseOffset;
            }
            if(o.rig==Rig::Leader) {
                if(leader_!=UINT32_MAX)validRig_=false;
                leader_=i;
            }
            if(o.rig!=Rig::Independent && !target.previous)validRig_=false;
        }
        VerifyUnique();
        epoch_=epoch;rows_=roots;current_=bones;
        return true;
    }
    bool Draw(std::uint32_t epoch,float alpha,Dispatch dispatch=&workers::ParallelFor) noexcept {
        if(!epoch || epoch!=epoch_){Discard();return false;}
        if(written_)Restore(epoch,false);
        counts_.blended=0;counts_.asCur=counts_.bound;
        if(!(alpha<1.f))return true;
        alpha_=alpha<0.f ? 0.f : alpha;
        rigid_=RootDelta();
        if(rigid_)for(const auto& b:bindings_)if(b.rig!=Rig::Independent && b.target &&
                std::memcmp(b.target,&before_[b.at],std::size_t(b.bones)*64)) {
            rigid_=false;break;  // never publish only the remaining parts of a player rig
        }
        if(dispatch(workers::Lane::Frame,counts_.rows,24,&Blend,this,nullptr)!=0) {
            // The workers only wrote private scratch. No partial frame
            // has reached a scene object, so current poses remain intact.
            ++counts_.faults;
            return false;
        }
        for(auto& b:bindings_)if(ShouldBlend(b)) {
            const auto bytes=std::size_t(b.bones)*64;
            if(std::memcmp(b.target,&before_[b.at],bytes))continue;
            std::memcpy(b.target,&after_[b.at],bytes);
            b.dirty=written_=true;
            ++counts_.blended;--counts_.asCur;
        }
        return true;
    }
    void Restore(std::uint32_t epoch,bool check) noexcept {
        if(!epoch || epoch!=epoch_){Discard();return;}
        if(!written_)return;
        std::uint32_t checked=0;
        for(auto& b:bindings_)if(b.dirty) {
            const auto bytes=std::size_t(b.bones)*64;
            const auto* original=&before_[b.at];
            const auto* shown=&after_[b.at];
            if(!std::memcmp(b.target,shown,bytes))std::memcpy(b.target,original,bytes);
            else {
                // A later independent writer owns the joints it changed.
                for(std::uint32_t k=0;k<b.bones*16;k+=16)
                    if(!std::memcmp(b.target+k,shown+k,64))std::memcpy(b.target+k,original+k,64);
            }
            if(check && checked++<64 && std::memcmp(b.target,original,bytes))++counts_.wrong;
            b.dirty=false;
        }
        written_=false;
    }
};
}  // namespace crew::picture::poses
