// The streamed world's pure logic offline (src/streamworld_logic.h; docs/re/streamworld-re.md §9.2):
//  - the base ground: bit-identical for the same input (fixed gold values), within +-153 m, the shared edge of neighbouring
//    blocks bit-identical, its u16 values too;
//  - the edit table: a dig survives its block being recycled and rebuilt, events in any order give the same hash and the
//    same ground, the serialised bytes round-trip to the same hash, bad bytes are refused;
//  - the block ring: one focus flown 50 km always stands on an assigned block within the per-frame cap, two foci 8 km
//    apart are both served, a short pool reports what is unmet and keeps every pinned block, a focus jittering across a
//    block's edge swaps no block;
//  - the impact prediction: flat and lobbed shells end on the ground.
//
//   cmake --build build --target streamworld_check && build\streamworld_check.exe
#include "streamworld_logic.h"
#include "streamworld_update.h"
#include "streamworld_deck_cache.h"
#include "streamworld_spare.h"
#include "streamworld_surface.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace {
using namespace crew::streamworld;
int failures=0,asserts=0;
void Check(bool ok,const char* what,const char* detail="") {
    ++asserts;
    if(!ok){std::printf("FAIL  %s: %s\n",what,detail);++failures;}
}
bool Same(double a,double b) { return std::memcmp(&a,&b,8)==0; }
constexpr double kFeatherGold=15.365615844726562;   // Ground(500, -1240)

struct GoldPoint { double x,z,h; };
constexpr GoldPoint kGold[]={
    {0.0,0.0,1.1284332275390625},{1234.5,-987.25,-1.7827606201171875},{-50000.0,70000.0,31.752487182617188},
    {123456.75,98765.5,-39.889785766601562},{4.0,4.0,1.2717742919921875},{1.0e6,-1.0e6,7.8402862548828125},
};

void BaseGround(bool print) {
    for(const GoldPoint& g:kGold) {
        const double h=Height(g.x,g.z);
        if(print)std::printf("    {%.17g,%.17g,%.17g},\n",g.x,g.z,h);
        else {
            char d[96];std::snprintf(d,sizeof(d),"Height(%g,%g)=%.17g want %.17g",g.x,g.z,h,g.h);
            Check(Same(h,g.h),"gold height",d);
        }
        Check(Same(h,Height(g.x,g.z)),"same input, same output");
    }
    double lo=1e9,hi=-1e9,rough=0.0;
    for(int i=0;i<4000;++i) {
        const double x=-40000.0+i*37.3,z=25000.0-i*61.7;
        const double h=Height(x,z);
        lo=std::min(lo,h);hi=std::max(hi,h);
        rough=std::max(rough,std::fabs(Height(x+4.0,z)-h));
    }
    std::printf("ground     range [%.1f, %.1f] m, steepest 4 m step %.2f m\n",lo,hi,rough);
    Check(lo>=-kHillsAmplitude-kReliefAmplitude && hi<=kHillsAmplitude+kReliefAmplitude,"height within +-153 m");
    Check(hi-lo>100.0,"the hills are really there");
    Check(rough<3.0,"4 m neighbours do not jump");
    // Local relief is small-scale: over 40 m the height moves by metres, not tens of metres.
    Check(Height(100.5,100.5)!=Height(500.5,500.5),"not flat");
}

void Levels() {
    // Inside an area: exactly its height; far outside: the base, bit for bit; the feather between, monotone in the
    // distance and continuous at both edges.
    for(const LevelArea& a:kLevelAreas) {
        const double y=static_cast<double>(a.y16)/65536.0,cx=(a.x0+a.x1)*0.5,cz=(a.z0+a.z1)*0.5;
        Check(Same(Ground(cx,cz),y) && Same(Ground(a.x0,a.z0),y) && Same(Ground(a.x1,a.z1),y),"level area: flat inside");
        const double fx=a.x1+a.feather+8.0;
        Check(Same(Ground(fx,cz),Height(fx,cz)),"level area: base past the feather");
        double prev=0.0,jump=0.0;
        bool between=true;
        for(int i=0;i<=200;++i) {
            const double x=a.x1+a.feather*i/200.0,g=Ground(x,cz),h=Height(x,cz);
            between=between && g>=(std::min)(y,h)-1e-4 && g<=(std::max)(y,h)+1e-4;
            if(i)jump=(std::max)(jump,std::fabs(g-prev));
            prev=g;
        }
        Check(between,"level area: the feather between the level and the base");
        Check(jump<1.0,"level area: no step in the feather");
        Check(Same(Ground(a.x1+a.feather,cz),Height(a.x1+a.feather,cz)),"level area: continuous at the feather's edge");
    }
    // The runway the test range's jets use: end to end flat.
    Check(Ground(-400.0,-1240.0)==Ground(400.0,-1240.0) && Ground(0.0,-1240.0)==12.0,"the rear airfield is flat at 12 m");
    Check(Ground(-252.0,225.0)==45875.0/65536.0,"the spawn is at the player's y");
    // Gold: a feather point, the same bits on every machine.
    const double g=Ground(500.0,-1240.0);
    std::printf("levels     feather point (500, -1240) %.17g (base %.17g)\n",g,Height(500.0,-1240.0));
    Check(Same(g,kFeatherGold),"level area: gold feather point");
    Edits ed;
    Check(Same(ed.Sample(0.0,-1240.0),12.0),"Sample reads the level areas");
    std::vector<double> grid;
    ed.FinalGrid(BlockOf(0.0,-1240.0),grid);
    const BlockKey k=BlockOf(0.0,-1240.0);
    const int i=static_cast<int>((0.0-BlockOriginX(k))/kCell),j=static_cast<int>((-1240.0-BlockOriginZ(k))/kCell);
    Check(Same(grid[static_cast<std::size_t>(j)*kSamples+i],12.0),"FinalGrid reads the level areas");
}

void Edges() {
    const BlockKey a{3,-2},e{4,-2},n{3,-1};
    std::vector<double> ga,ge,gn;
    BaseGrid(a,ga);BaseGrid(e,ge);BaseGrid(n,gn);
    bool east=true,north=true;
    for(int j=0;j<kSamples;++j)east=east && Same(ga[static_cast<std::size_t>(j)*kSamples+kCells],ge[static_cast<std::size_t>(j)*kSamples]);
    for(int i=0;i<kSamples;++i)north=north && Same(ga[static_cast<std::size_t>(kCells)*kSamples+i],gn[static_cast<std::size_t>(i)]);
    Check(east,"east edge of a block is the west edge of its neighbour, bit for bit");
    Check(north,"north edge likewise");
    std::vector<std::uint16_t> qa,qe;
    QuantizeGrid(ga,qa);QuantizeGrid(ge,qe);
    bool qs=true;
    for(int j=0;j<kSamples;++j)qs=qs && qa[static_cast<std::size_t>(j)*kSamples+kCells]==qe[static_cast<std::size_t>(j)*kSamples];
    Check(qs,"the shared edge's quantised values are equal");
    Check(ga.size()==257u*257u,"257 x 257 samples");
    // The dequantised value is within one step of the height and never above it.
    bool within=true;
    for(std::size_t i=0;i<ga.size();i+=97) {
        const double d=ga[i]-static_cast<double>(Dequantize(qa[i]));
        within=within && d>=-1e-3 && d<=kHeightScale+1e-3;
    }
    Check(within,"quantisation is within one step, from below");
    Check(Quantize(-500.0)==0 && Quantize(3500.0)==65535,"quantisation range ends");
}

Event Ev(std::uint32_t seq,double x,double z,double r,double d) { Event e;e.seq=seq;e.x=x;e.z=z;e.radius=r;e.depth=d;return e; }

std::vector<Event> Sequence() {
    return {Ev(1,1020.0,300.0,40.0,6.0),Ev(2,1500.0,-500.0,25.0,4.0),Ev(3,1010.0,310.0,30.0,3.0),Ev(4,-3000.0,2040.0,60.0,9.0),
            Ev(5,2048.0,2048.0,35.0,5.5),Ev(6,1024.0,0.0,20.0,2.0),Ev(7,5000.7,-7000.3,15.0,3.0)};
}

