// The voxel buildings' interfaces (docs/plan-2026-12-22-voxel-buildings.md): every header compiles on its own under the
// plugin's flags, and what they define inline holds. The parts behind them have their own tests.
#include "voxel_runtime.h"
#include <cstdio>
#include <set>
#include <type_traits>

using namespace crew::voxel;

static_assert(!std::is_copy_constructible_v<Collider> && !std::is_copy_constructible_v<Falling> &&
              !std::is_copy_constructible_v<Surface> && !std::is_copy_constructible_v<HavokThread>);
static_assert(static_cast<unsigned>(Material::count)<=kMaterialBits,"a material fits its bits");
static_assert(CellCount({24,64,24})==24*64*24 && CellCount({0,1,1})==0 && CellCount({4096,4096,4096})==0);

int main() {
    int bad=0;
    const auto check=[&](bool ok,const char* what) { if(!ok){++bad;std::printf("FAIL: %s\n",what);} };
    // A cell keeps its material, its flags and its Void apart.
    for(unsigned m=1;m<kMaterials;++m)for(int flags=0;flags<4;++flags) {
        const Cell c=Solid(static_cast<Material>(m),flags&1,flags&2);
        check(IsSolid(c) && MaterialOf(c)==static_cast<Material>(m) && !!(c&kAnchored)==!!(flags&1) && !!(c&kShell)==!!(flags&2),"solid cell");
    }
    for(const Void v:{Void::outside,Void::inside,Void::carved})check(!IsSolid(Empty(v)) && VoidOf(Empty(v))==v,"empty cell");
    // What a cell is after its matter: rubble gives back what it lay in, anything else leaves a break.
    for(const Void v:{Void::outside,Void::inside,Void::carved})for(const bool anchored:{false,true}) {
        const Cell c=RubbleIn(Empty(v),anchored);
        check(IsSolid(c) && MaterialOf(c)==Material::rubble && !!(c&kAnchored)==anchored && !(c&kShell) && Emptied(c)==Empty(v),"rubble in a void");
    }
    for(unsigned m=1;m<static_cast<unsigned>(Material::rubble);++m)
        check(Emptied(Solid(static_cast<Material>(m),true,true))==Empty(Void::carved),"a break");
    // Every cell has its own index, every chunk its own number; past the edge is outside.
    Grid g;
    g.size={5,3,4};g.cells.assign(CellCount(g.size),Solid(Material::slab));
    std::set<std::size_t> seen;
    for(int y=0;y<3;++y)for(int z=0;z<4;++z)for(int x=0;x<5;++x)seen.insert(g.Index(x,y,z));
    check(seen.size()==60 && *seen.rbegin()==59,"cell indexes");
    check(IsSolid(g.At(4,2,3)) && VoidOf(g.At(5,0,0))==Void::outside && !IsSolid(g.At(0,-1,0)),"past the edge");
    const Int3 chunks{3,5,2};
    for(int y=0;y<5;++y)for(int z=0;z<2;++z)for(int x=0;x<3;++x)check(ChunkAt(chunks,ChunkOf(chunks,{x,y,z}))==Int3{x,y,z},"chunk numbers");
    g.size={17,16,33};
    check(g.Chunks()==Int3{2,1,3},"chunk count");
    // How the islands leave: two bits each, those past the message's room as chips.
    const std::uint64_t leaves=0x9u;   // 01, 10
    check(net::LeaveOf(leaves,0)==Leave::drop && net::LeaveOf(leaves,1)==Leave::chips && net::LeaveOf(leaves,2)==Leave::fall &&
          net::LeaveOf(0,32)==Leave::chips,"leaves");
    check(!Valid(ShapeHandle{}) && !Valid(BodyHandle{}) && Valid(BodyHandle{0}),"handles");
    // A fallen block's filter in its three states (voxel_collision.h). The words are the game's
    // (docs/re/havok-group-filter-re.md): bits 0-4 the layer, 5-9 the subsystem, 10-14 the one it does not meet, 15-30 the group.
    // Whether a body is a fallen one is Port::Fallen's to say: a hard block is on the walls' own layer.
    namespace cg=crew::collisiongroup;
    // In no group: the layer table alone says who meets whom.
    static_assert(FallenFilter(Fall::moving)==0x18u && FallenFilter(Fall::soft)==0x18u,"in motion, and just at rest: the blocks' layer");
    static_assert(FallenFilter(Fall::hard)==kStandingLayer,"hardened: the walls' layer");
    for(const Fall a:{Fall::moving,Fall::soft,Fall::hard}) {
        for(const Fall b:{Fall::moving,Fall::soft,Fall::hard})
            check(cg::ByGroup(FallenFilter(a),FallenFilter(b))==cg::Verdict::layers,"two blocks, one building's too: by the layers");
        for(const std::uint32_t other:{kStandingLayer,0x1u,0x5u<<15|0x8u})
            check(cg::ByGroup(FallenFilter(a),other)==cg::Verdict::layers,"a block and anything else: by the layers");
    }
    std::printf(bad ? "voxel_contract: %d failed\n" : "voxel_contract: ok\n",bad);
    return bad ? 1 : 0;
}
