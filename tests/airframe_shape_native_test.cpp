// Exercise the production flight-body constructor's geometry path with the
// game's own box/compound factory, dispatch table and reference routines.
#define NOMINMAX
#include "airframe_shape.h"
#include "airframe_shape_logic.h"
#include "voxel_havok_shape.h"
#include "config.h"
#include "netprobe.h"
#include "havok_shape_fixture.h"
#include "terrain_destruct_logic.h"

namespace crew {
Config options;
bool offline=false;
const Config& Cfg() noexcept {return options;}
bool ConfirmedOfflineSession() noexcept {return offline;}
}

namespace {
using namespace havok_fixture;
using namespace crew::airframe;
using crew::voxel::Block;
namespace native=crew::voxel::havok;
namespace hk=terraindig::hk;
std::int32_t Count(void* p) {return crew::At<std::int32_t>(p,hk::kCompoundCount);}
std::int64_t Refs(void* p) {return crew::At<std::int64_t>(p,0x10);}

Box Bounds(const void* p) {
    const auto* methodsBase=crew::At<const Byte*>(crew::image,0x20F1930);
    using FnBox=void(__fastcall*)(const void*,const float*,float*);
    const auto read=crew::At<FnBox>(methodsBase,0x18+0x100*hk::kTypeCompound);
    alignas(16) const float pose[]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    alignas(16) float ext[8]{};
    read(p,pose,ext);
    return {{ext[0],ext[1],ext[2]},{ext[4],ext[5],ext[6]}};
}

std::vector<Block> Aircraft() {
    std::vector<Block> parts;
    for(int i=0;i<26;++i)for(int j=-6;j<=6;++j) {
        const float x=float(j),z=float(i)-13.f;
        const float h=(j && i>4 && i<19) ? .4f : 1.5f;
        parts.push_back({{x,-h,z},{x+.99f,h,z+.98f},{},0,{}});
    }
    return parts;
}

void Verify() {
    native::Shapes shapes;
    const char* reason=nullptr;
    auto parts=Aircraft();
    void* fine=shapes.Make(parts,&reason);
    Check(fine && !reason && Count(fine)==338,"native detailed shape");
    if(!fine)return;
    const auto fineCount=Refs(fine);
    const auto before=Bounds(fine);
    crew::offline=true;
    Check(!CoarseFor(fine),"default off");
    crew::options.airframeCoarseShape=true;
    crew::options.enabled=false;
    Check(!CoarseFor(fine),"disabled plugin must not replace a shape");
    crew::options.enabled=true;
    crew::offline=false;Check(!CoarseFor(fine),"no cover for network or unknown session");
    crew::offline=true;
    Check(!CoarseFor(nullptr),"no input");
    void* first=CoarseFor(fine);
    Check(first && first!=fine && Count(first)>0 && Count(first)<=16,"bounded native shape");
    if(!first){native::Release(fine);return;}
    const auto after=Bounds(first);
    float drift=0;
    for(int i=0;i<3;++i) {
        drift=(std::max)(drift,std::abs(before.low[i]-after.low[i]));
        drift=(std::max)(drift,std::abs(before.high[i]-after.high[i]));
    }
    std::printf("before=%d after=%d max boundary error %.6f m\n",Count(fine),Count(first),drift);
    Check(drift<=.03f && Valid(before) && Valid(after),"native flight bounds within 3 cm");
    Check(Refs(first)==2 && Refs(fine)==fineCount,"cache and caller own the cover, no pin on original");
    void* next=CoarseFor(fine);
    Check(next==first && Refs(first)==3,"cached shape has one more owner");
    native::Release(next);
    crew::options.airframeCoarseShape=false;
    Check(!CoarseFor(fine) && Refs(first)==2,"live disable bypasses a warm cache");
    crew::options.airframeCoarseShape=true;
    crew::offline=false;
    Check(!CoarseFor(fine) && Refs(first)==2,"offline check precedes cache hits");
    crew::offline=true;
    Reset();Reset();
    Check(Refs(first)==1 && Count(first)<=16,"old body survives cache reset");
    next=CoarseFor(fine);
    Check(next && next!=first && Count(next)==Count(first),"rebuild with previous aircraft still alive");
    native::Release(first);
    SceneOver();SceneOver();
    Check(next && Refs(next)==1 && Count(next)<=16,"group release only drops the cache reference");
    native::Release(next);
    Reset();

    parts.front().low[0]=-65.f;
    void* deck=shapes.Make(parts,&reason);
    Check(deck && !CoarseFor(deck) && !CoarseFor(deck) && Refs(deck)==1,"keep large decks and never retain a borrowed hull");
    parts.resize(16);
    parts.front().low[0]=-6.f;
    void* compact=shapes.Make(parts,&reason);
    Check(compact && !CoarseFor(compact) && Refs(compact)==1,"compact shape unchanged");
    Reset();
    native::Release(compact);native::Release(deck);
    const auto* p=static_cast<Byte*>(fine);
    const auto off=hk::Rd<std::int64_t>(p,hk::kCompoundRel);
    auto* flags=static_cast<Byte*>(fine)+hk::kCompoundRel+off+hk::kInstanceFlags;
    std::uint16_t original=0;
    std::memcpy(&original,flags,sizeof(original));
    const auto bad=static_cast<std::uint16_t>(original|hk::kInstanceScaled);
    std::memcpy(flags,&bad,sizeof(bad));
    Check(!CoarseFor(fine),"do not partially build an unsupported scale");
    std::memcpy(flags,&original,sizeof(original));
    Reset();
    // An overfull cache cannot evict a live body or create an
    // untracked reference. The next mission gets the full budget.
    void* retained=CoarseFor(fine);
    Check(retained && Refs(retained)==2,"first slot populated");
    std::array<void*,64> extra{};
    for(std::size_t i=0;i<extra.size();++i) {
        extra[i]=shapes.Make(parts,&reason);
        Check(extra[i] && !CoarseFor(extra[i]) && Refs(extra[i])==1,"small shapes remain borrowed");
    }
    next=CoarseFor(fine);
    Check(retained && next==retained && Refs(retained)==3,"full cache retains earlier entries");
    native::Release(next);
    void* more=shapes.Make(Aircraft(),&reason);
    Check(more && !CoarseFor(more),"cache capacity retains an untracked flight body in full detail");
    Reset();
    Check(retained && Refs(retained)==1,"only flight owner remains after reset");
    native::Release(retained);
    for(auto* source:extra)native::Release(source);
    next=CoarseFor(more);
    Check(next!=nullptr,"reset restored the shape budget");
    native::Release(next);SceneOver();native::Release(more);
    Check(Refs(fine)==fineCount && Count(fine)==338,"ragdoll geometry is unchanged");
    native::Release(fine);
}
} // namespace

int main(int argc,char** argv) {
    if(!Start(argc,argv)){std::puts("SKIP: supported EDF.dll required");return 77;}
    Check(Install(),"airframe shape factory signatures");
    if(!failed)Verify();
    std::printf("airframe_shape_native: %d checks, %d failed\n",checks,failed);
    std::fflush(stdout);
    ExitProcess(failed?1:0);
}
