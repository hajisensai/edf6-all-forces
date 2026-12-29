// Where a building's cells come from (src/voxel_source.h): recipes of every form the world's generator makes give a whole
// building that Sound takes, with the outline's, the courtyard's and the roof's cells where the model has them; a recipe
// that is none gives nothing; Sound refuses each fault for its own reason. The Python twin: tests/test_voxel_bake.py.
#include "voxel_core_fixture.h"
#include "voxel_source.h"
#include <cstring>
#include <string>

using namespace crew::voxel;
using voxeltest::Check;

namespace {
constexpr std::int32_t M=kUnit;

std::vector<Corner> Ring(std::int32_t x0,std::int32_t z0,std::int32_t x1,std::int32_t z1) { return {{x0,z0},{x0,z1},{x1,z1},{x1,z0}}; }
std::vector<Corner> Hole(std::int32_t x0,std::int32_t z0,std::int32_t x1,std::int32_t z1) { return {{x0,z0},{x1,z0},{x1,z1},{x0,z1}}; }
Recipe Block(std::int32_t w,std::int32_t d,int storeys,Style style) {
    Recipe r;
    r.rings={Ring(-w/2,-d/2,w/2,d/2)};
    r.bottom=-M;r.storey=M*7/2;r.storeys=static_cast<std::uint16_t>(storeys);r.style=style;r.seed=12345;
    return r;
}
Recipe Gable(std::int32_t w=8*M) {        // 12 m long, the ridge along z, 3 m over the eaves
    Recipe r=Block(w,12*M,2,Style::house);
    r.roof=3*M;
    const Int3 a{-w/2,0,-6*M},b{w/2,0,-6*M},c{w/2,0,6*M},d{-w/2,0,6*M},e{0,3*M,-6*M},f{0,3*M,6*M};
    r.pitches={{{a,e,f}},{{a,f,d}},{{b,c,f}},{{b,f,e}},{{a,b,e}},{{c,d,f}}};
    return r;
}
// The cell at a point of the building's frame.
Cell AtPoint(const Grid& g,std::int32_t x,std::int32_t y,std::int32_t z) {
    const auto down=[](std::int32_t a,std::int32_t b) { return a>=0 ? a/b : -((b-1-a)/b); };
    return g.At(down(x-g.origin.x,g.cell.x),down(y-g.origin.y,g.cell.y),down(z-g.origin.z,g.cell.z));
}
int Count(const Grid& g,Material m) {
    return static_cast<int>(std::count_if(g.cells.begin(),g.cells.end(),[m](Cell c) { return IsSolid(c) && MaterialOf(c)==m; }));
}
// Built, sound, the same again, and through the codec unchanged.
Grid Made(const Recipe& r,const char* name) {
    Grid g,again;
    const char* why="not built";
    const bool ok=Build(r,&g) && Sound(g,&why);
    if(!ok)std::printf("%s: %s\n",name,why);
    Check(ok,name);
    if(!ok)return g;
    Check(Build(r,&again) && again.cells==g.cells && again.health==g.health,"the same recipe, the same cells");
    Grid back;
    const auto bytes=Encode(g);
    Check(Decode(bytes.data(),bytes.size(),&back) && back.cells==g.cells && back.origin==g.origin && back.cell==g.cell,"through its bytes");
    Check(CellCount(g.size)<=kMostCells,"no more cells than an event may take");
    return g;
}

void Shapes() {
    const Grid block=Made(Block(24*M,18*M,6,Style::office),"an office");
    Check(!IsSolid(AtPoint(block,-12*M-M,5*M,0)) && VoidOf(AtPoint(block,-12*M-M,5*M,0))==Void::outside,"outside of the wall");
    Check(IsSolid(AtPoint(block,-12*M+M/4,5*M,0)),"the wall stands at the model's outline");
    Check(Count(block,Material::slab)>0 && Count(block,Material::column)>0 && Count(block,Material::concrete)>0 &&
          Count(block,Material::masonry)>0,"floors, columns, a core and partitions");
    // A floor a storey: the slab's top is the storey's level.
    for(int s=0;s<=6;++s)Check(IsSolid(AtPoint(block,2*M+M/4,s*M*7/2-1,2*M+M/4)),"a floor at every storey");
    int open=0;
    for(int s=0;s<6;++s)for(int x=-10;x<=10;++x)open+=!IsSolid(AtPoint(block,x*M,s*M*7/2+M*2,3*M));
    Check(open>60,"rooms between them");

    Recipe court=Block(30*M,30*M,5,Style::apartment);
    court.rings.push_back(Hole(-6*M,-6*M,6*M,6*M));
    const Grid c=Made(court,"a courtyard");
    Check(AtPoint(c,0,2*M,0)==Empty(Void::outside) && AtPoint(c,0,16*M,0)==Empty(Void::outside),"the courtyard is outside, open to the sky");
    Check(IsSolid(AtPoint(c,-6*M-M/4,5*M,M)) && (AtPoint(c,-6*M-M/4,5*M,M)&kShell)!=0,"and has walls that show");
    Recipe twice=court;             // the source's own fault: the same hole two times
    twice.rings.push_back(court.rings[1]);
    Check(Made(twice,"a hole twice").cells==c.cells,"a hole twice is one hole");

    const Grid gable=Made(Gable(),"a gable");
    Check(IsSolid(AtPoint(gable,0,7*M+3*M-M/3,0)) || IsSolid(AtPoint(gable,M/3,7*M+2*M,0)),"the ridge is there");
    Check(AtPoint(gable,-4*M+M/4,7*M+2*M,0)==Empty(Void::outside),"over the eaves is outside");

    // Under a pitched roof what stands in the last storey goes on up to the roof: none ends in the attic's air, with the
    // eaves' low posts beside it.
    const Grid wide=Made(Gable(22*M),"a wide gable, held up inside");
    int standing=0,cut=0;
    const std::int32_t eaves=(7*M-wide.origin.y)/wide.cell.y;
    for(std::int32_t z=0;z<wide.size.z;++z)for(std::int32_t x=0;x<wide.size.x;++x) {
        const Cell foot=wide.At(x,eaves-2,z);
        if(!IsSolid(foot) || MaterialOf(foot)!=Material::column)continue;
        ++standing;
        for(std::int32_t y=eaves;y<wide.size.y && wide.At(x,y,z)!=Empty(Void::outside);++y)if(!IsSolid(wide.At(x,y,z))){++cut;break;}
    }
    Check(standing>=4 && cut==0,"the columns under the roof go up to it");

    Recipe ell=Block(1,1,3,Style::house);
    ell.rings={{{0,0},{0,20*M},{8*M,20*M},{8*M,8*M},{22*M,8*M},{22*M,0}}};
    const Grid l=Made(ell,"an L");
    Check(AtPoint(l,15*M,3*M,14*M)==Empty(Void::outside) && AtPoint(l,4*M,2*M,15*M)!=Empty(Void::outside),"the L's notch is outside");

    Recipe slope=Block(16*M,16*M,3,Style::apartment);
    slope.bottom=-15*M;
    const Grid deep=Made(slope,"on a slope");
    Check(IsSolid(AtPoint(deep,-8*M+M/4,-10*M,0)),"the skirt goes down as the model's");
    Made(Block(24*M,20*M,50,Style::tower),"a tower on thick columns");
    Made(Block(120*M,60*M,1,Style::hall),"a hall");
    Made(Block(2*M,2*M,1,Style::house),"a shed");
    // A wing thinner than a cell keeps its cells, wherever it falls between the centres.
    for(std::int32_t at=5*M;at<5*M+M/2;at+=M/16) {
        Recipe wing=Block(1,1,2,Style::house);
        wing.rings={{{0,0},{0,12*M},{12*M,12*M},{12*M,at+M/8},{20*M,at+M/8},{20*M,at},{12*M,at},{12*M,0}}};
        const Grid w=Made(wing,"a thin wing");
        bool any=false;
        for(std::int32_t z=4*M;z<=6*M+M/2;z+=M/8)any|=IsSolid(AtPoint(w,18*M,2*M,z));
        Check(any,"the thin wing is there");
    }
    // Between two wings an eighth of a metre apart both outer walls are drawn: a wall stands there, wherever they fall.
    for(std::int32_t at=-M/2;at<0;at+=M/16) {
        Recipe wings=Block(1,1,3,Style::house);
        wings.rings={{{-10*M,-10*M},{-10*M,10*M},{at,10*M},{at,0},{at+M/8,0},{at+M/8,10*M},{10*M,10*M},{10*M,-10*M}}};
        const Grid w=Made(wings,"two wings with a slit between");
        bool all=true;
        for(std::int32_t z=2*M;z<=8*M;z+=M/2) {
            bool any=false;
            for(std::int32_t x=at-w.cell.x;x<=at+w.cell.x;x+=M/8)any|=IsSolid(AtPoint(w,x,M,z));
            all&=any;
        }
        Check(all,"the walls of the slit are there");
    }
}

void Refused() {
    Grid g;
    g.version=77;
    const auto none=[&](const Recipe& r,const char* what) { Check(!Build(r,&g) && g.version==77 && g.cells.empty(),what); };
    Recipe r=Block(10*M,10*M,2,Style::house);
    r.rings.clear();none(r,"no ring");
    r=Block(10*M,10*M,2,Style::house);r.rings[0].resize(2);none(r,"two corners");
    r=Block(10*M,10*M,2,Style::house);std::swap(r.rings[0][1],r.rings[0][2]);none(r,"a ring that crosses itself");
    r=Block(10*M,10*M,2,Style::house);std::reverse(r.rings[0].begin(),r.rings[0].end());none(r,"an outer ring the wrong way round");
    r=Block(10*M,10*M,0,Style::house);none(r,"no storey");
    r=Block(10*M,10*M,2,Style::house);r.storey=0;none(r,"a storey without height");
    r=Block(1000*M,1000*M,40,Style::office);none(r,"too big for the coarsest cell");
}

void Bytes() {
    // u8 1 | u8 style | u16 storeys | i32 bottom ground storey roof | u32 seed | u16 rings | u16 pitches | rings | pitches
    std::vector<unsigned char> b;
    const auto put=[&b](std::int64_t v,int n) { for(int k=0;k<n;++k)b.push_back(static_cast<unsigned char>(v>>(8*k))); };
    const Recipe want=Gable();
    put(2,1);put(static_cast<int>(want.style),1);put(want.storeys,2);put(want.bottom,4);put(want.ground,4);put(want.storey,4);put(want.over,4);
    put(want.roof,4);put(want.seed,4);put(1,2);put(static_cast<std::int64_t>(want.pitches.size()),2);
    put(4,2);
    for(const Corner c:want.rings[0]) { put(c.x,4);put(c.z,4); }
    for(const Pitch& p:want.pitches)for(const Int3 c:p.corners) { put(c.x,4);put(c.y,4);put(c.z,4); }
    Recipe r;
    Grid a,c;
    Check(ReadRecipe(b.data(),b.size(),&r) && r.seed==want.seed && r.pitches.size()==6 && Build(r,&a) && Build(want,&c) && a.cells==c.cells,
          "a recipe through its bytes");
    Recipe kept;
    kept.seed=99;
    for(std::size_t n=0;n<b.size();++n) {
        const std::vector<unsigned char> cut(b.begin(),b.begin()+static_cast<std::ptrdiff_t>(n));
        if(ReadRecipe(cut.data(),n,&kept) || kept.seed!=99){Check(false,"a recipe cut short is refused, the old one left alone");break;}
    }
    b.push_back(0);
    Check(!ReadRecipe(b.data(),b.size(),&kept) && kept.seed==99,"bytes left over");
    b.pop_back();
    b[0]=1;
    Check(!ReadRecipe(b.data(),b.size(),&kept),"another version");
}

void Faults() {
    const auto refused=[](const Grid& g,const char* reason) {
        const char* why="";
        const bool ok=Sound(g,&why);
        if(ok || std::strcmp(why,reason)!=0)std::printf("wanted \"%s\", got \"%s\"\n",reason,ok ? "sound" : why);
        Check(!ok && std::strcmp(why,reason)==0,reason);
    };
    Grid good;
    Build(Block(16*M,16*M,4,Style::office),&good);
    Check(Sound(good,nullptr),"the building the faults are put into is sound");
    refused(Grid{},"no grid");
    Grid g=good;g.cell.y=0;refused(g,"no cell size");
    g=good;
    for(Cell& c:g.cells)c=static_cast<Cell>(c&~kShell);
    refused(g,"an outside face without its shell mark");
    refused(voxeltest::Blank({8,8,8}),"nothing solid");
    // All of it masonry stands well enough, but it has no frame.
    g=good;
    for(Cell& c:g.cells)if(IsSolid(c))c=static_cast<Cell>((c&~kMaterialBits)|static_cast<Cell>(Material::masonry));
    refused(g,"a storey without a column or a core");
    // The shell a model is, nothing inside but one post: no floors.
    g=good;
    for(std::int32_t y=1;y<g.size.y-2;++y)for(std::int32_t z=kMargin+1;z<g.size.z-kMargin-1;++z)for(std::int32_t x=kMargin+1;x<g.size.x-kMargin-1;++x)
        voxeltest::Put(g,{x,y,z},x==g.size.x/2 && z==g.size.z/2 ? Solid(Material::column) : Empty(Void::inside));
    refused(g,"rooms without floors");
    // A brick in the air beside it.
    g=good;voxeltest::Put(g,{0,g.size.y/2,0},Solid(Material::masonry,false,true));refused(g,"a part that nothing holds");
    // A tower's weight on one thin post.
    g=voxeltest::Blank({40,60,40});
    voxeltest::Fill(g,{19,0,19},{20,20,20},Solid(Material::column));
    voxeltest::Fill(g,{14,20,14},{25,58,25},Solid(Material::column));
    voxeltest::Put(g,{19,0,19},Solid(Material::column,true));
    for(Cell& c:g.cells)if(IsSolid(c))c=static_cast<Cell>(c|kShell);
    refused(g,"a part that carries too much");
    // A concrete shell that calls its inside outside: nobody gets in, so it is one; a cell missing in a wall is no way in, nor
    // is a slit a person does not fit through. With a doorway it is a porch, and open to the sky a yard.
    const auto shell=[](const Int3 size) {
        Grid b=voxeltest::Blank({size.x+4,size.y+1,size.z+4});
        for(std::int32_t y=0;y<size.y;++y)for(std::int32_t z=0;z<size.z;++z)for(std::int32_t x=0;x<size.x;++x)
            if(x==0 || z==0 || x+1==size.x || z+1==size.z || y+1==size.y)
                voxeltest::Put(b,{x+2,y,z+2},static_cast<Cell>(Solid(Material::concrete,y==0)|kShell));
        return b;
    };
    refused(shell({23,28,28}),"a closed hollow marked outside");
    const Grid closed=shell({12,10,12});
    refused(closed,"a closed hollow marked outside");
    g=closed;voxeltest::Put(g,{2,3,7},Empty(Void::outside));refused(g,"a closed hollow marked outside");
    g=closed;for(std::int32_t z=4;z<12;++z)voxeltest::Put(g,{2,5,z},Empty(Void::outside));refused(g,"a closed hollow marked outside");
    g=closed;for(std::int32_t y=0;y<5;++y)for(std::int32_t z=6;z<8;++z)voxeltest::Put(g,{2,y,z},Empty(Void::outside));
    Check(Sound(g,nullptr),"a porch: somebody walks in");
    g=closed;
    for(std::int32_t z=3;z<13;++z)for(std::int32_t x=3;x<13;++x)voxeltest::Put(g,{x,9,z},Empty(Void::outside));
    Check(Sound(g,nullptr),"a yard: open to the sky");
}
}  // namespace

int main() {
    Shapes();
    Refused();
    Bytes();
    Faults();
    return voxeltest::Done("voxel_source");
}
