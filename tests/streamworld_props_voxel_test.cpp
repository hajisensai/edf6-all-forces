// What the streamed props decide by the voxel buildings (src/streamworld_props_voxel.h): a place whose every building has its recipe or is
// not as it was installed; whom a building that comes up shuts in, whole and broken; when a block's far marks are worked out again.
#include "streamworld_props_voxel.h"
#include "streamworld_props_fixture.h"
#include <cstdio>
#include <cstring>

namespace {
using namespace swpropstest;
namespace voxel=crew::voxel;
int failures=0,checks=0;
void Check(bool ok,const char* what) {
    ++checks;
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}

// pylib/voxel_recipe.py pack, of a block 12 by 10 m of two storeys.
std::vector<unsigned char> RecipeBytes(int style=1) {
    std::vector<unsigned char> b;
    constexpr std::int32_t kM=256;
    PutV<std::uint8_t>(b,2);PutV<std::uint8_t>(b,static_cast<std::uint8_t>(style));PutV<std::uint16_t>(b,2);
    for(const std::int32_t v:{-kM,0,3*kM,0,0})PutV(b,v);       // bottom, ground, storey, over, roof
    PutV<std::uint32_t>(b,7);PutV<std::uint16_t>(b,1);PutV<std::uint16_t>(b,0);
    PutV<std::uint16_t>(b,4);
    for(const std::int32_t c:{-6*kM,-5*kM, 6*kM,-5*kM, 6*kM,5*kM, -6*kM,5*kM})PutV(b,c);
    return b;
}
TTemplate Of(const char* name,std::vector<unsigned char> recipe,int type=1) {
    TTemplate t{name,"b.mosb",{nullptr,nullptr,nullptr},{}};
    t.parts.push_back(TPart{{"b.hkt",nullptr,nullptr,"b.mdb",nullptr,nullptr}});
    t.recipe=std::move(recipe);t.type=type;
    return t;
}
sp::Table Read(const std::vector<TTemplate>& ts,const std::vector<TProp>& props,const std::vector<TFar>& fars={}) {
    sp::Table t;
    const char* why="";
    Check(t.Parse(TableBytes(ts,props,fars),&why),"the table parses");
    return t;
}

void Recipes() {
    const auto r=RecipeBytes();
    sp::Origins of;
    std::string bad;
    {
        const sp::Table t=Read({Of("house",r),Of("tree",{},2),Of("house2",RecipeBytes(2))},{{1,10,0,10,0,0},{2,20,0,10,0,0},{3,30,0,10,0,1},{4,40,0,10,0,2}});
        Check(sp::OriginsOf(t,true,&of,&bad) && of.size()==3 && of[0] && !of[1] && of[2] && !of[0]->Same(*of[2]),"every building of a place has what it is made of, a tree none");
        const auto box=of[0] ? of[0]->Where() : voxel::Origin::Box{};
        Check(box.low[0]==-6 && box.high[2]==5 && box.high[1]==6,"and it is that one's");
    }
    {
        const sp::Table t=Read({Of("house",r),Of("bare",{})},{{1,10,0,10,0,0},{2,20,0,10,0,1}});
        Check(!sp::OriginsOf(t,true,&of,&bad) && bad=="bare","a place with a building without a recipe is not as it was installed");
        Check(sp::OriginsOf(t,false,&of,&bad) && of[0] && !of[1],"another table may have some that stay the stock's");
    }
    {
        TTemplate low=Of("low",{});low.hull.clear();low.parts[0].names[0]=nullptr;
        const sp::Table t=Read({Of("house",r),low},{{1,10,0,10,0,0,1.0f,1}},{{10,0,10,0,1,1}});
        Check(sp::OriginsOf(t,true,&of,&bad) && !of[1],"nor has a far model one");
    }
    auto cut=r;cut.pop_back();
    const sp::Table t=Read({Of("cut",cut)},{{1,10,0,10,0,0}});
    Check(!sp::OriginsOf(t,true,&of,&bad) && !sp::OriginsOf(t,false,&of,&bad) && bad=="cut","one that does not read is refused wherever it is");
}

void Rooms() {
    const sp::Table t=Read({Of("house",RecipeBytes()),Of("tree",{},2)},{{1,30000,0,30000,0.5f,0}});
    const sp::Prop& p=t.PropAt(0);
    const double origin[3]={29000,10,29500};
    int asked=0;
    float at[3]{};
    const auto shuts=[&](int tpl,double x,double z,voxel::Room is) {
        return sp::Shuts(t.Template(static_cast<std::size_t>(tpl)),p,50.0,origin,x,50.5,z,[&](const float q[3]) { ++asked;std::memcpy(at,q,sizeof at);return is; });
    };
    Check(shuts(0,30001,30000,voxel::Room::none),"whole: its hull shuts him in");
    Check(at[0]==1001 && at[1]==40.5f && at[2]==500,"asked about where he is from the room's origin");
    Check(shuts(0,30001,30000,voxel::Room::shut),"broken, but not where he could go: shut in");
    Check(!shuts(0,30001,30000,voxel::Room::open),"broken so that he walks out: it may come up");
    asked=0;
    Check(!shuts(0,30050,30000,voxel::Room::shut) && !shuts(1,30001,30000,voxel::Room::shut) && asked==0,"outside, or no building: nothing to ask");
}

void FarMarks() {
    sp::MarksOf m;
    Check(m.Old(1,0) && !m.Old(1,0),"once for the same");
    Check(m.Old(2,0) && !m.Old(2,0),"again when the room's states are others");
    Check(m.Old(2,77) && !m.Old(2,77),"again when others are broken by voxels");
    m.Forget();
    Check(m.Old(2,77),"again when the block is back");
    Check(!sp::Marked({},false) && sp::Marked({},true),"one broken by voxels alone is one the far model cannot show");
    Check(sp::UnitShow(true,false,sp::Marked({},true),true,false).singles && !sp::UnitShow(true,false,sp::Marked({},true),true,false).farModel,"so its singles stand far away, too");
}
}  // namespace

int main() {
    Recipes();Rooms();FarMarks();
    std::printf("streamworld props by voxels: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
