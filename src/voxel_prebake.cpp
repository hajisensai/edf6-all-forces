// voxel_prebake.h.
#include "voxel_prebake.h"
#include <algorithm>
#include <exception>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace crew::voxel {
namespace {
template<class T> std::size_t Of(const std::vector<T>& v) noexcept { return v.capacity()*sizeof(T); }
}  // namespace

std::size_t BytesOf(const Grid& g) noexcept {
    std::size_t n=Of(g.cells)+Of(g.health);
    if(const Forms* const f=g.forms.get())n+=Of(f->rows)+Of(f->x)+Of(f->form)+Of(f->first)+Of(f->parts)+Of(f->firstStand)+Of(f->stands)+Of(f->plates);
    return n;
}

Prebake::~Prebake() {
    {
        const std::lock_guard<std::mutex> own(lock_);
        quit_=true;
    }
    for(auto& w:wake_)w.notify_all();
    for(auto& t:thread_)if(t.joinable())t.join();
}

void Prebake::Begin(Make make) {
    End();
    const std::lock_guard<std::mutex> own(lock_);
    make_=std::move(make);
    if(!thread_[0].joinable())thread_[0]=std::thread([this] { Run(0); });
}

void Prebake::End() noexcept {
    std::unordered_map<std::uint32_t,One> was;          // freed out of the lock
    Make made;
    const std::lock_guard<std::mutex> own(lock_);
    ++map_;
    was.swap(all_);made.swap(make_);
    list_.clear();asked_.clear();
    bytes_=sizes_=0;sum_={};
}

void Prebake::Want(std::vector<std::uint32_t> nearest) {
    {
        const std::lock_guard<std::mutex> own(lock_);
        if(!make_)return;
        for(auto& [b,o]:all_)o.rank=UINT32_MAX;
        list_.clear();
        for(const std::uint32_t b:nearest) {
            One& o=all_[b];
            if(o.rank!=UINT32_MAX)continue;             // it stands in several places: the nearest says
            o.rank=static_cast<std::uint32_t>(list_.size());
            list_.push_back(b);
        }
    }
    wake_[0].notify_one();
}

Readback Prebake::Ask(std::uint32_t building,Made* out,std::string* why) {
    {
        const std::lock_guard<std::mutex> own(lock_);
        if(!make_){*why="there are none on this map";return Readback::refused;}
        One& o=all_[building];
        if(o.is==Is::refused){*why=o.why;return Readback::refused;}
        if(!o.asked && o.is!=Is::made){o.asked=true;o.since=Clock::now();++sum_.asked;if(o.is==Is::waiting)asked_.push_back(building);}
        for(int i=1;i<lanes_ && asked_.size()>static_cast<std::size_t>(idle_);++i)if(!thread_[i].joinable()){++idle_;thread_[i]=std::thread([this,i] { Run(i); });}
        if(o.is==Is::made) {
            *out=o.made;
            if(o.asked){o.asked=false;Trim(UINT32_MAX);}
            return Readback::ready;
        }
    }
    wake_[1].notify_one();
    return Readback::waiting;
}

Prebake::Sum Prebake::Count() const {
    const std::lock_guard<std::mutex> own(lock_);
    Sum s=sum_;
    s.bytes=bytes_;
    for(const auto& [b,o]:all_)s.kept+=o.is==Is::made ? 1u : 0u;
    return s;
}

int Prebake::Busy(unsigned long* threads,int most) const noexcept {
    int n=0;
    for(const auto& a:at_)if(const unsigned long id=a.load();id!=0 && n<most)threads[n++]=id;
    return n;
}

void Prebake::Forget(std::unordered_map<std::uint32_t,One>::iterator it) {
    bytes_-=it->second.made->bytes;
    it->second.made.reset();
    it->second.is=Is::waiting;
}
// Down to the limit: the farthest first, never one that is asked for.
void Prebake::Trim(std::uint32_t but) {
    while(bytes_>most_) {
        auto worst=all_.end();
        for(auto it=all_.begin();it!=all_.end();++it)
            if(it->second.is==Is::made && !it->second.asked && it->first!=but && (worst==all_.end() || it->second.rank>worst->second.rank))worst=it;
        if(worst==all_.end())return;
        Forget(worst);
    }
}

bool Prebake::Next(bool asked,std::uint32_t* building) {
    if(!make_)return false;
    if(asked) {
        while(!asked_.empty()) {
            *building=asked_.front();asked_.pop_front();
            if(all_[*building].is==Is::waiting)return true;
        }
        return false;
    }
    for(const std::uint32_t b:list_) {
        if(all_[b].is!=Is::waiting)continue;
        // Room for one more of the usual size, or one farther off that makes room for it. Else the nearest are here, and that is all.
        const std::size_t usual=sum_.made!=0 ? sizes_/sum_.made : 0;
        if(bytes_+usual>most_) {
            auto worst=all_.end();
            for(auto it=all_.begin();it!=all_.end();++it)
                if(it->second.is==Is::made && !it->second.asked && (worst==all_.end() || it->second.rank>worst->second.rank))worst=it;
            if(worst==all_.end() || worst->second.rank<=all_[b].rank)return false;
            Forget(worst);
        }
        *building=b;
        return true;
    }
    return false;
}

void Prebake::Run(int lane) noexcept {
    const bool asked=lane!=0;
    if(raise_)raise_();
    std::unique_lock<std::mutex> own(lock_);
    while(!quit_) {
        std::uint32_t b=0;
        if(!Next(asked,&b)){wake_[asked].wait(own);continue;}
        if(asked)--idle_;
        all_[b].is=Is::making;
        const std::uint32_t map=map_;
        const Clock::time_point from=Clock::now();
        Made made;
        std::string why;
        {
            const Make make=make_;
            own.unlock();
            at_[lane].store(GetCurrentThreadId());
            try { made=make(b,&why); }
            catch(const std::exception& e) { made.reset();why=e.what(); }
            at_[lane].store(0);
        }
        if(!made && why.empty())why="nothing came of it";
        const Clock::duration took=Clock::now()-from;
        own.lock();
        if(map==map_) {
            One& o=all_[b];
            o.is=made ? Is::made : Is::refused;
            sum_.worstMs=(std::max)(sum_.worstMs,std::chrono::duration<double,std::milli>(took).count());
            if(o.asked)sum_.worstAskedMs=(std::max)(sum_.worstAskedMs,std::chrono::duration<double,std::milli>(Clock::now()-o.since).count());
            if(made){++sum_.made;bytes_+=made->bytes;sizes_+=made->bytes;}
            else{++sum_.refused;o.why=std::move(why);}
            o.made=std::move(made);
            Trim(UINT32_MAX);
        }
        if(asked)++idle_; else wake_[0].wait_for(own,took,[&] { return quit_; });
    }
}

}  // namespace crew::voxel