void EditsTests() {
    {
        // A concave map with a bay inside the DESTRUCT rectangle. A blast
        // centred on the placed shore crosses into streamed terrain.
        fringe::Profile p;
        p.x0=p.z0=-80.;p.x1=p.z1=80.;p.cols=p.rows=9;
        p.core.assign(81,4.f);p.mask.assign(81,1);
        for(unsigned j=3;j<=5;++j)for(unsigned i=5;i<9;++i)p.mask[j*9+i]=0;
        auto coast=std::make_shared<fringe::Landscape>(p);
        Check(coast->Valid() && coast->Native(0,0) && !coast->Native(20,0),"concave mixed perimeter");
        struct LiveTile { bool live; BlockKey at; const std::uint16_t* storage;float bodyY=float(kBodyY); };
        std::vector<std::uint16_t> samples(kSamples*kSamples,QuantizeNear(4.0));
        std::array<LiveTile,1> active{{{true,{0,0},samples.data()}}};
        Check(fringe::WhollyNative(coast.get(),-40,0,12) && !fringe::WhollyNative(coast.get(),-4,0,16),
              "interior fast rejection respects the bay");
        const auto reaches=[&](double x,double y,double r) {
            return fringe::ReachesPool(active,coast.get(),65.,x,y,0.,r);
        };
        Check(reaches(-4,69,16),"a blast over native ground reaches the live block across a seam");
        Check(!reaches(-40,69,12) && !reaches(-2,69,3),"the lowered native underlay is not editable");
        Check(!reaches(-4,95,16) && !reaches(-4,42,16),"no phantom edit from an air burst or a cave below the pool");
        Check(!reaches(-11,78,16),"a sphere grazing a coast does not dig the full horizontal cylinder");
        Check(!reaches(-4,69,-16) && !reaches(20,69,std::nan("")),"malformed radius rejected before indexing");
        active[0].live=false;
        Check(!reaches(-4,69,16),"parked blocks receive no live-ground impact");
        active[0].live=true;
        active[0].storage=nullptr;
        Check(!reaches(-4,69,16),"a lost field is never read");
        Edits mixed;mixed.SetBase(coast);
        Check(mixed.Apply(Ev(1,0,0,64.,3.)),"an overlapping event keeps its full radius");
        Check(mixed.Dig(0,0)==0. && mixed.Sample(0,0)==mixed.Base(0,0) &&
              surface::FarDig(mixed,0,0,32.)==0.,"native ground has only its placed edit owner");
        Check(mixed.Dig(20,0)>0 && surface::FarDig(mixed,20,0,32.)>0,
              "both grids dig the bay inside the original bounding box");
        Event nearBay=Ev(2,44.,0.,48.,1.);nearBay.shape=kRidge;
        Check(mixed.Apply(nearBay) && mixed.Dig(20,0)>0 && !mixed.Dig(0,0),
              "a raised bank on the streamed side cannot cross onto native soil");
        Edits visitor;visitor.SetBase(coast);
        const auto bytes=mixed.Serialize();
        Check(visitor.Deserialize(bytes.data(),bytes.size()) && visitor.Hash()==mixed.Hash() &&
              Same(visitor.Dig(20,0),mixed.Dig(20,0)) && !visitor.Dig(0,0),"join restores the same two owners");
        p.mask.clear();p.streamedCore=true;
        auto apron=std::make_shared<fringe::Landscape>(p);
        mixed.SetBase(apron);
        Check(apron->Valid() && mixed.Dig(0,0)==3. && surface::FarDig(mixed,0,0,32.)==3.,
              "a fully streamed core remains editable");
    }
    {
        Edits earth;
        Event ridge=Ev(1,1024.0,-108.0,40.0,.64);
        ridge.shape=kRidge;
        Check(earth.Apply(ridge) && earth.Dig(1024,-108)==-.75,"an ant's bank raises by three layers");
        Check(earth.Sample(1024,-108)==earth.Base(1024,-108)+.75,"a bank is above its original grade");
        Check(surface::FarDig(earth,1024,-108,32)==-.75,"the coarse grid raises the same bank");
        std::vector<double> left,right;
        earth.FinalGrid({0,-1},left);earth.FinalGrid({1,-1},right);
        const std::size_t line=static_cast<std::size_t>(kCells-27)*kSamples;
        Check(Same(left[line+kCells],right[line]) && Same(left[line+kCells],earth.Sample(1024,-108)),
              "a raised seam is shared by both blocks");
        ridge.seq=2;
        Check(earth.Apply(ridge) && earth.Dig(1024,-108)==-.75,"repeat banks do not stack");
        ridge.seq=3;ridge.depth=3.5;
        Check(earth.Apply(ridge) && earth.Dig(1024,-108)==-1.,"historical shape bytes cannot raise more than a metre");
        const auto bytes=earth.Serialize();
        Edits guest;
        Check(guest.Deserialize(bytes.data(),bytes.size()) && guest.Hash()==earth.Hash() && guest.Dig(1024,-108)==-1.,
              "the received table rebuilds the bank");
        Check(earth.Apply(Ev(4,1024,-108,40,2.5)) && earth.Dig(1024,-108)==2.5,"an impact removes a bank");
        ridge.seq=5;
        Check(earth.Apply(ridge) && earth.Dig(1024,-108)==2.5 && surface::FarDig(earth,1024,-108,32)==2.5,
              "fresh banks cannot fill an existing hole");
        Event mouth=Ev(6,1200,-108,40,3.25);mouth.shape=kOpening|kReuse;
        Check(earth.Apply(mouth) && earth.Dig(1200,-108)==3.25 && surface::FarDig(earth,1200,-108,32)==3.25,
              "mouths still dig");
    }
    Edits ref;
    const std::vector<Event> seq=Sequence();
    for(const Event& e:seq)Check(ref.Apply(e),"event accepted");
    Check(!ref.Apply(seq[0]),"an applied seq is refused the second time");
    Check(!ref.Apply(Ev(0,0,0,10,1)) && !ref.Apply(Ev(9,0,0,0,1)) && !ref.Apply(Ev(9,0,0,10,0)) && !ref.Apply(Ev(9,std::nan(""),0,10,1)) && !ref.Apply(Ev(9,0,0,5000,1)),"invalid events refused");
    Check(ref.Count()==7,"seven events");

    // The crater centre is a depth below the ground; far away nothing changed.
    const double c0=Height(1020.0,300.0);
    Check(std::fabs((c0-ref.Dig(1020.0,300.0)-ref.Sample(1020.0,300.0)))<1e-12,"Sample = Height - Dig");
    Check(ref.Dig(1020.0,300.0)>=6.0 && ref.Dig(1020.0,300.0)<=9.2,"dig depth at event 1's centre (events 1 and 3 overlap)");
    Check(ref.Dig(1200.0,300.0)==0.0 && Same(ref.Sample(1200.0,300.0),Height(1200.0,300.0)),"outside the radius: base ground");
    Check(ref.Dig(-3000.0,2040.0)>=8.99,"a lone event digs its depth");

    // Recycle: build the block's grid, dig more, drop it, build again from the table: same bits; the dig is still there.
    const BlockKey blk{0,0},nb{1,0};
    std::vector<double> g0,g1,g2,gn;
    ref.FinalGrid(blk,g1);
    ref.FinalGrid(blk,g2);
    BaseGrid(blk,g0);
    Check(g1.size()==g2.size() && std::memcmp(g1.data(),g2.data(),g1.size()*8)==0,"a block rebuilt after recycling is bit-identical");
    const std::size_t at=static_cast<std::size_t>(75)*kSamples+255;   // world (1020, 300)
    Check(Same(g1[at],ref.Sample(1020.0,300.0)) && g0[at]-g1[at]>=6.0,"the crater is in the rebuilt block, its depth intact");
    bool outside=true;
    for(std::size_t i=0;i<g0.size();++i) {
        const int ci=static_cast<int>(i%kSamples),cj=static_cast<int>(i/kSamples);
        const double x=ci*kCell,z=cj*kCell;
        const bool near=(x>950 && x<=1024 && z>240 && z<380);
        if(!near && !Same(g0[i],g1[i]) && !(x>1000 && z<30))outside=false;   // event 6 touches (1024,0)
    }
    Check(outside,"samples away from the events keep the base height");
    // A crater across the edge: both blocks' shared edge still agrees, in doubles and quantised.
    ref.FinalGrid(nb,gn);
    bool east=true;
    for(int j=0;j<kSamples;++j)east=east && Same(g1[static_cast<std::size_t>(j)*kSamples+kCells],gn[static_cast<std::size_t>(j)*kSamples]);
    Check(east,"a dig across the edge: the neighbours' shared edge stays bit-identical");
    std::vector<std::uint16_t> q1,qn;
    QuantizeGrid(g1,q1);QuantizeGrid(gn,qn);
    bool qe=true;
    for(int j=0;j<kSamples;++j)qe=qe && q1[static_cast<std::size_t>(j)*kSamples+kCells]==qn[static_cast<std::size_t>(j)*kSamples];
    Check(qe,"and its quantised values");
    Check(ref.EventsIn(blk) && ref.EventsIn(nb) && ref.EventsIn(BlockKey{0,-1}) && ref.EventsIn(BlockKey{1,-1}),"event 6 at (1024,0) is in all four blocks around it");

    // Order does not matter: reversed, rotated and shuffled arrival give the same hash and ground.
    const std::uint64_t h0=ref.Hash();
    for(int variant=0;variant<3;++variant) {
        std::vector<Event> v=seq;
        if(variant==0)std::reverse(v.begin(),v.end());
        else if(variant==1)std::rotate(v.begin(),v.begin()+3,v.end());
        else {const std::size_t order[]={4,1,6,0,5,2,3};std::vector<Event> w;for(std::size_t i:order)w.push_back(seq[i]);v=w;}
        Edits ed;
        for(const Event& e:v)ed.Apply(e);
        Check(ed.Hash()==h0,"events out of order: the same hash");
        std::vector<double> gx;ed.FinalGrid(blk,gx);
        Check(gx.size()==g1.size() && std::memcmp(gx.data(),g1.data(),gx.size()*8)==0,"events out of order: the same ground");
    }
    Edits fewer;
    for(std::size_t i=0;i+1<seq.size();++i)fewer.Apply(seq[i]);
    Check(fewer.Hash()!=h0,"a different set hashes differently");
    Check(Edits().Hash()==Edits().Hash() && Edits().Hash()!=h0,"the empty table's hash is stable");

    // Serialise and back.
    const std::vector<unsigned char> bytes=ref.Serialize();
    Check(bytes.size()==12+7*kEventBytes && std::memcmp(bytes.data(),"SWED",4)==0 && bytes[4]==2 && bytes[8]==7,"the bytes: header, little-endian fields");
    Edits back;
    Check(back.Deserialize(bytes.data(),bytes.size()) && back.Hash()==h0 && back.Count()==7,"deserialise: the same hash");
    Check(back.Serialize()==bytes,"and the same bytes");
    Edits bad;
    Check(!bad.Deserialize(bytes.data(),bytes.size()-1) && bad.Count()==0,"a truncated table is refused");
    std::vector<unsigned char> mangled=bytes;mangled[0]='X';
    Check(!bad.Deserialize(mangled.data(),mangled.size()) && bad.Count()==0,"a bad magic is refused");
    mangled=bytes;mangled[12+5+7]=0x7F;mangled[12+5+6]=0xF8;   // event 1 x becomes NaN
    Check(!bad.Deserialize(mangled.data(),mangled.size()),"a malformed event is refused");
    // A late joiner merges the table into his own: events he has already are not doubled.
    Edits late;late.Apply(seq[2]);
    Check(late.Deserialize(bytes.data(),bytes.size()) && late.Hash()==h0,"a joiner's partial table completes to the same hash");
}

// ----------------------------------------------------------------------------------------------- the scheduler
bool Assigned(const std::vector<Slot>& slots,const BlockKey& k) {
    for(const Slot& s:slots)if(s.used && s.key==k)return true;
    return false;
}
int CountUsed(const std::vector<Slot>& slots) { int n=0;for(const Slot& s:slots)n+=s.used;return n; }

void PlanOrder() {
    const auto point=[](int x,int priority) {return Focus{(x+.5)*kBlock,.5*kBlock,0.,priority};};
    {
        // Every key below would map to one bucket with x & 15 and z & 15.
        // All are actually resident, including the negative half of the ring.
        std::vector<Slot> slots;
        std::vector<Focus> foci;
        for(int i=0;i<kFleetPoolSlots;++i) {
            const BlockKey key{16*(i%12-6),16*(i/12-6)};
            slots.push_back({true,key});
            foci.push_back({BlockCentreX(key),BlockCentreZ(key),0.,kShell});
        }
        Check(Covered(foci,slots,nullptr),"all 144 aliased fleet keys remain visible");
        const auto missing=slots[17].key;
        slots[17]={false,{-301,404}};
        const auto r=Plan(foci,slots,{missing},{});
        Check(!Covered(foci,slots,nullptr) && r.ops.size()==1 && r.ops[0].slot==17 && !r.ops[0].hadOld &&
              r.ops[0].from==slots[17].key && r.ops[0].to==missing,"a vacant slot keeps its old key and is never pinned");
        ApplyOps(slots,r.ops);
        Check(Covered(foci,slots,nullptr),"a published key is visible on the next invocation");
        for(int i=0;i<200;++i)slots.push_back({true,{-13,i}});
        Check(Covered(foci,slots,nullptr),"oversized pools still resolve all keys");
        slots[17].used=false;
        Check(!Covered(foci,slots,nullptr),"an oversized pool does not cover an absent key");
    }
    {
        const std::vector<Slot> slots{{true,{-9,0}},{false,{4,2}},{true,{6,0}},{true,{7,0}}};
        const std::vector<Focus> foci{point(3,kShell),point(7,kCamera),point(-2,kPlayer),point(0,kLive),
                                      point(-4,kFooting),point(-2,kCamera)};
        const std::set<BlockKey> pins{{-9,0}};
        const auto limited=Plan(foci,slots,pins,{1,512.});
        Check(limited.ops.size()==1 && limited.ops[0].slot==1 && limited.ops[0].to==BlockKey{-4,0} &&
              limited.deferred==std::vector<BlockKey>{{-2,0},{0,0}} && limited.unmet==std::vector<BlockKey>{{3,0}},
              "deferred reservations consume slots in focus order before unmet requests");
        const auto all=Plan(foci,slots,pins,{9,512.});
        Check(all.ops.size()==3 && all.ops[0].slot==1 && all.ops[1].slot==2 && all.ops[2].slot==3 &&
              all.ops[2].from==BlockKey{7,0} && all.ops[2].to==BlockKey{0,0} && all.deferred.empty() &&
              all.unmet==limited.unmet,"free then unrequested then lower-priority resident slot");
        for(const int cap:{0,-1}) {
            const auto none=Plan(foci,slots,pins,{cap,512.});
            Check(none.ops.empty() && none.deferred==std::vector<BlockKey>{{-4,0},{-2,0},{0,0}} &&
                  none.unmet==limited.unmet,"non-positive caps preserve reservations and unmet order");
        }
        const auto empty=Plan(foci,{},pins,{});
        Check(empty.ops.empty() && empty.deferred.empty() &&
              empty.unmet==std::vector<BlockKey>{{-4,0},{-2,0},{0,0},{3,0},{7,0}},
              "an empty pool reports every unique request in priority order");
    }
    {
        // A focus wholly outside the window still contributes to the keep
        // test, exactly at its radius plus hysteresis.
        const Window w{{},1024.,0.};
        const std::vector<Slot> slots{{true,{1,0}},{true,{-5,0}}};
        std::vector<Focus> foci{point(0,kPlayer),point(-7,kCamera)};
        foci[1].radius=1036.;
        const auto held=Plan(foci,slots,{},{2,500.},&w);
        foci[1].radius=std::nextafter(1036.,0.);
        const auto released=Plan(foci,slots,{},{2,500.},&w);
        Check(held.ops.size()==1 && held.ops[0].slot==0 && released.ops.size()==1 && released.ops[0].slot==1,
              "exact keep radius and its preceding double select different slots");
        const auto tied=Plan({point(0,kLive)},{{true,{3,0}},{true,{-3,0}}},{},{});
        Check(tied.ops.size()==1 && tied.ops[0].slot==0,"equal distances preserve the first slot");
        const auto identical=Plan({point(0,kPlayer),point(-7,kCamera)},{{true,{-7,0}},{true,{-7,0}}},{},{});
        Check(identical.ops.size()==1 && identical.ops[0].slot==0,"duplicate resident ranks preserve the first slot");
        const auto higher=Plan({point(0,kCamera),point(-7,kPlayer)},{{true,{-7,0}}},{},{});
        Check(higher.ops.empty() && higher.unmet==std::vector<BlockKey>{{0,0}},
              "only a better request can displace a required resident");
    }
}

