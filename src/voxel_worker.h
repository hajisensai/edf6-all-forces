// The voxel buildings' two threads, up while a mission has work for them. One makes what Havok has a part in, a job at a time in the
// order given (its memory and its shapes are asked for by one thread only). What a job needs `first` and Havok has no part in (a building
// taken up: its cells, its model cut to them, a tenth of a second and more) is the other's: else a hole in one building waited till a
// neighbour the same blast grazed was taken up (600 ms, NW_KITAGUNICITY, a building of 45000 cells).
#pragma once
#include "voxel_yard.h"
#include "voxel_runtime.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace crew::voxel {
class Worker {
public:
    // begins: on a thread as it starts (its priority). within: runs what it is given with the thread's Havok memory there; false: there is none.
    struct Seams {
        std::function<void()> begins;
        std::function<bool(const std::function<void()>&)> within;
        std::function<unsigned long()> id;
        std::function<void(const std::string&)> say;
    };
    explicit Worker(Seams seams) : seams_(std::move(seams)) {}
    ~Worker() { Stop(); }
    Worker(const Worker&)=delete;
    Worker& operator=(const Worker&)=delete;

    // Whether it can work: known a moment after it is asked for the first time.
    Able Ready() {
        if(broken_.load())return Able::no;
        Raise();
        return broken_.load() ? Able::no : up_.load() ? Able::yes : Able::unknown;
    }
    void Give(std::function<After()> job,std::function<void()> first) {
        if(broken_.load())return;
        Raise();
        if(broken_.load())return;
        {
            const std::lock_guard<std::mutex> own(lock_);
            if(first)firsts_.push_back({std::move(first),std::move(job)});
            else jobs_.push_back(std::move(job));
        }
        wake_.notify_all();
    }
    // Game thread: what is done, taken in.
    void Take() {
        std::vector<After> done;
        {
            const std::lock_guard<std::mutex> own(lock_);
            done.swap(done_);
        }
        for(After& a:done)if(a)a();
    }
    // What is on hand is waited out; the rest, and what none has taken in yet, is dropped.
    void Stop() noexcept {
        {
            const std::lock_guard<std::mutex> own(lock_);
            quit_=true;
        }
        wake_.notify_all();
        for(std::thread& t:thread_)if(t.joinable())t.join();
        firsts_.clear();jobs_.clear();done_.clear();
        broken_.store(false);up_.store(false);  // the next mission tries anew
    }
    // Those of the two at work now.
    int Busy(unsigned long* threads,int most) const noexcept {
        int n=0;
        for(int i=0;i<2 && n<most;++i)if(busy_[i].load())threads[n++]=id_[i].load();
        return n;
    }
    bool Broken() const noexcept { return broken_.load(); }
    void Break() noexcept { broken_.store(true); }     // any thread: the next Tick abandons the yard
private:
    struct First { std::function<void()> first;std::function<After()> job; };
    void Raise() {
        if(thread_[0].joinable() && thread_[1].joinable())return;
        quit_=false;
        try {
            if(!thread_[0].joinable())thread_[0]=std::thread([this] { Run(0,[this] { Jobs(); }); });
            if(!thread_[1].joinable())thread_[1]=std::thread([this] { Run(1,[this] { Firsts(); }); });
        } catch(const std::exception& e) {
            broken_.store(true);
            seams_.say(std::string("no thread: ")+e.what());
        }
    }
    void Run(int which,const std::function<void()>& all) noexcept {
        try {
            seams_.begins();
            id_[which].store(seams_.id());
            all();
        } catch(...) {
            busy_[which].store(false);
            broken_.store(true);
            try { seams_.say("a job could not be done"); } catch(...) {}
        }
    }
    void Jobs() {
        if(!seams_.within([this] {
            up_.store(true);
            for(;;) {
                std::function<After()> job;
                if(!Next(jobs_,&job))return;
                busy_[0].store(true);
                After after=job();
                job=nullptr;
                busy_[0].store(false);
                const std::lock_guard<std::mutex> own(lock_);
                done_.push_back(std::move(after));
            }
        })) {
            broken_.store(true);
            seams_.say("no Havok memory for it");
        }
    }
    void Firsts() {
        for(;;) {
            First f;
            if(!Next(firsts_,&f))return;
            busy_[1].store(true);
            f.first();
            f.first=nullptr;
            busy_[1].store(false);
            {
                const std::lock_guard<std::mutex> own(lock_);
                jobs_.push_back(std::move(f.job));
            }
            wake_.notify_all();
        }
    }
    template<class T> bool Next(std::deque<T>& of,T* out) {
        std::unique_lock<std::mutex> own(lock_);
        wake_.wait(own,[&] { return quit_ || !of.empty(); });
        if(quit_)return false;
        *out=std::move(of.front());
        of.pop_front();
        return true;
    }
    const Seams seams_;
    std::thread thread_[2];                     // the jobs', the firsts'
    std::mutex lock_;
    std::condition_variable wake_;
    std::deque<First> firsts_;
    std::deque<std::function<After()>> jobs_;
    std::vector<After> done_;
    bool quit_=false;
    std::atomic<bool> broken_{false},up_{false},busy_[2]{};
    std::atomic<unsigned long> id_[2]{};
};
}  // namespace crew::voxel
