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

void BlockPair() {
    using namespace crew::landing;
    unsigned char key{},narrow=1,wide=9,temporary=12;
    const Target stock{&narrow,1,true};
    Target record=stock;
    Draws updates;
    std::atomic<unsigned> issued{0},observed{0};
    unsigned disagreement=0;
    constexpr unsigned pairs=1000;
    std::thread render([&] {
        for(unsigned frame=1;frame<=pairs*2;++frame) {
            while(issued.load(std::memory_order_acquire)<frame)std::this_thread::yield();
            const auto before=(frame%2)?1u:9u;
            if(record.count!=before || record.count!=*record.geometry)++disagreement;
            observed.store(frame,std::memory_order_release);
        }
    });
    unsigned applied=0;
    const auto apply=[&](unsigned char* k,const Draw& update) {
        CHECK(update.next.mesh && k==&key);
        PointRecord(record.count,update.next,
            [&](unsigned char* geometry) {
                CHECK(record.count<=*geometry);
                record.geometry=geometry;
            },
            [&](std::uint32_t n) {
                CHECK(n<=*record.geometry);
                record.count=n;
            });
        ++applied;
    };
    for(unsigned frame=1;frame<=pairs*2;++frame) {
        updates.Stage(&key,{&temporary,12,true},stock,1);
        const Target next=(frame%2)?Target{&wide,9,true}:stock;
        updates.Stage(&key,next,stock,1);
        issued.store(frame,std::memory_order_release);
        while(observed.load(std::memory_order_acquire)<frame)std::this_thread::yield();
        updates.Land(apply);
        CHECK(record.count==next.count && record.geometry==next.geometry && updates.Empty());
    }
    render.join();
    CHECK(disagreement==0 && applied==2*pairs);
}

void Bounds() {
    using namespace crew::landing;
    // A rotated, translated model. Keep the two spare box lanes.
    const float world[]={0,0,1,0, 0,1,0,0, -1,0,0,0, 21,5,-3,1};
    const float authored[]={0,0,0,17, 1,2,3,19};
    const float start[]={0,0,1,0, 0,2,0,0, -3,0,0,0, 21,5,-3,1};
    float box[8],obb[16];
    std::memcpy(box,authored,sizeof box);std::memcpy(obb,start,sizeof obb);
    const float inside[]={0,1,-3},low[]={-5,-10,-1},high[]={2,1,4},last[]={6,7,1};
    obb[2]=2;
    CHECK(GrowBox(box,obb,world,inside,inside)==Grow::kSame);
    CHECK(GrowBox(box,obb,world,low,high)==Grow::kMismatch);
    CHECK(obb[2]==2 && !std::memcmp(box,authored,sizeof box));
    obb[2]=1;
    CHECK(!std::memcmp(obb,start,sizeof obb));
    CHECK(GrowBox(box,obb,world,low,high)==Grow::kGrown);
    CHECK(GrowBox(box,obb,world,last,last)==Grow::kGrown);
    CHECK(box[0]==.5f && box[1]==-1.5f && box[2]==.5f && box[3]==17);
    CHECK(box[4]==5.5f && box[5]==8.5f && box[6]==3.5f && box[7]==19);
    CHECK(obb[2]==5.5f && obb[5]==8.5f && obb[8]==-3.5f);
    CHECK(obb[12]==20.5f && obb[13]==3.5f && obb[14]==-2.5f && obb[15]==1);

    // Superseding the geometry must not discard the first expansion.
    unsigned char native{},one{},two{};
    const Target stock{&native,0,false};
    Draws staged;
    auto& first=staged.Stage(&native,{&one,0,false},stock,12);
    first.Include(low);first.Include(high);
    staged.Stage(&native,{&two,0,false},stock,12).Include(last);
    unsigned landed=0;
    staged.Land([&](unsigned char* owner,const Draw& change) {
        CHECK(owner==&native && change.leaf==12 && change.next.geometry==&two && change.bounds);
        float result[8],rotated[16];
        std::memcpy(result,authored,sizeof result);std::memcpy(rotated,start,sizeof rotated);
        CHECK(GrowBox(result,rotated,world,change.lo,change.hi)==Grow::kGrown);
        CHECK(!std::memcmp(result,box,sizeof result) && !std::memcmp(rotated,obb,sizeof rotated));
        ++landed;
    });
    CHECK(staged.Empty() && landed==1);
}

void LeaveBeforeLanding() {
    using namespace crew::landing;
    Draws staged;
    unsigned char oldGeometry{},nativeGeometry{},other{},at=99;
    const Target restore{&nativeGeometry,4,true};
    auto* live=&oldGeometry;
    unsigned count=12,writes=0;
    auto point=[&](unsigned char* record,Target state) {
        CHECK(record==&at);
        *record=42;live=state.geometry;count=state.count;++writes;
    };
    // Already absent from the placement's published map. The owner may
    // go away before the queued stock tuple is installed.
    staged.Stage(&at,restore,restore,1);
    staged.Stage(&other,{&oldGeometry,0,false},{&other,0,false},2);
    staged.Cancel(&other);
    staged.LeaveNow(point);
    CHECK(writes==1 && at==42 && live==&nativeGeometry && count==4 && staged.Empty());
    at=0xCC;
    staged.Land([&](unsigned char* record,const Draw& change){point(record,change.next);});
    CHECK(at==0xCC && writes==1);
    // Reuse the very same address. A canceled publication can never win.
    staged.Stage(&at,{&other,6,true},restore,8);
    staged.LeaveNow(point);
    CHECK(live==&nativeGeometry && count==4 && writes==2);
    Retirement<Image> old;
    auto item=std::make_unique<Image>(1);
    auto alive=item->alive;
    old.Hold(item);
    CHECK(old.HasHeld() && staged.Empty());
    old.Landed(501);old.Free(503,3);CHECK(alive.use_count()==2);
    old.Free(504,3);CHECK(alive.use_count()==1);
}
}
int main() {
    Chain();Ownership();Copies();Frames();BlockPair();Bounds();LeaveBeforeLanding();
    std::printf("render landing: %u checks, %u failures\n",checks,failures);
    return failures?1:0;
}
