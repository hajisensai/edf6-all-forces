// Each terrain owner serializes changes with its lock. Simulation may replace
// an image more than once before its record becomes writable at the frame fence.
#pragma once
#include <cstddef>
#include <cstdint>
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
} // namespace crew::landing