void Ring() {
    const PlanParams pp;
    {
        const std::vector<Focus> f{{-512.0,-512.0,0.0,kPlayer},{-1.0,-1.0,1.0,kShell}};
        std::vector<Slot> slots{{true,{-1,-1}},{true,{0,-1}},{true,{-1,0}},{false,{0,0}}};
        Check(Covered(f,slots,nullptr),"already covered: a circle misses the corner of its bounding box");
        slots[1]={true,{16,-1}};
        Check(!Covered(f,slots,nullptr) && !Plan(f,slots,{},pp).ops.empty(),"a hash collision cannot cover a missing block on the seam");
        Window window{};
        window.origin.x=-2*kBlock;
        window.half=2*kBlock;window.margin=0;
        Check(Covered(f,slots,&window),"blocks wholly beyond the physics window need no assignment");
        slots[0].used=false;
        Check(!Covered(f,slots,&window),"an unused slot is not ground under a focus");
    }
    // One focus flown 50 km: its own block is always assigned, the cap holds.
    {
        std::vector<Slot> slots(kPoolSlots);
        double x=512.0;const double z=512.0,dt=1.0/60.0,speed=400.0;
        bool footing=true,cap=true,never=true;int frames=0,total=0;
        while(x<50000.0) {
            const std::vector<Focus> f{{x,z,1500.0,kPlayer}};
            const PlanResult r=Plan(f,slots,{},pp);
            if(static_cast<int>(r.ops.size())>pp.maxOps)cap=false;
            if(!r.unmet.empty())never=false;
            ApplyOps(slots,r.ops);total+=static_cast<int>(r.ops.size());
            if(!Assigned(slots,BlockOf(x,z)))footing=false;
            x+=speed*dt;++frames;
        }
        std::printf("ring       50 km in %d frames: %d block changes, %d slots used\n",frames,total,CountUsed(slots));
        Check(footing,"50 km flown: the block under the focus is assigned every frame");
        Check(cap,"50 km flown: never more than the per-frame cap of operations");
        Check(never,"50 km flown: the pool is never short");
        Check(total>=49 && total<=49*5+30,"about one column of blocks per block crossed");
    }
    // Two foci 8 km apart are both served.
    {
        std::vector<Slot> slots(kPoolSlots);
        const std::vector<Focus> f{{512.0,512.0,1024.0,kPlayer},{8704.0,512.0,1024.0,kPlayer}};
        PlanResult r;
        for(int i=0;i<40;++i) {
            r=Plan(f,slots,{},pp);
            ApplyOps(slots,r.ops);
        }
        bool all=true;
        for(const Focus& ff:f)for(const BlockKey& k:BlocksFor(ff))all=all && Assigned(slots,k);
        Check(all && r.unmet.empty() && r.deferred.empty() && r.ops.empty(),"two foci 8 km apart: every block of both assigned");
    }
    // A short pool: what is unmet is reported, pinned blocks stay, the player's own block is served first.
    {
        std::vector<Slot> slots(kSmallPoolSlots);
        std::set<BlockKey> pinned;
        for(int i=0;i<4;++i) {const BlockKey k{50+i,50};slots[static_cast<std::size_t>(i)]={true,k};pinned.insert(k);}
        const std::vector<Focus> f{{512.0,512.0,3000.0,kPlayer},{-6000.0,-6000.0,600.0,kCamera},{20000.0,0.0,700.0,kShell}};
        PlanParams big=pp;big.maxOps=1000;
        PlanResult r;
        for(int i=0;i<5;++i) {
            r=Plan(f,slots,pinned,big);
            ApplyOps(slots,r.ops);
        }
        bool pins=true;
        for(const BlockKey& k:pinned)pins=pins && Assigned(slots,k);
        Check(pins,"a short pool: no pinned block is recycled");
        Check(!r.unmet.empty() && r.ops.empty(),"a short pool: the unmet blocks are listed");
        Check(CountUsed(slots)==kSmallPoolSlots,"a short pool: every slot in use");
        Check(Assigned(slots,BlockOf(512.0,512.0)),"a short pool: the player's own block is held");
        bool lowest=true;   // what is unmet is not ranked above what is held
        for(const BlockKey& k:r.unmet)lowest=lowest && !(k==BlockOf(512.0,512.0));
        Check(lowest,"a short pool: the player's block is not among the unmet");
        bool cameraUnmet=false;
        for(const BlockKey& k:r.unmet)cameraUnmet=cameraUnmet || (k.x<0 && k.z<0) || k.x>=19;
        Check(cameraUnmet,"a short pool: the lowest priorities are the ones left unmet");
        // With the pool full of pinned blocks nothing can be recycled.
        std::vector<Slot> full(kPoolSlots);std::set<BlockKey> all;
        for(int i=0;i<kPoolSlots;++i){const BlockKey k{100+i,0};full[static_cast<std::size_t>(i)]={true,k};all.insert(k);}
        const PlanResult r2=Plan({{0.0,0.0,500.0,kPlayer}},full,all,big);
        Check(r2.ops.empty() && !r2.unmet.empty(),"all slots pinned: nothing recycled, the player's blocks are unmet");
    }
    // A higher priority takes a lower one's slot.
    {
        std::vector<Slot> slots(2);
        slots[0]={true,BlockKey{0,0}};slots[1]={true,BlockKey{9,9}};
        const std::vector<Focus> f{{9.5*1024,9.5*1024,100.0,kCamera},{0.5*1024,0.5*1024,100.0,kPlayer},{3.5*1024,3.5*1024,100.0,kPlayer}};
        const PlanResult r=Plan(f,slots,{},pp);
        bool took=false;
        for(const Op& o:r.ops)took=took || (o.to==BlockKey{3,3} && o.from==BlockKey{9,9});
        ApplyOps(slots,r.ops);
        const PlanResult r2=Plan(f,slots,{},pp);
        Check(took && r2.ops.empty() && r2.unmet.size()==1 && r2.unmet[0]==BlockKey{9,9},"a player's block displaces the camera's, which is then unmet");
    }
    // Jitter across a block's edge: no block swaps once settled.
    {
        std::vector<Slot> slots(kPoolSlots);
        int late=0;
        for(int i=0;i<2000;++i) {
            const double x=1024.0+((i&1)?5.0:-5.0),z=2048.0+(((i>>1)&1)?4.0:-4.0);
            const PlanResult r=Plan({{x,z,1500.0,kPlayer}},slots,{},pp);
            ApplyOps(slots,r.ops);
            if(i>=30)late+=static_cast<int>(r.ops.size());
        }
        Check(late==0,"jitter across a block edge: no block is swapped back and forth");
    }
}

// ----------------------------------------------------------------------------------------------- impact
void Impacts() {
    Edits ed;
    const double g[3]={0.0,-9.8,0.0};
    struct Shot { const char* name;double p[3],v[3]; };
    const Shot shots[]={{"flat",{100.0,420.0,200.0},{180.0,0.0,40.0}},{"lob",{-300.0,60.0,900.0},{70.0,160.0,-45.0}},{"fast",{0.0,900.0,0.0},{500.0,-30.0,300.0}}};
    for(const Shot& s:shots) {
        const Impact im=PredictImpact(ed,s.p,s.v,g,120.0);
        char d[96];std::snprintf(d,sizeof(d),"%s: t=%.3f at (%.1f, %.1f, %.1f) ground %.3f",s.name,im.t,im.x,im.y,im.z,ed.Sample(im.x,im.z));
        Check(im.hit && std::fabs(im.y-ed.Sample(im.x,im.z))<0.1,"the shell ends on the ground",d);
        Check(im.hit && im.t>0.0,"after launch");
    }
    // A crater under the line lowers the landing: the same shot lands later, deeper.
    const Impact before=PredictImpact(ed,shots[0].p,shots[0].v,g,120.0);
    Edits dug;
    dug.Apply(Ev(1,before.x,before.z,30.0,8.0));
    const Impact after=PredictImpact(dug,shots[0].p,shots[0].v,g,120.0);
    Check(after.hit && std::fabs(after.y-dug.Sample(after.x,after.z))<0.1 && after.t>=before.t,"over a crater the shell lands later, on the dug ground");
    // Out of time, and already underground.
    const double high[3]={0.0,5000.0,0.0},still[3]={0.0,0.0,0.0},zero[3]={0.0,0.0,0.0};
    Check(!PredictImpact(ed,high,still,zero,5.0).hit,"no ground within the time: no impact");
    const double deep[3]={10.0,-900.0,10.0};
    const Impact under=PredictImpact(ed,deep,still,g,5.0);
    Check(under.hit && under.t==0.0,"already under: immediate");
    Check(!PredictImpact(ed,high,still,g,0.0).hit,"zero time: none");
}
// ----------------------------------------------------------------------------------------------- the runtime's ground
void PutU32(std::vector<unsigned char>& b,std::uint32_t v) { for(int s=0;s<32;s+=8)b.push_back(static_cast<unsigned char>(v>>s)); }
void PutF32(std::vector<unsigned char>& b,float f) { std::uint32_t v;std::memcpy(&v,&f,4);PutU32(b,v); }
// pylib/streamworld.py pack_stream's layout, written here by hand.
std::vector<unsigned char> StreamBytes(int count=kPoolSlots) {
    std::vector<unsigned char> b={'E','D','S','W'};
    PutU32(b,kPoolVersion);PutU32(b,static_cast<unsigned>(count));PutU32(b,25);PutF32(b,1024.0f);PutF32(b,4.0f);PutU32(b,kSamples);
    PutF32(b,kHeightOffset);PutF32(b,kHeightScale);b.push_back(0xFF);b.push_back(0x1F);b.push_back(0);b.push_back(0);
    for(int k=0;k<count;++k) {
        char model[32]={},body[64]={};
        std::snprintf(model,sizeof model,"edf6sw_blk_%02d",k);
        std::snprintf(body,sizeof body,"edf6sw_blk_%02d.edf6sw_blk_%02d_edf6underlay0",k,k);
        b.insert(b.end(),model,model+32);b.insert(b.end(),body,body+64);
        const bool ring=k<25;
        PutF32(b,ring ? -2560.0f+1024.0f*static_cast<float>(k/5) : -2560.0f+1024.0f*static_cast<float>(k%5));
        PutF32(b,k<kPoolSlots ? -2400.0f+400.0f*static_cast<float>(k/25)
                              : -2200.0f+400.0f*static_cast<float>((k-kPoolSlots)/25));
        PutF32(b,ring ? -2560.0f+1024.0f*static_cast<float>(k%5) : -2560.0f+1024.0f*static_cast<float>((k%25)/5));
        PutU32(b,0);
    }
    return b;
}

// A place's file (pack_place's layout): 40 bytes with the place kind, then the 360 byte binding.
std::vector<unsigned char> PlaceBytes(std::uint32_t slots=0) {
    std::vector<unsigned char> b=StreamBytes();
    b.resize(kStreamHeader);
    for(int s=0;s<4;++s){b[8+s]=static_cast<unsigned char>(slots>>(8*s));b[12+s]=0;}
    b[38]=1;b[4]=static_cast<unsigned char>(kPlaceVersion);
    for(const char* name:{"AF_STREAM_RANGE","chiyoda","shinjuku"}){char f[32]={};std::snprintf(f,sizeof f,"%s",name);b.insert(b.end(),f,f+32);}
    PutU32(b,static_cast<std::uint32_t>(-4096));PutU32(b,128);
    const auto f64=[&](double d) { std::uint64_t v;std::memcpy(&v,&d,8);PutU32(b,static_cast<std::uint32_t>(v));PutU32(b,static_cast<std::uint32_t>(v>>32)); };
    f64(41.0);PutU32(b,0x76543210u);PutU32(b,0xFEDCBA98u);
    for(int k=0;k<2*kGeoTerms;++k)f64(k<kGeoTerms ? k/8.0 : -(k-kGeoTerms)/4.0);
    return b;
}
void PlaceFile() {
    const std::vector<unsigned char> s=PlaceBytes();
    StreamFile f;const char* why="";
    Check(s.size()==kStreamHeader+kPlaceBindingBytes && ParseStream(s.data(),s.size(),f,&why) && f.kind==kStreamPlace && f.slots.empty(),"a place's file reads",why);
    Check(std::strcmp(f.place.base,"AF_STREAM_RANGE")==0 && std::strcmp(f.place.site,"chiyoda")==0 && std::strcmp(f.place.place,"shinjuku")==0 &&
          f.place.e0==-4096 && f.place.n0==128 && f.place.originY==41.0 && f.place.dataHash==0xFEDCBA9876543210ull && f.place.col[3]==0.375 &&
          f.place.row[2]==-0.5,"its binding");
    const auto refused=[&](std::vector<unsigned char> b,const char* what) { StreamFile g;Check(!ParseStream(b.data(),b.size(),g,&why),what); };
    refused(PlaceBytes(30),"a place's file with slots is refused");
    std::vector<unsigned char> b=s;b.push_back(0);refused(b,"another size is refused");
    b=s;b[4]=1;refused(b,"version 1 is refused");
    b=s;b[4]=3;refused(b,"a pool's version is not a place's");
    b=s;b[38]=2;refused(b,"an unknown kind is refused");
    b=s;std::memset(b.data()+40,0,32);refused(b,"no base map is refused");
    b=s;b[40]='.';refused(b,"a base map that is a path is refused");
    b=s;std::memset(b.data()+40+120,0xFF,8);refused(b,"a polynomial that is not a number is refused");
}
// A map's own ground under the edit table: it survives what the room does to the table and is no part of it.
void OwnGround() {
    struct Slope final : Terrain { double At(double x,double z) const noexcept override { return 100.0+x*0.25-z*0.125; } };
    Edits ed;
    ed.SetBase(std::make_shared<Slope>());
    Check(ed.Sample(400.0,80.0)==190.0 && ed.Base(400.0,80.0)==190.0,"the table reads the map's ground");
    Edits plain;
    Check(ed.Apply(Ev(1,400.0,80.0,20.0,6.0)) && plain.Apply(Ev(1,400.0,80.0,20.0,6.0)) && ed.Hash()==plain.Hash(),"the ground is no part of the hash");
    Check(ed.Sample(400.0,80.0)==184.0,"digs come off it");
    const Edits copy=ed;
    Check(copy.Sample(400.0,80.0)==184.0,"a copy keeps it");
    const std::vector<unsigned char> bytes=ed.Serialize();
    ed.Clear();
    Check(ed.Sample(400.0,80.0)==190.0 && ed.Deserialize(bytes.data(),bytes.size()) && ed.Sample(400.0,80.0)==184.0,"a cleared and refilled table too");
    BlockBuild b;
    BuildBlock(ed,{0,0},100.0,b);
    Check(b.q[0]==QuantizeNear(0.0) && b.q[kCells]==QuantizeNear(256.0),"a block is built from it");
    Check(Same(Edits{}.Sample(1234.0,-567.0),Ground(1234.0,-567.0)),"no map ground: the test range's");
}

