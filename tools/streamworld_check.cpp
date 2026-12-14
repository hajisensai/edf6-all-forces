// The streamed world's pure logic offline (src/streamworld_logic.h; docs/streamworld-re.md §9.2):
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
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <vector>

namespace {
using namespace crew::streamworld;
int failures=0,asserts=0;
void Check(bool ok,const char* what,const char* detail="") {
    ++asserts;
    if(!ok){std::printf("FAIL  %s: %s\n",what,detail);++failures;}
}
bool Same(double a,double b) { return std::memcmp(&a,&b,8)==0; }

struct GoldPoint { double x,z,h; };
constexpr GoldPoint kGold[]={
    {0.0,0.0,1.1284332275390625},{1234.5,-987.25,-1.7827606201171875},{-50000.0,70000.0,31.752487182617188},
    {123456.75,98765.5,-39.889785766601562},{4.0,4.0,1.2717742919921875},{1.0e6,-1.0e6,7.8402862548828125},
};

void Ground(bool print) {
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
    Check(bytes.size()==12+7*kEventBytes && std::memcmp(bytes.data(),"SWED",4)==0 && bytes[4]==1 && bytes[8]==7,"the bytes: header, little-endian fields");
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

void Ring() {
    const PlanParams pp;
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
        std::vector<Slot> slots(kPoolSlots);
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
        Check(CountUsed(slots)==kPoolSlots,"a short pool: every slot in use");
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
}  // namespace

int main(int argc,char** argv) {
    const bool print=argc>1 && std::strcmp(argv[1],"--print-gold")==0;
    Ground(print);
    if(print)return 0;
    Edges();
    EditsTests();
    Ring();
    Impacts();
    std::printf("streamworld_check: %d assertions, %d failures\n",asserts,failures);
    return failures?1:0;
}
