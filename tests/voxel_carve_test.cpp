// What an event takes out of a grid (src/voxel_carve.cpp): the contract in src/voxel_core.h at Apply.
#include "voxel_core_fixture.h"
#include <cstring>
#include <limits>

using namespace voxeltest;

namespace {
std::int64_t Far2(const Grid& g,Int3 cell,Int3 to) {        // doubled lengths
    const Int3 c{2*(g.origin.x-to.x)+(2*cell.x+1)*g.cell.x,2*(g.origin.y-to.y)+(2*cell.y+1)*g.cell.y,2*(g.origin.z-to.z)+(2*cell.z+1)*g.cell.z};
    return static_cast<std::int64_t>(c.x)*c.x+static_cast<std::int64_t>(c.y)*c.y+static_cast<std::int64_t>(c.z)*c.z;
}
Int3 At(const Grid& g,std::size_t i) {
    const auto n=static_cast<std::int32_t>(i);
    return {n%g.size.x,n/(g.size.x*g.size.z),n/g.size.x%g.size.z};
}

// Whatever the event: solid cells only, only to what they leave with no health or to less health; the counts, the bounds, the marks.
void Contract(const Grid& before,const Grid& after,const CarveResult& r,const Dirty& d) {
    std::uint32_t removed=0,damaged=0,by[kMaterials]{};
    Int3 low=before.size,high{};
    std::vector<ChunkId> cells;
    bool only=true,faces=true;
    const Int3 chunks=before.Chunks();
    for(std::size_t i=0;i<before.cells.size();++i) {
        const Cell a=before.cells[i],b=after.cells[i];
        if(a==b && before.health[i]==after.health[i])continue;
        if(a==b){++damaged;only=only && IsSolid(a) && after.health[i]<before.health[i] && after.health[i]!=0;continue;}
        only=only && IsSolid(a) && b==(MaterialOf(a)==Material::rubble ? Empty(VoidOf(a)) : Empty(Void::carved)) && after.health[i]==0;
        ++removed;++by[static_cast<std::size_t>(MaterialOf(a))];
        const Int3 p=At(before,i);
        low={std::min(low.x,p.x),std::min(low.y,p.y),std::min(low.z,p.z)};
        high={std::max(high.x,p.x+1),std::max(high.y,p.y+1),std::max(high.z,p.z+1)};
        cells.push_back(ChunkOf(chunks,{p.x/kChunk,p.y/kChunk,p.z/kChunk}));
        for(int n=0;n<27;++n) {
            const Int3 q{p.x+n%3-1,p.y+n/3%3-1,p.z+n/9-1};
            if(before.Inside(q.x,q.y,q.z))
                faces=faces && std::binary_search(d.faces.begin(),d.faces.end(),ChunkOf(chunks,{q.x/kChunk,q.y/kChunk,q.z/kChunk}));
        }
    }
    std::sort(cells.begin(),cells.end());
    cells.erase(std::unique(cells.begin(),cells.end()),cells.end());
    Check(only,"an event only takes away");
    Check(r.removed==removed && r.damaged==damaged && std::memcmp(r.removedBy,by,sizeof(by))==0,"the counts");
    Check(removed==0 ? r.low==r.high : r.low==low && r.high==high,"the bounds");
    Check(d.cells==cells,"the changed chunks");
    Check(faces && std::is_sorted(d.faces.begin(),d.faces.end()) && std::adjacent_find(d.faces.begin(),d.faces.end())==d.faces.end(),"the neighbours' chunks");
    Check(after.version==before.version+1,"one version more");
}
CarveResult Do(Grid& g,const Carve& e) {
    const Grid before=g;
    Dirty d;
    const CarveResult r=Apply(g,e,&d);
    Contract(before,g,r,d);
    return r;
}

void Sphere() {
    // One cell at a time in the open, so nothing shields it: a quarter of a cell inside the reach it goes, a quarter outside
    // it stays, between the two its hash says.
    Rng rng{41};
    const Grid air=Blank({41,41,41},{128,136,128},{1000,-3000,77});
    const Int3 centre=Centre(air,{20,20,20});
    Carve e=Event(CarveKind::blast,centre,0,0,7);
    e.reach[static_cast<std::size_t>(Material::curtain)]=80;    // 5 m
    const std::int64_t in=2*(80*16-32),out=2*(80*16+32);
    int gone=0,stay=0,ragged=0,other=0;
    for(int i=0;i<6000;++i) {
        const Int3 at{6+rng.Below(29),6+rng.Below(29),6+rng.Below(29)};
        Grid g=air;
        Put(g,at,Solid(Material::curtain));
        Grid h=g;
        const std::int64_t d=Far2(g,at,centre);
        const bool went=Apply(g,e,nullptr).removed==1;
        if(d<=in*in){Check(went,"within the reach");++gone;continue;}
        if(d>out*out){Check(!went,"past the reach");++stay;continue;}
        ++ragged;
        Carve seed=e;
        seed.seed=8;
        other+=went!=(Apply(h,seed,nullptr).removed==1);
    }
    // A material with no reach is not touched, not even at the centre and whatever the hash says.
    Grid blunt=air;
    Fill(blunt,{18,18,18},{23,23,23},Solid(Material::slab));
    for(std::uint32_t seed=0;seed<20;++seed) {
        Carve f=e;
        f.seed=seed;
        Check(Apply(blunt,f,nullptr).removed==0,"no reach");
    }
    Check(gone>300 && stay>300 && ragged>50 && other>10,"both sides of the edge, and another edge for another seed");
}

void Shield() {
    // A brick wall at 4 m; then the same with a concrete wall between. The one behind must come off lighter, one cell of
    // concrete being worth 2 m of reach; the wall in front goes in both.
    const auto hole=[](bool shielded,Int3 axis) {
        Grid g=Blank({40,40,40});
        const auto wall=[&](std::int32_t at,Material m) {
            const Int3 low{axis.x*at,axis.y*at,axis.z*at};
            Fill(g,low,{axis.x!=0 ? at+1 : 40,axis.y!=0 ? at+1 : 40,axis.z!=0 ? at+1 : 40},Solid(m));
        };
        wall(28,Material::masonry);
        if(shielded)wall(24,Material::concrete);
        Carve e=Event(CarveKind::blast,Centre(g,{20,20,20}),0,0,3);
        e.reach[static_cast<std::size_t>(Material::masonry)]=88;    // 5.5 m
        std::uint32_t gone=Do(g,e).removedBy[static_cast<std::size_t>(Material::masonry)];
        return gone;
    };
    for(const Int3 axis:{Int3{1,0,0},Int3{0,1,0},Int3{0,0,1}}) {
        const std::uint32_t open=hole(false,axis),behind=hole(true,axis);
        Check(open>100 && behind==0,"a wall shields the wall behind it");
    }
    // What hits a wall goes off on its face: the same hole from either side, whichever cell the face is counted to, or a little into it.
    const auto contact=[](Int3 axis,std::int32_t off) {     // off: from the wall's middle, 1/256 m
        Grid g=Blank({40,40,40});
        Fill(g,{axis.x*20,axis.y*20,axis.z*20},{axis.x!=0 ? 21 : 40,axis.y!=0 ? 21 : 40,axis.z!=0 ? 21 : 40},Solid(Material::concrete));
        Int3 at=Centre(g,{20,20,20});
        at.x+=axis.x*off;at.y+=axis.y*off;at.z+=axis.z*off;
        return Do(g,Event(CarveKind::blast,at,48,0,5)).removed;                      // 3 m
    };
    for(const Int3 axis:{Int3{1,0,0},Int3{0,1,0},Int3{0,0,1}}) {
        const std::uint32_t low=contact(axis,-64),high=contact(axis,64);             // the faces of a cell of half a metre
        Check(low==high && low>=20 && contact(axis,-50)>=20 && contact(axis,50)>=20,"a blast on either face of a wall opens it alike");
    }
    // Judged on the grid before the event: a wall that goes in the same blast still shielded.
    Grid g=Blank({40,3,3});
    Fill(g,{0,0,0},{40,3,3},Solid(Material::masonry));
    Do(g,Event(CarveKind::blast,Centre(g,{0,1,1}),64,0,1));     // 4 m of reach, 1.5 m a metre off it
    std::int32_t depth=0;
    while(depth<40 && !IsSolid(g.At(depth,1,1)))++depth;
    Check(depth>=3 && depth<=4,"4 m of reach go 1.6 m into solid brick");
}

void Rounds() {
    Grid g=Blank({9,9,9});
    Fill(g,{0,0,0},{9,9,4},Solid(Material::masonry));
    // On the wall's face, between four cells: what it touches is struck, though no cell's centre is that near.
    const Int3 face{4*128,4*128,4*128};
    Check(Do(g,Event(CarveKind::round,face,0,100,1)).damaged==4,"a round on a corner");
    Check(g.health[g.Index(4,4,3)]==255-85,"a third of a brick cell's 300 points");
    Check(Do(g,Event(CarveKind::round,face,0,300,1)).removed==4,"worn through");
    // Many small hits add up to what they are: 300 of one point, a cell of 300.
    Grid many=Blank({3,3,3});
    Put(many,{1,1,1},Solid(Material::masonry));
    int hits=0;
    while(IsSolid(many.At(1,1,1)) && hits<2000)Do(many,Event(CarveKind::round,Centre(many,{1,1,1}),0,1,static_cast<std::uint32_t>(++hits)));
    Check(hits>200 && hits<450,"small hits add up");
    // An impact leaves the material out: the same loss on glass and on a column.
    Grid two=Blank({5,3,3});
    Put(two,{1,1,1},Solid(Material::curtain));Put(two,{2,1,1},Solid(Material::column));
    Do(two,Event(CarveKind::impact,{2*128,192,192},0,50,1));
    Check(two.health[two.Index(1,1,1)]==205 && two.health[two.Index(2,1,1)]==205,"an impact");
    // Less towards the edge of the reach.
    Grid row=Blank({12,1,1});
    Fill(row,{0,0,0},{12,1,1},Solid(Material::slab));
    Do(row,Event(CarveKind::impact,Centre(row,{0,0,0}),64,200,1));
    bool falls=true;
    for(std::int32_t x=1;x<12;++x)falls=falls && row.health[static_cast<std::size_t>(x)]>=row.health[static_cast<std::size_t>(x)-1];
    Check(falls && row.health[0]==55 && row.health[11]==255 && row.health[5]>55 && row.health[5]<255,"the falloff");
    // Crush: exactly the cell whose centre is given, whatever it is.
    Grid c=Blank({5,5,5});
    Fill(c,{0,0,0},{5,5,5},Solid(Material::column));
    Check(Do(c,Event(CarveKind::crush,Centre(c,{2,2,2}),7,0,1)).removed==1 && !IsSolid(c.At(2,2,2)),"crush one cell");
    Check(Do(c,Event(CarveKind::crush,Centre(c,{2,2,2}),8,0,1)).removed==6,"crush its neighbours");
}

void Edges() {
    // Far off, at the ends of the numbers, on a grid that is none: nothing goes, the version still counts.
    constexpr auto kMost=std::numeric_limits<std::int32_t>::max(),kLeast=std::numeric_limits<std::int32_t>::min();
    Grid g=Office({20,20,20});
    for(const Int3 at:{Int3{kMost,kMost,kMost},Int3{kLeast,kLeast,kLeast},Int3{0,kMost,0},Int3{40000,0,0}})
        for(const auto kind:{CarveKind::blast,CarveKind::round,CarveKind::impact,CarveKind::crush,CarveKind::undermine})
            Check(Do(g,Event(kind,at,64,65535,1)).removed==0,"far away");
    Check(Do(g,Event(static_cast<CarveKind>(99),Centre(g,{10,10,10}),64,65535,1)).removed==0,"no such event");
    Carve all=Event(CarveKind::blast,Centre(g,{10,10,10}),0,0,1);
    for(auto& r:all.reach)r=65535;
    Do(g,all);
    Check(Solids(g)==0,"the greatest reach takes all");
    Grid none;
    none.version=4;
    Check(Apply(none,all,nullptr).removed==0 && none.version==5,"an empty grid");
    // These two do their work elsewhere: no cell goes, right in the middle of it.
    for(const auto kind:{CarveKind::settle,CarveKind::undermine}) {
        Grid still=Office({20,20,20});
        const Carve e=Event(kind,Centre(still,{10,0,10}),64,65535,1);
        const CarveResult r=Do(still,e);
        Check(r.removed==0 && r.damaged==0,"an event of another function's");
    }
    // No Dirty asked for: the same cells.
    Grid a=Office({24,30,24}),b=a;
    Dirty d;
    const Carve e=Event(CarveKind::blast,Centre(a,{3,8,8}),60,0,5);
    Apply(a,e,&d);Apply(b,e,nullptr);
    Check(HashOf(a,{})==HashOf(b,{}),"without marks");
    // A Dirty keeps what it held: one step is several calls.
    const Dirty first=d;
    Apply(a,Event(CarveKind::blast,Centre(a,{20,25,20}),30,0,5),&d);
    Check(std::includes(d.cells.begin(),d.cells.end(),first.cells.begin(),first.cells.end()) && d.cells.size()>first.cells.size(),"marks add up");
}

void SameEverywhere() {
    Grid a=Office({28,43,28}),b=a;
    Rng rng{1222};
    for(int i=0;i<600;++i) {
        const Carve e=RandomEvent(a,rng);
        Do(a,e);
        Apply(b,e,nullptr);
        if(i==300) {        // a machine that joined half way
            Grid c;
            const auto bytes=Encode(b);
            Check(Decode(bytes.data(),bytes.size(),&c),"decoded");
            b=c;
        }
        Check(a.version==b.version && a.cells==b.cells && a.health==b.health,"the same events, the same cells");
    }
    // The value every build and machine must get. It changes only with the rules, and then so must kAllForcesRoomProtocol.
    std::printf("voxel_carve: hash %016llx, %u cells left\n",static_cast<unsigned long long>(HashOf(a,{})),Solids(a));
    Check(HashOf(a,{})==0xb5ec894ffdffcb38ull,"the known hash");
}
}  // namespace

int main() {
    Sphere();
    Shield();
    Rounds();
    Edges();
    SameEverywhere();
    return Done("voxel_carve");
}
