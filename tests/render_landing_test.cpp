// Exercise the production post-fence chain and terrain handoff using a
// stand-in call site, not a GPU, a game process or a time-based test.
#include "frame_seam.h"
#include "render_landing.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <thread>

namespace {
unsigned checks=0,failures=0;
#define CHECK(c) do { ++checks; if(!(c)){++failures;std::printf("FAIL %d: %s\n",__LINE__,#c);} } while(0)
using crew::landing::Look;
using crew::landing::Retirement;
using Chunk=std::array<unsigned char,0x190>;
using Hook=void(__fastcall*)(void*);
Hook chainEntry=nullptr;
unsigned char target{};
bool verified=false,occupied=false;
unsigned sequence=0;
void Stream() noexcept {sequence=10*sequence+1;}
void Craters() noexcept {sequence=10*sequence+2;}
void Earlier(void* world) {
    CHECK(world==&target);
    sequence=10*sequence+3;
}
}

namespace crew {
unsigned char* image=&target;
void Log(const char*,...) noexcept {}
namespace perfprobe {
bool ChainCall(unsigned site,unsigned original,void* hook,void** next) noexcept {
    CHECK(site==0x11A3066 && original==0x119FB40);
    if(occupied)return false;
    *next=reinterpret_cast<void*>(&Earlier);
    chainEntry=reinterpret_cast<Hook>(hook);
    return true;
}
}
}
namespace edf {
bool Matches(const unsigned char* base,std::size_t offset,const unsigned char*,std::size_t bytes) noexcept {
    CHECK(base==&target && ((offset==0x11A3053 && bytes==8) || (offset==0x11A305F && bytes==7)));
    return verified;
}
}

namespace {
void Chain() {
    using namespace crew;
    CHECK(!FrameSeamReady() && !InstallFrameSeam());
    CHECK(!AddFrameSeam(nullptr));
    CHECK(AddFrameSeam(&Stream) && AddFrameSeam(&Stream) && AddFrameSeam(&Craters));
    CHECK(!InstallFrameSeam() && !chainEntry);
    verified=true;occupied=true;
    CHECK(!InstallFrameSeam() && !FrameSeamReady() && !chainEntry);
    occupied=false;
    CHECK(InstallFrameSeam() && FrameSeamReady() && chainEntry);
    CHECK(InstallFrameSeam() && !AddFrameSeam(&Craters));
    if(chainEntry){chainEntry(&target);chainEntry(&target);}
    CHECK(sequence==123123);
}

struct Image {
    crew::landing::Link<Image> retirement;
    unsigned version;
    std::shared_ptr<int> alive;
    explicit Image(unsigned v=0):version(v),alive(std::make_shared<int>(0)) {}
};
void Ownership() {
    Retirement<Image> queue;
    auto first=std::make_unique<Image>();
    auto a=first->alive;
    queue.Hold(first);
    CHECK(!first && a.use_count()==2 && queue.HasHeld());
    queue.Free(1000,3);queue.FreeAll();
    CHECK(queue.Size()==1 && a.use_count()==2);
    queue.Landed(10);
    auto second=std::make_unique<Image>();
    auto b=second->alive;
    queue.Hold(second);
    queue.Free(12,3);
    CHECK(a.use_count()==2 && b.use_count()==2);
    queue.Landed(11);
    CHECK(!queue.HasHeld());
    queue.Free(13,3);
    CHECK(a.use_count()==1 && b.use_count()==2 && queue.Size()==1);
    queue.Free(14,3);
    CHECK(b.use_count()==1 && !queue.Size());
    for(unsigned i=0;i<3;++i) {
        auto im=std::make_unique<Image>();
        queue.Hold(im);
    }
    queue.Landed(UINT64_MAX-1);
    auto held=std::make_unique<Image>();
    auto keep=held->alive;
    queue.Hold(held);
    queue.Free(UINT64_MAX,3);
    CHECK(queue.Size()==4);
    unsigned disposed=0;
    queue.FreeAll([&](Image&){++disposed;});
    CHECK(queue.Size()==1 && disposed==3 && keep.use_count()==2);
    queue.Landed(102);queue.FreeAll();
    CHECK(!queue.Size() && keep.use_count()==1);
}

void Stage(Look& look,unsigned version,bool show=true) {
    float box[8],world[16],obb[16];
    std::fill_n(box,8,float(2*version));
    std::fill_n(world,16,float(version));
    std::fill_n(obb,16,float(3*version));
    look.Stage(box,world,obb,show);
}
bool Match(const Chunk& chunk,unsigned version) {
    float values[16];
    for(unsigned i=1;i<=3;++i) {
        const unsigned n=i==2?8u:16u;
        std::memcpy(values,chunk.data()+(i==1?0x100:i==2?0x10:0xB0),n*sizeof(float));
        for(unsigned j=0;j<n;++j)if(values[j]!=float(i*version))return false;
    }
    return true;
}
void Copies() {
    Chunk native,clone;
    native.fill(42);clone.fill(171);
    Look next;
    Stage(next,123);
    next.CopyTo(native.data());next.CopyTo(clone.data());
    CHECK(Match(native,123) && Match(clone,123));
    for(std::size_t i=0;i<native.size();++i)
        if(!(i>=0x10 && i<0x30) && !(i>=0xB0 && i<0xF0) && !(i>=0x100 && i<0x140))
            CHECK(native[i]==42 && clone[i]==171);
    Stage(next,5);Stage(next,0,false);
    CHECK(!next.visible && next.due && Match(native,123));
    next.CopyTo(native.data());
    CHECK(Match(native,0));
}

void Frames() {
    constexpr unsigned frames=2000;
    Retirement<Image> old;
    auto current=std::make_unique<Image>();
    std::weak_ptr<int> drawn=current->alive;
    Chunk surface{},clone{};
    Look next;
    std::atomic<unsigned> request{0},complete{0};
    unsigned presented=0,drawErrors=0;
    // Two reads per draw, with the simulation in between. The markers
    // make a premature publish observable without racing the test itself.
    std::thread render([&] {
        for(unsigned turn=1;turn<=frames*2;++turn) {
            while(request.load(std::memory_order_acquire)<turn)std::this_thread::yield();
            for(unsigned n=0;n<4;++n)
                if(drawn.expired() || !Match(surface,presented) || !Match(clone,presented))++drawErrors;
            complete.store(turn,std::memory_order_release);
        }
    });
    const auto draw=[&](unsigned turn) {
        request.store(turn,std::memory_order_release);
        while(complete.load(std::memory_order_acquire)<turn)std::this_thread::yield();
    };
    unsigned version=0,publications=0;
    for(unsigned f=1;f<=frames;++f) {
        draw(2*f-1);
        for(unsigned n=0;n<f%4;++n) {
            old.Hold(current);
            current=std::make_unique<Image>(++version);
            Stage(next,version);
            old.Free(f,3);
        }
        draw(2*f);
        if(next.due) {
            next.CopyTo(surface.data());next.CopyTo(clone.data());
            next.due=false;
            drawn=current->alive;
            presented=current->version;
            ++publications;
        }
        old.Landed(f);
        CHECK(presented==version && !old.HasHeld() && Match(surface,version));
    }
    render.join();
    CHECK(!drawErrors && publications==1500 && presented==3000);
    old.Free(frames+3,3);CHECK(!old.Size());
}
}
int main() {
    Chain();Ownership();Copies();Frames();
    std::printf("render landing: %u checks, %u failures\n",checks,failures);
    return failures?1:0;
}
