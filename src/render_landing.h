// Each terrain owner serializes changes with its lock. Simulation may replace
// an image more than once before its record becomes writable at the frame fence.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cmath>
#include <unordered_map>
#include <cstring>
#include <memory>
#include <utility>

namespace crew::landing {
struct Look {
    float box[8]{},world[16]{},obb[16]{};
    bool visible=false,due=false;

    void Stage(const float* b,const float* w,const float* o,bool show) noexcept {
        std::memcpy(box,b,sizeof box);
        std::memcpy(world,w,sizeof world);
        std::memcpy(obb,o,sizeof obb);
        visible=show;
        due=true;
    }
    // L (the native leaf) and G (its private image) must agree on all
    // three transforms. Their mesh pointers and buffers are independent.
    void CopyTo(unsigned char* chunk) const noexcept {
        std::memcpy(chunk+0x10,box,sizeof box);
        std::memcpy(chunk+0x100,world,sizeof world);
        std::memcpy(chunk+0xB0,obb,sizeof obb);
    }
};

// Intrusive ownership avoids allocating during a swap or a loader-thread
// destructor. The unpublished suffix has no release date. In particular
// neither a large simulation clock nor a purge can release it.
template<typename T> struct Link {
    std::unique_ptr<T> next;
    std::uint64_t frame=0;
};
template<typename T> class Retirement {
    std::unique_ptr<T> head_;
    T* tail_=nullptr;
    T* held_=nullptr;
    std::size_t count_=0;

    void Pop() noexcept {
        auto first=std::move(head_);
        head_=std::move(first->retirement.next);
        if(!head_)tail_=nullptr;
        --count_;
    }
public:
    Retirement()=default;
    Retirement(const Retirement&)=delete;
    Retirement& operator=(const Retirement&)=delete;
    ~Retirement(){while(head_)Pop();}
    std::size_t Size() const noexcept {return count_;}
    bool HasHeld() const noexcept {return held_!=nullptr;}

    void Hold(std::unique_ptr<T>& candidate) noexcept {
        if(!candidate)return;
        T* const item=candidate.get();
        if(!held_)held_=item;
        (tail_?tail_->retirement.next:head_)=std::move(candidate);
        tail_=item;
        ++count_;
    }
    void Landed(std::uint64_t frame) noexcept {
        while(held_) {
            held_->retirement.frame=frame;
            held_=held_->retirement.next.get();
        }
    }
    template<typename Dispose>
    void Free(std::uint64_t now,std::uint64_t age,Dispose dispose) noexcept {
        while(head_.get()!=held_) {
            const auto at=head_->retirement.frame;
            if(now<at || now-at<age)break;
            dispose(*head_);
            Pop();
        }
    }
    void Free(std::uint64_t now,std::uint64_t age) noexcept {
        Free(now,age,[](T&) noexcept {});
    }
    template<typename Dispose>
    void FreeAll(Dispose dispose) noexcept {
        while(head_.get()!=held_){dispose(*head_);Pop();}
    }
    void FreeAll() noexcept {FreeAll([](T&) noexcept {});}
};
// Mesh records use a separate count; field leaves use only a chunk pointer.
// Values here are borrowed. Ownership stays in the placement or retirement list.
struct Target {
    unsigned char* geometry=nullptr;
    std::uint32_t count=0;
    bool mesh=false;
};
template<typename SetGeometry,typename SetCount>
inline void PointRecord(std::uint32_t current,const Target& desired,SetGeometry geometry,SetCount count) noexcept {
    // The host destructors must detach immediately. Use the smaller count
    // during that transition even though normal changes land after a fence.
    if(desired.count>current){geometry(desired.geometry);count(desired.count);}
    else {count(desired.count);geometry(desired.geometry);}
}

enum class Grow { kSame,kGrown,kMismatch };
// Native layout: two float4s for center / half extents, then an OBB made
// from the scaled matrix rows and the transformed center. Keep the fourth
// lanes of the box, and translate the OBB's last row by the center delta.
inline Grow GrowBox(float box[8],float obb[16],const float world[16],
                    const float lo[3],const float hi[3]) noexcept {
    float lower[3],upper[3];
    bool larger=false;
    for(unsigned i=0;i<3;++i) {
        if(!std::isfinite(lo[i]) || !std::isfinite(hi[i]) || lo[i]>hi[i] ||
           !std::isfinite(box[i]) || !std::isfinite(box[4+i]) || box[4+i]<0)return Grow::kMismatch;
        lower[i]=box[i]-box[4+i];upper[i]=box[i]+box[4+i];
        if(lo[i]<lower[i]){lower[i]=lo[i];larger=true;}
        if(hi[i]>upper[i]){upper[i]=hi[i];larger=true;}
    }
    if(!larger)return Grow::kSame;
    for(unsigned k=0;k<3;++k)for(unsigned i=0;i<3;++i) {
        const float a=obb[4*k+i],b=box[4+k]*world[4*k+i];
        if(!std::isfinite(a) || !(std::fabs(a-b)<=1e-3f*(1.f+std::fabs(a))))return Grow::kMismatch;
    }
    float next[16],center[3],half[3];
    std::memcpy(next+12,obb+12,4*sizeof(float));
    for(unsigned k=0;k<3;++k) {
        center[k]=(lower[k]+upper[k])*0.5f;
        half[k]=(upper[k]-lower[k])*0.5f;
        for(unsigned i=0;i<4;++i) {
            next[12+i]+=(center[k]-box[k])*world[4*k+i];
            next[4*k+i]=half[k]*world[4*k+i];
        }
    }
    for(float value:next)if(!std::isfinite(value))return Grow::kMismatch;
    std::memcpy(box,center,sizeof center);
    std::memcpy(box+4,half,sizeof half);
    std::memcpy(obb,next,sizeof next);
    return Grow::kGrown;
}

struct Draw {
    Target next,stock;
    std::size_t leaf=0;
    float lo[3]{},hi[3]{};
    bool bounds=false;
    void Include(const float point[3]) noexcept {
        for(unsigned i=0;i<3;++i) {
            if(!bounds || point[i]<lo[i])lo[i]=point[i];
            if(!bounds || point[i]>hi[i])hi[i]=point[i];
        }
        bounds=true;
    }
};

// One pending table per placement. Never retain a pointer into the
// placement itself. An address can be reused as soon as its owner leaves.
class Draws {
    std::unordered_map<unsigned char*,Draw> pending_;
public:
    Draw& Stage(unsigned char* key,Target next,Target stock,std::size_t leaf) {
        auto& job=pending_[key];
        job.next=next;job.stock=stock;job.leaf=leaf;
        return job;  // retain the union of every extent in this frame
    }
    void Cancel(unsigned char* key) noexcept {pending_.erase(key);}
    template<typename Write>
    void LeaveNow(Write write) noexcept {
        for(const auto& item:pending_)write(item.first,item.second.stock);
        pending_.clear();
    }
    template<typename Apply>
    void Land(Apply apply) noexcept {
        for(const auto& item:pending_)apply(item.first,item.second);
        pending_.clear();
    }
    bool Empty() const noexcept {return pending_.empty();}
};
} // namespace crew::landing