// The win probe's waves, a look a frame (16 ms). A foe is its address and which object there it is.
struct Foe { int serial=0; };
struct FoeRef { const Foe* at=nullptr;int serial=0; bool Is(const Foe* o) const { return o==at && o->serial==serial; } };
struct WinGame {
    WinWaves<FoeRef> w;
    std::vector<Foe> heap=std::vector<Foe>(256);
    std::vector<Foe*> living,came,hit;
    std::vector<std::string> said;
    std::uint64_t now=1000;
    int serial=0;
    void Come(int first,int n) { for(int i=first;i<first+n;++i){heap[static_cast<std::size_t>(i)].serial=++serial;living.push_back(&heap[static_cast<std::size_t>(i)]);} }
    // To the next strike, or `ms`; the living struck are left to the caller. Whether it struck.
    bool Run(std::uint64_t ms) {
        for(const std::uint64_t end=now+ms;now<end;) {
            now+=16;
            WinWaves<FoeRef>::Arrival a;
            if(w.Look(now,20000,500,1000,living,[](const Foe* o){return FoeRef{o,o->serial};},came,hit,a))
                said.push_back((a.landed ? "landed " : "")+std::to_string(a.wave)+":"+std::to_string(a.foes));
            if(!hit.empty())return true;
        }
        return false;
    }
};
void WinWaveChecks() {
    using Said=std::vector<std::string>;
    {   // run 7 of 2026-12-23 as it was: the next wave made in the memory of 8 of the last one's, a tick after they fell
        WinGame g;
        g.Come(0,39);
        const std::uint64_t t0=g.now;
        Check(g.Run(30000) && g.hit.size()==39 && g.now-t0>=20000 && g.now-t0<20100,"win: a wave stands its 20 s, then all of it is struck");
        g.living.clear();g.Come(31,32);
        const std::uint64_t t1=g.now;
        Check(g.Run(30000) && g.hit.size()==32 && g.now-t1>=20000,"win: the next one whole, though 8 of it are where 8 struck ones were");
        g.living.clear();g.Come(100,22);
        Check(!g.Run(2200),"win: the transports' wave stands");
        g.Come(130,2);
        Check(!g.Run(12500),"win: two dropped");
        g.Come(140,1);
        Check(!g.Run(2000),"win: one more");
        g.Come(141,1);
        Check(g.Run(30000) && g.hit.size()==26,"win: all of them struck together");
        g.living.clear();
        Check(!g.Run(1000),"win: nobody for a second");
        g.Come(0,27);
        Check(g.Run(30000) && g.hit.size()==27,"win: the leaders");
        Check(g.said==Said{"1:39","2:32","3:22","landed 3:2","landed 3:1","landed 3:1","4:27"},"win: each wave of the script's own number, the drops told apart");
    }
    {   // a wave made over some ticks is one; one that lived is struck again alone, a second later
        WinGame g;
        for(int i=0;i<10;++i){g.Come(i*3,3);g.Run(48);}
        Check(g.Run(30000) && g.hit.size()==30,"win: made over ten ticks, one wave");
        g.living.resize(1);
        const std::uint64_t t=g.now;
        g.Come(50,5);
        Check(g.Run(5000) && g.hit==std::vector<Foe*>{&g.heap[0]} && g.now-t>=1000 && g.now-t<1100,"win: one that lived is struck again alone, a second later");
        g.living.erase(g.living.begin());
        Check(g.Run(30000) && g.hit.size()==5 && g.said==Said{"1:30","2:5"},"win: what came meanwhile is the next wave");
    }
}

void Runtime() {
    // The STREAM file: the installer's layout reads, anything else is refused with a reason.
    {
        const auto full=StreamBytes(kFleetPoolSlots), invalid=StreamBytes(kFleetPoolSlots-1);
        StreamFile fleet;const char* detail="";
        Check(ParseStream(full.data(),full.size(),fleet,&detail) && fleet.slots.size()==144 &&
              std::strcmp(fleet.slots.back().model,"edf6sw_blk_143")==0,"extended battle slots read",detail);
        Check(!ParseStream(invalid.data(),invalid.size(),fleet,&detail),"unsupported intermediate pool size rejected");
    }
    std::vector<unsigned char> s=StreamBytes();
    StreamFile f;const char* why="";
    Check(s.size()==40+112*kPoolSlots && ParseStream(s.data(),s.size(),f,&why),"the installer's STREAM file reads",why);
    Check(f.slots.size()==static_cast<std::size_t>(kPoolSlots) && f.flatQ==8191 && std::strcmp(f.slots[7].model,"edf6sw_blk_07")==0 &&
          f.slots[7].park[0]==-1536.0f && f.slots[7].park[1]==-2400.0f && f.slots[7].park[2]==-512.0f &&
          f.slots[27].park[1]==-2000.0f,"its slots: names and parking places");
    std::vector<unsigned char> bad=s;bad[0]='X';
    Check(!ParseStream(bad.data(),bad.size(),f,&why),"a wrong magic is refused");
    bad=s;bad[4]=2;Check(!ParseStream(bad.data(),bad.size(),f,&why) && std::strstr(why,"install again"),"a pool of version 2, parked at y -600, is refused as an old install");
    bad=s;bad.pop_back();
    Check(!ParseStream(bad.data(),bad.size(),f,&why),"a short file is refused");
    bad=s;bad[16+3]^=0x40;   // block size changed
    Check(!ParseStream(bad.data(),bad.size(),f,&why),"another block size is refused");
    bad=s;std::memcpy(bad.data()+40+112+96,bad.data()+40+96,12);   // slot 1 parked on slot 0's place
    Check(!ParseStream(bad.data(),bad.size(),f,&why),"two slots on one place are refused");
    // Run 19 of 2026-12-22: slot 87 parked at y -600, the ground CreatePlayer's ray found; the player began 600 m under the world.
    bad=s;{const float high=-600.0f;std::memcpy(bad.data()+40+112*87+96+4,&high,4);}
    Check(!ParseStream(bad.data(),bad.size(),f,&why) && std::strstr(why,"stand the player"),"a slot the spawn ray reaches is refused",why);
    Check(StandOnLaid(-600.0,0.72)==0.72+kPutOver && StandOnLaid(0.5,0.72)==0.72+kPutOver,"one under the ground just laid is put on it");
    Check(std::isnan(StandOnLaid(0.72,0.72)) && std::isnan(StandOnLaid(0.70,0.72)) && std::isnan(StandOnLaid(40.0,0.72)) &&
          std::isnan(StandOnLaid(NAN,0.72)) && std::isnan(StandOnLaid(-600.0,NAN)),"one on it or over it is left; no height, no move");

    // Run 20 of 2026-12-22, prague and sakae: "5 allies, 0 enemies". No pool block over y -1000 any more and none laid yet, so the ray of
    // each member of the script's groups found nothing and the game made none; the runs before found a parked slot 600 m down.
    SpawnPut sp=SpawnOn(false,0.0,13.9);
    Check(sp.stands && sp.ours && sp.y==13.9+kSpawnLift,"a member the ray finds no ground for is made on the streamed ground");
    sp=SpawnOn(true,-600.0,13.9);
    Check(sp.stands && sp.ours && sp.y==13.9+kSpawnLift,"what the ray finds under the world is not the ground");
    sp=SpawnOn(true,31.5,13.9);
    Check(sp.stands && !sp.ours && sp.y==31.5,"a roof the ray finds is kept");
    sp=SpawnOn(true,13.91,13.9);
    Check(sp.stands && !sp.ours && sp.y==13.91,"the ground laid already is the game's own answer");
    sp=SpawnOn(false,0.0,NAN);
    Check(!sp.stands && !sp.ours,"no streamed ground there: the game's answer, whatever it is");

    // Nearest-step quantisation: every height within half a step of its stored value (the dig's floor is not).
    double worst=0.0;
    for(int i=0;i<20000;++i) {
        const double h=-300.0+i*0.0317;
        worst=std::max(worst,std::fabs(StoredLocal(QuantizeNear(h))-h));
    }
    char d[128];std::snprintf(d,sizeof d,"worst %.5f m, half a step %.5f m",worst,kHalfStep);
    Check(worst<=kHalfStep+1e-4,"a stored sample is within half a step of its height",d);
    Check(kBodyY+static_cast<double>(kHeightOffset)>=-3000.0 && kBodyY+kHeightMax<=3000.0,"a live block's box is inside the stock physics world");

    // The surface: on the grid the stored samples, between them the fold; it never leaves the final ground by more than
    // half a step plus the cell's own bend.
    Edits ed;
    ed.Apply(Ev(1,612.0,-300.0,40.0,9.0));
    const double oy=-37.25;
    const double gx=608.0,gz=-304.0;
    Check(std::fabs(SurfaceY(ed,oy,gx,gz)-(StoredLocal(QuantizeNear(ed.Sample(gx,gz)-oy))+oy))<1e-9,"on a grid point: its stored sample");
    double bend=0.0;
    for(int i=0;i<4000;++i) {
        const double x=500.0+i*0.173,z=-380.0+i*0.091;
        bend=std::max(bend,std::fabs(SurfaceY(ed,oy,x,z)-ed.Sample(x,z)));
    }
    std::snprintf(d,sizeof d,"worst %.3f m",bend);
    Check(bend<1.5,"the surface follows the dug ground within a cell's bend",d);
    // The fold: the B-C diagonal splits a cell; both triangles meet on it.
    Check(std::fabs(FoldHeight(0,1,2,7,0.5,0.5)-1.5)<1e-12 && std::fabs(FoldHeight(0,1,2,7,0.5000001,0.5000001)-1.5)<1e-5,"the fold is continuous on B-C");
    Check(FoldHeight(0,1,2,7,1,1)==7.0 && FoldHeight(0,1,2,7,0,0)==0.0,"corners A and D");

    // The block build: its samples are the surface's, its leaves' vertices the samples' own heights, neighbours share an edge.
    BlockBuild a,b;
    BuildBlock(ed,{0,-1},oy,a);
    BuildBlock(ed,{1,-1},oy,b);
    Check(a.q.size()==static_cast<std::size_t>(kSamples*kSamples) && a.verts.size()==static_cast<std::size_t>(kLeaves*kLeafVerts),"a block's sizes");
    bool edge=true;
    for(int j=0;j<kSamples;++j)edge=edge && a.q[static_cast<std::size_t>(j)*kSamples+kCells]==b.q[static_cast<std::size_t>(j)*kSamples];
    Check(edge,"neighbours' shared edge stores the same samples");
    const int i=152,j=176;   // in the crater (world 608, -848 + 704 = -320)
    const int lc=i/kLeafCells,lr=j/kLeafCells,c=i%kLeafCells,r=j%kLeafCells;
    const terraindig::Vertex& v=a.verts[static_cast<std::size_t>(lr*kLeavesPerSide+lc)*kLeafVerts+static_cast<std::size_t>(r)*kLeafSide+c];
    Check(v.p[0]==static_cast<float>(i*kCell) && v.p[2]==static_cast<float>(j*kCell) &&
          v.p[1]==Dequantize(a.q[static_cast<std::size_t>(j)*kSamples+i]),"a vertex: its sample's model place and stored height");
    Check(std::fabs(static_cast<double>(v.p[1])+kBodyY+oy-SurfaceY(ed,oy,i*kCell,-1024.0+j*kCell))<1e-3,"the vertex is the surface there");
    const double nl=std::sqrt(v.n[0]*v.n[0]+v.n[1]*v.n[1]+v.n[2]*v.n[2]);
    Check(std::fabs(nl-1.0)<1e-5 && v.n[1]>0.5f,"normals are unit and up");
    bool boxes=true;
    for(int k=0;k<kLeaves;++k)boxes=boxes && a.lo[k]<=a.hi[k];
    Check(boxes,"each leaf's y range");
    // A dig changes only the blocks it reaches, and a rebuilt block is the same bits.
    BlockBuild again;
    BuildBlock(ed,{0,-1},oy,again);
    Check(again.q==a.q,"a rebuild is the same");
    // The leaf of a chunk's box.
    Check(LeafOf(64.0f,64.0f,64.0f,64.0f)==0 && LeafOf(960.0f,192.0f,64.0f,64.0f)==1*kLeavesPerSide+7,"a leaf's box gives its place");
    Check(LeafOf(64.0f,64.0f,32.0f,64.0f)==-1 && LeafOf(1088.0f,64.0f,64.0f,64.0f)==-1 && LeafOf(70.0f,64.0f,64.0f,64.0f)==-1,"other boxes are none");

    // The window: the stock +-3000 world holds the 4 x 4 blocks of [-2048, 2048] at origin 0.
    Window w;w.half=3000.0;w.margin=100.0;
    double lo[2],hi[2];
    Check(WindowRect(w,lo,hi) && lo[0]==-2048.0 && hi[0]==2048.0 && lo[1]==-2048.0 && hi[1]==2048.0,"the window's blocks at origin 0");
    Check(InWindow(w,{-2,-2}) && InWindow(w,{1,1}) && !InWindow(w,{2,0}) && !InWindow(w,{-3,0}),"which blocks fit");
    w.origin.x=300.0;
    Check(WindowRect(w,lo,hi) && lo[0]==-2348.0 && hi[0]==2772.0,"an origin off the grid shifts the window");
    w.origin.x=0.0;w.half=500.0;
    Check(!WindowRect(w,lo,hi),"a world too small for a block: none");
    // Plan in the window: a focus at the edge asks only for the window's blocks.
    w.half=3000.0;
    std::vector<Slot> slots(kPoolSlots);
    const PlanResult pr=Plan({{1900.0,0.0,1536.0,kPlayer}},slots,{},PlanParams{100,512.0},&w);
    bool allIn=!pr.ops.empty();
    for(const Op& o:pr.ops)allIn=allIn && InWindow(w,o.to);
    Check(allIn && pr.unmet.empty(),"a focus near the edge: only blocks inside the window");

    // Split the players across opposite corners. Fill all other blocks with
    // live squads, then move both players away, including into a shared block.
    {
        Window world;world.half=6000;
        Occupancy fight;
        for(int bx=-5;bx<5;++bx)for(int bz=-5;bz<5;++bz) {
            fight.Add(world,BlockCentreX({bx,bz}),BlockCentreZ({bx,bz}),false);
        }
        fight.Add(world,-4900,-4900,true);
        fight.Add(world,4900,4900,true);
        fight.Add(world,4901,4901,true);
        fight.Add(world,NAN,0,true);
        fight.Add(world,6000,0,true);
        std::vector<Focus> needs;
        std::set<BlockKey> held;
        std::vector<BlockKey> standing;
        fight.Append(needs,held,standing);
        Check(standing.size()==100 && held.size()==100 && fight.players.size()==2,"players and swarms share occupied blocks");
        std::vector<Slot> ground(kPoolSlots);
        const auto lay=Plan(needs,ground,held,PlanParams{100,512},&world);
        ApplyOps(ground,lay.ops);
        Check(lay.unmet.empty() && lay.deferred.empty() && CountUsed(ground)==100,"full physics window remains live");
        fight.players.clear();
        fight.Add(world,5,5,true);
        needs.clear();held.clear();standing.clear();
        fight.Append(needs,held,standing);
        const auto away=Plan(needs,ground,held,PlanParams{2,512},&world);
        Check(away.ops.empty() && away.unmet.empty() && Assigned(ground,{-5,-5}) && Assigned(ground,{4,4}),
              "distant fights retain both floors after all players move away");
        Occupancy party;
        party.Add(world,-4800,3500,true);party.Add(world,4550,-4500,true);party.Add(world,500,500,false);
        needs.clear();held.clear();standing.clear();
        party.Append(needs,held,standing);
        std::vector<Slot> small(3);
        const auto tight=Plan(needs,small,held,PlanParams{3,512},&world);
        ApplyOps(small,tight.ops);
        Check(Assigned(small,{-5,3}) && Assigned(small,{4,-5}) && Assigned(small,{0,0}),
              "live combat ground beats remote view prefetch on a tight budget");
    }
    // A real place's core: laid with the player's block, kept while the players and their fights are elsewhere.
    {
        Window world;world.half=6000;
        std::vector<Focus> foci{{0,0,0.0,kFooting}};
        std::set<BlockKey> held;
        std::vector<BlockKey> first{{0,0}};
        AppendCore(foci,held,&first);
        Check(held.size()==16 && first.size()==16 && held.count({-2,-2}) && held.count({1,1}),"the core is the 4 x 4 blocks round the origin, once each");
        std::vector<Slot> ground(95);
        ApplyOps(ground,Plan(foci,ground,held,PlanParams{2+static_cast<int>(first.size()),512},&world).ops);
        Check(Assigned(ground,{-2,-2}) && Assigned(ground,{1,1}) && CountUsed(ground)==16,"the core has its slots on the first live tick");
        // three players in three corners, a fight round each: every other slot is wanted, the core stays
        for(int step=0;step<60;++step) {
            foci={{-4600,4600,1536,kPlayer},{4600,4600,1536,kPlayer},{4600,-4600,1536,kPlayer}};
            held.clear();
            AppendCore(foci,held,nullptr);
            ApplyOps(ground,Plan(foci,ground,held,PlanParams{2,512},&world).ops);
        }
        bool core=true;
        for(int x=-2;x<=1;++x)for(int z=-2;z<=1;++z)core=core && Assigned(ground,{x,z});
        Check(core && Assigned(ground,{-5,4}) && Assigned(ground,{4,4}) && Assigned(ground,{4,-5}),"dispersed players: their ground and the core");
    }
    // The navigation files' names on a place: the base map's path becomes the place's, another map's stays.
    {
        std::wstring to;
        Check(PlaceNavigationPath(L"app:/Map/af_stream_range.mac",L"AF_STREAM_RANGE",L"AF_PLACE_SAKAE",to) && to==L"app:/Map/AF_PLACE_SAKAE.mac",
              "a place's navigation is its own");
        Check(!PlaceNavigationPath(L"app:/Map/EDF6BLD_SAKAE_P00_P00.mac",L"AF_STREAM_RANGE",L"AF_PLACE_SAKAE",to) &&
              !PlaceNavigationPath(L"app:/Map/AF_STREAM_RANGE.mac",L"",L"",to) && !PlaceNavigationPath(L"AF_STREAM_RANGE",L"AF_STREAM_RANGE",L"X",to),
              "no other map's name is touched");
    }
    // The racetrack: continuous, a lap is its perimeter.
    double x0,z0,x1,z1;
    TrackAt(1700.0,1000.0,0.0,&x0,&z0);
    TrackAt(1700.0,1000.0,4.0*2700.0,&x1,&z1);
    Check(x0==-1700.0 && z0==-1000.0 && x1==x0 && z1==z0,"the track closes after one lap");
    double jump=0.0,px=x0,pz=z0;
    for(int k=1;k<=11000;++k) {
        double x,z;TrackAt(1700.0,1000.0,k*1.0,&x,&z);
        jump=std::max(jump,std::hypot(x-px,z-pz));px=x;pz=z;
    }
    Check(jump<=1.0+1e-9,"the track has no jump");

    // The probe's requests.
    WinWaveChecks();
    ProbeRequest q;
    Check(ParseProbe("status",q,&why) && q.kind==ProbeRequest::kStatus,"probe status");
    Check(ParseProbe("stop",q,&why) && q.kind==ProbeRequest::kStop,"probe stop");
    Check(ParseProbe(" dig 100.5 -2000",q,&why) && q.kind==ProbeRequest::kDig && q.x==100.5 && q.z==-2000.0 && q.radius==20.0 &&
          q.depth==6.0,"probe dig with defaults");
    Check(ParseProbe("dig 1 2 30 9",q,&why) && q.radius==30.0 && q.depth==9.0,"probe dig with radius and depth");
    Check(!ParseProbe("dig 1",q,&why) && !ParseProbe("dig 1 2 0",q,&why) && !ParseProbe("dig 1 2 5 50",q,&why),"bad digs refused");
    Check(ParseProbe("racetrack",q,&why) && q.kind==ProbeRequest::kTrack && q.dist==50000.0 && q.slots==9 && q.hold==10.0,"racetrack defaults");
    Check(ParseProbe("racetrack hold=0",q,&why) && q.hold==0.0 && ParseProbe("racetrack hold=30",q,&why) && q.hold==30.0 &&
          !ParseProbe("racetrack hold=-1",q,&why) && !ParseProbe("racetrack hold=500",q,&why),"racetrack hold: 0..120 s");
    Check(ParseProbe("racetrack",q,&why) && q.tow==0 && ParseProbe("racetrack tow=1 speed=300",q,&why) && q.tow==1 && q.speed==300.0 &&
          !ParseProbe("racetrack tow=2",q,&why) && !ParseProbe("racetrack tow=0.5",q,&why),"racetrack tow: 0 or 1");
    Check(ParseProbe("racetrack",q,&why) && q.outer==0 && ParseProbe("racetrack tow=1 outer=1",q,&why) && q.outer==1 && q.tow==1 &&
          !ParseProbe("racetrack outer=2",q,&why),"racetrack outer: 0 or 1");
    Check(ParseProbe("racetrack dist=20000 speed=300 slots=12 digs=2 xh=1500",q,&why) && q.dist==20000.0 && q.speed==300.0 &&
          q.slots==12 && q.digs==2 && q.xh==1500.0,"racetrack options");
    Check(ParseProbe("racetrack slots=100",q,&why) && q.slots==kPoolSlots &&
          ParseProbe("away",q,&why) && q.kind==ProbeRequest::kAway,"full pool and offline departure probe");
    Check(ParseProbe("win",q,&why) && q.kind==ProbeRequest::kWin && !ParseProbe("win now",q,&why),"the battle's forced win");
    Check(!ParseProbe("racetrack slots=101",q,&why) && !ParseProbe("racetrack fast=1",q,&why) && !ParseProbe("racetrack dist",q,&why) &&
          !ParseProbe("status now",q,&why) && !ParseProbe("fly",q,&why) && !ParseProbe(nullptr,q,&why),"bad requests refused");
    Check(ParseProbe("far",q,&why) && q.kind==ProbeRequest::kFar && q.dist==5000.0 && ParseProbe("far 8000",q,&why) && q.dist==8000.0 &&
          !ParseProbe("far 10",q,&why) && !ParseProbe("far x",q,&why) && !ParseProbe("far 5000 1",q,&why),"probe far: DIST 100..100000");
    Check(ParseProbe("straight",q,&why) && q.kind==ProbeRequest::kStraight && q.dist==50000.0 && q.alt==30.0 && q.shiftAt==8192.0 &&
          ParseProbe("straight dist=20000 speed=300 alt=100 shiftat=4096",q,&why) && q.dist==20000.0 && q.speed==300.0 && q.alt==100.0 &&
          q.shiftAt==4096.0,"probe straight: defaults and options");
    Check(ParseProbe("straight terrain=1",q,&why) && q.terrainOnly && ParseProbe("straight",q,&why) && !q.terrainOnly &&
          !ParseProbe("straight terrain=2",q,&why),"explicit surface-only traversal leaves range vehicles alone");
    Check(ParseProbe("straight dist=96000 terrain=1",q,&why) && q.terrainOnly && q.dist==96000 &&
          !ParseProbe("straight dist=130000 terrain=1",q,&why),"long terrain-only test crosses the regional boundary");
    Check(ParseProbe("straight dist=180000 speed=800 terrain=1 battle=1 hit=1",q,&why) && q.battle && q.hit &&
          !ParseProbe("straight hit=1",q,&why) && !ParseProbe("straight dist=220000 battle=1",q,&why),
          "rear combat diagnostic is opt-in and bound to the long battle crossing");
    Check(ParseProbe("straight dist=180000 speed=4000 terrain=1 battle=1 engage=1",q,&why) && q.engage && !q.hit &&
          !ParseProbe("straight dist=180000 speed=4000 terrain=1 battle=1 engage=1 hit=1",q,&why) &&
          !ParseProbe("straight dist=180000 speed=4000 terrain=1 battle=1",q,&why) &&
          !ParseProbe("straight dist=180000 speed=4001 terrain=1 battle=1 engage=1",q,&why) &&
          !ParseProbe("straight engage=1",q,&why),"passive mission test cannot issue damage or bypass normal crossing limits");
    Check(ParseProbe("straight dist=320000 speed=8000 terrain=1 battle=1 engage=1",q,&why) &&
          ParseProbe("straight dist=480000 speed=8000 terrain=1 battle=1 engage=1",q,&why) &&
          !ParseProbe("straight dist=520000 speed=8000 terrain=1 battle=1 engage=1",q,&why) &&
          !ParseProbe("straight dist=320000 speed=8000 terrain=1 battle=1 hit=1",q,&why),"outer-tier test controls");
    Check(ParseProbe("straight dist=54000 speed=800 terrain=1 reserve=1",q,&why) && q.reserve &&
          !ParseProbe("straight dist=54000 speed=800 terrain=1 reserve=1 battle=1",q,&why) &&
          !ParseProbe("straight dist=54000 speed=800 reserve=1",q,&why),"independent floor test is isolated");
    Check(ParseProbe("straight dist=54000 speed=800 terrain=1 pressure=1",q,&why) && q.pressure &&
          !ParseProbe("straight dist=54000 speed=800 terrain=1 reserve=1 pressure=1",q,&why) &&
          !ParseProbe("straight dist=54000 speed=800 terrain=1 pressure=1 hit=1",q,&why),"physical overflow test is separate");
    Check(ParseProbe("straight dist=54000 speed=800 terrain=1 projectiles=1",q,&why) && q.projectiles &&
          !ParseProbe("straight dist=54000 terrain=1 projectiles=1 pressure=1",q,&why) &&
          !ParseProbe("straight dist=180000 terrain=1 projectiles=1 engage=1 battle=1",q,&why),
          "two real shots are separate from passive and synthetic controls");
    Check(ParseProbe("straight dist=54000 speed=800 terrain=1 projectiles=1 seam=1",q,&why) && q.seam &&
          !ParseProbe("straight dist=54000 terrain=1 seam=1",q,&why),"cross-tile test cannot inject an unpaired blast");
    Check(ParseProbe("straight dist=510000 speed=8000 terrain=1 battle=1 engage=1",q,&why) &&
          ParseProbe("straight dist=510000 speed=8000 terrain=1 battle=1 engage=1 angle=270",q,&why) &&
          q.dirX==0. && q.dirZ== -1. &&
          ParseProbe("straight dist=720000 speed=11313 terrain=1 battle=1 engage=1 angle=45",q,&why) &&
          std::abs(q.dirX*q.dist-509116.88)<.01 && std::abs(q.dirZ*q.dist-509116.88)<.01 &&
          !ParseProbe("straight dist=720000 speed=11314 terrain=1 battle=1 engage=1 angle=45",q,&why) &&
          !ParseProbe("straight dist=720000 speed=8000 terrain=1 battle=1 engage=1 angle=30",q,&why) &&
          ParseProbe("straight dist=512000 speed=8000 terrain=1 battle=1 engage=1",q,&why) &&
          ParseProbe("straight dist=516000 speed=8000 terrain=1 battle=1 engage=1 return=1 roundsync=1",q,&why) &&
          !ParseProbe("straight dist=516001 speed=8000 terrain=1 battle=1 engage=1",q,&why) &&
          ParseProbe("straight dist=728000 speed=11313 terrain=1 battle=1 engage=1 angle=45 return=1 roundsync=1",q,&why) &&
          !ParseProbe("straight dist=728000 speed=11313 terrain=1 battle=1 engage=1 angle=44 return=1 roundsync=1",q,&why) &&
          !ParseProbe("straight dist=728001 speed=11313 terrain=1 battle=1 engage=1 angle=45 return=1 roundsync=1",q,&why) &&
          !ParseProbe("straight dist=500000 speed=8000 terrain=1 battle=1 engage=1 angle=360",q,&why) &&
          !ParseProbe("straight dist=500000 speed=800 terrain=1 battle=1 return=1",q,&why) &&
          !ParseProbe("straight dist=500000 speed=800 terrain=1 battle=1 engage=1 hit=1 return=1",q,&why) &&
          ParseProbe("straight dist=720000 speed=11313 terrain=1 battle=1 engage=1 angle=225 return=1",q,&why) &&
          q.returnTrip && q.dirX<0. && q.dirZ<0. &&
          ParseProbe("straight dist=510000 speed=8000 terrain=1 battle=1 engage=1 return=1 roundsync=1",q,&why) && q.roundSync &&
          !ParseProbe("straight dist=510000 speed=8000 terrain=1 battle=1 engage=1 roundsync=1",q,&why) &&
          !ParseProbe("straight dist=180000 speed=4000 terrain=1 battle=1 engage=1 return=1 roundsync=1",q,&why),
          "diagonal route still obeys both proven axis limits");
    Check(ParseProbe("straight dist=1000000 speed=8000 terrain=1 journey=1 return=1 angle=0",q,&why) &&
          q.journey && q.returnTrip && !q.battle && q.dirX==1. &&
          ParseProbe("straight dist=2000000 speed=8000 terrain=1 journey=1 return=1 angle=270",q,&why) && q.dirZ== -1. &&
          ParseProbe("straight dist=5000000 speed=8000 terrain=1 journey=1 return=1 angle=225",q,&why) &&
          !ParseProbe("straight dist=1000000 speed=8000 terrain=1 journey=1",q,&why) &&
          !ParseProbe("straight dist=1000000 speed=8000 journey=1 return=1",q,&why) &&
          !ParseProbe("straight dist=1000000 speed=8000 terrain=1 journey=1 return=1 battle=1",q,&why) &&
          !ParseProbe("straight dist=1000000 speed=8000 terrain=1 journey=1 return=1 engage=1",q,&why) &&
          !ParseProbe("straight dist=1000000 speed=8000 terrain=1 journey=1 return=1 hit=1",q,&why) &&
          !ParseProbe("straight dist=1000000 speed=8000 terrain=1 journey=1 return=1 roundsync=1",q,&why) &&
          !ParseProbe("straight dist=5000001 speed=8000 terrain=1 journey=1 return=1",q,&why) &&
          !ParseProbe("straight dist=1000000 speed=8001 terrain=1 journey=1 return=1",q,&why) &&
          !ParseProbe("straight dist=1000000 speed=8000 terrain=1 battle=1 return=1 engage=1",q,&why),
          "empty range journeys cannot bypass battle crossing controls or fire a round");
    Check(!ParseProbe("straight dist=70000",q,&why) && !ParseProbe("straight shiftat=100",q,&why) && !ParseProbe("straight xh=5",q,&why) &&
          !ParseProbe("straight 5",q,&why),"bad straight flights refused");
}
// ----------------------------------------------------------------------------------------------- shells leaving the window
void FarShellTests() {
    Edits ed;
    Window w;w.half=2148.0;w.margin=100.0;   // the ground: blocks -2..1, local -2048..2048
    const double g[3]={0.0,-9.8,0.0};
    double lo[2],hi[2];
    Check(WindowRect(w,lo,hi) && lo[0]==-2048.0 && hi[0]==2048.0,"the test window's ground is +-2048 m");
    // lobbed from over the middle to 5 km along +x, 10 s
    const double ty=ed.Sample(5000.0,0.0);
    double p[3]={0.0,ed.Sample(0.0,0.0)+300.0,0.0};
    double v[3]={500.0,(ty-p[1]+0.5*9.8*100.0)/10.0,0.0};
    Impact im=PredictImpact(ed,p,v,g,60.0,0.25);
    Check(im.hit && std::fabs(im.x-5000.0)<30.0 && std::fabs(im.t-10.0)<0.1,"the lob lands 5 km out at 10 s");
    Check(FarShellCall(w,p,v,im,1.0/60.0)==FarCall::kWait,"landing outside, still well inside the Havok world: wait");
    // stepped at 60 Hz: taken once its next step is past the side (x > 2148), never after
    int steps=0;FarCall c=FarCall::kWait;
    while(c==FarCall::kWait && steps<10000) {
        const double dt=1.0/60.0;
        for(int i=0;i<3;++i){p[i]+=v[i]*dt+0.5*g[i]*dt*dt;v[i]+=g[i]*dt;}
        ++steps;
        im=PredictImpact(ed,p,v,g,60.0,0.25);
        c=FarShellCall(w,p,v,im,dt);
    }
    char d[96];std::snprintf(d,sizeof(d),"taken at x=%.1f after %d steps, landing at %.1f in %.2f s",p[0],steps,im.x,im.t);
    Check(c==FarCall::kTake && p[0]<2148.0 && p[0]+v[0]/60.0>=2148.0 && std::fabs(im.x-5000.0)<30.0,"taken just before it leaves the Havok world",d);
    // landing on the window's ground: left to the game, however close to the side
    const double in[3]={1000.0,ed.Sample(1000.0,0.0)+50.0,0.0},inV[3]={300.0,0.0,0.0};
    const Impact inside=PredictImpact(ed,in,inV,g,60.0,0.25);
    Check(inside.hit && inside.x<2048.0 && FarShellCall(w,in,inV,inside,1.0/60.0)==FarCall::kLeave,"landing on the window's ground: left");
    // landing past the ground's edge but inside the Havok world (the 100 m margin): taken the step it lands
    Impact edge;edge.hit=true;edge.x=2100.0;edge.z=0.0;edge.t=0.01;
    const double atEdge[3]={2099.0,0.0,0.0},slow[3]={10.0,-10.0,0.0};
    Check(FarShellCall(w,atEdge,slow,edge,1.0/60.0)==FarCall::kTake,"landing in the margin (no ground) this step: taken");
    edge.t=2.0;
    Check(FarShellCall(w,atEdge,slow,edge,1.0/60.0)==FarCall::kWait,"landing in the margin later: wait");
    Impact none;
    Check(FarShellCall(w,atEdge,slow,none,1.0/60.0)==FarCall::kLeave,"no impact predicted: left to the game");
    // the origin moved: the window with it
    Window moved=w;moved.origin.x=5120.0;
    Impact there;there.hit=true;there.x=5000.0;there.z=0.0;there.t=5.0;
    const double mp[3]={0.0,300.0,0.0},mv[3]={0.0,0.0,0.0};
    Check(FarShellCall(moved,mp,mv,there,1.0/60.0)==FarCall::kLeave,"5 km out is inside a window round x=5120: left");
    // the probe's shot (LobPast) from anywhere a run may stand, in every size of window: past the window's ground, taken before
    // it leaves the Havok world. (The live track of 2026-12-22: 71.7 km flat from (-4608, 4608) ran into the window's hills.)
    int shots=0,past=0;
    double worstX=0.0,worstZ=0.0;
    for(const double half:{2148.0,20580.0,65636.0})
        for(const double ox:{0.0,40960.0})
            for(const double sx:{-4608.0,0.0,1500.0})
                for(double sz=-6144.0;sz<=6144.0;sz+=1536.0) {
                    if(std::fabs(sx)>half-300.0 || std::fabs(sz)>half-300.0)continue;
                    Window ww;ww.half=half;ww.margin=100.0;ww.origin.x=ox;
                    ++shots;
                    FarLob lob=LobPast(ed,ww,ox+sx,sz,5000.0);
                    Impact land=PredictImpact(ed,lob.p,lob.v,lob.a,30.0,0.25);
                    bool good=lob.ok && std::fabs(lob.p[0]-ox)<half && land.hit && !LandsInside(ww,land.x,land.z);
                    if(good) {   // flown at 60 Hz as AddShells does
                        FarCall fc=FarCall::kWait;
                        for(int n=0;n<1800 && fc==FarCall::kWait;++n) {
                            for(int i=0;i<3;++i){lob.p[i]+=lob.v[i]/60.0+0.5*lob.a[i]/3600.0;lob.v[i]+=lob.a[i]/60.0;}
                            const double pl[3]={lob.p[0]-ox,lob.p[1],lob.p[2]};
                            land=PredictImpact(ed,lob.p,lob.v,lob.a,30.0,0.25);
                            fc=FarShellCall(ww,pl,lob.v,land,1.0/60.0);
                        }
                        good=fc==FarCall::kTake && !LandsInside(ww,land.x,land.z) && std::fabs(lob.p[0]-ox)<half;
                    }
                    if(good)++past;else {worstX=land.x-ox;worstZ=sz;}
                }
    std::snprintf(d,sizeof(d),"%d of %d; one lands at local x=%.0f z=%.0f",past,shots,worstX,worstZ);
    Check(shots>100 && past==shots,"the probe's shot is taken past every window",d);
    // the queue: due in landing order; invalid rows refused
    FarShells q;
    Check(q.Push(FarShell{10.0,0.0,20.0,4.0,300}) && q.Push(FarShell{20.0,0.0,20.0,4.0,100}) && q.Push(FarShell{30.0,0.0,20.0,4.0,900}),"queued");
    Check(!q.Push(FarShell{0.0,0.0,0.0,4.0,1}) && !q.Push(FarShell{0.0,0.0,5.0,0.0,1}) && !q.Push(FarShell{std::nan(""),0.0,5.0,1.0,1}),
          "a shell that digs nothing is not queued");
    const std::vector<FarShell> due=q.TakeDue(500);
    Check(due.size()==2 && due[0].x==20.0 && due[1].x==10.0 && q.Size()==1,"due by 500: two, in landing order");
    Check(q.TakeDue(500).empty() && q.TakeDue(900).size()==1 && q.Size()==0,"each taken once");
    FarShells full;
    std::size_t in2=0;
    constexpr std::size_t salvo=32768;
    for(std::size_t i=0;i<salvo;++i)in2+=full.Push(FarShell{double(i),1.0,5.0,1.0,1+(i%2)}) ? 1u : 0u;
    Check(in2==salvo && full.Size()==salvo && full.TakeDue(0).empty(),"large combat salvo retained at full scale");
    auto first=full.TakeDue(1),second=full.TakeDue(2);
    bool ordered=first.size()==salvo/2 && second.size()==salvo/2;
    for(std::size_t i=0;ordered && i<salvo/2;++i)
        ordered=first[i].x==double(2*i) && second[i].x==double(2*i+1);
    Check(ordered && !full.Size() && full.TakeDue(5).empty(),"same-time hits stable, once only");
    Check(!full.Push(FarShell{1.,2.,std::numeric_limits<double>::infinity(),1.,42}),"invalid radius refused");
    Check(full.Push(FarShell{1.,2.,4.,0.,42,5.,300.f,2}),"damage survives a zero crater depth");
    full.Clear();
    Check(full.Size()==0,"cleared");
    FarShell returning{83333.,-2700.,25.,4.,3500,1200.,100.f,3};
    Window leaving{{0.,0.,0.},65636.,100.},arriving{{40960.,1600.,0.},65636.,100.};
    Check(!Reentered(returning,leaving,true,true) && Reentered(returning,arriving,true,true) &&
          !Reentered(returning,arriving,false,true) && !Reentered(returning,arriving,true,false),
          "arrivals recheck ownership, terrain probes and cold blocks cannot touch native actors");
    float local[4]{};
    FarCentre(returning,arriving.origin,local);
    Check(local[0]==42373.f && local[1]==-400.f && local[2]==-2700.f && local[3]==1.f,
          "world-space blast converts once under the new epoch");
    // the crater it digs: the edit table's, so the block built there (when it is laid) has it
    Edits dug;
    const double before=dug.Sample(5000.0,0.0);
    Check(dug.Apply(Ev(1,5000.0,0.0,20.0,4.0)) && dug.Sample(5000.0,0.0)<before-3.9,"its event digs the far ground");
    BlockBuild b0,b1;
    const BlockKey k=BlockOf(5000.0,0.0);
    BuildBlock(ed,k,0.0,b0);BuildBlock(dug,k,0.0,b1);
    Check(b0.q!=b1.q,"the block built there has the crater");
}
// The range's laid samples, which the installer's grass is set on (pylib/streamworld.py _range_samples): the same digest
// is in tests/test_stream_range_grass.py.
constexpr std::uint64_t kRangeGrass=0x2FBDB435FCF309D6ull;
void RangeGrass() {
    std::vector<unsigned char> bytes;
    for(int z=-1252;z<=1252;z+=4)for(int x=-1252;x<=1252;x+=4) {
        const std::uint16_t q=QuantizeNear(Ground(x,z)-kRangeOriginY);
        bytes.push_back(static_cast<unsigned char>(q&0xFF));bytes.push_back(static_cast<unsigned char>(q>>8));
    }
    const std::uint64_t h=terraindig::Fnv1a64(bytes.data(),bytes.size());
    if(h!=kRangeGrass)std::printf("range samples: 0x%016llX\n",static_cast<unsigned long long>(h));
    Check(h==kRangeGrass,"the range's samples are those its grass is set on");
}

void OpeningTests() {
    // The worm measures the floor before each cut. Reusing its remaining depth as an absolute
    // depth would leave the tunnel shallow. A zero cell samples the point without a far cell's footprint.
    const auto tunnel=[](std::uint8_t shape) {
        Edits cuts;
        double shallowest=11.;
        for(unsigned step=0;step<8;++step) {
            const double x=6.*step;
            const double depth=std::clamp(11.-cuts.Dig(x,0.),0.,16.);
            Check(cuts.Apply({step+1,shape,x,0.,13.,depth}),"apply remaining worm cut");
            const double dug=cuts.Dig(x,0.);
            if(shape==kOpening)Check(std::fabs(dug-11.)<=.001,"each worm cut reaches 11 m");
            Check(std::fabs(surface::FarDig(cuts,x,0.,0.)-dug)<=.001,"far and collision point depth agree");
            shallowest=std::min(shallowest,dug);
        }
        for(unsigned step=0;step<8;++step) {
            const double x=6.*step;
            Check(std::fabs(surface::FarDig(cuts,x,0.,0.)-cuts.Dig(x,0.))<=.001,"completed tunnel agrees at each point");
        }
        return shallowest;
    };
    tunnel(kOpening);
    const double counterexample=tunnel(kOpening|kReuse);
    Check(counterexample<9.,"a reused incremental cut leaves a shallow tunnel");
    std::printf("worm       shallowest cut with reuse %.6f m\n",counterexample);

    Edits holes;
    Event mouth{1,kOpening|kReuse,-252,220,4.4,3.168};
    Check(holes.Apply(mouth),"first opening");
    const double single=holes.Dig(-252,220),distant=surface::FarDig(holes,-252,220,4.);
    for(unsigned id=2;id<=20;++id) {
        mouth.seq=id;
        Check(holes.Apply(mouth),"repeated opening with unique sequence");
    }
    Check(single>0 && Same(holes.Dig(-252,220),single),"twenty openings dig one mouth");
    Check(distant>0 && Same(surface::FarDig(holes,-252,220,4.),distant),"twenty distant openings dig one mouth");

    // Synthetic staggered breaches around the 1B player (-252.5, 220.8), on the 4 m lattice.
    constexpr double centres[][2]={
        {-252.5,220.8},{-252.4,221.7},{-253.1,222.3},{-251.6,222.1},
        {-252.7,222.6},{-251.8,220.9},{-252.9,221.1},{-253.2,221.9},
        {-252.1,223.1},{-252.3,222.7},{-252.6,221.5},
    };
    Edits staggered;
    mouth.seq=0;
    for(const auto& pos:centres) {
        ++mouth.seq;mouth.x=pos[0];mouth.z=pos[1];
        Check(staggered.Apply(mouth),"staggered breach");
    }
    double deepest=0;
    for(int x=-264;x<=-240;x+=4)for(int z=208;z<=232;z+=4)
        deepest=std::max(deepest,staggered.Dig(x,z));
    std::printf("openings   twenty %.6f m, distant %.6f m, staggered max %.6f m\n",
                holes.Dig(-252,220),surface::FarDig(holes,-252,220,4.),deepest);
    Check(deepest>0 && deepest<=3.168+1./65536.,"staggered breaches cannot dig a shaft");

    Edits mixed,paved;
    const Event opening{1,kOpening|kReuse,-252,220,4.4,3.168},blast{2,0,-252,220,4.4,1.25};
    Check(mixed.Apply(opening) && mixed.Apply(blast) && Same(mixed.Dig(-252,220),single+1.25),
          "ordinary blast adds to an opening");
    Check(mixed.Apply({3,0,-252,220,4.4,1.25}) && Same(mixed.Dig(-252,220),single+2.5),
          "ordinary blasts still stack");
    Check(holes.Apply({21,kRidge,-252,220,4.4,1.}) && Same(holes.Dig(-252,220),single) &&
          Same(surface::FarDig(holes,-252,220,4.),distant),"a bank does not fill an opening");
    Check(paved.Apply({1,5|kReuse,-252,220,4.4,3.168}) && paved.Apply({2,5|kReuse,-252,220,4.4,3.168}) &&
          Same(paved.Dig(-252,220),single) && Same(surface::FarDig(paved,-252,220,4.),distant),
          "paving preserves mouth reuse");

    const Event events[]={opening,blast,{3,5|kReuse,-253,222,4.4,3.168},{4,kRidge,-254,222,6.,1.},{5,0,-251,221,6.,.7}};
    const int orders[][5]={{0,1,2,3,4},{4,3,2,1,0},{3,1,4,0,2}};
    std::vector<double> depths,grid;
    const auto compare=[&](const Edits& e) {
        std::vector<double> d,g;
        e.BlockDepths({-1,0},d);e.FinalGrid({-1,0},g);
        if(depths.empty()){depths=d;grid=g;}
        Check(Same(e.Dig(-252,220),mixed.Dig(-252,220)),"arrival order preserves scalar depth");
        Check(d.size()==depths.size() && !std::memcmp(d.data(),depths.data(),d.size()*sizeof(double)),
              "arrival order preserves depth bits");
        Check(g.size()==grid.size() && !std::memcmp(g.data(),grid.data(),g.size()*sizeof(double)),
              "arrival order preserves final grid bits");
    };
    mixed.Clear();
    for(const auto& e:events)Check(mixed.Apply(e),"ordered mixed edit");
    for(const auto& order:orders) {
        Edits edits,back;
        for(int i:order)Check(edits.Apply(events[i]),"reordered mixed edit");
        compare(edits);
        auto bytes=edits.Serialize();
        Check(back.Deserialize(bytes.data(),bytes.size()) && back.Serialize()==bytes,"mixed edits round trip");
        compare(back);
        bytes[4]=1;
        Check(!back.Deserialize(bytes.data(),bytes.size()),"reject version 1 additive mouths");
    }
}

// The worker sees only a spatial snapshot. Compare both sampling paths
// to a full sequence-ordered walk, including negative subcells and the
// half-cell footprint of distant vertices. Keep old views across writes.
double ReferenceCut(const Edits& edits,double x,double z,double cell) {
    std::int64_t fixed=0;
    double sum=0,bank=0,mouth=0;
    for(const auto& item:edits.All()) {
        const auto& e=item.second;
        if(e.radius<cell*.5)continue;
        const double dx=x-e.x,dz=z-e.z;
        const double t=std::max(0.,std::sqrt(dx*dx+dz*dz)-cell*.5)/e.radius;
        if(!(t<1.))continue;
        const double d=e.depth*static_cast<double>(terraindig::Falloff(static_cast<float>(t)));
        if(e.shape&kRidge)bank=std::max(bank,RidgeHeight(d));
        else if(e.shape&kReuse)mouth=std::max(mouth,d);
        else if(!cell)fixed+=static_cast<std::int64_t>(std::llround(d*65536.));
        else sum+=d;
    }
    if(!cell)sum=double(fixed+std::llround(mouth*65536.))/65536.;
    else sum+=mouth;
    return !sum && bank>0 ? -bank : sum;
}
void IndexedGround() {
    Edits ed;
    GroundState previous;
    std::vector<double> saved;
    std::uint32_t state=113;
    auto random=[&](){state=state*1664525u+1013904223u;return state;};
    for(unsigned i=1;i<=2048;++i) {
        Event e{};
        e.seq=i%2 ? (i+1)/2 : 2049-i/2;
        e.x=int(random()%4097)-2048;e.z=int(random()%4097)-2048;
        if(i%33==0)e.x=-1024;
        if(i%47==0)e.z=0;
        e.radius=i%19==0 ? 1000. : (2.+(random()%80));
        e.depth=(1.+random()%31)/16.;
        if(i%7==0)e.shape=kRidge;
        else if(i%5==0)e.shape=i%2 ? kOpening : kOpening|kReuse;
        Check(ed.Apply(e),"accept unordered unique edits");
        if(i==1024) {
            previous=ed;
            for(int j=-32;j<33;++j)saved.push_back(ed.Dig(j*64.,-1024.));
        }
    }
    for(int j=-32;j<33;++j)
        Check(Same(previous.Dig(j*64.,-1024.),saved[static_cast<unsigned>(j+32)]),"old snapshot frozen after more edits");
    const GroundState snapshot=ed;
    for(int i=0;i<2500;++i) {
        const double x=i%5 ? double(int(random()%8192)-4096)+.25 : 64.*(i%65-32);
        const double z=i%4 ? double(int(random()%8192)-4096)-.125 : 1024.*(i%5-2);
        Check(Same(snapshot.Dig(x,z),ReferenceCut(ed,x,z,0)),"fine cut equals full sequence");
        for(const double cell:{32.,128.})
            Check(Same(surface::FarDig(snapshot,x,z,cell),ReferenceCut(ed,x,z,cell)),"distant cut equals full sequence");
    }
    const auto bytes=ed.Serialize();
    ed.Clear();
    Check(!ed.Count() && !ed.Dig(-512,0) && snapshot.Count()==2048,"clear leaves queued builds valid");
    Check(ed.Deserialize(bytes.data(),bytes.size()) && ed.Serialize()==bytes,"snapshot did not change wire bytes");
    for(unsigned n:{0u,1u,8u,64u,65u,110u,1500u}) {
        Window w{};w.half=65536.;w.origin.x=-65536.;
        Occupancy reference,tail;
        FootingScan scan;
        for(unsigned k=0;k<n;++k) {
            const double x=k%2 ? -65536.+(int(random()%121)-60)*kBlock : -65536.;
            const double z=(int(random()%121)-60)*kBlock;
            const bool player=k%31==0;
            reference.Add(w,x,z,player);
            scan.Add(tail,w,x,z,player);
        }
        scan.Add(tail,w,NAN,0,true);
        Check(scan.AllLive(tail,[](const BlockKey&){return false;})==reference.actors.empty(),"only empty grounding can skip every missing key");
        scan.Materialize(tail);
        Check(tail.actors==reference.actors && tail.players==reference.players,"player and NPC pins match even on overflow");
    }
}
// Compare incremental publication against independent fresh builds.
// Include edits across the 128 m leaf edges, 1024 m block seams, raised
// banks, overlapping blasts, a draped road and a water edge.
void DeckReuseTests() {
    struct Base final:Terrain {
        mutable unsigned reads=0;
        double bias=0.;
        double At(double x,double z) const noexcept override {return bias+x/4096.+z/8192.;}
        double Deck(double x,double z) const noexcept override {++reads;return At(x,z)-(z<0. ? 3.75 : 0.);}
        double BlockLift(const BlockKey& k) const noexcept override {return k.x<0 ? 32. : 0.;}
    };
    auto land=std::make_shared<Base>();
    Edits ledger;ledger.SetBase(land);
    DeckCache cache;
    BlockScratch workA,workB;
    BlockBuild one,two;
    bool found=false;
    const auto compare=[&](BlockKey key,const BlockBase* layer,double y) {
        BuildBlock(ledger,key,y,one,workA);
        BuildBlock(ledger,key,y,two,workB,layer);
        Check(one.q==two.q && workA.heights==workB.heights && workA.depths==workB.depths &&
              one.verts.size()==two.verts.size() && !std::memcmp(one.verts.data(),two.verts.data(),one.verts.size()*sizeof(terraindig::Vertex)) &&
              !std::memcmp(one.lo,two.lo,sizeof one.lo) && !std::memcmp(one.hi,two.hi,sizeof one.hi),
              "cached immutable deck matches live heights, normals, bounds and height field");
    };
    const BlockKey tile{-2,-1};
    const auto* layer=cache.Read(ledger.BaseTerrain(),tile,found);
    Check(layer && !found && land->reads==(kSamples+2)*(kSamples+2) && DeckCache::kBytes<=4u*1024*1024,"cold deck and bounded memory");
    const auto before=land->reads;
    Check(cache.Read(ledger.BaseTerrain(),tile,found)==layer && found && before==land->reads,"warm access skips terrain evaluation");
    for(unsigned i=1;i<=6;++i) {
        Event e{i,0,-2048.+i*16.,-964.,30.,.5};
        if(i%2)e.shape=kRidge;
        Check(ledger.Apply(e),"the worker sees a newer edit generation");
        compare(tile,cache.Read(ledger.BaseTerrain(),tile,found),15.+i);
        Check(found,"material and ground edits retain only the static layer");
    }
    compare({2,0},layer,13.);  // wrong key cannot substitute old geography
    const auto owner=std::shared_ptr<const Terrain>(land.get(),[](const Terrain*){});
    cache.Read(owner,tile,found);
    Check(!found,"a distinct control block at the same terrain address starts cold");
    auto moved=std::make_shared<Base>();moved->bias=124.;
    ledger.SetBase(moved);
    compare(tile,layer,13.);   // old terrain cannot supply a new mission
    for(int i=0;i<8;++i)cache.Read(ledger.BaseTerrain(),{i,1},found);
    cache.Read(ledger.BaseTerrain(),{0,1},found);
    Check(!found,"cycle beyond the bounded hot working set");
    Check(!cache.Read({},tile,found) && !found,"no stale base for an empty job");
}

// Each independently active site is supported by physical tiles. Check
// the finite occupancy ceiling rather than counting one site per actor.
void SectorPressure() {
    struct Profile {int pool;bool core;};
    for(const auto profile:{Profile{kSmallPoolSlots,false},Profile{kPoolSlots,true},Profile{kFleetPoolSlots,false}}) {
        const int room=profile.pool-surface::kFarTiles;
        const Window w{{0.,0.,0.},130148.,100.};
        const Focus player{24590.,26628.,1536.,kPlayer};
        const auto ring=BlocksFor(player);
        const int fixed=static_cast<int>(ring.size())+(profile.core ? 16 : 0);
        for(int side:{1,3}) {
            const int count=(room-fixed)/(side*side);
            std::vector<Slot> slots(room);
            for(int traversal:{0,1,0}) {
                std::set<BlockKey> pins;
                std::vector<Focus> f{player};
                std::vector<BlockKey> standing;
                Occupancy present;
                present.Add(w,player.x,player.z,true);
                if(profile.core)AppendCore(f,pins,&standing);
                for(int n=0;n<count;++n)for(int r=0;r<side;++r)for(int c=0;c<side;++c) {
                    // Widely separated (8 km pitch), flip to another
                    // district and return, semantically reusing every slot.
                    const int bx=-118+8*(n%16)+c,bz=-116+8*(n/16)+r+traversal*140;
                    for(int actor=0;actor<20;++actor)present.Add(w,(bx+.25)*kBlock+actor,(bz+.5)*kBlock,false);
                }
                present.Append(f,pins,standing);
                Check(present.actors.size()==static_cast<std::size_t>(count*side*side+1),"contact cells deduplicate whole squads");
                const auto r=Plan(f,slots,pins,{room,512.},&w);
                ApplyOps(slots,r.ops);
                Check(r.unmet.empty() && r.deferred.empty(),"the complete district fits with player ring and mission points");
                for(const auto& k:standing)
                    Check(std::any_of(slots.begin(),slots.end(),[&](const Slot& q){return q.used && q.key==k;}),
                          "every current actor and mission spawn keeps its physical tile");
                for(const auto& k:ring)
                    Check(std::any_of(slots.begin(),slots.end(),[&](const Slot& q){return q.used && q.key==k;}),"player ring stays complete");
            }
            std::printf("residency  %d ground slots, %d reserved for player and script, %d disjoint %dx%d sites\n",
                        room,fixed,count,side,side);
        }
        std::set<BlockKey> pins;
        std::vector<Slot> slots;
        for(int i=0;i<room;++i){const BlockKey k{-110+i,80};pins.insert(k);slots.push_back({true,k});}
        const auto full=Plan({{500.,500.,0.,kFooting}},slots,pins,{room,512.},&w);
        Check(full.ops.empty() && full.unmet.size()==1,"a full pool reports pressure without stealing any occupied floor");
    }
}
void PublicationTests() {
    for(std::uint32_t gen=0;gen<256;++gen) {
        const auto id=(gen<<24u)|437u;
        Check(ActiveBodyId(437,id,0x8600ca,true)==id,"the dispatch body includes all eight generation bits");
        Check(ActiveBodyId(438,id,0x8600ca,true)==kNoBodyId && ActiveBodyId(437,id,0x8600ca,false)==kNoBodyId &&
              ActiveBodyId(437,id,0,true)==kNoBodyId,"wrong slot, pending and freed bodies cannot dispatch");
    }
    namespace up=crew::streamworld::update;
    int owner=0,shape=0,storageId=0;
    const spare::Binding binding{&owner,&shape,&storageId,0xAB000017u,0x11,42,0};
    Check(binding.Matches(binding),"spare belongs to the original world");
    auto stale=binding;stale.id=0x11000017u;
    Check(!binding.Matches(stale),"same slot different body generation");
    stale=binding;stale.world=&shape;Check(!binding.Matches(stale),"retired world");
    stale=binding;stale.shape=&owner;Check(!binding.Matches(stale),"swapped shape");
    stale=binding;stale.samples=&shape;Check(!binding.Matches(stale),"reused storage");
    stale=binding;++stale.material;Check(!binding.Matches(stale),"changed material");
    stale=binding;++stale.filter;Check(!binding.Matches(stale),"changed ray layer");
    stale=binding;++stale.quality;Check(!binding.Matches(stale),"changed quality");
    constexpr BlockKey key{-1,-1};
    auto cover=std::make_shared<surface::Surface>();
    cover->blocks.resize(surface::kNearBlocks*surface::kNearBlocks);
    for(auto& c:cover->blocks)c.depth.resize(surface::kNodes*surface::kNodes);
    auto& c=cover->blocks[(key.z-surface::kNearFirst)*surface::kNearBlocks+key.x-surface::kNearFirst];
    c.cls.assign(surface::kNodes*surface::kNodes,surface::kGrass);
    c.tint.assign(surface::kTintNodes*surface::kTintNodes*3,120);
    for(int z=30;z<51;++z)for(int x=45;x<55;++x) {
        c.cls[z*surface::kNodes+x]=surface::kWater;
        c.depth[z*surface::kNodes+x]=100;
    }
    surface::Road road;
    road.flags=surface::kLine;road.width=9.;
    road.pts.push_back({0,2048});road.pts.push_back({16384,2048});
    c.roads.push_back(road);
    Edits ledger;
    BlockBuild last;
    surface::Dressing old;
    const auto build=[&](BlockBuild& b,surface::Dressing& d) {
        BlockScratch work;
        BuildBlock(ledger,key,kRangeOriginY,b,work);
        surface::Dress(ledger,cover.get(),key,kRangeOriginY,b,d,nullptr,&work);
        surface::Cover3(b,d);
        std::vector<std::uint16_t> separate;
        spare::Grid(ledger,key,kRangeOriginY,separate);
        Check(separate==b.q,"nonresident physical samples match full rendered ground byte for byte");
    };
    build(last,old);
    auto storage=last.q;
    constexpr std::size_t total=kSamples*kSamples;
    Check(!up::Changed(storage.data(),last.q.data(),true).Any(),"no range for an unchanged grid");
    Check(up::Changed(storage.data(),last.q.data(),false).Samples()==total,"full grid for a relocated tile");
    auto change=storage;
    for(int p:{0,kCells,kCells*kSamples,kSamples*kSamples-1,129*kSamples+128}) {
        change[p]^=1;
        const auto box=up::Changed(storage.data(),change.data(),true);
        Check(box.Samples()==(p==129*kSamples+128 ? 9u : 4u),"single height sample and neighbouring cells");
        change[p]^=1;
    }
    up::Pending pending;
    Check(pending.mask==up::kAll,"fresh slots own no prior geometry");
    pending.Published();
    std::uint32_t gen=1;
    unsigned reused=0,fresh=0,materials=0,regions=0;
    auto flush=[&] {
        BlockBuild now;
        surface::Dressing next;
        build(now,next);
        const up::Source src{pending.mask,gen};
        Check(src.Valid(true,gen),"source generation matches");
        Check(pending.mask==up::kAll || (!src.Valid(false,gen) && !src.Valid(true,gen+1)),"changed slot or basis cannot share");
        const auto region=up::Changed(storage.data(),now.q.data(),true);
        region.Write(storage.data(),now.q.data());
        Check(storage==now.q,"one native update reproduces the full grid");
        regions+=region.Samples();
        if(next.splat!=old.splat)++materials;
        for(int k=0;k<kLeaves;++k) {
            if(pending.mask&up::Leaf(k)){++fresh;continue;}
            ++reused;
            const auto offset=static_cast<std::size_t>(k)*kLeafVerts;
            Check(std::memcmp(last.verts.data()+offset,now.verts.data()+offset,sizeof(terraindig::Vertex)*kLeafVerts)==0,
                  "reused vertices and derivative normals exactly match");
            const auto& a=old.leaf[k];const auto& b=next.leaf[k];
            Check(a.verts.size()==b.verts.size() && (a.verts.empty() ||
                  std::memcmp(a.verts.data(),b.verts.data(),a.verts.size()*sizeof(terraindig::Vertex))==0),"road and water vertices unchanged");
            for(int m=0;m<surface::kMeshKinds;++m)Check(a.index[m]==b.index[m],"road and water indices unchanged");
            Check(last.lo[k]==now.lo[k] && last.hi[k]==now.hi[k],"culling bounds unchanged");
            Check(old.mixed[k]==next.mixed[k],"material shader variant unchanged");
            constexpr int per=surface::kSplatCells/kLeavesPerSide;
            for(int j=0;j<per;++j) {
                const auto at=((k/kLeavesPerSide*per+j)*surface::kSplatCells+k%kLeavesPerSide*per)*surface::kSplatRecord;
                Check(std::memcmp(old.splat.data()+at,next.splat.data()+at,per*surface::kSplatRecord)==0,"unaltered material records match");
            }
        }
        last=std::move(now);old=std::move(next);
        ++gen;pending.Published();
    };
    const auto add=[&](unsigned id,double x,double z,double radius,double depth,std::uint8_t kind=0) {
        const Event e{id,kind,BlockOriginX(key)+x,BlockOriginZ(key)+z,radius,depth};
        Check(ledger.Apply(e),"accepted local event");
        pending.Add(true,up::Affected(key,e));
    };
    add(3,128,128,24,4);flush();
    add(5,4,512,4,3);add(4,388,300,32,2);flush();
    add(2,1028,804,2,1);flush();  // just the normal at the block's last vertex
    add(10,640,128,5,1,kRidge);add(8,780,128,7,1,kRidge);add(9,657,127,3,1);flush();
    add(1,-4,32,2,3);add(6,128,-4,6,2);add(7,1024,1024,5,2);flush();
    add(11,700,712,30,.0001);flush();  // normals can change even when every quantized sample remains identical
    Check(reused>300 && fresh>0 && materials>0,"sparse edits reuse geometry and bind a new splat");
    Check(regions<total*3,"sparse updates touch less than half the full collision samples");
    pending.Add(true,up::Leaf(63));
    pending.Add(false,up::Leaf(0));
    Check(pending.mask==up::kAll,"slot moved while edits were pending");
    Check(up::Affected(key,Event{42,0,100000.,100000.,20.,1.})==0,"far impact cannot change a local block");
    std::printf("edits      reused %u of %u leaf geometries, refreshed %u of %u samples\n",
                reused,reused+fresh,regions,static_cast<unsigned>(total*6));
}
}  // namespace

int main(int argc,char** argv) {
    const bool print=argc>1 && std::strcmp(argv[1],"--print-gold")==0;
    BaseGround(print);
    if(print)return 0;
    Levels();
    Edges();
    EditsTests();
    OpeningTests();
    IndexedGround();
    PublicationTests();
    DeckReuseTests();
    SectorPressure();
    Ring();
    PlanOrder();
    Impacts();
    FarShellTests();
    Runtime();
    PlaceFile();
    OwnGround();
    RangeGrass();
    std::printf("streamworld_check: %d assertions, %d failures\n",asserts,failures);
    return failures?1:0;
}
